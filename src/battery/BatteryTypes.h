#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tamado {

enum class BatterySource {
    BluetoothLe,
    BluetoothClassic,
    LogitechHidpp,
    Unknown
};

enum class BatteryAccuracy {
    Exact,
    Coarse,
    Unknown
};

enum class BatteryFreshness {
    Fresh,
    Stale,
    NoData
};

enum class DeviceCategory {
    Mouse,
    Keyboard,
    Headset,
    Controller,
    Other
};

struct BatteryReading {
    std::wstring id;
    std::wstring containerId;
    std::wstring name;
    DeviceCategory category = DeviceCategory::Other;
    BatterySource source = BatterySource::Unknown;
    BatteryAccuracy accuracy = BatteryAccuracy::Unknown;
    int percent = -1;
    bool isCharging = false;
    bool isConnected = false;
    int64_t updatedAtUnixSec = 0;
    bool hasBatteryReport = false;
};

struct BatteryDeviceView {
    std::wstring id;
    std::wstring containerId;
    std::wstring name;
    std::wstring shortName;
    DeviceCategory category = DeviceCategory::Other;
    BatterySource source = BatterySource::Unknown;
    BatteryAccuracy accuracy = BatteryAccuracy::Unknown;
    int percent = -1;
    bool isCharging = false;
    bool isConnected = false;
    int64_t updatedAtUnixSec = 0;
    BatteryFreshness freshness = BatteryFreshness::NoData;
    bool isLow = false;
    std::wstring forecastText;
    std::wstring forecastStatusText;
    int forecastSamples = 0;
};

struct BatterySnapshot {
    std::vector<BatteryDeviceView> devices;
    int64_t lastRefreshUnixSec = 0;
    bool isRefreshing = false;
};

struct BatteryModuleConfig {
    bool enabled = true;
    bool showInCapsule = true;
    bool showInPopup = true;
    bool enableLogitechHidpp = true;
    int lowThresholdPercent = 20;
    int staleAfterSec = 600;
    int pollIntervalSec = 180;
};

} // namespace tamado
