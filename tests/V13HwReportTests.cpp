#include <windows.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "ai/MiniJson.h"
#include "app/ConfigStore.h"
#include "diag/HwReport.h"
#include "diag/HwReportClient.h"

namespace {

int gFailures = 0;

void Expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++gFailures;
    }
}

tamado::diag::HwReportPayload MakeReferencePayload() {
    tamado::diag::HwReportPayload p;
    p.schemaVersion = 1;
    p.appVersion = "1.3.0";
    p.osBranch = "11-24H2";
    p.osArch = "x64";
    p.gpuPciVendor = "10de";
    p.gpuPciDevice = "28e0";
    p.device.transport = "usb";
    p.device.vid = "046d";
    p.device.pid = "c52b";
    p.device.bcdDeviceMajor = "12";
    p.device.interfaceNum = 2;
    p.device.hidUsagePage = "0xff00";
    p.device.hidUsage = "0x0001";
    p.device.hidReportDescriptorHex = "01020304";
    p.device.btServiceUuids = {"0x180f", "0x180a"};
    return p;
}

void TestCrossPlatformSigHashMatchesCollector() {
    auto p = MakeReferencePayload();
    std::string err;
    Expect(tamado::diag::NormalizeAndValidateHwReport(p, &err), "reference payload validates");
    Expect(p.device.btServiceUuids.size() == 2 && p.device.btServiceUuids[0] == "0x180a" &&
               p.device.btServiceUuids[1] == "0x180f",
           "bt_service_uuids sorted and unique");

    std::string hidSha;
    const std::string sig = tamado::diag::ComputeHwReportSigHash(p, &hidSha);
    // Exact vectors computed by collector/src/core.mjs (Node.js Web Crypto):
    Expect(hidSha == "9f64a747e1b97f131fabb6b447296c9b6f0201e79fb3c5356e6c77e89b6a806a",
           "hid_sha256 matches collector/src/core.mjs");
    Expect(sig == "771a0d8db89d076389217fa891af91a8289c44406d712ba49a5d0513ab313d42",
           "sig_hash matches collector/src/core.mjs");
}

void TestStrictAllowlistValidation() {
    auto bad = MakeReferencePayload();
    bad.device.vid = "046D"; // uppercase must fail Validate (unless Normalized first)
    Expect(!tamado::diag::ValidateHwReportPayload(bad), "uppercase vid rejected");

    bad = MakeReferencePayload();
    bad.device.hidReportDescriptorHex = "abc"; // odd length
    Expect(!tamado::diag::ValidateHwReportPayload(bad), "odd hex descriptor rejected");

    bad = MakeReferencePayload();
    bad.gpuPciDevice.clear(); // half-empty GPU PCI
    Expect(!tamado::diag::ValidateHwReportPayload(bad), "half-empty GPU PCI rejected");

    bad = MakeReferencePayload();
    bad.device.transport = "ps2";
    Expect(!tamado::diag::ValidateHwReportPayload(bad), "unknown transport rejected");

    bad = MakeReferencePayload();
    bad.device.btServiceUuids = {"not-a-uuid"};
    Expect(!tamado::diag::ValidateHwReportPayload(bad), "invalid BT UUID rejected");

    bad = MakeReferencePayload();
    bad.osBranch = "Windows 11 Build 26100.1234";
    Expect(!tamado::diag::ValidateHwReportPayload(bad), "unbounded OS string rejected");

    auto okEmptyGpu = MakeReferencePayload();
    okEmptyGpu.gpuPciVendor.clear();
    okEmptyGpu.gpuPciDevice.clear();
    okEmptyGpu.device.btServiceUuids = {"0000180f-0000-1000-8000-00805f9b34fb"};
    Expect(tamado::diag::ValidateHwReportPayload(okEmptyGpu), "128-bit UUID and empty GPU accepted");
}

void TestJsonSerializationHasZeroPii() {
    auto p = MakeReferencePayload();
    tamado::diag::NormalizeAndValidateHwReport(p);
    const std::string json = tamado::diag::SerializeHwReportJson(p, true);
    tamado::JsonValue parsed;
    Expect(tamado::ParseJson(json, parsed) && parsed.IsObject(), "serialized report parses as valid JSON");
    Expect(parsed.ObjectItems().size() == 5, "root has strictly 5 allowlisted keys");
    Expect(json.find("serial") == std::string::npos, "no serial key in JSON");
    Expect(json.find("friendly") == std::string::npos, "no friendly_name in JSON");
    Expect(json.find("instance") == std::string::npos, "no instance_path in JSON");
    Expect(json.find("locale") == std::string::npos, "no locale in JSON");
    Expect(json.find("timezone") == std::string::npos, "no timezone in JSON");
}

void TestCanonicalHidCapabilitiesDeterministic() {
    tamado::wireless::HidCollectionInfo a;
    a.path = L"\\\\?\\hid#vid_046d&pid_c52b&mi_02#7&deadbeef&0&0000";
    a.productName = L"Ivan's Personal Receiver";
    a.vid = 0x046D;
    a.pid = 0xC52B;
    a.usagePage = 0xFF00;
    a.usage = 0x0001;
    a.inLen = 20;
    a.outLen = 20;
    a.inputReportIds = {0x11, 0x10};
    a.outputReportIds = {0x10, 0x11};

    tamado::wireless::HidCollectionInfo b = a;
    b.path = L"\\\\?\\hid#vid_046d&pid_c52b&mi_02#9&cafebabe&0&0001";
    b.productName = L"Another User's Receiver";
    b.inputReportIds = {0x10, 0x11};

    const std::string hexA = tamado::diag::BuildCanonicalHidCapabilitiesHex(a);
    const std::string hexB = tamado::diag::BuildCanonicalHidCapabilitiesHex(b);
    Expect(!hexA.empty() && hexA == hexB, "canonical HID capabilities ignore path, name, and report ID order");
    Expect(hexA.rfind("01ff000001", 0) == 0, "canonical HID capabilities start with version 0x01 + usagePage + usage");
}

void TestProofOfWorkSolveAndVerify() {
    std::atomic<bool> stop{false};
    const std::string seed = "0123456789abcdef0123456789abcdef";
    std::string nonce;
    Expect(tamado::diag::SolvePowChallenge(seed, 10, stop, nonce), "PoW difficulty 10 solved");
    Expect(!nonce.empty(), "PoW nonce non-empty");
    Expect(tamado::diag::VerifyPowSolution(seed, nonce, 10), "PoW solution verifies");
    Expect(!tamado::diag::VerifyPowSolution(seed, nonce + "x", 20), "tampered PoW fails");

    std::string rejected;
    Expect(!tamado::diag::SolvePowChallenge(seed, 25, stop, rejected), "excessive PoW difficulty > 22 rejected");
}

void TestCollectorUrlValidationAndAnthropicBlock() {
    if (tamado::diag::IsHwReportCompiledIn()) {
        Expect(tamado::diag::IsValidCollectorBaseUrl(tamado::diag::DefaultHwCollectorUrl()),
               "compiled default collector URL is valid https endpoint");
    }
    Expect(tamado::diag::IsValidCollectorBaseUrl(L"https://tamado-hw-collector.example.workers.dev"),
           "https workers.dev URL accepted");
    Expect(tamado::diag::IsValidCollectorBaseUrl(L"http://127.0.0.1:8787"),
           "local loopback test URL accepted");
    Expect(!tamado::diag::IsValidCollectorBaseUrl(L"http://example.com"),
           "plaintext remote http rejected");
    Expect(!tamado::diag::IsValidCollectorBaseUrl(L"https://api.anthropic.com"),
           "anthropic.com hard-blocked");
    Expect(!tamado::diag::IsValidCollectorBaseUrl(L"https://claude.ai"),
           "claude.ai hard-blocked");
}

void TestCandidatesFilteringAndSorting() {
    std::vector<tamado::wireless::HidCollectionInfo> cols;

    // 1. System laptop battery (must be excluded)
    tamado::wireless::HidCollectionInfo sysBatt;
    sysBatt.vid = 0x1234;
    sysBatt.pid = 0x0001;
    sysBatt.isSystemBattery = true;
    cols.push_back(sysBatt);

    // 1b. Windows Virtual HID Framework driver (HID VHF Driver 045e:0111 — must be excluded!)
    tamado::wireless::HidCollectionInfo vhfDriver;
    vhfDriver.vid = 0x045E;
    vhfDriver.pid = 0x0111;
    vhfDriver.path = L"\\\\?\\hid#vid_045e&pid_0111#6&12345&0&0000";
    vhfDriver.productName = L"HID VHF Driver";
    vhfDriver.usagePage = 0xFF00;
    vhfDriver.usage = 0x0001;
    vhfDriver.inLen = 20;
    cols.push_back(vhfDriver);

    // 1c. Virtual driver flagged by enumerator / path / product name / UPS (must all be excluded)
    tamado::wireless::HidCollectionInfo virtFlag;
    virtFlag.vid = 0x2222;
    virtFlag.pid = 0x3333;
    virtFlag.isVirtual = true;
    virtFlag.productName = L"Some Virtual Driver";
    cols.push_back(virtFlag);

    tamado::wireless::HidCollectionInfo vjoy;
    vjoy.vid = 0x1234;
    vjoy.pid = 0xBEAD;
    vjoy.productName = L"vJoy Device";
    cols.push_back(vjoy);

    tamado::wireless::HidCollectionInfo apcUps;
    apcUps.vid = 0x051D;
    apcUps.pid = 0x0002;
    apcUps.usagePage = 0x0084;
    apcUps.productName = L"Back-UPS";
    cols.push_back(apcUps);

    tamado::wireless::HidCollectionInfo msiRgb;
    msiRgb.vid = 0x0DB0;
    msiRgb.pid = 0x0076;
    msiRgb.usagePage = 0x0001;
    msiRgb.featLen = 761;
    msiRgb.productName = L"MYSTIC LIGHT";
    cols.push_back(msiRgb);

    tamado::wireless::HidCollectionInfo msiMouse;
    msiMouse.vid = 0x0DB0;
    msiMouse.pid = 0x0B30;
    msiMouse.usagePage = 0x0001;
    msiMouse.usage = 0x0002;
    msiMouse.productName = L"MSI Clutch GM41 Wireless";

    // Verify real Microsoft peripheral (Xbox Wireless Adapter 045e:02fe) is NOT falsely filtered
    tamado::wireless::HidCollectionInfo xboxDongle;
    xboxDongle.vid = 0x045E;
    xboxDongle.pid = 0x02FE;
    xboxDongle.path = L"\\\\?\\hid#vid_045e&pid_02fe#7&abc&0&0000";
    xboxDongle.productName = L"Xbox Wireless Adapter";
    Expect(!tamado::diag::IsVirtualOrSystemHidCandidate(xboxDongle), "real Microsoft Xbox adapter not filtered");
    Expect(!tamado::diag::IsVirtualOrSystemHidCandidate(msiMouse), "real MSI wireless mouse not filtered");
    Expect(tamado::diag::IsVirtualOrSystemHidCandidate(vhfDriver), "HID VHF Driver 045e:0111 filtered");
    Expect(tamado::diag::IsVirtualOrSystemHidCandidate(vjoy), "vJoy virtual joystick filtered");
    Expect(tamado::diag::IsVirtualOrSystemHidCandidate(apcUps), "UPS Power Device filtered");
    Expect(tamado::diag::IsVirtualOrSystemHidCandidate(msiRgb), "MSI Mystic Light 0db0:0076 motherboard RGB filtered");

    // 2. Known Logitech device with mouse + vendor collection (vendor must win, marked known, clean name from knownDev)
    tamado::wireless::HidCollectionInfo logiMouse;
    logiMouse.vid = 0x046D;
    logiMouse.pid = 0xC548;
    logiMouse.containerId = L"{11111111-1111-1111-1111-111111111111}";
    logiMouse.usagePage = 0x0001;
    logiMouse.usage = 0x0002;
    logiMouse.inLen = 8;
    cols.push_back(logiMouse);

    tamado::wireless::HidCollectionInfo logiVendor = logiMouse;
    logiVendor.usagePage = 0xFF00;
    logiVendor.usage = 0x0001;
    logiVendor.inLen = 20;
    logiVendor.outLen = 20;
    logiVendor.productName = L"USB Receiver"; // generic receiver name should be replaced by knownDev.name
    cols.push_back(logiVendor);

    // 3. Unknown wireless dongle (must rank first!)
    tamado::wireless::HidCollectionInfo unknown;
    unknown.vid = 0x2999;
    unknown.pid = 0xFA09;
    unknown.containerId = L"{22222222-2222-2222-2222-222222222222}";
    unknown.usagePage = 0xFF02;
    unknown.usage = 0x0002;
    unknown.inLen = 64;
    unknown.outLen = 64;
    unknown.interfaceNumber = 2;
    unknown.productName = L"Secret User Mouse";
    cols.push_back(unknown);

    tamado::BatteryDeviceView knownDev;
    knownDev.containerId = logiVendor.containerId;
    knownDev.name = L"MX Master 3S";
    knownDev.percent = 85;

    tamado::diag::HwReportCache cache;
    const auto cands = tamado::diag::BuildHwReportCandidatesFromData(
        "11-24H2", "x64", "10de", "28e0", cols, {knownDev}, cache);

    Expect(cands.size() == 2, "system battery and virtual drivers excluded, collections grouped per device");
    Expect(cands[0].payload.device.vid == "2999" && cands[0].payload.device.pid == "fa09",
           "unknown device sorted first");
    Expect(!cands[0].isKnownSupported, "unknown device flagged as unsupported");
    Expect(cands[0].displayLabel == L"Secret User Mouse", "clean product name without technical VID:PID suffix");
    Expect(cands[1].payload.device.vid == "046d" && cands[1].payload.device.hidUsagePage == "0xff00",
           "vendor collection selected over standard mouse collection");
    Expect(cands[1].isKnownSupported, "known device flagged as supported");
    Expect(cands[1].displayLabel == L"MX Master 3S", "generic receiver name replaced with known device name");

    const std::string json = tamado::diag::SerializeHwReportJson(cands[0].payload, true);
    Expect(json.find("Secret User Mouse") == std::string::npos, "displayLabel never leaks into JSON");
}

void TestCacheMarkerConfigAndOfflineSend() {
    namespace fs = std::filesystem;
    const fs::path tmpDir = fs::temp_directory_path() / L"tamado_v13_hwreport_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const std::wstring cachePath = tamado::diag::HwReportCacheFilePath(tmpDir.wstring());
    tamado::diag::HwReportCache cache;
    Expect(!cache.Load(cachePath), "fresh dir has no cache file");

    auto p = MakeReferencePayload();
    tamado::diag::NormalizeAndValidateHwReport(p);
    const std::string sig = tamado::diag::ComputeHwReportSigHash(p);

    // Offline send with empty URL must return NotConfigured without touching disk or network.
    std::atomic<bool> stop{false};
    const auto notCfg = tamado::diag::SendHwReport(p, L"", tmpDir.wstring(), false, stop);
    Expect(notCfg.status == tamado::diag::HwReportSendStatus::NotConfigured,
           "empty collector URL returns NotConfigured");
    Expect(!fs::exists(cachePath), "failed/unconfigured send creates no cache file");

    tamado::diag::HwReportCacheEntry entry;
    entry.sigHash = sig;
    entry.schemaVersion = 1;
    entry.vidPid = "046d:c52b";
    entry.transport = "usb";
    entry.sentWeek = "2026-W52";
    cache.Record(entry);
    Expect(cache.Save(cachePath), "cache saves atomically");

    tamado::diag::HwReportCache reloaded;
    Expect(reloaded.Load(cachePath) && reloaded.Contains(sig, 1), "cache reloads and deduplicates sig_hash");

    // Duplicate send must return AlreadySent locally with zero network calls.
    const auto dup = tamado::diag::SendHwReport(p, L"https://tamado-hw-collector.example.workers.dev", tmpDir.wstring(), false, stop);
    Expect(dup.status == tamado::diag::HwReportSendStatus::AlreadySent,
           "already-sent sig_hash short-circuits locally");

    // Batch send executes each device sequentially as separate 1-device submissions and reports progress.
    auto p2 = MakeReferencePayload();
    p2.device.pid = "c548";
    tamado::diag::NormalizeAndValidateHwReport(p2);
    const std::string sig2 = tamado::diag::ComputeHwReportSigHash(p2);
    tamado::diag::HwReportCacheEntry entry2 = entry;
    entry2.sigHash = sig2;
    entry2.vidPid = "046d:c548";
    reloaded.Record(entry2);
    Expect(reloaded.Save(cachePath), "second entry saved to cache");

    std::vector<std::pair<int, int>> progressSteps;
    const auto batchDup = tamado::diag::SendHwReportBatch(
        {p, p2}, L"https://tamado-hw-collector.example.workers.dev", tmpDir.wstring(), stop,
        [&](int cur, int tot) { progressSteps.push_back({cur, tot}); });
    Expect(batchDup.totalRequested == 2 && batchDup.alreadySentCount == 2 && batchDup.failedCount == 0,
           "batch processes 2 cached devices individually without network");
    Expect(batchDup.completedSigHashes.size() == 2, "batch returns both completed sig hashes");
    Expect(progressSteps.size() == 2 && progressSteps[0].first == 1 && progressSteps[1].first == 2,
           "batch fires sequential 1..N progress callbacks");

    // Batch with unconfigured URL stops immediately on first device (no wasted attempts).
    auto p3 = MakeReferencePayload();
    p3.device.pid = "9999";
    tamado::diag::NormalizeAndValidateHwReport(p3);
    int uncfgCalls = 0;
    const auto batchUncfg = tamado::diag::SendHwReportBatch(
        {p3, p3}, L"", tmpDir.wstring(), stop, [&](int, int) { ++uncfgCalls; });
    Expect(uncfgCalls == 1 && batchUncfg.failedCount == 2 &&
               batchUncfg.lastErrorStatus == tamado::diag::HwReportSendStatus::NotConfigured,
           "batch stops immediately on NotConfigured");

    // Installer opt-in marker is one-shot and deleted on read.
    const std::wstring marker = tamado::diag::InstallHwOptInMarkerPath(tmpDir.wstring());
    Expect(!tamado::diag::ConsumeInstallHwOptInMarker(tmpDir.wstring()), "missing marker returns false");
    {
        std::ofstream f(marker, std::ios::binary);
        f << "1";
    }
    Expect(tamado::diag::ConsumeInstallHwOptInMarker(tmpDir.wstring()) == tamado::diag::IsHwReportAllowed(),
           "marker consumed according to policy");
    Expect(!fs::exists(marker), "marker deleted after consumption");

    // UserConfig default is strictly false; round-trips true cleanly.
    tamado::UserConfig defCfg;
    Expect(!defCfg.hwReportAutoUnknown, "hwReportAutoUnknown defaults to false");
    defCfg.hwReportAutoUnknown = true;
    tamado::UserConfig parsedCfg;
    Expect(tamado::ParseConfigJson(tamado::SerializeConfigJson(defCfg), parsedCfg), "config round-trips");
    Expect(parsedCfg.hwReportAutoUnknown, "hwReportAutoUnknown persists true when opted in");

    fs::remove_all(tmpDir, ec);
}

void TestOsBranchNormalization() {
    Expect(tamado::diag::NormalizeOsBranch(10, 26100, L"24H2") == "11-24H2", "Win11 24H2 normalized");
    Expect(tamado::diag::NormalizeOsBranch(10, 22631, L"") == "11-23H2", "Win11 build fallback");
    Expect(tamado::diag::NormalizeOsBranch(10, 19045, L"22H2") == "10-22H2", "Win10 22H2 normalized");
    const std::string week = tamado::diag::CurrentIsoWeekUtc();
    Expect(week.size() == 8 && week[4] == '-' && week[5] == 'W', "ISO week format YYYY-Www");
}

} // namespace

int main() {
    TestCrossPlatformSigHashMatchesCollector();
    TestStrictAllowlistValidation();
    TestJsonSerializationHasZeroPii();
    TestCanonicalHidCapabilitiesDeterministic();
    TestProofOfWorkSolveAndVerify();
    TestCollectorUrlValidationAndAnthropicBlock();
    TestCandidatesFilteringAndSorting();
    TestCacheMarkerConfigAndOfflineSend();
    TestOsBranchNormalization();

    if (gFailures > 0) {
        std::cerr << gFailures << " failure(s) in V13HwReportTests\n";
        return 1;
    }
    std::cout << "V13HwReportTests passed\n";
    return 0;
}
