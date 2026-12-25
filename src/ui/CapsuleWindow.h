#pragma once

#include <array>
#include <functional>
#include <map>
#include <utility>
#include <vector>
#include <windows.h>

#include "ai/AiQuotaTypes.h"
#include "app/AppConfig.h"
#include "battery/BatteryTypes.h"
#include "taskbar/TaskbarLayout.h"
#include "ui/Animation.h"
#include "ui/PanelNavigation.h"
#include "ui/D2DSurface.h"
#include "ui/SoftD2DCanvas.h"
#include "ui/TooltipWindow.h"

namespace tamado {

struct CapsuleBatteryItem {
    DeviceCategory category = DeviceCategory::Other;
    int percent = -1;
    bool isCharging = false;
    bool isLow = false;
    std::wstring id;
    std::wstring name;
    bool operator==(const CapsuleBatteryItem&) const = default;
};

struct CapsuleMetrics {
    int cpuPercent = -1;
    int cpuTempC = -1;
    bool cpuTempIsAcpi = false;
    int ramPercent = 0;
    int gpuTempC = -1;
    bool hasMic = false;
    bool micMuted = false;
    bool hasCamera = false;
    bool cameraAccessAllowed = true;
    bool cameraInUse = false;
    std::wstring cameraActiveApp;
    std::array<bool, 2> quickActionAvailable = {false, false};
    bool mediaPlaying = false;
    bool mediaHasSession = false;
    std::wstring mediaTitle;
    std::wstring mediaArtist;
    std::vector<CapsuleBatteryItem> batteries;
    CapsuleAiSummary aiQuota;
    std::vector<CapsuleAiItem> aiItems;
    int vramPercent = -1;
    std::wstring aiProviderTarget;
    std::wstring aiWindowLabel;
    bool focusVisible = false;
    bool focusIsBreak = false;
    bool focusPaused = false;
    float focusProgress = 0.0f;
    std::wstring focusText;
    bool keepAwakeVisible = false;
    bool keepAwakeDisplay = false;
    std::wstring keepAwakeText;
    bool operator==(const CapsuleMetrics&) const = default;
};

class CapsuleWindow {
public:
    using ClickCallback = std::function<void()>;
    using ActionCallback = std::function<void(int)>;
    using WheelCallback = std::function<void(int)>;
    using TargetCallback = std::function<void(const PanelTarget&)>;

    CapsuleWindow() = default;
    ~CapsuleWindow();

    CapsuleWindow(const CapsuleWindow&) = delete;
    CapsuleWindow& operator=(const CapsuleWindow&) = delete;

    bool Create(
        HINSTANCE hInstance,
        RendererMode rendererMode,
        ThemeStyle themeStyle,
        TargetCallback onLeftClick,
        ClickCallback onRightClick);

    void Destroy();
    void ApplyLayout(const CapsuleLayoutResult& layout, int dpi);
    void UpdateMetrics(const CapsuleMetrics& metrics);
    void ApplySettings(const UserConfig& config);
    void PreviewTint(int percent);
    void RefreshTheme();
    // Sleep / screen off / Win + L: every animation timer (equalizer, number fades, slides) stops.
    void SetSystemPaused(bool paused);
    void Hide();
    void Render();
    void DrawPreview(HDC destination, const RECT& bounds) const;

    HWND Hwnd() const { return hwnd_; }
    bool IsVisible() const { return visible_; }
    void HideTooltip() { tooltip_.Hide(); }
    const TooltipWindow& Tooltip() const { return tooltip_; }
    RectI CurrentRect() const {
        if (hwnd_ && visible_) {
            RECT wr{};
            if (GetWindowRect(hwnd_, &wr) && wr.right > wr.left && wr.bottom > wr.top) {
                return RectI{wr.left, wr.top, wr.right, wr.bottom};
            }
        }
        const int pw = static_cast<int>(pillRect_.right - pillRect_.left);
        if (!rect_.IsEmpty() && pw > 1 && pw < rect_.Width()) {
            const int pxLeft = placedOnLeft_ ? rect_.left : (rect_.right - pw);
            return RectI{pxLeft, rect_.top, pxLeft + pw, rect_.bottom};
        }
        return rect_;
    }
    const wchar_t* D2DDriverType() const { return d2dSurface_.DriverTypeName(); }
    // Offscreen snapshot of the premultiplied BGRA canvas (review sheets and tests).
    bool CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height);
    // True while a number crossfade or a hover / press animation keeps redrawing the capsule (tests).
    bool IsFadeRunning() const { return fadeTimerActive_; }
    // Clickable cells in client pixels (tests and accessibility checks).
    std::vector<std::pair<RECT, PanelTarget>> TargetAreas() const;
    RECT PillRect() const { return pillRect_; }
    RECT MicButtonRect() const { return micButtonRect_; }
    RECT CameraButtonRect() const { return cameraButtonRect_; }
    RECT MediaButtonRect() const { return mediaButtonRect_; }
    RECT QuickActionRect(int index) const {
        return (index >= 0 && index < 2) ? quickActionRects_[static_cast<size_t>(index)] : RECT{};
    }
    void SetMicToggleCallback(ClickCallback onMicToggle) { onMicToggle_ = std::move(onMicToggle); }
    void SetCameraToggleCallback(ClickCallback onCameraToggle) { onCameraToggle_ = std::move(onCameraToggle); }
    void SetQuickActionCallback(ActionCallback onQuickAction) { onQuickAction_ = std::move(onQuickAction); }
    void SetVolumeWheelCallback(WheelCallback onVolumeWheel) { onVolumeWheel_ = std::move(onVolumeWheel); }
    void SetMediaPlayPauseCallback(ClickCallback cb) { onMediaPlayPause_ = std::move(cb); }
    void SetMediaNextCallback(ClickCallback cb) { onMediaNext_ = std::move(cb); }
    void SetMediaPrevCallback(ClickCallback cb) { onMediaPrev_ = std::move(cb); }
    void SetMediaClickWindowMs(UINT ms) { mediaClickWindowMs_ = ms; }
    void ShowVolumeToast(int volumePercent, bool muted);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    PanelTarget TargetAt(POINT point) const;
    void UpdateTooltip(POINT point);
    struct HitArea { RECT rect; PanelTarget target; std::wstring label; };
    RECT pillRect_{};
    RECT micButtonRect_{};
    RECT cameraButtonRect_{};
    RECT mediaButtonRect_{};
    std::array<RECT, 2> quickActionRects_{};
    bool placedOnLeft_ = false;
    std::vector<HitArea> hitAreas_;
    PanelTarget pressedTarget_;
    bool pressed_ = false;
    int pressedControl_ = 0; // 0 none, 1 mic, 2 camera, 3 action0, 4 action1, 5 media
    int hoveredControl_ = 0;
    TooltipWindow tooltip_;
    ThemeStyle themeStyle_ = ThemeStyle::LiquidGlassLite;

    void RenderGdi();
    bool DrawCapsule(int w, int h);
    void MoveTo(int left, int top);
    void StopMove();
    void UpdateEqTimer();
    void UpdateFadeTimer();
    void SyncBackdropMode();
    void RenderD2D();

    HWND hwnd_ = nullptr;
    RendererMode rendererMode_ = RendererMode::GdiOnly;
    CapsuleDensity density_ = CapsuleDensity::Full;
    CapsuleMetrics metrics_{};
    RectI rect_{};
    int dpi_ = 96;
    bool visible_ = false;
    Animation moveX_;
    Animation moveY_;
    AppearanceSettings appearance_;
    CapsuleSettings settings_;
    bool dark_ = true;
    bool highContrast_ = false;
    bool showAi_ = true;
    bool systemMotion_ = true;
    bool systemPaused_ = false;
    bool hovered_ = false;
    bool trackingMouse_ = false;
    bool eqTimerActive_ = false;
    bool fadeTimerActive_ = false;
    UINT fadeTimerMs_ = 0;
    bool toastTimerActive_ = false;
    bool mediaClickTimerActive_ = false;
    int mediaClickCount_ = 0;
    UINT mediaClickWindowMs_ = 280;
    uint64_t volumeToastUntilMs_ = 0;
    int volumeToastPercent_ = 0;
    bool volumeToastMuted_ = false;
    bool acrylicActive_ = false;
    int lastAcrylicW_ = 0;
    int lastAcrylicH_ = 0;
    struct AnimatedState {
        Animation anim;
        uint64_t frame = 0;
    };
    float AnimateState(const std::wstring& key, float target, uint64_t durationMs);

    COLORREF accent_ = RGB(214, 220, 232);
    std::map<std::wstring, NumericTransition> textTransitions_;
    std::map<std::wstring, AnimatedState> stateAnims_;
    uint64_t frameTime_ = 0;
    uint64_t frame_ = 0;

    TargetCallback onLeftClick_;
    ClickCallback onRightClick_;
    ClickCallback onMicToggle_;
    ClickCallback onCameraToggle_;
    ActionCallback onQuickAction_;
    WheelCallback onVolumeWheel_;
    ClickCallback onMediaPlayPause_;
    ClickCallback onMediaNext_;
    ClickCallback onMediaPrev_;

    SoftD2DCanvas softCanvas_;
    D2DSurface d2dSurface_;
};

} // namespace tamado
