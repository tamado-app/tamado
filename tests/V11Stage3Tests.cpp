// Tamado v1.1, Stage 3: Wave 2 protocol families on hex frames from the verified sources
// (SteelSeries, Corsair, HyperX, ASUS ROG, Telink / EVision / Cherry, Machenike, ROYUAN, Glorious / WLmouse),
// Apple AirPods / Beats proximity advertisements, Wave 2 profiles and the vendor-app throttle rules.
#include <array>
#include <iostream>
#include <string>
#include <vector>

#include "battery/AppleProximity.h"
#include "battery/wireless/BatterySanitizer.h"
#include "battery/wireless/DeviceProfiles.h"
#include "battery/wireless/WirelessProtocols.h"
#include "battery/wireless/WirelessProtocolsWave2.h"

namespace {

using namespace tamado;
using namespace tamado::wireless;

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

std::vector<uint8_t> Frame(std::initializer_list<int> bytes, size_t padTo = 0) {
    std::vector<uint8_t> v;
    for (int b : bytes) v.push_back(static_cast<uint8_t>(b));
    if (v.size() < padTo) v.resize(padTo, 0);
    return v;
}

Bytes B(const std::vector<uint8_t>& v) { return Bytes(v.data(), v.size()); }

bool IsReading(const FrameDecode& d, int pct, bool charging) {
    return d.result == FrameResult::Reading && d.battery.percent == pct && d.battery.charging == charging;
}

// ---------------------------------------------------------------------------
// SteelSeries mice (rivalcfg): 00 <echo> <v>
// ---------------------------------------------------------------------------
void TestSteelSeriesMice() {
    // rivalcfg reads only byte [1] of the hidapi view (the Windows buffer without its 0x00 report ID).
    Expect(IsReading(DecodeSteelSeriesMouse(B(Frame({0xD2, 0x15})), false), 100, false), "Aerox: v 0x15 = 100 %");
    Expect(IsReading(DecodeSteelSeriesMouse(B(Frame({0xD2, 0x8B})), false), 50, true), "Aerox: bit 7 charging, 0x0B = 50 %");
    Expect(IsReading(DecodeSteelSeriesMouse(B(Frame({0x92, 0x01})), false), 0, false), "Aerox on the cable: v 1 = 0 %");
    Expect(DecodeSteelSeriesMouse(B(Frame({0xD2, 0x00})), false).result == FrameResult::Asleep,
           "Aerox: v 0 = mouse off, never 0 %");
    Expect(DecodeSteelSeriesMouse(B(Frame({0xD2, 0x17})), false).result == FrameResult::Ignore, "Aerox: 110 % is junk");
    Expect(IsReading(DecodeSteelSeriesMouse(B(Frame({0x00, 0x15})), false), 100, false),
           "Aerox: byte [0] is not checked (rivalcfg never reads it)");
    Expect(DecodeSteelSeriesMouse(B(Frame({0x00, 0x15})), true).result == FrameResult::Ignore &&
           IsReading(DecodeSteelSeriesMouse(B(Frame({0xD2, 0x15})), true), 100, false),
           "Aerox: the strict variant demands the command echo");
    Expect(DecodeSteelSeriesMouse(B(Frame({0xD2, 0x0B})), false)
               .battery.accuracy == BatteryAccuracy::Coarse, "Aerox: 5 % steps are coarse");
    const auto* cable = FindSteelMouseModel(0x183A);
    Expect(cable && cable->cable && cable->receiverPid == 0x1838, "Aerox 3 cable 183A merges with dongle 1838");
    Expect(FindSteelMouseModel(0x1830) == nullptr, "Rival 3 Wireless (answer without echo) is not in the table");
}

// ---------------------------------------------------------------------------
// SteelSeries headsets (HeadsetControl offsets, Windows buffers)
// ---------------------------------------------------------------------------
void TestSteelSeriesHeadsets() {
    auto link = BuildArctisRequest(ArctisVariant::Arctis7, 0, 32);
    auto batt = BuildArctisRequest(ArctisVariant::Arctis7, 1, 32);
    Expect(link.size() == 32 && link[0] == 0x06 && link[1] == 0x14 && batt[1] == 0x18,
           "Arctis 7: link 06 14 first, battery 06 18 second, padded to the report length");
    bool connected = false;
    Expect(DecodeArctis7Link(B(Frame({0x06, 0x14, 0x03})), connected) && connected, "Arctis 7: 06 14 03 = connected");
    Expect(DecodeArctis7Link(B(Frame({0x06, 0x14, 0x01})), connected) && !connected, "Arctis 7: 06 14 01 = headset off");
    Expect(!DecodeArctis7Link(B(Frame({0x06, 0x18, 0x03})), connected), "Arctis 7: a battery frame is not a link answer");
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::Arctis7, B(Frame({0x06, 0x18, 0x4B, 0x00, 0xC8}))), 75, false),
           "Arctis 7: kernel trace 06 18 4b 00 c8 = 75 %");
    Expect(DecodeArctisStatus(ArctisVariant::Arctis7, B(Frame({0x06, 0x18, 0x00}))).result == FrameResult::Asleep,
           "Arctis 7: 0 while the headset is off = asleep");
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::Arctis1, B(Frame({0x06, 0x12, 0x03, 0x52}))), 82, false),
           "Arctis 1 / 7X / 7P: level at [3]");
    Expect(DecodeArctisStatus(ArctisVariant::Arctis1, B(Frame({0x06, 0x12, 0x01, 0x52}))).result == FrameResult::Asleep,
           "Arctis 1: [2] == 01 = offline");

    // Nova 5X capture from CachyOS #628: b0 03 03 61 03 64 64 00 (hidraw) = 97 %; Windows adds the 0x00 report ID.
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::Nova5, B(Frame({0x00, 0xB0, 0x03, 0x03, 0x61, 0x03, 0x64, 0x64, 0x00}, 64))), 97, false),
           "Nova 5X: Windows buffer, 0x61 = 97 % (not the 3 % of the shared parser)");
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::Nova5, B(Frame({0xB0, 0x03, 0x03, 0x61, 0x03}))), 97, false),
           "Nova 5X: the same frame without report ID");
    Expect(DecodeArctisStatus(ArctisVariant::Nova5, B(Frame({0x00, 0xB0, 0x02, 0x00, 0x00, 0x00}))).result == FrameResult::Asleep,
           "Nova 5: [1] == 02 = headset off");
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::Arctis7Plus, B(Frame({0x00, 0xB0, 0x03, 0x03, 0x01}, 64))), 75, true),
           "Arctis 7+: level 3 of 4 = 75 %, charging");
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::Nova7Steps, B(Frame({0x00, 0xB0, 0x00, 0x04, 0x03}, 64))), 100, false),
           "Nova 7: level 4 of 4, discharging");
    Expect(DecodeArctisStatus(ArctisVariant::Nova7Steps, B(Frame({0x00, 0xB0, 0x00, 0x02, 0x00}, 64))).result == FrameResult::Asleep,
           "Nova 7: status 0 = offline");
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::Nova7Percent, B(Frame({0x00, 0xB0, 0x00, 0x3C, 0x01}, 64))), 60, true),
           "Nova 7 Gen 2: absolute 60 % (HeadsetControl #474), charging");
    Expect(DecodeArctisStatus(ArctisVariant::Nova7Percent, B(Frame({0x00, 0xB1, 0x00, 0x3C, 0x01}, 64))).result == FrameResult::Ignore,
           "Nova: another answer code is ignored");
    auto pro = Frame({0x06, 0xB0, 0, 0, 0, 0, 0x06}, 64);
    pro[15] = 0x08;
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::NovaPro, B(pro)), 75, false), "Nova Pro base: 6 of 8 = 75 % (sanshoku bench)");
    pro[15] = 0x02;
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::NovaPro, B(pro)), 75, true), "Nova Pro base: status 02 = charging");
    pro[15] = 0x01;
    Expect(DecodeArctisStatus(ArctisVariant::NovaPro, B(pro)).result == FrameResult::Asleep, "Nova Pro base: status 01 = offline");
    auto proNoEcho = Frame({0x06, 0x00, 0, 0, 0, 0, 0x08}, 64);
    proNoEcho[15] = 0x08;
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::NovaPro, B(proNoEcho)), 100, false),
           "Nova Pro base: no header check (HeadsetControl reads only [6] and [15])");
    proNoEcho[15] = 0x05;
    Expect(DecodeArctisStatus(ArctisVariant::NovaPro, B(proNoEcho)).result == FrameResult::Ignore,
           "Nova Pro base: an unknown status byte is not a battery answer");
    Expect(DecodeArctisStatus(ArctisVariant::NovaPro, B(Frame({0x06, 0xB0, 0, 0, 0, 0, 0x06}))).result == FrameResult::Ignore,
           "Nova Pro base: shorter than 16 bytes is rejected");

    // Arctis Pro Wireless (HeadsetControl): 41 AA -> status 02 offline / 04 online; 40 AA -> raw 0..4.
    const auto st0 = ArctisHidapiRequest(ArctisVariant::ProWireless, 0);
    const auto st1 = ArctisHidapiRequest(ArctisVariant::ProWireless, 1);
    Expect(st0.size() == 2 && st0[0] == 0x41 && st0[1] == 0xAA && st1[0] == 0x40 && st1[1] == 0xAA,
           "Arctis Pro Wireless: status 41 AA, then battery 40 AA");
    bool online = false;
    Expect(DecodeArctisProStatus(B(Frame({0x04, 0x00})), online) && online, "Arctis Pro Wireless: 04 = online");
    Expect(DecodeArctisProStatus(B(Frame({0x02, 0x00})), online) && !online, "Arctis Pro Wireless: 02 = headset offline");
    Expect(!DecodeArctisProStatus(B(Frame({0x07, 0x00})), online), "Arctis Pro Wireless: other status bytes are ignored");
    Expect(IsReading(DecodeArctisStatus(ArctisVariant::ProWireless, B(Frame({0x03}))), 75, false),
           "Arctis Pro Wireless: raw 3 of 4 = 75 %");
    Expect(DecodeArctisStatus(ArctisVariant::ProWireless, B(Frame({0x05}))).result == FrameResult::Ignore,
           "Arctis Pro Wireless: raw above 4 is junk");
    Expect(BuildArctisRequest(ArctisVariant::Nova7Percent, 0, 64)[0] == 0x00 &&
           BuildArctisRequest(ArctisVariant::Nova7Percent, 0, 64)[1] == 0xB0, "Nova: unnumbered 00 B0 request");
}

// ---------------------------------------------------------------------------
// Corsair
// ---------------------------------------------------------------------------
void TestCorsair() {
    const auto req = BuildCorsairVoidRequest(16);
    Expect(req.size() == 16 && req[0] == 0xC9 && req[1] == 0x64, "Void: report C9, byte 64");
    Expect(IsReading(DecodeCorsairVoid(B(Frame({0x64, 0x00, 0x32, 0xB1, 0x01}))), 50, false), "Void: 50 % on battery");
    Expect(IsReading(DecodeCorsairVoid(B(Frame({0x64, 0x00, 0xB2, 0xB1, 0x02}))), 50, false), "Void: bit 7 is the mic boom, not the level");
    Expect(DecodeCorsairVoid(B(Frame({0x64, 0x00, 0x32, 0xB1, 0x00}))).result == FrameResult::Asleep, "Void: status 0 = headset off");
    const auto chg = DecodeCorsairVoid(B(Frame({0x64, 0x00, 0x5A, 0x10, 0x05})));
    Expect(chg.result == FrameResult::Reading && chg.battery.percent < 0 && chg.battery.charging,
           "Void: while charging the inflated level is not shown, only the state");
    Expect(DecodeCorsairVoid(B(Frame({0x65, 0x00, 0x32, 0xB1, 0x01}))).result == FrameResult::Ignore, "Void: report 0x65 skipped");

    const auto xt = BuildBragiGet(kBragiTargetHeadset, kBragiPropBattery, false, 64);
    Expect(xt.size() == 64 && xt[0] == 0x02 && xt[1] == 0x09 && xt[2] == 0x02 && xt[3] == 0x0F,
           "Bragi XT: numbered 02 09 02 0F");
    const auto v2 = BuildBragiGet(kBragiTargetHeadset, kBragiPropBattery, true, 65);
    Expect(v2.size() == 65 && v2[0] == 0x00 && v2[1] == 0x02 && v2[2] == 0x09 && v2[3] == 0x02 && v2[4] == 0x0F,
           "Bragi V2: unnumbered 00 02 09 02 0F");
    uint32_t value = 0;
    bool fromHeadset = false;
    Expect(DecodeBragiReply(B(Frame({0x01, 0x01, 0x02, 0x00, 0xB2, 0x02, 0x00, 0x00}, 64)), value, fromHeadset) == BragiReply::Ok &&
           value == 690 && fromHeadset && BragiTenthsToPercent(value) == 69, "Bragi: 0x02B2 = 690 tenths = 69 %");
    Expect(DecodeBragiReply(B(Frame({0x00, 0x01, 0x01, 0x02, 0x00, 0xE8, 0x03}, 65)), value, fromHeadset) == BragiReply::Ok &&
           BragiTenthsToPercent(value) == 100, "Bragi: the same reply behind a 0x00 report ID");
    Expect(DecodeBragiReply(B(Frame({0x01, 0x01, 0x02, 0x05, 0x00, 0x00}, 64)), value, fromHeadset) == BragiReply::Failed,
           "Bragi: status 05 (no such property) is a failure");
    Expect(DecodeBragiReply(B(Frame({0x0E, 0x01, 0x02, 0x00}, 64)), value, fromHeadset) == BragiReply::NotReply,
           "Bragi: a volume event 0x0E is not a reply");
    Expect(BragiTenthsToPercent(1234) == -1 && BragiTenthsToPercent(5) == -1, "Bragi: a paired-ID value is not a level");
    BragiEvent ev;
    Expect(DecodeBragiEvent(B(Frame({0x03, 0x01, 0x01, 0x0F, 0x00, 0xB2, 0x02}, 64)), ev) && ev.percent == 69,
           "HS80 event 03 01 01 0F 00 B2 02 = 69 %");
    BragiEvent ev2;
    Expect(DecodeBragiEvent(B(Frame({0x03, 0x01, 0x01, 0x10, 0x00, 0x01}, 64)), ev2) && ev2.chargingKnown && ev2.charging,
           "HS80 event 03 01 01 10 00 01 = charging");
}

// ---------------------------------------------------------------------------
// HyperX
// ---------------------------------------------------------------------------
void TestHyperx() {
    uint8_t v = 0;
    Expect(DecodeHyperxAlphaReply(B(Frame({0x21, 0xBB, 0x0B, 0x4B})), kHyperxAlphaBattery, v) && v == 75,
           "Cloud Alpha: 21 BB 0B 4B = 75 %");
    Expect(DecodeHyperxAlphaReply(B(Frame({0x21, 0xBB, 0x25, 0x4B})), kHyperxAlphaBattery, v) && v == 75,
           "Cloud Alpha: alternate battery code 0x25");
    Expect(!DecodeHyperxAlphaReply(B(Frame({0x21, 0xBB, 0x0C, 0x01})), kHyperxAlphaBattery, v),
           "Cloud Alpha: a charging answer is not a battery answer");
    bool linked = false;
    Expect(DecodeHyperxLink(B(Frame({0x53, 0x01, 0x01})), linked) && linked, "Haste 2: 53 01 01 = linked");
    Expect(DecodeHyperxLink(B(Frame({0x53, 0x01, 0x00})), linked) && !linked, "Haste 2: 53 01 00 = mouse off");
    // Haste 2 Mini, issue #401: 21 % at 3728 mV.
    const auto haste = DecodeHyperxBattery(B(Frame({0x51, 0x02, 0x15, 0x00, 0x00, 0x00, 0x90, 0x0E}, 64)));
    Expect(IsReading(haste, 21, false) && haste.battery.millivolts == 3728, "Haste 2 Mini: 21 % at 3728 mV");
    const auto full = DecodeHyperxBattery(B(Frame({0x51, 0x02, 0x64, 0x02, 0, 0, 0x68, 0x10}, 64)));
    Expect(IsReading(full, 100, true) && full.battery.full, "Haste 2: charge state 2 = full");
    Expect(DecodeHyperxBattery(B(Frame({0x51, 0x02, 0x00, 0x00}, 64))).result == FrameResult::Asleep, "Haste 2: 0 % idle = asleep");
    Expect(IsHyperxWaking(B(Frame({0xFF, 0x00}))), "Haste 2: FF = the receiver wakes the mouse");
    Expect(DecodeHyperxCloudIIReply(B(Frame({0x06, 0xFF, 0xBB, 0x02, 0x00, 0x0F, 0xA0, 0x4B}, 20)), kHyperxCloudIIBattery, v) && v == 75,
           "Cloud II: 06 FF BB 02 ... level [7]");
    Expect(DecodeHyperxCloudIIReply(B(Frame({0x06, 0xFF, 0xBB, 0x03, 0x01, 0, 0, 0}, 20)), kHyperxCloudIICharging, v) && v == 1,
           "Cloud II: charging [4]");
    const auto flight = DecodeHyperxFlight(B(Frame({0x21, 0xFF, 0x05, 0x0F, 0x3C}, 20)));
    Expect(IsReading(flight, 82, false) && flight.battery.millivolts == 3900, "Cloud Flight: 3900 mV = 82 %");
    const auto flightChg = DecodeHyperxFlight(B(Frame({0x21, 0xFF, 0x05, 0x10, 0x14}, 20)));
    Expect(flightChg.result == FrameResult::Reading && flightChg.battery.charging && flightChg.battery.percent < 0,
           "Cloud Flight: above 4107 mV = charging, level unknown");
    Expect(HyperxFlightMillivoltsToPercent(3975) == 100 && HyperxFlightMillivoltsToPercent(3300) == 0,
           "Cloud Flight curve ends");
    HyperxEvent ev;
    Expect(DecodeHyperx66(B(Frame({0x66, 0x89, 0x0F, 0x50, 0x4B}, 62)), ev) && ev.percent == 75, "Cloud III: 66 89 .. 4B = 75 %");
    HyperxEvent bad;
    Expect(!DecodeHyperx66(B(Frame({0x66, 0x89, 0x00, 0x00, 0x4B}, 62)), bad), "Cloud III: state bytes 0 0 = no measurement");
    HyperxEvent chg;
    Expect(DecodeHyperx66(B(Frame({0x66, 0x0C, 0x01, 0x00, 0x00}, 62)), chg) && chg.chargingKnown && chg.charging,
           "Cloud III: alternate charging code 0x0C");
    HyperxEvent off;
    Expect(DecodeHyperx66(B(Frame({0x66, 0x82, 0x00, 0x00, 0x00}, 62)), off) && off.linkKnown && !off.linked,
           "Cloud III: link 0 = headset off");
}

// ---------------------------------------------------------------------------
// ASUS ROG
// ---------------------------------------------------------------------------
void TestAsus() {
    Expect(IsReading(DecodeAsusMouse(B(Frame({0x00, 0x12, 0x07, 0, 0, 0x4B, 0, 0, 0, 0, 0x01}, 65)), 0x00, false), 75, true),
           "ROG mouse: percent at [5], charging at [10]");
    Expect(DecodeAsusMouse(B(Frame({0x00, 0x12, 0x07, 0, 0, 0x00, 0, 0, 0, 0, 0x00}, 65)), 0x00, false).result == FrameResult::Asleep,
           "ROG mouse: 0 without charging = asleep");
    const auto steps = DecodeAsusMouse(B(Frame({0x00, 0x12, 0x07, 0, 0, 0x03, 0, 0, 0, 0, 0x00}, 65)), 0x00, true);
    Expect(IsReading(steps, 75, false) && steps.battery.accuracy == BatteryAccuracy::Coarse, "ROG Pugio II: 3 steps = 75 %");
    Expect(DecodeAsusMouse(B(Frame({0x00, 0xFF, 0xAA}, 65)), 0x00, false).result == FrameResult::Asleep, "ROG: FF AA = asleep");
    Expect(IsReading(DecodeAsusMouse(B(Frame({0x03, 0x12, 0x07, 0, 0, 0x50, 0, 0, 0, 0, 0x00}, 64)), 0x03, false), 80, false),
           "Omni mouse collection: report 03");
    Expect(DecodeAsusMouse(B(Frame({0x00, 0x12, 0x07, 0, 0, 0x50, 0, 0, 0, 0, 0x00}, 64)), 0x03, false).result == FrameResult::Ignore,
           "Omni: another report ID is ignored");
    // rog_omni.rs fixture: 02 12 01 .. .. .. 77 .. .. 01 = 77 %, charging.
    Expect(IsReading(DecodeAsusOmniKeyboard(B(Frame({0x02, 0x12, 0x01, 0, 0, 0, 77, 0, 0, 0x01}, 64)), false), 77, true),
           "Omni keyboard: level [6], charging [9]");
    std::vector<uint16_t> pids;
    Expect(DecodeAsusOmniPairs(B(Frame({0x01, 0xA0, 0x00, 0x00, 0x00, 0x94, 0x1A, 0x00, 0x00, 0x85, 0x1A}, 64)), pids) &&
           pids.size() == 2 && pids[0] == 0x1A94 && pids[1] == 0x1A85, "Omni pair list fixture: 1A94 + 1A85");
    Expect(AsusOmniKeyboardName(0x1A85) != nullptr && AsusOmniKeyboardName(0x1A94) == nullptr,
           "Omni: 1A85 Azoth is a keyboard, 1A94 Harpe Ace is not");
    const auto* cable = FindAsusModel(0x1A70);
    Expect(cable && cable->cable && cable->receiverPid == 0x1A72, "Gladius III Aimpoint cable 1A70 merges with 1A72");
    const auto* pugio = FindAsusModel(0x1906);
    Expect(pugio && pugio->steps && pugio->receiverPid == 0x1908, "Pugio II cable: level in steps");
}

// ---------------------------------------------------------------------------
// Telink FF1C:0092, Machenike, ROYUAN, Glorious / WLmouse
// ---------------------------------------------------------------------------
void TestTelinkAndOthers() {
    std::vector<uint8_t> crcInput(29, 0);
    crcInput[0] = 0x1A;
    Expect(Crc16Modbus(B(crcInput)) == 0xAF6B, "CRC-16/MODBUS of 1A + 28 zeros = AF6B");
    const auto wl = BuildFf1cRequest(Ff1cVariant::Wlmouse4k, 0, 0, 64);
    Expect(wl.size() == 64 && wl[0] == 0x04 && wl[1] == 0x6B && wl[2] == 0xAF && wl[3] == 0x1A,
           "WLmouse Beast X 4K request matches the capture 04 6B AF 1A");
    const auto cherry = BuildFf1cRequest(Ff1cVariant::Cherry, 0, 0, 64);
    Expect(cherry[0] == 0x04 && cherry[1] == 0x72 && cherry[2] == 0x00 && cherry[3] == 0x1A && cherry[4] == 0x03 &&
           cherry[7] == 0x55, "Cherry request 04 72 00 1A 03 00 00 55");
    const auto ev = BuildFf1cRequest(Ff1cVariant::EVision, 0x0102, 0x06, 32);
    Expect(ev.size() == 32 && ev[0] == 0x04 && ev[1] == 0x02 && ev[2] == 0x01 && ev[3] == 0x1A && ev[4] == 0x06,
           "EVision request: sequence LE + VGN variant byte");
    Expect(EvisionVariantByte(0x373B, 0x1012) == 0x06 && EvisionVariantByte(0x320F, 0x226F) == 0x02 &&
           EvisionVariantByte(0x320F, 0x5088) == 0x00, "EVision variant bytes");
    Expect(IsReading(DecodeFf1cReply(Ff1cVariant::EVision, B(Frame({0x04, 0x02, 0x01, 0x1A, 0x00, 0x00, 0x00, 0x00, 0x50, 0x01}, 32)), 0x0102), 80, true),
           "EVision: level [8], state 1 = charging");
    Expect(DecodeFf1cReply(Ff1cVariant::EVision, B(Frame({0x04, 0x03, 0x01, 0x1A, 0x00, 0x00, 0x00, 0x00, 0x50, 0x00}, 32)), 0x0102).result ==
               FrameResult::Ignore, "EVision: another sequence is a stale answer");
    Expect(DecodeFf1cReply(Ff1cVariant::EVision, B(Frame({0x04, 0x02, 0x01, 0x1A, 0x06}, 32)), 0x0102).result == FrameResult::Ignore,
           "EVision: the echo of the request (level 0, state 0) is ignored");
    Expect(IsReading(DecodeFf1cReply(Ff1cVariant::Wlmouse4k, B(Frame({0x04, 0xC0, 0x13, 0x1A, 0, 0, 0, 0, 0x60, 0x00}, 64)), 0), 96, false),
           "WLmouse 4K capture: 04 C0 13 1A .. 60 00 = 96 %");
    Expect(IsReading(DecodeFf1cReply(Ff1cVariant::Cherry, B(Frame({0x04, 0x72, 0x00, 0x1A, 0x03, 0, 0, 0x55, 0x4B, 0x01}, 64)), 0), 75, true),
           "Cherry: level [8], powered [9]");

    Expect(IsReading(DecodeMachenike(B(Frame({0x51, 0x06, 0x01, 0x00, 0x8A, 0x24, 0x4E, 0xFF, 0x05, 0x01, 0x09, 0x40, 0x00}, 21))), 64, false),
           "Machenike receiver capture = 64 %");
    const auto mcCable = DecodeMachenike(B(Frame({0x51, 0x06, 0x01, 0x00, 0x8A, 0x24, 0x4E, 0xFF, 0x05, 0x01, 0x00, 0x4A, 0x01}, 21)));
    Expect(IsReading(mcCable, 74, true) && mcCable.battery.transport == LinkTransport::Cable, "Machenike cable capture = 74 %, charging");
    Expect(DecodeMachenike(B(Frame({0x51, 0x06, 0x01, 0x00, 0x8A, 0x24, 0x4E, 0xFF, 0x05, 0x01, 0x01, 0x40, 0x01}, 21))).result ==
               FrameResult::Asleep, "Machenike receiver without the mouse link = asleep");
    Expect(DecodeMachenike(B(Frame({0x51, 0x06, 0x01, 0x00, 0x8A, 0x24, 0x4E, 0xFE, 0x05, 0x01, 0x09, 0x40, 0x00}, 21))).result ==
               FrameResult::Ignore, "Machenike: wrong hardware signature is ignored");

    const auto roy = BuildRoyuanStatusRequest(65);
    Expect(roy.size() == 65 && roy[0] == 0x00 && roy[1] == 0xF7 && roy[8] == 0x08, "ROYUAN: 00 F7 .. checksum 08 at [8]");
    Expect(IsReading(DecodeRoyuanStatus(B(Frame({0x00, 0x34, 0x34, 0x00, 0x01, 0x01, 0x01}, 65))), 52, false),
           "ROYUAN: keyboard level at [2] = 52 %");
    Expect(DecodeRoyuanStatus(B(Frame({0x00, 0x00}, 65))).result == FrameResult::Ignore, "ROYUAN: an empty answer is asked again");
    Expect(DecodeRoyuanStatus(B(Frame({0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01}, 65))).result == FrameResult::Asleep,
           "ROYUAN: level 0 = keyboard asleep");

    const auto q = BuildSinowealthQuery(65);
    Expect(q.size() == 65 && q[0] == 0 && q[3] == 0x02 && q[4] == 0x02 && q[5] == 0x00 && q[6] == 0x83,
           "SinoWealth query 00 00 00 02 02 00 83");
    FrameDecode g;
    Expect(DecodeGloriousReply(B(Frame({0x00, 0xA1, 0, 0, 0x02, 0x00, 0x83, 0x01, 0x4B}, 65)), g) == SinoState::Awake &&
           IsReading(g, 75, true), "Glorious: awake, 75 %, charging");
    Expect(DecodeGloriousReply(B(Frame({0x00, 0xA0, 0, 0, 0x02, 0x00, 0x83, 0x00, 0x00}, 65)), g) == SinoState::Waking,
           "Glorious: A0 = waking, ask again");
    Expect(DecodeGloriousReply(B(Frame({0x00, 0xA4, 0, 0, 0x02, 0x00, 0x83, 0x00, 0x00}, 65)), g) == SinoState::Asleep &&
           g.result == FrameResult::Asleep, "Glorious: A4 = asleep");
    Expect(DecodeGloriousReply(B(Frame({0x00, 0x00, 0, 0x02, 0x02, 0x00, 0x83}, 65)), g) == SinoState::Ignore,
           "Glorious: the echo of the query is ignored");
    Expect(IsReading(DecodeWlmouseReply(B(Frame({0x00, 0xA1, 0, 0, 0x02, 0x00, 0x83, 0x00, 0x5A}, 65))), 90, false),
           "WLmouse: marker found at the usual place");
    Expect(IsReading(DecodeWlmouseReply(B(Frame({0x00, 0x00, 0xA2, 0, 0, 0x02, 0x00, 0x83, 0x01, 0x32}, 65))), 50, true),
           "WLmouse: marker found one byte later");
    Expect(DecodeWlmouseReply(B(BuildSinowealthQuery(65))).result == FrameResult::Ignore, "WLmouse: the query itself is not an answer");
    Expect(IsReading(DecodeGloriousI2(B(Frame({0x06, 0xFB, 0x55, 0x01, 0, 0, 0, 0}))), 85, false), "Model I 2: 06 FB 55 = 85 %");
    Expect(DecodeGloriousI2(B(Frame({0x06, 0xFB, 0x00, 0x00, 0, 0, 0, 0}))).result == FrameResult::Asleep, "Model I 2: 0 = asleep");
}

// ---------------------------------------------------------------------------
// Apple AirPods / Beats proximity advertisement
// ---------------------------------------------------------------------------
std::vector<uint8_t> Pods(uint16_t model, uint8_t status, uint8_t pods, uint8_t flags, uint8_t prefix = 0x01) {
    std::vector<uint8_t> d(27, 0);
    d[0] = 0x07;
    d[1] = 0x19;
    d[2] = prefix;
    d[3] = static_cast<uint8_t>(model >> 8);
    d[4] = static_cast<uint8_t>(model & 0xFF);
    d[5] = status;
    d[6] = pods;
    d[7] = flags;
    return d;
}

void TestApplePods() {
    ApplePodsStatus s;
    // Status bit 5 set: the broadcasting pod is left -> left = low nibble.
    auto d = Pods(0x0E20, 0x2B, 0x98, 0x34);
    Expect(DecodeAppleProximity(d, s) && s.left == 80 && s.right == 90 && s.casePercent == 40,
           "AirPods Pro: L 80, R 90, case 40");
    Expect(s.leftCharging && s.rightCharging && !s.caseCharging, "AirPods Pro: both pods charging in the case");
    Expect(ApplePodsMainPercent(s) == 80 && ApplePodsCharging(s), "AirPods Pro: card level = the lower pod");
    Expect(FormatApplePodsParts(s) == L"Л 80 · П 90 · Кейс 40", "AirPods Pro: parts line");
    // Bit 5 clear: the right pod broadcasts -> the nibbles swap.
    d = Pods(0x0E20, 0x0B, 0x98, 0x04);
    Expect(DecodeAppleProximity(d, s) && s.left == 90 && s.right == 80 && !ApplePodsCharging(s), "Flip bit swaps L and R");
    // A pod without data (0xF) is skipped.
    d = Pods(0x1420, 0x22, 0xF7, 0x4F);
    Expect(DecodeAppleProximity(d, s) && s.left == 70 && s.right < 0 && s.casePercent < 0 && s.caseCharging,
           "AirPods Pro 2: right pod unknown, case unknown but charging");
    Expect(ApplePodsMainPercent(s) == 70 && FormatApplePodsParts(s) == L"Л 70", "Only the known pod is shown");
    d = Pods(0x0A20, 0x20, 0xF6, 0x10);
    Expect(DecodeAppleProximity(d, s) && s.singleUnit && s.single == 60 && ApplePodsMainPercent(s) == 60 &&
           FormatApplePodsParts(s).empty() && ApplePodsCharging(s), "AirPods Max: one level, charging");
    Expect(!DecodeAppleProximity(Pods(0x0E20, 0x2B, 0x98, 0x34, 0x00), s), "Pairing-mode message (00) is not decoded");
    Expect(!DecodeAppleProximity(Pods(0x7720, 0x2B, 0x98, 0x34), s), "Unknown model is not shown");
    auto shortMsg = Pods(0x0E20, 0x2B, 0x98, 0x34);
    shortMsg.resize(20);
    Expect(!DecodeAppleProximity(shortMsg, s), "Short message is rejected");
    d = Pods(0x0E20, 0x2B, 0xCC, 0x04);
    Expect(!DecodeAppleProximity(d, s) || (s.left < 0 && s.right < 0), "Levels 11..14 are not valid");
    Expect(AppleFamilyFromName(L"AirPods Pro Маши") == AppleAudioFamily::AirPodsPro &&
           AppleFamilyFromName(L"Powerbeats Pro") == AppleAudioFamily::Beats &&
           AppleFamilyFromName(L"AirPods") == AppleAudioFamily::AirPods &&
           AppleFamilyFromName(L"Mifa_A90") == AppleAudioFamily::Unknown, "Family from the Windows device name");
    Expect(AppleModelFamily(0x1420) == AppleAudioFamily::AirPodsPro && AppleModelFamily(0x0B20) == AppleAudioFamily::Beats,
           "Family from the advertised model");
    Expect(std::wstring(AppleModelName(0x2420)) == L"AirPods Pro 2", "Model name of AirPods Pro 2 USB-C");
}

// ---------------------------------------------------------------------------
// Profiles, Claim, vendor apps
// ---------------------------------------------------------------------------
HidCollectionInfo Col(uint16_t vid, uint16_t pid, uint16_t page, uint16_t usage, int iface, uint16_t in, uint16_t out,
                      uint16_t feat = 0, const wchar_t* container = L"{dev}") {
    HidCollectionInfo c;
    c.path = L"\\\\?\\hid#vid_x&pid_y&mi_0" + std::to_wstring(iface) + L"#" + std::to_wstring(page) + L"#" +
             std::to_wstring(usage) + L"#" + std::to_wstring(in) + std::to_wstring(out) + std::to_wstring(feat);
    c.containerId = std::wstring(container) + std::to_wstring(vid) + std::to_wstring(pid);
    c.vid = vid;
    c.pid = pid;
    c.usagePage = page;
    c.usage = usage;
    c.interfaceNumber = iface;
    c.inLen = in;
    c.outLen = out;
    c.featLen = feat;
    return c;
}

ProtocolFamily FamilyOf(const std::vector<HidCollectionInfo>& cols, size_t index) {
    PollContext ctx;
    const auto& profiles = BuiltinDeviceProfiles();
    for (const auto& a : AssignCollections(cols, profiles, ctx)) {
        if (a.index == index && a.profile) return a.profile->family;
    }
    return ProtocolFamily::None;
}

void TestProfiles() {
    std::vector<HidCollectionInfo> cols = {
        Col(0x1038, 0x1838, 0xFFC0, 0x0001, 3, 65, 65),        // 0 Aerox 3 dongle
        Col(0x1038, 0x1838, 0x0001, 0x0002, 0, 8, 0),          // 1 its mouse TLC
        Col(0x1038, 0x2253, 0xFFC0, 0x0001, 3, 64, 64),        // 2 Nova 5X
        Col(0x258A, 0x2022, 0xFF00, 0x0001, 2, 0, 0, 65),      // 3 Glorious Model O dongle
        Col(0x258A, 0x1007, 0xFF00, 0x0001, 2, 0, 0, 65),      // 4 an old SinoWealth mouse: never
        Col(0x373B, 0x1012, 0xFF1C, 0x0092, 2, 32, 32),        // 5 ATK Z87 (EVision, not CompX)
        Col(0x03F0, 0x05B7, 0xFF00, 0x0001, 3, 62, 62),        // 6 Cloud III: passive
        Col(0x0B05, 0x1ACE, 0xFF02, 0x0001, 2, 64, 64),        // 7 ROG Omni
        Col(0x1B1C, 0x0A64, 0xFF42, 0x0001, 3, 64, 64),        // 8 Virtuoso XT
        Col(0x36A7, 0xA887, 0xFF1C, 0x0092, 1, 64, 64),       // 9 WLmouse Beast X 4K
        Col(0x0B05, 0x1A72, 0x0001, 0x0002, 0, 65, 65),        // 10 ROG receiver, non-vendor page: never
        Col(0x1038, 0x1290, 0xFF00, 0x0001, 0, 32, 32),        // 11 Arctis Pro Wireless
        Col(0x1038, 0x1290, 0x000C, 0x0001, 0, 2, 0),          // 12 its consumer-control collection: never
    };
    Expect(FamilyOf(cols, 0) == ProtocolFamily::SteelSeriesMouse, "Aerox 3 dongle: SteelSeries mouse family");
    Expect(FamilyOf(cols, 1) == ProtocolFamily::None, "Aerox 3: the mouse TLC is never written");
    Expect(FamilyOf(cols, 2) == ProtocolFamily::SteelSeriesHeadset, "Nova 5X: SteelSeries headset family");
    Expect(FamilyOf(cols, 3) == ProtocolFamily::SinowealthFeature, "Glorious 258A:2022: SinoWealth query");
    Expect(FamilyOf(cols, 4) == ProtocolFamily::None, "SinoWealth 258A:1007 (ISP risk) is never touched");
    Expect(FamilyOf(cols, 5) == ProtocolFamily::TelinkFf1c, "373B:1012 FF1C:0092: EVision, not CompX 17B");
    Expect(FamilyOf(cols, 6) == ProtocolFamily::HyperxPassive && FamilyMode(ProtocolFamily::HyperxPassive) == PollMode::Passive,
           "Cloud III: listen only");
    Expect(FamilyOf(cols, 7) == ProtocolFamily::AsusRog, "ROG Omni receiver");
    Expect(FamilyOf(cols, 8) == ProtocolFamily::CorsairBragi, "Virtuoso XT: Bragi");
    Expect(FamilyOf(cols, 9) == ProtocolFamily::TelinkFf1c, "WLmouse Beast X 4K: FF1C with CRC");
    Expect(FamilyOf(cols, 10) == ProtocolFamily::None, "ROG: a vendor-page profile never takes a standard collection");
    Expect(FamilyOf(cols, 11) == ProtocolFamily::SteelSeriesHeadset, "Arctis Pro Wireless: vendor collection of interface 0");
    Expect(FamilyOf(cols, 12) == ProtocolFamily::None, "Arctis Pro Wireless: the consumer-control collection is never written");

    PollContext ctx;
    HidCollectionInfo stdBattery = Col(0x258A, 0x1007, 0x0001, 0x0002, 0, 8, 0);
    stdBattery.batteryUsages.push_back({HidReportKind::Feature, 0, 0x06, 0x20, 0, 0, 100});
    Expect(!IsStandardHidCandidate(stdBattery, ctx, BuiltinDeviceProfiles()), "258A stays out of the standard HID fallback");

    for (auto f : {ProtocolFamily::SteelSeriesMouse, ProtocolFamily::HyperxActive, ProtocolFamily::AsusRog,
                   ProtocolFamily::GloriousPassive, ProtocolFamily::SinowealthFeature}) {
        Expect(FamilyFromKey(FamilyKey(f)) == f, std::string("Family key round trip: ") + FamilyKey(f));
    }
    Expect(BrandOf(ProtocolFamily::CorsairBragi) == VendorBrand::Corsair && BrandOf(ProtocolFamily::TelinkFf1c) == VendorBrand::None,
           "Brands of the families");
    Expect(IsVendorAppProcess(VendorBrand::Corsair, L"iCUE.exe") && IsVendorAppProcess(VendorBrand::Corsair, L"Corsair.Service.exe"),
           "iCUE is recognized");
    Expect(IsVendorAppProcess(VendorBrand::SteelSeries, L"SteelSeriesGG.exe") &&
           IsVendorAppProcess(VendorBrand::HyperX, L"NGenuity2.exe") && IsVendorAppProcess(VendorBrand::Asus, L"ArmouryCrate.exe"),
           "GG, NGENUITY, Armoury Crate are recognized");
    Expect(!IsVendorAppProcess(VendorBrand::Asus, L"chrome.exe") && !IsVendorAppProcess(VendorBrand::None, L"iCUE.exe"),
           "Other processes are not vendor apps");

    const auto parsed = ParseDeviceProfilesJson(
        R"({"schema_version":1,"profiles":[{"id":"my_rog","family":"asus_rog","vid":"0x0B05","pids":["0x1ABC"],"params":{"variant":0}}]})");
    Expect(parsed.errors.empty() && parsed.added.size() == 1 && parsed.added[0].family == ProtocolFamily::AsusRog,
           "User profile may add a PID to a Wave 2 family");
    // Every built-in Wave 2 profile names its PIDs: a whole vendor ID is never polled.
    bool allListed = true;
    for (const auto& p : BuiltinDeviceProfiles()) {
        if (p.family >= ProtocolFamily::SteelSeriesMouse && p.pids.empty()) allListed = false;
    }
    Expect(allListed, "Wave 2 profiles use exact PID white lists");
}

// ---------------------------------------------------------------------------
// Change-only pushers keep the time of their last real frame
// ---------------------------------------------------------------------------
void TestStickyTime() {
    BatterySanitizer san;
    const int64_t now = 1'800'000'000;
    WirelessObservation o;
    o.logicalKey = L"hs80";
    o.name = L"Corsair HS80 RGB Wireless";
    o.kind = ObservationKind::Reading;
    o.battery.percent = 64;
    o.battery.accuracy = BatteryAccuracy::Exact;
    o.observedAtUnixSec = now - 3600;  // the headset reported 64 % an hour ago and nothing since
    auto out = san.Process({o}, now);
    Expect(out.size() == 1 && out[0].percent == 64 && out[0].updatedAtUnixSec == now - 3600,
           "Sticky level keeps the time of its frame, not the time of the poll");
    o.observedAtUnixSec = 0;
    out = san.Process({o}, now);
    Expect(out.size() == 1 && out[0].updatedAtUnixSec == now, "A fresh measurement is stamped with now");
    o.observedAtUnixSec = now + 600;
    out = san.Process({o}, now);
    Expect(out.size() == 1 && out[0].updatedAtUnixSec == now, "A time in the future is never used");
}

} // namespace

int main() {
    TestSteelSeriesMice();
    TestSteelSeriesHeadsets();
    TestCorsair();
    TestHyperx();
    TestAsus();
    TestTelinkAndOthers();
    TestApplePods();
    TestProfiles();
    TestStickyTime();
    if (g_failures == 0) {
        std::cout << "V11Stage3Tests: all checks passed\n";
        return 0;
    }
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
}
