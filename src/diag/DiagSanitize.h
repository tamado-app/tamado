#pragma once

// Privacy helpers of the diagnostics export (pure logic, unit-tested in V11Stage2Tests).
//
// The exporter never collects window titles, process lists, device instance paths or USB / EDID
// serial numbers. Everything textual it does collect (product strings, audio endpoint names,
// battery device names) still passes SanitizeDiagText, and identifiers that are only useful for
// matching (endpoint ids, container ids) are replaced by a per-report salted SHA-256 (8 hex).

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "battery/wireless/DeviceProfiles.h"

namespace tamado::diag {

struct DiagPrivacyContext {
    std::wstring userName;      // %USERNAME%
    std::wstring computerName;  // %COMPUTERNAME%
    std::wstring userDomain;    // %USERDOMAIN%
    std::wstring userProfile;   // %USERPROFILE%, e.g. C:\Users\name
    // Names of Bluetooth devices that carry something personal -> their anonymous label. Filled by the
    // exporter so the same name is also removed from notes and other free text.
    std::vector<std::pair<std::wstring, std::wstring>> bluetoothNames;
};

// People name Bluetooth devices after themselves ("Ivan's AirPods Pro", "AirPods — Мария"). Only words
// from a built-in list of brands / product lines and model codes next to them are kept; everything else
// is dropped. "" when no model is recognized.
std::wstring BluetoothModelName(std::wstring_view name);

// True when the name has a word that is neither a known model word nor a generic one ("headphones").
bool HasPersonalPart(std::wstring_view name);

// The name as it may appear in the report: unchanged when nothing personal is in it, otherwise
// "AirPods Pro (BT, наушники, #1a2b3c4d)" or "Bluetooth-наушники #1a2b3c4d".
std::wstring AnonymizeBluetoothName(std::wstring_view name, std::wstring_view category, std::wstring_view hash);

// Replaces the user profile path, any "\Users\<name>\" segment, the user / computer / domain names
// and token-like strings (sk-..., ghp_..., github_pat_..., xox?-..., AKIA..., AIza..., JWT, Bearer <x>,
// long random runs) with neutral placeholders.
std::wstring SanitizeDiagText(std::wstring_view text, const DiagPrivacyContext& ctx);

// 8 lowercase hex characters of SHA-256(salt || UTF-8(value)). Empty value -> empty string.
std::string SaltedShortHash(std::string_view salt, std::wstring_view value);

// Random per-report salt (16 bytes as hex).
std::string MakeDiagSalt();

// JSON string literal (quoted, escaped) from a wide string.
std::string JsonQuote(std::wstring_view text);

uint32_t Crc32(const uint8_t* data, size_t len);

struct ZipEntry {
    std::string name;  // ASCII / UTF-8 file name inside the archive
    std::string data;  // raw bytes
};

// A ZIP archive with "stored" (uncompressed) entries: readable by Explorer and GitHub.
std::string BuildStoredZip(const std::vector<ZipEntry>& entries, uint16_t dosTime, uint16_t dosDate);

// Decides whether a HID collection is safe and useful for passive --listen-hid capture
// (vendor pages, gamepads, battery usages, and non-standard input channels with inLen >= 4,
// while strictly excluding standard keyboard, mouse, and consumer media-key collections).
bool IsListenHidCandidate(
    const wireless::HidCollectionInfo& c,
    const std::vector<wireless::DeviceProfile>& profiles);

// Formats a Bluetooth GATT UUID compactly (e.g. "0x180F" for Bluetooth Base UUID,
// or lowercase "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx" for custom vendor UUIDs).
std::wstring FormatBleUuid(uint32_t data1, uint16_t data2, uint16_t data3, const uint8_t data4[8]);

} // namespace tamado::diag
