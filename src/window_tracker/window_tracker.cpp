#include "window_tracker/window_tracker.hpp"
#include "settings/config.hpp"

#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <filesystem>
#include <unordered_map>

namespace windock::tracker {
namespace {

HWND s_notifyHwnd = nullptr;
UINT s_notifyMessage = 0;
UINT s_trayShownMessage = 0;
UINT s_animEventMessage = 0;
std::atomic_bool s_pendingNotify{ false };

std::wstring GetWindowClassNameSafe(HWND hwnd) {
    wchar_t buf[256]{};
    const int len = GetClassNameW(hwnd, buf, static_cast<int>(std::size(buf)));
    if (len <= 0) {
        return {};
    }
    return std::wstring(buf, static_cast<std::size_t>(len));
}

std::wstring GetWindowTitleSafe(HWND hwnd) {
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) {
        return {};
    }
    std::wstring buf(static_cast<std::size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
    if (copied <= 0) {
        return {};
    }
    buf.resize(static_cast<std::size_t>(copied));
    return buf;
}

bool IsWindowCloaked(HWND hwnd) {
    int cloaked = 0;
    const HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return SUCCEEDED(hr) && cloaked != 0;
}

bool IsShellIgnoredClass(const std::wstring& cls) {
    return cls == L"Shell_TrayWnd" ||
           cls == L"Shell_SecondaryTrayWnd" ||
           cls == L"Progman" ||
           cls == L"WorkerW" ||
           cls == L"Windows.UI.Core.CoreWindow" ||
           cls == L"MultitaskingViewFrame" ||
           cls == L"ForegroundStaging" ||
           cls == L"TaskListThumbnailWnd" ||
           cls == L"DV2ControlHost" ||
           cls == L"NotifyIconOverflowWindow";
}

struct UwpChildLookup {
    DWORD hostPid = 0;
    DWORD appPid = 0;
};

BOOL CALLBACK FindUwpCoreWindowProc(HWND childHwnd, LPARAM lParam) {
    auto* lookup = reinterpret_cast<UwpChildLookup*>(lParam);
    DWORD childPid = 0;
    GetWindowThreadProcessId(childHwnd, &childPid);
    if (childPid == 0 || childPid == lookup->hostPid) {
        return TRUE;
    }

    const std::wstring cls = GetWindowClassNameSafe(childHwnd);
    if (cls == L"Windows.UI.Core.CoreWindow") {
        lookup->appPid = childPid;
        return FALSE;
    }
    return TRUE;
}

bool QueryProcessImageAndElevation(
    DWORD pid,
    std::wstring& outExePath,
    bool& outElevated) {
    outExePath.clear();
    outElevated = false;
    if (pid == 0) {
        return false;
    }

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) {
        if (GetLastError() == ERROR_ACCESS_DENIED) {
            outElevated = true;
        }
        return false;
    }

    wchar_t pathBuf[1024]{};
    DWORD pathLen = static_cast<DWORD>(std::size(pathBuf));
    if (QueryFullProcessImageNameW(proc, 0, pathBuf, &pathLen) && pathLen > 0) {
        outExePath.assign(pathBuf, pathLen);
    }

    HANDLE token = nullptr;
    if (OpenProcessToken(proc, TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION te{};
        DWORD size = 0;
        if (GetTokenInformation(token, TokenElevation, &te, sizeof(te), &size)) {
            outElevated = (te.TokenIsElevated != 0);
        }
        CloseHandle(token);
    } else if (GetLastError() == ERROR_ACCESS_DENIED) {
        outElevated = true;
    }

    CloseHandle(proc);
    return !outExePath.empty();
}

std::wstring FriendlyAppName(const std::wstring& exePath, const std::wstring& fallbackTitle) {
    if (exePath.empty()) {
        return fallbackTitle.empty() ? L"Application" : fallbackTitle;
    }

    std::wstring stem = std::filesystem::path(exePath).stem().wstring();
    std::wstring lower = settings::NormalizeAppKey(stem);

    if (lower == L"explorer") return L"File Explorer";
    if (lower == L"msedge") return L"Microsoft Edge";
    if (lower == L"chrome") return L"Google Chrome";
    if (lower == L"firefox") return L"Mozilla Firefox";
    if (lower == L"code") return L"Visual Studio Code";
    if (lower == L"notepad") return L"Notepad";
    if (lower == L"windowsterminal") return L"Terminal";
    if (lower == L"powershell") return L"PowerShell";
    if (lower == L"cmd") return L"Command Prompt";
    if (lower == L"taskmgr") return L"Task Manager";
    if (lower == L"applicationframehost") return fallbackTitle.empty() ? L"App" : fallbackTitle;
    if (lower == L"systemsettings") return L"Settings";
    if (lower == L"calculatorapp") return L"Calculator";

    if (!stem.empty()) {
        stem[0] = static_cast<wchar_t>(std::towupper(stem[0]));
        return stem;
    }
    return fallbackTitle.empty() ? L"Application" : fallbackTitle;
}

struct EnumContext {
    HWND ignoreDockHwnd = nullptr;
    HWND foregroundHwnd = nullptr;
    DWORD selfPid = 0;
    std::vector<RunningAppGroup> groups;
    std::unordered_map<std::wstring, std::size_t> keyToIndex;
};

BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumContext*>(lParam);

    if (!WindowTracker::IsTrackableAppWindow(hwnd, ctx->ignoreDockHwnd)) {
        return TRUE;
    }

    DWORD hostPid = 0;
    GetWindowThreadProcessId(hwnd, &hostPid);
    const std::wstring cls = GetWindowClassNameSafe(hwnd);
    const bool minimized = IsIconic(hwnd) != FALSE;
    const std::wstring title = GetWindowTitleSafe(hwnd);

    // Khusus UWP (ApplicationFrameHost), ambil PID aplikasi asli dari child CoreWindow.
    DWORD realPid = hostPid;
    if (cls == L"ApplicationFrameWindow") {
        UwpChildLookup lookup{ hostPid, 0 };
        EnumChildWindows(hwnd, FindUwpCoreWindowProc, reinterpret_cast<LPARAM>(&lookup));
        if (lookup.appPid == 0) {
            return TRUE;
        }
        realPid = lookup.appPid;
    }

    std::wstring exePath;
    bool elevated = false;
    QueryProcessImageAndElevation(realPid, exePath, elevated);

    std::wstring appKey;
    if (!exePath.empty()) {
        appKey = settings::NormalizeAppKey(exePath);
    } else {
        appKey = L"hwnd:" + settings::NormalizeAppKey(cls) + L":" + std::to_wstring(realPid);
    }

    const bool isFg = (hwnd == ctx->foregroundHwnd);
    const std::wstring displayName = FriendlyAppName(exePath, title);

    TrackedWindow tw{};
    tw.hwnd = hwnd;
    tw.pid = realPid;
    tw.title = title;
    tw.className = cls;
    tw.exePath = exePath;
    tw.appKey = appKey;
    tw.displayName = displayName;
    tw.isMinimized = minimized;
    tw.isForeground = isFg;
    tw.isElevated = elevated;

    auto it = ctx->keyToIndex.find(appKey);
    if (it == ctx->keyToIndex.end()) {
        RunningAppGroup group{};
        group.appKey = appKey;
        group.displayName = displayName;
        group.exePath = exePath;
        group.isActive = isFg;
        group.allMinimized = minimized;
        group.isElevated = elevated;
        group.windows.push_back(std::move(tw));
        ctx->keyToIndex[appKey] = ctx->groups.size();
        ctx->groups.push_back(std::move(group));
    } else {
        auto& group = ctx->groups[it->second];
        group.isActive = group.isActive || isFg;
        group.allMinimized = group.allMinimized && minimized;
        group.isElevated = group.isElevated || elevated;
        if (group.exePath.empty() && !exePath.empty()) {
            group.exePath = exePath;
        }
        group.windows.push_back(std::move(tw));
    }

    return TRUE;
}

} // namespace

WindowTracker::~WindowTracker() {
    StopHooks();
}

bool WindowTracker::IsTrackableAppWindow(HWND hwnd, HWND ignoreDockHwnd) {
    if (!hwnd || hwnd == ignoreDockHwnd || !IsWindow(hwnd)) {
        return false;
    }
    if (!IsWindowVisible(hwnd) || IsWindowCloaked(hwnd)) {
        return false;
    }

    DWORD hostPid = 0;
    GetWindowThreadProcessId(hwnd, &hostPid);
    if (hostPid == 0 || hostPid == GetCurrentProcessId()) {
        return false;
    }

    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0 && (exStyle & WS_EX_APPWINDOW) == 0) {
        return false;
    }
    if (GetWindow(hwnd, GW_OWNER) != nullptr && (exStyle & WS_EX_APPWINDOW) == 0) {
        return false;
    }

    const std::wstring cls = GetWindowClassNameSafe(hwnd);
    if (IsShellIgnoredClass(cls)) {
        return false;
    }

    const bool minimized = IsIconic(hwnd) != FALSE;
    const std::wstring title = GetWindowTitleSafe(hwnd);
    if (title.empty() && !minimized) {
        return false;
    }

    if (!minimized) {
        RECT rect{};
        if (!GetWindowRect(hwnd, &rect) ||
            (rect.right - rect.left) <= 0 ||
            (rect.bottom - rect.top) <= 0) {
            return false;
        }
    }

    if (cls == L"ApplicationFrameWindow") {
        UwpChildLookup lookup{ hostPid, 0 };
        EnumChildWindows(hwnd, FindUwpCoreWindowProc, reinterpret_cast<LPARAM>(&lookup));
        if (lookup.appPid == 0) {
            return false;
        }
    }

    return true;
}

bool WindowTracker::IsWindowElevated(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) {
        return false;
    }
    std::wstring exePath;
    bool elevated = false;
    QueryProcessImageAndElevation(pid, exePath, elevated);
    return elevated;
}

void CALLBACK WindowTracker::WinEventProc(
    HWINEVENTHOOK,
    DWORD event,
    HWND hwnd,
    LONG idObject,
    LONG idChild,
    DWORD,
    DWORD) {
    if (!s_notifyHwnd || s_notifyMessage == 0) {
        return;
    }
    if (!hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) {
        return;
    }

    const bool isTrayEvent = (event == EVENT_OBJECT_SHOW && s_trayShownMessage != 0);
    if (isTrayEvent) {
        const std::wstring cls = GetWindowClassNameSafe(hwnd);
        if (cls == L"Shell_TrayWnd" || cls == L"Shell_SecondaryTrayWnd") {
            PostMessageW(s_notifyHwnd, s_trayShownMessage, 0, 0);
            return;
        }
    }

    // Kirim event animasi window tanpa coalescing agar tidak kehilangan Minimize/Close/Show.
    if (s_animEventMessage != 0) {
        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        const bool isChild = (style & WS_CHILD) != 0;
        switch (event) {
        case EVENT_SYSTEM_MINIMIZESTART:
            if (!isChild) {
                PostMessageW(
                    s_notifyHwnd,
                    s_animEventMessage,
                    static_cast<WPARAM>(WindowAnimEvent::MinimizeStart),
                    reinterpret_cast<LPARAM>(hwnd));
            }
            break;
        case EVENT_SYSTEM_MINIMIZEEND:
            if (!isChild) {
                PostMessageW(
                    s_notifyHwnd,
                    s_animEventMessage,
                    static_cast<WPARAM>(WindowAnimEvent::MinimizeEnd),
                    reinterpret_cast<LPARAM>(hwnd));
            }
            break;
        case EVENT_OBJECT_SHOW:
            if (!isChild) {
                PostMessageW(
                    s_notifyHwnd,
                    s_animEventMessage,
                    static_cast<WPARAM>(WindowAnimEvent::Show),
                    reinterpret_cast<LPARAM>(hwnd));
            }
            break;
        case EVENT_OBJECT_HIDE:
            if (!isChild) {
                PostMessageW(
                    s_notifyHwnd,
                    s_animEventMessage,
                    static_cast<WPARAM>(WindowAnimEvent::HideOrDestroy),
                    reinterpret_cast<LPARAM>(hwnd));
            }
            break;
        case EVENT_OBJECT_DESTROY:
            PostMessageW(
                s_notifyHwnd,
                s_animEventMessage,
                static_cast<WPARAM>(WindowAnimEvent::HideOrDestroy),
                reinterpret_cast<LPARAM>(hwnd));
            break;
        case EVENT_SYSTEM_FOREGROUND:
        case EVENT_SYSTEM_MOVESIZEEND:
            if (!isChild) {
                PostMessageW(
                    s_notifyHwnd,
                    s_animEventMessage,
                    static_cast<WPARAM>(WindowAnimEvent::FocusOrMoveEnd),
                    reinterpret_cast<LPARAM>(hwnd));
            }
            break;
        case EVENT_OBJECT_NAMECHANGE:
        case EVENT_OBJECT_LOCATIONCHANGE: {
            if (!isChild && hwnd == GetForegroundWindow()) {
                static ULONGLONG s_lastBoundsPostMs = 0;
                const ULONGLONG nowMs = GetTickCount64();
                if (nowMs - s_lastBoundsPostMs >= 150) {
                    s_lastBoundsPostMs = nowMs;
                    PostMessageW(
                        s_notifyHwnd,
                        s_animEventMessage,
                        static_cast<WPARAM>(WindowAnimEvent::TitleOrBoundsChanged),
                        reinterpret_cast<LPARAM>(hwnd));
                }
            }
            if (event == EVENT_OBJECT_LOCATIONCHANGE) {
                return;
            }
            break;
        }
        default:
            break;
        }
    }

    // Coalescing agar lonjakan event Win32 tidak membanjiri antrean pesan UI.
    bool expected = false;
    if (s_pendingNotify.compare_exchange_strong(expected, true)) {
        PostMessageW(s_notifyHwnd, s_notifyMessage, 0, 0);
    }
}

bool WindowTracker::StartHooks(
    HWND notifyHwnd,
    UINT notifyMessage,
    UINT trayShownMessage,
    UINT animEventMessage) {
    StopHooks();
    if (!notifyHwnd || notifyMessage == 0) {
        return false;
    }

    s_notifyHwnd = notifyHwnd;
    s_notifyMessage = notifyMessage;
    s_trayShownMessage = trayShownMessage;
    s_animEventMessage = animEventMessage;
    s_pendingNotify.store(false);

    constexpr DWORD kFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    constexpr struct {
        DWORD minEvent;
        DWORD maxEvent;
    } kRanges[] = {
        { EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND },
        { EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND },
        { EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND },
        { EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE },
        { EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE },
        { EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE },
        { EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED }
    };

    for (const auto& range : kRanges) {
        HWINEVENTHOOK hook = SetWinEventHook(
            range.minEvent,
            range.maxEvent,
            nullptr,
            WinEventProc,
            0,
            0,
            kFlags);
        if (hook) {
            m_hooks.push_back(hook);
        }
    }

    return !m_hooks.empty();
}

void WindowTracker::StopHooks() {
    for (HWINEVENTHOOK hook : m_hooks) {
        UnhookWinEvent(hook);
    }
    m_hooks.clear();
    s_notifyHwnd = nullptr;
    s_notifyMessage = 0;
    s_trayShownMessage = 0;
    s_animEventMessage = 0;
    s_pendingNotify.store(false);
}

void WindowTracker::ClearPendingNotify() noexcept {
    s_pendingNotify.store(false);
}

std::vector<RunningAppGroup> WindowTracker::EnumerateRunningApps(HWND ignoreDockHwnd) const {
    EnumContext ctx{};
    ctx.ignoreDockHwnd = ignoreDockHwnd;
    ctx.foregroundHwnd = GetForegroundWindow();
    ctx.selfPid = GetCurrentProcessId();

    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.groups;
}

bool WindowTracker::IsFullscreenAppActive(HWND ignoreDockHwnd) const {
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
        if (state == QUNS_RUNNING_D3D_FULL_SCREEN) {
            return true;
        }
    }

    HWND fg = GetForegroundWindow();
    if (!fg || fg == ignoreDockHwnd || !IsWindowVisible(fg) || IsIconic(fg)) {
        return false;
    }

    DWORD fgPid = 0;
    GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid == GetCurrentProcessId()) {
        return false;
    }

    const std::wstring cls = GetWindowClassNameSafe(fg);
    if (IsShellIgnoredClass(cls)) {
        return false;
    }

    const LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    if ((style & WS_CAPTION) != 0 && (style & WS_THICKFRAME) != 0) {
        return false;
    }

    RECT fgRect{};
    if (!GetWindowRect(fg, &fgRect)) {
        return false;
    }

    HMONITOR monitor = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) {
        return false;
    }

    return fgRect.left <= mi.rcMonitor.left &&
           fgRect.top <= mi.rcMonitor.top &&
           fgRect.right >= mi.rcMonitor.right &&
           fgRect.bottom >= mi.rcMonitor.bottom;
}

bool WindowTracker::IsStartMenuOrTaskbarActive() const {
    HWND fg = GetForegroundWindow();
    if (!fg) {
        return false;
    }

    const std::wstring cls = GetWindowClassNameSafe(fg);
    if (cls == L"Shell_TrayWnd" ||
        cls == L"Shell_SecondaryTrayWnd" ||
        cls == L"NotifyIconOverflowWindow" ||
        cls == L"TopLevelWindowForOverflowXamlIsland") {
        return true;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) {
        return false;
    }

    std::wstring exePath;
    bool elevated = false;
    if (!QueryProcessImageAndElevation(pid, exePath, elevated) || exePath.empty()) {
        return false;
    }

    const std::wstring stem = settings::NormalizeAppKey(
        std::filesystem::path(exePath).stem().wstring());
    return stem == L"startmenuexperiencehost" ||
           stem == L"searchhost" ||
           stem == L"searchapp" ||
           stem == L"shellexperiencehost";
}

} // namespace windock::tracker
