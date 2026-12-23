#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace tamado {

enum class AiQuotaConfidence {
    Reported,
    Estimated
};

enum class AiQuotaStatus {
    Ok,
    Stale,
    AuthRequired,
    RateLimited,
    Unavailable,
    Error,
    Loading
};

enum class AiWindowKind {
    Session5h,
    Weekly,
    Monthly,
    ModelQuota,
    CreditsPayg,
    Custom
};

struct AiQuotaWindow {
    AiWindowKind kind = AiWindowKind::Session5h;
    std::wstring label;
    double usedPercent = -1.0; // 0..100, либо -1 если денежный PAYG без %
    int64_t resetAtUnixSec = 0;
    int windowDurationMins = 0;
    std::wstring valueText;

    int RemainingPercent() const {
        if (usedPercent < 0.0) return -1;
        const int rem = static_cast<int>(std::llround(100.0 - usedPercent));
        return std::clamp(rem, 0, 100);
    }
};

struct AiProviderConfig {
    std::string id; // "codex", "claude", "opencode", "antigravity"
    std::wstring label;
    std::string accountId = "default";
    std::string source; // "app-server", "oauth", "go-api", "local-sqlite", "cli"
    bool enabled = false;
    bool operator==(const AiProviderConfig&) const = default;
};

struct AiProviderSnapshot {
    std::string providerId;
    std::wstring label;
    std::string accountId = "default";
    std::wstring plan;
    std::wstring sourceLabel;
    AiQuotaConfidence confidence = AiQuotaConfidence::Reported;
    AiQuotaStatus status = AiQuotaStatus::Loading;
    int64_t asOfUnixSec = 0;
    int64_t retryAfterUnixSec = 0;
    std::vector<AiQuotaWindow> windows;
    std::wstring statusMessage;
    bool stale = false;
};

struct AiQuotaSnapshot {
    std::vector<AiProviderSnapshot> providers;
    bool isRefreshing = false;
    int64_t lastRefreshUnixSec = 0;
};

struct AiQuotaModuleConfig {
    bool enabled = true;
    bool showInCapsule = true;
    bool showInPopup = true;
    int pollMinutes = 5;
    int staleAfterSec = 1800;
    std::vector<AiProviderConfig> providers;
};

enum class CapsuleQuotaWindowMode {
    Session5h,
    Weekly,
    Both
};

struct CapsuleAiSummary {
    bool visible = false;
    std::string providerId;
    std::wstring shortLabel;
    int remainingPercent = -1;
    AiQuotaStatus status = AiQuotaStatus::Unavailable;
    bool stale = false;
    bool isWarning = false;
    bool isCritical = false;
    std::wstring targetId;
    std::wstring windowLabel;
    bool operator==(const CapsuleAiSummary&) const = default;
};

struct CapsuleAiItem {
    std::string providerId;
    std::wstring label;
    int primaryPercent = -1;
    int secondaryPercent = -1;
    std::wstring primaryWindowLabel;
    std::wstring secondaryWindowLabel;
    AiQuotaStatus status = AiQuotaStatus::Unavailable;
    bool stale = false;
    bool isWarning = false;
    bool isCritical = false;
    std::wstring targetId;
    bool operator==(const CapsuleAiItem&) const = default;
};

struct ProviderFetchResult {
    AiQuotaStatus status = AiQuotaStatus::Error;
    AiProviderSnapshot snapshot;
    int retryAfterSec = 0;
    std::wstring errorMessage;
};

inline std::vector<AiProviderConfig> DefaultAiProviders() {
    return {
        {"codex", L"Codex", "default", "app-server", true},
        {"opencode", L"OpenCode", "default", "go-api", false},
        {"antigravity", L"Antigravity", "default", "cli", false}
    };
}

} // namespace tamado
