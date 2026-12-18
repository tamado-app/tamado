#pragma once

#include <windows.h>
#include <shellapi.h>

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
        CmdOpenSettings = 1009
    };

    TrayIcon() = default;
    ~TrayIcon();

    bool Create(HWND ownerHwnd, UINT callbackMessage);
    void Destroy();
    UINT ShowContextMenu(PlacementMode placement, ThemeStyle style, bool aiQuotasEnabled, bool openDown) const;

private:
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
};

} // namespace tamado
