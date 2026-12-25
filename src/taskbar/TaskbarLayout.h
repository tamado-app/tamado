#pragma once

#include <string_view>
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
    bool isClassicTaskbar = false;  // no XAML bridge: StartAllBack / ExplorerPatcher "Windows 10" taskbar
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

// Win32 window geometry of a classic taskbar (StartAllBack / ExplorerPatcher "Windows 10" style):
// no XAML bridge, so the tray is the TrayNotifyWnd window and the app buttons live in MSTaskListWClass.
struct ClassicTaskbarParts {
    RectI taskbar{};
    RectI tray{};                // TrayNotifyWnd (primary) or the clock (secondary); empty = none
    RectI taskList{};            // MSTaskListWClass
    std::vector<RectI> buttons;  // UI Automation bounds of the app buttons inside the task list
    bool isPrimary = true;
};

// Fills the edge fields of `geom` and sets hasReliableBounds. Returns false (geometry untouched) while
// Explorer is still starting (empty rects), for a vertical taskbar, or when the buttons reach the tray.
bool ComputeClassicTaskbarEdges(const ClassicTaskbarParts& parts, int dpi, TaskbarGeometry& geom);

// A capsule that could not be placed is retried at the watchdog pace for the first few seconds
// (a one-frame UI Automation miss must recover at once), then every 2 s instead of every 300 ms.
int HiddenCapsuleRetryIntervalMs(int failedAttempts);

enum class AutoHideAction {
    HideNow,        // taskbar hidden or sliding away: hide capsule immediately (keep popup open)
    ShowCached,     // taskbar visible/sliding in with matching cached geometry: show/shift immediately
    NeedFullLayout  // taskbar visible without matching cached layout: run full UIA layout
};

struct AutoHideStepResult {
    AutoHideAction action = AutoHideAction::NeedFullLayout;
    int visibleHeightPx = 0;
    bool slidingIn = false;
    bool settled = false;
    CapsuleLayoutResult shiftedLayout{};
};

// Fast pure state step for auto-hide taskbars (no UIA calls).
AutoHideStepResult EvaluateAutoHideStep(
    const RectI& taskbarRect,
    const RectI& monitorRect,
    int dpi,
    int prevVisibleHeightPx,
    const TaskbarGeometry& lastVisibleGeom,
    const CapsuleLayoutResult& lastVisibleLayout);

// Whether an open PopupWindow should be closed after a layout update.
// Auto-hiding the taskbar while the user moves the pointer up into the popup must NOT close the popup.
bool ShouldClosePopupOnLayout(
    bool hasActiveSlot,
    bool layoutVisible,
    bool taskbarHidden,
    bool fullscreenActive);

// Windows 11 shell flyout classes (Quick Settings / Control Center, Notification Center, Start, Tray overflow)
// that can re-assert Shell_TrayWnd above the capsule during their close animation.
bool IsShellFlyoutClassName(std::wstring_view className);

struct FullscreenZOrderWindow {
    RectI visibleRect{};
    bool isDesktop = false;   // Progman or WorkerW hosting SHELLDLL_DefView (handles Win+D)
    bool isTopmost = false;   // WS_EX_TOPMOST (e.g. small floating toolbar / PiP vs fullscreen game)
    bool ignored = false;     // taskbar, own process, toolwindow, shell popup, click-through overlay, tiny
};

enum class FullscreenStepResult {
    Continue,
    Fullscreen,
    NotFullscreen
};

// Pure single-window step in top-down Z-order evaluation for a single monitor.
FullscreenStepResult ClassifyFullscreenZOrderStep(
    const FullscreenZOrderWindow& win,
    const RectI& monitorRect);

// Evaluates a monitor's top-down Z-order window list for fullscreen (F11, video, borderless game).
bool EvaluateFullscreenZOrder(
    const std::vector<FullscreenZOrderWindow>& topDownWindows,
    const RectI& monitorRect);

// Pure placement helper for glass notification toasts anchored above (or below) the capsule.
// Aligns with the capsule edge without shrinking the toast, and clamps strictly inside monitorRect.
RectI ComputeToastRect(
    const RectI& anchorRect,
    const RectI& monitorRect,
    int toastW,
    int toastH,
    int gapPx,
    int marginPx);

struct ToastAnchorInput {
    RectI liveCapsuleRect{};
    RectI lastVisibleCapsuleRect{};
    RectI cachedAnchorRect{};

    RectI liveMonitorRect{};
    RectI liveTaskbarRect{};
    int liveDpi = 0;

    RectI lastVisibleMonitorRect{};
    RectI lastVisibleTaskbarRect{};
    int lastVisibleDpi = 0;

    RectI cachedMonitorRect{};
    int cachedDpi = 0;

    RectI fallbackWorkArea{};
    int fallbackDpi = 96;
};

struct ToastAnchorResolved {
    RectI anchorRect{};
    RectI monitorRect{};
    int dpi = 96;
};

// Resolves a stable anchor rect, usable monitor work area, and DPI for a toast even when
// the capsule is momentarily hidden (auto-hide taskbar, 1-frame UIA glitch, wake recovery).
ToastAnchorResolved ResolveToastAnchor(const ToastAnchorInput& in);

struct SettingsPlacementInput {
    RectI workArea{};
    int defaultW = 840;
    int defaultH = 620;
    int minW = 700;
    int minH = 520;
    int gapPx = 12;
    int marginPx = 12;
    bool hasPopup = false;
    RectI popupRect{};
    SettingsWindowBounds savedBounds{};
    std::vector<RectI> allWorkAreas;
};

struct SettingsPlacementResult {
    RectI rect{};
    bool usedSavedBounds = false;
};

// Computes Settings window placement: restores saved manual bounds if reachable on a connected
// monitor, otherwise places Settings cleanly beside an open PopupWindow without overlap (adapting
// width on laptop screens down to minW), or centers in workArea when no popup is open.
SettingsPlacementResult ComputeSettingsWindowRect(const SettingsPlacementInput& in);

} // namespace tamado
