#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

#include "battery/BatteryRegistry.h"
#include "battery/BatteryTypes.h"
#include "battery/BluetoothClassicAdapter.h"
#include "battery/BluetoothLeAdapter.h"
#include "battery/LogitechHidppAdapter.h"

namespace tamado {

class BatteryManager {
public:
    using UpdateCallback = std::function<void()>;

    BatteryManager() = default;
    ~BatteryManager();

    BatteryManager(const BatteryManager&) = delete;
    BatteryManager& operator=(const BatteryManager&) = delete;

    void Initialize(const BatteryModuleConfig& cfg, UpdateCallback onUpdated);
    void Shutdown();
    void RequestRefresh();
    BatterySnapshot GetSnapshot() const;

    static BatterySnapshot ProbeOnce(const BatteryModuleConfig& cfg);

private:
    void WorkerLoop();
    void RunRefreshCycle();

    BatteryModuleConfig cfg_{};
    UpdateCallback onUpdated_;

    mutable std::mutex snapshotMutex_;
    BatteryRegistry registry_;
    BatterySnapshot snapshot_{};
    int64_t lastManualRefreshSec_ = 0;

    std::mutex cvMutex_;
    std::condition_variable cv_;
    std::atomic<bool> stopRequested_{false};
    bool refreshRequested_ = false;
    std::thread worker_;

    BluetoothClassicAdapter classicAdapter_;
    BluetoothLeAdapter bleAdapter_;
    LogitechHidppAdapter logitechAdapter_;
};

} // namespace tamado
