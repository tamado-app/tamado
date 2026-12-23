#pragma once

// Runs the Wave 1 protocol families on the collections assigned by the profile matcher.
//
//  * Passive families (Beken, Rapoo) keep their vendor collection open between ticks with a larger
//    input ring (HidD_SetNumInputBuffers): hidclass buffers the status frames, a tick only drains
//    them. The handle is opened GENERIC_READ only, so not a single byte can be written.
//  * Sony controllers are read for at most 300 ms per tick, read-only, no feature request ever.
//  * Active families send only their documented read request, each device in its own job; jobs run
//    in parallel and every I/O has an absolute deadline. Active requests are skipped while a game is
//    fullscreen or the PC is idle, respect per-profile minimum intervals (G435 rev.2: 5 min) and back
//    off receivers that never answered (5, 10, 20, 40 min, then hourly).
//  * The standard HID fallback reads Battery Strength / RemainingCapacity of unclaimed devices.
//  * Wave 2 families (WirelessHidWave2.cpp) follow the same rules; HS80 RGB, Cloud III and Model I 2
//    are listened to only. While a brand's own software runs, its devices are asked at most every 5 min.

#include <windows.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "battery/BatteryTypes.h"
#include "battery/wireless/BatterySanitizer.h"
#include "battery/wireless/DeviceProfiles.h"
#include "battery/wireless/HidAccess.h"

namespace tamado::wireless {

struct WirelessPollOptions {
    bool activeAllowed = true;     // false while a fullscreen game runs or the PC is idle
    bool experimentalActive = false;  // Wave 2 families that send requests (IsExperimentalActiveFamily)
    bool forceRefresh = false;     // manual refresh: ignore the global interval (not profile minimums)
    int globalIntervalSec = 180;
    HANDLE stopEvent = nullptr;
};

// Per-device outcome of the last cycle, for the diagnostics export.
struct WirelessJobStatus {
    std::wstring vidPid;
    std::wstring product;
    std::string profileId;
    ProtocolFamily family = ProtocolFamily::None;
    int interfaceNumber = -1;
    std::wstring result;  // "75 %", "спит", "нет ответа", "пауза", "не трогаем"
};

class WirelessHidAdapter {
public:
    WirelessHidAdapter();
    ~WirelessHidAdapter();
    WirelessHidAdapter(const WirelessHidAdapter&) = delete;
    WirelessHidAdapter& operator=(const WirelessHidAdapter&) = delete;

    std::vector<BatteryReading> Poll(const std::vector<HidCollectionInfo>& collections,
                                     const std::vector<CollectionAssignment>& assignments,
                                     const PollContext& ctx,
                                     const std::vector<DeviceProfile>& profiles,
                                     const WirelessPollOptions& options,
                                     const std::atomic<bool>& stop);
    void CloseAll();
    std::vector<WirelessJobStatus> LastStatus() const;

    struct Listener;
    struct ActiveState;

private:
    std::map<std::wstring, std::unique_ptr<Listener>> listeners_;    // by collection path
    std::map<std::wstring, std::unique_ptr<ActiveState>> active_;    // by device key + family
    BatterySanitizer sanitizer_;
    // Vendor software (iCUE, GG, Armoury Crate, NGENUITY): checked only while a device of that brand
    // is polled, at most once in 10 minutes (one process snapshot, nothing is stored or exported).
    std::map<VendorBrand, bool> vendorRunning_;
    ULONGLONG vendorCheckTick_ = 0;
    mutable std::mutex statusMutex_;
    std::vector<WirelessJobStatus> lastStatus_;
};

} // namespace tamado::wireless
