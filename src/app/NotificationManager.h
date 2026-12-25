#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <string>

#include "ai/AiQuotaTypes.h"
#include "app/AppConfig.h"
#include "app/NotificationPolicy.h"
#include "battery/BatteryTypes.h"

namespace tamado {

enum class NotificationKind {
    BatteryLow,
    BatteryCritical,
    BatteryFull,
    AiQuotaLow,
    AiQuotaRecovered,
    UpdateAvailable,
    CrashDetected
};

enum class NotificationPriority {
    Normal = 0,
    High = 1
};

struct NotificationItem {
    NotificationKind kind = NotificationKind::BatteryLow;
    NotificationPriority priority = NotificationPriority::Normal;
    std::string dedupeKey;
    std::wstring targetId;        // device id or AI provider id for PanelTarget navigation
    std::wstring subjectName;     // device display name or AI provider label
    std::wstring detailText;      // forecast text (battery) or window label (AI)
    int percent = -1;             // battery % or AI remaining %
    int64_t resetAtUnixSec = 0;   // AI window reset timestamp (if available)
    std::string version;          // normalized version for UpdateAvailable
    std::wstring crashLogPath;    // file path for CrashDetected
    int autoDismissMs = 11000;    // 10-12 s for regular notices; 15 s for update/crash
};

struct NotificationDeliveryContext {
    bool activityPaused = false;
    bool fullscreenActive = false;
    bool toastCurrentlyVisible = false;
    bool settingsOpenOnUpdates = false;
};

// Pure notification rules engine and queue for Tamado (tamado_core, zero UI dependencies).
// Enforces anti-spam hysteresis for wireless batteries (low, critical, charged 100% with
// charging heuristic), per-reset-cycle AI quota alerts, one-shot update/crash notices,
// priority queueing, and quiet deferral during OS pause or fullscreen apps.
class NotificationManager {
public:
    static constexpr int kCriticalBatteryPercent = 5;
    static constexpr int kBatteryHysteresisPercent = 5;
    static constexpr int kFullResetMaxPercent = 94;
    static constexpr int kHeuristicChargeMinRise = 5;
    static constexpr int kAiLowRemainingPercent = 10;
    static constexpr int kAiRecoveredRemainingPercent = 80;
    static constexpr size_t kMaxQueueSize = 6;
    static constexpr int kDefaultToastMs = 11000;
    static constexpr int kImportantToastMs = 15000;

    // Evaluates fresh, non-hidden battery readings and enqueues low / critical / charged 100% events.
    void ObserveBatteries(
        const BatterySnapshot& snap,
        int lowThresholdPercent,
        const NotificationSettings& settings,
        int64_t nowUnixSec);

    // Evaluates fresh AI quota windows and enqueues low (<= 10%) / restored (>= 80%) events.
    // Remains completely silent while aiBlockVisible is false.
    void ObserveAiQuotas(
        const AiQuotaSnapshot& snap,
        bool aiBlockVisible,
        const NotificationSettings& settings,
        int64_t nowUnixSec);

    // Evaluates release availability via NotificationPolicy and enqueues/cancels the update notice.
    void ObserveUpdate(
        const UpdateNotificationContext& ctx,
        const NotificationSettings& settings);

    // Enqueues the calm one-shot post-crash notice (High priority).
    void NotifyCrash(const std::wstring& crashLogPath);

    // Drops any queued notifications whose category or global switch was turned off.
    void PruneDisabled(const NotificationSettings& settings);

    // Clears per-device hysteresis state and queued alerts when the user forgets a device.
    void ForgetDevice(const std::wstring& deviceId);

    // Clears the currently displayed toast dedupe key once the toast has closed or been dismissed.
    void ClearActiveNotification() { activeDedupeKey_.clear(); }

    // Pops the next eligible notification when delivery conditions allow (no visible toast,
    // not paused by ActivityGate, not muted by fullscreen). Re-checks toggles before popping.
    bool TryPopNext(
        const NotificationSettings& settings,
        const NotificationDeliveryContext& ctx,
        NotificationItem& out);

    size_t PendingCount() const { return queue_.size(); }
    bool HasPending() const { return !queue_.empty(); }
    void ClearQueue() { queue_.clear(); }

private:
    struct BatteryDeviceState {
        bool initialized = false;
        int lastPercent = -1;
        int minFreshPercent = 101;
        bool sawChargingSession = false;
        bool lowNotified = false;
        bool critNotified = false;
        bool fullNotified = false;
    };

    struct AiWindowState {
        bool initialized = false;
        int lastRemaining = -1;
        int64_t lastResetBucket = 0;
        bool lowNotifiedForCycle = false;
        bool wasExhausted = false;
        bool recoveredNotifiedForCycle = false;
    };

    static int64_t BucketResetTime(int64_t resetAtUnixSec);
    static bool IsKindEnabled(NotificationKind kind, const NotificationSettings& settings);
    static std::wstring NormalizeBatteryIdentity(const BatteryDeviceView& d);
    static std::wstring NormalizeBatteryAlias(const BatteryDeviceView& d);
    static std::string MakeDeviceKey(const char* prefix, const std::wstring& deviceId);
    static std::string MakeAiWindowKey(const AiProviderSnapshot& p, const AiQuotaWindow& w);

    void MigrateBatteryIdentity(const std::wstring& oldKey, const std::wstring& newKey, const std::wstring& newTargetId);
    void Enqueue(NotificationItem item);
    void EraseByKey(const std::string& dedupeKey);
    void EraseByKind(NotificationKind kind);

    std::map<std::wstring, BatteryDeviceState> batteryState_;
    std::map<std::wstring, std::wstring> batteryAliasToKey_;
    std::map<std::string, AiWindowState> aiState_;
    std::deque<NotificationItem> queue_;
    std::string activeDedupeKey_;
};

} // namespace tamado
