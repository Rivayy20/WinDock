#include "core/diagnostics.hpp"
#include "dock/dock_window.hpp"
#include "settings/config.hpp"
#include "taskbar/taskbar_manager.hpp"

#include <fstream>
#include <string>

namespace {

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

void AppendStartupLogLine(const std::wstring& logPath, const std::wstring& line) {
    std::ofstream file(logPath, std::ios::out | std::ios::app | std::ios::binary);
    if (!file.is_open()) {
        return;
    }
    const std::string utf8 = WideToUtf8(line + L"\r\n");
    file.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
}

struct MutexGuard {
    HANDLE handle = nullptr;
    explicit MutexGuard(HANDLE h) : handle(h) {}
    ~MutexGuard() {
        if (handle) {
            CloseHandle(handle);
        }
    }
    MutexGuard(const MutexGuard&) = delete;
    MutexGuard& operator=(const MutexGuard&) = delete;
};

} // namespace

int WINAPI wWinMain(
    HINSTANCE hInstance,
    HINSTANCE,
    PWSTR,
    int) {
    // Pastikan hanya 1 instance WinDock yang berjalan agar taskbar & config tidak bentrok.
    MutexGuard singleInstance(CreateMutexW(nullptr, TRUE, L"Local\\WinDock_MainInstance_Mutex"));
    if (singleInstance.handle && GetLastError() == ERROR_ALREADY_EXISTS) {
        return 0;
    }

    winrt::init_apartment(winrt::apartment_type::single_threaded);

    const std::wstring exeDir = windock::core::GetExecutableDirectory();
    const std::wstring configPath = exeDir + L"\\config\\windock_config.json";
    bool createdDefaultConfig = false;
    const auto startupConfig = windock::settings::LoadConfig(configPath, createdDefaultConfig);

    windock::core::GraphicsContext gfx;
    const auto report = windock::core::RunSystemDiagnostics(gfx, startupConfig.lowMemoryRenderer);

    windock::core::WriteDiagnosticsReportToFile(report, exeDir + L"\\windock_startup.log");

    if (!report.allCriticalPassed) {
        MessageBoxW(
            nullptr,
            L"Inisialisasi grafis kritis (Direct3D 11 / Direct2D / DirectComposition) gagal.\n"
            L"Cek file windock_startup.log di sebelah windock.exe untuk detailnya.",
            L"WinDock",
            MB_ICONERROR | MB_OK);
        return 1;
    }

    // Aktifkan watchdog TERLEBIH DAHULU sebelum menyembunyikan taskbar asli Windows.
    windock::taskbar::TaskbarGuard taskbarGuard;
    const std::wstring watchdogPath = exeDir + L"\\windock-watchdog.exe";
    const std::wstring stateFilePath = exeDir + L"\\windock_recovery.state";
    std::wstring taskbarMessage;
    if (!taskbarGuard.EngageWithWatchdog(watchdogPath, stateFilePath, taskbarMessage)) {
        MessageBoxW(
            nullptr,
            taskbarMessage.c_str(),
            L"WinDock — Perlindungan Taskbar",
            MB_ICONWARNING | MB_OK);
    }

    windock::dock::DockWindow dock;
    std::wstring initError;
    if (!dock.Initialize(hInstance, gfx, configPath, &taskbarGuard, initError)) {
        taskbarGuard.RestoreNow();
        MessageBoxW(
            nullptr,
            (L"Gagal memulai WinDock:\n" + initError).c_str(),
            L"WinDock",
            MB_ICONERROR | MB_OK);
        return 1;
    }

    AppendStartupLogLine(
        exeDir + L"\\windock_startup.log",
        L"[INFO] Dock Presentation: " + dock.BackdropStatus());
    AppendStartupLogLine(
        exeDir + L"\\windock_startup.log",
        L"[INFO] Window Animator: " + dock.AnimatorStatus());

    const int exitCode = dock.RunMessageLoop();
    dock.Shutdown();
    taskbarGuard.RestoreNow();
    return exitCode;
}
