#pragma once

#include <functional>
#include <string>
#include <vector>

#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>

#include "taskbar/TaskbarLayout.h"

namespace tamado {

struct TaskbarTarget {
    HWND hwnd = nullptr;
    HMONITOR monitor = nullptr;
    bool isPrimary = false;
};

class TaskbarTracker {
public:
    using ChangeCallback = std::function<void()>;

    TaskbarTracker() = default;
    ~TaskbarTracker();

    TaskbarTracker(const TaskbarTracker&) = delete;
    TaskbarTracker& operator=(const TaskbarTracker&) = delete;

    bool Initialize(HWND ownerHwnd, ChangeCallback onChanged, ChangeCallback onShellFlyoutClosed = nullptr);
    void Shutdown();

    void RefreshTaskbarHandle();
    void RefreshTaskbarHandles();
    HWND TaskbarHwnd() const { return taskbarHwnd_; }
    const std::vector<TaskbarTarget>& TaskbarTargets() const { return taskbars_; }

    TaskbarGeometry QueryGeometry();
    TaskbarGeometry QueryGeometryForTaskbar(HWND taskbarHwnd, bool isPrimary);
    std::vector<TaskbarGeometry> QueryAllGeometries(bool includeSecondary);
    bool IsFullscreenActive(HWND taskbarHwnd, const RECT& monitorRect, bool isPrimary = true) const;
    bool IsTaskbarAutoHidden(HWND taskbarHwnd, const RECT& taskbarRect, const RECT& monitorRect) const;
    bool IsAutoHideEnabled() const { return autoHideOn_; }

    // Auto-hide was possibly switched (WM_SETTINGCHANGE): ask Explorer again on the next check.
    void InvalidateAutoHideState() { autoHideCheckedMs_ = 0; }

    std::wstring DescribeDiagnostics();

private:
    static void CALLBACK WinEventProc(
        HWINEVENTHOOK hook,
        DWORD event,
        HWND hwnd,
        LONG idObject,
        LONG idChild,
        DWORD idEventThread,
        DWORD dwmsEventTime);

    void HandleWinEvent(DWORD event, HWND hwnd);
    void EnsureObjectHook();  // follows explorer.exe across its restarts
    bool CreateUia();
    // One cross-process call returns every element with the properties below already filled in.
    IUIAutomationElementArray* FindAllCached(HWND hwnd);
    // Classic taskbar (no XAML bridge: StartAllBack / ExplorerPatcher): Win32 windows + task list buttons.
    bool QueryClassicGeometry(HWND tbHwnd, bool isPrimary, TaskbarGeometry& geom);
    std::vector<RectI> QueryChildBounds(HWND hwnd, const RECT& clip);

    HWND ownerHwnd_ = nullptr;
    HWND taskbarHwnd_ = nullptr;
    std::vector<TaskbarTarget> taskbars_;
    IUIAutomation* uia_ = nullptr;
    IUIAutomationCacheRequest* uiaCache_ = nullptr;
    DWORD hookObjectPid_ = 0;
    mutable bool autoHideOn_ = false;
    mutable uint64_t autoHideCheckedMs_ = 0;
    HWINEVENTHOOK hookForeground_ = nullptr;
    HWINEVENTHOOK hookMenu_ = nullptr;
    HWINEVENTHOOK hookObject_ = nullptr;
    bool wasShellFlyoutForeground_ = false;
    ChangeCallback onChanged_;
    ChangeCallback onShellFlyoutClosed_;

    static TaskbarTracker* s_instance_;
};

} // namespace tamado
