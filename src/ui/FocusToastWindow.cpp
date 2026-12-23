#include "ui/FocusToastWindow.h"

#include <algorithm>
#include <string>

#include "app/I18n.h"

namespace tamado {

ToastContent BuildFocusToastContent(
    FocusPhase completedPhase,
    int completedMinutes,
    int lastWorkMinutes,
    FocusToastCallbacks callbacks,
    int autoDismissMs) {
    const bool isBreak = (completedPhase == FocusPhase::Break);
    const int mins = std::max(1, completedMinutes);
    const int workMins = std::clamp(lastWorkMinutes, 5, 180);

    ToastContent content;
    content.icon = isBreak ? icons::IconId::Check : icons::IconId::Timer;
    content.iconFilled = true;
    content.badgeTone = isBreak ? ToastBadgeTone::Good : ToastBadgeTone::Accent;
    content.windowTitle = L"Tamado Focus";
    content.autoDismissMs = autoDismissMs;
    content.title = isBreak
        ? Tr("toast.focus.break_done")
        : TrFmt("toast.focus.work_done", {{"duration", FormatDurationMinutes(mins)}});
    content.subtitle = isBreak
        ? Tr("toast.focus.break_sub")
        : Tr("toast.focus.work_sub");
    content.onClose = callbacks.onDismiss;

    if (!isBreak) {
        auto onBreak = callbacks.onStartBreak;
        auto onExtend = callbacks.onExtendWork;
        auto onDismiss = callbacks.onDismiss;
        content.actions.push_back({
            Tr("toast.focus.btn_break_5m"), true, 0.45f,
            [onBreak]() { if (onBreak) onBreak(5); }
        });
        content.actions.push_back({
            Tr("toast.focus.btn_plus_5m"), false, 0.24f,
            [onExtend]() { if (onExtend) onExtend(5); }
        });
        content.actions.push_back({
            Tr("common.done"), false, 0.31f,
            [onDismiss]() { if (onDismiss) onDismiss(); }
        });
    } else {
        auto onWork = callbacks.onStartWork;
        auto onDismiss = callbacks.onDismiss;
        content.actions.push_back({
            TrFmt("toast.focus.btn_focus_min", {{"minutes", std::to_wstring(workMins)}}), true, 0.60f,
            [onWork, workMins]() { if (onWork) onWork(workMins); }
        });
        content.actions.push_back({
            Tr("common.done"), false, 0.40f,
            [onDismiss]() { if (onDismiss) onDismiss(); }
        });
    }
    return content;
}

ToastContent BuildUpdateToastContent(
    const std::wstring& versionText,
    std::function<void()> onOpen,
    std::function<void()> onLater,
    int autoDismissMs) {
    std::wstring cleanVer = versionText;
    if (!cleanVer.empty() && (cleanVer.front() == L'v' || cleanVer.front() == L'V')) {
        cleanVer.erase(cleanVer.begin());
    }

    ToastContent content;
    content.icon = icons::IconId::Download;
    content.iconFilled = true;
    content.badgeTone = ToastBadgeTone::Accent;
    content.windowTitle = L"Tamado Update";
    content.autoDismissMs = autoDismissMs;
    content.title = TrFmt("toast.update.title", {{"version", cleanVer}});
    content.subtitle = Tr("toast.update.subtitle");
    content.onClose = onLater;

    content.actions.push_back({
        Tr("common.open"), true, 0.56f,
        std::move(onOpen)
    });
    content.actions.push_back({
        Tr("common.later"), false, 0.44f,
        std::move(onLater)
    });
    return content;
}

ToastContent BuildCrashToastContent(
    std::function<void()> onOpenLog,
    std::function<void()> onDismiss,
    int autoDismissMs) {
    ToastContent content;
    content.icon = icons::IconId::Info;
    content.iconFilled = true;
    content.badgeTone = ToastBadgeTone::Warn;
    content.windowTitle = L"Tamado Crash Notice";
    content.autoDismissMs = autoDismissMs;
    content.title = Tr("toast.crash.title");
    content.subtitle = Tr("toast.crash.subtitle");
    content.onClose = onDismiss;

    content.actions.push_back({
        Tr("toast.crash.open_log"), true, 0.62f,
        std::move(onOpenLog)
    });
    content.actions.push_back({
        Tr("common.hide"), false, 0.38f,
        std::move(onDismiss)
    });
    return content;
}

ToastContent BuildBatteryLowToastContent(
    const std::wstring& deviceName,
    int percent,
    bool critical,
    const std::wstring& forecastText,
    std::function<void()> onOpenPanel,
    std::function<void()> onDismiss,
    int autoDismissMs) {
    const int clampedPct = std::clamp(percent, 0, 100);
    ToastContent content;
    content.icon = icons::IconId::BatteryLow;
    content.iconFilled = true;
    content.badgeTone = critical ? ToastBadgeTone::Crit : ToastBadgeTone::Warn;
    content.windowTitle = L"Tamado Battery";
    content.autoDismissMs = autoDismissMs;
    content.title = Tr(critical ? "toast.battery.crit_title" : "toast.battery.low_title");
    if (!forecastText.empty()) {
        content.subtitle = TrFmt("toast.battery.low_sub_forecast", {
            {"name", deviceName},
            {"percent", std::to_wstring(clampedPct)},
            {"forecast", forecastText}
        });
    } else {
        content.subtitle = TrFmt("toast.battery.low_sub", {
            {"name", deviceName},
            {"percent", std::to_wstring(clampedPct)}
        });
    }
    content.onClose = onDismiss;

    content.actions.push_back({
        Tr("toast.open_panel"), true, 0.62f,
        std::move(onOpenPanel)
    });
    content.actions.push_back({
        Tr("common.hide"), false, 0.38f,
        std::move(onDismiss)
    });
    return content;
}

ToastContent BuildBatteryFullToastContent(
    const std::wstring& deviceName,
    std::function<void()> onOpenPanel,
    std::function<void()> onDismiss,
    int autoDismissMs) {
    ToastContent content;
    content.icon = icons::IconId::BatteryFull;
    content.iconFilled = true;
    content.badgeTone = ToastBadgeTone::Good;
    content.windowTitle = L"Tamado Battery";
    content.autoDismissMs = autoDismissMs;
    content.title = Tr("toast.battery.full_title");
    content.subtitle = TrFmt("toast.battery.full_sub", {{"name", deviceName}});
    content.onClose = onDismiss;

    content.actions.push_back({
        Tr("toast.open_panel"), true, 0.62f,
        std::move(onOpenPanel)
    });
    content.actions.push_back({
        Tr("common.hide"), false, 0.38f,
        std::move(onDismiss)
    });
    return content;
}

ToastContent BuildAiQuotaToastContent(
    bool recovered,
    const std::wstring& providerName,
    const std::wstring& windowLabel,
    int remainingPercent,
    const std::wstring& resetCountdown,
    std::function<void()> onOpenPanel,
    std::function<void()> onDismiss,
    int autoDismissMs) {
    const int clampedPct = std::clamp(remainingPercent, 0, 100);
    ToastContent content;
    content.icon = recovered ? icons::IconId::Check : icons::IconId::AppSparkle;
    content.iconFilled = true;
    content.badgeTone = recovered
        ? ToastBadgeTone::Good
        : (clampedPct == 0 ? ToastBadgeTone::Crit : ToastBadgeTone::Warn);
    content.windowTitle = L"Tamado AI Limits";
    content.autoDismissMs = autoDismissMs;
    if (recovered) {
        content.title = Tr("toast.ai.recovered_title");
    } else {
        content.title = Tr(clampedPct == 0 ? "toast.ai.exhausted_title" : "toast.ai.low_title");
    }

    const bool hasWin = !windowLabel.empty();
    const bool hasReset = !recovered && !resetCountdown.empty();
    if (hasWin && hasReset) {
        content.subtitle = TrFmt("toast.ai.sub_win_reset", {
            {"provider", providerName},
            {"window", windowLabel},
            {"percent", std::to_wstring(clampedPct)},
            {"reset", resetCountdown}
        });
    } else if (hasWin) {
        content.subtitle = TrFmt("toast.ai.sub_win", {
            {"provider", providerName},
            {"window", windowLabel},
            {"percent", std::to_wstring(clampedPct)}
        });
    } else if (hasReset) {
        content.subtitle = TrFmt("toast.ai.sub_reset", {
            {"provider", providerName},
            {"percent", std::to_wstring(clampedPct)},
            {"reset", resetCountdown}
        });
    } else {
        content.subtitle = TrFmt("toast.ai.sub", {
            {"provider", providerName},
            {"percent", std::to_wstring(clampedPct)}
        });
    }
    content.onClose = onDismiss;

    content.actions.push_back({
        Tr("toast.open_panel"), true, 0.62f,
        std::move(onOpenPanel)
    });
    content.actions.push_back({
        Tr("common.hide"), false, 0.38f,
        std::move(onDismiss)
    });
    return content;
}

bool FocusToastWindow::Show(
    HINSTANCE hInstance,
    ThemeStyle themeStyle,
    const AppearanceSettings& appearance,
    CapsuleIconPack iconPack,
    bool dark,
    bool highContrast,
    COLORREF accent,
    FocusPhase completedPhase,
    int completedMinutes,
    int lastWorkMinutes,
    const RectI& anchorRect,
    const RectI& monitorRect,
    int dpi,
    FocusToastCallbacks callbacks,
    int autoDismissMs) {
    return toast_.Show(
        hInstance,
        themeStyle,
        appearance,
        iconPack,
        dark,
        highContrast,
        accent,
        BuildFocusToastContent(completedPhase, completedMinutes, lastWorkMinutes, std::move(callbacks), autoDismissMs),
        anchorRect,
        monitorRect,
        dpi);
}

} // namespace tamado
