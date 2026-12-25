#include "diag/DiagnosticsExport.h"

#include <windows.h>
#include <dxgi.h>
#include <hidsdi.h>
#include <mmdeviceapi.h>
#include <propidl.h>
#include <tlhelp32.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwctype>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "ai/MiniJson.h"
#include "app/AppInfo.h"
#include "app/ConfigStore.h"
#include "app/CrashHandler.h"
#include "app/I18n.h"
#include "app/InstallLogic.h"
#include "app/WinrtAwait.h"
#include "audio/AudioNaming.h"
#include "battery/BatteryManager.h"
#include "battery/BatteryRegistry.h"
#include "battery/wireless/DeviceProfiles.h"
#include "battery/wireless/HidAccess.h"
#include "diag/DiagSanitize.h"
#include "diag/EventLog.h"
#include "sensors/SensorFormat.h"

namespace tamado::diag {

namespace {

using wireless::HidCollectionInfo;

constexpr PROPERTYKEY kPKeyDeviceDesc = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
constexpr PROPERTYKEY kPKeyDeviceFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
constexpr PROPERTYKEY kPKeyDeviceEnumeratorName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 24};
constexpr PROPERTYKEY kPKeyDeviceInterfaceFriendlyName = {{0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};
constexpr PROPERTYKEY kPKeyAudioEndpointFormFactor = {{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};

// ---- tiny JSON writer -------------------------------------------------------------------

class JsonOut {
public:
    void Begin(const char* key, char open) {
        Prefix(key);
        out_.push_back(open);
        first_.push_back(true);
    }
    void End(char close) {
        first_.pop_back();
        out_.push_back('\n');
        Indent();
        out_.push_back(close);
    }
    void Str(const char* key, const std::wstring& v) {
        Prefix(key);
        out_ += JsonQuote(v);
    }
    void Int(const char* key, long long v) {
        Prefix(key);
        out_ += std::to_string(v);
    }
    void Bool(const char* key, bool v) {
        Prefix(key);
        out_ += v ? "true" : "false";
    }
    std::string Take() { return std::move(out_); }

private:
    void Indent() {
        for (size_t i = 0; i < first_.size(); ++i) out_ += "  ";
    }
    void Prefix(const char* key) {
        if (!first_.empty()) {
            if (!first_.back()) out_.push_back(',');
            first_.back() = false;
            out_.push_back('\n');
            Indent();
        }
        if (key) {
            out_ += "\"";
            out_ += key;
            out_ += "\": ";
        }
    }
    std::string out_;
    std::vector<bool> first_;
};

std::wstring EnvVar(const wchar_t* name) {
    wchar_t buf[512]{};
    const DWORD n = GetEnvironmentVariableW(name, buf, 512);
    return (n > 0 && n < 512) ? std::wstring(buf, n) : std::wstring();
}

DiagPrivacyContext MakePrivacyContext() {
    DiagPrivacyContext ctx;
    ctx.userName = EnvVar(L"USERNAME");
    ctx.computerName = EnvVar(L"COMPUTERNAME");
    ctx.userDomain = EnvVar(L"USERDOMAIN");
    ctx.userProfile = EnvVar(L"USERPROFILE");
    return ctx;
}

std::wstring RegString(HKEY root, const wchar_t* sub, const wchar_t* name) {
    wchar_t buf[256]{};
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, sub, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return buf;
}

DWORD RegDword(HKEY root, const wchar_t* sub, const wchar_t* name) {
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(root, sub, name, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS) return 0;
    return v;
}

bool RegKeyExists(HKEY root, const wchar_t* sub) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, sub, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

// Only yes / no goes into the report: the paths themselves contain the user name.
AutoStartTarget QueryAutoStartTarget() {
    wchar_t cmd[2048]{};
    DWORD size = sizeof(cmd);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Tamado", RRF_RT_REG_SZ, nullptr,
                     cmd, &size) != ERROR_SUCCESS) {
        return AutoStartTarget::Off;
    }
    return ClassifyAutoStart(cmd, ProcessImagePath(GetCurrentProcess()));
}

struct OsInfo {
    DWORD major = 0, minor = 0, build = 0, ubr = 0;
    std::wstring displayVersion, edition, locale, uiLanguage;
};

OsInfo QueryOs() {
    OsInfo os;
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        if (auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))) {
            RTL_OSVERSIONINFOW vi{};
            vi.dwOSVersionInfoSize = sizeof(vi);
            if (fn(&vi) == 0) {
                os.major = vi.dwMajorVersion;
                os.minor = vi.dwMinorVersion;
                os.build = vi.dwBuildNumber;
            }
        }
    }
    constexpr wchar_t kCv[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    os.displayVersion = RegString(HKEY_LOCAL_MACHINE, kCv, L"DisplayVersion");
    os.edition = RegString(HKEY_LOCAL_MACHINE, kCv, L"EditionID");
    os.ubr = RegDword(HKEY_LOCAL_MACHINE, kCv, L"UBR");
    wchar_t loc[LOCALE_NAME_MAX_LENGTH]{};
    if (GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH) > 0) os.locale = loc;
    wchar_t ui[LOCALE_NAME_MAX_LENGTH]{};
    if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), ui, LOCALE_NAME_MAX_LENGTH, 0) > 0) {
        os.uiLanguage = ui;
    }
    return os;
}

struct MonitorInfo {
    int width = 0, height = 0, dpi = 96;
    bool primary = false;
};

std::vector<MonitorInfo> QueryMonitors() {
    std::vector<MonitorInfo> list;
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto getDpi = shcore ? reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor")) : nullptr;
    struct Ctx {
        std::vector<MonitorInfo>* list;
        GetDpiForMonitorFn getDpi;
    } ctx{&list, getDpi};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(mon, &mi)) return TRUE;
        MonitorInfo m;
        m.width = mi.rcMonitor.right - mi.rcMonitor.left;
        m.height = mi.rcMonitor.bottom - mi.rcMonitor.top;
        m.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        UINT dx = 96, dy = 96;
        if (c->getDpi && SUCCEEDED(c->getDpi(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy))) m.dpi = static_cast<int>(dx);
        c->list->push_back(m);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    if (shcore) FreeLibrary(shcore);
    return list;
}

struct Tweakers {
    bool windhawk = false, translucentTb = false, startAllBack = false, explorerPatcher = false;
};

Tweakers QueryTweakers() {
    Tweakers t;
    // Only four known names are compared; the process list itself is never stored.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{sizeof(pe)};
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
            if (_wcsicmp(pe.szExeFile, L"windhawk.exe") == 0) t.windhawk = true;
            else if (_wcsicmp(pe.szExeFile, L"TranslucentTB.exe") == 0) t.translucentTb = true;
        }
        CloseHandle(snap);
    }
    t.startAllBack = RegKeyExists(HKEY_CURRENT_USER, L"Software\\StartIsBack");
    t.explorerPatcher = RegKeyExists(HKEY_CURRENT_USER, L"Software\\ExplorerPatcher");
    t.windhawk = t.windhawk || RegKeyExists(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Windhawk");
    return t;
}

struct GpuInfo {
    std::wstring name;
    UINT vendorId = 0, deviceId = 0;
    unsigned long long vramMb = 0;
    bool software = false;
};

std::vector<GpuInfo> QueryGpus() {
    std::vector<GpuInfo> list;
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) return list;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        const bool duplicate = SUCCEEDED(adapter->GetDesc1(&d)) &&
            std::any_of(list.begin(), list.end(), [&](const GpuInfo& g) {
                return g.vendorId == d.VendorId && g.deviceId == d.DeviceId && g.name == d.Description;
            });
        if (!duplicate && SUCCEEDED(adapter->GetDesc1(&d))) {
            GpuInfo g;
            g.name = d.Description;
            g.vendorId = d.VendorId;
            g.deviceId = d.DeviceId;
            g.vramMb = static_cast<unsigned long long>(d.DedicatedVideoMemory) / (1024ULL * 1024ULL);
            g.software = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
            list.push_back(std::move(g));
        }
        adapter->Release();
    }
    factory->Release();
    return list;
}

struct AudioRow {
    bool capture = false;
    bool bluetooth = false;
    std::wstring idHash, friendly, desc, iface, enumerator, shortName;
    uint32_t formFactor = 10;
};

std::wstring ReadProp(IPropertyStore* store, const PROPERTYKEY& key) {
    PROPVARIANT v;
    PropVariantInit(&v);
    std::wstring s;
    if (SUCCEEDED(store->GetValue(key, &v)) && v.vt == VT_LPWSTR && v.pwszVal) s = v.pwszVal;
    PropVariantClear(&v);
    return s;
}

std::vector<AudioRow> QueryAudio(const std::string& salt) {
    std::vector<AudioRow> rows;
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                   reinterpret_cast<void**>(&en))) && en) {
        for (EDataFlow flow : {eRender, eCapture}) {
            IMMDeviceCollection* col = nullptr;
            if (FAILED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col)) || !col) continue;
            UINT count = 0;
            col->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (FAILED(col->Item(i, &dev)) || !dev) continue;
                AudioRow r;
                r.capture = flow == eCapture;
                LPWSTR id = nullptr;
                if (SUCCEEDED(dev->GetId(&id)) && id) {
                    r.idHash = Utf8ToWide(SaltedShortHash(salt, id));
                    CoTaskMemFree(id);
                }
                IPropertyStore* store = nullptr;
                if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
                    r.friendly = ReadProp(store, kPKeyDeviceFriendlyName);
                    r.desc = ReadProp(store, kPKeyDeviceDesc);
                    r.iface = ReadProp(store, kPKeyDeviceInterfaceFriendlyName);
                    r.enumerator = ReadProp(store, kPKeyDeviceEnumeratorName);
                    PROPVARIANT v;
                    PropVariantInit(&v);
                    if (SUCCEEDED(store->GetValue(kPKeyAudioEndpointFormFactor, &v)) && v.vt == VT_UI4) r.formFactor = v.ulVal;
                    PropVariantClear(&v);
                    store->Release();
                }
                AudioNameSource src;
                src.deviceDesc = r.desc;
                src.interfaceName = r.iface;
                src.friendlyName = r.friendly;
                src.formFactor = ToAudioFormFactor(r.formFactor);
                src.bus = ClassifyAudioBus(r.enumerator);
                r.bluetooth = src.bus == AudioBus::Bluetooth;
                r.shortName = FormatShortAudioDeviceName(src);
                rows.push_back(std::move(r));
                dev->Release();
            }
            col->Release();
        }
        en->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return rows;
}

const wchar_t* FormFactorName(uint32_t ff) {
    switch (ff) {
    case 1: return L"динамики";
    case 2: return L"линейный";
    case 3: return L"наушники";
    case 4: return L"микрофон";
    case 5: return L"гарнитура";
    case 6: return L"трубка";
    case 7: return L"цифровой";
    case 8: return L"S/PDIF";
    case 9: return L"HDMI/DP";
    case 0: return L"сетевое";
    default: return L"—";
    }
}

const wchar_t* CategoryName(DeviceCategory c) {
    switch (c) {
    case DeviceCategory::Mouse: return L"мышь";
    case DeviceCategory::Keyboard: return L"клавиатура";
    case DeviceCategory::Headset: return L"гарнитура";
    case DeviceCategory::Controller: return L"геймпад";
    default: return L"другое";
    }
}

// Bluetooth devices are often named after their owner. Collects those names (audio endpoints, HID
// collections, battery cards) and replaces them with "model + category + hash" everywhere in the report.
class BluetoothNames {
public:
    BluetoothNames(const std::string& salt, DiagPrivacyContext& ctx) : salt_(salt), ctx_(ctx) {}

    std::wstring Label(const std::wstring& raw, const std::wstring& category) {
        // The same device is "X", "X Stereo" and "X Hands-Free AG Audio" in different places: one hash.
        const std::wstring core = CleanAudioName(raw);
        const std::wstring label = AnonymizeBluetoothName(core, category, Utf8ToWide(SaltedShortHash(salt_, core)));
        if (label != core && core.size() >= 3) {
            auto& known = ctx_.bluetoothNames;
            if (std::none_of(known.begin(), known.end(), [&](const auto& p) { return p.first == core; })) {
                known.push_back({core, label});
                std::sort(known.begin(), known.end(),
                          [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
            }
        }
        return label;
    }

    void ApplyTo(AudioRow& row) {
        if (!row.bluetooth) return;
        const bool templateDesc = IsTemplateAudioCategory(row.desc);
        const std::wstring rawIface = row.iface.empty() ? row.shortName : row.iface;
        const std::wstring category = row.formFactor <= 9 ? FormFactorName(row.formFactor) : L"устройство";
        const std::wstring label = Label(rawIface, category);
        const bool handsFree = rawIface.find(L"Hands-Free") != std::wstring::npos;  // HFP vs. A2DP matters for support
        if (!templateDesc) row.desc = Label(row.desc, category);
        row.iface = label + (handsFree ? L" Hands-Free" : L"");
        row.friendly = row.desc.empty() ? row.iface : (row.desc + L" (" + row.iface + L")");
        row.shortName = templateDesc ? label : row.desc;
    }

private:
    const std::string& salt_;
    DiagPrivacyContext& ctx_;
};

std::wstring HexList(const std::vector<uint8_t>& ids) {
    if (ids.empty()) return L"—";
    std::wstring s;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i) s += L",";
        s += wireless::Hex2(ids[i]);
    }
    return s;
}

std::wstring MiCol(const HidCollectionInfo& c) {
    std::wstring s = c.interfaceNumber >= 0 ? (L"MI_" + wireless::Hex2(static_cast<uint8_t>(c.interfaceNumber))) : L"—";
    if (c.collectionNumber >= 0) s += L" COL" + wireless::Hex2(static_cast<uint8_t>(c.collectionNumber));
    if (c.bluetooth) s += L" BT";
    return s;
}

std::wstring MdCell(std::wstring s) {
    for (auto& ch : s) {
        if (ch == L'|') ch = L'/';
        if (ch == L'\n' || ch == L'\r') ch = L' ';
    }
    return s.empty() ? L"—" : s;
}

bool WriteFileBytes(const std::wstring& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

std::wstring DiagnosticsRoot() {
    std::wstring root = GetAppDataDir();
    if (root.empty()) return {};
    root += L"\\diagnostics";
    CreateDirectoryW(root.c_str(), nullptr);
    return root;
}

std::wstring Stamp(const SYSTEMTIME& st) {
    wchar_t buf[32]{};
    swprintf_s(buf, L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::wstring HumanTime(const SYSTEMTIME& st) {
    wchar_t buf[32]{};
    swprintf_s(buf, L"%04u-%02u-%02u %02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    return buf;
}

struct BleGattCharInfo {
    std::wstring uuid;
    std::wstring props;
    int valueLength = -1; // >= 0 only for standard safe Battery Service (0x180F) cached reads; never reads personal/vendor data
};

struct BleGattServiceInfo {
    std::wstring uuid;
    std::vector<BleGattCharInfo> characteristics;
};

struct BleGattDeviceInfo {
    std::wstring name;
    std::wstring idHash;
    uint16_t appearance = 0;
    std::vector<BleGattServiceInfo> services;
};

std::wstring FormatGattProps(uint32_t rawProps) {
    std::wstring s;
    auto add = [&](uint32_t bit, const wchar_t* tag) {
        if ((rawProps & bit) != 0) {
            if (!s.empty()) s += L",";
            s += tag;
        }
    };
    using P = winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCharacteristicProperties;
    add(static_cast<uint32_t>(P::Read), L"R");
    add(static_cast<uint32_t>(P::Write), L"W");
    add(static_cast<uint32_t>(P::WriteWithoutResponse), L"WnR");
    add(static_cast<uint32_t>(P::Notify), L"N");
    add(static_cast<uint32_t>(P::Indicate), L"I");
    return s.empty() ? std::wstring(L"—") : s;
}

bool IsStandardBatteryServiceUuid(const winrt::guid& g) {
    static constexpr uint8_t kBase[8] = {0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB};
    return g.Data1 == 0x0000180Fu && g.Data2 == 0x0000u && g.Data3 == 0x1000u &&
           std::equal(std::begin(kBase), std::end(kBase), g.Data4);
}

std::vector<BleGattDeviceInfo> QueryBleGatt(const std::string& salt, BluetoothNames& bt) {
    std::vector<BleGattDeviceInfo> out;
    using winrt::Windows::Devices::Bluetooth::BluetoothCacheMode;
    using winrt::Windows::Devices::Bluetooth::BluetoothLEDevice;
    using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCommunicationStatus;
    using winrt::Windows::Devices::Enumeration::DeviceInformation;
    using winrt::Windows::Devices::Enumeration::DeviceInformationCollection;

    std::atomic<bool> stop{false};
    try {
        auto props = winrt::single_threaded_vector<winrt::hstring>({
            L"System.Devices.Aep.ContainerId",
            L"System.Devices.Aep.IsConnected"
        });
        const winrt::hstring selector = BluetoothLEDevice::GetDeviceSelectorFromPairingState(true);
        auto listOpt = AwaitWithTimeout<DeviceInformationCollection>(
            DeviceInformation::FindAllAsync(selector, props), 2500, stop);
        if (!listOpt.has_value() || !*listOpt) return out;

        for (const DeviceInformation& di : *listOpt) {
            bool connected = false;
            try {
                const auto pm = di.Properties();
                if (pm.HasKey(L"System.Devices.Aep.IsConnected")) {
                    if (auto pv = pm.Lookup(L"System.Devices.Aep.IsConnected").try_as<winrt::Windows::Foundation::IPropertyValue>()) {
                        if (pv.Type() == winrt::Windows::Foundation::PropertyType::Boolean) connected = pv.GetBoolean();
                    }
                }
            } catch (...) {
            }
            if (!connected) continue;

            const std::wstring rawName(di.Name().c_str());
            const std::wstring rawId(di.Id().c_str());
            auto devOpt = AwaitWithTimeout<BluetoothLEDevice>(BluetoothLEDevice::FromIdAsync(di.Id()), 2000, stop);
            if (!devOpt.has_value() || !*devOpt) continue;

            BluetoothLEDevice bleDev = *devOpt;
            BleGattDeviceInfo info;
            info.idHash = Utf8ToWide(SaltedShortHash(salt, rawId));
            DeviceCategory cat = InferDeviceCategory(rawName);
            try {
                if (const auto app = bleDev.Appearance()) {
                    info.appearance = app.RawValue();
                    const DeviceCategory appCat = InferDeviceCategoryFromBleAppearance(info.appearance);
                    if (appCat != DeviceCategory::Other) cat = appCat;
                }
            } catch (...) {
            }
            info.name = rawName.empty()
                ? L"Bluetooth LE"
                : bt.Label(rawName, cat == DeviceCategory::Other ? L"устройство" : CategoryName(cat));

            try {
                auto svcsOpt = AwaitWithTimeout(bleDev.GetGattServicesAsync(BluetoothCacheMode::Cached), 1500, stop);
                if (svcsOpt.has_value() && *svcsOpt && svcsOpt->Status() == GattCommunicationStatus::Success) {
                    for (const auto& svc : svcsOpt->Services()) {
                        BleGattServiceInfo sInfo;
                        const winrt::guid sUuid = svc.Uuid();
                        sInfo.uuid = FormatBleUuid(sUuid.Data1, sUuid.Data2, sUuid.Data3, sUuid.Data4);
                        const bool isBatSvc = IsStandardBatteryServiceUuid(sUuid);
                        try {
                            auto charsOpt = AwaitWithTimeout(svc.GetCharacteristicsAsync(BluetoothCacheMode::Cached), 1200, stop);
                            if (charsOpt.has_value() && *charsOpt && charsOpt->Status() == GattCommunicationStatus::Success) {
                                for (const auto& ch : charsOpt->Characteristics()) {
                                    BleGattCharInfo cInfo;
                                    const winrt::guid cUuid = ch.Uuid();
                                    cInfo.uuid = FormatBleUuid(cUuid.Data1, cUuid.Data2, cUuid.Data3, cUuid.Data4);
                                    cInfo.props = FormatGattProps(static_cast<uint32_t>(ch.CharacteristicProperties()));
                                    if (isBatSvc &&
                                        (static_cast<uint32_t>(ch.CharacteristicProperties()) &
                                         static_cast<uint32_t>(winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCharacteristicProperties::Read)) != 0) {
                                        auto readOpt = AwaitWithTimeout(ch.ReadValueAsync(BluetoothCacheMode::Cached), 600, stop);
                                        if (readOpt.has_value() && *readOpt &&
                                            readOpt->Status() == GattCommunicationStatus::Success && readOpt->Value()) {
                                            cInfo.valueLength = static_cast<int>(readOpt->Value().Length());
                                        }
                                    }
                                    sInfo.characteristics.push_back(std::move(cInfo));
                                }
                            }
                        } catch (...) {
                        }
                        try {
                            svc.Close();
                        } catch (...) {
                        }
                        info.services.push_back(std::move(sInfo));
                    }
                }
            } catch (...) {
            }
            try {
                bleDev.Close();
            } catch (...) {
            }
            out.push_back(std::move(info));
        }
    } catch (...) {
    }
    return out;
}

} // namespace

bool ParseVidPid(const std::wstring& text, uint16_t& vid, uint16_t& pid) {
    std::wstring s;
    for (wchar_t ch : text) {
        if (!std::iswspace(ch)) s.push_back(static_cast<wchar_t>(std::towupper(ch)));
    }
    size_t sep = s.find(L':');
    if (sep == std::wstring::npos) sep = s.find(L'_');
    if (sep == std::wstring::npos || sep == 0 || sep + 1 >= s.size()) return false;
    auto parse = [](std::wstring part, uint16_t& out) {
        if (part.rfind(L"0X", 0) == 0) part = part.substr(2);
        if (part.empty() || part.size() > 4) return false;
        unsigned v = 0;
        for (wchar_t ch : part) {
            int d = -1;
            if (ch >= L'0' && ch <= L'9') d = ch - L'0';
            else if (ch >= L'A' && ch <= L'F') d = ch - L'A' + 10;
            if (d < 0) return false;
            v = v * 16 + static_cast<unsigned>(d);
        }
        out = static_cast<uint16_t>(v);
        return true;
    };
    return parse(s.substr(0, sep), vid) && parse(s.substr(sep + 1), pid);
}

DiagExportResult ExportDiagnostics(const DiagAppState& stateIn) {
    DiagExportResult res;
    DiagPrivacyContext priv = MakePrivacyContext();
    const std::string salt = MakeDiagSalt();
    auto clean = [&](const std::wstring& s) { return SanitizeDiagText(s, priv); };
    auto hashId = [&](const std::wstring& s) { return Utf8ToWide(SaltedShortHash(salt, s)); };

    DiagAppState state = stateIn;
    const std::wstring dataDir = GetAppDataDir();
    const std::wstring profilesPath = dataDir.empty() ? std::wstring() : dataDir + L"\\device_profiles.json";
    std::vector<std::string> profileErrors;
    const auto profiles = BatteryManager::LoadProfiles(profilesPath, &profileErrors);
    const bool profilesFile = !profilesPath.empty() && GetFileAttributesW(profilesPath.c_str()) != INVALID_FILE_ATTRIBUTES;

    if (!state.hasBatteries) {
        BatteryModuleConfig cfg;
        cfg.enabled = true;
        cfg.enableLogitechHidpp = state.logitechHidppEnabled;
        cfg.enableWirelessHid = state.wirelessHidEnabled;
        cfg.enableWirelessExperimental = state.wirelessExperimentalEnabled;
        cfg.enableAppleBle = state.appleBleEnabled;
        cfg.enableTwsRfcomm = state.twsRfcommEnabled;
        cfg.profilesPath = profilesPath;
        state.batteries = BatteryManager::ProbeOnce(cfg, &state.wireless);
        state.hasBatteries = true;
    }
    if (!state.hasSensors) {
        SystemSensorsMonitor mon;
        mon.Initialize();
        mon.SampleFull(true);  // baselines of the delta-based sensors (GPU engines)
        Sleep(600);
        state.sensors = mon.SampleFull(true);
        mon.Shutdown();
        state.hasSensors = true;
    }

    const AutoStartTarget autoStart = QueryAutoStartTarget();
    const OsInfo os = QueryOs();
    const auto monitors = QueryMonitors();
    const Tweakers tweakers = QueryTweakers();
    const auto gpus = QueryGpus();
    auto audio = QueryAudio(salt);
    auto collections = wireless::EnumerateHidCollections();
    wireless::PollContext ctx;
    const auto assignments = wireless::AssignCollections(collections, profiles, ctx);
    std::map<size_t, const wireless::DeviceProfile*> assignedBy;
    for (const auto& a : assignments) assignedBy[a.index] = a.profile;
    auto tamadoRole = [&](size_t i) -> std::wstring {
        const auto& c = collections[i];
        if (wireless::IsForbiddenCollection(c, profiles)) return L"не трогаем (служебная коллекция)";
        const auto it = assignedBy.find(i);
        if (it != assignedBy.end() && it->second) {
            if (it->second->family == wireless::ProtocolFamily::Forbidden) return L"не трогаем: " + it->second->note;
            return std::wstring(wireless::FamilyLabel(it->second->family)) + L" [" + Utf8ToWide(it->second->id) + L"]";
        }
        if (wireless::IsStandardHidCandidate(c, ctx, profiles)) return L"стандартный HID (заряд из дескриптора)";
        if (ctx.IsClaimed(c.vid, c.pid)) {
            return std::wstring(L"устройство у семейства ") + wireless::FamilyLabel(ctx.Owner(c.vid, c.pid));
        }
        return L"—";
    };

    // Personal names of Bluetooth devices, before anything is written.
    BluetoothNames bt(salt, priv);
    std::set<std::wstring> btContainers;
    for (auto& c : collections) {
        if (!c.bluetooth) continue;
        if (!c.containerId.empty()) btContainers.insert(c.containerId);
        const bool mouse = c.usagePage == 0x0001 && c.usage == 0x0002;
        const bool keyboard = c.usagePage == 0x0001 && c.usage == 0x0006;
        if (!c.productName.empty()) c.productName = bt.Label(c.productName, mouse ? L"мышь" : keyboard ? L"клавиатура" : L"устройство");
    }
    for (auto& a : audio) bt.ApplyTo(a);
    for (auto& d : state.batteries.devices) {
        const bool viaBluetooth = d.source == BatterySource::BluetoothLe || d.source == BatterySource::BluetoothClassic ||
                                  d.source == BatterySource::AppleBle || d.source == BatterySource::LogitechBle ||
                                  d.source == BatterySource::TwsRfcomm ||
                                  (!d.containerId.empty() && btContainers.count(d.containerId) != 0);
        if (viaBluetooth && !d.name.empty()) d.name = bt.Label(d.name, d.category == DeviceCategory::Other ? L"устройство" : CategoryName(d.category));
    }
    const auto bleGatt = QueryBleGatt(salt, bt);

    SYSTEMTIME now{};
    GetLocalTime(&now);
    const std::wstring root = DiagnosticsRoot();
    if (root.empty()) {
        res.error = Tr("diag.no_data_dir");
        return res;
    }
    const std::wstring name = L"Tamado-diag-" + Stamp(now);
    res.folder = root + L"\\" + name;
    CreateDirectoryW(res.folder.c_str(), nullptr);

    // ---- diagnostics.json ------------------------------------------------------------------
    JsonOut j;
    j.Begin(nullptr, '{');
    j.Int("schema_version", 1);
    j.Str("created", HumanTime(now));
    j.Begin("app", '{');
    j.Str("version", kAppVersion);
    j.Bool("portable", IsPortableMode());
    j.Bool("live_app_data", state.fromRunningApp);
    j.Bool("batteries_enabled", state.batteriesEnabled);
    j.Bool("logitech_hidpp", state.logitechHidppEnabled);
    j.Bool("wireless_hid", state.wirelessHidEnabled);
    j.Bool("wireless_experimental", state.wirelessExperimentalEnabled);
    j.Bool("pause_in_fullscreen", state.pauseInFullscreen);
    j.Bool("apple_ble", state.appleBleEnabled);
    j.Bool("tws_rfcomm", state.twsRfcommEnabled);
    j.Bool("cpu_temp_external", state.cpuTempExternalEnabled);
    j.Bool("cpu_temp_acpi", state.cpuTempAcpiEnabled);
    j.Int("battery_poll_sec", state.batteryPollSec);
    j.Str("autostart", autoStart == AutoStartTarget::Off ? L"off" : autoStart == AutoStartTarget::ThisExe ? L"this_exe" : L"other_exe");
    j.Bool("device_profiles_json", profilesFile);
    j.Begin("device_profiles_errors", '[');
    for (const auto& e : profileErrors) j.Str(nullptr, clean(Utf8ToWide(e)));
    j.End(']');
    j.End('}');
    j.Begin("os", '{');
    j.Int("major", os.major);
    j.Int("minor", os.minor);
    j.Int("build", os.build);
    j.Int("ubr", os.ubr);
    j.Str("display_version", os.displayVersion);
    j.Str("edition", os.edition);
    j.Str("locale", os.locale);
    j.Str("ui_language", os.uiLanguage);
    j.End('}');
    j.Begin("monitors", '[');
    for (const auto& m : monitors) {
        j.Begin(nullptr, '{');
        j.Int("width", m.width);
        j.Int("height", m.height);
        j.Int("dpi", m.dpi);
        j.Bool("primary", m.primary);
        j.End('}');
    }
    j.End(']');
    j.Begin("taskbar_tweakers", '{');
    j.Bool("windhawk", tweakers.windhawk);
    j.Bool("translucenttb", tweakers.translucentTb);
    j.Bool("startallback", tweakers.startAllBack);
    j.Bool("explorerpatcher", tweakers.explorerPatcher);
    j.End('}');
    j.Begin("gpus", '[');
    for (const auto& g : gpus) {
        j.Begin(nullptr, '{');
        j.Str("name", clean(g.name));
        j.Str("vendor_id", wireless::Hex4(static_cast<uint16_t>(g.vendorId)));
        j.Str("device_id", wireless::Hex4(static_cast<uint16_t>(g.deviceId)));
        j.Int("vram_mb", static_cast<long long>(g.vramMb));
        j.Bool("software", g.software);
        j.End('}');
    }
    j.End(']');
    j.Begin("sensors", '{');
    j.Bool("cpu_temperature_available", state.sensors.cpuTempC > 0);
    j.Str("cpu_temperature_source", FormatCpuTempSourceKey(state.sensors.cpuTempSource));
    j.Str("gpu_name", clean(state.sensors.gpuName));
    j.Int("gpu_percent", state.sensors.gpuPercent);
    j.Bool("gpu_temperature_available", state.sensors.gpuTempC > 0);
    j.Int("vram_percent", state.sensors.vramPercent);
    j.End('}');
    j.Begin("audio", '[');
    for (const auto& a : audio) {
        j.Begin(nullptr, '{');
        j.Str("direction", a.capture ? L"capture" : L"render");
        j.Str("id_hash", a.idHash);
        j.Str("friendly_name", clean(a.friendly));
        j.Str("device_desc", clean(a.desc));
        j.Str("interface_name", clean(a.iface));
        j.Str("enumerator", a.enumerator);
        j.Int("form_factor", a.formFactor);
        j.Str("tamado_short_name", clean(a.shortName));
        j.End('}');
    }
    j.End(']');
    j.Begin("hid_collections", '[');
    for (size_t i = 0; i < collections.size(); ++i) {
        const auto& c = collections[i];
        j.Begin(nullptr, '{');
        j.Str("vid_pid", wireless::FormatVidPid(c.vid, c.pid));
        j.Str("bcd_device", wireless::Hex4(c.version));
        j.Int("interface", c.interfaceNumber);
        j.Int("collection", c.collectionNumber);
        j.Bool("bluetooth", c.bluetooth);
        j.Str("usage", wireless::Hex4(c.usagePage) + L":" + wireless::Hex4(c.usage));
        j.Int("in_len", c.inLen);
        j.Int("out_len", c.outLen);
        j.Int("feat_len", c.featLen);
        j.Str("input_report_ids", HexList(c.inputReportIds));
        j.Str("output_report_ids", HexList(c.outputReportIds));
        j.Str("feature_report_ids", HexList(c.featureReportIds));
        j.Str("product", clean(c.productName));
        j.Str("container_hash", hashId(c.containerId));
        j.Int("battery_usages", static_cast<long long>(c.batteryUsages.size()));
        j.Str("tamado", clean(tamadoRole(i)));
        j.End('}');
    }
    j.End(']');
    j.Begin("wireless_status", '[');
    for (const auto& s : state.wireless) {
        j.Begin(nullptr, '{');
        j.Str("vid_pid", s.vidPid);
        j.Str("product", clean(s.product));
        j.Str("family", Utf8ToWide(wireless::FamilyKey(s.family)));
        j.Str("profile", Utf8ToWide(s.profileId));
        j.Int("interface", s.interfaceNumber);
        j.Str("result", clean(s.result));
        j.End('}');
    }
    j.End(']');
    j.Begin("batteries", '[');
    for (const auto& d : state.batteries.devices) {
        j.Begin(nullptr, '{');
        j.Str("name", clean(d.name));
        j.Str("id_hash", hashId(d.id));
        j.Str("category", CategoryName(d.category));
        j.Str("source", FormatBatterySource(d.source));
        j.Int("percent", d.percent);
        j.Bool("charging", d.isCharging);
        j.Bool("connected", d.isConnected);
        j.Str("note", clean(d.note));
        j.End('}');
    }
    j.End(']');
    j.Begin("ble_gatt", '[');
    for (const auto& dev : bleGatt) {
        j.Begin(nullptr, '{');
        j.Str("name", clean(dev.name));
        j.Str("id_hash", dev.idHash);
        j.Str("appearance", wireless::Hex4(dev.appearance));
        j.Begin("services", '[');
        for (const auto& svc : dev.services) {
            j.Begin(nullptr, '{');
            j.Str("uuid", svc.uuid);
            j.Begin("characteristics", '[');
            for (const auto& ch : svc.characteristics) {
                j.Begin(nullptr, '{');
                j.Str("uuid", ch.uuid);
                j.Str("props", ch.props);
                if (ch.valueLength >= 0) j.Int("len", ch.valueLength);
                j.End('}');
            }
            j.End(']');
            j.End('}');
        }
        j.End(']');
        j.End('}');
    }
    j.End(']');
    j.End('}');
    const std::string jsonText = j.Take() + "\n";

    // ---- summary.md ---------------------------------------------------------------------
    std::wstring md;
    md += L"# Диагностика Tamado\n\n";
    md += L"- Создано: " + HumanTime(now) + L"\n";
    md += L"- Tamado " + std::wstring(kAppVersion) + (IsPortableMode() ? L" (портативный режим)" : L" (установленная версия)") + L"\n";
    md += std::wstring(L"- Автозапуск указывает на этот exe: ") +
          (autoStart == AutoStartTarget::Off ? L"автозапуск выключен" : autoStart == AutoStartTarget::ThisExe ? L"да" : L"нет, на другую копию") + L"\n";
    md += std::wstring(L"- Данные о заряде: ") + (state.fromRunningApp ? L"живые данные запущенной программы" : L"разовый опрос при сборке") + L"\n\n";
    md += L"> Этот файл можно прочитать перед отправкой. В нём нет имени пользователя и ПК, путей, серийных номеров "
          L"USB и мониторов, заголовков окон, списка процессов, паролей и токенов. У Bluetooth-устройств с личным именем "
          L"вместо имени — модель. Идентификаторы устройств заменены короткими хэшами с солью, своей для каждого отчёта.\n\n";

    md += L"## Система\n\n";
    const std::wstring winName = (os.major == 10 && os.build >= 22000) ? L"11" : (std::to_wstring(os.major) + L"." + std::to_wstring(os.minor));
    md += L"- Windows " + winName + L", сборка " +
          std::to_wstring(os.build) + L"." + std::to_wstring(os.ubr) +
          (os.displayVersion.empty() ? L"" : (L" (" + os.displayVersion + L")")) +
          (os.edition.empty() ? L"" : (L", " + os.edition)) + L"\n";
    md += L"- Язык: " + (os.uiLanguage.empty() ? std::wstring(L"—") : os.uiLanguage) + L", региональные: " +
          (os.locale.empty() ? std::wstring(L"—") : os.locale) + L"\n";
    md += L"- Мониторы (" + std::to_wstring(monitors.size()) + L"):";
    for (const auto& m : monitors) {
        md += L" " + std::to_wstring(m.width) + L"×" + std::to_wstring(m.height) + L" @" +
              std::to_wstring(m.dpi * 100 / 96) + L"%" + (m.primary ? L" (основной)" : L"") + L";";
    }
    md += L"\n";
    auto yn = [](bool v) { return v ? L"да" : L"нет"; };
    md += std::wstring(L"- Твикеры панели задач: Windhawk — ") + yn(tweakers.windhawk) + L", TranslucentTB — " +
          yn(tweakers.translucentTb) + L", StartAllBack — " + yn(tweakers.startAllBack) + L", ExplorerPatcher — " +
          yn(tweakers.explorerPatcher) + L"\n";
    for (const auto& g : gpus) {
        md += L"- Видеокарта: " + clean(g.name) + L" (" + wireless::Hex4(static_cast<uint16_t>(g.vendorId)) + L":" +
              wireless::Hex4(static_cast<uint16_t>(g.deviceId)) + L"), VRAM " + std::to_wstring(g.vramMb) + L" МБ" +
              (g.software ? L", программная" : L"") + L"\n";
    }
    md += L"- Датчики Tamado: GPU " + (state.sensors.gpuPercent >= 0 ? std::to_wstring(state.sensors.gpuPercent) + L"%" : std::wstring(L"—")) +
          L", температура GPU " + (state.sensors.gpuTempC > 0 ? std::wstring(L"доступна") : std::wstring(L"недоступна")) +
          L", температура CPU " + (state.sensors.cpuTempC > 0
              ? (std::wstring(L"доступна (") + FormatCpuTempSourceKey(state.sensors.cpuTempSource) + L")")
              : std::wstring(L"недоступна")) + L"\n\n";

    md += L"## Устройства с зарядом (что видит Tamado)\n\n";
    if (state.batteries.devices.empty()) {
        md += L"Устройства с данными о заряде не найдены.\n\n";
    } else {
        md += L"| Устройство | Тип | Источник | Заряд | Состояние |\n|---|---|---|---|---|\n";
        for (const auto& d : state.batteries.devices) {
            std::wstring st = d.isConnected ? L"подключено" : L"отключено";
            if (d.isCharging) st += L", заряжается";
            if (!d.note.empty()) st += L"; " + d.note;
            md += L"| " + MdCell(clean(d.name)) + L" | " + CategoryName(d.category) + L" | " + FormatBatterySource(d.source) +
                  L" | " + (d.percent >= 0 ? std::to_wstring(d.percent) + L"%" : std::wstring(L"—")) + L" | " +
                  MdCell(clean(st)) + L" |\n";
        }
        md += L"\n";
    }

    md += L"## Беспроводные донглы и геймпады (ядро 2.4 ГГц)\n\n";
    if (state.wireless.empty()) {
        md += L"Подходящих устройств не найдено.\n\n";
    } else {
        md += L"| VID:PID | Продукт | Семейство | Результат |\n|---|---|---|---|\n";
        for (const auto& s : state.wireless) {
            md += L"| " + s.vidPid + L" | " + MdCell(clean(s.product)) + L" | " + wireless::FamilyLabel(s.family) +
                  L" | " + MdCell(clean(s.result)) + L" |\n";
        }
        md += L"\n";
    }

    md += L"## HID-коллекции (" + std::to_wstring(collections.size()) + L")\n\n";
    md += L"| VID:PID | Интерфейс | UsagePage:Usage | In/Out/Feat | Report ID (in / out / feat) | Продукт | Tamado |\n"
          L"|---|---|---|---|---|---|---|\n";
    for (size_t i = 0; i < collections.size(); ++i) {
        const auto& c = collections[i];
        md += L"| " + wireless::FormatVidPid(c.vid, c.pid) + L" | " + MiCol(c) + L" | " + wireless::Hex4(c.usagePage) +
              L":" + wireless::Hex4(c.usage) + L" | " + std::to_wstring(c.inLen) + L"/" + std::to_wstring(c.outLen) +
              L"/" + std::to_wstring(c.featLen) + L" | " + HexList(c.inputReportIds) + L" / " +
              HexList(c.outputReportIds) + L" / " + HexList(c.featureReportIds) + L" | " +
              MdCell(clean(c.productName)) + L" | " + MdCell(clean(tamadoRole(i))) + L" |\n";
    }
    md += L"\n";

    md += L"## Bluetooth LE (GATT-службы)\n\n";
    if (bleGatt.empty()) {
        md += L"Подключённые Bluetooth LE устройства не найдены.\n\n";
    } else {
        md += L"| Устройство | Appearance | Службы и характеристики (только UUID, флаги и длины) |\n"
              L"|---|---|---|\n";
        for (const auto& dev : bleGatt) {
            std::wstring svcSummary;
            for (size_t si = 0; si < dev.services.size(); ++si) {
                if (si) svcSummary += L"; ";
                const auto& svc = dev.services[si];
                svcSummary += svc.uuid;
                if (!svc.characteristics.empty()) {
                    svcSummary += L" [";
                    for (size_t ci = 0; ci < svc.characteristics.size(); ++ci) {
                        if (ci) svcSummary += L", ";
                        const auto& ch = svc.characteristics[ci];
                        svcSummary += ch.uuid + L"(" + ch.props;
                        if (ch.valueLength >= 0) svcSummary += L", " + std::to_wstring(ch.valueLength) + L"B";
                        svcSummary += L")";
                    }
                    svcSummary += L"]";
                }
            }
            md += L"| " + MdCell(clean(dev.name)) + L" | 0x" + wireless::Hex4(dev.appearance) + L" | " +
                  MdCell(svcSummary.empty() ? L"—" : svcSummary) + L" |\n";
        }
        md += L"\n";
    }

    md += L"## Звук\n\n| Направление | Имя Windows | DeviceDesc | Интерфейс | Шина | Тип | Имя в Tamado |\n"
          L"|---|---|---|---|---|---|---|\n";
    for (const auto& a : audio) {
        md += L"| " + std::wstring(a.capture ? L"запись" : L"вывод") + L" | " + MdCell(clean(a.friendly)) + L" | " +
              MdCell(clean(a.desc)) + L" | " + MdCell(clean(a.iface)) + L" | " + MdCell(a.enumerator) + L" | " +
              FormFactorName(a.formFactor) + L" | " + MdCell(clean(a.shortName)) + L" |\n";
    }
    md += L"\n";

    const std::wstring recentCrashPath = FindRecentCrashLog(GetCrashLogsDir(GetAppDataDir()), kDiagRecentCrashDays);
    std::wstring recentCrashName;
    std::string recentCrashText;
    if (!recentCrashPath.empty()) {
        HANDLE cf = CreateFileW(recentCrashPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (cf != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz{};
            if (GetFileSizeEx(cf, &sz) && sz.QuadPart > 0) {
                const DWORD toRead = static_cast<DWORD>(std::min<LONGLONG>(sz.QuadPart, 64 * 1024));
                std::string raw(toRead, '\0');
                DWORD got = 0;
                if (ReadFile(cf, raw.data(), toRead, &got, nullptr) && got > 0) {
                    raw.resize(got);
                    recentCrashName = ExtractModuleBasename(recentCrashPath);
                    recentCrashText = WideToUtf8(SanitizeCrashText(Utf8ToWide(raw), priv));
                }
            }
            CloseHandle(cf);
        }
    }

    if (!recentCrashName.empty()) {
        md += L"## Журнал сбоев\n\n";
        md += L"- За последние 7 дней зафиксирован сбой: приложен файл `" + recentCrashName + L"`.\n\n";
    }

    md += L"## Что дальше\n\n";
    md += L"- Если вашего донгла нет в таблице «Беспроводные донглы», запустите пассивную пробу (ничего не отправляет "
          L"в устройство, 20 секунд): `Tamado.exe --listen-hid VID:PID` и подвигайте мышью — файл появится рядом с этим отчётом.\n";
    if (ctx.Owner(0x046D, 0x0ACB) == wireless::ProtocolFamily::Forbidden) {
        md += L"- Logitech G435 первой ревизии (046D:0ACB): по донглу заряд не читается (опрос обрывает звук). "
              L"Подключите гарнитуру по Bluetooth — заряд появится сам.\n";
    }
    md += L"- Отправить отчёт: https://github.com/tamado-app/tamado/issues (приложите zip-архив).\n";

    const std::string mdText = WideToUtf8(md);
    const std::string eventsText = WideToUtf8(GlobalEventLog().FormatSanitized(priv));
    res.summaryPath = res.folder + L"\\summary.md";
    const bool okMd = WriteFileBytes(res.summaryPath, mdText);
    const bool okJson = WriteFileBytes(res.folder + L"\\diagnostics.json", jsonText);
    const bool okEvents = WriteFileBytes(res.folder + L"\\events.log", eventsText);
    bool okCrash = true;
    std::vector<ZipEntry> zipEntries = {
        {"summary.md", mdText},
        {"diagnostics.json", jsonText},
        {"events.log", eventsText},
    };
    if (!recentCrashName.empty() && !recentCrashText.empty()) {
        okCrash = WriteFileBytes(res.folder + L"\\" + recentCrashName, recentCrashText);
        zipEntries.push_back({WideToUtf8(recentCrashName), recentCrashText});
    }
    const uint16_t dosTime = static_cast<uint16_t>((now.wHour << 11) | (now.wMinute << 5) | (now.wSecond / 2));
    const uint16_t dosDate = static_cast<uint16_t>(((now.wYear - 1980) << 9) | (now.wMonth << 5) | now.wDay);
    const std::string zip = BuildStoredZip(zipEntries, dosTime, dosDate);
    res.zipPath = root + L"\\" + name + L".zip";
    const bool okZip = WriteFileBytes(res.zipPath, zip);
    res.ok = okMd && okJson && okEvents && okCrash && okZip;
    if (!res.ok) res.error = Tr("diag.write_failed");
    return res;
}

ListenResult ListenHid(uint16_t vid, uint16_t pid, int seconds, void (*progress)(const std::wstring&)) {
    ListenResult res;
    seconds = std::clamp(seconds, 5, 30);
    DiagPrivacyContext priv = MakePrivacyContext();
    const std::string salt = MakeDiagSalt();
    BluetoothNames bt(salt, priv);
    const auto profiles = BatteryManager::LoadProfiles({});
    const auto all = wireless::EnumerateHidCollections();
    std::vector<const HidCollectionInfo*> targets;
    std::wstring product;
    for (const auto& c : all) {
        if (c.vid != vid || c.pid != pid) continue;
        if (product.empty()) product = c.bluetooth && !c.productName.empty() ? bt.Label(c.productName, L"устройство") : c.productName;
        if (IsListenHidCandidate(c, profiles)) targets.push_back(&c);
    }
    for (const auto& p : profiles) {
        if (p.family == wireless::ProtocolFamily::Forbidden && (p.flags & wireless::kProfileDeviceLevel) && p.vid == vid &&
            std::find(p.pids.begin(), p.pids.end(), pid) != p.pids.end()) {
            res.message = L"Это устройство Tamado не открывает даже для чтения. " + p.note;
            return res;
        }
    }
    if (targets.empty()) {
        res.message = L"У устройства " + wireless::FormatVidPid(vid, pid) +
                      L" нет вендорных коллекций для прослушивания (или оно не подключено).";
        return res;
    }

    struct Frame {
        ULONGLONG ms;
        size_t col;
        std::vector<uint8_t> data;
        int repeats;
    };
    std::mutex m;
    std::vector<Frame> frames;
    std::vector<std::wstring> openErrors(targets.size());
    const ULONGLONG start = GetTickCount64();
    const ULONGLONG deadline = start + static_cast<ULONGLONG>(seconds) * 1000ULL;
    std::atomic<int> total{0};
    std::vector<std::thread> threads;
    for (size_t i = 0; i < targets.size(); ++i) {
        threads.emplace_back([&, i]() {
            const auto& c = *targets[i];
            wireless::HidHandle h = wireless::OpenHidCollection(c.path, wireless::HidAccess::Read, true);  // read-only
            if (!h.Valid()) {
                openErrors[i] = L"не открылась (" + std::to_wstring(GetLastError()) + L")";
                return;
            }
            HidD_SetNumInputBuffers(h.Get(), 128);
            wireless::OverlappedIo io;
            std::vector<uint8_t> buf(c.inLen, 0);
            while (GetTickCount64() < deadline && total.load() < 4000) {
                DWORD n = 0;
                const auto st = io.Read(h.Get(), buf.data(), c.inLen, deadline, n);
                if (st != wireless::IoStatus::Ok) break;
                std::vector<uint8_t> data(buf.begin(), buf.begin() + std::min<DWORD>(n, c.inLen));
                std::lock_guard lock(m);
                // Collapse identical consecutive frames of one collection.
                auto last = std::find_if(frames.rbegin(), frames.rend(), [&](const Frame& f) { return f.col == i; });
                if (last != frames.rend() && last->data == data) {
                    ++last->repeats;
                } else {
                    frames.push_back({GetTickCount64() - start, i, std::move(data), 1});
                }
                ++total;
            }
        });
    }
    if (progress) progress(L"Слушаем " + std::to_wstring(targets.size()) + L" коллекц. " + std::to_wstring(seconds) + L" с…");
    for (auto& t : threads) t.join();

    SYSTEMTIME now{};
    GetLocalTime(&now);
    std::wstring text;
    text += L"Tamado " + std::wstring(kAppVersion) + L" — пассивная проба HID " + wireless::FormatVidPid(vid, pid) + L"\n";
    text += L"Создано: " + HumanTime(now) + L", длительность " + std::to_wstring(seconds) + L" с\n";
    text += L"Продукт: " + SanitizeDiagText(product.empty() ? L"—" : product, priv) + L"\n";
    text += L"Отправлено в устройство: 0 байт (коллекции открыты только на чтение)\n\n";
    text += L"Коллекции:\n";
    for (size_t i = 0; i < targets.size(); ++i) {
        const auto& c = *targets[i];
        text += L"  [" + std::to_wstring(i) + L"] " + MiCol(c) + L"  " + wireless::Hex4(c.usagePage) + L":" +
                wireless::Hex4(c.usage) + L"  in/out/feat " + std::to_wstring(c.inLen) + L"/" + std::to_wstring(c.outLen) +
                L"/" + std::to_wstring(c.featLen) + L"  report id in " + HexList(c.inputReportIds) +
                (openErrors[i].empty() ? L"" : (L"  — " + openErrors[i])) + L"\n";
    }
    text += L"\nКадры (мс от начала, коллекция, байты; ×N — одинаковые подряд):\n";
    for (const auto& f : frames) {
        wchar_t head[48]{};
        swprintf_s(head, L"+%6llu  [%zu]  ", f.ms, f.col);
        text += head;
        for (size_t k = 0; k < f.data.size(); ++k) {
            if (k) text += L" ";
            text += wireless::Hex2(f.data[k]);
        }
        if (f.repeats > 1) text += L"  ×" + std::to_wstring(f.repeats);
        text += L"\n";
    }
    if (frames.empty()) text += L"  (кадров не было — подвигайте мышью / нажмите клавишу-модификатор и повторите)\n";

    const std::wstring root = DiagnosticsRoot();
    if (root.empty()) {
        res.message = Tr("diag.no_data_dir");
        return res;
    }
    res.path = root + L"\\listen-" + wireless::Hex4(vid) + L"_" + wireless::Hex4(pid) + L"-" + Stamp(now) + L".txt";
    res.ok = WriteFileBytes(res.path, WideToUtf8(text));
    res.collections = static_cast<int>(targets.size());
    res.frames = static_cast<int>(frames.size());
    res.message = res.ok ? Tr("common.done") : Tr("diag.file_write_failed");
    return res;
}

} // namespace tamado::diag
