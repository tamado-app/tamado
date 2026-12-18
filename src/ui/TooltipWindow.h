#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

#include "app/AppConfig.h"
#include "ui/Animation.h"
#include "ui/SoftD2DCanvas.h"

namespace tamado {

// Pure placement helper for tooltips (clamped strictly inside monitor bounds, flips above/below automatically).
RECT ComputeTooltipRect(
    const RECT& anchorScreen,
    const RECT& monitorRect,
    int tipW,
    int tipH,
    int gapPx,
    bool preferAbove);

class TooltipWindow {
public:
    TooltipWindow() = default;
    ~TooltipWindow();

    TooltipWindow(const TooltipWindow&) = delete;
    TooltipWindow& operator=(const TooltipWindow&) = delete;

    bool Create(HINSTANCE hInstance);
    void Destroy();

    void Configure(
        ThemeStyle style,
        bool dark,
        bool highContrast,
        COLORREF accent,
        UiFontFamily fontFamily,
        bool animate,
        UiTextScale textScale = UiTextScale::Normal);

    // Schedules showing the tooltip after initialDelayMs, or switches immediately when warm (adjacent icons).
    void Track(
        const RECT& anchorScreenRect,
        const std::wstring& text,
        int dpi,
        bool preferAbove = true,
        UINT initialDelayMs = 460);

    // Shows immediately without hover delay (useful for deterministic tests and visual review).
    void ShowImmediate(
        const RECT& anchorScreenRect,
        const std::wstring& text,
        int dpi,
        bool preferAbove = true);

    void Hide();

    bool IsVisible() const { return visible_; }
    HWND Hwnd() const { return hwnd_; }
    const std::wstring& Text() const { return text_; }
    RECT WindowRect() const { return windowRect_; }

    bool CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void ShowNow(bool animateFade);
    bool RenderSurface(int& outW, int& outH);
    void CommitLayered(BYTE alpha);
    void StopTimers();

    HWND hwnd_ = nullptr;
    ThemeStyle style_ = ThemeStyle::LiquidGlassLite;
    bool dark_ = true;
    bool highContrast_ = false;
    COLORREF accent_ = RGB(214, 220, 232);
    UiFontFamily fontFamily_ = UiFontFamily::SegoeUiVariable;
    UiTextScale textScale_ = UiTextScale::Normal;
    bool animate_ = true;

    std::wstring text_;
    RECT anchorScreen_{};
    RECT windowRect_{};
    int dpi_ = 96;
    bool preferAbove_ = true;
    bool visible_ = false;
    bool pendingShow_ = false;
    uint64_t lastHideMs_ = 0;

    Animation fade_;
    bool fadeTimerActive_ = false;
    bool delayTimerActive_ = false;
    bool autoHideTimerActive_ = false;

    int canvasW_ = 0;
    int canvasH_ = 0;
    SoftD2DCanvas canvas_;
};

} // namespace tamado
