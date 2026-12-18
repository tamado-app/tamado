#include "audio/KeepAwake.h"

#include <ctime>
#include <windows.h>

namespace tamado {

KeepAwake::~KeepAwake() {
    SetMode(KeepAwakeMode::Off);
}

void KeepAwake::SetMode(KeepAwakeMode mode, int durationMinutes) {
    mode_ = mode;
    if (mode == KeepAwakeMode::Off || durationMinutes <= 0) {
        expiresAtUnixSec_ = 0;
    } else {
        const int64_t now = static_cast<int64_t>(std::time(nullptr));
        expiresAtUnixSec_ = now + static_cast<int64_t>(durationMinutes) * 60;
    }
    EXECUTION_STATE state = ES_CONTINUOUS;
    if (mode == KeepAwakeMode::SystemOnly) {
        state |= ES_SYSTEM_REQUIRED;
    } else if (mode == KeepAwakeMode::DisplayAndSystem) {
        state |= ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED;
    }
    SetThreadExecutionState(state);
}

int KeepAwake::RemainingSeconds(int64_t nowUnixSec) const {
    if (mode_ == KeepAwakeMode::Off || expiresAtUnixSec_ <= 0) return 0;
    const int64_t diff = expiresAtUnixSec_ - nowUnixSec;
    return diff > 0 ? static_cast<int>(diff) : 0;
}

bool KeepAwake::CheckExpiry(int64_t nowUnixSec) {
    if (mode_ == KeepAwakeMode::Off || expiresAtUnixSec_ <= 0) return false;
    if (nowUnixSec >= expiresAtUnixSec_) {
        SetMode(KeepAwakeMode::Off);
        return true;
    }
    return false;
}

} // namespace tamado
