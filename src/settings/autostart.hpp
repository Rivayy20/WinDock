#pragma once

#include <string>

namespace windock::settings {

std::wstring GetCurrentExecutablePath();

// Membaca status auto-start WinDock pada HKCU\Software\Microsoft\Windows\CurrentVersion\Run.
bool IsAutoStartEnabled();

// Menyalakan atau mematikan auto-start WinDock untuk user saat ini (tanpa hak Admin).
bool SetAutoStartEnabled(bool enabled, std::wstring& outError);

} // namespace windock::settings
