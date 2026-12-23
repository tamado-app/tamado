#include "ui/FocusToastWindow.h"

#include <algorithm>
#include <string>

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
        ? L"Перерыв завершён"
        : (L"Фокус завершён · " + FormatDurationMinutes(mins));
    content.subtitle = isBreak
        ? L"Можно вернуться к задачам"
        : L"Отличная сессия — пора передохнуть";
    content.onClose = callbacks.onDismiss;

    if (!isBreak) {
        auto onBreak = callbacks.onStartBreak;
        auto onExtend = callbacks.onExtendWork;
        auto onDismiss = callbacks.onDismiss;
        content.actions.push_back({
            L"Перерыв 5м", true, 0.45f,
            [onBreak]() { if (onBreak) onBreak(5); }
        });
        content.actions.push_back({
            L"+5м", false, 0.24f,
            [onExtend]() { if (onExtend) onExtend(5); }
        });
        content.actions.push_back({
            L"Готово", false, 0.31f,
            [onDismiss]() { if (onDismiss) onDismiss(); }
        });
    } else {
        auto onWork = callbacks.onStartWork;
        auto onDismiss = callbacks.onDismiss;
        content.actions.push_back({
            L"Фокус " + std::to_wstring(workMins) + L"м", true, 0.60f,
            [onWork, workMins]() { if (onWork) onWork(workMins); }
        });
        content.actions.push_back({
            L"Готово", false, 0.40f,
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
    content.title = L"Доступна Tamado v" + cleanVer;
    content.subtitle = L"Новая версия готова к установке с проверкой SHA-256";
    content.onClose = onLater;

    content.actions.push_back({
        L"Открыть", true, 0.56f,
        std::move(onOpen)
    });
    content.actions.push_back({
        L"Позже", false, 0.44f,
        std::move(onLater)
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
