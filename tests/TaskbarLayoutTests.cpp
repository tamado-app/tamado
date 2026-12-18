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

} // namespace

int main() {
    TestRightAdaptiveThresholds();
    TestDpiScaling();
    TestLeftAndFallbackModes();
    TestSafetyHiding();
    TestPopupPositioning();
    TestTrayClusteringAndJitterStabilization();
    TestMultiMonitorLayoutAndPopup();

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All TaskbarLayoutTests passed.\n";
    return 0;
}
