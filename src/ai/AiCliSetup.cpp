#include "ai/AiCliSetup.h"

#include <algorithm>
#include <vector>
#include <wincrypt.h>

#include "ai/AiQuotaLogic.h"

namespace tamado {

namespace {

bool FileExistsW(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring GetEnvW(const wchar_t* name) {
    wchar_t buf[32768]{};
    const DWORD len = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf)) return {};
    return std::wstring(buf, len);
}

std::wstring DirectoryOf(const std::wstring& filePath) {
    const size_t pos = filePath.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? std::wstring() : filePath.substr(0, pos);
}

std::wstring EscapePowerShellSingleQuoted(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size() + 8);
    for (wchar_t ch : text) {
        if (ch == L'\'') {
            out += L"''";
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::wstring FindPowerShellHost() {
    wchar_t found[MAX_PATH]{};
    if (SearchPathW(nullptr, L"pwsh.exe", nullptr, static_cast<DWORD>(std::size(found)), found, nullptr) > 0) {
        return found;
    }
    if (SearchPathW(nullptr, L"powershell.exe", nullptr, static_cast<DWORD>(std::size(found)), found, nullptr) > 0) {
        return found;
    }
    return L"powershell.exe";
}

} // namespace

std::wstring FindAgyCliPath() {
    wchar_t found[MAX_PATH]{};
    const DWORD length = SearchPathW(nullptr, L"agy.exe", nullptr, static_cast<DWORD>(std::size(found)), found, nullptr);
    if (length > 0 && length < std::size(found)) {
        return found;
    }
    const std::wstring localApp = GetEnvW(L"LOCALAPPDATA");
    if (!localApp.empty()) {
        for (const wchar_t* suffix : {L"\\agy\\bin\\agy.exe", L"\\Programs\\Antigravity\\bin\\agy.exe"}) {
            const auto path = localApp + suffix;
            if (FileExistsW(path)) return path;
        }
    }
    return {};
}

std::wstring FindCodexInExtensionsRoot(const std::wstring& extensionsDir) {
    if (extensionsDir.empty()) return {};
    const std::wstring pattern = extensionsDir + L"\\openai.chatgpt-*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return {};

    std::vector<std::wstring> matches;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            matches.emplace_back(fd.cFileName);
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);

    // Prefer the highest version directory name (lexicographically descending works well for semver folders).
    std::sort(matches.begin(), matches.end(), std::greater<std::wstring>());

    static constexpr const wchar_t* kRelBins[] = {
        L"\\bin\\windows-x86_64\\codex.exe",
        L"\\bin\\windows-aarch64\\codex.exe",
        L"\\bin\\x86_64-pc-windows-msvc\\codex.exe",
        L"\\bin\\codex.exe"
    };
    for (const auto& dirName : matches) {
        for (const wchar_t* rel : kRelBins) {
            const std::wstring candidate = extensionsDir + L"\\" + dirName + rel;
            if (FileExistsW(candidate)) {
                return candidate;
            }
        }
    }
    return {};
}

std::wstring FindCodexCliPath() {
    wchar_t found[MAX_PATH]{};
    if (SearchPathW(nullptr, L"codex.exe", nullptr, static_cast<DWORD>(std::size(found)), found, nullptr) > 0) {
        return found;
    }

    const std::wstring localApp = GetEnvW(L"LOCALAPPDATA");
    if (!localApp.empty()) {
        for (const wchar_t* suffix : {
                L"\\Programs\\OpenAI\\Codex\\bin\\codex.exe",
                L"\\codex\\bin\\codex.exe",
                L"\\OpenAI\\Codex\\bin\\codex.exe"
            }) {
            const std::wstring full = localApp + suffix;
            if (FileExistsW(full)) {
                return full;
            }
        }
    }

    std::vector<std::wstring> npmDirs;
    for (const wchar_t* wrapper : {L"codex.cmd", L"codex.ps1"}) {
        if (SearchPathW(nullptr, wrapper, nullptr, static_cast<DWORD>(std::size(found)), found, nullptr) > 0) {
            npmDirs.push_back(DirectoryOf(found));
        }
    }
    const std::wstring appData = GetEnvW(L"APPDATA");
    if (!appData.empty()) {
        npmDirs.push_back(appData + L"\\npm");
    }

    static constexpr const wchar_t* kNpmCandidates[] = {
        L"\\node_modules\\@openai\\codex\\node_modules\\@openai\\codex-win32-x64\\vendor\\x86_64-pc-windows-msvc\\bin\\codex.exe",
        L"\\node_modules\\@openai\\codex\\node_modules\\@openai\\codex-win32-arm64\\vendor\\aarch64-pc-windows-msvc\\bin\\codex.exe",
        L"\\node_modules\\@openai\\codex\\vendor\\x86_64-pc-windows-msvc\\bin\\codex.exe"
    };
    for (const auto& base : npmDirs) {
        if (base.empty()) continue;
        for (const wchar_t* rel : kNpmCandidates) {
            const std::wstring full = base + rel;
            if (FileExistsW(full)) {
                return full;
            }
        }
    }

    // Check bundled codex.exe shipped inside official VS Code / Cursor / Windsurf / Antigravity extensions.
    const std::wstring userProfile = GetEnvW(L"USERPROFILE");
    if (!userProfile.empty()) {
        for (const wchar_t* extSub : {
                L"\\.vscode\\extensions",
                L"\\.cursor\\extensions",
                L"\\.windsurf\\extensions",
                L"\\.antigravity\\extensions"
            }) {
            const std::wstring foundExt = FindCodexInExtensionsRoot(userProfile + extSub);
            if (!foundExt.empty()) {
                return foundExt;
            }
        }
    }

    return {};
}

bool HasAnySupportedAiCliInstalled() {
    if (!FindCodexCliPath().empty() || !FindAgyCliPath().empty()) {
        return true;
    }
    wchar_t found[MAX_PATH]{};
    return SearchPathW(nullptr, L"opencode.exe", nullptr, static_cast<DWORD>(std::size(found)), found, nullptr) > 0;
}

std::wstring BuildAiCliSetupPowerShellScript(
    const std::string& providerId,
    const std::wstring& existingExePath,
    bool installMode) {
    if (IsBlockedAiProviderId(providerId) || IsBlockedAiExecutable(existingExePath)) {
        return {};
    }

    if (providerId == "antigravity") {
        if (installMode || existingExePath.empty()) {
            return L"$ErrorActionPreference = 'Stop'; "
                   L"Write-Host 'Tamado: установка официального модуля Antigravity (antigravity.google)...' -ForegroundColor Cyan; "
                   L"irm https://antigravity.google/cli/install.ps1 | iex; "
                   L"$exe = Join-Path $env:LOCALAPPDATA 'agy\\bin\\agy.exe'; "
                   L"if (-not (Test-Path $exe)) { $cmd = Get-Command agy.exe -ErrorAction SilentlyContinue; if ($cmd) { $exe = $cmd.Source } }; "
                   L"if (Test-Path $exe) { "
                   L"Write-Host ''; "
                   L"Write-Host 'Модуль установлен! Сейчас откроется вход в аккаунт Google.' -ForegroundColor Green; "
                   L"Write-Host 'После входа в браузере закройте это окно — Tamado обновит лимиты автоматически.' -ForegroundColor Gray; "
                   L"& $exe } else { "
                   L"Write-Host 'Не удалось найти agy.exe после установки. Нажмите Enter, чтобы закрыть окно.' -ForegroundColor Yellow; Read-Host }";
        }
        const std::wstring safeExe = EscapePowerShellSingleQuoted(existingExePath);
        return L"Write-Host 'Tamado: вход в аккаунт Google для лимитов Gemini (agy)...' -ForegroundColor Cyan; "
               L"Write-Host 'Войдите в браузере, затем закройте это окно — Tamado сразу обновит лимиты.' -ForegroundColor Gray; "
               L"& '" + safeExe + L"'";
    }

    if (providerId == "codex") {
        if (installMode || existingExePath.empty()) {
            return L"$ErrorActionPreference = 'Stop'; "
                   L"Write-Host 'Tamado: установка официального модуля OpenAI Codex (chatgpt.com)...' -ForegroundColor Cyan; "
                   L"irm https://chatgpt.com/codex/install.ps1 | iex; "
                   L"$cmd = Get-Command codex.exe -ErrorAction SilentlyContinue; "
                   L"$exe = if ($cmd) { $cmd.Source } else { Join-Path $env:LOCALAPPDATA 'Programs\\OpenAI\\Codex\\bin\\codex.exe' }; "
                   L"if (Test-Path $exe) { "
                   L"Write-Host ''; "
                   L"Write-Host 'Модуль установлен! Открываем вход в аккаунт ChatGPT в браузере...' -ForegroundColor Green; "
                   L"& $exe login } else { "
                   L"Write-Host 'Не удалось найти codex.exe после установки. Нажмите Enter, чтобы закрыть окно.' -ForegroundColor Yellow; Read-Host }";
        }
        const std::wstring safeExe = EscapePowerShellSingleQuoted(existingExePath);
        return L"Write-Host 'Tamado: вход в аккаунт ChatGPT для лимитов Codex...' -ForegroundColor Cyan; "
               L"Write-Host 'После входа в браузере окно закроется, а Tamado обновит лимиты.' -ForegroundColor Gray; "
               L"& '" + safeExe + L"' login";
    }

    return {};
}

bool LaunchAiCliSetupInteractive(
    HWND parentHwnd,
    const std::string& providerId,
    bool forceInstall,
    HANDLE* outProcessHandle) {
    if (outProcessHandle) *outProcessHandle = nullptr;
    if (providerId != "antigravity" && providerId != "codex") {
        return false;
    }

    const std::wstring existingExe = (providerId == "antigravity") ? FindAgyCliPath() : FindCodexCliPath();
    const bool installMode = forceInstall || existingExe.empty();

    if (installMode) {
        const bool isAgy = (providerId == "antigravity");
        const wchar_t* title = isAgy ? L"Установка модуля Gemini (agy)" : L"Установка модуля Codex";
        const wchar_t* body = isAgy
            ? L"Откроется окно PowerShell, которое установит официальный модуль agy с сайта antigravity.google (без прав администратора) и запустит вход в аккаунт Google.\n\n"
              L"Работать в консоли не придётся — после входа просто закройте окно, и Tamado сразу обновит лимиты.\n\nПродолжить?"
            : L"Откроется окно PowerShell, которое установит официальный модуль Codex с сайта chatgpt.com (без прав администратора) и запустит вход в аккаунт ChatGPT.\n\n"
              L"Работать в консоли не придётся — после входа Tamado сразу обновит лимиты.\n\nПродолжить?";
        if (MessageBoxW(parentHwnd, body, title, MB_YESNO | MB_ICONINFORMATION | MB_SETFOREGROUND) != IDYES) {
            return false;
        }
    }

    const std::wstring psScript = BuildAiCliSetupPowerShellScript(providerId, existingExe, installMode);
    if (psScript.empty()) return false;

    const std::wstring psHost = FindPowerShellHost();
    // Pass script via -EncodedCommand (UTF-16LE Base64) so quotes, Cyrillic, and paths never break command-line parsing.
    DWORD b64Len = 0;
    const BYTE* rawBytes = reinterpret_cast<const BYTE*>(psScript.data());
    const DWORD rawLen = static_cast<DWORD>(psScript.size() * sizeof(wchar_t));
    if (!CryptBinaryToStringW(rawBytes, rawLen, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &b64Len) || b64Len == 0) {
        return false;
    }
    std::wstring encoded(b64Len, L'\0');
    if (!CryptBinaryToStringW(rawBytes, rawLen, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encoded.data(), &b64Len)) {
        return false;
    }
    while (!encoded.empty() && encoded.back() == L'\0') encoded.pop_back();

    std::wstring cmdLine = L"\"" + psHost + L"\" -NoProfile -ExecutionPolicy Bypass -EncodedCommand " + encoded;
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(
            nullptr,
            mutableCmd.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NEW_CONSOLE,
            nullptr,
            nullptr,
            &si,
            &pi)) {
        return false;
    }

    CloseHandle(pi.hThread);
    if (outProcessHandle) {
        *outProcessHandle = pi.hProcess;
    } else {
        CloseHandle(pi.hProcess);
    }
    return true;
}

} // namespace tamado
