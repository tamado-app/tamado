#pragma once

// Shared by TamadoSetup.exe and Tamado.exe: where to install, how to wait for a running copy, how the
// portable update and the uninstall clean-up work, and the small update log. Depends on Win32 only.

#include <windows.h>

#include <string>
#include <string_view>

namespace tamado {

// ---- install folder and autostart -----------------------------------------------------------------

struct InstallDirCandidates {
    std::wstring explicitDir;    // --install-dir
    std::wstring runningExe;     // image of the --wait-pid process, resolved before it exits
    std::wstring registeredDir;  // InstallLocation of the uninstall key
    bool registeredHasExe = false;
    std::wstring defaultDir;     // %LOCALAPPDATA%\Tamado
};
// v1.0 starts the updater without --install-dir: the folder of the copy being updated wins, then the
// registered one, and only then the default. Otherwise a second copy appears.
std::wstring ChooseInstallDir(const InstallDirCandidates& c);

enum class AutoStartChange { None, Write, Remove };
// Silent update: an existing entry is re-pointed to the installed exe, a missing one stays missing.
// Setup window: the check box decides, unchecking removes the old entry.
AutoStartChange DecideAutoStart(bool silent, bool checkBox, bool entryExists, bool touchRegistry);

enum class AutoStartTarget { Off, ThisExe, OtherExe };
// `command`: the HKCU Run value (empty = no entry), quoted or not, with or without arguments.
AutoStartTarget ClassifyAutoStart(const std::wstring& command, const std::wstring& exePath);

std::wstring TrimDir(std::wstring dir);                      // no trailing separators ("D:\" stays "D:\")
bool SamePath(std::wstring_view a, std::wstring_view b);     // case-insensitive, trailing separators ignored
std::wstring DirOf(const std::wstring& path);
std::wstring QuoteArg(const std::wstring& arg);              // CommandLineToArgvW-safe quoting

// ---- the running copy -------------------------------------------------------------------------------

std::wstring ProcessImagePath(HANDLE process);
bool IsTamadoImage(const std::wstring& path);                // file name is Tamado.exe

// Owns the process handle from before the wait, so a reused PID is never confused with Tamado.
class TamadoProcess {
public:
    static TamadoProcess FromPid(DWORD pid);
    static TamadoProcess FromControllerWindow();             // the single running copy of this session
    TamadoProcess() = default;
    ~TamadoProcess();
    TamadoProcess(TamadoProcess&& o) noexcept;
    TamadoProcess& operator=(TamadoProcess&& o) noexcept;
    TamadoProcess(const TamadoProcess&) = delete;
    TamadoProcess& operator=(const TamadoProcess&) = delete;

    explicit operator bool() const { return handle_ != nullptr; }
    const std::wstring& Path() const { return path_; }
    void RequestClose() const;                               // WM_CLOSE to its controller window
    // Waits for the process itself (its window disappears long before the exit); after `waitMs` ends it,
    // but only when the image is Tamado.exe. True when the process is gone.
    bool WaitOrTerminate(DWORD waitMs) const;

private:
    HANDLE handle_ = nullptr;
    HWND window_ = nullptr;
    std::wstring path_;
};

// Moves `newFile` over `target`; a locked target (Windows lets a running exe be renamed) is moved aside to
// "<target>.old" first. On failure the old file is back in place.
bool ReplaceExe(const std::wstring& newFile, const std::wstring& target, int attempts = 15, DWORD pauseMs = 200);

// ---- uninstall clean-up and portable update ---------------------------------------------------------

// Command line for the hidden cmd.exe that deletes the exe once this process has exited.
std::wstring BuildUninstallCleanupCommand(const std::wstring& exePath, const std::wstring& exeDir,
                                          const std::wstring& dataDir, bool deleteUserData);

struct PortableUpdateScript {
    DWORD pid = 0;
    std::wstring zipPath;
    std::wstring targetExe;
    std::wstring workDir;      // temp folder of the update
    std::wstring startedFlag;  // created by the first line: Tamado exits only after PowerShell really runs
    std::wstring logPath;      // may be empty
    int waitSeconds = 30;
    int replaceAttempts = 15;  // 400 ms apart, then the locked exe is renamed
};
// Whatever goes wrong, the script ends by starting the new or the previous exe.
std::wstring BuildPortableUpdateScript(const PortableUpdateScript& p);

// ---- update.log --------------------------------------------------------------------------------------

// "<data>\logs\update.log": fixed messages and error codes, no paths or names.
std::wstring UpdateLogPath(const std::wstring& dataDir);
void AppendUpdateLog(const std::wstring& logPath, bool error, const std::wstring& message);
// The text of the last line when it is an error the user has not been told about yet.
bool PendingUpdateError(std::string_view logText, std::wstring& message);
// Reads the log, returns the pending error once and marks it as shown.
std::wstring TakePendingUpdateError(const std::wstring& logPath);

} // namespace tamado
