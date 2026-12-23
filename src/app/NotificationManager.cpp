#include "app/NotificationManager.h"

#include <algorithm>
#include <utility>

#include "ai/MiniJson.h"
#include "app/UpdateLogic.h"

namespace tamado {

int64_t NotificationManager::BucketResetTime(int64_t resetAtUnixSec) {
    if (resetAtUnixSec <= 0) return 0;
    // Bucket to 5-minute intervals so minor API timestamp jitter does not look like a new cycle.
    return (resetAtUnixSec + 150) / 300;
}

bool NotificationManager::IsKindEnabled(NotificationKind kind, const NotificationSettings& settings) {
    if (kind == NotificationKind::CrashDetected) {
        return true;
    }
    if (!settings.enabled) {
        return false;
    }
    switch (kind) {
    case NotificationKind::BatteryLow:
    case NotificationKind::BatteryCritical:
        return settings.lowBattery;
    case NotificationKind::BatteryFull:
        return settings.fullBattery;
    case NotificationKind::AiQuotaLow:
    case NotificationKind::AiQuotaRecovered:
        return settings.aiQuotas;
    case NotificationKind::UpdateAvailable:
        return settings.updates;
    case NotificationKind::CrashDetected:
        return true;
    }
    return false;
}

std::string NotificationManager::MakeDeviceKey(const char* prefix, const std::wstring& deviceId) {
    return std::string(prefix) + ":" + WideToUtf8(deviceId);
}

std::string NotificationManager::MakeAiWindowKey(const AiProviderSnapshot& p, const AiQuotaWindow& w) {
    return p.providerId + "|" + p.accountId + "|" +
           std::to_string(static_cast<int>(w.kind)) + "|" + WideToUtf8(w.label);
}

void NotificationManager::EraseByKey(const std::string& dedupeKey) {
    if (dedupeKey.empty()) return;
    std::erase_if(queue_, [&](const NotificationItem& it) {
        return it.dedupeKey == dedupeKey;
    });
}

void NotificationManager::EraseByKind(NotificationKind kind) {
    std::erase_if(queue_, [&](const NotificationItem& it) {
        return it.kind == kind;
    });
}

void NotificationManager::Enqueue(NotificationItem item) {
    if (!item.dedupeKey.empty()) {
        for (auto& existing : queue_) {
            if (existing.dedupeKey == item.dedupeKey) {
                existing = std::move(item);
                return;
            }
        }
    }

    if (queue_.size() >= kMaxQueueSize) {
        // Drop the oldest Normal-priority item to make room; if all are High, drop oldest.
        auto dropIt = std::find_if(queue_.begin(), queue_.end(), [](const NotificationItem& it) {
            return it.priority == NotificationPriority::Normal;
        });
        if (dropIt != queue_.end()) {
            queue_.erase(dropIt);
        } else {
            queue_.pop_front();
        }
    }

    if (item.priority == NotificationPriority::High) {
        // Insert after any existing High-priority items, ahead of Normal items (FIFO per tier).
        auto pos = std::find_if(queue_.begin(), queue_.end(), [](const NotificationItem& it) {
            return it.priority != NotificationPriority::High;
        });
        queue_.insert(pos, std::move(item));
    } else {
        queue_.push_back(std::move(item));
    }
}

void NotificationManager::ObserveBatteries(
    const BatterySnapshot& snap,
    int lowThresholdPercent,
    const NotificationSettings& settings,
    int64_t /*nowUnixSec*/) {
    const int lowThr = std::clamp(lowThresholdPercent, kCriticalBatteryPercent, 50);

    for (const auto& d : snap.devices) {
        if (d.id.empty()) continue;
        if (d.freshness != BatteryFreshness::Fresh) continue;
        if (d.percent < 0 || d.percent > 100) continue;

        const int p = d.percent;
        auto& st = batteryState_[d.id];
        const std::wstring displayName = !d.shortName.empty() ? d.shortName : d.name;

        // Always update hysteresis resets so charging/unplugging stays accurate even while muted.
        if (p > lowThr + kBatteryHysteresisPercent) {
            st.lowNotified = false;
        }
        if (p > kCriticalBatteryPercent + kBatteryHysteresisPercent) {
            st.critNotified = false;
        }
        if (p <= kFullResetMaxPercent) {
            st.fullNotified = false;
        }

        if (!st.initialized) {
            st.initialized = true;
            st.lastPercent = p;
            st.minFreshPercent = p;
            if (d.isCharging && p < 100) {
                st.sawChargingSession = true;
            }
            if (p == 100) {
                // Never emit "Charged 100%" on startup or first sighting of a full device.
                st.fullNotified = true;
            }
        } else {
            if (d.isCharging && p < 100) {
                st.sawChargingSession = true;
            }
            if (p < st.minFreshPercent) {
                st.minFreshPercent = p;
            }
            // Charging heuristic for BT Classic HFP / 2.4 GHz dongles that lack an explicit charging flag:
            // require at least +5% climb from <= 95% to ignore +/-3-4% battery voltage bounce.
            if (!st.sawChargingSession &&
                st.minFreshPercent <= 95 &&
                p >= st.minFreshPercent + kHeuristicChargeMinRise) {
                st.sawChargingSession = true;
            }
            // If the device clearly discharged without charging flag, clear any stale charging session.
            if (!d.isCharging && p <= st.lastPercent - 3) {
                st.sawChargingSession = false;
                st.minFreshPercent = p;
            }
            st.lastPercent = p;
        }

        // 1. Charged 100% check
        if (p == 100) {
            const bool shouldFireFull = st.sawChargingSession && !st.fullNotified;
            st.sawChargingSession = false;
            st.minFreshPercent = 100;
            if (shouldFireFull) {
                st.fullNotified = true;
                EraseByKey(MakeDeviceKey("bat_low", d.id));
                EraseByKey(MakeDeviceKey("bat_crit", d.id));
                if (settings.enabled && settings.fullBattery) {
                    NotificationItem item;
                    item.kind = NotificationKind::BatteryFull;
                    item.priority = NotificationPriority::Normal;
                    item.dedupeKey = MakeDeviceKey("bat_full", d.id);
                    item.targetId = d.id;
                    item.subjectName = displayName;
                    item.percent = 100;
                    item.autoDismissMs = kDefaultToastMs;
                    Enqueue(std::move(item));
                }
            }
            continue;
        }

        // 2. Low / Critical battery check (skip charging devices and cancel pending low alerts if plugged in)
        if (d.isCharging) {
            EraseByKey(MakeDeviceKey("bat_low", d.id));
            EraseByKey(MakeDeviceKey("bat_crit", d.id));
            continue;
        }

        if (p <= kCriticalBatteryPercent) {
            const std::string critKey = MakeDeviceKey("bat_crit", d.id);
            if (!st.critNotified && settings.enabled && settings.lowBattery) {
                st.critNotified = true;
                st.lowNotified = true; // critical supersedes normal low
                EraseByKey(MakeDeviceKey("bat_low", d.id));
                NotificationItem item;
                item.kind = NotificationKind::BatteryCritical;
                item.priority = NotificationPriority::High;
                item.dedupeKey = critKey;
                item.targetId = d.id;
                item.subjectName = displayName;
                item.detailText = d.forecastText;
                item.percent = p;
                item.autoDismissMs = kDefaultToastMs;
                Enqueue(std::move(item));
            } else {
                // If already queued (e.g. deferred during fullscreen), keep its value fresh.
                for (auto& queued : queue_) {
                    if (queued.dedupeKey == critKey) {
                        queued.subjectName = displayName;
                        queued.detailText = d.forecastText;
                        queued.percent = p;
                        break;
                    }
                }
            }
        } else if (p <= lowThr) {
            const std::string lowKey = MakeDeviceKey("bat_low", d.id);
            if (!st.lowNotified && settings.enabled && settings.lowBattery) {
                st.lowNotified = true;
                NotificationItem item;
                item.kind = NotificationKind::BatteryLow;
                item.priority = NotificationPriority::Normal;
                item.dedupeKey = lowKey;
                item.targetId = d.id;
                item.subjectName = displayName;
                item.detailText = d.forecastText;
                item.percent = p;
                item.autoDismissMs = kDefaultToastMs;
                Enqueue(std::move(item));
            } else {
                for (auto& queued : queue_) {
                    if (queued.dedupeKey == lowKey) {
                        queued.subjectName = displayName;
                        queued.detailText = d.forecastText;
                        queued.percent = p;
                        break;
                    }
                }
            }
        }
    }
}

void NotificationManager::ObserveAiQuotas(
    const AiQuotaSnapshot& snap,
    bool aiBlockVisible,
    const NotificationSettings& settings,
    int64_t /*nowUnixSec*/) {
    if (!aiBlockVisible) {
        // Stay completely silent while the AI block is hidden (decision 2A / hidden by user).
        EraseByKind(NotificationKind::AiQuotaLow);
        EraseByKind(NotificationKind::AiQuotaRecovered);
        return;
    }

    for (const auto& p : snap.providers) {
        if (p.providerId.empty()) continue;
        if (p.stale) continue;
        if (p.status != AiQuotaStatus::Ok && p.status != AiQuotaStatus::RateLimited) continue;

        const std::wstring provLabel = !p.label.empty()
            ? p.label
            : Utf8ToWide(p.providerId);
        const std::wstring provIdW = Utf8ToWide(p.providerId);

        for (const auto& w : p.windows) {
            const int rem = w.RemainingPercent();
            if (rem < 0) continue; // PAYG or non-percentage window

            const std::string key = MakeAiWindowKey(p, w);
            auto& st = aiState_[key];
            const int64_t resetBucket = BucketResetTime(w.resetAtUnixSec);

            if (!st.initialized) {
                st.initialized = true;
                st.lastResetBucket = resetBucket;
            } else if (resetBucket > 0 && st.lastResetBucket > 0 && resetBucket > st.lastResetBucket) {
                // New reset window started: allow one low and one recovery alert for the new cycle.
                st.lowNotifiedForCycle = false;
                st.recoveredNotifiedForCycle = false;
                st.lastResetBucket = resetBucket;
            } else if (resetBucket > 0 && st.lastResetBucket == 0) {
                st.lastResetBucket = resetBucket;
            }

            st.lastRemaining = rem;

            if (rem <= kAiLowRemainingPercent) {
                st.wasExhausted = true;
                const std::string lowKey = "ai_low:" + key;
                if (!st.lowNotifiedForCycle && settings.enabled && settings.aiQuotas) {
                    st.lowNotifiedForCycle = true;
                    st.recoveredNotifiedForCycle = false;
                    EraseByKey("ai_rec:" + key);

                    NotificationItem item;
                    item.kind = NotificationKind::AiQuotaLow;
                    item.priority = NotificationPriority::Normal;
                    item.dedupeKey = lowKey;
                    item.targetId = provIdW;
                    item.subjectName = provLabel;
                    item.detailText = w.label;
                    item.percent = rem;
                    item.resetAtUnixSec = w.resetAtUnixSec;
                    item.autoDismissMs = kDefaultToastMs;
                    Enqueue(std::move(item));
                } else {
                    for (auto& queued : queue_) {
                        if (queued.dedupeKey == lowKey) {
                            queued.percent = rem;
                            queued.resetAtUnixSec = w.resetAtUnixSec;
                            break;
                        }
                    }
                }
            } else if (rem >= kAiRecoveredRemainingPercent) {
                if (st.wasExhausted) {
                    st.wasExhausted = false;
                    if (!st.recoveredNotifiedForCycle && settings.enabled && settings.aiQuotas) {
                        st.recoveredNotifiedForCycle = true;
                        EraseByKey("ai_low:" + key);

                        NotificationItem item;
                        item.kind = NotificationKind::AiQuotaRecovered;
                        item.priority = NotificationPriority::Normal;
                        item.dedupeKey = "ai_rec:" + key;
                        item.targetId = provIdW;
                        item.subjectName = provLabel;
                        item.detailText = w.label;
                        item.percent = rem;
                        item.resetAtUnixSec = w.resetAtUnixSec;
                        item.autoDismissMs = kDefaultToastMs;
                        Enqueue(std::move(item));
                    }
                }
                // For windows without an explicit reset timestamp, recovery >= 80% starts a new cycle.
                if (resetBucket == 0) {
                    st.lowNotifiedForCycle = false;
                }
            }
        }
    }
}

void NotificationManager::ObserveUpdate(
    const UpdateNotificationContext& ctx,
    const NotificationSettings& settings) {
    const UpdateToastDecision decision = EvaluateUpdateToast(settings, ctx);
    if (decision == UpdateToastDecision::Suppress) {
        EraseByKind(NotificationKind::UpdateAvailable);
        return;
    }

    const std::string normVer = NormalizeNotificationVersion(ctx.availableVersion);
    if (normVer.empty()) return;

    EraseByKind(NotificationKind::UpdateAvailable);
    NotificationItem item;
    item.kind = NotificationKind::UpdateAvailable;
    item.priority = NotificationPriority::Normal;
    item.dedupeKey = "update:" + normVer;
    item.version = normVer;
    item.autoDismissMs = kImportantToastMs;
    Enqueue(std::move(item));
}

void NotificationManager::NotifyCrash(const std::wstring& crashLogPath) {
    if (crashLogPath.empty()) return;
    NotificationItem item;
    item.kind = NotificationKind::CrashDetected;
    item.priority = NotificationPriority::High;
    item.dedupeKey = "crash";
    item.crashLogPath = crashLogPath;
    item.autoDismissMs = kImportantToastMs;
    Enqueue(std::move(item));
}

void NotificationManager::PruneDisabled(const NotificationSettings& settings) {
    std::erase_if(queue_, [&](const NotificationItem& it) {
        return !IsKindEnabled(it.kind, settings);
    });
}

void NotificationManager::ForgetDevice(const std::wstring& deviceId) {
    if (deviceId.empty()) return;
    batteryState_.erase(deviceId);
    EraseByKey(MakeDeviceKey("bat_low", deviceId));
    EraseByKey(MakeDeviceKey("bat_crit", deviceId));
    EraseByKey(MakeDeviceKey("bat_full", deviceId));
}

bool NotificationManager::TryPopNext(
    const NotificationSettings& settings,
    const NotificationDeliveryContext& ctx,
    NotificationItem& out) {
    PruneDisabled(settings);
    if (queue_.empty()) return false;
    if (ctx.toastCurrentlyVisible || ctx.activityPaused) return false;

    for (auto it = queue_.begin(); it != queue_.end();) {
        if (it->kind == NotificationKind::UpdateAvailable) {
            UpdateNotificationContext updCtx;
            updCtx.updateAvailable = true;
            updCtx.availableVersion = it->version;
            updCtx.activityPaused = ctx.activityPaused;
            updCtx.fullscreenActive = ctx.fullscreenActive;
            updCtx.settingsOpenOnUpdates = ctx.settingsOpenOnUpdates;
            const UpdateToastDecision d = EvaluateUpdateToast(settings, updCtx);
            if (d == UpdateToastDecision::Suppress) {
                it = queue_.erase(it);
                continue;
            }
            if (d == UpdateToastDecision::Defer) {
                ++it;
                continue;
            }
        } else if (it->kind == NotificationKind::CrashDetected) {
            if (ctx.fullscreenActive) {
                ++it;
                continue;
            }
        } else {
            if (ctx.fullscreenActive && settings.muteInFullscreen) {
                ++it;
                continue;
            }
        }

        out = std::move(*it);
        queue_.erase(it);
        return true;
    }
    return false;
}

} // namespace tamado
