#pragma once

// Lightweight unhandled-exception crash reporter (0% CPU and ~0 MB RAM while idle).
// On a fatal crash, writes a sanitized text report (`crash-YYYYMMDD-HHMMSS.log`),
// a compact MiniDumpNormal (`crash-YYYYMMDD-HHMMSS.dmp` via System32 dbghelp.dll),
// rotates old reports (keeps at most 3), and leaves a `crash-pending` marker so the
// next startup can show a calm one-shot notification.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "app/AppConfig.h"
#include "diag/DiagSanitize.h"

namespace tamado {

enum CrashModuleBits : uint32_t {
    kCrashModNone          = 0u,
    kCrashModSensors       = 1u << 0,
    kCrashModBatteries     = 1u << 1,
    kCrashModLogitechHidpp = 1u << 2,
    kCrashModWirelessHid   = 1u << 3,
    kCrashModWirelessExp   = 1u << 4,
    kCrashModAppleBle      = 1u << 5,
    kCrashModAudio         = 1u << 6,
    kCrashModMedia         = 1u << 7,
    kCrashModCamera        = 1u << 8,
    kCrashModRadios        = 1u << 9,
    kCrashModAiQuotas      = 1u << 10,
    kCrashModD2dRenderer   = 1u << 11,
    kCrashModMultiMonitor  = 1u << 12,
    kCrashModUpdates       = 1u << 13,
    kCrashModTwsRfcomm     = 1u << 14,
};

struct CrashStackFrame {
    std::wstring moduleName; // basename only, e.g. "Tamado.exe" or "<unknown>"
    uint64_t rva = 0;        // offset relative to module base
    bool hasModule = false;
};

struct CrashReportData {
    std::wstring appVersion;
    bool portable = false;
    std::wstring osVersion;      // e.g. "Windows 11 Build 26100.3476 (24H2)"
    std::wstring timestampLocal; // YYYY-MM-DD HH:MM:SS
    uint32_t exceptionCode = 0;
    uint32_t accessViolationOp = 0; // 0=read, 1=write, 8=execute
    bool hasAccessViolationOp = false;
    bool accessViolationNearNull = false;
    std::wstring faultModule;
    uint64_t faultRva = 0;
    bool hasFaultModule = false;
    uint32_t moduleFlags = 0;
    bool dumpWritten = false;
    std::wstring dumpFileName; // basename only
    std::vector<CrashStackFrame> stack;
};

inline constexpr size_t kMaxKeptCrashReports = 3;
inline constexpr int kDiagRecentCrashDays = 7;

// Pure helpers (unit-tested in V12Stage2Tests / Audit tests).
std::wstring GetCrashLogsDir(const std::wstring& dataDir);
std::wstring ExtractModuleBasename(std::wstring_view fullPath);
std::wstring FormatExceptionCode(uint32_t code);
std::wstring FormatCrashModuleFlags(uint32_t flags);
uint32_t BuildCrashModuleFlags(const AppOptions& opts);

// Sanitizes a crash report string: removes username, profile path, PC/domain names,
// tokens/secrets, and any remaining absolute filesystem paths.
std::wstring SanitizeCrashText(std::wstring_view text, const diag::DiagPrivacyContext& ctx);

// Formats a complete, privacy-sanitized crash report ready to be saved as UTF-8.
std::wstring FormatCrashReport(const CrashReportData& data, const diag::DiagPrivacyContext& ctx);

// Keeps at most `maxKeep` newest crash report sets (`crash-*.log` + matching `.dmp`)
// and removes older/orphaned crash files. Returns count of removed files.
size_t PruneCrashLogs(const std::wstring& logsDir, size_t maxKeep = kMaxKeptCrashReports);

// Writes `crash-pending` containing only the validated basename of the crash log.
bool WritePendingCrashMarker(const std::wstring& logsDir, std::wstring_view crashLogFileName);

// Reads and removes `crash-pending`. Returns full path to the crash log if it exists
// inside `logsDir`, otherwise an empty string.
std::wstring TakePendingCrashLog(const std::wstring& logsDir);

// Finds the newest `crash-*.log` in `logsDir` modified within `maxAgeDays` days.
// Returns full path or empty string if none qualifies.
std::wstring FindRecentCrashLog(const std::wstring& logsDir, int maxAgeDays = kDiagRecentCrashDays);

// Process-wide unhandled exception filter setup (call once near startup).
void InstallCrashHandler(const std::wstring& dataDir, bool portable, uint32_t initialModuleFlags = 0);
void UpdateCrashModuleFlags(uint32_t flags);
void UninstallCrashHandler();

} // namespace tamado
