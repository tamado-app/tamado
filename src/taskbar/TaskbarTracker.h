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

    bool Initialize(HWND ownerHwnd, ChangeCallback onChanged);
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

    HWND ownerHwnd_ = nullptr;
    HWND taskbarHwnd_ = nullptr;
    std::vector<TaskbarTarget> taskbars_;
    IUIAutomation* uia_ = nullptr;
    HWINEVENTHOOK hookForeground_ = nullptr;
    HWINEVENTHOOK hookMenu_ = nullptr;
    HWINEVENTHOOK hookObject_ = nullptr;
    ChangeCallback onChanged_;

    static TaskbarTracker* s_instance_;
};

} // namespace tamado
