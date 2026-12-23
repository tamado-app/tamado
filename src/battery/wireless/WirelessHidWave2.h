#pragma once

// Win32 runners of the Wave 2 active families (SteelSeries, Corsair, HyperX, ASUS ROG, Telink FF1C,
// Machenike, ROYUAN, Glorious / WLmouse), called by WirelessHidAdapter for one device at a time.
//
// Rules shared by every runner:
//  * a request goes only to a collection whose report length and report ID match the protocol;
//  * requests to one device are strictly sequential: the next one is sent only after the answer to
//    the previous one arrived or its deadline passed (the SteelSeries "3 %" bug);
//  * every wait has an absolute deadline and stops on the stop event;
//  * only the documented read requests of WirelessProtocolsWave2 are ever sent.

#include <windows.h>

#include <string>
#include <vector>

#include "battery/BatteryTypes.h"
#include "battery/wireless/DeviceProfiles.h"
#include "battery/wireless/HidCollection.h"
#include "battery/wireless/WirelessProtocols.h"

namespace tamado::wireless {

struct WirelessPollOptions;

// Per device + family memory kept between polls.
struct Wave2State {
    uint16_t ff1cSeq = 0;  // EVision request sequence
    int linkState = -1;    // HyperX NGENUITY: -1 unknown (first poll), 0 down, 1 up
    bool vendorAppRunning = false;  // set before each poll: the brand's own software is open
};

struct Wave2Reading {
    FrameDecode decode;
    std::wstring mergeKey;   // non-empty: logical key shared by the cable and the receiver of one device
    std::wstring keySuffix;  // non-empty: a second device behind one receiver (ROG Omni)
    std::wstring name;       // non-empty: overrides the product string
    DeviceCategory category = DeviceCategory::Other;  // Other = from the profile
};


std::vector<Wave2Reading> RunWave2Active(const DeviceProfile& profile,
                                         const std::vector<const HidCollectionInfo*>& cols,
                                         Wave2State& state, const WirelessPollOptions& opt, std::wstring& note);

} // namespace tamado::wireless
