#include "battery/wireless/HidAccess.h"

#include <winioctl.h>
#include <objbase.h>
#include <setupapi.h>
#include <devpropdef.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <hidclass.h>

#include <algorithm>
#include <cwctype>
#include <set>

#include "battery/BatteryRegistry.h"

namespace tamado::wireless {

namespace {

constexpr DEVPROPKEY kPropContainerId = {
    {0x8c7ed206, 0x3f8a, 0x4827, {0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c}}, 2};
constexpr DEVPROPKEY kPropParent = {
    {0x4340a6c5, 0x93fa, 0x4706, {0x97, 0x2c, 0x7b, 0x64, 0x80, 0x08, 0xa5, 0xa7}}, 8};
constexpr DEVPROPKEY kPropService = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 6};
constexpr DEVPROPKEY kPropClass = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 9};
constexpr DEVPROPKEY kPropEnumerator = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 24};

std::wstring ReadStringPropLower(HDEVINFO devInfo, PSP_DEVINFO_DATA devData, const DEVPROPKEY& key) {
    DEVPROPTYPE type = 0;
    wchar_t buf[256]{};
    if (!SetupDiGetDevicePropertyW(devInfo, devData, &key, &type, reinterpret_cast<PBYTE>(buf),
                                   sizeof(buf) - sizeof(wchar_t), nullptr, 0) ||
        type != DEVPROP_TYPE_STRING) {
        return {};
    }
    std::wstring low(buf);
    for (wchar_t& ch : low) ch = static_cast<wchar_t>(std::towlower(ch));
    return low;
}

bool IsSystemBatteryDevice(HDEVINFO devInfo, PSP_DEVINFO_DATA devData) {
    const std::wstring cls = ReadStringPropLower(devInfo, devData, kPropClass);
    if (cls == L"battery") return true;
    const std::wstring svc = ReadStringPropLower(devInfo, devData, kPropService);
    if (svc == L"cmbatt" || svc == L"hidbatt" || svc == L"compbatt") return true;
    const std::wstring en = ReadStringPropLower(devInfo, devData, kPropEnumerator);
    if (en == L"acpi" || en == L"i2c" || en == L"pci" || en == L"root") return true;
    const std::wstring parent = ReadStringPropLower(devInfo, devData, kPropParent);
    if (parent.rfind(L"acpi\\", 0) == 0 || parent.rfind(L"i2c\\", 0) == 0 ||
        parent.rfind(L"pci\\", 0) == 0 || parent.rfind(L"root\\", 0) == 0 ||
        parent.rfind(L"htree\\", 0) == 0) {
        return true;
    }
    return false;
}

bool IsVirtualHidDevice(HDEVINFO devInfo, PSP_DEVINFO_DATA devData) {
    const std::wstring svc = ReadStringPropLower(devInfo, devData, kPropService);
    if (svc == L"vhf" || svc == L"vhfum" || svc == L"vjoy" || svc == L"vigembus" ||
        svc == L"hidhide" || svc == L"parsecvda" || svc == L"rdpbus" || svc == L"tsusbhub") {
        return true;
    }
    const std::wstring en = ReadStringPropLower(devInfo, devData, kPropEnumerator);
    if (en == L"vhf" || en == L"swd" || en == L"umb" || en == L"display" ||
        en == L"hdaudio" || en == L"rdpbus") {
        return true;
    }
    const std::wstring parent = ReadStringPropLower(devInfo, devData, kPropParent);
    if (parent.rfind(L"vhf\\", 0) == 0 || parent.rfind(L"swd\\", 0) == 0 ||
        parent.rfind(L"umb\\", 0) == 0 || parent.rfind(L"display\\", 0) == 0 ||
        parent.rfind(L"hdaudio\\", 0) == 0 || parent.rfind(L"rdpbus\\", 0) == 0 ||
        parent.find(L"\\vhf") != std::wstring::npos ||
        parent.find(L"converteddevice") != std::wstring::npos) {
        return true;
    }
    return false;
}

bool IsParentBluetoothLe(HDEVINFO devInfo, PSP_DEVINFO_DATA devData) {
    DEVPROPTYPE type = 0;
    wchar_t buf[256]{};
    if (!SetupDiGetDevicePropertyW(devInfo, devData, &kPropParent, &type, reinterpret_cast<PBYTE>(buf),
                                   sizeof(buf) - sizeof(wchar_t), nullptr, 0) ||
        type != DEVPROP_TYPE_STRING) {
        return false;
    }
    std::wstring low(buf);
    for (wchar_t& ch : low) ch = static_cast<wchar_t>(std::towlower(ch));
    return low.find(L"bthledevice") != std::wstring::npos || low.rfind(L"bthle\\", 0) == 0;
}

std::wstring ReadContainerId(HDEVINFO devInfo, PSP_DEVINFO_DATA devData) {
    DEVPROPTYPE type = 0;
    GUID guid{};
    if (!SetupDiGetDevicePropertyW(devInfo, devData, &kPropContainerId, &type, reinterpret_cast<PBYTE>(&guid),
                                   sizeof(guid), nullptr, 0) ||
        type != DEVPROP_TYPE_GUID) {
        return {};
    }
    wchar_t buf[64]{};
    if (StringFromGUID2(guid, buf, 64) <= 0) return {};
    return NormalizeContainerId(buf);
}

void CollectReportIds(PHIDP_PREPARSED_DATA pp, HIDP_REPORT_TYPE type, USHORT valueCount, USHORT buttonCount,
                      std::vector<uint8_t>& ids, std::vector<HidBatteryUsage>* batteryUsages) {
    std::set<uint8_t> set;
    if (valueCount > 0) {
        std::vector<HIDP_VALUE_CAPS> caps(valueCount);
        USHORT n = valueCount;
        if (HidP_GetValueCaps(type, caps.data(), &n, pp) == HIDP_STATUS_SUCCESS) {
            for (USHORT i = 0; i < n; ++i) {
                const auto& vc = caps[i];
                set.insert(vc.ReportID);
                if (!batteryUsages) continue;
                const USHORT lo = vc.IsRange ? vc.Range.UsageMin : vc.NotRange.Usage;
                const USHORT hi = vc.IsRange ? vc.Range.UsageMax : vc.NotRange.Usage;
                auto covers = [&](USHORT u) { return u >= lo && u <= hi; };
                const bool strength = vc.UsagePage == 0x06 && covers(0x20);
                const bool remaining = vc.UsagePage == 0x85 && covers(0x66);
                if (strength || remaining) {
                    HidBatteryUsage u;
                    u.kind = type == HidP_Input ? HidReportKind::Input
                           : (type == HidP_Output ? HidReportKind::Output : HidReportKind::Feature);
                    u.reportId = vc.ReportID;
                    u.usagePage = vc.UsagePage;
                    u.usage = strength ? 0x20 : 0x66;
                    u.linkCollection = vc.LinkCollection;
                    u.logicalMin = vc.LogicalMin;
                    u.logicalMax = vc.LogicalMax;
                    if (u.kind != HidReportKind::Output) batteryUsages->push_back(u);
                }
            }
        }
    }
    if (buttonCount > 0) {
        std::vector<HIDP_BUTTON_CAPS> caps(buttonCount);
        USHORT n = buttonCount;
        if (HidP_GetButtonCaps(type, caps.data(), &n, pp) == HIDP_STATUS_SUCCESS) {
            for (USHORT i = 0; i < n; ++i) set.insert(caps[i].ReportID);
        }
    }
    ids.assign(set.begin(), set.end());
}

} // namespace

std::vector<HidCollectionInfo> EnumerateHidCollections(const HidEnumOptions& options) {
    std::vector<HidCollectionInfo> out;
    std::map<std::wstring, std::wstring> seen;  // the next cache: unplugged devices drop out
    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO devInfo = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) return out;

    SP_DEVICE_INTERFACE_DATA ifData{};
    ifData.cbSize = sizeof(ifData);
    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &hidGuid, idx, &ifData); ++idx) {
        if (options.stop && options.stop->load()) break;
        DWORD reqSize = 0;
        SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, nullptr, 0, &reqSize, nullptr);
        if (reqSize == 0) continue;
        std::vector<uint8_t> detailBuf(reqSize, 0);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA devData{};
        devData.cbSize = sizeof(devData);
        if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, detail, reqSize, nullptr, &devData)) continue;

        HidCollectionInfo c;
        c.path = detail->DevicePath;
        HidHandle h = OpenHidCollection(c.path, HidAccess::None, false);
        if (!h.Valid()) continue;

        HIDD_ATTRIBUTES attrs{};
        attrs.Size = sizeof(attrs);
        if (!HidD_GetAttributes(h.Get(), &attrs)) continue;
        c.vid = attrs.VendorID;
        c.pid = attrs.ProductID;
        c.version = attrs.VersionNumber;

        PHIDP_PREPARSED_DATA pp = nullptr;
        if (!HidD_GetPreparsedData(h.Get(), &pp) || !pp) continue;
        HIDP_CAPS caps{};
        if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
            c.usagePage = caps.UsagePage;
            c.usage = caps.Usage;
            c.inLen = caps.InputReportByteLength;
            c.outLen = caps.OutputReportByteLength;
            c.featLen = caps.FeatureReportByteLength;
            CollectReportIds(pp, HidP_Input, caps.NumberInputValueCaps, caps.NumberInputButtonCaps,
                             c.inputReportIds, &c.batteryUsages);
            CollectReportIds(pp, HidP_Output, caps.NumberOutputValueCaps, caps.NumberOutputButtonCaps,
                             c.outputReportIds, nullptr);
            CollectReportIds(pp, HidP_Feature, caps.NumberFeatureValueCaps, caps.NumberFeatureButtonCaps,
                             c.featureReportIds, &c.batteryUsages);
            // Collections without value / button caps (pure vendor byte arrays) still use report ID 0.
            if (c.outLen > 0 && c.outputReportIds.empty()) c.outputReportIds.push_back(0);
            if (c.featLen > 0 && c.featureReportIds.empty()) c.featureReportIds.push_back(0);
            if (c.inLen > 0 && c.inputReportIds.empty()) c.inputReportIds.push_back(0);
        }
        HidD_FreePreparsedData(pp);

        c.containerId = ReadContainerId(devInfo, &devData);
        ParseHidPathParts(c.path, c.interfaceNumber, c.collectionNumber, c.bluetooth, &c.bluetoothLe);
        if (!c.bluetoothLe && IsParentBluetoothLe(devInfo, &devData)) {
            c.bluetoothLe = true;
            c.bluetooth = true;
        }
        c.isSystemBattery = IsSystemBatteryDevice(devInfo, &devData);
        c.isVirtual = IsVirtualHidDevice(devInfo, &devData);
        if (!options.wantProduct || options.wantProduct(c)) {
            if (options.productCache) {
                if (const auto it = options.productCache->find(c.path); it != options.productCache->end()) c.productName = it->second;
            }
            wchar_t prod[128]{};
            if (c.productName.empty() && HidD_GetProductString(h.Get(), prod, sizeof(prod))) c.productName = prod;
            if (!c.productName.empty()) seen[c.path] = c.productName;
        }
        out.push_back(std::move(c));
    }
    SetupDiDestroyDeviceInfoList(devInfo);
    if (options.productCache && !(options.stop && options.stop->load())) options.productCache->swap(seen);
    return out;
}

void HidHandle::Reset() {
    if (Valid()) CloseHandle(h_);
    h_ = INVALID_HANDLE_VALUE;
}

HidHandle OpenHidCollection(const std::wstring& path, HidAccess access, bool overlapped) {
    DWORD desired = 0;
    if (access == HidAccess::Read) desired = GENERIC_READ;
    else if (access == HidAccess::ReadWrite) desired = GENERIC_READ | GENERIC_WRITE;
    HANDLE h = CreateFileW(path.c_str(), desired, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           overlapped ? FILE_FLAG_OVERLAPPED : 0, nullptr);
    return HidHandle(h);
}

OverlappedIo::OverlappedIo(HANDLE stopEvent) : stopEvent_(stopEvent) {
    event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

OverlappedIo::~OverlappedIo() {
    if (event_) CloseHandle(event_);
}

IoStatus OverlappedIo::Finish(HANDLE h, BOOL started, ULONGLONG deadline, DWORD& bytes) {
    bytes = 0;
    if (started) {
        GetOverlappedResult(h, &ov_, &bytes, FALSE);
        return IoStatus::Ok;
    }
    if (GetLastError() != ERROR_IO_PENDING) return IoStatus::Error;
    const ULONGLONG now = GetTickCount64();
    const DWORD waitMs = deadline > now ? static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, 60000)) : 0;
    HANDLE handles[2] = {event_, stopEvent_};
    const DWORD count = stopEvent_ ? 2 : 1;
    const DWORD w = WaitForMultipleObjects(count, handles, FALSE, waitMs);
    if (w == WAIT_OBJECT_0) {
        if (!GetOverlappedResult(h, &ov_, &bytes, FALSE)) return IoStatus::Error;
        return IoStatus::Ok;
    }
    CancelIoEx(h, &ov_);
    GetOverlappedResult(h, &ov_, &bytes, TRUE);  // wait for the cancellation: the buffer is ours again
    bytes = 0;
    return (count == 2 && w == WAIT_OBJECT_0 + 1) ? IoStatus::Stopped : IoStatus::Timeout;
}

IoStatus OverlappedIo::Read(HANDLE h, uint8_t* buf, DWORD len, ULONGLONG deadline, DWORD& bytes) {
    if (!event_ || !h || h == INVALID_HANDLE_VALUE || len == 0) return IoStatus::Error;
    ov_ = {};
    ov_.hEvent = event_;
    ResetEvent(event_);
    const BOOL ok = ReadFile(h, buf, len, nullptr, &ov_);
    return Finish(h, ok, deadline, bytes);
}

IoStatus OverlappedIo::Write(HANDLE h, const uint8_t* buf, DWORD len, ULONGLONG deadline) {
    if (!event_ || !h || h == INVALID_HANDLE_VALUE || len == 0) return IoStatus::Error;
    ov_ = {};
    ov_.hEvent = event_;
    ResetEvent(event_);
    const BOOL ok = WriteFile(h, buf, len, nullptr, &ov_);
    DWORD bytes = 0;
    return Finish(h, ok, deadline, bytes);
}

IoStatus OverlappedIo::GetReport(HANDLE h, DWORD ioctl, uint8_t* buf, DWORD len, ULONGLONG deadline, DWORD& bytes) {
    if (!event_ || !h || h == INVALID_HANDLE_VALUE || len == 0) return IoStatus::Error;
    if (ioctl != IOCTL_HID_GET_FEATURE && ioctl != IOCTL_HID_GET_INPUT_REPORT) return IoStatus::Error;
    ov_ = {};
    ov_.hEvent = event_;
    ResetEvent(event_);
    // Both IOCTLs are METHOD_OUT_DIRECT (same as HidD_GetFeature / HidD_GetInputReport):
    // lpInBuffer must be null; the report ID sits in buf[0] of lpOutBuffer.
    const BOOL ok = DeviceIoControl(h, ioctl, nullptr, 0, buf, len, nullptr, &ov_);
    return Finish(h, ok, deadline, bytes);
}

bool OverlappedIo::SetFeature(HANDLE h, const uint8_t* buf, DWORD len) {
    if (!event_ || !h || h == INVALID_HANDLE_VALUE || len == 0) return false;
    ov_ = {};
    ov_.hEvent = event_;
    ResetEvent(event_);
    const BOOL ok = DeviceIoControl(h, IOCTL_HID_SET_FEATURE, const_cast<uint8_t*>(buf), len, nullptr, 0, nullptr, &ov_);
    DWORD bytes = 0;
    return Finish(h, ok, GetTickCount64() + kFeatureTimeoutMs, bytes) == IoStatus::Ok;
}

bool OverlappedIo::GetFeature(HANDLE h, uint8_t* buf, DWORD len) {
    DWORD bytes = 0;
    return GetReport(h, IOCTL_HID_GET_FEATURE, buf, len, GetTickCount64() + kFeatureTimeoutMs, bytes) == IoStatus::Ok;
}

bool DrainReports(HANDLE h, OverlappedIo& io, uint16_t inLen, ULONGLONG waitUntil, int maxFrames,
                  const std::function<int(const uint8_t*, size_t)>& onFrame) {
    if (inLen == 0) return true;
    std::vector<uint8_t> buf(inLen, 0);
    bool useful = false;
    for (int frames = 0; frames < maxFrames; ++frames) {
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG deadline = useful ? now + 4 : std::max<ULONGLONG>(now + 4, waitUntil);
        DWORD bytes = 0;
        const IoStatus st = io.Read(h, buf.data(), inLen, deadline, bytes);
        if (st == IoStatus::Error) return false;
        if (st != IoStatus::Ok) break;
        if (bytes == 0) continue;
        const int verdict = onFrame(buf.data(), bytes);
        if (verdict == kFrameFinal) break;
        if (verdict == kFrameUseful) useful = true;
    }
    return true;
}

bool SleepOrStop(HANDLE stopEvent, DWORD ms) {
    if (!stopEvent) {
        Sleep(ms);
        return true;
    }
    return WaitForSingleObject(stopEvent, ms) == WAIT_TIMEOUT;
}

} // namespace tamado::wireless
