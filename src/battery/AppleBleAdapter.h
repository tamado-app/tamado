#pragma once

// AirPods / Beats levels from their own BLE "Proximity Pairing" advertisements (listen only).
//
//  * The watcher runs only while an Apple / Beats audio device is connected over Bluetooth, and then only in
//    short windows (AppleScanSchedule): an idle PC without such headphones never scans. Scanning is passive (no scan requests are sent) and Windows
//    filters it to Apple's manufacturer data 4C 00 07 19, at most one event per device per second.
//  * Neighbours' headphones are cut off twice: a signal floor (kAppleRssiFloorDbm) and the family of
//    the advertised model must match the connected device's name (AirPods / AirPods Pro / Max / Beats).
//  * Addresses and payloads stay in memory for a few minutes and are never written or exported.

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "battery/BatteryTypes.h"

namespace tamado {

class AppleBleAdapter {
public:
    AppleBleAdapter();
    ~AppleBleAdapter();
    AppleBleAdapter(const AppleBleAdapter&) = delete;
    AppleBleAdapter& operator=(const AppleBleAdapter&) = delete;

    // classic: this cycle's Bluetooth Classic readings. Starts or stops the watcher and returns the
    // levels of the connected Apple / Beats headphones (same id / container as their Bluetooth card).
    std::vector<BatteryReading> Query(const std::vector<BatteryReading>& classic, bool enabled);
    // Called once after the watcher starts, when the first advertisement of a connected model arrives.
    void SetOnFirstData(std::function<void()> callback);
    // The panel opened or the user pressed refresh: the next Query may open a scan window at once.
    void RequestScan();
    bool HasTargets() const;               // Apple / Beats headphones were connected in the last cycle
    uint64_t ScanWindowEndMs() const;      // GetTickCount64 time, 0 = not scanning
    // Stops the radio, keeps the readings; true when levels changed after the last Query.
    bool EndScanWindow();
    void Stop();                           // stops and forgets everything
    bool IsWatching() const;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;  // callbacks of the watcher hold a weak reference
};

} // namespace tamado
