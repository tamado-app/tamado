#include "app/SystemActivity.h"

namespace tamado {

namespace {

// winuser.h WTS_* session change codes, repeated here so the logic stays testable without windows.h.
constexpr uint32_t kWtsConsoleConnect = 0x1;
constexpr uint32_t kWtsConsoleDisconnect = 0x2;
constexpr uint32_t kWtsRemoteConnect = 0x3;
constexpr uint32_t kWtsRemoteDisconnect = 0x4;
constexpr uint32_t kWtsSessionLock = 0x7;
constexpr uint32_t kWtsSessionUnlock = 0x8;

} // namespace

bool ActivityGate::Set(PauseReason reason, bool on) {
    const bool wasPaused = IsPaused();
    const uint32_t bit = static_cast<uint32_t>(reason);
    reasons_ = on ? (reasons_ | bit) : (reasons_ & ~bit);
    return wasPaused != IsPaused();
}

SessionEventEffect MapSessionEvent(uint32_t wtsCode) {
    SessionEventEffect e;
    switch (wtsCode) {
    case kWtsSessionLock:
        e.touchesLock = true;
        e.locked = true;
        break;
    case kWtsSessionUnlock:
        e.touchesLock = true;
        e.locked = false;
        break;
    case kWtsConsoleConnect:
    case kWtsRemoteConnect:
        e.touchesConnection = true;
        e.disconnected = false;
        // The screen may have timed out before the RDP logon, and no new display event is guaranteed.
        e.clearsDisplayOff = wtsCode == kWtsRemoteConnect;
        e.refreshRenderMode = true;
        break;
    case kWtsConsoleDisconnect:
    case kWtsRemoteDisconnect:
        e.touchesConnection = true;
        e.disconnected = true;
        e.refreshRenderMode = true;
        break;
    default:
        break;
    }
    return e;
}

bool DisplayStateMeansOff(uint32_t state, bool remoteSession) {
    if (remoteSession) return false;
    return state == 0;
}

uint32_t RecoveryStepDelayMs(size_t step) {
    if (step >= kRecoverySteps) return 0;
    const uint32_t prev = step == 0 ? 0 : kRecoveryDelaysMs[step - 1];
    return kRecoveryDelaysMs[step] - prev;
}

} // namespace tamado
