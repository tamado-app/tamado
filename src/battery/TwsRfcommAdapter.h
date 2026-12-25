#pragma once

// Short-lived Classic Bluetooth RFCOMM reader for non-Apple TWS headphones and headsets.
//
// Design constraints:
//   * Uses Win32 Winsock AF_BTH / BTHPROTO_RFCOMM without UAC or extra drivers.
//   * Enumerates installed SDP service GUIDs via BluetoothEnumerateInstalledServices (cached by Windows,
//     zero radio traffic) before opening any socket.
//   * Strictly short sessions: connect (<=2 s) -> read/query (<=2.5-3 s) -> closesocket, once every
//     90-120 s (and immediately on connection / manual refresh), never holding control sockets open
//     across Multipoint or idle periods.
//   * Never touches system HFP (0000111e) / HSP or Apple/Beats headsets.

#include <atomic>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "battery/BatteryTypes.h"
#include "battery/TwsProtocols.h"

namespace tamado {

class TwsRfcommAdapter {
public:
    TwsRfcommAdapter();
    ~TwsRfcommAdapter();

    TwsRfcommAdapter(const TwsRfcommAdapter&) = delete;
    TwsRfcommAdapter& operator=(const TwsRfcommAdapter&) = delete;

    // Queries connected non-Apple Classic Bluetooth audio devices when their short-session schedule allows.
    // When `allowActiveSockets` is false (fullscreen game / idle), returns cached readings without opening sockets.
    std::vector<BatteryReading> Query(const std::vector<BatteryReading>& classic,
                                      bool enabled,
                                      bool allowActiveSockets,
                                      bool force,
                                      const std::atomic<bool>& stopFlag);

    // Clears cached SDP lists and schedules (called on sleep/Modern Standby and shutdown).
    void Reset();

private:
    struct DeviceSlot {
        std::vector<TwsRfcommCandidate> candidates;
        bool sdpEnumerated = false;
        TwsPollState poll{};
        uint64_t lastAttemptTickMs = 0;
        TwsBatteryStatus lastStatus{};
        bool hasStatus = false;
        int64_t statusUnixSec = 0;
        bool samsungBusyHint = false;
    };

    bool EnsureWinsock();

    bool wsaReady_ = false;
    std::map<uint64_t, DeviceSlot> slots_;
};

} // namespace tamado
