#pragma once

#include <windows.h>
#include <shellapi.h>

#include <string>

#include "app/AppConfig.h"

namespace tamado {

class TrayIcon {
public:
    enum MenuCmd : UINT {
        CmdTogglePopup = 1001,
        CmdPlaceRight = 1002,
        CmdPlaceLeft = 1003,
        CmdPlaceAuto = 1004,
        CmdStyleHybrid = 1005,
        CmdStyleGlass = 1006,
        CmdToggleAiQuotas = 1007,
        CmdExit = 1008,
        CmdOpenSettings = 1009,
        CmdExportDiagnostics = 1010,
        CmdOpenUpdate = 1011
    };

    TrayIcon() = default;
    ~TrayIcon();

    bool Create(HWND ownerHwnd, UINT callbackMessage);
    void Destroy();
    // One Windows notification from the tray icon (settings were reset, an update failed).
    void ShowNotice(const wchar_t* title, const std::wstring& text);
    UINT ShowContextMenu(
        PlacementMode placement,
        ThemeStyle style,
        bool aiQuotasEnabled,
        bool openDown,
        const std::wstring& availableUpdateVersion = {}) const;

private:
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
};

} // namespace tamado
