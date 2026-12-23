#pragma once

// Pure protocol decoders and request builders of the Wave 2 families (Tamado v1.1, Stage 3):
// SteelSeries, Corsair, HyperX, ASUS ROG, Telink / EVision / Cherry, Machenike, ROYUAN, Glorious / WLmouse.
// No <windows.h>: every function is unit-tested on hex frames in tests/V11Stage3Tests.cpp.
//
// Offsets are given in the Windows report buffer: buf[0] is the report ID (0x00 for a collection
// without report IDs). hidapi / hidraw strip that 0x00, so offsets of unnumbered reports in the open
// projects are one lower. Where a source does not say whether a reply is numbered, the decoder accepts
// both alignments.
//
// Strictly read-only: the builders produce only the documented status / battery GET requests.
// Byte layouts were cross-checked against open protocol references (HeadsetControl, rivalcfg,
// Wireless-Device-Battery-Monitor, HyperHeadset). Clean-room implementation: no code was copied.

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <vector>

#include "battery/wireless/WirelessProtocols.h"

namespace tamado::wireless {

// A report buffer of exactly `len` bytes (the collection's report length) starting with `head`.
std::vector<uint8_t> PadReport(std::initializer_list<uint8_t> head, size_t len);

// ---- SteelSeries (rivalcfg, HeadsetControl): their buffers are hidapi buffers --------------------
// Requests: [0] is the report ID (0x00 = none). Replies ("hidapi view"): the Windows buffer of a
// numbered report as is, of an unnumbered one without its leading 0x00. The runner converts both.

// Mice: output 00 92 (cable) / 00 D2 (2.4 GHz); reply view [0] (never read by rivalcfg) [1] = v.
inline constexpr uint8_t kSteelMouseCmdCable = 0x92;
inline constexpr uint8_t kSteelMouseCmdDongle = 0xD2;
// v: bit 7 charging, level ((v & 0x7F) - 1) * 5, v == 0 = the mouse is off (never 0 %).
// requireEcho: also demand view[0] == the command (used for a second opinion, not by rivalcfg).
FrameDecode DecodeSteelSeriesMouse(Bytes view, bool requireEcho);

struct SteelMouseModel {
    uint16_t pid;
    const wchar_t* name;
    uint16_t receiverPid;  // merge key of cable + dongle
    bool cable;
};
const SteelMouseModel* FindSteelMouseModel(uint16_t pid);

// ---- SteelSeries headsets (HeadsetControl) -----------------------------------------------------
enum class ArctisVariant : uint8_t {
    None = 0,
    Arctis7 = 1,       // 06 14 (link) then 06 18 (battery), strictly one after another
    Arctis1 = 2,       // 06 12
    Nova5 = 3,         // 00 B0: Nova 5 / 5X / 3P / 3X
    Arctis7Plus = 4,   // 00 B0: level 0..4
    Nova7Steps = 5,    // 00 B0: level 0..4
    Nova7Percent = 6,  // 00 B0: direct percent (Nova 7 Gen 2 and newer)
    NovaPro = 7,       // 06 B0: base station, level 0..8
    ProWireless = 8,   // 41 AA (status) then 40 AA (battery 0..4): Arctis Pro Wireless 1038:1290
};
// The hidapi request buffer. step 0 = the battery / status request; Arctis 7 and Pro Wireless use
// step 0 for the link / status request and step 1 for the battery.
std::vector<uint8_t> ArctisHidapiRequest(ArctisVariant v, int step);
std::vector<uint8_t> BuildArctisRequest(ArctisVariant v, int step, size_t outLen);  // padded
// Arctis Pro Wireless status answer: view[0] 0x02 = headset offline, 0x04 = online.
bool DecodeArctisProStatus(Bytes view, bool& online);
// Arctis 7 link answer 06 14 xx: connected = xx == 0x03. False for any other frame.
bool DecodeArctis7Link(Bytes frame, bool& connected);
FrameDecode DecodeArctisStatus(ArctisVariant v, Bytes frame);

// ---- Corsair Void / Void Pro / Void Elite / HS70: output C9 64, input report 0x64 ---------------
std::vector<uint8_t> BuildCorsairVoidRequest(size_t outLen);
// [2] level (bit 7 = mic up), [4] status: 0 off, 1/2 on battery, 4/5 charging (level unreliable).
FrameDecode DecodeCorsairVoid(Bytes frame);

// ---- Corsair Bragi (Virtuoso XT/SE, Void Wireless V2, Virtuoso MAX, HS80 MAX, HS80 RGB events) ---
inline constexpr uint8_t kBragiTargetReceiver = 0x08;
inline constexpr uint8_t kBragiTargetHeadset = 0x09;
inline constexpr uint8_t kBragiPropBattery = 0x0F;   // tenths of a percent
inline constexpr uint8_t kBragiPropCharging = 0x10;  // 1 = charging
inline constexpr uint8_t kBragiPropHeartbeat = 0x12;
inline constexpr uint8_t kBragiPropFirmware = 0x13;
// GET property: 02 <target> 02 <prop>. A collection without report IDs gets a leading 0x00.
std::vector<uint8_t> BuildBragiGet(uint8_t target, uint8_t property, bool unnumberedOutput, size_t outLen);
enum class BragiReply : uint8_t { NotReply, Ok, Failed };
// Reply 01 <from headset> 02 <status> <value LE32>; fromHeadset = byte 1 == 0x01.
BragiReply DecodeBragiReply(Bytes frame, uint32_t& value, bool& fromHeadset);
int BragiTenthsToPercent(uint32_t tenths);  // -1 when out of 0..1000
// HS80 RGB Wireless pushes 03 01 01 0F 00 lo hi (level) and 03 01 01 10 00 flag (charging).
struct BragiEvent {
    int percent = -1;
    bool chargingKnown = false;
    bool charging = false;
};
bool DecodeBragiEvent(Bytes frame, BragiEvent& ev);

// ---- HyperX ------------------------------------------------------------------------------------
enum class HyperxVariant : uint8_t {
    None = 0,
    Alpha = 1,     // Cloud Alpha Wireless: 21 BB <cmd>
    Ngenuity = 2,  // Cloud Alpha 2 Wireless, Pulsefire Haste 2 family: 52 01 (link), 50 02 (battery)
    CloudII = 3,   // Cloud II Wireless (HP dongles): 06 FF BB <cmd>
    Flight = 4,    // Cloud Flight / Flight S: 21 FF 05 (voltage)
};
inline constexpr uint8_t kHyperxAlphaLink = 0x03;
inline constexpr uint8_t kHyperxAlphaBattery = 0x0B;
inline constexpr uint8_t kHyperxAlphaCharging = 0x0C;
inline constexpr uint8_t kHyperxCloudIIBattery = 0x02;
inline constexpr uint8_t kHyperxCloudIICharging = 0x03;
// Alpha: 21 xx <cmd> <value>. The reply code may also be 0x24 / 0x25 / 0x26 (link / battery / charging).
bool DecodeHyperxAlphaReply(Bytes frame, uint8_t cmd, uint8_t& value);
// NGENUITY: link answer 53 01 <linked>; battery answer 51 02 <pct> <chg> .. .. <mV lo> <mV hi>.
bool DecodeHyperxLink(Bytes frame, bool& linked);
FrameDecode DecodeHyperxBattery(Bytes frame);
bool IsHyperxWaking(Bytes frame);  // FF ... while the mouse wakes up
// Cloud II: 06 FF BB <cmd> ... — battery [7], charging [4] == 1.
bool DecodeHyperxCloudIIReply(Bytes frame, uint8_t cmd, uint8_t& value);
// Flight: 21 FF 05 <mV hi> <mV lo>; > 4107 mV = charging (level unknown).
FrameDecode DecodeHyperxFlight(Bytes frame);
int HyperxFlightMillivoltsToPercent(int millivolts);
// Cloud III / Cloud II Core push 66 <code> ...: battery (89/0D), charging (8A/0C), link (82/0B).
struct HyperxEvent {
    int percent = -1;
    bool chargingKnown = false;
    bool charging = false;
    bool linkKnown = false;
    bool linked = false;
};
bool DecodeHyperx66(Bytes frame, HyperxEvent& ev);

// ---- ASUS ROG (G-Helper protocol): 12 07 battery, Omni receiver pair list A0 --------------------
// Mouse answer <rid> 12 07 .. .. <level> .. .. .. .. <charging>; reportId 0x00 (own receiver) or 0x03 (Omni).
FrameDecode DecodeAsusMouse(Bytes frame, uint8_t reportId, bool steps);
// Omni keyboard answer 02 12 01 .. .. .. <level> .. .. <charging>; Falchion RX LP keeps the level at [11].
FrameDecode DecodeAsusOmniKeyboard(Bytes frame, bool levelAt11);
// Omni pair list 01 A0 ..: product IDs (LE) in 4-byte slots from byte 5, a zero ID ends the list.
bool DecodeAsusOmniPairs(Bytes frame, std::vector<uint16_t>& pids);
struct AsusModel {
    uint16_t pid;
    const wchar_t* name;
    uint16_t receiverPid;
    bool cable;
    bool steps;  // level 0..4 (x 25 %)
};
const AsusModel* FindAsusModel(uint16_t pid);
const wchar_t* AsusOmniKeyboardName(uint16_t pid);  // nullptr when the PID is not a known keyboard

// ---- Telink FF1C:0092 family (report 04, command 1A) -------------------------------------------
enum class Ff1cVariant : uint8_t {
    None = 0,
    EVision = 1,     // 04 <seq LE> 1A <vv>
    Cherry = 2,      // 04 <sum16 LE of [3..]> 1A 03 00 00 55
    Wlmouse4k = 3,   // 04 <CRC-16/MODBUS of [3..32) LE> 1A
};
uint16_t Crc16Modbus(Bytes data);
std::vector<uint8_t> BuildFf1cRequest(Ff1cVariant v, uint16_t seq, uint8_t vv, size_t outLen);
uint8_t EvisionVariantByte(uint16_t vid, uint16_t pid);  // 0x06 ATK / VGN, 0x02 Redragon mouse, else 0x00
// Answer 04 .. .. 1A .. 00 00 .. <level> <state>; EVision also echoes the sequence in [1..2].
FrameDecode DecodeFf1cReply(Ff1cVariant v, Bytes frame, uint16_t seq);

// ---- Machenike L7 Mix (feature report 0x51, command 06) ----------------------------------------
std::vector<uint8_t> BuildMachenikeRequest(size_t featLen);
// 51 06 .. .. 8A 24 4E FF .. .. <mode> <level> <charging>; mode bits 0-2 (1 receiver), bit 3 mouse linked.
FrameDecode DecodeMachenike(Bytes frame);

// ---- ROYUAN 3151:4011 (feature report 0, opcode F7) --------------------------------------------
std::vector<uint8_t> BuildRoyuanStatusRequest(size_t featLen);  // 00 F7 00 .. 00 <0xFF - sum>
FrameDecode DecodeRoyuanStatus(Bytes frame);  // keyboard level [2]; 0 = asleep

// ---- SinoWealth status query (Glorious, WLmouse): feature 00 00 00 02 02 00 83 ------------------
std::vector<uint8_t> BuildSinowealthQuery(size_t featLen);
enum class SinoState : uint8_t { Ignore, Awake, Waking, Asleep };
// Glorious: [1] status (A1/A2 awake, A0 waking, other Ax asleep), [6] 83, [7] charging, [8] level.
SinoState DecodeGloriousReply(Bytes frame, FrameDecode& out);
// WLmouse: the 83 marker is searched: r[i] 83, r[i-1] 00, r[i-2] 02, r[i-5] A1/A2; then charging, level.
FrameDecode DecodeWlmouseReply(Bytes frame);
// Glorious Model I 2 family pushes input report 06 FB <level> ...
FrameDecode DecodeGloriousI2(Bytes frame);
// Cable + receiver of one mouse share a key: the receiver PID (0 when the PID has no known pair).
uint16_t GloriousMergePid(uint16_t pid, bool& cable);
uint16_t WlmouseMergePid(uint16_t pid, bool& cable);

} // namespace tamado::wireless
