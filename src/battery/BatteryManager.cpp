#include "battery/BatteryManager.h"

#include <algorithm>
#include <ctime>
#include <fstream>
#include <iterator>
#include <sstream>
#include <winrt/base.h>

#include "battery/AppleProximity.h"
#include "battery/wireless/HidAccess.h"

namespace tamado {

namespace {

constexpr int kPollIntervalSec = 180;
constexpr int kManualRefreshCooldownSec = 2;
constexpr DWORD kDeviceChangeDebounceMs = 1500;
constexpr DWORD kAudioArrivalDelayMs = 3000;        // Windows reports the headset connected a moment later
constexpr ULONGLONG kAudioArrivalMinGapMs = 10000;  // one refresh per burst of endpoint notifications
constexpr ULONGLONG kReenumerateEveryMs = 10ULL * 60 * 1000;
constexpr ULONGLONG kIdlePauseMs = 10ULL * 60 * 1000;  // no active HID requests after 10 min without input
constexpr DWORD kResumeSettleMs = 2500;  // Bluetooth / USB stacks re-attach devices after Modern Standby

} // namespace

BatteryManager::~BatteryManager() {
    Shutdown();
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
}

std::vector<wireless::DeviceProfile> BatteryManager::LoadProfiles(const std::wstring& path,
                                                                  std::vector<std::string>* errors) {
    wireless::ProfileOverrides overrides;
    if (!path.empty()) {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            if (ss.str().size() <= 256 * 1024) overrides = wireless::ParseDeviceProfilesJson(ss.str());
            else overrides.errors.push_back("device_profiles.json больше 256 КБ — пропущен");
        }
    }
    if (errors) *errors = overrides.errors;
    return wireless::ComposeProfiles(overrides);
}

void BatteryManager::Initialize(const BatteryModuleConfig& cfg, UpdateCallback onUpdated) {
    if (worker_.joinable()) return;
    cfg_ = cfg;
    onUpdated_ = std::move(onUpdated);
    if (!cfg_.enabled) {
        return;
    }
    if (!stopEvent_) stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stopEvent_) ResetEvent(stopEvent_);
    profiles_ = LoadProfiles(cfg_.profilesPath);
    // The first AirPods advertisement after the watcher started refreshes at once (not after a full interval).
    appleAdapter_.SetOnFirstData([this]() {
        {
            std::lock_guard<std::mutex> lk(cvMutex_);
            refreshRequested_ = true;
        }
        cv_.notify_all();
    });
    // Logitech BLE HID++ passive notifications (charging cable plug/unplug, battery broadcasts)
    // update the UI immediately without polling.
    logitechAdapter_.SetLiveUpdateCallback([this](const BatteryReading& live) {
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
    enumDirty_.store(true);
    stopRequested_.store(false);
    refreshRequested_ = false;
    worker_ = std::thread(&BatteryManager::WorkerLoop, this);
}

void BatteryManager::Shutdown() {
    {
        std::lock_guard lock(cvMutex_);
        stopRequested_.store(true);
    }
    if (stopEvent_) SetEvent(stopEvent_);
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
        appleAdapter_.RequestScan();
        refreshRequested_ = true;
        forceNextRefresh_ = true;
    }
    cv_.notify_all();
}

void BatteryManager::NotifyDevicesChanged() {
    enumDirty_.store(true);
    if (!cfg_.enabled || !worker_.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(cvMutex_);
        deviceChangePending_ = true;
    }
    cv_.notify_all();
}

void BatteryManager::NotifyPanelOpened() {
    if (!cfg_.enabled || !worker_.joinable() || !appleAdapter_.HasTargets()) return;
    {
        std::lock_guard<std::mutex> lk(cvMutex_);
        const ULONGLONG now = GetTickCount64();
        if (lastPanelScanTick_ != 0 && now - lastPanelScanTick_ < AppleScanSchedule::kOnDemandGapMs) return;
        lastPanelScanTick_ = now;
        appleAdapter_.RequestScan();
        refreshRequested_ = true;
    }
    cv_.notify_all();
}

void BatteryManager::NotifyAudioDeviceArrived() {
    if (!cfg_.enabled || !worker_.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(cvMutex_);
        const ULONGLONG now = GetTickCount64();
        if (lastAudioArrivalTick_ != 0 && now - lastAudioArrivalTick_ < kAudioArrivalMinGapMs) return;
        lastAudioArrivalTick_ = now;
        audioArrivalPending_ = true;
    }
    cv_.notify_all();
}

void BatteryManager::SetGameMode(bool fullscreenGame) {
    const bool was = gameMode_.exchange(fullscreenGame);
    if (was && !fullscreenGame && cfg_.enabled && worker_.joinable()) {
        // Leaving the game: one immediate read instead of waiting a full interval.
        {
            std::lock_guard<std::mutex> lk(cvMutex_);
            refreshRequested_ = true;
            forceNextRefresh_ = true;
        }
        cv_.notify_all();
    }
}

void BatteryManager::SetSystemPaused(bool paused) {
    {
        std::lock_guard<std::mutex> lk(cvMutex_);
        if (systemPaused_.exchange(paused) == paused) return;
        if (!paused) {
            enumDirty_.store(true);
            forceNextRefresh_ = true;
        }
    }
    cv_.notify_all();
}

void BatteryManager::ForgetDevice(const std::wstring& id) {
    if (id.empty()) return;
    bool removed = false;
    {
        std::lock_guard<std::mutex> lk(snapshotMutex_);
        removed = registry_.ForgetDevice(id);
        if (removed) {
            const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
            snapshot_ = registry_.BuildSnapshot(
                nowSec, cfg_.staleAfterSec, cfg_.lowThresholdPercent, snapshot_.isRefreshing);
        }
    }
    if (removed && onUpdated_) {
        onUpdated_();
    }
}

BatterySnapshot BatteryManager::GetSnapshot() const {
    std::lock_guard<std::mutex> lk(snapshotMutex_);
    return snapshot_;
}

std::vector<wireless::WirelessJobStatus> BatteryManager::GetWirelessStatus() const {
    return wirelessAdapter_.LastStatus();
}

bool BatteryManager::ActivePollsAllowed() const {
    if (cfg_.pauseActiveInFullscreen && gameMode_.load()) return false;
    LASTINPUTINFO lii{sizeof(lii)};
    if (GetLastInputInfo(&lii)) {
        const ULONGLONG idleMs = static_cast<ULONGLONG>(static_cast<DWORD>(GetTickCount() - lii.dwTime));
        if (idleMs >= kIdlePauseMs) return false;
    }
    return true;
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

    bool force = true;
    while (!stopRequested_.load()) {
        if (systemPaused_.load()) {
            appleAdapter_.Stop();  // no Bluetooth LE scanning while the PC sleeps or is locked
            twsAdapter_.Reset();   // no RFCOMM sockets across sleep / Modern Standby
            logitechAdapter_.PauseBleListeners();  // release HID-over-GATT handles cleanly across sleep
            bleAdapter_.ClearSubscriptions();      // drop stale WinRT GATT subscriptions across Modern Standby
            std::unique_lock<std::mutex> lk(cvMutex_);
            cv_.wait(lk, [this]() { return stopRequested_.load() || !systemPaused_.load(); });
            if (stopRequested_.load()) break;
            cv_.wait_for(lk, std::chrono::milliseconds(kResumeSettleMs), [this]() {
                return stopRequested_.load() || systemPaused_.load();
            });
            deviceChangePending_ = false;
            audioArrivalPending_ = false;
            force = true;
            continue;
        }
        {
            std::lock_guard<std::mutex> lk(cvMutex_);
            refreshRequested_ = false;
            force = force || forceNextRefresh_;
            forceNextRefresh_ = false;
        }
        RunRefreshCycle(force);
        force = false;

        if (stopRequested_.load()) break;

        std::unique_lock<std::mutex> lk(cvMutex_);
        const int intervalSec = std::clamp(cfg_.pollIntervalSec > 0 ? cfg_.pollIntervalSec : kPollIntervalSec, 30, 600);
        const auto wake = [this]() {
            return stopRequested_.load() || refreshRequested_ || deviceChangePending_ || audioArrivalPending_ ||
                   systemPaused_.load();
        };
        ULONGLONG waitMs = static_cast<ULONGLONG>(intervalSec) * 1000ULL;
        if (const ULONGLONG scanEnd = appleAdapter_.ScanWindowEndMs(); scanEnd != 0) {
            const ULONGLONG now = GetTickCount64();
            const ULONGLONG left = scanEnd > now ? scanEnd - now : 0;
            if (left < waitMs) {
                const bool woken = cv_.wait_for(lk, std::chrono::milliseconds(left), wake);
                if (!woken) {
                    // The scan window is over: the radio goes quiet until the next one.
                    lk.unlock();
                    const bool newLevels = appleAdapter_.EndScanWindow();
                    lk.lock();
                    if (newLevels) refreshRequested_ = true;  // e.g. the case or the second earbud came later
                }
                waitMs -= left;
            }
        }
        cv_.wait_for(lk, std::chrono::milliseconds(waitMs), wake);
        if (systemPaused_.load()) continue;
        if (deviceChangePending_ && !stopRequested_.load()) {
            // A receiver exposes its collections one by one: coalesce the burst of notifications.
            cv_.wait_for(lk, std::chrono::milliseconds(kDeviceChangeDebounceMs), [this]() { return stopRequested_.load(); });
            deviceChangePending_ = false;
            force = true;
        }
        if (audioArrivalPending_ && !stopRequested_.load()) {
            cv_.wait_for(lk, std::chrono::milliseconds(kAudioArrivalDelayMs), [this]() { return stopRequested_.load(); });
            audioArrivalPending_ = false;  // an ordinary cycle: Bluetooth cards and the AirPods watcher
        }
    }

    wirelessAdapter_.CloseAll();
    logitechAdapter_.Shutdown();
    gamepadAdapter_.Shutdown();
    bleAdapter_.ClearSubscriptions();
    twsAdapter_.Reset();
    appleAdapter_.Stop();
    winrt::uninit_apartment();
}

void BatteryManager::RunRefreshCycle(bool force, bool oneShot) {
    {
        std::lock_guard<std::mutex> lk(snapshotMutex_);
        snapshot_.isRefreshing = true;
    }
    if (onUpdated_) onUpdated_();

    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    const auto classic = classicAdapter_.Query(stopRequested_);
    // AirPods / Beats: the watcher runs only while such headphones are connected (none = no scanning).
    const auto apple = appleAdapter_.Query(classic, cfg_.enableAppleBle && !stopRequested_.load());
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

    const bool activeAllowed = ActivePollsAllowed();
    // Non-Apple TWS headphones: short Win32 RFCOMM sessions (connect -> read -> closesocket) on 90-120 s cadence.
    const auto tws = twsAdapter_.Query(
        classic,
        cfg_.enableTwsRfcomm && !stopRequested_.load(),
        oneShot || activeAllowed,
        force || oneShot,
        stopRequested_);
    std::vector<BatteryReading> logi;
    std::vector<BatteryReading> wireless;
    std::vector<BatteryReading> pads;
    bool logiPolled = false;
    bool logiUsbPolled = false;
    bool wirelessPolled = false;

    if ((cfg_.enableLogitechHidpp || cfg_.enableWirelessHid) && !stopRequested_.load()) {
        // One enumeration pass shared by HID++ and every wireless family.
        const ULONGLONG nowTick = GetTickCount64();
        if (profiles_.empty()) profiles_ = LoadProfiles(cfg_.profilesPath);
        // During a fullscreen game the devices are listed again only when Windows reports a change.
        const bool timedRescan = !gameMode_.load() && nowTick - lastEnumTick_ > kReenumerateEveryMs;
        if (enumDirty_.exchange(false) || collections_.empty() || timedRescan) {
            wireless::HidEnumOptions opt;
            opt.stop = &stopRequested_;
            opt.productCache = &productNames_;
            opt.wantProduct = [this](const wireless::HidCollectionInfo& c) {
                return !c.batteryUsages.empty() || wireless::IsKnownVendor(profiles_, c.vid);
            };
            collections_ = wireless::EnumerateHidCollections(opt);
            lastEnumTick_ = nowTick;
        }
        wireless::PollContext ctx;
        const auto assignments = wireless::AssignCollections(collections_, profiles_, ctx);

        if (cfg_.enableLogitechHidpp && !stopRequested_.load()) {
            std::vector<const wireless::HidCollectionInfo*> hidpp;
            for (const auto& a : assignments) {
                if (a.profile && a.profile->family == wireless::ProtocolFamily::LogitechHidpp) {
                    hidpp.push_back(&collections_[a.index]);
                }
            }
            if (oneShot) {
                logi = logitechAdapter_.QueryOneShot(stopRequested_, hidpp);
                logiUsbPolled = true;
            } else {
                logi = logitechAdapter_.Query(stopRequested_, hidpp, activeAllowed, force);
                logiUsbPolled = activeAllowed;
            }
            logiPolled = true;
        }
        if (cfg_.enableWirelessHid && !stopRequested_.load()) {
            wireless::WirelessPollOptions opt;
            opt.activeAllowed = activeAllowed;
            opt.experimentalActive = cfg_.enableWirelessExperimental;
            opt.forceRefresh = force;
            opt.globalIntervalSec = std::clamp(cfg_.pollIntervalSec > 0 ? cfg_.pollIntervalSec : kPollIntervalSec, 30, 600);
            opt.stopEvent = stopEvent_;
            wireless = wirelessAdapter_.Poll(collections_, assignments, ctx, profiles_, opt, stopRequested_);
            wirelessPolled = true;
        }
    }
    if (cfg_.enableWirelessHid && !stopRequested_.load()) {
        pads = gamepadAdapter_.Query(stopRequested_);
    }

    {
        std::lock_guard<std::mutex> lk(snapshotMutex_);
        registry_.ReplaceSourceReadings(BatterySource::BluetoothClassic, classic, nowSec);
        registry_.ReplaceSourceReadings(BatterySource::BluetoothLe, ble, nowSec);
        registry_.ReplaceSourceReadings(BatterySource::AppleBle, apple, nowSec);
        registry_.ReplaceSourceReadings(BatterySource::TwsRfcomm, tws, nowSec);
        if (logiPolled) {
            std::vector<BatteryReading> logiUsb, logiBle;
            for (auto& r : logi) {
                if (r.source == BatterySource::LogitechBle) logiBle.push_back(std::move(r));
                else logiUsb.push_back(std::move(r));
            }
            if (logiUsbPolled) {
                registry_.ReplaceSourceReadings(BatterySource::LogitechHidpp, logiUsb, nowSec);
            }
            registry_.ReplaceSourceReadings(BatterySource::LogitechBle, logiBle, nowSec);
        }
        if (wirelessPolled || cfg_.enableWirelessHid) {
            std::vector<BatteryReading> receivers, gamepads, standard;
            for (auto& r : wireless) {
                if (r.source == BatterySource::Gamepad) gamepads.push_back(std::move(r));
                else if (r.source == BatterySource::HidStandard) standard.push_back(std::move(r));
                else receivers.push_back(std::move(r));
            }
            for (auto& r : pads) gamepads.push_back(std::move(r));
            if (wirelessPolled) {
                registry_.ReplaceSourceReadings(BatterySource::Receiver24, receivers, nowSec);
                registry_.ReplaceSourceReadings(BatterySource::HidStandard, standard, nowSec);
            }
            registry_.ReplaceSourceReadings(BatterySource::Gamepad, gamepads, nowSec);
        }
        snapshot_ = registry_.BuildSnapshot(nowSec, cfg_.staleAfterSec, cfg_.lowThresholdPercent, false);
    }

    if (onUpdated_) onUpdated_();
}

BatterySnapshot BatteryManager::ProbeOnce(const BatteryModuleConfig& cfg,
                                          std::vector<wireless::WirelessJobStatus>* wirelessStatus) {
    BatterySnapshot snap;
    std::thread probeThread([&cfg, &snap, wirelessStatus]() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        {
            BatteryManager mgr;
            mgr.cfg_ = cfg;
            mgr.cfg_.enabled = true;
            mgr.profiles_ = LoadProfiles(cfg.profilesPath);
            mgr.RunRefreshCycle(true, true);
            snap = mgr.GetSnapshot();
            if (wirelessStatus) *wirelessStatus = mgr.GetWirelessStatus();
            mgr.wirelessAdapter_.CloseAll();
            mgr.logitechAdapter_.Shutdown();
            mgr.gamepadAdapter_.Shutdown();
            mgr.bleAdapter_.ClearSubscriptions();
            mgr.twsAdapter_.Reset();
            mgr.appleAdapter_.Stop();
        }
        winrt::uninit_apartment();
    });
    probeThread.join();
    return snap;
}

} // namespace tamado
