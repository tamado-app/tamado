#include <iostream>
#include <string>

#include "taskbar/TaskbarLayout.h"

namespace {

using namespace tamado;

int g_failures = 0;

void Expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        ++g_failures;
    }
}

TaskbarGeometry MakeSampleGeometry(int dpi = 96) {
    TaskbarGeometry g;
    g.dpi = dpi;
    const int scale = dpi;
    auto px = [scale](int dip) { return (dip * scale) / 96; };

    g.monitorRect = RectI{0, 0, px(1920), px(1080)};
    g.taskbarRect = RectI{0, px(1032), px(1920), px(1080)};
    g.leftOccupiedRightEdge = px(120);
    g.centerLeftEdge = px(760);
    g.centerRightEdge = px(1160);
    g.trayLeftEdge = px(1620);
    g.isLeftAligned = false;
    g.isTaskbarHidden = false;
    g.isFullscreenActive = false;
    g.hasReliableBounds = true;
    return g;
}

void TestRightAdaptiveThresholds() {
    // 1. Full (>= 220 DIP): 1160..1620 = 460 px - 16 px margins = 444 DIP
    {
        auto g = MakeSampleGeometry(96);
        auto r = ComputeCapsuleLayout(g, PlacementMode::RightAdaptive, 8);
        Expect(r.visible, "Full right adaptive should be visible");
        Expect(r.density == CapsuleDensity::Full, "Expected Full density");
        Expect(!r.placedOnLeft, "Expected right placement");
        Expect(r.rectPx.right == 1620 - 8, "Expected right edge flush with tray margin");
        Expect(r.rectPx.Width() == 240, "Expected Full capsule width 240 px at 96 DPI");
    }

    // 2. Compact (160..219 DIP): zone = 196 px => avail = 180 DIP
    {
        auto g = MakeSampleGeometry(96);
        g.centerRightEdge = 1424;
        g.trayLeftEdge = 1620;
        auto r = ComputeCapsuleLayout(g, PlacementMode::RightAdaptive, 8);
        Expect(r.visible && r.density == CapsuleDensity::Compact, "Expected Compact density");
        Expect(r.rectPx.Width() == 175, "Expected Compact capsule width 175 px");
    }

    // 3. UltraCompact (110..159 DIP): zone = 146 px => avail = 130 DIP
    {
        auto g = MakeSampleGeometry(96);
        g.centerRightEdge = 1474;
        g.trayLeftEdge = 1620;
        auto r = ComputeCapsuleLayout(g, PlacementMode::RightAdaptive, 8);
        Expect(r.visible && r.density == CapsuleDensity::UltraCompact, "Expected UltraCompact density");
        Expect(r.rectPx.Width() == 120, "Expected UltraCompact capsule width 120 px");
    }

    // 4. Hidden (< 110 DIP): zone = 100 px => avail = 84 DIP
    {
        auto g = MakeSampleGeometry(96);
        g.centerRightEdge = 1520;
        g.trayLeftEdge = 1620;
        auto r = ComputeCapsuleLayout(g, PlacementMode::RightAdaptive, 8);
        Expect(!r.visible && r.density == CapsuleDensity::Hidden, "Expected Hidden when < 110 DIP");
    }
}

void TestDpiScaling() {
    for (int dpi : {96, 120, 144, 192}) {
        auto g = MakeSampleGeometry(dpi);
        auto r = ComputeCapsuleLayout(g, PlacementMode::RightAdaptive, 8);
        Expect(r.visible, "Should be visible across all DPIs");
        Expect(r.density == CapsuleDensity::Full, "Should stay Full across DPIs");
        const int expectedWidthPx = DipToPx(240, dpi);
        Expect(r.rectPx.Width() == expectedWidthPx, "Capsule width should scale cleanly with DPI");
        const int expectedMarginPx = DipToPx(8, dpi);
        Expect(r.rectPx.right == g.trayLeftEdge - expectedMarginPx, "Right margin should scale with DPI");
    }
}

void TestLeftAndFallbackModes() {
    auto g = MakeSampleGeometry(96);
    g.centerRightEdge = 1540; // справа остаётся 64 DIP -> мало

    // LeftCorner должен встать слева после leftOccupiedRightEdge + 8
    auto leftRes = ComputeCapsuleLayout(g, PlacementMode::LeftCorner, 8);
    Expect(leftRes.visible && leftRes.placedOnLeft, "LeftCorner should place on left");
    Expect(leftRes.rectPx.left == 120 + 8, "LeftCorner should respect left widgets + margin");

    // RightWithLeftFallback должен переехать влево, когда справа тесно
    auto autoRes = ComputeCapsuleLayout(g, PlacementMode::RightWithLeftFallback, 8);
    Expect(autoRes.visible && autoRes.placedOnLeft, "Fallback mode should move left when right is crowded");

    // Если панель выровнена по левому краю (isLeftAligned), левого свободного угла нет
    g.isLeftAligned = true;
    auto leftAlignedRes = ComputeCapsuleLayout(g, PlacementMode::LeftCorner, 8);
    Expect(!leftAlignedRes.visible, "LeftCorner should hide when taskbar is left-aligned");
}

void TestSafetyHiding() {
    {
        auto g = MakeSampleGeometry(96);
        g.isFullscreenActive = true;
        Expect(!ComputeCapsuleLayout(g, PlacementMode::RightAdaptive).visible, "Must hide in fullscreen");
    }
    {
        auto g = MakeSampleGeometry(96);
        g.isTaskbarHidden = true;
        Expect(!ComputeCapsuleLayout(g, PlacementMode::RightAdaptive).visible, "Must hide when taskbar auto-hidden");
    }
    {
        auto g = MakeSampleGeometry(96);
        g.hasReliableBounds = false;
        Expect(!ComputeCapsuleLayout(g, PlacementMode::RightAdaptive).visible, "Must hide when bounds unreliable");
    }
}

void TestPopupPositioning() {
    const RectI monitor{0, 0, 1920, 1080};
    const RectI capsuleRight{1760, 1036, 1900, 1076};
    const RectI popupR = ComputePopupRect(capsuleRight, monitor, 360, 280, 8);
    Expect(popupR.right <= monitor.right - 8, "Popup should clamp to right monitor edge");
    Expect(popupR.bottom == capsuleRight.top - 8, "Popup should sit above capsule");

    const RectI capsuleLeft{16, 1036, 216, 1076};
    const RectI popupL = ComputePopupRect(capsuleLeft, monitor, 360, 280, 8);
    Expect(popupL.left >= monitor.left + 8, "Popup should clamp to left monitor edge");
}

void TestTrayClusteringAndJitterStabilization() {
    const RectI tb{0, 1032, 1920, 1080};
    // Real right-side tray icons: clock, quick settings, input indicator, chevron.
    std::vector<RectI> rects = {
        {1820, 1036, 1912, 1076}, // clock
        {1730, 1036, 1816, 1076}, // quick settings
        {1690, 1036, 1726, 1076}, // input
        {1650, 1036, 1686, 1076}, // chevron
        // Detached stray element far to the left (e.g. taskbar right-click focus/overlay)
        {1280, 1036, 1340, 1076},
        // Context menu floating above the taskbar
        {1350, 920, 1550, 1036},
        // Inflated wide tray container spanning far left
        {1200, 1032, 1920, 1080},
    };
    const int edge = ComputeTrayClusterLeftEdge(tb, rects, 96);
    Expect(edge == 1650, "Tray cluster must stop at chevron and ignore detached/floating/inflated elements");

    // 3 px chevron click twitch should be absorbed by StabilizeCapsuleLayout.
    auto g = MakeSampleGeometry(96);
    const auto prev = ComputeCapsuleLayout(g, PlacementMode::RightAdaptive, 8);
    auto gTwitch = g;
    gTwitch.trayLeftEdge -= 3;
    const auto candTwitch = ComputeCapsuleLayout(gTwitch, PlacementMode::RightAdaptive, 8);
    const auto stableTwitch = StabilizeCapsuleLayout(candTwitch, prev, 96);
    Expect(stableTwitch.rectPx.left == prev.rectPx.left && stableTwitch.rectPx.right == prev.rectPx.right,
           "Small horizontal jitter (<= 6 DIP) must not twitch the capsule");

    // A genuine new tray icon (32 px) must move the capsule.
    auto gReal = g;
    gReal.trayLeftEdge -= 32;
    const auto candReal = ComputeCapsuleLayout(gReal, PlacementMode::RightAdaptive, 8);
    const auto stableReal = StabilizeCapsuleLayout(candReal, prev, 96);
    Expect(stableReal.rectPx.left == candReal.rectPx.left,
           "Genuine tray icon addition (> 6 DIP) must move the capsule");
}

void TestMultiMonitorLayoutAndPopup() {
    // Primary monitor: 0..1920 x 1080 @ 96 DPI (100%)
    TaskbarGeometry primary = MakeSampleGeometry(96);
    primary.isPrimary = true;
    primary.taskbarHandle = 1;
    primary.monitorHandle = 101;

    // Secondary monitor on the left with negative X coordinates and 125% DPI (120), no right-side tray icons.
    TaskbarGeometry secondary;
    secondary.isPrimary = false;
    secondary.taskbarHandle = 2;
    secondary.monitorHandle = 102;
    secondary.dpi = 120;
    secondary.monitorRect = RectI{-2560, 0, 0, 1440};
    secondary.taskbarRect = RectI{-2560, 1380, 0, 1440};
    secondary.leftOccupiedRightEdge = -2560;
    secondary.centerLeftEdge = -1520;
    secondary.centerRightEdge = -1040;
    secondary.trayLeftEdge = 0; // Secondary taskbar with no clock/tray hugs taskbarRect.right
    secondary.hasReliableBounds = true;

    const auto layPrimary = ComputeCapsuleLayout(primary, PlacementMode::RightAdaptive, 8);
    const auto laySecondary = ComputeCapsuleLayout(secondary, PlacementMode::RightAdaptive, 8);
    Expect(layPrimary.visible && laySecondary.visible, "Both primary and secondary capsules must be visible");
    Expect(laySecondary.rectPx.right == 0 - DipToPx(8, 120), "Secondary capsule aligns to right taskbar edge at its DPI");
    Expect(laySecondary.rectPx.Width() == DipToPx(240, 120), "Secondary capsule scales width using its own 125% DPI");

    // Fullscreen on secondary monitor hides only the secondary capsule, primary stays visible.
    TaskbarGeometry secFullscreen = secondary;
    secFullscreen.isFullscreenActive = true;
    Expect(!ComputeCapsuleLayout(secFullscreen, PlacementMode::RightAdaptive, 8).visible,
           "Fullscreen on secondary hides secondary capsule");
    Expect(ComputeCapsuleLayout(primary, PlacementMode::RightAdaptive, 8).visible,
           "Primary capsule remains unaffected by secondary fullscreen");

    // Popup opened from the secondary capsule clamps strictly inside negative-X secondary monitor bounds.
    const int popW = DipToPx(400, 120);
    const int popH = DipToPx(520, 120);
    const int gap = DipToPx(8, 120);
    const RectI popSecondary = ComputePopupRect(laySecondary.rectPx, secondary.monitorRect, popW, popH, gap);
    Expect(popSecondary.left >= secondary.monitorRect.left + gap &&
               popSecondary.right <= secondary.monitorRect.right - gap &&
               popSecondary.bottom == laySecondary.rectPx.top - gap,
           "Popup on secondary monitor stays inside secondary monitor bounds above its capsule");
}

void TestAutoHideAndShellFlyoutHelpers() {
    auto g = MakeSampleGeometry(96);
    const auto fullLay = ComputeCapsuleLayout(g, PlacementMode::RightAdaptive, 8);
    Expect(fullLay.visible, "Baseline full layout must be visible");

    // 1. Taskbar fully hidden (2 px strip at bottom) -> HideNow, settled.
    RectI hiddenTb{0, 1078, 1920, 1126};
    auto stHidden = EvaluateAutoHideStep(hiddenTb, g.monitorRect, 96, 2, g, fullLay);
    Expect(stHidden.action == AutoHideAction::HideNow && stHidden.settled,
           "Auto-hide: hidden taskbar must hide capsule immediately");

    // 2. Taskbar starts sliding up (visibleHeight = 20 px, previous was 2 px) -> ShowCached immediately with dy shift!
    RectI slideUpTb{0, 1060, 1920, 1108};
    auto stUp = EvaluateAutoHideStep(slideUpTb, g.monitorRect, 96, 2, g, fullLay);
    Expect(stUp.action == AutoHideAction::ShowCached && stUp.slidingIn && !stUp.settled,
           "Auto-hide: sliding up with cached layout must show immediately");
    Expect(stUp.shiftedLayout.rectPx.top == fullLay.rectPx.top + (1060 - 1032),
           "Auto-hide: cached capsule rect must shift with sliding taskbar");

    // 3. Taskbar finishes sliding up (fully extended 48 px) -> ShowCached, settled.
    auto stSettled = EvaluateAutoHideStep(g.taskbarRect, g.monitorRect, 96, 20, g, fullLay);
    Expect(stSettled.action == AutoHideAction::ShowCached && !stSettled.slidingIn && stSettled.settled,
           "Auto-hide: settled taskbar must report settled");

    // 4. Taskbar starts sliding down from 48 px to 40 px -> HideNow on the very first frame!
    RectI slideDownTb{0, 1040, 1920, 1088};
    auto stDown = EvaluateAutoHideStep(slideDownTb, g.monitorRect, 96, 48, g, fullLay);
    Expect(stDown.action == AutoHideAction::HideNow && !stDown.settled,
           "Auto-hide: sliding down must hide capsule on the first frame");

    // 5. DPI mismatch invalidates cached layout -> NeedFullLayout.
    auto stDpi = EvaluateAutoHideStep(g.taskbarRect, g.monitorRect, 120, 2, g, fullLay);
    Expect(stDpi.action == AutoHideAction::NeedFullLayout,
           "Auto-hide: DPI change must force full layout");

    // 6. Popup stays open when taskbar auto-hides, closes in fullscreen or when no space.
    Expect(!ShouldClosePopupOnLayout(true, false, true, false),
           "Auto-hide hiding taskbar must NOT close open popup");
    Expect(ShouldClosePopupOnLayout(true, false, true, true),
           "Fullscreen must close open popup even if taskbar hidden");
    Expect(ShouldClosePopupOnLayout(true, false, false, false),
           "Hidden capsule without auto-hide must close popup");
    Expect(!ShouldClosePopupOnLayout(true, true, false, false),
           "Visible capsule keeps popup open");

    // 7. Windows 11 Quick Settings / shell flyout class detection.
    Expect(IsShellFlyoutClassName(L"Windows.UI.Core.CoreWindow"), "CoreWindow is a shell flyout");
    Expect(IsShellFlyoutClassName(L"ControlCenter"), "ControlCenter is a shell flyout");
    Expect(!IsShellFlyoutClassName(L"Notepad"), "Regular app is not a shell flyout");
}

void TestFullscreenZOrderDetection() {
    const RectI mon{0, 0, 1920, 1080};

    // 1. Browser in F11 while Win+Shift+S Snipping Tool CoreWindow + small TOPMOST toolbar sit on top -> STILL fullscreen!
    {
        std::vector<FullscreenZOrderWindow> wins;
        wins.push_back({RectI{760, 12, 1160, 60}, false, true, false});   // Snipping Tool small TOPMOST bar
        wins.push_back({RectI{0, 0, 1920, 1080}, false, true, true});     // CoreWindow / shell overlay (ignored)
        wins.push_back({RectI{0, 1032, 1920, 1080}, false, true, true});  // Shell_TrayWnd (ignored)
        wins.push_back({RectI{0, 0, 1920, 1080}, false, false, false});   // F11 browser directly underneath
        wins.push_back({RectI{0, 0, 1920, 1080}, true, false, false});    // Desktop (Progman) at bottom
        Expect(EvaluateFullscreenZOrder(wins, mon),
               "F11 under Snipping Tool bar and shell overlays must stay fullscreen");
    }

    // 2. Many (>24) ignored/tool/overlay windows above F11 must not stop detection prematurely.
    {
        std::vector<FullscreenZOrderWindow> wins;
        for (int i = 0; i < 35; ++i) {
            wins.push_back({RectI{10, 10, 100, 100}, false, true, true});
        }
        wins.push_back({RectI{0, 0, 1920, 1080}, false, false, false});
        Expect(EvaluateFullscreenZOrder(wins, mon),
               "More than 24 ignored windows above F11 must still detect fullscreen");
    }

    // 3. Alt+Tab to a normal non-topmost window over an F11 browser -> NOT fullscreen.
    {
        std::vector<FullscreenZOrderWindow> wins;
        wins.push_back({RectI{200, 120, 1200, 820}, false, false, false}); // Notepad in front
        wins.push_back({RectI{0, 0, 1920, 1080}, false, false, false});    // F11 browser behind it
        Expect(!EvaluateFullscreenZOrder(wins, mon),
               "Normal app in front of F11 must end fullscreen so capsule returns");
    }

    // 4. Win+D raises Desktop (Progman/WorkerW) above F11 -> NOT fullscreen.
    {
        std::vector<FullscreenZOrderWindow> wins;
        wins.push_back({RectI{0, 0, 1920, 1080}, true, false, false});  // Desktop raised by Win+D
        wins.push_back({RectI{0, 0, 1920, 1080}, false, false, false}); // F11 browser behind Desktop
        Expect(!EvaluateFullscreenZOrder(wins, mon),
               "Desktop above F11 (Win+D) must not report fullscreen");
    }

    // 5. Maximized normal app on top-docked taskbar (visible bounds 0,48..1920,1080) -> NOT fullscreen.
    {
        std::vector<FullscreenZOrderWindow> wins;
        wins.push_back({RectI{0, 48, 1920, 1080}, false, false, false});
        Expect(!EvaluateFullscreenZOrder(wins, mon),
               "Maximized app below top taskbar must not falsely trigger fullscreen");
    }

    // 6. Maximized normal app on bottom taskbar (visible bounds 0,0..1920,1032) -> NOT fullscreen.
    {
        std::vector<FullscreenZOrderWindow> wins;
        wins.push_back({RectI{0, 0, 1920, 1032}, false, false, false});
        Expect(!EvaluateFullscreenZOrder(wins, mon),
               "Maximized app above bottom taskbar must not falsely trigger fullscreen");
    }

    // 7. Fullscreen TOPMOST game -> fullscreen.
    {
        std::vector<FullscreenZOrderWindow> wins;
        wins.push_back({RectI{0, 0, 1920, 1080}, false, true, false});
        Expect(EvaluateFullscreenZOrder(wins, mon),
               "Fullscreen TOPMOST window must report fullscreen");
    }
}

void TestToastPlacementAndAnchorFallback() {
    const RectI mon{0, 0, 1920, 1032};
    const int toastW = 308;
    const int toastH = 106;
    const int gap = 10;
    const int margin = 12;

    // 1. Right-placed capsule: toast aligns right edges directly above capsule.
    const RectI rightCap{1350, 1036, 1610, 1076};
    const RectI rRight = ComputeToastRect(rightCap, mon, toastW, toastH, gap, margin);
    Expect(rRight.right == rightCap.right && rRight.Width() == toastW && rRight.Height() == toastH,
           "Toast aligns right edge with right-side capsule without shrinking");
    Expect(rRight.bottom <= rightCap.top - gap && rRight.bottom <= mon.bottom - margin,
           "Toast sits cleanly above right-side capsule inside monitor bounds");

    // 2. Left-placed capsule: aligns left edge instead of clipping off screen left.
    const RectI leftCap{12, 1036, 220, 1076};
    const RectI rLeft = ComputeToastRect(leftCap, mon, toastW, toastH, gap, margin);
    Expect(rLeft.left == leftCap.left && rLeft.Width() == toastW && rLeft.Height() == toastH,
           "Toast aligns left edge with left-side capsule without shrinking");

    // 3. Momentarily hidden capsule: ResolveToastAnchor preserves lastVisibleCapsuleRect & 144 DPI
    //    instead of falling back to far-right corner at 96 DPI.
    ToastAnchorInput in{};
    in.liveCapsuleRect = {};
    in.lastVisibleCapsuleRect = rightCap;
    in.liveMonitorRect = RectI{0, 0, 1920, 1080};
    in.liveTaskbarRect = RectI{0, 1032, 1920, 1080};
    in.liveDpi = 0;
    in.lastVisibleDpi = 144;
    in.fallbackWorkArea = RectI{0, 0, 1920, 1032};
    in.fallbackDpi = 96;
    const ToastAnchorResolved res = ResolveToastAnchor(in);
    Expect(res.anchorRect.left == rightCap.left && res.anchorRect.right == rightCap.right,
           "Hidden capsule falls back to lastVisibleCapsuleRect instead of far-right corner");
    Expect(res.dpi == 144, "Hidden capsule preserves lastVisibleDpi (144) instead of shrinking to 96");
    Expect(res.monitorRect.bottom == 1032, "Monitor rect subtracts bottom taskbar cleanly");

    // 4. Both live and lastVisible empty: falls back to cached anchor + cached DPI.
    ToastAnchorInput in2{};
    in2.cachedAnchorRect = rightCap;
    in2.cachedMonitorRect = mon;
    in2.cachedDpi = 120;
    in2.fallbackWorkArea = mon;
    in2.fallbackDpi = 96;
    const ToastAnchorResolved res2 = ResolveToastAnchor(in2);
    Expect(res2.anchorRect.right == rightCap.right && res2.dpi == 120,
           "Cached anchor & DPI survive temporary layout reset");
}

void TestSettingsWindowSmartPlacementAndSavedBounds() {
    const RectI desktopWa{0, 0, 1920, 1032};

    // 1. Right-side popup on 1920x1080 -> Settings opens cleanly to the LEFT with zero overlap.
    {
        SettingsPlacementInput pin{};
        pin.workArea = desktopWa;
        pin.defaultW = 840;
        pin.defaultH = 620;
        pin.minW = 700;
        pin.minH = 520;
        pin.gapPx = 12;
        pin.marginPx = 12;
        pin.hasPopup = true;
        pin.popupRect = RectI{1496, 380, 1896, 1020};
        const auto res = ComputeSettingsWindowRect(pin);
        Expect(!res.usedSavedBounds, "Default placement does not mark usedSavedBounds");
        Expect(res.rect.Width() == 840 && res.rect.Height() == 620, "Full default size fits on 1080p");
        Expect(res.rect.right == pin.popupRect.left - pin.gapPx,
               "Settings opens directly to the left of right-side popup with exact gap");
        Expect(res.rect.left >= desktopWa.left + pin.marginPx, "Settings stays inside left margin");
    }

    // 2. Left-side popup on 1920x1080 -> Settings opens cleanly to the RIGHT with zero overlap.
    {
        SettingsPlacementInput pin{};
        pin.workArea = desktopWa;
        pin.defaultW = 840;
        pin.defaultH = 620;
        pin.minW = 700;
        pin.minH = 520;
        pin.gapPx = 12;
        pin.marginPx = 12;
        pin.hasPopup = true;
        pin.popupRect = RectI{16, 380, 416, 1020};
        const auto res = ComputeSettingsWindowRect(pin);
        Expect(res.rect.left == pin.popupRect.right + pin.gapPx,
               "Settings opens directly to the right of left-side popup with exact gap");
        Expect(res.rect.right <= desktopWa.right - pin.marginPx, "Settings stays inside right margin");
    }

    // 3. Compact laptop screen (1366x720 work area, 400px popup on right) -> narrows cleanly to avoid overlap.
    {
        SettingsPlacementInput pin{};
        pin.workArea = RectI{0, 0, 1366, 720};
        pin.defaultW = 840;
        pin.defaultH = 620;
        pin.minW = 700;
        pin.minH = 520;
        pin.gapPx = 12;
        pin.marginPx = 12;
        pin.hasPopup = true;
        pin.popupRect = RectI{950, 120, 1350, 708};
        // spaceLeft = 950 - 12 - 12 = 926 >= 840, let's test tighter 1240px width where spaceLeft = 800
        pin.workArea = RectI{0, 0, 1240, 720};
        pin.popupRect = RectI{824, 120, 1224, 708}; // spaceLeft = 824 - 12 - 12 = 800 (between minW 700 and 840)
        const auto res = ComputeSettingsWindowRect(pin);
        Expect(res.rect.Width() == 800, "Laptop screen narrows Settings to 800px (>= minW) to avoid overlap");
        Expect(res.rect.right == pin.popupRect.left - pin.gapPx, "Zero overlap with popup on laptop screen");
    }

    // 4. No popup open -> centered in workArea.
    {
        SettingsPlacementInput pin{};
        pin.workArea = desktopWa;
        pin.defaultW = 840;
        pin.defaultH = 620;
        pin.hasPopup = false;
        const auto res = ComputeSettingsWindowRect(pin);
        Expect(res.rect.left == (1920 - 840) / 2 && res.rect.top == (1032 - 620) / 2,
               "Settings centers cleanly when popup is closed");
    }

    // 5. Saved manual bounds on a connected monitor are restored verbatim.
    {
        SettingsPlacementInput pin{};
        pin.workArea = desktopWa;
        pin.defaultW = 840;
        pin.defaultH = 620;
        pin.minW = 700;
        pin.minH = 520;
        pin.hasPopup = true;
        pin.popupRect = RectI{1496, 380, 1896, 1020};
        pin.savedBounds = SettingsWindowBounds{true, 220, 140, 910, 680};
        pin.allWorkAreas = {desktopWa, RectI{1920, 0, 3840, 1040}};
        const auto res = ComputeSettingsWindowRect(pin);
        Expect(res.usedSavedBounds, "Valid saved bounds are restored");
        Expect(res.rect.left == 220 && res.rect.top == 140 &&
               res.rect.Width() == 910 && res.rect.Height() == 680,
               "Saved position and size restored accurately");
    }

    // 6. Saved bounds on a disconnected second monitor fall back to smart side-by-side placement.
    {
        SettingsPlacementInput pin{};
        pin.workArea = desktopWa;
        pin.defaultW = 840;
        pin.defaultH = 620;
        pin.minW = 700;
        pin.minH = 520;
        pin.gapPx = 12;
        pin.marginPx = 12;
        pin.hasPopup = true;
        pin.popupRect = RectI{1496, 380, 1896, 1020};
        pin.savedBounds = SettingsWindowBounds{true, 2300, 150, 900, 650};
        pin.allWorkAreas = {desktopWa};
        const auto res = ComputeSettingsWindowRect(pin);
        Expect(!res.usedSavedBounds, "Disconnected-monitor saved bounds are rejected");
        Expect(res.rect.right == pin.popupRect.left - pin.gapPx,
               "Rejected off-screen bounds fall back to smart side-by-side placement");
    }
}

} // namespace

int main() {
    TestRightAdaptiveThresholds();
    TestDpiScaling();
    TestLeftAndFallbackModes();
    TestSafetyHiding();
    TestPopupPositioning();
    TestTrayClusteringAndJitterStabilization();
    TestMultiMonitorLayoutAndPopup();
    TestAutoHideAndShellFlyoutHelpers();
    TestFullscreenZOrderDetection();
    TestToastPlacementAndAnchorFallback();
    TestSettingsWindowSmartPlacementAndSavedBounds();

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All TaskbarLayoutTests passed.\n";
    return 0;
}
