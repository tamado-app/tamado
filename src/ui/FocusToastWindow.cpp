#include "ui/FocusToastWindow.h"

#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include <windowsx.h>

#include "app/WinTheme.h"
#include "ui/DesignTokens.h"
#include "ui/VectorIcons.h"

namespace tamado {
namespace {

constexpr wchar_t kFocusToastClass[] = L"Tamado_FocusToast_V1";

D2D1_COLOR_F D2DColor(int r, int g, int b, float a = 1.0f) {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

int DipToPx(float dip, int dpi) {
    return static_cast<int>(std::lround(dip * static_cast<float>(dpi) / 96.0f));
}

} // namespace

FocusToastWindow::~FocusToastWindow() {
    Destroy();
}

bool FocusToastWindow::Show(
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
    FocusToastCallbacks callbacks,
    int autoDismissMs) {
    Destroy();

    themeStyle_ = themeStyle;
    appearance_ = appearance;
    iconPack_ = iconPack;
    dark_ = dark;
    highContrast_ = highContrast;
    accent_ = accent;
    completedPhase_ = completedPhase;
    completedMinutes_ = std::max(1, completedMinutes);
    lastWorkMinutes_ = std::clamp(lastWorkMinutes, 5, 180);
    dpi_ = dpi > 0 ? dpi : 96;
    callbacks_ = std::move(callbacks);
    autoDismissMs_ = autoDismissMs;

    WNDCLASSEXW existing{};
    if (!GetClassInfoExW(hInstance, kFocusToastClass, &existing)) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInstance;
        wc.lpszClassName = kFocusToastClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }
    }

    const float hs = (appearance_.textScale == UiTextScale::Large) ? 1.07f
                   : (appearance_.textScale == UiTextScale::Compact ? 0.96f : 1.0f);
    width_ = DipToPx(308.0f * hs, dpi_);
    height_ = DipToPx(106.0f * hs, dpi_);

    const int gap = DipToPx(10.0f, dpi_);
    const int margin = DipToPx(12.0f, dpi_);
    int x = monitorRect.right - width_ - margin;
    int y = monitorRect.bottom - height_ - margin;
    if (!anchorRect.IsEmpty()) {
        x = anchorRect.right - width_;
        y = anchorRect.top - height_ - gap;
        if (y < monitorRect.top + margin) {
            y = anchorRect.bottom + gap;
        }
    }
    x = std::clamp(x, monitorRect.left + margin, std::max(monitorRect.left + margin, monitorRect.right - width_ - margin));
    y = std::clamp(y, monitorRect.top + margin, std::max(monitorRect.top + margin, monitorRect.bottom - height_ - margin));

    const RECT screenRect{x, y, x + width_, y + height_};
    RefreshBackdrop(screenRect);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kFocusToastClass,
        L"Tamado Focus",
        WS_POPUP | WS_THICKFRAME,
        x, y, width_, height_,
        nullptr,
        nullptr,
        hInstance,
        this);
    if (!hwnd_) {
        backdropPbgra_.clear();
        backdropValid_ = false;
        return false;
    }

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

    if (autoDismissMs_ > 0) {
        SetTimer(hwnd_, kAutoDismissTimer, static_cast<UINT>(autoDismissMs_), nullptr);
    }
    return true;
}

void FocusToastWindow::Destroy() {
    visible_ = false;
    hovered_ = false;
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
}

void FocusToastWindow::RefreshBackdrop(const RECT& screenRect) {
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

void FocusToastWindow::DrawContent() {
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
    const bool isBreak = (completedPhase_ == FocusPhase::Break);
    const D2D1_COLOR_F badgeCol = isBreak ? pal.semantic.good : pal.semantic.accent;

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
        isBreak ? icons::IconId::Check : icons::IconId::Timer,
        iconPack_,
        static_cast<float>(iconX) + iconD * 0.5f,
        static_cast<float>(iconY) + iconD * 0.5f,
        static_cast<float>(px(12.5f)),
        badgeCol,
        true);

    const int closeSz = px(22);
    const RECT closeR{width_ - pad - closeSz, pad - px(1), width_ - pad, pad - px(1) + closeSz};
    const int closeIdx = static_cast<int>(targets_.size());
    targets_.push_back({closeR, HitKind::Close});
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
    const std::wstring title = isBreak
        ? L"Перерыв завершён"
        : (L"Фокус завершён · " + FormatDurationMinutes(completedMinutes_));
    const std::wstring subtitle = isBreak
        ? L"Можно вернуться к задачам"
        : L"Отличная сессия — пора передохнуть";

    canvas_.DrawTextBlock(
        title.c_str(),
        D2D1::RectF(static_cast<float>(tx), static_cast<float>(pad - px(1)),
                    static_cast<float>(tx + tw), static_cast<float>(pad + px(19))),
        pal.text.primary, static_cast<float>(px(12.5f * ts)), DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, false);
    canvas_.DrawTextBlock(
        subtitle.c_str(),
        D2D1::RectF(static_cast<float>(tx), static_cast<float>(pad + px(18)),
                    static_cast<float>(tx + tw), static_cast<float>(pad + px(35))),
        pal.text.secondary, static_cast<float>(px(11.0f * ts)), DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, false);

    // Bottom action pills.
    const int btnH = px(30);
    const int btnY = height_ - pad - btnH;
    const int gap = px(6);
    const int innerW = width_ - pad * 2;

    auto drawBtn = [&](RECT r, const std::wstring& label, HitKind kind, bool primaryBtn) {
        const int idx = static_cast<int>(targets_.size());
        targets_.push_back({r, kind});
        const bool hot = hoveredIndex_ == idx;
        const bool down = pressedIndex_ == idx;
        D2D1_COLOR_F bg = primaryBtn
            ? (down ? D2D1::ColorF(badgeCol.r * 0.84f, badgeCol.g * 0.84f, badgeCol.b * 0.84f, 0.96f)
                    : (hot ? D2D1::ColorF(std::min(1.0f, badgeCol.r * 1.08f), std::min(1.0f, badgeCol.g * 1.08f), std::min(1.0f, badgeCol.b * 1.08f), 0.98f)
                           : D2D1::ColorF(badgeCol.r, badgeCol.g, badgeCol.b, 0.90f)))
            : (down ? pal.surface.controlPress : (hot ? pal.surface.controlHover : pal.surface.controlRest));
        D2D1_COLOR_F border = primaryBtn ? D2D1::ColorF(0, 0, 0, 0) : pal.surface.separator;
        canvas_.FillRoundedRect(
            static_cast<float>(r.left), static_cast<float>(r.top),
            static_cast<float>(r.right - r.left), static_cast<float>(r.bottom - r.top),
            static_cast<float>(px(8)), bg, border, 1.0f);
        canvas_.DrawTextBlock(
            label.c_str(),
            D2D1::RectF(static_cast<float>(r.left + px(4)), static_cast<float>(r.top),
                        static_cast<float>(r.right - px(4)), static_cast<float>(r.bottom)),
            primaryBtn ? pal.text.onAccent : pal.text.primary,
            static_cast<float>(px(11.5f * ts)),
            primaryBtn ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, false);
    };

    if (!isBreak) {
        const int w1 = static_cast<int>(std::lround(innerW * 0.45f));
        const int w2 = static_cast<int>(std::lround(innerW * 0.24f));
        drawBtn({pad, btnY, pad + w1, btnY + btnH}, L"Перерыв 5м", HitKind::PrimaryAction, true);
        drawBtn({pad + w1 + gap, btnY, pad + w1 + gap + w2, btnY + btnH}, L"+5м", HitKind::SecondaryAction, false);
        drawBtn({pad + w1 + gap + w2 + gap, btnY, pad + innerW, btnY + btnH}, L"Готово", HitKind::Dismiss, false);
    } else {
        const int w1 = static_cast<int>(std::lround(innerW * 0.60f));
        const std::wstring focusLbl = L"Фокус " + std::to_wstring(lastWorkMinutes_) + L"м";
        drawBtn({pad, btnY, pad + w1, btnY + btnH}, focusLbl, HitKind::PrimaryAction, true);
        drawBtn({pad + w1 + gap, btnY, pad + innerW, btnY + btnH}, L"Готово", HitKind::Dismiss, false);
    }

    canvas_.EndDraw();
}

void FocusToastWindow::Render() {
    if (!hwnd_ || !visible_) return;
    HDC hdc = GetDC(hwnd_);
    if (hdc) {
        RenderGdi(hdc);
        ReleaseDC(hwnd_, hdc);
    }
}

void FocusToastWindow::RenderGdi(HDC hdc) {
    if (!hdc || width_ <= 0 || height_ <= 0) return;
    DrawContent();
    if (HDC mem = canvas_.MemoryDc()) {
        BitBlt(hdc, 0, 0, width_, height_, mem, 0, 0, SRCCOPY);
    }
}

bool FocusToastWindow::CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height) {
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

int FocusToastWindow::HitTest(POINT pt) const {
    for (int i = static_cast<int>(targets_.size()) - 1; i >= 0; --i) {
        if (PtInRect(&targets_[static_cast<size_t>(i)].rect, pt)) return i;
    }
    return -1;
}

void FocusToastWindow::ActivateHit(HitKind kind) {
    auto cbs = callbacks_;
    const bool isBreak = (completedPhase_ == FocusPhase::Break);
    const int workMins = lastWorkMinutes_;
    Destroy();
    switch (kind) {
    case HitKind::PrimaryAction:
        if (!isBreak && cbs.onStartBreak) cbs.onStartBreak(5);
        else if (isBreak && cbs.onStartWork) cbs.onStartWork(workMins);
        break;
    case HitKind::SecondaryAction:
        if (!isBreak && cbs.onExtendWork) cbs.onExtendWork(5);
        break;
    case HitKind::Close:
    case HitKind::Dismiss:
    default:
        if (cbs.onDismiss) cbs.onDismiss();
        break;
    }
}

LRESULT CALLBACK FocusToastWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    FocusToastWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<FocusToastWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    self = reinterpret_cast<FocusToastWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT FocusToastWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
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
            if (!hovered_) {
                ActivateHit(HitKind::Dismiss);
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
            ActivateHit(targets_[static_cast<size_t>(idx)].kind);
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
