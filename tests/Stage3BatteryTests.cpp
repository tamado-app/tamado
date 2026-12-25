#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "app/ConfigStore.h"
#include "battery/BatteryForecast.h"
#include "battery/BatteryRegistry.h"
#include "battery/HidppProtocol.h"

namespace {

using namespace tamado;

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

void TestHelpers() {
    Expect(NormalizeContainerId(L"  {ABCDEF01-2345-6789-ABCD-EF0123456789} ") ==
               L"{abcdef01-2345-6789-abcd-ef0123456789}",
           "NormalizeContainerId lowercase + trim");
    Expect(NormalizeContainerId(L"abcdef01-2345-6789-abcd-ef0123456789") ==
               L"{abcdef01-2345-6789-abcd-ef0123456789}",
           "NormalizeContainerId adds braces");
    Expect(NormalizeContainerId(L"{00000000-0000-0000-0000-000000000000}").empty(),
           "Zero GUID becomes empty");
    Expect(NormalizeContainerId(L"not-a-guid").empty(),
           "Invalid GUID becomes empty");

    Expect(InferDeviceCategory(L"MX Master 3S") == DeviceCategory::Mouse, "Infer mouse");
    Expect(InferDeviceCategory(L"Keychron K2 Keyboard") == DeviceCategory::Keyboard, "Infer keyboard");
    Expect(InferDeviceCategory(L"Sony WH-1000XM5") == DeviceCategory::Headset, "Infer headset");
    Expect(InferDeviceCategory(L"Xbox Wireless Controller") == DeviceCategory::Controller, "Infer controller");
    Expect(InferDeviceCategory(L"AULA-F75 5.0 KB") == DeviceCategory::Keyboard, "Infer KB keyboard");
    Expect(InferDeviceCategory(L"Mifa_A90") == DeviceCategory::Headset, "Infer Mifa audio speaker/headset");
    Expect(InferDeviceCategory(L"Unknown Gadget") == DeviceCategory::Other, "Infer other");

    // Bluetooth Classic Class of Device (CoD) recognition
    Expect(InferDeviceCategoryFromBluetoothCod(0x240404u) == DeviceCategory::Headset, "CoD wearable headset (Mifa_A90 / UGREEN)");
    Expect(InferDeviceCategoryFromBluetoothCod(0x240418u) == DeviceCategory::Headset, "CoD headphones (AirPods)");
    Expect(InferDeviceCategoryFromBluetoothCod(0x240414u) == DeviceCategory::Headset, "CoD loudspeaker");
    Expect(InferDeviceCategoryFromBluetoothCod(0x002580u) == DeviceCategory::Mouse, "CoD peripheral mouse");
    Expect(InferDeviceCategoryFromBluetoothCod(0x002540u) == DeviceCategory::Keyboard, "CoD peripheral keyboard");
    Expect(InferDeviceCategoryFromBluetoothCod(0x002508u) == DeviceCategory::Controller, "CoD peripheral gamepad");

    // BLE GAP Appearance recognition
    Expect(InferDeviceCategoryFromBleAppearance(0x03C1u) == DeviceCategory::Keyboard, "BLE Appearance keyboard");
    Expect(InferDeviceCategoryFromBleAppearance(0x03C2u) == DeviceCategory::Mouse, "BLE Appearance mouse");
    Expect(InferDeviceCategoryFromBleAppearance(0x03C4u) == DeviceCategory::Controller, "BLE Appearance gamepad");
    Expect(InferDeviceCategoryFromBleAppearance(0x0841u) == DeviceCategory::Headset, "BLE Appearance audio sink");
    Expect(InferDeviceCategoryFromBleAppearance(0x0941u) == DeviceCategory::Headset, "BLE Appearance wearable audio");

    // BLE GATT charging parsers (0x2A1A Battery Power State & 0x2BED Battery Level Status)
    bool chg = false;
    const uint8_t psCharging[1] = {0x3B}; // bits 4..5 = 11 (charging)
    const uint8_t psNotCharging[1] = {0x2F}; // bits 4..5 = 10 (not charging)
    const uint8_t psUnknown[1] = {0x03}; // bits 4..5 = 00 (unknown)
    Expect(ParseBleBatteryPowerState2A1A(psCharging, 1, chg) && chg, "0x2A1A charging");
    Expect(ParseBleBatteryPowerState2A1A(psNotCharging, 1, chg) && !chg, "0x2A1A not charging");
    Expect(!ParseBleBatteryPowerState2A1A(psUnknown, 1, chg), "0x2A1A unknown returns false");

    const uint8_t blsCharging[3] = {0x00, 0x23, 0x00}; // powerState bits 5..6 = 01 (charging)
    const uint8_t blsDischarging[3] = {0x00, 0x41, 0x00}; // powerState bits 5..6 = 10 (discharging)
    Expect(ParseBleBatteryLevelStatus2BED(blsCharging, 3, chg) && chg, "0x2BED charging");
    Expect(ParseBleBatteryLevelStatus2BED(blsDischarging, 3, chg) && !chg, "0x2BED discharging");

    Expect(ShortenBatteryDeviceName(L"WH-1000XM5 Hands-Free AG Audio") == L"WH-1000XM5",
           "Shorten Hands-Free suffix");
    Expect(ShortenBatteryDeviceName(L"MX Master 3S LE") == L"MX Master 3S",
           "Shorten LE suffix");
    Expect(ShortenBatteryDeviceName(L"AirPods(IK) - Find My") == L"AirPods(IK)",
           "Shorten - Find My suffix");
    Expect(ShortenBatteryDeviceName(L"AirPods Pro — Find My") == L"AirPods Pro",
           "Shorten em-dash Find My suffix");
    Expect(ShortenBatteryDeviceName(L"AirPods - Find My LE") == L"AirPods",
           "Shorten combined Find My + LE suffix");
    Expect(FormatBatteryTransport(BatterySource::BluetoothLe) == L"Bluetooth" &&
               FormatBatteryTransport(BatterySource::AppleBle) == L"Bluetooth" &&
               FormatBatteryTransport(BatterySource::LogitechBle) == L"Bluetooth" &&
               FormatBatterySource(BatterySource::LogitechBle) == L"Logitech BLE" &&
               FormatBatteryTransport(BatterySource::LogitechHidpp) == L"2.4 ГГц" &&
               FormatBatteryTransport(BatterySource::Receiver24) == L"2.4 ГГц" &&
               FormatBatteryTransport(BatterySource::HidStandard) == L"USB",
           "Human transport labels hide BLE / HID++ jargon");
    const auto parsedParts = ParseBatteryPartsString(L"Л 80 · П 70 · Кейс 40");
    Expect(parsedParts.size() == 3 && parsedParts[0].label == L"Л" && parsedParts[0].percent == 80 &&
               parsedParts[1].label == L"П" && parsedParts[1].percent == 70 &&
               parsedParts[2].label == L"Кейс" && parsedParts[2].percent == 40,
           "ParseBatteryPartsString parses composite parts");
    BatterySnapshot customSnap;
    BatteryDeviceView d1; d1.id = L"dev1"; d1.name = L"F98Pro V3 Dongle"; d1.shortName = d1.name;
    BatteryDeviceView d2; d2.id = L"dev2"; d2.containerId = L"{cid2}"; d2.name = L"MX Keys Mini B"; d2.shortName = d2.name;
    customSnap.devices = {d1, d2};
    ApplyCustomBatteryNames(customSnap, {{L"dev1", L"  Моя клавиатура  "}, {L"{cid2}", L"MX Keys"}});
    Expect(customSnap.devices[0].shortName == L"Моя клавиатура" && customSnap.devices[0].isRenamed &&
               customSnap.devices[0].name == L"F98Pro V3 Dongle" &&
               customSnap.devices[1].shortName == L"MX Keys" && customSnap.devices[1].isRenamed,
           "ApplyCustomBatteryNames sets display name while preserving raw hardware name");
}

void TestRegistryMergeAndFreshness() {
    BatteryRegistry reg;
    const int64_t t0 = 10000;

    // 1. Слияние по ContainerId: Classic (Coarse) + Logitech HID++ (Exact) -> одно устройство с HID++
    BatteryReading classicMouse;
    classicMouse.id = L"{11111111-1111-1111-1111-111111111111}";
    classicMouse.containerId = L"{11111111-1111-1111-1111-111111111111}";
    classicMouse.name = L"HID-compliant mouse";
    classicMouse.category = DeviceCategory::Mouse;
    classicMouse.accuracy = BatteryAccuracy::Coarse;
    classicMouse.percent = 80;
    classicMouse.isConnected = true;
    classicMouse.hasBatteryReport = true;
    classicMouse.updatedAtUnixSec = t0;

    BatteryReading logiMouse;
    logiMouse.id = L"{11111111-1111-1111-1111-111111111111}";
    logiMouse.containerId = L"{11111111-1111-1111-1111-111111111111}";
    logiMouse.name = L"MX Master 3S";
    logiMouse.category = DeviceCategory::Mouse;
    logiMouse.accuracy = BatteryAccuracy::Exact;
    logiMouse.percent = 77;
    logiMouse.isConnected = true;
    logiMouse.hasBatteryReport = true;
    logiMouse.updatedAtUnixSec = t0;

    reg.ReplaceSourceReadings(BatterySource::BluetoothClassic, {classicMouse}, t0);
    reg.ReplaceSourceReadings(BatterySource::LogitechHidpp, {logiMouse}, t0);

    // 2. Два слота на одном ресивере без ContainerId остаются разными устройствами
    BatteryReading slot1;
    slot1.id = L"logitech:recv1:slot1";
    slot1.name = L"G Pro X Superlight";
    slot1.category = DeviceCategory::Mouse;
    slot1.accuracy = BatteryAccuracy::Exact;
    slot1.percent = 15; // low!
    slot1.isConnected = true;
    slot1.hasBatteryReport = true;
    slot1.updatedAtUnixSec = t0;

    BatteryReading slot2;
    slot2.id = L"logitech:recv1:slot2";
    slot2.name = L"G915 TKL";
    slot2.category = DeviceCategory::Keyboard;
    slot2.accuracy = BatteryAccuracy::Exact;
    slot2.percent = 90;
    slot2.isCharging = true;
    slot2.isConnected = true;
    slot2.hasBatteryReport = true;
    slot2.updatedAtUnixSec = t0;

    // 3. Устройство Classic без данных о заряде
    BatteryReading noDataHeadset;
    noDataHeadset.id = L"{22222222-2222-2222-2222-222222222222}";
    noDataHeadset.containerId = L"{22222222-2222-2222-2222-222222222222}";
    noDataHeadset.name = L"Bose QC45";
    noDataHeadset.category = DeviceCategory::Headset;
    noDataHeadset.isConnected = true;
    noDataHeadset.hasBatteryReport = false;
    noDataHeadset.percent = -1;

    reg.ReplaceSourceReadings(BatterySource::BluetoothClassic, {classicMouse, noDataHeadset}, t0);
    reg.ReplaceSourceReadings(BatterySource::LogitechHidpp, {logiMouse, slot1, slot2}, t0);

    const BatterySnapshot snap = reg.BuildSnapshot(t0 + 10, 600, 20, false);
    Expect(snap.devices.size() == 4, "Expected 4 merged devices");
    Expect(snap.devices[0].id == L"logitech:recv1:slot1", "Low battery mouse sorted first");
    Expect(snap.devices[0].isLow, "15% not charging should be isLow");

    bool foundMerged = false;
    bool foundNoData = false;
    for (const auto& d : snap.devices) {
        if (d.containerId == L"{11111111-1111-1111-1111-111111111111}") {
            foundMerged = true;
            Expect(d.source == BatterySource::LogitechHidpp, "Merged prefers LogitechHidpp");
            Expect(d.percent == 77, "Merged uses exact percent");
            Expect(d.shortName == L"MX Master 3S", "Merged prefers non-generic name");
            Expect(d.freshness == BatteryFreshness::Fresh, "Freshness is Fresh");
        }
        if (d.containerId == L"{22222222-2222-2222-2222-222222222222}") {
            foundNoData = true;
            Expect(d.freshness == BatteryFreshness::NoData, "NoData device marked NoData");
            Expect(d.percent == -1, "NoData percent is -1");
        }
    }
    Expect(foundMerged, "Merged container device found");
    Expect(foundNoData, "NoData device found");

    // PickCapsuleBatteries: максимум 2, без NoData, приоритет isLow
    const auto capsule = PickCapsuleBatteries(snap.devices, 2);
    Expect(capsule.size() == 2, "PickCapsuleBatteries returns max 2");
    Expect(capsule[0].id == L"logitech:recv1:slot1", "Capsule item 0 is low battery mouse");

    // Проверка Stale после 700 секунд
    const BatterySnapshot staleSnap = reg.BuildSnapshot(t0 + 700, 600, 20, false);
    Expect(staleSnap.devices[0].freshness == BatteryFreshness::Stale, "Becomes Stale after 600s");
}

void TestHidppProtocol() {
    const auto req20 = hidpp::BuildHidpp20Request(0xFF, 0x05, 0x01, hidpp::kSoftwareId);
    Expect(hidpp::kSoftwareId == 0x09 &&
               req20[0] == 0x11 && req20[1] == 0xFF && req20[2] == 0x05 && req20[3] == 0x19,
           "HID++ 2.0 request header uses free sw_id 0x09");

    const auto req10 = hidpp::BuildHidpp10ReadRegister(0x02, 0x07);
    Expect(req10[0] == 0x10 && req10[1] == 0x02 && req10[2] == 0x81 && req10[3] == 0x07,
           "HID++ 1.0 read register header");

    uint8_t otherSwResp[20] = {0x11, 0xFF, 0x05, 0x11, 65, 0, 0};
    Expect(!hidpp::IsMatchingHidpp20Response(otherSwResp, 20, 0xFF, 0x05, 0x01, hidpp::kSoftwareId),
           "Ignore G HUB / other softwareId response");

    uint8_t myResp[20] = {0x11, 0xFF, 0x05, 0x19, 65, 0, 1};
    Expect(hidpp::IsMatchingHidpp20Response(myResp, 20, 0xFF, 0x05, 0x01, hidpp::kSoftwareId),
           "Match our softwareId response");

    // BLE direct channel: some Logitech BLE devices reply with deviceIndex 0x00 to a 0xFF request.
    uint8_t bleZeroResp[20] = {0x11, 0x00, 0x05, 0x19, 72, 0, 1};
    Expect(!hidpp::IsMatchingHidpp20Response(bleZeroResp, 20, 0xFF, 0x05, 0x01, hidpp::kSoftwareId, false),
           "Non-BLE does not accept deviceIndex 0x00 for 0xFF");
    Expect(hidpp::IsMatchingHidpp20Response(bleZeroResp, 20, 0xFF, 0x05, 0x01, hidpp::kSoftwareId, true),
           "Confirmed BLE accepts deviceIndex 0x00 for 0xFF");
    Expect(!hidpp::IsMatchingHidpp20Response(bleZeroResp, 20, 0x01, 0x05, 0x01, hidpp::kSoftwareId, true),
           "Receiver slot 0x01 never accepts deviceIndex 0x00");

    // FEATURE_SET (0x0001) fn 1 reverse verification.
    uint8_t fsResp[20] = {0x11, 0x00, 0x01, 0x19, 0x10, 0x04, 0x00, 0x03};
    uint16_t confirmedFeat = 0;
    Expect(hidpp::ParseFeatureSetId0001(fsResp, 20, confirmedFeat) && confirmedFeat == 0x1004,
           "Parse 0x0001 getFeatureID");

    hidpp::HidppBatteryInfo info;
    Expect(hidpp::ParseUnifiedBattery1004(myResp, 20, info), "Parse 0x1004");
    Expect(info.valid && info.percent == 65 && info.isCharging && info.accuracy == BatteryAccuracy::Exact,
           "0x1004 exact 65% charging");

    // 0x1004 chargingStatus: 2=slow charge (charging), 3=full (charging), 4=error (NOT charging), 5=invalid.
    uint8_t resp1004Err[20] = {0x11, 0xFF, 0x05, 0x19, 50, 0x04, 4};
    Expect(hidpp::ParseUnifiedBattery1004(resp1004Err, 20, info) && info.percent == 50 && !info.isCharging,
           "0x1004 status 4 (charging error) is not charging");
    uint8_t resp1004Invalid[20] = {0x11, 0xFF, 0x05, 0x19, 50, 0x04, 5};
    Expect(!hidpp::ParseUnifiedBattery1004(resp1004Invalid, 20, info),
           "0x1004 status >= 5 is invalid");

    uint8_t resp1004Coarse[20] = {0x11, 0x01, 0x04, 0x19, 0, 0x04, 0};
    Expect(hidpp::ParseUnifiedBattery1004(resp1004Coarse, 20, info), "Parse 0x1004 coarse flags");
    Expect(info.percent == 60 && !info.isCharging && info.accuracy == BatteryAccuracy::Coarse,
           "0x1004 coarse good=60%");

    uint8_t resp1000[20] = {0x11, 0x01, 0x03, 0x09, 42, 40, 0};
    Expect(hidpp::ParseBatteryLevelStatus1000(resp1000, 20, info), "Parse 0x1000");
    Expect(info.percent == 42 && !info.isCharging, "0x1000 42%");

    uint8_t resp1000ChgZero[20] = {0x11, 0xFF, 0x03, 0x09, 0, 0, 1};
    Expect(!hidpp::ParseBatteryLevelStatus1000(resp1000ChgZero, 20, info),
           "0x1000 level == 0 while charging means unknown, never 0%");

    uint8_t resp1001[20] = {0x11, 0x01, 0x02, 0x09, 0x0F, 0x50, 0x80}; // 3920 mV, charging
    Expect(hidpp::ParseBatteryVoltage1001(resp1001, 20, info), "Parse 0x1001 Li-Ion");
    Expect(info.percent >= 65 && info.percent <= 80 && info.isCharging && info.accuracy == BatteryAccuracy::Coarse,
           "0x1001 Li-Ion voltage range + charging");
    uint8_t resp1001NotChg[20] = {0x11, 0x01, 0x02, 0x09, 0x0F, 0x50, 0x82}; // ext power, not charging (2)
    Expect(hidpp::ParseBatteryVoltage1001(resp1001NotChg, 20, info) && !info.isCharging,
           "0x1001 flags 0x82 (ext power, not charging) is not charging");

    uint8_t resp10_07[7] = {0x10, 0x01, 0x81, 0x07, 5, 0x21, 0};
    Expect(hidpp::ParseHidpp10BatteryStatus07(resp10_07, 7, info), "Parse HID++ 1.0 0x07");
    Expect(info.percent == 55 && info.isCharging, "HID++ 1.0 0x07 55% charging");

    uint8_t resp10_0D[7] = {0x10, 0x01, 0x81, 0x0D, 83, 0, 0x00};
    Expect(hidpp::ParseHidpp10BatteryMileage0D(resp10_0D, 7, info), "Parse HID++ 1.0 0x0D");
    Expect(info.percent == 83 && !info.isCharging && info.accuracy == BatteryAccuracy::Exact,
           "HID++ 1.0 0x0D 83% exact");

    uint8_t err20[20] = {0x11, 0x02, 0xFF, 0x00, 0x00, 0x08, 0};
    uint8_t errCode = 0;
    Expect(hidpp::IsHidppErrorForDevice(err20, 20, 0x02, errCode) && errCode == 0x08,
           "Detect HID++ 2.0 error");

    // Request-scoped error matching: ignore Logi Options+ errors, catch our own even in short 0x10 form or BLE 0x00.
    uint8_t otherAppErr[20] = {0x11, 0xFF, 0xFF, 0x05, 0x1D, 0x09, 0}; // G HUB sw_id 0xD
    Expect(!hidpp::IsHidpp20ErrorForRequest(otherAppErr, 20, 0xFF, 0x05, 0x01, hidpp::kSoftwareId, errCode, true),
           "Ignore G HUB / Logi Options+ HID++ 2.0 error");
    uint8_t ourShortBleErr[7] = {0x10, 0x00, 0xFF, 0x05, 0x19, 0x09, 0};
    Expect(hidpp::IsHidpp20ErrorForRequest(ourShortBleErr, 7, 0xFF, 0x05, 0x01, hidpp::kSoftwareId, errCode, true) &&
               errCode == 0x09,
           "Match our own BLE HID++ 2.0 error even in short 0x10 report with devIdx 0x00");

    // Passive BLE frame decoding: broadcast, snooped Logi Options+ reply, reject get_capabilities (Solaar #3230), wake events.
    hidpp::UnifiedBatteryCaps exactCaps{true, 0x0F, true};
    uint8_t broadcast1004[20] = {0x11, 0x00, 0x06, 0x00, 84, 0x04, 1}; // fn=0, sw=0 broadcast -> 84% charging
    auto pf = hidpp::ParsePassiveHidpp20Frame(
        broadcast1004, 20, 0xFF, true, hidpp::HidppBatteryFeature::Unified1004, 0x06, exactCaps, 0x04);
    Expect(pf.valid && pf.isBroadcast && pf.battery.percent == 84 && pf.battery.isCharging,
           "Passive 0x1004 broadcast parsed on BLE devIdx 0x00");

    uint8_t logiOptReply[20] = {0x11, 0xFF, 0x06, 0x13, 81, 0x04, 0}; // fn=1, sw=3 snooped status
    pf = hidpp::ParsePassiveHidpp20Frame(
        logiOptReply, 20, 0xFF, true, hidpp::HidppBatteryFeature::Unified1004, 0x06, exactCaps, 0x04);
    Expect(pf.valid && !pf.isBroadcast && pf.battery.percent == 81 && !pf.battery.isCharging,
           "Snooped 0x1004 fn=1 status reply from Logi Options+ parsed safely");

    uint8_t openRgbCapsReply[20] = {0x11, 0xFF, 0x06, 0x07, 0x0F, 0x03, 0}; // fn=0, sw=7 get_capabilities (Solaar #3230!)
    pf = hidpp::ParsePassiveHidpp20Frame(
        openRgbCapsReply, 20, 0xFF, true, hidpp::HidppBatteryFeature::Unified1004, 0x06, exactCaps, 0x04);
    Expect(!pf.valid && !pf.isWakeEvent,
           "Reject 0x1004 fn=0 get_capabilities reply (prevents false 15% from 0F 03)");

    uint8_t wake1D4B[20] = {0x11, 0x00, 0x04, 0x00, 0x01, 0x01, 0x01};
    pf = hidpp::ParsePassiveHidpp20Frame(
        wake1D4B, 20, 0xFF, true, hidpp::HidppBatteryFeature::Unified1004, 0x06, exactCaps, 0x04);
    Expect(!pf.valid && pf.isWakeEvent, "Detect 0x1D4B WirelessDeviceStatus reconnect wake event");

    // Sleep protection policy: zero wake when user idle >= 30s, 10 min normal cadence, 15 min sleep backoff.
    Expect(!hidpp::BlePollPolicy::CanSendActivePoll(true, 30000, 100000, 0, true),
           "BLE active poll blocked when user idle >= 30s (even on forceRefresh)");
    Expect(!hidpp::BlePollPolicy::CanSendActivePoll(false, 1000, 100000, 0, true),
           "BLE active poll blocked when activeAllowed is false");
    Expect(hidpp::BlePollPolicy::CanSendActivePoll(true, 5000, 100000, 100000, false),
           "BLE active poll allowed when user active < 30s and interval elapsed");
    Expect(hidpp::BlePollPolicy::NextPollAfterSuccess(1000) == 1000 + 10ULL * 60 * 1000,
           "BLE control poll interval is 10 min after success");
    Expect(hidpp::BlePollPolicy::NextPollAfterTimeout(1000) == 1000 + 15ULL * 60 * 1000,
           "BLE sleep backoff is 15 min after timeout");
}

void TestLogitechBleMergeAndForecast() {
    BatteryRegistry reg;
    const int64_t t0 = 50000;
    const std::wstring cid = L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";

    BatteryReading gattMouse;
    gattMouse.id = cid;
    gattMouse.containerId = cid;
    gattMouse.name = L"MX Master 3S";
    gattMouse.category = DeviceCategory::Mouse;
    gattMouse.source = BatterySource::BluetoothLe;
    gattMouse.accuracy = BatteryAccuracy::Coarse;
    gattMouse.percent = 80;
    gattMouse.isCharging = false;
    gattMouse.isConnected = true;
    gattMouse.hasBatteryReport = true;
    gattMouse.updatedAtUnixSec = t0;

    BatteryReading logiBleMouse;
    logiBleMouse.id = cid;
    logiBleMouse.containerId = cid;
    logiBleMouse.name = L"MX Master 3S";
    logiBleMouse.category = DeviceCategory::Mouse;
    logiBleMouse.source = BatterySource::LogitechBle;
    logiBleMouse.accuracy = BatteryAccuracy::Exact;
    logiBleMouse.percent = 78;
    logiBleMouse.isCharging = true;
    logiBleMouse.isConnected = true;
    logiBleMouse.hasBatteryReport = true;
    logiBleMouse.updatedAtUnixSec = t0 + 5;

    reg.ReplaceSourceReadings(BatterySource::BluetoothLe, {gattMouse}, t0);
    reg.ReplaceSourceReadings(BatterySource::LogitechBle, {logiBleMouse}, t0 + 5);

    const BatterySnapshot snap = reg.BuildSnapshot(t0 + 10, 600, 20, false);
    Expect(snap.devices.size() == 1, "LogitechBle merges with BluetoothLe by ContainerId (no duplicate)");
    Expect(snap.devices[0].source == BatterySource::LogitechBle &&
               snap.devices[0].percent == 78 && snap.devices[0].isCharging &&
               FormatBatteryTransport(snap.devices[0].source) == L"Bluetooth",
           "Merged LogitechBle wins over BluetoothLe and displays Bluetooth transport");
}

void TestFourDevicePriority() {
    std::vector<BatteryDeviceView> devices;
    for (int i = 0; i < 5; ++i) {
        BatteryDeviceView device;
        device.id = std::to_wstring(i); device.name = L"Устройство " + device.id;
        device.percent = 70-i; device.isConnected = true; device.freshness = BatteryFreshness::Fresh;
        devices.push_back(device);
    }
    const std::vector<std::wstring> priority{L"4", L"3", L"2", L"1", L"0"};
    auto picked = PickCapsuleBatteries(devices, 4, priority);
    Expect(picked.size() == 4 && picked[0].id == L"4" && picked[3].id == L"1", "Four visible devices obey the saved priority");
    devices[4].percent = 100;
    picked = PickCapsuleBatteries(devices, 4, priority);
    Expect(picked[0].id == L"4", "A changed percentage does not shuffle capsule positions");
    devices[0].isLow = true; devices[0].percent = 8;
    picked = PickCapsuleBatteries(devices, 4, priority);
    Expect(picked[0].id == L"0" && picked[1].id == L"4", "Low battery gets attention before the saved order");
}

void TestConfigBatteriesRoundTrip() {
    UserConfig orig;
    orig.batteriesEnabled = true;
    orig.batteriesShowInCapsule = false;
    orig.batteriesShowInPopup = true;
    orig.logitechHidppEnabled = false;
    orig.batteryLowThreshold = 15;

    const std::string json = SerializeConfigJson(orig);
    UserConfig loaded;
    Expect(ParseConfigJson(json, loaded), "Parse config with batteries");
    Expect(loaded.batteriesEnabled == true, "batteriesEnabled");
    Expect(loaded.batteriesShowInCapsule == false, "batteriesShowInCapsule");
    Expect(loaded.batteriesShowInPopup == true, "batteriesShowInPopup");
    Expect(loaded.logitechHidppEnabled == false, "logitechHidppEnabled");
    Expect(loaded.batteryLowThreshold == 15, "batteryLowThreshold");

    // Обратная совместимость со старым JSON без секции batteries
    const std::string legacyJson = R"({"appearance":{"style":"win11_hybrid"},"placement":{"mode":"right_adaptive"}})";
    UserConfig legacyLoaded;
    Expect(ParseConfigJson(legacyJson, legacyLoaded), "Parse legacy config");
    Expect(legacyLoaded.batteriesEnabled == true && legacyLoaded.batteryLowThreshold == 20,
           "Legacy config keeps battery defaults");
}

void TestBatteryForecastModel() {
    BatteryForecastModel model;
    BatteryDeviceView headset;
    headset.id = L"bt-headset-1";
    headset.containerId = L"{11111111-2222-3333-4444-555555555555}";
    headset.name = L"UGREEN HiTune Max5c";
    headset.category = DeviceCategory::Headset;
    headset.isConnected = true;
    headset.isCharging = false;
    headset.percent = 80;

    BatterySnapshot snap;
    snap.devices = {headset};
    const BatteryActivityContext audioOn{true, true};
    int64_t t = 100000;

    // Helper simulating realistic 180-second polls over an elapsed duration.
    auto advanceTime = [&](int totalSec, const BatteryActivityContext& act) {
        int remaining = totalSec;
        while (remaining > 180) {
            t += 180;
            remaining -= 180;
            model.ObserveSnapshot(snap, t, act, 900);
        }
        if (remaining > 0) {
            t += remaining;
        }
    };

    // 1. First step after connect must be ignored (boundary sync).
    model.ObserveSnapshot(snap, t, audioOn);
    advanceTime(600, audioOn);
    snap.devices[0].percent = 79;
    model.ObserveSnapshot(snap, t, audioOn);
    Expect(model.Models().empty(), "First drop after connect must not record a transition");

    // 2. Feed 5 clean active drops: 1% every 18 minutes (3.33%/hr) with 3-min polls.
    for (int i = 0; i < 5; ++i) {
        advanceTime(1080, audioOn);
        snap.devices[0].percent -= 1;
        model.ObserveSnapshot(snap, t, audioOn);
    }
    auto est = model.EstimateDevice(snap.devices[0], audioOn);
    Expect(est.available && est.sampleCount == 5, "Forecast becomes available after 4+ clean transitions");
    Expect(est.text.find(L"звука") != std::wstring::npos, "Headset active audio forecast mentions звука");

    // 3. Charging and upward jumps must not pollute the model.
    t += 180;
    snap.devices[0].isCharging = true;
    snap.devices[0].percent = 85;
    model.ObserveSnapshot(snap, t, audioOn);
    Expect(model.Models().begin()->second.totalCleanTransitions == 5, "Charging never adds transitions");

    // 4. Sleep/hibernate gap (> maxPollGapSec) discards open interval cleanly.
    snap.devices[0].isCharging = false;
    t += 180;
    model.ObserveSnapshot(snap, t, audioOn);
    t += 7200; // 2-hour sleep gap without intermediate polls
    snap.devices[0].percent = 80;
    model.ObserveSnapshot(snap, t, audioOn, 900);
    Expect(model.Models().begin()->second.totalCleanTransitions == 5, "Sleep gap must not record transition");

    // 5. Ring buffer strictly caps samples at kMaxSamples (36) even after 60 drops.
    snap.devices[0].percent = 95;
    t += 180;
    model.ObserveSnapshot(snap, t, audioOn); // anchor
    advanceTime(1080, audioOn);
    snap.devices[0].percent = 94;
    model.ObserveSnapshot(snap, t, audioOn); // first step after reconnect
    for (int i = 0; i < 60; ++i) {
        advanceTime(1080, audioOn);
        snap.devices[0].percent = std::max(1, snap.devices[0].percent - 1);
        model.ObserveSnapshot(snap, t, audioOn);
        if (snap.devices[0].percent <= 20) {
            snap.devices[0].isCharging = true;
            t += 180;
            model.ObserveSnapshot(snap, t, audioOn);
            snap.devices[0].isCharging = false;
            snap.devices[0].percent = 95;
            t += 180;
            model.ObserveSnapshot(snap, t, audioOn);
            advanceTime(1080, audioOn);
            snap.devices[0].percent = 94;
            model.ObserveSnapshot(snap, t, audioOn);
        }
    }
    Expect(model.Models().begin()->second.samples.size() <= BatteryDeviceModel::kMaxSamples,
           "Ring buffer must stay bounded at <= 36 samples");

    // 6. Low-battery (<20%) conservative Li-ion knee produces proportionally shorter time per %.
    BatteryDeviceView highPct = headset; highPct.percent = 40;
    BatteryDeviceView lowPct = headset; lowPct.percent = 10;
    const auto estHigh = model.EstimateDevice(highPct, audioOn);
    const auto estLow = model.EstimateDevice(lowPct, audioOn);
    Expect(estHigh.available && estLow.available && estLow.estimatedMinutes * 4 < estHigh.estimatedMinutes,
           "Below 20% Li-ion knee yields conservative remaining time");

    // 7. JSON round-trip preserves bounded model accurately.
    const std::string json = model.SerializeJson();
    Expect(json.size() < 4096, "Serialized forecast model stays compact (< 4 KB for 1 device)");
    BatteryForecastModel restored;
    Expect(restored.ParseJson(json), "Forecast JSON parses cleanly");
    const auto estRestored = restored.EstimateDevice(highPct, audioOn);
    Expect(estRestored.available && std::abs(estRestored.estimatedMinutes - estHigh.estimatedMinutes) <= 5,
           "Restored forecast matches original estimate");

    // 8. ResetDevice removes learned data.
    restored.ResetDevice(headset.containerId);
    Expect(!restored.EstimateDevice(highPct, audioOn).available, "ResetDevice clears learned model");
}

void TestBatteryForecastCoarseAndPersistence() {
    BatteryForecastModel model;
    BatteryDeviceView headset;
    headset.id = L"bt-headset-coarse";
    headset.containerId = L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
    headset.name = L"UGREEN HiTune Max5c";
    headset.category = DeviceCategory::Headset;
    headset.accuracy = BatteryAccuracy::Coarse;
    headset.isConnected = true;
    headset.isCharging = false;
    headset.percent = 90;

    BatterySnapshot snap;
    snap.devices = {headset};
    const BatteryActivityContext audioOn{true, true};
    int64_t t = 500000;

    auto pollFor = [&](int totalSec, BatteryForecastModel& m, const BatteryActivityContext& act) {
        int rem = totalSec;
        while (rem > 180) {
            t += 180;
            rem -= 180;
            m.ObserveSnapshot(snap, t, act, 900);
        }
        if (rem > 0) {
            t += rem;
            m.ObserveSnapshot(snap, t, act, 900);
        }
    };

    // Initial observation sets learning status before any clean transition exists.
    model.ObserveSnapshot(snap, t, audioOn);
    BatterySnapshot annotated = snap;
    model.AnnotateSnapshot(annotated, audioOn, true);
    Expect(annotated.devices[0].forecastText.empty() && !annotated.devices[0].forecastStatusText.empty(),
           "Before first clean drop, forecast shows transparent learning status");

    // 1. First drop 90 -> 80 synchronizes boundary without recording a noisy first step.
    pollFor(3600, model, audioOn);
    snap.devices[0].percent = 80;
    model.ObserveSnapshot(snap, t, audioOn);
    Expect(model.Models().empty(), "Boundary sync drop does not record a sample");

    // 2. Listen for 3 hours at 80%, then turn headset off and simulate app restart + 10-hour overnight sleep.
    pollFor(3 * 3600, model, audioOn);
    snap.devices[0].isConnected = false;
    t += 180;
    model.ObserveSnapshot(snap, t, audioOn);

    const std::string savedJson = model.SerializeJson();
    BatteryForecastModel restarted;
    Expect(restarted.ParseJson(savedJson), "Persisted live tracker JSON parses cleanly");

    // 10 hours pass overnight while disconnected / asleep; headset reconnects still at 80%.
    t += 10 * 3600;
    snap.devices[0].isConnected = true;
    restarted.ObserveSnapshot(snap, t, audioOn);

    // 3. Listen for 4 more hours at 80%, then drop 80 -> 70 (total clean active time = 7 hours for 10%).
    pollFor(4 * 3600, restarted, audioOn);
    snap.devices[0].percent = 70;
    restarted.ObserveSnapshot(snap, t, audioOn);

    const auto est = restarted.EstimateDevice(snap.devices[0], audioOn);
    Expect(est.available && est.sampleCount == 1,
           "Single clean 10% coarse drop produces a ready forecast across disconnect and restart");
    // Expected rate: 10% / 7h = 1.4286 %/h. Remaining 70% with Li-ion knee = 50 + 20*0.72 = 64.4% -> ~45h = 2705 min.
    // Must NOT have included the 10-hour overnight sleep gap (which would inflate to ~110h).
    Expect(est.estimatedMinutes >= 2200 && est.estimatedMinutes <= 3100,
           "Sleep/disconnect gap is excluded from discharge rate calculation");
    Expect(est.text.find(L"звука") != std::wstring::npos, "Coarse headset forecast formats active audio text");

    // 4. Verify 5%-step BLE mouse also unlocks after one clean 5% drop.
    BatteryDeviceView mouse;
    mouse.id = L"ble-mouse-1";
    mouse.name = L"MX Master 3S";
    mouse.category = DeviceCategory::Mouse;
    mouse.accuracy = BatteryAccuracy::Coarse;
    mouse.isConnected = true;
    mouse.percent = 85;
    snap.devices = {mouse};
    const BatteryActivityContext inputOn{false, true};
    restarted.ObserveSnapshot(snap, t, inputOn);
    pollFor(1800, restarted, inputOn);
    snap.devices[0].percent = 80; // boundary sync
    restarted.ObserveSnapshot(snap, t, inputOn);
    pollFor(12 * 3600, restarted, inputOn); // 12h clean usage
    snap.devices[0].percent = 75; // 5% drop
    restarted.ObserveSnapshot(snap, t, inputOn);
    const auto mouseEst = restarted.EstimateDevice(snap.devices[0], inputOn);
    Expect(mouseEst.available && mouseEst.sampleCount == 1 && !mouseEst.text.empty(),
           "5%-step BLE mouse forecast becomes available after one clean 5% drop");
}

void TestBatteryForecastHardening() {
    // 1. Clean formatting at >= 48h without leading ~ (N дн. and N дн. звука for active headset).
    Expect(BatteryForecastModel::FormatForecastMinutes(47 * 60, DeviceCategory::Mouse, false) == L"47 ч",
           "Under 48h stays in hours without tilde");
    Expect(BatteryForecastModel::FormatForecastMinutes(48 * 60, DeviceCategory::Mouse, false) == L"2 дн.",
           "48h mouse formats cleanly as days (2 дн.)");
    Expect(BatteryForecastModel::FormatForecastMinutes(10 * 24 * 60, DeviceCategory::Keyboard, false) == L"10 дн.",
           "Long keyboard forecast formats cleanly as days (10 дн.)");
    Expect(BatteryForecastModel::FormatForecastMinutes(72 * 60, DeviceCategory::Headset, true) == L"3 дн. звука",
           "Long active headset forecast keeps audio context (3 дн. звука)");
    Expect(BatteryForecastModel::FormatForecastMinutes(72 * 60, DeviceCategory::Headset, false) == L"3 дн.",
           "Long idle headset forecast formats cleanly as days (3 дн.)");

    const BatteryActivityContext inputOn{false, true};
    int64_t t = 900000;
    auto pollSteps = [&](BatteryForecastModel& m, const BatterySnapshot& s, int totalSec, int stepSec = 600) {
        int rem = totalSec;
        while (rem > stepSec) {
            t += stepSec;
            rem -= stepSec;
            m.ObserveSnapshot(s, t, inputOn, 900);
        }
        if (rem > 0) {
            t += rem;
            m.ObserveSnapshot(s, t, inputOn, 900);
        }
    };

    // 2. Ultra-low-power keyboard: 5% drop over 12 working days (288h -> 0.01736 %/h) must NOT be discarded.
    {
        BatteryForecastModel model;
        BatteryDeviceView kb;
        kb.id = L"ble-kb-mx-mini";
        kb.name = L"MX Keys Mini";
        kb.category = DeviceCategory::Keyboard;
        kb.source = BatterySource::BluetoothLe;
        kb.accuracy = BatteryAccuracy::Coarse;
        kb.freshness = BatteryFreshness::Fresh;
        kb.isConnected = true;
        kb.percent = 85;
        BatterySnapshot snap;
        snap.devices = {kb};

        model.ObserveSnapshot(snap, t, inputOn);
        pollSteps(model, snap, 3600);
        snap.devices[0].percent = 80; // boundary sync
        model.ObserveSnapshot(snap, t, inputOn);

        // 12 working days = 288 hours across clean connected polls.
        pollSteps(model, snap, 12 * 24 * 3600);
        snap.devices[0].percent = 75; // 5% drop over 288h = 0.01736 %/h
        model.ObserveSnapshot(snap, t, inputOn);

        const auto est = model.EstimateDevice(snap.devices[0], inputOn);
        Expect(est.available && est.sampleCount == 1,
               "Ultra-low-power keyboard 5% drop over 12 days is accepted by lower rate floor");
        Expect(est.text.find(L"дн.") != std::wstring::npos,
               "Ultra-low-power keyboard forecast uses clean days label");
    }

    // 3. Stale cached readings pause the timer so stale hours never inflate discharge duration.
    {
        BatteryForecastModel model;
        BatteryDeviceView mouse;
        mouse.id = L"ble-mouse-stale";
        mouse.name = L"MX Master 3S";
        mouse.category = DeviceCategory::Mouse;
        mouse.source = BatterySource::BluetoothLe;
        mouse.accuracy = BatteryAccuracy::Coarse;
        mouse.freshness = BatteryFreshness::Fresh;
        mouse.isConnected = true;
        mouse.percent = 90;
        BatterySnapshot snap;
        snap.devices = {mouse};

        model.ObserveSnapshot(snap, t, inputOn);
        pollSteps(model, snap, 1800);
        snap.devices[0].percent = 85; // boundary sync
        model.ObserveSnapshot(snap, t, inputOn);

        // 2 hours fresh at 85%
        pollSteps(model, snap, 2 * 3600, 180);
        // 10 hours Stale at 85% (still marked connected, but cached!)
        snap.devices[0].freshness = BatteryFreshness::Stale;
        pollSteps(model, snap, 10 * 3600, 180);
        // Fresh returns still at 85%, then 3 more fresh hours -> drops 85 -> 80 (total clean time = 5h, NOT 15h).
        snap.devices[0].freshness = BatteryFreshness::Fresh;
        t += 180;
        model.ObserveSnapshot(snap, t, inputOn);
        pollSteps(model, snap, 3 * 3600, 180);
        snap.devices[0].percent = 80;
        model.ObserveSnapshot(snap, t, inputOn);

        const auto est = model.EstimateDevice(snap.devices[0], inputOn);
        Expect(est.available && est.sampleCount == 1, "Stale pause preserves clean transition");
        // Rate should be ~1.0 %/h (5% / 5h). Remaining 80% with knee = 60 + 20*0.72 = 74.4h = 4464 min.
        // If the 10h stale period had leaked in, it would be ~3x larger (~13390 min).
        Expect(est.estimatedMinutes >= 3800 && est.estimatedMinutes <= 5200,
               "Stale period is excluded from discharge duration");
    }

    // 4. Single +1% sensor jitter (79 -> 80 -> 79 -> 78) without charging keeps accumulated interval intact.
    {
        BatteryForecastModel model;
        BatteryDeviceView dev;
        dev.id = L"hidpp-mouse-jitter";
        dev.name = L"G Pro X";
        dev.category = DeviceCategory::Mouse;
        dev.source = BatterySource::LogitechHidpp;
        dev.accuracy = BatteryAccuracy::Exact;
        dev.freshness = BatteryFreshness::Fresh;
        dev.isConnected = true;
        dev.percent = 80;
        BatterySnapshot snap;
        snap.devices = {dev};

        model.ObserveSnapshot(snap, t, inputOn);
        pollSteps(model, snap, 1200, 180);
        snap.devices[0].percent = 79; // boundary sync -> isFirstStepAfterConnect = false
        model.ObserveSnapshot(snap, t, inputOn);

        // Accumulate 30 min at 79%, jitter up to 80% for one poll, return to 79% for 30 min, then drop to 78%.
        pollSteps(model, snap, 1800, 180);
        t += 180;
        snap.devices[0].percent = 80; // +1% jitter without charging
        model.ObserveSnapshot(snap, t, inputOn);
        t += 180;
        snap.devices[0].percent = 79;
        model.ObserveSnapshot(snap, t, inputOn);
        pollSteps(model, snap, 1440, 180);
        snap.devices[0].percent = 78; // 1% clean drop after ~1 hour total
        model.ObserveSnapshot(snap, t, inputOn);

        const std::string key = BatteryForecastModel::MakeDeviceKey(snap.devices[0]);
        const auto it = model.Models().find(key);
        Expect(it != model.Models().end() && it->second.totalCleanTransitions == 1,
               "Single +1% jitter does not lose accumulated interval or reset sync state");
        if (it != model.Models().end() && !it->second.samples.empty()) {
            const int dur = it->second.samples.back().durationSec;
            Expect(dur >= 3400 && dur <= 3800,
                   "Duration across +1% jitter stays intact (~3600s)");
        }

        // Real upward jump >= 2% (78 -> 80) without charging DOES reset anchor (no false drop recorded next).
        t += 180;
        snap.devices[0].percent = 80;
        model.ObserveSnapshot(snap, t, inputOn);
        pollSteps(model, snap, 600, 180);
        snap.devices[0].percent = 79; // first drop after reset -> boundary sync only
        model.ObserveSnapshot(snap, t, inputOn);
        Expect(model.Models().find(key)->second.totalCleanTransitions == 1,
               "Upward jump >= 2% resets tracker and treats next drop as boundary sync");
    }

    // 5. Source switch (BluetoothLe Coarse -> LogitechHidpp Exact) with different rounding re-anchors cleanly.
    {
        BatteryForecastModel model;
        BatteryDeviceView mouse;
        mouse.id = L"dual-source-mouse";
        mouse.containerId = L"{99999999-8888-7777-6666-555555555555}";
        mouse.name = L"MX Master 3S";
        mouse.category = DeviceCategory::Mouse;
        mouse.source = BatterySource::BluetoothLe;
        mouse.accuracy = BatteryAccuracy::Coarse;
        mouse.freshness = BatteryFreshness::Fresh;
        mouse.isConnected = true;
        mouse.percent = 85;
        BatterySnapshot snap;
        snap.devices = {mouse};

        // First learn a clean 5% drop over 10h via BLE (0.5 %/h).
        model.ObserveSnapshot(snap, t, inputOn);
        pollSteps(model, snap, 1800, 180);
        snap.devices[0].percent = 80; // boundary sync
        model.ObserveSnapshot(snap, t, inputOn);
        pollSteps(model, snap, 10 * 3600, 180);
        snap.devices[0].percent = 75; // 1 clean transition at 0.5 %/h
        model.ObserveSnapshot(snap, t, inputOn);

        const std::string key = BatteryForecastModel::MakeDeviceKey(snap.devices[0]);
        Expect(model.Models().find(key)->second.totalCleanTransitions == 1,
               "Baseline BLE model has 1 clean transition");
        const double baselineRate = model.Models().find(key)->second.overallPctPerHour;

        // 5 minutes later, source switches to LogitechHidpp Exact reporting 72% (different rounding!).
        pollSteps(model, snap, 300, 180);
        snap.devices[0].source = BatterySource::LogitechHidpp;
        snap.devices[0].accuracy = BatteryAccuracy::Exact;
        snap.devices[0].percent = 72;
        model.ObserveSnapshot(snap, t, inputOn);

        // Must NOT record a bogus 3%/5min fast drop, AND must keep the already-learned model!
        Expect(model.Models().find(key)->second.totalCleanTransitions == 1,
               "Source switch with lower rounded percent does not record false fast discharge");
        Expect(std::abs(model.Models().find(key)->second.overallPctPerHour - baselineRate) < 1e-6,
               "Source switch preserves already-learned discharge rate");

        // Next drop 72 -> 71 shortly after switch is boundary sync on the new sensor, not a noisy sample.
        pollSteps(model, snap, 180, 180);
        snap.devices[0].percent = 71;
        model.ObserveSnapshot(snap, t, inputOn);
        Expect(model.Models().find(key)->second.totalCleanTransitions == 1,
               "First drop after source switch acts as boundary sync");

        // Subsequent clean 1% drop on Exact sensor (71 -> 70 over 2h = 0.5 %/h) IS recorded.
        pollSteps(model, snap, 2 * 3600, 180);
        snap.devices[0].percent = 70;
        model.ObserveSnapshot(snap, t, inputOn);
        Expect(model.Models().find(key)->second.totalCleanTransitions == 2,
               "Clean drop after source-switch boundary sync is recorded normally");
    }
}

void TestForgetDevice() {
    BatteryRegistry reg;
    const int64_t t0 = 1700000000;

    BatteryReading mouse;
    mouse.id = L"ble:guest-mouse";
    mouse.containerId = L"{11111111-2222-3333-4444-555555555555}";
    mouse.name = L"Guest Mouse";
    mouse.category = DeviceCategory::Mouse;
    mouse.source = BatterySource::BluetoothLe;
    mouse.percent = 65;
    mouse.hasBatteryReport = true;
    mouse.isConnected = true;
    mouse.updatedAtUnixSec = t0;

    BatteryReading kb;
    kb.id = L"ble:my-kb";
    kb.containerId = L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
    kb.name = L"My Keyboard";
    kb.category = DeviceCategory::Keyboard;
    kb.source = BatterySource::BluetoothLe;
    kb.percent = 80;
    kb.hasBatteryReport = true;
    kb.isConnected = true;
    kb.updatedAtUnixSec = t0;

    reg.ReplaceSourceReadings(BatterySource::BluetoothLe, {mouse, kb}, t0);
    // Guest mouse disconnects — still kept for 6 hours as disconnected in BuildSnapshot.
    reg.ReplaceSourceReadings(BatterySource::BluetoothLe, {kb}, t0 + 60);
    auto snapBefore = reg.BuildSnapshot(t0 + 60, 600, 20, false);
    Expect(snapBefore.devices.size() == 2, "Disconnected guest device remains in snapshot until forgotten");

    // Forget removes the disconnected guest mouse immediately while preserving other devices.
    Expect(reg.ForgetDevice(L"{11111111-2222-3333-4444-555555555555}"), "ForgetDevice returns true when device existed");
    Expect(!reg.ForgetDevice(L"{11111111-2222-3333-4444-555555555555}"), "Second ForgetDevice returns false");
    auto snapAfter = reg.BuildSnapshot(t0 + 60, 600, 20, false);
    Expect(snapAfter.devices.size() == 1 && snapAfter.devices[0].name == L"My Keyboard",
           "Forgotten device vanishes immediately while active devices stay");
}

void TestZmkAndBtDedup() {
    // 1. ZMK multi-battery labeling & aggregation (localized via I18n, default RU: Л / П / Кейс)
    Expect(FormatZmkPartLabel(L"Left Half", 0, 0, 2) == L"Л", "ZMK 2901 Left -> Л");
    Expect(FormatZmkPartLabel(L"Right", 0, 1, 2) == L"П", "ZMK 2901 Right -> П");
    Expect(FormatZmkPartLabel(L"", 0x010D, 0, 2) == L"Л", "ZMK 2904 0x010D -> Л");
    Expect(FormatZmkPartLabel(L"", 0x010E, 1, 2) == L"П", "ZMK 2904 0x010E -> П");
    Expect(FormatZmkPartLabel(L"", 0, 1, 2) == L"П", "ZMK fallback index 1/2 -> П");
    Expect(ShortenBatteryDeviceName(L"LE_Sony WH-1000XM5") == L"Sony WH-1000XM5" &&
               ShortenBatteryDeviceName(L"LE-Bose QC45") == L"Bose QC45",
           "ShortenBatteryDeviceName strips LE_ and LE- prefixes");

    BatteryReading zmk;
    ApplyZmkParts(zmk, {BatteryPart{L"Л", 85, false}, BatteryPart{L"П", 62, true}});
    Expect(zmk.percent == 62, "ZMK overall percent is minimum across halves");
    Expect(zmk.isCharging == true, "ZMK isCharging if any half charges");
    Expect(zmk.partList.size() == 2 && zmk.parts.find(L"Л 85%") != std::wstring::npos &&
               zmk.parts.find(L"П 62%") != std::wstring::npos,
           "ZMK builds mini-chip partList and parts string");

    // 2. BT Classic + BLE duplicate merge (different ContainerIds, LE_ prefix, same name & category)
    BatteryRegistry reg;
    const int64_t t0 = 1700000000;
    BatteryReading classic;
    classic.id = L"bt:headset";
    classic.containerId = L"{11111111-1111-1111-1111-111111111111}";
    classic.name = L"Sony WH-1000XM5";
    classic.category = DeviceCategory::Headset;
    classic.source = BatterySource::BluetoothClassic;
    classic.accuracy = BatteryAccuracy::Coarse;
    classic.percent = 70;
    classic.isConnected = true;
    classic.hasBatteryReport = true;
    classic.updatedAtUnixSec = t0;

    BatteryReading ble;
    ble.id = L"ble:headset";
    ble.containerId = L"{22222222-2222-2222-2222-222222222222}";
    ble.name = L"LE_Sony WH-1000XM5";
    ble.category = DeviceCategory::Headset;
    ble.source = BatterySource::BluetoothLe;
    ble.accuracy = BatteryAccuracy::Exact;
    ble.percent = 74;
    ble.isConnected = true;
    ble.hasBatteryReport = true;
    ble.updatedAtUnixSec = t0;

    reg.ReplaceSourceReadings(BatterySource::BluetoothClassic, {classic}, t0);
    reg.ReplaceSourceReadings(BatterySource::BluetoothLe, {ble}, t0);
    const auto snap = reg.BuildSnapshot(t0, 600, 20, false);
    Expect(snap.devices.size() == 1, "BT Classic + BLE with LE_ prefix merge into one card");
    Expect(snap.devices[0].source == BatterySource::BluetoothLe && snap.devices[0].percent == 74,
           "Merged card prefers higher-priority exact BLE reading");

    // 3. BLE + USB HID duplicate merge (NuPhy effect: preserve BLE percent, inherit charging from USB)
    BatteryRegistry reg2;
    BatteryReading kbBle;
    kbBle.id = L"ble:nuphy";
    kbBle.containerId = L"{33333333-3333-3333-3333-333333333333}";
    kbBle.name = L"NuPhy Air75 V2";
    kbBle.category = DeviceCategory::Keyboard;
    kbBle.source = BatterySource::BluetoothLe;
    kbBle.accuracy = BatteryAccuracy::Exact;
    kbBle.percent = 63;
    kbBle.isCharging = false;
    kbBle.isConnected = true;
    kbBle.hasBatteryReport = true;
    kbBle.updatedAtUnixSec = t0;

    BatteryReading kbUsb;
    kbUsb.id = L"usb:nuphy";
    kbUsb.containerId = L"{44444444-4444-4444-4444-444444444444}";
    kbUsb.name = L"NuPhy Air75 V2";
    kbUsb.category = DeviceCategory::Keyboard;
    kbUsb.source = BatterySource::HidStandard;
    kbUsb.accuracy = BatteryAccuracy::Coarse;
    kbUsb.percent = 100;
    kbUsb.isCharging = true;
    kbUsb.isConnected = true;
    kbUsb.hasBatteryReport = true;
    kbUsb.updatedAtUnixSec = t0;

    reg2.ReplaceSourceReadings(BatterySource::BluetoothLe, {kbBle}, t0);
    reg2.ReplaceSourceReadings(BatterySource::HidStandard, {kbUsb}, t0);
    const auto snap2 = reg2.BuildSnapshot(t0, 600, 20, false);
    Expect(snap2.devices.size() == 1, "BLE + USB HID of same keyboard merge into one card");
    Expect(snap2.devices[0].percent == 63 && snap2.devices[0].isCharging,
           "BLE + USB merge preserves BLE percent (63%) and inherits charging state from USB");
}

} // namespace

int main() {
    TestHelpers();
    TestRegistryMergeAndFreshness();
    TestHidppProtocol();
    TestLogitechBleMergeAndForecast();
    TestFourDevicePriority();
    TestConfigBatteriesRoundTrip();
    TestBatteryForecastModel();
    TestBatteryForecastCoarseAndPersistence();
    TestBatteryForecastHardening();
    TestForgetDevice();
    TestZmkAndBtDedup();

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All Stage3BatteryTests passed.\n";
    return 0;
}
