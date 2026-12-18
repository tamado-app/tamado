#pragma once

#include <cstdint>
#include <functional>
#include <vector>
#include <windows.h>

#include "app/AppConfig.h"
#include "audio/FocusTimer.h"
#include "taskbar/TaskbarLayout.h"
#include "ui/SoftD2DCanvas.h"

namespace tamado {

struct FocusToastCallbacks {
    std::function<void(int breakMinutes)> onStartBreak;
    std::function<void(int addMinutes)> onExtendWork;
    std::function<void(int workMinutes)> onStartWork;
    std::function<void()> onDismiss;
};

// Lightweight native glass completion notification shown above the capsule when a Focus
// or Break session finishes. Created strictly on demand and destroyed immediately on dismiss
// (0 bytes RAM and 0 GDI/USER handles while idle).
class FocusToastWindow {
public:
    FocusToastWindow() = default;
    ~FocusToastWindow();

    FocusToastWindow(const FocusToastWindow&) = delete;
    FocusToastWindow& operator=(const FocusToastWindow&) = delete;

    bool Show(
        HINSTANCE hInstance,
        ThemeStyle themeStyle,
        const AppearanceSettings& appearance,
        CapsuleIconPack iconPack,
        bool dark,
        bool highContrast,
        COLORREF accent,
        FocusPhase completedPhase,
        int completedMinutes,
        int lastWorkMinutes,
        const RectI& anchorRect,
        const RectI& monitorRect,
        int dpi,
        FocusToastCallbacks callbacks = {},
        int autoDismissMs = 25000);

    void Destroy();
    bool IsVisible() const { return hwnd_ != nullptr && visible_; }
    HWND Hwnd() const { return hwnd_; }

    // Offscreen snapshot of the rendered premultiplied BGRA canvas (review sheets and tests).
    bool CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height);

private:
    enum class HitKind { None, Close, PrimaryAction, SecondaryAction, Dismiss };
    struct HitTarget {
        RECT rect{};
        HitKind kind = HitKind::None;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    void RefreshBackdrop(const RECT& screenRect);
    void Render();
    void RenderGdi(HDC hdc);
    void DrawContent();
    int HitTest(POINT pt) const;
    void ActivateHit(HitKind kind);

    static constexpr UINT_PTR kAutoDismissTimer = 41;

    HWND hwnd_ = nullptr;
    bool visible_ = false;
    bool hovered_ = false;
    bool trackingMouse_ = false;
    int hoveredIndex_ = -1;
    int pressedIndex_ = -1;
    int dpi_ = 96;
    int width_ = 304;
    int height_ = 104;
    int autoDismissMs_ = 25000;

    ThemeStyle themeStyle_ = ThemeStyle::LiquidGlassLite;
    AppearanceSettings appearance_{};
    CapsuleIconPack iconPack_ = CapsuleIconPack::Filled;
    bool dark_ = true;
    bool highContrast_ = false;
    bool useBackdrop_ = false;
    COLORREF accent_ = RGB(148, 163, 184);

    FocusPhase completedPhase_ = FocusPhase::Work;
    int completedMinutes_ = 25;
    int lastWorkMinutes_ = 25;
    FocusToastCallbacks callbacks_{};

    std::vector<HitTarget> targets_;
    std::vector<uint8_t> backdropPbgra_;
    int backdropW_ = 0;
    int backdropH_ = 0;
    bool backdropValid_ = false;
    SoftD2DCanvas canvas_;
};

} // namespace tamado
