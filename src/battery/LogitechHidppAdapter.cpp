#include "battery/LogitechHidppAdapter.h"

#include <windows.h>
#include <objbase.h>
#include <hidsdi.h>
#include <setupapi.h>
#include <devpropdef.h>

#include <algorithm>
#include <array>
#include <ctime>
#include <map>
#include <string>
#include <vector>

#include "battery/BatteryRegistry.h"
#include "battery/HidppProtocol.h"

namespace tamado {

namespace {

static constexpr DEVPROPKEY kPropContainerId = {
    {0x8c7ed206, 0x3f8a, 0x4827, {0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c}}, 2};

struct HidEndpoint {
    std::wstring path;
    std::wstring containerId;
    std::wstring productName;
    USHORT outputLen = 0;
    USHORT inputLen = 0;
};

struct HidGroup {
    std::wstring groupKey;
    std::wstring containerId;
    std::wstring productName;
    HidEndpoint longEp;
    HidEndpoint shortEp;
    bool hasLong = false;
    bool hasShort = false;
};

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE h = INVALID_HANDLE_VALUE) : h_(h) {}
    ~ScopedHandle() { Reset(); }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ScopedHandle(ScopedHandle&& other) noexcept : h_(other.h_) { other.h_ = INVALID_HANDLE_VALUE; }

    bool Valid() const { return h_ != nullptr && h_ != INVALID_HANDLE_VALUE; }
    HANDLE Get() const { return h_; }
    void Reset(HANDLE h = INVALID_HANDLE_VALUE) {
        if (Valid()) {
            CloseHandle(h_);
        }
        h_ = h;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

std::wstring ReadSetupContainerId(HDEVINFO devInfo, PSP_DEVINFO_DATA devData) {
    DEVPROPTYPE propType = 0;
    GUID guid{};
    DWORD required = 0;
    if (!SetupDiGetDevicePropertyW(
            devInfo, devData, &kPropContainerId, &propType,
            reinterpret_cast<PBYTE>(&guid), sizeof(guid), &required, 0)) {
        return {};
    }
    if (propType != DEVPROP_TYPE_GUID) return {};
    wchar_t buf[64]{};
    if (StringFromGUID2(guid, buf, 64) <= 0) return {};
    return NormalizeContainerId(buf);
}

bool WriteReportSync(HANDLE h, const uint8_t* data, size_t dataLen, USHORT outReportLen, DWORD timeoutMs) {
    if (!h || h == INVALID_HANDLE_VALUE || outReportLen == 0) return false;
    std::vector<uint8_t> buf(outReportLen, 0);
    const size_t copyLen = std::min<size_t>(dataLen, buf.size());
    std::copy_n(data, copyLen, buf.data());

    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    ScopedHandle evGuard(ov.hEvent);

    DWORD written = 0;
    if (!WriteFile(h, buf.data(), static_cast<DWORD>(buf.size()), &written, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        const DWORD wait = WaitForSingleObject(ov.hEvent, timeoutMs);
        if (wait != WAIT_OBJECT_0) {
            CancelIoEx(h, &ov);
            GetOverlappedResult(h, &ov, &written, TRUE);
            return false;
        }
        if (!GetOverlappedResult(h, &ov, &written, FALSE)) {
            return false;
        }
    }
    return true;
}

bool ReadReportSync(HANDLE h, std::vector<uint8_t>& outBuf, USHORT inReportLen, DWORD timeoutMs) {
    if (!h || h == INVALID_HANDLE_VALUE || inReportLen == 0) return false;
    outBuf.assign(inReportLen, 0);

    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    ScopedHandle evGuard(ov.hEvent);

    DWORD readBytes = 0;
    if (!ReadFile(h, outBuf.data(), static_cast<DWORD>(outBuf.size()), &readBytes, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        const DWORD wait = WaitForSingleObject(ov.hEvent, timeoutMs);
        if (wait != WAIT_OBJECT_0) {
            CancelIoEx(h, &ov);
            GetOverlappedResult(h, &ov, &readBytes, TRUE);
            return false;
        }
        if (!GetOverlappedResult(h, &ov, &readBytes, FALSE)) {
            return false;
        }
    }
    outBuf.resize(readBytes);
    return readBytes >= 7;
}

bool TransactHidpp20(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    uint8_t featIdx,
    uint8_t fnId,
    const uint8_t* params,
    size_t paramLen,
    std::vector<uint8_t>& outResp,
    uint8_t& outErrCode,
    DWORD timeoutMs = 180) {
    outErrCode = 0;
    const auto req = hidpp::BuildHidpp20Request(devIdx, featIdx, fnId, hidpp::kSoftwareId, params, paramLen);
    if (!WriteReportSync(h, req.data(), req.size(), ep.outputLen, timeoutMs)) {
        return false;
    }

    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (true) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        const DWORD rem = static_cast<DWORD>(deadline - now);

        std::vector<uint8_t> pkt;
        if (!ReadReportSync(h, pkt, ep.inputLen, rem)) {
            return false;
        }
        if (hidpp::IsMatchingHidpp20Response(pkt.data(), pkt.size(), devIdx, featIdx, fnId, hidpp::kSoftwareId)) {
            outResp = std::move(pkt);
            return true;
        }
        uint8_t err = 0;
        if (hidpp::IsHidppErrorForDevice(pkt.data(), pkt.size(), devIdx, err)) {
            outErrCode = err;
            return false;
        }
    }
}

bool TransactHidpp10(
    HANDLE h,
    const HidEndpoint& ep,
    uint8_t devIdx,
    uint8_t reg,
    std::vector<uint8_t>& outResp,
    DWORD timeoutMs = 150) {
    const auto req = hidpp::BuildHidpp10ReadRegister(devIdx, reg);
    if (!WriteReportSync(h, req.data(), req.size(), ep.outputLen, timeoutMs)) {
        return false;
    }

    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (true) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        const DWORD rem = static_cast<DWORD>(deadline - now);

        std::vector<uint8_t> pkt;
        if (!ReadReportSync(h, pkt, ep.inputLen, rem)) {
            return false;
        }
        if (hidpp::IsMatchingHidpp10Response(pkt.data(), pkt.size(), devIdx, reg)) {
            outResp = std::move(pkt);
            return true;
        }
        uint8_t err = 0;
        if (hidpp::IsHidppErrorForDevice(pkt.data(), pkt.size(), devIdx, err)) {
            return false;
        }
    }
}

bool FindFeatureIndex(HANDLE h, const HidEndpoint& ep, uint8_t devIdx, uint16_t featureId, uint8_t& outIdx) {
    uint8_t params[2] = {
        static_cast<uint8_t>((featureId >> 8) & 0xFF),
        static_cast<uint8_t>(featureId & 0xFF)
    };
    std::vector<uint8_t> resp;
    uint8_t err = 0;
    if (!TransactHidpp20(h, ep, devIdx, 0x00, 0x00, params, 2, resp, err, 150)) {
        return false;
    }
    if (resp.size() < 5 || resp[4] == 0) {
        return false;
    }
    outIdx = resp[4];
    return true;
}

std::wstring QueryDeviceName20(HANDLE h, const HidEndpoint& ep, uint8_t devIdx) {
    uint8_t nameFeatIdx = 0;
    if (!FindFeatureIndex(h, ep, devIdx, hidpp::kFeatDeviceName, nameFeatIdx)) {
        return {};
    }

    std::vector<uint8_t> lenResp;
    uint8_t err = 0;
    if (!TransactHidpp20(h, ep, devIdx, nameFeatIdx, 0x00, nullptr, 0, lenResp, err, 150) || lenResp.size() < 5) {
        return {};
    }
    const size_t totalLen = std::min<size_t>(lenResp[4], 64);
    if (totalLen == 0) return {};

    std::string utf8;
    utf8.reserve(totalLen);
    for (size_t offset = 0; offset < totalLen;) {
        uint8_t p = static_cast<uint8_t>(offset);
        std::vector<uint8_t> chunkResp;
        if (!TransactHidpp20(h, ep, devIdx, nameFeatIdx, 0x01, &p, 1, chunkResp, err, 150) || chunkResp.size() < 5) {
            break;
        }
        const size_t avail = std::min<size_t>(chunkResp.size() - 4, totalLen - offset);
        for (size_t i = 0; i < avail; ++i) {
            const char ch = static_cast<char>(chunkResp[4 + i]);
            if (ch == '\0') break;
            utf8.push_back(ch);
        }
        if (avail == 0) break;
        offset += avail;
    }

    if (utf8.empty()) return {};
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wlen <= 0) return {};
    std::wstring wide(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), wide.data(), wlen);
    return wide;
}

bool QueryHidpp20Battery(HANDLE h, const HidEndpoint& ep, uint8_t devIdx, hidpp::HidppBatteryInfo& out) {
    uint8_t featIdx = 0;
    std::vector<uint8_t> resp;
    uint8_t err = 0;

    if (FindFeatureIndex(h, ep, devIdx, hidpp::kFeatUnifiedBattery, featIdx)) {
        // 0x1004 fn 1 = get_status
        if (TransactHidpp20(h, ep, devIdx, featIdx, 0x01, nullptr, 0, resp, err, 180) &&
            hidpp::ParseUnifiedBattery1004(resp.data(), resp.size(), out)) {
            return true;
        }
    }

    if (FindFeatureIndex(h, ep, devIdx, hidpp::kFeatBatteryLevelStatus, featIdx)) {
        // 0x1000 fn 0 = GetBatteryLevelStatus
        if (TransactHidpp20(h, ep, devIdx, featIdx, 0x00, nullptr, 0, resp, err, 180) &&
            hidpp::ParseBatteryLevelStatus1000(resp.data(), resp.size(), out)) {
            return true;
        }
    }

    if (FindFeatureIndex(h, ep, devIdx, hidpp::kFeatBatteryVoltage, featIdx)) {
        // 0x1001 fn 0 = GetBatteryVoltage
        if (TransactHidpp20(h, ep, devIdx, featIdx, 0x00, nullptr, 0, resp, err, 180) &&
            hidpp::ParseBatteryVoltage1001(resp.data(), resp.size(), out)) {
            return true;
        }
    }

    return false;
}

bool QueryHidpp10Battery(HANDLE h, const HidEndpoint& ep, uint8_t devIdx, hidpp::HidppBatteryInfo& out) {
    std::vector<uint8_t> resp;
    if (TransactHidpp10(h, ep, devIdx, 0x0D, resp, 150) &&
        hidpp::ParseHidpp10BatteryMileage0D(resp.data(), resp.size(), out)) {
        return true;
    }
    if (TransactHidpp10(h, ep, devIdx, 0x07, resp, 150) &&
        hidpp::ParseHidpp10BatteryStatus07(resp.data(), resp.size(), out)) {
        return true;
    }
    return false;
}

ScopedHandle OpenHidEndpoint(const std::wstring& path) {
    HANDLE h = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED,
        nullptr);
    return ScopedHandle(h);
}

bool PingHidpp20(HANDLE h, const HidEndpoint& ep, uint8_t devIdx, uint8_t& outErr) {
    // IRoot (0x0000) fn 1 = GetProtocolVersion
    const uint8_t pingData[3] = {0, 0, 0xAA};
    std::vector<uint8_t> resp;
    return TransactHidpp20(h, ep, devIdx, 0x00, 0x01, pingData, 3, resp, outErr, 120);
}

} // namespace

std::vector<BatteryReading> LogitechHidppAdapter::Query(const std::atomic<bool>& stopFlag) {
    std::vector<BatteryReading> results;
    if (stopFlag.load()) return results;

    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);

    HDEVINFO devInfo = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) {
        return results;
    }

    std::map<std::wstring, HidGroup> groups;
    SP_DEVICE_INTERFACE_DATA ifData{};
    ifData.cbSize = sizeof(ifData);

    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &hidGuid, idx, &ifData); ++idx) {
        if (stopFlag.load()) break;

        DWORD reqSize = 0;
        SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, nullptr, 0, &reqSize, nullptr);
        if (reqSize == 0) continue;

        std::vector<uint8_t> detailBuf(reqSize, 0);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA devData{};
        devData.cbSize = sizeof(devData);

        if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, detail, reqSize, nullptr, &devData)) {
            continue;
        }

        const std::wstring path(detail->DevicePath);
        ScopedHandle h(CreateFileW(
            path.c_str(),
            0, // Сначала открываем с нулевым доступом для быстрой проверки VID и Caps
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            0,
            nullptr));
        if (!h.Valid()) continue;

        HIDD_ATTRIBUTES attrs{};
        attrs.Size = sizeof(attrs);
        if (!HidD_GetAttributes(h.Get(), &attrs) || attrs.VendorID != hidpp::kLogitechVendorId) {
            continue;
        }

        PHIDP_PREPARSED_DATA preparsed = nullptr;
        if (!HidD_GetPreparsedData(h.Get(), &preparsed) || !preparsed) {
            continue;
        }

        HIDP_CAPS caps{};
        const NTSTATUS capStatus = HidP_GetCaps(preparsed, &caps);
        HidD_FreePreparsedData(preparsed);
        if (capStatus != HIDP_STATUS_SUCCESS || caps.UsagePage != hidpp::kHidppUsagePage) {
            continue;
        }

        wchar_t prodBuf[128]{};
        std::wstring prodName;
        if (HidD_GetProductString(h.Get(), prodBuf, sizeof(prodBuf))) {
            prodName = prodBuf;
        }

        const std::wstring cid = ReadSetupContainerId(devInfo, &devData);
        const std::wstring gKey = !cid.empty() ? cid : path;

        HidEndpoint ep;
        ep.path = path;
        ep.containerId = cid;
        ep.productName = prodName;
        ep.outputLen = caps.OutputReportByteLength;
        ep.inputLen = caps.InputReportByteLength;

        auto& grp = groups[gKey];
        grp.groupKey = gKey;
        if (grp.containerId.empty() && !cid.empty()) grp.containerId = cid;
        if (grp.productName.empty() && !prodName.empty()) grp.productName = prodName;

        if (caps.OutputReportByteLength >= 20 && caps.InputReportByteLength >= 20) {
            if (!grp.hasLong) {
                grp.longEp = ep;
                grp.hasLong = true;
            }
        } else if (caps.OutputReportByteLength >= 7 && caps.InputReportByteLength >= 7) {
            if (!grp.hasShort) {
                grp.shortEp = ep;
                grp.hasShort = true;
            }
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);

    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    for (const auto& [gKey, grp] : groups) {
        if (stopFlag.load()) break;
        if (!grp.hasLong && !grp.hasShort) continue;

        ScopedHandle hLong = grp.hasLong ? OpenHidEndpoint(grp.longEp.path) : ScopedHandle{};
        ScopedHandle hShort = grp.hasShort ? OpenHidEndpoint(grp.shortEp.path) : ScopedHandle{};

        bool directHandled = false;
        if (hLong.Valid()) {
            uint8_t err = 0;
            if (PingHidpp20(hLong.Get(), grp.longEp, 0xFF, err)) {
                hidpp::HidppBatteryInfo info;
                if (QueryHidpp20Battery(hLong.Get(), grp.longEp, 0xFF, info) && info.valid) {
                    std::wstring name = QueryDeviceName20(hLong.Get(), grp.longEp, 0xFF);
                    if (name.empty()) name = grp.productName.empty() ? L"Logitech" : grp.productName;

                    BatteryReading r;
                    r.id = !grp.containerId.empty() ? grp.containerId : (L"logitech:" + gKey + L":direct");
                    r.containerId = grp.containerId;
                    r.name = name;
                    r.category = InferDeviceCategory(name);
                    r.source = BatterySource::LogitechHidpp;
                    r.accuracy = info.accuracy;
                    r.percent = info.percent;
                    r.isCharging = info.isCharging;
                    r.isConnected = true;
                    r.updatedAtUnixSec = nowSec;
                    r.hasBatteryReport = true;
                    results.push_back(std::move(r));
                    directHandled = true;
                }
            }
        }

        if (directHandled) continue;

        // Если это приёмник (Unifying / Bolt / Lightspeed), проверяем слоты 1..6
        for (uint8_t slot = 1; slot <= 6; ++slot) {
            if (stopFlag.load()) break;

            bool gotSlot = false;
            hidpp::HidppBatteryInfo info;
            std::wstring devName;

            if (hLong.Valid()) {
                uint8_t err = 0;
                if (PingHidpp20(hLong.Get(), grp.longEp, slot, err)) {
                    if (QueryHidpp20Battery(hLong.Get(), grp.longEp, slot, info) && info.valid) {
                        devName = QueryDeviceName20(hLong.Get(), grp.longEp, slot);
                        gotSlot = true;
                    }
                } else if (err == 0x09 && hShort.Valid()) {
                    // ERR_INVALID_SUBID / устройство может быть HID++ 1.0
                    if (QueryHidpp10Battery(hShort.Get(), grp.shortEp, slot, info) && info.valid) {
                        gotSlot = true;
                    }
                }
            } else if (hShort.Valid()) {
                if (QueryHidpp10Battery(hShort.Get(), grp.shortEp, slot, info) && info.valid) {
                    gotSlot = true;
                }
            }

            if (gotSlot && info.valid) {
                if (devName.empty()) {
                    devName = grp.productName.empty()
                                  ? (L"Logitech #" + std::to_wstring(slot))
                                  : grp.productName;
                }
                BatteryReading r;
                // Слоты ресивера не привязываем к ContainerId ресивера, чтобы 2 устройства на одном USB-донгле не слились
                r.id = L"logitech:" + gKey + L":slot" + std::to_wstring(slot);
                r.containerId.clear();
                r.name = devName;
                r.category = InferDeviceCategory(devName);
                r.source = BatterySource::LogitechHidpp;
                r.accuracy = info.accuracy;
                r.percent = info.percent;
                r.isCharging = info.isCharging;
                r.isConnected = true;
                r.updatedAtUnixSec = nowSec;
                r.hasBatteryReport = true;
                results.push_back(std::move(r));
            }
        }
    }

    return results;
}

} // namespace tamado
