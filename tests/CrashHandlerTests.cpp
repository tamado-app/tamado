// Tamado v1.2, Step 2: unit tests for CrashHandler report formatting, privacy sanitization,
// log rotation (max 3 sets), crash-pending marker lifecycle, and recent crash lookup.

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "app/CrashHandler.h"

namespace {

using namespace tamado;
namespace fs = std::filesystem;

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

bool Contains(const std::wstring& haystack, const std::wstring& needle) {
    return haystack.find(needle) != std::wstring::npos;
}

fs::path MakeTempDir(const wchar_t* tag) {
    wchar_t tmp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp);
    fs::path dir = fs::path(tmp) / (std::wstring(L"tamado_crash_test_") + tag + L"_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void TouchFile(const fs::path& p, const std::string& content = "test") {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void SetFileAgeDays(const fs::path& p, int daysAgo) {
    HANDLE h = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER ui{};
    ui.LowPart = nowFt.dwLowDateTime;
    ui.HighPart = nowFt.dwHighDateTime;
    const uint64_t delta = static_cast<uint64_t>(daysAgo) * 24ULL * 60ULL * 60ULL * 10000000ULL;
    ui.QuadPart = (ui.QuadPart > delta) ? (ui.QuadPart - delta) : 0ULL;
    FILETIME oldFt{};
    oldFt.dwLowDateTime = ui.LowPart;
    oldFt.dwHighDateTime = ui.HighPart;
    SetFileTime(h, &oldFt, &oldFt, &oldFt);
    CloseHandle(h);
}

void TestBasenameAndFormatting() {
    Expect(ExtractModuleBasename(L"C:\\Users\\ivan\\AppData\\Local\\Tamado\\Tamado.exe") == L"Tamado.exe",
           "ExtractModuleBasename strips Windows path");
    Expect(ExtractModuleBasename(L"D:/Tools/d2d1.dll") == L"d2d1.dll",
           "ExtractModuleBasename strips forward slashes");
    Expect(ExtractModuleBasename(L"Tamado.exe") == L"Tamado.exe",
           "ExtractModuleBasename preserves plain name");
    Expect(ExtractModuleBasename(L"") == L"<unknown>",
           "ExtractModuleBasename returns <unknown> on empty");

    Expect(FormatExceptionCode(EXCEPTION_ACCESS_VIOLATION) == L"0xC0000005 (ACCESS_VIOLATION)",
           "FormatExceptionCode formats ACCESS_VIOLATION");
    Expect(FormatExceptionCode(EXCEPTION_STACK_OVERFLOW) == L"0xC00000FD (STACK_OVERFLOW)",
           "FormatExceptionCode formats STACK_OVERFLOW");
    Expect(FormatExceptionCode(0xE06D7363u) == L"0xE06D7363 (MSVC_CPP_EXCEPTION)",
           "FormatExceptionCode formats C++ exception");
    Expect(FormatExceptionCode(0x12345678u) == L"0x12345678",
           "FormatExceptionCode formats unknown code as hex");

    AppOptions cfg;
    cfg.renderer = RendererMode::GdiOnly;
    cfg.batteriesEnabled = true;
    cfg.logitechHidppEnabled = true;
    cfg.wirelessHidEnabled = true;
    cfg.appleBleEnabled = false;
    cfg.aiQuotasEnabled = false;
    const uint32_t flags = BuildCrashModuleFlags(cfg);
    const std::wstring flagStr = FormatCrashModuleFlags(flags);
    Expect(Contains(flagStr, L"batteries") && Contains(flagStr, L"logitech_hidpp") && Contains(flagStr, L"gdi_only"),
           "FormatCrashModuleFlags lists active modules and gdi_only");
    Expect(!Contains(flagStr, L"d2d_renderer") && !Contains(flagStr, L"apple_ble") && !Contains(flagStr, L"ai_quotas"),
           "FormatCrashModuleFlags omits disabled modules");

    cfg.renderer = RendererMode::FullD2D;
    Expect(Contains(FormatCrashModuleFlags(BuildCrashModuleFlags(cfg)), L"d2d_renderer"),
           "FormatCrashModuleFlags marks d2d_renderer when enabled");
}

void TestReportFormattingAndSanitization() {
    diag::DiagPrivacyContext ctx;
    ctx.userName = L"Иван";
    ctx.computerName = L"DESKTOP-IVANPC";
    ctx.userDomain = L"CORP-DOMAIN";
    ctx.userProfile = L"C:\\Users\\Иван";

    CrashReportData data;
    data.appVersion = L"1.2.0";
    data.portable = true;
    data.osVersion = L"Windows 11 Build 26100.3476 (24H2) host DESKTOP-IVANPC user иван";
    data.timestampLocal = L"2026-12-23 21:30:00";
    data.exceptionCode = EXCEPTION_ACCESS_VIOLATION;
    data.hasAccessViolationOp = true;
    data.accessViolationOp = 0;
    data.accessViolationNearNull = true;
    data.faultModule = L"C:\\Users\\Иван\\Downloads\\Tamado\\Tamado.exe";
    data.faultRva = 0x1A2B0;
    data.hasFaultModule = true;
    data.moduleFlags = kCrashModSensors | kCrashModBatteries | kCrashModAudio;
    data.dumpWritten = true;
    data.dumpFileName = L"C:\\Users\\Иван\\AppData\\Local\\Tamado\\logs\\crash-20261223-213000.dmp";
    data.stack = {
        {L"C:\\Users\\Иван\\Tamado.exe", 0x1A2B0, true},
        {L"C:\\Windows\\System32\\d2d1.dll", 0x45F00, true},
        {L"\\\\fileserver\\share\\plugin.dll", 0x100, true},
        {L"<unknown>", 0, false},
    };

    const std::wstring report = FormatCrashReport(data, ctx);
    Expect(Contains(report, L"Tamado 1.2.0 (portable, x64)"), "Report includes app version and mode");
    Expect(Contains(report, L"0xC0000005 (ACCESS_VIOLATION) [read near-null]"), "Report includes exception detail");
    Expect(Contains(report, L"Fault: Tamado.exe+0x1A2B0"), "Report keeps fault basename and RVA");
    Expect(Contains(report, L"  #00 Tamado.exe+0x1A2B0"), "Report keeps stack frame 0");
    Expect(Contains(report, L"  #01 d2d1.dll+0x45F00"), "Report keeps stack frame 1");
    Expect(Contains(report, L"  #02 plugin.dll+0x100"), "Report strips UNC path from stack module");
    Expect(Contains(report, L"Minidump: crash-20261223-213000.dmp (MiniDumpNormal)"), "Report keeps dump basename only");

    // Zero privacy leaks: username, profile path, computer name, domain, absolute paths.
    Expect(!Contains(report, L"Иван") && !Contains(report, L"иван"), "Report leaks no Cyrillic username");
    Expect(!Contains(report, L"DESKTOP-IVANPC"), "Report leaks no computer name");
    Expect(!Contains(report, L"CORP-DOMAIN"), "Report leaks no domain name");
    Expect(!Contains(report, L"C:\\Users"), "Report leaks no user profile path");
    Expect(!Contains(report, L"C:\\Windows"), "Report leaks no absolute module path");
    Expect(!Contains(report, L"\\\\fileserver"), "Report leaks no UNC path");

    // Direct sanitization check on free-form text with tokens and arbitrary drive paths.
    const std::wstring dirty =
        L"Crash at D:\\SecretProject\\bin\\app.exe for C:\\Users\\Alice\\file.txt "
        L"token=sk-1234567890abcdefghijklmnop Bearer eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9 "
        L"unc \\\\corp-nas\\private\\dump.bin host DESKTOP-IVANPC domain CORP-DOMAIN";
    const std::wstring clean = SanitizeCrashText(dirty, ctx);
    Expect(!Contains(clean, L"D:\\SecretProject"), "SanitizeCrashText removes arbitrary drive path");
    Expect(!Contains(clean, L"Alice"), "SanitizeCrashText removes \\Users\\<name> segment");
    Expect(!Contains(clean, L"sk-1234567890"), "SanitizeCrashText removes API key");
    Expect(!Contains(clean, L"eyJhbGci"), "SanitizeCrashText removes JWT bearer token");
    Expect(!Contains(clean, L"corp-nas"), "SanitizeCrashText removes UNC path");
    Expect(!Contains(clean, L"DESKTOP-IVANPC"), "SanitizeCrashText removes PC name");
    Expect(!Contains(clean, L"CORP-DOMAIN"), "SanitizeCrashText removes domain name");
}

void TestRotation() {
    const fs::path dir = MakeTempDir(L"rotate");
    const std::vector<std::wstring> stems = {
        L"crash-20261220-100000",
        L"crash-20261221-100000",
        L"crash-20261222-100000",
        L"crash-20261223-090000",
        L"crash-20261223-100000",
        L"crash-20261223-110000",
    };
    for (const auto& s : stems) {
        TouchFile(dir / (s + L".log"), "log");
        TouchFile(dir / (s + L".dmp"), "dmp");
    }
    // Also add an unrelated file (must survive) and an orphaned old dump (must be pruned).
    TouchFile(dir / L"notes.txt", "keep");
    TouchFile(dir / L"crash-20261219-000000.dmp", "orphan");

    const size_t removed = PruneCrashLogs(dir.wstring(), 3);
    Expect(removed == 7, "PruneCrashLogs deletes 3 old logs + 3 old dumps + 1 orphan dump");

    for (size_t i = 0; i < 3; ++i) {
        Expect(!fs::exists(dir / (stems[i] + L".log")), "Old log removed");
        Expect(!fs::exists(dir / (stems[i] + L".dmp")), "Old dump removed");
    }
    for (size_t i = 3; i < 6; ++i) {
        Expect(fs::exists(dir / (stems[i] + L".log")), "Newest 3 logs kept");
        Expect(fs::exists(dir / (stems[i] + L".dmp")), "Newest 3 dumps kept");
    }
    Expect(!fs::exists(dir / L"crash-20261219-000000.dmp"), "Orphan dump removed");
    Expect(fs::exists(dir / L"notes.txt"), "Unrelated file preserved");

    std::error_code ec;
    fs::remove_all(dir, ec);
}

void TestPendingMarkerAndRecentLookup() {
    const fs::path dir = MakeTempDir(L"pending");
    const std::wstring dirW = dir.wstring();

    // Unsafe names must be rejected.
    Expect(!WritePendingCrashMarker(dirW, L"..\\evil.log"), "Rejects path traversal in marker");
    Expect(!WritePendingCrashMarker(dirW, L"C:\\temp\\crash-20261223-120000.log"), "Rejects full path in marker");
    Expect(!WritePendingCrashMarker(dirW, L"notes.txt"), "Rejects non-crash filename in marker");

    // Valid marker lifecycle: write -> take once -> second take returns empty.
    const std::wstring validName = L"crash-20261223-210000.log";
    TouchFile(dir / validName, "crash body");
    Expect(WritePendingCrashMarker(dirW, validName), "Writes valid pending crash marker");
    const std::wstring taken = TakePendingCrashLog(dirW);
    Expect(taken == (dir / validName).wstring(), "TakePendingCrashLog returns full path to existing log");
    Expect(TakePendingCrashLog(dirW).empty(), "TakePendingCrashLog is strictly one-shot");

    // Marker pointing to deleted file returns empty and cleans up marker.
    Expect(WritePendingCrashMarker(dirW, L"crash-20261223-220000.log"), "Writes marker for missing file");
    Expect(TakePendingCrashLog(dirW).empty(), "Missing crash log yields empty path");
    Expect(!fs::exists(dir / L"crash-pending"), "Marker deleted even when log file is missing");

    // Recent crash lookup (7-day window).
    const fs::path oldLog = dir / L"crash-20261201-080000.log";
    TouchFile(oldLog, "old");
    SetFileAgeDays(oldLog, 10);
    // Remove validName temporarily to verify oldLog alone is ignored.
    std::error_code ec;
    fs::remove(dir / validName, ec);
    Expect(FindRecentCrashLog(dirW, 7).empty(), "FindRecentCrashLog ignores crashes older than 7 days");

    const fs::path freshLog = dir / L"crash-20261223-211500.log";
    TouchFile(freshLog, "fresh");
    SetFileAgeDays(freshLog, 2);
    Expect(FindRecentCrashLog(dirW, 7) == freshLog.wstring(), "FindRecentCrashLog finds crash within 7 days");

    fs::remove_all(dir, ec);
}

} // namespace

int main() {
    TestBasenameAndFormatting();
    TestReportFormattingAndSanitization();
    TestRotation();
    TestPendingMarkerAndRecentLookup();

    if (g_failures == 0) {
        std::cout << "[PASS] CrashHandlerTests (all assertions passed)\n";
        return 0;
    }
    std::cerr << "[FAIL] CrashHandlerTests: " << g_failures << " failure(s)\n";
    return 1;
}
