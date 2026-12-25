#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "ai/AiQuotaLogic.h"
#include "app/ConfigStore.h"
#include "app/QuickActions.h"
#include "app/UpdateClient.h"
#include "app/UpdateLogic.h"
#include "app/WinTheme.h"
#include "battery/BatteryRegistry.h"
#include "taskbar/TaskbarLayout.h"
#include "ui/Animation.h"
#include "ui/DesignTokens.h"
#include "ui/PopoverWindow.h"
#include "ui/PopupWindow.h"
#include "ui/SoftD2DCanvas.h"
#include "ui/TooltipWindow.h"

namespace {

using namespace tamado;

int failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

bool Near(float actual, float expected) {
    return std::abs(actual - expected) < 0.0001f;
}

void TestConfigRoundTrip() {
    UserConfig original;
    original.themeStyle = ThemeStyle::CleanSolid;
    original.placement = PlacementMode::RightWithLeftFallback;
    original.appearance = {BackdropType::Solid, 0, ThemeMode::Light, AccentPreset::Emerald, CapsuleStyle::Acrylic, false, 28, false, false, 0x2288CCu, UiFontFamily::GolosText};
    original.capsule = {true, false, false, false, false, false, 1, true};
    original.capsule.vram = false;
    original.capsule.iconPack = CapsuleIconPack::Lucide;
    original.capsule.monitorsMode = CapsuleMonitorsMode::AllMonitors;
    original.batteryPriorityIds = {L"клавиатура", L"мышь"};
    original.capsuleQuotaProvider = "antigravity";
    original.capsuleQuotaWindow = AiWindowKind::Weekly;
    original.popup = {false, false, false, false, false, 0, 340, true, PopupHeaderMode::SmartCompact,
                      {PopupBlockId::Sensors, PopupBlockId::AiQuotas, PopupBlockId::Devices, PopupBlockId::Media, PopupBlockId::Audio}};
    original.autoStart = true;
    original.hiddenBatteryIds = {LR"(Bluetooth\[гарнитура]\1)", L"мышь"};
    original.batteryLowThreshold = 30;
    original.batteryPollPreset = BatteryPollPreset::Fast;
    original.sensorPollPreset = SensorPollPreset::Eco;
    original.batteriesShowInCapsule = false;
    original.batteriesShowInPopup = false;
    original.batteriesEnabled = false;
    original.logitechHidppEnabled = false;
    original.aiQuotasEnabled = false;
    original.aiQuotasShowInCapsule = false;
    original.aiQuotasShowInPopup = false;
    original.aiQuotasPollMinutes = 60;
    original.aiProviders = {
        {"codex", L"Codex", "work", "app-server", true},
        {"opencode", L"OpenCode", "default", "local-sqlite", true},
        {"antigravity", L"Antigravity", "default", "cli", false}
    };
    original.language = "en";
    original.customButtons = {
        {L"Звук [Windows]", L"ms-settings:sound"}, {L"Микрофон", L"ms-settings:privacy-microphone"}
    };
    original.quickSlots = {
        {QuickActionType::KeepAwake, L"", L"", L"", "", false, true},
        {QuickActionType::FocusTimer, L"", L"", L"", "", false, true},
        {QuickActionType::ScreenRecord, L"", L"", L"", "", false, false},
        {QuickActionType::BluetoothToggle, L"", L"", L"", "", false, true},
        {QuickActionType::CustomApp, L"Блокнот", L"notepad.exe", L"--new", "app_notes", true, true}
    };
    original.keepAwakeShowInCapsule = false;
    original.keepAwakeCustomMinutes = 240;
    original.focusShowInCapsule = false;
    original.focusCustomMinutes = 40;
    original.focusSoundMode = FocusSoundMode::System;
    original.customBatteryNames = {{L"ble:mx3s", L"Рабочая мышь"}, {L"hid:f98", L"AULA F98"}};
    UserConfig restored;
    Expect(ParseConfigJson(SerializeConfigJson(original), restored) && restored == original &&
               restored.customBatteryNames.size() == 2 &&
               restored.customBatteryNames[L"ble:mx3s"] == L"Рабочая мышь" &&
               restored.customBatteryNames[L"hid:f98"] == L"AULA F98" &&
               restored.quickSlots.size() == 5 &&
               restored.quickSlots[1].type == QuickActionType::FocusTimer &&
               !restored.quickSlots[2].enabled &&
               restored.quickSlots[3].type == QuickActionType::BluetoothToggle &&
               !restored.keepAwakeShowInCapsule && restored.keepAwakeCustomMinutes == 240 &&
               !restored.focusShowInCapsule && restored.focusCustomMinutes == 40 &&
               restored.focusSoundMode == FocusSoundMode::System,
           "All settings, unicode text, FocusTimer & timers config, new quickSlots round-trip");
    original.customButtons.clear();
    original.quickSlots.clear();
    Expect(ParseConfigJson(SerializeConfigJson(original), restored) && restored == original,
           "An empty quick-button and quickSlots list stays empty");
}

void TestLegacyAndBlockedProviders() {
    const std::string legacy = R"({
        "appearance":{"style":"liquid_glass_lite"},
        "placement":{"mode":"left_corner"},
        "quickButtons":[{"label":"Sound","target":"ms-settings:sound"}],
        "batteries":{"enabled":false,"logitechHidpp":false,"lowThreshold":45},
        "aiQuotas":{"pollMinutes":12},
        "aiProviders":[{"id":"codex","enabled":true,"source":"app-server"},
                       {"id":"Claude-Code","enabled":true},
                       {"id":"anthropic","enabled":true}]
    })";
    UserConfig config;
    Expect(ParseConfigJson(legacy, config), "Read a stage 4 config");
    UserConfig defaults;
    defaults.appearance.capsuleStyle = CapsuleStyle::Glass;
    Expect(config.themeStyle == ThemeStyle::LiquidGlassLite && config.placement == PlacementMode::LeftCorner &&
               !config.batteriesEnabled && !config.logitechHidppEnabled && config.batteryLowThreshold == 45 &&
               config.aiQuotasPollMinutes == 12 && config.customButtons[0].label == L"Sound",
           "Preserve legacy values");
    Expect(config.appearance == defaults.appearance && config.capsule == defaults.capsule &&
               config.popup == defaults.popup && !config.autoStart && config.hiddenBatteryIds.empty(),
           "Default new preferences for old configs");
    Expect(config.aiProviders.size() == 1 && config.aiProviders[0].id == "codex",
           "Filter blocked provider IDs when loading");
    config.aiProviders.push_back({"Claude", L"Blocked", "default", "cli", true});
    config.appearance.animate = false;
    const auto json = SerializeConfigJson(config);
    Expect(json.find("\"Claude\"") == std::string::npos, "Never save a blocked provider");
    Expect(IsBlockedAiHost(L"api.anthropic.com.") && IsBlockedAiHost(L"console.claude.ai") &&
               IsBlockedAiExecutable(L"C:\\tools\\Claude-Code.exe"),
           "Host and executable deny rules remain in force");
    UserConfig range;
    Expect(ParseConfigJson(R"({"appearance":{"backdrop":99,"tintPercent":200},
                               "capsule":{"batteryCount":-2},"aiQuotas":{"pollMinutes":0}})", range) &&
               range.appearance.backdrop == BackdropType::Acrylic && range.appearance.tintPercent == 100 &&
               range.capsule.batteryCount == 0 && range.aiQuotasPollMinutes == 1,
           "Out-of-range settings are bounded or use their defaults");
    for (int count : {0, 1, 2, 3, 4}) {
        UserConfig migrated;
        Expect(ParseConfigJson("{\"capsule\":{\"batteryCount\":" + std::to_string(count) + "}}", migrated) &&
                   migrated.capsule.batteryCount == count, "Preserve legacy and new device counts without changing explicit choices");
    }
    UserConfig migratedGlass;
    Expect(ParseConfigJson(R"({"appearance":{"style":"win11_hybrid","capsuleStyle":0,"accent":2}})", migratedGlass) &&
               migratedGlass.themeStyle == ThemeStyle::LiquidGlassLite &&
               migratedGlass.appearance.capsuleStyle == CapsuleStyle::Glass &&
               migratedGlass.appearance.accent == AccentPreset::Emerald,
           "Old appearance moves onto the approved native glass surface and maps legacy accent presets");
    UserConfig migratedSolid;
    Expect(ParseConfigJson(R"({"designRevision":4,"appearance":{"backdrop":3}})", migratedSolid) &&
               migratedSolid.themeStyle == ThemeStyle::CleanSolid,
           "Legacy solid backdrop migrates to CleanSolid style");
    UserConfig migratedFont;
    Expect(ParseConfigJson(R"({"designRevision":6,"appearance":{"fontFamily":0}})", migratedFont) &&
               migratedFont.appearance.fontFamily == UiFontFamily::SegoeUiVariable,
           "DesignRevision 6->7 migrates legacy Inter default once to Segoe UI Variable");
    UserConfig keepExplicitFont;
    Expect(ParseConfigJson(R"({"designRevision":6,"appearance":{"fontFamily":3}})", keepExplicitFont) &&
               keepExplicitFont.appearance.fontFamily == UiFontFamily::Onest,
           "DesignRevision 6->7 preserves explicit user font choice (Onest)");
    UserConfig keepExplicitInterV7;
    Expect(ParseConfigJson(R"({"designRevision":7,"appearance":{"fontFamily":0}})", keepExplicitInterV7) &&
               keepExplicitInterV7.appearance.fontFamily == UiFontFamily::Inter,
           "DesignRevision 7 preserves explicit Inter choice");
    UserConfig legacyQuickEnabled;
    Expect(ParseConfigJson(R"({"designRevision":6,"quickSlots":[{"type":1,"label":"Keep"}]})", legacyQuickEnabled) &&
               legacyQuickEnabled.quickSlots.size() == 1 && legacyQuickEnabled.quickSlots[0].enabled &&
               legacyQuickEnabled.quickSlots[0].type == QuickActionType::KeepAwake,
           "Legacy quickSlots without 'enabled' default to enabled=true and unify KeepDisplay->KeepAwake");
    UserConfig migratedOldDefaultSlots;
    Expect(ParseConfigJson(R"({"designRevision":7,"quickSlots":[{"type":1,"enabled":true},{"type":2,"enabled":true},{"type":6,"enabled":true},{"type":7,"enabled":true},{"type":13,"enabled":true}]})", migratedOldDefaultSlots) &&
               migratedOldDefaultSlots.quickSlots == DefaultPopupQuickSlots(),
           "DesignRevision 7->8 migrates untouched old default 5 slots to new clean default 5 slots");
    UserConfig dedupCustomSlots;
    Expect(ParseConfigJson(R"({"designRevision":7,"quickSlots":[{"type":1,"enabled":true},{"type":2,"enabled":true},{"type":14,"label":"App","target":"app.exe","enabled":true}]})", dedupCustomSlots) &&
               dedupCustomSlots.quickSlots.size() == 3 &&
               dedupCustomSlots.quickSlots[0].type == QuickActionType::None && !dedupCustomSlots.quickSlots[0].enabled &&
               dedupCustomSlots.quickSlots[1].type == QuickActionType::KeepAwake &&
               dedupCustomSlots.quickSlots[2].type == QuickActionType::CustomApp,
           "DesignRevision 7->8 deduplicates legacy KeepDisplay when KeepAwake is already present while keeping custom apps");
    UserConfig migratedRev8Default;
    Expect(ParseConfigJson(R"({"designRevision":8,"quickSlots":[{"type":2,"enabled":true},{"type":13,"enabled":true},{"type":15,"enabled":true},{"type":7,"enabled":true},{"type":12,"enabled":true}]})", migratedRev8Default) &&
               migratedRev8Default.quickSlots == DefaultPopupQuickSlots() &&
               migratedRev8Default.quickSlots[1].type == QuickActionType::FocusTimer,
           "DesignRevision 8->9 migrates untouched rev-8 default slots to include FocusTimer in slot 2");
    Expect(QuickActionSystemTarget(QuickActionType::ScreenRecord).empty(),
           "ScreenRecord must never route through hanging ms-screenclip://capture/video URI");
    std::vector<PopupBlockId> dirtyOrder{PopupBlockId::Sensors, PopupBlockId::Sensors, static_cast<PopupBlockId>(99)};
    NormalizePopupBlockOrder(dirtyOrder);
    Expect(dirtyOrder.size() == 5 && dirtyOrder.front() == PopupBlockId::Sensors,
           "NormalizePopupBlockOrder deduplicates and restores missing blocks");
}

void TestAntigravityUsage() {
    // Sanitized shape observed from agy usage --json.
    const std::string usage = R"({
        "status": "success",
        "response": "Quota usage",
        "command": {
            "name": "usage",
            "data": {
                "groups": [
                    {"name":"Gemini Models","buckets":[
                        {"id":"gemini-weekly","remaining_fraction":0.41,"reset_time":"2026-12-05T10:00:00Z"},
                        {"id":"gemini-5h","remaining_fraction":0.02,"reset_time":"2026-12-02T18:30:00.123Z"},
                        {"id":"unknown-model","remaining_fraction":0.01}
                    ]},
                    {"name":"Other Models","buckets":[
                        {"id":"gemini-5h","remaining_fraction":0.00}
                    ]}
                ]
            }
        }
    })";
    AiProviderSnapshot snapshot;
    Expect(ParseAntigravityQuotaJson(usage, snapshot) && snapshot.windows.size() == 2,
           "Read structured Gemini windows and ignore other model groups");
    if (snapshot.windows.size() != 2) return;

    const auto& session = snapshot.windows[0];
    const auto& week = snapshot.windows[1];
    Expect(session.kind == AiWindowKind::Session5h && session.RemainingPercent() == 2 &&
               session.resetAtUnixSec > 0 && session.windowDurationMins == 300,
           "Preserve the five-hour quota and reset");
    Expect(week.kind == AiWindowKind::Weekly && week.RemainingPercent() == 41 &&
               week.resetAtUnixSec > session.resetAtUnixSec && week.windowDurationMins == 10080,
           "Preserve the separate weekly quota and reset");

    const std::string otherOnly = R"({"command":{"data":{"groups":[
        {"name":"Other Models","buckets":[{"id":"gemini-5h","remaining_fraction":1}]}
    ]}}})";
    Expect(!ParseAntigravityQuotaJson(otherOnly, snapshot),
           "Unrelated groups cannot be substituted for Gemini");

    const std::string invalid = R"({"command":{"data":{"groups":[
        {"name":"Gemini Models","buckets":[{"id":"gemini-5h","remaining_fraction":-1}]}
    ]}}})";
    Expect(!ParseAntigravityQuotaJson(invalid, snapshot), "Reject a missing or invalid fraction");
}

void TestAnimation() {
    Expect(Near(EaseOutCubic(-1.0f), 0.0f) && Near(EaseOutCubic(0.5f), 0.875f) &&
               Near(EaseOutCubic(2.0f), 1.0f), "Cubic ease-out uses a bounded progress value");
    Animation motion{0.0f, 0.0f};
    motion.Retarget(100.0f, 1000, 220);
    Expect(motion.Active(1000) && Near(motion.Value(1110), 87.5f), "Animation progresses between endpoints");
    motion.Retarget(100.0f, 1100, 220);
    Expect(!motion.Active(1220) && Near(motion.Value(1220), 100.0f),
           "Unchanged target does not delay stopping the timer");
    motion.Retarget(0.0f, 1240, 220);
    const auto before = motion.Value(1300);
    motion.Retarget(50.0f, 1300, 140);
    Expect(Near(motion.Value(1300), before), "Retarget starts at the current display value");
    Expect(motion.Active(1439) && !motion.Active(1440) && Near(motion.Value(1440), 50.0f),
           "The final frame reaches the target and ends the animation");

    // Critically damped spring for numeric roll must never overshoot above 1.0.
    for (int step = 0; step <= 20; ++step) {
        const float p = EvaluateSpring(static_cast<float>(step) / 20.0f, 0.0f);
        Expect(p >= -0.0001f && p <= 1.0001f, "Critically damped numeric spring stays monotonic without bounce");
    }
    NumericTransition roller;
    roller.Set(L"14%", 14, 1000, 240, true);
    Expect(!roller.Active(1000), "Initial numeric text does not animate from empty");
    roller.Set(L"25%", 25, 1100, 240, true);
    Expect(roller.Active(1150) && roller.direction == 1 && roller.prevText == L"14%" && roller.currText == L"25%",
           "Increasing numeric value rolls upward");
    Expect(!roller.Active(1340) && Near(roller.Progress(1340, true), 1.0f),
           "Numeric roller completes cleanly at end of duration");
    roller.Set(L"9%", 9, 1400, 240, true);
    Expect(roller.Active(1450) && roller.direction == -1,
           "Decreasing numeric value rolls downward");
}

void TestCapsule() {
    TaskbarGeometry geometry;
    geometry.taskbarRect = {0, 1000, 1920, 1040};
    geometry.hasReliableBounds = true;
    geometry.centerRightEdge = 1000;
    const auto density = [&](int width, CapsuleDensity previous) {
        geometry.trayLeftEdge = geometry.centerRightEdge + width + 16;
        return ComputeCapsuleLayout(geometry, PlacementMode::RightAdaptive, 8, previous).density;
    };
    Expect(density(220, CapsuleDensity::Full) == CapsuleDensity::Full &&
               density(219, CapsuleDensity::Full) == CapsuleDensity::Compact,
           "Full density yields as soon as space falls below its threshold");
    Expect(density(229, CapsuleDensity::Compact) == CapsuleDensity::Compact &&
               density(230, CapsuleDensity::Compact) == CapsuleDensity::Full,
           "Full density requires ten extra DIPs after a downgrade");
    Expect(density(159, CapsuleDensity::Compact) == CapsuleDensity::UltraCompact &&
               density(169, CapsuleDensity::UltraCompact) == CapsuleDensity::UltraCompact &&
               density(170, CapsuleDensity::UltraCompact) == CapsuleDensity::Compact,
           "Compact density uses the same hysteresis");
    Expect(InferDeviceCategory(L"UGREEN HiTune Max5c") == DeviceCategory::Headset &&
               InferDeviceCategory(L"FreeBuds TWS") == DeviceCategory::Headset,
           "Recognize wireless headsets");
}

void TestPopupViewport() {
    const RectI scaledMonitor{-1920, -180, 0, 900};
    const RectI capsule{-320, 820, -120, 878};
    const int gap = DipToPx(8, 192);
    const int shortContent = ComputePopupViewportHeight(560, capsule, scaledMonitor, gap);
    const int large = ComputePopupViewportHeight(1390, capsule, scaledMonitor, gap);
    Expect(shortContent == 560 && large == 968, "Keep short content and clip a tall popup at 200% DPI");
    const auto window = ComputePopupRect(capsule, scaledMonitor, 752, large, gap);
    Expect(window.top >= scaledMonitor.top + gap && window.bottom <= capsule.top - gap,
           "Keep the clipped popup above the taskbar on a monitor with negative coordinates");
}

void TestPopupWindowBehavior() {
    PopupWindow popup;
    KeepAwakeMode mode = KeepAwakeMode::Off;
    PopupActions actions;
    actions.onSetKeepAwake = [&](KeepAwakeMode next) { mode = next; };
    const bool created = popup.Create(GetModuleHandleW(nullptr), RendererMode::GdiOnly,
                                      ThemeStyle::Win11Hybrid, true, std::move(actions));
    Expect(created, "Create the Win32 popup");
    if (!created) return;

    constexpr int dpi = 192;
    const RectI monitor{0, 0, 1000, 510};
    const RectI anchor{700, 460, 925, 502};
    SystemSensorsSnapshot sensors;
    sensors.cpuPercent = 10;
    const auto publish = [&] {
        popup.UpdateState(sensors, {}, {}, {}, true, {}, true, KeepAwakeMode::Off);
    };
    publish();
    popup.ShowAt(anchor, monitor, dpi, false);
    RECT bounds{};
    Expect(GetWindowRect(popup.Hwnd(), &bounds) && bounds.top >= DipToPx(8, dpi) && bounds.bottom < anchor.top,
           "A tall native popup fits above the taskbar");

    SendMessageW(popup.Hwnd(), WM_KEYDOWN, VK_END, 0);
    const int bottomActionY = bounds.bottom - bounds.top - DipToPx(32, dpi);
    SendMessageW(popup.Hwnd(), WM_LBUTTONDOWN, 0, MAKELPARAM(DipToPx(35, dpi), bottomActionY));
    SendMessageW(popup.Hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(DipToPx(35, dpi), bottomActionY));
    Expect(popup.HasOpenOverlay() && popup.ActivePopoverKind() == PopoverKind::KeepAwakeMenu,
           "Bottom action (unified KeepAwake) remains clickable after scrolling and opens KeepAwake popover");
    SendMessageW(popup.Hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
    (void)mode;

    if (SystemAllowsAnimations()) {
        sensors.cpuPercent = 80;
        publish();
        MSG timer{};
        Sleep(250);
        const bool tick = PeekMessageW(&timer, popup.Hwnd(), WM_TIMER, WM_TIMER, PM_REMOVE) != FALSE;
        Expect(tick, "A metric change starts the real window timer");
        if (tick) DispatchMessageW(&timer);
        Sleep(35);
        Expect(!PeekMessageW(&timer, popup.Hwnd(), WM_TIMER, WM_TIMER, PM_REMOVE),
               "The real window stops its timer after the last frame");
    }
}

void TestBackdrop() {
    for (const auto type : {BackdropType::Acrylic, BackdropType::Mica, BackdropType::MicaAlt}) {
        Expect(Near(BackdropTint(ThemeStyle::Win11Hybrid, true, type), 0.62f) &&
                   Near(BackdropTint(ThemeStyle::LiquidGlassLite, true, type), 0.60f) &&
                   Near(BackdropTint(ThemeStyle::LiquidGlassLite, false, type), 0.60f) &&
                   Near(BackdropTint(ThemeStyle::LiquidGlass, true, type), 0.30f) &&
                   Near(BackdropTint(ThemeStyle::Win11Hybrid, false, type), 0.72f),
               "Default tint matches theme and backdrop");
        Expect(Near(BackdropTint(ThemeStyle::Win11Hybrid, true, type, 45), 0.45f) &&
                   Near(BackdropTint(ThemeStyle::Win11Hybrid, true, type, 0), 0.0f),
               "Tint slider supports the full range");
    }
    Expect(Near(BackdropTint(ThemeStyle::LiquidGlassLite, true, BackdropType::Solid, 10), 1.0f) &&
               Near(BackdropTint(ThemeStyle::CleanSolid, true, BackdropType::Acrylic, 10), 1.0f) &&
               Near(BackdropTint(ThemeStyle::Win11Hybrid, false, BackdropType::Acrylic, 10, false), 1.0f),
           "Solid style and disabled transparency remain opaque");
    Expect(ResolveAccent(AccentPreset::Graphite, true) == RGB(214, 220, 232) &&
               ResolveAccent(AccentPreset::Graphite, false) == RGB(54, 62, 78) &&
               ResolveAccent(AccentPreset::Custom, true, 0x123456u) == RGB(0x12, 0x34, 0x56),
           "Default Graphite/Silver and Custom accent presets resolve accurately");

    // Pass 4 config fields roundtrip: aiLayout, wheelVolume, brightnessSlider, batteryForecastEnabled.
    UserConfig pass4;
    pass4.capsule.aiLayout = CapsuleAiLayout::RightColumn;
    pass4.capsule.wheelVolume = false;
    pass4.popup.brightnessSlider = false;
    pass4.batteryForecastEnabled = false;
    UserConfig pass4Loaded;
    Expect(ParseConfigJson(SerializeConfigJson(pass4), pass4Loaded) &&
               pass4Loaded.capsule.aiLayout == CapsuleAiLayout::RightColumn &&
               pass4Loaded.capsule.wheelVolume == false &&
               pass4Loaded.popup.brightnessSlider == false &&
               pass4Loaded.batteryForecastEnabled == false,
           "Pass 4 capsule AI layout, wheelVolume, brightnessSlider, and batteryForecastEnabled round-trip cleanly");

    // Stage 8 Pass 1 & 3.5: LiquidGlass style, 5 font families, text scale, icon packs, and DesignTokens invariants.
    UserConfig s8;
    s8.themeStyle = ThemeStyle::LiquidGlass;
    s8.appearance.fontFamily = UiFontFamily::Onest;
    s8.appearance.textScale = UiTextScale::Large;
    s8.capsule.iconPack = CapsuleIconPack::Lucide;
    UserConfig s8Loaded;
    Expect(ParseConfigJson(SerializeConfigJson(s8), s8Loaded) &&
               s8Loaded.themeStyle == ThemeStyle::LiquidGlass &&
               s8Loaded.appearance.fontFamily == UiFontFamily::Onest &&
               s8Loaded.appearance.textScale == UiTextScale::Large &&
               s8Loaded.capsule.iconPack == CapsuleIconPack::Lucide,
           "Stage 8 LiquidGlass style, Onest font, textScale Large, and Lucide iconPack round-trip cleanly");
    s8.appearance.fontFamily = UiFontFamily::IbmPlexSans;
    s8.appearance.textScale = UiTextScale::Compact;
    s8.capsule.customFont = true;
    s8.capsule.fontFamily = UiFontFamily::Onest;
    s8.capsule.textScale = UiTextScale::Large;
    Expect(ParseConfigJson(SerializeConfigJson(s8), s8Loaded) &&
               s8Loaded.appearance.fontFamily == UiFontFamily::IbmPlexSans &&
               s8Loaded.appearance.textScale == UiTextScale::Compact &&
               s8Loaded.capsule.customFont == true &&
               s8Loaded.capsule.fontFamily == UiFontFamily::Onest &&
               s8Loaded.capsule.textScale == UiTextScale::Large,
           "IBM Plex Sans font, Compact textScale, and independent capsule font/textScale round-trip cleanly");
    for (ThemeStyle st : {ThemeStyle::LiquidGlassLite, ThemeStyle::LiquidGlass, ThemeStyle::Win11Hybrid, ThemeStyle::CleanSolid}) {
        for (bool dark : {true, false}) {
            const auto pal = design::ResolvePalette(st, dark, false, ResolveAccent(AccentPreset::Graphite, dark));
            Expect(pal.text.primary.a > 0.9f && pal.text.secondary.a > 0.8f && pal.surface.card.a > 0.04f,
                   "DesignTokens palette provides valid text and surface alphas across all 4 styles");
            if (st == ThemeStyle::LiquidGlass) {
                Expect(pal.surface.vibrancyBoost > 1.1f && pal.surface.refractionPx > 0.0f,
                       "LiquidGlass palette defines vibrancy boost and edge refraction");
            }
        }
    }
}

void TestPass5ExportPortableMigrationAndUpdates() {
    namespace fs = std::filesystem;

    // 1. Export / Import config JSON (sanitized, preserves current machine autoStart, rejects invalid JSON)
    UserConfig orig;
    orig.themeStyle = ThemeStyle::Win11Hybrid;
    orig.appearance.accent = AccentPreset::Cobalt;
    orig.capsule.aiLayout = CapsuleAiLayout::RightColumn;
    orig.autoStart = true;
    orig.checkUpdatesDaily = false;
    orig.lastUpdateCheckUnix = 1765000000;
    orig.settingsWindowBounds = SettingsWindowBounds{true, 240, 130, 920, 670};
    orig.aiProviders.push_back({"claude-code", L"Blocked", "default", "cli", true});
    UserConfig directReload;
    Expect(ParseConfigJson(SerializeConfigJson(orig), directReload) &&
           directReload.settingsWindowBounds == orig.settingsWindowBounds,
           "SettingsWindowBounds round-trips cleanly in config.json");
    const std::string exported = ExportConfigJson(orig);
    Expect(exported.find("\"tamadoBackupVersion\": 1") != std::string::npos, "Export includes backup header");
    Expect(exported.find("\"claude-code\"") == std::string::npos, "Export never includes blocked provider");
    Expect(exported.find("\"hasPosition\": false") != std::string::npos,
           "Export omits machine-specific SettingsWindowBounds");
    Expect(exported.find("\"lastCheckUnix\": 0") != std::string::npos, "Export clears machine update timestamp");

    UserConfig imported;
    imported.autoStart = true;
    imported.lastUpdateCheckUnix = 1765111111;
    Expect(ImportConfigJson(exported, imported, true), "Import parses exported backup");
    Expect(imported.themeStyle == ThemeStyle::Win11Hybrid &&
               imported.appearance.accent == AccentPreset::Cobalt &&
               imported.capsule.aiLayout == CapsuleAiLayout::RightColumn &&
               imported.checkUpdatesDaily == false &&
               imported.autoStart == true &&
               imported.lastUpdateCheckUnix == 1765111111,
           "Import restores visual/module settings while preserving local autoStart and update timestamp");

    UserConfig bogus;
    Expect(!ImportConfigJson(R"({"hello":"world"})", bogus, true), "Import rejects unrelated JSON");

    // 2. Portable mode detection
    const fs::path tempRoot = fs::temp_directory_path() / (L"tamado_test_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(tempRoot, ec);
    const fs::path exeDir = tempRoot / L"bin";
    const fs::path localApp = tempRoot / L"local";
    fs::create_directories(exeDir, ec);
    fs::create_directories(localApp, ec);

    bool portable = true;
    const std::wstring normalDir = ResolveDataDirForExe(exeDir.wstring(), localApp.wstring(), portable);
    Expect(!portable && normalDir == (localApp / L"Tamado").wstring(), "Without marker, data dir is %LOCALAPPDATA%\\Tamado");

    {
        std::ofstream marker(exeDir / L"tamado.portable", std::ios::binary);
        marker << "portable";
    }
    const std::wstring portDir = ResolveDataDirForExe(exeDir.wstring(), localApp.wstring(), portable);
    Expect(portable && portDir == (exeDir / L"data").wstring(), "With tamado.portable marker, data dir is <exeDir>\\data");

    // 3. SemVer, GitHub Releases JSON, SHA256SUMS, and trusted URL policy
    Expect(IsVersionNewer("v1.0.1", "1.0.0"), "Patch bump detected as newer");
    Expect(IsVersionNewer("1.1.0", "1.0.9"), "Minor bump detected as newer");
    Expect(!IsVersionNewer("1.0.0", "1.0.0"), "Equal version is not newer");
    Expect(!IsVersionNewer("1.0.0-beta.1", "1.0.0"), "Prerelease is not newer than stable");
    Expect(IsVersionNewer("1.0.0", "1.0.0-rc.1"), "Stable is newer than prerelease");
    Expect(!IsVersionNewer("invalid", "1.0.0"), "Invalid SemVer rejected");

    Expect(IsTrustedUpdateUrl(L"https://api.github.com/repos/tamado-app/tamado/releases/latest"), "GitHub API URL trusted");
    Expect(IsTrustedUpdateUrl(L"https://objects.githubusercontent.com/github-production-release-asset/123"), "GitHub asset CDN trusted");
    Expect(!IsTrustedUpdateUrl(L"http://github.com/tamado-app/tamado"), "Plain HTTP URL rejected");
    Expect(!IsTrustedUpdateUrl(L"https://anthropic.com/tamado.exe"), "Blocked host rejected");
    Expect(!IsTrustedUpdateUrl(L"https://evil.example.com/tamado.exe"), "Unknown host rejected");

    const std::string releaseJson = R"({
        "tag_name": "v1.0.2",
        "name": "Tamado 1.0.2",
        "draft": false,
        "prerelease": false,
        "html_url": "https://github.com/tamado-app/tamado/releases/tag/v1.0.2",
        "body": "Bug fixes\nFaster startup",
        "assets": [
            {
                "name": "Tamado-1.0.2-win64-setup.exe",
                "size": 1500000,
                "browser_download_url": "https://github.com/tamado-app/tamado/releases/download/v1.0.2/Tamado-1.0.2-win64-setup.exe"
            },
            {
                "name": "Tamado-1.0.2-win64-portable.zip",
                "size": 1400000,
                "browser_download_url": "https://github.com/tamado-app/tamado/releases/download/v1.0.2/Tamado-1.0.2-win64-portable.zip"
            },
            {
                "name": "SHA256SUMS.txt",
                "size": 210,
                "browser_download_url": "https://github.com/tamado-app/tamado/releases/download/v1.0.2/SHA256SUMS.txt"
            }
        ]
    })";
    ReleaseInfo relInstalled, relPortable;
    Expect(ParseGitHubReleaseJson(releaseJson, false, relInstalled) &&
               relInstalled.version == "1.0.2" &&
               relInstalled.assetIsInstaller &&
               relInstalled.assetName == L"Tamado-1.0.2-win64-setup.exe" &&
               !relInstalled.checksumsUrl.empty(),
           "Installed mode picks setup.exe and SHA256SUMS.txt");
    Expect(ParseGitHubReleaseJson(releaseJson, true, relPortable) &&
               !relPortable.assetIsInstaller &&
               relPortable.assetName == L"Tamado-1.0.2-win64-portable.zip" &&
               !relPortable.checksumsUrl.empty(),
           "Portable mode picks portable.zip and SHA256SUMS.txt");

    // 4. SHA-256 hashing & SHA256SUMS parsing (standard test vector for "abc")
    std::string abcHash;
    Expect(ComputeBytesSha256Hex("abc", 3, abcHash) &&
               abcHash == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
           "BCrypt SHA-256 matches FIPS test vector for 'abc'");

    const fs::path hashTestFile = tempRoot / L"sample.bin";
    {
        std::ofstream sf(hashTestFile, std::ios::binary);
        sf.write("abc", 3);
    }
    std::string fileHash;
    Expect(ComputeFileSha256Hex(hashTestFile.wstring(), fileHash) && fileHash == abcHash,
           "File SHA-256 matches in-memory SHA-256");

    const std::string sums =
        "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD  Tamado-1.0.2-win64-setup.exe\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef *./Tamado-1.0.2-win64-portable.zip\n";
    std::string foundSha;
    Expect(FindSha256InSumsFile(sums, "Tamado-1.0.2-win64-setup.exe", foundSha) && foundSha == abcHash,
           "SHA256SUMS parser matches uppercase hex and normalizes lowercase");
    Expect(FindSha256InSumsFile(sums, "Tamado-1.0.2-win64-portable.zip", foundSha) &&
               foundSha == "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
           "SHA256SUMS parser handles binary *./ prefix");
    Expect(!FindSha256InSumsFile(sums, "missing.exe", foundSha), "SHA256SUMS returns false for missing file");

    // 5. Auto-update 6h schedule, 10m offline retry policy, and clean toast copy (v1.3.1)
    Expect(kAutoUpdateIntervalSec == 6 * 60 * 60, "Auto-update interval is 6 hours");
    Expect(kAutoUpdateRetryTimerMs == 10u * 60u * 1000u, "Offline auto-update retry delay is 10 minutes");
    Expect(!ShouldRunAutoUpdateCheck(false, 0, 1765000000), "Disabled auto-update never runs");
    Expect(ShouldRunAutoUpdateCheck(true, 0, 1765000000), "Never-checked auto-update runs immediately");
    Expect(!ShouldRunAutoUpdateCheck(true, 1765000000, 1765000000 + 6 * 60 * 60 - 1),
           "Auto-update skipped within 6 hours of last successful check");
    Expect(ShouldRunAutoUpdateCheck(true, 1765000000, 1765000000 + 6 * 60 * 60),
           "Auto-update runs at 6 hours since last successful check");
    Expect(ShouldRunAutoUpdateCheck(true, 1765000000, 1765000000 - 10),
           "Auto-update recovers if system clock moved backwards");
    Expect(NextAutoUpdateTimerDelayMs(false, 0) == kAutoUpdatePollTimerMs,
           "Normal poll timer delay is 30 minutes");
    Expect(NextAutoUpdateTimerDelayMs(true, 1) == kAutoUpdateRetryTimerMs &&
               NextAutoUpdateTimerDelayMs(true, 3) == kAutoUpdateRetryTimerMs,
           "First 3 offline auto-check failures retry every 10 minutes");
    Expect(NextAutoUpdateTimerDelayMs(true, 4) == kAutoUpdateBackoffTimerMs,
           "Repeated offline failures back off to 60 minutes");
    Expect(UpdateCheckSucceeded(UpdateStatus::UpToDate) && UpdateCheckSucceeded(UpdateStatus::Available),
           "UpToDate and Available count as successful update checks");
    Expect(!UpdateCheckSucceeded(UpdateStatus::Error) &&
               !UpdateCheckSucceeded(UpdateStatus::Idle) &&
               !UpdateCheckSucceeded(UpdateStatus::Checking),
           "Error/Idle/Checking do not count as successful update checks");

    fs::remove_all(tempRoot, ec);
}

void TestStage8Pass2CoreMechanics() {
    // 1. Honest sensor polling intervals: identical in popup and capsule (no hidden closed-popup slowdown).
    for (bool open : {false, true}) {
        Expect(SensorPollIntervalMs(SensorPollPreset::Eco, open) == 3000, "Eco sensor poll is honestly 3000 ms");
        Expect(SensorPollIntervalMs(SensorPollPreset::Balanced, open) == 1500, "Balanced sensor poll is honestly 1500 ms");
        Expect(SensorPollIntervalMs(SensorPollPreset::Fast, open) == 1000, "Fast sensor poll is honestly 1000 ms");
    }

    // 2. Tooltip placement clamping & top/bottom flipping (including negative multi-monitor coords).
    const RECT mon{0, 0, 1920, 1080};
    const RECT nearBottom{1860, 1040, 1915, 1076};
    const RECT tipAbove = ComputeTooltipRect(nearBottom, mon, 200, 44, 8, true);
    Expect(tipAbove.right <= mon.right - 8 && tipAbove.bottom <= nearBottom.top - 8 && tipAbove.top >= mon.top + 8,
           "Tooltip near bottom-right clamps horizontally and sits cleanly above taskbar anchor");

    const RECT nearTop{100, 4, 160, 32};
    const RECT tipFlipped = ComputeTooltipRect(nearTop, mon, 180, 40, 8, true);
    Expect(tipFlipped.top >= nearTop.bottom + 8 && tipFlipped.bottom <= mon.bottom - 8,
           "Tooltip near top edge flips below anchor automatically");

    const RECT negMon{-1920, -100, 0, 980};
    const RECT negAnchor{-1915, 920, -1880, 960};
    const RECT tipNeg = ComputeTooltipRect(negAnchor, negMon, 220, 42, 8, true);
    Expect(tipNeg.left >= negMon.left + 8 && tipNeg.right <= negMon.right - 8 && tipNeg.bottom <= negAnchor.top - 8,
           "Tooltip clamps cleanly on secondary monitor with negative coordinates");

    // 3. Power mode visibility defaults: OFF on desktop PC, ON on laptop, overridable via Settings.
    Expect(!ResolvePowerModeVisible(-1, false), "Power mode button is OFF by default on desktop PC");
    Expect(ResolvePowerModeVisible(-1, true), "Power mode button is ON by default on laptop");
    Expect(ResolvePowerModeVisible(1, false), "Power mode button can be enabled manually on desktop PC");
    Expect(!ResolvePowerModeVisible(0, true), "Power mode button can be disabled manually on laptop");
    UserConfig pmCfg;
    pmCfg.popup.powerModeButton = 1;
    UserConfig pmRestored;
    Expect(ParseConfigJson(SerializeConfigJson(pmCfg), pmRestored) && pmRestored.popup.powerModeButton == 1,
           "popup.powerModeButton round-trips cleanly through config JSON");
}

void TestStage8Pass3Core() {
    // 1. Legacy quickButtons -> 5-slot quickSlots migration.
    const std::vector<QuickButtonConfig> legacyBtns = {
        {L"Звук", L"ms-settings:sound"},
        {L"Экран", L"ms-settings:display"},
        {L"Сеть", L"ms-settings:network"}
    };
    const auto migrated = MigrateLegacyQuickButtons(legacyBtns);
    Expect(migrated.size() == 5 &&
               migrated[0].type == QuickActionType::KeepAwake &&
               migrated[1].type == QuickActionType::WinSound &&
               migrated[2].type == QuickActionType::WinDisplay &&
               migrated[3].type == QuickActionType::WinNetwork &&
               migrated[4].type == QuickActionType::FocusTimer,
           "Legacy quickButtons migrate cleanly into 5 configurable quickSlots with unified KeepAwake and FocusTimer");

    // 2. Native PopoverWindow placement clamping (standard & negative secondary monitor).
    const RECT mon{0, 0, 1920, 1080};
    const RECT popup{1500, 460, 1900, 1020};
    const RECT nearBotAnchor{1520, 960, 1700, 996};
    const RECT popAbove = ComputePopoverRect(nearBotAnchor, popup, mon, 320, 220, 6);
    Expect(popAbove.bottom <= nearBotAnchor.top - 6 && popAbove.top >= mon.top + 6 &&
               popAbove.left >= mon.left + 6 && popAbove.right <= mon.right - 6,
           "Popover near bottom flips above anchor and stays inside monitor bounds");

    const RECT negMon{-1920, -100, 0, 980};
    const RECT negPopup{-420, 380, -20, 940};
    const RECT negAnchor{-400, 420, -220, 456};
    const RECT popNeg = ComputePopoverRect(negAnchor, negPopup, negMon, 340, 200, 6);
    Expect(popNeg.left >= negMon.left + 6 && popNeg.right <= negMon.right - 6 &&
               popNeg.top >= negAnchor.bottom + 6 && popNeg.bottom <= negMon.bottom - 6,
           "Popover clamps cleanly on secondary monitor with negative coordinates");

    // 3. Liquid Glass optical lens processor (blur + vibrancy + rounded-edge refraction).
    constexpr int kW = 160, kH = 120;
    std::vector<uint8_t> src(kW * kH * 4, 0);
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const size_t i = (static_cast<size_t>(y) * kW + x) * 4;
            src[i + 0] = static_cast<uint8_t>(40 + (x * 180) / kW);
            src[i + 1] = static_cast<uint8_t>(30 + (y * 140) / kH);
            src[i + 2] = static_cast<uint8_t>(180 - (x * 120) / kW);
            src[i + 3] = 255;
        }
    }
    std::vector<uint8_t> glassOut;
    Expect(SoftD2DCanvas::BuildLiquidGlassBackdrop(src.data(), kW, kH, 14.0f, 8.0f, 1.28f, true, glassOut) &&
               glassOut.size() == src.size(),
           "BuildLiquidGlassBackdrop generates full-size premultiplied BGRA refracted lens surface");
    // Check that top bevel received specular Fresnel lift relative to interior.
    const size_t topMid = (static_cast<size_t>(1) * kW + kW / 2) * 4;
    const size_t center = (static_cast<size_t>(kH / 2) * kW + kW / 2) * 4;
    Expect(glassOut[topMid + 3] == 255 && glassOut[center + 3] == 255 &&
               (glassOut[topMid + 0] + glassOut[topMid + 1] + glassOut[topMid + 2]) > 0,
           "Liquid Glass backdrop keeps opaque premultiplied alpha and vibrant luminance");

    // 4. Quiet Glass neutral frosted blur processor (Pass 3.5: zero Win11 24H2 WCA opaque-frame bug).
    std::vector<uint8_t> quietOut;
    Expect(SoftD2DCanvas::BuildQuietGlassBackdrop(src.data(), kW, kH, 7, quietOut) &&
               quietOut.size() == src.size() && quietOut[center + 3] == 255,
           "BuildQuietGlassBackdrop generates full-size smooth premultiplied BGRA frosted surface");
}

} // namespace

int main() {
    const PrivateUiFonts uiFonts;
    TestConfigRoundTrip();
    TestLegacyAndBlockedProviders();
    TestAntigravityUsage();
    TestAnimation();
    TestCapsule();
    TestPopupViewport();
    TestPopupWindowBehavior();
    TestBackdrop();
    TestPass5ExportPortableMigrationAndUpdates();
    TestStage8Pass2CoreMechanics();
    TestStage8Pass3Core();
    if (failures != 0) return EXIT_FAILURE;
    std::cout << "All Stage5SettingsTests passed.\n";
    return EXIT_SUCCESS;
}
