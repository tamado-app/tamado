#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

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
    if (mins < 60) {
        return std::to_wstring(mins) + L"м";
    }
    const int hrs = mins / 60;
    const int remMins = mins % 60;
    if (remMins == 0) {
        return std::to_wstring(hrs) + L"ч";
    }
    return std::to_wstring(hrs) + L"ч " + std::to_wstring(remMins) + L"м";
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
