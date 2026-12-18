#include "ui/TooltipWindow.h"

#include <algorithm>
#include <cmath>

#include "app/WinTheme.h"
#include "taskbar/TaskbarLayout.h"
#include "ui/DesignTokens.h"

namespace tamado {

namespace {

constexpr wchar_t kTooltipClassName[] = L"Tamado_TooltipWindow";
constexpr UINT_PTR kDelayTimer = 1;
constexpr UINT_PTR kFadeTimer = 2;
constexpr UINT_PTR kAutoHideTimer = 3;
constexpr uint64_t kWarmSwitchWindowMs = 360ULL;
constexpr UINT kAutoHideMs = 6000U;

struct WrappedLine {
    std::wstring text;
    bool secondary = false;
};

std::vector<WrappedLine> WrapTooltipLines(
    SoftD2DCanvas& canvas,
    const std::wstring& raw,
    float primaryFontPx,
    float secondaryFontPx,
    float maxTextW) {
    std::vector<WrappedLine> out;
    if (raw.empty()) return out;

    size_t pos = 0;
    int paraIdx = 0;
    while (pos <= raw.size()) {
        size_t nl = raw.find(L'\n', pos);
        const std::wstring para = (nl == std::wstring::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);
        const bool isSecondary = (paraIdx > 0);
        const float fontPx = isSecondary ? secondaryFontPx : primaryFontPx;
        const DWRITE_FONT_WEIGHT wt = isSecondary ? DWRITE_FONT_WEIGHT_NORMAL : DWRITE_FONT_WEIGHT_MEDIUM;

        if (para.empty()) {
            if (nl == std::wstring::npos) break;
            pos = nl + 1;
            ++paraIdx;
            continue;
        }

        if (canvas.MeasureText(para.c_str(), fontPx, wt, false) <= maxTextW) {
            out.push_back({para, isSecondary});
        } else {
            // Word-wrap paragraph cleanly without cutting mid-word unless a single word exceeds maxTextW.
            std::wstring current;
            size_t wStart = 0;
            while (wStart < para.size()) {
                while (wStart < para.size() && para[wStart] == L' ') ++wStart;
                if (wStart >= para.size()) break;
                size_t wEnd = para.find(L' ', wStart);
                if (wEnd == std::wstring::npos) wEnd = para.size();
                const std::wstring word = para.substr(wStart, wEnd - wStart);
                const std::wstring candidate = current.empty() ? word : (current + L" " + word);
                if (!current.empty() && canvas.MeasureText(candidate.c_str(), fontPx, wt, false) > maxTextW) {
                    out.push_back({current, isSecondary});
                    current = word;
                } else {
                    current = candidate;
                }
                wStart = wEnd + 1;
            }
            if (!current.empty()) {
                out.push_back({current, isSecondary});
            }
        }

        if (nl == std::wstring::npos) break;
        pos = nl + 1;
        ++paraIdx;
    }

    if (out.size() > 4) out.resize(4);
    return out;
}

} // namespace

RECT ComputeTooltipRect(
    const RECT& anchorScreen,
    const RECT& monitorRect,
    int tipW,
    int tipH,
    int gapPx,
    bool preferAbove) {
    const int margin = std::max(4, gapPx);
    const int monW = std::max(1, static_cast<int>(monitorRect.right - monitorRect.left));
    const int monH = std::max(1, static_cast<int>(monitorRect.bottom - monitorRect.top));
    const int w = std::min(std::max(1, tipW), std::max(1, monW - margin * 2));
    const int h = std::min(std::max(1, tipH), std::max(1, monH - margin * 2));

    const int anchorCx = (anchorScreen.left + anchorScreen.right) / 2;
    int left = anchorCx - w / 2;
    const int minLeft = monitorRect.left + margin;
    const int maxLeft = monitorRect.right - margin - w;
    if (maxLeft >= minLeft) {
        left = std::clamp(left, minLeft, maxLeft);
    } else {
        left = monitorRect.left;
    }

    const int aboveTop = anchorScreen.top - gapPx - h;
    const int belowTop = anchorScreen.bottom + gapPx;
    int top = preferAbove ? aboveTop : belowTop;

    if (preferAbove) {
        if (aboveTop < monitorRect.top + margin && belowTop + h <= monitorRect.bottom - margin) {
            top = belowTop;
        }
    } else {
        if (belowTop + h > monitorRect.bottom - margin && aboveTop >= monitorRect.top + margin) {
            top = aboveTop;
        }
    }

    const int minTop = monitorRect.top + margin;
    const int maxTop = monitorRect.bottom - margin - h;
    if (maxTop >= minTop) {
        top = std::clamp(top, minTop, maxTop);
    } else {
        top = monitorRect.top;
    }

    return RECT{left, top, left + w, top + h};
}

TooltipWindow::~TooltipWindow() {
    Destroy();
}

bool TooltipWindow::Create(HINSTANCE hInstance) {
    if (hwnd_) return true;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &TooltipWindow::WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kTooltipClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
        kTooltipClassName,
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        nullptr,
        nullptr,
        hInstance,
        this);

    canvas_.UseCapsuleFonts();
    return hwnd_ != nullptr;
}

void TooltipWindow::Destroy() {
    StopTimers();
    visible_ = false;
    pendingShow_ = false;
    canvas_.Release();
    canvasW_ = 0;
    canvasH_ = 0;
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void TooltipWindow::Configure(
    ThemeStyle style,
    bool dark,
    bool highContrast,
    COLORREF accent,
    UiFontFamily fontFamily,
    bool animate,
    UiTextScale textScale) {
    const bool changed = (style_ != style) || (dark_ != dark) || (highContrast_ != highContrast) ||
                         (accent_ != accent) || (fontFamily_ != fontFamily) || (animate_ != animate) ||
                         (textScale_ != textScale);
    style_ = style;
    dark_ = dark;
    highContrast_ = highContrast;
    accent_ = accent;
    fontFamily_ = fontFamily;
    textScale_ = textScale;
    animate_ = animate;
    canvas_.SetFontFamily(fontFamily_);
    if (changed && visible_) {
        ShowNow(false);
    }
}

void TooltipWindow::Track(
    const RECT& anchorScreenRect,
    const std::wstring& text,
    int dpi,
    bool preferAbove,
    UINT initialDelayMs) {
    if (!hwnd_) return;
    if (text.empty()) {
        Hide();
        return;
    }

    const bool sameText = (text == text_);
    const bool sameAnchor = EqualRect(&anchorScreen_, &anchorScreenRect) != FALSE;
    const int nextDpi = dpi > 0 ? dpi : 96;

    if (visible_ && sameText && sameAnchor && dpi_ == nextDpi && preferAbove_ == preferAbove) {
        return;
    }

    text_ = text;
    anchorScreen_ = anchorScreenRect;
    dpi_ = nextDpi;
    preferAbove_ = preferAbove;

    const uint64_t now = GetTickCount64();
    const bool warm = visible_ || (lastHideMs_ != 0 && (now - lastHideMs_) <= kWarmSwitchWindowMs);

    if (warm || initialDelayMs == 0) {
        if (delayTimerActive_) {
            KillTimer(hwnd_, kDelayTimer);
            delayTimerActive_ = false;
        }
        pendingShow_ = false;
        ShowNow(!visible_);
        return;
    }

    pendingShow_ = true;
    delayTimerActive_ = SetTimer(hwnd_, kDelayTimer, initialDelayMs, nullptr) != 0;
}

void TooltipWindow::ShowImmediate(
    const RECT& anchorScreenRect,
    const std::wstring& text,
    int dpi,
    bool preferAbove) {
    if (!hwnd_) return;
    if (text.empty()) {
        Hide();
        return;
    }
    if (delayTimerActive_) {
        KillTimer(hwnd_, kDelayTimer);
        delayTimerActive_ = false;
    }
    pendingShow_ = false;
    text_ = text;
    anchorScreen_ = anchorScreenRect;
    dpi_ = dpi > 0 ? dpi : 96;
    preferAbove_ = preferAbove;
    ShowNow(false);
}

void TooltipWindow::Hide() {
    StopTimers();
    pendingShow_ = false;
    if (visible_) {
        lastHideMs_ = GetTickCount64();
        if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
        visible_ = false;
    }
    text_.clear();
    anchorScreen_ = {};
    fade_ = {};
    canvas_.Release();
    canvasW_ = 0;
    canvasH_ = 0;
}

void TooltipWindow::StopTimers() {
    if (!hwnd_) return;
    if (delayTimerActive_) {
        KillTimer(hwnd_, kDelayTimer);
        delayTimerActive_ = false;
    }
    if (fadeTimerActive_) {
        KillTimer(hwnd_, kFadeTimer);
        fadeTimerActive_ = false;
    }
    if (autoHideTimerActive_) {
        KillTimer(hwnd_, kAutoHideTimer);
        autoHideTimerActive_ = false;
    }
}

bool TooltipWindow::RenderSurface(int& outW, int& outH) {
    outW = 0;
    outH = 0;
    if (text_.empty()) return false;

    const float scale = static_cast<float>(dpi_) / 96.0f;
    auto px = [scale](float dip) -> float { return dip * scale; };
    auto ipx = [scale](float dip) -> int { return std::max(1, static_cast<int>(std::lround(dip * scale))); };

    canvas_.SetFontFamily(fontFamily_);
    // Bootstrap factories on a tiny surface if needed so MeasureText works accurately before final sizing.
    if (canvasW_ <= 0 || canvasH_ <= 0) {
        if (!canvas_.BeginDraw(16, 16)) return false;
        canvas_.EndDraw();
    }

    const float tScale = UiTextScaleFactor(textScale_);
    const float primaryFontPx = px(12.0f * tScale);
    const float secondaryFontPx = px(11.0f * tScale);
    const float maxTextW = px(280.0f);
    const auto lines = WrapTooltipLines(canvas_, text_, primaryFontPx, secondaryFontPx, maxTextW);
    if (lines.empty()) return false;

    float textW = 0.0f;
    float totalTextH = 0.0f;
    const float primaryLineH = std::ceil(px(17.0f * tScale));
    const float secondaryLineH = std::ceil(px(15.5f * tScale));
    const float lineGap = std::round(px(2.0f));

    for (size_t i = 0; i < lines.size(); ++i) {
        const float fpx = lines[i].secondary ? secondaryFontPx : primaryFontPx;
        const DWRITE_FONT_WEIGHT wt = lines[i].secondary ? DWRITE_FONT_WEIGHT_NORMAL : DWRITE_FONT_WEIGHT_MEDIUM;
        textW = std::max(textW, std::ceil(canvas_.MeasureText(lines[i].text.c_str(), fpx, wt, false)));
        totalTextH += lines[i].secondary ? secondaryLineH : primaryLineH;
        if (i + 1 < lines.size()) totalTextH += lineGap;
    }

    const int padX = ipx(10.0f);
    const int padY = ipx(6.0f);
    const int shadowPad = highContrast_ ? 1 : ipx(6.0f);
    const int bodyW = std::max(ipx(36.0f), static_cast<int>(std::ceil(textW)) + padX * 2);
    const int bodyH = std::max(ipx(24.0f), static_cast<int>(std::ceil(totalTextH)) + padY * 2);
    const int totalW = bodyW + shadowPad * 2;
    const int totalH = bodyH + shadowPad * 2;

    if (!canvas_.BeginDraw(totalW, totalH)) return false;
    canvas_.SetFontFamily(fontFamily_);
    canvas_.Clear(D2DColor(0, 0, 0, 0));

    const auto pal = design::ResolvePalette(style_, dark_, highContrast_, accent_);
    const float bx = static_cast<float>(shadowPad);
    const float by = static_cast<float>(shadowPad);
    const float bw = static_cast<float>(bodyW);
    const float bh = static_cast<float>(bodyH);
    const float rad = px(style_ == ThemeStyle::Win11Hybrid ? 8.0f : design::Radii::kTooltip);

    if (highContrast_) {
        canvas_.FillRoundedRect(bx, by, bw, bh, rad, pal.surface.tooltipBg, pal.surface.tooltipBorder, 1.0f);
    } else {
        // Two-pass soft elevation shadow inside transparent layered margin.
        const float sOffY = px(2.0f);
        canvas_.FillRoundedRect(
            bx - px(2.5f), by + sOffY, bw + px(5.0f), bh + px(3.0f), rad + px(2.0f),
            D2DColor(0, 0, 0, dark_ ? 0.24f : 0.08f));
        canvas_.FillRoundedRect(
            bx - px(1.0f), by + px(1.0f), bw + px(2.0f), bh + px(1.5f), rad + px(0.8f),
            D2DColor(0, 0, 0, dark_ ? 0.18f : 0.06f));

        const bool glassStyle = (style_ == ThemeStyle::LiquidGlassLite || style_ == ThemeStyle::LiquidGlass);
        if (glassStyle) {
            // Clean dark/light optical tooltip: tonal depth without milky upper sheen or harsh white border.
            canvas_.FillRoundedRect(bx, by, bw, bh, rad, pal.surface.tooltipBg, pal.surface.tooltipBorder, 1.0f);
            const D2D1_COLOR_F bevel = dark_ ? D2DColor(255, 255, 255, 0.065f) : D2DColor(255, 255, 255, 0.72f);
            if (bw > rad * 2.0f + 4.0f) {
                canvas_.DrawLine(bx + rad * 0.7f, by + 1.0f, bx + bw - rad * 0.7f, by + 1.0f, bevel, 1.0f);
            }
        } else {
            canvas_.FillRoundedRect(bx, by, bw, bh, rad, pal.surface.tooltipBg, pal.surface.tooltipBorder, 1.0f);
        }
    }

    float curY = by + static_cast<float>(padY);
    for (size_t i = 0; i < lines.size(); ++i) {
        const float lh = lines[i].secondary ? secondaryLineH : primaryLineH;
        const float fpx = lines[i].secondary ? secondaryFontPx : primaryFontPx;
        const DWRITE_FONT_WEIGHT wt = lines[i].secondary ? DWRITE_FONT_WEIGHT_NORMAL : DWRITE_FONT_WEIGHT_MEDIUM;
        const D2D1_COLOR_F col = lines[i].secondary ? pal.text.secondary : pal.text.primary;
        canvas_.DrawTextBlock(
            lines[i].text.c_str(),
            D2D1::RectF(bx + static_cast<float>(padX), curY, bx + bw - static_cast<float>(padX), curY + lh),
            col,
            fpx,
            wt,
            DWRITE_TEXT_ALIGNMENT_LEADING,
            DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
            nullptr,
            true,
            false);
        curY += lh + lineGap;
    }

    if (!canvas_.EndDraw()) return false;
    canvasW_ = totalW;
    canvasH_ = totalH;
    outW = totalW;
    outH = totalH;
    return true;
}

void TooltipWindow::CommitLayered(BYTE alpha) {
    if (!hwnd_ || !canvas_.MemoryDc() || canvasW_ <= 0 || canvasH_ <= 0) return;
    POINT ptDst{windowRect_.left, windowRect_.top};
    SIZE szWnd{canvasW_, canvasH_};
    POINT ptSrc{0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = alpha;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(hwnd_, nullptr, &ptDst, &szWnd, canvas_.MemoryDc(), &ptSrc, 0, &bf, ULW_ALPHA);
}

void TooltipWindow::ShowNow(bool animateFade) {
    if (!hwnd_ || text_.empty()) return;

    int w = 0;
    int h = 0;
    if (!RenderSurface(w, h)) return;

    const POINT anchorCenter{(anchorScreen_.left + anchorScreen_.right) / 2,
                             (anchorScreen_.top + anchorScreen_.bottom) / 2};
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromPoint(anchorCenter, MONITOR_DEFAULTTONEAREST), &mi)) {
        mi.rcMonitor = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }

    const int shadowPad = highContrast_ ? 1 : std::max(1, DipToPx(6, dpi_));
    const int gap = std::max(2, DipToPx(8, dpi_) - shadowPad);
    windowRect_ = ComputeTooltipRect(anchorScreen_, mi.rcMonitor, w, h, gap, preferAbove_);

    const bool doFade = animateFade && animate_ && SystemAllowsAnimations();
    const uint64_t now = GetTickCount64();
    BYTE startAlpha = 255;
    if (doFade) {
        fade_ = {0.0f, 1.0f, now, design::Motion::kTooltipFadeMs, 0.0f};
        startAlpha = 18;
    } else {
        fade_ = {};
        if (fadeTimerActive_) {
            KillTimer(hwnd_, kFadeTimer);
            fadeTimerActive_ = false;
        }
    }

    SetWindowPos(
        hwnd_,
        HWND_TOPMOST,
        windowRect_.left,
        windowRect_.top,
        w,
        h,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);
    CommitLayered(startAlpha);
    visible_ = true;

    if (doFade) {
        fadeTimerActive_ = SetTimer(hwnd_, kFadeTimer, 16, nullptr) != 0;
    }
    autoHideTimerActive_ = SetTimer(hwnd_, kAutoHideTimer, kAutoHideMs, nullptr) != 0;
}

bool TooltipWindow::CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height) {
    int w = 0;
    int h = 0;
    if (!RenderSurface(w, h) || !canvas_.Pixels()) return false;
    width = w;
    height = h;
    pixels.assign(canvas_.Pixels(), canvas_.Pixels() + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    return true;
}

LRESULT CALLBACK TooltipWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TooltipWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TooltipWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<TooltipWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT TooltipWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_ERASEBKGND:
        return 1;

    case WM_TIMER:
        if (wParam == kDelayTimer) {
            KillTimer(hwnd_, kDelayTimer);
            delayTimerActive_ = false;
            if (pendingShow_ && !text_.empty()) {
                pendingShow_ = false;
                ShowNow(true);
            }
            return 0;
        }
        if (wParam == kFadeTimer) {
            const uint64_t now = GetTickCount64();
            if (!visible_ || !fade_.Active(now)) {
                KillTimer(hwnd_, kFadeTimer);
                fadeTimerActive_ = false;
                fade_ = {};
                if (visible_) CommitLayered(255);
            } else {
                const BYTE a = static_cast<BYTE>(std::clamp(
                    static_cast<int>(std::lround(fade_.Value(now) * 255.0f)), 1, 255));
                CommitLayered(a);
            }
            return 0;
        }
        if (wParam == kAutoHideTimer) {
            Hide();
            return 0;
        }
        break;

    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace tamado
