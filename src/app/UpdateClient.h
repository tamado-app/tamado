#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <windows.h>

#include "app/UpdateLogic.h"

namespace tamado {

enum class UpdateStatus {
    Idle,
    Checking,
    UpToDate,
    Available,
    Downloading,
    ReadyToRestart,
    Error
};

struct UpdateState {
    UpdateStatus status = UpdateStatus::Idle;
    ReleaseInfo release;
    std::wstring message;
    int progressPercent = 0;
    int64_t checkedAtUnix = 0;
};

inline bool UpdateCheckSucceeded(UpdateStatus status) {
    return status == UpdateStatus::UpToDate || status == UpdateStatus::Available;
}

UpdateState CheckForUpdatesOnline(bool portableMode, const std::atomic<bool>& stop);

bool DownloadFileWithProgress(
    const std::wstring& url,
    const std::wstring& destPath,
    const std::atomic<bool>& stop,
    const std::function<void(int)>& onProgress,
    std::wstring& outError);

bool DownloadVerifyAndApplyUpdate(
    const ReleaseInfo& info,
    bool portableMode,
    DWORD currentPid,
    const std::wstring& currentExePath,
    const std::atomic<bool>& stop,
    const std::function<void(int, const std::wstring&)>& onProgress,
    std::wstring& outError);

} // namespace tamado
