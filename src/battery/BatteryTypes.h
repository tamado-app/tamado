#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tamado {

// Values are persisted as integers (battery_model.json): append new sources at the end only.
enum class BatterySource {
    BluetoothLe,
    BluetoothClassic,
    LogitechHidpp,
    Unknown,
    Receiver24,   // vendor 2.4 GHz receivers (CompX, Beken, Rapoo, SONiX, Razer, G435 rev.2 ...)
    Gamepad,      // DualSense / DualShock 4 (HID), Xbox (Windows.Gaming.Input / XInput)
    HidStandard,  // Battery Strength / RemainingCapacity of the HID descriptor
    AppleBle,     // AirPods / Beats proximity advertisements (listen only)
    LogitechBle,  // Logitech HID++ 2.0 over Bluetooth LE (Win32 HID-over-GATT 0xFF43)
    TwsRfcomm,    // Non-Apple TWS headphones over short Win32 Classic RFCOMM sessions
};
inline constexpr int kLastBatterySourceValue = static_cast<int>(BatterySource::TwsRfcomm);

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

struct BatteryPart {
    std::wstring label;
    int percent = -1;
    bool isCharging = false;
    bool operator==(const BatteryPart&) const = default;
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
    std::wstring note;  // short hint instead of a level ("подключите по Bluetooth", "заряжается по кабелю")
    std::wstring parts; // levels of the parts of one device ("Л 80 · П 70 · Кейс 40"), shown under the name
    std::vector<BatteryPart> partList;
    uint64_t bluetoothAddress = 0; // Classic Bluetooth 48-bit BTH_ADDR (in-memory only, never persisted)
};

struct BatteryDeviceView {
    std::wstring id;
    std::wstring containerId;
    std::wstring name;
    std::wstring shortName;
    bool isRenamed = false;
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
    std::wstring note;
    std::wstring parts;  // "Л 80 · П 70 · Кейс 40" for AirPods-like devices
    std::vector<BatteryPart> partList;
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
    bool enableWirelessHid = true;        // 2.4 GHz receivers, gamepads and the standard HID battery
    bool enableWirelessExperimental = false;  // active requests of the unproven Wave 2 families
    bool pauseActiveInFullscreen = true;  // no output / feature requests while a game is fullscreen
    bool enableAppleBle = true;           // AirPods / Beats levels from their BLE advertisements
    bool enableTwsRfcomm = true;          // Non-Apple TWS levels via short Classic RFCOMM sessions
    int lowThresholdPercent = 20;
    int staleAfterSec = 600;
    int pollIntervalSec = 180;
    std::wstring profilesPath;            // optional device_profiles.json in the data folder
};

} // namespace tamado
