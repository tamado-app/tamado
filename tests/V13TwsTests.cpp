#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "app/I18n.h"
#include "battery/BatteryRegistry.h"
#include "battery/TwsProtocols.h"

using namespace tamado;

namespace {

int g_failed = 0;

void Expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failed;
    }
}

std::vector<uint8_t> MakeSamsungFrame(uint8_t msgId, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> body;
    body.push_back(msgId);
    body.insert(body.end(), payload.begin(), payload.end());
    const uint16_t crc = TwsCrc16Xmodem(body);
    const uint16_t header = static_cast<uint16_t>(body.size() + 2u);
    std::vector<uint8_t> f;
    f.push_back(0xFDu);
    f.push_back(static_cast<uint8_t>(header & 0xFFu));
    f.push_back(static_cast<uint8_t>((header >> 8) & 0xFFu));
    f.insert(f.end(), body.begin(), body.end());
    f.push_back(static_cast<uint8_t>(crc & 0xFFu));
    f.push_back(static_cast<uint8_t>((crc >> 8) & 0xFFu));
    f.push_back(0xDDu);
    return f;
}

std::vector<uint8_t> MakeOppoFrame(uint16_t cmd, uint8_t seq, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> f;
    f.push_back(0xAAu);
    f.push_back(static_cast<uint8_t>(7u + payload.size()));
    f.push_back(0x00u);
    f.push_back(0x00u);
    f.push_back(static_cast<uint8_t>(cmd & 0xFFu));
    f.push_back(static_cast<uint8_t>((cmd >> 8) & 0xFFu));
    f.push_back(seq);
    f.push_back(static_cast<uint8_t>(payload.size() & 0xFFu));
    f.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFFu));
    f.insert(f.end(), payload.begin(), payload.end());
    return f;
}

std::vector<uint8_t> MakeHuaweiFrame(uint8_t service, uint8_t cmd, const std::vector<uint8_t>& tlvs) {
    const uint16_t len = static_cast<uint16_t>(3u + tlvs.size());
    std::vector<uint8_t> f = {0x5Au, static_cast<uint8_t>((len >> 8) & 0xFFu), static_cast<uint8_t>(len & 0xFFu),
                              0x00u, service, cmd};
    f.insert(f.end(), tlvs.begin(), tlvs.end());
    const uint16_t crc = TwsCrc16Xmodem(f);
    f.push_back(static_cast<uint8_t>((crc >> 8) & 0xFFu));
    f.push_back(static_cast<uint8_t>(crc & 0xFFu));
    return f;
}

std::vector<uint8_t> MakeNothingFrame(uint16_t cmd, uint8_t seq, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> f = {0x55u, 0x60u, 0x01u,
                              static_cast<uint8_t>(cmd & 0xFFu),
                              static_cast<uint8_t>((cmd >> 8) & 0xFFu),
                              static_cast<uint8_t>(payload.size()),
                              0x00u, seq};
    f.insert(f.end(), payload.begin(), payload.end());
    const uint16_t crc = TwsCrc16Modbus(f);
    f.push_back(static_cast<uint8_t>(crc & 0xFFu));
    f.push_back(static_cast<uint8_t>((crc >> 8) & 0xFFu));
    return f;
}

std::vector<uint8_t> MakeSoundcoreInbound(uint8_t group, uint8_t cmd, const std::vector<uint8_t>& payload) {
    const uint16_t totalLen = static_cast<uint16_t>(10u + payload.size());
    std::vector<uint8_t> f = {0x09u, 0xFFu, 0x00u, 0x00u, 0x01u, group, cmd,
                              static_cast<uint8_t>(totalLen & 0xFFu),
                              static_cast<uint8_t>((totalLen >> 8) & 0xFFu)};
    f.insert(f.end(), payload.begin(), payload.end());
    uint8_t sum = 0;
    for (uint8_t b : f) sum = static_cast<uint8_t>(sum + b);
    f.push_back(sum);
    return f;
}

void TestUuidSelectionAndSafety() {
    Expect(IsForbiddenRfcommUuid(tws_uuid::kHfp), "HFP 0x111E must be forbidden");
    Expect(IsForbiddenRfcommUuid(tws_uuid::kHsp), "HSP 0x1108 must be forbidden");
    Expect(IsForbiddenRfcommUuid(tws_uuid::kHspAg), "HSP AG 0x1112 must be forbidden");
    Expect(!IsForbiddenRfcommUuid(tws_uuid::kFastPair), "Fast Pair UUID must be allowed");

    const TwsUuid soundcoreSpaceA40 = {0x0cf12d31u, 0xfac3u, 0x4553u, {0xbd, 0x80, 0xd6, 0x83, 0x2e, 0x7b, 0x39, 0x36}};
    Expect(IsSoundcoreRfcommUuid(soundcoreSpaceA40), "Soundcore Space A40 UUID matches prefix");
    Expect(!IsSoundcoreRfcommUuid(tws_uuid::kFastPair), "Fast Pair UUID is not Soundcore");

    // Apple headphones never use RFCOMM adapter.
    {
        const std::vector<TwsUuid> svcs = {tws_uuid::kFastPair, tws_uuid::kSpp};
        Expect(SelectTwsCandidates(L"AirPods Pro 2", svcs).empty(), "AirPods skipped by TWS RFCOMM");
        Expect(SelectTwsCandidates(L"Beats Studio Buds", svcs).empty(), "Beats skipped by TWS RFCOMM");
    }

    // Unknown headset or non-Samsung Buds with only HFP + SPP must not be probed as Samsung.
    {
        const std::vector<TwsUuid> svcs = {tws_uuid::kHfp, tws_uuid::kSpp};
        Expect(SelectTwsCandidates(L"UGREEN HiTune Max5c", svcs).empty(), "Generic SPP headset is not probed");
        Expect(SelectTwsCandidates(L"Pixel Buds Pro", svcs).empty(), "Pixel Buds Pro does not match Samsung SPP");
        Expect(SelectTwsCandidates(L"OnePlus Buds Pro 2", svcs).empty(), "OnePlus Buds Pro 2 does not match Samsung SPP");
        Expect(SelectTwsCandidates(L"CMF Buds 2", svcs).empty(), "CMF Buds 2 does not match Samsung SPP");
    }

    // Legacy Samsung Galaxy Buds Pro with SPP fallback.
    {
        const std::vector<TwsUuid> svcs = {tws_uuid::kHfp, tws_uuid::kSpp};
        const auto c = SelectTwsCandidates(L"Galaxy Buds Pro", svcs);
        Expect(c.size() == 1 && c[0].family == TwsProtocolFamily::SamsungGalaxyBuds && c[0].serviceUuid == tws_uuid::kSpp,
               "Samsung Galaxy Buds Pro uses name-gated SPP fallback");
    }

    // Modern Samsung Galaxy Buds 3 Pro with dedicated UUID.
    {
        const std::vector<TwsUuid> svcs = {tws_uuid::kSamsung, tws_uuid::kSpp};
        const auto c = SelectTwsCandidates(L"Buds3 Pro", svcs);
        Expect(c.size() == 1 && c[0].family == TwsProtocolFamily::SamsungGalaxyBuds && c[0].serviceUuid == tws_uuid::kSamsung,
               "Samsung Buds 3 Pro prefers 2e73a4ad over SPP");
    }

    // OPPO/OnePlus with both 0x079A and Fast Pair: OPPO first, Fast Pair fallback.
    {
        const std::vector<TwsUuid> svcs = {tws_uuid::kFastPair, tws_uuid::kOppo};
        const auto c = SelectTwsCandidates(L"OnePlus Buds Pro 2", svcs);
        Expect(c.size() == 2 &&
               c[0].family == TwsProtocolFamily::OppoOnePlusRealme &&
               c[1].family == TwsProtocolFamily::GoogleFastPair,
               "OnePlus prefers 0x079A then Fast Pair fallback");
    }

    // Nothing with NT Link + Fast Pair: Nothing first, Fast Pair fallback.
    {
        const std::vector<TwsUuid> svcs = {tws_uuid::kFastPair, tws_uuid::kNothing};
        const auto c = SelectTwsCandidates(L"Nothing Ear (2)", svcs);
        Expect(c.size() == 2 &&
               c[0].family == TwsProtocolFamily::NothingCmf &&
               c[1].family == TwsProtocolFamily::GoogleFastPair,
               "Nothing prefers NT Link then Fast Pair fallback");
    }

    // Anker Soundcore with Fast Pair + 0cf12d31: Fast Pair first (zero-write), Soundcore fallback.
    {
        const std::vector<TwsUuid> svcs = {soundcoreSpaceA40, tws_uuid::kFastPair};
        const auto c = SelectTwsCandidates(L"Soundcore Space A40", svcs);
        Expect(c.size() == 2 &&
               c[0].family == TwsProtocolFamily::GoogleFastPair &&
               c[1].family == TwsProtocolFamily::AnkerSoundcore &&
               c[1].serviceUuid == soundcoreSpaceA40,
               "Soundcore prefers zero-write Fast Pair then exact 0cf12d31 UUID");
    }

    // Huawei FreeBuds with SPP: channels 1, 16, then SDP SPP.
    {
        const std::vector<TwsUuid> svcs = {tws_uuid::kSpp};
        const auto c = SelectTwsCandidates(L"HUAWEI FreeBuds Pro 3", svcs);
        Expect(c.size() == 3 &&
               c[0].family == TwsProtocolFamily::HuaweiFreeBuds && c[0].rfcommChannel == 1 &&
               c[1].family == TwsProtocolFamily::HuaweiFreeBuds && c[1].rfcommChannel == 16 &&
               c[2].family == TwsProtocolFamily::HuaweiFreeBuds && c[2].rfcommChannel == 0,
               "Huawei FreeBuds tries channels 1, 16, then SDP SPP");
    }

    // Sony WF-1000XM5 with MDR v2 + Fast Pair.
    {
        const std::vector<TwsUuid> svcs = {tws_uuid::kFastPair, tws_uuid::kSonyMdrV2};
        const auto c = SelectTwsCandidates(L"WF-1000XM5", svcs);
        Expect(c.size() == 2 &&
               c[0].family == TwsProtocolFamily::SonyMdrV2 &&
               c[1].family == TwsProtocolFamily::GoogleFastPair &&
               IsSonyTwsName(L"WF-1000XM5") && !IsSonyTwsName(L"WH-1000XM5"),
               "Sony WF-1000XM5 prefers MDR v2 and is recognized as TWS");
    }
}

void TestFastPairDecoder() {
    // Model ID frame (03 01 len=3) + BatteryUpdated (03 03 len=3: L=85%, R=90% charging, Case=unknown 0x7F).
    const std::vector<uint8_t> stream = {
        0x03, 0x01, 0x00, 0x03, 0xAA, 0xBB, 0xCC,
        0x03, 0x03, 0x00, 0x03, 0x55, 0xDA, 0x7F
    };
    TwsBatteryStatus st{};
    Expect(DecodeFastPairBatteryStream(stream, st), "Fast Pair 3-byte battery decoded");
    Expect(st.left == 85 && !st.leftCharging &&
           st.right == 90 && st.rightCharging &&
           st.casePercent == -1 && st.hasChargingFlag,
           "Fast Pair L=85, R=90 chg, Case=unknown");
    Expect(TwsMainPercent(st) == 85 && !TwsIsCharging(st), "Main percent is min(85,90), not charging while left is off charger");

    // Single-unit Fast Pair battery frame (03 03 len=1: 64% charging = 0xC0).
    const std::vector<uint8_t> single = {0x03, 0x03, 0x00, 0x01, 0xC0};
    TwsBatteryStatus stSingle{};
    Expect(DecodeFastPairBatteryStream(single, stSingle), "Fast Pair 1-byte battery decoded");
    Expect(stSingle.singleUnit && stSingle.single == 64 && stSingle.singleCharging && TwsIsCharging(stSingle),
           "Fast Pair single-unit 64% charging");

    // Stream without battery frames (e.g. JBL 780NC only sending Model ID).
    const std::vector<uint8_t> noBat = {0x03, 0x01, 0x00, 0x03, 0x11, 0x22, 0x33};
    TwsBatteryStatus empty{};
    Expect(!DecodeFastPairBatteryStream(noBat, empty), "Fast Pair stream without 03 03 returns false");
}

void TestSamsungDecoder() {
    // 0x60 STATUS_UPDATED: [rev, L=72, R=68, coupled, primary, placement, Case=45]
    auto f60 = MakeSamsungFrame(0x60u, {0x01, 72, 68, 0x01, 0x01, 0x11, 45});
    std::vector<uint8_t> noisy = {0x00, 0x12, 0x34};
    noisy.insert(noisy.end(), f60.begin(), f60.end());

    TwsBatteryStatus st{};
    Expect(DecodeSamsungBudsStream(noisy, st), "Samsung 0x60 decoded after leading noise");
    Expect(st.left == 72 && st.right == 68 && st.casePercent == 45 && !st.hasChargingFlag,
           "Samsung 0x60 values L=72, R=68, Case=45");

    // 0x61 EXTENDED_STATUS_UPDATED with closed case (0) and disconnected left bud (0):
    // [rev, earType, L=0, R=91, coupled=0, primary=0, placement=0x01, Case=0]
    auto f61 = MakeSamsungFrame(0x61u, {0x09, 0x01, 0, 91, 0x00, 0x00, 0x01, 0});
    TwsBatteryStatus st61{};
    Expect(DecodeSamsungBudsStream(f61, st61), "Samsung 0x61 decoded");
    Expect(st61.left == -1 && st61.right == 91 && st61.casePercent == -1 && TwsMainPercent(st61) == 91,
           "Samsung 0x61 treats 0 as unavailable for disconnected bud and closed case");

    // Corrupted CRC must be rejected.
    f60[f60.size() - 2] ^= 0xFFu;
    TwsBatteryStatus bad{};
    Expect(!DecodeSamsungBudsStream(f60, bad), "Samsung corrupted CRC rejected");
}

void TestOppoDecoder() {
    const auto q = BuildOppoBatteryQuery(0xF0u);
    const std::vector<uint8_t> expectedQ = {0xAA, 0x07, 0x00, 0x00, 0x06, 0x01, 0xF0, 0x00, 0x00};
    Expect(q == expectedQ, "OPPO 0x0106 query matches exact wire bytes");

    // 0x8106 response with direct [comp, raw] pairs: L=80%, R=85% chg, Case=60%
    const auto r8106 = MakeOppoFrame(0x8106u, 0xF0u, {0x01, 80, 0x02, static_cast<uint8_t>(85 | 0x80), 0x03, 60});
    TwsBatteryStatus st{};
    Expect(DecodeOppoBatteryStream(r8106, st), "OPPO 0x8106 decoded");
    Expect(st.left == 80 && !st.leftCharging &&
           st.right == 85 && st.rightCharging &&
           st.casePercent == 60 && !st.caseCharging,
           "OPPO 0x8106 L=80, R=85 chg, Case=60");

    // 0x0204 push report: 01 | count=3 | [1, 50% chg] [2, 55% chg] [3, 0x7F unknown]
    const auto p0204 = MakeOppoFrame(0x0204u, 0x01u, {0x01, 0x03, 0x01, static_cast<uint8_t>(50 | 0x80),
                                                      0x02, static_cast<uint8_t>(55 | 0x80), 0x03, 0x7F});
    TwsBatteryStatus st2{};
    Expect(DecodeOppoBatteryStream(p0204, st2), "OPPO 0x0204 push decoded");
    Expect(st2.left == 50 && st2.leftCharging && st2.right == 55 && st2.rightCharging &&
           st2.casePercent == -1 && TwsIsCharging(st2),
           "OPPO 0x0204 push L/R charging, Case unknown");
}

void TestHuaweiDecoder() {
    const auto q0 = BuildHuaweiBatteryQuery(false);
    Expect(q0.size() == 8 && q0[0] == 0x5Au && q0[1] == 0x00u && q0[2] == 0x03u &&
           q0[3] == 0x00u && q0[4] == 0x01u && q0[5] == 0x08u,
           "Huawei simple 0x0108 query header valid");
    const auto q1 = BuildHuaweiBatteryQuery(true);
    Expect(q1.size() == 14 && q1[2] == 0x09u, "Huawei tagged 0x0108 query length valid");

    // Response 0x0108 with Tag 01 (overall=75), Tag 02 ([80, 75, 40]), Tag 03 ([0, 0, 1])
    auto f = MakeHuaweiFrame(0x01u, 0x08u, {
        0x01, 0x01, 75,
        0x02, 0x03, 80, 75, 40,
        0x03, 0x03, 0, 0, 1
    });
    TwsBatteryStatus st{};
    Expect(DecodeHuaweiBatteryStream(f, st), "Huawei 0x0108 decoded");
    Expect(st.left == 80 && st.right == 75 && st.casePercent == 40 &&
           st.hasChargingFlag && !st.leftCharging && !st.rightCharging && st.caseCharging,
           "Huawei 0x0108 L=80, R=75, Case=40 chg");

    // Push 0x0127 with closed case (0) and invalid charging byte (0xFF -> ignored safely).
    auto push = MakeHuaweiFrame(0x01u, 0x27u, {
        0x02, 0x03, 60, 62, 0,
        0x03, 0x03, 0xFF, 0, 0
    });
    TwsBatteryStatus stPush{};
    Expect(DecodeHuaweiBatteryStream(push, stPush), "Huawei 0x0127 push decoded");
    Expect(stPush.left == 60 && stPush.right == 62 && stPush.casePercent == -1 && !stPush.hasChargingFlag,
           "Huawei ignores non-0/1 charging bytes and 0 case");

    // Bad CRC rejected.
    f.back() ^= 0x55u;
    TwsBatteryStatus bad{};
    Expect(!DecodeHuaweiBatteryStream(f, bad), "Huawei bad CRC rejected");
}

void TestNothingDecoder() {
    const auto q = BuildNothingBatteryQuery(1u);
    Expect(q.size() == 10 && q[0] == 0x55u && q[1] == 0x60u && q[2] == 0x01u &&
           q[3] == 0x07u && q[4] == 0xC0u && q[5] == 0x00u && q[6] == 0x00u && q[7] == 0x01u,
           "Nothing 0xC007 query wire format exact");
    const uint16_t qCrc = static_cast<uint16_t>(q[8]) | (static_cast<uint16_t>(q[9]) << 8);
    Expect(qCrc == TwsCrc16Modbus(std::span<const uint8_t>(q.data(), 8)), "Nothing query CRC16-MODBUS valid");

    // Response 0x4007: count=3, [0x02 L=95], [0x03 R=90], [0x04 Case=50 chg]
    auto f = MakeNothingFrame(0x4007u, 1u, {3, 0x02, 95, 0x03, 90, 0x04, static_cast<uint8_t>(50 | 0x80)});
    TwsBatteryStatus st{};
    Expect(DecodeNothingBatteryStream(f, st), "Nothing 0x4007 decoded");
    Expect(st.left == 95 && !st.leftCharging && st.right == 90 && !st.rightCharging &&
           st.casePercent == 50 && st.caseCharging,
           "Nothing L=95, R=90, Case=50 chg");

    // Corrupted CRC rejected.
    f.back() ^= 0x01u;
    TwsBatteryStatus bad{};
    Expect(!DecodeNothingBatteryStream(f, bad), "Nothing corrupted CRC rejected");
}

void TestSoundcoreDecoder() {
    const auto q = BuildSoundcoreStateQuery();
    const std::vector<uint8_t> expectedQ = {0x08, 0xEE, 0x00, 0x00, 0x00, 0x01, 0x01, 0x0A, 0x00, 0x02};
    Expect(q == expectedQ, "Soundcore state query matches 08 EE 00 00 00 01 01 0A 00 02");

    // TWS State Update 01 01: [host=1, tws=1, L=4 (80%), R=5 (100%), L_chg=0, R_chg=1]
    const auto dualState = MakeSoundcoreInbound(0x01u, 0x01u, {1, 1, 4, 5, 0, 1, 0, 0});
    TwsBatteryStatus stDual{};
    Expect(DecodeSoundcoreBatteryStream(dualState, stDual), "Soundcore dual 01 01 decoded");
    Expect(stDual.left == 80 && !stDual.leftCharging && stDual.right == 100 && stDual.rightCharging,
           "Soundcore dual bars scaled to 80% / 100%");

    // Single over-ear State Update 01 01 (Life Q30): [level=3 (60%), charging=1]
    const auto singleState = MakeSoundcoreInbound(0x01u, 0x01u, {3, 1});
    TwsBatteryStatus stSingle{};
    Expect(DecodeSoundcoreBatteryStream(singleState, stSingle), "Soundcore single 01 01 decoded");
    Expect(stSingle.singleUnit && stSingle.single == 60 && stSingle.singleCharging,
           "Soundcore single 60% charging");

    // Combined 01 03 (level) + 01 04 (charging) push stream.
    auto push = MakeSoundcoreInbound(0x01u, 0x03u, {4, 3, 5});
    const auto chg = MakeSoundcoreInbound(0x01u, 0x04u, {0, 0, 1});
    push.insert(push.end(), chg.begin(), chg.end());
    TwsBatteryStatus stPush{};
    Expect(DecodeSoundcoreBatteryStream(push, stPush), "Soundcore 01 03 + 01 04 stream decoded");
    Expect(stPush.left == 80 && stPush.right == 60 && stPush.casePercent == 100 && stPush.caseCharging,
           "Soundcore 01 03 + 01 04 merged correctly");

    // Bad checksum rejected.
    push.back() ^= 0x01u;
    const auto badSingle = std::vector<uint8_t>{0x09, 0xFF, 0x00, 0x00, 0x01, 0x01, 0x03, 0x0B, 0x00, 0x04, 0x00};
    TwsBatteryStatus bad{};
    Expect(!DecodeSoundcoreBatteryStream(badSingle, bad), "Soundcore bad checksum rejected");
}

void TestSonyMdrFramingAndBattery() {
    // Round-trip escaping of 0x3C, 0x3D, 0x3E inside payload.
    const std::vector<uint8_t> trickyPayload = {0x23, 0x01, 0x3C, 0x00, 0x3E, 0x01};
    const auto wire = BuildSonyMdrFrame(0x0Cu, 0x00u, trickyPayload);
    Expect(wire.front() == 0x3Eu && wire.back() == 0x3Cu, "Sony frame wrapped with 0x3E..0x3C");
    for (size_t i = 1; i + 1 < wire.size(); ++i) {
        Expect(wire[i] != 0x3Cu && wire[i] != 0x3Eu, "Sony inner bytes properly escaped");
    }

    // Glued two frames + incomplete third fragment.
    const auto ack = BuildSonyAckFrame(0x00u);
    std::vector<uint8_t> combined = wire;
    combined.insert(combined.end(), ack.begin(), ack.end());
    combined.push_back(0x3Eu);
    combined.push_back(0x0Cu); // partial trailing frame

    size_t consumed = 0;
    const auto decoded = DecodeSonyMdrFrames(combined, &consumed);
    Expect(decoded.size() == 2 && consumed == wire.size() + ack.size(),
           "Sony decoder parses 2 complete frames and leaves partial trailing fragment");
    Expect(decoded[0].dataType == 0x0Cu && decoded[0].seq == 0x00u && decoded[0].payload == trickyPayload,
           "Sony escaped payload round-trips intact");
    Expect(decoded[1].dataType == 0x01u && decoded[1].seq == 0x01u && decoded[1].payload.empty(),
           "Sony ACK flips sequence 0 -> 1");

    // Parse v2 TWS: Left/Right (0x0B with thresholds) + Cradle (0x0C with threshold).
    TwsBatteryStatus v2{};
    Expect(ParseSonyBatteryPayload(true, std::vector<uint8_t>{0x23, 0x0B, 84, 0, 1, 79, 0, 1}, v2),
           "Sony v2 LR with threshold parsed");
    Expect(ParseSonyBatteryPayload(true, std::vector<uint8_t>{0x23, 0x0C, 55, 1, 1}, v2),
           "Sony v2 Cradle with threshold parsed");
    Expect(v2.left == 84 && !v2.leftCharging && v2.right == 79 && !v2.rightCharging &&
           v2.casePercent == 55 && v2.caseCharging && TwsMainPercent(v2) == 79,
           "Sony v2 merges L/R + Cradle cleanly");

    // Parse v1 over-ear (WH-1000XM4): 0x11 0x00 level=70 chg=1.
    TwsBatteryStatus v1{};
    Expect(ParseSonyBatteryPayload(false, std::vector<uint8_t>{0x11, 0x00, 70, 1}, v1),
           "Sony v1 single battery parsed");
    Expect(v1.singleUnit && v1.single == 70 && v1.singleCharging, "Sony v1 70% charging");
}

void TestScheduleAndRegistryIntegration() {
    TwsPollState st{};
    Expect(TwsPollSchedule::ShouldPoll(st, 1000, false, 0), "Initial poll is immediate");
    TwsPollSchedule::RecordSuccess(st, TwsProtocolFamily::SonyMdrV2, 1000);
    Expect(!TwsPollSchedule::ShouldPoll(st, 1000 + 90'000, false, 1000), "Sony MDR waits full 120 s for Multipoint");
    Expect(TwsPollSchedule::ShouldPoll(st, 1000 + 120'000, false, 1000), "Sony MDR polls again at 120 s");
    Expect(!TwsPollSchedule::ShouldPoll(st, 1000 + 5'000, true, 1000), "Manual refresh respects 15 s guard");
    Expect(TwsPollSchedule::ShouldPoll(st, 1000 + 16'000, true, 1000), "Manual refresh allowed after 15 s");

    // Silent headset backoff (e.g. JBL 780NC).
    TwsPollState silent{};
    TwsPollSchedule::RecordFailure(silent, false, 1000);
    TwsPollSchedule::RecordFailure(silent, false, 100'000);
    Expect(!TwsPollSchedule::ShouldPoll(silent, 100'000 + 10ULL * 60 * 1000, false, 100'000),
           "Silent over-ear backs off for 30 min after 2 misses");

    // Registry integration: TwsRfcomm overrides BluetoothClassic and keeps parts + Bluetooth transport.
    InitI18n("ru");
    TwsBatteryStatus buds{};
    buds.left = 80;
    buds.right = 70;
    buds.casePercent = 40;
    buds.caseCharging = true;
    buds.hasChargingFlag = true;

    BatteryRegistry reg;
    const int64_t t0 = 1700000000;
    BatteryReading classic;
    classic.id = L"{11111111-2222-3333-4444-555555555555}";
    classic.containerId = classic.id;
    classic.name = L"Galaxy Buds3 Pro";
    classic.category = DeviceCategory::Headset;
    classic.source = BatterySource::BluetoothClassic;
    classic.accuracy = BatteryAccuracy::Coarse;
    classic.percent = 80;
    classic.isConnected = true;
    classic.hasBatteryReport = true;

    BatteryReading tws = classic;
    tws.source = BatterySource::TwsRfcomm;
    tws.accuracy = BatteryAccuracy::Exact;
    tws.percent = TwsMainPercent(buds);
    tws.isCharging = TwsIsCharging(buds);
    tws.parts = FormatTwsParts(buds);
    tws.partList = BuildTwsPartList(buds);

    reg.ReplaceSourceReadings(BatterySource::BluetoothClassic, {classic}, t0);
    reg.ReplaceSourceReadings(BatterySource::TwsRfcomm, {tws}, t0 + 1);
    auto snap = reg.BuildSnapshot(t0 + 2, 600, 20, false);
    Expect(snap.devices.size() == 1, "TwsRfcomm merges with BluetoothClassic by ContainerId");
    Expect(snap.devices[0].source == BatterySource::TwsRfcomm &&
           snap.devices[0].percent == 70 &&
           snap.devices[0].partList.size() == 3 &&
           FormatBatteryTransport(snap.devices[0].source) == L"Bluetooth",
           "TwsRfcomm wins over BluetoothClassic with 3 part chips and Bluetooth transport");

    // Samsung busy hint: note-only TwsRfcomm reading preserves Classic % AND attaches the note!
    BatteryReading busyNote = classic;
    busyNote.source = BatterySource::TwsRfcomm;
    busyNote.percent = -1;
    busyNote.hasBatteryReport = false;
    busyNote.parts.clear();
    busyNote.partList.clear();
    busyNote.note = Tr("battery.note.samsung_close_app");
    BatteryRegistry regBusy;
    regBusy.ReplaceSourceReadings(BatterySource::BluetoothClassic, {classic}, t0);
    regBusy.ReplaceSourceReadings(BatterySource::TwsRfcomm, {busyNote}, t0 + 1);
    auto snapBusy = regBusy.BuildSnapshot(t0 + 2, 600, 20, false);
    Expect(snapBusy.devices.size() == 1 &&
           snapBusy.devices[0].percent == 80 &&
           snapBusy.devices[0].note == Tr("battery.note.samsung_close_app"),
           "Samsung busy hint preserves Classic percent and attaches user hint note");
}

} // namespace

int main() {
    TestUuidSelectionAndSafety();
    TestFastPairDecoder();
    TestSamsungDecoder();
    TestOppoDecoder();
    TestHuaweiDecoder();
    TestNothingDecoder();
    TestSoundcoreDecoder();
    TestSonyMdrFramingAndBattery();
    TestScheduleAndRegistryIntegration();

    if (g_failed == 0) {
        std::cout << "V13TwsTests: ALL PASSED\n";
        return 0;
    }
    std::cerr << "V13TwsTests: " << g_failed << " failed\n";
    return 1;
}
