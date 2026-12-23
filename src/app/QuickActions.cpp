#include "app/QuickActions.h"

#include <algorithm>
#include <cwctype>
#include <windows.h>
#include <shellapi.h>

#include "ai/AiQuotaLogic.h"
#include "app/I18n.h"
#include "app/SystemPaths.h"

namespace tamado {
namespace {

bool FileExists(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring ReadEnv(const wchar_t* name) {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(name, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return {};
    return std::wstring(buf, len);
}

} // namespace

std::wstring FindHandyExecutable(const std::wstring& customPath) {
    if (!customPath.empty() && FileExists(customPath)) {
        return customPath;
    }

    const std::wstring localAppData = ReadEnv(L"LOCALAPPDATA");
    if (!localAppData.empty()) {
        const std::wstring p1 = localAppData + L"\\Handy\\handy.exe";
        if (FileExists(p1)) return p1;
        const std::wstring p2 = localAppData + L"\\Programs\\Handy\\handy.exe";
        if (FileExists(p2)) return p2;
    }

    const std::wstring progFiles = ReadEnv(L"ProgramFiles");
    if (!progFiles.empty()) {
        const std::wstring p3 = progFiles + L"\\Handy\\handy.exe";
        if (FileExists(p3)) return p3;
    }

    return FindOnPath(L"handy.exe");
}

bool IsCapsuleActionAvailable(const CapsuleActionSlot& slot) {
    switch (slot.kind) {
    case CapsuleActionKind::Handy: {
        const std::wstring exe = FindHandyExecutable(slot.command);
        return !exe.empty() && !IsBlockedAiExecutable(exe);
    }
    case CapsuleActionKind::CustomCommand:
        return !slot.command.empty() && !IsBlockedAiExecutable(slot.command);
    case CapsuleActionKind::None:
    default:
        return false;
    }
}

std::wstring CapsuleActionDisplayLabel(const CapsuleActionSlot& slot) {
    if (!slot.label.empty()) return slot.label;
    if (slot.kind == CapsuleActionKind::Handy) return Tr("quick.capsule_handy");
    if (slot.kind == CapsuleActionKind::CustomCommand && !slot.command.empty()) {
        const size_t slash = slot.command.find_last_of(L"\\/");
        return slash == std::wstring::npos ? slot.command : slot.command.substr(slash + 1);
    }
    return Tr("quick.capsule_default");
}

bool LaunchCapsuleAction(const CapsuleActionSlot& slot) {
    if (slot.kind == CapsuleActionKind::Handy) {
        const std::wstring exe = FindHandyExecutable(slot.command);
        if (exe.empty() || IsBlockedAiExecutable(exe)) return false;
        const std::wstring args = slot.arguments.empty() ? L"--toggle-transcription" : slot.arguments;
        const auto res = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", exe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL));
        return res > 32;
    }
    if (slot.kind == CapsuleActionKind::CustomCommand) {
        if (slot.command.empty() || IsBlockedAiExecutable(slot.command)) return false;
        const wchar_t* args = slot.arguments.empty() ? nullptr : slot.arguments.c_str();
        const auto res = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", slot.command.c_str(), args, nullptr, SW_SHOWNORMAL));
        return res > 32;
    }
    return false;
}

bool LaunchHandyInstaller() {
    if (!FindOnPath(L"winget.exe").empty()) {
        const wchar_t* cmdArgs =
            L"/k winget install --id cjpais.Handy -e --accept-source-agreements --accept-package-agreements";
        const auto res = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", SystemToolPath(L"cmd.exe").c_str(), cmdArgs, SystemDirectory().c_str(), SW_SHOWNORMAL));
        return res > 32;
    }
    const auto res = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", L"https://github.com/cjpais/Handy/releases/latest", nullptr, nullptr, SW_SHOWNORMAL));
    return res > 32;
}

std::wstring QuickActionDefaultLabel(QuickActionType type) {
    switch (type) {
    case QuickActionType::KeepDisplay:     return Tr("quick.keep_display");
    case QuickActionType::KeepAwake:       return Tr("quick.keep_awake");
    case QuickActionType::PowerMode:       return Tr("quick.power_mode");
    case QuickActionType::MicToggle:       return Tr("quick.mic_toggle");
    case QuickActionType::MuteToggle:      return Tr("quick.mute_toggle");
    case QuickActionType::WinSound:        return Tr("quick.win_sound");
    case QuickActionType::WinBluetooth:    return Tr("quick.win_bluetooth");
    case QuickActionType::WinDisplay:      return Tr("quick.win_display");
    case QuickActionType::WinNetwork:      return Tr("quick.win_network");
    case QuickActionType::WinPower:        return Tr("quick.win_power");
    case QuickActionType::WinCamera:       return Tr("quick.win_camera");
    case QuickActionType::TaskManager:     return Tr("quick.task_manager");
    case QuickActionType::Screenshot:      return Tr("quick.screenshot");
    case QuickActionType::ScreenRecord:    return Tr("quick.screen_record");
    case QuickActionType::BluetoothToggle: return Tr("quick.bluetooth_toggle");
    case QuickActionType::WifiToggle:      return Tr("quick.wifi_toggle");
    case QuickActionType::FocusTimer:      return Tr("quick.focus_timer");
    case QuickActionType::CustomApp:       return Tr("quick.custom_app");
    case QuickActionType::None:
    default:                               return Tr("quick.none");
    }
}

bool IsFactoryQuickActionLabel(QuickActionType type, const std::wstring& label) {
    if (label.empty()) return true;
    if (type == QuickActionType::CustomApp) return false;
    if (label == QuickActionDefaultLabel(type)) return true;

    // Known built-in labels from RU/EN configs so legacy configs switch language cleanly.
    static constexpr std::pair<QuickActionType, const wchar_t*> kKnownFactory[] = {
        {QuickActionType::KeepDisplay, L"Экран вкл"},
        {QuickActionType::KeepDisplay, L"Keep Display"},
        {QuickActionType::KeepAwake, L"Не спать"},
        {QuickActionType::KeepAwake, L"Keep Awake"},
        {QuickActionType::PowerMode, L"Режим питания"},
        {QuickActionType::PowerMode, L"Power Mode"},
        {QuickActionType::MicToggle, L"Микрофон вкл/выкл"},
        {QuickActionType::MicToggle, L"Toggle Mic"},
        {QuickActionType::MuteToggle, L"Звук вкл/выкл"},
        {QuickActionType::MuteToggle, L"Toggle Mute"},
        {QuickActionType::WinSound, L"Настройки звука"},
        {QuickActionType::WinSound, L"Звук Windows"},
        {QuickActionType::WinSound, L"Sound Settings"},
        {QuickActionType::WinBluetooth, L"Настройки Bluetooth"},
        {QuickActionType::WinBluetooth, L"Bluetooth Settings"},
        {QuickActionType::WinDisplay, L"Настройки экрана"},
        {QuickActionType::WinDisplay, L"Display Settings"},
        {QuickActionType::WinNetwork, L"Настройки сети"},
        {QuickActionType::WinNetwork, L"Network Settings"},
        {QuickActionType::WinPower, L"Настройки питания"},
        {QuickActionType::WinPower, L"Power Settings"},
        {QuickActionType::WinCamera, L"Настройки камеры"},
        {QuickActionType::WinCamera, L"Camera Settings"},
        {QuickActionType::TaskManager, L"Диспетчер задач"},
        {QuickActionType::TaskManager, L"Task Manager"},
        {QuickActionType::Screenshot, L"Скриншот"},
        {QuickActionType::Screenshot, L"Screenshot"},
        {QuickActionType::ScreenRecord, L"Запись экрана"},
        {QuickActionType::ScreenRecord, L"Screen Record"},
        {QuickActionType::BluetoothToggle, L"Bluetooth вкл/выкл"},
        {QuickActionType::BluetoothToggle, L"Toggle Bluetooth"},
        {QuickActionType::WifiToggle, L"Wi-Fi вкл/выкл"},
        {QuickActionType::WifiToggle, L"Toggle Wi-Fi"},
        {QuickActionType::FocusTimer, L"Фокус"},
        {QuickActionType::FocusTimer, L"Focus"},
        {QuickActionType::None, L"Не задано"},
        {QuickActionType::None, L"None"},
    };
    for (const auto& [knownType, knownLabel] : kKnownFactory) {
        if (knownType == type && label == knownLabel) return true;
    }
    return false;
}

std::wstring QuickSlotDisplayLabel(const PopupQuickSlot& slot) {
    if (!slot.label.empty()) return slot.label;
    if (slot.type == QuickActionType::CustomApp && !slot.target.empty()) {
        const size_t slash = slot.target.find_last_of(L"\\/");
        return slash == std::wstring::npos ? slot.target : slot.target.substr(slash + 1);
    }
    return QuickActionDefaultLabel(slot.type);
}

std::wstring QuickActionSystemTarget(QuickActionType type) {
    switch (type) {
    case QuickActionType::WinSound:     return L"ms-settings:sound";
    case QuickActionType::WinBluetooth: return L"ms-settings:bluetooth";
    case QuickActionType::WinDisplay:   return L"ms-settings:display";
    case QuickActionType::WinNetwork:   return L"ms-settings:network";
    case QuickActionType::WinPower:     return L"ms-settings:powersleep";
    case QuickActionType::WinCamera:    return L"ms-settings:privacy-webcam";
    case QuickActionType::TaskManager:  return L"taskmgr.exe";
    case QuickActionType::Screenshot:   return L"ms-screenclip:";
    case QuickActionType::ScreenRecord: return {};
    default:                            return {};
    }
}

QuickActionType QuickActionTypeFromLegacyTarget(const std::wstring& target) {
    std::wstring low = target;
    std::transform(low.begin(), low.end(), low.begin(), [](wchar_t ch) { return static_cast<wchar_t>(towlower(ch)); });
    if (low == L"ms-settings:sound") return QuickActionType::WinSound;
    if (low == L"ms-settings:bluetooth") return QuickActionType::WinBluetooth;
    if (low == L"ms-settings:display") return QuickActionType::WinDisplay;
    if (low == L"ms-settings:network" || low == L"ms-settings:network-status" || low == L"ms-settings:network-wifi")
        return QuickActionType::WinNetwork;
    if (low == L"ms-settings:powersleep") return QuickActionType::WinPower;
    if (low == L"ms-settings:privacy-webcam") return QuickActionType::WinCamera;
    if (low == L"taskmgr.exe" || low == L"taskmgr") return QuickActionType::TaskManager;
    if (low == L"ms-screenclip://capture/video") return QuickActionType::ScreenRecord;
    if (low == L"ms-screenclip:") return QuickActionType::Screenshot;
    if (!target.empty()) return QuickActionType::CustomApp;
    return QuickActionType::None;
}

std::vector<PopupQuickSlot> MigrateLegacyQuickButtons(const std::vector<QuickButtonConfig>& legacyButtons) {
    std::vector<PopupQuickSlot> slots;
    slots.reserve(5);
    slots.push_back({QuickActionType::KeepAwake, L"", L"", L"", "", false, true});
    for (const auto& btn : legacyButtons) {
        if (slots.size() >= 5) break;
        const QuickActionType t = QuickActionTypeFromLegacyTarget(btn.target);
        if (t == QuickActionType::None) continue;
        PopupQuickSlot s{};
        s.type = t;
        s.label = (t == QuickActionType::CustomApp || !IsFactoryQuickActionLabel(t, btn.label)) ? btn.label : L"";
        if (t == QuickActionType::CustomApp) {
            s.target = btn.target;
        }
        slots.push_back(std::move(s));
    }
    if (slots.size() < 5) {
        for (const auto& def : DefaultPopupQuickSlots()) {
            if (slots.size() >= 5) break;
            const bool exists = std::any_of(slots.begin(), slots.end(),
                [&](const PopupQuickSlot& x) { return x.type == def.type; });
            if (!exists) slots.push_back(def);
        }
    }
    return slots;
}

namespace {

bool SendWinShiftHotkey(WORD keyVk) {
    // If the current foreground window runs elevated (Admin), UIPI silently drops SendInput
    // from a standard-privilege app. Focusing the Medium-IL taskbar shell avoids UIPI blocking
    // without touching any user window state.
    if (HWND fg = GetForegroundWindow()) {
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        if (pid != 0 && pid != GetCurrentProcessId()) {
            HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!proc && GetLastError() == ERROR_ACCESS_DENIED) {
                if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) {
                    SetForegroundWindow(tray);
                }
            }
            if (proc) CloseHandle(proc);
        }
    }

    auto makeKey = [](WORD vk, bool keyUp, bool extended) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
        in.ki.dwFlags = (extended ? KEYEVENTF_EXTENDEDKEY : 0u) | (keyUp ? KEYEVENTF_KEYUP : 0u);
        return in;
    };

    INPUT inputs[6] = {
        makeKey(VK_LWIN, false, true),
        makeKey(VK_LSHIFT, false, false),
        makeKey(keyVk, false, false),
        makeKey(keyVk, true, false),
        makeKey(VK_LSHIFT, true, false),
        makeKey(VK_LWIN, true, true),
    };
    return SendInput(6, inputs, sizeof(INPUT)) == 6;
}

} // namespace

bool LaunchPopupQuickSlot(const PopupQuickSlot& slot) {
    if (slot.type == QuickActionType::CustomApp) {
        if (slot.target.empty() || IsBlockedAiExecutable(slot.target)) return false;
        const wchar_t* args = slot.arguments.empty() ? nullptr : slot.arguments.c_str();
        const auto res = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", slot.target.c_str(), args, nullptr, SW_SHOWNORMAL));
        return res > 32;
    }
    if (slot.type == QuickActionType::ScreenRecord) {
        // Never invoke ms-screenclip://capture/video from unpackaged Win32:
        // that callback URI requires MSIX redirect-uri and hangs background SnippingTool.exe.
        // Trigger the native Windows 11 screen-recording shell shortcut (Win + Shift + R) directly.
        return SendWinShiftHotkey('R');
    }
    if (slot.type == QuickActionType::Screenshot) {
        const auto res = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", L"ms-screenclip:", nullptr, nullptr, SW_SHOWNORMAL));
        if (res > 32) return true;
        return SendWinShiftHotkey('S');
    }
    std::wstring sysTarget = QuickActionSystemTarget(slot.type);
    if (sysTarget.empty()) return false;
    if (slot.type == QuickActionType::TaskManager) sysTarget = SystemToolPath(L"taskmgr.exe");
    const auto res = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", sysTarget.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return res > 32;
}

} // namespace tamado
