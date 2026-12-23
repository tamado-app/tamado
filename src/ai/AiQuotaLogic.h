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

// OpenCode keeps the keys of ALL connected providers (Anthropic, OpenAI, Google ...) in one auth.json.
// Only the "type":"api" key of OpenCode's own entries is ever returned: "opencode-go" (Go subscription),
// then "opencode". There is no recursive search, so another provider's key can never leave the PC.
std::string ExtractOpenCodeKeyFromAuthJson(const std::string& jsonText);

// Last line of defence for keys typed by hand (Credential Manager, OPENCODE_API_KEY).
bool IsForeignAiKey(const std::string& key);

// OpenCode sources that still exist: "go-api" and "local-sqlite". The removed "zen-payg" (its usage
// address answers 404) and unknown values become "go-api".
std::string NormalizeOpenCodeSource(const std::string& source);

bool ParseCodexRateLimitsJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err = nullptr);
bool ParseOpenCodeGoUsageJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err = nullptr);
bool ParseOpenCodeZenPaygJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err = nullptr);
bool ParseAntigravityQuotaJson(const std::string& jsonText, AiProviderSnapshot& out, std::wstring* err = nullptr);

CapsuleAiSummary PickCapsuleAiSummary(const AiQuotaSnapshot& snap);

// Decision 2A: on a clean PC the whole "AI limits" block stays hidden (no empty
// "Gemini — не настроен" card). It shows when a supported CLI (codex / agy / opencode) is
// installed, when quota data exists (cached or live), or when the user turned a source on.
bool ShouldShowAiQuotaBlock(const AiQuotaSnapshot& snap, bool anySupportedCliInstalled, bool userOptedIn);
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
