#include "battery/BluetoothLeAdapter.h"

#include <algorithm>
#include <condition_variable>
#include <ctime>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Storage.Streams.h>

#include "app/WinrtAwait.h"
#include "battery/BatteryRegistry.h"

namespace tamado {

namespace {

using winrt::Windows::Devices::Bluetooth::BluetoothCacheMode;
using winrt::Windows::Devices::Bluetooth::BluetoothLEDevice;
using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCharacteristic;
using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCharacteristicProperties;
using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCharacteristicUuids;
using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattClientCharacteristicConfigurationDescriptorValue;
using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCommunicationStatus;
using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattDeviceService;
using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattServiceUuids;
using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattValueChangedEventArgs;
using winrt::Windows::Devices::Enumeration::DeviceInformation;
using winrt::Windows::Devices::Enumeration::DeviceInformationCollection;
using winrt::Windows::Foundation::AsyncStatus;
using winrt::Windows::Foundation::IAsyncOperation;
using winrt::Windows::Storage::Streams::DataReader;
using winrt::Windows::Storage::Streams::IBuffer;

int ExtractBatteryPercent(const IBuffer& buffer) {
    if (!buffer || buffer.Length() < 1) return -1;
    try {
        DataReader reader = DataReader::FromBuffer(buffer);
        const uint8_t pct = reader.ReadByte();
        if (pct <= 100) {
            return static_cast<int>(pct);
        }
    } catch (...) {
    }
    return -1;
}

bool ReadBufferBytes(const IBuffer& buffer, std::vector<uint8_t>& out) {
    out.clear();
    if (!buffer || buffer.Length() == 0) return false;
    try {
        DataReader reader = DataReader::FromBuffer(buffer);
        const uint32_t len = std::min<uint32_t>(buffer.Length(), 64u);
        out.resize(len);
        reader.ReadBytes(out);
        return !out.empty();
    } catch (...) {
    }
    return false;
}

bool TryReadBleChargingStatus(
    const GattDeviceService& svc,
    const std::atomic<bool>& stopFlag,
    bool& outIsCharging) {
    static constexpr winrt::guid kBatteryPowerStateUuid{
        0x00002A1A, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB}};
    static constexpr winrt::guid kBatteryLevelStatusUuid{
        0x00002BED, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB}};

    auto probeChar = [&](const winrt::guid& uuid, bool (*parser)(const uint8_t*, size_t, bool&)) -> bool {
        auto charsOpt = AwaitWithTimeout(
            svc.GetCharacteristicsForUuidAsync(uuid, BluetoothCacheMode::Cached), 500, stopFlag);
        if (!charsOpt.has_value() || !*charsOpt ||
            charsOpt->Status() != GattCommunicationStatus::Success ||
            charsOpt->Characteristics().Size() == 0) {
            return false;
        }
        GattCharacteristic ch = charsOpt->Characteristics().GetAt(0);
        auto readOpt = AwaitWithTimeout(ch.ReadValueAsync(BluetoothCacheMode::Uncached), 1200, stopFlag);
        if (!readOpt.has_value() || !*readOpt || readOpt->Status() != GattCommunicationStatus::Success) {
            return false;
        }
        std::vector<uint8_t> bytes;
        if (!ReadBufferBytes(readOpt->Value(), bytes)) return false;
        return parser(bytes.data(), bytes.size(), outIsCharging);
    };

    if (probeChar(kBatteryLevelStatusUuid, &ParseBleBatteryLevelStatus2BED)) return true;
    if (probeChar(kBatteryPowerStateUuid, &ParseBleBatteryPowerState2A1A)) return true;
    return false;
}

std::wstring ReadZmkServiceLabel(
    const GattCharacteristic& ch,
    size_t index,
    size_t total,
    const std::atomic<bool>& stopFlag) {
    static constexpr winrt::guid kUserDescriptionUuid{
        0x00002901, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB}};
    static constexpr winrt::guid kPresentationFormatUuid{
        0x00002904, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB}};

    std::wstring userDesc;
    uint16_t formatDesc = 0;
    try {
        auto descOpt = AwaitWithTimeout(
            ch.GetDescriptorsForUuidAsync(kUserDescriptionUuid, BluetoothCacheMode::Cached), 500, stopFlag);
        if (descOpt.has_value() && *descOpt && descOpt->Status() == GattCommunicationStatus::Success &&
            descOpt->Descriptors().Size() > 0) {
            auto rdOpt = AwaitWithTimeout(
                descOpt->Descriptors().GetAt(0).ReadValueAsync(BluetoothCacheMode::Cached), 800, stopFlag);
            if (rdOpt.has_value() && *rdOpt && rdOpt->Status() == GattCommunicationStatus::Success) {
                std::vector<uint8_t> bytes;
                if (ReadBufferBytes(rdOpt->Value(), bytes)) {
                    const std::string utf8(bytes.begin(), bytes.end());
                    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
                    if (needed > 0) {
                        userDesc.resize(static_cast<size_t>(needed));
                        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), userDesc.data(), needed);
                    }
                }
            }
        }
    } catch (...) {
    }
    if (userDesc.empty()) {
        try {
            auto fmtOpt = AwaitWithTimeout(
                ch.GetDescriptorsForUuidAsync(kPresentationFormatUuid, BluetoothCacheMode::Cached), 500, stopFlag);
            if (fmtOpt.has_value() && *fmtOpt && fmtOpt->Status() == GattCommunicationStatus::Success &&
                fmtOpt->Descriptors().Size() > 0) {
                auto rdOpt = AwaitWithTimeout(
                    fmtOpt->Descriptors().GetAt(0).ReadValueAsync(BluetoothCacheMode::Cached), 800, stopFlag);
                if (rdOpt.has_value() && *rdOpt && rdOpt->Status() == GattCommunicationStatus::Success) {
                    std::vector<uint8_t> bytes;
                    if (ReadBufferBytes(rdOpt->Value(), bytes) && bytes.size() >= 7) {
                        formatDesc = static_cast<uint16_t>(bytes[5]) | (static_cast<uint16_t>(bytes[6]) << 8);
                    }
                }
            }
        } catch (...) {
        }
    }
    return FormatZmkPartLabel(userDesc, formatDesc, index, total);
}

std::wstring PropertyToContainerId(const winrt::Windows::Foundation::IInspectable& prop) {
    if (!prop) return {};
    try {
        auto pv = prop.try_as<winrt::Windows::Foundation::IPropertyValue>();
        if (pv) {
            if (pv.Type() == winrt::Windows::Foundation::PropertyType::Guid) {
                const winrt::guid g = pv.GetGuid();
                wchar_t buf[64]{};
                swprintf_s(buf, L"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                           g.Data1, g.Data2, g.Data3,
                           g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
                           g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
                return NormalizeContainerId(buf);
            }
            if (pv.Type() == winrt::Windows::Foundation::PropertyType::String) {
                return NormalizeContainerId(pv.GetString().c_str());
            }
        }
    } catch (...) {
    }
    return {};
}

bool PropertyToBool(const winrt::Windows::Foundation::IInspectable& prop) {
    if (!prop) return false;
    try {
        auto pv = prop.try_as<winrt::Windows::Foundation::IPropertyValue>();
        if (pv && pv.Type() == winrt::Windows::Foundation::PropertyType::Boolean) {
            return pv.GetBoolean();
        }
    } catch (...) {
    }
    return false;
}

} // namespace

struct BluetoothLeAdapter::Impl {
    struct Subscription {
        std::wstring devId;
        uint16_t serviceHandle = 0;
        BluetoothLEDevice device{nullptr};
        GattDeviceService service{nullptr};
        GattCharacteristic characteristic{nullptr};
        winrt::event_token token{};
    };

    std::mutex subMutex;
    std::vector<Subscription> subs;
    // Persistent per-device ZMK multi-battery map keyed by GATT service AttributeHandle.
    // Shared between periodic Query() and live ValueChanged callbacks so halves stay in sync.
    std::map<std::wstring, std::map<uint16_t, BatteryPart>> zmkPartsByDev;

    bool HasSubscription(const std::wstring& devId, uint16_t serviceHandle) {
        std::lock_guard<std::mutex> lk(subMutex);
        for (const auto& s : subs) {
            if (s.devId == devId && s.serviceHandle == serviceHandle) return true;
        }
        return false;
    }

    std::vector<BatteryPart> UpdateZmkPart(const std::wstring& devId, uint16_t handle, const BatteryPart& part) {
        std::lock_guard<std::mutex> lk(subMutex);
        auto& byHandle = zmkPartsByDev[devId];
        byHandle[handle] = part;
        std::vector<BatteryPart> out;
        out.reserve(byHandle.size());
        for (const auto& [h, p] : byHandle) {
            out.push_back(p);
        }
        return out;
    }

    static void CloseSubscriptionsBatch(std::vector<Subscription>& batch) {
        if (batch.empty()) return;
        for (auto& s : batch) {
            try {
                if (s.characteristic && s.token.value != 0) {
                    s.characteristic.ValueChanged(s.token);
                    s.token.value = 0;
                }
            } catch (...) {
            }
        }
        // Let in-flight WinRT callbacks drain across Modern Standby transitions before closing services.
        Sleep(100);
        for (auto& s : batch) {
            try {
                if (s.service) s.service.Close();
            } catch (...) {
            }
        }
        std::unordered_set<void*> closedDevs;
        for (auto& s : batch) {
            try {
                if (s.device) {
                    void* abi = winrt::get_abi(s.device);
                    if (closedDevs.insert(abi).second) {
                        s.device.Close();
                    }
                }
            } catch (...) {
            }
        }
        batch.clear();
    }

    void PruneDisconnected(const std::unordered_set<std::wstring>& connectedIds) {
        std::vector<Subscription> toClose;
        {
            std::lock_guard<std::mutex> lk(subMutex);
            for (auto it = subs.begin(); it != subs.end();) {
                if (connectedIds.find(it->devId) == connectedIds.end()) {
                    toClose.push_back(std::move(*it));
                    it = subs.erase(it);
                } else {
                    ++it;
                }
            }
            for (auto it = zmkPartsByDev.begin(); it != zmkPartsByDev.end();) {
                if (connectedIds.find(it->first) == connectedIds.end()) {
                    it = zmkPartsByDev.erase(it);
                } else {
                    ++it;
                }
            }
        }
        CloseSubscriptionsBatch(toClose);
    }

    void ClearAll() {
        std::vector<Subscription> toClose;
        {
            std::lock_guard<std::mutex> lk(subMutex);
            toClose.swap(subs);
            zmkPartsByDev.clear();
        }
        CloseSubscriptionsBatch(toClose);
    }
};

BluetoothLeAdapter::BluetoothLeAdapter() : impl_(std::make_shared<Impl>()) {}

BluetoothLeAdapter::~BluetoothLeAdapter() {
    ClearSubscriptions();
}

void BluetoothLeAdapter::ClearSubscriptions() {
    if (impl_) {
        impl_->ClearAll();
    }
}

std::vector<BatteryReading> BluetoothLeAdapter::Query(
    const std::atomic<bool>& stopFlag,
    const LiveUpdateCallback& onLiveUpdate) {
    std::vector<BatteryReading> results;
    if (stopFlag.load()) return results;

    try {
        auto props = winrt::single_threaded_vector<winrt::hstring>({
            L"System.Devices.Aep.ContainerId",
            L"System.Devices.Aep.IsConnected"
        });
        const winrt::hstring selector = BluetoothLEDevice::GetDeviceSelectorFromPairingState(true);
        auto listOpt = AwaitWithTimeout<DeviceInformationCollection>(
            DeviceInformation::FindAllAsync(selector, props), 3000, stopFlag);
        if (!listOpt.has_value() || !*listOpt) {
            return results;
        }

        std::unordered_set<std::wstring> connectedIds;
        const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));

        for (const DeviceInformation& di : *listOpt) {
            if (stopFlag.load()) break;

            bool isConnected = false;
            std::wstring containerId;
            try {
                const auto propMap = di.Properties();
                if (propMap.HasKey(L"System.Devices.Aep.IsConnected")) {
                    isConnected = PropertyToBool(propMap.Lookup(L"System.Devices.Aep.IsConnected"));
                }
                if (propMap.HasKey(L"System.Devices.Aep.ContainerId")) {
                    containerId = PropertyToContainerId(propMap.Lookup(L"System.Devices.Aep.ContainerId"));
                }
            } catch (...) {
            }

            // Никогда не будим и не дергаем GATT на отключённых/спящих устройствах
            if (!isConnected) {
                continue;
            }

            const std::wstring devId(di.Id().c_str());
            const std::wstring devName(di.Name().c_str());
            connectedIds.insert(devId);

            BatteryReading reading;
            reading.id = !containerId.empty() ? containerId : (L"ble:" + devId);
            reading.containerId = containerId;
            reading.name = devName.empty() ? L"Bluetooth LE" : devName;
            reading.category = InferDeviceCategory(reading.name);
            reading.source = BatterySource::BluetoothLe;
            reading.isConnected = true;

            auto devOpt = AwaitWithTimeout<BluetoothLEDevice>(
                BluetoothLEDevice::FromIdAsync(di.Id()), 2500, stopFlag);
            if (!devOpt.has_value() || !*devOpt) {
                results.push_back(std::move(reading));
                continue;
            }

            BluetoothLEDevice bleDev = *devOpt;
            try {
                const auto app = bleDev.Appearance();
                if (app) {
                    const DeviceCategory appCat = InferDeviceCategoryFromBleAppearance(app.RawValue());
                    if (appCat != DeviceCategory::Other) {
                        reading.category = appCat;
                    }
                }
            } catch (...) {
            }
            bool keepDevOpen = false;

            try {
                auto svcOpt = AwaitWithTimeout(
                    bleDev.GetGattServicesForUuidAsync(GattServiceUuids::Battery(), BluetoothCacheMode::Uncached),
                    2500, stopFlag);
                if (!svcOpt.has_value() || !*svcOpt || svcOpt->Status() != GattCommunicationStatus::Success) {
                    svcOpt = AwaitWithTimeout(
                        bleDev.GetGattServicesForUuidAsync(GattServiceUuids::Battery(), BluetoothCacheMode::Cached),
                        1500, stopFlag);
                }

                if (svcOpt.has_value() && *svcOpt && svcOpt->Status() == GattCommunicationStatus::Success &&
                    svcOpt->Services().Size() > 0) {
                    const uint32_t svcCount = svcOpt->Services().Size();
                    const bool isMulti = (svcCount > 1);
                    std::vector<BatteryPart> zmkParts;

                    for (uint32_t si = 0; si < svcCount; ++si) {
                        if (stopFlag.load()) break;
                        GattDeviceService svc = svcOpt->Services().GetAt(si);
                        const uint16_t svcHandle = svc.AttributeHandle();
                        bool keepSvcOpen = false;

                        auto charsOpt = AwaitWithTimeout(
                            svc.GetCharacteristicsForUuidAsync(GattCharacteristicUuids::BatteryLevel(), BluetoothCacheMode::Uncached),
                            2500, stopFlag);
                        if (charsOpt.has_value() && *charsOpt && charsOpt->Status() == GattCommunicationStatus::Success &&
                            charsOpt->Characteristics().Size() > 0) {
                            GattCharacteristic ch = charsOpt->Characteristics().GetAt(0);
                            int pct = -1;
                            auto readOpt = AwaitWithTimeout(
                                ch.ReadValueAsync(BluetoothCacheMode::Uncached), 2500, stopFlag);
                            if (readOpt.has_value() && *readOpt && readOpt->Status() == GattCommunicationStatus::Success) {
                                pct = ExtractBatteryPercent(readOpt->Value());
                            }

                            // Optional standard GATT charging status (0x2BED Battery Level Status > 0x2A1A Battery Power State)
                            bool bleCharging = false;
                            TryReadBleChargingStatus(svc, stopFlag, bleCharging);

                            std::wstring partLabel;
                            if (isMulti) {
                                partLabel = ReadZmkServiceLabel(ch, si, svcCount, stopFlag);
                            }

                            if (pct >= 0) {
                                if (isMulti) {
                                    zmkParts = impl_->UpdateZmkPart(devId, svcHandle, BatteryPart{partLabel, pct, bleCharging});
                                } else {
                                    zmkParts = {BatteryPart{L"", pct, bleCharging}};
                                }
                            }

                            // Подписываемся на ValueChanged, если поддерживается Notify и ещё не подписаны
                            const auto cProps = ch.CharacteristicProperties();
                            const bool canNotify = (static_cast<uint32_t>(cProps) &
                                                    static_cast<uint32_t>(GattCharacteristicProperties::Notify)) != 0;
                            if (canNotify && onLiveUpdate && !impl_->HasSubscription(devId, svcHandle)) {
                                BatteryReading templateReading = reading;
                                std::weak_ptr<Impl> weakImpl = impl_;
                                auto token = ch.ValueChanged([templateReading, onLiveUpdate, weakImpl, devId, svcHandle, isMulti, partLabel, bleCharging](
                                    const GattCharacteristic&, const GattValueChangedEventArgs& args) mutable {
                                    const int livePct = ExtractBatteryPercent(args.CharacteristicValue());
                                    if (livePct < 0) return;
                                    auto locked = weakImpl.lock();
                                    if (!locked) return;
                                    templateReading.updatedAtUnixSec = static_cast<int64_t>(std::time(nullptr));
                                    templateReading.isConnected = true;
                                    if (isMulti) {
                                        const auto allParts = locked->UpdateZmkPart(
                                            devId, svcHandle, BatteryPart{partLabel, livePct, bleCharging});
                                        ApplyZmkParts(templateReading, allParts);
                                    } else {
                                        templateReading.percent = livePct;
                                        templateReading.accuracy = BatteryAccuracy::Exact;
                                        templateReading.hasBatteryReport = true;
                                    }
                                    onLiveUpdate(templateReading);
                                });

                                auto cccdOpt = AwaitWithTimeout(
                                    ch.WriteClientCharacteristicConfigurationDescriptorAsync(
                                        GattClientCharacteristicConfigurationDescriptorValue::Notify),
                                    1500, stopFlag);
                                if (cccdOpt.has_value() && *cccdOpt == GattCommunicationStatus::Success) {
                                    std::lock_guard<std::mutex> lk(impl_->subMutex);
                                    impl_->subs.push_back(Impl::Subscription{devId, svcHandle, bleDev, svc, ch, token});
                                    keepSvcOpen = true;
                                    keepDevOpen = true;
                                } else {
                                    try {
                                        ch.ValueChanged(token);
                                    } catch (...) {
                                    }
                                }
                            }
                        }
                        if (!keepSvcOpen && svc) {
                            try {
                                svc.Close();
                            } catch (...) {
                            }
                        }
                    }

                    if (!zmkParts.empty()) {
                        reading.updatedAtUnixSec = nowSec;
                        ApplyZmkParts(reading, zmkParts);
                    }
                }
            } catch (...) {
            }

            if (!keepDevOpen) {
                try {
                    bleDev.Close();
                } catch (...) {
                }
            }

            results.push_back(std::move(reading));
        }

        impl_->PruneDisconnected(connectedIds);
    } catch (...) {
    }

    return results;
}

} // namespace tamado
