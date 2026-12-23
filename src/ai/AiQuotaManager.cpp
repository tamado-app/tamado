#include "ai/AiQuotaManager.h"

#include <algorithm>
#include <ctime>
#include <fstream>
#include <sstream>
#include <windows.h>

#include "ai/providers/AntigravityProvider.h"
#include "ai/providers/CodexProvider.h"
#include "ai/providers/OpenCodeProvider.h"
#include "app/ConfigStore.h"
#include "app/I18n.h"

namespace tamado {

namespace {

constexpr int kManualRefreshCooldownSec = 10;

std::wstring GetCacheFilePath() {
    const std::wstring dir = GetAppDataDir();
    if (dir.empty()) {
        return L"ai_quota_cache.json";
    }
    return dir + L"\\ai_quota_cache.json";
}

std::vector<std::unique_ptr<IAiQuotaProvider>> CreateAllProviders() {
    std::vector<std::unique_ptr<IAiQuotaProvider>> list;
    list.push_back(std::make_unique<CodexProvider>());
    list.push_back(std::make_unique<OpenCodeProvider>());
    list.push_back(std::make_unique<AntigravityProvider>());
    return list;
}

std::vector<AiProviderConfig> FilterBlockedProviders(const std::vector<AiProviderConfig>& input) {
    std::vector<AiProviderConfig> out;
    for (const auto& p : input) {
        if (!IsBlockedAiProviderId(p.id)) {
            out.push_back(p);
        }
    }
    return out;
}

} // namespace

AiQuotaManager::~AiQuotaManager() {
    Shutdown();
}

void AiQuotaManager::Initialize(const AiQuotaModuleConfig& cfg, UpdateCallback onUpdated) {
    if (worker_.joinable()) return;
    cfg_ = cfg;
    cfg_.providers = FilterBlockedProviders(cfg_.providers);
    if (cfg_.providers.empty()) {
        cfg_.providers = DefaultAiProviders();
    }
    onUpdated_ = std::move(onUpdated);

    if (!cfg_.enabled) {
        std::lock_guard<std::mutex> lk(stateMutex_);
        snapshot_ = AiQuotaSnapshot{};
        return;
    }

    providers_ = CreateAllProviders();
    LoadCache();

    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
        snapshot_ = registry_.BuildSnapshot(cfg_.providers, nowSec, cfg_.staleAfterSec, false);
    }
    if (onUpdated_) onUpdated_();

    stopRequested_.store(false);
    pausedForIdle_.store(false);
    refreshRequested_ = false;
    wakeFromIdle_ = false;
    worker_ = std::thread(&AiQuotaManager::WorkerLoop, this);
}

void AiQuotaManager::Shutdown() {
    {
        std::lock_guard lock(cvMutex_);
        stopRequested_.store(true);
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    pausedForIdle_.store(false);
    providers_.clear();
}

void AiQuotaManager::RequestRefresh(bool force) {
    if (!cfg_.enabled || !worker_.joinable()) return;
    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    {
        std::lock_guard<std::mutex> lk(cvMutex_);
        if (!force && (nowSec - lastManualRefreshSec_) < kManualRefreshCooldownSec) {
            return;
        }
        lastManualRefreshSec_ = nowSec;
        refreshRequested_ = true;
    }
    cv_.notify_all();
}

void AiQuotaManager::SetPopupOpen(bool open) {
    const bool prev = popupOpen_.exchange(open);
    if (open && !prev && pausedForIdle_.load()) {
        {
            std::lock_guard<std::mutex> lk(cvMutex_);
            wakeFromIdle_ = true;
        }
        cv_.notify_all();
    }
}

void AiQuotaManager::NotifyUserActivity() {
    if (!pausedForIdle_.load()) return;
    {
        std::lock_guard<std::mutex> lk(cvMutex_);
        wakeFromIdle_ = true;
    }
    cv_.notify_all();
}

void AiQuotaManager::SetSystemPaused(bool paused) {
    {
        std::lock_guard<std::mutex> lk(cvMutex_);
        if (systemPaused_.exchange(paused) == paused) return;
    }
    cv_.notify_all();
}

uint64_t AiQuotaManager::QueryUserIdleMs() const {
    LASTINPUTINFO lii{sizeof(LASTINPUTINFO)};
    if (!GetLastInputInfo(&lii)) return 0;
    return static_cast<uint64_t>(static_cast<uint32_t>(GetTickCount() - lii.dwTime));
}

AiQuotaSnapshot AiQuotaManager::GetSnapshot() const {
    std::lock_guard<std::mutex> lk(stateMutex_);
    return snapshot_;
}

IAiQuotaProvider* AiQuotaManager::FindProvider(const std::string& id) const {
    for (const auto& p : providers_) {
        if (p->ProviderId() == id) return p.get();
    }
    return nullptr;
}

void AiQuotaManager::LoadCache() {
    const std::wstring path = GetCacheFilePath();
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::lock_guard<std::mutex> lk(stateMutex_);
    ParseQuotaCacheJson(oss.str(), registry_);
}

void AiQuotaManager::SaveCache() const {
    std::string data;
    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        data = SerializeQuotaCacheJson(registry_);
    }
    // Through a temporary file, like the settings: a crash halfway must not lose the cache.
    const std::wstring path = GetCacheFilePath();
    const std::wstring temp = path + L".tmp";
    std::ofstream ofs(temp, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return;
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.close();
    if (!ofs || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(temp.c_str());
}

void AiQuotaManager::WorkerLoop() {
    {
        std::unique_lock<std::mutex> lk(cvMutex_);
        cv_.wait_for(lk, std::chrono::milliseconds(600), [this]() {
            return stopRequested_.load() || refreshRequested_;
        });
    }

    bool firstRun = true;
    while (!stopRequested_.load()) {
        if (systemPaused_.load()) {
            std::unique_lock<std::mutex> lk(cvMutex_);
            cv_.wait(lk, [this]() { return stopRequested_.load() || !systemPaused_.load(); });
            continue;
        }
        bool manual = false;
        {
            std::lock_guard<std::mutex> lk(cvMutex_);
            manual = refreshRequested_ || firstRun;
            refreshRequested_ = false;
            wakeFromIdle_ = false;
            firstRun = false;
        }

        if (!manual && ShouldPauseAiPollingForIdle(QueryUserIdleMs(), popupOpen_.load())) {
            pausedForIdle_.store(true);
            std::unique_lock<std::mutex> lk(cvMutex_);
            cv_.wait_for(lk, std::chrono::seconds(30), [this]() {
                return stopRequested_.load() || refreshRequested_ || wakeFromIdle_;
            });
            continue;
        }

        pausedForIdle_.store(false);
        RunRefreshCycle(manual);

        if (stopRequested_.load()) break;

        const int pollSec = std::clamp(cfg_.pollMinutes, 1, 60) * 60;
        std::unique_lock<std::mutex> lk(cvMutex_);
        cv_.wait_for(lk, std::chrono::seconds(pollSec), [this]() {
            return stopRequested_.load() || refreshRequested_ || wakeFromIdle_ || systemPaused_.load();
        });
    }
}

void AiQuotaManager::RunRefreshCycle(bool manual) {
    const int pollIntervalSec = std::clamp(cfg_.pollMinutes, 1, 60) * 60;
    const int64_t startNow = static_cast<int64_t>(std::time(nullptr));

    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        snapshot_ = registry_.BuildSnapshot(cfg_.providers, startNow, cfg_.staleAfterSec, true);
    }
    if (onUpdated_) onUpdated_();

    for (const auto& pCfg : cfg_.providers) {
        if (stopRequested_.load()) break;
        if (!pCfg.enabled || IsBlockedAiProviderId(pCfg.id)) continue;

        bool should = false;
        {
            std::lock_guard<std::mutex> lk(stateMutex_);
            should = registry_.ShouldPoll(pCfg, static_cast<int64_t>(std::time(nullptr)), pollIntervalSec, manual);
        }
        if (!should) continue;

        IAiQuotaProvider* prov = FindProvider(pCfg.id);
        ProviderFetchResult res;
        if (!prov) {
            res.status = AiQuotaStatus::Unavailable;
            res.errorMessage = Tr("ai.err.provider_unsupported");
        } else {
            try {
                res = prov->Fetch(pCfg, stopRequested_);
            } catch (...) {
                res.status = AiQuotaStatus::Error;
                res.errorMessage = Tr("ai.err.provider_internal");
            }
        }

        const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
        {
            std::lock_guard<std::mutex> lk(stateMutex_);
            registry_.ApplyFetchResult(pCfg, res, nowSec);
            snapshot_ = registry_.BuildSnapshot(cfg_.providers, nowSec, cfg_.staleAfterSec, true);
        }
        if (onUpdated_) onUpdated_();
    }

    const int64_t endNow = static_cast<int64_t>(std::time(nullptr));
    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        snapshot_ = registry_.BuildSnapshot(cfg_.providers, endNow, cfg_.staleAfterSec, false);
    }
    SaveCache();
    if (onUpdated_) onUpdated_();
}

AiQuotaSnapshot AiQuotaManager::ProbeOnce(const AiQuotaModuleConfig& cfg, bool probeAll) {
    AiQuotaModuleConfig effective = cfg;
    effective.providers = FilterBlockedProviders(effective.providers);
    if (effective.providers.empty()) {
        effective.providers = DefaultAiProviders();
    }
    if (probeAll) {
        for (auto& p : effective.providers) {
            p.enabled = true;
        }
    }

    auto provs = CreateAllProviders();
    AiQuotaRegistry reg;
    std::atomic<bool> stop{false};

    for (const auto& pCfg : effective.providers) {
        if (!pCfg.enabled) continue;
        IAiQuotaProvider* found = nullptr;
        for (const auto& pr : provs) {
            if (pr->ProviderId() == pCfg.id) {
                found = pr.get();
                break;
            }
        }
        ProviderFetchResult res;
        if (found) {
            try {
                res = found->Fetch(pCfg, stop);
            } catch (...) {
                res.status = AiQuotaStatus::Error;
                res.errorMessage = Tr("ai.err.provider_exception");
            }
        } else {
            res.status = AiQuotaStatus::Unavailable;
            res.errorMessage = Tr("ai.err.provider_not_found");
        }
        reg.ApplyFetchResult(pCfg, res, static_cast<int64_t>(std::time(nullptr)));
    }

    return reg.BuildSnapshot(effective.providers, static_cast<int64_t>(std::time(nullptr)), effective.staleAfterSec, false);
}

} // namespace tamado
