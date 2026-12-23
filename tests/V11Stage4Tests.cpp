// Tamado v1.1, Stage 4: OS lifecycle gate (sleep / screen off / Win + L / RDP), classic taskbar geometry
// (StartAllBack / ExplorerPatcher), panel placement clamps, hidden-capsule retry back-off and the
// vendor GPU temperature fallback helpers (AMD ADLX / Intel Level Zero ABI facts).
#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

#include "app/SystemActivity.h"
#include "sensors/SensorMath.h"
#include "sensors/vendor/AdlxMinimal.h"
#include "sensors/vendor/LevelZeroMinimal.h"
#include "taskbar/TaskbarLayout.h"

namespace {

using namespace tamado;

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

void TestActivityGate() {
    ActivityGate gate;
    Expect(!gate.IsPaused(), "gate starts running");
    Expect(gate.Set(PauseReason::Locked, true), "first reason pauses");
    Expect(gate.IsPaused() && gate.Has(PauseReason::Locked), "locked reason recorded");
    Expect(!gate.Set(PauseReason::DisplayOff, true), "second reason does not flip the state");
    Expect(!gate.Set(PauseReason::Locked, false), "clearing one of two reasons keeps the pause");
    Expect(gate.IsPaused(), "still paused by the dark screen");
    Expect(gate.Set(PauseReason::DisplayOff, false), "last reason cleared resumes");
    Expect(!gate.IsPaused() && gate.Reasons() == 0, "running with no reasons");
    Expect(!gate.Set(PauseReason::Suspended, false), "clearing an absent reason changes nothing");
    // Resume from sleep while the lock screen is still up: polling waits for the unlock.
    gate.Set(PauseReason::Suspended, true);
    gate.Set(PauseReason::Locked, true);
    Expect(!gate.Set(PauseReason::Suspended, false), "resume while locked stays paused");
    Expect(gate.Set(PauseReason::Locked, false), "unlock after resume runs again");
}

void TestSessionEvents() {
    const auto lock = MapSessionEvent(0x7);
    Expect(lock.touchesLock && lock.locked && !lock.touchesConnection, "WTS_SESSION_LOCK locks");
    const auto unlock = MapSessionEvent(0x8);
    Expect(unlock.touchesLock && !unlock.locked, "WTS_SESSION_UNLOCK unlocks");
    const auto rdpIn = MapSessionEvent(0x3);
    Expect(rdpIn.touchesConnection && !rdpIn.disconnected && rdpIn.refreshRenderMode, "WTS_REMOTE_CONNECT reconnects + render mode");
    Expect(rdpIn.clearsDisplayOff && !MapSessionEvent(0x1).clearsDisplayOff && !MapSessionEvent(0x4).clearsDisplayOff,
           "only an RDP logon overrides the dark monitor");
    {
        // The screen timed out and the session was locked, then the user connects over RDP and unlocks.
        ActivityGate gate;
        gate.Set(PauseReason::DisplayOff, true);
        gate.Set(PauseReason::Locked, true);
        for (const uint32_t code : {0x3u, 0x8u}) {
            const auto e = MapSessionEvent(code);
            if (e.touchesLock) gate.Set(PauseReason::Locked, e.locked);
            if (e.clearsDisplayOff) gate.Set(PauseReason::DisplayOff, false);
            if (e.touchesConnection) gate.Set(PauseReason::Disconnected, e.disconnected);
        }
        Expect(!gate.IsPaused(), "RDP after the screen went dark: nothing stays paused");
    }
    const auto rdpOut = MapSessionEvent(0x4);
    Expect(rdpOut.touchesConnection && rdpOut.disconnected && rdpOut.refreshRenderMode, "WTS_REMOTE_DISCONNECT pauses");
    const auto consoleIn = MapSessionEvent(0x1);
    Expect(consoleIn.touchesConnection && !consoleIn.disconnected && consoleIn.refreshRenderMode, "WTS_CONSOLE_CONNECT back to glass");
    const auto consoleOut = MapSessionEvent(0x2);
    Expect(consoleOut.disconnected, "WTS_CONSOLE_DISCONNECT pauses");
    const auto logon = MapSessionEvent(0x5);
    Expect(!logon.touchesLock && !logon.touchesConnection && !logon.refreshRenderMode, "logon changes nothing");

    Expect(DisplayStateMeansOff(0, false), "console display off pauses");
    Expect(!DisplayStateMeansOff(1, false) && !DisplayStateMeansOff(2, false), "on and dimmed keep running");
    Expect(!DisplayStateMeansOff(0, true), "the PC's own dark monitor does not pause an RDP session");

    uint32_t total = 0;
    for (size_t i = 0; i < kRecoverySteps; ++i) total += RecoveryStepDelayMs(i);
    Expect(RecoveryStepDelayMs(0) >= 300 && RecoveryStepDelayMs(0) <= 500, "DWM reapplied 300-500 ms after unlock");
    Expect(total == kRecoveryDelaysMs[kRecoverySteps - 1] && total <= 5000, "recovery retries end within 5 s");
    Expect(RecoveryStepDelayMs(kRecoverySteps) == 0, "no step past the schedule");
    Expect(kDisplaySettleMs >= 500 && kDisplaySettleMs <= 1000, "display settle within 500-1000 ms");
}

// 1920x1080 at 100%: classic taskbar 40 px high at the bottom.
ClassicTaskbarParts ClassicPrimary() {
    ClassicTaskbarParts p;
    p.taskbar = RectI{0, 1040, 1920, 1080};
    p.tray = RectI{1700, 1040, 1920, 1080};
    p.taskList = RectI{100, 1040, 1690, 1080};
    p.buttons = {RectI{100, 1042, 160, 1078}, RectI{160, 1042, 220, 1078}, RectI{220, 1042, 280, 1078}};
    p.isPrimary = true;
    return p;
}

void TestClassicTaskbar() {
    TaskbarGeometry g;
    g.taskbarRect = RectI{0, 1040, 1920, 1080};
    g.monitorRect = RectI{0, 0, 1920, 1080};
    g.dpi = 96;
    Expect(ComputeClassicTaskbarEdges(ClassicPrimary(), 96, g), "classic primary geometry is reliable");
    Expect(g.hasReliableBounds && g.trayLeftEdge == 1700, "tray edge = TrayNotifyWnd left");
    Expect(g.centerLeftEdge == 100 && g.centerRightEdge == 280, "buttons span 100..280");
    Expect(g.isLeftAligned && g.leftOccupiedRightEdge == 0, "classic taskbar is left aligned");

    const CapsuleLayoutResult layout = ComputeCapsuleLayout(g, PlacementMode::RightAdaptive);
    Expect(layout.visible && layout.rectPx.right <= 1700 - 8 && layout.rectPx.left >= 280 + 8,
           "capsule fits between the buttons and the tray");

    // No open windows: the zone starts right after the task list's left edge.
    auto empty = ClassicPrimary();
    empty.buttons.clear();
    TaskbarGeometry ge = g;
    Expect(ComputeClassicTaskbarEdges(empty, 96, ge) && ge.centerRightEdge == 100, "empty task list anchors at its left");

    // Buttons outside the task list (a toolbar, the Start button) and degenerate rects are ignored.
    auto noisy = ClassicPrimary();
    noisy.buttons.push_back(RectI{0, 1040, 48, 1080});      // Start, left of the task list
    noisy.buttons.push_back(RectI{300, 1042, 300, 1078});   // zero width
    noisy.buttons.push_back(RectI{400, 900, 460, 960});     // floating above the bar (thumbnail)
    TaskbarGeometry gn = g;
    Expect(ComputeClassicTaskbarEdges(noisy, 96, gn) && gn.centerLeftEdge == 100 && gn.centerRightEdge == 280,
           "noise outside the task list is filtered");

    auto early = ClassicPrimary();
    early.taskList = RectI{};
    TaskbarGeometry gEarly = g;
    gEarly.hasReliableBounds = false;
    Expect(!ComputeClassicTaskbarEdges(early, 96, gEarly) && !gEarly.hasReliableBounds, "early start (empty rects) is retried");

    auto noTray = ClassicPrimary();
    noTray.tray = RectI{};
    TaskbarGeometry gNoTray = g;
    Expect(!ComputeClassicTaskbarEdges(noTray, 96, gNoTray), "primary without its tray is not trusted");

    auto vertical = ClassicPrimary();
    vertical.taskbar = RectI{0, 0, 60, 1080};
    vertical.taskList = RectI{0, 60, 60, 900};
    vertical.tray = RectI{0, 900, 60, 1080};
    TaskbarGeometry gv = g;
    Expect(!ComputeClassicTaskbarEdges(vertical, 96, gv), "vertical taskbar has no room for the capsule");

    auto secondary = ClassicPrimary();
    secondary.isPrimary = false;
    secondary.tray = RectI{};
    TaskbarGeometry gs = g;
    Expect(ComputeClassicTaskbarEdges(secondary, 96, gs) && gs.trayLeftEdge == 1920, "secondary without clock uses the right edge");

    auto full = ClassicPrimary();
    full.buttons.push_back(RectI{1650, 1042, 1710, 1078});  // overlaps the tray
    TaskbarGeometry gf = g;
    Expect(ComputeClassicTaskbarEdges(full, 96, gf) && gf.centerRightEdge == 280, "a button under the tray is ignored");

    Expect(HiddenCapsuleRetryIntervalMs(0) == 300 && HiddenCapsuleRetryIntervalMs(9) == 300,
           "first seconds: watchdog pace");
    Expect(HiddenCapsuleRetryIntervalMs(10) == 2000 && HiddenCapsuleRetryIntervalMs(500) == 2000,
           "then every 2 s, never a UIA scan per tick");
}

void TestPopupPlacement() {
    const RectI monitor{0, 0, 1920, 1080};
    // Windows 11 bottom taskbar: unchanged, the panel opens above the capsule.
    const RectI bottomCapsule{1400, 1034, 1640, 1078};
    const RectI above = ComputePopupRect(bottomCapsule, monitor, 380, 600, 8);
    Expect(above.bottom == 1034 - 8 && above.top == 1034 - 8 - 600, "bottom taskbar: panel above the capsule");

    // Classic taskbar docked at the top: the panel opens below the capsule.
    const RectI topCapsule{1400, 2, 1640, 46};
    const RectI below = ComputePopupRect(topCapsule, monitor, 380, 600, 8);
    Expect(below.top == 46 + 8 && below.bottom == 46 + 8 + 600, "top taskbar: panel below the capsule");
    const int vh = ComputePopupViewportHeight(2000, topCapsule, monitor, 8);
    Expect(vh <= 1080 - 46 - 16 && vh > 900, "top taskbar: viewport uses the room below");

    // Stale capsule rect from another (taller) monitor: the panel is clamped inside this monitor.
    const RectI stale{1400, 1500, 1640, 1544};
    const RectI clamped = ComputePopupRect(stale, monitor, 380, 600, 8);
    Expect(clamped.bottom <= 1080 - 8 && clamped.top >= 8, "stale anchor clamped into the monitor");
    const RectI huge = ComputePopupRect(bottomCapsule, monitor, 380, 1500, 8);
    Expect(huge.top >= 8, "oversized panel never leaves the top edge");
}

void TestGpuVendorHelpers() {
    const std::vector<uint32_t> amdOnly{kPciVendorAmd};
    const auto a = DetectGpuVendors(amdOnly);
    Expect(a.amd && !a.intel, "AMD adapter -> ADLX only");
    const std::vector<uint32_t> hybrid{kPciVendorIntel, 0x10DE};
    const auto h = DetectGpuVendors(hybrid);
    Expect(!h.amd && h.intel, "Intel + NVIDIA -> Level Zero only (NVML handles NVIDIA)");
    const std::vector<uint32_t> none{0x1414};  // Microsoft Basic Render
    const auto n = DetectGpuVendors(none);
    Expect(!n.amd && !n.intel, "no vendor library without such hardware");

    using adlx_min::AdlxMakeFullVersion;
    const uint64_t header = adlx_min::kAdlxHeaderFullVersion;
    Expect(header == ((2ull << 48) | 125ull), "ADLX header version 2.0.0.125");
    Expect(ChooseAdlxRequestVersion(0, header) == header, "unknown driver version -> header version");
    Expect(ChooseAdlxRequestVersion(AdlxMakeFullVersion(1, 4, 0, 0), header) == AdlxMakeFullVersion(1, 4, 0, 0),
           "older driver ADLX -> its own version");
    Expect(ChooseAdlxRequestVersion(AdlxMakeFullVersion(3, 0, 0, 0), header) == header, "newer driver -> our version");

    Expect(VendorTempToCelsius(40.4) == 40 && VendorTempToCelsius(40.5) == 41, "rounding to whole degrees");
    Expect(VendorTempToCelsius(0.0) == -1 && VendorTempToCelsius(150.0) == -1, "implausible readings dropped");
    Expect(VendorTempToCelsius(-5.0) == -1, "negative readings dropped");

    // Level Zero ABI: zes_temp_properties_t layout as compiled by the SDK on x64.
    static_assert(sizeof(ze_min::zes_temp_properties_t) == 48, "zes_temp_properties_t size");
    static_assert(offsetof(ze_min::zes_temp_properties_t, pNext) == 8, "pNext offset");
    static_assert(offsetof(ze_min::zes_temp_properties_t, type) == 16, "type offset");
    static_assert(offsetof(ze_min::zes_temp_properties_t, subdeviceId) == 24, "subdeviceId offset");
    static_assert(offsetof(ze_min::zes_temp_properties_t, maxTemperature) == 32, "maxTemperature offset");
    static_assert(sizeof(ze_min::ze_result_t) == 4 && sizeof(adlx_min::ADLX_RESULT) == 4, "result enums are 32-bit");
    static_assert(sizeof(adlx_min::adlx_bool) == 1, "ADLX C++ adlx_bool is bool");
}

} // namespace

int main() {
    TestActivityGate();
    TestSessionEvents();
    TestClassicTaskbar();
    TestPopupPlacement();
    TestGpuVendorHelpers();
    if (g_failures == 0) {
        std::cout << "V11Stage4Tests: all checks passed\n";
        return 0;
    }
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
}
