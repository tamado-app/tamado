#pragma once

#include <cstdint>
#include <functional>
#include <vector>
#include <windows.h>

#include "app/AppConfig.h"
#include "audio/FocusTimer.h"
#include "taskbar/TaskbarLayout.h"
#include "ui/ToastWindow.h"

namespace tamado {

struct FocusToastCallbacks {
    std::function<void(int breakMinutes)> onStartBreak;
    std::function<void(int addMinutes)> onExtendWork;
    std::function<void(int workMinutes)> onStartWork;
    std::function<void()> onDismiss;
};

// Builds ToastContent for Focus/Break completion with the exact layout and actions
// used by the unified ToastWindow.
ToastContent BuildFocusToastContent(
    FocusPhase completedPhase,
    int completedMinutes,
    int lastWorkMinutes,
    FocusToastCallbacks callbacks = {},
    int autoDismissMs = 25000);

// Builds ToastContent for the one-shot "New Tamado version available" glass toast.
ToastContent BuildUpdateToastContent(
    const std::wstring& versionText,
    std::function<void()> onOpen,
    std::function<void()> onLater = {},
    int autoDismissMs = 15000);

// Builds ToastContent for the calm one-shot post-crash notification.
ToastContent BuildCrashToastContent(
    std::function<void()> onOpenLog,
    std::function<void()> onDismiss = {},
    int autoDismissMs = 15000);

// Builds ToastContent for a wireless device low / critical battery notification.
ToastContent BuildBatteryLowToastContent(
    const std::wstring& deviceName,
    int percent,
    bool critical,
    const std::wstring& forecastText,
    std::function<void()> onOpenPanel,
    std::function<void()> onDismiss = {},
    int autoDismissMs = 11000);

// Builds ToastContent for a wireless device reaching 100% charge.
ToastContent BuildBatteryFullToastContent(
    const std::wstring& deviceName,
    std::function<void()> onOpenPanel,
    std::function<void()> onDismiss = {},
    int autoDismissMs = 11000);

// Builds ToastContent for AI quota almost exhausted (<= 10%) or restored (>= 80%).
ToastContent BuildAiQuotaToastContent(
    bool recovered,
    const std::wstring& providerName,
    const std::wstring& windowLabel,
    int remainingPercent,
    const std::wstring& resetCountdown,
    std::function<void()> onOpenPanel,
    std::function<void()> onDismiss = {},
    int autoDismissMs = 11000);

// Compatibility facade over ToastWindow for Focus completion notifications.
class FocusToastWindow {
public:
    FocusToastWindow() = default;
    ~FocusToastWindow() = default;

    FocusToastWindow(const FocusToastWindow&) = delete;
    FocusToastWindow& operator=(const FocusToastWindow&) = delete;

    bool Show(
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
        FocusToastCallbacks callbacks = {},
        int autoDismissMs = 25000);

    void Destroy() { toast_.Destroy(); }
    bool IsVisible() const { return toast_.IsVisible(); }
    HWND Hwnd() const { return toast_.Hwnd(); }

    bool CaptureCanvas(std::vector<uint8_t>& pixels, int& width, int& height) {
        return toast_.CaptureCanvas(pixels, width, height);
    }

private:
    ToastWindow toast_;
};

} // namespace tamado
