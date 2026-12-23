#include "ai/providers/OpenCodeProvider.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <windows.h>

#include "ai/AiQuotaLogic.h"
#include "ai/HttpClient.h"
#include "ai/MiniJson.h"  // Utf8ToWide / WideToUtf8
#include "ai/SecretStore.h"
#include "app/I18n.h"
#include "app/SystemPaths.h"

namespace tamado {

namespace {

std::wstring GetEnvW(const wchar_t* name) {
    wchar_t buf[32768]{};
    const DWORD len = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf)) return {};
    return std::wstring(buf, len);
}

bool FileExistsW(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

bool ReadOpenCodeApiKey(const std::string& accountId, std::string& outKey) {
    outKey.clear();

    const std::wstring credKey = L"opencode:" + Utf8ToWide(accountId.empty() ? "default" : accountId);
    if (ReadSecretFromCredentialManager(credKey, outKey) && !outKey.empty()) {
        return true;
    }

    const std::wstring envKey = GetEnvW(L"OPENCODE_API_KEY");
    if (!envKey.empty()) {
        outKey = WideToUtf8(envKey);
        return !outKey.empty();
    }

    const std::wstring home = GetEnvW(L"USERPROFILE");
    const std::wstring appData = GetEnvW(L"APPDATA");
    const std::wstring candidates[] = {
        home.empty() ? L"" : (home + L"\\.local\\share\\opencode\\auth.json"),
        appData.empty() ? L"" : (appData + L"\\opencode\\auth.json")
    };

    for (const auto& path : candidates) {
        if (path.empty() || !FileExistsW(path)) continue;
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs.is_open()) continue;
        std::ostringstream oss;
        oss << ifs.rdbuf();
        std::string raw = oss.str();
        outKey = ExtractOpenCodeKeyFromAuthJson(raw);
        SecureZeroMemory(raw.data(), raw.size());
        if (!outKey.empty()) return true;
    }
    return false;
}

bool TryReadLocalOpenCodeSqliteEstimate(AiProviderSnapshot& out) {
    const std::wstring home = GetEnvW(L"USERPROFILE");
    if (home.empty()) return false;
    const std::wstring dbPath = home + L"\\.local\\share\\opencode\\opencode.db";
    if (!FileExistsW(dbPath)) return false;

    HMODULE hSqlite = LoadSystemDll(L"winsqlite3.dll");
    if (!hSqlite) return false;

    using FnOpenV2 = int(__stdcall*)(const char*, void**, int, const char*);
    using FnClose = int(__stdcall*)(void*);
    using FnPrepareV2 = int(__stdcall*)(void*, const char*, int, void**, const char**);
    using FnStep = int(__stdcall*)(void*);
    using FnColDouble = double(__stdcall*)(void*, int);
    using FnColInt = int(__stdcall*)(void*, int);
    using FnFinalize = int(__stdcall*)(void*);

    auto pOpen = reinterpret_cast<FnOpenV2>(GetProcAddress(hSqlite, "sqlite3_open_v2"));
    auto pClose = reinterpret_cast<FnClose>(GetProcAddress(hSqlite, "sqlite3_close"));
    auto pPrep = reinterpret_cast<FnPrepareV2>(GetProcAddress(hSqlite, "sqlite3_prepare_v2"));
    auto pStep = reinterpret_cast<FnStep>(GetProcAddress(hSqlite, "sqlite3_step"));
    auto pColD = reinterpret_cast<FnColDouble>(GetProcAddress(hSqlite, "sqlite3_column_double"));
    auto pColI = reinterpret_cast<FnColInt>(GetProcAddress(hSqlite, "sqlite3_column_int"));
    auto pFin = reinterpret_cast<FnFinalize>(GetProcAddress(hSqlite, "sqlite3_finalize"));

    if (!pOpen || !pClose || !pPrep || !pStep || !pColD || !pColI || !pFin) {
        FreeLibrary(hSqlite);
        return false;
    }

    void* db = nullptr;
    constexpr int SQLITE_OPEN_READONLY = 0x00000001;
    const std::string dbUtf8 = WideToUtf8(dbPath);
    if (pOpen(dbUtf8.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != 0 || !db) {
        if (db) pClose(db);
        FreeLibrary(hSqlite);
        return false;
    }

    bool gotData = false;
    void* stmt = nullptr;
    const char* sql =
        "SELECT COUNT(*) FROM message "
        "WHERE time_created >= (strftime('%s','now') - 18000) * 1000;";
    if (pPrep(db, sql, -1, &stmt, nullptr) == 0 && stmt) {
        if (pStep(stmt) == 100 /* SQLITE_ROW */) {
            const int msgCount = pColI(stmt, 0);
            AiQuotaWindow w;
            w.kind = AiWindowKind::Custom;
            w.label = Tr("ai.window.sqlite_5h");
            w.usedPercent = -1.0;
            w.valueText = std::to_wstring(msgCount);
            out.windows.clear();
            out.windows.push_back(std::move(w));
            out.plan = L"Local";
            out.sourceLabel = Tr("ai.window.sqlite_source");
            out.confidence = AiQuotaConfidence::Estimated;
            gotData = true;
        }
        pFin(stmt);
    }

    pClose(db);
    FreeLibrary(hSqlite);
    return gotData;
}

} // namespace

ProviderFetchResult OpenCodeProvider::Fetch(const AiProviderConfig& cfg, const std::atomic<bool>& stop) {
    ProviderFetchResult res;
    res.snapshot.providerId = cfg.id;
    res.snapshot.label = cfg.label.empty() ? L"OpenCode" : cfg.label;
    res.snapshot.accountId = cfg.accountId;

    std::string apiKey;
    if (cfg.source != "local-sqlite" && ReadOpenCodeApiKey(cfg.accountId, apiKey)) {
        if (IsForeignAiKey(apiKey)) {
            SecureZeroMemory(apiKey.data(), apiKey.size());
            res.status = AiQuotaStatus::AuthRequired;
            res.errorMessage = Tr("ai.err.opencode_foreign_key");
            return res;
        }
        const std::vector<std::pair<std::wstring, std::wstring>> headers = {
            {L"Authorization", L"Bearer " + Utf8ToWide(apiKey)},
            {L"Accept", L"application/json"}
        };
        SecureZeroMemory(apiKey.data(), apiKey.size());

        // The current address first; the old one still works and is kept for a server-side rollback.
        HttpResponse http = HttpGetJson(L"https://opencode.ai/inference/go/v1/usage", headers, stop, 10000);
        if (http.statusCode == 404) {
            http = HttpGetJson(L"https://opencode.ai/zen/go/v1/usage", headers, stop, 10000);
        }
        if (http.ok) {
            std::wstring parseErr;
            if (ParseOpenCodeGoUsageJson(http.body, res.snapshot, &parseErr)) {
                res.status = AiQuotaStatus::Ok;
                res.snapshot.sourceLabel = L"go-api";
                return res;
            }
            res.status = AiQuotaStatus::Error;
            res.errorMessage = parseErr;
            return res;
        }
        if (http.statusCode == 401 || http.statusCode == 403) {
            res.status = AiQuotaStatus::AuthRequired;
            res.errorMessage = http.statusCode == 403 ? Tr("ai.err.opencode_403")
                                                     : Tr("ai.err.opencode_401");
            return res;
        }
        if (http.statusCode == 429) {
            res.status = AiQuotaStatus::RateLimited;
            res.retryAfterSec = http.retryAfterSec;
            res.errorMessage = Tr("ai.err.opencode_429");
            return res;
        }
        res.status = AiQuotaStatus::Error;
        res.errorMessage = http.errorMessage.empty() ? Tr("ai.err.opencode_network") : http.errorMessage;
        return res;
    }

    if (TryReadLocalOpenCodeSqliteEstimate(res.snapshot)) {
        res.status = AiQuotaStatus::Ok;
        return res;
    }

    res.status = AiQuotaStatus::Unavailable;
    res.errorMessage = Tr("ai.err.opencode_no_key");
    return res;
}

} // namespace tamado
