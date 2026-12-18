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

int ComputePopupViewportHeight(int contentHeightPx, const RectI& capsuleRect,
                               const RectI& monitorRect, int gapPx) {
    if (monitorRect.IsEmpty()) return std::max(1, contentHeightPx);
    const int gap = std::max(0, gapPx);
    const int onMonitor = std::max(1, monitorRect.Height() - 3 * gap);
    const int aboveCapsule = capsuleRect.top - monitorRect.top - 2 * gap;
    const int available = aboveCapsule > 0 ? std::min(onMonitor, aboveCapsule) : onMonitor;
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

} // namespace tamado
