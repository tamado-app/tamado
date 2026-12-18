#include "battery/BatteryManager.h"

#include <ctime>
#include <windows.h>
#include <winrt/base.h>

namespace tamado {

namespace {

constexpr int kPollIntervalSec = 180;
constexpr int kManualRefreshCooldownSec = 2;

} // namespace

BatteryManager::~BatteryManager() {
    Shutdown();
}

void BatteryManager::Initialize(const BatteryModuleConfig& cfg, UpdateCallback onUpdated) {
    if (worker_.joinable()) return;
    cfg_ = cfg;
    onUpdated_ = std::move(onUpdated);
    if (!cfg_.enabled) {
        return;
    }
    stopRequested_.store(false);
    refreshRequested_ = false;
    worker_ = std::thread(&BatteryManager::WorkerLoop, this);
}

void BatteryManager::Shutdown() {
    {
        std::lock_guard lock(cvMutex_);
        stopRequested_.store(true);
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
        std::lock_guard lock(snapshotMutex_);
        snapshot_.isRefreshing = false;
    }
}

void BatteryManager::RequestRefresh() {
    if (!cfg_.enabled || !worker_.joinable()) return;
    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    {
        std::lock_guard<std::mutex> lk(cvMutex_);
        if (nowSec - lastManualRefreshSec_ < kManualRefreshCooldownSec) {
            return;
        }
        lastManualRefreshSec_ = nowSec;
        refreshRequested_ = true;
    }
    cv_.notify_all();
}

BatterySnapshot BatteryManager::GetSnapshot() const {
    std::lock_guard<std::mutex> lk(snapshotMutex_);
    return snapshot_;
}

void BatteryManager::WorkerLoop() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    // Небольшая задержка после старта окна, чтобы не нагружать UI в первую секунду
    {
        std::unique_lock<std::mutex> lk(cvMutex_);
        cv_.wait_for(lk, std::chrono::milliseconds(400), [this]() {
            return stopRequested_.load() || refreshRequested_;
        });
    }

    while (!stopRequested_.load()) {
        {
            std::lock_guard<std::mutex> lk(cvMutex_);
            refreshRequested_ = false;
        }
        RunRefreshCycle();

        if (stopRequested_.load()) break;

        std::unique_lock<std::mutex> lk(cvMutex_);
        const int intervalSec = std::clamp(cfg_.pollIntervalSec > 0 ? cfg_.pollIntervalSec : kPollIntervalSec, 30, 600);
        cv_.wait_for(lk, std::chrono::seconds(intervalSec), [this]() {
            return stopRequested_.load() || refreshRequested_;
        });
    }

    bleAdapter_.ClearSubscriptions();
    winrt::uninit_apartment();
}

void BatteryManager::RunRefreshCycle() {
    {
        std::lock_guard<std::mutex> lk(snapshotMutex_);
        snapshot_.isRefreshing = true;
    }
    if (onUpdated_) onUpdated_();

    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    const auto classic = classicAdapter_.Query(stopRequested_);
    const auto ble = bleAdapter_.Query(stopRequested_, [this](const BatteryReading& live) {
        if (stopRequested_.load()) return;
        const int64_t liveNow = static_cast<int64_t>(std::time(nullptr));
        {
            std::lock_guard<std::mutex> lk(snapshotMutex_);
            registry_.UpsertReading(live, liveNow);
            snapshot_ = registry_.BuildSnapshot(
                liveNow, cfg_.staleAfterSec, cfg_.lowThresholdPercent, snapshot_.isRefreshing);
        }
        if (onUpdated_) onUpdated_();
    });

    std::vector<BatteryReading> logi;
    if (cfg_.enableLogitechHidpp && !stopRequested_.load()) {
        logi = logitechAdapter_.Query(stopRequested_);
    }

    {
        std::lock_guard<std::mutex> lk(snapshotMutex_);
        registry_.ReplaceSourceReadings(BatterySource::BluetoothClassic, classic, nowSec);
        registry_.ReplaceSourceReadings(BatterySource::BluetoothLe, ble, nowSec);
        if (cfg_.enableLogitechHidpp) {
            registry_.ReplaceSourceReadings(BatterySource::LogitechHidpp, logi, nowSec);
        }
        snapshot_ = registry_.BuildSnapshot(nowSec, cfg_.staleAfterSec, cfg_.lowThresholdPercent, false);
    }

    if (onUpdated_) onUpdated_();
}

BatterySnapshot BatteryManager::ProbeOnce(const BatteryModuleConfig& cfg) {
    BatterySnapshot snap;
    std::thread probeThread([&cfg, &snap]() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);

        std::atomic<bool> stop{false};
        BluetoothClassicAdapter classicAd;
        BluetoothLeAdapter bleAd;
        LogitechHidppAdapter logiAd;
        BatteryRegistry reg;

        const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
        reg.ReplaceSourceReadings(BatterySource::BluetoothClassic, classicAd.Query(stop), nowSec);
        reg.ReplaceSourceReadings(BatterySource::BluetoothLe, bleAd.Query(stop, nullptr), nowSec);
        if (cfg.enableLogitechHidpp) {
            reg.ReplaceSourceReadings(BatterySource::LogitechHidpp, logiAd.Query(stop), nowSec);
        }
        bleAd.ClearSubscriptions();

        snap = reg.BuildSnapshot(nowSec, cfg.staleAfterSec, cfg.lowThresholdPercent, false);
        winrt::uninit_apartment();
    });
    probeThread.join();
    return snap;
}

} // namespace tamado
