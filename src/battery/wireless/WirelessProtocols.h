#pragma once

// Pure protocol decoders and request builders of the 2.4 GHz / gamepad families (Wave 1).
// No <windows.h>: every function is unit-tested on real hex frames in tests/V11Stage2Tests.cpp.
//
// Strictly read-only: the builders produce only the documented read requests below; nothing
// here can produce a configuration, DFU, flash or mode command other than the G435 rev.2
// remote/local switch that its battery read requires.
//
// Protocol facts (byte offsets, checksums) were taken from public research and open projects
// with GPL-3.0-compatible licenses: Linux hid-playstation (GPL-2.0+), OpenRazer (GPL-2.0+),
// Solaar (GPL-2.0+), Logitech HID++ 2.0 specification, krisgfx9/ferloom Wireless-Device-Battery-
// Monitor (GPL-3.0), ushineko/sanshoku (MIT), xx12ek/aula-f99-pro-hub (MIT), DsGrilo/G435-Battery-
// app (MIT), grivia0/ATKsoft (MIT). This file is a clean-room implementation; no code was copied.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "battery/BatteryTypes.h"

namespace tamado::wireless {

using Bytes = std::span<const uint8_t>;

enum class LinkTransport : uint8_t { Receiver, Cable, Bluetooth };

enum class FrameResult : uint8_t {
    Ignore,   // not a battery frame of this family (other report, bad checksum, echo, junk)
    Asleep,   // a valid frame that says "device off / out of range / no measurement": never 0%
    Reading,  // a battery measurement
};

struct DecodedBattery {
    int percent = -1;  // 0..100, -1 = level unknown (charging on a cable, unknown marker)
    bool charging = false;
    bool full = false;
    BatteryAccuracy accuracy = BatteryAccuracy::Exact;
    int millivolts = 0;
    LinkTransport transport = LinkTransport::Receiver;
    uint16_t embeddedPid = 0;  // Rapoo nRF54L: the mouse PID inside the frame (receiver + cable merge)
    uint8_t modelId = 0;       // Beken: model byte of the status frame
};

struct FrameDecode {
    FrameResult result = FrameResult::Ignore;
    DecodedBattery battery;
};

// Common Li-Po curve (13 points, 3500 mV = 0 %, 4186 mV = 100 %), linear between points.
int LipoMillivoltsToPercent(int millivolts);

// ---- 1. Beken / Xenta (1D57:FA60/FA61/FA55/FA65), strictly passive ---------------------------
// Status frame 03 <model> 40|41 <state> <level>; state 01 = on battery.
FrameDecode DecodeBekenFrame(Bytes frame);

// ---- 2. CompX 17-byte (Report 0x08) and the Areson split variant (25A7:FA07/FA08) -------------
inline constexpr size_t kCompxFrameLen = 17;
inline constexpr uint8_t kCompxCmdConnect = 0x03;
inline constexpr uint8_t kCompxCmdPower = 0x04;
std::array<uint8_t, kCompxFrameLen> BuildCompxRequest(uint8_t command);  // sum of 17 bytes == 0x55
bool IsCompxChecksumValid(Bytes frame);
// 08 03 ... : byte 6 == 1 connected. Returns false when the frame is not a valid connect answer.
bool DecodeCompxConnect(Bytes frame, bool& connected);
// 08 04 ... : byte 6 percent (or 0..10 steps when scaleX10), byte 7 charging, bytes 8..9 mV (BE).
FrameDecode DecodeCompxPower(Bytes frame, bool scaleX10);

// ---- 3a. CompX keyboards (Report 0x13, command 0x4A, 20 bytes, sum & 0xFF in the last byte) --
inline constexpr size_t kCompxKbFrameLen = 20;
std::array<uint8_t, kCompxKbFrameLen> BuildCompxKbRequest();
// Answer: r[5] level 1..100, r[6] state (0x01 on battery, 0x1x on the cable: charging, level unknown).
FrameDecode DecodeCompxKbFrame(Bytes frame);

// ---- 3b. SONiX / Microdia keyboards (05AC:024F with FF60:0061, 0C45:FEFE) ----------------------
inline constexpr size_t kSonixFrameLen = 33;  // report ID 0 + 32
std::array<uint8_t, kSonixFrameLen> BuildSonixRequest();  // 00 20 01 ... sum(1..31) at [32]
// Answer 20 01 00 LEVEL (with or without the leading report ID 0). LEVEL 0 = keyboard off.
FrameDecode DecodeSonixFrame(Bytes frame);

// ---- 4. Logitech G435 rev.2 (046D:0ADF, Holtek bridge, 65-byte output, CRC-16/XMODEM) ---------
// Only four steps are ever sent: bridge power saving off (0x85 01), remote mode (E1 01),
// OTA battery voltage (0x31), local mode (E1 00). Never anything else: the bridge also accepts
// DFU / VID:PID commands.
inline constexpr size_t kG435FrameLen = 65;
uint16_t Crc16Xmodem(Bytes data);
std::array<uint8_t, kG435FrameLen> BuildG435PowerSavingOff();
std::array<uint8_t, kG435FrameLen> BuildG435SetMode(uint8_t transmission, bool remote);
std::array<uint8_t, kG435FrameLen> BuildG435OtaBattery(uint8_t transmission);
uint8_t NextG435Transmission(uint8_t current);  // 1..127
// GET_INPUT_REPORT answer after each command: [0] report ID 0, [1] 'O' = accepted, 'F' = failed.
bool IsG435Ack(Bytes report);
// Input report with the OTA answer: 00 | size | 'P' 'I' type seq ts(4) len(2) | 06 TR|80 00 mV_lo mV_hi.
// Returns millivolts or -1.
int DecodeG435OtaMillivolts(Bytes report, uint8_t transmission);
int G435MillivoltsToPercent(int millivolts);

// ---- 5. Razer HyperSpeed (0x1532): 90-byte feature report, 91 bytes with report ID 0 ----------
inline constexpr size_t kRazerReportLen = 91;
inline constexpr uint8_t kRazerClassPower = 0x07;
inline constexpr uint8_t kRazerCmdBatteryLevel = 0x80;
inline constexpr uint8_t kRazerCmdChargingStatus = 0x84;
inline constexpr std::array<uint8_t, 5> kRazerTransactionIds = {0x1F, 0x3F, 0xFF, 0x08, 0x9F};
enum class RazerStatus : uint8_t { New = 0, Busy = 1, Ok = 2, Fail = 3, Timeout = 4, Unsupported = 5 };
std::array<uint8_t, kRazerReportLen> BuildRazerRequest(uint8_t transactionId, uint8_t commandId);
// Validates report ID, status, transaction echo, class 0x07 + command echo and the XOR of body[2..87].
// Returns false for foreign answers (e.g. RGB class 0x0F of a running Synapse). On true, status is set
// and value = arguments[1] (only meaningful for RazerStatus::Ok).
bool DecodeRazerResponse(Bytes report, uint8_t transactionId, uint8_t commandId, RazerStatus& status, uint8_t& value);
int RazerRawToPercent(uint8_t raw);  // round(raw * 100 / 255)

// ---- 6. Rapoo (0x24AE), strictly passive: legacy BB B0 and nRF54L report 0x07 ------------------
FrameDecode DecodeRapooFrame(Bytes frame);

// ---- 7. Sony DualSense / DualShock 4 (0x054C), strictly passive ------------------------------
enum class SonyModel : uint8_t { Unknown, DualSense, DualShock4, DualShock4Dongle };
SonyModel SonyModelFromPid(uint16_t pid);
// USB report 0x01 (64 B) / BT 0x31 (DualSense) or 0x11 (DualShock 4). Over Bluetooth the short
// report 0x01 (no battery until a feature read we never send) is ignored: Windows pads it to the
// collection length, so the transport decides which report ID carries the battery byte.
FrameDecode DecodeSonyFrame(Bytes frame, SonyModel model, bool bluetooth);

// ---- 8. Xbox / GIP via Windows.Gaming.Input and XInput ------------------------------------
int XInputBatteryLevelToPercent(uint8_t level);  // EMPTY/LOW/MEDIUM/FULL -> 5/20/55/100, else -1
int CapacityToPercent(int remaining, int fullCharge);  // WGI BatteryReport, -1 when invalid

// ---- 9. Standard USB HID battery (0x06:0x20, 0x85:0x66) -------------------------------------
int ScaleHidBatteryValue(int32_t value, int32_t logicalMin, int32_t logicalMax);  // -1 when invalid
// UPS / power devices (Power Device 0x84, Battery System 0x85 top-level collections) are never read.
bool IsPowerDeviceCollection(uint16_t usagePage);

} // namespace tamado::wireless
