#include "dock/preview_popup.hpp"
#include "dock/dock_theme.hpp"

#include <d2d1effects.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <inspectable.h>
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

namespace windock::dock {
namespace {

constexpr wchar_t kPreviewClassName[] = L"WinDockPreviewPopupWindow";
constexpr wchar_t kPreviewTitle[] = L"WinDock Window Preview";

constexpr std::size_t kMaxVisibleCards = 8;
constexpr float kOuterPadDip = 10.0f;
constexpr float kCardGapDip = 8.0f;
constexpr float kCardPadXDip = 8.0f;
constexpr float kCardPadTopDip = 6.0f;
constexpr float kCardPadBottomDip = 8.0f;
constexpr float kHeaderRowDip = 24.0f;
constexpr float kThumbHeightDip = 112.0f;
constexpr float kDefaultCardWidthDip = 212.0f;
constexpr float kMinCardWidthDip = 136.0f;
constexpr float kCloseSizeDip = 18.0f;
constexpr float kSmallIconDip = 15.0f;
constexpr float kGapAboveIconDip = 10.0f;

class PreviewBlurEffect : public winrt::implements<
    PreviewBlurEffect,
    winrt::Windows::Graphics::Effects::IGraphicsEffect,
    winrt::Windows::Graphics::Effects::IGraphicsEffectSource,
    ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop> {
public:
    explicit PreviewBlurEffect(float blurAmount) : m_blurAmount(blurAmount) {}

    void SetSource(winrt::Windows::Graphics::Effects::IGraphicsEffectSource const& source) {
        m_source = source;
    }

    winrt::hstring Name() const { return m_name; }
    void Name(winrt::hstring const& value) { m_name = value; }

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
    winrt::hstring m_name{ L"WinDockPreviewBlur" };
    float m_blurAmount = 22.0f;
    winrt::Windows::Graphics::Effects::IGraphicsEffectSource m_source{ nullptr };
};

bool PtInRectF(const D2D1_RECT_F& r, float x, float y) noexcept {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

} // namespace

struct PreviewPopup::CompositionState {
    winrt::Windows::UI::Composition::Compositor compositor{ nullptr };
    winrt::Windows::UI::Composition::Desktop::DesktopWindowTarget desktopTarget{ nullptr };
    winrt::Windows::UI::Composition::ContainerVisual rootVisual{ nullptr };
    winrt::Windows::UI::Composition::SpriteVisual backdropVisual{ nullptr };
    winrt::Windows::UI::Composition::CompositionEffectBrush backdropBrush{ nullptr };
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry clipGeom{ nullptr };
    winrt::Windows::UI::Composition::SpriteVisual contentVisual{ nullptr };
};

PreviewPopup::PreviewPopup() = default;

PreviewPopup::~PreviewPopup() {
    Shutdown();
}

void PreviewPopup::SetCallbacks(
    std::function<void(HWND, int)> onSelectWindow,
    std::function<void(HWND)> onCloseWindow,
    std::function<void()> onMouseEnter,
    std::function<void()> onMouseLeave) {
    m_onSelectWindow = std::move(onSelectWindow);
    m_onCloseWindow = std::move(onCloseWindow);
    m_onMouseEnter = std::move(onMouseEnter);
    m_onMouseLeave = std::move(onMouseLeave);
}

bool PreviewPopup::CreateTextResources() {
    if (!m_dwriteFactory) {
        return false;
    }

    HRESULT hr = m_dwriteFactory->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        11.5f,
        L"en-us",
        m_titleFormat.put());
    if (FAILED(hr)) {
        return false;
    }
    m_titleFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    m_titleFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    m_titleFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    DWRITE_TRIMMING trimming{};
    trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    if (SUCCEEDED(m_dwriteFactory->CreateEllipsisTrimmingSign(
            m_titleFormat.get(), m_ellipsisTrimming.put())) && m_ellipsisTrimming) {
        m_titleFormat->SetTrimming(&trimming, m_ellipsisTrimming.get());
    }

    hr = m_dwriteFactory->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        11.0f,
        L"en-us",
        m_headerFormat.put());
    if (FAILED(hr)) {
        return false;
    }
    m_headerFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    m_headerFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    m_headerFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    hr = m_dwriteFactory->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        10.5f,
        L"en-us",
        m_badgeFormat.put());
    if (FAILED(hr)) {
        return false;
    }
    m_badgeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    m_badgeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    m_badgeFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    return true;
}

bool PreviewPopup::BindSwapChainTarget() {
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
    return SUCCEEDED(hr);
}

bool PreviewPopup::InitializePresentation(std::wstring& outError) {
    if (!m_hwnd) {
        constexpr DWORD kExStyle =
            WS_EX_NOREDIRECTIONBITMAP |
            WS_EX_TOPMOST |
            WS_EX_TOOLWINDOW |
            WS_EX_NOACTIVATE;

        m_hwnd = CreateWindowExW(
            kExStyle,
            kPreviewClassName,
            kPreviewTitle,
            WS_POPUP,
            0, 0,
            std::max(1, static_cast<int>(m_widthPx)),
            std::max(1, static_cast<int>(m_heightPx)),
            nullptr,
            nullptr,
            m_hInstance,
            this);
        if (!m_hwnd) {
            outError = L"Gagal membuat jendela PreviewPopup.";
            return false;
        }
        m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
        const BOOL useHostBackdrop = TRUE;
        DwmSetWindowAttribute(m_hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &useHostBackdrop, sizeof(useHostBackdrop));
    }

    winrt::com_ptr<IDXGIAdapter> adapter;
    HRESULT hr = m_gfx->dxgiDevice->GetAdapter(adapter.put());
    if (FAILED(hr)) {
        outError = L"GetAdapter untuk PreviewPopup gagal.";
        return false;
    }

    winrt::com_ptr<IDXGIFactory2> dxgiFactory;
    hr = adapter->GetParent(__uuidof(IDXGIFactory2), dxgiFactory.put_void());
    if (FAILED(hr)) {
        outError = L"GetParent(IDXGIFactory2) untuk PreviewPopup gagal.";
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
        outError = L"CreateSwapChainForComposition untuk PreviewPopup gagal.";
        return false;
    }

    m_usingHostBackdrop = false;
    m_canAnimateBlur = false;
    try {
        namespace wuc = winrt::Windows::UI::Composition;
        auto comp = std::make_unique<CompositionState>();

        comp->compositor = wuc::Compositor();
        auto desktopInterop = comp->compositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
        winrt::check_hresult(desktopInterop->CreateDesktopWindowTarget(
            m_hwnd,
            TRUE,
            reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(
                winrt::put_abi(comp->desktopTarget))));

        comp->rootVisual = comp->compositor.CreateContainerVisual();
        comp->desktopTarget.Root(comp->rootVisual);

        const auto& theme = GetThemeStyle(m_themeId);
        const float initBlur = theme.useBackdropBlur ? std::max(16.0f, theme.blurRadius) : 20.0f;

        auto blurEffect = winrt::make_self<PreviewBlurEffect>(initBlur);
        blurEffect->SetSource(wuc::CompositionEffectSourceParameter(L"source"));

        wuc::CompositionEffectFactory effectFactory{ nullptr };
        bool dynamicBlur = false;
        try {
            auto animProps = winrt::single_threaded_vector<winrt::hstring>({ L"WinDockPreviewBlur.BlurAmount" });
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
                throw winrt::hresult_error(E_FAIL);
            }
            const auto status = staticFactory.LoadStatus();
            if (status != wuc::CompositionEffectFactoryLoadStatus::Success &&
                status != wuc::CompositionEffectFactoryLoadStatus::Pending) {
                throw winrt::hresult_error(E_FAIL);
            }
            effectFactory = staticFactory;
        }

        comp->backdropBrush = effectFactory.CreateBrush();
        comp->backdropBrush.SetSourceParameter(L"source", comp->compositor.CreateHostBackdropBrush());

        comp->backdropVisual = comp->compositor.CreateSpriteVisual();
        comp->backdropVisual.Brush(comp->backdropBrush);

        comp->clipGeom = comp->compositor.CreateRoundedRectangleGeometry();
        comp->backdropVisual.Clip(comp->compositor.CreateGeometricClip(comp->clipGeom));
        comp->rootVisual.Children().InsertAtTop(comp->backdropVisual);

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
        ApplyThemeToBackdrop();
    } catch (const winrt::hresult_error&) {
        m_comp.reset();
        m_usingHostBackdrop = false;
        m_canAnimateBlur = false;
    }

    if (!m_usingHostBackdrop) {
        if (FAILED(hr = m_gfx->dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, m_fallbackTarget.put())) ||
            FAILED(hr = m_gfx->dcompDevice->CreateVisual(m_fallbackVisual.put())) ||
            FAILED(hr = m_fallbackVisual->SetContent(m_swapChain.get())) ||
            FAILED(hr = m_fallbackTarget->SetRoot(m_fallbackVisual.get()))) {
            outError = L"Inisialisasi DirectComposition fallback untuk PreviewPopup gagal.";
            return false;
        }
        m_gfx->dcompDevice->Commit();
    }

    return BindSwapChainTarget();
}

bool PreviewPopup::Initialize(
    HINSTANCE hInstance,
    windock::core::GraphicsContext& gfx,
    IDWriteFactory* dwriteFactory,
    std::wstring& outError) {
    Shutdown();

    m_hInstance = hInstance;
    m_gfx = &gfx;
    m_dwriteFactory = dwriteFactory;

    if (!CreateTextResources()) {
        outError = L"Gagal membuat resource DirectWrite untuk PreviewPopup.";
        return false;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPreviewClassName;
    if (!RegisterClassExW(&wc)) {
        outError = L"Gagal mendaftarkan window class PreviewPopup.";
        return false;
    }
    m_classRegistered = true;

    m_dpi = static_cast<float>(GetDpiForSystem());
    m_widthPx = 0;
    m_heightPx = 0;
    // Presentation (HWND + Compositor + SwapChain) dibuat secara lazy saat Show() pertama
    // agar memakai 0 KB VRAM/Compositor selama idle.
    return true;
}

void PreviewPopup::SyncCompositionSize() {
    if (!m_comp || !m_usingHostBackdrop) {
        return;
    }
    const float scale = m_dpi / 96.0f;
    const winrt::Windows::Foundation::Numerics::float2 sz{
        static_cast<float>(m_widthPx),
        static_cast<float>(m_heightPx)
    };
    m_comp->rootVisual.Size(sz);
    m_comp->backdropVisual.Size(sz);
    m_comp->contentVisual.Size(sz);

    const float radPx = m_panelRadiusDip * scale;
    m_comp->clipGeom.Offset({ 0.0f, 0.0f });
    m_comp->clipGeom.Size(sz);
    m_comp->clipGeom.CornerRadius({ radPx, radPx });
}

void PreviewPopup::ReleasePresentation() {
    if (m_gfx && m_gfx->d2dContext) {
        m_gfx->d2dContext->SetTarget(nullptr);
    }
    m_targetBitmap = nullptr;

    if (m_fallbackVisual) {
        m_fallbackVisual->SetContent(nullptr);
    }
    if (m_fallbackTarget) {
        m_fallbackTarget->SetRoot(nullptr);
    }
    if ((m_fallbackVisual || m_fallbackTarget) && m_gfx && m_gfx->dcompDevice) {
        m_gfx->dcompDevice->Commit();
    }
    m_fallbackVisual = nullptr;
    m_fallbackTarget = nullptr;

    if (m_comp) {
        m_comp->contentVisual = nullptr;
        m_comp->backdropBrush = nullptr;
        m_comp->backdropVisual = nullptr;
        m_comp->clipGeom = nullptr;
        m_comp->rootVisual = nullptr;
        try {
            if (m_comp->desktopTarget) {
                m_comp->desktopTarget.Close();
            }
            if (m_comp->compositor) {
                m_comp->compositor.Close();
            }
        } catch (const winrt::hresult_error&) {
        }
        m_comp->desktopTarget = nullptr;
        m_comp->compositor = nullptr;
        m_comp.reset();
    }

    m_swapChain = nullptr;
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }

    m_widthPx = 0;
    m_heightPx = 0;
    m_usingHostBackdrop = false;
    m_canAnimateBlur = false;
}

void PreviewPopup::Shutdown() {
    Hide();
    ReleasePresentation();

    m_ellipsisTrimming = nullptr;
    m_badgeFormat = nullptr;
    m_headerFormat = nullptr;
    m_titleFormat = nullptr;

    if (m_classRegistered && m_hInstance) {
        UnregisterClassW(kPreviewClassName, m_hInstance);
        m_classRegistered = false;
    }

    m_dwriteFactory = nullptr;
    m_gfx = nullptr;
}

void PreviewPopup::ApplyThemeToBackdrop() {
    if (!m_comp || !m_usingHostBackdrop || !m_comp->backdropVisual) {
        return;
    }
    const auto& theme = GetThemeStyle(m_themeId);
    m_comp->backdropVisual.IsVisible(theme.useBackdropBlur);
    if (m_canAnimateBlur && m_comp->backdropBrush && theme.useBackdropBlur) {
        try {
            m_comp->backdropBrush.Properties().InsertScalar(
                L"WinDockPreviewBlur.BlurAmount", std::max(16.0f, theme.blurRadius));
        } catch (const winrt::hresult_error&) {
        }
    }
}

void PreviewPopup::ApplyTheme(const std::wstring& themeId) {
    m_themeId = themeId;
    ApplyThemeToBackdrop();
    if (m_visible) {
        Render();
    }
}

void PreviewPopup::Show(
    const std::wstring& appKey,
    const std::wstring& appName,
    int itemIndex,
    const RECT& anchorIconScreenRect,
    const std::wstring& themeId,
    ID2D1Bitmap* appIcon,
    std::vector<PreviewWindowCardInput> cards) {
    if (!m_gfx || !m_gfx->d2dContext || !m_hInstance || cards.empty()) {
        Hide();
        return;
    }

    m_activeAppKey = appKey;
    m_appName = appName;
    m_itemIndex = itemIndex;
    m_themeId = themeId;
    m_appIcon.copy_from(appIcon);
    m_hoveredCardIndex = -1;
    m_hoveredCloseIndex = -1;

    m_cards.clear();
    m_overflowCount = 0;
    if (cards.size() > kMaxVisibleCards) {
        m_overflowCount = static_cast<int>(cards.size() - kMaxVisibleCards);
        cards.resize(kMaxVisibleCards);
    }

    m_cards.reserve(cards.size());
    for (auto& input : cards) {
        CardEntry entry{};
        entry.hwnd = input.hwnd;
        entry.title = input.title.empty() ? appName : input.title;
        entry.isMinimized = input.isMinimized;
        entry.isForeground = input.isForeground;
        entry.isElevated = input.isElevated;

        if (input.snapshot.ok && input.snapshot.texture) {
            winrt::com_ptr<IDXGISurface> dxgiSurface;
            if (SUCCEEDED(input.snapshot.texture->QueryInterface(
                    __uuidof(IDXGISurface), dxgiSurface.put_void()))) {
                const D2D1_ALPHA_MODE alphaMode = input.snapshot.isPremultipliedAlpha
                    ? D2D1_ALPHA_MODE_PREMULTIPLIED
                    : D2D1_ALPHA_MODE_IGNORE;
                const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_NONE,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, alphaMode));
                winrt::com_ptr<ID2D1Bitmap1> bmp;
                if (SUCCEEDED(m_gfx->d2dContext->CreateBitmapFromDxgiSurface(
                        dxgiSurface.get(), &props, bmp.put()))) {
                    entry.thumbBitmap = std::move(bmp);
                    entry.texW = input.snapshot.textureWidth;
                    entry.texH = input.snapshot.textureHeight;
                    entry.uvLeft = input.snapshot.uvLeft;
                    entry.uvTop = input.snapshot.uvTop;
                    entry.uvRight = input.snapshot.uvRight;
                    entry.uvBottom = input.snapshot.uvBottom;
                }
            }
        }

        m_cards.push_back(std::move(entry));
    }

    LayoutAndPosition(anchorIconScreenRect);
    if (!m_hwnd || !m_swapChain) {
        Hide();
        return;
    }
    ApplyThemeToBackdrop();
    UpdateWindowRegion();
    Render();

    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    m_visible = true;
}

void PreviewPopup::Hide() {
    m_visible = false;
    m_mouseInside = false;
    m_trackingMouseLeave = false;
    m_hoveredCardIndex = -1;
    m_hoveredCloseIndex = -1;
    m_activeAppKey.clear();
    m_itemIndex = -1;
    m_overflowCount = 0;
    m_appIcon = nullptr;
    m_cards.clear();

    if (m_hwnd) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

void PreviewPopup::TrimIdleMemory() {
    if (m_visible) {
        return;
    }
    ReleasePresentation();
}

void PreviewPopup::LayoutAndPosition(const RECT& anchorIconScreenRect) {
    HMONITOR monitor = MonitorFromRect(&anchorIconScreenRect, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(monitor, &mi);

    m_dpi = m_hwnd ? static_cast<float>(GetDpiForWindow(m_hwnd)) : static_cast<float>(GetDpiForSystem());
    const float scale = m_dpi / 96.0f;
    const float monWidthDip = static_cast<float>(mi.rcMonitor.right - mi.rcMonitor.left) / scale;
    const float maxPanelWidthDip = std::max(240.0f, monWidthDip * 0.92f);

    const std::size_t count = m_cards.size();
    const float overflowBadgeDip = (m_overflowCount > 0) ? 38.0f : 0.0f;
    const float fixedDip = kOuterPadDip * 2.0f +
                           (count > 1 ? static_cast<float>(count - 1) * kCardGapDip : 0.0f) +
                           overflowBadgeDip;

    float cardW = kDefaultCardWidthDip;
    if (count > 0 && fixedDip + static_cast<float>(count) * cardW > maxPanelWidthDip) {
        cardW = std::clamp(
            (maxPanelWidthDip - fixedDip) / static_cast<float>(count),
            kMinCardWidthDip,
            kDefaultCardWidthDip);
    }

    const float cardH = kCardPadTopDip + kHeaderRowDip + kThumbHeightDip + kCardPadBottomDip;
    const float panelW = fixedDip + static_cast<float>(count) * cardW;
    const float panelH = kOuterPadDip * 2.0f + cardH;

    m_canvasWidthDip = panelW;
    m_canvasHeightDip = panelH;
    m_panelRectDip = D2D1::RectF(0.0f, 0.0f, panelW, panelH);
    m_panelRadiusDip = 16.0f;

    float cursorX = kOuterPadDip;
    const float cardTop = kOuterPadDip;
    for (auto& card : m_cards) {
        card.cardRectDip = D2D1::RectF(cursorX, cardTop, cursorX + cardW, cardTop + cardH);

        const float headerTop = cardTop + kCardPadTopDip;
        const float headerCenterY = headerTop + kHeaderRowDip * 0.5f;

        card.iconRectDip = D2D1::RectF(
            cursorX + kCardPadXDip,
            headerCenterY - kSmallIconDip * 0.5f,
            cursorX + kCardPadXDip + kSmallIconDip,
            headerCenterY + kSmallIconDip * 0.5f);

        card.closeRectDip = D2D1::RectF(
            cursorX + cardW - kCardPadXDip - kCloseSizeDip,
            headerCenterY - kCloseSizeDip * 0.5f,
            cursorX + cardW - kCardPadXDip,
            headerCenterY + kCloseSizeDip * 0.5f);

        card.titleRectDip = D2D1::RectF(
            card.iconRectDip.right + 6.0f,
            headerTop,
            card.closeRectDip.left - 4.0f,
            headerTop + kHeaderRowDip);

        card.thumbRectDip = D2D1::RectF(
            cursorX + kCardPadXDip,
            headerTop + kHeaderRowDip + 2.0f,
            cursorX + cardW - kCardPadXDip,
            cardTop + cardH - kCardPadBottomDip);

        cursorX += cardW + kCardGapDip;
    }

    const UINT newW = std::max(1u, static_cast<UINT>(std::lround(m_canvasWidthDip * scale)));
    const UINT newH = std::max(1u, static_cast<UINT>(std::lround(m_canvasHeightDip * scale)));

    const int anchorCenterX = (anchorIconScreenRect.left + anchorIconScreenRect.right) / 2;
    const int marginPx = static_cast<int>(std::lround(10.0f * scale));
    const int gapPx = static_cast<int>(std::lround(kGapAboveIconDip * scale));

    int posX = anchorCenterX - static_cast<int>(newW) / 2;
    posX = std::clamp(
        posX,
        static_cast<int>(mi.rcMonitor.left) + marginPx,
        std::max(static_cast<int>(mi.rcMonitor.left) + marginPx,
                 static_cast<int>(mi.rcMonitor.right) - static_cast<int>(newW) - marginPx));

    int posY = anchorIconScreenRect.top - gapPx - static_cast<int>(newH);
    posY = std::max(static_cast<int>(mi.rcMonitor.top) + marginPx, posY);

    const bool sizeChanged = (newW != m_widthPx || newH != m_heightPx);
    m_widthPx = newW;
    m_heightPx = newH;

    if (!m_swapChain) {
        std::wstring err;
        if (!InitializePresentation(err)) {
            return;
        }
    } else if (sizeChanged) {
        m_gfx->d2dContext->SetTarget(nullptr);
        m_targetBitmap = nullptr;
        if (SUCCEEDED(m_swapChain->ResizeBuffers(0, m_widthPx, m_heightPx, DXGI_FORMAT_UNKNOWN, 0))) {
            BindSwapChainTarget();
        }
    }

    SetWindowPos(
        m_hwnd,
        HWND_TOPMOST,
        posX,
        posY,
        static_cast<int>(m_widthPx),
        static_cast<int>(m_heightPx),
        SWP_NOACTIVATE);

    SyncCompositionSize();
}

void PreviewPopup::UpdateWindowRegion() {
    if (!m_hwnd || m_widthPx == 0 || m_heightPx == 0) {
        return;
    }
    const float scale = m_dpi / 96.0f;
    const int diam = std::max(6, static_cast<int>(std::lround(m_panelRadiusDip * 2.0f * scale)));
    HRGN rgn = CreateRoundRectRgn(
        0, 0, static_cast<int>(m_widthPx) + 1, static_cast<int>(m_heightPx) + 1, diam, diam);
    if (rgn) {
        if (SetWindowRgn(m_hwnd, rgn, FALSE) == 0) {
            DeleteObject(rgn);
        }
    }
}

void PreviewPopup::Render() {
    if (!m_gfx || !m_gfx->d2dContext || !m_swapChain || !m_targetBitmap) {
        return;
    }

    auto* ctx = m_gfx->d2dContext.get();
    ctx->SetTarget(m_targetBitmap.get());
    ctx->SetDpi(m_dpi, m_dpi);
    ctx->BeginDraw();
    ctx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const auto& theme = GetThemeStyle(m_themeId);
    const D2D1_ROUNDED_RECT panelRounded = D2D1::RoundedRect(
        m_panelRectDip, m_panelRadiusDip, m_panelRadiusDip);

    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    ctx->CreateSolidColorBrush(theme.popupBgColor, brush.put());

    // 1. Background kaca frosted.
    D2D1_COLOR_F panelFill = theme.popupBgColor;
    if (!m_usingHostBackdrop) {
        panelFill.a = std::max(panelFill.a, 0.88f);
    }
    brush->SetColor(panelFill);
    ctx->FillRoundedRectangle(panelRounded, brush.get());

    // 2. Kilau halus atas-bawah.
    winrt::com_ptr<ID2D1GradientStopCollection> sheenStops;
    const D2D1_GRADIENT_STOP sheenData[] = {
        { 0.00f, WithAlpha(theme.topSheenColor, 0.55f) },
        { 0.35f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.02f) },
        { 1.00f, WithAlpha(theme.bottomSheenColor, 0.45f) }
    };
    if (SUCCEEDED(ctx->CreateGradientStopCollection(sheenData, 3, sheenStops.put()))) {
        winrt::com_ptr<ID2D1LinearGradientBrush> sheenBrush;
        if (SUCCEEDED(ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(0.0f, m_panelRectDip.top),
                    D2D1::Point2F(0.0f, m_panelRectDip.bottom)),
                sheenStops.get(),
                sheenBrush.put()))) {
            ctx->FillRoundedRectangle(panelRounded, sheenBrush.get());
        }
    }

    // 3. Border kaca tipis di tepi panel.
    brush->SetColor(theme.borderTopColor);
    ctx->DrawRoundedRectangle(panelRounded, brush.get(), 1.0f);

    // 4. Gambar tiap kartu jendela.
    for (std::size_t i = 0; i < m_cards.size(); ++i) {
        const auto& card = m_cards[i];
        const bool cardHovered = (static_cast<int>(i) == m_hoveredCardIndex);
        const bool closeHovered = (static_cast<int>(i) == m_hoveredCloseIndex);
        const D2D1_ROUNDED_RECT cardRounded = D2D1::RoundedRect(card.cardRectDip, 11.0f, 11.0f);

        brush->SetColor(cardHovered ? theme.popupCardHoverColor : theme.popupCardBgColor);
        ctx->FillRoundedRectangle(cardRounded, brush.get());

        if (card.isForeground) {
            brush->SetColor(theme.popupCardActiveBorderColor);
            ctx->DrawRoundedRectangle(cardRounded, brush.get(), 1.5f);
        } else if (cardHovered) {
            brush->SetColor(theme.borderTopColor);
            ctx->DrawRoundedRectangle(cardRounded, brush.get(), 1.0f);
        } else {
            brush->SetColor(WithAlpha(theme.innerRimColor, 0.85f));
            ctx->DrawRoundedRectangle(cardRounded, brush.get(), 0.75f);
        }

        // Ikon kecil aplikasi.
        if (m_appIcon) {
            ctx->DrawBitmap(
                m_appIcon.get(),
                card.iconRectDip,
                1.0f,
                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }

        // Judul tab/jendela dengan ellipsis.
        brush->SetColor(theme.popupTextColor);
        ctx->DrawText(
            card.title.c_str(),
            static_cast<UINT32>(card.title.size()),
            m_titleFormat.get(),
            card.titleRectDip,
            brush.get());

        // Tombol tutup '×' per jendela.
        if (closeHovered) {
            brush->SetColor(D2D1::ColorF(0.91f, 0.24f, 0.27f, 0.92f));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(card.closeRectDip, 5.0f, 5.0f), brush.get());
            brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
        } else {
            brush->SetColor(cardHovered ? theme.popupTextColor : theme.popupSubtextColor);
        }
        const float cx = (card.closeRectDip.left + card.closeRectDip.right) * 0.5f;
        const float cy = (card.closeRectDip.top + card.closeRectDip.bottom) * 0.5f;
        const float xr = 4.0f;
        ctx->DrawLine(D2D1::Point2F(cx - xr, cy - xr), D2D1::Point2F(cx + xr, cy + xr), brush.get(), 1.3f);
        ctx->DrawLine(D2D1::Point2F(cx + xr, cy - xr), D2D1::Point2F(cx - xr, cy + xr), brush.get(), 1.3f);

        // Area thumbnail membulat.
        const D2D1_ROUNDED_RECT thumbRounded = D2D1::RoundedRect(card.thumbRectDip, 7.0f, 7.0f);
        brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.14f));
        ctx->FillRoundedRectangle(thumbRounded, brush.get());

        const float boxW = card.thumbRectDip.right - card.thumbRectDip.left;
        const float boxH = card.thumbRectDip.bottom - card.thumbRectDip.top;

        if (card.thumbBitmap && card.texW > 0 && card.texH > 0) {
            const float srcL = card.uvLeft * static_cast<float>(card.texW);
            const float srcT = card.uvTop * static_cast<float>(card.texH);
            const float srcR = card.uvRight * static_cast<float>(card.texW);
            const float srcB = card.uvBottom * static_cast<float>(card.texH);
            const float srcW = std::max(1.0f, srcR - srcL);
            const float srcH = std::max(1.0f, srcB - srcT);

            const float fitScale = std::min(boxW / srcW, boxH / srcH);
            const float dstW = srcW * fitScale;
            const float dstH = srcH * fitScale;
            const float dstL = card.thumbRectDip.left + (boxW - dstW) * 0.5f;
            const float dstT = card.thumbRectDip.top + (boxH - dstH) * 0.5f;
            const D2D1_RECT_F dstRect = D2D1::RectF(dstL, dstT, dstL + dstW, dstT + dstH);
            const D2D1_RECT_F srcRect = D2D1::RectF(srcL, srcT, srcR, srcB);

            winrt::com_ptr<ID2D1Factory> factory;
            ctx->GetFactory(factory.put());
            winrt::com_ptr<ID2D1RoundedRectangleGeometry> clipGeom;
            if (factory && SUCCEEDED(factory->CreateRoundedRectangleGeometry(thumbRounded, clipGeom.put()))) {
                ctx->PushLayer(
                    D2D1::LayerParameters(card.thumbRectDip, clipGeom.get()),
                    nullptr);
                ctx->DrawBitmap(
                    card.thumbBitmap.get(),
                    dstRect,
                    card.isMinimized ? 0.84f : 1.0f,
                    D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,
                    srcRect);
                ctx->PopLayer();
            } else {
                ctx->DrawBitmap(
                    card.thumbBitmap.get(),
                    dstRect,
                    card.isMinimized ? 0.84f : 1.0f,
                    D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,
                    srcRect);
            }

            if (card.isMinimized) {
                const D2D1_RECT_F badgeRect = D2D1::RectF(
                    card.thumbRectDip.right - 68.0f,
                    card.thumbRectDip.bottom - 22.0f,
                    card.thumbRectDip.right - 5.0f,
                    card.thumbRectDip.bottom - 5.0f);
                brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.62f));
                ctx->FillRoundedRectangle(D2D1::RoundedRect(badgeRect, 5.0f, 5.0f), brush.get());
                brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f));
                ctx->DrawText(L"Minimized", 9, m_badgeFormat.get(), badgeRect, brush.get());
            }
        } else {
            // Fallback rapi bila jendela minimized dan belum punya snapshot di cache.
            const float iconSize = 40.0f;
            const float iconCx = (card.thumbRectDip.left + card.thumbRectDip.right) * 0.5f;
            const float iconCy = card.thumbRectDip.top + boxH * 0.42f;
            if (m_appIcon) {
                const D2D1_RECT_F bigIcon = D2D1::RectF(
                    iconCx - iconSize * 0.5f,
                    iconCy - iconSize * 0.5f,
                    iconCx + iconSize * 0.5f,
                    iconCy + iconSize * 0.5f);
                ctx->DrawBitmap(
                    m_appIcon.get(),
                    bigIcon,
                    0.82f,
                    D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            }
            const D2D1_RECT_F labelRect = D2D1::RectF(
                card.thumbRectDip.left,
                iconCy + iconSize * 0.5f + 4.0f,
                card.thumbRectDip.right,
                card.thumbRectDip.bottom - 6.0f);
            brush->SetColor(theme.popupSubtextColor);
            const wchar_t* label = card.isMinimized ? L"Minimized" : L"Preview";
            ctx->DrawText(
                label,
                static_cast<UINT32>(wcslen(label)),
                m_headerFormat.get(),
                labelRect,
                brush.get());
        }
    }

    if (m_overflowCount > 0) {
        const D2D1_RECT_F overflowRect = D2D1::RectF(
            m_panelRectDip.right - kOuterPadDip - 32.0f,
            kOuterPadDip,
            m_panelRectDip.right - kOuterPadDip,
            m_panelRectDip.bottom - kOuterPadDip);
        brush->SetColor(theme.popupCardBgColor);
        ctx->FillRoundedRectangle(D2D1::RoundedRect(overflowRect, 10.0f, 10.0f), brush.get());
        brush->SetColor(theme.popupTextColor);
        const std::wstring text = L"+" + std::to_wstring(m_overflowCount);
        ctx->DrawText(
            text.c_str(),
            static_cast<UINT32>(text.size()),
            m_headerFormat.get(),
            overflowRect,
            brush.get());
    }

    const HRESULT endHr = ctx->EndDraw();
    if (SUCCEEDED(endHr)) {
        m_swapChain->Present(1, 0);
        if (!m_usingHostBackdrop && m_gfx->dcompDevice) {
            m_gfx->dcompDevice->Commit();
        }
    }
    ctx->SetTarget(nullptr);
}

void PreviewPopup::UpdateHover(float xDip, float yDip) {
    int newCard = -1;
    int newClose = -1;

    for (std::size_t i = 0; i < m_cards.size(); ++i) {
        if (PtInRectF(m_cards[i].closeRectDip, xDip, yDip)) {
            newCard = static_cast<int>(i);
            newClose = static_cast<int>(i);
            break;
        }
        if (PtInRectF(m_cards[i].cardRectDip, xDip, yDip)) {
            newCard = static_cast<int>(i);
            break;
        }
    }

    if (newCard != m_hoveredCardIndex || newClose != m_hoveredCloseIndex) {
        m_hoveredCardIndex = newCard;
        m_hoveredCloseIndex = newClose;
        if (m_visible) {
            Render();
        }
    }
}

LRESULT CALLBACK PreviewPopup::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PreviewPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<PreviewPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) {
            self->m_hwnd = hwnd;
        }
    } else {
        self = reinterpret_cast<PreviewPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT PreviewPopup::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_MOUSEMOVE: {
        if (!m_trackingMouseLeave) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = m_hwnd;
            TrackMouseEvent(&tme);
            m_trackingMouseLeave = true;
        }
        const bool wasInside = m_mouseInside;
        m_mouseInside = true;
        if (!wasInside && m_onMouseEnter) {
            m_onMouseEnter();
        }

        const float scale = m_dpi / 96.0f;
        const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        UpdateHover(xDip, yDip);
        return 0;
    }

    case WM_MOUSELEAVE: {
        m_trackingMouseLeave = false;
        m_mouseInside = false;
        if (m_hoveredCardIndex != -1 || m_hoveredCloseIndex != -1) {
            m_hoveredCardIndex = -1;
            m_hoveredCloseIndex = -1;
            if (m_visible) {
                Render();
            }
        }
        if (m_onMouseLeave) {
            m_onMouseLeave();
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        const float scale = m_dpi / 96.0f;
        const float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
        const float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
        for (std::size_t i = 0; i < m_cards.size(); ++i) {
            if (PtInRectF(m_cards[i].closeRectDip, xDip, yDip)) {
                HWND target = m_cards[i].hwnd;
                if (m_onCloseWindow) {
                    m_onCloseWindow(target);
                }
                return 0;
            }
            if (PtInRectF(m_cards[i].cardRectDip, xDip, yDip)) {
                HWND target = m_cards[i].hwnd;
                const int itemIdx = m_itemIndex;
                if (m_onSelectWindow) {
                    m_onSelectWindow(target, itemIdx);
                }
                return 0;
            }
        }
        return 0;
    }

    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

} // namespace windock::dock
