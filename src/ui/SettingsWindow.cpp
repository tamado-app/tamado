#include "ui/SettingsWindow.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include "ai/AiCliSetup.h"
#include "ai/MiniJson.h"
#include "app/AppInfo.h"
#include "app/ConfigStore.h"
#include "app/I18n.h"
#include "app/QuickActions.h"
#include "app/SystemPaths.h"
#include "app/WinTheme.h"
#include "diag/HwReport.h"
#include "sensors/SensorFormat.h"
#include "ui/Animation.h"
#include "ui/CapsuleWindow.h"
#include "ui/DesignTokens.h"
#include "ui/SoftD2DCanvas.h"
#include "ui/TooltipWindow.h"
#include "ui/UiFonts.h"
#include "ui/VectorIcons.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif

namespace tamado {
namespace {

constexpr wchar_t kWindowClass[] = L"Tamado_Settings_V2";
constexpr int kDefaultWidthDip = 840;
constexpr int kDefaultHeightDip = 680;
constexpr int kMinWidthDip = 760;
constexpr int kMinHeightDip = 540;
constexpr float kSidebarWidthDip = 224.0f;
constexpr float kHeaderHeightDip = 64.0f;
constexpr float kContentMaxWidthDip = 620.0f;
constexpr UINT_PTR kAnimTimerId = 4101;
constexpr UINT kInlineEditId = 4201;

struct NavTabInfo {
    const char* titleKey;
    const char* subtitleKey;
    icons::IconId icon;
    int group; // 0 = Interface, 1 = Modules & System
};

constexpr std::array<NavTabInfo, 6> kTabs = {{
    {"settings.tab.appearance", "settings.tab.appearance_sub", icons::IconId::AppSparkle, 0},
    {"settings.tab.capsule",    "settings.tab.capsule_sub",    icons::IconId::Sliders, 0},
    {"settings.tab.popup",      "settings.tab.popup_sub",      icons::IconId::DisplayAwake, 0},
    {"settings.tab.devices",    "settings.tab.devices_sub",    icons::IconId::Headphones, 1},
    {"settings.tab.quotas",     "settings.tab.quotas_sub",     icons::IconId::Activity, 1},
    {"settings.tab.general",    "settings.tab.general_sub",    icons::IconId::Settings, 1}
}};

struct AccentSwatchInfo {
    AccentPreset preset;
    const char* nameKey;
};

constexpr std::array<AccentSwatchInfo, 7> kAccentSwatches = {{
    {AccentPreset::Graphite, "settings.accent.graphite"},
    {AccentPreset::System,   "settings.accent.system"},
    {AccentPreset::Cobalt,   "settings.accent.cobalt"},
    {AccentPreset::Emerald,  "settings.accent.emerald"},
    {AccentPreset::Coral,    "settings.accent.coral"},
    {AccentPreset::Amber,    "settings.accent.amber"},
    {AccentPreset::Indigo,   "settings.accent.indigo"}
}};

struct QuickActionChoice {
    QuickActionType type;
    const char* labelKey;
};

constexpr std::array<QuickActionChoice, 18> kQuickActionChoices = {{
    {QuickActionType::None,            "settings.qchoice.none"},
    {QuickActionType::KeepAwake,       "settings.qchoice.keep_awake"},
    {QuickActionType::FocusTimer,      "settings.qchoice.focus"},
    {QuickActionType::Screenshot,      "quick.screenshot"},
    {QuickActionType::ScreenRecord,    "quick.screen_record"},
    {QuickActionType::BluetoothToggle, "quick.bluetooth_toggle"},
    {QuickActionType::WifiToggle,      "quick.wifi_toggle"},
    {QuickActionType::TaskManager,     "quick.task_manager"},
    {QuickActionType::CustomApp,       "settings.qchoice.custom_app"},
    {QuickActionType::WinBluetooth,    "quick.win_bluetooth"},
    {QuickActionType::WinNetwork,      "quick.win_network"},
    {QuickActionType::WinSound,        "quick.win_sound"},
    {QuickActionType::WinDisplay,      "quick.win_display"},
    {QuickActionType::WinPower,        "quick.win_power"},
    {QuickActionType::WinCamera,       "quick.win_camera"},
    {QuickActionType::PowerMode,       "quick.power_mode"},
    {QuickActionType::MicToggle,       "quick.mic_toggle"},
    {QuickActionType::MuteToggle,      "quick.mute_toggle"}
}};

std::wstring BuildFileFilter(const std::wstring& label1, const wchar_t* pat1,
                             const std::wstring& label2, const wchar_t* pat2) {
    std::wstring out;
    out.append(label1);
    out.push_back(L'\0');
    out.append(pat1);
    out.push_back(L'\0');
    out.append(label2);
    out.push_back(L'\0');
    out.append(pat2);
    out.push_back(L'\0');
    out.push_back(L'\0');
    return out;
}

std::wstring ToLowerRu(const std::wstring& input) {
    if (input.empty()) return {};
    std::wstring out = input;
    CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return out;
}

bool ContainsInsensitive(const std::wstring& haystack, const std::wstring& needleLower) {
    if (needleLower.empty()) return true;
    return ToLowerRu(haystack).find(needleLower) != std::wstring::npos;
}

std::wstring PopupBlockLabel(PopupBlockId id) {
    switch (id) {
    case PopupBlockId::Audio:    return Tr("settings.block.audio");
    case PopupBlockId::Media:    return Tr("settings.block.media");
    case PopupBlockId::Devices:  return Tr("settings.block.devices");
    case PopupBlockId::AiQuotas: return Tr("settings.block.ai");
    case PopupBlockId::Sensors:  return Tr("settings.block.sensors");
    default:                     return Tr("settings.block.fallback");
    }
}

icons::IconId PopupBlockIcon(PopupBlockId id) {
    switch (id) {
    case PopupBlockId::Audio:    return icons::IconId::VolumeHigh;
    case PopupBlockId::Media:    return icons::IconId::Music;
    case PopupBlockId::Devices:  return icons::IconId::Headphones;
    case PopupBlockId::AiQuotas: return icons::IconId::AppSparkle;
    case PopupBlockId::Sensors:  return icons::IconId::Cpu;
    default:                     return icons::IconId::Settings;
    }
}

icons::IconId QuickActionPreviewIcon(const PopupQuickSlot& slot) {
    switch (slot.type) {
    case QuickActionType::KeepDisplay:  return icons::IconId::DisplayAwake;
    case QuickActionType::KeepAwake:    return icons::IconId::KeepAwake;
    case QuickActionType::PowerMode:    return icons::IconId::PowerBalanced;
    case QuickActionType::MicToggle:    return icons::IconId::Mic;
    case QuickActionType::MuteToggle:   return icons::IconId::VolumeHigh;
    case QuickActionType::WinSound:     return icons::IconId::Sliders;
    case QuickActionType::WinBluetooth: return icons::IconId::Bluetooth;
    case QuickActionType::WinDisplay:   return icons::IconId::DisplayAwake;
    case QuickActionType::WinNetwork:   return icons::IconId::Wifi;
    case QuickActionType::WinPower:     return icons::IconId::PowerSettings;
    case QuickActionType::WinCamera:    return icons::IconId::Camera;
    case QuickActionType::TaskManager:     return icons::IconId::TaskManager;
    case QuickActionType::Screenshot:      return icons::IconId::Screenshot;
    case QuickActionType::ScreenRecord:    return icons::IconId::AppVideo;
    case QuickActionType::BluetoothToggle: return icons::IconId::Bluetooth;
    case QuickActionType::WifiToggle:      return icons::IconId::Wifi;
    case QuickActionType::FocusTimer:      return icons::IconId::Timer;
    case QuickActionType::CustomApp:       return icons::IconIdFromKey(slot.iconKey, icons::IconId::AppRocket);
    case QuickActionType::None:
    default:                            return icons::IconId::EyeOff;
    }
}

constexpr std::array<UiFontFamily, 5> kFontDropdownOrder = {
    UiFontFamily::SegoeUiVariable,
    UiFontFamily::Inter,
    UiFontFamily::GolosText,
    UiFontFamily::Onest,
    UiFontFamily::IbmPlexSans
};

int FontFamilyToDropdownIndex(UiFontFamily family) {
    for (size_t i = 0; i < kFontDropdownOrder.size(); ++i) {
        if (kFontDropdownOrder[i] == family) return static_cast<int>(i);
    }
    return 0;
}

UiFontFamily DropdownIndexToFontFamily(int idx) {
    return kFontDropdownOrder[static_cast<size_t>(std::clamp(idx, 0, static_cast<int>(kFontDropdownOrder.size()) - 1))];
}

int QuickActionChoiceIndex(QuickActionType type) {
    if (type == QuickActionType::KeepDisplay) type = QuickActionType::KeepAwake;
    for (size_t i = 0; i < kQuickActionChoices.size(); ++i) {
        if (kQuickActionChoices[i].type == type) return static_cast<int>(i);
    }
    return 0;
}

struct DeviceChoice {
    std::wstring id;
    std::wstring label;
    std::wstring rawName;
    std::wstring note;
    DeviceCategory category = DeviceCategory::Other;
    int percent = -1;
    bool isConnected = true;
};

D2D1_COLOR_F BlendColor(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t);
}

bool PtInRectF(D2D1_RECT_F r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

RECT ToWinRect(D2D1_RECT_F r) {
    return RECT{
        static_cast<LONG>(std::lround(r.left)),
        static_cast<LONG>(std::lround(r.top)),
        static_cast<LONG>(std::lround(r.right)),
        static_cast<LONG>(std::lround(r.bottom))
    };
}

// ---- Declarative Row Model -------------------------------------------------

enum class RowKind {
    PreviewScene,
    Toggle,
    Segmented,
    Dropdown,
    AccentSwatches,
    Slider,
    BlockOrder,
    DeviceItem,
    CapsuleSlot,
    QuickSlot,
    ActionButtons,
    AboutCard,
    InfoNotice,
    Hotkey
};

struct ActionButtonSpec {
    std::wstring id;
    std::wstring label;
    icons::IconId icon = icons::IconId::Info;
    bool hasIcon = false;
    bool primary = false;
    bool enabled = true;
    std::wstring tooltip;
    std::function<void()> onClick;
};

struct SettingsRow {
    std::wstring key;
    int page = 0;
    std::wstring groupTitle;
    RowKind kind = RowKind::Toggle;
    std::wstring title;
    std::wstring subtitle;
    std::wstring keywords;
    std::wstring tooltip;
    bool enabled = true;
    bool hasLeadingIcon = false;
    icons::IconId leadingIcon = icons::IconId::Settings;
    std::string aiProviderIcon; // "codex" / "antigravity" / ""

    // Toggle
    bool toggleValue = false;
    std::function<void(bool)> onToggle;

    // Segmented / Dropdown
    std::vector<std::wstring> options;
    int selectedIndex = 0;
    std::function<void(int)> onSelect;

    // Slider
    int sliderMin = 0;
    int sliderMax = 100;
    int sliderValue = 0;
    std::wstring sliderUnit;
    std::wstring sliderResetLabel;
    bool sliderShowReset = false;
    std::function<void(int)> onSliderPreview;
    std::function<void(int)> onSliderCommit;
    std::function<void()> onSliderReset;

    // Order rows (Blocks / Devices)
    bool canMoveUp = false;
    bool canMoveDown = false;
    std::function<void()> onMoveUp;
    std::function<void()> onMoveDown;
    bool deviceHidden = false;
    bool deviceConnected = true;
    int devicePercent = -1;
    std::function<void()> onDeviceToggleHide;
    std::function<void()> onDeviceRename;
    std::function<void()> onDeviceDelete;

    // Slot index (CapsuleSlot 0..1 or QuickSlot 0..4)
    int slotIndex = -1;

    // ActionButtons / InfoNotice
    std::vector<ActionButtonSpec> buttons;
    int statusDot = 0; // 0 = none, 1 = good/active, 2 = neutral/muted

    // Hotkey row
    HotkeyAction hotkeyAction = HotkeyAction::TogglePopup;
    std::wstring hotkeyDisplay;
    bool hotkeyHasValue = false;
    bool hotkeyRecording = false;
    bool hotkeyConflict = false;
    bool subtitleIsError = false;
    bool subtitleIsAccent = false;
    std::function<void()> onHotkeyClick;
    std::function<void()> onHotkeyClear;

    // Computed layout (content coordinates: y relative to top of scroll area)
    D2D1_RECT_F rowRect{};
    D2D1_RECT_F controlRect{};
    std::vector<D2D1_RECT_F> subRects; // segments, swatches, buttons, slot fields, icon tiles
};

struct SettingsGroup {
    std::wstring title;
    int jumpPage = -1; // >= 0 in search mode: clicking header jumps to that tab
    std::vector<SettingsRow> rows;
    D2D1_RECT_F headerRect{};
    D2D1_RECT_F cardRect{};
};

struct HitTarget {
    std::wstring id;
    D2D1_RECT_F rect{}; // screen-space (client coordinates of SettingsWindow)
    bool inScrollArea = false;
    std::wstring tooltip;
    bool handCursor = true;
    std::function<void()> onClick;
};

struct SettingsColors {
    bool dark = true;
    bool highContrast = false;
    COLORREF captionRef = RGB(19, 22, 29);
    COLORREF captionTextRef = RGB(245, 247, 251);
    D2D1_COLOR_F sidebarTop{};
    D2D1_COLOR_F sidebarBottom{};
    D2D1_COLOR_F sidebarSep{};
    D2D1_COLOR_F bodyBg{};
    D2D1_COLOR_F cardBg{};
    D2D1_COLOR_F cardBorder{};
    D2D1_COLOR_F rowSep{};
    D2D1_COLOR_F rowHover{};
    D2D1_COLOR_F controlBg{};
    D2D1_COLOR_F controlHover{};
    D2D1_COLOR_F controlPress{};
    D2D1_COLOR_F controlBorder{};
    D2D1_COLOR_F segTrack{};
    D2D1_COLOR_F segActive{};
    D2D1_COLOR_F segActiveBorder{};
    D2D1_COLOR_F dropdownBg{};
    D2D1_COLOR_F dropdownBorder{};
    D2D1_COLOR_F textPrimary{};
    D2D1_COLOR_F textSecondary{};
    D2D1_COLOR_F textMuted{};
    D2D1_COLOR_F textDisabled{};
    D2D1_COLOR_F accent{};
    D2D1_COLOR_F accentSoft{};
    D2D1_COLOR_F onAccent{};
    D2D1_COLOR_F good{};
    D2D1_COLOR_F warning{};
    D2D1_COLOR_F critical{};
    COLORREF editBgRef = RGB(30, 35, 46);
    COLORREF editTextRef = RGB(245, 247, 251);
};

// ---- SettingsSession -------------------------------------------------------

class SettingsSession {
public:
    bool ownedByWindow = false;

    SettingsSession(
        HWND& handle,
        const UserConfig& config,
        const BatterySnapshot& batteries,
        SettingsWindow::Apply apply,
        SettingsWindow::PreviewTint previewTint,
        const CapsuleWindow* capsulePreview,
        SettingsWindow::PreviewTint previewCapsuleTint,
        SettingsWindow::PreviewTint previewWidth,
        bool brightnessSupported,
        SettingsUpdateHooks updateHooks,
        SettingsAiHooks aiHooks,
        SettingsHotkeyHooks hotkeyHooks,
        SettingsHwReportHooks hwReportHooks,
        SettingsWindowHooks windowHooks)
        : handle_(handle),
          config_(config),
          apply_(std::move(apply)),
          previewTint_(std::move(previewTint)),
          capsulePreview_(capsulePreview),
          previewCapsuleTint_(std::move(previewCapsuleTint)),
          previewWidth_(std::move(previewWidth)),
          brightnessSupported_(brightnessSupported),
          updateHooks_(std::move(updateHooks)),
          updateState_(updateHooks_.initialState),
          aiHooks_(std::move(aiHooks)),
          aiQuotaState_(aiHooks_.initialSnapshot),
          hotkeyHooks_(std::move(hotkeyHooks)),
          hotkeyStatuses_(hotkeyHooks_.initialStatuses),
          hwReportHooks_(std::move(hwReportHooks)),
          windowHooks_(std::move(windowHooks)),
          cpuTempReading_(windowHooks_.initialCpuTemp) {
        hasLaptopBattery_ = brightnessSupported_ || QueryLaptopPowerInfo(false).hasBattery;
        RefreshAiCliAvailability();
        NormalizePopupBlockOrder(config_.popup.blockOrder);
        EnsureFiveQuickSlots(config_);
        for (const auto& device : batteries.devices) {
            if (!device.id.empty()) {
                const std::wstring baseLabel = device.shortName.empty() ? device.name : device.shortName;
                initialDevices_.push_back({device.id, baseLabel, device.name, device.note, device.category, device.percent, device.isConnected});
            }
        }
        RebuildDeviceList();
        statusText_.clear();
        statusIsError_ = false;
    }

    ~SettingsSession() {
        if (capturingHotkey_ >= 0) {
            capturingHotkey_ = -1;
            if (hotkeyHooks_.onSuspendHotkeys) hotkeyHooks_.onSuspendHotkeys(false);
        }
        DestroyInlineEdit(false);
        tooltip_.Destroy();
        canvas_.Release();
    }

    static int QueryMonitorDpi(HMONITOR mon, HWND fallbackHwnd) {
        if (mon) {
            using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
            static HMODULE shcore = LoadSystemDll(L"shcore.dll");
            static auto getDpi = shcore
                ? reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"))
                : nullptr;
            if (getDpi) {
                UINT dx = 0, dy = 0;
                if (SUCCEEDED(getDpi(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx > 0) {
                    return static_cast<int>(dx);
                }
            }
        }
        if (fallbackHwnd) {
            const UINT d = GetDpiForWindow(fallbackHwnd);
            if (d > 0) return static_cast<int>(d);
        }
        return 96;
    }

    static std::vector<RectI> EnumerateMonitorWorkAreas() {
        std::vector<RectI> areas;
        EnumDisplayMonitors(
            nullptr, nullptr,
            [](HMONITOR hMon, HDC, LPRECT, LPARAM lp) -> BOOL {
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(hMon, &mi)) {
                    auto* out = reinterpret_cast<std::vector<RectI>*>(lp);
                    out->push_back(RectI{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom});
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&areas));
        return areas;
    }

    void OpenAt(HMONITOR monitor, bool activate) {
        RefreshExternalLocales();
        dpi_ = QueryMonitorDpi(monitor, hwnd_);
        if (dpi_ <= 0) dpi_ = 96;
        canvas_.SetFontFamily(config_.appearance.fontFamily);
        canvas_.EnsureTextMetricsReady();

        MONITORINFO mi{sizeof(mi)};
        RectI workArea{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        if (monitor && GetMonitorInfoW(monitor, &mi)) {
            workArea = RectI{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
        }

        SettingsPlacementInput pin;
        pin.workArea = workArea;
        pin.defaultW = Dip(kDefaultWidthDip);
        pin.defaultH = Dip(kDefaultHeightDip);
        pin.minW = Dip(kMinWidthDip);
        pin.minH = Dip(kMinHeightDip);
        pin.gapPx = Dip(12);
        pin.marginPx = Dip(12);
        pin.hasPopup = !windowHooks_.popupRectPx.IsEmpty();
        pin.popupRect = windowHooks_.popupRectPx;
        pin.savedBounds = config_.settingsWindowBounds;
        pin.allWorkAreas = EnumerateMonitorWorkAreas();

        const SettingsPlacementResult placed = ComputeSettingsWindowRect(pin);
        const RectI targetRect = placed.rect;

        // If saved bounds landed on a different monitor, resolve DPI for that monitor too.
        if (placed.usedSavedBounds) {
            const POINT center{(targetRect.left + targetRect.right) / 2, (targetRect.top + targetRect.bottom) / 2};
            if (HMONITOR savedMon = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST)) {
                const int savedDpi = QueryMonitorDpi(savedMon, hwnd_);
                if (savedDpi > 0) dpi_ = savedDpi;
            }
        }

        ApplyWindowDwmTheme();
        SetWindowPos(hwnd_, nullptr, targetRect.left, targetRect.top,
                     targetRect.Width(), targetRect.Height(),
                     SWP_NOZORDER | SWP_FRAMECHANGED | (activate ? 0 : SWP_NOACTIVATE));
        RebuildAll();
        if (windowHooks_.onCreated) windowHooks_.onCreated(hwnd_);
        ShowWindow(hwnd_, activate ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
        if (activate) SetForegroundWindow(hwnd_);
        if (windowHooks_.onZOrderSync) windowHooks_.onZOrderSync();
        Render();
    }

    void NotifyZOrderSync() {
        if (windowHooks_.onZOrderSync) windowHooks_.onZOrderSync();
    }

    void Refresh(const UserConfig& config) {
        if (applying_) return;
        config_ = config;
        NormalizePopupBlockOrder(config_.popup.blockOrder);
        EnsureFiveQuickSlots(config_);
        RebuildDeviceList();
        if (hwnd_) SetWindowTextW(hwnd_, Tr("settings.window_title").c_str());
        canvas_.SetFontFamily(config_.appearance.fontFamily);
        ApplyWindowDwmTheme();
        RebuildAll();
        Render();
    }

    void SetUpdateState(const UpdateState& state) {
        updateState_ = state;
        RebuildAll();
        Render();
    }

    void SetCpuTempReading(const CpuTempReading& reading) {
        if (reading.tempC == cpuTempReading_.tempC &&
            reading.source == cpuTempReading_.source &&
            reading.isAcpiPlatform == cpuTempReading_.isAcpiPlatform) {
            return;
        }
        cpuTempReading_ = reading;
        if (page_ == 5 || !searchQuery_.empty()) {
            RebuildAll();
            Render();
        }
    }

    void RefreshAiCliAvailability() {
        codexCliInstalled_ = !FindCodexCliPath().empty();
        agyCliInstalled_ = !FindAgyCliPath().empty();
    }

    void SetAiQuotaState(const AiQuotaSnapshot& snapshot) {
        aiQuotaState_ = snapshot;
        RefreshAiCliAvailability();
        RebuildAll();
        Render();
    }

    void SetHotkeyStatuses(const HotkeyStatusArray& statuses) {
        hotkeyStatuses_ = statuses;
        RebuildAll();
        Render();
    }

    void OpenHwReportModal() {
        if (!diag::IsHwReportAllowed()) return;
        CancelHotkeyCapture(true);
        DestroyInlineEdit(true);
        CloseDropdown();
        tooltip_.Hide();
        hwModal_.active = true;
        hwModal_.loading = true;
        hwModal_.sending = false;
        hwModal_.sendCurrent = 0;
        hwModal_.sendTotal = 0;
        hwModal_.showTechDetails = false;
        hwModal_.statusMessage.clear();
        hwModal_.statusIsError = false;
        hwModal_.statusIsSuccess = false;
        hwModal_.listScrollY = 0.0f;
        hwModal_.listMaxScroll = 0.0f;
        hwModal_.jsonScrollY = 0.0f;
        hwModal_.jsonMaxScroll = 0.0f;
        hwModal_.previewIndex = 0;
        hwModal_.checked.clear();
        if (hwReportHooks_.onRequestCandidates) {
            hwReportHooks_.onRequestCandidates();
        } else {
            hwModal_.loading = false;
        }
        Render();
    }

    void CloseHwReportModal() {
        if (!hwModal_.active || hwModal_.sending) return;
        CloseDropdown();
        hwModal_.active = false;
        hwModal_.showTechDetails = false;
        hwModal_.statusMessage.clear();
        Render();
    }

    void SetHwReportCandidates(const std::vector<diag::HwReportCandidate>& candidates) {
        hwModal_.candidates = candidates;
        hwModal_.checked.assign(candidates.size(), false);
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (!candidates[i].alreadySent) hwModal_.checked[i] = true;
        }
        hwModal_.loading = false;
        hwModal_.previewIndex = 0;
        hwModal_.listScrollY = 0.0f;
        hwModal_.jsonScrollY = 0.0f;
        RebuildHwModalJsonLines();
        if (hwModal_.active) Render();
    }

    void SetHwReportSendProgress(int current, int total) {
        if (!hwModal_.active || !hwModal_.sending) return;
        hwModal_.sendCurrent = current;
        hwModal_.sendTotal = total;
        Render();
    }

    void SetHwReportBatchResult(const diag::HwReportBatchResult& result) {
        hwModal_.sending = false;
        hwModal_.sendCurrent = 0;
        hwModal_.sendTotal = 0;
        hwModal_.statusMessage = result.message;
        const bool ok = (result.failedCount == 0 && (result.sentCount > 0 || result.alreadySentCount > 0));
        hwModal_.statusIsSuccess = ok;
        hwModal_.statusIsError = (result.failedCount > 0);
        for (const auto& sig : result.completedSigHashes) {
            for (size_t i = 0; i < hwModal_.candidates.size(); ++i) {
                if (hwModal_.candidates[i].sigHash == sig) {
                    hwModal_.candidates[i].alreadySent = true;
                    if (i < hwModal_.checked.size()) hwModal_.checked[i] = false;
                }
            }
        }
        if (hwModal_.active) Render();
    }

    void SetHwReportTechDetailsExpanded(bool expanded) {
        if (!hwModal_.active) return;
        CloseDropdown();
        hwModal_.showTechDetails = expanded;
        hwModal_.jsonScrollY = 0.0f;
        if (expanded) RebuildHwModalJsonLines();
        Render();
    }

    void SelectPage(int page) {
        page = std::clamp(page, 0, static_cast<int>(kTabs.size()) - 1);
        const bool leavingSearch = !searchQuery_.empty();
        if (page_ == page && !leavingSearch) return;
        CancelHotkeyCapture(true);
        DestroyInlineEdit(true);
        CloseDropdown();
        if (leavingSearch) {
            searchQuery_.clear();
        }
        page_ = page;
        scrollTarget_ = 0.0f;
        scrollCurrent_ = 0.0f;
        RebuildAll();
        Render();
    }

    void FocusUpdatesSection() {
        SelectPage(5);
        const std::wstring updTitle = Tr("settings.gen.updates_group");
        for (const auto& g : groups_) {
            if (g.title == updTitle) {
                const float desired = std::max(0.0f, g.cardRect.top - DipF(36.0f));
                scrollTarget_ = std::clamp(desired, 0.0f, maxScroll_);
                scrollCurrent_ = scrollTarget_;
                Render();
                break;
            }
        }
    }

    int CurrentPage() const { return page_; }

    void SetSearchQuery(const std::wstring& query) {
        CancelHotkeyCapture(true);
        CloseDropdown();
        searchQuery_ = query;
        scrollTarget_ = 0.0f;
        scrollCurrent_ = 0.0f;
        RebuildAll();
        Render();
    }

    int SearchResultCount() const {
        int total = 0;
        for (const auto& g : groups_) total += static_cast<int>(g.rows.size());
        return total;
    }

    bool VerifyLayoutIntegrity() const {
        if (clientW_ <= 0 || clientH_ <= 0) return false;
        const float scrollLeft = DipF(kSidebarWidthDip);
        const float scrollRight = static_cast<float>(clientW_);
        float prevCardBottom = -1.0f;
        for (const auto& g : groups_) {
            if (g.cardRect.left < scrollLeft - 1.0f || g.cardRect.right > scrollRight + 1.0f) {
                return false;
            }
            if (prevCardBottom >= 0.0f && g.cardRect.top < prevCardBottom - 0.5f) {
                return false;
            }
            prevCardBottom = g.cardRect.bottom;
            for (const auto& r : g.rows) {
                if (r.rowRect.right > g.cardRect.right + 1.0f || r.rowRect.left < g.cardRect.left - 1.0f) {
                    return false;
                }
                if (r.rowRect.bottom <= r.rowRect.top) return false;
                if (r.controlRect.right > g.cardRect.right + 1.0f) return false;
                for (const auto& sr : r.subRects) {
                    if (sr.right > g.cardRect.right + 1.5f || sr.left < g.cardRect.left - 1.5f) {
                        return false;
                    }
                }
            }
        }
        if (!groups_.empty() && contentHeight_ < groups_.back().cardRect.bottom) {
            return false;
        }
        if (searchQuery_.empty()) {
            if (resetBtnRect_.left < scrollLeft - 1.0f || resetBtnRect_.right > scrollRight + 1.0f ||
                resetBtnRect_.bottom > scrollViewport_.top + 1.0f) {
                return false;
            }
        }
        if (HasSidebarUpdateButton()) {
            if (sidebarUpdateRect_.top <= navRects_.back().bottom + 2.0f ||
                sidebarUpdateRect_.bottom > versionRect_.top + 1.0f) {
                return false;
            }
        }
        return true;
    }

    bool TranslateKey(MSG& msg) {
        if (capturingHotkey_ >= 0) {
            if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
                HandleHotkeyCaptureKeyDown(static_cast<uint32_t>(msg.wParam), msg.lParam);
                return true;
            }
            if (msg.message == WM_KEYUP || msg.message == WM_SYSKEYUP) {
                HandleHotkeyCaptureKeyUp();
                return true;
            }
            if (msg.message == WM_CHAR || msg.message == WM_SYSCHAR) {
                return true;
            }
        }
        if (inlineEdit_ && (msg.hwnd == inlineEdit_)) {
            if (msg.message == WM_KEYDOWN) {
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (ctrl && (msg.wParam == 'F' || msg.wParam == 'f') && inlineEditIsSearch_) {
                    SendMessageW(inlineEdit_, EM_SETSEL, 0, -1);
                    return true;
                }
                if (msg.wParam == VK_RETURN) {
                    if (inlineEditIsSearch_) {
                        SetFocus(hwnd_);
                    } else {
                        DestroyInlineEdit(true);
                    }
                    return true;
                }
                if (msg.wParam == VK_ESCAPE) {
                    if (inlineEditIsSearch_) {
                        DestroyInlineEdit(false);
                        if (!searchQuery_.empty()) {
                            SetSearchQuery(L"");
                        }
                    } else {
                        DestroyInlineEdit(false);
                    }
                    return true;
                }
            }
            return false;
        }
        if (msg.message == WM_KEYDOWN) {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (ctrl && (msg.wParam == 'F' || msg.wParam == 'f')) {
                OpenSearchEdit();
                return true;
            }
            if (msg.wParam == VK_ESCAPE) {
                if (dropdown_.active) {
                    CloseDropdown();
                    Render();
                    return true;
                }
                if (hwModal_.active) {
                    CloseHwReportModal();
                    return true;
                }
                if (!searchQuery_.empty()) {
                    SetSearchQuery(L"");
                    return true;
                }
                PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                return true;
            }
        }
        return false;
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        SettingsSession* self = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            self = static_cast<SettingsSession*>(cs->lpCreateParams);
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
        return self->HandleMessage(msg, wParam, lParam);
    }

private:
    float DipF(float dip) const { return dip * static_cast<float>(dpi_) / 96.0f; }
    int Dip(float dip) const { return static_cast<int>(std::lround(DipF(dip))); }
    float TextScale() const { return UiTextScaleFactor(config_.appearance.textScale); }
    bool IsDark() const { return ResolveDarkMode(config_.appearance.theme); }

    static void EnsureFiveQuickSlots(UserConfig& cfg) {
        if (cfg.quickSlots.empty()) {
            cfg.quickSlots = DefaultPopupQuickSlots();
        }
        while (cfg.quickSlots.size() < 5) {
            cfg.quickSlots.push_back(PopupQuickSlot{QuickActionType::None, L"", L"", L"", "", false, false});
        }
        if (cfg.quickSlots.size() > 5) {
            cfg.quickSlots.resize(5);
        }
    }

    void RebuildDeviceList() {
        devices_ = initialDevices_;
        std::stable_sort(devices_.begin(), devices_.end(), [&](const auto& a, const auto& b) {
            return std::find(config_.batteryPriorityIds.begin(), config_.batteryPriorityIds.end(), a.id) <
                   std::find(config_.batteryPriorityIds.begin(), config_.batteryPriorityIds.end(), b.id);
        });
        for (const auto& id : config_.hiddenBatteryIds) {
            if (std::none_of(devices_.begin(), devices_.end(), [&](const auto& d) { return d.id == id; })) {
                devices_.push_back({id, Tr("settings.dev.offline_unknown"), L"", L"", DeviceCategory::Other, -1, false});
            }
        }
        for (auto& d : devices_) {
            if (const auto it = config_.customBatteryNames.find(d.id);
                it != config_.customBatteryNames.end() && !it->second.empty()) {
                d.label = it->second;
            }
        }
    }

    SettingsColors ResolveColors() const {
        SettingsColors c{};
        c.dark = IsDark();
        c.highContrast = IsHighContrastEnabled();
        const COLORREF accRef = ResolveAccent(config_.appearance.accent, c.dark, config_.appearance.customAccentRgb);
        const auto pal = design::ResolvePalette(ThemeStyle::CleanSolid, c.dark, c.highContrast, accRef);
        c.accent = pal.semantic.accent;
        c.accentSoft = pal.semantic.accentSoft;
        c.onAccent = pal.text.onAccent;
        c.good = pal.semantic.good;
        c.warning = pal.semantic.warning;
        c.critical = pal.semantic.critical;
        c.textPrimary = pal.text.primary;
        c.textSecondary = pal.text.secondary;
        c.textMuted = pal.text.muted;
        c.textDisabled = pal.text.disabled;

        if (c.highContrast) {
            c.captionRef = GetSysColor(COLOR_WINDOW);
            c.captionTextRef = GetSysColor(COLOR_WINDOWTEXT);
            c.sidebarTop = pal.surface.shellSolid;
            c.sidebarBottom = pal.surface.shellSolid;
            c.sidebarSep = pal.surface.separator;
            c.bodyBg = pal.surface.shellSolid;
            c.cardBg = pal.surface.card;
            c.cardBorder = pal.surface.cardBorder;
            c.rowSep = pal.surface.separator;
            c.rowHover = pal.surface.cardHover;
            c.controlBg = pal.surface.controlRest;
            c.controlHover = pal.surface.controlHover;
            c.controlPress = pal.surface.controlPress;
            c.controlBorder = pal.surface.cardBorder;
            c.segTrack = pal.surface.controlRest;
            c.segActive = pal.semantic.accent;
            c.segActiveBorder = pal.surface.cardBorder;
            c.dropdownBg = pal.surface.popoverBg;
            c.dropdownBorder = pal.surface.popoverBorder;
            c.editBgRef = GetSysColor(COLOR_WINDOW);
            c.editTextRef = GetSysColor(COLOR_WINDOWTEXT);
            return c;
        }

        // Decision 2A: Calm matte surface + subtle Windows 11 Mica-tinted sidebar.
        const D2D1_COLOR_F sysAcc = D2DFromColorRef(GetSystemAccentColor(c.dark), 1.0f);
        if (c.dark) {
            c.captionRef = RGB(19, 22, 29);
            c.captionTextRef = RGB(242, 245, 250);
            c.sidebarTop = BlendColor(D2DColor(20, 24, 33, 1.0f), sysAcc, 0.032f);
            c.sidebarBottom = BlendColor(D2DColor(17, 20, 27, 1.0f), sysAcc, 0.018f);
            c.sidebarSep = D2DColor(255, 255, 255, 0.068f);
            c.bodyBg = D2DColor(15, 18, 24, 1.0f);
            c.cardBg = D2DColor(24, 28, 37, 1.0f);
            c.cardBorder = D2DColor(255, 255, 255, 0.060f);
            c.rowSep = D2DColor(255, 255, 255, 0.055f);
            c.rowHover = D2DColor(255, 255, 255, 0.036f);
            c.controlBg = D2DColor(255, 255, 255, 0.065f);
            c.controlHover = D2DColor(255, 255, 255, 0.110f);
            c.controlPress = D2DColor(255, 255, 255, 0.155f);
            c.controlBorder = D2DColor(255, 255, 255, 0.085f);
            c.segTrack = D2DColor(14, 17, 23, 0.85f);
            c.segActive = D2DColor(42, 48, 62, 1.0f);
            c.segActiveBorder = D2DColor(255, 255, 255, 0.11f);
            c.dropdownBg = D2DColor(29, 34, 45, 1.0f);
            c.dropdownBorder = D2DColor(255, 255, 255, 0.12f);
            c.editBgRef = RGB(29, 34, 45);
            c.editTextRef = RGB(245, 247, 251);
        } else {
            c.captionRef = RGB(238, 241, 247);
            c.captionTextRef = RGB(20, 23, 32);
            c.sidebarTop = BlendColor(D2DColor(237, 241, 248, 1.0f), sysAcc, 0.024f);
            c.sidebarBottom = BlendColor(D2DColor(231, 236, 244, 1.0f), sysAcc, 0.012f);
            c.sidebarSep = D2DColor(15, 23, 42, 0.085f);
            c.bodyBg = D2DColor(245, 247, 251, 1.0f);
            c.cardBg = D2DColor(255, 255, 255, 1.0f);
            c.cardBorder = D2DColor(15, 23, 42, 0.075f);
            c.rowSep = D2DColor(15, 23, 42, 0.065f);
            c.rowHover = D2DColor(15, 23, 42, 0.032f);
            c.controlBg = D2DColor(15, 23, 42, 0.048f);
            c.controlHover = D2DColor(15, 23, 42, 0.085f);
            c.controlPress = D2DColor(15, 23, 42, 0.130f);
            c.controlBorder = D2DColor(15, 23, 42, 0.095f);
            c.segTrack = D2DColor(15, 23, 42, 0.055f);
            c.segActive = D2DColor(255, 255, 255, 1.0f);
            c.segActiveBorder = D2DColor(15, 23, 42, 0.10f);
            c.dropdownBg = D2DColor(255, 255, 255, 1.0f);
            c.dropdownBorder = D2DColor(15, 23, 42, 0.13f);
            c.editBgRef = RGB(255, 255, 255);
            c.editTextRef = RGB(20, 23, 32);
        }
        return c;
    }

    void ApplyWindowDwmTheme() {
        if (!hwnd_) return;
        const auto c = ResolveColors();
        const BOOL dark = c.dark ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        const DWORD roundPref = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &roundPref, sizeof(roundPref));
        DwmSetWindowAttribute(hwnd_, DWMWA_CAPTION_COLOR, &c.captionRef, sizeof(c.captionRef));
        DwmSetWindowAttribute(hwnd_, DWMWA_TEXT_COLOR, &c.captionTextRef, sizeof(c.captionTextRef));
        const COLORREF accRef = ResolveAccent(config_.appearance.accent, c.dark, config_.appearance.customAccentRgb);
        tooltip_.Configure(config_.themeStyle, c.dark, c.highContrast, accRef,
                           config_.appearance.fontFamily, config_.appearance.animate, config_.appearance.textScale);
    }

    bool Commit(UserConfig next, std::wstring statusMsg = {}, bool isError = false) {
        NormalizePopupBlockOrder(next.popup.blockOrder);
        EnsureFiveQuickSlots(next);
        const bool langChanged = (config_.language != next.language);
        if (langChanged) {
            SetLanguage(next.language);
        }
        applying_ = true;
        const bool ok = !apply_ || apply_(next);
        applying_ = false;
        if (!ok) {
            if (langChanged) SetLanguage(config_.language);
            SetStatusMessage(Tr("settings.status.save_failed"), true);
            return false;
        }
        const bool themeChanged = (ResolveDarkMode(config_.appearance.theme) != ResolveDarkMode(next.appearance.theme)) ||
                                  (config_.appearance.accent != next.appearance.accent) ||
                                  (config_.appearance.customAccentRgb != next.appearance.customAccentRgb) ||
                                  (config_.appearance.fontFamily != next.appearance.fontFamily) ||
                                  (config_.appearance.textScale != next.appearance.textScale);
        config_ = std::move(next);
        statusText_ = std::move(statusMsg);
        statusIsError_ = isError;
        if (langChanged && hwnd_) {
            SetWindowTextW(hwnd_, Tr("settings.window_title").c_str());
            RebuildDeviceList();
        }
        canvas_.SetFontFamily(config_.appearance.fontFamily);
        if (themeChanged) {
            ApplyWindowDwmTheme();
            if (inlineEdit_) UpdateInlineEditTheme();
        }
        RebuildAll();
        Render();
        return true;
    }

    void SyncLegacyCustomButtonsFromQuickSlots(UserConfig& next) {
        next.customButtons.clear();
        for (const auto& s : next.quickSlots) {
            if (!s.enabled) continue;
            if (s.type == QuickActionType::WinSound || s.type == QuickActionType::WinBluetooth ||
                s.type == QuickActionType::WinDisplay || s.type == QuickActionType::WinNetwork ||
                s.type == QuickActionType::WinPower || s.type == QuickActionType::WinCamera) {
                next.customButtons.push_back({QuickSlotDisplayLabel(s), QuickActionSystemTarget(s.type)});
                if (next.customButtons.size() >= 2) break;
            }
        }
    }

    // ---- Declarative Page Builders (all 6 tabs + search) -------------------

    void BuildPageRows(int page, std::vector<SettingsGroup>& out) {
        auto addGroup = [&](const std::wstring& title) -> SettingsGroup& {
            out.push_back(SettingsGroup{title, -1, {}, {}, {}});
            return out.back();
        };

        auto makeToggle = [&](int pg, const wchar_t* key, std::wstring title, std::wstring sub,
                              std::wstring kw, bool val, std::function<void(bool)> fn,
                              bool enabled = true) {
            SettingsRow r;
            r.key = key;
            r.page = pg;
            r.kind = RowKind::Toggle;
            r.title = std::move(title);
            r.subtitle = std::move(sub);
            r.keywords = std::move(kw);
            r.enabled = enabled;
            r.toggleValue = val;
            r.onToggle = std::move(fn);
            return r;
        };

        auto makeSegmented = [&](int pg, const wchar_t* key, std::wstring title, std::wstring sub,
                                 std::wstring kw, std::vector<std::wstring> opts, int sel,
                                 std::function<void(int)> fn, bool enabled = true) {
            SettingsRow r;
            r.key = key;
            r.page = pg;
            r.kind = RowKind::Segmented;
            r.title = std::move(title);
            r.subtitle = std::move(sub);
            r.keywords = std::move(kw);
            r.enabled = enabled;
            r.options = std::move(opts);
            r.selectedIndex = sel;
            r.onSelect = std::move(fn);
            return r;
        };

        auto makeDropdown = [&](int pg, const wchar_t* key, std::wstring title, std::wstring sub,
                                std::wstring kw, std::vector<std::wstring> opts, int sel,
                                std::function<void(int)> fn, bool enabled = true) {
            SettingsRow r;
            r.key = key;
            r.page = pg;
            r.kind = RowKind::Dropdown;
            r.title = std::move(title);
            r.subtitle = std::move(sub);
            r.keywords = std::move(kw);
            r.enabled = enabled;
            r.options = std::move(opts);
            r.selectedIndex = sel;
            r.onSelect = std::move(fn);
            return r;
        };

        auto makeSlider = [&](int pg, const wchar_t* key, std::wstring title, std::wstring sub,
                              std::wstring kw, int minV, int maxV, int val, std::wstring unit,
                              std::function<void(int)> previewFn, std::function<void(int)> commitFn,
                              bool enabled = true, bool showReset = false, std::wstring resetLbl = {},
                              std::function<void()> resetFn = {}) {
            SettingsRow r;
            r.key = key;
            r.page = pg;
            r.kind = RowKind::Slider;
            r.title = std::move(title);
            r.subtitle = std::move(sub);
            r.keywords = std::move(kw);
            r.enabled = enabled;
            r.sliderMin = minV;
            r.sliderMax = maxV;
            r.sliderValue = std::clamp(val, minV, maxV);
            r.sliderUnit = std::move(unit);
            r.sliderShowReset = showReset;
            r.sliderResetLabel = resetLbl.empty() ? Tr("common.auto") : std::move(resetLbl);
            r.onSliderPreview = std::move(previewFn);
            r.onSliderCommit = std::move(commitFn);
            r.onSliderReset = std::move(resetFn);
            return r;
        };

        if (page == 0) {
            // Live Preview Scene
            auto& prevG = addGroup(L"");
            SettingsRow prev;
            prev.key = L"appearance.preview";
            prev.page = 0;
            prev.kind = RowKind::PreviewScene;
            prev.title = Tr("settings.app.preview_title");
            prev.keywords = Tr("settings.app.preview_kw");
            prevG.rows.push_back(std::move(prev));

            auto& styleG = addGroup(Tr("settings.app.style_group"));
            const int styleIdx = (config_.themeStyle == ThemeStyle::CleanSolid || config_.appearance.backdrop == BackdropType::Solid) ? 3
                : (config_.themeStyle == ThemeStyle::Win11Hybrid ? 2
                : (config_.themeStyle == ThemeStyle::LiquidGlass ? 1 : 0));
            styleG.rows.push_back(makeDropdown(
                0, L"appearance.style", Tr("settings.app.style"),
                Tr("settings.app.style_sub"),
                Tr("settings.app.style_kw"),
                {Tr("settings.app.style_quiet"), Tr("settings.app.style_liquid"),
                 Tr("settings.app.style_win11"), Tr("settings.app.style_solid")},
                styleIdx, [this](int idx) {
                    UserConfig next = config_;
                    if (idx == 1) { next.themeStyle = ThemeStyle::LiquidGlass; next.appearance.backdrop = BackdropType::Acrylic; }
                    else if (idx == 2) { next.themeStyle = ThemeStyle::Win11Hybrid; next.appearance.backdrop = BackdropType::Acrylic; }
                    else if (idx == 3) { next.themeStyle = ThemeStyle::CleanSolid; next.appearance.backdrop = BackdropType::Solid; }
                    else { next.themeStyle = ThemeStyle::LiquidGlassLite; next.appearance.backdrop = BackdropType::Acrylic; }
                    Commit(std::move(next));
                }));

            styleG.rows.push_back(makeSegmented(
                0, L"appearance.theme", Tr("settings.app.theme"), L"",
                Tr("settings.app.theme_kw"),
                {Tr("common.auto"), Tr("settings.app.theme_dark"), Tr("settings.app.theme_light")},
                static_cast<int>(config_.appearance.theme), [this](int idx) {
                    UserConfig next = config_;
                    next.appearance.theme = static_cast<ThemeMode>(std::clamp(idx, 0, 2));
                    Commit(std::move(next));
                }));

            {
                SettingsRow sw;
                sw.key = L"appearance.accent";
                sw.page = 0;
                sw.kind = RowKind::AccentSwatches;
                sw.title = Tr("settings.app.accent");
                sw.subtitle = Tr("settings.app.accent_sub");
                sw.keywords = Tr("settings.app.accent_kw");
                styleG.rows.push_back(std::move(sw));
            }

            styleG.rows.push_back(makeDropdown(
                0, L"appearance.font", Tr("settings.app.font"), L"",
                Tr("settings.app.font_kw"),
                {Tr("settings.app.font_default"), L"Inter", L"Golos Text", L"Onest", L"IBM Plex Sans"},
                FontFamilyToDropdownIndex(config_.appearance.fontFamily), [this](int idx) {
                    UserConfig next = config_;
                    next.appearance.fontFamily = DropdownIndexToFontFamily(idx);
                    Commit(std::move(next));
                }));

            styleG.rows.push_back(makeSegmented(
                0, L"appearance.textScale", Tr("settings.app.text_scale"), L"",
                Tr("settings.app.text_scale_kw"),
                {L"92%", L"100%", L"110%"},
                static_cast<int>(config_.appearance.textScale), [this](int idx) {
                    UserConfig next = config_;
                    next.appearance.textScale = static_cast<UiTextScale>(std::clamp(idx, 0, 2));
                    Commit(std::move(next));
                }));

            auto& alphaG = addGroup(Tr("settings.app.alpha_group"));
            const bool isSolid = (config_.themeStyle == ThemeStyle::CleanSolid || config_.appearance.backdrop == BackdropType::Solid);
            const int effPanelTint = static_cast<int>(std::lround(
                BackdropTint(config_.themeStyle, IsDark(), config_.appearance.backdrop, config_.appearance.tintPercent) * 100.0f));
            alphaG.rows.push_back(makeSlider(
                0, L"appearance.panelTint", Tr("settings.app.panel_tint"),
                isSolid ? Tr("settings.app.panel_tint_solid") : L"",
                Tr("settings.app.panel_tint_kw"),
                0, 100, effPanelTint, L"%",
                [this](int v) {
                    config_.appearance.tintPercent = v;
                    if (previewTint_) previewTint_(v);
                },
                [this](int v) {
                    UserConfig next = config_;
                    next.appearance.tintPercent = v;
                    Commit(std::move(next));
                },
                !isSolid,
                !isSolid && config_.appearance.tintPercent >= 0,
                Tr("common.auto"),
                [this]() {
                    UserConfig next = config_;
                    next.appearance.tintPercent = -1;
                    Commit(std::move(next));
                }));

            const int capStyleIdx = config_.appearance.capsuleStyle == CapsuleStyle::Transparent ? 1
                : config_.appearance.capsuleStyle == CapsuleStyle::Acrylic ? 2 : 0;
            alphaG.rows.push_back(makeSegmented(
                0, L"appearance.capsuleStyle", Tr("settings.app.capsule_style"), L"",
                Tr("settings.app.capsule_style_kw"),
                {Tr("settings.app.capsule_style_matte"), Tr("settings.app.capsule_style_transparent"), Tr("settings.app.capsule_style_glass")},
                capStyleIdx, [this](int idx) {
                    UserConfig next = config_;
                    next.appearance.capsuleStyle = idx == 1 ? CapsuleStyle::Transparent
                        : idx == 2 ? CapsuleStyle::Acrylic : CapsuleStyle::Glass;
                    Commit(std::move(next));
                }));

            const bool capTransparent = (config_.appearance.capsuleStyle == CapsuleStyle::Transparent);
            const int effCapTint = config_.appearance.capsuleTintPercent >= 0
                ? config_.appearance.capsuleTintPercent
                : effPanelTint;
            alphaG.rows.push_back(makeSlider(
                0, L"appearance.capsuleTint", Tr("settings.app.capsule_tint"),
                capTransparent ? Tr("settings.app.capsule_tint_unused") : L"",
                Tr("settings.app.capsule_tint_kw"),
                0, 100, effCapTint, L"%",
                [this](int v) {
                    config_.appearance.capsuleTintPercent = v;
                    if (previewCapsuleTint_) previewCapsuleTint_(v);
                },
                [this](int v) {
                    UserConfig next = config_;
                    next.appearance.capsuleTintPercent = v;
                    Commit(std::move(next));
                },
                !capTransparent,
                !capTransparent && config_.appearance.capsuleTintPercent >= 0,
                Tr("settings.app.capsule_tint_same"),
                [this]() {
                    UserConfig next = config_;
                    next.appearance.capsuleTintPercent = -1;
                    Commit(std::move(next));
                }));

            auto& animG = addGroup(Tr("settings.app.anim_group"));
            animG.rows.push_back(makeToggle(
                0, L"appearance.animate", Tr("settings.app.animate"),
                Tr("settings.app.animate_sub"),
                Tr("settings.app.animate_kw"),
                config_.appearance.animate, [this](bool v) {
                    UserConfig next = config_;
                    next.appearance.animate = v;
                    Commit(std::move(next));
                }));
            animG.rows.push_back(makeToggle(
                0, L"appearance.animateNumbers", Tr("settings.app.animate_nums"),
                Tr("settings.app.animate_nums_sub"),
                Tr("settings.app.animate_nums_kw"),
                config_.appearance.animateNumbers, [this](bool v) {
                    UserConfig next = config_;
                    next.appearance.animateNumbers = v;
                    Commit(std::move(next));
                }, config_.appearance.animate));
            animG.rows.push_back(makeToggle(
                0, L"appearance.musicEqualizer", Tr("settings.app.equalizer"),
                Tr("settings.app.equalizer_sub"),
                Tr("settings.app.equalizer_kw"),
                config_.appearance.musicEqualizer, [this](bool v) {
                    UserConfig next = config_;
                    next.appearance.musicEqualizer = v;
                    Commit(std::move(next));
                }, config_.appearance.animate));
        } else if (page == 1) {
            auto& layoutG = addGroup(Tr("settings.cap.layout_group"));
            layoutG.rows.push_back(makeDropdown(
                1, L"capsule.placement", Tr("settings.cap.placement"), L"",
                Tr("settings.cap.placement_kw"),
                {Tr("settings.cap.place_right"), Tr("settings.cap.place_left"), Tr("settings.cap.place_auto")},
                static_cast<int>(config_.placement), [this](int idx) {
                    UserConfig next = config_;
                    next.placement = static_cast<PlacementMode>(std::clamp(idx, 0, 2));
                    Commit(std::move(next));
                }));

            layoutG.rows.push_back(makeSegmented(
                1, L"capsule.monitors", Tr("settings.cap.monitors"),
                Tr("settings.cap.monitors_sub"),
                Tr("settings.cap.monitors_kw"),
                {Tr("settings.cap.mon_primary"), Tr("settings.cap.mon_all")},
                config_.capsule.monitorsMode == CapsuleMonitorsMode::AllMonitors ? 1 : 0, [this](int idx) {
                    UserConfig next = config_;
                    next.capsule.monitorsMode = (idx == 1)
                        ? CapsuleMonitorsMode::AllMonitors
                        : CapsuleMonitorsMode::PrimaryOnly;
                    Commit(std::move(next));
                }));

            layoutG.rows.push_back(makeSegmented(
                1, L"capsule.singleRow", Tr("settings.cap.rows"), L"",
                Tr("settings.cap.rows_kw"),
                {Tr("settings.cap.rows_two"), Tr("settings.cap.rows_one")},
                config_.capsule.singleRow ? 1 : 0, [this](int idx) {
                    UserConfig next = config_;
                    next.capsule.singleRow = (idx == 1);
                    Commit(std::move(next));
                }));

            const int iconIdx = config_.capsule.iconPack == CapsuleIconPack::Phosphor ? 0
                : config_.capsule.iconPack == CapsuleIconPack::Lucide ? 1 : 2;
            layoutG.rows.push_back(makeSegmented(
                1, L"capsule.iconPack", Tr("settings.cap.icons"),
                Tr("settings.cap.icons_sub"),
                Tr("settings.cap.icons_kw"),
                {L"Phosphor", L"Lucide", L"Fluent"},
                iconIdx, [this](int idx) {
                    UserConfig next = config_;
                    next.capsule.iconPack = idx == 0 ? CapsuleIconPack::Phosphor
                        : idx == 1 ? CapsuleIconPack::Lucide : CapsuleIconPack::Fluent;
                    Commit(std::move(next));
                }));

            const int capFontIdx = config_.capsule.customFont ? (FontFamilyToDropdownIndex(config_.capsule.fontFamily) + 1) : 0;
            layoutG.rows.push_back(makeDropdown(
                1, L"capsule.font", Tr("settings.cap.font"), L"",
                Tr("settings.cap.font_kw"),
                {Tr("settings.cap.font_same"), L"Segoe UI Variable", L"Inter", L"Golos Text", L"Onest", L"IBM Plex Sans"},
                capFontIdx, [this](int idx) {
                    UserConfig next = config_;
                    if (idx <= 0) {
                        next.capsule.customFont = false;
                    } else {
                        next.capsule.customFont = true;
                        next.capsule.fontFamily = DropdownIndexToFontFamily(idx - 1);
                    }
                    Commit(std::move(next));
                }));

            layoutG.rows.push_back(makeSegmented(
                1, L"capsule.textScale", Tr("settings.cap.text_scale"), L"",
                Tr("settings.cap.text_scale_kw"),
                {L"90%", L"100%", L"112%"},
                static_cast<int>(config_.capsule.textScale), [this](int idx) {
                    UserConfig next = config_;
                    next.capsule.textScale = static_cast<UiTextScale>(std::clamp(idx, 0, 2));
                    Commit(std::move(next));
                }));

            auto& btnG = addGroup(Tr("settings.cap.buttons_group"));
            const int micIdx = config_.capsule.micToggleButton ? 0 : (config_.capsule.mic ? 1 : 2);
            btnG.rows.push_back(makeSegmented(
                1, L"capsule.mic", Tr("settings.cap.mic"), L"",
                Tr("settings.cap.mic_kw"),
                {Tr("settings.cap.mic_btn"), Tr("settings.cap.mic_if_muted"), Tr("common.hide")},
                micIdx, [this](int idx) {
                    UserConfig next = config_;
                    next.capsule.micToggleButton = (idx == 0);
                    next.capsule.mic = (idx != 2);
                    Commit(std::move(next));
                }));

            btnG.rows.push_back(makeSegmented(
                1, L"capsule.camera", Tr("settings.cap.camera"),
                Tr("settings.cap.camera_sub"),
                Tr("settings.cap.camera_kw"),
                {Tr("settings.cap.cam_active"), Tr("settings.cap.cam_always"), Tr("common.hide")},
                static_cast<int>(config_.capsule.cameraMode), [this](int idx) {
                    UserConfig next = config_;
                    next.capsule.cameraMode = static_cast<CapsuleCameraMode>(std::clamp(idx, 0, 2));
                    next.capsule.cameraToggleButton = (next.capsule.cameraMode != CapsuleCameraMode::Hidden);
                    Commit(std::move(next));
                }));

            for (int i = 0; i < 2; ++i) {
                const auto& slot = config_.capsule.quickActions[static_cast<size_t>(i)];
                SettingsRow sr;
                sr.key = L"capsule.slot." + std::to_wstring(i);
                sr.page = 1;
                sr.kind = RowKind::CapsuleSlot;
                sr.slotIndex = i;
                sr.title = Tr(i == 0 ? "settings.cap.slot1" : "settings.cap.slot2");
                sr.keywords = Tr("settings.cap.slot_kw") + L" " + slot.label + L" " + slot.command;
                btnG.rows.push_back(std::move(sr));
            }

            auto& sensG = addGroup(Tr("settings.cap.sensors_group"));
            sensG.rows.push_back(makeToggle(
                1, L"capsule.cpu", Tr("settings.cap.cpu"), L"",
                Tr("settings.cap.cpu_kw"), config_.capsule.cpu, [this](bool v) {
                    UserConfig next = config_; next.capsule.cpu = v; Commit(std::move(next));
                }));
            sensG.rows.push_back(makeToggle(
                1, L"capsule.ram", Tr("settings.cap.ram"), L"",
                Tr("settings.cap.ram_kw"), config_.capsule.ram, [this](bool v) {
                    UserConfig next = config_; next.capsule.ram = v; Commit(std::move(next));
                }));
            sensG.rows.push_back(makeToggle(
                1, L"capsule.vram", Tr("settings.cap.vram"), L"",
                Tr("settings.cap.vram_kw"), config_.capsule.vram, [this](bool v) {
                    UserConfig next = config_; next.capsule.vram = v; Commit(std::move(next));
                }));
            sensG.rows.push_back(makeToggle(
                1, L"capsule.gpuTemp", Tr("settings.cap.gpu_temp"), L"",
                Tr("settings.cap.gpu_temp_kw"), config_.capsule.gpuTemp, [this](bool v) {
                    UserConfig next = config_; next.capsule.gpuTemp = v; Commit(std::move(next));
                }));
            sensG.rows.push_back(makeToggle(
                1, L"capsule.cpuTemp", Tr("settings.cap.cpu_temp"),
                Tr("settings.cap.cpu_temp_sub"),
                Tr("settings.cap.cpu_temp_kw"), config_.capsule.cpuTemp, [this](bool v) {
                    UserConfig next = config_; next.capsule.cpuTemp = v; Commit(std::move(next));
                }));

            auto& ctrlG = addGroup(Tr("settings.cap.player_group"));
            ctrlG.rows.push_back(makeToggle(
                1, L"capsule.player", Tr("settings.cap.player"),
                Tr("settings.cap.player_sub"),
                Tr("settings.cap.player_kw"),
                config_.capsule.player, [this](bool v) {
                    UserConfig next = config_; next.capsule.player = v; Commit(std::move(next));
                }));
            ctrlG.rows.push_back(makeToggle(
                1, L"capsule.wheelVolume", Tr("settings.cap.wheel"),
                Tr("settings.cap.wheel_sub"),
                Tr("settings.cap.wheel_kw"),
                config_.capsule.wheelVolume, [this](bool v) {
                    UserConfig next = config_; next.capsule.wheelVolume = v; Commit(std::move(next));
                }));
        } else if (page == 2) {
            auto& sizeG = addGroup(Tr("settings.pop.size_group"));
            sizeG.rows.push_back(makeSegmented(
                2, L"popup.density", Tr("settings.pop.density"), L"",
                Tr("settings.pop.density_kw"),
                {Tr("settings.pop.dens_compact"), Tr("settings.pop.dens_normal"), Tr("settings.pop.dens_rich")},
                std::clamp(config_.popup.density, 0, 2), [this](int idx) {
                    UserConfig next = config_;
                    next.popup.density = std::clamp(idx, 0, 2);
                    Commit(std::move(next));
                }));

            sizeG.rows.push_back(makeSlider(
                2, L"popup.width", Tr("settings.pop.width"), L"",
                Tr("settings.pop.width_kw"),
                330, 420, config_.popup.widthDip, L" px",
                [this](int v) {
                    config_.popup.widthDip = v;
                    if (previewWidth_) previewWidth_(v);
                },
                [this](int v) {
                    UserConfig next = config_;
                    next.popup.widthDip = v;
                    Commit(std::move(next));
                }));

            sizeG.rows.push_back(makeSegmented(
                2, L"popup.footerMode", Tr("settings.pop.footer"),
                Tr("settings.pop.footer_sub"),
                Tr("settings.pop.footer_kw"),
                {Tr("settings.pop.footer_compact"), Tr("settings.pop.footer_expanded")},
                config_.popup.headerMode == PopupHeaderMode::Expanded ? 1 : 0, [this](int idx) {
                    UserConfig next = config_;
                    next.popup.headerMode = idx == 1 ? PopupHeaderMode::Expanded : PopupHeaderMode::Compact;
                    Commit(std::move(next));
                }));

            sizeG.rows.push_back(makeSegmented(
                2, L"popup.systemView", Tr("settings.pop.sys_view"),
                Tr("settings.pop.sys_view_sub"),
                Tr("settings.pop.sys_view_kw"),
                {Tr("settings.pop.sys_normal"), Tr("settings.pop.sys_compact")},
                config_.popup.compactSystem ? 1 : 0, [this](int idx) {
                    UserConfig next = config_;
                    next.popup.compactSystem = (idx == 1);
                    Commit(std::move(next));
                }));

            const int pmIdx = config_.popup.powerModeButton < 0 ? 0 : (config_.popup.powerModeButton == 0 ? 1 : 2);
            sizeG.rows.push_back(makeSegmented(
                2, L"popup.powerMode", Tr("settings.pop.power_mode"),
                Tr("settings.pop.power_mode_sub"),
                Tr("settings.pop.power_mode_kw"),
                {Tr("common.auto"), Tr("common.off_short"), Tr("common.on")},
                pmIdx, [this](int idx) {
                    UserConfig next = config_;
                    next.popup.powerModeButton = (idx == 0) ? -1 : (idx == 1 ? 0 : 1);
                    Commit(std::move(next));
                }));

            sizeG.rows.push_back(makeToggle(
                2, L"popup.cameraBtn", Tr("settings.pop.camera_btn"), L"",
                Tr("settings.pop.camera_btn_kw"), config_.popup.cameraButton, [this](bool v) {
                    UserConfig next = config_; next.popup.cameraButton = v; Commit(std::move(next));
                }));

            if (brightnessSupported_) {
                sizeG.rows.push_back(makeToggle(
                    2, L"popup.brightness", Tr("settings.pop.brightness"), L"",
                    Tr("settings.pop.brightness_kw"), config_.popup.brightnessSlider, [this](bool v) {
                        UserConfig next = config_; next.popup.brightnessSlider = v; Commit(std::move(next));
                    }));
            }

            // Unified Blocks & Order list
            auto& orderG = addGroup(Tr("settings.pop.order_group"));
            auto order = config_.popup.blockOrder;
            NormalizePopupBlockOrder(order);
            for (size_t i = 0; i < order.size(); ++i) {
                const PopupBlockId bid = order[i];
                bool visible = true;
                switch (bid) {
                case PopupBlockId::Audio:    visible = config_.popup.audio; break;
                case PopupBlockId::Media:    visible = config_.popup.media; break;
                case PopupBlockId::Devices:  visible = config_.batteriesEnabled && config_.batteriesShowInPopup; break;
                case PopupBlockId::AiQuotas: visible = config_.aiQuotasEnabled && config_.aiQuotasShowInPopup; break;
                case PopupBlockId::Sensors:  visible = config_.popup.sensors; break;
                }
                SettingsRow br;
                br.key = L"popup.block." + std::to_wstring(static_cast<int>(bid));
                br.page = 2;
                br.kind = RowKind::BlockOrder;
                br.title = PopupBlockLabel(bid);
                br.keywords = Tr("settings.pop.order_kw") + L" " + br.title;
                br.hasLeadingIcon = true;
                br.leadingIcon = PopupBlockIcon(bid);
                br.toggleValue = visible;
                br.canMoveUp = (i > 0);
                br.canMoveDown = (i + 1 < order.size());
                br.onToggle = [this, bid](bool v) {
                    UserConfig next = config_;
                    switch (bid) {
                    case PopupBlockId::Audio:    next.popup.audio = v; break;
                    case PopupBlockId::Media:    next.popup.media = v; break;
                    case PopupBlockId::Devices:  next.batteriesShowInPopup = v; if (v) next.batteriesEnabled = true; break;
                    case PopupBlockId::AiQuotas:
                        next.aiQuotasShowInPopup = v;
                        if (v) { next.aiQuotasEnabled = true; next.aiQuotasManualOptIn = true; }
                        break;
                    case PopupBlockId::Sensors:  next.popup.sensors = v; break;
                    }
                    Commit(std::move(next));
                };
                br.onMoveUp = [this, i]() { MovePopupBlock(static_cast<int>(i), -1); };
                br.onMoveDown = [this, i]() { MovePopupBlock(static_cast<int>(i), +1); };
                orderG.rows.push_back(std::move(br));
            }

            // Quick Action Slots (all 5 slots!)
            auto& qaG = addGroup(Tr("settings.pop.qa_group"));
            qaG.rows.push_back(makeToggle(
                2, L"popup.quickActions", Tr("settings.pop.qa_show"),
                Tr("settings.pop.qa_show_sub"),
                Tr("settings.pop.qa_show_kw"),
                config_.popup.quickActions, [this](bool v) {
                    UserConfig next = config_; next.popup.quickActions = v; Commit(std::move(next));
                }));
            if (config_.popup.quickActions) {
                for (int i = 0; i < 5; ++i) {
                    const auto& qslot = config_.quickSlots[static_cast<size_t>(i)];
                    const int cIdx = QuickActionChoiceIndex(qslot.type);
                    SettingsRow qr;
                    qr.key = L"popup.qslot." + std::to_wstring(i);
                    qr.page = 2;
                    qr.kind = RowKind::QuickSlot;
                    qr.slotIndex = i;
                    qr.title = TrFmt("settings.pop.slot_n", {{"num", std::to_wstring(i + 1)}});
                    if (qslot.type == QuickActionType::CustomApp && !qslot.label.empty()) {
                        qr.title += L" · " + qslot.label;
                    }
                    qr.keywords = Tr("settings.pop.slot_kw") + L" " +
                                  Tr(kQuickActionChoices[static_cast<size_t>(cIdx)].labelKey) + L" " + qslot.label;
                    qaG.rows.push_back(std::move(qr));
                }
            }
        } else if (page == 3) {
            auto& batG = addGroup(Tr("settings.dev.collect_group"));
            batG.rows.push_back(makeToggle(
                3, L"dev.enabled", Tr("settings.dev.enabled"),
                Tr("settings.dev.enabled_sub"),
                Tr("settings.dev.enabled_kw"),
                config_.batteriesEnabled, [this](bool v) {
                    UserConfig next = config_; next.batteriesEnabled = v; Commit(std::move(next));
                }));
            batG.rows.push_back(makeToggle(
                3, L"dev.inCapsule", Tr("settings.dev.in_capsule"), L"",
                Tr("settings.dev.in_capsule_kw"), config_.batteriesShowInCapsule, [this](bool v) {
                    UserConfig next = config_; next.batteriesShowInCapsule = v; Commit(std::move(next));
                }, config_.batteriesEnabled));
            batG.rows.push_back(makeToggle(
                3, L"dev.inPopup", Tr("settings.dev.in_popup"), L"",
                Tr("settings.dev.in_popup_kw"), config_.batteriesShowInPopup, [this](bool v) {
                    UserConfig next = config_; next.batteriesShowInPopup = v; Commit(std::move(next));
                }, config_.batteriesEnabled));
            batG.rows.push_back(makeSegmented(
                3, L"dev.capsuleMax", Tr("settings.dev.cap_max"), L"",
                Tr("settings.dev.cap_max_kw"),
                {L"0", L"1", L"2", L"3", L"4"},
                std::clamp(config_.capsule.batteryCount, 0, 4), [this](int idx) {
                    UserConfig next = config_; next.capsule.batteryCount = std::clamp(idx, 0, 4); Commit(std::move(next));
                }, config_.batteriesEnabled && config_.batteriesShowInCapsule));
            batG.rows.push_back(makeToggle(
                3, L"dev.lowOnly", Tr("settings.dev.low_only"),
                Tr("settings.dev.low_only_sub"),
                Tr("settings.dev.low_only_kw"), config_.capsule.lowBatteryOnly, [this](bool v) {
                    UserConfig next = config_; next.capsule.lowBatteryOnly = v; Commit(std::move(next));
                }, config_.batteriesEnabled && config_.batteriesShowInCapsule));
            batG.rows.push_back(makeToggle(
                3, L"dev.logitech", Tr("settings.dev.logitech"),
                Tr("settings.dev.logitech_sub"),
                Tr("settings.dev.logitech_kw"),
                config_.logitechHidppEnabled, [this](bool v) {
                    UserConfig next = config_; next.logitechHidppEnabled = v; Commit(std::move(next));
                }, config_.batteriesEnabled));
            batG.rows.push_back(makeToggle(
                3, L"dev.wireless", Tr("settings.dev.wireless"),
                Tr("settings.dev.wireless_sub"),
                Tr("settings.dev.wireless_kw"),
                config_.wirelessHidEnabled, [this](bool v) {
                    UserConfig next = config_; next.wirelessHidEnabled = v; Commit(std::move(next));
                }, config_.batteriesEnabled));
            batG.rows.push_back(makeToggle(
                3, L"dev.wirelessExp", Tr("settings.dev.wireless_exp"),
                Tr("settings.dev.wireless_exp_sub"),
                Tr("settings.dev.wireless_exp_kw"),
                config_.wirelessExperimentalEnabled, [this](bool v) {
                    UserConfig next = config_; next.wirelessExperimentalEnabled = v; Commit(std::move(next));
                }, config_.batteriesEnabled && config_.wirelessHidEnabled));
            batG.rows.push_back(makeToggle(
                3, L"dev.gamePause", Tr("settings.dev.game_pause"),
                Tr("settings.dev.game_pause_sub"),
                Tr("settings.dev.game_pause_kw"),
                config_.batteryPauseInFullscreen, [this](bool v) {
                    UserConfig next = config_; next.batteryPauseInFullscreen = v; Commit(std::move(next));
                }, config_.batteriesEnabled));
            batG.rows.push_back(makeToggle(
                3, L"dev.appleBle", Tr("settings.dev.apple_ble"),
                Tr("settings.dev.apple_ble_sub"),
                Tr("settings.dev.apple_ble_kw"),
                config_.appleBleEnabled, [this](bool v) {
                    UserConfig next = config_; next.appleBleEnabled = v; Commit(std::move(next));
                }, config_.batteriesEnabled));
            batG.rows.push_back(makeToggle(
                3, L"dev.twsRfcomm", Tr("settings.dev.tws_rfcomm"),
                Tr("settings.dev.tws_rfcomm_sub"),
                Tr("settings.dev.tws_rfcomm_kw"),
                config_.twsRfcommEnabled, [this](bool v) {
                    UserConfig next = config_; next.twsRfcommEnabled = v; Commit(std::move(next));
                }, config_.batteriesEnabled));

            auto& forecastG = addGroup(Tr("settings.dev.forecast_group"));
            forecastG.rows.push_back(makeSlider(
                3, L"dev.lowThreshold", Tr("settings.dev.low_threshold"), L"",
                Tr("settings.dev.low_threshold_kw"),
                5, 50, config_.batteryLowThreshold, L"%",
                [this](int v) { config_.batteryLowThreshold = v; },
                [this](int v) { UserConfig next = config_; next.batteryLowThreshold = v; Commit(std::move(next)); },
                config_.batteriesEnabled));
            forecastG.rows.push_back(makeSegmented(
                3, L"dev.poll", Tr("settings.dev.poll"), L"",
                Tr("settings.dev.poll_kw"),
                {Tr("settings.dev.poll_5m"), Tr("settings.dev.poll_3m"), Tr("settings.dev.poll_1m")},
                static_cast<int>(config_.batteryPollPreset), [this](int idx) {
                    UserConfig next = config_; next.batteryPollPreset = static_cast<BatteryPollPreset>(std::clamp(idx, 0, 2)); Commit(std::move(next));
                }, config_.batteriesEnabled));
            forecastG.rows.push_back(makeToggle(
                3, L"dev.forecast", Tr("settings.dev.forecast"),
                Tr("settings.dev.forecast_sub"),
                Tr("settings.dev.forecast_kw"),
                config_.batteryForecastEnabled, [this](bool v) {
                    UserConfig next = config_; next.batteryForecastEnabled = v; Commit(std::move(next));
                }, config_.batteriesEnabled));

            auto& listG = addGroup(Tr("settings.dev.list_group"));
            if (devices_.empty()) {
                SettingsRow empty;
                empty.key = L"dev.empty";
                empty.page = 3;
                empty.kind = RowKind::InfoNotice;
                empty.title = Tr("settings.dev.empty_title");
                empty.subtitle = Tr("settings.dev.empty_sub");
                listG.rows.push_back(std::move(empty));
            } else {
                for (size_t i = 0; i < devices_.size(); ++i) {
                    const auto& d = devices_[i];
                    const bool hidden = std::find(config_.hiddenBatteryIds.begin(), config_.hiddenBatteryIds.end(), d.id) != config_.hiddenBatteryIds.end();
                    SettingsRow dr;
                    dr.key = L"dev.item." + std::to_wstring(i);
                    dr.page = 3;
                    dr.kind = RowKind::DeviceItem;
                    dr.title = d.label;
                    if (d.percent < 0 && !d.note.empty()) {
                        dr.subtitle = d.note;
                    }
                    dr.keywords = Tr("settings.dev.row_kw") + L" " + d.label + L" " + d.rawName + L" " + d.note;
                    dr.hasLeadingIcon = true;
                    dr.leadingIcon = icons::IconForDeviceCategory(d.category);
                    dr.deviceHidden = hidden;
                    dr.deviceConnected = d.isConnected;
                    dr.devicePercent = d.percent;
                    dr.canMoveUp = (i > 0);
                    dr.canMoveDown = (i + 1 < devices_.size());
                    dr.onMoveUp = [this, i]() { MoveDevice(static_cast<int>(i), -1); };
                    dr.onMoveDown = [this, i]() { MoveDevice(static_cast<int>(i), +1); };
                    dr.onDeviceRename = [this, i]() { OpenDeviceRenameEdit(static_cast<int>(i)); };
                    dr.onDeviceToggleHide = [this, i]() { ToggleHideDevice(static_cast<int>(i)); };
                    if (!d.isConnected) {
                        dr.onDeviceDelete = [this, i]() { DeleteDevice(static_cast<int>(i)); };
                    }
                    listG.rows.push_back(std::move(dr));
                }
            }
            const bool showHwReport = diag::IsHwReportAllowed() &&
                                      static_cast<bool>(hwReportHooks_.onRequestCandidates);
            if (updateHooks_.onExportDiagnostics || showHwReport) {
                auto& diagG = addGroup(Tr("settings.dev.diag_group"));
                if (showHwReport) {
                    diagG.rows.push_back(makeToggle(
                        3, L"dev.hwReportAuto", Tr("settings.hw.auto_title"),
                        Tr("settings.hw.auto_sub"),
                        Tr("settings.hw.auto_kw"),
                        config_.hwReportAutoUnknown, [this](bool v) {
                            UserConfig next = config_; next.hwReportAutoUnknown = v; Commit(std::move(next));
                        }));
                }
                SettingsRow dr;
                dr.key = L"dev.diag";
                dr.page = 3;
                dr.kind = RowKind::ActionButtons;
                dr.title = Tr("settings.dev.diag_title");
                dr.subtitle = Tr("settings.dev.diag_sub");
                dr.keywords = Tr("settings.dev.diag_kw") + L" " + Tr("settings.hw.btn_kw");
                if (showHwReport) {
                    dr.buttons.push_back(
                        {L"dev.hw.report", Tr("settings.hw.open_btn"), icons::IconId::ArrowUp, true, false, true, L"",
                         [this]() { OpenHwReportModal(); }});
                }
                if (updateHooks_.onExportDiagnostics) {
                    dr.buttons.push_back(
                        {L"dev.diag.export", Tr("settings.dev.diag_btn"), icons::IconId::Search, true, false, true, L"",
                         [this]() { if (updateHooks_.onExportDiagnostics) updateHooks_.onExportDiagnostics(); }});
                }
                diagG.rows.push_back(std::move(dr));
            }
        } else if (page == 4) {
            auto providerEnabled = [&](const char* id) {
                for (const auto& p : config_.aiProviders) if (p.id == id) return p.enabled;
                return false;
            };
            auto setProviderEnabled = [&](const char* id, bool v) {
                UserConfig next = config_;
                for (auto& p : next.aiProviders) if (p.id == id) p.enabled = v;
                if (v) next.aiQuotasManualOptIn = true;  // explicit choice: show the block even without a CLI
                Commit(std::move(next));
            };

            auto& srcG = addGroup(Tr("settings.ai.sources_group"));
            srcG.rows.push_back(makeToggle(
                4, L"ai.enabled", Tr("settings.ai.enabled"),
                Tr("settings.ai.enabled_sub"),
                Tr("settings.ai.enabled_kw"),
                config_.aiQuotasEnabled, [this](bool v) {
                    UserConfig next = config_; next.aiQuotasEnabled = v;
                    if (v) next.aiQuotasManualOptIn = true;
                    Commit(std::move(next));
                }));
            srcG.rows.push_back(makeToggle(
                4, L"ai.inCapsule", Tr("settings.ai.in_capsule"), L"",
                Tr("settings.ai.in_capsule_kw"), config_.aiQuotasShowInCapsule, [this](bool v) {
                    UserConfig next = config_; next.aiQuotasShowInCapsule = v; Commit(std::move(next));
                }, config_.aiQuotasEnabled));
            srcG.rows.push_back(makeToggle(
                4, L"ai.inPopup", Tr("settings.ai.in_popup"), L"",
                Tr("settings.ai.in_popup_kw"), config_.aiQuotasShowInPopup, [this](bool v) {
                    UserConfig next = config_; next.aiQuotasShowInPopup = v;
                    if (v) next.aiQuotasManualOptIn = true;
                    Commit(std::move(next));
                }, config_.aiQuotasEnabled));

            auto findAiSnap = [&](const char* id) -> const AiProviderSnapshot* {
                for (const auto& p : aiQuotaState_.providers) {
                    if (p.providerId == id) return &p;
                }
                return nullptr;
            };
            auto describeAiProvider = [&](const char* id, bool enabled, bool installed) -> std::wstring {
                if (!config_.aiQuotasEnabled || !enabled) return Tr("common.off");
                const auto* snap = findAiSnap(id);
                if (!installed) {
                    return Tr(std::string(id) == "antigravity" ? "settings.ai.sub_agy_missing" : "settings.ai.sub_codex_missing");
                }
                if (!snap) return Tr("settings.ai.sub_waiting");
                if (snap->status == AiQuotaStatus::Ok && !snap->stale) return Tr("settings.ai.sub_connected");
                if (snap->status == AiQuotaStatus::AuthRequired) {
                    return Tr(std::string(id) == "antigravity" ? "settings.ai.sub_agy_auth" : "settings.ai.sub_codex_auth");
                }
                if (snap->status == AiQuotaStatus::RateLimited) return Tr("settings.ai.sub_rate_limited");
                if (snap->stale || snap->status == AiQuotaStatus::Stale) return Tr("settings.ai.sub_stale");
                if (!snap->statusMessage.empty()) return snap->statusMessage;
                return Tr("settings.ai.sub_found");
            };
            const bool codexOn = providerEnabled("codex");
            const bool agyOn = providerEnabled("antigravity");
            const auto* codexSnap = findAiSnap("codex");
            const auto* agySnap = findAiSnap("antigravity");
            const std::wstring codexSub = describeAiProvider("codex", codexOn, codexCliInstalled_);
            const std::wstring agySub = describeAiProvider("antigravity", agyOn, agyCliInstalled_);
            {
                auto r = makeToggle(4, L"ai.codex", L"Codex", codexSub, Tr("settings.ai.codex_kw"),
                                    codexOn, [setProviderEnabled](bool v) { setProviderEnabled("codex", v); },
                                    config_.aiQuotasEnabled);
                r.aiProviderIcon = "codex";
                srcG.rows.push_back(std::move(r));
            }
            {
                auto r = makeToggle(4, L"ai.antigravity", L"Gemini · Antigravity", agySub, Tr("settings.ai.agy_kw"),
                                    agyOn, [setProviderEnabled](bool v) { setProviderEnabled("antigravity", v); },
                                    config_.aiQuotasEnabled);
                r.aiProviderIcon = "antigravity";
                srcG.rows.push_back(std::move(r));
            }
            if (config_.aiQuotasEnabled) {
                const bool codexNeedInstall = !codexCliInstalled_;
                const bool codexNeedLogin = codexSnap && codexSnap->status == AiQuotaStatus::AuthRequired;
                const bool agyNeedInstall = !agyCliInstalled_;
                const bool agyNeedLogin = agySnap && agySnap->status == AiQuotaStatus::AuthRequired;
                const std::wstring codexBtn = Tr(codexNeedInstall ? "settings.ai.btn_install_codex"
                    : (codexNeedLogin ? "settings.ai.btn_login_codex" : "settings.ai.btn_relogin_codex"));
                const std::wstring agyBtn = Tr(agyNeedInstall ? "settings.ai.btn_install_agy"
                    : (agyNeedLogin ? "settings.ai.btn_login_agy" : "settings.ai.btn_relogin_agy"));
                SettingsRow br;
                br.key = L"ai.setupButtons";
                br.page = 4;
                br.kind = RowKind::ActionButtons;
                br.keywords = Tr("settings.ai.btns_kw");
                br.buttons = {
                    {L"ai.setup.codex", codexBtn, codexNeedInstall ? icons::IconId::Download : icons::IconId::AppBrowser,
                     true, codexOn && (codexNeedInstall || codexNeedLogin), codexOn, L"",
                     [this]() { if (aiHooks_.onSetupProvider) aiHooks_.onSetupProvider("codex"); }},
                    {L"ai.setup.agy", agyBtn, agyNeedInstall ? icons::IconId::Download : icons::IconId::AppBrowser,
                     true, agyOn && (agyNeedInstall || agyNeedLogin), agyOn, L"",
                     [this]() { if (aiHooks_.onSetupProvider) aiHooks_.onSetupProvider("antigravity"); }}
                };
                srcG.rows.push_back(std::move(br));
            }
            const bool ocOn = providerEnabled("opencode");
            srcG.rows.push_back(makeToggle(
                4, L"ai.opencode", L"OpenCode", L"", Tr("settings.ai.opencode_kw"),
                ocOn, [setProviderEnabled](bool v) { setProviderEnabled("opencode", v); },
                config_.aiQuotasEnabled));

            // Conditional: OpenCode source only visible when OpenCode is enabled!
            if (ocOn) {
                int ocIdx = 0;
                for (const auto& p : config_.aiProviders) {
                    if (p.id == "opencode") {
                        ocIdx = p.source == "local-sqlite" ? 1 : 0;
                    }
                }
                srcG.rows.push_back(makeSegmented(
                    4, L"ai.opencodeSrc", Tr("settings.ai.opencode_src"), L"",
                    Tr("settings.ai.opencode_src_kw"),
                    {L"Go", Tr("settings.ai.opencode_local")}, ocIdx, [this](int idx) {
                        static constexpr const char* kSrc[] = {"go-api", "local-sqlite"};
                        UserConfig next = config_;
                        for (auto& p : next.aiProviders) {
                            if (p.id == "opencode") p.source = kSrc[std::clamp(idx, 0, 1)];
                        }
                        Commit(std::move(next));
                    }, config_.aiQuotasEnabled));
            }

            srcG.rows.push_back(makeSlider(
                4, L"ai.poll", Tr("settings.ai.poll"),
                Tr("settings.ai.poll_sub"),
                Tr("settings.ai.poll_kw"),
                1, 60, config_.aiQuotasPollMinutes, Tr("settings.ai.poll_suffix"),
                [this](int v) { config_.aiQuotasPollMinutes = v; },
                [this](int v) { UserConfig next = config_; next.aiQuotasPollMinutes = v; Commit(std::move(next)); },
                config_.aiQuotasEnabled));

            auto& capG = addGroup(Tr("settings.ai.capsule_group"));
            const bool capAiOn = config_.aiQuotasEnabled && config_.aiQuotasShowInCapsule;
            int qpIdx = 0;
            if (config_.capsuleQuotaProvider == "codex") qpIdx = 1;
            else if (config_.capsuleQuotaProvider == "antigravity") qpIdx = 2;
            else if (config_.capsuleQuotaProvider == "both") qpIdx = 3;
            else if (config_.capsuleQuotaProvider == "opencode") qpIdx = 4;
            capG.rows.push_back(makeDropdown(
                4, L"ai.capProvider", Tr("settings.ai.cap_provider"), L"",
                Tr("settings.ai.cap_provider_kw"),
                {Tr("settings.ai.cap_prov_auto"), L"Codex", L"Gemini", Tr("settings.ai.cap_prov_both"), L"OpenCode"},
                qpIdx, [this](int idx) {
                    static constexpr const char* kModes[] = {"", "codex", "antigravity", "both", "opencode"};
                    UserConfig next = config_;
                    next.capsuleQuotaProvider = kModes[std::clamp(idx, 0, 4)];
                    Commit(std::move(next));
                }, capAiOn));

            const int qwIdx = config_.capsuleQuotaWindowMode == CapsuleQuotaWindowMode::Weekly ? 1
                : config_.capsuleQuotaWindowMode == CapsuleQuotaWindowMode::Both ? 2 : 0;
            capG.rows.push_back(makeSegmented(
                4, L"ai.capWindow", Tr("settings.ai.cap_window"), L"",
                Tr("settings.ai.cap_window_kw"),
                {Tr("settings.ai.cap_win_5h"), Tr("settings.ai.cap_win_week"), Tr("settings.ai.cap_win_both")},
                qwIdx, [this](int idx) {
                    UserConfig next = config_;
                    next.capsuleQuotaWindowMode = idx == 1 ? CapsuleQuotaWindowMode::Weekly
                        : idx == 2 ? CapsuleQuotaWindowMode::Both : CapsuleQuotaWindowMode::Session5h;
                    next.capsuleQuotaWindow = idx == 1 ? AiWindowKind::Weekly : AiWindowKind::Session5h;
                    Commit(std::move(next));
                }, capAiOn));

            capG.rows.push_back(makeSegmented(
                4, L"ai.capIconStyle", Tr("settings.ai.cap_icons"), L"",
                Tr("settings.ai.cap_icons_kw"),
                {Tr("settings.ai.cap_icons_color"), Tr("settings.ai.cap_icons_pack")},
                static_cast<int>(config_.capsule.aiIconStyle), [this](int idx) {
                    UserConfig next = config_;
                    next.capsule.aiIconStyle = static_cast<CapsuleAiIconStyle>(std::clamp(idx, 0, 1));
                    Commit(std::move(next));
                }, capAiOn));

            capG.rows.push_back(makeDropdown(
                4, L"ai.capLayout", Tr("settings.ai.cap_layout"), L"",
                Tr("settings.ai.cap_layout_kw"),
                {Tr("settings.ai.cap_lay_auto"), Tr("settings.ai.cap_lay_right"), Tr("settings.ai.cap_lay_bottom")},
                static_cast<int>(config_.capsule.aiLayout), [this](int idx) {
                    UserConfig next = config_;
                    next.capsule.aiLayout = static_cast<CapsuleAiLayout>(std::clamp(idx, 0, 2));
                    Commit(std::move(next));
                }, capAiOn));
        } else if (page == 5) {
            auto& sysG = addGroup(Tr("settings.gen.system_group"));
            {
                const auto locales = AvailableLocales();
                const std::string autoCode = ResolveAutoLanguage(GetUserDefaultUILanguage());
                std::wstring autoName = (autoCode == "ru") ? L"\u0420\u0443\u0441\u0441\u043a\u0438\u0439" : L"English";
                for (const auto& loc : locales) {
                    if (loc.code == autoCode) { autoName = loc.nativeName; break; }
                }
                std::vector<std::wstring> langOpts;
                std::vector<std::string> langCodes;
                langOpts.reserve(locales.size() + 1);
                langCodes.reserve(locales.size() + 1);
                langOpts.push_back(TrFmt("settings.gen.language_auto", {{"lang", autoName}}));
                langCodes.push_back("auto");
                int langSel = 0;
                for (const auto& loc : locales) {
                    if (config_.language == loc.code) {
                        langSel = static_cast<int>(langCodes.size());
                    }
                    langOpts.push_back(loc.nativeName);
                    langCodes.push_back(loc.code);
                }
                sysG.rows.push_back(makeDropdown(
                    5, L"gen.language", Tr("settings.gen.language"),
                    Tr("settings.gen.language_sub"),
                    Tr("settings.gen.language_kw"),
                    std::move(langOpts), langSel,
                    [this, langCodes = std::move(langCodes)](int idx) {
                        if (idx < 0 || idx >= static_cast<int>(langCodes.size())) return;
                        UserConfig next = config_;
                        next.language = langCodes[static_cast<size_t>(idx)];
                        Commit(std::move(next));
                    }));
            }
            sysG.rows.push_back(makeToggle(
                5, L"gen.autostart", Tr("settings.gen.autostart"),
                Tr("settings.gen.autostart_sub"),
                Tr("settings.gen.autostart_kw"),
                config_.autoStart, [this](bool v) {
                    UserConfig next = config_; next.autoStart = v; Commit(std::move(next));
                }));
            sysG.rows.push_back(makeSegmented(
                5, L"gen.sensorPoll", Tr("settings.gen.sensor_poll"),
                Tr("settings.gen.sensor_poll_sub"),
                Tr("settings.gen.sensor_poll_kw"),
                {Tr("settings.gen.poll_3s"), Tr("settings.gen.poll_15s"), Tr("settings.gen.poll_1s")},
                static_cast<int>(config_.sensorPollPreset), [this](int idx) {
                    UserConfig next = config_;
                    next.sensorPollPreset = static_cast<SensorPollPreset>(std::clamp(idx, 0, 2));
                    Commit(std::move(next));
                }));

            auto& cpuTempG = addGroup(Tr("settings.gen.cpu_temp_group"));
            {
                const bool anyCpuSourceOn = config_.cpuTempExternalEnabled || config_.cpuTempAcpiEnabled;
                if (cpuTempReading_.IsValid()) {
                    SettingsRow st;
                    st.key = L"gen.cpuTempStatus";
                    st.page = 5;
                    st.kind = RowKind::InfoNotice;
                    st.statusDot = 1;
                    st.title = TrFmt("settings.gen.cpu_temp_status_active", {
                        {"source", FormatCpuTempSource(cpuTempReading_.source)},
                        {"temp", FormatTempC(cpuTempReading_.tempC)}
                    });
                    cpuTempG.rows.push_back(std::move(st));
                } else if (!anyCpuSourceOn) {
                    SettingsRow st;
                    st.key = L"gen.cpuTempStatus";
                    st.page = 5;
                    st.kind = RowKind::InfoNotice;
                    st.statusDot = 2;
                    st.title = Tr("settings.gen.cpu_temp_status_off");
                    cpuTempG.rows.push_back(std::move(st));
                } else {
                    SettingsRow st;
                    st.key = L"gen.cpuTempStatus";
                    st.page = 5;
                    st.kind = RowKind::ActionButtons;
                    st.statusDot = 2;
                    st.title = Tr("settings.gen.cpu_temp_status_missing");
                    st.subtitle = Tr("settings.gen.cpu_temp_missing_hint");
                    st.keywords = Tr("settings.gen.cpu_temp_missing_kw");
                    st.buttons = {
                        {L"cpu.link.coretemp", Tr("settings.gen.cpu_temp_link_coretemp"), icons::IconId::AppBrowser,
                         true, false, true, kCoreTempUrl,
                         [this]() { ShellExecuteW(hwnd_, L"open", kCoreTempUrl, nullptr, nullptr, SW_SHOWNORMAL); }},
                        {L"cpu.link.lhm", Tr("settings.gen.cpu_temp_link_lhm"), icons::IconId::AppCode,
                         true, false, true, kLibreHardwareMonitorUrl,
                         [this]() { ShellExecuteW(hwnd_, L"open", kLibreHardwareMonitorUrl, nullptr, nullptr, SW_SHOWNORMAL); }}
                    };
                    cpuTempG.rows.push_back(std::move(st));
                }
            }
            cpuTempG.rows.push_back(makeToggle(
                5, L"gen.cpuTempExternal", Tr("settings.gen.cpu_temp_ext"),
                Tr("settings.gen.cpu_temp_ext_sub"),
                Tr("settings.gen.cpu_temp_ext_kw"),
                config_.cpuTempExternalEnabled, [this](bool v) {
                    UserConfig next = config_; next.cpuTempExternalEnabled = v; Commit(std::move(next));
                }));
            cpuTempG.rows.push_back(makeToggle(
                5, L"gen.cpuTempAcpi", Tr("settings.gen.cpu_temp_acpi"),
                Tr("settings.gen.cpu_temp_acpi_sub"),
                Tr("settings.gen.cpu_temp_acpi_kw"),
                config_.cpuTempAcpiEnabled, [this](bool v) {
                    UserConfig next = config_; next.cpuTempAcpiEnabled = v; Commit(std::move(next));
                }));

            auto& notifG = addGroup(Tr("settings.gen.notif_group"));
            const bool notifOn = config_.notifications.enabled;
            notifG.rows.push_back(makeToggle(
                5, L"gen.notifEnabled", Tr("settings.gen.notif_enabled"),
                Tr("settings.gen.notif_enabled_sub"),
                Tr("settings.gen.notif_enabled_kw"),
                notifOn, [this](bool v) {
                    UserConfig next = config_;
                    next.notifications.enabled = v;
                    Commit(std::move(next));
                }));
            notifG.rows.push_back(makeToggle(
                5, L"gen.notifUpdates", Tr("settings.gen.notif_updates"),
                Tr("settings.gen.notif_updates_sub"),
                Tr("settings.gen.notif_updates_kw"),
                config_.notifications.updates, [this](bool v) {
                    UserConfig next = config_;
                    next.notifications.updates = v;
                    Commit(std::move(next));
                }, notifOn));
            notifG.rows.push_back(makeToggle(
                5, L"gen.notifLowBat", Tr("settings.gen.notif_low_bat"),
                Tr("settings.gen.notif_low_bat_sub"),
                Tr("settings.gen.notif_low_bat_kw"),
                config_.notifications.lowBattery, [this](bool v) {
                    UserConfig next = config_;
                    next.notifications.lowBattery = v;
                    Commit(std::move(next));
                }, notifOn));
            notifG.rows.push_back(makeToggle(
                5, L"gen.notifFullBat", Tr("settings.gen.notif_full_bat"),
                Tr("settings.gen.notif_full_bat_sub"),
                Tr("settings.gen.notif_full_bat_kw"),
                config_.notifications.fullBattery, [this](bool v) {
                    UserConfig next = config_;
                    next.notifications.fullBattery = v;
                    Commit(std::move(next));
                }, notifOn));
            notifG.rows.push_back(makeToggle(
                5, L"gen.notifAi", Tr("settings.gen.notif_ai"),
                Tr("settings.gen.notif_ai_sub"),
                Tr("settings.gen.notif_ai_kw"),
                config_.notifications.aiQuotas, [this](bool v) {
                    UserConfig next = config_;
                    next.notifications.aiQuotas = v;
                    Commit(std::move(next));
                }, notifOn));
            notifG.rows.push_back(makeToggle(
                5, L"gen.notifFullscreen", Tr("settings.gen.notif_fullscreen"),
                Tr("settings.gen.notif_fullscreen_sub"),
                Tr("settings.gen.notif_fullscreen_kw"),
                config_.notifications.muteInFullscreen, [this](bool v) {
                    UserConfig next = config_;
                    next.notifications.muteInFullscreen = v;
                    Commit(std::move(next));
                }, notifOn));
            notifG.rows.push_back(makeSegmented(
                5, L"gen.notifSound", Tr("settings.gen.notif_sound"),
                Tr("settings.gen.notif_sound_sub"),
                Tr("settings.gen.notif_sound_kw"),
                {Tr("settings.gen.notif_sound_silent"), Tr("settings.gen.notif_sound_chime")},
                static_cast<int>(config_.notifications.soundMode), [this](int idx) {
                    UserConfig next = config_;
                    next.notifications.soundMode = static_cast<NotificationSoundMode>(std::clamp(idx, 0, 1));
                    Commit(std::move(next));
                }, notifOn));

            auto& hkG = addGroup(Tr("settings.gen.hotkeys_group"));
            struct HotkeyRowDef {
                HotkeyAction action;
                const wchar_t* key;
                const char* titleKey;
                const char* subKey;
                const char* kwKey;
            };
            static constexpr std::array<HotkeyRowDef, kHotkeyActionCount> kHkRows = {{
                {HotkeyAction::TogglePopup,      L"gen.hk.popup", "settings.gen.hk_toggle_popup", "settings.gen.hk_toggle_popup_sub", "settings.gen.hk_toggle_popup_kw"},
                {HotkeyAction::ToggleMic,        L"gen.hk.mic",   "settings.gen.hk_toggle_mic",   "settings.gen.hk_toggle_mic_sub",   "settings.gen.hk_toggle_mic_kw"},
                {HotkeyAction::CycleAudioOutput, L"gen.hk.audio", "settings.gen.hk_cycle_audio",  "settings.gen.hk_cycle_audio_sub",  "settings.gen.hk_cycle_audio_kw"},
                {HotkeyAction::ToggleFocus,      L"gen.hk.focus", "settings.gen.hk_toggle_focus", "settings.gen.hk_toggle_focus_sub", "settings.gen.hk_toggle_focus_kw"}
            }};
            for (const auto& def : kHkRows) {
                const size_t idx = static_cast<size_t>(def.action);
                const std::string& raw = GetHotkeySetting(config_.hotkeys, def.action);
                const std::wstring disp = FormatHotkeyDisplay(raw);
                const bool recording = (capturingHotkey_ == static_cast<int>(def.action));
                const HotkeyRegStatus st = hotkeyStatuses_[idx];
                const bool conflict = !recording && !disp.empty() &&
                    (st == HotkeyRegStatus::ConflictOther || st == HotkeyRegStatus::ConflictApp);

                SettingsRow hr;
                hr.key = def.key;
                hr.page = 5;
                hr.kind = RowKind::Hotkey;
                hr.hotkeyAction = def.action;
                hr.title = Tr(def.titleKey);
                hr.keywords = Tr(def.kwKey) + (disp.empty() ? L"" : (L" " + disp));
                hr.hotkeyHasValue = !disp.empty();
                hr.hotkeyRecording = recording;
                hr.hotkeyConflict = conflict;

                if (recording) {
                    const std::wstring preview = FormatHotkeyModifiersPreview(captureModifiers_);
                    hr.hotkeyDisplay = preview.empty() ? Tr("settings.gen.hk_press") : preview;
                    if (!captureError_.empty()) {
                        hr.subtitle = captureError_;
                        hr.subtitleIsError = true;
                    } else {
                        hr.subtitle = Tr("settings.gen.hk_recording_hint");
                        hr.subtitleIsAccent = true;
                    }
                } else {
                    hr.hotkeyDisplay = disp.empty() ? Tr("settings.gen.hk_unset") : disp;
                    if (st == HotkeyRegStatus::ConflictOther && !disp.empty()) {
                        hr.subtitle = Tr("settings.gen.hk_conflict_other");
                        hr.subtitleIsError = true;
                    } else if (st == HotkeyRegStatus::ConflictApp && !disp.empty()) {
                        hr.subtitle = Tr("settings.gen.hk_conflict_app");
                        hr.subtitleIsError = true;
                    } else {
                        hr.subtitle = Tr(def.subKey);
                    }
                }

                const HotkeyAction act = def.action;
                hr.onHotkeyClick = [this, act]() {
                    if (capturingHotkey_ == static_cast<int>(act)) {
                        CancelHotkeyCapture(true);
                    } else {
                        StartHotkeyCapture(act);
                    }
                };
                hr.onHotkeyClear = [this, act]() {
                    ClearHotkey(act);
                };
                hkG.rows.push_back(std::move(hr));
            }

            auto& updG = addGroup(Tr("settings.gen.updates_group"));
            const std::wstring updMsg = updateState_.message.empty()
                ? Tr("settings.gen.updates_default_sub")
                : updateState_.message;
            updG.rows.push_back(makeToggle(
                5, L"gen.dailyUpdate", Tr("settings.gen.daily_update"),
                updMsg,
                Tr("settings.gen.daily_update_kw"),
                config_.checkUpdatesDaily, [this](bool v) {
                    UserConfig next = config_; next.checkUpdatesDaily = v; Commit(std::move(next));
                }));
            {
                const bool busy = updateState_.status == UpdateStatus::Checking ||
                                  updateState_.status == UpdateStatus::Downloading ||
                                  updateState_.status == UpdateStatus::ReadyToRestart;
                const bool canInstall = (updateState_.status == UpdateStatus::Available) &&
                                        !updateState_.release.assetDownloadUrl.empty() &&
                                        static_cast<bool>(updateHooks_.onInstallUpdate);
                std::wstring installLabel = Tr("settings.gen.install_update");
                if (updateState_.status == UpdateStatus::Available && !updateState_.release.version.empty()) {
                    installLabel = TrFmt("settings.gen.update_to_ver",
                        {{"version", std::wstring(updateState_.release.version.begin(), updateState_.release.version.end())}});
                }
                const std::wstring releaseUrl =
                    (!updateState_.release.htmlUrl.empty() && IsTrustedUpdateUrl(updateState_.release.htmlUrl))
                        ? updateState_.release.htmlUrl
                        : std::wstring(kReleasesPageUrl);
                SettingsRow br;
                br.key = L"gen.updateButtons";
                br.page = 5;
                br.kind = RowKind::ActionButtons;
                br.keywords = Tr("settings.gen.update_btns_kw");
                br.buttons = {
                    {L"upd.check", Tr(busy ? "settings.gen.checking" : "settings.gen.check_now"), icons::IconId::Refresh, true, false,
                     !busy && static_cast<bool>(updateHooks_.onCheckNow), L"",
                     [this]() { if (updateHooks_.onCheckNow) updateHooks_.onCheckNow(); }},
                    {L"upd.install", installLabel, icons::IconId::Download, true, canInstall, canInstall, L"",
                     [this]() { if (updateHooks_.onInstallUpdate) updateHooks_.onInstallUpdate(); }},
                    {L"upd.changelog", Tr("settings.gen.whats_new"), icons::IconId::AppNotes, true, false, true, L"",
                     [this, releaseUrl]() {
                         if (IsTrustedUpdateUrl(releaseUrl)) {
                             ShellExecuteW(hwnd_, L"open", releaseUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                         }
                     }}
                };
                updG.rows.push_back(std::move(br));
            }

            auto& bkG = addGroup(Tr("settings.gen.backup_group"));
            {
                SettingsRow br;
                br.key = L"gen.backupButtons";
                br.page = 5;
                br.kind = RowKind::ActionButtons;
                br.subtitle = Tr("settings.gen.backup_sub");
                br.keywords = Tr("settings.gen.backup_kw");
                br.buttons = {
                    {L"bk.export", Tr("settings.gen.export"), icons::IconId::ArrowUp, true, false, true, L"",
                     [this]() { ExportSettingsDialog(); }},
                    {L"bk.import", Tr("settings.gen.import"), icons::IconId::ArrowDown, true, false, true, L"",
                     [this]() { ImportSettingsDialog(); }},
                    {L"bk.folder", Tr("settings.gen.data_folder"), icons::IconId::AppFolder, true, false, true, L"",
                     [this]() { ShellExecuteW(hwnd_, L"open", GetAppDataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); }}
                };
                bkG.rows.push_back(std::move(br));
            }

            const bool showHwReportGen = diag::IsHwReportAllowed() &&
                                         static_cast<bool>(hwReportHooks_.onRequestCandidates);
            if (updateHooks_.onExportDiagnostics || showHwReportGen) {
                auto& diagG = addGroup(Tr("settings.gen.diag_group"));
                SettingsRow dr;
                dr.key = L"gen.diag";
                dr.page = 5;
                dr.kind = RowKind::ActionButtons;
                dr.subtitle = Tr("settings.gen.diag_sub");
                dr.keywords = Tr("settings.gen.diag_kw") + L" " + Tr("settings.hw.btn_kw");
                if (updateHooks_.onExportDiagnostics) {
                    dr.buttons.push_back(
                        {L"gen.diag.export", Tr("settings.gen.diag_btn"), icons::IconId::Download, true, false, true, L"",
                         [this]() { if (updateHooks_.onExportDiagnostics) updateHooks_.onExportDiagnostics(); }});
                }
                if (showHwReportGen) {
                    dr.buttons.push_back(
                        {L"gen.hw.report", Tr("settings.hw.open_btn_short"), icons::IconId::ArrowUp, true, false, true, L"",
                         [this]() { OpenHwReportModal(); }});
                }
                diagG.rows.push_back(std::move(dr));
            }

            auto& aboutG = addGroup(Tr("settings.gen.about_group"));
            {
                SettingsRow ab;
                ab.key = L"gen.about";
                ab.page = 5;
                ab.kind = RowKind::AboutCard;
                ab.title = std::wstring(L"Tamado v") + kAppVersion;
                ab.subtitle = Tr(IsPortableMode() ? "settings.gen.about_portable" : "settings.gen.about_installed") +
                              L"  ·  GNU GPL v3.0\n" + Tr("settings.gen.about_desc");
                ab.keywords = Tr("settings.gen.about_kw");
                ab.buttons = {
                    {L"ab.github", Tr("settings.gen.open_github"), icons::IconId::AppCode, true, false, true, L"",
                     [this]() { ShellExecuteW(hwnd_, L"open", kGitHubUrl, nullptr, nullptr, SW_SHOWNORMAL); }},
                    {L"ab.privacy", Tr("settings.gen.privacy"), icons::IconId::Info, true, false, true, L"",
                     [this]() { ShellExecuteW(hwnd_, L"open", kPrivacyUrl, nullptr, nullptr, SW_SHOWNORMAL); }},
                    {L"ab.support", Tr("settings.gen.support"), icons::IconId::AppStar, true, false, true, L"",
                     [this]() { ShellExecuteW(hwnd_, L"open", kSupportUrl, nullptr, nullptr, SW_SHOWNORMAL); }}
                };
                aboutG.rows.push_back(std::move(ab));
            }
        }
    }

    void BuildGroups() {
        groups_.clear();
        const std::wstring qLower = ToLowerRu(searchQuery_);
        if (qLower.empty()) {
            BuildPageRows(page_, groups_);
            return;
        }
        // Decision 3A: live search across ALL 6 tabs with direct interactive controls!
        for (int p = 0; p < static_cast<int>(kTabs.size()); ++p) {
            std::vector<SettingsGroup> pageGroups;
            BuildPageRows(p, pageGroups);
            SettingsGroup matchG;
            matchG.title = Tr(kTabs[static_cast<size_t>(p)].titleKey);
            matchG.jumpPage = p;
            for (auto& g : pageGroups) {
                for (auto& r : g.rows) {
                    if (r.kind == RowKind::PreviewScene || r.kind == RowKind::InfoNotice) continue;
                    std::wstring blob = r.title + L" " + r.subtitle + L" " + r.keywords + L" " + g.title;
                    for (const auto& opt : r.options) blob += L" " + opt;
                    for (const auto& btn : r.buttons) blob += L" " + btn.label;
                    if (ContainsInsensitive(blob, qLower)) {
                        matchG.rows.push_back(std::move(r));
                    }
                }
            }
            if (!matchG.rows.empty()) {
                groups_.push_back(std::move(matchG));
            }
        }
    }

    // ---- Automatic DPI- and TextScale-aware Layout Engine ------------------

    void RebuildAll() {
        BuildGroups();
        LayoutGeometry();
    }

    void LayoutGeometry() {
        if (clientW_ <= 0 || clientH_ <= 0) return;
        canvas_.SetFontFamily(config_.appearance.fontFamily);
        canvas_.EnsureTextMetricsReady();

        const float scale = TextScale();
        const float sidebarW = DipF(kSidebarWidthDip);
        const float headerH = DipF(kHeaderHeightDip);
        const float bodyW = std::max(DipF(400.0f), static_cast<float>(clientW_) - sidebarW);
        const float marginX = DipF(24.0f);
        const float cardW = std::min(DipF(kContentMaxWidthDip), std::max(DipF(320.0f), bodyW - marginX * 2.0f));
        const float cardX = sidebarW + (bodyW - cardW) * 0.5f;

        scrollViewport_ = D2D1::RectF(sidebarW, headerH, static_cast<float>(clientW_), static_cast<float>(clientH_));

        const float titlePx = DipF(13.0f * scale);
        const float subPx = DipF(11.3f * scale);
        const float ctrlPx = DipF(12.0f * scale);
        const float sectionPx = DipF(11.0f * scale);
        const float padX = DipF(16.0f);
        const float padV = DipF(9.5f);

        float y = DipF(10.0f);
        for (size_t gi = 0; gi < groups_.size(); ++gi) {
            auto& g = groups_[gi];
            if (!g.title.empty()) {
                if (gi > 0) y += DipF(14.0f);
                const float gh = DipF(22.0f * scale);
                g.headerRect = D2D1::RectF(cardX + DipF(4.0f), y, cardX + cardW - DipF(4.0f), y + gh);
                y += gh + DipF(4.0f);
            } else if (gi > 0) {
                y += DipF(12.0f);
            }

            const float cardTop = y;
            for (auto& r : g.rows) {
                r.subRects.clear();
                r.controlRect = {};
                const float rowTop = y;
                const float innerL = cardX + padX;
                const float innerR = cardX + cardW - padX;
                const float innerW = std::max(DipF(200.0f), innerR - innerL);

                if (r.kind == RowKind::PreviewScene) {
                    const float h = DipF(156.0f);
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    y += h;
                    continue;
                }

                if (r.kind == RowKind::Toggle) {
                    const float swW = DipF(38.0f);
                    const float swH = DipF(21.0f);
                    const float iconOff = (!r.aiProviderIcon.empty() || r.hasLeadingIcon) ? DipF(26.0f) : 0.0f;
                    const float textW = std::max(DipF(120.0f), innerW - swW - DipF(14.0f) - iconOff);
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textW, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    const float sH = r.subtitle.empty() ? 0.0f
                        : (DipF(3.0f) + canvas_.MeasureWrappedTextHeight(r.subtitle.c_str(), textW, subPx, DWRITE_FONT_WEIGHT_REGULAR));
                    const float h = std::max(DipF(44.0f), padV * 2.0f + tH + sH);
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    const float cy = rowTop + h * 0.5f;
                    r.controlRect = D2D1::RectF(innerR - swW, cy - swH * 0.5f, innerR, cy + swH * 0.5f);
                    y += h;
                } else if (r.kind == RowKind::Segmented) {
                    const size_t n = std::max<size_t>(1, r.options.size());
                    float maxSegW = DipF(34.0f);
                    for (const auto& opt : r.options) {
                        maxSegW = std::max(maxSegW, canvas_.MeasureText(opt.c_str(), ctrlPx, DWRITE_FONT_WEIGHT_MEDIUM) + DipF(18.0f));
                    }
                    const float segPad = DipF(3.0f);
                    float ctrlW = maxSegW * static_cast<float>(n) + segPad * 2.0f;
                    const float maxAllowedCtrlW = innerW * 0.62f;
                    const bool stacked = ctrlW > maxAllowedCtrlW;
                    if (!stacked) ctrlW = std::min(ctrlW, maxAllowedCtrlW);
                    else ctrlW = innerW;
                    const float ctrlH = DipF(30.0f);
                    const float textW = stacked ? innerW : std::max(DipF(110.0f), innerW - ctrlW - DipF(14.0f));
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textW, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    const float sH = r.subtitle.empty() ? 0.0f
                        : (DipF(3.0f) + canvas_.MeasureWrappedTextHeight(r.subtitle.c_str(), textW, subPx, DWRITE_FONT_WEIGHT_REGULAR));
                    const float h = stacked
                        ? (padV * 2.0f + tH + sH + DipF(8.0f) + ctrlH)
                        : std::max(DipF(46.0f), padV * 2.0f + tH + sH);
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    if (stacked) {
                        const float topC = rowTop + padV + tH + sH + DipF(8.0f);
                        r.controlRect = D2D1::RectF(innerL, topC, innerL + ctrlW, topC + ctrlH);
                    } else {
                        const float cy = rowTop + h * 0.5f;
                        r.controlRect = D2D1::RectF(innerR - ctrlW, cy - ctrlH * 0.5f, innerR, cy + ctrlH * 0.5f);
                    }
                    const float eachW = (r.controlRect.right - r.controlRect.left - segPad * 2.0f) / static_cast<float>(n);
                    for (size_t i = 0; i < n; ++i) {
                        const float sx = r.controlRect.left + segPad + eachW * static_cast<float>(i);
                        r.subRects.push_back(D2D1::RectF(sx, r.controlRect.top + segPad, sx + eachW, r.controlRect.bottom - segPad));
                    }
                    y += h;
                } else if (r.kind == RowKind::Dropdown) {
                    const float ctrlW = std::min(DipF(230.0f), innerW * 0.48f);
                    const float ctrlH = DipF(30.0f);
                    const float textW = std::max(DipF(120.0f), innerW - ctrlW - DipF(14.0f));
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textW, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    const float sH = r.subtitle.empty() ? 0.0f
                        : (DipF(3.0f) + canvas_.MeasureWrappedTextHeight(r.subtitle.c_str(), textW, subPx, DWRITE_FONT_WEIGHT_REGULAR));
                    const float h = std::max(DipF(46.0f), padV * 2.0f + tH + sH);
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    const float cy = rowTop + h * 0.5f;
                    r.controlRect = D2D1::RectF(innerR - ctrlW, cy - ctrlH * 0.5f, innerR, cy + ctrlH * 0.5f);
                    y += h;
                } else if (r.kind == RowKind::AccentSwatches) {
                    const float dotD = DipF(22.0f);
                    const float gap = DipF(8.0f);
                    const float customBtnW = std::max(DipF(64.0f), canvas_.MeasureText(Tr("settings.accent.custom").c_str(), DipF(11.0f * scale), DWRITE_FONT_WEIGHT_MEDIUM) + DipF(30.0f));
                    const float swatchesW = static_cast<float>(kAccentSwatches.size()) * (dotD + gap) + customBtnW;
                    const bool stacked = (innerW - swatchesW - DipF(14.0f)) < DipF(135.0f);
                    const float textW = stacked ? innerW : (innerW - swatchesW - DipF(14.0f));
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textW, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    const float sH = r.subtitle.empty() ? 0.0f
                        : (DipF(3.0f) + canvas_.MeasureWrappedTextHeight(r.subtitle.c_str(), textW, subPx, DWRITE_FONT_WEIGHT_REGULAR));
                    const float h = stacked
                        ? (padV * 2.0f + tH + sH + DipF(10.0f) + DipF(26.0f))
                        : std::max(DipF(52.0f), padV * 2.0f + tH + sH);
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    const float rowCy = stacked ? (rowTop + padV + tH + sH + DipF(10.0f) + DipF(13.0f)) : (rowTop + h * 0.5f);
                    float sx = stacked ? innerL : (innerR - swatchesW);
                    r.controlRect = D2D1::RectF(sx, rowCy - DipF(13.0f), sx + swatchesW, rowCy + DipF(13.0f));
                    for (size_t i = 0; i < kAccentSwatches.size(); ++i) {
                        r.subRects.push_back(D2D1::RectF(sx, rowCy - dotD * 0.5f, sx + dotD, rowCy + dotD * 0.5f));
                        sx += dotD + gap;
                    }
                    r.subRects.push_back(D2D1::RectF(sx, rowCy - DipF(13.0f), sx + customBtnW, rowCy + DipF(13.0f)));
                    y += h;
                } else if (r.kind == RowKind::Slider) {
                    const float valW = DipF(54.0f);
                    const float resetW = r.sliderShowReset
                        ? (canvas_.MeasureText(r.sliderResetLabel.c_str(), DipF(11.0f * scale), DWRITE_FONT_WEIGHT_MEDIUM) + DipF(16.0f))
                        : 0.0f;
                    const float topRightW = valW + (resetW > 0.0f ? (resetW + DipF(8.0f)) : 0.0f);
                    const float textW = std::max(DipF(120.0f), innerW - topRightW - DipF(10.0f));
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textW, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    const float sH = r.subtitle.empty() ? 0.0f
                        : (DipF(3.0f) + canvas_.MeasureWrappedTextHeight(r.subtitle.c_str(), innerW, subPx, DWRITE_FONT_WEIGHT_REGULAR));
                    const float trackAreaH = DipF(24.0f);
                    const float h = padV * 2.0f + tH + DipF(6.0f) + trackAreaH + sH;
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    const float trackTop = rowTop + padV + tH + DipF(6.0f);
                    r.controlRect = D2D1::RectF(innerL, trackTop, innerR, trackTop + trackAreaH);
                    if (resetW > 0.0f) {
                        const float btnH = DipF(22.0f);
                        const float btnY = rowTop + padV + (tH - btnH) * 0.5f;
                        r.subRects.push_back(D2D1::RectF(innerR - valW - DipF(8.0f) - resetW, btnY, innerR - valW - DipF(8.0f), btnY + btnH));
                    }
                    y += h;
                } else if (r.kind == RowKind::BlockOrder) {
                    const float h = DipF(46.0f);
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    const float cy = rowTop + h * 0.5f;
                    const float swW = DipF(38.0f), swH = DipF(21.0f);
                    const float btnS = DipF(26.0f), gap = DipF(6.0f);
                    const D2D1_RECT_F swRect = D2D1::RectF(innerR - swW, cy - swH * 0.5f, innerR, cy + swH * 0.5f);
                    const D2D1_RECT_F downRect = D2D1::RectF(swRect.left - DipF(12.0f) - btnS, cy - btnS * 0.5f, swRect.left - DipF(12.0f), cy + btnS * 0.5f);
                    const D2D1_RECT_F upRect = D2D1::RectF(downRect.left - gap - btnS, cy - btnS * 0.5f, downRect.left - gap, cy + btnS * 0.5f);
                    r.controlRect = swRect;
                    r.subRects = {upRect, downRect};
                    y += h;
                } else if (r.kind == RowKind::DeviceItem) {
                    const bool hasSub = !r.subtitle.empty();
                    const float h = hasSub ? DipF(58.0f) : DipF(46.0f);
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    const float cy = rowTop + h * 0.5f;
                    const float btnS = DipF(26.0f), gap = DipF(6.0f);
                    const float hideW = std::max(DipF(74.0f), std::max(
                        canvas_.MeasureText(Tr("common.restore").c_str(), ctrlPx, DWRITE_FONT_WEIGHT_MEDIUM),
                        canvas_.MeasureText(Tr("common.hide").c_str(), ctrlPx, DWRITE_FONT_WEIGHT_MEDIUM)) + DipF(22.0f));
                    const bool canDelete = !r.deviceConnected;
                    float rightEdge = innerR;
                    D2D1_RECT_F delRect{};
                    if (canDelete) {
                        delRect = D2D1::RectF(rightEdge - btnS, cy - btnS * 0.5f, rightEdge, cy + btnS * 0.5f);
                        rightEdge = delRect.left - gap;
                    }
                    const D2D1_RECT_F hideRect = D2D1::RectF(rightEdge - hideW, cy - btnS * 0.5f, rightEdge, cy + btnS * 0.5f);
                    const D2D1_RECT_F renRect = D2D1::RectF(hideRect.left - gap - btnS, cy - btnS * 0.5f, hideRect.left - gap, cy + btnS * 0.5f);
                    const D2D1_RECT_F downRect = D2D1::RectF(renRect.left - gap - btnS, cy - btnS * 0.5f, renRect.left - gap, cy + btnS * 0.5f);
                    const D2D1_RECT_F upRect = D2D1::RectF(downRect.left - gap - btnS, cy - btnS * 0.5f, downRect.left - gap, cy + btnS * 0.5f);
                    const D2D1_RECT_F editRect = D2D1::RectF(innerL + DipF(26.0f), cy - DipF(14.0f), upRect.left - DipF(8.0f), cy + DipF(14.0f));
                    r.controlRect = hideRect;
                    r.subRects = {upRect, downRect, renRect, hideRect, editRect};
                    if (canDelete) {
                        r.subRects.push_back(delRect);
                    }
                    y += h;
                } else if (r.kind == RowKind::CapsuleSlot) {
                    const auto& slot = config_.capsule.quickActions[static_cast<size_t>(r.slotIndex)];
                    const float topRowH = DipF(46.0f);
                    const float ddW = std::min(DipF(220.0f), innerW * 0.48f);
                    const float ddH = DipF(30.0f);
                    r.controlRect = D2D1::RectF(innerR - ddW, rowTop + (topRowH - ddH) * 0.5f, innerR, rowTop + (topRowH + ddH) * 0.5f);
                    float curH = topRowH;
                    if (slot.kind == CapsuleActionKind::Handy) {
                        const bool found = !FindHandyExecutable(slot.command).empty();
                        const float subH = DipF(34.0f);
                        const float subTop = rowTop + curH;
                        const float pathBtnW = DipF(68.0f);
                        const D2D1_RECT_F pathBtnR = D2D1::RectF(innerR - pathBtnW, subTop + DipF(2.0f), innerR, subTop + DipF(28.0f));
                        r.subRects.push_back(pathBtnR);
                        if (!found) {
                            const float bW = DipF(138.0f);
                            r.subRects.push_back(D2D1::RectF(pathBtnR.left - DipF(6.0f) - bW, subTop + DipF(2.0f), pathBtnR.left - DipF(6.0f), subTop + DipF(28.0f)));
                        }
                        curH += subH + DipF(6.0f);
                    } else if (slot.kind == CapsuleActionKind::CustomCommand) {
                        const float fH = DipF(30.0f);
                        const float browseW = DipF(74.0f);
                        const float row1Y = rowTop + curH + DipF(2.0f);
                        const float labelW = DipF(86.0f);
                        const D2D1_RECT_F pathRect = D2D1::RectF(innerL + labelW, row1Y, innerR - browseW - DipF(8.0f), row1Y + fH);
                        const D2D1_RECT_F browseRect = D2D1::RectF(innerR - browseW, row1Y, innerR, row1Y + fH);
                        const float row2Y = row1Y + fH + DipF(8.0f);
                        const D2D1_RECT_F argsRect = D2D1::RectF(innerL + labelW, row2Y, innerR, row2Y + fH);
                        r.subRects = {pathRect, browseRect, argsRect};
                        curH = (row2Y + fH + padV) - rowTop;
                    }
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + curH);
                    y += curH;
                } else if (r.kind == RowKind::QuickSlot) {
                    const auto& slot = config_.quickSlots[static_cast<size_t>(r.slotIndex)];
                    const float topRowH = DipF(46.0f);
                    const float swW = DipF(38.0f), swH = DipF(21.0f);
                    const D2D1_RECT_F toggleRect = D2D1::RectF(
                        innerR - swW, rowTop + (topRowH - swH) * 0.5f,
                        innerR, rowTop + (topRowH + swH) * 0.5f);
                    const float ddW = std::min(DipF(204.0f), std::max(DipF(140.0f), (innerW - swW - DipF(10.0f)) * 0.48f));
                    const float ddH = DipF(30.0f);
                    const float ddR = toggleRect.left - DipF(10.0f);
                    r.controlRect = D2D1::RectF(ddR - ddW, rowTop + (topRowH - ddH) * 0.5f, ddR, rowTop + (topRowH + ddH) * 0.5f);
                    r.subRects.push_back(toggleRect);
                    float curH = topRowH;
                    if (slot.enabled && slot.type == QuickActionType::CustomApp) {
                        const float fH = DipF(30.0f);
                        const float labelW = DipF(86.0f);
                        const float browseW = DipF(74.0f);
                        const float r1Y = rowTop + curH + DipF(2.0f);
                        const D2D1_RECT_F nameRect = D2D1::RectF(innerL + labelW, r1Y, innerR, r1Y + fH);
                        const float r2Y = r1Y + fH + DipF(8.0f);
                        const D2D1_RECT_F pathRect = D2D1::RectF(innerL + labelW, r2Y, innerR - browseW - DipF(8.0f), r2Y + fH);
                        const D2D1_RECT_F browseRect = D2D1::RectF(innerR - browseW, r2Y, innerR, r2Y + fH);
                        const float r3Y = r2Y + fH + DipF(8.0f);
                        const D2D1_RECT_F argsRect = D2D1::RectF(innerL + labelW, r3Y, innerR, r3Y + fH);
                        const float r4Y = r3Y + fH + DipF(10.0f);
                        const float exeSwW = DipF(36.0f), exeSwH = DipF(20.0f);
                        const D2D1_RECT_F exeSwRect = D2D1::RectF(innerR - exeSwW, r4Y, innerR, r4Y + exeSwH);
                        r.subRects.push_back(nameRect);
                        r.subRects.push_back(pathRect);
                        r.subRects.push_back(browseRect);
                        r.subRects.push_back(argsRect);
                        r.subRects.push_back(exeSwRect);
                        float gridTop = r4Y + exeSwH + DipF(10.0f);
                        const auto userIcons = icons::UserSelectableIcons();
                        const float tileS = DipF(28.0f), tileGap = DipF(5.0f);
                        const int cols = std::max(1, static_cast<int>(std::floor((innerW + tileGap) / (tileS + tileGap))));
                        const int rowsCount = static_cast<int>((userIcons.size() + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
                        for (size_t idx = 0; idx < userIcons.size(); ++idx) {
                            const int col = static_cast<int>(idx) % cols;
                            const int row = static_cast<int>(idx) / cols;
                            const float tx = innerL + static_cast<float>(col) * (tileS + tileGap);
                            const float ty = gridTop + static_cast<float>(row) * (tileS + tileGap);
                            r.subRects.push_back(D2D1::RectF(tx, ty, tx + tileS, ty + tileS));
                        }
                        curH = (gridTop + static_cast<float>(rowsCount) * (tileS + tileGap) - tileGap + padV) - rowTop;
                    }
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + curH);
                    y += curH;
                } else if (r.kind == RowKind::ActionButtons) {
                    const float btnH = DipF(32.0f);
                    const float gap = DipF(8.0f);
                    float bx = innerL;
                    float by = rowTop + padV;
                    if (!r.title.empty()) {
                        const float dotIndent = (r.statusDot > 0) ? DipF(15.0f) : 0.0f;
                        const float tH = canvas_.MeasureWrappedTextHeight(
                            r.title.c_str(), std::max(DipF(60.0f), innerW - dotIndent), titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        by += tH;
                        if (!r.subtitle.empty()) {
                            by += DipF(4.0f) + canvas_.MeasureWrappedTextHeight(
                                r.subtitle.c_str(), innerW, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                        }
                        by += DipF(10.0f);
                    }
                    for (const auto& b : r.buttons) {
                        const float iconW = b.hasIcon ? DipF(20.0f) : 0.0f;
                        const float bw = std::min(innerW, canvas_.MeasureText(b.label.c_str(), ctrlPx, DWRITE_FONT_WEIGHT_MEDIUM) + DipF(26.0f) + iconW);
                        if (bx > innerL && bx + bw > innerR + 0.5f) {
                            bx = innerL;
                            by += btnH + gap;
                        }
                        r.subRects.push_back(D2D1::RectF(bx, by, bx + bw, by + btnH));
                        bx += bw + gap;
                    }
                    float endY = r.buttons.empty() ? by : (by + btnH);
                    if (r.title.empty() && !r.subtitle.empty()) {
                        endY += DipF(8.0f) + canvas_.MeasureWrappedTextHeight(r.subtitle.c_str(), innerW, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                    }
                    const float h = (endY + padV) - rowTop;
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    y += h;
                } else if (r.kind == RowKind::AboutCard) {
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), innerW, DipF(15.0f * scale), DWRITE_FONT_WEIGHT_SEMI_BOLD);
                    const float sH = canvas_.MeasureWrappedTextHeight(r.subtitle.c_str(), innerW, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                    const float btnTop = rowTop + padV + tH + DipF(6.0f) + sH + DipF(12.0f);
                    const float btnH = DipF(32.0f);
                    const float gap = DipF(8.0f);
                    float bx = innerL;
                    for (const auto& b : r.buttons) {
                        const float iconW = b.hasIcon ? DipF(20.0f) : 0.0f;
                        const float bw = std::min(innerW, canvas_.MeasureText(b.label.c_str(), ctrlPx, DWRITE_FONT_WEIGHT_MEDIUM) + DipF(26.0f) + iconW);
                        r.subRects.push_back(D2D1::RectF(bx, btnTop, bx + bw, btnTop + btnH));
                        bx += bw + gap;
                    }
                    const float h = (btnTop + btnH + padV) - rowTop;
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    y += h;
                } else if (r.kind == RowKind::InfoNotice) {
                    const float dotIndent = (r.statusDot > 0) ? DipF(15.0f) : 0.0f;
                    const float tH = canvas_.MeasureWrappedTextHeight(
                        r.title.c_str(), std::max(DipF(60.0f), innerW - dotIndent), titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    const float sH = r.subtitle.empty() ? 0.0f
                        : (DipF(4.0f) + canvas_.MeasureWrappedTextHeight(r.subtitle.c_str(), innerW, subPx, DWRITE_FONT_WEIGHT_REGULAR));
                    const float h = padV * 2.0f + tH + sH;
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    y += h;
                } else if (r.kind == RowKind::Hotkey) {
                    const float clearS = DipF(26.0f);
                    const float gap = DipF(6.0f);
                    const float ctrlH = DipF(30.0f);
                    const float boxW = std::min(DipF(176.0f), innerW * 0.42f);
                    const float rightTotalW = boxW + gap + clearS;
                    const float textW = std::max(DipF(120.0f), innerW - rightTotalW - DipF(14.0f));
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textW, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    const float sH = r.subtitle.empty() ? 0.0f
                        : (DipF(3.0f) + canvas_.MeasureWrappedTextHeight(r.subtitle.c_str(), textW, subPx, DWRITE_FONT_WEIGHT_REGULAR));
                    const float h = std::max(DipF(48.0f), padV * 2.0f + tH + sH);
                    r.rowRect = D2D1::RectF(cardX, rowTop, cardX + cardW, rowTop + h);
                    const float cy = rowTop + h * 0.5f;
                    const D2D1_RECT_F clearRect = D2D1::RectF(innerR - clearS, cy - clearS * 0.5f, innerR, cy + clearS * 0.5f);
                    const D2D1_RECT_F boxRect = D2D1::RectF(clearRect.left - gap - boxW, cy - ctrlH * 0.5f, clearRect.left - gap, cy + ctrlH * 0.5f);
                    r.controlRect = boxRect;
                    r.subRects = {clearRect};
                    y += h;
                }
            }
            g.cardRect = D2D1::RectF(cardX, cardTop, cardX + cardW, y);
        }

        // Empty search state room
        if (groups_.empty() && !searchQuery_.empty()) {
            y = DipF(140.0f);
        }
        contentHeight_ = y + DipF(28.0f);
        const float vpH = std::max(1.0f, scrollViewport_.bottom - scrollViewport_.top);
        maxScroll_ = std::max(0.0f, contentHeight_ - vpH);
        scrollTarget_ = std::clamp(scrollTarget_, 0.0f, maxScroll_);
        scrollCurrent_ = std::clamp(scrollCurrent_, 0.0f, maxScroll_);

        // Sidebar geometry
        const float sbPad = DipF(14.0f);
        searchBoxRect_ = D2D1::RectF(sbPad, DipF(16.0f), sidebarW - sbPad, DipF(50.0f));
        searchClearRect_ = D2D1::RectF(searchBoxRect_.right - DipF(28.0f), searchBoxRect_.top + DipF(3.0f),
                                       searchBoxRect_.right - DipF(4.0f), searchBoxRect_.bottom - DipF(3.0f));
        float navY = DipF(64.0f);
        for (size_t i = 0; i < kTabs.size(); ++i) {
            if (i > 0 && kTabs[i].group != kTabs[i - 1].group) {
                navY += DipF(12.0f);
            }
            navRects_[i] = D2D1::RectF(sbPad, navY, sidebarW - sbPad, navY + DipF(36.0f));
            navY += DipF(40.0f);
        }
        const float footerBase = static_cast<float>(clientH_) - DipF(14.0f);
        versionRect_ = D2D1::RectF(sbPad + DipF(4.0f), footerBase - DipF(16.0f), sidebarW - sbPad, footerBase);
        float footerTopY = versionRect_.top;
        if (!statusText_.empty()) {
            statusRect_ = D2D1::RectF(sbPad + DipF(4.0f), footerTopY - DipF(20.0f), sidebarW - sbPad, footerTopY - DipF(2.0f));
            footerTopY = statusRect_.top;
        } else {
            statusRect_ = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
        }
        if (HasSidebarUpdateButton()) {
            const float btnGap = statusText_.empty() ? DipF(8.0f) : DipF(6.0f);
            const float btnH = DipF(32.0f);
            sidebarUpdateRect_ = D2D1::RectF(sbPad, footerTopY - btnGap - btnH, sidebarW - sbPad, footerTopY - btnGap);
            footerTopY = sidebarUpdateRect_.top;
        } else {
            sidebarUpdateRect_ = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
        }
        sidebarFooterSepY_ = footerTopY - DipF(10.0f);

        // Header subtle reset button in top-right of active tab header (hidden in search mode)
        const float resetTextW = canvas_.MeasureText(Tr("settings.reset_section").c_str(), DipF(11.5f * scale), DWRITE_FONT_WEIGHT_MEDIUM);
        const float resetRight = std::min(static_cast<float>(clientW_) - DipF(12.0f), cardX + cardW);
        const float resetW = std::min((resetRight - sidebarW) * 0.48f, resetTextW + DipF(38.0f));
        const float resetH = DipF(28.0f);
        resetBtnRect_ = D2D1::RectF(resetRight - resetW, DipF(12.0f), resetRight, DipF(12.0f) + resetH);

        if (inlineEdit_) RepositionInlineEdit();
        (void)sectionPx;
    }

    // ---- Rendering ---------------------------------------------------------

    D2D1_RECT_F ToScreenRect(D2D1_RECT_F contentRect) const {
        const float dy = scrollViewport_.top - scrollCurrent_;
        return D2D1::RectF(contentRect.left, contentRect.top + dy, contentRect.right, contentRect.bottom + dy);
    }

    void RebuildHitTargets() {
        hits_.clear();
        // Search box
        hits_.push_back({L"sb.search", searchBoxRect_, false, Tr("settings.search.tip"), true,
                         [this]() { OpenSearchEdit(); }});
        if (!searchQuery_.empty()) {
            hits_.push_back({L"sb.searchClear", searchClearRect_, false, Tr("settings.search.clear_tip"), true,
                             [this]() { DestroyInlineEdit(false); SetSearchQuery(L""); }});
        }
        // Nav tabs
        for (size_t i = 0; i < kTabs.size(); ++i) {
            hits_.push_back({L"nav." + std::to_wstring(i), navRects_[i], false, L"", true,
                             [this, i]() { SelectPage(static_cast<int>(i)); }});
        }
        if (HasSidebarUpdateButton()) {
            hits_.push_back({L"sb.update", sidebarUpdateRect_, false, Tr("settings.sidebar.update_tip"), true,
                             [this]() { FocusUpdatesSection(); }});
        }
        // Reset section button (only active outside search mode)
        if (searchQuery_.empty()) {
            hits_.push_back({L"sb.reset", resetBtnRect_, false, Tr("settings.reset_section_tip"), true,
                             [this]() { ResetCurrentSection(); }});
        }

        // Content rows
        for (const auto& g : groups_) {
            if (g.jumpPage >= 0 && !g.title.empty()) {
                const auto hr = ToScreenRect(g.headerRect);
                if (hr.bottom >= scrollViewport_.top && hr.top <= scrollViewport_.bottom) {
                    const int jp = g.jumpPage;
                    hits_.push_back({L"jump." + std::to_wstring(jp), hr, true, Tr("settings.search.jump_tip"), true,
                                     [this, jp]() { SelectPage(jp); }});
                }
            }
            for (const auto& r : g.rows) {
                const auto rr = ToScreenRect(r.rowRect);
                if (rr.bottom < scrollViewport_.top - DipF(10.0f) || rr.top > scrollViewport_.bottom + DipF(10.0f)) {
                    continue;
                }
                if (r.kind == RowKind::Toggle && r.enabled) {
                    hits_.push_back({r.key, rr, true, r.tooltip, true,
                                     [fn = r.onToggle, v = !r.toggleValue]() { if (fn) fn(v); }});
                } else if (r.kind == RowKind::Segmented && r.enabled) {
                    for (size_t i = 0; i < r.subRects.size(); ++i) {
                        hits_.push_back({r.key + L".s" + std::to_wstring(i), ToScreenRect(r.subRects[i]), true,
                                         r.tooltip, true,
                                         [fn = r.onSelect, i]() { if (fn) fn(static_cast<int>(i)); }});
                    }
                } else if (r.kind == RowKind::Dropdown && r.enabled) {
                    const auto cr = ToScreenRect(r.controlRect);
                    hits_.push_back({r.key + L".dd", cr, true, r.tooltip, true,
                                     [this, key = r.key, cr, opts = r.options, sel = r.selectedIndex, fn = r.onSelect]() {
                                         OpenDropdown(key, cr, opts, sel, fn);
                                     }});
                } else if (r.kind == RowKind::AccentSwatches) {
                    for (size_t i = 0; i < kAccentSwatches.size() && i < r.subRects.size(); ++i) {
                        const auto preset = kAccentSwatches[i].preset;
                        hits_.push_back({r.key + L".sw" + std::to_wstring(i), ToScreenRect(r.subRects[i]), true,
                                         Tr(kAccentSwatches[i].nameKey), true,
                                         [this, preset]() {
                                             UserConfig next = config_;
                                             next.appearance.accent = preset;
                                             Commit(std::move(next));
                                         }});
                    }
                    if (r.subRects.size() > kAccentSwatches.size()) {
                        hits_.push_back({r.key + L".custom", ToScreenRect(r.subRects.back()), true,
                                         Tr("settings.accent.custom_tip"), true,
                                         [this]() { PickCustomAccent(); }});
                    }
                } else if (r.kind == RowKind::Slider && r.enabled) {
                    if (r.sliderShowReset && !r.subRects.empty()) {
                        hits_.push_back({r.key + L".reset", ToScreenRect(r.subRects[0]), true,
                                         Tr("settings.slider_reset_tip"), true, r.onSliderReset});
                    }
                    // Slider track handled directly via slider hit check in mouse down/move
                } else if (r.kind == RowKind::BlockOrder) {
                    if (r.subRects.size() >= 2) {
                        if (r.canMoveUp) {
                            hits_.push_back({r.key + L".up", ToScreenRect(r.subRects[0]), true, Tr("settings.block.up_tip"), true, r.onMoveUp});
                        }
                        if (r.canMoveDown) {
                            hits_.push_back({r.key + L".down", ToScreenRect(r.subRects[1]), true, Tr("settings.block.down_tip"), true, r.onMoveDown});
                        }
                    }
                    hits_.push_back({r.key + L".tog", ToScreenRect(r.controlRect), true,
                                     Tr(r.toggleValue ? "settings.block.hide_tip" : "settings.block.show_tip"), true,
                                     [fn = r.onToggle, v = !r.toggleValue]() { if (fn) fn(v); }});
                } else if (r.kind == RowKind::DeviceItem) {
                    if (r.subRects.size() >= 4) {
                        if (r.canMoveUp) {
                            hits_.push_back({r.key + L".up", ToScreenRect(r.subRects[0]), true, Tr("settings.dev.up_tip"), true, r.onMoveUp});
                        }
                        if (r.canMoveDown) {
                            hits_.push_back({r.key + L".down", ToScreenRect(r.subRects[1]), true, Tr("settings.dev.down_tip"), true, r.onMoveDown});
                        }
                        hits_.push_back({r.key + L".rename", ToScreenRect(r.subRects[2]), true,
                                         Tr("settings.dev.rename_tip"), true, r.onDeviceRename});
                        hits_.push_back({r.key + L".hide", ToScreenRect(r.subRects[3]), true,
                                         Tr(r.deviceHidden ? "settings.dev.restore_tip" : "settings.dev.hide_tip"), true,
                                         r.onDeviceToggleHide});
                        if (r.subRects.size() >= 6 && r.onDeviceDelete) {
                            hits_.push_back({r.key + L".del", ToScreenRect(r.subRects[5]), true,
                                             Tr("settings.dev.forget_tip"), true,
                                             r.onDeviceDelete});
                        }
                    }
                } else if (r.kind == RowKind::CapsuleSlot) {
                    const int idx = r.slotIndex;
                    const auto& slot = config_.capsule.quickActions[static_cast<size_t>(idx)];
                    const auto cr = ToScreenRect(r.controlRect);
                    const int curKind = static_cast<int>(slot.kind);
                    hits_.push_back({r.key + L".dd", cr, true, Tr("settings.cap.slot_dd_tip"), true,
                                     [this, key = r.key, cr, curKind, idx]() {
                                         OpenDropdown(key, cr,
                                                      {Tr("settings.cap.slot_hidden"), Tr("settings.cap.slot_handy"), Tr("settings.cap.slot_custom")},
                                                      curKind,
                                                      [this, idx](int sel) { SetCapsuleSlotKind(idx, sel); });
                                     }});
                    if (slot.kind == CapsuleActionKind::Handy && !r.subRects.empty()) {
                        hits_.push_back({r.key + L".handyPath", ToScreenRect(r.subRects[0]), true,
                                         Tr("settings.cap.handy_path_tip"), true,
                                         [this, idx]() { BrowseCapsuleSlot(idx); }});
                        if (r.subRects.size() >= 2) {
                            hits_.push_back({r.key + L".installHandy", ToScreenRect(r.subRects[1]), true,
                                             Tr("settings.cap.handy_install_tip"), true,
                                             [this]() { LaunchHandyInstaller(); }});
                        }
                    } else if (slot.kind == CapsuleActionKind::CustomCommand && r.subRects.size() >= 3) {
                        hits_.push_back({r.key + L".cmd", ToScreenRect(r.subRects[0]), true, Tr("settings.pop.field_program_tip"), true,
                                         [this, idx]() { OpenCapsuleSlotEdit(idx, false); }});
                        hits_.push_back({r.key + L".browse", ToScreenRect(r.subRects[1]), true, Tr("settings.pop.field_browse_tip"), true,
                                         [this, idx]() { BrowseCapsuleSlot(idx); }});
                        hits_.push_back({r.key + L".args", ToScreenRect(r.subRects[2]), true, Tr("settings.pop.field_args_tip_opt"), true,
                                         [this, idx]() { OpenCapsuleSlotEdit(idx, true); }});
                    }
                } else if (r.kind == RowKind::QuickSlot) {
                    const int idx = r.slotIndex;
                    const auto& slot = config_.quickSlots[static_cast<size_t>(idx)];
                    const auto cr = ToScreenRect(r.controlRect);
                    std::vector<std::wstring> opts;
                    opts.reserve(kQuickActionChoices.size());
                    for (const auto& c : kQuickActionChoices) opts.push_back(Tr(c.labelKey));
                    const int curIdx = QuickActionChoiceIndex(slot.type);
                    hits_.push_back({r.key + L".dd", cr, true, Tr("settings.pop.slot_dd_tip"), true,
                                     [this, key = r.key, cr, opts = std::move(opts), curIdx, idx]() {
                                         OpenDropdown(key, cr, opts, curIdx,
                                                      [this, idx](int sel) { SetQuickSlotType(idx, sel); });
                                     }});
                    if (!r.subRects.empty()) {
                        const bool canToggle = (slot.type != QuickActionType::None);
                        hits_.push_back({r.key + L".tog", ToScreenRect(r.subRects[0]), true,
                                         Tr(slot.enabled ? "settings.pop.slot_hide_tip" : "settings.pop.slot_show_tip"),
                                         canToggle,
                                         [this, idx, canToggle]() {
                                             if (!canToggle) return;
                                             UserConfig next = config_;
                                             EnsureFiveQuickSlots(next);
                                             auto& s = next.quickSlots[static_cast<size_t>(idx)];
                                             s.enabled = !s.enabled;
                                             SyncLegacyCustomButtonsFromQuickSlots(next);
                                             Commit(std::move(next));
                                         }});
                    }
                    if (slot.enabled && slot.type == QuickActionType::CustomApp && r.subRects.size() >= 6) {
                        hits_.push_back({r.key + L".name", ToScreenRect(r.subRects[1]), true, Tr("settings.pop.field_name_tip"), true,
                                         [this, idx]() { OpenQuickSlotEdit(idx, 0); }});
                        hits_.push_back({r.key + L".path", ToScreenRect(r.subRects[2]), true, Tr("settings.pop.field_program_tip"), true,
                                         [this, idx]() { OpenQuickSlotEdit(idx, 1); }});
                        hits_.push_back({r.key + L".browse", ToScreenRect(r.subRects[3]), true, Tr("settings.pop.field_browse_tip"), true,
                                         [this, idx]() { BrowseQuickSlot(idx); }});
                        hits_.push_back({r.key + L".args", ToScreenRect(r.subRects[4]), true, Tr("settings.pop.field_args_tip"), true,
                                         [this, idx]() { OpenQuickSlotEdit(idx, 2); }});
                        hits_.push_back({r.key + L".exeIcon", ToScreenRect(r.subRects[5]), true, Tr("settings.pop.exe_icon_tip"), true,
                                         [this, idx]() {
                                             UserConfig next = config_;
                                             EnsureFiveQuickSlots(next);
                                             next.quickSlots[static_cast<size_t>(idx)].useExeIcon = !next.quickSlots[static_cast<size_t>(idx)].useExeIcon;
                                             Commit(std::move(next));
                                         }});
                        const auto userIcons = icons::UserSelectableIcons();
                        for (size_t ic = 0; ic < userIcons.size() && (6 + ic) < r.subRects.size(); ++ic) {
                            const auto& spec = icons::GetIconSpec(userIcons[ic]);
                            const std::string keyStr = spec.key;
                            hits_.push_back({r.key + L".ic" + std::to_wstring(ic), ToScreenRect(r.subRects[6 + ic]), true,
                                             icons::GetIconLabel(userIcons[ic]), true,
                                             [this, idx, keyStr]() {
                                                 UserConfig next = config_;
                                                 EnsureFiveQuickSlots(next);
                                                 next.quickSlots[static_cast<size_t>(idx)].iconKey = keyStr;
                                                 next.quickSlots[static_cast<size_t>(idx)].useExeIcon = false;
                                                 Commit(std::move(next));
                                             }});
                        }
                    }
                } else if (r.kind == RowKind::ActionButtons || r.kind == RowKind::AboutCard) {
                    for (size_t i = 0; i < r.buttons.size() && i < r.subRects.size(); ++i) {
                        if (!r.buttons[i].enabled) continue;
                        hits_.push_back({r.buttons[i].id, ToScreenRect(r.subRects[i]), true,
                                         r.buttons[i].tooltip, true, r.buttons[i].onClick});
                    }
                } else if (r.kind == RowKind::Hotkey) {
                    hits_.push_back({r.key + L".hk", ToScreenRect(r.controlRect), true,
                                     Tr("settings.gen.hk_record_tip"), true, r.onHotkeyClick});
                    if (!r.subRects.empty() && (r.hotkeyHasValue || r.hotkeyRecording)) {
                        hits_.push_back({r.key + L".clr", ToScreenRect(r.subRects[0]), true,
                                         Tr("settings.gen.hk_clear_tip"), true, r.onHotkeyClear});
                    }
                }
            }
        }
    }

    void DrawToggle(D2D1_RECT_F rect, bool on, bool hovered, bool enabled, const SettingsColors& c) {
        const float w = rect.right - rect.left;
        const float h = rect.bottom - rect.top;
        const float r = h * 0.5f;
        D2D1_COLOR_F track = on ? c.accent : (hovered && enabled ? c.controlHover : c.controlBg);
        D2D1_COLOR_F border = on ? D2D1::ColorF(0, 0, 0, 0) : c.controlBorder;
        if (!enabled) {
            track.a *= 0.45f;
            border.a *= 0.45f;
        }
        canvas_.FillRoundedRect(rect.left, rect.top, w, h, r, track, border, 1.0f);
        const float thumbR = (h - DipF(5.0f)) * 0.5f;
        const float cx = on ? (rect.right - DipF(2.5f) - thumbR) : (rect.left + DipF(2.5f) + thumbR);
        const float cy = rect.top + h * 0.5f;
        D2D1_COLOR_F thumb = on ? c.onAccent : (c.dark ? D2DColor(235, 240, 248, 0.94f) : D2DColor(255, 255, 255, 0.98f));
        if (!enabled) thumb.a *= 0.55f;
        D2D1_COLOR_F thumbBorder = (!on && !c.dark) ? D2DColor(15, 23, 42, 0.14f) : D2D1::ColorF(0, 0, 0, 0);
        canvas_.FillCircle(cx, cy, thumbR, thumb, thumbBorder, 1.0f);
    }

    void DrawButtonTile(D2D1_RECT_F rect, const wchar_t* label, bool hasIcon, icons::IconId icon,
                        bool primary, bool enabled, bool hovered, bool pressed, const SettingsColors& c) {
        const float w = rect.right - rect.left;
        const float h = rect.bottom - rect.top;
        const float rad = DipF(8.0f);
        D2D1_COLOR_F bg = primary ? c.accent : (pressed ? c.controlPress : (hovered ? c.controlHover : c.controlBg));
        D2D1_COLOR_F border = primary ? D2D1::ColorF(0, 0, 0, 0) : c.controlBorder;
        D2D1_COLOR_F fg = primary ? c.onAccent : c.textPrimary;
        if (primary && hovered) bg = BlendColor(bg, D2DColor(255, 255, 255, 1.0f), 0.10f);
        if (!enabled) {
            bg.a *= 0.42f;
            fg = c.textDisabled;
            border.a *= 0.45f;
        }
        canvas_.FillRoundedRect(rect.left, rect.top, w, h, rad, bg, border, 1.0f);
        const float fontPx = DipF(12.0f * TextScale());
        const float iconS = DipF(13.5f);
        if (hasIcon) {
            const float textW = canvas_.MeasureText(label, fontPx, DWRITE_FONT_WEIGHT_MEDIUM);
            const float totalW = iconS + DipF(6.0f) + textW;
            const float startX = rect.left + std::max(DipF(8.0f), (w - totalW) * 0.5f);
            const float cy = rect.top + h * 0.5f;
            canvas_.DrawVectorIcon(icon, config_.capsule.iconPack, startX + iconS * 0.5f, cy, iconS, fg);
            canvas_.DrawTextBlock(label, D2D1::RectF(startX + iconS + DipF(6.0f), rect.top, rect.right - DipF(6.0f), rect.bottom),
                                  fg, fontPx, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING,
                                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            canvas_.DrawTextBlock(label, rect, fg, fontPx, DWRITE_FONT_WEIGHT_MEDIUM,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    void DrawIconBtn(D2D1_RECT_F rect, icons::IconId icon, bool enabled, bool hovered, const SettingsColors& c, bool danger = false) {
        const float w = rect.right - rect.left;
        const float h = rect.bottom - rect.top;
        const D2D1_COLOR_F dangerBg = D2D1::ColorF(c.critical.r, c.critical.g, c.critical.b, c.dark ? 0.22f : 0.14f);
        const D2D1_COLOR_F dangerBorder = D2D1::ColorF(c.critical.r, c.critical.g, c.critical.b, 0.55f);
        const D2D1_COLOR_F bg = enabled
            ? (hovered ? (danger ? dangerBg : c.controlHover) : c.controlBg)
            : D2D1::ColorF(0, 0, 0, 0);
        const D2D1_COLOR_F border = (enabled && hovered && danger) ? dangerBorder : c.controlBorder;
        const D2D1_COLOR_F fg = enabled
            ? ((hovered && danger) ? c.critical : c.textSecondary)
            : c.textDisabled;
        if (bg.a > 0.001f) {
            canvas_.FillRoundedRect(rect.left, rect.top, w, h, DipF(7.0f), bg, border, 1.0f);
        }
        canvas_.DrawVectorIcon(icon, config_.capsule.iconPack, rect.left + w * 0.5f, rect.top + h * 0.5f, DipF(12.5f), fg);
    }

    void DrawTextFieldBox(D2D1_RECT_F rect, const std::wstring& value, const wchar_t* placeholder,
                          bool active, bool hovered, const SettingsColors& c) {
        const float w = rect.right - rect.left;
        const float h = rect.bottom - rect.top;
        const D2D1_COLOR_F bg = active ? (c.dark ? D2DColor(29, 34, 45, 1.0f) : D2DColor(255, 255, 255, 1.0f))
                                       : (hovered ? c.controlHover : c.controlBg);
        const D2D1_COLOR_F border = active ? c.accent : c.controlBorder;
        canvas_.FillRoundedRect(rect.left, rect.top, w, h, DipF(7.5f), bg, border, active ? 1.5f : 1.0f);
        if (!active) {
            const bool empty = value.empty();
            const wchar_t* shown = empty ? placeholder : value.c_str();
            const D2D1_COLOR_F fg = empty ? c.textMuted : c.textPrimary;
            canvas_.DrawTextBlock(shown, D2D1::RectF(rect.left + DipF(9.0f), rect.top, rect.right - DipF(8.0f), rect.bottom),
                                  fg, DipF(12.0f * TextScale()), DWRITE_FONT_WEIGHT_REGULAR,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    // ---- Live Preview Scene (mini-popup + live taskbar capsule) ------------

    void DrawPreviewScene(D2D1_RECT_F rect, const SettingsColors& c) {
        const float x = rect.left;
        const float y = rect.top;
        const float w = rect.right - rect.left;
        const float h = rect.bottom - rect.top;
        const float rad = DipF(12.0f);
        const bool dark = c.dark;
        const COLORREF accRef = ResolveAccent(config_.appearance.accent, dark, config_.appearance.customAccentRgb);
        const auto pal = design::ResolvePalette(config_.themeStyle, dark, c.highContrast, accRef);
        const float tint = BackdropTint(config_.themeStyle, dark, config_.appearance.backdrop, config_.appearance.tintPercent);

        canvas_.PushClip(x, y, w, h);

        // Wallpaper backdrop inside preview scene (rich gradient + subtle ambient orbs)
        if (dark) {
            canvas_.FillVerticalGradient(x, y, w, h, D2DColor(18, 28, 52, 1.0f), D2DColor(14, 18, 30, 1.0f));
            canvas_.FillMediaGlow(x + w * 0.12f, y - h * 0.25f, w * 0.55f, h * 0.95f, rad, D2DColor(66, 134, 244, 0.32f));
            canvas_.FillMediaGlow(x + w * 0.52f, y + h * 0.10f, w * 0.45f, h * 0.85f, rad, D2DColor(138, 92, 246, 0.24f));
        } else {
            canvas_.FillVerticalGradient(x, y, w, h, D2DColor(186, 212, 246, 1.0f), D2DColor(222, 232, 248, 1.0f));
            canvas_.FillMediaGlow(x + w * 0.08f, y - h * 0.20f, w * 0.55f, h * 0.90f, rad, D2DColor(110, 168, 254, 0.34f));
            canvas_.FillMediaGlow(x + w * 0.55f, y + h * 0.10f, w * 0.42f, h * 0.85f, rad, D2DColor(196, 165, 252, 0.28f));
        }

        // Left: Mini Popup Preview in actual chosen style, tint, accent, font & icon pack
        const float popW = std::min(DipF(228.0f), w * 0.43f);
        const float popH = h - DipF(24.0f);
        const float popX = x + DipF(14.0f);
        const float popY = y + DipF(12.0f);
        canvas_.FillGlassShell(popX, popY, popW, popH, DipF(11.0f), dark, tint, config_.themeStyle);

        const float pInL = popX + DipF(9.0f);
        const float pInW = popW - DipF(18.0f);
        // Mini volume card
        const float volY = popY + DipF(9.0f);
        const float volH = DipF(34.0f);
        canvas_.FillRoundedRect(pInL, volY, pInW, volH, DipF(8.0f), pal.surface.card, pal.surface.cardBorder, 1.0f);
        canvas_.DrawVectorIcon(icons::IconId::VolumeHigh, config_.capsule.iconPack,
                               pInL + DipF(14.0f), volY + volH * 0.5f, DipF(12.5f), pal.text.primary);
        canvas_.FillProgressBar(pInL + DipF(28.0f), volY + volH * 0.5f - DipF(2.5f),
                                pInW - DipF(64.0f), DipF(5.0f), 0.72f, pal.surface.track, pal.semantic.accent);
        const float miniTextPx = DipF(10.5f * TextScale());
        canvas_.DrawTextBlock(L"72%", D2D1::RectF(pInL + pInW - DipF(34.0f), volY, pInL + pInW - DipF(6.0f), volY + volH),
                              pal.text.primary, miniTextPx, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, false, true);

        // Mini sensors strip
        const float senY = volY + volH + DipF(7.0f);
        const float senH = DipF(34.0f);
        const float cellGap = DipF(6.0f);
        const float cellW = (pInW - cellGap * 2.0f) / 3.0f;
        const struct { icons::IconId ic; const wchar_t* val; } cells[3] = {
            {icons::IconId::Cpu, L"14%"}, {icons::IconId::Ram, L"58%"}, {icons::IconId::Gpu, L"52°"}
        };
        for (int i = 0; i < 3; ++i) {
            const float cx = pInL + static_cast<float>(i) * (cellW + cellGap);
            canvas_.FillRoundedRect(cx, senY, cellW, senH, DipF(8.0f), pal.surface.card, pal.surface.cardBorder, 1.0f);
            canvas_.DrawVectorIcon(cells[i].ic, config_.capsule.iconPack, cx + DipF(12.0f), senY + senH * 0.5f, DipF(10.5f), pal.text.muted);
            canvas_.DrawTextBlock(cells[i].val, D2D1::RectF(cx + DipF(20.0f), senY, cx + cellW - DipF(4.0f), senY + senH),
                                  pal.text.primary, miniTextPx, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, false, true);
        }

        // Mini quick-action tiles row
        const float qaY = senY + senH + DipF(7.0f);
        const float qaH = std::max(DipF(24.0f), popY + popH - qaY - DipF(8.0f));
        const icons::IconId qaIcons[4] = {
            icons::IconId::KeepAwake, icons::IconId::Timer, icons::IconId::Screenshot, icons::IconId::AppVideo
        };
        const float tGap = DipF(6.0f);
        const float tW = (pInW - tGap * 3.0f) / 4.0f;
        for (int i = 0; i < 4; ++i) {
            const float tx = pInL + static_cast<float>(i) * (tW + tGap);
            const bool activeTile = (i == 0);
            const D2D1_COLOR_F tBg = activeTile ? pal.semantic.accentSoft
                : (dark ? pal.surface.controlRest : D2DColor(255, 255, 255, 0.72f));
            const D2D1_COLOR_F tFg = activeTile ? pal.semantic.accent : pal.text.secondary;
            canvas_.FillRoundedRect(tx, qaY, tW, qaH, DipF(7.0f), tBg, pal.surface.cardBorder, 0.8f);
            canvas_.DrawVectorIcon(qaIcons[i], config_.capsule.iconPack, tx + tW * 0.5f, qaY + qaH * 0.5f, DipF(12.0f), tFg);
        }

        // Right side: Live taskbar strip + capsule slot
        const float rightX = popX + popW + DipF(16.0f);
        const float rightW = std::max(DipF(120.0f), x + w - rightX - DipF(14.0f));
        const std::wstring styleName = Tr(config_.themeStyle == ThemeStyle::LiquidGlass ? "settings.app.style_liquid"
            : config_.themeStyle == ThemeStyle::Win11Hybrid ? "settings.app.style_win11"
            : config_.themeStyle == ThemeStyle::CleanSolid ? "settings.app.style_solid" : "settings.app.style_quiet");
        canvas_.DrawTextBlock(styleName.c_str(), D2D1::RectF(rightX, popY + DipF(8.0f), rightX + rightW, popY + DipF(28.0f)),
                              dark ? D2DColor(245, 248, 255, 0.96f) : D2DColor(18, 24, 38, 0.94f),
                              DipF(13.5f), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const std::wstring metaLine = std::wstring(UiFontDisplayName(config_.appearance.fontFamily)) + L"  ·  " +
                                      Tr(dark ? "settings.app.theme_dark" : "settings.app.theme_light");
        canvas_.DrawTextBlock(metaLine.c_str(), D2D1::RectF(rightX, popY + DipF(28.0f), rightX + rightW, popY + DipF(46.0f)),
                              dark ? D2DColor(210, 222, 244, 0.80f) : D2DColor(48, 60, 82, 0.84f),
                              DipF(11.0f), DWRITE_FONT_WEIGHT_REGULAR,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Simulated Windows 11 taskbar strip at bottom-right
        const float tbH = DipF(50.0f);
        const float tbY = y + h - tbH - DipF(12.0f);
        const D2D1_COLOR_F tbFill = dark ? D2DColor(14, 17, 24, 0.82f) : D2DColor(244, 247, 252, 0.84f);
        const D2D1_COLOR_F tbBorder = dark ? D2DColor(255, 255, 255, 0.10f) : D2DColor(15, 23, 42, 0.10f);
        canvas_.FillRoundedRect(rightX, tbY, rightW, tbH, DipF(10.0f), tbFill, tbBorder, 1.0f);

        // Save exact capsule preview blit area (drawn via AlphaBlend right after EndDraw)
        previewCapsuleBounds_ = ToWinRect(D2D1::RectF(
            rightX + DipF(10.0f), tbY + DipF(5.0f),
            rightX + rightW - DipF(10.0f), tbY + tbH - DipF(5.0f)));
        previewCapsuleVisible_ = (previewCapsuleBounds_.bottom > scrollViewport_.top &&
                                  previewCapsuleBounds_.top < scrollViewport_.bottom);

        // Fallback synthetic capsule if no live CapsuleWindow pointer was passed
        if (!capsulePreview_) {
            const float capH = DipF(36.0f);
            const float capY = tbY + (tbH - capH) * 0.5f;
            const float capW = std::min(rightW - DipF(20.0f), DipF(210.0f));
            const float capX = rightX + (rightW - capW) * 0.5f;
            if (config_.appearance.capsuleStyle != CapsuleStyle::Transparent) {
                canvas_.FillRoundedRect(capX, capY, capW, capH, DipF(9.0f),
                                        dark ? D2DColor(28, 33, 44, 0.85f) : D2DColor(255, 255, 255, 0.82f),
                                        pal.surface.cardBorder, 1.0f);
            }
            canvas_.DrawTextBlock(L"45%  83%  ·  14  58", D2D1::RectF(capX + DipF(8.0f), capY, capX + capW - DipF(8.0f), capY + capH),
                                  pal.text.primary, DipF(11.0f), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, true);
        }

        canvas_.PopClip();
        // Outer rounded frame border matching card border
        canvas_.FillRoundedRect(x, y, w, h, rad, D2D1::ColorF(0, 0, 0, 0), c.cardBorder, 1.0f);
    }

    void Render() {
        if (!hwnd_ || clientW_ <= 0 || clientH_ <= 0) return;
        const auto c = ResolveColors();
        canvas_.SetFontFamily(config_.appearance.fontFamily);
        if (!canvas_.BeginDraw(clientW_, clientH_)) return;

        previewCapsuleVisible_ = false;
        RebuildHitTargets();

        const float scale = TextScale();
        const float sidebarW = DipF(kSidebarWidthDip);
        const float titlePx = DipF(13.0f * scale);
        const float subPx = DipF(11.3f * scale);
        const float ctrlPx = DipF(12.0f * scale);

        // 1. Main body background + Mica-tinted sidebar
        canvas_.Clear(c.bodyBg);
        canvas_.FillVerticalGradient(0.0f, 0.0f, sidebarW, static_cast<float>(clientH_), c.sidebarTop, c.sidebarBottom);
        canvas_.DrawLine(sidebarW - 0.5f, 0.0f, sidebarW - 0.5f, static_cast<float>(clientH_), c.sidebarSep, 1.0f);

        // 2. Sidebar: Search input
        {
            const bool active = (inlineEdit_ && inlineEditIsSearch_);
            const bool hovered = (hoverId_ == L"sb.search");
            const D2D1_COLOR_F bg = active
                ? (c.dark ? D2DColor(29, 34, 45, 1.0f) : D2DColor(255, 255, 255, 1.0f))
                : (hovered ? c.controlHover : c.controlBg);
            const D2D1_COLOR_F border = active ? c.accent : c.controlBorder;
            const float sw = searchBoxRect_.right - searchBoxRect_.left;
            const float sh = searchBoxRect_.bottom - searchBoxRect_.top;
            canvas_.FillRoundedRect(searchBoxRect_.left, searchBoxRect_.top, sw, sh, DipF(9.0f), bg, border, active ? 1.5f : 1.0f);
            canvas_.DrawVectorIcon(icons::IconId::Search, config_.capsule.iconPack,
                                   searchBoxRect_.left + DipF(15.0f), searchBoxRect_.top + sh * 0.5f,
                                   DipF(13.0f), active ? c.accent : c.textMuted);
            if (!active) {
                const bool empty = searchQuery_.empty();
                const std::wstring phStr = Tr("settings.search.placeholder");
                canvas_.DrawTextBlock(empty ? phStr.c_str() : searchQuery_.c_str(),
                                      D2D1::RectF(searchBoxRect_.left + DipF(30.0f), searchBoxRect_.top,
                                                  searchBoxRect_.right - (empty ? DipF(10.0f) : DipF(28.0f)), searchBoxRect_.bottom),
                                      empty ? c.textMuted : c.textPrimary,
                                      DipF(12.2f * scale), DWRITE_FONT_WEIGHT_REGULAR,
                                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            if (!searchQuery_.empty()) {
                const bool ch = (hoverId_ == L"sb.searchClear");
                if (ch) {
                    canvas_.FillRoundedRect(searchClearRect_.left, searchClearRect_.top,
                                            searchClearRect_.right - searchClearRect_.left,
                                            searchClearRect_.bottom - searchClearRect_.top,
                                            DipF(6.0f), c.controlHover);
                }
                canvas_.DrawVectorIcon(icons::IconId::Close, config_.capsule.iconPack,
                                       (searchClearRect_.left + searchClearRect_.right) * 0.5f,
                                       (searchClearRect_.top + searchClearRect_.bottom) * 0.5f,
                                       DipF(11.0f), c.textMuted);
            }
        }

        // 3. Sidebar: 6 navigation tabs with vector icons
        const bool inSearch = !searchQuery_.empty();
        for (size_t i = 0; i < kTabs.size(); ++i) {
            if (i > 0 && kTabs[i].group != kTabs[i - 1].group) {
                const float sepY = navRects_[i].top - DipF(8.0f);
                canvas_.DrawLine(DipF(20.0f), sepY, sidebarW - DipF(20.0f), sepY, c.sidebarSep, 1.0f);
            }
            const auto& nr = navRects_[i];
            const bool active = (!inSearch && page_ == static_cast<int>(i));
            const bool hovered = (hoverId_ == (L"nav." + std::to_wstring(i)));
            const float nw = nr.right - nr.left;
            const float nh = nr.bottom - nr.top;
            if (active) {
                canvas_.FillRoundedRect(nr.left, nr.top, nw, nh, DipF(9.0f),
                                        c.dark ? D2DColor(255, 255, 255, 0.085f) : D2DColor(255, 255, 255, 0.90f),
                                        c.dark ? D2DColor(255, 255, 255, 0.05f) : D2DColor(15, 23, 42, 0.06f), 1.0f);
                // Fluent 2 left accent pill bar
                canvas_.FillRoundedRect(nr.left + DipF(3.0f), nr.top + DipF(9.0f), DipF(3.0f), nh - DipF(18.0f),
                                        DipF(1.5f), c.accent);
            } else if (hovered) {
                canvas_.FillRoundedRect(nr.left, nr.top, nw, nh, DipF(9.0f), c.rowHover);
            }
            const D2D1_COLOR_F icCol = active ? c.accent : c.textSecondary;
            const D2D1_COLOR_F txCol = active ? c.textPrimary : c.textSecondary;
            canvas_.DrawVectorIcon(kTabs[i].icon, config_.capsule.iconPack,
                                   nr.left + DipF(20.0f), nr.top + nh * 0.5f, DipF(15.0f), icCol, active);
            canvas_.DrawTextBlock(Tr(kTabs[i].titleKey).c_str(),
                                  D2D1::RectF(nr.left + DipF(36.0f), nr.top, nr.right - DipF(8.0f), nr.bottom),
                                  txCol, DipF(13.0f * scale),
                                  active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        // 4. Sidebar footer: clean divider + optional update CTA + event/error status + version
        const float sbPad = DipF(14.0f);
        canvas_.DrawLine(sbPad, sidebarFooterSepY_, sidebarW - sbPad, sidebarFooterSepY_, c.sidebarSep, 1.0f);
        if (HasSidebarUpdateButton()) {
            const std::wstring verW(updateState_.release.version.begin(), updateState_.release.version.end());
            const std::wstring updLbl = TrFmt("settings.gen.update_to_ver", {{"version", verW}});
            DrawButtonTile(sidebarUpdateRect_, updLbl.c_str(), true, icons::IconId::Download,
                           true, true, hoverId_ == L"sb.update", pressedId_ == L"sb.update", c);
        }
        if (!statusText_.empty()) {
            const bool isError = statusIsError_;
            const D2D1_COLOR_F dotCol = isError ? c.critical : c.good;
            const float dotCy = (statusRect_.top + statusRect_.bottom) * 0.5f;
            canvas_.FillCircle(statusRect_.left + DipF(4.0f), dotCy, DipF(3.0f), dotCol);
            canvas_.DrawTextBlock(statusText_.c_str(),
                                  D2D1::RectF(statusRect_.left + DipF(13.0f), statusRect_.top, statusRect_.right, statusRect_.bottom),
                                  isError ? c.critical : c.textSecondary, DipF(11.0f * scale),
                                  DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING,
                                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        const std::wstring verText = std::wstring(L"Tamado v") + kAppVersion +
                                     (IsPortableMode() ? L" · Portable" : L"");
        canvas_.DrawTextBlock(verText.c_str(), versionRect_, c.textMuted, DipF(10.8f * scale),
                              DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING,
                              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // 5. Right header (Tab Title + subtle Reset Section action + Subtitle, or Search Summary)
        {
            const float bodyW = static_cast<float>(clientW_) - sidebarW;
            const float cardW = std::min(DipF(kContentMaxWidthDip), std::max(DipF(320.0f), bodyW - DipF(48.0f)));
            const float headX = sidebarW + (bodyW - cardW) * 0.5f;
            const int foundCnt = inSearch ? SearchResultCount() : 0;
            const std::wstring headTitle = inSearch
                ? TrFmt("settings.search.header", {{"query", searchQuery_}})
                : Tr(kTabs[static_cast<size_t>(page_)].titleKey);
            const std::wstring headSub = inSearch
                ? (foundCnt > 0
                    ? TrPlural("settings.search.found", foundCnt)
                    : Tr("settings.search.empty_hint"))
                : Tr(kTabs[static_cast<size_t>(page_)].subtitleKey);
            const float titleRight = inSearch ? (headX + cardW) : std::max(headX + DipF(120.0f), resetBtnRect_.left - DipF(12.0f));
            canvas_.DrawTextBlock(headTitle.c_str(), D2D1::RectF(headX, DipF(12.0f), titleRight, DipF(40.0f)),
                                  c.textPrimary, DipF(19.5f * scale), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (!inSearch) {
                const bool rHov = (hoverId_ == L"sb.reset");
                const bool rDown = (pressedId_ == L"sb.reset");
                const float rw = resetBtnRect_.right - resetBtnRect_.left;
                const float rh = resetBtnRect_.bottom - resetBtnRect_.top;
                if (rHov || rDown) {
                    canvas_.FillRoundedRect(resetBtnRect_.left, resetBtnRect_.top, rw, rh, DipF(8.0f),
                                            rDown ? c.controlBg : c.controlHover);
                }
                const D2D1_COLOR_F rCol = (rHov || rDown) ? c.textPrimary : c.textMuted;
                const float rCy = resetBtnRect_.top + rh * 0.5f;
                const float icS = DipF(12.5f);
                const std::wstring resetStr = Tr("settings.reset_section");
                const float txW = canvas_.MeasureText(resetStr.c_str(), DipF(11.5f * scale), DWRITE_FONT_WEIGHT_MEDIUM);
                const float totalContentW = icS + DipF(6.0f) + txW;
                const float sx = resetBtnRect_.left + std::max(DipF(6.0f), (rw - totalContentW) * 0.5f);
                canvas_.DrawVectorIcon(icons::IconId::Refresh, config_.capsule.iconPack,
                                       sx + icS * 0.5f, rCy, icS, rCol);
                canvas_.DrawTextBlock(resetStr.c_str(),
                                      D2D1::RectF(sx + icS + DipF(6.0f), resetBtnRect_.top, resetBtnRect_.right - DipF(4.0f), resetBtnRect_.bottom),
                                      rCol, DipF(11.5f * scale), DWRITE_FONT_WEIGHT_MEDIUM,
                                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            canvas_.DrawTextBlock(headSub.c_str(), D2D1::RectF(headX, DipF(40.0f), headX + cardW, DipF(58.0f)),
                                  c.textMuted, DipF(11.6f * scale), DWRITE_FONT_WEIGHT_REGULAR,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        // 6. Scrollable content area (clipped to scrollViewport_)
        canvas_.PushClip(scrollViewport_.left, scrollViewport_.top,
                         scrollViewport_.right - scrollViewport_.left,
                         scrollViewport_.bottom - scrollViewport_.top);

        if (groups_.empty() && inSearch) {
            const float cx = (scrollViewport_.left + scrollViewport_.right) * 0.5f;
            const float cy = scrollViewport_.top + DipF(120.0f);
            canvas_.DrawVectorIcon(icons::IconId::Search, config_.capsule.iconPack, cx, cy - DipF(18.0f), DipF(28.0f), c.textMuted);
            canvas_.DrawTextBlock(Tr("settings.search.empty_title").c_str(),
                                  D2D1::RectF(scrollViewport_.left + DipF(24.0f), cy + DipF(6.0f), scrollViewport_.right - DipF(24.0f), cy + DipF(30.0f)),
                                  c.textSecondary, DipF(14.0f * scale), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        for (const auto& g : groups_) {
            const auto cardSr = ToScreenRect(g.cardRect);
            if (!g.title.empty()) {
                const auto hr = ToScreenRect(g.headerRect);
                if (hr.bottom >= scrollViewport_.top && hr.top <= scrollViewport_.bottom) {
                    const bool jumpHover = (g.jumpPage >= 0 && hoverId_ == (L"jump." + std::to_wstring(g.jumpPage)));
                    const std::wstring titleStr = g.jumpPage >= 0 ? (g.title + L"  →") : g.title;
                    canvas_.DrawTextBlock(titleStr.c_str(), hr,
                                          jumpHover ? c.accent : c.textMuted,
                                          DipF(10.8f * scale), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }
            }

            if (cardSr.bottom < scrollViewport_.top - DipF(10.0f) || cardSr.top > scrollViewport_.bottom + DipF(10.0f)) {
                continue;
            }

            // Group Card Container (macOS Inset Group)
            const bool isOnlyPreview = (g.rows.size() == 1 && g.rows[0].kind == RowKind::PreviewScene);
            if (!isOnlyPreview) {
                canvas_.FillRoundedRect(cardSr.left, cardSr.top,
                                        cardSr.right - cardSr.left, cardSr.bottom - cardSr.top,
                                        DipF(12.0f), c.cardBg, c.cardBorder, 1.0f);
            }

            const float padX = DipF(16.0f);
            const float padV = DipF(9.5f);

            for (size_t ri = 0; ri < g.rows.size(); ++ri) {
                const auto& r = g.rows[ri];
                const auto rr = ToScreenRect(r.rowRect);
                if (ri > 0) {
                    canvas_.DrawLine(rr.left + padX, rr.top, rr.right - padX, rr.top, c.rowSep, 1.0f);
                }
                if (rr.bottom < scrollViewport_.top - DipF(10.0f) || rr.top > scrollViewport_.bottom + DipF(10.0f)) {
                    continue;
                }

                const float innerL = rr.left + padX;
                const float innerR = rr.right - padX;
                const D2D1_COLOR_F tCol = r.enabled ? c.textPrimary : c.textDisabled;
                const D2D1_COLOR_F sCol = r.enabled ? c.textMuted : c.textDisabled;

                if (r.kind == RowKind::PreviewScene) {
                    DrawPreviewScene(rr, c);
                } else if (r.kind == RowKind::Toggle) {
                    const bool hov = (hoverId_ == r.key && r.enabled);
                    if (hov) {
                        const float rad = (g.rows.size() == 1) ? DipF(12.0f) : DipF(6.0f);
                        canvas_.FillRoundedRect(rr.left + DipF(2.0f), rr.top + DipF(1.0f),
                                                rr.right - rr.left - DipF(4.0f), rr.bottom - rr.top - DipF(2.0f),
                                                rad, c.rowHover);
                    }
                    float tx = innerL;
                    if (!r.aiProviderIcon.empty()) {
                        canvas_.DrawAiProviderIcon(r.aiProviderIcon.c_str(), tx + DipF(9.0f), (rr.top + rr.bottom) * 0.5f,
                                                   DipF(16.0f), tCol, true, true, c.dark);
                        tx += DipF(26.0f);
                    } else if (r.hasLeadingIcon) {
                        canvas_.DrawVectorIcon(r.leadingIcon, config_.capsule.iconPack, tx + DipF(9.0f),
                                               (rr.top + rr.bottom) * 0.5f, DipF(15.0f), tCol);
                        tx += DipF(26.0f);
                    }
                    const auto cr = ToScreenRect(r.controlRect);
                    const float textR = cr.left - DipF(12.0f);
                    if (r.subtitle.empty()) {
                        canvas_.DrawTextBlock(r.title.c_str(), D2D1::RectF(tx, rr.top, textR, rr.bottom),
                                              tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    } else {
                        const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textR - tx, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        canvas_.DrawWrappedText(r.title.c_str(), D2D1::RectF(tx, rr.top + padV, textR, rr.top + padV + tH + DipF(2.0f)),
                                                tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(tx, rr.top + padV + tH + DipF(3.0f), textR, rr.bottom - DipF(4.0f)),
                                                sCol, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                    }
                    DrawToggle(cr, r.toggleValue, hov, r.enabled, c);
                } else if (r.kind == RowKind::Segmented) {
                    const auto cr = ToScreenRect(r.controlRect);
                    const bool stacked = (cr.left <= innerL + DipF(4.0f));
                    const float textR = stacked ? innerR : (cr.left - DipF(12.0f));
                    if (r.subtitle.empty() && !stacked) {
                        canvas_.DrawTextBlock(r.title.c_str(), D2D1::RectF(innerL, rr.top, textR, rr.bottom),
                                              tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    } else {
                        const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textR - innerL, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        canvas_.DrawWrappedText(r.title.c_str(), D2D1::RectF(innerL, rr.top + padV, textR, rr.top + padV + tH + DipF(2.0f)),
                                                tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        if (!r.subtitle.empty()) {
                            canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(innerL, rr.top + padV + tH + DipF(3.0f), textR, rr.bottom - DipF(4.0f)),
                                                    sCol, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                        }
                    }
                    D2D1_COLOR_F trk = c.segTrack;
                    if (!r.enabled) trk.a *= 0.45f;
                    canvas_.FillRoundedRect(cr.left, cr.top, cr.right - cr.left, cr.bottom - cr.top, DipF(8.5f), trk, c.controlBorder, 0.8f);
                    for (size_t i = 0; i < r.subRects.size() && i < r.options.size(); ++i) {
                        const auto sr = ToScreenRect(r.subRects[i]);
                        const bool act = (static_cast<int>(i) == r.selectedIndex);
                        const bool hov = (hoverId_ == (r.key + L".s" + std::to_wstring(i)) && r.enabled);
                        if (act) {
                            D2D1_COLOR_F pill = c.segActive;
                            if (!r.enabled) pill.a *= 0.5f;
                            canvas_.FillRoundedRect(sr.left, sr.top, sr.right - sr.left, sr.bottom - sr.top,
                                                    DipF(6.5f), pill, c.segActiveBorder, 1.0f);
                        } else if (hov) {
                            canvas_.FillRoundedRect(sr.left, sr.top, sr.right - sr.left, sr.bottom - sr.top,
                                                    DipF(6.5f), c.rowHover);
                        }
                        const D2D1_COLOR_F fg = !r.enabled ? c.textDisabled
                            : (act ? (c.highContrast ? c.onAccent : c.textPrimary) : c.textSecondary);
                        canvas_.DrawTextBlock(r.options[i].c_str(), sr, fg, ctrlPx,
                                              act ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    }
                } else if (r.kind == RowKind::Dropdown) {
                    const auto cr = ToScreenRect(r.controlRect);
                    const float textR = cr.left - DipF(12.0f);
                    if (r.subtitle.empty()) {
                        canvas_.DrawTextBlock(r.title.c_str(), D2D1::RectF(innerL, rr.top, textR, rr.bottom),
                                              tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    } else {
                        const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textR - innerL, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        canvas_.DrawWrappedText(r.title.c_str(), D2D1::RectF(innerL, rr.top + padV, textR, rr.top + padV + tH + DipF(2.0f)),
                                                tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(innerL, rr.top + padV + tH + DipF(3.0f), textR, rr.bottom - DipF(4.0f)),
                                                sCol, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                    }
                    DrawDropdownButton(cr,
                                       (r.selectedIndex >= 0 && r.selectedIndex < static_cast<int>(r.options.size()))
                                           ? r.options[static_cast<size_t>(r.selectedIndex)].c_str() : L"",
                                       r.enabled, hoverId_ == (r.key + L".dd"),
                                       dropdown_.active && dropdown_.key == r.key, c);
                } else if (r.kind == RowKind::AccentSwatches) {
                    const auto cr = ToScreenRect(r.controlRect);
                    const bool stacked = (cr.left <= innerL + DipF(4.0f));
                    const float textR = stacked ? innerR : (cr.left - DipF(12.0f));
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), textR - innerL, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    canvas_.DrawWrappedText(r.title.c_str(), D2D1::RectF(innerL, rr.top + padV, textR, rr.top + padV + tH + DipF(2.0f)),
                                            tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    if (!r.subtitle.empty()) {
                        canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(innerL, rr.top + padV + tH + DipF(3.0f), textR, rr.bottom - DipF(4.0f)),
                                                sCol, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                    }
                    for (size_t i = 0; i < kAccentSwatches.size() && i < r.subRects.size(); ++i) {
                        const auto sr = ToScreenRect(r.subRects[i]);
                        const float cx = (sr.left + sr.right) * 0.5f;
                        const float cy = (sr.top + sr.bottom) * 0.5f;
                        const float rad = (sr.right - sr.left) * 0.5f;
                        const COLORREF colRef = ResolveAccent(kAccentSwatches[i].preset, c.dark, config_.appearance.customAccentRgb);
                        const D2D1_COLOR_F fill = D2DFromColorRef(colRef, 1.0f);
                        const bool selected = (config_.appearance.accent == kAccentSwatches[i].preset);
                        const bool hov = (hoverId_ == (r.key + L".sw" + std::to_wstring(i)));
                        if (selected) {
                            canvas_.FillCircle(cx, cy, rad + DipF(2.2f), D2D1::ColorF(0, 0, 0, 0), fill, DipF(1.8f));
                            canvas_.FillCircle(cx, cy, rad - DipF(1.5f), fill);
                            const D2D1_COLOR_F chkCol = design::IsColorLight(colRef)
                                ? D2DColor(18, 22, 30, 0.95f) : D2DColor(255, 255, 255, 0.96f);
                            canvas_.DrawVectorIcon(icons::IconId::Check, config_.capsule.iconPack, cx, cy, DipF(10.0f), chkCol);
                        } else {
                            canvas_.FillCircle(cx, cy, hov ? (rad + DipF(0.8f)) : rad, fill,
                                               c.dark ? D2DColor(255, 255, 255, 0.14f) : D2DColor(15, 23, 42, 0.14f), 1.0f);
                        }
                    }
                    if (r.subRects.size() > kAccentSwatches.size()) {
                        const auto custR = ToScreenRect(r.subRects.back());
                        const bool sel = (config_.appearance.accent == AccentPreset::Custom);
                        const bool hov = (hoverId_ == (r.key + L".custom"));
                        const D2D1_COLOR_F custFill = D2DFromColorRef(RgbHexToColorRef(config_.appearance.customAccentRgb), 1.0f);
                        canvas_.FillRoundedRect(custR.left, custR.top, custR.right - custR.left, custR.bottom - custR.top,
                                                DipF(13.0f), sel ? c.accentSoft : (hov ? c.controlHover : c.controlBg),
                                                sel ? c.accent : c.controlBorder, sel ? 1.4f : 1.0f);
                        canvas_.FillCircle(custR.left + DipF(12.0f), (custR.top + custR.bottom) * 0.5f, DipF(5.5f), custFill);
                        canvas_.DrawTextBlock(Tr("settings.accent.custom").c_str(), D2D1::RectF(custR.left + DipF(21.0f), custR.top, custR.right - DipF(5.0f), custR.bottom),
                                              sel ? c.textPrimary : c.textSecondary, DipF(11.0f * scale),
                                              DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING,
                                              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    }
                } else if (r.kind == RowKind::Slider) {
                    const float valW = DipF(54.0f);
                    const float titleRight = (r.sliderShowReset && !r.subRects.empty())
                        ? (ToScreenRect(r.subRects[0]).left - DipF(10.0f))
                        : (innerR - valW - DipF(10.0f));
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), std::max(DipF(60.0f), titleRight - innerL), titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    canvas_.DrawWrappedText(r.title.c_str(), D2D1::RectF(innerL, rr.top + padV, titleRight, rr.top + padV + tH + DipF(2.0f)),
                                            tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    const std::wstring valStr = std::to_wstring(r.sliderValue) + r.sliderUnit;
                    canvas_.DrawTextBlock(valStr.c_str(), D2D1::RectF(innerR - valW, rr.top + padV - DipF(1.0f), innerR, rr.top + padV + tH + DipF(2.0f)),
                                          r.enabled ? c.textPrimary : c.textDisabled, DipF(13.0f * scale),
                                          DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING,
                                          DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, false, true);
                    if (r.sliderShowReset && !r.subRects.empty()) {
                        const auto br = ToScreenRect(r.subRects[0]);
                        const bool hov = (hoverId_ == (r.key + L".reset"));
                        canvas_.FillRoundedRect(br.left, br.top, br.right - br.left, br.bottom - br.top,
                                                DipF(6.0f), hov ? c.controlHover : c.controlBg, c.controlBorder, 1.0f);
                        canvas_.DrawTextBlock(r.sliderResetLabel.c_str(), br, c.textSecondary, DipF(10.8f * scale),
                                              DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER,
                                              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    }
                    const auto tr = ToScreenRect(r.controlRect);
                    const bool activeSl = (draggingSliderKey_ == r.key) || (hoverSliderKey_ == r.key && r.enabled);
                    const float trackH = activeSl ? DipF(6.0f) : DipF(4.5f);
                    const float padCap = DipF(7.0f);
                    const float tx0 = tr.left + padCap;
                    const float tx1 = tr.right - padCap;
                    const float tw = std::max(1.0f, tx1 - tx0);
                    const float cy = (tr.top + tr.bottom) * 0.5f;
                    const float frac = (r.sliderMax > r.sliderMin)
                        ? std::clamp(static_cast<float>(r.sliderValue - r.sliderMin) / static_cast<float>(r.sliderMax - r.sliderMin), 0.0f, 1.0f)
                        : 0.0f;
                    D2D1_COLOR_F trkCol = c.controlBg;
                    D2D1_COLOR_F fillCol = c.accent;
                    if (!r.enabled) { trkCol.a *= 0.45f; fillCol.a *= 0.4f; }
                    canvas_.FillProgressBar(tx0, cy - trackH * 0.5f, tw, trackH, frac, trkCol, fillCol);
                    const float thumbX = tx0 + tw * frac;
                    const float thumbR = activeSl ? DipF(7.5f) : DipF(6.5f);
                    if (activeSl) {
                        D2D1_COLOR_F halo = c.accent;
                        halo.a = 0.22f;
                        canvas_.FillCircle(thumbX, cy, thumbR + DipF(3.5f), halo);
                    }
                    D2D1_COLOR_F knob = c.dark ? D2DColor(246, 249, 255, r.enabled ? 1.0f : 0.45f) : D2DColor(255, 255, 255, r.enabled ? 1.0f : 0.5f);
                    canvas_.FillCircle(thumbX, cy, thumbR, knob,
                                       c.dark ? D2DColor(0, 0, 0, 0.28f) : D2DColor(15, 23, 42, 0.20f), 1.0f);
                    if (!r.subtitle.empty()) {
                        canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(innerL, tr.bottom + DipF(2.0f), innerR, rr.bottom - DipF(4.0f)),
                                                sCol, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                    }
                } else if (r.kind == RowKind::BlockOrder) {
                    const float cy = (rr.top + rr.bottom) * 0.5f;
                    const D2D1_COLOR_F icCol = r.toggleValue ? c.textSecondary : c.textDisabled;
                    const D2D1_COLOR_F txCol = r.toggleValue ? c.textPrimary : c.textMuted;
                    canvas_.DrawVectorIcon(r.leadingIcon, config_.capsule.iconPack, innerL + DipF(9.0f), cy, DipF(15.0f), icCol);
                    const auto upR = ToScreenRect(r.subRects[0]);
                    const auto downR = ToScreenRect(r.subRects[1]);
                    const auto swR = ToScreenRect(r.controlRect);
                    canvas_.DrawTextBlock(r.title.c_str(), D2D1::RectF(innerL + DipF(28.0f), rr.top, upR.left - DipF(8.0f), rr.bottom),
                                          txCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    DrawIconBtn(upR, icons::IconId::ChevronUp, r.canMoveUp, hoverId_ == (r.key + L".up"), c);
                    DrawIconBtn(downR, icons::IconId::ChevronDown, r.canMoveDown, hoverId_ == (r.key + L".down"), c);
                    DrawToggle(swR, r.toggleValue, hoverId_ == (r.key + L".tog"), true, c);
                } else if (r.kind == RowKind::DeviceItem) {
                    const float cy = (rr.top + rr.bottom) * 0.5f;
                    const D2D1_COLOR_F icCol = r.deviceHidden ? c.textDisabled : c.textSecondary;
                    const D2D1_COLOR_F txCol = r.deviceHidden ? c.textMuted : c.textPrimary;
                    canvas_.DrawVectorIcon(r.leadingIcon, config_.capsule.iconPack, innerL + DipF(9.0f), cy, DipF(15.5f), icCol);
                    const auto upR = ToScreenRect(r.subRects[0]);
                    const auto downR = ToScreenRect(r.subRects[1]);
                    const auto renR = ToScreenRect(r.subRects[2]);
                    const auto hideR = ToScreenRect(r.subRects[3]);
                    const auto editR = ToScreenRect(r.subRects[4]);
                    const bool editing = inlineEdit_ && inlineEditKey_ == (r.key + L".rename");
                    if (editing) {
                        DrawTextFieldBox(editR, r.title, Tr("settings.dev.rename_ph").c_str(), true, false, c);
                    } else {
                        std::wstring disp = r.title;
                        if (r.devicePercent >= 0) disp += L"  ·  " + std::to_wstring(r.devicePercent) + L"%";
                        if (!r.deviceConnected && r.title != Tr("settings.dev.offline_unknown")) disp += Tr("settings.dev.disconnected_tag");
                        if (r.deviceHidden) disp += Tr("settings.dev.hidden_tag");
                        if (!r.subtitle.empty()) {
                            const float topPad = DipF(9.0f);
                            const float titleH = DipF(20.0f);
                            canvas_.DrawTextBlock(disp.c_str(), D2D1::RectF(innerL + DipF(28.0f), rr.top + topPad, upR.left - DipF(8.0f), rr.top + topPad + titleH),
                                                  txCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM,
                                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, true);
                            canvas_.DrawTextBlock(r.subtitle.c_str(), D2D1::RectF(innerL + DipF(28.0f), rr.top + topPad + titleH + DipF(2.0f), upR.left - DipF(8.0f), rr.bottom - DipF(6.0f)),
                                                  c.textMuted, subPx, DWRITE_FONT_WEIGHT_REGULAR,
                                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        } else {
                            canvas_.DrawTextBlock(disp.c_str(), D2D1::RectF(innerL + DipF(28.0f), rr.top, upR.left - DipF(8.0f), rr.bottom),
                                                  txCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM,
                                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true, true);
                        }
                    }
                    DrawIconBtn(upR, icons::IconId::ChevronUp, r.canMoveUp, hoverId_ == (r.key + L".up"), c);
                    DrawIconBtn(downR, icons::IconId::ChevronDown, r.canMoveDown, hoverId_ == (r.key + L".down"), c);
                    DrawIconBtn(renR, icons::IconId::Edit, true, hoverId_ == (r.key + L".rename"), c);
                    DrawButtonTile(hideR, Tr(r.deviceHidden ? "common.restore" : "common.hide").c_str(), false, icons::IconId::EyeOff,
                                   false, true, hoverId_ == (r.key + L".hide"), pressedId_ == (r.key + L".hide"), c);
                    if (r.subRects.size() >= 6) {
                        DrawIconBtn(ToScreenRect(r.subRects[5]), icons::IconId::Trash, true,
                                    hoverId_ == (r.key + L".del"), c, true);
                    }
                } else if (r.kind == RowKind::CapsuleSlot) {
                    const auto& slot = config_.capsule.quickActions[static_cast<size_t>(r.slotIndex)];
                    const auto cr = ToScreenRect(r.controlRect);
                    const float topMidY = rr.top + DipF(23.0f);
                    const std::wstring kindLbl = Tr(slot.kind == CapsuleActionKind::Handy ? "settings.cap.slot_handy"
                        : slot.kind == CapsuleActionKind::CustomCommand ? "settings.cap.slot_custom" : "settings.cap.slot_hidden");
                    canvas_.DrawTextBlock(r.title.c_str(), D2D1::RectF(innerL, rr.top, cr.left - DipF(10.0f), rr.top + DipF(46.0f)),
                                          c.textPrimary, titlePx, DWRITE_FONT_WEIGHT_MEDIUM,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    DrawDropdownButton(cr, kindLbl.c_str(), true, hoverId_ == (r.key + L".dd"),
                                       dropdown_.active && dropdown_.key == r.key, c);
                    if (slot.kind == CapsuleActionKind::Handy) {
                        const bool found = !FindHandyExecutable(slot.command).empty();
                        const float subY = rr.top + DipF(46.0f);
                        const std::wstring st = Tr(found ? "settings.cap.handy_found" : "settings.cap.handy_missing");
                        float rightLim = innerR;
                        if (!r.subRects.empty()) {
                            rightLim = ToScreenRect(r.subRects.back()).left - DipF(8.0f);
                        }
                        canvas_.DrawTextBlock(st.c_str(), D2D1::RectF(innerL, subY, rightLim, subY + DipF(30.0f)),
                                              found ? c.good : c.textMuted, subPx, DWRITE_FONT_WEIGHT_REGULAR,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        if (!r.subRects.empty()) {
                            DrawButtonTile(ToScreenRect(r.subRects[0]), Tr("settings.cap.handy_path_btn").c_str(), false, icons::IconId::AppFolder,
                                           false, true, hoverId_ == (r.key + L".handyPath"),
                                           pressedId_ == (r.key + L".handyPath"), c);
                        }
                        if (!found && r.subRects.size() >= 2) {
                            DrawButtonTile(ToScreenRect(r.subRects[1]), Tr("settings.cap.handy_install_btn").c_str(), false, icons::IconId::Download,
                                           false, true, hoverId_ == (r.key + L".installHandy"),
                                           pressedId_ == (r.key + L".installHandy"), c);
                        }
                    } else if (slot.kind == CapsuleActionKind::CustomCommand && r.subRects.size() >= 3) {
                        const auto pR = ToScreenRect(r.subRects[0]);
                        const auto bR = ToScreenRect(r.subRects[1]);
                        const auto aR = ToScreenRect(r.subRects[2]);
                        canvas_.DrawTextBlock(Tr("settings.pop.field_program").c_str(), D2D1::RectF(innerL, pR.top, pR.left - DipF(6.0f), pR.bottom),
                                              c.textMuted, subPx, DWRITE_FONT_WEIGHT_REGULAR,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        DrawTextFieldBox(pR, slot.command, Tr("settings.pop.field_program_ph").c_str(),
                                         inlineEdit_ && inlineEditKey_ == (r.key + L".cmd"),
                                         hoverId_ == (r.key + L".cmd"), c);
                        DrawButtonTile(bR, Tr("common.browse").c_str(), false, icons::IconId::AppFolder, false, true,
                                       hoverId_ == (r.key + L".browse"), pressedId_ == (r.key + L".browse"), c);
                        canvas_.DrawTextBlock(Tr("settings.pop.field_args").c_str(), D2D1::RectF(innerL, aR.top, aR.left - DipF(6.0f), aR.bottom),
                                              c.textMuted, subPx, DWRITE_FONT_WEIGHT_REGULAR,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        DrawTextFieldBox(aR, slot.arguments, Tr("settings.pop.field_args_ph_ex").c_str(),
                                         inlineEdit_ && inlineEditKey_ == (r.key + L".args"),
                                         hoverId_ == (r.key + L".args"), c);
                    }
                    (void)topMidY;
                } else if (r.kind == RowKind::QuickSlot) {
                    const auto& slot = config_.quickSlots[static_cast<size_t>(r.slotIndex)];
                    const bool slotActive = slot.enabled && (slot.type != QuickActionType::None);
                    const auto cr = ToScreenRect(r.controlRect);
                    const float topMidY = rr.top + DipF(23.0f);
                    // Preview icon tile on the left
                    const D2D1_RECT_F icTile = D2D1::RectF(innerL, topMidY - DipF(13.0f), innerL + DipF(26.0f), topMidY + DipF(13.0f));
                    D2D1_COLOR_F tileBg = c.controlBg;
                    if (!slotActive) tileBg.a *= 0.55f;
                    canvas_.FillRoundedRect(icTile.left, icTile.top, DipF(26.0f), DipF(26.0f), DipF(7.0f), tileBg, c.controlBorder, 0.8f);
                    const bool drewExe = slotActive && (slot.type == QuickActionType::CustomApp && slot.useExeIcon && !slot.target.empty()) &&
                        canvas_.DrawExeIcon(slot.target, icTile.left + DipF(13.0f), topMidY, DipF(16.0f));
                    if (!drewExe) {
                        canvas_.DrawVectorIcon(QuickActionPreviewIcon(slot), config_.capsule.iconPack,
                                               icTile.left + DipF(13.0f), topMidY, DipF(14.0f),
                                               slotActive ? c.textPrimary : c.textDisabled);
                    }
                    canvas_.DrawTextBlock(r.title.c_str(), D2D1::RectF(innerL + DipF(36.0f), rr.top, cr.left - DipF(10.0f), rr.top + DipF(46.0f)),
                                          slotActive ? c.textPrimary : c.textMuted, titlePx, DWRITE_FONT_WEIGHT_MEDIUM,
                                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    const int curIdx = QuickActionChoiceIndex(slot.type);
                    DrawDropdownButton(cr, Tr(kQuickActionChoices[static_cast<size_t>(curIdx)].labelKey).c_str(), slotActive || slot.type == QuickActionType::None,
                                       hoverId_ == (r.key + L".dd"), dropdown_.active && dropdown_.key == r.key, c);
                    if (!r.subRects.empty()) {
                        const bool canToggle = (slot.type != QuickActionType::None);
                        DrawToggle(ToScreenRect(r.subRects[0]), slotActive, hoverId_ == (r.key + L".tog"), canToggle, c);
                    }

                    if (slot.enabled && slot.type == QuickActionType::CustomApp && r.subRects.size() >= 6) {
                        const auto nR = ToScreenRect(r.subRects[1]);
                        const auto pR = ToScreenRect(r.subRects[2]);
                        const auto bR = ToScreenRect(r.subRects[3]);
                        const auto aR = ToScreenRect(r.subRects[4]);
                        const auto swR = ToScreenRect(r.subRects[5]);

                        canvas_.DrawTextBlock(Tr("settings.pop.field_name").c_str(), D2D1::RectF(innerL, nR.top, nR.left - DipF(6.0f), nR.bottom),
                                              c.textMuted, subPx, DWRITE_FONT_WEIGHT_REGULAR,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        DrawTextFieldBox(nR, slot.label, Tr("settings.pop.field_name_ph").c_str(),
                                         inlineEdit_ && inlineEditKey_ == (r.key + L".name"),
                                         hoverId_ == (r.key + L".name"), c);

                        canvas_.DrawTextBlock(Tr("settings.pop.field_program").c_str(), D2D1::RectF(innerL, pR.top, pR.left - DipF(6.0f), pR.bottom),
                                              c.textMuted, subPx, DWRITE_FONT_WEIGHT_REGULAR,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        DrawTextFieldBox(pR, slot.target, Tr("settings.pop.field_program_ph").c_str(),
                                         inlineEdit_ && inlineEditKey_ == (r.key + L".path"),
                                         hoverId_ == (r.key + L".path"), c);
                        DrawButtonTile(bR, Tr("common.browse").c_str(), false, icons::IconId::AppFolder, false, true,
                                       hoverId_ == (r.key + L".browse"), pressedId_ == (r.key + L".browse"), c);

                        canvas_.DrawTextBlock(Tr("settings.pop.field_args").c_str(), D2D1::RectF(innerL, aR.top, aR.left - DipF(6.0f), aR.bottom),
                                              c.textMuted, subPx, DWRITE_FONT_WEIGHT_REGULAR,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        DrawTextFieldBox(aR, slot.arguments, Tr("common.optional").c_str(),
                                         inlineEdit_ && inlineEditKey_ == (r.key + L".args"),
                                         hoverId_ == (r.key + L".args"), c);

                        canvas_.DrawTextBlock(Tr("settings.pop.exe_icon").c_str(), D2D1::RectF(innerL, swR.top, swR.left - DipF(8.0f), swR.bottom),
                                              c.textSecondary, subPx, DWRITE_FONT_WEIGHT_MEDIUM,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        DrawToggle(swR, slot.useExeIcon, hoverId_ == (r.key + L".exeIcon"), true, c);

                        const auto userIcons = icons::UserSelectableIcons();
                        const icons::IconId activeIc = icons::IconIdFromKey(slot.iconKey, icons::IconId::AppRocket);
                        for (size_t ic = 0; ic < userIcons.size() && (6 + ic) < r.subRects.size(); ++ic) {
                            const auto tr = ToScreenRect(r.subRects[6 + ic]);
                            const bool sel = (!slot.useExeIcon && userIcons[ic] == activeIc);
                            const bool hov = (hoverId_ == (r.key + L".ic" + std::to_wstring(ic)));
                            canvas_.FillRoundedRect(tr.left, tr.top, tr.right - tr.left, tr.bottom - tr.top, DipF(7.0f),
                                                    sel ? c.accentSoft : (hov ? c.controlHover : c.controlBg),
                                                    sel ? c.accent : D2D1::ColorF(0, 0, 0, 0), sel ? 1.2f : 0.0f);
                            canvas_.DrawVectorIcon(userIcons[ic], config_.capsule.iconPack,
                                                   (tr.left + tr.right) * 0.5f, (tr.top + tr.bottom) * 0.5f,
                                                   DipF(14.0f), sel ? c.accent : c.textSecondary, sel);
                        }
                    }
                } else if (r.kind == RowKind::ActionButtons) {
                    if (!r.title.empty()) {
                        const float dotIndent = (r.statusDot > 0) ? DipF(15.0f) : 0.0f;
                        const float tW = std::max(DipF(60.0f), (innerR - innerL) - dotIndent);
                        const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), tW, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        if (r.statusDot > 0) {
                            const D2D1_COLOR_F dotCol = (r.statusDot == 1) ? c.good : c.textMuted;
                            canvas_.FillCircle(innerL + DipF(4.5f), rr.top + padV + titlePx * 0.72f, DipF(3.8f), dotCol);
                        }
                        canvas_.DrawWrappedText(r.title.c_str(),
                                                D2D1::RectF(innerL + dotIndent, rr.top + padV, innerR, rr.top + padV + tH + DipF(2.0f)),
                                                tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        if (!r.subtitle.empty()) {
                            const float subTop = rr.top + padV + tH + DipF(4.0f);
                            const float subBottom = r.subRects.empty()
                                ? (rr.bottom - DipF(4.0f))
                                : (ToScreenRect(r.subRects.front()).top - DipF(6.0f));
                            canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(innerL, subTop, innerR, subBottom),
                                                    sCol, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                        }
                    }
                    for (size_t i = 0; i < r.buttons.size() && i < r.subRects.size(); ++i) {
                        const auto& b = r.buttons[i];
                        DrawButtonTile(ToScreenRect(r.subRects[i]), b.label.c_str(), b.hasIcon, b.icon,
                                       b.primary, b.enabled, hoverId_ == b.id, pressedId_ == b.id, c);
                    }
                    if (r.title.empty() && !r.subtitle.empty() && !r.subRects.empty()) {
                        const float subTop = ToScreenRect(r.subRects.back()).bottom + DipF(8.0f);
                        canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(innerL, subTop, innerR, rr.bottom - DipF(4.0f)),
                                                sCol, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                    }
                } else if (r.kind == RowKind::AboutCard) {
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), innerR - innerL, DipF(15.0f * scale), DWRITE_FONT_WEIGHT_SEMI_BOLD);
                    canvas_.DrawWrappedText(r.title.c_str(), D2D1::RectF(innerL, rr.top + padV, innerR, rr.top + padV + tH + DipF(2.0f)),
                                            c.textPrimary, DipF(15.0f * scale), DWRITE_FONT_WEIGHT_SEMI_BOLD);
                    canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(innerL, rr.top + padV + tH + DipF(6.0f), innerR, rr.bottom - DipF(44.0f)),
                                            c.textSecondary, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                    for (size_t i = 0; i < r.buttons.size() && i < r.subRects.size(); ++i) {
                        const auto& b = r.buttons[i];
                        DrawButtonTile(ToScreenRect(r.subRects[i]), b.label.c_str(), b.hasIcon, b.icon,
                                       b.primary, b.enabled, hoverId_ == b.id, pressedId_ == b.id, c);
                    }
                } else if (r.kind == RowKind::InfoNotice) {
                    const float dotIndent = (r.statusDot > 0) ? DipF(15.0f) : 0.0f;
                    const float tW = std::max(DipF(60.0f), (innerR - innerL) - dotIndent);
                    const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), tW, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    if (r.statusDot > 0) {
                        const D2D1_COLOR_F dotCol = (r.statusDot == 1) ? c.good : c.textMuted;
                        canvas_.FillCircle(innerL + DipF(4.5f), rr.top + padV + titlePx * 0.72f, DipF(3.8f), dotCol);
                    }
                    const D2D1_COLOR_F noticeCol = (r.statusDot == 1) ? c.textPrimary : c.textSecondary;
                    canvas_.DrawWrappedText(r.title.c_str(),
                                            D2D1::RectF(innerL + dotIndent, rr.top + padV, innerR, rr.top + padV + tH + DipF(2.0f)),
                                            noticeCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                    if (!r.subtitle.empty()) {
                        canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(innerL, rr.top + padV + tH + DipF(4.0f), innerR, rr.bottom - DipF(4.0f)),
                                                c.textMuted, subPx, DWRITE_FONT_WEIGHT_REGULAR);
                    }
                } else if (r.kind == RowKind::Hotkey) {
                    const auto boxR = ToScreenRect(r.controlRect);
                    const float textR = boxR.left - DipF(12.0f);
                    const D2D1_COLOR_F subCol = r.subtitleIsError ? c.critical
                        : (r.subtitleIsAccent ? c.accent : sCol);
                    if (r.subtitle.empty()) {
                        canvas_.DrawTextBlock(r.title.c_str(), D2D1::RectF(innerL, rr.top, textR, rr.bottom),
                                              tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM,
                                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    } else {
                        const float tH = canvas_.MeasureWrappedTextHeight(r.title.c_str(), std::max(DipF(80.0f), textR - innerL), titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        canvas_.DrawWrappedText(r.title.c_str(), D2D1::RectF(innerL, rr.top + padV, textR, rr.top + padV + tH + DipF(2.0f)),
                                                tCol, titlePx, DWRITE_FONT_WEIGHT_MEDIUM);
                        canvas_.DrawWrappedText(r.subtitle.c_str(), D2D1::RectF(innerL, rr.top + padV + tH + DipF(3.0f), textR, rr.bottom - DipF(4.0f)),
                                                subCol, subPx, r.subtitleIsError ? DWRITE_FONT_WEIGHT_MEDIUM : DWRITE_FONT_WEIGHT_REGULAR);
                    }

                    const bool boxHov = (hoverId_ == (r.key + L".hk"));
                    const bool boxDown = (pressedId_ == (r.key + L".hk"));
                    D2D1_COLOR_F bg = r.hotkeyRecording ? c.accentSoft
                        : (boxDown ? c.controlPress : (boxHov ? c.controlHover : c.controlBg));
                    D2D1_COLOR_F border = r.hotkeyRecording ? c.accent
                        : (r.hotkeyConflict ? c.critical : c.controlBorder);
                    const float borderW = (r.hotkeyRecording || r.hotkeyConflict) ? 1.4f : 1.0f;
                    canvas_.FillRoundedRect(boxR.left, boxR.top, boxR.right - boxR.left, boxR.bottom - boxR.top,
                                            DipF(8.0f), bg, border, borderW);
                    const D2D1_COLOR_F valCol = r.hotkeyRecording ? c.accent
                        : (r.hotkeyConflict ? c.critical : (r.hotkeyHasValue ? c.textPrimary : c.textMuted));
                    canvas_.DrawTextBlock(r.hotkeyDisplay.c_str(),
                                          D2D1::RectF(boxR.left + DipF(8.0f), boxR.top, boxR.right - DipF(8.0f), boxR.bottom),
                                          valCol, DipF(11.8f * scale),
                                          (r.hotkeyHasValue || r.hotkeyRecording) ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_REGULAR,
                                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                    if (!r.subRects.empty()) {
                        const auto clrR = ToScreenRect(r.subRects[0]);
                        const bool canClear = r.hotkeyHasValue || r.hotkeyRecording;
                        DrawIconBtn(clrR, icons::IconId::Close, canClear,
                                    canClear && hoverId_ == (r.key + L".clr"), c, false);
                    }
                }
            }
        }

        // 7. Soft edge fades on top & bottom of scroll viewport
        const float fadeH = DipF(14.0f);
        if (scrollCurrent_ > 1.0f) {
            D2D1_COLOR_F transparentBg = c.bodyBg;
            transparentBg.a = 0.0f;
            canvas_.FillVerticalGradient(scrollViewport_.left, scrollViewport_.top,
                                         scrollViewport_.right - scrollViewport_.left, fadeH,
                                         c.bodyBg, transparentBg);
        }
        if (maxScroll_ - scrollCurrent_ > 1.0f) {
            D2D1_COLOR_F transparentBg = c.bodyBg;
            transparentBg.a = 0.0f;
            canvas_.FillVerticalGradient(scrollViewport_.left, scrollViewport_.bottom - fadeH,
                                         scrollViewport_.right - scrollViewport_.left, fadeH,
                                         transparentBg, c.bodyBg);
        }

        // 8. Auto-hiding slim scrollbar
        if (maxScroll_ > 1.0f && scrollbarAlpha_ > 0.01f) {
            const auto thumbR = ComputeScrollbarThumbRect();
            D2D1_COLOR_F sbCol = c.dark ? D2DColor(255, 255, 255, 0.28f * scrollbarAlpha_)
                                        : D2DColor(15, 23, 42, 0.28f * scrollbarAlpha_);
            if (draggingScrollbar_) sbCol.a = std::min(0.65f, sbCol.a * 1.6f);
            canvas_.FillRoundedRect(thumbR.left, thumbR.top, thumbR.right - thumbR.left, thumbR.bottom - thumbR.top,
                                    (thumbR.right - thumbR.left) * 0.5f, sbCol);
        }

        canvas_.PopClip();

        // 8b. Hardware compatibility JSON preview modal (blocks underlying hits while open)
        if (hwModal_.active) {
            hits_.clear();
            DrawHwReportModal(c);
        }

        // 9. Native floating dropdown overlay (on top of everything!)
        if (dropdown_.active) {
            DrawDropdownOverlay(c);
        }

        canvas_.EndDraw();

        // Composite live CapsuleWindow preview onto preview slot if visible
        if (capsulePreview_ && previewCapsuleVisible_ && !dropdown_.active && !hwModal_.active && canvas_.MemoryDc()) {
            const int saved = SaveDC(canvas_.MemoryDc());
            IntersectClipRect(canvas_.MemoryDc(),
                              static_cast<int>(scrollViewport_.left),
                              static_cast<int>(scrollViewport_.top),
                              static_cast<int>(scrollViewport_.right),
                              static_cast<int>(scrollViewport_.bottom));
            capsulePreview_->DrawPreview(canvas_.MemoryDc(), previewCapsuleBounds_);
            RestoreDC(canvas_.MemoryDc(), saved);
        }

        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void RebuildHwModalJsonLines() {
        hwModal_.jsonLines.clear();
        hwModal_.jsonUtf8.clear();
        if (hwModal_.previewIndex >= 0 && hwModal_.previewIndex < static_cast<int>(hwModal_.candidates.size())) {
            hwModal_.jsonUtf8 = diag::SerializeHwReportJson(
                hwModal_.candidates[static_cast<size_t>(hwModal_.previewIndex)].payload, true);
            const std::wstring wide = Utf8ToWide(hwModal_.jsonUtf8);
            size_t start = 0;
            while (start < wide.size()) {
                const size_t nl = wide.find(L'\n', start);
                std::wstring line = (nl == std::wstring::npos) ? wide.substr(start) : wide.substr(start, nl - start);
                if (!line.empty() && line.back() == L'\r') line.pop_back();
                hwModal_.jsonLines.push_back(std::move(line));
                if (nl == std::wstring::npos) break;
                start = nl + 1;
            }
        }
        hwModal_.jsonScrollY = 0.0f;
    }

    static bool CopyTextToClipboard(HWND owner, const std::wstring& text) {
        if (text.empty()) return false;
        if (!OpenClipboard(owner)) return false;
        EmptyClipboard();
        const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        bool ok = false;
        if (hMem) {
            if (void* dst = GlobalLock(hMem)) {
                std::memcpy(dst, text.c_str(), bytes);
                GlobalUnlock(hMem);
                ok = SetClipboardData(CF_UNICODETEXT, hMem) != nullptr;
            }
            if (!ok) GlobalFree(hMem);
        }
        CloseClipboard();
        return ok;
    }

    void DrawHwReportModal(const SettingsColors& c) {
        const float W = static_cast<float>(clientW_);
        const float H = static_cast<float>(clientH_);
        canvas_.FillRoundedRect(0.0f, 0.0f, W, H, 0.0f, D2DColor(0, 0, 0, c.dark ? 0.54f : 0.34f));

        const float scale = TextScale();
        const float modalW = std::min(DipF(540.0f), std::max(DipF(360.0f), W - DipF(48.0f)));
        const float pad = DipF(20.0f);
        const float innerW = modalW - pad * 2.0f;

        const std::wstring subtitleText = Tr("hwreport.modal.subtitle");
        const float subFont = DipF(11.6f * scale);
        const float subH = std::max(DipF(18.0f), canvas_.MeasureWrappedTextHeight(
            subtitleText.c_str(), innerW, subFont, DWRITE_FONT_WEIGHT_NORMAL));

        const bool hasCands = !hwModal_.loading && !hwModal_.candidates.empty();
        const float rowH = DipF(40.0f);
        const float listPad = DipF(6.0f);
        const float headerBlockH = DipF(48.0f) + subH + DipF(28.0f); // title + subtitle + label row
        const float statusH = DipF(24.0f);
        const float footerH = DipF(52.0f);

        float desiredListH = DipF(88.0f);
        if (hasCands) {
            const int visibleRows = hwModal_.showTechDetails
                ? std::clamp(static_cast<int>(hwModal_.candidates.size()), 1, 3)
                : std::clamp(static_cast<int>(hwModal_.candidates.size()), 1, 5);
            desiredListH = static_cast<float>(visibleRows) * rowH + listPad * 2.0f;
        }
        const float desiredTechH = (hwModal_.showTechDetails && hasCands) ? DipF(196.0f) : 0.0f;
        const float maxModalH = std::max(DipF(290.0f), H - DipF(36.0f));
        const float desiredModalH = headerBlockH + desiredListH + desiredTechH + statusH + footerH + DipF(8.0f);
        const float modalH = std::min(maxModalH, std::max(DipF(270.0f), desiredModalH));

        const float mx = std::round((W - modalW) * 0.5f);
        const float my = std::round((H - modalH) * 0.5f);
        const D2D1_RECT_F cardR = D2D1::RectF(mx, my, mx + modalW, my + modalH);
        hwModal_.cardRect = cardR;

        // Elevation shadow + modal surface
        canvas_.FillRoundedRect(mx - DipF(3.0f), my + DipF(6.0f), modalW + DipF(6.0f), modalH + DipF(6.0f),
                                DipF(16.0f), D2DColor(0, 0, 0, c.dark ? 0.48f : 0.18f));
        canvas_.FillRoundedRect(mx, my, modalW, modalH, DipF(14.0f), c.cardBg, c.cardBorder, 1.0f);

        const float innerL = mx + pad;
        const float innerR = mx + modalW - pad;

        // Title + Close (×) button
        const float closeSz = DipF(28.0f);
        const D2D1_RECT_F closeR = D2D1::RectF(innerR - closeSz, my + DipF(14.0f), innerR, my + DipF(14.0f) + closeSz);
        if (hoverId_ == L"hwm.close" && !hwModal_.sending) {
            canvas_.FillRoundedRect(closeR.left, closeR.top, closeSz, closeSz, DipF(7.0f), c.controlHover);
        }
        canvas_.DrawVectorIcon(icons::IconId::Close, config_.capsule.iconPack,
                               (closeR.left + closeR.right) * 0.5f, (closeR.top + closeR.bottom) * 0.5f,
                               DipF(12.5f), hwModal_.sending ? c.textDisabled : c.textSecondary);
        if (!hwModal_.sending) {
            hits_.push_back({L"hwm.close", closeR, false, L"", true, [this]() { CloseHwReportModal(); }});
        }

        canvas_.DrawTextBlock(Tr("hwreport.modal.title").c_str(),
                              D2D1::RectF(innerL, my + DipF(14.0f), closeR.left - DipF(10.0f), my + DipF(42.0f)),
                              c.textPrimary, DipF(15.6f * scale), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Privacy guarantee subtitle (full width wrapped — zero collision)
        const float subTop = my + DipF(46.0f);
        canvas_.DrawWrappedText(subtitleText.c_str(),
                                D2D1::RectF(innerL, subTop, innerR, subTop + subH + DipF(4.0f)),
                                c.textSecondary, subFont, DWRITE_FONT_WEIGHT_NORMAL);

        // Count checked unsent devices
        int selectedCount = 0;
        int unsentCount = 0;
        for (size_t i = 0; i < hwModal_.candidates.size(); ++i) {
            if (!hwModal_.candidates[i].alreadySent) {
                ++unsentCount;
                if (i < hwModal_.checked.size() && hwModal_.checked[i]) ++selectedCount;
            }
        }

        // Section label + Privacy Policy link row
        const float labelTop = subTop + subH + DipF(8.0f);
        const float labelH = DipF(20.0f);
        const std::wstring privLink = Tr("hwreport.modal.privacy_link");
        const float privFont = DipF(11.2f * scale);
        const float privW = canvas_.MeasureText(privLink.c_str(), privFont, DWRITE_FONT_WEIGHT_MEDIUM) + DipF(6.0f);
        const D2D1_RECT_F privR = D2D1::RectF(innerR - privW, labelTop, innerR, labelTop + labelH);
        const std::wstring listCaption = hasCands
            ? TrFmt("hwreport.modal.devices_caption", {{"count", std::to_wstring(hwModal_.candidates.size())}})
            : Tr("hwreport.modal.devices_label");
        canvas_.DrawTextBlock(listCaption.c_str(),
                              D2D1::RectF(innerL, labelTop, privR.left - DipF(10.0f), labelTop + labelH),
                              c.textMuted, DipF(11.2f * scale), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        canvas_.DrawTextBlock(privLink.c_str(), privR,
                              (hoverId_ == L"hwm.privacy") ? c.textPrimary : c.textSecondary, privFont,
                              DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({L"hwm.privacy", privR, false, L"", true, [this]() {
            ShellExecuteW(hwnd_, L"open", kPrivacyUrl, nullptr, nullptr, SW_SHOWNORMAL);
        }});

        // Compute body bounds above status & footer
        const float bodyTop = labelTop + labelH + DipF(6.0f);
        const float bodyBot = my + modalH - footerH - statusH - DipF(4.0f);
        const float bodyH = std::max(DipF(70.0f), bodyBot - bodyTop);

        float listH = bodyH;
        float techTop = bodyBot;
        if (hwModal_.showTechDetails && hasCands) {
            const float maxListWithTech = std::min(desiredListH, std::max(DipF(54.0f), bodyH * 0.36f));
            listH = std::min(maxListWithTech, std::max(DipF(52.0f), bodyH - DipF(126.0f)));
            techTop = bodyTop + listH + DipF(10.0f);
        }
        const D2D1_RECT_F listR = D2D1::RectF(innerL, bodyTop, innerR, bodyTop + listH);
        hwModal_.listRect = listR;

        // Device list container
        const D2D1_COLOR_F listBg = c.dark ? D2DColor(18, 22, 30, 0.88f) : D2DColor(248, 250, 253, 1.0f);
        canvas_.FillRoundedRect(listR.left, listR.top, innerW, listR.bottom - listR.top,
                                DipF(10.0f), listBg, c.controlBorder, 1.0f);

        const float listViewH = std::max(1.0f, (listR.bottom - listR.top) - listPad * 2.0f);
        const float totalListH = rowH * static_cast<float>(hwModal_.candidates.size());
        hwModal_.listMaxScroll = std::max(0.0f, totalListH - listViewH);
        hwModal_.listScrollY = std::clamp(hwModal_.listScrollY, 0.0f, hwModal_.listMaxScroll);

        canvas_.PushClip(listR.left + DipF(2.0f), listR.top + DipF(2.0f),
                         innerW - DipF(4.0f), (listR.bottom - listR.top) - DipF(4.0f));
        if (hwModal_.loading) {
            canvas_.DrawTextBlock(Tr("hwreport.modal.loading").c_str(), listR, c.textMuted,
                                  DipF(12.0f * scale), DWRITE_FONT_WEIGHT_NORMAL,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else if (!hasCands) {
            const std::wstring emptyMsg = Tr("hwreport.modal.empty") + L"\n" + Tr("hwreport.modal.empty_hint");
            canvas_.DrawTextBlock(emptyMsg.c_str(),
                                  D2D1::RectF(listR.left + DipF(16.0f), listR.top + DipF(10.0f),
                                              listR.right - DipF(16.0f), listR.bottom - DipF(10.0f)),
                                  c.textMuted, DipF(11.8f * scale), DWRITE_FONT_WEIGHT_NORMAL,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, nullptr, true);
        } else {
            const float sbGap = hwModal_.listMaxScroll > 0.5f ? DipF(10.0f) : 0.0f;
            for (size_t i = 0; i < hwModal_.candidates.size(); ++i) {
                const auto& cand = hwModal_.candidates[i];
                const float ry = listR.top + listPad + static_cast<float>(i) * rowH - hwModal_.listScrollY;
                if (ry + rowH < listR.top || ry > listR.bottom) continue;

                const D2D1_RECT_F rowR = D2D1::RectF(listR.left + DipF(6.0f), ry + DipF(2.0f),
                                                     listR.right - DipF(6.0f) - sbGap, ry + rowH - DipF(2.0f));
                const std::wstring rowId = L"hwm.row." + std::to_wstring(i);
                const bool hov = (hoverId_ == rowId);
                const bool isPreview = hwModal_.showTechDetails && static_cast<int>(i) == hwModal_.previewIndex;
                if (hov) {
                    canvas_.FillRoundedRect(rowR.left, rowR.top, rowR.right - rowR.left, rowR.bottom - rowR.top,
                                            DipF(7.0f), c.rowHover);
                } else if (isPreview) {
                    const D2D1_COLOR_F selBg = c.dark ? D2DColor(255, 255, 255, 0.05f) : D2DColor(15, 23, 42, 0.045f);
                    canvas_.FillRoundedRect(rowR.left, rowR.top, rowR.right - rowR.left, rowR.bottom - rowR.top,
                                            DipF(7.0f), selBg);
                }

                // Checkbox (16x16 dip)
                const float cbSz = DipF(16.0f);
                const float cbX = rowR.left + DipF(8.0f);
                const float cbY = std::round((rowR.top + rowR.bottom - cbSz) * 0.5f);
                const bool isChecked = (i < hwModal_.checked.size() && hwModal_.checked[i]) && !cand.alreadySent;
                if (cand.alreadySent) {
                    const D2D1_COLOR_F doneBg = D2D1::ColorF(c.good.r, c.good.g, c.good.b, c.dark ? 0.18f : 0.13f);
                    const D2D1_COLOR_F doneBrd = D2D1::ColorF(c.good.r, c.good.g, c.good.b, c.dark ? 0.42f : 0.36f);
                    canvas_.FillRoundedRect(cbX, cbY, cbSz, cbSz, DipF(4.5f), doneBg, doneBrd, 1.0f);
                    canvas_.DrawVectorIcon(icons::IconId::Check, config_.capsule.iconPack,
                                           cbX + cbSz * 0.5f, cbY + cbSz * 0.5f, DipF(10.5f), c.good);
                } else if (isChecked) {
                    const D2D1_COLOR_F cbBg = c.highContrast
                        ? c.accent
                        : BlendColor(c.cardBg, c.accent, c.dark ? 0.34f : 0.24f);
                    const D2D1_COLOR_F cbBrd = c.highContrast
                        ? c.accent
                        : D2D1::ColorF(c.accent.r, c.accent.g, c.accent.b, c.dark ? 0.62f : 0.52f);
                    const D2D1_COLOR_F cbFg = c.highContrast
                        ? c.onAccent
                        : (c.dark ? BlendColor(c.textPrimary, c.accent, 0.22f)
                                  : BlendColor(c.accent, D2DColor(15, 23, 42, 1.0f), 0.30f));
                    canvas_.FillRoundedRect(cbX, cbY, cbSz, cbSz, DipF(4.5f), cbBg, cbBrd, 1.0f);
                    canvas_.DrawVectorIcon(icons::IconId::Check, config_.capsule.iconPack,
                                           cbX + cbSz * 0.5f, cbY + cbSz * 0.5f, DipF(10.5f), cbFg);
                } else {
                    canvas_.FillRoundedRect(cbX, cbY, cbSz, cbSz, DipF(4.5f), c.controlBg, c.controlBorder, 1.0f);
                }

                // Right status badge
                std::wstring badgeText;
                D2D1_COLOR_F badgeBg = c.controlBg;
                D2D1_COLOR_F badgeFg = c.textSecondary;
                if (cand.alreadySent) {
                    badgeText = Tr("hwreport.badge.already_sent");
                    badgeBg = D2D1::ColorF(c.good.r, c.good.g, c.good.b, c.dark ? 0.16f : 0.12f);
                    badgeFg = c.good;
                } else if (!cand.isKnownSupported) {
                    badgeText = Tr("hwreport.badge.new_device");
                    badgeBg = c.dark ? BlendColor(c.cardBg, c.accent, 0.20f) : BlendColor(c.cardBg, c.accent, 0.12f);
                    badgeFg = c.dark ? BlendColor(c.textPrimary, c.accent, 0.32f)
                                     : BlendColor(c.accent, D2DColor(15, 23, 42, 1.0f), 0.25f);
                } else {
                    badgeText = Tr("hwreport.badge.supported");
                    badgeBg = c.dark ? D2DColor(255, 255, 255, 0.06f) : D2DColor(15, 23, 42, 0.055f);
                    badgeFg = c.textMuted;
                }
                const float badgeFont = DipF(10.5f * scale);
                const float badgeW = canvas_.MeasureText(badgeText.c_str(), badgeFont, DWRITE_FONT_WEIGHT_MEDIUM) + DipF(16.0f);
                const float badgeH = DipF(22.0f);
                const float badgeY = std::round((rowR.top + rowR.bottom - badgeH) * 0.5f);
                const D2D1_RECT_F badgeR = D2D1::RectF(rowR.right - DipF(6.0f) - badgeW, badgeY, rowR.right - DipF(6.0f), badgeY + badgeH);
                canvas_.FillRoundedRect(badgeR.left, badgeR.top, badgeW, badgeH, DipF(10.0f), badgeBg);
                canvas_.DrawTextBlock(badgeText.c_str(), badgeR, badgeFg, badgeFont,
                                      DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER,
                                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                // Device name + subtle transport tag
                const std::wstring busText = (cand.payload.device.transport == "usb") ? L"USB" : L"Bluetooth";
                const float nameFont = DipF(12.0f * scale);
                const float busFont = DipF(10.8f * scale);
                const float busW = canvas_.MeasureText(busText.c_str(), busFont, DWRITE_FONT_WEIGHT_NORMAL) + DipF(12.0f);
                const float nameL = cbX + cbSz + DipF(10.0f);
                const float nameMaxR = std::max(nameL + DipF(40.0f), badgeR.left - DipF(8.0f) - busW);
                const float measuredNameW = canvas_.MeasureText(cand.displayLabel.c_str(), nameFont, DWRITE_FONT_WEIGHT_MEDIUM);
                const float actualNameW = std::min(measuredNameW + DipF(4.0f), nameMaxR - nameL);
                canvas_.DrawTextBlock(cand.displayLabel.c_str(),
                                      D2D1::RectF(nameL, rowR.top, nameL + actualNameW, rowR.bottom),
                                      cand.alreadySent ? c.textSecondary : c.textPrimary, nameFont,
                                      DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING,
                                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                canvas_.DrawTextBlock(busText.c_str(),
                                      D2D1::RectF(nameL + actualNameW + DipF(6.0f), rowR.top, badgeR.left - DipF(6.0f), rowR.bottom),
                                      c.textMuted, busFont, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                const D2D1_RECT_F clippedRowR = D2D1::RectF(
                    rowR.left, std::max(rowR.top, listR.top), rowR.right, std::min(rowR.bottom, listR.bottom));
                if (clippedRowR.bottom > clippedRowR.top && !hwModal_.sending) {
                    const size_t idx = i;
                    hits_.push_back({rowId, clippedRowR, false, L"", true, [this, idx]() {
                        if (idx >= hwModal_.candidates.size()) return;
                        hwModal_.previewIndex = static_cast<int>(idx);
                        if (!hwModal_.candidates[idx].alreadySent && idx < hwModal_.checked.size()) {
                            hwModal_.checked[idx] = !hwModal_.checked[idx];
                        }
                        if (hwModal_.showTechDetails) RebuildHwModalJsonLines();
                        Render();
                    }});
                }
            }
        }
        canvas_.PopClip();

        if (hwModal_.listMaxScroll > 0.5f) {
            const float trackTop = listR.top + DipF(6.0f);
            const float trackH = std::max(DipF(20.0f), (listR.bottom - listR.top) - DipF(12.0f));
            const float thumbH = std::max(DipF(20.0f), trackH * (listViewH / std::max(listViewH, totalListH)));
            const float frac = hwModal_.listScrollY / hwModal_.listMaxScroll;
            const float ty = trackTop + (trackH - thumbH) * frac;
            const D2D1_COLOR_F sbCol = c.dark ? D2DColor(255, 255, 255, 0.28f) : D2DColor(15, 23, 42, 0.26f);
            canvas_.FillRoundedRect(listR.right - DipF(7.0f), ty, DipF(3.5f), thumbH, DipF(1.75f), sbCol);
        }

        // Expandable technical details (JSON + Copy JSON button — hidden by default!)
        hwModal_.jsonRect = {};
        hwModal_.jsonMaxScroll = 0.0f;
        if (hwModal_.showTechDetails && hasCands) {
            if (hwModal_.previewIndex < 0 || hwModal_.previewIndex >= static_cast<int>(hwModal_.candidates.size())) {
                hwModal_.previewIndex = 0;
                RebuildHwModalJsonLines();
            }
            const float techBarH = DipF(28.0f);
            const std::wstring copyLabel = Tr("hwreport.btn.copy");
            const float copyFont = DipF(11.0f * scale);
            const float copyW = std::max(DipF(108.0f), canvas_.MeasureText(copyLabel.c_str(), copyFont, DWRITE_FONT_WEIGHT_MEDIUM) + DipF(20.0f));
            const D2D1_RECT_F copyR = D2D1::RectF(innerR - copyW, techTop, innerR, techTop + techBarH);
            const bool copyHov = hoverId_ == L"hwm.copy";
            const bool copyPrs = pressedId_ == L"hwm.copy";
            canvas_.FillRoundedRect(copyR.left, copyR.top, copyW, techBarH, DipF(7.0f),
                                    copyPrs ? c.controlPress : (copyHov ? c.controlHover : c.controlBg),
                                    c.controlBorder, 1.0f);
            canvas_.DrawTextBlock(copyLabel.c_str(), copyR, c.textPrimary, copyFont,
                                  DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER,
                                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            hits_.push_back({L"hwm.copy", copyR, false, L"", true, [this]() {
                if (CopyTextToClipboard(hwnd_, Utf8ToWide(hwModal_.jsonUtf8))) {
                    hwModal_.statusMessage = Tr("hwreport.status.copied");
                    hwModal_.statusIsSuccess = true;
                    hwModal_.statusIsError = false;
                    Render();
                }
            }});

            const D2D1_RECT_F techSelR = D2D1::RectF(innerL, techTop, copyR.left - DipF(10.0f), techTop + techBarH);
            const std::wstring techPrefix = Tr("hwreport.tech.json_for");
            const std::wstring& curName = hwModal_.candidates[static_cast<size_t>(hwModal_.previewIndex)].displayLabel;
            if (hwModal_.candidates.size() > 1 && !hwModal_.sending) {
                const bool selOpen = dropdown_.active && dropdown_.key == L"hwm.device";
                DrawDropdownButton(techSelR, (techPrefix + L" " + curName).c_str(), true,
                                   hoverId_ == L"hwm.device", selOpen, c);
                hits_.push_back({L"hwm.device", techSelR, false, L"", true, [this, techSelR]() {
                    std::vector<std::wstring> opts;
                    opts.reserve(hwModal_.candidates.size());
                    for (const auto& cand : hwModal_.candidates) opts.push_back(cand.displayLabel);
                    OpenDropdown(L"hwm.device", techSelR, opts, hwModal_.previewIndex, [this](int idx) {
                        if (idx >= 0 && idx < static_cast<int>(hwModal_.candidates.size())) {
                            hwModal_.previewIndex = idx;
                            RebuildHwModalJsonLines();
                        }
                    });
                }});
            } else {
                canvas_.DrawTextBlock((techPrefix + L" " + curName).c_str(), techSelR, c.textMuted,
                                      DipF(11.2f * scale), DWRITE_FONT_WEIGHT_MEDIUM,
                                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }

            const float jsonTop = techTop + techBarH + DipF(8.0f);
            const D2D1_RECT_F jsonR = D2D1::RectF(innerL, jsonTop, innerR, bodyBot);
            hwModal_.jsonRect = jsonR;

            const D2D1_COLOR_F codeBg = c.dark ? D2DColor(14, 17, 24, 0.92f) : D2DColor(246, 248, 252, 1.0f);
            canvas_.FillRoundedRect(jsonR.left, jsonR.top, innerW, std::max(DipF(20.0f), jsonR.bottom - jsonR.top),
                                    DipF(9.0f), codeBg, c.controlBorder, 1.0f);

            const float codePad = DipF(9.0f);
            const float lineH = DipF(15.8f * scale);
            const float viewH = std::max(1.0f, (jsonR.bottom - jsonR.top) - codePad * 2.0f);
            const float totalCodeH = lineH * static_cast<float>(hwModal_.jsonLines.size());
            hwModal_.jsonMaxScroll = std::max(0.0f, totalCodeH - viewH);
            hwModal_.jsonScrollY = std::clamp(hwModal_.jsonScrollY, 0.0f, hwModal_.jsonMaxScroll);

            canvas_.PushClip(jsonR.left + DipF(2.0f), jsonR.top + DipF(2.0f),
                             innerW - DipF(4.0f), std::max(1.0f, (jsonR.bottom - jsonR.top) - DipF(4.0f)));
            const float sbGap = hwModal_.jsonMaxScroll > 0.5f ? DipF(10.0f) : 0.0f;
            for (size_t i = 0; i < hwModal_.jsonLines.size(); ++i) {
                const float ly = jsonR.top + codePad + static_cast<float>(i) * lineH - hwModal_.jsonScrollY;
                if (ly + lineH < jsonR.top || ly > jsonR.bottom) continue;
                canvas_.DrawTextBlock(hwModal_.jsonLines[i].c_str(),
                                      D2D1::RectF(jsonR.left + codePad, ly, jsonR.right - codePad - sbGap, ly + lineH),
                                      c.textPrimary, DipF(11.0f * scale), DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            canvas_.PopClip();

            if (hwModal_.jsonMaxScroll > 0.5f) {
                const float trackTop = jsonR.top + DipF(6.0f);
                const float trackH = std::max(DipF(18.0f), (jsonR.bottom - jsonR.top) - DipF(12.0f));
                const float thumbH = std::max(DipF(20.0f), trackH * (viewH / std::max(viewH, totalCodeH)));
                const float frac = hwModal_.jsonScrollY / hwModal_.jsonMaxScroll;
                const float ty = trackTop + (trackH - thumbH) * frac;
                const D2D1_COLOR_F sbCol = c.dark ? D2DColor(255, 255, 255, 0.28f) : D2DColor(15, 23, 42, 0.26f);
                canvas_.FillRoundedRect(jsonR.right - DipF(7.0f), ty, DipF(3.5f), thumbH, DipF(1.75f), sbCol);
            }
        }

        // Status line
        std::wstring statusMsg = hwModal_.statusMessage;
        D2D1_COLOR_F statusCol = c.textSecondary;
        if (hwModal_.sending) {
            statusMsg = (hwModal_.sendTotal > 1)
                ? TrFmt("hwreport.status.sending_progress",
                        {{"current", std::to_wstring(std::max(1, hwModal_.sendCurrent))},
                         {"total", std::to_wstring(hwModal_.sendTotal)}})
                : Tr("hwreport.status.sending");
            statusCol = c.textSecondary;
        } else if (hwModal_.statusIsError) {
            statusCol = c.critical;
        } else if (hwModal_.statusIsSuccess) {
            statusCol = c.good;
        } else if (hasCands && unsentCount == 0) {
            statusMsg = Tr("hwreport.status.all_already_sent");
            statusCol = c.good;
        }
        if (!statusMsg.empty()) {
            canvas_.DrawTextBlock(statusMsg.c_str(),
                                  D2D1::RectF(innerL, bodyBot + DipF(4.0f), innerR, bodyBot + statusH + DipF(2.0f)),
                                  statusCol, DipF(11.3f * scale), DWRITE_FONT_WEIGHT_MEDIUM,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        // Footer: [▾ Show technical details]       [Close] [Send anonymously (muted accent)]
        const float btnH = DipF(34.0f);
        const float btnY = my + modalH - DipF(14.0f) - btnH;
        const float btnFont = DipF(12.0f * scale);

        auto drawModalBtn = [&](const wchar_t* id, D2D1_RECT_F r, const std::wstring& label,
                                bool mutedAccent, bool enabled, std::function<void()> onClick) {
            const bool hov = enabled && hoverId_ == id;
            const bool prs = enabled && pressedId_ == id;
            D2D1_COLOR_F bg = prs ? c.controlPress : (hov ? c.controlHover : c.controlBg);
            D2D1_COLOR_F brd = c.controlBorder;
            D2D1_COLOR_F fg = enabled ? c.textPrimary : c.textDisabled;
            if (mutedAccent) {
                if (!enabled) {
                    bg = c.controlBg;
                    brd = c.controlBorder;
                    fg = c.textDisabled;
                } else if (c.highContrast) {
                    bg = c.accent;
                    brd = c.accent;
                    fg = c.onAccent;
                } else {
                    const float mix = prs ? (c.dark ? 0.40f : 0.30f)
                                    : (hov ? (c.dark ? 0.33f : 0.24f)
                                           : (c.dark ? 0.24f : 0.16f));
                    bg = BlendColor(c.cardBg, c.accent, mix);
                    brd = D2D1::ColorF(c.accent.r, c.accent.g, c.accent.b,
                                       hov ? (c.dark ? 0.56f : 0.46f) : (c.dark ? 0.42f : 0.34f));
                    fg = c.dark ? BlendColor(c.textPrimary, c.accent, 0.25f)
                                : BlendColor(c.accent, D2DColor(15, 23, 42, 1.0f), 0.32f);
                }
            }
            canvas_.FillRoundedRect(r.left, r.top, r.right - r.left, r.bottom - r.top, DipF(8.0f), bg, brd, 1.0f);
            canvas_.DrawTextBlock(label.c_str(), r, fg, btnFont,
                                  mutedAccent ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (enabled) {
                hits_.push_back({id, r, false, L"", true, std::move(onClick)});
            }
        };

        const bool canSend = hasCands && selectedCount > 0 && !hwModal_.sending &&
                             static_cast<bool>(hwReportHooks_.onSendReports);
        const std::wstring sendLabel = hwModal_.sending
            ? Tr("hwreport.btn.sending")
            : (selectedCount > 1
                   ? TrFmt("hwreport.btn.send_count", {{"count", std::to_wstring(selectedCount)}})
                   : Tr("hwreport.btn.send"));
        const float sendW = std::max(DipF(132.0f), canvas_.MeasureText(sendLabel.c_str(), btnFont, DWRITE_FONT_WEIGHT_SEMI_BOLD) + DipF(26.0f));
        const D2D1_RECT_F sendR = D2D1::RectF(innerR - sendW, btnY, innerR, btnY + btnH);
        drawModalBtn(L"hwm.send", sendR, sendLabel, true, canSend, [this]() {
            std::vector<diag::HwReportPayload> toSend;
            for (size_t i = 0; i < hwModal_.candidates.size(); ++i) {
                if (!hwModal_.candidates[i].alreadySent && i < hwModal_.checked.size() && hwModal_.checked[i]) {
                    toSend.push_back(hwModal_.candidates[i].payload);
                }
            }
            if (toSend.empty()) return;
            hwModal_.sending = true;
            hwModal_.sendCurrent = 1;
            hwModal_.sendTotal = static_cast<int>(toSend.size());
            hwModal_.statusMessage.clear();
            hwModal_.statusIsError = false;
            hwModal_.statusIsSuccess = false;
            Render();
            if (hwReportHooks_.onSendReports) {
                hwReportHooks_.onSendReports(toSend);
            }
        });

        const std::wstring closeLabel = Tr("hwreport.btn.close");
        const float closeW = std::max(DipF(82.0f), canvas_.MeasureText(closeLabel.c_str(), btnFont, DWRITE_FONT_WEIGHT_MEDIUM) + DipF(22.0f));
        const D2D1_RECT_F closeBtnR = D2D1::RectF(sendR.left - DipF(8.0f) - closeW, btnY, sendR.left - DipF(8.0f), btnY + btnH);
        drawModalBtn(L"hwm.cancel", closeBtnR, closeLabel, false, !hwModal_.sending, [this]() { CloseHwReportModal(); });

        // Collapsible "Show technical details" link on footer left (hidden when no candidates)
        if (hasCands) {
            const std::wstring techLabel = hwModal_.showTechDetails
                ? Tr("hwreport.tech.hide")
                : Tr("hwreport.tech.show");
            const float techFont = DipF(11.3f * scale);
            const float techMaxW = std::max(DipF(60.0f), closeBtnR.left - innerL - DipF(10.0f));
            const float techMeasuredW = canvas_.MeasureText(techLabel.c_str(), techFont, DWRITE_FONT_WEIGHT_MEDIUM) + DipF(20.0f);
            const float techW = std::min(techMaxW, techMeasuredW);
            const D2D1_RECT_F techR = D2D1::RectF(innerL, btnY + DipF(3.0f), innerL + techW, btnY + btnH - DipF(3.0f));
            const bool techHov = hoverId_ == L"hwm.toggle_tech";
            const D2D1_COLOR_F techCol = techHov ? c.textPrimary : c.textSecondary;
            canvas_.DrawVectorIcon(hwModal_.showTechDetails ? icons::IconId::ChevronUp : icons::IconId::ChevronDown,
                                   config_.capsule.iconPack, techR.left + DipF(7.0f),
                                   (techR.top + techR.bottom) * 0.5f, DipF(11.0f), techCol);
            canvas_.DrawTextBlock(techLabel.c_str(),
                                  D2D1::RectF(techR.left + DipF(18.0f), techR.top, techR.right, techR.bottom),
                                  techCol, techFont, DWRITE_FONT_WEIGHT_MEDIUM,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            hits_.push_back({L"hwm.toggle_tech", techR, false, L"", true, [this]() {
                SetHwReportTechDetailsExpanded(!hwModal_.showTechDetails);
            }});
        }
    }

    void DrawDropdownButton(D2D1_RECT_F rect, const wchar_t* text, bool enabled, bool hovered, bool open, const SettingsColors& c) {
        const float w = rect.right - rect.left;
        const float h = rect.bottom - rect.top;
        D2D1_COLOR_F bg = open ? c.controlPress : (hovered && enabled ? c.controlHover : c.controlBg);
        D2D1_COLOR_F border = open ? c.accent : c.controlBorder;
        D2D1_COLOR_F fg = enabled ? c.textPrimary : c.textDisabled;
        if (!enabled) { bg.a *= 0.45f; border.a *= 0.45f; }
        canvas_.FillRoundedRect(rect.left, rect.top, w, h, DipF(8.0f), bg, border, open ? 1.4f : 1.0f);
        canvas_.DrawTextBlock(text, D2D1::RectF(rect.left + DipF(10.0f), rect.top, rect.right - DipF(26.0f), rect.bottom),
                              fg, DipF(12.0f * TextScale()), DWRITE_FONT_WEIGHT_MEDIUM,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        canvas_.DrawVectorIcon(open ? icons::IconId::ChevronUp : icons::IconId::ChevronDown,
                               config_.capsule.iconPack, rect.right - DipF(14.0f), rect.top + h * 0.5f,
                               DipF(11.0f), enabled ? c.textMuted : c.textDisabled);
    }

    void DrawDropdownOverlay(const SettingsColors& c) {
        const auto& r = dropdown_.menuRect;
        const float w = r.right - r.left;
        const float h = r.bottom - r.top;
        // Soft elevation shadow
        canvas_.FillRoundedRect(r.left - DipF(2.0f), r.top + DipF(4.0f), w + DipF(4.0f), h + DipF(4.0f),
                                DipF(12.0f), D2DColor(0, 0, 0, c.dark ? 0.42f : 0.14f));
        canvas_.FillRoundedRect(r.left, r.top, w, h, DipF(10.0f), c.dropdownBg, c.dropdownBorder, 1.0f);

        const float pad = DipF(5.0f);
        const float itemH = DipF(30.0f);
        const float fontPx = DipF(12.2f * TextScale());
        const bool hasScroll = dropdown_.maxScroll > 0.5f;
        const float sbReserve = hasScroll ? DipF(8.0f) : 0.0f;

        canvas_.PushClip(r.left + DipF(1.0f), r.top + pad, w - DipF(2.0f), h - pad * 2.0f);
        for (size_t i = 0; i < dropdown_.options.size(); ++i) {
            const float iy = r.top + pad + static_cast<float>(i) * itemH - dropdown_.scrollY;
            if (iy + itemH < r.top || iy > r.bottom) continue;
            const D2D1_RECT_F ir = D2D1::RectF(r.left + pad, iy, r.right - pad - sbReserve, iy + itemH);
            const bool sel = (static_cast<int>(i) == dropdown_.selectedIndex);
            const bool hov = (static_cast<int>(i) == dropdown_.hoveredIndex);
            if (hov) {
                canvas_.FillRoundedRect(ir.left, ir.top, ir.right - ir.left, ir.bottom - ir.top, DipF(7.0f), c.controlHover);
            } else if (sel) {
                canvas_.FillRoundedRect(ir.left, ir.top, ir.right - ir.left, ir.bottom - ir.top, DipF(7.0f), c.accentSoft);
            }
            canvas_.DrawTextBlock(dropdown_.options[i].c_str(),
                                  D2D1::RectF(ir.left + DipF(10.0f), ir.top, ir.right - DipF(26.0f), ir.bottom),
                                  sel ? c.textPrimary : c.textSecondary, fontPx,
                                  sel ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (sel) {
                canvas_.DrawVectorIcon(icons::IconId::Check, config_.capsule.iconPack,
                                       ir.right - DipF(14.0f), (ir.top + ir.bottom) * 0.5f, DipF(11.5f), c.accent);
            }
        }
        canvas_.PopClip();

        if (hasScroll) {
            const float trackTop = r.top + pad + DipF(2.0f);
            const float trackH = std::max(DipF(16.0f), h - pad * 2.0f - DipF(4.0f));
            const float totalH = itemH * static_cast<float>(dropdown_.options.size());
            const float thumbH = std::max(DipF(22.0f), trackH * (trackH / std::max(trackH, totalH)));
            const float frac = std::clamp(dropdown_.scrollY / dropdown_.maxScroll, 0.0f, 1.0f);
            const float ty = trackTop + (trackH - thumbH) * frac;
            const D2D1_COLOR_F sbCol = c.dark ? D2DColor(255, 255, 255, 0.28f) : D2DColor(15, 23, 42, 0.28f);
            canvas_.FillRoundedRect(r.right - DipF(6.5f), ty, DipF(3.5f), thumbH, DipF(1.75f), sbCol);
        }
    }

    D2D1_RECT_F ComputeScrollbarThumbRect() const {
        const float trackTop = scrollViewport_.top + DipF(6.0f);
        const float trackBot = scrollViewport_.bottom - DipF(6.0f);
        const float trackH = std::max(DipF(20.0f), trackBot - trackTop);
        const float vpH = std::max(1.0f, scrollViewport_.bottom - scrollViewport_.top);
        const float ratio = std::clamp(vpH / std::max(vpH, contentHeight_), 0.08f, 1.0f);
        const float thumbH = std::max(DipF(28.0f), trackH * ratio);
        const float frac = maxScroll_ > 0.0f ? std::clamp(scrollCurrent_ / maxScroll_, 0.0f, 1.0f) : 0.0f;
        const float thumbTop = trackTop + (trackH - thumbH) * frac;
        const float w = draggingScrollbar_ ? DipF(6.5f) : DipF(4.5f);
        const float r = scrollViewport_.right - DipF(4.0f);
        return D2D1::RectF(r - w, thumbTop, r, thumbTop + thumbH);
    }

    // ---- Dropdown Overlay Management ---------------------------------------

    void OpenDropdown(const std::wstring& key, D2D1_RECT_F anchor, const std::vector<std::wstring>& options,
                      int selectedIndex, std::function<void(int)> onSelect) {
        if (dropdown_.active && dropdown_.key == key) {
            CloseDropdown();
            Render();
            return;
        }
        CancelHotkeyCapture(true);
        DestroyInlineEdit(true);
        tooltip_.Hide();
        dropdown_.active = true;
        dropdown_.key = key;
        dropdown_.options = options;
        dropdown_.selectedIndex = selectedIndex;
        dropdown_.hoveredIndex = selectedIndex;
        dropdown_.onSelect = std::move(onSelect);

        const float pad = DipF(5.0f);
        const float itemH = DipF(30.0f);
        const float fontPx = DipF(12.2f * TextScale());
        float menuW = std::max(anchor.right - anchor.left, DipF(180.0f));
        for (const auto& opt : options) {
            menuW = std::max(menuW, canvas_.MeasureText(opt.c_str(), fontPx, DWRITE_FONT_WEIGHT_MEDIUM) + DipF(46.0f));
        }
        menuW = std::min(menuW, DipF(300.0f));
        const float naturalH = pad * 2.0f + itemH * static_cast<float>(options.size());
        const float maxAllowedH = std::max(DipF(140.0f), std::min(DipF(310.0f), static_cast<float>(clientH_) - DipF(24.0f)));
        const float menuH = std::min(naturalH, maxAllowedH);
        dropdown_.maxScroll = std::max(0.0f, naturalH - menuH);
        dropdown_.scrollY = 0.0f;
        if (dropdown_.maxScroll > 0.5f && selectedIndex >= 0) {
            const float selCenter = static_cast<float>(selectedIndex) * itemH - (menuH - pad * 2.0f - itemH) * 0.5f;
            dropdown_.scrollY = std::clamp(selCenter, 0.0f, dropdown_.maxScroll);
        }
        float left = std::clamp(anchor.right - menuW, DipF(12.0f), static_cast<float>(clientW_) - menuW - DipF(12.0f));
        float top = anchor.bottom + DipF(4.0f);
        if (top + menuH > static_cast<float>(clientH_) - DipF(10.0f)) {
            top = std::max(DipF(10.0f), anchor.top - menuH - DipF(4.0f));
        }
        dropdown_.menuRect = D2D1::RectF(left, top, left + menuW, top + menuH);
        Render();
    }

    void CloseDropdown() {
        dropdown_.active = false;
        dropdown_.key.clear();
        dropdown_.options.clear();
        dropdown_.onSelect = nullptr;
    }

    // ---- Temporary Inline Win32 EDIT (created on click, destroyed on blur) -

    void DestroyInlineEdit(bool commitValue) {
        if (!inlineEdit_) return;
        const HWND ed = inlineEdit_;
        const bool isSearch = inlineEditIsSearch_;
        auto commitFn = std::move(inlineEditCommit_);
        std::wstring text;
        if (commitValue && !isSearch) {
            const int len = GetWindowTextLengthW(ed);
            text.resize(static_cast<size_t>(std::max(0, len)));
            if (len > 0) GetWindowTextW(ed, text.data(), len + 1);
        }
        inlineEdit_ = nullptr;
        inlineEditIsSearch_ = false;
        inlineEditKey_.clear();
        inlineEditCommit_ = nullptr;
        DestroyWindow(ed);
        if (inlineEditFont_) { DeleteObject(inlineEditFont_); inlineEditFont_ = nullptr; }
        if (inlineEditBrush_) { DeleteObject(inlineEditBrush_); inlineEditBrush_ = nullptr; }
        if (commitValue && !isSearch && commitFn) {
            commitFn(text);
        } else {
            Render();
        }
    }

    void CreateInlineEdit(const std::wstring& key, D2D1_RECT_F rect, const std::wstring& initial,
                          bool isSearch, int maxChars, std::function<void(const std::wstring&)> onCommit) {
        DestroyInlineEdit(true);
        CloseDropdown();
        tooltip_.Hide();
        inlineEditKey_ = key;
        inlineEditIsSearch_ = isSearch;
        inlineEditCommit_ = std::move(onCommit);
        inlineEditRect_ = rect;

        const int x = static_cast<int>(std::lround(rect.left + (isSearch ? DipF(28.0f) : DipF(8.0f))));
        const float rPad = isSearch ? DipF(28.0f) : DipF(6.0f);
        const int w = std::max(24, static_cast<int>(std::lround(rect.right - rPad)) - x);
        const int fontH = std::max(12, Dip(12.2f * TextScale() * UiFontOpticalScale(config_.appearance.fontFamily)));
        const int h = std::min(static_cast<int>(std::lround(rect.bottom - rect.top)) - 4, fontH + Dip(4.0f));
        const int y = static_cast<int>(std::lround((rect.top + rect.bottom) * 0.5f)) - h / 2;

        inlineEdit_ = CreateWindowExW(
            0, L"EDIT", initial.c_str(),
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            x, y, w, h, hwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(kInlineEditId)),
            GetModuleHandleW(nullptr), nullptr);
        if (!inlineEdit_) return;
        SendMessageW(inlineEdit_, EM_SETLIMITTEXT, static_cast<WPARAM>(maxChars), 0);
        UpdateInlineEditTheme();
        SetFocus(inlineEdit_);
        SendMessageW(inlineEdit_, EM_SETSEL, initial.size(), initial.size());
        Render();
    }

    void UpdateInlineEditTheme() {
        if (!inlineEdit_) return;
        const auto c = ResolveColors();
        if (inlineEditFont_) DeleteObject(inlineEditFont_);
        const int fontH = std::max(12, Dip(12.2f * TextScale() * UiFontOpticalScale(config_.appearance.fontFamily)));
        inlineEditFont_ = CreateFontW(-fontH, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH, UiFontFaceName(config_.appearance.fontFamily));
        if (inlineEditFont_) SendMessageW(inlineEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(inlineEditFont_), TRUE);
        if (inlineEditBrush_) DeleteObject(inlineEditBrush_);
        inlineEditBrush_ = CreateSolidBrush(c.editBgRef);
        InvalidateRect(inlineEdit_, nullptr, TRUE);
    }

    void RepositionInlineEdit() {
        if (!inlineEdit_) return;
        if (inlineEditIsSearch_) {
            const D2D1_RECT_F rect = searchBoxRect_;
            const int x = static_cast<int>(std::lround(rect.left + DipF(28.0f)));
            const int w = std::max(24, static_cast<int>(std::lround(rect.right - DipF(28.0f))) - x);
            const int fontH = std::max(12, Dip(12.2f * TextScale() * UiFontOpticalScale(config_.appearance.fontFamily)));
            const int h = std::min(static_cast<int>(std::lround(rect.bottom - rect.top)) - 4, fontH + Dip(4.0f));
            const int y = static_cast<int>(std::lround((rect.top + rect.bottom) * 0.5f)) - h / 2;
            MoveWindow(inlineEdit_, x, y, w, h, TRUE);
        } else {
            // Find matching slot rect after scroll/resize; if scrolled out, close cleanly
            DestroyInlineEdit(true);
        }
    }

    void OpenSearchEdit() {
        CancelHotkeyCapture(true);
        if (inlineEdit_ && inlineEditIsSearch_) {
            SetFocus(inlineEdit_);
            return;
        }
        CreateInlineEdit(L"sb.search", searchBoxRect_, searchQuery_, true, 80, {});
    }

    void OpenCapsuleSlotEdit(int slotIdx, bool isArgs) {
        const std::wstring key = L"capsule.slot." + std::to_wstring(slotIdx) + (isArgs ? L".args" : L".cmd");
        D2D1_RECT_F target{};
        for (const auto& h : hits_) if (h.id == key) { target = h.rect; break; }
        if (target.right <= target.left) return;
        const auto& slot = config_.capsule.quickActions[static_cast<size_t>(slotIdx)];
        CreateInlineEdit(key, target, isArgs ? slot.arguments : slot.command, false, 260,
                         [this, slotIdx, isArgs](const std::wstring& val) {
                             UserConfig next = config_;
                             auto& s = next.capsule.quickActions[static_cast<size_t>(slotIdx)];
                             if (isArgs) s.arguments = val; else s.command = val;
                             Commit(std::move(next));
                         });
    }

    void OpenQuickSlotEdit(int slotIdx, int field) { // 0=name, 1=path, 2=args
        const wchar_t* suf = field == 0 ? L".name" : (field == 1 ? L".path" : L".args");
        const std::wstring key = L"popup.qslot." + std::to_wstring(slotIdx) + suf;
        D2D1_RECT_F target{};
        for (const auto& h : hits_) if (h.id == key) { target = h.rect; break; }
        if (target.right <= target.left) return;
        const auto& slot = config_.quickSlots[static_cast<size_t>(slotIdx)];
        const std::wstring cur = field == 0 ? slot.label : (field == 1 ? slot.target : slot.arguments);
        CreateInlineEdit(key, target, cur, false, field == 0 ? 48 : 260,
                         [this, slotIdx, field](const std::wstring& val) {
                             UserConfig next = config_;
                             EnsureFiveQuickSlots(next);
                             auto& s = next.quickSlots[static_cast<size_t>(slotIdx)];
                             if (field == 0) s.label = val;
                             else if (field == 1) s.target = val;
                             else s.arguments = val;
                             Commit(std::move(next));
                         });
    }

    // ---- Domain Actions (Slots, Ordering, Color Picker, Reset, Backup) -----

    void SetCapsuleSlotKind(int idx, int kindInt) {
        UserConfig next = config_;
        auto& slot = next.capsule.quickActions[static_cast<size_t>(idx)];
        slot.kind = static_cast<CapsuleActionKind>(std::clamp(kindInt, 0, 2));
        if (slot.kind == CapsuleActionKind::Handy) {
            slot.label = L"Handy";
            if (slot.arguments.empty()) slot.arguments = L"--toggle-transcription";
        } else {
            slot.label.clear();
            if (slot.command.empty() && slot.arguments == L"--toggle-transcription") slot.arguments.clear();
        }
        Commit(std::move(next));
    }

    void BrowseCapsuleSlot(int idx) {
        wchar_t fileBuf[MAX_PATH]{};
        const std::wstring filter = BuildFileFilter(
            Tr("settings.dialog.exe_filter_apps"), L"*.exe",
            Tr("settings.dialog.all_files"), L"*.*");
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) {
            UserConfig next = config_;
            next.capsule.quickActions[static_cast<size_t>(idx)].command = fileBuf;
            Commit(std::move(next));
        }
    }

    void SetQuickSlotType(int idx, int choiceIdx) {
        if (choiceIdx < 0 || choiceIdx >= static_cast<int>(kQuickActionChoices.size())) return;
        UserConfig next = config_;
        EnsureFiveQuickSlots(next);
        auto& s = next.quickSlots[static_cast<size_t>(idx)];
        const auto prevType = s.type;
        s.type = kQuickActionChoices[static_cast<size_t>(choiceIdx)].type;
        if (s.type == QuickActionType::None) {
            s.enabled = false;
        } else if (prevType == QuickActionType::None) {
            s.enabled = true;
        }
        if (s.type != QuickActionType::CustomApp) {
            s.label.clear();
            s.target.clear();
            s.arguments.clear();
            s.useExeIcon = false;
        } else if (s.iconKey.empty()) {
            s.iconKey = "app_rocket";
        }
        SyncLegacyCustomButtonsFromQuickSlots(next);
        Commit(std::move(next));
    }

    void BrowseQuickSlot(int idx) {
        wchar_t fileBuf[MAX_PATH]{};
        const std::wstring filter = BuildFileFilter(
            Tr("settings.dialog.exe_filter_apps"), L"*.exe",
            Tr("settings.dialog.all_files"), L"*.*");
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) {
            UserConfig next = config_;
            EnsureFiveQuickSlots(next);
            auto& s = next.quickSlots[static_cast<size_t>(idx)];
            s.target = fileBuf;
            if (s.label.empty() || s.label == QuickActionDefaultLabel(QuickActionType::CustomApp)) {
                std::wstring p(fileBuf);
                const auto slash = p.find_last_of(L"\\/");
                std::wstring base = (slash != std::wstring::npos) ? p.substr(slash + 1) : p;
                const auto dot = base.find_last_of(L'.');
                if (dot != std::wstring::npos) base = base.substr(0, dot);
                s.label = base;
            }
            s.useExeIcon = true;
            Commit(std::move(next));
        }
    }

    void MovePopupBlock(int idx, int delta) {
        UserConfig next = config_;
        NormalizePopupBlockOrder(next.popup.blockOrder);
        const int target = idx + delta;
        if (idx < 0 || target < 0 || target >= static_cast<int>(next.popup.blockOrder.size())) return;
        std::swap(next.popup.blockOrder[static_cast<size_t>(idx)], next.popup.blockOrder[static_cast<size_t>(target)]);
        Commit(std::move(next));
    }

    void MoveDevice(int idx, int delta) {
        const int target = idx + delta;
        if (idx < 0 || target < 0 || target >= static_cast<int>(devices_.size())) return;
        std::swap(devices_[static_cast<size_t>(idx)], devices_[static_cast<size_t>(target)]);
        UserConfig next = config_;
        next.batteryPriorityIds.clear();
        for (const auto& d : devices_) next.batteryPriorityIds.push_back(d.id);
        Commit(std::move(next));
    }

    void ToggleHideDevice(int idx) {
        if (idx < 0 || idx >= static_cast<int>(devices_.size())) return;
        UserConfig next = config_;
        const auto id = devices_[static_cast<size_t>(idx)].id;
        const auto oldSz = next.hiddenBatteryIds.size();
        std::erase(next.hiddenBatteryIds, id);
        if (next.hiddenBatteryIds.size() == oldSz) next.hiddenBatteryIds.push_back(id);
        Commit(std::move(next));
    }

    void DeleteDevice(int idx) {
        if (idx < 0 || idx >= static_cast<int>(devices_.size())) return;
        const std::wstring id = devices_[static_cast<size_t>(idx)].id;
        DestroyInlineEdit(false);
        std::erase_if(initialDevices_, [&](const DeviceChoice& d) { return d.id == id; });
        UserConfig next = config_;
        std::erase(next.hiddenBatteryIds, id);
        std::erase(next.hiddenCapsuleBatteryIds, id);
        std::erase(next.batteryPriorityIds, id);
        next.customBatteryNames.erase(id);
        Commit(std::move(next));
        if (updateHooks_.onForgetDevice) {
            updateHooks_.onForgetDevice(id);
        }
    }

    void OpenDeviceRenameEdit(int idx) {
        if (idx < 0 || idx >= static_cast<int>(devices_.size())) return;
        const std::wstring rowKey = L"dev.item." + std::to_wstring(idx);
        D2D1_RECT_F target{};
        for (const auto& g : groups_) {
            for (const auto& r : g.rows) {
                if (r.key == rowKey && r.subRects.size() >= 5) {
                    target = ToScreenRect(r.subRects[4]);
                    break;
                }
            }
        }
        if (target.right <= target.left) return;
        const std::wstring devId = devices_[static_cast<size_t>(idx)].id;
        const std::wstring currentLabel = devices_[static_cast<size_t>(idx)].label;
        CreateInlineEdit(rowKey + L".rename", target, currentLabel, false, 48,
                         [this, devId](const std::wstring& val) {
                             std::wstring trimmed = val;
                             while (!trimmed.empty() && std::iswspace(trimmed.front())) trimmed.erase(trimmed.begin());
                             while (!trimmed.empty() && std::iswspace(trimmed.back())) trimmed.pop_back();
                             if (trimmed.size() > 64) trimmed.resize(64);
                             UserConfig next = config_;
                             if (trimmed.empty()) {
                                 next.customBatteryNames.erase(devId);
                             } else {
                                 next.customBatteryNames[devId] = std::move(trimmed);
                             }
                             Commit(std::move(next));
                         });
    }

    void PickCustomAccent() {
        static COLORREF customColors[16] = {
            RGB(82, 156, 255), RGB(52, 208, 138), RGB(255, 118, 108), RGB(248, 182, 68),
            RGB(144, 138, 255), RGB(214, 220, 232), RGB(56, 189, 248), RGB(236, 72, 153),
            RGB(34, 197, 94), RGB(250, 204, 21), RGB(249, 115, 22), RGB(168, 85, 247),
            RGB(148, 163, 184), RGB(20, 184, 166), RGB(244, 63, 94), RGB(99, 102, 241)
        };
        CHOOSECOLORW cc{};
        cc.lStructSize = sizeof(cc);
        cc.hwndOwner = hwnd_;
        cc.rgbResult = RgbHexToColorRef(config_.appearance.customAccentRgb);
        cc.lpCustColors = customColors;
        cc.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (ChooseColorW(&cc)) {
            UserConfig next = config_;
            next.appearance.accent = AccentPreset::Custom;
            next.appearance.customAccentRgb = ColorRefToRgbHex(cc.rgbResult);
            Commit(std::move(next));
        }
    }

    void ResetCurrentSection() {
        if (!searchQuery_.empty()) return;
        UserConfig def;
        UserConfig next = config_;
        switch (page_) {
        case 0:
            next.themeStyle = def.themeStyle;
            next.appearance = def.appearance;
            break;
        case 1:
            next.placement = def.placement;
            next.capsule = def.capsule;
            next.capsule.batteryCount = config_.capsule.batteryCount;
            next.capsule.lowBatteryOnly = config_.capsule.lowBatteryOnly;
            next.capsule.aiIconStyle = config_.capsule.aiIconStyle;
            next.capsule.aiLayout = config_.capsule.aiLayout;
            break;
        case 2:
            next.popup = def.popup;
            next.customButtons = def.customButtons;
            next.quickSlots = def.quickSlots;
            break;
        case 3:
            next.batteriesEnabled = def.batteriesEnabled;
            next.batteriesShowInCapsule = def.batteriesShowInCapsule;
            next.batteriesShowInPopup = def.batteriesShowInPopup;
            next.capsule.batteryCount = def.capsule.batteryCount;
            next.capsule.lowBatteryOnly = def.capsule.lowBatteryOnly;
            next.logitechHidppEnabled = def.logitechHidppEnabled;
            next.wirelessHidEnabled = def.wirelessHidEnabled;
            next.wirelessExperimentalEnabled = def.wirelessExperimentalEnabled;
            next.batteryPauseInFullscreen = def.batteryPauseInFullscreen;
            next.appleBleEnabled = def.appleBleEnabled;
            next.twsRfcommEnabled = def.twsRfcommEnabled;
            next.batteryLowThreshold = def.batteryLowThreshold;
            next.batteryPollPreset = def.batteryPollPreset;
            next.batteryForecastEnabled = def.batteryForecastEnabled;
            next.hiddenBatteryIds.clear();
            next.hiddenCapsuleBatteryIds.clear();
            next.customBatteryNames.clear();
            next.batteryPriorityIds.clear();
            devices_ = initialDevices_;
            break;
        case 4:
            next.aiQuotasEnabled = def.aiQuotasEnabled;
            next.aiQuotasShowInCapsule = def.aiQuotasShowInCapsule;
            next.aiQuotasShowInPopup = def.aiQuotasShowInPopup;
            next.aiQuotasManualOptIn = def.aiQuotasManualOptIn;
            next.aiQuotasPollMinutes = def.aiQuotasPollMinutes;
            next.aiProviders = def.aiProviders;
            next.capsuleQuotaProvider = def.capsuleQuotaProvider;
            next.capsuleQuotaWindow = def.capsuleQuotaWindow;
            next.capsuleQuotaWindowMode = def.capsuleQuotaWindowMode;
            next.capsule.aiIconStyle = def.capsule.aiIconStyle;
            next.capsule.aiLayout = def.capsule.aiLayout;
            break;
        case 5:
            CancelHotkeyCapture(true);
            next.sensorPollPreset = def.sensorPollPreset;
            next.cpuTempExternalEnabled = def.cpuTempExternalEnabled;
            next.cpuTempAcpiEnabled = def.cpuTempAcpiEnabled;
            next.checkUpdatesDaily = def.checkUpdatesDaily;
            next.notifications.enabled = def.notifications.enabled;
            next.notifications.muteInFullscreen = def.notifications.muteInFullscreen;
            next.notifications.updates = def.notifications.updates;
            next.notifications.lowBattery = def.notifications.lowBattery;
            next.notifications.fullBattery = def.notifications.fullBattery;
            next.notifications.aiQuotas = def.notifications.aiQuotas;
            next.notifications.soundMode = def.notifications.soundMode;
            next.hotkeys = def.hotkeys;
            break;
        default:
            return;
        }
        Commit(std::move(next), Tr("settings.status.section_reset"));
    }

    void ExportSettingsDialog() {
        wchar_t fileBuf[MAX_PATH] = L"Tamado-settings.json";
        const std::wstring filter = BuildFileFilter(
            Tr("settings.dialog.json_filter"), L"*.json",
            Tr("settings.dialog.all_files"), L"*.*");
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrDefExt = L"json";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        if (!GetSaveFileNameW(&ofn)) return;

        const std::string data = ExportConfigJson(config_);
        const std::wstring dest(fileBuf);
        const std::wstring tmp = dest + L".tmp";
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) { SetStatusMessage(Tr("settings.status.export_write_err"), true); return; }
        ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
        ofs.close();
        if (ofs && MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            SetStatusMessage(Tr("settings.status.exported"), false);
        } else {
            DeleteFileW(tmp.c_str());
            SetStatusMessage(Tr("settings.status.export_save_err"), true);
        }
    }

    void ImportSettingsDialog() {
        wchar_t fileBuf[MAX_PATH]{};
        const std::wstring filter = BuildFileFilter(
            Tr("settings.dialog.json_filter"), L"*.json",
            Tr("settings.dialog.all_files"), L"*.*");
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (!GetOpenFileNameW(&ofn)) return;

        std::ifstream ifs(fileBuf, std::ios::binary | std::ios::ate);
        if (!ifs) { SetStatusMessage(Tr("settings.status.import_open_err"), true); return; }
        const auto sz = ifs.tellg();
        if (sz <= 0 || sz > 1024 * 1024) { SetStatusMessage(Tr("settings.status.import_size_err"), true); return; }
        ifs.seekg(0, std::ios::beg);
        std::string content(static_cast<size_t>(sz), '\0');
        ifs.read(content.data(), sz);

        UserConfig next = config_;
        if (!ImportConfigJson(content, next, true)) {
            SetStatusMessage(Tr("settings.status.import_invalid"), true);
            return;
        }
        Commit(std::move(next), Tr("settings.status.imported"));
    }

    bool HasSidebarUpdateButton() const {
        return updateState_.status == UpdateStatus::Available && !updateState_.release.version.empty();
    }

    void SetStatusMessage(std::wstring msg, bool isError) {
        statusText_ = std::move(msg);
        statusIsError_ = isError;
        LayoutGeometry();
        RebuildHitTargets();
        Render();
    }

    // ---- Sliders & Smooth Scrolling (Event-driven Timer, 0% CPU Idle) ------

    SettingsRow* FindSliderAt(float x, float y) {
        if (!PtInRectF(scrollViewport_, x, y)) return nullptr;
        for (auto& g : groups_) {
            for (auto& r : g.rows) {
                if (r.kind == RowKind::Slider && r.enabled) {
                    const auto tr = ToScreenRect(r.controlRect);
                    if (PtInRectF(tr, x, y)) return &r;
                }
            }
        }
        return nullptr;
    }

    SettingsRow* FindSliderByKey(const std::wstring& key) {
        for (auto& g : groups_) {
            for (auto& r : g.rows) {
                if (r.kind == RowKind::Slider && r.key == key) return &r;
            }
        }
        return nullptr;
    }

    int ComputeSliderValueFromX(const SettingsRow& r, float x) const {
        const auto tr = ToScreenRect(r.controlRect);
        const float pad = DipF(7.0f);
        const float x0 = tr.left + pad;
        const float x1 = tr.right - pad;
        const float frac = std::clamp((x - x0) / std::max(1.0f, x1 - x0), 0.0f, 1.0f);
        return r.sliderMin + static_cast<int>(std::lround(frac * static_cast<float>(r.sliderMax - r.sliderMin)));
    }

    void StartAnimTimer() {
        if (!animTimerRunning_ && hwnd_) {
            SetTimer(hwnd_, kAnimTimerId, 16, nullptr);
            animTimerRunning_ = true;
        }
    }

    void StopAnimTimer() {
        if (animTimerRunning_ && hwnd_) {
            KillTimer(hwnd_, kAnimTimerId);
            animTimerRunning_ = false;
        }
    }

    void WakeScrollbar() {
        scrollbarAlpha_ = 1.0f;
        lastScrollActivityMs_ = GetTickCount64();
        if (maxScroll_ > 1.0f) StartAnimTimer();
    }

    void TickAnimation() {
        bool needMore = false;
        // 1. Smooth scroll interpolation
        const float diff = scrollTarget_ - scrollCurrent_;
        if (std::abs(diff) > 0.5f) {
            if (!config_.appearance.animate || !SystemAllowsAnimations()) {
                scrollCurrent_ = scrollTarget_;
            } else {
                scrollCurrent_ += diff * 0.28f;
                needMore = true;
            }
        } else if (scrollCurrent_ != scrollTarget_) {
            scrollCurrent_ = scrollTarget_;
        }

        // 2. Auto-hiding scrollbar fade after 900 ms idle
        if (maxScroll_ > 1.0f && !draggingScrollbar_ && !nearScrollbar_) {
            const uint64_t elapsed = GetTickCount64() - lastScrollActivityMs_;
            if (elapsed > 900) {
                scrollbarAlpha_ = std::max(0.0f, scrollbarAlpha_ - 0.08f);
                if (scrollbarAlpha_ > 0.005f) needMore = true;
                else scrollbarAlpha_ = 0.0f;
            } else if (scrollbarAlpha_ > 0.0f) {
                needMore = true;
            }
        }

        if (!needMore) StopAnimTimer();
        Render();
    }

    // ---- Global Hotkey Recording -------------------------------------------

    static uint32_t ReadCurrentHotkeyModifiers(LPARAM lParam = 0) {
        uint32_t mods = 0;
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= MOD_CONTROL;
        if ((GetKeyState(VK_MENU) & 0x8000) != 0 || (lParam & (1LL << 29)) != 0) mods |= MOD_ALT;
        if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) mods |= MOD_SHIFT;
        if ((GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0) mods |= MOD_WIN;
        return mods;
    }

    static std::wstring HotkeyValidationMessage(HotkeyValidationError err) {
        switch (err) {
        case HotkeyValidationError::MissingModifier: return Tr("settings.gen.hk_err_mod");
        case HotkeyValidationError::ShiftOnlyTyping: return Tr("settings.gen.hk_err_shift");
        case HotkeyValidationError::ForbiddenSystem: return Tr("settings.gen.hk_err_system");
        case HotkeyValidationError::UnsupportedKey:
        default:                                     return Tr("settings.gen.hk_err_key");
        }
    }

    void StartHotkeyCapture(HotkeyAction action) {
        DestroyInlineEdit(true);
        CloseDropdown();
        tooltip_.Hide();
        const bool wasCapturing = (capturingHotkey_ >= 0);
        capturingHotkey_ = static_cast<int>(action);
        captureModifiers_ = 0;
        captureError_.clear();
        if (!wasCapturing && hotkeyHooks_.onSuspendHotkeys) {
            hotkeyHooks_.onSuspendHotkeys(true);
        }
        if (hwnd_) SetFocus(hwnd_);
        RebuildAll();
        Render();
    }

    void CancelHotkeyCapture(bool resumeHotkeys = true) {
        if (capturingHotkey_ < 0) return;
        capturingHotkey_ = -1;
        captureModifiers_ = 0;
        captureError_.clear();
        if (resumeHotkeys && hotkeyHooks_.onSuspendHotkeys) {
            hotkeyHooks_.onSuspendHotkeys(false);
        }
        if (hwnd_ && IsWindow(hwnd_)) {
            RebuildAll();
            Render();
        }
    }

    void ClearHotkey(HotkeyAction action) {
        if (capturingHotkey_ == static_cast<int>(action)) {
            CancelHotkeyCapture(true);
        }
        if (GetHotkeySetting(config_.hotkeys, action).empty()) return;
        UserConfig next = config_;
        SetHotkeySetting(next.hotkeys, action, {});
        Commit(std::move(next));
    }

    void HandleHotkeyCaptureKeyUp() {
        if (capturingHotkey_ < 0) return;
        const uint32_t mods = ReadCurrentHotkeyModifiers(0);
        if (mods != captureModifiers_) {
            captureModifiers_ = mods;
            RebuildAll();
            Render();
        }
    }

    void HandleHotkeyCaptureKeyDown(uint32_t vk, LPARAM lParam) {
        if (capturingHotkey_ < 0) return;
        const uint32_t mods = ReadCurrentHotkeyModifiers(lParam);
        if (vk == VK_ESCAPE && mods == 0) {
            CancelHotkeyCapture(true);
            return;
        }
        if (IsModifierVirtualKey(vk)) {
            captureModifiers_ = mods;
            captureError_.clear();
            RebuildAll();
            Render();
            return;
        }

        const HotkeyBinding candidate{mods, vk};
        const HotkeyValidationError err = ValidateHotkeyBinding(candidate);
        if (err != HotkeyValidationError::None) {
            captureModifiers_ = mods;
            captureError_ = HotkeyValidationMessage(err);
            RebuildAll();
            Render();
            return;
        }

        const std::string canonical = FormatHotkeyCanonical(candidate);
        const auto action = static_cast<HotkeyAction>(capturingHotkey_);
        for (size_t i = 0; i < kHotkeyActionCount; ++i) {
            const auto other = static_cast<HotkeyAction>(i);
            if (other == action) continue;
            HotkeyBinding existing{};
            if (ParseHotkeyString(GetHotkeySetting(config_.hotkeys, other), existing) &&
                !existing.IsEmpty() && existing == candidate) {
                captureModifiers_ = mods;
                captureError_ = Tr("settings.gen.hk_conflict_app");
                RebuildAll();
                Render();
                return;
            }
        }

        capturingHotkey_ = -1;
        captureModifiers_ = 0;
        captureError_.clear();
        if (hotkeyHooks_.onSuspendHotkeys) {
            hotkeyHooks_.onSuspendHotkeys(false);
        }
        UserConfig next = config_;
        SetHotkeySetting(next.hotkeys, action, canonical);
        Commit(std::move(next));
    }

    // ---- Win32 Message Handling --------------------------------------------

    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
        case WM_CREATE:
            tooltip_.Create(GetModuleHandleW(nullptr));
            return 0;

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            const int d = dpi_ > 0 ? dpi_ : 96;
            mmi->ptMinTrackSize.x = MulDiv(kMinWidthDip, d, 96);
            mmi->ptMinTrackSize.y = MulDiv(kMinHeightDip, d, 96);
            return 0;
        }

        case WM_SIZE:
            clientW_ = LOWORD(lParam);
            clientH_ = HIWORD(lParam);
            CloseDropdown();
            LayoutGeometry();
            Render();
            if (wParam == SIZE_MINIMIZED || wParam == SIZE_RESTORED || wParam == SIZE_MAXIMIZED) {
                if (windowHooks_.onZOrderSync) windowHooks_.onZOrderSync();
            }
            return 0;

        case WM_EXITSIZEMOVE: {
            if (hwnd_ && !IsIconic(hwnd_) && !IsZoomed(hwnd_)) {
                RECT wr{};
                if (GetWindowRect(hwnd_, &wr) && (wr.right - wr.left) >= 300 && (wr.bottom - wr.top) >= 200) {
                    SettingsWindowBounds bounds{true, wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top};
                    if (bounds != config_.settingsWindowBounds) {
                        config_.settingsWindowBounds = bounds;
                        if (windowHooks_.onBoundsChanged) windowHooks_.onBoundsChanged(bounds);
                    }
                }
            }
            return 0;
        }

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (inlineEdit_) UpdateInlineEditTheme();
            RebuildAll();
            Render();
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            if (canvas_.MemoryDc() && clientW_ > 0 && clientH_ > 0) {
                BitBlt(dc, 0, 0, clientW_, clientH_, canvas_.MemoryDc(), 0, 0, SRCCOPY);
            }
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_TIMER:
            if (wParam == kAnimTimerId) {
                TickAnimation();
                return 0;
            }
            break;

        case WM_CTLCOLOREDIT:
            if (reinterpret_cast<HWND>(lParam) == inlineEdit_) {
                const auto c = ResolveColors();
                HDC edc = reinterpret_cast<HDC>(wParam);
                SetTextColor(edc, c.editTextRef);
                SetBkColor(edc, c.editBgRef);
                return reinterpret_cast<LRESULT>(inlineEditBrush_);
            }
            break;

        case WM_COMMAND:
            if (LOWORD(wParam) == kInlineEditId && reinterpret_cast<HWND>(lParam) == inlineEdit_) {
                if (HIWORD(wParam) == EN_CHANGE && inlineEditIsSearch_) {
                    const int len = GetWindowTextLengthW(inlineEdit_);
                    std::wstring q(static_cast<size_t>(std::max(0, len)), L'\0');
                    if (len > 0) GetWindowTextW(inlineEdit_, q.data(), len + 1);
                    if (q != searchQuery_) {
                        searchQuery_ = std::move(q);
                        scrollTarget_ = 0.0f;
                        scrollCurrent_ = 0.0f;
                        RebuildAll();
                        Render();
                    }
                } else if (HIWORD(wParam) == EN_KILLFOCUS) {
                    DestroyInlineEdit(!inlineEditIsSearch_);
                }
                return 0;
            }
            break;

        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (dropdown_.active) {
                if (dropdown_.maxScroll > 0.5f) {
                    POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                    ScreenToClient(hwnd_, &pt);
                    if (PtInRectF(dropdown_.menuRect, static_cast<float>(pt.x), static_cast<float>(pt.y))) {
                        const float step = -static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA) * DipF(60.0f);
                        dropdown_.scrollY = std::clamp(dropdown_.scrollY + step, 0.0f, dropdown_.maxScroll);
                        Render();
                        return 0;
                    }
                }
                CloseDropdown();
                Render();
                return 0;
            }
            if (hwModal_.active) {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ScreenToClient(hwnd_, &pt);
                const float mx = static_cast<float>(pt.x);
                const float my = static_cast<float>(pt.y);
                const float step = -static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA) * DipF(50.0f);
                if (hwModal_.showTechDetails && hwModal_.jsonMaxScroll > 0.5f && PtInRectF(hwModal_.jsonRect, mx, my)) {
                    hwModal_.jsonScrollY = std::clamp(hwModal_.jsonScrollY + step, 0.0f, hwModal_.jsonMaxScroll);
                    Render();
                } else if (hwModal_.listMaxScroll > 0.5f && PtInRectF(hwModal_.listRect, mx, my)) {
                    hwModal_.listScrollY = std::clamp(hwModal_.listScrollY + step, 0.0f, hwModal_.listMaxScroll);
                    Render();
                } else if (hwModal_.showTechDetails && hwModal_.jsonMaxScroll > 0.5f) {
                    hwModal_.jsonScrollY = std::clamp(hwModal_.jsonScrollY + step, 0.0f, hwModal_.jsonMaxScroll);
                    Render();
                } else if (hwModal_.listMaxScroll > 0.5f) {
                    hwModal_.listScrollY = std::clamp(hwModal_.listScrollY + step, 0.0f, hwModal_.listMaxScroll);
                    Render();
                }
                return 0;
            }
            if (inlineEdit_ && !inlineEditIsSearch_) {
                DestroyInlineEdit(true);
            }
            if (maxScroll_ > 0.5f) {
                const float step = -static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA) * DipF(64.0f);
                scrollTarget_ = std::clamp(scrollTarget_ + step, 0.0f, maxScroll_);
                if (!config_.appearance.animate || !SystemAllowsAnimations()) {
                    scrollCurrent_ = scrollTarget_;
                }
                WakeScrollbar();
                StartAnimTimer();
                Render();
            }
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, wantHandCursor_ ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && capturingHotkey_ >= 0) {
                CancelHotkeyCapture(true);
            } else if (LOWORD(wParam) != WA_INACTIVE && windowHooks_.onZOrderSync) {
                windowHooks_.onZOrderSync();
            }
            break;

        case WM_SYSKEYDOWN:
            if (capturingHotkey_ >= 0) {
                HandleHotkeyCaptureKeyDown(static_cast<uint32_t>(wParam), lParam);
                return 0;
            }
            break;

        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (capturingHotkey_ >= 0) {
                HandleHotkeyCaptureKeyUp();
                return 0;
            }
            break;

        case WM_KEYDOWN: {
            if (capturingHotkey_ >= 0) {
                HandleHotkeyCaptureKeyDown(static_cast<uint32_t>(wParam), lParam);
                return 0;
            }
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (ctrl && (wParam == 'F' || wParam == 'f')) {
                OpenSearchEdit();
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (dropdown_.active) {
                    CloseDropdown();
                    Render();
                    return 0;
                }
                if (hwModal_.active) {
                    CloseHwReportModal();
                    return 0;
                }
                if (!searchQuery_.empty()) {
                    SetSearchQuery(L"");
                    return 0;
                }
                PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                return 0;
            }
            if (maxScroll_ > 0.5f) {
                float nextTarget = scrollTarget_;
                const float vpH = scrollViewport_.bottom - scrollViewport_.top;
                if (wParam == VK_DOWN) nextTarget += DipF(48.0f);
                else if (wParam == VK_UP) nextTarget -= DipF(48.0f);
                else if (wParam == VK_NEXT) nextTarget += vpH * 0.85f;
                else if (wParam == VK_PRIOR) nextTarget -= vpH * 0.85f;
                else if (wParam == VK_HOME) nextTarget = 0.0f;
                else if (wParam == VK_END) nextTarget = maxScroll_;
                else break;
                scrollTarget_ = std::clamp(nextTarget, 0.0f, maxScroll_);
                WakeScrollbar();
                StartAnimTimer();
                Render();
                return 0;
            }
            break;
        }

        case WM_MOUSEMOVE: {
            const float x = static_cast<float>(GET_X_LPARAM(lParam));
            const float y = static_cast<float>(GET_Y_LPARAM(lParam));
            if (!mouseTracked_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&tme);
                mouseTracked_ = true;
            }
            if (draggingScrollbar_ && maxScroll_ > 0.5f) {
                const float trackTop = scrollViewport_.top + DipF(6.0f);
                const float trackBot = scrollViewport_.bottom - DipF(6.0f);
                const float thumbH = ComputeScrollbarThumbRect().bottom - ComputeScrollbarThumbRect().top;
                const float usable = std::max(1.0f, (trackBot - trackTop) - thumbH);
                const float frac = std::clamp((y - scrollbarDragOffset_ - trackTop) / usable, 0.0f, 1.0f);
                scrollTarget_ = frac * maxScroll_;
                scrollCurrent_ = scrollTarget_;
                WakeScrollbar();
                Render();
                return 0;
            }
            if (!draggingSliderKey_.empty()) {
                if (auto* sl = FindSliderByKey(draggingSliderKey_)) {
                    const int v = ComputeSliderValueFromX(*sl, x);
                    if (v != sl->sliderValue) {
                        sl->sliderValue = v;
                        const uint64_t now = GetTickCount64();
                        if (sl->onSliderPreview && now - lastSliderPreviewMs_ >= 24) {
                            lastSliderPreviewMs_ = now;
                            sl->onSliderPreview(v);
                        }
                        Render();
                    }
                }
                return 0;
            }
            if (dropdown_.active) {
                int nextHov = -1;
                if (PtInRectF(dropdown_.menuRect, x, y)) {
                    const float relY = y - (dropdown_.menuRect.top + DipF(5.0f)) + dropdown_.scrollY;
                    const int idx = static_cast<int>(std::floor(relY / DipF(30.0f)));
                    if (idx >= 0 && idx < static_cast<int>(dropdown_.options.size())) nextHov = idx;
                }
                wantHandCursor_ = (nextHov >= 0);
                if (nextHov != dropdown_.hoveredIndex) {
                    dropdown_.hoveredIndex = nextHov;
                    Render();
                }
                return 0;
            }

            const bool wasNearSb = nearScrollbar_;
            nearScrollbar_ = (maxScroll_ > 1.0f && x >= scrollViewport_.right - DipF(18.0f) &&
                              y >= scrollViewport_.top && y <= scrollViewport_.bottom);
            if (nearScrollbar_ && !wasNearSb) WakeScrollbar();

            std::wstring nextHover;
            std::wstring nextTip;
            D2D1_RECT_F tipRect{};
            bool wantHand = false;

            // Check slider hover first
            std::wstring nextSlHover;
            if (!hwModal_.active) {
                if (auto* sl = FindSliderAt(x, y)) {
                    nextSlHover = sl->key;
                    wantHand = true;
                }
            }

            if (nextSlHover.empty()) {
                for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
                    if (it->inScrollArea && !PtInRectF(scrollViewport_, x, y)) continue;
                    if (PtInRectF(it->rect, x, y)) {
                        nextHover = it->id;
                        nextTip = it->tooltip;
                        tipRect = it->rect;
                        wantHand = it->handCursor;
                        break;
                    }
                }
            }

            wantHandCursor_ = wantHand;
            SetCursor(LoadCursorW(nullptr, wantHandCursor_ ? IDC_HAND : IDC_ARROW));
            if (nextHover != hoverId_ || nextSlHover != hoverSliderKey_) {
                hoverId_ = std::move(nextHover);
                hoverSliderKey_ = std::move(nextSlHover);
                if (!nextTip.empty()) {
                    POINT tl{static_cast<LONG>(tipRect.left), static_cast<LONG>(tipRect.top)};
                    POINT br{static_cast<LONG>(tipRect.right), static_cast<LONG>(tipRect.bottom)};
                    ClientToScreen(hwnd_, &tl);
                    ClientToScreen(hwnd_, &br);
                    tooltip_.Track(RECT{tl.x, tl.y, br.x, br.y}, nextTip, dpi_, true);
                } else {
                    tooltip_.Hide();
                }
                Render();
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            mouseTracked_ = false;
            nearScrollbar_ = false;
            tooltip_.Hide();
            if (!hoverId_.empty() || !hoverSliderKey_.empty()) {
                hoverId_.clear();
                hoverSliderKey_.clear();
                Render();
            }
            return 0;

        case WM_LBUTTONDOWN: {
            const float x = static_cast<float>(GET_X_LPARAM(lParam));
            const float y = static_cast<float>(GET_Y_LPARAM(lParam));
            tooltip_.Hide();
            const bool clickingSearchClear = !searchQuery_.empty() && PtInRectF(searchClearRect_, x, y);
            if (inlineEdit_ && !clickingSearchClear && !PtInRectF(inlineEditRect_, x, y)) {
                DestroyInlineEdit(!inlineEditIsSearch_);
            }
            if (!inlineEdit_) SetFocus(hwnd_);
            if (dropdown_.active) {
                if (PtInRectF(dropdown_.menuRect, x, y)) {
                    const float relY = y - (dropdown_.menuRect.top + DipF(5.0f)) + dropdown_.scrollY;
                    const int idx = static_cast<int>(std::floor(relY / DipF(30.0f)));
                    if (idx >= 0 && idx < static_cast<int>(dropdown_.options.size())) {
                        auto fn = std::move(dropdown_.onSelect);
                        CloseDropdown();
                        if (fn) fn(idx);
                        Render();
                        return 0;
                    }
                }
                CloseDropdown();
                Render();
                return 0;
            }

            // Scrollbar grab
            if (!hwModal_.active && maxScroll_ > 1.0f && scrollbarAlpha_ > 0.05f) {
                const auto sbR = ComputeScrollbarThumbRect();
                const D2D1_RECT_F grabR = D2D1::RectF(sbR.left - DipF(6.0f), sbR.top - DipF(4.0f),
                                                      scrollViewport_.right, sbR.bottom + DipF(4.0f));
                if (PtInRectF(grabR, x, y)) {
                    draggingScrollbar_ = true;
                    scrollbarDragOffset_ = y - sbR.top;
                    SetCapture(hwnd_);
                    Render();
                    return 0;
                }
            }

            // Slider press (direct click-to-value + drag)
            if (!hwModal_.active) {
                if (auto* sl = FindSliderAt(x, y)) {
                    draggingSliderKey_ = sl->key;
                    const int v = ComputeSliderValueFromX(*sl, x);
                    sl->sliderValue = v;
                    if (sl->onSliderPreview) sl->onSliderPreview(v);
                    SetCapture(hwnd_);
                    Render();
                    return 0;
                }
            }

            // Hit targets
            for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
                if (it->inScrollArea && !PtInRectF(scrollViewport_, x, y)) continue;
                if (PtInRectF(it->rect, x, y)) {
                    const bool isHotkeyTarget =
                        it->id.ends_with(L".hk") || it->id.ends_with(L".clr");
                    if (capturingHotkey_ >= 0 && !isHotkeyTarget) {
                        CancelHotkeyCapture(true);
                    }
                    pressedId_ = it->id;
                    Render();
                    return 0;
                }
            }
            if (hwModal_.active && !PtInRectF(hwModal_.cardRect, x, y)) {
                CloseHwReportModal();
                return 0;
            }
            if (capturingHotkey_ >= 0) {
                CancelHotkeyCapture(true);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            const float x = static_cast<float>(GET_X_LPARAM(lParam));
            const float y = static_cast<float>(GET_Y_LPARAM(lParam));
            if (draggingScrollbar_) {
                draggingScrollbar_ = false;
                ReleaseCapture();
                WakeScrollbar();
                Render();
                return 0;
            }
            if (!draggingSliderKey_.empty()) {
                const std::wstring key = std::move(draggingSliderKey_);
                ReleaseCapture();
                if (auto* sl = FindSliderByKey(key)) {
                    const int v = ComputeSliderValueFromX(*sl, x);
                    sl->sliderValue = v;
                    if (sl->onSliderCommit) sl->onSliderCommit(v);
                }
                Render();
                return 0;
            }
            if (!pressedId_.empty()) {
                const std::wstring pid = std::move(pressedId_);
                std::function<void()> action;
                for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
                    if (it->id == pid && PtInRectF(it->rect, x, y)) {
                        action = it->onClick;
                        break;
                    }
                }
                if (action) action();
                else Render();
                return 0;
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            draggingScrollbar_ = false;
            draggingSliderKey_.clear();
            pressedId_.clear();
            return 0;

        case WM_CLOSE:
            CancelHotkeyCapture(true);
            DestroyInlineEdit(!inlineEditIsSearch_);
            DestroyWindow(hwnd_);
            return 0;

        case WM_NCDESTROY: {
            if (capturingHotkey_ >= 0) {
                capturingHotkey_ = -1;
                if (hotkeyHooks_.onSuspendHotkeys) hotkeyHooks_.onSuspendHotkeys(false);
            }
            StopAnimTimer();
            DestroyInlineEdit(false);
            tooltip_.Destroy();
            canvas_.Release();
            auto onClosed = std::move(windowHooks_.onClosed);
            handle_ = nullptr;
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            if (ownedByWindow) delete this;
            if (onClosed) onClosed();
            return 0;
        }
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }

    struct DropdownState {
        bool active = false;
        std::wstring key;
        D2D1_RECT_F menuRect{};
        std::vector<std::wstring> options;
        int selectedIndex = 0;
        int hoveredIndex = -1;
        float scrollY = 0.0f;
        float maxScroll = 0.0f;
        std::function<void(int)> onSelect;
    };

    struct HwReportModalState {
        bool active = false;
        bool loading = false;
        bool sending = false;
        int sendCurrent = 0;
        int sendTotal = 0;
        bool showTechDetails = false;
        std::vector<diag::HwReportCandidate> candidates;
        std::vector<bool> checked;
        int previewIndex = 0;
        std::string jsonUtf8;
        std::vector<std::wstring> jsonLines;
        float listScrollY = 0.0f;
        float listMaxScroll = 0.0f;
        float jsonScrollY = 0.0f;
        float jsonMaxScroll = 0.0f;
        std::wstring statusMessage;
        bool statusIsError = false;
        bool statusIsSuccess = false;
        D2D1_RECT_F cardRect{};
        D2D1_RECT_F listRect{};
        D2D1_RECT_F jsonRect{};
    };

    HWND& handle_;
    HWND hwnd_ = nullptr;
    UserConfig config_;
    SettingsWindow::Apply apply_;
    SettingsWindow::PreviewTint previewTint_;
    const CapsuleWindow* capsulePreview_ = nullptr;
    SettingsWindow::PreviewTint previewCapsuleTint_;
    SettingsWindow::PreviewTint previewWidth_;
    bool brightnessSupported_ = false;
    bool hasLaptopBattery_ = false;
    SettingsUpdateHooks updateHooks_;
    UpdateState updateState_;
    SettingsAiHooks aiHooks_;
    AiQuotaSnapshot aiQuotaState_;
    SettingsHotkeyHooks hotkeyHooks_;
    HotkeyStatusArray hotkeyStatuses_{};
    SettingsHwReportHooks hwReportHooks_;
    SettingsWindowHooks windowHooks_;
    CpuTempReading cpuTempReading_{};
    HwReportModalState hwModal_;
    int capturingHotkey_ = -1;
    uint32_t captureModifiers_ = 0;
    std::wstring captureError_;
    bool codexCliInstalled_ = false;
    bool agyCliInstalled_ = false;
    bool applying_ = false;

    int dpi_ = 96;
    int clientW_ = 0;
    int clientH_ = 0;
    int page_ = 0;
    std::wstring searchQuery_;
    std::wstring statusText_;
    bool statusIsError_ = false;

    std::vector<DeviceChoice> initialDevices_;
    std::vector<DeviceChoice> devices_;
    std::vector<SettingsGroup> groups_;
    std::vector<HitTarget> hits_;

    D2D1_RECT_F searchBoxRect_{};
    D2D1_RECT_F searchClearRect_{};
    std::array<D2D1_RECT_F, 6> navRects_{};
    D2D1_RECT_F statusRect_{};
    D2D1_RECT_F sidebarUpdateRect_{};
    D2D1_RECT_F resetBtnRect_{};
    D2D1_RECT_F versionRect_{};
    float sidebarFooterSepY_ = 0.0f;
    D2D1_RECT_F scrollViewport_{};
    RECT previewCapsuleBounds_{};
    bool previewCapsuleVisible_ = false;

    float contentHeight_ = 0.0f;
    float maxScroll_ = 0.0f;
    float scrollCurrent_ = 0.0f;
    float scrollTarget_ = 0.0f;
    float scrollbarAlpha_ = 0.0f;
    uint64_t lastScrollActivityMs_ = 0;
    bool nearScrollbar_ = false;
    bool draggingScrollbar_ = false;
    float scrollbarDragOffset_ = 0.0f;
    bool animTimerRunning_ = false;

    std::wstring hoverId_;
    std::wstring pressedId_;
    std::wstring hoverSliderKey_;
    std::wstring draggingSliderKey_;
    uint64_t lastSliderPreviewMs_ = 0;
    bool mouseTracked_ = false;
    bool wantHandCursor_ = false;

    DropdownState dropdown_;

    HWND inlineEdit_ = nullptr;
    bool inlineEditIsSearch_ = false;
    std::wstring inlineEditKey_;
    D2D1_RECT_F inlineEditRect_{};
    HFONT inlineEditFont_ = nullptr;
    HBRUSH inlineEditBrush_ = nullptr;
    std::function<void(const std::wstring&)> inlineEditCommit_;

    SoftD2DCanvas canvas_;
    TooltipWindow tooltip_;
};

} // namespace

SettingsWindow::~SettingsWindow() { Close(); }

bool SettingsWindow::Show(HINSTANCE instance, HWND owner, const UserConfig& config,
                          const BatterySnapshot& batteries, Apply apply, bool activate, PreviewTint previewTint,
                          const CapsuleWindow* capsulePreview, PreviewTint previewCapsuleTint,
                          PreviewTint previewWidth, bool brightnessSupported,
                          SettingsUpdateHooks updateHooks,
                          SettingsAiHooks aiHooks,
                          SettingsHotkeyHooks hotkeyHooks,
                          SettingsHwReportHooks hwReportHooks,
                          SettingsWindowHooks windowHooks) {
    if (hwnd_ && IsWindow(hwnd_)) {
        if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        if (activate) SetForegroundWindow(hwnd_);
        if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
            session->NotifyZOrderSync();
        }
        return true;
    }

    WNDCLASSEXW wc{sizeof(wc)};
    if (!GetClassInfoExW(instance, kWindowClass, &wc)) {
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
        wc.hIconSm = static_cast<HICON>(LoadImageW(
            instance, MAKEINTRESOURCEW(101), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
        wc.lpfnWndProc = SettingsSession::WndProc;
        wc.lpszClassName = kWindowClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    }

    const HMONITOR monitor = MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY);
    auto session = std::make_unique<SettingsSession>(
        hwnd_, config, batteries, std::move(apply), std::move(previewTint),
        capsulePreview, std::move(previewCapsuleTint), std::move(previewWidth),
        brightnessSupported, std::move(updateHooks), std::move(aiHooks), std::move(hotkeyHooks),
        std::move(hwReportHooks), std::move(windowHooks));

    // Normal standalone Windows 11 window: no owner, no TOPMOST, has Minimize/Maximize & taskbar icon.
    constexpr DWORD kStyle = WS_OVERLAPPEDWINDOW;
    constexpr DWORD kExStyle = WS_EX_APPWINDOW;
    const std::wstring winTitle = Tr("settings.window_title");
    hwnd_ = CreateWindowExW(
        kExStyle, kWindowClass, winTitle.c_str(), kStyle,
        CW_USEDEFAULT, CW_USEDEFAULT, kDefaultWidthDip, kDefaultHeightDip,
        nullptr, nullptr, instance, session.get());
    if (!hwnd_) return false;
    session->ownedByWindow = true;
    session.release()->OpenAt(monitor, activate);
    return true;
}

void SettingsWindow::Close() {
    if (hwnd_) DestroyWindow(hwnd_);
}

bool SettingsWindow::Translate(MSG& message) const {
    if (!hwnd_ || (message.hwnd != hwnd_ && !IsChild(hwnd_, message.hwnd))) return false;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        return session->TranslateKey(message);
    }
    return false;
}

void SettingsWindow::Refresh(const UserConfig& config) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->Refresh(config);
    }
}

void SettingsWindow::SetUpdateState(const UpdateState& state) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SetUpdateState(state);
    }
}

void SettingsWindow::SetCpuTempReading(const CpuTempReading& reading) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SetCpuTempReading(reading);
    }
}

void SettingsWindow::SetAiQuotaState(const AiQuotaSnapshot& snapshot) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SetAiQuotaState(snapshot);
    }
}

void SettingsWindow::SetHotkeyStatuses(const HotkeyStatusArray& statuses) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SetHotkeyStatuses(statuses);
    }
}

void SettingsWindow::SetHwReportCandidates(const std::vector<diag::HwReportCandidate>& candidates) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SetHwReportCandidates(candidates);
    }
}

void SettingsWindow::SetHwReportSendProgress(int current, int total) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SetHwReportSendProgress(current, total);
    }
}

void SettingsWindow::SetHwReportBatchResult(const diag::HwReportBatchResult& result) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SetHwReportBatchResult(result);
    }
}

void SettingsWindow::OpenHwReportModal() {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->OpenHwReportModal();
    }
}

void SettingsWindow::SetHwReportTechDetailsExpanded(bool expanded) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SetHwReportTechDetailsExpanded(expanded);
    }
}

void SettingsWindow::SelectPage(int pageIndex) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SelectPage(pageIndex);
    }
}

void SettingsWindow::FocusUpdatesSection() {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->FocusUpdatesSection();
    }
}

int SettingsWindow::CurrentPage() const {
    if (!hwnd_) return 0;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        return session->CurrentPage();
    }
    return 0;
}

void SettingsWindow::SetSearchQuery(const std::wstring& query) {
    if (!hwnd_) return;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        session->SetSearchQuery(query);
    }
}

int SettingsWindow::SearchResultCount() const {
    if (!hwnd_) return 0;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        return session->SearchResultCount();
    }
    return 0;
}

bool SettingsWindow::VerifyLayoutIntegrity() const {
    if (!hwnd_) return false;
    if (auto* session = reinterpret_cast<SettingsSession*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA))) {
        return session->VerifyLayoutIntegrity();
    }
    return false;
}

} // namespace tamado
