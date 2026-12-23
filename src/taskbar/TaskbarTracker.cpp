#include "taskbar/TaskbarTracker.h"

#include <algorithm>
#include <cwctype>
#include <sstream>

#include <dwmapi.h>
#include <shellapi.h>

#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

namespace tamado {

TaskbarTracker* TaskbarTracker::s_instance_ = nullptr;

namespace {

std::wstring ToLower(std::wstring s) {
    for (auto& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

bool ContainsAny(const std::wstring& haystack, const std::vector<const wchar_t*>& needles) {
    for (const wchar_t* n : needles) {
        if (haystack.find(n) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

bool IsTaskbarAlignedLeft() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
            0,
            KEY_READ,
            &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 1; // 1 = center, 0 = left
    DWORD size = sizeof(val);
    DWORD type = 0;
    const LSTATUS status = RegQueryValueExW(
        key,
        L"TaskbarAl",
        nullptr,
        &type,
        reinterpret_cast<LPBYTE>(&val),
        &size);
    RegCloseKey(key);
    if (status == ERROR_SUCCESS && type == REG_DWORD) {
        return val == 0;
    }
    return false;
}

struct UiaItem {
    RECT rect{};
    std::wstring autoId;
    std::wstring className;
    std::wstring name;
};

bool IsTrayElement(const UiaItem& item) {
    const std::wstring id = ToLower(item.autoId);
    const std::wstring cls = ToLower(item.className);
    return ContainsAny(id, {
        L"systemtray",
        L"notifyicon",
        L"chevron",
        L"clock",
        L"showdesktop",
        L"inputindicator",
        L"actioncenter",
        L"controlcenter",
        L"network",
        L"volume",
        L"battery",
        L"tray"
    }) || ContainsAny(cls, {
        L"systemtray",
        L"notifyicon",
        L"trayclock",
        L"traybutton",
        L"inputindicator"
    });
}

bool IsCenterTaskbarElement(const UiaItem& item) {
    const std::wstring id = ToLower(item.autoId);
    const std::wstring cls = ToLower(item.className);
    return ContainsAny(id, {
        L"startbutton",
        L"searchbutton",
        L"taskviewbutton",
        L"appid:",
        L"tasklist",
        L"copilot"
    }) || ContainsAny(cls, {
        L"tasklistbutton",
        L"experienceToggleButton"
    });
}

bool IsLeftWidgetElement(const UiaItem& item) {
    const std::wstring id = ToLower(item.autoId);
    return ContainsAny(id, {L"widgetsbutton", L"widget"});
}

struct DescendantSearch {
    const wchar_t* cls = nullptr;
    bool requireVisible = true;
    HWND found = nullptr;
};

// Any depth below `parent` (classic taskbars nest MSTaskListWClass inside ReBarWindow32 / MSTaskSwWClass).
HWND FindDescendant(HWND parent, const wchar_t* cls, bool requireVisible) {
    if (!parent) return nullptr;
    DescendantSearch search{cls, requireVisible, nullptr};
    EnumChildWindows(
        parent,
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* s = reinterpret_cast<DescendantSearch*>(lp);
            wchar_t name[96]{};
            if (GetClassNameW(hwnd, name, 96) <= 0 || wcscmp(name, s->cls) != 0) return TRUE;
            if (s->requireVisible && !IsWindowVisible(hwnd)) return TRUE;
            s->found = hwnd;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// Windows 11's own taskbar renders its buttons in a XAML island hosted by this bridge window.
// StartAllBack / ExplorerPatcher's "Windows 10" taskbar has none: it is the classic Win32 tree.
bool HasXamlBridge(HWND taskbarHwnd) {
    return FindDescendant(taskbarHwnd, L"Windows.UI.Composition.DesktopWindowContentBridge", false) != nullptr;
}

RectI WindowRectI(HWND hwnd) {
    RECT r{};
    if (!hwnd || !GetWindowRect(hwnd, &r) || IsRectEmpty(&r)) return RectI{};
    return RectI{r.left, r.top, r.right, r.bottom};
}

} // namespace

TaskbarTracker::~TaskbarTracker() {
    Shutdown();
}

bool TaskbarTracker::Initialize(HWND ownerHwnd, ChangeCallback onChanged, ChangeCallback onShellFlyoutClosed) {
    ownerHwnd_ = ownerHwnd;
    onChanged_ = std::move(onChanged);
    onShellFlyoutClosed_ = std::move(onShellFlyoutClosed);
    s_instance_ = this;

    if (!uia_) {
        CreateUia();
    }

    RefreshTaskbarHandle();

    if (!hookForeground_) {
        hookForeground_ = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND,
            EVENT_SYSTEM_FOREGROUND,
            nullptr,
            &TaskbarTracker::WinEventProc,
            0,
            0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }

    if (!hookMenu_) {
        hookMenu_ = SetWinEventHook(
            EVENT_SYSTEM_MENUPOPUPEND,
            EVENT_SYSTEM_MENUPOPUPEND,
            nullptr,
            &TaskbarTracker::WinEventProc,
            0,
            0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }

    EnsureObjectHook();
    return true;
}

void TaskbarTracker::EnsureObjectHook() {
    // LOCATIONCHANGE of every process means hundreds of wake-ups a second while the mouse or a window moves.
    // Only the taskbar's own process matters; after an Explorer restart the hook moves to the new one.
    if (!s_instance_ || !taskbarHwnd_) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(taskbarHwnd_, &pid);
    if (pid == 0 || (hookObject_ && pid == hookObjectPid_)) return;
    if (hookObject_) UnhookWinEvent(hookObject_);
    hookObject_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_LOCATIONCHANGE, nullptr, &TaskbarTracker::WinEventProc,
                                  pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    hookObjectPid_ = hookObject_ ? pid : 0;
}

bool TaskbarTracker::CreateUia() {
    IUIAutomation2* uia2 = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation2),
                                   reinterpret_cast<void**>(&uia2))) && uia2) {
        // A hung Explorer must not freeze the capsule for the default 20 seconds.
        uia2->put_ConnectionTimeout(1000);
        uia2->put_TransactionTimeout(1500);
        uia_ = uia2;
    } else if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation,
                                       reinterpret_cast<void**>(&uia_)))) {
        uia_ = nullptr;
        return false;
    }
    if (SUCCEEDED(uia_->CreateCacheRequest(&uiaCache_)) && uiaCache_) {
        for (const PROPERTYID id : {UIA_BoundingRectanglePropertyId, UIA_IsOffscreenPropertyId, UIA_AutomationIdPropertyId,
                                    UIA_ClassNamePropertyId, UIA_NamePropertyId}) {
            uiaCache_->AddProperty(id);
        }
        uiaCache_->put_AutomationElementMode(AutomationElementMode_None);  // only the cached values are read
    }
    return true;
}

IUIAutomationElementArray* TaskbarTracker::FindAllCached(HWND hwnd) {
    if (!uia_ || !uiaCache_ || !hwnd) return nullptr;
    IUIAutomationElement* root = nullptr;
    if (FAILED(uia_->ElementFromHandle(hwnd, &root)) || !root) return nullptr;
    IUIAutomationCondition* all = nullptr;
    IUIAutomationElementArray* elements = nullptr;
    if (SUCCEEDED(uia_->CreateTrueCondition(&all)) && all) {
        if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, all, uiaCache_, &elements))) elements = nullptr;
        all->Release();
    }
    root->Release();
    return elements;
}

void TaskbarTracker::Shutdown() {
    if (hookForeground_) {
        UnhookWinEvent(hookForeground_);
        hookForeground_ = nullptr;
    }
    if (hookMenu_) {
        UnhookWinEvent(hookMenu_);
        hookMenu_ = nullptr;
    }
    if (hookObject_) {
        UnhookWinEvent(hookObject_);
        hookObject_ = nullptr;
    }
    hookObjectPid_ = 0;
    if (uiaCache_) {
        uiaCache_->Release();
        uiaCache_ = nullptr;
    }
    if (uia_) {
        uia_->Release();
        uia_ = nullptr;
    }
    if (s_instance_ == this) {
        s_instance_ = nullptr;
    }
    wasShellFlyoutForeground_ = false;
    onShellFlyoutClosed_ = nullptr;
}

void TaskbarTracker::RefreshTaskbarHandle() {
    RefreshTaskbarHandles();
}

void TaskbarTracker::RefreshTaskbarHandles() {
    std::vector<TaskbarTarget> found;
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* out = reinterpret_cast<std::vector<TaskbarTarget>*>(lp);
            wchar_t cls[64]{};
            if (GetClassNameW(hwnd, cls, 64) <= 0) return TRUE;
            const bool primary = (wcscmp(cls, L"Shell_TrayWnd") == 0);
            const bool secondary = !primary && (wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0);
            if (!primary && !secondary) return TRUE;
            TaskbarTarget target;
            target.hwnd = hwnd;
            target.monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            target.isPrimary = primary;
            out->push_back(target);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));

    std::sort(found.begin(), found.end(), [](const TaskbarTarget& a, const TaskbarTarget& b) {
        if (a.isPrimary != b.isPrimary) return a.isPrimary > b.isPrimary;
        RECT ra{}, rb{};
        GetWindowRect(a.hwnd, &ra);
        GetWindowRect(b.hwnd, &rb);
        if (ra.left != rb.left) return ra.left < rb.left;
        if (ra.top != rb.top) return ra.top < rb.top;
        return reinterpret_cast<uintptr_t>(a.hwnd) < reinterpret_cast<uintptr_t>(b.hwnd);
    });

    taskbars_ = std::move(found);
    taskbarHwnd_ = nullptr;
    for (const auto& t : taskbars_) {
        if (t.isPrimary) {
            taskbarHwnd_ = t.hwnd;
            break;
        }
    }
    if (!taskbarHwnd_) {
        taskbarHwnd_ = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (taskbarHwnd_) {
            TaskbarTarget primary;
            primary.hwnd = taskbarHwnd_;
            primary.monitor = MonitorFromWindow(taskbarHwnd_, MONITOR_DEFAULTTONEAREST);
            primary.isPrimary = true;
            taskbars_.insert(taskbars_.begin(), primary);
        }
    }
    EnsureObjectHook();
}

void CALLBACK TaskbarTracker::WinEventProc(
    HWINEVENTHOOK /*hook*/,
    DWORD event,
    HWND hwnd,
    LONG idObject,
    LONG /*idChild*/,
    DWORD /*idEventThread*/,
    DWORD /*dwmsEventTime*/) {
    if (!s_instance_) return;
    if (event != EVENT_SYSTEM_FOREGROUND && event != EVENT_SYSTEM_MENUPOPUPEND && idObject != OBJID_WINDOW) {
        return;
    }
    s_instance_->HandleWinEvent(event, hwnd);
}

void TaskbarTracker::HandleWinEvent(DWORD event, HWND hwnd) {
    if (!onChanged_) return;

    if (event == EVENT_SYSTEM_FOREGROUND) {
        bool isFlyout = false;
        if (hwnd) {
            wchar_t cls[96]{};
            if (GetClassNameW(hwnd, cls, 96) > 0) {
                isFlyout = IsShellFlyoutClassName(cls) ||
                           wcscmp(cls, L"Shell_TrayWnd") == 0 ||
                           wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
            }
        }
        const bool leftFlyout = wasShellFlyoutForeground_ && !isFlyout;
        wasShellFlyoutForeground_ = isFlyout;
        onChanged_();
        if ((leftFlyout || isFlyout) && onShellFlyoutClosed_) {
            onShellFlyoutClosed_();
        }
        return;
    }

    if (event == EVENT_SYSTEM_MENUPOPUPEND) {
        onChanged_();
        if (onShellFlyoutClosed_) {
            onShellFlyoutClosed_();
        }
        return;
    }

    if (!hwnd) return;
    for (const auto& tb : taskbars_) {
        if (tb.hwnd && (hwnd == tb.hwnd || IsChild(tb.hwnd, hwnd))) {
            onChanged_();
            return;
        }
    }
    if (taskbarHwnd_ && (hwnd == taskbarHwnd_ || IsChild(taskbarHwnd_, hwnd))) {
        onChanged_();
    }
}

namespace {

bool VisibleWindowRect(HWND w, RECT& out) {
    if (!w) return false;
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &out, sizeof(out))) &&
        !IsRectEmpty(&out)) {
        return true;
    }
    return GetWindowRect(w, &out) != FALSE && !IsRectEmpty(&out);
}

bool RectsIntersect(const RECT& a, const RECT& b) {
    return a.right > b.left && a.left < b.right && a.bottom > b.top && a.top < b.bottom;
}

bool IsDesktopShellWindow(HWND w, const wchar_t* cls) {
    if (wcscmp(cls, L"Progman") == 0) return true;
    if (wcscmp(cls, L"WorkerW") == 0) {
        return FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
    }
    return false;
}

bool IsIgnoredFullscreenClass(const wchar_t* cls) {
    return wcscmp(cls, L"Shell_TrayWnd") == 0 ||
           wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
           wcscmp(cls, L"Xaml_WindowedPopupClass") == 0 ||
           wcscmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
           wcscmp(cls, L"XamlExplorerHostIslandWindow") == 0 ||
           wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
           wcscmp(cls, L"EdgeUiInputTopWndClass") == 0 ||
           wcscmp(cls, L"Shell_InputSwitchTopLevelWindow") == 0 ||
           wcscmp(cls, L"NarratorHelperWindow") == 0 ||
           wcscmp(cls, L"WorkerW") == 0;
}

} // namespace

bool TaskbarTracker::IsFullscreenActive(HWND taskbarHwnd, const RECT& monitorRect, bool isPrimary) const {
    const HMONITOR tbMon = taskbarHwnd ? MonitorFromWindow(taskbarHwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
    const DWORD ownPid = GetCurrentProcessId();
    HWND fg = GetForegroundWindow();

    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
        if (state == QUNS_PRESENTATION_MODE) {
            return true;
        }
        if (state == QUNS_RUNNING_D3D_FULL_SCREEN) {
            if (fg && tbMon) {
                if (MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) == tbMon) {
                    return true;
                }
            } else if (isPrimary) {
                return true;
            }
        }
    }

    const RectI monRectI{monitorRect.left, monitorRect.top, monitorRect.right, monitorRect.bottom};
    int inspected = 0;
    for (HWND w = GetTopWindow(nullptr); w && inspected < 256; w = GetWindow(w, GW_HWNDNEXT), ++inspected) {
        if (w == taskbarHwnd) continue;
        if (!IsWindowVisible(w) || IsIconic(w)) continue;

        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid == ownPid) continue;

        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
            continue;
        }

        wchar_t cls[64]{};
        GetClassNameW(w, cls, 64);

        RECT wr{};
        if (!VisibleWindowRect(w, wr)) continue;

        if (IsDesktopShellWindow(w, cls)) {
            if (RectsIntersect(wr, monitorRect)) {
                return false;
            }
            continue;
        }

        if (tbMon && MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) != tbMon) {
            continue;
        }

        const LONG_PTR exStyle = GetWindowLongPtrW(w, GWL_EXSTYLE);
        const bool isToolWindow = (exStyle & WS_EX_TOOLWINDOW) != 0;
        const bool isClickThrough =
            (exStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT);
        const bool isTiny = (wr.right - wr.left) <= 4 || (wr.bottom - wr.top) <= 4;

        FullscreenZOrderWindow candidate;
        candidate.visibleRect = RectI{wr.left, wr.top, wr.right, wr.bottom};
        candidate.isDesktop = false;
        candidate.isTopmost = (exStyle & WS_EX_TOPMOST) != 0;
        candidate.ignored = IsIgnoredFullscreenClass(cls) || isToolWindow || isClickThrough || isTiny;

        const FullscreenStepResult step = ClassifyFullscreenZOrderStep(candidate, monRectI);
        if (step == FullscreenStepResult::Fullscreen) return true;
        if (step == FullscreenStepResult::NotFullscreen) return false;
    }

    return false;
}

bool TaskbarTracker::IsTaskbarAutoHidden(HWND taskbarHwnd, const RECT& taskbarRect, const RECT& monitorRect) const {
    if (!taskbarHwnd || !IsWindowVisible(taskbarHwnd)) {
        return true;
    }

    // SHAppBarMessage waits for Explorer. The watchdog calls this three times a second, so the answer is kept
    // until a settings change, or for 10 s in case no message came.
    const uint64_t now = GetTickCount64();
    if (autoHideCheckedMs_ == 0 || now - autoHideCheckedMs_ >= 10000) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        abd.hWnd = taskbarHwnd;
        autoHideOn_ = (SHAppBarMessage(ABM_GETSTATE, &abd) & ABS_AUTOHIDE) != 0;
        autoHideCheckedMs_ = now;
    }
    if (!autoHideOn_) return false;

    // Если включён auto-hide, при скрытии панель уезжает за край своего монитора
    const int visibleHeight = std::min<int>(taskbarRect.bottom, monitorRect.bottom) -
                              std::max<int>(taskbarRect.top, monitorRect.top);
    const int visibleWidth = std::min<int>(taskbarRect.right, monitorRect.right) -
                             std::max<int>(taskbarRect.left, monitorRect.left);
    return visibleHeight <= 6 || visibleWidth <= 6;
}

TaskbarGeometry TaskbarTracker::QueryGeometry() {
    if (!taskbarHwnd_ || !IsWindow(taskbarHwnd_)) {
        RefreshTaskbarHandles();
    }
    return QueryGeometryForTaskbar(taskbarHwnd_, true);
}

std::vector<TaskbarGeometry> TaskbarTracker::QueryAllGeometries(bool includeSecondary) {
    RefreshTaskbarHandles();
    std::vector<TaskbarGeometry> result;
    for (const auto& target : taskbars_) {
        if (!includeSecondary && !target.isPrimary) continue;
        if (!target.hwnd || !IsWindow(target.hwnd)) continue;
        result.push_back(QueryGeometryForTaskbar(target.hwnd, target.isPrimary));
    }
    return result;
}

TaskbarGeometry TaskbarTracker::QueryGeometryForTaskbar(HWND tbHwnd, bool isPrimary) {
    TaskbarGeometry geom;
    geom.isPrimary = isPrimary;
    if (!tbHwnd || !IsWindow(tbHwnd)) {
        return geom;
    }

    RECT tbRect{};
    if (!GetWindowRect(tbHwnd, &tbRect)) {
        return geom;
    }

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR mon = MonitorFromWindow(tbHwnd, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(mon, &mi)) {
        return geom;
    }

    const UINT dpi = GetDpiForWindow(tbHwnd);
    geom.dpi = dpi > 0 ? static_cast<int>(dpi) : 96;
    geom.taskbarHandle = reinterpret_cast<uintptr_t>(tbHwnd);
    geom.monitorHandle = reinterpret_cast<uintptr_t>(mon);
    geom.taskbarRect = RectI{tbRect.left, tbRect.top, tbRect.right, tbRect.bottom};
    geom.monitorRect = RectI{mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};
    geom.isLeftAligned = IsTaskbarAlignedLeft();
    geom.isTaskbarHidden = IsTaskbarAutoHidden(tbHwnd, tbRect, mi.rcMonitor);
    geom.isFullscreenActive = IsFullscreenActive(tbHwnd, mi.rcMonitor, isPrimary);

    if (geom.isTaskbarHidden || geom.isFullscreenActive) {
        return geom;
    }

    // Dual-mode anchor: the XAML taskbar of Windows 11 is read through UI Automation below; a classic
    // taskbar (StartAllBack / ExplorerPatcher) through its Win32 windows. If the classic read is not
    // possible yet (early start, unusual layout) the generic UI Automation pass still gets its chance.
    if (!HasXamlBridge(tbHwnd)) {
        geom.isClassicTaskbar = true;
        if (QueryClassicGeometry(tbHwnd, isPrimary, geom)) {
            return geom;
        }
    }

    if (!uia_) {
        return geom;
    }

    IUIAutomationElementArray* elements = FindAllCached(tbHwnd);
    if (!elements) return geom;  // Explorer is busy or restarting: the last good layout stays

    std::vector<UiaItem> items;
    if (elements) {
        int count = 0;
        elements->get_Length(&count);
        const int tbWidth = tbRect.right - tbRect.left;
        const int vSlack = DipToPx(6, geom.dpi);
        for (int i = 0; i < count; ++i) {
            IUIAutomationElement* el = nullptr;
            if (FAILED(elements->GetElement(i, &el)) || !el) continue;

            BOOL isOffscreen = FALSE;
            el->get_CachedIsOffscreen(&isOffscreen);
            RECT r{};
            const HRESULT hrRect = el->get_CachedBoundingRectangle(&r);
            const int w = r.right - r.left;
            const int h = r.bottom - r.top;

            if (!isOffscreen && SUCCEEDED(hrRect) && w > 2 && h > 2 && w < (tbWidth * 9 / 10)) {
                // Only keep elements that actually live vertically inside the taskbar bar
                // (ignore context menus, overflow flyouts, and tooltips floating above it).
                if (r.right > tbRect.left && r.left < tbRect.right &&
                    r.top >= tbRect.top - vSlack && r.bottom <= tbRect.bottom + vSlack) {
                    UiaItem item;
                    item.rect = r;

                    BSTR bId = nullptr;
                    if (SUCCEEDED(el->get_CachedAutomationId(&bId)) && bId) {
                        item.autoId.assign(bId, SysStringLen(bId));
                        SysFreeString(bId);
                    }
                    BSTR bCls = nullptr;
                    if (SUCCEEDED(el->get_CachedClassName(&bCls)) && bCls) {
                        item.className.assign(bCls, SysStringLen(bCls));
                        SysFreeString(bCls);
                    }
                    BSTR bName = nullptr;
                    if (SUCCEEDED(el->get_CachedName(&bName)) && bName) {
                        item.name.assign(bName, SysStringLen(bName));
                        SysFreeString(bName);
                    }
                    items.push_back(std::move(item));
                }
            }
            el->Release();
        }
        elements->Release();
    }

    const int tbWidth = tbRect.right - tbRect.left;
    if (items.empty()) {
        if (!isPrimary && tbWidth > 0) {
            // Secondary taskbar can have minimal/empty UIA elements when no app windows are on that monitor.
            geom.leftOccupiedRightEdge = tbRect.left;
            geom.trayLeftEdge = tbRect.right;
            if (geom.isLeftAligned) {
                geom.centerLeftEdge = tbRect.left;
                geom.centerRightEdge = std::min<int>(tbRect.right, tbRect.left + DipToPx(56, geom.dpi));
            } else {
                geom.centerLeftEdge = tbRect.left + tbWidth / 2;
                geom.centerRightEdge = geom.centerLeftEdge;
            }
            geom.hasReliableBounds = true;
        }
        return geom;
    }

    std::vector<RectI> trayCandidates;
    for (const auto& item : items) {
        if (item.rect.left >= tbRect.left + tbWidth / 2 && IsTrayElement(item)) {
            trayCandidates.push_back(RectI{item.rect.left, item.rect.top, item.rect.right, item.rect.bottom});
        }
    }

    int trayLeft = ComputeTrayClusterLeftEdge(geom.taskbarRect, trayCandidates, geom.dpi);
    bool foundTray = trayLeft < tbRect.right;

    // Fallback: если известные AutomationId трея изменились, ищем крайний правый плотный кластер
    if (!foundTray) {
        std::vector<RectI> rightRects;
        for (const auto& item : items) {
            if (item.rect.left >= tbRect.left + tbWidth * 2 / 3) {
                rightRects.push_back(RectI{item.rect.left, item.rect.top, item.rect.right, item.rect.bottom});
            }
        }
        trayLeft = ComputeTrayClusterLeftEdge(geom.taskbarRect, rightRects, geom.dpi);
        foundTray = trayLeft < tbRect.right;
    }

    // Secondary taskbars on Windows 11 may have no system tray / clock at all on the right edge.
    if (!foundTray) {
        if (!isPrimary) {
            trayLeft = tbRect.right;
            foundTray = true;
        } else {
            return geom;
        }
    }

    int centerLeft = trayLeft;
    int centerRight = tbRect.left;
    bool foundCenter = false;

    for (const auto& item : items) {
        if (item.rect.right <= trayLeft &&
            (IsCenterTaskbarElement(item) || (geom.isLeftAligned && IsLeftWidgetElement(item)))) {
            centerLeft = std::min<int>(centerLeft, item.rect.left);
            centerRight = std::max<int>(centerRight, item.rect.right);
            foundCenter = true;
        }
    }

    // Если явные ID центральных кнопок не нашлись, берём все элементы левее трея (кроме левых виджетов)
    if (!foundCenter) {
        for (const auto& item : items) {
            if (item.rect.right <= trayLeft && !IsLeftWidgetElement(item)) {
                centerLeft = std::min<int>(centerLeft, item.rect.left);
                centerRight = std::max<int>(centerRight, item.rect.right);
                foundCenter = true;
            }
        }
    }

    int leftOccupied = tbRect.left;
    for (const auto& item : items) {
        if (IsLeftWidgetElement(item) && item.rect.right <= centerLeft) {
            leftOccupied = std::max<int>(leftOccupied, item.rect.right);
        }
    }

    if (!foundCenter) {
        if (!isPrimary) {
            if (geom.isLeftAligned) {
                centerLeft = tbRect.left;
                centerRight = std::min<int>(trayLeft, tbRect.left + DipToPx(56, geom.dpi));
            } else {
                centerLeft = std::min<int>(trayLeft, tbRect.left + tbWidth / 2);
                centerRight = centerLeft;
            }
            foundCenter = true;
        } else {
            return geom;
        }
    }

    if (centerRight > trayLeft) {
        return geom;
    }

    geom.leftOccupiedRightEdge = leftOccupied;
    geom.centerLeftEdge = centerLeft;
    geom.centerRightEdge = centerRight;
    geom.trayLeftEdge = trayLeft;
    geom.hasReliableBounds = true;
    return geom;
}

bool TaskbarTracker::QueryClassicGeometry(HWND tbHwnd, bool isPrimary, TaskbarGeometry& geom) {
    ClassicTaskbarParts parts;
    parts.isPrimary = isPrimary;
    parts.taskbar = geom.taskbarRect;

    // Primary: TrayNotifyWnd holds the tray icons and the clock. Secondary: only an optional clock.
    const HWND tray = FindDescendant(tbHwnd, isPrimary ? L"TrayNotifyWnd" : L"ClockButton", true);
    const HWND taskList = FindDescendant(tbHwnd, L"MSTaskListWClass", true);
    if (!taskList) return false;
    parts.tray = WindowRectI(tray);
    parts.taskList = WindowRectI(taskList);
    if (parts.taskList.IsEmpty()) return false;  // early start: the retry comes from the watchdog

    RECT clip{parts.taskList.left, parts.taskList.top, parts.taskList.right, parts.taskList.bottom};
    parts.buttons = QueryChildBounds(taskList, clip);
    return ComputeClassicTaskbarEdges(parts, geom.dpi, geom);
}

std::vector<RectI> TaskbarTracker::QueryChildBounds(HWND hwnd, const RECT& clip) {
    std::vector<RectI> out;
    if (!uia_ || !hwnd) return out;
    IUIAutomationElementArray* elements = FindAllCached(hwnd);
    if (!elements) return out;

    const int clipWidth = clip.right - clip.left;
    int count = 0;
    elements->get_Length(&count);
    for (int i = 0; i < count; ++i) {
        IUIAutomationElement* el = nullptr;
        if (FAILED(elements->GetElement(i, &el)) || !el) continue;
        BOOL offscreen = FALSE;
        el->get_CachedIsOffscreen(&offscreen);
        RECT r{};
        if (!offscreen && SUCCEEDED(el->get_CachedBoundingRectangle(&r))) {
            const int w = r.right - r.left;
            // The task list itself (and a whole-row group) is not a button.
            if (w > 2 && (r.bottom - r.top) > 2 && w < clipWidth * 9 / 10 &&
                r.right > clip.left && r.left < clip.right) {
                out.push_back(RectI{r.left, r.top, r.right, r.bottom});
            }
        }
        el->Release();
    }
    elements->Release();
    return out;
}

std::wstring TaskbarTracker::DescribeDiagnostics() {
    const auto allGeoms = QueryAllGeometries(true);
    std::wostringstream oss;
    oss << L"Taskbars found=" << allGeoms.size();
    for (size_t i = 0; i < allGeoms.size(); ++i) {
        const auto& g = allGeoms[i];
        if (i > 0) oss << L"\n";
        oss << L"[" << i << L"] " << (g.isPrimary ? L"Shell_TrayWnd" : L"Shell_SecondaryTrayWnd")
            << L", dpi=" << g.dpi
            << L", taskbar=[" << g.taskbarRect.left << L"," << g.taskbarRect.top
            << L"," << g.taskbarRect.right << L"," << g.taskbarRect.bottom << L"]"
            << L", leftAligned=" << (g.isLeftAligned ? L"true" : L"false")
            << L", hidden=" << (g.isTaskbarHidden ? L"true" : L"false")
            << L", fullscreen=" << (g.isFullscreenActive ? L"true" : L"false")
            << L", reliable=" << (g.hasReliableBounds ? L"true" : L"false")
            << L", classic=" << (g.isClassicTaskbar ? L"true" : L"false")
            << L", leftOccupiedRight=" << g.leftOccupiedRightEdge
            << L", center=[" << g.centerLeftEdge << L".." << g.centerRightEdge << L"]"
            << L", trayLeft=" << g.trayLeftEdge;

        auto printMode = [&](const wchar_t* name, PlacementMode mode) {
            const CapsuleLayoutResult res = ComputeCapsuleLayout(g, mode);
            oss << L"\n  " << name << L": visible=" << (res.visible ? L"true" : L"false")
                << L", availDip=" << res.availableWidthDip
                << L", density=" << static_cast<int>(res.density)
                << L", leftSide=" << (res.placedOnLeft ? L"true" : L"false")
                << L", rect=[" << res.rectPx.left << L"," << res.rectPx.top
                << L"," << res.rectPx.right << L"," << res.rectPx.bottom << L"]";
        };
        printMode(L"RightAdaptive", PlacementMode::RightAdaptive);
        printMode(L"LeftCorner", PlacementMode::LeftCorner);
        printMode(L"RightWithLeftFallback", PlacementMode::RightWithLeftFallback);
    }
    return oss.str();
}

} // namespace tamado
