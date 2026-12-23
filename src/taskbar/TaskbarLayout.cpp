#include "taskbar/TaskbarLayout.h"

#include <algorithm>

namespace tamado {

namespace {

int ScaleMulDiv(int value, int num, int den) {
    if (den <= 0) return value;
    long long prod = static_cast<long long>(value) * static_cast<long long>(num);
    if (prod >= 0) {
        return static_cast<int>((prod + den / 2) / den);
    }
    return static_cast<int>((prod - den / 2) / den);
}

CapsuleDensity DensityForDip(int availableDip, CapsuleDensity previous) {
    const auto fits = [=](int minimum, CapsuleDensity density) {
        const int hysteresis = previous != CapsuleDensity::Hidden && previous < density ? 10 : 0;
        return availableDip >= minimum + hysteresis;
    };
    if (fits(220, CapsuleDensity::Full)) return CapsuleDensity::Full;
    if (fits(160, CapsuleDensity::Compact)) return CapsuleDensity::Compact;
    if (availableDip >= 110) return CapsuleDensity::UltraCompact;
    return CapsuleDensity::Hidden;
}

int DesiredWidthDip(CapsuleDensity density, int availableDip, int extraWidthDip) {
    const int extra = std::max(0, extraWidthDip);
    switch (density) {
    case CapsuleDensity::Full:
        return std::min(availableDip, 240 + extra);
    case CapsuleDensity::Compact:
        return std::min(availableDip, 175 + extra);
    case CapsuleDensity::UltraCompact:
        return std::min(availableDip, 120 + extra);
    case CapsuleDensity::Hidden:
    default:
        return 0;
    }
}

CapsuleLayoutResult BuildZoneResult(
    const TaskbarGeometry& geom,
    int zoneLeftPx,
    int zoneRightPx,
    bool alignLeft,
    bool placedOnLeft,
    CapsuleDensity previous,
    bool singleRow,
    int extraWidthDip) {
    CapsuleLayoutResult result;
    const int availPx = zoneRightPx - zoneLeftPx;
    if (availPx <= 0) {
        return result;
    }

    const int availDip = PxToDip(availPx, geom.dpi);
    const CapsuleDensity density = DensityForDip(availDip, previous);
    result.availableWidthDip = availDip;
    if (density == CapsuleDensity::Hidden) {
        return result;
    }

    const int widthDip = singleRow && density == CapsuleDensity::Full
        ? std::min(availDip, 440 + std::max(0, extraWidthDip))
        : DesiredWidthDip(density, availDip, extraWidthDip);
    const int widthPx = std::min(availPx, DipToPx(widthDip, geom.dpi));
    if (widthPx <= 0) {
        return result;
    }

    // Tighter vertical margin (2 DIP instead of 4 DIP) gives the capsule 44 DIP of height on a 48 DIP Win11 taskbar.
    const int vPadPx = DipToPx(2, geom.dpi);
    int top = geom.taskbarRect.top + vPadPx;
    int bottom = geom.taskbarRect.bottom - vPadPx;
    if (bottom - top < 16) {
        top = geom.taskbarRect.top + 1;
        bottom = geom.taskbarRect.bottom - 1;
    }
    if (bottom <= top) {
        return result;
    }

    const int left = alignLeft ? zoneLeftPx : (zoneRightPx - widthPx);
    const int right = left + widthPx;

    result.visible = true;
    result.density = density;
    result.placedOnLeft = placedOnLeft;
    result.rectPx = RectI{left, top, right, bottom};
    return result;
}

} // namespace

int DipToPx(int dip, int dpi) {
    const int safeDpi = dpi > 0 ? dpi : 96;
    return ScaleMulDiv(dip, safeDpi, 96);
}

int PxToDip(int px, int dpi) {
    const int safeDpi = dpi > 0 ? dpi : 96;
    return ScaleMulDiv(px, 96, safeDpi);
}

CapsuleLayoutResult ComputeCapsuleLayout(
    const TaskbarGeometry& geom,
    PlacementMode mode,
    int marginDip,
    CapsuleDensity previousDensity,
    bool previousOnLeft,
    bool singleRow,
    int extraWidthDip) {
    CapsuleLayoutResult hidden;
    if (geom.isTaskbarHidden || geom.isFullscreenActive || !geom.hasReliableBounds) {
        return hidden;
    }
    if (geom.taskbarRect.Width() <= 0 || geom.taskbarRect.Height() <= 4) {
        return hidden;
    }

    const int marginPx = DipToPx(std::max(0, marginDip), geom.dpi);
    const int rightZoneLeft = geom.centerRightEdge + marginPx;
    const int rightZoneRight = geom.trayLeftEdge - marginPx;

    const int leftBase = std::max(geom.taskbarRect.left, geom.leftOccupiedRightEdge);
    const int leftZoneLeft = leftBase + marginPx;
    const int leftZoneRight = geom.centerLeftEdge - marginPx;

    if (mode == PlacementMode::RightAdaptive) {
        return BuildZoneResult(geom, rightZoneLeft, rightZoneRight, false, false,
                               previousOnLeft ? CapsuleDensity::Hidden : previousDensity, singleRow, extraWidthDip);
    }

    if (mode == PlacementMode::LeftCorner) {
        if (geom.isLeftAligned) {
            return hidden;
        }
        return BuildZoneResult(geom, leftZoneLeft, leftZoneRight, true, true,
                               previousOnLeft ? previousDensity : CapsuleDensity::Hidden, singleRow, extraWidthDip);
    }

    // RightWithLeftFallback
    CapsuleLayoutResult rightRes = BuildZoneResult(geom, rightZoneLeft, rightZoneRight, false, false,
                               previousOnLeft ? CapsuleDensity::Hidden : previousDensity, singleRow, extraWidthDip);
    if (rightRes.visible) {
        return rightRes;
    }
    if (!geom.isLeftAligned) {
        CapsuleLayoutResult leftRes = BuildZoneResult(geom, leftZoneLeft, leftZoneRight, true, true,
                               previousOnLeft ? previousDensity : CapsuleDensity::Hidden, singleRow, extraWidthDip);
        if (leftRes.visible) {
            return leftRes;
        }
    }
    return hidden;
}

namespace {

// A classic taskbar (StartAllBack / ExplorerPatcher) can be docked at the top: the panel then opens
// below the capsule. Windows 11's own taskbar is always at the bottom, so nothing changes there.
bool CapsuleInUpperHalf(const RectI& capsuleRect, const RectI& monitorRect) {
    if (monitorRect.IsEmpty() || capsuleRect.IsEmpty()) return false;
    return (capsuleRect.top + capsuleRect.bottom) / 2 < (monitorRect.top + monitorRect.bottom) / 2;
}

} // namespace

int ComputePopupViewportHeight(int contentHeightPx, const RectI& capsuleRect,
                               const RectI& monitorRect, int gapPx) {
    if (monitorRect.IsEmpty()) return std::max(1, contentHeightPx);
    const int gap = std::max(0, gapPx);
    const int onMonitor = std::max(1, monitorRect.Height() - 3 * gap);
    const int room = CapsuleInUpperHalf(capsuleRect, monitorRect)
        ? monitorRect.bottom - capsuleRect.bottom - 2 * gap
        : capsuleRect.top - monitorRect.top - 2 * gap;
    const int available = room > 0 ? std::min(onMonitor, room) : onMonitor;
    return std::clamp(contentHeightPx, 1, available);
}

RectI ComputePopupRect(
    const RectI& capsuleRect,
    const RectI& monitorRect,
    int popupWidthPx,
    int popupHeightPx,
    int gapPx) {
    const int w = std::max(1, popupWidthPx);
    const int h = std::max(1, popupHeightPx);
    const int gap = std::max(0, gapPx);

    const int capsuleCenterX = (capsuleRect.left + capsuleRect.right) / 2;
    int left = capsuleCenterX - w / 2;
    int bottom = capsuleRect.top - gap;
    int top = bottom - h;
    if (CapsuleInUpperHalf(capsuleRect, monitorRect)) {
        top = capsuleRect.bottom + gap;
        bottom = top + h;
    }

    const int minLeft = monitorRect.left + gap;
    const int maxRight = monitorRect.right - gap;
    if (left + w > maxRight) {
        left = maxRight - w;
    }
    if (left < minLeft) {
        left = minLeft;
    }

    const int minTop = monitorRect.top + gap;
    if (top < minTop) {
        top = minTop;
        bottom = top + h;
    }

    // Hard clamp into the monitor: a stale capsule rect (taskbar moved to another monitor, a DPI
    // change in flight) must never push the panel past the monitor's bottom edge.
    const int maxBottom = monitorRect.bottom - gap;
    if (!monitorRect.IsEmpty() && bottom > maxBottom) {
        bottom = maxBottom;
        top = std::max(minTop, bottom - h);
    }

    return RectI{left, top, left + w, bottom};
}

int ComputeTrayClusterLeftEdge(
    const RectI& taskbarRect,
    const std::vector<RectI>& trayRects,
    int dpi) {
    const int tbWidth = taskbarRect.Width();
    if (tbWidth <= 0 || trayRects.empty()) {
        return taskbarRect.right;
    }

    const int vSlack = DipToPx(6, dpi);
    const int minRightHalf = taskbarRect.left + tbWidth / 2;
    const int leafMaxWidth = DipToPx(160, dpi);
    const int containerMaxWidth = std::max(leafMaxWidth, tbWidth * 45 / 100);
    const int maxAnchorGap = DipToPx(96, dpi);
    const int maxClusterGap = DipToPx(44, dpi);

    auto clusterWithMaxWidth = [&](int maxWidth) -> int {
        std::vector<RectI> candidates;
        candidates.reserve(trayRects.size());
        for (const auto& r : trayRects) {
            const int w = r.Width();
            const int h = r.Height();
            if (w <= 2 || h <= 2 || w > maxWidth) continue;
            if (r.top < taskbarRect.top - vSlack || r.bottom > taskbarRect.bottom + vSlack) continue;
            if (r.left < minRightHalf || r.right > taskbarRect.right + vSlack) continue;
            candidates.push_back(r);
        }
        if (candidates.empty()) return taskbarRect.right;

        std::sort(candidates.begin(), candidates.end(), [](const RectI& a, const RectI& b) {
            if (a.right != b.right) return a.right > b.right;
            return a.left > b.left;
        });

        // The tray cluster must be anchored near the right edge of the taskbar.
        if (taskbarRect.right - candidates.front().right > maxAnchorGap) {
            return taskbarRect.right;
        }

        int trayLeft = candidates.front().left;
        for (const auto& r : candidates) {
            if (r.right >= trayLeft - maxClusterGap) {
                trayLeft = std::min(trayLeft, r.left);
            }
        }
        return trayLeft;
    };

    // Prefer individual tray icons/clock/chevron so an inflated container cannot pull trayLeft away.
    const int leafEdge = clusterWithMaxWidth(leafMaxWidth);
    if (leafEdge < taskbarRect.right) {
        return leafEdge;
    }
    return clusterWithMaxWidth(containerMaxWidth);
}

CapsuleLayoutResult StabilizeCapsuleLayout(
    const CapsuleLayoutResult& candidate,
    const CapsuleLayoutResult& previous,
    int dpi) {
    if (!candidate.visible || !previous.visible) return candidate;
    if (candidate.density != previous.density || candidate.placedOnLeft != previous.placedOnLeft) {
        return candidate;
    }
    if (candidate.rectPx.Width() != previous.rectPx.Width() ||
        candidate.rectPx.Height() != previous.rectPx.Height() ||
        candidate.rectPx.top != previous.rectPx.top) {
        return candidate;
    }
    const int jitterPx = DipToPx(6, dpi);
    if (std::abs(candidate.rectPx.left - previous.rectPx.left) <= jitterPx) {
        CapsuleLayoutResult stabilized = candidate;
        stabilized.rectPx = previous.rectPx;
        return stabilized;
    }
    return candidate;
}

bool ComputeClassicTaskbarEdges(const ClassicTaskbarParts& parts, int dpi, TaskbarGeometry& geom) {
    const RectI& tb = parts.taskbar;
    // Early start: Explorer has created the windows but not laid them out yet.
    if (tb.IsEmpty() || parts.taskList.IsEmpty()) return false;
    // The capsule lives inside a horizontal bar; a classic taskbar docked left / right has no room for it.
    if (tb.Height() > tb.Width()) return false;

    int trayLeft = tb.right;
    if (!parts.tray.IsEmpty()) {
        trayLeft = std::clamp(parts.tray.left, tb.left, tb.right);
    } else if (parts.isPrimary) {
        return false;  // the primary classic taskbar always has its notification area
    }

    const int slack = DipToPx(6, dpi);
    int centerLeft = parts.taskList.left;
    int centerRight = parts.taskList.left;
    bool anyButton = false;
    for (const auto& r : parts.buttons) {
        if (r.Width() <= 2 || r.Height() <= 2) continue;
        if (r.left < parts.taskList.left - slack || r.right > parts.taskList.right + slack) continue;
        if (r.top < tb.top - slack || r.bottom > tb.bottom + slack) continue;
        if (r.right > trayLeft) continue;
        if (!anyButton) {
            centerLeft = r.left;
            centerRight = r.right;
            anyButton = true;
        } else {
            centerLeft = std::min(centerLeft, r.left);
            centerRight = std::max(centerRight, r.right);
        }
    }
    centerLeft = std::max(centerLeft, tb.left);
    if (centerRight > trayLeft) return false;

    geom.leftOccupiedRightEdge = tb.left;
    geom.centerLeftEdge = centerLeft;
    geom.centerRightEdge = centerRight;
    geom.trayLeftEdge = trayLeft;
    geom.isLeftAligned = true;  // the Start button sits at the left edge of a classic taskbar
    geom.hasReliableBounds = true;
    return true;
}

int HiddenCapsuleRetryIntervalMs(int failedAttempts) {
    return failedAttempts < 10 ? 300 : 2000;
}

AutoHideStepResult EvaluateAutoHideStep(
    const RectI& taskbarRect,
    const RectI& monitorRect,
    int dpi,
    int prevVisibleHeightPx,
    const TaskbarGeometry& lastVisibleGeom,
    const CapsuleLayoutResult& lastVisibleLayout) {
    AutoHideStepResult res{};
    const int visH = std::min(taskbarRect.bottom, monitorRect.bottom) -
                     std::max(taskbarRect.top, monitorRect.top);
    const int visW = std::min(taskbarRect.right, monitorRect.right) -
                     std::max(taskbarRect.left, monitorRect.left);
    const int tbH = taskbarRect.Height();
    res.visibleHeightPx = std::max(0, visH);

    if (visH <= 6 || visW <= 6) {
        res.action = AutoHideAction::HideNow;
        res.settled = true;
        return res;
    }

    // As soon as the taskbar starts sliding away from its extended height, hide immediately
    // instead of letting the capsule float in mid-air until the last 6 px of the animation.
    if (prevVisibleHeightPx > 0 && visH < prevVisibleHeightPx - 2 && tbH > 0 && visH < tbH - 2) {
        res.action = AutoHideAction::HideNow;
        res.settled = false;
        return res;
    }

    res.settled = (tbH > 0 && visH >= tbH - 2);
    res.slidingIn = !res.settled;

    const bool sameMonitor =
        lastVisibleGeom.monitorRect.left == monitorRect.left &&
        lastVisibleGeom.monitorRect.top == monitorRect.top &&
        lastVisibleGeom.monitorRect.right == monitorRect.right &&
        lastVisibleGeom.monitorRect.bottom == monitorRect.bottom;
    const bool sameSpan =
        !lastVisibleGeom.taskbarRect.IsEmpty() &&
        lastVisibleGeom.taskbarRect.left == taskbarRect.left &&
        lastVisibleGeom.taskbarRect.right == taskbarRect.right;

    if (lastVisibleLayout.visible && sameMonitor && sameSpan && lastVisibleGeom.dpi == dpi) {
        res.action = AutoHideAction::ShowCached;
        res.shiftedLayout = lastVisibleLayout;
        const int dy = taskbarRect.top - lastVisibleGeom.taskbarRect.top;
        res.shiftedLayout.rectPx.top += dy;
        res.shiftedLayout.rectPx.bottom += dy;
        return res;
    }

    res.action = AutoHideAction::NeedFullLayout;
    return res;
}

bool ShouldClosePopupOnLayout(
    bool hasActiveSlot,
    bool layoutVisible,
    bool taskbarHidden,
    bool fullscreenActive) {
    if (!hasActiveSlot || fullscreenActive) return true;
    if (!layoutVisible && !taskbarHidden) return true;
    return false;
}

bool IsShellFlyoutClassName(std::wstring_view className) {
    return className == L"Windows.UI.Core.CoreWindow" ||
           className == L"ControlCenter" ||
           className == L"Xaml_WindowedPopupClass" ||
           className == L"TopLevelWindowForOverflowXamlIsland" ||
           className == L"XamlExplorerHostIslandWindow";
}

FullscreenStepResult ClassifyFullscreenZOrderStep(
    const FullscreenZOrderWindow& win,
    const RectI& monitorRect) {
    if (win.isDesktop) {
        return FullscreenStepResult::NotFullscreen;
    }
    if (win.ignored || win.visibleRect.IsEmpty() || monitorRect.IsEmpty()) {
        return FullscreenStepResult::Continue;
    }
    const bool covers =
        win.visibleRect.left <= monitorRect.left &&
        win.visibleRect.top <= monitorRect.top &&
        win.visibleRect.right >= monitorRect.right &&
        win.visibleRect.bottom >= monitorRect.bottom;
    if (covers) {
        return FullscreenStepResult::Fullscreen;
    }
    // Small floating always-on-top windows (e.g. Snipping Tool capture bar, PiP) must not mask
    // an F11 / borderless fullscreen app directly underneath them.
    if (win.isTopmost) {
        return FullscreenStepResult::Continue;
    }
    // A normal non-topmost non-fullscreen window is visible in front (e.g. Alt+Tab to Notepad).
    return FullscreenStepResult::NotFullscreen;
}

bool EvaluateFullscreenZOrder(
    const std::vector<FullscreenZOrderWindow>& topDownWindows,
    const RectI& monitorRect) {
    for (const auto& win : topDownWindows) {
        const FullscreenStepResult step = ClassifyFullscreenZOrderStep(win, monitorRect);
        if (step == FullscreenStepResult::Fullscreen) return true;
        if (step == FullscreenStepResult::NotFullscreen) return false;
    }
    return false;
}

} // namespace tamado
