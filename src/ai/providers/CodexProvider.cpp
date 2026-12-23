#include "ai/providers/CodexProvider.h"

#include <algorithm>
#include <cwctype>

#include "ai/AiCliSetup.h"
#include "ai/AiQuotaLogic.h"
#include "ai/SubprocessRunner.h"
#include "app/I18n.h"

namespace tamado {

namespace {

bool ContainsCaseInsensitive(const std::wstring& haystack, const wchar_t* needle) {
    std::wstring h = haystack;
    std::wstring n = needle;
    std::transform(h.begin(), h.end(), h.begin(), towlower);
    std::transform(n.begin(), n.end(), n.begin(), towlower);
    return h.find(n) != std::wstring::npos;
}

} // namespace

ProviderFetchResult CodexProvider::Fetch(const AiProviderConfig& cfg, const std::atomic<bool>& stop) {
    ProviderFetchResult res;
    res.snapshot.providerId = cfg.id;
    res.snapshot.label = cfg.label.empty() ? L"Codex" : cfg.label;
    res.snapshot.accountId = cfg.accountId;

    const std::wstring codexExe = FindCodexCliPath();
    if (codexExe.empty()) {
        res.status = AiQuotaStatus::Unavailable;
        res.errorMessage = Tr("ai.err.codex_missing");
        return res;
    }

    std::string rpcLine;
    std::wstring rpcErr;
    if (RunCodexAppServerRpc(codexExe, 11000, stop, rpcLine, rpcErr)) {
        std::wstring parseErr;
        if (ParseCodexRateLimitsJson(rpcLine, res.snapshot, &parseErr)) {
            res.status = AiQuotaStatus::Ok;
            res.snapshot.sourceLabel = L"app-server";
            return res;
        }
        if (ContainsCaseInsensitive(parseErr, L"auth") ||
            ContainsCaseInsensitive(parseErr, L"unauth") ||
            ContainsCaseInsensitive(parseErr, L"login") ||
            ContainsCaseInsensitive(parseErr, L"401")) {
            res.status = AiQuotaStatus::AuthRequired;
            res.errorMessage = Tr("ai.err.codex_auth");
            return res;
        }
        res.status = AiQuotaStatus::Error;
        res.errorMessage = parseErr.empty() ? Tr("ai.err.codex_no_response") : parseErr;
        return res;
    }

    res.status = AiQuotaStatus::Error;
    res.errorMessage = rpcErr.empty() ? Tr("ai.err.codex_no_response") : rpcErr;
    return res;
}

} // namespace tamado
