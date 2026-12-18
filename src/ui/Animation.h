#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace tamado {

constexpr float EaseOutCubic(float progress) {
    const float rest = 1.0f - std::clamp(progress, 0.0f, 1.0f);
    return 1.0f - rest * rest * rest;
}

// Analytical Apple-style spring curve parameterized by perceptual duration and bounce (0 = critically damped).
inline float EvaluateSpring(float normalizedTime, float bounce = 0.0f) {
    const float t = std::clamp(normalizedTime, 0.0f, 1.0f);
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    const float b = std::clamp(bounce, 0.0f, 0.45f);
    // Critically damped (zeta = 1.0) when bounce == 0; gently underdamped when bounce > 0.
    const float zeta = 1.0f - b * 0.62f;
    const float omega = 6.2831853f; // 2*pi perceptual response
    const float tau = t * 1.15f;
    if (zeta >= 0.999f) {
        const float env = std::exp(-omega * tau);
        return 1.0f - env * (1.0f + omega * tau);
    }
    const float wd = omega * std::sqrt(1.0f - zeta * zeta);
    const float env = std::exp(-zeta * omega * tau);
    return 1.0f - env * (std::cos(wd * tau) + (zeta * omega / wd) * std::sin(wd * tau));
}

struct Animation {
    float from = 0.0f;
    float to = 0.0f;
    uint64_t start = 0;
    uint64_t duration = 0;
    float bounce = 0.0f;

    bool Active(uint64_t now) const { return duration != 0 && now >= start && (now - start) < duration; }

    float Value(uint64_t now) const {
        if (!Active(now)) return to;
        const float progress = static_cast<float>(now - start) / static_cast<float>(duration);
        const float s = bounce > 0.001f ? EvaluateSpring(progress, bounce) : EaseOutCubic(progress);
        return from + (to - from) * s;
    }

    void Retarget(float target, uint64_t now, uint64_t milliseconds, float springBounce = 0.0f) {
        if (to != target) {
            *this = {Value(now), target, now, milliseconds, springBounce};
        }
    }
};

// State for numeric text transition: critically-damped roll (popup) or gentle crossfade (capsule).
struct NumericTransition {
    std::wstring prevText;
    std::wstring currText;
    int prevNumeric = 0;
    int currNumeric = 0;
    int direction = 1; // +1 rolling up (value grew), -1 rolling down
    uint64_t start = 0;
    uint64_t duration = 0;
    uint64_t frame = 0;

    bool Active(uint64_t now) const {
        return duration != 0 && now >= start && (now - start) < duration && prevText != currText;
    }

    float Progress(uint64_t now, bool springCriticallyDamped = true) const {
        if (!Active(now)) return 1.0f;
        const float t = static_cast<float>(now - start) / static_cast<float>(duration);
        return springCriticallyDamped ? EvaluateSpring(t, 0.0f) : EaseOutCubic(t);
    }

    void Set(const std::wstring& nextText, int nextNumeric, uint64_t now, uint64_t durationMs, bool animate) {
        if (currText.empty() || !animate) {
            prevText = nextText;
            currText = nextText;
            prevNumeric = nextNumeric;
            currNumeric = nextNumeric;
            duration = 0;
            return;
        }
        if (nextText == currText) return;
        prevText = currText;
        prevNumeric = currNumeric;
        currText = nextText;
        currNumeric = nextNumeric;
        direction = (nextNumeric >= prevNumeric) ? 1 : -1;
        start = now;
        duration = durationMs;
    }
};

} // namespace tamado
