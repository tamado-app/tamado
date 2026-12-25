#pragma once

// Pure wire-level encoders, decoders, UUID selectors, and polling scheduler for non-Apple
// Bluetooth Classic RFCOMM TWS headphones (no <windows.h>, unit-tested in tamado_core).
//
// Wave 1 (top-3 coverage, zero-risk short RFCOMM sessions):
//   1. Google Fast Pair Message Stream (df21fe2c-2515-4fdb-8886-f12c4d67927c) — passive push, no writes
//   2. Samsung Galaxy Buds (2e73a4ad-332d-41fc-90e2-16bef06523f2 + name-gated SPP) — passive push 0x60/0x61
//   3. OPPO / OnePlus / Realme (0000079a-d102-11e1-9b23-00025b00a5a5) — 0x0106/0x8106/0x0204
//
// Wave 2:
//   4. Huawei FreeBuds (SPP ch 1/16, name-gated) — 0x5A TLV 0x0108/0x0127
//   5. Nothing / CMF (aeac4a03-dff5-498f-843a-34487cf133eb) — 0x55 60 01 cmd 0xC007
//   6. Anker Soundcore (0cf12d31-fac3-4553-bd80-d6832e7XXXXX) — 08 EE / 09 FF state & battery
//   7. Sony MDR v1 (96cc203e-...) and v2 (956c7b26-...) — 0x3E/0x3D/0x3C framing + ACK 0x01
//
// Explicitly forbidden:
//   - HFP (0000111e) / HSP (00001108, 00001112): owned by Windows Audio Gateway Service.
//   - Passive BLE Fast Pair / Samsung 0x0075 / JBL Harman AA / Marshall Zound GATT.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "battery/BatteryTypes.h"

namespace tamado {

// Binary 128-bit UUID with the same field layout as Win32 GUID (without pulling in <guiddef.h>).
struct TwsUuid {
    uint32_t data1 = 0;
    uint16_t data2 = 0;
    uint16_t data3 = 0;
    std::array<uint8_t, 8> data4{};

    bool operator==(const TwsUuid&) const = default;
    bool IsNull() const;
};

namespace tws_uuid {
// Forbidden system audio-gateway services (never connect).
inline constexpr TwsUuid kHfp        = {0x0000111eu, 0x0000u, 0x1000u, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
inline constexpr TwsUuid kHsp        = {0x00001108u, 0x0000u, 0x1000u, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
inline constexpr TwsUuid kHspAg      = {0x00001112u, 0x0000u, 0x1000u, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};

// Standard SPP (used ONLY with explicit device-name gating for legacy Samsung Buds & Huawei FreeBuds).
inline constexpr TwsUuid kSpp        = {0x00001101u, 0x0000u, 0x1000u, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};

// Wave 1 dedicated RFCOMM service UUIDs.
inline constexpr TwsUuid kFastPair   = {0xdf21fe2cu, 0x2515u, 0x4fdbu, {0x88, 0x86, 0xf1, 0x2c, 0x4d, 0x67, 0x92, 0x7c}};
inline constexpr TwsUuid kSamsung    = {0x2e73a4adu, 0x332du, 0x41fcu, {0x90, 0xe2, 0x16, 0xbe, 0xf0, 0x65, 0x23, 0xf2}};
inline constexpr TwsUuid kOppo       = {0x0000079au, 0xd102u, 0x11e1u, {0x9b, 0x23, 0x00, 0x02, 0x5b, 0x00, 0xa5, 0xa5}};

// Wave 2 dedicated RFCOMM service UUIDs.
inline constexpr TwsUuid kNothing    = {0xaeac4a03u, 0xdff5u, 0x498fu, {0x84, 0x3a, 0x34, 0x48, 0x7c, 0xf1, 0x33, 0xeb}};
inline constexpr TwsUuid kSonyMdrV1  = {0x96cc203eu, 0x5068u, 0x46adu, {0xb3, 0x2d, 0xe3, 0x16, 0xf5, 0xe0, 0x69, 0xba}};
inline constexpr TwsUuid kSonyMdrV2  = {0x956c7b26u, 0xd49au, 0x4ba8u, {0xb0, 0x3f, 0xb1, 0x7d, 0x39, 0x3c, 0xb6, 0xe2}};
} // namespace tws_uuid

enum class TwsProtocolFamily : uint8_t {
    Unknown = 0,
    GoogleFastPair,
    SamsungGalaxyBuds,
    OppoOnePlusRealme,
    HuaweiFreeBuds,
    NothingCmf,
    AnkerSoundcore,
    SonyMdrV1,
    SonyMdrV2,
};

struct TwsRfcommCandidate {
    TwsProtocolFamily family = TwsProtocolFamily::Unknown;
    TwsUuid serviceUuid{};     // passed to SOCKADDR_BTH::serviceClassId when rfcommChannel == 0
    uint8_t rfcommChannel = 0; // 0 = BT_PORT_ANY (resolve via SDP), >0 = fixed channel (Huawei ch 1/16)
    bool operator==(const TwsRfcommCandidate&) const = default;
};

struct TwsBatteryStatus {
    int left = -1;          // 0..100, -1 = unknown / disconnected
    int right = -1;         // 0..100, -1 = unknown / disconnected
    int casePercent = -1;   // 0..100, -1 = unknown / closed
    int single = -1;        // 0..100 for single-unit headsets or overall fallback
    bool leftCharging = false;
    bool rightCharging = false;
    bool caseCharging = false;
    bool singleCharging = false;
    bool singleUnit = false;
    bool hasChargingFlag = false;

    bool HasAnyLevel() const {
        return left >= 0 || right >= 0 || casePercent >= 0 || single >= 0;
    }
    bool operator==(const TwsBatteryStatus&) const = default;
};

// Safety & UUID helpers.
bool IsForbiddenRfcommUuid(const TwsUuid& uuid);
bool IsSoundcoreRfcommUuid(const TwsUuid& uuid);
bool IsSamsungBudsName(const std::wstring& name);
bool IsHuaweiFreeBudsName(const std::wstring& name);
bool IsSonyTwsName(const std::wstring& name);
const wchar_t* TwsProtocolLabel(TwsProtocolFamily family);

// Selects ordered RFCOMM protocol candidates for a connected Classic Bluetooth device.
// Returns empty for Apple/Beats devices and devices with no supported non-forbidden services.
std::vector<TwsRfcommCandidate> SelectTwsCandidates(
    const std::wstring& deviceName,
    std::span<const TwsUuid> installedServices);

// Common summary & formatting helpers (consistent with AppleProximity).
int TwsMainPercent(const TwsBatteryStatus& s);
bool TwsIsCharging(const TwsBatteryStatus& s);
std::wstring FormatTwsParts(const TwsBatteryStatus& s);
std::vector<BatteryPart> BuildTwsPartList(const TwsBatteryStatus& s);

// CRC helpers (used by Samsung, Huawei, Nothing).
uint16_t TwsCrc16Xmodem(std::span<const uint8_t> data);
uint16_t TwsCrc16Modbus(std::span<const uint8_t> data);

// 1. Google Fast Pair RFCOMM Message Stream (df21fe2c): passive push, no writes.
bool DecodeFastPairBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out);

// 2. Samsung Galaxy Buds RFCOMM (0xFD ... 0xDD, CRC16-XMODEM LE, push 0x60/0x61): passive push, no writes.
bool DecodeSamsungBudsStream(std::span<const uint8_t> stream, TwsBatteryStatus& out);

// 3. OPPO / OnePlus / Realme (0000079a): 0x0106 query, 0x8106 response, 0x0204 push.
std::vector<uint8_t> BuildOppoBatteryQuery(uint8_t seq = 0xF0);
bool DecodeOppoBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out);

// 4. Huawei FreeBuds (0x5A TLV, CRC16-XMODEM BE): 0x0108 query/response, 0x0127 push.
std::vector<uint8_t> BuildHuaweiBatteryQuery(bool withEmptyTags = false);
bool DecodeHuaweiBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out);

// 5. Nothing / CMF (NT Link aeac4a03, CRC16-MODBUS LE): 0xC007 query, 0x4007/0xC007/0xE001 response.
std::vector<uint8_t> BuildNothingBatteryQuery(uint8_t seq = 1);
bool DecodeNothingBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out);

// 6. Anker Soundcore (0cf12d31..., 08 EE / 09 FF, additive checksum): 01 01 state, 01 03/01 04 battery.
std::vector<uint8_t> BuildSoundcoreStateQuery();
bool DecodeSoundcoreBatteryStream(std::span<const uint8_t> stream, TwsBatteryStatus& out);

// 7. Sony MDR v1/v2 (0x3E/0x3D/0x3C framing, 8-bit sum checksum, Stop-and-Wait ACK 0x01).
struct SonyMdrFrame {
    uint8_t dataType = 0; // 0x01 = ACK, 0x0C = DATA_MDR, 0x0E = DATA_MDR_NO2
    uint8_t seq = 0;
    std::vector<uint8_t> payload;
    bool operator==(const SonyMdrFrame&) const = default;
};

std::vector<uint8_t> BuildSonyMdrFrame(uint8_t dataType, uint8_t seq, std::span<const uint8_t> payload);
std::vector<uint8_t> BuildSonyAckFrame(uint8_t incomingSeq);
std::vector<SonyMdrFrame> DecodeSonyMdrFrames(std::span<const uint8_t> stream, size_t* consumedBytes = nullptr);
// Merges a single Sony v1 (0x11/0x13) or v2 (0x23/0x25) battery payload into `inOut`. Returns true if parsed.
bool ParseSonyBatteryPayload(bool isV2, std::span<const uint8_t> payload, TwsBatteryStatus& inOut);

// Per-device short-session poll scheduler (respects 60-120 s cadence and Multipoint / silent-headset backoff).
struct TwsPollState {
    uint64_t nextPollTickMs = 0;
    uint32_t consecutiveFailures = 0;
    bool everSucceeded = false;
    bool socketBusy = false;
    TwsProtocolFamily preferredFamily = TwsProtocolFamily::Unknown;
};

class TwsPollSchedule {
public:
    static constexpr uint64_t kNormalIntervalMs     = 90ULL * 1000;   // 90 s for Wave 1 / Fast Pair / Huawei
    static constexpr uint64_t kMultipointIntervalMs = 120ULL * 1000;  // 120 s for Sony MDR (Multipoint safe)
    static constexpr uint64_t kBusyBackoffMs        = 180ULL * 1000;  // 3 min when socket is busy (e.g. MS Store app)
    static constexpr uint64_t kSilentBackoffMs      = 30ULL * 60 * 1000; // 30 min after repeated silent timeouts (e.g. JBL 780NC)
    static constexpr uint64_t kManualMinGapMs       = 15ULL * 1000;   // guard against hammering RFCOMM on repeated clicks

    static bool ShouldPoll(const TwsPollState& st, uint64_t nowMs, bool force, uint64_t lastAttemptMs);
    static void RecordSuccess(TwsPollState& st, TwsProtocolFamily family, uint64_t nowMs);
    static void RecordFailure(TwsPollState& st, bool socketBusy, uint64_t nowMs);
};

} // namespace tamado
