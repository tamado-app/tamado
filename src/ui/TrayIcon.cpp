#include "ui/TrayIcon.h"

#include "app/I18n.h"

namespace tamado {

TrayIcon::~TrayIcon() {
    Destroy();
}

bool TrayIcon::Create(HWND ownerHwnd, UINT callbackMessage) {
    if (!ownerHwnd || added_) return false;

    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = ownerHwnd;
    nid_.uID = 1;
    nid_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid_.uCallbackMessage = callbackMessage;
    nid_.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
    wcscpy_s(nid_.szTip, L"Tamado");

    added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    return added_;
}

void TrayIcon::Destroy() {
    if (added_) {
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        added_ = false;
    }
}

void TrayIcon::ShowNotice(const wchar_t* title, const std::wstring& text) {
    if (!added_) return;
    NOTIFYICONDATAW n = nid_;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_WARNING | NIIF_RESPECT_QUIET_TIME;
    wcsncpy_s(n.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(n.szInfo, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

UINT TrayIcon::ShowContextMenu(
    PlacementMode placement,
    ThemeStyle style,
    bool aiQuotasEnabled,
    bool openDown,
    const std::wstring& availableUpdateVersion) const {
    HMENU menu = CreatePopupMenu();
    if (!menu) return 0;

    if (!availableUpdateVersion.empty()) {
        std::wstring ver = availableUpdateVersion;
        if (ver.front() == L'v' || ver.front() == L'V') ver.erase(ver.begin());
        const std::wstring itemText = TrFmt("tray.update_available", {{"version", ver}});
        AppendMenuW(menu, MF_STRING, CmdOpenUpdate, itemText.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    AppendMenuW(menu, MF_STRING, CmdTogglePopup, Tr("tray.open_panel").c_str());
    AppendMenuW(menu, MF_STRING, CmdOpenSettings, Tr("tray.settings").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(
        menu,
        MF_STRING | (placement == PlacementMode::RightAdaptive ? MF_CHECKED : 0),
        CmdPlaceRight,
        Tr("tray.place_right").c_str());
    AppendMenuW(
        menu,
        MF_STRING | (placement == PlacementMode::LeftCorner ? MF_CHECKED : 0),
        CmdPlaceLeft,
        Tr("tray.place_left").c_str());
    AppendMenuW(
        menu,
        MF_STRING | (placement == PlacementMode::RightWithLeftFallback ? MF_CHECKED : 0),
        CmdPlaceAuto,
        Tr("tray.place_auto").c_str());

    (void)style;

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(
        menu,
        MF_STRING | (aiQuotasEnabled ? MF_CHECKED : 0),
        CmdToggleAiQuotas,
        Tr("tray.module_ai").c_str());

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CmdExportDiagnostics, Tr("tray.export_diag").c_str());
    AppendMenuW(menu, MF_STRING, CmdExit, Tr("tray.exit").c_str());

    POINT pt{};
    GetCursorPos(&pt);
    HWND host = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
                                pt.x, pt.y, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    UINT command = 0;
    if (host) {
        ShowWindow(host, SW_SHOWNOACTIVATE);
        SetForegroundWindow(host);
        command = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY |
            (openDown ? TPM_TOPALIGN : TPM_BOTTOMALIGN), pt.x, pt.y, 0, host, nullptr);
        SendMessageW(host, WM_NULL, 0, 0);
        DestroyWindow(host);
    }
    DestroyMenu(menu);
    return command;
}

} // namespace tamado
