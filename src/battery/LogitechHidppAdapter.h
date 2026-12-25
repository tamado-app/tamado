#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "battery/BatteryTypes.h"
#include "battery/HidppProtocol.h"
#include "battery/wireless/HidCollection.h"

namespace tamado {

// HID++ 1.0 / 2.0 (Unifying, Bolt, LIGHTSPEED, Nano, direct USB) plus Logitech Bluetooth LE
// over Win32 HID-over-GATT (UsagePage 0xFF43 / Usage 0x0202, Report ID 0x11 long_only).
//
// BLE devices use one shared monitor thread with one passive OVERLAPPED ReadFile per device
// (~0% CPU in idle) to catch unsolicited 0x1004/0x1000/0x1001 broadcasts and Logi Options+
// replies without waking a sleeping mouse; control polls run every 10 min only while the user
// was active in the last 30 s, with a 15 min sleep backoff on timeout / resource error.
class LogitechHidppAdapter {
public:
    using LiveUpdateCallback = std::function<void(const BatteryReading&)>;

    LogitechHidppAdapter() = default;
    ~LogitechHidppAdapter();

    LogitechHidppAdapter(const LogitechHidppAdapter&) = delete;
    LogitechHidppAdapter& operator=(const LogitechHidppAdapter&) = delete;

    void SetLiveUpdateCallback(LiveUpdateCallback cb);

    // Reconciles BLE passive listeners, polls USB/receiver HID++ when activeAllowed == true,
    // and returns both USB/receiver (LogitechHidpp) and latest BLE (LogitechBle) readings.
    std::vector<BatteryReading> Query(const std::atomic<bool>& stopFlag,
                                      const std::vector<const wireless::HidCollectionInfo*>& collections,
                                      bool activeAllowed = true,
                                      bool forceRefresh = false);

    // One-shot synchronous probe (for --probe-batteries / diagnostics): queries both USB/receiver
    // and BLE collections without spawning background listener threads.
    std::vector<BatteryReading> QueryOneShot(const std::atomic<bool>& stopFlag,
                                             const std::vector<const wireless::HidCollectionInfo*>& collections);

    // Closes all open BLE HID handles (used before Modern Standby / sleep / lock screen).
    void PauseBleListeners();
    void Shutdown();

private:
    struct BleTarget {
        std::wstring key;
        std::wstring path;
        std::wstring containerId;
        std::wstring productName;
        uint16_t usage = 0;
        USHORT inLen = 0;
        USHORT outLen = 0;

        bool operator==(const BleTarget&) const = default;
    };

    void ReconcileBleTargets(const std::vector<BleTarget>& targets, bool activeAllowed, bool forceRefresh);
    void StopBleWorker();
    void BleWorkerLoop();

    // 0x1004 get_capabilities is asked once per USB/receiver device and slot.
    std::map<std::wstring, hidpp::UnifiedBatteryCaps> unifiedCaps_;

    // Persistent BLE HID-over-GATT passive listener state.
    mutable std::mutex bleMutex_;
    LiveUpdateCallback liveCallback_;
    std::vector<BleTarget> desiredBleTargets_;
    std::map<std::wstring, BatteryReading> bleSnapshots_;
    bool bleActiveAllowed_ = true;
    bool bleForcePending_ = false;
    bool bleTargetsDirty_ = false;
    std::atomic<bool> bleStop_{false};
    HANDLE bleWakeEvent_ = nullptr;
    HANDLE bleStopEvent_ = nullptr;
    std::thread bleWorker_;
};

} // namespace tamado
