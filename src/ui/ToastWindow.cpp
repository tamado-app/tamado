#include "ui/ToastWindow.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <dwmapi.h>
#include <windowsx.h>

#include "app/SystemPaths.h"
#include "app/WinTheme.h"
#include "ui/DesignTokens.h"

namespace tamado {
namespace {

constexpr wchar_t kToastClass[] = L"Tamado_Toast_V1";

int QueryMonitorEffectiveDpi(HMONITOR monitor) {
    if (!monitor) return 0;
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static HMODULE shcore = LoadSystemDll(L"shcore.dll");
    static auto getDpi = shcore
        ? reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"))
        : nullptr;
    if (getDpi) {
        UINT dx = 0, dy = 0;
        if (SUCCEEDED(getDpi(monitor, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx > 0) {
            return static_cast<int>(dx);
        }
    }
    return 0;
}

D2D1_COLOR_F D2DColor(int r, int g, int b, float a = 1.0f) {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

int DipToPx(float dip, int dpi) {
    return static_cast<int>(std::lround(dip * static_cast<float>(dpi) / 96.0f));
}

D2D1_COLOR_F ResolveBadgeColor(const design::Palette& pal, ToastBadgeTone tone) {
    switch (tone) {
    case ToastBadgeTone::Good:
        return pal.semantic.good;
    case ToastBadgeTone::Warn:
        return pal.semantic.warning;
    case ToastBadgeTone::Crit:
        return pal.semantic.critical;
    case ToastBadgeTone::Accent:
    default:
        return pal.semantic.accent;
    }
}

} // namespace

ToastWindow::~ToastWindow() {
    Destroy();
}

bool ToastWindow::Show(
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
    int dpi) {
    Destroy();

    themeStyle_ = themeStyle;
    appearance_ = appearance;
    iconPack_ = iconPack;
    dark_ = dark;
    highContrast_ = highContrast;
    accent_ = accent;
    content_ = std::move(content);
    anchorRect_ = anchorRect;
    monitorRect_ = monitorRect;

    HMONITOR targetMon = nullptr;
    if (!anchorRect_.IsEmpty()) {
        const POINT pt{(anchorRect_.left + anchorRect_.right) / 2, (anchorRect_.top + anchorRect_.bottom) / 2};
        targetMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    } else if (!monitorRect_.IsEmpty()) {
        const POINT pt{(monitorRect_.left + monitorRect_.right) / 2, (monitorRect_.top + monitorRect_.bottom) / 2};
        targetMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    } else {
        targetMon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    }

    if (monitorRect_.IsEmpty()) {
        MONITORINFO mi{sizeof(mi)};
        if (targetMon && GetMonitorInfoW(targetMon, &mi)) {
            monitorRect_ = RectI{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
        } else {
            monitorRect_ = RectI{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        }
    }

    if (dpi > 0) {
        dpi_ = dpi;
    } else {
        const int monDpi = QueryMonitorEffectiveDpi(targetMon);
        dpi_ = monDpi > 0 ? monDpi : 96;
    }

    WNDCLASSEXW existing{};
    if (!GetClassInfoExW(hInstance, kToastClass, &existing)) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInstance;
        wc.lpszClassName = kToastClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }
    }

    int x = 0;
    int y = 0;
    ComputeLayoutAndRect(x, y);

    const wchar_t* winTitle = content_.windowTitle.empty() ? L"Tamado Notification" : content_.windowTitle.c_str();
    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kToastClass,
        winTitle,
        WS_POPUP | WS_THICKFRAME,
        x, y, width_, height_,
        nullptr,
        nullptr,
        hInstance,
        this);
    if (!hwnd_) {
        backdropPbgra_.clear();
        backdropValid_ = false;
        canvas_.Release();
        return false;
    }

    // Reconcile DPI with the real window DPI before capturing the backdrop or showing,
    // so a stale 96-DPI fallback can never produce a shrunk or button-clipped toast.
    if (const UINT actualDpi = GetDpiForWindow(hwnd_); actualDpi > 0 && static_cast<int>(actualDpi) != dpi_) {
        dpi_ = static_cast<int>(actualDpi);
        ComputeLayoutAndRect(x, y);
    }

    const RECT screenRect{x, y, x + width_, y + height_};
    RefreshBackdrop(screenRect);

    canvas_.SetFontFamily(appearance_.fontFamily);
    useBackdrop_ = ApplyPopupWindowStyle(
        hwnd_, dark_, IsTransparencyEnabled(), highContrast_,
        appearance_.backdrop, themeStyle_, appearance_.tintPercent, backdropValid_);

    BOOL cloak = TRUE;
    DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_,
                 SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    visible_ = true;
    Render();
    DwmFlush();
    cloak = FALSE;
    DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));

    if (content_.autoDismissMs > 0) {
        SetTimer(hwnd_, kAutoDismissTimer, static_cast<UINT>(content_.autoDismissMs), nullptr);
    }
    return true;
}

void ToastWindow::ComputeLayoutAndRect(int& outX, int& outY) {
    const float hs = (appearance_.textScale == UiTextScale::Large) ? 1.07f
                   : (appearance_.textScale == UiTextScale::Compact ? 0.96f : 1.0f);
    const float ts = UiTextScaleFactor(appearance_.textScale);
    width_ = DipToPx(308.0f * hs, dpi_);

    // Measure whether the subtitle needs a second line (explicit newline or wider than text column).
    multiLineSubtitle_ = false;
    if (!content_.subtitle.empty()) {
        if (content_.subtitle.find(L'\n') != std::wstring::npos) {
            multiLineSubtitle_ = true;
        } else {
            canvas_.SetFontFamily(appearance_.fontFamily);
            if (canvas_.EnsureTextMetricsReady()) {
                const int pad = DipToPx(14.0f, dpi_);
                const int iconD = DipToPx(22.0f, dpi_);
                const int closeSz = DipToPx(22.0f, dpi_);
                const int textW = std::max(
                    DipToPx(60.0f, dpi_),
                    width_ - pad * 2 - iconD - DipToPx(10.0f, dpi_) - closeSz - DipToPx(6.0f, dpi_));
                const float subW = canvas_.MeasureText(
                    content_.subtitle.c_str(),
                    static_cast<float>(DipToPx(11.0f * ts, dpi_)),
                    DWRITE_FONT_WEIGHT_NORMAL,
                    false);
                if (subW > static_cast<float>(textW) + 1.0f) {
                    multiLineSubtitle_ = true;
                }
            }
        }
    }

    const bool hasActions = !content_.actions.empty();
    float baseHeightDip = hasActions ? 106.0f : 70.0f;
    if (multiLineSubtitle_) baseHeightDip += 16.0f;
    height_ = DipToPx(baseHeightDip * hs, dpi_);

    const int gap = DipToPx(10.0f, dpi_);
    const int margin = DipToPx(12.0f, dpi_);
    const RectI placed = ComputeToastRect(anchorRect_, monitorRect_, width_, height_, gap, margin);
    outX = placed.left;
    outY = placed.top;
}

void ToastWindow::Destroy() {
    visible_ = false;
    hovered_ = false;
    dismissOnLeave_ = false;
    trackingMouse_ = false;
    hoveredIndex_ = -1;
    pressedIndex_ = -1;
    targets_.clear();
    if (hwnd_) {
        KillTimer(hwnd_, kAutoDismissTimer);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    canvas_.Release();
    backdropPbgra_.clear();
    backdropPbgra_.shrink_to_fit();
    backdropValid_ = false;
    backdropW_ = 0;
    backdropH_ = 0;
    content_ = {};
}

void ToastWindow::RefreshBackdrop(const RECT& screenRect) {
    backdropValid_ = false;
    backdropPbgra_.clear();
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
    const int blurR = std::max(6, DipToPx(8.0f, dpi_) / 2);
    if (SoftD2DCanvas::BuildQuietGlassBackdrop(raw.data(), rw, rh, blurR, backdropPbgra_, dark_)) {
        backdropW_ = rw;
        backdropH_ = rh;
        backdropValid_ = true;
    }
}

void ToastWindow::DrawContent() {
    const float ts = UiTextScaleFactor(appearance_.textScale);
    auto px = [this](float dip) { return DipToPx(dip, dpi_); };
    const auto pal = design::ResolvePalette(themeStyle_, dark_, highContrast_, accent_);
    const bool solidMode = (themeStyle_ == ThemeStyle::CleanSolid) ||
                           (appearance_.backdrop == BackdropType::Solid) || !useBackdrop_ ||
                           (appearance_.tintPercent >= 100);

    targets_.clear();
    canvas_.SetFontFamily(appearance_.fontFamily);
    if (!canvas_.BeginDraw(width_, height_)) return;

    const float baseTint = BackdropTint(themeStyle_, dark_, appearance_.backdrop, appearance_.tintPercent, useBackdrop_);
    const float rad = static_cast<float>(px(8));
    canvas_.Clear(highContrast_ ? D2DColor(GetRValue(GetSysColor(COLOR_WINDOW)), GetGValue(GetSysColor(COLOR_WINDOW)), GetBValue(GetSysColor(COLOR_WINDOW)))
                                : D2DColor(0, 0, 0, 0));
    if (highContrast_) {
        canvas_.FillRoundedRect(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_),
                                rad, pal.surface.popoverBg, pal.semantic.accent, 1.5f);
    } else if (solidMode) {
        canvas_.FillRoundedRect(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_),
                                rad, pal.surface.popoverBg, pal.surface.popoverBorder, 1.0f);
    } else {
        if (backdropValid_ && !backdropPbgra_.empty() && backdropW_ == width_ && backdropH_ == height_) {
            canvas_.DrawRoundedImage(backdropPbgra_.data(), backdropW_, backdropH_,
                                     0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_), rad, 1.0f);
        }
        if (!dark_) {
            const float lightA = std::clamp(0.88f + baseTint * 0.08f, 0.88f, 0.96f);
            D2D1_COLOR_F bg = pal.surface.popoverBg;
            bg.a = lightA;
            canvas_.FillRoundedRect(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_),
                                    rad, bg, pal.surface.popoverBorder, 1.0f);
        } else {
            const float popTint = std::clamp(std::max(baseTint, 0.62f), 0.62f, 0.96f);
            canvas_.FillGlassShell(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_),
                                   rad, dark_, popTint, themeStyle_);
        }
    }

    const int pad = px(14);
    const D2D1_COLOR_F badgeCol = ResolveBadgeColor(pal, content_.badgeTone);

    // Top row: crisp icon badge + title + close button.
    const int iconD = px(22);
    const int iconX = pad;
    const int iconY = pad + px(1);
    canvas_.FillCircle(
        static_cast<float>(iconX) + iconD * 0.5f,
        static_cast<float>(iconY) + iconD * 0.5f,
        iconD * 0.5f,
        D2D1::ColorF(badgeCol.r, badgeCol.g, badgeCol.b, dark_ ? 0.22f : 0.16f));
    canvas_.DrawVectorIcon(
        content_.icon,
        iconPack_,
        static_cast<float>(iconX) + iconD * 0.5f,
        static_cast<float>(iconY) + iconD * 0.5f,
        static_cast<float>(px(12.5f)),
        badgeCol,
        content_.iconFilled);

    const int closeSz = px(22);
    const RECT closeR{width_ - pad - closeSz, pad - px(1), width_ - pad, pad - px(1) + closeSz};
    const int closeIdx = static_cast<int>(targets_.size());
    targets_.push_back({closeR, -1});
    if (hoveredIndex_ == closeIdx || pressedIndex_ == closeIdx) {
        canvas_.FillRoundedRect(
            static_cast<float>(closeR.left), static_cast<float>(closeR.top),
            static_cast<float>(closeR.right - closeR.left), static_cast<float>(closeR.bottom - closeR.top),
            static_cast<float>(px(6)),
            pressedIndex_ == closeIdx ? pal.surface.controlPress : pal.surface.controlHover);
    }
    canvas_.DrawVectorIcon(
        icons::IconId::Close, iconPack_,
        (closeR.left + closeR.right) * 0.5f, (closeR.top + closeR.bottom) * 0.5f,
        static_cast<float>(px(10.5f)),
        hoveredIndex_ == closeIdx ? pal.text.primary : pal.text.secondary, false);

    const int tx = iconX + iconD + px(10);
    const int tw = std::max(px(60), static_cast<int>(closeR.left - tx - px(6)));

    canvas_.DrawTextBlock(
        content_.title.c_str(),
        D2D1::RectF(static_cast<float>(tx), static_cast<float>(pad - px(1)),
                    static_cast<float>(tx + tw), static_cast<float>(pad + px(19))),
        pal.text.primary, static_cast<float>(px(12.5f * ts)), DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, false);

    if (!content_.subtitle.empty()) {
        if (multiLineSubtitle_) {
            const int subTop = pad + px(20);
            const int subBot = subTop + px(34);
            canvas_.DrawWrappedText(
                content_.subtitle.c_str(),
                D2D1::RectF(static_cast<float>(tx), static_cast<float>(subTop),
                            static_cast<float>(tx + tw), static_cast<float>(subBot)),
                pal.text.secondary, static_cast<float>(px(11.0f * ts)), DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_TEXT_ALIGNMENT_LEADING);
        } else {
            canvas_.DrawTextBlock(
                content_.subtitle.c_str(),
                D2D1::RectF(static_cast<float>(tx), static_cast<float>(pad + px(18)),
                            static_cast<float>(tx + tw), static_cast<float>(pad + px(35))),
                pal.text.secondary, static_cast<float>(px(11.0f * ts)), DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, false);
        }
    }

    // Bottom action pills (0..N buttons).
    const size_t n = content_.actions.size();
    if (n > 0) {
        const int btnH = px(30);
        const int btnY = height_ - pad - btnH;
        const int gap = px(6);
        const int innerW = width_ - pad * 2;
        const int totalGaps = gap * static_cast<int>(n - 1);
        const int availW = std::max(px(40), innerW - totalGaps);

        float sumWeights = 0.0f;
        for (const auto& act : content_.actions) {
            sumWeights += (act.weight > 0.0f ? act.weight : 1.0f);
        }
        if (sumWeights <= 0.0f) sumWeights = static_cast<float>(n);

        int curX = pad;
        for (size_t i = 0; i < n; ++i) {
            const auto& act = content_.actions[i];
            const float wFrac = (act.weight > 0.0f ? act.weight : 1.0f) / sumWeights;
            const int bw = (i + 1 == n)
                ? std::max(px(28), (pad + innerW) - curX)
                : std::max(px(28), static_cast<int>(std::lround(availW * wFrac)));
            const RECT r{curX, btnY, curX + bw, btnY + btnH};
            curX += bw + gap;

            const int idx = static_cast<int>(targets_.size());
            targets_.push_back({r, static_cast<int>(i)});
            const bool hot = hoveredIndex_ == idx;
            const bool down = pressedIndex_ == idx;
            D2D1_COLOR_F bg = act.primary
                ? (down ? D2D1::ColorF(badgeCol.r * 0.84f, badgeCol.g * 0.84f, badgeCol.b * 0.84f, 0.96f)
                        : (hot ? D2D1::ColorF(std::min(1.0f, badgeCol.r * 1.08f), std::min(1.0f, badgeCol.g * 1.08f), std::min(1.0f, badgeCol.b * 1.08f), 0.98f)
                               : D2D1::ColorF(badgeCol.r, badgeCol.g, badgeCol.b, 0.90f)))
                : (down ? pal.surface.controlPress : (hot ? pal.surface.controlHover : pal.surface.controlRest));
            D2D1_COLOR_F border = act.primary ? D2D1::ColorF(0, 0, 0, 0) : pal.surface.separator;
            canvas_.FillRoundedRect(
                static_cast<float>(r.left), static_cast<float>(r.top),
                static_cast<float>(r.right - r.left), static_cast<float>(r.bottom - r.top),
                static_cast<float>(px(8)), bg, border, 1.0f);
            const float badgeLuma = 0.2126f * badgeCol.r + 0.7152f * badgeCol.g + 0.0722f * badgeCol.b;
            const D2D1_COLOR_F primaryText = (badgeLuma > 0.56f && !highContrast_)
                ? D2DColor(18, 20, 26, 1.0f)
                : pal.text.onAccent;
            canvas_.DrawTextBlock(
                act.label.c_str(),
                D2D1::RectF(static_cast<float>(r.left + px(4)), static_cast<float>(r.top),
                            static_cast<float>(r.right - px(4)), static_cast<float>(r.bottom)),
                act.primary ? primaryText : pal.text.primary,
                static_cast<float>(px(11.5f * ts)),
                act.primary ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, false);
        }
    }

    canvas_.EndDraw();
}

void ToastWindow::Render() {
    if (!hwnd_ || !visible_) return;
    HDC hdc = GetDC(hwnd_);
    if (hdc) {
        RenderGdi(hdc);
        ReleaseDC(hwnd_, hdc);
    }
}

void ToastWindow::RenderGdi(HDC hdc) {
    if (!hdc || width_ <= 0 || height_ <= 0) return;
    if (hwnd_ && visible_ && !correctingSize_) {
        RECT cr{};
        if (GetClientRect(hwnd_, &cr) && ((cr.right - cr.left) != width_ || (cr.bottom - cr.top) != height_)) {
            correctingSize_ = true;
            SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, width_, height_,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            correctingSize_ = false;
        }
    }
    DrawContent();
    if (HDC mem = canvas_.MemoryDc()) {
        BitBlt(hdc, 0, 0, width_, height_, mem, 0, 0, SRCCOPY);
    }
}

bool ToastWindow::CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height) {
    if (!visible_ || width_ <= 0 || height_ <= 0) return false;
    DrawContent();
    if (!canvas_.Pixels()) return false;
    width = width_;
    height = height_;
    const size_t bytes = static_cast<size_t>(width_) * height_ * 4;
    pixels.resize(bytes);
    std::memcpy(pixels.data(), canvas_.Pixels(), bytes);
    return true;
}

int ToastWindow::HitTest(POINT pt) const {
    for (int i = static_cast<int>(targets_.size()) - 1; i >= 0; --i) {
        if (PtInRect(&targets_[static_cast<size_t>(i)].rect, pt)) return i;
    }
    return -1;
}

void ToastWindow::ActivateHit(int actionIndex) {
    std::function<void()> cb;
    if (actionIndex >= 0 && actionIndex < static_cast<int>(content_.actions.size())) {
        cb = std::move(content_.actions[static_cast<size_t>(actionIndex)].onClick);
    } else {
        cb = std::move(content_.onClose);
    }
    Destroy();
    if (cb) cb();
}

LRESULT CALLBACK ToastWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ToastWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<ToastWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    self = reinterpret_cast<ToastWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT ToastWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        if (mmi && width_ > 0 && height_ > 0) {
            mmi->ptMinTrackSize.x = width_;
            mmi->ptMinTrackSize.y = height_;
            mmi->ptMaxTrackSize.x = width_;
            mmi->ptMaxTrackSize.y = height_;
            return 0;
        }
        break;
    }
    case WM_DPICHANGED: {
        const int newDpi = HIWORD(wParam);
        if (newDpi > 0 && newDpi != dpi_) {
            dpi_ = newDpi;
            if (visible_) {
                int x = 0;
                int y = 0;
                ComputeLayoutAndRect(x, y);
                BOOL cloak = TRUE;
                DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
                SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_,
                             SWP_NOACTIVATE | SWP_FRAMECHANGED);
                RefreshBackdrop(RECT{x, y, x + width_, y + height_});
                useBackdrop_ = ApplyPopupWindowStyle(
                    hwnd_, dark_, IsTransparencyEnabled(), highContrast_,
                    appearance_.backdrop, themeStyle_, appearance_.tintPercent, backdropValid_);
                Render();
                DwmFlush();
                cloak = FALSE;
                DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
            }
        }
        return 0;
    }
    case WM_NCCALCSIZE:
        if (wParam == TRUE) return 0;
        break;
    case WM_NCPAINT:
        return 0;
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd_, &ps);
        RenderGdi(dc);
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kAutoDismissTimer) {
            if (hovered_) {
                dismissOnLeave_ = true;
                KillTimer(hwnd_, kAutoDismissTimer);
            } else {
                ActivateHit(-1);
            }
            return 0;
        }
        break;
    case WM_MOUSEMOVE: {
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            trackingMouse_ = true;
        }
        hovered_ = true;
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int idx = HitTest(pt);
        if (idx != hoveredIndex_) {
            hoveredIndex_ = idx;
            Render();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        hovered_ = false;
        if (dismissOnLeave_ && hwnd_) {
            dismissOnLeave_ = false;
            SetTimer(hwnd_, kAutoDismissTimer, kLeaveGraceMs, nullptr);
        }
        if (hoveredIndex_ != -1 || pressedIndex_ != -1) {
            hoveredIndex_ = -1;
            pressedIndex_ = -1;
            Render();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        pressedIndex_ = HitTest(pt);
        SetCapture(hwnd_);
        Render();
        return 0;
    }
    case WM_LBUTTONUP: {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int wasPressed = pressedIndex_;
        pressedIndex_ = -1;
        if (GetCapture() == hwnd_) ReleaseCapture();
        const int idx = HitTest(pt);
        if (wasPressed >= 0 && idx == wasPressed && idx < static_cast<int>(targets_.size())) {
            ActivateHit(targets_[static_cast<size_t>(idx)].actionIndex);
        } else {
            Render();
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        pressedIndex_ = -1;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace tamado
