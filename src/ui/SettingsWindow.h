#pragma once

#include <functional>
#include <windows.h>

#include "ai/AiQuotaTypes.h"
#include "app/AppConfig.h"
#include "app/HotkeyManager.h"
#include "app/UpdateClient.h"
#include "battery/BatteryTypes.h"
#include "diag/HwReport.h"
#include "diag/HwReportClient.h"
#include "sensors/CpuTempSources.h"
#include "taskbar/TaskbarLayout.h"

namespace tamado {

class CapsuleWindow;

struct SettingsUpdateHooks {
    UpdateState initialState;
    std::function<void()> onCheckNow;
    std::function<void()> onInstallUpdate;
    std::function<void()> onExportDiagnostics;  // "Общее → Диагностика" and the empty Devices list
    std::function<void(const std::wstring&)> onForgetDevice;
};

struct SettingsAiHooks {
    AiQuotaSnapshot initialSnapshot;
    std::function<void(const std::string&)> onSetupProvider;
    std::function<void()> onRefreshQuotas;
};

struct SettingsHotkeyHooks {
    HotkeyStatusArray initialStatuses{};
    std::function<void(bool suspend)> onSuspendHotkeys; // temporarily unregister Tamado hotkeys while recording
};

struct SettingsHwReportHooks {
    std::function<void()> onRequestCandidates;
    std::function<void(const std::vector<diag::HwReportPayload>&)> onSendReports;
};

struct SettingsWindowHooks {
    RectI popupRectPx{};
    CpuTempReading initialCpuTemp{};
    std::function<void(HWND)> onCreated;
    std::function<void()> onZOrderSync;
    std::function<void()> onClosed;
    std::function<void(const SettingsWindowBounds&)> onBoundsChanged;
};

class SettingsWindow {
public:
    using Apply = std::function<bool(const UserConfig&)>;
    using PreviewTint = std::function<void(int)>;

    SettingsWindow() = default;
    ~SettingsWindow();
    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    bool Show(HINSTANCE instance, HWND owner, const UserConfig& config,
              const BatterySnapshot& batteries, Apply apply, bool activate = true, PreviewTint previewTint = {},
              const CapsuleWindow* capsulePreview = nullptr, PreviewTint previewCapsuleTint = {},
              PreviewTint previewWidth = {}, bool brightnessSupported = false,
              SettingsUpdateHooks updateHooks = {},
              SettingsAiHooks aiHooks = {},
              SettingsHotkeyHooks hotkeyHooks = {},
              SettingsHwReportHooks hwReportHooks = {},
              SettingsWindowHooks windowHooks = {});
    void Close();
    bool Translate(MSG& message) const;
    void Refresh(const UserConfig& config);
    void SetUpdateState(const UpdateState& state);
    void SetCpuTempReading(const CpuTempReading& reading);
    void SetAiQuotaState(const AiQuotaSnapshot& snapshot);
    void SetHotkeyStatuses(const HotkeyStatusArray& statuses);
    void SetHwReportCandidates(const std::vector<diag::HwReportCandidate>& candidates);
    void SetHwReportSendProgress(int current, int total);
    void SetHwReportBatchResult(const diag::HwReportBatchResult& result);
    void OpenHwReportModal();
    void SetHwReportTechDetailsExpanded(bool expanded);
    void SelectPage(int pageIndex);
    void FocusUpdatesSection();
    int CurrentPage() const;
    void SetSearchQuery(const std::wstring& query);
    int SearchResultCount() const;
    bool VerifyLayoutIntegrity() const;
    HWND Hwnd() const { return hwnd_; }

private:
    HWND hwnd_ = nullptr;
};

} // namespace tamado
