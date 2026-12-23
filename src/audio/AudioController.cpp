#include "audio/AudioController.h"

#include "app/I18n.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwctype>
#include <map>

#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmreg.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>

namespace tamado {

namespace {

const CLSID kClsidPolicyConfigClient = {
    0x870AF99C, 0x171D, 0x4F9E, {0xAF, 0x0D, 0xE6, 0x3D, 0xF4, 0x0C, 0x2B, 0xC9}
};
const IID kIidPolicyConfig = {
    0xF8679F50, 0x850A, 0x41CF, {0x9C, 0x72, 0x43, 0x0F, 0x29, 0x02, 0x90, 0xC8}
};
const IID kIidPolicyConfigVista = {
    0x568B9108, 0x44BF, 0x40B4, {0x90, 0x06, 0x86, 0xAF, 0xE5, 0xB5, 0xA6, 0x20}
};

struct IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, struct DeviceShareMode*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, struct DeviceShareMode*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole eRole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

struct IPolicyConfigVista : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, struct DeviceShareMode*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, struct DeviceShareMode*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole eRole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

std::wstring GetDeviceId(IMMDevice* dev) {
    if (!dev) return {};
    LPWSTR raw = nullptr;
    if (FAILED(dev->GetId(&raw)) || !raw) return {};
    std::wstring res(raw);
    CoTaskMemFree(raw);
    return res;
}

// Endpoint property keys, defined locally (devpkey.h / mmdeviceapi.h need INITGUID otherwise).
constexpr PROPERTYKEY kPKeyDeviceDesc = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
constexpr PROPERTYKEY kPKeyDeviceFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
constexpr PROPERTYKEY kPKeyDeviceEnumeratorName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 24};
constexpr PROPERTYKEY kPKeyDeviceInterfaceFriendlyName = {{0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};
constexpr PROPERTYKEY kPKeyAudioEndpointFormFactor = {{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};

std::wstring ReadStringProp(IPropertyStore* store, const PROPERTYKEY& key) {
    std::wstring res;
    PROPVARIANT v{};
    PropVariantInit(&v);
    if (SUCCEEDED(store->GetValue(key, &v)) && v.vt == VT_LPWSTR && v.pwszVal) res = v.pwszVal;
    PropVariantClear(&v);
    return res;
}

// Fills name (full), shortName, form factor and bus of one endpoint.
void ReadDeviceNames(IMMDevice* dev, AudioDeviceInfo& info) {
    info.name = Tr("common.device");
    info.shortName = info.name;
    if (!dev) return;
    IPropertyStore* store = nullptr;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &store)) || !store) return;

    const std::wstring friendly = ReadStringProp(store, kPKeyDeviceFriendlyName);
    const std::wstring desc = ReadStringProp(store, kPKeyDeviceDesc);
    const std::wstring iface = ReadStringProp(store, kPKeyDeviceInterfaceFriendlyName);
    const std::wstring enumerator = ReadStringProp(store, kPKeyDeviceEnumeratorName);
    PROPVARIANT v{};
    PropVariantInit(&v);
    if (SUCCEEDED(store->GetValue(kPKeyAudioEndpointFormFactor, &v)) && v.vt == VT_UI4) {
        info.formFactor = ToAudioFormFactor(v.ulVal);
    }
    PropVariantClear(&v);
    store->Release();

    info.bus = ClassifyAudioBus(enumerator);
    if (!friendly.empty()) info.name = friendly;
    AudioNameSource src;
    src.deviceDesc = desc;
    src.interfaceName = iface;
    src.friendlyName = friendly;
    src.formFactor = info.formFactor;
    src.bus = info.bus;
    info.shortName = FormatShortAudioDeviceName(src);
}

void ResolveCollisions(std::vector<AudioDeviceInfo>& devices) {
    std::vector<AudioShortNameItem> items;
    items.reserve(devices.size());
    for (const auto& d : devices) items.push_back({d.shortName, d.bus, d.formFactor});
    ResolveAudioShortNameCollisions(items);
    for (size_t i = 0; i < devices.size(); ++i) devices[i].shortName = items[i].shortName;
}

std::wstring GetDefaultId(IMMDeviceEnumerator* enumerator, EDataFlow flow, ERole role) {
    if (!enumerator) return {};
    IMMDevice* dev = nullptr;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(flow, role, &dev)) || !dev) return {};
    std::wstring id = GetDeviceId(dev);
    dev->Release();
    return id;
}

bool SetEndpointRole(const std::wstring& deviceId, ERole role) {
    IPolicyConfig* p = nullptr;
    if (SUCCEEDED(CoCreateInstance(kClsidPolicyConfigClient, nullptr, CLSCTX_ALL, kIidPolicyConfig, reinterpret_cast<void**>(&p))) && p) {
        const HRESULT hr = p->SetDefaultEndpoint(deviceId.c_str(), role);
        p->Release();
        return SUCCEEDED(hr);
    }
    IPolicyConfigVista* pv = nullptr;
    if (SUCCEEDED(CoCreateInstance(kClsidPolicyConfigClient, nullptr, CLSCTX_ALL, kIidPolicyConfigVista, reinterpret_cast<void**>(&pv))) && pv) {
        const HRESULT hr = pv->SetDefaultEndpoint(deviceId.c_str(), role);
        pv->Release();
        return SUCCEEDED(hr);
    }
    return false;
}

std::wstring FriendlyProcessName(uint32_t pid, const std::wstring& rawDisplayName) {
    if (!rawDisplayName.empty() && rawDisplayName.front() != L'@') {
        return rawDisplayName;
    }
    if (pid == 0) return Tr("common.system");
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    std::wstring exeName;
    if (proc) {
        wchar_t path[MAX_PATH * 2]{};
        DWORD sz = static_cast<DWORD>(std::size(path));
        if (QueryFullProcessImageNameW(proc, 0, path, &sz) && sz > 0) {
            std::wstring full(path, sz);
            const size_t slash = full.find_last_of(L"\\/");
            exeName = (slash == std::wstring::npos) ? full : full.substr(slash + 1);
        }
        CloseHandle(proc);
    }
    if (exeName.empty()) return Tr("common.app");
    if (exeName.size() > 4) {
        std::wstring tail = exeName.substr(exeName.size() - 4);
        for (auto& ch : tail) ch = static_cast<wchar_t>(std::towlower(ch));
        if (tail == L".exe") exeName.resize(exeName.size() - 4);
    }
    std::wstring lower = exeName;
    for (auto& ch : lower) ch = static_cast<wchar_t>(std::towlower(ch));
    if (lower == L"chrome") return L"Chrome";
    if (lower == L"msedge") return L"Edge";
    if (lower == L"firefox") return L"Firefox";
    if (lower == L"browser" || lower == L"yandex") return L"Яндекс Браузер";
    if (lower == L"yandexmusic") return L"Яндекс Музыка";
    if (lower == L"spotify") return L"Spotify";
    if (lower == L"telegram") return L"Telegram";
    if (lower == L"discord") return L"Discord";
    if (lower == L"vlc") return L"VLC";
    if (lower == L"code") return L"VS Code";
    if (!exeName.empty()) {
        exeName[0] = static_cast<wchar_t>(std::towupper(exeName[0]));
    }
    return exeName;
}

} // namespace

class AudioController::NotificationClient final : public IMMNotificationClient, public IAudioEndpointVolumeCallback {
public:
    NotificationClient(ChangeCallback cb, ChangeCallback arrived, ChangeCallback levels)
        : onChanged_(std::move(cb)), onArrived_(std::move(arrived)), onLevels_(std::move(levels)) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refCount_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG c = --refCount_;
        if (c == 0) delete this;
        return c;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(IMMNotificationClient)) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IAudioEndpointVolumeCallback)) {
            *ppv = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) override {
        if (onLevels_) onLevels_();
        else Notify();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD state) override {
        Notify();
        if (state == DEVICE_STATE_ACTIVE && onArrived_) onArrived_();  // only posts a message (no COM work here)
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        Notify();
        if (onArrived_) onArrived_();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { Notify(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override { Notify(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    void Notify() {
        if (onChanged_) onChanged_();
    }

    std::atomic<ULONG> refCount_{1};
    ChangeCallback onChanged_;
    ChangeCallback onArrived_;
    ChangeCallback onLevels_;
};

AudioController::~AudioController() {
    Shutdown();
}

bool AudioController::Initialize(ChangeCallback onChanged, ChangeCallback onDeviceArrived, ChangeCallback onLevels) {
    if (enumerator_) return true;

    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&enumerator_));
    if (FAILED(hr) || !enumerator_) {
        enumerator_ = nullptr;
        return false;
    }

    client_ = new NotificationClient(std::move(onChanged), std::move(onDeviceArrived), std::move(onLevels));
    enumerator_->RegisterEndpointNotificationCallback(client_);
    RefreshVolumeSubscriptions();
    return true;
}

void AudioController::Shutdown() {
    ClearVolumeSubscriptions();
    if (enumerator_ && client_) {
        enumerator_->UnregisterEndpointNotificationCallback(client_);
    }
    if (client_) {
        client_->Release();
        client_ = nullptr;
    }
    if (enumerator_) {
        enumerator_->Release();
        enumerator_ = nullptr;
    }
}

void AudioController::ClearVolumeSubscriptions() {
    for (const auto& entry : volumes_) {
        entry.volume->UnregisterControlChangeNotify(client_);
        entry.volume->Release();
    }
    volumes_.clear();
    defaultRenderId_.clear();
}

void AudioController::RefreshVolumeSubscriptions() {
    std::vector<std::wstring> ids;
    defaultRenderId_ = GetDefaultId(enumerator_, eRender, eConsole);
    for (const auto flow : {eRender, eCapture}) {
        for (const auto role : {eConsole, eCommunications}) {
            auto id = GetDefaultId(enumerator_, flow, role);
            if (!id.empty() && std::find(ids.begin(), ids.end(), id) == ids.end()) {
                ids.push_back(std::move(id));
            }
        }
    }

    for (auto it = volumes_.begin(); it != volumes_.end();) {
        if (std::find(ids.begin(), ids.end(), it->id) != ids.end()) {
            ++it;
            continue;
        }
        it->volume->UnregisterControlChangeNotify(client_);
        it->volume->Release();
        it = volumes_.erase(it);
    }
    for (const auto& id : ids) {
        if (std::any_of(volumes_.begin(), volumes_.end(), [&](const auto& v) { return v.id == id; })) continue;
        IMMDevice* device = nullptr;
        if (FAILED(enumerator_->GetDevice(id.c_str(), &device))) continue;
        IAudioEndpointVolume* volume = nullptr;
        device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr,
                         reinterpret_cast<void**>(&volume));
        device->Release();
        if (!volume) continue;
        if (SUCCEEDED(volume->RegisterControlChangeNotify(client_))) {
            volumes_.push_back({id, volume});
        } else {
            volume->Release();
        }
    }
}

AudioSnapshot AudioController::QuerySnapshot(bool includeSessions) {
    AudioSnapshot snap;
    if (!enumerator_) return snap;

    RefreshVolumeSubscriptions();
    snap.defaultOutputId = GetDefaultId(enumerator_, eRender, eConsole);
    const std::wstring defaultOutComms = GetDefaultId(enumerator_, eRender, eCommunications);
    snap.defaultInputId = GetDefaultId(enumerator_, eCapture, eConsole);
    const std::wstring defaultInComms = GetDefaultId(enumerator_, eCapture, eCommunications);

    if (snap.defaultInputId.empty()) snap.defaultInputId = defaultInComms;

    auto collect = [&](EDataFlow flow, const std::wstring& defCon, const std::wstring& defCom, std::vector<AudioDeviceInfo>& dst) {
        IMMDeviceCollection* col = nullptr;
        if (FAILED(enumerator_->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col)) || !col) return;
        UINT count = 0;
        col->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* dev = nullptr;
            if (SUCCEEDED(col->Item(i, &dev)) && dev) {
                AudioDeviceInfo info;
                info.id = GetDeviceId(dev);
                ReadDeviceNames(dev, info);
                info.isDefaultConsole = (info.id == defCon);
                info.isDefaultComms = (info.id == defCom);
                dst.push_back(std::move(info));
                dev->Release();
            }
        }
        col->Release();
    };

    collect(eRender, snap.defaultOutputId, defaultOutComms, snap.outputs);
    collect(eCapture, snap.defaultInputId, defaultInComms, snap.inputs);
    ResolveCollisions(snap.outputs);
    ResolveCollisions(snap.inputs);

    for (const auto& o : snap.outputs) {
        if (o.isDefaultConsole) {
            snap.defaultOutputName = o.name;
            snap.defaultOutputShortName = o.shortName;
            snap.defaultOutputFormFactor = o.formFactor;
            break;
        }
    }
    for (const auto& in : snap.inputs) {
        if (in.isDefaultConsole) {
            snap.defaultInputName = in.name;
            snap.defaultInputShortName = in.shortName;
            break;
        }
    }

    IMMDevice* defOutDev = nullptr;
    if (SUCCEEDED(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &defOutDev)) && defOutDev) {
        IAudioEndpointVolume* vol = nullptr;
        if (SUCCEEDED(defOutDev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(&vol))) && vol) {
            float scalar = 0.0f;
            BOOL muted = FALSE;
            if (SUCCEEDED(vol->GetMasterVolumeLevelScalar(&scalar))) {
                snap.masterVolume = std::clamp(scalar, 0.0f, 1.0f);
            }
            if (SUCCEEDED(vol->GetMute(&muted))) {
                snap.masterMuted = (muted != FALSE);
            }
            vol->Release();
        }
        defOutDev->Release();
    }

    for (const auto& in : snap.inputs) {
        if (!in.isDefaultConsole && !in.isDefaultComms) continue;
        snap.hasMic = true;
        IMMDevice* dev = nullptr;
        if (FAILED(enumerator_->GetDevice(in.id.c_str(), &dev))) continue;
        IAudioEndpointVolume* volume = nullptr;
        dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr,
                      reinterpret_cast<void**>(&volume));
        dev->Release();
        if (!volume) continue;
        BOOL muted = FALSE;
        if (SUCCEEDED(volume->GetMute(&muted))) snap.micMuted |= muted != FALSE;
        volume->Release();
    }

    if (includeSessions) {
        snap.sessions = QueryAppSessions();
        for (const auto& s : snap.sessions) {
            if (s.active && !s.muted && s.volume > 0.005f) {
                snap.hasActivePlayback = true;
                break;
            }
        }
    }

    return snap;
}

bool AudioController::UpdateLevels(AudioSnapshot& snap) {
    float level = snap.masterVolume;
    bool masterMuted = snap.masterMuted;
    bool micMuted = false, micKnown = false;
    for (const auto& v : volumes_) {
        BOOL muted = FALSE;
        if (v.id == defaultRenderId_) {
            float scalar = 0.0f;
            if (SUCCEEDED(v.volume->GetMasterVolumeLevelScalar(&scalar))) level = std::clamp(scalar, 0.0f, 1.0f);
            if (SUCCEEDED(v.volume->GetMute(&muted))) masterMuted = muted != FALSE;
        }
        // The microphones QuerySnapshot looks at: the default one and the one for calls.
        const auto in = std::find_if(snap.inputs.begin(), snap.inputs.end(), [&](const auto& d) { return d.id == v.id; });
        if (in != snap.inputs.end() && (in->isDefaultConsole || in->isDefaultComms) && SUCCEEDED(v.volume->GetMute(&muted))) {
            micKnown = true;
            micMuted = micMuted || muted != FALSE;
        }
    }
    if (!micKnown) micMuted = snap.micMuted;
    const bool changed = std::abs(level - snap.masterVolume) > 0.0005f || masterMuted != snap.masterMuted || micMuted != snap.micMuted;
    snap.masterVolume = level;
    snap.masterMuted = masterMuted;
    snap.micMuted = micMuted;
    return changed;
}

std::vector<AudioAppSession> AudioController::QueryAppSessions() {
    std::vector<AudioAppSession> result;
    if (!enumerator_) return result;

    IMMDevice* dev = nullptr;
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) || !dev) {
        return result;
    }

    IAudioSessionManager2* mgr = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr,
                                reinterpret_cast<void**>(&mgr))) && mgr) {
        IAudioSessionEnumerator* enumer = nullptr;
        if (SUCCEEDED(mgr->GetSessionEnumerator(&enumer)) && enumer) {
            int count = 0;
            enumer->GetCount(&count);
            std::map<uint32_t, AudioAppSession> byPid;
            const DWORD selfPid = GetCurrentProcessId();
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (FAILED(enumer->GetSession(i, &ctrl)) || !ctrl) continue;
                AudioSessionState state = AudioSessionStateInactive;
                ctrl->GetState(&state);
                if (state != AudioSessionStateExpired) {
                    IAudioSessionControl2* ctrl2 = nullptr;
                    if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2),
                                                       reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                        const bool isSysSounds = (ctrl2->IsSystemSoundsSession() == S_OK);
                        DWORD pid = 0;
                        ctrl2->GetProcessId(&pid);
                        if (!isSysSounds && pid != 0 && pid != selfPid) {
                            ISimpleAudioVolume* vol = nullptr;
                            if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume),
                                                               reinterpret_cast<void**>(&vol))) && vol) {
                                float level = 1.0f;
                                BOOL muted = FALSE;
                                vol->GetMasterVolume(&level);
                                vol->GetMute(&muted);
                                std::wstring dispName;
                                LPWSTR rawDisp = nullptr;
                                if (SUCCEEDED(ctrl->GetDisplayName(&rawDisp)) && rawDisp) {
                                    dispName = rawDisp;
                                    CoTaskMemFree(rawDisp);
                                }
                                auto it = byPid.find(pid);
                                if (it == byPid.end()) {
                                    AudioAppSession s;
                                    s.pid = pid;
                                    s.id = L"pid:" + std::to_wstring(pid);
                                    s.name = FriendlyProcessName(pid, dispName);
                                    s.volume = std::clamp(level, 0.0f, 1.0f);
                                    s.muted = (muted != FALSE);
                                    s.active = (state == AudioSessionStateActive);
                                    byPid.emplace(pid, std::move(s));
                                } else {
                                    if (state == AudioSessionStateActive) {
                                        it->second.active = true;
                                        it->second.volume = std::clamp(level, 0.0f, 1.0f);
                                        it->second.muted = (muted != FALSE);
                                    }
                                }
                                vol->Release();
                            }
                        }
                        ctrl2->Release();
                    }
                }
                ctrl->Release();
            }
            enumer->Release();
            for (auto& [pid, session] : byPid) {
                result.push_back(std::move(session));
            }
            std::sort(result.begin(), result.end(), [](const AudioAppSession& a, const AudioAppSession& b) {
                if (a.active != b.active) return a.active > b.active;
                return a.name < b.name;
            });
            if (result.size() > 8) result.resize(8);
        }
        mgr->Release();
    }
    dev->Release();
    return result;
}

bool AudioController::HasActivePlayback() {
    if (!enumerator_) return false;
    IMMDevice* dev = nullptr;
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) || !dev) return false;
    bool active = false;
    IAudioSessionManager2* mgr = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr,
                                reinterpret_cast<void**>(&mgr))) && mgr) {
        IAudioSessionEnumerator* enumer = nullptr;
        if (SUCCEEDED(mgr->GetSessionEnumerator(&enumer)) && enumer) {
            int count = 0;
            enumer->GetCount(&count);
            for (int i = 0; i < count && !active; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (FAILED(enumer->GetSession(i, &ctrl)) || !ctrl) continue;
                AudioSessionState state = AudioSessionStateInactive;
                if (SUCCEEDED(ctrl->GetState(&state)) && state == AudioSessionStateActive) {
                    IAudioSessionControl2* ctrl2 = nullptr;
                    bool isSys = false;
                    if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2),
                                                       reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                        isSys = (ctrl2->IsSystemSoundsSession() == S_OK);
                        ctrl2->Release();
                    }
                    if (!isSys) {
                        ISimpleAudioVolume* vol = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume),
                                                           reinterpret_cast<void**>(&vol))) && vol) {
                            BOOL muted = FALSE;
                            float level = 0.0f;
                            vol->GetMute(&muted);
                            vol->GetMasterVolume(&level);
                            if (!muted && level > 0.005f) active = true;
                            vol->Release();
                        }
                    }
                }
                ctrl->Release();
            }
            enumer->Release();
        }
        mgr->Release();
    }
    dev->Release();
    return active;
}

bool AudioController::SetAppSessionVolume(uint32_t pid, float scalar01) {
    if (!enumerator_ || pid == 0) return false;
    const float clamped = std::clamp(scalar01, 0.0f, 1.0f);
    IMMDevice* dev = nullptr;
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) || !dev) return false;
    bool ok = false;
    IAudioSessionManager2* mgr = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr,
                                reinterpret_cast<void**>(&mgr))) && mgr) {
        IAudioSessionEnumerator* enumer = nullptr;
        if (SUCCEEDED(mgr->GetSessionEnumerator(&enumer)) && enumer) {
            int count = 0;
            enumer->GetCount(&count);
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (FAILED(enumer->GetSession(i, &ctrl)) || !ctrl) continue;
                IAudioSessionControl2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2),
                                                   reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    DWORD sessPid = 0;
                    if (SUCCEEDED(ctrl2->GetProcessId(&sessPid)) && sessPid == pid) {
                        ISimpleAudioVolume* vol = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume),
                                                           reinterpret_cast<void**>(&vol))) && vol) {
                            if (SUCCEEDED(vol->SetMasterVolume(clamped, nullptr))) ok = true;
                            if (clamped > 0.005f) {
                                BOOL muted = FALSE;
                                if (SUCCEEDED(vol->GetMute(&muted)) && muted) {
                                    vol->SetMute(FALSE, nullptr);
                                }
                            }
                            vol->Release();
                        }
                    }
                    ctrl2->Release();
                }
                ctrl->Release();
            }
            enumer->Release();
        }
        mgr->Release();
    }
    dev->Release();
    return ok;
}

bool AudioController::ToggleAppSessionMute(uint32_t pid) {
    if (!enumerator_ || pid == 0) return false;
    IMMDevice* dev = nullptr;
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) || !dev) return false;
    bool ok = false;
    IAudioSessionManager2* mgr = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr,
                                reinterpret_cast<void**>(&mgr))) && mgr) {
        IAudioSessionEnumerator* enumer = nullptr;
        if (SUCCEEDED(mgr->GetSessionEnumerator(&enumer)) && enumer) {
            int count = 0;
            enumer->GetCount(&count);
            bool decided = false;
            BOOL targetMute = TRUE;
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (FAILED(enumer->GetSession(i, &ctrl)) || !ctrl) continue;
                IAudioSessionControl2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2),
                                                   reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    DWORD sessPid = 0;
                    if (SUCCEEDED(ctrl2->GetProcessId(&sessPid)) && sessPid == pid) {
                        ISimpleAudioVolume* vol = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume),
                                                           reinterpret_cast<void**>(&vol))) && vol) {
                            if (!decided) {
                                BOOL cur = FALSE;
                                if (SUCCEEDED(vol->GetMute(&cur))) {
                                    targetMute = cur ? FALSE : TRUE;
                                    decided = true;
                                }
                            }
                            if (decided && SUCCEEDED(vol->SetMute(targetMute, nullptr))) ok = true;
                            vol->Release();
                        }
                    }
                    ctrl2->Release();
                }
                ctrl->Release();
            }
            enumer->Release();
        }
        mgr->Release();
    }
    dev->Release();
    return ok;
}

bool AudioController::SetDefaultOutput(const std::wstring& deviceId) {
    if (deviceId.empty()) return false;
    const bool ok1 = SetEndpointRole(deviceId, eConsole);
    const bool ok2 = SetEndpointRole(deviceId, eMultimedia);
    return ok1 || ok2;
}

bool AudioController::SetDefaultInput(const std::wstring& deviceId) {
    if (deviceId.empty()) return false;
    const bool ok1 = SetEndpointRole(deviceId, eConsole);
    const bool ok2 = SetEndpointRole(deviceId, eMultimedia);
    const bool ok3 = SetEndpointRole(deviceId, eCommunications);
    return ok1 || ok2 || ok3;
}

bool AudioController::SetMasterVolume(float scalar01) {
    if (!enumerator_) return false;
    const float clamped = std::clamp(scalar01, 0.0f, 1.0f);

    auto applyToVolume = [clamped](IAudioEndpointVolume* vol) -> bool {
        const bool ok = SUCCEEDED(vol->SetMasterVolumeLevelScalar(clamped, nullptr));
        if (clamped > 0.005f) {
            BOOL muted = FALSE;
            if (SUCCEEDED(vol->GetMute(&muted)) && muted != FALSE) {
                vol->SetMute(FALSE, nullptr);
            }
        }
        return ok;
    };

    // Reuse cached default render endpoint volume to keep slider dragging lag-free.
    if (!defaultRenderId_.empty()) {
        for (const auto& entry : volumes_) {
            if (entry.id == defaultRenderId_ && entry.volume) {
                if (applyToVolume(entry.volume)) return true;
                break;
            }
        }
    }

    IMMDevice* dev = nullptr;
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) || !dev) return false;

    bool ok = false;
    IAudioEndpointVolume* vol = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(&vol))) && vol) {
        ok = applyToVolume(vol);
        vol->Release();
    }
    dev->Release();
    return ok;
}

bool AudioController::ToggleMasterMute() {
    if (!enumerator_) return false;
    IMMDevice* dev = nullptr;
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) || !dev) return false;

    bool ok = false;
    IAudioEndpointVolume* vol = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(&vol))) && vol) {
        BOOL muted = FALSE;
        if (SUCCEEDED(vol->GetMute(&muted))) {
            ok = SUCCEEDED(vol->SetMute(muted ? FALSE : TRUE, nullptr));
        }
        vol->Release();
    }
    dev->Release();
    return ok;
}

bool AudioController::ToggleMicMute() {
    if (!enumerator_) return false;
    const auto console = GetDefaultId(enumerator_, eCapture, eConsole);
    const auto comms = GetDefaultId(enumerator_, eCapture, eCommunications);
    const BOOL mute = QuerySnapshot().micMuted ? FALSE : TRUE;
    bool ok = false;
    for (const auto role : {eConsole, eCommunications}) {
        if (role == eCommunications && comms == console) continue;
        IMMDevice* dev = nullptr;
        if (FAILED(enumerator_->GetDefaultAudioEndpoint(eCapture, role, &dev))) continue;
        IAudioEndpointVolume* volume = nullptr;
        dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr,
                      reinterpret_cast<void**>(&volume));
        dev->Release();
        if (!volume) continue;
        if (SUCCEEDED(volume->SetMute(mute, nullptr))) ok = true;
        volume->Release();
    }
    return ok;
}

} // namespace tamado
