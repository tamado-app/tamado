#include "app/AppController.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <cwctype>

#include <bluetoothapis.h>
#include <dbt.h>
#include <hidsdi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wtsapi32.h>

#include "ai/AiCliSetup.h"
#include "ai/AiQuotaLogic.h"
#include "ai/MiniJson.h"
#include "app/AppCli.h"
#include "app/AppInfo.h"
#include "app/ConfigStore.h"
#include "app/CrashHandler.h"
#include "app/I18n.h"
#include "app/InstallLogic.h"
#include "app/NotificationPolicy.h"
#include "app/QuickActions.h"
#include "battery/BatteryRegistry.h"
#include "diag/DiagnosticsExport.h"
#include "diag/EventLog.h"

namespace tamado {

namespace {

constexpr UINT WM_TRAY_CALLBACK = WM_APP + 1;
constexpr UINT WM_SENSORS_UPDATED = WM_APP + 2;
constexpr UINT WM_AUDIO_UPDATED = WM_APP + 3;
constexpr UINT WM_MEDIA_UPDATED = WM_APP + 4;
constexpr UINT WM_BATTERIES_UPDATED = WM_APP + 5;
constexpr UINT WM_AI_QUOTAS_UPDATED = WM_APP + 6;
constexpr UINT WM_UPDATE_STATE_CHANGED = WM_APP + 7;
constexpr UINT WM_UPDATE_RESTART_READY = WM_APP + 8;
constexpr UINT WM_AI_SETUP_FINISHED = WM_APP + 9;
constexpr UINT WM_CAMERA_UPDATED = WM_APP + 10;
constexpr UINT WM_RADIO_UPDATED = WM_APP + 11;
constexpr UINT WM_DIAG_FINISHED = WM_APP + 12;
constexpr UINT WM_AUDIO_DEVICE_ARRIVED = WM_APP + 13;
constexpr UINT WM_AUDIO_LEVELS = WM_APP + 14;
constexpr UINT WM_HWREPORT_CANDIDATES = WM_APP + 15;
constexpr UINT WM_HWREPORT_SENT = WM_APP + 16;
constexpr UINT WM_HWREPORT_PROGRESS = WM_APP + 17;

constexpr UINT_PTR TIMER_DEBOUNCE_LAYOUT = 1;
constexpr UINT_PTR TIMER_WATCHDOG = 2;
constexpr UINT_PTR TIMER_DEBOUNCE_AUDIO = 3;
constexpr UINT_PTR TIMER_DEBOUNCE_MEDIA = 4;
constexpr UINT_PTR TIMER_COMMIT_WHEEL_VOLUME = 5;
constexpr UINT_PTR TIMER_DAILY_UPDATE_CHECK = 6;
constexpr UINT_PTR TIMER_COUNTDOWN = 7;
constexpr UINT_PTR TIMER_SCREEN_CAPTURE = 8;
constexpr UINT_PTR TIMER_RECOVERY = 9;         // after resume / unlock / reconnect: re-read taskbar, reapply DWM
constexpr UINT_PTR TIMER_AUDIO_LEVELS = 11;    // volume / mute only, without listing the devices
constexpr UINT_PTR TIMER_DISPLAY_SETTLE = 10;  // resolution / monitor / scale change: relayout once stable
constexpr UINT_PTR TIMER_ZORDER_BOOST = 12;    // re-lift capsule after Windows Quick Settings / flyout close animation
constexpr UINT_PTR TIMER_AUTOHIDE_FAST = 13;   // fast GetWindowRect-only tracking while auto-hide taskbar is visible/sliding
constexpr UINT_PTR TIMER_CRASH_TOAST = 14;     // one-shot post-crash notice once the capsule is placed
constexpr UINT_PTR TIMER_NOTIFICATION_NEXT = 15; // short beat before showing the next queued notification toast
constexpr UINT_PTR TIMER_HWREPORT_AUTO = 16;   // one-shot opt-in check for an unknown device (only when user ticked it)

// GUID_CONSOLE_DISPLAY_STATE (winnt.h), defined locally so no INITGUID is needed.
constexpr GUID kGuidConsoleDisplayState = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

bool HasBluetoothRadio() {
    BLUETOOTH_FIND_RADIO_PARAMS params{sizeof(BLUETOOTH_FIND_RADIO_PARAMS)};
    HANDLE radio = nullptr;
    HBLUETOOTH_RADIO_FIND find = BluetoothFindFirstRadio(&params, &radio);
    if (find) {
        if (radio) CloseHandle(radio);
        BluetoothFindRadioClose(find);
        return true;
    }
    return false;
}

} // namespace

void AppController::ApplyFirstRunAutoDetect() {
    // Tailor initial defaults to the actual PC / laptop so new users never see empty placeholder blocks.
    const LaptopPowerInfo pwr = QueryLaptopPowerInfo(false);
    if (pwr.hasBattery) {
        opts_.popup.headerMode = PopupHeaderMode::SmartCompact;
    }

    // AI limits are not switched off here any more: ShouldShowAiQuotaBlock() hides the block live
    // while no CLI is installed and shows it by itself once codex / agy / opencode appears.

    if (!HasBluetoothRadio()) {
        // Without Bluetooth hardware the empty Devices block is hidden once the battery thread has finished
        // its first ordinary cycle without finding anything (it stays available in Settings).
        hideBatteriesIfNoneFound_ = true;
    }

    SaveUserConfig(opts_);
}

bool AppController::Init(HINSTANCE hInstance, const AppOptions& opts, bool isFirstRun) {
    hInstance_ = hInstance;
    opts_ = opts;
    if (isFirstRun) {
        ApplyFirstRunAutoDetect();
    }
    RefreshAiCliPresence();
    wmTaskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");

    const std::wstring dataDir = GetAppDataDir();
    if (!dataDir.empty()) {
        batteryModelPath_ = dataDir + L"\\battery_model.json";
        batteryForecast_.LoadFromFile(batteryModelPath_);
        pendingCrashLogPath_ = TakePendingCrashLog(GetCrashLogsDir(dataDir));
        if (diag::ConsumeInstallHwOptInMarker(dataDir) && !opts_.hwReportAutoUnknown) {
            opts_.hwReportAutoUnknown = true;
            SaveUserConfig(opts_);
        }
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &AppController::WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kControllerWindowClass;
    RegisterClassExW(&wc);

    // A hidden top-level window, not a message-only one: message-only windows never receive broadcasts
    // (WM_DISPLAYCHANGE, WM_SETTINGCHANGE, "TaskbarCreated" after an Explorer restart, WM_ENDSESSION).
    // Never shown: no WS_VISIBLE, a tool window (no taskbar button, no Alt + Tab).
    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kControllerWindowClass,
        L"Tamado Controller",
        WS_POPUP,
        0, 0, 0, 0,
        nullptr,
        nullptr,
        hInstance,
        this);
    if (!hwnd_) return false;
    remoteSession_ = IsRemoteSession();
    diag::LogEvent(
        L"app",
        std::wstring(L"start v") + kAppVersion +
            (IsPortableMode() ? L" portable" : L" installed") +
            (remoteSession_ ? L" rdp" : L" local"));

    CapsuleSlot primarySlot;
    primarySlot.isPrimary = true;
    primarySlot.window = CreateCapsuleWindow();
    capsules_.push_back(std::move(primarySlot));

    PopupActions actions;
    actions.onToggleTheme = [this]() {
        SetThemeStyle(opts_.themeStyle == ThemeStyle::Win11Hybrid
                          ? ThemeStyle::LiquidGlassLite
                          : ThemeStyle::Win11Hybrid);
    };
    actions.onOpenSettings = [this]() { OpenSettings(HasAvailableUpdate()); };
    actions.onToggleMasterMute = [this]() {
        audio_.ToggleMasterMute();
        RefreshAudioState();
    };
    actions.onSetVolume = [this](float v) {
        audio_.SetMasterVolume(v);
    };
    actions.onSetAppVolume = [this](uint32_t pid, float v) {
        audio_.SetAppSessionVolume(pid, v);
    };
    actions.onToggleAppMute = [this](uint32_t pid) {
        audio_.ToggleAppSessionMute(pid);
        RefreshAudioState(true);
    };
    actions.onMixerExpandedChanged = [this](bool expanded) {
        if (expanded) {
            RefreshAudioState(true);
        }
    };
    actions.onSelectOutput = [this](const std::wstring& id) {
        audio_.SetDefaultOutput(id);
        RefreshAudioState(popup_.IsMixerExpanded());
    };
    actions.onSelectInput = [this](const std::wstring& id) {
        audio_.SetDefaultInput(id);
        RefreshAudioState(popup_.IsMixerExpanded());
    };
    actions.onToggleMicMute = [this]() {
        audio_.ToggleMicMute();
        RefreshAudioState();
    };
    actions.onToggleCamera = [this]() {
        CameraController::OpenPrivacySettings();
    };
    actions.onToggleBluetooth = [this]() {
        radio_.ToggleBluetooth();
    };
    actions.onToggleWifi = [this]() {
        radio_.ToggleWifi();
    };
    actions.onMediaPrev = [this]() { media_.Previous(); };
    actions.onMediaPlayPause = [this]() { media_.PlayPause(); };
    actions.onMediaNext = [this]() { media_.Next(); };
    actions.onRefreshBatteries = [this]() { battery_.RequestRefresh(); };
    actions.onExportDiagnostics = [this]() { StartDiagnosticsExport(); };
    actions.onRefreshAiQuotas = [this]() { aiQuota_.RequestRefresh(); };
    actions.onSetKeepAwake = [this](KeepAwakeMode m) {
        keepAwake_.SetMode(m, 0);
        SyncCountdownTimer();
        PushStateToUi();
    };
    actions.onSetKeepAwakeTimed = [this](KeepAwakeMode m, int mins) {
        keepAwake_.SetMode(m, mins);
        lastKeepAwakeTickSec_ = static_cast<int64_t>(std::time(nullptr));
        SyncCountdownTimer();
        PushStateToUi();
    };
    actions.onToggleKeepAwakeInCapsule = [this](bool show) {
        opts_.keepAwakeShowInCapsule = show;
        SaveUserConfig(opts_);
        PushStateToUi();
    };
    actions.onChangeKeepAwakeCustomMinutes = [this](int mins) {
        opts_.keepAwakeCustomMinutes = std::clamp(mins, 15, 720);
        SaveUserConfig(opts_);
    };
    actions.onStartFocusWork = [this](int mins) {
        toast_.Destroy();
        focusTimer_.StartWork(mins, static_cast<int64_t>(std::time(nullptr)));
        SyncCountdownTimer();
        PushStateToUi();
    };
    actions.onStartFocusBreak = [this](int mins) {
        toast_.Destroy();
        focusTimer_.StartBreak(mins, static_cast<int64_t>(std::time(nullptr)));
        SyncCountdownTimer();
        PushStateToUi();
    };
    actions.onToggleFocusPause = [this]() {
        focusTimer_.TogglePause(static_cast<int64_t>(std::time(nullptr)));
        SyncCountdownTimer();
        PushStateToUi();
    };
    actions.onExtendFocus = [this](int mins) {
        focusTimer_.AddMinutes(mins, static_cast<int64_t>(std::time(nullptr)));
        SyncCountdownTimer();
        PushStateToUi();
    };
    actions.onStopFocus = [this]() {
        toast_.Destroy();
        focusTimer_.Stop();
        SyncCountdownTimer();
        PushStateToUi();
    };
    actions.onToggleFocusInCapsule = [this](bool show) {
        opts_.focusShowInCapsule = show;
        SaveUserConfig(opts_);
        PushStateToUi();
    };
    actions.onChangeFocusCustomMinutes = [this](int mins) {
        opts_.focusCustomMinutes = std::clamp(mins, 5, 180);
        SaveUserConfig(opts_);
    };
    actions.onSetFocusSoundMode = [this](FocusSoundMode mode) {
        opts_.focusSoundMode = mode;
        SaveUserConfig(opts_);
    };
    actions.onRunCustomButton = [](const std::wstring& target) {
        if (IsWindowsSettingsTarget(target)) {
            ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    };
    actions.onRunQuickSlot = [this](const PopupQuickSlot& slot) {
        if (slot.type == QuickActionType::Screenshot || slot.type == QuickActionType::ScreenRecord) {
            const uint64_t nowMs = GetTickCount64();
            if (lastScreenCaptureMs_ != 0 && (nowMs - lastScreenCaptureMs_) < 1200ULL) {
                return;
            }
            lastScreenCaptureMs_ = nowMs;
            pendingScreenCapture_ = slot.type;
            if (hwnd_) {
                // Allow DWM to finish hiding the popup and mouse button release before launching Snipping Tool.
                SetTimer(hwnd_, TIMER_SCREEN_CAPTURE, 140, nullptr);
            } else {
                LaunchPopupQuickSlot(slot);
            }
            return;
        }
        LaunchPopupQuickSlot(slot);
    };
    actions.onPinBatteryFirst = [this](const std::wstring& id) {
        UserConfig config = opts_;
        std::erase(config.hiddenCapsuleBatteryIds, id);
        std::erase(config.batteryPriorityIds, id);
        config.batteryPriorityIds.insert(config.batteryPriorityIds.begin(), id);
        ApplySettings(config);
    };
    actions.onToggleBatteryInCapsule = [this](const std::wstring& id) {
        UserConfig config = opts_;
        const auto it = std::find(config.hiddenCapsuleBatteryIds.begin(), config.hiddenCapsuleBatteryIds.end(), id);
        if (it != config.hiddenCapsuleBatteryIds.end()) {
            config.hiddenCapsuleBatteryIds.erase(it);
        } else {
            config.hiddenCapsuleBatteryIds.push_back(id);
        }
        ApplySettings(config);
    };
    actions.onHideBattery = [this](const std::wstring& id) {
        if (id.empty()) return;
        UserConfig config = opts_;
        if (std::find(config.hiddenBatteryIds.begin(), config.hiddenBatteryIds.end(), id) == config.hiddenBatteryIds.end()) {
            config.hiddenBatteryIds.push_back(id);
        }
        ApplySettings(config);
    };
    actions.onForgetBattery = [this](const std::wstring& id) {
        ForgetBatteryDevice(id);
    };
    actions.onRenameBattery = [this](const std::wstring& id, const std::wstring& customName) {
        if (id.empty()) return;
        UserConfig config = opts_;
        std::wstring trimmed = customName;
        while (!trimmed.empty() && std::iswspace(trimmed.front())) trimmed.erase(trimmed.begin());
        while (!trimmed.empty() && std::iswspace(trimmed.back())) trimmed.pop_back();
        if (trimmed.size() > 64) trimmed.resize(64);
        if (trimmed.empty()) {
            config.customBatteryNames.erase(id);
        } else {
            config.customBatteryNames[id] = std::move(trimmed);
        }
        ApplySettings(config);
    };
    actions.onResetBatteryForecast = [this](const std::wstring& key) {
        batteryForecast_.ResetDevice(key);
        if (!batteryModelPath_.empty()) {
            batteryForecast_.SaveIfDirty(batteryModelPath_);
        }
        PushStateToUi();
    };
    actions.onPinAiInCapsule = [this](const std::string& providerId) {
        UserConfig config = opts_;
        if (config.capsuleQuotaProvider == providerId) {
            config.capsuleQuotaProvider.clear();
        } else {
            config.capsuleQuotaProvider = providerId;
            config.aiQuotasShowInCapsule = true;
        }
        ApplySettings(config);
    };
    actions.onSetupAiProvider = [this](const std::string& providerId) {
        TriggerAiProviderSetup(providerId);
    };
    actions.onTopProcessesWantedChanged = [this](bool wanted) {
        topProcsWanted_.store(wanted);
        if (wanted) {
            {
                std::lock_guard lock(sensorCvMutex_);
                sensorWakeRequested_.store(true);
            }
            sensorCv_.notify_all();
        }
    };
    actions.onSetPowerMode = [this](PowerModePreset mode) {
        const bool ok = SetWindowsPowerMode(mode);
        RefreshLaptopPower(false);
        if (ok) {
            laptopPower_.powerMode = mode;
        }
        PushStateToUi();
    };
    actions.onSetBrightness = [this](int pct) {
        if (laptopPower_.hasBattery) {
            SetLaptopBrightness(pct);
            laptopPower_.brightnessPercent = std::clamp(pct, 0, 100);
        }
    };

    popup_.Create(
        hInstance,
        opts_.renderer,
        opts_.themeStyle,
        opts_.releasePopupResources,
        std::move(actions));
    popup_.ApplySettings(opts_);
    for (auto& slot : capsules_) {
        if (slot.window) slot.window->ApplySettings(opts_);
    }
    SyncCapsuleHwndsToPopup();

    tray_.Create(hwnd_, WM_TRAY_CALLBACK);
    if (const std::wstring failed = TakePendingUpdateError(UpdateLogPath(dataDir)); !failed.empty()) {
        tray_.ShowNotice(Tr("update.failed_title").c_str(), failed + L"\n" + Tr("update.failed_running_prev"));
    }
    if (const std::wstring notice = TakeConfigNotice(); !notice.empty()) tray_.ShowNotice(Tr("config.notice_title").c_str(), notice);
    RegisterHidNotifications();

    RefreshLaptopPower(true);
    ConfigureModules(nullptr);
    RefreshCameraState(true);
    RefreshQuickActionAvailability();

    tracker_.Initialize(
        hwnd_,
        [this]() { ScheduleLayoutUpdate(); },
        [this]() { ScheduleZOrderBoost(); });
    UpdateLayoutNow();

    SetTimer(hwnd_, TIMER_WATCHDOG, 300, nullptr);
    SetTimer(hwnd_, TIMER_DAILY_UPDATE_CHECK, 15000, nullptr);
    if (opts_.hwReportAutoUnknown && diag::IsHwReportAllowed() && !diag::DefaultHwCollectorUrl().empty()) {
        SetTimer(hwnd_, TIMER_HWREPORT_AUTO, 90000, nullptr);
    }
    if (!pendingCrashLogPath_.empty()) {
        SetTimer(hwnd_, TIMER_CRASH_TOAST, 1200, nullptr);
    }
    RegisterSystemNotifications();
    hotkeys_.Apply(hwnd_, opts_.hotkeys);
    return true;
}

int AppController::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!settings_.Translate(msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return static_cast<int>(msg.wParam);
}

namespace {

// A driver, the Bluetooth service or a media player may never answer, and then a worker thread never joins.
// The process must still end: it holds the single-instance mutex and the exe file an update replaces.
constexpr DWORD kExitDeadlineMs = 5000;

void ArmExitWatchdog() {
    static std::atomic<bool> armed{false};
    if (armed.exchange(true)) return;
    std::thread([]() {
        Sleep(kExitDeadlineMs);
        TerminateProcess(GetCurrentProcess(), 0);
    }).detach();
}

} // namespace

void AppController::HideEverything() {
    toast_.Destroy();
    activeToastIsFocus_ = false;
    notifications_.ClearActiveNotification();
    popup_.Hide();
    for (auto& slot : capsules_) {
        if (slot.window) slot.window->Hide();
    }
    tray_.Destroy();
}

void AppController::Shutdown() {
    // Everything worth keeping is saved before the watchdog may cut the rest short.
    if (!batteryModelPath_.empty()) {
        batteryForecast_.MarkDirtyIfTracked();
        batteryForecast_.SaveIfDirty(batteryModelPath_);
    }
    ArmExitWatchdog();
    HideEverything();
    hotkeys_.UnregisterAll();
    UnregisterSystemNotifications();
    if (hidNotify_) {
        UnregisterDeviceNotification(hidNotify_);
        hidNotify_ = nullptr;
    }
    if (diagThread_.joinable()) diagThread_.join();
    StopHwReportWorker();
    StopAiSetupWatcher();
    StopUpdateWorker();
    settings_.Close();
    StopSensorWorker();
    aiQuota_.Shutdown();
    battery_.Shutdown();
    if (hwnd_) {
        KillTimer(hwnd_, TIMER_DEBOUNCE_LAYOUT);
        KillTimer(hwnd_, TIMER_WATCHDOG);
        KillTimer(hwnd_, TIMER_DEBOUNCE_AUDIO);
        KillTimer(hwnd_, TIMER_AUDIO_LEVELS);
        KillTimer(hwnd_, TIMER_DEBOUNCE_MEDIA);
        KillTimer(hwnd_, TIMER_COMMIT_WHEEL_VOLUME);
        KillTimer(hwnd_, TIMER_DAILY_UPDATE_CHECK);
        KillTimer(hwnd_, TIMER_COUNTDOWN);
        KillTimer(hwnd_, TIMER_SCREEN_CAPTURE);
        KillTimer(hwnd_, TIMER_RECOVERY);
        KillTimer(hwnd_, TIMER_DISPLAY_SETTLE);
        KillTimer(hwnd_, TIMER_ZORDER_BOOST);
        KillTimer(hwnd_, TIMER_AUTOHIDE_FAST);
        KillTimer(hwnd_, TIMER_CRASH_TOAST);
        KillTimer(hwnd_, TIMER_HWREPORT_AUTO);
    }
    autoHideFastTimerActive_ = false;
    countdownTimerActive_ = false;
    toast_.Destroy();
    ReleaseFocusSoundBuffer();
    keepAwake_.SetMode(KeepAwakeMode::Off);
    radio_.Shutdown();
    camera_.Shutdown();
    media_.Shutdown();
    audio_.Shutdown();
    tracker_.Shutdown();
    tray_.Destroy();
    popup_.Destroy();
    for (auto& slot : capsules_) {
        if (slot.window) slot.window->Destroy();
    }
    capsules_.clear();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

LRESULT CALLBACK AppController::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppController* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<AppController*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<AppController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AppController::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (wmTaskbarCreated_ != 0 && msg == wmTaskbarCreated_) {
        diag::LogEvent(L"taskbar", L"TaskbarCreated (Explorer restarted)");
        tracker_.RefreshTaskbarHandle();
        tray_.Destroy();
        tray_.Create(hwnd_, WM_TRAY_CALLBACK);
        ScheduleLayoutUpdate();
        return 0;
    }

    switch (msg) {
    case WM_SENSORS_UPDATED: {
        if (!SensorsWanted(opts_)) return 0;
        {
            std::lock_guard<std::mutex> lock(sensorsMutex_);
            sensorsSnap_ = pendingSensors_;
        }
        if (settings_.Hwnd()) {
            settings_.SetCpuTempReading({sensorsSnap_.cpuTempC, sensorsSnap_.cpuTempSource, sensorsSnap_.cpuTempIsAcpi});
        }
        PushStateToUi();
        return 0;
    }

    case WM_AUDIO_UPDATED:
        if (AudioWanted(opts_)) SetTimer(hwnd_, TIMER_DEBOUNCE_AUDIO, 120, nullptr);
        return 0;

    case WM_AUDIO_LEVELS:
        // The timer is not restarted by every event: a call app that never stops adjusting still gets updates.
        if (AudioWanted(opts_) && !audioLevelsPending_) {
            audioLevelsPending_ = SetTimer(hwnd_, TIMER_AUDIO_LEVELS, 120, nullptr) != 0;
        }
        return 0;

    case WM_AUDIO_DEVICE_ARRIVED:
        // Headphones connected (AirPods, any Bluetooth headset): read their battery now, not after a full interval.
        if (opts_.batteriesEnabled) battery_.NotifyAudioDeviceArrived();
        return 0;

    case WM_MEDIA_UPDATED:
        if (opts_.popup.media) SetTimer(hwnd_, TIMER_DEBOUNCE_MEDIA, 80, nullptr);
        return 0;

    case WM_BATTERIES_UPDATED: {
        if (!opts_.batteriesEnabled) return 0;
        batterySnap_ = battery_.GetSnapshot();
        if (hideBatteriesIfNoneFound_ && !batterySnap_.isRefreshing) {
            hideBatteriesIfNoneFound_ = false;
            if (batterySnap_.devices.empty()) {
                UserConfig config = opts_;
                config.batteriesShowInCapsule = false;
                config.batteriesShowInPopup = false;
                ApplySettings(config);
            }
        }
        const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
        const int maxGap = std::max(900, BatteryPollIntervalSec(opts_.batteryPollPreset) * 3);
        const BatteryActivityContext act = QueryBatteryActivityContext();
        batteryForecast_.ObserveSnapshot(batterySnap_, nowSec, act, maxGap);
        if (batteryForecast_.IsDirty() && !batteryModelPath_.empty()) {
            batteryForecast_.SaveIfDirty(batteryModelPath_);
        }
        if (!batterySnap_.isRefreshing) {
            const int cnt = static_cast<int>(batterySnap_.devices.size());
            if (cnt != lastLoggedBatteryCount_) {
                lastLoggedBatteryCount_ = cnt;
                diag::LogEvent(L"battery", L"devices=" + std::to_wstring(cnt));
            }
        }
        const BatterySnapshot visibleBatteries = BuildVisibleBatteries();
        notifications_.ObserveBatteries(visibleBatteries, opts_.batteryLowThreshold, opts_.notifications, nowSec);
        DrainNotificationQueue();
        PushStateToUi();
        return 0;
    }

    case WM_AI_QUOTAS_UPDATED: {
        if (!opts_.aiQuotasEnabled) return 0;
        const bool wasVisible = AiBlockVisible();
        aiQuotaSnap_ = aiQuota_.GetSnapshot();
        std::wstring aiIssues;
        for (const auto& p : aiQuotaSnap_.providers) {
            if (p.status == AiQuotaStatus::Error || p.status == AiQuotaStatus::RateLimited ||
                p.status == AiQuotaStatus::AuthRequired) {
                if (!aiIssues.empty()) aiIssues += L", ";
                aiIssues += std::wstring(p.providerId.begin(), p.providerId.end()) + L"=" +
                            FormatQuotaStatus(p.status);
            }
        }
        if (aiIssues != lastLoggedAiIssue_) {
            lastLoggedAiIssue_ = aiIssues;
            diag::LogEvent(L"ai", aiIssues.empty() ? L"ok" : aiIssues);
        }
        settings_.SetAiQuotaState(aiQuotaSnap_);
        const bool aiBlockVisible = AiBlockVisible();
        if (wasVisible != aiBlockVisible) UpdateLayoutNow();  // the capsule reserves width for AI items
        const bool aiNotifVisible =
            opts_.aiQuotasEnabled && (opts_.aiQuotasShowInPopup || opts_.aiQuotasShowInCapsule) && aiBlockVisible;
        notifications_.ObserveAiQuotas(
            aiQuotaSnap_, aiNotifVisible, opts_.notifications, static_cast<int64_t>(std::time(nullptr)));
        DrainNotificationQueue();
        PushStateToUi();
        return 0;
    }

    case WM_AI_SETUP_FINISHED:
        if (RefreshAiCliPresence()) UpdateLayoutNow();
        PushStateToUi();
        if (opts_.aiQuotasEnabled) {
            aiQuota_.RequestRefresh(true);
            settings_.SetAiQuotaState(aiQuota_.GetSnapshot());
        }
        return 0;

    case WM_CAMERA_UPDATED:
        if (CameraWanted(opts_)) {
            RefreshCameraState(false);
        }
        return 0;

    case WM_RADIO_UPDATED:
        if (RadioWanted(opts_)) {
            radioSnap_ = radio_.GetSnapshot();
            PushStateToUi();
        }
        return 0;

    case WM_UPDATE_STATE_CHANGED: {
        const bool autoCheckFailed = (wParam != 0);
        UpdateState snap;
        {
            std::lock_guard<std::mutex> lock(updateMutex_);
            snap = updateState_;
        }
        if (!autoCheckFailed && UpdateCheckSucceeded(snap.status)) {
            updateAutoFailStreak_ = 0;
            if (snap.checkedAtUnix > opts_.lastUpdateCheckUnix) {
                opts_.lastUpdateCheckUnix = snap.checkedAtUnix;
                SaveUserConfig(opts_);
            }
            if (hwnd_) {
                SetTimer(hwnd_, TIMER_DAILY_UPDATE_CHECK,
                         NextAutoUpdateTimerDelayMs(false, 0), nullptr);
            }
        } else if (autoCheckFailed) {
            ++updateAutoFailStreak_;
            const uint32_t delayMs = NextAutoUpdateTimerDelayMs(true, updateAutoFailStreak_);
            diag::LogEvent(L"update", L"auto-check failed (offline), retry in " +
                                      std::to_wstring(delayMs / 60000u) + L" min");
            if (hwnd_) {
                SetTimer(hwnd_, TIMER_DAILY_UPDATE_CHECK, delayMs, nullptr);
            }
        }
        if (snap.status == UpdateStatus::Available) {
            diag::LogEvent(L"update", L"available " + AvailableUpdateVersionW());
        } else if (snap.status == UpdateStatus::Error && !snap.message.empty()) {
            diag::LogEvent(L"update", L"error: " + snap.message);
        }
        settings_.SetUpdateState(snap);
        popup_.SetAvailableUpdateVersion(AvailableUpdateVersionW());
        MaybeShowUpdateToast();
        return 0;
    }

    case WM_UPDATE_RESTART_READY:
        SaveUserConfig(opts_);
        DestroyWindow(hwnd_);
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_DEBOUNCE_LAYOUT) {
            KillTimer(hwnd_, TIMER_DEBOUNCE_LAYOUT);
            if (!activity_.IsPaused() && !DisplaySettling()) UpdateLayoutNow();
            return 0;
        }
        if (wParam == TIMER_RECOVERY) {
            KillTimer(hwnd_, TIMER_RECOVERY);
            RunRecoveryStep();
            return 0;
        }
        if (wParam == TIMER_DISPLAY_SETTLE) {
            KillTimer(hwnd_, TIMER_DISPLAY_SETTLE);
            displaySettleUntilMs_ = 0;
            if (!activity_.IsPaused()) {
                tracker_.RefreshTaskbarHandles();
                UpdateLayoutNow();
                if (notifications_.HasPending()) {
                    DrainNotificationQueue();
                }
            }
            return 0;
        }
        if (wParam == TIMER_ZORDER_BOOST) {
            KillTimer(hwnd_, TIMER_ZORDER_BOOST);
            if (!activity_.IsPaused() && !DisplaySettling()) {
                EnsureCapsuleAboveTaskbar();
            }
            return 0;
        }
        if (wParam == TIMER_AUTOHIDE_FAST) {
            if (!activity_.IsPaused() && !DisplaySettling()) {
                UpdateAutoHideFast();
            } else {
                SyncAutoHideFastTimer(false);
            }
            return 0;
        }
        if (wParam == TIMER_DEBOUNCE_AUDIO) {
            KillTimer(hwnd_, TIMER_DEBOUNCE_AUDIO);
            RefreshAudioState(popup_.IsMixerExpanded());
            return 0;
        }
        if (wParam == TIMER_AUDIO_LEVELS) {
            KillTimer(hwnd_, TIMER_AUDIO_LEVELS);
            audioLevelsPending_ = false;
            if (!AudioWanted(opts_)) return 0;
            if (popup_.IsMixerExpanded()) RefreshAudioState(true);  // the app sliders are visible
            else if (audio_.UpdateLevels(audioSnap_)) PushStateToUi();
            return 0;
        }
        if (wParam == TIMER_DEBOUNCE_MEDIA) {
            KillTimer(hwnd_, TIMER_DEBOUNCE_MEDIA);
            mediaSnap_ = media_.GetSnapshot();
            PushStateToUi();
            return 0;
        }
        if (wParam == TIMER_COMMIT_WHEEL_VOLUME) {
            KillTimer(hwnd_, TIMER_COMMIT_WHEEL_VOLUME);
            if (pendingWheelVolume_ >= 0.0f) {
                const float v = pendingWheelVolume_;
                pendingWheelVolume_ = -1.0f;
                lastWheelVolumeCommitMs_ = GetTickCount64();
                audio_.SetMasterVolume(v);
            }
            return 0;
        }
        if (wParam == TIMER_WATCHDOG) {
            CheckWatchdog();
            return 0;
        }
        if (wParam == TIMER_COUNTDOWN) {
            OnCountdownTick();
            return 0;
        }
        if (wParam == TIMER_SCREEN_CAPTURE) {
            KillTimer(hwnd_, TIMER_SCREEN_CAPTURE);
            const QuickActionType capType = pendingScreenCapture_;
            pendingScreenCapture_ = QuickActionType::None;
            if (capType == QuickActionType::Screenshot || capType == QuickActionType::ScreenRecord) {
                PopupQuickSlot s{};
                s.type = capType;
                LaunchPopupQuickSlot(s);
            }
            return 0;
        }
        if (wParam == TIMER_DAILY_UPDATE_CHECK) {
            KillTimer(hwnd_, TIMER_DAILY_UPDATE_CHECK);
            MaybeScheduleDailyUpdateCheck();
            SetTimer(hwnd_, TIMER_DAILY_UPDATE_CHECK,
                     NextAutoUpdateTimerDelayMs(false, 0), nullptr);
            return 0;
        }
        if (wParam == TIMER_CRASH_TOAST) {
            KillTimer(hwnd_, TIMER_CRASH_TOAST);
            MaybeShowCrashToast();
            return 0;
        }
        if (wParam == TIMER_HWREPORT_AUTO) {
            KillTimer(hwnd_, TIMER_HWREPORT_AUTO);
            MaybeTriggerAutoHwReportAsync();
            return 0;
        }
        if (wParam == TIMER_NOTIFICATION_NEXT) {
            KillTimer(hwnd_, TIMER_NOTIFICATION_NEXT);
            DrainNotificationQueue();
            return 0;
        }
        break;

    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        // Debounced: a game switching resolution must not see the capsule re-shown mid-switch.
        diag::LogEvent(L"display", msg == WM_DISPLAYCHANGE ? L"WM_DISPLAYCHANGE" : L"WM_DPICHANGED");
        BeginDisplaySettle();
        return 0;

    case WM_SETTINGCHANGE:
        // Capsules and the panel receive this broadcast themselves (theme); here only the taskbar
        // layout (alignment "TraySettings", work area, auto-hide) is re-read.
        if (lParam && _wcsicmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0) {
            diag::LogEvent(L"theme", ResolveDarkMode(opts_.appearance.theme) ? L"dark" : L"light");
        }
        tracker_.InvalidateAutoHideState();
        ScheduleLayoutUpdate();
        return 0;

    case WM_POWERBROADCAST:
        if (wParam == PBT_APMSUSPEND) {
            SetActivityPause(PauseReason::Suspended, true);
        } else if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
            SetActivityPause(PauseReason::Suspended, false);
        } else if (wParam == PBT_POWERSETTINGCHANGE && lParam) {
            const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(lParam);
            if (IsEqualGUID(setting->PowerSetting, kGuidConsoleDisplayState) && setting->DataLength >= sizeof(DWORD)) {
                DWORD state = 1;
                memcpy(&state, setting->Data, sizeof(state));
                SetActivityPause(PauseReason::DisplayOff, DisplayStateMeansOff(state, IsRemoteSession()));
            }
        }
        return TRUE;

    case WM_WTSSESSION_CHANGE: {
        const SessionEventEffect effect = MapSessionEvent(static_cast<uint32_t>(wParam));
        if (effect.touchesLock) SetActivityPause(PauseReason::Locked, effect.locked);
        if (effect.clearsDisplayOff) SetActivityPause(PauseReason::DisplayOff, false);
        if (effect.touchesConnection) SetActivityPause(PauseReason::Disconnected, effect.disconnected);
        if (effect.refreshRenderMode) ApplyRenderModeChange();
        return 0;
    }

    case WM_ENDSESSION:
        // Windows is shutting down or signing out: the process ends right after this returns.
        if (wParam && !batteryModelPath_.empty()) {
            batteryForecast_.MarkDirtyIfTracked();
            batteryForecast_.SaveIfDirty(batteryModelPath_);
        }
        return 0;

    case WM_DEVICECHANGE:
        if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) {
            battery_.NotifyDevicesChanged();
        }
        return TRUE;

    case WM_DIAG_FINISHED: {
        // Any program of this user can post messages here: the result never travels as a pointer.
        std::unique_ptr<diag::DiagExportResult> res;
        {
            std::lock_guard<std::mutex> lock(diagMutex_);
            res = std::move(diagResult_);
        }
        if (!res) return 0;
        if (res->ok) {
            if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(res->zipPath.c_str())) {
                SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
                ILFree(pidl);
            } else {
                ShellExecuteW(nullptr, L"open", res->folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
        } else {
            const std::wstring text = Tr("diag.export_failed") +
                (!res->error.empty() ? (L": " + res->error) : std::wstring(L"."));
            MessageBoxW(nullptr, text.c_str(), L"Tamado", MB_OK | MB_ICONWARNING);
        }
        return 0;
    }

    case WM_HWREPORT_CANDIDATES: {
        std::vector<diag::HwReportCandidate> cands;
        {
            std::lock_guard<std::mutex> lock(hwReportMutex_);
            cands = hwReportCandidates_;
        }
        settings_.SetHwReportCandidates(cands);
        return 0;
    }

    case WM_HWREPORT_PROGRESS: {
        settings_.SetHwReportSendProgress(static_cast<int>(wParam), static_cast<int>(lParam));
        return 0;
    }

    case WM_HWREPORT_SENT: {
        std::unique_ptr<diag::HwReportBatchResult> res;
        {
            std::lock_guard<std::mutex> lock(hwReportMutex_);
            res = std::move(hwReportBatchResult_);
        }
        if (res) {
            settings_.SetHwReportBatchResult(*res);
        }
        return 0;
    }

    case WM_TRAY_CALLBACK:
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
            ShowContextMenu();
        } else if (lParam == WM_LBUTTONUP) {
            TogglePopup();
        }
        return 0;

    case WM_HOTKEY: {
        if (activity_.IsPaused()) return 0;
        HotkeyAction action = HotkeyAction::TogglePopup;
        if (HotkeyManager::ActionFromHotkeyId(wParam, action)) {
            HandleHotkey(action);
        }
        return 0;
    }

    case WM_COMMAND:
        HandleMenuCommand(LOWORD(wParam));
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd_);
        return 0;

    case WM_DESTROY:
        HideEverything();  // the tray icon is removed while its window still exists
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

void AppController::ConfigureModules(const UserConfig* previous) {
    const HWND owner = hwnd_;
    if (!previous || AudioWanted(*previous) != AudioWanted(opts_)) {
        if (AudioWanted(opts_)) {
            audio_.Initialize([owner]() { PostMessageW(owner, WM_AUDIO_UPDATED, 0, 0); },
                              [owner]() { PostMessageW(owner, WM_AUDIO_DEVICE_ARRIVED, 0, 0); },
                              [owner]() { PostMessageW(owner, WM_AUDIO_LEVELS, 0, 0); });
            audioSnap_ = audio_.QuerySnapshot(false);
        } else {
            KillTimer(owner, TIMER_DEBOUNCE_AUDIO);
            KillTimer(owner, TIMER_AUDIO_LEVELS);
            audioLevelsPending_ = false;
            audio_.Shutdown();
            audioSnap_ = {};
        }
    }
    if (!previous || previous->popup.media != opts_.popup.media) {
        if (opts_.popup.media) {
            media_.Initialize([owner]() { PostMessageW(owner, WM_MEDIA_UPDATED, 0, 0); });
        } else {
            KillTimer(owner, TIMER_DEBOUNCE_MEDIA);
            media_.Shutdown();
            mediaSnap_ = {};
        }
    }
    UpdateSensorWorkerMask();
    sensorPollPreset_.store(static_cast<int>(opts_.sensorPollPreset));
    if (!previous || SensorsWanted(*previous) != SensorsWanted(opts_)) {
        if (SensorsWanted(opts_)) StartSensorWorker();
        else {
            StopSensorWorker();
            sensorsSnap_ = {};
        }
    } else if (SensorsWanted(opts_)) {
        const bool maskChanged =
            previous->popup.sensors != opts_.popup.sensors ||
            previous->capsule.cpu != opts_.capsule.cpu ||
            previous->capsule.cpuTemp != opts_.capsule.cpuTemp ||
            previous->capsule.ram != opts_.capsule.ram ||
            previous->capsule.vram != opts_.capsule.vram ||
            previous->capsule.gpuTemp != opts_.capsule.gpuTemp ||
            previous->cpuTempExternalEnabled != opts_.cpuTempExternalEnabled ||
            previous->cpuTempAcpiEnabled != opts_.cpuTempAcpiEnabled ||
            previous->sensorPollPreset != opts_.sensorPollPreset;
        if (maskChanged) {
            {
                std::lock_guard lock(sensorCvMutex_);
                sensorWakeRequested_.store(true);
            }
            sensorCv_.notify_all();
        }
    }
    if (!previous || previous->batteriesEnabled != opts_.batteriesEnabled ||
        previous->logitechHidppEnabled != opts_.logitechHidppEnabled ||
        previous->wirelessHidEnabled != opts_.wirelessHidEnabled ||
        previous->wirelessExperimentalEnabled != opts_.wirelessExperimentalEnabled ||
        previous->batteryPauseInFullscreen != opts_.batteryPauseInFullscreen ||
        previous->appleBleEnabled != opts_.appleBleEnabled ||
        previous->twsRfcommEnabled != opts_.twsRfcommEnabled ||
        previous->batteryPollPreset != opts_.batteryPollPreset) {
        battery_.Shutdown();
        batterySnap_ = {};
        if (opts_.batteriesEnabled) {
            BatteryModuleConfig cfg;
            cfg.enableLogitechHidpp = opts_.logitechHidppEnabled;
            cfg.enableWirelessHid = opts_.wirelessHidEnabled;
            cfg.enableWirelessExperimental = opts_.wirelessExperimentalEnabled;
            cfg.pauseActiveInFullscreen = opts_.batteryPauseInFullscreen;
            cfg.enableAppleBle = opts_.appleBleEnabled;
            cfg.enableTwsRfcomm = opts_.twsRfcommEnabled;
            const std::wstring dataDir = GetAppDataDir();
            if (!dataDir.empty()) cfg.profilesPath = dataDir + L"\\device_profiles.json";
            cfg.pollIntervalSec = BatteryPollIntervalSec(opts_.batteryPollPreset);
            battery_.Initialize(cfg, [owner]() { PostMessageW(owner, WM_BATTERIES_UPDATED, 0, 0); });
            batterySnap_ = battery_.GetSnapshot();
        }
    }
    if (!previous || previous->aiQuotasEnabled != opts_.aiQuotasEnabled ||
        previous->aiQuotasPollMinutes != opts_.aiQuotasPollMinutes || previous->aiProviders != opts_.aiProviders) {
        aiQuota_.Shutdown();
        aiQuotaSnap_ = {};
        if (opts_.aiQuotasEnabled && std::any_of(opts_.aiProviders.begin(), opts_.aiProviders.end(),
                [](const auto& provider) { return provider.enabled; })) {
            AiQuotaModuleConfig cfg;
            cfg.pollMinutes = opts_.aiQuotasPollMinutes;
            cfg.providers = opts_.aiProviders;
            aiQuota_.Initialize(cfg, [owner]() { PostMessageW(owner, WM_AI_QUOTAS_UPDATED, 0, 0); });
            aiQuotaSnap_ = aiQuota_.GetSnapshot();
        }
    }
    if (!previous || CameraWanted(*previous) != CameraWanted(opts_)) {
        if (CameraWanted(opts_)) {
            camera_.Initialize([owner]() { PostMessageW(owner, WM_CAMERA_UPDATED, 0, 0); });
            cameraSnap_ = camera_.QuerySnapshot(true);
            lastCameraPollMs_ = GetTickCount64();
        } else {
            camera_.Shutdown();
            cameraSnap_ = {};
        }
    }
    if (!previous || RadioWanted(*previous) != RadioWanted(opts_)) {
        if (RadioWanted(opts_)) {
            radio_.Initialize([owner]() { PostMessageW(owner, WM_RADIO_UPDATED, 0, 0); });
            radioSnap_ = radio_.GetSnapshot();
        } else {
            radio_.Shutdown();
            radioSnap_ = {};
        }
    }
    if (!opts_.popup.quickActions) keepAwake_.SetMode(KeepAwakeMode::Off);
    UpdateCrashModuleFlags(BuildCrashModuleFlags(opts_));
    PushStateToUi();
}

bool AppController::RefreshAiCliPresence() {
    const bool installed = HasAnySupportedAiCliInstalled();
    const bool changed = installed != aiCliInstalled_;
    aiCliInstalled_ = installed;
    return changed;
}

bool AppController::AiBlockVisible() const {
    return ShouldShowAiQuotaBlock(aiQuotaSnap_, aiCliInstalled_, opts_.aiQuotasManualOptIn);
}

bool AppController::AudioWanted(const UserConfig& c) {
    return c.popup.audio || !c.hotkeys.toggleMic.empty() || !c.hotkeys.cycleAudioOutput.empty();
}

bool AppController::SensorsWanted(const UserConfig& c) {
    return c.popup.sensors || c.capsule.cpu || c.capsule.cpuTemp || c.capsule.ram || c.capsule.vram || c.capsule.gpuTemp;
}

void AppController::HandleHotkey(HotkeyAction action) {
    switch (action) {
    case HotkeyAction::TogglePopup:
        TogglePopup({}, nullptr);
        break;
    case HotkeyAction::ToggleMic:
        audio_.ToggleMicMute();
        RefreshAudioState();
        break;
    case HotkeyAction::CycleAudioOutput:
        CycleAudioOutput();
        break;
    case HotkeyAction::ToggleFocus:
        ToggleFocusByHotkey();
        break;
    default:
        break;
    }
}

void AppController::CycleAudioOutput() {
    const AudioSnapshot snap = audio_.QuerySnapshot(false);
    std::vector<std::wstring> ids;
    ids.reserve(snap.outputs.size());
    for (const auto& dev : snap.outputs) {
        if (!dev.id.empty()) ids.push_back(dev.id);
    }
    const std::wstring nextId = PickNextAudioOutputId(ids, snap.defaultOutputId);
    if (nextId.empty()) return;
    audio_.SetDefaultOutput(nextId);
    RefreshAudioState(popup_.IsMixerExpanded());
}

void AppController::ToggleFocusByHotkey() {
    if (focusTimer_.IsActive()) {
        if (activeToastIsFocus_) {
            toast_.Destroy();
            activeToastIsFocus_ = false;
        }
        focusTimer_.Stop();
    } else {
        const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
        const int mins = std::clamp(focusTimer_.Snapshot(nowSec).lastWorkMinutes, 5, 180);
        if (activeToastIsFocus_) {
            toast_.Destroy();
            activeToastIsFocus_ = false;
        }
        focusTimer_.StartWork(mins, nowSec);
    }
    SyncCountdownTimer();
    PushStateToUi();
}

bool AppController::CameraWanted(const UserConfig& c) {
    return c.popup.cameraButton || c.capsule.cameraMode != CapsuleCameraMode::Hidden;
}

bool AppController::RadioWanted(const UserConfig& c) {
    if (!c.popup.quickActions) return false;
    return std::any_of(c.quickSlots.begin(), c.quickSlots.end(), [](const PopupQuickSlot& s) {
        return s.enabled && (s.type == QuickActionType::BluetoothToggle || s.type == QuickActionType::WifiToggle);
    });
}

bool AppController::ApplySettings(const UserConfig& config) {
    const UserConfig previous = opts_;
    const bool autostartChanged = previous.autoStart != config.autoStart;
    if (autostartChanged && !SetAutoStart(config.autoStart)) return false;
    if (!SaveUserConfig(config)) {
        if (autostartChanged) SetAutoStart(previous.autoStart);
        return false;
    }
    static_cast<UserConfig&>(opts_) = config;
    const bool languageChanged = previous.language != config.language;
    if (languageChanged) {
        SetLanguage(config.language);
        if (AudioWanted(opts_)) RefreshAudioState(popup_.IsMixerExpanded());
        batteryForecast_.AnnotateSnapshot(batterySnap_, QueryBatteryActivityContext(), opts_.batteryForecastEnabled);
        {
            std::lock_guard<std::mutex> lock(updateMutex_);
            if (updateState_.status == UpdateStatus::Available && !updateState_.release.version.empty()) {
                updateState_.message = TrFmt("update.available_msg", {{"version", Utf8ToWide(updateState_.release.version)}});
            } else if (updateState_.status == UpdateStatus::UpToDate) {
                updateState_.message = TrFmt("update.up_to_date", {{"version", kAppVersion}});
            }
        }
        UpdateState updSnap;
        {
            std::lock_guard<std::mutex> lock(updateMutex_);
            updSnap = updateState_;
        }
        settings_.SetUpdateState(updSnap);
    }
    RefreshQuickActionAvailability();
    for (auto& slot : capsules_) {
        if (slot.window) slot.window->ApplySettings(config);
    }
    popup_.ApplySettings(config);
    ConfigureModules(&previous);
    if (languageChanged ||
        previous.placement != config.placement ||
        previous.capsule.monitorsMode != config.capsule.monitorsMode ||
        previous.capsule.singleRow != config.capsule.singleRow ||
        previous.capsule.micToggleButton != config.capsule.micToggleButton ||
        previous.capsule.cameraToggleButton != config.capsule.cameraToggleButton ||
        previous.capsule.cameraMode != config.capsule.cameraMode ||
        previous.capsule.quickActions != config.capsule.quickActions ||
        previous.capsule.aiLayout != config.capsule.aiLayout ||
        previous.capsuleQuotaProvider != config.capsuleQuotaProvider ||
        previous.capsuleQuotaWindowMode != config.capsuleQuotaWindowMode) {
        UpdateLayoutNow();
    }
    settings_.Refresh(config);
    if (previous.hotkeys != opts_.hotkeys) {
        const HotkeyStatusArray statuses = hotkeys_.Apply(hwnd_, opts_.hotkeys);
        settings_.SetHotkeyStatuses(statuses);
    }
    notifications_.PruneDisabled(opts_.notifications);
    if (!opts_.notifications.enabled && toast_.IsVisible() && !activeToastIsFocus_) {
        toast_.Destroy();
        notifications_.ClearActiveNotification();
        ReleaseFocusSoundBuffer();
    }
    if (previous.notifications != opts_.notifications) {
        DrainNotificationQueue();
    }
    RefreshLaptopPower(laptopPower_.hasBattery);
    PushStateToUi();
    return true;
}

void AppController::SetThemeStyle(ThemeStyle style) {
    UserConfig config = opts_;
    config.themeStyle = style;
    ApplySettings(config);
}

void AppController::SetPlacementMode(PlacementMode mode) {
    UserConfig config = opts_;
    config.placement = mode;
    ApplySettings(config);
}

void AppController::OpenSettings(bool focusUpdates) {
    popup_.SetInContextMenu(true);
    CapsuleSlot* primary = PrimaryCapsuleSlot();
    CapsuleWindow* previewCap = primary ? primary->window.get() : nullptr;
    const HWND owner = popup_.IsVisible() ? popup_.Hwnd() : (previewCap ? previewCap->Hwnd() : hwnd_);
    SettingsUpdateHooks updateHooks;
    {
        std::lock_guard<std::mutex> lock(updateMutex_);
        updateHooks.initialState = updateState_;
    }
    updateHooks.onCheckNow = [this]() { TriggerUpdateCheckAsync(true); };
    updateHooks.onInstallUpdate = [this]() { TriggerUpdateInstallAsync(); };
    updateHooks.onExportDiagnostics = [this]() { StartDiagnosticsExport(); };
    updateHooks.onForgetDevice = [this](const std::wstring& id) { ForgetBatteryDevice(id); };
    SettingsAiHooks aiHooks;
    aiHooks.initialSnapshot = aiQuotaSnap_;
    aiHooks.onSetupProvider = [this](const std::string& pid) { TriggerAiProviderSetup(pid); };
    aiHooks.onRefreshQuotas = [this]() { aiQuota_.RequestRefresh(true); };
    SettingsHotkeyHooks hotkeyHooks;
    hotkeyHooks.initialStatuses = hotkeys_.Statuses();
    hotkeyHooks.onSuspendHotkeys = [this](bool suspend) {
        if (suspend) {
            hotkeys_.Suspend();
        } else {
            const HotkeyStatusArray statuses = hotkeys_.Resume();
            settings_.SetHotkeyStatuses(statuses);
        }
    };
    SettingsHwReportHooks hwReportHooks;
    if (diag::IsHwReportAllowed()) {
        hwReportHooks.onRequestCandidates = [this]() { RequestHwReportCandidatesAsync(); };
        hwReportHooks.onSendReports = [this](const std::vector<diag::HwReportPayload>& payloads) {
            SendHwReportsAsync(payloads);
        };
    }
    SettingsWindowHooks windowHooks;
    if (popup_.IsVisible() && popup_.Hwnd()) {
        RECT pr{};
        if (GetWindowRect(popup_.Hwnd(), &pr) && pr.right > pr.left && pr.bottom > pr.top) {
            windowHooks.popupRectPx = RectI{pr.left, pr.top, pr.right, pr.bottom};
        }
    }
    windowHooks.initialCpuTemp = {sensorsSnap_.cpuTempC, sensorsSnap_.cpuTempSource, sensorsSnap_.cpuTempIsAcpi};
    windowHooks.onCreated = [this](HWND sw) {
        popup_.SetSettingsHwnd(sw);
        settingsOpenForWorker_.store(true);
        if (SensorsWanted(opts_)) {
            {
                std::lock_guard lock(sensorCvMutex_);
                sensorWakeRequested_.store(true);
            }
            sensorCv_.notify_all();
        }
    };
    windowHooks.onZOrderSync = [this]() { popup_.SyncZOrderForSettings(); };
    windowHooks.onClosed = [this]() {
        settingsOpenForWorker_.store(false);
        popup_.SetSettingsHwnd(nullptr);
    };
    windowHooks.onBoundsChanged = [this](const SettingsWindowBounds& bounds) {
        opts_.settingsWindowBounds = bounds;
        SaveUserConfig(opts_);
    };
    const bool shown = settings_.Show(hInstance_, owner, opts_, batterySnap_,
                   [this](const UserConfig& config) { return ApplySettings(config); }, true,
                   [this](int percent) { popup_.PreviewTint(percent); }, previewCap,
                   [this](int percent) {
                       for (auto& slot : capsules_) {
                           if (slot.window) slot.window->PreviewTint(percent);
                       }
                   },
                   [this](int widthDip) { popup_.PreviewWidth(widthDip); },
                   brightnessSupported_,
                   std::move(updateHooks),
                   std::move(aiHooks),
                   std::move(hotkeyHooks),
                   std::move(hwReportHooks),
                   std::move(windowHooks));
    if (shown && focusUpdates) {
        settings_.FocusUpdatesSection();
    }
    popup_.SetSettingsHwnd(settings_.Hwnd());
    popup_.SetInContextMenu(false);
}

bool AppController::HasAvailableUpdate() const {
    std::lock_guard<std::mutex> lock(updateMutex_);
    return ShouldShowUpdateBadge(
        updateState_.status == UpdateStatus::Available,
        updateState_.release.version);
}

std::wstring AppController::AvailableUpdateVersionW() const {
    std::lock_guard<std::mutex> lock(updateMutex_);
    if (!ShouldShowUpdateBadge(updateState_.status == UpdateStatus::Available, updateState_.release.version)) {
        return {};
    }
    const std::string norm = NormalizeNotificationVersion(updateState_.release.version);
    return std::wstring(norm.begin(), norm.end());
}

void AppController::StopUpdateWorker() {
    updateStop_.store(true);
    if (updateThread_.joinable()) {
        updateThread_.join();
    }
    updateBusy_.store(false);
}

void AppController::StopAiSetupWatcher() {
    aiSetupStop_.store(true);
    if (aiSetupThread_.joinable()) {
        aiSetupThread_.join();
    }
}

void AppController::TriggerAiProviderSetup(const std::string& providerId) {
    if (providerId != "antigravity" && providerId != "codex") return;
    if (!opts_.aiQuotasManualOptIn) {
        // "Install / sign in" is an explicit choice: keep the block visible from now on.
        UserConfig config = opts_;
        config.aiQuotasManualOptIn = true;
        ApplySettings(config);
    }
    HWND parent = settings_.Hwnd() && IsWindowVisible(settings_.Hwnd())
        ? settings_.Hwnd()
        : (popup_.IsVisible() ? popup_.Hwnd() : hwnd_);
    popup_.SetInContextMenu(true);
    HANDLE hProc = nullptr;
    const bool launched = LaunchAiCliSetupInteractive(parent, providerId, false, &hProc);
    popup_.SetInContextMenu(false);
    if (!launched) return;
    if (!hProc) {
        aiQuota_.RequestRefresh(true);
        return;
    }

    StopAiSetupWatcher();
    aiSetupStop_.store(false);
    const HWND notifyHwnd = hwnd_;
    aiSetupThread_ = std::thread([this, hProc, notifyHwnd]() {
        while (!aiSetupStop_.load()) {
            const DWORD w = WaitForSingleObject(hProc, 250);
            if (w == WAIT_OBJECT_0 || w == WAIT_FAILED) {
                break;
            }
        }
        CloseHandle(hProc);
        if (!aiSetupStop_.load() && notifyHwnd) {
            PostMessageW(notifyHwnd, WM_AI_SETUP_FINISHED, 0, 0);
        }
    });
}

void AppController::MaybeScheduleDailyUpdateCheck() {
    if (updateBusy_.load()) return;
    const int64_t nowUnix = static_cast<int64_t>(std::time(nullptr));
    if (!ShouldRunAutoUpdateCheck(opts_.checkUpdatesDaily, opts_.lastUpdateCheckUnix, nowUnix)) {
        return;
    }
    TriggerUpdateCheckAsync(false);
}

void AppController::TriggerUpdateCheckAsync(bool manual) {
    if (updateBusy_.exchange(true)) return;
    if (updateThread_.joinable()) updateThread_.join();
    updateStop_.store(false);

    UpdateState prevState;
    {
        std::lock_guard<std::mutex> lock(updateMutex_);
        prevState = updateState_;
        if (manual || prevState.status != UpdateStatus::Available) {
            updateState_.status = UpdateStatus::Checking;
            updateState_.message = Tr("update.checking_github");
            updateState_.progressPercent = 0;
        }
    }
    if (manual && hwnd_) PostMessageW(hwnd_, WM_UPDATE_STATE_CHANGED, 0, 0);

    const bool portable = IsPortableMode();
    const HWND notifyHwnd = hwnd_;
    updateThread_ = std::thread([this, portable, manual, notifyHwnd, prevState]() {
        UpdateState result = CheckForUpdatesOnline(portable, updateStop_);
        const bool autoFailed = (!manual && result.status == UpdateStatus::Error);
        if (autoFailed) {
            // Keep silent checks unobtrusive when offline and never wipe a previously discovered update.
            if (prevState.status == UpdateStatus::Available) {
                result = prevState;
            } else {
                result.status = UpdateStatus::Idle;
                result.message.clear();
                result.checkedAtUnix = 0;
            }
        }
        {
            std::lock_guard<std::mutex> lock(updateMutex_);
            updateState_ = std::move(result);
        }
        updateBusy_.store(false);
        if (!updateStop_.load() && notifyHwnd) {
            PostMessageW(notifyHwnd, WM_UPDATE_STATE_CHANGED, autoFailed ? 1 : 0, 0);
        }
    });
}

void AppController::TriggerUpdateInstallAsync() {
    if (updateBusy_.exchange(true)) return;
    ReleaseInfo releaseToInstall;
    {
        std::lock_guard<std::mutex> lock(updateMutex_);
        if (updateState_.status != UpdateStatus::Available ||
            updateState_.release.assetDownloadUrl.empty()) {
            updateBusy_.store(false);
            return;
        }
        releaseToInstall = updateState_.release;
        updateState_.status = UpdateStatus::Downloading;
        updateState_.message = Tr("update.preparing_download");
        updateState_.progressPercent = 0;
    }
    if (updateThread_.joinable()) updateThread_.join();
    updateStop_.store(false);
    if (hwnd_) PostMessageW(hwnd_, WM_UPDATE_STATE_CHANGED, 0, 0);

    std::wstring exePath(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
    if (len > 0 && len < exePath.size()) exePath.resize(len);
    else exePath.clear();

    const bool portable = IsPortableMode();
    const DWORD pid = GetCurrentProcessId();
    const HWND notifyHwnd = hwnd_;

    updateThread_ = std::thread([this, releaseToInstall, portable, pid, exePath, notifyHwnd]() {
        std::wstring err;
        const bool ok = DownloadVerifyAndApplyUpdate(
            releaseToInstall,
            portable,
            pid,
            exePath,
            updateStop_,
            [this, notifyHwnd](int pct, const std::wstring& msg) {
                {
                    std::lock_guard<std::mutex> lock(updateMutex_);
                    updateState_.status = UpdateStatus::Downloading;
                    updateState_.progressPercent = pct;
                    updateState_.message = msg;
                }
                if (!updateStop_.load() && notifyHwnd) {
                    PostMessageW(notifyHwnd, WM_UPDATE_STATE_CHANGED, 0, 0);
                }
            },
            err);

        {
            std::lock_guard<std::mutex> lock(updateMutex_);
            if (ok) {
                updateState_.status = UpdateStatus::ReadyToRestart;
                updateState_.progressPercent = 100;
                updateState_.message = Tr("update.verified_restarting");
            } else {
                updateState_.status = UpdateStatus::Error;
                updateState_.message = err.empty() ? Tr("update.install_failed") : err;
            }
        }
        updateBusy_.store(false);
        if (!updateStop_.load() && notifyHwnd) {
            PostMessageW(notifyHwnd, WM_UPDATE_STATE_CHANGED, 0, 0);
            if (ok) {
                PostMessageW(notifyHwnd, WM_UPDATE_RESTART_READY, 0, 0);
            }
        }
    });
}

void AppController::RegisterHidNotifications() {
    if (hidNotify_ || !hwnd_) return;
    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    HidD_GetHidGuid(&filter.dbcc_classguid);
    hidNotify_ = RegisterDeviceNotificationW(hwnd_, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
}

void AppController::ForgetBatteryDevice(const std::wstring& id) {
    if (id.empty()) return;
    std::wstring containerId;
    std::wstring forecastKey;
    for (const auto& d : batterySnap_.devices) {
        if (d.id == id || (!d.containerId.empty() && d.containerId == id)) {
            containerId = d.containerId;
            const std::string keyUtf8 = BatteryForecastModel::MakeDeviceKey(d);
            if (!keyUtf8.empty()) {
                const int need = MultiByteToWideChar(CP_UTF8, 0, keyUtf8.data(), static_cast<int>(keyUtf8.size()), nullptr, 0);
                if (need > 0) {
                    forecastKey.resize(static_cast<size_t>(need));
                    MultiByteToWideChar(CP_UTF8, 0, keyUtf8.data(), static_cast<int>(keyUtf8.size()), forecastKey.data(), need);
                }
            }
            break;
        }
    }

    battery_.ForgetDevice(id);
    if (!containerId.empty() && containerId != id) {
        battery_.ForgetDevice(containerId);
    }
    batterySnap_ = battery_.GetSnapshot();

    batteryForecast_.ResetDevice(id);
    notifications_.ForgetDevice(id);
    if (!containerId.empty() && containerId != id) {
        batteryForecast_.ResetDevice(containerId);
        notifications_.ForgetDevice(containerId);
    }
    if (!forecastKey.empty() && forecastKey != id && forecastKey != containerId) {
        batteryForecast_.ResetDevice(forecastKey);
    }
    if (!batteryModelPath_.empty()) {
        batteryForecast_.SaveIfDirty(batteryModelPath_);
    }

    UserConfig config = opts_;
    const auto eraseId = [&](std::vector<std::wstring>& vec) -> bool {
        const size_t before = vec.size();
        std::erase(vec, id);
        if (!containerId.empty() && containerId != id) std::erase(vec, containerId);
        return vec.size() != before;
    };
    bool cfgChanged = false;
    cfgChanged = eraseId(config.hiddenBatteryIds) || cfgChanged;
    cfgChanged = eraseId(config.hiddenCapsuleBatteryIds) || cfgChanged;
    cfgChanged = eraseId(config.batteryPriorityIds) || cfgChanged;
    if (config.customBatteryNames.erase(id) > 0) cfgChanged = true;
    if (!containerId.empty() && containerId != id && config.customBatteryNames.erase(containerId) > 0) cfgChanged = true;

    if (cfgChanged) {
        ApplySettings(config);
    } else {
        PushStateToUi();
    }
}

void AppController::StartDiagnosticsExport() {
    if (diagBusy_.exchange(true)) return;
    if (diagThread_.joinable()) diagThread_.join();
    diag::DiagAppState state;
    state.fromRunningApp = true;
    state.hasBatteries = opts_.batteriesEnabled;  // live data: no extra device polls
    state.batteries = batterySnap_;
    state.wireless = battery_.GetWirelessStatus();
    state.hasSensors = sensorsSnap_.hasData;
    state.sensors = sensorsSnap_;
    state.batteriesEnabled = opts_.batteriesEnabled;
    state.logitechHidppEnabled = opts_.logitechHidppEnabled;
    state.wirelessHidEnabled = opts_.wirelessHidEnabled;
    state.wirelessExperimentalEnabled = opts_.wirelessExperimentalEnabled;
    state.pauseInFullscreen = opts_.batteryPauseInFullscreen;
    state.appleBleEnabled = opts_.appleBleEnabled;
    state.twsRfcommEnabled = opts_.twsRfcommEnabled;
    state.cpuTempExternalEnabled = opts_.cpuTempExternalEnabled;
    state.cpuTempAcpiEnabled = opts_.cpuTempAcpiEnabled;
    state.batteryPollSec = BatteryPollIntervalSec(opts_.batteryPollPreset);
    const HWND owner = hwnd_;
    diagThread_ = std::thread([this, state, owner]() {
        auto res = std::make_unique<diag::DiagExportResult>(diag::ExportDiagnostics(state));
        {
            std::lock_guard<std::mutex> lock(diagMutex_);
            diagResult_ = std::move(res);
        }
        if (owner) PostMessageW(owner, WM_DIAG_FINISHED, 0, 0);
        diagBusy_.store(false);
    });
}

void AppController::StopHwReportWorker() {
    hwReportStop_.store(true);
    if (hwReportThread_.joinable()) hwReportThread_.join();
    hwReportBusy_.store(false);
}

void AppController::RequestHwReportCandidatesAsync() {
    if (!diag::IsHwReportAllowed()) return;
    if (hwReportBusy_.exchange(true)) return;
    if (hwReportThread_.joinable()) hwReportThread_.join();
    hwReportStop_.store(false);
    const std::vector<BatteryDeviceView> known = batterySnap_.devices;
    const std::wstring dataDir = GetAppDataDir();
    const HWND owner = hwnd_;
    hwReportThread_ = std::thread([this, known, dataDir, owner]() {
        auto cands = diag::CollectLiveHwReportCandidates(known, dataDir, hwReportStop_);
        {
            std::lock_guard<std::mutex> lock(hwReportMutex_);
            hwReportCandidates_ = std::move(cands);
        }
        if (owner && !hwReportStop_.load()) PostMessageW(owner, WM_HWREPORT_CANDIDATES, 0, 0);
        hwReportBusy_.store(false);
    });
}

void AppController::SendHwReportsAsync(const std::vector<diag::HwReportPayload>& payloads) {
    if (!diag::IsHwReportAllowed() || payloads.empty()) return;
    if (hwReportBusy_.exchange(true)) return;
    if (hwReportThread_.joinable()) hwReportThread_.join();
    hwReportStop_.store(false);
    const std::wstring dataDir = GetAppDataDir();
    const std::wstring url = diag::DefaultHwCollectorUrl();
    const HWND owner = hwnd_;
    hwReportThread_ = std::thread([this, payloads, url, dataDir, owner]() {
        auto res = std::make_unique<diag::HwReportBatchResult>(
            diag::SendHwReportBatch(
                payloads, url, dataDir, hwReportStop_,
                [owner, this](int current, int total) {
                    if (owner && !hwReportStop_.load()) {
                        PostMessageW(owner, WM_HWREPORT_PROGRESS,
                                     static_cast<WPARAM>(current), static_cast<LPARAM>(total));
                    }
                }));
        if (res->sentCount > 0) {
            diag::LogEvent(L"hwreport", L"sent manual reports: " + std::to_wstring(res->sentCount) +
                                            L"/" + std::to_wstring(res->totalRequested));
        }
        {
            std::lock_guard<std::mutex> lock(hwReportMutex_);
            hwReportBatchResult_ = std::move(res);
        }
        if (owner && !hwReportStop_.load()) PostMessageW(owner, WM_HWREPORT_SENT, 0, 0);
        hwReportBusy_.store(false);
    });
}

void AppController::MaybeTriggerAutoHwReportAsync() {
    if (autoHwReportTried_) return;
    if (!opts_.hwReportAutoUnknown || !diag::IsHwReportAllowed() || activity_.IsPaused()) return;
    const std::wstring url = diag::DefaultHwCollectorUrl();
    if (url.empty()) return;
    if (hwReportBusy_.exchange(true)) return;
    autoHwReportTried_ = true;
    if (hwReportThread_.joinable()) hwReportThread_.join();
    hwReportStop_.store(false);
    const std::vector<BatteryDeviceView> known = batterySnap_.devices;
    const std::wstring dataDir = GetAppDataDir();
    hwReportThread_ = std::thread([this, known, url, dataDir]() {
        const auto cands = diag::CollectLiveHwReportCandidates(known, dataDir, hwReportStop_);
        for (const auto& cand : cands) {
            if (hwReportStop_.load()) break;
            if (!cand.isKnownSupported && !cand.alreadySent) {
                const auto res = diag::SendHwReport(cand.payload, url, dataDir, true, hwReportStop_);
                if (res.status == diag::HwReportSendStatus::Sent) {
                    diag::LogEvent(L"hwreport", L"sent auto report " + Utf8ToWide(cand.payload.device.vid + ":" + cand.payload.device.pid));
                }
                break; // Strictly at most 1 unknown device per session.
            }
        }
        hwReportBusy_.store(false);
    });
}

void AppController::ShowContextMenu() {
    const bool popupActive = GetForegroundWindow() == popup_.Hwnd();
    popup_.SetInContextMenu(true);
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor);
    const bool openDown = cursor.y < (monitor.rcMonitor.top + monitor.rcMonitor.bottom) / 2;
    const UINT cmd = tray_.ShowContextMenu(
        opts_.placement, opts_.themeStyle, opts_.aiQuotasEnabled, openDown, AvailableUpdateVersionW());
    if (popupActive && IsWindowVisible(popup_.Hwnd())) SetForegroundWindow(popup_.Hwnd());
    popup_.SetInContextMenu(false);
    HandleMenuCommand(cmd);
}

void AppController::HandleMenuCommand(UINT cmd) {
    switch (cmd) {
    case TrayIcon::CmdTogglePopup:
        TogglePopup();
        break;
    case TrayIcon::CmdPlaceRight:
        SetPlacementMode(PlacementMode::RightAdaptive);
        break;
    case TrayIcon::CmdPlaceLeft:
        SetPlacementMode(PlacementMode::LeftCorner);
        break;
    case TrayIcon::CmdPlaceAuto:
        SetPlacementMode(PlacementMode::RightWithLeftFallback);
        break;
    case TrayIcon::CmdStyleHybrid:
        SetThemeStyle(ThemeStyle::Win11Hybrid);
        break;
    case TrayIcon::CmdStyleGlass:
        SetThemeStyle(ThemeStyle::LiquidGlassLite);
        break;
    case TrayIcon::CmdToggleAiQuotas: {
        UserConfig config = opts_;
        config.aiQuotasEnabled = !config.aiQuotasEnabled;
        if (config.aiQuotasEnabled) config.aiQuotasManualOptIn = true;  // explicit choice from the tray
        ApplySettings(config);
        break;
    }
    case TrayIcon::CmdOpenSettings:
        OpenSettings(false);
        break;
    case TrayIcon::CmdOpenUpdate:
        OpenSettings(true);
        break;
    case TrayIcon::CmdExportDiagnostics:
        StartDiagnosticsExport();
        break;
    case TrayIcon::CmdExit:
        // Never tear down here: the menu may have been opened from inside a capsule's own window procedure.
        // main() calls Shutdown() once the message loop has ended.
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        break;
    default:
        break;
    }
}

void AppController::RefreshAudioState(bool forceSessions) {
    const bool wantSessions = forceSessions || popup_.IsMixerExpanded();
    audioSnap_ = audio_.QuerySnapshot(wantSessions);
    PushStateToUi();
}

void AppController::RefreshCameraState(bool refreshHardware) {
    const bool hadCamera = cameraSnap_.hasCamera;
    const bool wasVisibleInCapsule =
        hadCamera && (opts_.capsule.cameraMode == CapsuleCameraMode::Always ||
                      (opts_.capsule.cameraMode == CapsuleCameraMode::WhenActiveOrBlocked &&
                       (cameraSnap_.inUse || !cameraSnap_.accessAllowed)));
    const auto next = camera_.QuerySnapshot(refreshHardware);
    lastCameraPollMs_ = GetTickCount64();
    if (next == cameraSnap_) return;
    cameraSnap_ = next;
    const bool nowVisibleInCapsule =
        cameraSnap_.hasCamera && (opts_.capsule.cameraMode == CapsuleCameraMode::Always ||
                                  (opts_.capsule.cameraMode == CapsuleCameraMode::WhenActiveOrBlocked &&
                                   (cameraSnap_.inUse || !cameraSnap_.accessAllowed)));
    if (hadCamera != cameraSnap_.hasCamera || wasVisibleInCapsule != nowVisibleInCapsule) {
        UpdateLayoutNow();
    }
    PushStateToUi();
}

void AppController::RefreshQuickActionAvailability() {
    std::array<bool, 2> next{false, false};
    for (size_t i = 0; i < 2; ++i) {
        next[i] = IsCapsuleActionAvailable(opts_.capsule.quickActions[i]);
    }
    lastQuickActionCheckMs_ = GetTickCount64();
    if (next != quickActionAvail_) {
        quickActionAvail_ = next;
        UpdateLayoutNow();
        PushStateToUi();
    }
}

void AppController::RefreshLaptopPower(bool includeBrightness) {
    const int prevBrightness = laptopPower_.brightnessPercent;
    laptopPower_ = QueryLaptopPowerInfo(includeBrightness);
    if (!includeBrightness && laptopPower_.hasBattery && prevBrightness >= 0) {
        laptopPower_.brightnessPercent = prevBrightness;
    }
    if (laptopPower_.hasBattery && laptopPower_.brightnessPercent >= 0) {
        brightnessSupported_ = true;
    } else if (includeBrightness) {
        brightnessSupported_ = false;
    }
    lastPowerPollMs_ = GetTickCount64();
}

BatteryActivityContext AppController::QueryBatteryActivityContext() {
    BatteryActivityContext act{};
    act.audioActive = mediaSnap_.isPlaying || audioSnap_.hasActivePlayback ||
                      (opts_.popup.audio && audio_.HasActivePlayback());
    LASTINPUTINFO lii{sizeof(LASTINPUTINFO)};
    if (GetLastInputInfo(&lii)) {
        const DWORD nowTick = GetTickCount();
        const DWORD idleMs = nowTick - lii.dwTime;
        act.userInputActive = (idleMs < 60000U);
    }
    return act;
}

void AppController::PushStateToUi() {
    CapsuleMetrics cm;
    cm.cpuPercent = sensorsSnap_.cpuPercent;
    cm.cpuTempC = sensorsSnap_.cpuTempC;
    cm.cpuTempIsAcpi = sensorsSnap_.cpuTempIsAcpi;
    cm.ramPercent = sensorsSnap_.ramPercent;
    cm.gpuTempC = sensorsSnap_.gpuTempC;
    cm.vramPercent = sensorsSnap_.vramPercent;
    cm.hasMic = audioSnap_.hasMic;
    cm.micMuted = audioSnap_.micMuted;
    cm.hasCamera = cameraSnap_.hasCamera;
    cm.cameraAccessAllowed = cameraSnap_.accessAllowed;
    cm.cameraInUse = cameraSnap_.inUse;
    cm.cameraActiveApp = cameraSnap_.activeApp;
    cm.quickActionAvailable = quickActionAvail_;
    cm.mediaPlaying = mediaSnap_.isPlaying;
    cm.mediaHasSession = mediaSnap_.hasSession;
    cm.mediaTitle = mediaSnap_.title;
    cm.mediaArtist = mediaSnap_.artist;
    BatterySnapshot visibleBatteries = BuildVisibleBatteries();
    if (opts_.batteriesEnabled && opts_.batteriesShowInCapsule && opts_.capsule.batteryCount > 0) {
        auto capsuleBatteries = visibleBatteries.devices;
        std::erase_if(capsuleBatteries, [this](const auto& device) {
            return std::find(opts_.hiddenCapsuleBatteryIds.begin(), opts_.hiddenCapsuleBatteryIds.end(), device.id)
                   != opts_.hiddenCapsuleBatteryIds.end();
        });
        if (opts_.capsule.lowBatteryOnly) {
            std::erase_if(capsuleBatteries, [](const auto& device) { return !device.isLow; });
        }
        const auto picked = PickCapsuleBatteries(capsuleBatteries, opts_.capsule.batteryCount, opts_.batteryPriorityIds);
        for (const auto& d : picked) {
            const std::wstring capName = d.shortName.empty() ? d.name : d.shortName;
            cm.batteries.push_back(CapsuleBatteryItem{d.category, d.percent, d.isCharging, d.isLow, d.id, capName});
        }
    }
    if (opts_.aiQuotasEnabled && opts_.aiQuotasShowInCapsule && AiBlockVisible()) {
        cm.aiItems = BuildCapsuleAiItems(aiQuotaSnap_, opts_.capsuleQuotaProvider, opts_.capsuleQuotaWindowMode);
        if (!cm.aiItems.empty()) {
            const auto& first = cm.aiItems.front();
            cm.aiQuota.visible = true;
            cm.aiQuota.providerId = first.providerId;
            cm.aiQuota.shortLabel = first.label;
            cm.aiQuota.remainingPercent = first.primaryPercent;
            cm.aiQuota.status = first.status;
            cm.aiQuota.stale = first.stale;
            cm.aiQuota.isWarning = first.isWarning;
            cm.aiQuota.isCritical = first.isCritical;
            cm.aiQuota.targetId = first.targetId;
            cm.aiQuota.windowLabel = first.primaryWindowLabel;
            cm.aiProviderTarget = first.targetId;
            cm.aiWindowLabel = first.primaryWindowLabel;
        }
    }
    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    const FocusSnapshot focusSnap = focusTimer_.Snapshot(nowSec);
    if (opts_.focusShowInCapsule && focusSnap.IsActive()) {
        cm.focusVisible = true;
        cm.focusIsBreak = (focusSnap.phase == FocusPhase::Break);
        cm.focusPaused = focusSnap.paused;
        cm.focusProgress = focusSnap.Progress();
        cm.focusText = FormatTimerRemaining(focusSnap.remainingSeconds, true);
        if (cm.focusText.empty()) cm.focusText = L"00:00";
    }
    if (opts_.keepAwakeShowInCapsule && keepAwake_.Mode() != KeepAwakeMode::Off) {
        cm.keepAwakeVisible = true;
        cm.keepAwakeDisplay = (keepAwake_.Mode() == KeepAwakeMode::DisplayAndSystem);
        const int remSec = keepAwake_.RemainingSeconds(nowSec);
        if (keepAwake_.ExpiresAtUnixSec() > 0 && remSec > 0) {
            cm.keepAwakeText = FormatKeepAwakeRemaining(remSec, true);
        } else {
            cm.keepAwakeText = L"∞";
        }
    }

    const bool timerZoneNow = cm.focusVisible || cm.keepAwakeVisible;
    const bool timerZoneChanged = (timerZoneNow != lastCapsuleTimerVisible_);
    lastCapsuleTimerVisible_ = timerZoneNow;

    lastCapsuleMetrics_ = cm;
    if (timerZoneChanged) {
        UpdateLayoutNow();
    }
    for (auto& slot : capsules_) {
        if (slot.window) slot.window->UpdateMetrics(cm);
    }
    popup_.UpdateState(
        sensorsSnap_,
        audioSnap_,
        mediaSnap_,
        visibleBatteries,
        opts_.batteriesEnabled && opts_.batteriesShowInPopup,
        aiQuotaSnap_,
        opts_.aiQuotasEnabled && opts_.aiQuotasShowInPopup && AiBlockVisible(),
        keepAwake_.Mode(),
        cameraSnap_,
        laptopPower_,
        keepAwake_.ExpiresAtUnixSec(),
        radioSnap_,
        focusSnap);
}

bool AppController::CapsuleTimersVisible() const {
    const bool focusVis = opts_.focusShowInCapsule && focusTimer_.IsActive();
    const bool awakeVis = opts_.keepAwakeShowInCapsule && keepAwake_.Mode() != KeepAwakeMode::Off;
    return focusVis || awakeVis;
}

void AppController::SyncCountdownTimer() {
    if (!hwnd_) return;
    const bool needTick =
        focusTimer_.IsRunning() ||
        (keepAwake_.Mode() != KeepAwakeMode::Off && keepAwake_.ExpiresAtUnixSec() > 0);
    if (needTick && !countdownTimerActive_) {
        countdownTimerActive_ = SetTimer(hwnd_, TIMER_COUNTDOWN, 1000, nullptr) != 0;
    } else if (!needTick && countdownTimerActive_) {
        KillTimer(hwnd_, TIMER_COUNTDOWN);
        countdownTimerActive_ = false;
    }
}

bool AppController::IsPrimaryFullscreenActive() const {
    for (const auto& slot : capsules_) {
        if (!slot.isPrimary) continue;
        if (slot.taskbarHwnd && IsWindow(slot.taskbarHwnd) && !slot.lastGeom.monitorRect.IsEmpty()) {
            const RECT mr{
                slot.lastGeom.monitorRect.left,
                slot.lastGeom.monitorRect.top,
                slot.lastGeom.monitorRect.right,
                slot.lastGeom.monitorRect.bottom
            };
            return tracker_.IsFullscreenActive(slot.taskbarHwnd, mr, true);
        }
        return slot.lastGeom.isFullscreenActive;
    }
    return false;
}

BatterySnapshot AppController::BuildVisibleBatteries() const {
    BatterySnapshot visibleBatteries = batterySnap_;
    ApplyCustomBatteryNames(visibleBatteries, opts_.customBatteryNames);
    std::erase_if(visibleBatteries.devices, [this](const auto& device) {
        return std::find(opts_.hiddenBatteryIds.begin(), opts_.hiddenBatteryIds.end(), device.id)
               != opts_.hiddenBatteryIds.end();
    });
    for (auto& device : visibleBatteries.devices) {
        device.isLow = device.percent >= 0 && device.percent <= opts_.batteryLowThreshold && !device.isCharging;
    }
    if (opts_.batteryForecastEnabled && !visibleBatteries.devices.empty()) {
        const BatteryActivityContext act = const_cast<AppController*>(this)->QueryBatteryActivityContext();
        const_cast<BatteryForecastModel&>(batteryForecast_).AnnotateSnapshot(visibleBatteries, act, true);
    }
    return visibleBatteries;
}

bool AppController::ShowToast(ToastContent content, bool playNotificationSound) {
    if (!hInstance_) return false;

    for (auto& slot : capsules_) {
        if (slot.window) slot.window->HideTooltip();
    }

    activeToastIsFocus_ = (!playNotificationSound && content.windowTitle == L"Tamado Focus");
    if (activeToastIsFocus_) {
        notifications_.ClearActiveNotification();
    }

    // Advance the notification queue cleanly after any user click or auto-dismiss.
    auto wrapAfterDismiss = [this](std::function<void()> inner) -> std::function<void()> {
        return [this, inner = std::move(inner)]() {
            activeToastIsFocus_ = false;
            notifications_.ClearActiveNotification();
            if (inner) inner();
            if (!notifications_.HasPending()) {
                ReleaseFocusSoundBuffer();
            } else {
                ScheduleNotificationDrain();
            }
        };
    };
    content.onClose = wrapAfterDismiss(std::move(content.onClose));
    for (auto& act : content.actions) {
        act.onClick = wrapAfterDismiss(std::move(act.onClick));
    }

    CapsuleSlot* primary = PrimaryCapsuleSlot();
    ToastAnchorInput anchorIn{};
    if (primary) {
        if (primary->window && primary->window->IsVisible()) {
            anchorIn.liveCapsuleRect = primary->window->CurrentRect();
        }
        anchorIn.lastVisibleCapsuleRect = primary->lastVisibleLayout.rectPx;
        anchorIn.liveMonitorRect = primary->lastGeom.monitorRect;
        anchorIn.liveTaskbarRect = primary->lastGeom.taskbarRect;
        anchorIn.liveDpi = primary->lastGeom.dpi;
        anchorIn.lastVisibleMonitorRect = primary->lastVisibleGeom.monitorRect;
        anchorIn.lastVisibleTaskbarRect = primary->lastVisibleGeom.taskbarRect;
        anchorIn.lastVisibleDpi = primary->lastVisibleGeom.dpi;
    }
    anchorIn.cachedAnchorRect = lastValidToastAnchor_;
    anchorIn.cachedMonitorRect = lastValidToastMonitor_;
    anchorIn.cachedDpi = lastValidToastDpi_;

    MONITORINFO mi{sizeof(mi)};
    HMONITOR fallbackMon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (fallbackMon && GetMonitorInfoW(fallbackMon, &mi)) {
        anchorIn.fallbackWorkArea = RectI{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
    } else {
        anchorIn.fallbackWorkArea = RectI{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    if (hwnd_) {
        const UINT d = GetDpiForWindow(hwnd_);
        if (d > 0) anchorIn.fallbackDpi = static_cast<int>(d);
    }

    const ToastAnchorResolved resolved = ResolveToastAnchor(anchorIn);

    const bool hc = IsHighContrastEnabled();
    const bool dark = ResolveDarkMode(opts_.appearance.theme);
    const COLORREF accent = ResolveAccent(opts_.appearance.accent, dark, opts_.appearance.customAccentRgb);

    const bool shown = toast_.Show(
        hInstance_,
        opts_.themeStyle,
        opts_.appearance,
        opts_.capsule.iconPack,
        dark,
        hc,
        accent,
        std::move(content),
        resolved.anchorRect,
        resolved.monitorRect,
        resolved.dpi);
    if (!shown) {
        activeToastIsFocus_ = false;
        notifications_.ClearActiveNotification();
    } else if (playNotificationSound) {
        PlayNotificationSound(opts_.notifications.soundMode);
    }
    return shown;
}

void AppController::ScheduleNotificationDrain() {
    if (!hwnd_ || !notifications_.HasPending()) return;
    SetTimer(hwnd_, TIMER_NOTIFICATION_NEXT, 280, nullptr);
}

void AppController::DrainNotificationQueue() {
    if (!notifications_.HasPending() || DisplaySettling()) return;

    NotificationDeliveryContext ctx;
    ctx.activityPaused = activity_.IsPaused();
    ctx.fullscreenActive = IsPrimaryFullscreenActive();
    ctx.toastCurrentlyVisible = toast_.IsVisible();
    ctx.settingsOpenOnUpdates =
        settings_.Hwnd() != nullptr && IsWindowVisible(settings_.Hwnd()) && settings_.CurrentPage() == 5;

    NotificationItem item;
    if (!notifications_.TryPopNext(opts_.notifications, ctx, item)) {
        return;
    }

    switch (item.kind) {
    case NotificationKind::BatteryLow:
    case NotificationKind::BatteryCritical: {
        const std::wstring devId = item.targetId;
        ShowToast(
            BuildBatteryLowToastContent(
                item.subjectName,
                item.percent,
                item.kind == NotificationKind::BatteryCritical,
                item.detailText,
                [this, devId]() { OpenPopupTo({PanelSection::Devices, devId}); },
                {},
                item.autoDismissMs),
            true);
        break;
    }
    case NotificationKind::BatteryFull: {
        const std::wstring devId = item.targetId;
        ShowToast(
            BuildBatteryFullToastContent(
                item.subjectName,
                [this, devId]() { OpenPopupTo({PanelSection::Devices, devId}); },
                {},
                item.autoDismissMs),
            true);
        break;
    }
    case NotificationKind::AiQuotaLow:
    case NotificationKind::AiQuotaRecovered: {
        const std::wstring provId = item.targetId;
        const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
        const std::wstring resetText = item.resetAtUnixSec > 0
            ? FormatResetCountdown(item.resetAtUnixSec, nowSec)
            : L"";
        ShowToast(
            BuildAiQuotaToastContent(
                item.kind == NotificationKind::AiQuotaRecovered,
                item.subjectName,
                item.detailText,
                item.percent,
                resetText,
                [this, provId]() { OpenPopupTo({PanelSection::AiQuotas, provId}); },
                {},
                item.autoDismissMs),
            true);
        break;
    }
    case NotificationKind::UpdateAvailable: {
        const std::wstring verW = Utf8ToWide(item.version);
        opts_.notifications.dismissedUpdateVersion = item.version;
        SaveUserConfig(opts_);
        ShowToast(
            BuildUpdateToastContent(
                verW,
                [this]() { OpenSettings(true); },
                {},
                item.autoDismissMs),
            true);
        break;
    }
    case NotificationKind::CrashDetected: {
        const std::wstring logPath = item.crashLogPath;
        diag::LogEvent(L"crash", L"showing post-crash notice");
        ShowToast(
            BuildCrashToastContent(
                [logPath]() {
                    if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(logPath.c_str())) {
                        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
                        ILFree(pidl);
                    } else {
                        const std::wstring dir = DirOf(logPath);
                        if (!dir.empty()) {
                            ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        }
                    }
                },
                {},
                item.autoDismissMs),
            false);
        break;
    }
    }
}

void AppController::MaybeShowUpdateToast() {
    UpdateState snap;
    {
        std::lock_guard<std::mutex> lock(updateMutex_);
        snap = updateState_;
    }

    UpdateNotificationContext ctx;
    ctx.updateAvailable = (snap.status == UpdateStatus::Available);
    ctx.availableVersion = snap.release.version;
    ctx.activityPaused = activity_.IsPaused();
    ctx.fullscreenActive = IsPrimaryFullscreenActive();
    ctx.settingsOpenOnUpdates =
        settings_.Hwnd() != nullptr && IsWindowVisible(settings_.Hwnd()) && settings_.CurrentPage() == 5;

    notifications_.ObserveUpdate(ctx, opts_.notifications);
    DrainNotificationQueue();
}

void AppController::MaybeShowCrashToast() {
    if (pendingCrashLogPath_.empty()) return;
    const std::wstring logPath = std::move(pendingCrashLogPath_);
    pendingCrashLogPath_.clear();
    notifications_.NotifyCrash(logPath);
    DrainNotificationQueue();
}

void AppController::ShowFocusCompletedToast(FocusPhase completedPhase, int completedMinutes) {
    PlayFocusCompletionSound(opts_.focusSoundMode);
    const FocusSnapshot snap = focusTimer_.Snapshot(static_cast<int64_t>(std::time(nullptr)));

    FocusToastCallbacks cbs;
    cbs.onStartBreak = [this](int breakMins) {
        focusTimer_.StartBreak(breakMins, static_cast<int64_t>(std::time(nullptr)));
        SyncCountdownTimer();
        PushStateToUi();
    };
    cbs.onExtendWork = [this](int addMins) {
        focusTimer_.StartWork(addMins, static_cast<int64_t>(std::time(nullptr)));
        SyncCountdownTimer();
        PushStateToUi();
    };
    cbs.onStartWork = [this](int workMins) {
        focusTimer_.StartWork(workMins, static_cast<int64_t>(std::time(nullptr)));
        SyncCountdownTimer();
        PushStateToUi();
    };
    cbs.onDismiss = []() {
        ReleaseFocusSoundBuffer();
    };

    ShowToast(BuildFocusToastContent(
        completedPhase,
        completedMinutes,
        snap.lastWorkMinutes,
        std::move(cbs)));
}

void AppController::OnCountdownTick() {
    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    bool dirty = false;

    FocusPhase completedPhase = FocusPhase::Idle;
    int completedMinutes = 0;
    if (focusTimer_.Tick(nowSec, completedPhase, completedMinutes)) {
        dirty = true;
        ShowFocusCompletedToast(completedPhase, completedMinutes);
    } else if (focusTimer_.IsRunning()) {
        dirty = true;
    }

    if (keepAwake_.Mode() != KeepAwakeMode::Off && keepAwake_.ExpiresAtUnixSec() > 0) {
        if (keepAwake_.CheckExpiry(nowSec)) {
            dirty = true;
        } else {
            const int remSec = keepAwake_.RemainingSeconds(nowSec);
            if (remSec < 3600) {
                // Under 1 hour we display MM:SS with seconds in capsule/popup.
                if (opts_.keepAwakeShowInCapsule || popup_.IsVisible()) {
                    dirty = true;
                }
            } else if ((nowSec - lastKeepAwakeTickSec_) >= 15) {
                lastKeepAwakeTickSec_ = nowSec;
                if (opts_.keepAwakeShowInCapsule || popup_.IsVisible()) {
                    dirty = true;
                }
            }
        }
    }

    SyncCountdownTimer();
    if (dirty) {
        PushStateToUi();
    }
}

void AppController::UpdateSensorWorkerMask() {
    uint32_t bits = 0;
    if (opts_.capsule.cpu) bits |= kSensorBitCpu;
    if (opts_.capsule.cpuTemp) bits |= kSensorBitCpuTemp;
    if (opts_.capsule.ram) bits |= kSensorBitRam;
    if (opts_.capsule.vram) bits |= kSensorBitVram;
    if (opts_.capsule.gpuTemp) bits |= kSensorBitGpuTemp;
    if (opts_.popup.sensors) bits |= kSensorBitPopup;
    if (opts_.cpuTempExternalEnabled) bits |= kSensorBitCpuTempExt;
    if (opts_.cpuTempAcpiEnabled) bits |= kSensorBitCpuTempAcpi;
    sensorMaskBits_.store(bits);
}

void AppController::StartSensorWorker() {
    sensorStop_.store(false);
    sensorThread_ = std::thread([this]() {
        SystemSensorsMonitor monitor;
        monitor.Initialize();
        while (!sensorStop_.load()) {
            if (sensorPaused_.load()) {
                {
                    std::unique_lock<std::mutex> lk(sensorCvMutex_);
                    sensorCv_.wait(lk, [this]() { return sensorStop_.load() || !sensorPaused_.load(); });
                }
                if (sensorStop_.load()) break;
                // After sleep / lock: fresh delta baselines, GPU inventory (a laptop dGPU may have changed
                // power state) and driver libraries instead of values computed across the pause.
                monitor.Shutdown();
                monitor.Initialize();
                continue;
            }
            const bool popupOpen = popupOpenForWorker_.load();
            const bool settingsOpen = settingsOpenForWorker_.load();
            const uint32_t bits = sensorMaskBits_.load();
            const bool popupSensors = popupOpen && ((bits & kSensorBitPopup) != 0);
            SensorSampleMask mask{};
            mask.cpuTempExternal = (bits & kSensorBitCpuTempExt) != 0;
            mask.cpuTempAcpi = (bits & kSensorBitCpuTempAcpi) != 0;
            mask.cpu = popupSensors || (settingsOpen && mask.cpuTempAcpi) || ((bits & kSensorBitCpu) != 0);
            mask.cpuTemp = popupSensors || settingsOpen || ((bits & kSensorBitCpuTemp) != 0);
            mask.ram = popupSensors || ((bits & kSensorBitRam) != 0);
            mask.vram = popupSensors || ((bits & kSensorBitVram) != 0);
            mask.gpuTemp = popupSensors || ((bits & kSensorBitGpuTemp) != 0);
            mask.gpu = popupSensors;
            mask.disk = popupSensors;
            mask.network = popupSensors;
            mask.topProcesses = popupSensors && topProcsWanted_.load();

            const auto preset = static_cast<SensorPollPreset>(sensorPollPreset_.load());
            const int waitMs = SensorPollIntervalMs(preset, popupSensors);
            const uint64_t vramInterval = (waitMs > 150) ? static_cast<uint64_t>(waitMs - 150) : 0ULL;
            const SystemSensorsSnapshot snap = monitor.Sample(mask, vramInterval);
            {
                std::lock_guard<std::mutex> lock(sensorsMutex_);
                pendingSensors_ = snap;
            }
            if (hwnd_) {
                PostMessageW(hwnd_, WM_SENSORS_UPDATED, 0, 0);
            }

            // Network / disk / top CPU only took their baseline: resample soon so the
            // "System summary" never shows a full interval of zeros after the panel opens.
            const int nextWaitMs = snap.warmingUp ? std::min(waitMs, 350) : waitMs;
            std::unique_lock<std::mutex> lk(sensorCvMutex_);
            sensorCv_.wait_for(lk, std::chrono::milliseconds(nextWaitMs), [this]() {
                return sensorStop_.load() || sensorPaused_.load() || sensorWakeRequested_.exchange(false);
            });
        }
        monitor.Shutdown();
    });
}

void AppController::StopSensorWorker() {
    {
        std::lock_guard lock(sensorCvMutex_);
        sensorStop_.store(true);
    }
    sensorCv_.notify_all();
    if (sensorThread_.joinable()) {
        sensorThread_.join();
    }
}

std::unique_ptr<CapsuleWindow> AppController::CreateCapsuleWindow() {
    auto cap = std::make_unique<CapsuleWindow>();
    CapsuleWindow* rawPtr = cap.get();
    cap->Create(
        hInstance_,
        opts_.renderer,
        opts_.themeStyle,
        [this, rawPtr](const PanelTarget& target) { TogglePopup(target, rawPtr); },
        [this]() { ShowContextMenu(); });
    cap->SetMicToggleCallback([this]() {
        audio_.ToggleMicMute();
        RefreshAudioState();
    });
    cap->SetCameraToggleCallback([this]() {
        CameraController::OpenPrivacySettings();
    });
    cap->SetQuickActionCallback([this](int slot) {
        if (slot >= 0 && slot < 2) {
            LaunchCapsuleAction(opts_.capsule.quickActions[static_cast<size_t>(slot)]);
        }
    });
    cap->SetMediaPlayPauseCallback([this]() { media_.PlayPause(); });
    cap->SetMediaNextCallback([this]() { media_.Next(); });
    cap->SetMediaPrevCallback([this]() { media_.Previous(); });
    cap->SetVolumeWheelCallback([this, rawPtr](int notches) {
        HandleCapsuleVolumeWheel(rawPtr, notches);
    });
    return cap;
}

void AppController::HandleCapsuleVolumeWheel(CapsuleWindow* source, int notches) {
    if (!opts_.popup.audio || notches == 0) return;
    const float step = 0.04f * static_cast<float>(notches);
    const float nextVol = std::clamp(audioSnap_.masterVolume + step, 0.0f, 1.0f);
    audioSnap_.masterVolume = nextVol;
    if (nextVol > 0.005f) audioSnap_.masterMuted = false;
    const int pct = static_cast<int>(std::lround(nextVol * 100.0f));
    // Update capsule toast immediately; throttle COM write to prevent Bluetooth RPC lag.
    if (source) {
        source->ShowVolumeToast(pct, audioSnap_.masterMuted);
    } else if (auto* primary = PrimaryCapsuleSlot(); primary && primary->window) {
        primary->window->ShowVolumeToast(pct, audioSnap_.masterMuted);
    }
    if (popup_.IsVisible()) {
        PushStateToUi();
    }
    const uint64_t now = GetTickCount64();
    if ((now - lastWheelVolumeCommitMs_) >= 35ULL) {
        lastWheelVolumeCommitMs_ = now;
        pendingWheelVolume_ = -1.0f;
        KillTimer(hwnd_, TIMER_COMMIT_WHEEL_VOLUME);
        audio_.SetMasterVolume(nextVol);
    } else {
        pendingWheelVolume_ = nextVol;
        SetTimer(hwnd_, TIMER_COMMIT_WHEEL_VOLUME, 40, nullptr);
    }
}

void AppController::SyncCapsuleHwndsToPopup() {
    std::vector<HWND> hwnds;
    hwnds.reserve(capsules_.size());
    for (const auto& slot : capsules_) {
        if (slot.window && slot.window->Hwnd()) {
            hwnds.push_back(slot.window->Hwnd());
        }
    }
    popup_.SetCapsuleHwnds(hwnds);
}

AppController::CapsuleSlot* AppController::PrimaryCapsuleSlot() {
    for (auto& slot : capsules_) {
        if (slot.isPrimary) return &slot;
    }
    return capsules_.empty() ? nullptr : &capsules_.front();
}

AppController::CapsuleSlot* AppController::FindCapsuleSlotByWindow(const CapsuleWindow* window) {
    if (!window) return nullptr;
    for (auto& slot : capsules_) {
        if (slot.window.get() == window) return &slot;
    }
    return nullptr;
}

AppController::CapsuleSlot* AppController::FindCapsuleSlotByTaskbar(HWND taskbarHwnd) {
    if (!taskbarHwnd) return nullptr;
    for (auto& slot : capsules_) {
        if (slot.taskbarHwnd == taskbarHwnd) return &slot;
    }
    return nullptr;
}

int AppController::ComputeCapsuleExtraWidthDip() const {
    const bool hasMicBtn = opts_.capsule.micToggleButton && audioSnap_.hasMic;
    const bool camVisible =
        cameraSnap_.hasCamera &&
        (opts_.capsule.cameraMode == CapsuleCameraMode::Always ||
         (opts_.capsule.cameraMode == CapsuleCameraMode::WhenActiveOrBlocked &&
          (cameraSnap_.inUse || !cameraSnap_.accessAllowed)));
    const int activeQuickCount =
        (opts_.capsule.quickActions[0].kind != CapsuleActionKind::None && quickActionAvail_[0] ? 1 : 0) +
        (opts_.capsule.quickActions[1].kind != CapsuleActionKind::None && quickActionAvail_[1] ? 1 : 0);
    const int totalBtns = (hasMicBtn ? 1 : 0) + (camVisible ? 1 : 0) + activeQuickCount;
    int extraWidthDip = totalBtns > 0 ? (totalBtns * 28 + 10) : 0;
    if (opts_.capsule.player) {
        extraWidthDip += 36; // Dedicated right-side media equalizer slot + hairline divider.
    }
    if (CapsuleTimersVisible()) {
        extraWidthDip += 56; // Compact live timer micro-pill (Focus / KeepAwake).
    }
    if (opts_.batteriesEnabled && opts_.batteriesShowInCapsule && opts_.capsule.batteryCount >= 4) {
        extraWidthDip += 44; // Ensure 4th device fits comfortably when taskbar space allows.
    }
    if (opts_.capsule.textScale == UiTextScale::Large) {
        extraWidthDip += 32;
    }
    if (opts_.aiQuotasEnabled && opts_.aiQuotasShowInCapsule && AiBlockVisible()) {
        const bool stackedLayout = !opts_.capsule.singleRow && opts_.capsule.aiLayout != CapsuleAiLayout::BottomRow;
        if (opts_.capsuleQuotaProvider == "both") {
            extraWidthDip += stackedLayout ? 58 : 96;
        } else {
            extraWidthDip += 54;
        }
        if (opts_.capsuleQuotaWindowMode == CapsuleQuotaWindowMode::Both) {
            extraWidthDip += stackedLayout ? 24 : 34;
        }
    }
    return extraWidthDip;
}

void AppController::ScheduleLayoutUpdate() {
    // Paused: the recovery sequence re-reads everything on resume. Settling: the settle timer does.
    if (activity_.IsPaused() || DisplaySettling()) return;
    EnsureCapsuleAboveTaskbar();
    if (tracker_.IsAutoHideEnabled()) {
        UpdateAutoHideFast();
        for (const auto& slot : capsules_) {
            if (slot.autoHideNeedsUiaRefresh) return;
        }
    }
    if (hwnd_) {
        SetTimer(hwnd_, TIMER_DEBOUNCE_LAYOUT, 120, nullptr);
    }
}

void AppController::ScheduleZOrderBoost() {
    if (activity_.IsPaused() || DisplaySettling() || !hwnd_) return;
    EnsureCapsuleAboveTaskbar();
    // Quick Settings / Notification Center re-asserts Shell_TrayWnd at the end of its ~200 ms close animation.
    SetTimer(hwnd_, TIMER_ZORDER_BOOST, 250, nullptr);
}

void AppController::SyncAutoHideFastTimer(bool wantFast) {
    if (!hwnd_) return;
    if (wantFast && !autoHideFastTimerActive_) {
        autoHideFastTimerActive_ = SetTimer(hwnd_, TIMER_AUTOHIDE_FAST, 65, nullptr) != 0;
    } else if (!wantFast && autoHideFastTimerActive_) {
        KillTimer(hwnd_, TIMER_AUTOHIDE_FAST);
        autoHideFastTimerActive_ = false;
    }
}

void AppController::UpdateAutoHideFast() {
    if (!tracker_.IsAutoHideEnabled()) {
        SyncAutoHideFastTimer(false);
        return;
    }
    bool wantFast = false;
    bool needFullLayout = false;
    bool scheduleSettleUia = false;

    for (auto& slot : capsules_) {
        HWND tb = slot.taskbarHwnd;
        if (!tb || !IsWindow(tb)) continue;
        RECT tbRect{};
        if (!GetWindowRect(tb, &tbRect)) continue;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(MonitorFromWindow(tb, MONITOR_DEFAULTTONEAREST), &mi)) continue;
        const UINT curDpiU = GetDpiForWindow(tb);
        const int curDpi = curDpiU > 0 ? static_cast<int>(curDpiU) : 96;

        const bool fullscreenNow = tracker_.IsFullscreenActive(tb, mi.rcMonitor, slot.isPrimary);
        if (fullscreenNow) {
            if (slot.window && slot.window->IsVisible()) slot.window->Hide();
            slot.lastGeom.isFullscreenActive = true;
            slot.lastLayout.visible = false;
            continue;
        }

        const RectI tbRectI{tbRect.left, tbRect.top, tbRect.right, tbRect.bottom};
        const RectI monRectI{mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};
        const AutoHideStepResult step = EvaluateAutoHideStep(
            tbRectI, monRectI, curDpi, slot.prevVisibleHeightPx,
            slot.lastVisibleGeom, slot.lastVisibleLayout);
        slot.prevVisibleHeightPx = step.visibleHeightPx;

        if (step.action == AutoHideAction::HideNow) {
            slot.autoHideNeedsUiaRefresh = false;
            slot.lastGeom.isTaskbarHidden = true;
            slot.lastGeom.isFullscreenActive = false;
            slot.lastGeom.taskbarRect = tbRectI;
            slot.lastLayout.visible = false;
            hiddenRetryStreak_ = 0;
            if (slot.window && slot.window->IsVisible()) {
                slot.window->Hide();
            }
            if (!step.settled) wantFast = true;
        } else if (step.action == AutoHideAction::ShowCached) {
            wantFast = true;
            slot.lastGeom.isTaskbarHidden = false;
            slot.lastGeom.isFullscreenActive = false;
            slot.lastGeom.taskbarRect = tbRectI;
            slot.lastLayout = step.shiftedLayout;
            hiddenRetryStreak_ = 0;
            if (slot.window) {
                slot.window->ApplyLayout(step.shiftedLayout, curDpi);
                LiftCapsuleAboveTaskbar(slot);
            }
            if (step.slidingIn) {
                slot.autoHideNeedsUiaRefresh = true;
            } else if (step.settled && slot.autoHideNeedsUiaRefresh) {
                slot.autoHideNeedsUiaRefresh = false;
                scheduleSettleUia = true;
            }
        } else {
            wantFast = true;
            if (step.settled) {
                needFullLayout = true;
            } else {
                slot.autoHideNeedsUiaRefresh = true;
            }
        }
    }

    SyncAutoHideFastTimer(wantFast);
    if (needFullLayout) {
        UpdateLayoutNow();
    } else if (scheduleSettleUia && hwnd_) {
        SetTimer(hwnd_, TIMER_DEBOUNCE_LAYOUT, 140, nullptr);
    }
}

void AppController::SetSensorWorkerPaused(bool paused) {
    {
        std::lock_guard<std::mutex> lock(sensorCvMutex_);
        sensorPaused_.store(paused);
    }
    sensorCv_.notify_all();
}

void AppController::RegisterSystemNotifications() {
    if (!hwnd_) return;
    // Sleep / resume (a hidden window gets PBT_APMSUSPEND / RESUME only through this registration on
    // Modern Standby PCs), the screen going dark, and Win + L / RDP connect / disconnect.
    suspendNotify_ = RegisterSuspendResumeNotification(hwnd_, DEVICE_NOTIFY_WINDOW_HANDLE);
    displayNotify_ = RegisterPowerSettingNotification(hwnd_, &kGuidConsoleDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);
    wtsRegistered_ = WTSRegisterSessionNotification(hwnd_, NOTIFY_FOR_THIS_SESSION) != FALSE;
}

void AppController::UnregisterSystemNotifications() {
    if (suspendNotify_) {
        UnregisterSuspendResumeNotification(suspendNotify_);
        suspendNotify_ = nullptr;
    }
    if (displayNotify_) {
        UnregisterPowerSettingNotification(displayNotify_);
        displayNotify_ = nullptr;
    }
    if (wtsRegistered_ && hwnd_) {
        WTSUnRegisterSessionNotification(hwnd_);
        wtsRegistered_ = false;
    }
}

void AppController::SetActivityPause(PauseReason reason, bool on) {
    if (!activity_.Set(reason, on)) return;  // the overall paused / running state did not change
    const wchar_t* rName = reason == PauseReason::Suspended ? L"suspend"
                         : reason == PauseReason::DisplayOff ? L"display_off"
                         : reason == PauseReason::Locked ? L"lock"
                         : L"disconnect";
    diag::LogEvent(L"power", std::wstring(activity_.IsPaused() ? L"pause (" : L"resume (") + rName + L")");
    if (activity_.IsPaused()) {
        EnterSystemPause();
    } else {
        LeaveSystemPause();
    }
}

void AppController::HidePopupNow() {
    if (!popup_.IsVisible()) return;
    popup_.Hide();
    popupOpenForWorker_.store(false);
    aiQuota_.SetPopupOpen(false);
    activePopupTaskbar_ = nullptr;
}

void AppController::EnterSystemPause() {
    if (hwnd_) {
        KillTimer(hwnd_, TIMER_WATCHDOG);
        KillTimer(hwnd_, TIMER_DEBOUNCE_LAYOUT);
        KillTimer(hwnd_, TIMER_RECOVERY);
        KillTimer(hwnd_, TIMER_DISPLAY_SETTLE);
        KillTimer(hwnd_, TIMER_ZORDER_BOOST);
        KillTimer(hwnd_, TIMER_AUTOHIDE_FAST);
        KillTimer(hwnd_, TIMER_CRASH_TOAST);
        KillTimer(hwnd_, TIMER_NOTIFICATION_NEXT);
    }
    autoHideFastTimerActive_ = false;
    displaySettleUntilMs_ = 0;
    recoveryStep_ = 0;
    HidePopupNow();
    activeToastIsFocus_ = false;
    toast_.Destroy();
    notifications_.ClearActiveNotification();
    ReleaseFocusSoundBuffer();
    for (auto& slot : capsules_) {
        if (slot.window) slot.window->SetSystemPaused(true);
    }
    SetSensorWorkerPaused(true);
    battery_.SetSystemPaused(true);
    aiQuota_.SetSystemPaused(true);
}

void AppController::LeaveSystemPause() {
    remoteSession_ = IsRemoteSession();
    diag::LogEvent(
        L"app",
        std::wstring(L"start v") + kAppVersion +
            (IsPortableMode() ? L" portable" : L" installed") +
            (remoteSession_ ? L" rdp" : L" local"));
    for (auto& slot : capsules_) {
        if (slot.window) slot.window->SetSystemPaused(false);
    }
    SetSensorWorkerPaused(false);
    battery_.SetSystemPaused(false);
    aiQuota_.SetSystemPaused(false);
    hiddenRetryStreak_ = 0;
    lastHiddenRetryMs_ = 0;
    if (hwnd_) {
        SetTimer(hwnd_, TIMER_WATCHDOG, 300, nullptr);
        recoveryStep_ = 0;
        SetTimer(hwnd_, TIMER_RECOVERY, RecoveryStepDelayMs(0), nullptr);
    }
}

void AppController::RunRecoveryStep() {
    if (activity_.IsPaused()) return;
    // Explorer may have recreated the taskbar while the PC slept, monitors may have changed, and DWM
    // drops window attributes (backdrop, corners) across a lock / RDP switch: re-read and reapply.
    tracker_.RefreshTaskbarHandles();
    for (auto& slot : capsules_) {
        if (slot.window) slot.window->RefreshTheme();
    }
    popup_.RefreshTheme();
    // Monitors often re-attach right after resume: then the display-settle timer does the layout.
    if (!DisplaySettling()) UpdateLayoutNow();
    if (recoveryStep_ == 0 && !pendingCrashLogPath_.empty()) {
        MaybeShowCrashToast();
    } else if (recoveryStep_ == 0 && notifications_.HasPending()) {
        DrainNotificationQueue();
    }
    ++recoveryStep_;
    if (recoveryStep_ < kRecoverySteps && hwnd_) {
        SetTimer(hwnd_, TIMER_RECOVERY, RecoveryStepDelayMs(recoveryStep_), nullptr);
    }
}

void AppController::ApplyRenderModeChange() {
    const bool remote = IsRemoteSession();
    if (remote == remoteSession_) return;
    remoteSession_ = remote;
    diag::LogEvent(L"display", remote ? L"switched to RDP solid mode" : L"switched to local glass mode");
    // Console <-> RDP: flat solid rendering without blur and animations over RDP, glass back locally.
    HidePopupNow();
    for (auto& slot : capsules_) {
        if (slot.window) slot.window->RefreshTheme();
    }
    popup_.RefreshTheme();
    if (!activity_.IsPaused()) ScheduleLayoutUpdate();
}

bool AppController::DisplaySettling() const {
    return displaySettleUntilMs_ != 0 && GetTickCount64() < displaySettleUntilMs_;
}

void AppController::BeginDisplaySettle() {
    if (activity_.IsPaused() || !hwnd_) return;  // the recovery sequence re-reads everything on resume
    HidePopupNow();  // its anchor (capsule rect, monitor, DPI) is stale until the layout is redone
    displaySettleUntilMs_ = GetTickCount64() + kDisplaySettleMs;
    KillTimer(hwnd_, TIMER_DEBOUNCE_LAYOUT);
    SetTimer(hwnd_, TIMER_DISPLAY_SETTLE, kDisplaySettleMs, nullptr);
}

void AppController::UpdateLayoutNow() {
    const bool allMonitors = opts_.capsule.monitorsMode == CapsuleMonitorsMode::AllMonitors;
    const std::vector<TaskbarGeometry> geoms = tracker_.QueryAllGeometries(allMonitors);
    lastTaskbarEnumMs_ = GetTickCount64();

    if (capsules_.empty()) {
        CapsuleSlot primarySlot;
        primarySlot.isPrimary = true;
        primarySlot.window = CreateCapsuleWindow();
        if (primarySlot.window) {
            primarySlot.window->ApplySettings(opts_);
            primarySlot.window->UpdateMetrics(lastCapsuleMetrics_);
        }
        capsules_.push_back(std::move(primarySlot));
    }

    // Separate existing secondary slots so we can reuse them cleanly without flicker.
    std::vector<CapsuleSlot> oldSecondaries;
    if (capsules_.size() > 1) {
        oldSecondaries.reserve(capsules_.size() - 1);
        for (size_t i = 1; i < capsules_.size(); ++i) {
            oldSecondaries.push_back(std::move(capsules_[i]));
        }
        capsules_.resize(1);
    }

    const TaskbarGeometry* primaryGeom = nullptr;
    std::vector<const TaskbarGeometry*> secondaryGeoms;
    for (const auto& g : geoms) {
        if (g.isPrimary && !primaryGeom) {
            primaryGeom = &g;
        } else if (!g.isPrimary && allMonitors) {
            secondaryGeoms.push_back(&g);
        }
    }

    bool hwndListChanged = false;
    for (const TaskbarGeometry* sg : secondaryGeoms) {
        const HWND tbHwnd = reinterpret_cast<HWND>(sg->taskbarHandle);
        const HMONITOR mon = reinterpret_cast<HMONITOR>(sg->monitorHandle);
        auto it = std::find_if(oldSecondaries.begin(), oldSecondaries.end(),
                               [tbHwnd](const CapsuleSlot& s) { return s.taskbarHwnd == tbHwnd; });
        if (it != oldSecondaries.end()) {
            it->monitor = mon;
            capsules_.push_back(std::move(*it));
            oldSecondaries.erase(it);
        } else {
            CapsuleSlot slot;
            slot.taskbarHwnd = tbHwnd;
            slot.monitor = mon;
            slot.isPrimary = false;
            slot.window = CreateCapsuleWindow();
            if (slot.window) {
                slot.window->ApplySettings(opts_);
                slot.window->UpdateMetrics(lastCapsuleMetrics_);
            }
            capsules_.push_back(std::move(slot));
            hwndListChanged = true;
        }
    }

    // Destroy any secondary capsules whose monitors/taskbars disappeared or when switched to PrimaryOnly.
    if (!oldSecondaries.empty()) {
        for (auto& stale : oldSecondaries) {
            if (stale.window) stale.window->Destroy();
        }
        oldSecondaries.clear();
        hwndListChanged = true;
    }
    if (hwndListChanged) {
        SyncCapsuleHwndsToPopup();
    }

    const int extraWidthDip = ComputeCapsuleExtraWidthDip();

    auto applyGeomToSlot = [&](CapsuleSlot& slot, const TaskbarGeometry* newGeomPtr) -> bool {
        if (!newGeomPtr) {
            slot.lastLayout = {};
            if (slot.window) slot.window->Hide();
            return false;
        }
        const TaskbarGeometry& newGeom = *newGeomPtr;
        slot.taskbarHwnd = reinterpret_cast<HWND>(newGeom.taskbarHandle);
        slot.monitor = reinterpret_cast<HMONITOR>(newGeom.monitorHandle);

        const bool sameTaskbar =
            newGeom.taskbarRect.left == slot.lastGeom.taskbarRect.left &&
            newGeom.taskbarRect.top == slot.lastGeom.taskbarRect.top &&
            newGeom.taskbarRect.right == slot.lastGeom.taskbarRect.right &&
            newGeom.taskbarRect.bottom == slot.lastGeom.taskbarRect.bottom;
        if (!newGeom.isTaskbarHidden && !newGeom.isFullscreenActive &&
            !newGeom.hasReliableBounds && slot.lastLayout.visible && sameTaskbar) {
            slot.lastGeom.isTaskbarHidden = false;
            slot.lastGeom.isFullscreenActive = false;
            // Keep the monitor facts current, or the watchdog would see a "display change" every tick.
            slot.lastGeom.monitorRect = newGeom.monitorRect;
            slot.lastGeom.dpi = newGeom.dpi;
            return false;
        }

        slot.lastGeom = newGeom;
        const CapsuleLayoutResult rawLayout = ComputeCapsuleLayout(
            slot.lastGeom, opts_.placement, opts_.marginDip,
            slot.lastLayout.density, slot.lastLayout.placedOnLeft,
            opts_.capsule.singleRow, extraWidthDip);
        const CapsuleLayoutResult layout = StabilizeCapsuleLayout(rawLayout, slot.lastLayout, slot.lastGeom.dpi);
        const auto& oldRect = slot.lastLayout.rectPx;
        const auto& newRect = layout.rectPx;
        const bool positionChanged = oldRect.left != newRect.left || oldRect.top != newRect.top ||
                                     oldRect.right != newRect.right || oldRect.bottom != newRect.bottom;
        slot.lastLayout = layout;
        const int visH = std::min(slot.lastGeom.taskbarRect.bottom, slot.lastGeom.monitorRect.bottom) -
                         std::max(slot.lastGeom.taskbarRect.top, slot.lastGeom.monitorRect.top);
        slot.prevVisibleHeightPx = std::max(0, visH);
        if (layout.visible && newGeom.hasReliableBounds && !newGeom.isTaskbarHidden && !newGeom.isFullscreenActive) {
            slot.lastVisibleGeom = newGeom;
            slot.lastVisibleLayout = layout;
            slot.autoHideNeedsUiaRefresh = false;
            if (slot.isPrimary && !layout.rectPx.IsEmpty()) {
                lastValidToastAnchor_ = layout.rectPx;
                lastValidToastMonitor_ = newGeom.monitorRect;
                if (!newGeom.taskbarRect.IsEmpty() && newGeom.taskbarRect.top > lastValidToastMonitor_.top) {
                    lastValidToastMonitor_.bottom = std::min(lastValidToastMonitor_.bottom, newGeom.taskbarRect.top);
                }
                if (newGeom.dpi > 0) lastValidToastDpi_ = newGeom.dpi;
            }
        }
        if (slot.window) {
            slot.window->ApplyLayout(layout, slot.lastGeom.dpi);
        }
        const std::wstring stateTag = layout.visible
            ? (L"visible dpi=" + std::to_wstring(slot.lastGeom.dpi) +
               L" w=" + std::to_wstring(layout.rectPx.Width()))
            : (slot.lastGeom.isFullscreenActive ? std::wstring(L"hidden:fullscreen")
               : slot.lastGeom.isTaskbarHidden ? std::wstring(L"hidden:autohide")
               : !slot.lastGeom.hasReliableBounds ? std::wstring(L"hidden:uia")
               : std::wstring(L"hidden:no_space"));
        if (stateTag != slot.lastLoggedState) {
            slot.lastLoggedState = stateTag;
            diag::LogEvent(L"capsule", (slot.isPrimary ? L"primary " : L"secondary ") + stateTag);
        }
        return positionChanged;
    };

    bool activePopupPosChanged = false;
    CapsuleSlot* activePopupSlot = nullptr;
    for (size_t i = 0; i < capsules_.size(); ++i) {
        const TaskbarGeometry* g = (i == 0) ? primaryGeom : secondaryGeoms[i - 1];
        const bool posChanged = applyGeomToSlot(capsules_[i], g);
        if (activePopupTaskbar_ && capsules_[i].taskbarHwnd == activePopupTaskbar_) {
            activePopupSlot = &capsules_[i];
            activePopupPosChanged = posChanged;
        }
    }
    if (!activePopupSlot && !capsules_.empty()) {
        activePopupSlot = &capsules_.front();
    }

    EnsureCapsuleAboveTaskbar();
    if (tracker_.IsAutoHideEnabled()) {
        bool anyVisible = false;
        for (const auto& s : capsules_) {
            if (!s.lastGeom.isTaskbarHidden && !s.lastGeom.isFullscreenActive) {
                anyVisible = true;
                break;
            }
        }
        SyncAutoHideFastTimer(anyVisible);
    } else {
        SyncAutoHideFastTimer(false);
    }

    if (popup_.IsVisible()) {
        const bool hasSlot = activePopupSlot && activePopupSlot->window;
        const bool shouldClose = ShouldClosePopupOnLayout(
            hasSlot,
            hasSlot && activePopupSlot->lastLayout.visible,
            hasSlot && activePopupSlot->lastGeom.isTaskbarHidden,
            hasSlot && activePopupSlot->lastGeom.isFullscreenActive);
        if (shouldClose) {
            popup_.Hide();
            popupOpenForWorker_.store(false);
            aiQuota_.SetPopupOpen(false);
            activePopupTaskbar_ = nullptr;
        } else if (activePopupPosChanged && hasSlot && activePopupSlot->lastLayout.visible) {
            popup_.ShowAt(activePopupSlot->window->CurrentRect(),
                          activePopupSlot->lastGeom.monitorRect,
                          activePopupSlot->lastGeom.dpi, false);
        }
    }
}

void AppController::LiftCapsuleAboveTaskbar(const CapsuleSlot& slot) {
    if (!slot.window || !slot.window->IsVisible()) return;
    if (slot.lastGeom.isTaskbarHidden || slot.lastGeom.isFullscreenActive) return;
    if (!IsTaskbarAboveCapsule(slot)) return;
    HWND cap = slot.window->Hwnd();
    SetWindowPos(cap, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
    if (IsTaskbarAboveCapsule(slot)) {
        // After Windows 11 Quick Settings closes, DWM can leave Shell_TrayWnd above an already-TOPMOST window.
        // Cycling NOTOPMOST -> TOPMOST (without activating) forces DWM to re-promote the capsule.
        SetWindowPos(cap, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(cap, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
    }
}

void AppController::EnsureCapsuleAboveTaskbar() {
    for (const auto& slot : capsules_) {
        LiftCapsuleAboveTaskbar(slot);
    }
}

void AppController::CheckWatchdog() {
    const bool popupVisible = popup_.IsVisible();
    popupOpenForWorker_.store(popupVisible);
    aiQuota_.SetPopupOpen(popupVisible);
    if (aiQuota_.IsPausedForIdle()) {
        LASTINPUTINFO lii{sizeof(LASTINPUTINFO)};
        if (GetLastInputInfo(&lii)) {
            const uint64_t idleMs = static_cast<uint64_t>(static_cast<uint32_t>(GetTickCount() - lii.dwTime));
            if (idleMs < kAiIdlePauseThresholdMs) {
                aiQuota_.NotifyUserActivity();
            }
        }
    }

    const uint64_t nowMs = GetTickCount64();
    const bool allMonitors = opts_.capsule.monitorsMode == CapsuleMonitorsMode::AllMonitors;
    if (DisplaySettling()) return;  // the settle timer relays out once the display configuration is stable

    // Periodically check if secondary taskbars appeared/disappeared (e.g. Windows taskbar settings toggle).
    if (allMonitors && (nowMs - lastTaskbarEnumMs_) >= 2000ULL) {
        tracker_.RefreshTaskbarHandles();
        lastTaskbarEnumMs_ = nowMs;
        const auto& targets = tracker_.TaskbarTargets();
        bool listMismatch = (targets.size() != capsules_.size());
        if (!listMismatch) {
            for (size_t i = 0; i < targets.size(); ++i) {
                if (targets[i].hwnd != capsules_[i].taskbarHwnd) {
                    listMismatch = true;
                    break;
                }
            }
        }
        if (listMismatch) {
            UpdateLayoutNow();
            return;
        }
    }

    bool needRelayout = false;
    bool wantHiddenRetry = false;
    bool anyFullscreen = false;
    for (const auto& slot : capsules_) {
        HWND tb = slot.taskbarHwnd;
        if (!tb || !IsWindow(tb)) {
            tracker_.RefreshTaskbarHandles();
            needRelayout = true;
            break;
        }

        RECT tbRect{};
        GetWindowRect(tb, &tbRect);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(tb, MONITOR_DEFAULTTONEAREST), &mi);

        const UINT curDpi = GetDpiForWindow(tb);
        const bool hiddenNow = tracker_.IsTaskbarAutoHidden(tb, tbRect, mi.rcMonitor);
        const bool fullscreenNow = tracker_.IsFullscreenActive(tb, mi.rcMonitor, slot.isPrimary);
        anyFullscreen = anyFullscreen || fullscreenNow;
        const bool rectChanged = tbRect.left != slot.lastGeom.taskbarRect.left ||
                                 tbRect.top != slot.lastGeom.taskbarRect.top ||
                                 tbRect.right != slot.lastGeom.taskbarRect.right ||
                                 tbRect.bottom != slot.lastGeom.taskbarRect.bottom ||
                                 mi.rcMonitor.left != slot.lastGeom.monitorRect.left ||
                                 mi.rcMonitor.top != slot.lastGeom.monitorRect.top ||
                                 mi.rcMonitor.right != slot.lastGeom.monitorRect.right ||
                                 mi.rcMonitor.bottom != slot.lastGeom.monitorRect.bottom ||
                                 (curDpi > 0 && static_cast<int>(curDpi) != slot.lastGeom.dpi);
        const bool displayChanged = !slot.lastGeom.monitorRect.IsEmpty() &&
            (mi.rcMonitor.left != slot.lastGeom.monitorRect.left ||
             mi.rcMonitor.top != slot.lastGeom.monitorRect.top ||
             mi.rcMonitor.right != slot.lastGeom.monitorRect.right ||
             mi.rcMonitor.bottom != slot.lastGeom.monitorRect.bottom ||
             (curDpi > 0 && static_cast<int>(curDpi) != slot.lastGeom.dpi));
        if (displayChanged) {
            // Resolution / scale of this monitor changed: wait until the configuration settles.
            BeginDisplaySettle();
            return;
        }

        if (hiddenNow != slot.lastGeom.isTaskbarHidden ||
            fullscreenNow != slot.lastGeom.isFullscreenActive ||
            rectChanged) {
            if (tracker_.IsAutoHideEnabled() && !fullscreenNow && fullscreenNow == slot.lastGeom.isFullscreenActive) {
                UpdateAutoHideFast();
                return;
            }
            needRelayout = true;
            break;
        }
        if (slot.window && !slot.window->IsVisible() && !hiddenNow && !fullscreenNow) {
            wantHiddenRetry = true;  // retried below with a back-off, not on every 300 ms tick forever
        }

        if (slot.window && slot.window->IsVisible() && !hiddenNow && !fullscreenNow && IsTaskbarAboveCapsule(slot)) {
            LiftCapsuleAboveTaskbar(slot);
        }
    }
    // A fullscreen game pauses active HID requests (4K / 8K mice stay smooth); leaving it reads once.
    battery_.SetGameMode(anyFullscreen && opts_.batteryPauseInFullscreen);
    if (!pendingCrashLogPath_.empty() && !anyFullscreen && !activity_.IsPaused()) {
        MaybeShowCrashToast();
    } else if (notifications_.HasPending() && !anyFullscreen && !activity_.IsPaused() && !toast_.IsVisible()) {
        DrainNotificationQueue();
    }
    if (needRelayout) {
        UpdateLayoutNow();
        return;
    }
    if (!wantHiddenRetry) {
        hiddenRetryStreak_ = 0;
    } else if (nowMs - lastHiddenRetryMs_ >= static_cast<uint64_t>(HiddenCapsuleRetryIntervalMs(hiddenRetryStreak_))) {
        // A one-frame UI Automation miss recovers within 300 ms; a capsule that really has no room
        // (or a classic taskbar still starting) is re-tried every 2 s instead of a UIA scan per tick.
        lastHiddenRetryMs_ = nowMs;
        ++hiddenRetryStreak_;
        UpdateLayoutNow();
        return;
    }

    const uint64_t camIntervalMs = camera_.IsLiveMonitorActive() ? 5000ULL : 1500ULL;
    if (CameraWanted(opts_) && (nowMs - lastCameraPollMs_) >= camIntervalMs) {
        RefreshCameraState(false);
    }
    if ((nowMs - lastQuickActionCheckMs_) >= 15000ULL) {
        RefreshQuickActionAvailability();
    }
    if (keepAwake_.Mode() != KeepAwakeMode::Off && keepAwake_.ExpiresAtUnixSec() > 0) {
        const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
        if (keepAwake_.CheckExpiry(nowSec)) {
            PushStateToUi();
        } else if (popup_.IsVisible() && (nowSec - lastKeepAwakeTickSec_) >= 15) {
            lastKeepAwakeTickSec_ = nowSec;
            PushStateToUi();
        }
    }
    if (popup_.IsVisible() && (nowMs - lastPowerPollMs_) >= 5000ULL) {
        const LaptopPowerInfo prev = laptopPower_;
        RefreshLaptopPower(false);
        if (laptopPower_ != prev) {
            PushStateToUi();
        }
    }
}

bool AppController::IsTaskbarAboveCapsule(const CapsuleSlot& slot) const {
    HWND tb = slot.taskbarHwnd;
    HWND cap = slot.window ? slot.window->Hwnd() : nullptr;
    if (!tb || !cap) return false;
    for (HWND above = GetWindow(cap, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
        if (above == tb || GetAncestor(above, GA_ROOT) == tb) return true;
    }
    return false;
}

void AppController::TogglePopup(const PanelTarget& target, CapsuleWindow* sourceCapsule) {
    CapsuleSlot* slot = FindCapsuleSlotByWindow(sourceCapsule);
    HMONITOR cursorMon = nullptr;
    if (!slot) {
        // Tray icon or keyboard invocation: pick capsule on cursor's monitor, or anchor on cursor's monitor.
        POINT cursor{};
        if (GetCursorPos(&cursor)) {
            cursorMon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
            for (auto& s : capsules_) {
                if (s.monitor == cursorMon && s.window && s.window->IsVisible()) {
                    slot = &s;
                    break;
                }
            }
        }
        if (!slot) {
            CapsuleSlot* primary = PrimaryCapsuleSlot();
            if (!cursorMon || (primary && primary->monitor == cursorMon)) {
                slot = primary;
            }
        }
    }

    HWND targetTaskbar = slot ? slot->taskbarHwnd : nullptr;
    const bool switchingMonitor =
        popup_.IsVisible() && sourceCapsule != nullptr &&
        targetTaskbar != nullptr && targetTaskbar != activePopupTaskbar_;

    if (popup_.IsVisible() && !switchingMonitor) {
        popup_.Hide();
        popupOpenForWorker_.store(false);
        aiQuota_.SetPopupOpen(false);
        activePopupTaskbar_ = nullptr;
        return;
    }
    if (!switchingMonitor && popup_.WasAutoHiddenRecently(220)) {
        return;
    }
    // A CLI may have been installed or removed since the last look (a few file checks, on click only).
    if (RefreshAiCliPresence()) {
        const CapsuleWindow* const window = slot ? slot->window.get() : nullptr;
        UpdateLayoutNow();  // may rebuild capsules_: `slot` is not valid any more
        PushStateToUi();
        slot = window ? FindCapsuleSlotByWindow(window) : nullptr;
        if (!slot) {
            CapsuleSlot* primary = PrimaryCapsuleSlot();
            if (!cursorMon || (primary && primary->monitor == cursorMon)) slot = primary;
        }
        targetTaskbar = slot ? slot->taskbarHwnd : nullptr;
    }
    if (opts_.batteriesEnabled) battery_.NotifyPanelOpened();

    TaskbarGeometry geom = slot ? slot->lastGeom : TaskbarGeometry{};
    if (geom.monitorRect.IsEmpty()) {
        MONITORINFO mi{sizeof(mi)};
        POINT cursor{};
        GetCursorPos(&cursor);
        HMONITOR mon = cursorMon ? cursorMon : MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        if (GetMonitorInfoW(mon, &mi)) {
            geom.monitorRect = RectI{mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};
            for (const auto& tb : tracker_.TaskbarTargets()) {
                if (tb.monitor == mon && tb.hwnd && IsWindow(tb.hwnd)) {
                    const UINT tbDpi = GetDpiForWindow(tb.hwnd);
                    if (tbDpi > 0) geom.dpi = static_cast<int>(tbDpi);
                    break;
                }
            }
            if (geom.dpi <= 0 && hwnd_) {
                const UINT d = GetDpiForWindow(hwnd_);
                geom.dpi = d > 0 ? static_cast<int>(d) : 96;
            }
        }
    }
    RectI capRect = (slot && slot->window) ? slot->window->CurrentRect() : RectI{};
    if (capRect.IsEmpty()) {
        MONITORINFO mi{sizeof(mi)};
        const HMONITOR mon = cursorMon ? cursorMon : MonitorFromPoint(POINT{geom.monitorRect.left + 1, geom.monitorRect.top + 1}, MONITOR_DEFAULTTONEAREST);
        RECT wa{geom.monitorRect.left, geom.monitorRect.top, geom.monitorRect.right, geom.monitorRect.bottom};
        if (GetMonitorInfoW(mon, &mi)) {
            wa = mi.rcWork;
        }
        const int w = DipToPx(220, geom.dpi);
        const int h = DipToPx(40, geom.dpi);
        const int margin = DipToPx(16, geom.dpi);
        const int bottomEdge = wa.bottom;
        capRect = RectI{
            wa.right - w - margin,
            bottomEdge,
            wa.right - margin,
            bottomEdge + h};
    }

    activePopupTaskbar_ = targetTaskbar;
    popupOpenForWorker_.store(true);
    aiQuota_.SetPopupOpen(true);
    {
        std::lock_guard lock(sensorCvMutex_);
        sensorWakeRequested_.store(true);
    }
    sensorCv_.notify_all();
    RefreshAudioState(popup_.IsMixerExpanded());
    if (CameraWanted(opts_)) {
        RefreshCameraState(false);
    }
    if (RadioWanted(opts_)) {
        radio_.RequestRefresh();
        radioSnap_ = radio_.GetSnapshot();
    }
    if (opts_.popup.media) mediaSnap_ = media_.GetSnapshot();
    if (opts_.batteriesEnabled) batterySnap_ = battery_.GetSnapshot();
    if (opts_.aiQuotasEnabled) {
        aiQuotaSnap_ = aiQuota_.GetSnapshot();
    }
    RefreshLaptopPower(laptopPower_.hasBattery);
    PushStateToUi();
    if (slot && slot->window) {
        const RectI liveCap = slot->window->CurrentRect();
        if (!liveCap.IsEmpty()) capRect = liveCap;
    }
    popup_.NavigateTo(target);
    popup_.ShowAt(capRect, geom.monitorRect, geom.dpi, true);
    if (target.section != PanelSection::Summary) {
        popup_.NavigateTo(target);
    }
}

void AppController::OpenPopupTo(const PanelTarget& target) {
    if (popup_.IsVisible()) {
        popup_.NavigateTo(target);
        if (popup_.Hwnd()) SetForegroundWindow(popup_.Hwnd());
        return;
    }
    TogglePopup(target, nullptr);
}

} // namespace tamado
