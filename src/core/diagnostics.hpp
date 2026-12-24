#pragma once

// Urutan include ketat agar macro Win32 & COM tidak bentrok dengan C++/WinRT.
#include <windows.h>
#include <unknwn.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <winrt/base.h>

#include <string>
#include <vector>

namespace windock::core {

struct CheckItem {
    std::wstring name;
    std::wstring detail;
    bool passed = false;
    bool critical = true;
};

struct DiagnosticsReport {
    std::vector<CheckItem> items;
    bool allCriticalPassed = false;
    std::wstring windowsVersion;
    std::wstring gpuName;
};

struct GraphicsContext {
    winrt::com_ptr<ID3D11Device> d3dDevice;
    winrt::com_ptr<ID3D11DeviceContext> d3dContext;
    winrt::com_ptr<IDXGIDevice> dxgiDevice;
    winrt::com_ptr<ID2D1Factory1> d2dFactory;
    winrt::com_ptr<ID2D1Device> d2dDevice;
    winrt::com_ptr<ID2D1DeviceContext> d2dContext;
    winrt::com_ptr<IDCompositionDevice> dcompDevice;
};

DiagnosticsReport RunSystemDiagnostics(GraphicsContext& outGfx, bool preferLowMemoryWarp = false);

bool WriteDiagnosticsReportToFile(const DiagnosticsReport& report, const std::wstring& filePath);

std::wstring GetExecutableDirectory();

} // namespace windock::core
