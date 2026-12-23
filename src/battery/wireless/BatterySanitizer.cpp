#include "battery/wireless/BatterySanitizer.h"

#include <algorithm>

namespace tamado::wireless {

namespace {

int KindRank(ObservationKind k) {
    switch (k) {
    case ObservationKind::Reading: return 4;
    case ObservationKind::NoteOnly: return 3;
    case ObservationKind::Asleep: return 2;
    case ObservationKind::NotPolled: return 1;
    case ObservationKind::Silent:
    default: return 0;
    }
}

BatteryReading BaseReading(const WirelessObservation& o) {
    BatteryReading r;
    r.id = o.logicalKey;
    r.containerId = o.containerId;
    r.name = o.name;
    r.category = o.category;
    r.source = o.source;
    r.accuracy = BatteryAccuracy::Unknown;
    r.isConnected = true;
    return r;
}

} // namespace

std::vector<WirelessObservation> MergeReceiverAndCable(const std::vector<WirelessObservation>& observations) {
    std::vector<WirelessObservation> out;
    std::map<std::wstring, std::vector<const WirelessObservation*>> groups;
    std::vector<std::wstring> order;
    for (const auto& o : observations) {
        auto& g = groups[o.logicalKey];
        if (g.empty()) order.push_back(o.logicalKey);
        g.push_back(&o);
    }
    for (const auto& key : order) {
        const auto& g = groups[key];
        if (g.size() == 1) {
            out.push_back(*g.front());
            continue;
        }
        const WirelessObservation* receiver = nullptr;  // level source
        const WirelessObservation* cable = nullptr;     // charging source
        const WirelessObservation* best = g.front();
        for (const auto* o : g) {
            if (KindRank(o->kind) > KindRank(best->kind)) best = o;
            if (o->kind != ObservationKind::Reading) continue;
            if (o->battery.transport == LinkTransport::Cable) {
                if (!cable) cable = o;
            } else if (o->battery.percent >= 0 && !receiver) {
                receiver = o;
            }
        }
        WirelessObservation merged = receiver ? *receiver : (cable ? *cable : *best);
        if (receiver && cable) {
            merged.battery.charging = cable->battery.charging;  // the cable knows the charging state
            merged.battery.full = cable->battery.full;
        } else if (cable && !receiver) {
            // Only the cable answered: keep its level when it has one.
            merged.battery.charging = cable->battery.charging || cable->battery.percent < 0;
        }
        // The receiver's container keeps the registry entry stable; the first non-empty name wins.
        for (const auto* o : g) {
            if (merged.containerId.empty() && !o->containerId.empty() &&
                o->battery.transport != LinkTransport::Cable) {
                merged.containerId = o->containerId;
            }
            if (merged.name.empty() && !o->name.empty()) merged.name = o->name;
            merged.warmupSec = std::max(merged.warmupSec, o->warmupSec);
            merged.falseFullOnCable = merged.falseFullOnCable || o->falseFullOnCable;
        }
        out.push_back(std::move(merged));
    }
    return out;
}

std::vector<BatteryReading> BatterySanitizer::Process(const std::vector<WirelessObservation>& observations,
                                                      int64_t nowUnixSec) {
    std::vector<BatteryReading> out;
    const auto merged = MergeReceiverAndCable(observations);
    for (const auto& o : merged) {
        State& st = states_[o.logicalKey];
        BatteryReading r = BaseReading(o);

        auto emitLastValid = [&](bool connected) {
            r.percent = st.percent;
            r.isCharging = st.charging;
            r.accuracy = st.accuracy;
            r.updatedAtUnixSec = st.validAt;
            r.hasBatteryReport = true;
            r.isConnected = connected;
            out.push_back(r);
        };

        if (o.kind == ObservationKind::NoteOnly) {
            r.note = o.note;
            out.push_back(r);
            continue;
        }

        if (o.kind == ObservationKind::NotPolled) {
            if (st.hasValid) emitLastValid(true);
            continue;
        }

        if (o.kind == ObservationKind::Asleep || o.kind == ObservationKind::Silent) {
            st.linkUp = false;
            if (st.hasValid) {
                emitLastValid(nowUnixSec - st.validAt <= kGracePeriodSec);
            }
            continue;
        }

        // ---- a reading -----------------------------------------------------------------
        if (!st.linkUp) {
            st.linkUp = true;
            st.linkUpAt = nowUnixSec;
        }
        if (o.warmupSec > 0 && nowUnixSec - st.linkUpAt < o.warmupSec) {
            // Warmup Gate: transient values right after the link came up.
            if (st.hasValid) emitLastValid(true);
            continue;
        }

        DecodedBattery b = o.battery;
        BatteryAccuracy acc = b.accuracy;
        const int64_t at = (o.observedAtUnixSec > 0 && o.observedAtUnixSec <= nowUnixSec) ? o.observedAtUnixSec : nowUnixSec;

        // False 100 %: a jump to 100 % without a charging flag, shortly after a real lower value.
        if (o.falseFullOnCable && b.percent == 100 && !b.charging && !b.full && st.hasValid &&
            (st.cablePinned || (st.percent <= 95 && nowUnixSec - st.validAt <= kFalseFullWindowSec))) {
            st.cablePinned = true;
            r.percent = st.percent;
            r.isCharging = true;
            r.accuracy = BatteryAccuracy::Coarse;
            r.updatedAtUnixSec = at;
            r.hasBatteryReport = true;
            out.push_back(r);
            continue;
        }
        if (b.percent != 100) st.cablePinned = false;

        if (b.percent < 0) {
            // Level unknown (charging on the cable, 0x7F marker): keep the last real level.
            if (st.hasValid) {
                st.charging = b.charging;
                r.percent = st.percent;
                r.isCharging = b.charging;
                r.accuracy = BatteryAccuracy::Coarse;
                r.updatedAtUnixSec = at;
                r.hasBatteryReport = true;
            } else {
                r.note = b.charging ? L"Заряжается по кабелю" : L"Уровень пока неизвестен";
            }
            out.push_back(r);
            continue;
        }

        st.hasValid = true;
        st.percent = std::clamp(b.percent, 0, 100);
        st.charging = b.charging;
        st.accuracy = acc;
        st.validAt = at;
        r.percent = st.percent;
        r.isCharging = b.charging;
        r.accuracy = acc;
        r.updatedAtUnixSec = at;
        r.hasBatteryReport = true;
        out.push_back(r);
    }
    return out;
}

} // namespace tamado::wireless
