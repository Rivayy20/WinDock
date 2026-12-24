#include "settings/autostart.hpp"

#include <windows.h>

#include <cwctype>

namespace windock::settings {
namespace {

constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"WinDock";

} // namespace

std::wstring GetCurrentExecutablePath() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len == 0) {
            return {};
        }
        if (len < buffer.size()) {
            buffer.resize(len);
            return buffer;
        }
        buffer.resize(buffer.size() * 2);
    }
}

bool IsAutoStartEnabled() {
    DWORD type = 0;
    DWORD byteSize = 0;
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        kRunKeyPath,
        kRunValueName,
        RRF_RT_REG_SZ,
        &type,
        nullptr,
        &byteSize);
    return status == ERROR_SUCCESS && byteSize > sizeof(wchar_t);
}

bool SetAutoStartEnabled(bool enabled, std::wstring& outError) {
    outError.clear();

    HKEY hKey = nullptr;
    const LSTATUS openStatus = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        kRunKeyPath,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE | KEY_QUERY_VALUE,
        nullptr,
        &hKey,
        nullptr);
    if (openStatus != ERROR_SUCCESS || !hKey) {
        outError = L"Gagal membuka registry Auto-Start (kode " + std::to_wstring(openStatus) + L").";
        return false;
    }

    bool ok = false;
    if (enabled) {
        const std::wstring exePath = GetCurrentExecutablePath();
        if (exePath.empty()) {
            outError = L"Gagal membaca lokasi windock.exe saat ini.";
        } else {
            const std::wstring value = L"\"" + exePath + L"\"";
            const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
            const LSTATUS setStatus = RegSetValueExW(
                hKey,
                kRunValueName,
                0,
                REG_SZ,
                reinterpret_cast<const BYTE*>(value.c_str()),
                bytes);
            if (setStatus == ERROR_SUCCESS) {
                ok = true;
            } else {
                outError = L"Gagal menyimpan Auto-Start ke registry (kode " + std::to_wstring(setStatus) + L").";
            }
        }
    } else {
        const LSTATUS delStatus = RegDeleteValueW(hKey, kRunValueName);
        if (delStatus == ERROR_SUCCESS || delStatus == ERROR_FILE_NOT_FOUND) {
            ok = true;
        } else {
            outError = L"Gagal menghapus Auto-Start dari registry (kode " + std::to_wstring(delStatus) + L").";
        }
    }

    RegCloseKey(hKey);
    return ok;
}

} // namespace windock::settings
