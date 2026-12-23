#include "audio/CameraController.h"

#include "app/I18n.h"

#include "app/SystemPaths.h"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <mutex>
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <setupapi.h>
#include <shellapi.h>
#include <wrl/client.h>

namespace tamado {
namespace {

constexpr wchar_t kWebcamConsentKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\webcam";
constexpr wchar_t kWebcamNonPackagedKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\webcam\\NonPackaged";

// KSCATEGORY_VIDEO_CAMERA {E5323777-F976-4F5B-9B55-B94699C46E44}
constexpr GUID kKsCategoryVideoCamera = {
    0xE5323777, 0xF976, 0x4F5B, {0x9B, 0x55, 0xB9, 0x46, 0x99, 0xC4, 0x6E, 0x44}
};

// MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE {C60AC5FE-252A-478F-A0EF-BC8FA5F7CAD3}
constexpr GUID kMfDevSourceType = {
    0xC60AC5FE, 0x252A, 0x478F, {0xA0, 0xEF, 0xBC, 0x8F, 0xA5, 0xF7, 0xCA, 0xD3}
};
// MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID {8AC3587A-4AE7-42D8-99E0-0A6013EEF90F}
constexpr GUID kMfDevSourceTypeVidcap = {
    0x8AC3587A, 0x4AE7, 0x42D8, {0x99, 0xE0, 0x0A, 0x60, 0x13, 0xEE, 0xF9, 0x0F}
};
// MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME {60D0E559-52F8-4FA2-BBCE-ACDB34A8EC01}
constexpr GUID kMfDevFriendlyName = {
    0x60D0E559, 0x52F8, 0x4FA2, {0xBB, 0xCE, 0xAC, 0xDB, 0x34, 0xA8, 0xEC, 0x01}
};
// MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK {58F0AAD8-22BF-4F8A-BB3D-D2C4978C6E2F}
constexpr GUID kMfDevVidcapSymLink = {
    0x58F0AAD8, 0x22BF, 0x4F8A, {0xBB, 0x3D, 0xD2, 0xC4, 0x97, 0x8C, 0x6E, 0x2F}
};

using FnMFStartup = HRESULT(STDAPICALLTYPE*)(ULONG, DWORD);
using FnMFShutdown = HRESULT(STDAPICALLTYPE*)();
using FnMFCreateAttributes = HRESULT(STDAPICALLTYPE*)(IMFAttributes**, UINT32);
using FnMFEnumDeviceSources = HRESULT(STDAPICALLTYPE*)(IMFAttributes*, IMFActivate***, UINT32*);
using FnMFCreateSensorActivityMonitor = HRESULT(STDAPICALLTYPE*)(IMFSensorActivitiesReportCallback*, IMFSensorActivityMonitor**);

std::wstring ToLowerCopy(std::wstring s) {
    for (wchar_t& ch : s) {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    return s;
}

std::wstring FormatActiveAppName(const std::wstring& rawKey) {
    if (rawKey.empty()) return {};
    // NonPackaged keys use '#' as path separator, e.g. "C:#Program Files#Google#Chrome#chrome.exe"
    std::wstring name = rawKey;
    const size_t lastSep = name.find_last_of(L"#\\/");
    if (lastSep != std::wstring::npos) {
        name = name.substr(lastSep + 1);
    }
    // Strip .exe suffix
    if (name.size() > 4) {
        const std::wstring tail = ToLowerCopy(name.substr(name.size() - 4));
        if (tail == L".exe") name.resize(name.size() - 4);
    }
    // Strip UWP publisher suffix after '_'
    const size_t underscore = name.find(L'_');
    if (underscore != std::wstring::npos && underscore > 0) {
        name.resize(underscore);
    }
    // Keep last segment after '.' for package names like "Microsoft.WindowsCamera"
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot + 1 < name.size()) {
        name = name.substr(dot + 1);
    }
    const std::wstring lower = ToLowerCopy(name);
    if (lower == L"windowscamera") return Tr("common.camera");
    if (lower == L"browser") return L"Яндекс Браузер";
    if (lower == L"telemost") return L"Телемост";
    if (lower == L"msedge") return L"Edge";
    if (lower == L"msedgewebview2") return L"WebView";
    if (lower == L"telegram") return L"Telegram";
    if (lower == L"chrome") return L"Chrome";
    if (lower == L"firefox") return L"Firefox";
    if (lower == L"discord") return L"Discord";
    if (lower == L"zoom") return L"Zoom";
    if (lower == L"obs64" || lower == L"obs32") return L"OBS Studio";
    if (!name.empty()) {
        name[0] = static_cast<wchar_t>(towupper(name[0]));
    }
    return name;
}

std::wstring QueryProcessNameByPid(ULONG pid) {
    if (pid == 0) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t pathBuf[1024]{};
    DWORD len = static_cast<DWORD>(std::size(pathBuf));
    std::wstring result;
    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &len) && len > 0) {
        result = FormatActiveAppName(std::wstring(pathBuf, len));
    }
    CloseHandle(hProc);
    return result;
}

bool IsCameraSymbolicLink(const std::wstring& symLink, const std::vector<std::wstring>& knownLinksLower) {
    if (symLink.empty()) return true;
    const std::wstring lower = ToLowerCopy(symLink);
    // KSCATEGORY_VIDEO_CAMERA, KSCATEGORY_CAPTURE, KSCATEGORY_SENSOR_CAMERA
    if (lower.find(L"e5323777-f976-4f5b-9b55-b94699c46e44") != std::wstring::npos ||
        lower.find(L"65e8773d-8f56-11d0-a3b9-00a0c9223196") != std::wstring::npos ||
        lower.find(L"24e552d7-6523-47f7-a647-d3465bf1f5ca") != std::wstring::npos) {
        return true;
    }
    for (const auto& k : knownLinksLower) {
        if (!k.empty() && (lower == k || lower.find(k) != std::wstring::npos || k.find(lower) != std::wstring::npos)) {
            return true;
        }
    }
    return false;
}

bool CheckSubkeyActive(HKEY parentKey, const wchar_t* subName, std::wstring& outApp) {
    HKEY sub = nullptr;
    if (RegOpenKeyExW(parentKey, subName, 0, KEY_READ, &sub) != ERROR_SUCCESS) {
        return false;
    }
    // Windows 11 24H2/25H2 moves live webcam timestamps into CapabilityAccessManager.db and freezes
    // registry values under subkeys with PersistedInDatabase=1; skip frozen entries to avoid false positives.
    DWORD persistedInDb = 0;
    DWORD dbSz = sizeof(DWORD);
    if (RegGetValueW(sub, nullptr, L"PersistedInDatabase", RRF_RT_REG_DWORD, nullptr, &persistedInDb, &dbSz) == ERROR_SUCCESS &&
        persistedInDb != 0) {
        RegCloseKey(sub);
        return false;
    }

    ULONGLONG startTime = 0;
    ULONGLONG stopTime = 0;
    DWORD sz = sizeof(ULONGLONG);
    const bool hasStart = RegGetValueW(sub, nullptr, L"LastUsedTimeStart", RRF_RT_QWORD, nullptr, &startTime, &sz) == ERROR_SUCCESS;
    sz = sizeof(ULONGLONG);
    const bool hasStop = RegGetValueW(sub, nullptr, L"LastUsedTimeStop", RRF_RT_QWORD, nullptr, &stopTime, &sz) == ERROR_SUCCESS;
    RegCloseKey(sub);

    if (hasStart && startTime > 0 && (!hasStop || stopTime == 0 || startTime > stopTime)) {
        outApp = FormatActiveAppName(subName);
        return true;
    }
    return false;
}

bool ScanConsentSubkeysForActive(HKEY root, std::wstring& outApp) {
    DWORD idx = 0;
    wchar_t nameBuf[256]{};
    while (true) {
        DWORD nameLen = static_cast<DWORD>(std::size(nameBuf));
        const LSTATUS st = RegEnumKeyExW(root, idx++, nameBuf, &nameLen, nullptr, nullptr, nullptr, nullptr);
        if (st != ERROR_SUCCESS) break;

        if (_wcsicmp(nameBuf, L"NonPackaged") == 0) {
            HKEY nonPkg = nullptr;
            if (RegOpenKeyExW(root, nameBuf, 0, KEY_READ, &nonPkg) == ERROR_SUCCESS) {
                const bool active = ScanConsentSubkeysForActive(nonPkg, outApp);
                RegCloseKey(nonPkg);
                if (active) return true;
            }
            continue;
        }
        if (CheckSubkeyActive(root, nameBuf, outApp)) {
            return true;
        }
    }
    return false;
}

struct MonitorSharedState {
    std::atomic<bool> active{true};
    std::mutex mutex;
    bool hasReport = false;
    bool inUse = false;
    int reportCount = 0;
    std::wstring activeApp;
    std::vector<std::wstring> knownCameraLinksLower;
    std::function<void()> onChanged;
};

class SensorReportCallback final : public IMFSensorActivitiesReportCallback {
public:
    explicit SensorReportCallback(std::shared_ptr<MonitorSharedState> state)
        : state_(std::move(state)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(IMFSensorActivitiesReportCallback)) {
            *ppv = static_cast<IMFSensorActivitiesReportCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(refCount_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const long next = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(next);
    }

    HRESULT STDMETHODCALLTYPE OnActivitiesReport(IMFSensorActivitiesReport* report) override {
        if (!report || !state_ || !state_->active.load(std::memory_order_acquire)) {
            return S_OK;
        }

        std::vector<std::wstring> knownLinks;
        {
            std::lock_guard lock(state_->mutex);
            knownLinks = state_->knownCameraLinksLower;
        }

        ULONG count = 0;
        if (FAILED(report->GetCount(&count))) {
            return S_OK;
        }

        bool anyStreaming = false;
        std::wstring streamingApp;

        for (ULONG i = 0; i < count; ++i) {
            Microsoft::WRL::ComPtr<IMFSensorActivityReport> devReport;
            if (FAILED(report->GetActivityReport(i, &devReport)) || !devReport) {
                continue;
            }
            wchar_t symBuf[512]{};
            ULONG symWritten = 0;
            std::wstring symLink;
            if (SUCCEEDED(devReport->GetSymbolicLink(symBuf, static_cast<ULONG>(std::size(symBuf)), &symWritten)) && symWritten > 0) {
                symLink.assign(symBuf);
            }
            if (!IsCameraSymbolicLink(symLink, knownLinks)) {
                continue;
            }

            ULONG procCount = 0;
            if (FAILED(devReport->GetProcessCount(&procCount))) {
                continue;
            }
            for (ULONG j = 0; j < procCount; ++j) {
                Microsoft::WRL::ComPtr<IMFSensorProcessActivity> procAct;
                if (FAILED(devReport->GetProcessActivity(j, &procAct)) || !procAct) {
                    continue;
                }
                BOOL streaming = FALSE;
                if (SUCCEEDED(procAct->GetStreamingState(&streaming)) && streaming) {
                    anyStreaming = true;
                    ULONG pid = 0;
                    if (SUCCEEDED(procAct->GetProcessId(&pid)) && pid != 0 && streamingApp.empty()) {
                        streamingApp = QueryProcessNameByPid(pid);
                    }
                }
            }
        }

        std::function<void()> notify;
        {
            std::lock_guard lock(state_->mutex);
            if (!state_->active.load(std::memory_order_acquire)) return S_OK;
            ++state_->reportCount;
            const bool changed = !state_->hasReport || state_->inUse != anyStreaming || state_->activeApp != streamingApp;
            state_->hasReport = true;
            state_->inUse = anyStreaming;
            state_->activeApp = std::move(streamingApp);
            if (changed) {
                notify = state_->onChanged;
            }
        }
        if (notify) {
            notify();
        }
        return S_OK;
    }

private:
    ~SensorReportCallback() = default;

    std::atomic<long> refCount_{1};
    std::shared_ptr<MonitorSharedState> state_;
};

bool EnumerateMfCameras(std::vector<std::wstring>& outNames, std::vector<std::wstring>& outSymLinks) {
    HMODULE hMfPlat = LoadSystemDll(L"mfplat.dll");
    HMODULE hMf = LoadSystemDll(L"mf.dll");
    if (!hMfPlat || !hMf) {
        if (hMf) FreeLibrary(hMf);
        if (hMfPlat) FreeLibrary(hMfPlat);
        return false;
    }

    const auto pMFStartup = reinterpret_cast<FnMFStartup>(GetProcAddress(hMfPlat, "MFStartup"));
    const auto pMFShutdown = reinterpret_cast<FnMFShutdown>(GetProcAddress(hMfPlat, "MFShutdown"));
    const auto pMFCreateAttributes = reinterpret_cast<FnMFCreateAttributes>(GetProcAddress(hMfPlat, "MFCreateAttributes"));
    const auto pMFEnumDeviceSources = reinterpret_cast<FnMFEnumDeviceSources>(GetProcAddress(hMf, "MFEnumDeviceSources"));

    bool foundAny = false;
    if (pMFStartup && pMFShutdown && pMFCreateAttributes && pMFEnumDeviceSources) {
        const HRESULT hrStart = pMFStartup(MF_VERSION, MFSTARTUP_LITE);
        if (SUCCEEDED(hrStart)) {
            Microsoft::WRL::ComPtr<IMFAttributes> attrs;
            if (SUCCEEDED(pMFCreateAttributes(&attrs, 1)) && attrs &&
                SUCCEEDED(attrs->SetGUID(kMfDevSourceType, kMfDevSourceTypeVidcap))) {
                IMFActivate** devices = nullptr;
                UINT32 count = 0;
                if (SUCCEEDED(pMFEnumDeviceSources(attrs.Get(), &devices, &count)) && devices) {
                    foundAny = (count > 0);
                    for (UINT32 i = 0; i < count; ++i) {
                        if (!devices[i]) continue;
                        wchar_t* nameStr = nullptr;
                        UINT32 nameLen = 0;
                        if (SUCCEEDED(devices[i]->GetAllocatedString(kMfDevFriendlyName, &nameStr, &nameLen)) && nameStr) {
                            outNames.emplace_back(nameStr);
                            CoTaskMemFree(nameStr);
                        }
                        wchar_t* linkStr = nullptr;
                        UINT32 linkLen = 0;
                        if (SUCCEEDED(devices[i]->GetAllocatedString(kMfDevVidcapSymLink, &linkStr, &linkLen)) && linkStr) {
                            outSymLinks.emplace_back(linkStr);
                            CoTaskMemFree(linkStr);
                        }
                        devices[i]->Release();
                    }
                    CoTaskMemFree(devices);
                }
            }
            pMFShutdown();
        }
    }

    FreeLibrary(hMf);
    FreeLibrary(hMfPlat);
    return foundAny;
}

} // namespace

struct CameraController::Impl {
    std::function<void()> onChanged;
    HMODULE hMfPlat = nullptr;
    HMODULE hMfSensorGroup = nullptr;
    FnMFShutdown pMFShutdown = nullptr;
    bool mfStarted = false;
    bool monitorStarted = false;
    std::shared_ptr<MonitorSharedState> shared;
    Microsoft::WRL::ComPtr<IMFSensorActivitiesReportCallback> callback;
    Microsoft::WRL::ComPtr<IMFSensorActivityMonitor> monitor;
};

CameraController::CameraController()
    : impl_(std::make_unique<Impl>()) {}

CameraController::~CameraController() {
    Shutdown();
}

void CameraController::Initialize(std::function<void()> onChanged) {
    Shutdown();
    impl_->onChanged = std::move(onChanged);
    initialized_ = true;
    hardwareChecked_ = false;
    hasCamera_ = false;
    StartLiveMonitorIfNeeded();
}

void CameraController::Shutdown() {
    StopLiveMonitor();
    impl_->onChanged = nullptr;
    initialized_ = false;
}

bool CameraController::IsLiveMonitorActive() const {
    return impl_ && impl_->monitorStarted;
}

bool CameraController::DetectHardware(std::vector<std::wstring>* outNames,
                                      std::vector<std::wstring>* outSymLinks) const {
    bool found = false;
    HDEVINFO devInfo = SetupDiGetClassDevsW(
        &kKsCategoryVideoCamera,
        nullptr,
        nullptr,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo != INVALID_HANDLE_VALUE) {
        SP_DEVICE_INTERFACE_DATA ifaceData{};
        ifaceData.cbSize = sizeof(ifaceData);
        for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &kKsCategoryVideoCamera, idx, &ifaceData); ++idx) {
            found = true;
            if (!outSymLinks) break;
            DWORD reqSize = 0;
            SetupDiGetDeviceInterfaceDetailW(devInfo, &ifaceData, nullptr, 0, &reqSize, nullptr);
            if (reqSize > sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) {
                std::vector<uint8_t> buf(reqSize);
                auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
                detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
                if (SetupDiGetDeviceInterfaceDetailW(devInfo, &ifaceData, detail, reqSize, nullptr, nullptr)) {
                    outSymLinks->emplace_back(detail->DevicePath);
                }
            }
        }
        SetupDiDestroyDeviceInfoList(devInfo);
    }

    // Fallback (and friendly names when requested): MFEnumDeviceSources catches virtual & non-standard UVC cameras.
    if (!found || outNames != nullptr) {
        std::vector<std::wstring> mfNames;
        std::vector<std::wstring> mfLinks;
        if (EnumerateMfCameras(mfNames, mfLinks)) {
            found = true;
            if (outNames) {
                for (auto& n : mfNames) {
                    if (std::find(outNames->begin(), outNames->end(), n) == outNames->end()) {
                        outNames->push_back(std::move(n));
                    }
                }
            }
            if (outSymLinks) {
                for (auto& l : mfLinks) {
                    if (std::find(outSymLinks->begin(), outSymLinks->end(), l) == outSymLinks->end()) {
                        outSymLinks->push_back(std::move(l));
                    }
                }
            }
        }
    }
    return found;
}

void CameraController::StartLiveMonitorIfNeeded() {
    if (!initialized_ || impl_->monitorStarted) return;

    std::vector<std::wstring> symLinks;
    hasCamera_ = DetectHardware(nullptr, &symLinks);
    hardwareChecked_ = true;
    lastHardwareCheckMs_ = GetTickCount64();
    if (!hasCamera_) return;

    impl_->hMfPlat = LoadSystemDll(L"mfplat.dll");
    impl_->hMfSensorGroup = LoadSystemDll(L"mfsensorgroup.dll");
    if (!impl_->hMfPlat || !impl_->hMfSensorGroup) {
        StopLiveMonitor();
        return;
    }

    const auto pMFStartup = reinterpret_cast<FnMFStartup>(GetProcAddress(impl_->hMfPlat, "MFStartup"));
    impl_->pMFShutdown = reinterpret_cast<FnMFShutdown>(GetProcAddress(impl_->hMfPlat, "MFShutdown"));
    const auto pCreateMonitor = reinterpret_cast<FnMFCreateSensorActivityMonitor>(
        GetProcAddress(impl_->hMfSensorGroup, "MFCreateSensorActivityMonitor"));
    if (!pMFStartup || !impl_->pMFShutdown || !pCreateMonitor) {
        StopLiveMonitor();
        return;
    }

    if (FAILED(pMFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        StopLiveMonitor();
        return;
    }
    impl_->mfStarted = true;

    auto shared = std::make_shared<MonitorSharedState>();
    shared->onChanged = impl_->onChanged;
    shared->knownCameraLinksLower.reserve(symLinks.size());
    for (const auto& l : symLinks) {
        shared->knownCameraLinksLower.push_back(ToLowerCopy(l));
    }

    Microsoft::WRL::ComPtr<IMFSensorActivitiesReportCallback> cb;
    cb.Attach(new SensorReportCallback(shared));
    Microsoft::WRL::ComPtr<IMFSensorActivityMonitor> mon;
    if (FAILED(pCreateMonitor(cb.Get(), &mon)) || !mon) {
        StopLiveMonitor();
        return;
    }
    if (FAILED(mon->Start())) {
        StopLiveMonitor();
        return;
    }

    impl_->shared = std::move(shared);
    impl_->callback = std::move(cb);
    impl_->monitor = std::move(mon);
    impl_->monitorStarted = true;
}

void CameraController::StopLiveMonitor() {
    if (!impl_) return;
    if (impl_->shared) {
        impl_->shared->active.store(false, std::memory_order_release);
        std::lock_guard lock(impl_->shared->mutex);
        impl_->shared->onChanged = nullptr;
    }
    if (impl_->monitor) {
        impl_->monitor->Stop();
        impl_->monitor.Reset();
    }
    impl_->callback.Reset();
    impl_->shared.reset();
    impl_->monitorStarted = false;
    if (impl_->mfStarted && impl_->pMFShutdown) {
        impl_->pMFShutdown();
    }
    impl_->mfStarted = false;
    impl_->pMFShutdown = nullptr;
    // Stop() does not wait for a callback that already runs on a Media Foundation thread: unloading the
    // libraries here could pull the code from under it. Both are small and stay until the process ends.
    impl_->hMfSensorGroup = nullptr;
    impl_->hMfPlat = nullptr;
}

CameraSnapshot CameraController::QuerySnapshot(bool refreshHardware) {
    const uint64_t now = GetTickCount64();
    if (!hardwareChecked_ || refreshHardware || (now - lastHardwareCheckMs_) > 30000ULL) {
        const bool hadCamera = hasCamera_;
        std::vector<std::wstring> symLinks;
        hasCamera_ = DetectHardware(nullptr, impl_->monitorStarted ? &symLinks : nullptr);
        hardwareChecked_ = true;
        lastHardwareCheckMs_ = now;
        if (hasCamera_ && initialized_ && !impl_->monitorStarted) {
            StartLiveMonitorIfNeeded();
        } else if (!hasCamera_ && impl_->monitorStarted) {
            StopLiveMonitor();
        } else if (hasCamera_ && impl_->monitorStarted && impl_->shared && !symLinks.empty()) {
            std::lock_guard lock(impl_->shared->mutex);
            impl_->shared->knownCameraLinksLower.clear();
            for (const auto& l : symLinks) {
                impl_->shared->knownCameraLinksLower.push_back(ToLowerCopy(l));
            }
        }
        (void)hadCamera;
    }

    CameraSnapshot snap;
    snap.hasCamera = hasCamera_;
    snap.accessAllowed = true;
    snap.inUse = false;

    bool hasMfLiveState = false;
    if (snap.hasCamera && impl_->monitorStarted && impl_->shared) {
        std::lock_guard lock(impl_->shared->mutex);
        if (impl_->shared->hasReport) {
            hasMfLiveState = true;
            snap.inUse = impl_->shared->inUse;
            snap.activeApp = impl_->shared->activeApp;
        }
    }

    auto readDeny = [](HKEY h) -> bool {
        wchar_t valBuf[64]{};
        DWORD bytes = sizeof(valBuf);
        if (RegGetValueW(h, nullptr, L"Value", RRF_RT_REG_SZ, nullptr, valBuf, &bytes) == ERROR_SUCCESS) {
            return _wcsicmp(valBuf, L"Deny") == 0;
        }
        return false;
    };

    HKEY hklmKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kWebcamConsentKey, 0, KEY_READ, &hklmKey) == ERROR_SUCCESS) {
        if (readDeny(hklmKey)) snap.accessAllowed = false;
        if (snap.hasCamera && !snap.inUse && !hasMfLiveState) {
            snap.inUse = ScanConsentSubkeysForActive(hklmKey, snap.activeApp);
        }
        RegCloseKey(hklmKey);
    }

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kWebcamConsentKey, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        if (readDeny(key)) {
            snap.accessAllowed = false;
        }
        HKEY nonPkg = nullptr;
        if (RegOpenKeyExW(key, L"NonPackaged", 0, KEY_READ, &nonPkg) == ERROR_SUCCESS) {
            if (readDeny(nonPkg)) {
                snap.accessAllowed = false;
            }
            RegCloseKey(nonPkg);
        }
        if (snap.hasCamera && !snap.inUse && !hasMfLiveState) {
            snap.inUse = ScanConsentSubkeysForActive(key, snap.activeApp);
        }
        RegCloseKey(key);
    }
    return snap;
}

CameraProbeDiagnostics CameraController::ProbeDiagnostics() {
    CameraProbeDiagnostics diag;
    std::vector<std::wstring> names;
    std::vector<std::wstring> links;
    hasCamera_ = DetectHardware(&names, &links);
    hardwareChecked_ = true;
    lastHardwareCheckMs_ = GetTickCount64();
    diag.cameras = !names.empty() ? std::move(names) : std::move(links);

    if (impl_->monitorStarted && impl_->shared) {
        std::lock_guard lock(impl_->shared->mutex);
        diag.mfLoaded = (impl_->hMfSensorGroup != nullptr);
        diag.mfMonitorStarted = impl_->monitorStarted;
        diag.mfReportCount = impl_->shared->reportCount;
    }
    diag.snapshot = QuerySnapshot(false);
    diag.method = (diag.mfMonitorStarted && diag.mfReportCount > 0) ? L"MF" : L"ConsentStore";
    return diag;
}

bool CameraController::OpenPrivacySettings() {
    const auto res = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", L"ms-settings:privacy-webcam", nullptr, nullptr, SW_SHOWNORMAL));
    return res > 32;
}

bool CameraController::SetAccessAllowed(bool allowed) {
    const wchar_t* val = allowed ? L"Allow" : L"Deny";
    const DWORD bytes = static_cast<DWORD>((wcslen(val) + 1) * sizeof(wchar_t));
    auto writeKey = [&](const wchar_t* subKey) -> bool {
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, subKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
            return false;
        }
        const LSTATUS st = RegSetValueExW(key, L"Value", 0, REG_SZ, reinterpret_cast<const BYTE*>(val), bytes);
        RegCloseKey(key);
        return st == ERROR_SUCCESS;
    };
    const bool okMain = writeKey(kWebcamConsentKey);
    const bool okDesktop = writeKey(kWebcamNonPackagedKey);
    return okMain || okDesktop;
}

bool CameraController::ToggleAccess() {
    const CameraSnapshot cur = QuerySnapshot(false);
    return SetAccessAllowed(!cur.accessAllowed);
}

} // namespace tamado
