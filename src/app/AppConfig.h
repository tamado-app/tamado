#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ai/AiQuotaTypes.h"

namespace tamado {

enum class PlacementMode {
    RightAdaptive,
    LeftCorner,
    RightWithLeftFallback
};

enum class ThemeStyle {
    Win11Hybrid,      // «Родной Windows 11»
    LiquidGlassLite,  // «Тихое стекло» (по умолчанию)
    CleanSolid,       // «Чистый сплошной»
    LiquidGlass       // «Жидкое стекло (Liquid Glass)»
};

enum class BackdropType { Acrylic, Mica, MicaAlt, Solid };

constexpr float BackdropTint(ThemeStyle style, bool dark, BackdropType type,
                             int tintPercent = -1, bool allowTransparency = true) {
    if (!allowTransparency || type == BackdropType::Solid || style == ThemeStyle::CleanSolid) return 1.0f;
    if (tintPercent >= 0) return static_cast<float>(std::min(tintPercent, 100)) / 100.0f;
    if (style == ThemeStyle::LiquidGlassLite) return 0.60f;
    if (!dark) return style == ThemeStyle::LiquidGlass ? 0.42f : 0.72f;
    if (style == ThemeStyle::LiquidGlass) return 0.30f;
    return 0.62f;
}

enum class RendererMode {
    GdiOnly,
    GdiCapsuleD2DPopup,
    FullD2D
};

struct QuickButtonConfig {
    std::wstring label;
    std::wstring target;
    bool operator==(const QuickButtonConfig&) const = default;
};

enum class ThemeMode { System, Dark, Light };
enum class AccentPreset {
    Graphite, // Графит / Серебро (по умолчанию)
    System,   // Системный Windows
    Cobalt,   // Кобальт
    Emerald,  // Изумруд
    Coral,    // Коралл
    Amber,    // Янтарь
    Indigo,   // Индиго
    Custom    // Свой цвет…
};
enum class CapsuleStyle { Transparent, Glass, Matte, Acrylic };
enum class CapsuleIconPack {
    Fluent = 0,
    Phosphor = 1,
    Lucide = 2,
    Filled = Phosphor,
    Minimal = Lucide
};
enum class UiFontFamily {
    Inter = 0,
    SegoeUiVariable = 1,
    GolosText = 2,
    Onest = 3,
    IbmPlexSans = 4
};
enum class UiTextScale {
    Compact = 0, // ~92%
    Normal = 1,  // 100%
    Large = 2    // ~110%
};
constexpr float UiTextScaleFactor(UiTextScale scale) {
    switch (scale) {
    case UiTextScale::Compact: return 0.92f;
    case UiTextScale::Large:   return 1.10f;
    case UiTextScale::Normal:
    default:                   return 1.00f;
    }
}
constexpr float CapsuleTextScaleFactor(UiTextScale scale) {
    switch (scale) {
    case UiTextScale::Compact: return 0.90f;
    case UiTextScale::Large:   return 1.12f;
    case UiTextScale::Normal:
    default:                   return 1.00f;
    }
}
enum class CapsuleActionKind { None, Handy, CustomCommand };
enum class CapsuleCameraMode { WhenActiveOrBlocked, Always, Hidden };
enum class CapsuleAiIconStyle { OriginalColor, MatchIconPack };
enum class CapsuleAiLayout { AutoBalance = 0, RightColumn = 1, BottomRow = 2 };
enum class CapsuleMonitorsMode { PrimaryOnly = 0, AllMonitors = 1 };
enum class PopupHeaderMode {
    Hidden = 0,
    SmartCompact = 1,
    Compact = Hidden,
    Expanded = SmartCompact
};
enum class QuickActionType {
    None = 0,
    KeepDisplay,
    KeepAwake,
    PowerMode,
    MicToggle,
    MuteToggle,
    WinSound,
    WinBluetooth,
    WinDisplay,
    WinNetwork,
    WinPower,
    WinCamera,
    TaskManager,
    Screenshot,
    CustomApp,
    ScreenRecord,
    BluetoothToggle,
    WifiToggle,
    FocusTimer
};
enum class FocusSoundMode { Chime = 0, System = 1, Silent = 2 };
struct PopupQuickSlot {
    QuickActionType type = QuickActionType::None;
    std::wstring label;
    std::wstring target;
    std::wstring arguments;
    std::string iconKey;
    bool useExeIcon = false;
    bool enabled = true;
    bool operator==(const PopupQuickSlot&) const = default;
};
inline std::vector<PopupQuickSlot> DefaultPopupQuickSlots() {
    return {
        {QuickActionType::KeepAwake,    L"", L"", L"", "", false, true},
        {QuickActionType::FocusTimer,   L"", L"", L"", "", false, true},
        {QuickActionType::Screenshot,   L"", L"", L"", "", false, true},
        {QuickActionType::ScreenRecord, L"", L"", L"", "", false, true},
        {QuickActionType::TaskManager,  L"", L"", L"", "", false, true}
    };
}
enum class PopupBlockId { Audio = 0, Media = 1, Devices = 2, AiQuotas = 3, Sensors = 4 };
enum class SensorPollPreset { Eco = 0, Balanced = 1, Fast = 2 };
enum class BatteryPollPreset { Eco = 0, Balanced = 1, Fast = 2 };

inline std::vector<PopupBlockId> DefaultPopupBlockOrder() {
    return {
        PopupBlockId::Audio,
        PopupBlockId::Media,
        PopupBlockId::Devices,
        PopupBlockId::AiQuotas,
        PopupBlockId::Sensors
    };
}

inline void NormalizePopupBlockOrder(std::vector<PopupBlockId>& order) {
    std::vector<PopupBlockId> clean;
    clean.reserve(5);
    for (PopupBlockId id : order) {
        const int v = static_cast<int>(id);
        if (v < 0 || v > 4) continue;
        if (std::find(clean.begin(), clean.end(), id) == clean.end()) {
            clean.push_back(id);
        }
    }
    for (PopupBlockId def : DefaultPopupBlockOrder()) {
        if (std::find(clean.begin(), clean.end(), def) == clean.end()) {
            clean.push_back(def);
        }
    }
    order = std::move(clean);
}

constexpr int SensorPollIntervalMs(SensorPollPreset preset, bool /*popupOpen*/ = true) {
    switch (preset) {
    case SensorPollPreset::Eco:
        return 3000;
    case SensorPollPreset::Fast:
        return 1000;
    case SensorPollPreset::Balanced:
    default:
        return 1500;
    }
}

constexpr int BatteryPollIntervalSec(BatteryPollPreset preset) {
    switch (preset) {
    case BatteryPollPreset::Eco:
        return 300;
    case BatteryPollPreset::Fast:
        return 60;
    case BatteryPollPreset::Balanced:
    default:
        return 180;
    }
}

struct CapsuleActionSlot {
    CapsuleActionKind kind = CapsuleActionKind::None;
    std::wstring label;
    std::wstring command;
    std::wstring arguments;
    bool operator==(const CapsuleActionSlot&) const = default;
};

struct AppearanceSettings {
    BackdropType backdrop = BackdropType::Acrylic;
    int tintPercent = -1;
    ThemeMode theme = ThemeMode::System;
    AccentPreset accent = AccentPreset::Cobalt;
    CapsuleStyle capsuleStyle = CapsuleStyle::Glass;
    bool animate = true;
    int capsuleTintPercent = -1;
    bool musicEqualizer = true;
    bool animateNumbers = true;
    uint32_t customAccentRgb = 0x529CFFu; // 0xRRGGBB
    UiFontFamily fontFamily = UiFontFamily::SegoeUiVariable;
    UiTextScale textScale = UiTextScale::Normal;
    bool operator==(const AppearanceSettings&) const = default;
};

struct CapsuleSettings {
    bool singleRow = false;
    bool cpu = true;
    bool cpuTemp = false;
    bool ram = true;
    bool gpuTemp = true;
    bool mic = true;
    bool player = true;
    int batteryCount = 4;
    bool lowBatteryOnly = false;
    bool vram = false;
    CapsuleIconPack iconPack = CapsuleIconPack::Lucide;
    bool micToggleButton = true;
    bool cameraToggleButton = true;
    std::array<CapsuleActionSlot, 2> quickActions = {
        CapsuleActionSlot{CapsuleActionKind::Handy, L"Handy", L"", L"--toggle-transcription"},
        CapsuleActionSlot{}
    };
    CapsuleCameraMode cameraMode = CapsuleCameraMode::WhenActiveOrBlocked;
    CapsuleAiIconStyle aiIconStyle = CapsuleAiIconStyle::OriginalColor;
    CapsuleAiLayout aiLayout = CapsuleAiLayout::RightColumn;
    bool wheelVolume = true;
    bool customFont = false;
    UiFontFamily fontFamily = UiFontFamily::SegoeUiVariable;
    UiTextScale textScale = UiTextScale::Normal;
    CapsuleMonitorsMode monitorsMode = CapsuleMonitorsMode::PrimaryOnly;
    bool operator==(const CapsuleSettings&) const = default;
};

struct PopupSettings {
    bool audio = true;
    bool media = true;
    bool sensors = true;
    bool quickActions = true;
    bool compactSystem = false; // false = Обычный (~48 DIP), true = Компактный (~32 DIP)
    int density = 1; // 0 компактно, 1 обычно, 2 наглядно
    int widthDip = 400; // 330..420 DIP
    bool cameraButton = true;
    PopupHeaderMode headerMode = PopupHeaderMode::Hidden;
    std::vector<PopupBlockId> blockOrder = DefaultPopupBlockOrder();
    bool brightnessSlider = true;
    int powerModeButton = -1; // -1 авто (вкл. на ноутбуке, выкл. на ПК), 0 выкл., 1 вкл.
    bool operator==(const PopupSettings&) const = default;
};

constexpr bool ResolvePowerModeVisible(int powerModeButton, bool hasBattery) {
    if (powerModeButton == 0) return false;
    if (powerModeButton > 0) return true;
    return hasBattery;
}

enum class NotificationSoundMode { Silent = 0, Chime = 1 };

struct NotificationSettings {
    bool enabled = true;               // global switch for popup toasts
    bool muteInFullscreen = true;      // stay completely silent in fullscreen games/video
    bool updates = true;               // one-shot toast when a new Tamado release is found
    bool lowBattery = true;            // low & critical wireless device battery
    bool fullBattery = true;           // device reached 100% while charging
    bool aiQuotas = true;              // AI quota low / restored (silent while AI block hidden)
    NotificationSoundMode soundMode = NotificationSoundMode::Silent; // separate from Focus sound
    std::string dismissedUpdateVersion; // release already shown or dismissed (never remind twice)
    bool operator==(const NotificationSettings&) const = default;
};

struct HotkeySettings {
    std::string togglePopup;      // e.g. "Ctrl+Alt+T" (empty = disabled by default)
    std::string toggleMic;        // e.g. "Ctrl+Alt+M"
    std::string cycleAudioOutput; // e.g. "Ctrl+Alt+A"
    std::string toggleFocus;      // e.g. "Ctrl+Alt+F"
    bool operator==(const HotkeySettings&) const = default;
};

struct SettingsWindowBounds {
    bool hasPosition = false;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool operator==(const SettingsWindowBounds&) const = default;
};

struct UserConfig {
    std::string language = "auto"; // "auto", "ru", "en", or external locale code
    AppearanceSettings appearance;
    CapsuleSettings capsule;
    PopupSettings popup;
    bool autoStart = false;
    std::vector<std::wstring> hiddenBatteryIds;
    std::vector<std::wstring> hiddenCapsuleBatteryIds;
    std::map<std::wstring, std::wstring> customBatteryNames;
    PlacementMode placement = PlacementMode::RightAdaptive;
    ThemeStyle themeStyle = ThemeStyle::LiquidGlassLite;
    std::vector<QuickButtonConfig> customButtons = {
        {L"", L"ms-settings:sound"}
    };
    std::vector<PopupQuickSlot> quickSlots = DefaultPopupQuickSlots();
    bool batteriesEnabled = true;
    bool batteriesShowInCapsule = true;
    bool batteriesShowInPopup = true;
    bool logitechHidppEnabled = true;
    bool wirelessHidEnabled = true;        // 2.4 GHz receivers, gamepads, standard HID battery
    // Active requests of the Wave 2 families (SteelSeries, Corsair, HyperX, ROG, EVision, ROYUAN, Glorious,
    // Machenike): written from sources and never tried on a real device, so they are opt-in.
    bool wirelessExperimentalEnabled = false;
    bool batteryPauseInFullscreen = true;  // no active HID requests while a game is fullscreen
    bool appleBleEnabled = true;           // AirPods / Beats levels from their BLE advertisements (listen only)
    bool twsRfcommEnabled = true;          // Non-Apple TWS levels via short Classic Bluetooth RFCOMM sessions
    int batteryLowThreshold = 20;
    BatteryPollPreset batteryPollPreset = BatteryPollPreset::Balanced;
    bool batteryForecastEnabled = true;
    SensorPollPreset sensorPollPreset = SensorPollPreset::Balanced;
    bool cpuTempExternalEnabled = true;    // Read-only bridges to running Core Temp / LHM / HWiNFO / AIDA64
    bool cpuTempAcpiEnabled = true;        // Cautious ACPI Thermal Zone fallback via 4-stage liveness filter

    bool aiQuotasEnabled = true;
    bool aiQuotasShowInCapsule = true;
    bool aiQuotasShowInPopup = true;
    // The user turned an AI source on by hand (Settings toggle / setup button): keep the block
    // visible even without an installed CLI (decision 2A hides it on a clean PC otherwise).
    bool aiQuotasManualOptIn = false;
    int aiQuotasPollMinutes = 5;
    std::vector<AiProviderConfig> aiProviders = DefaultAiProviders();
    std::vector<std::wstring> batteryPriorityIds;
    std::string capsuleQuotaProvider = "both"; // "", "codex", "antigravity", "opencode", "both"
    AiWindowKind capsuleQuotaWindow = AiWindowKind::Session5h;
    CapsuleQuotaWindowMode capsuleQuotaWindowMode = CapsuleQuotaWindowMode::Session5h;

    bool checkUpdatesDaily = true;
    int64_t lastUpdateCheckUnix = 0;
    // Strict opt-in (default OFF): when explicitly enabled in the installer or Settings,
    // sends at most one anonymized hardware compatibility report for a newly seen unsupported device.
    bool hwReportAutoUnknown = false;
    NotificationSettings notifications;
    HotkeySettings hotkeys;
    SettingsWindowBounds settingsWindowBounds;

    bool keepAwakeShowInCapsule = true;
    int keepAwakeCustomMinutes = 180; // 15..720 (default 3 ч)
    bool focusShowInCapsule = true;
    int focusCustomMinutes = 35;      // 5..180 (default 35 мин)
    FocusSoundMode focusSoundMode = FocusSoundMode::Chime;
    bool operator==(const UserConfig&) const = default;
};

struct AppOptions : UserConfig {
    RendererMode renderer = RendererMode::GdiOnly;
    int marginDip = 8;
    bool probeTaskbar = false;
    bool probeSensors = false;
    bool probeBatteries = false;
    bool probeCamera = false;
    bool probeRadios = false;
    bool probeAi = false;
    bool probeAiAll = false;
    bool probeAntigravity = false;
    bool benchmarkMemory = false;
    int benchmarkCycles = 200;
    bool releasePopupResources = true;
    bool testAudioSwitch = false;
    bool switchAndRestore = false;
    bool uninstall = false;
    bool exportDiag = false;
    std::wstring listenHid;  // "VID:PID"
    int listenSeconds = 20;
};

} // namespace tamado
