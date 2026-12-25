#pragma once

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "battery/BatteryRegistry.h"
#include "battery/AppleBleAdapter.h"
#include "battery/BatteryTypes.h"
#include "battery/BluetoothClassicAdapter.h"
#include "battery/BluetoothLeAdapter.h"
#include "battery/GamepadAdapter.h"
#include "battery/LogitechHidppAdapter.h"
#include "battery/TwsRfcommAdapter.h"
#include "battery/wireless/DeviceProfiles.h"
#include "battery/wireless/HidCollection.h"
#include "battery/wireless/WirelessHidAdapter.h"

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
    // A HID device arrived or left (WM_DEVICECHANGE): re-enumerate and poll after a short debounce.
    void NotifyDevicesChanged();
    // An audio endpoint appeared (Bluetooth headphones connected): one ordinary refresh after a short delay,
    // so AirPods / headset levels show up without waiting for the poll interval. Active 2.4 GHz polls keep
    // their intervals.
    void NotifyPanelOpened();  // AirPods / Beats: a fresh reading for the opened panel
    void NotifyAudioDeviceArrived();
    // Fullscreen game state from the taskbar tracker. Leaving the game triggers one immediate read.
    void SetGameMode(bool fullscreenGame);
    // Sleep / screen off / Win + L: no refresh cycles and no AirPods scanning until resumed. Resuming
    // re-enumerates HID collections (receivers re-appear after Modern Standby) and reads once after a pause.
    void SetSystemPaused(bool paused);
    void ForgetDevice(const std::wstring& id);
    BatterySnapshot GetSnapshot() const;
    std::vector<wireless::WirelessJobStatus> GetWirelessStatus() const;

    static BatterySnapshot ProbeOnce(const BatteryModuleConfig& cfg,
                                     std::vector<wireless::WirelessJobStatus>* wirelessStatus = nullptr);
    // Built-in profiles plus an optional device_profiles.json (missing / broken file = built-ins only).
    static std::vector<wireless::DeviceProfile> LoadProfiles(const std::wstring& path,
                                                             std::vector<std::string>* errors = nullptr);

private:
    void WorkerLoop();
    void RunRefreshCycle(bool force, bool oneShot = false);
    bool ActivePollsAllowed() const;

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
    bool forceNextRefresh_ = false;
    bool deviceChangePending_ = false;
    bool audioArrivalPending_ = false;
    ULONGLONG lastAudioArrivalTick_ = 0;
    ULONGLONG lastPanelScanTick_ = 0;
    std::thread worker_;
    HANDLE stopEvent_ = nullptr;

    std::atomic<bool> gameMode_{false};
    std::atomic<bool> systemPaused_{false};
    std::atomic<bool> enumDirty_{true};
    ULONGLONG lastEnumTick_ = 0;
    std::vector<wireless::DeviceProfile> profiles_;
    std::vector<wireless::HidCollectionInfo> collections_;
    std::map<std::wstring, std::wstring> productNames_;  // product strings already asked for

    BluetoothClassicAdapter classicAdapter_;
    BluetoothLeAdapter bleAdapter_;
    AppleBleAdapter appleAdapter_;
    TwsRfcommAdapter twsAdapter_;
    LogitechHidppAdapter logitechAdapter_;
    wireless::WirelessHidAdapter wirelessAdapter_;
    GamepadAdapter gamepadAdapter_;
};

} // namespace tamado
