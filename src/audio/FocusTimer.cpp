#include "audio/FocusTimer.h"

#include "app/I18n.h"
#include "app/SystemPaths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include <windows.h>

namespace tamado {
namespace {

constexpr double kPi = 3.14159265358979323846;

// Lazy-allocated gentle harmonic bell chime (C5 + G5 soft overtones, ~0.72 s, 22050 Hz 16-bit mono WAV).
std::vector<uint8_t> g_chimeWav;

std::vector<uint8_t> BuildGentleChimeWav() {
    constexpr uint32_t sampleRate = 22050;
    constexpr double durationSec = 0.72;
    const uint32_t sampleCount = static_cast<uint32_t>(sampleRate * durationSec);
    const uint32_t dataBytes = sampleCount * sizeof(int16_t);
    const uint32_t fileSize = 44 + dataBytes;

    std::vector<uint8_t> wav(fileSize, 0);
    auto writeU32 = [&](size_t off, uint32_t v) { std::memcpy(wav.data() + off, &v, 4); };
    auto writeU16 = [&](size_t off, uint16_t v) { std::memcpy(wav.data() + off, &v, 2); };

    std::memcpy(wav.data() + 0, "RIFF", 4);
    writeU32(4, fileSize - 8);
    std::memcpy(wav.data() + 8, "WAVE", 4);
    std::memcpy(wav.data() + 12, "fmt ", 4);
    writeU32(16, 16);
    writeU16(20, 1); // PCM
    writeU16(22, 1); // mono
    writeU32(24, sampleRate);
    writeU32(28, sampleRate * 2);
    writeU16(32, 2);
    writeU16(34, 16);
    std::memcpy(wav.data() + 36, "data", 4);
    writeU32(40, dataBytes);

    int16_t* pcm = reinterpret_cast<int16_t*>(wav.data() + 44);
    // Two gentle notes: C5 (523.25 Hz) at t=0.00s and G5 (783.99 Hz) at t=0.14s.
    for (uint32_t i = 0; i < sampleCount; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
        double s = 0.0;

        // First soft bell tone (C5)
        {
            const double attack = std::min(1.0, t / 0.012);
            const double decay = std::exp(-t * 5.2);
            const double env = attack * decay;
            s += env * (0.62 * std::sin(2.0 * kPi * 523.25 * t) +
                        0.18 * std::sin(2.0 * kPi * 1046.50 * t));
        }

        // Second soft bell tone (G5, slightly delayed for a warm fifth interval)
        if (t >= 0.14) {
            const double t2 = t - 0.14;
            const double attack = std::min(1.0, t2 / 0.014);
            const double decay = std::exp(-t2 * 4.8);
            const double env = attack * decay;
            s += env * (0.58 * std::sin(2.0 * kPi * 783.99 * t2) +
                        0.14 * std::sin(2.0 * kPi * 1567.98 * t2));
        }

        // Gentle fade-out on last 20 ms to guarantee zero click.
        const double tailRemain = durationSec - t;
        if (tailRemain < 0.02) {
            s *= std::max(0.0, tailRemain / 0.02);
        }

        // Keep volume calm (~38% peak) so it never startles during deep work.
        const double clamped = std::clamp(s * 0.38, -0.95, 0.95);
        pcm[i] = static_cast<int16_t>(std::lround(clamped * 32767.0));
    }
    return wav;
}

using PlaySoundWFn = BOOL(WINAPI*)(LPCWSTR, HMODULE, DWORD);

PlaySoundWFn ResolvePlaySoundW() {
    static HMODULE hWinmm = LoadSystemDll(L"winmm.dll");
    if (!hWinmm) return nullptr;
    static auto fn = reinterpret_cast<PlaySoundWFn>(GetProcAddress(hWinmm, "PlaySoundW"));
    return fn;
}

} // namespace

std::wstring FormatTimerRemaining(int remainingSec, bool showSecondsUnderHour) {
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

std::wstring FormatDurationMinutes(int minutes) {
    const std::wstring minLbl = Tr("unit.min");
    const std::wstring hrLbl = Tr("unit.hour");
    if (minutes <= 0) return L"0 " + minLbl;
    if (minutes < 60) {
        return std::to_wstring(minutes) + L" " + minLbl;
    }
    const int hrs = minutes / 60;
    const int rem = minutes % 60;
    if (rem == 0) {
        return std::to_wstring(hrs) + L" " + hrLbl;
    }
    return std::to_wstring(hrs) + Tr("unit.hour_short") + L" " + std::to_wstring(rem) + Tr("unit.min_short");
}

void FocusTimer::StartWork(int minutes, int64_t nowUnixSec) {
    const int clamped = std::clamp(minutes, 1, 240);
    phase_ = FocusPhase::Work;
    paused_ = false;
    lastWorkMinutes_ = clamped;
    totalSeconds_ = clamped * 60;
    pausedRemainingSeconds_ = totalSeconds_;
    endUnixSec_ = nowUnixSec + totalSeconds_;
}

void FocusTimer::StartBreak(int minutes, int64_t nowUnixSec) {
    const int clamped = std::clamp(minutes, 1, 60);
    phase_ = FocusPhase::Break;
    paused_ = false;
    totalSeconds_ = clamped * 60;
    pausedRemainingSeconds_ = totalSeconds_;
    endUnixSec_ = nowUnixSec + totalSeconds_;
}

void FocusTimer::Pause(int64_t nowUnixSec) {
    if (phase_ == FocusPhase::Idle || paused_) return;
    pausedRemainingSeconds_ = ComputeRemainingSeconds(nowUnixSec);
    paused_ = true;
}

void FocusTimer::Resume(int64_t nowUnixSec) {
    if (phase_ == FocusPhase::Idle || !paused_) return;
    paused_ = false;
    endUnixSec_ = nowUnixSec + std::max(1, pausedRemainingSeconds_);
}

void FocusTimer::TogglePause(int64_t nowUnixSec) {
    if (paused_) Resume(nowUnixSec);
    else Pause(nowUnixSec);
}

void FocusTimer::AddMinutes(int deltaMinutes, int64_t nowUnixSec) {
    if (phase_ == FocusPhase::Idle || deltaMinutes <= 0) return;
    const int addSec = deltaMinutes * 60;
    totalSeconds_ += addSec;
    if (paused_) {
        pausedRemainingSeconds_ += addSec;
    } else {
        const int rem = ComputeRemainingSeconds(nowUnixSec);
        endUnixSec_ = nowUnixSec + rem + addSec;
    }
}

void FocusTimer::Stop() {
    phase_ = FocusPhase::Idle;
    paused_ = false;
    totalSeconds_ = 0;
    pausedRemainingSeconds_ = 0;
    endUnixSec_ = 0;
}

bool FocusTimer::Tick(int64_t nowUnixSec, FocusPhase& completedPhase, int& completedMinutes) {
    completedPhase = FocusPhase::Idle;
    completedMinutes = 0;
    if (phase_ == FocusPhase::Idle || paused_) return false;
    if (nowUnixSec < endUnixSec_) return false;

    completedPhase = phase_;
    completedMinutes = std::max(1, (totalSeconds_ + 30) / 60);
    if (phase_ == FocusPhase::Work) {
        ++completedWorkSessions_;
    }
    Stop();
    return true;
}

int FocusTimer::ComputeRemainingSeconds(int64_t nowUnixSec) const {
    if (phase_ == FocusPhase::Idle) return 0;
    if (paused_) return std::max(0, pausedRemainingSeconds_);
    const int64_t diff = endUnixSec_ - nowUnixSec;
    return diff > 0 ? static_cast<int>(diff) : 0;
}

FocusSnapshot FocusTimer::Snapshot(int64_t nowUnixSec) const {
    FocusSnapshot snap;
    snap.phase = phase_;
    snap.paused = paused_;
    snap.totalSeconds = totalSeconds_;
    snap.remainingSeconds = ComputeRemainingSeconds(nowUnixSec);
    snap.completedWorkSessions = completedWorkSessions_;
    snap.lastWorkMinutes = lastWorkMinutes_;
    return snap;
}

void PlayFocusCompletionSound(FocusSoundMode mode) {
    if (mode == FocusSoundMode::Silent) return;
    constexpr DWORD kSndAsync = 0x0001;
    constexpr DWORD kSndNoDefault = 0x0002;
    constexpr DWORD kSndMemory = 0x0004;
    constexpr DWORD kSndAlias = 0x00010000;

    auto playSound = ResolvePlaySoundW();
    if (!playSound) {
        MessageBeep(MB_OK);
        return;
    }
    if (mode == FocusSoundMode::System) {
        if (!playSound(L"Notification.Default", nullptr, kSndAlias | kSndAsync | kSndNoDefault)) {
            MessageBeep(MB_OK);
        }
        return;
    }
    // Gentle built-in chime (synthesized on demand).
    if (g_chimeWav.empty()) {
        g_chimeWav = BuildGentleChimeWav();
    }
    if (!g_chimeWav.empty()) {
        playSound(reinterpret_cast<LPCWSTR>(g_chimeWav.data()), nullptr, kSndMemory | kSndAsync | kSndNoDefault);
    }
}

void PlayNotificationSound(NotificationSoundMode mode) {
    if (mode != NotificationSoundMode::Chime) return;
    PlayFocusCompletionSound(FocusSoundMode::Chime);
}

void ReleaseFocusSoundBuffer() {
    if (auto playSound = ResolvePlaySoundW()) {
        playSound(nullptr, nullptr, 0);
    }
    g_chimeWav.clear();
    g_chimeWav.shrink_to_fit();
}

} // namespace tamado
