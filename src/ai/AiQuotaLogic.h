#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ai/AiQuotaTypes.h"

namespace tamado {

bool ParseIso8601UtcToUnixSec(const std::string& iso, int64_t& outUnixSec);
std::wstring FormatResetCountdown(int64_t resetAtUnixSec, int64_t nowUnixSec);
std::wstring FormatResetExactTime(int64_t resetAtUnixSec, int64_t nowUnixSec);
std::wstring FormatQuotaAge(int64_t asOfUnixSec, int64_t nowUnixSec);
std::wstring FormatQuotaStatus(AiQuotaStatus status);

bool IsBlockedAiProviderId(const std::string& providerId);
bool IsBlockedAiHost(const std::wstring& host);
bool IsBlockedAiExecutable(const std::wstring& exePath);

// Removes ANSI/VT100 escape sequences produced by ConPTY and normalizes CRLF to LF.
std::string StripAnsiEscapeSequences(const std::string& input);

// Pause background AI quota polling when user input is idle > 1 hour and popup is closed.
constexpr uint64_t kAiIdlePauseThresholdMs = 60ULL * 60ULL * 1000ULL;
constexpr bool ShouldPauseAiPollingForIdle(
    uint64_t idleMs,
    bool popupOpen,
    uint64_t thresholdMs = kAiIdlePauseThresholdMs) {
    return !popupOpen && idleMs >= thresholdMs;
}

bool ParseCodexRateLimitsJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err = nullptr);
bool ParseOpenCodeGoUsageJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err = nullptr);
bool ParseOpenCodeZenPaygJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err = nullptr);
bool ParseAntigravityQuotaJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err = nullptr);

CapsuleAiSummary PickCapsuleAiSummary(const AiQuotaSnapshot& snap);
std::vector<CapsuleAiItem> BuildCapsuleAiItems(
    const AiQuotaSnapshot& snap,
    const std::string& providerMode,
    CapsuleQuotaWindowMode windowMode);

class AiQuotaRegistry {
public:
    static std::string MakeKey(const std::string& providerId, const std::string& accountId);

    bool ShouldPoll(const AiProviderConfig& cfg, int64_t nowSec, int pollIntervalSec, bool manualRefresh) const;
    void ApplyFetchResult(const AiProviderConfig& cfg, const ProviderFetchResult& res, int64_t nowSec);
    AiQuotaSnapshot BuildSnapshot(
        const std::vector<AiProviderConfig>& configs,
        int64_t nowSec,
        int staleAfterSec,
        bool isRefreshing) const;

    struct Entry {
        AiProviderSnapshot snapshot;
        int64_t lastAttemptUnixSec = 0;
        int consecutiveErrors = 0;
        int backoffSec = 0;
    };

    const std::map<std::string, Entry>& Entries() const { return entries_; }
    void PutLoadedEntry(const std::string& key, Entry entry);

private:
    std::map<std::string, Entry> entries_;
};

std::string SerializeQuotaCacheJson(const AiQuotaRegistry& reg);
bool ParseQuotaCacheJson(const std::string& jsonUtf8, AiQuotaRegistry& reg);

} // namespace tamado
