#pragma once

#include <cstdint>
#include <windows.h>
#include "app/AppConfig.h"

namespace tamado {

enum class PowerModePreset {
    Quiet = 0,
    Balanced = 1,
    Performance = 2
};

struct LaptopPowerInfo {
    bool hasBattery = false;
    int batteryPercent = -1;
    bool isCharging = false;
    PowerModePreset powerMode = PowerModePreset::Balanced;
    int brightnessPercent = -1; // 0..100 on laptops with internal panel, -1 if unavailable
    bool operator==(const LaptopPowerInfo&) const = default;
};

bool IsSystemDarkMode();
bool ResolveDarkMode(ThemeMode mode);
COLORREF RgbHexToColorRef(uint32_t rgbHex);
uint32_t ColorRefToRgbHex(COLORREF color);
COLORREF ResolveAccent(AccentPreset preset, bool dark, uint32_t customAccentRgb = 0x529CFFu);
bool IsAccentLight(COLORREF color);
// Remote Desktop session (SM_REMOTESESSION): Tamado draws flat, without blur and animations.
bool IsRemoteSession();
bool SystemAllowsAnimations();
bool IsTransparencyEnabled();
bool IsHighContrastEnabled();
COLORREF GetSystemAccentColor(bool darkMode);

// Query laptop battery, power mode, and internal display brightness (no admin privileges required).
LaptopPowerInfo QueryLaptopPowerInfo(bool includeBrightness = false);
bool SetWindowsPowerMode(PowerModePreset mode);
int QueryLaptopBrightness();
bool SetLaptopBrightness(int percent);

bool ApplyPopupWindowStyle(
    HWND hwnd,
    bool darkMode,
    bool transparencyEnabled,
    bool highContrast,
    BackdropType type = BackdropType::Acrylic,
    ThemeStyle style = ThemeStyle::LiquidGlassLite,
    int tintPercent = -1,
    bool customBackdropSurface = false);

// Custom-tint DWM acrylic blur for the capsule without Windows 11's grey dark-mode luminosity lift.
bool ApplyCapsuleGlassBackdrop(
    HWND hwnd,
    bool enabled,
    bool darkMode,
    int tintPercent);

} // namespace tamado
