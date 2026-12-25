#include "battery/wireless/WirelessProtocols.h"

#include <algorithm>
#include <cmath>

namespace tamado::wireless {

namespace {

struct CurvePoint {
    int mv;
    int pct;
};

// Points sorted by descending voltage.
int InterpolateDescending(const CurvePoint* curve, size_t count, int mv) {
    if (count == 0) return -1;
    if (mv >= curve[0].mv) return curve[0].pct;
    if (mv <= curve[count - 1].mv) return curve[count - 1].pct;
    for (size_t i = 1; i < count; ++i) {
        if (mv >= curve[i].mv) {
            const int hiMv = curve[i - 1].mv, loMv = curve[i].mv;
            const int hiPct = curve[i - 1].pct, loPct = curve[i].pct;
            const double t = static_cast<double>(mv - loMv) / static_cast<double>(hiMv - loMv);
            return static_cast<int>(std::lround(loPct + t * (hiPct - loPct)));
        }
    }
    return curve[count - 1].pct;
}

constexpr CurvePoint kLipo13[] = {
    {4186, 100}, {4067, 90}, {3989, 80}, {3922, 70}, {3859, 60}, {3811, 50}, {3778, 40},
    {3751, 30}, {3717, 20}, {3671, 10}, {3646, 5}, {3579, 2}, {3500, 0}};

// G435 rev.2 discharge curve used by the hardware-tested open tool for this bridge.
constexpr CurvePoint kG435Curve[] = {
    {4200, 100}, {4100, 90}, {4000, 80}, {3900, 65}, {3800, 50}, {3750, 40},
    {3700, 30}, {3650, 20}, {3600, 10}, {3500, 5}, {3300, 0}};

bool PlausibleCellMillivolts(int mv) { return mv >= 2800 && mv <= 4500; }

uint8_t Sum8(Bytes data, size_t begin, size_t endExclusive) {
    unsigned sum = 0;
    for (size_t i = begin; i < endExclusive && i < data.size(); ++i) sum += data[i];
    return static_cast<uint8_t>(sum & 0xFFu);
}

FrameDecode Reading(int percent, bool charging, BatteryAccuracy acc = BatteryAccuracy::Exact) {
    FrameDecode d;
    d.result = FrameResult::Reading;
    d.battery.percent = percent;
    d.battery.charging = charging;
    d.battery.accuracy = acc;
    return d;
}

FrameDecode Asleep() {
    FrameDecode d;
    d.result = FrameResult::Asleep;
    return d;
}

std::array<uint8_t, kG435FrameLen> BuildG435Frame(uint8_t hidCmd, std::initializer_list<uint8_t> data) {
    std::array<uint8_t, kG435FrameLen> pkt{};
    pkt[0] = 0x00;  // report ID: the bridge collection has none
    pkt[1] = hidCmd;
    pkt[2] = static_cast<uint8_t>(data.size());
    size_t i = 5;
    for (uint8_t b : data) {
        if (i >= pkt.size()) break;
        pkt[i++] = b;
    }
    const uint16_t crc = Crc16Xmodem(Bytes(pkt.data(), pkt.size()));  // CRC bytes are still zero here
    pkt[3] = static_cast<uint8_t>(crc & 0xFF);
    pkt[4] = static_cast<uint8_t>(crc >> 8);
    return pkt;
}

} // namespace

int LipoMillivoltsToPercent(int millivolts) {
    if (!PlausibleCellMillivolts(millivolts)) return -1;
    return InterpolateDescending(kLipo13, std::size(kLipo13), millivolts);
}

// ---- 1. Beken / Xenta ----------------------------------------------------------------------

FrameDecode DecodeBekenFrame(Bytes f) {
    if (f.size() < 5 || f[0] != 0x03) return {};
    if (f[2] != 0x40 && f[2] != 0x41) return {};
    const uint8_t state = f[3];
    const uint8_t level = f[4];
    if (level > 100) return {};
    if (state != 0x01 && state != 0x02) return {};
    if (level == 0) return Asleep();  // a sleeping link reports 0: never show a fabricated 0 %
    // Beken model 0x10 (1D57:FA60 MI_02 000A:0000, verified live frame 03 10 40 01 0A)
    // reports battery on a 1..10 decile scale (0x0A = 100%), while other models (e.g. 0x47) use 0..100.
    const bool decileModel = (f[1] == 0x10 && level <= 10);
    const int percent = decileModel ? static_cast<int>(level) * 10 : static_cast<int>(level);
    const BatteryAccuracy acc = decileModel ? BatteryAccuracy::Coarse : BatteryAccuracy::Exact;
    FrameDecode d = Reading(percent, state == 0x02, acc);
    d.battery.modelId = f[1];
    return d;
}

// ---- 2. CompX 17B ---------------------------------------------------------------------------

std::array<uint8_t, kCompxFrameLen> BuildCompxRequest(uint8_t command) {
    std::array<uint8_t, kCompxFrameLen> pkt{};
    pkt[0] = 0x08;
    pkt[1] = command;
    pkt[16] = static_cast<uint8_t>((0x55u - Sum8(Bytes(pkt.data(), pkt.size()), 0, 16)) & 0xFFu);
    return pkt;
}

bool IsCompxChecksumValid(Bytes f) {
    if (f.size() < kCompxFrameLen) return false;
    return Sum8(f, 0, kCompxFrameLen) == 0x55;
}

bool DecodeCompxConnect(Bytes f, bool& connected) {
    if (f.size() < kCompxFrameLen || f[0] != 0x08 || f[1] != kCompxCmdConnect) return false;
    if (!IsCompxChecksumValid(f)) return false;
    if (f[6] > 1) return false;
    connected = f[6] == 1;
    return true;
}

FrameDecode DecodeCompxPower(Bytes f, bool scaleX10) {
    if (f.size() < kCompxFrameLen || f[0] != 0x08 || f[1] != kCompxCmdPower) return {};
    if (!IsCompxChecksumValid(f)) return {};
    const int raw = f[6];
    const bool charging = f[7] == 1;
    const int mv = (static_cast<int>(f[8]) << 8) | f[9];
    const int byVoltage = LipoMillivoltsToPercent(mv);
    FrameDecode d;
    if (scaleX10) {
        if (raw > 10) return {};  // FA7B-style direct percent: a x10 scale would show 800 %
        if (raw == 0) {
            if (byVoltage >= 0) d = Reading(byVoltage, charging, BatteryAccuracy::Coarse);
            else if (charging) d = Reading(-1, true, BatteryAccuracy::Coarse);
            else return Asleep();
        } else {
            d = Reading(raw * 10, charging, BatteryAccuracy::Coarse);
        }
    } else {
        if (raw > 100) return {};
        if (raw == 0) {
            if (byVoltage >= 0) d = Reading(byVoltage, charging, BatteryAccuracy::Coarse);
            else if (charging) d = Reading(-1, true, BatteryAccuracy::Coarse);
            else return Asleep();
        } else {
            d = Reading(raw, charging);
        }
    }
    if (PlausibleCellMillivolts(mv)) d.battery.millivolts = mv;
    return d;
}

// ---- 3a. CompX keyboards ----------------------------------------------------------------------

std::array<uint8_t, kCompxKbFrameLen> BuildCompxKbRequest() {
    std::array<uint8_t, kCompxKbFrameLen> pkt{};
    pkt[0] = 0x13;
    pkt[1] = 0x4A;
    pkt[19] = Sum8(Bytes(pkt.data(), pkt.size()), 0, 19);
    return pkt;
}

FrameDecode DecodeCompxKbFrame(Bytes f) {
    if (f.size() < kCompxKbFrameLen || f[0] != 0x13) return {};
    if ((f[1] & 0x7F) != 0x4A) return {};
    if (f[1] & 0x80) return {};  // the keyboard refused the request
    if (f[19] != Sum8(f, 0, 19)) return {};
    bool allZero = true;
    for (size_t i = 4; i < 19; ++i) {
        if (f[i] != 0) {
            allZero = false;
            break;
        }
    }
    if (allZero) return {};  // an echo of our own request
    const uint8_t level = f[5];
    const uint8_t state = f[6];
    if (state == 0x01) {
        if (level < 1 || level > 100) return {};
        return Reading(level, false);
    }
    if ((state & 0xF0) == 0x10) {
        // On its cable the receiver pins or freezes the level: charging, exact level unknown.
        return Reading(-1, true, BatteryAccuracy::Coarse);
    }
    return {};
}

// ---- 3b. SONiX keyboards ------------------------------------------------------------------------

std::array<uint8_t, kSonixFrameLen> BuildSonixRequest() {
    std::array<uint8_t, kSonixFrameLen> pkt{};
    pkt[0] = 0x00;
    pkt[1] = 0x20;
    pkt[2] = 0x01;
    pkt[32] = Sum8(Bytes(pkt.data(), pkt.size()), 1, 32);
    return pkt;
}

FrameDecode DecodeSonixFrame(Bytes f) {
    size_t o = 0;
    if (f.size() >= 5 && f[0] == 0x00 && f[1] == 0x20) o = 1;
    if (f.size() < o + 4) return {};
    if (f[o] != 0x20 || f[o + 1] != 0x01 || f[o + 2] != 0x00) return {};
    const uint8_t level = f[o + 3];
    if (level == 0) return Asleep();  // keyboard off, out of range or in BT / wired mode
    if (level > 100) return {};
    return Reading(level, false);
}

// ---- 4. Logitech G435 rev.2 ------------------------------------------------------------------

uint16_t Crc16Xmodem(Bytes data) {
    uint16_t crc = 0x0000;
    for (uint8_t b : data) {
        crc = static_cast<uint16_t>(crc ^ (static_cast<uint16_t>(b) << 8));
        for (int i = 0; i < 8; ++i) {
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021) : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

std::array<uint8_t, kG435FrameLen> BuildG435PowerSavingOff() {
    return BuildG435Frame(0x85, {0x01});
}

std::array<uint8_t, kG435FrameLen> BuildG435SetMode(uint8_t transmission, bool remote) {
    return BuildG435Frame(0x80, {0x50, 0x41, 0x0E, transmission, 0x02, 0xE1, static_cast<uint8_t>(remote ? 0x01 : 0x00)});
}

std::array<uint8_t, kG435FrameLen> BuildG435OtaBattery(uint8_t transmission) {
    return BuildG435Frame(0x80, {0x50, 0x41, 0x06, transmission, 0x01, 0x00, 0x31});
}

uint8_t NextG435Transmission(uint8_t current) {
    return static_cast<uint8_t>(current % 127 + 1);
}

bool IsG435Ack(Bytes report) {
    return report.size() >= 2 && report[0] == 0x00 && report[1] == 'O';
}

int DecodeG435OtaMillivolts(Bytes r, uint8_t transmission) {
    // The "PI" frame starts after the report ID and a size byte (Win32 buffer), or right after a
    // report ID on the older bridge layout: look for it in the first bytes only.
    size_t start = SIZE_MAX;
    for (size_t i = 0; i + 1 < r.size() && i <= 3; ++i) {
        if (r[i] == 'P' && r[i + 1] == 'I') {
            start = i;
            break;
        }
    }
    if (start == SIZE_MAX || r.size() < start + 10) return -1;
    const size_t len = static_cast<size_t>(r[start + 8]) | (static_cast<size_t>(r[start + 9]) << 8);
    const size_t payload = start + 10;
    if (len < 5 || r.size() < payload + 5) return -1;
    if (r[payload] != 0x06) return -1;
    if ((r[payload + 1] & 0x7F) != (transmission & 0x7F)) return -1;
    if (r[payload + 2] != 0x00) return -1;
    const int mv = static_cast<int>(r[payload + 3]) | (static_cast<int>(r[payload + 4]) << 8);
    return PlausibleCellMillivolts(mv) ? mv : -1;
}

int G435MillivoltsToPercent(int millivolts) {
    if (!PlausibleCellMillivolts(millivolts)) return -1;
    return InterpolateDescending(kG435Curve, std::size(kG435Curve), millivolts);
}

// ---- 5. Razer ---------------------------------------------------------------------------

std::array<uint8_t, kRazerReportLen> BuildRazerRequest(uint8_t transactionId, uint8_t commandId) {
    std::array<uint8_t, kRazerReportLen> buf{};
    uint8_t* body = buf.data() + 1;  // buf[0] = report ID 0
    body[0] = 0x00;                  // status: new command
    body[1] = transactionId;
    body[5] = 0x02;                  // data size
    body[6] = kRazerClassPower;
    body[7] = commandId;
    uint8_t crc = 0;
    for (size_t i = 2; i < 88; ++i) crc ^= body[i];
    body[88] = crc;
    return buf;
}

bool DecodeRazerResponse(Bytes r, uint8_t transactionId, uint8_t commandId, RazerStatus& status, uint8_t& value) {
    if (r.size() < kRazerReportLen || r[0] != 0x00) return false;
    const uint8_t* body = r.data() + 1;
    if (body[0] > 5) return false;
    if (body[1] != transactionId) return false;
    if (body[6] != kRazerClassPower || body[7] != commandId) return false;  // e.g. Synapse RGB (0x0F)
    uint8_t crc = 0;
    for (size_t i = 2; i < 88; ++i) crc ^= body[i];
    if (crc != body[88]) return false;
    status = static_cast<RazerStatus>(body[0]);
    value = body[9];  // arguments[1]
    return true;
}

int RazerRawToPercent(uint8_t raw) {
    return static_cast<int>(std::lround(raw * 100.0 / 255.0));
}

// ---- 6. Rapoo ---------------------------------------------------------------------------

FrameDecode DecodeRapooFrame(Bytes f) {
    // Legacy BB B0 [mode] [dpi lo] [dpi hi] [state] [percent], with or without a leading report ID 0.
    size_t o = SIZE_MAX;
    if (f.size() >= 7 && f[0] == 0xBB && f[1] == 0xB0) o = 0;
    else if (f.size() >= 8 && f[0] == 0x00 && f[1] == 0xBB && f[2] == 0xB0) o = 1;
    if (o != SIZE_MAX) {
        const uint8_t state = f[o + 5];
        const uint8_t pct = f[o + 6];
        if (state != 1 && state != 2) return {};  // 0 = transitional
        const bool charging = state == 2;
        if (pct == 0x7F || (charging && pct <= 1)) return Reading(-1, true, BatteryAccuracy::Coarse);
        if (pct > 100) return {};
        if (pct == 0 && !charging) return Asleep();
        return Reading(pct, charging);
    }
    // nRF54L report 0x07 (13 / 16 / 19 bytes).
    if (f.size() >= 9 && f[0] == 0x07) {
        const uint8_t transport = f[1] & 0x0F;
        if (transport > 2) return {};
        const uint8_t status = f[7];
        const uint8_t pct = f[8];
        if (status != 1 && status != 2) return {};
        const bool charging = status == 2;
        FrameDecode d;
        if (pct == 0x7F || (charging && pct <= 1)) d = Reading(-1, true, BatteryAccuracy::Coarse);
        else if (pct > 100) return {};
        else if (pct == 0 && !charging) return Asleep();
        else d = Reading(pct, charging);
        d.battery.transport = transport == 2 ? LinkTransport::Cable
            : (transport == 1 ? LinkTransport::Bluetooth : LinkTransport::Receiver);
        if (f.size() >= 15) {
            d.battery.embeddedPid = static_cast<uint16_t>(f[13] | (static_cast<uint16_t>(f[14]) << 8));
        }
        return d;
    }
    return {};
}

// ---- 7. Sony ---------------------------------------------------------------------------------

SonyModel SonyModelFromPid(uint16_t pid) {
    switch (pid) {
    case 0x0CE6:
    case 0x0DF2:
        return SonyModel::DualSense;
    case 0x05C4:
    case 0x09CC:
        return SonyModel::DualShock4;
    case 0x0BA0:
        return SonyModel::DualShock4Dongle;
    default:
        return SonyModel::Unknown;
    }
}

FrameDecode DecodeSonyFrame(Bytes f, SonyModel model, bool bluetooth) {
    if (f.empty()) return {};
    if (model == SonyModel::DualSense) {
        uint8_t b = 0;
        if (!bluetooth && f[0] == 0x01 && f.size() >= 64) b = f[53];
        else if (bluetooth && f[0] == 0x31 && f.size() >= 78) b = f[54];
        else return {};
        const int level = b & 0x0F;
        const int state = (b & 0xF0) >> 4;
        if (state == 0x0 || state == 0x1) {
            if (level > 10) return {};
            return Reading(std::min(level * 10 + 5, 100), state == 0x1, BatteryAccuracy::Coarse);
        }
        if (state == 0x2) {
            FrameDecode d = Reading(100, false, BatteryAccuracy::Coarse);
            d.battery.full = true;
            return d;
        }
        return {};  // 0xA / 0xB voltage or temperature error, 0xF unknown
    }
    if (model == SonyModel::DualShock4 || model == SonyModel::DualShock4Dongle) {
        uint8_t b = 0;
        if (!bluetooth && f[0] == 0x01 && f.size() >= 64) b = f[30];
        else if (bluetooth && f[0] == 0x11 && f.size() >= 78) b = f[32];
        else return {};
        if (model == SonyModel::DualShock4Dongle && b == 0x00) return Asleep();  // no controller paired
        const int level = b & 0x0F;
        const bool cable = (b & 0x10) != 0;
        if (cable) {
            if (level < 10) return Reading(level * 10 + 5, true, BatteryAccuracy::Coarse);
            if (level == 10) return Reading(100, true, BatteryAccuracy::Coarse);
            if (level == 11) {
                FrameDecode d = Reading(100, false, BatteryAccuracy::Coarse);
                d.battery.full = true;
                return d;
            }
            return {};
        }
        if (level > 10) return {};
        return Reading(level < 10 ? level * 10 + 5 : 100, false, BatteryAccuracy::Coarse);
    }
    return {};
}

// ---- 8. Xbox ---------------------------------------------------------------------------------

int XInputBatteryLevelToPercent(uint8_t level) {
    switch (level) {
    case 0: return 5;
    case 1: return 20;
    case 2: return 55;
    case 3: return 100;
    default: return -1;
    }
}

int CapacityToPercent(int remaining, int fullCharge) {
    if (fullCharge <= 0 || remaining < 0) return -1;
    const int pct = static_cast<int>(std::lround(static_cast<double>(remaining) * 100.0 / fullCharge));
    return std::clamp(pct, 0, 100);
}

// ---- 9. Standard HID battery ---------------------------------------------------------------

int ScaleHidBatteryValue(int32_t value, int32_t logicalMin, int32_t logicalMax) {
    if (logicalMax > logicalMin) {
        if (value < logicalMin || value > logicalMax) return -1;
        const double t = static_cast<double>(value - logicalMin) / static_cast<double>(logicalMax - logicalMin);
        return std::clamp(static_cast<int>(std::lround(t * 100.0)), 0, 100);
    }
    return (value >= 0 && value <= 100) ? static_cast<int>(value) : -1;
}

bool IsPowerDeviceCollection(uint16_t usagePage) {
    return usagePage == 0x84 || usagePage == 0x85;
}

} // namespace tamado::wireless
