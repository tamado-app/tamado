#pragma once

#include <atomic>
#include <map>
#include <string>
#include <vector>

#include "battery/BatteryTypes.h"
#include "battery/HidppProtocol.h"
#include "battery/wireless/HidCollection.h"

namespace tamado {

// HID++ 1.0 / 2.0 (Unifying, Bolt, LIGHTSPEED, Nano, direct USB / BT devices).
// Receives only the collections the profile matcher assigned to HID++ (exact 7/7 and 20/20 shapes of
// VID 046D, minus everything claimed by a more specific family such as the G435 bridges).
class LogitechHidppAdapter {
public:
    std::vector<BatteryReading> Query(const std::atomic<bool>& stopFlag,
                                      const std::vector<const wireless::HidCollectionInfo*>& collections);

private:
    // 0x1004 get_capabilities is asked once per device and slot.
    std::map<std::wstring, hidpp::UnifiedBatteryCaps> unifiedCaps_;
};

} // namespace tamado
