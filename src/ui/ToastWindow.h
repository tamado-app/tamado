#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

#include "app/AppConfig.h"
#include "taskbar/TaskbarLayout.h"
#include "ui/SoftD2DCanvas.h"
#include "ui/VectorIcons.h"

namespace tamado {

enum class ToastBadgeTone {
    Accent,
    Good,
    Warn,
    Crit
};

struct ToastAction {
    std::wstring label;
    bool primary = false;
    float weight = 1.0f;
    std::function<void()> onClick;
};

struct ToastContent {
    icons::IconId icon = icons::IconId::Info;
    bool iconFilled = true;
    ToastBadgeTone badgeTone = ToastBadgeTone::Accent;
    std::wstring title;
    std::wstring subtitle;
    std::wstring windowTitle = L"Tamado Notification";
    std::vector<ToastAction> actions;
    std::function<void()> onClose;
    int autoDismissMs = 15000;
};

// Lightweight native glass notification toast shown above the capsule.
// Created strictly on demand and destroyed immediately on dismiss (0 bytes RAM and
// 0 GDI/USER handles while idle). Supports all 4 Tamado themes, Dark/Light, RDP and High Contrast.
class ToastWindow {
public:
    ToastWindow() = default;
    ~ToastWindow();

    ToastWindow(const ToastWindow&) = delete;
    ToastWindow& operator=(const ToastWindow&) = delete;

    bool Show(
        HINSTANCE hInstance,
        ThemeStyle themeStyle,
        const AppearanceSettings& appearance,
        CapsuleIconPack iconPack,
        bool dark,
        bool highContrast,
        COLORREF accent,
        ToastContent content,
        const RectI& anchorRect,
        const RectI& monitorRect,
        int dpi);

    void Destroy();
    bool IsVisible() const { return hwnd_ != nullptr && visible_; }
    HWND Hwnd() const { return hwnd_; }

    // Offscreen snapshot of the rendered premultiplied BGRA canvas (review sheets and tests).
    bool CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height);

private:
    struct HitTarget {
        RECT rect{};
        int actionIndex = -1; // -1 = close button, >= 0 = content_.actions[actionIndex]
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    void ComputeLayoutAndRect(int& outX, int& outY);
    void RefreshBackdrop(const RECT& screenRect);
    void Render();
    void RenderGdi(HDC hdc);
    void DrawContent();
    int HitTest(POINT pt) const;
    void ActivateHit(int actionIndex);

    static constexpr UINT_PTR kAutoDismissTimer = 41;
    static constexpr UINT kLeaveGraceMs = 2500;

    HWND hwnd_ = nullptr;
    bool visible_ = false;
    bool hovered_ = false;
    bool dismissOnLeave_ = false;
    bool trackingMouse_ = false;
    bool correctingSize_ = false;
    int hoveredIndex_ = -1;
    int pressedIndex_ = -1;
    int dpi_ = 96;
    int width_ = 308;
    int height_ = 106;
    bool multiLineSubtitle_ = false;
    RectI anchorRect_{};
    RectI monitorRect_{};

    ThemeStyle themeStyle_ = ThemeStyle::LiquidGlassLite;
    AppearanceSettings appearance_{};
    CapsuleIconPack iconPack_ = CapsuleIconPack::Lucide;
    bool dark_ = true;
    bool highContrast_ = false;
    bool useBackdrop_ = false;
    COLORREF accent_ = RGB(148, 163, 184);

    ToastContent content_{};

    std::vector<HitTarget> targets_;
    std::vector<uint8_t> backdropPbgra_;
    int backdropW_ = 0;
    int backdropH_ = 0;
    bool backdropValid_ = false;
    SoftD2DCanvas canvas_;
};

} // namespace tamado
