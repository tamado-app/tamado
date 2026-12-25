#include <windows.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "ai/MiniJson.h"
#include "app/AppInfo.h"
#include "app/InstallLogic.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif

namespace {

constexpr int kPayloadResId = 1001;
constexpr int kLocaleRuResId = 1002;
constexpr int kLocaleEnResId = 1003;
constexpr int kIconResId = 101;
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kSetupClass[] = L"Tamado_SetupWindow_D2D";

#ifndef TAMADO_ENABLE_HW_REPORT
#define TAMADO_ENABLE_HW_REPORT 1
#endif

bool IsSetupHwReportAllowed() {
#if !TAMADO_ENABLE_HW_REPORT
    return false;
#else
    auto checkRoot = [](HKEY root) -> bool {
        DWORD val = 0;
        DWORD size = sizeof(val);
        return RegGetValueW(root, tamado::kPolicyRegKey, L"DisableHardwareReports",
                            RRF_RT_REG_DWORD, nullptr, &val, &size) == ERROR_SUCCESS && val != 0;
    };
    return !checkRoot(HKEY_LOCAL_MACHINE) && !checkRoot(HKEY_CURRENT_USER);
#endif
}

struct SetupStrings {
    std::unordered_map<std::string, std::wstring> dict;
    std::wstring localeTag = L"en-US";
    std::wstring decimalSep = L".";

    static std::wstring Utf8ToWide(const std::string& utf8) {
        if (utf8.empty()) return {};
        const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (needed <= 0) return {};
        std::wstring out(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
        return out;
    }

    bool LoadFromResource(HINSTANCE inst, int resId) {
        HRSRC res = FindResourceW(inst, MAKEINTRESOURCEW(resId), RT_RCDATA);
        if (!res) return false;
        const DWORD sz = SizeofResource(inst, res);
        HGLOBAL loaded = LoadResource(inst, res);
        const char* data = loaded ? static_cast<const char*>(LockResource(loaded)) : nullptr;
        if (!data || sz == 0) return false;
        std::string json(data, data + sz);
        if (json.size() >= 3 && static_cast<unsigned char>(json[0]) == 0xEF &&
            static_cast<unsigned char>(json[1]) == 0xBB && static_cast<unsigned char>(json[2]) == 0xBF) {
            json.erase(0, 3);
        }
        tamado::JsonValue root;
        if (!tamado::ParseJson(json, root) || !root.IsObject()) return false;
        for (const auto& [k, v] : root.ObjectItems()) {
            if (v.IsString()) {
                dict[k] = tamado::Utf8ToWide(v.AsString());
            }
        }
        return true;
    }

    void Init(HINSTANCE inst, const std::wstring& requestedLang) {
        dict.clear();
        // Always load EN first as fallback, then overlay RU if selected.
        LoadFromResource(inst, kLocaleEnResId);
        bool useRu = false;
        if (_wcsicmp(requestedLang.c_str(), L"ru") == 0) {
            useRu = true;
        } else if (_wcsicmp(requestedLang.c_str(), L"en") == 0) {
            useRu = false;
        } else {
            useRu = (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN);
        }
        if (useRu) {
            LoadFromResource(inst, kLocaleRuResId);
        }
        localeTag = Get("locale_tag");
        if (localeTag.empty()) localeTag = useRu ? L"ru-RU" : L"en-US";
        decimalSep = Get("decimal_sep");
        if (decimalSep.empty()) decimalSep = useRu ? L"," : L".";
    }

    std::wstring Get(const char* key) const {
        const auto it = dict.find(key);
        if (it != dict.end()) return it->second;
        return Utf8ToWide(key);
    }

    std::wstring Fmt(const char* key, const wchar_t* token, const std::wstring& value) const {
        std::wstring s = Get(key);
        const std::wstring needle = std::wstring(L"{") + token + L"}";
        const size_t pos = s.find(needle);
        if (pos != std::wstring::npos) {
            s.replace(pos, needle.size(), value);
        }
        return s;
    }
};

SetupStrings gStrings;

std::wstring STr(const char* key) {
    return gStrings.Get(key);
}

std::wstring STrFmt(const char* key, const wchar_t* token, const std::wstring& value) {
    return gStrings.Fmt(key, token, value);
}

constexpr UINT WM_SETUP_PROGRESS = WM_APP + 1;
constexpr UINT WM_SETUP_FINISHED = WM_APP + 2;
constexpr UINT_PTR kTimerAnim = 1;

constexpr DWORD kExitWaitMs = 10000;
constexpr uint64_t kMinInstallVisualMs = 920;

template <typename T>
void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

D2D1_COLOR_F Rgba(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

D2D1_COLOR_F LerpColor(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

float EaseOutBack(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    constexpr float c1 = 1.70158f;
    constexpr float c3 = c1 + 1.0f;
    const float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

enum class PreviewStage {
    Configure = 0,
    Installing,
    Done,
    Error
};

struct SetupOptions {
    bool silent = false;
    bool relaunch = false;
    bool noShortcuts = false;
    bool explicitDir = false;
    DWORD waitPid = 0;
    std::wstring installDir;
    std::wstring lang;
    std::wstring screenshotPath;
    PreviewStage screenshotStage = PreviewStage::Configure;
};

std::wstring DefaultInstallDir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L"C:\\Tamado";
    return std::wstring(buf) + L"\\Tamado";
}

std::wstring ReadRegString(const wchar_t* subKey, const wchar_t* name) {
    wchar_t buf[1024]{};
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, subKey, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return buf;
}

bool FileExists(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void ResolveInstallDir(SetupOptions& opts, const tamado::TamadoProcess& updating) {
    tamado::InstallDirCandidates c;
    c.explicitDir = opts.installDir;
    c.runningExe = updating.Path();
    c.registeredDir = ReadRegString(tamado::kUninstallRegKey, L"InstallLocation");
    c.registeredHasExe = !c.registeredDir.empty() && FileExists(c.registeredDir + L"\\Tamado.exe");
    c.defaultDir = DefaultInstallDir();
    opts.installDir = tamado::ChooseInstallDir(c);
}

bool EnsureDirectoryRecursive(const std::wstring& dir) {
    if (dir.empty()) return false;
    const DWORD attrs = GetFileAttributesW(dir.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return true;
    }
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 2) {
        EnsureDirectoryRecursive(dir.substr(0, slash));
    }
    return CreateDirectoryW(dir.c_str(), nullptr) != FALSE || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool CreateStartMenuShortcut(const std::wstring& exePath, const std::wstring& workDir) {
    PWSTR programsDir = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programsDir)) || !programsDir) {
        return false;
    }
    const std::wstring lnkPath = std::wstring(programsDir) + L"\\Tamado.lnk";
    CoTaskMemFree(programsDir);

    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                reinterpret_cast<void**>(&link))) || !link) {
        return false;
    }
    link->SetPath(exePath.c_str());
    link->SetWorkingDirectory(workDir.c_str());
    link->SetDescription(tamado::kAppDescription);
    link->SetIconLocation(exePath.c_str(), 0);

    IPersistFile* file = nullptr;
    bool ok = false;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file))) && file) {
        ok = SUCCEEDED(file->Save(lnkPath.c_str(), TRUE));
        file->Release();
    }
    link->Release();
    return ok;
}

bool AutoStartEntryExists() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"Tamado", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

bool WriteRegString(HKEY root, const wchar_t* subKey, const wchar_t* name, const std::wstring& val) {
    return RegSetKeyValueW(root, subKey, name, REG_SZ, val.c_str(),
                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool WriteRegDword(HKEY root, const wchar_t* subKey, const wchar_t* name, DWORD val) {
    return RegSetKeyValueW(root, subKey, name, REG_DWORD, &val, sizeof(val)) == ERROR_SUCCESS;
}

bool BrowseInstallFolder(HWND owner, const std::wstring& currentDir, std::wstring& outDir) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg))) || !dlg) {
        return false;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    const std::wstring browseTitle = STr("browse.title");
    dlg->SetTitle(browseTitle.c_str());

    IShellItem* initial = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(currentDir.c_str(), nullptr, IID_IShellItem,
                                              reinterpret_cast<void**>(&initial))) && initial) {
        dlg->SetFolder(initial);
        initial->Release();
    }

    bool ok = false;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* result = nullptr;
        if (SUCCEEDED(dlg->GetResult(&result)) && result) {
            PWSTR path = nullptr;
            if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                outDir = path;
                if (!outDir.empty()) {
                    while (!outDir.empty() && (outDir.back() == L'\\' || outDir.back() == L'/')) outDir.pop_back();
                    const std::wstring suffix = L"\\Tamado";
                    if (outDir.size() < suffix.size() ||
                        _wcsicmp(outDir.c_str() + outDir.size() - suffix.size(), suffix.c_str()) != 0) {
                        outDir += suffix;
                    }
                    ok = true;
                }
                CoTaskMemFree(path);
            }
            result->Release();
        }
    }
    dlg->Release();
    return ok;
}

bool PerformInstall(
    HINSTANCE instance,
    const std::wstring& targetDir,
    bool createShortcut,
    tamado::AutoStartChange autoStart,
    bool registerUninstall,
    bool launchAfter,
    bool hwReportOptIn,
    const tamado::TamadoProcess& updating,
    bool leaveOtherCopies,
    std::wstring& outError,
    const std::function<void(float, const wchar_t*)>& onStep = nullptr) {
    outError.clear();
    const std::wstring stepClosing = STr("step.closing");
    if (onStep) onStep(0.18f, stepClosing.c_str());
    updating.WaitOrTerminate(kExitWaitMs);
    {
        const tamado::TamadoProcess running = tamado::TamadoProcess::FromControllerWindow();
        const bool other = leaveOtherCopies && !tamado::SamePath(tamado::DirOf(running.Path()), targetDir);
        if (running && !other) {
            running.RequestClose();
            running.WaitOrTerminate(kExitWaitMs);
        }
    }

    const std::wstring stepCopying = STr("step.copying");
    if (onStep) onStep(0.42f, stepCopying.c_str());
    if (!EnsureDirectoryRecursive(targetDir)) {
        outError = STr("error.mkdir");
        return false;
    }

    HRSRC res = FindResourceW(instance, MAKEINTRESOURCEW(kPayloadResId), RT_RCDATA);
    if (!res) {
        outError = STr("error.no_payload");
        return false;
    }
    const DWORD payloadSize = SizeofResource(instance, res);
    HGLOBAL loaded = LoadResource(instance, res);
    const void* payloadData = loaded ? LockResource(loaded) : nullptr;
    if (!payloadData || payloadSize == 0) {
        outError = STr("error.read_payload");
        return false;
    }

    const std::wstring destExe = targetDir + L"\\Tamado.exe";
    const std::wstring tmpExe = destExe + L".new";

    HANDLE file = CreateFileW(tmpExe.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        outError = STr("error.no_write");
        return false;
    }
    DWORD written = 0;
    const bool wroteOk = WriteFile(file, payloadData, payloadSize, &written, nullptr) != FALSE &&
                         written == payloadSize;
    CloseHandle(file);
    if (!wroteOk) {
        DeleteFileW(tmpExe.c_str());
        outError = STr("error.write_failed");
        return false;
    }

    if (!tamado::ReplaceExe(tmpExe, destExe)) {
        DeleteFileW(tmpExe.c_str());
        outError = STr("error.in_use");
        return false;
    }

    const std::wstring stepShortcuts = STr("step.shortcuts");
    if (onStep) onStep(0.84f, stepShortcuts.c_str());
    if (createShortcut) {
        CreateStartMenuShortcut(destExe, targetDir);
    }
    if (autoStart == tamado::AutoStartChange::Write) {
        const std::wstring cmd = L"\"" + destExe + L"\"";
        WriteRegString(HKEY_CURRENT_USER, kRunKey, L"Tamado", cmd);
    } else if (autoStart == tamado::AutoStartChange::Remove) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"Tamado");
    }
    if (registerUninstall) {
        const std::wstring uninstallCmd = L"\"" + destExe + L"\" --uninstall";
        const std::wstring iconSpec = destExe + L",0";
        const DWORD sizeKb = std::max<DWORD>(1, (payloadSize + 1023) / 1024);
        WriteRegString(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"DisplayName", tamado::kAppName);
        WriteRegString(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"DisplayVersion", tamado::kAppVersion);
        WriteRegString(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"Publisher", L"Tamado");
        WriteRegString(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"URLInfoAbout", tamado::kGitHubUrl);
        WriteRegString(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"InstallLocation", targetDir);
        WriteRegString(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"DisplayIcon", iconSpec);
        WriteRegString(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"UninstallString", uninstallCmd);
        WriteRegDword(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"EstimatedSize", sizeKb);
        WriteRegDword(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"NoModify", 1);
        WriteRegDword(HKEY_CURRENT_USER, tamado::kUninstallRegKey, L"NoRepair", 1);
    }

    if (hwReportOptIn && IsSetupHwReportAllowed()) {
        const std::wstring dataDir = DefaultInstallDir();
        if (EnsureDirectoryRecursive(dataDir)) {
            const std::wstring marker = dataDir + L"\\install_hw_optin.flag";
            HANDLE mf = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (mf != INVALID_HANDLE_VALUE) CloseHandle(mf);
        }
    }

    if (launchAfter) {
        ShellExecuteW(nullptr, L"open", destExe.c_str(), nullptr, targetDir.c_str(), SW_SHOWNORMAL);
    }
    const std::wstring stepFinishing = STr("step.finishing");
    if (onStep) onStep(1.0f, stepFinishing.c_str());
    return true;
}

bool SavePbgraToPng(const uint8_t* pbgra, int w, int h, const std::wstring& path) {
    if (!pbgra || w <= 0 || h <= 0 || path.empty()) return false;
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    bool ok = false;
    IWICStream* stream = nullptr;
    if (SUCCEEDED(wic->CreateStream(&stream)) && stream) {
        if (SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) {
            IWICBitmapEncoder* enc = nullptr;
            if (SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && enc) {
                if (SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache))) {
                    IWICBitmapFrameEncode* frame = nullptr;
                    if (SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && frame) {
                        if (SUCCEEDED(frame->Initialize(nullptr)) &&
                            SUCCEEDED(frame->SetSize(static_cast<UINT>(w), static_cast<UINT>(h)))) {
                            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
                            if (SUCCEEDED(frame->SetPixelFormat(&fmt))) {
                                std::vector<uint8_t> opaque(static_cast<size_t>(w) * h * 4);
                                std::memcpy(opaque.data(), pbgra, opaque.size());
                                for (size_t i = 3; i < opaque.size(); i += 4) opaque[i] = 255;
                                ok = SUCCEEDED(frame->WritePixels(static_cast<UINT>(h), static_cast<UINT>(w * 4),
                                                                  static_cast<UINT>(opaque.size()), opaque.data())) &&
                                     SUCCEEDED(frame->Commit()) &&
                                     SUCCEEDED(enc->Commit());
                            }
                        }
                        frame->Release();
                    }
                }
                enc->Release();
            }
        }
        stream->Release();
    }
    wic->Release();
    return ok;
}

bool DecodeIconToPbgra(HICON icon, std::vector<uint8_t>& out, int& outW, int& outH) {
    out.clear();
    outW = outH = 0;
    if (!icon) return false;
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    bool ok = false;
    IWICBitmap* bmp = nullptr;
    if (SUCCEEDED(wic->CreateBitmapFromHICON(icon, &bmp)) && bmp) {
        IWICFormatConverter* conv = nullptr;
        if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
            if (SUCCEEDED(conv->Initialize(bmp, GUID_WICPixelFormat32bppPBGRA,
                                           WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                UINT w = 0, h = 0;
                if (SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0) {
                    out.resize(static_cast<size_t>(w) * h * 4);
                    if (SUCCEEDED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(out.size()), out.data()))) {
                        outW = static_cast<int>(w);
                        outH = static_cast<int>(h);
                        ok = true;
                    }
                }
            }
            conv->Release();
        }
        bmp->Release();
    }
    wic->Release();
    return ok;
}

class SetupWindow {
public:
    SetupWindow(HINSTANCE inst, const SetupOptions& opts)
        : instance_(inst), opts_(opts) {
        updatingExisting_ = FileExists(opts_.installDir + L"\\Tamado.exe");
        createShortcut_ = !opts_.noShortcuts;
        enableAutostart_ = updatingExisting_ ? AutoStartEntryExists() : !opts_.noShortcuts;
        showHwReportOption_ = IsSetupHwReportAllowed();
        enableHwReport_ = false; // Strictly unchecked by default (decision 2B)
    }

    ~SetupWindow() {
        JoinWorker();
        ReleaseGraphics();
        if (appIconBig_) DestroyIcon(appIconBig_);
    }

    int Run() {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = instance_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(kIconResId));
        wc.hIconSm = static_cast<HICON>(LoadImageW(
            instance_, MAKEINTRESOURCEW(kIconResId), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR | LR_SHARED));
        wc.lpfnWndProc = &SetupWindow::WndProc;
        wc.lpszClassName = kSetupClass;
        RegisterClassExW(&wc);

        dpi_ = GetDpiForSystem();
        if (dpi_ == 0) dpi_ = 96;

        const int cw = Px(static_cast<float>(kClientWidthDip));
        const int ch = Px(static_cast<float>(showHwReportOption_ ? kClientHeightWithHwDip : kClientHeightDip));
        RECT rc{0, 0, cw, ch};
        constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        AdjustWindowRectExForDpi(&rc, style, FALSE, 0, dpi_);
        const int winW = rc.right - rc.left;
        const int winH = rc.bottom - rc.top;
        const int sx = GetSystemMetrics(SM_CXSCREEN);
        const int sy = GetSystemMetrics(SM_CYSCREEN);

        const std::wstring winTitle = STr("window.title");
        hwnd_ = CreateWindowExW(
            0, kSetupClass, winTitle.c_str(), style,
            (sx - winW) / 2, (sy - winH) / 2, winW, winH,
            nullptr, nullptr, instance_, this);
        if (!hwnd_) return 1;

        if (!opts_.screenshotPath.empty()) {
            ApplyPreviewStage(opts_.screenshotStage);
            ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
            UpdateWindow(hwnd_);
            RenderFrame(nullptr);
            const bool ok = SavePbgraToPng(pixels_, surfW_, surfH_, opts_.screenshotPath);
            DestroyWindow(hwnd_);
            return ok ? 0 : 1;
        }

        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        JoinWorker();
        return exitCode_;
    }

private:
    static constexpr int kClientWidthDip = 520;
    static constexpr int kClientHeightDip = 408;
    static constexpr int kClientHeightWithHwDip = 474;

    enum class Stage {
        Configure,
        Installing,
        Done,
        Error
    };

    enum class HitId {
        None,
        Browse,
        CheckShortcut,
        CheckAutostart,
        CheckHwReport,
        PrimaryBtn,
        SecondaryBtn
    };

    struct HitTarget {
        D2D1_RECT_F rect{};
        HitId id = HitId::None;
        bool enabled = true;
    };

    float S() const { return static_cast<float>(dpi_) / 96.0f; }
    int Px(float dip) const { return static_cast<int>(std::lround(dip * S())); }
    float Pf(float dip) const { return dip * S(); }

    void ApplyPreviewStage(PreviewStage ps) {
        switch (ps) {
        case PreviewStage::Configure:
            stage_ = Stage::Configure;
            break;
        case PreviewStage::Installing:
            stage_ = Stage::Installing;
            visualProgress_ = 0.64f;
            targetProgress_ = 0.64f;
            stepText_ = STr("step.copying");
            shimmerPhase_ = 0.42f;
            stageEnterMs_ = 0;
            break;
        case PreviewStage::Done:
            stage_ = Stage::Done;
            doneAnimMs_ = 1; // far in the past -> fully settled checkmark
            break;
        case PreviewStage::Error:
            stage_ = Stage::Error;
            errorText_ = STr("error.in_use");
            break;
        }
    }

    bool EnsureGraphics(int w, int h) {
        if (w <= 0 || h <= 0) return false;
        if (!d2dFactory_) {
            if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory_))) return false;
        }
        if (!dwriteFactory_) {
            if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                           reinterpret_cast<IUnknown**>(&dwriteFactory_)))) {
                return false;
            }
            ResolveFontFamily();
        }
        if (!target_) {
            const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                96.0f, 96.0f);
            if (FAILED(d2dFactory_->CreateDCRenderTarget(&props, &target_)) || !target_) return false;
            target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            IDWriteRenderingParams* params = nullptr;
            if (SUCCEEDED(dwriteFactory_->CreateCustomRenderingParams(
                    1.8f, 0.55f, 0.0f, DWRITE_PIXEL_GEOMETRY_FLAT,
                    DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, &params)) && params) {
                target_->SetTextRenderingParams(params);
                params->Release();
            }
        }
        if (!iconBitmap_ && !iconPixels_.empty() && iconW_ > 0 && iconH_ > 0) {
            const auto bProps = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            target_->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(iconW_), static_cast<UINT32>(iconH_)),
                                  iconPixels_.data(), static_cast<UINT32>(iconW_ * 4), bProps, &iconBitmap_);
        }
        if (w == surfW_ && h == surfH_ && memDc_ && dib_) return true;

        if (memDc_ && oldBmp_) {
            SelectObject(memDc_, oldBmp_);
            oldBmp_ = nullptr;
        }
        if (dib_) {
            DeleteObject(dib_);
            dib_ = nullptr;
        }
        if (memDc_) {
            DeleteDC(memDc_);
            memDc_ = nullptr;
        }
        pixels_ = nullptr;
        surfW_ = surfH_ = 0;

        HDC screenDc = GetDC(nullptr);
        memDc_ = CreateCompatibleDC(screenDc);
        ReleaseDC(nullptr, screenDc);
        if (!memDc_) return false;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        dib_ = CreateDIBSection(memDc_, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib_ || !bits) return false;
        oldBmp_ = static_cast<HBITMAP>(SelectObject(memDc_, dib_));
        pixels_ = static_cast<uint8_t*>(bits);
        surfW_ = w;
        surfH_ = h;
        return true;
    }

    void ReleaseGraphics() {
        SafeRelease(iconBitmap_);
        SafeRelease(target_);
        SafeRelease(dwriteFactory_);
        SafeRelease(d2dFactory_);
        if (memDc_ && oldBmp_) {
            SelectObject(memDc_, oldBmp_);
            oldBmp_ = nullptr;
        }
        if (dib_) {
            DeleteObject(dib_);
            dib_ = nullptr;
        }
        if (memDc_) {
            DeleteDC(memDc_);
            memDc_ = nullptr;
        }
        pixels_ = nullptr;
        surfW_ = surfH_ = 0;
    }

    void ResolveFontFamily() {
        fontFamily_ = L"Segoe UI";
        if (!dwriteFactory_) return;
        IDWriteFontCollection* sys = nullptr;
        if (FAILED(dwriteFactory_->GetSystemFontCollection(&sys, FALSE)) || !sys) return;
        UINT32 idx = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(sys->FindFamilyName(L"Segoe UI Variable Text", &idx, &exists)) && exists) {
            fontFamily_ = L"Segoe UI Variable Text";
        } else if (SUCCEEDED(sys->FindFamilyName(L"Segoe UI Variable", &idx, &exists)) && exists) {
            fontFamily_ = L"Segoe UI Variable";
        }
        sys->Release();
    }

    void LoadAppIcon() {
        if (appIconBig_) DestroyIcon(appIconBig_);
        const int sz = std::max(64, Px(64));
        appIconBig_ = static_cast<HICON>(LoadImageW(
            instance_, MAKEINTRESOURCEW(kIconResId), IMAGE_ICON, sz, sz, LR_DEFAULTCOLOR));
        DecodeIconToPbgra(appIconBig_, iconPixels_, iconW_, iconH_);
        SafeRelease(iconBitmap_);
    }

    void FillRR(D2D1_RECT_F r, float radDip, D2D1_COLOR_F fill,
                D2D1_COLOR_F stroke = Rgba(0, 0, 0, 0), float strokeDip = 1.0f) {
        const float rad = Pf(radDip);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, rad, rad);
        if (fill.a > 0.001f) {
            ID2D1SolidColorBrush* br = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(fill, &br)) && br) {
                target_->FillRoundedRectangle(rr, br);
                br->Release();
            }
        }
        if (stroke.a > 0.001f) {
            ID2D1SolidColorBrush* br = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(stroke, &br)) && br) {
                const float sw = std::max(1.0f, Pf(strokeDip));
                const D2D1_ROUNDED_RECT ir = D2D1::RoundedRect(
                    D2D1::RectF(r.left + sw * 0.5f, r.top + sw * 0.5f, r.right - sw * 0.5f, r.bottom - sw * 0.5f),
                    std::max(0.0f, rad - sw * 0.5f), std::max(0.0f, rad - sw * 0.5f));
                target_->DrawRoundedRectangle(ir, br, sw);
                br->Release();
            }
        }
    }

    void DrawCard(D2D1_RECT_F r, float radDip = 11.0f) {
        // Soft multi-pass elevation shadow matching Tamado Light Settings.
        for (int pass = 0; pass < 3; ++pass) {
            const float spread = Pf(static_cast<float>(3 - pass) * 1.6f);
            const float dy = Pf(static_cast<float>(3 - pass) * 1.1f);
            const float alpha = (pass == 0) ? 0.018f : (pass == 1 ? 0.026f : 0.036f);
            const D2D1_RECT_F sr = D2D1::RectF(r.left - spread * 0.4f, r.top + dy * 0.4f,
                                               r.right + spread * 0.4f, r.bottom + dy + spread * 0.5f);
            FillRR(sr, radDip + 1.5f, Rgba(15, 23, 42, alpha));
        }
        FillRR(r, radDip, Rgba(255, 255, 255, 1.0f), Rgba(15, 23, 42, 0.085f), 1.0f);
    }

    void DrawTextEx(const std::wstring& text, D2D1_RECT_F r, float sizeDip,
                    DWRITE_FONT_WEIGHT weight, D2D1_COLOR_F col,
                    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                    bool wrap = false, bool ellipsis = true) {
        if (text.empty() || !dwriteFactory_ || !target_) return;
        const float optScale = (fontFamily_.find(L"Variable") != std::wstring::npos) ? 1.04f : 1.0f;
        IDWriteTextFormat* fmt = nullptr;
        if (FAILED(dwriteFactory_->CreateTextFormat(
                fontFamily_.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, Pf(sizeDip * optScale), gStrings.localeTag.c_str(), &fmt)) || !fmt) {
            return;
        }
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(valign);
        fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (ellipsis && !wrap) {
            IDWriteInlineObject* trimSign = nullptr;
            if (SUCCEEDED(dwriteFactory_->CreateEllipsisTrimmingSign(fmt, &trimSign)) && trimSign) {
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, trimSign);
                trimSign->Release();
            }
        }
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(target_->CreateSolidColorBrush(col, &br)) && br) {
            target_->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), fmt, r, br,
                               D2D1_DRAW_TEXT_OPTIONS_CLIP);
            br->Release();
        }
        fmt->Release();
    }

    float MeasureTextW(const std::wstring& text, float sizeDip, DWRITE_FONT_WEIGHT weight) {
        if (text.empty() || !dwriteFactory_) return 0.0f;
        const float optScale = (fontFamily_.find(L"Variable") != std::wstring::npos) ? 1.04f : 1.0f;
        IDWriteTextFormat* fmt = nullptr;
        if (FAILED(dwriteFactory_->CreateTextFormat(
                fontFamily_.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, Pf(sizeDip * optScale), gStrings.localeTag.c_str(), &fmt)) || !fmt) {
            return 0.0f;
        }
        IDWriteTextLayout* lay = nullptr;
        float w = 0.0f;
        if (SUCCEEDED(dwriteFactory_->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()), fmt, 4096.0f, 128.0f, &lay)) && lay) {
            DWRITE_TEXT_METRICS m{};
            if (SUCCEEDED(lay->GetMetrics(&m))) w = m.widthIncludingTrailingWhitespace;
            lay->Release();
        }
        fmt->Release();
        return w;
    }

    void DrawButton(D2D1_RECT_F r, HitId id, const std::wstring& label, bool primary, bool enabled = true) {
        targets_.push_back({r, id, enabled});
        const bool hot = enabled && hovered_ == id;
        const bool down = enabled && pressed_ == id;

        if (primary) {
            const D2D1_COLOR_F bg = !enabled ? Rgba(148, 178, 238, 1.0f)
                                  : down     ? Rgba(30, 64, 175, 1.0f)
                                  : hot      ? Rgba(29, 78, 216, 1.0f)
                                             : Rgba(37, 99, 235, 1.0f);
            if (enabled && !down) {
                FillRR(D2D1::RectF(r.left, r.top + Pf(2.0f), r.right, r.bottom + Pf(3.0f)),
                       8.0f, Rgba(37, 99, 235, hot ? 0.22f : 0.16f));
            }
            FillRR(r, 8.0f, bg);
            // Subtle top inner light rim for modern tactile depth.
            if (enabled) {
                FillRR(D2D1::RectF(r.left + 1.0f, r.top + 1.0f, r.right - 1.0f, r.bottom - 1.0f),
                       7.0f, Rgba(0, 0, 0, 0), Rgba(255, 255, 255, 0.22f), 1.0f);
            }
            DrawTextEx(label, r, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, Rgba(255, 255, 255, 1.0f),
                       DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            const D2D1_COLOR_F bg = !enabled ? Rgba(248, 250, 252, 0.7f)
                                  : down     ? Rgba(234, 240, 249, 1.0f)
                                  : hot      ? Rgba(247, 249, 253, 1.0f)
                                             : Rgba(255, 255, 255, 1.0f);
            const D2D1_COLOR_F brd = hot ? Rgba(15, 23, 42, 0.20f) : Rgba(15, 23, 42, 0.12f);
            FillRR(r, 8.0f, bg, brd, 1.0f);
            DrawTextEx(label, r, 13.0f, DWRITE_FONT_WEIGHT_MEDIUM,
                       enabled ? Rgba(20, 25, 38, 1.0f) : Rgba(148, 163, 184, 1.0f),
                       DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    void DrawCheckboxRow(D2D1_RECT_F rowR, HitId id, bool checked, const std::wstring& title,
                         const std::wstring& subtitle, bool enabled = true) {
        targets_.push_back({rowR, id, enabled});
        const bool hot = enabled && hovered_ == id;
        const bool down = enabled && pressed_ == id;
        if (down) {
            FillRR(rowR, 8.0f, Rgba(37, 99, 235, 0.08f));
        } else if (hot) {
            FillRR(rowR, 8.0f, Rgba(15, 23, 42, 0.042f));
        }

        const float boxSz = Pf(18.0f);
        const float bx = rowR.left + Pf(8.0f);
        const float by = subtitle.empty() ? ((rowR.top + rowR.bottom - boxSz) * 0.5f) : (rowR.top + Pf(6.0f));
        const D2D1_RECT_F boxR = D2D1::RectF(bx, by, bx + boxSz, by + boxSz);

        if (checked) {
            FillRR(boxR, 5.5f, enabled ? Rgba(37, 99, 235, 1.0f) : Rgba(148, 178, 238, 1.0f));
            ID2D1SolidColorBrush* br = nullptr;
            ID2D1StrokeStyle* st = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(255, 255, 255, 1.0f), &br)) && br) {
                d2dFactory_->CreateStrokeStyle(
                    D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                    nullptr, 0, &st);
                const float sw = std::max(1.6f, Pf(2.0f));
                const D2D1_POINT_2F p0{bx + boxSz * 0.24f, by + boxSz * 0.52f};
                const D2D1_POINT_2F p1{bx + boxSz * 0.43f, by + boxSz * 0.71f};
                const D2D1_POINT_2F p2{bx + boxSz * 0.77f, by + boxSz * 0.31f};
                target_->DrawLine(p0, p1, br, sw, st);
                target_->DrawLine(p1, p2, br, sw, st);
                SafeRelease(st);
                br->Release();
            }
        } else {
            FillRR(boxR, 5.5f, Rgba(255, 255, 255, 1.0f),
                   hot ? Rgba(37, 99, 235, 0.65f) : Rgba(15, 23, 42, 0.24f), 1.25f);
        }

        const float tx = bx + boxSz + Pf(11.0f);
        const float tr = rowR.right - Pf(8.0f);
        if (subtitle.empty()) {
            DrawTextEx(title, D2D1::RectF(tx, rowR.top, tr, rowR.bottom), 13.0f,
                       DWRITE_FONT_WEIGHT_NORMAL,
                       enabled ? Rgba(20, 25, 38, 1.0f) : Rgba(148, 163, 184, 1.0f));
        } else {
            const float titleBot = rowR.top + Pf(24.0f);
            DrawTextEx(title, D2D1::RectF(tx, rowR.top + Pf(4.0f), tr, titleBot), 13.0f,
                       DWRITE_FONT_WEIGHT_MEDIUM,
                       enabled ? Rgba(20, 25, 38, 1.0f) : Rgba(148, 163, 184, 1.0f));
            DrawTextEx(subtitle, D2D1::RectF(tx, titleBot + Pf(1.0f), tr, rowR.bottom - Pf(4.0f)), 11.0f,
                       DWRITE_FONT_WEIGHT_NORMAL, Rgba(100, 112, 132, 1.0f),
                       DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true, false);
        }
    }

    void DrawAnimatedCheckmark(float cx, float cy, float tElapsedSec) {
        // 0.0 .. 0.65 s: ripple wave + emerald circle spring-in + stroke-drawn white checkmark.
        const float waveT = std::clamp(tElapsedSec / 0.62f, 0.0f, 1.0f);
        const float circleT = std::clamp(tElapsedSec / 0.34f, 0.0f, 1.0f);
        const float checkT = std::clamp((tElapsedSec - 0.16f) / 0.38f, 0.0f, 1.0f);

        const float baseR = Pf(30.0f);

        // Soft expanding wave ring
        if (waveT > 0.01f && waveT < 0.99f) {
            const float eased = EaseOutCubic(waveT);
            const float ringR = baseR + Pf(20.0f) * eased;
            const float alpha = 0.36f * (1.0f - eased);
            ID2D1SolidColorBrush* br = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(22, 163, 74, alpha), &br)) && br) {
                target_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringR, ringR), br,
                                     std::max(1.5f, Pf(2.4f * (1.0f - 0.5f * eased))));
                br->Release();
            }
        }

        // Permanent soft emerald halo behind the badge
        {
            ID2D1SolidColorBrush* br = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(22, 163, 74, 0.11f), &br)) && br) {
                const float haloR = baseR + Pf(8.0f) * EaseOutCubic(circleT);
                target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), haloR, haloR), br);
                br->Release();
            }
        }

        // Solid emerald disc with subtle spring pop
        const float discScale = (tElapsedSec >= 0.65f) ? 1.0f : (0.72f + 0.28f * EaseOutBack(circleT));
        const float discR = baseR * discScale;
        {
            ID2D1SolidColorBrush* br = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(22, 163, 74, 1.0f), &br)) && br) {
                target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), discR, discR), br);
                br->Release();
            }
        }

        // White checkmark smoothly drawn along its two segments
        if (checkT > 0.01f) {
            const float e = EaseOutCubic(checkT);
            const D2D1_POINT_2F p0{cx - discR * 0.36f, cy + discR * 0.02f};
            const D2D1_POINT_2F p1{cx - discR * 0.10f, cy + discR * 0.28f};
            const D2D1_POINT_2F p2{cx + discR * 0.38f, cy - discR * 0.24f};

            ID2D1SolidColorBrush* br = nullptr;
            ID2D1StrokeStyle* st = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(255, 255, 255, 1.0f), &br)) && br) {
                d2dFactory_->CreateStrokeStyle(
                    D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                    nullptr, 0, &st);
                const float sw = std::max(2.6f, Pf(3.4f));
                constexpr float split = 0.38f;
                if (e <= split) {
                    const float f = e / split;
                    const D2D1_POINT_2F q{p0.x + (p1.x - p0.x) * f, p0.y + (p1.y - p0.y) * f};
                    target_->DrawLine(p0, q, br, sw, st);
                } else {
                    const float f = (e - split) / (1.0f - split);
                    const D2D1_POINT_2F q{p1.x + (p2.x - p1.x) * f, p1.y + (p2.y - p1.y) * f};
                    target_->DrawLine(p0, p1, br, sw, st);
                    target_->DrawLine(p1, q, br, sw, st);
                }
                SafeRelease(st);
                br->Release();
            }
        }
    }

    std::wstring PayloadSizeHint() const {
        if (updatingExisting_) {
            return STr("hint.updating");
        }
        std::wstring hint = STr("hint.size_default");
        if (HRSRC payRes = FindResourceW(instance_, MAKEINTRESOURCEW(kPayloadResId), RT_RCDATA)) {
            const DWORD sz = SizeofResource(instance_, payRes);
            if (sz > 0) {
                const int tenths = static_cast<int>((static_cast<double>(sz) / (1024.0 * 1024.0)) * 10.0 + 0.5);
                const std::wstring sizeStr =
                    std::to_wstring(tenths / 10) + gStrings.decimalSep + std::to_wstring(tenths % 10);
                hint = STrFmt("hint.size", L"size", sizeStr);
            }
        }
        return hint;
    }

    void RenderConfigureStage(float w, float h, float footerTop) {
        const float padX = Pf(24.0f);

        // Header: crisp icon + "Tamado" + version pill + subtitle
        if (iconBitmap_) {
            const float icSz = Pf(48.0f);
            target_->DrawBitmap(iconBitmap_, D2D1::RectF(padX, Pf(22.0f), padX + icSz, Pf(22.0f) + icSz),
                                1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        const float titleX = padX + Pf(62.0f);
        const std::wstring appTitle = L"Tamado";
        const float titleW = MeasureTextW(appTitle, 22.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        DrawTextEx(appTitle, D2D1::RectF(titleX, Pf(19.0f), titleX + titleW + Pf(8.0f), Pf(49.0f)),
                   22.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, Rgba(20, 25, 38, 1.0f));

        const std::wstring verStr = std::wstring(L"v") + tamado::kAppVersion;
        const float pillW = std::max(Pf(50.0f), MeasureTextW(verStr, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + Pf(18.0f));
        const float pillX = titleX + titleW + Pf(10.0f);
        const D2D1_RECT_F pillR = D2D1::RectF(pillX, Pf(24.0f), pillX + pillW, Pf(45.0f));
        FillRR(pillR, 10.5f, Rgba(224, 236, 255, 1.0f), Rgba(37, 99, 235, 0.16f), 1.0f);
        DrawTextEx(verStr, pillR, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, Rgba(29, 78, 216, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        DrawTextEx(STr("header.subtitle"),
                   D2D1::RectF(titleX, Pf(49.0f), w - padX, Pf(70.0f)),
                   12.5f, DWRITE_FONT_WEIGHT_NORMAL, Rgba(92, 102, 120, 1.0f));

        // Card 1: Install folder
        const D2D1_RECT_F card1 = D2D1::RectF(padX, Pf(90.0f), w - padX, Pf(194.0f));
        DrawCard(card1);
        const float c1L = card1.left + Pf(16.0f);
        const float c1R = card1.right - Pf(16.0f);
        DrawTextEx(STr("card.folder"), D2D1::RectF(c1L, card1.top + Pf(12.0f), c1R, card1.top + Pf(28.0f)),
                   10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, Rgba(100, 116, 139, 1.0f));

        const float browseW = Pf(88.0f);
        const float wellH = Pf(34.0f);
        const float wellY = card1.top + Pf(34.0f);
        const D2D1_RECT_F wellR = D2D1::RectF(c1L, wellY, c1R - browseW - Pf(8.0f), wellY + wellH);
        FillRR(wellR, 8.0f, Rgba(244, 246, 250, 1.0f), Rgba(15, 23, 42, 0.10f), 1.0f);
        DrawTextEx(opts_.installDir,
                   D2D1::RectF(wellR.left + Pf(10.0f), wellR.top, wellR.right - Pf(10.0f), wellR.bottom),
                   12.5f, DWRITE_FONT_WEIGHT_NORMAL, Rgba(20, 25, 38, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);

        DrawButton(D2D1::RectF(c1R - browseW, wellY, c1R, wellY + wellH), HitId::Browse, STr("btn.browse"), false, true);

        DrawTextEx(PayloadSizeHint(),
                   D2D1::RectF(c1L, wellY + wellH + Pf(8.0f), c1R, card1.bottom - Pf(8.0f)),
                   11.2f, DWRITE_FONT_WEIGHT_NORMAL, Rgba(100, 112, 132, 1.0f));

        // Card 2: Install options
        const float card2Bottom = showHwReportOption_ ? Pf(388.0f) : Pf(322.0f);
        const D2D1_RECT_F card2 = D2D1::RectF(padX, Pf(206.0f), w - padX, card2Bottom);
        DrawCard(card2);
        DrawTextEx(STr("card.options"), D2D1::RectF(c1L, card2.top + Pf(12.0f), c1R, card2.top + Pf(28.0f)),
                   10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, Rgba(100, 116, 139, 1.0f));

        const float rowY1 = card2.top + Pf(34.0f);
        const float rowH = Pf(38.0f);
        DrawCheckboxRow(D2D1::RectF(c1L - Pf(8.0f), rowY1, c1R + Pf(8.0f), rowY1 + rowH),
                        HitId::CheckShortcut, createShortcut_,
                        STr("opt.shortcut"), L"", !opts_.noShortcuts);
        DrawCheckboxRow(D2D1::RectF(c1L - Pf(8.0f), rowY1 + rowH, c1R + Pf(8.0f), rowY1 + rowH * 2.0f),
                        HitId::CheckAutostart, enableAutostart_,
                        STr("opt.autostart"), L"", !opts_.noShortcuts);
        if (showHwReportOption_) {
            const float hwTop = rowY1 + rowH * 2.0f + Pf(4.0f);
            DrawCheckboxRow(D2D1::RectF(c1L - Pf(8.0f), hwTop, c1R + Pf(8.0f), hwTop + Pf(58.0f)),
                            HitId::CheckHwReport, enableHwReport_,
                            STr("opt.hw_report"), STr("opt.hw_report_sub"), true);
        }

        // Footer
        const float btnH = Pf(36.0f);
        const float btnY = footerTop + (h - footerTop - btnH) * 0.5f;
        const float cancelW = Pf(96.0f);
        const float installW = Pf(132.0f);
        const D2D1_RECT_F cancelR = D2D1::RectF(w - padX - cancelW, btnY, w - padX, btnY + btnH);
        const D2D1_RECT_F installR = D2D1::RectF(cancelR.left - Pf(10.0f) - installW, btnY,
                                                 cancelR.left - Pf(10.0f), btnY + btnH);

        DrawTextEx(updatingExisting_ ? STr("footer.found_existing") : STr("footer.ready"),
                   D2D1::RectF(padX, footerTop, installR.left - Pf(12.0f), h),
                   11.8f, DWRITE_FONT_WEIGHT_NORMAL, Rgba(100, 112, 132, 1.0f));

        DrawButton(installR, HitId::PrimaryBtn, updatingExisting_ ? STr("btn.update") : STr("btn.install"), true, true);
        DrawButton(cancelR, HitId::SecondaryBtn, STr("btn.cancel"), false, true);
    }

    void RenderInstallingStage(float w, float h, float footerTop) {
        const float padX = Pf(24.0f);
        const D2D1_RECT_F card = D2D1::RectF(padX, Pf(32.0f), w - padX, footerTop - Pf(24.0f));
        DrawCard(card, 14.0f);

        const float cx = (card.left + card.right) * 0.5f;
        // Soft ambient halo behind icon
        {
            ID2D1SolidColorBrush* br = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(37, 99, 235, 0.08f), &br)) && br) {
                target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, card.top + Pf(74.0f)), Pf(40.0f), Pf(40.0f)), br);
                br->Release();
            }
        }
        if (iconBitmap_) {
            const float icSz = Pf(56.0f);
            target_->DrawBitmap(iconBitmap_,
                                D2D1::RectF(cx - icSz * 0.5f, card.top + Pf(46.0f),
                                            cx + icSz * 0.5f, card.top + Pf(46.0f) + icSz),
                                1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }

        DrawTextEx(updatingExisting_ ? STr("installing.title_update") : STr("installing.title_install"),
                   D2D1::RectF(card.left + Pf(24.0f), card.top + Pf(118.0f),
                               card.right - Pf(24.0f), card.top + Pf(148.0f)),
                   19.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, Rgba(20, 25, 38, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER);

        std::wstring stepCopy;
        {
            std::lock_guard<std::mutex> lk(workerMutex_);
            stepCopy = stepText_;
        }
        DrawTextEx(stepCopy.empty() ? STr("step.preparing") : stepCopy,
                   D2D1::RectF(card.left + Pf(24.0f), card.top + Pf(150.0f),
                               card.right - Pf(24.0f), card.top + Pf(172.0f)),
                   12.8f, DWRITE_FONT_WEIGHT_NORMAL, Rgba(92, 102, 120, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER);

        // Animated progress bar with travelling specular shimmer
        const float barPad = Pf(44.0f);
        const float barY = card.top + Pf(196.0f);
        const float barH = Pf(9.0f);
        const float barW = (card.right - card.left) - barPad * 2.0f;
        const D2D1_RECT_F trackR = D2D1::RectF(card.left + barPad, barY, card.left + barPad + barW, barY + barH);
        FillRR(trackR, 4.5f, Rgba(226, 232, 240, 1.0f));

        const float frac = std::clamp(visualProgress_, 0.04f, 1.0f);
        const float fillW = std::max(barH, barW * frac);
        const D2D1_RECT_F fillR = D2D1::RectF(trackR.left, trackR.top, trackR.left + fillW, trackR.bottom);

        // Cobalt linear gradient fill
        ID2D1GradientStopCollection* stops = nullptr;
        const D2D1_GRADIENT_STOP gStops[2] = {
            {0.0f, Rgba(37, 99, 235, 1.0f)},
            {1.0f, Rgba(59, 130, 246, 1.0f)}
        };
        if (SUCCEEDED(target_->CreateGradientStopCollection(gStops, 2, &stops)) && stops) {
            ID2D1LinearGradientBrush* lg = nullptr;
            if (SUCCEEDED(target_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(fillR.left, fillR.top),
                                                        D2D1::Point2F(fillR.right, fillR.top)),
                    stops, &lg)) && lg) {
                target_->FillRoundedRectangle(D2D1::RoundedRect(fillR, Pf(4.5f), Pf(4.5f)), lg);
                lg->Release();
            }
            stops->Release();
        }

        // Travelling shimmer highlight clipped inside the filled portion
        {
            ID2D1RoundedRectangleGeometry* clipGeo = nullptr;
            if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(
                    D2D1::RoundedRect(fillR, Pf(4.5f), Pf(4.5f)), &clipGeo)) && clipGeo) {
                ID2D1Layer* layer = nullptr;
                if (SUCCEEDED(target_->CreateLayer(&layer)) && layer) {
                    target_->PushLayer(D2D1::LayerParameters(fillR, clipGeo), layer);
                    const float bandW = Pf(72.0f);
                    const float sx = fillR.left - bandW + (fillW + bandW * 2.0f) * shimmerPhase_;
                    const D2D1_GRADIENT_STOP sStops[3] = {
                        {0.0f, Rgba(255, 255, 255, 0.0f)},
                        {0.5f, Rgba(255, 255, 255, 0.42f)},
                        {1.0f, Rgba(255, 255, 255, 0.0f)}
                    };
                    ID2D1GradientStopCollection* ss = nullptr;
                    if (SUCCEEDED(target_->CreateGradientStopCollection(sStops, 3, &ss)) && ss) {
                        ID2D1LinearGradientBrush* sb = nullptr;
                        if (SUCCEEDED(target_->CreateLinearGradientBrush(
                                D2D1::LinearGradientBrushProperties(D2D1::Point2F(sx, barY),
                                                                    D2D1::Point2F(sx + bandW, barY)),
                                ss, &sb)) && sb) {
                            target_->FillRectangle(D2D1::RectF(sx, barY, sx + bandW, barY + barH), sb);
                            sb->Release();
                        }
                        ss->Release();
                    }
                    target_->PopLayer();
                    layer->Release();
                }
                clipGeo->Release();
            }
        }

        const int pct = std::clamp(static_cast<int>(std::lround(visualProgress_ * 100.0f)), 0, 100);
        DrawTextEx(std::to_wstring(pct) + L"%",
                   D2D1::RectF(trackR.left, barY + barH + Pf(10.0f), trackR.right, barY + barH + Pf(30.0f)),
                   12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, Rgba(37, 99, 235, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER);

        // Footer
        DrawTextEx(STr("installing.footer"),
                   D2D1::RectF(padX, footerTop, w - padX, h),
                   11.8f, DWRITE_FONT_WEIGHT_NORMAL, Rgba(100, 112, 132, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    void RenderDoneStage(float w, float h, float footerTop, uint64_t nowMs) {
        const float padX = Pf(24.0f);
        const D2D1_RECT_F card = D2D1::RectF(padX, Pf(32.0f), w - padX, footerTop - Pf(24.0f));
        DrawCard(card, 14.0f);

        const float cx = (card.left + card.right) * 0.5f;
        const float elapsedSec = (doneAnimMs_ == 0 || doneAnimMs_ == 1)
            ? 1.0f
            : static_cast<float>(nowMs >= doneAnimMs_ ? (nowMs - doneAnimMs_) : 0) / 1000.0f;
        DrawAnimatedCheckmark(cx, card.top + Pf(82.0f), elapsedSec);

        DrawTextEx(updatingExisting_ ? STr("done.title_update") : STr("done.title_install"),
                   D2D1::RectF(card.left + Pf(24.0f), card.top + Pf(132.0f),
                               card.right - Pf(24.0f), card.top + Pf(164.0f)),
                   20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, Rgba(20, 25, 38, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER);

        const std::wstring sub = STrFmt(
            createShortcut_ ? "done.sub_shortcut" : "done.sub_ready",
            L"version", tamado::kAppVersion);
        DrawTextEx(sub,
                   D2D1::RectF(card.left + Pf(24.0f), card.top + Pf(168.0f),
                               card.right - Pf(24.0f), card.top + Pf(190.0f)),
                   12.8f, DWRITE_FONT_WEIGHT_NORMAL, Rgba(92, 102, 120, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER);

        // Subtle folder pill at the bottom of the card
        const D2D1_RECT_F pathPill = D2D1::RectF(card.left + Pf(32.0f), card.top + Pf(206.0f),
                                                 card.right - Pf(32.0f), card.top + Pf(236.0f));
        FillRR(pathPill, 8.0f, Rgba(244, 246, 250, 1.0f), Rgba(15, 23, 42, 0.08f), 1.0f);
        DrawTextEx(opts_.installDir,
                   D2D1::RectF(pathPill.left + Pf(12.0f), pathPill.top, pathPill.right - Pf(12.0f), pathPill.bottom),
                   11.6f, DWRITE_FONT_WEIGHT_NORMAL, Rgba(71, 85, 105, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);

        // Footer: prominent Launch + Close
        const float btnH = Pf(36.0f);
        const float btnY = footerTop + (h - footerTop - btnH) * 0.5f;
        const float closeW = Pf(96.0f);
        const float launchW = Pf(164.0f);
        const D2D1_RECT_F closeR = D2D1::RectF(w - padX - closeW, btnY, w - padX, btnY + btnH);
        const D2D1_RECT_F launchR = D2D1::RectF(closeR.left - Pf(10.0f) - launchW, btnY,
                                                closeR.left - Pf(10.0f), btnY + btnH);

        DrawTextEx(STr("done.footer"),
                   D2D1::RectF(padX, footerTop, launchR.left - Pf(12.0f), h),
                   11.8f, DWRITE_FONT_WEIGHT_MEDIUM, Rgba(21, 128, 61, 1.0f));

        DrawButton(launchR, HitId::PrimaryBtn, STr("btn.launch"), true, true);
        DrawButton(closeR, HitId::SecondaryBtn, STr("btn.close"), false, true);
    }

    void RenderErrorStage(float w, float h, float footerTop) {
        const float padX = Pf(24.0f);
        const D2D1_RECT_F card = D2D1::RectF(padX, Pf(32.0f), w - padX, footerTop - Pf(24.0f));
        DrawCard(card, 14.0f);

        const float cx = (card.left + card.right) * 0.5f;
        const float cy = card.top + Pf(80.0f);
        const float r = Pf(28.0f);
        {
            ID2D1SolidColorBrush* halo = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(220, 38, 38, 0.11f), &halo)) && halo) {
                target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r + Pf(8.0f), r + Pf(8.0f)), halo);
                halo->Release();
            }
            ID2D1SolidColorBrush* disc = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(220, 38, 38, 1.0f), &disc)) && disc) {
                target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), disc);
                disc->Release();
            }
            ID2D1SolidColorBrush* white = nullptr;
            ID2D1StrokeStyle* st = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(255, 255, 255, 1.0f), &white)) && white) {
                d2dFactory_->CreateStrokeStyle(
                    D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                    nullptr, 0, &st);
                target_->DrawLine(D2D1::Point2F(cx, cy - Pf(11.0f)), D2D1::Point2F(cx, cy + Pf(2.5f)),
                                  white, std::max(2.6f, Pf(3.2f)), st);
                target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + Pf(10.5f)), Pf(2.1f), Pf(2.1f)), white);
                SafeRelease(st);
                white->Release();
            }
        }

        DrawTextEx(STr("error.title"),
                   D2D1::RectF(card.left + Pf(24.0f), card.top + Pf(130.0f),
                               card.right - Pf(24.0f), card.top + Pf(162.0f)),
                   19.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, Rgba(20, 25, 38, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER);

        DrawTextEx(errorText_.empty() ? STr("error.fallback") : errorText_,
                   D2D1::RectF(card.left + Pf(32.0f), card.top + Pf(168.0f),
                               card.right - Pf(32.0f), card.bottom - Pf(20.0f)),
                   13.0f, DWRITE_FONT_WEIGHT_NORMAL, Rgba(153, 27, 27, 1.0f),
                   DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true, false);

        const float btnH = Pf(36.0f);
        const float btnY = footerTop + (h - footerTop - btnH) * 0.5f;
        const float closeW = Pf(96.0f);
        const float retryW = Pf(124.0f);
        const D2D1_RECT_F closeR = D2D1::RectF(w - padX - closeW, btnY, w - padX, btnY + btnH);
        const D2D1_RECT_F retryR = D2D1::RectF(closeR.left - Pf(10.0f) - retryW, btnY,
                                               closeR.left - Pf(10.0f), btnY + btnH);
        DrawButton(retryR, HitId::PrimaryBtn, STr("btn.retry"), true, true);
        DrawButton(closeR, HitId::SecondaryBtn, STr("btn.close"), false, true);
    }

    void RenderFrame(HDC paintDc) {
        RECT client{};
        GetClientRect(hwnd_, &client);
        const int w = client.right - client.left;
        const int h = client.bottom - client.top;
        if (!EnsureGraphics(w, h)) return;

        std::memset(pixels_, 0, static_cast<size_t>(w) * h * 4);
        RECT bindRc{0, 0, w, h};
        if (FAILED(target_->BindDC(memDc_, &bindRc))) return;

        targets_.clear();
        const uint64_t nowMs = GetTickCount64();

        target_->BeginDraw();
        // Clean luminous light surface (always light theme per decision 1A)
        target_->Clear(Rgba(245, 247, 252, 1.0f));

        // Subtle atmospheric cobalt-ice top glow for modern depth
        {
            ID2D1GradientStopCollection* stops = nullptr;
            const D2D1_GRADIENT_STOP gs[2] = {
                {0.0f, Rgba(59, 130, 246, 0.065f)},
                {1.0f, Rgba(59, 130, 246, 0.0f)}
            };
            if (SUCCEEDED(target_->CreateGradientStopCollection(gs, 2, &stops)) && stops) {
                ID2D1RadialGradientBrush* rg = nullptr;
                if (SUCCEEDED(target_->CreateRadialGradientBrush(
                        D2D1::RadialGradientBrushProperties(
                            D2D1::Point2F(static_cast<float>(w) * 0.22f, -Pf(30.0f)),
                            D2D1::Point2F(0.0f, 0.0f),
                            static_cast<float>(w) * 0.65f, Pf(220.0f)),
                        stops, &rg)) && rg) {
                    target_->FillRectangle(D2D1::RectF(0.0f, 0.0f, static_cast<float>(w), Pf(220.0f)), rg);
                    rg->Release();
                }
                stops->Release();
            }
        }

        // Footer bar + crisp hairline separator
        const float footerTop = static_cast<float>(h) - Pf(66.0f);
        {
            ID2D1SolidColorBrush* fBr = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(238, 242, 249, 1.0f), &fBr)) && fBr) {
                target_->FillRectangle(D2D1::RectF(0.0f, footerTop, static_cast<float>(w), static_cast<float>(h)), fBr);
                fBr->Release();
            }
            ID2D1SolidColorBrush* dBr = nullptr;
            if (SUCCEEDED(target_->CreateSolidColorBrush(Rgba(15, 23, 42, 0.085f), &dBr)) && dBr) {
                target_->DrawLine(D2D1::Point2F(0.0f, footerTop + 0.5f),
                                  D2D1::Point2F(static_cast<float>(w), footerTop + 0.5f), dBr, 1.0f);
                dBr->Release();
            }
        }

        const float wf = static_cast<float>(w);
        const float hf = static_cast<float>(h);
        switch (stage_) {
        case Stage::Configure:
            RenderConfigureStage(wf, hf, footerTop);
            break;
        case Stage::Installing:
            RenderInstallingStage(wf, hf, footerTop);
            break;
        case Stage::Done:
            RenderDoneStage(wf, hf, footerTop, nowMs);
            break;
        case Stage::Error:
            RenderErrorStage(wf, hf, footerTop);
            break;
        }

        target_->EndDraw();

        if (paintDc) {
            BitBlt(paintDc, 0, 0, w, h, memDc_, 0, 0, SRCCOPY);
        }
    }

    HitId HitTest(POINT pt) const {
        for (auto it = targets_.rbegin(); it != targets_.rend(); ++it) {
            if (!it->enabled) continue;
            if (pt.x >= it->rect.left && pt.x < it->rect.right &&
                pt.y >= it->rect.top && pt.y < it->rect.bottom) {
                return it->id;
            }
        }
        return HitId::None;
    }

    void StartAnimTimer() {
        if (!animTimerActive_ && hwnd_) {
            animTimerActive_ = SetTimer(hwnd_, kTimerAnim, 16, nullptr) != 0;
        }
    }

    void StopAnimTimer() {
        if (animTimerActive_ && hwnd_) {
            KillTimer(hwnd_, kTimerAnim);
            animTimerActive_ = false;
        }
    }

    void JoinWorker() {
        if (worker_.joinable()) worker_.join();
    }

    void BeginInstall() {
        JoinWorker();
        stage_ = Stage::Installing;
        hovered_ = HitId::None;
        pressed_ = HitId::None;
        visualProgress_ = 0.08f;
        targetProgress_ = 0.20f;
        shimmerPhase_ = 0.0f;
        workerFinished_ = false;
        workerSucceeded_ = false;
        errorText_.clear();
        {
            std::lock_guard<std::mutex> lk(workerMutex_);
            stepText_ = STr("step.closing");
        }
        stageEnterMs_ = GetTickCount64();
        lastTickMs_ = stageEnterMs_;
        StartAnimTimer();
        InvalidateRect(hwnd_, nullptr, FALSE);

        const HINSTANCE inst = instance_;
        const std::wstring dir = opts_.installDir;
        const bool shortcut = createShortcut_ && !opts_.noShortcuts;
        const auto autoStartChange =
            tamado::DecideAutoStart(false, enableAutostart_, AutoStartEntryExists(), !opts_.noShortcuts);
        const bool registerUninstall = !opts_.noShortcuts;
        const bool hwReportOptIn = showHwReportOption_ && enableHwReport_;
        const DWORD waitPid = opts_.waitPid;
        const HWND notify = hwnd_;

        worker_ = std::thread([this, inst, dir, shortcut, autoStartChange, registerUninstall, hwReportOptIn, waitPid, notify]() {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            std::wstring err;
            const bool ok = PerformInstall(
                inst, dir, shortcut, autoStartChange, registerUninstall,
                false, hwReportOptIn, tamado::TamadoProcess::FromPid(waitPid), false, err,
                [this, notify](float prog, const wchar_t* step) {
                    {
                        std::lock_guard<std::mutex> lk(workerMutex_);
                        targetProgress_ = std::max(targetProgress_, prog);
                        stepText_ = step ? step : L"";
                    }
                    if (notify) PostMessageW(notify, WM_SETUP_PROGRESS, 0, 0);
                });
            {
                std::lock_guard<std::mutex> lk(workerMutex_);
                workerError_ = err;
                workerSucceeded_ = ok;
                workerFinished_ = true;
                if (ok) {
                    targetProgress_ = 1.0f;
                    stepText_ = STr("step.finishing");
                }
            }
            CoUninitialize();
            if (notify) PostMessageW(notify, WM_SETUP_FINISHED, 0, 0);
        });
    }

    void OnAnimTick() {
        const uint64_t now = GetTickCount64();
        const float dt = std::clamp(static_cast<float>(now >= lastTickMs_ ? (now - lastTickMs_) : 16) / 1000.0f, 0.004f, 0.05f);
        lastTickMs_ = now;

        if (stage_ == Stage::Installing) {
            shimmerPhase_ += dt * 1.15f;
            if (shimmerPhase_ > 1.35f) shimmerPhase_ = -0.25f;

            float tgt = 0.0f;
            bool fin = false;
            bool ok = false;
            std::wstring err;
            {
                std::lock_guard<std::mutex> lk(workerMutex_);
                tgt = targetProgress_;
                fin = workerFinished_;
                ok = workerSucceeded_;
                err = workerError_;
            }

            const uint64_t elapsed = now >= stageEnterMs_ ? (now - stageEnterMs_) : 0;
            const float timeFrac = std::clamp(static_cast<float>(elapsed) / static_cast<float>(kMinInstallVisualMs), 0.0f, 1.0f);
            // Smoothly advance visual progress, pacing to at least kMinInstallVisualMs so the bar glides naturally.
            const float pacedTarget = fin ? std::min(1.0f, EaseOutCubic(timeFrac)) : std::min(tgt, 0.92f);
            visualProgress_ += (pacedTarget - visualProgress_) * std::min(1.0f, dt * 10.0f);
            if (visualProgress_ < pacedTarget && pacedTarget - visualProgress_ < 0.005f) {
                visualProgress_ = pacedTarget;
            }

            if (fin && (!ok || (elapsed >= kMinInstallVisualMs && visualProgress_ >= 0.99f))) {
                if (ok) {
                    stage_ = Stage::Done;
                    exitCode_ = 0;
                    doneAnimMs_ = now;
                } else {
                    stage_ = Stage::Error;
                    exitCode_ = 1;
                    errorText_ = err;
                    StopAnimTimer();
                }
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }

        if (stage_ == Stage::Done) {
            const uint64_t elapsed = now >= doneAnimMs_ ? (now - doneAnimMs_) : 0;
            InvalidateRect(hwnd_, nullptr, FALSE);
            if (elapsed >= 700) {
                StopAnimTimer();
            }
            return;
        }

        StopAnimTimer();
    }

    void Activate(HitId id) {
        switch (id) {
        case HitId::Browse: {
            std::wstring chosen;
            if (BrowseInstallFolder(hwnd_, opts_.installDir, chosen)) {
                opts_.installDir = chosen;
                updatingExisting_ = FileExists(opts_.installDir + L"\\Tamado.exe");
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            break;
        }
        case HitId::CheckShortcut:
            createShortcut_ = !createShortcut_;
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case HitId::CheckAutostart:
            enableAutostart_ = !enableAutostart_;
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case HitId::CheckHwReport:
            enableHwReport_ = !enableHwReport_;
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case HitId::PrimaryBtn:
            if (stage_ == Stage::Configure || stage_ == Stage::Error) {
                BeginInstall();
            } else if (stage_ == Stage::Done) {
                const std::wstring destExe = opts_.installDir + L"\\Tamado.exe";
                ShellExecuteW(nullptr, L"open", destExe.c_str(), nullptr, opts_.installDir.c_str(), SW_SHOWNORMAL);
                exitCode_ = 0;
                DestroyWindow(hwnd_);
            }
            break;
        case HitId::SecondaryBtn:
            if (stage_ != Stage::Installing) {
                DestroyWindow(hwnd_);
            }
            break;
        default:
            break;
        }
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        SetupWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            self = static_cast<SetupWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        self = reinterpret_cast<SetupWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) return self->HandleMessage(msg, wp, lp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_CREATE: {
            dpi_ = GetDpiForWindow(hwnd_);
            if (dpi_ == 0) dpi_ = 96;

            // Strictly light theme caption bar
            const BOOL darkVal = FALSE;
            DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkVal, sizeof(darkVal));
            COLORREF capColor = RGB(245, 247, 252);
            COLORREF capText = RGB(20, 25, 38);
            DwmSetWindowAttribute(hwnd_, DWMWA_CAPTION_COLOR, &capColor, sizeof(capColor));
            DwmSetWindowAttribute(hwnd_, DWMWA_TEXT_COLOR, &capText, sizeof(capText));

            LoadAppIcon();
            return 0;
        }
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            if (dpi_ == 0) dpi_ = 96;
            LoadAppIcon();
            if (const auto* suggested = reinterpret_cast<const RECT*>(lp)) {
                SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            RenderFrame(dc);
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_TIMER:
            if (wp == kTimerAnim) {
                OnAnimTick();
                return 0;
            }
            break;
        case WM_SETUP_PROGRESS:
        case WM_SETUP_FINISHED:
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_MOUSEMOVE: {
            if (!trackingMouse_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&tme);
                trackingMouse_ = true;
            }
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const HitId hit = HitTest(pt);
            if (hit != hovered_) {
                hovered_ = hit;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, hovered_ != HitId::None ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            if (hovered_ != HitId::None) {
                hovered_ = HitId::None;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const HitId hit = HitTest(pt);
            if (hit != HitId::None) {
                pressed_ = hit;
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (pressed_ != HitId::None) {
                const HitId was = pressed_;
                pressed_ = HitId::None;
                ReleaseCapture();
                const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                InvalidateRect(hwnd_, nullptr, FALSE);
                if (HitTest(pt) == was) {
                    Activate(was);
                }
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_RETURN) {
                if (stage_ == Stage::Configure || stage_ == Stage::Done || stage_ == Stage::Error) {
                    Activate(HitId::PrimaryBtn);
                }
                return 0;
            }
            if (wp == VK_ESCAPE && stage_ != Stage::Installing) {
                DestroyWindow(hwnd_);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (stage_ == Stage::Installing) return 0; // wait for copy to finish (~1 s)
            DestroyWindow(hwnd_);
            return 0;
        case WM_DESTROY:
            StopAnimTimer();
            ReleaseGraphics();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    HINSTANCE instance_ = nullptr;
    SetupOptions opts_;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    int exitCode_ = 0;

    Stage stage_ = Stage::Configure;
    bool updatingExisting_ = false;
    bool createShortcut_ = true;
    bool enableAutostart_ = true;
    bool showHwReportOption_ = true;
    bool enableHwReport_ = false;

    std::vector<HitTarget> targets_;
    HitId hovered_ = HitId::None;
    HitId pressed_ = HitId::None;
    bool trackingMouse_ = false;

    bool animTimerActive_ = false;
    uint64_t stageEnterMs_ = 0;
    uint64_t lastTickMs_ = 0;
    uint64_t doneAnimMs_ = 0;
    float visualProgress_ = 0.0f;
    float shimmerPhase_ = 0.0f;

    std::mutex workerMutex_;
    std::thread worker_;
    float targetProgress_ = 0.0f;
    std::wstring stepText_;
    std::wstring workerError_;
    std::wstring errorText_;
    bool workerFinished_ = false;
    bool workerSucceeded_ = false;

    HICON appIconBig_ = nullptr;
    std::vector<uint8_t> iconPixels_;
    int iconW_ = 0;
    int iconH_ = 0;

    ID2D1Factory* d2dFactory_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    ID2D1DCRenderTarget* target_ = nullptr;
    ID2D1Bitmap* iconBitmap_ = nullptr;
    std::wstring fontFamily_ = L"Segoe UI";

    HDC memDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ oldBmp_ = nullptr;
    uint8_t* pixels_ = nullptr;
    int surfW_ = 0;
    int surfH_ = 0;
};

SetupOptions ParseSetupArgs() {
    SetupOptions opts;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return opts;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--silent" || a == L"/S") {
            opts.silent = true;
        } else if (a == L"--relaunch") {
            opts.relaunch = true;
        } else if (a == L"--no-shortcuts") {
            opts.noShortcuts = true;
        } else if (a == L"--wait-pid" && i + 1 < argc) {
            opts.waitPid = static_cast<DWORD>(_wtoi(argv[++i]));
        } else if (a == L"--install-dir" && i + 1 < argc) {
            opts.installDir = argv[++i];
            opts.explicitDir = !opts.installDir.empty();
        } else if (a == L"--lang" && i + 1 < argc) {
            opts.lang = argv[++i];
        } else if (a == L"--screenshot" && i + 1 < argc) {
            opts.screenshotPath = argv[++i];
        } else if (a == L"--screenshot-stage" && i + 1 < argc) {
            std::wstring st = argv[++i];
            if (st == L"installing") opts.screenshotStage = PreviewStage::Installing;
            else if (st == L"done") opts.screenshotStage = PreviewStage::Done;
            else if (st == L"error") opts.screenshotStage = PreviewStage::Error;
            else opts.screenshotStage = PreviewStage::Configure;
        }
    }
    LocalFree(argv);
    return opts;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    SetupOptions opts = ParseSetupArgs();
    gStrings.Init(hInstance, opts.lang);
    int rc = 0;
    if (opts.silent) {
        std::wstring err;
        const auto updating = tamado::TamadoProcess::FromPid(opts.waitPid);
        ResolveInstallDir(opts, updating);
        const bool ok = PerformInstall(
            hInstance,
            opts.installDir,
            !opts.noShortcuts,
            tamado::DecideAutoStart(true, false, AutoStartEntryExists(), !opts.noShortcuts),
            !opts.noShortcuts,
            opts.relaunch,
            false, // Strictly OFF in --silent / winget installs
            updating,
            opts.explicitDir,
            err);
        rc = ok ? 0 : 1;
        const std::wstring log = opts.noShortcuts ? std::wstring{} : tamado::UpdateLogPath(DefaultInstallDir());
        if (ok) {
            tamado::AppendUpdateLog(log, false, STrFmt("log.installed_version", L"version", tamado::kAppVersion));
        } else {
            tamado::AppendUpdateLog(log, true, err);
            const std::wstring previous = opts.installDir + L"\\Tamado.exe";
            if (opts.relaunch && FileExists(previous)) {
                ShellExecuteW(nullptr, L"open", previous.c_str(), nullptr, opts.installDir.c_str(), SW_SHOWNORMAL);
            }
        }
    } else {
        ResolveInstallDir(opts, tamado::TamadoProcess::FromPid(opts.waitPid));
        SetupWindow dlg(hInstance, opts);
        rc = dlg.Run();
    }

    CoUninitialize();
    return rc;
}
