#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>
#include <windows.h>

#include "ai/AiQuotaTypes.h"
#include "app/AppConfig.h"
#include "app/WinTheme.h"
#include "audio/AudioController.h"
#include "audio/CameraController.h"
#include "audio/FocusTimer.h"
#include "audio/KeepAwake.h"
#include "audio/MediaController.h"
#include "audio/RadioController.h"
#include "battery/BatteryTypes.h"
#include "sensors/SystemSensors.h"
#include "taskbar/TaskbarLayout.h"
#include "ui/Animation.h"
#include "ui/D2DSurface.h"
#include "ui/PopoverWindow.h"
#include "ui/SoftD2DCanvas.h"
#include "ui/TooltipWindow.h"
#include "ui/PanelNavigation.h"

namespace tamado {

struct PopupActions {
    std::function<void()> onToggleTheme;
    std::function<void()> onOpenSettings;
    std::function<void()> onToggleMasterMute;
    std::function<void(float)> onSetVolume;
    std::function<void(const std::wstring&)> onSelectOutput;
    std::function<void(const std::wstring&)> onSelectInput;
    std::function<void()> onToggleMicMute;
    std::function<void()> onToggleCamera;
    std::function<void(uint32_t, float)> onSetAppVolume;
    std::function<void(uint32_t)> onToggleAppMute;
    std::function<void(bool)> onMixerExpandedChanged;
    std::function<void()> onMediaPrev;
    std::function<void()> onMediaPlayPause;
    std::function<void()> onMediaNext;
    std::function<void()> onRefreshBatteries;
    std::function<void()> onExportDiagnostics;
    std::function<void()> onRefreshAiQuotas;
    std::function<void(KeepAwakeMode)> onSetKeepAwake;
    std::function<void(KeepAwakeMode, int)> onSetKeepAwakeTimed;
    std::function<void(bool)> onToggleKeepAwakeInCapsule;
    std::function<void(int)> onChangeKeepAwakeCustomMinutes;
    std::function<void(int)> onStartFocusWork;
    std::function<void(int)> onStartFocusBreak;
    std::function<void()> onToggleFocusPause;
    std::function<void(int)> onExtendFocus;
    std::function<void()> onStopFocus;
    std::function<void(bool)> onToggleFocusInCapsule;
    std::function<void(int)> onChangeFocusCustomMinutes;
    std::function<void(FocusSoundMode)> onSetFocusSoundMode;
    std::function<void(const std::wstring&)> onRunCustomButton;
    std::function<void(const PopupQuickSlot&)> onRunQuickSlot;
    std::function<void(const std::wstring&)> onPinBatteryFirst;
    std::function<void(const std::wstring&)> onToggleBatteryInCapsule;
    std::function<void(const std::wstring&)> onHideBattery;
    std::function<void(const std::wstring&)> onForgetBattery;
    std::function<void(const std::wstring&, const std::wstring&)> onRenameBattery;
    std::function<void(const std::wstring&)> onResetBatteryForecast;
    std::function<void(const std::string&)> onPinAiInCapsule;
    std::function<void(const std::string&)> onSetupAiProvider;
    std::function<void(bool)> onTopProcessesWantedChanged;
    std::function<void(PowerModePreset)> onSetPowerMode;
    std::function<void(int)> onSetBrightness;
    std::function<void()> onToggleBluetooth;
    std::function<void()> onToggleWifi;
};

class PopupWindow {
public:
    PopupWindow() = default;
    ~PopupWindow();

    PopupWindow(const PopupWindow&) = delete;
    PopupWindow& operator=(const PopupWindow&) = delete;

    bool Create(
        HINSTANCE hInstance,
        RendererMode rendererMode,
        ThemeStyle themeStyle,
        bool releaseResourcesOnHide,
        PopupActions actions = {});

    void Destroy();
    void ShowAt(const RectI& capsuleRect, const RectI& monitorRect, int dpi, bool activateWindow = true);
    void Hide();
    void NavigateTo(const PanelTarget& target);
    const PanelTarget& ActiveTarget() const { return activeTarget_; }
    void SetInContextMenu(bool active) { inContextMenu_ = active; }
    void ApplySettings(const UserConfig& config);
    void PreviewTint(int percent);
    void PreviewWidth(int widthDip);
    void UpdateState(
        const SystemSensorsSnapshot& sensors,
        const AudioSnapshot& audio,
        const MediaSnapshot& media,
        const BatterySnapshot& batteries,
        bool showBatteries,
        const AiQuotaSnapshot& aiQuotas,
        bool showAiQuotas,
        KeepAwakeMode keepAwake,
        const CameraSnapshot& camera = {},
        const LaptopPowerInfo& laptopPower = {},
        int64_t keepAwakeExpiresAtSec = 0,
        const RadioSnapshot& radios = {},
        const FocusSnapshot& focus = {});
    bool IsMixerExpanded() const { return visible_ && popover_.IsVisible() && popover_.Kind() == PopoverKind::MixerMenu; }
    void SetMixerExpanded(bool expanded);
    void RefreshTheme();
    void Render();
    void SetAvailableUpdateVersion(const std::wstring& version);

    HWND Hwnd() const { return hwnd_; }
    HWND PopoverHwnd() const { return popover_.Hwnd(); }
    bool IsVisible() const { return visible_; }
    bool WantsTopProcesses() const {
        return visible_ && settings_.sensors && popover_.IsVisible() && popover_.Kind() == PopoverKind::SystemDetail;
    }
    bool HasOpenOverlay() const { return popover_.IsVisible(); }
    PopoverKind ActivePopoverKind() const { return popover_.IsVisible() ? popover_.Kind() : PopoverKind::None; }
    bool IsMediaHeld() const { return mediaHoldUntilMs_ != 0; }
    // Finds the client-space hit rectangle for a named interactive element (for automated click tests & review sheets).
    bool FindTargetRect(const wchar_t* tag, RECT& outRect) const;
    void SetMediaHoldDurationMs(uint64_t ms) { mediaHoldDurationMs_ = ms; }
    void SetCapsuleHwnds(const std::vector<HWND>& capsuleHwnds) {
        capsuleHwnds_ = capsuleHwnds;
        popover_.SetRelatedWindows(capsuleHwnds_, settingsHwnd_);
    }
    void SetCapsuleHwnd(HWND capsuleHwnd) {
        capsuleHwnds_.clear();
        if (capsuleHwnd) capsuleHwnds_.push_back(capsuleHwnd);
        popover_.SetRelatedWindows(capsuleHwnds_, settingsHwnd_);
    }
    void SetSettingsHwnd(HWND settingsHwnd);
    void SyncZOrderForSettings();
    bool WasAutoHiddenRecently(uint64_t windowMs = 220) const {
        return lastAutoHideMs_ != 0 && (GetTickCount64() - lastAutoHideMs_) <= windowMs;
    }
    const wchar_t* D2DDriverType() const { return d2dSurface_.DriverTypeName(); }
    // Offscreen snapshot of the visible viewport (premultiplied BGRA), no screen capture.
    bool CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height);

private:
    enum class HitKind {
        None,
        ToggleTheme,
        OpenSettings,
        MasterMute,
        VolumeSlider,
        ToggleMixer,
        BrightnessSlider,
        CycleInputDevice,
        MicMute,
        CameraToggle,
        MediaPrev,
        MediaPlayPause,
        MediaNext,
        CopyMediaTrack,
        KeepDisplay,
        KeepSystem,
        QuickSlot,
        ExpandDevices,
        ExpandAi,
        SystemMetric,
        OpenOutputMenu,
        OpenMicMenu,
        SelectDevice,
        SelectProvider,
        RefreshAll,
        CyclePowerMode,
        ExportDiagnostics
    };

    static bool IsFooterKind(HitKind kind) {
        return kind == HitKind::KeepDisplay || kind == HitKind::KeepSystem || kind == HitKind::QuickSlot ||
               kind == HitKind::RefreshAll || kind == HitKind::OpenSettings || kind == HitKind::CyclePowerMode;
    }

    struct HitTarget {
        RECT rect{};
        HitKind kind = HitKind::None;
        std::wstring payload;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    int ComputeDesiredHeightPx();
    int LayoutContent(bool draw);
    void RelayoutWindowHeight(bool recaptureBackdrop = true);
    void UpdateViewport();
    void ScrollTo(int offset, bool smooth = false);
    void RenderGdi(HDC targetDc);
    void RenderD2D();
    int HitTestIndex(POINT pt) const;
    void HandleSliderAt(int x, bool forceCommit = true);
    void HandleBrightnessSliderAt(int x, bool forceCommit = true);
    void ActivateTarget(const HitTarget& target);
    void OpenPopover(PopoverKind kind, const RECT& anchorClient, const std::wstring& targetId = L"", const std::wstring& sysMetric = L"");
    void ClosePopover();
    PopoverState BuildPopoverState(const std::wstring& targetId = L"", const std::wstring& sysMetric = L"") const;
    void RefreshLiquidGlassBackdrop(const RectI& screenRect);
    void NotifyTopProcessesInterest();
    void CopyTextToClipboard(const std::wstring& text) const;
    void UpdateHoverTooltip(int index);
    std::wstring TooltipForTarget(const HitTarget& target) const;
    float AnimateValue(const std::wstring& key, float target, uint64_t durationMs = 210, float springBounce = 0.0f);
    D2D1_COLOR_F AnimateColor(const std::wstring& key, D2D1_COLOR_F target, uint64_t durationMs = 210);
    void UpdateAnimationTimer();
    void PositionWindow(UINT flags);
    bool IsSettingsActive() const;
    bool ShouldStayBelowSettings() const;
    bool MotionEnabled() const { return appearance_.animate && systemMotion_; }

    struct AnimatedMetric {
        Animation animation;
        uint64_t frame = 0;
    };
    std::map<std::wstring, AnimatedMetric> transitions_;
    std::map<std::wstring, NumericTransition> numberTransitions_;
    Animation entrance_;
    Animation scrollAnim_;
    uint64_t lastScrollMs_ = 0;
    uint64_t frameTime_ = 0;
    uint64_t frame_ = 0;
    AppearanceSettings appearance_;
    PopupSettings settings_;
    CapsuleIconPack iconPack_ = CapsuleIconPack::Phosphor;
    bool dark_ = true;
    COLORREF accent_ = RGB(96, 205, 255);
    bool systemMotion_ = true;
    bool animationTimer_ = false;
    UINT animationInterval_ = 0;

    bool useBackdrop_ = false;
    bool inContextMenu_ = false;
    HWND hwnd_ = nullptr;
    bool IsCapsuleHwnd(HWND h) const {
        if (!h) return false;
        for (HWND c : capsuleHwnds_) {
            if (c == h) return true;
        }
        return false;
    }
    std::vector<HWND> capsuleHwnds_;
    HWND settingsHwnd_ = nullptr;
    uint64_t lastAutoHideMs_ = 0;
    RendererMode rendererMode_ = RendererMode::GdiOnly;
    ThemeStyle themeStyle_ = ThemeStyle::Win11Hybrid;
    bool releaseResourcesOnHide_ = true;
    bool visible_ = false;
    int dpi_ = 96;
    int width_ = 376;
    int height_ = 460;
    int viewportHeight_ = 460;
    int scrollOffset_ = 0;
    int outlineWidth_ = 0;
    int outlineHeight_ = 0;
    int outlineDpi_ = 0;

    RectI lastCapsuleRect_{};
    RectI lastMonitorRect_{};
    bool hasLastAnchor_ = false;

    SystemSensorsSnapshot sensors_{};
    AudioSnapshot audio_{};
    MediaSnapshot media_{};
    BatterySnapshot batteries_{};
    bool showBatteries_ = true;
    AiQuotaSnapshot aiQuotas_{};
    bool showAiQuotas_ = true;
    KeepAwakeMode keepAwake_ = KeepAwakeMode::Off;
    bool keepAwakeIncludeDisplay_ = false;
    int64_t keepAwakeExpiresAtSec_ = 0;
    bool keepAwakeShowInCapsule_ = true;
    int keepAwakeCustomMinutes_ = 180;
    FocusSnapshot focus_{};
    bool focusShowInCapsule_ = true;
    int focusCustomMinutes_ = 35;
    FocusSoundMode focusSoundMode_ = FocusSoundMode::Chime;
    CameraSnapshot camera_{};
    LaptopPowerInfo laptopPower_{};
    RadioSnapshot radios_{};
    std::vector<QuickButtonConfig> customButtons_ = {{L"", L"ms-settings:sound"}};
    std::vector<PopupQuickSlot> quickSlots_ = DefaultPopupQuickSlots();
    std::vector<std::wstring> hiddenCapsuleBatteryIds_;
    std::vector<std::wstring> batteryPriorityIds_;
    int batteryLowThreshold_ = 20;
    std::string capsuleQuotaProvider_;
    std::wstring availableUpdateVersion_;
    PopupActions actions_{};

    std::vector<HitTarget> targets_;
    RECT sliderRect_{};
    RECT mixerAnchorRect_{};
    RECT brightnessSliderRect_{};
    RECT outputAnchorRect_{};
    RECT micAnchorRect_{};
    RECT keepSystemAnchorRect_{};
    RECT focusAnchorRect_{};
    RECT systemCardRect_{};
    std::map<std::wstring, RECT> deviceRowRects_;
    std::map<std::wstring, RECT> aiTileRects_;
    std::map<std::wstring, RECT> systemMetricRects_;
    int hoveredIndex_ = -1;
    int pressedIndex_ = -1;
    bool trackingMouse_ = false;
    bool draggingSlider_ = false;
    bool draggingBrightness_ = false;
    uint64_t lastVolumeCommitMs_ = 0;
    float lastCommittedVolume_ = -1.0f;
    uint64_t lastBrightnessCommitMs_ = 0;
    int lastCommittedBrightness_ = -1;
    uint64_t mediaCopiedUntilMs_ = 0;
    uint64_t mediaHoldDurationMs_ = 1800ULL;
    uint64_t mediaHoldUntilMs_ = 0;
    bool mediaHoldTimerActive_ = false;
    std::vector<uint8_t> prevMediaArtPbgra_;
    int prevMediaArtW_ = 0;
    int prevMediaArtH_ = 0;
    Animation mediaArtFade_;
    std::vector<uint8_t> liquidBgPbgra_;
    int liquidBgW_ = 0;
    int liquidBgH_ = 0;
    bool liquidBackdropValid_ = false;
    bool devicesExpanded_ = false;
    bool aiExpanded_ = false;
    bool lastTopProcessesWanted_ = false;
    int focusedIndex_ = -1;
    bool keyboardFocus_ = false;
    int footerTop_ = -1;
    bool pressed_ = false;
    HitTarget pressedTarget_;
    PanelTarget activeTarget_;
    std::map<PanelSection, int> sectionOffsets_;
    std::map<std::wstring, int> itemOffsets_;

    SoftD2DCanvas softCanvas_;
    D2DSurface d2dSurface_;
    TooltipWindow tooltip_;
    PopoverWindow popover_;
};

} // namespace tamado
