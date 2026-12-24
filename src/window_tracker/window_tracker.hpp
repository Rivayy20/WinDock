#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace windock::tracker {

struct TrackedWindow {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    std::wstring title;
    std::wstring className;
    std::wstring exePath;
    std::wstring appKey;
    std::wstring displayName;
    bool isMinimized = false;
    bool isForeground = false;
    bool isElevated = false;
};

struct RunningAppGroup {
    std::wstring appKey;
    std::wstring displayName;
    std::wstring exePath;
    std::vector<TrackedWindow> windows;
    bool isActive = false;
    bool allMinimized = false;
    bool isElevated = false;
};

enum class WindowAnimEvent : WPARAM {
    MinimizeStart = 1,
    MinimizeEnd = 2,
    Show = 3,
    HideOrDestroy = 4,
    FocusOrMoveEnd = 5,
    TitleOrBoundsChanged = 6
};

class WindowTracker {
public:
    WindowTracker() = default;
    ~WindowTracker();

    WindowTracker(const WindowTracker&) = delete;
    WindowTracker& operator=(const WindowTracker&) = delete;

    bool StartHooks(
        HWND notifyHwnd,
        UINT notifyMessage,
        UINT trayShownMessage = 0,
        UINT animEventMessage = 0);
    void StopHooks();
    void ClearPendingNotify() noexcept;

    static bool IsTrackableAppWindow(HWND hwnd, HWND ignoreDockHwnd);
    static bool IsWindowElevated(HWND hwnd);

    std::vector<RunningAppGroup> EnumerateRunningApps(HWND ignoreDockHwnd) const;
    bool IsFullscreenAppActive(HWND ignoreDockHwnd) const;
    bool IsStartMenuOrTaskbarActive() const;

private:
    static void CALLBACK WinEventProc(
        HWINEVENTHOOK hook,
        DWORD event,
        HWND hwnd,
        LONG idObject,
        LONG idChild,
        DWORD eventThread,
        DWORD eventTime);

    std::vector<HWINEVENTHOOK> m_hooks;
};

} // namespace windock::tracker
