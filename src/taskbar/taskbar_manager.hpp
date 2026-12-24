#pragma once

#include <windows.h>

#include <atomic>
#include <string>

namespace windock::taskbar {

struct TaskbarOriginalState {
    bool captured = false;
    bool origAutoHide = false;
    int origMinAnimate = 1;
    RECT origWorkArea{};
};

TaskbarOriginalState CaptureOriginalTaskbarState();

bool HideTaskbarWindowsOnly();
bool HideSystemTaskbar(const TaskbarOriginalState& origState);
bool RestoreSystemTaskbar(const TaskbarOriginalState& origState);

bool SaveRecoveryStateFile(const std::wstring& path, const TaskbarOriginalState& state);
bool LoadRecoveryStateFile(const std::wstring& path, TaskbarOriginalState& outState);
void DeleteRecoveryStateFile(const std::wstring& path);

class TaskbarGuard {
public:
    TaskbarGuard() = default;
    ~TaskbarGuard();

    TaskbarGuard(const TaskbarGuard&) = delete;
    TaskbarGuard& operator=(const TaskbarGuard&) = delete;

    // Menjalankan windock-watchdog.exe terlebih dahulu.
    // Jika watchdog gagal dijalankan, taskbar TIDAK akan disembunyikan demi keamanan.
    bool EngageWithWatchdog(
        const std::wstring& watchdogExePath,
        const std::wstring& stateFilePath,
        std::wstring& outMessage);

    void EnforceHiddenIfNeeded();
    void SetTemporarilyVisible(bool visible);
    void SetNativeMinimizeAnimationDisabled(bool disabled);
    void RestoreNow();

    bool IsTaskbarHidden() const noexcept { return m_hidden.load(); }
    bool IsTemporarilyVisible() const noexcept { return m_tempVisible.load(); }
    const TaskbarOriginalState& OriginalState() const noexcept { return m_origState; }

private:
    static LONG WINAPI UnhandledCrashFilter(EXCEPTION_POINTERS* exceptionInfo);

    TaskbarOriginalState m_origState{};
    std::wstring m_stateFilePath;
    std::atomic_bool m_hidden{ false };
    std::atomic_bool m_tempVisible{ false };
    std::atomic_bool m_restored{ false };
    LPTOP_LEVEL_EXCEPTION_FILTER m_prevCrashFilter = nullptr;
};

} // namespace windock::taskbar
