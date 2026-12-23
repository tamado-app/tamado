#pragma once

// Telemetry sanitizer between the wireless families and the battery registry (pure, unit-tested).
//
//  * Grace Period: a mouse / keyboard that went to sleep keeps its last valid value for 30 minutes
//    (dimmed by its age in the UI); after that it is shown as disconnected with the last value.
//    A sleeping link is never turned into a fabricated 0 %.
//  * Warmup Gate: readings of the first seconds after the radio link comes up are ignored for
//    models with transient artefacts.
//  * False 100 %: receivers that pin 100 % while the keyboard sits on its USB cable are shown as
//    "charging" with the last real level.
//  * Receiver + cable merge: observations with one logical key (Rapoo embedded PID, Beken model)
//    become one device: the level from the receiver, the charging state from the cable.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "battery/BatteryTypes.h"
#include "battery/wireless/WirelessProtocols.h"

namespace tamado::wireless {

enum class ObservationKind : uint8_t {
    Reading,    // the family decoded a measurement
    Asleep,     // a valid answer said "off / out of range"
    Silent,     // no answer within the deadline
    NotPolled,  // skipped this cycle (interval not reached, game pause, idle pause)
    NoteOnly,   // a known device we deliberately do not read (hint for the user)
};

struct WirelessObservation {
    std::wstring logicalKey;   // registry id and merge key
    std::wstring containerId;
    std::wstring name;
    DeviceCategory category = DeviceCategory::Other;
    BatterySource source = BatterySource::Receiver24;
    ObservationKind kind = ObservationKind::Silent;
    DecodedBattery battery;
    int warmupSec = 0;
    bool falseFullOnCable = false;
    std::wstring note;
    // When the measurement was really received (0 = now). Change-only pushers re-emit their last
    // state every cycle: their value keeps its own time, so an old level never looks fresh.
    int64_t observedAtUnixSec = 0;
};

// Groups observations with the same logical key into one.
std::vector<WirelessObservation> MergeReceiverAndCable(const std::vector<WirelessObservation>& observations);

class BatterySanitizer {
public:
    static constexpr int64_t kGracePeriodSec = 1800;
    static constexpr int64_t kFalseFullWindowSec = 2 * 3600;

    std::vector<BatteryReading> Process(const std::vector<WirelessObservation>& observations, int64_t nowUnixSec);
    void Reset() { states_.clear(); }

private:
    struct State {
        bool hasValid = false;
        int percent = -1;
        bool charging = false;
        BatteryAccuracy accuracy = BatteryAccuracy::Unknown;
        int64_t validAt = 0;
        bool linkUp = false;
        int64_t linkUpAt = 0;
        bool cablePinned = false;
    };
    std::map<std::wstring, State> states_;
};

} // namespace tamado::wireless
