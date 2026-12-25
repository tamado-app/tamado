#include "ui/PopupWindow.h"

#include <dwmapi.h>
#include <windowsx.h>

#ifndef DWMWA_CLOAK
#define DWMWA_CLOAK 13
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <string>

#include "ai/AiQuotaLogic.h"
#include "ai/MiniJson.h"
#include "app/I18n.h"
#include "app/QuickActions.h"
#include "app/WinTheme.h"
#include "battery/BatteryRegistry.h"
#include "sensors/SensorFormat.h"
#include "ui/DesignTokens.h"

namespace tamado {

namespace {

constexpr UINT_PTR kAnimationTimer = 1;
constexpr UINT_PTR kMediaHoldTimer = 2;

constexpr wchar_t kPopupClassName[] = L"Tamado_PopupWindow";

D2D1_COLOR_F LevelColor(MetricLevel lvl, COLORREF accent) {
    switch (lvl) {
    case MetricLevel::Critical:
        return D2DColor(255, 92, 92, 0.95f);
    case MetricLevel::Warning:
        return D2DColor(255, 194, 58, 0.95f);
    case MetricLevel::Normal:
    default:
        return D2DFromColorRef(accent, 0.95f);
    }
}

bool PointInRect(POINT pt, const RECT& r) {
    return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

wchar_t BatteryCategoryGlyph(DeviceCategory cat) {
    switch (cat) {
    case DeviceCategory::Mouse:
        return L'\xE962';
    case DeviceCategory::Keyboard:
        return L'\xE765';
    case DeviceCategory::Headset:
        return L'\xE7F6';
    case DeviceCategory::Controller:
        return L'\xE7FC';
    case DeviceCategory::Other:
    default:
        return L'\xE702';
    }
}

bool TryIconIdFromGlyph(wchar_t g, icons::IconId& out) {
    switch (g) {
    case L'\xE962': out = icons::IconId::Mouse; return true;
    case L'\xE765': out = icons::IconId::Keyboard; return true;
    case L'\xE7F6': out = icons::IconId::Headphones; return true;
    case L'\xE7F5': out = icons::IconId::Speaker; return true;
    case L'\xE7FC': out = icons::IconId::Gamepad; return true;
    case L'\xE702': out = icons::IconId::Bluetooth; return true;
    case L'\xE85A': out = icons::IconId::BatteryCharging; return true;
    case L'\xE83F': out = icons::IconId::BatteryFull; return true;
    case L'\xE713': out = icons::IconId::Settings; return true;
    case L'\xE72C': out = icons::IconId::Refresh; return true;
    case L'\xE706': out = icons::IconId::Brightness; return true;
    case L'\xE74F': out = icons::IconId::VolumeMute; return true;
    case L'\xE767': out = icons::IconId::VolumeHigh; return true;
    case L'\xE70E': out = icons::IconId::ChevronUp; return true;
    case L'\xE70D': out = icons::IconId::ChevronDown; return true;
    case L'\xEC54': out = icons::IconId::MicOff; return true;
    case L'\xE720': out = icons::IconId::Mic; return true;
    case L'\xE8D6': out = icons::IconId::Music; return true;
    case L'\xE892': out = icons::IconId::SkipBack; return true;
    case L'\xE768': out = icons::IconId::Play; return true;
    case L'\xE769': out = icons::IconId::Pause; return true;
    case L'\xE893': out = icons::IconId::SkipForward; return true;
    case L'\xE945': out = icons::IconId::PowerMax; return true;
    case L'\xE7F4': out = icons::IconId::DisplayAwake; return true;
    case L'\xE708': out = icons::IconId::KeepAwake; return true;
    case L'\xE9E9': out = icons::IconId::Sliders; return true;
    case L'\xE8A7': out = icons::IconId::AppRocket; return true;
    case L'\xE73E': out = icons::IconId::Check; return true;
    case L'\xE711': out = icons::IconId::Close; return true;
    case L'\xE734': out = icons::IconId::AppStar; return true;
    case L'\xED1A': out = icons::IconId::EyeOff; return true;
    case L'\xE7B3': out = icons::IconId::Pin; return true;
    case L'\xE916': out = icons::IconId::Timer; return true;
    default: return false;
    }
}

std::wstring ProviderIdentity(const AiProviderSnapshot& provider) {
    return std::wstring(provider.providerId.begin(),provider.providerId.end()) + L":" +
           std::wstring(provider.accountId.begin(),provider.accountId.end());
}

icons::IconId IconForQuickSlot(const PopupQuickSlot& slot, bool micMuted, bool masterMuted,
                               PowerModePreset powerMode, KeepAwakeMode keepAwake = KeepAwakeMode::Off) {
    switch (slot.type) {
    case QuickActionType::KeepDisplay:     return icons::IconId::DisplayAwake;
    case QuickActionType::KeepAwake:
        return keepAwake == KeepAwakeMode::DisplayAndSystem ? icons::IconId::DisplayAwake : icons::IconId::KeepAwake;
    case QuickActionType::PowerMode:
        return powerMode == PowerModePreset::Quiet ? icons::IconId::PowerQuiet
             : powerMode == PowerModePreset::Performance ? icons::IconId::PowerMax
                                                         : icons::IconId::PowerBalanced;
    case QuickActionType::MicToggle:       return micMuted ? icons::IconId::MicOff : icons::IconId::Mic;
    case QuickActionType::MuteToggle:      return masterMuted ? icons::IconId::VolumeMute : icons::IconId::VolumeHigh;
    case QuickActionType::WinSound:        return icons::IconId::Sliders;
    case QuickActionType::WinBluetooth:    return icons::IconId::Bluetooth;
    case QuickActionType::WinDisplay:      return icons::IconId::DisplayAwake;
    case QuickActionType::WinNetwork:      return icons::IconId::Wifi;
    case QuickActionType::WinPower:        return icons::IconId::PowerSettings;
    case QuickActionType::WinCamera:       return icons::IconId::Camera;
    case QuickActionType::TaskManager:     return icons::IconId::TaskManager;
    case QuickActionType::Screenshot:      return icons::IconId::Screenshot;
    case QuickActionType::ScreenRecord:    return icons::IconId::AppVideo;
    case QuickActionType::BluetoothToggle: return icons::IconId::Bluetooth;
    case QuickActionType::WifiToggle:      return icons::IconId::Wifi;
    case QuickActionType::FocusTimer:      return icons::IconId::Timer;
    case QuickActionType::CustomApp:
        return slot.iconKey.empty() ? icons::IconId::AppRocket
                                    : icons::IconIdFromKey(slot.iconKey, icons::IconId::AppRocket);
    case QuickActionType::None:
    default:
        return icons::IconId::EyeOff;
    }
}

bool MatchesProvider(const std::wstring& target,const AiProviderSnapshot& provider) {
    const auto id=ProviderIdentity(provider);
    return target.empty() || target==id || target.starts_with(id+L":") ||
           target==std::wstring(provider.providerId.begin(),provider.providerId.end());
}
} // namespace

PopupWindow::~PopupWindow() {
    Destroy();
}

bool PopupWindow::Create(
    HINSTANCE hInstance,
    RendererMode rendererMode,
    ThemeStyle themeStyle,
    bool releaseResourcesOnHide,
    PopupActions actions) {
    rendererMode_ = rendererMode;
    themeStyle_ = themeStyle;
    releaseResourcesOnHide_ = releaseResourcesOnHide;
    actions_ = std::move(actions);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &PopupWindow::WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPopupClassName;
    RegisterClassExW(&wc);

    DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    if (rendererMode_ != RendererMode::GdiOnly) {
        exStyle |= WS_EX_NOREDIRECTIONBITMAP;
    }

    hwnd_ = CreateWindowExW(
        exStyle,
        kPopupClassName,
        L"Tamado",
        WS_POPUP | WS_THICKFRAME,
        0, 0, width_, height_,
        nullptr,
        nullptr,
        hInstance,
        this);

    if (!hwnd_) return false;
    tooltip_.Create(hInstance);
    PopoverCallbacks pcb;
    pcb.onSelectOutput = [this](const std::wstring& id) {
        if (actions_.onSelectOutput) actions_.onSelectOutput(id);
    };
    pcb.onSelectInput = [this](const std::wstring& id) {
        if (actions_.onSelectInput) actions_.onSelectInput(id);
    };
    pcb.onSetAppVolume = [this](uint32_t pid, float v) {
        for (auto& s : audio_.sessions) {
            if (s.pid == pid) {
                s.volume = v;
                if (v > 0.005f) s.muted = false;
                break;
            }
        }
        if (actions_.onSetAppVolume) actions_.onSetAppVolume(pid, v);
    };
    pcb.onToggleAppMute = [this](uint32_t pid) {
        for (auto& s : audio_.sessions) {
            if (s.pid == pid) { s.muted = !s.muted; break; }
        }
        if (actions_.onToggleAppMute) actions_.onToggleAppMute(pid);
    };
    pcb.onPinBatteryFirst = [this](const std::wstring& id) {
        if (actions_.onPinBatteryFirst) actions_.onPinBatteryFirst(id);
    };
    pcb.onToggleBatteryInCapsule = [this](const std::wstring& id) {
        if (actions_.onToggleBatteryInCapsule) actions_.onToggleBatteryInCapsule(id);
    };
    pcb.onHideBattery = [this](const std::wstring& id) {
        if (actions_.onHideBattery) actions_.onHideBattery(id);
    };
    pcb.onForgetBattery = [this](const std::wstring& id) {
        if (actions_.onForgetBattery) actions_.onForgetBattery(id);
    };
    pcb.onRenameBattery = [this](const std::wstring& id, const std::wstring& name) {
        if (actions_.onRenameBattery) actions_.onRenameBattery(id, name);
    };
    pcb.onResetBatteryForecast = [this](const std::wstring& key) {
        if (actions_.onResetBatteryForecast) actions_.onResetBatteryForecast(key);
    };
    pcb.onRefreshBatteries = [this]() {
        if (actions_.onRefreshBatteries) actions_.onRefreshBatteries();
    };
    pcb.onPinAiInCapsule = [this](const std::string& pid) {
        if (actions_.onPinAiInCapsule) actions_.onPinAiInCapsule(pid);
    };
    pcb.onRefreshAiQuotas = [this]() {
        if (actions_.onRefreshAiQuotas) actions_.onRefreshAiQuotas();
    };
    pcb.onSetupAiProvider = [this](const std::string& pid) {
        if (actions_.onSetupAiProvider) actions_.onSetupAiProvider(pid);
    };
    pcb.onSelectKeepAwake = [this](KeepAwakeMode mode, int mins) {
        if (mode == KeepAwakeMode::DisplayAndSystem) keepAwakeIncludeDisplay_ = true;
        else if (mode == KeepAwakeMode::SystemOnly) keepAwakeIncludeDisplay_ = false;
        if (actions_.onSetKeepAwakeTimed) actions_.onSetKeepAwakeTimed(mode, mins);
        else if (actions_.onSetKeepAwake) actions_.onSetKeepAwake(mode);
    };
    pcb.onToggleKeepAwakeDisplay = [this](bool includeDisplay) {
        keepAwakeIncludeDisplay_ = includeDisplay;
        if (keepAwake_ != KeepAwakeMode::Off) {
            const KeepAwakeMode nextMode = includeDisplay ? KeepAwakeMode::DisplayAndSystem : KeepAwakeMode::SystemOnly;
            int remMins = 0;
            if (keepAwakeExpiresAtSec_ > 0) {
                const auto now = static_cast<int64_t>(std::time(nullptr));
                const int64_t remSec = keepAwakeExpiresAtSec_ - now;
                remMins = remSec > 0 ? std::max(1, static_cast<int>((remSec + 59) / 60)) : 1;
            }
            if (actions_.onSetKeepAwakeTimed) actions_.onSetKeepAwakeTimed(nextMode, remMins);
            else if (actions_.onSetKeepAwake) actions_.onSetKeepAwake(nextMode);
        }
    };
    pcb.onToggleKeepAwakeInCapsule = [this](bool show) {
        keepAwakeShowInCapsule_ = show;
        if (actions_.onToggleKeepAwakeInCapsule) actions_.onToggleKeepAwakeInCapsule(show);
    };
    pcb.onChangeKeepAwakeCustomMinutes = [this](int mins) {
        keepAwakeCustomMinutes_ = std::clamp(mins, 15, 720);
        if (actions_.onChangeKeepAwakeCustomMinutes) actions_.onChangeKeepAwakeCustomMinutes(keepAwakeCustomMinutes_);
    };
    pcb.onStartFocusWork = [this](int mins) {
        if (actions_.onStartFocusWork) actions_.onStartFocusWork(mins);
    };
    pcb.onStartFocusBreak = [this](int mins) {
        if (actions_.onStartFocusBreak) actions_.onStartFocusBreak(mins);
    };
    pcb.onToggleFocusPause = [this]() {
        if (actions_.onToggleFocusPause) actions_.onToggleFocusPause();
    };
    pcb.onExtendFocus = [this](int mins) {
        if (actions_.onExtendFocus) actions_.onExtendFocus(mins);
    };
    pcb.onStopFocus = [this]() {
        if (actions_.onStopFocus) actions_.onStopFocus();
    };
    pcb.onToggleFocusInCapsule = [this](bool show) {
        focusShowInCapsule_ = show;
        if (actions_.onToggleFocusInCapsule) actions_.onToggleFocusInCapsule(show);
    };
    pcb.onChangeFocusCustomMinutes = [this](int mins) {
        focusCustomMinutes_ = std::clamp(mins, 5, 180);
        if (actions_.onChangeFocusCustomMinutes) actions_.onChangeFocusCustomMinutes(focusCustomMinutes_);
    };
    pcb.onSetFocusSoundMode = [this](FocusSoundMode mode) {
        focusSoundMode_ = mode;
        if (actions_.onSetFocusSoundMode) actions_.onSetFocusSoundMode(mode);
    };
    pcb.onDismiss = [this](bool hideParentToo) {
        if (actions_.onMixerExpandedChanged) actions_.onMixerExpandedChanged(false);
        NotifyTopProcessesInterest();
        if (hideParentToo && visible_ && !inContextMenu_) {
            lastAutoHideMs_ = GetTickCount64();
            Hide();
        } else if (visible_) {
            Render();
        }
    };
    popover_.Create(hInstance, hwnd_, releaseResourcesOnHide_, std::move(pcb));
    RefreshTheme();
    return true;
}

void PopupWindow::Destroy() {
    popover_.Destroy();
    tooltip_.Destroy();
    outlineWidth_=outlineHeight_=outlineDpi_=0;
    Hide();
    d2dSurface_.Release();
    softCanvas_.Release();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    visible_ = false;
}

void PopupWindow::ApplySettings(const UserConfig& config) {
    themeStyle_ = config.themeStyle;
    appearance_ = config.appearance;
    settings_ = config.popup;
    iconPack_ = config.capsule.iconPack;
    softCanvas_.SetFontFamily(appearance_.fontFamily);
    customButtons_ = config.customButtons;
    quickSlots_ = config.quickSlots;
    hiddenCapsuleBatteryIds_ = config.hiddenCapsuleBatteryIds;
    batteryPriorityIds_ = config.batteryPriorityIds;
    batteryLowThreshold_ = std::clamp(config.batteryLowThreshold, 5, 50);
    capsuleQuotaProvider_ = config.capsuleQuotaProvider;
    keepAwakeShowInCapsule_ = config.keepAwakeShowInCapsule;
    keepAwakeCustomMinutes_ = std::clamp(config.keepAwakeCustomMinutes, 15, 720);
    focusShowInCapsule_ = config.focusShowInCapsule;
    focusCustomMinutes_ = std::clamp(config.focusCustomMinutes, 5, 180);
    focusSoundMode_ = config.focusSoundMode;
    RelayoutWindowHeight();
    RefreshTheme();
}

void PopupWindow::PreviewTint(int percent) {
    if (appearance_.tintPercent == percent) return;
    appearance_.tintPercent = percent;
    // Do not call ApplyPopupWindowStyle on every drag pixel: WCA blur is already active,
    // and FillGlassShell smoothly spans the entire 0..100% density range without DWM stutter.
    Render();
}

void PopupWindow::PreviewWidth(int widthDip) {
    const int clamped = std::clamp(widthDip, 330, 420);
    if (settings_.widthDip == clamped) return;
    settings_.widthDip = clamped;
    if (visible_) {
        RelayoutWindowHeight(false);
        Render();
    }
}

PopoverState PopupWindow::BuildPopoverState(const std::wstring& targetId, const std::wstring& sysMetric) const {
    PopoverState st;
    st.sensors = sensors_;
    st.audio = audio_;
    st.batteries = batteries_;
    st.aiQuotas = aiQuotas_;
    st.hiddenCapsuleBatteryIds = hiddenCapsuleBatteryIds_;
    st.capsuleQuotaProvider = capsuleQuotaProvider_;
    st.targetId = targetId;
    st.systemFocusMetric = sysMetric;
    st.keepAwakeMode = keepAwake_;
    st.keepAwakeIncludeDisplay = (keepAwake_ == KeepAwakeMode::DisplayAndSystem)
        ? true
        : (keepAwake_ == KeepAwakeMode::SystemOnly ? false : keepAwakeIncludeDisplay_);
    st.keepAwakeExpiresAtSec = keepAwakeExpiresAtSec_;
    st.keepAwakeShowInCapsule = keepAwakeShowInCapsule_;
    st.keepAwakeCustomMinutes = keepAwakeCustomMinutes_;
    st.focus = focus_;
    st.focusShowInCapsule = focusShowInCapsule_;
    st.focusCustomMinutes = focusCustomMinutes_;
    st.focusSoundMode = focusSoundMode_;
    return st;
}

void PopupWindow::OpenPopover(PopoverKind kind, const RECT& anchorClient, const std::wstring& targetId, const std::wstring& sysMetric) {
    if (!hwnd_ || !visible_ || kind == PopoverKind::None) return;
    tooltip_.Hide();
    const bool wasMixer = IsMixerExpanded();
    RECT popupScreen{};
    GetWindowRect(hwnd_, &popupScreen);
    RECT anchorScreen = anchorClient;
    if (IsRectEmpty(&anchorScreen)) {
        anchorScreen = RECT{DipToPx(12, dpi_), DipToPx(48, dpi_), width_ - DipToPx(12, dpi_), DipToPx(84, dpi_)};
    } else {
        OffsetRect(&anchorScreen, 0, -scrollOffset_);
    }
    POINT tl{anchorScreen.left, anchorScreen.top};
    POINT br{anchorScreen.right, anchorScreen.bottom};
    ClientToScreen(hwnd_, &tl);
    ClientToScreen(hwnd_, &br);
    anchorScreen = RECT{tl.x, tl.y, br.x, br.y};

    RECT mon{lastMonitorRect_.left, lastMonitorRect_.top, lastMonitorRect_.right, lastMonitorRect_.bottom};
    if (IsRectEmpty(&mon)) {
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi)) {
            mon = mi.rcWork;
        } else {
            mon = RECT{0, 0, 1920, 1080};
        }
    }
    popover_.Configure(themeStyle_, appearance_, iconPack_, dark_, IsHighContrastEnabled(), accent_);
    popover_.Show(kind, BuildPopoverState(targetId, sysMetric), anchorScreen, popupScreen, mon, dpi_);
    const bool nowMixer = IsMixerExpanded();
    if (wasMixer != nowMixer && actions_.onMixerExpandedChanged) {
        actions_.onMixerExpandedChanged(nowMixer);
    }
    NotifyTopProcessesInterest();
    Render();
}

void PopupWindow::ClosePopover() {
    if (!popover_.IsVisible()) return;
    const bool wasMixer = IsMixerExpanded();
    popover_.Hide(false);
    if (wasMixer && actions_.onMixerExpandedChanged) {
        actions_.onMixerExpandedChanged(false);
    }
    NotifyTopProcessesInterest();
    if (visible_) Render();
}

void PopupWindow::SetMixerExpanded(bool expanded) {
    const bool isOpen = IsMixerExpanded();
    if (isOpen == expanded) return;
    if (expanded) {
        OpenPopover(PopoverKind::MixerMenu, mixerAnchorRect_);
    } else {
        ClosePopover();
    }
}

bool PopupWindow::FindTargetRect(const wchar_t* tag, RECT& outRect) const {
    if (!tag || !*tag) return false;
    if (wcscmp(tag, L"keep_awake") == 0) {
        for (const auto& t : targets_) {
            if (t.kind == HitKind::KeepSystem && !IsRectEmpty(&t.rect)) {
                outRect = t.rect;
                return true;
            }
            if (t.kind == HitKind::QuickSlot && !IsRectEmpty(&t.rect)) {
                const size_t idx = static_cast<size_t>(_wtoi(t.payload.c_str()));
                if (idx < quickSlots_.size() && quickSlots_[idx].type == QuickActionType::KeepAwake) {
                    outRect = t.rect;
                    return true;
                }
            }
        }
        return false;
    }
    if (wcscmp(tag, L"focus") == 0) {
        for (const auto& t : targets_) {
            if (t.kind == HitKind::QuickSlot && !IsRectEmpty(&t.rect)) {
                const size_t idx = static_cast<size_t>(_wtoi(t.payload.c_str()));
                if (idx < quickSlots_.size() && quickSlots_[idx].type == QuickActionType::FocusTimer) {
                    outRect = t.rect;
                    return true;
                }
            }
        }
        return false;
    }
    if (wcscmp(tag, L"power_mode") == 0) {
        for (const auto& t : targets_) {
            if (t.kind == HitKind::CyclePowerMode && !IsRectEmpty(&t.rect)) {
                outRect = t.rect;
                return true;
            }
            if (t.kind == HitKind::QuickSlot && !IsRectEmpty(&t.rect)) {
                const size_t idx = static_cast<size_t>(_wtoi(t.payload.c_str()));
                if (idx < quickSlots_.size() && quickSlots_[idx].type == QuickActionType::PowerMode) {
                    outRect = t.rect;
                    return true;
                }
            }
        }
        return false;
    }
    HitKind wanted = HitKind::None;
    if (wcscmp(tag, L"output") == 0) wanted = HitKind::OpenOutputMenu;
    else if (wcscmp(tag, L"mic") == 0) wanted = HitKind::OpenMicMenu;
    else if (wcscmp(tag, L"mixer") == 0) wanted = HitKind::ToggleMixer;
    else if (wcscmp(tag, L"device") == 0) wanted = HitKind::SelectDevice;
    else if (wcscmp(tag, L"ai") == 0) wanted = HitKind::SelectProvider;
    else if (wcscmp(tag, L"system") == 0) wanted = HitKind::SystemMetric;
    else if (wcscmp(tag, L"volume_slider") == 0) wanted = HitKind::VolumeSlider;
    else if (wcscmp(tag, L"quick_slot") == 0) wanted = HitKind::QuickSlot;
    if (wanted == HitKind::None) return false;
    for (const auto& t : targets_) {
        if (t.kind == wanted && !IsRectEmpty(&t.rect)) {
            outRect = t.rect;
            return true;
        }
    }
    return false;
}

void PopupWindow::UpdateState(
    const SystemSensorsSnapshot& sensors,
    const AudioSnapshot& audio,
    const MediaSnapshot& media,
    const BatterySnapshot& batteries,
    bool showBatteries,
    const AiQuotaSnapshot& aiQuotas,
    bool showAiQuotas,
    KeepAwakeMode keepAwake,
    const CameraSnapshot& camera,
    const LaptopPowerInfo& laptopPower,
    int64_t keepAwakeExpiresAtSec,
    const RadioSnapshot& radios,
    const FocusSnapshot& focus) {
    auto batSig = [](bool show, const BatterySnapshot& snap) {
        size_t shownCnt = 0;
        size_t partsCnt = 0;
        if (show) {
            for (const auto& d : snap.devices) {
                if (d.percent < 0) continue;
                ++shownCnt;
                if (d.isConnected && (!d.partList.empty() || !d.parts.empty())) ++partsCnt;
            }
        }
        return std::pair<size_t, size_t>{shownCnt, partsCnt};
    };
    const auto oldBatRows = batSig(showBatteries_, batteries_);
    const auto newBatRows = batSig(showBatteries, batteries);
    const size_t oldAiH = aiQuotas_.providers.size();
    const size_t newAiH = aiQuotas.providers.size();
    const bool oldHasBright = settings_.brightnessSlider && laptopPower_.hasBattery && laptopPower_.brightnessPercent >= 0;
    const bool newHasBright = settings_.brightnessSlider && laptopPower.hasBattery && laptopPower.brightnessPercent >= 0;
    const bool oldMediaVisible = media_.hasSession;

    // Media hold & smooth cover crossfade: prevent popup height jump during brief track-switch gaps.
    MediaSnapshot effectiveMedia = media;
    if (media.hasSession) {
        if (mediaHoldTimerActive_ && hwnd_) {
            KillTimer(hwnd_, kMediaHoldTimer);
            mediaHoldTimerActive_ = false;
        }
        mediaHoldUntilMs_ = 0;
        const bool artChanged =
            visible_ && MotionEnabled() &&
            media_.hasArt && !media_.artPbgra.empty() &&
            (!media.hasArt || media.artWidth != media_.artWidth || media.artHeight != media_.artHeight ||
             media.artPbgra != media_.artPbgra);
        if (artChanged) {
            prevMediaArtPbgra_ = media_.artPbgra;
            prevMediaArtW_ = media_.artWidth;
            prevMediaArtH_ = media_.artHeight;
            mediaArtFade_ = {0.0f, 1.0f, GetTickCount64(), 220, 0.0f};
        }
    } else if (visible_ && media_.hasSession && mediaHoldDurationMs_ > 0) {
        effectiveMedia = media_;
        effectiveMedia.isPlaying = false;
        if (mediaHoldUntilMs_ == 0) {
            mediaHoldUntilMs_ = GetTickCount64() + mediaHoldDurationMs_;
            if (hwnd_) {
                mediaHoldTimerActive_ = SetTimer(hwnd_, kMediaHoldTimer,
                    static_cast<UINT>(mediaHoldDurationMs_ + 30ULL), nullptr) != 0;
            }
        }
    } else {
        if (mediaHoldTimerActive_ && hwnd_) {
            KillTimer(hwnd_, kMediaHoldTimer);
            mediaHoldTimerActive_ = false;
        }
        mediaHoldUntilMs_ = 0;
        prevMediaArtPbgra_.clear();
        mediaArtFade_ = {};
    }

    const bool heightChanged =
        (oldMediaVisible != effectiveMedia.hasSession) ||
        (showBatteries_ != showBatteries) ||
        (oldBatRows != newBatRows) ||
        (showAiQuotas_ != showAiQuotas) ||
        (oldAiH != newAiH) ||
        (oldHasBright != newHasBright);

    const float draggedVolume = audio_.masterVolume;
    const bool draggedMuted = audio_.masterMuted;
    const int draggedBrightness = laptopPower_.brightnessPercent;
    sensors_ = sensors;
    audio_ = audio;
    if (draggingSlider_) {
        audio_.masterVolume = draggedVolume;
        audio_.masterMuted = draggedMuted;
    }
    media_ = std::move(effectiveMedia);
    batteries_ = batteries;
    showBatteries_ = showBatteries;
    aiQuotas_ = aiQuotas;
    showAiQuotas_ = showAiQuotas;
    keepAwake_ = keepAwake;
    if (keepAwake_ == KeepAwakeMode::DisplayAndSystem) keepAwakeIncludeDisplay_ = true;
    else if (keepAwake_ == KeepAwakeMode::SystemOnly) keepAwakeIncludeDisplay_ = false;
    keepAwakeExpiresAtSec_ = keepAwakeExpiresAtSec;
    camera_ = camera;
    laptopPower_ = laptopPower;
    radios_ = radios;
    focus_ = focus;
    if (draggingBrightness_) {
        laptopPower_.brightnessPercent = draggedBrightness;
    }

    if (visible_) {
        if (heightChanged || devicesExpanded_ || aiExpanded_) {
            RelayoutWindowHeight();
        }
        if (popover_.IsVisible()) {
            popover_.UpdateState(BuildPopoverState(popover_.TargetId()));
        }
        Render();
    }
}

void PopupWindow::RefreshLiquidGlassBackdrop(const RectI& screenRect) {
    liquidBackdropValid_ = false;
    liquidBgPbgra_.clear();
    liquidBgW_ = 0;
    liquidBgH_ = 0;
    const bool wantsCapture = (themeStyle_ == ThemeStyle::LiquidGlass || themeStyle_ == ThemeStyle::LiquidGlassLite);
    if (!wantsCapture || !IsTransparencyEnabled() ||
        IsHighContrastEnabled() || appearance_.backdrop == BackdropType::Solid) {
        return;
    }
    RECT rc{screenRect.left, screenRect.top, screenRect.right, screenRect.bottom};
    std::vector<uint8_t> raw;
    int rw = 0, rh = 0;
    if (!SoftD2DCanvas::CaptureScreenRegionBgra(rc, raw, rw, rh)) {
        return;
    }
    if (themeStyle_ == ThemeStyle::LiquidGlass) {
        const auto pal = design::ResolvePalette(ThemeStyle::LiquidGlass, dark_, false, accent_);
        const float cornerPx = static_cast<float>(DipToPx(8, dpi_));
        const float refPx = pal.surface.refractionPx * static_cast<float>(dpi_) / 96.0f;
        if (SoftD2DCanvas::BuildLiquidGlassBackdrop(raw.data(), rw, rh, cornerPx, refPx,
                                                    pal.surface.vibrancyBoost, dark_, liquidBgPbgra_)) {
            liquidBgW_ = rw;
            liquidBgH_ = rh;
            liquidBackdropValid_ = true;
        }
    } else {
        // Quiet Glass (LiquidGlassLite): silky neutral Gaussian blur without Microsoft's grey luminosity lift
        // or the Windows 11 24H2 WCA-on-WS_THICKFRAME opaque-frame bug.
        const int blurR = std::max(6, DipToPx(8, dpi_) / 2);
        if (SoftD2DCanvas::BuildQuietGlassBackdrop(raw.data(), rw, rh, blurR, liquidBgPbgra_, dark_)) {
            liquidBgW_ = rw;
            liquidBgH_ = rh;
            liquidBackdropValid_ = true;
        }
    }
}

void PopupWindow::SetAvailableUpdateVersion(const std::wstring& version) {
    std::wstring clean = version;
    if (!clean.empty() && (clean.front() == L'v' || clean.front() == L'V')) {
        clean.erase(clean.begin());
    }
    if (availableUpdateVersion_ == clean) return;
    availableUpdateVersion_ = std::move(clean);
    if (visible_) Render();
}

void PopupWindow::RefreshTheme() {
    if (!hwnd_) return;
    systemMotion_ = SystemAllowsAnimations();
    dark_ = ResolveDarkMode(appearance_.theme);
    accent_ = ResolveAccent(appearance_.accent, dark_, appearance_.customAccentRgb);
    if (!MotionEnabled() && animationTimer_) {
        entrance_ = {};
        transitions_.clear();
        numberTransitions_.clear();
        PositionWindow(SWP_NOACTIVATE);
    }
    const bool wantsCapture = (themeStyle_ == ThemeStyle::LiquidGlass || themeStyle_ == ThemeStyle::LiquidGlassLite);
    if (!wantsCapture) {
        liquidBackdropValid_ = false;
        liquidBgPbgra_.clear();
        liquidBgW_ = liquidBgH_ = 0;
    } else if (visible_ && IsTransparencyEnabled() &&
               !IsHighContrastEnabled() && appearance_.backdrop != BackdropType::Solid) {
        // Live switch between styles/themes while popup is open: cloak briefly to capture clean background.
        RECT curRc{};
        if (GetWindowRect(hwnd_, &curRc) && !IsRectEmpty(&curRc)) {
            BOOL cloak = TRUE;
            DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
            DwmFlush();
            RefreshLiquidGlassBackdrop({curRc.left, curRc.top, curRc.right, curRc.bottom});
            useBackdrop_ = ApplyPopupWindowStyle(hwnd_, dark_, IsTransparencyEnabled(),
                                                 IsHighContrastEnabled(), appearance_.backdrop,
                                                 themeStyle_, appearance_.tintPercent, liquidBackdropValid_);
            tooltip_.Configure(themeStyle_, dark_, IsHighContrastEnabled(), accent_,
                               appearance_.fontFamily, appearance_.animate, appearance_.textScale);
            popover_.Configure(themeStyle_, appearance_, iconPack_, dark_, IsHighContrastEnabled(), accent_);
            Render();
            DwmFlush();
            cloak = FALSE;
            DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
            return;
        }
    }
    useBackdrop_ = ApplyPopupWindowStyle(hwnd_, dark_, IsTransparencyEnabled(),
                                         IsHighContrastEnabled(), appearance_.backdrop,
                                         themeStyle_, appearance_.tintPercent, liquidBackdropValid_);
    tooltip_.Configure(themeStyle_, dark_, IsHighContrastEnabled(), accent_,
                       appearance_.fontFamily, appearance_.animate, appearance_.textScale);
    popover_.Configure(themeStyle_, appearance_, iconPack_, dark_, IsHighContrastEnabled(), accent_);
    if (visible_) {
        Render();
    }
}

void PopupWindow::NavigateTo(const PanelTarget& target) {
    activeTarget_ = target;
    std::wstring sectionName = Tr("popup.section.summary");
    switch(target.section) {
    case PanelSection::Audio: sectionName=Tr("popup.section.audio"); break;
    case PanelSection::Media: sectionName=Tr("popup.section.media"); break;
    case PanelSection::Devices: sectionName=Tr("popup.section.devices"); break;
    case PanelSection::AiQuotas: sectionName=Tr("popup.section.ai"); break;
    case PanelSection::System: sectionName=Tr("popup.section.system"); break;
    case PanelSection::Focus: sectionName=Tr("popup.section.focus"); break;
    case PanelSection::KeepAwake: sectionName=Tr("popup.section.keep_awake"); break;
    default: break;
    }
    if(hwnd_) SetWindowTextW(hwnd_,(std::wstring(L"Tamado · ")+sectionName).c_str());
    if (target.section == PanelSection::Summary) {
        devicesExpanded_ = false;
        aiExpanded_ = false;
        ClosePopover();
    }
    if (target.section == PanelSection::AiQuotas && !target.id.empty() && std::none_of(aiQuotas_.providers.begin(),aiQuotas_.providers.end(),[&](const auto& p) { return MatchesProvider(target.id,p); })) activeTarget_.id.clear();
    if (target.section == PanelSection::Devices) devicesExpanded_ = true;
    if (target.section == PanelSection::AiQuotas) aiExpanded_ = true;
    RelayoutWindowHeight();
    Render();
    if (target.section == PanelSection::Focus) {
        ScrollTo(0);
        const RECT fallback{width_ / 2 - DipToPx(24, dpi_), viewportHeight_ - DipToPx(44, dpi_),
                            width_ / 2 + DipToPx(24, dpi_), viewportHeight_ - DipToPx(10, dpi_)};
        OpenPopover(PopoverKind::FocusMenu, IsRectEmpty(&focusAnchorRect_) ? fallback : focusAnchorRect_);
        return;
    }
    if (target.section == PanelSection::KeepAwake) {
        ScrollTo(0);
        const RECT fallback{DipToPx(16, dpi_), viewportHeight_ - DipToPx(44, dpi_),
                            DipToPx(72, dpi_), viewportHeight_ - DipToPx(10, dpi_)};
        OpenPopover(PopoverKind::KeepAwakeMenu, IsRectEmpty(&keepSystemAnchorRect_) ? fallback : keepSystemAnchorRect_);
        return;
    }
    if (target.section == PanelSection::Summary || target.section == PanelSection::System) ScrollTo(0);
    else {
        const auto item = itemOffsets_.find(target.id);
        const auto section = sectionOffsets_.find(target.section);
        if (!target.id.empty() && item != itemOffsets_.end()) ScrollTo(item->second - DipToPx(12, dpi_));
        else if (section != sectionOffsets_.end()) ScrollTo(section->second - DipToPx(12, dpi_));
    }
}
void PopupWindow::RelayoutWindowHeight(bool recaptureBackdrop) {
    if (!hwnd_ || !visible_ || !hasLastAnchor_) return;
    const int targetWidthDip = std::clamp(settings_.widthDip, 330, 420);
    const int newW = std::min(DipToPx(targetWidthDip, dpi_), lastMonitorRect_.Width() - DipToPx(16, dpi_));
    const int prevW = width_;
    width_ = newW;
    const int newH = ComputeDesiredHeightPx();
    if (newW == prevW && newH == height_) return;
    height_ = newH;
    UpdateViewport();
    const bool wantsCapture = (themeStyle_ == ThemeStyle::LiquidGlass || themeStyle_ == ThemeStyle::LiquidGlassLite);
    if (wantsCapture && (width_ != liquidBgW_ || viewportHeight_ != liquidBgH_)) {
        if (recaptureBackdrop && IsTransparencyEnabled() && !IsHighContrastEnabled() &&
            appearance_.backdrop != BackdropType::Solid) {
            const int gap = DipToPx(8, dpi_);
            const RectI targetRect = ComputePopupRect(lastCapsuleRect_, lastMonitorRect_, width_, viewportHeight_, gap);
            BOOL cloak = TRUE;
            DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
            DwmFlush();
            RefreshLiquidGlassBackdrop(targetRect);
            useBackdrop_ = ApplyPopupWindowStyle(hwnd_, dark_, IsTransparencyEnabled(),
                                                 IsHighContrastEnabled(), appearance_.backdrop,
                                                 themeStyle_, appearance_.tintPercent, liquidBackdropValid_);
            PositionWindow(SWP_NOACTIVATE);
            Render();
            DwmFlush();
            cloak = FALSE;
            DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
            return;
        }
        // Live drag resize (PreviewWidth): switch smoothly to official live DWM Acrylic while dragging.
        liquidBackdropValid_ = false;
        liquidBgPbgra_.clear();
        liquidBgW_ = liquidBgH_ = 0;
        useBackdrop_ = ApplyPopupWindowStyle(hwnd_, dark_, IsTransparencyEnabled(),
                                             IsHighContrastEnabled(), appearance_.backdrop,
                                             themeStyle_, appearance_.tintPercent, false);
    }
    PositionWindow(SWP_NOACTIVATE);
}

void PopupWindow::ShowAt(const RectI& capsuleRect, const RectI& monitorRect, int dpi, bool activateWindow) {
    if (!hwnd_) return;
    const bool monitorChanged = hasLastAnchor_ &&
        (monitorRect.left != lastMonitorRect_.left || monitorRect.top != lastMonitorRect_.top ||
         monitorRect.right != lastMonitorRect_.right || monitorRect.bottom != lastMonitorRect_.bottom);
    if (visible_ && (monitorChanged || (dpi > 0 && dpi != dpi_))) {
        popover_.Hide(false);  // the panel moves to another monitor / scale: the popover would stay behind
    }
    dpi_ = dpi > 0 ? dpi : 96;
    lastCapsuleRect_ = capsuleRect;
    lastMonitorRect_ = monitorRect;
    hasLastAnchor_ = true;

    const int targetWidthDip = std::clamp(settings_.widthDip, 330, 420);
    width_ = std::min(DipToPx(targetWidthDip, dpi_), monitorRect.Width() - DipToPx(16, dpi_));
    height_ = ComputeDesiredHeightPx();
    UpdateViewport();
    if (!visible_ && activateWindow && MotionEnabled()) {
        entrance_ = {0.0f, 1.0f, GetTickCount64(), 250, 0.08f};
    }
    const bool wasHidden = !visible_;
    if (wasHidden) {
        const int gap = DipToPx(8, dpi_);
        const RectI targetRect = ComputePopupRect(lastCapsuleRect_, lastMonitorRect_, width_, viewportHeight_, gap);
        RefreshLiquidGlassBackdrop(targetRect);
        useBackdrop_ = ApplyPopupWindowStyle(hwnd_, dark_, IsTransparencyEnabled(),
                                             IsHighContrastEnabled(), appearance_.backdrop,
                                             themeStyle_, appearance_.tintPercent, liquidBackdropValid_);
        // Cloak via DWM before showing and framing so neither GdiOnly nor D2D can ever flash
        // an unrendered WS_THICKFRAME white border before the first painted frame is latched.
        BOOL cloak = TRUE;
        DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
        PositionWindow(SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        visible_ = true;
        Render();
        DwmFlush();
        cloak = FALSE;
        DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
        if (activateWindow) {
            SetForegroundWindow(hwnd_);
        }
        return;
    }

    UINT flags = (activateWindow ? 0 : SWP_NOACTIVATE) | SWP_SHOWWINDOW;
    PositionWindow(flags);
    visible_ = true;
    if (activateWindow) {
        SetForegroundWindow(hwnd_);
    }
    Render();
}

void PopupWindow::Hide() {
    if (!hwnd_) return;
    popover_.Hide(false);
    tooltip_.Hide();
    KillTimer(hwnd_, kAnimationTimer);
    if (mediaHoldTimerActive_) {
        KillTimer(hwnd_, kMediaHoldTimer);
        mediaHoldTimerActive_ = false;
    }
    mediaHoldUntilMs_ = 0;
    lastScrollMs_ = 0;
    prevMediaArtPbgra_.clear();
    prevMediaArtPbgra_.shrink_to_fit();
    mediaArtFade_ = {};
    animationTimer_ = false;
    entrance_ = {};
    scrollAnim_ = {};
    transitions_.clear();
    numberTransitions_.clear();
    if (draggingSlider_ || draggingBrightness_ || pressed_) {
        pressed_ = false; ReleaseCapture();
        draggingSlider_ = false;
        draggingBrightness_ = false;
    }
    hoveredIndex_ = -1;
    pressedIndex_ = -1;
    focusedIndex_ = -1; keyboardFocus_ = false;
    scrollOffset_ = 0;
    mediaCopiedUntilMs_ = 0;
    if (visible_) {
        ShowWindow(hwnd_, SW_HIDE);
        visible_ = false;
    }
    NotifyTopProcessesInterest();
    if (releaseResourcesOnHide_) {
        liquidBackdropValid_ = false;
        liquidBgPbgra_.clear();
        liquidBgPbgra_.shrink_to_fit();
        liquidBgW_ = liquidBgH_ = 0;
        targets_.clear();
        targets_.shrink_to_fit();
        d2dSurface_.Release();
        softCanvas_.Release();
    }
}

void PopupWindow::Render() {
    if (!hwnd_ || !visible_) return;
    if (rendererMode_ == RendererMode::GdiOnly) {
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
    } else {
        RenderD2D();
    }
}

void PopupWindow::UpdateViewport() {
    viewportHeight_ = ComputePopupViewportHeight(height_, lastCapsuleRect_, lastMonitorRect_, DipToPx(8, dpi_));
    const int maxScroll = std::max(0, height_ - viewportHeight_);
    scrollOffset_ = std::clamp(scrollOffset_, 0, maxScroll);
    if (scrollAnim_.duration) {
        scrollAnim_.to = std::clamp(scrollAnim_.to, 0.0f, static_cast<float>(maxScroll));
    }
}

void PopupWindow::ScrollTo(int offset, bool smooth) {
    tooltip_.Hide();
    const int maxScroll = std::max(0, height_ - viewportHeight_);
    const int next = std::clamp(offset, 0, maxScroll);
    if (maxScroll > 0 && next != scrollOffset_) {
        lastScrollMs_ = GetTickCount64();
    }
    if (smooth && MotionEnabled() && maxScroll > 0) {
        const uint64_t now = GetTickCount64();
        const float cur = scrollAnim_.duration ? scrollAnim_.Value(now) : static_cast<float>(scrollOffset_);
        if (static_cast<int>(std::lround(scrollAnim_.to)) == next && scrollAnim_.Active(now)) return;
        scrollAnim_ = {cur, static_cast<float>(next), now, 160, 0.0f};
        scrollOffset_ = std::clamp(static_cast<int>(std::lround(cur)), 0, maxScroll);
        hoveredIndex_ = -1;
        Render();
        return;
    }
    scrollAnim_ = {};
    if (next == scrollOffset_) return;
    scrollOffset_ = next;
    hoveredIndex_ = -1;
    Render();
}

bool PopupWindow::IsSettingsActive() const {
    return settingsHwnd_ && IsWindow(settingsHwnd_) &&
           IsWindowVisible(settingsHwnd_) && !IsIconic(settingsHwnd_);
}

bool PopupWindow::ShouldStayBelowSettings() const {
    if (!IsSettingsActive()) return false;
    const HWND fg = GetForegroundWindow();
    if (!fg || fg == settingsHwnd_ || fg == hwnd_ || fg == popover_.Hwnd() ||
        IsCapsuleHwnd(fg) || GetAncestor(fg, GA_ROOT) == settingsHwnd_) {
        return true;
    }
    // If another app's foreground window is currently above Settings, allow opening the panel
    // above that app instead of burying the panel behind it.
    HWND cur = settingsHwnd_;
    for (int i = 0; i < 64 && cur; ++i) {
        cur = GetWindow(cur, GW_HWNDPREV);
        if (cur == fg) return false;
    }
    return true;
}

void PopupWindow::SetSettingsHwnd(HWND settingsHwnd) {
    settingsHwnd_ = settingsHwnd;
    popover_.SetRelatedWindows(capsuleHwnds_, settingsHwnd_);
    SyncZOrderForSettings();
}

void PopupWindow::SyncZOrderForSettings() {
    if (!hwnd_) return;
    const bool isTopmost = (GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    if (IsSettingsActive()) {
        if (isTopmost) {
            SetWindowPos(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (visible_ && ShouldStayBelowSettings()) {
            SetWindowPos(hwnd_, settingsHwnd_, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    } else if (!isTopmost) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    popover_.SyncZOrderForSettings();
}

void PopupWindow::PositionWindow(UINT flags) {
    const int gap = DipToPx(8, dpi_);
    const int rise = DipToPx(14, dpi_);
    const auto r = ComputePopupRect(lastCapsuleRect_, lastMonitorRect_, width_, viewportHeight_, gap);
    const auto now = GetTickCount64();
    const int offset = entrance_.duration
        ? static_cast<int>(std::lround((1.0f - entrance_.Value(now)) * rise)) : 0;
    HWND insertAfter = HWND_TOPMOST;
    if (IsSettingsActive()) {
        if ((GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) {
            SetWindowPos(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        insertAfter = ((flags & SWP_NOACTIVATE) != 0 || ShouldStayBelowSettings()) ? settingsHwnd_ : HWND_TOP;
    }
    SetWindowPos(hwnd_, insertAfter, r.left, r.top + offset, r.Width(), r.Height(), flags);
    // Let Windows 11 DWM (DWMWCP_ROUND) handle anti-aliased rounded corners and drop shadow cleanly.
    if (outlineWidth_) {
        SetWindowRgn(hwnd_, nullptr, TRUE);
        outlineWidth_ = outlineHeight_ = outlineDpi_ = 0;
    }
}

float PopupWindow::AnimateValue(const std::wstring& key, float target, uint64_t durationMs, float springBounce) {
    auto [it, inserted] = transitions_.try_emplace(key);
    auto& metric = it->second;
    if (inserted || !MotionEnabled() || target < 0 || metric.animation.to < 0 || durationMs == 0) {
        metric.animation = {target, target};
    } else {
        metric.animation.Retarget(target, frameTime_, durationMs, springBounce);
    }
    metric.frame = frame_;
    return metric.animation.Value(frameTime_);
}

D2D1_COLOR_F PopupWindow::AnimateColor(const std::wstring& key, D2D1_COLOR_F target, uint64_t durationMs) {
    return {AnimateValue(key + L"/r", target.r, durationMs), AnimateValue(key + L"/g", target.g, durationMs),
            AnimateValue(key + L"/b", target.b, durationMs), AnimateValue(key + L"/a", target.a, durationMs)};
}

void PopupWindow::UpdateAnimationTimer() {
    std::erase_if(transitions_, [this](const auto& metric) { return metric.second.frame != frame_; });
    std::erase_if(numberTransitions_, [this](const auto& item) { return item.second.frame != frame_; });
    const auto now = frameTime_;
    const bool mediaArtActive = mediaArtFade_.Active(now);
    if (!mediaArtActive && !prevMediaArtPbgra_.empty()) {
        prevMediaArtPbgra_.clear();
        mediaArtFade_ = {};
    }
    const bool scrollBarHolding = visible_ && height_ > viewportHeight_ && lastScrollMs_ != 0 && (now - lastScrollMs_) < 1180ULL;
    const bool scrollBarFading = scrollBarHolding && (now - lastScrollMs_) >= 900ULL;
    if (lastScrollMs_ != 0 && (now - lastScrollMs_) >= 1180ULL) lastScrollMs_ = 0;
    const bool smoothActive = MotionEnabled() && (entrance_.duration != 0 ||
        scrollAnim_.Active(now) || mediaArtActive || scrollBarFading ||
        std::any_of(transitions_.begin(), transitions_.end(), [now](const auto& metric) {
            return metric.second.animation.Active(now);
        }) ||
        std::any_of(numberTransitions_.begin(), numberTransitions_.end(), [now](const auto& item) {
            return item.second.Active(now);
        }));
    const bool eqActive = visible_ && MotionEnabled() && appearance_.musicEqualizer &&
        settings_.media && media_.hasSession && media_.isPlaying;
    const bool copyToastActive = visible_ && mediaCopiedUntilMs_ != 0 && now < mediaCopiedUntilMs_;
    if (mediaCopiedUntilMs_ != 0 && now >= mediaCopiedUntilMs_) mediaCopiedUntilMs_ = 0;
    const bool active = smoothActive || eqActive || copyToastActive || scrollBarHolding;
    const UINT interval = smoothActive ? 16 : eqActive ? 70 : 180;
    if (active && (!animationTimer_ || animationInterval_ != interval)) {
        animationTimer_ = SetTimer(hwnd_, kAnimationTimer, interval, nullptr) != 0;
        if (animationTimer_) animationInterval_ = interval;
    }
    if (!active && animationTimer_) {
        KillTimer(hwnd_, kAnimationTimer);
        animationTimer_ = false;
        animationInterval_ = 0;
    }
}

int PopupWindow::ComputeDesiredHeightPx() {
    return LayoutContent(false);
}

// One pass both measures and paints, so the window height always matches the content.
int PopupWindow::LayoutContent(bool draw) {
    const float ts = UiTextScaleFactor(appearance_.textScale);
    const float hs = (appearance_.textScale == UiTextScale::Large) ? 1.07f
                   : (appearance_.textScale == UiTextScale::Compact ? 0.96f : 1.0f);
    auto px = [this](float n) { return static_cast<int>(std::lround(n * dpi_ / 96.f)); };
    auto ph = [this, hs](float n) { return static_cast<int>(std::lround(n * hs * dpi_ / 96.f)); };
    const int density = std::clamp(settings_.density, 0, 2);
    const bool compact = density == 0, rich = density == 2;
    const int margin = px(12), inner = px(12);
    const int cardL = margin, cardR = width_ - margin, cardW = cardR - cardL;
    const int L = cardL + inner, R = cardR - inner, W = R - L;
    const bool hc = IsHighContrastEnabled();
    const auto pal = design::ResolvePalette(themeStyle_, dark_, hc, accent_);
    const auto fg = pal.text.primary;
    const auto muted = pal.text.secondary;
    const auto track = pal.surface.track;
    const auto accent = pal.semantic.accent;
    const auto accentFg = pal.text.onAccent;
    const auto neutralBar = hc ? fg : dark_ ? D2DColor(228,233,246,.82f) : D2DColor(48,56,74,.70f);
    const auto good = pal.semantic.good;
    const auto warn = pal.semantic.warning;
    const auto crit = pal.semantic.critical;
    const auto hoverFill = pal.surface.controlHover;
    const auto selectFill = pal.semantic.accentSoft;
    if (draw) softCanvas_.SetFontFamily(appearance_.fontFamily);
    auto rect = [](int x,int y,int w,int h) { return RECT{x,y,x+w,y+h}; };
    auto fr = [](RECT r) { return D2D1::RectF(static_cast<float>(r.left),static_cast<float>(r.top),static_cast<float>(r.right),static_cast<float>(r.bottom)); };
    auto fontDip = [ts](float size) { return std::max(9.5f, size * ts); };
    auto text = [&](const std::wstring& s,RECT r,D2D1_COLOR_F c,float size,DWRITE_FONT_WEIGHT wt=DWRITE_FONT_WEIGHT_NORMAL,bool trailing=false,bool tabular=false) {
        if (!draw || s.empty()) return;
        softCanvas_.DrawTextBlock(s.c_str(),fr(r),c,fontDip(size)*dpi_/96.f,wt,trailing?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_LEADING,
            DWRITE_PARAGRAPH_ALIGNMENT_CENTER,nullptr,true,tabular);
    };
    auto rollingNumber = [&](const std::wstring& key,const std::wstring& s,int numericVal,RECT r,D2D1_COLOR_F c,float size,DWRITE_FONT_WEIGHT wt=DWRITE_FONT_WEIGHT_SEMI_BOLD,bool trailing=false,bool allowRoll=true) {
        if (!draw || s.empty()) return;
        auto& tr = numberTransitions_[key];
        tr.Set(s, numericVal, frameTime_, design::Motion::kNumberSlideMs, allowRoll && MotionEnabled() && appearance_.animateNumbers);
        tr.frame = frame_;
        softCanvas_.DrawRollingNumber(
            tr.prevText.c_str(), tr.currText.c_str(),
            tr.Progress(frameTime_, true), tr.direction,
            fr(r), c, fontDip(size)*dpi_/96.f, wt,
            trailing ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    };
    auto crossfadeNumber = [&](const std::wstring& key,const std::wstring& s,int numericVal,RECT r,D2D1_COLOR_F c,float size,DWRITE_FONT_WEIGHT wt=DWRITE_FONT_WEIGHT_SEMI_BOLD,bool trailing=false) {
        if (!draw || s.empty()) return;
        auto& tr = numberTransitions_[key];
        tr.Set(s, numericVal, frameTime_, design::Motion::kNumberFadeMs, MotionEnabled() && appearance_.animateNumbers);
        tr.frame = frame_;
        softCanvas_.DrawCrossfadeText(
            tr.prevText.c_str(), tr.currText.c_str(),
            tr.Progress(frameTime_, false),
            fr(r), c, fontDip(size)*dpi_/96.f, wt,
            trailing ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    };
    auto lerpColor = [](D2D1_COLOR_F a, D2D1_COLOR_F b, float t) -> D2D1_COLOR_F {
        const float k = std::clamp(t, 0.0f, 1.0f);
        return {a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, a.a + (b.a - a.a) * k};
    };
    auto measure = [&](const std::wstring& s,float size,DWRITE_FONT_WEIGHT wt) {
        return draw ? static_cast<int>(std::ceil(softCanvas_.MeasureText(s.c_str(),fontDip(size)*dpi_/96.f,wt))) : 0;
    };
    auto vecIcon = [&](icons::IconId id, float cx, float cy, float sizeDip, D2D1_COLOR_F c, bool preferFill = false) {
        if (!draw) return;
        const float sizePx = sizeDip * dpi_ / 96.f;
        if (iconPack_ == CapsuleIconPack::Fluent) {
            const float half = sizePx * 0.65f;
            softCanvas_.DrawIcon(icons::GetIconSpec(id).fluentGlyph,
                                 D2D1::RectF(cx - half, cy - half, cx + half, cy + half), c, sizePx);
            return;
        }
        softCanvas_.DrawVectorIcon(id, iconPack_, cx, cy, sizePx, c,
                                   preferFill && iconPack_ == CapsuleIconPack::Phosphor);
    };
    auto icon = [&](wchar_t g,RECT r,D2D1_COLOR_F c,float size) {
        if (!draw) return;
        icons::IconId id{};
        if (iconPack_ != CapsuleIconPack::Fluent && TryIconIdFromGlyph(g, id)) {
            const float cx = (r.left + r.right) * 0.5f;
            const float cy = (r.top + r.bottom) * 0.5f;
            const bool preferFill = (iconPack_ == CapsuleIconPack::Phosphor) &&
                (id == icons::IconId::Play || id == icons::IconId::Pause ||
                 id == icons::IconId::SkipBack || id == icons::IconId::SkipForward ||
                 id == icons::IconId::PowerMax || id == icons::IconId::AppStar);
            softCanvas_.DrawVectorIcon(id, iconPack_, cx, cy, (size + 1.0f) * dpi_ / 96.f, c, preferFill);
            return;
        }
        softCanvas_.DrawIcon(g,fr(r),c,size*dpi_/96.f);
    };
    auto fill = [&](RECT r,float radius,D2D1_COLOR_F c,D2D1_COLOR_F border=D2D1::ColorF(0,0,0,0)) {
        if (draw) softCanvas_.FillRoundedRect(static_cast<float>(r.left),static_cast<float>(r.top),static_cast<float>(r.right-r.left),
            static_cast<float>(r.bottom-r.top),radius*dpi_/96.f,c,border);
    };
    const bool solidMode = (themeStyle_ == ThemeStyle::CleanSolid) || (appearance_.backdrop == BackdropType::Solid) || !useBackdrop_ || (appearance_.tintPercent >= 100);
    const bool nativeWin11 = !solidMode && (themeStyle_ == ThemeStyle::Win11Hybrid);
    const float cardRad = nativeWin11 ? 8.f : 12.f;
    const float subRad = nativeWin11 ? 6.f : 10.f;
    // Stage 8 Pass 3.5 (2A): crisp rounded tiles instead of elongated oval pills.
    const float tileRad = nativeWin11 ? 6.f : 9.5f;
    const bool liquidStyle = !solidMode && (themeStyle_ == ThemeStyle::LiquidGlass);
    // Clean cards: tonal elevation in dark mode (no boxy white frames), crisp white + micro-shadow in light mode.
    auto cardAt = [&](int left, int top, int cw, int height) {
        if (!draw) return;
        if (hc) { fill(rect(left,top,cw,height),cardRad,D2D1::ColorF(0,0,0,0),fg); return; }
        if (solidMode) {
            if (!dark_) {
                fill(rect(left, top + px(1), cw, height), cardRad, D2DColor(15, 23, 42, 0.035f));
            }
            fill(rect(left,top,cw,height),cardRad, pal.surface.card, pal.surface.cardBorder);
            return;
        }
        if (nativeWin11) {
            if (!dark_) {
                fill(rect(left, top + px(1), cw, height), cardRad, D2DColor(15, 23, 42, 0.030f));
            }
            fill(rect(left,top,cw,height),cardRad, pal.surface.card, pal.surface.cardBorder);
            return;
        }
        if (!dark_) {
            // Light glass card: airy frosted white surface over luminous frosted shell + crisp top highlight.
            fill(rect(left, top + px(1), cw, height), cardRad, D2DColor(15, 23, 42, 0.026f));
            fill(rect(left, top, cw, height), cardRad, pal.surface.card, pal.surface.cardBorder);
            const float x0 = static_cast<float>(left) + cardRad * dpi_ / 96.f * 0.70f;
            const float x1 = static_cast<float>(left + cw) - cardRad * dpi_ / 96.f * 0.70f;
            if (x1 > x0 + 4.f) {
                softCanvas_.DrawLine(x0, static_cast<float>(top) + 1.0f, x1, static_cast<float>(top) + 1.0f,
                    D2DColor(255, 255, 255, liquidStyle ? 0.78f : 0.68f), 1.0f);
            }
            return;
        }
        // Dark Quiet/Liquid glass card: pure tonal depth + whisper-thin top specular bevel, ZERO outer white border.
        const float topA = liquidStyle ? .072f : .058f;
        const float botA = liquidStyle ? .042f : .036f;
        const float hlA  = liquidStyle ? .072f : .058f;
        softCanvas_.FillGlassPanel(static_cast<float>(left),static_cast<float>(top),static_cast<float>(cw),static_cast<float>(height),cardRad*dpi_/96.f,
            D2DColor(255,255,255,topA), D2DColor(255,255,255,botA),
            D2DColor(255,255,255,hlA), D2D1::ColorF(0,0,0,0));
    };
    auto card = [&](int top, int height) { cardAt(cardL, top, cardW, height); };
    // Sub-tile inside a card (AI provider tiles) — pure tonal elevation without box-in-box borders.
    auto subTile = [&](RECT r,bool selected,bool hot,const std::wstring& animKey=L"") {
        if (!draw) return;
        if (hc) { fill(r,subRad,D2D1::ColorF(0,0,0,0),selected?accent:fg); return; }
        const float hAmt = animKey.empty()
            ? (hot ? 1.0f : 0.0f)
            : AnimateValue(L"st/" + animKey + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
        if (selected) {
            fill(r, subRad, D2DFromColorRef(accent_, dark_ ? .18f : .13f));
            return;
        }
        if (solidMode) {
            const auto restBg = pal.surface.subCard;
            const auto hotBg = dark_ ? D2DColor(40,44,55,1.f) : D2DColor(235,240,248,1.f);
            fill(r, subRad, lerpColor(restBg, hotBg, hAmt));
            return;
        }
        const auto restBg = pal.surface.subCard;
        const auto hotBg = dark_ ? D2DColor(255,255,255,0.082f) : D2DColor(15,23,42,0.075f);
        fill(r, subRad, lerpColor(restBg, hotBg, hAmt));
    };
    auto target = [&](RECT r,HitKind kind,const std::wstring& payload=L"") {
        if (!draw) return -1; const int idx=static_cast<int>(targets_.size()); targets_.push_back({r,kind,payload}); return idx;
    };
    // Unified control tile surface painter used by ALL audio buttons, quick slots, and status pills.
    // onShell=true marks tiles painted directly over the outer shell (footer quick actions / refresh / settings),
    // giving Light Glass & Native Win11 luminous frosted-white tiles instead of dark recessed tints over translucent glass.
    auto paintControlTile = [&](RECT r, float rad, float hAmt, float pAmt, float aAmt, D2D1_COLOR_F tone, bool onShell = false) {
        if (!draw) return;
        if (hc) { fill(r, rad, D2D1::ColorF(0,0,0,0), (aAmt > 0.5f || tone.a > 0.01f) ? (tone.a > 0.01f ? tone : accent) : fg); return; }
        if (tone.a > 0.01f) {
            const float ta = dark_ ? std::clamp(.18f + .08f * hAmt - .05f * pAmt, .12f, .30f)
                                   : std::clamp(.16f + .07f * hAmt - .04f * pAmt, .10f, .26f);
            fill(r, rad, D2D1::ColorF(tone.r, tone.g, tone.b, ta));
            return;
        }
        const bool lightShellTile = onShell && !dark_;
        const D2D1_COLOR_F restBg = lightShellTile
            ? (solidMode ? D2DColor(255, 255, 255, 1.0f)
                         : (nativeWin11 ? D2DColor(255, 255, 255, 0.74f) : D2DColor(255, 255, 255, 0.68f)))
            : pal.surface.controlRest;
        const D2D1_COLOR_F hotBg = lightShellTile
            ? (solidMode ? D2DColor(246, 249, 254, 1.0f) : D2DColor(255, 255, 255, 0.88f))
            : (solidMode ? (dark_ ? D2DColor(46, 51, 64, 1.f) : D2DColor(224, 230, 240, 1.f))
                         : (dark_ ? D2DColor(255, 255, 255, 0.125f) : D2DColor(15, 23, 42, 0.095f)));
        const D2D1_COLOR_F downBg = lightShellTile
            ? (solidMode ? D2DColor(235, 240, 248, 1.0f) : D2DColor(238, 243, 251, 0.92f))
            : (solidMode ? (dark_ ? D2DColor(31, 35, 45, 1.f) : D2DColor(216, 223, 235, 1.f))
                         : (dark_ ? D2DColor(255, 255, 255, 0.055f) : D2DColor(15, 23, 42, 0.130f)));
        const D2D1_COLOR_F inactiveBg = lerpColor(lerpColor(restBg, hotBg, hAmt), downBg, pAmt);
        const D2D1_COLOR_F onBg = D2D1::ColorF(accent.r, accent.g, accent.b,
            std::clamp(1.0f - 0.08f * hAmt - 0.12f * pAmt, 0.78f, 1.0f));
        const D2D1_COLOR_F finalBg = lerpColor(inactiveBg, onBg, aAmt);
        const D2D1_COLOR_F borderCol = (lightShellTile && aAmt < 0.5f)
            ? D2DColor(15, 23, 42, 0.070f)
            : D2D1::ColorF(0, 0, 0, 0);
        if (lightShellTile && aAmt < 0.5f) {
            fill(rect(r.left, r.top + px(1), r.right - r.left, r.bottom - r.top), rad, D2DColor(15, 23, 42, 0.022f));
        }
        fill(r, rad, finalBg, borderCol);
        // Subtle tactile top bevel on glass tiles (uniform across all sibling buttons, zero harsh border).
        if (!solidMode && !nativeWin11 && dark_ && aAmt < 0.5f && (r.right - r.left) > px(20)) {
            const float x0 = static_cast<float>(r.left) + rad * dpi_ / 96.f * 0.65f;
            const float x1 = static_cast<float>(r.right) - rad * dpi_ / 96.f * 0.65f;
            if (x1 > x0 + 2.f) {
                softCanvas_.DrawLine(x0, static_cast<float>(r.top) + 1.0f, x1, static_cast<float>(r.top) + 1.0f,
                    D2DColor(255, 255, 255, 0.060f + 0.035f * hAmt), 1.0f);
            }
        }
    };
    auto roundButton = [&](RECT r,HitKind kind,wchar_t glyph,bool on=false,D2D1_COLOR_F onColor=D2D1::ColorF(0,0,0,0),float size=14.5f,bool subtleBase=false,bool solidAccent=false) {
        const int idx=target(r,kind);
        if (!draw) return;
        const bool hot = idx>=0 && hoveredIndex_==idx;
        const bool down = idx>=0 && pressedIndex_==idx;
        const std::wstring kBase = L"rb/" + std::to_wstring(static_cast<int>(kind));
        const float hAmt = AnimateValue(kBase + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
        const float pAmt = AnimateValue(kBase + L"/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
        const float aAmt = AnimateValue(kBase + L"/a", on ? 1.0f : 0.0f, design::Motion::kActiveMs);
        const auto restBg = subtleBase && !hc ? pal.surface.controlRest : D2D1::ColorF(0,0,0,0);
        const auto hotBg = solidMode ? (dark_ ? D2DColor(46,50,64,1.f) : D2DColor(224,230,240,1.f))
                                     : (dark_ ? D2DColor(255,255,255,.12f) : D2DColor(15,23,42,.09f));
        const auto downBg = solidMode ? (dark_ ? D2DColor(35,39,50,1.f) : D2DColor(216,223,235,1.f))
                                      : (dark_ ? D2DColor(255,255,255,.065f) : D2DColor(15,23,42,.13f));
        D2D1_COLOR_F inactiveBg = lerpColor(lerpColor(restBg, hotBg, hAmt), downBg, pAmt);
        D2D1_COLOR_F activeBg = solidAccent
            ? D2D1::ColorF(onColor.r, onColor.g, onColor.b, std::clamp(1.0f - 0.07f * hAmt - 0.12f * pAmt, 0.78f, 1.0f))
            : D2D1::ColorF(onColor.r, onColor.g, onColor.b,
                dark_ ? std::clamp(.18f + .08f * hAmt - .05f * pAmt, .12f, .30f)
                      : std::clamp(.14f + .06f * hAmt - .04f * pAmt, .09f, .24f));
        const D2D1_COLOR_F finalBg = lerpColor(inactiveBg, activeBg, aAmt);
        if (solidAccent && aAmt > 0.5f && !hc) {
            // Soft tactile elevation shadow beneath the solid accent Play/Pause focus button.
            const float cx = (r.left + r.right) * 0.5f;
            const float cy = (r.top + r.bottom) * 0.5f;
            const float rad = (r.right - r.left) * 0.5f;
            softCanvas_.FillCircle(cx, cy + px(1.5f), rad + px(1.5f),
                D2D1::ColorF(onColor.r, onColor.g, onColor.b, dark_ ? 0.22f : 0.18f));
        }
        const float btnRad = (kind == HitKind::MediaPrev || kind == HitKind::MediaPlayPause || kind == HitKind::MediaNext)
            ? 99.f : tileRad;
        if (finalBg.a > 0.005f) fill(r, btnRad, finalBg);
        const D2D1_COLOR_F glyphCol = lerpColor(fg, solidAccent ? accentFg : onColor, aAmt);
        icon(glyph,r,glyphCol,size);
    };
    auto pill = [&](RECT r,HitKind kind,bool on,const std::wstring& payload=L"",D2D1_COLOR_F tone=D2D1::ColorF(0,0,0,0),bool onShell=false) {
        const int idx=target(r,kind,payload);
        if (!draw) return;
        const bool hot = idx>=0 && hoveredIndex_==idx;
        const bool down = idx>=0 && pressedIndex_==idx;
        const std::wstring kBase = L"pl/" + std::to_wstring(static_cast<int>(kind)) + L"/" + payload;
        const float hAmt = AnimateValue(kBase + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
        const float pAmt = AnimateValue(kBase + L"/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
        const float aAmt = AnimateValue(kBase + L"/a", on ? 1.0f : 0.0f, design::Motion::kActiveMs);
        paintControlTile(r, tileRad, hAmt, pAmt, aAmt, tone, onShell);
    };
    auto bar = [&](int x,int y,int w,int value,const std::wstring& key,D2D1_COLOR_F color,float thick) {
        if (!draw) return;
        const float v = AnimateValue(key,static_cast<float>(value),design::Motion::kBarTransitionMs,0.03f);
        softCanvas_.FillProgressBar(static_cast<float>(x),static_cast<float>(y),static_cast<float>(w),
            std::max(2.f, thick * dpi_ / 96.f), std::max(0.f,v)/100.f, track, color);
    };
    auto sectionTitle = [&](int y,const std::wstring& title,const std::wstring& hint=L"") {
        text(title,rect(L,y,W/2,ph(18)),muted,11.5f,DWRITE_FONT_WEIGHT_SEMI_BOLD);
        text(hint,rect(L+W/2,y,W/2,ph(18)),muted,11.f,DWRITE_FONT_WEIGHT_NORMAL,true);
    };
    auto percent = [](int v) { return v<0 ? std::wstring(L"—") : std::to_wstring(v)+L"%"; };
    auto quotaColor = [&](int r) { return r<0?muted:r<=10?crit:r<=30?warn:good; };
    auto windowShort = [](const AiQuotaWindow& q) {
        return q.kind==AiWindowKind::Session5h ? Tr("unit.5h_short") : q.kind==AiWindowKind::Weekly ? Tr("unit.week_short") : q.label;
    };
    const auto now = static_cast<int64_t>(std::time(nullptr));
    const int gap = px(compact ? 8.f : 10.f);
    if (draw) {
        targets_.clear();
        sectionOffsets_.clear();
        itemOffsets_.clear();
        deviceRowRects_.clear();
        aiTileRects_.clear();
        systemMetricRects_.clear();
        sliderRect_ = {};
        mixerAnchorRect_ = {};
        brightnessSliderRect_ = {};
        outputAnchorRect_ = {};
        micAnchorRect_ = {};
        keepSystemAnchorRect_ = {};
        systemCardRect_ = {};
    }

    // Minimalist top brand label (no icon) aligned with the left card edge.
    const int brandTop = px(8);
    const int brandH = ph(17);
    text(L"Tamado", rect(cardL + px(2), brandTop, cardW - px(4), brandH), muted, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM);
    int y = brandTop + brandH + px(6);

    auto renderAudio = [&]() {
        if (!settings_.audio) return;
        if (draw) sectionOffsets_[PanelSection::Audio]=y;
        const int rowH = ph(compact ? 30.f : 34.f);
        const int top = y;
        const bool showBrightness = settings_.brightnessSlider && laptopPower_.hasBattery && laptopPower_.brightnessPercent >= 0;
        const int brightH = showBrightness ? (rowH + px(9)) : 0;
        const int h = inner + brightH + rowH + px(9) + rowH + inner;
        card(top,h);
        int ry = top + inner;
        if (showBrightness) {
            icon(L'\xE706', rect(L, ry, rowH, rowH), fg, 15.f);
            if (draw) {
                brightnessSliderRect_ = rect(L + rowH + px(10), ry, W - rowH - px(10) - px(48), rowH);
                RECT bHit = brightnessSliderRect_;
                bHit.left -= px(10);
                bHit.right += px(10);
                const int bIdx = target(bHit, HitKind::BrightnessSlider);
                const bool bActive = draggingBrightness_ || (bIdx >= 0 && hoveredIndex_ == bIdx);
                const float bAmt = AnimateValue(L"sl/bright", bActive ? 1.0f : 0.0f, 120);
                const float bf = std::clamp(static_cast<float>(laptopPower_.brightnessPercent) / 100.f, 0.f, 1.f);
                const int bw = brightnessSliderRect_.right - brightnessSliderRect_.left;
                const float cy = static_cast<float>(ry) + rowH * 0.5f;
                const float trH = static_cast<float>(px(5.0f + 2.0f * bAmt));
                softCanvas_.FillProgressBar(static_cast<float>(brightnessSliderRect_.left), cy - trH * 0.5f,
                    static_cast<float>(bw), trH, bf, track, accent);
                const float kx = static_cast<float>(brightnessSliderRect_.left) + bw * bf;
                softCanvas_.FillCircle(kx, cy, static_cast<float>(px(8.5f + 2.6f * bAmt)),
                    D2DFromColorRef(accent_, (dark_ ? .16f : .10f) + (dark_ ? .14f : .10f) * bAmt));
                softCanvas_.FillCircle(kx, cy, static_cast<float>(px(6.8f + 1.0f * bAmt)), D2DColor(255, 255, 255), D2DColor(0, 0, 0, .22f), 1.f);
                softCanvas_.FillCircle(kx, cy, static_cast<float>(px(2.4f + 0.5f * bAmt)), accent);
            }
            rollingNumber(L"num/bright", percent(laptopPower_.brightnessPercent), laptopPower_.brightnessPercent,
                          rect(R - px(46), ry, px(46), rowH), fg, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true, !draggingBrightness_);
            ry += rowH + px(9);
        }
        // Strictly flush with L (no L - 2 overhang).
        roundButton(rect(L,ry,rowH,rowH),HitKind::MasterMute,audio_.masterMuted?L'\xE74F':L'\xE767',audio_.masterMuted,crit,15.5f,true);
        const int mixBtnW = px(28);
        const int volPctW = px(42);
        const bool mixerOpen = (popover_.IsVisible() && popover_.Kind() == PopoverKind::MixerMenu);
        if (draw) {
            mixerAnchorRect_ = rect(L, ry, W, rowH);
            sliderRect_ = rect(L + rowH + px(10), ry, W - rowH - px(10) - volPctW - mixBtnW - px(16), rowH);
            RECT sliderHit = sliderRect_;
            sliderHit.left -= px(10);
            sliderHit.right += px(10);
            const int sIdx = target(sliderHit,HitKind::VolumeSlider);
            const bool sActive = draggingSlider_ || (sIdx >= 0 && hoveredIndex_ == sIdx);
            const float sAmt = AnimateValue(L"sl/vol", sActive ? 1.0f : 0.0f, 120);
            const float f = audio_.masterMuted ? 0.f : audio_.masterVolume;
            const int sw = sliderRect_.right-sliderRect_.left;
            const float cy = static_cast<float>(ry) + rowH*.5f;
            const float trackH = static_cast<float>(px(5.0f + 2.0f * sAmt));
            softCanvas_.FillProgressBar(static_cast<float>(sliderRect_.left),cy-trackH*.5f,static_cast<float>(sw),trackH,f,track,accent);
            const float kx = static_cast<float>(sliderRect_.left) + sw*f;
            softCanvas_.FillCircle(kx,cy,static_cast<float>(px(8.5f + 2.6f * sAmt)),
                D2DFromColorRef(accent_, (dark_ ? .16f : .10f) + (dark_ ? .14f : .10f) * sAmt));
            softCanvas_.FillCircle(kx,cy,static_cast<float>(px(6.8f + 1.0f * sAmt)),D2DColor(255,255,255),D2DColor(0,0,0,.22f),1.f);
            softCanvas_.FillCircle(kx,cy,static_cast<float>(px(2.4f + 0.5f * sAmt)),accent);
        }
        const int volPct = static_cast<int>(audio_.masterVolume*100+.5f);
        rollingNumber(L"num/vol", percent(volPct), volPct, rect(R - mixBtnW - px(8) - volPctW, ry, volPctW, rowH),
                      fg, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true, !draggingSlider_);
        roundButton(rect(R-mixBtnW,ry+(rowH-mixBtnW)/2,mixBtnW,mixBtnW),HitKind::ToggleMixer,
                    mixerOpen?L'\xE70E':L'\xE70D',mixerOpen,accent,10.5f,true,mixerOpen);
        ry += rowH + px(9);
        // Output chooser (left), microphone tile (middle/right), and camera tile (far right) — all using identical paintControlTile.
        const int pillH = rowH;
        const bool showCam = settings_.cameraButton && camera_.hasCamera;
        const int camW = showCam ? pillH : 0;
        const int camReserve = showCam ? (camW + px(6)) : 0;
        const int rowW = W - camReserve;
        // Short labels; the full name lives in the tooltip.
        const std::wstring output = audio_.defaultOutputName.empty() ? Tr("popup.audio.no_output")
            : (audio_.defaultOutputShortName.empty() ? ShortenDeviceName(audio_.defaultOutputName) : audio_.defaultOutputShortName);
        const std::wstring micName = audio_.defaultInputShortName.empty() ? ShortenDeviceName(audio_.defaultInputName)
                                                                          : audio_.defaultInputShortName;
        // Speakers, line out, S/PDIF and HDMI monitors get a speaker icon; head-worn devices headphones.
        const AudioFormFactor outFf = audio_.defaultOutputFormFactor;
        const bool outIsSpeaker = outFf != AudioFormFactor::Unknown && !IsHeadWornAudio(outFf);
        const bool multiMic = audio_.inputs.size() > 1;
        const int micDropW = multiMic ? px(26) : 0;
        const int micChrome = multiMic ? (px(32) + micDropW + px(24)) : (px(32) + px(24));
        const int outChrome = px(32) + px(24);
        const int outIdeal = outChrome + measure(output, 12.f, DWRITE_FONT_WEIGHT_MEDIUM) + px(4);
        const int micIdeal = micChrome + measure(micName, 12.f, DWRITE_FONT_WEIGHT_MEDIUM) + px(4);
        int micW = 0;
        if (audio_.hasMic) {
            const int availPair = std::max(px(160), rowW - px(6));
            const int outNeed = std::min(outIdeal, availPair * 50 / 100);
            const int maxMicW = std::min(availPair * 58 / 100, std::max(px(112), availPair - std::max(px(108), outNeed)));
            micW = std::clamp(micIdeal, px(112), std::max(px(112), maxMicW));
        }
        const int outW = rowW - (micW ? micW + px(6) : 0);
        const RECT outRect = rect(L,ry,outW,pillH);
        if (draw) outputAnchorRect_ = outRect;
        const bool outOpen = popover_.IsVisible() && popover_.Kind() == PopoverKind::OutputMenu;
        pill(outRect,HitKind::OpenOutputMenu,outOpen);
        icon(outIsSpeaker?L'\xE7F5':L'\xE7F6',rect(outRect.left+px(10),ry,px(18),pillH),outOpen?accentFg:fg,14.5f);
        text(output,rect(outRect.left+px(32),ry,outW-px(56),pillH),outOpen?accentFg:fg,12.f,DWRITE_FONT_WEIGHT_MEDIUM);
        icon(outOpen?L'\xE70E':L'\xE70D',rect(outRect.right-px(24),ry,px(16),pillH),outOpen?accentFg:muted,10.f);
        if (audio_.hasMic) {
            const RECT micRect = rect(L + rowW - micW,ry,micW,pillH);
            if (draw) micAnchorRect_ = micRect;
            const bool micOpen = popover_.IsVisible() && popover_.Kind() == PopoverKind::MicMenu;
            if (multiMic) {
                const int dropW = px(26);
                const RECT mutePart = rect(micRect.left, ry, micW - dropW, pillH);
                const RECT dropPart = rect(micRect.right - dropW, ry, dropW, pillH);
                const int idxMute = target(mutePart, HitKind::MicMute);
                const int idxDrop = target(dropPart, HitKind::OpenMicMenu);
                if (draw) {
                    const bool hotAny = (idxMute >= 0 && hoveredIndex_ == idxMute) || (idxDrop >= 0 && hoveredIndex_ == idxDrop);
                    const bool downAny = (idxMute >= 0 && pressedIndex_ == idxMute) || (idxDrop >= 0 && pressedIndex_ == idxDrop);
                    const float hAmt = AnimateValue(L"pl/multiMic/h", hotAny ? 1.0f : 0.0f, design::Motion::kHoverMs);
                    const float pAmt = AnimateValue(L"pl/multiMic/p", downAny ? 1.0f : 0.0f, design::Motion::kPressMs);
                    const float aAmt = AnimateValue(L"pl/multiMic/a", micOpen ? 1.0f : 0.0f, design::Motion::kActiveMs);
                    paintControlTile(micRect, tileRad, hAmt, pAmt, aAmt, audio_.micMuted ? crit : D2D1::ColorF(0,0,0,0));
                    const float divX = static_cast<float>(dropPart.left);
                    softCanvas_.DrawLine(divX, static_cast<float>(ry + px(7)), divX, static_cast<float>(ry + pillH - px(7)),
                        micOpen && !audio_.micMuted ? D2D1::ColorF(accentFg.r,accentFg.g,accentFg.b,.25f)
                            : pal.surface.separator, 1.f);
                    const float dx = static_cast<float>(dropPart.left - px(9.f));
                    const float dy = static_cast<float>(ry) + pillH*.5f;
                    const auto dotColor = audio_.micMuted ? crit : good;
                    softCanvas_.FillCircle(dx,dy,static_cast<float>(px(4.5f)),D2D1::ColorF(dotColor.r,dotColor.g,dotColor.b,.22f));
                    softCanvas_.FillCircle(dx,dy,static_cast<float>(px(2.6f)),dotColor);
                }
                const auto micFg = audio_.micMuted ? crit : (micOpen ? accentFg : fg);
                icon(audio_.micMuted?L'\xEC54':L'\xE720',rect(micRect.left+px(10),ry,px(18),pillH),micFg,14.5f);
                // Clean gap before the status dot so text never touches it while maximizing readable length.
                text(micName,rect(micRect.left+px(32),ry,std::max(px(24), micW-dropW-px(50)),pillH),micFg,12.f,DWRITE_FONT_WEIGHT_MEDIUM);
                icon(micOpen?L'\xE70E':L'\xE70D',dropPart,micOpen && !audio_.micMuted ? accentFg : muted,10.f);
            } else {
                pill(micRect,HitKind::MicMute,false,L"",audio_.micMuted?crit:D2D1::ColorF(0,0,0,0));
                icon(audio_.micMuted?L'\xEC54':L'\xE720',rect(micRect.left+px(10),ry,px(18),pillH),audio_.micMuted?crit:fg,14.5f);
                text(micName,rect(micRect.left+px(32),ry,micW-px(56),pillH),audio_.micMuted?crit:fg,12.f,DWRITE_FONT_WEIGHT_MEDIUM);
                if (draw) {
                    const float dx = static_cast<float>(micRect.right - px(13));
                    const float dy = static_cast<float>(ry) + pillH*.5f;
                    const auto dotColor = audio_.micMuted ? crit : good;
                    softCanvas_.FillCircle(dx,dy,static_cast<float>(px(5.5f)),D2D1::ColorF(dotColor.r,dotColor.g,dotColor.b,.22f));
                    softCanvas_.FillCircle(dx,dy,static_cast<float>(px(3.0f)),dotColor);
                }
            }
        }
        if (showCam) {
            const RECT camRect = rect(R - camW, ry, camW, pillH);
            const bool blocked = !camera_.accessAllowed;
            const int camIdx = target(camRect, HitKind::CameraToggle);
            if (draw) {
                const bool hot = camIdx >= 0 && hoveredIndex_ == camIdx;
                const bool down = camIdx >= 0 && pressedIndex_ == camIdx;
                const float hAmt = AnimateValue(L"pl/cam/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
                const float pAmt = AnimateValue(L"pl/cam/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
                paintControlTile(camRect, tileRad, hAmt, pAmt, 0.0f, blocked ? crit : D2D1::ColorF(0,0,0,0));
                const float cx = static_cast<float>(camRect.left + camRect.right) * 0.5f;
                const float cy = static_cast<float>(camRect.top + camRect.bottom) * 0.5f;
                softCanvas_.DrawVectorIcon(
                    blocked ? icons::IconId::CameraOff : icons::IconId::Camera,
                    iconPack_, cx, cy, static_cast<float>(px(15.5f)),
                    blocked ? crit : (camera_.inUse ? good : fg), iconPack_ == CapsuleIconPack::Phosphor);
                if (!blocked && camera_.inUse) {
                    softCanvas_.FillCircle(static_cast<float>(camRect.right - px(6.5f)), static_cast<float>(camRect.top + px(6.5f)),
                        static_cast<float>(px(2.4f)), good);
                }
            }
        }
        y = top + h + gap;
    };

    auto renderMedia = [&]() {
        if (!settings_.media || !media_.hasSession) return;
        if (draw) sectionOffsets_[PanelSection::Media]=y;
        const int h = ph(compact ? 46.f : 60.f), top = y;
        card(top,h);
        if (draw && !hc) {
            const float glowA = solidMode ? (dark_ ? 0.13f : 0.08f) : (dark_ ? 0.16f : 0.09f);
            const D2D1_COLOR_F targetGlow = (media_.hasArt && media_.artGlowRgb != 0)
                ? D2DFromColorRef(RgbHexToColorRef(media_.artGlowRgb), glowA)
                : D2D1::ColorF(0.f, 0.f, 0.f, 0.f);
            const D2D1_COLOR_F animGlow = AnimateColor(L"media/glow", targetGlow, 240);
            if (animGlow.a > 0.005f) {
                softCanvas_.FillMediaGlow(static_cast<float>(cardL), static_cast<float>(top),
                    static_cast<float>(cardW), static_cast<float>(h), cardRad * dpi_ / 96.f, animGlow);
            }
        }
        const int b = px(32), by = top + (h-b)/2;
        const int ctrlW = b * 3 + px(8);
        const RECT copyRect = rect(L - px(4), top + px(4), W - ctrlW - px(4), h - px(8));
        const int copyIdx = target(copyRect, HitKind::CopyMediaTrack);
        if (draw) {
            const float copyH = AnimateValue(L"row/mediaCopy", (copyIdx >= 0 && hoveredIndex_ == copyIdx) ? 1.0f : 0.0f, design::Motion::kHoverMs);
            if (copyH > 0.01f) fill(copyRect, 9.f, D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * copyH));
        }
        const int art = px(compact ? 0.f : 40.f);
        if (art) {
            const RECT ar = rect(L,top+(h-art)/2,art,art);
            const float artRad = nativeWin11 ? 6.f : 9.5f;
            const bool hasCurrArt = media_.hasArt && !media_.artPbgra.empty() && media_.artWidth > 0 && media_.artHeight > 0;
            const bool fadingArt = mediaArtFade_.Active(frameTime_) && !prevMediaArtPbgra_.empty() && prevMediaArtW_ > 0 && prevMediaArtH_ > 0;
            const float fadeP = fadingArt ? mediaArtFade_.Value(frameTime_) : 1.0f;
            if (draw && (hasCurrArt || fadingArt)) {
                if (fadingArt) {
                    softCanvas_.DrawRoundedImage(
                        prevMediaArtPbgra_.data(), prevMediaArtW_, prevMediaArtH_,
                        static_cast<float>(ar.left), static_cast<float>(ar.top),
                        static_cast<float>(art), static_cast<float>(art),
                        artRad * dpi_ / 96.f, 1.0f - fadeP);
                }
                if (hasCurrArt) {
                    softCanvas_.DrawRoundedImage(
                        media_.artPbgra.data(), media_.artWidth, media_.artHeight,
                        static_cast<float>(ar.left), static_cast<float>(ar.top),
                        static_cast<float>(art), static_cast<float>(art),
                        artRad * dpi_ / 96.f, fadingArt ? fadeP : 1.0f);
                }
                if (!hc) {
                    fill(ar, artRad, D2D1::ColorF(0, 0, 0, 0),
                         dark_ ? D2DColor(255, 255, 255, .10f) : D2DColor(15, 23, 42, .10f));
                }
                if (media_.isPlaying && appearance_.musicEqualizer && MotionEnabled()) {
                    const float badgeS = static_cast<float>(px(15.f));
                    const float bx = static_cast<float>(ar.right) - badgeS - px(2.f);
                    const float by2 = static_cast<float>(ar.bottom) - badgeS - px(2.f);
                    softCanvas_.FillRoundedRect(bx, by2, badgeS, badgeS, static_cast<float>(px(4.5f)),
                        D2DColor(10, 12, 18, 0.72f));
                    const float eqS = static_cast<float>(px(10.f));
                    const float phase = static_cast<float>(frameTime_ % 628318ULL) * 0.0045f;
                    softCanvas_.DrawEqualizer(bx + (badgeS - eqS) * 0.5f, by2 + (badgeS - eqS) * 0.5f, eqS, phase, D2DColor(255, 255, 255, 0.95f));
                }
            } else {
                const auto artFill = pal.surface.controlRest;
                fill(ar, artRad, artFill);
                if (draw && media_.isPlaying && appearance_.musicEqualizer && MotionEnabled()) {
                    const float eqSize = static_cast<float>(px(16.f));
                    const float phase = static_cast<float>(frameTime_ % 628318ULL) * 0.0045f;
                    softCanvas_.DrawEqualizer(
                        static_cast<float>(ar.left) + (art - eqSize) * 0.5f,
                        static_cast<float>(ar.top) + (art - eqSize) * 0.5f,
                        eqSize, phase, accent);
                } else {
                    icon(L'\xE8D6',ar,fg,16.f);
                }
            }
        }
        const bool copiedNow = mediaCopiedUntilMs_ != 0 && frameTime_ < mediaCopiedUntilMs_;
        const int tx = L + (art ? art + px(11) : 0), tw = std::max(px(40), (R - ctrlW - px(8)) - tx);
        if (compact) {
            const std::wstring compactText = copiedNow
                ? Tr("popup.media.copied")
                : ((media_.title.empty()?Tr("popup.media.session"):media_.title)+(media_.artist.empty()?L"":L" · "+media_.artist));
            text(compactText,rect(tx,top,tw,h),copiedNow?accent:fg,12.5f,DWRITE_FONT_WEIGHT_MEDIUM);
        } else {
            // Optically center Title + Artist stack vertically against the album cover.
            const int titleH = ph(19.f);
            const int artistH = ph(16.f);
            const int stackGap = px(2.f);
            const int stackY = top + (h - (titleH + artistH + stackGap)) / 2;
            text(media_.title.empty()?Tr("popup.media.session"):media_.title,rect(tx,stackY,tw,titleH),fg,13.5f,DWRITE_FONT_WEIGHT_SEMI_BOLD);
            text(copiedNow ? Tr("popup.media.copied") : media_.artist,rect(tx,stackY+titleH+stackGap,tw,artistH),copiedNow?accent:muted,11.5f);
        }
        roundButton(rect(R-b*3-px(8),by,b,b),HitKind::MediaPrev,L'\xE892',false,accent,13.f);
        // Solid accent focus button with subtle tactile halo for Play/Pause.
        roundButton(rect(R-b*2-px(4),by,b,b),HitKind::MediaPlayPause,media_.isPlaying?L'\xE769':L'\xE768',true,accent,14.f,false,true);
        roundButton(rect(R-b,by,b,b),HitKind::MediaNext,L'\xE893',false,accent,13.f);
        y = top + h + gap;
    };

    auto renderDevices = [&]() {
        if (!showBatteries_) return;
        if (draw) sectionOffsets_[PanelSection::Devices] = y;

        // Unsupported / note-only entries (percent < 0) stay in Settings -> Devices, keeping the main panel clean.
        std::vector<const BatteryDeviceView*> shown;
        shown.reserve(batteries_.devices.size());
        int unsupportedCount = 0;
        for (const auto& d : batteries_.devices) {
            if (d.percent >= 0) shown.push_back(&d);
            else if (!d.note.empty()) ++unsupportedCount;
        }

        auto resolveParts = [](const BatteryDeviceView& d) -> std::vector<BatteryPart> {
            if (!d.isConnected) return {};
            if (!d.partList.empty()) return d.partList;
            if (!d.parts.empty()) return ParseBatteryPartsString(d.parts);
            return {};
        };
        auto compactForecastLabel = [](std::wstring s) -> std::wstring {
            const std::wstring audioTail = Tr("battery.forecast.audio_suffix");
            if (!audioTail.empty() && s.size() > audioTail.size() &&
                s.compare(s.size() - audioTail.size(), audioTail.size(), audioTail) == 0) {
                s.erase(s.size() - audioTail.size());
            }
            return s;
        };
        auto rowHeightFor = [&](const BatteryDeviceView& d) -> int {
            if (compact) return ph(28.f);
            const bool hasParts = d.isConnected && (!d.partList.empty() || !d.parts.empty());
            if (hasParts) return ph(rich ? 64.f : 56.f);
            return ph(rich ? 56.f : 48.f);
        };

        const int devPad = compact ? px(10) : inner;
        const int titleGap = px(compact ? 4.f : 6.f);
        const int titleH = ph(18);
        const bool offerDiag = shown.empty() && !batteries_.isRefreshing && static_cast<bool>(actions_.onExportDiagnostics);
        const int emptyH = offerDiag ? ph(58) : ph(28);
        int rowsTotalH = 0;
        for (const auto* dp : shown) rowsTotalH += rowHeightFor(*dp);
        const int top = y;
        const int h = devPad + titleH + titleGap + (shown.empty() ? emptyH : rowsTotalH) + devPad - px(2);
        card(top, h);
        int ry = top + devPad;
        const std::wstring devHint = batteries_.isRefreshing ? Tr("popup.devices.refreshing")
            : (shown.empty() ? L"" : TrPlural("popup.devices.count", static_cast<int64_t>(shown.size())));
        sectionTitle(ry, Tr("popup.devices.title"), devHint);
        ry += titleH + titleGap;
        if (shown.empty()) {
            const std::wstring emptyMsg = batteries_.isRefreshing
                ? Tr("popup.devices.searching")
                : Tr(unsupportedCount > 0 ? "popup.devices.unsupported_hint" : "popup.devices.empty");
            text(emptyMsg, rect(L, ry, W, ph(24)), muted, 12.f);
            if (offerDiag) {
                const std::wstring label = Tr("popup.devices.diag_btn");
                const int bw = std::min(W, static_cast<int>(measure(label, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM)) + px(22));
                const RECT br = rect(L, ry + ph(26), bw, ph(26));
                pill(br, HitKind::ExportDiagnostics, false);
                text(label, rect(L + px(11), ry + ph(26), bw - px(14), ph(26)), fg, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM);
            }
        }
        for (const auto* dp : shown) {
            const auto& d = *dp;
            const int rowH = rowHeightFor(d);
            if (draw) itemOffsets_[d.id] = ry;
            const RECT r = rect(L - px(6), ry, W + px(12), rowH);
            const int idx = target(r, HitKind::SelectDevice, d.id);
            if (draw) deviceRowRects_[d.id] = r;
            if (draw) {
                const float hRow = AnimateValue(L"row/dev/" + d.id, (idx >= 0 && hoveredIndex_ == idx) ? 1.0f : 0.0f, design::Motion::kHoverMs);
                if (hRow > 0.01f) fill(r, 9.f, D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * hRow));
            }
            const auto vc = d.isLow ? (d.percent <= 10 ? crit : warn) : fg;
            const std::wstring name = d.shortName.empty() ? d.name : d.shortName;
            const bool showForecast = !d.isCharging && d.isConnected && !d.forecastText.empty();
            const std::wstring fcShort = showForecast ? compactForecastLabel(d.forecastText) : L"";
            const std::wstring value = percent(d.percent);

            if (compact) {
                vecIcon(icons::IconForDeviceCategory(d.category),
                        static_cast<float>(L + px(10)), static_cast<float>(ry) + rowH * 0.5f,
                        14.f, d.isLow ? vc : muted);
                const int valueW = px(38);
                const int boltW = d.isCharging ? px(13) : 0;
                const int barW = px(44);
                const int barX = R - valueW - boltW - px(8) - barW;
                int rightLimit = barX - px(8);
                if (showForecast && !fcShort.empty()) {
                    const int fcTextW = measure(fcShort, 9.8f, DWRITE_FONT_WEIGHT_NORMAL);
                    const int fcBlockW = px(13) + fcTextW;
                    if (rightLimit - (L + px(24)) > fcBlockW + px(64)) {
                        const int fcX = rightLimit - fcBlockW;
                        vecIcon(icons::IconId::Clock, static_cast<float>(fcX + px(5)),
                                static_cast<float>(ry) + rowH * 0.5f, 9.8f, muted);
                        text(fcShort, rect(fcX + px(12), ry, fcTextW + px(2), rowH), muted, 9.8f);
                        rightLimit = fcX - px(6);
                    }
                }
                const int nx = L + px(24);
                const int nw = std::max(px(40), rightLimit - nx);
                text(name, rect(nx, ry, nw, rowH), fg, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM);
                bar(barX, ry + (rowH - px(3.f)) / 2, barW, d.percent, L"battery/" + d.id,
                    d.isLow ? vc : (d.isCharging ? accent : neutralBar), 3.f);
                if (d.isCharging) {
                    vecIcon(icons::IconId::PowerMax,
                            static_cast<float>(R - valueW - boltW * 0.5f), static_cast<float>(ry) + rowH * 0.5f,
                            11.f, accent, true);
                }
                rollingNumber(L"num/bat/" + d.id, value, d.percent, rect(R - valueW, ry, valueW, rowH), vc, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
            } else {
                const int badge = px(rich ? 34.f : 30.f);
                const RECT br = rect(L, ry + (rowH - badge) / 2, badge, badge);
                if (draw && !hc) {
                    const auto bFill = d.isLow ? D2D1::ColorF(vc.r, vc.g, vc.b, dark_ ? .15f : .11f) : pal.surface.controlRest;
                    fill(br, nativeWin11 ? 6.f : 8.5f, bFill);
                }
                vecIcon(icons::IconForDeviceCategory(d.category),
                        static_cast<float>(br.left + br.right) * 0.5f,
                        static_cast<float>(br.top + br.bottom) * 0.5f,
                        rich ? 17.5f : 16.f, d.isLow ? vc : fg);

                const int valueW = px(rich ? 74.f : 66.f);
                const int nx = L + badge + px(10);
                const int nw = std::max(px(80), R - valueW - px(10) - nx);
                const float nameSize = rich ? 14.f : 13.f;
                const float valueSize = rich ? 17.f : 15.f;
                const auto parts = resolveParts(d);

                if (!parts.empty()) {
                    // Composite device (AirPods / Beats / TWS / ZMK): name + crisp mini-chips with per-part bar & bolt.
                    const int line1H = ph(rich ? 21.f : 19.f);
                    const int chipH = ph(rich ? 22.f : 20.f);
                    const int stackGap = px(4.f);
                    const int stackY = ry + (rowH - (line1H + stackGap + chipH)) / 2;
                    text(name, rect(nx, stackY, nw, line1H), fg, nameSize, DWRITE_FONT_WEIGHT_MEDIUM);

                    const int chipY = stackY + line1H + stackGap;
                    const int chipGap = px(5.f);
                    const float chipFont = rich ? 10.5f : 10.f;
                    int chipPadX = px(6.f);

                    // Compute natural chip widths and gently tighten padding if 3 chips exceed available width.
                    struct ChipMetric {
                        int lblW = 0;
                        int pctW = 0;
                        int boltW = 0;
                        int w = 0;
                    };
                    std::vector<ChipMetric> cm(parts.size());
                    auto computeChipWidths = [&](int padX) -> int {
                        int sum = 0;
                        for (size_t i = 0; i < parts.size(); ++i) {
                            const auto& p = parts[i];
                            const std::wstring pctStr = std::to_wstring(p.percent) + L"%";
                            cm[i].lblW = measure(p.label, chipFont, DWRITE_FONT_WEIGHT_NORMAL);
                            cm[i].pctW = measure(pctStr, chipFont, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                            cm[i].boltW = p.isCharging ? px(10.f) : 0;
                            cm[i].w = padX * 2 + cm[i].lblW + px(3.f) + cm[i].boltW + cm[i].pctW;
                            if (i > 0) sum += chipGap;
                            sum += cm[i].w;
                        }
                        return sum;
                    };
                    if (draw) {
                        if (computeChipWidths(chipPadX) > nw) {
                            chipPadX = px(4.f);
                            computeChipWidths(chipPadX);
                        }
                        int cx = nx;
                        for (size_t i = 0; i < parts.size(); ++i) {
                            const auto& p = parts[i];
                            if (cx + px(28) > nx + nw) break;
                            const int cw = std::min(cm[i].w, (nx + nw) - cx);
                            const RECT cr = rect(cx, chipY, cw, chipH);
                            const bool pLow = (p.percent >= 0 && p.percent <= batteryLowThreshold_ && !p.isCharging);
                            const bool pCrit = pLow && (p.percent <= 10);
                            const auto pBarCol = pLow ? (pCrit ? crit : warn) : (p.isCharging ? accent : neutralBar);
                            const auto pBgCol = pLow ? (pCrit ? pal.semantic.criticalSoft : pal.semantic.warningSoft)
                                                     : pal.surface.controlRest;
                            const auto pLblCol = pLow ? pBarCol : muted;
                            const auto pPctCol = pLow ? pBarCol : fg;
                            fill(cr, 5.5f, pBgCol, hc ? pLblCol : D2D1::ColorF(0, 0, 0, 0));

                            const int textAreaH = chipH - px(3.f);
                            int tx = cx + chipPadX;
                            text(p.label, rect(tx, chipY, cm[i].lblW + px(2), textAreaH), pLblCol, chipFont, DWRITE_FONT_WEIGHT_NORMAL);
                            tx += cm[i].lblW + px(3.f);
                            if (p.isCharging) {
                                vecIcon(icons::IconId::PowerMax,
                                        static_cast<float>(tx + px(4.5f)),
                                        static_cast<float>(chipY) + textAreaH * 0.5f,
                                        9.f, accent, true);
                                tx += cm[i].boltW;
                            }
                            const std::wstring pctStr = std::to_wstring(p.percent) + L"%";
                            const int remW = std::max(px(14), (cx + cw - chipPadX) - tx);
                            text(pctStr, rect(tx, chipY, remW, textAreaH), pPctCol, chipFont, DWRITE_FONT_WEIGHT_SEMI_BOLD);

                            // Thin bottom progress bar inside each mini-chip.
                            const int pbInset = px(4.f);
                            const int pbW = std::max(px(10), cw - pbInset * 2);
                            const int pbH = std::max(2, px(2.f));
                            softCanvas_.FillProgressBar(
                                static_cast<float>(cx + pbInset),
                                static_cast<float>(chipY + chipH - pbH - px(1.f)),
                                static_cast<float>(pbW),
                                static_cast<float>(pbH),
                                std::clamp(static_cast<float>(p.percent) / 100.f, 0.f, 1.f),
                                track, pBarCol);

                            cx += cw + chipGap;
                        }
                    }
                } else {
                    // Regular single-battery device: clean name + quiet link icon & human transport (age only when stale/offline).
                    const int line1H = ph(rich ? 21.f : 19.f);
                    const int line2H = ph(rich ? 17.f : 15.f);
                    const int stackY = ry + (rowH - (line1H + line2H + px(2))) / 2;
                    text(name, rect(nx, stackY, nw, line1H), fg, nameSize, DWRITE_FONT_WEIGHT_MEDIUM);

                    const int subY = stackY + line1H + px(2);
                    const bool isAged = (d.freshness == BatteryFreshness::Stale) ||
                                        (d.updatedAtUnixSec > 0 && now > d.updatedAtUnixSec && (now - d.updatedAtUnixSec) >= 900);
                    std::wstring sub;
                    if (!d.isConnected) {
                        sub = Tr("popup.devices.offline");
                        if (d.updatedAtUnixSec > 0) sub += L" · " + FormatBatteryAge(d.updatedAtUnixSec, now);
                    } else {
                        sub = FormatBatteryTransport(d.source);
                        if (d.isCharging) {
                            sub += Tr("popup.devices.charging_dot");
                        } else if (isAged && d.updatedAtUnixSec > 0) {
                            sub += L" · " + FormatBatteryAge(d.updatedAtUnixSec, now);
                        }
                    }
                    int subX = nx;
                    if (d.isConnected) {
                        vecIcon(icons::IconForBatterySource(d.source),
                                static_cast<float>(nx + px(5.5f)),
                                static_cast<float>(subY) + line2H * 0.5f,
                                10.5f, d.isCharging ? accent : muted);
                        subX = nx + px(15);
                    }
                    text(sub, rect(subX, subY, std::max(px(30), nx + nw - subX), line2H), muted, 11.f);
                }

                // Right column: percentage (+ charging bolt) + progress bar + quiet forecast with active-pack clock right underneath.
                const int pctH = ph(rich ? 20.f : 18.f);
                const float barThick = rich ? 4.f : 3.5f;
                const int barPxH = std::max(2, px(barThick));
                const int fcH = showForecast ? ph(14.f) : 0;
                const int barGap = px(3.f);
                const int fcGap = showForecast ? px(3.f) : 0;
                const int rightTotalH = pctH + barGap + barPxH + fcGap + fcH;
                const int rightTop = ry + (rowH - rightTotalH) / 2;

                rollingNumber(L"num/bat/" + d.id, value, d.percent,
                              rect(R - valueW, rightTop, valueW, pctH), vc, valueSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
                if (d.isCharging) {
                    const int valWpx = measure(value, valueSize, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                    vecIcon(icons::IconId::PowerMax,
                            static_cast<float>(R - valWpx - px(9.f)),
                            static_cast<float>(rightTop) + pctH * 0.5f,
                            11.5f, accent, true);
                }
                const int barY = rightTop + pctH + barGap;
                bar(R - valueW, barY, valueW, d.percent, L"battery/" + d.id,
                    d.isLow ? vc : (d.isCharging ? accent : neutralBar), barThick);

                if (showForecast && !fcShort.empty()) {
                    const int fcY = barY + barPxH + fcGap;
                    const float fcFont = rich ? 10.2f : 9.8f;
                    const int fcTextW = measure(fcShort, fcFont, DWRITE_FONT_WEIGHT_NORMAL);
                    const int iconW = px(11.f);
                    const int iconGap = px(3.f);
                    const int totalFcW = std::min(valueW + px(6), iconW + iconGap + fcTextW);
                    const int fcStartX = R - totalFcW;
                    vecIcon(icons::IconId::Clock,
                            static_cast<float>(fcStartX) + iconW * 0.5f,
                            static_cast<float>(fcY) + fcH * 0.5f,
                            9.6f, muted);
                    text(fcShort, rect(fcStartX + iconW + iconGap, fcY, std::max(px(16), R - (fcStartX + iconW + iconGap)), fcH),
                         muted, fcFont, DWRITE_FONT_WEIGHT_NORMAL, true);
                }
            }
            ry += rowH;
        }
        y = top + h + gap;
    };

    auto aiProblemBadge = [](const AiProviderSnapshot& p) -> std::wstring {
        if (p.status == AiQuotaStatus::AuthRequired) return Tr("popup.ai.badge.auth");
        if (p.status == AiQuotaStatus::RateLimited) return Tr("popup.ai.badge.rate_limited");
        if (p.status == AiQuotaStatus::Unavailable &&
            (p.providerId == "antigravity" || p.providerId == "codex")) return Tr("popup.ai.badge.not_setup");
        if (p.stale || p.status == AiQuotaStatus::Stale) return Tr("popup.ai.badge.stale");
        return FormatQuotaStatus(p.status);
    };

    auto findSessionWindow = [](const AiProviderSnapshot& p) -> const AiQuotaWindow* {
        for (const auto& w : p.windows) {
            if (w.kind == AiWindowKind::Session5h) return &w;
        }
        return p.windows.empty() ? nullptr : &p.windows[0];
    };

    auto findWeeklyWindow = [](const AiProviderSnapshot& p, const AiQuotaWindow* session) -> const AiQuotaWindow* {
        for (const auto& w : p.windows) {
            if (w.kind == AiWindowKind::Weekly && &w != session) return &w;
        }
        return nullptr;
    };

    auto compactAiDesiredHeight = [&]() -> int {
        const auto& list = aiQuotas_.providers;
        const int padV = px(10);
        const int titleH = ph(18);
        const int oneRow = ph(26.f);
        const int contentH = list.empty() ? ph(26) : static_cast<int>(list.size()) * oneRow;
        return padV + titleH + px(5) + contentH + padV - px(2);
    };

    auto renderCompactAiCard = [&](int boxL, int boxTop, int boxW, int boxH, bool inSplit) {
        if (draw) sectionOffsets_[PanelSection::AiQuotas] = boxTop;
        const auto& list = aiQuotas_.providers;
        const int padV = px(10);
        const int padH = inSplit ? px(10) : (L - cardL);
        const int cL = boxL + padH;
        const int cR = boxL + boxW - padH;
        const int cW = std::max(px(80), cR - cL);
        const int titleH = ph(18);
        const int oneRow = ph(26.f);
        cardAt(boxL, boxTop, boxW, boxH);

        int ry = boxTop + padV;
        const int cdW = inSplit ? 0 : px(52);
        const int colW = inSplit ? px(36) : px(40);
        const int colGapX = px(inSplit ? 4.f : 6.f);
        const int colWeekX = cR - cdW - (cdW > 0 ? px(6) : 0) - colW;
        const int col5hX = colWeekX - colGapX - colW;

        const int titleW = list.empty() ? cW : std::max(px(64), col5hX - cL - px(4));
        text(Tr("popup.ai.title"), rect(cL, ry, titleW, titleH), muted, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (!list.empty()) {
            text(Tr("unit.5h_short"), rect(col5hX, ry, colW, titleH), muted, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM, true);
            text(Tr("unit.week_short"), rect(colWeekX, ry, colW, titleH), muted, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM, true);
            if (!inSplit && aiQuotas_.isRefreshing) {
                text(Tr("popup.ai.refreshing_short"), rect(cR - cdW, ry, cdW, titleH), muted, 10.f, DWRITE_FONT_WEIGHT_NORMAL, true);
            }
        } else if (aiQuotas_.isRefreshing) {
            text(Tr("popup.ai.refreshing"), rect(cL + cW / 2, ry, cW / 2, titleH), muted, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, true);
        }

        ry += titleH + px(5);
        if (list.empty()) {
            text(Tr(aiQuotas_.isRefreshing ? "popup.ai.loading" : "popup.ai.enable_in_settings_short"),
                 rect(cL, ry, cW, ph(26)), muted, 11.5f);
            return;
        }
        // Center provider rows vertically if sibling card in split row is slightly taller.
        const int availRowsH = (boxTop + boxH - padV + px(2)) - ry;
        const int totalRowsH = static_cast<int>(list.size()) * oneRow;
        if (availRowsH > totalRowsH + px(4)) {
            ry += (availRowsH - totalRowsH) / 2;
        }
        const bool aiFilled = (iconPack_ != CapsuleIconPack::Minimal);
        for (size_t i = 0; i < list.size(); ++i) {
            const auto& p = list[i];
            const auto id = ProviderIdentity(p);
            const std::wstring name = p.providerId == "antigravity" ? std::wstring(L"Gemini") : p.label;
            const bool fresh = !p.stale && p.status == AiQuotaStatus::Ok;
            const bool blockedStatus = (p.status == AiQuotaStatus::AuthRequired || p.status == AiQuotaStatus::RateLimited);
            if (draw) {
                itemOffsets_[id] = ry;
                if (MatchesProvider(activeTarget_.id, p)) itemOffsets_[activeTarget_.id] = ry;
                for (const auto& w : p.windows) {
                    itemOffsets_[id + L":" + std::to_wstring(static_cast<int>(w.kind))] = ry;
                }
            }
            const RECT r = rect(cL - px(5), ry, cW + px(10), oneRow);
            const int idx = target(r, HitKind::SelectProvider, id);
            if (draw) {
                aiTileRects_[id] = r;
                const float hRow = AnimateValue(L"row/ai/" + id, (idx >= 0 && hoveredIndex_ == idx) ? 1.0f : 0.0f, design::Motion::kHoverMs);
                if (hRow > 0.01f) fill(r, 7.f, D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * hRow));
                softCanvas_.DrawAiProviderIcon(
                    p.providerId.c_str(),
                    static_cast<float>(cL + px(7)),
                    static_cast<float>(ry) + oneRow * 0.5f,
                    static_cast<float>(px(13.f)),
                    fg,
                    !hc,
                    aiFilled,
                    dark_);
            }
            const int nameX = cL + px(19);
            const int nameW = std::max(px(36), col5hX - nameX - px(4));
            text(name, rect(nameX, ry, nameW, oneRow), fg, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);

            if (blockedStatus || p.windows.empty()) {
                const std::wstring badge = aiProblemBadge(p);
                text(badge, rect(col5hX, ry, cR - col5hX, oneRow),
                     blockedStatus ? warn : muted, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, true);
            } else {
                const AiQuotaWindow* w5 = findSessionWindow(p);
                const AiQuotaWindow* wW = findWeeklyWindow(p, w5);
                const int r5 = w5 ? w5->RemainingPercent() : -1;
                const int rW = wW ? wW->RemainingPercent() : -1;
                const std::wstring s5 = w5 ? (r5 < 0 ? w5->valueText : percent(r5)) : L"—";
                const std::wstring sW = wW ? (rW < 0 ? wW->valueText : percent(rW)) : L"—";
                const auto c5 = (r5 >= 0 && r5 <= 30) ? quotaColor(r5) : fg;
                const auto cWCol = (rW >= 0 && rW <= 30) ? quotaColor(rW) : muted;
                if (w5) {
                    rollingNumber(L"num/ai5/" + id, s5, r5, rect(col5hX, ry, colW, oneRow), c5, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
                } else {
                    text(s5, rect(col5hX, ry, colW, oneRow), muted, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, true);
                }
                if (wW) {
                    rollingNumber(L"num/aiW/" + id, sW, rW, rect(colWeekX, ry, colW, oneRow), cWCol, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, true);
                } else {
                    text(sW, rect(colWeekX, ry, colW, oneRow), muted, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, true);
                }
                if (!inSplit && cdW > 0) {
                    const std::wstring cd = fresh ? FormatResetCountdown(w5 ? w5->resetAtUnixSec : 0, now) : aiProblemBadge(p);
                    text(cd, rect(cR - cdW, ry, cdW, oneRow), fresh ? muted : warn, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, true, true);
                }
            }
            ry += oneRow;
        }
    };

    auto renderAiQuotas = [&]() {
        if (!showAiQuotas_) return;
        if (compact) {
            const int top = y;
            const int h = compactAiDesiredHeight();
            renderCompactAiCard(cardL, top, cardW, h, false);
            y = top + h + gap;
            return;
        }
        if (draw) sectionOffsets_[PanelSection::AiQuotas]=y;
        const auto& list = aiQuotas_.providers;
        const int titleH = ph(18);
        const int tileH = ph(rich ? 124.f : 106.f), tileGap = px(8);
        const int rows = list.empty() ? 0 : static_cast<int>((list.size() + 1) / 2);
        const int contentH = list.empty() ? ph(28) : (rows * tileH + (rows - 1) * tileGap);
        const int top = y, h = inner + titleH + px(6) + contentH + inner - px(2);
        card(top,h);
        int ry = top + inner;
        sectionTitle(ry,Tr("popup.ai.title"),aiQuotas_.isRefreshing?Tr("popup.ai.refreshing"):L"");
        ry += titleH + px(6);
        if (list.empty()) text(Tr(aiQuotas_.isRefreshing?"popup.ai.loading":"popup.ai.enable_in_settings"),rect(L,ry,W,ph(28)),muted,12.f);
        for (size_t i = 0; i < list.size(); ++i) {
            const auto& p = list[i];
            const bool soloRow = (list.size() % 2 == 1) && (i == list.size() - 1);
            const int col = static_cast<int>(i % 2);
            const int row = static_cast<int>(i / 2);
            const int tw = soloRow ? W : (col == 0 ? (W - tileGap) / 2 : (W - tileGap - (W - tileGap) / 2));
            const int tx = L + (soloRow ? 0 : col * ((W - tileGap) / 2 + tileGap));
            const int ty = ry + row * (tileH + tileGap);
            const auto id = ProviderIdentity(p);
            const std::wstring name = p.providerId=="antigravity" ? std::wstring(L"Gemini") : p.label;
            const bool fresh = !p.stale && p.status==AiQuotaStatus::Ok;
            const bool aiAged = p.asOfUnixSec > 0 && now > p.asOfUnixSec && (now - p.asOfUnixSec) >= 900;
            const std::wstring badge = !fresh ? aiProblemBadge(p)
                : (!p.plan.empty() && p.plan != name ? p.plan : (aiAged ? FormatQuotaAge(p.asOfUnixSec, now) : L""));
            if (draw) {
                itemOffsets_[id] = ty;
                if (MatchesProvider(activeTarget_.id,p)) itemOffsets_[activeTarget_.id] = ty;
                for (const auto& w : p.windows) itemOffsets_[id + L":" + std::to_wstring(static_cast<int>(w.kind))] = ty;
            }
            const RECT tr = rect(tx, ty, tw, tileH);
            const int idx = target(tr, HitKind::SelectProvider, id);
            if (draw) aiTileRects_[id] = tr;
            subTile(tr, false, idx>=0 && hoveredIndex_==idx, L"ai/" + id);
            const int pad = px(10), ix = tx + pad, iw = tw - pad*2;
            const int hdrH = ph(18);
            text(name, rect(ix, ty + px(9), iw * 56 / 100, hdrH), fg, rich ? 13.5f : 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            text(badge, rect(ix + iw * 44 / 100, ty + px(9), iw * 56 / 100, hdrH), fresh ? muted : warn, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, true);
            if (p.windows.empty()) {
                const bool canSetup = (p.providerId == "antigravity" || p.providerId == "codex") &&
                                      (p.status == AiQuotaStatus::Unavailable || p.status == AiQuotaStatus::AuthRequired);
                const std::wstring hint = canSetup
                    ? Tr(p.status == AiQuotaStatus::AuthRequired ? "popup.ai.click_sign_in" : "popup.ai.click_install")
                    : FormatQuotaStatus(p.status);
                text(hint, rect(ix, ty + ph(38), iw, ph(24)), canSetup ? accent : muted, 11.5f);
                continue;
            }
            const auto& w0 = p.windows[0];
            const int r0 = w0.RemainingPercent();
            const auto c0 = quotaColor(r0);
            const int heroY = ty + ph(rich ? 32.f : 29.f);
            const int heroH = ph(rich ? 32.f : 28.f);
            const float heroFont = (iw < px(136)) ? (rich ? 20.f : 18.5f) : (rich ? 23.5f : 21.f);
            rollingNumber(L"num/ai0/"+id, r0<0?w0.valueText:percent(r0), r0,
                          rect(ix, heroY, iw*56/100, heroH), r0>=0&&r0<=30?c0:fg, heroFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
            const auto cd0 = FormatResetCountdown(w0.resetAtUnixSec,now);
            // Separate "5ч" and countdown cleanly without vertical crowding.
            const int metaH = ph(13.5f);
            text(windowShort(w0), rect(ix+iw*52/100, heroY, iw*48/100, metaH), muted, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM, true);
            text(cd0, rect(ix+iw*42/100, heroY + metaH + px(2), iw*58/100, metaH), muted, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, true, true);
            const int barY = heroY + heroH + px(rich ? 9.f : 7.f);
            bar(ix, barY, iw, r0, L"quota/"+id+L":"+std::to_wstring(static_cast<int>(w0.kind)), c0, rich?5.5f:4.5f);
            if (p.windows.size() >= 2) {
                const auto& w1 = p.windows[1];
                const int r1 = w1.RemainingPercent();
                const auto c1 = quotaColor(r1);
                const int secY = barY + px(rich ? 15.f : 13.f);
                const int secH = ph(20);
                const std::wstring w1Lbl = windowShort(w1);
                const std::wstring w1Pct = r1 < 0 ? w1.valueText : percent(r1);
                const std::wstring w1Rst = FormatResetCountdown(w1.resetAtUnixSec, now);
                const int lblW = std::max(px(26), measure(w1Lbl, 10.5f, DWRITE_FONT_WEIGHT_NORMAL) + px(4));
                const int valW = std::max(px(32), measure(w1Pct, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + px(4));
                const int rstW = w1Rst.empty() ? 0 : std::max(px(30), measure(w1Rst, 10.5f, DWRITE_FONT_WEIGHT_NORMAL) + px(4));
                // Keep the weekly bar generous (>= 28 DIP); omit countdown on very tight narrow tiles so bar never shrinks to a stub.
                const bool showRst = (rstW > 0) && (iw - lblW - valW - rstW - px(10) >= px(28));
                const int usedRight = valW + (showRst ? (rstW + px(4)) : 0);
                const int bx = ix + lblW + px(4);
                const int bw = std::max(px(20), iw - lblW - usedRight - px(10));
                text(w1Lbl, rect(ix, secY, lblW, secH), muted, 10.5f);
                bar(bx, secY + (secH - px(3.5f)) / 2, bw, r1, L"quota/"+id+L":"+std::to_wstring(static_cast<int>(w1.kind)), c1, 3.5f);
                const int pctX = showRst ? (ix + iw - rstW - px(4) - valW) : (ix + iw - valW);
                rollingNumber(L"num/ai1/"+id, w1Pct, r1, rect(pctX, secY, valW, secH),
                              r1>=0&&r1<=30?c1:fg, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
                if (showRst) {
                    text(w1Rst, rect(ix + iw - rstW, secY, rstW, secH), muted, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, true, true);
                }
            }
        }
        y = top + h + gap;
    };

    auto compactSystemSplitDesiredHeight = [&]() -> int {
        return px(10) + ph(18) + px(5) + 3 * ph(20.f) + px(10) - px(2);
    };

    auto renderCompactSystemSplitCard = [&](int boxL, int boxTop, int boxW, int boxH) {
        if (draw) sectionOffsets_[PanelSection::System] = boxTop;
        const int padV = px(10);
        const int padH = px(10);
        const int sL = boxL + padH;
        const int sR = boxL + boxW - padH;
        const int sW = std::max(px(64), sR - sL);
        const int titleH = ph(18);
        cardAt(boxL, boxTop, boxW, boxH);
        if (draw) systemCardRect_ = rect(boxL, boxTop, boxW, boxH);

        const bool sysOpen = popover_.IsVisible() && popover_.Kind() == PopoverKind::SystemDetail;
        int ry = boxTop + padV;
        text(Tr("popup.system.title"), rect(sL, ry, sW, titleH), muted, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        ry += titleH + px(5);

        const int availRowsH = (boxTop + boxH - padV + px(2)) - ry;
        const int rowH = std::max(ph(19.f), std::min(ph(24.f), availRowsH / 3));
        if (availRowsH > rowH * 3 + px(2)) {
            ry += (availRowsH - rowH * 3) / 2;
        }

        const std::wstring gpuSplitVal = sensors_.gpuTempC > 0 ? FormatTempC(sensors_.gpuTempC) : percent(sensors_.gpuPercent);
        const bool gpuOverheated = EvaluateGpuThermalLevel(sensors_.gpuTempC) != MetricLevel::Normal;
        struct SplitMetricRow {
            icons::IconId ic;
            const wchar_t* label;
            std::wstring val;
            int level;
            const wchar_t* key;
            bool hot;
        };
        // CPU / RAM warn by load; GPU only by overheating (a game keeps it at 90-99% legitimately).
        const SplitMetricRow rows[3] = {
            {icons::IconId::Cpu, L"CPU", percent(sensors_.cpuPercent), sensors_.cpuPercent, L"cpu", sensors_.cpuPercent >= 90},
            {icons::IconId::Ram, L"RAM", percent(sensors_.ramPercent), sensors_.ramPercent, L"ram", sensors_.ramPercent >= 90},
            {icons::IconId::Gpu, L"GPU", gpuSplitVal, sensors_.gpuTempC > 0 ? sensors_.gpuTempC : sensors_.gpuPercent, L"gpu", gpuOverheated}
        };
        const int rowsStartY = ry;
        if (draw) {
            const float openAmt = AnimateValue(L"sys/split/open", sysOpen ? 1.0f : 0.0f, design::Motion::kActiveMs);
            if (openAmt > 0.01f) {
                const RECT groupR = rect(sL - px(5), rowsStartY - px(2), sW + px(10), rowH * 3 + px(4));
                fill(groupR, 7.f, D2D1::ColorF(selectFill.r, selectFill.g, selectFill.b, selectFill.a * openAmt));
            }
        }
        for (int i = 0; i < 3; ++i) {
            const auto& m = rows[i];
            const RECT rowR = rect(sL - px(5), ry, sW + px(10), rowH);
            if (draw) {
                itemOffsets_[m.key] = ry;
                systemMetricRects_[m.key] = rowR;
                if (i == 2) itemOffsets_[L"vram"] = ry;
            }
            const int idx = target(rowR, HitKind::SystemMetric, m.key);
            if (draw) {
                const bool hot = idx >= 0 && hoveredIndex_ == idx;
                const float hAmt = AnimateValue(std::wstring(L"sys/") + m.key + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
                if (hAmt > 0.01f) {
                    const D2D1_COLOR_F hCol{hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * hAmt};
                    fill(rowR, 6.f, hCol);
                }
                const bool isHot = m.hot;
                softCanvas_.DrawVectorIcon(
                    m.ic, iconPack_,
                    static_cast<float>(sL + px(6)),
                    static_cast<float>(ry) + rowH * 0.5f,
                    static_cast<float>(px(12.5f)),
                    sysOpen ? accent : (isHot ? warn : muted), false);
            }
            const int valW = std::max(px(40), measure(m.val, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + px(4));
            const int lblX = sL + px(18);
            const int lblW = std::max(px(28), sR - valW - px(4) - lblX);
            text(m.label, rect(lblX, ry, lblW, rowH), sysOpen ? accent : muted, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM);
            const bool isHot = m.hot;
            crossfadeNumber(std::wstring(L"num/sys/") + m.key, m.val, m.level,
                            rect(sR - valW, ry, valW, rowH), isHot ? warn : fg, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
            ry += rowH;
        }
    };

    auto renderSensors = [&]() {
        if (!settings_.sensors) return;
        if (draw) sectionOffsets_[PanelSection::System] = y;
        const bool slimRow = settings_.compactSystem || compact;
        const int top = y;
        const int h = ph(slimRow ? 40.f : (rich ? 68.f : 64.f));
        const int padV = px(slimRow ? 4.f : 5.f);
        // Tiles sit with 6 DIP card inset and 8 DIP inner padding, so content aligns pixel-for-pixel
        // with the global inner grid L..R while hover/active highlights always have generous breathing room.
        const int tileOuterPad = px(6);
        const int innerL = cardL + tileOuterPad;
        const int innerW = std::max(px(120), cardW - tileOuterPad * 2);
        card(top, h);
        if (draw) systemCardRect_ = rect(cardL, top, cardW, h);
        const bool sysOpen = popover_.IsVisible() && popover_.Kind() == PopoverKind::SystemDetail;
        if (draw) {
            const float openAmt = AnimateValue(L"sys/card/open", sysOpen ? 1.0f : 0.0f, design::Motion::kActiveMs);
            if (openAmt > 0.01f) {
                const RECT activeR = rect(innerL, top + padV, innerW, h - padV * 2);
                const D2D1_COLOR_F aCol{selectFill.r, selectFill.g, selectFill.b, selectFill.a * openAmt};
                fill(activeR, subRad, aCol);
            }
        }
        const int colGap = px(4);
        const int cwBase = (innerW - colGap * 2) / 3;
        const int cellH = h - padV * 2;

        auto drawMetricCell = [&](int i, icons::IconId ic, const std::wstring& label, const std::wstring& val,
                                  const std::wstring& hint, int level, const std::wstring& key, bool warnHot) {
            const int cx = innerL + i * (cwBase + colGap);
            const int cw = (i == 2) ? (innerL + innerW - cx) : cwBase;
            const int cy = top + padV;
            const RECT cellR = rect(cx, cy, cw, cellH);
            if (draw) {
                itemOffsets_[key] = cy;
                systemMetricRects_[key] = cellR;
                if (key == L"gpu") itemOffsets_[L"vram"] = cy;
            }
            const int idx = target(cellR, HitKind::SystemMetric, key);
            if (draw) {
                const bool hot = idx >= 0 && hoveredIndex_ == idx;
                const float hAmt = AnimateValue(L"sys/" + key + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
                if (hAmt > 0.01f) {
                    const D2D1_COLOR_F hCol{hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * hAmt};
                    fill(cellR, subRad, hCol);
                }
            }
            if (slimRow) {
                // Compact 1-row strip (~40 DIP): evenly distributed 3 cells with generous inner padding.
                const int padInX = px(6);
                const int icSz = px(14);
                const int gapIv = px(5);
                float vFont = 12.5f;
                int vw = measure(val, vFont, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                if (icSz + gapIv + vw > cw - padInX * 2) {
                    vFont = 11.f;
                    vw = measure(val, vFont, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                }
                const int totalW = std::min(cw - padInX * 2, icSz + gapIv + vw);
                const int sx = cx + std::max(padInX, (cw - totalW) / 2);
                if (draw) {
                    softCanvas_.DrawVectorIcon(ic, iconPack_,
                        static_cast<float>(sx + icSz * 0.5f),
                        static_cast<float>(cy + cellH * 0.5f),
                        static_cast<float>(icSz), sysOpen ? accent : (warnHot ? warn : muted), false);
                }
                const int vx = sx + icSz + gapIv;
                crossfadeNumber(L"num/sys/" + key, val, level, rect(vx, cy, std::max(px(16), cx + cw - vx - padInX), cellH),
                                fg, vFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
                return;
            }
            // Normal modern micro-cell (~64 DIP): clean padding + adaptive RAM/GPU hint that never clips with "...".
            const int padInX = px(7);
            const int padInY = px(6);
            const int contentL = cx + padInX;
            const int contentR = cx + cw - padInX;
            const int contentW = std::max(px(28), contentR - contentL);
            const int row1Y = cy + padInY;
            const int row1H = ph(15);
            const int icSz = px(13.f);
            if (draw) {
                softCanvas_.DrawVectorIcon(ic, iconPack_,
                    static_cast<float>(contentL + icSz * 0.5f),
                    static_cast<float>(row1Y + row1H * 0.5f),
                    static_cast<float>(icSz), sysOpen ? accent : (warnHot ? warn : muted), false);
            }
            const int lblX = contentL + icSz + px(4);
            const int lblW = std::max(px(18), measure(label, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM) + px(1));
            text(label, rect(lblX, row1Y, lblW, row1H), sysOpen ? accent : muted, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM);
            bool hintOnBottom = false;
            std::wstring drawHint = hint;
            const float hintFont = 9.8f;
            if (!drawHint.empty()) {
                const int hx = lblX + lblW + px(2);
                const int hw = contentR - hx;
                const int hintNeed = measure(drawHint, hintFont, DWRITE_FONT_WEIGHT_NORMAL);
                if (hw >= hintNeed + px(3)) {
                    text(drawHint, rect(hx, row1Y, hw, row1H), muted, hintFont, DWRITE_FONT_WEIGHT_NORMAL, true, false);
                } else {
                    hintOnBottom = true;
                }
            }
            const int valY = row1Y + row1H + px(2);
            const int valH = ph(rich ? 20.f : 18.f);
            float vFont = rich ? 15.f : 14.2f;
            if (measure(val, vFont, DWRITE_FONT_WEIGHT_SEMI_BOLD) > contentW) vFont -= 1.5f;
            if (hintOnBottom) {
                const int valNeed = measure(val, vFont, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                const int bhX = contentL + valNeed + px(4);
                const int bhW = contentR - bhX;
                crossfadeNumber(L"num/sys/" + key, val, level, rect(contentL, valY, std::min(contentW, valNeed + px(4)), valH), fg, vFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
                if (measure(drawHint, hintFont, DWRITE_FONT_WEIGHT_NORMAL) + px(2) > bhW) {
                    const std::wstring gbSuffix = L" " + Tr("unit.gb");
                    const size_t gbPos = drawHint.find(gbSuffix);
                    if (gbPos != std::wstring::npos) drawHint.erase(gbPos);
                }
                if (bhW >= measure(drawHint, hintFont, DWRITE_FONT_WEIGHT_NORMAL) + px(2)) {
                    text(drawHint, rect(bhX, valY + px(2), bhW, std::max(px(12), valH - px(2))), muted, hintFont, DWRITE_FONT_WEIGHT_NORMAL, true, false);
                }
            } else {
                crossfadeNumber(L"num/sys/" + key, val, level, rect(contentL, valY, contentW, valH), fg, vFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
            }
            if (level >= 0) {
                bar(contentL, cy + cellH - padInY - px(2.5f), contentW, level, key, warnHot ? warn : neutralBar, 2.5f);
            }
        };

        std::wstring ramHint;
        if (sensors_.ramTotalGb > 0.0) {
            wchar_t buf[32]{};
            swprintf_s(buf, L"%.0f/%.0f", std::round(sensors_.ramUsedGb), std::round(sensors_.ramTotalGb));
            ramHint = std::wstring(buf) + L" " + Tr("unit.gb");
        }
        std::wstring gpuVal = percent(sensors_.gpuPercent);
        std::wstring gpuHint;
        if (sensors_.gpuTempC > 0) {
            if (slimRow) {
                gpuVal = (sensors_.gpuPercent >= 0) ? (percent(sensors_.gpuPercent) + L"·" + std::to_wstring(sensors_.gpuTempC) + L"°")
                                                    : FormatTempC(sensors_.gpuTempC);
            } else {
                // Never duplicate temperature in both hint and main value when gpuPercent < 0.
                if (sensors_.gpuPercent >= 0) {
                    gpuHint = FormatTempC(sensors_.gpuTempC);
                } else {
                    gpuVal = FormatTempC(sensors_.gpuTempC);
                }
            }
        }
        std::wstring cpuVal = percent(sensors_.cpuPercent);
        std::wstring cpuHint;
        if (sensors_.cpuTempC > 0) {
            if (slimRow) {
                cpuVal = (sensors_.cpuPercent >= 0)
                    ? (percent(sensors_.cpuPercent) + L"·" + std::to_wstring(sensors_.cpuTempC) + L"°")
                    : FormatTempC(sensors_.cpuTempC);
            } else {
                cpuHint = FormatTempC(sensors_.cpuTempC);
            }
        }
        const bool cpuOverheated = !sensors_.cpuTempIsAcpi &&
                                   EvaluateCpuThermalLevel(sensors_.cpuTempC) != MetricLevel::Normal;
        // CPU / RAM warn by load (or CPU overheating); GPU only by overheating (a game keeps it at 90-99% legitimately).
        const bool gpuOverheated = EvaluateGpuThermalLevel(sensors_.gpuTempC) != MetricLevel::Normal;
        drawMetricCell(0, icons::IconId::Cpu, L"CPU", cpuVal, cpuHint, sensors_.cpuPercent, L"cpu",
                       sensors_.cpuPercent >= 90 || cpuOverheated);
        drawMetricCell(1, icons::IconId::Ram, L"RAM", percent(sensors_.ramPercent), ramHint, sensors_.ramPercent, L"ram",
                       sensors_.ramPercent >= 90);
        drawMetricCell(2, icons::IconId::Gpu, L"GPU", gpuVal, gpuHint, sensors_.gpuPercent, L"gpu", gpuOverheated);
        y = top + h + gap;
    };

    auto blockOrder = settings_.blockOrder;
    NormalizePopupBlockOrder(blockOrder);
    std::vector<PopupBlockId> visibleBlocks;
    visibleBlocks.reserve(blockOrder.size());
    for (PopupBlockId block : blockOrder) {
        const bool vis =
            (block == PopupBlockId::Audio && settings_.audio) ||
            (block == PopupBlockId::Media && settings_.media && media_.hasSession) ||
            (block == PopupBlockId::Devices && showBatteries_) ||
            (block == PopupBlockId::AiQuotas && showAiQuotas_) ||
            (block == PopupBlockId::Sensors && settings_.sensors);
        if (vis) visibleBlocks.push_back(block);
    }
    for (size_t bi = 0; bi < visibleBlocks.size(); ++bi) {
        const PopupBlockId block = visibleBlocks[bi];
        if (compact && cardW >= px(336) && bi + 1 < visibleBlocks.size()) {
            const PopupBlockId nextBlock = visibleBlocks[bi + 1];
            const bool aiThenSys = (block == PopupBlockId::AiQuotas && nextBlock == PopupBlockId::Sensors);
            const bool sysThenAi = (block == PopupBlockId::Sensors && nextBlock == PopupBlockId::AiQuotas);
            if (aiThenSys || sysThenAi) {
                const int splitGap = px(8);
                const int aiW = (cardW - splitGap) * 58 / 100;
                const int sysW = cardW - splitGap - aiW;
                const int splitH = std::max(compactAiDesiredHeight(), compactSystemSplitDesiredHeight());
                const int top = y;
                if (aiThenSys) {
                    renderCompactAiCard(cardL, top, aiW, splitH, true);
                    renderCompactSystemSplitCard(cardL + aiW + splitGap, top, sysW, splitH);
                } else {
                    renderCompactSystemSplitCard(cardL, top, sysW, splitH);
                    renderCompactAiCard(cardL + sysW + splitGap, top, aiW, splitH, true);
                }
                y = top + splitH + gap;
                ++bi;
                continue;
            }
        }
        switch (block) {
        case PopupBlockId::Audio: renderAudio(); break;
        case PopupBlockId::Media: renderMedia(); break;
        case PopupBlockId::Devices: renderDevices(); break;
        case PopupBlockId::AiQuotas: renderAiQuotas(); break;
        case PopupBlockId::Sensors: renderSensors(); break;
        }
    }

    // ---- Bottom Status Bar & Configurable Vector Quick Action Icon Slots (4A) ----
    std::vector<size_t> visibleQuickIdx;
    visibleQuickIdx.reserve(5);
    for (size_t i = 0; i < quickSlots_.size() && visibleQuickIdx.size() < 5; ++i) {
        if (quickSlots_[i].enabled && quickSlots_[i].type != QuickActionType::None) {
            visibleQuickIdx.push_back(i);
        }
    }
    const bool expandedFooter = (settings_.headerMode == PopupHeaderMode::SmartCompact);
    const bool showQuickRow = settings_.quickActions && !visibleQuickIdx.empty();
    const int actionBtnH = ph(compact ? 34.f : 38.f);
    const int statusRowH = ph(32.f);
    const int footerPadBot = px(10.f);
    int footerH = 0;
    if (expandedFooter) {
        footerH = (showQuickRow ? (actionBtnH + px(8)) : 0) + statusRowH + footerPadBot;
    } else {
        footerH = actionBtnH + footerPadBot;
    }
    if (!draw) return y + footerH + px(2);

    footerTop_ = -1;
    const int fy = std::max(y, scrollOffset_ + viewportHeight_ - footerH);
    footerTop_ = fy - px(4);

    // When content scrolls under the pinned bottom bar, paint a soft fade + clean backing so cards melt smoothly.
    if (height_ > viewportHeight_ && !hc) {
        const auto fadeTint = solidMode
            ? pal.surface.shellSolid
            : (dark_ ? D2DColor(10, 13, 22, 0.90f) : D2DColor(231, 237, 246, 0.92f));
        const int fadeH = px(16);
        softCanvas_.FillVerticalGradient(0.f, static_cast<float>(fy - fadeH), static_cast<float>(width_), static_cast<float>(fadeH),
            D2D1::ColorF(fadeTint.r, fadeTint.g, fadeTint.b, 0.f), fadeTint);
        softCanvas_.FillRoundedRect(0.f, static_cast<float>(fy), static_cast<float>(width_),
            static_cast<float>(scrollOffset_ + viewportHeight_ - fy), 0.f, fadeTint);
    }

    auto drawQuickActionRow = [&](int rowX, int rowY, int rowW, int rowH) {
        const size_t n = visibleQuickIdx.size();
        if (n == 0) return;
        const int qGap = px(6);
        // If KeepAwake or Focus timer is actively running, give that slot extra width so icon + countdown fits cleanly.
        std::vector<int> weights(n, 100);
        std::vector<int> maxWidths(n, px(66.f));
        int totalWeight = 0;
        std::wstring awakeRem;
        if (keepAwake_ != KeepAwakeMode::Off && keepAwakeExpiresAtSec_ > now) {
            awakeRem = FormatKeepAwakeRemaining(static_cast<int>(keepAwakeExpiresAtSec_ - now), true);
        }
        std::wstring focusRem;
        if (focus_.IsActive() && focus_.remainingSeconds > 0) {
            focusRem = FormatTimerRemaining(focus_.remainingSeconds, true);
        }
        for (size_t k = 0; k < n; ++k) {
            const auto& slot = quickSlots_[visibleQuickIdx[k]];
            if (slot.type == QuickActionType::KeepAwake && !awakeRem.empty()) {
                weights[k] = 175;
                maxWidths[k] = px(104.f);
            } else if (slot.type == QuickActionType::FocusTimer && !focusRem.empty()) {
                weights[k] = 175;
                maxWidths[k] = px(104.f);
            }
            totalWeight += weights[k];
        }
        const int availW = std::max(px(80), rowW - qGap * static_cast<int>(n - 1));
        int sumMaxW = 0;
        for (int mw : maxWidths) sumMaxW += mw;
        // 4..5 buttons fill edge-to-edge; 1..3 buttons stay capped to crisp ~66 DIP tiles aligned left.
        const bool fillRow = (n >= 4) || (availW <= sumMaxW);
        int curX = rowX;
        for (size_t k = 0; k < n; ++k) {
            const size_t realIdx = visibleQuickIdx[k];
            const auto& slot = quickSlots_[realIdx];
            int sw = 0;
            if (fillRow) {
                sw = (k + 1 == n) ? std::max(px(28), rowX + rowW - curX)
                                  : std::max(px(28), availW * weights[k] / std::max(1, totalWeight));
            } else {
                sw = std::min(maxWidths[k], std::max(px(28), availW * weights[k] / std::max(1, totalWeight)));
            }
            const RECT sr = rect(curX, rowY, sw, rowH);
            if (slot.type == QuickActionType::KeepAwake) keepSystemAnchorRect_ = sr;
            if (slot.type == QuickActionType::FocusTimer) focusAnchorRect_ = sr;

            bool isActive = false;
            D2D1_COLOR_F semanticTone = D2D1::ColorF(0, 0, 0, 0);
            if (slot.type == QuickActionType::KeepDisplay) {
                isActive = (keepAwake_ == KeepAwakeMode::DisplayAndSystem);
            } else if (slot.type == QuickActionType::KeepAwake) {
                isActive = (keepAwake_ != KeepAwakeMode::Off);
            } else if (slot.type == QuickActionType::FocusTimer) {
                isActive = focus_.IsActive();
            } else if (slot.type == QuickActionType::PowerMode) {
                isActive = (laptopPower_.powerMode == PowerModePreset::Performance);
            } else if (slot.type == QuickActionType::BluetoothToggle) {
                isActive = (radios_.hasBluetooth && radios_.bluetoothOn);
            } else if (slot.type == QuickActionType::WifiToggle) {
                isActive = (radios_.hasWifi && radios_.wifiOn);
            } else if (slot.type == QuickActionType::MicToggle && audio_.micMuted) {
                semanticTone = crit;
            } else if (slot.type == QuickActionType::MuteToggle && audio_.masterMuted) {
                semanticTone = crit;
            }

            pill(sr, HitKind::QuickSlot, isActive, std::to_wstring(realIdx), semanticTone, true);
            const auto fgCol = semanticTone.a > 0.01f ? semanticTone : (isActive ? accentFg : fg);
            const float icSz = static_cast<float>(px(17.5f));
            const float midY = static_cast<float>(sr.top + sr.bottom) * 0.5f;

            bool drewExe = false;
            if (slot.type == QuickActionType::CustomApp && slot.useExeIcon && !slot.target.empty()) {
                const float midX = static_cast<float>(sr.left + sr.right) * 0.5f;
                drewExe = softCanvas_.DrawExeIcon(slot.target, midX, midY, static_cast<float>(px(18.f)));
            }
            if (!drewExe) {
                const icons::IconId ic = IconForQuickSlot(slot, audio_.micMuted, audio_.masterMuted, laptopPower_.powerMode, keepAwake_);
                const bool preferFill = (iconPack_ == CapsuleIconPack::Phosphor) && (isActive || slot.type == QuickActionType::PowerMode);
                const std::wstring& badgeTxt =
                    (slot.type == QuickActionType::KeepAwake) ? awakeRem :
                    (slot.type == QuickActionType::FocusTimer ? focusRem : std::wstring{});
                if (!badgeTxt.empty() && sw >= px(60)) {
                    const int icPx = px(14);
                    const int icGap = px(4);
                    const int tw = measure(badgeTxt, 10.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                    const int contentW = icPx + icGap + tw;
                    const int startX = sr.left + std::max(px(5), (sw - contentW) / 2);
                    softCanvas_.DrawVectorIcon(ic, iconPack_, static_cast<float>(startX + icPx * 0.5f), midY,
                                               static_cast<float>(icPx), fgCol, preferFill);
                    text(badgeTxt, rect(startX + icPx + icGap, rowY, std::max<int>(px(16), static_cast<int>(sr.right) - (startX + icPx + icGap) - px(4)), rowH),
                         fgCol, 10.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, true);
                } else {
                    softCanvas_.DrawVectorIcon(ic, iconPack_, static_cast<float>(sr.left + sr.right) * 0.5f, midY, icSz, fgCol, preferFill);
                }
            }
            curX += sw + qGap;
        }
    };

    if (!expandedFooter) {
        // Compact Footer: single crisp row = Quick Action icon tiles + hairline divider + Refresh / Settings tiles.
        const int toolGap = px(6);
        const int toolW = std::max(px(34), actionBtnH);
        const int toolsW = toolW * 2 + toolGap;
        const int divReserve = showQuickRow ? px(13) : 0;
        if (showQuickRow) {
            drawQuickActionRow(cardL, fy, std::max(px(120), cardW - toolsW - divReserve), actionBtnH);
            if (!hc) {
                const float divX = static_cast<float>(cardR - toolsW - px(7));
                softCanvas_.DrawLine(divX, static_cast<float>(fy + px(7)), divX, static_cast<float>(fy + actionBtnH - px(7)),
                    pal.surface.separator, 1.f);
            }
        }
        const RECT refR = rect(cardR - toolsW, fy, toolW, actionBtnH);
        const RECT setR = rect(cardR - toolW, fy, toolW, actionBtnH);
        pill(refR, HitKind::RefreshAll, false, L"", D2D1::ColorF(0,0,0,0), true);
        softCanvas_.DrawVectorIcon(icons::IconId::Refresh, iconPack_, (refR.left + refR.right) * 0.5f, (refR.top + refR.bottom) * 0.5f, static_cast<float>(px(16.f)), fg, false);
        pill(setR, HitKind::OpenSettings, false, L"", D2D1::ColorF(0,0,0,0), true);
        softCanvas_.DrawVectorIcon(icons::IconId::Settings, iconPack_, (setR.left + setR.right) * 0.5f, (setR.top + setR.bottom) * 0.5f, static_cast<float>(px(16.5f)), fg, false);
        if (!availableUpdateVersion_.empty()) {
            softCanvas_.FillCircle(
                static_cast<float>(setR.right - px(6.5f)),
                static_cast<float>(setR.top + px(6.5f)),
                static_cast<float>(px(2.7f)),
                accent);
        }
    } else {
        // Expanded Bottom Status Bar: quick action icon tiles above + aligned status & power strip below.
        int sy = fy;
        if (showQuickRow) {
            drawQuickActionRow(cardL, sy, cardW, actionBtnH);
            sy += actionBtnH + px(8);
        }
        if (!hc) {
            softCanvas_.DrawLine(static_cast<float>(cardL), static_cast<float>(sy - px(3)),
                                 static_cast<float>(cardR), static_cast<float>(sy - px(3)),
                                 pal.surface.separator, 1.f);
        }
        const int toolBtn = px(29);
        const int toolY = sy + (statusRowH - toolBtn) / 2;
        const int rightReserve = toolBtn * 2 + px(8);
        const int availLeftR = cardR - rightReserve - px(4);
        int curX = cardL; // Strictly flush with left outer card & quick-row axis.

        if (laptopPower_.hasBattery) {
            const bool batLow = laptopPower_.batteryPercent >= 0 && laptopPower_.batteryPercent <= 20 && !laptopPower_.isCharging;
            const auto batCol = batLow ? (laptopPower_.batteryPercent <= 10 ? crit : warn) : fg;
            const icons::IconId batIc = laptopPower_.isCharging ? icons::IconId::BatteryCharging
                                      : batLow ? icons::IconId::BatteryLow : icons::IconId::BatteryFull;
            softCanvas_.DrawVectorIcon(batIc, iconPack_, static_cast<float>(curX + px(8)), static_cast<float>(sy + statusRowH * 0.5f),
                                       static_cast<float>(px(15.f)), batCol, false);
            curX += px(20);
            const std::wstring batStr = percent(laptopPower_.batteryPercent);
            const int batW = std::max(px(34), measure(batStr, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + px(4));
            rollingNumber(L"num/laptopBat", batStr, laptopPower_.batteryPercent, rect(curX, sy, batW, statusRowH),
                          batCol, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
            curX += batW + px(6);
        }

        if (ResolvePowerModeVisible(settings_.powerModeButton, laptopPower_.hasBattery)) {
            const std::wstring modeLbl = Tr(laptopPower_.powerMode == PowerModePreset::Quiet ? "popup.power.quiet"
                                          : laptopPower_.powerMode == PowerModePreset::Performance ? "popup.power.max" : "popup.power.balanced");
            const icons::IconId modeIc = laptopPower_.powerMode == PowerModePreset::Quiet ? icons::IconId::PowerQuiet
                                       : laptopPower_.powerMode == PowerModePreset::Performance ? icons::IconId::PowerMax
                                                                                                : icons::IconId::PowerBalanced;
            const int icPx = px(13);
            const int icGap = px(5);
            const int tw = measure(modeLbl, 11.f, DWRITE_FONT_WEIGHT_MEDIUM);
            const int modeW = std::max(px(74), icPx + icGap + tw + px(18));
            if (curX + modeW <= availLeftR) {
                const RECT mp = rect(curX, toolY, modeW, toolBtn);
                const bool isPerf = laptopPower_.powerMode == PowerModePreset::Performance;
                pill(mp, HitKind::CyclePowerMode, isPerf, L"", D2D1::ColorF(0,0,0,0), true);
                const auto pmCol = isPerf ? accentFg : fg;
                const int contentW = icPx + icGap + tw;
                const int sx = mp.left + std::max(px(6), (modeW - contentW) / 2);
                softCanvas_.DrawVectorIcon(modeIc, iconPack_, static_cast<float>(sx + icPx * 0.5f),
                    static_cast<float>(mp.top + mp.bottom) * 0.5f, static_cast<float>(icPx), pmCol, false);
                text(modeLbl, rect(sx + icPx + icGap, mp.top, std::max<int>(px(20), static_cast<int>(mp.right) - (sx + icPx + icGap) - px(4)), mp.bottom - mp.top),
                     pmCol, 11.f, DWRITE_FONT_WEIGHT_MEDIUM, false);
                curX += modeW + px(6);
            }
        }

        const bool hasAwakeSlot = showQuickRow && std::any_of(quickSlots_.begin(), quickSlots_.end(),
            [&](const PopupQuickSlot& s) {
                return s.enabled && (s.type == QuickActionType::KeepAwake ||
                       (keepAwake_ == KeepAwakeMode::DisplayAndSystem && s.type == QuickActionType::KeepDisplay));
            });
        if (keepAwake_ != KeepAwakeMode::Off && !hasAwakeSlot) {
            std::wstring awLbl = Tr(keepAwake_ == KeepAwakeMode::DisplayAndSystem ? "popup.quick.display_on" : "popup.quick.keep_awake");
            if (keepAwakeExpiresAtSec_ > now) {
                const auto rem = FormatKeepAwakeRemaining(static_cast<int>(keepAwakeExpiresAtSec_ - now));
                if (!rem.empty()) awLbl += L" " + rem;
            }
            const int awW = std::max(px(64), measure(awLbl, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM) + px(16));
            if (curX + awW <= availLeftR) {
                const RECT ar = rect(curX, toolY, awW, toolBtn);
                if (keepAwake_ == KeepAwakeMode::SystemOnly && IsRectEmpty(&keepSystemAnchorRect_)) keepSystemAnchorRect_ = ar;
                pill(ar, keepAwake_ == KeepAwakeMode::DisplayAndSystem ? HitKind::KeepDisplay : HitKind::KeepSystem, true, L"", D2D1::ColorF(0,0,0,0), true);
                const int tw = measure(awLbl, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM);
                text(awLbl, rect(ar.left + std::max(px(4), (awW - tw) / 2), ar.top, awW - px(8), ar.bottom - ar.top),
                     accentFg, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM, false, true);
                curX += awW + px(6);
            }
        }

        if (camera_.hasCamera && camera_.inUse) {
            const std::wstring camLbl = Tr("popup.quick.camera");
            const int camW = std::max(px(62), measure(camLbl, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM) + px(22));
            if (curX + camW <= availLeftR) {
                const RECT cr = rect(curX, toolY, camW, toolBtn);
                pill(cr, HitKind::CameraToggle, false, L"", D2D1::ColorF(0,0,0,0), true);
                softCanvas_.FillCircle(static_cast<float>(cr.left + px(9)), static_cast<float>(cr.top + cr.bottom) * 0.5f,
                    static_cast<float>(px(2.5f)), good);
                text(camLbl, rect(cr.left + px(16), cr.top, camW - px(20), cr.bottom - cr.top),
                     fg, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM);
            }
        }

        // Unified rounded-tile Refresh & Settings buttons matching the compact footer style.
        const RECT refR = rect(cardR - toolBtn * 2 - px(6), toolY, toolBtn, toolBtn);
        const RECT setR = rect(cardR - toolBtn, toolY, toolBtn, toolBtn);
        pill(refR, HitKind::RefreshAll, false, L"", D2D1::ColorF(0,0,0,0), true);
        softCanvas_.DrawVectorIcon(icons::IconId::Refresh, iconPack_, (refR.left + refR.right) * 0.5f, (refR.top + refR.bottom) * 0.5f, static_cast<float>(px(14.5f)), fg, false);
        pill(setR, HitKind::OpenSettings, false, L"", D2D1::ColorF(0,0,0,0), true);
        softCanvas_.DrawVectorIcon(icons::IconId::Settings, iconPack_, (setR.left + setR.right) * 0.5f, (setR.top + setR.bottom) * 0.5f, static_cast<float>(px(15.f)), fg, false);
        if (!availableUpdateVersion_.empty()) {
            softCanvas_.FillCircle(
                static_cast<float>(setR.right - px(5.5f)),
                static_cast<float>(setR.top + px(5.5f)),
                static_cast<float>(px(2.5f)),
                accent);
        }
    }

    return y + footerH;
}

void PopupWindow::RenderGdi(HDC targetDc) {
    if (!softCanvas_.BeginDraw(width_, height_)) return;
    frameTime_ = GetTickCount64(); ++frame_;
    const float tint = BackdropTint(themeStyle_, dark_, appearance_.backdrop, appearance_.tintPercent, useBackdrop_);
    const bool hc = IsHighContrastEnabled();
    softCanvas_.Clear(hc ? D2DFromColorRef(GetSysColor(COLOR_WINDOW)) : D2DColor(0,0,0,0));
    if (!hc) {
        if (liquidBackdropValid_ && !liquidBgPbgra_.empty() &&
            liquidBgW_ == width_ && liquidBgH_ == viewportHeight_) {
            softCanvas_.DrawRoundedImage(
                liquidBgPbgra_.data(), liquidBgW_, liquidBgH_,
                0.f, static_cast<float>(scrollOffset_),
                static_cast<float>(width_), static_cast<float>(viewportHeight_),
                static_cast<float>(DipToPx(8, dpi_)), 1.0f);
        }
        softCanvas_.FillGlassShell(0.f,static_cast<float>(scrollOffset_),static_cast<float>(width_),static_cast<float>(viewportHeight_),
                                   static_cast<float>(DipToPx(8,dpi_)),dark_,tint,themeStyle_);
    }
    LayoutContent(true);
    // Subtle top scroll edge fade when scrolled down past top edge.
    if (!hc && height_ > viewportHeight_ && scrollOffset_ > 2) {
        const bool solidMode = (themeStyle_ == ThemeStyle::CleanSolid) || (appearance_.backdrop == BackdropType::Solid) || !useBackdrop_ || (appearance_.tintPercent >= 100);
        const auto topCol = solidMode
            ? (dark_ ? D2DColor(16, 18, 22, 0.92f) : D2DColor(235, 239, 246, 0.92f))
            : (dark_ ? D2DColor(10, 13, 22, 0.72f) : D2DColor(231, 237, 246, 0.80f));
        softCanvas_.FillVerticalGradient(0.f, static_cast<float>(scrollOffset_), static_cast<float>(width_),
            static_cast<float>(DipToPx(14, dpi_)), topCol, D2D1::ColorF(topCol.r, topCol.g, topCol.b, 0.f));
    }
    const auto accent = D2DFromColorRef(accent_);
    if (keyboardFocus_ && focusedIndex_>=0 && focusedIndex_<static_cast<int>(targets_.size())) {
        const RECT r = targets_[focusedIndex_].rect;
        softCanvas_.FillRoundedRect(static_cast<float>(r.left-2),static_cast<float>(r.top-2),static_cast<float>(r.right-r.left+4),
            static_cast<float>(r.bottom-r.top+4),static_cast<float>(DipToPx(10,dpi_)),D2DColor(0,0,0,0),accent,2.f);
    }
    // Auto-hiding overlay scrollbar: appears smoothly while scrolling, holds 900 ms, fades out over 280 ms.
    if (height_ > viewportHeight_ && lastScrollMs_ != 0) {
        const uint64_t age = frameTime_ >= lastScrollMs_ ? (frameTime_ - lastScrollMs_) : 0;
        float sbAlpha = 0.0f;
        if (age < 900ULL) sbAlpha = 1.0f;
        else if (age < 1180ULL) sbAlpha = 1.0f - static_cast<float>(age - 900ULL) / 280.0f;
        if (sbAlpha > 0.01f) {
            const int trackH = viewportHeight_ - DipToPx(24,dpi_), thumb = std::max(DipToPx(28,dpi_),MulDiv(trackH,viewportHeight_,height_));
            const int top = scrollOffset_ + DipToPx(12,dpi_) + MulDiv(scrollOffset_,trackH-thumb,height_-viewportHeight_);
            softCanvas_.FillRoundedRect(static_cast<float>(width_-DipToPx(6,dpi_)),static_cast<float>(top),static_cast<float>(DipToPx(3,dpi_)),
                static_cast<float>(thumb),static_cast<float>(DipToPx(2,dpi_)),
                dark_ ? D2DColor(255,255,255,.38f * sbAlpha) : D2DColor(0,0,0,.32f * sbAlpha));
        }
    }
    if (!softCanvas_.EndDraw()) return;
    UpdateAnimationTimer();
    if (targetDc) BitBlt(targetDc,0,0,width_,viewportHeight_,softCanvas_.MemoryDc(),0,scrollOffset_,SRCCOPY);
}

bool PopupWindow::CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height) {
    if (!hwnd_ || !visible_) return false;
    RenderGdi(nullptr);
    if (!softCanvas_.Pixels() || softCanvas_.Width() != width_) return false;
    width = width_; height = viewportHeight_;
    const auto* first = softCanvas_.Pixels() + static_cast<size_t>(scrollOffset_) * width_ * 4;
    pixels.assign(first, first + static_cast<size_t>(width) * height * 4);

    // When a native floating PopoverWindow is open, composite it directly over the rendered popup
    // canvas at its real relative screen offset (with soft backdrop blur and elevation shadow)
    // so review sheets show the actual native popover floating above the real popup cards.
    if (popover_.IsVisible()) {
        std::vector<uint8_t> popPx;
        int popW = 0, popH = 0;
        if (popover_.CaptureCanvas(popPx, popW, popH) && popW > 0 && popH > 0) {
            RECT mainRc{}, popRc{};
            GetWindowRect(hwnd_, &mainRc);
            popRc = popover_.WindowRect();
            const int relX = std::clamp(static_cast<int>(popRc.left - mainRc.left), 0, std::max(0, width - popW));
            const int relY = std::clamp(static_cast<int>(popRc.top - mainRc.top), 0, std::max(0, height - popH));
            const int canvasY = scrollOffset_ + relY;

            softCanvas_.BlurRect(relX, canvasY, popW, popH, std::max(4, DipToPx(10, dpi_)));
            if (softCanvas_.ResumeDraw()) {
                // Soft dimming scrim over background popup so the floating popover stands out clearly.
                softCanvas_.FillRoundedRect(0.f, static_cast<float>(scrollOffset_),
                    static_cast<float>(width), static_cast<float>(height),
                    static_cast<float>(DipToPx(8, dpi_)),
                    dark_ ? D2DColor(6, 9, 16, 0.24f) : D2DColor(18, 24, 40, 0.10f));
                const float rx = static_cast<float>(relX);
                const float ry = static_cast<float>(canvasY);
                const float rw = static_cast<float>(popW);
                const float rh = static_cast<float>(popH);
                const float rad = static_cast<float>(DipToPx(8, dpi_));
                softCanvas_.FillRoundedRect(rx - DipToPx(5, dpi_), ry + DipToPx(6, dpi_),
                    rw + DipToPx(10, dpi_), rh + DipToPx(10, dpi_), rad + DipToPx(4, dpi_),
                    D2DColor(0, 0, 0, dark_ ? 0.30f : 0.12f));
                softCanvas_.FillRoundedRect(rx - DipToPx(2, dpi_), ry + DipToPx(2, dpi_),
                    rw + DipToPx(4, dpi_), rh + DipToPx(5, dpi_), rad + DipToPx(2, dpi_),
                    D2DColor(0, 0, 0, dark_ ? 0.20f : 0.08f));
                softCanvas_.DrawRoundedImage(popPx.data(), popW, popH, rx, ry, rw, rh, rad, 1.0f);
                softCanvas_.EndDraw();
                const auto* updated = softCanvas_.Pixels() + static_cast<size_t>(scrollOffset_) * width_ * 4;
                pixels.assign(updated, updated + static_cast<size_t>(width) * height * 4);
            }
        }
    }
    return true;
}

void PopupWindow::RenderD2D() {
    if (!d2dSurface_.Initialize(hwnd_, width_, viewportHeight_)) return;
    ID2D1DeviceContext* ctx = d2dSurface_.BeginDraw();
    if (!ctx) return;
    RenderGdi(nullptr);
    ctx->Clear(D2D1::ColorF(0, 0, 0, 0));
    if (softCanvas_.Width() == width_ && softCanvas_.Height() == height_) {
        ID2D1Bitmap* bitmap = nullptr;
        const auto properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (SUCCEEDED(ctx->CreateBitmap(D2D1::SizeU(width_, height_), softCanvas_.Pixels(),
                                         width_ * 4, properties, &bitmap))) {
            const auto view = D2D1::RectF(0, 0, static_cast<float>(width_), static_cast<float>(viewportHeight_));
            const auto source = D2D1::RectF(0, static_cast<float>(scrollOffset_),
                                            view.right, static_cast<float>(scrollOffset_ + viewportHeight_));
            ctx->DrawBitmap(bitmap, view, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, source);
            bitmap->Release();
        }
    }
    d2dSurface_.EndDrawAndCommit();
}

int PopupWindow::HitTestIndex(POINT pt) const {
    if (pt.y < 0 || pt.y >= viewportHeight_) return -1;
    pt.y += scrollOffset_;
    for (size_t index = targets_.size(); index > 0; --index) {
        const size_t i = index - 1;
        const auto kind = targets_[i].kind;
        if (footerTop_ >= 0 && pt.y >= footerTop_ && !IsFooterKind(kind)) continue;
        if (PointInRect(pt, targets_[i].rect)) return static_cast<int>(i);
    }
    return -1;
}

void PopupWindow::HandleSliderAt(int x, bool forceCommit) {
    const int w = sliderRect_.right - sliderRect_.left;
    if (w <= 0) return;
    const float frac = std::clamp(static_cast<float>(x - sliderRect_.left) / static_cast<float>(w), 0.0f, 1.0f);
    audio_.masterVolume = frac;
    if (frac > 0.005f) audio_.masterMuted = false;
    Render();
    const uint64_t now = GetTickCount64();
    const bool changedEnough = lastCommittedVolume_ < 0.0f || std::abs(frac - lastCommittedVolume_) >= 0.005f;
    if (actions_.onSetVolume && (forceCommit || (changedEnough && (now - lastVolumeCommitMs_) >= 35))) {
        lastVolumeCommitMs_ = now;
        lastCommittedVolume_ = frac;
        actions_.onSetVolume(frac);
    }
}

void PopupWindow::HandleBrightnessSliderAt(int x, bool forceCommit) {
    const int w = brightnessSliderRect_.right - brightnessSliderRect_.left;
    if (w <= 0) return;
    const float frac = std::clamp(static_cast<float>(x - brightnessSliderRect_.left) / static_cast<float>(w), 0.0f, 1.0f);
    const int pct = std::clamp(static_cast<int>(std::lround(frac * 100.f)), 0, 100);
    laptopPower_.brightnessPercent = pct;
    Render();
    const uint64_t now = GetTickCount64();
    const bool changedEnough = lastCommittedBrightness_ < 0 || std::abs(pct - lastCommittedBrightness_) >= 1;
    if (actions_.onSetBrightness && (forceCommit || (changedEnough && (now - lastBrightnessCommitMs_) >= 45))) {
        lastBrightnessCommitMs_ = now;
        lastCommittedBrightness_ = pct;
        actions_.onSetBrightness(pct);
    }
}

void PopupWindow::NotifyTopProcessesInterest() {
    const bool wanted = WantsTopProcesses();
    if (wanted != lastTopProcessesWanted_) {
        lastTopProcessesWanted_ = wanted;
        if (actions_.onTopProcessesWantedChanged) {
            actions_.onTopProcessesWantedChanged(wanted);
        }
    }
}

void PopupWindow::CopyTextToClipboard(const std::wstring& text) const {
    if (text.empty()) return;
    if (!OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        if (void* ptr = GlobalLock(mem)) {
            std::memcpy(ptr, text.c_str(), bytes);
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

std::wstring PopupWindow::TooltipForTarget(const HitTarget& target) const {
    switch (target.kind) {
    case HitKind::OpenSettings:
        if (!availableUpdateVersion_.empty()) {
            return TrFmt("popup.tip.update", {{"version", availableUpdateVersion_}});
        }
        return Tr("popup.tip.settings");
    case HitKind::RefreshAll:
        return Tr("popup.tip.refresh");
    case HitKind::MasterMute:
        return Tr(audio_.masterMuted ? "popup.tip.unmute" : "popup.tip.mute");
    case HitKind::ToggleMixer:
        return Tr("popup.tip.mixer");
    case HitKind::OpenOutputMenu:
        // Full Windows name first: the button itself shows only the short label.
        return audio_.defaultOutputName.empty() ? Tr("popup.tip.select_output")
                                                : audio_.defaultOutputName + L"\n" + Tr("popup.tip.select_output");
    case HitKind::MicMute: {
        const std::wstring action = Tr(audio_.micMuted ? "popup.tip.mic_unmute" : "popup.tip.mic_mute");
        return audio_.defaultInputName.empty() ? action : audio_.defaultInputName + L"\n" + action;
    }
    case HitKind::OpenMicMenu:
        return audio_.defaultInputName.empty() ? Tr("popup.tip.select_mic") : audio_.defaultInputName + L"\n" + Tr("popup.tip.select_mic");
    case HitKind::CameraToggle:
        if (!camera_.accessAllowed) return Tr("popup.tip.cam_blocked");
        if (camera_.inUse) {
            const std::wstring appPart = camera_.activeApp.empty() ? L"" : (L" · " + camera_.activeApp);
            return TrFmt("popup.tip.cam_active", {{"app", appPart}});
        }
        return Tr("popup.tip.cam_idle");
    case HitKind::MediaPrev:
        return Tr("popup.tip.prev_track");
    case HitKind::MediaPlayPause:
        return Tr(media_.isPlaying ? "popup.tip.pause" : "popup.tip.play");
    case HitKind::MediaNext:
        return Tr("popup.tip.next_track");
    case HitKind::CopyMediaTrack:
        return Tr("popup.tip.copy_track");
    case HitKind::CyclePowerMode:
        return Tr("popup.tip.power_mode");
    case HitKind::ExportDiagnostics:
        return Tr("popup.tip.diag");
    case HitKind::KeepDisplay:
        return Tr(keepAwake_ == KeepAwakeMode::DisplayAndSystem
            ? "popup.tip.display_awake_on"
            : "popup.tip.display_awake_off");
    case HitKind::KeepSystem:
        return Tr(keepAwake_ == KeepAwakeMode::SystemOnly
            ? "popup.tip.keep_sys_on"
            : "popup.tip.keep_sys_off");
    case HitKind::QuickSlot: {
        const size_t idx = static_cast<size_t>(_wtoi(target.payload.c_str()));
        if (idx >= quickSlots_.size()) return {};
        const auto& slot = quickSlots_[idx];
        switch (slot.type) {
        case QuickActionType::KeepDisplay:
            return Tr(keepAwake_ == KeepAwakeMode::DisplayAndSystem
                ? "popup.tip.display_awake_on"
                : "popup.tip.display_awake_off");
        case QuickActionType::KeepAwake:
            if (keepAwake_ != KeepAwakeMode::Off) {
                std::wstring line = Tr(keepAwake_ == KeepAwakeMode::DisplayAndSystem
                    ? "popup.tip.keep_awake_active_display"
                    : "popup.tip.keep_awake_active_system");
                const auto now = static_cast<int64_t>(std::time(nullptr));
                if (keepAwakeExpiresAtSec_ > now) {
                    const auto rem = FormatKeepAwakeRemaining(static_cast<int>(keepAwakeExpiresAtSec_ - now), true);
                    if (!rem.empty()) line += L" · " + rem;
                }
                return line + Tr("popup.tip.keep_awake_change");
            }
            return Tr("popup.tip.keep_awake_idle");
        case QuickActionType::FocusTimer:
            if (focus_.IsActive()) {
                std::wstring line = Tr(focus_.phase == FocusPhase::Break ? "capsule.tip.focus_break" : "capsule.tip.focus_work");
                if (focus_.paused) line += Tr("capsule.tip.paused_suffix");
                const auto rem = FormatTimerRemaining(focus_.remainingSeconds, true);
                if (!rem.empty()) line += L" · " + rem;
                return line + Tr("capsule.tip.click_manage");
            }
            return Tr("popup.tip.focus_idle");
        case QuickActionType::ScreenRecord:
            return Tr("popup.tip.screen_record");
        case QuickActionType::BluetoothToggle:
            if (!radios_.accessAllowed || !radios_.hasBluetooth) {
                return Tr("popup.tip.bt_settings");
            }
            return Tr(radios_.bluetoothOn ? "popup.tip.bt_on" : "popup.tip.bt_off");
        case QuickActionType::WifiToggle:
            if (!radios_.accessAllowed || !radios_.hasWifi) {
                return Tr("popup.tip.wifi_settings");
            }
            return Tr(radios_.wifiOn ? "popup.tip.wifi_on" : "popup.tip.wifi_off");
        case QuickActionType::PowerMode: {
            const std::wstring cur = Tr(laptopPower_.powerMode == PowerModePreset::Quiet ? "popup.power.quiet"
                                      : laptopPower_.powerMode == PowerModePreset::Performance ? "popup.power.max" : "popup.power.balanced");
            return TrFmt("popup.tip.power_mode_cur", {{"mode", cur}});
        }
        case QuickActionType::MicToggle:
            return Tr(audio_.micMuted ? "popup.tip.mic_toggle_muted" : "popup.tip.mic_toggle_on");
        case QuickActionType::MuteToggle:
            return Tr(audio_.masterMuted ? "popup.tip.mute_toggle_muted" : "popup.tip.mute_toggle_on");
        default:
            return QuickSlotDisplayLabel(slot);
        }
    }
    case HitKind::SelectDevice: {
        for (const auto& d : batteries_.devices) {
            if (d.id != target.payload) continue;
            std::wstring tip = d.shortName.empty() ? d.name : d.shortName;
            if (d.percent >= 0) tip += L" · " + std::to_wstring(d.percent) + L"%";
            if (d.isCharging) tip += Tr("popup.tip.device_charging");
            if (!d.isConnected) tip += Tr("popup.tip.device_offline");
            else tip += L" · " + FormatBatteryTransport(d.source);
            if (!d.forecastText.empty() && d.isConnected && !d.isCharging) {
                tip += TrFmt("popup.tip.device_estimate", {{"value", d.forecastText}});
            }
            if (d.isRenamed && !d.name.empty() && d.name != tip) {
                tip += TrFmt("popup.tip.device_orig_name", {{"name", d.name}});
            }
            return tip;
        }
        return {};
    }
    case HitKind::SystemMetric:
        if (target.payload == L"cpu") {
            const std::wstring val = sensors_.cpuPercent >= 0 ? (std::to_wstring(sensors_.cpuPercent) + L"%") : L"—";
            if (sensors_.cpuTempC > 0) {
                std::wstring tempPart;
                if (sensors_.cpuTempIsAcpi) {
                    tempPart = Tr("sensor.cpu_temp.acpi_platform") + L" " + FormatTempC(sensors_.cpuTempC);
                } else {
                    tempPart = FormatTempC(sensors_.cpuTempC);
                    const std::wstring src = FormatCpuTempSource(sensors_.cpuTempSource);
                    if (!src.empty()) tempPart += L" (" + src + L")";
                }
                return TrFmt("popup.tip.cpu_temp", {{"value", val}, {"temp", tempPart}});
            }
            return TrFmt("popup.tip.cpu", {{"value", val}});
        }
        if (target.payload == L"ram") {
            std::wstring tip = TrFmt("popup.tip.ram", {{"percent", std::to_wstring(sensors_.ramPercent)}});
            if (sensors_.ramTotalGb > 0.0) tip += L" · " + FormatRamSummary(sensors_.ramUsedGb, sensors_.ramTotalGb);
            return tip + Tr("popup.tip.system_summary_hint");
        }
        if (target.payload == L"gpu" || target.payload == L"vram") {
            std::wstring tip = Tr("popup.tip.gpu");
            if (sensors_.gpuPercent >= 0) tip += L" " + std::to_wstring(sensors_.gpuPercent) + L"%";
            if (sensors_.gpuTempC > 0) tip += L" · " + FormatTempC(sensors_.gpuTempC);
            if (sensors_.vramPercent >= 0 && sensors_.vramTotalGb > 0.0) {
                tip += L"\nVRAM " + FormatRamSummary(sensors_.vramUsedGb, sensors_.vramTotalGb);
            }
            return tip + Tr("popup.tip.system_summary_hint");
        }
        return {};
    default:
        return {};
    }
}

void PopupWindow::UpdateHoverTooltip(int index) {
    if (!hwnd_ || !visible_ || index < 0 || index >= static_cast<int>(targets_.size()) ||
        draggingSlider_ || draggingBrightness_ || popover_.IsVisible()) {
        tooltip_.Hide();
        return;
    }
    const auto& t = targets_[static_cast<size_t>(index)];
    const std::wstring text = TooltipForTarget(t);
    if (text.empty()) {
        tooltip_.Hide();
        return;
    }
    RECT r = t.rect;
    OffsetRect(&r, 0, -scrollOffset_);
    POINT tl{r.left, r.top};
    POINT br{r.right, r.bottom};
    ClientToScreen(hwnd_, &tl);
    ClientToScreen(hwnd_, &br);
    tooltip_.Track(RECT{tl.x, tl.y, br.x, br.y}, text, dpi_, true, 440);
}

void PopupWindow::ActivateTarget(const HitTarget& target) {
    auto cyclePowerMode = [&]() {
        const PowerModePreset nextMode =
            laptopPower_.powerMode == PowerModePreset::Quiet ? PowerModePreset::Balanced
            : laptopPower_.powerMode == PowerModePreset::Balanced ? PowerModePreset::Performance
                                                                  : PowerModePreset::Quiet;
        laptopPower_.powerMode = nextMode;
        if (actions_.onSetPowerMode) actions_.onSetPowerMode(nextMode);
    };

    const bool isPopoverTrigger =
        target.kind == HitKind::ToggleMixer ||
        target.kind == HitKind::OpenOutputMenu ||
        target.kind == HitKind::OpenMicMenu ||
        target.kind == HitKind::SelectDevice ||
        target.kind == HitKind::SelectProvider ||
        target.kind == HitKind::SystemMetric ||
        target.kind == HitKind::KeepSystem ||
        (target.kind == HitKind::QuickSlot && [&]() {
            const size_t idx = static_cast<size_t>(_wtoi(target.payload.c_str()));
            return idx < quickSlots_.size() && quickSlots_[idx].type == QuickActionType::KeepAwake;
        }());
    if (popover_.IsVisible() && !isPopoverTrigger) {
        ClosePopover();
    }

    switch (target.kind) {
    case HitKind::ToggleTheme:
        if (actions_.onToggleTheme) actions_.onToggleTheme();
        break;
    case HitKind::OpenSettings:
        ClosePopover();
        if (actions_.onOpenSettings) actions_.onOpenSettings();
        break;
    case HitKind::MasterMute:
        if (actions_.onToggleMasterMute) actions_.onToggleMasterMute();
        break;
    case HitKind::ToggleMixer:
        if (IsMixerExpanded()) ClosePopover();
        else OpenPopover(PopoverKind::MixerMenu, mixerAnchorRect_);
        return;
    case HitKind::CycleInputDevice:
        if (audio_.inputs.size() > 1 && actions_.onSelectInput) {
            size_t cur = 0;
            for (size_t i = 0; i < audio_.inputs.size(); ++i) {
                if (audio_.inputs[i].isDefaultConsole) { cur = i; break; }
            }
            const size_t next = (cur + 1) % audio_.inputs.size();
            actions_.onSelectInput(audio_.inputs[next].id);
        }
        break;
    case HitKind::MicMute:
        if (actions_.onToggleMicMute) actions_.onToggleMicMute();
        break;
    case HitKind::CameraToggle:
        if (actions_.onToggleCamera) actions_.onToggleCamera();
        break;
    case HitKind::MediaPrev:
        if (actions_.onMediaPrev) actions_.onMediaPrev();
        break;
    case HitKind::MediaPlayPause:
        if (actions_.onMediaPlayPause) actions_.onMediaPlayPause();
        break;
    case HitKind::MediaNext:
        if (actions_.onMediaNext) actions_.onMediaNext();
        break;
    case HitKind::CopyMediaTrack: {
        std::wstring track;
        if (!media_.artist.empty() && !media_.title.empty()) {
            track = media_.artist + L" — " + media_.title;
        } else {
            track = !media_.title.empty() ? media_.title : media_.artist;
        }
        if (!track.empty()) {
            CopyTextToClipboard(track);
            mediaCopiedUntilMs_ = GetTickCount64() + 1500;
        }
        break;
    }
    case HitKind::RefreshAll:
        if (actions_.onRefreshBatteries) actions_.onRefreshBatteries();
        if (actions_.onRefreshAiQuotas) actions_.onRefreshAiQuotas();
        break;
    case HitKind::KeepDisplay:
        if (actions_.onSetKeepAwake) {
            actions_.onSetKeepAwake(
                keepAwake_ == KeepAwakeMode::DisplayAndSystem ? KeepAwakeMode::Off : KeepAwakeMode::DisplayAndSystem);
        }
        break;
    case HitKind::KeepSystem:
        if (keepAwake_ == KeepAwakeMode::SystemOnly) {
            if (actions_.onSetKeepAwakeTimed) actions_.onSetKeepAwakeTimed(KeepAwakeMode::Off, 0);
            else if (actions_.onSetKeepAwake) actions_.onSetKeepAwake(KeepAwakeMode::Off);
        } else if (popover_.IsVisible() && popover_.Kind() == PopoverKind::KeepAwakeMenu) {
            ClosePopover();
            return;
        } else {
            OpenPopover(PopoverKind::KeepAwakeMenu, target.rect);
            return;
        }
        break;
    case HitKind::QuickSlot: {
        const size_t idx = static_cast<size_t>(_wtoi(target.payload.c_str()));
        if (idx >= quickSlots_.size()) break;
        const auto& slot = quickSlots_[idx];
        switch (slot.type) {
        case QuickActionType::KeepDisplay:
            if (actions_.onSetKeepAwake) {
                actions_.onSetKeepAwake(
                    keepAwake_ == KeepAwakeMode::DisplayAndSystem ? KeepAwakeMode::Off : KeepAwakeMode::DisplayAndSystem);
            }
            break;
        case QuickActionType::KeepAwake:
            if (popover_.IsVisible() && popover_.Kind() == PopoverKind::KeepAwakeMenu) {
                ClosePopover();
                return;
            }
            OpenPopover(PopoverKind::KeepAwakeMenu, target.rect);
            return;
        case QuickActionType::FocusTimer:
            if (popover_.IsVisible() && popover_.Kind() == PopoverKind::FocusMenu) {
                ClosePopover();
                return;
            }
            OpenPopover(PopoverKind::FocusMenu, target.rect);
            return;
        case QuickActionType::BluetoothToggle:
            if (actions_.onToggleBluetooth) actions_.onToggleBluetooth();
            break;
        case QuickActionType::WifiToggle:
            if (actions_.onToggleWifi) actions_.onToggleWifi();
            break;
        case QuickActionType::PowerMode:
            cyclePowerMode();
            break;
        case QuickActionType::MicToggle:
            if (actions_.onToggleMicMute) actions_.onToggleMicMute();
            break;
        case QuickActionType::MuteToggle:
            if (actions_.onToggleMasterMute) actions_.onToggleMasterMute();
            break;
        default:
            if (slot.type == QuickActionType::Screenshot || slot.type == QuickActionType::ScreenRecord) {
                // Hide Tamado first so the native Snipping Tool overlay captures the clean screen.
                Hide();
            }
            if (actions_.onRunQuickSlot) {
                actions_.onRunQuickSlot(slot);
            } else if (actions_.onRunCustomButton) {
                const std::wstring uri = slot.type == QuickActionType::CustomApp ? slot.target : QuickActionSystemTarget(slot.type);
                if (!uri.empty()) actions_.onRunCustomButton(uri);
            }
            break;
        }
        break;
    }
    case HitKind::OpenOutputMenu:
        if (popover_.IsVisible() && popover_.Kind() == PopoverKind::OutputMenu) ClosePopover();
        else OpenPopover(PopoverKind::OutputMenu, outputAnchorRect_);
        return;
    case HitKind::OpenMicMenu:
        if (popover_.IsVisible() && popover_.Kind() == PopoverKind::MicMenu) ClosePopover();
        else OpenPopover(PopoverKind::MicMenu, micAnchorRect_);
        return;
    case HitKind::ExpandDevices:
        devicesExpanded_ = !devicesExpanded_;
        activeTarget_ = {PanelSection::Devices};
        break;
    case HitKind::ExpandAi:
        aiExpanded_ = !aiExpanded_;
        activeTarget_ = {PanelSection::AiQuotas};
        break;
    case HitKind::SystemMetric: {
        activeTarget_ = {PanelSection::System, target.payload};
        if (popover_.IsVisible() && popover_.Kind() == PopoverKind::SystemDetail) {
            ClosePopover();
        } else {
            const RECT anchor = !IsRectEmpty(&systemCardRect_) ? systemCardRect_ : target.rect;
            OpenPopover(PopoverKind::SystemDetail, anchor, L"", target.payload);
        }
        return;
    }
    case HitKind::SelectDevice: {
        if (popover_.IsVisible() && popover_.Kind() == PopoverKind::DeviceMenu && popover_.TargetId() == target.payload) {
            ClosePopover();
        } else {
            const auto it = deviceRowRects_.find(target.payload);
            const RECT anchor = (it != deviceRowRects_.end()) ? it->second : target.rect;
            OpenPopover(PopoverKind::DeviceMenu, anchor, target.payload);
        }
        return;
    }
    case HitKind::SelectProvider: {
        if (popover_.IsVisible() && popover_.Kind() == PopoverKind::AiDetail && popover_.TargetId() == target.payload) {
            ClosePopover();
        } else {
            const auto it = aiTileRects_.find(target.payload);
            const RECT anchor = (it != aiTileRects_.end()) ? it->second : target.rect;
            OpenPopover(PopoverKind::AiDetail, anchor, target.payload);
        }
        return;
    }
    case HitKind::CyclePowerMode:
        cyclePowerMode();
        break;
    case HitKind::ExportDiagnostics:
        if (actions_.onExportDiagnostics) actions_.onExportDiagnostics();
        break;
    default:
        break;
    }

    RelayoutWindowHeight();
    Render();
}

LRESULT CALLBACK PopupWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PopupWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<PopupWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<PopupWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT PopupWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
        RefreshTheme();
        return 0;

    case WM_DPICHANGED: {
        const int newDpi = HIWORD(wParam);
        if (newDpi > 0 && newDpi != dpi_) {
            dpi_ = newDpi;
            popover_.Hide(false);  // its size and position were computed for the old DPI
            if (visible_) {
                // Second pass at the new DPI (150% <-> 100% monitors): size first, then the position,
                // clamped into the monitor by ComputePopupRect. The suggested rect is not used: the
                // panel is anchored to the capsule, not to where Windows moved it.
                RelayoutWindowHeight();
                PositionWindow(SWP_NOACTIVATE);
                Render();
            }
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == kMediaHoldTimer) {
            KillTimer(hwnd_, kMediaHoldTimer);
            mediaHoldTimerActive_ = false;
            if (mediaHoldUntilMs_ != 0 && GetTickCount64() >= mediaHoldUntilMs_) {
                mediaHoldUntilMs_ = 0;
                media_ = {};
                prevMediaArtPbgra_.clear();
                mediaArtFade_ = {};
                if (visible_) {
                    RelayoutWindowHeight();
                    Render();
                }
            }
            return 0;
        }
        if (wParam == kAnimationTimer && animationTimer_) {
            const uint64_t now = GetTickCount64();
            if (entrance_.duration) {
                if (!entrance_.Active(now)) entrance_ = {};
                PositionWindow(SWP_NOACTIVATE);
            }
            if (scrollAnim_.duration) {
                const int maxScroll = std::max(0, height_ - viewportHeight_);
                scrollOffset_ = std::clamp(static_cast<int>(std::lround(scrollAnim_.Value(now))), 0, maxScroll);
                if (!scrollAnim_.Active(now)) {
                    scrollOffset_ = std::clamp(static_cast<int>(std::lround(scrollAnim_.to)), 0, maxScroll);
                    scrollAnim_ = {};
                }
            }
            Render();
            return 0;
        }
        break;

    case WM_NCCALCSIZE:
        if (wParam == TRUE) {
            return 0;
        }
        break;

    case WM_NCPAINT:
        return 0;

    case WM_NCHITTEST:
        return HTCLIENT;

    case WM_ERASEBKGND:
        return 1; // предотвращаем белое мигание при перерисовке

    case WM_PAINT:
        if (rendererMode_ == RendererMode::GdiOnly) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            RenderGdi(dc);
            EndPaint(hwnd_, &ps);
            return 0;
        }
        break;

    case WM_MOUSEMOVE: {
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd_;
            TrackMouseEvent(&tme);
            trackingMouse_ = true;
        }
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (draggingSlider_) {
            HandleSliderAt(pt.x, false);
            return 0;
        }
        if (draggingBrightness_) {
            HandleBrightnessSliderAt(pt.x, false);
            return 0;
        }
        const int idx = HitTestIndex(pt);
        if (idx != hoveredIndex_) {
            hoveredIndex_ = idx;
            UpdateHoverTooltip(idx);
            Render();
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        tooltip_.Hide();
        if (hoveredIndex_ != -1) {
            hoveredIndex_ = -1;
            Render();
        }
        return 0;

    case WM_LBUTTONDOWN: {
        tooltip_.Hide();
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int idx = HitTestIndex(pt);
        keyboardFocus_ = false; pressed_ = idx >= 0;
        pressedIndex_ = idx;
        if (pressed_) { pressedTarget_ = targets_[idx]; focusedIndex_ = idx; SetCapture(hwnd_); }
        if (idx >= 0 && targets_[idx].kind == HitKind::VolumeSlider) {
            draggingSlider_ = true;
            lastVolumeCommitMs_ = 0;
            lastCommittedVolume_ = -1.0f;
            HandleSliderAt(pt.x, true);
            return 0;
        }
        if (idx >= 0 && targets_[idx].kind == HitKind::BrightnessSlider) {
            draggingBrightness_ = true;
            lastBrightnessCommitMs_ = 0;
            lastCommittedBrightness_ = -1;
            HandleBrightnessSliderAt(pt.x, true);
            return 0;
        }
        if (pressed_) Render();
        return 0;
    }

    case WM_LBUTTONUP: {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (draggingSlider_) {
            draggingSlider_ = false;
            pressed_ = false;
            pressedIndex_ = -1;
            ReleaseCapture();
            HandleSliderAt(pt.x, true);
            return 0;
        }
        if (draggingBrightness_) {
            draggingBrightness_ = false;
            pressed_ = false;
            pressedIndex_ = -1;
            ReleaseCapture();
            HandleBrightnessSliderAt(pt.x, true);
            return 0;
        }
        const int idx = HitTestIndex(pt);
        const bool same = pressed_ && idx >= 0 && targets_[idx].kind == pressedTarget_.kind && targets_[idx].payload == pressedTarget_.payload;
        const bool hadPress = pressedIndex_ != -1;
        pressed_ = false;
        pressedIndex_ = -1;
        ReleaseCapture();
        if (!same) {
            if (popover_.IsVisible()) ClosePopover();
            if (hadPress) Render();
            return 0;
        }
        const HitTarget target = targets_[idx];
        ActivateTarget(target);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        tooltip_.Hide();
        const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (delta == 0) return 0;
        if (popover_.IsVisible()) return 0;
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd_, &pt);
        const int hit = HitTestIndex(pt);
        if (hit >= 0 && targets_[hit].kind == HitKind::BrightnessSlider) {
            if (laptopPower_.hasBattery && laptopPower_.brightnessPercent >= 0) {
                const int step = delta > 0 ? 5 : -5;
                laptopPower_.brightnessPercent = std::clamp(laptopPower_.brightnessPercent + step, 0, 100);
                if (actions_.onSetBrightness) actions_.onSetBrightness(laptopPower_.brightnessPercent);
                Render();
            }
            return 0;
        }
        if (hit < 0 || targets_[hit].kind != HitKind::VolumeSlider) {
            const int baseScroll = scrollAnim_.duration
                ? static_cast<int>(std::lround(scrollAnim_.to)) : scrollOffset_;
            ScrollTo(baseScroll - MulDiv(delta, DipToPx(56, dpi_), WHEEL_DELTA), true);
            return 0;
        }
        if (!settings_.audio) return 0;
        audio_.masterVolume = std::clamp(audio_.masterVolume + delta / static_cast<float>(WHEEL_DELTA) * .04f, 0.f, 1.f);
        if (audio_.masterVolume > 0.005f) audio_.masterMuted = false;
        if (actions_.onSetVolume) actions_.onSetVolume(audio_.masterVolume);
        Render(); return 0;
    }
    case WM_WINDOWPOSCHANGING: {
        if (visible_ && IsSettingsActive()) {
            auto* wp = reinterpret_cast<WINDOWPOS*>(lParam);
            if (wp && !(wp->flags & SWP_NOZORDER) &&
                (GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0 &&
                ShouldStayBelowSettings()) {
                wp->hwndInsertAfter = settingsHwnd_;
            }
        }
        break;
    }

    case WM_ACTIVATE:
        if (!inContextMenu_ && LOWORD(wParam) == WA_INACTIVE) {
            HWND newActive = reinterpret_cast<HWND>(lParam);
            const bool toPopover = popover_.Hwnd() && newActive == popover_.Hwnd();
            const bool toCapsule = IsCapsuleHwnd(newActive);
            const bool toSettings = settingsHwnd_ && IsWindow(settingsHwnd_) && IsWindowVisible(settingsHwnd_) &&
                (newActive == settingsHwnd_ || (newActive && GetAncestor(newActive, GA_ROOT) == settingsHwnd_));
            if (!toPopover && !toCapsule && !toSettings) {
                lastAutoHideMs_ = GetTickCount64();
                Hide();
            }
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            if (popover_.IsVisible()) {
                ClosePopover();
                hoveredIndex_ = -1;
                return 0;
            }
            Hide();
            return 0;
        }
        if (wParam == VK_TAB && !targets_.empty()) {
            keyboardFocus_ = true;
            const int size = static_cast<int>(targets_.size());
                        const bool backwards = (GetKeyState(VK_SHIFT) & 0x8000)!=0;
            focusedIndex_ = focusedIndex_<0 ? (backwards?size-1:0) : (focusedIndex_+(backwards?size-1:1))%size;
            const auto r = targets_[focusedIndex_].rect;
            if (r.top < scrollOffset_) ScrollTo(r.top-DipToPx(10,dpi_));
            else {
                const auto kind=targets_[focusedIndex_].kind;
                const bool footer = IsFooterKind(kind);
                const int visibleBottom = !footer && footerTop_>=0 ? footerTop_ : scrollOffset_+viewportHeight_;
                if (r.bottom>visibleBottom) ScrollTo(scrollOffset_+r.bottom-visibleBottom+DipToPx(10,dpi_));
            }
            Render(); return 0;
        }
        if (keyboardFocus_ && focusedIndex_ >= 0 && focusedIndex_ < static_cast<int>(targets_.size())) {
            const auto target = targets_[focusedIndex_];
            if (wParam == VK_SPACE || wParam == VK_RETURN) { ActivateTarget(target); return 0; }
            if (target.kind == HitKind::VolumeSlider && (wParam == VK_LEFT || wParam == VK_RIGHT)) {
                audio_.masterVolume = std::clamp(audio_.masterVolume + (wParam == VK_RIGHT ? .02f : -.02f),0.f,1.f);
                if (actions_.onSetVolume) actions_.onSetVolume(audio_.masterVolume);
                Render(); return 0;
            }
        }
        if (height_ > viewportHeight_) {
            const int page = std::max(1, viewportHeight_ - DipToPx(35, dpi_));
            switch (wParam) {
            case VK_PRIOR: ScrollTo(scrollOffset_ - page); return 0;
            case VK_NEXT: ScrollTo(scrollOffset_ + page); return 0;
            case VK_HOME: ScrollTo(0); return 0;
            case VK_END: ScrollTo(height_ - viewportHeight_); return 0;
            }
        }
        break;

    case WM_CAPTURECHANGED:
        draggingSlider_ = false;
        draggingBrightness_ = false;
        pressed_ = false;
        if (pressedIndex_ != -1) {
            pressedIndex_ = -1;
            Render();
        }
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace tamado
