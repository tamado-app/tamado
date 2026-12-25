#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "battery/BatteryTypes.h"

namespace tamado::hidpp {

inline constexpr uint16_t kLogitechVendorId = 0x046D;
inline constexpr uint16_t kHidppUsagePage = 0xFF00;
inline constexpr uint16_t kHidppBleUsagePage = 0xFF43;
inline constexpr uint16_t kHidppBleUsage = 0x0202;

inline constexpr uint8_t kReportShort = 0x10;
inline constexpr uint8_t kReportLong = 0x11;
// Unoccupied 4-bit HID++ 2.0 SoftwareId (0x01 Linux kernel, 0x07 OpenRGB/fwupd, 0x08 libratbag,
// 0x0A LGSTrayEx, 0x0B Solaar >= 1.1.20, 0x0C mouse-control, 0x0D/0x0E G HUB, 0x0F firmware).
inline constexpr uint8_t kSoftwareId = 0x09;

inline constexpr uint16_t kFeatRoot = 0x0000;
inline constexpr uint16_t kFeatFeatureSet = 0x0001;
inline constexpr uint16_t kFeatDeviceName = 0x0005;
inline constexpr uint16_t kFeatBatteryLevelStatus = 0x1000;
inline constexpr uint16_t kFeatBatteryVoltage = 0x1001;
inline constexpr uint16_t kFeatUnifiedBattery = 0x1004;
inline constexpr uint16_t kFeatWirelessDeviceStatus = 0x1D4B;
inline constexpr uint16_t kFeatAdcMeasurement = 0x1F20;

inline constexpr uint8_t kErr20UnknownDevice = 0x08;
inline constexpr uint8_t kErr20ResourceError = 0x09;

enum class HidppBatteryFeature : uint8_t {
    None = 0,
    Unified1004,
    LevelStatus1000,
    Voltage1001,
    Adc1F20,
};

struct HidppBatteryInfo {
    int percent = -1;
    bool isCharging = false;
    BatteryAccuracy accuracy = BatteryAccuracy::Unknown;
    bool valid = false;
};

struct PassiveBatteryFrame {
    bool valid = false;
    bool isBroadcast = false;
    bool isWakeEvent = false;
    HidppBatteryInfo battery;
};

// Pure sleep-protection policy for Logitech BLE active control polls.
struct BlePollPolicy {
    static constexpr uint64_t kUserActiveWindowMs = 30ULL * 1000;
    static constexpr uint64_t kControlPollIntervalMs = 10ULL * 60 * 1000;
    static constexpr uint64_t kSleepBackoffMs = 15ULL * 60 * 1000;

    static bool CanSendActivePoll(bool activeAllowed,
                                  uint64_t userIdleMs,
                                  uint64_t nowMs,
                                  uint64_t nextAllowedMs,
                                  bool forceRefresh = false) {
        if (!activeAllowed) return false;
        if (userIdleMs >= kUserActiveWindowMs) return false;
        if (forceRefresh) return true;
        return nowMs >= nextAllowedMs;
    }

    static uint64_t NextPollAfterSuccess(uint64_t nowMs) {
        return nowMs + kControlPollIntervalMs;
    }

    static uint64_t NextPollAfterTimeout(uint64_t nowMs) {
        return nowMs + kSleepBackoffMs;
    }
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
    uint8_t swId,
    bool allowZeroOnDirectBle = false);

bool IsMatchingHidpp10Response(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t reg);

bool IsHidppErrorForDevice(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t& outErrorCode,
    bool allowZeroOnDirectBle = false);

// Strictly matches a HID++ 2.0 error (0x11 or 0x10 with buf[2]==0xFF) to OUR request so errors
// belonging to Logi Options+ / G HUB never abort our transaction.
bool IsHidpp20ErrorForRequest(
    const uint8_t* buf,
    size_t len,
    uint8_t deviceIndex,
    uint8_t featureIndex,
    uint8_t functionId,
    uint8_t swId,
    uint8_t& outErrorCode,
    bool allowZeroOnDirectBle = false);

// FEATURE_SET (0x0001) fn 1 getFeatureID(index): verifies that a resolved feature index really maps
// to the requested 16-bit feature ID (guards against stale lookup replies, Solaar #3393).
bool ParseFeatureSetId0001(const uint8_t* resp, size_t len, uint16_t& outFeatureId);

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

// Decodes unsolicited battery broadcasts (sw_id == 0), snooped battery status replies from other
// apps (e.g. Logi Options+ on fn 1 of 0x1004 — never fn 0 get_capabilities!), and wake-up events
// (0x1D4B WirelessDeviceStatus reconnect / 0x41 link-up).
PassiveBatteryFrame ParsePassiveHidpp20Frame(
    const uint8_t* buf,
    size_t len,
    uint8_t expectedDeviceIndex,
    bool allowZeroOnDirectBle,
    HidppBatteryFeature batteryFeature,
    uint8_t batteryFeatureIdx,
    const UnifiedBatteryCaps& unifiedCaps,
    uint8_t wirelessStatusFeatIdx = 0);

} // namespace tamado::hidpp
