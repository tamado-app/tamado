#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include "app/I18n.h"

namespace tamado {

enum class KeepAwakeMode {
    Off,
    SystemOnly,
    DisplayAndSystem
};

inline std::wstring FormatKeepAwakeRemaining(int remainingSec, bool showSecondsUnderHour = false) {
    if (remainingSec <= 0) return L"";
    if (showSecondsUnderHour && remainingSec < 3600) {
        const int mins = remainingSec / 60;
        const int secs = remainingSec % 60;
        wchar_t buf[16]{};
        std::swprintf(buf, 16, L"%02d:%02d", mins, secs);
        return buf;
    }
    const int mins = (remainingSec + 59) / 60;
    const std::wstring mS = Tr("unit.min_short");
    const std::wstring hS = Tr("unit.hour_short");
    if (mins < 60) {
        return std::to_wstring(mins) + mS;
    }
    const int hrs = mins / 60;
    const int remMins = mins % 60;
    if (remMins == 0) {
        return std::to_wstring(hrs) + hS;
    }
    return std::to_wstring(hrs) + hS + L" " + std::to_wstring(remMins) + mS;
}

class KeepAwake {
public:
    KeepAwake() = default;
    ~KeepAwake();

    KeepAwake(const KeepAwake&) = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;

    void SetMode(KeepAwakeMode mode, int durationMinutes = 0);
    KeepAwakeMode Mode() const { return mode_; }
    int64_t ExpiresAtUnixSec() const { return expiresAtUnixSec_; }
    int RemainingSeconds(int64_t nowUnixSec) const;
    bool CheckExpiry(int64_t nowUnixSec);

private:
    KeepAwakeMode mode_ = KeepAwakeMode::Off;
    int64_t expiresAtUnixSec_ = 0; // 0 = indefinite
};

} // namespace tamado
