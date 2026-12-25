#include "app/NotificationManager.h"

#include <algorithm>
#include <cwctype>
#include <utility>

#include "ai/MiniJson.h"
#include "app/UpdateLogic.h"
#include "battery/BatteryRegistry.h"

namespace tamado {

namespace {

std::wstring LowerTrimAscii(const std::wstring& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::iswspace(s[b])) ++b;
    while (e > b && std::iswspace(s[e - 1])) --e;
    std::wstring out = s.substr(b, e - b);
    for (wchar_t& ch : out) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return out;
}

bool IsGenericAliasName(const std::wstring& clean) {
    if (clean.size() < 4) return true;
    static constexpr const wchar_t* kGeneric[] = {
        L"mouse", L"keyboard", L"headset", L"headphones", L"controller", L"gamepad",
        L"bluetooth device", L"bluetooth low energy", L"hid-compliant", L"usb receiver",
        L"hid keyboard device", L"hid-compliant mouse", L"wireless mouse", L"wireless keyboard"
    };
    for (const wchar_t* g : kGeneric) {
        if (clean == g) return true;
    }
    return false;
}

} // namespace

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

std::wstring NotificationManager::NormalizeBatteryIdentity(const BatteryDeviceView& d) {
    const std::wstring cid = NormalizeContainerId(d.containerId);
    if (!cid.empty()) {
        return cid;
    }
    return LowerTrimAscii(d.id);
}

std::wstring NotificationManager::NormalizeBatteryAlias(const BatteryDeviceView& d) {
    const std::wstring& raw = !d.name.empty() ? d.name : d.shortName;
    std::wstring s = LowerTrimAscii(raw);
    if (s.starts_with(L"le_") || s.starts_with(L"le-")) {
        s.erase(0, 3);
    } else if (s.starts_with(L"ble_") || s.starts_with(L"ble-")) {
        s.erase(0, 4);
    }
    std::wstring collapsed;
    collapsed.reserve(s.size());
    bool prevSpace = false;
    for (wchar_t ch : s) {
        if (std::iswspace(ch)) {
            if (!collapsed.empty() && !prevSpace) collapsed.push_back(L' ');
            prevSpace = true;
        } else {
            collapsed.push_back(ch);
            prevSpace = false;
        }
    }
    while (!collapsed.empty() && collapsed.back() == L' ') collapsed.pop_back();
    if (IsGenericAliasName(collapsed)) return {};
    return collapsed;
}

void NotificationManager::MigrateBatteryIdentity(
    const std::wstring& oldKey,
    const std::wstring& newKey,
    const std::wstring& newTargetId) {
    if (oldKey.empty() || newKey.empty() || oldKey == newKey) return;
    auto oldIt = batteryState_.find(oldKey);
    if (oldIt != batteryState_.end()) {
        batteryState_[newKey] = std::move(oldIt->second);
        batteryState_.erase(oldIt);
    }
    for (auto& [alias, mappedKey] : batteryAliasToKey_) {
        if (mappedKey == oldKey) {
            mappedKey = newKey;
        }
    }
    static constexpr const char* kPrefixes[] = {"bat_low", "bat_crit", "bat_full"};
    for (const char* pfx : kPrefixes) {
        const std::string oldDedupe = MakeDeviceKey(pfx, oldKey);
        const std::string newDedupe = MakeDeviceKey(pfx, newKey);
        if (activeDedupeKey_ == oldDedupe) {
            activeDedupeKey_ = newDedupe;
        }
        for (auto& queued : queue_) {
            if (queued.dedupeKey == oldDedupe) {
                queued.dedupeKey = newDedupe;
                queued.targetId = newTargetId;
            }
        }
    }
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
        if (item.dedupeKey == activeDedupeKey_) {
            return;
        }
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
        const std::wstring canonKey = NormalizeBatteryIdentity(d);
        if (canonKey.empty()) continue;
        const std::wstring alias = NormalizeBatteryAlias(d);
        if (batteryState_.find(canonKey) == batteryState_.end() && !alias.empty()) {
            const auto aliasIt = batteryAliasToKey_.find(alias);
            if (aliasIt != batteryAliasToKey_.end() && aliasIt->second != canonKey &&
                batteryState_.find(aliasIt->second) != batteryState_.end()) {
                MigrateBatteryIdentity(aliasIt->second, canonKey, d.id);
            }
        }
        if (!alias.empty()) {
            batteryAliasToKey_[alias] = canonKey;
        }
        auto& st = batteryState_[canonKey];
        const std::wstring displayName = !d.shortName.empty() ? d.shortName : d.name;

        // Always update hysteresis resets so charging/unplugging stays accurate even while muted.
        if (p > lowThr + kBatteryHysteresisPercent) {
            st.lowNotified = false;
            if (activeDedupeKey_ == MakeDeviceKey("bat_low", canonKey)) activeDedupeKey_.clear();
        }
        if (p > kCriticalBatteryPercent + kBatteryHysteresisPercent) {
            st.critNotified = false;
            if (activeDedupeKey_ == MakeDeviceKey("bat_crit", canonKey)) activeDedupeKey_.clear();
        }
        if (p <= kFullResetMaxPercent) {
            st.fullNotified = false;
            if (activeDedupeKey_ == MakeDeviceKey("bat_full", canonKey)) activeDedupeKey_.clear();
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
                EraseByKey(MakeDeviceKey("bat_low", canonKey));
                EraseByKey(MakeDeviceKey("bat_crit", canonKey));
                if (settings.enabled && settings.fullBattery) {
                    NotificationItem item;
                    item.kind = NotificationKind::BatteryFull;
                    item.priority = NotificationPriority::Normal;
                    item.dedupeKey = MakeDeviceKey("bat_full", canonKey);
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
            EraseByKey(MakeDeviceKey("bat_low", canonKey));
            EraseByKey(MakeDeviceKey("bat_crit", canonKey));
            continue;
        }

        if (p <= kCriticalBatteryPercent) {
            const std::string critKey = MakeDeviceKey("bat_crit", canonKey);
            if (!st.critNotified && settings.enabled && settings.lowBattery) {
                st.critNotified = true;
                st.lowNotified = true; // critical supersedes normal low
                EraseByKey(MakeDeviceKey("bat_low", canonKey));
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
                        queued.targetId = d.id;
                        queued.subjectName = displayName;
                        queued.detailText = d.forecastText;
                        queued.percent = p;
                        break;
                    }
                }
            }
        } else if (p <= lowThr) {
            const std::string lowKey = MakeDeviceKey("bat_low", canonKey);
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
                        queued.targetId = d.id;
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
    const std::wstring lowerId = LowerTrimAscii(deviceId);
    const std::wstring normCid = NormalizeContainerId(deviceId);
    auto matchesKey = [&](const std::wstring& k) {
        return k == deviceId || k == lowerId || (!normCid.empty() && k == normCid);
    };
    for (auto it = batteryState_.begin(); it != batteryState_.end();) {
        if (matchesKey(it->first)) {
            const std::wstring key = it->first;
            it = batteryState_.erase(it);
            for (auto ait = batteryAliasToKey_.begin(); ait != batteryAliasToKey_.end();) {
                if (ait->second == key) ait = batteryAliasToKey_.erase(ait);
                else ++ait;
            }
            EraseByKey(MakeDeviceKey("bat_low", key));
            EraseByKey(MakeDeviceKey("bat_crit", key));
            EraseByKey(MakeDeviceKey("bat_full", key));
        } else {
            ++it;
        }
    }
    EraseByKey(MakeDeviceKey("bat_low", lowerId));
    EraseByKey(MakeDeviceKey("bat_crit", lowerId));
    EraseByKey(MakeDeviceKey("bat_full", lowerId));
    if (!normCid.empty()) {
        EraseByKey(MakeDeviceKey("bat_low", normCid));
        EraseByKey(MakeDeviceKey("bat_crit", normCid));
        EraseByKey(MakeDeviceKey("bat_full", normCid));
    }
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
        activeDedupeKey_ = out.dedupeKey;
        queue_.erase(it);
        return true;
    }
    return false;
}

} // namespace tamado
