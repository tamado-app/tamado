#pragma once

// Xbox / GIP controllers through system APIs only (no HID access, no UAC):
// Windows.Gaming.Input Gamepad::TryGetBatteryReport (precise %) with an XInput fallback (4 steps).
// Windows.Gaming.Input is only touched once XInput reports a connected controller, so a PC without
// gamepads never loads it.

#include <atomic>
#include <vector>

#include "battery/BatteryTypes.h"

namespace tamado {

class GamepadAdapter {
public:
    GamepadAdapter() = default;
    ~GamepadAdapter();
    GamepadAdapter(const GamepadAdapter&) = delete;
    GamepadAdapter& operator=(const GamepadAdapter&) = delete;

    std::vector<BatteryReading> Query(const std::atomic<bool>& stop);
    void Shutdown();

private:
    bool wgiSubscribed_ = false;
    long long gamepadAddedToken_ = 0;
};

} // namespace tamado
