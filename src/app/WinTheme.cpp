#include "app/WinTheme.h"
#include "app/SystemPaths.h"

#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include <powrprof.h>
#include <wbemidl.h>
#include <oleauto.h>

#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "wbemuuid.lib")

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif

#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFE
#endif

#ifndef DWMWA_COLOR_DEFAULT
#define DWMWA_COLOR_DEFAULT 0xFFFFFFFF
#endif

#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

namespace tamado {

namespace {

struct AccentPolicy {
    int accentState;
    int accentFlags;
    DWORD gradientColor;
    int animationId;
};

struct WindowCompositionAttribData {
    DWORD attrib;
    PVOID pvData;
    SIZE_T cbData;
};

using FnSetWca = BOOL(WINAPI*)(HWND, WindowCompositionAttribData*);

FnSetWca GetSetWindowCompositionAttribute() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    return user32 ? reinterpret_cast<FnSetWca>(GetProcAddress(user32, "SetWindowCompositionAttribute")) : nullptr;
}

void ClearWindowCompositionAccent(HWND hwnd) {
    if (auto setWca = GetSetWindowCompositionAttribute()) {
        AccentPolicy off{0, 0, 0, 0};
        WindowCompositionAttribData data{19 /* WCA_ACCENT_POLICY */, &off, sizeof(off)};
        setWca(hwnd, &data);
    }
}

bool ReadDwordValue(const wchar_t* subKey, const wchar_t* valueName, DWORD defaultValue, DWORD& outValue) {
    outValue = defaultValue;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD size = sizeof(DWORD);
    DWORD type = 0;
    const LSTATUS status = RegQueryValueExW(
        key,
        valueName,
        nullptr,
        &type,
        reinterpret_cast<LPBYTE>(&outValue),
        &size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && type == REG_DWORD;
}

// Windows 11 Power Mode overlay GUIDs (Best Power Efficiency / Balanced / Best Performance).
constexpr GUID kOverlayBetterBattery = {0x961cc777, 0x2547, 0x4f9d, {0x81, 0x74, 0x7d, 0x86, 0x18, 0x1b, 0x8a, 0x7a}};
constexpr GUID kOverlayBalanced      = {0x00000000, 0x0000, 0x0000, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
constexpr GUID kOverlayMaxPerf       = {0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}};

// Classic power scheme GUIDs fallback.
constexpr GUID kSchemePowerSaver   = {0xa1841308, 0x3541, 0x4fab, {0xbc, 0x81, 0xf7, 0x15, 0x56, 0xf2, 0x0b, 0x4a}};
constexpr GUID kSchemeBalanced     = {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}};
constexpr GUID kSchemeHighPerf     = {0x8c5e7fda, 0xe8bf, 0x4a96, {0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c}};
constexpr GUID kSchemeUltimatePerf = {0xe9a42b02, 0xd5df, 0x448d, {0xaa, 0x00, 0x03, 0xf1, 0x47, 0x49, 0xeb, 0x61}};

using FnPowerGetEffectiveOverlayScheme = DWORD(WINAPI*)(GUID*);
using FnPowerSetActiveOverlayScheme = DWORD(WINAPI*)(GUID);

} // namespace

bool IsRemoteSession() {
    return GetSystemMetrics(SM_REMOTESESSION) != 0;
}

bool SystemAllowsAnimations() {
    // Over RDP every animation frame is a screen update sent through the network: flat and still.
    if (IsRemoteSession()) return false;
    BOOL enabled = FALSE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}

bool IsSystemDarkMode() {
    DWORD appsUseLight = 0;
    if (ReadDwordValue(
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            0,
            appsUseLight)) {
        return appsUseLight == 0;
    }
    return true;
}

bool ResolveDarkMode(ThemeMode mode) {
    if (IsHighContrastEnabled()) {
        const auto color = GetSysColor(COLOR_WINDOW);
        return (GetRValue(color) * 299 + GetGValue(color) * 587 + GetBValue(color) * 114) < 128000;
    }
    return mode == ThemeMode::System ? IsSystemDarkMode() : mode == ThemeMode::Dark;
}

COLORREF RgbHexToColorRef(uint32_t rgbHex) {
    const BYTE r = static_cast<BYTE>((rgbHex >> 16) & 0xFFu);
    const BYTE g = static_cast<BYTE>((rgbHex >> 8) & 0xFFu);
    const BYTE b = static_cast<BYTE>(rgbHex & 0xFFu);
    return RGB(r, g, b);
}

uint32_t ColorRefToRgbHex(COLORREF color) {
    return (static_cast<uint32_t>(GetRValue(color)) << 16) |
           (static_cast<uint32_t>(GetGValue(color)) << 8) |
           static_cast<uint32_t>(GetBValue(color));
}

bool IsAccentLight(COLORREF color) {
    const int luma = GetRValue(color) * 299 + GetGValue(color) * 587 + GetBValue(color) * 114;
    return luma >= 158000;
}

COLORREF ResolveAccent(AccentPreset preset, bool dark, uint32_t customAccentRgb) {
    switch (preset) {
    case AccentPreset::Graphite:
        return dark ? RGB(214, 220, 232) : RGB(54, 62, 78);
    case AccentPreset::System:
        return GetSystemAccentColor(dark);
    case AccentPreset::Cobalt:
        return dark ? RGB(82, 156, 255) : RGB(24, 96, 212);
    case AccentPreset::Emerald:
        return dark ? RGB(52, 208, 138) : RGB(16, 138, 84);
    case AccentPreset::Coral:
        return dark ? RGB(255, 118, 108) : RGB(212, 62, 56);
    case AccentPreset::Amber:
        return dark ? RGB(248, 182, 68) : RGB(180, 108, 0);
    case AccentPreset::Indigo:
        return dark ? RGB(144, 138, 255) : RGB(84, 72, 212);
    case AccentPreset::Custom:
        return RgbHexToColorRef(customAccentRgb);
    default:
        return dark ? RGB(214, 220, 232) : RGB(54, 62, 78);
    }
}

bool IsTransparencyEnabled() {
    // RDP mode: no acrylic, no captured-backdrop blur — every window falls back to the solid fill,
    // exactly as with "Transparency effects" switched off in Windows.
    if (IsRemoteSession()) return false;
    DWORD enabled = 1;
    if (ReadDwordValue(
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"EnableTransparency",
            1,
            enabled)) {
        return enabled != 0;
    }
    return true;
}

bool IsHighContrastEnabled() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)) {
        return (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    }
    return false;
}

// Keep the user's true Windows accent color vibrant instead of washing it into pastel;
// only gently lift very dark colors on dark backgrounds so text/sliders remain legible.
COLORREF NormalizeAccentForDark(BYTE r8, BYTE g8, BYTE b8) {
    float r = static_cast<float>(r8) / 255.0f;
    float g = static_cast<float>(g8) / 255.0f;
    float b = static_cast<float>(b8) / 255.0f;
    const float maxC = std::max({r, g, b});
    const float minC = std::min({r, g, b});
    float l = (maxC + minC) * 0.5f;
    float s = 0.0f;
    float h = 0.0f;
    const float d = maxC - minC;
    if (d > 0.0001f) {
        s = (l > 0.5f) ? (d / (2.0f - maxC - minC)) : (d / (maxC + minC));
        if (maxC == r) h = (g - b) / d + (g < b ? 6.0f : 0.0f);
        else if (maxC == g) h = (b - r) / d + 2.0f;
        else h = (r - g) / d + 4.0f;
        h /= 6.0f;
    }

    if (l >= 0.44f) {
        return RGB(r8, g8, b8);
    }
    l = 0.50f;

    auto hue2rgb = [](float p, float q, float t) {
        if (t < 0.0f) t += 1.0f;
        if (t > 1.0f) t -= 1.0f;
        if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
        if (t < 0.5f) return q;
        if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
        return p;
    };

    float outR = l, outG = l, outB = l;
    if (s > 0.0001f) {
        const float q = l < 0.5f ? l * (1.0f + s) : (l + s - l * s);
        const float p = 2.0f * l - q;
        outR = hue2rgb(p, q, h + 1.0f / 3.0f);
        outG = hue2rgb(p, q, h);
        outB = hue2rgb(p, q, h - 1.0f / 3.0f);
    }
    return RGB(
        static_cast<BYTE>(std::clamp(outR * 255.0f + 0.5f, 0.0f, 255.0f)),
        static_cast<BYTE>(std::clamp(outG * 255.0f + 0.5f, 0.0f, 255.0f)),
        static_cast<BYTE>(std::clamp(outB * 255.0f + 0.5f, 0.0f, 255.0f)));
}

COLORREF GetSystemAccentColor(bool darkMode) {
    DWORD abgr = 0;
    if (ReadDwordValue(
            L"Software\\Microsoft\\Windows\\DWM",
            L"AccentColor",
            0,
            abgr) && abgr != 0) {
        const BYTE r = static_cast<BYTE>(abgr & 0xFF);
        const BYTE g = static_cast<BYTE>((abgr >> 8) & 0xFF);
        const BYTE b = static_cast<BYTE>((abgr >> 16) & 0xFF);
        if (darkMode) {
            return NormalizeAccentForDark(r, g, b);
        }
        return RGB(r, g, b);
    }
    return darkMode ? RGB(82, 156, 255) : RGB(0, 103, 192);
}

LaptopPowerInfo QueryLaptopPowerInfo(bool includeBrightness) {
    LaptopPowerInfo info{};
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        const bool noBattery = (sps.BatteryFlag == 128) || (sps.BatteryFlag == 255);
        info.hasBattery = !noBattery && (sps.BatteryLifePercent <= 100);
        if (info.hasBattery) {
            info.batteryPercent = static_cast<int>(sps.BatteryLifePercent);
            info.isCharging = (sps.ACLineStatus == 1) || ((sps.BatteryFlag & 8) != 0);
        }
    }

    GUID activeScheme{};
    bool hasActiveScheme = false;
    {
        GUID* scheme = nullptr;
        if (PowerGetActiveScheme(nullptr, &scheme) == ERROR_SUCCESS && scheme) {
            activeScheme = *scheme;
            hasActiveScheme = true;
            LocalFree(scheme);
        }
    }

    bool resolvedMode = false;
    if (hasActiveScheme && !IsEqualGUID(activeScheme, kSchemeBalanced)) {
        if (IsEqualGUID(activeScheme, kSchemePowerSaver)) {
            info.powerMode = PowerModePreset::Quiet;
            resolvedMode = true;
        } else if (IsEqualGUID(activeScheme, kSchemeHighPerf) || IsEqualGUID(activeScheme, kSchemeUltimatePerf)) {
            info.powerMode = PowerModePreset::Performance;
            resolvedMode = true;
        }
    }

    if (!resolvedMode) {
        HMODULE powr = GetModuleHandleW(L"powrprof.dll");
        if (!powr) powr = LoadSystemDll(L"powrprof.dll");
        if (powr) {
            auto fnGetOverlay = reinterpret_cast<FnPowerGetEffectiveOverlayScheme>(
                GetProcAddress(powr, "PowerGetEffectiveOverlayScheme"));
            if (fnGetOverlay) {
                GUID active{};
                if (fnGetOverlay(&active) == ERROR_SUCCESS) {
                    if (IsEqualGUID(active, kOverlayBetterBattery)) {
                        info.powerMode = PowerModePreset::Quiet;
                        resolvedMode = true;
                    } else if (IsEqualGUID(active, kOverlayMaxPerf)) {
                        info.powerMode = PowerModePreset::Performance;
                        resolvedMode = true;
                    } else if (IsEqualGUID(active, kOverlayBalanced)) {
                        info.powerMode = PowerModePreset::Balanced;
                        resolvedMode = true;
                    }
                }
            }
        }
    }
    if (!resolvedMode) {
        info.powerMode = PowerModePreset::Balanced;
    }
    if (includeBrightness && info.hasBattery) {
        info.brightnessPercent = QueryLaptopBrightness();
    }
    return info;
}

int QueryLaptopBrightness() {
    IWbemLocator* loc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&loc))) || !loc) {
        return -1;
    }
    int result = -1;
    IWbemServices* svc = nullptr;
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    if (ns && SUCCEEDED(loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc)) && svc) {
        CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                          RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        BSTR lang = SysAllocString(L"WQL");
        BSTR query = SysAllocString(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
        IEnumWbemClassObject* enumer = nullptr;
        if (lang && query && SUCCEEDED(svc->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &enumer)) && enumer) {
            IWbemClassObject* obj = nullptr;
            ULONG returned = 0;
            if (SUCCEEDED(enumer->Next(1500, 1, &obj, &returned)) && returned > 0 && obj) {
                VARIANT v{};
                VariantInit(&v);
                if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr))) {
                    if (v.vt == VT_UI1) result = static_cast<int>(v.bVal);
                    else if (v.vt == VT_I4) result = static_cast<int>(v.lVal);
                    else if (v.vt == VT_UI4) result = static_cast<int>(v.ulVal);
                    if (result >= 0) result = std::clamp(result, 0, 100);
                }
                VariantClear(&v);
                obj->Release();
            }
            enumer->Release();
        }
        if (query) SysFreeString(query);
        if (lang) SysFreeString(lang);
        svc->Release();
    }
    if (ns) SysFreeString(ns);
    loc->Release();
    return result;
}

bool SetLaptopBrightness(int percent) {
    const int clamped = std::clamp(percent, 0, 100);
    IWbemLocator* loc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&loc))) || !loc) {
        return false;
    }
    bool ok = false;
    IWbemServices* svc = nullptr;
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    if (ns && SUCCEEDED(loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc)) && svc) {
        CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                          RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        BSTR className = SysAllocString(L"WmiMonitorBrightnessMethods");
        BSTR methodName = SysAllocString(L"WmiSetBrightness");
        IWbemClassObject* cls = nullptr;
        IWbemClassObject* inDef = nullptr;
        if (className && methodName &&
            SUCCEEDED(svc->GetObject(className, 0, nullptr, &cls, nullptr)) && cls &&
            SUCCEEDED(cls->GetMethod(methodName, 0, &inDef, nullptr)) && inDef) {
            IWbemClassObject* inInst = nullptr;
            if (SUCCEEDED(inDef->SpawnInstance(0, &inInst)) && inInst) {
                VARIANT vTimeout{};
                VariantInit(&vTimeout);
                vTimeout.vt = VT_I4;
                vTimeout.lVal = 0;
                inInst->Put(L"Timeout", 0, &vTimeout, 0);

                VARIANT vBright{};
                VariantInit(&vBright);
                vBright.vt = VT_UI1;
                vBright.bVal = static_cast<BYTE>(clamped);
                inInst->Put(L"Brightness", 0, &vBright, 0);

                static std::wstring cachedRelPath;
                auto execWithPath = [&](const std::wstring& relPath) -> bool {
                    if (relPath.empty()) return false;
                    BSTR bPath = SysAllocString(relPath.c_str());
                    if (!bPath) return false;
                    IWbemClassObject* outInst = nullptr;
                    const HRESULT hr = svc->ExecMethod(bPath, methodName, 0, nullptr, inInst, &outInst, nullptr);
                    SysFreeString(bPath);
                    if (outInst) outInst->Release();
                    return SUCCEEDED(hr);
                };

                if (execWithPath(cachedRelPath)) {
                    ok = true;
                } else {
                    cachedRelPath.clear();
                    BSTR lang = SysAllocString(L"WQL");
                    BSTR query = SysAllocString(L"SELECT __RELPATH FROM WmiMonitorBrightnessMethods");
                    IEnumWbemClassObject* enumer = nullptr;
                    if (lang && query && SUCCEEDED(svc->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &enumer)) && enumer) {
                        IWbemClassObject* obj = nullptr;
                        ULONG returned = 0;
                        if (SUCCEEDED(enumer->Next(1500, 1, &obj, &returned)) && returned > 0 && obj) {
                            VARIANT vPath{};
                            VariantInit(&vPath);
                            if (SUCCEEDED(obj->Get(L"__RELPATH", 0, &vPath, nullptr, nullptr)) && vPath.vt == VT_BSTR && vPath.bstrVal) {
                                cachedRelPath = vPath.bstrVal;
                                ok = execWithPath(cachedRelPath);
                            }
                            VariantClear(&vPath);
                            obj->Release();
                        }
                        enumer->Release();
                    }
                    if (query) SysFreeString(query);
                    if (lang) SysFreeString(lang);
                }
                inInst->Release();
            }
            inDef->Release();
        }
        if (cls) cls->Release();
        if (methodName) SysFreeString(methodName);
        if (className) SysFreeString(className);
        svc->Release();
    }
    if (ns) SysFreeString(ns);
    loc->Release();
    return ok;
}

bool SetWindowsPowerMode(PowerModePreset mode) {
    HMODULE powr = GetModuleHandleW(L"powrprof.dll");
    if (!powr) powr = LoadSystemDll(L"powrprof.dll");
    FnPowerSetActiveOverlayScheme fnSetOverlay = powr
        ? reinterpret_cast<FnPowerSetActiveOverlayScheme>(GetProcAddress(powr, "PowerSetActiveOverlayScheme"))
        : nullptr;

    const GUID targetOverlay = (mode == PowerModePreset::Quiet) ? kOverlayBetterBattery
                             : (mode == PowerModePreset::Performance) ? kOverlayMaxPerf
                                                                      : kOverlayBalanced;
    const GUID targetScheme = (mode == PowerModePreset::Quiet) ? kSchemePowerSaver
                            : (mode == PowerModePreset::Performance) ? kSchemeHighPerf
                                                                     : kSchemeBalanced;

    GUID activeScheme{};
    bool isBalancedScheme = true;
    {
        GUID* scheme = nullptr;
        if (PowerGetActiveScheme(nullptr, &scheme) == ERROR_SUCCESS && scheme) {
            activeScheme = *scheme;
            isBalancedScheme = IsEqualGUID(activeScheme, kSchemeBalanced) != FALSE;
            LocalFree(scheme);
        }
    }

    // Standard Windows 11 path (desktop and laptop on Balanced): native overlay scheme without altering the plan.
    if (isBalancedScheme && fnSetOverlay && fnSetOverlay(targetOverlay) == ERROR_SUCCESS) {
        return true;
    }

    // Gentle fallback for custom / classic desktop plans (High Performance, Power Saver, OEM plans):
    // try classic scheme directly first; if unavailable (e.g. Modern Standby), switch to Balanced + overlay.
    if (PowerSetActiveScheme(nullptr, &targetScheme) == ERROR_SUCCESS) {
        if (mode == PowerModePreset::Balanced && fnSetOverlay) {
            fnSetOverlay(kOverlayBalanced);
        }
        return true;
    }
    if (fnSetOverlay) {
        if (!isBalancedScheme) {
            PowerSetActiveScheme(nullptr, &kSchemeBalanced);
        }
        if (fnSetOverlay(targetOverlay) == ERROR_SUCCESS) {
            return true;
        }
    }
    return false;
}

bool ApplyPopupWindowStyle(
    HWND hwnd,
    bool darkMode,
    bool transparencyEnabled,
    bool highContrast,
    BackdropType type,
    ThemeStyle style,
    int /*tintPercent*/,
    bool customBackdropSurface) {
    if (!hwnd) return false;

    const BOOL immersiveDark = darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(
        hwnd,
        DWMWA_USE_IMMERSIVE_DARK_MODE,
        &immersiveDark,
        sizeof(immersiveDark));

    const DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(
        hwnd,
        DWMWA_WINDOW_CORNER_PREFERENCE,
        &corner,
        sizeof(corner));

    const bool wantSolid = !transparencyEnabled || highContrast ||
                           type == BackdropType::Solid || style == ThemeStyle::CleanSolid;

    // Native Windows 11 style uses the stock DWM hairline border; glass and solid stay borderless.
    const COLORREF borderColor = (highContrast || style == ThemeStyle::Win11Hybrid)
        ? DWMWA_COLOR_DEFAULT : DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));

    if (wantSolid) {
        ClearWindowCompositionAccent(hwnd);
        const MARGINS margins{};
        DwmExtendFrameIntoClientArea(hwnd, &margins);
        const int noneBackdrop = 1;
        DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &noneBackdrop, sizeof(noneBackdrop));
        return false;
    }

    // Quiet Glass & Liquid Glass with captured optical backdrop render their own blurred/refracted pixels
    // at full alpha while keeping native DWM rounded corners and drop shadow without double-blur,
    // Microsoft's grey luminosity lift, or the Win11 24H2 WCA-on-WS_THICKFRAME opaque-frame bug.
    if (customBackdropSurface && (style == ThemeStyle::LiquidGlass || style == ThemeStyle::LiquidGlassLite)) {
        ClearWindowCompositionAccent(hwnd);
        const MARGINS margins{};
        DwmExtendFrameIntoClientArea(hwnd, &margins);
        const int noneBackdrop = 1;
        DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &noneBackdrop, sizeof(noneBackdrop));
        return true;
    }

    const MARGINS margins = {-1, -1, -1, -1};

    // Official Windows 11 DWM Acrylic/Mica system backdrop: used for Native Windows 11 style AND as
    // the guaranteed live GPU fallback when screen capture is unavailable (DRM / protected content / hidden desktop).
    ClearWindowCompositionAccent(hwnd);
    const int backdrop = type == BackdropType::Acrylic ? 3 : type == BackdropType::Mica ? 2 : 4;
    if (SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop))) &&
        SUCCEEDED(DwmExtendFrameIntoClientArea(hwnd, &margins))) {
        return true;
    }

    const MARGINS zeroMargins{};
    DwmExtendFrameIntoClientArea(hwnd, &zeroMargins);
    const int noneBackdrop = 1;
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &noneBackdrop, sizeof(noneBackdrop));
    return false;
}

bool ApplyCapsuleGlassBackdrop(
    HWND hwnd,
    bool enabled,
    bool darkMode,
    int tintPercent) {
    if (!hwnd) return false;

    auto setWca = GetSetWindowCompositionAttribute();
    if (!enabled) {
        ClearWindowCompositionAccent(hwnd);
        // Explicitly disable DWM corner rounding, border, and frame extension on layered capsule windows
        // so Windows 11 never paints a dark rounded frame/shadow overhang beside the drawn pill.
        const DWM_WINDOW_CORNER_PREFERENCE noRound = DWMWCP_DONOTROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &noRound, sizeof(noRound));
        const COLORREF noBorder = DWMWA_COLOR_NONE;
        DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &noBorder, sizeof(noBorder));
        const int noneBackdrop = 1;
        DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &noneBackdrop, sizeof(noneBackdrop));
        const MARGINS zeroMargins{};
        DwmExtendFrameIntoClientArea(hwnd, &zeroMargins);
        return false;
    }

    const BOOL immersiveDark = darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &immersiveDark, sizeof(immersiveDark));
    const DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    const COLORREF borderColor = DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));

    // Keep DWMSBT_AUTO (0) instead of DWMSBT_NONE (1) so Windows 11 24H2 does not suppress WCA blur.
    const int autoBackdrop = 0;
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &autoBackdrop, sizeof(autoBackdrop));
    const MARGINS margins = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    if (setWca) {
        const float frac = std::clamp(tintPercent >= 0 ? tintPercent : 26, 0, 100) / 100.0f;
        // True full-range smoked/frosted glass: airy veil at 0% up to deep 92% at 100%, no grey washout.
        const BYTE alpha = static_cast<BYTE>(std::clamp(
            static_cast<int>(std::lround((darkMode ? 14.0f : 38.0f) + frac * (darkMode ? 222.0f : 198.0f))), 1, 240));
        const BYTE r = darkMode ? 14 : 238;
        const BYTE g = darkMode ? 17 : 242;
        const BYTE b = darkMode ? 26 : 250;
        const DWORD abgr = (static_cast<DWORD>(alpha) << 24) |
                           (static_cast<DWORD>(b) << 16) |
                           (static_cast<DWORD>(g) << 8) |
                           static_cast<DWORD>(r);
        AccentPolicy policy{4 /* ACCENT_ENABLE_ACRYLICBLURBEHIND */, 2, abgr, 0};
        WindowCompositionAttribData data{19 /* WCA_ACCENT_POLICY */, &policy, sizeof(policy)};
        if (setWca(hwnd, &data)) {
            return true;
        }
    }

    return ApplyPopupWindowStyle(hwnd, darkMode, true, false, BackdropType::Acrylic, ThemeStyle::Win11Hybrid, tintPercent);
}

} // namespace tamado
