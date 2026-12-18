#include "audio/PolicyConfigTest.h"

#include <sstream>
#include <vector>

#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>

namespace tamado {

namespace {

// CLSID_CPolicyConfigClient: {870AF99C-171D-4F9E-AF0D-E63DF40C2BC9}
const CLSID kClsidPolicyConfigClient = {
    0x870AF99C, 0x171D, 0x4F9E, {0xAF, 0x0D, 0xE6, 0x3D, 0xF4, 0x0C, 0x2B, 0xC9}
};

// IID_IPolicyConfig (Windows 7..11): {F8679F50-850A-41CF-9C72-430F290290C8}
const IID kIidPolicyConfig = {
    0xF8679F50, 0x850A, 0x41CF, {0x9C, 0x72, 0x43, 0x0F, 0x29, 0x02, 0x90, 0xC8}
};

// IID_IPolicyConfigVista: {568B9108-44BF-40B4-9006-86AFE5B5A620}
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

bool CheckProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elev{};
    DWORD size = sizeof(elev);
    bool result = false;
    if (GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &size)) {
        result = elev.TokenIsElevated != 0;
    }
    CloseHandle(token);
    return result;
}

std::wstring ReadDeviceFriendlyName(IMMDevice* dev) {
    if (!dev) return L"(unknown)";
    IPropertyStore* store = nullptr;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &store)) || !store) {
        return L"(unknown)";
    }
    PROPVARIANT var{};
    PropVariantInit(&var);
    std::wstring name = L"(unnamed)";
    if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &var)) && var.vt == VT_LPWSTR && var.pwszVal) {
        name = var.pwszVal;
    }
    PropVariantClear(&var);
    store->Release();
    return name;
}

std::wstring ReadDeviceId(IMMDevice* dev) {
    if (!dev) return L"";
    LPWSTR rawId = nullptr;
    if (FAILED(dev->GetId(&rawId)) || !rawId) return L"";
    std::wstring id(rawId);
    CoTaskMemFree(rawId);
    return id;
}

std::wstring GetCurrentDefaultId(IMMDeviceEnumerator* enumerator, std::wstring* outName = nullptr) {
    IMMDevice* dev = nullptr;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) || !dev) {
        return L"";
    }
    std::wstring id = ReadDeviceId(dev);
    if (outName) {
        *outName = ReadDeviceFriendlyName(dev);
    }
    dev->Release();
    return id;
}

} // namespace

PolicyConfigProbeResult RunPolicyConfigProbe(bool switchAndRestore) {
    PolicyConfigProbeResult res;
    res.isElevated = CheckProcessElevated();

    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&enumerator));
    if (FAILED(hr) || !enumerator) {
        res.hrCoCreate = hr;
        res.message = L"Не удалось создать IMMDeviceEnumerator";
        return res;
    }

    IMMDeviceCollection* collection = nullptr;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) && collection) {
        UINT count = 0;
        collection->GetCount(&count);
        res.deviceCount = static_cast<int>(count);
    }

    std::vector<std::wstring> deviceIds;
    if (collection) {
        for (int i = 0; i < res.deviceCount; ++i) {
            IMMDevice* dev = nullptr;
            if (SUCCEEDED(collection->Item(static_cast<UINT>(i), &dev)) && dev) {
                deviceIds.push_back(ReadDeviceId(dev));
                dev->Release();
            }
        }
        collection->Release();
    }

    const std::wstring origId = GetCurrentDefaultId(enumerator, &res.defaultDeviceName);
    if (origId.empty()) {
        enumerator->Release();
        res.message = L"Активное аудиоустройство вывода не найдено";
        return res;
    }

    IPolicyConfig* policy = nullptr;
    IPolicyConfigVista* policyVista = nullptr;
    res.hrCoCreate = CoCreateInstance(
        kClsidPolicyConfigClient,
        nullptr,
        CLSCTX_ALL,
        kIidPolicyConfig,
        reinterpret_cast<void**>(&policy));

    if (FAILED(res.hrCoCreate) || !policy) {
        res.hrCoCreate = CoCreateInstance(
            kClsidPolicyConfigClient,
            nullptr,
            CLSCTX_ALL,
            kIidPolicyConfigVista,
            reinterpret_cast<void**>(&policyVista));
    }

    if (FAILED(res.hrCoCreate) || (!policy && !policyVista)) {
        enumerator->Release();
        res.message = L"Не удалось создать IPolicyConfig";
        return res;
    }

    auto setDefault = [&](const std::wstring& id) -> HRESULT {
        if (policy) {
            return policy->SetDefaultEndpoint(id.c_str(), eConsole);
        }
        return policyVista->SetDefaultEndpoint(id.c_str(), eConsole);
    };

    if (switchAndRestore && deviceIds.size() >= 2) {
        std::wstring altId;
        for (const auto& id : deviceIds) {
            if (id != origId) {
                altId = id;
                break;
            }
        }
        res.hrSetDefault = setDefault(altId);
        const std::wstring afterAlt = GetCurrentDefaultId(enumerator);
        const HRESULT hrRestore = setDefault(origId);
        const std::wstring afterRestore = GetCurrentDefaultId(enumerator);
        res.verifiedSwitch = SUCCEEDED(res.hrSetDefault) &&
                             SUCCEEDED(hrRestore) &&
                             afterAlt == altId &&
                             afterRestore == origId;
        res.success = SUCCEEDED(res.hrSetDefault) && SUCCEEDED(hrRestore);
    } else {
        res.hrSetDefault = setDefault(origId);
        const std::wstring afterSame = GetCurrentDefaultId(enumerator);
        res.verifiedSwitch = SUCCEEDED(res.hrSetDefault) && (afterSame == origId);
        res.success = res.verifiedSwitch;
    }

    if (policy) policy->Release();
    if (policyVista) policyVista->Release();
    enumerator->Release();

    std::wostringstream oss;
    oss << L"isElevated=" << (res.isElevated ? L"true" : L"false")
        << L", activeRenderDevices=" << res.deviceCount
        << L", default=\"" << res.defaultDeviceName << L"\""
        << L", hrCoCreate=0x" << std::hex << res.hrCoCreate
        << L", hrSetDefault=0x" << std::hex << res.hrSetDefault
        << L", verified=" << (res.verifiedSwitch ? L"true" : L"false");
    res.message = oss.str();
    return res;
}

} // namespace tamado
