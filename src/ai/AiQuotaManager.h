#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "ai/AiQuotaLogic.h"
#include "ai/AiQuotaTypes.h"
#include "ai/IAiQuotaProvider.h"

namespace tamado {

class AiQuotaManager {
public:
    using UpdateCallback = std::function<void()>;

    AiQuotaManager() = default;
    ~AiQuotaManager();

    AiQuotaManager(const AiQuotaManager&) = delete;
    AiQuotaManager& operator=(const AiQuotaManager&) = delete;

    void Initialize(const AiQuotaModuleConfig& cfg, UpdateCallback onUpdated);
    void Shutdown();
    void RequestRefresh(bool force = false);
    void SetPopupOpen(bool open);
    void NotifyUserActivity();
    // Sleep / screen off / Win + L: no CLI launches until resumed (then the usual interval rules apply).
    void SetSystemPaused(bool paused);
    bool IsPausedForIdle() const { return pausedForIdle_.load(); }
    AiQuotaSnapshot GetSnapshot() const;

    static AiQuotaSnapshot ProbeOnce(const AiQuotaModuleConfig& cfg, bool probeAll);

private:
    void WorkerLoop();
    void RunRefreshCycle(bool manual);
    uint64_t QueryUserIdleMs() const;
    IAiQuotaProvider* FindProvider(const std::string& id) const;

    void LoadCache();
    void SaveCache() const;

    AiQuotaModuleConfig cfg_{};
    UpdateCallback onUpdated_;

    mutable std::mutex stateMutex_;
    AiQuotaRegistry registry_;
    AiQuotaSnapshot snapshot_{};
    int64_t lastManualRefreshSec_ = 0;

    std::mutex cvMutex_;
    std::condition_variable cv_;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> popupOpen_{false};
    std::atomic<bool> pausedForIdle_{false};
    std::atomic<bool> systemPaused_{false};
    bool refreshRequested_ = false;
    bool wakeFromIdle_ = false;
    std::thread worker_;

    std::vector<std::unique_ptr<IAiQuotaProvider>> providers_;
};

} // namespace tamado
