#include "app/InstallLogic.h"

#include <algorithm>
#include <cwchar>
#include <utility>

#include "app/AppInfo.h"
#include "app/SystemPaths.h"

namespace tamado {

namespace {

bool EqualsNoCase(std::wstring_view a, std::wstring_view b) {
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(std::max(n, 0)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring FromUtf8(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring PsQuote(const std::wstring& s) {
    std::wstring out = L"'";
    for (const wchar_t c : s) {
        if (c == L'\'') out += L'\'';
        out += c;
    }
    return out + L"'";
}

bool Exists(const std::wstring& path) {
    return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

constexpr std::string_view kErrorTag = " ERROR ";
constexpr DWORD kMaxLogBytes = 64 * 1024;

std::string ReadSmallFile(const std::wstring& path) {
    std::string text;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return text;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart <= 1024 * 1024) {
        text.resize(static_cast<size_t>(size.QuadPart));
        DWORD got = 0;
        if (!ReadFile(f, text.data(), static_cast<DWORD>(text.size()), &got, nullptr)) got = 0;
        text.resize(got);
    }
    CloseHandle(f);
    return text;
}

} // namespace

// ---- install folder and autostart -----------------------------------------------------------------

std::wstring TrimDir(std::wstring dir) {
    while (dir.size() > 3 && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
    return dir;
}

bool SamePath(std::wstring_view a, std::wstring_view b) {
    return EqualsNoCase(TrimDir(std::wstring(a)), TrimDir(std::wstring(b)));
}

std::wstring DirOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    return slash == 2 && path[1] == L':' ? path.substr(0, 3) : path.substr(0, slash);
}

std::wstring QuoteArg(const std::wstring& arg) {
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
        } else {
            if (c == L'"') out.append(slashes + 1, L'\\');
            slashes = 0;
        }
        out += c;
    }
    out.append(slashes, L'\\');  // "D:\" must not escape the closing quote
    return out + L"\"";
}

std::wstring ChooseInstallDir(const InstallDirCandidates& c) {
    if (!c.explicitDir.empty()) return TrimDir(c.explicitDir);
    if (IsTamadoImage(c.runningExe)) {
        const std::wstring dir = DirOf(c.runningExe);
        if (!dir.empty()) return dir;
    }
    if (!c.registeredDir.empty() && c.registeredHasExe) return TrimDir(c.registeredDir);
    return TrimDir(c.defaultDir);
}

AutoStartChange DecideAutoStart(bool silent, bool checkBox, bool entryExists, bool touchRegistry) {
    if (!touchRegistry) return AutoStartChange::None;
    if (silent) return entryExists ? AutoStartChange::Write : AutoStartChange::None;
    if (checkBox) return AutoStartChange::Write;
    return entryExists ? AutoStartChange::Remove : AutoStartChange::None;
}

AutoStartTarget ClassifyAutoStart(const std::wstring& command, const std::wstring& exePath) {
    if (command.find_first_not_of(L' ') == std::wstring::npos) return AutoStartTarget::Off;
    std::wstring target;
    if (command.front() == L'"') {
        target = command.substr(1, command.find(L'"', 1) - 1);
    } else {
        target = command;
        if (!SamePath(target, exePath) && target.size() > exePath.size() && target[exePath.size()] == L' ') target.resize(exePath.size());
    }
    return SamePath(target, exePath) ? AutoStartTarget::ThisExe : AutoStartTarget::OtherExe;
}

// ---- the running copy -------------------------------------------------------------------------------

std::wstring ProcessImagePath(HANDLE process) {
    std::wstring buf(32768, L'\0');
    DWORD len = static_cast<DWORD>(buf.size());
    if (!process || !QueryFullProcessImageNameW(process, 0, buf.data(), &len)) return {};
    buf.resize(len);
    return buf;
}

bool IsTamadoImage(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return EqualsNoCase(slash == std::wstring::npos ? std::wstring_view(path) : std::wstring_view(path).substr(slash + 1), L"Tamado.exe");
}

TamadoProcess TamadoProcess::FromPid(DWORD pid) {
    TamadoProcess p;
    if (pid == 0 || pid == GetCurrentProcessId()) return p;
    p.handle_ = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p.handle_) p.handle_ = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (p.handle_) p.path_ = ProcessImagePath(p.handle_);
    return p;
}

TamadoProcess TamadoProcess::FromControllerWindow() {
    HWND wnd = FindWindowW(kControllerWindowClass, nullptr);
    if (!wnd) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(wnd, &pid);
    TamadoProcess p = FromPid(pid);
    p.window_ = wnd;
    return p;
}

TamadoProcess::~TamadoProcess() {
    if (handle_) CloseHandle(handle_);
}

TamadoProcess::TamadoProcess(TamadoProcess&& o) noexcept
    : handle_(std::exchange(o.handle_, nullptr)), window_(std::exchange(o.window_, nullptr)), path_(std::move(o.path_)) {}

TamadoProcess& TamadoProcess::operator=(TamadoProcess&& o) noexcept {
    if (this != &o) {
        if (handle_) CloseHandle(handle_);
        handle_ = std::exchange(o.handle_, nullptr);
        window_ = std::exchange(o.window_, nullptr);
        path_ = std::move(o.path_);
    }
    return *this;
}

void TamadoProcess::RequestClose() const {
    if (window_) PostMessageW(window_, WM_CLOSE, 0, 0);
}

bool TamadoProcess::WaitOrTerminate(DWORD waitMs) const {
    if (!handle_) return true;
    if (WaitForSingleObject(handle_, waitMs) == WAIT_OBJECT_0) return true;
    if (!IsTamadoImage(path_)) return false;
    TerminateProcess(handle_, 0);
    return WaitForSingleObject(handle_, 3000) == WAIT_OBJECT_0;
}

bool ReplaceExe(const std::wstring& newFile, const std::wstring& target, int attempts, DWORD pauseMs) {
    const auto move = [](const std::wstring& from, const std::wstring& to) {
        return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    };
    for (int i = 0; i < std::max(1, attempts); ++i) {
        if (i > 0) Sleep(pauseMs);
        if (move(newFile, target)) return true;
    }
    const std::wstring old = target + L".old";
    if (!move(target, old)) return false;
    if (move(newFile, target)) {
        DeleteFileW(old.c_str());  // usually still locked: Tamado removes it on its next start
        return true;
    }
    move(old, target);
    return false;
}

// ---- uninstall clean-up and portable update ---------------------------------------------------------

std::wstring BuildUninstallCleanupCommand(const std::wstring& exePath, const std::wstring& exeDir,
                                          const std::wstring& dataDir, bool deleteUserData) {
    const auto q = [](const std::wstring& s) { return L"\"" + s + L"\""; };
    const std::wstring exe = q(exePath);
    // Up to 30 tries a second apart: the exe stays locked until the uninstalling process has exited.
    std::wstring body = L"(for /l %i in (1,1,30) do @if exist " + exe + L" (del /f /q " + exe +
                        L" >nul 2>&1 & if exist " + exe + L" " + q(SystemToolPath(L"PING.EXE")) + L" 127.0.0.1 -n 2 >nul))";
    body += L" & del /f /q " + q(exePath + L".old") + L" >nul 2>&1";
    if (!dataDir.empty()) {
        body += L" & rmdir /s /q " + q(deleteUserData ? dataDir : dataDir + L"\\logs") + L" >nul 2>&1";
    }
    // Without /s: only an empty program folder goes away.
    if (!exeDir.empty()) body += L" & rmdir " + q(exeDir) + L" >nul 2>&1";
    return q(SystemToolPath(L"cmd.exe")) + L" /d /s /c \"" + body + L"\"";
}

std::wstring BuildPortableUpdateScript(const PortableUpdateScript& p) {
    std::wstring s;
    const auto line = [&s](const std::wstring& l) { s += l + L"\r\n"; };
    line(L"$ErrorActionPreference = 'Stop'");
    line(L"[IO.File]::WriteAllText(" + PsQuote(p.startedFlag) + L", 'started')");
    line(L"$target = " + PsQuote(p.targetExe));
    line(L"$zip = " + PsQuote(p.zipPath));
    line(L"$extract = " + PsQuote(p.workDir + L"\\extracted"));
    line(L"$log = " + PsQuote(p.logPath));
    line(L"$new = \"$target.new\"; $old = \"$target.old\"");
    line(L"$stage = 'ожидание выхода'");
    // Only the stage and the exception type are logged: messages contain paths with the user name.
    line(L"function Write-UpdateLog([string]$level, [string]$text) {");
    line(L"  if (-not $log) { return }");
    line(L"  try {");
    line(L"    $null = New-Item -ItemType Directory -Force -Path (Split-Path -Parent $log)");
    line(L"    $stamp = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss', [Globalization.CultureInfo]::InvariantCulture)");
    line(L"    [IO.File]::AppendAllText($log, \"$stamp $level $text`r`n\", [Text.UTF8Encoding]::new($false))");
    line(L"  } catch { }");
    line(L"}");
    line(L"try {");
    line(L"  $proc = Get-Process -Id " + std::to_wstring(p.pid) + L" -ErrorAction SilentlyContinue");
    line(L"  if ($proc -and -not $proc.WaitForExit(" + std::to_wstring(p.waitSeconds * 1000) + L")) {");
    line(L"    if ($proc.Path -eq $target) { Stop-Process -Id $proc.Id -Force; $null = $proc.WaitForExit(3000) }");
    line(L"  }");
    line(L"  $stage = 'распаковка'");
    line(L"  if (Test-Path -LiteralPath $extract) { Remove-Item -Recurse -Force -LiteralPath $extract }");
    line(L"  Add-Type -AssemblyName System.IO.Compression.FileSystem");
    line(L"  [IO.Compression.ZipFile]::ExtractToDirectory($zip, $extract)");
    line(L"  $found = Get-ChildItem -LiteralPath $extract -Filter 'Tamado.exe' -Recurse | Select-Object -First 1");
    line(L"  if (-not $found) { throw [IO.FileNotFoundException]::new('Tamado.exe') }");
    line(L"  $stage = 'замена Tamado.exe'");
    line(L"  Copy-Item -LiteralPath $found.FullName -Destination $new -Force");
    line(L"  $done = $false");
    line(L"  for ($i = 0; $i -lt " + std::to_wstring(p.replaceAttempts) + L" -and -not $done; $i++) {");
    line(L"    try { Move-Item -LiteralPath $new -Destination $target -Force; $done = $true } catch { Start-Sleep -Milliseconds 400 }");
    line(L"  }");
    line(L"  if (-not $done) {");  // a running exe can be renamed, not overwritten
    line(L"    Move-Item -LiteralPath $target -Destination $old -Force");
    line(L"    Move-Item -LiteralPath $new -Destination $target -Force");
    line(L"  }");
    line(L"  Write-UpdateLog 'INFO' 'портативное обновление установлено'");
    line(L"} catch {");
    line(L"  Write-UpdateLog 'ERROR' \"портативное обновление, шаг «$stage»: $($_.Exception.GetType().Name)\"");
    line(L"} finally {");
    line(L"  if (-not (Test-Path -LiteralPath $target) -and (Test-Path -LiteralPath $old)) {");
    line(L"    Move-Item -LiteralPath $old -Destination $target -Force -ErrorAction SilentlyContinue");
    line(L"  }");
    line(L"  if (Test-Path -LiteralPath $target) { Start-Process -FilePath $target -WorkingDirectory (Split-Path -Parent $target) }");
    line(L"  foreach ($f in @($new, $extract, $zip)) { Remove-Item -Recurse -Force -LiteralPath $f -ErrorAction SilentlyContinue }");
    line(L"}");
    return s;
}

// ---- update.log --------------------------------------------------------------------------------------

std::wstring UpdateLogPath(const std::wstring& dataDir) {
    return dataDir.empty() ? std::wstring{} : TrimDir(dataDir) + L"\\logs\\update.log";
}

void AppendUpdateLog(const std::wstring& logPath, bool error, const std::wstring& message) {
    if (logPath.empty()) return;
    const std::wstring logs = DirOf(logPath);
    CreateDirectoryW(DirOf(logs).c_str(), nullptr);
    CreateDirectoryW(logs.c_str(), nullptr);
    HANDLE f = CreateFileW(logPath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    const bool tooBig = GetFileSizeEx(f, &size) && size.QuadPart > kMaxLogBytes;
    if (tooBig) SetEndOfFile(f);  // the pointer is at 0: start over
    else SetFilePointer(f, 0, nullptr, FILE_END);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t stamp[32]{};
    swprintf_s(stamp, L"%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const std::string text = ToUtf8(std::wstring(stamp) + (error ? L" ERROR " : L" INFO ") + message + L"\r\n");
    DWORD written = 0;
    WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(f);
}

bool PendingUpdateError(std::string_view logText, std::wstring& message) {
    message.clear();
    while (!logText.empty() && (logText.back() == '\n' || logText.back() == '\r' || logText.back() == ' ')) logText.remove_suffix(1);
    const size_t nl = logText.find_last_of('\n');
    const std::string_view last = nl == std::string_view::npos ? logText : logText.substr(nl + 1);
    const size_t tag = last.find(kErrorTag);
    if (tag == std::string_view::npos) return false;
    message = FromUtf8(last.substr(tag + kErrorTag.size()));
    return !message.empty();
}

std::wstring TakePendingUpdateError(const std::wstring& logPath) {
    std::wstring message;
    if (logPath.empty() || !Exists(logPath) || !PendingUpdateError(ReadSmallFile(logPath), message)) return {};
    AppendUpdateLog(logPath, false, L"сообщение об ошибке показано");
    return message;
}

} // namespace tamado
