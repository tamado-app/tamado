// Tamado v1.1, Stage 2: wireless HID core (9 protocol families on real hex frames), device profiles,
// PollContext::Claim, the telemetry sanitizer and the privacy of the diagnostics export.
#include <algorithm>
#include <cstring>
#include <cwctype>
#include <iostream>
#include <string>
#include <vector>

#include "battery/HidppProtocol.h"
#include "battery/wireless/BatterySanitizer.h"
#include "battery/wireless/DeviceProfiles.h"
#include "battery/wireless/WirelessProtocols.h"
#include "diag/DiagSanitize.h"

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

template <size_t N>
Bytes B(const std::array<uint8_t, N>& a) { return Bytes(a.data(), a.size()); }

// ---------------------------------------------------------------------------
// 1. Beken / Xenta
// ---------------------------------------------------------------------------
void TestBeken() {
    auto d = DecodeBekenFrame(B(Frame({0x03, 0x47, 0x40, 0x01, 0x64})));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 100 && d.battery.modelId == 0x47 && !d.battery.charging,
           "Beken: 03 47 40 01 64 = IO Nova SE 100 %");
    d = DecodeBekenFrame(B(Frame({0x03, 0x52, 0x41, 0x01, 0x32, 0x00, 0x00, 0x00}, 16)));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 50, "Beken: 41 prefix, padded report, 50 %");
    d = DecodeBekenFrame(B(Frame({0x03, 0x10, 0x40, 0x01, 0x0A})));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 100 && d.battery.modelId == 0x10 &&
               !d.battery.charging && d.battery.accuracy == BatteryAccuracy::Coarse,
           "Beken: 03 10 40 01 0A (model 0x10 decile scale) = 100 % Coarse");
    d = DecodeBekenFrame(B(Frame({0x03, 0x10, 0x40, 0x02, 0x07})));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 70 && d.battery.charging &&
               d.battery.accuracy == BatteryAccuracy::Coarse,
           "Beken: 03 10 40 02 07 (model 0x10 charging) = 70 % Coarse");
    Expect(DecodeBekenFrame(B(Frame({0x03, 0x10, 0x40, 0x01, 0x00}))).result == FrameResult::Asleep,
           "Beken: model 0x10 level 0 = asleep");
    d = DecodeBekenFrame(B(Frame({0x03, 0x47, 0x40, 0x01, 0x0A})));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 10 && d.battery.accuracy == BatteryAccuracy::Exact,
           "Beken: model 0x47 level 0x0A stays 10 % Exact (not scaled)");
    Expect(DecodeBekenFrame(B(Frame({0x03, 0x47, 0x40, 0x01, 0x00}))).result == FrameResult::Asleep,
           "Beken: level 0 = asleep, never 0 %");
    Expect(DecodeBekenFrame(B(Frame({0x02, 0x47, 0x40, 0x01, 0x64}))).result == FrameResult::Ignore,
           "Beken: another report ID is ignored");
    Expect(DecodeBekenFrame(B(Frame({0x03, 0x47, 0x40, 0x01, 0xC8}))).result == FrameResult::Ignore,
           "Beken: level > 100 is junk");
    Expect(DecodeBekenFrame(B(Frame({0x03, 0x47, 0x33, 0x01, 0x40}))).result == FrameResult::Ignore,
           "Beken: unknown prefix is ignored");
}

// ---------------------------------------------------------------------------
// 2. CompX 17B + Areson
// ---------------------------------------------------------------------------
std::vector<uint8_t> WithCompxChecksum(std::vector<uint8_t> f) {
    f.resize(kCompxFrameLen, 0);
    unsigned sum = 0;
    for (size_t i = 0; i < 16; ++i) sum += f[i];
    f[16] = static_cast<uint8_t>((0x55u - sum) & 0xFFu);
    return f;
}

void TestCompx() {
    const auto connect = BuildCompxRequest(kCompxCmdConnect);
    Expect(connect[0] == 0x08 && connect[1] == 0x03 && connect[16] == 0x4A, "CompX: 08 03 ... 4A");
    const auto power = BuildCompxRequest(kCompxCmdPower);
    Expect(power[0] == 0x08 && power[1] == 0x04 && power[16] == 0x49, "CompX: 08 04 ... 49");
    Expect(IsCompxChecksumValid(B(power)), "CompX: request checksum sums to 0x55");

    // Real capture: 35 %, discharging, 3732 mV.
    const auto capture = Frame({0x08, 0x04, 0, 0, 0, 0x02, 0x23, 0x00, 0x0E, 0x94, 0, 0, 0, 0, 0, 0, 0x82});
    auto d = DecodeCompxPower(B(capture), false);
    Expect(d.result == FrameResult::Reading && d.battery.percent == 35 && !d.battery.charging &&
               d.battery.millivolts == 3732 && d.battery.accuracy == BatteryAccuracy::Exact,
           "CompX: capture 08 04 ... 23 00 0E 94 ... 82 = 35 %, 3732 mV");
    auto broken = capture;
    broken[16] = 0x83;
    Expect(DecodeCompxPower(B(broken), false).result == FrameResult::Ignore, "CompX: bad checksum is dropped");

    bool connected = false;
    Expect(DecodeCompxConnect(B(WithCompxChecksum(Frame({0x08, 0x03, 0, 0, 0, 0, 0x01}))), connected) && connected,
           "CompX: connect status 1 = connected");
    Expect(DecodeCompxConnect(B(WithCompxChecksum(Frame({0x08, 0x03, 0, 0, 0, 0, 0x00}))), connected) && !connected,
           "CompX: connect status 0 = mouse off");

    d = DecodeCompxPower(B(WithCompxChecksum(Frame({0x08, 0x04, 0, 0, 0, 0, 0x00, 0x00, 0x00, 0x00}))), false);
    Expect(d.result == FrameResult::Asleep, "CompX: 0 % with 0 mV = asleep");
    d = DecodeCompxPower(B(WithCompxChecksum(Frame({0x08, 0x04, 0, 0, 0, 0, 0x5A, 0x01, 0x10, 0x04}))), false);
    Expect(d.result == FrameResult::Reading && d.battery.percent == 90 && d.battery.charging, "CompX: 90 % charging");

    // Areson split: steps of 10 %.
    d = DecodeCompxPower(B(WithCompxChecksum(Frame({0x08, 0x04, 0, 0, 0, 0, 0x08, 0x00}))), true);
    Expect(d.result == FrameResult::Reading && d.battery.percent == 80 && d.battery.accuracy == BatteryAccuracy::Coarse,
           "Areson: 0x08 = 80 %");
    d = DecodeCompxPower(B(WithCompxChecksum(Frame({0x08, 0x04, 0, 0, 0, 0, 0x50, 0x00}))), true);
    Expect(d.result == FrameResult::Ignore, "Areson: a direct percent is never multiplied to 800 %");
}

// ---------------------------------------------------------------------------
// 3. CompX keyboards + SONiX
// ---------------------------------------------------------------------------
std::vector<uint8_t> WithKbChecksum(std::vector<uint8_t> f) {
    f.resize(kCompxKbFrameLen, 0);
    unsigned sum = 0;
    for (size_t i = 0; i < 19; ++i) sum += f[i];
    f[19] = static_cast<uint8_t>(sum & 0xFF);
    return f;
}

void TestKeyboards() {
    const auto req = BuildCompxKbRequest();
    Expect(req[0] == 0x13 && req[1] == 0x4A && req[2] == 0x00 && req[19] == 0x5D, "CompX KB: 13 4A 00 ... 5D");

    auto d = DecodeCompxKbFrame(B(WithKbChecksum(Frame({0x13, 0x4A, 0x00, 0x00, 0x01, 0x4B, 0x01}))));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 75 && !d.battery.charging, "CompX KB: 75 % on battery");
    d = DecodeCompxKbFrame(B(WithKbChecksum(Frame({0x13, 0x4A, 0x00, 0x00, 0x01, 0x64, 0x10}))));
    Expect(d.result == FrameResult::Reading && d.battery.percent < 0 && d.battery.charging,
           "CompX KB: state 0x10 = on the cable, level unknown (pinned 100 is not trusted)");
    Expect(DecodeCompxKbFrame(B(WithKbChecksum(Frame({0x13, 0xCA, 0x00, 0x00, 0x01, 0x4B, 0x01})))).result == FrameResult::Ignore,
           "CompX KB: refused answer (bit 7) is dropped");
    Expect(DecodeCompxKbFrame(B(req)).result == FrameResult::Ignore, "CompX KB: an echo of the request is dropped");
    auto bad = WithKbChecksum(Frame({0x13, 0x4A, 0x00, 0x00, 0x01, 0x4B, 0x01}));
    bad[19] ^= 0x01;
    Expect(DecodeCompxKbFrame(B(bad)).result == FrameResult::Ignore, "CompX KB: bad checksum is dropped");

    const auto sreq = BuildSonixRequest();
    Expect(sreq[0] == 0x00 && sreq[1] == 0x20 && sreq[2] == 0x01 && sreq[32] == 0x21, "SONiX: 00 20 01 ... 21");
    d = DecodeSonixFrame(B(Frame({0x00, 0x20, 0x01, 0x00, 0x4B}, 33)));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 75, "SONiX: 20 01 00 4B = 75 % (with report ID)");
    d = DecodeSonixFrame(B(Frame({0x20, 0x01, 0x00, 0x3C}, 32)));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 60, "SONiX: 20 01 00 3C = 60 % (stripped report ID)");
    Expect(DecodeSonixFrame(B(Frame({0x00, 0x20, 0x01, 0x00, 0x00}, 33))).result == FrameResult::Asleep,
           "SONiX: level 0 = keyboard off");
    Expect(DecodeSonixFrame(B(Frame({0x00, 0x20, 0x02, 0x00, 0x4B}, 33))).result == FrameResult::Ignore,
           "SONiX: another command is ignored");
}

// ---------------------------------------------------------------------------
// 4. Logitech HID++ improvements + G435 rev.2
// ---------------------------------------------------------------------------
void TestLogitech() {
    hidpp::UnifiedBatteryCaps caps;
    const uint8_t capsResp[20] = {0x11, 0xFF, 0x05, 0x0A, 0x0F, 0x00, 0x00};
    Expect(hidpp::ParseUnifiedBatteryCapabilities1004(capsResp, 20, caps) && caps.valid && !caps.hasStateOfCharge,
           "HID++ 0x1004 fn 0: no state-of-charge flag");
    hidpp::HidppBatteryInfo info;
    const uint8_t noSoc[20] = {0x11, 0xFF, 0x05, 0x1A, 0x00, 0x04, 0x00};
    Expect(hidpp::ParseUnifiedBattery1004(noSoc, 20, info, caps) && info.percent == 60 &&
               info.accuracy == BatteryAccuracy::Coarse,
           "HID++ 0x1004: SoC 0 without the SoC flag is the 'good' level, not 0 %");
    const uint8_t socCaps[20] = {0x11, 0xFF, 0x05, 0x0A, 0x0F, 0x02, 0x00};
    hidpp::ParseUnifiedBatteryCapabilities1004(socCaps, 20, caps);
    const uint8_t zeroAll[20] = {0x11, 0xFF, 0x05, 0x1A, 0x00, 0x00, 0x00};
    Expect(caps.hasStateOfCharge && !hidpp::ParseUnifiedBattery1004(zeroAll, 20, info, caps),
           "HID++ 0x1004: SoC 0 and no level bits is no measurement");
    const uint8_t soc77[20] = {0x11, 0xFF, 0x05, 0x1A, 77, 0x04, 0x01};
    Expect(hidpp::ParseUnifiedBattery1004(soc77, 20, info, caps) && info.percent == 77 && info.isCharging &&
               info.accuracy == BatteryAccuracy::Exact,
           "HID++ 0x1004: exact SoC 77 % charging");

    const uint8_t adc[20] = {0x11, 0xFF, 0x06, 0x0A, 0x0F, 0x50, 0x01};  // 3920 mV, valid
    Expect(hidpp::ParseAdcMeasurement1F20(adc, 20, info) && info.percent >= 65 && info.percent <= 72 && !info.isCharging,
           "HID++ 0x1F20: 3920 mV ~ 70 %");
    const uint8_t adcOff[20] = {0x11, 0xFF, 0x06, 0x0A, 0x0F, 0x50, 0x00};
    Expect(!hidpp::ParseAdcMeasurement1F20(adcOff, 20, info), "HID++ 0x1F20: headset off is not 0 %");
    const uint8_t adcChg[20] = {0x11, 0xFF, 0x06, 0x0A, 0x10, 0x04, 0x03};
    Expect(hidpp::ParseAdcMeasurement1F20(adcChg, 20, info) && info.isCharging, "HID++ 0x1F20: charging bit");

    // G435 rev.2 (Holtek bridge)
    const std::string check = "123456789";
    Expect(Crc16Xmodem(Bytes(reinterpret_cast<const uint8_t*>(check.data()), check.size())) == 0x31C3,
           "G435: CRC-16/XMODEM check value 0x31C3");
    const auto ps = BuildG435PowerSavingOff();
    auto zeroed = ps;
    zeroed[3] = zeroed[4] = 0;
    const uint16_t crc = Crc16Xmodem(B(zeroed));
    Expect(ps.size() == 65 && ps[0] == 0x00 && ps[1] == 0x85 && ps[2] == 0x01 && ps[5] == 0x01 &&
               ps[3] == (crc & 0xFF) && ps[4] == (crc >> 8),
           "G435: power saving off = 00 85 01 crcL crcH 01, CRC over the zeroed frame (LE)");
    const auto remote = BuildG435SetMode(2, true);
    Expect(remote[1] == 0x80 && remote[2] == 0x07 && remote[5] == 0x50 && remote[6] == 0x41 && remote[7] == 0x0E &&
               remote[8] == 0x02 && remote[9] == 0x02 && remote[10] == 0xE1 && remote[11] == 0x01,
           "G435: remote mode = 80 | 50 41 0E TR 02 E1 01");
    const auto local = BuildG435SetMode(5, false);
    Expect(local[10] == 0xE1 && local[11] == 0x00, "G435: local mode = ... E1 00");
    const auto ota = BuildG435OtaBattery(4);
    Expect(ota[1] == 0x80 && ota[7] == 0x06 && ota[8] == 0x04 && ota[9] == 0x01 && ota[10] == 0x00 && ota[11] == 0x31,
           "G435: OTA battery = 80 | 50 41 06 TR 01 00 31");
    bool onlyKnown = true;
    for (size_t i = 12; i < 65; ++i) onlyKnown = onlyKnown && ota[i] == 0;
    Expect(onlyKnown, "G435: nothing but zero padding after the OTA command");
    Expect(NextG435Transmission(0) == 1 && NextG435Transmission(126) == 127 && NextG435Transmission(127) == 1,
           "G435: transmission counter 1..127");
    Expect(IsG435Ack(B(Frame({0x00, 'O', 0x01}, 65))) && !IsG435Ack(B(Frame({0x00, 'F'}, 65))), "G435: 'O' ack / 'F' fail");

    // Win32 input report: report ID 0, size, "PI" frame, payload 06 TR|80 00 mV(LE) = 3768 mV.
    const auto win32 = Frame({0x00, 0x14, 0x50, 0x49, 0x01, 0xC6, 0x27, 0x2C, 0x1E, 0x00, 0x07, 0x00,
                              0x06, 0x84, 0x00, 0xB8, 0x0E, 0x00, 0x00}, 65);
    Expect(DecodeG435OtaMillivolts(B(win32), 4) == 3768, "G435: OTA answer = 3768 mV");
    Expect(DecodeG435OtaMillivolts(B(win32), 5) == -1, "G435: an answer for another transmission is ignored");
    const auto published = Frame({0x06, 0x50, 0x49, 0x01, 0xC6, 0x27, 0x2C, 0x1E, 0x00, 0x07, 0x00,
                                  0x06, 0x84, 0x00, 0xB8, 0x0E, 0x00, 0x00, 0xFF, 0xFF});
    Expect(DecodeG435OtaMillivolts(B(published), 4) == 3768, "G435: published sample frame decodes to 3768 mV");
    const int pct = G435MillivoltsToPercent(3768);
    Expect(pct >= 43 && pct <= 45, "G435: 3768 mV ~ 44 %");
    Expect(G435MillivoltsToPercent(4250) == 100 && G435MillivoltsToPercent(1200) == -1, "G435: curve bounds");
}

// ---------------------------------------------------------------------------
// 5. Razer
// ---------------------------------------------------------------------------
void TestRazer() {
    const auto req = BuildRazerRequest(0x1F, kRazerCmdBatteryLevel);
    Expect(req.size() == 91 && req[0] == 0x00 && req[1] == 0x00 && req[2] == 0x1F && req[6] == 0x02 &&
               req[7] == 0x07 && req[8] == 0x80 && req[89] == (0x02 ^ 0x07 ^ 0x80),
           "Razer: 90-byte body, class 07 cmd 80, XOR CRC");

    auto resp = req;
    resp[1] = 0x02;     // status OK
    resp[10] = 0x80;    // arguments[1] = 128
    uint8_t crc = 0;
    for (size_t i = 3; i < 89; ++i) crc ^= resp[i];
    resp[89] = crc;
    RazerStatus status{};
    uint8_t value = 0;
    Expect(DecodeRazerResponse(B(resp), 0x1F, kRazerCmdBatteryLevel, status, value) && status == RazerStatus::Ok &&
               RazerRawToPercent(value) == 50,
           "Razer: raw 128 = 50 %");
    Expect(RazerRawToPercent(255) == 100 && RazerRawToPercent(0) == 0, "Razer: 0..255 scale");

    auto rgb = resp;
    rgb[7] = 0x0F;  // Synapse lighting answer
    Expect(!DecodeRazerResponse(B(rgb), 0x1F, kRazerCmdBatteryLevel, status, value),
           "Razer: Synapse RGB answer (class 0x0F) is not taken as battery");
    auto otherTx = resp;
    otherTx[2] = 0x3F;
    Expect(!DecodeRazerResponse(B(otherTx), 0x1F, kRazerCmdBatteryLevel, status, value), "Razer: transaction echo");
    auto badCrc = resp;
    badCrc[89] ^= 0x55;
    Expect(!DecodeRazerResponse(B(badCrc), 0x1F, kRazerCmdBatteryLevel, status, value), "Razer: CRC is checked");
    auto asleep = req;
    asleep[1] = 0x04;
    Expect(DecodeRazerResponse(B(asleep), 0x1F, kRazerCmdBatteryLevel, status, value) && status == RazerStatus::Timeout,
           "Razer: status 0x04 = mouse asleep");
}

// ---------------------------------------------------------------------------
// 6. Rapoo
// ---------------------------------------------------------------------------
void TestRapoo() {
    auto d = DecodeRapooFrame(B(Frame({0xBB, 0xB0, 0x01, 0x20, 0x03, 0x01, 0x55})));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 85 && !d.battery.charging, "Rapoo: BB B0 ... 01 55 = 85 %");
    d = DecodeRapooFrame(B(Frame({0x00, 0xBB, 0xB0, 0x01, 0x20, 0x03, 0x02, 0x40})));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 64 && d.battery.charging, "Rapoo: leading report ID 0, charging");
    d = DecodeRapooFrame(B(Frame({0xBB, 0xB0, 0x01, 0x20, 0x03, 0x02, 0x7F})));
    Expect(d.result == FrameResult::Reading && d.battery.percent < 0 && d.battery.charging, "Rapoo: 0x7F = level unknown");
    Expect(DecodeRapooFrame(B(Frame({0xBB, 0xB0, 0x01, 0x20, 0x03, 0x00, 0x40}))).result == FrameResult::Ignore,
           "Rapoo: transitional state 0 is dropped");

    auto nordic = Frame({0x07, 0x00, 0, 0, 0, 0, 0, 0x01, 0x4B, 0, 0, 0, 0, 0x17, 0x46}, 19);
    d = DecodeRapooFrame(B(nordic));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 75 && d.battery.embeddedPid == 0x4617 &&
               d.battery.transport == LinkTransport::Receiver,
           "Rapoo nRF54L: 75 %, embedded PID 17 46 = 0x4617");
    nordic[1] = 0x02;
    nordic[7] = 0x02;
    nordic[8] = 0x01;
    d = DecodeRapooFrame(B(nordic));
    Expect(d.result == FrameResult::Reading && d.battery.transport == LinkTransport::Cable && d.battery.charging &&
               d.battery.percent < 0,
           "Rapoo nRF54L: cable with the switch off (state 2, 1 %) = charging, level unknown");
    nordic[1] = 0x03;
    Expect(DecodeRapooFrame(B(nordic)).result == FrameResult::Ignore, "Rapoo nRF54L: transport > 2 is dropped");
    const auto short13 = Frame({0x07, 0x01, 0, 0, 0, 0, 0, 0x01, 0x32}, 13);
    d = DecodeRapooFrame(B(short13));
    Expect(d.result == FrameResult::Reading && d.battery.percent == 50 && d.battery.embeddedPid == 0 &&
               d.battery.transport == LinkTransport::Bluetooth,
           "Rapoo nRF54L: 13-byte report without embedded PID");
}

// ---------------------------------------------------------------------------
// 7. Sony
// ---------------------------------------------------------------------------
void TestSony() {
    Expect(SonyModelFromPid(0x0CE6) == SonyModel::DualSense && SonyModelFromPid(0x09CC) == SonyModel::DualShock4 &&
               SonyModelFromPid(0x1234) == SonyModel::Unknown,
           "Sony: model by PID");
    auto usb = Frame({0x01}, 64);
    usb[53] = 0x13;  // charging, level 3
    auto d = DecodeSonyFrame(B(usb), SonyModel::DualSense, false);
    Expect(d.result == FrameResult::Reading && d.battery.percent == 35 && d.battery.charging, "DualSense USB: 0x13 = 35 % charging");
    auto bt = Frame({0x31}, 78);
    bt[54] = 0x08;
    d = DecodeSonyFrame(B(bt), SonyModel::DualSense, true);
    Expect(d.result == FrameResult::Reading && d.battery.percent == 85 && !d.battery.charging, "DualSense BT 0x31: 85 %");
    bt[54] = 0x2A;
    d = DecodeSonyFrame(B(bt), SonyModel::DualSense, true);
    Expect(d.result == FrameResult::Reading && d.battery.percent == 100 && d.battery.full, "DualSense: state 2 = full");
    bt[54] = 0xA5;
    Expect(DecodeSonyFrame(B(bt), SonyModel::DualSense, true).result == FrameResult::Ignore, "DualSense: 0xA = error");
    Expect(DecodeSonyFrame(B(Frame({0x01}, 78)), SonyModel::DualSense, true).result == FrameResult::Ignore,
           "DualSense BT: the short 0x01 report (padded by Windows) carries no battery");

    auto ds4 = Frame({0x01}, 64);
    ds4[30] = 0x1B;  // cable, level 11
    d = DecodeSonyFrame(B(ds4), SonyModel::DualShock4, false);
    Expect(d.result == FrameResult::Reading && d.battery.percent == 100 && d.battery.full && !d.battery.charging,
           "DS4 USB: cable + level 11 = full");
    ds4[30] = 0x05;
    d = DecodeSonyFrame(B(ds4), SonyModel::DualShock4, false);
    Expect(d.result == FrameResult::Reading && d.battery.percent == 55 && !d.battery.charging, "DS4 USB: 55 %");
    auto ds4bt = Frame({0x11}, 78);
    ds4bt[32] = 0x14;
    d = DecodeSonyFrame(B(ds4bt), SonyModel::DualShock4, true);
    Expect(d.result == FrameResult::Reading && d.battery.percent == 45 && d.battery.charging, "DS4 BT 0x11: cable level 4");
    Expect(DecodeSonyFrame(B(Frame({0x01}, 64)), SonyModel::DualShock4Dongle, false).result == FrameResult::Asleep,
           "DS4 dongle without a controller = asleep");
}

// ---------------------------------------------------------------------------
// 8 + 9. Xbox, standard HID
// ---------------------------------------------------------------------------
void TestSystemFamilies() {
    Expect(XInputBatteryLevelToPercent(0) == 5 && XInputBatteryLevelToPercent(1) == 20 &&
               XInputBatteryLevelToPercent(2) == 55 && XInputBatteryLevelToPercent(3) == 100 &&
               XInputBatteryLevelToPercent(7) == -1,
           "XInput: 4 steps 5/20/55/100");
    Expect(CapacityToPercent(30, 60) == 50 && CapacityToPercent(0, 0) == -1 && CapacityToPercent(70, 60) == 100,
           "WGI: remaining / full capacity");
    Expect(ScaleHidBatteryValue(50, 0, 100) == 50 && ScaleHidBatteryValue(128, 0, 255) == 50 &&
               ScaleHidBatteryValue(101, 0, 100) == -1 && ScaleHidBatteryValue(80, 0, 0) == 80,
           "Standard HID: logical range scaling");
    Expect(IsPowerDeviceCollection(0x84) && IsPowerDeviceCollection(0x85) && !IsPowerDeviceCollection(0x01),
           "Standard HID: UPS collections are excluded");
    Expect(LipoMillivoltsToPercent(4186) == 100 && LipoMillivoltsToPercent(3500) == 0 && LipoMillivoltsToPercent(100) == -1,
           "Li-Po curve bounds");
}

// ---------------------------------------------------------------------------
// Profiles, PollContext::Claim, forbidden rules
// ---------------------------------------------------------------------------
HidCollectionInfo Col(uint16_t vid, uint16_t pid, uint16_t page, uint16_t usage, uint16_t in, uint16_t out,
                      uint16_t feat = 0, int iface = -1, const std::wstring& cid = L"", const std::wstring& product = L"") {
    HidCollectionInfo c;
    c.vid = vid;
    c.pid = pid;
    c.usagePage = page;
    c.usage = usage;
    c.inLen = in;
    c.outLen = out;
    c.featLen = feat;
    c.interfaceNumber = iface;
    c.containerId = cid.empty() ? (L"{" + FormatVidPid(vid, pid) + L"}") : cid;
    c.productName = product;
    return c;
}

const DeviceProfile* AssignedProfile(const std::vector<CollectionAssignment>& a, size_t index) {
    for (const auto& x : a) {
        if (x.index == index) return x.profile;
    }
    return nullptr;
}

void TestProfiles() {
    const auto profiles = ComposeProfiles({});
    std::vector<HidCollectionInfo> cols = {
        Col(0x3554, 0xF527, 0xFF02, 0x0002, 17, 17),                    // 0 CompX 17B mouse
        Col(0x3554, 0xF527, 0xFF04, 0x0002, 0, 0, 8),                   // 1 forbidden FF04
        Col(0x3554, 0xFA09, 0xFF02, 0x0002, 20, 20),                    // 2 CompX keyboard
        Col(0x25A7, 0xFA7B, 0xFF02, 0x0002, 17, 17),                    // 3 Areson FA7B forbidden
        Col(0x25A7, 0xFA07, 0xFF01, 0x0000, 17, 0, 0, 1),               // 4 Areson split input
        Col(0x046D, 0x0ADF, 0xFF00, 0x0001, 65, 65),                    // 5 G435 rev.2
        Col(0x046D, 0x0ADF, 0xFF00, 0x0002, 20, 20),                    // 6 (hypothetical) HID++-shaped on G435
        Col(0x046D, 0x0ACB, 0xFFC0, 0x0001, 8, 515, 64),                // 7 G435 rev.1
        Col(0x046D, 0xC52B, 0xFF00, 0x0001, 7, 7),                      // 8 Unifying short
        Col(0x046D, 0xC52B, 0xFF00, 0x0002, 20, 20),                    // 9 Unifying long
        Col(0x05AC, 0x024F, 0xFF60, 0x0061, 33, 33, 0, 3),              // 10 fake Apple without FF59
        Col(0x24AE, 0x1417, 0xFF00, 0x0002, 19, 0),                     // 11 Rapoo nRF54L
        Col(0x24AE, 0x1417, 0xFF00, 0x0001, 513, 513),                  // 12 Rapoo firmware interface
        Col(0x1D57, 0xFA60, 0xFF00, 0x0001, 32, 32),                    // 13 Beken
        Col(0x054C, 0x0CE6, 0x0001, 0x0005, 64, 48),                    // 14 DualSense
        Col(0x1532, 0x00B7, 0x0001, 0x0002, 0, 0, 91),                  // 15 Razer
        Col(0x2DC8, 0x3106, 0x0001, 0x0005, 64, 0),                     // 16 unknown gamepad (std HID candidate)
    };
    cols[16].batteryUsages.push_back({HidReportKind::Feature, 3, 0x06, 0x20, 0, 0, 100});

    PollContext ctx;
    const auto a = AssignCollections(cols, profiles, ctx);
    auto fam = [&](size_t i) {
        const auto* p = AssignedProfile(a, i);
        return p ? p->family : ProtocolFamily::None;
    };
    Expect(fam(0) == ProtocolFamily::Compx17, "Profiles: 3554 FF02:0002 17/17 = CompX 17B");
    Expect(fam(1) == ProtocolFamily::None && IsForbiddenCollection(cols[1], profiles), "Profiles: CompX FF04:0002 is never opened");
    Expect(fam(2) == ProtocolFamily::CompxKeyboard, "Profiles: 3554 FF02:0002 20/20 = CompX keyboard");
    Expect(fam(3) == ProtocolFamily::Forbidden, "Profiles: Areson FA7B is forbidden");
    Expect(fam(4) == ProtocolFamily::CompxAresonSplit, "Profiles: Areson FA07 input collection");
    Expect(fam(5) == ProtocolFamily::LogitechG435Holtek, "Profiles: 046D:0ADF FF00 65/65 = G435 rev.2");
    Expect(fam(6) == ProtocolFamily::None && ctx.Owner(0x046D, 0x0ADF) == ProtocolFamily::LogitechG435Holtek,
           "Claim: HID++ never touches the G435 bridge");
    Expect(fam(7) == ProtocolFamily::Forbidden && !AssignedProfile(a, 7)->note.empty(),
           "Profiles: G435 rev.1 0ACB is forbidden with a Bluetooth hint");
    Expect(fam(8) == ProtocolFamily::LogitechHidpp && fam(9) == ProtocolFamily::LogitechHidpp, "Profiles: Unifying HID++ 7/7 + 20/20");
    Expect(fam(10) == ProtocolFamily::None, "Profiles: 05AC:024F without FF59:0061 65/65 (a real Apple) is not touched");
    Expect(fam(11) == ProtocolFamily::RapooPassive, "Profiles: Rapoo FF00:0002 19 B = passive");
    Expect(fam(12) == ProtocolFamily::None && IsForbiddenCollection(cols[12], profiles),
           "Profiles: Rapoo 513-byte firmware interface is never opened");
    Expect(fam(13) == ProtocolFamily::BekenPassive, "Profiles: Beken FF00:0001");
    Expect(fam(14) == ProtocolFamily::SonyPassive, "Profiles: DualSense 0001:0005");
    Expect(fam(15) == ProtocolFamily::Razer90, "Profiles: Razer 0001:0002 feature 91 B");
    Expect(fam(16) == ProtocolFamily::None && IsStandardHidCandidate(cols[16], ctx, profiles),
           "Standard HID: an unclaimed gamepad with Battery Strength is a candidate");
    auto risky = cols[16];
    risky.vid = 0x258A;
    Expect(!IsStandardHidCandidate(risky, ctx, profiles), "Standard HID: SinoWealth 258A is never queried");
    auto claimed = cols[0];
    claimed.batteryUsages = cols[16].batteryUsages;
    Expect(!IsStandardHidCandidate(claimed, ctx, profiles), "Standard HID: a claimed device is skipped");
    auto ups = cols[16];
    ups.usagePage = 0x84;
    Expect(!IsStandardHidCandidate(ups, ctx, profiles), "Standard HID: UPS is skipped");

    // Fake Apple with its FF59 companion and the F99 MAX exception.
    std::vector<HidCollectionInfo> sonix = {
        Col(0x05AC, 0x024F, 0xFF60, 0x0061, 33, 33, 0, 3, L"{kb}"),
        Col(0x05AC, 0x024F, 0xFF59, 0x0061, 65, 65, 0, 4, L"{kb}"),
    };
    PollContext ctx2;
    auto a2 = AssignCollections(sonix, profiles, ctx2);
    Expect(AssignedProfile(a2, 0) && AssignedProfile(a2, 0)->family == ProtocolFamily::SonixKeyboard,
           "Profiles: 05AC:024F FF60 + FF59 companion = SONiX");
    sonix[0].productName = L"F99 MAX Dongle";
    PollContext ctx3;
    a2 = AssignCollections(sonix, profiles, ctx3);
    Expect(!AssignedProfile(a2, 0), "Profiles: AULA F99 MAX dongle (other protocol) is not sent 20 01");

    PollContext pc;
    Expect(pc.Claim(0x1234, 0x0001, ProtocolFamily::Compx17), "Claim: first claim");
    Expect(pc.Claim(0x1234, 0x0001, ProtocolFamily::Compx17), "Claim: the owner may claim again");
    Expect(!pc.Claim(0x1234, 0x0001, ProtocolFamily::StandardHid), "Claim: another family is refused");
    Expect(pc.Owner(0x1234, 0x0001) == ProtocolFamily::Compx17 && pc.IsClaimed(0x1234, 0x0001) &&
               !pc.IsClaimed(0x1234, 0x0002),
           "Claim: owner lookup");

    // Logitech BLE HID-over-GATT (0xFF43:0x0202 + fallback 0xFF43 with Report ID 0x11) vs wired USB 0xFF43 & legacy bridges.
    auto makeLogiBle = [](uint16_t pid, uint16_t usage, uint16_t inLen, uint16_t outLen, bool bt, bool has11) {
        auto c = Col(0x046D, pid, 0xFF43, usage, inLen, outLen);
        c.bluetooth = bt;
        c.bluetoothLe = bt;
        if (has11) {
            c.inputReportIds = {0x11};
            c.outputReportIds = {0x11};
        } else {
            c.inputReportIds = {0x10};
            c.outputReportIds = {0x10};
        }
        return c;
    };
    std::vector<HidCollectionInfo> logiBleCols = {
        makeLogiBle(0xB034, 0x0202, 20, 20, true, true),   // 0 MX Master 3S BLE (20/20)
        makeLogiBle(0xB037, 0x0202, 64, 64, true, true),   // 1 MX Anywhere 3S BLE (multi-report with 0x11)
        makeLogiBle(0xB369, 0x0204, 20, 20, true, true),   // 2 fallback 0xFF43 BLE with Report ID 0x11
        makeLogiBle(0xC33C, 0x0602, 20, 20, false, true),  // 3 wired USB G513 0xFF43 -> must NOT match
        makeLogiBle(0xC70E, 0x0202, 20, 20, true, true),   // 4 legacy USB BT bridge C70A..C71F -> must NOT match
        makeLogiBle(0xB034, 0x0202, 20, 20, true, false),  // 5 missing Report ID 0x11 -> must NOT match
    };
    PollContext ctxBle;
    const auto aBle = AssignCollections(logiBleCols, profiles, ctxBle);
    auto famBle = [&](size_t i) {
        const auto* p = AssignedProfile(aBle, i);
        return p ? p->family : ProtocolFamily::None;
    };
    Expect(famBle(0) == ProtocolFamily::LogitechHidpp && AssignedProfile(aBle, 0)->id == "logitech_hidpp_ble",
           "Profiles: MX Master 3S BLE 0xFF43:0x0202 matches logitech_hidpp_ble");
    Expect(famBle(1) == ProtocolFamily::LogitechHidpp && AssignedProfile(aBle, 1)->id == "logitech_hidpp_ble",
           "Profiles: multi-report BLE 0xFF43:0x0202 with Report ID 0x11 matches");
    Expect(famBle(2) == ProtocolFamily::LogitechHidpp && AssignedProfile(aBle, 2)->id == "logitech_hidpp_ble_fallback",
           "Profiles: fallback BLE 0xFF43 with Report ID 0x11 matches");
    Expect(famBle(3) == ProtocolFamily::None, "Profiles: wired USB 0xFF43 Logitech is excluded from BLE HID++");
    Expect(famBle(4) == ProtocolFamily::None, "Profiles: legacy 046D:C70E USB BT bridge is excluded");
    Expect(famBle(5) == ProtocolFamily::None, "Profiles: BLE 0xFF43 without Report ID 0x11 is excluded");

    int pMi = -1, pCol = -1;
    bool pBt = false, pBle = false;
    ParseHidPathParts(L"\\\\?\\hid#{00001812-0000-1000-8000-00805f9b34fb}_dev_vid&02046d_pid&b034&col03#...",
                      pMi, pCol, pBt, &pBle);
    Expect(pBt && pBle && pCol == 3, "ParseHidPathParts identifies HID-over-GATT 0x1812 as BLE");
    ParseHidPathParts(L"\\\\?\\hid#{00001124-0000-1000-8000-00805f9b34fb}_vid&0002054c_pid&0ce6#...",
                      pMi, pCol, pBt, &pBle);
    Expect(pBt && !pBle, "ParseHidPathParts keeps Classic BT 0x1124 distinct from BLE");

    // device_profiles.json
    const std::string json = R"({"schema_version":1,
      "profiles":[
        {"id":"my_mouse","name":"Моя мышь","kind":"mouse","family":"compx_17b","priority":950,
         "match":{"vid":"0x1A2B","pids":["0x3C4D"],"usage_page":"0xFF02","usage":"0x02","in_len":17,"out_len":17}},
        {"id":"evil","family":"forbidden","vid":"0x1111","pids":["0x2222"]},
        {"id":"no_pids","family":"compx_17b","vid":"0x1111"}
      ],
      "disabled":["compx17_3554","forbid_g435_rev1"]})";
    const auto ov = ParseDeviceProfilesJson(json);
    Expect(ov.added.size() == 1 && ov.added[0].vid == 0x1A2B && ov.added[0].pids == std::vector<uint16_t>{0x3C4D} &&
               ov.added[0].priority == 900 && ov.added[0].family == ProtocolFamily::Compx17,
           "JSON: a user profile, priority clamped to 900");
    Expect(ov.errors.size() == 2, "JSON: forbidden family and a VID without PIDs are refused");
    const auto composed = ComposeProfiles(ov);
    const bool hasCompx3554 = std::any_of(composed.begin(), composed.end(), [](const DeviceProfile& p) { return p.id == "compx17_3554"; });
    const bool hasG435Ban = std::any_of(composed.begin(), composed.end(), [](const DeviceProfile& p) { return p.id == "forbid_g435_rev1"; });
    Expect(!hasCompx3554 && hasG435Ban, "JSON: a built-in can be disabled, a Forbidden rule cannot");
    Expect(ParseDeviceProfilesJson("{oops").errors.size() == 1, "JSON: broken file is reported, not fatal");

    Expect(IsGenericReceiverName(L"2.4G Wireless Receiver") && IsGenericReceiverName(L"USB Receiver") &&
               IsGenericReceiverName(L"") && !IsGenericReceiverName(L"ATK X1 Ultimate") && !IsGenericReceiverName(L"X6"),
           "Generic receiver names");

    int iface = 0, col = 0;
    bool bt = false;
    ParseHidPathParts(L"\\\\?\\hid#vid_1d57&pid_fa60&mi_02&col01#8&2a&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}", iface, col, bt);
    Expect(iface == 2 && col == 1 && !bt, "HID path: mi_02 col01");
    ParseHidPathParts(L"\\\\?\\hid#{00001124-0000-1000-8000-00805f9b34fb}_vid&0002054c_pid&0ce6#9&1&0&0000#{4d1e}", iface, col, bt);
    Expect(iface == -1 && col == -1 && bt, "HID path: Bluetooth Classic HID");
}

// ---------------------------------------------------------------------------
// Sanitizer
// ---------------------------------------------------------------------------
WirelessObservation Obs(const std::wstring& key, ObservationKind kind, int pct = -1, bool charging = false) {
    WirelessObservation o;
    o.logicalKey = key;
    o.name = L"Mouse";
    o.category = DeviceCategory::Mouse;
    o.kind = kind;
    o.battery.percent = pct;
    o.battery.charging = charging;
    return o;
}

void TestSanitizer() {
    const int64_t t0 = 1'800'000'000;
    BatterySanitizer s;
    auto r = s.Process({Obs(L"m", ObservationKind::Reading, 80)}, t0);
    Expect(r.size() == 1 && r[0].percent == 80 && r[0].hasBatteryReport && r[0].isConnected && r[0].updatedAtUnixSec == t0,
           "Sanitizer: first reading");
    r = s.Process({Obs(L"m", ObservationKind::Asleep)}, t0 + 600);
    Expect(r.size() == 1 && r[0].percent == 80 && r[0].isConnected && r[0].updatedAtUnixSec == t0,
           "Grace Period: asleep after 10 min keeps 80 % with its old time");
    r = s.Process({Obs(L"m", ObservationKind::Silent)}, t0 + 1700);
    Expect(r.size() == 1 && r[0].isConnected && r[0].percent == 80, "Grace Period: still held at 28 min");
    r = s.Process({Obs(L"m", ObservationKind::Silent)}, t0 + 1900);
    Expect(r.size() == 1 && !r[0].isConnected && r[0].percent == 80, "Grace Period: after 30 min = disconnected, last value");

    BatterySanitizer s0;
    r = s0.Process({Obs(L"z", ObservationKind::Asleep)}, t0);
    Expect(r.empty(), "Sanitizer: a sleeping device without history is never shown as 0 %");

    BatterySanitizer sw;
    auto warm = Obs(L"h", ObservationKind::Reading, 40);
    warm.warmupSec = 6;
    r = sw.Process({warm}, t0);
    Expect(r.empty(), "Warmup Gate: the first reading right after link-up is ignored");
    warm.battery.percent = 77;
    r = sw.Process({warm}, t0 + 60);
    Expect(r.size() == 1 && r[0].percent == 77, "Warmup Gate: the next reading is accepted");
    r = sw.Process({Obs(L"h", ObservationKind::Asleep)}, t0 + 120);
    warm.battery.percent = 41;
    r = sw.Process({warm}, t0 + 125);
    Expect(r.size() == 1 && r[0].percent == 77, "Warmup Gate: after a reconnect the transient 41 % is not shown");

    BatterySanitizer sf;
    auto kb = Obs(L"kb", ObservationKind::Reading, 60);
    kb.falseFullOnCable = true;
    sf.Process({kb}, t0);
    kb.battery.percent = 100;
    r = sf.Process({kb}, t0 + 120);
    Expect(r.size() == 1 && r[0].percent == 60 && r[0].isCharging && r[0].accuracy == BatteryAccuracy::Coarse,
           "False 100 %: a jump 60 -> 100 on the cable = charging at 60 %");
    r = sf.Process({kb}, t0 + 4000);
    Expect(r.size() == 1 && r[0].percent == 60 && r[0].isCharging, "False 100 %: stays pinned while the cable is in");
    kb.battery.percent = 58;
    r = sf.Process({kb}, t0 + 5000);
    Expect(r.size() == 1 && r[0].percent == 58 && !r[0].isCharging, "False 100 %: cable out, real level again");

    BatterySanitizer sm;
    auto recv = Obs(L"rapoo:4617", ObservationKind::Reading, 70);
    recv.containerId = L"{receiver}";
    auto cable = Obs(L"rapoo:4617", ObservationKind::Reading, -1, true);
    cable.containerId = L"{cable}";
    cable.battery.transport = LinkTransport::Cable;
    r = sm.Process({recv, cable}, t0);
    Expect(r.size() == 1 && r[0].percent == 70 && r[0].isCharging && r[0].containerId == L"{receiver}",
           "Merge: receiver + cable = one device, level from the receiver, charging from the cable");

    BatterySanitizer su;
    r = su.Process({Obs(L"c", ObservationKind::Reading, -1, true)}, t0);
    Expect(r.size() == 1 && !r[0].hasBatteryReport && !r[0].note.empty(), "Unknown level on the cable = hint, no fake value");

    auto note = Obs(L"g435", ObservationKind::NoteOnly);
    note.note = L"Подключите по Bluetooth";
    r = su.Process({note}, t0);
    Expect(r.size() == 1 && !r[0].hasBatteryReport && r[0].note == L"Подключите по Bluetooth", "NoteOnly device");

    BatterySanitizer sp;
    sp.Process({Obs(L"p", ObservationKind::Reading, 55)}, t0);
    r = sp.Process({Obs(L"p", ObservationKind::NotPolled)}, t0 + 7200);
    Expect(r.size() == 1 && r[0].isConnected && r[0].percent == 55, "Game pause: not polled keeps the device connected");
}

// ---------------------------------------------------------------------------
// Diagnostics privacy
// ---------------------------------------------------------------------------
bool ContainsCi(const std::wstring& hay, const std::wstring& needle) {
    std::wstring h = hay, n = needle;
    for (auto& c : h) c = static_cast<wchar_t>(towlower(c));
    for (auto& c : n) c = static_cast<wchar_t>(towlower(c));
    return h.find(n) != std::wstring::npos;
}

void TestDiagnostics() {
    diag::DiagPrivacyContext ctx;
    ctx.userName = L"valya";
    ctx.computerName = L"DESKTOP-K7Q2ZX";
    ctx.userDomain = L"DESKTOP-K7Q2ZX";
    ctx.userProfile = L"C:\\Users\\valya";
    const std::wstring raw =
        L"Профиль C:\\Users\\valya\\AppData\\Local\\Tamado, ПК DESKTOP-K7Q2ZX, юзер VALYA; "
        L"другой D:\\Users\\Guest7\\x; ключ sk-proj-abcdefghij0123456789KLMN; "
        L"gh ghp_ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789; Authorization: Bearer abc.def.ghi; "
        L"jwt eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.sig; token 7f3a9c; "
        L"G435 Wireless Gaming Headset, AULA F98Pro V3";
    const std::wstring clean = diag::SanitizeDiagText(raw, ctx);
    Expect(!ContainsCi(clean, L"valya"), "Diag: user name removed");
    Expect(!ContainsCi(clean, L"DESKTOP-K7Q2ZX"), "Diag: computer name removed");
    Expect(!ContainsCi(clean, L"Guest7"), "Diag: other \\Users\\<name> segments removed");
    Expect(!ContainsCi(clean, L"sk-proj-abcdefghij") && !ContainsCi(clean, L"ghp_ABCDEF") &&
               !ContainsCi(clean, L"abc.def.ghi") && !ContainsCi(clean, L"eyJhbGci") && !ContainsCi(clean, L"7f3a9c"),
           "Diag: tokens and keys removed");
    Expect(ContainsCi(clean, L"G435 Wireless Gaming Headset") && ContainsCi(clean, L"AULA F98Pro V3") &&
               ContainsCi(clean, L"%USERPROFILE%"),
           "Diag: model names stay readable");

    const std::string h1 = diag::SaltedShortHash("salt-a", L"{1b2c3d4e-0000-1111-2222-333344445555}");
    const std::string h2 = diag::SaltedShortHash("salt-a", L"{1b2c3d4e-0000-1111-2222-333344445555}");
    const std::string h3 = diag::SaltedShortHash("salt-b", L"{1b2c3d4e-0000-1111-2222-333344445555}");
    Expect(h1.size() == 8 && h1 == h2 && h1 != h3, "Diag: salted SHA-256 hash, 8 hex, per-report salt");
    Expect(diag::SaltedShortHash("salt-a", L"").empty(), "Diag: empty id = empty hash");
    const std::string salt1 = diag::MakeDiagSalt(), salt2 = diag::MakeDiagSalt();
    Expect(salt1.size() == 32 && salt1 != salt2, "Diag: random salt");

    const std::string nine = "123456789";
    Expect(diag::Crc32(reinterpret_cast<const uint8_t*>(nine.data()), nine.size()) == 0xCBF43926u, "Zip: CRC-32 check value");
    const std::string zip = diag::BuildStoredZip({{"summary.md", "hello"}, {"diagnostics.json", "{}"}}, 0, 0x5A21);
    Expect(zip.size() > 30 && zip.compare(0, 4, "PK\x03\x04") == 0, "Zip: local header");
    Expect(zip.find("PK\x05\x06") != std::string::npos && zip.find("summary.md") != std::string::npos,
           "Zip: end of central directory and names");
    const uint32_t helloCrc = 0x3610A686u;
    const char crcBytes[4] = {static_cast<char>(helloCrc & 0xFF), static_cast<char>((helloCrc >> 8) & 0xFF),
                              static_cast<char>((helloCrc >> 16) & 0xFF), static_cast<char>((helloCrc >> 24) & 0xFF)};
    Expect(zip.compare(14, 4, std::string(crcBytes, 4)) == 0, "Zip: CRC of the stored entry");
    Expect(diag::JsonQuote(L"a\"b\\c") == "\"a\\\"b\\\\c\"", "Diag: JSON quoting");

    // v1.2 Step 1: --listen-hid candidate filtering (includes non-standard MI_02 000A:0000 inLen>=4, blocks keyboard/mouse/consumer)
    const auto builtIn = BuiltinDeviceProfiles();
    Expect(diag::IsListenHidCandidate(Col(0x3554, 0xF5D5, 0xFF02, 0x0002, 17, 17), builtIn),
           "ListenHid: vendor FF02 collection is eligible");
    Expect(diag::IsListenHidCandidate(Col(0x1234, 0x5678, 0x000A, 0x0000, 8, 0), builtIn),
           "ListenHid: non-standard MI_02 000A:0000 with inLen>=4 is eligible");
    Expect(!diag::IsListenHidCandidate(Col(0x1234, 0x5678, 0x000A, 0x0000, 2, 0), builtIn),
           "ListenHid: non-standard collection with inLen<4 is ignored");
    Expect(!diag::IsListenHidCandidate(Col(0x1234, 0x5678, 0x0001, 0x0006, 8, 0), builtIn),
           "ListenHid: standard keyboard is never captured");
    Expect(!diag::IsListenHidCandidate(Col(0x1234, 0x5678, 0x0001, 0x0002, 8, 0), builtIn),
           "ListenHid: standard mouse is never captured");
    Expect(!diag::IsListenHidCandidate(Col(0x1234, 0x5678, 0x000C, 0x0001, 8, 0), builtIn),
           "ListenHid: consumer media keys are never captured");
    Expect(diag::IsListenHidCandidate(Col(0x054C, 0x0CE6, 0x0001, 0x0005, 64, 0), builtIn),
           "ListenHid: gamepad collection is eligible");
    Expect(!diag::IsListenHidCandidate(Col(0x3554, 0xF5D5, 0xFF04, 0x0002, 65, 65), builtIn),
           "ListenHid: forbidden collection is never captured");

    // v1.2 Step 1: compact BLE GATT UUID formatting
    const uint8_t btBase[8] = {0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB};
    Expect(diag::FormatBleUuid(0x0000180Fu, 0x0000u, 0x1000u, btBase) == L"0x180F",
           "BLE GATT: standard Battery Service UUID formats compactly as 0x180F");
    Expect(diag::FormatBleUuid(0x00002A19u, 0x0000u, 0x1000u, btBase) == L"0x2A19",
           "BLE GATT: standard Battery Level UUID formats compactly as 0x2A19");
    const uint8_t logiTail[8] = {0x9D, 0xA8, 0x00, 0x02, 0xA5, 0xD5, 0xC5, 0x1B};
    Expect(diag::FormatBleUuid(0x00010000u, 0x0000u, 0x1000u, logiTail) == L"00010000-0000-1000-9da8-0002a5d5c51b",
           "BLE GATT: custom vendor 128-bit UUID formats as lowercase canonical string");
}

void TestV13Step2SafetyAndHeuristic() {
    // 1. 5-step USB HID filter: UPS VIDs, system battery class/ACPI, Power Device 0x84/0x85
    const auto builtIn = BuiltinDeviceProfiles();
    PollContext ctx;
    auto makeBattCol = [](uint16_t vid, uint16_t pid, uint16_t up, bool sysBatt = false) {
        HidCollectionInfo c = Col(vid, pid, up, 0x0001, 8, 0);
        HidBatteryUsage bu;
        bu.kind = HidReportKind::Input;
        bu.usagePage = 0x06;
        bu.usage = 0x20;
        c.batteryUsages.push_back(bu);
        c.isSystemBattery = sysBatt;
        return c;
    };
    Expect(IsStandardHidCandidate(makeBattCol(0x1234, 0x5678, 0x0001), ctx, builtIn),
           "StdHid: regular peripheral battery is accepted");
    Expect(!IsStandardHidCandidate(makeBattCol(0x051D, 0x0002, 0x0001), ctx, builtIn),
           "StdHid: APC UPS (051D) rejected");
    Expect(!IsStandardHidCandidate(makeBattCol(0x0764, 0x0501, 0x0001), ctx, builtIn),
           "StdHid: CyberPower UPS (0764) rejected");
    Expect(!IsStandardHidCandidate(makeBattCol(0x0463, 0xFFFF, 0x0001), ctx, builtIn),
           "StdHid: Eaton UPS (0463) rejected");
    Expect(!IsStandardHidCandidate(makeBattCol(0x10AF, 0x0001, 0x0001), ctx, builtIn),
           "StdHid: Liebert UPS (10AF) rejected");
    Expect(!IsStandardHidCandidate(makeBattCol(0x1234, 0x5678, 0x0001, true), ctx, builtIn),
           "StdHid: ACPI/CmBatt/HidBatt system battery rejected");
    Expect(!IsStandardHidCandidate(makeBattCol(0x1234, 0x5678, 0x0084), ctx, builtIn),
           "StdHid: Power Device 0x84 rejected");

    // 2. Corsair 1B1C:0A97 must be Forbidden (never active writes / keepalive)
    {
        PollContext c2;
        HidCollectionInfo corsair = Col(0x1B1C, 0x0A97, 0xFF42, 0x0001, 65, 65, 0, 4);
        const auto assigned = AssignCollections({corsair}, builtIn, c2);
        Expect(assigned.size() == 1 && assigned[0].profile->family == ProtocolFamily::Forbidden,
               "Corsair 1B1C:0A97 is device-level Forbidden");
    }

    // 3. Beken 1D57:FA60 MI_02 0x000A fallback is strictly passive
    {
        PollContext c3;
        HidCollectionInfo beken = Col(0x1D57, 0xFA60, 0x0001, 0x000A, 16, 0, 0, 2);
        const auto assigned = AssignCollections({beken}, builtIn, c3);
        Expect(assigned.size() == 1 && assigned[0].profile->family == ProtocolFamily::BekenPassive,
               "Beken 1D57:FA60 MI_02 0x000A matches passive Beken family");
    }

    // 4. 6-step charging heuristic in BatterySanitizer
    BatterySanitizer san;
    auto obs = [](int pct, bool charging, int mv = 0, ObservationKind kind = ObservationKind::Reading, bool falseFull = false) {
        WirelessObservation o;
        o.logicalKey = L"test:mouse";
        o.name = L"Mouse";
        o.category = DeviceCategory::Mouse;
        o.kind = kind;
        o.battery.percent = pct;
        o.battery.charging = charging;
        o.battery.millivolts = mv;
        o.falseFullOnCable = falseFull;
        return o;
    };

    // Initial reading
    auto r = san.Process({obs(50, false, 3800)}, 1000);
    Expect(r.size() == 1 && r[0].percent == 50 && !r[0].isCharging, "Heur: initial 50% discharging");

    // Sleep -> wake rebound of +3% must be ignored on the very first reading after sleep
    san.Process({obs(0, false, 0, ObservationKind::Asleep)}, 1060);
    r = san.Process({obs(53, false, 3820)}, 1120);
    Expect(r.size() == 1 && r[0].percent == 53 && !r[0].isCharging,
           "Heur: OCV rebound on first packet after sleep does not trigger charging");

    // Single +1% step without sleep is not yet confirmed charging
    r = san.Process({obs(54, false, 3825)}, 1180);
    Expect(r.size() == 1 && !r[0].isCharging, "Heur: single +1% step does not trigger charging");

    // Second consecutive rising step confirms heuristic charging
    r = san.Process({obs(55, false, 3830)}, 1240);
    Expect(r.size() == 1 && r[0].isCharging, "Heur: two rising steps confirm charging");

    // Plateau for 25 min below 95% clears heuristic charging
    r = san.Process({obs(55, false, 3830)}, 1240 + BatterySanitizer::kHeuristicPlateauSec);
    Expect(r.size() == 1 && !r[0].isCharging, "Heur: 25 min plateau below 95% clears charging");

    // Sustained +40 mV jump confirms heuristic charging; drop resets immediately
    r = san.Process({obs(55, false, 3880)}, 1240 + BatterySanitizer::kHeuristicPlateauSec + 60);
    Expect(r.size() == 1 && r[0].isCharging, "Heur: +50 mV jump triggers charging");
    r = san.Process({obs(54, false, 3870)}, 1240 + BatterySanitizer::kHeuristicPlateauSec + 120);
    Expect(r.size() == 1 && !r[0].isCharging, "Heur: any % drop resets charging immediately");

    // Delay trusting 100% jump on falseFullOnCable devices for 12 minutes
    BatterySanitizer san2;
    san2.Process({obs(97, false, 0, ObservationKind::Reading, true)}, 2000);
    r = san2.Process({obs(100, false, 0, ObservationKind::Reading, true)}, 2100);
    Expect(r.size() == 1 && r[0].percent == 97, "Heur: 100% without full flag is held back before 12 min");
    r = san2.Process({obs(100, false, 0, ObservationKind::Reading, true)}, 2100 + BatterySanitizer::kFullConfirmDelaySec);
    Expect(r.size() == 1 && r[0].percent == 100, "Heur: 100% accepted after 12 min hold");

    // Distant +1% steps separated by >30 min must NOT accumulate into heuristic charging
    BatterySanitizer san3;
    san3.Process({obs(60, false)}, 10000);
    r = san3.Process({obs(61, false)}, 10100);
    Expect(r.size() == 1 && !r[0].isCharging, "Heur: first +1% not charging");
    r = san3.Process({obs(62, false)}, 10100 + BatterySanitizer::kRiseStepWindowSec + 10);
    Expect(r.size() == 1 && !r[0].isCharging, "Heur: second +1% after >30 min resets window and does not trigger charging");

    // Anti-spike gate: single sudden >=25% drop requires a second confirming reading
    BatterySanitizer san4;
    san4.Process({obs(80, false)}, 20000);
    r = san4.Process({obs(40, false)}, 20060);
    Expect(r.size() == 1 && r[0].percent == 80, "Heur: single -40% spike is held back");
    r = san4.Process({obs(40, false)}, 20120);
    Expect(r.size() == 1 && r[0].percent == 40, "Heur: confirmed drop is accepted on second packet");
}

} // namespace

int main() {
    TestBeken();
    TestCompx();
    TestKeyboards();
    TestLogitech();
    TestRazer();
    TestRapoo();
    TestSony();
    TestSystemFamilies();
    TestProfiles();
    TestSanitizer();
    TestDiagnostics();
    TestV13Step2SafetyAndHeuristic();
    if (g_failures == 0) {
        std::cout << "V11Stage2Tests: all passed\n";
        return 0;
    }
    std::cerr << "V11Stage2Tests: " << g_failures << " failure(s)\n";
    return 1;
}
