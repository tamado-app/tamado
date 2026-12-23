#include "app/NotificationPolicy.h"

#include <algorithm>
#include <cctype>

#include "app/UpdateLogic.h"

namespace tamado {

std::string NormalizeNotificationVersion(const std::string& raw) {
    size_t b = 0;
    size_t e = raw.size();
    while (b < e && std::isspace(static_cast<unsigned char>(raw[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
    if (b < e && (raw[b] == 'v' || raw[b] == 'V')) ++b;
    return raw.substr(b, e - b);
}

bool ShouldShowUpdateBadge(bool updateAvailable, const std::string& availableVersion) {
    return updateAvailable && !NormalizeNotificationVersion(availableVersion).empty();
}

UpdateToastDecision EvaluateUpdateToast(
    const NotificationSettings& settings,
    const UpdateNotificationContext& ctx) {
    if (!ShouldShowUpdateBadge(ctx.updateAvailable, ctx.availableVersion)) {
        return UpdateToastDecision::Suppress;
    }
    if (!settings.enabled || !settings.updates) {
        return UpdateToastDecision::Suppress;
    }

    const std::string availNorm = NormalizeNotificationVersion(ctx.availableVersion);
    const std::string dismissedNorm = NormalizeNotificationVersion(settings.dismissedUpdateVersion);
    if (!dismissedNorm.empty()) {
        if (availNorm == dismissedNorm) {
            return UpdateToastDecision::Suppress;
        }
        const SemVer availVer = ParseSemVer(availNorm);
        const SemVer dismissedVer = ParseSemVer(dismissedNorm);
        if (availVer.valid && dismissedVer.valid && CompareSemVer(availVer, dismissedVer) <= 0) {
            return UpdateToastDecision::Suppress;
        }
    }

    if (ctx.settingsOpenOnUpdates) {
        return UpdateToastDecision::Suppress;
    }
    if (ctx.activityPaused) {
        return UpdateToastDecision::Defer;
    }
    if (ctx.fullscreenActive && settings.muteInFullscreen) {
        return UpdateToastDecision::Defer;
    }
    return UpdateToastDecision::Show;
}

} // namespace tamado
