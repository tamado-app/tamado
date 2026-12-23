#include "audio/RadioController.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <windows.h>
#include <shellapi.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include "app/WinrtAwait.h"

namespace tamado {
namespace {

using winrt::Windows::Devices::Radios::Radio;
using winrt::Windows::Devices::Radios::RadioAccessStatus;
using winrt::Windows::Devices::Radios::RadioKind;
using winrt::Windows::Devices::Radios::RadioState;

constexpr int kRadioQueryTimeoutMs = 5000;
constexpr int kRadioSwitchTimeoutMs = 15000;  // turning Bluetooth on can take several seconds

const wchar_t* RadioAccessName(RadioAccessStatus status) {
    switch (status) {
    case RadioAccessStatus::Allowed:        return L"Allowed";
    case RadioAccessStatus::DeniedByUser:   return L"DeniedByUser";
    case RadioAccessStatus::DeniedBySystem: return L"DeniedBySystem";
    case RadioAccessStatus::Unspecified:
    default:                                return L"Unspecified";
    }
}

const wchar_t* RadioKindName(RadioKind kind) {
    switch (kind) {
    case RadioKind::WiFi:            return L"WiFi";
    case RadioKind::Bluetooth:       return L"Bluetooth";
    case RadioKind::MobileBroadband: return L"MobileBroadband";
    case RadioKind::FM:              return L"FM";
    case RadioKind::Other:
    default:                         return L"Other";
    }
}

const wchar_t* RadioStateName(RadioState state) {
    switch (state) {
    case RadioState::On:       return L"On";
    case RadioState::Off:      return L"Off";
    case RadioState::Disabled: return L"Disabled";
    case RadioState::Unknown:
    default:                   return L"Unknown";
    }
}

void OpenSettingsFallback(const wchar_t* uri) {
    ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace

struct RadioController::Impl {
    mutable std::mutex stateMutex;
    RadioSnapshot snapshot{};
    std::function<void()> onChanged;

    std::mutex cmdMutex;
    std::condition_variable cmdCv;
    std::atomic<bool> stop{false};
    bool refreshRequested = false;
    bool toggleBtRequested = false;
    bool toggleWifiRequested = false;
    std::atomic<bool> running{false};
    std::thread worker;

    struct SubscribedRadio {
        Radio radio{nullptr};
        winrt::event_token token{};
    };

    void UpdateSnapshotAndNotify(const RadioSnapshot& next) {
        std::function<void()> cb;
        {
            std::lock_guard lock(stateMutex);
            if (snapshot == next) return;
            snapshot = next;
            cb = onChanged;
        }
        if (cb) cb();
    }

    static RadioSnapshot BuildSnapshot(bool accessAllowed, const std::vector<SubscribedRadio>& subs) {
        RadioSnapshot snap;
        snap.initialized = true;
        snap.accessAllowed = accessAllowed;
        for (const auto& entry : subs) {
            if (!entry.radio) continue;
            try {
                const auto kind = entry.radio.Kind();
                const auto st = entry.radio.State();
                if (kind == RadioKind::Bluetooth) {
                    snap.hasBluetooth = true;
                    if (st == RadioState::On) snap.bluetoothOn = true;
                } else if (kind == RadioKind::WiFi) {
                    snap.hasWifi = true;
                    if (st == RadioState::On) snap.wifiOn = true;
                }
            } catch (...) {
            }
        }
        return snap;
    }

    void WorkerLoop() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);

        std::vector<SubscribedRadio> subs;
        bool accessAllowed = true;

        auto clearSubs = [&]() {
            for (auto& s : subs) {
                try {
                    if (s.radio && s.token.value != 0) {
                        s.radio.StateChanged(s.token);
                    }
                } catch (...) {
                }
            }
            subs.clear();
        };

        auto discoverRadios = [&]() {
            clearSubs();
            try {
                const auto status = AwaitWithTimeout(Radio::RequestAccessAsync(), kRadioQueryTimeoutMs, stop);
                accessAllowed = status == RadioAccessStatus::Allowed;
                const auto radios = AwaitWithTimeout(Radio::GetRadiosAsync(), kRadioQueryTimeoutMs, stop).value_or(nullptr);
                if (!radios) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                for (const auto& r : radios) {
                    const auto kind = r.Kind();
                    if (kind != RadioKind::Bluetooth && kind != RadioKind::WiFi) continue;
                    SubscribedRadio entry;
                    entry.radio = r;
                    entry.token = r.StateChanged([this](const Radio&, const winrt::Windows::Foundation::IInspectable&) {
                        {
                            std::lock_guard lock(cmdMutex);
                            refreshRequested = true;
                        }
                        cmdCv.notify_one();
                    });
                    subs.push_back(std::move(entry));
                }
            } catch (...) {
                accessAllowed = false;
            }
            UpdateSnapshotAndNotify(BuildSnapshot(accessAllowed, subs));
        };

        auto toggleKind = [&](RadioKind targetKind, const wchar_t* fallbackUri) {
            if (!accessAllowed || subs.empty()) {
                discoverRadios();
            }
            bool anyFound = false;
            bool anyOn = false;
            for (const auto& s : subs) {
                try {
                    if (s.radio && s.radio.Kind() == targetKind) {
                        anyFound = true;
                        if (s.radio.State() == RadioState::On) anyOn = true;
                    }
                } catch (...) {
                }
            }
            if (!accessAllowed || !anyFound) {
                OpenSettingsFallback(fallbackUri);
                return;
            }
            const RadioState desired = anyOn ? RadioState::Off : RadioState::On;
            bool changedOk = false;
            for (const auto& s : subs) {
                try {
                    if (s.radio && s.radio.Kind() == targetKind) {
                        const auto res = AwaitWithTimeout(s.radio.SetStateAsync(desired), kRadioSwitchTimeoutMs, stop);
                        if (res == RadioAccessStatus::Allowed) {
                            changedOk = true;
                        }
                    }
                } catch (...) {
                }
            }
            if (!changedOk && !stop.load()) {
                OpenSettingsFallback(fallbackUri);
            }
            UpdateSnapshotAndNotify(BuildSnapshot(accessAllowed, subs));
        };

        discoverRadios();

        while (true) {
            bool doRefresh = false;
            bool doBt = false;
            bool doWifi = false;
            {
                std::unique_lock lock(cmdMutex);
                cmdCv.wait(lock, [&]() {
                    return stop || refreshRequested || toggleBtRequested || toggleWifiRequested;
                });
                if (stop) break;
                doRefresh = std::exchange(refreshRequested, false);
                doBt = std::exchange(toggleBtRequested, false);
                doWifi = std::exchange(toggleWifiRequested, false);
            }

            if (doRefresh) {
                if (subs.empty()) discoverRadios();
                else UpdateSnapshotAndNotify(BuildSnapshot(accessAllowed, subs));
            }
            if (doBt) {
                toggleKind(RadioKind::Bluetooth, L"ms-settings:bluetooth");
            }
            if (doWifi) {
                toggleKind(RadioKind::WiFi, L"ms-settings:network-wifi");
            }
        }

        clearSubs();
        winrt::uninit_apartment();
    }
};

RadioController::RadioController()
    : impl_(std::make_unique<Impl>()) {}

RadioController::~RadioController() {
    Shutdown();
}

void RadioController::Initialize(std::function<void()> onChanged) {
    Shutdown();
    {
        std::lock_guard lock(impl_->stateMutex);
        impl_->snapshot = {};
        impl_->onChanged = std::move(onChanged);
    }
    {
        std::lock_guard lock(impl_->cmdMutex);
        impl_->stop = false;
        impl_->refreshRequested = false;
        impl_->toggleBtRequested = false;
        impl_->toggleWifiRequested = false;
    }
    impl_->running.store(true);
    impl_->worker = std::thread([this]() { impl_->WorkerLoop(); });
}

void RadioController::Shutdown() {
    if (!impl_) return;
    {
        std::lock_guard lock(impl_->stateMutex);
        impl_->onChanged = nullptr;
    }
    if (impl_->worker.joinable()) {
        {
            std::lock_guard lock(impl_->cmdMutex);
            impl_->stop = true;
        }
        impl_->cmdCv.notify_all();
        impl_->worker.join();
    }
    impl_->running.store(false);
    {
        std::lock_guard lock(impl_->stateMutex);
        impl_->snapshot = {};
    }
}

bool RadioController::IsRunning() const {
    return impl_ && impl_->running.load();
}

RadioSnapshot RadioController::GetSnapshot() const {
    if (!impl_) return {};
    std::lock_guard lock(impl_->stateMutex);
    return impl_->snapshot;
}

void RadioController::RequestRefresh() {
    if (!IsRunning()) return;
    {
        std::lock_guard lock(impl_->cmdMutex);
        impl_->refreshRequested = true;
    }
    impl_->cmdCv.notify_one();
}

void RadioController::ToggleBluetooth() {
    if (!IsRunning()) {
        OpenSettingsFallback(L"ms-settings:bluetooth");
        return;
    }
    {
        std::lock_guard lock(impl_->cmdMutex);
        impl_->toggleBtRequested = true;
    }
    impl_->cmdCv.notify_one();
}

void RadioController::ToggleWifi() {
    if (!IsRunning()) {
        OpenSettingsFallback(L"ms-settings:network-wifi");
        return;
    }
    {
        std::lock_guard lock(impl_->cmdMutex);
        impl_->toggleWifiRequested = true;
    }
    impl_->cmdCv.notify_one();
}

RadioProbeResult RadioController::ProbeOnce() {
    RadioProbeResult out;
    std::thread t([&]() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        const std::atomic<bool> stop{false};
        try {
            const auto status = AwaitWithTimeout(Radio::RequestAccessAsync(), kRadioQueryTimeoutMs, stop)
                                    .value_or(RadioAccessStatus::Unspecified);
            out.accessStatus = RadioAccessName(status);
            out.snapshot.initialized = true;
            out.snapshot.accessAllowed = (status == RadioAccessStatus::Allowed);
            const auto radios = AwaitWithTimeout(Radio::GetRadiosAsync(), kRadioQueryTimeoutMs, stop).value_or(nullptr);
            if (!radios) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            for (const auto& r : radios) {
                const auto kind = r.Kind();
                const auto st = r.State();
                RadioProbeEntry entry;
                entry.name = std::wstring(r.Name().c_str());
                entry.kind = RadioKindName(kind);
                entry.state = RadioStateName(st);
                out.radios.push_back(std::move(entry));
                if (kind == RadioKind::Bluetooth) {
                    out.snapshot.hasBluetooth = true;
                    if (st == RadioState::On) out.snapshot.bluetoothOn = true;
                } else if (kind == RadioKind::WiFi) {
                    out.snapshot.hasWifi = true;
                    if (st == RadioState::On) out.snapshot.wifiOn = true;
                }
            }
        } catch (...) {
            out.accessStatus = L"Exception";
        }
        winrt::uninit_apartment();
    });
    t.join();
    return out;
}

} // namespace tamado
