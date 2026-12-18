#include <iostream>
#include <string>

#include "app/ConfigStore.h"
#include "audio/FocusTimer.h"
#include "sensors/SensorFormat.h"

namespace {

using namespace tamado;

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

void TestSensorFormatting() {
    Expect(EvaluateUsageLevel(0) == MetricLevel::Normal, "0% should be Normal");
    Expect(EvaluateUsageLevel(69) == MetricLevel::Normal, "69% should be Normal");
    Expect(EvaluateUsageLevel(70) == MetricLevel::Warning, "70% should be Warning");
    Expect(EvaluateUsageLevel(87) == MetricLevel::Warning, "87% should be Warning");
    Expect(EvaluateUsageLevel(88) == MetricLevel::Critical, "88% should be Critical");
    Expect(EvaluateUsageLevel(100) == MetricLevel::Critical, "100% should be Critical");

    Expect(FormatNetworkSpeed(0.0) == L"0 КБ/с", "0 B/s format");
    Expect(FormatNetworkSpeed(512.0) == L"0 КБ/с", "<1 KB/s format");
    Expect(FormatNetworkSpeed(420.0 * 1024.0) == L"420 КБ/с", "KB/s format");
    Expect(FormatNetworkSpeed(2.5 * 1024.0 * 1024.0) == L"2.5 МБ/с", "MB/s format");

    Expect(FormatRamSummary(14.24, 32.0) == L"14.2 / 32.0 ГБ", "RAM summary format");
    Expect(FormatTempC(-1) == L"н/д", "Missing temp format");
    Expect(FormatTempC(0) == L"н/д", "Zero temp format");
    Expect(FormatTempC(48) == L"48°C", "Valid temp format");

    Expect(ShortenDeviceName(L"Microphone Array (AMD Audio Device)") == L"Microphone Array", "Shorten mic name");
    Expect(ShortenDeviceName(L"Наушники (Realtek(R) Audio)") == L"Наушники", "Shorten headphones name");
    Expect(ShortenDeviceName(L"2 - Q24V4W1G5 (AMD High Definition)") == L"Q24V4W1G5", "Shorten numbered monitor");
    Expect(ShortenDeviceName(L"Динамики") == L"Динамики", "Keep short device");
}

void TestConfigRoundTrip() {
    UserConfig orig;
    orig.placement = PlacementMode::RightWithLeftFallback;
    orig.themeStyle = ThemeStyle::LiquidGlassLite;
    orig.customButtons = {
        {L"Звук Windows", L"ms-settings:sound"},
        {L"Диспетчер", L"taskmgr.exe"}
    };

    const std::string json = SerializeConfigJson(orig);
    UserConfig loaded;
    Expect(ParseConfigJson(json, loaded), "Valid config JSON should parse");
    Expect(loaded.placement == PlacementMode::RightWithLeftFallback, "Placement round-trip");
    Expect(loaded.themeStyle == ThemeStyle::LiquidGlassLite, "ThemeStyle round-trip");
    Expect(loaded.customButtons.size() == 2, "Custom buttons count round-trip");
    Expect(loaded.customButtons[0].label == L"Звук Windows", "Button 0 label");
    Expect(loaded.customButtons[1].target == L"taskmgr.exe", "Button 1 target");

    UserConfig fallback;
    Expect(!ParseConfigJson("not a json", fallback), "Corrupted JSON should return false");
    Expect(fallback.themeStyle == ThemeStyle::LiquidGlassLite, "Fallback defaults preserve the selected glass direction");
}

void TestFocusTimerLogic() {
    Expect(FormatTimerRemaining(1455, true) == L"24:15", "FormatTimerRemaining shows MM:SS under 1 hour");
    Expect(FormatTimerRemaining(65, true) == L"01:05", "FormatTimerRemaining zero-pads minutes and seconds");
    Expect(FormatTimerRemaining(3599, true) == L"59:59", "FormatTimerRemaining shows 59:59 right under 1 hour");
    Expect(FormatTimerRemaining(3600, true) == L"1ч", "FormatTimerRemaining switches to hours at 1 hour");
    Expect(FormatTimerRemaining(4800, true) == L"1ч 20м", "FormatTimerRemaining formats hours + minutes >= 1 hour");
    Expect(FormatDurationMinutes(25) == L"25 мин", "FormatDurationMinutes minutes");
    Expect(FormatDurationMinutes(180) == L"3 ч", "FormatDurationMinutes whole hours");
    Expect(FormatDurationMinutes(90) == L"1ч 30м", "FormatDurationMinutes hours + minutes");

    FocusTimer timer;
    FocusPhase donePhase = FocusPhase::Idle;
    int doneMins = 0;
    timer.StartWork(25, 1000);
    auto snap = timer.Snapshot(1000);
    Expect(snap.phase == FocusPhase::Work && !snap.paused && snap.remainingSeconds == 1500, "StartWork initializes 25m");
    Expect(!timer.Tick(1600, donePhase, doneMins), "Tick before expiry does not complete");
    snap = timer.Snapshot(1600);
    Expect(snap.remainingSeconds == 900 && snap.Progress() > 0.59f && snap.Progress() < 0.61f, "Mid-session remaining and progress");

    timer.Pause(1600);
    Expect(!timer.Tick(5000, donePhase, doneMins), "Paused timer never expires");
    Expect(timer.Snapshot(5000).remainingSeconds == 900, "Paused timer freezes remaining seconds");
    timer.AddMinutes(5, 5000);
    Expect(timer.Snapshot(5000).remainingSeconds == 1200 && timer.Snapshot(5000).totalSeconds == 1800, "AddMinutes while paused");
    timer.Resume(5000);
    Expect(!timer.Tick(6199, donePhase, doneMins), "Not completed 1s before end");
    Expect(timer.Tick(6200, donePhase, doneMins), "Completes at exact expiry");
    Expect(donePhase == FocusPhase::Work && doneMins == 30, "Completion reports Work phase and total minutes");
    Expect(!timer.IsActive() && timer.Snapshot(6200).completedWorkSessions == 1, "Completed work session counted");

    timer.StartBreak(5, 6200);
    Expect(timer.Tick(6500, donePhase, doneMins) && donePhase == FocusPhase::Break && doneMins == 5, "Break session completes cleanly");
}

} // namespace

int main() {
    TestSensorFormatting();
    TestConfigRoundTrip();
    TestFocusTimerLogic();

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All Stage2CoreTests passed.\n";
    return 0;
}
