#pragma once

#include <string>

#include "app/AppConfig.h"

namespace tamado {

struct UpdateNotificationContext {
    bool updateAvailable = false;
    std::string availableVersion;
    bool activityPaused = false;
    bool fullscreenActive = false;
    bool settingsOpenOnUpdates = false;
};

enum class UpdateToastDecision {
    Suppress,
    Defer,
    Show
};

// Strips whitespace and a leading 'v'/'V' so "v1.2.0" and "1.2.0" compare identically.
std::string NormalizeNotificationVersion(const std::string& raw);

// Pure policy for the one-shot update toast: respects global/category toggles,
// never repeats for the same (or older) release, defers during OS pause or fullscreen.
UpdateToastDecision EvaluateUpdateToast(
    const NotificationSettings& settings,
    const UpdateNotificationContext& ctx);

// Quiet in-app badge (accent dot next to Settings + top tray menu item): always active
// whenever a newer release is known, even if popup toasts are switched off.
bool ShouldShowUpdateBadge(bool updateAvailable, const std::string& availableVersion);

} // namespace tamado
