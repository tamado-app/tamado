#include "diag/HwReportClient.h"

#include <windows.h>
#include <dxgi.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <map>
#include <set>
#include <sstream>

#include "ai/HttpClient.h"
#include "ai/MiniJson.h"
#include "app/AppInfo.h"
#include "app/I18n.h"
#include "battery/wireless/DeviceProfiles.h"
#include "battery/wireless/HidAccess.h"

namespace tamado::diag {

namespace {

std::wstring ReadRegSz(HKEY root, const wchar_t* sub, const wchar_t* name) {
    wchar_t buf[256]{};
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, sub, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return buf;
}

std::string QueryCurrentOsBranch() {
    DWORD major = 10;
    DWORD build = 0;
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        if (auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))) {
            RTL_OSVERSIONINFOW vi{};
            vi.dwOSVersionInfoSize = sizeof(vi);
            if (fn(&vi) == 0) {
                major = vi.dwMajorVersion;
                build = vi.dwBuildNumber;
            }
        }
    }
    const std::wstring displayVer = ReadRegSz(
        HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion");
    return NormalizeOsBranch(major, build, displayVer);
}

std::string QueryCurrentOsArch() {
#if defined(_M_ARM64)
    return "arm64";
#elif defined(_M_X64)
    return "x64";
#else
    return "x86";
#endif
}

void QueryPrimaryGpuPci(std::string& outVendor, std::string& outDevice) {
    outVendor.clear();
    outDevice.clear();
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) {
        return;
    }
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc))) {
            const bool isSoftware = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
            if (!isSoftware && desc.VendorId != 0 && desc.DeviceId != 0) {
                outVendor = FormatHex4Lower(static_cast<uint16_t>(desc.VendorId & 0xFFFFu));
                outDevice = FormatHex4Lower(static_cast<uint16_t>(desc.DeviceId & 0xFFFFu));
                adapter->Release();
                break;
            }
        }
        adapter->Release();
    }
    factory->Release();
}

int CollectionPriority(const wireless::HidCollectionInfo& c) {
    int score = 0;
    if (c.usagePage >= 0xFF00) score += 100;
    if (!c.batteryUsages.empty()) score += 80;
    if (c.usagePage == 0x01 && (c.usage == 0x04 || c.usage == 0x05)) score += 60; // gamepad/joystick
    if (c.featLen > 0) score += 20;
    if (c.outLen > 0) score += 15;
    if (c.inLen > 0) score += 10;
    if (c.usagePage == 0x0C) score += 5; // consumer control
    return score;
}

std::string FormatBcdMajor(uint16_t version) {
    if (version == 0) return {};
    const uint8_t major = static_cast<uint8_t>((version >> 8) & 0xFFu);
    char buf[8]{};
    std::snprintf(buf, sizeof(buf), "%02x", static_cast<unsigned>(major));
    return buf;
}

bool MatchesKnownProfile(const wireless::HidCollectionInfo& c, const std::vector<wireless::DeviceProfile>& profiles) {
    for (const auto& p : profiles) {
        if (p.family == wireless::ProtocolFamily::None || p.family == wireless::ProtocolFamily::Forbidden) continue;
        if (p.vid != c.vid) continue;
        if (!p.pids.empty()) {
            if (std::find(p.pids.begin(), p.pids.end(), c.pid) != p.pids.end()) return true;
        } else if (wireless::ProfileMatches(p, c, {})) {
            return true;
        }
    }
    return false;
}

bool MatchesLiveKnownDevice(const wireless::HidCollectionInfo& c, const std::vector<BatteryDeviceView>& knownDevices) {
    const std::wstring vidPidUpper = wireless::FormatVidPid(c.vid, c.pid);
    for (const auto& d : knownDevices) {
        if (d.percent < 0) continue;
        if (!c.containerId.empty() && !d.containerId.empty() && _wcsicmp(c.containerId.c_str(), d.containerId.c_str()) == 0) {
            return true;
        }
        if (d.id.find(vidPidUpper) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

std::wstring FindKnownDeviceName(const wireless::HidCollectionInfo& c, const std::vector<BatteryDeviceView>& knownDevices) {
    const std::wstring vidPidUpper = wireless::FormatVidPid(c.vid, c.pid);
    for (const auto& d : knownDevices) {
        if (d.name.empty()) continue;
        if (!c.containerId.empty() && !d.containerId.empty() && _wcsicmp(c.containerId.c_str(), d.containerId.c_str()) == 0) {
            return d.name;
        }
        if (d.id.find(vidPidUpper) != std::wstring::npos) {
            return d.name;
        }
    }
    return {};
}

std::wstring ToLowerAsciiWide(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        if (ch >= L'A' && ch <= L'Z') out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        else out.push_back(ch);
    }
    return out;
}

std::wstring TrimSpaces(std::wstring s) {
    while (!s.empty() && std::iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && std::iswspace(s.back())) s.pop_back();
    return s;
}

bool ContainsAsciiWord(const std::wstring& hayLower, const wchar_t* word) {
    const std::wstring needle(word);
    size_t pos = 0;
    while ((pos = hayLower.find(needle, pos)) != std::wstring::npos) {
        const bool leftOk = (pos == 0) || !std::iswalnum(hayLower[pos - 1]);
        const size_t end = pos + needle.size();
        const bool rightOk = (end >= hayLower.size()) || !std::iswalnum(hayLower[end]);
        if (leftOk && rightOk) return true;
        pos += 1;
    }
    return false;
}

std::wstring TrimSlashEnd(std::wstring s) {
    while (!s.empty() && s.back() == L'/') s.pop_back();
    return s;
}

} // namespace

bool IsVirtualOrSystemHidCandidate(const wireless::HidCollectionInfo& c) {
    if (c.isSystemBattery || c.isVirtual) return true;
    if (c.vid == 0 || c.pid == 0) return true;
    // Microsoft Virtual HID Framework (HID VHF Driver: 045e:0111, dummy 045e:0000) and vJoy (1234:bead).
    if (c.vid == 0x045E && (c.pid == 0x0000 || c.pid == 0x0111)) return true;
    if (c.vid == 0x1234 && c.pid == 0xBEAD) return true;
    // Built-in motherboard RGB controllers (e.g. MSI Mystic Light 0db0:0076) are never wireless peripherals.
    if (c.vid == 0x0DB0 && c.pid == 0x0076) return true;
    // UPS / Power Device / Battery System collections are never user peripherals.
    if (c.usagePage == 0x0084 || c.usagePage == 0x0085) return true;
    if (c.vid == 0x051D || c.vid == 0x0764 || c.vid == 0x0463 || c.vid == 0x10AF) return true;

    const std::wstring pathLow = ToLowerAsciiWide(c.path);
    static constexpr const wchar_t* kVirtualPathTokens[] = {
        L"hid#vhf", L"vhf_", L"vhfum", L"converteddevice", L"#root#", L"\\root#",
        L"swd#", L"umb#", L"rdp_", L"vigem", L"vjoy", L"hidhide", L"parsec"
    };
    for (const wchar_t* tok : kVirtualPathTokens) {
        if (pathLow.find(tok) != std::wstring::npos) return true;
    }

    const std::wstring nameLow = ToLowerAsciiWide(c.productName);
    if (!nameLow.empty()) {
        if (ContainsAsciiWord(nameLow, L"vhf")) return true;
        static constexpr const wchar_t* kVirtualNameTokens[] = {
            L"virtual hid", L"virtual mouse", L"virtual keyboard", L"virtual input",
            L"virtual device", L"virtual gamepad", L"virtual controller",
            L"vjoy", L"vigem", L"hidhide", L"remote desktop"
        };
        for (const wchar_t* tok : kVirtualNameTokens) {
            if (nameLow.find(tok) != std::wstring::npos) return true;
        }
    }
    return false;
}

std::vector<HwReportCandidate> BuildHwReportCandidatesFromData(
    const std::string& osBranch,
    const std::string& osArch,
    const std::string& gpuPciVendor,
    const std::string& gpuPciDevice,
    const std::vector<wireless::HidCollectionInfo>& hidCols,
    const std::vector<BatteryDeviceView>& knownDevices,
    const HwReportCache& cache) {
    // Group by physical device key and keep the single most informative HID collection per device.
    // Also remember if any collection of the same physical device carries a friendly productName or usage category.
    std::map<std::wstring, const wireless::HidCollectionInfo*> bestByDevice;
    std::map<std::wstring, std::wstring> bestNameByDevice;
    std::map<std::wstring, DeviceCategory> categoryByDevice;
    for (const auto& c : hidCols) {
        if (IsVirtualOrSystemHidCandidate(c)) continue;
        const std::wstring key = c.DeviceKey();
        const auto it = bestByDevice.find(key);
        if (it == bestByDevice.end() || CollectionPriority(c) > CollectionPriority(*it->second)) {
            bestByDevice[key] = &c;
        }
        const std::wstring cleanProd = TrimSpaces(c.productName);
        if (!cleanProd.empty() && bestNameByDevice[key].empty()) {
            bestNameByDevice[key] = cleanProd;
        }
        const DeviceCategory cat = wireless::CategoryFromUsage(c.usagePage, c.usage);
        if (cat != DeviceCategory::Other && categoryByDevice[key] == DeviceCategory::Other) {
            categoryByDevice[key] = cat;
        }
    }

    const auto& builtinProfiles = wireless::BuiltinDeviceProfiles();
    std::vector<HwReportCandidate> out;
    std::set<std::string> seenHashes;

    for (const auto& [devKey, colPtr] : bestByDevice) {
        const auto& c = *colPtr;
        HwReportPayload payload;
        payload.schemaVersion = 1;
        payload.appVersion = kAppVersionUtf8;
        payload.osBranch = osBranch;
        payload.osArch = osArch;
        payload.gpuPciVendor = gpuPciVendor;
        payload.gpuPciDevice = gpuPciDevice;

        payload.device.transport = c.bluetoothLe ? "ble" : (c.bluetooth ? "bt_classic" : "usb");
        payload.device.vid = FormatHex4Lower(c.vid);
        payload.device.pid = FormatHex4Lower(c.pid);
        payload.device.bcdDeviceMajor = FormatBcdMajor(c.version);
        payload.device.interfaceNum = std::clamp(c.interfaceNumber, -1, 255);
        payload.device.hidUsagePage = c.usagePage ? FormatUsageHexLower(c.usagePage) : std::string{};
        payload.device.hidUsage = c.usage ? FormatUsageHexLower(c.usage) : std::string{};
        payload.device.hidReportDescriptorHex = BuildCanonicalHidCapabilitiesHex(c);

        if (!NormalizeAndValidateHwReport(payload)) continue;

        const std::string sig = ComputeHwReportSigHash(payload);
        if (sig.size() != 64 || !seenHashes.insert(sig).second) continue;

        HwReportCandidate cand;
        const std::wstring vidPidLabel = Utf8ToWide(payload.device.vid + ":" + payload.device.pid);
        const std::wstring knownName = TrimSpaces(FindKnownDeviceName(c, knownDevices));
        const std::wstring prodName = !TrimSpaces(c.productName).empty() ? TrimSpaces(c.productName) : bestNameByDevice[devKey];
        if (!knownName.empty() && (prodName.empty() || wireless::IsGenericReceiverName(prodName))) {
            cand.displayLabel = knownName;
        } else if (!prodName.empty()) {
            cand.displayLabel = prodName;
        } else {
            const DeviceCategory cat = categoryByDevice[devKey];
            const std::wstring kind = (cat == DeviceCategory::Mouse)      ? Tr("hwreport.dev.mouse")
                                    : (cat == DeviceCategory::Keyboard)   ? Tr("hwreport.dev.keyboard")
                                    : (cat == DeviceCategory::Controller) ? Tr("hwreport.dev.controller")
                                                                          : Tr("hwreport.dev.generic");
            cand.displayLabel = kind + L" (" + vidPidLabel + L")";
        }
        cand.isKnownSupported = MatchesKnownProfile(c, builtinProfiles) || MatchesLiveKnownDevice(c, knownDevices);
        cand.alreadySent = cache.Contains(sig, payload.schemaVersion);
        cand.sigHash = sig;
        cand.payload = std::move(payload);
        out.push_back(std::move(cand));
    }

    // Unknown, unsent devices first; then unknown sent; then known supported devices.
    std::sort(out.begin(), out.end(), [](const HwReportCandidate& a, const HwReportCandidate& b) {
        const int rankA = (a.isKnownSupported ? 2 : 0) + (a.alreadySent ? 1 : 0);
        const int rankB = (b.isKnownSupported ? 2 : 0) + (b.alreadySent ? 1 : 0);
        if (rankA != rankB) return rankA < rankB;
        if (a.payload.device.vid != b.payload.device.vid) return a.payload.device.vid < b.payload.device.vid;
        return a.payload.device.pid < b.payload.device.pid;
    });
    return out;
}

std::vector<HwReportCandidate> CollectLiveHwReportCandidates(
    const std::vector<BatteryDeviceView>& knownDevices,
    const std::wstring& dataDir,
    const std::atomic<bool>& stop) {
    wireless::HidEnumOptions enumOpts;
    enumOpts.stop = &stop;
    const auto hidCols = wireless::EnumerateHidCollections(enumOpts);

    const std::string osBranch = QueryCurrentOsBranch();
    const std::string osArch = QueryCurrentOsArch();
    std::string gpuVendor, gpuDevice;
    QueryPrimaryGpuPci(gpuVendor, gpuDevice);

    HwReportCache cache;
    if (!dataDir.empty()) {
        cache.Load(HwReportCacheFilePath(dataDir));
    }
    return BuildHwReportCandidatesFromData(osBranch, osArch, gpuVendor, gpuDevice, hidCols, knownDevices, cache);
}

HwReportSendResult SendHwReport(
    const HwReportPayload& rawPayload,
    const std::wstring& collectorBaseUrl,
    const std::wstring& dataDir,
    bool automatic,
    const std::atomic<bool>& stop) {
    HwReportSendResult res;
#if !TAMADO_ENABLE_HW_REPORT
    (void)rawPayload;
    (void)collectorBaseUrl;
    (void)dataDir;
    (void)automatic;
    (void)stop;
    res.status = HwReportSendStatus::DisabledByPolicy;
    res.message = Tr("hwreport.status.disabled");
    return res;
#else
    if (!IsHwReportAllowed()) {
        res.status = HwReportSendStatus::DisabledByPolicy;
        res.message = Tr("hwreport.status.disabled");
        return res;
    }

    HwReportPayload payload = rawPayload;
    std::string valErr;
    if (!NormalizeAndValidateHwReport(payload, &valErr)) {
        res.status = HwReportSendStatus::InvalidPayload;
        res.message = Tr("hwreport.status.invalid");
        return res;
    }

    res.sigHash = ComputeHwReportSigHash(payload);

    HwReportCache cache;
    if (!dataDir.empty()) {
        cache.Load(HwReportCacheFilePath(dataDir));
        if (cache.Contains(res.sigHash, payload.schemaVersion)) {
            res.status = HwReportSendStatus::AlreadySent;
            res.message = Tr("hwreport.status.already_sent");
            return res;
        }
    }

    const std::wstring baseUrl = TrimSlashEnd(collectorBaseUrl);
    if (baseUrl.empty()) {
        res.status = HwReportSendStatus::NotConfigured;
        res.message = Tr("hwreport.status.not_configured");
        return res;
    }
    if (!IsValidCollectorBaseUrl(baseUrl)) {
        res.status = HwReportSendStatus::InvalidUrl;
        res.message = Tr("hwreport.status.invalid_url");
        return res;
    }

    // Step 1: Fetch stateless HMAC-signed Proof-of-Work challenge.
    const HttpResponse chResp = HttpGetJson(
        baseUrl + L"/v1/challenge",
        {{L"Accept", L"application/json"}},
        stop,
        10000);
    if (!chResp.ok) {
        res.httpStatus = chResp.statusCode;
        res.status = HwReportSendStatus::ChallengeFailed;
        res.message = chResp.errorMessage.empty() ? Tr("hwreport.status.network_error") : chResp.errorMessage;
        return res;
    }

    JsonValue chJson;
    if (!ParseJson(chResp.body, chJson) || !chJson.IsObject()) {
        res.status = HwReportSendStatus::ChallengeFailed;
        res.message = Tr("hwreport.status.challenge_failed");
        return res;
    }
    const auto* seedV = chJson.Get("seed");
    const auto* expV = chJson.Get("exp");
    const auto* diffV = chJson.Get("difficulty");
    const auto* sigV = chJson.Get("sig");
    if (!seedV || !expV || !diffV || !sigV || !seedV->IsString() || !expV->IsNumber() ||
        !diffV->IsNumber() || !sigV->IsString()) {
        res.status = HwReportSendStatus::ChallengeFailed;
        res.message = Tr("hwreport.status.challenge_failed");
        return res;
    }
    const std::string seed = seedV->AsString();
    const int64_t exp = static_cast<int64_t>(expV->AsDouble(0));
    const int difficulty = static_cast<int>(diffV->AsDouble(0));
    const std::string sig = sigV->AsString();

    // Step 2: Solve invisible SHA-256 Proof-of-Work in background thread.
    std::string nonce;
    if (!SolvePowChallenge(seed, difficulty, stop, nonce)) {
        res.status = stop.load() ? HwReportSendStatus::PowCancelled : HwReportSendStatus::ChallengeFailed;
        res.message = Tr("hwreport.status.challenge_failed");
        return res;
    }

    // Step 3: POST validated allowlist payload + PoW solution.
    const std::string compactReport = SerializeHwReportJson(payload, false);
    std::ostringstream envelope;
    envelope << "{\"pow\":{\"seed\":\"" << EscapeJsonString(seed)
             << "\",\"exp\":" << exp
             << ",\"difficulty\":" << difficulty
             << ",\"sig\":\"" << EscapeJsonString(sig)
             << "\",\"nonce\":\"" << EscapeJsonString(nonce)
             << "\"},\"report\":" << compactReport << "}";

    const HttpResponse postResp = HttpPostJson(
        baseUrl + L"/v1/report",
        {{L"Content-Type", L"application/json; charset=utf-8"}, {L"Accept", L"application/json"}},
        envelope.str(),
        stop,
        12000);

    res.httpStatus = postResp.statusCode;
    res.retryAfterSec = postResp.retryAfterSec;
    if (postResp.statusCode == 429) {
        res.status = HwReportSendStatus::RateLimited;
        res.message = Tr("hwreport.status.rate_limited");
        return res;
    }
    if (!postResp.ok) {
        res.status = HwReportSendStatus::NetworkError;
        res.message = postResp.errorMessage.empty() ? Tr("hwreport.status.network_error") : postResp.errorMessage;
        return res;
    }

    // Record sent hash + audit copy strictly inside dataDir only after HTTP 200.
    if (!dataDir.empty()) {
        HwReportCacheEntry entry;
        entry.sigHash = res.sigHash;
        entry.schemaVersion = payload.schemaVersion;
        entry.vidPid = payload.device.vid + ":" + payload.device.pid;
        entry.transport = payload.device.transport;
        entry.sentWeek = CurrentIsoWeekUtc();
        entry.automatic = automatic;
        cache.Record(entry);
        cache.Save(HwReportCacheFilePath(dataDir));
        SaveLastSentHwReportAudit(dataDir, SerializeHwReportJson(payload, true));
    }

    res.status = HwReportSendStatus::Sent;
    res.message = Tr("hwreport.status.sent");
    return res;
#endif
}

HwReportBatchResult SendHwReportBatch(
    const std::vector<HwReportPayload>& payloads,
    const std::wstring& collectorBaseUrl,
    const std::wstring& dataDir,
    const std::atomic<bool>& stop,
    const std::function<void(int current, int total)>& onProgress) {
    HwReportBatchResult batch;
    batch.totalRequested = static_cast<int>(payloads.size());
    if (payloads.empty()) {
        batch.lastErrorStatus = HwReportSendStatus::InvalidPayload;
        batch.message = Tr("hwreport.status.none_selected");
        return batch;
    }

    std::wstring lastErrMsg;
    std::wstring singleMsg;
    for (int i = 0; i < batch.totalRequested; ++i) {
        if (stop.load()) {
            batch.failedCount += (batch.totalRequested - i);
            batch.lastErrorStatus = HwReportSendStatus::PowCancelled;
            lastErrMsg = Tr("hwreport.status.challenge_failed");
            break;
        }
        if (onProgress) onProgress(i + 1, batch.totalRequested);
        const HwReportSendResult one = SendHwReport(payloads[static_cast<size_t>(i)], collectorBaseUrl, dataDir, false, stop);
        if (batch.totalRequested == 1) singleMsg = one.message;
        if (one.status == HwReportSendStatus::Sent) {
            ++batch.sentCount;
            if (!one.sigHash.empty()) batch.completedSigHashes.push_back(one.sigHash);
        } else if (one.status == HwReportSendStatus::AlreadySent) {
            ++batch.alreadySentCount;
            if (!one.sigHash.empty()) batch.completedSigHashes.push_back(one.sigHash);
        } else {
            ++batch.failedCount;
            batch.lastErrorStatus = one.status;
            lastErrMsg = one.message;
            // Stop immediately on global/unrecoverable errors (unconfigured endpoint, policy, rate limit, cancel).
            if (one.status == HwReportSendStatus::NotConfigured ||
                one.status == HwReportSendStatus::DisabledByPolicy ||
                one.status == HwReportSendStatus::InvalidUrl ||
                one.status == HwReportSendStatus::RateLimited ||
                one.status == HwReportSendStatus::PowCancelled) {
                batch.failedCount += (batch.totalRequested - i - 1);
                break;
            }
        }
    }

    if (batch.totalRequested == 1) {
        batch.message = singleMsg;
        return batch;
    }

    if (batch.failedCount == 0) {
        if (batch.sentCount > 0) {
            batch.message = TrFmt("hwreport.status.sent_many", {{"count", std::to_wstring(batch.sentCount)}});
        } else {
            batch.message = Tr("hwreport.status.all_already_sent");
        }
    } else if (batch.sentCount > 0) {
        batch.message = TrFmt("hwreport.status.sent_partial", {
            {"sent", std::to_wstring(batch.sentCount)},
            {"total", std::to_wstring(batch.totalRequested)},
            {"error", lastErrMsg},
        });
    } else {
        batch.message = lastErrMsg;
    }
    return batch;
}

} // namespace tamado::diag
