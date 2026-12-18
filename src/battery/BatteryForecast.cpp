#include "battery/BatteryForecast.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <vector>
#include <windows.h>

#include "ai/AiQuotaLogic.h"
#include "ai/MiniJson.h"

namespace tamado {

namespace {

constexpr double kMinRatePctPerHour = 0.005; // ~833 days full discharge floor (ultra-low-power keyboards)
constexpr double kMaxRatePctPerHour = 60.0;  // ~100 min full discharge ceiling
constexpr double kLowKneeThreshold = 20.0;
constexpr double kLowKneeFactor = 0.72;      // Conservative Li-ion dropoff below 20%

double UpdateEwma(double current, double sample, int count) {
    if (current <= 0.0 || count <= 0) return sample;
    const double alpha = (count < 6) ? 0.35 : 0.20;
    return current * (1.0 - alpha) + sample * alpha;
}

bool IsDeviceActive(DeviceCategory category, const BatteryActivityContext& activity) {
    if (category == DeviceCategory::Headset) {
        return activity.audioActive;
    }
    return activity.userInputActive;
}

std::wstring FormatTrackedDuration(int minutes) {
    if (minutes < 60) {
        return std::to_wstring(minutes) + L" мин";
    }
    const int hours = minutes / 60;
    const int remMin = minutes % 60;
    if (hours < 48) {
        if (remMin >= 10) {
            return std::to_wstring(hours) + L" ч " + std::to_wstring(remMin) + L" м";
        }
        return std::to_wstring(hours) + L" ч";
    }
    const int days = hours / 24;
    const int remHrs = hours % 24;
    if (remHrs >= 4) {
        return std::to_wstring(days) + L" дн. " + std::to_wstring(remHrs) + L" ч";
    }
    return std::to_wstring(days) + L" дн.";
}

} // namespace

std::string BatteryForecastModel::MakeDeviceKey(const BatteryDeviceView& device) {
    if (!device.containerId.empty()) {
        return "cid:" + WideToUtf8(device.containerId);
    }
    if (!device.id.empty()) {
        return "id:" + WideToUtf8(device.id);
    }
    return "name:" + WideToUtf8(device.name);
}

std::wstring BatteryForecastModel::FormatForecastMinutes(int minutes, DeviceCategory category, bool audioContext) {
    if (minutes <= 0) return L"";
    const std::wstring suffix = (category == DeviceCategory::Headset && audioContext) ? L" звука" : L"";
    if (minutes < 60) {
        const int rounded = std::max(5, ((minutes + 2) / 5) * 5);
        return L"~" + std::to_wstring(rounded) + L" мин" + suffix;
    }
    const double hours = static_cast<double>(minutes) / 60.0;
    if (hours < 4.0) {
        const double halfHours = std::round(hours * 2.0) / 2.0;
        if (std::abs(halfHours - std::round(halfHours)) < 0.05) {
            return L"~" + std::to_wstring(static_cast<int>(std::lround(halfHours))) + L" ч" + suffix;
        }
        wchar_t buf[32]{};
        swprintf_s(buf, L"~%.1f ч", halfHours);
        std::wstring res(buf);
        std::replace(res.begin(), res.end(), L'.', L',');
        return res + suffix;
    }
    if (hours < 48.0) {
        return L"~" + std::to_wstring(static_cast<int>(std::lround(hours))) + L" ч" + suffix;
    }
    const int days = std::max(2, static_cast<int>(std::lround(hours / 24.0)));
    return L"~" + std::to_wstring(days) + L" дн." + suffix;
}

bool BatteryForecastModel::ObserveSnapshot(
    const BatterySnapshot& snapshot,
    int64_t nowUnixSec,
    const BatteryActivityContext& activity,
    int maxPollGapSec) {
    const bool wasDirty = dirty_;
    for (const auto& device : snapshot.devices) {
        ObserveDevice(device, nowUnixSec, activity, maxPollGapSec);
    }
    return dirty_ && !wasDirty;
}

void BatteryForecastModel::ObserveDevice(
    const BatteryDeviceView& device,
    int64_t nowUnixSec,
    const BatteryActivityContext& activity,
    int maxPollGapSec) {
    const std::string key = MakeDeviceKey(device);
    if (key.empty()) return;

    auto& tr = live_[key];
    const auto resetTracker = [&](bool keepShown) {
        const bool hadProgress = tr.stepStartPercent >= 0 && (tr.accumulatedSec >= 60.0 || !tr.isFirstStepAfterConnect);
        const int prevShown = tr.lastShownMinutes;
        tr = {};
        tr.isFirstStepAfterConnect = true;
        if (keepShown) tr.lastShownMinutes = prevShown;
        if (hadProgress) dirty_ = true;
    };

    // Charging or invalid reading -> reset open interval so charging never skews the discharge model.
    if (device.isCharging || device.percent < 0 || device.percent > 100) {
        resetTracker(false);
        return;
    }

    // Temporarily disconnected (e.g. headset turned off or BLE mouse asleep) or stale cached reading:
    // pause the timer without discarding clean accumulated active time on the same battery level.
    if (!device.isConnected || device.freshness == BatteryFreshness::Stale) {
        if (tr.stepStartPercent >= 0) {
            tr.paused = true;
            tr.lastPollSec = nowUnixSec;
            if ((tr.accumulatedSec - tr.savedAccumulatedSec) >= 60.0) {
                dirty_ = true;
            }
        }
        return;
    }

    // First observation ever (or after reset).
    if (tr.stepStartPercent < 0) {
        tr.stepStartPercent = device.percent;
        tr.lastPercent = device.percent;
        tr.lastPollSec = nowUnixSec;
        tr.lastSource = device.source;
        tr.lastAccuracy = device.accuracy;
        tr.isFirstStepAfterConnect = true;
        tr.paused = false;
        tr.accumulatedSec = 0.0;
        tr.activeSec = 0.0;
        tr.idleSec = 0.0;
        tr.savedAccumulatedSec = 0.0;
        dirty_ = true;
        return;
    }

    // Sensor source or precision switched (e.g. BluetoothLe Coarse <-> LogitechHidpp Exact):
    // re-anchor cleanly on the new reading without recording a false drop or discarding learned data.
    const bool sourceChanged =
        (tr.lastSource != BatterySource::Unknown && device.source != BatterySource::Unknown &&
         tr.lastSource != device.source);
    const bool accuracyChanged =
        (tr.lastAccuracy != BatteryAccuracy::Unknown && device.accuracy != BatteryAccuracy::Unknown &&
         tr.lastAccuracy != device.accuracy);
    if (sourceChanged || accuracyChanged) {
        resetTracker(true);
        tr.stepStartPercent = device.percent;
        tr.lastPercent = device.percent;
        tr.lastPollSec = nowUnixSec;
        tr.lastSource = device.source;
        tr.lastAccuracy = device.accuracy;
        tr.paused = false;
        dirty_ = true;
        return;
    }
    if (tr.lastSource == BatterySource::Unknown && device.source != BatterySource::Unknown) {
        tr.lastSource = device.source;
    }
    if (tr.lastAccuracy == BatteryAccuracy::Unknown && device.accuracy != BatteryAccuracy::Unknown) {
        tr.lastAccuracy = device.accuracy;
    }

    const int64_t dtPoll = (tr.lastPollSec > 0) ? (nowUnixSec - tr.lastPollSec) : 0;
    if (dtPoll < 0) {
        // System clock jumped backwards -> pause cleanly without throwing away accumulated progress.
        tr.paused = true;
        tr.lastPollSec = nowUnixSec;
        return;
    }

    // Sleep / hibernate / app restart / reconnect after disconnect.
    const int safeMaxGap = std::max(300, maxPollGapSec);
    if (tr.paused || dtPoll > safeMaxGap) {
        tr.paused = false;
        tr.lastPollSec = nowUnixSec;
        if (device.percent == tr.stepStartPercent) {
            // Same battery level after pause/sleep/restart: resume accumulating without adding the gap.
            tr.lastPercent = device.percent;
            return;
        }
        if (device.percent > tr.stepStartPercent) {
            // Device was charged while away -> full reset.
            resetTracker(false);
            tr.stepStartPercent = device.percent;
            tr.lastPercent = device.percent;
            tr.lastPollSec = nowUnixSec;
            tr.lastSource = device.source;
            tr.lastAccuracy = device.accuracy;
            dirty_ = true;
            return;
        }
        // Charge dropped during an unobserved gap -> do not record a noisy sample; re-anchor cleanly.
        resetTracker(true);
        tr.stepStartPercent = device.percent;
        tr.lastPercent = device.percent;
        tr.lastPollSec = nowUnixSec;
        tr.lastSource = device.source;
        tr.lastAccuracy = device.accuracy;
        dirty_ = true;
        return;
    }

    // Normal continuous poll slice: accumulate connected non-charging duration.
    tr.accumulatedSec += static_cast<double>(dtPoll);
    if (IsDeviceActive(device.category, activity)) {
        tr.activeSec += static_cast<double>(dtPoll);
    } else {
        tr.idleSec += static_cast<double>(dtPoll);
    }

    // Persist progress periodically (~every 15 min) so long-lived BLE devices never lose progress on reboot.
    if ((tr.accumulatedSec - tr.savedAccumulatedSec) >= 900.0) {
        dirty_ = true;
    }

    // Upward jump without charging: ignore single +1% sensor jitter (e.g. 79 -> 80 -> 79);
    // reset only on >=2% rise or climb above stepStartPercent + 1.
    if (device.percent > tr.lastPercent) {
        const bool realIncrease =
            (device.percent - tr.lastPercent >= 2) ||
            (device.percent > tr.stepStartPercent + 1);
        if (!realIncrease) {
            tr.lastPollSec = nowUnixSec;
            return;
        }
        resetTracker(false);
        tr.stepStartPercent = device.percent;
        tr.lastPercent = device.percent;
        tr.lastPollSec = nowUnixSec;
        tr.lastSource = device.source;
        tr.lastAccuracy = device.accuracy;
        dirty_ = true;
        return;
    }

    tr.lastPollSec = nowUnixSec;
    tr.lastPercent = device.percent;

    // Step drop detected!
    if (device.percent < tr.stepStartPercent) {
        const int dropPct = tr.stepStartPercent - device.percent;
        const int elapsedSec = static_cast<int>(std::lround(tr.accumulatedSec));
        const double totalTracked = tr.activeSec + tr.idleSec;
        const float activeRatio = (totalTracked > 1.0)
            ? static_cast<float>(std::clamp(tr.activeSec / totalTracked, 0.0, 1.0))
            : (IsDeviceActive(device.category, activity) ? 1.0f : 0.0f);

        if (!tr.isFirstStepAfterConnect) {
            auto& model = models_[key];
            model.deviceKey = key;
            model.category = device.category;
            RecordCleanTransition(model, dropPct, elapsedSec, activeRatio, nowUnixSec);
        }

        // Advance anchor to the new step boundary; subsequent drops are clean full steps.
        tr.stepStartPercent = device.percent;
        tr.isFirstStepAfterConnect = false;
        tr.paused = false;
        tr.accumulatedSec = 0.0;
        tr.activeSec = 0.0;
        tr.idleSec = 0.0;
        tr.savedAccumulatedSec = 0.0;
        dirty_ = true;
    }
}

void BatteryForecastModel::RecordCleanTransition(
    BatteryDeviceModel& model,
    int dropPercent,
    int durationSec,
    float activeRatio,
    int64_t nowUnixSec) {
    if (dropPercent < 1 || dropPercent > 25 || durationSec < 60) return;

    const double hours = static_cast<double>(durationSec) / 3600.0;
    const double ratePctPerHour = static_cast<double>(dropPercent) / hours;
    if (!std::isfinite(ratePctPerHour) || ratePctPerHour < kMinRatePctPerHour || ratePctPerHour > kMaxRatePctPerHour) {
        return;
    }

    // Outlier guard once the model has a baseline: ignore extreme >3.5x or <0.25x glitches.
    if (model.totalCleanTransitions >= BatteryDeviceModel::kMinSamplesForForecast && model.overallPctPerHour > 0.0) {
        if (ratePctPerHour > model.overallPctPerHour * 3.5 || ratePctPerHour < model.overallPctPerHour * 0.25) {
            return;
        }
    }

    model.samples.push_back({dropPercent, durationSec, activeRatio});
    while (model.samples.size() > BatteryDeviceModel::kMaxSamples) {
        model.samples.pop_front();
    }

    model.overallPctPerHour = UpdateEwma(model.overallPctPerHour, ratePctPerHour, model.totalCleanTransitions);
    if (activeRatio >= 0.65f) {
        model.activePctPerHour = UpdateEwma(model.activePctPerHour, ratePctPerHour, model.activeSampleCount);
        ++model.activeSampleCount;
    } else if (activeRatio <= 0.35f) {
        model.idlePctPerHour = UpdateEwma(model.idlePctPerHour, ratePctPerHour, model.idleSampleCount);
        ++model.idleSampleCount;
    } else {
        // Mixed interval gently nudges both estimators if already initialized.
        if (model.activePctPerHour > 0.0) {
            model.activePctPerHour = model.activePctPerHour * 0.92 + ratePctPerHour * 0.08;
        }
        if (model.idlePctPerHour > 0.0) {
            model.idlePctPerHour = model.idlePctPerHour * 0.92 + ratePctPerHour * 0.08;
        }
    }

    ++model.totalCleanTransitions;
    model.totalCleanDropPercent += dropPercent;
    model.lastUpdatedUnixSec = nowUnixSec;
    dirty_ = true;
    PruneOldDevices();
}

void BatteryForecastModel::PruneOldDevices() {
    while (models_.size() > kMaxDevices) {
        auto oldest = models_.begin();
        for (auto it = models_.begin(); it != models_.end(); ++it) {
            if (it->second.lastUpdatedUnixSec < oldest->second.lastUpdatedUnixSec) {
                oldest = it;
            }
        }
        models_.erase(oldest);
    }
}

BatteryForecastResult BatteryForecastModel::EstimateDevice(
    const BatteryDeviceView& device,
    const BatteryActivityContext& activity) const {
    BatteryForecastResult res;
    if (!device.isConnected || device.isCharging || device.percent <= 0 || device.percent > 100) {
        return res;
    }
    const std::string key = MakeDeviceKey(device);
    const auto it = models_.find(key);
    if (it == models_.end()) return res;

    const auto& model = it->second;
    const int samples = static_cast<int>(model.samples.size());
    res.sampleCount = std::max(samples, model.totalCleanTransitions);
    const bool hasEnoughSamples =
        (res.sampleCount >= BatteryDeviceModel::kMinSamplesForForecast) ||
        (res.sampleCount >= 1 && model.totalCleanDropPercent >= BatteryDeviceModel::kMinDropPercentForSingleStep);
    if (!hasEnoughSamples || model.overallPctPerHour <= 0.0) {
        return res;
    }

    double effectiveRate = model.overallPctPerHour;
    bool audioContext = false;
    if (device.category == DeviceCategory::Headset) {
        if (activity.audioActive && model.activePctPerHour > 0.0) {
            effectiveRate = model.activePctPerHour;
            audioContext = true;
        } else if (!activity.audioActive && model.idlePctPerHour > 0.0) {
            effectiveRate = model.idlePctPerHour * 0.65 + model.overallPctPerHour * 0.35;
        } else if (activity.audioActive) {
            audioContext = true;
        }
    } else {
        // For mouse/keyboard/controller, blend active & overall smoothly so the forecast stays calm.
        if (activity.userInputActive && model.activePctPerHour > 0.0) {
            effectiveRate = model.activePctPerHour * 0.55 + model.overallPctPerHour * 0.45;
        } else if (!activity.userInputActive && model.idlePctPerHour > 0.0) {
            effectiveRate = model.idlePctPerHour * 0.35 + model.overallPctPerHour * 0.65;
        }
    }

    if (effectiveRate < kMinRatePctPerHour) effectiveRate = kMinRatePctPerHour;

    // Conservative Li-ion dropoff below 20%.
    const double pct = static_cast<double>(device.percent);
    const double effectivePct = (pct > kLowKneeThreshold)
        ? ((pct - kLowKneeThreshold) + kLowKneeThreshold * kLowKneeFactor)
        : (pct * kLowKneeFactor);

    const double hours = effectivePct / effectiveRate;
    const int rawMinutes = std::clamp(static_cast<int>(std::lround(hours * 60.0)), 5, 365 * 24 * 60);

    res.available = true;
    res.estimatedMinutes = rawMinutes;
    res.text = FormatForecastMinutes(rawMinutes, device.category, audioContext);
    return res;
}

void BatteryForecastModel::AnnotateSnapshot(
    BatterySnapshot& snapshot,
    const BatteryActivityContext& activity,
    bool enabled) {
    for (auto& device : snapshot.devices) {
        device.forecastText.clear();
        device.forecastStatusText.clear();
        device.forecastSamples = 0;
        if (!enabled) continue;
        auto est = EstimateDevice(device, activity);
        device.forecastSamples = est.sampleCount;
        const std::string key = MakeDeviceKey(device);
        if (!est.available) {
            if (device.isConnected && !device.isCharging && device.percent > 0 && device.percent <= 100) {
                if (est.sampleCount > 0) {
                    device.forecastStatusText =
                        L"обучение (" + std::to_wstring(est.sampleCount) + L"/" +
                        std::to_wstring(BatteryDeviceModel::kMinSamplesForForecast) + L" перех.)";
                } else if (const auto lit = live_.find(key); lit != live_.end() && lit->second.stepStartPercent >= 0) {
                    const int trackedMin = static_cast<int>(lit->second.accumulatedSec / 60.0);
                    if (!lit->second.isFirstStepAfterConnect) {
                        device.forecastStatusText = trackedMin >= 5
                            ? (L"обучение · собрано " + FormatTrackedDuration(trackedMin))
                            : L"обучение · ждём след. шаг разряда";
                    } else {
                        device.forecastStatusText = trackedMin >= 5
                            ? (L"сбор данных (" + FormatTrackedDuration(trackedMin) + L"), ждём разряд")
                            : L"сбор данных · ждём первый разряд";
                    }
                } else {
                    device.forecastStatusText = L"сбор данных · ждём первый разряд";
                }
            }
            continue;
        }

        // Smooth out sudden visual jumps in displayed forecast unless the change is modest.
        auto& tr = live_[key];
        int displayMinutes = est.estimatedMinutes;
        if (tr.lastShownMinutes > 0) {
            const int minAllowed = std::max(5, static_cast<int>(std::lround(tr.lastShownMinutes * 0.80)));
            const int maxAllowed = std::max(minAllowed + 15, static_cast<int>(std::lround(tr.lastShownMinutes * 1.20)));
            displayMinutes = std::clamp(displayMinutes, minAllowed, maxAllowed);
        }
        tr.lastShownMinutes = displayMinutes;
        const bool audioCtx = (device.category == DeviceCategory::Headset && activity.audioActive);
        device.forecastText = FormatForecastMinutes(displayMinutes, device.category, audioCtx);
    }
}

void BatteryForecastModel::ResetDevice(const std::wstring& deviceKey) {
    const std::string utf8 = WideToUtf8(deviceKey);
    // Match by direct key or suffix (id / containerId).
    for (auto it = models_.begin(); it != models_.end(); ) {
        if (it->first == utf8 || it->first == ("id:" + utf8) || it->first == ("cid:" + utf8)) {
            live_.erase(it->first);
            it = models_.erase(it);
            dirty_ = true;
        } else {
            ++it;
        }
    }
}

void BatteryForecastModel::ClearAll() {
    if (!models_.empty()) dirty_ = true;
    models_.clear();
    live_.clear();
}

std::string BatteryForecastModel::SerializeJson() const {
    std::ostringstream oss;
    oss << "{\n  \"version\": 2,\n  \"devices\": [\n";
    bool firstDev = true;
    for (const auto& [key, m] : models_) {
        if (!firstDev) oss << ",\n";
        firstDev = false;
        oss << "    {\n"
            << "      \"key\": \"" << EscapeJsonString(m.deviceKey) << "\",\n"
            << "      \"category\": " << static_cast<int>(m.category) << ",\n"
            << "      \"overallRate\": " << m.overallPctPerHour << ",\n"
            << "      \"activeRate\": " << m.activePctPerHour << ",\n"
            << "      \"idleRate\": " << m.idlePctPerHour << ",\n"
            << "      \"activeCount\": " << m.activeSampleCount << ",\n"
            << "      \"idleCount\": " << m.idleSampleCount << ",\n"
            << "      \"totalTransitions\": " << m.totalCleanTransitions << ",\n"
            << "      \"totalDrop\": " << m.totalCleanDropPercent << ",\n"
            << "      \"updatedAt\": " << m.lastUpdatedUnixSec << ",\n"
            << "      \"samples\": [";
        for (size_t i = 0; i < m.samples.size(); ++i) {
            if (i) oss << ", ";
            const auto& s = m.samples[i];
            oss << "[" << s.dropPercent << "," << s.durationSec << "," << static_cast<int>(std::lround(s.activeRatio * 100.0f)) << "]";
        }
        oss << "]\n    }";
    }
    if (!firstDev) oss << "\n";
    oss << "  ],\n  \"trackers\": [\n";
    bool firstTr = true;
    for (const auto& [key, tr] : live_) {
        if (tr.stepStartPercent < 0) continue;
        if (!firstTr) oss << ",\n";
        firstTr = false;
        oss << "    {\"key\":\"" << EscapeJsonString(key)
            << "\",\"pct\":" << tr.stepStartPercent
            << ",\"sec\":" << static_cast<int64_t>(std::llround(tr.accumulatedSec))
            << ",\"act\":" << static_cast<int64_t>(std::llround(tr.activeSec))
            << ",\"idl\":" << static_cast<int64_t>(std::llround(tr.idleSec))
            << ",\"sync\":" << (tr.isFirstStepAfterConnect ? "false" : "true")
            << ",\"src\":" << static_cast<int>(tr.lastSource)
            << ",\"acc\":" << static_cast<int>(tr.lastAccuracy)
            << ",\"at\":" << tr.lastPollSec << "}";
    }
    if (!firstTr) oss << "\n";
    oss << "  ]\n}\n";
    return oss.str();
}

bool BatteryForecastModel::ParseJson(const std::string& jsonUtf8) {
    JsonValue root;
    const auto json = jsonUtf8.starts_with("\xef\xbb\xbf") ? jsonUtf8.substr(3) : jsonUtf8;
    if (!tamado::ParseJson(json, root) || !root.IsObject()) return false;
    const JsonValue* devs = root.Get("devices");
    if (!devs || !devs->IsArray()) return false;

    std::map<std::string, BatteryDeviceModel> loaded;
    for (const auto& entry : devs->ArrayItems()) {
        if (!entry.IsObject()) continue;
        const JsonValue* k = entry.Get("key");
        if (!k || !k->IsString() || k->AsString().empty()) continue;

        BatteryDeviceModel m;
        m.deviceKey = k->AsString();
        if (const auto* v = entry.Get("category")) {
            const int c = static_cast<int>(v->AsDouble(4));
            if (c >= 0 && c <= 4) m.category = static_cast<DeviceCategory>(c);
        }
        if (const auto* v = entry.Get("overallRate")) m.overallPctPerHour = std::max(0.0, v->AsDouble(0.0));
        if (const auto* v = entry.Get("activeRate")) m.activePctPerHour = std::max(0.0, v->AsDouble(0.0));
        if (const auto* v = entry.Get("idleRate")) m.idlePctPerHour = std::max(0.0, v->AsDouble(0.0));
        if (const auto* v = entry.Get("activeCount")) m.activeSampleCount = std::max(0, static_cast<int>(v->AsDouble(0)));
        if (const auto* v = entry.Get("idleCount")) m.idleSampleCount = std::max(0, static_cast<int>(v->AsDouble(0)));
        if (const auto* v = entry.Get("totalTransitions")) m.totalCleanTransitions = std::max(0, static_cast<int>(v->AsDouble(0)));
        if (const auto* v = entry.Get("totalDrop")) m.totalCleanDropPercent = std::max(0, static_cast<int>(v->AsDouble(0)));
        if (const auto* v = entry.Get("updatedAt")) m.lastUpdatedUnixSec = static_cast<int64_t>(v->AsDouble(0));

        int sampleDropSum = 0;
        if (const auto* arr = entry.Get("samples"); arr && arr->IsArray()) {
            for (const auto& s : arr->ArrayItems()) {
                if (!s.IsArray() || s.ArrayItems().size() < 3) continue;
                BatteryTransitionSample sample;
                sample.dropPercent = static_cast<int>(s.ArrayItems()[0].AsDouble(0));
                sample.durationSec = static_cast<int>(s.ArrayItems()[1].AsDouble(0));
                sample.activeRatio = std::clamp(static_cast<float>(s.ArrayItems()[2].AsDouble(0)) / 100.0f, 0.0f, 1.0f);
                if (sample.dropPercent > 0 && sample.durationSec > 0) {
                    sampleDropSum += sample.dropPercent;
                    m.samples.push_back(sample);
                    if (m.samples.size() > BatteryDeviceModel::kMaxSamples) {
                        m.samples.pop_front();
                    }
                }
            }
        }
        if (m.totalCleanDropPercent <= 0 && sampleDropSum > 0) {
            m.totalCleanDropPercent = sampleDropSum;
        }
        loaded.emplace(m.deviceKey, std::move(m));
    }

    std::map<std::string, LiveTracker> loadedTrackers;
    if (const JsonValue* trs = root.Get("trackers"); trs && trs->IsArray()) {
        for (const auto& entry : trs->ArrayItems()) {
            if (!entry.IsObject()) continue;
            const JsonValue* k = entry.Get("key");
            if (!k || !k->IsString() || k->AsString().empty()) continue;
            LiveTracker tr;
            if (const auto* v = entry.Get("pct")) tr.stepStartPercent = static_cast<int>(v->AsDouble(-1));
            if (tr.stepStartPercent < 0 || tr.stepStartPercent > 100) continue;
            tr.lastPercent = tr.stepStartPercent;
            if (const auto* v = entry.Get("sec")) tr.accumulatedSec = std::max(0.0, v->AsDouble(0.0));
            if (const auto* v = entry.Get("act")) tr.activeSec = std::max(0.0, v->AsDouble(0.0));
            if (const auto* v = entry.Get("idl")) tr.idleSec = std::max(0.0, v->AsDouble(0.0));
            if (const auto* v = entry.Get("sync")) tr.isFirstStepAfterConnect = !v->AsBool(false);
            if (const auto* v = entry.Get("src")) {
                const int s = static_cast<int>(v->AsDouble(static_cast<int>(BatterySource::Unknown)));
                if (s >= 0 && s <= static_cast<int>(BatterySource::Unknown)) tr.lastSource = static_cast<BatterySource>(s);
            }
            if (const auto* v = entry.Get("acc")) {
                const int a = static_cast<int>(v->AsDouble(static_cast<int>(BatteryAccuracy::Unknown)));
                if (a >= 0 && a <= static_cast<int>(BatteryAccuracy::Unknown)) tr.lastAccuracy = static_cast<BatteryAccuracy>(a);
            }
            if (const auto* v = entry.Get("at")) tr.lastPollSec = static_cast<int64_t>(v->AsDouble(0));
            tr.savedAccumulatedSec = tr.accumulatedSec;
            // After restart, treat tracker as paused until the next live observation arrives.
            tr.paused = true;
            loadedTrackers.emplace(k->AsString(), tr);
        }
    }

    models_ = std::move(loaded);
    live_ = std::move(loadedTrackers);
    PruneOldDevices();
    dirty_ = false;
    return true;
}

bool BatteryForecastModel::LoadFromFile(const std::wstring& path) {
    if (path.empty()) return false;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return ParseJson(oss.str());
}

bool BatteryForecastModel::SaveToFile(const std::wstring& path) {
    if (path.empty()) return false;
    const std::wstring temp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream ofs(temp, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    const std::string data = SerializeJson();
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.close();
    if (ofs && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        for (auto& [key, tr] : live_) {
            tr.savedAccumulatedSec = tr.accumulatedSec;
        }
        dirty_ = false;
        return true;
    }
    DeleteFileW(temp.c_str());
    return false;
}

bool BatteryForecastModel::SaveIfDirty(const std::wstring& path) {
    if (!dirty_) return true;
    return SaveToFile(path);
}

void BatteryForecastModel::MarkDirtyIfTracked() {
    for (const auto& [key, tr] : live_) {
        if (tr.stepStartPercent >= 0 &&
            ((tr.accumulatedSec - tr.savedAccumulatedSec) >= 60.0 || !tr.isFirstStepAfterConnect)) {
            dirty_ = true;
            return;
        }
    }
}

} // namespace tamado
