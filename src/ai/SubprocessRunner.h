#pragma once

#include <atomic>
#include <string>
#include <windows.h>

namespace tamado {

bool RunCommandCaptureStdout(
    const std::wstring& exePath,
    const std::wstring& args,
    int timeoutMs,
    const std::atomic<bool>& stop,
    std::string& outStdout,
    DWORD& outExitCode);

bool RunCodexAppServerRpc(
    const std::wstring& codexExePath,
    int timeoutMs,
    const std::atomic<bool>& stop,
    std::string& outRateLimitsLine,
    std::wstring& outError);

} // namespace tamado
