#include "app/ConfigStore.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <sstream>
#include <utility>
#include <windows.h>

#include "ai/AiQuotaLogic.h"
#include "ai/MiniJson.h"
#include "app/AppInfo.h"
#include "app/HotkeyManager.h"
#include "app/I18n.h"
#include "app/QuickActions.h"

namespace tamado {

namespace {

const char* StyleToString(ThemeStyle style) {
    switch (style) {
    case ThemeStyle::CleanSolid:
        return "clean_solid";
    case ThemeStyle::Win11Hybrid:
        return "win11_hybrid";
    case ThemeStyle::LiquidGlass:
        return "liquid_glass";
    case ThemeStyle::LiquidGlassLite:
    default:
        return "liquid_glass_lite";
    }
}

const char* PlacementToString(PlacementMode mode) {
    switch (mode) {
    case PlacementMode::LeftCorner:
        return "left_corner";
    case PlacementMode::RightWithLeftFallback:
        return "right_with_left_fallback";
    case PlacementMode::RightAdaptive:
    default:
        return "right_adaptive";
    }
}

const JsonValue kMissing;

const JsonValue& Field(const JsonValue& object, const char* name) {
    const auto* value = object.Get(name);
    return value ? *value : kMissing;
}

template <typename Enum>
Enum ReadEnum(const JsonValue& object, const char* name, Enum fallback, Enum last) {
    const auto index = Field(object, name).AsDouble(-1);
    if (index < 0 || index > static_cast<int>(last) || index != std::trunc(index)) return fallback;
    return static_cast<Enum>(static_cast<int>(index));
}

void ReadBool(const JsonValue& object, const char* name, bool& value) {
    value = Field(object, name).AsBool(value);
}

void ReadRange(const JsonValue& object, const char* name, int min, int max, int& value) {
    const auto& field = Field(object, name);
    const auto num = field.AsDouble(value);
    if (field.IsNumber() && std::isfinite(num)) {
        value = static_cast<int>(std::lround(std::clamp(num, static_cast<double>(min), static_cast<double>(max))));
    }
}

} // namespace

std::string SerializeConfigJson(const UserConfig& cfg) {
    std::ostringstream oss;
    oss << std::boolalpha;
    oss << "{\n  \"designRevision\": 9,\n"
        << "  \"language\": \"" << EscapeJsonString(cfg.language.empty() ? "auto" : cfg.language) << "\",\n"
        << "  \"appearance\": {\n"
        << "    \"style\": \"" << StyleToString(cfg.themeStyle) << "\",\n"
        << "    \"backdrop\": " << static_cast<int>(cfg.appearance.backdrop) << ",\n"
        << "    \"tintPercent\": " << cfg.appearance.tintPercent << ",\n"
        << "    \"capsuleTintPercent\": " << cfg.appearance.capsuleTintPercent << ",\n"
        << "    \"theme\": " << static_cast<int>(cfg.appearance.theme) << ",\n"
        << "    \"accent\": " << static_cast<int>(cfg.appearance.accent) << ",\n"
        << "    \"customAccentRgb\": " << (cfg.appearance.customAccentRgb & 0xFFFFFFu) << ",\n"
        << "    \"capsuleStyle\": " << static_cast<int>(cfg.appearance.capsuleStyle) << ",\n"
        << "    \"animate\": " << cfg.appearance.animate << ",\n"
        << "    \"animateNumbers\": " << cfg.appearance.animateNumbers << ",\n"
        << "    \"musicEqualizer\": " << cfg.appearance.musicEqualizer << ",\n"
        << "    \"fontFamily\": " << static_cast<int>(cfg.appearance.fontFamily) << ",\n"
        << "    \"textScale\": " << static_cast<int>(cfg.appearance.textScale) << "\n"
        << "  },\n"
        << "  \"capsule\": {\n"
        << "    \"singleRow\": " << cfg.capsule.singleRow << ",\n"
        << "    \"cpu\": " << cfg.capsule.cpu << ",\n"
        << "    \"cpuTemp\": " << cfg.capsule.cpuTemp << ",\n"
        << "    \"ram\": " << cfg.capsule.ram << ",\n"
        << "    \"vram\": " << cfg.capsule.vram << ",\n"
        << "    \"gpuTemp\": " << cfg.capsule.gpuTemp << ",\n"
        << "    \"mic\": " << cfg.capsule.mic << ",\n"
        << "    \"player\": " << cfg.capsule.player << ",\n"
        << "    \"batteryCount\": " << cfg.capsule.batteryCount << ",\n"
        << "    \"lowBatteryOnly\": " << cfg.capsule.lowBatteryOnly << ",\n"
        << "    \"iconPack\": " << static_cast<int>(cfg.capsule.iconPack) << ",\n"
        << "    \"micToggleButton\": " << cfg.capsule.micToggleButton << ",\n"
        << "    \"cameraToggleButton\": " << cfg.capsule.cameraToggleButton << ",\n"
        << "    \"cameraMode\": " << static_cast<int>(cfg.capsule.cameraMode) << ",\n"
        << "    \"aiIconStyle\": " << static_cast<int>(cfg.capsule.aiIconStyle) << ",\n"
        << "    \"aiLayout\": " << static_cast<int>(cfg.capsule.aiLayout) << ",\n"
        << "    \"wheelVolume\": " << cfg.capsule.wheelVolume << ",\n"
        << "    \"customFont\": " << cfg.capsule.customFont << ",\n"
        << "    \"fontFamily\": " << static_cast<int>(cfg.capsule.fontFamily) << ",\n"
        << "    \"textScale\": " << static_cast<int>(cfg.capsule.textScale) << ",\n"
        << "    \"monitorsMode\": " << static_cast<int>(cfg.capsule.monitorsMode) << ",\n"
        << "    \"quickActions\": [\n";
    for (size_t i = 0; i < cfg.capsule.quickActions.size(); ++i) {
        const auto& slot = cfg.capsule.quickActions[i];
        oss << "      { \"kind\": " << static_cast<int>(slot.kind)
            << ", \"label\": \"" << EscapeJsonString(WideToUtf8(slot.label))
            << "\", \"command\": \"" << EscapeJsonString(WideToUtf8(slot.command))
            << "\", \"arguments\": \"" << EscapeJsonString(WideToUtf8(slot.arguments)) << "\" }";
        if (i + 1 < cfg.capsule.quickActions.size()) oss << ",";
        oss << "\n";
    }
    oss << "    ]\n"
        << "  },\n"
        << "  \"popup\": {\n"
        << "    \"audio\": " << cfg.popup.audio << ",\n"
        << "    \"media\": " << cfg.popup.media << ",\n"
        << "    \"sensors\": " << cfg.popup.sensors << ",\n"
        << "    \"quickActions\": " << cfg.popup.quickActions << ",\n"
        << "    \"compactSystem\": " << cfg.popup.compactSystem << ",\n"
        << "    \"cameraButton\": " << cfg.popup.cameraButton << ",\n"
        << "    \"brightnessSlider\": " << cfg.popup.brightnessSlider << ",\n"
        << "    \"powerModeButton\": " << cfg.popup.powerModeButton << ",\n"
        << "    \"density\": " << cfg.popup.density << ",\n"
        << "    \"widthDip\": " << cfg.popup.widthDip << ",\n"
        << "    \"headerMode\": " << static_cast<int>(cfg.popup.headerMode) << ",\n"
        << "    \"blockOrder\": [";
    auto order = cfg.popup.blockOrder;
    NormalizePopupBlockOrder(order);
    for (size_t i = 0; i < order.size(); ++i) {
        if (i) oss << ", ";
        oss << static_cast<int>(order[i]);
    }
    oss << "]\n"
        << "  },\n"
        << "  \"autoStart\": " << cfg.autoStart << ",\n"
        << "  \"sensorPollPreset\": " << static_cast<int>(cfg.sensorPollPreset) << ",\n"
        << "  \"cpuTemp\": {\n"
        << "    \"external\": " << (cfg.cpuTempExternalEnabled ? "true" : "false") << ",\n"
        << "    \"acpi\": " << (cfg.cpuTempAcpiEnabled ? "true" : "false") << "\n"
        << "  },\n"
        << "  \"hiddenBatteryIds\": [";
    for (size_t i = 0; i < cfg.hiddenBatteryIds.size(); ++i) {
        if (i) oss << ", ";
        oss << '"' << EscapeJsonString(WideToUtf8(cfg.hiddenBatteryIds[i])) << '"';
    }
    oss << "],\n  \"hiddenCapsuleBatteryIds\": [";
    for (size_t i = 0; i < cfg.hiddenCapsuleBatteryIds.size(); ++i) {
        if (i) oss << ", ";
        oss << '"' << EscapeJsonString(WideToUtf8(cfg.hiddenCapsuleBatteryIds[i])) << '"';
    }
    oss << "],\n  \"customBatteryNames\": {";
    bool firstCustomName = true;
    for (const auto& [devId, customName] : cfg.customBatteryNames) {
        if (devId.empty() || customName.empty()) continue;
        if (!firstCustomName) oss << ", ";
        firstCustomName = false;
        oss << '"' << EscapeJsonString(WideToUtf8(devId)) << "\": \""
            << EscapeJsonString(WideToUtf8(customName)) << '"';
    }
    oss << "},\n  \"batteryPriorityIds\": [";
    for (size_t i = 0; i < cfg.batteryPriorityIds.size(); ++i) {
        if (i) oss << ", ";
        oss << '"' << EscapeJsonString(WideToUtf8(cfg.batteryPriorityIds[i])) << '"';
    }
    oss << "],\n  \"capsuleQuotaProvider\": \"" << EscapeJsonString(cfg.capsuleQuotaProvider)
        << "\",\n  \"capsuleQuotaWindow\": " << static_cast<int>(cfg.capsuleQuotaWindow)
        << ",\n  \"capsuleQuotaWindowMode\": " << static_cast<int>(cfg.capsuleQuotaWindowMode) << ",\n"
        << "  \"placement\": {\n"
        << "    \"mode\": \"" << PlacementToString(cfg.placement) << "\"\n"
        << "  },\n"
        << "  \"batteries\": {\n"
        << "    \"enabled\": " << (cfg.batteriesEnabled ? "true" : "false") << ",\n"
        << "    \"showInCapsule\": " << (cfg.batteriesShowInCapsule ? "true" : "false") << ",\n"
        << "    \"showInPopup\": " << (cfg.batteriesShowInPopup ? "true" : "false") << ",\n"
        << "    \"logitechHidpp\": " << (cfg.logitechHidppEnabled ? "true" : "false") << ",\n"
        << "    \"wirelessHid\": " << (cfg.wirelessHidEnabled ? "true" : "false") << ",\n"
        << "    \"wirelessExperimental\": " << (cfg.wirelessExperimentalEnabled ? "true" : "false") << ",\n"
        << "    \"pauseInFullscreen\": " << (cfg.batteryPauseInFullscreen ? "true" : "false") << ",\n"
        << "    \"appleBle\": " << (cfg.appleBleEnabled ? "true" : "false") << ",\n"
        << "    \"twsRfcomm\": " << (cfg.twsRfcommEnabled ? "true" : "false") << ",\n"
        << "    \"lowThreshold\": " << cfg.batteryLowThreshold << ",\n"
        << "    \"pollPreset\": " << static_cast<int>(cfg.batteryPollPreset) << ",\n"
        << "    \"forecastEnabled\": " << (cfg.batteryForecastEnabled ? "true" : "false") << "\n"
        << "  },\n"
        << "  \"aiQuotas\": {\n"
        << "    \"enabled\": " << (cfg.aiQuotasEnabled ? "true" : "false") << ",\n"
        << "    \"showInCapsule\": " << (cfg.aiQuotasShowInCapsule ? "true" : "false") << ",\n"
        << "    \"showInPopup\": " << (cfg.aiQuotasShowInPopup ? "true" : "false") << ",\n"
        << "    \"manualOptIn\": " << (cfg.aiQuotasManualOptIn ? "true" : "false") << ",\n"
        << "    \"pollMinutes\": " << cfg.aiQuotasPollMinutes << "\n"
        << "  },\n"
        << "  \"aiProviders\": [\n";

    bool firstProv = true;
    for (size_t i = 0; i < cfg.aiProviders.size(); ++i) {
        const auto& p = cfg.aiProviders[i];
        if (IsBlockedAiProviderId(p.id)) continue;
        if (!firstProv) {
            oss << ",\n";
        }
        firstProv = false;
        oss << "    { \"id\": \"" << EscapeJsonString(p.id)
            << "\", \"enabled\": " << (p.enabled ? "true" : "false")
            << ", \"label\": \"" << EscapeJsonString(WideToUtf8(p.label))
            << "\", \"accountId\": \"" << EscapeJsonString(p.accountId)
            << "\", \"source\": \"" << EscapeJsonString(p.source) << "\" }";
    }
    if (!firstProv) {
        oss << "\n";
    }
    oss << "  ],\n"
        << "  \"updates\": {\n"
        << "    \"checkDaily\": " << (cfg.checkUpdatesDaily ? "true" : "false") << ",\n"
        << "    \"lastCheckUnix\": " << cfg.lastUpdateCheckUnix << "\n"
        << "  },\n"
        << "  \"hwReport\": {\n"
        << "    \"autoUnknown\": " << (cfg.hwReportAutoUnknown ? "true" : "false") << "\n"
        << "  },\n"
        << "  \"notifications\": {\n"
        << "    \"enabled\": " << (cfg.notifications.enabled ? "true" : "false") << ",\n"
        << "    \"muteInFullscreen\": " << (cfg.notifications.muteInFullscreen ? "true" : "false") << ",\n"
        << "    \"updates\": " << (cfg.notifications.updates ? "true" : "false") << ",\n"
        << "    \"lowBattery\": " << (cfg.notifications.lowBattery ? "true" : "false") << ",\n"
        << "    \"fullBattery\": " << (cfg.notifications.fullBattery ? "true" : "false") << ",\n"
        << "    \"aiQuotas\": " << (cfg.notifications.aiQuotas ? "true" : "false") << ",\n"
        << "    \"soundMode\": " << static_cast<int>(cfg.notifications.soundMode) << ",\n"
        << "    \"dismissedUpdateVersion\": \"" << EscapeJsonString(cfg.notifications.dismissedUpdateVersion) << "\"\n"
        << "  },\n"
        << "  \"hotkeys\": {\n"
        << "    \"togglePopup\": \"" << EscapeJsonString(cfg.hotkeys.togglePopup) << "\",\n"
        << "    \"toggleMic\": \"" << EscapeJsonString(cfg.hotkeys.toggleMic) << "\",\n"
        << "    \"cycleAudioOutput\": \"" << EscapeJsonString(cfg.hotkeys.cycleAudioOutput) << "\",\n"
        << "    \"toggleFocus\": \"" << EscapeJsonString(cfg.hotkeys.toggleFocus) << "\"\n"
        << "  },\n"
        << "  \"settingsWindow\": {\n"
        << "    \"hasPosition\": " << (cfg.settingsWindowBounds.hasPosition ? "true" : "false") << ",\n"
        << "    \"x\": " << cfg.settingsWindowBounds.x << ",\n"
        << "    \"y\": " << cfg.settingsWindowBounds.y << ",\n"
        << "    \"width\": " << cfg.settingsWindowBounds.width << ",\n"
        << "    \"height\": " << cfg.settingsWindowBounds.height << "\n"
        << "  },\n"
        << "  \"timers\": {\n"
        << "    \"keepAwakeShowInCapsule\": " << (cfg.keepAwakeShowInCapsule ? "true" : "false") << ",\n"
        << "    \"keepAwakeCustomMinutes\": " << std::clamp(cfg.keepAwakeCustomMinutes, 15, 720) << ",\n"
        << "    \"focusShowInCapsule\": " << (cfg.focusShowInCapsule ? "true" : "false") << ",\n"
        << "    \"focusCustomMinutes\": " << std::clamp(cfg.focusCustomMinutes, 5, 180) << ",\n"
        << "    \"focusSoundMode\": " << static_cast<int>(cfg.focusSoundMode) << "\n"
        << "  },\n"
        << "  \"quickButtons\": [\n";

    for (size_t i = 0; i < cfg.customButtons.size(); ++i) {
        oss << "    { \"label\": \"" << EscapeJsonString(WideToUtf8(cfg.customButtons[i].label))
            << "\", \"target\": \"" << EscapeJsonString(WideToUtf8(cfg.customButtons[i].target)) << "\" }";
        if (i + 1 < cfg.customButtons.size()) {
            oss << ",";
        }
        oss << "\n";
    }
    oss << "  ],\n"
        << "  \"quickSlots\": [\n";
    for (size_t i = 0; i < cfg.quickSlots.size(); ++i) {
        const auto& s = cfg.quickSlots[i];
        oss << "    { \"type\": " << static_cast<int>(s.type)
            << ", \"label\": \"" << EscapeJsonString(WideToUtf8(s.label))
            << "\", \"target\": \"" << EscapeJsonString(WideToUtf8(s.target))
            << "\", \"arguments\": \"" << EscapeJsonString(WideToUtf8(s.arguments))
            << "\", \"iconKey\": \"" << EscapeJsonString(s.iconKey)
            << "\", \"useExeIcon\": " << (s.useExeIcon ? "true" : "false")
            << ", \"enabled\": " << (s.enabled ? "true" : "false") << " }";
        if (i + 1 < cfg.quickSlots.size()) oss << ",";
        oss << "\n";
    }
    oss << "  ]\n}\n";
    return oss.str();
}

bool ParseConfigJson(const std::string& jsonUtf8, UserConfig& outCfg) {
    JsonValue rootJson;
    const auto json = jsonUtf8.starts_with("\xef\xbb\xbf") ? jsonUtf8.substr(3) : jsonUtf8;
    if (!ParseJson(json, rootJson) || !rootJson.IsObject() || rootJson.ObjectItems().empty()) return false;
    UserConfig parsed = outCfg;
    const double designRev = Field(rootJson, "designRevision").AsDouble(0);
    if (const auto* langField = rootJson.Get("language"); langField && langField->IsString()) {
        const std::string lang = langField->AsString();
        if (!lang.empty() && lang.size() <= 16) parsed.language = lang;
    }
    const auto& appearance = Field(rootJson, "appearance");
    const auto style = Field(appearance, "style").AsString();
    if (style == "liquid_glass_lite") {
        parsed.themeStyle = ThemeStyle::LiquidGlassLite;
        if (!appearance.Get("capsuleStyle")) parsed.appearance.capsuleStyle = CapsuleStyle::Glass;
    } else if (style == "liquid_glass") {
        parsed.themeStyle = ThemeStyle::LiquidGlass;
        if (!appearance.Get("capsuleStyle")) parsed.appearance.capsuleStyle = CapsuleStyle::Glass;
    } else if (style == "win11_hybrid") {
        parsed.themeStyle = ThemeStyle::Win11Hybrid;
    } else if (style == "clean_solid") {
        parsed.themeStyle = ThemeStyle::CleanSolid;
    }
    parsed.appearance.backdrop = ReadEnum(appearance, "backdrop", parsed.appearance.backdrop, BackdropType::Solid);
    parsed.appearance.theme = ReadEnum(appearance, "theme", parsed.appearance.theme, ThemeMode::Light);
    if (designRev < 5) {
        if (appearance.Get("accent")) {
            const int oldIdx = static_cast<int>(Field(appearance, "accent").AsDouble(0));
            switch (oldIdx) {
            case 1: parsed.appearance.accent = AccentPreset::Cobalt; break;
            case 2: parsed.appearance.accent = AccentPreset::Emerald; break;
            case 3: parsed.appearance.accent = AccentPreset::Indigo; break;
            case 4: parsed.appearance.accent = AccentPreset::Amber; break;
            case 0:
            default: parsed.appearance.accent = AccentPreset::Graphite; break;
            }
        }
    } else {
        parsed.appearance.accent = ReadEnum(appearance, "accent", parsed.appearance.accent, AccentPreset::Custom);
    }
    if (const auto* rgbField = appearance.Get("customAccentRgb"); rgbField && rgbField->IsNumber()) {
        const double num = rgbField->AsDouble(static_cast<double>(parsed.appearance.customAccentRgb));
        if (std::isfinite(num)) {
            parsed.appearance.customAccentRgb = static_cast<uint32_t>(std::clamp(num, 0.0, 16777215.0));
        }
    }
    parsed.appearance.capsuleStyle = ReadEnum(appearance, "capsuleStyle", parsed.appearance.capsuleStyle, CapsuleStyle::Acrylic);
    ReadRange(appearance, "tintPercent", -1, 100, parsed.appearance.tintPercent);
    ReadRange(appearance, "capsuleTintPercent", -1, 100, parsed.appearance.capsuleTintPercent);
    ReadBool(appearance, "animate", parsed.appearance.animate);
    ReadBool(appearance, "animateNumbers", parsed.appearance.animateNumbers);
    ReadBool(appearance, "musicEqualizer", parsed.appearance.musicEqualizer);
    parsed.appearance.fontFamily = ReadEnum(appearance, "fontFamily", parsed.appearance.fontFamily, UiFontFamily::IbmPlexSans);
    parsed.appearance.textScale = ReadEnum(appearance, "textScale", parsed.appearance.textScale, UiTextScale::Large);
    // The owner selected the new glass direction. Keep individual preferences,
    // but move pre-redesign configurations onto the accepted visual surface once.
    if (designRev < 2) {
        parsed.themeStyle = ThemeStyle::LiquidGlassLite;
        if (parsed.appearance.capsuleStyle == CapsuleStyle::Transparent)
            parsed.appearance.capsuleStyle = CapsuleStyle::Glass;
    }
    if (designRev < 3 && parsed.themeStyle == ThemeStyle::LiquidGlassLite &&
        (parsed.appearance.tintPercent == 62 || parsed.appearance.tintPercent == 50 || parsed.appearance.tintPercent == 68)) {
        parsed.appearance.tintPercent = -1;
    }

    // Revision 4 keeps one visual direction: blur or solid popup, panel-toned or bare capsule.
    if (designRev < 4) {
        parsed.themeStyle = ThemeStyle::LiquidGlassLite;
        if (parsed.appearance.backdrop == BackdropType::Mica || parsed.appearance.backdrop == BackdropType::MicaAlt)
            parsed.appearance.backdrop = BackdropType::Acrylic;
        if (parsed.appearance.capsuleStyle == CapsuleStyle::Matte) parsed.appearance.capsuleStyle = CapsuleStyle::Glass;
    }
    // Revision 5 introduces 3 explicit appearance styles (Quiet Glass, Native Win11, Clean Solid).
    if (designRev < 5 && parsed.appearance.backdrop == BackdropType::Solid) {
        parsed.themeStyle = ThemeStyle::CleanSolid;
    }
    // Revision 7 switches the default UI font from Inter to native Windows 11 Segoe UI Variable once.
    if (designRev < 7 && parsed.appearance.fontFamily == UiFontFamily::Inter) {
        parsed.appearance.fontFamily = UiFontFamily::SegoeUiVariable;
    }

    const auto placement = Field(Field(rootJson, "placement"), "mode").AsString();
    if (placement == "left_corner") parsed.placement = PlacementMode::LeftCorner;
    if (placement == "right_adaptive") parsed.placement = PlacementMode::RightAdaptive;
    if (placement == "right_with_left_fallback") parsed.placement = PlacementMode::RightWithLeftFallback;

    const auto& capsule = Field(rootJson, "capsule");
    ReadBool(capsule, "singleRow", parsed.capsule.singleRow);
    ReadBool(capsule, "cpu", parsed.capsule.cpu);
    ReadBool(capsule, "cpuTemp", parsed.capsule.cpuTemp);
    ReadBool(capsule, "ram", parsed.capsule.ram);
    ReadBool(capsule, "vram", parsed.capsule.vram);
    ReadBool(capsule, "gpuTemp", parsed.capsule.gpuTemp);
    ReadBool(capsule, "mic", parsed.capsule.mic);
    ReadBool(capsule, "player", parsed.capsule.player);
    ReadBool(capsule, "lowBatteryOnly", parsed.capsule.lowBatteryOnly);
    ReadRange(capsule, "batteryCount", 0, 4, parsed.capsule.batteryCount);
    parsed.capsule.iconPack = ReadEnum(capsule, "iconPack", parsed.capsule.iconPack, CapsuleIconPack::Minimal);
    ReadBool(capsule, "micToggleButton", parsed.capsule.micToggleButton);
    ReadBool(capsule, "cameraToggleButton", parsed.capsule.cameraToggleButton);
    if (capsule.Get("cameraMode")) {
        parsed.capsule.cameraMode = ReadEnum(capsule, "cameraMode", parsed.capsule.cameraMode, CapsuleCameraMode::Hidden);
    } else if (!parsed.capsule.cameraToggleButton) {
        parsed.capsule.cameraMode = CapsuleCameraMode::Hidden;
    }
    parsed.capsule.aiIconStyle = ReadEnum(capsule, "aiIconStyle", parsed.capsule.aiIconStyle, CapsuleAiIconStyle::MatchIconPack);
    parsed.capsule.aiLayout = ReadEnum(capsule, "aiLayout", parsed.capsule.aiLayout, CapsuleAiLayout::BottomRow);
    ReadBool(capsule, "wheelVolume", parsed.capsule.wheelVolume);
    ReadBool(capsule, "customFont", parsed.capsule.customFont);
    parsed.capsule.fontFamily = ReadEnum(capsule, "fontFamily", parsed.capsule.fontFamily, UiFontFamily::IbmPlexSans);
    if (designRev < 7 && !parsed.capsule.customFont && parsed.capsule.fontFamily == UiFontFamily::Inter) {
        parsed.capsule.fontFamily = UiFontFamily::SegoeUiVariable;
    }
    parsed.capsule.textScale = ReadEnum(capsule, "textScale", parsed.capsule.textScale, UiTextScale::Large);
    parsed.capsule.monitorsMode = ReadEnum(capsule, "monitorsMode", parsed.capsule.monitorsMode, CapsuleMonitorsMode::AllMonitors);
    const auto& capActions = Field(capsule, "quickActions");
    if (capActions.IsArray()) {
        for (size_t i = 0; i < parsed.capsule.quickActions.size(); ++i) {
            if (i < capActions.ArrayItems().size() && capActions.ArrayItems()[i].IsObject()) {
                const auto& item = capActions.ArrayItems()[i];
                auto& slot = parsed.capsule.quickActions[i];
                slot.kind = ReadEnum(item, "kind", slot.kind, CapsuleActionKind::CustomCommand);
                slot.label = Utf8ToWide(Field(item, "label").AsString());
                slot.command = Utf8ToWide(Field(item, "command").AsString());
                slot.arguments = Utf8ToWide(Field(item, "arguments").AsString());
            } else {
                parsed.capsule.quickActions[i] = {};
            }
        }
    }

    const auto& popup = Field(rootJson, "popup");
    ReadBool(popup, "audio", parsed.popup.audio);
    ReadBool(popup, "media", parsed.popup.media);
    ReadBool(popup, "sensors", parsed.popup.sensors);
    ReadBool(popup, "quickActions", parsed.popup.quickActions);
    ReadBool(popup, "compactSystem", parsed.popup.compactSystem);
    if (designRev < 6) {
        // Legacy compactSystem=true meant "details collapsed until click", whereas revision 6
        // always opens details in a popover and uses compactSystem for the 1-line slim view.
        parsed.popup.compactSystem = false;
    }
    ReadBool(popup, "cameraButton", parsed.popup.cameraButton);
    ReadBool(popup, "brightnessSlider", parsed.popup.brightnessSlider);
    if (const auto* pmVal = popup.Get("powerModeButton")) {
        if (pmVal->IsBool()) {
            parsed.popup.powerModeButton = pmVal->AsBool() ? 1 : 0;
        } else {
            ReadRange(popup, "powerModeButton", -1, 1, parsed.popup.powerModeButton);
        }
    }
    ReadRange(popup, "density", 0, 2, parsed.popup.density);
    ReadRange(popup, "widthDip", 330, 420, parsed.popup.widthDip);
    parsed.popup.headerMode = ReadEnum(popup, "headerMode", parsed.popup.headerMode, PopupHeaderMode::SmartCompact);
    const auto& blockOrder = Field(popup, "blockOrder");
    if (blockOrder.IsArray()) {
        std::vector<PopupBlockId> loadedOrder;
        for (const auto& entry : blockOrder.ArrayItems()) {
            const double v = entry.AsDouble(-1);
            if (entry.IsNumber() && v >= 0 && v <= 4 && v == std::trunc(v)) {
                loadedOrder.push_back(static_cast<PopupBlockId>(static_cast<int>(v)));
            }
        }
        NormalizePopupBlockOrder(loadedOrder);
        parsed.popup.blockOrder = std::move(loadedOrder);
    } else {
        NormalizePopupBlockOrder(parsed.popup.blockOrder);
    }
    ReadBool(rootJson, "autoStart", parsed.autoStart);
    parsed.sensorPollPreset = ReadEnum(rootJson, "sensorPollPreset", parsed.sensorPollPreset, SensorPollPreset::Fast);
    const auto& cpuTempObj = Field(rootJson, "cpuTemp");
    ReadBool(cpuTempObj, "external", parsed.cpuTempExternalEnabled);
    ReadBool(cpuTempObj, "acpi", parsed.cpuTempAcpiEnabled);

    const auto& hidden = Field(rootJson, "hiddenBatteryIds");
    if (hidden.IsArray()) {
        parsed.hiddenBatteryIds.clear();
        for (const auto& entry : hidden.ArrayItems()) {
            const auto id = Utf8ToWide(entry.AsString());
            if (!id.empty()) parsed.hiddenBatteryIds.push_back(id);
        }
    }
    const auto& hiddenCap = Field(rootJson, "hiddenCapsuleBatteryIds");
    if (hiddenCap.IsArray()) {
        parsed.hiddenCapsuleBatteryIds.clear();
        for (const auto& entry : hiddenCap.ArrayItems()) {
            const auto id = Utf8ToWide(entry.AsString());
            if (!id.empty()) parsed.hiddenCapsuleBatteryIds.push_back(id);
        }
    }
    const auto& customNames = Field(rootJson, "customBatteryNames");
    if (customNames.IsObject()) {
        parsed.customBatteryNames.clear();
        for (const auto& [k, v] : customNames.ObjectItems()) {
            const auto id = Utf8ToWide(k);
            auto name = Utf8ToWide(v.AsString());
            while (!name.empty() && std::iswspace(name.front())) name.erase(name.begin());
            while (!name.empty() && std::iswspace(name.back())) name.pop_back();
            if (name.size() > 64) name.resize(64);
            if (!id.empty() && !name.empty()) {
                parsed.customBatteryNames[id] = std::move(name);
            }
        }
    }

    const auto& buttons = Field(rootJson, "quickButtons");
    const auto& priority = Field(rootJson, "batteryPriorityIds");
    if (priority.IsArray()) {
        parsed.batteryPriorityIds.clear();
        for (const auto& entry : priority.ArrayItems()) {
            const auto id = Utf8ToWide(entry.AsString());
            if (!id.empty() && std::find(parsed.batteryPriorityIds.begin(), parsed.batteryPriorityIds.end(), id) == parsed.batteryPriorityIds.end())
                parsed.batteryPriorityIds.push_back(id);
        }
    }
    if (Field(rootJson, "capsuleQuotaProvider").IsString()) {
        const auto provider = Field(rootJson, "capsuleQuotaProvider").AsString();
        parsed.capsuleQuotaProvider =
            (provider == "codex" || provider == "antigravity" || provider == "opencode" || provider == "both")
                ? provider : "";
    }
    parsed.capsuleQuotaWindow = ReadEnum(rootJson, "capsuleQuotaWindow", parsed.capsuleQuotaWindow, AiWindowKind::Custom);
    if (rootJson.Get("capsuleQuotaWindowMode")) {
        parsed.capsuleQuotaWindowMode = ReadEnum(rootJson, "capsuleQuotaWindowMode", parsed.capsuleQuotaWindowMode, CapsuleQuotaWindowMode::Both);
    } else {
        parsed.capsuleQuotaWindowMode = (parsed.capsuleQuotaWindow == AiWindowKind::Weekly)
            ? CapsuleQuotaWindowMode::Weekly
            : CapsuleQuotaWindowMode::Session5h;
    }
    if (buttons.IsArray()) {
        parsed.customButtons.clear();
        for (const auto& entry : buttons.ArrayItems()) {
            auto label = Utf8ToWide(Field(entry, "label").AsString());
            auto target = Utf8ToWide(Field(entry, "target").AsString());
            if (!target.empty()) parsed.customButtons.push_back({std::move(label), std::move(target)});
        }
        if (parsed.customButtons.size() == 1 &&
            parsed.customButtons[0].target == L"ms-settings:sound" &&
            IsFactoryQuickActionLabel(QuickActionType::WinSound, parsed.customButtons[0].label) &&
            rootJson.Get("quickSlots") != nullptr) {
            parsed.customButtons[0].label.clear();
        }
    }
    const auto& quickSlotsVal = Field(rootJson, "quickSlots");
    if (quickSlotsVal.IsArray()) {
        parsed.quickSlots.clear();
        for (const auto& entry : quickSlotsVal.ArrayItems()) {
            if (!entry.IsObject()) continue;
            if (parsed.quickSlots.size() >= 5) break;
            PopupQuickSlot slot{};
            slot.type = ReadEnum(entry, "type", QuickActionType::None, QuickActionType::FocusTimer);
            slot.label = Utf8ToWide(Field(entry, "label").AsString());
            if (slot.type != QuickActionType::CustomApp && IsFactoryQuickActionLabel(slot.type, slot.label)) {
                slot.label.clear();
            }
            slot.target = Utf8ToWide(Field(entry, "target").AsString());
            slot.arguments = Utf8ToWide(Field(entry, "arguments").AsString());
            slot.iconKey = Field(entry, "iconKey").AsString();
            ReadBool(entry, "useExeIcon", slot.useExeIcon);
            ReadBool(entry, "enabled", slot.enabled);
            parsed.quickSlots.push_back(std::move(slot));
        }
        if (designRev < 8 && !parsed.quickSlots.empty()) {
            const bool isOldDefault =
                parsed.quickSlots.size() == 5 &&
                parsed.quickSlots[0].type == QuickActionType::KeepDisplay && parsed.quickSlots[0].enabled &&
                parsed.quickSlots[1].type == QuickActionType::KeepAwake && parsed.quickSlots[1].enabled &&
                parsed.quickSlots[2].type == QuickActionType::WinSound && parsed.quickSlots[2].enabled &&
                parsed.quickSlots[3].type == QuickActionType::WinBluetooth && parsed.quickSlots[3].enabled &&
                parsed.quickSlots[4].type == QuickActionType::Screenshot && parsed.quickSlots[4].enabled;
            if (isOldDefault) {
                parsed.quickSlots = DefaultPopupQuickSlots();
            } else {
                bool hasKeepAwake = std::any_of(parsed.quickSlots.begin(), parsed.quickSlots.end(),
                    [](const PopupQuickSlot& s) { return s.type == QuickActionType::KeepAwake; });
                for (auto& s : parsed.quickSlots) {
                    if (s.type == QuickActionType::KeepDisplay) {
                        if (hasKeepAwake) {
                            s.type = QuickActionType::None;
                            s.label.clear();
                            s.enabled = false;
                        } else {
                            s.type = QuickActionType::KeepAwake;
                            s.label.clear();
                            hasKeepAwake = true;
                        }
                    }
                }
            }
        } else if (designRev < 9 && parsed.quickSlots.size() == 5) {
            const bool isRev8Default =
                parsed.quickSlots[0].type == QuickActionType::KeepAwake && parsed.quickSlots[0].enabled &&
                parsed.quickSlots[1].type == QuickActionType::Screenshot && parsed.quickSlots[1].enabled &&
                parsed.quickSlots[2].type == QuickActionType::ScreenRecord && parsed.quickSlots[2].enabled &&
                parsed.quickSlots[3].type == QuickActionType::WinBluetooth && parsed.quickSlots[3].enabled &&
                parsed.quickSlots[4].type == QuickActionType::TaskManager && parsed.quickSlots[4].enabled;
            if (isRev8Default) {
                parsed.quickSlots = DefaultPopupQuickSlots();
            }
        }
    } else if (buttons.IsArray()) {
        parsed.quickSlots = MigrateLegacyQuickButtons(parsed.customButtons);
    }

    const auto& battery = Field(rootJson, "batteries");
    ReadBool(battery, "enabled", parsed.batteriesEnabled);
    ReadBool(battery, "showInCapsule", parsed.batteriesShowInCapsule);
    ReadBool(battery, "showInPopup", parsed.batteriesShowInPopup);
    ReadBool(battery, "logitechHidpp", parsed.logitechHidppEnabled);
    ReadBool(battery, "wirelessHid", parsed.wirelessHidEnabled);
    ReadBool(battery, "wirelessExperimental", parsed.wirelessExperimentalEnabled);
    ReadBool(battery, "pauseInFullscreen", parsed.batteryPauseInFullscreen);
    ReadBool(battery, "appleBle", parsed.appleBleEnabled);
    ReadBool(battery, "twsRfcomm", parsed.twsRfcommEnabled);
    ReadRange(battery, "lowThreshold", 5, 50, parsed.batteryLowThreshold);
    parsed.batteryPollPreset = ReadEnum(battery, "pollPreset", parsed.batteryPollPreset, BatteryPollPreset::Fast);
    ReadBool(battery, "forecastEnabled", parsed.batteryForecastEnabled);

    const auto& ai = Field(rootJson, "aiQuotas");
    ReadBool(ai, "enabled", parsed.aiQuotasEnabled);
    ReadBool(ai, "showInCapsule", parsed.aiQuotasShowInCapsule);
    ReadBool(ai, "showInPopup", parsed.aiQuotasShowInPopup);
    ReadBool(ai, "manualOptIn", parsed.aiQuotasManualOptIn);
    ReadRange(ai, "pollMinutes", 1, 60, parsed.aiQuotasPollMinutes);

    const auto& updates = Field(rootJson, "updates");
    ReadBool(updates, "checkDaily", parsed.checkUpdatesDaily);
    if (const auto* ts = updates.Get("lastCheckUnix"); ts && ts->IsNumber()) {
        const double num = ts->AsDouble(0.0);
        if (std::isfinite(num) && num >= 0.0) {
            parsed.lastUpdateCheckUnix = static_cast<int64_t>(std::llround(num));
        }
    }

    const auto& hwRep = Field(rootJson, "hwReport");
    ReadBool(hwRep, "autoUnknown", parsed.hwReportAutoUnknown);

    const auto& notif = Field(rootJson, "notifications");
    ReadBool(notif, "enabled", parsed.notifications.enabled);
    ReadBool(notif, "muteInFullscreen", parsed.notifications.muteInFullscreen);
    ReadBool(notif, "updates", parsed.notifications.updates);
    ReadBool(notif, "lowBattery", parsed.notifications.lowBattery);
    ReadBool(notif, "fullBattery", parsed.notifications.fullBattery);
    ReadBool(notif, "aiQuotas", parsed.notifications.aiQuotas);
    parsed.notifications.soundMode = ReadEnum(notif, "soundMode", parsed.notifications.soundMode, NotificationSoundMode::Chime);
    if (const auto* dv = notif.Get("dismissedUpdateVersion"); dv && dv->IsString()) {
        parsed.notifications.dismissedUpdateVersion = dv->AsString();
    }

    const auto& hotkeys = Field(rootJson, "hotkeys");
    auto readHotkey = [&](const char* key, std::string& outVal) {
        if (const auto* v = hotkeys.Get(key); v && v->IsString()) {
            HotkeyBinding parsedHk{};
            if (ParseHotkeyString(v->AsString(), parsedHk) && !parsedHk.IsEmpty()) {
                outVal = FormatHotkeyCanonical(parsedHk);
            } else {
                outVal.clear();
            }
        }
    };
    readHotkey("togglePopup", parsed.hotkeys.togglePopup);
    readHotkey("toggleMic", parsed.hotkeys.toggleMic);
    readHotkey("cycleAudioOutput", parsed.hotkeys.cycleAudioOutput);
    readHotkey("toggleFocus", parsed.hotkeys.toggleFocus);

    const auto& sw = Field(rootJson, "settingsWindow");
    if (sw.IsObject()) {
        bool hasPos = false;
        ReadBool(sw, "hasPosition", hasPos);
        int sx = 0, sy = 0, swW = 0, swH = 0;
        ReadRange(sw, "x", -32768, 32768, sx);
        ReadRange(sw, "y", -32768, 32768, sy);
        ReadRange(sw, "width", 0, 16384, swW);
        ReadRange(sw, "height", 0, 16384, swH);
        if (hasPos && swW >= 300 && swH >= 200) {
            parsed.settingsWindowBounds = {true, sx, sy, swW, swH};
        } else {
            parsed.settingsWindowBounds = {};
        }
    }

    const auto& timers = Field(rootJson, "timers");
    ReadBool(timers, "keepAwakeShowInCapsule", parsed.keepAwakeShowInCapsule);
    ReadRange(timers, "keepAwakeCustomMinutes", 15, 720, parsed.keepAwakeCustomMinutes);
    ReadBool(timers, "focusShowInCapsule", parsed.focusShowInCapsule);
    ReadRange(timers, "focusCustomMinutes", 5, 180, parsed.focusCustomMinutes);
    parsed.focusSoundMode = ReadEnum(timers, "focusSoundMode", parsed.focusSoundMode, FocusSoundMode::Silent);

    if (const JsonValue* provArr = rootJson.Get("aiProviders"); provArr && provArr->IsArray()) {
        std::vector<AiProviderConfig> providers;
        for (const auto& item : provArr->ArrayItems()) {
            if (!item.IsObject()) continue;
            AiProviderConfig p;
            if (const JsonValue* v = item.Get("id")) p.id = v->AsString();
            if (p.id.empty() || IsBlockedAiProviderId(p.id)) continue;
            if (const JsonValue* v = item.Get("enabled")) p.enabled = v->AsBool(false);
            if (const JsonValue* v = item.Get("label")) p.label = Utf8ToWide(v->AsString());
            if (p.label.empty()) p.label = Utf8ToWide(p.id);
            if (const JsonValue* v = item.Get("accountId")) p.accountId = v->AsString("default");
            if (p.accountId.empty()) p.accountId = "default";
            if (const JsonValue* v = item.Get("source")) p.source = v->AsString();
            if (p.id == "opencode") p.source = NormalizeOpenCodeSource(p.source);
            providers.push_back(std::move(p));
        }
        if (!providers.empty()) {
            parsed.aiProviders = std::move(providers);
        }
    }
    outCfg = std::move(parsed);
    return true;
}

std::string ExportConfigJson(const UserConfig& cfg) {
    // Strictly sanitized backup: no secrets, tokens, or machine-specific timestamps/autostart.
    UserConfig sanitized = cfg;
    sanitized.autoStart = false;
    sanitized.lastUpdateCheckUnix = 0;
    sanitized.notifications.dismissedUpdateVersion.clear();
    sanitized.settingsWindowBounds = {};
    std::string body = SerializeConfigJson(sanitized);
    const size_t openBrace = body.find('{');
    if (openBrace == std::string::npos) return body;
    std::ostringstream prefix;
    prefix << "{\n"
           << "  \"tamadoBackupVersion\": 1,\n"
           << "  \"app\": \"Tamado\",\n"
           << "  \"version\": \"" << kAppVersionUtf8 << "\",";
    return prefix.str() + body.substr(openBrace + 1);
}

bool ImportConfigJson(const std::string& jsonUtf8, UserConfig& outCfg, bool preserveAutoStart) {
    JsonValue rootJson;
    const auto json = jsonUtf8.starts_with("\xef\xbb\xbf") ? jsonUtf8.substr(3) : jsonUtf8;
    if (!ParseJson(json, rootJson) || !rootJson.IsObject() || rootJson.ObjectItems().empty()) {
        return false;
    }
    const bool hasKnownKey =
        rootJson.Get("tamadoBackupVersion") != nullptr ||
        rootJson.Get("designRevision") != nullptr ||
        rootJson.Get("appearance") != nullptr ||
        rootJson.Get("capsule") != nullptr ||
        rootJson.Get("popup") != nullptr ||
        rootJson.Get("placement") != nullptr ||
        rootJson.Get("batteries") != nullptr ||
        rootJson.Get("aiQuotas") != nullptr ||
        rootJson.Get("hotkeys") != nullptr;
    if (!hasKnownKey) {
        return false;
    }
    const bool prevAutoStart = outCfg.autoStart;
    const int64_t prevUpdateCheck = outCfg.lastUpdateCheckUnix;
    const std::string prevDismissedUpdate = outCfg.notifications.dismissedUpdateVersion;
    const SettingsWindowBounds prevSettingsBounds = outCfg.settingsWindowBounds;
    UserConfig imported;
    if (!ParseConfigJson(jsonUtf8, imported)) {
        return false;
    }
    if (preserveAutoStart) {
        imported.autoStart = prevAutoStart;
    }
    imported.lastUpdateCheckUnix = prevUpdateCheck;
    imported.notifications.dismissedUpdateVersion = prevDismissedUpdate;
    imported.settingsWindowBounds = prevSettingsBounds;
    outCfg = std::move(imported);
    return true;
}

namespace {

bool PathIsExistingFile(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring TrimTrailingSlash(std::wstring dir) {
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) {
        dir.pop_back();
    }
    return dir;
}

} // namespace

std::wstring GetExecutableDir() {
    std::wstring buf(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size()) return {};
    buf.resize(len);
    const size_t slash = buf.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    return buf.substr(0, slash);
}

std::wstring ResolveDataDirForExe(const std::wstring& exeDir, const std::wstring& localAppData, bool& outPortable) {
    outPortable = false;
    const std::wstring cleanExeDir = TrimTrailingSlash(exeDir);
    if (!cleanExeDir.empty()) {
        if (PathIsExistingFile(cleanExeDir + L"\\" + kPortableMarkerFile) ||
            PathIsExistingFile(cleanExeDir + L"\\" + kPortableMarkerAltFile)) {
            outPortable = true;
            return cleanExeDir + L"\\data";
        }
    }
    const std::wstring cleanLocal = TrimTrailingSlash(localAppData);
    if (cleanLocal.empty()) return {};
    return cleanLocal + L"\\Tamado";
}

bool IsPortableMode() {
    bool portable = false;
    (void)ResolveDataDirForExe(GetExecutableDir(), L"", portable);
    return portable;
}

std::wstring GetAppDataDir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    const std::wstring local = (len > 0 && len < MAX_PATH) ? std::wstring(buf) : std::wstring{};
    bool portable = false;
    const std::wstring dir = ResolveDataDirForExe(GetExecutableDir(), local, portable);
    if (dir.empty()) return {};
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring GetConfigFilePath() {
    const std::wstring dir = GetAppDataDir();
    if (dir.empty()) return {};
    return dir + L"\\config.json";
}

bool ConfigFileExists() {
    const std::wstring path = GetConfigFilePath();
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

namespace {

std::wstring g_configNotice;
bool g_configLocked = false;

enum class ReadFileResult { Missing, Locked, Ok };

ReadFileResult ReadWholeFile(const std::wstring& path, int attempts, std::string& out) {
    out.clear();
    for (int i = 0; i < std::max(1, attempts); ++i) {
        if (i > 0) Sleep(100);
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return ReadFileResult::Missing;
            continue;
        }
        LARGE_INTEGER size{};
        bool ok = GetFileSizeEx(f, &size) && size.QuadPart <= 16 * 1024 * 1024;
        if (ok && size.QuadPart > 0) {
            out.resize(static_cast<size_t>(size.QuadPart));
            DWORD got = 0;
            ok = ReadFile(f, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) != FALSE;
            out.resize(ok ? got : 0);
        }
        CloseHandle(f);
        if (ok) return ReadFileResult::Ok;
    }
    return ReadFileResult::Locked;
}

} // namespace

ConfigLoadResult LoadConfigFile(const std::wstring& path, int openAttempts) {
    ConfigLoadResult res;
    std::string text;
    const ReadFileResult read = ReadWholeFile(path, openAttempts, text);
    if (read == ReadFileResult::Missing) return res;
    if (read == ReadFileResult::Locked) {
        res.status = ConfigLoadStatus::Locked;
        return res;
    }
    if (ParseConfigJson(text, res.config)) {
        res.status = ConfigLoadStatus::Ok;
        return res;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t name[64]{};
    swprintf_s(name, L"config.bad-%04u%02u%02u-%02u%02u%02u.json", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const size_t slash = path.find_last_of(L"\\/");
    const std::wstring dir = slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1);
    if (MoveFileExW(path.c_str(), (dir + name).c_str(), MOVEFILE_REPLACE_EXISTING)) res.damagedCopy = name;

    res.config = {};
    if (ReadWholeFile(path + L".bak", 1, text) == ReadFileResult::Ok && ParseConfigJson(text, res.config)) {
        res.status = ConfigLoadStatus::RestoredBackup;
        SaveConfigFile(path, res.config);
    } else {
        res.config = {};
        res.status = ConfigLoadStatus::ResetDamaged;
    }
    return res;
}

bool SaveConfigFile(const std::wstring& path, const UserConfig& cfg) {
    if (path.empty()) return false;
    const auto temp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream ofs(temp, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    const auto data = SerializeConfigJson(cfg);
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.close();
    if (ofs) {
        // ReplaceFileW keeps the previous version as the backup in the same atomic step.
        if (PathIsExistingFile(path) &&
            ReplaceFileW(path.c_str(), temp.c_str(), (path + L".bak").c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) {
            return true;
        }
        if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    }
    DeleteFileW(temp.c_str());
    return false;
}

UserConfig LoadUserConfig() {
    const std::wstring path = GetConfigFilePath();
    if (path.empty()) return {};
    ConfigLoadResult res = LoadConfigFile(path);
    g_configLocked = res.status == ConfigLoadStatus::Locked;
    const std::wstring kept = res.damagedCopy.empty()
        ? std::wstring()
        : (L" " + TrFmt("config.damaged_saved", {{"file", res.damagedCopy}}));
    switch (res.status) {
    case ConfigLoadStatus::RestoredBackup:
        g_configNotice = Tr("config.restored_backup") + kept;
        break;
    case ConfigLoadStatus::ResetDamaged:
        g_configNotice = Tr("config.reset_damaged") + kept;
        break;
    case ConfigLoadStatus::Locked:
        g_configNotice = Tr("config.locked");
        break;
    default:
        break;
    }
    return std::move(res.config);
}

std::wstring TakeConfigNotice() {
    return std::exchange(g_configNotice, {});
}

bool SaveUserConfig(const UserConfig& cfg) {
    if (g_configLocked) return false;  // never defaults over settings that could not be read
    return SaveConfigFile(GetConfigFilePath(), cfg);
}

} // namespace tamado
