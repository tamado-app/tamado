#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>

#include "ai/AiQuotaManager.h"
#include "app/AppConfig.h"
#include "app/HotkeyManager.h"
#include "app/NotificationManager.h"
#include "app/SystemActivity.h"
#include "app/UpdateClient.h"
#include "app/WinTheme.h"
#include "audio/AudioController.h"
#include "audio/CameraController.h"
#include "audio/FocusTimer.h"
#include "audio/KeepAwake.h"
#include "audio/MediaController.h"
#include "audio/RadioController.h"
#include "battery/BatteryForecast.h"
#include "battery/BatteryManager.h"
#include "diag/DiagnosticsExport.h"
#include "diag/HwReportClient.h"
#include "sensors/SystemSensors.h"
#include "taskbar/TaskbarLayout.h"
#include "taskbar/TaskbarTracker.h"
#include "ui/CapsuleWindow.h"
#include "ui/FocusToastWindow.h"
#include "ui/PopupWindow.h"
#include "ui/SettingsWindow.h"
#include "ui/TrayIcon.h"

namespace tamado {

class AppController {
public:
    bool Init(HINSTANCE hInstance, const AppOptions& opts, bool isFirstRun = false);
    int RunMessageLoop();
    void Shutdown();

private:
    void HideEverything();   // first thing on exit: nothing frozen stays on the taskbar or in the tray

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void ApplyFirstRunAutoDetect();
    bool RefreshAiCliPresence();   // true when the "CLI installed" answer changed
    bool AiBlockVisible() const;   // decision 2A: no AI block on a clean PC
    void ConfigureModules(const UserConfig* previous);
    static bool AudioWanted(const UserConfig& c);
    static bool SensorsWanted(const UserConfig& c);
    static bool CameraWanted(const UserConfig& c);
    static bool RadioWanted(const UserConfig& c);
    void HandleHotkey(HotkeyAction action);
    void CycleAudioOutput();
    void ToggleFocusByHotkey();
    bool ApplySettings(const UserConfig& config);
    void SetThemeStyle(ThemeStyle style);
    void SetPlacementMode(PlacementMode mode);
    void OpenSettings(bool focusUpdates = false);
    bool HasAvailableUpdate() const;
    std::wstring AvailableUpdateVersionW() const;
    bool IsPrimaryFullscreenActive() const;
    BatterySnapshot BuildVisibleBatteries() const;
    bool ShowToast(ToastContent content, bool playNotificationSound = false);
    void DrainNotificationQueue();
    void ScheduleNotificationDrain();
    void MaybeShowUpdateToast();
    void MaybeShowCrashToast();
    void StartDiagnosticsExport();   // tray / Settings / empty Devices block: report on a worker thread
    void RequestHwReportCandidatesAsync();
    void SendHwReportsAsync(const std::vector<diag::HwReportPayload>& payloads);
    void MaybeTriggerAutoHwReportAsync();
    void StopHwReportWorker();
    void ForgetBatteryDevice(const std::wstring& id);
    void RegisterHidNotifications(); // WM_DEVICECHANGE for HID arrivals (2.4 GHz receivers)
    void ShowContextMenu();
    void HandleMenuCommand(UINT cmd);
    void RefreshAudioState(bool forceSessions = false);
    void RefreshCameraState(bool refreshHardware);
    void RefreshQuickActionAvailability();
    void RefreshLaptopPower(bool includeBrightness);
    BatteryActivityContext QueryBatteryActivityContext();
    void PushStateToUi();

    void UpdateSensorWorkerMask();
    void StartSensorWorker();
    void StopSensorWorker();
    void SetSensorWorkerPaused(bool paused);

    // OS lifecycle (Modern Standby / sleep, screen off, Win + L, RDP): one gate pauses all polling.
    void RegisterSystemNotifications();
    void UnregisterSystemNotifications();
    void SetActivityPause(PauseReason reason, bool on);
    void EnterSystemPause();
    void LeaveSystemPause();
    void RunRecoveryStep();
    void ApplyRenderModeChange();
    void BeginDisplaySettle();
    bool DisplaySettling() const;
    void HidePopupNow();

    struct CapsuleSlot {
        HWND taskbarHwnd = nullptr;
        HMONITOR monitor = nullptr;
        bool isPrimary = false;
        std::unique_ptr<CapsuleWindow> window;
        TaskbarGeometry lastGeom{};
        CapsuleLayoutResult lastLayout{};
        TaskbarGeometry lastVisibleGeom{};
        CapsuleLayoutResult lastVisibleLayout{};
        int prevVisibleHeightPx = 0;
        bool autoHideNeedsUiaRefresh = false;
        std::wstring lastLoggedState;
    };

    std::unique_ptr<CapsuleWindow> CreateCapsuleWindow();
    void SyncCapsuleHwndsToPopup();
    CapsuleSlot* PrimaryCapsuleSlot();
    CapsuleSlot* FindCapsuleSlotByWindow(const CapsuleWindow* window);
    CapsuleSlot* FindCapsuleSlotByTaskbar(HWND taskbarHwnd);
    int ComputeCapsuleExtraWidthDip() const;
    void HandleCapsuleVolumeWheel(CapsuleWindow* source, int notches);

    void ScheduleLayoutUpdate();
    void ScheduleZOrderBoost();
    void UpdateAutoHideFast();
    void SyncAutoHideFastTimer(bool wantFast);
    void UpdateLayoutNow();
    void LiftCapsuleAboveTaskbar(const CapsuleSlot& slot);
    void EnsureCapsuleAboveTaskbar();
    void CheckWatchdog();
    bool IsTaskbarAboveCapsule(const CapsuleSlot& slot) const;
    void TogglePopup(const PanelTarget& target = {}, CapsuleWindow* sourceCapsule = nullptr);
    void OpenPopupTo(const PanelTarget& target);
    void TriggerUpdateCheckAsync(bool manual);
    void TriggerUpdateInstallAsync();
    void StopUpdateWorker();
    void MaybeScheduleDailyUpdateCheck();
    void TriggerAiProviderSetup(const std::string& providerId);
    void StopAiSetupWatcher();
    void SyncCountdownTimer();
    void OnCountdownTick();
    void ShowFocusCompletedToast(FocusPhase completedPhase, int completedMinutes);
    bool CapsuleTimersVisible() const;

    static constexpr uint32_t kSensorBitCpu = 1u << 0;
    static constexpr uint32_t kSensorBitRam = 1u << 1;
    static constexpr uint32_t kSensorBitVram = 1u << 2;
    static constexpr uint32_t kSensorBitGpuTemp = 1u << 3;
    static constexpr uint32_t kSensorBitPopup = 1u << 4;
    static constexpr uint32_t kSensorBitCpuTemp = 1u << 5;
    static constexpr uint32_t kSensorBitCpuTempExt = 1u << 6;
    static constexpr uint32_t kSensorBitCpuTempAcpi = 1u << 7;

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT wmTaskbarCreated_ = 0;
    AppOptions opts_;
    std::vector<CapsuleSlot> capsules_;
    CapsuleMetrics lastCapsuleMetrics_{};
    HWND activePopupTaskbar_ = nullptr;
    uint64_t lastTaskbarEnumMs_ = 0;

    SystemSensorsSnapshot sensorsSnap_{};
    SystemSensorsSnapshot pendingSensors_{};
    AudioSnapshot audioSnap_{};
    CameraSnapshot cameraSnap_{};
    RadioSnapshot radioSnap_{};
    uint64_t lastCameraPollMs_ = 0;
    LaptopPowerInfo laptopPower_{};
    bool brightnessSupported_ = false;
    uint64_t lastPowerPollMs_ = 0;
    uint64_t lastWheelVolumeCommitMs_ = 0;
    float pendingWheelVolume_ = -1.0f;
    int64_t lastKeepAwakeTickSec_ = 0;
    bool countdownTimerActive_ = false;
    bool lastCapsuleTimerVisible_ = false;
    QuickActionType pendingScreenCapture_ = QuickActionType::None;
    uint64_t lastScreenCaptureMs_ = 0;
    std::array<bool, 2> quickActionAvail_{false, false};
    uint64_t lastQuickActionCheckMs_ = 0;
    MediaSnapshot mediaSnap_{};
    BatterySnapshot batterySnap_{};
    AiQuotaSnapshot aiQuotaSnap_{};
    bool aiCliInstalled_ = false;
    BatteryForecastModel batteryForecast_;
    std::wstring batteryModelPath_;

    std::mutex sensorsMutex_;
    std::mutex sensorCvMutex_;
    std::condition_variable sensorCv_;
    std::atomic<bool> sensorStop_{false};
    std::atomic<bool> popupOpenForWorker_{false};
    std::atomic<bool> settingsOpenForWorker_{false};
    std::atomic<bool> topProcsWanted_{false};
    std::atomic<bool> sensorWakeRequested_{false};
    std::atomic<uint32_t> sensorMaskBits_{kSensorBitCpu | kSensorBitRam | kSensorBitVram | kSensorBitPopup};
    std::atomic<int> sensorPollPreset_{static_cast<int>(SensorPollPreset::Balanced)};
    std::thread sensorThread_;

    mutable std::mutex updateMutex_;
    UpdateState updateState_;
    std::wstring pendingCrashLogPath_;
    NotificationManager notifications_;
    HotkeyManager hotkeys_;
    bool activeToastIsFocus_ = false;
    RectI lastValidToastAnchor_{};
    RectI lastValidToastMonitor_{};
    int lastValidToastDpi_ = 0;
    std::atomic<bool> updateStop_{false};
    std::atomic<bool> updateBusy_{false};
    int updateAutoFailStreak_ = 0;
    std::thread updateThread_;
    std::atomic<bool> aiSetupStop_{false};
    std::thread aiSetupThread_;
    std::atomic<bool> diagBusy_{false};
    std::thread diagThread_;
    std::mutex diagMutex_;
    std::unique_ptr<diag::DiagExportResult> diagResult_;
    std::atomic<bool> hwReportStop_{false};
    std::atomic<bool> hwReportBusy_{false};
    std::thread hwReportThread_;
    std::mutex hwReportMutex_;
    std::vector<diag::HwReportCandidate> hwReportCandidates_;
    std::unique_ptr<diag::HwReportBatchResult> hwReportBatchResult_;
    bool autoHwReportTried_ = false;
    bool hideBatteriesIfNoneFound_ = false;  // first run on a PC without Bluetooth
    bool audioLevelsPending_ = false;
    HDEVNOTIFY hidNotify_ = nullptr;

    ActivityGate activity_;
    HPOWERNOTIFY suspendNotify_ = nullptr;
    HPOWERNOTIFY displayNotify_ = nullptr;
    bool wtsRegistered_ = false;
    bool remoteSession_ = false;
    size_t recoveryStep_ = 0;
    uint64_t displaySettleUntilMs_ = 0;
    int hiddenRetryStreak_ = 0;
    uint64_t lastHiddenRetryMs_ = 0;
    bool autoHideFastTimerActive_ = false;
    int lastLoggedBatteryCount_ = -1;
    std::wstring lastLoggedAiIssue_;
    std::atomic<bool> sensorPaused_{false};

    TaskbarTracker tracker_;
    AudioController audio_;
    CameraController camera_;
    RadioController radio_;
    MediaController media_;
    BatteryManager battery_;
    AiQuotaManager aiQuota_;
    KeepAwake keepAwake_;
    FocusTimer focusTimer_;
    ToastWindow toast_;
    PopupWindow popup_;
    TrayIcon tray_;
    SettingsWindow settings_;
};

} // namespace tamado
