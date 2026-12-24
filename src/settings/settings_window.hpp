#pragma once

#include "settings/config.hpp"

#include <windows.h>

#include <cstddef>
#include <functional>
#include <string>

namespace windock::settings {

struct RuntimeStats {
    double privateMb = 0.0;
    double workingSetMb = 0.0;
    std::size_t cachedSnapshots = 0;
    std::wstring presentationMode;
};

class SettingsWindow {
public:
    SettingsWindow() = default;
    ~SettingsWindow();

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    void Show(
        HINSTANCE hInstance,
        HWND ownerHwnd,
        const DockConfig& currentConfig,
        std::function<void(const DockConfig&, bool immediateSave)> onConfigChanged,
        std::function<void()> onOpenJson,
        std::function<RuntimeStats()> onQueryStats);

    void SyncConfig(const DockConfig& config);
    void Shutdown();

    bool IsOpen() const noexcept { return m_hwnd != nullptr && IsWindow(m_hwnd); }
    HWND Hwnd() const noexcept { return m_hwnd; }

private:
    void BuildControls();
    void ApplyFontRecursive(HWND hwnd);
    void PopulateControlsFromConfig(const DockConfig& cfg);
    void UpdateValueLabels();
    void UpdateMagnificationControlsEnabled();
    void RefreshStatsLabel();
    void EmitConfigChange(bool immediateSave);

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_hInstance = nullptr;
    HWND m_hwnd = nullptr;
    HFONT m_font = nullptr;
    HFONT m_boldFont = nullptr;
    bool m_classRegistered = false;
    bool m_suppressEvents = false;
    UINT m_dpi = 96;

    DockConfig m_config{};
    std::function<void(const DockConfig&, bool immediateSave)> m_onConfigChanged;
    std::function<void()> m_onOpenJson;
    std::function<RuntimeStats()> m_onQueryStats;

    // Kontrol UI native Win32 (dilepas otomatis saat WM_DESTROY -> 0 KB saat ditutup).
    HWND m_iconSizeSlider = nullptr;
    HWND m_iconSizeValue = nullptr;
    HWND m_themeCombo = nullptr;
    HWND m_autoHideCheck = nullptr;
    HWND m_previewCheck = nullptr;
    HWND m_statusWidgetCheck = nullptr;

    HWND m_magEnableCheck = nullptr;
    HWND m_magScaleSlider = nullptr;
    HWND m_magScaleValue = nullptr;
    HWND m_magRadiusSlider = nullptr;
    HWND m_magRadiusValue = nullptr;

    HWND m_animEnableCheck = nullptr;
    HWND m_animStyleCombo = nullptr;
    HWND m_openCloseCheck = nullptr;
    HWND m_autoStartCheck = nullptr;
    HWND m_lowMemoryCheck = nullptr;

    HWND m_statsLabel = nullptr;
    HWND m_btnRefreshStats = nullptr;
    HWND m_btnReset = nullptr;
    HWND m_btnOpenJson = nullptr;
    HWND m_btnClose = nullptr;
};

} // namespace windock::settings
