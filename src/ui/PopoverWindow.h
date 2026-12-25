#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <windows.h>

#include "ai/AiQuotaTypes.h"
#include "app/AppConfig.h"
#include "audio/AudioController.h"
#include "audio/FocusTimer.h"
#include "audio/KeepAwake.h"
#include "battery/BatteryTypes.h"
#include "sensors/SystemSensors.h"
#include "ui/Animation.h"
#include "ui/SoftD2DCanvas.h"
#include "ui/TooltipWindow.h"

namespace tamado {

enum class PopoverKind {
    None = 0,
    OutputMenu,
    MicMenu,
    MixerMenu,
    AiDetail,
    DeviceMenu,
    KeepAwakeMenu,
    FocusMenu,
    SystemDetail
};

struct PopoverState {
    SystemSensorsSnapshot sensors;
    AudioSnapshot audio;
    BatterySnapshot batteries;
    AiQuotaSnapshot aiQuotas;
    std::vector<std::wstring> hiddenCapsuleBatteryIds;
    std::string capsuleQuotaProvider;
    std::wstring targetId;
    std::wstring systemFocusMetric;
    KeepAwakeMode keepAwakeMode = KeepAwakeMode::Off;
    bool keepAwakeIncludeDisplay = false;
    int64_t keepAwakeExpiresAtSec = 0;
    bool keepAwakeShowInCapsule = true;
    int keepAwakeCustomMinutes = 180;
    FocusSnapshot focus;
    bool focusShowInCapsule = true;
    int focusCustomMinutes = 35;
    FocusSoundMode focusSoundMode = FocusSoundMode::Chime;
};

struct PopoverCallbacks {
    std::function<void(const std::wstring&)> onSelectOutput;
    std::function<void(const std::wstring&)> onSelectInput;
    std::function<void(uint32_t, float)> onSetAppVolume;
    std::function<void(uint32_t)> onToggleAppMute;
    std::function<void(const std::wstring&)> onPinBatteryFirst;
    std::function<void(const std::wstring&)> onToggleBatteryInCapsule;
    std::function<void(const std::wstring&)> onHideBattery;
    std::function<void(const std::wstring&)> onForgetBattery;
    std::function<void(const std::wstring&, const std::wstring&)> onRenameBattery;
    std::function<void(const std::wstring&)> onResetBatteryForecast;
    std::function<void()> onRefreshBatteries;
    std::function<void(const std::string&)> onPinAiInCapsule;
    std::function<void()> onRefreshAiQuotas;
    std::function<void(const std::string&)> onSetupAiProvider;
    std::function<void(KeepAwakeMode, int)> onSelectKeepAwake;
    std::function<void(bool)> onToggleKeepAwakeDisplay;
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
    std::function<void(bool hideParentToo)> onDismiss;
};

// Pure placement helper: positions the floating native glass popover near the clicked anchor,
// preferring alignment over the parent popup while strictly clamping within monitor bounds.
RECT ComputePopoverRect(
    const RECT& anchorScreen,
    const RECT& popupScreen,
    const RECT& monitorRect,
    int popW,
    int popH,
    int gapPx);

class PopoverWindow {
public:
    PopoverWindow() = default;
    ~PopoverWindow();

    PopoverWindow(const PopoverWindow&) = delete;
    PopoverWindow& operator=(const PopoverWindow&) = delete;

    bool Create(
        HINSTANCE hInstance,
        HWND ownerHwnd,
        bool releaseResourcesOnHide,
        PopoverCallbacks callbacks = {});

    void Destroy();

    void SetRelatedWindows(const std::vector<HWND>& capsuleHwnds, HWND settingsHwnd) {
        capsuleHwnds_ = capsuleHwnds;
        settingsHwnd_ = settingsHwnd;
        SyncZOrderForSettings();
    }
    void SetRelatedWindows(HWND capsuleHwnd, HWND settingsHwnd) {
        capsuleHwnds_.clear();
        if (capsuleHwnd) capsuleHwnds_.push_back(capsuleHwnd);
        settingsHwnd_ = settingsHwnd;
        SyncZOrderForSettings();
    }
    void SyncZOrderForSettings();

    void Configure(
        ThemeStyle style,
        const AppearanceSettings& appearance,
        CapsuleIconPack iconPack,
        bool dark,
        bool highContrast,
        COLORREF accent);

    void Show(
        PopoverKind kind,
        const PopoverState& state,
        const RECT& anchorScreen,
        const RECT& popupScreen,
        const RECT& monitorRect,
        int dpi);

    void UpdateState(const PopoverState& state);
    void Hide(bool notifyParent = false);
    void Render();

    bool IsVisible() const { return visible_ && kind_ != PopoverKind::None; }
    PopoverKind Kind() const { return kind_; }
    const std::wstring& TargetId() const { return state_.targetId; }
    HWND Hwnd() const { return hwnd_; }
    RECT WindowRect() const { return windowRect_; }

    // Offscreen 32bpp PBGRA capture for review-sheet compositing (no screen capture).
    bool CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height);

private:
    enum class HitKind {
        None,
        Dismiss,
        OutputDevice,
        InputDevice,
        AppMute,
        AppVolumeSlider,
        PinBatteryFirst,
        ToggleBatteryInCapsule,
        StartRenameBattery,
        CommitRenameBattery,
        CancelRenameBattery,
        HideBattery,
        ForgetBattery,
        RefreshBatteries,
        ResetBatteryForecast,
        PinAiInCapsule,
        RefreshAiQuotas,
        SetupAiProvider,
        KeepSystemTimed,
        ToggleKeepAwakeDisplay,
        ToggleKeepAwakeInCapsule,
        KeepAwakeStepDown,
        KeepAwakeStepUp,
        KeepAwakeStartCustom,
        StopKeepAwake,
        FocusStartPreset,
        FocusStepDown,
        FocusStepUp,
        FocusStartCustom,
        FocusTogglePause,
        FocusExtend5,
        FocusStop,
        ToggleFocusInCapsule,
        FocusSetSoundMode
    };

    struct HitTarget {
        RECT rect{};
        HitKind kind = HitKind::None;
        std::wstring payload;
    };

    struct AnimatedMetric {
        Animation animation;
        uint64_t frame = 0;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK RenameEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void BeginRenameDevice(const std::wstring& deviceId, const std::wstring& currentName);
    void EndRenameDevice(bool commit);
    void PositionRenameEdit();

    SIZE MeasureContentSize(int maxW, int maxH);
    int LayoutContent(bool draw);
    void RenderGdi(HDC targetDc);
    int HitTestIndex(POINT pt) const;
    std::wstring TooltipForTarget(const HitTarget& t) const;
    void UpdateHoverTooltip(int index);
    void ActivateTarget(const HitTarget& t);
    void HandleAppSliderAt(uint32_t pid, int x, bool forceCommit);
    float AnimateValue(const std::wstring& key, float target, uint64_t durationMs = 130, float springBounce = 0.0f);
    void UpdateAnimationTimer();
    void PositionWindow(UINT flags);
    bool IsSettingsActive() const;
    void RefreshBackdrop(const RECT& screenRect);
    bool MotionEnabled() const { return appearance_.animate && systemMotion_; }

    HWND hwnd_ = nullptr;
    HWND ownerHwnd_ = nullptr;
    bool IsCapsuleHwnd(HWND h) const {
        if (!h) return false;
        for (HWND c : capsuleHwnds_) {
            if (c == h) return true;
        }
        return false;
    }
    std::vector<HWND> capsuleHwnds_;
    HWND settingsHwnd_ = nullptr;
    bool releaseResourcesOnHide_ = true;
    PopoverCallbacks callbacks_{};

    ThemeStyle themeStyle_ = ThemeStyle::LiquidGlassLite;
    AppearanceSettings appearance_{};
    CapsuleIconPack iconPack_ = CapsuleIconPack::Phosphor;
    bool dark_ = true;
    bool highContrast_ = false;
    COLORREF accent_ = RGB(214, 220, 232);
    bool systemMotion_ = true;
    bool useBackdrop_ = false;

    PopoverKind kind_ = PopoverKind::None;
    PopoverState state_{};
    RECT anchorScreen_{};
    RECT popupScreen_{};
    RECT monitorRect_{};
    RECT windowRect_{};
    int dpi_ = 96;
    int width_ = 320;
    int height_ = 220;
    bool visible_ = false;
    bool ignoringDeactivate_ = false;

    std::vector<HitTarget> targets_;
    TooltipWindow tooltip_;  // full device names behind the short labels
    std::map<uint32_t, RECT> appSliderRects_;
    int hoveredIndex_ = -1;
    int pressedIndex_ = -1;
    bool trackingMouse_ = false;
    uint32_t draggingAppPid_ = 0;
    uint64_t lastCommitMs_ = 0;
    float lastCommittedVol_ = -1.0f;

    std::map<std::wstring, AnimatedMetric> transitions_;
    Animation entrance_;
    uint64_t frameTime_ = 0;
    uint64_t frame_ = 0;
    bool animTimerActive_ = false;

    std::vector<uint8_t> backdropPbgra_;
    int backdropW_ = 0;
    int backdropH_ = 0;
    bool backdropValid_ = false;

    bool renamingDevice_ = false;
    std::wstring renameDeviceId_;
    RECT renameFieldRect_{};
    HWND renameEdit_ = nullptr;
    WNDPROC renameEditPrevProc_ = nullptr;
    HFONT renameEditFont_ = nullptr;
    HBRUSH renameEditBrush_ = nullptr;

    SoftD2DCanvas canvas_;
};

} // namespace tamado
