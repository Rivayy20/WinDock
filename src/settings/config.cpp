#include "settings/config.hpp"

#include <windows.h>
#include <unknwn.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace windock::settings {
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

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
        nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
        out.data(), needed);
    return out;
}

std::wstring ExpandEnvPath(const wchar_t* raw) {
    if (!raw) {
        return {};
    }
    const DWORD needed = ExpandEnvironmentStringsW(raw, nullptr, 0);
    if (needed == 0) {
        return raw;
    }
    std::wstring out(needed, L'\0');
    const DWORD written = ExpandEnvironmentStringsW(raw, out.data(), needed);
    if (written == 0) {
        return raw;
    }
    if (!out.empty() && out.back() == L'\0') {
        out.pop_back();
    }
    return out;
}

std::wstring EscapeJson(const std::wstring& input) {
    std::wstring out;
    out.reserve(input.size() + 8);
    for (wchar_t ch : input) {
        switch (ch) {
        case L'\"': out += L"\\\""; break;
        case L'\\': out += L"\\\\"; break;
        case L'\b': out += L"\\b"; break;
        case L'\f': out += L"\\f"; break;
        case L'\n': out += L"\\n"; break;
        case L'\r': out += L"\\r"; break;
        case L'\t': out += L"\\t"; break;
        default:
            if (ch < 0x20) {
                std::wostringstream hex;
                hex << L"\\u" << std::hex << std::setw(4) << std::setfill(L'0')
                    << static_cast<unsigned int>(ch);
                out += hex.str();
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    return out;
}

void TryAddPinnedIfExists(
    std::vector<PinnedAppConfig>& list,
    const wchar_t* name,
    const std::vector<std::wstring>& candidates) {
    for (const auto& candidate : candidates) {
        if (candidate.empty()) {
            continue;
        }
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec) && !ec) {
            list.push_back(PinnedAppConfig{
                NormalizeAppKey(candidate),
                name,
                candidate
            });
            return;
        }
    }
}

double GetJsonNumberOr(
    const winrt::Windows::Data::Json::JsonObject& obj,
    const wchar_t* key,
    double fallback) {
    if (!obj.HasKey(key)) {
        return fallback;
    }
    const auto val = obj.GetNamedValue(key);
    if (val.ValueType() == winrt::Windows::Data::Json::JsonValueType::Number) {
        return val.GetNumber();
    }
    return fallback;
}

bool GetJsonBoolOr(
    const winrt::Windows::Data::Json::JsonObject& obj,
    const wchar_t* key,
    bool fallback) {
    if (!obj.HasKey(key)) {
        return fallback;
    }
    const auto val = obj.GetNamedValue(key);
    if (val.ValueType() == winrt::Windows::Data::Json::JsonValueType::Boolean) {
        return val.GetBoolean();
    }
    return fallback;
}

std::wstring GetJsonStringOr(
    const winrt::Windows::Data::Json::JsonObject& obj,
    const wchar_t* key,
    const std::wstring& fallback) {
    if (!obj.HasKey(key)) {
        return fallback;
    }
    const auto val = obj.GetNamedValue(key);
    if (val.ValueType() == winrt::Windows::Data::Json::JsonValueType::String) {
        return std::wstring(val.GetString().c_str());
    }
    return fallback;
}

} // namespace

std::wstring NormalizeAppKey(const std::wstring& exePathOrId) {
    std::wstring key = exePathOrId;
    for (wchar_t& ch : key) {
        if (ch == L'/') {
            ch = L'\\';
        } else {
            ch = static_cast<wchar_t>(std::towlower(ch));
        }
    }
    return key;
}

std::wstring NormalizeThemeId(const std::wstring& raw) {
    std::wstring id = raw;
    for (wchar_t& ch : id) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    if (id == L"liquid_glass" ||
        id == L"clear_glass" ||
        id == L"frosted_light" ||
        id == L"frosted_dark" ||
        id == L"solid_dark") {
        return id;
    }
    return L"liquid_glass";
}

std::wstring NormalizeAnimationStyle(const std::wstring& raw) {
    std::wstring style = raw;
    for (wchar_t& ch : style) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return (style == L"scale") ? L"scale" : L"genie";
}

DockConfig CreateDefaultConfig() {
    DockConfig cfg{};

    TryAddPinnedIfExists(cfg.pinnedApps, L"File Explorer", {
        ExpandEnvPath(L"%SystemRoot%\\explorer.exe")
    });
    TryAddPinnedIfExists(cfg.pinnedApps, L"Notepad", {
        ExpandEnvPath(L"%SystemRoot%\\System32\\notepad.exe")
    });
    TryAddPinnedIfExists(cfg.pinnedApps, L"Google Chrome", {
        ExpandEnvPath(L"%ProgramFiles%\\Google\\Chrome\\Application\\chrome.exe"),
        ExpandEnvPath(L"%ProgramFiles(x86)%\\Google\\Chrome\\Application\\chrome.exe"),
        ExpandEnvPath(L"%LocalAppData%\\Google\\Chrome\\Application\\chrome.exe")
    });
    TryAddPinnedIfExists(cfg.pinnedApps, L"Microsoft Edge", {
        ExpandEnvPath(L"%ProgramFiles(x86)%\\Microsoft\\Edge\\Application\\msedge.exe"),
        ExpandEnvPath(L"%ProgramFiles%\\Microsoft\\Edge\\Application\\msedge.exe")
    });
    TryAddPinnedIfExists(cfg.pinnedApps, L"Visual Studio Code", {
        ExpandEnvPath(L"%LocalAppData%\\Programs\\Microsoft VS Code\\Code.exe"),
        ExpandEnvPath(L"%ProgramFiles%\\Microsoft VS Code\\Code.exe")
    });
    TryAddPinnedIfExists(cfg.pinnedApps, L"Terminal", {
        ExpandEnvPath(L"%LocalAppData%\\Microsoft\\WindowsApps\\wt.exe"),
        ExpandEnvPath(L"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe")
    });

    return cfg;
}

DockConfig LoadConfig(const std::wstring& filePath, bool& outCreatedDefault) {
    namespace wdj = winrt::Windows::Data::Json;
    outCreatedDefault = false;

    std::ifstream file(std::filesystem::path(filePath), std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        outCreatedDefault = true;
        DockConfig defaults = CreateDefaultConfig();
        SaveConfig(filePath, defaults);
        return defaults;
    }

    std::ostringstream buffer;
    buffer << file.rdbuf();
    std::string raw = buffer.str();
    // Hapus UTF-8 BOM jika user mengedit lewat Notepad lama.
    if (raw.size() >= 3 &&
        static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB &&
        static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.erase(0, 3);
    }

    const std::wstring wideJson = Utf8ToWide(raw);
    wdj::JsonObject root{ nullptr };
    try {
        if (!wdj::JsonObject::TryParse(wideJson, root) || !root) {
            outCreatedDefault = true;
            DockConfig defaults = CreateDefaultConfig();
            SaveConfig(filePath, defaults);
            return defaults;
        }

        DockConfig cfg{};
        cfg.version = static_cast<int>(GetJsonNumberOr(root, L"version", 1.0));

        if (root.HasKey(L"dock") &&
            root.GetNamedValue(L"dock").ValueType() == wdj::JsonValueType::Object) {
            const auto dock = root.GetNamedObject(L"dock");
            cfg.iconSize = std::clamp(static_cast<int>(GetJsonNumberOr(dock, L"iconSize", 48.0)), 24, 80);
            cfg.magnificationEnabled = GetJsonBoolOr(dock, L"magnificationEnabled", true);
            cfg.magnificationScale = std::clamp(
                static_cast<float>(GetJsonNumberOr(dock, L"magnificationScale", 1.6)), 1.0f, 2.2f);
            cfg.magnificationRadius = std::clamp(
                static_cast<float>(GetJsonNumberOr(dock, L"magnificationRadius", 115.0)), 60.0f, 300.0f);
            cfg.autoHide = GetJsonBoolOr(dock, L"autoHide", false);
            cfg.autoStart = GetJsonBoolOr(dock, L"autoStart", false);
            cfg.windowPreviewEnabled = GetJsonBoolOr(dock, L"windowPreviewEnabled", true);
            cfg.lowMemoryRenderer = GetJsonBoolOr(dock, L"lowMemoryRenderer", true);
            cfg.statusWidgetEnabled = GetJsonBoolOr(dock, L"statusWidgetEnabled", true);
            cfg.theme = NormalizeThemeId(GetJsonStringOr(dock, L"theme", L"liquid_glass"));
        }

        if (root.HasKey(L"animations") &&
            root.GetNamedValue(L"animations").ValueType() == wdj::JsonValueType::Object) {
            const auto anim = root.GetNamedObject(L"animations");
            cfg.animationsEnabled = GetJsonBoolOr(anim, L"enabled", true);
            cfg.minimizeAnimationStyle = NormalizeAnimationStyle(
                GetJsonStringOr(anim, L"minimizeStyle", L"genie"));
            cfg.openCloseAnimationsEnabled = GetJsonBoolOr(anim, L"openCloseEnabled", true);
        }

        if (root.HasKey(L"safety") &&
            root.GetNamedValue(L"safety").ValueType() == wdj::JsonValueType::Object) {
            const auto safety = root.GetNamedObject(L"safety");
            cfg.emergencyRestoreHotkey = GetJsonStringOr(
                safety, L"emergencyRestoreHotkey", L"Ctrl+Alt+Shift+R");
        }

        if (root.HasKey(L"pinnedApps") &&
            root.GetNamedValue(L"pinnedApps").ValueType() == wdj::JsonValueType::Array) {
            const auto arr = root.GetNamedArray(L"pinnedApps");
            for (const auto& entry : arr) {
                if (entry.ValueType() != wdj::JsonValueType::Object) {
                    continue;
                }
                const auto itemObj = entry.GetObject();
                const std::wstring exePath = GetJsonStringOr(itemObj, L"exePath", L"");
                if (exePath.empty()) {
                    continue;
                }
                std::wstring id = GetJsonStringOr(itemObj, L"id", L"");
                if (id.empty()) {
                    id = NormalizeAppKey(exePath);
                } else {
                    id = NormalizeAppKey(id);
                }
                std::wstring name = GetJsonStringOr(itemObj, L"name", L"");
                if (name.empty()) {
                    name = std::filesystem::path(exePath).stem().wstring();
                }
                cfg.pinnedApps.push_back(PinnedAppConfig{ id, name, exePath });
            }
        }

        return cfg;
    } catch (const winrt::hresult_error&) {
        outCreatedDefault = true;
        DockConfig defaults = CreateDefaultConfig();
        SaveConfig(filePath, defaults);
        return defaults;
    }
}

bool SaveConfig(const std::wstring& filePath, const DockConfig& config) {
    const std::filesystem::path path(filePath);
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::wostringstream oss;
    oss << L"{\n";
    oss << L"  \"version\": " << config.version << L",\n";
    oss << L"  \"dock\": {\n";
    oss << L"    \"iconSize\": " << config.iconSize << L",\n";
    oss << L"    \"magnificationEnabled\": " << (config.magnificationEnabled ? L"true" : L"false") << L",\n";
    oss << L"    \"magnificationScale\": " << std::fixed << std::setprecision(2) << config.magnificationScale << L",\n";
    oss << L"    \"magnificationRadius\": " << std::fixed << std::setprecision(1) << config.magnificationRadius << L",\n";
    oss << L"    \"autoHide\": " << (config.autoHide ? L"true" : L"false") << L",\n";
    oss << L"    \"autoStart\": " << (config.autoStart ? L"true" : L"false") << L",\n";
    oss << L"    \"windowPreviewEnabled\": " << (config.windowPreviewEnabled ? L"true" : L"false") << L",\n";
    oss << L"    \"lowMemoryRenderer\": " << (config.lowMemoryRenderer ? L"true" : L"false") << L",\n";
    oss << L"    \"statusWidgetEnabled\": " << (config.statusWidgetEnabled ? L"true" : L"false") << L",\n";
    oss << L"    \"theme\": \"" << EscapeJson(NormalizeThemeId(config.theme)) << L"\"\n";
    oss << L"  },\n";
    oss << L"  \"animations\": {\n";
    oss << L"    \"enabled\": " << (config.animationsEnabled ? L"true" : L"false") << L",\n";
    oss << L"    \"minimizeStyle\": \"" << EscapeJson(NormalizeAnimationStyle(config.minimizeAnimationStyle)) << L"\",\n";
    oss << L"    \"openCloseEnabled\": " << (config.openCloseAnimationsEnabled ? L"true" : L"false") << L"\n";
    oss << L"  },\n";
    oss << L"  \"safety\": {\n";
    oss << L"    \"emergencyRestoreHotkey\": \"" << EscapeJson(config.emergencyRestoreHotkey) << L"\"\n";
    oss << L"  },\n";
    oss << L"  \"pinnedApps\": [";

    if (!config.pinnedApps.empty()) {
        oss << L"\n";
        for (std::size_t i = 0; i < config.pinnedApps.size(); ++i) {
            const auto& app = config.pinnedApps[i];
            oss << L"    {\n";
            oss << L"      \"id\": \"" << EscapeJson(app.id) << L"\",\n";
            oss << L"      \"name\": \"" << EscapeJson(app.name) << L"\",\n";
            oss << L"      \"exePath\": \"" << EscapeJson(app.exePath) << L"\"\n";
            oss << L"    }";
            if (i + 1 < config.pinnedApps.size()) {
                oss << L",";
            }
            oss << L"\n";
        }
        oss << L"  ]\n";
    } else {
        oss << L"]\n";
    }
    oss << L"}\n";

    std::ofstream file(path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!file.is_open()) {
        return false;
    }
    const std::string utf8 = WideToUtf8(oss.str());
    file.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    return file.good();
}

} // namespace windock::settings
