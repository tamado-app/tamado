#include "battery/TwsProtocols.h"

#include <algorithm>
#include <cwctype>

#include "app/I18n.h"
#include "battery/AppleProximity.h"

namespace tamado {

namespace {

std::wstring LowerAscii(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return out;
}

bool ContainsAny(const std::wstring& low, std::initializer_list<const wchar_t*> needles) {
    for (const wchar_t* n : needles) {
        if (low.find(n) != std::wstring::npos) return true;
    }
    return false;
}

uint16_t ReadLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint16_t ReadBe16(const uint8_t* p) {
    return (static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]);
}

uint32_t ReadBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

int DecodeSignedPercentByte(uint8_t raw, bool& outCharging) {
    outCharging = (raw & 0x80u) != 0;
    const uint8_t val = static_cast<uint8_t>(raw & 0x7Fu);
    if (val > 100u) return -1; // 0x7F = unknown / unavailable
    return static_cast<int>(val);
}

int ScaleSoundcoreLevel(uint8_t raw) {
    if (raw == 0xFFu || raw > 100u) return -1;
    if (raw <= 5u) return static_cast<int>(raw) * 20;
    if (raw <= 10u) return static_cast<int>(raw) * 10;
    return static_cast<int>(raw);
}

bool ContainsUuid(std::span<const TwsUuid> services, const TwsUuid& target) {
    return std::find(services.begin(), services.end(), target) != services.end();
}

} // namespace

bool TwsUuid::IsNull() const {
    if (data1 != 0 || data2 != 0 || data3 != 0) return false;
    for (uint8_t b : data4) {
        if (b != 0) return false;
    }
    return true;
}

bool IsForbiddenRfcommUuid(const TwsUuid& uuid) {
    return uuid == tws_uuid::kHfp || uuid == tws_uuid::kHsp || uuid == tws_uuid::kHspAg;
}

bool IsSoundcoreRfcommUuid(const TwsUuid& uuid) {
    // Anker Soundcore RFCOMM services follow 0cf12d31-fac3-4553-bd80-d6832e7xxxxx (model suffix in last 20 bits).
    return uuid.data1 == 0x0cf12d31u &&
           uuid.data2 == 0xfac3u &&
           uuid.data3 == 0x4553u &&
           uuid.data4[0] == 0xbdu &&
           uuid.data4[1] == 0x80u &&
           uuid.data4[2] == 0xd6u &&
           uuid.data4[3] == 0x83u &&
           uuid.data4[4] == 0x2eu &&
           (uuid.data4[5] & 0xF0u) == 0x70u;
}

bool IsSamsungBudsName(const std::wstring& name) {
    const std::wstring low = LowerAscii(name);
    if (ContainsAny(low, {L"freebuds", L"pixel", L"oneplus", L"realme", L"oppo", L"redmi", L"xiaomi",
                          L"nothing", L"cmf", L"linkbuds", L"sony", L"jbl", L"huawei", L"honor", L"soundcore"})) {
        return false;
    }
    return ContainsAny(low, {L"galaxy buds", L"samsung", L"sm-r17", L"sm-r18", L"sm-r19"});
}

bool IsHuaweiFreeBudsName(const std::wstring& name) {
    const std::wstring low = LowerAscii(name);
    return ContainsAny(low, {L"freebuds", L"freeclip", L"freelace", L"huawei", L"honor earbuds", L"earbuds x"});
}

bool IsSonyTwsName(const std::wstring& name) {
    const std::wstring low = LowerAscii(name);
    return ContainsAny(low, {L"wf-", L"linkbuds", L"inzone buds"});
}

const wchar_t* TwsProtocolLabel(TwsProtocolFamily family) {
    switch (family) {
    case TwsProtocolFamily::GoogleFastPair:    return L"Fast Pair";
    case TwsProtocolFamily::SamsungGalaxyBuds: return L"Samsung Buds";
    case TwsProtocolFamily::OppoOnePlusRealme: return L"OPPO/OnePlus/Realme";
    case TwsProtocolFamily::HuaweiFreeBuds:    return L"Huawei FreeBuds";
    case TwsProtocolFamily::NothingCmf:        return L"Nothing/CMF";
    case TwsProtocolFamily::AnkerSoundcore:    return L"Anker Soundcore";
    case TwsProtocolFamily::SonyMdrV1:         return L"Sony MDR v1";
    case TwsProtocolFamily::SonyMdrV2:         return L"Sony MDR v2";
    case TwsProtocolFamily::Unknown:
    default:                                   return L"Unknown";
    }
}

std::vector<TwsRfcommCandidate> SelectTwsCandidates(
    const std::wstring& deviceName,
    std::span<const TwsUuid> installedServices) {
    std::vector<TwsRfcommCandidate> out;
    // Apple / Beats are handled via passive BLE advertisements in AppleBleAdapter.
    if (AppleFamilyFromName(deviceName) != AppleAudioFamily::Unknown) {
        return out;
    }

    const bool hasFastPair = ContainsUuid(installedServices, tws_uuid::kFastPair);
    const bool hasSamsung  = ContainsUuid(installedServices, tws_uuid::kSamsung);
    const bool hasOppo     = ContainsUuid(installedServices, tws_uuid::kOppo);
    const bool hasNothing  = ContainsUuid(installedServices, tws_uuid::kNothing);
    const bool hasSonyV2   = ContainsUuid(installedServices, tws_uuid::kSonyMdrV2);
    const bool hasSonyV1   = ContainsUuid(installedServices, tws_uuid::kSonyMdrV1);
    const bool hasSpp      = ContainsUuid(installedServices, tws_uuid::kSpp);

    TwsUuid soundcoreUuid{};
    for (const auto& u : installedServices) {
        if (IsForbiddenRfcommUuid(u)) continue;
        if (IsSoundcoreRfcommUuid(u)) {
            soundcoreUuid = u;
            break;
        }
    }

    // Dedicated Wave 1 protocols first.
    if (hasSamsung) {
        out.push_back({TwsProtocolFamily::SamsungGalaxyBuds, tws_uuid::kSamsung, 0});
    } else if (hasSpp && IsSamsungBudsName(deviceName)) {
        out.push_back({TwsProtocolFamily::SamsungGalaxyBuds, tws_uuid::kSpp, 0});
    }

    if (hasOppo) {
        out.push_back({TwsProtocolFamily::OppoOnePlusRealme, tws_uuid::kOppo, 0});
    }

    // Nothing & Sony have dedicated RFCOMM endpoints that are more reliable than Fast Pair on those brands
    // (Nothing's Fast Pair often sends only Model ID; Sony WH ignores Fast Pair battery).
    if (hasNothing) {
        out.push_back({TwsProtocolFamily::NothingCmf, tws_uuid::kNothing, 0});
    }
    if (hasSonyV2) {
        out.push_back({TwsProtocolFamily::SonyMdrV2, tws_uuid::kSonyMdrV2, 0});
    }
    if (hasSonyV1) {
        out.push_back({TwsProtocolFamily::SonyMdrV1, tws_uuid::kSonyMdrV1, 0});
    }

    // Google Fast Pair RFCOMM: zero-write passive push; runs before Soundcore's active protocol
    // (modern Soundcore TWS report L/R/Case via Fast Pair without writing) and as fallback for OPPO/Nothing/Sony.
    if (hasFastPair) {
        out.push_back({TwsProtocolFamily::GoogleFastPair, tws_uuid::kFastPair, 0});
    }

    if (!soundcoreUuid.IsNull()) {
        out.push_back({TwsProtocolFamily::AnkerSoundcore, soundcoreUuid, 0});
    }

    // Huawei FreeBuds: strictly name-gated on SPP (channels 1, then 16, then SDP SPP fallback).
    if (hasSpp && IsHuaweiFreeBudsName(deviceName)) {
        out.push_back({TwsProtocolFamily::HuaweiFreeBuds, TwsUuid{}, 1});
        out.push_back({TwsProtocolFamily::HuaweiFreeBuds, TwsUuid{}, 16});
        out.push_back({TwsProtocolFamily::HuaweiFreeBuds, tws_uuid::kSpp, 0});
    }

    return out;
}

int TwsMainPercent(const TwsBatteryStatus& s) {
    if (s.singleUnit) return s.single;
    if (s.left >= 0 && s.right >= 0) return std::min(s.left, s.right);
    if (s.left >= 0) return s.left;
    if (s.right >= 0) return s.right;
    return s.single;
}

bool TwsIsCharging(const TwsBatteryStatus& s) {
    if (!s.hasChargingFlag) return false;
    if (s.singleUnit) return s.singleCharging;
    if (s.left >= 0 || s.right >= 0) {
        const bool l = s.left < 0 || s.leftCharging;
        const bool r = s.right < 0 || s.rightCharging;
        return l && r;
    }
    return s.singleCharging;
}

std::wstring FormatTwsParts(const TwsBatteryStatus& s) {
    if (s.singleUnit) return {};
    std::wstring out;
    auto add = [&](const std::wstring& label, int pct) {
        if (pct < 0) return;
        if (!out.empty()) out += L" · ";
        out += label;
        out += L" ";
        out += std::to_wstring(pct);
    };
    add(Tr("battery.part.left"), s.left);
    add(Tr("battery.part.right"), s.right);
    add(Tr("battery.part.case"), s.casePercent);
    return out;
}

std::vector<BatteryPart> BuildTwsPartList(const TwsBatteryStatus& s) {
    std::vector<BatteryPart> list;
    if (s.singleUnit) return list;
    if (s.left >= 0) {
        list.push_back({Tr("battery.part.left"), std::clamp(s.left, 0, 100), s.hasChargingFlag && s.leftCharging});
    }
    if (s.right >= 0) {
        list.push_back({Tr("battery.part.right"), std::clamp(s.right, 0, 100), s.hasChargingFlag && s.rightCharging});
    }
    if (s.casePercent >= 0) {
        list.push_back({Tr("battery.part.case"), std::clamp(s.casePercent, 0, 100), s.hasChargingFlag && s.caseCharging});
    }
    return list;
}

uint16_t TwsCrc16Xmodem(std::span<const uint8_t> data) {
    uint16_t crc = 0x0000u;
    for (uint8_t b : data) {
        crc ^= static_cast<uint16_t>(b) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            if ((crc & 0x8000u) != 0) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021u);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

uint16_t TwsCrc16Modbus(std::span<const uint8_t> data) {
    uint16_t crc = 0xFFFFu;
    for (uint8_t b : data) {
        crc ^= static_cast<uint16_t>(b);
        for (int bit = 0; bit < 8; ++bit) {
            if ((crc & 0x0001u) != 0) {
                crc = static_cast<uint16_t>((crc >> 1) ^ 0xA001u);
            } else {
                crc = static_cast<uint16_t>(crc >> 1);
            }
        }
    }
    return crc;
}

// -----------------------------------------------------------------------------
// 1. Google Fast Pair RFCOMM Message Stream (df21fe2c-2515-4fdb-8886-f12c4d67927c)
//    Frame: [Group:1][Code:1][Len:2BE][Payload:Len]
//    BatteryUpdated: Group=0x03, Code=0x03, Len=3 ([L, R, Case]) or Len=1 ([Overall]).
// -----------------------------------------------------------------------------
bool DecodeFastPairBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out) {
    bool found = false;
    size_t pos = 0;
    while (pos + 4 <= stream.size()) {
        const uint8_t group = stream[pos];
        const uint8_t code = stream[pos + 1];
        const uint16_t len = ReadBe16(stream.data() + pos + 2);
        // Fast Pair Message Stream groups are 0x01..0x07 (Bluetooth, CompanionApp, DeviceInfo,
        // DeviceAction, Sass, Wear, Ack = 0xFF). Anything else or absurd length: advance 1 byte.
        const bool knownGroup = (group >= 0x01u && group <= 0x07u) || group == 0xFFu;
        if (!knownGroup || len > 512u || pos + 4u + len > stream.size()) {
            ++pos;
            continue;
        }
        const uint8_t* payload = stream.data() + pos + 4;
        if (group == 0x03u && code == 0x03u) {
            if (len == 3u) {
                TwsBatteryStatus s{};
                s.left = DecodeSignedPercentByte(payload[0], s.leftCharging);
                s.right = DecodeSignedPercentByte(payload[1], s.rightCharging);
                s.casePercent = DecodeSignedPercentByte(payload[2], s.caseCharging);
                s.hasChargingFlag = true;
                if (s.HasAnyLevel()) {
                    out = s;
                    found = true;
                }
            } else if (len == 1u) {
                TwsBatteryStatus s{};
                s.singleUnit = true;
                s.single = DecodeSignedPercentByte(payload[0], s.singleCharging);
                s.hasChargingFlag = true;
                if (s.single >= 0) {
                    out = s;
                    found = true;
                }
            }
        }
        pos += 4u + len;
    }
    return found;
}

// -----------------------------------------------------------------------------
// 2. Samsung Galaxy Buds RFCOMM (2e73a4ad / SPP)
//    Frame: 0xFD | Header(2B LE) | MsgId(1B) | Payload(N) | CRC16-XMODEM(2B LE) | 0xDD
//    Header & 0x03FF = 1 (MsgId) + N (Payload) + 2 (CRC).
//    0x60 (STATUS_UPDATED):          p[1]=L, p[2]=R, p[5]=placement, p[6]=Case
//    0x61 (EXTENDED_STATUS_UPDATED): p[2]=L, p[3]=R, p[4]=coupled, p[5]=primary, p[6]=placement, p[7]=Case
// -----------------------------------------------------------------------------
bool DecodeSamsungBudsStream(std::span<const uint8_t> stream, TwsBatteryStatus& out) {
    bool found = false;
    for (size_t i = 0; i + 7 <= stream.size();) {
        if (stream[i] != 0xFDu) {
            ++i;
            continue;
        }
        const uint16_t header = ReadLe16(stream.data() + i + 1);
        const uint16_t bodyLen = static_cast<uint16_t>(header & 0x03FFu);
        if (bodyLen < 3u || i + 4u + bodyLen > stream.size()) {
            ++i;
            continue;
        }
        if (stream[i + 3u + bodyLen] != 0xDDu) {
            ++i;
            continue;
        }
        const size_t dataLen = static_cast<size_t>(bodyLen) - 2u; // MsgId + Payload
        const uint16_t expectedCrc = ReadLe16(stream.data() + i + 3u + dataLen);
        const uint16_t actualCrc = TwsCrc16Xmodem(stream.subspan(i + 3u, dataLen));
        if (actualCrc != expectedCrc) {
            ++i;
            continue;
        }

        const uint8_t msgId = stream[i + 3u];
        const uint8_t* p = stream.data() + i + 4u;
        const size_t payloadLen = dataLen - 1u;

        int rawL = -1;
        int rawR = -1;
        int rawCase = -1;
        if (msgId == 0x60u && payloadLen >= 7u) {
            rawL = p[1];
            rawR = p[2];
            rawCase = p[6];
        } else if (msgId == 0x61u && payloadLen >= 8u) {
            rawL = p[2];
            rawR = p[3];
            rawCase = p[7];
        }

        if (rawL >= 0) {
            TwsBatteryStatus s{};
            // Samsung reports 0 for a disconnected earbud or an unreadable/closed case, and >100 is invalid.
            s.left = (rawL >= 1 && rawL <= 100) ? rawL : -1;
            s.right = (rawR >= 1 && rawR <= 100) ? rawR : -1;
            s.casePercent = (rawCase >= 1 && rawCase <= 100) ? rawCase : -1;
            // Conservative: charging flags vary across Buds firmware revisions; keep hasChargingFlag = false.
            if (s.left >= 0 || s.right >= 0) {
                out = s;
                found = true;
            }
        }
        i += 4u + bodyLen;
    }
    return found;
}

// -----------------------------------------------------------------------------
// 3. OPPO / OnePlus / Realme (0000079a-d102-11e1-9b23-00025b00a5a5)
//    Frame (LE): AA | TotalLen(1B) | 00 00 | Cmd(2B LE) | Seq(1B) | PayloadLen(2B LE) | Payload
//    TotalLen == 7 + PayloadLen. Frame size == 2 + TotalLen.
//    Query 0x0106 -> Response 0x8106 / Push 0x0204: [Component(1=L, 2=R, 3=Case), Raw(bit7=chg, bits0..6=pct)]
// -----------------------------------------------------------------------------
std::vector<uint8_t> BuildOppoBatteryQuery(uint8_t seq) {
    return {0xAAu, 0x07u, 0x00u, 0x00u, 0x06u, 0x01u, seq, 0x00u, 0x00u};
}

bool DecodeOppoBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out) {
    bool found = false;
    for (size_t i = 0; i + 9 <= stream.size();) {
        if (stream[i] != 0xAAu || stream[i + 2u] != 0x00u || stream[i + 3u] != 0x00u) {
            ++i;
            continue;
        }
        const uint8_t totalLen = stream[i + 1u];
        if (totalLen < 7u) {
            ++i;
            continue;
        }
        const size_t frameSize = 2u + static_cast<size_t>(totalLen);
        if (i + frameSize > stream.size()) {
            ++i;
            continue;
        }
        const uint16_t cmd = ReadLe16(stream.data() + i + 4u);
        const uint16_t payloadLen = ReadLe16(stream.data() + i + 7u);
        if (static_cast<uint16_t>(totalLen) != static_cast<uint16_t>(7u + payloadLen)) {
            ++i;
            continue;
        }

        const uint8_t* p = stream.data() + i + 9u;
        if ((cmd == 0x8106u || cmd == 0x0204u) && payloadLen >= 2u) {
            size_t offset = 0;
            size_t count = 0;
            if (cmd == 0x0204u) {
                if (payloadLen >= 4u && p[0] == 0x01u) {
                    offset = 2u;
                    count = std::min<size_t>(p[1], (payloadLen - 2u) / 2u);
                }
            } else {
                // 0x8106: direct [comp, raw] pairs, or [count, comp, raw...], or [0x01, count, comp, raw...].
                if (payloadLen >= 4u && p[0] == 0x01u && static_cast<size_t>(p[1]) * 2u + 2u == payloadLen &&
                    p[1] >= 1u && p[1] <= 3u) {
                    offset = 2u;
                    count = p[1];
                } else if (payloadLen >= 3u && (payloadLen % 2u == 1u) &&
                           static_cast<size_t>(p[0]) * 2u + 1u == payloadLen && p[0] >= 1u && p[0] <= 3u) {
                    offset = 1u;
                    count = p[0];
                } else if (payloadLen % 2u == 0u) {
                    offset = 0u;
                    count = payloadLen / 2u;
                }
            }

            if (count > 0) {
                TwsBatteryStatus s{};
                s.hasChargingFlag = true;
                for (size_t k = 0; k < count; ++k) {
                    const uint8_t comp = p[offset + k * 2u];
                    const uint8_t raw = p[offset + k * 2u + 1u];
                    bool chg = false;
                    const int pct = DecodeSignedPercentByte(raw, chg);
                    if (pct < 0) continue;
                    if (comp == 1u) {
                        s.left = pct;
                        s.leftCharging = chg;
                    } else if (comp == 2u) {
                        s.right = pct;
                        s.rightCharging = chg;
                    } else if (comp == 3u) {
                        s.casePercent = pct;
                        s.caseCharging = chg;
                    }
                }
                if (s.HasAnyLevel()) {
                    out = s;
                    found = true;
                }
            }
        }
        i += frameSize;
    }
    return found;
}

// -----------------------------------------------------------------------------
// 4. Huawei FreeBuds (0x5A SPP, channels 1 / 16)
//    Frame (BE): 5A | Len(2B BE) | 00 | Service(1B) | Cmd(1B) | TLVs... | CRC16-XMODEM(2B BE)
//    Len = 1 (00) + 2 (Service+Cmd) + TLV bytes. CRC covers bytes [0 .. 3+Len).
//    Query/Resp 0x0108, Push 0x0127: TLV 0x01 (overall), 0x02 ([L, R, Case]), 0x03 (charging flags).
// -----------------------------------------------------------------------------
std::vector<uint8_t> BuildHuaweiBatteryQuery(bool withEmptyTags) {
    std::vector<uint8_t> frame;
    if (withEmptyTags) {
        frame = {0x5Au, 0x00u, 0x09u, 0x00u, 0x01u, 0x08u, 0x01u, 0x00u, 0x02u, 0x00u, 0x03u, 0x00u};
    } else {
        frame = {0x5Au, 0x00u, 0x03u, 0x00u, 0x01u, 0x08u};
    }
    const uint16_t crc = TwsCrc16Xmodem(frame);
    frame.push_back(static_cast<uint8_t>((crc >> 8) & 0xFFu));
    frame.push_back(static_cast<uint8_t>(crc & 0xFFu));
    return frame;
}

bool DecodeHuaweiBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out) {
    bool found = false;
    for (size_t i = 0; i + 8 <= stream.size();) {
        if (stream[i] != 0x5Au || stream[i + 3u] != 0x00u) {
            ++i;
            continue;
        }
        const uint16_t len = ReadBe16(stream.data() + i + 1u);
        if (len < 3u || len > 512u) {
            ++i;
            continue;
        }
        const size_t frameSize = 3u + static_cast<size_t>(len) + 2u; // 5A + Len(2) + Body(len) + CRC(2)
        if (i + frameSize > stream.size()) {
            ++i;
            continue;
        }
        const uint16_t expectedCrc = ReadBe16(stream.data() + i + 3u + len);
        const uint16_t actualCrc = TwsCrc16Xmodem(stream.subspan(i, 3u + len));
        if (actualCrc != expectedCrc) {
            ++i;
            continue;
        }

        const uint8_t service = stream[i + 4u];
        const uint8_t cmd = stream[i + 5u];
        if (service == 0x01u && (cmd == 0x08u || cmd == 0x27u)) {
            TwsBatteryStatus s{};
            const size_t tlvStart = i + 6u;
            const size_t tlvEnd = i + 3u + len;
            size_t t = tlvStart;
            bool hasTag2 = false;
            while (t + 2u <= tlvEnd) {
                const uint8_t tag = stream[t];
                const uint8_t tlen = stream[t + 1u];
                t += 2u;
                if (t + tlen > tlvEnd) break;
                const uint8_t* val = stream.data() + t;
                if (tag == 0x01u && tlen >= 1u) {
                    if (val[0] >= 1u && val[0] <= 100u) {
                        s.single = val[0];
                    }
                } else if (tag == 0x02u && tlen >= 3u) {
                    hasTag2 = true;
                    s.left = (val[0] >= 1u && val[0] <= 100u) ? static_cast<int>(val[0]) : -1;
                    s.right = (val[1] >= 1u && val[1] <= 100u) ? static_cast<int>(val[1]) : -1;
                    s.casePercent = (val[2] >= 1u && val[2] <= 100u) ? static_cast<int>(val[2]) : -1;
                } else if (tag == 0x03u && tlen >= 1u) {
                    // Huawei Type 03 varies across firmwares: accept only clean 0/1 flags.
                    bool validFlags = true;
                    const size_t n = std::min<size_t>(tlen, 3u);
                    for (size_t k = 0; k < n; ++k) {
                        if (val[k] > 1u) validFlags = false;
                    }
                    if (validFlags) {
                        s.hasChargingFlag = true;
                        if (tlen >= 3u) {
                            s.leftCharging = (val[0] == 1u);
                            s.rightCharging = (val[1] == 1u);
                            s.caseCharging = (val[2] == 1u);
                            s.singleCharging = s.leftCharging || s.rightCharging;
                        } else {
                            s.singleCharging = (val[0] == 1u);
                            s.leftCharging = s.singleCharging;
                            s.rightCharging = s.singleCharging;
                        }
                    }
                }
                t += tlen;
            }
            if (!hasTag2 && s.single >= 0) {
                s.singleUnit = true;
            }
            if (s.HasAnyLevel()) {
                out = s;
                found = true;
            }
        }
        i += frameSize;
    }
    return found;
}

// -----------------------------------------------------------------------------
// 5. Nothing Ear / CMF Buds (NT Link aeac4a03-dff5-498f-843a-34487cf133eb)
//    Frame: 55 60 01 | Cmd(2B LE) | Len(1B) | 00 | Seq(1B) | Payload(Len) | CRC16-MODBUS(2B LE)
//    Query 0xC007 -> Resp 0x4007 / 0xC007 / Push 0xE001: [Count, (DevId, Raw)...]
//    DevId: 0x01=Single, 0x02=Left, 0x03=Right, 0x04=Case; Raw: bit7=chg, bits0..6=pct.
// -----------------------------------------------------------------------------
std::vector<uint8_t> BuildNothingBatteryQuery(uint8_t seq) {
    std::vector<uint8_t> frame = {0x55u, 0x60u, 0x01u, 0x07u, 0xC0u, 0x00u, 0x00u, seq};
    const uint16_t crc = TwsCrc16Modbus(frame);
    frame.push_back(static_cast<uint8_t>(crc & 0xFFu));
    frame.push_back(static_cast<uint8_t>((crc >> 8) & 0xFFu));
    return frame;
}

bool DecodeNothingBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out) {
    bool found = false;
    for (size_t i = 0; i + 10 <= stream.size();) {
        if (stream[i] != 0x55u || stream[i + 1u] != 0x60u || stream[i + 2u] != 0x01u) {
            ++i;
            continue;
        }
        const uint16_t cmd = ReadLe16(stream.data() + i + 3u);
        const uint8_t len = stream[i + 5u];
        const size_t frameSize = 8u + static_cast<size_t>(len) + 2u;
        if (i + frameSize > stream.size()) {
            ++i;
            continue;
        }
        const uint16_t expectedCrc = ReadLe16(stream.data() + i + 8u + len);
        const uint16_t actualCrc = TwsCrc16Modbus(stream.subspan(i, 8u + len));
        if (actualCrc != expectedCrc) {
            ++i;
            continue;
        }

        if ((cmd == 0x4007u || cmd == 0xC007u || cmd == 0xE001u) && len >= 3u) {
            const uint8_t* p = stream.data() + i + 8u;
            const size_t count = std::min<size_t>(p[0], (static_cast<size_t>(len) - 1u) / 2u);
            TwsBatteryStatus s{};
            s.hasChargingFlag = true;
            for (size_t k = 0; k < count; ++k) {
                const uint8_t devId = p[1u + k * 2u];
                const uint8_t raw = p[1u + k * 2u + 1u];
                bool chg = false;
                const int pct = DecodeSignedPercentByte(raw, chg);
                if (pct < 0) continue;
                if (devId == 0x01u) {
                    s.singleUnit = true;
                    s.single = pct;
                    s.singleCharging = chg;
                } else if (devId == 0x02u) {
                    s.left = pct;
                    s.leftCharging = chg;
                } else if (devId == 0x03u) {
                    s.right = pct;
                    s.rightCharging = chg;
                } else if (devId == 0x04u) {
                    s.casePercent = pct;
                    s.caseCharging = chg;
                }
            }
            if (s.HasAnyLevel()) {
                out = s;
                found = true;
            }
        }
        i += frameSize;
    }
    return found;
}

// -----------------------------------------------------------------------------
// 6. Anker Soundcore (0cf12d31-fac3-4553-bd80-d6832e7XXXXX, OpenSCQ30)
//    Outbound: 08 EE 00 00 00 | Group | Cmd | TotalLen(2B LE) | Payload | Sum8
//    Inbound:  09 FF 00 00 01 | Group | Cmd | TotalLen(2B LE) | Payload | Sum8
// -----------------------------------------------------------------------------
std::vector<uint8_t> BuildSoundcoreStateQuery() {
    std::vector<uint8_t> frame = {0x08u, 0xEEu, 0x00u, 0x00u, 0x00u, 0x01u, 0x01u, 0x0Au, 0x00u};
    uint8_t sum = 0;
    for (uint8_t b : frame) sum = static_cast<uint8_t>(sum + b);
    frame.push_back(sum);
    return frame;
}

bool DecodeSoundcoreBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out) {
    bool found = false;
    TwsBatteryStatus acc{};
    bool haveLevel = false;

    for (size_t i = 0; i + 10 <= stream.size();) {
        if (stream[i] != 0x09u || stream[i + 1u] != 0xFFu ||
            stream[i + 2u] != 0x00u || stream[i + 3u] != 0x00u || stream[i + 4u] != 0x01u) {
            ++i;
            continue;
        }
        const uint8_t group = stream[i + 5u];
        const uint8_t cmd = stream[i + 6u];
        const uint16_t totalLen = ReadLe16(stream.data() + i + 7u);
        if (totalLen < 10u || totalLen > 512u || i + totalLen > stream.size()) {
            ++i;
            continue;
        }
        uint8_t sum = 0;
        for (size_t k = 0; k + 1u < totalLen; ++k) {
            sum = static_cast<uint8_t>(sum + stream[i + k]);
        }
        if (sum != stream[i + totalLen - 1u]) {
            ++i;
            continue;
        }

        const uint8_t* p = stream.data() + i + 9u;
        const size_t payloadLen = static_cast<size_t>(totalLen) - 10u;

        if (group == 0x01u && cmd == 0x03u && payloadLen >= 1u) {
            // Battery Level Update: 1 byte = single, >=2 bytes = dual [L, R] (+ optional Case).
            if (payloadLen == 1u) {
                const int pct = ScaleSoundcoreLevel(p[0]);
                if (pct >= 0) {
                    acc.singleUnit = true;
                    acc.single = pct;
                    haveLevel = true;
                }
            } else {
                const int l = ScaleSoundcoreLevel(p[0]);
                const int r = ScaleSoundcoreLevel(p[1]);
                const int c = (payloadLen >= 3u) ? ScaleSoundcoreLevel(p[2]) : -1;
                if (l >= 0 || r >= 0 || c >= 0) {
                    acc.singleUnit = false;
                    acc.left = l;
                    acc.right = r;
                    if (c >= 0) acc.casePercent = c;
                    haveLevel = true;
                }
            }
        } else if (group == 0x01u && cmd == 0x04u && payloadLen >= 1u) {
            // Battery Charging Update: 1 byte = single, >=2 bytes = [L, R] (+ optional Case).
            if (payloadLen == 1u && p[0] <= 1u) {
                acc.hasChargingFlag = true;
                acc.singleCharging = (p[0] == 1u);
            } else if (payloadLen >= 2u && p[0] <= 1u && p[1] <= 1u) {
                acc.hasChargingFlag = true;
                acc.leftCharging = (p[0] == 1u);
                acc.rightCharging = (p[1] == 1u);
                if (payloadLen >= 3u && p[2] <= 1u) acc.caseCharging = (p[2] == 1u);
            }
        } else if (group == 0x01u && cmd == 0x01u && payloadLen >= 2u) {
            // State Update:
            //   TWS (Space A40 / Liberty / Life P3): [host(0/1), twsStatus(0/1), L_lvl, R_lvl, L_chg, R_chg, ...]
            //   Single (Life Q30 / Space Q45):       [lvl(0..5 or 0..10), chg(0/1), ...]
            if (payloadLen >= 6u && p[0] <= 1u && p[1] <= 1u &&
                (p[2] <= 10u || p[2] == 0xFFu) && (p[3] <= 10u || p[3] == 0xFFu) &&
                p[4] <= 1u && p[5] <= 1u && (p[2] != 0xFFu || p[3] != 0xFFu)) {
                const int l = ScaleSoundcoreLevel(p[2]);
                const int r = ScaleSoundcoreLevel(p[3]);
                if (l >= 0 || r >= 0) {
                    acc.singleUnit = false;
                    acc.left = l;
                    acc.right = r;
                    acc.leftCharging = (p[4] == 1u);
                    acc.rightCharging = (p[5] == 1u);
                    acc.hasChargingFlag = true;
                    haveLevel = true;
                }
            } else if (p[0] <= 10u && p[1] <= 1u) {
                const int lvl = ScaleSoundcoreLevel(p[0]);
                if (lvl >= 0) {
                    acc.singleUnit = true;
                    acc.single = lvl;
                    acc.singleCharging = (p[1] == 1u);
                    acc.hasChargingFlag = true;
                    haveLevel = true;
                }
            }
        }

        if (haveLevel && acc.HasAnyLevel()) {
            out = acc;
            found = true;
        }
        i += totalLen;
    }
    return found;
}

// -----------------------------------------------------------------------------
// 7. Sony MDR v1/v2 (96cc203e / 956c7b26)
//    Frame: 0x3E | ESCAPE( [DataType:1][Seq:1][Len:4BE][Payload:Len][Sum8:1] ) | 0x3C
//    Escape: 0x3C -> 3D 2C, 0x3D -> 3D 2D, 0x3E -> 3D 2E (b & 0xEF).
// -----------------------------------------------------------------------------
std::vector<uint8_t> BuildSonyMdrFrame(uint8_t dataType, uint8_t seq, std::span<const uint8_t> payload) {
    std::vector<uint8_t> raw;
    raw.reserve(7u + payload.size());
    raw.push_back(dataType);
    raw.push_back(seq);
    const uint32_t len = static_cast<uint32_t>(payload.size());
    raw.push_back(static_cast<uint8_t>((len >> 24) & 0xFFu));
    raw.push_back(static_cast<uint8_t>((len >> 16) & 0xFFu));
    raw.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
    raw.push_back(static_cast<uint8_t>(len & 0xFFu));
    raw.insert(raw.end(), payload.begin(), payload.end());
    uint8_t sum = 0;
    for (uint8_t b : raw) sum = static_cast<uint8_t>(sum + b);
    raw.push_back(sum);

    std::vector<uint8_t> out;
    out.reserve(raw.size() + 8u);
    out.push_back(0x3Eu);
    for (uint8_t b : raw) {
        if (b == 0x3Cu || b == 0x3Du || b == 0x3Eu) {
            out.push_back(0x3Du);
            out.push_back(static_cast<uint8_t>(b & 0xEFu));
        } else {
            out.push_back(b);
        }
    }
    out.push_back(0x3Cu);
    return out;
}

std::vector<uint8_t> BuildSonyAckFrame(uint8_t incomingSeq) {
    return BuildSonyMdrFrame(0x01u, static_cast<uint8_t>(incomingSeq ^ 1u), {});
}

std::vector<SonyMdrFrame> DecodeSonyMdrFrames(std::span<const uint8_t> stream, size_t* consumedBytes) {
    std::vector<SonyMdrFrame> frames;
    size_t consumed = 0;
    size_t i = 0;
    while (i < stream.size()) {
        if (stream[i] != 0x3Eu) {
            ++i;
            consumed = i;
            continue;
        }
        // Find matching 0x3C end marker.
        size_t endPos = i + 1u;
        while (endPos < stream.size() && stream[endPos] != 0x3Cu) {
            if (stream[endPos] == 0x3Eu) {
                // Unexpected nested SOF: resync to the newer 0x3E.
                i = endPos;
            }
            ++endPos;
        }
        if (endPos >= stream.size()) {
            // Incomplete frame at tail of buffer; keep from `i` for next recv().
            break;
        }

        // Unescape bytes in (i, endPos).
        std::vector<uint8_t> raw;
        raw.reserve(endPos - i);
        bool escapeOk = true;
        for (size_t k = i + 1u; k < endPos; ++k) {
            if (stream[k] == 0x3Du) {
                if (k + 1u >= endPos) {
                    escapeOk = false;
                    break;
                }
                ++k;
                const uint8_t unescaped = static_cast<uint8_t>(stream[k] | 0x10u);
                if (unescaped != 0x3Cu && unescaped != 0x3Du && unescaped != 0x3Eu) {
                    escapeOk = false;
                    break;
                }
                raw.push_back(unescaped);
            } else {
                raw.push_back(stream[k]);
            }
        }

        i = endPos + 1u;
        consumed = i;
        if (!escapeOk || raw.size() < 7u) continue;

        const uint32_t payloadLen = ReadBe32(raw.data() + 2u);
        if (payloadLen > 1024u || raw.size() != 7u + static_cast<size_t>(payloadLen)) {
            continue;
        }
        uint8_t sum = 0;
        for (size_t k = 0; k + 1u < raw.size(); ++k) {
            sum = static_cast<uint8_t>(sum + raw[k]);
        }
        if (sum != raw.back()) {
            continue;
        }

        SonyMdrFrame f;
        f.dataType = raw[0];
        f.seq = raw[1];
        f.payload.assign(raw.begin() + 6, raw.begin() + 6 + static_cast<ptrdiff_t>(payloadLen));
        frames.push_back(std::move(f));
    }
    if (consumedBytes) *consumedBytes = consumed;
    return frames;
}

bool ParseSonyBatteryPayload(bool isV2, std::span<const uint8_t> payload, TwsBatteryStatus& inOut) {
    if (payload.size() < 4u) return false;
    const uint8_t cmd = payload[0];
    const uint8_t inq = payload[1];

    const bool validCmd = isV2 ? (cmd == 0x23u || cmd == 0x25u) : (cmd == 0x11u || cmd == 0x13u);
    if (!validCmd) return false;

    auto validPct = [](uint8_t v) -> int {
        return v <= 100u ? static_cast<int>(v) : -1;
    };

    if (inq == 0x00u && payload.size() >= 4u) {
        // Single battery: [cmd, 0x00, level, charging]
        const int lvl = validPct(payload[2]);
        if (lvl < 0) return false;
        inOut.singleUnit = true;
        inOut.single = lvl;
        inOut.singleCharging = (payload[3] == 1u);
        inOut.hasChargingFlag = true;
        return true;
    }
    if (isV2 && inq == 0x0Au && payload.size() >= 5u) {
        // Single battery with threshold: [cmd, 0x0A, level, charging, threshold]
        const int lvl = validPct(payload[2]);
        if (lvl < 0) return false;
        inOut.singleUnit = true;
        inOut.single = lvl;
        inOut.singleCharging = (payload[3] == 1u);
        inOut.hasChargingFlag = true;
        return true;
    }
    if (inq == 0x01u && payload.size() >= 6u) {
        // Left & Right battery: [cmd, 0x01, L_lvl, L_chg, R_lvl, R_chg]
        const int l = validPct(payload[2]);
        const int r = validPct(payload[4]);
        if (l < 0 && r < 0) return false;
        inOut.singleUnit = false;
        inOut.left = l;
        inOut.leftCharging = (payload[3] == 1u);
        inOut.right = r;
        inOut.rightCharging = (payload[5] == 1u);
        inOut.hasChargingFlag = true;
        return true;
    }
    if (isV2 && inq == 0x0Bu && payload.size() >= 8u) {
        // Left & Right battery with threshold: [cmd, 0x0B, L_lvl, L_chg, L_thr, R_lvl, R_chg, R_thr]
        const int l = validPct(payload[2]);
        const int r = validPct(payload[5]);
        if (l < 0 && r < 0) return false;
        inOut.singleUnit = false;
        inOut.left = l;
        inOut.leftCharging = (payload[3] == 1u);
        inOut.right = r;
        inOut.rightCharging = (payload[6] == 1u);
        inOut.hasChargingFlag = true;
        return true;
    }
    if (inq == 0x02u && payload.size() >= 4u) {
        // Cradle / Case battery: [cmd, 0x02, case_lvl, case_chg]
        const int c = validPct(payload[2]);
        if (c < 0) return false;
        inOut.singleUnit = false;
        inOut.casePercent = c;
        inOut.caseCharging = (payload[3] == 1u);
        inOut.hasChargingFlag = true;
        return true;
    }
    if (isV2 && inq == 0x0Cu && payload.size() >= 5u) {
        // Cradle / Case battery with threshold: [cmd, 0x0C, case_lvl, case_chg, thr]
        const int c = validPct(payload[2]);
        if (c < 0) return false;
        inOut.singleUnit = false;
        inOut.casePercent = c;
        inOut.caseCharging = (payload[3] == 1u);
        inOut.hasChargingFlag = true;
        return true;
    }
    return false;
}

// -----------------------------------------------------------------------------
// Polling cadence & backoff
// -----------------------------------------------------------------------------
bool TwsPollSchedule::ShouldPoll(const TwsPollState& st, uint64_t nowMs, bool force, uint64_t lastAttemptMs) {
    if (force) {
        if (lastAttemptMs != 0 && nowMs >= lastAttemptMs && (nowMs - lastAttemptMs) < kManualMinGapMs) {
            return false;
        }
        return true;
    }
    return st.nextPollTickMs == 0 || nowMs >= st.nextPollTickMs;
}

void TwsPollSchedule::RecordSuccess(TwsPollState& st, TwsProtocolFamily family, uint64_t nowMs) {
    st.everSucceeded = true;
    st.consecutiveFailures = 0;
    st.socketBusy = false;
    st.preferredFamily = family;
    const bool multipointSensitive =
        family == TwsProtocolFamily::SonyMdrV1 || family == TwsProtocolFamily::SonyMdrV2;
    st.nextPollTickMs = nowMs + (multipointSensitive ? kMultipointIntervalMs : kNormalIntervalMs);
}

void TwsPollSchedule::RecordFailure(TwsPollState& st, bool socketBusy, uint64_t nowMs) {
    ++st.consecutiveFailures;
    st.socketBusy = socketBusy;
    if (socketBusy) {
        st.nextPollTickMs = nowMs + kBusyBackoffMs;
        return;
    }
    if (!st.everSucceeded && st.consecutiveFailures >= 2u) {
        // Silent over-ear headphones (e.g. JBL 780NC advertising Fast Pair without battery pushes):
        // back off for 30 minutes so we don't keep opening idle RFCOMM sockets.
        st.nextPollTickMs = nowMs + kSilentBackoffMs;
        return;
    }
    const uint64_t mult = std::min<uint64_t>(st.consecutiveFailures, 4u);
    st.nextPollTickMs = nowMs + kNormalIntervalMs * mult;
}

} // namespace tamado
