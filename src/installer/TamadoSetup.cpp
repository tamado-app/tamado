#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <objbase.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdint>
#include <string>

#include "app/AppInfo.h"

namespace {

constexpr int kPayloadResId = 1001;
constexpr int kIconResId = 101;
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kSetupClass[] = L"Tamado_SetupWindow";

constexpr WORD kIdInstall = 101;
constexpr WORD kIdBrowse = 102;
constexpr WORD kIdCancel = IDCANCEL;

// Light Fluent palette (always light theme)
constexpr COLORREF kBgWindow = RGB(245, 247, 251);
constexpr COLORREF kBgCard = RGB(255, 255, 255);
constexpr COLORREF kBgFooter = RGB(239, 243, 249);
constexpr COLORREF kTextPrimary = RGB(20, 25, 36);
constexpr COLORREF kTextSecondary = RGB(92, 102, 120);
constexpr COLORREF kAccentBlue = RGB(37, 99, 235);
constexpr COLORREF kAccentBlueHover = RGB(29, 78, 216);
constexpr COLORREF kAccentBluePress = RGB(30, 64, 175);
constexpr COLORREF kSuccessGreen = RGB(21, 128, 61);
constexpr COLORREF kErrorRed = RGB(185, 28, 28);

struct SetupOptions {
    bool silent = false;
    bool relaunch = false;
    bool noShortcuts = false;
    DWORD waitPid = 0;
    std::wstring installDir;
    std::wstring screenshotPath;
};

std::wstring DefaultInstallDir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L"C:\\Tamado";
    return std::wstring(buf) + L"\\Tamado";
}

void WaitForProcessExit(DWORD pid, DWORD maxMs) {
    if (pid == 0) return;
    HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!proc) return;
    WaitForSingleObject(proc, maxMs);
    CloseHandle(proc);
}

void CloseRunningTamado() {
    for (int attempt = 0; attempt < 25; ++attempt) {
        HWND wnd = FindWindowW(tamado::kControllerWindowClass, nullptr);
        if (!wnd) break;
        DWORD pid = 0;
        GetWindowThreadProcessId(wnd, &pid);
        PostMessageW(wnd, WM_CLOSE, 0, 0);
        if (pid != 0) {
            WaitForProcessExit(pid, 400);
        } else {
            Sleep(150);
        }
    }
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
    dlg->SetTitle(L"Выберите папку установки Tamado");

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

void AddRoundedRectPath(Gdiplus::GraphicsPath& path, Gdiplus::REAL x, Gdiplus::REAL y,
                        Gdiplus::REAL w, Gdiplus::REAL h, Gdiplus::REAL r) {
    const Gdiplus::REAL d = std::min(r * 2.0f, std::min(w, h));
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

bool SaveWindowPng(HWND hwnd, const std::wstring& path) {
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) return false;
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return false;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP bmp = CreateCompatibleBitmap(screenDc, w, h);
    HGDIOBJ old = SelectObject(memDc, bmp);
    PrintWindow(hwnd, memDc, PW_RENDERFULLCONTENT);
    SelectObject(memDc, old);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);

    Gdiplus::Bitmap gdipBmp(bmp, nullptr);
    CLSID pngClsid{};
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    bool saved = false;
    if (size > 0) {
        std::string buf(size, '\0');
        auto* encoders = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
        Gdiplus::GetImageEncoders(num, size, encoders);
        for (UINT i = 0; i < num; ++i) {
            if (encoders[i].MimeType && wcscmp(encoders[i].MimeType, L"image/png") == 0) {
                pngClsid = encoders[i].Clsid;
                saved = (gdipBmp.Save(path.c_str(), &pngClsid, nullptr) == Gdiplus::Ok);
                break;
            }
        }
    }
    DeleteObject(bmp);
    return saved;
}

bool PerformInstall(
    HINSTANCE instance,
    const std::wstring& targetDir,
    bool createShortcut,
    bool enableAutoStart,
    bool registerUninstall,
    bool launchAfter,
    DWORD waitPid,
    std::wstring& outError) {
    outError.clear();
    if (waitPid != 0) {
        WaitForProcessExit(waitPid, 12000);
    }
    CloseRunningTamado();

    if (!EnsureDirectoryRecursive(targetDir)) {
        outError = L"Не удалось создать папку установки.";
        return false;
    }

    HRSRC res = FindResourceW(instance, MAKEINTRESOURCEW(kPayloadResId), RT_RCDATA);
    if (!res) {
        outError = L"В установщике не найден встроенный файл Tamado.exe.";
        return false;
    }
    const DWORD payloadSize = SizeofResource(instance, res);
    HGLOBAL loaded = LoadResource(instance, res);
    const void* payloadData = loaded ? LockResource(loaded) : nullptr;
    if (!payloadData || payloadSize == 0) {
        outError = L"Не удалось прочитать встроенный файл Tamado.exe.";
        return false;
    }

    const std::wstring destExe = targetDir + L"\\Tamado.exe";
    const std::wstring tmpExe = destExe + L".new";

    HANDLE file = CreateFileW(tmpExe.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        outError = L"Нет доступа на запись в выбранную папку.";
        return false;
    }
    DWORD written = 0;
    const bool wroteOk = WriteFile(file, payloadData, payloadSize, &written, nullptr) != FALSE &&
                         written == payloadSize;
    CloseHandle(file);
    if (!wroteOk) {
        DeleteFileW(tmpExe.c_str());
        outError = L"Ошибка записи Tamado.exe на диск.";
        return false;
    }

    bool moved = false;
    for (int retry = 0; retry < 15; ++retry) {
        if (MoveFileExW(tmpExe.c_str(), destExe.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            moved = true;
            break;
        }
        Sleep(200);
    }
    if (!moved) {
        DeleteFileW(tmpExe.c_str());
        outError = L"Tamado.exe занят другим процессом. Закройте программу и повторите.";
        return false;
    }

    if (createShortcut) {
        CreateStartMenuShortcut(destExe, targetDir);
    }
    if (enableAutoStart) {
        const std::wstring cmd = L"\"" + destExe + L"\"";
        WriteRegString(HKEY_CURRENT_USER, kRunKey, L"Tamado", cmd);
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

    if (launchAfter) {
        ShellExecuteW(nullptr, L"open", destExe.c_str(), nullptr, targetDir.c_str(), SW_SHOWNORMAL);
    }
    return true;
}

class SetupDialog {
public:
    SetupDialog(HINSTANCE inst, const SetupOptions& opts)
        : instance_(inst), opts_(opts) {}

    int Run() {
        Gdiplus::GdiplusStartupInput gdipInput;
        ULONG_PTR gdipToken = 0;
        Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);

        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = instance_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(kIconResId));
        wc.hIconSm = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(kIconResId), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
        wc.lpfnWndProc = &SetupDialog::WndProc;
        wc.lpszClassName = kSetupClass;
        RegisterClassExW(&wc);

        const UINT dpi = GetDpiForSystem();
        dpi_ = dpi ? dpi : 96;
        const int w = Px(520);
        const int h = Px(418);
        RECT rc{0, 0, w, h};
        constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        AdjustWindowRectExForDpi(&rc, style, FALSE, 0, dpi_);
        const int winW = rc.right - rc.left;
        const int winH = rc.bottom - rc.top;
        const int sx = GetSystemMetrics(SM_CXSCREEN);
        const int sy = GetSystemMetrics(SM_CYSCREEN);

        hwnd_ = CreateWindowExW(
            0, kSetupClass, L"Установка Tamado", style,
            (sx - winW) / 2, (sy - winH) / 2, winW, winH,
            nullptr, nullptr, instance_, this);
        if (!hwnd_) {
            Gdiplus::GdiplusShutdown(gdipToken);
            return 1;
        }

        ShowWindow(hwnd_, opts_.screenshotPath.empty() ? SW_SHOW : SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd_);

        if (!opts_.screenshotPath.empty()) {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            const bool ok = SaveWindowPng(hwnd_, opts_.screenshotPath);
            DestroyWindow(hwnd_);
            Gdiplus::GdiplusShutdown(gdipToken);
            return ok ? 0 : 1;
        }

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageW(hwnd_, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        Gdiplus::GdiplusShutdown(gdipToken);
        return exitCode_;
    }

private:
    int Px(int dip) const { return MulDiv(dip, static_cast<int>(dpi_), 96); }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        SetupDialog* self = nullptr;
        if (msg == WM_NCCREATE) {
            self = static_cast<SetupDialog*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<SetupDialog*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (self) return self->HandleMessage(msg, wp, lp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK ButtonHoverProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                            UINT_PTR, DWORD_PTR refData) {
        auto* self = reinterpret_cast<SetupDialog*>(refData);
        if (self) {
            if (msg == WM_MOUSEMOVE) {
                if (self->hoveredBtn_ != hwnd) {
                    self->hoveredBtn_ = hwnd;
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                    TrackMouseEvent(&tme);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            } else if (msg == WM_MOUSELEAVE) {
                if (self->hoveredBtn_ == hwnd) {
                    self->hoveredBtn_ = nullptr;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
        }
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    void PaintBackground(HDC dc) {
        RECT client{};
        GetClientRect(hwnd_, &client);
        const int w = client.right;
        const int h = client.bottom;

        HDC memDc = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
        HGDIOBJ oldBmp = SelectObject(memDc, bmp);

        FillRect(memDc, &client, bgBrush_);

        {
            Gdiplus::Graphics g(memDc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

            // Footer bar background + crisp top divider
            const int footerTop = Px(344);
            RECT footerRc{0, footerTop, w, h};
            FillRect(memDc, &footerRc, footerBrush_);
            Gdiplus::Pen divPen(Gdiplus::Color(255, 224, 231, 241), 1.0f);
            g.DrawLine(&divPen, 0, footerTop, w, footerTop);

            // Version pill next to "Tamado"
            {
                Gdiplus::GraphicsPath pill;
                AddRoundedRectPath(pill, static_cast<Gdiplus::REAL>(Px(182)), static_cast<Gdiplus::REAL>(Px(27)),
                                   static_cast<Gdiplus::REAL>(Px(56)), static_cast<Gdiplus::REAL>(Px(22)),
                                   static_cast<Gdiplus::REAL>(Px(11)));
                Gdiplus::SolidBrush pillBg(Gdiplus::Color(255, 224, 236, 255));
                g.FillPath(&pillBg, &pill);
                Gdiplus::FontFamily ff(L"Segoe UI");
                Gdiplus::Font badgeFont(&ff, static_cast<Gdiplus::REAL>(Px(11)), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
                Gdiplus::SolidBrush badgeText(Gdiplus::Color(255, 29, 78, 216));
                Gdiplus::StringFormat sf;
                sf.SetAlignment(Gdiplus::StringAlignmentCenter);
                sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
                const std::wstring verText = std::wstring(L"v") + tamado::kAppVersion;
                Gdiplus::RectF badgeRect(static_cast<Gdiplus::REAL>(Px(182)), static_cast<Gdiplus::REAL>(Px(27)),
                                         static_cast<Gdiplus::REAL>(Px(56)), static_cast<Gdiplus::REAL>(Px(22)));
                g.DrawString(verText.c_str(), -1, &badgeFont, badgeRect, &sf, &badgeText);
            }

            // Card helper (crisp white Fluent card with subtle 1px border)
            auto drawCard = [&](int x, int y, int cw, int ch) {
                Gdiplus::GraphicsPath p;
                AddRoundedRectPath(p, static_cast<Gdiplus::REAL>(Px(x)), static_cast<Gdiplus::REAL>(Px(y)),
                                   static_cast<Gdiplus::REAL>(Px(cw)), static_cast<Gdiplus::REAL>(Px(ch)),
                                   static_cast<Gdiplus::REAL>(Px(10)));
                Gdiplus::SolidBrush fill(Gdiplus::Color(255, 255, 255, 255));
                Gdiplus::Pen border(Gdiplus::Color(255, 222, 229, 240), 1.0f);
                g.FillPath(&fill, &p);
                g.DrawPath(&border, &p);
            };

            // Card 1: Папка установки
            drawCard(24, 92, 472, 102);

            // Path input well inside Card 1
            {
                Gdiplus::GraphicsPath p;
                AddRoundedRectPath(p, static_cast<Gdiplus::REAL>(Px(40)), static_cast<Gdiplus::REAL>(Px(126)),
                                   static_cast<Gdiplus::REAL>(Px(346)), static_cast<Gdiplus::REAL>(Px(32)),
                                   static_cast<Gdiplus::REAL>(Px(7)));
                Gdiplus::SolidBrush fill(Gdiplus::Color(255, 246, 248, 252));
                Gdiplus::Pen border(Gdiplus::Color(255, 216, 224, 236), 1.0f);
                g.FillPath(&fill, &p);
                g.DrawPath(&border, &p);
            }

            // Card 2: Параметры установки
            drawCard(24, 206, 472, 126);
        }

        // App icon in header (48x48 DIP) — drawn after Gdiplus::Graphics scope ends
        if (headerIcon_) {
            DrawIconEx(memDc, Px(24), Px(22), headerIcon_, Px(48), Px(48), 0, nullptr, DI_NORMAL);
        }

        BitBlt(dc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(memDc);
    }

    void DrawOwnerButton(const DRAWITEMSTRUCT& dis) {
        HDC dc = dis.hDC;
        const RECT rc = dis.rcItem;
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0) return;

        const bool isPrimary = (dis.hwndItem == btnInstall_);
        const bool isBrowse = (dis.hwndItem == btnBrowse_);
        const bool disabled = (dis.itemState & ODS_DISABLED) != 0;
        const bool pressed = (dis.itemState & ODS_SELECTED) != 0;
        const bool hovered = !disabled && (hoveredBtn_ == dis.hwndItem);

        // Fill parent background cleanly behind rounded corners
        FillRect(dc, &rc, isBrowse ? cardBrush_ : footerBrush_);

        // Draw rounded button and crisp text cleanly in one GDI+ pass.
        wchar_t text[128]{};
        GetWindowTextW(dis.hwndItem, text, static_cast<int>(std::size(text)));
        {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

            Gdiplus::GraphicsPath p;
            AddRoundedRectPath(p, 0.5f, 0.5f, static_cast<Gdiplus::REAL>(w) - 1.0f,
                               static_cast<Gdiplus::REAL>(h) - 1.0f, static_cast<Gdiplus::REAL>(Px(7)));

            if (isPrimary) {
                const COLORREF c = disabled ? RGB(147, 179, 236)
                                 : pressed  ? kAccentBluePress
                                 : hovered  ? kAccentBlueHover
                                            : kAccentBlue;
                Gdiplus::SolidBrush fill(Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)));
                g.FillPath(&fill, &p);
            } else {
                const Gdiplus::Color fillCol = pressed  ? Gdiplus::Color(255, 234, 239, 247)
                                             : hovered  ? Gdiplus::Color(255, 244, 247, 252)
                                                        : Gdiplus::Color(255, 255, 255, 255);
                const Gdiplus::Color edgeCol = hovered  ? Gdiplus::Color(255, 160, 176, 200)
                                                        : Gdiplus::Color(255, 198, 208, 222);
                Gdiplus::SolidBrush fill(fillCol);
                Gdiplus::Pen border(edgeCol, 1.0f);
                g.FillPath(&fill, &p);
                g.DrawPath(&border, &p);
            }

            const COLORREF txtRgb = isPrimary ? RGB(255, 255, 255) : (disabled ? kTextSecondary : kTextPrimary);
            Gdiplus::SolidBrush txtBr(Gdiplus::Color(255, GetRValue(txtRgb), GetGValue(txtRgb), GetBValue(txtRgb)));
            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font btnFont(&ff, static_cast<Gdiplus::REAL>(Px(13)),
                                  isPrimary ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular,
                                  Gdiplus::UnitPixel);
            Gdiplus::StringFormat sf;
            sf.SetAlignment(Gdiplus::StringAlignmentCenter);
            sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::RectF tr(0.0f, 0.0f, static_cast<Gdiplus::REAL>(w), static_cast<Gdiplus::REAL>(h));
            g.DrawString(text, -1, &btnFont, tr, &sf, &txtBr);
        }
    }

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_CREATE: {
            dpi_ = GetDpiForWindow(hwnd_);
            if (dpi_ == 0) dpi_ = 96;

            // Always light theme (caption bar + borders)
            const BOOL darkVal = FALSE;
            DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkVal, sizeof(darkVal));
            COLORREF capColor = kBgWindow;
            COLORREF capText = kTextPrimary;
            DwmSetWindowAttribute(hwnd_, DWMWA_CAPTION_COLOR, &capColor, sizeof(capColor));
            DwmSetWindowAttribute(hwnd_, DWMWA_TEXT_COLOR, &capText, sizeof(capText));

            bgBrush_ = CreateSolidBrush(kBgWindow);
            cardBrush_ = CreateSolidBrush(kBgCard);
            pathWellBrush_ = CreateSolidBrush(RGB(246, 248, 252));
            footerBrush_ = CreateSolidBrush(kBgFooter);

            headerIcon_ = static_cast<HICON>(LoadImageW(
                instance_, MAKEINTRESOURCEW(kIconResId), IMAGE_ICON, Px(48), Px(48), LR_DEFAULTCOLOR));

            titleFont_ = CreateFontW(-Px(24), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            sectionFont_ = CreateFontW(-Px(12), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            bodyFont_ = CreateFontW(-Px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            smallFont_ = CreateFontW(-Px(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            buttonBoldFont_ = CreateFontW(-Px(14), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

            // Header
            titleLabel_ = CreateWindowW(L"STATIC", L"Tamado", WS_CHILD | WS_VISIBLE,
                                        Px(86), Px(21), Px(96), Px(30), hwnd_, nullptr, instance_, nullptr);
            SendMessageW(titleLabel_, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont_), TRUE);

            subtitleLabel_ = CreateWindowW(L"STATIC",
                                           L"Нативная мини-панель для панели задач Windows 11",
                                           WS_CHILD | WS_VISIBLE,
                                           Px(86), Px(52), Px(410), Px(22), hwnd_, nullptr, instance_, nullptr);
            SendMessageW(subtitleLabel_, WM_SETFONT, reinterpret_cast<WPARAM>(bodyFont_), TRUE);

            // Card 1: Папка установки
            secFolder_ = CreateWindowW(L"STATIC", L"ПАПКА УСТАНОВКИ", WS_CHILD | WS_VISIBLE,
                                       Px(40), Px(104), Px(300), Px(18), hwnd_, nullptr, instance_, nullptr);
            SendMessageW(secFolder_, WM_SETFONT, reinterpret_cast<WPARAM>(sectionFont_), TRUE);

            pathLabel_ = CreateWindowW(L"STATIC", opts_.installDir.c_str(),
                                       WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS | SS_CENTERIMAGE,
                                       Px(50), Px(128), Px(326), Px(28), hwnd_, nullptr, instance_, nullptr);
            SendMessageW(pathLabel_, WM_SETFONT, reinterpret_cast<WPARAM>(bodyFont_), TRUE);

            btnBrowse_ = CreateWindowW(L"BUTTON", L"Обзор…",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                       Px(394), Px(126), Px(86), Px(32), hwnd_,
                                       reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBrowse)), instance_, nullptr);

            std::wstring hintText = L"Без прав администратора · займёт около 4 МБ на диске";
            if (HRSRC payRes = FindResourceW(instance_, MAKEINTRESOURCEW(kPayloadResId), RT_RCDATA)) {
                const DWORD sz = SizeofResource(instance_, payRes);
                if (sz > 0) {
                    const int tenths = static_cast<int>((static_cast<double>(sz) / (1024.0 * 1024.0)) * 10.0 + 0.5);
                    hintText = L"Без прав администратора · займёт около " +
                               std::to_wstring(tenths / 10) + L"," + std::to_wstring(tenths % 10) +
                               L" МБ на диске";
                }
            }
            folderHint_ = CreateWindowW(L"STATIC", hintText.c_str(),
                                        WS_CHILD | WS_VISIBLE,
                                        Px(40), Px(166), Px(440), Px(20), hwnd_, nullptr, instance_, nullptr);
            SendMessageW(folderHint_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);

            // Card 2: Параметры установки
            secOptions_ = CreateWindowW(L"STATIC", L"ПАРАМЕТРЫ УСТАНОВКИ", WS_CHILD | WS_VISIBLE,
                                        Px(40), Px(218), Px(300), Px(18), hwnd_, nullptr, instance_, nullptr);
            SendMessageW(secOptions_, WM_SETFONT, reinterpret_cast<WPARAM>(sectionFont_), TRUE);

            chkShortcut_ = CreateWindowW(L"BUTTON", L"Создать ярлык в меню «Пуск»",
                                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                         Px(40), Px(244), Px(430), Px(24), hwnd_, nullptr, instance_, nullptr);
            chkAutostart_ = CreateWindowW(L"BUTTON", L"Запускать Tamado вместе с Windows",
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                          Px(40), Px(272), Px(430), Px(24), hwnd_, nullptr, instance_, nullptr);
            chkLaunch_ = CreateWindowW(L"BUTTON", L"Запустить Tamado сразу после установки",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                       Px(40), Px(300), Px(430), Px(24), hwnd_, nullptr, instance_, nullptr);

            for (HWND chk : {chkShortcut_, chkAutostart_, chkLaunch_}) {
                SendMessageW(chk, WM_SETFONT, reinterpret_cast<WPARAM>(bodyFont_), TRUE);
                SendMessageW(chk, BM_SETCHECK, BST_CHECKED, 0);
                SetWindowTheme(chk, L"Explorer", nullptr);
            }

            // Footer: status + primary/secondary buttons
            statusLabel_ = CreateWindowW(L"STATIC", L"Готово к установке",
                                         WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_ENDELLIPSIS,
                                         Px(24), Px(364), Px(236), Px(34), hwnd_, nullptr, instance_, nullptr);
            SendMessageW(statusLabel_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);

            btnInstall_ = CreateWindowW(L"BUTTON", L"Установить",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                        Px(270), Px(364), Px(126), Px(34), hwnd_,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdInstall)), instance_, nullptr);
            btnCancel_ = CreateWindowW(L"BUTTON", L"Отмена",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                       Px(404), Px(364), Px(92), Px(34), hwnd_,
                                       reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCancel)), instance_, nullptr);

            for (HWND btn : {btnBrowse_, btnInstall_, btnCancel_}) {
                SetWindowSubclass(btn, &SetupDialog::ButtonHoverProc, 1, reinterpret_cast<DWORD_PTR>(this));
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            PaintBackground(dc);
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_PRINTCLIENT:
            PaintBackground(reinterpret_cast<HDC>(wp));
            return 0;
        case WM_DRAWITEM:
            DrawOwnerButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
            return TRUE;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wp);
            HWND child = reinterpret_cast<HWND>(lp);
            if (child == pathLabel_) {
                SetTextColor(dc, kTextPrimary);
                SetBkColor(dc, RGB(246, 248, 252));
                return reinterpret_cast<LRESULT>(pathWellBrush_);
            }
            if (child == secFolder_ || child == secOptions_ || child == folderHint_) {
                SetTextColor(dc, kTextSecondary);
                SetBkColor(dc, kBgCard);
                return reinterpret_cast<LRESULT>(cardBrush_);
            }
            if (child == chkShortcut_ || child == chkAutostart_ || child == chkLaunch_) {
                SetTextColor(dc, kTextPrimary);
                SetBkColor(dc, kBgCard);
                return reinterpret_cast<LRESULT>(cardBrush_);
            }
            if (child == statusLabel_) {
                const COLORREF col = statusError_ ? kErrorRed : (installed_ ? kSuccessGreen : kTextSecondary);
                SetTextColor(dc, col);
                SetBkColor(dc, kBgFooter);
                return reinterpret_cast<LRESULT>(footerBrush_);
            }
            if (child == subtitleLabel_) {
                SetTextColor(dc, kTextSecondary);
                SetBkColor(dc, kBgWindow);
                return reinterpret_cast<LRESULT>(bgBrush_);
            }
            SetTextColor(dc, kTextPrimary);
            SetBkColor(dc, kBgWindow);
            return reinterpret_cast<LRESULT>(bgBrush_);
        }
        case WM_COMMAND: {
            const WORD id = LOWORD(wp);
            if (id == kIdCancel) {
                DestroyWindow(hwnd_);
                return 0;
            }
            if (id == kIdBrowse && !installed_) {
                std::wstring chosen;
                if (BrowseInstallFolder(hwnd_, opts_.installDir, chosen)) {
                    opts_.installDir = chosen;
                    SetWindowTextW(pathLabel_, opts_.installDir.c_str());
                }
                return 0;
            }
            if (id == kIdInstall) {
                if (installed_) {
                    DestroyWindow(hwnd_);
                    return 0;
                }
                statusError_ = false;
                EnableWindow(btnInstall_, FALSE);
                EnableWindow(btnBrowse_, FALSE);
                SetWindowTextW(statusLabel_, L"Установка Tamado…");
                InvalidateRect(statusLabel_, nullptr, TRUE);
                UpdateWindow(hwnd_);

                const bool shortcut = SendMessageW(chkShortcut_, BM_GETCHECK, 0, 0) == BST_CHECKED;
                const bool autostart = SendMessageW(chkAutostart_, BM_GETCHECK, 0, 0) == BST_CHECKED;
                const bool launch = SendMessageW(chkLaunch_, BM_GETCHECK, 0, 0) == BST_CHECKED;
                std::wstring err;
                if (PerformInstall(instance_, opts_.installDir, shortcut && !opts_.noShortcuts,
                                   autostart && !opts_.noShortcuts, !opts_.noShortcuts,
                                   launch, opts_.waitPid, err)) {
                    installed_ = true;
                    exitCode_ = 0;
                    SetWindowTextW(statusLabel_, L"Tamado успешно установлен!");
                    SetWindowTextW(btnInstall_, L"Готово");
                    SetWindowTextW(btnCancel_, L"Закрыть");
                    EnableWindow(btnInstall_, TRUE);
                } else {
                    statusError_ = true;
                    exitCode_ = 1;
                    SetWindowTextW(statusLabel_, err.c_str());
                    EnableWindow(btnInstall_, TRUE);
                    EnableWindow(btnBrowse_, TRUE);
                }
                InvalidateRect(statusLabel_, nullptr, TRUE);
                InvalidateRect(btnInstall_, nullptr, FALSE);
                InvalidateRect(btnCancel_, nullptr, FALSE);
                return 0;
            }
            break;
        }
        case WM_DESTROY:
            if (headerIcon_) DestroyIcon(headerIcon_);
            if (titleFont_) DeleteObject(titleFont_);
            if (sectionFont_) DeleteObject(sectionFont_);
            if (bodyFont_) DeleteObject(bodyFont_);
            if (smallFont_) DeleteObject(smallFont_);
            if (buttonBoldFont_) DeleteObject(buttonBoldFont_);
            if (bgBrush_) DeleteObject(bgBrush_);
            if (cardBrush_) DeleteObject(cardBrush_);
            if (pathWellBrush_) DeleteObject(pathWellBrush_);
            if (footerBrush_) DeleteObject(footerBrush_);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    HINSTANCE instance_ = nullptr;
    SetupOptions opts_;
    bool installed_ = false;
    bool statusError_ = false;
    int exitCode_ = 0;
    UINT dpi_ = 96;
    HWND hwnd_ = nullptr;
    HWND hoveredBtn_ = nullptr;
    HWND titleLabel_ = nullptr;
    HWND subtitleLabel_ = nullptr;
    HWND secFolder_ = nullptr;
    HWND pathLabel_ = nullptr;
    HWND folderHint_ = nullptr;
    HWND btnBrowse_ = nullptr;
    HWND secOptions_ = nullptr;
    HWND chkShortcut_ = nullptr;
    HWND chkAutostart_ = nullptr;
    HWND chkLaunch_ = nullptr;
    HWND statusLabel_ = nullptr;
    HWND btnInstall_ = nullptr;
    HWND btnCancel_ = nullptr;
    HICON headerIcon_ = nullptr;
    HFONT titleFont_ = nullptr;
    HFONT sectionFont_ = nullptr;
    HFONT bodyFont_ = nullptr;
    HFONT smallFont_ = nullptr;
    HFONT buttonBoldFont_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    HBRUSH cardBrush_ = nullptr;
    HBRUSH pathWellBrush_ = nullptr;
    HBRUSH footerBrush_ = nullptr;
};

SetupOptions ParseSetupArgs() {
    SetupOptions opts;
    opts.installDir = DefaultInstallDir();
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
        } else if (a == L"--screenshot" && i + 1 < argc) {
            opts.screenshotPath = argv[++i];
        }
    }
    LocalFree(argv);
    return opts;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    const SetupOptions opts = ParseSetupArgs();
    int rc = 0;
    if (opts.silent) {
        std::wstring err;
        const bool ok = PerformInstall(
            hInstance,
            opts.installDir,
            !opts.noShortcuts,
            false,
            !opts.noShortcuts,
            opts.relaunch,
            opts.waitPid,
            err);
        rc = ok ? 0 : 1;
    } else {
        SetupDialog dlg(hInstance, opts);
        rc = dlg.Run();
    }

    CoUninitialize();
    return rc;
}
