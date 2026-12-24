#include "dock/dock_window.hpp"
#include "dock/dock_theme.hpp"

#include <d2d1effects.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <DispatcherQueue.h>
#include <inspectable.h>
#include <objbase.h>
#include <psapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <windows.graphics.effects.interop.h>
#include <windows.ui.composition.interop.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <iomanip>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace windock::dock {
namespace {

constexpr wchar_t kDockClassName[] = L"WinDockMainWindow";
constexpr wchar_t kSensorClassName[] = L"WinDockAutoHideSensor";
constexpr wchar_t kDockTitle[] = L"WinDock";

constexpr UINT WM_APP_TRACKER_EVENT = WM_APP + 20;
constexpr UINT WM_APP_TRAY_SHOWN = WM_APP + 21;
constexpr UINT WM_APP_ANIM_EVENT = WM_APP + 22;
constexpr UINT WM_APP_INTERCEPTED_MINIMIZE = WM_APP + 23;
constexpr UINT_PTR kDebounceTimerId = 1;
constexpr UINT kDebounceDelayMs = 35;
constexpr UINT_PTR kAutoHideDelayTimerId = 2;
constexpr UINT kAutoHideDelayMs = 350;
constexpr ULONGLONG kAutoHideRevealGraceMs = 550;
constexpr UINT_PTR kSnapshotTimerId = 3;
constexpr UINT_PTR kPendingOpenTimerId = 4;
constexpr UINT_PTR kPreviewShowTimerId = 5;
constexpr UINT kPreviewShowDelayMs = 260;
constexpr UINT_PTR kPreviewHideTimerId = 6;
constexpr UINT kPreviewHideDelayMs = 240;
constexpr UINT_PTR kIdleTrimTimerId = 7;
constexpr UINT kIdleTrimDelayMs = 5000;
constexpr UINT_PTR kConfigSaveTimerId = 8;
constexpr UINT kConfigSaveDebounceMs = 300;
constexpr int kExitHotkeyId = 9001;

constexpr std::size_t kMaxCachedSnapshots = 3;
constexpr std::size_t kMaxActiveSnapshots = 1;
constexpr UINT kMinimizeSnapshotMaxDim = 1280;
constexpr UINT kActiveSnapshotMaxDim = 960;
constexpr UINT kPreviewSnapshotMaxDim = 480;
constexpr double kMinimizeDurationMs = 340.0;
constexpr double kRestoreDurationMs = 340.0;
constexpr double kCloseDurationMs = 210.0;
constexpr double kOpenPopInDurationMs = 185.0;

// Dimensi tata letak dalam DIP (skala otomatis sesuai DPI monitor).
constexpr float kPi = 3.14159265358979323846f;
constexpr float kOuterMarginDip = 10.0f;
constexpr float kPillPadXDip = 14.0f;
constexpr float kPillPadTopDip = 8.0f;
constexpr float kPillPadBottomDip = 13.0f; // Ruang untuk titik indikator app aktif
constexpr float kIconGapDip = 10.0f;
constexpr float kSeparatorWidthDip = 13.0f;
constexpr float kBottomGapDip = 8.0f;     // Jarak kapsul dari rcWork.bottom (di atas taskbar asli saat Fase 2-3)
constexpr float kPillRadiusDip = 24.0f;

// Parameter fisika Bounce ala macOS
constexpr double kBounceCycleSec = 0.62;
constexpr double kBounceAirFraction = 0.72;
constexpr double kBounceMaxDurationSec = 6.0;

// ID menu klik kanan
constexpr UINT kCmdOpenNew = 101;
constexpr UINT kCmdTogglePin = 102;
constexpr UINT kCmdCloseApp = 103;
constexpr UINT kCmdOpenSettings = 200;
constexpr UINT kCmdRefresh = 201;
constexpr UINT kCmdOpenConfig = 202;
constexpr UINT kCmdToggleMagnification = 203;
constexpr UINT kCmdToggleAutoHide = 204;
constexpr UINT kCmdToggleWindowPreview = 205;
constexpr UINT kCmdToggleStatusWidget = 206;
constexpr UINT kCmdSizeMini = 210;
constexpr UINT kCmdSizeSmall = 211;
constexpr UINT kCmdSizeMedium = 212;
constexpr UINT kCmdSizeLarge = 213;
constexpr UINT kCmdThemeLiquidGlass = 220;
constexpr UINT kCmdThemeClearGlass = 221;
constexpr UINT kCmdThemeFrostedLight = 222;
constexpr UINT kCmdThemeFrostedDark = 223;
constexpr UINT kCmdThemeSolidDark = 224;
constexpr UINT kCmdAnimStyleGenie = 230;
constexpr UINT kCmdAnimStyleScale = 231;
constexpr UINT kCmdAnimToggleOpenClose = 232;
constexpr UINT kCmdAnimToggleMaster = 233;
constexpr UINT kCmdExit = 299;

// State minimal untuk intersepsi klik tombol '-' (HTMINBUTTON) lewat WH_MOUSE_LL
// agar aplikasi tidak menyembunyikan jendela sebelum overlay Genie tampil (0% kedipan).
DockWindow* s_hookDock = nullptr;
HWND s_pendingMinHwnd = nullptr;
POINT s_pendingMinPt{};
ULONGLONG s_pendingMinTickMs = 0;

bool IsPointOnMinimizeButton(HWND root, HWND childUnder, POINT pt) {
    const LPARAM lp = MAKELPARAM(pt.x, pt.y);
    DWORD_PTR hit = 0;
    if (SendMessageTimeoutW(root, WM_NCHITTEST, 0, lp, SMTO_ABORTIFHUNG, 20, &hit) != 0) {
        if (hit == HTMINBUTTON) {
            return true;
        }
        if (hit == HTCLIENT && childUnder && childUnder != root) {
            DWORD_PTR childHit = 0;
            if (SendMessageTimeoutW(childUnder, WM_NCHITTEST, 0, lp, SMTO_ABORTIFHUNG, 20, &childHit) != 0) {
                if (childHit == HTMINBUTTON) {
                    return true;
                }
            }
        }
    }
    return false;
}

std::wstring FormatHResultHex(HRESULT hr) {
    std::wostringstream oss;
    oss << L"0x" << std::uppercase << std::hex << std::setw(8) << std::setfill(L'0')
        << static_cast<unsigned long>(hr);
    return oss.str();
}

// Implementasi minimal Gaussian Blur effect agar HostBackdropBrush bisa dipakai
// langsung di Windows.UI.Composition tanpa library pihak ketiga (seperti Win2D).
class GaussianBlurEffect : public winrt::implements<
    GaussianBlurEffect,
    winrt::Windows::Graphics::Effects::IGraphicsEffect,
    winrt::Windows::Graphics::Effects::IGraphicsEffectSource,
    ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop> {
public:
    explicit GaussianBlurEffect(float blurAmount) : m_blurAmount(blurAmount) {}

    void SetSource(winrt::Windows::Graphics::Effects::IGraphicsEffectSource const& source) {
        m_source = source;
    }

    // IGraphicsEffect
    winrt::hstring Name() const { return m_name; }
    void Name(winrt::hstring const& value) { m_name = value; }

    // IGraphicsEffectD2D1Interop
    IFACEMETHODIMP GetEffectId(GUID* id) noexcept override {
        if (!id) {
            return E_POINTER;
        }
        *id = CLSID_D2D1GaussianBlur;
        return S_OK;
    }

    IFACEMETHODIMP GetNamedPropertyMapping(
        LPCWSTR name,
        UINT* index,
        ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING* mapping) noexcept override {
        if (!name || !index || !mapping) {
            return E_POINTER;
        }
        if (wcscmp(name, L"BlurAmount") == 0) {
            *index = D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION;
            *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
            return S_OK;
        }
        if (wcscmp(name, L"Optimization") == 0) {
            *index = D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION;
            *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
            return S_OK;
        }
        if (wcscmp(name, L"BorderMode") == 0) {
            *index = D2D1_GAUSSIANBLUR_PROP_BORDER_MODE;
            *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
            return S_OK;
        }
        return E_INVALIDARG;
    }

    IFACEMETHODIMP GetPropertyCount(UINT* count) noexcept override {
        if (!count) {
            return E_POINTER;
        }
        *count = 3;
        return S_OK;
    }

    IFACEMETHODIMP GetProperty(
        UINT index,
        ABI::Windows::Foundation::IPropertyValue** value) noexcept override {
        if (!value) {
            return E_POINTER;
        }
        *value = nullptr;
        try {
            winrt::Windows::Foundation::IInspectable boxed{ nullptr };
            switch (index) {
            case D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION:
                boxed = winrt::Windows::Foundation::PropertyValue::CreateSingle(m_blurAmount);
                break;
            case D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION:
                boxed = winrt::Windows::Foundation::PropertyValue::CreateUInt32(
                    static_cast<UINT32>(D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED));
                break;
            case D2D1_GAUSSIANBLUR_PROP_BORDER_MODE:
                boxed = winrt::Windows::Foundation::PropertyValue::CreateUInt32(
                    static_cast<UINT32>(D2D1_BORDER_MODE_HARD));
                break;
            default:
                return E_INVALIDARG;
            }
            *value = boxed.as<ABI::Windows::Foundation::IPropertyValue>().detach();
            return S_OK;
        } catch (const winrt::hresult_error& ex) {
            return ex.code();
        }
    }

    IFACEMETHODIMP GetSource(
        UINT index,
        ABI::Windows::Graphics::Effects::IGraphicsEffectSource** source) noexcept override {
        if (!source) {
            return E_POINTER;
        }
        *source = nullptr;
        if (index != 0 || !m_source) {
            return E_INVALIDARG;
        }
        try {
            *source = m_source.as<ABI::Windows::Graphics::Effects::IGraphicsEffectSource>().detach();
            return S_OK;
        } catch (const winrt::hresult_error& ex) {
            return ex.code();
        }
    }

    IFACEMETHODIMP GetSourceCount(UINT* count) noexcept override {
        if (!count) {
            return E_POINTER;
        }
        *count = 1;
        return S_OK;
    }

private:
    winrt::hstring m_name{ L"WinDockBackdropBlur" };
    float m_blurAmount = 20.0f;
    winrt::Windows::Graphics::Effects::IGraphicsEffectSource m_source{ nullptr };
};

D2D1_COLOR_F ColorFromKey(const std::wstring& key) {
    static constexpr D2D1_COLOR_F kPalette[] = {
        { 0.22f, 0.52f, 0.96f, 1.0f },
        { 0.16f, 0.72f, 0.55f, 1.0f },
        { 0.92f, 0.45f, 0.24f, 1.0f },
        { 0.62f, 0.36f, 0.92f, 1.0f },
        { 0.90f, 0.30f, 0.48f, 1.0f },
        { 0.20f, 0.68f, 0.86f, 1.0f }
    };
    std::size_t hash = 2166136261u;
    for (wchar_t ch : key) {
        hash ^= static_cast<std::size_t>(ch);
        hash *= 16777619u;
    }
    return kPalette[hash % std::size(kPalette)];
}

bool SameItemList(const std::vector<DockItem>& a, const std::vector<DockItem>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].appKey != b[i].appKey ||
            a[i].name != b[i].name ||
            a[i].isPinned != b[i].isPinned ||
            a[i].isRunning != b[i].isRunning ||
            a[i].isActive != b[i].isActive ||
            a[i].allMinimized != b[i].allMinimized ||
            a[i].windows.size() != b[i].windows.size()) {
            return false;
        }
    }
    return true;
}

} // namespace

struct DockWindow::CompositionState {
    winrt::Windows::System::DispatcherQueueController dispatcherController{ nullptr };
    winrt::Windows::UI::Composition::Compositor compositor{ nullptr };
    winrt::Windows::UI::Composition::Desktop::DesktopWindowTarget desktopTarget{ nullptr };
    winrt::Windows::UI::Composition::ContainerVisual rootVisual{ nullptr };
    winrt::Windows::UI::Composition::SpriteVisual backdropVisual{ nullptr };
    winrt::Windows::UI::Composition::CompositionEffectBrush backdropBrush{ nullptr };
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry clipGeom{ nullptr };
    winrt::Windows::UI::Composition::SpriteVisual contentVisual{ nullptr };
};

DockWindow::DockWindow() {
    QueryPerformanceFrequency(&m_qpcFreq);
}

DockWindow::~DockWindow() {
    Shutdown();
}

bool DockWindow::CreateTextResources() {
    HRESULT hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(m_dwriteFactory.put()));
    if (FAILED(hr)) {
        return false;
    }

    hr = m_dwriteFactory->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        12.5f,
        L"en-us",
        m_tooltipFormat.put());
    if (FAILED(hr)) {
        return false;
    }
    m_tooltipFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    m_tooltipFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    m_tooltipFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    hr = m_dwriteFactory->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        22.0f,
        L"en-us",
        m_monogramFormat.put());
    if (FAILED(hr)) {
        return false;
    }
    m_monogramFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    m_monogramFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    m_monogramFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    return true;
}

bool DockWindow::BindSwapChainTarget() {
    if (!m_gfx || !m_gfx->d2dContext || !m_swapChain) {
        return false;
    }

    m_gfx->d2dContext->SetTarget(nullptr);
    m_targetBitmap = nullptr;

    winrt::com_ptr<IDXGISurface> backBuffer;
    HRESULT hr = m_swapChain->GetBuffer(0, __uuidof(IDXGISurface), backBuffer.put_void());
    if (FAILED(hr)) {
        return false;
    }

    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        m_dpi,
        m_dpi);

    hr = m_gfx->d2dContext->CreateBitmapFromDxgiSurface(
        backBuffer.get(), &props, m_targetBitmap.put());
    if (FAILED(hr)) {
        return false;
    }

    m_gfx->d2dContext->SetDpi(m_dpi, m_dpi);
    m_gfx->d2dContext->SetTarget(m_targetBitmap.get());
    return true;
}

bool DockWindow::InitializePresentation(std::wstring& outError) {
    winrt::com_ptr<IDXGIAdapter> adapter;
    HRESULT hr = m_gfx->dxgiDevice->GetAdapter(adapter.put());
    if (FAILED(hr)) {
        outError = L"GetAdapter untuk Dock gagal.";
        return false;
    }

    winrt::com_ptr<IDXGIFactory2> dxgiFactory;
    hr = adapter->GetParent(__uuidof(IDXGIFactory2), dxgiFactory.put_void());
    if (FAILED(hr)) {
        outError = L"GetParent(IDXGIFactory2) untuk Dock gagal.";
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = std::max(1u, m_widthPx);
    scDesc.Height = std::max(1u, m_heightPx);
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
        m_gfx->d3dDevice.get(), &scDesc, nullptr, m_swapChain.put());
    if (FAILED(hr)) {
        outError = L"CreateSwapChainForComposition untuk Dock gagal.";
        return false;
    }

    // Coba efek real blur kaca via Windows.UI.Composition (HostBackdropBrush + GaussianBlur).
    m_usingHostBackdrop = false;
    m_canAnimateBlur = false;
    const wchar_t* stage = L"CreateDispatcherQueueController";
    try {
        namespace wuc = winrt::Windows::UI::Composition;

        auto comp = std::make_unique<CompositionState>();

        // Saat DQTYPE_THREAD_CURRENT, Windows SDK mewajibkan apartmentType = DQTAT_COM_NONE
        // karena thread ini sudah diinisialisasi sebagai STA lewat winrt::init_apartment.
        if (!winrt::Windows::System::DispatcherQueue::GetForCurrentThread()) {
            DispatcherQueueOptions dqOptions{};
            dqOptions.dwSize = sizeof(dqOptions);
            dqOptions.threadType = DQTYPE_THREAD_CURRENT;
            dqOptions.apartmentType = DQTAT_COM_NONE;

            ABI::Windows::System::IDispatcherQueueController* rawController = nullptr;
            const HRESULT dqHr = CreateDispatcherQueueController(dqOptions, &rawController);
            winrt::check_hresult(dqHr);
            if (rawController) {
                winrt::attach_abi(comp->dispatcherController, rawController);
            }
        }

        stage = L"CreateCompositor";
        comp->compositor = wuc::Compositor();

        stage = L"CreateDesktopWindowTarget";
        auto desktopInterop = comp->compositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
        winrt::check_hresult(desktopInterop->CreateDesktopWindowTarget(
            m_hwnd,
            TRUE,
            reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(
                winrt::put_abi(comp->desktopTarget))));

        comp->rootVisual = comp->compositor.CreateContainerVisual();
        comp->desktopTarget.Root(comp->rootVisual);

        // Layer 1: Blur kaca membulat di belakang kapsul Dock.
        stage = L"CreateEffectFactory";
        const auto& initialTheme = GetThemeStyle(m_config.theme);
        const float initialBlur = initialTheme.useBackdropBlur ? initialTheme.blurRadius : 20.0f;

        auto blurEffect = winrt::make_self<GaussianBlurEffect>(initialBlur);
        blurEffect->SetSource(wuc::CompositionEffectSourceParameter(L"source"));

        wuc::CompositionEffectFactory effectFactory{ nullptr };
        bool dynamicBlur = false;
        try {
            auto animProps = winrt::single_threaded_vector<winrt::hstring>({ L"WinDockBackdropBlur.BlurAmount" });
            auto candidate = comp->compositor.CreateEffectFactory(*blurEffect, animProps);
            if (candidate) {
                const auto status = candidate.LoadStatus();
                if (status == wuc::CompositionEffectFactoryLoadStatus::Success ||
                    status == wuc::CompositionEffectFactoryLoadStatus::Pending) {
                    effectFactory = candidate;
                    dynamicBlur = true;
                }
            }
        } catch (const winrt::hresult_error&) {
        }

        if (!effectFactory) {
            auto staticFactory = comp->compositor.CreateEffectFactory(*blurEffect);
            if (!staticFactory) {
                m_backdropStatus = L"Fallback IDCompositionDevice (stage=CreateEffectFactory, staticFactory=null)";
                throw winrt::hresult_error(E_FAIL);
            }
            const auto status = staticFactory.LoadStatus();
            if (status != wuc::CompositionEffectFactoryLoadStatus::Success &&
                status != wuc::CompositionEffectFactoryLoadStatus::Pending) {
                const HRESULT extHr = staticFactory.ExtendedError().value;
                m_backdropStatus = L"Fallback IDCompositionDevice (stage=CreateEffectFactory, loadStatus=" +
                                   std::to_wstring(static_cast<int>(status)) +
                                   L", hr=" + FormatHResultHex(extHr) + L")";
                throw winrt::hresult_error(extHr);
            }
            effectFactory = staticFactory;
        }

        stage = L"CreateHostBackdropBrush";
        comp->backdropBrush = effectFactory.CreateBrush();
        comp->backdropBrush.SetSourceParameter(L"source", comp->compositor.CreateHostBackdropBrush());

        comp->backdropVisual = comp->compositor.CreateSpriteVisual();
        comp->backdropVisual.Brush(comp->backdropBrush);

        comp->clipGeom = comp->compositor.CreateRoundedRectangleGeometry();
        comp->backdropVisual.Clip(comp->compositor.CreateGeometricClip(comp->clipGeom));
        comp->rootVisual.Children().InsertAtTop(comp->backdropVisual);

        // Layer 2: SwapChain Direct2D (ikon, highlight kaca, border, tooltip, indikator).
        stage = L"CreateCompositionSurfaceForSwapChain";
        auto compInterop = comp->compositor.as<ABI::Windows::UI::Composition::ICompositorInterop>();
        wuc::ICompositionSurface surface{ nullptr };
        winrt::check_hresult(compInterop->CreateCompositionSurfaceForSwapChain(
            m_swapChain.get(),
            reinterpret_cast<ABI::Windows::UI::Composition::ICompositionSurface**>(
                winrt::put_abi(surface))));

        auto surfaceBrush = comp->compositor.CreateSurfaceBrush(surface);
        surfaceBrush.Stretch(wuc::CompositionStretch::Fill);

        comp->contentVisual = comp->compositor.CreateSpriteVisual();
        comp->contentVisual.Brush(surfaceBrush);
        comp->rootVisual.Children().InsertAtTop(comp->contentVisual);

        m_comp = std::move(comp);
        m_usingHostBackdrop = true;
        m_canAnimateBlur = dynamicBlur;
        m_backdropStatus = dynamicBlur
            ? L"Windows.UI.Composition HostBackdropBrush + GaussianBlur (dinamis)"
            : L"Windows.UI.Composition HostBackdropBrush + GaussianBlur (statis)";
        ApplyThemeToBackdrop();
    } catch (const winrt::hresult_error& ex) {
        if (m_backdropStatus.empty()) {
            m_backdropStatus = std::wstring(L"Fallback IDCompositionDevice (stage=") + stage +
                               L", hr=" + FormatHResultHex(ex.code()) + L")";
        }
        m_comp.reset();
        m_usingHostBackdrop = false;
        m_canAnimateBlur = false;
    }

    // Fallback aman ke IDCompositionDevice biasa jika real backdrop blur tidak didukung.
    if (!m_usingHostBackdrop) {
        if (FAILED(hr = m_gfx->dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, m_fallbackTarget.put())) ||
            FAILED(hr = m_gfx->dcompDevice->CreateVisual(m_fallbackVisual.put())) ||
            FAILED(hr = m_fallbackVisual->SetContent(m_swapChain.get())) ||
            FAILED(hr = m_fallbackTarget->SetRoot(m_fallbackVisual.get()))) {
            outError = L"Inisialisasi DirectComposition fallback untuk Dock gagal.";
            return false;
        }
        m_gfx->dcompDevice->Commit();
    }

    if (!BindSwapChainTarget()) {
        outError = L"BindSwapChainTarget untuk Dock gagal.";
        return false;
    }

    return true;
}

bool DockWindow::Initialize(
    HINSTANCE hInstance,
    windock::core::GraphicsContext& gfx,
    const std::wstring& configPath,
    windock::taskbar::TaskbarGuard* taskbarGuard,
    std::wstring& outError) {
    Shutdown();

    m_hInstance = hInstance;
    m_gfx = &gfx;
    m_taskbarGuard = taskbarGuard;
    m_configPath = configPath;
    m_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    bool createdDefault = false;
    m_config = settings::LoadConfig(m_configPath, createdDefault);

    // Sinkronkan status auto-start dengan Windows Registry (HKCU\...\Run).
    const bool regAutoStart = settings::IsAutoStartEnabled();
    if (m_config.autoStart != regAutoStart) {
        m_config.autoStart = regAutoStart;
        settings::SaveConfig(m_configPath, m_config);
    } else if (m_config.autoStart) {
        std::wstring ignoredErr;
        settings::SetAutoStartEnabled(true, ignoredErr);
    }

    m_autoHideProgress = m_config.autoHide ? 1.0f : 0.0f;
    m_autoHideTarget = m_autoHideProgress;

    if (!CreateTextResources()) {
        outError = L"Gagal membuat resource DirectWrite untuk Dock.";
        return false;
    }

    if (!m_iconLoader.Initialize(m_gfx->d2dContext.get())) {
        outError = L"Gagal menginisialisasi WIC IconLoader.";
        return false;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kDockClassName;
    if (!RegisterClassExW(&wc)) {
        outError = L"Gagal mendaftarkan window class WinDock.";
        return false;
    }
    m_classRegistered = true;

    m_dpi = static_cast<float>(GetDpiForSystem());
    m_widthPx = 320;
    m_heightPx = 160;

    // Anti focus-steal, selalu di atas, tanpa tombol taskbar sendiri, dan tanpa redirection bitmap.
    constexpr DWORD kExStyle =
        WS_EX_NOREDIRECTIONBITMAP |
        WS_EX_TOPMOST |
        WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE;

    m_hwnd = CreateWindowExW(
        kExStyle,
        kDockClassName,
        kDockTitle,
        WS_POPUP,
        0, 0,
        static_cast<int>(m_widthPx),
        static_cast<int>(m_heightPx),
        nullptr,
        nullptr,
        hInstance,
        this);
    if (!m_hwnd) {
        outError = L"Gagal membuat jendela WinDock.";
        return false;
    }

    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));

    // Wajib pada Windows 11 agar HWND Win32 (WS_EX_NOREDIRECTIONBITMAP) diizinkan
    // menyampel area desktop di belakang jendela lewat HostBackdropBrush.
    const BOOL useHostBackdrop = TRUE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &useHostBackdrop, sizeof(useHostBackdrop));

    CreateAutoHideSensorWindow();

    if (!InitializePresentation(outError)) {
        Shutdown();
        return false;
    }

    // Inisialisasi kapsul indikator jam, tanggal, dan baterai (berbagi Compositor milik DockWindow).
    {
        void* sharedCompAbi = (m_comp && m_usingHostBackdrop && m_comp->compositor)
            ? winrt::get_abi(m_comp->compositor)
            : nullptr;
        std::wstring statusErr;
        (void)m_statusWidget.Initialize(
            m_hInstance, *m_gfx, m_dwriteFactory.get(), sharedCompAbi, m_config.theme, statusErr);
    }

    // Hotkey keluar darurat sementara selama Fase 2-3 (watchdog & restore hotkey penuh di Fase 4).
    RegisterHotKey(m_hwnd, kExitHotkeyId, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'Q');

    // Inisialisasi mesin animasi jendela (Genie / Scale / Open / Close) dengan D3D11.1 state guard.
    std::wstring animErr;
    m_animatorReady = m_animator.Initialize(
        hInstance,
        m_gfx->d3dDevice.get(),
        m_gfx->d3dContext.get(),
        m_gfx->dxgiDevice.get(),
        m_gfx->dcompDevice.get(),
        animErr);
    if (m_animatorReady) {
        m_animatorStatus = L"D3D11.1 GenieAnimator siap (PrintWindow primer + WGC fallback)";
    } else {
        m_animatorStatus = L"Gagal inisialisasi GenieAnimator: " + animErr;
    }

    if (m_taskbarGuard) {
        m_taskbarGuard->SetNativeMinimizeAnimationDisabled(
            m_config.animationsEnabled && m_animatorReady);
    }

    // Inisialisasi popup preview multi-jendela bergaya glassmorphism (opsional — gagal tidak menghambat Dock).
    std::wstring previewErr;
    if (m_previewPopup.Initialize(hInstance, *m_gfx, m_dwriteFactory.get(), previewErr)) {
        m_previewPopup.SetCallbacks(
            [this](HWND targetHwnd, int itemIdx) {
                m_previewPopup.Hide();
                KillTimer(m_hwnd, kPreviewShowTimerId);
                KillTimer(m_hwnd, kPreviewHideTimerId);
                if (!targetHwnd || !IsWindow(targetHwnd)) {
                    return;
                }
                if (IsIconic(targetHwnd)) {
                    AnimateRestoreWindow(targetHwnd, itemIdx);
                } else if (targetHwnd == GetForegroundWindow()) {
                    bool isElevated = false;
                    if (itemIdx >= 0 && itemIdx < static_cast<int>(m_items.size())) {
                        isElevated = m_items[static_cast<std::size_t>(itemIdx)].isElevated;
                    }
                    AnimateMinimizeWindow(targetHwnd, itemIdx, isElevated);
                } else {
                    SetForegroundWindow(targetHwnd);
                }
            },
            [this](HWND targetHwnd) {
                m_previewPopup.Hide();
                KillTimer(m_hwnd, kPreviewShowTimerId);
                KillTimer(m_hwnd, kPreviewHideTimerId);
                if (!targetHwnd || !IsWindow(targetHwnd)) {
                    return;
                }
                if (m_config.animationsEnabled &&
                    m_config.openCloseAnimationsEnabled &&
                    m_animatorReady &&
                    IsWindowVisible(targetHwnd) &&
                    !IsIconic(targetHwnd)) {
                    auto snap = CaptureBestSnapshot(targetHwnd, false, kActiveSnapshotMaxDim);
                    if (snap.ok) {
                        StoreSnapshotInCache(targetHwnd, std::move(snap), false);
                        m_knownOpenHwnds.insert(targetHwnd);
                    }
                }
                PostMessageW(targetHwnd, WM_CLOSE, 0, 0);
            },
            [this]() {
                KillTimer(m_hwnd, kPreviewHideTimerId);
                KillTimer(m_hwnd, kAutoHideDelayTimerId);
                if (m_config.autoHide) {
                    m_autoHideTarget = 0.0f;
                }
            },
            [this]() {
                if (!m_mouseInside) {
                    SetTimer(m_hwnd, kPreviewHideTimerId, kPreviewHideDelayMs, nullptr);
                    if (m_config.autoHide && !m_contextMenuOpen && m_bounces.empty()) {
                        SetTimer(m_hwnd, kAutoHideDelayTimerId, kAutoHideDelayMs, nullptr);
                    }
                }
            });
    }

    // Mulai hook event window + deteksi taskbar muncul ulang + event animasi jendela.
    m_tracker.StartHooks(m_hwnd, WM_APP_TRACKER_EVENT, WM_APP_TRAY_SHOWN, WM_APP_ANIM_EVENT);

    RefreshItems(true);

    // Daftarkan seluruh window yang sudah terbuka saat startup agar tidak memicu animasi Open palsu.
    m_knownOpenHwnds.clear();
    for (const auto& item : m_items) {
        for (HWND w : item.windows) {
            if (IsWindow(w)) {
                m_knownOpenHwnds.insert(w);
            }
        }
    }
    UpdateFullscreenVisibility();
    UpdateMinimizeMouseHook();
    ScheduleIdleTrim(2000);
    if (!m_hiddenForFullscreen) {
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    }
    UpdateStatusWidgetVisibility();

    return true;
}

bool DockWindow::IsDockVisualAnimationActive() const noexcept {
    if (m_hiddenForFullscreen || m_hiddenForStartMenu) {
        return false;
    }
    if (!m_bounces.empty()) {
        return true;
    }
    if (std::fabs(m_autoHideProgress - m_autoHideTarget) > 0.001f) {
        return true;
    }
    if (m_config.magnificationEnabled) {
        const float targetHover = m_mouseInside ? 1.0f : 0.0f;
        if (std::fabs(m_hoverStrength - targetHover) > 0.001f) {
            return true;
        }
    } else if (m_hoverStrength > 0.001f) {
        return true;
    }

    for (const auto& item : m_items) {
        if (std::fabs(item.currentScale - item.targetScale) > 0.001f) {
            return true;
        }
    }
    return false;
}

bool DockWindow::IsAnimationActive() const noexcept {
    return IsDockVisualAnimationActive() || m_animator.IsPlaying();
}

int DockWindow::RunMessageLoop() {
    MSG msg{};
    for (;;) {
        if (IsAnimationActive()) {
            // Mode animasi aktif: pompa pesan non-blocking & sinkron VBlank monitor.
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    return static_cast<int>(msg.wParam);
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!m_hwnd) {
                break;
            }
            const bool dockAnim = IsDockVisualAnimationActive();
            const bool winAnim = m_animator.IsPlaying();
            if (dockAnim) {
                TickAnimationAndRender();
                if (m_animator.IsPlaying()) {
                    m_animator.Tick(false);
                }
            } else if (winAnim) {
                m_hasAnimTick = false;
                m_animator.Tick(true);
            } else {
                m_hasAnimTick = false;
            }
            if (winAnim && !m_animator.IsPlaying()) {
                ScheduleIdleTrim();
            }
        } else {
            // Mode diam: tidur total di GetMessageW (CPU idle ~0%).
            m_hasAnimTick = false;
            const BOOL ret = GetMessageW(&msg, nullptr, 0, 0);
            if (ret <= 0) {
                return static_cast<int>(msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return static_cast<int>(msg.wParam);
}

void DockWindow::Shutdown() {
    if (m_hwnd) {
        KillTimer(m_hwnd, kDebounceTimerId);
        KillTimer(m_hwnd, kAutoHideDelayTimerId);
        KillTimer(m_hwnd, kSnapshotTimerId);
        KillTimer(m_hwnd, kPendingOpenTimerId);
        KillTimer(m_hwnd, kPreviewShowTimerId);
        KillTimer(m_hwnd, kPreviewHideTimerId);
        KillTimer(m_hwnd, kIdleTrimTimerId);
        KillTimer(m_hwnd, kConfigSaveTimerId);
        UnregisterHotKey(m_hwnd, kExitHotkeyId);
    }

    if (m_configSavePending && !m_configPath.empty()) {
        settings::SaveConfig(m_configPath, m_config);
        m_configSavePending = false;
    }

    m_settingsWindow.Shutdown();
    m_tracker.StopHooks();
    if (m_mouseHook) {
        UnhookWindowsHookEx(m_mouseHook);
        m_mouseHook = nullptr;
    }
    s_hookDock = nullptr;
    s_pendingMinHwnd = nullptr;
    s_pendingMinTickMs = 0;
    m_previewPopup.Shutdown();
    m_statusWidget.Shutdown();
    m_pendingPreviewAppKey.clear();
    m_animator.Cancel();
    m_animator.Shutdown();
    m_animatorReady = false;
    m_animatorStatus.clear();
    m_snapshotCache.clear();
    m_knownOpenHwnds.clear();
    m_pendingSnapshotHwnd = nullptr;
    m_pendingOpenHwnd = nullptr;
    m_suppressMinimizeHwnd = nullptr;
    m_suppressMinimizeUntilMs = 0;
    m_suppressRestoreHwnd = nullptr;
    m_suppressRestoreUntilMs = 0;
    m_recentMinimizedHwnd = nullptr;
    m_recentMinimizedUntilMs = 0;
    m_iconLoader.Shutdown();
    m_bounces.clear();

    if (m_gfx && m_gfx->d2dContext) {
        m_gfx->d2dContext->SetTarget(nullptr);
    }
    m_targetBitmap = nullptr;

    m_fallbackVisual = nullptr;
    m_fallbackTarget = nullptr;

    if (m_comp) {
        m_comp->contentVisual = nullptr;
        m_comp->backdropBrush = nullptr;
        m_comp->backdropVisual = nullptr;
        m_comp->clipGeom = nullptr;
        m_comp->rootVisual = nullptr;
        m_comp->desktopTarget = nullptr;
        m_comp->compositor = nullptr;
        if (m_comp->dispatcherController) {
            try {
                (void)m_comp->dispatcherController.ShutdownQueueAsync();
            } catch (const winrt::hresult_error&) {
            }
            m_comp->dispatcherController = nullptr;
        }
        m_comp.reset();
    }

    m_swapChain = nullptr;
    m_monogramFormat = nullptr;
    m_tooltipFormat = nullptr;
    m_dwriteFactory = nullptr;

    DestroyAutoHideSensorWindow();

    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_classRegistered && m_hInstance) {
        UnregisterClassW(kDockClassName, m_hInstance);
        m_classRegistered = false;
    }

    m_items.clear();
    m_hoveredIndex = -1;
    m_mouseInside = false;
    m_trackingMouseLeave = false;
    m_hoverStrength = 0.0f;
    m_autoHideProgress = 0.0f;
    m_autoHideTarget = 0.0f;
    m_autoHideRevealGraceUntilMs = 0;
    m_contextMenuOpen = false;
    m_hasTooltipRect = false;
    m_lastRegionMode = -1;
    m_visibleBottomPx = 0;
    m_sensorVisible = false;
    m_sensorIgnoreSamePt = false;
    m_lastSensorRect = {};
    m_hasAnimTick = false;
    m_usingHostBackdrop = false;
    m_canAnimateBlur = false;
    m_backdropStatus.clear();
    m_hiddenForStartMenu = false;
    m_taskbarGuard = nullptr;
    m_gfx = nullptr;
}

void DockWindow::ApplyThemeToBackdrop() {
    if (!m_comp || !m_usingHostBackdrop || !m_comp->backdropVisual) {
        return;
    }
    const auto& theme = GetThemeStyle(m_config.theme);
    m_comp->backdropVisual.IsVisible(theme.useBackdropBlur);
    if (m_canAnimateBlur && m_comp->backdropBrush && theme.useBackdropBlur) {
        try {
            m_comp->backdropBrush.Properties().InsertScalar(
                L"WinDockBackdropBlur.BlurAmount", theme.blurRadius);
        } catch (const winrt::hresult_error&) {
        }
    }
}

void DockWindow::UpdateBackdropVisibility(float visAlpha) {
    if (!m_comp || !m_usingHostBackdrop || !m_comp->backdropVisual) {
        return;
    }
    const auto& theme = GetThemeStyle(m_config.theme);
    const bool show = theme.useBackdropBlur && visAlpha > 0.002f;
    m_comp->backdropVisual.IsVisible(show);
    if (show) {
        m_comp->backdropVisual.Opacity(visAlpha);
    }
}

void DockWindow::StartBounce(const std::wstring& appKey, int maxCycles) {
    if (appKey.empty()) {
        return;
    }
    BounceState state{};
    state.elapsedSec = 0.0;
    state.maxDurationSec = (maxCycles == 1) ? 1.5 : kBounceMaxDurationSec;
    state.maxCycles = maxCycles;
    state.stopRequested = false;
    m_bounces[appKey] = state;
    m_hasAnimTick = false;
    if (m_config.autoHide) {
        KillTimer(m_hwnd, kAutoHideDelayTimerId);
        m_autoHideTarget = 0.0f;
    }
}

animation::AnimationStyle DockWindow::CurrentMinimizeStyle() const noexcept {
    return (settings::NormalizeAnimationStyle(m_config.minimizeAnimationStyle) == L"scale")
        ? animation::AnimationStyle::Scale
        : animation::AnimationStyle::Genie;
}

RECT DockWindow::GetIconScreenRect(int itemIndex) const {
    const float scale = m_dpi / 96.0f;
    HMONITOR monitor = m_hwnd
        ? MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTOPRIMARY)
        : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(monitor, &mi);

    if (itemIndex >= 0 && itemIndex < static_cast<int>(m_items.size()) && m_hwnd) {
        const auto& item = m_items[static_cast<std::size_t>(itemIndex)];
        const int iconPx = std::max(24, static_cast<int>(std::lround(m_effectiveIconDip * scale)));

        if (m_config.autoHide && m_autoHideProgress >= 0.5f) {
            POINT baseCenter{
                static_cast<LONG>(std::lround(item.baseCenterXDip * scale)),
                0
            };
            ClientToScreen(m_hwnd, &baseCenter);
            const int bottomY = mi.rcMonitor.bottom - 2;
            return RECT{
                baseCenter.x - iconPx / 2,
                bottomY - iconPx,
                baseCenter.x + iconPx / 2,
                bottomY
            };
        }

        POINT tl{
            static_cast<LONG>(std::lround(item.drawRectDip.left * scale)),
            static_cast<LONG>(std::lround(item.drawRectDip.top * scale))
        };
        POINT br{
            static_cast<LONG>(std::lround(item.drawRectDip.right * scale)),
            static_cast<LONG>(std::lround(item.drawRectDip.bottom * scale))
        };
        ClientToScreen(m_hwnd, &tl);
        ClientToScreen(m_hwnd, &br);
        if (br.x > tl.x && br.y > tl.y && tl.y < mi.rcMonitor.bottom) {
            return RECT{ tl.x, tl.y, br.x, br.y };
        }
    }

    const int cx = (mi.rcMonitor.left + mi.rcMonitor.right) / 2;
    const int size = std::max(32, static_cast<int>(std::lround(m_effectiveIconDip * scale)));
    const int bottomY = mi.rcMonitor.bottom - 8;
    return RECT{ cx - size / 2, bottomY - size, cx + size / 2, bottomY };
}

RECT DockWindow::FindIconScreenRectForHwnd(HWND hwnd) const {
    for (std::size_t i = 0; i < m_items.size(); ++i) {
        const auto& wins = m_items[i].windows;
        if (std::find(wins.begin(), wins.end(), hwnd) != wins.end()) {
            return GetIconScreenRect(static_cast<int>(i));
        }
    }
    return GetIconScreenRect(-1);
}

HWND DockWindow::OverlayInsertAfterHwnd() const noexcept {
    if (m_hwnd &&
        IsWindow(m_hwnd) &&
        IsWindowVisible(m_hwnd) &&
        !m_hiddenForFullscreen &&
        !m_hiddenForStartMenu &&
        m_autoHideProgress < 0.5f) {
        return m_hwnd;
    }
    return HWND_TOPMOST;
}

capture::CapturedFrame DockWindow::CaptureBestSnapshot(HWND hwnd, bool allowWgcFallback, UINT maxDimension) {
    capture::CapturedFrame frame{};
    if (!m_gfx || !m_gfx->d3dDevice || !m_gfx->d3dContext || !m_gfx->dxgiDevice) {
        return frame;
    }
    frame = capture::CaptureWindowSnapshot(
        hwnd,
        m_gfx->d3dDevice.get(),
        m_gfx->d3dContext.get(),
        m_gfx->dxgiDevice.get(),
        capture::CaptureMethod::PrintWindow,
        250,
        maxDimension);
    if (!frame.ok && allowWgcFallback) {
        frame = capture::CaptureWindowSnapshot(
            hwnd,
            m_gfx->d3dDevice.get(),
            m_gfx->d3dContext.get(),
            m_gfx->dxgiDevice.get(),
            capture::CaptureMethod::Wgc,
            250,
            maxDimension);
    }
    return frame;
}

void DockWindow::PruneSnapshotCache() {
    for (auto it = m_snapshotCache.begin(); it != m_snapshotCache.end(); ) {
        if (!IsWindow(it->first)) {
            it = m_snapshotCache.erase(it);
        } else {
            ++it;
        }
    }

    auto eraseOldestActive = [&]() -> bool {
        auto victim = m_snapshotCache.end();
        for (auto it = m_snapshotCache.begin(); it != m_snapshotCache.end(); ++it) {
            if (it->second.wasMinimized) {
                continue;
            }
            if (victim == m_snapshotCache.end() || it->second.lastUsedSeq < victim->second.lastUsedSeq) {
                victim = it;
            }
        }
        if (victim != m_snapshotCache.end()) {
            m_snapshotCache.erase(victim);
            return true;
        }
        return false;
    };

    auto countActive = [&]() -> std::size_t {
        std::size_t n = 0;
        for (const auto& kv : m_snapshotCache) {
            if (!kv.second.wasMinimized) {
                ++n;
            }
        }
        return n;
    };

    // Batasi snapshot jendela aktif (non-minimized) agar memori GPU tetap hemat.
    while (countActive() > kMaxActiveSnapshots) {
        if (!eraseOldestActive()) {
            break;
        }
    }

    while (m_snapshotCache.size() > kMaxCachedSnapshots) {
        if (eraseOldestActive()) {
            continue;
        }
        auto victim = m_snapshotCache.end();
        for (auto it = m_snapshotCache.begin(); it != m_snapshotCache.end(); ++it) {
            if (victim == m_snapshotCache.end() || it->second.lastUsedSeq < victim->second.lastUsedSeq) {
                victim = it;
            }
        }
        if (victim == m_snapshotCache.end()) {
            break;
        }
        m_snapshotCache.erase(victim);
    }
}

void DockWindow::StoreSnapshotInCache(HWND hwnd, capture::CapturedFrame frame, bool wasMinimized) {
    if (!hwnd || !frame.ok || !frame.srv) {
        return;
    }
    CachedWindowSnapshot entry{};
    entry.frame = std::move(frame);
    entry.lastUsedSeq = ++m_snapshotSeq;
    entry.capturedTickMs = GetTickCount64();
    entry.wasMinimized = wasMinimized;
    m_snapshotCache[hwnd] = std::move(entry);
    PruneSnapshotCache();
}

void DockWindow::ScheduleSnapshotCapture(HWND hwnd, UINT delayMs) {
    if (!m_hwnd || !m_config.animationsEnabled || !m_animatorReady || m_hiddenForFullscreen) {
        return;
    }
    if (!hwnd || hwnd == m_hwnd || hwnd == m_animator.OverlayHwnd()) {
        return;
    }
    m_pendingSnapshotHwnd = hwnd;
    SetTimer(m_hwnd, kSnapshotTimerId, delayMs, nullptr);
}

void DockWindow::AnimateMinimizeWindow(HWND targetHwnd, int itemIndex, bool isElevated) {
    if (!targetHwnd || !IsWindow(targetHwnd) || isElevated) {
        return;
    }
    if (!m_config.animationsEnabled || !m_animatorReady || m_hiddenForFullscreen || m_hiddenForStartMenu) {
        ShowWindow(targetHwnd, SW_MINIMIZE);
        return;
    }

    auto snap = CaptureBestSnapshot(targetHwnd, true, kMinimizeSnapshotMaxDim);
    if (!snap.ok) {
        ShowWindow(targetHwnd, SW_MINIMIZE);
        return;
    }

    StoreSnapshotInCache(targetHwnd, std::move(snap), true);
    auto it = m_snapshotCache.find(targetHwnd);
    if (it == m_snapshotCache.end()) {
        ShowWindow(targetHwnd, SW_MINIMIZE);
        return;
    }

    m_suppressMinimizeHwnd = targetHwnd;
    m_suppressMinimizeUntilMs = GetTickCount64() + 1200;

    animation::AnimationRequest req{};
    req.frame = &it->second.frame;
    req.targetDockRect = GetIconScreenRect(itemIndex);
    req.style = CurrentMinimizeStyle();
    req.reverse = false;
    req.durationMs = kMinimizeDurationMs;
    req.insertAfterHwnd = OverlayInsertAfterHwnd();
    req.holdAfterEndMs = 0.0;
    req.onFirstFramePresented = [targetHwnd]() {
        if (IsWindow(targetHwnd)) {
            ShowWindow(targetHwnd, SW_MINIMIZE);
        }
    };

    std::wstring err;
    if (!m_animator.Start(req, err)) {
        m_suppressMinimizeHwnd = nullptr;
        ShowWindow(targetHwnd, SW_MINIMIZE);
    }
}

void DockWindow::AnimateRestoreWindow(HWND targetHwnd, int itemIndex) {
    if (!targetHwnd || !IsWindow(targetHwnd)) {
        return;
    }
    auto normalRestore = [targetHwnd]() {
        ShowWindow(targetHwnd, SW_RESTORE);
        SetForegroundWindow(targetHwnd);
    };

    if (!m_config.animationsEnabled || !m_animatorReady || m_hiddenForFullscreen || m_hiddenForStartMenu) {
        normalRestore();
        return;
    }

    auto it = m_snapshotCache.find(targetHwnd);
    if (it == m_snapshotCache.end() || !it->second.frame.ok || !it->second.frame.srv) {
        normalRestore();
        return;
    }

    it->second.lastUsedSeq = ++m_snapshotSeq;
    it->second.wasMinimized = false;

    m_suppressRestoreHwnd = targetHwnd;
    m_suppressRestoreUntilMs = GetTickCount64() + 1200;

    animation::AnimationRequest req{};
    req.frame = &it->second.frame;
    req.targetDockRect = GetIconScreenRect(itemIndex);
    req.style = CurrentMinimizeStyle();
    req.reverse = true;
    req.durationMs = kRestoreDurationMs;
    req.insertAfterHwnd = OverlayInsertAfterHwnd();
    req.holdAfterEndMs = -1.0; // Otomatis 55 ms anti-flicker hold
    req.onLastFramePresented = [this, targetHwnd]() {
        if (IsWindow(targetHwnd)) {
            ShowWindow(targetHwnd, SW_RESTORE);
            SetForegroundWindow(targetHwnd);
            ScheduleSnapshotCapture(targetHwnd, 260);
        }
    };

    std::wstring err;
    if (!m_animator.Start(req, err)) {
        m_suppressRestoreHwnd = nullptr;
        normalRestore();
    }
}

void DockWindow::HandleWindowAnimEvent(tracker::WindowAnimEvent ev, HWND hwnd) {
    if (!hwnd || hwnd == m_hwnd || hwnd == m_animator.OverlayHwnd()) {
        return;
    }

    const ULONGLONG nowMs = GetTickCount64();

    switch (ev) {
    case tracker::WindowAnimEvent::MinimizeStart: {
        m_recentMinimizedHwnd = hwnd;
        m_recentMinimizedUntilMs = nowMs + 800;

        if (m_suppressMinimizeHwnd == hwnd && nowMs <= m_suppressMinimizeUntilMs) {
            m_suppressMinimizeHwnd = nullptr;
            return;
        }
        if (!m_config.animationsEnabled || !m_animatorReady || m_hiddenForFullscreen || m_hiddenForStartMenu) {
            return;
        }
        auto it = m_snapshotCache.find(hwnd);
        if (it == m_snapshotCache.end() || !it->second.frame.ok || !it->second.frame.srv) {
            return;
        }
        it->second.lastUsedSeq = ++m_snapshotSeq;
        it->second.wasMinimized = true;

        animation::AnimationRequest req{};
        req.frame = &it->second.frame;
        req.targetDockRect = FindIconScreenRectForHwnd(hwnd);
        req.style = CurrentMinimizeStyle();
        req.reverse = false;
        req.initialProgress = 0.08f;
        req.durationMs = 310.0;
        req.insertAfterHwnd = OverlayInsertAfterHwnd();
        req.holdAfterEndMs = 0.0;

        std::wstring err;
        (void)m_animator.Start(req, err);
        break;
    }

    case tracker::WindowAnimEvent::TitleOrBoundsChanged: {
        if (!m_config.animationsEnabled ||
            !m_animatorReady ||
            m_hiddenForFullscreen ||
            m_animator.IsPlaying() ||
            !tracker::WindowTracker::IsTrackableAppWindow(hwnd, m_hwnd) ||
            IsIconic(hwnd)) {
            return;
        }
        auto it = m_snapshotCache.find(hwnd);
        const RECT curBounds = capture::GetVisibleWindowBounds(hwnd);
        const bool boundsChanged = (it == m_snapshotCache.end()) ||
                                   !EqualRect(&curBounds, &it->second.frame.frameBounds);
        if (boundsChanged) {
            ScheduleSnapshotCapture(hwnd, 240);
        }
        break;
    }

    case tracker::WindowAnimEvent::MinimizeEnd: {
        m_knownOpenHwnds.insert(hwnd);
        if (m_suppressRestoreHwnd == hwnd && nowMs <= m_suppressRestoreUntilMs) {
            m_suppressRestoreHwnd = nullptr;
            return;
        }
        ScheduleSnapshotCapture(hwnd, 260);
        break;
    }

    case tracker::WindowAnimEvent::FocusOrMoveEnd: {
        if (tracker::WindowTracker::IsTrackableAppWindow(hwnd, m_hwnd) && !IsIconic(hwnd)) {
            m_knownOpenHwnds.insert(hwnd);
            ScheduleSnapshotCapture(hwnd, 220);
        }
        break;
    }

    case tracker::WindowAnimEvent::Show: {
        if (!m_config.animationsEnabled ||
            !m_config.openCloseAnimationsEnabled ||
            !m_animatorReady ||
            m_hiddenForFullscreen ||
            m_hiddenForStartMenu) {
            return;
        }
        if (m_knownOpenHwnds.find(hwnd) != m_knownOpenHwnds.end()) {
            return;
        }
        if (!tracker::WindowTracker::IsTrackableAppWindow(hwnd, m_hwnd) || IsIconic(hwnd) || IsZoomed(hwnd)) {
            return;
        }
        m_pendingOpenHwnd = hwnd;
        SetTimer(m_hwnd, kPendingOpenTimerId, 60, nullptr);
        break;
    }

    case tracker::WindowAnimEvent::HideOrDestroy: {
        if (m_recentMinimizedHwnd == hwnd && nowMs <= m_recentMinimizedUntilMs) {
            return;
        }
        if (IsWindow(hwnd) && IsIconic(hwnd)) {
            return;
        }

        const bool wasKnown = (m_knownOpenHwnds.find(hwnd) != m_knownOpenHwnds.end());
        auto cacheIt = m_snapshotCache.find(hwnd);
        const bool hadCache = (cacheIt != m_snapshotCache.end());
        if (!wasKnown && !hadCache) {
            return;
        }

        m_knownOpenHwnds.erase(hwnd);
        if (m_pendingOpenHwnd == hwnd) {
            m_pendingOpenHwnd = nullptr;
            KillTimer(m_hwnd, kPendingOpenTimerId);
        }

        if (hadCache &&
            !cacheIt->second.wasMinimized &&
            m_config.animationsEnabled &&
            m_config.openCloseAnimationsEnabled &&
            m_animatorReady &&
            !m_hiddenForFullscreen &&
            !m_hiddenForStartMenu &&
            cacheIt->second.frame.ok &&
            cacheIt->second.frame.srv) {
            animation::AnimationRequest req{};
            req.frame = &cacheIt->second.frame;
            req.targetDockRect = cacheIt->second.frame.frameBounds;
            req.style = animation::AnimationStyle::CloseScaleFade;
            req.reverse = false;
            req.durationMs = kCloseDurationMs;
            req.insertAfterHwnd = OverlayInsertAfterHwnd();
            req.holdAfterEndMs = 0.0;

            std::wstring err;
            (void)m_animator.Start(req, err);
        }

        if (hadCache) {
            m_snapshotCache.erase(cacheIt);
        }
        break;
    }
    }
}

std::wstring DockWindow::FormatTooltipText(const DockItem& item) const {
    if (item.windows.size() > 1) {
        return item.name + L" (" + std::to_wstring(item.windows.size()) + L")";
    }
    return item.name;
}

void DockWindow::OpenPreviewForItem(int itemIndex) {
    if (!m_config.windowPreviewEnabled ||
        m_hiddenForFullscreen ||
        m_hiddenForStartMenu ||
        m_contextMenuOpen ||
        itemIndex < 0 ||
        itemIndex >= static_cast<int>(m_items.size())) {
        return;
    }

    const auto& item = m_items[static_cast<std::size_t>(itemIndex)];
    if (!item.isRunning || item.windowInfos.empty()) {
        m_previewPopup.Hide();
        return;
    }

    std::vector<PreviewWindowCardInput> cards;
    cards.reserve(item.windowInfos.size());
    for (const auto& info : item.windowInfos) {
        if (!IsWindow(info.hwnd)) {
            continue;
        }
        PreviewWindowCardInput card{};
        card.hwnd = info.hwnd;
        card.title = info.title.empty() ? item.name : info.title;
        card.isMinimized = (IsIconic(info.hwnd) != FALSE);
        card.isForeground = (info.hwnd == GetForegroundWindow());
        card.isElevated = info.isElevated;

        if (!card.isMinimized) {
            card.snapshot = CaptureBestSnapshot(info.hwnd, false, kPreviewSnapshotMaxDim);
        } else {
            auto cacheIt = m_snapshotCache.find(info.hwnd);
            if (cacheIt != m_snapshotCache.end() && cacheIt->second.frame.ok) {
                card.snapshot = cacheIt->second.frame;
            }
        }
        cards.push_back(std::move(card));
    }

    if (cards.empty()) {
        m_previewPopup.Hide();
        return;
    }

    HWND fallbackHwnd = item.windows.empty() ? nullptr : item.windows.front();
    ID2D1Bitmap* iconBmp = m_iconLoader.GetOrLoadIcon(item.appKey, item.exePath, fallbackHwnd);
    const RECT anchorRect = GetIconScreenRect(itemIndex);

    m_previewPopup.Show(
        item.appKey,
        item.name,
        itemIndex,
        anchorRect,
        m_config.theme,
        iconBmp,
        std::move(cards));

    // Sembunyikan tooltip teks biasa agar tidak bertumpuk di belakang popup preview.
    if (m_hasTooltipRect) {
        m_hasTooltipRect = false;
        Render();
    }
}

void DockWindow::UpdatePreviewHoverState(int hoveredIndex) {
    if (!m_hwnd) {
        return;
    }
    if (!m_config.windowPreviewEnabled || m_contextMenuOpen || m_hiddenForFullscreen || m_hiddenForStartMenu) {
        KillTimer(m_hwnd, kPreviewShowTimerId);
        m_pendingPreviewAppKey.clear();
        if (m_previewPopup.IsVisible()) {
            m_previewPopup.Hide();
        }
        return;
    }

    const bool validRunning =
        hoveredIndex >= 0 &&
        hoveredIndex < static_cast<int>(m_items.size()) &&
        m_items[static_cast<std::size_t>(hoveredIndex)].isRunning &&
        !m_items[static_cast<std::size_t>(hoveredIndex)].windows.empty();

    if (validRunning) {
        KillTimer(m_hwnd, kPreviewHideTimerId);
        const std::wstring& hoveredKey = m_items[static_cast<std::size_t>(hoveredIndex)].appKey;
        if (m_previewPopup.IsVisible()) {
            KillTimer(m_hwnd, kPreviewShowTimerId);
            m_pendingPreviewAppKey.clear();
            if (m_previewPopup.ActiveAppKey() != hoveredKey) {
                OpenPreviewForItem(hoveredIndex);
            }
        } else if (m_pendingPreviewAppKey != hoveredKey) {
            m_pendingPreviewAppKey = hoveredKey;
            SetTimer(m_hwnd, kPreviewShowTimerId, kPreviewShowDelayMs, nullptr);
        }
    } else {
        KillTimer(m_hwnd, kPreviewShowTimerId);
        m_pendingPreviewAppKey.clear();
        if (m_previewPopup.IsVisible() && !m_previewPopup.IsMouseInside()) {
            SetTimer(m_hwnd, kPreviewHideTimerId, kPreviewHideDelayMs, nullptr);
        }
    }
}

void DockWindow::SyncPreviewIfVisible() {
    if (!m_previewPopup.IsVisible()) {
        return;
    }
    const std::wstring activeKey = m_previewPopup.ActiveAppKey();
    for (std::size_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i].appKey == activeKey) {
            if (!m_items[i].isRunning || m_items[i].windowInfos.empty()) {
                m_previewPopup.Hide();
            } else {
                OpenPreviewForItem(static_cast<int>(i));
            }
            return;
        }
    }
    m_previewPopup.Hide();
}

void DockWindow::RefreshItems(bool forceRender) {
    const auto runningGroups = m_tracker.EnumerateRunningApps(m_hwnd);
    std::unordered_map<std::wstring, std::size_t> runningByKey;
    for (std::size_t i = 0; i < runningGroups.size(); ++i) {
        runningByKey[runningGroups[i].appKey] = i;
    }

    // Simpan state animasi ikon lama agar tidak melompat saat daftar window berubah.
    struct SavedAnim {
        float currentScale = 1.0f;
        float bounceOffsetDip = 0.0f;
        float bounceSquashX = 1.0f;
        float bounceSquashY = 1.0f;
    };
    std::unordered_map<std::wstring, SavedAnim> prevAnim;
    prevAnim.reserve(m_items.size());
    for (const auto& oldItem : m_items) {
        prevAnim[oldItem.appKey] = SavedAnim{
            oldItem.currentScale,
            oldItem.bounceOffsetDip,
            oldItem.bounceSquashX,
            oldItem.bounceSquashY
        };
    }

    std::vector<DockItem> newItems;
    std::unordered_set<std::wstring> usedKeys;
    newItems.reserve(m_config.pinnedApps.size() + runningGroups.size());

    // 1. Pinned apps (urutan sesuai config JSON).
    for (const auto& pinned : m_config.pinnedApps) {
        const std::wstring key = settings::NormalizeAppKey(pinned.exePath);
        if (usedKeys.find(key) != usedKeys.end()) {
            continue;
        }
        usedKeys.insert(key);

        DockItem item{};
        item.appKey = key;
        item.name = pinned.name;
        item.exePath = pinned.exePath;
        item.isPinned = true;

        auto it = runningByKey.find(key);
        if (it != runningByKey.end()) {
            const auto& grp = runningGroups[it->second];
            item.isRunning = true;
            item.isActive = grp.isActive;
            item.allMinimized = grp.allMinimized;
            item.isElevated = grp.isElevated;
            for (const auto& w : grp.windows) {
                item.windows.push_back(w.hwnd);
            }
            item.windowInfos = grp.windows;
        }

        auto animIt = prevAnim.find(key);
        if (animIt != prevAnim.end()) {
            item.currentScale = animIt->second.currentScale;
            item.bounceOffsetDip = animIt->second.bounceOffsetDip;
            item.bounceSquashX = animIt->second.bounceSquashX;
            item.bounceSquashY = animIt->second.bounceSquashY;
        }

        newItems.push_back(std::move(item));
    }

    const std::size_t pinnedCount = newItems.size();

    // 2. Running unpinned apps.
    for (const auto& grp : runningGroups) {
        if (usedKeys.find(grp.appKey) != usedKeys.end()) {
            continue;
        }
        usedKeys.insert(grp.appKey);

        DockItem item{};
        item.appKey = grp.appKey;
        item.name = grp.displayName;
        item.exePath = grp.exePath;
        item.isPinned = false;
        item.isRunning = true;
        item.isActive = grp.isActive;
        item.allMinimized = grp.allMinimized;
        item.isElevated = grp.isElevated;
        for (const auto& w : grp.windows) {
            item.windows.push_back(w.hwnd);
        }
        item.windowInfos = grp.windows;

        auto animIt = prevAnim.find(grp.appKey);
        if (animIt != prevAnim.end()) {
            item.currentScale = animIt->second.currentScale;
            item.bounceOffsetDip = animIt->second.bounceOffsetDip;
            item.bounceSquashX = animIt->second.bounceSquashX;
            item.bounceSquashY = animIt->second.bounceSquashY;
        }

        newItems.push_back(std::move(item));
    }

    // Jika app yang sedang bounce peluncuran sekarang sudah berjalan, selesaikan siklus pantulan lalu berhenti.
    for (const auto& item : newItems) {
        if (item.isRunning) {
            auto bounceIt = m_bounces.find(item.appKey);
            if (bounceIt != m_bounces.end() && bounceIt->second.maxCycles == 0) {
                bounceIt->second.stopRequested = true;
            }
        }
    }

    const bool changed = forceRender || !SameItemList(m_items, newItems);
    if (!changed) {
        // Perbarui metadata judul/status jendela bila popup preview sedang terbuka.
        if (m_previewPopup.IsVisible()) {
            for (std::size_t i = 0; i < m_items.size() && i < newItems.size(); ++i) {
                m_items[i].windowInfos = std::move(newItems[i].windowInfos);
            }
            SyncPreviewIfVisible();
        }
        return;
    }

    if (m_hoveredIndex >= static_cast<int>(newItems.size())) {
        m_hoveredIndex = -1;
    }

    m_items = std::move(newItems);
    m_pinnedCountInView = pinnedCount;
    m_hasSeparator = (pinnedCount > 0 && pinnedCount < m_items.size());

    // Bersihkan cache ikon untuk aplikasi yang sudah ditutup & tidak di-pin.
    m_iconLoader.PruneUnused(usedKeys);

    UpdateLayoutAndPosition();
    UpdateTargetScales();
    if (!m_hiddenForFullscreen && !m_hiddenForStartMenu) {
        Render();
    }
    SyncPreviewIfVisible();
}

void DockWindow::UpdateLayoutAndPosition() {
    if (!m_hwnd) {
        return;
    }

    HMONITOR monitor = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) {
        return;
    }

    const float scale = m_dpi / 96.0f;
    const float workWidthDip = static_cast<float>(mi.rcWork.right - mi.rcWork.left) / scale;
    const float maxBasePillWidthDip = std::max(240.0f, workWidthDip * 0.90f);

    const std::size_t count = m_items.size();
    const float baseIcon = static_cast<float>(m_config.iconSize);
    float iconDip = baseIcon;

    auto computeBasePillWidth = [&](float iconSize) -> float {
        const float padX = std::clamp(iconSize * 0.28f, 9.0f, kPillPadXDip);
        const float gap = std::clamp(iconSize * 0.20f, 6.0f, kIconGapDip);
        if (count == 0) {
            return 140.0f;
        }
        float width = padX * 2.0f + static_cast<float>(count) * iconSize;
        if (count > 1) {
            width += static_cast<float>(count - 1) * gap;
        }
        if (m_hasSeparator) {
            width += kSeparatorWidthDip;
        }
        return width;
    };

    float basePillWidthDip = computeBasePillWidth(iconDip);
    if (basePillWidthDip > maxBasePillWidthDip && count > 0) {
        const float approxOverhead =
            kPillPadXDip * 2.0f +
            static_cast<float>(count > 1 ? count - 1 : 0) * kIconGapDip +
            (m_hasSeparator ? kSeparatorWidthDip : 0.0f);
        iconDip = std::clamp((maxBasePillWidthDip - approxOverhead) / static_cast<float>(count), 24.0f, baseIcon);
        basePillWidthDip = computeBasePillWidth(iconDip);
    }

    m_effectiveIconDip = iconDip;

    // Padding, radius, dan jarak bawah proporsional agar preset Mini (32 px) muat rapi
    // di area ~46 DIP tepat di bawah aplikasi yang sedang dibuka/maximized.
    m_pillPadTopDip = std::clamp(iconDip * 0.14f, 4.0f, kPillPadTopDip);
    m_pillPadBottomDip = std::clamp(iconDip * 0.25f, 8.0f, kPillPadBottomDip);
    m_pillPadXDip = std::clamp(iconDip * 0.28f, 9.0f, kPillPadXDip);
    m_iconGapDip = std::clamp(iconDip * 0.20f, 6.0f, kIconGapDip);
    m_bottomGapDip = (iconDip <= 34.0f) ? 2.0f : ((iconDip <= 40.0f) ? 4.0f : kBottomGapDip);

    const float maxScale = m_config.magnificationEnabled
        ? std::clamp(m_config.magnificationScale, 1.0f, 2.2f)
        : 1.0f;

    // Kanvas jendela dibuat cukup besar di awal untuk menampung pelebaran magnification,
    // lonjakan bounce, dan tooltip — sehingga selama animasi tidak pernah memanggil SetWindowPos/ResizeBuffers.
    const float stepDip = iconDip + m_iconGapDip;
    const float affectedCount = (count > 0)
        ? std::min(static_cast<float>(count), (m_config.magnificationRadius / std::max(1.0f, stepDip)) + 1.5f)
        : 0.0f;
    const float maxExtraWidthDip = (maxScale > 1.01f && count > 0)
        ? (iconDip * (maxScale - 1.0f) * affectedCount + 20.0f)
        : 0.0f;

    const float bounceMaxDip = std::max(18.0f, iconDip * 0.48f);
    const float zoomRiseDip = iconDip * (maxScale - 1.0f) + (maxScale > 1.01f ? 10.0f : 0.0f);
    m_topSpaceDip = std::ceil(zoomRiseDip + bounceMaxDip + 48.0f);

    const float pillHeightDip = m_pillPadTopDip + iconDip + m_pillPadBottomDip;
    m_pillRadiusDip = std::clamp(pillHeightDip * 0.36f, 13.0f, kPillRadiusDip);
    m_canvasWidthDip = std::min(workWidthDip, basePillWidthDip + maxExtraWidthDip + kOuterMarginDip * 2.0f);
    m_canvasHeightDip = m_topSpaceDip + pillHeightDip + kOuterMarginDip;

    const float baseLeft = (m_canvasWidthDip - basePillWidthDip) * 0.5f;
    m_basePillRectDip = D2D1::RectF(
        baseLeft,
        m_topSpaceDip,
        baseLeft + basePillWidthDip,
        m_topSpaceDip + pillHeightDip);

    // Simpan titik tengah dasar tiap ikon (stabil sebagai acuan magnification bebas jitter).
    float cursorX = m_basePillRectDip.left + m_pillPadXDip;
    for (std::size_t i = 0; i < count; ++i) {
        if (m_hasSeparator && i == m_pinnedCountInView) {
            cursorX += kSeparatorWidthDip;
        }
        m_items[i].baseCenterXDip = cursorX + iconDip * 0.5f;
        cursorX += iconDip + m_iconGapDip;
    }

    const UINT newWidthPx = std::max(1u, static_cast<UINT>(std::lround(m_canvasWidthDip * scale)));
    const UINT newHeightPx = std::max(1u, static_cast<UINT>(std::lround(m_canvasHeightDip * scale)));

    const bool taskbarHidden = (m_taskbarGuard && m_taskbarGuard->IsTaskbarHidden());
    const int anchorBottom = taskbarHidden ? mi.rcMonitor.bottom : mi.rcWork.bottom;
    const int anchorCenterX = (mi.rcMonitor.left + mi.rcMonitor.right) / 2;
    const int posX = anchorCenterX - static_cast<int>(newWidthPx) / 2;
    const int posY = anchorBottom - static_cast<int>(newHeightPx) +
                     static_cast<int>(std::lround(kOuterMarginDip * scale)) -
                     static_cast<int>(std::lround(m_bottomGapDip * scale));

    SetWindowPos(
        m_hwnd,
        HWND_TOPMOST,
        posX,
        posY,
        static_cast<int>(newWidthPx),
        static_cast<int>(newHeightPx),
        SWP_NOACTIVATE);

    const bool sizeChanged = (newWidthPx != m_widthPx || newHeightPx != m_heightPx);
    m_widthPx = newWidthPx;
    m_heightPx = newHeightPx;
    m_visibleBottomPx = std::clamp<LONG>(
        static_cast<LONG>(anchorBottom - posY),
        6L,
        static_cast<LONG>(newHeightPx));

    if (sizeChanged && m_swapChain) {
        m_gfx->d2dContext->SetTarget(nullptr);
        m_targetBitmap = nullptr;
        if (SUCCEEDED(m_swapChain->ResizeBuffers(0, m_widthPx, m_heightPx, DXGI_FORMAT_UNKNOWN, 0))) {
            BindSwapChainTarget();
        }
    }

    if (m_comp && m_usingHostBackdrop) {
        const winrt::Windows::Foundation::Numerics::float2 winSizePx{
            static_cast<float>(m_widthPx),
            static_cast<float>(m_heightPx)
        };
        m_comp->rootVisual.Size(winSizePx);
        m_comp->backdropVisual.Size(winSizePx);
        m_comp->contentVisual.Size(winSizePx);
    }

    UpdateDynamicVisualLayout();
    SyncAutoHideSensorWindow(true);
    SyncStatusWidgetGeometry();
}

void DockWindow::UpdateTargetScales() {
    const float maxScale = m_config.magnificationEnabled
        ? std::clamp(m_config.magnificationScale, 1.0f, 2.2f)
        : 1.0f;
    const float radius = std::max(40.0f, m_config.magnificationRadius);

    // Petakan posisi kursor dari kapsul saat ini ke kapsul dasar agar tidak ada umpan balik osilasi.
    float mappedMouseX = m_mouseXDip;
    const float curW = m_currentPillRectDip.right - m_currentPillRectDip.left;
    const float baseW = m_basePillRectDip.right - m_basePillRectDip.left;
    if (curW > 1.0f && baseW > 1.0f) {
        const float norm = (m_mouseXDip - m_currentPillRectDip.left) / curW;
        mappedMouseX = m_basePillRectDip.left + norm * baseW;
    }

    const float effectiveHover = m_config.magnificationEnabled
        ? (m_mouseInside ? std::max(m_hoverStrength, 0.002f) : m_hoverStrength)
        : 0.0f;

    for (auto& item : m_items) {
        if (m_config.magnificationEnabled && m_mouseInside && effectiveHover > 0.001f) {
            const float dist = std::fabs(mappedMouseX - item.baseCenterXDip);
            if (dist < radius) {
                const float u = 0.5f * (1.0f + std::cos(kPi * dist / radius));
                // Pangkat 2.4 membuat puncak lebih fokus di ikon yang di-hover;
                // ikon tetangga hanya ikut membesar lembut dan tidak menyaingi ikon utama.
                const float influence = std::pow(u, 2.4f);
                item.targetScale = 1.0f + (maxScale - 1.0f) * influence * m_hoverStrength;
            } else {
                item.targetScale = 1.0f;
            }
        } else {
            item.targetScale = 1.0f;
        }
    }
}

void DockWindow::UpdateDynamicVisualLayout() {
    const std::size_t count = m_items.size();
    const float maxPillWidth = std::max(140.0f, m_canvasWidthDip - kOuterMarginDip * 2.0f);

    float fixedWidth = m_pillPadXDip * 2.0f;
    if (count > 1) {
        fixedWidth += static_cast<float>(count - 1) * m_iconGapDip;
    }
    if (m_hasSeparator) {
        fixedWidth += kSeparatorWidthDip;
    }

    float baseIconsSum = static_cast<float>(count) * m_effectiveIconDip;
    float extraZoomSum = 0.0f;
    for (const auto& item : m_items) {
        extraZoomSum += m_effectiveIconDip * std::max(0.0f, item.currentScale - 1.0f);
    }

    float fitRatio = 1.0f;
    const float rawPillWidth = (count == 0) ? 140.0f : (fixedWidth + baseIconsSum + extraZoomSum);
    if (rawPillWidth > maxPillWidth && extraZoomSum > 0.001f) {
        const float allowedExtra = std::max(0.0f, maxPillWidth - fixedWidth - baseIconsSum);
        fitRatio = std::clamp(allowedExtra / extraZoomSum, 0.0f, 1.0f);
    }

    const float pillWidth = (count == 0) ? 140.0f : (fixedWidth + baseIconsSum + extraZoomSum * fitRatio);
    const float pillLeft = (m_canvasWidthDip - pillWidth) * 0.5f;
    const float pillHeight = m_basePillRectDip.bottom - m_basePillRectDip.top;
    const float hideShiftDip = m_autoHideProgress * (pillHeight + m_bottomGapDip + kOuterMarginDip + 6.0f);

    m_currentPillRectDip = D2D1::RectF(
        pillLeft,
        m_basePillRectDip.top + hideShiftDip,
        pillLeft + pillWidth,
        m_basePillRectDip.bottom + hideShiftDip);

    float cursorX = m_currentPillRectDip.left + m_pillPadXDip;
    const float iconBaseBottomY = m_currentPillRectDip.top + m_pillPadTopDip + m_effectiveIconDip;

    for (std::size_t i = 0; i < count; ++i) {
        if (m_hasSeparator && i == m_pinnedCountInView) {
            cursorX += kSeparatorWidthDip;
        }

        auto& item = m_items[i];
        const float visualScale = 1.0f + std::max(0.0f, item.currentScale - 1.0f) * fitRatio;
        const float slotW = m_effectiveIconDip * visualScale;
        const float drawW = slotW * item.bounceSquashX;
        const float drawH = slotW * item.bounceSquashY;

        const float centerX = cursorX + slotW * 0.5f;
        const float zoomLift = (visualScale - 1.0f) * 6.0f;
        const float bottomY = iconBaseBottomY - zoomLift - item.bounceOffsetDip;

        item.drawRectDip = D2D1::RectF(
            centerX - drawW * 0.5f,
            bottomY - drawH,
            centerX + drawW * 0.5f,
            bottomY);

        item.hitRectDip = D2D1::RectF(
            cursorX,
            std::min(m_currentPillRectDip.top + m_pillPadTopDip, bottomY - drawH),
            cursorX + slotW,
            m_currentPillRectDip.bottom);

        cursorX += slotW + m_iconGapDip;
    }

    SyncCompositionClip();
    UpdateWindowHitRegion();
    SyncAutoHideSensorWindow();
}

void DockWindow::SyncCompositionClip() {
    if (!m_comp || !m_usingHostBackdrop || !m_comp->clipGeom) {
        return;
    }
    const float scale = m_dpi / 96.0f;
    const float clipLeft = m_currentPillRectDip.left * scale;
    const float clipTop = m_currentPillRectDip.top * scale;
    const float clipW = (m_currentPillRectDip.right - m_currentPillRectDip.left) * scale;
    const float clipH = (m_currentPillRectDip.bottom - m_currentPillRectDip.top) * scale;
    const float clipRadius = m_pillRadiusDip * scale;

    m_comp->clipGeom.Offset({ clipLeft, clipTop });
    m_comp->clipGeom.Size({ clipW, clipH });
    m_comp->clipGeom.CornerRadius({ clipRadius, clipRadius });
}

void DockWindow::ComputeTooltipRect(D2D1_RECT_F& outRect, bool& outValid) const {
    outValid = false;
    outRect = {};
    if (!m_dwriteFactory || m_hoveredIndex < 0 || m_hoveredIndex >= static_cast<int>(m_items.size())) {
        return;
    }
    if (m_config.autoHide && m_autoHideProgress >= 0.72f) {
        return;
    }
    if (m_previewPopup.IsVisible()) {
        return;
    }

    const auto& item = m_items[static_cast<std::size_t>(m_hoveredIndex)];
    const std::wstring tipText = FormatTooltipText(item);
    winrt::com_ptr<IDWriteTextLayout> layout;
    if (FAILED(m_dwriteFactory->CreateTextLayout(
            tipText.c_str(),
            static_cast<UINT32>(tipText.size()),
            m_tooltipFormat.get(),
            300.0f,
            26.0f,
            layout.put()))) {
        return;
    }

    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);

    const float padX = 12.0f;
    const float tipW = std::clamp(metrics.widthIncludingTrailingWhitespace + padX * 2.0f, 44.0f, 260.0f);
    const float tipH = 26.0f;
    const float iconCenterX = (item.drawRectDip.left + item.drawRectDip.right) * 0.5f;

    float tipLeft = iconCenterX - tipW * 0.5f;
    tipLeft = std::clamp(tipLeft, 4.0f, std::max(4.0f, m_canvasWidthDip - tipW - 4.0f));
    const float tipTop = std::max(4.0f, item.drawRectDip.top - tipH - 10.0f);

    outRect = D2D1::RectF(tipLeft, tipTop, tipLeft + tipW, tipTop + tipH);
    outValid = true;
}

bool DockWindow::CreateAutoHideSensorWindow() {
    if (m_autoHideSensorHwnd) {
        return true;
    }

    if (!m_sensorClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SensorWindowProc;
        wc.hInstance = m_hInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kSensorClassName;
        if (!RegisterClassExW(&wc)) {
            return false;
        }
        m_sensorClassRegistered = true;
    }

    constexpr DWORD kSensorExStyle =
        WS_EX_NOREDIRECTIONBITMAP |
        WS_EX_TOPMOST |
        WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE;

    m_autoHideSensorHwnd = CreateWindowExW(
        kSensorExStyle,
        kSensorClassName,
        L"",
        WS_POPUP,
        0, 0, 0, 0,
        nullptr,
        nullptr,
        m_hInstance,
        this);
    if (!m_autoHideSensorHwnd) {
        return false;
    }

    const DWM_WINDOW_CORNER_PREFERENCE cornerPref = DWMWCP_DONOTROUND;
    DwmSetWindowAttribute(
        m_autoHideSensorHwnd,
        DWMWA_WINDOW_CORNER_PREFERENCE,
        &cornerPref,
        sizeof(cornerPref));
    const DWMNCRENDERINGPOLICY ncPolicy = DWMNCRP_DISABLED;
    DwmSetWindowAttribute(
        m_autoHideSensorHwnd,
        DWMWA_NCRENDERING_POLICY,
        &ncPolicy,
        sizeof(ncPolicy));

    m_sensorVisible = false;
    m_sensorIgnoreSamePt = false;
    m_lastSensorRect = {};
    return true;
}

void DockWindow::DestroyAutoHideSensorWindow() {
    if (m_autoHideSensorHwnd) {
        DestroyWindow(m_autoHideSensorHwnd);
        m_autoHideSensorHwnd = nullptr;
    }
    if (m_sensorClassRegistered && m_hInstance) {
        UnregisterClassW(kSensorClassName, m_hInstance);
        m_sensorClassRegistered = false;
    }
    m_sensorVisible = false;
    m_sensorIgnoreSamePt = false;
    m_lastSensorRect = {};
}

RECT DockWindow::GetAutoHideSensorRectPx() const {
    const float scale = m_dpi / 96.0f;
    const LONG sensorH = std::max<LONG>(4L, static_cast<LONG>(std::lround(4.0f * scale)));
    const LONG visibleB = (m_visibleBottomPx > 0) ? m_visibleBottomPx : static_cast<LONG>(m_heightPx);
    const LONG stripB = std::clamp<LONG>(visibleB, sensorH, static_cast<LONG>(m_heightPx));
    const LONG stripT = std::max(0L, stripB - sensorH);
    return RECT{ 0L, stripT, static_cast<LONG>(m_widthPx), stripB };
}

bool DockWindow::IsPointInAutoHideSensor(float xDip, float yDip) const {
    if (m_widthPx == 0 || m_heightPx == 0) {
        return false;
    }
    const float scale = m_dpi / 96.0f;
    const POINT pt{
        static_cast<LONG>(std::lround(xDip * scale)),
        static_cast<LONG>(std::lround(yDip * scale))
    };
    const RECT sensor = GetAutoHideSensorRectPx();
    return PtInRect(&sensor, pt) != FALSE;
}

void DockWindow::SyncAutoHideSensorWindow(bool forceTopmost) {
    if (!m_autoHideSensorHwnd) {
        return;
    }

    const bool shouldShow =
        (m_hwnd != nullptr &&
         m_config.autoHide &&
         m_autoHideProgress >= 0.98f &&
         !m_hiddenForFullscreen &&
         !m_hiddenForStartMenu);
    if (!shouldShow) {
        if (m_sensorVisible) {
            ShowWindow(m_autoHideSensorHwnd, SW_HIDE);
            m_sensorVisible = false;
            m_sensorIgnoreSamePt = false;
        }
        return;
    }

    HMONITOR monitor = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) {
        return;
    }

    const float scale = m_dpi / 96.0f;
    const bool taskbarHidden = (m_taskbarGuard && m_taskbarGuard->IsTaskbarHidden());
    const LONG anchorBottom = taskbarHidden ? mi.rcMonitor.bottom : mi.rcWork.bottom;
    const LONG sensorH = std::max<LONG>(4L, static_cast<LONG>(std::lround(4.0f * scale)));
    const LONG monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const LONG sideMargin = std::min<LONG>(static_cast<LONG>(std::lround(48.0f * scale)), monW / 6);
    const RECT targetRect{
        mi.rcMonitor.left + sideMargin,
        anchorBottom - sensorH,
        mi.rcMonitor.right - sideMargin,
        anchorBottom
    };

    if (!forceTopmost && m_sensorVisible && EqualRect(&m_lastSensorRect, &targetRect)) {
        return;
    }

    if (!m_sensorVisible) {
        if (GetCursorPos(&m_sensorRearmCursorPt)) {
            m_sensorIgnoreSamePt = (PtInRect(&targetRect, m_sensorRearmCursorPt) != FALSE);
        } else {
            m_sensorIgnoreSamePt = false;
        }
    }

    SetWindowPos(
        m_autoHideSensorHwnd,
        HWND_TOPMOST,
        targetRect.left,
        targetRect.top,
        targetRect.right - targetRect.left,
        targetRect.bottom - targetRect.top,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_sensorVisible = true;
    m_lastSensorRect = targetRect;
}

void DockWindow::RevealFromAutoHide() {
    if (!m_hwnd || !m_config.autoHide || m_hiddenForFullscreen || m_hiddenForStartMenu) {
        return;
    }

    KillTimer(m_hwnd, kAutoHideDelayTimerId);
    m_autoHideTarget = 0.0f;
    m_autoHideRevealGraceUntilMs = GetTickCount64() + kAutoHideRevealGraceMs;

    if (m_autoHideSensorHwnd && m_sensorVisible) {
        ShowWindow(m_autoHideSensorHwnd, SW_HIDE);
        m_sensorVisible = false;
        m_sensorIgnoreSamePt = false;
    }

    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    POINT pt{};
    if (GetCursorPos(&pt)) {
        ScreenToClient(m_hwnd, &pt);
        const float scale = m_dpi / 96.0f;
        m_mouseXDip = static_cast<float>(pt.x) / scale;
        m_mouseYDip = static_cast<float>(pt.y) / scale;
        if (m_mouseXDip >= m_basePillRectDip.left && m_mouseXDip <= m_basePillRectDip.right) {
            m_mouseInside = true;
            if (!m_trackingMouseLeave) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = m_hwnd;
                TrackMouseEvent(&tme);
                m_trackingMouseLeave = true;
            }
        }
    }

    SetTimer(m_hwnd, kAutoHideDelayTimerId, static_cast<UINT>(kAutoHideRevealGraceMs + 50), nullptr);
    UpdateWindowHitRegion(true);
}

LRESULT CALLBACK DockWindow::SensorWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DockWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<DockWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DockWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(hwnd, nullptr);
        return 0;
    case WM_MOUSEMOVE:
        if (self) {
            if (self->m_sensorIgnoreSamePt) {
                POINT cur{};
                if (GetCursorPos(&cur) &&
                    cur.x == self->m_sensorRearmCursorPt.x &&
                    cur.y == self->m_sensorRearmCursorPt.y) {
                    return 0;
                }
                self->m_sensorIgnoreSamePt = false;
            }
            self->RevealFromAutoHide();
        }
        return 0;
    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool DockWindow::IsPointInDockInteractive(float xDip, float yDip) const {
    if (m_config.autoHide && m_autoHideProgress > 0.01f && IsPointInAutoHideSensor(xDip, yDip)) {
        return true;
    }
    const float scale = m_dpi / 96.0f;
    const float visibleBottomDip = static_cast<float>(
        m_visibleBottomPx > 0 ? m_visibleBottomPx : static_cast<LONG>(m_heightPx)) / scale;
    const float pillInteractiveBottomDip = (m_currentPillRectDip.top < visibleBottomDip)
        ? std::max(m_currentPillRectDip.bottom, visibleBottomDip)
        : m_currentPillRectDip.bottom;
    if (xDip >= m_currentPillRectDip.left && xDip <= m_currentPillRectDip.right &&
        yDip >= m_currentPillRectDip.top && yDip <= pillInteractiveBottomDip) {
        return true;
    }
    // Hit-box ketat pada badan ikon yang menonjol di atas kapsul (0 px padding ekstra di atas puncak ikon).
    for (const auto& item : m_items) {
        if (xDip >= item.drawRectDip.left - 2.0f && xDip <= item.drawRectDip.right + 2.0f &&
            yDip >= item.drawRectDip.top && yDip <= item.drawRectDip.bottom) {
            return true;
        }
    }
    return false;
}

void DockWindow::UpdateWindowHitRegion(bool force) {
    if (!m_hwnd || m_widthPx == 0 || m_heightPx == 0) {
        return;
    }

    const float scale = m_dpi / 96.0f;
    const RECT sensor = GetAutoHideSensorRectPx();

    // Mode 0: Auto-Hide penuh — hanya strip sensor tipis di tepi bawah monitor yang terlihat yang menerima input.
    // Seluruh area di atasnya 100% tembus klik ke aplikasi di belakangnya (Antigravity, Chrome, dll.).
    if (m_config.autoHide && m_autoHideProgress >= 0.98f) {
        const RECT summary = sensor;
        if (!force && m_lastRegionMode == 0 && EqualRect(&m_lastRegionSummary, &summary)) {
            return;
        }

        HRGN rgn = CreateRectRgn(summary.left, summary.top, summary.right, summary.bottom);
        if (rgn) {
            if (SetWindowRgn(m_hwnd, rgn, FALSE) != 0) {
                m_lastRegionMode = 0;
                m_lastRegionSummary = summary;
            } else {
                DeleteObject(rgn);
            }
        }
        return;
    }

    // Mode 1–4: Kapsul kaca membulat (+ union presisi ikon yang menonjol, tooltip, dan strip sensor saat naik/turun).
    const LONG visibleBottomPx = (m_visibleBottomPx > 0) ? m_visibleBottomPx : static_cast<LONG>(m_heightPx);
    const bool needSensorUnion = (m_config.autoHide && m_autoHideProgress > 0.01f);

    const LONG pillL = std::max(0L, static_cast<LONG>(std::floor(m_currentPillRectDip.left * scale)) - 3);
    const LONG pillT = std::max(0L, static_cast<LONG>(std::floor(m_currentPillRectDip.top * scale)) - 2);
    const LONG pillR = std::min(static_cast<LONG>(m_widthPx), static_cast<LONG>(std::ceil(m_currentPillRectDip.right * scale)) + 3);
    LONG pillB = std::min(static_cast<LONG>(m_heightPx), static_cast<LONG>(std::ceil(m_currentPillRectDip.bottom * scale)) + 6);
    if (pillT < visibleBottomPx) {
        pillB = std::max(pillB, visibleBottomPx);
    }

    const bool pillVisible = (pillT < visibleBottomPx && pillB > pillT && pillR > pillL);
    if (!pillVisible && !needSensorUnion) {
        return;
    }

    RECT unionBounds = pillVisible ? RECT{ pillL, pillT, pillR, pillB } : sensor;
    bool hasProtrusion = false;
    if (pillVisible) {
        for (const auto& item : m_items) {
            if (item.drawRectDip.top < m_currentPillRectDip.top) {
                hasProtrusion = true;
                unionBounds.left = std::min(unionBounds.left, static_cast<LONG>(std::floor(item.drawRectDip.left * scale)) - 2);
                unionBounds.top = std::min(unionBounds.top, static_cast<LONG>(std::floor(item.drawRectDip.top * scale)) - 1);
                unionBounds.right = std::max(unionBounds.right, static_cast<LONG>(std::ceil(item.drawRectDip.right * scale)) + 2);
            }
        }
        if (m_hasTooltipRect) {
            hasProtrusion = true;
            unionBounds.left = std::min(unionBounds.left, static_cast<LONG>(std::floor(m_lastTooltipRectDip.left * scale)) - 2);
            unionBounds.top = std::min(unionBounds.top, static_cast<LONG>(std::floor(m_lastTooltipRectDip.top * scale)) - 2);
            unionBounds.right = std::max(unionBounds.right, static_cast<LONG>(std::ceil(m_lastTooltipRectDip.right * scale)) + 2);
        }
        if (needSensorUnion) {
            unionBounds.left = std::min(unionBounds.left, sensor.left);
            unionBounds.top = std::min(unionBounds.top, sensor.top);
            unionBounds.right = std::max(unionBounds.right, sensor.right);
            unionBounds.bottom = std::max(unionBounds.bottom, sensor.bottom);
        }
    }

    const int mode = needSensorUnion ? (hasProtrusion ? 4 : 3) : (hasProtrusion ? 2 : 1);
    if (!force && m_lastRegionMode == mode && EqualRect(&m_lastRegionSummary, &unionBounds)) {
        return;
    }

    HRGN finalRgn = nullptr;
    if (pillVisible) {
        const int radiusDiam = std::max(4, static_cast<int>(std::lround(m_pillRadiusDip * 2.0f * scale)));
        finalRgn = CreateRoundRectRgn(pillL, pillT, pillR + 1, pillB + 1, radiusDiam, radiusDiam);
        if (!finalRgn) {
            return;
        }

        if (hasProtrusion) {
            for (const auto& item : m_items) {
                if (item.drawRectDip.top < m_currentPillRectDip.top) {
                    const int il = std::max(0, static_cast<int>(std::floor(item.drawRectDip.left * scale)) - 1);
                    const int it = std::max(0, static_cast<int>(std::floor(item.drawRectDip.top * scale)));
                    const int ir = std::min(static_cast<int>(m_widthPx), static_cast<int>(std::ceil(item.drawRectDip.right * scale)) + 2);
                    const int ib = std::min(static_cast<int>(m_heightPx), static_cast<int>(pillT) + 4);
                    HRGN iconRgn = CreateRectRgn(il, it, ir, ib);
                    if (iconRgn) {
                        CombineRgn(finalRgn, finalRgn, iconRgn, RGN_OR);
                        DeleteObject(iconRgn);
                    }
                }
            }
            if (m_hasTooltipRect) {
                const int tl = std::max(0, static_cast<int>(std::floor(m_lastTooltipRectDip.left * scale)) - 2);
                const int tt = std::max(0, static_cast<int>(std::floor(m_lastTooltipRectDip.top * scale)) - 2);
                const int tr = std::min(static_cast<int>(m_widthPx), static_cast<int>(std::ceil(m_lastTooltipRectDip.right * scale)) + 3);
                const int tb = std::min(static_cast<int>(m_heightPx), static_cast<int>(std::ceil(m_lastTooltipRectDip.bottom * scale)) + 3);
                const int tipDiam = std::max(4, static_cast<int>(std::lround(16.0f * scale)));
                HRGN tipRgn = CreateRoundRectRgn(tl, tt, tr, tb, tipDiam, tipDiam);
                if (tipRgn) {
                    CombineRgn(finalRgn, finalRgn, tipRgn, RGN_OR);
                    DeleteObject(tipRgn);
                }
            }
        }

        if (needSensorUnion) {
            HRGN sensorRgn = CreateRectRgn(sensor.left, sensor.top, sensor.right, sensor.bottom);
            if (sensorRgn) {
                CombineRgn(finalRgn, finalRgn, sensorRgn, RGN_OR);
                DeleteObject(sensorRgn);
            }
        }
    } else {
        finalRgn = CreateRectRgn(sensor.left, sensor.top, sensor.right, sensor.bottom);
        if (!finalRgn) {
            return;
        }
    }

    if (SetWindowRgn(m_hwnd, finalRgn, FALSE) != 0) {
        m_lastRegionMode = mode;
        m_lastRegionSummary = unionBounds;
    } else {
        DeleteObject(finalRgn);
    }
}

void DockWindow::TickAnimationAndRender() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);

    float dt = 1.0f / 60.0f;
    if (m_hasAnimTick && m_qpcFreq.QuadPart > 0) {
        const double rawDt = static_cast<double>(now.QuadPart - m_lastAnimTick.QuadPart) /
                             static_cast<double>(m_qpcFreq.QuadPart);
        dt = static_cast<float>(std::clamp(rawDt, 0.001, 0.05));
    }
    m_lastAnimTick = now;
    m_hasAnimTick = true;

    // 0. Smooth Auto-Hide Dock (meluncur turun/naik).
    bool inRevealGrace = false;
    if (m_autoHideRevealGraceUntilMs != 0) {
        if (GetTickCount64() < m_autoHideRevealGraceUntilMs) {
            inRevealGrace = true;
        } else {
            m_autoHideRevealGraceUntilMs = 0;
        }
    }
    if (m_config.autoHide &&
        (m_mouseInside || inRevealGrace || m_contextMenuOpen || !m_bounces.empty() ||
         (m_previewPopup.IsVisible() && m_previewPopup.IsMouseInside()))) {
        m_autoHideTarget = 0.0f;
    } else if (!m_config.autoHide) {
        m_autoHideTarget = 0.0f;
        m_autoHideRevealGraceUntilMs = 0;
    }
    const float prevHideProgress = m_autoHideProgress;
    const float hideRate = (m_autoHideTarget < m_autoHideProgress) ? 13.0f : 9.5f;
    const float hideAlphaStep = 1.0f - std::exp(-hideRate * dt);
    m_autoHideProgress += (m_autoHideTarget - m_autoHideProgress) * hideAlphaStep;
    if (std::fabs(m_autoHideProgress - m_autoHideTarget) < 0.001f) {
        m_autoHideProgress = m_autoHideTarget;
    }
    if (m_config.autoHide && prevHideProgress < 1.0f && m_autoHideProgress >= 1.0f) {
        ScheduleIdleTrim(1000);
    }

    // 1. Smooth hoverStrength (transisi masuk/keluar Dock lebih kalem dan tidak menyentak).
    const float targetHover = (m_mouseInside && m_config.magnificationEnabled) ? 1.0f : 0.0f;
    const float hoverRate = (targetHover > m_hoverStrength) ? 12.0f : 11.0f;
    const float hoverAlpha = 1.0f - std::exp(-hoverRate * dt);
    m_hoverStrength += (targetHover - m_hoverStrength) * hoverAlpha;
    if (std::fabs(m_hoverStrength - targetHover) < 0.001f) {
        m_hoverStrength = targetHover;
    }

    // 2. Hitung ulang targetScale berdasarkan hoverStrength terbaru dan interpolasi halus.
    UpdateTargetScales();
    const float scaleAlpha = 1.0f - std::exp(-13.5f * dt);
    for (auto& item : m_items) {
        item.currentScale += (item.targetScale - item.currentScale) * scaleAlpha;
        if (std::fabs(item.currentScale - item.targetScale) < 0.001f) {
            item.currentScale = item.targetScale;
        }
        // Reset bounce sebelum diisi ulang dari m_bounces.
        item.bounceOffsetDip = 0.0f;
        item.bounceSquashX = 1.0f;
        item.bounceSquashY = 1.0f;
    }

    // 3. Fisika Bounce (parabola gravitasi + squash lembut saat mendarat).
    const float bouncePeakDip = std::max(18.0f, m_effectiveIconDip * 0.48f);
    for (auto it = m_bounces.begin(); it != m_bounces.end(); ) {
        auto& bs = it->second;
        bs.elapsedSec += static_cast<double>(dt);

        const int cycleIdx = static_cast<int>(bs.elapsedSec / kBounceCycleSec);
        const double phase = std::fmod(bs.elapsedSec, kBounceCycleSec) / kBounceCycleSec;

        if ((bs.maxCycles > 0 && cycleIdx >= bs.maxCycles) || bs.elapsedSec >= bs.maxDurationSec) {
            bs.stopRequested = true;
        }

        if ((bs.stopRequested && phase >= kBounceAirFraction) ||
            bs.elapsedSec >= bs.maxDurationSec + kBounceCycleSec) {
            it = m_bounces.erase(it);
            continue;
        }

        float offsetDip = 0.0f;
        float squashX = 1.0f;
        float squashY = 1.0f;
        if (phase < kBounceAirFraction) {
            const float u = static_cast<float>(phase / kBounceAirFraction);
            offsetDip = bouncePeakDip * (4.0f * u * (1.0f - u));
        } else {
            const float landT = static_cast<float>((phase - kBounceAirFraction) / (1.0 - kBounceAirFraction));
            const float squashAmt = (landT < 0.5f) ? std::sin(kPi * (landT / 0.5f)) : 0.0f;
            squashX = 1.0f + 0.05f * squashAmt;
            squashY = 1.0f - 0.07f * squashAmt;
        }

        for (auto& item : m_items) {
            if (item.appKey == it->first) {
                item.bounceOffsetDip = offsetDip;
                item.bounceSquashX = squashX;
                item.bounceSquashY = squashY;
                break;
            }
        }
        ++it;
    }

    UpdateDynamicVisualLayout();

    const int prevHover = m_hoveredIndex;
    if (m_mouseInside) {
        m_hoveredIndex = HitTestIcon(m_mouseXDip, m_mouseYDip);
    } else {
        m_hoveredIndex = -1;
    }
    if (m_hoveredIndex != prevHover) {
        UpdatePreviewHoverState(m_hoveredIndex);
    }

    Render();
}

void DockWindow::Render() {
    if (!m_gfx || !m_gfx->d2dContext || !m_swapChain || !m_targetBitmap) {
        return;
    }

    auto* ctx = m_gfx->d2dContext.get();
    // Wajib re-bind target karena Direct2D DeviceContext dipakai bersama dengan PreviewPopup.
    ctx->SetTarget(m_targetBitmap.get());
    ctx->SetDpi(m_dpi, m_dpi);
    ctx->BeginDraw();
    ctx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // Fade halus di ujung akhir auto-hide agar tidak menyisakan garis bayangan 1px di tepi bawah.
    const float fadeT = std::clamp((m_autoHideProgress - 0.72f) / 0.28f, 0.0f, 1.0f);
    const float visAlpha = 1.0f - (fadeT * fadeT * (3.0f - 2.0f * fadeT));
    UpdateBackdropVisibility(visAlpha);
    if (visAlpha <= 0.002f) {
        if (SUCCEEDED(ctx->EndDraw())) {
            m_swapChain->Present(1, 0);
            if (!m_usingHostBackdrop && m_gfx->dcompDevice) {
                m_gfx->dcompDevice->Commit();
            }
        }
        return;
    }

    const auto& theme = GetThemeStyle(m_config.theme);

    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, theme.shadowAlpha * 0.45f * visAlpha), brush.put());

    // 1. Bayangan lembut 2 lapis di bawah kapsul agar terasa mengambang.
    const D2D1_ROUNDED_RECT outerShadowRect = D2D1::RoundedRect(
        D2D1::RectF(
            m_currentPillRectDip.left + 0.5f,
            m_currentPillRectDip.top + 3.5f,
            m_currentPillRectDip.right - 0.5f,
            m_currentPillRectDip.bottom + 3.5f),
        m_pillRadiusDip,
        m_pillRadiusDip);
    ctx->FillRoundedRectangle(outerShadowRect, brush.get());

    const D2D1_ROUNDED_RECT nearShadowRect = D2D1::RoundedRect(
        D2D1::RectF(
            m_currentPillRectDip.left + 1.0f,
            m_currentPillRectDip.top + 1.5f,
            m_currentPillRectDip.right - 1.0f,
            m_currentPillRectDip.bottom + 1.5f),
        m_pillRadiusDip,
        m_pillRadiusDip);
    brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, theme.shadowAlpha * 0.55f * visAlpha));
    ctx->FillRoundedRectangle(nearShadowRect, brush.get());

    // 2. Base tint kaca translucent sesuai tema.
    const D2D1_ROUNDED_RECT pillRounded = D2D1::RoundedRect(
        m_currentPillRectDip, m_pillRadiusDip, m_pillRadiusDip);
    const float tintAlpha = (m_usingHostBackdrop ? theme.tintAlphaBlur : theme.tintAlphaFallback) * visAlpha;
    brush->SetColor(D2D1::ColorF(theme.tintColor.r, theme.tintColor.g, theme.tintColor.b, tintAlpha));
    ctx->FillRoundedRectangle(pillRounded, brush.get());

    // 3. Gradasi kedalaman & refraksi cahaya kaca (kilau atas + pantulan tipis bawah).
    winrt::com_ptr<ID2D1GradientStopCollection> sheenStops;
    const D2D1_GRADIENT_STOP sheenData[] = {
        { 0.00f, WithAlpha(theme.topSheenColor, visAlpha) },
        { 0.26f, WithAlpha(theme.midSheenColor, visAlpha) },
        { 0.55f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) },
        { 0.85f, WithAlpha(theme.bottomSheenColor, 0.35f * visAlpha) },
        { 1.00f, WithAlpha(theme.bottomSheenColor, visAlpha) }
    };
    if (SUCCEEDED(ctx->CreateGradientStopCollection(sheenData, 5, sheenStops.put()))) {
        winrt::com_ptr<ID2D1LinearGradientBrush> sheenBrush;
        if (SUCCEEDED(ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(0.0f, m_currentPillRectDip.top),
                    D2D1::Point2F(0.0f, m_currentPillRectDip.bottom)),
                sheenStops.get(),
                sheenBrush.put()))) {
            ctx->FillRoundedRectangle(pillRounded, sheenBrush.get());
        }
    }

    // 4. Outer contrast hairline + beveled gradient rim + inner specular border.
    const D2D1_ROUNDED_RECT outerRimRect = D2D1::RoundedRect(
        D2D1::RectF(
            m_currentPillRectDip.left - 0.5f,
            m_currentPillRectDip.top - 0.5f,
            m_currentPillRectDip.right + 0.5f,
            m_currentPillRectDip.bottom + 0.5f),
        m_pillRadiusDip + 0.5f,
        m_pillRadiusDip + 0.5f);
    brush->SetColor(WithAlpha(theme.outerContrastColor, visAlpha));
    ctx->DrawRoundedRectangle(outerRimRect, brush.get(), 0.75f);

    winrt::com_ptr<ID2D1GradientStopCollection> rimStops;
    const D2D1_GRADIENT_STOP rimData[] = {
        { 0.00f, WithAlpha(theme.borderTopColor, visAlpha) },
        { 0.50f, WithAlpha(theme.borderMidColor, visAlpha) },
        { 1.00f, WithAlpha(theme.borderBottomColor, visAlpha) }
    };
    if (SUCCEEDED(ctx->CreateGradientStopCollection(rimData, 3, rimStops.put()))) {
        winrt::com_ptr<ID2D1LinearGradientBrush> rimBrush;
        if (SUCCEEDED(ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(0.0f, m_currentPillRectDip.top),
                    D2D1::Point2F(0.0f, m_currentPillRectDip.bottom)),
                rimStops.get(),
                rimBrush.put()))) {
            ctx->DrawRoundedRectangle(pillRounded, rimBrush.get(), 1.15f);
        }
    } else {
        brush->SetColor(WithAlpha(theme.borderTopColor, visAlpha));
        ctx->DrawRoundedRectangle(pillRounded, brush.get(), 1.0f);
    }

    const D2D1_ROUNDED_RECT innerRimRect = D2D1::RoundedRect(
        D2D1::RectF(
            m_currentPillRectDip.left + 1.0f,
            m_currentPillRectDip.top + 1.0f,
            m_currentPillRectDip.right - 1.0f,
            m_currentPillRectDip.bottom - 1.0f),
        std::max(2.0f, m_pillRadiusDip - 1.0f),
        std::max(2.0f, m_pillRadiusDip - 1.0f));
    brush->SetColor(WithAlpha(theme.innerRimColor, visAlpha));
    ctx->DrawRoundedRectangle(innerRimRect, brush.get(), 0.75f);

    // 5. Separator vertikal antara Pinned dan Running unpinned.
    if (m_hasSeparator && m_pinnedCountInView < m_items.size()) {
        const float sepX = m_items[m_pinnedCountInView].hitRectDip.left -
                           kSeparatorWidthDip * 0.5f - m_iconGapDip * 0.5f;
        brush->SetColor(WithAlpha(theme.separatorColor, visAlpha));
        ctx->DrawLine(
            D2D1::Point2F(sepX, m_currentPillRectDip.top + 10.0f),
            D2D1::Point2F(sepX, m_currentPillRectDip.bottom - 10.0f),
            brush.get(),
            1.0f);
    }

    // 6. Ikon aplikasi + titik indikator adaptif sesuai tema.
    for (std::size_t i = 0; i < m_items.size(); ++i) {
        const auto& item = m_items[i];
        const bool hovered = (static_cast<int>(i) == m_hoveredIndex);

        // Bila magnification mati, tampilkan highlight kotak halus agar hover tetap jelas.
        if (hovered && !m_config.magnificationEnabled) {
            const D2D1_RECT_F hoverRect = D2D1::RectF(
                item.drawRectDip.left - 4.0f,
                item.drawRectDip.top - 4.0f,
                item.drawRectDip.right + 4.0f,
                item.drawRectDip.bottom + 4.0f);
            brush->SetColor(WithAlpha(theme.hoverTileColor, visAlpha));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(hoverRect, 11.0f, 11.0f), brush.get());
        }

        HWND fallbackHwnd = item.windows.empty() ? nullptr : item.windows.front();
        ID2D1Bitmap* iconBmp = m_iconLoader.GetOrLoadIcon(item.appKey, item.exePath, fallbackHwnd);

        if (iconBmp) {
            ctx->DrawBitmap(
                iconBmp,
                item.drawRectDip,
                visAlpha,
                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        } else {
            const float drawW = item.drawRectDip.right - item.drawRectDip.left;
            const float radius = drawW * 0.22f;
            brush->SetColor(ColorFromKey(item.appKey));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(item.drawRectDip, radius, radius), brush.get());

            std::wstring ch = item.name.empty() ? L"?" : item.name.substr(0, 1);
            ch[0] = static_cast<wchar_t>(std::towupper(ch[0]));
            brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * visAlpha));
            ctx->DrawText(
                ch.c_str(),
                static_cast<UINT32>(ch.size()),
                m_monogramFormat.get(),
                item.drawRectDip,
                brush.get());
        }

        if (item.isRunning) {
            const float centerX = (item.drawRectDip.left + item.drawRectDip.right) * 0.5f;
            const float dotY = m_currentPillRectDip.bottom - std::max(4.0f, m_pillPadBottomDip * 0.42f);
            const std::size_t dotCount = std::clamp<std::size_t>(item.windows.size(), 1u, 3u);
            const float dotSpacing = 6.5f;
            const float startX = centerX - static_cast<float>(dotCount - 1) * dotSpacing * 0.5f;
            const float dotRadius = item.isActive ? 2.4f : 2.0f;

            for (std::size_t d = 0; d < dotCount; ++d) {
                const float dotX = startX + static_cast<float>(d) * dotSpacing;
                if (theme.dotHaloColor.a > 0.001f) {
                    brush->SetColor(WithAlpha(theme.dotHaloColor, visAlpha));
                    ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, dotY), dotRadius + 0.85f, dotRadius + 0.85f), brush.get());
                }
                brush->SetColor(WithAlpha(item.isActive ? theme.dotActiveColor : theme.dotInactiveColor, visAlpha));
                ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, dotY), dotRadius, dotRadius), brush.get());
            }
        }
    }

    // 7. Tooltip nama aplikasi di atas puncak aktual ikon yang di-hover (satu sumber kebenaran dengan SetWindowRgn).
    D2D1_RECT_F tipRect{};
    bool hasTip = false;
    ComputeTooltipRect(tipRect, hasTip);
    const bool tooltipStateChanged = (hasTip != m_hasTooltipRect);
    m_hasTooltipRect = hasTip;
    m_lastTooltipRectDip = tipRect;

    if (hasTip && m_hoveredIndex >= 0 && m_hoveredIndex < static_cast<int>(m_items.size())) {
        const auto& item = m_items[static_cast<std::size_t>(m_hoveredIndex)];
        const D2D1_ROUNDED_RECT tipShadow = D2D1::RoundedRect(
            D2D1::RectF(tipRect.left, tipRect.top + 1.5f, tipRect.right, tipRect.bottom + 1.5f),
            8.0f, 8.0f);
        brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.18f * visAlpha));
        ctx->FillRoundedRectangle(tipShadow, brush.get());

        const D2D1_ROUNDED_RECT tipRounded = D2D1::RoundedRect(tipRect, 8.0f, 8.0f);
        brush->SetColor(WithAlpha(theme.tooltipBgColor, visAlpha));
        ctx->FillRoundedRectangle(tipRounded, brush.get());

        brush->SetColor(WithAlpha(theme.tooltipBorderColor, visAlpha));
        ctx->DrawRoundedRectangle(tipRounded, brush.get(), 0.9f);

        const std::wstring tipText = FormatTooltipText(item);
        brush->SetColor(WithAlpha(theme.tooltipTextColor, visAlpha));
        ctx->DrawText(
            tipText.c_str(),
            static_cast<UINT32>(tipText.size()),
            m_tooltipFormat.get(),
            tipRect,
            brush.get());
    }

    if (tooltipStateChanged || hasTip) {
        UpdateWindowHitRegion();
    }

    const HRESULT endHr = ctx->EndDraw();
    if (SUCCEEDED(endHr)) {
        m_swapChain->Present(1, 0);
        if (!m_usingHostBackdrop && m_gfx->dcompDevice) {
            m_gfx->dcompDevice->Commit();
        }
    }
}

int DockWindow::HitTestIcon(float xDip, float yDip) const {
    if (!IsPointInDockInteractive(xDip, yDip)) {
        return -1;
    }
    const float scale = m_dpi / 96.0f;
    const float visibleBottomDip = static_cast<float>(
        m_visibleBottomPx > 0 ? m_visibleBottomPx : static_cast<LONG>(m_heightPx)) / scale;
    const float iconBottomDip = std::max(m_currentPillRectDip.bottom, visibleBottomDip);
    for (std::size_t i = 0; i < m_items.size(); ++i) {
        const auto& r = m_items[i].drawRectDip;
        if (xDip >= r.left - 3.0f && xDip <= r.right + 3.0f &&
            yDip >= r.top && yDip <= iconBottomDip) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void DockWindow::HandleLeftClick(int itemIndex) {
    m_previewPopup.Hide();
    KillTimer(m_hwnd, kPreviewShowTimerId);
    KillTimer(m_hwnd, kPreviewHideTimerId);
    m_pendingPreviewAppKey.clear();

    if (itemIndex < 0 || itemIndex >= static_cast<int>(m_items.size())) {
        return;
    }

    const auto& item = m_items[static_cast<std::size_t>(itemIndex)];
    if (!item.isRunning || item.windows.empty()) {
        if (!item.exePath.empty()) {
            const HINSTANCE res = ShellExecuteW(
                nullptr, L"open", item.exePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(res) > 32) {
                StartBounce(item.appKey, 0);
            }
        }
        return;
    }

    HWND target = item.windows.front();
    if (item.allMinimized) {
        AnimateRestoreWindow(target, itemIndex);
        return;
    }

    if (item.isActive) {
        if (item.windows.size() == 1) {
            AnimateMinimizeWindow(target, itemIndex, item.isElevated);
        } else {
            HWND fg = GetForegroundWindow();
            std::size_t nextIdx = 0;
            for (std::size_t i = 0; i < item.windows.size(); ++i) {
                if (item.windows[i] == fg) {
                    nextIdx = (i + 1) % item.windows.size();
                    break;
                }
            }
            HWND nextHwnd = item.windows[nextIdx];
            if (IsIconic(nextHwnd)) {
                AnimateRestoreWindow(nextHwnd, itemIndex);
            } else {
                SetForegroundWindow(nextHwnd);
            }
        }
        return;
    }

    if (IsIconic(target)) {
        AnimateRestoreWindow(target, itemIndex);
    } else {
        SetForegroundWindow(target);
    }
}

void DockWindow::ShowContextMenu(int itemIndex, POINT screenPt) {
    m_previewPopup.Hide();
    KillTimer(m_hwnd, kPreviewShowTimerId);
    KillTimer(m_hwnd, kPreviewHideTimerId);
    m_pendingPreviewAppKey.clear();

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    auto appendDockOptions = [&](HMENU targetMenu) {
        AppendMenuW(targetMenu, MF_STRING, kCmdOpenSettings, L"Pengaturan WinDock...");
        AppendMenuW(targetMenu, MF_SEPARATOR, 0, nullptr);

        HMENU themeSubMenu = CreatePopupMenu();
        if (themeSubMenu) {
            const std::wstring currentTheme = settings::NormalizeThemeId(m_config.theme);
            AppendMenuW(
                themeSubMenu,
                MF_STRING | (currentTheme == L"liquid_glass" ? MF_CHECKED : MF_UNCHECKED),
                kCmdThemeLiquidGlass,
                L"Liquid Glass (Glassmorphism)");
            AppendMenuW(
                themeSubMenu,
                MF_STRING | (currentTheme == L"clear_glass" ? MF_CHECKED : MF_UNCHECKED),
                kCmdThemeClearGlass,
                L"Clear Glass (Ultra Bening)");
            AppendMenuW(
                themeSubMenu,
                MF_STRING | (currentTheme == L"frosted_light" ? MF_CHECKED : MF_UNCHECKED),
                kCmdThemeFrostedLight,
                L"Frosted Light (macOS Terang)");
            AppendMenuW(
                themeSubMenu,
                MF_STRING | (currentTheme == L"frosted_dark" ? MF_CHECKED : MF_UNCHECKED),
                kCmdThemeFrostedDark,
                L"Frosted Dark (macOS Gelap)");
            AppendMenuW(
                themeSubMenu,
                MF_STRING | (currentTheme == L"solid_dark" ? MF_CHECKED : MF_UNCHECKED),
                kCmdThemeSolidDark,
                L"Solid Dark (Hemat GPU)");
            AppendMenuW(
                targetMenu,
                MF_POPUP,
                reinterpret_cast<UINT_PTR>(themeSubMenu),
                L"Tema Dock");
        }

        HMENU sizeSubMenu = CreatePopupMenu();
        if (sizeSubMenu) {
            AppendMenuW(
                sizeSubMenu,
                MF_STRING | (m_config.iconSize <= 34 ? MF_CHECKED : MF_UNCHECKED),
                kCmdSizeMini,
                L"Mini — Pas di Bawah App (32 px)");
            AppendMenuW(
                sizeSubMenu,
                MF_STRING | (m_config.iconSize > 34 && m_config.iconSize <= 42 ? MF_CHECKED : MF_UNCHECKED),
                kCmdSizeSmall,
                L"Kecil (38 px)");
            AppendMenuW(
                sizeSubMenu,
                MF_STRING | (m_config.iconSize > 42 && m_config.iconSize <= 52 ? MF_CHECKED : MF_UNCHECKED),
                kCmdSizeMedium,
                L"Sedang (48 px)");
            AppendMenuW(
                sizeSubMenu,
                MF_STRING | (m_config.iconSize > 52 ? MF_CHECKED : MF_UNCHECKED),
                kCmdSizeLarge,
                L"Besar (58 px)");
            AppendMenuW(
                targetMenu,
                MF_POPUP,
                reinterpret_cast<UINT_PTR>(sizeSubMenu),
                L"Ukuran Dock");
        }

        AppendMenuW(
            targetMenu,
            MF_STRING | (m_config.autoHide ? MF_CHECKED : MF_UNCHECKED),
            kCmdToggleAutoHide,
            L"Auto-Hide Dock");
        AppendMenuW(
            targetMenu,
            MF_STRING | (m_config.magnificationEnabled ? MF_CHECKED : MF_UNCHECKED),
            kCmdToggleMagnification,
            L"Magnification (zoom saat hover)");
        AppendMenuW(
            targetMenu,
            MF_STRING | (m_config.windowPreviewEnabled ? MF_CHECKED : MF_UNCHECKED),
            kCmdToggleWindowPreview,
            L"Preview Jendela saat Hover");
        AppendMenuW(
            targetMenu,
            MF_STRING | (m_config.statusWidgetEnabled ? MF_CHECKED : MF_UNCHECKED),
            kCmdToggleStatusWidget,
            L"Tampilkan Jam, Tanggal & Baterai");

        HMENU animSubMenu = CreatePopupMenu();
        if (animSubMenu) {
            const bool isScale = (settings::NormalizeAnimationStyle(m_config.minimizeAnimationStyle) == L"scale");
            AppendMenuW(
                animSubMenu,
                MF_STRING | (m_config.animationsEnabled ? MF_CHECKED : MF_UNCHECKED),
                kCmdAnimToggleMaster,
                L"Aktifkan Animasi Window");
            AppendMenuW(animSubMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(
                animSubMenu,
                MF_STRING | (!isScale ? MF_CHECKED : MF_UNCHECKED),
                kCmdAnimStyleGenie,
                L"Minimize/Restore: Genie (macOS)");
            AppendMenuW(
                animSubMenu,
                MF_STRING | (isScale ? MF_CHECKED : MF_UNCHECKED),
                kCmdAnimStyleScale,
                L"Minimize/Restore: Scale");
            AppendMenuW(
                animSubMenu,
                MF_STRING | (m_config.openCloseAnimationsEnabled ? MF_CHECKED : MF_UNCHECKED),
                kCmdAnimToggleOpenClose,
                L"Animasi Buka & Tutup");
            AppendMenuW(
                targetMenu,
                MF_POPUP,
                reinterpret_cast<UINT_PTR>(animSubMenu),
                L"Animasi Window");
        }

        AppendMenuW(targetMenu, MF_STRING, kCmdRefresh, L"Refresh daftar aplikasi");
        AppendMenuW(targetMenu, MF_STRING, kCmdOpenConfig, L"Buka file konfigurasi JSON");
    };

    const bool onItem = (itemIndex >= 0 && itemIndex < static_cast<int>(m_items.size()));
    DockItem clickedCopy{};
    if (onItem) {
        clickedCopy = m_items[static_cast<std::size_t>(itemIndex)];
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, clickedCopy.name.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

        if (!clickedCopy.exePath.empty()) {
            AppendMenuW(
                menu,
                MF_STRING,
                kCmdOpenNew,
                clickedCopy.isRunning ? L"Buka jendela baru" : L"Buka aplikasi");
            AppendMenuW(
                menu,
                MF_STRING,
                kCmdTogglePin,
                clickedCopy.isPinned ? L"Lepas Pin dari Dock" : L"Pin ke Dock");
        }
        if (clickedCopy.isRunning) {
            AppendMenuW(menu, MF_STRING, kCmdCloseApp, L"Tutup aplikasi");
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

        HMENU settingsSubMenu = CreatePopupMenu();
        if (settingsSubMenu) {
            appendDockOptions(settingsSubMenu);
            AppendMenuW(
                menu,
                MF_POPUP,
                reinterpret_cast<UINT_PTR>(settingsSubMenu),
                L"Pengaturan Dock");
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    } else {
        appendDockOptions(menu);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    AppendMenuW(menu, MF_STRING, kCmdExit, L"Keluar & Pulihkan Taskbar (Ctrl+Alt+Shift+Q)");

    // Wajib SetForegroundWindow + WM_NULL agar popup menu otomatis tertutup saat klik di luar.
    m_contextMenuOpen = true;
    KillTimer(m_hwnd, kAutoHideDelayTimerId);
    SetForegroundWindow(m_hwnd);
    const UINT cmd = TrackPopupMenuEx(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
        screenPt.x,
        screenPt.y,
        m_hwnd,
        nullptr);
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    m_contextMenuOpen = false;

    switch (cmd) {
    case kCmdOpenNew:
        if (!clickedCopy.exePath.empty()) {
            const HINSTANCE res = ShellExecuteW(
                nullptr, L"open", clickedCopy.exePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(res) > 32) {
                StartBounce(clickedCopy.appKey, clickedCopy.isRunning ? 1 : 0);
            }
        }
        break;

    case kCmdTogglePin:
        if (!clickedCopy.exePath.empty()) {
            const std::wstring key = settings::NormalizeAppKey(clickedCopy.exePath);
            if (clickedCopy.isPinned) {
                auto& list = m_config.pinnedApps;
                list.erase(
                    std::remove_if(list.begin(), list.end(), [&](const settings::PinnedAppConfig& p) {
                        return settings::NormalizeAppKey(p.exePath) == key;
                    }),
                    list.end());
            } else {
                m_config.pinnedApps.push_back(settings::PinnedAppConfig{
                    key, clickedCopy.name, clickedCopy.exePath
                });
            }
            settings::SaveConfig(m_configPath, m_config);
            RefreshItems(true);
        }
        break;

    case kCmdCloseApp:
        for (HWND w : clickedCopy.windows) {
            if (IsWindow(w)) {
                if (m_config.animationsEnabled &&
                    m_config.openCloseAnimationsEnabled &&
                    m_animatorReady &&
                    IsWindowVisible(w) &&
                    !IsIconic(w)) {
                    auto snap = CaptureBestSnapshot(w, false, kActiveSnapshotMaxDim);
                    if (snap.ok) {
                        StoreSnapshotInCache(w, std::move(snap), false);
                        m_knownOpenHwnds.insert(w);
                    }
                }
                PostMessageW(w, WM_CLOSE, 0, 0);
            }
        }
        break;

    case kCmdOpenSettings:
        m_settingsWindow.Show(
            m_hInstance,
            m_hwnd,
            m_config,
            [this](const settings::DockConfig& newCfg, bool immediateSave) {
                ApplyConfigFromSettings(newCfg, immediateSave);
            },
            [this]() {
                ShellExecuteW(nullptr, L"open", m_configPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            },
            [this]() {
                return QueryRuntimeStats();
            });
        break;

    case kCmdAnimToggleMaster:
        m_config.animationsEnabled = !m_config.animationsEnabled;
        if (!m_config.animationsEnabled) {
            m_animator.Cancel();
            m_snapshotCache.clear();
            KillTimer(m_hwnd, kSnapshotTimerId);
            KillTimer(m_hwnd, kPendingOpenTimerId);
            m_animator.TrimIdleMemory();
            ScheduleIdleTrim(1000);
        } else if (m_animatorReady) {
            HWND fg = GetForegroundWindow();
            if (tracker::WindowTracker::IsTrackableAppWindow(fg, m_hwnd) && !IsIconic(fg)) {
                ScheduleSnapshotCapture(fg, 120);
            }
        }
        if (m_taskbarGuard) {
            m_taskbarGuard->SetNativeMinimizeAnimationDisabled(
                m_config.animationsEnabled && m_animatorReady);
        }
        UpdateMinimizeMouseHook();
        settings::SaveConfig(m_configPath, m_config);
        m_settingsWindow.SyncConfig(m_config);
        break;

    case kCmdAnimStyleGenie:
    case kCmdAnimStyleScale:
        m_config.minimizeAnimationStyle = (cmd == kCmdAnimStyleScale) ? L"scale" : L"genie";
        settings::SaveConfig(m_configPath, m_config);
        m_settingsWindow.SyncConfig(m_config);
        break;

    case kCmdAnimToggleOpenClose:
        m_config.openCloseAnimationsEnabled = !m_config.openCloseAnimationsEnabled;
        settings::SaveConfig(m_configPath, m_config);
        m_settingsWindow.SyncConfig(m_config);
        break;

    case kCmdThemeLiquidGlass:
    case kCmdThemeClearGlass:
    case kCmdThemeFrostedLight:
    case kCmdThemeFrostedDark:
    case kCmdThemeSolidDark: {
        if (cmd == kCmdThemeLiquidGlass) m_config.theme = L"liquid_glass";
        else if (cmd == kCmdThemeClearGlass) m_config.theme = L"clear_glass";
        else if (cmd == kCmdThemeFrostedLight) m_config.theme = L"frosted_light";
        else if (cmd == kCmdThemeFrostedDark) m_config.theme = L"frosted_dark";
        else m_config.theme = L"solid_dark";

        settings::SaveConfig(m_configPath, m_config);
        ApplyThemeToBackdrop();
        m_previewPopup.ApplyTheme(m_config.theme);
        m_statusWidget.ApplyTheme(m_config.theme);
        m_settingsWindow.SyncConfig(m_config);
        Render();
        break;
    }

    case kCmdSizeMini:
    case kCmdSizeSmall:
    case kCmdSizeMedium:
    case kCmdSizeLarge: {
        if (cmd == kCmdSizeMini) m_config.iconSize = 32;
        else if (cmd == kCmdSizeSmall) m_config.iconSize = 38;
        else if (cmd == kCmdSizeMedium) m_config.iconSize = 48;
        else m_config.iconSize = 58;

        m_hasTooltipRect = false;
        m_lastRegionMode = -1;
        settings::SaveConfig(m_configPath, m_config);
        UpdateLayoutAndPosition();
        UpdateTargetScales();
        UpdateWindowHitRegion(true);
        m_settingsWindow.SyncConfig(m_config);
        Render();
        break;
    }

    case kCmdToggleAutoHide:
        m_config.autoHide = !m_config.autoHide;
        KillTimer(m_hwnd, kAutoHideDelayTimerId);
        if (!m_config.autoHide) {
            m_autoHideRevealGraceUntilMs = 0;
            m_autoHideTarget = 0.0f;
            SyncAutoHideSensorWindow();
        } else {
            POINT cur{};
            bool overDock = false;
            if (GetCursorPos(&cur) && m_hwnd) {
                ScreenToClient(m_hwnd, &cur);
                const float scale = m_dpi / 96.0f;
                overDock = IsPointInDockInteractive(
                    static_cast<float>(cur.x) / scale,
                    static_cast<float>(cur.y) / scale);
            }
            m_mouseInside = overDock;
            if (!overDock) {
                m_autoHideTarget = 1.0f;
            }
        }
        settings::SaveConfig(m_configPath, m_config);
        m_settingsWindow.SyncConfig(m_config);
        break;

    case kCmdToggleWindowPreview:
        m_config.windowPreviewEnabled = !m_config.windowPreviewEnabled;
        if (!m_config.windowPreviewEnabled) {
            KillTimer(m_hwnd, kPreviewShowTimerId);
            KillTimer(m_hwnd, kPreviewHideTimerId);
            m_pendingPreviewAppKey.clear();
            m_previewPopup.Hide();
            m_previewPopup.TrimIdleMemory();
        }
        settings::SaveConfig(m_configPath, m_config);
        m_settingsWindow.SyncConfig(m_config);
        break;

    case kCmdToggleStatusWidget:
        m_config.statusWidgetEnabled = !m_config.statusWidgetEnabled;
        settings::SaveConfig(m_configPath, m_config);
        m_settingsWindow.SyncConfig(m_config);
        UpdateStatusWidgetVisibility();
        break;

    case kCmdToggleMagnification:
        m_config.magnificationEnabled = !m_config.magnificationEnabled;
        if (!m_config.magnificationEnabled) {
            m_hoverStrength = 0.0f;
            for (auto& item : m_items) {
                item.currentScale = 1.0f;
                item.targetScale = 1.0f;
            }
        }
        settings::SaveConfig(m_configPath, m_config);
        UpdateLayoutAndPosition();
        UpdateTargetScales();
        m_settingsWindow.SyncConfig(m_config);
        Render();
        break;

    case kCmdRefresh:
        RefreshItems(true);
        break;

    case kCmdOpenConfig:
        ShellExecuteW(nullptr, L"open", m_configPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;

    case kCmdExit:
        DestroyWindow(m_hwnd);
        break;

    default:
        break;
    }

    if (m_config.autoHide && cmd != kCmdToggleAutoHide && cmd != kCmdExit && m_hwnd) {
        POINT cur{};
        bool overDock = false;
        if (GetCursorPos(&cur)) {
            ScreenToClient(m_hwnd, &cur);
            const float scale = m_dpi / 96.0f;
            overDock = IsPointInDockInteractive(
                static_cast<float>(cur.x) / scale,
                static_cast<float>(cur.y) / scale);
        }
        if (!overDock) {
            m_mouseInside = false;
            if (m_bounces.empty() && !(m_previewPopup.IsVisible() && m_previewPopup.IsMouseInside())) {
                SetTimer(m_hwnd, kAutoHideDelayTimerId, kAutoHideDelayMs, nullptr);
            }
        }
    }
}

void DockWindow::UpdateFullscreenVisibility() {
    if (!m_hwnd) {
        return;
    }
    const bool fullscreen = m_tracker.IsFullscreenAppActive(m_hwnd);
    if (fullscreen && !m_hiddenForFullscreen) {
        m_hiddenForFullscreen = true;
        m_mouseInside = false;
        m_hoveredIndex = -1;
        m_hoverStrength = 0.0f;
        m_bounces.clear();
        m_previewPopup.Hide();
        KillTimer(m_hwnd, kPreviewShowTimerId);
        KillTimer(m_hwnd, kPreviewHideTimerId);
        m_pendingPreviewAppKey.clear();
        m_animator.Cancel();
        m_hasAnimTick = false;
        for (auto& item : m_items) {
            item.currentScale = 1.0f;
            item.targetScale = 1.0f;
            item.bounceOffsetDip = 0.0f;
            item.bounceSquashX = 1.0f;
            item.bounceSquashY = 1.0f;
        }
        ShowWindow(m_hwnd, SW_HIDE);
        SyncAutoHideSensorWindow();
        UpdateStatusWidgetVisibility();
        UpdateMinimizeMouseHook();
    } else if (!fullscreen && m_hiddenForFullscreen) {
        m_hiddenForFullscreen = false;
        UpdateMinimizeMouseHook();
        if (!m_hiddenForStartMenu) {
            UpdateDynamicVisualLayout();
            ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
            SyncAutoHideSensorWindow();
            UpdateStatusWidgetVisibility();
            Render();
        }
    }
}

void DockWindow::ScheduleIdleTrim(UINT delayMs) {
    if (m_hwnd) {
        SetTimer(m_hwnd, kIdleTrimTimerId, delayMs == 0 ? kIdleTrimDelayMs : delayMs, nullptr);
    }
}

void DockWindow::TrimGraphicsMemory() {
    if (m_gfx) {
        if (m_gfx->d2dContext) {
            m_gfx->d2dContext->SetTarget(nullptr);
        }
        if (m_gfx->d2dDevice) {
            m_gfx->d2dDevice->ClearResources(0);
        }
        if (m_gfx->d2dContext && m_targetBitmap) {
            m_gfx->d2dContext->SetTarget(m_targetBitmap.get());
        }
        if (m_gfx->d3dContext) {
            m_gfx->d3dContext->Flush();
        }
        if (m_gfx->dxgiDevice) {
            winrt::com_ptr<IDXGIDevice3> dxgi3;
            if (SUCCEEDED(m_gfx->dxgiDevice->QueryInterface(__uuidof(IDXGIDevice3), dxgi3.put_void())) && dxgi3) {
                dxgi3->Trim();
            }
        }
    }
    CoFreeUnusedLibrariesEx(0, 0);
}

void DockWindow::ApplyConfigFromSettings(const settings::DockConfig& newConfig, bool immediateSave) {
    const bool themeChanged = (settings::NormalizeThemeId(newConfig.theme) != settings::NormalizeThemeId(m_config.theme));
    const bool sizeChanged = (newConfig.iconSize != m_config.iconSize);
    const bool magChanged = (newConfig.magnificationEnabled != m_config.magnificationEnabled ||
                             std::fabs(newConfig.magnificationScale - m_config.magnificationScale) > 0.001f ||
                             std::fabs(newConfig.magnificationRadius - m_config.magnificationRadius) > 0.1f);
    const bool autoHideChanged = (newConfig.autoHide != m_config.autoHide);
    const bool previewChanged = (newConfig.windowPreviewEnabled != m_config.windowPreviewEnabled);
    const bool statusChanged = (newConfig.statusWidgetEnabled != m_config.statusWidgetEnabled);
    const bool animMasterChanged = (newConfig.animationsEnabled != m_config.animationsEnabled);
    const bool autoStartChanged = (newConfig.autoStart != m_config.autoStart);

    m_config = newConfig;
    m_config.theme = settings::NormalizeThemeId(m_config.theme);
    m_config.minimizeAnimationStyle = settings::NormalizeAnimationStyle(m_config.minimizeAnimationStyle);
    m_config.iconSize = std::clamp(m_config.iconSize, 24, 80);
    m_config.magnificationScale = std::clamp(m_config.magnificationScale, 1.0f, 2.2f);
    m_config.magnificationRadius = std::clamp(m_config.magnificationRadius, 60.0f, 300.0f);

    if (autoStartChanged) {
        std::wstring regErr;
        if (!settings::SetAutoStartEnabled(m_config.autoStart, regErr)) {
            m_config.autoStart = settings::IsAutoStartEnabled();
            m_settingsWindow.SyncConfig(m_config);
            MessageBoxW(
                m_settingsWindow.IsOpen() ? m_settingsWindow.Hwnd() : m_hwnd,
                regErr.c_str(),
                L"WinDock — Auto-Start",
                MB_ICONWARNING | MB_OK);
        }
    }

    if (themeChanged) {
        ApplyThemeToBackdrop();
        m_previewPopup.ApplyTheme(m_config.theme);
        m_statusWidget.ApplyTheme(m_config.theme);
    }

    if (statusChanged) {
        UpdateStatusWidgetVisibility();
    }

    if (autoHideChanged) {
        KillTimer(m_hwnd, kAutoHideDelayTimerId);
        if (!m_config.autoHide) {
            m_autoHideRevealGraceUntilMs = 0;
            m_autoHideTarget = 0.0f;
            SyncAutoHideSensorWindow();
        } else {
            POINT cur{};
            bool overDock = false;
            if (GetCursorPos(&cur) && m_hwnd) {
                ScreenToClient(m_hwnd, &cur);
                const float scale = m_dpi / 96.0f;
                overDock = IsPointInDockInteractive(
                    static_cast<float>(cur.x) / scale,
                    static_cast<float>(cur.y) / scale);
            }
            m_mouseInside = overDock;
            if (!overDock) {
                m_autoHideTarget = 1.0f;
            }
        }
    }

    if (previewChanged && !m_config.windowPreviewEnabled) {
        KillTimer(m_hwnd, kPreviewShowTimerId);
        KillTimer(m_hwnd, kPreviewHideTimerId);
        m_pendingPreviewAppKey.clear();
        m_previewPopup.Hide();
        m_previewPopup.TrimIdleMemory();
        ScheduleIdleTrim(1000);
    }

    if (animMasterChanged) {
        if (!m_config.animationsEnabled) {
            m_animator.Cancel();
            m_snapshotCache.clear();
            KillTimer(m_hwnd, kSnapshotTimerId);
            KillTimer(m_hwnd, kPendingOpenTimerId);
            m_animator.TrimIdleMemory();
            ScheduleIdleTrim(1000);
        } else if (m_animatorReady) {
            HWND fg = GetForegroundWindow();
            if (tracker::WindowTracker::IsTrackableAppWindow(fg, m_hwnd) && !IsIconic(fg)) {
                ScheduleSnapshotCapture(fg, 120);
            }
        }
        if (m_taskbarGuard) {
            m_taskbarGuard->SetNativeMinimizeAnimationDisabled(
                m_config.animationsEnabled && m_animatorReady);
        }
        UpdateMinimizeMouseHook();
    }

    if (sizeChanged || magChanged) {
        if (!m_config.magnificationEnabled) {
            m_hoverStrength = 0.0f;
            for (auto& item : m_items) {
                item.currentScale = 1.0f;
                item.targetScale = 1.0f;
            }
        }
        m_hasTooltipRect = false;
        m_lastRegionMode = -1;
        UpdateLayoutAndPosition();
        UpdateTargetScales();
        UpdateWindowHitRegion(true);
    }

    if (!m_hiddenForFullscreen && !m_hiddenForStartMenu) {
        Render();
    }

    if (immediateSave) {
        KillTimer(m_hwnd, kConfigSaveTimerId);
        m_configSavePending = false;
        settings::SaveConfig(m_configPath, m_config);
    } else {
        m_configSavePending = true;
        SetTimer(m_hwnd, kConfigSaveTimerId, kConfigSaveDebounceMs, nullptr);
    }
}

settings::RuntimeStats DockWindow::QueryRuntimeStats() const {
    settings::RuntimeStats stats{};
    stats.cachedSnapshots = m_snapshotCache.size();
    stats.presentationMode = m_backdropStatus;

    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(
            GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
            sizeof(pmc))) {
        stats.privateMb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
        stats.workingSetMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    }
    return stats;
}

void DockWindow::UpdateMinimizeMouseHook() {
    const bool wantHook = m_hwnd && m_config.animationsEnabled && m_animatorReady && !m_hiddenForFullscreen;
    if (wantHook && !m_mouseHook) {
        s_hookDock = this;
        s_pendingMinHwnd = nullptr;
        s_pendingMinTickMs = 0;
        m_mouseHook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, m_hInstance, 0);
        if (!m_mouseHook) {
            s_hookDock = nullptr;
        }
    } else if (!wantHook && m_mouseHook) {
        UnhookWindowsHookEx(m_mouseHook);
        m_mouseHook = nullptr;
        s_hookDock = nullptr;
        s_pendingMinHwnd = nullptr;
        s_pendingMinTickMs = 0;
    }
}

LRESULT CALLBACK DockWindow::LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode != HC_ACTION || (wParam != WM_LBUTTONDOWN && wParam != WM_LBUTTONUP)) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    DockWindow* dock = s_hookDock;
    if (!dock || !dock->m_hwnd) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
    if (!ms || (ms->flags & LLMHF_INJECTED) != 0) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    const POINT pt = ms->pt;
    const ULONGLONG nowMs = GetTickCount64();

    if (wParam == WM_LBUTTONDOWN) {
        if (s_pendingMinHwnd && (nowMs - s_pendingMinTickMs) > 3000) {
            s_pendingMinHwnd = nullptr;
        }

        HWND under = WindowFromPoint(pt);
        HWND root = under ? GetAncestor(under, GA_ROOT) : nullptr;
        if (!root ||
            root == dock->m_hwnd ||
            root == dock->m_previewPopup.Hwnd() ||
            root == dock->m_animator.OverlayHwnd() ||
            IsIconic(root)) {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        DWORD rootPid = 0;
        GetWindowThreadProcessId(root, &rootPid);
        if (rootPid == GetCurrentProcessId()) {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        const RECT bounds = capture::GetVisibleWindowBounds(root);
        const UINT dpi = GetDpiForWindow(root);
        const float scale = (dpi > 0 ? static_cast<float>(dpi) : 96.0f) / 96.0f;
        const LONG stripW = static_cast<LONG>(std::lround(240.0f * scale));
        const LONG stripH = static_cast<LONG>(std::lround(56.0f * scale));

        // Fast-path: 99% klik di luar area pojok kanan atas langsung dilewatkan tanpa SendMessageTimeoutW.
        if (pt.x < bounds.right - stripW || pt.x > bounds.right ||
            pt.y < bounds.top || pt.y > bounds.top + stripH) {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        if ((GetWindowLongPtrW(root, GWL_STYLE) & WS_MINIMIZEBOX) == 0 ||
            !tracker::WindowTracker::IsTrackableAppWindow(root, dock->m_hwnd) ||
            tracker::WindowTracker::IsWindowElevated(root)) {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        if (IsPointOnMinimizeButton(root, under, pt)) {
            s_pendingMinHwnd = root;
            s_pendingMinPt = pt;
            s_pendingMinTickMs = nowMs;
            return 1; // Tahan mouse-down agar aplikasi tidak menyembunyikan jendela duluan.
        }

        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    // WM_LBUTTONUP
    if (s_pendingMinHwnd != nullptr) {
        HWND target = s_pendingMinHwnd;
        const POINT downPt = s_pendingMinPt;
        const ULONGLONG downTick = s_pendingMinTickMs;
        s_pendingMinHwnd = nullptr;
        s_pendingMinTickMs = 0;

        if ((nowMs - downTick) <= 3000 && IsWindow(target) && !IsIconic(target)) {
            const bool nearDown = (std::abs(pt.x - downPt.x) <= 14 && std::abs(pt.y - downPt.y) <= 14);
            if (nearDown || IsPointOnMinimizeButton(target, WindowFromPoint(pt), pt)) {
                PostMessageW(
                    dock->m_hwnd,
                    WM_APP_INTERCEPTED_MINIMIZE,
                    0,
                    reinterpret_cast<LPARAM>(target));
            }
        }
        return 1; // Tahan pasangan mouse-up.
    }

    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

void DockWindow::SyncStatusWidgetGeometry() {
    const bool taskbarHidden = (m_taskbarGuard && m_taskbarGuard->IsTaskbarHidden());
    const float pillH = m_basePillRectDip.bottom - m_basePillRectDip.top;
    m_statusWidget.SyncGeometry(pillH, m_bottomGapDip, m_pillRadiusDip, taskbarHidden);
}

void DockWindow::UpdateStatusWidgetVisibility() {
    // Tetap tampil saat Auto-Hide Dock aktif, hanya sembunyi saat fullscreen, Start Menu, atau dimatikan user.
    const bool show = m_config.statusWidgetEnabled && !m_hiddenForFullscreen && !m_hiddenForStartMenu;
    m_statusWidget.SetVisible(show);
}

void DockWindow::UpdateStartMenuTaskbarState() {
    if (!m_hwnd || !m_taskbarGuard || !m_taskbarGuard->IsTaskbarHidden()) {
        return;
    }

    const bool startActive = m_tracker.IsStartMenuOrTaskbarActive();
    if (startActive && !m_hiddenForStartMenu) {
        m_hiddenForStartMenu = true;
        m_mouseInside = false;
        m_hoveredIndex = -1;
        m_hoverStrength = 0.0f;
        m_hasAnimTick = false;
        KillTimer(m_hwnd, kAutoHideDelayTimerId);
        KillTimer(m_hwnd, kPreviewShowTimerId);
        KillTimer(m_hwnd, kPreviewHideTimerId);
        m_pendingPreviewAppKey.clear();
        m_previewPopup.Hide();
        // Sembunyikan Dock sementara agar tidak menumpuk di atas Taskbar saat Start Menu terbuka.
        ShowWindow(m_hwnd, SW_HIDE);
        SyncAutoHideSensorWindow();
        UpdateStatusWidgetVisibility();
        m_taskbarGuard->SetTemporarilyVisible(true);
    } else if (!startActive && m_hiddenForStartMenu) {
        m_hiddenForStartMenu = false;
        m_taskbarGuard->SetTemporarilyVisible(false);
        if (!m_hiddenForFullscreen) {
            UpdateDynamicVisualLayout();
            ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
            SyncAutoHideSensorWindow();
            UpdateStatusWidgetVisibility();
            Render();
        }
    }
}

LRESULT CALLBACK DockWindow::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DockWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<DockWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) {
            self->m_hwnd = hwnd;
        }
    } else {
        self = reinterpret_cast<DockWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DockWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        // Kritis: klik di Dock tidak boleh mencuri fokus window aktif.
        return MA_NOACTIVATE;

    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(m_hwnd, &pt);
        const float scale = m_dpi / 96.0f;
        const float xDip = static_cast<float>(pt.x) / scale;
        const float yDip = static_cast<float>(pt.y) / scale;

        if (m_config.autoHide && m_autoHideProgress >= 0.01f) {
            const RECT sensor = GetAutoHideSensorRectPx();
            if (PtInRect(&sensor, pt) != FALSE) {
                return HTCLIENT;
            }
            if (m_autoHideProgress >= 0.98f) {
                return HTTRANSPARENT;
            }
        }

        if (IsPointInDockInteractive(xDip, yDip)) {
            return HTCLIENT;
        }
        return HTTRANSPARENT;
    }

    case WM_MOUSEMOVE: {
        if (!m_trackingMouseLeave) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = m_hwnd;
            TrackMouseEvent(&tme);
            m_trackingMouseLeave = true;
        }

        const float scale = m_dpi / 96.0f;
        m_mouseXDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        m_mouseYDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;

        // Jika kursor masuk strip sensor saat auto-hide penuh, langsung munculkan Dock.
        if (m_config.autoHide && m_autoHideProgress >= 0.95f) {
            RevealFromAutoHide();
            return 0;
        }

        // Bila kursor sudah melewati batas presisi kapsul/ikon (mis. naik ke area tooltip/Antigravity),
        // lepas hover seketika agar tooltip hilang dan input langsung kembali ke aplikasi di belakangnya.
        if (!IsPointInDockInteractive(m_mouseXDip, m_mouseYDip)) {
            const bool wasHovered = (m_hoveredIndex != -1);
            m_mouseInside = false;
            m_hoveredIndex = -1;
            m_hasTooltipRect = false;
            if (m_config.magnificationEnabled) {
                UpdateTargetScales();
            } else if (wasHovered) {
                Render();
            }
            UpdateWindowHitRegion();
            if (m_config.autoHide && !m_contextMenuOpen && m_bounces.empty() &&
                !(m_previewPopup.IsVisible() && m_previewPopup.IsMouseInside())) {
                SetTimer(m_hwnd, kAutoHideDelayTimerId, kAutoHideDelayMs, nullptr);
            }
            UpdatePreviewHoverState(-1);
            return 0;
        }

        const float visibleBottomDip = static_cast<float>(
            m_visibleBottomPx > 0 ? m_visibleBottomPx : static_cast<LONG>(m_heightPx)) / scale;
        const float pillInteractiveBottomDip = (m_currentPillRectDip.top < visibleBottomDip)
            ? std::max(m_currentPillRectDip.bottom, visibleBottomDip)
            : m_currentPillRectDip.bottom;
        bool pillInteractive = (m_mouseXDip >= m_currentPillRectDip.left && m_mouseXDip <= m_currentPillRectDip.right &&
                                m_mouseYDip >= m_currentPillRectDip.top && m_mouseYDip <= pillInteractiveBottomDip);
        if (!pillInteractive) {
            for (const auto& item : m_items) {
                if (m_mouseXDip >= item.drawRectDip.left - 2.0f && m_mouseXDip <= item.drawRectDip.right + 2.0f &&
                    m_mouseYDip >= item.drawRectDip.top && m_mouseYDip <= item.drawRectDip.bottom) {
                    pillInteractive = true;
                    break;
                }
            }
        }
        if (m_config.autoHide && m_autoHideProgress > 0.01f && !pillInteractive &&
            IsPointInAutoHideSensor(m_mouseXDip, m_mouseYDip)) {
            KillTimer(m_hwnd, kAutoHideDelayTimerId);
            m_autoHideTarget = 0.0f;
            m_autoHideRevealGraceUntilMs = GetTickCount64() + kAutoHideRevealGraceMs;
            m_mouseInside = true;
            if (m_hoveredIndex != -1 || m_hasTooltipRect) {
                m_hoveredIndex = -1;
                m_hasTooltipRect = false;
                UpdatePreviewHoverState(-1);
            }
            return 0;
        }

        KillTimer(m_hwnd, kAutoHideDelayTimerId);
        m_autoHideTarget = 0.0f;
        m_mouseInside = true;

        const int hit = HitTestIcon(m_mouseXDip, m_mouseYDip);
        const bool hoverChanged = (hit != m_hoveredIndex);
        m_hoveredIndex = hit;
        if (hoverChanged) {
            UpdatePreviewHoverState(hit);
        }

        if (m_config.magnificationEnabled) {
            UpdateTargetScales();
        } else if (hoverChanged) {
            Render();
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouseLeave = false;
        m_mouseInside = false;
        if (m_hoveredIndex != -1 || m_hasTooltipRect) {
            m_hoveredIndex = -1;
            m_hasTooltipRect = false;
            if (!m_config.magnificationEnabled) {
                Render();
            }
        }
        UpdatePreviewHoverState(-1);
        if (m_config.magnificationEnabled) {
            UpdateTargetScales();
        }
        UpdateWindowHitRegion();
        if (m_config.autoHide && !m_contextMenuOpen && m_bounces.empty() &&
            !(m_previewPopup.IsVisible() && m_previewPopup.IsMouseInside())) {
            SetTimer(m_hwnd, kAutoHideDelayTimerId, kAutoHideDelayMs, nullptr);
        }
        return 0;

    case WM_LBUTTONUP: {
        const float scale = m_dpi / 96.0f;
        const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        const int hit = HitTestIcon(xDip, yDip);
        HandleLeftClick(hit);
        return 0;
    }

    case WM_RBUTTONUP: {
        const float scale = m_dpi / 96.0f;
        const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        const int hit = HitTestIcon(xDip, yDip);
        POINT screenPt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ClientToScreen(m_hwnd, &screenPt);
        ShowContextMenu(hit, screenPt);
        return 0;
    }

    case WM_APP_TRACKER_EVENT:
        SetTimer(m_hwnd, kDebounceTimerId, kDebounceDelayMs, nullptr);
        return 0;

    case WM_APP_TRAY_SHOWN:
        UpdateStartMenuTaskbarState();
        if (m_taskbarGuard && m_taskbarGuard->IsTaskbarHidden() && !m_hiddenForStartMenu) {
            m_taskbarGuard->EnforceHiddenIfNeeded();
        }
        return 0;

    case WM_APP_ANIM_EVENT:
        HandleWindowAnimEvent(
            static_cast<tracker::WindowAnimEvent>(wParam),
            reinterpret_cast<HWND>(lParam));
        return 0;

    case WM_APP_INTERCEPTED_MINIMIZE: {
        HWND target = reinterpret_cast<HWND>(lParam);
        if (target && IsWindow(target) && !IsIconic(target)) {
            int itemIdx = -1;
            for (std::size_t i = 0; i < m_items.size(); ++i) {
                const auto& wins = m_items[i].windows;
                if (std::find(wins.begin(), wins.end(), target) != wins.end()) {
                    itemIdx = static_cast<int>(i);
                    break;
                }
            }
            AnimateMinimizeWindow(target, itemIdx, false);
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == kDebounceTimerId) {
            KillTimer(m_hwnd, kDebounceTimerId);
            m_tracker.ClearPendingNotify();
            UpdateStartMenuTaskbarState();
            UpdateFullscreenVisibility();
            RefreshItems(false);
        } else if (wParam == kAutoHideDelayTimerId) {
            KillTimer(m_hwnd, kAutoHideDelayTimerId);
            if (!m_config.autoHide || m_contextMenuOpen || !m_bounces.empty() ||
                (m_previewPopup.IsVisible() && m_previewPopup.IsMouseInside())) {
                return 0;
            }
            const ULONGLONG nowMs = GetTickCount64();
            if (m_autoHideRevealGraceUntilMs != 0 && nowMs < m_autoHideRevealGraceUntilMs) {
                const UINT remainMs = static_cast<UINT>(m_autoHideRevealGraceUntilMs - nowMs) + 40u;
                SetTimer(m_hwnd, kAutoHideDelayTimerId, remainMs, nullptr);
                return 0;
            }
            m_autoHideRevealGraceUntilMs = 0;

            POINT cur{};
            if (GetCursorPos(&cur) && m_hwnd) {
                ScreenToClient(m_hwnd, &cur);
                const float scale = m_dpi / 96.0f;
                if (IsPointInDockInteractive(
                        static_cast<float>(cur.x) / scale,
                        static_cast<float>(cur.y) / scale)) {
                    m_mouseInside = true;
                    return 0;
                }
            }
            m_mouseInside = false;
            m_autoHideTarget = 1.0f;
        } else if (wParam == kPreviewShowTimerId) {
            KillTimer(m_hwnd, kPreviewShowTimerId);
            const std::wstring targetKey = m_pendingPreviewAppKey;
            m_pendingPreviewAppKey.clear();
            if (m_config.windowPreviewEnabled &&
                m_mouseInside &&
                !m_contextMenuOpen &&
                !targetKey.empty() &&
                m_hoveredIndex >= 0 &&
                m_hoveredIndex < static_cast<int>(m_items.size()) &&
                m_items[static_cast<std::size_t>(m_hoveredIndex)].appKey == targetKey) {
                OpenPreviewForItem(m_hoveredIndex);
            }
        } else if (wParam == kPreviewHideTimerId) {
            KillTimer(m_hwnd, kPreviewHideTimerId);
            if (!m_previewPopup.IsMouseInside() && !m_mouseInside) {
                m_previewPopup.Hide();
                ScheduleIdleTrim();
            } else if (!m_previewPopup.IsMouseInside() &&
                       (m_hoveredIndex < 0 ||
                        m_hoveredIndex >= static_cast<int>(m_items.size()) ||
                        m_items[static_cast<std::size_t>(m_hoveredIndex)].appKey != m_previewPopup.ActiveAppKey())) {
                m_previewPopup.Hide();
                ScheduleIdleTrim();
            }
        } else if (wParam == kIdleTrimTimerId) {
            KillTimer(m_hwnd, kIdleTrimTimerId);
            if (!m_animator.IsPlaying()) {
                for (auto it = m_snapshotCache.begin(); it != m_snapshotCache.end(); ) {
                    if (!it->second.wasMinimized || !IsWindow(it->first)) {
                        it = m_snapshotCache.erase(it);
                    } else {
                        ++it;
                    }
                }
                m_animator.TrimIdleMemory();
            }
            if (!m_previewPopup.IsVisible()) {
                m_previewPopup.TrimIdleMemory();
            }
            if (!m_animator.IsPlaying() && !m_previewPopup.IsVisible() && !IsDockVisualAnimationActive()) {
                TrimGraphicsMemory();
            } else {
                ScheduleIdleTrim();
            }
        } else if (wParam == kConfigSaveTimerId) {
            KillTimer(m_hwnd, kConfigSaveTimerId);
            if (m_configSavePending) {
                m_configSavePending = false;
                settings::SaveConfig(m_configPath, m_config);
            }
        } else if (wParam == kSnapshotTimerId) {
            KillTimer(m_hwnd, kSnapshotTimerId);
            HWND target = m_pendingSnapshotHwnd;
            m_pendingSnapshotHwnd = nullptr;
            if (m_config.animationsEnabled &&
                m_animatorReady &&
                !m_hiddenForFullscreen &&
                target &&
                tracker::WindowTracker::IsTrackableAppWindow(target, m_hwnd) &&
                !IsIconic(target)) {
                auto snap = CaptureBestSnapshot(target, false, kActiveSnapshotMaxDim);
                if (snap.ok) {
                    StoreSnapshotInCache(target, std::move(snap), false);
                    ScheduleIdleTrim();
                }
            }
        } else if (wParam == kPendingOpenTimerId) {
            KillTimer(m_hwnd, kPendingOpenTimerId);
            HWND target = m_pendingOpenHwnd;
            m_pendingOpenHwnd = nullptr;
            if (target &&
                m_knownOpenHwnds.find(target) == m_knownOpenHwnds.end() &&
                tracker::WindowTracker::IsTrackableAppWindow(target, m_hwnd) &&
                !IsIconic(target) &&
                !IsZoomed(target)) {
                m_knownOpenHwnds.insert(target);
                if (m_config.animationsEnabled &&
                    m_config.openCloseAnimationsEnabled &&
                    m_animatorReady &&
                    !m_hiddenForFullscreen &&
                    !m_hiddenForStartMenu) {
                    auto snap = CaptureBestSnapshot(target, false, kActiveSnapshotMaxDim);
                    if (snap.ok) {
                        StoreSnapshotInCache(target, std::move(snap), false);
                        auto it = m_snapshotCache.find(target);
                        if (it != m_snapshotCache.end()) {
                            animation::AnimationRequest req{};
                            req.frame = &it->second.frame;
                            req.targetDockRect = it->second.frame.frameBounds;
                            req.style = animation::AnimationStyle::OpenPopIn;
                            req.reverse = false;
                            req.durationMs = kOpenPopInDurationMs;
                            req.insertAfterHwnd = OverlayInsertAfterHwnd();
                            req.holdAfterEndMs = 0.0;

                            std::wstring err;
                            (void)m_animator.Start(req, err);
                        }
                    }
                }
            }
        }
        return 0;

    case WM_HOTKEY:
        if (wParam == kExitHotkeyId) {
            DestroyWindow(m_hwnd);
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(m_hwnd);
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wParam != FALSE && m_taskbarGuard) {
            m_taskbarGuard->RestoreNow();
        }
        return 0;

    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
        UpdateLayoutAndPosition();
        UpdateTargetScales();
        Render();
        return 0;

    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        if (m_taskbarCreatedMsg != 0 && msg == m_taskbarCreatedMsg) {
            if (m_taskbarGuard && m_taskbarGuard->IsTaskbarHidden()) {
                m_taskbarGuard->EnforceHiddenIfNeeded();
                UpdateLayoutAndPosition();
                Render();
            }
            return 0;
        }
        break;
    }

    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

} // namespace windock::dock
