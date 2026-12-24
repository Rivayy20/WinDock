#pragma once

#include <string>
#include <vector>

namespace windock::settings {

struct PinnedAppConfig {
    std::wstring id;
    std::wstring name;
    std::wstring exePath;
};

struct DockConfig {
    int version = 1;
    int iconSize = 48;
    bool magnificationEnabled = true;
    float magnificationScale = 1.6f;
    float magnificationRadius = 115.0f;
    bool autoHide = false;
    bool autoStart = false;
    bool windowPreviewEnabled = true;
    bool lowMemoryRenderer = true;
    bool statusWidgetEnabled = true;
    std::wstring theme = L"liquid_glass";
    bool animationsEnabled = true;
    std::wstring minimizeAnimationStyle = L"genie";
    bool openCloseAnimationsEnabled = true;
    std::wstring emergencyRestoreHotkey = L"Ctrl+Alt+Shift+R";
    std::vector<PinnedAppConfig> pinnedApps;
};

std::wstring NormalizeAppKey(const std::wstring& exePathOrId);
std::wstring NormalizeThemeId(const std::wstring& raw);
std::wstring NormalizeAnimationStyle(const std::wstring& raw);

DockConfig CreateDefaultConfig();

DockConfig LoadConfig(const std::wstring& filePath, bool& outCreatedDefault);

bool SaveConfig(const std::wstring& filePath, const DockConfig& config);

} // namespace windock::settings
