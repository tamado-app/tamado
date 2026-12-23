#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "app/ConfigStore.h"
#include "app/HotkeyManager.h"

namespace {

using namespace tamado;

int failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

void TestParsingAndFormatting() {
    HotkeyBinding b{};
    HotkeyValidationError err = HotkeyValidationError::None;

    // Empty string is valid and represents unbound.
    Expect(ParseHotkeyString("", b, &err) && b.IsEmpty() && err == HotkeyValidationError::Empty,
           "Empty string parses as unbound");
    Expect(ParseHotkeyString("   ", b, &err) && b.IsEmpty() && err == HotkeyValidationError::Empty,
           "Whitespace-only string parses as unbound");

    // Standard combos and case/whitespace insensitivity.
    Expect(ParseHotkeyString("ctrl + alt + m", b, &err) &&
               err == HotkeyValidationError::None &&
               b.modifiers == (MOD_CONTROL | MOD_ALT) && b.vk == 'M',
           "Parse Ctrl + Alt + M case-insensitively");
    Expect(FormatHotkeyCanonical(b) == "Ctrl+Alt+M", "Canonical format is Ctrl+Alt+M");
    Expect(FormatHotkeyDisplay(b) == L"Ctrl + Alt + M",
           "Display format is layout-independent Latin Ctrl + Alt + M");

    // Modifier order is always normalized: Ctrl + Alt + Shift + Win + Key.
    Expect(ParseHotkeyString("Win+Shift+Alt+Control+f12", b, &err) &&
               FormatHotkeyCanonical(b) == "Ctrl+Alt+Shift+Win+F12" &&
               FormatHotkeyDisplay(b) == L"Ctrl + Alt + Shift + Win + F12",
           "Modifier order normalizes cleanly");

    // Special keys, OEM keys, numpad keys including Num+.
    Expect(ParseHotkeyString("Ctrl+Alt+Space", b, &err) && b.vk == VK_SPACE &&
               FormatHotkeyCanonical(b) == "Ctrl+Alt+Space",
           "Ctrl+Alt+Space parses and formats");
    Expect(ParseHotkeyString("Ctrl+Shift+PageUp", b, &err) && b.vk == VK_PRIOR &&
               FormatHotkeyCanonical(b) == "Ctrl+Shift+PgUp",
           "PageUp alias normalizes to PgUp");
    Expect(ParseHotkeyString("Ctrl+Alt+`", b, &err) && b.vk == VK_OEM_3 &&
               FormatHotkeyCanonical(b) == "Ctrl+Alt+`" &&
               FormatHotkeyDisplay(b) == L"Ctrl + Alt + `",
           "Backtick OEM key is layout-independent");
    Expect(ParseHotkeyString("Ctrl+Alt+Num+", b, &err) && b.vk == VK_ADD &&
               FormatHotkeyCanonical(b) == "Ctrl+Alt+Num+",
           "Numpad plus key parses cleanly");
    Expect(ParseHotkeyString("Shift+F5", b, &err) && b.modifiers == MOD_SHIFT && b.vk == VK_F5,
           "Shift + function key is allowed");

    // Modifiers preview while holding keys.
    Expect(FormatHotkeyModifiersPreview(0).empty(), "Empty modifiers preview when nothing held");
    Expect(FormatHotkeyModifiersPreview(MOD_CONTROL | MOD_ALT) == L"Ctrl + Alt + \u2026",
           "Held modifiers preview formats cleanly");
}

void TestValidationAndForbiddenCombos() {
    HotkeyBinding b{};
    HotkeyValidationError err = HotkeyValidationError::None;

    // Single keys without modifiers must be rejected.
    Expect(!ParseHotkeyString("M", b, &err) && err == HotkeyValidationError::MissingModifier,
           "Single letter without modifier rejected");
    Expect(!ParseHotkeyString("F1", b, &err) && err == HotkeyValidationError::MissingModifier,
           "Single function key without modifier rejected");
    Expect(!ParseHotkeyString("Space", b, &err) && err == HotkeyValidationError::MissingModifier,
           "Single Space without modifier rejected");

    // Modifiers only must be rejected.
    Expect(!ParseHotkeyString("Ctrl", b, &err) && err == HotkeyValidationError::ModifierOnly,
           "Modifier only (Ctrl) rejected");
    Expect(!ParseHotkeyString("Ctrl+Alt", b, &err) && err == HotkeyValidationError::ModifierOnly,
           "Modifiers only (Ctrl+Alt) rejected");
    Expect(ValidateHotkeyBinding({MOD_CONTROL, VK_CONTROL}) == HotkeyValidationError::ModifierOnly,
           "VK_CONTROL as main key rejected");
    Expect(IsModifierVirtualKey(VK_LWIN) && IsModifierVirtualKey(VK_RMENU) && !IsModifierVirtualKey('M'),
           "IsModifierVirtualKey classifies modifier keys accurately");

    // Shift-only typing keys must be rejected.
    Expect(!ParseHotkeyString("Shift+A", b, &err) && err == HotkeyValidationError::ShiftOnlyTyping,
           "Shift+A rejected so typing isn't broken");
    Expect(!ParseHotkeyString("Shift+1", b, &err) && err == HotkeyValidationError::ShiftOnlyTyping,
           "Shift+1 rejected");
    Expect(!ParseHotkeyString("Shift+Space", b, &err) && err == HotkeyValidationError::ShiftOnlyTyping,
           "Shift+Space rejected");

    // Reserved Windows system shortcuts must be rejected.
    const char* forbidden[] = {
        "Alt+Tab",
        "Alt+Shift+Tab",
        "Alt+F4",
        "Alt+Esc",
        "Alt+Space",
        "Ctrl+Alt+Del",
        "Ctrl+Shift+Esc",
        "Ctrl+Esc",
        "Win+L",
        "Win+D",
        "Win+E",
        "Win+R",
        "Win+Tab",
        "Win+Shift+S",
        "Win+Shift+R",
        "Ctrl+Alt+PrintScreen"
    };
    for (const char* combo : forbidden) {
        Expect(!ParseHotkeyString(combo, b, &err) && err == HotkeyValidationError::ForbiddenSystem,
               (std::string("Forbidden system combo rejected: ") + combo).c_str());
    }

    // Malformed strings must fail.
    Expect(!ParseHotkeyString("Ctrl+Ctrl+M", b, &err), "Duplicate modifier rejected");
    Expect(!ParseHotkeyString("Ctrl+A+B", b, &err), "Two main keys rejected");
    Expect(!ParseHotkeyString("Ctrl+", b, &err), "Trailing plus rejected");
    Expect(!ParseHotkeyString("Ctrl+NotAKey", b, &err), "Unknown key token rejected");
}

void TestHotkeyManagerLifecycleAndConflicts() {
    struct RegRecord {
        UINT mods = 0;
        UINT vk = 0;
    };
    std::map<int, RegRecord> activeRegs;
    uint32_t occupiedVk = 'A'; // Simulate another app holding Ctrl+Alt+A
    uint32_t occupiedMods = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;

    HotkeyManager mgr(
        [&](HWND, int id, UINT mods, UINT vk) -> bool {
            if (mods == occupiedMods && vk == occupiedVk) return false;
            activeRegs[id] = {mods, vk};
            return true;
        },
        [&](HWND, int id) -> bool {
            return activeRegs.erase(id) > 0;
        });

    const HWND fakeHwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x1234));

    // Default HotkeySettings: all unbound, zero RegisterHotKey calls.
    HotkeySettings emptyCfg{};
    auto st = mgr.Apply(fakeHwnd, emptyCfg);
    Expect(activeRegs.empty(), "Default empty hotkeys register nothing");
    for (auto s : st) Expect(s == HotkeyRegStatus::Unbound, "All default actions are Unbound");

    // Assign 4 actions: 2 ok, 1 external conflict, 1 duplicate within Tamado.
    HotkeySettings cfg{};
    cfg.togglePopup = "Ctrl+Alt+T";
    cfg.toggleMic = "Ctrl+Alt+M";
    cfg.cycleAudioOutput = "Ctrl+Alt+A"; // occupied by external app
    cfg.toggleFocus = "Ctrl+Alt+M";      // duplicate of toggleMic
    st = mgr.Apply(fakeHwnd, cfg);

    Expect(st[static_cast<size_t>(HotkeyAction::TogglePopup)] == HotkeyRegStatus::Registered,
           "TogglePopup registered");
    Expect(st[static_cast<size_t>(HotkeyAction::ToggleMic)] == HotkeyRegStatus::Registered,
           "ToggleMic registered");
    Expect(st[static_cast<size_t>(HotkeyAction::CycleAudioOutput)] == HotkeyRegStatus::ConflictOther,
           "External conflict reported as ConflictOther");
    Expect(st[static_cast<size_t>(HotkeyAction::ToggleFocus)] == HotkeyRegStatus::ConflictApp,
           "In-app duplicate reported as ConflictApp");
    Expect(activeRegs.size() == 2, "Only the two valid non-conflicting bindings are registered");
    Expect((activeRegs[kHotkeyIdBase + 0].mods & MOD_NOREPEAT) != 0,
           "MOD_NOREPEAT flag is always set on registration");

    // Suspend temporarily unregisters everything; Resume brings them back.
    mgr.Suspend();
    Expect(mgr.IsSuspended() && activeRegs.empty(), "Suspend unregisters all Tamado hotkeys");
    st = mgr.Resume();
    Expect(!mgr.IsSuspended() && activeRegs.size() == 2 &&
               st[static_cast<size_t>(HotkeyAction::TogglePopup)] == HotkeyRegStatus::Registered &&
               st[static_cast<size_t>(HotkeyAction::CycleAudioOutput)] == HotkeyRegStatus::ConflictOther,
           "Resume re-registers stored bindings and preserves conflict status");

    // WM_HOTKEY wParam mapping.
    HotkeyAction mapped = HotkeyAction::TogglePopup;
    Expect(HotkeyManager::ActionFromHotkeyId(kHotkeyIdBase + 0, mapped) && mapped == HotkeyAction::TogglePopup,
           "Hotkey ID 0 maps to TogglePopup");
    Expect(HotkeyManager::ActionFromHotkeyId(kHotkeyIdBase + 1, mapped) && mapped == HotkeyAction::ToggleMic,
           "Hotkey ID 1 maps to ToggleMic");
    Expect(HotkeyManager::ActionFromHotkeyId(kHotkeyIdBase + 2, mapped) && mapped == HotkeyAction::CycleAudioOutput,
           "Hotkey ID 2 maps to CycleAudioOutput");
    Expect(HotkeyManager::ActionFromHotkeyId(kHotkeyIdBase + 3, mapped) && mapped == HotkeyAction::ToggleFocus,
           "Hotkey ID 3 maps to ToggleFocus");
    Expect(!HotkeyManager::ActionFromHotkeyId(kHotkeyIdBase - 1, mapped) &&
               !HotkeyManager::ActionFromHotkeyId(kHotkeyIdBase + 4, mapped),
           "Out-of-range hotkey IDs are rejected");

    mgr.UnregisterAll();
    Expect(activeRegs.empty(), "UnregisterAll clears all registrations");
}

void TestAudioOutputCycling() {
    Expect(PickNextAudioOutputId({}, L"a").empty(), "Empty output list returns empty");
    Expect(PickNextAudioOutputId({L"a"}, L"a").empty(), "Single output device returns empty");

    const std::vector<std::wstring> devices = {L"spk", L"hp", L"hdmi"};
    Expect(PickNextAudioOutputId(devices, L"spk") == L"hp", "Cycles spk -> hp");
    Expect(PickNextAudioOutputId(devices, L"hp") == L"hdmi", "Cycles hp -> hdmi");
    Expect(PickNextAudioOutputId(devices, L"hdmi") == L"spk", "Wraps hdmi -> spk");
    Expect(PickNextAudioOutputId(devices, L"unknown") == L"spk", "Unknown current selects first");
    Expect(PickNextAudioOutputId({L"spk", L"spk", L"hp"}, L"spk") == L"hp", "Deduplicates identical IDs");
}

void TestConfigPersistence() {
    UserConfig orig;
    orig.hotkeys.togglePopup = "Ctrl+Alt+T";
    orig.hotkeys.toggleMic = "Ctrl+Alt+M";
    orig.hotkeys.cycleAudioOutput = "Ctrl+Shift+F9";
    orig.hotkeys.toggleFocus = "Alt+Shift+F";

    const std::string json = SerializeConfigJson(orig);
    UserConfig restored;
    Expect(ParseConfigJson(json, restored) && restored.hotkeys == orig.hotkeys,
           "Hotkey settings round-trip cleanly through config.json");

    // Export / Import preserves hotkeys.
    UserConfig imported;
    Expect(ImportConfigJson(ExportConfigJson(orig), imported, true) && imported.hotkeys == orig.hotkeys,
           "Hotkey settings round-trip through Export/Import backup");

    // Dirty/hand-edited JSON: normalizes valid strings and drops forbidden/invalid ones.
    const std::string dirty = R"({
        "hotkeys": {
            "togglePopup": "  control + alt + t ",
            "toggleMic": "Win+L",
            "cycleAudioOutput": "M",
            "toggleFocus": "shift+f8"
        }
    })";
    UserConfig cleaned;
    Expect(ParseConfigJson(dirty, cleaned) &&
               cleaned.hotkeys.togglePopup == "Ctrl+Alt+T" &&
               cleaned.hotkeys.toggleMic.empty() &&
               cleaned.hotkeys.cycleAudioOutput.empty() &&
               cleaned.hotkeys.toggleFocus == "Shift+F8",
           "Dirty JSON normalizes valid hotkeys and clears invalid/forbidden ones");
}

} // namespace

int main() {
    TestParsingAndFormatting();
    TestValidationAndForbiddenCombos();
    TestHotkeyManagerLifecycleAndConflicts();
    TestAudioOutputCycling();
    TestConfigPersistence();

    if (failures == 0) {
        std::cout << "HotkeyManagerTests: ALL PASSED\n";
        return 0;
    }
    std::cerr << "HotkeyManagerTests: " << failures << " FAILED\n";
    return 1;
}
