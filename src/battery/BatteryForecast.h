#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <string>

#include "battery/BatteryTypes.h"

namespace tamado {

struct BatteryActivityContext {
    bool audioActive = false;      // Media playback or active audio session (for headsets)
    bool userInputActive = false;  // Recent mouse/keyboard input (for HID/BLE peripherals)
};

struct BatteryTransitionSample {
    int dropPercent = 0;
    int durationSec = 0;
    float activeRatio = 0.0f; // 0..1 fraction of interval spent active
};

struct BatteryDeviceModel {
    static constexpr size_t kMaxSamples = 36;
    static constexpr int kMinSamplesForForecast = 3;
    static constexpr int kMinDropPercentForSingleStep = 5;

    std::string deviceKey;
    DeviceCategory category = DeviceCategory::Other;
    std::deque<BatteryTransitionSample> samples; // Fixed-size ring buffer (<= kMaxSamples)
    double overallPctPerHour = 0.0;
    double activePctPerHour = 0.0;
    double idlePctPerHour = 0.0;
    int activeSampleCount = 0;
    int idleSampleCount = 0;
    int totalCleanTransitions = 0;
    int totalCleanDropPercent = 0;
    int64_t lastUpdatedUnixSec = 0;
};

struct BatteryForecastResult {
    bool available = false;
    int estimatedMinutes = 0;
    int sampleCount = 0;
    std::wstring text; // e.g. L"~14 ч звука", L"~5 дн."
};

// Self-learning battery discharge estimator with bounded ring-buffer storage and EWMA adaptation.
class BatteryForecastModel {
public:
    static constexpr size_t kMaxDevices = 16;

    // Feed a new battery snapshot; returns true if a clean transition was recorded (dirty).
    bool ObserveSnapshot(
        const BatterySnapshot& snapshot,
        int64_t nowUnixSec,
        const BatteryActivityContext& activity,
        int maxPollGapSec = 900);

    // Annotate BatteryDeviceView::forecastText / forecastSamples in-place.
    void AnnotateSnapshot(
        BatterySnapshot& snapshot,
        const BatteryActivityContext& activity,
        bool enabled);

    BatteryForecastResult EstimateDevice(
        const BatteryDeviceView& device,
        const BatteryActivityContext& activity) const;

    void ResetDevice(const std::wstring& deviceKey);
    void ClearAll();

    std::string SerializeJson() const;
    bool ParseJson(const std::string& jsonUtf8);

    bool LoadFromFile(const std::wstring& path);
    bool SaveToFile(const std::wstring& path);
    bool SaveIfDirty(const std::wstring& path);
    void MarkDirtyIfTracked();
    bool IsDirty() const { return dirty_; }

    const std::map<std::string, BatteryDeviceModel>& Models() const { return models_; }

    static std::string MakeDeviceKey(const BatteryDeviceView& device);
    static std::wstring FormatForecastMinutes(int minutes, DeviceCategory category, bool audioContext);

private:
    struct LiveTracker {
        int stepStartPercent = -1;
        int lastPercent = -1;
        int64_t lastPollSec = 0;
        BatterySource lastSource = BatterySource::Unknown;
        BatteryAccuracy lastAccuracy = BatteryAccuracy::Unknown;
        bool isFirstStepAfterConnect = true;
        bool paused = false;
        double accumulatedSec = 0.0;
        double activeSec = 0.0;
        double idleSec = 0.0;
        double savedAccumulatedSec = 0.0;
        int lastShownMinutes = 0;
    };

    void ObserveDevice(
        const BatteryDeviceView& device,
        int64_t nowUnixSec,
        const BatteryActivityContext& activity,
        int maxPollGapSec);

    void RecordCleanTransition(
        BatteryDeviceModel& model,
        int dropPercent,
        int durationSec,
        float activeRatio,
        int64_t nowUnixSec);

    void PruneOldDevices();

    std::map<std::string, BatteryDeviceModel> models_;
    std::map<std::string, LiveTracker> live_;
    bool dirty_ = false;
};

} // namespace tamado
