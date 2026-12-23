#include "battery/AppleBleAdapter.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <ctime>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Storage.Streams.h>

#include "app/I18n.h"
#include "battery/AppleProximity.h"

namespace tamado {

namespace {

using winrt::Windows::Devices::Bluetooth::Advertisement::BluetoothLEAdvertisementBytePattern;
using winrt::Windows::Devices::Bluetooth::Advertisement::BluetoothLEAdvertisementReceivedEventArgs;
using winrt::Windows::Devices::Bluetooth::Advertisement::BluetoothLEAdvertisementWatcher;
using winrt::Windows::Devices::Bluetooth::Advertisement::BluetoothLEAdvertisementWatcherStatus;
using winrt::Windows::Devices::Bluetooth::Advertisement::BluetoothLEScanningMode;
using winrt::Windows::Storage::Streams::DataReader;
using winrt::Windows::Storage::Streams::DataWriter;

constexpr uint16_t kAppleCompanyId = 0x004C;
constexpr uint8_t kManufacturerSpecificData = 0xFF;
struct Sample {
    ApplePodsStatus status;
    int rssi = -127;
    ULONGLONG tick = 0;
};

} // namespace

struct AppleBleAdapter::Impl : std::enable_shared_from_this<AppleBleAdapter::Impl> {
    std::mutex mutex;
    AppleScanSchedule schedule;
    std::atomic<bool> scanRequested{false};
    std::atomic<bool> hasTargets{false};
    std::wstring targetIds;  // of the connected headphones: a change means a new connection
    BluetoothLEAdvertisementWatcher watcher{nullptr};
    winrt::event_token receivedToken{};
    bool watching = false;
    bool firstSignalled = false;
    bool changedSinceQuery = false;
    std::function<void()> onFirstData;
    std::map<uint64_t, Sample> samples;  // by the (rotating) advertisement address

    void OnReceived(const BluetoothLEAdvertisementReceivedEventArgs& args) {
        const int rssi = args.RawSignalStrengthInDBm();
        if (rssi < kAppleRssiFloorDbm) return;  // far away: a neighbour's headphones, or out of range
        std::function<void()> notify;
        for (const auto& md : args.Advertisement().ManufacturerData()) {
            if (md.CompanyId() != kAppleCompanyId) continue;
            const auto buffer = md.Data();
            std::vector<uint8_t> bytes(buffer.Length());
            if (bytes.empty()) continue;
            DataReader::FromBuffer(buffer).ReadBytes(bytes);
            ApplePodsStatus s;
            if (!DecodeAppleProximity(bytes, s)) continue;
            std::lock_guard lock(mutex);
            const auto [it, inserted] = samples.try_emplace(args.BluetoothAddress());
            Sample& slot = it->second;
            changedSinceQuery = changedSinceQuery || inserted || !(slot.status == s);
            slot.status = s;
            slot.rssi = rssi;
            slot.tick = GetTickCount64();
            if (!firstSignalled) {
                firstSignalled = true;
                notify = onFirstData;
            }
        }
        if (notify) notify();
    }

    void Start() {
        if (watching) return;
        try {
            watcher = BluetoothLEAdvertisementWatcher();
            watcher.ScanningMode(BluetoothLEScanningMode::Passive);
            // The OS delivers only manufacturer data that starts with 4C 00 07 19 (Apple, Proximity Pairing).
            DataWriter w;
            w.WriteBytes(winrt::array_view<const uint8_t>{0x4C, 0x00, 0x07, 0x19});
            watcher.AdvertisementFilter().BytePatterns().Append(
                BluetoothLEAdvertisementBytePattern(kManufacturerSpecificData, 0, w.DetachBuffer()));
            auto signal = watcher.SignalStrengthFilter();
            signal.InRangeThresholdInDBm(static_cast<int16_t>(kAppleRssiFloorDbm));
            signal.OutOfRangeThresholdInDBm(static_cast<int16_t>(kAppleRssiFloorDbm - 15));
            signal.OutOfRangeTimeout(winrt::Windows::Foundation::TimeSpan{std::chrono::seconds(10)});
            signal.SamplingInterval(winrt::Windows::Foundation::TimeSpan{std::chrono::seconds(1)});
            // Unsubscribing does not wait for a handler that already runs on another thread.
            receivedToken = watcher.Received([weak = weak_from_this()](const BluetoothLEAdvertisementWatcher&,
                                                                       const BluetoothLEAdvertisementReceivedEventArgs& args) {
                const auto self = weak.lock();
                if (!self) return;
                try {
                    self->OnReceived(args);
                } catch (...) {
                }
            });
            watcher.Start();
            watching = true;
            firstSignalled = false;
        } catch (...) {
            StopWatcher();
        }
    }

    void StopWatcher() {
        if (watcher) {
            try {
                if (receivedToken.value) watcher.Received(receivedToken);
                watcher.Stop();
            } catch (...) {
            }
        }
        receivedToken = {};
        watcher = nullptr;
        watching = false;
    }

    void Forget() {
        StopWatcher();
        schedule.Reset();
        targetIds.clear();
        hasTargets.store(false);
        std::lock_guard lock(mutex);
        samples.clear();
    }
};

AppleBleAdapter::AppleBleAdapter() : impl_(std::make_shared<Impl>()) {}

AppleBleAdapter::~AppleBleAdapter() {
    SetOnFirstData({});  // a late handler must not call into the owner that is being destroyed
    Stop();
}

void AppleBleAdapter::RequestScan() {
    impl_->scanRequested.store(true);
}

bool AppleBleAdapter::HasTargets() const {
    return impl_->hasTargets.load();
}

uint64_t AppleBleAdapter::ScanWindowEndMs() const {
    return impl_->watching ? impl_->schedule.WindowEndMs() : 0;
}

bool AppleBleAdapter::EndScanWindow() {
    impl_->StopWatcher();
    std::lock_guard lock(impl_->mutex);
    return std::exchange(impl_->changedSinceQuery, false);
}

void AppleBleAdapter::SetOnFirstData(std::function<void()> callback) {
    std::lock_guard lock(impl_->mutex);
    impl_->onFirstData = std::move(callback);
}

void AppleBleAdapter::Stop() {
    if (impl_) impl_->Forget();
}

bool AppleBleAdapter::IsWatching() const {
    return impl_ && impl_->watching;
}

std::vector<BatteryReading> AppleBleAdapter::Query(const std::vector<BatteryReading>& classic, bool enabled) {
    std::vector<BatteryReading> out;
    struct Target {
        const BatteryReading* card;
        AppleAudioFamily family;
    };
    std::vector<Target> targets;
    for (const auto& r : classic) {
        if (!r.isConnected) continue;
        const AppleAudioFamily f = AppleFamilyFromName(r.name);
        if (f != AppleAudioFamily::Unknown) targets.push_back({&r, f});
    }
    if (!enabled || targets.empty()) {
        if (impl_->hasTargets.load() || impl_->watching) impl_->Forget();
        return out;
    }
    std::wstring ids;
    for (const auto& t : targets) ids += t.card->id + L"\n";
    const bool newlyConnected = ids != impl_->targetIds;
    impl_->targetIds = ids;
    impl_->hasTargets.store(true);
    if (impl_->watching && impl_->watcher) {
        try {
            if (impl_->watcher.Status() == BluetoothLEAdvertisementWatcherStatus::Aborted) impl_->StopWatcher();
        } catch (...) {
            impl_->StopWatcher();
        }
    }
    const ULONGLONG now = GetTickCount64();
    if (impl_->watching && !impl_->schedule.Scanning(now)) impl_->StopWatcher();
    if (impl_->schedule.ShouldStart(now, newlyConnected, impl_->scanRequested.exchange(false)) && !impl_->watching) {
        impl_->Start();
    }

    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    std::lock_guard lock(impl_->mutex);
    impl_->changedSinceQuery = false;
    for (auto it = impl_->samples.begin(); it != impl_->samples.end();) {
        it = now - it->second.tick > AppleScanSchedule::kSampleForgetMs ? impl_->samples.erase(it) : std::next(it);
    }
    for (const auto& t : targets) {
        const Sample* best = nullptr;
        for (const auto& [addr, s] : impl_->samples) {
            if (now - s.tick > AppleScanSchedule::kSampleFreshMs) continue;
            if (AppleModelFamily(s.status.model) != t.family) continue;
            if (!best || IsBetterAppleSample({s.tick, s.rssi}, {best->tick, best->rssi})) best = &s;
        }
        if (!best) continue;
        const int pct = ApplePodsMainPercent(best->status);
        if (pct < 0) continue;  // only the case is known: keep the Bluetooth card as it is
        BatteryReading r;
        r.id = t.card->id;
        r.containerId = t.card->containerId;
        r.name = t.card->name;
        r.category = DeviceCategory::Headset;
        r.source = BatterySource::AppleBle;
        r.accuracy = BatteryAccuracy::Coarse;
        r.percent = pct;
        r.isCharging = ApplePodsCharging(best->status);
        r.isConnected = true;
        r.hasBatteryReport = true;
        r.updatedAtUnixSec = nowSec - static_cast<int64_t>((now - best->tick) / 1000);
        r.parts = FormatApplePodsParts(best->status);
        if (!best->status.singleUnit) {
            if (best->status.left >= 0) {
                r.partList.push_back({Tr("battery.part.left"), best->status.left, best->status.leftCharging});
            }
            if (best->status.right >= 0) {
                r.partList.push_back({Tr("battery.part.right"), best->status.right, best->status.rightCharging});
            }
            if (best->status.casePercent >= 0) {
                r.partList.push_back({Tr("battery.part.case"), best->status.casePercent, best->status.caseCharging});
            }
        }
        out.push_back(std::move(r));
    }
    return out;
}

} // namespace tamado
