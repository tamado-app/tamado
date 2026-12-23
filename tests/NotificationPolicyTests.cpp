#include <cstdlib>
#include <iostream>
#include <string>

#include "app/AppConfig.h"
#include "app/ConfigStore.h"
#include "app/NotificationPolicy.h"

namespace {

int g_failures = 0;

void Expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        ++g_failures;
    }
}

void TestNormalizeVersion() {
    using namespace tamado;
    Expect(NormalizeNotificationVersion("v1.2.0") == "1.2.0", "Strips lowercase v");
    Expect(NormalizeNotificationVersion("V1.2.0") == "1.2.0", "Strips uppercase V");
    Expect(NormalizeNotificationVersion("  v1.2.0-beta.1 \t") == "1.2.0-beta.1", "Trims spaces and v");
    Expect(NormalizeNotificationVersion("1.2.0") == "1.2.0", "Keeps bare version");
    Expect(NormalizeNotificationVersion("   ") == "", "Blank normalizes to empty");
}

void TestQuietBadgeAlwaysWorks() {
    using namespace tamado;
    Expect(ShouldShowUpdateBadge(true, "1.2.0"), "Badge shown when update available");
    Expect(ShouldShowUpdateBadge(true, "v1.2.0"), "Badge shown with v prefix");
    Expect(!ShouldShowUpdateBadge(false, "1.2.0"), "Badge hidden when update not available");
    Expect(!ShouldShowUpdateBadge(true, ""), "Badge hidden when version empty");
    Expect(!ShouldShowUpdateBadge(true, "v"), "Badge hidden when version only v");
}

void TestUpdateToastPolicy() {
    using namespace tamado;

    NotificationSettings settings;
    UpdateNotificationContext ctx;
    ctx.updateAvailable = true;
    ctx.availableVersion = "1.2.0";

    // Default state: show once.
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Show,
           "Default settings show toast for new version");

    // Once dismissed or already shown for 1.2.0: never remind again for the same version.
    settings.dismissedUpdateVersion = "1.2.0";
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Suppress,
           "Same version is suppressed");
    ctx.availableVersion = "v1.2.0";
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Suppress,
           "Same version with v prefix is suppressed");

    // Older version than dismissed is also suppressed.
    ctx.availableVersion = "1.1.9";
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Suppress,
           "Older version than dismissed is suppressed");

    // Even newer version resets suppression and shows again.
    ctx.availableVersion = "1.2.1";
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Show,
           "Newer release shows again even after dismissing earlier release");
    ctx.availableVersion = "2.0.0";
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Show,
           "Major release shows again");

    // Global or per-category switch off: suppressed.
    settings.dismissedUpdateVersion.clear();
    settings.enabled = false;
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Suppress,
           "Global notifications toggle off suppresses toast");
    settings.enabled = true;
    settings.updates = false;
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Suppress,
           "Update notifications toggle off suppresses toast");
    settings.updates = true;

    // Settings already open on Updates tab: no redundant toast.
    ctx.settingsOpenOnUpdates = true;
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Suppress,
           "Suppressed when Settings is already open on General/Updates");
    ctx.settingsOpenOnUpdates = false;

    // ActivityGate paused (sleep, screen off, Win+L, RDP disconnect): defer until return.
    ctx.activityPaused = true;
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Defer,
           "Deferred while ActivityGate is paused");
    ctx.activityPaused = false;

    // Fullscreen game / video: defer when muteInFullscreen is on, show when off.
    ctx.fullscreenActive = true;
    settings.muteInFullscreen = true;
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Defer,
           "Deferred during fullscreen when muteInFullscreen is enabled");
    settings.muteInFullscreen = false;
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Show,
           "Shown during fullscreen only when muteInFullscreen is disabled");

    // No update available: always suppress.
    ctx.updateAvailable = false;
    Expect(EvaluateUpdateToast(settings, ctx) == UpdateToastDecision::Suppress,
           "Suppressed when update is not available");
}

void TestConfigRoundTrip() {
    using namespace tamado;

    UserConfig cfg;
    cfg.notifications.enabled = false;
    cfg.notifications.muteInFullscreen = false;
    cfg.notifications.updates = false;
    cfg.notifications.lowBattery = false;
    cfg.notifications.fullBattery = false;
    cfg.notifications.aiQuotas = false;
    cfg.notifications.soundMode = NotificationSoundMode::Chime;
    cfg.notifications.dismissedUpdateVersion = "1.2.0";

    const std::string json = SerializeConfigJson(cfg);
    UserConfig loaded;
    Expect(ParseConfigJson(json, loaded), "Config JSON with notifications parses");
    Expect(loaded.notifications == cfg.notifications, "All NotificationSettings fields round-trip");

    // Exported backup strips machine-specific dismissedUpdateVersion, keeps user toggles.
    const std::string backup = ExportConfigJson(cfg);
    UserConfig imported;
    imported.notifications.dismissedUpdateVersion = "1.1.5";
    Expect(ImportConfigJson(backup, imported), "Backup JSON imports cleanly");
    Expect(!imported.notifications.enabled && !imported.notifications.updates &&
           !imported.notifications.muteInFullscreen && !imported.notifications.fullBattery &&
           imported.notifications.soundMode == NotificationSoundMode::Chime,
           "Backup preserves user notification toggles");
    Expect(imported.notifications.dismissedUpdateVersion == "1.1.5",
           "Import preserves local dismissedUpdateVersion instead of overwriting from backup");
}

} // namespace

int main() {
    TestNormalizeVersion();
    TestQuietBadgeAlwaysWorks();
    TestUpdateToastPolicy();
    TestConfigRoundTrip();

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return EXIT_FAILURE;
    }
    std::cout << "NotificationPolicyTests: all passed.\n";
    return EXIT_SUCCESS;
}
