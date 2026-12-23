#pragma once

#include <cstddef>
#include <cstdint>

namespace tamado {

// Why Tamado's background work is paused. Any reason closes the gate; the last one cleared opens it.
enum class PauseReason : uint32_t {
    Suspended = 1u << 0,     // PBT_APMSUSPEND (sleep / hibernate / Modern Standby entry)
    DisplayOff = 1u << 1,    // GUID_CONSOLE_DISPLAY_STATE = off (Modern Standby keeps running with the screen off)
    Locked = 1u << 2,        // WTS_SESSION_LOCK (Win + L)
    Disconnected = 1u << 3,  // WTS_*_DISCONNECT (a closed RDP window, fast user switching)
};

class ActivityGate {
public:
    // Returns true only when the overall paused / running state flipped.
    bool Set(PauseReason reason, bool on);
    bool IsPaused() const { return reasons_ != 0; }
    bool Has(PauseReason reason) const { return (reasons_ & static_cast<uint32_t>(reason)) != 0; }
    uint32_t Reasons() const { return reasons_; }

private:
    uint32_t reasons_ = 0;
};

// WM_WTSSESSION_CHANGE codes (winuser.h) turned into gate changes.
struct SessionEventEffect {
    bool touchesLock = false;
    bool locked = false;
    bool touchesConnection = false;
    bool disconnected = false;
    bool clearsDisplayOff = false;   // a remote user is looking at the session: the PC's dark monitor is irrelevant
    bool refreshRenderMode = false;  // console <-> remote: re-evaluate the flat RDP rendering
};
SessionEventEffect MapSessionEvent(uint32_t wtsCode);

// GUID_CONSOLE_DISPLAY_STATE payload: 0 = off, 1 = on, 2 = dimmed. A remote session ignores it:
// the PC's own monitor going dark says nothing about the screen the remote user is looking at.
bool DisplayStateMeansOff(uint32_t state, bool remoteSession);

// After resume / unlock / reconnect the taskbar handles are re-read and DWM attributes reapplied at
// these delays from the moment the gate opened (ms). The last step ends the sequence (timer stopped).
inline constexpr uint32_t kRecoveryDelaysMs[] = {400, 1500, 5000};
inline constexpr size_t kRecoverySteps = sizeof(kRecoveryDelaysMs) / sizeof(kRecoveryDelaysMs[0]);
// Delay of recovery step `step` counted from the previous step (step 0: from the gate opening).
uint32_t RecoveryStepDelayMs(size_t step);

// Resolution / monitor / scale changes are applied only once the display configuration settles,
// so a game switching modes never sees Tamado windows re-shown or re-created in the middle of it.
inline constexpr uint32_t kDisplaySettleMs = 700;

} // namespace tamado
