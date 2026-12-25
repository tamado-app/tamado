#pragma once

// One HID top-level collection as Windows exposes it (pure data, no <windows.h>).
// Filled by the single-pass enumerator (HidEnumerator.cpp) and consumed by the pure
// profile matcher, the protocol families and the diagnostics exporter.

#include <cstdint>
#include <string>
#include <vector>

namespace tamado::wireless {

// HID report kinds as in HIDP_REPORT_TYPE (Input = 0, Output = 1, Feature = 2).
enum class HidReportKind : uint8_t { Input = 0, Output = 1, Feature = 2 };

// A battery-capable value usage declared by the report descriptor
// (Generic Device Controls 0x06:0x20 Battery Strength, Battery System 0x85:0x66 RemainingCapacity).
struct HidBatteryUsage {
    HidReportKind kind = HidReportKind::Feature;
    uint8_t reportId = 0;
    uint16_t usagePage = 0;
    uint16_t usage = 0;
    uint16_t linkCollection = 0;
    int32_t logicalMin = 0;
    int32_t logicalMax = 0;
};

struct HidCollectionInfo {
    std::wstring path;          // device interface path: used to open, never printed or exported
    std::wstring containerId;   // normalized "{...}" or empty; groups the interfaces of one USB device
    std::wstring productName;   // HidD_GetProductString (model name, never a serial)
    uint16_t vid = 0;
    uint16_t pid = 0;
    uint16_t version = 0;       // bcdDevice
    uint16_t usagePage = 0;
    uint16_t usage = 0;
    uint16_t inLen = 0;         // InputReportByteLength (with the report ID byte)
    uint16_t outLen = 0;        // OutputReportByteLength
    uint16_t featLen = 0;       // FeatureReportByteLength
    int interfaceNumber = -1;   // "mi_XX" of the path, -1 for single-interface devices
    int collectionNumber = -1;  // "colXX" of the path, -1 when the interface has one collection
    bool bluetooth = false;     // HID over Bluetooth Classic / LE (path or enumerator says so)
    bool bluetoothLe = false;   // HID over GATT (0x1812 / BTHLEDEVICE parent)
    bool isSystemBattery = false; // ACPI / CmBatt / HidBatt / CompBatt / Battery class (never polled as peripheral)
    bool isVirtual = false;     // Virtual HID driver (VHF / vJoy / ViGEm / RDP / SWD / UMB) — never reported as peripheral
    std::vector<uint8_t> inputReportIds;
    std::vector<uint8_t> outputReportIds;
    std::vector<uint8_t> featureReportIds;
    std::vector<HidBatteryUsage> batteryUsages;

    bool HasReportId(HidReportKind kind, uint8_t id) const;
    // Groups collections of one physical device: the container id, or VID:PID when it is missing.
    std::wstring DeviceKey() const;
};

// Parses "mi_02" / "col01" parts of a HID interface path (case-insensitive). Pure, unit-tested.
void ParseHidPathParts(const std::wstring& path, int& interfaceNumber, int& collectionNumber, bool& bluetooth,
                       bool* bluetoothLe = nullptr);

std::wstring FormatVidPid(uint16_t vid, uint16_t pid);  // "1D57:FA60"
std::wstring Hex4(uint16_t v);                            // "FF02"
std::wstring Hex2(uint8_t v);                             // "0A"

} // namespace tamado::wireless
