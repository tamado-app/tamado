#pragma once

#include <functional>
#include <windows.h>

#include "ai/AiQuotaTypes.h"
#include "app/AppConfig.h"
#include "app/UpdateClient.h"
#include "battery/BatteryTypes.h"

namespace tamado {

class CapsuleWindow;

struct SettingsUpdateHooks {
    UpdateState initialState;
    std::function<void()> onCheckNow;
    std::function<void()> onInstallUpdate;
    std::function<void()> onExportDiagnostics;  // "Общее → Диагностика" and the empty Devices list
};

struct SettingsAiHooks {
    AiQuotaSnapshot initialSnapshot;
    std::function<void(const std::string&)> onSetupProvider;
    std::function<void()> onRefreshQuotas;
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
              SettingsAiHooks aiHooks = {});
    void Close();
    bool Translate(MSG& message) const;
    void Refresh(const UserConfig& config);
    void SetUpdateState(const UpdateState& state);
    void SetAiQuotaState(const AiQuotaSnapshot& snapshot);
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
