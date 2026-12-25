#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "app/AppConfig.h"
#include "app/NotificationManager.h"

namespace {

int g_failures = 0;

void Expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        ++g_failures;
    }
}

tamado::BatteryDeviceView MakeDev(
    const wchar_t* id,
    const wchar_t* name,
    int pct,
    bool charging = false,
    tamado::BatteryFreshness fresh = tamado::BatteryFreshness::Fresh,
    const wchar_t* forecast = L"") {
    tamado::BatteryDeviceView d;
    d.id = id;
    d.name = name;
    d.shortName = name;
    d.percent = pct;
    d.isCharging = charging;
    d.isConnected = (fresh == tamado::BatteryFreshness::Fresh);
    d.freshness = fresh;
    d.forecastText = forecast;
    return d;
}

tamado::AiProviderSnapshot MakeAiProv(
    const char* id,
    const wchar_t* label,
    const wchar_t* winLabel,
    double usedPct,
    int64_t resetAt,
    tamado::AiQuotaStatus status = tamado::AiQuotaStatus::Ok,
    bool stale = false) {
    tamado::AiProviderSnapshot p;
    p.providerId = id;
    p.label = label;
    p.status = status;
    p.stale = stale;
    tamado::AiQuotaWindow w;
    w.kind = tamado::AiWindowKind::Session5h;
    w.label = winLabel;
    w.usedPercent = usedPct;
    w.resetAtUnixSec = resetAt;
    p.windows.push_back(w);
    return p;
}

void TestBatteryLowAndCriticalHysteresis() {
    using namespace tamado;
    NotificationManager mgr;
    NotificationSettings settings;
    NotificationDeliveryContext ctx;
    NotificationItem out;

    // 1. Healthy battery -> no alerts.
    BatterySnapshot snap;
    snap.devices.push_back(MakeDev(L"mouse1", L"MX Master 3S", 50));
    mgr.ObserveBatteries(snap, 20, settings, 1000);
    Expect(!mgr.TryPopNext(settings, ctx, out), "50% triggers no battery alert");

    // 2. Drops to 20% with forecast -> triggers BatteryLow once.
    snap.devices[0] = MakeDev(L"mouse1", L"MX Master 3S", 20, false, BatteryFreshness::Fresh, L"2d");
    mgr.ObserveBatteries(snap, 20, settings, 1100);
    Expect(mgr.TryPopNext(settings, ctx, out), "20% triggers BatteryLow");
    Expect(out.kind == NotificationKind::BatteryLow, "Kind is BatteryLow");
    Expect(out.targetId == L"mouse1", "Target id matches device");
    Expect(out.percent == 20 && out.detailText == L"2d", "Carries percent and forecast");
    Expect(!mgr.TryPopNext(settings, ctx, out), "Queue empty after popping");

    // 3. Bounce 19% <-> 20% <-> 25% must NOT re-trigger (hysteresis requires > 20 + 5 = 25%).
    for (int pct : {19, 21, 20, 25, 19, 15}) {
        snap.devices[0] = MakeDev(L"mouse1", L"MX Master 3S", pct);
        mgr.ObserveBatteries(snap, 20, settings, 1200);
        Expect(!mgr.TryPopNext(settings, ctx, out), "Hysteresis blocks repeat before > threshold+5");
    }

    // 4. Drops to critical 5% -> triggers BatteryCritical once (High priority).
    snap.devices[0] = MakeDev(L"mouse1", L"MX Master 3S", 5, false, BatteryFreshness::Fresh, L"4h");
    mgr.ObserveBatteries(snap, 20, settings, 1300);
    Expect(mgr.TryPopNext(settings, ctx, out), "5% triggers BatteryCritical");
    Expect(out.kind == NotificationKind::BatteryCritical, "Kind is BatteryCritical");
    Expect(out.priority == NotificationPriority::High, "Critical battery is High priority");
    Expect(out.percent == 5 && out.detailText == L"4h", "Critical carries forecast");

    // 5. Bounce 4% <-> 10% must NOT re-trigger critical (requires > 5 + 5 = 10%).
    for (int pct : {4, 6, 10, 5}) {
        snap.devices[0] = MakeDev(L"mouse1", L"MX Master 3S", pct);
        mgr.ObserveBatteries(snap, 20, settings, 1400);
        Expect(!mgr.TryPopNext(settings, ctx, out), "Critical hysteresis blocks repeat <= 10%");
    }

    // 6. Charges above 25% (e.g. 30%), then drops back to 18% -> triggers BatteryLow again!
    snap.devices[0] = MakeDev(L"mouse1", L"MX Master 3S", 30, true);
    mgr.ObserveBatteries(snap, 20, settings, 1500);
    Expect(!mgr.TryPopNext(settings, ctx, out), "Charging at 30% triggers nothing");

    snap.devices[0] = MakeDev(L"mouse1", L"MX Master 3S", 18, false);
    mgr.ObserveBatteries(snap, 20, settings, 1600);
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::BatteryLow,
           "After charging above threshold+5%, dropping to 18% triggers BatteryLow again");

    // 7. Stale and charging devices are ignored.
    BatterySnapshot ignored;
    ignored.devices.push_back(MakeDev(L"stale1", L"Old Mouse", 10, false, BatteryFreshness::Stale));
    ignored.devices.push_back(MakeDev(L"chg1", L"Charging Mouse", 10, true, BatteryFreshness::Fresh));
    ignored.devices.push_back(MakeDev(L"nodata1", L"NoData", -1, false, BatteryFreshness::NoData));
    mgr.ObserveBatteries(ignored, 20, settings, 1700);
    Expect(!mgr.TryPopNext(settings, ctx, out), "Stale, charging, and NoData devices never trigger low alerts");

    // 8. Plugging in a device cancels a still-queued deferred low alert.
    NotificationDeliveryContext pausedCtx;
    pausedCtx.fullscreenActive = true;
    BatterySnapshot plug;
    plug.devices.push_back(MakeDev(L"mouse2", L"Mouse 2", 15, false));
    mgr.ObserveBatteries(plug, 20, settings, 1800);
    Expect(mgr.PendingCount() == 1, "Low alert queued during fullscreen");
    plug.devices[0] = MakeDev(L"mouse2", L"Mouse 2", 15, true);
    mgr.ObserveBatteries(plug, 20, settings, 1850);
    Expect(mgr.PendingCount() == 0, "Plugging device in cancels pending low alert");
}

void TestBatteryFullAndChargingHeuristic() {
    using namespace tamado;
    NotificationManager mgr;
    NotificationSettings settings;
    NotificationDeliveryContext ctx;
    NotificationItem out;

    // 1. Startup at 100% must NEVER fire BatteryFull.
    BatterySnapshot snap;
    snap.devices.push_back(MakeDev(L"m1", L"MX Master 3S", 100, true));
    snap.devices.push_back(MakeDev(L"h1", L"HiTune Max5c", 100, false));
    mgr.ObserveBatteries(snap, 20, settings, 1000);
    Expect(!mgr.TryPopNext(settings, ctx, out), "Startup at 100% never fires BatteryFull");

    // 2. Explicit charging below 100% -> reaches 100% -> fires BatteryFull once.
    snap.devices[0] = MakeDev(L"m1", L"MX Master 3S", 80, true);
    mgr.ObserveBatteries(snap, 20, settings, 1100);
    snap.devices[0] = MakeDev(L"m1", L"MX Master 3S", 100, true);
    mgr.ObserveBatteries(snap, 20, settings, 1200);
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::BatteryFull && out.targetId == L"m1",
           "Explicit charging 80% -> 100% triggers BatteryFull");

    // 3. Flicker 99% <-> 100% while on cable does NOT re-trigger BatteryFull (must drop <= 94%).
    snap.devices[0] = MakeDev(L"m1", L"MX Master 3S", 99, true);
    mgr.ObserveBatteries(snap, 20, settings, 1300);
    snap.devices[0] = MakeDev(L"m1", L"MX Master 3S", 100, true);
    mgr.ObserveBatteries(snap, 20, settings, 1400);
    Expect(!mgr.TryPopNext(settings, ctx, out), "99% <-> 100% flicker does not re-trigger BatteryFull");

    // 4. Voltage bounce 97% -> 100% without charging flag must NOT trigger false BatteryFull.
    BatterySnapshot bounce;
    bounce.devices.push_back(MakeDev(L"bt1", L"Headset", 97, false));
    mgr.ObserveBatteries(bounce, 20, settings, 1500);
    bounce.devices[0] = MakeDev(L"bt1", L"Headset", 100, false);
    mgr.ObserveBatteries(bounce, 20, settings, 1600);
    Expect(!mgr.TryPopNext(settings, ctx, out), "97% -> 100% bounce (+3%) does not fire BatteryFull");

    // 5. Heuristic charging without isCharging flag (BT Classic HFP: 85% -> 95% -> 100%) DOES fire BatteryFull!
    BatterySnapshot hfp;
    hfp.devices.push_back(MakeDev(L"bt2", L"Mifa A90", 85, false));
    mgr.ObserveBatteries(hfp, 20, settings, 1700);
    hfp.devices[0] = MakeDev(L"bt2", L"Mifa A90", 95, false);
    mgr.ObserveBatteries(hfp, 20, settings, 1800);
    hfp.devices[0] = MakeDev(L"bt2", L"Mifa A90", 100, false);
    mgr.ObserveBatteries(hfp, 20, settings, 1900);
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::BatteryFull && out.targetId == L"bt2",
           "Heuristic climb 85% -> 95% -> 100% without isCharging triggers BatteryFull");
}

void TestAiQuotaCyclesAndHiddenBlock() {
    using namespace tamado;
    NotificationManager mgr;
    NotificationSettings settings;
    NotificationDeliveryContext ctx;
    NotificationItem out;

    const int64_t resetCycle1 = 1700010000;
    const int64_t resetCycle2 = 1700028000;

    // 1. Silent while AI block is hidden.
    AiQuotaSnapshot hiddenSnap;
    hiddenSnap.providers.push_back(MakeAiProv("codex", L"Codex", L"5h", 95.0, resetCycle1));
    mgr.ObserveAiQuotas(hiddenSnap, false, settings, 1700000000);
    Expect(!mgr.TryPopNext(settings, ctx, out), "AI alerts stay silent while AI block is hidden");

    // 2. Startup at 100% remaining (0% used) never triggers "Recovered".
    AiQuotaSnapshot snap;
    snap.providers.push_back(MakeAiProv("codex", L"Codex", L"5h", 0.0, resetCycle1));
    mgr.ObserveAiQuotas(snap, true, settings, 1700000100);
    Expect(!mgr.TryPopNext(settings, ctx, out), "Startup at 100% remaining triggers no AI alert");

    // 3. Stale or AuthRequired providers are ignored.
    AiQuotaSnapshot staleSnap;
    staleSnap.providers.push_back(MakeAiProv("codex", L"Codex", L"5h", 96.0, resetCycle1, AiQuotaStatus::Ok, true));
    staleSnap.providers.push_back(MakeAiProv("antigravity", L"Gemini", L"5h", 98.0, resetCycle1, AiQuotaStatus::AuthRequired, false));
    mgr.ObserveAiQuotas(staleSnap, true, settings, 1700000200);
    Expect(!mgr.TryPopNext(settings, ctx, out), "Stale and AuthRequired AI snapshots are ignored");

    // 4. Drops to 8% remaining (92% used) -> triggers AiQuotaLow ONCE for cycle 1.
    snap.providers[0] = MakeAiProv("codex", L"Codex", L"5h", 92.0, resetCycle1);
    mgr.ObserveAiQuotas(snap, true, settings, 1700000300);
    Expect(mgr.TryPopNext(settings, ctx, out), "8% remaining triggers AiQuotaLow");
    Expect(out.kind == NotificationKind::AiQuotaLow, "Kind is AiQuotaLow");
    Expect(out.percent == 8 && out.targetId == L"codex" && out.detailText == L"5h",
           "AiQuotaLow carries provider, window, remaining %");

    // 5. Further drops in same reset cycle (with +/- 45s timestamp jitter) do NOT repeat.
    snap.providers[0] = MakeAiProv("codex", L"Codex", L"5h", 97.0, resetCycle1 + 45);
    mgr.ObserveAiQuotas(snap, true, settings, 1700000400);
    snap.providers[0] = MakeAiProv("codex", L"Codex", L"5h", 100.0, resetCycle1 - 30);
    mgr.ObserveAiQuotas(snap, true, settings, 1700000500);
    Expect(!mgr.TryPopNext(settings, ctx, out), "Same reset cycle never repeats AiQuotaLow");

    // 6. Window resets to 100% remaining (0% used) in cycle 2 -> triggers AiQuotaRecovered ONCE.
    snap.providers[0] = MakeAiProv("codex", L"Codex", L"5h", 0.0, resetCycle2);
    mgr.ObserveAiQuotas(snap, true, settings, 1700010100);
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::AiQuotaRecovered && out.percent == 100,
           "Reset to 100% after exhaustion triggers AiQuotaRecovered");

    // 7. Subsequent poll at 95% remaining in cycle 2 does NOT repeat recovery.
    snap.providers[0] = MakeAiProv("codex", L"Codex", L"5h", 5.0, resetCycle2);
    mgr.ObserveAiQuotas(snap, true, settings, 1700010200);
    Expect(!mgr.TryPopNext(settings, ctx, out), "Recovery does not repeat within cycle 2");

    // 8. Dropping <= 10% again in cycle 2 triggers AiQuotaLow once for cycle 2.
    snap.providers[0] = MakeAiProv("codex", L"Codex", L"5h", 90.0, resetCycle2);
    mgr.ObserveAiQuotas(snap, true, settings, 1700015000);
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::AiQuotaLow && out.percent == 10,
           "New reset cycle allows AiQuotaLow once again");
}

void TestQueueOrderFullscreenPauseAndToggles() {
    using namespace tamado;
    NotificationManager mgr;
    NotificationSettings settings;
    NotificationItem out;

    // Enqueue 3 events simultaneously: normal low battery, AI low, and high-priority critical battery.
    BatterySnapshot bats;
    bats.devices.push_back(MakeDev(L"kb1", L"MX Keys", 18));
    bats.devices.push_back(MakeDev(L"m1", L"MX Master", 4));
    mgr.ObserveBatteries(bats, 20, settings, 2000);

    AiQuotaSnapshot ai;
    ai.providers.push_back(MakeAiProv("codex", L"Codex", L"5h", 94.0, 1700050000));
    mgr.ObserveAiQuotas(ai, true, settings, 2000);

    Expect(mgr.PendingCount() == 3, "Three notifications queued");

    // 1. Silent while ActivityGate paused.
    NotificationDeliveryContext ctx;
    ctx.activityPaused = true;
    Expect(!mgr.TryPopNext(settings, ctx, out), "ActivityGate pause defers all notifications");
    ctx.activityPaused = false;

    // 2. Silent while fullscreen & muteInFullscreen is on.
    ctx.fullscreenActive = true;
    Expect(!mgr.TryPopNext(settings, ctx, out), "Fullscreen defers notifications when muteInFullscreen=true");

    // 3. While still deferred in fullscreen, kb1 drops from 18% to 14% -> in-place update without duplicate.
    bats.devices[0] = MakeDev(L"kb1", L"MX Keys", 14);
    mgr.ObserveBatteries(bats, 20, settings, 2100);
    Expect(mgr.PendingCount() == 3, "In-place refresh keeps queue size at 3");

    // 4. Silent while another toast is currently visible.
    ctx.fullscreenActive = false;
    ctx.toastCurrentlyVisible = true;
    Expect(!mgr.TryPopNext(settings, ctx, out), "Wait while a toast is currently visible");
    ctx.toastCurrentlyVisible = false;

    // 5. Deliver in order: High priority (m1 critical 4%) first, then kb1 (refreshed 14%), then Codex AI (6%).
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::BatteryCritical && out.targetId == L"m1",
           "First delivered is High-priority BatteryCritical");
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::BatteryLow &&
           out.targetId == L"kb1" && out.percent == 14,
           "Second delivered is kb1 BatteryLow with refreshed 14%");
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::AiQuotaLow && out.targetId == L"codex",
           "Third delivered is Codex AiQuotaLow");
    Expect(!mgr.TryPopNext(settings, ctx, out), "Queue empty after delivering all 3");

    // 6. Disabling global switch prunes queued non-crash notifications immediately.
    UpdateNotificationContext updCtx;
    updCtx.updateAvailable = true;
    updCtx.availableVersion = "1.3.0";
    mgr.ObserveUpdate(updCtx, settings);
    Expect(mgr.PendingCount() == 1, "Update queued");

    settings.enabled = false;
    Expect(!mgr.TryPopNext(settings, ctx, out), "Master toggle off suppresses queued update");
    Expect(mgr.PendingCount() == 0, "Disabled categories are pruned from queue");

    // 7. Per-category toggles suppress only their category.
    settings.enabled = true;
    settings.lowBattery = false;
    settings.fullBattery = false;
    settings.aiQuotas = false;
    settings.updates = false;
    BatterySnapshot b2;
    b2.devices.push_back(MakeDev(L"m9", L"Mouse 9", 10));
    mgr.ObserveBatteries(b2, 20, settings, 3000);
    mgr.ObserveUpdate(updCtx, settings);
    Expect(mgr.PendingCount() == 0, "All category toggles off emit 0 notifications");

    // 8. ForgetDevice clears device state and queued notifications.
    settings.lowBattery = true;
    mgr.ObserveBatteries(b2, 20, settings, 3100);
    Expect(mgr.PendingCount() == 1, "m9 low queued");
    mgr.ForgetDevice(L"m9");
    Expect(mgr.PendingCount() == 0, "ForgetDevice removes queued alert for m9");
}

void TestBatteryReconnectAndIdChangeDedupe() {
    using namespace tamado;
    NotificationManager mgr;
    NotificationSettings settings;
    NotificationDeliveryContext ctx;
    NotificationItem out;

    // 1. Device arrives over BLE at 15% -> triggers BatteryLow once.
    BatterySnapshot snap;
    auto d1 = MakeDev(L"ble:aa:bb:cc:dd:ee:ff", L"UGREEN HiTune Max5c", 15);
    d1.category = DeviceCategory::Headset;
    snap.devices.push_back(d1);
    mgr.ObserveBatteries(snap, 20, settings, 1000);
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::BatteryLow,
           "Initial low battery fires once");
    mgr.ClearActiveNotification();

    // 2. Same headphones reconnect with a different transport ID and LE_ prefix -> 0 duplicates.
    BatterySnapshot snap2;
    auto d2 = MakeDev(L"btclassic:11:22:33:44:55:66", L"LE_UGREEN HiTune Max5c", 15);
    d2.category = DeviceCategory::Other;
    snap2.devices.push_back(d2);
    mgr.ObserveBatteries(snap2, 20, settings, 1020);
    Expect(!mgr.TryPopNext(settings, ctx, out),
           "Bluetooth reconnect under new d.id + LE_ prefix must not duplicate BatteryLow");

    // 3. Same headphones merge under a ContainerId GUID at 14% -> still 0 duplicates.
    BatterySnapshot snap3;
    auto d3 = MakeDev(L"{11111111-2222-3333-4444-555555555555}", L"UGREEN HiTune Max5c", 14);
    d3.containerId = L"{11111111-2222-3333-4444-555555555555}";
    d3.category = DeviceCategory::Headset;
    snap3.devices.push_back(d3);
    mgr.ObserveBatteries(snap3, 20, settings, 1050);
    Expect(!mgr.TryPopNext(settings, ctx, out),
           "ContainerId merge must not duplicate BatteryLow");

    // 4. Drops to critical 5% under the merged ID -> triggers BatteryCritical once with updated targetId.
    d3.percent = 5;
    snap3.devices[0] = d3;
    mgr.ObserveBatteries(snap3, 20, settings, 1100);
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::BatteryCritical &&
           out.targetId == d3.id,
           "Critical drop after ID migration fires once with new targetId");

    // 5. While BatteryCritical toast is currently visible (activeDedupeKey_ not cleared),
    //    no duplicate can enqueue behind it.
    BatterySnapshot snap4;
    auto d4 = MakeDev(L"tws:aa:bb:cc:dd:ee:ff", L"UGREEN HiTune Max5c", 4);
    snap4.devices.push_back(d4);
    mgr.ObserveBatteries(snap4, 20, settings, 1105);
    Expect(mgr.PendingCount() == 0,
           "Active toast dedupe blocks duplicate queue entry while toast is visible");
    mgr.ClearActiveNotification();

    // 6. ForgetDevice clears both primary state and alias so a re-added device can alert again.
    mgr.ForgetDevice(d4.id);
    mgr.ObserveBatteries(snap4, 20, settings, 1200);
    Expect(mgr.TryPopNext(settings, ctx, out) && out.kind == NotificationKind::BatteryCritical,
           "After ForgetDevice, re-seen device alerts cleanly again");
}

} // namespace

int main() {
    TestBatteryLowAndCriticalHysteresis();
    TestBatteryFullAndChargingHeuristic();
    TestAiQuotaCyclesAndHiddenBlock();
    TestQueueOrderFullscreenPauseAndToggles();
    TestBatteryReconnectAndIdChangeDedupe();

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return EXIT_FAILURE;
    }
    std::cout << "NotificationManagerTests: all passed.\n";
    return EXIT_SUCCESS;
}
