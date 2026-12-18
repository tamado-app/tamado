#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

#include "battery/BatteryTypes.h"

namespace tamado {

class BluetoothLeAdapter {
public:
    using LiveUpdateCallback = std::function<void(const BatteryReading&)>;

    BluetoothLeAdapter();
    ~BluetoothLeAdapter();

    BluetoothLeAdapter(const BluetoothLeAdapter&) = delete;
    BluetoothLeAdapter& operator=(const BluetoothLeAdapter&) = delete;

    std::vector<BatteryReading> Query(
        const std::atomic<bool>& stopFlag,
        const LiveUpdateCallback& onLiveUpdate);

    void ClearSubscriptions();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tamado
