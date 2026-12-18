#pragma once

#include <string>
#include <windows.h>

namespace tamado {

// Shared CLI discovery helpers (strictly read-only; never probe or execute blocked providers).
std::wstring FindAgyCliPath();
std::wstring FindCodexCliPath();
std::wstring FindCodexInExtensionsRoot(const std::wstring& extensionsDir);
bool HasAnySupportedAiCliInstalled();

// Pure testable builder for the official interactive PowerShell setup/login command.
// Only whitelisted providers ("antigravity", "codex") are accepted; others return empty.
std::wstring BuildAiCliSetupPowerShellScript(
    const std::string& providerId,
    const std::wstring& existingExePath,
    bool installMode);

// Interactive 1-click setup/login launcher (transparent visible PowerShell window, no UAC).
// When installation is required, displays a native confirmation dialog first.
// On success, optionally returns the launched process handle via outProcessHandle (caller closes it).
bool LaunchAiCliSetupInteractive(
    HWND parentHwnd,
    const std::string& providerId,
    bool forceInstall,
    HANDLE* outProcessHandle = nullptr);

} // namespace tamado
