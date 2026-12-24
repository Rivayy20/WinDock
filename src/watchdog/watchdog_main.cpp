#include "taskbar/taskbar_manager.hpp"

#include <shellapi.h>

#include <cwchar>
#include <string>

namespace {

constexpr wchar_t kWatchdogClassName[] = L"WinDockWatchdogWindow";
constexpr int kEmergencyHotkeyId = 1;

struct WatchdogContext {
    HANDLE parentProcess = nullptr;
    bool canTerminateParent = false;
    windock::taskbar::TaskbarOriginalState origState{};
    std::wstring stateFilePath;
    bool restored = false;
};

WatchdogContext* g_ctx = nullptr;

struct LocalFreeGuard {
    void* ptr = nullptr;
    explicit LocalFreeGuard(void* p) : ptr(p) {}
    ~LocalFreeGuard() {
        if (ptr) {
            LocalFree(ptr);
        }
    }
    LocalFreeGuard(const LocalFreeGuard&) = delete;
    LocalFreeGuard& operator=(const LocalFreeGuard&) = delete;
};

void RestoreOnce(WatchdogContext& ctx) {
    if (ctx.restored) {
        return;
    }
    ctx.restored = true;
    windock::taskbar::RestoreSystemTaskbar(ctx.origState);
    windock::taskbar::DeleteRecoveryStateFile(ctx.stateFilePath);
}

bool ParseWorkArea(const std::wstring& value, RECT& outRect) {
    long l = 0;
    long t = 0;
    long r = 0;
    long b = 0;
    if (swscanf_s(value.c_str(), L"%ld,%ld,%ld,%ld", &l, &t, &r, &b) == 4) {
        outRect.left = l;
        outRect.top = t;
        outRect.right = r;
        outRect.bottom = b;
        return true;
    }
    return false;
}

LRESULT CALLBACK WatchdogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_HOTKEY:
        if (wParam == kEmergencyHotkeyId && g_ctx) {
            // 1. Minta WinDock menutup secara bersih terlebih dahulu.
            HWND dockHwnd = FindWindowW(L"WinDockMainWindow", nullptr);
            if (dockHwnd) {
                PostMessageW(dockHwnd, WM_CLOSE, 0, 0);
            }

            // 2. Jika proses induk hang dan tidak mau keluar, hentikan paksa agar layar kembali normal.
            if (g_ctx->parentProcess) {
                const DWORD wait = WaitForSingleObject(g_ctx->parentProcess, 800);
                if (wait == WAIT_TIMEOUT && g_ctx->canTerminateParent) {
                    TerminateProcess(g_ctx->parentProcess, 1);
                    WaitForSingleObject(g_ctx->parentProcess, 300);
                }
            }

            // 3. Pulihkan taskbar asli seketika.
            RestoreOnce(*g_ctx);
            PostQuitMessage(0);
        }
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wParam != FALSE && g_ctx) {
            RestoreOnce(*g_ctx);
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    LocalFreeGuard argvGuard(argv);

    bool restoreNowOnly = false;
    DWORD parentPid = 0;
    WatchdogContext ctx{};
    ctx.origState.captured = true;
    ctx.origState.origAutoHide = false;
    ctx.origState.origMinAnimate = 1;

    if (argv) {
        for (int i = 1; i < argc; ++i) {
            const std::wstring arg = argv[i];
            if (arg == L"--restore-now") {
                restoreNowOnly = true;
            } else if (arg == L"--parent-pid" && i + 1 < argc) {
                parentPid = static_cast<DWORD>(wcstoul(argv[++i], nullptr, 10));
            } else if (arg == L"--orig-autohide" && i + 1 < argc) {
                ctx.origState.origAutoHide = (wcstol(argv[++i], nullptr, 10) != 0);
                ctx.origState.captured = true;
            } else if (arg == L"--orig-minanimate" && i + 1 < argc) {
                ctx.origState.origMinAnimate = static_cast<int>(wcstol(argv[++i], nullptr, 10));
                ctx.origState.captured = true;
            } else if (arg == L"--workarea" && i + 1 < argc) {
                ParseWorkArea(argv[++i], ctx.origState.origWorkArea);
            } else if (arg == L"--state-file" && i + 1 < argc) {
                ctx.stateFilePath = argv[++i];
            }
        }
    }

    // Mode penyelamatan manual: windock-watchdog.exe --restore-now
    if (restoreNowOnly) {
        if (!ctx.stateFilePath.empty()) {
            windock::taskbar::TaskbarOriginalState loaded{};
            if (windock::taskbar::LoadRecoveryStateFile(ctx.stateFilePath, loaded)) {
                ctx.origState = loaded;
            }
        }
        RestoreOnce(ctx);
        return 0;
    }

    if (parentPid == 0) {
        return 1;
    }

    // Coba buka handle dengan izin SYNCHRONIZE + PROCESS_TERMINATE agar hotkey darurat
    // dapat menghentikan WinDock jika suatu saat terjadi freeze.
    ctx.parentProcess = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, parentPid);
    if (ctx.parentProcess) {
        ctx.canTerminateParent = true;
    } else {
        ctx.parentProcess = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
        ctx.canTerminateParent = false;
    }

    if (!ctx.parentProcess) {
        // Induk sudah mati sebelum watchdog sempat attach — langsung pulihkan taskbar!
        RestoreOnce(ctx);
        return 0;
    }

    g_ctx = &ctx;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WatchdogWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kWatchdogClassName;
    if (!RegisterClassExW(&wc)) {
        CloseHandle(ctx.parentProcess);
        RestoreOnce(ctx);
        return 1;
    }

    // Gunakan hidden top-level window (BUKAN HWND_MESSAGE) agar tetap menerima WM_QUERYENDSESSION/WM_ENDSESSION.
    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kWatchdogClassName,
        L"WinDock Watchdog",
        WS_POPUP,
        0, 0, 0, 0,
        nullptr, nullptr, hInstance, nullptr);

    if (hwnd) {
        RegisterHotKey(
            hwnd,
            kEmergencyHotkeyId,
            MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT,
            'R');
    }

    // Event-driven murni: tidur total sampai proses induk berhenti atau hotkey/pesan Windows masuk (CPU ~0%).
    bool running = true;
    while (running) {
        const DWORD waitResult = MsgWaitForMultipleObjects(
            1, &ctx.parentProcess, FALSE, INFINITE, QS_ALLINPUT);

        if (waitResult == WAIT_OBJECT_0) {
            // Proses induk selesai, crash, atau dibunuh paksa via Task Manager.
            break;
        }
        if (waitResult == WAIT_OBJECT_0 + 1) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    running = false;
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        } else {
            break;
        }
    }

    if (hwnd) {
        UnregisterHotKey(hwnd, kEmergencyHotkeyId);
        DestroyWindow(hwnd);
    }
    UnregisterClassW(kWatchdogClassName, hInstance);

    RestoreOnce(ctx);
    CloseHandle(ctx.parentProcess);
    g_ctx = nullptr;
    return 0;
}
