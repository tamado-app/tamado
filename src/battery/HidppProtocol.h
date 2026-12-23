#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "battery/BatteryTypes.h"

namespace tamado::hidpp {

inline constexpr uint16_t kLogitechVendorId = 0x046D;
inline constexpr uint16_t kHidppUsagePage = 0xFF00;

inline constexpr uint8_t kReportShort = 0x10;
inline constexpr uint8_t kReportLong = 0x11;
inline constexpr uint8_t kSoftwareId = 0x0A;

inline constexpr uint16_t kFeatRoot = 0x0000;
inline constexpr uint16_t kFeatDeviceName = 0x0005;
inline constexpr uint16_t kFeatBatteryLevelStatus = 0x1000;
inline constexpr uint16_t kFeatBatteryVoltage = 0x1001;
inline constexpr uint16_t kFeatUnifiedBattery = 0x1004;
inline constexpr uint16_t kFeatAdcMeasurement = 0x1F20;

struct HidppBatteryInfo {
    int percent = -1;
    bool isCharging = false;
    BatteryAccuracy accuracy = BatteryAccuracy::Unknown;
    bool valid = false;
};

std::array<uint8_t, 20> BuildHidpp20Request(
    uint8_t deviceIndex,
    uint8_t featureIndex,
    uint8_t functionId,
    uint8_t swId,
    const uint8_t* params = nullptr,
    size_t paramLen = 0);

std::array<uint8_t, 7> BuildHidpp10ReadRegister(
    uint8_t deviceIndex,
    uint8_t reg,
    uint8_t p0 = 0);

bool IsMatchingHidpp20Response(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t featureIndex,
    uint8_t functionId,
    uint8_t swId);

bool IsMatchingHidpp10Response(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t reg);

bool IsHidppErrorForDevice(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t& outErrorCode);

bool ParseUnifiedBattery1004(const uint8_t* resp, size_t len, HidppBatteryInfo& out);

// 0x1004 fn 0 get_capabilities: [4] supported level bits, [5] flags (bit 1 = state of charge in %).
struct UnifiedBatteryCaps {
    bool valid = false;
    uint8_t supportedLevels = 0;
    bool hasStateOfCharge = false;
};
bool ParseUnifiedBatteryCapabilities1004(const uint8_t* resp, size_t len, UnifiedBatteryCaps& out);
// 0x1004 fn 1 with known capabilities: without the SoC flag the SoC byte is ignored (never "0 %"),
// the level bits give a coarse value; a SoC of 0 is never taken as 0 % either.
bool ParseUnifiedBattery1004(const uint8_t* resp, size_t len, HidppBatteryInfo& out, const UnifiedBatteryCaps& caps);
// 0x1F20 ADC measurement (G533 / G535 / G733 / G935 / PRO X headsets): [4..5] mV (BE), [6] flags
// (bit 0 = measurement valid / headset on, bit 1 = charging). Coarse, from the Li-Po curve.
bool ParseAdcMeasurement1F20(const uint8_t* resp, size_t len, HidppBatteryInfo& out);
bool ParseBatteryLevelStatus1000(const uint8_t* resp, size_t len, HidppBatteryInfo& out);
int VoltageMvToPercent(uint16_t mv);
bool ParseBatteryVoltage1001(const uint8_t* resp, size_t len, HidppBatteryInfo& out);
bool ParseHidpp10BatteryStatus07(const uint8_t* resp, size_t len, HidppBatteryInfo& out);
bool ParseHidpp10BatteryMileage0D(const uint8_t* resp, size_t len, HidppBatteryInfo& out);

} // namespace tamado::hidpp
