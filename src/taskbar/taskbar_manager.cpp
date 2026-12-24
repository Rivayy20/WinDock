#include "taskbar/taskbar_manager.hpp"

#include <shellapi.h>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace windock::taskbar {
namespace {

std::atomic<TaskbarGuard*> s_activeGuard{ nullptr };

void SetSecondaryTaskbarsVisibility(int showCmd) {
    HWND sec = nullptr;
    while ((sec = FindWindowExW(nullptr, sec, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        ShowWindow(sec, showCmd);
    }
}

void ShowAndRedrawPrimaryTaskbar(HWND tray, int showCmd) {
    if (!tray) {
        return;
    }
    ShowWindow(tray, showCmd);
    RedrawWindow(
        tray, nullptr, nullptr,
        RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
}

} // namespace

TaskbarOriginalState CaptureOriginalTaskbarState() {
    TaskbarOriginalState state{};

    // Hanya dibaca untuk informasi; kita TIDAK mengubah setting auto-hide Windows
    // agar tidak pernah nyangkut di Windows 11 bila proses dihentikan paksa.
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    const UINT_PTR appBarState = SHAppBarMessage(ABM_GETSTATE, &abd);
    state.origAutoHide = ((appBarState & ABS_AUTOHIDE) != 0);

    ANIMATIONINFO ai{};
    ai.cbSize = sizeof(ai);
    if (SystemParametersInfoW(SPI_GETANIMATION, sizeof(ai), &ai, 0)) {
        state.origMinAnimate = ai.iMinAnimate;
    } else {
        state.origMinAnimate = 1;
    }

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &state.origWorkArea, 0);
    state.captured = true;
    return state;
}

bool HideTaskbarWindowsOnly() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (tray) {
        ShowWindow(tray, SW_HIDE);
    }
    SetSecondaryTaskbarsVisibility(SW_HIDE);
    return tray != nullptr;
}

bool HideSystemTaskbar(const TaskbarOriginalState&) {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) {
        return false;
    }

    // 1. Sembunyikan taskbar tanpa mengaktifkan mode "Automatically hide the taskbar".
    HideTaskbarWindowsOnly();

    // 2. Perluas work area sesi ini hingga penuh seukuran monitor agar window maximize
    //    tidak menyisakan celah kosong di bawah (tanpa menulis permanen ke registry).
    HMONITOR monitor = MonitorFromWindow(tray, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(monitor, &mi)) {
        RECT fullRect = mi.rcMonitor;
        SystemParametersInfoW(SPI_SETWORKAREA, 0, &fullRect, SPIF_SENDCHANGE);
    }

    return true;
}

bool RestoreSystemTaskbar(const TaskbarOriginalState& origState) {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    ShowAndRedrawPrimaryTaskbar(tray, SW_SHOW);
    SetSecondaryTaskbarsVisibility(SW_SHOW);

    // Pulihkan area kerja desktop persis ke ukuran sebelum taskbar disembunyikan.
    RECT restoreWork{};
    bool hasRestoreWork = false;
    if (origState.captured &&
        origState.origWorkArea.right > origState.origWorkArea.left &&
        origState.origWorkArea.bottom > origState.origWorkArea.top) {
        restoreWork = origState.origWorkArea;
        hasRestoreWork = true;
    } else if (tray) {
        // Fallback aman untuk mode manual --restore-now tanpa state file.
        HMONITOR monitor = MonitorFromWindow(tray, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        RECT trayRect{};
        if (GetMonitorInfoW(monitor, &mi) && GetWindowRect(tray, &trayRect)) {
            restoreWork = mi.rcMonitor;
            const LONG trayH = trayRect.bottom - trayRect.top;
            if (trayH > 0 && trayH < (mi.rcMonitor.bottom - mi.rcMonitor.top) / 2 &&
                trayRect.top >= mi.rcMonitor.bottom - trayH - 16) {
                restoreWork.bottom = mi.rcMonitor.bottom - trayH;
                hasRestoreWork = true;
            }
        }
    }

    if (hasRestoreWork) {
        SystemParametersInfoW(SPI_SETWORKAREA, 0, &restoreWork, SPIF_SENDCHANGE);
    }

    // Kembalikan pengaturan animasi minimize/restore Windows jika berbeda dari nilai awal.
    ANIMATIONINFO currentAi{};
    currentAi.cbSize = sizeof(currentAi);
    if (SystemParametersInfoW(SPI_GETANIMATION, sizeof(currentAi), &currentAi, 0)) {
        if (currentAi.iMinAnimate != origState.origMinAnimate) {
            currentAi.iMinAnimate = origState.origMinAnimate;
            SystemParametersInfoW(SPI_SETANIMATION, sizeof(currentAi), &currentAi, SPIF_SENDCHANGE);
        }
    }

    return tray != nullptr;
}

bool SaveRecoveryStateFile(const std::wstring& path, const TaskbarOriginalState& state) {
    std::ofstream file(std::filesystem::path(path), std::ios::out | std::ios::trunc | std::ios::binary);
    if (!file.is_open()) {
        return false;
    }

    std::ostringstream oss;
    oss << "captured=" << (state.captured ? 1 : 0) << "\n";
    oss << "origAutoHide=" << (state.origAutoHide ? 1 : 0) << "\n";
    oss << "origMinAnimate=" << state.origMinAnimate << "\n";
    oss << "workLeft=" << state.origWorkArea.left << "\n";
    oss << "workTop=" << state.origWorkArea.top << "\n";
    oss << "workRight=" << state.origWorkArea.right << "\n";
    oss << "workBottom=" << state.origWorkArea.bottom << "\n";

    const std::string data = oss.str();
    file.write(data.data(), static_cast<std::streamsize>(data.size()));
    return file.good();
}

bool LoadRecoveryStateFile(const std::wstring& path, TaskbarOriginalState& outState) {
    std::ifstream file(std::filesystem::path(path), std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return false;
    }

    TaskbarOriginalState parsed{};
    std::string line;
    bool hasAny = false;
    while (std::getline(file, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1);
        try {
            if (key == "captured") {
                parsed.captured = (std::stoi(val) != 0);
                hasAny = true;
            } else if (key == "origAutoHide") {
                parsed.origAutoHide = (std::stoi(val) != 0);
                hasAny = true;
            } else if (key == "origMinAnimate") {
                parsed.origMinAnimate = std::stoi(val);
                hasAny = true;
            } else if (key == "workLeft") {
                parsed.origWorkArea.left = std::stol(val);
            } else if (key == "workTop") {
                parsed.origWorkArea.top = std::stol(val);
            } else if (key == "workRight") {
                parsed.origWorkArea.right = std::stol(val);
            } else if (key == "workBottom") {
                parsed.origWorkArea.bottom = std::stol(val);
            }
        } catch (...) {
        }
    }

    if (!hasAny) {
        return false;
    }
    outState = parsed;
    return true;
}

void DeleteRecoveryStateFile(const std::wstring& path) {
    if (path.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(path), ec);
}

TaskbarGuard::~TaskbarGuard() {
    RestoreNow();
}

LONG WINAPI TaskbarGuard::UnhandledCrashFilter(EXCEPTION_POINTERS*) {
    TaskbarGuard* guard = s_activeGuard.load();
    if (guard) {
        RestoreSystemTaskbar(guard->m_origState);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

bool TaskbarGuard::EngageWithWatchdog(
    const std::wstring& watchdogExePath,
    const std::wstring& stateFilePath,
    std::wstring& outMessage) {
    if (m_hidden.load()) {
        return true;
    }

    std::error_code ec;
    if (watchdogExePath.empty() || !std::filesystem::exists(watchdogExePath, ec) || ec) {
        outMessage = L"windock-watchdog.exe tidak ditemukan di sebelah windock.exe.\n"
                     L"Demi keamanan, taskbar asli Windows tidak disembunyikan.";
        return false;
    }

    m_origState = CaptureOriginalTaskbarState();
    m_stateFilePath = stateFilePath;
    m_restored.store(false);
    m_tempVisible.store(false);

    if (!SaveRecoveryStateFile(m_stateFilePath, m_origState)) {
        outMessage = L"Gagal menulis file recovery state taskbar.\n"
                     L"Demi keamanan, taskbar asli Windows tidak disembunyikan.";
        return false;
    }

    const DWORD selfPid = GetCurrentProcessId();
    std::wostringstream cmd;
    cmd << L"\"" << watchdogExePath << L"\""
        << L" --parent-pid " << selfPid
        << L" --orig-autohide " << (m_origState.origAutoHide ? 1 : 0)
        << L" --orig-minanimate " << m_origState.origMinAnimate
        << L" --workarea "
        << m_origState.origWorkArea.left << L","
        << m_origState.origWorkArea.top << L","
        << m_origState.origWorkArea.right << L","
        << m_origState.origWorkArea.bottom
        << L" --state-file \"" << m_stateFilePath << L"\"";

    std::wstring cmdLine = cmd.str();

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessW(
        watchdogExePath.c_str(),
        cmdLine.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);
    if (!started) {
        DeleteRecoveryStateFile(m_stateFilePath);
        outMessage = L"Gagal menjalankan windock-watchdog.exe.\n"
                     L"Demi keamanan, taskbar asli Windows tidak disembunyikan.";
        return false;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    // Pasang crash handler internal sebagai lapis pengaman ke-2 selain watchdog.
    s_activeGuard.store(this);
    m_prevCrashFilter = SetUnhandledExceptionFilter(UnhandledCrashFilter);

    if (!HideSystemTaskbar(m_origState)) {
        outMessage = L"Watchdog aktif, tetapi Shell_TrayWnd tidak ditemukan saat ini.";
        return false;
    }

    m_hidden.store(true);
    outMessage = L"Taskbar asli disembunyikan (tanpa mengubah auto-hide Windows).";
    return true;
}

void TaskbarGuard::EnforceHiddenIfNeeded() {
    if (m_hidden.load() && !m_restored.load() && !m_tempVisible.load()) {
        HideTaskbarWindowsOnly();
    }
}

void TaskbarGuard::SetTemporarilyVisible(bool visible) {
    if (!m_hidden.load() || m_restored.load()) {
        return;
    }
    m_tempVisible.store(visible);
    if (visible) {
        // Munculkan taskbar sementara saat Start Menu / Search / Quick Settings aktif
        // tanpa mengubah work area supaya jendela aplikasi di belakang tidak melompat.
        HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
        ShowAndRedrawPrimaryTaskbar(tray, SW_SHOWNOACTIVATE);
    } else {
        HideTaskbarWindowsOnly();
    }
}

void TaskbarGuard::SetNativeMinimizeAnimationDisabled(bool disabled) {
    if (!m_origState.captured || m_restored.load()) {
        return;
    }

    ANIMATIONINFO ai{};
    ai.cbSize = sizeof(ai);
    if (disabled && m_hidden.load()) {
        ai.iMinAnimate = 0;
        SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, SPIF_SENDCHANGE);
    } else if (!disabled) {
        ai.iMinAnimate = m_origState.origMinAnimate;
        SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, SPIF_SENDCHANGE);
    }
}

void TaskbarGuard::RestoreNow() {
    bool expected = false;
    if (!m_restored.compare_exchange_strong(expected, true)) {
        return;
    }

    m_tempVisible.store(false);
    if (m_hidden.load()) {
        RestoreSystemTaskbar(m_origState);
        m_hidden.store(false);
    }

    DeleteRecoveryStateFile(m_stateFilePath);

    if (s_activeGuard.load() == this) {
        SetUnhandledExceptionFilter(m_prevCrashFilter);
        m_prevCrashFilter = nullptr;
        s_activeGuard.store(nullptr);
    }
}

} // namespace windock::taskbar
