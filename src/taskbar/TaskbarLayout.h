#pragma once

#include <vector>

#include "app/AppConfig.h"

namespace tamado {

struct RectI {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    int Width() const { return right - left; }
    int Height() const { return bottom - top; }
    bool IsEmpty() const { return Width() <= 0 || Height() <= 0; }
};

enum class CapsuleDensity {
    Hidden,
    UltraCompact,
    Compact,
    Full
};

struct TaskbarGeometry {
    RectI taskbarRect{};
    RectI monitorRect{};
    int dpi = 96;
    int leftOccupiedRightEdge = 0;
    int centerLeftEdge = 0;
    int centerRightEdge = 0;
    int trayLeftEdge = 0;
    bool isLeftAligned = false;
    bool isTaskbarHidden = false;
    bool isFullscreenActive = false;
    bool hasReliableBounds = false;
    uintptr_t taskbarHandle = 0;
    uintptr_t monitorHandle = 0;
    bool isPrimary = true;
};

struct CapsuleLayoutResult {
    bool visible = false;
    CapsuleDensity density = CapsuleDensity::Hidden;
    bool placedOnLeft = false;
    RectI rectPx{};
    int availableWidthDip = 0;
};

int DipToPx(int dip, int dpi);
int PxToDip(int px, int dpi);

CapsuleLayoutResult ComputeCapsuleLayout(
    const TaskbarGeometry& geom,
    PlacementMode mode,
    int marginDip = 8,
    CapsuleDensity previousDensity = CapsuleDensity::Hidden,
    bool previousOnLeft = false,
    bool singleRow = false,
    int extraWidthDip = 0);

int ComputePopupViewportHeight(int contentHeightPx, const RectI& capsuleRect,
                               const RectI& monitorRect, int gapPx);

RectI ComputePopupRect(
    const RectI& capsuleRect,
    const RectI& monitorRect,
    int popupWidthPx,
    int popupHeightPx,
    int gapPx);

// Clusters tray UIA bounds from the right taskbar edge leftward, ignoring
// detached popups/menus and inflated parent containers. Returns taskbarRect.right if none found.
int ComputeTrayClusterLeftEdge(
    const RectI& taskbarRect,
    const std::vector<RectI>& trayRects,
    int dpi);

// Filters out tiny horizontal jitter (e.g. tray chevron animation) while keeping real moves.
CapsuleLayoutResult StabilizeCapsuleLayout(
    const CapsuleLayoutResult& candidate,
    const CapsuleLayoutResult& previous,
    int dpi);

} // namespace tamado
