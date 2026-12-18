#include "ai/providers/AntigravityProvider.h"

#include <mutex>
#include <windows.h>

#include "ai/AiCliSetup.h"
#include "ai/AiQuotaLogic.h"
#include "ai/SubprocessRunner.h"

namespace tamado {

ProviderFetchResult AntigravityProvider::Fetch(const AiProviderConfig& cfg, const std::atomic<bool>& stop) {
    ProviderFetchResult res;
    res.snapshot.providerId = cfg.id;
    res.snapshot.label = cfg.label.empty() ? L"Antigravity" : cfg.label;
    res.snapshot.accountId = cfg.accountId;

    const std::wstring agyExe = FindAgyCliPath();
    if (agyExe.empty()) {
        res.status = AiQuotaStatus::Unavailable;
        res.errorMessage = L"Нужен официальный модуль agy (для чтения лимитов)";
        return res;
    }

    // Older builds may interpret an unknown command as a prompt.
    // Cache positive verification per executable path to avoid spawning an extra process every poll.
    std::string output;
    DWORD exitCode = 1;
    static std::mutex s_verifiedMutex;
    static std::wstring s_verifiedAgyPath;
    bool alreadyVerified = false;
    {
        std::lock_guard<std::mutex> lock(s_verifiedMutex);
        alreadyVerified = (s_verifiedAgyPath == agyExe);
    }
    if (!alreadyVerified) {
        if (!RunCommandCaptureStdout(agyExe, L"--help", 3000, stop, output, exitCode) || exitCode != 0) {
            res.status = AiQuotaStatus::Error;
            res.errorMessage = L"Не удалось проверить возможности CLI agy";
            return res;
        }
        if (output.find("\n  usage ") == std::string::npos) {
            res.status = AiQuotaStatus::Unavailable;
            res.errorMessage = L"Обновите CLI agy для просмотра квот";
            return res;
        }
        std::lock_guard<std::mutex> lock(s_verifiedMutex);
        s_verifiedAgyPath = agyExe;
    }

    if (!RunCommandCaptureStdout(agyExe, L"usage --json", 10000, stop, output, exitCode)) {
        res.status = AiQuotaStatus::Error;
        res.errorMessage = L"CLI agy не ответил на запрос квот";
        return res;
    }
    if (exitCode != 0) {
        const bool loginRequired = output.find("not authenticated") != std::string::npos ||
                                   output.find("not logged in") != std::string::npos ||
                                   output.find("login required") != std::string::npos ||
                                   output.find("sign in") != std::string::npos;
        res.status = loginRequired ? AiQuotaStatus::AuthRequired : AiQuotaStatus::Error;
        res.errorMessage = loginRequired
            ? L"Требуется вход в аккаунт Google (agy)"
            : L"Ошибка запроса квот в CLI agy";
        return res;
    }

    if (!ParseAntigravityQuotaJson(output, res.snapshot, &res.errorMessage)) {
        res.status = AiQuotaStatus::Error;
        return res;
    }
    res.status = AiQuotaStatus::Ok;
    res.snapshot.sourceLabel = L"agy-usage";
    return res;
}

} // namespace tamado
