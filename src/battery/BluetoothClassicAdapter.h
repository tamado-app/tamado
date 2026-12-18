#pragma once

#include <atomic>
#include <vector>

#include "battery/BatteryTypes.h"

namespace tamado {

class BluetoothClassicAdapter {
public:
    std::vector<BatteryReading> Query(const std::atomic<bool>& stopFlag);
};

} // namespace tamado
