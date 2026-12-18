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
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void ApplyFirstRunAutoDetect();
    void ConfigureModules(const UserConfig* previous);
    static bool SensorsWanted(const UserConfig& c);
    static bool CameraWanted(const UserConfig& c);
    static bool RadioWanted(const UserConfig& c);
    bool ApplySettings(const UserConfig& config);
    void SetThemeStyle(ThemeStyle style);
    void SetPlacementMode(PlacementMode mode);
    void OpenSettings();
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

    struct CapsuleSlot {
        HWND taskbarHwnd = nullptr;
        HMONITOR monitor = nullptr;
        bool isPrimary = false;
        std::unique_ptr<CapsuleWindow> window;
        TaskbarGeometry lastGeom{};
        CapsuleLayoutResult lastLayout{};
    };

    std::unique_ptr<CapsuleWindow> CreateCapsuleWindow();
    void SyncCapsuleHwndsToPopup();
    CapsuleSlot* PrimaryCapsuleSlot();
    CapsuleSlot* FindCapsuleSlotByWindow(const CapsuleWindow* window);
    CapsuleSlot* FindCapsuleSlotByTaskbar(HWND taskbarHwnd);
    int ComputeCapsuleExtraWidthDip() const;
    void HandleCapsuleVolumeWheel(CapsuleWindow* source, int notches);

    void ScheduleLayoutUpdate();
    void UpdateLayoutNow();
    void EnsureCapsuleAboveTaskbar();
    void CheckWatchdog();
    bool IsTaskbarAboveCapsule(const CapsuleSlot& slot) const;
    void TogglePopup(const PanelTarget& target = {}, CapsuleWindow* sourceCapsule = nullptr);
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
    BatteryForecastModel batteryForecast_;
    std::wstring batteryModelPath_;

    std::mutex sensorsMutex_;
    std::mutex sensorCvMutex_;
    std::condition_variable sensorCv_;
    std::atomic<bool> sensorStop_{false};
    std::atomic<bool> popupOpenForWorker_{false};
    std::atomic<bool> topProcsWanted_{false};
    std::atomic<bool> sensorWakeRequested_{false};
    std::atomic<uint32_t> sensorMaskBits_{kSensorBitCpu | kSensorBitRam | kSensorBitVram | kSensorBitPopup};
    std::atomic<int> sensorPollPreset_{static_cast<int>(SensorPollPreset::Balanced)};
    std::thread sensorThread_;

    std::mutex updateMutex_;
    UpdateState updateState_;
    std::atomic<bool> updateStop_{false};
    std::atomic<bool> updateBusy_{false};
    std::thread updateThread_;
    std::atomic<bool> aiSetupStop_{false};
    std::thread aiSetupThread_;

    TaskbarTracker tracker_;
    AudioController audio_;
    CameraController camera_;
    RadioController radio_;
    MediaController media_;
    BatteryManager battery_;
    AiQuotaManager aiQuota_;
    KeepAwake keepAwake_;
    FocusTimer focusTimer_;
    FocusToastWindow focusToast_;
    PopupWindow popup_;
    TrayIcon tray_;
    SettingsWindow settings_;
};

} // namespace tamado
