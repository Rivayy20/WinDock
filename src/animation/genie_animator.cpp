#include "animation/genie_animator.hpp"

#include <d3dcompiler.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <vector>

namespace windock::animation {
namespace {

constexpr wchar_t kOverlayClassName[] = L"WinDockGenieOverlayWindow";
constexpr int kGridCols = 32;
constexpr int kGridRows = 48;
constexpr float kPi = 3.14159265358979323846f;

constexpr char kGenieShaderSource[] = R"(
cbuffer FrameCB : register(b0) {
    float2 invMonitorSize;
    float alpha;
    float isPremultiplied;
};

Texture2D srcTex : register(t0);
SamplerState linearSampler : register(s0);

struct VSIn {
    float2 posPx : POSITION;
    float2 uv    : TEXCOORD0;
};

struct PSIn {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

PSIn VSMain(VSIn input) {
    PSIn output;
    float ndcX = input.posPx.x * invMonitorSize.x * 2.0f - 1.0f;
    float ndcY = 1.0f - input.posPx.y * invMonitorSize.y * 2.0f;
    output.pos = float4(ndcX, ndcY, 0.0f, 1.0f);
    output.uv = input.uv;
    return output;
}

float4 PSMain(PSIn input) : SV_TARGET {
    float4 color = srcTex.Sample(linearSampler, input.uv);
    if (isPremultiplied > 0.5f) {
        // Proteksi piksel GDI klasik yang kadang menulis alpha = 0 tapi RGB non-hitam.
        float maxRgb = max(color.r, max(color.g, color.b));
        if (color.a < 0.004f && maxRgb > 0.004f) {
            color.a = 1.0f;
        }
        color *= alpha;
    } else {
        // Buffer PrintWindow (BI_RGB) sering menyimpan alpha = 0 pada semua piksel.
        color.a = 1.0f;
        color *= alpha;
    }
    return color;
}
)";

std::wstring FormatHResult(HRESULT hr) {
    std::wostringstream oss;
    oss << L"0x" << std::uppercase << std::hex << std::setw(8) << std::setfill(L'0')
        << static_cast<unsigned long>(hr);
    return oss.str();
}

float Lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

float Smoothstep(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

double QpcElapsedMs(LARGE_INTEGER start, LARGE_INTEGER end, LARGE_INTEGER freq) {
    if (freq.QuadPart <= 0) {
        return 0.0;
    }
    return static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 /
           static_cast<double>(freq.QuadPart);
}

void PumpMessagesNonBlocking() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(msg.wParam));
            return;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

// Menjaga state internal Direct2D 1.1 tidak terkorupsi saat berbagi ID3D11DeviceContext
// dengan pipeline Direct3D 11 milik GenieAnimator.
struct DeviceContextStateGuard {
    ID3D11DeviceContext1* ctx1 = nullptr;
    winrt::com_ptr<ID3DDeviceContextState> prevState;
    bool active = false;

    DeviceContextStateGuard(ID3D11DeviceContext1* c, ID3DDeviceContextState* next)
        : ctx1(c) {
        if (ctx1 && next) {
            ctx1->SwapDeviceContextState(next, prevState.put());
            active = true;
        }
    }

    ~DeviceContextStateGuard() {
        if (active && ctx1) {
            ctx1->SwapDeviceContextState(prevState.get(), nullptr);
        }
    }

    DeviceContextStateGuard(const DeviceContextStateGuard&) = delete;
    DeviceContextStateGuard& operator=(const DeviceContextStateGuard&) = delete;
};

} // namespace

GenieAnimator::~GenieAnimator() {
    Shutdown();
}

LRESULT CALLBACK GenieAnimator::OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(hwnd, nullptr);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool GenieAnimator::Initialize(
    HINSTANCE hInstance,
    ID3D11Device* d3dDevice,
    ID3D11DeviceContext* d3dContext,
    IDXGIDevice* dxgiDevice,
    IDCompositionDevice* dcompDevice,
    std::wstring& outError) {
    Shutdown();

    if (!d3dDevice || !d3dContext || !dxgiDevice || !dcompDevice) {
        outError = L"Device grafis untuk GenieAnimator tidak valid.";
        return false;
    }

    m_hInstance = hInstance;
    m_d3dDevice = d3dDevice;
    m_d3dContext = d3dContext;
    m_dxgiDevice = dxgiDevice;
    m_dcompDevice = dcompDevice;
    QueryPerformanceFrequency(&m_qpcFreq);

    if (!CreatePipelineResources(outError)) {
        Shutdown();
        return false;
    }

    if (!CreateOverlayWindow(hInstance, outError)) {
        Shutdown();
        return false;
    }

    return true;
}

void GenieAnimator::Shutdown() {
    if (m_isPlaying) {
        Cancel();
    }
    ReleaseSwapChainRtv();
    m_rootVisual = nullptr;
    m_dcompTarget = nullptr;
    m_swapChain = nullptr;

    m_rasterizerState = nullptr;
    m_blendState = nullptr;
    m_samplerState = nullptr;
    m_constantBuffer = nullptr;
    m_indexBuffer = nullptr;
    m_vertexBuffer = nullptr;
    m_inputLayout = nullptr;
    m_pixelShader = nullptr;
    m_vertexShader = nullptr;
    m_d3dState = nullptr;
    m_d3dContext1 = nullptr;

    if (m_overlayHwnd) {
        DestroyWindow(m_overlayHwnd);
        m_overlayHwnd = nullptr;
    }
    if (m_classRegistered && m_hInstance) {
        UnregisterClassW(kOverlayClassName, m_hInstance);
        m_classRegistered = false;
    }

    m_activeFrame = {};
    m_onLastFramePresented = nullptr;
    m_phase = Phase::Idle;
    m_swapWidth = 0;
    m_swapHeight = 0;
    m_indexCount = 0;
    m_isPlaying = false;
    m_framesRendered = 0;
    m_actualDurationMs = 0.0;
    m_d3dDevice = nullptr;
    m_d3dContext = nullptr;
    m_dxgiDevice = nullptr;
    m_dcompDevice = nullptr;
}

bool GenieAnimator::CreatePipelineResources(std::wstring& outError) {
    // Siapkan isolasi state D3D11.1 agar Direct2D pada DockWindow tetap aman.
    winrt::com_ptr<ID3D11Device1> device1;
    HRESULT hr = m_d3dDevice->QueryInterface(__uuidof(ID3D11Device1), device1.put_void());
    if (SUCCEEDED(hr) && device1) {
        hr = m_d3dContext->QueryInterface(__uuidof(ID3D11DeviceContext1), m_d3dContext1.put_void());
        if (SUCCEEDED(hr) && m_d3dContext1) {
            const D3D_FEATURE_LEVEL fl = m_d3dDevice->GetFeatureLevel();
            hr = device1->CreateDeviceContextState(
                0,
                &fl,
                1,
                D3D11_SDK_VERSION,
                __uuidof(ID3D11Device),
                nullptr,
                m_d3dState.put());
            if (FAILED(hr)) {
                m_d3dState = nullptr;
                m_d3dContext1 = nullptr;
            }
        } else {
            m_d3dContext1 = nullptr;
        }
    }

    // Muat d3dcompiler_47.dll secara dinamis hanya selama kompilasi shader di startup,
    // lalu lepaskan seluruh ID3DBlob SEBELUM FreeLibrary agar RAM ~6-10 MB langsung bebas.
    struct ModuleGuard {
        HMODULE mod = nullptr;
        explicit ModuleGuard(HMODULE m) : mod(m) {}
        ~ModuleGuard() {
            if (mod) {
                FreeLibrary(mod);
            }
        }
        ModuleGuard(const ModuleGuard&) = delete;
        ModuleGuard& operator=(const ModuleGuard&) = delete;
    };

    {
        ModuleGuard compilerDll(LoadLibraryW(L"d3dcompiler_47.dll"));
        if (!compilerDll.mod) {
            outError = L"Gagal memuat d3dcompiler_47.dll untuk kompilasi shader Genie.";
            return false;
        }
        const auto compileFn = reinterpret_cast<pD3DCompile>(
            GetProcAddress(compilerDll.mod, "D3DCompile"));
        if (!compileFn) {
            outError = L"Simbol D3DCompile tidak ditemukan di d3dcompiler_47.dll.";
            return false;
        }

        winrt::com_ptr<ID3DBlob> vsBlob;
        winrt::com_ptr<ID3DBlob> psBlob;
        winrt::com_ptr<ID3DBlob> errorBlob;

        hr = compileFn(
            kGenieShaderSource,
            sizeof(kGenieShaderSource) - 1,
            "GenieShader.hlsl",
            nullptr,
            nullptr,
            "VSMain",
            "vs_4_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3,
            0,
            vsBlob.put(),
            errorBlob.put());
        if (FAILED(hr)) {
            outError = L"Kompilasi Vertex Shader gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        errorBlob = nullptr;
        hr = compileFn(
            kGenieShaderSource,
            sizeof(kGenieShaderSource) - 1,
            "GenieShader.hlsl",
            nullptr,
            nullptr,
            "PSMain",
            "ps_4_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3,
            0,
            psBlob.put(),
            errorBlob.put());
        if (FAILED(hr)) {
            outError = L"Kompilasi Pixel Shader gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        if (FAILED(hr = m_d3dDevice->CreateVertexShader(
                vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, m_vertexShader.put()))) {
            outError = L"CreateVertexShader gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        if (FAILED(hr = m_d3dDevice->CreatePixelShader(
                psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, m_pixelShader.put()))) {
            outError = L"CreatePixelShader gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        constexpr D3D11_INPUT_ELEMENT_DESC kLayout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 }
        };
        if (FAILED(hr = m_d3dDevice->CreateInputLayout(
                kLayout, static_cast<UINT>(std::size(kLayout)),
                vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(),
                m_inputLayout.put()))) {
            outError = L"CreateInputLayout gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        // Wajib dilepas sebelum destructor ModuleGuard memanggil FreeLibrary(d3dcompiler_47.dll).
        vsBlob = nullptr;
        psBlob = nullptr;
        errorBlob = nullptr;
    }

    // Dynamic vertex buffer untuk grid (kGridCols+1) x (kGridRows+1).
    const UINT vertexCount = static_cast<UINT>((kGridCols + 1) * (kGridRows + 1));
    D3D11_BUFFER_DESC vbDesc{};
    vbDesc.ByteWidth = vertexCount * static_cast<UINT>(sizeof(Vertex));
    vbDesc.Usage = D3D11_USAGE_DYNAMIC;
    vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    vbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(hr = m_d3dDevice->CreateBuffer(&vbDesc, nullptr, m_vertexBuffer.put()))) {
        outError = L"CreateBuffer (vertex) gagal (" + FormatHResult(hr) + L").";
        return false;
    }

    // Index buffer statis untuk segitiga mesh.
    std::vector<std::uint16_t> indices;
    indices.reserve(static_cast<std::size_t>(kGridCols * kGridRows * 6));
    const int stride = kGridCols + 1;
    for (int r = 0; r < kGridRows; ++r) {
        for (int c = 0; c < kGridCols; ++c) {
            const auto i0 = static_cast<std::uint16_t>(r * stride + c);
            const auto i1 = static_cast<std::uint16_t>(i0 + 1);
            const auto i2 = static_cast<std::uint16_t>((r + 1) * stride + c);
            const auto i3 = static_cast<std::uint16_t>(i2 + 1);
            indices.push_back(i0);
            indices.push_back(i1);
            indices.push_back(i2);
            indices.push_back(i1);
            indices.push_back(i3);
            indices.push_back(i2);
        }
    }
    m_indexCount = static_cast<UINT>(indices.size());

    D3D11_BUFFER_DESC ibDesc{};
    ibDesc.ByteWidth = m_indexCount * static_cast<UINT>(sizeof(std::uint16_t));
    ibDesc.Usage = D3D11_USAGE_IMMUTABLE;
    ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA ibData{};
    ibData.pSysMem = indices.data();
    if (FAILED(hr = m_d3dDevice->CreateBuffer(&ibDesc, &ibData, m_indexBuffer.put()))) {
        outError = L"CreateBuffer (index) gagal (" + FormatHResult(hr) + L").";
        return false;
    }

    // Constant buffer (ukuran wajib kelipatan 16 byte).
    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = static_cast<UINT>(sizeof(FrameConstants));
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(hr = m_d3dDevice->CreateBuffer(&cbDesc, nullptr, m_constantBuffer.put()))) {
        outError = L"CreateBuffer (constant) gagal (" + FormatHResult(hr) + L").";
        return false;
    }

    // Linear clamp sampler agar tepi window tidak bleeding.
    D3D11_SAMPLER_DESC sampDesc{};
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(hr = m_d3dDevice->CreateSamplerState(&sampDesc, m_samplerState.put()))) {
        outError = L"CreateSamplerState gagal (" + FormatHResult(hr) + L").";
        return false;
    }

    // Premultiplied alpha blending (standar WGC & DirectComposition).
    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(hr = m_d3dDevice->CreateBlendState(&blendDesc, m_blendState.put()))) {
        outError = L"CreateBlendState gagal (" + FormatHResult(hr) + L").";
        return false;
    }

    D3D11_RASTERIZER_DESC rastDesc{};
    rastDesc.FillMode = D3D11_FILL_SOLID;
    rastDesc.CullMode = D3D11_CULL_NONE;
    rastDesc.DepthClipEnable = TRUE;
    if (FAILED(hr = m_d3dDevice->CreateRasterizerState(&rastDesc, m_rasterizerState.put()))) {
        outError = L"CreateRasterizerState gagal (" + FormatHResult(hr) + L").";
        return false;
    }

    return true;
}

bool GenieAnimator::CreateOverlayWindow(HINSTANCE hInstance, std::wstring& outError) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kOverlayClassName;
    if (!RegisterClassExW(&wc)) {
        outError = L"RegisterClassExW untuk overlay Genie gagal.";
        return false;
    }
    m_classRegistered = true;

    // Click-through, tanpa focus steal, tanpa tombol taskbar, dan tanpa redirection bitmap.
    constexpr DWORD kExStyle =
        WS_EX_NOREDIRECTIONBITMAP |
        WS_EX_LAYERED |
        WS_EX_TRANSPARENT |
        WS_EX_TOPMOST |
        WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE;

    m_overlayHwnd = CreateWindowExW(
        kExStyle,
        kOverlayClassName,
        L"WinDock Genie Overlay",
        WS_POPUP,
        0, 0, 1, 1,
        nullptr, nullptr, hInstance, nullptr);
    if (!m_overlayHwnd) {
        outError = L"CreateWindowExW untuk overlay Genie gagal.";
        return false;
    }

    return true;
}

void GenieAnimator::ReleaseSwapChainRtv() {
    if (m_d3dContext) {
        DeviceContextStateGuard stateGuard(m_d3dContext1.get(), m_d3dState.get());
        ID3D11RenderTargetView* nullRtv = nullptr;
        m_d3dContext->OMSetRenderTargets(1, &nullRtv, nullptr);
    }
    m_rtv = nullptr;
}

bool GenieAnimator::EnsureOverlayForMonitor(const RECT& monitorRect, std::wstring& outError) {
    const int monW = std::max(1, static_cast<int>(monitorRect.right - monitorRect.left));
    const int monH = std::max(1, static_cast<int>(monitorRect.bottom - monitorRect.top));
    const UINT targetW = static_cast<UINT>(monW);
    const UINT targetH = static_cast<UINT>(monH);

    if (!m_swapChain) {
        winrt::com_ptr<IDXGIAdapter> adapter;
        HRESULT hr = m_dxgiDevice->GetAdapter(adapter.put());
        if (FAILED(hr)) {
            outError = L"GetAdapter gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        winrt::com_ptr<IDXGIFactory2> dxgiFactory;
        hr = adapter->GetParent(__uuidof(IDXGIFactory2), dxgiFactory.put_void());
        if (FAILED(hr)) {
            outError = L"GetParent(IDXGIFactory2) gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        DXGI_SWAP_CHAIN_DESC1 scDesc{};
        scDesc.Width = targetW;
        scDesc.Height = targetH;
        scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scDesc.Stereo = FALSE;
        scDesc.SampleDesc.Count = 1;
        scDesc.SampleDesc.Quality = 0;
        scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scDesc.BufferCount = 2;
        scDesc.Scaling = DXGI_SCALING_STRETCH;
        scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

        hr = dxgiFactory->CreateSwapChainForComposition(
            m_d3dDevice, &scDesc, nullptr, m_swapChain.put());
        if (FAILED(hr)) {
            outError = L"CreateSwapChainForComposition overlay gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        hr = m_dcompDevice->CreateTargetForHwnd(m_overlayHwnd, TRUE, m_dcompTarget.put());
        if (FAILED(hr)) {
            outError = L"CreateTargetForHwnd overlay gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        hr = m_dcompDevice->CreateVisual(m_rootVisual.put());
        if (FAILED(hr)) {
            outError = L"CreateVisual overlay gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        hr = m_rootVisual->SetContent(m_swapChain.get());
        if (FAILED(hr)) {
            outError = L"SetContent overlay gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        hr = m_dcompTarget->SetRoot(m_rootVisual.get());
        if (FAILED(hr)) {
            outError = L"SetRoot overlay gagal (" + FormatHResult(hr) + L").";
            return false;
        }

        m_swapWidth = targetW;
        m_swapHeight = targetH;
    } else if (m_swapWidth != targetW || m_swapHeight != targetH) {
        ReleaseSwapChainRtv();
        const HRESULT hr = m_swapChain->ResizeBuffers(
            0, targetW, targetH, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            outError = L"ResizeBuffers overlay gagal (" + FormatHResult(hr) + L").";
            return false;
        }
        m_swapWidth = targetW;
        m_swapHeight = targetH;
    }

    if (!m_rtv) {
        winrt::com_ptr<ID3D11Texture2D> backBuffer;
        HRESULT hr = m_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), backBuffer.put_void());
        if (FAILED(hr)) {
            outError = L"GetBuffer overlay gagal (" + FormatHResult(hr) + L").";
            return false;
        }
        hr = m_d3dDevice->CreateRenderTargetView(backBuffer.get(), nullptr, m_rtv.put());
        if (FAILED(hr)) {
            outError = L"CreateRenderTargetView overlay gagal (" + FormatHResult(hr) + L").";
            return false;
        }
    }

    SetWindowPos(
        m_overlayHwnd,
        HWND_TOPMOST,
        monitorRect.left,
        monitorRect.top,
        monW,
        monH,
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);

    return true;
}

void GenieAnimator::UpdateMeshVertices(
    float progress,
    const RECT& monitorRect,
    const capture::CapturedFrame& frame,
    const RECT& targetDockRect,
    AnimationStyle style,
    float& outAlpha) {
    const float offX = static_cast<float>(monitorRect.left);
    const float offY = static_cast<float>(monitorRect.top);

    const float srcLeft = static_cast<float>(frame.frameBounds.left) - offX;
    const float srcTop = static_cast<float>(frame.frameBounds.top) - offY;
    const float srcRight = static_cast<float>(frame.frameBounds.right) - offX;
    const float srcBottom = static_cast<float>(frame.frameBounds.bottom) - offY;

    const float dstLeft = static_cast<float>(targetDockRect.left) - offX;
    const float dstTop = static_cast<float>(targetDockRect.top) - offY;
    const float dstRight = static_cast<float>(targetDockRect.right) - offX;
    const float dstBottom = static_cast<float>(targetDockRect.bottom) - offY;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_d3dContext->Map(m_vertexBuffer.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        outAlpha = 0.0f;
        return;
    }

    auto* verts = reinterpret_cast<Vertex*>(mapped.pData);

    if (style == AnimationStyle::Genie) {
        // Fase 1: leher bawah menyempit & meluncur ke ikon dock.
        // Fase 2: tepi atas ikut tersedot cepat mengikuti kurva S (cosine).
        const float pinch = Smoothstep(0.0f, 0.48f, progress);
        const float bottomSlide = Smoothstep(0.0f, 0.42f, progress);
        const float topT = std::clamp((progress - 0.18f) / 0.82f, 0.0f, 1.0f);
        const float topSlide = 0.5f * (topT * topT * (3.0f - 2.0f * topT)) + 0.5f * (topT * topT);

        const float topY = Lerp(srcTop, dstBottom, topSlide);
        const float bottomY = Lerp(srcBottom, dstBottom, bottomSlide);
        const float totalSpan = std::max(1.0f, dstBottom - srcTop);

        int idx = 0;
        for (int r = 0; r <= kGridRows; ++r) {
            const float vNorm = static_cast<float>(r) / static_cast<float>(kGridRows);
            const float y = Lerp(topY, bottomY, vNorm);
            const float h = std::clamp((y - srcTop) / totalSpan, 0.0f, 1.0f);
            const float curve = 0.5f - 0.5f * std::cos(kPi * h);

            const float leftX = Lerp(srcLeft, dstLeft, curve * pinch);
            const float rightX = Lerp(srcRight, dstRight, curve * pinch);
            const float uvV = Lerp(frame.uvTop, frame.uvBottom, vNorm);

            for (int c = 0; c <= kGridCols; ++c) {
                const float uNorm = static_cast<float>(c) / static_cast<float>(kGridCols);
                verts[idx].x = Lerp(leftX, rightX, uNorm);
                verts[idx].y = y;
                verts[idx].u = Lerp(frame.uvLeft, frame.uvRight, uNorm);
                verts[idx].v = uvV;
                ++idx;
            }
        }
        outAlpha = 1.0f - Smoothstep(0.84f, 1.0f, progress);
    } else if (style == AnimationStyle::CloseScaleFade) {
        const float s = Smoothstep(0.0f, 1.0f, progress);
        const float scaleFactor = Lerp(1.0f, 0.88f, s);
        const float yDrop = 10.0f * s;
        const float cx = (srcLeft + srcRight) * 0.5f;
        const float cy = (srcTop + srcBottom) * 0.5f + yDrop;
        const float halfW = (srcRight - srcLeft) * 0.5f * scaleFactor;
        const float halfH = (srcBottom - srcTop) * 0.5f * scaleFactor;

        const float leftX = cx - halfW;
        const float rightX = cx + halfW;
        const float topY = cy - halfH;
        const float bottomY = cy + halfH;

        int idx = 0;
        for (int r = 0; r <= kGridRows; ++r) {
            const float vNorm = static_cast<float>(r) / static_cast<float>(kGridRows);
            const float y = Lerp(topY, bottomY, vNorm);
            const float uvV = Lerp(frame.uvTop, frame.uvBottom, vNorm);
            for (int c = 0; c <= kGridCols; ++c) {
                const float uNorm = static_cast<float>(c) / static_cast<float>(kGridCols);
                verts[idx].x = Lerp(leftX, rightX, uNorm);
                verts[idx].y = y;
                verts[idx].u = Lerp(frame.uvLeft, frame.uvRight, uNorm);
                verts[idx].v = uvV;
                ++idx;
            }
        }
        outAlpha = 1.0f - Smoothstep(0.05f, 1.0f, progress);
    } else if (style == AnimationStyle::OpenPopIn) {
        const float inv = 1.0f - progress;
        const float eased = 1.0f - inv * inv;
        const float scaleFactor = 1.0f + 0.028f * std::sin(kPi * eased);
        const float cx = (srcLeft + srcRight) * 0.5f;
        const float cy = (srcTop + srcBottom) * 0.5f;
        const float halfW = (srcRight - srcLeft) * 0.5f * scaleFactor;
        const float halfH = (srcBottom - srcTop) * 0.5f * scaleFactor;

        const float leftX = cx - halfW;
        const float rightX = cx + halfW;
        const float topY = cy - halfH;
        const float bottomY = cy + halfH;

        int idx = 0;
        for (int r = 0; r <= kGridRows; ++r) {
            const float vNorm = static_cast<float>(r) / static_cast<float>(kGridRows);
            const float y = Lerp(topY, bottomY, vNorm);
            const float uvV = Lerp(frame.uvTop, frame.uvBottom, vNorm);
            for (int c = 0; c <= kGridCols; ++c) {
                const float uNorm = static_cast<float>(c) / static_cast<float>(kGridCols);
                verts[idx].x = Lerp(leftX, rightX, uNorm);
                verts[idx].y = y;
                verts[idx].u = Lerp(frame.uvLeft, frame.uvRight, uNorm);
                verts[idx].v = uvV;
                ++idx;
            }
        }
        // Opaque penuh agar tidak memunculkan ghosting di atas jendela asli yang sudah tampil.
        outAlpha = 1.0f;
    } else {
        const float s = Smoothstep(0.0f, 1.0f, progress);
        const float leftX = Lerp(srcLeft, dstLeft, s);
        const float rightX = Lerp(srcRight, dstRight, s);
        const float topY = Lerp(srcTop, dstTop, s);
        const float bottomY = Lerp(srcBottom, dstBottom, s);

        int idx = 0;
        for (int r = 0; r <= kGridRows; ++r) {
            const float vNorm = static_cast<float>(r) / static_cast<float>(kGridRows);
            const float y = Lerp(topY, bottomY, vNorm);
            const float uvV = Lerp(frame.uvTop, frame.uvBottom, vNorm);
            for (int c = 0; c <= kGridCols; ++c) {
                const float uNorm = static_cast<float>(c) / static_cast<float>(kGridCols);
                verts[idx].x = Lerp(leftX, rightX, uNorm);
                verts[idx].y = y;
                verts[idx].u = Lerp(frame.uvLeft, frame.uvRight, uNorm);
                verts[idx].v = uvV;
                ++idx;
            }
        }
        outAlpha = 1.0f - Smoothstep(0.75f, 1.0f, progress);
    }

    m_d3dContext->Unmap(m_vertexBuffer.get(), 0);
}

void GenieAnimator::RenderSingleFrame(
    const RECT& monitorRect,
    const capture::CapturedFrame& frame,
    float alpha) {
    const float monW = static_cast<float>(std::max(1L, monitorRect.right - monitorRect.left));
    const float monH = static_cast<float>(std::max(1L, monitorRect.bottom - monitorRect.top));

    D3D11_MAPPED_SUBRESOURCE cbMapped{};
    if (SUCCEEDED(m_d3dContext->Map(m_constantBuffer.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMapped))) {
        auto* cb = reinterpret_cast<FrameConstants*>(cbMapped.pData);
        cb->invMonitorWidth = 1.0f / monW;
        cb->invMonitorHeight = 1.0f / monH;
        cb->alpha = alpha;
        cb->isPremultiplied = frame.isPremultipliedAlpha ? 1.0f : 0.0f;
        m_d3dContext->Unmap(m_constantBuffer.get(), 0);
    }

    ID3D11RenderTargetView* rtv = m_rtv.get();
    m_d3dContext->OMSetRenderTargets(1, &rtv, nullptr);

    constexpr float kClearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    m_d3dContext->ClearRenderTargetView(rtv, kClearColor);

    D3D11_VIEWPORT vp{};
    vp.TopLeftX = 0.0f;
    vp.TopLeftY = 0.0f;
    vp.Width = monW;
    vp.Height = monH;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    m_d3dContext->RSSetViewports(1, &vp);
    m_d3dContext->RSSetState(m_rasterizerState.get());

    const UINT stride = static_cast<UINT>(sizeof(Vertex));
    const UINT offset = 0;
    ID3D11Buffer* vb = m_vertexBuffer.get();
    ID3D11Buffer* cb = m_constantBuffer.get();
    ID3D11ShaderResourceView* srv = frame.srv.get();
    ID3D11SamplerState* sampler = m_samplerState.get();

    m_d3dContext->IASetInputLayout(m_inputLayout.get());
    m_d3dContext->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    m_d3dContext->IASetIndexBuffer(m_indexBuffer.get(), DXGI_FORMAT_R16_UINT, 0);
    m_d3dContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    m_d3dContext->VSSetShader(m_vertexShader.get(), nullptr, 0);
    m_d3dContext->VSSetConstantBuffers(0, 1, &cb);
    m_d3dContext->PSSetShader(m_pixelShader.get(), nullptr, 0);
    m_d3dContext->PSSetConstantBuffers(0, 1, &cb);
    m_d3dContext->PSSetShaderResources(0, 1, &srv);
    m_d3dContext->PSSetSamplers(0, 1, &sampler);

    constexpr float kBlendFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    m_d3dContext->OMSetBlendState(m_blendState.get(), kBlendFactor, 0xFFFFFFFF);

    m_d3dContext->DrawIndexed(m_indexCount, 0, 0);

    // Lepas SRV agar resource capture tidak terkunci lintas frame.
    ID3D11ShaderResourceView* nullSrv = nullptr;
    m_d3dContext->PSSetShaderResources(0, 1, &nullSrv);
}

void GenieAnimator::FinishAndHide() {
    // Sembunyikan overlay TERLEBIH DAHULU, baru bersihkan swapchain agar tidak ada 1 frame kosong/kedip.
    if (m_overlayHwnd) {
        ShowWindow(m_overlayHwnd, SW_HIDE);
    }
    if (m_d3dContext && m_rtv && m_swapChain && m_dcompDevice) {
        DeviceContextStateGuard stateGuard(m_d3dContext1.get(), m_d3dState.get());
        ID3D11RenderTargetView* rtv = m_rtv.get();
        constexpr float kClear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        m_d3dContext->ClearRenderTargetView(rtv, kClear);
        m_swapChain->Present(0, 0);
        m_dcompDevice->Commit();
    }
    m_activeFrame = {};
    m_onLastFramePresented = nullptr;
    m_phase = Phase::Idle;
    m_isPlaying = false;
}

void GenieAnimator::Cancel() {
    if (!m_isPlaying && m_phase == Phase::Idle) {
        return;
    }
    if (m_onLastFramePresented) {
        auto cb = std::move(m_onLastFramePresented);
        m_onLastFramePresented = nullptr;
        cb();
    }
    FinishAndHide();
}

void GenieAnimator::TrimIdleMemory() {
    if (m_isPlaying || m_phase != Phase::Idle) {
        return;
    }
    if (!m_swapChain && !m_rtv && !m_rootVisual && !m_dcompTarget) {
        return;
    }

    ReleaseSwapChainRtv();
    if (m_d3dContext) {
        DeviceContextStateGuard stateGuard(m_d3dContext1.get(), m_d3dState.get());
        m_d3dContext->ClearState();
        m_d3dContext->Flush();
    }

    if (m_rootVisual) {
        m_rootVisual->SetContent(nullptr);
    }
    if (m_dcompTarget) {
        m_dcompTarget->SetRoot(nullptr);
    }
    if (m_dcompDevice) {
        m_dcompDevice->Commit();
    }

    m_rootVisual = nullptr;
    m_dcompTarget = nullptr;
    m_swapChain = nullptr;
    m_swapWidth = 0;
    m_swapHeight = 0;
}

bool GenieAnimator::Start(const AnimationRequest& request, std::wstring& outError) {
    if (!m_overlayHwnd || !m_d3dContext || !m_dcompDevice) {
        outError = L"GenieAnimator belum diinisialisasi.";
        return false;
    }
    if (!request.frame || !request.frame->ok || !request.frame->srv) {
        outError = L"Snapshot window tidak valid untuk dianimasikan.";
        return false;
    }

    if (m_isPlaying) {
        Cancel();
    }

    HMONITOR monitor = MonitorFromRect(&request.frame->frameBounds, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) {
        outError = L"GetMonitorInfoW gagal.";
        return false;
    }

    if (!EnsureOverlayForMonitor(mi.rcMonitor, outError)) {
        return false;
    }

    m_activeFrame = *request.frame;
    m_activeMonitorRect = mi.rcMonitor;
    m_activeTargetDockRect = request.targetDockRect;
    m_activeStyle = request.style;
    m_activeReverse = request.reverse;
    m_durationMs = std::max(60.0, request.durationMs);
    m_initialProgress = std::clamp(request.initialProgress, 0.0f, 0.5f);
    m_onLastFramePresented = request.onLastFramePresented;
    if (request.holdAfterEndMs >= 0.0) {
        m_holdAfterEndMs = request.holdAfterEndMs;
    } else {
        // Tahan frame akhir overlay selama ~55 ms agar aplikasi yang baru bangkit dari
        // minimized (Chrome/VS Code/Notepad) selesai menggambar ulang di layar refresh tinggi (mis. 185-190 Hz).
        m_holdAfterEndMs = m_onLastFramePresented ? 55.0 : 0.0;
    }

    const float startProgress = m_activeReverse ? 1.0f : m_initialProgress;

    // 1. Render frame awal tepat di atas posisi window asli sebelum window diubah.
    // Pakai Present(0, 0) agar tidak membuang 1 VBlank saat overlay masih tersembunyi.
    {
        DeviceContextStateGuard stateGuard(m_d3dContext1.get(), m_d3dState.get());
        float alpha = 1.0f;
        UpdateMeshVertices(
            startProgress,
            m_activeMonitorRect,
            m_activeFrame,
            m_activeTargetDockRect,
            m_activeStyle,
            alpha);
        RenderSingleFrame(m_activeMonitorRect, m_activeFrame, alpha);
        m_swapChain->Present(0, 0);
        m_dcompDevice->Commit();
    }

    HWND zAfter = HWND_TOPMOST;
    if (request.insertAfterHwnd &&
        request.insertAfterHwnd != HWND_TOPMOST &&
        IsWindow(request.insertAfterHwnd) &&
        IsWindowVisible(request.insertAfterHwnd)) {
        zAfter = request.insertAfterHwnd;
    }

    const int monW = std::max(1, static_cast<int>(m_activeMonitorRect.right - m_activeMonitorRect.left));
    const int monH = std::max(1, static_cast<int>(m_activeMonitorRect.bottom - m_activeMonitorRect.top));
    SetWindowPos(
        m_overlayHwnd,
        zAfter,
        m_activeMonitorRect.left,
        m_activeMonitorRect.top,
        monW,
        monH,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);

    // DwmFlush hanya dibutuhkan sebelum controlled minimize/hide dari Dock.
    // Saat dipicu oleh tombol '-' asli (window sudah disembunyikan Windows), hindari jeda ekstra 1 frame.
    if (request.onFirstFramePresented) {
        DwmFlush();
        request.onFirstFramePresented();
    }

    // Mulai jam animasi setelah callback awal agar latensi OS tidak memakan durasi animasi.
    QueryPerformanceCounter(&m_startTick);
    m_framesRendered = 1;
    m_actualDurationMs = 0.0;
    m_phase = Phase::Animating;
    m_isPlaying = true;
    return true;
}

void GenieAnimator::Tick(bool waitForVBlank) {
    if (!m_isPlaying || m_phase == Phase::Idle) {
        return;
    }

    LARGE_INTEGER nowTick{};
    if (m_phase == Phase::Animating) {
        QueryPerformanceCounter(&nowTick);
        const double elapsedMs = QpcElapsedMs(m_startTick, nowTick, m_qpcFreq);

        if (elapsedMs < m_durationMs) {
            const float rawT = static_cast<float>(std::clamp(elapsedMs / m_durationMs, 0.0, 1.0));
            const float progress = m_activeReverse
                ? (1.0f - rawT)
                : Lerp(m_initialProgress, 1.0f, rawT);

            {
                DeviceContextStateGuard stateGuard(m_d3dContext1.get(), m_d3dState.get());
                float alpha = 1.0f;
                UpdateMeshVertices(
                    progress,
                    m_activeMonitorRect,
                    m_activeFrame,
                    m_activeTargetDockRect,
                    m_activeStyle,
                    alpha);
                RenderSingleFrame(m_activeMonitorRect, m_activeFrame, alpha);
                m_swapChain->Present(waitForVBlank ? 1 : 0, 0);
                m_dcompDevice->Commit();
            }
            ++m_framesRendered;
            return;
        }

        // Render frame akhir eksak.
        const float endProgress = m_activeReverse ? 0.0f : 1.0f;
        {
            DeviceContextStateGuard stateGuard(m_d3dContext1.get(), m_d3dState.get());
            float alpha = 1.0f;
            UpdateMeshVertices(
                endProgress,
                m_activeMonitorRect,
                m_activeFrame,
                m_activeTargetDockRect,
                m_activeStyle,
                alpha);
            RenderSingleFrame(m_activeMonitorRect, m_activeFrame, alpha);
            m_swapChain->Present(waitForVBlank ? 1 : 0, 0);
            m_dcompDevice->Commit();
        }
        ++m_framesRendered;

        QueryPerformanceCounter(&nowTick);
        m_actualDurationMs = QpcElapsedMs(m_startTick, nowTick, m_qpcFreq);

        if (m_onLastFramePresented) {
            auto cb = std::move(m_onLastFramePresented);
            m_onLastFramePresented = nullptr;
            cb();
        }

        if (m_holdAfterEndMs > 0.0) {
            QueryPerformanceCounter(&m_holdStartTick);
            m_phase = Phase::Holding;
            return;
        }

        FinishAndHide();
        return;
    }

    if (m_phase == Phase::Holding) {
        if (waitForVBlank) {
            DwmFlush();
        }
        QueryPerformanceCounter(&nowTick);
        if (QpcElapsedMs(m_holdStartTick, nowTick, m_qpcFreq) >= m_holdAfterEndMs) {
            FinishAndHide();
        }
    }
}

AnimationStats GenieAnimator::Play(const AnimationRequest& request) {
    AnimationStats stats{};
    if (!Start(request, stats.errorMessage)) {
        return stats;
    }

    while (IsPlaying()) {
        PumpMessagesNonBlocking();
        if (!IsPlaying()) {
            break;
        }
        Tick(true);
    }

    stats.ok = true;
    stats.framesRendered = m_framesRendered;
    stats.actualDurationMs = m_actualDurationMs;
    stats.averageFps = (m_actualDurationMs > 0.0)
        ? (static_cast<double>(m_framesRendered) * 1000.0 / m_actualDurationMs)
        : 0.0;
    return stats;
}

} // namespace windock::animation
