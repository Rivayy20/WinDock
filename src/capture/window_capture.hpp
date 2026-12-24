#pragma once

// Urutan include ketat agar macro Win32 & COM tidak bentrok dengan C++/WinRT.
#include <windows.h>
#include <unknwn.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <winrt/base.h>

#include <string>

namespace windock::capture {

enum class CaptureMethod {
    Wgc,
    PrintWindow
};

struct CapturedFrame {
    winrt::com_ptr<ID3D11Texture2D> texture;
    winrt::com_ptr<ID3D11ShaderResourceView> srv;
    UINT textureWidth = 0;
    UINT textureHeight = 0;
    RECT windowRect{};
    RECT frameBounds{};
    float uvLeft = 0.0f;
    float uvTop = 0.0f;
    float uvRight = 1.0f;
    float uvBottom = 1.0f;
    bool isPremultipliedAlpha = true;
    CaptureMethod methodUsed = CaptureMethod::Wgc;
    double captureLatencyMs = 0.0;
    bool borderlessAttempted = false;
    bool borderlessCallSucceeded = false;
    std::wstring borderlessNote;
    std::wstring errorMessage;
    bool ok = false;
};

// Mengembalikan area visual window (tanpa shadow & invisible resize border Win11).
// Jika outRawWindowRect tidak null, GetWindowRect juga disimpan ke sana.
RECT GetVisibleWindowBounds(HWND hwnd, RECT* outRawWindowRect = nullptr);

// Mengambil 1 snapshot frame window target ke tekstur D3D11 di GPU.
// maxDimension = 0 mempertahankan resolusi penuh; > 0 memperkecil via box-average di CPU sebelum upload GPU.
CapturedFrame CaptureWindowSnapshot(
    HWND targetHwnd,
    ID3D11Device* d3dDevice,
    ID3D11DeviceContext* d3dContext,
    IDXGIDevice* dxgiDevice,
    CaptureMethod method,
    DWORD timeoutMs = 500,
    UINT maxDimension = 0);

} // namespace windock::capture
