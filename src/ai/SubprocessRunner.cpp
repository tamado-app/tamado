#include "ai/SubprocessRunner.h"

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <mutex>
#include <utility>
#include <vector>

#include "ai/AiQuotaLogic.h"
#include "ai/MiniJson.h"
#include "app/AppInfo.h"

namespace tamado {

namespace {

using FnCreatePseudoConsole = HRESULT(WINAPI*)(COORD, HANDLE, HANDLE, DWORD, HPCON*);
using FnClosePseudoConsole = void(WINAPI*)(HPCON);

struct ConPtyApi {
    FnCreatePseudoConsole create = nullptr;
    FnClosePseudoConsole close = nullptr;
    bool Available() const { return create != nullptr && close != nullptr; }
};

const ConPtyApi& GetConPtyApi() {
    static const ConPtyApi api = []() {
        ConPtyApi a{};
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        if (k32) {
            a.create = reinterpret_cast<FnCreatePseudoConsole>(GetProcAddress(k32, "CreatePseudoConsole"));
            a.close = reinterpret_cast<FnClosePseudoConsole>(GetProcAddress(k32, "ClosePseudoConsole"));
        }
        return a;
    }();
    return api;
}

struct ScopedHandle {
    HANDLE h = nullptr;
    ~ScopedHandle() { Reset(); }
    void Reset() {
        if (h && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
        h = nullptr;
    }
};

struct ScopedPseudoConsole {
    HPCON hpc = nullptr;
    ~ScopedPseudoConsole() { Reset(); }
    void Reset() {
        if (hpc) {
            const auto& api = GetConPtyApi();
            if (api.close) api.close(hpc);
            hpc = nullptr;
        }
    }
};

bool CreateKilledJob(ScopedHandle& outJob) {
    outJob.h = CreateJobObjectW(nullptr, nullptr);
    if (!outJob.h) return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
    jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(outJob.h, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    return true;
}

// Off-screen desktop backup ONLY if ConPTY is unavailable. Never falls back to the visible desktop.
class HiddenCliDesktop {
public:
    HiddenCliDesktop() {
        const std::wstring deskName = L"Tamado_HiddenCli_" + std::to_wstring(GetCurrentProcessId());
        constexpr ACCESS_MASK kDesktopAccess =
            DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW | DESKTOP_CREATEMENU |
            DESKTOP_ENUMERATE | DESKTOP_WRITEOBJECTS;
        handle_ = CreateDesktopW(deskName.c_str(), nullptr, nullptr, 0, kDesktopAccess, nullptr);
        if (!handle_) {
            handle_ = CreateDesktopW(deskName.c_str(), nullptr, nullptr, 0, GENERIC_READ | GENERIC_WRITE, nullptr);
        }
        if (!handle_) return;

        std::wstring winSta = L"WinSta0";
        wchar_t staBuf[128]{};
        DWORD needed = 0;
        if (GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, staBuf, sizeof(staBuf), &needed) &&
            staBuf[0] != L'\0') {
            winSta = staBuf;
        }
        fullName_ = winSta + L"\\" + deskName;
    }

    ~HiddenCliDesktop() {
        if (handle_) {
            CloseDesktop(handle_);
            handle_ = nullptr;
        }
    }

    const std::wstring& FullName() const { return fullName_; }

private:
    HDESK handle_ = nullptr;
    std::wstring fullName_;
};

std::wstring GetHiddenCliDesktopName() {
    static std::mutex mu;
    static HiddenCliDesktop desktop;
    std::lock_guard<std::mutex> lock(mu);
    return desktop.FullName();
}

// Build a child Unicode environment block inheriting current env while disabling background
// CLI auto-updaters (e.g. `agy.exe` spawning a stray `agy.exe --version` in Windows Terminal).
std::vector<wchar_t> BuildHeadlessCliEnvironmentBlock() {
    static constexpr std::pair<const wchar_t*, const wchar_t*> kOverrides[] = {
        {L"AGY_CLI_DISABLE_AUTO_UPDATE", L"true"},
        {L"NO_UPDATE_NOTIFIER", L"1"},
        {L"DO_NOT_TRACK", L"1"}
    };

    auto equalsIgnoreCase = [](const std::wstring& a, const wchar_t* b) {
        size_t i = 0;
        for (; i < a.size() && b[i] != L'\0'; ++i) {
            if (std::towlower(a[i]) != std::towlower(b[i])) return false;
        }
        return i == a.size() && b[i] == L'\0';
    };

    std::vector<std::wstring> entries;
    if (LPWCH rawEnv = GetEnvironmentStringsW()) {
        const wchar_t* p = rawEnv;
        while (*p != L'\0') {
            const std::wstring entry(p);
            p += entry.size() + 1;
            const size_t eq = entry.find(L'=');
            bool overridden = false;
            if (eq != std::wstring::npos && eq > 0) {
                const std::wstring key = entry.substr(0, eq);
                for (const auto& [ovKey, _] : kOverrides) {
                    if (equalsIgnoreCase(key, ovKey)) {
                        overridden = true;
                        break;
                    }
                }
            }
            if (!overridden) {
                entries.push_back(entry);
            }
        }
        FreeEnvironmentStringsW(rawEnv);
    }

    for (const auto& [ovKey, ovVal] : kOverrides) {
        entries.push_back(std::wstring(ovKey) + L"=" + ovVal);
    }

    std::vector<wchar_t> block;
    size_t totalChars = 1;
    for (const auto& e : entries) totalChars += e.size() + 1;
    block.reserve(totalChars);
    for (const auto& e : entries) {
        block.insert(block.end(), e.begin(), e.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

void DrainPipeNonBlocking(HANDLE pipe, std::string& out, size_t maxBytes) {
    if (!pipe || pipe == INVALID_HANDLE_VALUE) return;
    char buf[4096];
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) break;
        DWORD readBytes = 0;
        const DWORD want = std::min<DWORD>(avail, sizeof(buf));
        if (!ReadFile(pipe, buf, want, &readBytes, nullptr) || readBytes == 0) break;
        if (out.size() < maxBytes) {
            const size_t take = std::min<size_t>(readBytes, maxBytes - out.size());
            out.append(buf, take);
        }
    }
}

struct SpawnedProcess {
    ScopedPseudoConsole hpc;
    ScopedHandle hIn;
    ScopedHandle hOut;
    ScopedHandle hProc;
    ScopedHandle hThread;
    ScopedHandle job;
    bool usingConPty = false;

    void SafeTerminateAndClose() {
        if (hProc.h) {
            TerminateProcess(hProc.h, 1);
        }
        job.Reset();
        hIn.Reset();
        if (usingConPty && hpc.hpc) {
            // Drain any buffered output so ClosePseudoConsole cannot stall on a full output pipe.
            std::string discard;
            DrainPipeNonBlocking(hOut.h, discard, 65536);
            hpc.Reset();
            DrainPipeNonBlocking(hOut.h, discard, 65536);
        }
        hOut.Reset();
        hThread.Reset();
        hProc.Reset();
    }
};

// Primary path: Windows Pseudo Console (ConPTY) — purely in-memory headless virtual console,
// guaranteed never to flash a visible terminal window for the child or any grandchild process.
bool SpawnConPtyProcess(const std::wstring& cmdLine, SpawnedProcess& out) {
    const auto& api = GetConPtyApi();
    if (!api.Available()) return false;

    HANDLE ptyInRead = nullptr;
    HANDLE ptyInWrite = nullptr;
    HANDLE ptyOutRead = nullptr;
    HANDLE ptyOutWrite = nullptr;

    if (!CreatePipe(&ptyInRead, &ptyInWrite, nullptr, 0)) return false;
    if (!CreatePipe(&ptyOutRead, &ptyOutWrite, nullptr, 65536)) {
        CloseHandle(ptyInRead);
        CloseHandle(ptyInWrite);
        return false;
    }

    // Wide virtual console (4096 columns) prevents ConPTY from wrapping long single-line JSON output.
    HPCON rawPc = nullptr;
    const COORD ptySize{4096, 64};
    if (FAILED(api.create(ptySize, ptyInRead, ptyOutWrite, 0, &rawPc)) || !rawPc) {
        CloseHandle(ptyInRead);
        CloseHandle(ptyInWrite);
        CloseHandle(ptyOutRead);
        CloseHandle(ptyOutWrite);
        return false;
    }

    SIZE_T attrBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrBytes);
    std::vector<BYTE> attrBuf(attrBytes);
    auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    if (!InitializeProcThreadAttributeList(attrList, 1, 0, &attrBytes)) {
        api.close(rawPc);
        CloseHandle(ptyInRead);
        CloseHandle(ptyInWrite);
        CloseHandle(ptyOutRead);
        CloseHandle(ptyOutWrite);
        return false;
    }

    if (!UpdateProcThreadAttribute(
            attrList,
            0,
            PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
            rawPc,
            sizeof(HPCON),
            nullptr,
            nullptr)) {
        DeleteProcThreadAttributeList(attrList);
        api.close(rawPc);
        CloseHandle(ptyInRead);
        CloseHandle(ptyInWrite);
        CloseHandle(ptyOutRead);
        CloseHandle(ptyOutWrite);
        return false;
    }

    std::wstring hiddenDesk = GetHiddenCliDesktopName();
    STARTUPINFOEXW siEx{};
    siEx.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    if (!hiddenDesk.empty()) {
        siEx.StartupInfo.lpDesktop = hiddenDesk.data();
    }
    // STARTF_USESTDHANDLES with NULL handles prevents Windows from copying a redirected parent
    // stdout/stdin pipe into the child, ensuring the child binds stdio to the ConPTY pseudo-console.
    siEx.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    siEx.StartupInfo.wShowWindow = SW_HIDE;
    siEx.StartupInfo.hStdInput = nullptr;
    siEx.StartupInfo.hStdOutput = nullptr;
    siEx.StartupInfo.hStdError = nullptr;
    siEx.lpAttributeList = attrList;

    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');
    std::vector<wchar_t> envBlock = BuildHeadlessCliEnvironmentBlock();

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(
        nullptr,
        mutableCmd.data(),
        nullptr,
        nullptr,
        FALSE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
        envBlock.data(),
        nullptr,
        &siEx.StartupInfo,
        &pi);

    DeleteProcThreadAttributeList(attrList);
    CloseHandle(ptyInRead);
    CloseHandle(ptyOutWrite);

    if (!ok) {
        api.close(rawPc);
        CloseHandle(ptyInWrite);
        CloseHandle(ptyOutRead);
        return false;
    }

    CreateKilledJob(out.job);
    if (out.job.h) {
        AssignProcessToJobObject(out.job.h, pi.hProcess);
    }
    ResumeThread(pi.hThread);

    out.hpc.hpc = rawPc;
    out.hIn.h = ptyInWrite;
    out.hOut.h = ptyOutRead;
    out.hProc.h = pi.hProcess;
    out.hThread.h = pi.hThread;
    out.usingConPty = true;
    return true;
}

// Secondary path ONLY if ConPTY is unavailable: off-screen hidden desktop + CREATE_NO_WINDOW.
// Strictly refuses to launch on the visible desktop (no silent fallback to lpDesktop = nullptr).
bool SpawnHiddenDesktopPipeProcess(const std::wstring& cmdLine, SpawnedProcess& out) {
    std::wstring hiddenDesk = GetHiddenCliDesktopName();
    if (hiddenDesk.empty()) {
        return false;
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE stdinRead = nullptr;
    HANDLE stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr;
    HANDLE stdoutWrite = nullptr;

    if (!CreatePipe(&stdinRead, &stdinWrite, &sa, 0)) return false;
    if (!CreatePipe(&stdoutRead, &stdoutWrite, &sa, 0)) {
        CloseHandle(stdinRead);
        CloseHandle(stdinWrite);
        return false;
    }

    SetHandleInformation(stdinWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.lpDesktop = hiddenDesk.data();
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = stdinRead;
    si.hStdOutput = stdoutWrite;
    si.hStdError = stdoutWrite;

    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');
    std::vector<wchar_t> envBlock = BuildHeadlessCliEnvironmentBlock();

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(
        nullptr,
        mutableCmd.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
        envBlock.data(),
        nullptr,
        &si,
        &pi);

    CloseHandle(stdinRead);
    CloseHandle(stdoutWrite);

    if (!ok) {
        CloseHandle(stdinWrite);
        CloseHandle(stdoutRead);
        return false;
    }

    CreateKilledJob(out.job);
    if (out.job.h) {
        AssignProcessToJobObject(out.job.h, pi.hProcess);
    }
    ResumeThread(pi.hThread);

    out.hIn.h = stdinWrite;
    out.hOut.h = stdoutRead;
    out.hProc.h = pi.hProcess;
    out.hThread.h = pi.hThread;
    out.usingConPty = false;
    return true;
}

bool SpawnInvisibleProcess(const std::wstring& cmdLine, SpawnedProcess& out) {
    if (SpawnConPtyProcess(cmdLine, out)) return true;
    return SpawnHiddenDesktopPipeProcess(cmdLine, out);
}

bool WriteAllToPipe(HANDLE pipe, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        DWORD written = 0;
        if (!WriteFile(pipe, data.data() + sent, static_cast<DWORD>(data.size() - sent), &written, nullptr) || written == 0) {
            return false;
        }
        sent += written;
    }
    return true;
}

} // namespace

bool RunCommandCaptureStdout(
    const std::wstring& exePath,
    const std::wstring& args,
    int timeoutMs,
    const std::atomic<bool>& stop,
    std::string& outStdout,
    DWORD& outExitCode) {
    outStdout.clear();
    outExitCode = 1;
    if (IsBlockedAiExecutable(exePath)) {
        return false;
    }

    std::wstring cmd = L"\"" + exePath + L"\"";
    if (!args.empty()) {
        cmd += L" " + args;
    }

    SpawnedProcess proc;
    if (!SpawnInvisibleProcess(cmd, proc)) {
        return false;
    }

    // In pipe mode close stdin immediately so non-interactive tools never wait on input.
    // In ConPTY mode keep stdin pipe open until process exit so conhost stays attached cleanly.
    if (!proc.usingConPty) {
        proc.hIn.Reset();
    }

    constexpr size_t kMaxCaptureBytes = 512 * 1024;
    std::string rawOut;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    char buf[4096];

    while (!stop.load()) {
        DWORD avail = 0;
        if (PeekNamedPipe(proc.hOut.h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD readBytes = 0;
            const DWORD want = std::min<DWORD>(avail, sizeof(buf));
            if (ReadFile(proc.hOut.h, buf, want, &readBytes, nullptr) && readBytes > 0) {
                rawOut.append(buf, readBytes);
                if (rawOut.size() > kMaxCaptureBytes) break;
                continue;
            }
        }

        const DWORD waitRes = WaitForSingleObject(proc.hProc.h, 15);
        if (waitRes == WAIT_OBJECT_0) {
            GetExitCodeProcess(proc.hProc.h, &outExitCode);
            DrainPipeNonBlocking(proc.hOut.h, rawOut, kMaxCaptureBytes);
            if (proc.usingConPty) {
                // Allow headless conhost a brief flush, then close HPCON and drain remaining bytes.
                for (int flushPass = 0; flushPass < 4; ++flushPass) {
                    Sleep(10);
                    const size_t before = rawOut.size();
                    DrainPipeNonBlocking(proc.hOut.h, rawOut, kMaxCaptureBytes);
                    if (rawOut.size() == before) break;
                }
                proc.hpc.Reset();
                DrainPipeNonBlocking(proc.hOut.h, rawOut, kMaxCaptureBytes);
                outStdout = StripAnsiEscapeSequences(rawOut);
            } else {
                outStdout = std::move(rawOut);
            }
            return true;
        }

        if (std::chrono::steady_clock::now() >= deadline) {
            proc.SafeTerminateAndClose();
            return false;
        }
    }

    proc.SafeTerminateAndClose();
    return false;
}

bool RunCodexAppServerRpc(
    const std::wstring& codexExePath,
    int timeoutMs,
    const std::atomic<bool>& stop,
    std::string& outRateLimitsLine,
    std::wstring& outError) {
    outRateLimitsLine.clear();
    outError.clear();
    if (IsBlockedAiExecutable(codexExePath)) {
        outError = L"Исполняемый файл заблокирован";
        return false;
    }

    const std::wstring cmd = L"\"" + codexExePath + L"\" app-server --listen stdio://";
    SpawnedProcess proc;
    if (!SpawnInvisibleProcess(cmd, proc)) {
        outError = L"Не удалось запустить codex app-server";
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    const char* lineEnd = proc.usingConPty ? "\r\n" : "\n";

    const std::string initReq =
        std::string("{\"method\":\"initialize\",\"id\":1,\"params\":{\"clientInfo\":{\"name\":\"tamado\",\"version\":\"") + kAppVersionUtf8 + "\"}}}" +
        lineEnd;
    if (!WriteAllToPipe(proc.hIn.h, initReq)) {
        outError = L"Ошибка записи initialize";
        proc.SafeTerminateAndClose();
        return false;
    }

    std::string lineBuf;
    char buf[4096];
    bool initialized = false;
    bool sentRead = false;

    auto processLine = [&](const std::string& rawLine) -> bool {
        std::string line = proc.usingConPty ? StripAnsiEscapeSequences(rawLine) : rawLine;
        const size_t firstBrace = line.find('{');
        if (firstBrace != std::string::npos && firstBrace > 0) {
            line.erase(0, firstBrace);
        }
        if (line.empty()) return false;

        JsonValue val;
        if (!ParseJson(line, val) || !val.IsObject()) return false;
        // Ignore echoed JSON-RPC requests and server notifications (only process responses with result/error).
        if (val.Get("method") != nullptr) return false;
        if (val.Get("result") == nullptr && val.Get("error") == nullptr) return false;

        const JsonValue* idVal = val.Get("id");
        if (!idVal || !idVal->IsNumber()) return false;
        const int id = idVal->AsInt(-1);
        if (id == 1 && !initialized) {
            initialized = true;
            const std::string notif = std::string("{\"method\":\"initialized\"}") + lineEnd;
            const std::string readReq = std::string("{\"method\":\"account/rateLimits/read\",\"id\":2}") + lineEnd;
            if (!WriteAllToPipe(proc.hIn.h, notif) || !WriteAllToPipe(proc.hIn.h, readReq)) {
                outError = L"Ошибка записи account/rateLimits/read";
                return true;
            }
            sentRead = true;
        } else if (id == 2 && sentRead) {
            outRateLimitsLine = std::move(line);
            return true;
        }
        return false;
    };

    while (!stop.load()) {
        DWORD avail = 0;
        if (PeekNamedPipe(proc.hOut.h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD readBytes = 0;
            const DWORD want = std::min<DWORD>(avail, sizeof(buf));
            if (ReadFile(proc.hOut.h, buf, want, &readBytes, nullptr) && readBytes > 0) {
                lineBuf.append(buf, readBytes);
                size_t nl = 0;
                while ((nl = lineBuf.find('\n')) != std::string::npos) {
                    std::string line = lineBuf.substr(0, nl);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    lineBuf.erase(0, nl + 1);
                    if (processLine(line)) {
                        proc.SafeTerminateAndClose();
                        return !outRateLimitsLine.empty();
                    }
                }
                continue;
            }
        }

        if (WaitForSingleObject(proc.hProc.h, 15) == WAIT_OBJECT_0) {
            DrainPipeNonBlocking(proc.hOut.h, lineBuf, 256 * 1024);
            size_t nl = 0;
            while ((nl = lineBuf.find('\n')) != std::string::npos) {
                std::string line = lineBuf.substr(0, nl);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                lineBuf.erase(0, nl + 1);
                if (processLine(line)) {
                    proc.SafeTerminateAndClose();
                    return !outRateLimitsLine.empty();
                }
            }
            if (!lineBuf.empty() && processLine(lineBuf)) {
                proc.SafeTerminateAndClose();
                return !outRateLimitsLine.empty();
            }
            proc.SafeTerminateAndClose();
            outError = L"codex app-server завершился раньше ответа";
            return false;
        }

        if (std::chrono::steady_clock::now() >= deadline) {
            proc.SafeTerminateAndClose();
            outError = L"Тайм-аут codex app-server";
            return false;
        }
    }

    proc.SafeTerminateAndClose();
    outError = L"Прервано";
    return false;
}

} // namespace tamado
