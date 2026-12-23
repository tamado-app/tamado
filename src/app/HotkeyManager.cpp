#include "app/HotkeyManager.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <utility>

namespace tamado {

namespace {

constexpr uint32_t kAllModsMask = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN;

std::string TrimAscii(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string ToUpperAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool IsTypingKeyForShiftOnly(uint32_t vk) {
    if (vk >= 'A' && vk <= 'Z') return true;
    if (vk >= '0' && vk <= '9') return true;
    switch (vk) {
    case VK_SPACE:
    case VK_RETURN:
    case VK_BACK:
    case VK_TAB:
    case VK_INSERT:
    case VK_DELETE:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_UP:
    case VK_DOWN:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_OEM_1:
    case VK_OEM_PLUS:
    case VK_OEM_COMMA:
    case VK_OEM_MINUS:
    case VK_OEM_PERIOD:
    case VK_OEM_2:
    case VK_OEM_3:
    case VK_OEM_4:
    case VK_OEM_5:
    case VK_OEM_6:
    case VK_OEM_7:
        return true;
    default:
        return false;
    }
}

bool IsForbiddenSystemCombo(uint32_t mods, uint32_t vk) {
    const bool ctrl = (mods & MOD_CONTROL) != 0;
    const bool alt = (mods & MOD_ALT) != 0;
    const bool shift = (mods & MOD_SHIFT) != 0;
    const bool win = (mods & MOD_WIN) != 0;

    // Escape is always reserved for cancelling recording/dialogs, PrintScreen conflicts with OS capture.
    if (vk == VK_ESCAPE || vk == VK_SNAPSHOT) return true;

    // Alt+Tab, Alt+Shift+Tab, Alt+F4, Alt+Esc, Alt+Space
    if (alt && !ctrl && !win) {
        if (vk == VK_TAB || vk == VK_F4 || vk == VK_ESCAPE || vk == VK_SPACE) return true;
    }

    // Ctrl+Alt+Del
    if (ctrl && alt && !win && vk == VK_DELETE) return true;

    // Ctrl+Shift+Esc (Task Manager), Ctrl+Esc (Start Menu)
    if (ctrl && !alt && !win && vk == VK_ESCAPE) return true;

    // Core Windows shell shortcuts (Win+L, Win+D, Win+E, Win+R, Win+Tab, Win+I, Win+X, Win+G, Win+P, Win+V, Win+M)
    if (win && !ctrl && !alt && !shift) {
        switch (vk) {
        case 'L':
        case 'D':
        case 'E':
        case 'R':
        case 'I':
        case 'X':
        case 'G':
        case 'P':
        case 'V':
        case 'M':
        case VK_TAB:
            return true;
        default:
            break;
        }
    }

    // Win+Shift+S / Win+Shift+R (Snipping Tool screenshot & screen record)
    if (win && shift && !ctrl && !alt && (vk == 'S' || vk == 'R')) return true;

    return false;
}

bool ParseKeyToken(const std::string& rawToken, uint32_t& outVk) {
    outVk = 0;
    const std::string t = ToUpperAscii(TrimAscii(rawToken));
    if (t.empty()) return false;

    if (t.size() == 1) {
        const char ch = t[0];
        if (ch >= 'A' && ch <= 'Z') { outVk = static_cast<uint32_t>(ch); return true; }
        if (ch >= '0' && ch <= '9') { outVk = static_cast<uint32_t>(ch); return true; }
        switch (ch) {
        case '`': case '~': outVk = VK_OEM_3; return true;
        case '-': outVk = VK_OEM_MINUS; return true;
        case '=': outVk = VK_OEM_PLUS; return true;
        case '[': outVk = VK_OEM_4; return true;
        case ']': outVk = VK_OEM_6; return true;
        case '\\': outVk = VK_OEM_5; return true;
        case ';': outVk = VK_OEM_1; return true;
        case '\'': outVk = VK_OEM_7; return true;
        case ',': outVk = VK_OEM_COMMA; return true;
        case '.': outVk = VK_OEM_PERIOD; return true;
        case '/': outVk = VK_OEM_2; return true;
        default: return false;
        }
    }

    // F1..F24
    if (t[0] == 'F' && t.size() >= 2 && t.size() <= 3) {
        bool allDigits = true;
        for (size_t i = 1; i < t.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(t[i]))) { allDigits = false; break; }
        }
        if (allDigits) {
            const int n = std::stoi(t.substr(1));
            if (n >= 1 && n <= 24) {
                outVk = static_cast<uint32_t>(VK_F1 + (n - 1));
                return true;
            }
        }
    }

    // Numpad
    if (t.starts_with("NUM") && t.size() == 4) {
        const char ch = t[3];
        if (ch >= '0' && ch <= '9') { outVk = static_cast<uint32_t>(VK_NUMPAD0 + (ch - '0')); return true; }
        if (ch == '+') { outVk = VK_ADD; return true; }
        if (ch == '-') { outVk = VK_SUBTRACT; return true; }
        if (ch == '*') { outVk = VK_MULTIPLY; return true; }
        if (ch == '/') { outVk = VK_DIVIDE; return true; }
        if (ch == '.') { outVk = VK_DECIMAL; return true; }
    }

    if (t == "SPACE") { outVk = VK_SPACE; return true; }
    if (t == "TAB") { outVk = VK_TAB; return true; }
    if (t == "ENTER" || t == "RETURN") { outVk = VK_RETURN; return true; }
    if (t == "BACKSPACE" || t == "BACK") { outVk = VK_BACK; return true; }
    if (t == "ESC" || t == "ESCAPE") { outVk = VK_ESCAPE; return true; }
    if (t == "INS" || t == "INSERT") { outVk = VK_INSERT; return true; }
    if (t == "DEL" || t == "DELETE") { outVk = VK_DELETE; return true; }
    if (t == "HOME") { outVk = VK_HOME; return true; }
    if (t == "END") { outVk = VK_END; return true; }
    if (t == "PGUP" || t == "PAGEUP") { outVk = VK_PRIOR; return true; }
    if (t == "PGDN" || t == "PAGEDOWN") { outVk = VK_NEXT; return true; }
    if (t == "UP") { outVk = VK_UP; return true; }
    if (t == "DOWN") { outVk = VK_DOWN; return true; }
    if (t == "LEFT") { outVk = VK_LEFT; return true; }
    if (t == "RIGHT") { outVk = VK_RIGHT; return true; }
    if (t == "PAUSE") { outVk = VK_PAUSE; return true; }
    if (t == "BACKTICK" || t == "TILDE" || t == "GRAVE") { outVk = VK_OEM_3; return true; }
    if (t == "PLUS" || t == "EQUALS") { outVk = VK_OEM_PLUS; return true; }
    if (t == "MINUS") { outVk = VK_OEM_MINUS; return true; }
    if (t == "PRINTSCREEN" || t == "PRTSC") { outVk = VK_SNAPSHOT; return true; }

    return false;
}

bool DefaultRegisterHotKey(HWND hwnd, int id, UINT modifiers, UINT vk) {
    return ::RegisterHotKey(hwnd, id, modifiers, vk) != FALSE;
}

bool DefaultUnregisterHotKey(HWND hwnd, int id) {
    return ::UnregisterHotKey(hwnd, id) != FALSE;
}

} // namespace

bool IsModifierVirtualKey(uint32_t vk) {
    switch (vk) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
        return true;
    default:
        return false;
    }
}

bool IsSupportedHotkeyVk(uint32_t vk) {
    if (vk >= 'A' && vk <= 'Z') return true;
    if (vk >= '0' && vk <= '9') return true;
    if (vk >= VK_F1 && vk <= VK_F24) return true;
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return true;
    switch (vk) {
    case VK_MULTIPLY:
    case VK_ADD:
    case VK_SUBTRACT:
    case VK_DECIMAL:
    case VK_DIVIDE:
    case VK_SPACE:
    case VK_INSERT:
    case VK_DELETE:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_UP:
    case VK_DOWN:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_PAUSE:
    case VK_OEM_1:
    case VK_OEM_PLUS:
    case VK_OEM_COMMA:
    case VK_OEM_MINUS:
    case VK_OEM_PERIOD:
    case VK_OEM_2:
    case VK_OEM_3:
    case VK_OEM_4:
    case VK_OEM_5:
    case VK_OEM_6:
    case VK_OEM_7:
        return true;
    default:
        return false;
    }
}

HotkeyValidationError ValidateHotkeyBinding(const HotkeyBinding& binding) {
    const uint32_t mods = binding.modifiers & kAllModsMask;
    if (binding.vk == 0 && mods == 0) {
        return HotkeyValidationError::Empty;
    }
    if (binding.vk == 0 || IsModifierVirtualKey(binding.vk)) {
        return HotkeyValidationError::ModifierOnly;
    }
    if (IsForbiddenSystemCombo(mods, binding.vk)) {
        return HotkeyValidationError::ForbiddenSystem;
    }
    if (!IsSupportedHotkeyVk(binding.vk)) {
        return HotkeyValidationError::UnsupportedKey;
    }
    if (mods == 0) {
        return HotkeyValidationError::MissingModifier;
    }
    if (mods == MOD_SHIFT && IsTypingKeyForShiftOnly(binding.vk)) {
        return HotkeyValidationError::ShiftOnlyTyping;
    }
    return HotkeyValidationError::None;
}

std::string HotkeyVkToCanonicalName(uint32_t vk) {
    if (vk >= 'A' && vk <= 'Z') {
        return std::string(1, static_cast<char>(vk));
    }
    if (vk >= '0' && vk <= '9') {
        return std::string(1, static_cast<char>(vk));
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return "F" + std::to_string(vk - VK_F1 + 1);
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return "Num" + std::to_string(vk - VK_NUMPAD0);
    }
    switch (vk) {
    case VK_MULTIPLY:   return "Num*";
    case VK_ADD:        return "Num+";
    case VK_SUBTRACT:   return "Num-";
    case VK_DECIMAL:    return "Num.";
    case VK_DIVIDE:     return "Num/";
    case VK_SPACE:      return "Space";
    case VK_INSERT:     return "Ins";
    case VK_DELETE:     return "Del";
    case VK_HOME:       return "Home";
    case VK_END:        return "End";
    case VK_PRIOR:      return "PgUp";
    case VK_NEXT:       return "PgDn";
    case VK_UP:         return "Up";
    case VK_DOWN:       return "Down";
    case VK_LEFT:       return "Left";
    case VK_RIGHT:      return "Right";
    case VK_PAUSE:      return "Pause";
    case VK_OEM_3:      return "`";
    case VK_OEM_MINUS:  return "-";
    case VK_OEM_PLUS:   return "=";
    case VK_OEM_4:      return "[";
    case VK_OEM_6:      return "]";
    case VK_OEM_5:      return "\\";
    case VK_OEM_1:      return ";";
    case VK_OEM_7:      return "'";
    case VK_OEM_COMMA:  return ",";
    case VK_OEM_PERIOD: return ".";
    case VK_OEM_2:      return "/";
    default:            return {};
    }
}

std::string FormatHotkeyCanonical(const HotkeyBinding& binding) {
    if (ValidateHotkeyBinding(binding) != HotkeyValidationError::None) {
        return {};
    }
    const std::string keyName = HotkeyVkToCanonicalName(binding.vk);
    if (keyName.empty()) return {};

    std::string out;
    if (binding.modifiers & MOD_CONTROL) out += "Ctrl+";
    if (binding.modifiers & MOD_ALT)     out += "Alt+";
    if (binding.modifiers & MOD_SHIFT)   out += "Shift+";
    if (binding.modifiers & MOD_WIN)     out += "Win+";
    out += keyName;
    return out;
}

std::wstring FormatHotkeyDisplay(const HotkeyBinding& binding) {
    if (ValidateHotkeyBinding(binding) != HotkeyValidationError::None) {
        return {};
    }
    const std::string keyName = HotkeyVkToCanonicalName(binding.vk);
    if (keyName.empty()) return {};

    std::wstring out;
    if (binding.modifiers & MOD_CONTROL) out += L"Ctrl + ";
    if (binding.modifiers & MOD_ALT)     out += L"Alt + ";
    if (binding.modifiers & MOD_SHIFT)   out += L"Shift + ";
    if (binding.modifiers & MOD_WIN)     out += L"Win + ";
    out.append(keyName.begin(), keyName.end());
    return out;
}

std::wstring FormatHotkeyDisplay(const std::string& canonicalOrRaw) {
    HotkeyBinding parsed{};
    if (!ParseHotkeyString(canonicalOrRaw, parsed) || parsed.IsEmpty()) {
        return {};
    }
    return FormatHotkeyDisplay(parsed);
}

std::wstring FormatHotkeyModifiersPreview(uint32_t modifiers) {
    std::wstring out;
    if (modifiers & MOD_CONTROL) out += L"Ctrl + ";
    if (modifiers & MOD_ALT)     out += L"Alt + ";
    if (modifiers & MOD_SHIFT)   out += L"Shift + ";
    if (modifiers & MOD_WIN)     out += L"Win + ";
    if (!out.empty()) {
        out += L"\u2026";
    }
    return out;
}

bool ParseHotkeyString(const std::string& text, HotkeyBinding& outBinding, HotkeyValidationError* outError) {
    outBinding = {};
    const std::string trimmed = TrimAscii(text);
    if (trimmed.empty()) {
        if (outError) *outError = HotkeyValidationError::Empty;
        return true;
    }

    // Split on '+' while keeping trailing "Num+" intact (e.g. "Ctrl+Alt+Num+").
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos < trimmed.size()) {
        const size_t plus = trimmed.find('+', pos);
        if (plus == std::string::npos) {
            parts.push_back(TrimAscii(trimmed.substr(pos)));
            break;
        }
        std::string token = TrimAscii(trimmed.substr(pos, plus - pos));
        // Special case: "Num+" at the very end of the string (token is "Num" and '+' is last char)
        if (ToUpperAscii(token) == "NUM" && plus + 1 == trimmed.size()) {
            parts.push_back("Num+");
            break;
        }
        parts.push_back(std::move(token));
        pos = plus + 1;
        if (pos == trimmed.size()) {
            // Trailing '+' with nothing after it
            if (outError) *outError = HotkeyValidationError::UnsupportedKey;
            return false;
        }
    }

    if (parts.empty()) {
        if (outError) *outError = HotkeyValidationError::Empty;
        return true;
    }

    uint32_t mods = 0;
    uint32_t vk = 0;
    for (const auto& part : parts) {
        if (part.empty()) {
            if (outError) *outError = HotkeyValidationError::UnsupportedKey;
            return false;
        }
        const std::string upper = ToUpperAscii(part);
        uint32_t modBit = 0;
        if (upper == "CTRL" || upper == "CONTROL") modBit = MOD_CONTROL;
        else if (upper == "ALT") modBit = MOD_ALT;
        else if (upper == "SHIFT") modBit = MOD_SHIFT;
        else if (upper == "WIN" || upper == "WINDOWS" || upper == "SUPER" || upper == "META") modBit = MOD_WIN;

        if (modBit != 0) {
            if ((mods & modBit) != 0) {
                // Duplicate modifier
                if (outError) *outError = HotkeyValidationError::UnsupportedKey;
                return false;
            }
            mods |= modBit;
        } else {
            if (vk != 0) {
                // More than one non-modifier key
                if (outError) *outError = HotkeyValidationError::UnsupportedKey;
                return false;
            }
            if (!ParseKeyToken(part, vk)) {
                if (outError) *outError = HotkeyValidationError::UnsupportedKey;
                return false;
            }
        }
    }

    const HotkeyBinding candidate{mods, vk};
    const HotkeyValidationError err = ValidateHotkeyBinding(candidate);
    if (outError) *outError = err;
    if (err != HotkeyValidationError::None) {
        return false;
    }
    outBinding = candidate;
    return true;
}

const std::string& GetHotkeySetting(const HotkeySettings& settings, HotkeyAction action) {
    static const std::string kEmpty;
    switch (action) {
    case HotkeyAction::TogglePopup:      return settings.togglePopup;
    case HotkeyAction::ToggleMic:        return settings.toggleMic;
    case HotkeyAction::CycleAudioOutput: return settings.cycleAudioOutput;
    case HotkeyAction::ToggleFocus:      return settings.toggleFocus;
    default:                             return kEmpty;
    }
}

void SetHotkeySetting(HotkeySettings& settings, HotkeyAction action, std::string canonical) {
    switch (action) {
    case HotkeyAction::TogglePopup:      settings.togglePopup = std::move(canonical); break;
    case HotkeyAction::ToggleMic:        settings.toggleMic = std::move(canonical); break;
    case HotkeyAction::CycleAudioOutput: settings.cycleAudioOutput = std::move(canonical); break;
    case HotkeyAction::ToggleFocus:      settings.toggleFocus = std::move(canonical); break;
    default: break;
    }
}

std::wstring PickNextAudioOutputId(const std::vector<std::wstring>& outputIds,
                                   const std::wstring& currentId) {
    std::vector<std::wstring> uniqueIds;
    uniqueIds.reserve(outputIds.size());
    for (const auto& id : outputIds) {
        if (id.empty()) continue;
        if (std::find(uniqueIds.begin(), uniqueIds.end(), id) == uniqueIds.end()) {
            uniqueIds.push_back(id);
        }
    }
    if (uniqueIds.size() < 2) return {};
    const auto it = std::find(uniqueIds.begin(), uniqueIds.end(), currentId);
    if (it == uniqueIds.end()) {
        return uniqueIds.front();
    }
    const size_t idx = static_cast<size_t>(std::distance(uniqueIds.begin(), it));
    return uniqueIds[(idx + 1) % uniqueIds.size()];
}

HotkeyManager::HotkeyManager()
    : registerFn_(DefaultRegisterHotKey),
      unregisterFn_(DefaultUnregisterHotKey) {}

HotkeyManager::HotkeyManager(RegisterFn regFn, UnregisterFn unregFn)
    : registerFn_(regFn ? std::move(regFn) : RegisterFn(DefaultRegisterHotKey)),
      unregisterFn_(unregFn ? std::move(unregFn) : UnregisterFn(DefaultUnregisterHotKey)) {}

HotkeyManager::~HotkeyManager() {
    UnregisterAll();
}

HotkeyStatusArray HotkeyManager::Apply(HWND hwnd, const HotkeySettings& settings) {
    UnregisterAll();
    hwnd_ = hwnd;
    bindings_ = {};
    hasInvalidInput_ = {};
    statuses_ = {};

    for (size_t i = 0; i < kHotkeyActionCount; ++i) {
        const auto action = static_cast<HotkeyAction>(i);
        const std::string& raw = GetHotkeySetting(settings, action);
        if (raw.empty()) {
            statuses_[i] = HotkeyRegStatus::Unbound;
            continue;
        }
        HotkeyBinding parsed{};
        if (!ParseHotkeyString(raw, parsed) || parsed.IsEmpty()) {
            hasInvalidInput_[i] = true;
            statuses_[i] = HotkeyRegStatus::Invalid;
            continue;
        }
        bindings_[i] = parsed;
    }

    RegisterCurrent();
    return statuses_;
}

void HotkeyManager::Suspend() {
    if (suspended_) return;
    suspended_ = true;
    if (hwnd_) {
        for (size_t i = 0; i < kHotkeyActionCount; ++i) {
            if (registered_[i]) {
                unregisterFn_(hwnd_, kHotkeyIdBase + static_cast<int>(i));
                registered_[i] = false;
            }
        }
    }
}

HotkeyStatusArray HotkeyManager::Resume() {
    if (!suspended_) return statuses_;
    suspended_ = false;
    RegisterCurrent();
    return statuses_;
}

void HotkeyManager::UnregisterAll() {
    if (hwnd_) {
        for (size_t i = 0; i < kHotkeyActionCount; ++i) {
            if (registered_[i]) {
                unregisterFn_(hwnd_, kHotkeyIdBase + static_cast<int>(i));
                registered_[i] = false;
            }
        }
    }
}

bool HotkeyManager::ActionFromHotkeyId(WPARAM wParam, HotkeyAction& outAction) {
    const int id = static_cast<int>(wParam);
    if (id < kHotkeyIdBase || id >= kHotkeyIdBase + static_cast<int>(kHotkeyActionCount)) {
        return false;
    }
    outAction = static_cast<HotkeyAction>(id - kHotkeyIdBase);
    return true;
}

void HotkeyManager::RegisterCurrent() {
    for (size_t i = 0; i < kHotkeyActionCount; ++i) {
        if (hasInvalidInput_[i]) {
            statuses_[i] = HotkeyRegStatus::Invalid;
            continue;
        }
        if (bindings_[i].IsEmpty()) {
            statuses_[i] = HotkeyRegStatus::Unbound;
            continue;
        }
        // Check duplicate against earlier actions
        bool dup = false;
        for (size_t j = 0; j < i; ++j) {
            if (!bindings_[j].IsEmpty() && bindings_[j] == bindings_[i]) {
                dup = true;
                break;
            }
        }
        if (dup) {
            statuses_[i] = HotkeyRegStatus::ConflictApp;
            continue;
        }
        if (suspended_ || !hwnd_) {
            statuses_[i] = HotkeyRegStatus::Registered;
            continue;
        }
        const int id = kHotkeyIdBase + static_cast<int>(i);
        const UINT mods = static_cast<UINT>(bindings_[i].modifiers | MOD_NOREPEAT);
        if (registerFn_(hwnd_, id, mods, static_cast<UINT>(bindings_[i].vk))) {
            registered_[i] = true;
            statuses_[i] = HotkeyRegStatus::Registered;
        } else {
            registered_[i] = false;
            statuses_[i] = HotkeyRegStatus::ConflictOther;
        }
    }
}

} // namespace tamado
