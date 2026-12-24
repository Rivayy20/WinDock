#include "core/diagnostics.hpp"
#include "capture/window_capture.hpp"
#include "animation/genie_animator.hpp"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

namespace {

constexpr wchar_t kMainClassName[] = L"WinDockPhase1PocWindow";
constexpr wchar_t kMainTitle[] = L"WinDock — Fase 1 PoC Animasi Genie";

constexpr int kHotkeyMinimizeId = 1;
constexpr int kHotkeyRestoreId = 2;

constexpr UINT WM_APP_HOOK_MINIMIZE = WM_APP + 10;

constexpr int kCtrlCaptureCombo = 101;
constexpr int kCtrlStyleCombo = 102;
constexpr int kCtrlDurationCombo = 103;
constexpr int kCtrlDisableSysAnim = 104;
constexpr int kCtrlEnableHook = 105;
constexpr int kCtrlRestoreBtn = 106;
constexpr int kCtrlOpenLogBtn = 107;
constexpr int kCtrlClearLogBtn = 108;
constexpr int kCtrlLogEdit = 109;

class SystemAnimationGuard {
public:
    void CaptureOriginal() {
        ANIMATIONINFO ai{};
        ai.cbSize = sizeof(ai);
        if (SystemParametersInfoW(SPI_GETANIMATION, sizeof(ai), &ai, 0)) {
            m_originalMinAnimate = ai.iMinAnimate;
            m_hasOriginal = true;
        }
    }

    bool SetEnabled(bool enabled) {
        if (!m_hasOriginal) {
            return false;
        }
        ANIMATIONINFO ai{};
        ai.cbSize = sizeof(ai);
        ai.iMinAnimate = enabled ? 1 : 0;
        // fWinIni = 0: ubah hanya sementara di sesi memori, tidak menulis permanen ke registry.
        const BOOL ok = SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, 0);
        if (ok) {
            m_modified = true;
        }
        return ok != FALSE;
    }

    bool RestoreOriginal() {
        if (!m_hasOriginal || !m_modified) {
            return true;
        }
        ANIMATIONINFO ai{};
        ai.cbSize = sizeof(ai);
        ai.iMinAnimate = m_originalMinAnimate;
        const BOOL ok = SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, 0);
        if (ok) {
            m_modified = false;
        }
        return ok != FALSE;
    }

    int OriginalValue() const noexcept { return m_originalMinAnimate; }
    bool HasOriginal() const noexcept { return m_hasOriginal; }

    ~SystemAnimationGuard() {
        RestoreOriginal();
    }

private:
    int m_originalMinAnimate = 1;
    bool m_hasOriginal = false;
    bool m_modified = false;
};

struct AppState {
    HINSTANCE hInstance = nullptr;
    HWND mainHwnd = nullptr;
    HWND captureCombo = nullptr;
    HWND styleCombo = nullptr;
    HWND durationCombo = nullptr;
    HWND disableSysAnimCheck = nullptr;
    HWND enableHookCheck = nullptr;
    HWND restoreBtn = nullptr;
    HWND openLogBtn = nullptr;
    HWND clearLogBtn = nullptr;
    HWND logEdit = nullptr;

    HFONT uiFont = nullptr;
    HFONT monoFont = nullptr;

    windock::core::GraphicsContext gfx;
    windock::core::DiagnosticsReport diagReport;
    windock::animation::GenieAnimator animator;
    SystemAnimationGuard sysAnimGuard;

    HWINEVENTHOOK minStartHook = nullptr;

    HWND lastTargetHwnd = nullptr;
    windock::capture::CapturedFrame lastSnapshot;
    RECT lastDockRect{};

    HWND suppressedHookHwnd = nullptr;
    ULONGLONG suppressedUntilTick = 0;

    std::wstring logFilePath;
    std::wstring logBuffer;
    bool isBusy = false;
};

AppState* g_state = nullptr;

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
        out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring FormatTimestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::wostringstream oss;
    oss << std::setfill(L'0')
        << std::setw(2) << st.wHour << L":"
        << std::setw(2) << st.wMinute << L":"
        << std::setw(2) << st.wSecond << L"."
        << std::setw(3) << st.wMilliseconds;
    return oss.str();
}

std::wstring FormatDouble(double value, int decimals = 1) {
    std::wostringstream oss;
    oss << std::fixed << std::setprecision(decimals) << value;
    return oss.str();
}

void AppendLog(AppState& state, const std::wstring& message) {
    const std::wstring line = L"[" + FormatTimestamp() + L"] " + message + L"\r\n";

    state.logBuffer += line;
    if (state.logBuffer.size() > 60000) {
        state.logBuffer.erase(0, state.logBuffer.size() - 40000);
    }

    if (state.logEdit) {
        SetWindowTextW(state.logEdit, state.logBuffer.c_str());
        const int len = GetWindowTextLengthW(state.logEdit);
        SendMessageW(state.logEdit, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
        SendMessageW(state.logEdit, EM_SCROLLCARET, 0, 0);
    }

    if (!state.logFilePath.empty()) {
        std::ofstream file(
            std::filesystem::path(state.logFilePath),
            std::ios::out | std::ios::app | std::ios::binary);
        if (file.is_open()) {
            const std::string utf8 = WideToUtf8(line);
            file.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        }
    }
}

std::wstring GetWindowTitleSafe(HWND hwnd) {
    wchar_t buf[256]{};
    const int len = GetWindowTextW(hwnd, buf, static_cast<int>(std::size(buf)));
    if (len <= 0) {
        return L"(Tanpa Judul)";
    }
    return std::wstring(buf, static_cast<std::size_t>(len));
}

std::wstring GetWindowClassSafe(HWND hwnd) {
    wchar_t buf[128]{};
    const int len = GetClassNameW(hwnd, buf, static_cast<int>(std::size(buf)));
    if (len <= 0) {
        return L"";
    }
    return std::wstring(buf, static_cast<std::size_t>(len));
}

bool IsIgnoredSystemWindow(AppState& state, HWND hwnd, std::wstring& outReason) {
    if (!hwnd || !IsWindow(hwnd)) {
        outReason = L"Tidak ada window valid yang sedang fokus.";
        return true;
    }

    if (hwnd == state.mainHwnd || hwnd == state.animator.OverlayHwnd()) {
        outReason = L"Window yang fokus adalah poc_genie sendiri. Fokuskan window lain (mis. Notepad/Chrome/VS Code) lalu tekan Ctrl+Alt+M.";
        return true;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) {
        outReason = L"Window milik proses poc_genie sendiri diabaikan.";
        return true;
    }

    const std::wstring cls = GetWindowClassSafe(hwnd);
    if (cls == L"Shell_TrayWnd" || cls == L"Shell_SecondaryTrayWnd") {
        outReason = L"Taskbar Windows (Shell_TrayWnd) tidak boleh di-minimize.";
        return true;
    }
    if (cls == L"Progman" || cls == L"WorkerW") {
        outReason = L"Desktop Windows tidak bisa di-minimize.";
        return true;
    }

    if (!IsWindowVisible(hwnd)) {
        outReason = L"Window sedang tidak terlihat.";
        return true;
    }

    return false;
}

bool IsTargetLikelyElevated(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) {
        return false;
    }

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) {
        return GetLastError() == ERROR_ACCESS_DENIED;
    }

    bool elevated = false;
    HANDLE token = nullptr;
    if (OpenProcessToken(proc, TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION te{};
        DWORD size = 0;
        if (GetTokenInformation(token, TokenElevation, &te, sizeof(te), &size)) {
            elevated = (te.TokenIsElevated != 0);
        }
        CloseHandle(token);
    } else if (GetLastError() == ERROR_ACCESS_DENIED) {
        elevated = true;
    }

    CloseHandle(proc);
    return elevated;
}

RECT ComputeMockDockRect(const RECT& frameBounds, float dpiScale) {
    HMONITOR monitor = MonitorFromRect(&frameBounds, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(monitor, &mi);

    const int iconSize = std::max(32, static_cast<int>(std::lround(56.0f * dpiScale)));
    const int bottomMargin = std::max(8, static_cast<int>(std::lround(16.0f * dpiScale)));
    const int centerX = (mi.rcMonitor.left + mi.rcMonitor.right) / 2;

    RECT dock{};
    dock.left = centerX - iconSize / 2;
    dock.right = dock.left + iconSize;
    dock.bottom = mi.rcMonitor.bottom - bottomMargin;
    dock.top = dock.bottom - iconSize;
    return dock;
}

windock::capture::CaptureMethod GetSelectedCaptureMethod(const AppState& state) {
    const LRESULT sel = SendMessageW(state.captureCombo, CB_GETCURSEL, 0, 0);
    return (sel == 1)
        ? windock::capture::CaptureMethod::PrintWindow
        : windock::capture::CaptureMethod::Wgc;
}

windock::animation::AnimationStyle GetSelectedAnimationStyle(const AppState& state) {
    const LRESULT sel = SendMessageW(state.styleCombo, CB_GETCURSEL, 0, 0);
    return (sel == 1)
        ? windock::animation::AnimationStyle::Scale
        : windock::animation::AnimationStyle::Genie;
}

double GetSelectedDurationMs(const AppState& state) {
    const LRESULT sel = SendMessageW(state.durationCombo, CB_GETCURSEL, 0, 0);
    if (sel == 1) return 550.0;
    if (sel == 2) return 900.0;
    return 380.0;
}

const wchar_t* CaptureMethodName(windock::capture::CaptureMethod method) {
    return (method == windock::capture::CaptureMethod::Wgc)
        ? L"WGC"
        : L"PrintWindow (PW_RENDERFULLCONTENT)";
}

const wchar_t* StyleName(windock::animation::AnimationStyle style) {
    return (style == windock::animation::AnimationStyle::Genie)
        ? L"Genie"
        : L"Scale+Fade";
}

void RunControlledMinimize(AppState& state, HWND targetHwnd, bool triggeredByHook) {
    if (state.isBusy) {
        return;
    }

    std::wstring ignoreReason;
    if (IsIgnoredSystemWindow(state, targetHwnd, ignoreReason)) {
        if (!triggeredByHook) {
            AppendLog(state, L"[INFO] " + ignoreReason);
        }
        return;
    }

    const std::wstring title = GetWindowTitleSafe(targetHwnd);
    const std::wstring triggerLabel = triggeredByHook ? L"HOOK (tombol _)" : L"HOTKEY (Ctrl+Alt+M)";

    if (IsIconic(targetHwnd)) {
        AppendLog(state, L"[WARN] " + triggerLabel + L" | \"" + title +
            L"\" sudah dalam kondisi minimized — WGC tidak bisa mengambil frame baru.");
        return;
    }

    state.isBusy = true;
    struct BusyGuard {
        bool& flag;
        ~BusyGuard() { flag = false; }
    } busyGuard{ state.isBusy };

    const bool elevated = IsTargetLikelyElevated(targetHwnd);
    const auto method = GetSelectedCaptureMethod(state);
    const auto style = GetSelectedAnimationStyle(state);
    const double durationMs = GetSelectedDurationMs(state);

    AppendLog(state, L"--- Mulai Minimize [" + triggerLabel + L"] ---");
    AppendLog(state, L"Target: \"" + title + L"\" | Metode: " + CaptureMethodName(method) +
        L" | Gaya: " + StyleName(style) + L" | Durasi target: " + FormatDouble(durationMs, 0) + L" ms" +
        (elevated ? L" | [ELEVATED/ADMIN]" : L""));

    auto snapshot = windock::capture::CaptureWindowSnapshot(
        targetHwnd,
        state.gfx.d3dDevice.get(),
        state.gfx.d3dContext.get(),
        state.gfx.dxgiDevice.get(),
        method,
        500);

    if (!snapshot.ok) {
        AppendLog(state, L"[FAIL] Capture gagal (" + FormatDouble(snapshot.captureLatencyMs) +
            L" ms): " + snapshot.errorMessage);
        if (elevated) {
            AppendLog(state, L"[INFO] Aman — aplikasi tidak crash saat menyentuh window Admin.");
        }
        return;
    }

    std::wostringstream capLog;
    capLog << L"[PASS] Capture OK | Latensi: " << FormatDouble(snapshot.captureLatencyMs)
           << L" ms | Tekstur: " << snapshot.textureWidth << L"x" << snapshot.textureHeight
           << L" | UV crop: (" << FormatDouble(snapshot.uvLeft, 3) << L","
           << FormatDouble(snapshot.uvTop, 3) << L")-("
           << FormatDouble(snapshot.uvRight, 3) << L","
           << FormatDouble(snapshot.uvBottom, 3) << L")";
    AppendLog(state, capLog.str());

    if (snapshot.borderlessAttempted || !snapshot.borderlessNote.empty()) {
        AppendLog(state, L"[INFO] Borderless: " + snapshot.borderlessNote);
    }

    const float dpiScale = static_cast<float>(GetDpiForWindow(state.mainHwnd)) / 96.0f;
    const RECT dockRect = ComputeMockDockRect(snapshot.frameBounds, dpiScale);

    // Simpan snapshot terakhir untuk uji Restore (Ctrl+Alt+R).
    state.lastTargetHwnd = targetHwnd;
    state.lastSnapshot = snapshot;
    state.lastDockRect = dockRect;

    bool minimizeIssued = false;
    windock::animation::AnimationRequest req{};
    req.frame = &state.lastSnapshot;
    req.targetDockRect = dockRect;
    req.style = style;
    req.reverse = false;
    req.durationMs = durationMs;
    req.onFirstFramePresented = [&]() {
        if (!triggeredByHook) {
            state.suppressedHookHwnd = targetHwnd;
            state.suppressedUntilTick = GetTickCount64() + 900;
            if (!IsIconic(targetHwnd)) {
                ShowWindow(targetHwnd, SW_MINIMIZE);
                minimizeIssued = true;
            }
        }
    };

    const auto stats = state.animator.Play(req);
    if (!stats.ok) {
        AppendLog(state, L"[FAIL] Animasi gagal: " + stats.errorMessage);
        return;
    }

    std::wostringstream animLog;
    animLog << L"[PASS] Animasi selesai | Frame: " << stats.framesRendered
            << L" | Durasi aktual: " << FormatDouble(stats.actualDurationMs) << L" ms"
            << L" | Avg FPS: " << FormatDouble(stats.averageFps);
    AppendLog(state, animLog.str());

    if (!triggeredByHook && minimizeIssued && elevated && !IsIconic(targetHwnd)) {
        AppendLog(state, L"[WARN] Window Admin menolak SW_MINIMIZE dari Standard User (UIPI). Aplikasi tetap aman.");
    }
    if (triggeredByHook) {
        AppendLog(state, L"[INFO] Catatan Hook: pada mode tombol _, amati apakah animasi Windows sempat mendahului overlay.");
    }
}

void RunControlledRestore(AppState& state) {
    if (state.isBusy) {
        return;
    }

    if (!state.lastTargetHwnd || !IsWindow(state.lastTargetHwnd)) {
        AppendLog(state, L"[WARN] Tidak ada window tersimpan untuk di-restore (atau window sudah ditutup). Tekan Ctrl+Alt+M dulu.");
        return;
    }
    if (!state.lastSnapshot.ok || !state.lastSnapshot.srv) {
        AppendLog(state, L"[WARN] Cache snapshot tidak tersedia.");
        return;
    }

    state.isBusy = true;
    struct BusyGuard {
        bool& flag;
        ~BusyGuard() { flag = false; }
    } busyGuard{ state.isBusy };

    const std::wstring title = GetWindowTitleSafe(state.lastTargetHwnd);
    const auto style = GetSelectedAnimationStyle(state);
    const double durationMs = GetSelectedDurationMs(state);

    AppendLog(state, L"--- Mulai Restore [HOTKEY/BTN] ---");
    AppendLog(state, L"Target: \"" + title + L"\" | Gaya: " + StyleName(style) +
        L" | Durasi target: " + FormatDouble(durationMs, 0) + L" ms");

    windock::animation::AnimationRequest req{};
    req.frame = &state.lastSnapshot;
    req.targetDockRect = state.lastDockRect;
    req.style = style;
    req.reverse = true;
    req.durationMs = durationMs;
    req.onLastFramePresented = [&]() {
        ShowWindow(state.lastTargetHwnd, SW_RESTORE);
        SetForegroundWindow(state.lastTargetHwnd);
    };

    const auto stats = state.animator.Play(req);
    if (!stats.ok) {
        AppendLog(state, L"[FAIL] Animasi Restore gagal: " + stats.errorMessage);
        return;
    }

    std::wostringstream animLog;
    animLog << L"[PASS] Restore selesai | Frame: " << stats.framesRendered
            << L" | Durasi aktual: " << FormatDouble(stats.actualDurationMs) << L" ms"
            << L" | Avg FPS: " << FormatDouble(stats.averageFps);
    AppendLog(state, animLog.str());
}

void CALLBACK WinEventProc(
    HWINEVENTHOOK,
    DWORD event,
    HWND hwnd,
    LONG idObject,
    LONG idChild,
    DWORD,
    DWORD) {
    if (!g_state || !g_state->mainHwnd) {
        return;
    }
    if (event != EVENT_SYSTEM_MINIMIZESTART || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) {
        return;
    }
    if (!hwnd) {
        return;
    }

    // Anti-loop agar minimize dari Ctrl+Alt+M tidak memicu ulang hook.
    if (hwnd == g_state->suppressedHookHwnd && GetTickCount64() <= g_state->suppressedUntilTick) {
        return;
    }

    PostMessageW(g_state->mainHwnd, WM_APP_HOOK_MINIMIZE, reinterpret_cast<WPARAM>(hwnd), 0);
}

void UpdateSystemAnimationCheckbox(AppState& state) {
    const bool disable = (SendMessageW(state.disableSysAnimCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (disable) {
        if (state.sysAnimGuard.SetEnabled(false)) {
            AppendLog(state, L"[INFO] Animasi minimize bawaan Windows dimatikan sementara (SPI_SETANIMATION=0, akan dipulihkan saat keluar).");
        } else {
            AppendLog(state, L"[WARN] Gagal memanggil SPI_SETANIMATION(0).");
        }
    } else {
        if (state.sysAnimGuard.RestoreOriginal()) {
            AppendLog(state, L"[INFO] Animasi minimize bawaan Windows dipulihkan ke nilai asli (" +
                std::to_wstring(state.sysAnimGuard.OriginalValue()) + L").");
        }
    }
}

void UpdateMinimizeHookCheckbox(AppState& state) {
    const bool enable = (SendMessageW(state.enableHookCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (enable) {
        if (!state.minStartHook) {
            state.minStartHook = SetWinEventHook(
                EVENT_SYSTEM_MINIMIZESTART,
                EVENT_SYSTEM_MINIMIZESTART,
                nullptr,
                WinEventProc,
                0,
                0,
                WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            if (state.minStartHook) {
                AppendLog(state, L"[INFO] Hook EVENT_SYSTEM_MINIMIZESTART aktif. Coba klik tombol '_' di titlebar window lain.");
            } else {
                AppendLog(state, L"[FAIL] SetWinEventHook gagal.");
                SendMessageW(state.enableHookCheck, BM_SETCHECK, BST_UNCHECKED, 0);
            }
        }
    } else if (state.minStartHook) {
        UnhookWinEvent(state.minStartHook);
        state.minStartHook = nullptr;
        AppendLog(state, L"[INFO] Hook EVENT_SYSTEM_MINIMIZESTART dimatikan.");
    }
}

void SetControlFont(HWND hwnd, HFONT font) {
    if (hwnd && font) {
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
}

int Px(int logical, float scale) {
    return static_cast<int>(std::lround(static_cast<float>(logical) * scale));
}

void CreateControls(HWND hwnd, AppState& state) {
    const UINT dpi = GetDpiForWindow(hwnd);
    const float s = static_cast<float>(dpi) / 96.0f;

    state.uiFont = CreateFontW(
        -Px(13, s), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    state.monoFont = CreateFontW(
        -Px(12, s), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    const int margin = Px(16, s);
    const int contentW = Px(688, s);

    HWND intro = CreateWindowExW(
        0, L"STATIC",
        L"Cara tes cepat:\r\n"
        L"1. Fokuskan window target (mis. Notepad, Chrome, VS Code).\r\n"
        L"2. Tekan Ctrl+Alt+M untuk Minimize Genie  |  Ctrl+Alt+R untuk Restore dari snapshot.\r\n"
        L"3. Coba mode '900 ms (Slow-Mo)' untuk memeriksa border kuning, crop tepi, dan kedipan.",
        WS_CHILD | WS_VISIBLE,
        margin, Px(12, s), contentW, Px(62, s),
        hwnd, nullptr, state.hInstance, nullptr);
    SetControlFont(intro, state.uiFont);

    const int row1Y = Px(82, s);
    const int labelH = Px(20, s);
    const int comboH = Px(200, s);
    const int colW = Px(220, s);
    const int gap = Px(14, s);

    HWND lblCap = CreateWindowExW(0, L"STATIC", L"Metode Capture:", WS_CHILD | WS_VISIBLE,
        margin, row1Y, colW, labelH, hwnd, nullptr, state.hInstance, nullptr);
    SetControlFont(lblCap, state.uiFont);
    state.captureCombo = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        margin, row1Y + Px(22, s), colW, comboH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlCaptureCombo)), state.hInstance, nullptr);
    SendMessageW(state.captureCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Windows.Graphics.Capture (WGC)"));
    SendMessageW(state.captureCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"PrintWindow (PW_RENDERFULLCONTENT)"));
    SendMessageW(state.captureCombo, CB_SETCURSEL, 0, 0);
    SetControlFont(state.captureCombo, state.uiFont);

    const int col2X = margin + colW + gap;
    HWND lblStyle = CreateWindowExW(0, L"STATIC", L"Gaya Animasi:", WS_CHILD | WS_VISIBLE,
        col2X, row1Y, colW, labelH, hwnd, nullptr, state.hInstance, nullptr);
    SetControlFont(lblStyle, state.uiFont);
    state.styleCombo = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        col2X, row1Y + Px(22, s), colW, comboH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlStyleCombo)), state.hInstance, nullptr);
    SendMessageW(state.styleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Genie (S-Curve Mesh)"));
    SendMessageW(state.styleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Scale + Fade"));
    SendMessageW(state.styleCombo, CB_SETCURSEL, 0, 0);
    SetControlFont(state.styleCombo, state.uiFont);

    const int col3X = col2X + colW + gap;
    HWND lblDur = CreateWindowExW(0, L"STATIC", L"Durasi:", WS_CHILD | WS_VISIBLE,
        col3X, row1Y, colW, labelH, hwnd, nullptr, state.hInstance, nullptr);
    SetControlFont(lblDur, state.uiFont);
    state.durationCombo = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        col3X, row1Y + Px(22, s), colW, comboH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlDurationCombo)), state.hInstance, nullptr);
    SendMessageW(state.durationCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"380 ms (Normal)"));
    SendMessageW(state.durationCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"550 ms (Sedang)"));
    SendMessageW(state.durationCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"900 ms (Slow-Mo Cek Artefak)"));
    SendMessageW(state.durationCombo, CB_SETCURSEL, 0, 0);
    SetControlFont(state.durationCombo, state.uiFont);

    state.disableSysAnimCheck = CreateWindowExW(
        0, L"BUTTON",
        L"Matikan animasi bawaan Windows sementara (SPI_SETANIMATION=0, otomatis kembali saat ditutup)",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        margin, Px(138, s), contentW, Px(24, s),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlDisableSysAnim)), state.hInstance, nullptr);
    SendMessageW(state.disableSysAnimCheck, BM_SETCHECK, BST_CHECKED, 0);
    SetControlFont(state.disableSysAnimCheck, state.uiFont);

    state.enableHookCheck = CreateWindowExW(
        0, L"BUTTON",
        L"Aktifkan Hook Minimize (EVENT_SYSTEM_MINIMIZESTART — untuk tes klik tombol '_' asli)",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        margin, Px(166, s), contentW, Px(24, s),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlEnableHook)), state.hInstance, nullptr);
    SetControlFont(state.enableHookCheck, state.uiFont);

    const int btnY = Px(200, s);
    const int btnH = Px(30, s);
    state.restoreBtn = CreateWindowExW(
        0, L"BUTTON", L"Restore Window Terakhir (Ctrl+Alt+R)",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        margin, btnY, Px(250, s), btnH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlRestoreBtn)), state.hInstance, nullptr);
    SetControlFont(state.restoreBtn, state.uiFont);

    state.openLogBtn = CreateWindowExW(
        0, L"BUTTON", L"Buka File Log",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        margin + Px(262, s), btnY, Px(120, s), btnH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlOpenLogBtn)), state.hInstance, nullptr);
    SetControlFont(state.openLogBtn, state.uiFont);

    state.clearLogBtn = CreateWindowExW(
        0, L"BUTTON", L"Bersihkan Tampilan Log",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        margin + Px(394, s), btnY, Px(160, s), btnH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlClearLogBtn)), state.hInstance, nullptr);
    SetControlFont(state.clearLogBtn, state.uiFont);

    HWND lblLog = CreateWindowExW(0, L"STATIC", L"Log Pengujian Real-Time (otomatis disimpan ke phase1_poc_report.log):",
        WS_CHILD | WS_VISIBLE,
        margin, Px(242, s), contentW, Px(18, s),
        hwnd, nullptr, state.hInstance, nullptr);
    SetControlFont(lblLog, state.uiFont);

    state.logEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
        margin, Px(264, s), contentW, Px(260, s),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlLogEdit)), state.hInstance, nullptr);
    SetControlFont(state.logEdit, state.monoFont);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!g_state && msg != WM_NCCREATE) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
    case WM_CREATE:
        CreateControls(hwnd, *g_state);
        return 0;

    case WM_HOTKEY:
        if (wParam == kHotkeyMinimizeId) {
            HWND fg = GetForegroundWindow();
            RunControlledMinimize(*g_state, fg, false);
        } else if (wParam == kHotkeyRestoreId) {
            RunControlledRestore(*g_state);
        }
        return 0;

    case WM_APP_HOOK_MINIMIZE: {
        auto* target = reinterpret_cast<HWND>(wParam);
        RunControlledMinimize(*g_state, target, true);
        return 0;
    }

    case WM_COMMAND: {
        const int ctrlId = LOWORD(wParam);
        if (ctrlId == kCtrlDisableSysAnim) {
            UpdateSystemAnimationCheckbox(*g_state);
        } else if (ctrlId == kCtrlEnableHook) {
            UpdateMinimizeHookCheckbox(*g_state);
        } else if (ctrlId == kCtrlRestoreBtn) {
            RunControlledRestore(*g_state);
        } else if (ctrlId == kCtrlOpenLogBtn) {
            ShellExecuteW(hwnd, L"open", g_state->logFilePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (ctrlId == kCtrlClearLogBtn) {
            g_state->logBuffer.clear();
            SetWindowTextW(g_state->logEdit, L"");
        }
        return 0;
    }

    case WM_DESTROY:
        if (g_state) {
            if (g_state->minStartHook) {
                UnhookWinEvent(g_state->minStartHook);
                g_state->minStartHook = nullptr;
            }
            UnregisterHotKey(hwnd, kHotkeyMinimizeId);
            UnregisterHotKey(hwnd, kHotkeyRestoreId);
            g_state->sysAnimGuard.RestoreOriginal();
            g_state->lastSnapshot = {};
            g_state->animator.Shutdown();
            AppendLog(*g_state, L"[INFO] PoC ditutup bersih. Animasi bawaan Windows telah dipulihkan.");
            if (g_state->uiFont) {
                DeleteObject(g_state->uiFont);
                g_state->uiFont = nullptr;
            }
            if (g_state->monoFont) {
                DeleteObject(g_state->monoFont);
                g_state->monoFont = nullptr;
            }
            g_state = nullptr;
        }
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    winrt::init_apartment(winrt::apartment_type::single_threaded);

    AppState state{};
    state.hInstance = hInstance;
    state.logFilePath = windock::core::GetExecutableDirectory() + L"\\phase1_poc_report.log";
    g_state = &state;

    // Bersihkan log lama di awal sesi agar laporan mudah dibaca saat dikirim balik.
    {
        std::ofstream reset(std::filesystem::path(state.logFilePath), std::ios::out | std::ios::trunc);
        (void)reset;
    }

    state.diagReport = windock::core::RunSystemDiagnostics(state.gfx);
    if (!state.diagReport.allCriticalPassed) {
        MessageBoxW(
            nullptr,
            L"Inisialisasi grafis kritis (D3D11/D2D/DirectComposition) gagal.",
            kMainTitle,
            MB_ICONERROR | MB_OK);
        return 1;
    }

    std::wstring initErr;
    if (!state.animator.Initialize(
            hInstance,
            state.gfx.d3dDevice.get(),
            state.gfx.d3dContext.get(),
            state.gfx.dxgiDevice.get(),
            state.gfx.dcompDevice.get(),
            initErr)) {
        MessageBoxW(nullptr, initErr.c_str(), kMainTitle, MB_ICONERROR | MB_OK);
        return 1;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kMainClassName;
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, L"Gagal mendaftarkan window class PoC.", kMainTitle, MB_ICONERROR | MB_OK);
        return 1;
    }

    const float scale = static_cast<float>(GetDpiForSystem()) / 96.0f;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT winRect{ 0, 0, Px(720, scale), Px(542, scale) };
    AdjustWindowRectEx(&winRect, style, FALSE, 0);

    const int winW = winRect.right - winRect.left;
    const int winH = winRect.bottom - winRect.top;
    const int posX = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - winW) / 2);
    const int posY = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - winH) / 2);

    state.mainHwnd = CreateWindowExW(
        0,
        kMainClassName,
        kMainTitle,
        style,
        posX,
        posY,
        winW,
        winH,
        nullptr,
        nullptr,
        hInstance,
        nullptr);
    if (!state.mainHwnd) {
        MessageBoxW(nullptr, L"Gagal membuat window panel PoC.", kMainTitle, MB_ICONERROR | MB_OK);
        return 1;
    }

    // Simpan nilai asli animasi Windows lalu terapkan default checkbox.
    state.sysAnimGuard.CaptureOriginal();

    AppendLog(state, L"=== WinDock Fase 1 PoC Animasi Genie Siap ===");
    AppendLog(state, L"Windows: " + state.diagReport.windowsVersion + L" | GPU: " + state.diagReport.gpuName);
    if (state.sysAnimGuard.HasOriginal()) {
        AppendLog(state, L"Nilai asli SPI_GETANIMATION (iMinAnimate): " +
            std::to_wstring(state.sysAnimGuard.OriginalValue()));
    }

    // Pasang global hotkey dengan MOD_NOREPEAT agar tidak memicu berulang saat tombol ditahan.
    const bool hkMinOk = RegisterHotKey(
        state.mainHwnd, kHotkeyMinimizeId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'M') != FALSE;
    const bool hkResOk = RegisterHotKey(
        state.mainHwnd, kHotkeyRestoreId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'R') != FALSE;

    AppendLog(state, hkMinOk
        ? L"[PASS] Hotkey Ctrl+Alt+M (Minimize Genie) terdaftar."
        : L"[WARN] Hotkey Ctrl+Alt+M gagal didaftarkan (mungkin bentrok dengan app lain).");
    AppendLog(state, hkResOk
        ? L"[PASS] Hotkey Ctrl+Alt+R (Restore) terdaftar."
        : L"[WARN] Hotkey Ctrl+Alt+R gagal didaftarkan (mungkin bentrok dengan app lain).");

    UpdateSystemAnimationCheckbox(state);

    ShowWindow(state.mainHwnd, nCmdShow);
    UpdateWindow(state.mainHwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return static_cast<int>(msg.wParam);
}
