#include "ui/PopoverWindow.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <dwmapi.h>
#include <windowsx.h>

#include "ai/AiQuotaLogic.h"
#include "ai/MiniJson.h"
#include "app/WinTheme.h"
#include "battery/BatteryRegistry.h"
#include "sensors/SensorFormat.h"
#include "taskbar/TaskbarLayout.h"
#include "ui/DesignTokens.h"

#ifndef DWMWA_CLOAK
#define DWMWA_CLOAK 13
#endif

namespace tamado {

namespace {

constexpr wchar_t kPopoverClassName[] = L"Tamado_PopoverWindow";
constexpr UINT_PTR kPopoverAnimTimer = 1;

bool PointInRect(POINT pt, const RECT& r) {
    return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

std::wstring ProviderIdentity(const AiProviderSnapshot& provider) {
    return std::wstring(provider.providerId.begin(), provider.providerId.end()) + L":" +
           std::wstring(provider.accountId.begin(), provider.accountId.end());
}

std::wstring FormatProcRam(double ramMb) {
    if (ramMb >= 1024.0) {
        wchar_t buf[32]{};
        swprintf_s(buf, L"%.1f ГБ", ramMb / 1024.0);
        return buf;
    }
    return std::to_wstring(static_cast<int>(ramMb + 0.5)) + L" МБ";
}

} // namespace

RECT ComputePopoverRect(
    const RECT& anchorScreen,
    const RECT& popupScreen,
    const RECT& monitorRect,
    int popW,
    int popH,
    int gapPx) {
    const int margin = std::max(6, gapPx);
    const int monW = std::max(1, static_cast<int>(monitorRect.right - monitorRect.left));
    const int monH = std::max(1, static_cast<int>(monitorRect.bottom - monitorRect.top));
    const int w = std::clamp(popW, 120, std::max(120, monW - margin * 2));
    const int h = std::clamp(popH, 60, std::max(60, monH - margin * 2));

    const int popInset = std::max(8, gapPx);
    int left = anchorScreen.left;
    const int popupW = static_cast<int>(popupScreen.right - popupScreen.left);
    if (popupW > 0 && w <= popupW - popInset * 2) {
        if (left + w > popupScreen.right - popInset) left = popupScreen.right - popInset - w;
        if (left < popupScreen.left + popInset) left = popupScreen.left + popInset;
    } else if (popupW > 0) {
        left = popupScreen.left + (popupW - w) / 2;
    }
    left = std::clamp(left, static_cast<int>(monitorRect.left) + margin,
                      std::max(static_cast<int>(monitorRect.left) + margin, static_cast<int>(monitorRect.right) - margin - w));

    int top = anchorScreen.bottom + gapPx;
    const int preferBottom = popupScreen.bottom > popupScreen.top
        ? std::min(static_cast<int>(popupScreen.bottom) - popInset, static_cast<int>(monitorRect.bottom) - margin)
        : static_cast<int>(monitorRect.bottom) - margin;
    const int preferTop = popupScreen.bottom > popupScreen.top
        ? std::max(static_cast<int>(popupScreen.top) + popInset, static_cast<int>(monitorRect.top) + margin)
        : static_cast<int>(monitorRect.top) + margin;

    if (top + h > preferBottom) {
        const int above = anchorScreen.top - gapPx - h;
        if (above >= preferTop) {
            top = above;
        } else if (above >= static_cast<int>(monitorRect.top) + margin) {
            top = above;
        } else {
            top = preferBottom - h;
        }
    }
    top = std::clamp(top, static_cast<int>(monitorRect.top) + margin,
                     std::max(static_cast<int>(monitorRect.top) + margin, static_cast<int>(monitorRect.bottom) - margin - h));
    return RECT{left, top, left + w, top + h};
}

PopoverWindow::~PopoverWindow() {
    Destroy();
}

bool PopoverWindow::Create(
    HINSTANCE hInstance,
    HWND ownerHwnd,
    bool releaseResourcesOnHide,
    PopoverCallbacks callbacks) {
    ownerHwnd_ = ownerHwnd;
    releaseResourcesOnHide_ = releaseResourcesOnHide;
    callbacks_ = std::move(callbacks);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &PopoverWindow::WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPopoverClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kPopoverClassName,
        L"Tamado Popover",
        WS_POPUP | WS_THICKFRAME,
        0, 0, width_, height_,
        ownerHwnd_,
        nullptr,
        hInstance,
        this);

    if (!hwnd_) return false;
    systemMotion_ = SystemAllowsAnimations();
    tooltip_.Create(hInstance);
    return true;
}

void PopoverWindow::Destroy() {
    Hide(false);
    tooltip_.Destroy();
    canvas_.Release();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void PopoverWindow::RefreshBackdrop(const RECT& screenRect) {
    backdropValid_ = false;
    backdropPbgra_.clear();
    backdropPbgra_.shrink_to_fit();
    backdropW_ = 0;
    backdropH_ = 0;
    if ((themeStyle_ != ThemeStyle::LiquidGlassLite && themeStyle_ != ThemeStyle::LiquidGlass) ||
        !IsTransparencyEnabled() || highContrast_ || appearance_.backdrop == BackdropType::Solid) {
        return;
    }
    std::vector<uint8_t> raw;
    int rw = 0, rh = 0;
    if (!SoftD2DCanvas::CaptureScreenRegionBgra(screenRect, raw, rw, rh)) {
        return;
    }
    const int blurR = std::max(6, DipToPx(8, dpi_) / 2);
    if (SoftD2DCanvas::BuildQuietGlassBackdrop(raw.data(), rw, rh, blurR, backdropPbgra_, dark_)) {
        backdropW_ = rw;
        backdropH_ = rh;
        backdropValid_ = true;
    }
}

void PopoverWindow::Configure(
    ThemeStyle style,
    const AppearanceSettings& appearance,
    CapsuleIconPack iconPack,
    bool dark,
    bool highContrast,
    COLORREF accent) {
    themeStyle_ = style;
    appearance_ = appearance;
    iconPack_ = iconPack;
    dark_ = dark;
    highContrast_ = highContrast;
    accent_ = accent;
    systemMotion_ = SystemAllowsAnimations();
    canvas_.SetFontFamily(appearance_.fontFamily);
    tooltip_.Configure(style, dark, highContrast, accent, appearance_.fontFamily, appearance_.animate, appearance_.textScale);
    if (themeStyle_ != ThemeStyle::LiquidGlassLite && themeStyle_ != ThemeStyle::LiquidGlass) {
        backdropValid_ = false;
        backdropPbgra_.clear();
        backdropW_ = backdropH_ = 0;
    }
    if (hwnd_) {
        useBackdrop_ = ApplyPopupWindowStyle(
            hwnd_, dark_, IsTransparencyEnabled(), highContrast_,
            appearance_.backdrop, themeStyle_, appearance_.tintPercent, backdropValid_);
    }
    if (visible_) Render();
}

void PopoverWindow::Show(
    PopoverKind kind,
    const PopoverState& state,
    const RECT& anchorScreen,
    const RECT& popupScreen,
    const RECT& monitorRect,
    int dpi) {
    if (!hwnd_ || kind == PopoverKind::None) return;

    const bool wasHidden = !visible_;
    kind_ = kind;
    state_ = state;
    anchorScreen_ = anchorScreen;
    popupScreen_ = popupScreen;
    monitorRect_ = monitorRect;
    dpi_ = dpi > 0 ? dpi : 96;
    hoveredIndex_ = -1;
    pressedIndex_ = -1;
    draggingAppPid_ = 0;

    const int popupW = std::max(DipToPx(300, dpi_), static_cast<int>(popupScreen_.right - popupScreen_.left) - DipToPx(20, dpi_));
    const int maxW = std::min(popupW, static_cast<int>(monitorRect_.right - monitorRect_.left) - DipToPx(16, dpi_));
    const int maxH = std::max(DipToPx(120, dpi_), static_cast<int>(monitorRect_.bottom - monitorRect_.top) - DipToPx(24, dpi_));
    const SIZE sz = MeasureContentSize(maxW, maxH);
    width_ = sz.cx;
    height_ = sz.cy;

    windowRect_ = ComputePopoverRect(anchorScreen_, popupScreen_, monitorRect_, width_, height_, DipToPx(6, dpi_));
    width_ = windowRect_.right - windowRect_.left;
    height_ = windowRect_.bottom - windowRect_.top;

    if (!wasHidden && (themeStyle_ == ThemeStyle::LiquidGlassLite || themeStyle_ == ThemeStyle::LiquidGlass)) {
        BOOL cloak = TRUE;
        DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
        DwmFlush();
        RefreshBackdrop(windowRect_);
        useBackdrop_ = ApplyPopupWindowStyle(
            hwnd_, dark_, IsTransparencyEnabled(), highContrast_,
            appearance_.backdrop, themeStyle_, appearance_.tintPercent, backdropValid_);
        PositionWindow(SWP_NOACTIVATE | SWP_SHOWWINDOW);
        visible_ = true;
        Render();
        DwmFlush();
        cloak = FALSE;
        DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
        return;
    }

    if (wasHidden) {
        RefreshBackdrop(windowRect_);
    }
    useBackdrop_ = ApplyPopupWindowStyle(
        hwnd_, dark_, IsTransparencyEnabled(), highContrast_,
        appearance_.backdrop, themeStyle_, appearance_.tintPercent, backdropValid_);

    if (MotionEnabled()) {
        entrance_ = {0.0f, 1.0f, GetTickCount64(), design::Motion::kPopoverOpenMs, design::Motion::kPopoverBounce};
    } else {
        entrance_ = {};
    }

    if (wasHidden) {
        BOOL cloak = TRUE;
        DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
        PositionWindow(SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        visible_ = true;
        Render();
        DwmFlush();
        cloak = FALSE;
        DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
    } else {
        PositionWindow(SWP_NOACTIVATE | SWP_SHOWWINDOW);
        visible_ = true;
        Render();
    }
}

void PopoverWindow::UpdateState(const PopoverState& state) {
    if (!visible_ || kind_ == PopoverKind::None) return;
    float draggedVol = 0.0f;
    bool draggedMuted = false;
    if (draggingAppPid_ != 0) {
        for (const auto& s : state_.audio.sessions) {
            if (s.pid == draggingAppPid_) {
                draggedVol = s.volume;
                draggedMuted = s.muted;
                break;
            }
        }
    }
    const std::wstring keepTarget = state_.targetId;
    const std::wstring keepFocus = state_.systemFocusMetric;
    state_ = state;
    if (state_.targetId.empty()) state_.targetId = keepTarget;
    if (state_.systemFocusMetric.empty()) state_.systemFocusMetric = keepFocus;
    if (draggingAppPid_ != 0) {
        for (auto& s : state_.audio.sessions) {
            if (s.pid == draggingAppPid_) {
                s.volume = draggedVol;
                s.muted = draggedMuted;
                break;
            }
        }
    }
    // Re-measure in case top processes or mixer sessions arrived asynchronously.
    const int popupW = std::max(DipToPx(300, dpi_), static_cast<int>(popupScreen_.right - popupScreen_.left) - DipToPx(20, dpi_));
    const int maxW = std::min(popupW, static_cast<int>(monitorRect_.right - monitorRect_.left) - DipToPx(16, dpi_));
    const int maxH = std::max(DipToPx(120, dpi_), static_cast<int>(monitorRect_.bottom - monitorRect_.top) - DipToPx(24, dpi_));
    const SIZE sz = MeasureContentSize(maxW, maxH);
    if (sz.cx != width_ || sz.cy != height_) {
        width_ = sz.cx;
        height_ = sz.cy;
        windowRect_ = ComputePopoverRect(anchorScreen_, popupScreen_, monitorRect_, width_, height_, DipToPx(6, dpi_));
        width_ = windowRect_.right - windowRect_.left;
        height_ = windowRect_.bottom - windowRect_.top;
        if (themeStyle_ == ThemeStyle::LiquidGlassLite || themeStyle_ == ThemeStyle::LiquidGlass) {
            BOOL cloak = TRUE;
            DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
            DwmFlush();
            RefreshBackdrop(windowRect_);
            useBackdrop_ = ApplyPopupWindowStyle(
                hwnd_, dark_, IsTransparencyEnabled(), highContrast_,
                appearance_.backdrop, themeStyle_, appearance_.tintPercent, backdropValid_);
            PositionWindow(SWP_NOACTIVATE);
            Render();
            DwmFlush();
            cloak = FALSE;
            DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
            return;
        }
        PositionWindow(SWP_NOACTIVATE);
    }
    Render();
}

void PopoverWindow::Hide(bool notifyParent) {
    if (!hwnd_) return;
    if (animTimerActive_) {
        KillTimer(hwnd_, kPopoverAnimTimer);
        animTimerActive_ = false;
    }
    entrance_ = {};
    transitions_.clear();
    if (draggingAppPid_ != 0 || pressedIndex_ != -1) {
        draggingAppPid_ = 0;
        pressedIndex_ = -1;
        ReleaseCapture();
    }
    hoveredIndex_ = -1;
    trackingMouse_ = false;
    tooltip_.Hide();
    const bool wasVisible = visible_;
    visible_ = false;
    kind_ = PopoverKind::None;
    if (wasVisible) {
        ignoringDeactivate_ = true;
        ShowWindow(hwnd_, SW_HIDE);
        ignoringDeactivate_ = false;
    }
    if (releaseResourcesOnHide_) {
        backdropValid_ = false;
        backdropPbgra_.clear();
        backdropPbgra_.shrink_to_fit();
        backdropW_ = backdropH_ = 0;
        targets_.clear();
        targets_.shrink_to_fit();
        canvas_.Release();
    }
    if (notifyParent && callbacks_.onDismiss) {
        callbacks_.onDismiss(false);
    }
}

void PopoverWindow::PositionWindow(UINT flags) {
    if (!hwnd_) return;
    const int slide = DipToPx(6, dpi_);
    const uint64_t now = GetTickCount64();
    const int dy = entrance_.duration
        ? static_cast<int>(std::lround((1.0f - entrance_.Value(now)) * slide)) : 0;
    SetWindowPos(hwnd_, HWND_TOPMOST, windowRect_.left, windowRect_.top + dy, width_, height_, flags);
}

void PopoverWindow::Render() {
    if (!hwnd_ || !visible_) return;
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
}

float PopoverWindow::AnimateValue(const std::wstring& key, float target, uint64_t durationMs, float springBounce) {
    auto [it, inserted] = transitions_.try_emplace(key);
    auto& m = it->second;
    if (inserted || !MotionEnabled() || durationMs == 0) {
        m.animation = {target, target};
    } else {
        m.animation.Retarget(target, frameTime_, durationMs, springBounce);
    }
    m.frame = frame_;
    return m.animation.Value(frameTime_);
}

void PopoverWindow::UpdateAnimationTimer() {
    std::erase_if(transitions_, [this](const auto& kv) { return kv.second.frame != frame_; });
    const uint64_t now = frameTime_;
    const bool active = visible_ && MotionEnabled() && (entrance_.duration != 0 ||
        std::any_of(transitions_.begin(), transitions_.end(), [now](const auto& kv) {
            return kv.second.animation.Active(now);
        }));
    if (active && !animTimerActive_) {
        animTimerActive_ = SetTimer(hwnd_, kPopoverAnimTimer, 16, nullptr) != 0;
    } else if (!active && animTimerActive_) {
        KillTimer(hwnd_, kPopoverAnimTimer);
        animTimerActive_ = false;
    }
}

SIZE PopoverWindow::MeasureContentSize(int maxW, int maxH) {
    auto px = [this](float n) { return static_cast<int>(std::lround(n * dpi_ / 96.f)); };
    int w = maxW;
    switch (kind_) {
    case PopoverKind::OutputMenu:
        w = std::min(maxW, std::max(px(240), maxW - px(16)));
        break;
    case PopoverKind::MicMenu:
        w = std::min(maxW, std::max(px(230), maxW - px(32)));
        break;
    case PopoverKind::KeepAwakeMenu:
        w = std::min(maxW, px(256));
        break;
    case PopoverKind::FocusMenu:
        w = std::min(maxW, px(264));
        break;
    case PopoverKind::DeviceMenu:
        w = std::min(maxW, px(306));
        break;
    case PopoverKind::MixerMenu:
    case PopoverKind::AiDetail:
    case PopoverKind::SystemDetail:
    default:
        w = maxW;
        break;
    }
    width_ = w;
    const int h = std::clamp(LayoutContent(false), px(64), maxH);
    return SIZE{w, h};
}

int PopoverWindow::LayoutContent(bool draw) {
    const float ts = UiTextScaleFactor(appearance_.textScale);
    const float hs = (appearance_.textScale == UiTextScale::Large) ? 1.07f
                   : (appearance_.textScale == UiTextScale::Compact ? 0.96f : 1.0f);
    auto px = [this](float n) { return static_cast<int>(std::lround(n * dpi_ / 96.f)); };
    auto ph = [this, hs](float n) { return static_cast<int>(std::lround(n * hs * dpi_ / 96.f)); };
    auto rect = [](int x, int y, int w, int h) { return RECT{x, y, x + w, y + h}; };
    auto fr = [](RECT r) {
        return D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top),
                           static_cast<float>(r.right), static_cast<float>(r.bottom));
    };
    const auto pal = design::ResolvePalette(themeStyle_, dark_, highContrast_, accent_);
    const auto fg = pal.text.primary;
    const auto muted = pal.text.secondary;
    const auto accent = pal.semantic.accent;
    const auto accentFg = pal.text.onAccent;
    const auto good = pal.semantic.good;
    const auto warn = pal.semantic.warning;
    const auto crit = pal.semantic.critical;
    const auto track = pal.surface.track;
    const auto hoverFill = pal.surface.controlHover;
    const auto pressFill = pal.surface.controlPress;
    const auto sepCol = pal.surface.separator;
    const bool solidMode = (themeStyle_ == ThemeStyle::CleanSolid) ||
                           (appearance_.backdrop == BackdropType::Solid) || !useBackdrop_ ||
                           (appearance_.tintPercent >= 100);
    const auto now = static_cast<int64_t>(std::time(nullptr));

    if (draw) {
        canvas_.SetFontFamily(appearance_.fontFamily);
        targets_.clear();
        appSliderRects_.clear();
    }

    auto text = [&](const std::wstring& s, RECT r, D2D1_COLOR_F c, float size,
                    DWRITE_FONT_WEIGHT wt = DWRITE_FONT_WEIGHT_NORMAL, bool trailing = false, bool tabular = false) {
        if (!draw || s.empty()) return;
        const float scaledDip = std::max(10.5f, size * ts);
        canvas_.DrawTextBlock(s.c_str(), fr(r), c, scaledDip * dpi_ / 96.f, wt,
                              trailing ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING,
                              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, tabular);
    };
    auto textCentered = [&](const std::wstring& s, RECT r, D2D1_COLOR_F c, float size,
                            DWRITE_FONT_WEIGHT wt = DWRITE_FONT_WEIGHT_NORMAL, bool tabular = false) {
        if (!draw || s.empty()) return;
        const float scaledDip = std::max(10.5f, size * ts);
        canvas_.DrawTextBlock(s.c_str(), fr(r), c, scaledDip * dpi_ / 96.f, wt,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, tabular);
    };
    auto measure = [&](const std::wstring& s, float size, DWRITE_FONT_WEIGHT wt) {
        const float scaledDip = std::max(10.5f, size * ts);
        return draw ? static_cast<int>(std::ceil(canvas_.MeasureText(s.c_str(), scaledDip * dpi_ / 96.f, wt))) : 0;
    };
    auto drawIcon = [&](icons::IconId id, RECT r, D2D1_COLOR_F c, float size, bool preferFilled = false) {
        if (!draw) return;
        const float cx = (r.left + r.right) * 0.5f;
        const float cy = (r.top + r.bottom) * 0.5f;
        canvas_.DrawVectorIcon(id, iconPack_, cx, cy, size * dpi_ / 96.f, c, preferFilled);
    };
    auto fill = [&](RECT r, float radius, D2D1_COLOR_F c, D2D1_COLOR_F border = D2D1::ColorF(0, 0, 0, 0)) {
        if (draw) {
            canvas_.FillRoundedRect(static_cast<float>(r.left), static_cast<float>(r.top),
                                    static_cast<float>(r.right - r.left), static_cast<float>(r.bottom - r.top),
                                    radius * dpi_ / 96.f, c, border);
        }
    };
    auto target = [&](RECT r, HitKind kind, const std::wstring& payload = L"") {
        if (!draw) return -1;
        const int idx = static_cast<int>(targets_.size());
        targets_.push_back({r, kind, payload});
        return idx;
    };
    auto closeBtn = [&](int rightX, int topY) {
        const int sz = px(24);
        const RECT r = rect(rightX - sz, topY, sz, sz);
        const int idx = target(r, HitKind::Dismiss);
        if (!draw) return;
        const float h = AnimateValue(L"close/h", (idx >= 0 && hoveredIndex_ == idx) ? 1.0f : 0.0f, design::Motion::kHoverMs);
        if (h > 0.01f) fill(r, 8.f, D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * h));
        drawIcon(icons::IconId::Close, r, muted, 12.f);
    };
    auto menuRow = [&](int x, int rowY, int wRow, int hRow, const std::wstring& label,
                       bool active, HitKind kind, const std::wstring& payload, icons::IconId leadIcon,
                       bool hasLead, bool checkOnRight = false) {
        const RECT rr = rect(x, rowY, wRow, hRow);
        const int idx = target(rr, kind, payload);
        if (!draw) return;
        const bool hot = idx >= 0 && hoveredIndex_ == idx;
        const bool down = idx >= 0 && pressedIndex_ == idx;
        const std::wstring k = L"row/" + std::to_wstring(static_cast<int>(kind)) + L"/" + payload + L"/" + label;
        const float hAmt = AnimateValue(k + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
        const float pAmt = AnimateValue(k + L"/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
        if (pAmt > 0.01f) {
            fill(rr, 8.f, D2D1::ColorF(pressFill.r, pressFill.g, pressFill.b, pressFill.a * pAmt));
        } else if (hAmt > 0.01f) {
            fill(rr, 8.f, D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * hAmt));
        } else if (active && checkOnRight) {
            fill(rr, 8.f, pal.semantic.accentSoft);
        }
        const int innerPad = px(8);
        if (checkOnRight) {
            const int checkW = px(22);
            text(label, rect(rr.left + innerPad, rowY, wRow - innerPad * 2 - checkW, hRow),
                 active ? fg : fg, 12.5f,
                 active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
            if (active) {
                drawIcon(icons::IconId::Check, rect(rr.right - innerPad - px(16), rowY, px(16), hRow), accent, 13.f);
            }
            return;
        }
        if (hasLead) {
            drawIcon(leadIcon, rect(rr.left + innerPad, rowY, px(18), hRow), active ? accent : muted, 14.f);
            const int textOff = innerPad + px(24);
            text(label, rect(rr.left + textOff, rowY, wRow - textOff - innerPad, hRow),
                 fg, 12.5f, active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        } else {
            text(label, rect(rr.left + innerPad, rowY, wRow - innerPad * 2, hRow),
                 fg, 12.5f, active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        }
    };
    auto pillBtn = [&](RECT r, HitKind kind, const std::wstring& label, bool active, const std::wstring& payload = L"") {
        const int idx = target(r, kind, payload);
        if (!draw) return;
        const bool hot = idx >= 0 && hoveredIndex_ == idx;
        const bool down = idx >= 0 && pressedIndex_ == idx;
        const std::wstring k = L"pb/" + std::to_wstring(static_cast<int>(kind)) + L"/" + payload;
        const float hAmt = AnimateValue(k + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
        const float pAmt = AnimateValue(k + L"/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
        const float rad = (themeStyle_ == ThemeStyle::Win11Hybrid) ? 6.f : 9.5f;
        if (highContrast_) {
            fill(r, rad, D2D1::ColorF(0, 0, 0, 0), active ? accent : fg);
        } else if (active) {
            fill(r, rad, D2D1::ColorF(accent.r, accent.g, accent.b, std::clamp(1.0f - 0.08f * hAmt - 0.12f * pAmt, 0.78f, 1.0f)));
        } else {
            // Unified rounded tile surface matching main panel buttons (clean slate in light mode, tonal glass in dark).
            auto lerpC = [](D2D1_COLOR_F a, D2D1_COLOR_F b, float t) -> D2D1_COLOR_F {
                return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
            };
            const D2D1_COLOR_F restC = pal.surface.controlRest;
            const D2D1_COLOR_F hotC = solidMode
                ? (dark_ ? D2DColor(45, 50, 62, 1.f) : D2DColor(224, 230, 240, 1.f))
                : (dark_ ? D2DColor(255, 255, 255, 0.125f) : D2DColor(15, 23, 42, 0.095f));
            const D2D1_COLOR_F downC = solidMode
                ? (dark_ ? D2DColor(32, 36, 46, 1.f) : D2DColor(216, 223, 235, 1.f))
                : (dark_ ? D2DColor(255, 255, 255, 0.055f) : D2DColor(15, 23, 42, 0.130f));
            const D2D1_COLOR_F bg = lerpC(lerpC(restC, hotC, hAmt), downC, pAmt);
            fill(r, rad, bg);
        }
        const int tw = measure(label, 12.f, DWRITE_FONT_WEIGHT_MEDIUM);
        const int bwBtn = r.right - r.left;
        text(label, rect(r.left + std::max(px(6), (bwBtn - tw) / 2), r.top, bwBtn - px(12), r.bottom - r.top),
             active ? accentFg : fg, 12.f, DWRITE_FONT_WEIGHT_MEDIUM);
    };
    auto percent = [](int v) { return v < 0 ? std::wstring(L"—") : std::to_wstring(v) + L"%"; };
    auto quotaColor = [&](int rem) { return rem < 0 ? muted : rem <= 10 ? crit : rem <= 30 ? warn : good; };
    auto windowShort = [](const AiQuotaWindow& q) {
        return q.kind == AiWindowKind::Session5h ? std::wstring(L"5ч")
             : q.kind == AiWindowKind::Weekly ? std::wstring(L"Нед") : q.label;
    };

    const int pad = px(12);
    const int bx = pad;
    const int br = width_ - pad;
    const int bw = std::max(px(80), br - bx);
    int y = pad;

    if (kind_ == PopoverKind::OutputMenu || kind_ == PopoverKind::MicMenu) {
        const bool isOut = kind_ == PopoverKind::OutputMenu;
        const auto& devices = isOut ? state_.audio.outputs : state_.audio.inputs;
        const int headH = ph(24);
        const int rowH = ph(34);
        text(isOut ? L"Устройство вывода" : L"Микрофон", rect(bx, y, bw - px(28), headH),
             muted, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        closeBtn(br, y);
        y += headH + px(4);
        if (devices.empty()) {
            text(L"Нет доступных устройств", rect(bx, y, bw, rowH), muted, 12.f);
            y += rowH;
        } else {
            for (const auto& dev : devices) {
                const bool isActive = isOut ? (dev.id == state_.audio.defaultOutputId) : dev.isDefaultConsole;
                // Checkmark on the right keeps every device label strictly on one left vertical axis.
                // Short label; the full Windows name appears as a tooltip on hover.
                const std::wstring label = dev.shortName.empty() ? ShortenDeviceName(dev.name) : dev.shortName;
                menuRow(bx - px(8), y, bw + px(16), rowH, label, isActive,
                        isOut ? HitKind::OutputDevice : HitKind::InputDevice, dev.id,
                        isOut ? icons::IconId::Headphones : icons::IconId::Mic, false, true);
                y += rowH;
            }
        }
        return y + pad;
    }

    if (kind_ == PopoverKind::KeepAwakeMenu) {
        const int headH = ph(24);
        const int rowH = ph(32);
        const int pillH = ph(30);
        const int gap = px(6);
        const bool isActive = (state_.keepAwakeMode != KeepAwakeMode::Off);
        text(L"Не спать", rect(bx, y, bw - px(28), headH), fg, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        closeBtn(br, y);
        y += headH;
        if (isActive) {
            std::wstring sub = (state_.keepAwakeMode == KeepAwakeMode::DisplayAndSystem)
                ? L"ПК и экран не гаснут"
                : L"ПК не уснёт";
            if (state_.keepAwakeExpiresAtSec > now) {
                const auto rem = FormatKeepAwakeRemaining(
                    static_cast<int>(state_.keepAwakeExpiresAtSec - now), true);
                if (!rem.empty()) sub += L" · " + rem;
            } else {
                sub += L" · без таймера";
            }
            text(sub, rect(bx, y, bw, ph(16)), accent, 11.f, DWRITE_FONT_WEIGHT_MEDIUM, false, true);
            y += ph(18);
        }
        y += px(4);

        auto drawPill = [&](RECT r, const std::wstring& label, HitKind hk, const std::wstring& payload,
                            const std::wstring& animKey, bool primaryPill = false) {
            const int idx = target(r, hk, payload);
            if (!draw) return;
            const bool hot = idx >= 0 && hoveredIndex_ == idx;
            const bool down = idx >= 0 && pressedIndex_ == idx;
            const float hAmt = AnimateValue(animKey + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
            const float pAmt = AnimateValue(animKey + L"/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
            D2D1_COLOR_F bg = primaryPill
                ? D2D1::ColorF(accent.r, accent.g, accent.b, down ? 0.96f : (hot ? 0.98f : 0.88f))
                : pal.surface.controlRest;
            if (!primaryPill) {
                if (pAmt > 0.01f) bg = D2D1::ColorF(pressFill.r, pressFill.g, pressFill.b, std::max(bg.a, pressFill.a * pAmt));
                else if (hAmt > 0.01f) bg = D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, std::max(bg.a, hoverFill.a * hAmt));
            }
            const D2D1_COLOR_F brd = primaryPill ? D2D1::ColorF(0, 0, 0, 0) : pal.surface.separator;
            fill(r, 8.f, bg, brd);
            textCentered(label, r, primaryPill ? accentFg : fg, 11.5f,
                         primaryPill ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM, true);
        };

        auto drawToggleRow = [&](const std::wstring& label, icons::IconId ic, bool isOn,
                                 HitKind hk, const std::wstring& animKey) {
            const RECT tr = rect(bx - px(8), y, bw + px(16), rowH);
            const int idx = target(tr, hk);
            if (draw) {
                const bool hot = idx >= 0 && hoveredIndex_ == idx;
                const bool down = idx >= 0 && pressedIndex_ == idx;
                const float hAmt = AnimateValue(animKey + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
                const float pAmt = AnimateValue(animKey + L"/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
                if (pAmt > 0.01f) fill(tr, 8.f, D2D1::ColorF(pressFill.r, pressFill.g, pressFill.b, pressFill.a * pAmt));
                else if (hAmt > 0.01f) fill(tr, 8.f, D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * hAmt));

                const int innerPad = px(8);
                drawIcon(ic, rect(tr.left + innerPad, y, px(18), rowH), isOn ? accent : muted, 13.5f);
                const int swW = px(32);
                const int swH = px(18);
                const int swX = tr.right - innerPad - swW;
                const int swY = y + (rowH - swH) / 2;
                const int textOff = innerPad + px(24);
                text(label, rect(tr.left + textOff, y, std::max<int>(px(40), static_cast<int>(swX - (tr.left + textOff) - px(6))), rowH),
                     fg, 11.8f, isOn ? DWRITE_FONT_WEIGHT_MEDIUM : DWRITE_FONT_WEIGHT_NORMAL);
                const D2D1_COLOR_F swTrack = isOn ? accent : pal.surface.controlRest;
                const D2D1_COLOR_F swBorder = isOn ? D2D1::ColorF(0, 0, 0, 0) : pal.surface.separator;
                canvas_.FillRoundedRect(static_cast<float>(swX), static_cast<float>(swY),
                                        static_cast<float>(swW), static_cast<float>(swH),
                                        static_cast<float>(swH) * 0.5f, swTrack, swBorder, 1.f);
                const float thumbR = static_cast<float>(swH - px(4)) * 0.5f;
                const float thumbCx = isOn ? static_cast<float>(swX + swW - px(2)) - thumbR
                                           : static_cast<float>(swX + px(2)) + thumbR;
                const float thumbCy = static_cast<float>(swY) + static_cast<float>(swH) * 0.5f;
                canvas_.FillCircle(thumbCx, thumbCy, thumbR,
                                   isOn ? accentFg : (dark_ ? D2DColor(232, 238, 248, 0.92f) : D2DColor(255, 255, 255, 0.98f)));
            }
            y += rowH;
        };

        // 1. Primary section: Duration presets (2x2 clean grid) + custom stepper row.
        const int colW = (bw - gap) / 2;
        const int col2X = bx + colW + gap;
        drawPill(rect(bx, y, colW, pillH), L"30 мин", HitKind::KeepSystemTimed, L"30", L"ka/30");
        drawPill(rect(col2X, y, bw - colW - gap, pillH), L"1 час", HitKind::KeepSystemTimed, L"60", L"ka/60");
        y += pillH + gap;
        drawPill(rect(bx, y, colW, pillH), L"2 часа", HitKind::KeepSystemTimed, L"120", L"ka/120");
        drawPill(rect(col2X, y, bw - colW - gap, pillH), L"Без таймера", HitKind::KeepSystemTimed, L"0", L"ka/inf");
        y += pillH + gap;

        // Custom duration stepper: [ − ]  3 ч  [ + ]  [ Старт ]
        {
            const int stepBtnW = px(28);
            const int startBtnW = px(68);
            const int valW = std::max(px(46), bw - stepBtnW * 2 - startBtnW - gap * 3);
            int sx = bx;
            drawPill(rect(sx, y, stepBtnW, pillH), L"−", HitKind::KeepAwakeStepDown, L"", L"ka/minus");
            sx += stepBtnW + gap;
            if (draw) {
                const int mins = std::clamp(state_.keepAwakeCustomMinutes, 15, 720);
                textCentered(FormatDurationMinutes(mins), rect(sx, y, valW, pillH), fg, 11.8f,
                             DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
            }
            sx += valW + gap;
            drawPill(rect(sx, y, stepBtnW, pillH), L"+", HitKind::KeepAwakeStepUp, L"", L"ka/plus");
            sx += stepBtnW + gap;
            drawPill(rect(sx, y, br - sx, pillH), L"Старт", HitKind::KeepAwakeStartCustom, L"", L"ka/start", true);
            y += pillH + px(6);
        }

        // 2. Secondary section: Options of this same timer ("Параметры").
        if (draw && !highContrast_) {
            canvas_.DrawLine(static_cast<float>(bx), static_cast<float>(y + px(2)),
                             static_cast<float>(br), static_cast<float>(y + px(2)), pal.surface.separator, 1.f);
        }
        y += px(8);
        text(L"Параметры", rect(bx, y, bw, ph(15)), muted, 10.2f, DWRITE_FONT_WEIGHT_MEDIUM);
        y += ph(17);

        drawToggleRow(L"Не гасить экран", icons::IconId::DisplayAwake, state_.keepAwakeIncludeDisplay,
                      HitKind::ToggleKeepAwakeDisplay, L"row/keepDisp");
        drawToggleRow(L"Показывать в капсуле", icons::IconId::Pin, state_.keepAwakeShowInCapsule,
                      HitKind::ToggleKeepAwakeInCapsule, L"row/keepCap");

        if (isActive) {
            if (draw && !highContrast_) {
                canvas_.DrawLine(static_cast<float>(bx), static_cast<float>(y + px(3)),
                                 static_cast<float>(br), static_cast<float>(y + px(3)), pal.surface.separator, 1.f);
            }
            y += px(7);
            menuRow(bx - px(8), y, bw + px(16), rowH, L"Выключить", false, HitKind::StopKeepAwake, L"",
                    icons::IconId::Close, true, false);
            y += rowH;
        }
        return y + pad;
    }

    if (kind_ == PopoverKind::FocusMenu) {
        const int headH = ph(24);
        const int rowH = ph(32);
        const int pillH = ph(30);
        const int gap = px(6);
        const bool isActive = state_.focus.IsActive();
        const bool isBreak = (state_.focus.phase == FocusPhase::Break);
        const D2D1_COLOR_F phaseAccent = isBreak ? good : accent;

        text(isBreak ? L"Перерыв" : L"Фокус", rect(bx, y, bw - px(28), headH), fg, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        closeBtn(br, y);
        y += headH + px(4);

        auto drawPill = [&](RECT r, const std::wstring& label, HitKind hk, const std::wstring& payload,
                            const std::wstring& animKey, bool primaryPill = false, bool selectedPill = false) {
            const int idx = target(r, hk, payload);
            if (!draw) return;
            const bool hot = idx >= 0 && hoveredIndex_ == idx;
            const bool down = idx >= 0 && pressedIndex_ == idx;
            const float hAmt = AnimateValue(animKey + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
            const float pAmt = AnimateValue(animKey + L"/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
            D2D1_COLOR_F bg = pal.surface.controlRest;
            D2D1_COLOR_F brd = pal.surface.separator;
            D2D1_COLOR_F txtCol = fg;
            if (primaryPill) {
                bg = D2D1::ColorF(phaseAccent.r, phaseAccent.g, phaseAccent.b, down ? 0.96f : (hot ? 0.98f : 0.88f));
                brd = D2D1::ColorF(0, 0, 0, 0);
                txtCol = accentFg;
            } else if (selectedPill) {
                bg = D2D1::ColorF(accent.r, accent.g, accent.b, dark_ ? 0.24f : 0.18f);
                brd = D2D1::ColorF(accent.r, accent.g, accent.b, 0.52f);
                txtCol = fg;
            } else {
                if (pAmt > 0.01f) bg = D2D1::ColorF(pressFill.r, pressFill.g, pressFill.b, std::max(bg.a, pressFill.a * pAmt));
                else if (hAmt > 0.01f) bg = D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, std::max(bg.a, hoverFill.a * hAmt));
            }
            fill(r, 8.f, bg, brd);
            textCentered(label, r, txtCol, 11.4f,
                         (primaryPill || selectedPill) ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM, true);
        };

        if (!isActive) {
            // 4 quick presets in a single balanced row: 15м · 25м · 45м · 50м.
            const std::pair<const wchar_t*, const wchar_t*> presets[] = {
                {L"15м", L"15"}, {L"25м", L"25"}, {L"45м", L"45"}, {L"50м", L"50"}
            };
            const int pW = (bw - gap * 3) / 4;
            int pxCur = bx;
            for (int i = 0; i < 4; ++i) {
                const int wThis = (i == 3) ? (br - pxCur) : pW;
                drawPill(rect(pxCur, y, wThis, pillH), presets[i].first, HitKind::FocusStartPreset,
                         presets[i].second, L"foc/p" + std::to_wstring(i));
                pxCur += wThis + gap;
            }
            y += pillH + gap;

            // Custom duration stepper: [ − ]  35 мин  [ + ]  [ Старт ]
            const int stepBtnW = px(28);
            const int startBtnW = px(68);
            const int valW = std::max(px(52), bw - stepBtnW * 2 - startBtnW - gap * 3);
            int sx = bx;
            drawPill(rect(sx, y, stepBtnW, pillH), L"−", HitKind::FocusStepDown, L"", L"foc/minus");
            sx += stepBtnW + gap;
            if (draw) {
                const int mins = std::clamp(state_.focusCustomMinutes, 5, 180);
                textCentered(FormatDurationMinutes(mins), rect(sx, y, valW, pillH), fg, 11.8f,
                             DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
            }
            sx += valW + gap;
            drawPill(rect(sx, y, stepBtnW, pillH), L"+", HitKind::FocusStepUp, L"", L"foc/plus");
            sx += stepBtnW + gap;
            drawPill(rect(sx, y, br - sx, pillH), L"Старт", HitKind::FocusStartCustom, L"", L"foc/start", true);
            y += pillH + px(6);
        } else {
            // Active hero countdown block: live progress ring + crisp tabular time + session meta.
            const int heroH = ph(48);
            if (draw) {
                const float ringR = static_cast<float>(px(16.0f));
                const float ringCx = static_cast<float>(bx) + ringR + px(2);
                const float ringCy = static_cast<float>(y) + heroH * 0.5f;
                const D2D1_COLOR_F ringFill = state_.focus.paused
                    ? D2D1::ColorF(muted.r, muted.g, muted.b, 0.72f)
                    : phaseAccent;
                canvas_.DrawProgressRing(ringCx, ringCy, ringR, static_cast<float>(px(2.6f)),
                                         state_.focus.Progress(), track, ringFill);
                drawIcon(state_.focus.paused ? icons::IconId::Pause : icons::IconId::Timer,
                         rect(static_cast<int>(ringCx - px(8)), static_cast<int>(ringCy - px(8)), px(16), px(16)),
                         ringFill, 11.5f);

                const int tx = bx + px(42);
                const int tw = std::max(px(60), br - tx);
                const std::wstring timeStr = FormatTimerRemaining(state_.focus.remainingSeconds, true);
                text(timeStr.empty() ? L"00:00" : timeStr, rect(tx, y, tw, ph(28)), fg, 21.f,
                     DWRITE_FONT_WEIGHT_SEMI_BOLD, false, true);
                const int totalMins = std::max(1, (state_.focus.totalSeconds + 30) / 60);
                std::wstring sub = state_.focus.paused ? L"На паузе · " : (isBreak ? L"Перерыв · " : L"В работе · ");
                sub += L"из " + FormatDurationMinutes(totalMins);
                text(sub, rect(tx, y + ph(27), tw, ph(17)), state_.focus.paused ? muted : phaseAccent, 11.f,
                     DWRITE_FONT_WEIGHT_MEDIUM, false, true);
            }
            y += heroH + px(6);

            // Control pills: [ Пауза / Продолжить ]  [ +5м ]  [ Стоп ]
            const int wPause = static_cast<int>(std::lround(bw * 0.48f));
            const int wPlus = static_cast<int>(std::lround(bw * 0.24f));
            drawPill(rect(bx, y, wPause, pillH), state_.focus.paused ? L"Продолжить" : L"Пауза",
                     HitKind::FocusTogglePause, L"", L"foc/pause", true);
            drawPill(rect(bx + wPause + gap, y, wPlus, pillH), L"+5м",
                     HitKind::FocusExtend5, L"", L"foc/ext5");
            drawPill(rect(bx + wPause + gap + wPlus + gap, y, br - (bx + wPause + gap + wPlus + gap), pillH),
                     L"Стоп", HitKind::FocusStop, L"", L"foc/stop");
            y += pillH + px(6);
        }

        // Options section ("Параметры"): Show in capsule + completion sound selector.
        if (draw && !highContrast_) {
            canvas_.DrawLine(static_cast<float>(bx), static_cast<float>(y + px(2)),
                             static_cast<float>(br), static_cast<float>(y + px(2)), pal.surface.separator, 1.f);
        }
        y += px(8);
        text(L"Параметры", rect(bx, y, bw, ph(15)), muted, 10.2f, DWRITE_FONT_WEIGHT_MEDIUM);
        y += ph(17);

        // Toggle row: "Показывать в капсуле"
        {
            const RECT tr = rect(bx - px(8), y, bw + px(16), rowH);
            const int idx = target(tr, HitKind::ToggleFocusInCapsule);
            if (draw) {
                const bool hot = idx >= 0 && hoveredIndex_ == idx;
                const bool down = idx >= 0 && pressedIndex_ == idx;
                const float hAmt = AnimateValue(L"row/focCap/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
                const float pAmt = AnimateValue(L"row/focCap/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
                if (pAmt > 0.01f) fill(tr, 8.f, D2D1::ColorF(pressFill.r, pressFill.g, pressFill.b, pressFill.a * pAmt));
                else if (hAmt > 0.01f) fill(tr, 8.f, D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * hAmt));

                const int innerPad = px(8);
                const bool isOn = state_.focusShowInCapsule;
                drawIcon(icons::IconId::Pin, rect(tr.left + innerPad, y, px(18), rowH), isOn ? accent : muted, 13.5f);
                const int swW = px(32);
                const int swH = px(18);
                const int swX = tr.right - innerPad - swW;
                const int swY = y + (rowH - swH) / 2;
                const int textOff = innerPad + px(24);
                text(L"Показывать в капсуле", rect(tr.left + textOff, y, std::max<int>(px(40), static_cast<int>(swX - (tr.left + textOff) - px(6))), rowH),
                     fg, 11.8f, isOn ? DWRITE_FONT_WEIGHT_MEDIUM : DWRITE_FONT_WEIGHT_NORMAL);
                const D2D1_COLOR_F swTrack = isOn ? accent : pal.surface.controlRest;
                const D2D1_COLOR_F swBorder = isOn ? D2D1::ColorF(0, 0, 0, 0) : pal.surface.separator;
                canvas_.FillRoundedRect(static_cast<float>(swX), static_cast<float>(swY),
                                        static_cast<float>(swW), static_cast<float>(swH),
                                        static_cast<float>(swH) * 0.5f, swTrack, swBorder, 1.f);
                const float thumbR = static_cast<float>(swH - px(4)) * 0.5f;
                const float thumbCx = isOn ? static_cast<float>(swX + swW - px(2)) - thumbR
                                           : static_cast<float>(swX + px(2)) + thumbR;
                const float thumbCy = static_cast<float>(swY) + static_cast<float>(swH) * 0.5f;
                canvas_.FillCircle(thumbCx, thumbCy, thumbR,
                                   isOn ? accentFg : (dark_ ? D2DColor(232, 238, 248, 0.92f) : D2DColor(255, 255, 255, 0.98f)));
            }
            y += rowH + px(4);
        }

        // Sound selector row: "Сигнал" + [ Звон | Windows | Тихо ]
        {
            text(L"Звук по окончании", rect(bx, y, bw, ph(15)), muted, 10.5f, DWRITE_FONT_WEIGHT_NORMAL);
            y += ph(18);
            const int sGap = px(5);
            const int sW = (bw - sGap * 2) / 3;
            const std::pair<const wchar_t*, FocusSoundMode> modes[] = {
                {L"Тихий звон", FocusSoundMode::Chime},
                {L"Системный", FocusSoundMode::System},
                {L"Без звука", FocusSoundMode::Silent}
            };
            int sx = bx;
            for (int i = 0; i < 3; ++i) {
                const int wThis = (i == 2) ? (br - sx) : sW;
                const bool sel = (state_.focusSoundMode == modes[i].second);
                drawPill(rect(sx, y, wThis, ph(26)), modes[i].first, HitKind::FocusSetSoundMode,
                         std::to_wstring(static_cast<int>(modes[i].second)),
                         L"foc/snd" + std::to_wstring(i), false, sel);
                sx += wThis + sGap;
            }
            y += ph(28);
        }
        return y + pad;
    }

    if (kind_ == PopoverKind::DeviceMenu) {
        const BatteryDeviceView* found = nullptr;
        for (const auto& d : state_.batteries.devices) {
            if (d.id == state_.targetId) { found = &d; break; }
        }
        if (!found) return px(96);
        const auto& d = *found;
        const bool hiddenInCap = std::find(state_.hiddenCapsuleBatteryIds.begin(),
                                           state_.hiddenCapsuleBatteryIds.end(), d.id) != state_.hiddenCapsuleBatteryIds.end();
        const bool hasForecast = !d.forecastText.empty() || d.forecastSamples > 0;
        const int rowH = ph(34);
        text(d.name, rect(bx, y, bw - px(28), ph(21)), fg, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        closeBtn(br, y - px(1));
        y += ph(22);
        const std::wstring acc = d.accuracy == BatteryAccuracy::Coarse ? L"шаг ~10%"
                               : d.accuracy == BatteryAccuracy::Exact ? L"точный датчик" : L"датчик заряда";
        text(FormatBatterySource(d.source) + L" · " + acc, rect(bx, y, bw, ph(17)), muted, 11.f);
        y += ph(19);
        if (!d.forecastText.empty()) {
            const std::wstring fcMeta = L"Прогноз: " + d.forecastText + L" (по " + std::to_wstring(d.forecastSamples) + L" перех.)";
            text(fcMeta, rect(bx, y, bw, ph(17)), accent, 11.f, DWRITE_FONT_WEIGHT_MEDIUM);
            y += ph(18);
        } else if (!d.forecastStatusText.empty()) {
            const std::wstring fcMeta = L"Прогноз: " + d.forecastStatusText;
            text(fcMeta, rect(bx, y, bw, ph(17)), muted, 11.f);
            y += ph(18);
        }
        y += px(4);
        if (draw && !highContrast_) {
            canvas_.DrawLine(static_cast<float>(bx), static_cast<float>(y),
                             static_cast<float>(br), static_cast<float>(y), sepCol, 1.f);
        }
        y += px(8);
        // Leading icons sit cleanly at bx (matching the title left edge), with symmetric hover bleed.
        menuRow(bx - px(8), y, bw + px(16), rowH, L"Первым в капсуле", false, HitKind::PinBatteryFirst, d.id, icons::IconId::AppStar, true);
        y += rowH;
        menuRow(bx - px(8), y, bw + px(16), rowH, hiddenInCap ? L"Показать в капсуле" : L"Скрыть из капсулы", false,
                HitKind::ToggleBatteryInCapsule, d.id, hiddenInCap ? icons::IconId::Pin : icons::IconId::EyeOff, true);
        y += rowH;
        menuRow(bx - px(8), y, bw + px(16), rowH, L"Опросить заряд сейчас", false, HitKind::RefreshBatteries, L"", icons::IconId::Refresh, true);
        y += rowH;
        if (hasForecast) {
            const std::wstring fcKey = d.containerId.empty() ? d.id : d.containerId;
            menuRow(bx - px(8), y, bw + px(16), rowH, L"Сбросить прогноз заряда", false, HitKind::ResetBatteryForecast, fcKey, icons::IconId::Timer, true);
            y += rowH;
        }
        return y + pad;
    }

    if (kind_ == PopoverKind::AiDetail) {
        const AiProviderSnapshot* found = nullptr;
        for (const auto& p : state_.aiQuotas.providers) {
            if (ProviderIdentity(p) == state_.targetId) { found = &p; break; }
        }
        if (!found) return px(120);
        const auto& p = *found;
        const std::wstring name = p.providerId == "antigravity" ? std::wstring(L"Gemini") : p.label;
        const std::wstring titleStr = name + (p.plan.empty() || p.plan == name ? L"" : L" · " + p.plan);
        if (draw) {
            canvas_.DrawAiProviderIcon(p.providerId.c_str(), static_cast<float>(bx + px(9)),
                                       static_cast<float>(y + ph(11)), static_cast<float>(px(16)), fg, true, true, dark_);
        }
        text(titleStr, rect(bx + px(24), y, bw - px(52), ph(22)), fg, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        closeBtn(br, y - px(1));
        y += ph(23);
        std::wstring meta = FormatQuotaStatus(p.status);
        if (p.asOfUnixSec > 0) meta += L" · " + FormatQuotaAge(p.asOfUnixSec, now);
        text(meta, rect(bx, y, bw, ph(17)), p.status == AiQuotaStatus::AuthRequired ? warn : muted, 11.f);
        y += ph(23);

        const int winH = ph(46);
        const bool supportsSetup = (p.providerId == "antigravity" || p.providerId == "codex");
        const bool needInstall = supportsSetup && (p.status == AiQuotaStatus::Unavailable);
        const bool needLogin = supportsSetup && (p.status == AiQuotaStatus::AuthRequired);
        if (p.windows.empty()) {
            const std::wstring emptyMsg = needInstall
                ? (p.providerId == "antigravity"
                       ? L"Нужен официальный модуль agy (консоль не нужна)"
                       : L"Нужен модуль Codex или расширение VS Code")
                : FormatQuotaStatus(p.status);
            text(emptyMsg, rect(bx, y, bw, ph(28)), muted, 11.5f);
            y += ph(32);
        } else {
            for (const auto& w : p.windows) {
                const int rem = w.RemainingPercent();
                const auto col = quotaColor(rem);
                const std::wstring wLabel = w.label.empty() ? windowShort(w) : w.label;
                const std::wstring exactReset = FormatResetExactTime(w.resetAtUnixSec, now);
                text(wLabel, rect(bx, y, bw * 55 / 100, ph(18)), fg, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM);
                text(rem < 0 ? w.valueText : percent(rem), rect(bx + bw * 55 / 100, y, bw * 45 / 100, ph(18)),
                     rem >= 0 && rem <= 30 ? col : fg, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true, true);
                if (draw) {
                    const float barVal = AnimateValue(L"ai/" + std::to_wstring(static_cast<int>(w.kind)),
                                                      static_cast<float>(std::max(0, rem)), design::Motion::kBarTransitionMs);
                    canvas_.FillProgressBar(static_cast<float>(bx), static_cast<float>(y + ph(21)),
                                            static_cast<float>(bw), static_cast<float>(px(4.f)),
                                            std::clamp(barVal / 100.f, 0.f, 1.f), track, col);
                }
                if (!exactReset.empty()) {
                    text(L"Сброс: " + exactReset, rect(bx, y + ph(28), bw, ph(16)), muted, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, false, true);
                }
                y += winH;
            }
        }
        if (!p.statusMessage.empty() && !needInstall) {
            text(p.statusMessage, rect(bx, y, bw, ph(18)), warn, 10.5f);
            y += ph(22);
        }
        y += px(6);
        const int btnH = ph(34);
        if (needInstall || needLogin) {
            const std::wstring ctaLabel = needInstall
                ? (p.providerId == "antigravity" ? L"Установить agy и войти" : L"Установить Codex и войти")
                : L"Войти в аккаунт";
            pillBtn(rect(bx, y, bw, btnH), HitKind::SetupAiProvider, ctaLabel, true, Utf8ToWide(p.providerId));
            y += btnH + px(8);
        }
        const bool pinnedInCap = (state_.capsuleQuotaProvider == p.providerId);
        const int halfBtn = (bw - px(8)) / 2;
        pillBtn(rect(bx, y, halfBtn, btnH), HitKind::PinAiInCapsule,
                pinnedInCap ? L"В капсуле ✓" : L"В капсулу", pinnedInCap, Utf8ToWide(p.providerId));
        pillBtn(rect(bx + halfBtn + px(8), y, bw - halfBtn - px(8), btnH), HitKind::RefreshAiQuotas, L"Обновить", false);
        return y + btnH + pad;
    }

    if (kind_ == PopoverKind::MixerMenu) {
        const int headH = ph(24);
        const int appRowH = ph(36);
        text(L"Микшер приложений", rect(bx, y, bw - px(28), headH), muted, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        closeBtn(br, y);
        y += headH + px(6);
        if (state_.audio.sessions.empty()) {
            text(L"Нет активных приложений со звуком", rect(bx, y, bw, appRowH), muted, 12.f);
            y += appRowH;
        } else {
            const int muteSz = px(26);
            const int dotColW = px(10); // Fixed column so every app name sits on the exact same vertical line
            const int nameX = bx + muteSz + px(6) + dotColW;
            const int nameW = std::clamp(bw * 33 / 100, px(76), px(124));
            const int pctW = px(38);
            const int slX = nameX + nameW + px(8);
            const int slW = std::max(px(44), br - pctW - px(6) - slX);
            for (const auto& s : state_.audio.sessions) {
                const std::wstring pidStr = std::to_wstring(s.pid);
                const RECT mBtn = rect(bx, y + (appRowH - muteSz) / 2, muteSz, muteSz);
                const int mIdx = target(mBtn, HitKind::AppMute, pidStr);
                if (draw) {
                    const float mHot = AnimateValue(L"mm/" + pidStr, (mIdx >= 0 && hoveredIndex_ == mIdx) ? 1.0f : 0.0f, design::Motion::kHoverMs);
                    if (s.muted) {
                        fill(mBtn, 8.f, D2D1::ColorF(crit.r, crit.g, crit.b, 0.16f + 0.08f * mHot));
                    } else if (mHot > 0.01f) {
                        fill(mBtn, 8.f, D2D1::ColorF(hoverFill.r, hoverFill.g, hoverFill.b, hoverFill.a * mHot));
                    }
                    drawIcon(s.muted ? icons::IconId::VolumeMute : icons::IconId::VolumeHigh, mBtn, s.muted ? crit : fg, 14.f);
                }
                if (draw && s.active && !s.muted) {
                    canvas_.FillCircle(static_cast<float>(bx + muteSz + px(6) + dotColW * 0.4f),
                                       static_cast<float>(y) + appRowH * 0.5f,
                                       static_cast<float>(px(2.4f)), good);
                }
                text(s.name, rect(nameX, y, nameW, appRowH), s.muted ? muted : fg, 12.f, DWRITE_FONT_WEIGHT_MEDIUM);
                const RECT slRect = rect(slX, y, slW, appRowH);
                if (draw) appSliderRects_[s.pid] = slRect;
                RECT hitR = slRect;
                hitR.left -= px(6);
                hitR.right += px(6);
                const int slIdx = target(hitR, HitKind::AppVolumeSlider, pidStr);
                if (draw) {
                    const bool slActive = (draggingAppPid_ == s.pid) || (slIdx >= 0 && hoveredIndex_ == slIdx);
                    const float slAmt = AnimateValue(L"sl/" + pidStr, slActive ? 1.0f : 0.0f, 120);
                    const float f = s.muted ? 0.f : std::clamp(s.volume, 0.f, 1.f);
                    const float cy = static_cast<float>(y) + appRowH * 0.5f;
                    const float trH = static_cast<float>(px(4.8f + 1.8f * slAmt));
                    canvas_.FillProgressBar(static_cast<float>(slX), cy - trH * 0.5f,
                                            static_cast<float>(slW), trH, f, track, s.muted ? muted : accent);
                    const float kx = static_cast<float>(slX) + static_cast<float>(slW) * f;
                    if (slAmt > 0.01f && !s.muted) {
                        canvas_.FillCircle(kx, cy, static_cast<float>(px(8.5f + 1.5f * slAmt)),
                                           D2D1::ColorF(accent.r, accent.g, accent.b, (dark_ ? 0.22f : 0.14f) * slAmt));
                    }
                    canvas_.FillCircle(kx, cy, static_cast<float>(px(6.0f + 1.0f * slAmt)),
                                       D2DColor(255, 255, 255), D2DColor(0, 0, 0, .20f), 1.f);
                    canvas_.FillCircle(kx, cy, static_cast<float>(px(2.1f + 0.4f * slAmt)), s.muted ? muted : accent);
                }
                const int aPct = static_cast<int>(s.volume * 100.f + 0.5f);
                text(percent(aPct), rect(br - pctW, y, pctW, appRowH), muted, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true, true);
                y += appRowH;
            }
        }
        return y + pad;
    }

    if (kind_ == PopoverKind::SystemDetail) {
        const auto& s = state_.sensors;
        const int headH = ph(24);
        drawIcon(icons::IconId::Activity, rect(bx, y, px(16), headH), accent, 14.f);
        text(L"Сводка системы", rect(bx + px(22), y, bw - px(50), headH), fg, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        closeBtn(br, y);
        y += headH + px(8);

        const int inPad = px(10);
        const int gx = bx + inPad;
        const int gw = bw - inPad * 2;

        // 1. Compact Disk & Network strip (aligned to exact bx..br with uniform inner inset)
        const int stripH = ph(34);
        const RECT stripR = rect(bx, y, bw, stripH);
        if (draw) {
            fill(stripR, 9.f, pal.surface.subCard, highContrast_ ? fg : D2D1::ColorF(0, 0, 0, 0));
        }
        // Disk on the left (sized to its actual text, not a rigid 40%), network on the right so
        // speeds like "↓ 12.4 МБ/с  ↑ 11 КБ/с" are never ellipsized.
        const std::wstring diskStr = s.diskPercent >= 0 ? (L"Диск " + percent(s.diskPercent)) : L"Диск —";
        const int diskTextW = draw ? (measure(diskStr, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM) + px(4)) : px(64);
        const int diskGroupW = std::min(gw * 42 / 100, px(20) + diskTextW);
        drawIcon(icons::IconId::HardDrive, rect(gx, y, px(15), stripH), muted, 13.f);
        text(diskStr, rect(gx + px(20), y, std::max(px(28), diskGroupW - px(20)), stripH), fg, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, false, true);
        const std::wstring netStr = L"↓ " + FormatNetworkSpeed(s.netDownBytesPerSec) + L"  ↑ " + FormatNetworkSpeed(s.netUpBytesPerSec);
        const int maxNetTextW = std::max(px(40), gw - diskGroupW - px(24));
        float netFont = 11.f;
        int netNeed = draw ? (measure(netStr, netFont, DWRITE_FONT_WEIGHT_MEDIUM) + px(4)) : maxNetTextW;
        if (draw && netNeed > maxNetTextW) {
            netFont = 10.5f;
            netNeed = measure(netStr, netFont, DWRITE_FONT_WEIGHT_MEDIUM) + px(4);
        }
        const int netTextW = std::clamp(netNeed, px(40), maxNetTextW);
        const int netTextX = gx + gw - netTextW;
        drawIcon(icons::IconId::Network, rect(netTextX - px(19), y, px(15), stripH), muted, 13.f);
        text(netStr, rect(netTextX, y, netTextW, stripH), fg, netFont, DWRITE_FONT_WEIGHT_MEDIUM, true, true);
        y += stripH + px(8);

        // 2. GPU + VRAM + Temperature card (identical inner grid gx..gx+gw)
        const bool hasVram = s.vramPercent >= 0 && s.vramTotalGb > 0.0;
        const int gpuH = ph(hasVram ? 60.f : 42.f);
        const RECT gpuR = rect(bx, y, bw, gpuH);
        if (draw) {
            fill(gpuR, 9.f, pal.surface.subCard, highContrast_ ? fg : D2D1::ColorF(0, 0, 0, 0));
        }
        drawIcon(icons::IconId::Gpu, rect(gx, y + px(8), px(15), ph(19)), muted, 13.5f);
        const std::wstring gpuTitle = s.gpuName.empty() ? L"Видеокарта" : s.gpuName;
        std::wstring gpuStat = percent(s.gpuPercent);
        if (s.gpuTempC > 0) {
            gpuStat = (s.gpuPercent >= 0 ? (percent(s.gpuPercent) + L" · ") : L"") + FormatTempC(s.gpuTempC);
        }
        text(gpuTitle, rect(gx + px(20), y + px(8), gw * 60 / 100 - px(20), ph(19)), fg, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        text(gpuStat, rect(gx + gw * 58 / 100, y + px(8), gw * 42 / 100, ph(19)), fg, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true, true);
        if (hasVram) {
            const std::wstring vramTxt = L"VRAM " + FormatRamSummary(s.vramUsedGb, s.vramTotalGb);
            text(vramTxt, rect(gx, y + ph(30), gw - px(44), ph(16)), muted, 11.f, DWRITE_FONT_WEIGHT_NORMAL, false, true);
            text(percent(s.vramPercent), rect(gx + gw - px(44), y + ph(30), px(44), ph(16)), muted, 11.f, DWRITE_FONT_WEIGHT_MEDIUM, true, true);
            if (draw) {
                canvas_.FillProgressBar(static_cast<float>(gx), static_cast<float>(y + ph(49)),
                                        static_cast<float>(gw), static_cast<float>(px(3.5f)),
                                        std::clamp(s.vramPercent / 100.f, 0.f, 1.f), track,
                                        s.vramPercent >= 90 ? warn : accent);
            }
        }
        y += gpuH + px(10);

        // 3. Top-3 CPU and Top-3 RAM aligned strictly to bx..br
        auto drawTopBlock = [&](int x0, int w0, int topY, icons::IconId ic, const wchar_t* title,
                                const std::wstring& rightVal, const std::vector<TopProcessInfo>& procs, bool isCpu) -> int {
            int cy = topY;
            const int rightW = px(108);
            drawIcon(ic, rect(x0, cy, px(15), ph(19)), muted, 13.f);
            text(title, rect(x0 + px(20), cy, w0 - rightW - px(24), ph(19)), muted, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            text(rightVal, rect(x0 + w0 - rightW, cy, rightW, ph(19)), fg, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true, true);
            cy += ph(22);
            if (procs.empty()) {
                text(L"Собираем данные…", rect(x0, cy, w0, ph(19)), muted, 11.f);
                cy += ph(19);
            } else {
                const size_t count = std::min<size_t>(3, procs.size());
                for (size_t i = 0; i < count; ++i) {
                    const auto& proc = procs[i];
                    // A process that used some CPU but less than half a percent reads "<1%", not "0%".
                    const std::wstring val = isCpu ? (proc.cpuPercent > 0 ? std::to_wstring(proc.cpuPercent) + L"%" : std::wstring(L"<1%"))
                                                   : FormatProcRam(proc.ramMb);
                    text(proc.name, rect(x0, cy, w0 - px(56), ph(20)), fg, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM);
                    text(val, rect(x0 + w0 - px(56), cy, px(56), ph(20)), muted, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true, true);
                    cy += ph(20);
                }
            }
            return cy;
        };

        const std::wstring cpuRight = percent(s.cpuPercent);
        const std::wstring ramRight = s.ramTotalGb > 0.0
            ? FormatRamSummary(s.ramUsedGb, s.ramTotalGb)
            : percent(s.ramPercent);
        const int yAfterCpu = drawTopBlock(bx, bw, y, icons::IconId::Cpu, L"Топ-3 · CPU", cpuRight, s.topCpu, true);
        y = yAfterCpu + px(8);
        if (draw && !highContrast_) {
            canvas_.DrawLine(static_cast<float>(bx), static_cast<float>(y),
                             static_cast<float>(br), static_cast<float>(y), sepCol, 1.f);
        }
        y += px(8);
        y = drawTopBlock(bx, bw, y, icons::IconId::Ram, L"Топ-3 · RAM", ramRight, s.topRam, false);
        return y + pad;
    }

    return y + pad;
}

void PopoverWindow::RenderGdi(HDC targetDc) {
    if (!canvas_.BeginDraw(width_, height_)) return;
    frameTime_ = GetTickCount64();
    ++frame_;
    const auto pal = design::ResolvePalette(themeStyle_, dark_, highContrast_, accent_);
    const float baseTint = BackdropTint(themeStyle_, dark_, appearance_.backdrop, appearance_.tintPercent, useBackdrop_);
    const float rad = static_cast<float>(DipToPx(8, dpi_));
    canvas_.Clear(highContrast_ ? D2DFromColorRef(GetSysColor(COLOR_WINDOW)) : D2DColor(0, 0, 0, 0));
    if (highContrast_) {
        canvas_.FillRoundedRect(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_),
                                rad, D2DFromColorRef(GetSysColor(COLOR_WINDOW)), D2DFromColorRef(accent_), 1.5f);
    } else if (themeStyle_ == ThemeStyle::CleanSolid || !useBackdrop_ || appearance_.backdrop == BackdropType::Solid) {
        // Distinct elevated surface step over CleanSolid cards so popover never merges with the popup background.
        canvas_.FillRoundedRect(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_),
                                rad, pal.surface.popoverBg, pal.surface.popoverBorder, 1.0f);
    } else {
        if (backdropValid_ && !backdropPbgra_.empty() && backdropW_ == width_ && backdropH_ == height_) {
            canvas_.DrawRoundedImage(backdropPbgra_.data(), backdropW_, backdropH_,
                                     0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_), rad, 1.0f);
        }
        if (!dark_) {
            // Light frosted popover: clean luminous white frost (0.88..0.95) so underlying cards never bleed grey noise.
            const float lightA = std::clamp(0.88f + baseTint * 0.08f, 0.88f, 0.96f);
            D2D1_COLOR_F bg = pal.surface.popoverBg;
            bg.a = lightA;
            canvas_.FillRoundedRect(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_),
                                    rad, bg, pal.surface.popoverBorder, 1.0f);
        } else {
            // Dark glass popover: matches the popup's exact obsidian color temperature with crisp legibility floor.
            const float popTint = std::clamp(std::max(baseTint, 0.62f), 0.62f, 0.96f);
            canvas_.FillGlassShell(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_),
                                   rad, dark_, popTint, themeStyle_);
        }
    }
    LayoutContent(true);
    if (!canvas_.EndDraw()) return;
    UpdateAnimationTimer();
    if (targetDc) {
        BitBlt(targetDc, 0, 0, width_, height_, canvas_.MemoryDc(), 0, 0, SRCCOPY);
    }
}

bool PopoverWindow::CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height) {
    if (!hwnd_ || !visible_ || width_ <= 0 || height_ <= 0) return false;
    RenderGdi(nullptr);
    if (!canvas_.Pixels() || canvas_.Width() != width_ || canvas_.Height() != height_) return false;
    width = width_;
    height = height_;
    pixels.assign(canvas_.Pixels(), canvas_.Pixels() + static_cast<size_t>(width) * height * 4);
    return true;
}

int PopoverWindow::HitTestIndex(POINT pt) const {
    for (int i = static_cast<int>(targets_.size()) - 1; i >= 0; --i) {
        if (PointInRect(pt, targets_[static_cast<size_t>(i)].rect)) return i;
    }
    return -1;
}

std::wstring PopoverWindow::TooltipForTarget(const HitTarget& t) const {
    if (t.kind != HitKind::OutputDevice && t.kind != HitKind::InputDevice) return {};
    const auto& devices = t.kind == HitKind::OutputDevice ? state_.audio.outputs : state_.audio.inputs;
    for (const auto& d : devices) {
        // Only when the row shows a shortened label: never repeat the same text.
        if (d.id == t.payload) return d.name != d.shortName ? d.name : std::wstring{};
    }
    return {};
}

void PopoverWindow::UpdateHoverTooltip(int index) {
    if (!hwnd_ || !visible_ || index < 0 || index >= static_cast<int>(targets_.size()) || draggingAppPid_ != 0) {
        tooltip_.Hide();
        return;
    }
    const auto& t = targets_[static_cast<size_t>(index)];
    const std::wstring text = TooltipForTarget(t);
    if (text.empty()) {
        tooltip_.Hide();
        return;
    }
    POINT tl{t.rect.left, t.rect.top};
    POINT br{t.rect.right, t.rect.bottom};
    ClientToScreen(hwnd_, &tl);
    ClientToScreen(hwnd_, &br);
    tooltip_.Track(RECT{tl.x, tl.y, br.x, br.y}, text, dpi_, true, 460);
}

void PopoverWindow::HandleAppSliderAt(uint32_t pid, int x, bool forceCommit) {
    const auto it = appSliderRects_.find(pid);
    if (it == appSliderRects_.end()) return;
    const RECT& r = it->second;
    const int sw = std::max(1, static_cast<int>(r.right - r.left));
    const float frac = std::clamp(static_cast<float>(x - r.left) / static_cast<float>(sw), 0.f, 1.f);
    for (auto& s : state_.audio.sessions) {
        if (s.pid == pid) {
            s.volume = frac;
            if (frac > 0.005f) s.muted = false;
            break;
        }
    }
    Render();
    const uint64_t now = GetTickCount64();
    const bool movedEnough = lastCommittedVol_ < 0.f || std::abs(frac - lastCommittedVol_) >= 0.005f;
    if (callbacks_.onSetAppVolume && (forceCommit || (movedEnough && (now - lastCommitMs_) >= 35ULL))) {
        lastCommitMs_ = now;
        lastCommittedVol_ = frac;
        callbacks_.onSetAppVolume(pid, frac);
    }
}

void PopoverWindow::ActivateTarget(const HitTarget& t) {
    switch (t.kind) {
    case HitKind::Dismiss:
        Hide(true);
        return;
    case HitKind::OutputDevice:
        if (callbacks_.onSelectOutput) callbacks_.onSelectOutput(t.payload);
        Hide(true);
        return;
    case HitKind::InputDevice:
        if (callbacks_.onSelectInput) callbacks_.onSelectInput(t.payload);
        Hide(true);
        return;
    case HitKind::AppMute: {
        const uint32_t pid = static_cast<uint32_t>(_wtoi(t.payload.c_str()));
        if (pid != 0) {
            for (auto& s : state_.audio.sessions) {
                if (s.pid == pid) { s.muted = !s.muted; break; }
            }
            if (callbacks_.onToggleAppMute) callbacks_.onToggleAppMute(pid);
            Render();
        }
        return;
    }
    case HitKind::PinBatteryFirst:
        if (callbacks_.onPinBatteryFirst) callbacks_.onPinBatteryFirst(t.payload);
        Hide(true);
        return;
    case HitKind::ToggleBatteryInCapsule:
        if (callbacks_.onToggleBatteryInCapsule) callbacks_.onToggleBatteryInCapsule(t.payload);
        Hide(true);
        return;
    case HitKind::RefreshBatteries:
        if (callbacks_.onRefreshBatteries) callbacks_.onRefreshBatteries();
        Hide(true);
        return;
    case HitKind::ResetBatteryForecast:
        if (callbacks_.onResetBatteryForecast) callbacks_.onResetBatteryForecast(t.payload);
        Hide(true);
        return;
    case HitKind::PinAiInCapsule:
        if (callbacks_.onPinAiInCapsule) callbacks_.onPinAiInCapsule(WideToUtf8(t.payload));
        Hide(true);
        return;
    case HitKind::RefreshAiQuotas:
        if (callbacks_.onRefreshAiQuotas) callbacks_.onRefreshAiQuotas();
        Hide(true);
        return;
    case HitKind::SetupAiProvider:
        Hide(true);
        if (callbacks_.onSetupAiProvider) callbacks_.onSetupAiProvider(WideToUtf8(t.payload));
        return;
    case HitKind::ToggleKeepAwakeDisplay: {
        state_.keepAwakeIncludeDisplay = !state_.keepAwakeIncludeDisplay;
        if (state_.keepAwakeMode != KeepAwakeMode::Off) {
            state_.keepAwakeMode = state_.keepAwakeIncludeDisplay
                ? KeepAwakeMode::DisplayAndSystem
                : KeepAwakeMode::SystemOnly;
        }
        if (callbacks_.onToggleKeepAwakeDisplay) {
            callbacks_.onToggleKeepAwakeDisplay(state_.keepAwakeIncludeDisplay);
        }
        Render();
        return;
    }
    case HitKind::ToggleKeepAwakeInCapsule: {
        state_.keepAwakeShowInCapsule = !state_.keepAwakeShowInCapsule;
        if (callbacks_.onToggleKeepAwakeInCapsule) {
            callbacks_.onToggleKeepAwakeInCapsule(state_.keepAwakeShowInCapsule);
        }
        Render();
        return;
    }
    case HitKind::KeepAwakeStepDown: {
        const int cur = std::clamp(state_.keepAwakeCustomMinutes, 15, 720);
        const int step = cur <= 60 ? 15 : 30;
        state_.keepAwakeCustomMinutes = std::max(15, cur - step);
        if (callbacks_.onChangeKeepAwakeCustomMinutes) {
            callbacks_.onChangeKeepAwakeCustomMinutes(state_.keepAwakeCustomMinutes);
        }
        Render();
        return;
    }
    case HitKind::KeepAwakeStepUp: {
        const int cur = std::clamp(state_.keepAwakeCustomMinutes, 15, 720);
        const int step = cur < 60 ? 15 : 30;
        state_.keepAwakeCustomMinutes = std::min(720, cur + step);
        if (callbacks_.onChangeKeepAwakeCustomMinutes) {
            callbacks_.onChangeKeepAwakeCustomMinutes(state_.keepAwakeCustomMinutes);
        }
        Render();
        return;
    }
    case HitKind::KeepAwakeStartCustom: {
        const int mins = std::clamp(state_.keepAwakeCustomMinutes, 15, 720);
        const KeepAwakeMode mode = state_.keepAwakeIncludeDisplay
            ? KeepAwakeMode::DisplayAndSystem
            : KeepAwakeMode::SystemOnly;
        if (callbacks_.onSelectKeepAwake) callbacks_.onSelectKeepAwake(mode, mins);
        Hide(true);
        return;
    }
    case HitKind::KeepSystemTimed: {
        const int mins = std::max(0, _wtoi(t.payload.c_str()));
        const KeepAwakeMode mode = state_.keepAwakeIncludeDisplay
            ? KeepAwakeMode::DisplayAndSystem
            : KeepAwakeMode::SystemOnly;
        if (callbacks_.onSelectKeepAwake) callbacks_.onSelectKeepAwake(mode, mins);
        Hide(true);
        return;
    }
    case HitKind::StopKeepAwake:
        if (callbacks_.onSelectKeepAwake) callbacks_.onSelectKeepAwake(KeepAwakeMode::Off, 0);
        Hide(true);
        return;
    case HitKind::FocusStartPreset: {
        const int mins = std::clamp(_wtoi(t.payload.c_str()), 5, 180);
        if (callbacks_.onStartFocusWork) callbacks_.onStartFocusWork(mins);
        Hide(true);
        return;
    }
    case HitKind::FocusStepDown: {
        const int cur = std::clamp(state_.focusCustomMinutes, 5, 180);
        state_.focusCustomMinutes = std::max(5, cur - 5);
        if (callbacks_.onChangeFocusCustomMinutes) {
            callbacks_.onChangeFocusCustomMinutes(state_.focusCustomMinutes);
        }
        Render();
        return;
    }
    case HitKind::FocusStepUp: {
        const int cur = std::clamp(state_.focusCustomMinutes, 5, 180);
        state_.focusCustomMinutes = std::min(180, cur + 5);
        if (callbacks_.onChangeFocusCustomMinutes) {
            callbacks_.onChangeFocusCustomMinutes(state_.focusCustomMinutes);
        }
        Render();
        return;
    }
    case HitKind::FocusStartCustom: {
        const int mins = std::clamp(state_.focusCustomMinutes, 5, 180);
        if (callbacks_.onStartFocusWork) callbacks_.onStartFocusWork(mins);
        Hide(true);
        return;
    }
    case HitKind::FocusTogglePause:
        if (callbacks_.onToggleFocusPause) callbacks_.onToggleFocusPause();
        return;
    case HitKind::FocusExtend5:
        if (callbacks_.onExtendFocus) callbacks_.onExtendFocus(5);
        return;
    case HitKind::FocusStop:
        if (callbacks_.onStopFocus) callbacks_.onStopFocus();
        Hide(true);
        return;
    case HitKind::ToggleFocusInCapsule: {
        state_.focusShowInCapsule = !state_.focusShowInCapsule;
        if (callbacks_.onToggleFocusInCapsule) {
            callbacks_.onToggleFocusInCapsule(state_.focusShowInCapsule);
        }
        Render();
        return;
    }
    case HitKind::FocusSetSoundMode: {
        const int v = std::clamp(_wtoi(t.payload.c_str()), 0, 2);
        state_.focusSoundMode = static_cast<FocusSoundMode>(v);
        if (callbacks_.onSetFocusSoundMode) {
            callbacks_.onSetFocusSoundMode(state_.focusSoundMode);
        }
        Render();
        return;
    }
    default:
        break;
    }
}

LRESULT CALLBACK PopoverWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PopoverWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<PopoverWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<PopoverWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT PopoverWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wParam == TRUE) return 0;
        break;
    case WM_NCPAINT:
        return 0;
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd_, &ps);
        RenderGdi(dc);
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_DPICHANGED:
        // The popover is transient and anchored to a point of the panel computed for the old DPI:
        // close it rather than show it at a wrong size (the panel re-lays itself out).
        if (visible_) Hide(false);
        return 0;
    case WM_TIMER:
        if (wParam == kPopoverAnimTimer && animTimerActive_) {
            const uint64_t now = GetTickCount64();
            if (entrance_.duration) {
                if (!entrance_.Active(now)) entrance_ = {};
                PositionWindow(SWP_NOACTIVATE);
            }
            Render();
            return 0;
        }
        break;
    case WM_MOUSEMOVE: {
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            trackingMouse_ = true;
        }
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (draggingAppPid_ != 0) {
            HandleAppSliderAt(draggingAppPid_, pt.x, false);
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
        pressedIndex_ = idx;
        if (idx >= 0) {
            SetCapture(hwnd_);
            if (targets_[static_cast<size_t>(idx)].kind == HitKind::AppVolumeSlider) {
                const uint32_t pid = static_cast<uint32_t>(_wtoi(targets_[static_cast<size_t>(idx)].payload.c_str()));
                if (pid != 0) {
                    draggingAppPid_ = pid;
                    lastCommitMs_ = 0;
                    lastCommittedVol_ = -1.f;
                    HandleAppSliderAt(pid, pt.x, true);
                    return 0;
                }
            }
            Render();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (draggingAppPid_ != 0) {
            const uint32_t pid = draggingAppPid_;
            draggingAppPid_ = 0;
            pressedIndex_ = -1;
            ReleaseCapture();
            HandleAppSliderAt(pid, pt.x, true);
            return 0;
        }
        const int idx = HitTestIndex(pt);
        const int prevPressed = pressedIndex_;
        pressedIndex_ = -1;
        ReleaseCapture();
        if (prevPressed >= 0 && idx == prevPressed && idx < static_cast<int>(targets_.size())) {
            const HitTarget t = targets_[static_cast<size_t>(idx)];
            ActivateTarget(t);
        } else if (prevPressed >= 0) {
            Render();
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        if (kind_ == PopoverKind::MixerMenu) {
            const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd_, &pt);
            const int hit = HitTestIndex(pt);
            if (hit >= 0 && targets_[static_cast<size_t>(hit)].kind == HitKind::AppVolumeSlider) {
                const uint32_t pid = static_cast<uint32_t>(_wtoi(targets_[static_cast<size_t>(hit)].payload.c_str()));
                for (auto& s : state_.audio.sessions) {
                    if (s.pid == pid) {
                        s.volume = std::clamp(s.volume + delta / static_cast<float>(WHEEL_DELTA) * .04f, 0.f, 1.f);
                        if (s.volume > 0.005f) s.muted = false;
                        if (callbacks_.onSetAppVolume) callbacks_.onSetAppVolume(pid, s.volume);
                        Render();
                        break;
                    }
                }
            }
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            Hide(true);
            if (ownerHwnd_ && IsWindowVisible(ownerHwnd_)) {
                SetForegroundWindow(ownerHwnd_);
            }
            return 0;
        }
        break;
    case WM_ACTIVATE:
        if (!ignoringDeactivate_ && visible_ && LOWORD(wParam) == WA_INACTIVE) {
            HWND next = reinterpret_cast<HWND>(lParam);
            const bool toOwner = ownerHwnd_ && next == ownerHwnd_;
            const bool toCap = IsCapsuleHwnd(next);
            const bool toSet = settingsHwnd_ && IsWindow(settingsHwnd_) && IsWindowVisible(settingsHwnd_) &&
                (next == settingsHwnd_ || (next && GetAncestor(next, GA_ROOT) == settingsHwnd_));
            Hide(false);
            if (callbacks_.onDismiss) {
                callbacks_.onDismiss(!toOwner && !toCap && !toSet);
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        draggingAppPid_ = 0;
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
