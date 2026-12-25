#include "ui/CapsuleWindow.h"

#include <algorithm>
#include <cmath>
#include <windowsx.h>
#include <string>

#include "ai/AiQuotaLogic.h"
#include "app/I18n.h"
#include "app/QuickActions.h"
#include "app/WinTheme.h"
#include "sensors/SensorFormat.h"
#include "ui/DesignTokens.h"

namespace tamado {

namespace {

constexpr UINT_PTR kMoveTimer = 1;
constexpr UINT_PTR kEqTimer = 2;
constexpr UINT_PTR kFadeTimer = 3;
constexpr UINT_PTR kToastTimer = 4;
constexpr UINT_PTR kMediaClickTimer = 5;
constexpr wchar_t kCapsuleClassName[] = L"Tamado_CapsuleWindow";

} // namespace

CapsuleWindow::~CapsuleWindow() {
    Destroy();
}

bool CapsuleWindow::Create(
    HINSTANCE hInstance,
    RendererMode rendererMode,
    ThemeStyle themeStyle,
    TargetCallback onLeftClick,
    ClickCallback onRightClick) {
    rendererMode_ = rendererMode;
    themeStyle_ = themeStyle;
    softCanvas_.UseCapsuleFonts();
    systemMotion_ = SystemAllowsAnimations();
    appearance_.capsuleStyle = themeStyle == ThemeStyle::LiquidGlassLite ? CapsuleStyle::Glass : CapsuleStyle::Transparent;
    onLeftClick_ = std::move(onLeftClick);
    onRightClick_ = std::move(onRightClick);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &CapsuleWindow::WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = kCapsuleClassName;
    RegisterClassExW(&wc);

    DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE;
    if (rendererMode_ == RendererMode::FullD2D) {
        exStyle |= WS_EX_NOREDIRECTIONBITMAP;
    } else {
        exStyle |= WS_EX_LAYERED;
    }

    hwnd_ = CreateWindowExW(
        exStyle,
        kCapsuleClassName,
        L"Tamado Capsule",
        WS_POPUP,
        0, 0, 160, 40,
        nullptr,
        nullptr,
        hInstance,
        this);

    if (hwnd_) {
        if (rendererMode_ != RendererMode::FullD2D) {
            ApplyCapsuleGlassBackdrop(hwnd_, false, true, 0);
        }
        tooltip_.Create(hInstance);
    }
    RefreshTheme();
    return hwnd_ != nullptr;
}

void CapsuleWindow::Destroy() {
    tooltip_.Destroy();
    if (hwnd_) {
        KillTimer(hwnd_, kMoveTimer);
        KillTimer(hwnd_, kEqTimer);
        KillTimer(hwnd_, kFadeTimer);
        KillTimer(hwnd_, kToastTimer);
        KillTimer(hwnd_, kMediaClickTimer);
    }
    eqTimerActive_ = false;
    fadeTimerActive_ = false;
    toastTimerActive_ = false;
    mediaClickTimerActive_ = false;
    mediaClickCount_ = 0;
    volumeToastUntilMs_ = 0;
    textTransitions_.clear();
    stateAnims_.clear();
    acrylicActive_ = false;
    lastAcrylicW_ = 0;
    lastAcrylicH_ = 0;
    d2dSurface_.Release();
    softCanvas_.Release();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    visible_ = false;
}

void CapsuleWindow::UpdateMetrics(const CapsuleMetrics& metrics) {
    if (metrics_ == metrics) return;
    metrics_ = metrics;
    std::wstring accessible = TrFmt("capsule.a11y.base", {
        {"cpu", std::to_wstring(metrics_.cpuPercent)},
        {"ram", std::to_wstring(metrics_.ramPercent)}
    });
    if (metrics_.vramPercent >= 0) {
        accessible += TrFmt("capsule.a11y.vram", {{"vram", std::to_wstring(metrics_.vramPercent)}});
    }
    for (const auto& device : metrics_.batteries) {
        accessible += L" " + device.name + L" " +
            (device.percent < 0
                ? Tr("capsule.a11y.device_na")
                : TrFmt("capsule.a11y.device_pct", {{"percent", std::to_wstring(device.percent)}})) + L".";
    }
    SetWindowTextW(hwnd_, accessible.c_str());
    if (visible_) {
        UpdateEqTimer();
        Render();
    }
}

void CapsuleWindow::ApplySettings(const UserConfig& config) {
    themeStyle_ = config.themeStyle;
    appearance_ = config.appearance;
    settings_ = config.capsule;
    softCanvas_.SetFontFamily(settings_.customFont ? settings_.fontFamily : appearance_.fontFamily);
    if (!config.batteriesEnabled || !config.batteriesShowInCapsule) settings_.batteryCount = 0;
    showAi_ = config.aiQuotasEnabled && config.aiQuotasShowInCapsule;
    RefreshTheme();
}

void CapsuleWindow::PreviewTint(int percent) {
    if (appearance_.capsuleTintPercent == percent) return;
    appearance_.capsuleTintPercent = percent;
    if (acrylicActive_) {
        ApplyCapsuleGlassBackdrop(hwnd_, true, dark_, percent);
    }
    if (visible_) Render();
}

void CapsuleWindow::SetSystemPaused(bool paused) {
    if (systemPaused_ == paused) return;
    systemPaused_ = paused;
    RefreshTheme();  // recomputes systemMotion_: running animations and the equalizer stop at once
}

void CapsuleWindow::RefreshTheme() {
    systemMotion_ = SystemAllowsAnimations() && !systemPaused_;
    dark_ = ResolveDarkMode(appearance_.theme);
    highContrast_ = IsHighContrastEnabled();
    accent_ = ResolveAccent(appearance_.accent, dark_, appearance_.customAccentRgb);
    tooltip_.Configure(themeStyle_, dark_, highContrast_, accent_,
                       appearance_.fontFamily, appearance_.animate, appearance_.textScale);
    SyncBackdropMode();
    if ((!systemMotion_ || !appearance_.animate) && visible_) {
        StopMove();
        textTransitions_.clear();
        stateAnims_.clear();
        UpdateFadeTimer();
    }
    UpdateEqTimer();
    if (visible_) {
        Render();
    }
}

void CapsuleWindow::SyncBackdropMode() {
    if (!hwnd_ || rendererMode_ == RendererMode::FullD2D) return;
    const bool wantAcrylic = appearance_.capsuleStyle == CapsuleStyle::Acrylic &&
                             !highContrast_ && IsTransparencyEnabled();
    const int capTintPct = appearance_.capsuleTintPercent >= 0 ? appearance_.capsuleTintPercent : appearance_.tintPercent;
    if (wantAcrylic == acrylicActive_) {
        if (acrylicActive_) {
            ApplyCapsuleGlassBackdrop(hwnd_, true, dark_, capTintPct);
        }
        return;
    }
    acrylicActive_ = wantAcrylic;
    lastAcrylicW_ = 0;
    lastAcrylicH_ = 0;
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if (acrylicActive_) {
        ex &= ~WS_EX_LAYERED;
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
        ApplyCapsuleGlassBackdrop(hwnd_, true, dark_, capTintPct);
    } else {
        ApplyCapsuleGlassBackdrop(hwnd_, false, dark_, capTintPct);
        ex |= WS_EX_LAYERED;
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
    }
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void CapsuleWindow::UpdateEqTimer() {
    if (!hwnd_) return;
    const bool wantEq = visible_ && metrics_.mediaPlaying && settings_.player &&
                        appearance_.musicEqualizer && appearance_.animate && systemMotion_;
    if (wantEq && !eqTimerActive_) {
        eqTimerActive_ = SetTimer(hwnd_, kEqTimer, 70, nullptr) != 0;
    } else if (!wantEq && eqTimerActive_) {
        KillTimer(hwnd_, kEqTimer);
        eqTimerActive_ = false;
    }
}

float CapsuleWindow::AnimateState(const std::wstring& key, float target, uint64_t durationMs) {
    auto [it, inserted] = stateAnims_.try_emplace(key);
    auto& st = it->second;
    if (inserted || !appearance_.animate || !systemMotion_ || durationMs == 0) {
        st.anim = {target, target};
    } else {
        st.anim.Retarget(target, frameTime_, durationMs, 0.0f);
    }
    st.frame = frame_;
    return st.anim.Value(frameTime_);
}

void CapsuleWindow::UpdateFadeTimer() {
    if (!hwnd_) return;
    std::erase_if(textTransitions_, [this](const auto& kv) { return kv.second.frame != frame_; });
    std::erase_if(stateAnims_, [this](const auto& kv) { return kv.second.frame != frame_; });
    const uint64_t now = frameTime_;
    const bool numActive = appearance_.animate && appearance_.animateNumbers && systemMotion_ &&
        std::any_of(textTransitions_.begin(), textTransitions_.end(), [now](const auto& kv) {
            return kv.second.Active(now);
        });
    const bool stateActive = appearance_.animate && systemMotion_ &&
        std::any_of(stateAnims_.begin(), stateAnims_.end(), [now](const auto& kv) {
            return kv.second.anim.Active(now);
        });
    const bool wantFade = visible_ && (numActive || stateActive);
    // Hover / press feedback stays at 60 fps; a 180 ms number crossfade looks the same at 30 fps.
    const UINT interval = stateActive ? 16u : 33u;
    if (wantFade && (!fadeTimerActive_ || fadeTimerMs_ != interval)) {
        fadeTimerActive_ = SetTimer(hwnd_, kFadeTimer, interval, nullptr) != 0;
        fadeTimerMs_ = interval;
    } else if (!wantFade && fadeTimerActive_) {
        KillTimer(hwnd_, kFadeTimer);
        fadeTimerActive_ = false;
    }
}

void CapsuleWindow::ShowVolumeToast(int volumePercent, bool muted) {
    volumeToastPercent_ = std::clamp(volumePercent, 0, 100);
    volumeToastMuted_ = muted;
    volumeToastUntilMs_ = GetTickCount64() + 950ULL;
    if (hwnd_) {
        toastTimerActive_ = SetTimer(hwnd_, kToastTimer, 980, nullptr) != 0;
    }
    if (visible_) Render();
}

void CapsuleWindow::Hide() {
    if (!hwnd_) return;
    tooltip_.Hide();
    if (visible_) {
        KillTimer(hwnd_, kMoveTimer);
        KillTimer(hwnd_, kEqTimer);
        KillTimer(hwnd_, kFadeTimer);
        KillTimer(hwnd_, kToastTimer);
        KillTimer(hwnd_, kMediaClickTimer);
        eqTimerActive_ = false;
        fadeTimerActive_ = false;
        toastTimerActive_ = false;
        mediaClickTimerActive_ = false;
        mediaClickCount_ = 0;
        volumeToastUntilMs_ = 0;
        textTransitions_.clear();
        stateAnims_.clear();
        moveX_ = {};
        moveY_ = {};
        ShowWindow(hwnd_, SW_HIDE);
        visible_ = false;
    }
}

void CapsuleWindow::ApplyLayout(const CapsuleLayoutResult& layout, int dpi) {
    if (!hwnd_) return;
    if (!layout.visible || layout.rectPx.IsEmpty()) {
        Hide();
        return;
    }

    const bool sizeChanged = (rect_.Width() != layout.rectPx.Width() ||
                              rect_.Height() != layout.rectPx.Height());
    const bool densityChanged = (density_ != layout.density);
    const bool dpiChanged = (dpi_ != dpi);

    const auto now = GetTickCount64();
    const bool anchorChanged = rect_.left != layout.rectPx.left || rect_.top != layout.rectPx.top;
    const bool slide = visible_ && !sizeChanged && !dpiChanged && appearance_.animate && systemMotion_ &&
        std::abs(rect_.left - layout.rectPx.left) <= DipToPx(125, dpi_) &&
        std::abs(rect_.top - layout.rectPx.top) <= DipToPx(12, dpi_);
    const bool sideChanged = placedOnLeft_ != layout.placedOnLeft;
    placedOnLeft_ = layout.placedOnLeft;
    rect_ = layout.rectPx;
    density_ = layout.density;
    dpi_ = dpi > 0 ? dpi : 96;

    const bool needsRender = !visible_ || sizeChanged || densityChanged || dpiChanged || sideChanged;
    if (needsRender && (!visible_ || acrylicActive_)) {
        // Compute exact pillRect_ BEFORE positioning the HWND so there is never a stale left tail in any style.
        KillTimer(hwnd_, kMoveTimer);
        moveX_ = {static_cast<float>(rect_.left), static_cast<float>(rect_.left)};
        moveY_ = {static_cast<float>(rect_.top), static_cast<float>(rect_.top)};
        visible_ = true;
        UpdateEqTimer();
        Render();
        return;
    }

    if (slide && anchorChanged) {
        moveX_.Retarget(static_cast<float>(rect_.left), now, 150);
        moveY_.Retarget(static_cast<float>(rect_.top), now, 150);
        if (!SetTimer(hwnd_, kMoveTimer, 16, nullptr)) StopMove();
    } else if (!slide || (!moveX_.Active(now) && !moveY_.Active(now))) {
        StopMove();
    }

    if (needsRender) {
        visible_ = true;
        UpdateEqTimer();
        Render();
    }
}

void CapsuleWindow::MoveTo(int left, int top) {
    const int pw = static_cast<int>(pillRect_.right - pillRect_.left);
    if (pw <= 1) return; // Wait for DrawCapsule() in RenderGdi() to compute exact pill width.
    const int pxLeft = placedOnLeft_ ? left : (left + rect_.Width() - pw);
    if (acrylicActive_) {
        const bool dimChanged = (pw != lastAcrylicW_ || rect_.Height() != lastAcrylicH_);
        const UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW | (dimChanged ? SWP_FRAMECHANGED : 0);
        SetWindowPos(hwnd_, HWND_TOPMOST, pxLeft, top, pw, rect_.Height(), flags);
        if (dimChanged) {
            const int capTintPct = appearance_.capsuleTintPercent >= 0 ? appearance_.capsuleTintPercent : appearance_.tintPercent;
            ApplyCapsuleGlassBackdrop(hwnd_, true, dark_, capTintPct);
            lastAcrylicW_ = pw;
            lastAcrylicH_ = rect_.Height();
        }
        return;
    }
    SetWindowPos(hwnd_, HWND_TOPMOST, pxLeft, top, pw, rect_.Height(),
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void CapsuleWindow::StopMove() {
    KillTimer(hwnd_, kMoveTimer);
    moveX_ = {static_cast<float>(rect_.left), static_cast<float>(rect_.left)};
    moveY_ = {static_cast<float>(rect_.top), static_cast<float>(rect_.top)};
    MoveTo(rect_.left, rect_.top);
}

void CapsuleWindow::Render() {
    if (!hwnd_ || rect_.IsEmpty()) return;
    if (rendererMode_ == RendererMode::FullD2D) {
        RenderD2D();
    } else {
        RenderGdi();
    }
}

PanelTarget CapsuleWindow::TargetAt(POINT point) const {
    for (const auto& area : hitAreas_) if (PtInRect(&area.rect, point)) return area.target;
    return {};
}

std::vector<std::pair<RECT, PanelTarget>> CapsuleWindow::TargetAreas() const {
    std::vector<std::pair<RECT, PanelTarget>> areas;
    for (const auto& area : hitAreas_) areas.push_back({area.rect, area.target});
    return areas;
}

void CapsuleWindow::UpdateTooltip(POINT point) {
    if (!hwnd_ || !visible_) return;
    if (IsRectEmpty(&pillRect_) || !PtInRect(&pillRect_, point)) {
        tooltip_.Hide();
        return;
    }

    std::wstring text;
    RECT logicalAnchor = pillRect_;
    if (!IsRectEmpty(&micButtonRect_) && PtInRect(&micButtonRect_, point)) {
        logicalAnchor = micButtonRect_;
        text = Tr(metrics_.micMuted ? "capsule.tip.mic_muted" : "capsule.tip.mic_on");
    } else if (!IsRectEmpty(&cameraButtonRect_) && PtInRect(&cameraButtonRect_, point)) {
        logicalAnchor = cameraButtonRect_;
        if (!metrics_.cameraAccessAllowed) {
            text = Tr("capsule.tip.cam_blocked");
        } else if (metrics_.cameraInUse) {
            const std::wstring appPart = metrics_.cameraActiveApp.empty() ? L"" : (L" · " + metrics_.cameraActiveApp);
            text = TrFmt("capsule.tip.cam_active", {{"app", appPart}});
        } else {
            text = Tr("capsule.tip.cam_idle");
        }
    } else if (!IsRectEmpty(&quickActionRects_[0]) && PtInRect(&quickActionRects_[0], point)) {
        logicalAnchor = quickActionRects_[0];
        text = CapsuleActionDisplayLabel(settings_.quickActions[0]);
    } else if (!IsRectEmpty(&quickActionRects_[1]) && PtInRect(&quickActionRects_[1], point)) {
        logicalAnchor = quickActionRects_[1];
        text = CapsuleActionDisplayLabel(settings_.quickActions[1]);
    } else if (!IsRectEmpty(&mediaButtonRect_) && PtInRect(&mediaButtonRect_, point)) {
        logicalAnchor = mediaButtonRect_;
        if (metrics_.mediaPlaying || metrics_.mediaHasSession) {
            std::wstring track = metrics_.mediaTitle;
            if (!metrics_.mediaArtist.empty()) {
                if (!track.empty()) track += L" — ";
                track += metrics_.mediaArtist;
            }
            if (track.empty()) track = Tr(metrics_.mediaPlaying ? "capsule.tip.now_playing" : "capsule.tip.music_paused");
            text = track + Tr(metrics_.mediaPlaying ? "capsule.tip.media_playing_hint" : "capsule.tip.media_paused_hint");
        } else {
            text = Tr("capsule.tip.media_idle");
        }
    } else {
        for (const auto& area : hitAreas_) {
            if (PtInRect(&area.rect, point)) {
                logicalAnchor = area.rect;
                text = area.label;
                break;
            }
        }
    }

    if (text.empty()) {
        tooltip_.Hide();
        return;
    }

    // Always anchor tooltip vertically to the top edge of the full capsule pill so hovering bottom-row
    // sensors never places the tooltip on top of the upper row of numbers.
    RECT screenAnchor = logicalAnchor;
    screenAnchor.top = pillRect_.top;
    screenAnchor.bottom = pillRect_.bottom;
    POINT tl{screenAnchor.left, screenAnchor.top};
    POINT br{screenAnchor.right, screenAnchor.bottom};
    ClientToScreen(hwnd_, &tl);
    ClientToScreen(hwnd_, &br);
    screenAnchor = RECT{tl.x, tl.y, br.x, br.y};
    tooltip_.Track(screenAnchor, text, dpi_, true, 520);
}

bool CapsuleWindow::DrawCapsule(int w, int h) {
    if (!softCanvas_.BeginDraw(w, h)) return false;
    frameTime_ = GetTickCount64();
    ++frame_;
    const bool allowNumFade = appearance_.animate && appearance_.animateNumbers && systemMotion_;
    auto drawFadeNumber = [&](const std::wstring& key, const std::wstring& text, int numericVal,
                              D2D1_RECT_F rect, D2D1_COLOR_F col, float fontSize, DWRITE_FONT_WEIGHT wt,
                              bool animate = true) {
        auto& tr = textTransitions_[key];
        tr.Set(text, numericVal, frameTime_, design::Motion::kNumberFadeMs, allowNumFade && animate);
        tr.frame = frame_;
        softCanvas_.DrawCrossfadeText(
            tr.prevText.c_str(), tr.currText.c_str(),
            tr.Progress(frameTime_, false), rect, col, fontSize, wt, DWRITE_TEXT_ALIGNMENT_LEADING);
    };
    // Outside the pill stays fully transparent, so clicks there reach the taskbar.
    softCanvas_.SetFontFamily(settings_.customFont ? settings_.fontFamily : appearance_.fontFamily);
    softCanvas_.Clear(D2DColor(0, 0, 0, 0));
    hitAreas_.clear();
    pillRect_ = {};
    micButtonRect_ = {};
    cameraButtonRect_ = {};
    mediaButtonRect_ = {};
    quickActionRects_ = {};
    const bool dark = dark_;
    const float hf = static_cast<float>(h), wf = static_cast<float>(w);
    auto px = [this](float dip) { return dip * dpi_ / 96.0f; };
    const auto primary = highContrast_ ? D2DFromColorRef(GetSysColor(COLOR_WINDOWTEXT)) :
        dark ? D2DColor(245, 247, 252) : D2DColor(24, 28, 38);
    const auto secondary = highContrast_ ? primary : dark ? D2DColor(188, 194, 208) : D2DColor(78, 86, 102);
    const auto good = highContrast_ ? primary : dark ? D2DColor(78, 226, 138) : D2DColor(22, 148, 78);
    const auto warning = highContrast_ ? primary : dark ? D2DColor(255, 204, 110) : D2DColor(150, 86, 0);
    const auto danger = highContrast_ ? primary : dark ? D2DColor(255, 140, 140) : D2DColor(186, 28, 48);
    const auto percent = [](int v) { return v < 0 ? std::wstring(L"—") : std::to_wstring(v) + L"%"; };

    // Stage 8 Pass 3.5c: independent capsule text scale + compact per-row column pitches:
    // Row 1 (devices) owns a fixed "100%" column so values never jitter when growing to 100%;
    // Row 2 (sensors) sizes for 2 digits ("88") with per-cell expansion on 100 / 40°, plus optical
    // narrow-icon width for the vertical thermometer so CPU / RAM / GPU gaps match evenly.
    const float capScale = CapsuleTextScaleFactor(settings_.textScale);
    const float iconScale = std::clamp(capScale, 0.92f, 1.08f);
    const float font = px(12.0f * capScale), quotaFont = px(12.0f * capScale);
    const float iconW = std::round(px(14.0f * iconScale));
    const float iconGap = std::round(px(2.5f * iconScale));
    const float pairGap = std::round(px(5.5f * iconScale));
    const float padX = std::round(px(6.0f));
    const float pctW = std::ceil(softCanvas_.MeasureText(L"100%", font, DWRITE_FONT_WEIGHT_SEMI_BOLD, true));
    const float sysTwoDigitW = std::ceil(softCanvas_.MeasureText(L"88", font, DWRITE_FONT_WEIGHT_MEDIUM, true));
    const float devCol = iconW + iconGap + pctW;
    const float statusW = std::round(px(15.0f * iconScale));

    struct Metric { const wchar_t* id; std::wstring name; int value; std::wstring text; };
    std::vector<Metric> metrics;
    if (settings_.cpu) metrics.push_back({L"cpu", Tr("capsule.metric.cpu"), metrics_.cpuPercent, metrics_.cpuPercent < 0 ? L"—" : std::to_wstring(metrics_.cpuPercent)});
    if (settings_.cpuTemp && metrics_.cpuTempC > 0) {
        metrics.push_back({L"cputemp",
                           metrics_.cpuTempIsAcpi ? Tr("sensor.cpu_temp.acpi_platform") : Tr("capsule.metric.cpu_temp"),
                           metrics_.cpuTempC,
                           std::to_wstring(metrics_.cpuTempC) + L"°"});
    }
    if (settings_.ram) metrics.push_back({L"ram", Tr("capsule.metric.ram"), metrics_.ramPercent, std::to_wstring(metrics_.ramPercent)});
    if (settings_.vram) metrics.push_back({L"vram", Tr("capsule.metric.vram"), metrics_.vramPercent, metrics_.vramPercent < 0 ? L"—" : std::to_wstring(metrics_.vramPercent)});
    if (settings_.gpuTemp) metrics.push_back({L"gpu", Tr("capsule.metric.gpu_temp"), metrics_.gpuTempC, metrics_.gpuTempC > 0 ? std::to_wstring(metrics_.gpuTempC) + L"°" : L"—"});
    const int maxDevices = density_ == CapsuleDensity::Full ? 4 : density_ == CapsuleDensity::Compact ? 3 : 2;
    int devices = std::min({settings_.batteryCount, static_cast<int>(metrics_.batteries.size()), maxDevices});

    auto metricIconAdvance = [&](const wchar_t* id) -> float {
        // Vertical thermometer bulb is optically narrower than square CPU/RAM icons; trim empty side padding.
        return (wcscmp(id, L"gpu") == 0 || wcscmp(id, L"cputemp") == 0) ? std::round(iconW * 0.78f) : iconW;
    };
    std::vector<float> devCellW(static_cast<size_t>(devices), devCol);
    std::vector<float> sysCellW(metrics.size(), 0.f);
    for (size_t i = 0; i < metrics.size(); ++i) {
        const float effIconW = metricIconAdvance(metrics[i].id);
        const float textW = std::max(sysTwoDigitW, std::ceil(softCanvas_.MeasureText(metrics[i].text.c_str(), font, DWRITE_FONT_WEIGHT_MEDIUM, true)));
        sysCellW[i] = effIconW + iconGap + textW;
    }

    const bool hasMicBtn = settings_.micToggleButton && metrics_.hasMic;
    const bool camVisibleByMode =
        settings_.cameraMode == CapsuleCameraMode::Always ||
        (settings_.cameraMode == CapsuleCameraMode::WhenActiveOrBlocked &&
         (metrics_.cameraInUse || !metrics_.cameraAccessAllowed));
    const bool hasCamBtn = metrics_.hasCamera && camVisibleByMode;
    std::vector<int> activeQuickSlots;
    for (int i = 0; i < 2; ++i) {
        if (settings_.quickActions[static_cast<size_t>(i)].kind != CapsuleActionKind::None &&
            metrics_.quickActionAvailable[static_cast<size_t>(i)]) {
            activeQuickSlots.push_back(i);
        }
    }
    const int dockBtnCount = (hasMicBtn ? 1 : 0) + (hasCamBtn ? 1 : 0) + static_cast<int>(activeQuickSlots.size());
    const bool hasAnyDock = dockBtnCount > 0;

    // All dock buttons share one full-height horizontal row for comfortable clicking.
    const float dockBtnW = std::round(px(25.5f));
    const float dockGap = std::round(px(2.5f));
    const float dockSepGap = std::round(px(7.5f));
    const float dockColsW = hasAnyDock ? (dockBtnCount * dockBtnW + (dockBtnCount - 1) * dockGap) : 0.f;
    const float dockReserve = hasAnyDock ? (dockColsW + dockSepGap) : 0.f;

    // Dedicated right-side media button (1A): fixed width so capsule never jumps when music starts/stops.
    // Only shown when at least 70 DIP remain for data cells so devices always keep priority on tight slots.
    const bool hasMediaBtn = settings_.player &&
        (wf - dockReserve - px(10.0f) >= dockBtnW + dockSepGap + px(70.0f));
    const float mediaReserve = hasMediaBtn ? (dockBtnW + dockSepGap) : 0.f;

    // Live timer micro-pill (hybrid 1+2): placed between AI and equalizer with NO vertical fence lines.
    // Occupies 0 px when neither Focus nor KeepAwake is active/visible in the capsule.
    const bool showFocusTimer = metrics_.focusVisible && !metrics_.focusText.empty();
    const bool showAwakeTimer = metrics_.keepAwakeVisible && !metrics_.keepAwakeText.empty();
    const bool hasTimerZone = showFocusTimer || showAwakeTimer;
    const float timerFont = std::max(px(9.2f), font * 0.88f);
    const float timerGapLeft = std::round(px(7.5f * iconScale));
    const float timerGapRight = hasMediaBtn ? std::round(px(4.5f)) : 0.f;
    const float timerPillPadX = std::round(px(7.0f * iconScale));
    const float timerClockMinW = std::ceil(softCanvas_.MeasureText(L"88:88", timerFont, DWRITE_FONT_WEIGHT_MEDIUM, true));
    const float timerIconW = std::round(px(10.5f * iconScale));
    const float timerIconGap = std::round(px(3.0f * iconScale));
    float focusInnerW = 0.f;
    if (showFocusTimer) {
        float tw = std::ceil(softCanvas_.MeasureText(metrics_.focusText.c_str(), timerFont, DWRITE_FONT_WEIGHT_MEDIUM, true));
        if (metrics_.focusText.find(L':') != std::wstring::npos) tw = std::max(tw, timerClockMinW);
        focusInnerW = tw;
    }
    float awakeInnerW = 0.f;
    if (showAwakeTimer) {
        float tw = std::ceil(softCanvas_.MeasureText(metrics_.keepAwakeText.c_str(), timerFont, DWRITE_FONT_WEIGHT_MEDIUM, true));
        if (metrics_.keepAwakeText.find(L':') != std::wstring::npos) tw = std::max(tw, timerClockMinW);
        awakeInnerW = timerIconW + timerIconGap + tw;
    }
    float timerZoneW = 0.f;
    if (showFocusTimer && showAwakeTimer) {
        timerZoneW = settings_.singleRow
            ? (focusInnerW + timerPillPadX * 2.f + px(4.f) + awakeInnerW + timerPillPadX * 2.f)
            : (std::max(focusInnerW, awakeInnerW) + timerPillPadX * 2.f);
    } else if (showFocusTimer) {
        timerZoneW = focusInnerW + timerPillPadX * 2.f;
    } else if (showAwakeTimer) {
        timerZoneW = awakeInnerW + timerPillPadX * 2.f;
    }
    const bool fitTimerZone = hasTimerZone &&
        (wf - dockReserve - mediaReserve - px(10.0f) >= timerZoneW + timerGapLeft + px(48.0f));
    // When fitTimerZone is active we omit the divider before the equalizer so there is no picket fence.
    const float effectiveMediaReserve = hasMediaBtn ? (fitTimerZone ? (dockBtnW + timerGapRight) : mediaReserve) : 0.f;
    const float timerReserve = fitTimerZone ? (timerZoneW + timerGapLeft) : 0.f;

    struct Status { icons::IconId iconId; PanelSection section; std::wstring label; D2D1_COLOR_F color; };
    std::vector<Status> statuses;
    if (settings_.mic && !hasMicBtn && metrics_.hasMic && metrics_.micMuted) statuses.push_back({icons::IconId::MicOff, PanelSection::Audio, Tr("capsule.status.mic_muted"), danger});
    if (settings_.player && !hasMediaBtn && metrics_.mediaPlaying) statuses.push_back({icons::IconId::Music, PanelSection::Media, Tr("capsule.status.now_playing"), secondary});

    // Resolve AI items for capsule (prefer aiItems; fall back to legacy aiQuota for test compatibility).
    std::vector<CapsuleAiItem> aiItems;
    if (showAi_) {
        if (!metrics_.aiItems.empty()) {
            aiItems = metrics_.aiItems;
        } else if (metrics_.aiQuota.visible) {
            CapsuleAiItem fallback;
            fallback.providerId = metrics_.aiQuota.providerId;
            if (fallback.providerId.empty()) {
                if (metrics_.aiQuota.shortLabel == L"Codex") fallback.providerId = "codex";
                else if (metrics_.aiQuota.shortLabel == L"Gemini") fallback.providerId = "antigravity";
                else if (metrics_.aiQuota.shortLabel == L"OpenCode") fallback.providerId = "opencode";
            }
            fallback.label = metrics_.aiQuota.shortLabel;
            fallback.primaryPercent = metrics_.aiQuota.remainingPercent;
            fallback.primaryWindowLabel = metrics_.aiWindowLabel;
            fallback.status = metrics_.aiQuota.status;
            fallback.stale = metrics_.aiQuota.stale;
            fallback.isWarning = metrics_.aiQuota.isWarning;
            fallback.isCritical = metrics_.aiQuota.isCritical;
            fallback.targetId = metrics_.aiProviderTarget;
            aiItems.push_back(std::move(fallback));
        }
    }

    // Optically match full-bleed AI emblems (Codex/Gemini) to padded Phosphor/Lucide device/sensor icons (~15% smaller).
    const float aiIconDrawSz = px(11.8f * iconScale);
    const float aiIconW = std::round(px(12.2f * iconScale));
    const float aiIconGap = std::round(px(3.0f * iconScale));
    struct MeasuredAi {
        CapsuleAiItem item;
        std::wstring amountText;
        float textW = 0.f;
        float totalW = 0.f;
    };
    std::vector<MeasuredAi> measuredAi;
    for (const auto& item : aiItems) {
        MeasuredAi m;
        m.item = item;
        if (item.primaryPercent < 0) {
            m.amountText = (item.status == AiQuotaStatus::AuthRequired || item.status == AiQuotaStatus::RateLimited)
                ? L"!" : L"—";
        } else if (item.secondaryPercent >= 0) {
            m.amountText = (item.stale ? L"~" : L"") + std::to_wstring(item.primaryPercent) + L"/" +
                std::to_wstring(item.secondaryPercent) + L"%";
        } else {
            m.amountText = (item.stale ? L"~" : L"") + std::to_wstring(item.primaryPercent) + L"%";
        }
        m.textW = std::ceil(softCanvas_.MeasureText(m.amountText.c_str(), quotaFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, true));
        m.totalW = aiIconW + aiIconGap + m.textW;
        measuredAi.push_back(std::move(m));
    }

    auto aiBlockWidth = [&](int count) -> float {
        if (count <= 0) return 0.f;
        float wSum = 0.f;
        for (int i = 0; i < count; ++i) {
            if (i > 0) wSum += pairGap;
            wSum += measuredAi[static_cast<size_t>(i)].totalW;
        }
        return wSum;
    };

    const float padLeft = hasAnyDock ? std::round(px(5.0f)) : padX;
    const float padRight = hasMediaBtn ? std::round(px(5.0f)) : padX;
    const float maxContent = std::max(0.f, wf - padLeft - padRight - dockReserve - timerReserve - effectiveMediaReserve);
    // Quiet vertical divider space before AI quotas (3A): separates Devices/PC cleanly from AI limits.
    const float aiGap = std::round(px(11.0f * iconScale));

    auto sumCells = [&](const std::vector<float>& widths, int count) -> float {
        float wSum = 0.f;
        for (int i = 0; i < count && i < static_cast<int>(widths.size()); ++i) {
            if (i > 0) wSum += pairGap;
            wSum += widths[static_cast<size_t>(i)];
        }
        return wSum;
    };
    auto devRowWidth = [&](int dCount, int stat, float extraAiW) -> float {
        float width = sumCells(devCellW, dCount);
        if (stat) width += (dCount ? pairGap : 0.f) + stat * statusW;
        if (extraAiW > 0.f) width += (dCount || stat ? aiGap : 0.f) + extraAiW;
        return width;
    };
    auto sysRowWidth = [&](int mCount, float extraAiW) -> float {
        float width = sumCells(sysCellW, mCount);
        if (extraAiW > 0.f) width += (mCount ? aiGap : 0.f) + extraAiW;
        return width;
    };
    int shownMetrics = static_cast<int>(metrics.size());
    int shownStatus = static_cast<int>(statuses.size());
    int shownAi = static_cast<int>(measuredAi.size());
    bool aiStackedColumn = false;
    bool aiSingleOnTop = false;
    float contentW = 0.f;
    if (settings_.singleRow) {
        // Priority when space runs out: quota, then metrics, then statuses, devices last.
        auto total = [&] {
            float width = sumCells(devCellW, devices);
            const float mW = sumCells(sysCellW, shownMetrics);
            if (mW > 0.f) width += (devices ? pairGap : 0.f) + mW;
            if (shownStatus) width += ((devices || shownMetrics) ? pairGap : 0.f) + shownStatus * statusW;
            const float aW = aiBlockWidth(shownAi);
            if (aW > 0.f) width += ((devices || shownMetrics || shownStatus) ? aiGap : 0.f) + aW;
            return width;
        };
        while (total() > maxContent && (shownAi || shownMetrics || shownStatus || devices)) {
            if (shownAi) --shownAi; else if (shownMetrics) --shownMetrics; else if (shownStatus) --shownStatus; else --devices;
        }
        contentW = total();
    } else {
        // Decide whether AI quotas stack as a compact 2-row right column or sit in one row at the bottom.
        if (shownAi >= 2) {
            if (settings_.aiLayout == CapsuleAiLayout::RightColumn) {
                aiStackedColumn = true;
            } else if (settings_.aiLayout == CapsuleAiLayout::AutoBalance) {
                const float colAiW = std::max(measuredAi[0].totalW, measuredAi[1].totalW);
                // Simulate both layouts inside maxContent: prefer fitting more items, then narrower width.
                int bd = devices, bst = shownStatus, bm = shownMetrics, ba = shownAi;
                while (devRowWidth(bd, bst, 0.f) > maxContent && (bst || bd)) { if (bst) --bst; else --bd; }
                while (sysRowWidth(bm, aiBlockWidth(ba)) > maxContent && (ba || bm)) {
                    if (bm > 1 || ba == 0) --bm; else --ba;
                }
                const int bTotal = bd + bst + bm + ba;
                const float bW = std::max(devRowWidth(bd, bst, 0.f), sysRowWidth(bm, aiBlockWidth(ba)));

                int sd = devices, sst = shownStatus, sm = shownMetrics;
                const int sa = 2;
                while (devRowWidth(sd, sst, colAiW) > maxContent && (sst || sd)) { if (sst) --sst; else --sd; }
                while (sysRowWidth(sm, colAiW) > maxContent && sm > 0) --sm;
                const bool sFits = devRowWidth(sd, sst, colAiW) <= maxContent && sysRowWidth(sm, colAiW) <= maxContent &&
                                   (devices == 0 || sd > 0 || bd == 0);
                const int sTotal = sFits ? (sd + sst + sm + sa) : -1;
                const float sW = std::max(devRowWidth(sd, sst, colAiW), sysRowWidth(sm, colAiW));

                if (sTotal > bTotal) {
                    aiStackedColumn = true;
                } else if (sTotal == bTotal && sTotal > 0) {
                    aiStackedColumn = (sW <= bW + px(8));
                }
            }
        } else if (shownAi == 1 && settings_.aiLayout == CapsuleAiLayout::AutoBalance) {
            const float wTop = std::max(devRowWidth(devices, shownStatus, measuredAi[0].totalW),
                                        sysRowWidth(shownMetrics, 0.f));
            const float wBot = std::max(devRowWidth(devices, shownStatus, 0.f),
                                        sysRowWidth(shownMetrics, measuredAi[0].totalW));
            aiSingleOnTop = (wTop < wBot) && (wTop <= maxContent);
        }

        if (aiStackedColumn) {
            if (shownAi > 2) shownAi = 2;
            const int origDevices = devices;
            const int origStatus = shownStatus;
            const int origMetrics = shownMetrics;
            const float colAiW = std::max(measuredAi[0].totalW, measuredAi[1].totalW);
            while (devRowWidth(devices, shownStatus, colAiW) > maxContent && (shownStatus || devices)) {
                if (shownStatus) --shownStatus; else --devices;
            }
            while (sysRowWidth(shownMetrics, colAiW) > maxContent && shownMetrics > 0) {
                --shownMetrics;
            }
            // If even with 0 cells on a row the column overflows, restore row counts and fall back to a single AI item.
            if (devRowWidth(devices, shownStatus, colAiW) > maxContent ||
                sysRowWidth(shownMetrics, colAiW) > maxContent) {
                aiStackedColumn = false;
                devices = origDevices;
                shownStatus = origStatus;
                shownMetrics = origMetrics;
                shownAi = 1;
                while (devRowWidth(devices, shownStatus, 0.f) > maxContent && (shownStatus || devices)) {
                    if (shownStatus) --shownStatus; else --devices;
                }
                while (sysRowWidth(shownMetrics, aiBlockWidth(shownAi)) > maxContent && (shownAi || shownMetrics)) {
                    if (shownMetrics > 1 || shownAi == 0) --shownMetrics; else --shownAi;
                }
                contentW = std::max(devRowWidth(devices, shownStatus, 0.f),
                                    sysRowWidth(shownMetrics, aiBlockWidth(shownAi)));
            } else {
                contentW = std::max(devRowWidth(devices, shownStatus, colAiW),
                                    sysRowWidth(shownMetrics, colAiW));
            }
        } else if (aiSingleOnTop && shownAi == 1) {
            const float aiW = measuredAi[0].totalW;
            while (devRowWidth(devices, shownStatus, aiW) > maxContent && (shownStatus || devices)) {
                if (shownStatus) --shownStatus; else --devices;
            }
            while (sysRowWidth(shownMetrics, 0.f) > maxContent && shownMetrics > 0) {
                --shownMetrics;
            }
            contentW = std::max(devRowWidth(devices, shownStatus, aiW), sysRowWidth(shownMetrics, 0.f));
        } else {
            while (devRowWidth(devices, shownStatus, 0.f) > maxContent && (shownStatus || devices)) {
                if (shownStatus) --shownStatus; else --devices;
            }
            while (sysRowWidth(shownMetrics, aiBlockWidth(shownAi)) > maxContent && (shownAi || shownMetrics)) {
                if (shownMetrics > 1 || shownAi == 0) --shownMetrics;
                else --shownAi;
            }
            contentW = std::max(devRowWidth(devices, shownStatus, 0.f),
                                sysRowWidth(shownMetrics, aiBlockWidth(shownAi)));
        }
    }
    if (contentW <= 0.f) contentW = std::round(px(40));
    const int pillWi = std::clamp(static_cast<int>(std::ceil(std::min(wf, contentW + dockReserve + timerReserve + effectiveMediaReserve + padLeft + padRight))), 1, w);
    const float pillW = static_cast<float>(pillWi);
    // Always draw from x = 0 so the OS HWND width matches exact pillWi in EVERY mode (Glass, Transparent, Acrylic)
    // with zero left overhang and zero DWM corner/shadow tail on the taskbar.
    const float pillX = 0.f;
    pillRect_ = {0, 0, pillWi, h};

    const bool oppositeTaskbar = (appearance_.capsuleTintPercent < 0) && (dark != IsSystemDarkMode());
    const int capTintPct = appearance_.capsuleTintPercent >= 0
        ? appearance_.capsuleTintPercent
        : (oppositeTaskbar ? 76 : (appearance_.tintPercent >= 0 ? appearance_.tintPercent : 34));
    const float capFrac = std::clamp(capTintPct, 0, 100) / 100.0f;

    if (highContrast_) {
        softCanvas_.FillRoundedRect(pillX, 0, pillW, hf, px(10), D2DFromColorRef(GetSysColor(COLOR_WINDOW)), primary);
    } else if (appearance_.capsuleStyle == CapsuleStyle::Acrylic) {
        // Live WCA acrylic blurs behind the exact pillWi HWND; keep a calm steady rim with no whole-capsule hover glare.
        softCanvas_.FillRoundedRect(pillX, 0.f, pillW, hf, px(8),
            dark ? D2DColor(255, 255, 255, .016f) : D2DColor(255, 255, 255, .14f),
            dark ? D2DColor(255, 255, 255, .075f) : D2DColor(15, 23, 42, .13f), 1.0f);
    } else if (appearance_.capsuleStyle != CapsuleStyle::Transparent) {
        // Layered smoked/frosted-glass pill: steady surface across hover (only individual buttons highlight on hover).
        const float topA = dark
            ? std::clamp(0.30f + capFrac * 0.68f, 0.30f, 0.98f)
            : std::clamp(0.72f + capFrac * 0.27f, 0.72f, 0.99f);
        const float botA = dark
            ? std::clamp(0.26f + capFrac * 0.72f, 0.26f, 0.98f)
            : std::clamp(0.66f + capFrac * 0.33f, 0.66f, 0.99f);
        softCanvas_.FillGlassPanel(pillX + .5f, .5f, pillW - 1, hf - 1, px(10),
            dark ? D2DColor(18, 22, 32, topA) : D2DColor(248, 250, 255, topA),
            dark ? D2DColor(11, 14, 22, botA) : D2DColor(233, 239, 249, botA),
            dark ? D2DColor(255, 255, 255, .065f) : D2DColor(255, 255, 255, .65f),
            dark ? D2DColor(255, 255, 255, .075f) : D2DColor(15, 23, 42, .13f));
    } else {
        // Transparent style: keep an invisible non-zero alpha floor across the whole pill
        // so layered hit-testing never treats it as empty space, with no whole-capsule hover box.
        softCanvas_.FillRoundedRect(pillX - .5f, -.5f, pillW + 1.f, hf + 1.f, px(6),
            dark ? D2DColor(255, 255, 255, 2.f / 255.f) : D2DColor(15, 23, 42, 2.f / 255.f));
    }

    const float rowH = settings_.singleRow ? hf : hf * .5f;
    const float row2 = settings_.singleRow ? 0.f : rowH;
    // Two-row content sits a pixel closer to the centre line so the rows read as one block.
    const float nudge = settings_.singleRow ? 0.f : px(1);
    auto addArea = [&](float left, float top, float width, const PanelTarget& target, const std::wstring& label) {
        const LONG hitTop = settings_.singleRow ? 0 : (top < rowH * 0.5f ? 0 : static_cast<LONG>(std::lround(rowH)));
        const LONG hitBot = settings_.singleRow ? static_cast<LONG>(std::lround(hf))
            : (top < rowH * 0.5f ? static_cast<LONG>(std::lround(rowH)) : static_cast<LONG>(std::lround(hf)));
        hitAreas_.push_back({{static_cast<LONG>(std::lround(left - pairGap * .5f)), hitTop,
            static_cast<LONG>(std::lround(left + width + pairGap * .5f)), hitBot}, target, label});
    };
    const auto pack = settings_.iconPack;
    const bool preferFilled = (pack == CapsuleIconPack::Phosphor);
    auto deviceIcon = [&](DeviceCategory cat, float left, float top, D2D1_COLOR_F color) {
        softCanvas_.DrawVectorIcon(
            icons::IconForDeviceCategory(cat), pack,
            left + iconW * 0.5f, top + rowH * 0.5f, px(14.0f * iconScale), color, preferFilled);
    };
    auto systemIcon = [&](const std::wstring& id, float left, float top, float effIconW, D2D1_COLOR_F color) {
        softCanvas_.DrawVectorIcon(
            icons::IconForSystemMetric(id.c_str()), pack,
            left + effIconW * 0.5f, top + rowH * 0.5f, px(13.8f * iconScale), color, preferFilled);
    };
    auto micIcon = [&](float cx, float cy, bool muted, D2D1_COLOR_F color) {
        softCanvas_.DrawVectorIcon(
            muted ? icons::IconId::MicOff : icons::IconId::Mic, pack,
            cx, cy, px(15.6f), color, preferFilled);
    };
    auto drawCell = [&](float left, float top, float cellW, bool device, int index) {
        if (device) {
            const auto& d = metrics_.batteries[index];
            const auto color = d.isLow ? (d.percent <= 10 ? danger : warning) : primary;
            deviceIcon(d.category, left, top, d.isLow ? color : secondary);
            if (d.isCharging) softCanvas_.FillCircle(left + iconW - px(1), top + rowH * .5f - px(5.5f), px(1.6f), D2DFromColorRef(accent_));
            drawFadeNumber(L"bat/" + d.id, percent(d.percent), d.percent,
                D2D1::RectF(left + iconW + iconGap, top, left + cellW + px(2), top + rowH),
                color, font, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            addArea(left, top, cellW, {PanelSection::Devices, d.id}, (d.name.empty() ? Tr("common.device") : d.name) + L" · " +
                percent(d.percent) + (d.isCharging ? Tr("capsule.tip.charging_suffix") : L""));
        } else {
            const auto& m = metrics[index];
            const float effIconW = metricIconAdvance(m.id);
            // Temperature cells turn warm only when overheating (GPU >= 83 C, CPU >= 85 C).
            const bool isGpu = std::wstring(m.id) == L"gpu";
            const bool isCpuTemp = std::wstring(m.id) == L"cputemp";
            const bool isTemp = isGpu || isCpuTemp;
            const bool hot = isGpu ? (EvaluateGpuThermalLevel(m.value) != MetricLevel::Normal)
                           : isCpuTemp ? (!metrics_.cpuTempIsAcpi && EvaluateCpuThermalLevel(m.value) != MetricLevel::Normal)
                           : (m.value >= 90);
            systemIcon(m.id, left, top, effIconW, hot ? warning : secondary);
            // CPU / RAM / VRAM change on almost every sensor poll: a crossfade would redraw the whole capsule
            // a dozen times each time, all day long. They switch at once (owner's decision 2026-12-21).
            drawFadeNumber(std::wstring(L"sys/") + m.id, m.text, m.value,
                D2D1::RectF(left + effIconW + iconGap, top, left + cellW + px(2), top + rowH),
                hot ? warning : primary, font, DWRITE_FONT_WEIGHT_MEDIUM, isTemp);
            addArea(left, top, cellW, {PanelSection::System, isCpuTemp ? L"cpu" : m.id},
                    std::wstring(m.name) + L" · " + m.text + (isTemp ? (m.value > 0 ? L"C" : L"") : L"%"));
        }
    };
    auto drawStatus = [&](float left, float top, int index) {
        const auto& s = statuses[index];
        if (s.section == PanelSection::Media && appearance_.musicEqualizer && appearance_.animate && systemMotion_) {
            const float eqS = px(12.8f);
            const float phase = static_cast<float>(GetTickCount64() % 628318ULL) * 0.0045f;
            softCanvas_.DrawEqualizer(left + (statusW - eqS) * .5f, top + (rowH - eqS) * .5f, eqS, phase, D2DFromColorRef(accent_));
        } else {
            softCanvas_.DrawVectorIcon(s.iconId, pack, left + statusW * 0.5f, top + rowH * 0.5f, px(13.5f), s.color, preferFilled);
        }
        addArea(left, top, statusW, {s.section, L""}, s.label);
    };
    auto drawSingleQuota = [&](int i, float cx, float top) {
        const bool origAiColor = (settings_.aiIconStyle == CapsuleAiIconStyle::OriginalColor) && !highContrast_;
        const bool aiFilled = (pack != CapsuleIconPack::Minimal);
        const auto& m = measuredAi[static_cast<size_t>(i)];
        const auto& item = m.item;
        const auto valColor = item.isCritical ? danger : item.isWarning ? warning : primary;
        const auto iconColor = item.isCritical ? danger : item.isWarning ? warning : secondary;
        softCanvas_.DrawAiProviderIcon(
            item.providerId.c_str(),
            cx + aiIconW * 0.5f,
            top + rowH * 0.5f,
            aiIconDrawSz,
            iconColor,
            origAiColor,
            aiFilled,
            dark);
        drawFadeNumber(L"ai/" + std::wstring(item.providerId.begin(), item.providerId.end()), m.amountText, item.primaryPercent,
            D2D1::RectF(cx + aiIconW + aiIconGap, top, cx + m.totalW + px(1), top + rowH),
            valColor, quotaFont, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        std::wstring tip = (item.label.empty() ? L"AI" : item.label);
        if (item.primaryPercent >= 0) {
            if (!item.primaryWindowLabel.empty()) tip += L" · " + item.primaryWindowLabel;
            tip += L": " + std::to_wstring(item.primaryPercent) + L"%";
            if (item.secondaryPercent >= 0) {
                tip += L" · " + (item.secondaryWindowLabel.empty() ? Tr("unit.week_short") : item.secondaryWindowLabel) +
                    L": " + std::to_wstring(item.secondaryPercent) + L"%";
            }
            tip += Tr("capsule.tip.ai_remaining_suffix");
        } else {
            tip += L" · " + FormatQuotaStatus(item.status);
        }
        addArea(cx, top, m.totalW, {PanelSection::AiQuotas, item.targetId}, tip);
    };
    auto drawQuotas = [&](float right, float top) {
        const float totalW = aiBlockWidth(shownAi);
        float cx = right - totalW;
        for (int i = 0; i < shownAi; ++i) {
            drawSingleQuota(i, cx, top);
            cx += measuredAi[static_cast<size_t>(i)].totalW + pairGap;
        }
    };

    const auto sepColor = dark ? D2DColor(255, 255, 255, 0.09f) : D2DColor(18, 24, 40, 0.09f);
    auto paintDockBg = [&](const std::wstring& key, float bx, float by, float bw, float bh,
                           bool hot, bool down, bool alert, D2D1_COLOR_F alertCol, float alertBaseAlpha = 0.18f) {
        const float hAmt = AnimateState(key + L"/h", hot ? 1.0f : 0.0f, design::Motion::kHoverMs);
        const float pAmt = AnimateState(key + L"/p", down ? 1.0f : 0.0f, design::Motion::kPressMs);
        if (alert) {
            const float a = std::clamp(alertBaseAlpha + 0.09f * hAmt - 0.04f * pAmt, 0.08f, 0.34f);
            softCanvas_.FillRoundedRect(bx, by, bw, bh, px(6.5f),
                D2D1::ColorF(alertCol.r, alertCol.g, alertCol.b, a));
        } else if (hAmt > 0.01f || pAmt > 0.01f) {
            const float base = dark ? (0.115f * hAmt + 0.045f * pAmt) : (0.075f * hAmt + 0.040f * pAmt);
            softCanvas_.FillRoundedRect(bx, by, bw, bh, px(6.5f),
                dark ? D2DColor(255, 255, 255, base) : D2DColor(18, 24, 40, base));
        }
    };
    auto toRect = [](float bx, float by, float bw, float bh) -> RECT {
        return {
            static_cast<LONG>(std::lround(bx)),
            static_cast<LONG>(std::lround(by)),
            static_cast<LONG>(std::lround(bx + bw)),
            static_cast<LONG>(std::lround(by + bh))
        };
    };
    const float btnH = std::min(hf - px(4), px(32));
    const float btnY = (hf - btnH) * 0.5f;

    float x0 = pillX + padLeft;
    if (hasAnyDock) {
        const bool filledIcons = (pack != CapsuleIconPack::Minimal);
        float curX = pillX + padLeft;

        if (hasMicBtn) {
            micButtonRect_ = toRect(curX, btnY, dockBtnW, btnH);
            const bool hot = hoveredControl_ == 1;
            const bool down = pressed_ && pressedControl_ == 1;
            paintDockBg(L"dock/mic", curX, btnY, dockBtnW, btnH, hot, down, metrics_.micMuted, danger);
            micIcon(curX + dockBtnW * 0.5f, btnY + btnH * 0.5f, metrics_.micMuted,
                    metrics_.micMuted ? danger : (hot ? primary : secondary));
            if (!metrics_.micMuted) {
                softCanvas_.FillCircle(curX + dockBtnW - px(4.0f), btnY + px(4.0f), px(2.0f), good);
            }
            curX += dockBtnW + dockGap;
        }
        if (hasCamBtn) {
            cameraButtonRect_ = toRect(curX, btnY, dockBtnW, btnH);
            const bool hot = hoveredControl_ == 2;
            const bool down = pressed_ && pressedControl_ == 2;
            const bool blocked = !metrics_.cameraAccessAllowed;
            paintDockBg(L"dock/cam", curX, btnY, dockBtnW, btnH, hot, down, blocked, danger);
            const auto col = blocked ? danger : (metrics_.cameraInUse ? good : (hot ? primary : secondary));
            softCanvas_.DrawVectorIcon(
                blocked ? icons::IconId::CameraOff : icons::IconId::Camera, pack,
                curX + dockBtnW * 0.5f, btnY + btnH * 0.5f, px(15.6f), col, filledIcons);
            if (!blocked && metrics_.cameraInUse) {
                softCanvas_.FillCircle(curX + dockBtnW - px(4.0f), btnY + px(4.0f), px(2.0f), good);
            }
            curX += dockBtnW + dockGap;
        }
        for (int slotIdx : activeQuickSlots) {
            quickActionRects_[static_cast<size_t>(slotIdx)] = toRect(curX, btnY, dockBtnW, btnH);
            const bool hot = hoveredControl_ == (3 + slotIdx);
            const bool down = pressed_ && pressedControl_ == (3 + slotIdx);
            paintDockBg(L"dock/qa" + std::to_wstring(slotIdx), curX, btnY, dockBtnW, btnH, hot, down, false, D2DFromColorRef(accent_));
            const auto& slot = settings_.quickActions[static_cast<size_t>(slotIdx)];
            const auto col = hot ? primary : secondary;
            const float icx = curX + dockBtnW * 0.5f;
            const float icy = btnY + btnH * 0.5f;
            if (slot.kind == CapsuleActionKind::Handy) {
                if (pack == CapsuleIconPack::Fluent) {
                    softCanvas_.DrawHandyIcon(icx, icy, px(15.2f), col);
                } else {
                    softCanvas_.DrawVectorIcon(icons::IconId::AppDictation, pack, icx, icy, px(15.6f), col, false);
                }
            } else if (!softCanvas_.DrawExeIcon(slot.command, icx, icy, px(15.6f))) {
                softCanvas_.DrawVectorIcon(icons::IconId::PowerMax, pack, icx, icy, px(15.0f), col, filledIcons);
            }
            curX += dockBtnW + dockGap;
        }
        curX -= dockGap;

        const float sepX = curX + px(4.0f);
        softCanvas_.DrawLine(sepX, px(8), sepX, hf - px(8), sepColor, 1.0f);
        x0 = curX + dockSepGap;
    }
    float x = x0;
    const float top1 = nudge, top2 = row2 - nudge;
    for (int i = 0; i < devices; ++i) {
        const float cw = devCellW[static_cast<size_t>(i)];
        drawCell(x, settings_.singleRow ? 0.f : top1, cw, true, i);
        x += cw + pairGap;
    }
    if (settings_.singleRow) {
        for (int i = 0; i < shownMetrics; ++i) {
            const float cw = sysCellW[static_cast<size_t>(i)];
            drawCell(x, 0.f, cw, false, i);
            x += cw + pairGap;
        }
        for (int i = 0; i < shownStatus; ++i) { drawStatus(x, 0.f, i); x += statusW; }
        if (shownAi > 0) {
            if (devices > 0 || shownMetrics > 0 || shownStatus > 0) {
                const float aiStart = x0 + contentW - aiBlockWidth(shownAi);
                const float aiSepX = std::round(aiStart - aiGap * 0.5f);
                softCanvas_.DrawLine(aiSepX, px(8), aiSepX, hf - px(8), sepColor, 1.0f);
            }
            drawQuotas(x0 + contentW, 0.f);
        }
    } else {
        for (int i = 0; i < shownStatus; ++i) { drawStatus(x, top1, i); x += statusW; }
        x = x0;
        for (int i = 0; i < shownMetrics; ++i) {
            const float cw = sysCellW[static_cast<size_t>(i)];
            drawCell(x, top2, cw, false, i);
            x += cw + pairGap;
        }
        if (shownAi > 0) {
            if (aiStackedColumn && shownAi >= 2) {
                // Align both providers cleanly into a single right column across row 1 and row 2,
                // separated from Devices/PC by a quiet vertical hairline (3A).
                const float colW = std::max(measuredAi[0].totalW, measuredAi[1].totalW);
                const float colX = x0 + contentW - colW;
                if (devices > 0 || shownMetrics > 0 || shownStatus > 0) {
                    const float aiSepX = std::round(colX - aiGap * 0.5f);
                    softCanvas_.DrawLine(aiSepX, px(8), aiSepX, hf - px(8), sepColor, 1.0f);
                }
                drawSingleQuota(0, colX, top1);
                drawSingleQuota(1, colX, top2);
            } else if (aiSingleOnTop && shownAi == 1) {
                const float aiX = x0 + contentW - measuredAi[0].totalW;
                if (devices > 0 || shownStatus > 0) {
                    const float aiSepX = std::round(aiX - aiGap * 0.5f);
                    softCanvas_.DrawLine(aiSepX, top1 + px(4), aiSepX, top1 + rowH - px(4), sepColor, 1.0f);
                }
                drawSingleQuota(0, aiX, top1);
            } else {
                const float aiX = x0 + contentW - aiBlockWidth(shownAi);
                if (shownMetrics > 0) {
                    const float aiSepX = std::round(aiX - aiGap * 0.5f);
                    softCanvas_.DrawLine(aiSepX, top2 + px(4), aiSepX, top2 + rowH - px(4), sepColor, 1.0f);
                }
                drawQuotas(x0 + contentW, top2);
            }
        }
    }

    // Live timer micro-pill immediately to the left of the equalizer (zero vertical fence lines).
    if (fitTimerZone) {
        const float timerX = pillX + pillW - padRight - effectiveMediaReserve - timerZoneW;
        const auto accCol = D2DFromColorRef(accent_);
        const auto goodCol = dark ? D2DColor(74, 222, 128) : D2DColor(22, 163, 74);
        const auto barTrack = dark ? D2DColor(255, 255, 255, 0.12f) : D2DColor(15, 23, 42, 0.11f);
        const float pillRad = px(7.5f);

        auto toneForFocus = [&]() -> D2D1_COLOR_F {
            if (metrics_.focusPaused) return D2D1::ColorF(secondary.r, secondary.g, secondary.b, 0.72f);
            return metrics_.focusIsBreak ? goodCol : accCol;
        };

        auto drawMicroPillBg = [&](float bx, float by, float bw, float bh, D2D1_COLOR_F tone, bool mutedTone) {
            const D2D1_COLOR_F fillCol = mutedTone
                ? (dark ? D2DColor(255, 255, 255, 0.065f) : D2DColor(15, 23, 42, 0.055f))
                : D2D1::ColorF(tone.r, tone.g, tone.b, dark ? 0.115f : 0.105f);
            const D2D1_COLOR_F borderCol = mutedTone
                ? (dark ? D2DColor(255, 255, 255, 0.11f) : D2DColor(15, 23, 42, 0.10f))
                : D2D1::ColorF(tone.r, tone.g, tone.b, dark ? 0.24f : 0.22f);
            softCanvas_.FillRoundedRect(bx, by, bw, bh, pillRad, fillCol, borderCol, 1.0f);
        };

        auto makeFocusTip = [&]() {
            const std::wstring phase = Tr(metrics_.focusIsBreak ? "capsule.tip.focus_break" : "capsule.tip.focus_work");
            std::wstring tip = TrFmt("capsule.tip.focus_remaining", {{"phase", phase}, {"time", metrics_.focusText}});
            if (metrics_.focusPaused) tip += Tr("capsule.tip.paused_suffix");
            tip += Tr("capsule.tip.click_manage");
            return tip;
        };

        auto makeAwakeTip = [&]() {
            std::wstring tip = Tr(metrics_.keepAwakeDisplay
                ? "capsule.tip.keep_awake_display"
                : "capsule.tip.keep_awake_system");
            if (metrics_.keepAwakeText != L"∞") tip += L" · " + metrics_.keepAwakeText;
            else tip += Tr("capsule.tip.no_timer_suffix");
            tip += Tr("capsule.tip.click_manage");
            return tip;
        };

        if (showFocusTimer && showAwakeTimer && !settings_.singleRow) {
            // Unified compact 2-row micro-pill: Focus + hairline progress on top, KeepAwake on bottom.
            const float by = px(3.5f);
            const float bh = std::max(px(28.f), hf - px(7.0f));
            const D2D1_COLOR_F focTone = toneForFocus();
            drawMicroPillBg(timerX, by, timerZoneW, bh, focTone, metrics_.focusPaused);

            const float midY = by + bh * 0.5f;
            softCanvas_.DrawTextBlock(
                metrics_.focusText.c_str(),
                D2D1::RectF(timerX + px(2.f), by + px(0.5f), timerX + timerZoneW - px(2.f), midY - px(1.5f)),
                metrics_.focusPaused ? secondary : primary,
                timerFont, DWRITE_FONT_WEIGHT_MEDIUM,
                DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, false, true);

            // Razor-thin progress thread separating top Focus from bottom KeepAwake.
            const float barPad = px(6.0f);
            const float barW = std::max(px(14.f), timerZoneW - barPad * 2.f);
            const float barH = std::max(1.5f, px(1.6f));
            softCanvas_.FillProgressBar(timerX + barPad, midY - barH * 0.5f, barW, barH,
                                        metrics_.focusProgress, barTrack, focTone);

            // Bottom row: compact KeepAwake icon + time centered inside pill.
            const icons::IconId ic = metrics_.keepAwakeDisplay ? icons::IconId::DisplayAwake : icons::IconId::KeepAwake;
            const float awStartX = timerX + (timerZoneW - awakeInnerW) * 0.5f;
            const float awRowTop = midY + px(1.0f);
            const float awRowH = (by + bh) - awRowTop - px(0.5f);
            softCanvas_.DrawVectorIcon(ic, pack,
                awStartX + timerIconW * 0.5f, awRowTop + awRowH * 0.5f, px(10.0f * iconScale), accCol, preferFilled);
            softCanvas_.DrawTextBlock(
                metrics_.keepAwakeText.c_str(),
                D2D1::RectF(awStartX + timerIconW + timerIconGap, awRowTop,
                            timerX + timerZoneW - px(2.f), awRowTop + awRowH),
                secondary, timerFont * 0.95f, DWRITE_FONT_WEIGHT_MEDIUM,
                DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, false, true);

            hitAreas_.push_back({
                {static_cast<LONG>(std::lround(timerX)), static_cast<LONG>(std::lround(0.f)),
                 static_cast<LONG>(std::lround(timerX + timerZoneW)), static_cast<LONG>(std::lround(midY))},
                {PanelSection::Focus, L""}, makeFocusTip()
            });
            hitAreas_.push_back({
                {static_cast<LONG>(std::lround(timerX)), static_cast<LONG>(std::lround(midY)),
                 static_cast<LONG>(std::lround(timerX + timerZoneW)), static_cast<LONG>(std::lround(hf))},
                {PanelSection::KeepAwake, L""}, makeAwakeTip()
            });
        } else {
            auto drawFocusPill = [&](float pxLeft, float pw) {
                const float bh = std::min(hf - px(8.0f), px(27.0f * iconScale));
                const float by = std::round((hf - bh) * 0.5f);
                const D2D1_COLOR_F focTone = toneForFocus();
                drawMicroPillBg(pxLeft, by, pw, bh, focTone, metrics_.focusPaused);

                const float barH = std::max(1.8f, px(2.0f));
                const float barPad = px(6.5f);
                const float barY = by + bh - barH - px(3.0f);
                softCanvas_.DrawTextBlock(
                    metrics_.focusText.c_str(),
                    D2D1::RectF(pxLeft + px(2.f), by + px(1.0f), pxLeft + pw - px(2.f), barY - px(0.5f)),
                    metrics_.focusPaused ? secondary : primary,
                    timerFont, DWRITE_FONT_WEIGHT_MEDIUM,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, false, true);

                softCanvas_.FillProgressBar(pxLeft + barPad, barY, std::max(px(14.f), pw - barPad * 2.f), barH,
                                            metrics_.focusProgress, barTrack, focTone);

                hitAreas_.push_back({
                    {static_cast<LONG>(std::lround(pxLeft)), 0,
                     static_cast<LONG>(std::lround(pxLeft + pw)), static_cast<LONG>(std::lround(hf))},
                    {PanelSection::Focus, L""}, makeFocusTip()
                });
            };

            auto drawAwakePill = [&](float pxLeft, float pw) {
                const float bh = std::min(hf - px(8.0f), px(26.0f * iconScale));
                const float by = std::round((hf - bh) * 0.5f);
                drawMicroPillBg(pxLeft, by, pw, bh, accCol, false);

                const icons::IconId ic = metrics_.keepAwakeDisplay ? icons::IconId::DisplayAwake : icons::IconId::KeepAwake;
                const float startX = pxLeft + (pw - awakeInnerW) * 0.5f;
                softCanvas_.DrawVectorIcon(ic, pack,
                    startX + timerIconW * 0.5f, by + bh * 0.5f, px(10.5f * iconScale), accCol, preferFilled);
                softCanvas_.DrawTextBlock(
                    metrics_.keepAwakeText.c_str(),
                    D2D1::RectF(startX + timerIconW + timerIconGap, by, pxLeft + pw - px(2.f), by + bh),
                    primary, timerFont, DWRITE_FONT_WEIGHT_MEDIUM,
                    DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, false, true);

                hitAreas_.push_back({
                    {static_cast<LONG>(std::lround(pxLeft)), 0,
                     static_cast<LONG>(std::lround(pxLeft + pw)), static_cast<LONG>(std::lround(hf))},
                    {PanelSection::KeepAwake, L""}, makeAwakeTip()
                });
            };

            if (showFocusTimer && showAwakeTimer) {
                const float fw = focusInnerW + timerPillPadX * 2.f;
                const float aw = awakeInnerW + timerPillPadX * 2.f;
                drawFocusPill(timerX, fw);
                drawAwakePill(timerX + fw + px(4.f), aw);
            } else if (showFocusTimer) {
                drawFocusPill(timerX, timerZoneW);
            } else if (showAwakeTimer) {
                drawAwakePill(timerX, timerZoneW);
            }
        }
    }

    // Dedicated right-side media equalizer button (1A + 2A):
    // Always occupies a stable slot so the capsule never jumps when music starts/pauses/stops.
    if (hasMediaBtn) {
        const float mediaX = pillX + pillW - padRight - dockBtnW;
        if (!fitTimerZone) {
            const float mediaSepX = mediaX - px(4.0f);
            softCanvas_.DrawLine(mediaSepX, px(8), mediaSepX, hf - px(8), sepColor, 1.0f);
        }
        mediaButtonRect_ = toRect(mediaX, btnY, dockBtnW, btnH);
        const bool hot = hoveredControl_ == 5;
        const bool down = pressed_ && pressedControl_ == 5;
        const auto accCol = D2DFromColorRef(accent_);
        // No permanent colored box when playing — highlight cleanly only on hover/press, identical to Mic/Handy.
        paintDockBg(L"dock/media", mediaX, btnY, dockBtnW, btnH, hot, down, false, accCol);
        const float eqS = px(13.2f);
        const float eqX = mediaX + (dockBtnW - eqS) * 0.5f;
        const float eqY = btnY + (btnH - eqS) * 0.5f;
        if (metrics_.mediaPlaying) {
            const bool liveEq = appearance_.musicEqualizer && appearance_.animate && systemMotion_;
            const float phase = liveEq ? (static_cast<float>(GetTickCount64() % 628318ULL) * 0.0045f) : 0.0f;
            softCanvas_.DrawEqualizer(eqX, eqY, eqS, phase, accCol, !liveEq);
        } else if (metrics_.mediaHasSession) {
            // Paused track ready to resume on 1 click: crisp static sleeping bars + quiet corner dot (0% CPU).
            D2D1_COLOR_F pausedCol = hot ? primary : D2D1::ColorF(secondary.r, secondary.g, secondary.b, 0.90f);
            softCanvas_.DrawEqualizer(eqX, eqY, eqS, 0.0f, pausedCol, true);
            softCanvas_.FillCircle(mediaX + dockBtnW - px(4.0f), btnY + px(4.0f), px(1.7f),
                D2D1::ColorF(accCol.r, accCol.g, accCol.b, 0.85f));
        } else {
            // Idle / no player: calm dimmed static bars (0% CPU, unobtrusive).
            D2D1_COLOR_F idleCol = hot ? secondary : D2D1::ColorF(secondary.r, secondary.g, secondary.b, 0.48f);
            softCanvas_.DrawEqualizer(eqX, eqY, eqS, 0.0f, idleCol, true);
        }
    }
    if (volumeToastUntilMs_ != 0) {
        if (frameTime_ < volumeToastUntilMs_) {
            const float toastW = std::max(px(80), pillW - px(4));
            const float toastH = hf - px(4);
            const float toastX = pillX + (pillW - toastW) * 0.5f;
            const float toastY = (hf - toastH) * 0.5f;
            const auto toastBg = dark ? D2DColor(18, 22, 32, 0.995f) : D2DColor(246, 248, 253, 0.995f);
            const auto toastEdge = dark ? D2DColor(255, 255, 255, 0.14f) : D2DColor(20, 30, 50, 0.12f);
            softCanvas_.FillRoundedRect(toastX, toastY, toastW, toastH, px(8), toastBg, toastEdge, 1.0f);
            const auto volCol = volumeToastMuted_ ? danger : primary;
            softCanvas_.DrawVectorIcon(
                volumeToastMuted_ ? icons::IconId::VolumeMute : icons::IconId::VolumeHigh, pack,
                toastX + px(15), toastY + toastH * 0.5f, px(13.f), volCol, preferFilled);
            const float barX = toastX + px(26);
            const float barW = std::max(px(26), toastW - px(68));
            const float barH = std::max(2.f, px(4.5f));
            const auto trackCol = dark ? D2DColor(255, 255, 255, 0.16f) : D2DColor(20, 30, 50, 0.12f);
            softCanvas_.FillProgressBar(barX, toastY + (toastH - barH) * 0.5f, barW, barH,
                volumeToastMuted_ ? 0.f : (volumeToastPercent_ / 100.f), trackCol,
                volumeToastMuted_ ? danger : D2DFromColorRef(accent_));
            const std::wstring pctTxt = std::to_wstring(volumeToastPercent_) + L"%";
            softCanvas_.DrawTextBlock(pctTxt.c_str(),
                D2D1::RectF(toastX + toastW - px(38), toastY, toastX + toastW - px(8), toastY + toastH),
                volCol, px(11.f), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, false, true);
        } else {
            volumeToastUntilMs_ = 0;
        }
    }
    const bool ok = softCanvas_.EndDraw();
    UpdateFadeTimer();
    return ok;
}

bool CapsuleWindow::CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height) {
    const int fullW = rect_.Width();
    height = rect_.Height();
    if (fullW <= 0 || height <= 0 || !DrawCapsule(fullW, height) || !softCanvas_.Pixels()) return false;
    const int pw = std::clamp(static_cast<int>(pillRect_.right - pillRect_.left), 1, fullW);
    width = pw;
    pixels.resize(static_cast<size_t>(pw) * height * 4);
    const uint8_t* src = softCanvas_.Pixels();
    for (int row = 0; row < height; ++row) {
        const uint8_t* sRow = src + (static_cast<size_t>(row) * fullW + pillRect_.left) * 4;
        std::copy(sRow, sRow + static_cast<size_t>(pw) * 4, pixels.data() + static_cast<size_t>(row) * pw * 4);
    }
    return true;
}

void CapsuleWindow::DrawPreview(HDC destination, const RECT& bounds) const {
    // Only the pill itself: the transparent remainder of the taskbar slot is not part of the preview.
    const int srcW = pillRect_.right - pillRect_.left, srcH = pillRect_.bottom - pillRect_.top;
    if (!softCanvas_.MemoryDc() || srcW <= 0 || srcH <= 0) return;
    const float scale = std::min(1.f, std::min(static_cast<float>(bounds.right-bounds.left)/srcW,
                                               static_cast<float>(bounds.bottom-bounds.top)/srcH));
    const int width = static_cast<int>(srcW*scale), height = static_cast<int>(srcH*scale);
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    const int dstX = bounds.left + std::max(0, static_cast<int>(bounds.right - bounds.left - width) / 2);
    const int dstY = bounds.top + std::max(0, static_cast<int>(bounds.bottom - bounds.top - height) / 2);
    AlphaBlend(destination, dstX, dstY, width, height,
               softCanvas_.MemoryDc(), pillRect_.left, pillRect_.top, srcW, srcH, blend);
}

void CapsuleWindow::RenderGdi() {
    const int w = rect_.Width();
    const int h = rect_.Height();
    if (!DrawCapsule(w, h)) return;

    if (acrylicActive_) {
        const int pw = std::max(1, static_cast<int>(pillRect_.right - pillRect_.left));
        const int pxLeft = placedOnLeft_ ? rect_.left : (rect_.right - pw);
        RECT cur{};
        GetWindowRect(hwnd_, &cur);
        const bool dimChanged = (cur.right - cur.left) != pw || (cur.bottom - cur.top) != h ||
                                pw != lastAcrylicW_ || h != lastAcrylicH_;
        if (cur.left != pxLeft || cur.top != rect_.top || dimChanged) {
            const UINT swpFlags = SWP_NOACTIVATE | SWP_SHOWWINDOW | (dimChanged ? SWP_FRAMECHANGED : 0);
            SetWindowPos(hwnd_, HWND_TOPMOST, pxLeft, rect_.top, pw, h, swpFlags);
            if (dimChanged) {
                const int capTintPct = appearance_.capsuleTintPercent >= 0 ? appearance_.capsuleTintPercent : appearance_.tintPercent;
                ApplyCapsuleGlassBackdrop(hwnd_, true, dark_, capTintPct);
                lastAcrylicW_ = pw;
                lastAcrylicH_ = h;
            }
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
        return;
    }

    const int pw = std::max(1, static_cast<int>(pillRect_.right - pillRect_.left));
    const int dstLeft = moveX_.Active(frameTime_) ? static_cast<int>(std::lround(moveX_.Value(frameTime_))) : rect_.left;
    const int dstTop = moveY_.Active(frameTime_) ? static_cast<int>(std::lround(moveY_.Value(frameTime_))) : rect_.top;
    const int pxLeft = placedOnLeft_ ? dstLeft : (dstLeft + rect_.Width() - pw);
    POINT ptDst{pxLeft, dstTop};
    SIZE sizeWnd{pw, h};
    POINT ptSrc{0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd_, nullptr, &ptDst, &sizeWnd, softCanvas_.MemoryDc(), &ptSrc, 0, &bf, ULW_ALPHA);
    if (visible_ && !IsWindowVisible(hwnd_)) {
        SetWindowPos(hwnd_, HWND_TOPMOST, pxLeft, dstTop, pw, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void CapsuleWindow::RenderD2D() {
    const int w = rect_.Width();
    const int h = rect_.Height();
    if (!d2dSurface_.Initialize(hwnd_, w, h)) return;

    ID2D1DeviceContext* ctx = d2dSurface_.BeginDraw();
    if (!ctx) return;

    ctx->Clear(D2D1::ColorF(0, 0, 0, 0));
    if (DrawCapsule(w, h)) {
        ID2D1Bitmap* bitmap = nullptr;
        const auto properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (SUCCEEDED(ctx->CreateBitmap(D2D1::SizeU(w, h), softCanvas_.Pixels(), w * 4, properties, &bitmap))) {
            ctx->DrawBitmap(bitmap);
            bitmap->Release();
        }
    }
    d2dSurface_.EndDrawAndCommit();
}

LRESULT CALLBACK CapsuleWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    CapsuleWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<CapsuleWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<CapsuleWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CapsuleWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        RefreshTheme();
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        if (acrylicActive_) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            const int pw = std::max(1, static_cast<int>(pillRect_.right - pillRect_.left));
            const int ph = std::max(1, static_cast<int>(pillRect_.bottom - pillRect_.top));
            if (softCanvas_.MemoryDc()) {
                BitBlt(dc, 0, 0, pw, ph, softCanvas_.MemoryDc(), 0, 0, SRCCOPY);
            }
            EndPaint(hwnd_, &ps);
            return 0;
        }
        break;

    case WM_TIMER:
        if (wParam == kMoveTimer && visible_) {
            const auto now = GetTickCount64();
            if (moveX_.Active(now) || moveY_.Active(now)) {
                MoveTo(static_cast<int>(std::lround(moveX_.Value(now))),
                       static_cast<int>(std::lround(moveY_.Value(now))));
            } else {
                StopMove();
            }
            return 0;
        }
        if (wParam == kEqTimer && visible_) {
            Render();
            return 0;
        }
        if (wParam == kFadeTimer && visible_) {
            Render();
            return 0;
        }
        if (wParam == kToastTimer) {
            KillTimer(hwnd_, kToastTimer);
            toastTimerActive_ = false;
            if (volumeToastUntilMs_ != 0 && GetTickCount64() >= volumeToastUntilMs_) {
                volumeToastUntilMs_ = 0;
                if (visible_) Render();
            } else if (volumeToastUntilMs_ != 0) {
                toastTimerActive_ = SetTimer(hwnd_, kToastTimer, 200, nullptr) != 0;
            }
            return 0;
        }
        if (wParam == kMediaClickTimer) {
            KillTimer(hwnd_, kMediaClickTimer);
            mediaClickTimerActive_ = false;
            const int clicks = mediaClickCount_;
            mediaClickCount_ = 0;
            if (clicks == 1) {
                if (onMediaPlayPause_) onMediaPlayPause_();
            } else if (clicks == 2) {
                if (onMediaNext_) onMediaNext_();
            } else if (clicks >= 3) {
                if (onMediaPrev_) onMediaPrev_();
            }
            return 0;
        }
        break;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        UpdateTooltip(pt);
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd_;
            TrackMouseEvent(&tme);
            trackingMouse_ = true;
        }
        const auto controlAt = [&](POINT p) -> int {
            if (!IsRectEmpty(&micButtonRect_) && PtInRect(&micButtonRect_, p)) return 1;
            if (!IsRectEmpty(&cameraButtonRect_) && PtInRect(&cameraButtonRect_, p)) return 2;
            if (!IsRectEmpty(&quickActionRects_[0]) && PtInRect(&quickActionRects_[0], p)) return 3;
            if (!IsRectEmpty(&quickActionRects_[1]) && PtInRect(&quickActionRects_[1], p)) return 4;
            if (!IsRectEmpty(&mediaButtonRect_) && PtInRect(&mediaButtonRect_, p)) return 5;
            return 0;
        };
        const int overCtrl = controlAt(pt);
        hovered_ = true;
        if (overCtrl != hoveredControl_) {
            hoveredControl_ = overCtrl;
            Render();
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        tooltip_.Hide();
        hovered_ = false;
        if (hoveredControl_ != 0) {
            hoveredControl_ = 0;
            Render();
        }
        return 0;

    case WM_LBUTTONDOWN: {
        tooltip_.Hide();
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (!IsRectEmpty(&micButtonRect_) && PtInRect(&micButtonRect_, pt)) pressedControl_ = 1;
        else if (!IsRectEmpty(&cameraButtonRect_) && PtInRect(&cameraButtonRect_, pt)) pressedControl_ = 2;
        else if (!IsRectEmpty(&quickActionRects_[0]) && PtInRect(&quickActionRects_[0], pt)) pressedControl_ = 3;
        else if (!IsRectEmpty(&quickActionRects_[1]) && PtInRect(&quickActionRects_[1], pt)) pressedControl_ = 4;
        else if (!IsRectEmpty(&mediaButtonRect_) && PtInRect(&mediaButtonRect_, pt)) pressedControl_ = 5;
        else pressedControl_ = 0;
        pressedTarget_ = pressedControl_ ? PanelTarget{} : TargetAt(pt);
        pressed_ = true;
        SetCapture(hwnd_);
        if (pressedControl_ != 0) Render();
        return 0;
    }

    case WM_LBUTTONUP: {
        if (GetCapture() != hwnd_) return 0;
        const bool wasPressed = pressed_;
        const int wasCtrl = pressedControl_;
        pressed_ = false;
        pressedControl_ = 0;
        ReleaseCapture();
        if (wasCtrl != 0) Render();
        RECT bounds{};
        GetClientRect(hwnd_, &bounds);
        const POINT clientPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const POINT logicalPt = clientPt;
        if (wasPressed && wasCtrl != 0) {
            if (wasCtrl == 1 && !IsRectEmpty(&micButtonRect_) && PtInRect(&micButtonRect_, logicalPt) && onMicToggle_) {
                onMicToggle_();
            } else if (wasCtrl == 2 && !IsRectEmpty(&cameraButtonRect_) && PtInRect(&cameraButtonRect_, logicalPt) && onCameraToggle_) {
                onCameraToggle_();
            } else if (wasCtrl == 3 && !IsRectEmpty(&quickActionRects_[0]) && PtInRect(&quickActionRects_[0], logicalPt) && onQuickAction_) {
                onQuickAction_(0);
            } else if (wasCtrl == 4 && !IsRectEmpty(&quickActionRects_[1]) && PtInRect(&quickActionRects_[1], logicalPt) && onQuickAction_) {
                onQuickAction_(1);
            } else if (wasCtrl == 5 && !IsRectEmpty(&mediaButtonRect_) && PtInRect(&mediaButtonRect_, logicalPt)) {
                if (!metrics_.mediaHasSession && !metrics_.mediaPlaying) {
                    if (onLeftClick_) onLeftClick_({PanelSection::Media, L""});
                } else {
                    ++mediaClickCount_;
                    if (mediaClickCount_ >= 3) {
                        if (mediaClickTimerActive_) {
                            KillTimer(hwnd_, kMediaClickTimer);
                            mediaClickTimerActive_ = false;
                        }
                        mediaClickCount_ = 0;
                        if (onMediaPrev_) onMediaPrev_();
                    } else {
                        mediaClickTimerActive_ = SetTimer(hwnd_, kMediaClickTimer, std::max<UINT>(60, mediaClickWindowMs_), nullptr) != 0;
                    }
                }
            }
            return 0;
        }
        const auto target = TargetAt(logicalPt);
        if (wasPressed && PtInRect(&bounds, clientPt) && PtInRect(&pillRect_, logicalPt) && target == pressedTarget_ && onLeftClick_) {
            onLeftClick_(target);
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        pressed_ = false;
        pressedControl_ = 0;
        return 0;

    case WM_MOUSEWHEEL: {
        tooltip_.Hide();
        if (!settings_.wheelVolume || !onVolumeWheel_) return 0;
        const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (delta == 0) return 0;
        const int notches = (delta > 0)
            ? std::max(1, static_cast<int>(delta) / WHEEL_DELTA)
            : std::min(-1, static_cast<int>(delta) / WHEEL_DELTA);
        onVolumeWheel_(notches);
        return 0;
    }

    case WM_RBUTTONUP:
        tooltip_.Hide();
        if (onRightClick_) onRightClick_();
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace tamado
