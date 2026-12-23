#include "battery/GamepadAdapter.h"

#include <windows.h>
#include <Xinput.h>

#include <ctime>
#include <string>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Power.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.System.Power.h>

#include "app/I18n.h"
#include "battery/wireless/WirelessProtocols.h"

namespace tamado {

namespace {

namespace wgi = winrt::Windows::Gaming::Input;

BatteryReading MakePad(int index, const std::wstring& name) {
    BatteryReading r;
    r.id = L"gamepad:xbox:" + std::to_wstring(index);
    r.name = name.empty() ? Tr("battery.xbox_gamepad") : name;
    r.category = DeviceCategory::Controller;
    r.source = BatterySource::Gamepad;
    r.isConnected = true;
    r.updatedAtUnixSec = static_cast<int64_t>(std::time(nullptr));
    return r;
}

} // namespace

GamepadAdapter::~GamepadAdapter() {
    Shutdown();
}

void GamepadAdapter::Shutdown() {
    if (!wgiSubscribed_) return;
    try {
        winrt::event_token token{};
        token.value = gamepadAddedToken_;
        wgi::Gamepad::GamepadAdded(token);
    } catch (...) {
    }
    wgiSubscribed_ = false;
}

std::vector<BatteryReading> GamepadAdapter::Query(const std::atomic<bool>& stop) {
    std::vector<BatteryReading> out;
    struct XPad {
        int slot;
        int percent;
    };
    std::vector<XPad> xpads;
    bool anyConnected = false;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
        if (stop.load()) return out;
        XINPUT_STATE state{};
        if (XInputGetState(i, &state) != ERROR_SUCCESS) continue;
        anyConnected = true;
        XINPUT_BATTERY_INFORMATION bi{};
        if (XInputGetBatteryInformation(i, BATTERY_DEVTYPE_GAMEPAD, &bi) != ERROR_SUCCESS) continue;
        if (bi.BatteryType == BATTERY_TYPE_DISCONNECTED || bi.BatteryType == BATTERY_TYPE_WIRED ||
            bi.BatteryType == BATTERY_TYPE_UNKNOWN) {
            continue;
        }
        const int pct = wireless::XInputBatteryLevelToPercent(bi.BatteryLevel);
        if (pct >= 0) xpads.push_back({static_cast<int>(i), pct});
    }
    if (!anyConnected) return out;

    // Precise level through Windows.Gaming.Input (the list fills asynchronously after the first access).
    try {
        if (!wgiSubscribed_) {
            gamepadAddedToken_ = wgi::Gamepad::GamepadAdded([](auto&&, auto&&) {}).value;
            wgiSubscribed_ = true;
        }
        const auto pads = wgi::Gamepad::Gamepads();
        int index = 0;
        for (const auto& pad : pads) {
            const int myIndex = index++;
            const auto report = pad.TryGetBatteryReport();
            if (!report) continue;
            const auto status = report.Status();
            if (status == winrt::Windows::System::Power::BatteryStatus::NotPresent) continue;  // wired
            const auto remaining = report.RemainingCapacityInMilliwattHours();
            const auto full = report.FullChargeCapacityInMilliwattHours();
            if (!remaining || !full) continue;
            const int pct = wireless::CapacityToPercent(remaining.Value(), full.Value());
            if (pct < 0) continue;
            std::wstring name;
            if (const auto raw = wgi::RawGameController::FromGameController(pad)) name = raw.DisplayName().c_str();
            BatteryReading r = MakePad(myIndex, name);
            r.percent = pct;
            r.isCharging = status == winrt::Windows::System::Power::BatteryStatus::Charging;
            r.accuracy = BatteryAccuracy::Exact;
            r.hasBatteryReport = true;
            out.push_back(std::move(r));
        }
    } catch (...) {
        out.clear();
    }
    if (!out.empty()) return out;

    int index = 0;
    for (const auto& x : xpads) {
        BatteryReading r = MakePad(index++, L"");
        r.percent = x.percent;
        r.accuracy = BatteryAccuracy::Coarse;
        r.hasBatteryReport = true;
        out.push_back(std::move(r));
    }
    return out;
}

} // namespace tamado
