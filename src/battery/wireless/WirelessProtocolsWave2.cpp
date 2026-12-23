#include "battery/wireless/WirelessProtocolsWave2.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace tamado::wireless {

namespace {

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

FrameDecode ChargingUnknownLevel() {
    FrameDecode d = Reading(-1, true, BatteryAccuracy::Coarse);
    return d;
}

uint16_t Le16(Bytes f, size_t i) {
    return static_cast<uint16_t>(f[i] | (static_cast<unsigned>(f[i + 1]) << 8));
}

struct CurvePoint {
    int mv;
    int pct;
};

// Points sorted by descending voltage, linear between points.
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

// Cloud Flight discharge curve: points evaluated from the polynomial HeadsetControl documents for
// 3649..3975 mV (100 % from 3975 mV), extended linearly below.
constexpr CurvePoint kFlightCurve[] = {
    {3975, 100}, {3950, 93}, {3925, 87}, {3900, 82}, {3880, 78}, {3860, 73}, {3840, 68}, {3820, 62},
    {3800, 55}, {3780, 48}, {3760, 40}, {3740, 32}, {3720, 24}, {3700, 16}, {3680, 10}, {3660, 6},
    {3649, 5}, {3500, 2}, {3300, 0}};

constexpr SteelMouseModel kSteelMice[] = {
    {0x1838, L"SteelSeries Aerox 3 Wireless", 0x1838, false},
    {0x183A, L"SteelSeries Aerox 3 Wireless", 0x1838, true},
    {0x1878, L"SteelSeries Aerox 3 Wireless", 0x1878, false},
    {0x187A, L"SteelSeries Aerox 3 Wireless", 0x1878, true},
    {0x1852, L"SteelSeries Aerox 5 Wireless", 0x1852, false},
    {0x1854, L"SteelSeries Aerox 5 Wireless", 0x1852, true},
    {0x185C, L"SteelSeries Aerox 5 Wireless", 0x185C, false},
    {0x185E, L"SteelSeries Aerox 5 Wireless", 0x185C, true},
    {0x1860, L"SteelSeries Aerox 5 Wireless", 0x1860, false},
    {0x1862, L"SteelSeries Aerox 5 Wireless", 0x1860, true},
    {0x1858, L"SteelSeries Aerox 9 Wireless", 0x1858, false},
    {0x185A, L"SteelSeries Aerox 9 Wireless", 0x1858, true},
    {0x1874, L"SteelSeries Aerox 9 Wireless", 0x1874, false},
    {0x1876, L"SteelSeries Aerox 9 Wireless", 0x1874, true},
    {0x1840, L"SteelSeries Prime Wireless", 0x1840, false},
    {0x1842, L"SteelSeries Prime Wireless", 0x1840, true},
    {0x1848, L"SteelSeries Prime Mini Wireless", 0x1848, false},
    {0x184A, L"SteelSeries Prime Mini Wireless", 0x1848, true},
};

constexpr AsusModel kAsusModels[] = {
    {0x1C69, L"ROG Harpe II Ace", 0x1AD0, true, false},
    {0x1AD0, L"ROG Harpe II Ace", 0x1AD0, false, false},
    {0x1B67, L"ROG Harpe Ace Extreme", 0x1B67, true, false},
    {0x1B63, L"ROG Harpe Ace Mini", 0x1B63, true, false},
    {0x1B16, L"ROG Keris II Ace", 0x1B16, true, false},
    {0x1C0C, L"ROG Keris II Origin", 0x1C0C, true, false},
    {0x1D4C, L"ROG Keris II Origin", 0x1D4C, true, false},
    {0x1A72, L"ROG Gladius III Aimpoint", 0x1A72, false, false},
    {0x1A70, L"ROG Gladius III Aimpoint", 0x1A72, true, false},
    {0x1B0C, L"ROG Gladius III Eva 2", 0x1B0C, false, false},
    {0x1B0A, L"ROG Gladius III Eva 2", 0x1B0C, true, false},
    {0x197F, L"ROG Gladius III Wireless", 0x197F, false, false},
    {0x197D, L"ROG Gladius III Wireless", 0x197F, true, false},
    {0x1A1A, L"ROG Chakram X", 0x1A1A, false, false},
    {0x1A18, L"ROG Chakram X", 0x1A1A, true, false},
    {0x1A94, L"ROG Harpe Ace Aim Lab", 0x1A94, false, false},
    {0x1A92, L"ROG Harpe Ace Aim Lab", 0x1A94, true, false},
    {0x1A68, L"ROG Keris Wireless Aimpoint", 0x1A68, false, false},
    {0x1A66, L"ROG Keris Wireless Aimpoint", 0x1A68, true, false},
    {0x1979, L"ROG Spatha X", 0x1979, false, false},
    {0x1977, L"ROG Spatha X", 0x1979, true, false},
    {0x19F4, L"TUF Gaming M4 Wireless", 0x19F4, false, false},
    {0x1A8D, L"ASUS TX Gaming Mouse", 0x1A8D, false, false},
    {0x1AF5, L"ASUS TX Gaming Mouse Mini", 0x1AF5, false, false},
    {0x1AF3, L"ASUS TX Gaming Mouse Mini", 0x1AF5, true, false},
    {0x18E5, L"ROG Chakram", 0x18E5, false, true},
    {0x18E3, L"ROG Chakram", 0x18E5, true, true},
    {0x1960, L"ROG Keris Wireless", 0x1960, false, true},
    {0x195E, L"ROG Keris Wireless", 0x1960, true, true},
    {0x1A59, L"ROG Keris EVA Edition", 0x1A59, false, true},
    {0x1A57, L"ROG Keris EVA Edition", 0x1A59, true, true},
    {0x1908, L"ROG Pugio II", 0x1908, false, true},
    {0x1906, L"ROG Pugio II", 0x1908, true, true},
    {0x1949, L"ROG Strix Impact II Wireless", 0x1949, false, true},
    {0x1947, L"ROG Strix Impact II Wireless", 0x1949, true, true},
    {0x1C57, L"TUF Gaming Mini Miku Edition", 0x1C57, false, false},
    {0x1C56, L"TUF Gaming Mini Miku Edition", 0x1C57, true, false},
};

struct PidName {
    uint16_t pid;
    const wchar_t* name;
};

constexpr PidName kAsusOmniKeyboards[] = {
    {0x1A85, L"ROG Azoth"},          {0x1C25, L"ROG Azoth X"},          {0x1B42, L"ROG Azoth Extreme"},
    {0x1CF1, L"ROG Azoth Extreme"},  {0x1AB0, L"ROG Strix Scope II 96"}, {0x1B7A, L"ROG Strix Scope II 96 RX"},
    {0x1B06, L"ROG Falchion RX LP"}, {0x1DA4, L"ROG Azoth Extreme"},    {0x1E5D, L"ROG Strix Morph 96"},
    {0x1CEA, L"ROG Strix Morph 96"},
};

} // namespace

std::vector<uint8_t> PadReport(std::initializer_list<uint8_t> head, size_t len) {
    std::vector<uint8_t> out(std::max(len, head.size()), 0);
    std::copy(head.begin(), head.end(), out.begin());
    return out;
}

// ---- SteelSeries mice ---------------------------------------------------------------------

FrameDecode DecodeSteelSeriesMouse(Bytes f, bool requireEcho) {
    if (f.size() < 2) return {};
    if (requireEcho && f[0] != kSteelMouseCmdCable && f[0] != kSteelMouseCmdDongle) return {};
    const uint8_t v = f[1];
    if (v == 0) return Asleep();
    const int raw = v & 0x7F;
    if (raw == 0) return {};
    const int level = (raw - 1) * 5;
    if (level > 100) return {};
    return Reading(level, (v & 0x80) != 0, BatteryAccuracy::Coarse);
}

const SteelMouseModel* FindSteelMouseModel(uint16_t pid) {
    for (const auto& m : kSteelMice) {
        if (m.pid == pid) return &m;
    }
    return nullptr;
}

// ---- SteelSeries headsets -----------------------------------------------------------------

std::vector<uint8_t> ArctisHidapiRequest(ArctisVariant v, int step) {
    switch (v) {
    case ArctisVariant::Arctis7:
        return {0x06, static_cast<uint8_t>(step == 0 ? 0x14 : 0x18)};
    case ArctisVariant::Arctis1:
        return {0x06, 0x12};
    case ArctisVariant::Nova5:
    case ArctisVariant::Arctis7Plus:
    case ArctisVariant::Nova7Steps:
    case ArctisVariant::Nova7Percent:
        return {0x00, 0xB0};
    case ArctisVariant::NovaPro:
        return {0x06, 0xB0};
    case ArctisVariant::ProWireless:
        return {static_cast<uint8_t>(step == 0 ? 0x41 : 0x40), 0xAA};
    case ArctisVariant::None:
    default:
        return {};
    }
}

std::vector<uint8_t> BuildArctisRequest(ArctisVariant v, int step, size_t outLen) {
    auto r = ArctisHidapiRequest(v, step);
    if (r.size() < outLen) r.resize(outLen, 0);
    return r;
}

bool DecodeArctisProStatus(Bytes f, bool& online) {
    if (f.empty() || (f[0] != 0x02 && f[0] != 0x04)) return false;
    online = f[0] == 0x04;
    return true;
}

bool DecodeArctis7Link(Bytes f, bool& connected) {
    if (f.size() < 3 || f[0] != 0x06 || f[1] != 0x14) return false;
    connected = f[2] == 0x03;
    return true;
}

FrameDecode DecodeArctisStatus(ArctisVariant v, Bytes f) {
    switch (v) {
    case ArctisVariant::Arctis7: {
        if (f.size() < 3 || f[0] != 0x06 || f[1] != 0x18) return {};
        if (f[2] == 0) return Asleep();  // the transmitter answers 0 while the headset is off
        if (f[2] > 100) return {};
        return Reading(f[2], false);
    }
    case ArctisVariant::Arctis1: {
        if (f.size() < 4 || f[0] != 0x06 || f[1] != 0x12) return {};
        if (f[2] == 0x01) return Asleep();
        if (f[3] > 100) return {};
        return Reading(f[3], false);
    }
    case ArctisVariant::Nova5:
    case ArctisVariant::Arctis7Plus:
    case ArctisVariant::Nova7Steps:
    case ArctisVariant::Nova7Percent: {
        size_t b = 0;
        if (f.size() >= 2 && f[0] == 0x00 && f[1] == 0xB0) b = 1;
        else if (!f.empty() && f[0] == 0xB0) b = 0;
        else return {};
        if (f.size() < b + 5) return {};
        if (v == ArctisVariant::Nova5) {
            if (f[b + 1] == 0x02) return Asleep();
            if (f[b + 3] > 100) return {};
            return Reading(f[b + 3], f[b + 4] == 0x01);
        }
        if (v == ArctisVariant::Arctis7Plus) {
            if (f[b + 1] == 0x01) return Asleep();
            if (f[b + 2] > 4) return {};
            return Reading(f[b + 2] * 25, f[b + 3] == 0x01, BatteryAccuracy::Coarse);
        }
        const uint8_t status = f[b + 3];
        if (status == 0x00) return Asleep();
        const bool charging = status == 0x01 || status == 0x02;
        if (v == ArctisVariant::Nova7Steps) {
            if (f[b + 2] > 4) return {};
            return Reading(f[b + 2] * 25, charging, BatteryAccuracy::Coarse);
        }
        return Reading(std::min<int>(f[b + 2], 100), charging);
    }
    case ArctisVariant::NovaPro: {
        // HeadsetControl checks only the length (>= 16) and reads [6] (level 0..8) and [15] (status).
        if (f.size() < 16) return {};
        const uint8_t status = f[15];
        if (status == 0x01) return Asleep();
        if (status != 0x02 && status != 0x08) return {};
        if (f[6] > 8) return {};
        return Reading(f[6] * 100 / 8, status == 0x02, BatteryAccuracy::Coarse);
    }
    case ArctisVariant::ProWireless: {
        // The battery answer is one byte, raw 0..4 (no charging state in this protocol).
        if (f.empty() || f[0] > 4) return {};
        return Reading(f[0] * 25, false, BatteryAccuracy::Coarse);
    }
    case ArctisVariant::None:
    default:
        return {};
    }
}

// ---- Corsair Void -------------------------------------------------------------------------

std::vector<uint8_t> BuildCorsairVoidRequest(size_t outLen) {
    return PadReport({0xC9, 0x64}, outLen);
}

FrameDecode DecodeCorsairVoid(Bytes f) {
    if (f.size() < 5 || f[0] != 0x64) return {};
    switch (f[4]) {
    case 0:
        return Asleep();
    case 1:
    case 2: {
        const int level = f[2] & 0x7F;  // bit 7: the microphone boom is up
        if (level > 100) return {};
        return Reading(level, false);
    }
    case 4:
    case 5:
        // Charging: the firmware is known to report an inflated level, so only the state is shown.
        return ChargingUnknownLevel();
    default:
        return {};
    }
}

// ---- Corsair Bragi ------------------------------------------------------------------------

std::vector<uint8_t> BuildBragiGet(uint8_t target, uint8_t property, bool unnumberedOutput, size_t outLen) {
    if (unnumberedOutput) return PadReport({0x00, 0x02, target, 0x02, property}, outLen);
    return PadReport({0x02, target, 0x02, property, 0x00}, outLen);
}

BragiReply DecodeBragiReply(Bytes f, uint32_t& value, bool& fromHeadset) {
    size_t b = 0;
    if (f.size() >= 6 && f[0] == 0x01 && f[2] == 0x02) b = 0;
    else if (f.size() >= 7 && f[0] == 0x00 && f[1] == 0x01 && f[3] == 0x02) b = 1;
    else return BragiReply::NotReply;
    fromHeadset = f[b + 1] == 0x01;
    if (f[b + 3] != 0x00) return BragiReply::Failed;
    value = Le16(f, b + 4);
    return BragiReply::Ok;
}

int BragiTenthsToPercent(uint32_t tenths) {
    if (tenths < 10 || tenths > 1000) return -1;
    return static_cast<int>(tenths / 10);
}

bool DecodeBragiEvent(Bytes f, BragiEvent& ev) {
    size_t b = 0;
    if (!f.empty() && f[0] == 0x03) b = 0;
    else if (f.size() >= 2 && f[0] == 0x00 && f[1] == 0x03) b = 1;
    else return false;
    if (f.size() < b + 7) return false;
    if (f[b + 1] != 0x01 || f[b + 2] != 0x01 || f[b + 4] != 0x00) return false;
    if (f[b + 3] == kBragiPropBattery) {
        const int pct = BragiTenthsToPercent(Le16(f, b + 5));
        if (pct < 0) return false;
        ev.percent = pct;
        return true;
    }
    if (f[b + 3] == kBragiPropCharging) {
        if (f[b + 5] > 1) return false;
        ev.chargingKnown = true;
        ev.charging = f[b + 5] == 1;
        return true;
    }
    return false;
}

// ---- HyperX -------------------------------------------------------------------------------

bool DecodeHyperxAlphaReply(Bytes f, uint8_t cmd, uint8_t& value) {
    if (f.size() < 4 || f[0] != 0x21) return false;
    const uint8_t code = f[2];
    const bool match = code == cmd || (cmd == kHyperxAlphaLink && code == 0x24) ||
                       (cmd == kHyperxAlphaBattery && code == 0x25) || (cmd == kHyperxAlphaCharging && code == 0x26);
    if (!match) return false;
    value = f[3];
    return true;
}

bool DecodeHyperxLink(Bytes f, bool& linked) {
    if (f.size() < 3 || f[0] != 0x53 || f[1] != 0x01) return false;
    linked = f[2] != 0;
    return true;
}

FrameDecode DecodeHyperxBattery(Bytes f) {
    if (f.size() < 8 || f[0] != 0x51 || f[1] != 0x02) return {};
    if (f[2] > 100 || f[3] > 2) return {};
    const bool charging = f[3] == 1 || f[3] == 2;
    if (f[2] == 0 && !charging) return Asleep();
    FrameDecode d = Reading(f[2], charging);
    d.battery.full = f[3] == 2;
    d.battery.millivolts = static_cast<int>(Le16(f, 6));
    return d;
}

bool IsHyperxWaking(Bytes f) {
    return !f.empty() && f[0] == 0xFF;
}

bool DecodeHyperxCloudIIReply(Bytes f, uint8_t cmd, uint8_t& value) {
    if (f.size() < 8 || f[0] != 0x06 || f[1] != 0xFF || f[2] != 0xBB || f[3] != cmd) return false;
    value = cmd == kHyperxCloudIIBattery ? f[7] : f[4];
    return true;
}

int HyperxFlightMillivoltsToPercent(int millivolts) {
    return InterpolateDescending(kFlightCurve, std::size(kFlightCurve), millivolts);
}

FrameDecode DecodeHyperxFlight(Bytes f) {
    if (f.size() < 5 || f[0] != 0x21 || f[1] != 0xFF || f[2] != 0x05) return {};
    const int mv = (static_cast<int>(f[3]) << 8) | f[4];
    if (mv < 3000 || mv > 4500) return {};
    if (mv > 4107) {
        FrameDecode d = ChargingUnknownLevel();
        d.battery.millivolts = mv;
        return d;
    }
    FrameDecode d = Reading(HyperxFlightMillivoltsToPercent(mv), false, BatteryAccuracy::Coarse);
    d.battery.millivolts = mv;
    return d;
}

bool DecodeHyperx66(Bytes f, HyperxEvent& ev) {
    if (f.size() < 5 || f[0] != 0x66) return false;
    switch (f[1]) {
    case 0x89:
    case 0x0D:
        if ((f[2] == 0 && f[3] == 0) || f[4] > 100) return false;
        ev.percent = f[4];
        return true;
    case 0x8A:
    case 0x0C:
        ev.chargingKnown = true;
        ev.charging = f[2] == 1;
        return true;
    case 0x82:
    case 0x0B:
        ev.linkKnown = true;
        ev.linked = f[2] != 0;
        return true;
    default:
        return false;
    }
}

// ---- ASUS ROG -----------------------------------------------------------------------------

FrameDecode DecodeAsusMouse(Bytes f, uint8_t reportId, bool steps) {
    if (f.size() < 3 || f[0] != reportId) return {};
    if (f[1] == 0xFF && f[2] == 0xAA) return Asleep();
    if (f.size() < 11 || f[1] != 0x12 || f[2] != 0x07) return {};
    const int raw = f[5];
    const bool charging = f[10] != 0;
    if (raw == 0 && !charging) return Asleep();  // the receiver answers 0 for a sleeping mouse
    if (steps) {
        if (raw > 4) return {};
        return Reading(raw * 25, charging, BatteryAccuracy::Coarse);
    }
    if (raw > 100) return {};
    return Reading(raw, charging);
}

FrameDecode DecodeAsusOmniKeyboard(Bytes f, bool levelAt11) {
    if (f.size() < 3 || f[0] != 0x02) return {};
    if (f[1] == 0xFF && f[2] == 0xAA) return Asleep();
    if (f.size() < 12 || f[1] != 0x12 || f[2] != 0x01) return {};
    const int raw = levelAt11 ? f[11] : f[6];
    const bool charging = f[9] == 1;
    if (raw > 100) return {};
    if (raw == 0 && !charging) return Asleep();
    return Reading(raw, charging);
}

bool DecodeAsusOmniPairs(Bytes f, std::vector<uint16_t>& pids) {
    if (f.size() < 7 || f[0] != 0x01 || f[1] != 0xA0) return false;
    pids.clear();
    for (size_t off = 5; off + 1 < f.size(); off += 4) {
        const uint16_t pid = Le16(f, off);
        if (pid == 0) break;
        pids.push_back(pid);
    }
    return true;
}

const AsusModel* FindAsusModel(uint16_t pid) {
    for (const auto& m : kAsusModels) {
        if (m.pid == pid) return &m;
    }
    return nullptr;
}

const wchar_t* AsusOmniKeyboardName(uint16_t pid) {
    for (const auto& k : kAsusOmniKeyboards) {
        if (k.pid == pid) return k.name;
    }
    return nullptr;
}

// ---- Telink FF1C:0092 ---------------------------------------------------------------------

uint16_t Crc16Modbus(Bytes data) {
    uint16_t crc = 0xFFFF;
    for (uint8_t b : data) {
        crc = static_cast<uint16_t>(crc ^ b);
        for (int i = 0; i < 8; ++i) {
            crc = (crc & 1u) ? static_cast<uint16_t>((crc >> 1) ^ 0xA001u) : static_cast<uint16_t>(crc >> 1);
        }
    }
    return crc;
}

std::vector<uint8_t> BuildFf1cRequest(Ff1cVariant v, uint16_t seq, uint8_t vv, size_t outLen) {
    switch (v) {
    case Ff1cVariant::EVision:
        return PadReport({0x04, static_cast<uint8_t>(seq & 0xFF), static_cast<uint8_t>(seq >> 8), 0x1A, vv}, outLen);
    case Ff1cVariant::Cherry: {
        auto r = PadReport({0x04, 0x00, 0x00, 0x1A, 0x03, 0x00, 0x00, 0x55}, outLen);
        unsigned sum = 0;
        for (size_t i = 3; i < r.size(); ++i) sum += r[i];
        r[1] = static_cast<uint8_t>(sum & 0xFF);
        r[2] = static_cast<uint8_t>((sum >> 8) & 0xFF);
        return r;
    }
    case Ff1cVariant::Wlmouse4k: {
        auto r = PadReport({0x04, 0x00, 0x00, 0x1A}, std::max<size_t>(outLen, 32));
        const uint16_t crc = Crc16Modbus(Bytes(r.data() + 3, 29));
        r[1] = static_cast<uint8_t>(crc & 0xFF);
        r[2] = static_cast<uint8_t>(crc >> 8);
        return r;
    }
    case Ff1cVariant::None:
    default:
        return {};
    }
}

uint8_t EvisionVariantByte(uint16_t vid, uint16_t pid) {
    if (vid == 0x373B && pid == 0x1012) return 0x06;  // ATK / VGN keyboards
    if (vid == 0x320F && pid == 0x226F) return 0x02;  // Redragon mouse
    return 0x00;
}

FrameDecode DecodeFf1cReply(Ff1cVariant v, Bytes f, uint16_t seq) {
    if (f.size() < 10 || f[0] != 0x04 || f[3] != 0x1A) return {};
    const uint8_t level = f[8];
    const uint8_t state = f[9];
    switch (v) {
    case Ff1cVariant::EVision:
        if (f[1] != (seq & 0xFF) || f[2] != (seq >> 8) || f[5] != 0 || f[6] != 0) return {};
        if (level == 0 && state == 0) return {};  // an echo of the request
        if (level > 100 || state > 2) return {};
        return Reading(level, state != 0);
    case Ff1cVariant::Cherry:
        if (level > 100 || (level == 0 && state == 0)) return {};
        return Reading(level, state != 0);
    case Ff1cVariant::Wlmouse4k:
        if (level == 0 || level > 100) return {};
        return Reading(level, state == 1);
    case Ff1cVariant::None:
    default:
        return {};
    }
}

// ---- Machenike ----------------------------------------------------------------------------

std::vector<uint8_t> BuildMachenikeRequest(size_t featLen) {
    return PadReport({0x51, 0x06}, featLen);
}

FrameDecode DecodeMachenike(Bytes f) {
    if (f.size() < 13 || f[0] != 0x51 || f[1] != 0x06) return {};
    if (f[4] != 0x8A || f[5] != 0x24 || f[6] != 0x4E || f[7] != 0xFF) return {};
    const int mode = f[10] & 0x07;
    const bool linked = (f[10] & 0x08) != 0;
    if (mode == 1 && !linked) return Asleep();
    if (f[11] > 100) return {};
    FrameDecode d = Reading(f[11], f[12] == 1);
    d.battery.transport = mode == 0 ? LinkTransport::Cable : LinkTransport::Receiver;
    return d;
}

// ---- ROYUAN -------------------------------------------------------------------------------

std::vector<uint8_t> BuildRoyuanStatusRequest(size_t featLen) {
    auto r = PadReport({0x00, 0xF7}, std::max<size_t>(featLen, 9));
    unsigned sum = 0;
    for (size_t i = 1; i <= 7; ++i) sum += r[i];
    r[8] = static_cast<uint8_t>(0xFF - (sum & 0xFF));
    return r;
}

FrameDecode DecodeRoyuanStatus(Bytes f) {
    if (f.size() < 7) return {};
    if ((f[2] | f[3] | f[4] | f[5] | f[6]) == 0) return {};  // empty answer: ask again
    if (f[2] == 0) return Asleep();
    if (f[2] > 100) return {};
    return Reading(f[2], false);
}

// ---- SinoWealth (Glorious, WLmouse) -------------------------------------------------------

std::vector<uint8_t> BuildSinowealthQuery(size_t featLen) {
    return PadReport({0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x83}, featLen);
}

SinoState DecodeGloriousReply(Bytes f, FrameDecode& out) {
    out = {};
    if (f.size() < 9 || f[6] != 0x83 || f[4] != 0x02 || (f[1] & 0xF0) != 0xA0) return SinoState::Ignore;
    if (f[1] == 0xA1 || f[1] == 0xA2) {
        if (f[8] > 100) return SinoState::Ignore;
        out = Reading(std::max<int>(f[8], 1), f[7] == 0x01);
        return SinoState::Awake;
    }
    if (f[1] == 0xA0) return SinoState::Waking;
    out = Asleep();
    return SinoState::Asleep;
}

FrameDecode DecodeWlmouseReply(Bytes f) {
    for (size_t i = 5; i + 2 < f.size(); ++i) {
        if (f[i] != 0x83 || f[i - 1] != 0x00 || f[i - 2] != 0x02) continue;
        if (f[i - 5] != 0xA1 && f[i - 5] != 0xA2) continue;
        if (f[i + 2] > 100) return {};
        return Reading(std::max<int>(f[i + 2], 1), f[i + 1] == 0x01);
    }
    return {};
}

FrameDecode DecodeGloriousI2(Bytes f) {
    if (f.size() < 3 || f[0] != 0x06 || f[1] != 0xFB || f[2] > 100) return {};
    if (f[2] == 0) return Asleep();
    return Reading(f[2], false);
}

uint16_t GloriousMergePid(uint16_t pid, bool& cable) {
    // Cable -> receiver pairs agreed by both driver sources (Model O, D, O-, D-, Series One PRO).
    static constexpr uint16_t kPairs[][2] = {
        {0x2011, 0x2022}, {0x2012, 0x2023}, {0x2013, 0x2024}, {0x2014, 0x2025}, {0x2018, 0x2031}};
    cable = false;
    for (const auto& p : kPairs) {
        if (p[0] == pid) {
            cable = true;
            return p[1];
        }
        if (p[1] == pid) return p[1];
    }
    return 0;
}

uint16_t WlmouseMergePid(uint16_t pid, bool& cable) {
    static constexpr uint16_t kCables[] = {0xA886, 0xA869, 0xA861, 0xA871, 0xA879, 0xA884, 0xA888};
    cable = std::find(std::begin(kCables), std::end(kCables), pid) != std::end(kCables);
    return cable ? static_cast<uint16_t>(pid - 1) : pid;
}

} // namespace tamado::wireless
