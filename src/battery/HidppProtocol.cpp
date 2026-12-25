#include "battery/HidppProtocol.h"

#include <algorithm>

#include "battery/wireless/WirelessProtocols.h"

namespace tamado::hidpp {

std::array<uint8_t, 20> BuildHidpp20Request(
    uint8_t deviceIndex,
    uint8_t featureIndex,
    uint8_t functionId,
    uint8_t swId,
    const uint8_t* params,
    size_t paramLen) {
    std::array<uint8_t, 20> pkt{};
    pkt[0] = kReportLong;
    pkt[1] = deviceIndex;
    pkt[2] = featureIndex;
    pkt[3] = static_cast<uint8_t>(((functionId & 0x0F) << 4) | (swId & 0x0F));
    if (params && paramLen > 0) {
        const size_t n = std::min<size_t>(paramLen, 16);
        for (size_t i = 0; i < n; ++i) {
            pkt[4 + i] = params[i];
        }
    }
    return pkt;
}

std::array<uint8_t, 7> BuildHidpp10ReadRegister(
    uint8_t deviceIndex,
    uint8_t reg,
    uint8_t p0) {
    std::array<uint8_t, 7> pkt{};
    pkt[0] = kReportShort;
    pkt[1] = deviceIndex;
    pkt[2] = 0x81; // GET_REGISTER
    pkt[3] = reg;
    pkt[4] = p0;
    return pkt;
}

namespace {

bool DeviceIndexMatches(uint8_t actual, uint8_t expected, bool allowZeroOnDirectBle) {
    if (actual == expected) return true;
    return allowZeroOnDirectBle && expected == 0xFF && actual == 0x00;
}

} // namespace

bool IsMatchingHidpp20Response(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t featureIndex,
    uint8_t functionId,
    uint8_t swId,
    bool allowZeroOnDirectBle) {
    if (!buf || len < 7) return false;
    if (buf[0] != kReportLong && buf[0] != kReportShort) return false;
    if (!DeviceIndexMatches(buf[1], deviceIndex, allowZeroOnDirectBle)) return false;
    if (buf[2] != featureIndex) return false;
    const uint8_t fn = static_cast<uint8_t>((buf[3] >> 4) & 0x0F);
    const uint8_t sw = static_cast<uint8_t>(buf[3] & 0x0F);
    return fn == (functionId & 0x0F) && sw == (swId & 0x0F);
}

bool IsMatchingHidpp10Response(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t reg) {
    if (!buf || len < 7) return false;
    return buf[0] == kReportShort && buf[1] == deviceIndex && buf[2] == 0x81 && buf[3] == reg;
}

bool IsHidppErrorForDevice(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t& outErrorCode,
    bool allowZeroOnDirectBle) {
    if (!buf || len < 7) return false;
    if (!DeviceIndexMatches(buf[1], deviceIndex, allowZeroOnDirectBle)) return false;
    // HID++ 2.0 error: report=0x11 (or short 0x10 on some BLE/legacy firmwares), feat=0xFF, error=buf[5]
    if ((buf[0] == kReportLong || buf[0] == kReportShort) && buf[2] == 0xFF) {
        outErrorCode = buf[5];
        return true;
    }
    // HID++ 1.0 error: report=0x10, subId=0x8F, error=buf[5]
    if (buf[0] == kReportShort && buf[2] == 0x8F) {
        outErrorCode = buf[5];
        return true;
    }
    return false;
}

bool IsHidpp20ErrorForRequest(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t featureIndex,
    uint8_t functionId,
    uint8_t swId,
    uint8_t& outErrorCode,
    bool allowZeroOnDirectBle) {
    if (!buf || len < 7) return false;
    if ((buf[0] != kReportLong && buf[0] != kReportShort) || buf[2] != 0xFF) return false;
    if (!DeviceIndexMatches(buf[1], deviceIndex, allowZeroOnDirectBle)) return false;
    if (buf[3] != featureIndex) return false;
    const uint8_t expectedFnSw = static_cast<uint8_t>(((functionId & 0x0F) << 4) | (swId & 0x0F));
    if (buf[4] != expectedFnSw) return false;
    outErrorCode = buf[5];
    return true;
}

bool ParseFeatureSetId0001(const uint8_t* resp, size_t len, uint16_t& outFeatureId) {
    outFeatureId = 0;
    if (!resp || len < 6) return false;
    outFeatureId = static_cast<uint16_t>((static_cast<uint16_t>(resp[4]) << 8) | resp[5]);
    return true;
}

bool ParseUnifiedBattery1004(const uint8_t* resp, size_t len, HidppBatteryInfo& out) {
    out = {};
    if (!resp || len < 7) return false;

    const uint8_t soc = resp[4];
    const uint8_t levelFlags = resp[5];
    const uint8_t chargingStatus = resp[6];

    // 5..7 = invalid / thermal / error
    if (chargingStatus >= 5) {
        return false;
    }

    int pct = -1;
    BatteryAccuracy acc = BatteryAccuracy::Exact;
    if (soc > 0 && soc <= 100) {
        pct = soc;
    } else if (soc == 0 && levelFlags == 0) {
        pct = 0;
    } else if (levelFlags != 0) {
        acc = BatteryAccuracy::Coarse;
        if (levelFlags & 0x08) pct = 90;
        else if (levelFlags & 0x04) pct = 60;
        else if (levelFlags & 0x02) pct = 20;
        else if (levelFlags & 0x01) pct = 5;
    }
    if (pct < 0 || pct > 100) {
        return false;
    }

    // 0x1004 Unified Battery (Linux hidpp20_unifiedbattery_map_status):
    // 0 = discharging, 1 = charging, 2 = charging slow, 3 = complete/full, 4 = charging error (not charging).
    out.percent = pct;
    out.isCharging = (chargingStatus >= 1 && chargingStatus <= 3);
    out.accuracy = acc;
    out.valid = true;
    return true;
}

bool ParseUnifiedBatteryCapabilities1004(const uint8_t* resp, size_t len, UnifiedBatteryCaps& out) {
    out = {};
    if (!resp || len < 7) return false;
    out.supportedLevels = static_cast<uint8_t>(resp[4] & 0x0F);
    out.hasStateOfCharge = (resp[5] & 0x02) != 0;
    out.valid = true;
    return true;
}

bool ParseUnifiedBattery1004(const uint8_t* resp, size_t len, HidppBatteryInfo& out, const UnifiedBatteryCaps& caps) {
    if (!caps.valid) return ParseUnifiedBattery1004(resp, len, out);
    out = {};
    if (!resp || len < 7) return false;
    const uint8_t soc = resp[4];
    uint8_t levelFlags = static_cast<uint8_t>(resp[5] & 0x0F);
    if (caps.supportedLevels != 0) {
        levelFlags = static_cast<uint8_t>(levelFlags & caps.supportedLevels);
    }
    const uint8_t chargingStatus = resp[6];
    if (chargingStatus >= 5) return false;

    int pct = -1;
    BatteryAccuracy acc = BatteryAccuracy::Coarse;
    if (caps.hasStateOfCharge && soc > 0 && soc <= 100) {
        pct = soc;
        acc = BatteryAccuracy::Exact;
    } else if (levelFlags & 0x08) {
        pct = 90;
    } else if (levelFlags & 0x04) {
        pct = 60;
    } else if (levelFlags & 0x02) {
        pct = 20;
    } else if (levelFlags & 0x01) {
        pct = 5;
    }
    if (pct < 0) return false;
    out.percent = pct;
    out.isCharging = (chargingStatus >= 1 && chargingStatus <= 3);
    out.accuracy = acc;
    out.valid = true;
    return true;
}

bool ParseAdcMeasurement1F20(const uint8_t* resp, size_t len, HidppBatteryInfo& out) {
    out = {};
    if (!resp || len < 7) return false;
    const int mv = (static_cast<int>(resp[4]) << 8) | resp[5];
    const uint8_t flags = resp[6];
    if (!(flags & 0x01)) return false;  // headset off / no measurement: not 0 %
    const int pct = wireless::LipoMillivoltsToPercent(mv);
    if (pct < 0) return false;
    out.percent = pct;
    out.isCharging = (flags & 0x02) != 0;
    out.accuracy = BatteryAccuracy::Coarse;
    out.valid = true;
    return true;
}

bool ParseBatteryLevelStatus1000(const uint8_t* resp, size_t len, HidppBatteryInfo& out) {
    out = {};
    if (!resp || len < 7) return false;

    const uint8_t level = resp[4];
    const uint8_t status = resp[6];
    if (level > 100 || status >= 5) {
        return false;
    }
    // HID++ 2.0 0x1000 quirk (Linux hid-logitech-hidpp.c): level == 0 while charging means unknown, not 0%.
    if (status >= 1 && status <= 4 && level == 0) {
        return false;
    }

    out.percent = level;
    out.isCharging = (status >= 1 && status <= 4);
    out.accuracy = BatteryAccuracy::Exact;
    out.valid = true;
    return true;
}

int VoltageMvToPercent(uint16_t mv) {
    struct Point {
        uint16_t mv;
        int pct;
    };

    static constexpr Point kLiIonCurve[] = {
        {3500, 0},
        {3620, 10},
        {3700, 20},
        {3760, 35},
        {3820, 50},
        {3900, 70},
        {4020, 85},
        {4150, 100}
    };

    static constexpr Point kAaCurve[] = {
        {1050, 0},
        {1150, 15},
        {1220, 35},
        {1300, 60},
        {1400, 85},
        {1500, 100}
    };

    const Point* curve = nullptr;
    size_t count = 0;
    if (mv >= 2500) {
        curve = kLiIonCurve;
        count = std::size(kLiIonCurve);
    } else if (mv >= 900) {
        curve = kAaCurve;
        count = std::size(kAaCurve);
    } else {
        return -1;
    }

    if (mv <= curve[0].mv) return curve[0].pct;
    if (mv >= curve[count - 1].mv) return curve[count - 1].pct;

    for (size_t i = 1; i < count; ++i) {
        if (mv <= curve[i].mv) {
            const int dv = curve[i].mv - curve[i - 1].mv;
            const int dp = curve[i].pct - curve[i - 1].pct;
            return curve[i - 1].pct + ((mv - curve[i - 1].mv) * dp + dv / 2) / dv;
        }
    }
    return -1;
}

bool ParseBatteryVoltage1001(const uint8_t* resp, size_t len, HidppBatteryInfo& out) {
    out = {};
    if (!resp || len < 7) return false;

    const uint16_t mv = static_cast<uint16_t>((static_cast<uint16_t>(resp[4]) << 8) | resp[5]);
    const int pct = VoltageMvToPercent(mv);
    if (pct < 0) {
        return false;
    }

    // Linux hidpp20_battery_map_status_voltage: bit 7 = external power;
    // lower 3 bits when bit 7 set: 0 = charging, 1 = full, 2 = not charging.
    const uint8_t flags = resp[6];
    const bool extPower = (flags & 0x80) != 0;
    const uint8_t chargeBits = static_cast<uint8_t>(flags & 0x07);
    out.percent = pct;
    out.isCharging = extPower && (chargeBits == 0 || chargeBits == 1);
    out.accuracy = BatteryAccuracy::Coarse;
    out.valid = true;
    return true;
}

bool ParseHidpp10BatteryStatus07(const uint8_t* resp, size_t len, HidppBatteryInfo& out) {
    out = {};
    if (!resp || len < 7) return false;

    int pct = -1;
    switch (resp[4]) {
    case 1: pct = 5; break;
    case 3: pct = 20; break;
    case 5: pct = 55; break;
    case 7: pct = 90; break;
    default: return false;
    }

    const uint8_t chg = resp[5];
    out.percent = pct;
    out.isCharging = (chg == 0x21 || chg == 0x22 || chg == 0x25 || chg == 0x26);
    out.accuracy = BatteryAccuracy::Coarse;
    out.valid = true;
    return true;
}

bool ParseHidpp10BatteryMileage0D(const uint8_t* resp, size_t len, HidppBatteryInfo& out) {
    out = {};
    if (!resp || len < 7) return false;

    const uint8_t pct = resp[4];
    if (pct > 100) return false;

    const uint8_t stLow = static_cast<uint8_t>(resp[6] & 0x0F);
    const uint8_t stHigh = static_cast<uint8_t>((resp[6] >> 4) & 0x0F);
    const bool charging = (stLow >= 1 && stLow <= 3) || (stHigh >= 1 && stHigh <= 3);

    out.percent = pct;
    out.isCharging = charging;
    out.accuracy = BatteryAccuracy::Exact;
    out.valid = true;
    return true;
}

PassiveBatteryFrame ParsePassiveHidpp20Frame(
    const uint8_t* buf,
    size_t len,
    uint8_t expectedDeviceIndex,
    bool allowZeroOnDirectBle,
    HidppBatteryFeature batteryFeature,
    uint8_t batteryFeatureIdx,
    const UnifiedBatteryCaps& unifiedCaps,
    uint8_t wirelessStatusFeatIdx) {
    PassiveBatteryFrame out;
    if (!buf || len < 7) return out;
    if (buf[0] != kReportLong && buf[0] != kReportShort) return out;
    if (!DeviceIndexMatches(buf[1], expectedDeviceIndex, allowZeroOnDirectBle)) return out;

    const uint8_t featIdx = buf[2];
    if (featIdx == 0xFF || featIdx == 0x8F) return out;  // error report

    // HID++ 1.0 link-up notification (0x41) or 0x1D4B WirelessDeviceStatus reconnect broadcast (fn=0, sw=0, status=1).
    if (featIdx == 0x41) {
        out.isWakeEvent = true;
        return out;
    }
    const uint8_t fn = static_cast<uint8_t>((buf[3] >> 4) & 0x0F);
    const uint8_t sw = static_cast<uint8_t>(buf[3] & 0x0F);
    if (wirelessStatusFeatIdx != 0 && featIdx == wirelessStatusFeatIdx && fn == 0 && sw == 0 && buf[4] == 0x01) {
        out.isWakeEvent = true;
        return out;
    }

    if (batteryFeature == HidppBatteryFeature::None || batteryFeatureIdx == 0 || featIdx != batteryFeatureIdx) {
        return out;
    }

    bool ok = false;
    switch (batteryFeature) {
    case HidppBatteryFeature::Unified1004:
        // Event broadcast: fn=0, sw=0. Status response (incl. snooped Logi Options+): fn=1, sw!=0.
        // Strictly reject fn=0 with sw!=0 (get_capabilities response such as 0F 03, Solaar #3230).
        if ((sw == 0 && fn == 0) || (sw != 0 && fn == 1)) {
            ok = ParseUnifiedBattery1004(buf, len, out.battery, unifiedCaps);
        }
        break;
    case HidppBatteryFeature::LevelStatus1000:
        // Both broadcast event (fn=0, sw=0) and GetBatteryLevelStatus response (fn=0, sw!=0) use fn=0.
        if (fn == 0) {
            ok = ParseBatteryLevelStatus1000(buf, len, out.battery);
        }
        break;
    case HidppBatteryFeature::Voltage1001:
        if (fn == 0) {
            ok = ParseBatteryVoltage1001(buf, len, out.battery);
        }
        break;
    case HidppBatteryFeature::Adc1F20:
        if (fn == 0) {
            ok = ParseAdcMeasurement1F20(buf, len, out.battery);
        }
        break;
    case HidppBatteryFeature::None:
    default:
        break;
    }

    if (ok && out.battery.valid) {
        out.valid = true;
        out.isBroadcast = (sw == 0);
    }
    return out;
}

} // namespace tamado::hidpp
