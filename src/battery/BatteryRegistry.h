#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "battery/BatteryTypes.h"

namespace tamado {

std::wstring NormalizeContainerId(const std::wstring& raw);
DeviceCategory InferDeviceCategory(const std::wstring& name);
DeviceCategory InferDeviceCategoryFromBluetoothCod(uint32_t classOfDevice);
DeviceCategory InferDeviceCategoryFromBleAppearance(uint16_t appearance);
bool ParseBleBatteryPowerState2A1A(const uint8_t* data, size_t len, bool& outIsCharging);
bool ParseBleBatteryLevelStatus2BED(const uint8_t* data, size_t len, bool& outIsCharging);
std::wstring FormatZmkPartLabel(const std::wstring& userDesc, uint16_t formatDesc, size_t index, size_t total);
void ApplyZmkParts(BatteryReading& reading, const std::vector<BatteryPart>& parts);
std::wstring ShortenBatteryDeviceName(const std::wstring& rawName);
std::wstring FormatBatteryAge(int64_t updatedAtUnixSec, int64_t nowUnixSec);
std::wstring FormatBatterySource(BatterySource src);
std::wstring FormatBatteryTransport(BatterySource src);
std::vector<BatteryPart> ParseBatteryPartsString(const std::wstring& parts);
void ApplyCustomBatteryNames(
    BatterySnapshot& snapshot,
    const std::map<std::wstring, std::wstring>& customNames);
std::vector<BatteryDeviceView> PickCapsuleBatteries(
    const std::vector<BatteryDeviceView>& devices,
    int maxCount = 4,
    const std::vector<std::wstring>& priorityIds = {});

class BatteryRegistry {
public:
    void ReplaceSourceReadings(
        BatterySource source,
        const std::vector<BatteryReading>& readings,
        int64_t nowUnixSec);

    void UpsertReading(const BatteryReading& reading, int64_t nowUnixSec);
    bool ForgetDevice(const std::wstring& id);

    BatterySnapshot BuildSnapshot(
        int64_t nowUnixSec,
        int staleAfterSec = 600,
        int lowThresholdPercent = 20,
        bool isRefreshing = false) const;

private:
    struct DeviceEntry {
        std::wstring mergeKey;
        std::wstring containerId;
        std::map<BatterySource, BatteryReading> bySource;
    };

    std::map<std::wstring, DeviceEntry> entries_;
};

} // namespace tamado
