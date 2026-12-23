#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

#include "app/AppConfig.h"

namespace tamado {

enum class HotkeyAction : int {
    TogglePopup = 0,
    ToggleMic = 1,
    CycleAudioOutput = 2,
    ToggleFocus = 3,
    Count = 4
};

constexpr size_t kHotkeyActionCount = static_cast<size_t>(HotkeyAction::Count);

// Application-defined Win32 RegisterHotKey IDs (must stay within 0x0000..0xBFFF).
constexpr int kHotkeyIdBase = 0x544D; // "TM"

struct HotkeyBinding {
    uint32_t modifiers = 0; // Bitmask of MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN
    uint32_t vk = 0;        // Win32 virtual key code (0 = unbound)

    bool IsEmpty() const { return vk == 0; }
    bool operator==(const HotkeyBinding&) const = default;
};

enum class HotkeyValidationError {
    None = 0,
    Empty,
    ModifierOnly,     // Only Ctrl / Alt / Shift / Win pressed
    MissingModifier,  // Single key without any modifier
    ShiftOnlyTyping,  // Shift + letter/digit/punctuation/space would break normal typing
    ForbiddenSystem,  // Reserved OS / critical shortcut (Alt+Tab, Win+L, Ctrl+Alt+Del, Alt+F4, ...)
    UnsupportedKey    // Key not representable as a stable layout-independent hotkey
};

enum class HotkeyRegStatus {
    Unbound = 0,
    Registered = 1,
    ConflictApp = 2,    // Same shortcut assigned to another Tamado action
    ConflictOther = 3,  // RegisterHotKey failed (occupied by another app or Windows)
    Invalid = 4
};

using HotkeyStatusArray = std::array<HotkeyRegStatus, kHotkeyActionCount>;

// True for pure modifier keys (Ctrl, Alt, Shift, Win — generic or left/right).
bool IsModifierVirtualKey(uint32_t vk);

// True if `vk` is supported as a main key for global hotkeys.
bool IsSupportedHotkeyVk(uint32_t vk);

// Checks whether a binding is safe and allowed as a global hotkey.
HotkeyValidationError ValidateHotkeyBinding(const HotkeyBinding& binding);

// Stable, layout-independent key name (always ASCII/Latin: "M", "F5", "Space", "PgUp", "`", etc.).
std::string HotkeyVkToCanonicalName(uint32_t vk);

// Compact canonical representation for config.json (e.g. "Ctrl+Alt+M"). Empty if invalid/unbound.
std::string FormatHotkeyCanonical(const HotkeyBinding& binding);

// Human-readable representation for UI, independent of active keyboard layout (e.g. "Ctrl + Alt + M").
std::wstring FormatHotkeyDisplay(const HotkeyBinding& binding);
std::wstring FormatHotkeyDisplay(const std::string& canonicalOrRaw);

// Formats currently held modifier keys during recording (e.g. "Ctrl + Alt + …"). Empty if none held.
std::wstring FormatHotkeyModifiersPreview(uint32_t modifiers);

// Parses a string like "Ctrl+Alt+M" or "Ctrl + Shift + F9".
// Returns true for an empty string (sets outBinding = {}) or a valid binding; returns false on error.
bool ParseHotkeyString(const std::string& text, HotkeyBinding& outBinding,
                       HotkeyValidationError* outError = nullptr);

// Helpers to access HotkeySettings fields by HotkeyAction index.
const std::string& GetHotkeySetting(const HotkeySettings& settings, HotkeyAction action);
void SetHotkeySetting(HotkeySettings& settings, HotkeyAction action, std::string canonical);

// Pure helper for cycling audio output devices (next active ID in wrap-around order).
// Returns empty string when fewer than 2 distinct devices exist.
std::wstring PickNextAudioOutputId(const std::vector<std::wstring>& outputIds,
                                   const std::wstring& currentId);

// Manages Win32 RegisterHotKey / UnregisterHotKey registrations with zero idle CPU and no hooks.
class HotkeyManager {
public:
    using RegisterFn = std::function<bool(HWND hwnd, int id, UINT modifiers, UINT vk)>;
    using UnregisterFn = std::function<bool(HWND hwnd, int id)>;

    HotkeyManager();
    HotkeyManager(RegisterFn regFn, UnregisterFn unregFn);
    ~HotkeyManager();

    HotkeyManager(const HotkeyManager&) = delete;
    HotkeyManager& operator=(const HotkeyManager&) = delete;

    // Applies settings and registers all valid, non-conflicting hotkeys on `hwnd`
    // (unless currently suspended for shortcut recording).
    HotkeyStatusArray Apply(HWND hwnd, const HotkeySettings& settings);

    // Temporarily unregisters all hotkeys (e.g. while the user is recording a new shortcut).
    void Suspend();
    // Re-registers the stored bindings after recording finishes or is cancelled.
    HotkeyStatusArray Resume();

    void UnregisterAll();

    bool IsSuspended() const { return suspended_; }
    const HotkeyStatusArray& Statuses() const { return statuses_; }
    const HotkeyBinding& Binding(HotkeyAction action) const {
        return bindings_[static_cast<size_t>(action)];
    }

    // Maps WM_HOTKEY wParam back to HotkeyAction.
    static bool ActionFromHotkeyId(WPARAM wParam, HotkeyAction& outAction);

private:
    void RegisterCurrent();

    RegisterFn registerFn_;
    UnregisterFn unregisterFn_;
    HWND hwnd_ = nullptr;
    bool suspended_ = false;
    std::array<HotkeyBinding, kHotkeyActionCount> bindings_{};
    std::array<bool, kHotkeyActionCount> hasInvalidInput_{};
    std::array<bool, kHotkeyActionCount> registered_{};
    HotkeyStatusArray statuses_{};
};

} // namespace tamado
