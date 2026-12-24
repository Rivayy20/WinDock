#include "capture/window_capture.hpp"

#include <dwmapi.h>
#include <inspectable.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <memory>
#include <sstream>
#include <vector>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace windock::capture {
namespace {

std::wstring FormatHResult(HRESULT hr) {
    std::wostringstream oss;
    oss << L"0x" << std::uppercase << std::hex << std::setw(8) << std::setfill(L'0')
        << static_cast<unsigned long>(hr);
    return oss.str();
}

double QpcElapsedMs(LARGE_INTEGER start, LARGE_INTEGER end, LARGE_INTEGER freq) {
    if (freq.QuadPart <= 0) {
        return 0.0;
    }
    return static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 /
           static_cast<double>(freq.QuadPart);
}

void ComputeCropUv(
    UINT texW,
    UINT texH,
    const RECT& winRect,
    const RECT& frameBounds,
    CapturedFrame& out) {
    out.uvLeft = 0.0f;
    out.uvTop = 0.0f;
    out.uvRight = 1.0f;
    out.uvBottom = 1.0f;

    if (texW == 0 || texH == 0) {
        return;
    }

    const LONG winW = winRect.right - winRect.left;
    const LONG winH = winRect.bottom - winRect.top;
    const LONG frameW = frameBounds.right - frameBounds.left;
    const LONG frameH = frameBounds.bottom - frameBounds.top;

    if (frameW <= 0 || frameH <= 0) {
        return;
    }

    // Jika tekstur memiliki margin invisible resize border Windows 11, potong via koordinat UV.
    const bool hasExtraBorderX = (winW > frameW) && (static_cast<LONG>(texW) >= winW - 2);
    const bool hasExtraBorderY = (winH > frameH) && (static_cast<LONG>(texH) >= winH - 2);

    if (hasExtraBorderX || hasExtraBorderY) {
        const LONG cropL = std::max(0L, frameBounds.left - winRect.left);
        const LONG cropT = std::max(0L, frameBounds.top - winRect.top);
        const LONG cropR = std::min(static_cast<LONG>(texW), cropL + frameW);
        const LONG cropB = std::min(static_cast<LONG>(texH), cropT + frameH);

        if (cropR > cropL && cropB > cropT) {
            out.uvLeft = static_cast<float>(cropL) / static_cast<float>(texW);
            out.uvTop = static_cast<float>(cropT) / static_cast<float>(texH);
            out.uvRight = static_cast<float>(cropR) / static_cast<float>(texW);
            out.uvBottom = static_cast<float>(cropB) / static_cast<float>(texH);
        }
    }
}

struct SignalEvent {
    HANDLE handle = nullptr;
    SignalEvent() : handle(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~SignalEvent() {
        if (handle) {
            CloseHandle(handle);
        }
    }
    SignalEvent(const SignalEvent&) = delete;
    SignalEvent& operator=(const SignalEvent&) = delete;
};

struct ScreenDcGuard {
    HDC hdc = nullptr;
    explicit ScreenDcGuard(HDC dc) : hdc(dc) {}
    ~ScreenDcGuard() {
        if (hdc) {
            ReleaseDC(nullptr, hdc);
        }
    }
    ScreenDcGuard(const ScreenDcGuard&) = delete;
    ScreenDcGuard& operator=(const ScreenDcGuard&) = delete;
};

struct MemDcGuard {
    HDC hdc = nullptr;
    explicit MemDcGuard(HDC dc) : hdc(dc) {}
    ~MemDcGuard() {
        if (hdc) {
            DeleteDC(hdc);
        }
    }
    MemDcGuard(const MemDcGuard&) = delete;
    MemDcGuard& operator=(const MemDcGuard&) = delete;
};

struct BitmapGuard {
    HBITMAP bmp = nullptr;
    explicit BitmapGuard(HBITMAP b) : bmp(b) {}
    ~BitmapGuard() {
        if (bmp) {
            DeleteObject(bmp);
        }
    }
    BitmapGuard(const BitmapGuard&) = delete;
    BitmapGuard& operator=(const BitmapGuard&) = delete;
};

CapturedFrame CaptureViaWgc(
    HWND targetHwnd,
    ID3D11Device* d3dDevice,
    ID3D11DeviceContext* d3dContext,
    IDXGIDevice* dxgiDevice,
    DWORD timeoutMs) {
    namespace wgc = winrt::Windows::Graphics::Capture;
    namespace wgd = winrt::Windows::Graphics::DirectX;
    namespace wgd3d = winrt::Windows::Graphics::DirectX::Direct3D11;

    CapturedFrame result{};
    result.methodUsed = CaptureMethod::Wgc;
    result.isPremultipliedAlpha = true;
    result.frameBounds = GetVisibleWindowBounds(targetHwnd, &result.windowRect);

    LARGE_INTEGER freq{};
    LARGE_INTEGER start{};
    LARGE_INTEGER end{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);

    wgc::Direct3D11CaptureFramePool framePool{nullptr};
    wgc::GraphicsCaptureSession session{nullptr};
    winrt::event_token frameToken{};
    bool hasToken = false;

    auto cleanup = [&]() {
        if (framePool && hasToken) {
            try {
                framePool.FrameArrived(frameToken);
            } catch (...) {
            }
            hasToken = false;
        }
        if (session) {
            try {
                session.Close();
            } catch (...) {
            }
            session = nullptr;
        }
        if (framePool) {
            try {
                framePool.Close();
            } catch (...) {
            }
            framePool = nullptr;
        }
    };

    try {
        if (!wgc::GraphicsCaptureSession::IsSupported()) {
            result.errorMessage = L"Windows.Graphics.Capture tidak didukung oleh OS ini.";
            return result;
        }

        // Bungkus IDXGIDevice native ke IDirect3DDevice WinRT.
        wgd3d::IDirect3DDevice winrtDevice{nullptr};
        const HRESULT wrapHr = CreateDirect3D11DeviceFromDXGIDevice(
            dxgiDevice,
            reinterpret_cast<::IInspectable**>(winrt::put_abi(winrtDevice)));
        if (FAILED(wrapHr) || !winrtDevice) {
            result.errorMessage = L"Gagal membungkus IDXGIDevice ke IDirect3DDevice (" + FormatHResult(wrapHr) + L").";
            return result;
        }

        // Buat GraphicsCaptureItem dari HWND target.
        auto interopFactory = winrt::get_activation_factory<
            wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        wgc::GraphicsCaptureItem item{nullptr};
        const HRESULT itemHr = interopFactory->CreateForWindow(
            targetHwnd,
            winrt::guid_of<wgc::GraphicsCaptureItem>(),
            winrt::put_abi(item));
        if (FAILED(itemHr) || !item) {
            if (itemHr == E_ACCESSDENIED) {
                result.errorMessage = L"Akses ditolak (E_ACCESSDENIED) — kemungkinan window milik proses Admin (UIPI) atau dilindungi DRM.";
            } else {
                result.errorMessage = L"CreateForWindow gagal (" + FormatHResult(itemHr) + L").";
            }
            return result;
        }

        const winrt::Windows::Graphics::SizeInt32 itemSize = item.Size();
        if (itemSize.Width <= 0 || itemSize.Height <= 0) {
            result.errorMessage = L"Ukuran GraphicsCaptureItem tidak valid (0 atau negatif).";
            return result;
        }

        // CreateFreeThreaded memanggil FrameArrived di worker thread internal (tanpa DispatcherQueue).
        framePool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
            winrtDevice,
            wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized,
            2,
            itemSize);
        session = framePool.CreateCaptureSession(item);

        // Matikan cursor di snapshot agar ikon mouse tidak ikut terekam dalam animasi genie.
        if (winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
                L"Windows.Graphics.Capture.GraphicsCaptureSession",
                L"IsCursorCaptureEnabled")) {
            try {
                session.IsCursorCaptureEnabled(false);
            } catch (const winrt::hresult_error&) {
            }
        }

        // Uji borderless capture untuk unpackaged Win32 .exe (risiko utama Fase 1).
        if (winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
                L"Windows.Graphics.Capture.GraphicsCaptureSession",
                L"IsBorderRequired")) {
            result.borderlessAttempted = true;
            try {
                session.IsBorderRequired(false);
                result.borderlessCallSucceeded = true;
                result.borderlessNote =
                    L"IsBorderRequired(false) sukses dipanggil (cek visual apakah border kuning muncul)";
            } catch (const winrt::hresult_error& ex) {
                result.borderlessCallSucceeded = false;
                result.borderlessNote =
                    L"IsBorderRequired(false) ditolak (" + FormatHResult(ex.code()) + L")";
            }
        } else {
            result.borderlessNote = L"Properti IsBorderRequired tidak tersedia di build ini";
        }

        auto frameArrivedEvent = std::make_shared<SignalEvent>();
        if (!frameArrivedEvent->handle) {
            result.errorMessage = L"Gagal membuat Win32 Event untuk sinkronisasi frame WGC.";
            cleanup();
            return result;
        }

        frameToken = framePool.FrameArrived(
            [frameArrivedEvent](wgc::Direct3D11CaptureFramePool const&,
                                winrt::Windows::Foundation::IInspectable const&) {
                SetEvent(frameArrivedEvent->handle);
            });
        hasToken = true;

        session.StartCapture();

        const DWORD waitResult = WaitForSingleObject(frameArrivedEvent->handle, timeoutMs);
        if (waitResult != WAIT_OBJECT_0) {
            QueryPerformanceCounter(&end);
            result.captureLatencyMs = QpcElapsedMs(start, end, freq);
            result.errorMessage = L"Timeout menunggu frame pertama WGC (" + std::to_wstring(timeoutMs) + L" ms). Window mungkin tidak aktif merender.";
            cleanup();
            return result;
        }

        wgc::Direct3D11CaptureFrame captured = framePool.TryGetNextFrame();
        if (!captured) {
            result.errorMessage = L"TryGetNextFrame() mengembalikan null.";
            cleanup();
            return result;
        }

        auto surface = captured.Surface();
        auto access = surface.as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        winrt::com_ptr<ID3D11Texture2D> srcTex;
        const HRESULT getTexHr = access->GetInterface(__uuidof(ID3D11Texture2D), srcTex.put_void());
        if (FAILED(getTexHr) || !srcTex) {
            result.errorMessage = L"Gagal mengambil ID3D11Texture2D dari surface WGC (" + FormatHResult(getTexHr) + L").";
            cleanup();
            return result;
        }

        D3D11_TEXTURE2D_DESC srcDesc{};
        srcTex->GetDesc(&srcDesc);

        D3D11_TEXTURE2D_DESC copyDesc{};
        copyDesc.Width = srcDesc.Width;
        copyDesc.Height = srcDesc.Height;
        copyDesc.MipLevels = 1;
        copyDesc.ArraySize = 1;
        copyDesc.Format = srcDesc.Format;
        copyDesc.SampleDesc.Count = 1;
        copyDesc.SampleDesc.Quality = 0;
        copyDesc.Usage = D3D11_USAGE_DEFAULT;
        copyDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        const HRESULT createTexHr = d3dDevice->CreateTexture2D(&copyDesc, nullptr, result.texture.put());
        if (FAILED(createTexHr) || !result.texture) {
            result.errorMessage = L"CreateTexture2D salinan WGC gagal (" + FormatHResult(createTexHr) + L").";
            cleanup();
            return result;
        }

        d3dContext->CopyResource(result.texture.get(), srcTex.get());

        const HRESULT srvHr = d3dDevice->CreateShaderResourceView(result.texture.get(), nullptr, result.srv.put());
        if (FAILED(srvHr) || !result.srv) {
            result.errorMessage = L"CreateShaderResourceView gagal (" + FormatHResult(srvHr) + L").";
            cleanup();
            return result;
        }

        result.textureWidth = copyDesc.Width;
        result.textureHeight = copyDesc.Height;
        ComputeCropUv(result.textureWidth, result.textureHeight, result.windowRect, result.frameBounds, result);

        // Tutup session & pool segera agar border capture (jika ada) hanya muncul sesingkat mungkin.
        cleanup();

        QueryPerformanceCounter(&end);
        result.captureLatencyMs = QpcElapsedMs(start, end, freq);
        result.ok = true;
        return result;
    } catch (const winrt::hresult_error& ex) {
        cleanup();
        QueryPerformanceCounter(&end);
        result.captureLatencyMs = QpcElapsedMs(start, end, freq);
        result.errorMessage = L"Exception WGC: " + std::wstring(ex.message().c_str()) + L" (" + FormatHResult(ex.code()) + L")";
        return result;
    }
}

CapturedFrame CaptureViaPrintWindow(
    HWND targetHwnd,
    ID3D11Device* d3dDevice,
    UINT maxDimension) {
    CapturedFrame result{};
    result.methodUsed = CaptureMethod::PrintWindow;
    result.isPremultipliedAlpha = false;
    result.frameBounds = GetVisibleWindowBounds(targetHwnd, &result.windowRect);

    LARGE_INTEGER freq{};
    LARGE_INTEGER start{};
    LARGE_INTEGER end{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);

    const LONG width = result.windowRect.right - result.windowRect.left;
    const LONG height = result.windowRect.bottom - result.windowRect.top;
    if (width <= 0 || height <= 0) {
        result.errorMessage = L"Ukuran window target tidak valid untuk PrintWindow.";
        return result;
    }

    ScreenDcGuard screenDc(GetDC(nullptr));
    if (!screenDc.hdc) {
        result.errorMessage = L"GetDC(nullptr) gagal.";
        return result;
    }

    MemDcGuard memDc(CreateCompatibleDC(screenDc.hdc));
    if (!memDc.hdc) {
        result.errorMessage = L"CreateCompatibleDC gagal.";
        return result;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height; // Top-down DIB agar tidak terbalik vertikal
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pixelData = nullptr;
    BitmapGuard dib(CreateDIBSection(memDc.hdc, &bmi, DIB_RGB_COLORS, &pixelData, nullptr, 0));
    if (!dib.bmp || !pixelData) {
        result.errorMessage = L"CreateDIBSection gagal untuk PrintWindow.";
        return result;
    }

    HGDIOBJ oldObj = SelectObject(memDc.hdc, dib.bmp);
    const BOOL printed = PrintWindow(targetHwnd, memDc.hdc, PW_RENDERFULLCONTENT);
    GdiFlush();
    SelectObject(memDc.hdc, oldObj);

    if (!printed) {
        QueryPerformanceCounter(&end);
        result.captureLatencyMs = QpcElapsedMs(start, end, freq);
        result.errorMessage = L"PrintWindow(PW_RENDERFULLCONTENT) gagal — kemungkinan akses dibatasi (Admin/UIPI) atau window tidak merespons.";
        return result;
    }

    const UINT origW = static_cast<UINT>(width);
    const UINT origH = static_cast<UINT>(height);
    UINT texW = origW;
    UINT texH = origH;
    const void* uploadPtr = pixelData;
    UINT uploadPitch = origW * 4u;
    std::vector<std::uint8_t> downscaled;

    if (maxDimension > 0 && (origW > maxDimension || origH > maxDimension)) {
        const double scale = static_cast<double>(maxDimension) / static_cast<double>(std::max(origW, origH));
        texW = std::max(1u, static_cast<UINT>(std::lround(static_cast<double>(origW) * scale)));
        texH = std::max(1u, static_cast<UINT>(std::lround(static_cast<double>(origH) * scale)));

        downscaled.resize(static_cast<std::size_t>(texW) * static_cast<std::size_t>(texH) * 4u);
        const auto* srcBytes = static_cast<const std::uint8_t*>(pixelData);
        const std::size_t srcPitch = static_cast<std::size_t>(origW) * 4u;
        const std::size_t dstPitch = static_cast<std::size_t>(texW) * 4u;

        for (UINT dy = 0; dy < texH; ++dy) {
            const UINT sy0 = static_cast<UINT>((static_cast<std::uint64_t>(dy) * origH) / texH);
            UINT sy1 = static_cast<UINT>((static_cast<std::uint64_t>(dy + 1) * origH) / texH);
            if (sy1 <= sy0) {
                sy1 = std::min(origH, sy0 + 1u);
            }
            std::uint8_t* dstRow = downscaled.data() + static_cast<std::size_t>(dy) * dstPitch;
            for (UINT dx = 0; dx < texW; ++dx) {
                const UINT sx0 = static_cast<UINT>((static_cast<std::uint64_t>(dx) * origW) / texW);
                UINT sx1 = static_cast<UINT>((static_cast<std::uint64_t>(dx + 1) * origW) / texW);
                if (sx1 <= sx0) {
                    sx1 = std::min(origW, sx0 + 1u);
                }
                std::uint64_t sumB = 0;
                std::uint64_t sumG = 0;
                std::uint64_t sumR = 0;
                std::uint64_t sumA = 0;
                std::uint64_t count = 0;
                for (UINT sy = sy0; sy < sy1; ++sy) {
                    const std::uint8_t* srcRow = srcBytes + static_cast<std::size_t>(sy) * srcPitch;
                    for (UINT sx = sx0; sx < sx1; ++sx) {
                        const std::size_t off = static_cast<std::size_t>(sx) * 4u;
                        sumB += srcRow[off + 0];
                        sumG += srcRow[off + 1];
                        sumR += srcRow[off + 2];
                        sumA += srcRow[off + 3];
                        ++count;
                    }
                }
                const std::size_t dOff = static_cast<std::size_t>(dx) * 4u;
                dstRow[dOff + 0] = static_cast<std::uint8_t>(sumB / count);
                dstRow[dOff + 1] = static_cast<std::uint8_t>(sumG / count);
                dstRow[dOff + 2] = static_cast<std::uint8_t>(sumR / count);
                dstRow[dOff + 3] = static_cast<std::uint8_t>(sumA / count);
            }
        }

        uploadPtr = downscaled.data();
        uploadPitch = static_cast<UINT>(dstPitch);
    }

    D3D11_TEXTURE2D_DESC texDesc{};
    texDesc.Width = texW;
    texDesc.Height = texH;
    texDesc.MipLevels = 1;
    texDesc.ArraySize = 1;
    texDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    texDesc.SampleDesc.Count = 1;
    texDesc.SampleDesc.Quality = 0;
    texDesc.Usage = D3D11_USAGE_IMMUTABLE;
    texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = uploadPtr;
    initData.SysMemPitch = uploadPitch;

    const HRESULT texHr = d3dDevice->CreateTexture2D(&texDesc, &initData, result.texture.put());
    if (FAILED(texHr) || !result.texture) {
        result.errorMessage = L"CreateTexture2D dari buffer PrintWindow gagal (" + FormatHResult(texHr) + L").";
        return result;
    }

    const HRESULT srvHr = d3dDevice->CreateShaderResourceView(result.texture.get(), nullptr, result.srv.put());
    if (FAILED(srvHr) || !result.srv) {
        result.errorMessage = L"CreateShaderResourceView gagal (" + FormatHResult(srvHr) + L").";
        return result;
    }

    result.textureWidth = texDesc.Width;
    result.textureHeight = texDesc.Height;
    // Selalu gunakan dimensi asli agar crop border transparan Windows 11 akurat di tekstur hasil downscale.
    ComputeCropUv(origW, origH, result.windowRect, result.frameBounds, result);

    QueryPerformanceCounter(&end);
    result.captureLatencyMs = QpcElapsedMs(start, end, freq);
    result.ok = true;
    return result;
}

} // namespace

RECT GetVisibleWindowBounds(HWND hwnd, RECT* outRawWindowRect) {
    RECT rawRect{};
    GetWindowRect(hwnd, &rawRect);
    if (outRawWindowRect) {
        *outRawWindowRect = rawRect;
    }

    RECT frameBounds{};
    if (SUCCEEDED(DwmGetWindowAttribute(
            hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frameBounds, sizeof(frameBounds)))) {
        return frameBounds;
    }
    return rawRect;
}

CapturedFrame CaptureWindowSnapshot(
    HWND targetHwnd,
    ID3D11Device* d3dDevice,
    ID3D11DeviceContext* d3dContext,
    IDXGIDevice* dxgiDevice,
    CaptureMethod method,
    DWORD timeoutMs,
    UINT maxDimension) {
    CapturedFrame invalid{};
    invalid.methodUsed = method;

    if (!d3dDevice || !d3dContext || !dxgiDevice) {
        invalid.errorMessage = L"Perangkat Direct3D 11 / DXGI belum siap.";
        return invalid;
    }
    if (!targetHwnd || !IsWindow(targetHwnd)) {
        invalid.errorMessage = L"HWND target tidak valid atau sudah ditutup.";
        return invalid;
    }
    if (IsIconic(targetHwnd)) {
        invalid.errorMessage = L"Window sudah dalam kondisi minimized — tidak bisa di-capture ulang.";
        return invalid;
    }

    if (method == CaptureMethod::Wgc) {
        return CaptureViaWgc(targetHwnd, d3dDevice, d3dContext, dxgiDevice, timeoutMs);
    }
    return CaptureViaPrintWindow(targetHwnd, d3dDevice, maxDimension);
}

} // namespace windock::capture
