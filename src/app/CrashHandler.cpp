#include "app/CrashHandler.h"

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwctype>
#include <set>
#include <utility>

#include "ai/MiniJson.h"
#include "app/AppInfo.h"
#include "app/SystemPaths.h"

namespace tamado {

namespace {

constexpr wchar_t kPendingMarkerName[] = L"crash-pending";
constexpr size_t kMaxStackFrames = 16;

struct CrashRuntimeState {
    std::wstring logsDir;
    std::wstring osVersion;
    diag::DiagPrivacyContext privacy;
    bool portable = false;
    std::atomic<uint32_t> moduleFlags{0};
    std::atomic<bool> installed{false};
    std::atomic<bool> handling{false};
    LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;
};

CrashRuntimeState& RuntimeState() {
    static CrashRuntimeState state;
    return state;
}

std::wstring ReadEnvVar(const wchar_t* name) {
    wchar_t buf[512]{};
    const DWORD n = GetEnvironmentVariableW(name, buf, 512);
    return (n > 0 && n < 512) ? std::wstring(buf, n) : std::wstring();
}

std::wstring ReadRegString(HKEY root, const wchar_t* sub, const wchar_t* name) {
    wchar_t buf[256]{};
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, sub, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return buf;
}

DWORD ReadRegDword(HKEY root, const wchar_t* sub, const wchar_t* name) {
    DWORD v = 0;
    DWORD size = sizeof(v);
    if (RegGetValueW(root, sub, name, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS) return 0;
    return v;
}

std::wstring QueryWindowsBuildSummary() {
    DWORD major = 0, minor = 0, build = 0;
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        if (auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))) {
            RTL_OSVERSIONINFOW vi{};
            vi.dwOSVersionInfoSize = sizeof(vi);
            if (fn(&vi) == 0) {
                major = vi.dwMajorVersion;
                minor = vi.dwMinorVersion;
                build = vi.dwBuildNumber;
            }
        }
    }
    constexpr wchar_t kCv[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    const std::wstring displayVersion = ReadRegString(HKEY_LOCAL_MACHINE, kCv, L"DisplayVersion");
    const DWORD ubr = ReadRegDword(HKEY_LOCAL_MACHINE, kCv, L"UBR");

    const std::wstring winName = (major == 10 && build >= 22000)
        ? L"Windows 11"
        : (L"Windows " + std::to_wstring(major) + L"." + std::to_wstring(minor));
    std::wstring out = winName + L" Build " + std::to_wstring(build);
    if (ubr > 0) out += L"." + std::to_wstring(ubr);
    if (!displayVersion.empty()) out += L" (" + displayVersion + L")";
    return out;
}

bool EnsureDirectoryRecursive(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) return true;

    size_t pos = 0;
    if (path.size() >= 3 && path[1] == L':') pos = 3;
    while (pos < path.size()) {
        const size_t next = path.find_first_of(L"\\/", pos);
        const std::wstring part = (next == std::wstring::npos) ? path : path.substr(0, next);
        if (!part.empty()) {
            CreateDirectoryW(part.c_str(), nullptr);
        }
        if (next == std::wstring::npos) break;
        pos = next + 1;
    }
    const DWORD after = GetFileAttributesW(path.c_str());
    return after != INVALID_FILE_ATTRIBUTES && (after & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool WriteBytesToFile(const std::wstring& path, const void* data, size_t size) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = (size == 0) ? TRUE : WriteFile(f, data, static_cast<DWORD>(size), &written, nullptr);
    CloseHandle(f);
    return ok != FALSE && written == size;
}

std::wstring ToLowerAscii(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t& ch : out) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return out;
}

bool EndsWithNoCase(std::wstring_view s, std::wstring_view suffix) {
    if (s.size() < suffix.size()) return false;
    return ToLowerAscii(s.substr(s.size() - suffix.size())) == ToLowerAscii(suffix);
}

bool StartsWithNoCase(std::wstring_view s, std::wstring_view prefix) {
    if (s.size() < prefix.size()) return false;
    return ToLowerAscii(s.substr(0, prefix.size())) == ToLowerAscii(prefix);
}

bool IsSafeCrashLogBasename(std::wstring_view name) {
    if (name.size() < 11 || name.size() > 64) return false;
    if (!StartsWithNoCase(name, L"crash-") || !EndsWithNoCase(name, L".log")) return false;
    for (wchar_t ch : name) {
        const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                        (ch >= L'0' && ch <= L'9') || ch == L'-' || ch == L'_' || ch == L'.';
        if (!ok) return false;
    }
    if (name.find(L"..") != std::wstring_view::npos) return false;
    return true;
}

std::wstring StemOfCrashFile(std::wstring_view fileName) {
    const size_t dot = fileName.rfind(L'.');
    if (dot == std::wstring_view::npos) return std::wstring(fileName);
    return std::wstring(fileName.substr(0, dot));
}

bool IsPathTerminator(wchar_t ch) {
    return ch == L'\0' || ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' ||
           ch == L'"' || ch == L'\'' || ch == L',' || ch == L';' || ch == L')' || ch == L']' || ch == L'>';
}

// Replaces any remaining absolute drive/UNC paths (e.g. "C:\foo\bar.dll" or "\\srv\share\a")
// with "<path>" so no local directory structure can leak into crash logs.
void MaskRemainingPaths(std::wstring& text) {
    size_t i = 0;
    while (i < text.size()) {
        const bool isDrive = (i + 2 < text.size()) &&
                             ((text[i] >= L'A' && text[i] <= L'Z') || (text[i] >= L'a' && text[i] <= L'z')) &&
                             text[i + 1] == L':' && (text[i + 2] == L'\\' || text[i + 2] == L'/') &&
                             (i == 0 || !std::iswalnum(text[i - 1]));
        const bool isUnc = (i + 2 < text.size()) &&
                           text[i] == L'\\' && text[i + 1] == L'\\' && !IsPathTerminator(text[i + 2]) &&
                           (i == 0 || IsPathTerminator(text[i - 1]));
        if (isDrive || isUnc) {
            size_t j = i + 2;
            while (j < text.size() && !IsPathTerminator(text[j])) ++j;
            text.replace(i, j - i, L"<path>");
            i += 6;
            continue;
        }
        ++i;
    }
}

CrashStackFrame ResolveAddressToFrame(uint64_t address) {
    CrashStackFrame frame;
    if (address == 0) {
        frame.moduleName = L"<unknown>";
        return frame;
    }
    HMODULE mod = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(static_cast<uintptr_t>(address)),
            &mod) && mod != nullptr) {
        wchar_t pathBuf[MAX_PATH]{};
        const DWORD len = GetModuleFileNameW(mod, pathBuf, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            frame.moduleName = ExtractModuleBasename(std::wstring_view(pathBuf, len));
        } else {
            frame.moduleName = L"<unknown>";
        }
        const uint64_t base = reinterpret_cast<uint64_t>(mod);
        frame.rva = (address >= base) ? (address - base) : 0;
        frame.hasModule = true;
    } else {
        frame.moduleName = L"<unknown>";
        frame.hasModule = false;
    }
    return frame;
}

std::vector<CrashStackFrame> CaptureCrashStack(EXCEPTION_POINTERS* ep) {
    std::vector<CrashStackFrame> frames;
    frames.reserve(kMaxStackFrames);

    uint64_t faultAddr = 0;
    if (ep && ep->ExceptionRecord && ep->ExceptionRecord->ExceptionAddress) {
        faultAddr = reinterpret_cast<uint64_t>(ep->ExceptionRecord->ExceptionAddress);
    }

#if defined(_M_X64) || defined(__x86_64__)
    if (ep && ep->ContextRecord) {
        CONTEXT ctx = *ep->ContextRecord;
        if (faultAddr != 0 && ctx.Rip != faultAddr) {
            frames.push_back(ResolveAddressToFrame(faultAddr));
        }
        for (size_t i = 0; i < kMaxStackFrames && frames.size() < kMaxStackFrames; ++i) {
            const DWORD64 pc = ctx.Rip;
            if (pc == 0) break;
            frames.push_back(ResolveAddressToFrame(pc));

            DWORD64 imageBase = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(pc, &imageBase, nullptr);
            if (fn) {
                PVOID handlerData = nullptr;
                DWORD64 establisherFrame = 0;
                RtlVirtualUnwind(
                    UNW_FLAG_NHANDLER,
                    imageBase,
                    pc,
                    fn,
                    &ctx,
                    &handlerData,
                    &establisherFrame,
                    nullptr);
            } else {
                // Leaf function: return address is on top of stack.
                if (ctx.Rsp == 0 || (ctx.Rsp & 7) != 0) break;
                DWORD64 nextRip = 0;
                SIZE_T readBytes = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(ctx.Rsp), &nextRip, sizeof(nextRip), &readBytes) ||
                    readBytes != sizeof(nextRip) || nextRip == 0) {
                    break;
                }
                ctx.Rip = nextRip;
                ctx.Rsp += sizeof(DWORD64);
            }
        }
    }
#endif

    if (frames.size() < 2) {
        if (frames.empty() && faultAddr != 0) {
            frames.push_back(ResolveAddressToFrame(faultAddr));
        }
        void* raw[kMaxStackFrames]{};
        const USHORT captured = RtlCaptureStackBackTrace(0, static_cast<DWORD>(kMaxStackFrames), raw, nullptr);
        for (USHORT i = 0; i < captured && frames.size() < kMaxStackFrames; ++i) {
            const uint64_t addr = reinterpret_cast<uint64_t>(raw[i]);
            if (addr == 0) continue;
            if (!frames.empty() && frames.front().hasModule) {
                const CrashStackFrame candidate = ResolveAddressToFrame(addr);
                if (frames.size() == 1 && candidate.hasModule &&
                    candidate.moduleName == frames.front().moduleName &&
                    candidate.rva == frames.front().rva) {
                    continue;
                }
                frames.push_back(candidate);
            } else {
                frames.push_back(ResolveAddressToFrame(addr));
            }
        }
    }
    return frames;
}

bool WriteCompactMiniDump(const std::wstring& dumpPath, EXCEPTION_POINTERS* ep) {
    HMODULE dbghelp = LoadSystemDll(L"dbghelp.dll");
    if (!dbghelp) return false;

    using MiniDumpWriteDumpFn = BOOL(WINAPI*)(
        HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
        PMINIDUMP_EXCEPTION_INFORMATION,
        PMINIDUMP_USER_STREAM_INFORMATION,
        PMINIDUMP_CALLBACK_INFORMATION);
    auto writeDump = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    if (!writeDump) {
        FreeLibrary(dbghelp);
        return false;
    }

    HANDLE hFile = CreateFileW(
        dumpPath.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        FreeLibrary(dbghelp);
        return false;
    }

    MINIDUMP_EXCEPTION_INFORMATION mei{};
    mei.ThreadId = GetCurrentThreadId();
    mei.ExceptionPointers = ep;
    mei.ClientPointers = FALSE;

    const BOOL ok = writeDump(
        GetCurrentProcess(),
        GetCurrentProcessId(),
        hFile,
        MiniDumpNormal,
        ep ? &mei : nullptr,
        nullptr,
        nullptr);
    CloseHandle(hFile);
    FreeLibrary(dbghelp);

    if (!ok) {
        DeleteFileW(dumpPath.c_str());
        return false;
    }
    return true;
}

LONG WINAPI UnhandledExceptionFilterProc(EXCEPTION_POINTERS* ep) {
    auto& state = RuntimeState();
    if (state.handling.exchange(true)) {
        return EXCEPTION_EXECUTE_HANDLER;
    }

    if (!state.logsDir.empty() && EnsureDirectoryRecursive(state.logsDir)) {
        SYSTEMTIME st{};
        GetLocalTime(&st);

        wchar_t stemBuf[64]{};
        swprintf_s(stemBuf, L"crash-%04u%02u%02u-%02u%02u%02u",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        const std::wstring stem(stemBuf);
        const std::wstring logName = stem + L".log";
        const std::wstring dumpName = stem + L".dmp";
        const std::wstring logPath = state.logsDir + L"\\" + logName;
        const std::wstring dumpPath = state.logsDir + L"\\" + dumpName;

        wchar_t tsBuf[32]{};
        swprintf_s(tsBuf, L"%04u-%02u-%02u %02u:%02u:%02u",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

        CrashReportData report;
        report.appVersion = kAppVersion;
        report.portable = state.portable;
        report.osVersion = state.osVersion;
        report.timestampLocal = tsBuf;
        report.moduleFlags = state.moduleFlags.load(std::memory_order_relaxed);

        if (ep && ep->ExceptionRecord) {
            const auto* rec = ep->ExceptionRecord;
            report.exceptionCode = rec->ExceptionCode;
            if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2) {
                report.hasAccessViolationOp = true;
                report.accessViolationOp = static_cast<uint32_t>(rec->ExceptionInformation[0]);
                report.accessViolationNearNull = (rec->ExceptionInformation[1] < 0x10000ULL);
            }
            const CrashStackFrame fault = ResolveAddressToFrame(reinterpret_cast<uint64_t>(rec->ExceptionAddress));
            report.faultModule = fault.moduleName;
            report.faultRva = fault.rva;
            report.hasFaultModule = fault.hasModule;
        }

        report.stack = CaptureCrashStack(ep);
        report.dumpWritten = WriteCompactMiniDump(dumpPath, ep);
        if (report.dumpWritten) {
            report.dumpFileName = dumpName;
        }

        const std::wstring text = FormatCrashReport(report, state.privacy);
        const std::string utf8 = WideToUtf8(text);
        if (WriteBytesToFile(logPath, utf8.data(), utf8.size())) {
            WritePendingCrashMarker(state.logsDir, logName);
        }
        PruneCrashLogs(state.logsDir, kMaxKeptCrashReports);
    }

    if (state.previousFilter) {
        return state.previousFilter(ep);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

std::wstring GetCrashLogsDir(const std::wstring& dataDir) {
    if (dataDir.empty()) return {};
    if (dataDir.back() == L'\\' || dataDir.back() == L'/') {
        return dataDir + L"logs";
    }
    return dataDir + L"\\logs";
}

std::wstring ExtractModuleBasename(std::wstring_view fullPath) {
    while (!fullPath.empty() && (fullPath.back() == L'\\' || fullPath.back() == L'/')) {
        fullPath.remove_suffix(1);
    }
    if (fullPath.empty()) return L"<unknown>";
    const size_t sep = fullPath.find_last_of(L"\\/");
    const std::wstring_view base = (sep == std::wstring_view::npos) ? fullPath : fullPath.substr(sep + 1);
    return base.empty() ? std::wstring(L"<unknown>") : std::wstring(base);
}

std::wstring FormatExceptionCode(uint32_t code) {
    const wchar_t* name = nullptr;
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:         name = L"ACCESS_VIOLATION"; break;
    case EXCEPTION_STACK_OVERFLOW:           name = L"STACK_OVERFLOW"; break;
    case EXCEPTION_INT_DIVIDE_BY_ZERO:       name = L"INT_DIVIDE_BY_ZERO"; break;
    case EXCEPTION_FLT_DIVIDE_BY_ZERO:       name = L"FLT_DIVIDE_BY_ZERO"; break;
    case EXCEPTION_ILLEGAL_INSTRUCTION:      name = L"ILLEGAL_INSTRUCTION"; break;
    case EXCEPTION_PRIV_INSTRUCTION:         name = L"PRIV_INSTRUCTION"; break;
    case EXCEPTION_IN_PAGE_ERROR:            name = L"IN_PAGE_ERROR"; break;
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:    name = L"ARRAY_BOUNDS_EXCEEDED"; break;
    case EXCEPTION_DATATYPE_MISALIGNMENT:    name = L"DATATYPE_MISALIGNMENT"; break;
    case EXCEPTION_NONCONTINUABLE_EXCEPTION: name = L"NONCONTINUABLE_EXCEPTION"; break;
    case 0xC0000409u:                        name = L"STACK_BUFFER_OVERRUN"; break;
    case 0xC0000374u:                        name = L"HEAP_CORRUPTION"; break;
    case 0xE06D7363u:                        name = L"MSVC_CPP_EXCEPTION"; break;
    default: break;
    }
    wchar_t hex[16]{};
    swprintf_s(hex, L"0x%08X", static_cast<unsigned>(code));
    if (name) {
        return std::wstring(hex) + L" (" + name + L")";
    }
    return hex;
}

std::wstring FormatCrashModuleFlags(uint32_t flags) {
    struct FlagDesc {
        uint32_t bit;
        const wchar_t* label;
    };
    static constexpr FlagDesc kFlags[] = {
        {kCrashModSensors,       L"sensors"},
        {kCrashModBatteries,     L"batteries"},
        {kCrashModLogitechHidpp, L"logitech_hidpp"},
        {kCrashModWirelessHid,   L"wireless_hid"},
        {kCrashModWirelessExp,   L"wireless_exp"},
        {kCrashModAppleBle,      L"apple_ble"},
        {kCrashModTwsRfcomm,     L"tws_rfcomm"},
        {kCrashModAudio,         L"audio"},
        {kCrashModMedia,         L"media"},
        {kCrashModCamera,        L"camera"},
        {kCrashModRadios,        L"radios"},
        {kCrashModAiQuotas,      L"ai_quotas"},
        {kCrashModMultiMonitor,  L"multi_monitor"},
        {kCrashModUpdates,       L"updates"},
    };
    std::wstring out;
    for (const auto& f : kFlags) {
        if ((flags & f.bit) != 0) {
            if (!out.empty()) out += L", ";
            out += f.label;
        }
    }
    if (!out.empty()) out += L", ";
    out += ((flags & kCrashModD2dRenderer) != 0) ? L"d2d_renderer" : L"gdi_only";
    return out;
}

uint32_t BuildCrashModuleFlags(const AppOptions& cfg) {
    uint32_t flags = kCrashModNone;
    if (cfg.popup.sensors || cfg.capsule.cpu || cfg.capsule.cpuTemp || cfg.capsule.ram || cfg.capsule.vram || cfg.capsule.gpuTemp) {
        flags |= kCrashModSensors;
    }
    if (cfg.batteriesEnabled) {
        flags |= kCrashModBatteries;
        if (cfg.logitechHidppEnabled) flags |= kCrashModLogitechHidpp;
        if (cfg.wirelessHidEnabled) flags |= kCrashModWirelessHid;
        if (cfg.wirelessExperimentalEnabled) flags |= kCrashModWirelessExp;
        if (cfg.appleBleEnabled) flags |= kCrashModAppleBle;
        if (cfg.twsRfcommEnabled) flags |= kCrashModTwsRfcomm;
    }
    if (cfg.popup.audio) flags |= kCrashModAudio;
    if (cfg.popup.media) flags |= kCrashModMedia;
    if (cfg.popup.cameraButton || cfg.capsule.cameraMode != CapsuleCameraMode::Hidden) {
        flags |= kCrashModCamera;
    }
    if (cfg.popup.quickActions) {
        for (const auto& s : cfg.quickSlots) {
            if (s.enabled && (s.type == QuickActionType::BluetoothToggle || s.type == QuickActionType::WifiToggle)) {
                flags |= kCrashModRadios;
                break;
            }
        }
    }
    if (cfg.aiQuotasEnabled) flags |= kCrashModAiQuotas;
    if (cfg.renderer != RendererMode::GdiOnly) flags |= kCrashModD2dRenderer;
    if (cfg.capsule.monitorsMode != CapsuleMonitorsMode::PrimaryOnly) flags |= kCrashModMultiMonitor;
    if (cfg.checkUpdatesDaily) flags |= kCrashModUpdates;
    return flags;
}

std::wstring SanitizeCrashText(std::wstring_view text, const diag::DiagPrivacyContext& ctx) {
    std::wstring out = diag::SanitizeDiagText(text, ctx);
    MaskRemainingPaths(out);
    return out;
}

std::wstring FormatCrashReport(const CrashReportData& data, const diag::DiagPrivacyContext& ctx) {
    std::wstring out;
    out.reserve(1024);
    out += L"# Tamado Crash Report (sanitized, safe to share)\n";
    out += L"App: Tamado " + (data.appVersion.empty() ? std::wstring(kAppVersion) : data.appVersion) +
           (data.portable ? L" (portable, x64)\n" : L" (installed, x64)\n");
    out += L"Time: " + (data.timestampLocal.empty() ? std::wstring(L"unknown") : data.timestampLocal) + L"\n";
    out += L"OS: " + (data.osVersion.empty() ? std::wstring(L"Windows") : data.osVersion) + L"\n";
    out += L"Exception: " + FormatExceptionCode(data.exceptionCode);
    if (data.exceptionCode == EXCEPTION_ACCESS_VIOLATION && data.hasAccessViolationOp) {
        const wchar_t* opStr = (data.accessViolationOp == 0) ? L"read"
                             : (data.accessViolationOp == 1) ? L"write"
                             : (data.accessViolationOp == 8) ? L"execute" : L"access";
        out += L" [";
        out += opStr;
        out += data.accessViolationNearNull ? L" near-null]" : L" non-null]";
    }
    out += L"\n";

    const std::wstring faultMod = ExtractModuleBasename(data.faultModule);
    wchar_t rvaBuf[32]{};
    swprintf_s(rvaBuf, L"+0x%llX", static_cast<unsigned long long>(data.faultRva));
    out += L"Fault: " + faultMod;
    if (data.hasFaultModule) out += rvaBuf;
    out += L"\n";

    out += L"Modules: " + FormatCrashModuleFlags(data.moduleFlags) + L"\n";
    out += L"Minidump: ";
    if (data.dumpWritten && !data.dumpFileName.empty()) {
        out += ExtractModuleBasename(data.dumpFileName) + L" (MiniDumpNormal)\n";
    } else {
        out += L"none\n";
    }

    out += L"\nStack (" + std::to_wstring(data.stack.size()) + L" frames):\n";
    if (data.stack.empty()) {
        out += L"  (unavailable)\n";
    } else {
        for (size_t i = 0; i < data.stack.size(); ++i) {
            const auto& f = data.stack[i];
            wchar_t idxBuf[16]{};
            swprintf_s(idxBuf, L"  #%02zu ", i);
            out += idxBuf;
            const std::wstring mod = ExtractModuleBasename(f.moduleName);
            out += mod;
            if (f.hasModule) {
                wchar_t fRva[32]{};
                swprintf_s(fRva, L"+0x%llX", static_cast<unsigned long long>(f.rva));
                out += fRva;
            }
            out += L"\n";
        }
    }

    return SanitizeCrashText(out, ctx);
}

size_t PruneCrashLogs(const std::wstring& logsDir, size_t maxKeep) {
    if (logsDir.empty()) return 0;

    std::vector<std::wstring> logFiles;
    std::vector<std::wstring> dmpFiles;

    WIN32_FIND_DATAW fd{};
    const std::wstring pattern = logsDir + L"\\crash-*";
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return 0;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        const std::wstring name(fd.cFileName);
        if (EndsWithNoCase(name, L".log")) {
            logFiles.push_back(name);
        } else if (EndsWithNoCase(name, L".dmp")) {
            dmpFiles.push_back(name);
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);

    // Filenames are `crash-YYYYMMDD-HHMMSS.{log,dmp}`, so descending order is newest-first.
    std::sort(logFiles.begin(), logFiles.end(), [](const std::wstring& a, const std::wstring& b) {
        return ToLowerAscii(a) > ToLowerAscii(b);
    });
    std::sort(dmpFiles.begin(), dmpFiles.end(), [](const std::wstring& a, const std::wstring& b) {
        return ToLowerAscii(a) > ToLowerAscii(b);
    });

    std::set<std::wstring> keepStems;
    size_t removed = 0;
    for (size_t i = 0; i < logFiles.size(); ++i) {
        if (i < maxKeep) {
            keepStems.insert(ToLowerAscii(StemOfCrashFile(logFiles[i])));
        } else {
            if (DeleteFileW((logsDir + L"\\" + logFiles[i]).c_str())) ++removed;
        }
    }

    size_t orphanKept = 0;
    for (const auto& dmp : dmpFiles) {
        const std::wstring stem = ToLowerAscii(StemOfCrashFile(dmp));
        const bool belongsToKeptLog = keepStems.count(stem) > 0;
        if (belongsToKeptLog) continue;
        if (keepStems.empty() && orphanKept < maxKeep) {
            ++orphanKept;
            continue;
        }
        if (DeleteFileW((logsDir + L"\\" + dmp).c_str())) ++removed;
    }

    return removed;
}

bool WritePendingCrashMarker(const std::wstring& logsDir, std::wstring_view crashLogFileName) {
    if (logsDir.empty() || !IsSafeCrashLogBasename(crashLogFileName)) return false;
    if (!EnsureDirectoryRecursive(logsDir)) return false;
    const std::string utf8 = WideToUtf8(std::wstring(crashLogFileName));
    return WriteBytesToFile(logsDir + L"\\" + kPendingMarkerName, utf8.data(), utf8.size());
}

std::wstring TakePendingCrashLog(const std::wstring& logsDir) {
    if (logsDir.empty()) return {};
    const std::wstring markerPath = logsDir + L"\\" + kPendingMarkerName;
    HANDLE f = CreateFileW(markerPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};

    char buf[256]{};
    DWORD readBytes = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf) - 1, &readBytes, nullptr);
    CloseHandle(f);
    DeleteFileW(markerPath.c_str());

    if (!ok || readBytes == 0) return {};
    std::string raw(buf, readBytes);
    while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n' || raw.back() == ' ' || raw.back() == '\t')) {
        raw.pop_back();
    }
    const std::wstring fileName = Utf8ToWide(raw);
    if (!IsSafeCrashLogBasename(fileName)) return {};

    const std::wstring fullPath = logsDir + L"\\" + fileName;
    const DWORD attrs = GetFileAttributesW(fullPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return {};
    }
    return fullPath;
}

std::wstring FindRecentCrashLog(const std::wstring& logsDir, int maxAgeDays) {
    if (logsDir.empty() || maxAgeDays <= 0) return {};

    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER nowUi{};
    nowUi.LowPart = nowFt.dwLowDateTime;
    nowUi.HighPart = nowFt.dwHighDateTime;
    const uint64_t maxAge100Ns = static_cast<uint64_t>(maxAgeDays) * 24ULL * 60ULL * 60ULL * 10000000ULL;

    WIN32_FIND_DATAW fd{};
    const std::wstring pattern = logsDir + L"\\crash-*.log";
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return {};

    std::wstring bestName;
    uint64_t bestTime = 0;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        const std::wstring name(fd.cFileName);
        if (!IsSafeCrashLogBasename(name)) continue;

        ULARGE_INTEGER mtime{};
        mtime.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        mtime.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        const uint64_t age = (nowUi.QuadPart >= mtime.QuadPart) ? (nowUi.QuadPart - mtime.QuadPart) : 0ULL;
        if (age > maxAge100Ns) continue;

        if (bestName.empty() || mtime.QuadPart > bestTime ||
            (mtime.QuadPart == bestTime && ToLowerAscii(name) > ToLowerAscii(bestName))) {
            bestName = name;
            bestTime = mtime.QuadPart;
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);

    return bestName.empty() ? std::wstring{} : (logsDir + L"\\" + bestName);
}

void InstallCrashHandler(const std::wstring& dataDir, bool portable, uint32_t initialModuleFlags) {
    auto& state = RuntimeState();
    state.logsDir = GetCrashLogsDir(dataDir);
    state.portable = portable;
    state.osVersion = QueryWindowsBuildSummary();
    state.privacy.userName = ReadEnvVar(L"USERNAME");
    state.privacy.computerName = ReadEnvVar(L"COMPUTERNAME");
    state.privacy.userDomain = ReadEnvVar(L"USERDOMAIN");
    state.privacy.userProfile = ReadEnvVar(L"USERPROFILE");
    state.moduleFlags.store(initialModuleFlags, std::memory_order_relaxed);
    state.handling.store(false, std::memory_order_relaxed);

    if (!state.installed.exchange(true)) {
        state.previousFilter = SetUnhandledExceptionFilter(UnhandledExceptionFilterProc);
    }
}

void UpdateCrashModuleFlags(uint32_t flags) {
    RuntimeState().moduleFlags.store(flags, std::memory_order_relaxed);
}

void UninstallCrashHandler() {
    auto& state = RuntimeState();
    if (state.installed.exchange(false)) {
        SetUnhandledExceptionFilter(state.previousFilter);
        state.previousFilter = nullptr;
    }
}

} // namespace tamado
