#include "diag/HwReport.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>

#include "ai/AiQuotaLogic.h"
#include "ai/MiniJson.h"
#include "app/AppInfo.h"

namespace tamado::diag {

namespace {

constexpr size_t kMaxDescriptorBytes = 4096;
constexpr size_t kMaxBtUuids = 32;
constexpr int kMaxClientPowDifficulty = 22;

bool IsLowerHexChar(char ch) {
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
}

bool IsLowerHexExact(const std::string& s, size_t len) {
    if (s.size() != len) return false;
    return std::all_of(s.begin(), s.end(), IsLowerHexChar);
}

std::string ToLowerAscii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return s;
}

std::string BytesToHexLower(const uint8_t* data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0x0F]);
        out.push_back(kHex[data[i] & 0x0F]);
    }
    return out;
}

bool HexToBytes(const std::string& hex, std::vector<uint8_t>& out) {
    if ((hex.size() & 1u) != 0) return false;
    out.clear();
    out.reserve(hex.size() / 2);
    auto nib = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
        return -1;
    };
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int hi = nib(hex[i]);
        const int lo = nib(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

bool Sha256Bytes(const uint8_t* data, size_t len, uint8_t out[32]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        return false;
    }
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    if (BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0))) {
        if (len == 0 || BCRYPT_SUCCESS(BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0))) {
            ok = BCRYPT_SUCCESS(BCryptFinishHash(hash, out, 32, 0));
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

std::string Sha256Hex(const uint8_t* data, size_t len) {
    uint8_t digest[32]{};
    if (!Sha256Bytes(data, len, digest)) return {};
    return BytesToHexLower(digest, 32);
}

std::string Sha256HexString(std::string_view text) {
    return Sha256Hex(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

bool IsValidAppVersion(const std::string& v) {
    // ^[0-9]{1,2}\.[0-9]{1,2}\.[0-9]{1,3}(-[a-z0-9.]{1,16})?$
    if (v.empty() || v.size() > 30) return false;
    size_t pos = 0;
    auto readDigits = [&](size_t minD, size_t maxD) -> bool {
        size_t cnt = 0;
        while (pos < v.size() && v[pos] >= '0' && v[pos] <= '9') {
            ++pos;
            ++cnt;
        }
        return cnt >= minD && cnt <= maxD;
    };
    if (!readDigits(1, 2) || pos >= v.size() || v[pos++] != '.') return false;
    if (!readDigits(1, 2) || pos >= v.size() || v[pos++] != '.') return false;
    if (!readDigits(1, 3)) return false;
    if (pos == v.size()) return true;
    if (v[pos++] != '-') return false;
    const size_t suffixLen = v.size() - pos;
    if (suffixLen < 1 || suffixLen > 16) return false;
    for (; pos < v.size(); ++pos) {
        const char ch = v[pos];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '.')) return false;
    }
    return true;
}

bool IsValidOsBranch(const std::string& b) {
    // ^(10|11)-[0-9A-Za-z]{2,8}$
    if (b.size() < 5 || b.size() > 11) return false;
    if (b.rfind("10-", 0) != 0 && b.rfind("11-", 0) != 0) return false;
    for (size_t i = 3; i < b.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(b[i]);
        if (!std::isalnum(ch)) return false;
    }
    return true;
}

bool IsValidUsageHex(const std::string& s) {
    if (s.empty()) return true;
    return s.size() == 6 && s[0] == '0' && s[1] == 'x' && IsLowerHexExact(s.substr(2), 4);
}

bool IsValidBtUuid(const std::string& s) {
    if (s.size() == 6 && s[0] == '0' && s[1] == 'x') {
        return IsLowerHexExact(s.substr(2), 4);
    }
    // xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx
    if (s.size() != 36) return false;
    for (size_t i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else if (!IsLowerHexChar(s[i])) {
            return false;
        }
    }
    return true;
}

void AppendU16Be(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

void AppendI32Be(std::vector<uint8_t>& buf, int32_t v) {
    const uint32_t u = static_cast<uint32_t>(v);
    buf.push_back(static_cast<uint8_t>((u >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((u >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((u >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(u & 0xFF));
}

bool ReadPolicyDwordDisabled(HKEY root) {
    DWORD val = 0;
    DWORD size = sizeof(val);
    if (RegGetValueW(root, kPolicyRegKey, L"DisableHardwareReports",
                     RRF_RT_REG_DWORD, nullptr, &val, &size) == ERROR_SUCCESS) {
        return val != 0;
    }
    return false;
}

} // namespace

bool IsHwReportDisabledByPolicy() {
    return ReadPolicyDwordDisabled(HKEY_LOCAL_MACHINE) || ReadPolicyDwordDisabled(HKEY_CURRENT_USER);
}

bool IsHwReportAllowed() {
    return IsHwReportCompiledIn() && !IsHwReportDisabledByPolicy();
}

std::wstring DefaultHwCollectorUrl() {
#if TAMADO_ENABLE_HW_REPORT
#ifdef TAMADO_HW_COLLECTOR_URL_LITERAL
    const std::wstring configured = Utf8ToWide(TAMADO_HW_COLLECTOR_URL_LITERAL);
    if (!configured.empty()) return configured;
#endif
    return kDefaultHwCollectorUrl;
#else
    return {};
#endif
}

bool IsValidCollectorBaseUrl(const std::wstring& url) {
    if (url.empty() || url.size() > 512) return false;
    const bool isHttps = url.rfind(L"https://", 0) == 0;
    const bool isLocalHttp = url.rfind(L"http://127.0.0.1:", 0) == 0 ||
                             url.rfind(L"http://localhost:", 0) == 0;
    if (!isHttps && !isLocalHttp) return false;
    const size_t schemeEnd = url.find(L"://");
    if (schemeEnd == std::wstring::npos) return false;
    const size_t hostStart = schemeEnd + 3;
    size_t hostEnd = url.find_first_of(L":/", hostStart);
    if (hostEnd == std::wstring::npos) hostEnd = url.size();
    const std::wstring host = url.substr(hostStart, hostEnd - hostStart);
    if (host.empty()) return false;
    if (IsBlockedAiHost(host)) return false;
    return true;
}

std::string FormatHex4Lower(uint16_t v) {
    char buf[8]{};
    std::snprintf(buf, sizeof(buf), "%04x", static_cast<unsigned>(v));
    return buf;
}

std::string FormatUsageHexLower(uint16_t v) {
    char buf[10]{};
    std::snprintf(buf, sizeof(buf), "0x%04x", static_cast<unsigned>(v));
    return buf;
}

std::string NormalizeOsBranch(uint32_t major, uint32_t build, std::wstring_view displayVersion) {
    const bool win11 = (major >= 10 && build >= 22000);
    std::string prefix = win11 ? "11-" : "10-";

    std::string ver;
    for (wchar_t ch : displayVersion) {
        if ((ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z')) {
            ver.push_back(static_cast<char>(ch));
            if (ver.size() >= 8) break;
        }
    }
    if (ver.size() >= 2 && ver.size() <= 8) {
        return prefix + ver;
    }
    if (build >= 26200) return "11-25H2";
    if (build >= 26100) return "11-24H2";
    if (build >= 22631) return "11-23H2";
    if (build >= 22621) return "11-22H2";
    if (build >= 22000) return "11-21H2";
    if (build >= 19045) return "10-22H2";
    return prefix + "other";
}

std::string CurrentIsoWeekUtc() {
    std::time_t now = std::time(nullptr);
    std::tm utc{};
    gmtime_s(&utc, &now);
    // Shift to Thursday of the current ISO week so year/week are exact.
    const int isoDow = (utc.tm_wday == 0) ? 7 : utc.tm_wday;
    utc.tm_mday += (4 - isoDow);
    std::time_t thu = _mkgmtime(&utc);
    if (thu == static_cast<std::time_t>(-1)) return "2026-W01";
    std::tm thuTm{};
    gmtime_s(&thuTm, &thu);
    const int isoYear = thuTm.tm_year + 1900;
    const int isoWeek = (thuTm.tm_yday / 7) + 1;
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%04d-W%02d", isoYear, std::clamp(isoWeek, 1, 53));
    return buf;
}

std::string BuildCanonicalHidCapabilitiesHex(const wireless::HidCollectionInfo& c) {
    // Version 0x01 canonical static HID capability record:
    //   [0x01] [usagePage u16] [usage u16] [inLen u16] [outLen u16] [featLen u16]
    //   [nIn u8][inIds...] [nOut u8][outIds...] [nFeat u8][featIds...]
    //   [nBatt u8][kind u8, reportId u8, page u16, usage u16, min i32, max i32]...
    std::vector<uint8_t> buf;
    buf.reserve(64);
    buf.push_back(0x01);
    AppendU16Be(buf, c.usagePage);
    AppendU16Be(buf, c.usage);
    AppendU16Be(buf, c.inLen);
    AppendU16Be(buf, c.outLen);
    AppendU16Be(buf, c.featLen);

    auto appendIds = [&](std::vector<uint8_t> ids) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        if (ids.size() > 64) ids.resize(64);
        buf.push_back(static_cast<uint8_t>(ids.size()));
        for (uint8_t id : ids) buf.push_back(id);
    };
    appendIds(c.inputReportIds);
    appendIds(c.outputReportIds);
    appendIds(c.featureReportIds);

    auto usages = c.batteryUsages;
    std::sort(usages.begin(), usages.end(), [](const auto& a, const auto& b) {
        if (a.kind != b.kind) return a.kind < b.kind;
        if (a.reportId != b.reportId) return a.reportId < b.reportId;
        if (a.usagePage != b.usagePage) return a.usagePage < b.usagePage;
        if (a.usage != b.usage) return a.usage < b.usage;
        if (a.logicalMin != b.logicalMin) return a.logicalMin < b.logicalMin;
        return a.logicalMax < b.logicalMax;
    });
    if (usages.size() > 16) usages.resize(16);
    buf.push_back(static_cast<uint8_t>(usages.size()));
    for (const auto& u : usages) {
        buf.push_back(static_cast<uint8_t>(u.kind));
        buf.push_back(u.reportId);
        AppendU16Be(buf, u.usagePage);
        AppendU16Be(buf, u.usage);
        AppendI32Be(buf, u.logicalMin);
        AppendI32Be(buf, u.logicalMax);
    }

    if (buf.size() > kMaxDescriptorBytes) buf.resize(kMaxDescriptorBytes);
    return BytesToHexLower(buf.data(), buf.size());
}

bool NormalizeAndValidateHwReport(HwReportPayload& p, std::string* outError) {
    p.appVersion = ToLowerAscii(p.appVersion);
    p.osArch = ToLowerAscii(p.osArch);
    p.gpuPciVendor = ToLowerAscii(p.gpuPciVendor);
    p.gpuPciDevice = ToLowerAscii(p.gpuPciDevice);
    p.device.transport = ToLowerAscii(p.device.transport);
    p.device.vid = ToLowerAscii(p.device.vid);
    p.device.pid = ToLowerAscii(p.device.pid);
    p.device.bcdDeviceMajor = ToLowerAscii(p.device.bcdDeviceMajor);
    p.device.hidUsagePage = ToLowerAscii(p.device.hidUsagePage);
    p.device.hidUsage = ToLowerAscii(p.device.hidUsage);
    p.device.hidReportDescriptorHex = ToLowerAscii(p.device.hidReportDescriptorHex);

    std::set<std::string> uniqUuids;
    for (const auto& u : p.device.btServiceUuids) {
        uniqUuids.insert(ToLowerAscii(u));
    }
    p.device.btServiceUuids.assign(uniqUuids.begin(), uniqUuids.end());

    return ValidateHwReportPayload(p, outError);
}

bool ValidateHwReportPayload(const HwReportPayload& p, std::string* outError) {
    auto fail = [&](const char* msg) {
        if (outError) *outError = msg;
        return false;
    };
    if (p.schemaVersion != 1) return fail("unsupported_schema_version");
    if (!IsValidAppVersion(p.appVersion)) return fail("invalid_app_version");
    if (!IsValidOsBranch(p.osBranch)) return fail("invalid_os_branch");
    if (p.osArch != "x64" && p.osArch != "arm64" && p.osArch != "x86") return fail("invalid_os_arch");

    if (p.gpuPciVendor.empty() != p.gpuPciDevice.empty()) return fail("incomplete_gpu_pci");
    if (!p.gpuPciVendor.empty() && (!IsLowerHexExact(p.gpuPciVendor, 4) || !IsLowerHexExact(p.gpuPciDevice, 4))) {
        return fail("invalid_gpu_pci");
    }

    const auto& d = p.device;
    if (d.transport != "usb" && d.transport != "bt_classic" && d.transport != "ble") return fail("invalid_transport");
    if (!IsLowerHexExact(d.vid, 4)) return fail("invalid_vid");
    if (!IsLowerHexExact(d.pid, 4)) return fail("invalid_pid");
    if (d.bcdDeviceMajor.size() > 4 || !std::all_of(d.bcdDeviceMajor.begin(), d.bcdDeviceMajor.end(), IsLowerHexChar)) {
        return fail("invalid_bcd_device_major");
    }
    if (d.interfaceNum < -1 || d.interfaceNum > 255) return fail("invalid_interface_num");
    if (!IsValidUsageHex(d.hidUsagePage)) return fail("invalid_hid_usage_page");
    if (!IsValidUsageHex(d.hidUsage)) return fail("invalid_hid_usage");
    if ((d.hidReportDescriptorHex.size() & 1u) != 0 || d.hidReportDescriptorHex.size() > kMaxDescriptorBytes * 2 ||
        !std::all_of(d.hidReportDescriptorHex.begin(), d.hidReportDescriptorHex.end(), IsLowerHexChar)) {
        return fail("invalid_hid_descriptor");
    }
    if (d.btServiceUuids.size() > kMaxBtUuids) return fail("too_many_bt_uuids");
    for (const auto& u : d.btServiceUuids) {
        if (!IsValidBtUuid(u)) return fail("invalid_bt_uuid");
    }
    return true;
}

std::string SerializeHwReportJson(const HwReportPayload& p, bool pretty) {
    const char* nl = pretty ? "\n" : "";
    const char* i1 = pretty ? "  " : "";
    const char* i2 = pretty ? "    " : "";
    const char* sp = pretty ? " " : "";

    std::ostringstream oss;
    oss << "{" << nl
        << i1 << "\"schema_version\":" << sp << p.schemaVersion << "," << nl
        << i1 << "\"app_version\":" << sp << "\"" << EscapeJsonString(p.appVersion) << "\"," << nl
        << i1 << "\"os\":" << sp << "{" << nl
        << i2 << "\"family\":" << sp << "\"windows\"," << nl
        << i2 << "\"branch\":" << sp << "\"" << EscapeJsonString(p.osBranch) << "\"," << nl
        << i2 << "\"arch\":" << sp << "\"" << EscapeJsonString(p.osArch) << "\"" << nl
        << i1 << "}," << nl
        << i1 << "\"gpu\":" << sp << "{" << nl
        << i2 << "\"pci_vendor\":" << sp << "\"" << EscapeJsonString(p.gpuPciVendor) << "\"," << nl
        << i2 << "\"pci_device\":" << sp << "\"" << EscapeJsonString(p.gpuPciDevice) << "\"" << nl
        << i1 << "}," << nl
        << i1 << "\"device\":" << sp << "{" << nl
        << i2 << "\"transport\":" << sp << "\"" << EscapeJsonString(p.device.transport) << "\"," << nl
        << i2 << "\"vid\":" << sp << "\"" << EscapeJsonString(p.device.vid) << "\"," << nl
        << i2 << "\"pid\":" << sp << "\"" << EscapeJsonString(p.device.pid) << "\"," << nl
        << i2 << "\"bcd_device_major\":" << sp << "\"" << EscapeJsonString(p.device.bcdDeviceMajor) << "\"," << nl
        << i2 << "\"interface_num\":" << sp << p.device.interfaceNum << "," << nl
        << i2 << "\"hid_usage_page\":" << sp << "\"" << EscapeJsonString(p.device.hidUsagePage) << "\"," << nl
        << i2 << "\"hid_usage\":" << sp << "\"" << EscapeJsonString(p.device.hidUsage) << "\"," << nl
        << i2 << "\"hid_report_descriptor_hex\":" << sp << "\"" << EscapeJsonString(p.device.hidReportDescriptorHex) << "\"," << nl
        << i2 << "\"bt_service_uuids\":" << sp << "[";

    for (size_t i = 0; i < p.device.btServiceUuids.size(); ++i) {
        if (i > 0) oss << "," << sp;
        oss << "\"" << EscapeJsonString(p.device.btServiceUuids[i]) << "\"";
    }
    oss << "]" << nl
        << i1 << "}" << nl
        << "}";
    if (pretty) oss << "\n";
    return oss.str();
}

std::string ComputeHwReportSigHash(const HwReportPayload& p, std::string* outHidSha256) {
    std::string hidSha256;
    if (!p.device.hidReportDescriptorHex.empty()) {
        std::vector<uint8_t> raw;
        if (HexToBytes(p.device.hidReportDescriptorHex, raw)) {
            hidSha256 = Sha256Hex(raw.data(), raw.size());
        }
    }
    if (outHidSha256) *outHidSha256 = hidSha256;

    std::vector<std::string> uuids = p.device.btServiceUuids;
    std::sort(uuids.begin(), uuids.end());
    uuids.erase(std::unique(uuids.begin(), uuids.end()), uuids.end());
    std::string uuidsJoined;
    for (size_t i = 0; i < uuids.size(); ++i) {
        if (i > 0) uuidsJoined.push_back(',');
        uuidsJoined += uuids[i];
    }

    const std::string gpuPci = (!p.gpuPciVendor.empty() && !p.gpuPciDevice.empty())
                                   ? (p.gpuPciVendor + ":" + p.gpuPciDevice)
                                   : std::string{};

    std::ostringstream canonical;
    canonical << "v1|"
              << p.device.transport << '|'
              << p.device.vid << '|'
              << p.device.pid << '|'
              << p.device.bcdDeviceMajor << '|'
              << p.device.interfaceNum << '|'
              << p.device.hidUsagePage << '|'
              << p.device.hidUsage << '|'
              << hidSha256 << '|'
              << uuidsJoined << '|'
              << p.osBranch << '|'
              << gpuPci;
    return Sha256HexString(canonical.str());
}

bool HasLeadingZeroBits(const uint8_t* hash, size_t len, int bits) {
    if (!hash || bits < 0 || static_cast<size_t>(bits) > len * 8) return false;
    const int fullBytes = bits / 8;
    const int remBits = bits % 8;
    for (int i = 0; i < fullBytes; ++i) {
        if (hash[i] != 0) return false;
    }
    if (remBits > 0) {
        const uint8_t mask = static_cast<uint8_t>(0xFFu << (8 - remBits));
        if ((hash[fullBytes] & mask) != 0) return false;
    }
    return true;
}

bool SolvePowChallenge(
    const std::string& seed,
    int difficulty,
    const std::atomic<bool>& stop,
    std::string& outNonce,
    uint64_t maxIterations) {
    outNonce.clear();
    if (seed.size() < 16 || seed.size() > 128) return false;
    if (difficulty < 1 || difficulty > kMaxClientPowDifficulty) return false;

    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_HASH_REUSABLE_FLAG))) {
        return false;
    }
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool solved = false;
    if (BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, BCRYPT_HASH_REUSABLE_FLAG))) {
        std::string prefix = seed + ":";
        char numBuf[32]{};
        uint8_t digest[32]{};
        for (uint64_t n = 0; n < maxIterations; ++n) {
            if ((n & 0x3FFu) == 0 && stop.load()) break;
            const int nLen = std::snprintf(numBuf, sizeof(numBuf), "%llu", static_cast<unsigned long long>(n));
            if (nLen <= 0) break;
            if (!BCRYPT_SUCCESS(BCryptHashData(hash, reinterpret_cast<PUCHAR>(prefix.data()),
                                               static_cast<ULONG>(prefix.size()), 0))) {
                break;
            }
            if (!BCRYPT_SUCCESS(BCryptHashData(hash, reinterpret_cast<PUCHAR>(numBuf),
                                               static_cast<ULONG>(nLen), 0))) {
                break;
            }
            if (!BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0))) {
                break;
            }
            if (HasLeadingZeroBits(digest, sizeof(digest), difficulty)) {
                outNonce.assign(numBuf, static_cast<size_t>(nLen));
                solved = true;
                break;
            }
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return solved;
}

bool VerifyPowSolution(const std::string& seed, const std::string& nonce, int difficulty) {
    if (seed.size() < 16 || seed.size() > 128 || nonce.empty() || nonce.size() > 32) return false;
    if (difficulty < 1 || difficulty > 28) return false;
    const std::string msg = seed + ":" + nonce;
    uint8_t digest[32]{};
    if (!Sha256Bytes(reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), digest)) return false;
    return HasLeadingZeroBits(digest, sizeof(digest), difficulty);
}

bool HwReportCache::Load(const std::wstring& path) {
    entries_.clear();
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return false;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    JsonValue root;
    if (!ParseJson(raw, root) || !root.IsObject()) return false;
    const auto* arr = root.Get("sent");
    if (!arr || !arr->IsArray()) return true;
    for (const auto& item : arr->ArrayItems()) {
        if (!item.IsObject()) continue;
        HwReportCacheEntry e;
        if (const auto* v = item.Get("sig_hash")) e.sigHash = v->AsString();
        if (const auto* v = item.Get("schema_version")) e.schemaVersion = static_cast<int>(v->AsDouble(1));
        if (const auto* v = item.Get("vid_pid")) e.vidPid = v->AsString();
        if (const auto* v = item.Get("transport")) e.transport = v->AsString();
        if (const auto* v = item.Get("sent_week")) e.sentWeek = v->AsString();
        if (const auto* v = item.Get("auto")) e.automatic = v->AsBool(false);
        if (e.sigHash.size() == 64) entries_.push_back(std::move(e));
    }
    return true;
}

bool HwReportCache::Save(const std::wstring& path) const {
    std::ostringstream oss;
    oss << "{\n  \"sent\": [\n";
    for (size_t i = 0; i < entries_.size(); ++i) {
        const auto& e = entries_[i];
        oss << "    { \"sig_hash\": \"" << EscapeJsonString(e.sigHash)
            << "\", \"schema_version\": " << e.schemaVersion
            << ", \"vid_pid\": \"" << EscapeJsonString(e.vidPid)
            << "\", \"transport\": \"" << EscapeJsonString(e.transport)
            << "\", \"sent_week\": \"" << EscapeJsonString(e.sentWeek)
            << "\", \"auto\": " << (e.automatic ? "true" : "false") << " }";
        if (i + 1 < entries_.size()) oss << ",";
        oss << "\n";
    }
    oss << "  ]\n}\n";

    const std::wstring tmpPath = path + L".tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        const std::string data = oss.str();
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out.good()) return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

bool HwReportCache::Contains(const std::string& sigHash, int schemaVersion) const {
    return std::any_of(entries_.begin(), entries_.end(), [&](const HwReportCacheEntry& e) {
        return e.sigHash == sigHash && e.schemaVersion == schemaVersion;
    });
}

void HwReportCache::Record(const HwReportCacheEntry& entry) {
    if (entry.sigHash.size() != 64) return;
    for (auto& existing : entries_) {
        if (existing.sigHash == entry.sigHash && existing.schemaVersion == entry.schemaVersion) {
            existing = entry;
            return;
        }
    }
    entries_.push_back(entry);
}

std::wstring HwReportCacheFilePath(const std::wstring& dataDir) {
    return dataDir + L"\\hw_report_cache.json";
}

std::wstring HwReportLastSentFilePath(const std::wstring& dataDir) {
    return dataDir + L"\\hw_report_last_sent.json";
}

std::wstring InstallHwOptInMarkerPath(const std::wstring& dataDir) {
    return dataDir + L"\\install_hw_optin.flag";
}

bool ConsumeInstallHwOptInMarker(const std::wstring& dataDir) {
    if (dataDir.empty()) return false;
    const std::wstring path = InstallHwOptInMarkerPath(dataDir);
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }
    DeleteFileW(path.c_str());
    return IsHwReportAllowed();
}

bool SaveLastSentHwReportAudit(const std::wstring& dataDir, const std::string& prettyJson) {
    if (dataDir.empty() || prettyJson.empty()) return false;
    const std::wstring path = HwReportLastSentFilePath(dataDir);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out.write(prettyJson.data(), static_cast<std::streamsize>(prettyJson.size()));
    return out.good();
}

} // namespace tamado::diag
