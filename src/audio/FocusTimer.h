#pragma once

#include <cstdint>
#include <string>

#include "app/AppConfig.h"

namespace tamado {

enum class FocusPhase {
    Idle = 0,
    Work = 1,
    Break = 2
};

struct FocusSnapshot {
    FocusPhase phase = FocusPhase::Idle;
    bool paused = false;
    int totalSeconds = 0;
    int remainingSeconds = 0;
    int completedWorkSessions = 0;
    int lastWorkMinutes = 25;

    bool IsActive() const { return phase != FocusPhase::Idle; }
    bool IsRunning() const { return phase != FocusPhase::Idle && !paused; }
    float Progress() const {
        if (totalSeconds <= 0 || remainingSeconds <= 0) return 0.0f;
        const float ratio = static_cast<float>(remainingSeconds) / static_cast<float>(totalSeconds);
        return ratio < 0.0f ? 0.0f : (ratio > 1.0f ? 1.0f : ratio);
    }
    bool operator==(const FocusSnapshot&) const = default;
};

// Formats remaining timer seconds:
// - When showSecondsUnderHour && remainingSec < 3600 -> "MM:SS" (e.g., "24:15", "04:08").
// - When >= 3600 (or !showSecondsUnderHour) -> "1ч 20м" / "2ч" / "45м".
std::wstring FormatTimerRemaining(int remainingSec, bool showSecondsUnderHour = true);

// Formats a duration in minutes for buttons/steppers (e.g., "25 мин", "1 ч", "1 ч 30 м", "3 ч").
std::wstring FormatDurationMinutes(int minutes);

class FocusTimer {
public:
    FocusTimer() = default;

    void StartWork(int minutes, int64_t nowUnixSec);
    void StartBreak(int minutes, int64_t nowUnixSec);
    void Pause(int64_t nowUnixSec);
    void Resume(int64_t nowUnixSec);
    void TogglePause(int64_t nowUnixSec);
    void AddMinutes(int deltaMinutes, int64_t nowUnixSec);
    void Stop();

    // Advances timer state to `nowUnixSec`. Returns true once on natural completion,
    // populating `completedPhase` and `completedMinutes`.
    bool Tick(int64_t nowUnixSec, FocusPhase& completedPhase, int& completedMinutes);

    FocusSnapshot Snapshot(int64_t nowUnixSec) const;
    bool IsActive() const { return phase_ != FocusPhase::Idle; }
    bool IsRunning() const { return phase_ != FocusPhase::Idle && !paused_; }

private:
    int ComputeRemainingSeconds(int64_t nowUnixSec) const;

    FocusPhase phase_ = FocusPhase::Idle;
    bool paused_ = false;
    int totalSeconds_ = 0;
    int pausedRemainingSeconds_ = 0;
    int64_t endUnixSec_ = 0;
    int completedWorkSessions_ = 0;
    int lastWorkMinutes_ = 25;
};

// Plays a calm, non-intrusive completion sound on demand (lazy-loads winmm.dll, 0 KB idle RAM).
void PlayFocusCompletionSound(FocusSoundMode mode);
// Plays the optional gentle notification chime (separate from Focus timer sound).
void PlayNotificationSound(NotificationSoundMode mode);
// Releases any in-memory synthesized chime buffer when idle.
void ReleaseFocusSoundBuffer();

} // namespace tamado
