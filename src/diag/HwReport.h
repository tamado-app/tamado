#pragma once

// Privacy-first anonymous hardware compatibility report (pure logic + policy + local dedup cache).
//
// Strict allowlist matching collector/report.schema.json:
//   - Exactly one target device per report (VID, PID, bcdDevice major, interface_num, static HID
//     capability summary, Bluetooth service UUIDs) + coarse OS branch + GPU PCI ID.
//   - NEVER includes Device Instance Path, FriendlyName, serial numbers, Bluetooth MAC (BD_ADDR),
//     Container GUID, MachineGuid, file paths, locale/timezone, live HID reports, or install IDs.
//   - Compile-time kill switch: -DTAMADO_ENABLE_HW_REPORT=OFF removes all sending code.
//   - Enterprise policy kill switch: HKLM\Software\Policies\Tamado\DisableHardwareReports = 1.

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "battery/wireless/HidCollection.h"

#ifndef TAMADO_ENABLE_HW_REPORT
#define TAMADO_ENABLE_HW_REPORT 1
#endif

namespace tamado::diag {

struct HwReportDevice {
    std::string transport;               // "usb" | "bt_classic" | "ble"
    std::string vid;                     // 4 lowercase hex chars, e.g. "046d"
    std::string pid;                     // 4 lowercase hex chars, e.g. "c52b"
    std::string bcdDeviceMajor;          // 1..4 lowercase hex chars or ""
    int interfaceNum = -1;               // -1..255
    std::string hidUsagePage;            // "0xff02" or ""
    std::string hidUsage;                // "0x0002" or ""
    std::string hidReportDescriptorHex;  // static canonical HID capability descriptor (even hex, <= 8192 chars)
    std::vector<std::string> btServiceUuids; // <= 32 lowercase standard/128-bit UUIDs
    bool operator==(const HwReportDevice&) const = default;
};

struct HwReportPayload {
    int schemaVersion = 1;
    std::string appVersion;    // e.g. "1.3.0"
    std::string osBranch;      // e.g. "11-24H2"
    std::string osArch;        // "x64" | "arm64" | "x86"
    std::string gpuPciVendor;  // 4 lowercase hex chars or ""
    std::string gpuPciDevice;  // 4 lowercase hex chars or ""
    HwReportDevice device;
    bool operator==(const HwReportPayload&) const = default;
};

// Local-only UI wrapper: displayLabel is shown ONLY in the local picker and is NEVER serialized to JSON.
struct HwReportCandidate {
    std::wstring displayLabel;
    bool isKnownSupported = false;
    bool alreadySent = false;
    std::string sigHash;
    HwReportPayload payload;
};

struct HwReportCacheEntry {
    std::string sigHash;
    int schemaVersion = 1;
    std::string vidPid;    // "046d:c52b"
    std::string transport; // "usb" | "bt_classic" | "ble"
    std::string sentWeek;  // "2026-W52"
    bool automatic = false;
};

// Compile-time + enterprise policy kill switch helpers.
constexpr bool IsHwReportCompiledIn() { return TAMADO_ENABLE_HW_REPORT != 0; }
bool IsHwReportDisabledByPolicy();
bool IsHwReportAllowed();
std::wstring DefaultHwCollectorUrl();
bool IsValidCollectorBaseUrl(const std::wstring& url);

// Pure formatting and canonicalization helpers.
std::string FormatHex4Lower(uint16_t v);
std::string FormatUsageHexLower(uint16_t v);
std::string NormalizeOsBranch(uint32_t major, uint32_t build, std::wstring_view displayVersion);
std::string CurrentIsoWeekUtc();

// Builds a deterministic, strictly static binary capability summary (version 0x01, hex-encoded)
// from Windows HIDP_CAPS + report IDs + battery usages. Never reads live HID traffic or serials.
std::string BuildCanonicalHidCapabilitiesHex(const wireless::HidCollectionInfo& c);

// Normalizes fields (lowercase hex, sorted unique UUIDs) and checks strict allowlist compliance
// matching collector/report.schema.json.
bool NormalizeAndValidateHwReport(HwReportPayload& payload, std::string* outError = nullptr);
bool ValidateHwReportPayload(const HwReportPayload& payload, std::string* outError = nullptr);

// Strict allowlist JSON serializer (exact preview shown to user == exact JSON sent on the wire).
std::string SerializeHwReportJson(const HwReportPayload& payload, bool pretty = true);

// Deterministic SHA-256 profile hash matching collector/src/core.mjs:
//   v1|<transport>|<vid>|<pid>|<bcd_device_major>|<interface_num>|<hid_usage_page>|<hid_usage>|<hid_sha256>|<sorted_uuids>|<os_branch>|<gpu_pci>
std::string ComputeHwReportSigHash(const HwReportPayload& payload, std::string* outHidSha256 = nullptr);

// SHA-256 Proof-of-Work matching collector/src/core.mjs (SHA-256(seed + ":" + nonce) has `difficulty` leading 0 bits).
bool HasLeadingZeroBits(const uint8_t* hash, size_t len, int bits);
bool SolvePowChallenge(
    const std::string& seed,
    int difficulty,
    const std::atomic<bool>& stop,
    std::string& outNonce,
    uint64_t maxIterations = 50000000ULL);
bool VerifyPowSolution(const std::string& seed, const std::string& nonce, int difficulty);

// Local deduplication cache (stored strictly inside data dir; never created until a report is actually sent).
class HwReportCache {
public:
    bool Load(const std::wstring& path);
    bool Save(const std::wstring& path) const;
    bool Contains(const std::string& sigHash, int schemaVersion = 1) const;
    void Record(const HwReportCacheEntry& entry);
    const std::vector<HwReportCacheEntry>& Entries() const { return entries_; }
    size_t Size() const { return entries_.size(); }

private:
    std::vector<HwReportCacheEntry> entries_;
};

std::wstring HwReportCacheFilePath(const std::wstring& dataDir);
std::wstring HwReportLastSentFilePath(const std::wstring& dataDir);
std::wstring InstallHwOptInMarkerPath(const std::wstring& dataDir);

// Consumes one-time opt-in marker written by the interactive installer when the user explicitly
// ticked the (unchecked-by-default) checkbox. Always removes the marker; returns true only when
// the marker existed AND IsHwReportAllowed() is true.
bool ConsumeInstallHwOptInMarker(const std::wstring& dataDir);

// Writes a human-readable audit copy of the exact JSON sent to the collector.
bool SaveLastSentHwReportAudit(const std::wstring& dataDir, const std::string& prettyJson);

} // namespace tamado::diag
