#include "dock/status_widget.hpp"
#include "dock/dock_theme.hpp"

#include <d2d1effects.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <inspectable.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <windows.graphics.effects.interop.h>
#include <windows.ui.composition.interop.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace windock::dock {
namespace {

constexpr wchar_t kStatusClassName[] = L"WinDockStatusWidgetWindow";
constexpr wchar_t kStatusTitle[] = L"WinDock Status";

constexpr UINT_PTR kClockTimerId = 1;

constexpr float kOuterMarginDip = 6.0f;
constexpr float kPadXDip = 12.0f;
constexpr float kBatteryIconWDip = 21.0f;
constexpr float kBatteryIconHDip = 11.5f;
constexpr float kBatteryTextGapDip = 6.0f;
constexpr float kSectionGapDip = 10.0f;
constexpr float kRightMarginDip = 12.0f;

// GUID standar dari Windows SDK winnt.h agar tidak bergantung pada uuid.lib / INITGUID.
constexpr GUID kGuidBatteryPercentageRemaining = {
    0xA7AD8041, 0xB45A, 0x4CAE, { 0x87, 0xA3, 0xEE, 0xCB, 0xB4, 0x68, 0xA9, 0xE1 }
};
constexpr GUID kGuidAcdcPowerSource = {
    0x5D3E9A59, 0xE9D5, 0x4B00, { 0xA6, 0xBD, 0xFF, 0x34, 0xFF, 0x51, 0x65, 0x48 }
};
constexpr GUID kGuidPowerSavingStatus = {
    0xE00958C0, 0xC213, 0x4ACE, { 0xAC, 0x77, 0xFE, 0xCC, 0xED, 0x2E, 0xEE, 0xA5 }
};

class StatusBlurEffect : public winrt::implements<
    StatusBlurEffect,
    winrt::Windows::Graphics::Effects::IGraphicsEffect,
    winrt::Windows::Graphics::Effects::IGraphicsEffectSource,
    ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop> {
public:
    explicit StatusBlurEffect(float blurAmount) : m_blurAmount(blurAmount) {}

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
    winrt::hstring m_name{ L"WinDockStatusBlur" };
    float m_blurAmount = 20.0f;
    winrt::Windows::Graphics::Effects::IGraphicsEffectSource m_source{ nullptr };
};

float MeasureTextWidthDip(
    IDWriteFactory* factory,
    IDWriteTextFormat* format,
    const std::wstring& text,
    float maxHeightDip) {
    if (!factory || !format || text.empty()) {
        return 0.0f;
    }
    winrt::com_ptr<IDWriteTextLayout> layout;
    if (FAILED(factory->CreateTextLayout(
            text.c_str(),
            static_cast<UINT32>(text.size()),
            format,
            320.0f,
            maxHeightDip,
            layout.put()))) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

} // namespace

struct StatusWidget::CompositionState {
    // Compositor dipinjam dari DockWindow — JANGAN memanggil compositor.Close() di sini.
    winrt::Windows::UI::Composition::Compositor compositor{ nullptr };
    winrt::Windows::UI::Composition::Desktop::DesktopWindowTarget desktopTarget{ nullptr };
    winrt::Windows::UI::Composition::ContainerVisual rootVisual{ nullptr };
    winrt::Windows::UI::Composition::SpriteVisual backdropVisual{ nullptr };
    winrt::Windows::UI::Composition::CompositionEffectBrush backdropBrush{ nullptr };
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry clipGeom{ nullptr };
    winrt::Windows::UI::Composition::SpriteVisual contentVisual{ nullptr };
};

StatusWidget::StatusWidget() = default;

StatusWidget::~StatusWidget() {
    Shutdown();
}

bool StatusWidget::CreateTextResources() {
    if (!m_dwriteFactory) {
        return false;
    }

    HRESULT hr = m_dwriteFactory->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        12.5f,
        L"en-us",
        m_timeFormat.put());
    if (FAILED(hr)) {
        return false;
    }
    m_timeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    m_timeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    m_timeFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    hr = m_dwriteFactory->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        10.0f,
        L"en-us",
        m_dateFormat.put());
    if (FAILED(hr)) {
        return false;
    }
    m_dateFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    m_dateFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    m_dateFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    hr = m_dwriteFactory->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        11.5f,
        L"en-us",
        m_batteryFormat.put());
    if (FAILED(hr)) {
        return false;
    }
    m_batteryFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    m_batteryFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    m_batteryFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    return true;
}

bool StatusWidget::BindSwapChainTarget() {
    if (!m_gfx || !m_gfx->d2dContext || !m_swapChain) {
        return false;
    }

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

bool StatusWidget::InitializePresentation(void* sharedCompositorAbi, std::wstring& outError) {
    winrt::com_ptr<IDXGIAdapter> adapter;
    HRESULT hr = m_gfx->dxgiDevice->GetAdapter(adapter.put());
    if (FAILED(hr)) {
        outError = L"GetAdapter untuk StatusWidget gagal.";
        return false;
    }

    winrt::com_ptr<IDXGIFactory2> dxgiFactory;
    hr = adapter->GetParent(__uuidof(IDXGIFactory2), dxgiFactory.put_void());
    if (FAILED(hr)) {
        outError = L"GetParent(IDXGIFactory2) untuk StatusWidget gagal.";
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
        outError = L"CreateSwapChainForComposition untuk StatusWidget gagal.";
        return false;
    }

    m_usingHostBackdrop = false;
    m_canAnimateBlur = false;
    if (sharedCompositorAbi) {
        try {
            namespace wuc = winrt::Windows::UI::Composition;
            auto comp = std::make_unique<CompositionState>();

            // Pinjam Compositor milik DockWindow agar 0 overhead Compositor tambahan.
            winrt::copy_from_abi(comp->compositor, sharedCompositorAbi);
            auto desktopInterop = comp->compositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
            winrt::check_hresult(desktopInterop->CreateDesktopWindowTarget(
                m_hwnd,
                TRUE,
                reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(
                    winrt::put_abi(comp->desktopTarget))));

            comp->rootVisual = comp->compositor.CreateContainerVisual();
            comp->desktopTarget.Root(comp->rootVisual);

            const auto& theme = GetThemeStyle(m_themeId);
            const float initBlur = theme.useBackdropBlur ? theme.blurRadius : 20.0f;

            auto blurEffect = winrt::make_self<StatusBlurEffect>(initBlur);
            blurEffect->SetSource(wuc::CompositionEffectSourceParameter(L"source"));

            wuc::CompositionEffectFactory effectFactory{ nullptr };
            bool dynamicBlur = false;
            try {
                auto animProps = winrt::single_threaded_vector<winrt::hstring>({ L"WinDockStatusBlur.BlurAmount" });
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
    }

    if (!m_usingHostBackdrop) {
        if (FAILED(hr = m_gfx->dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, m_fallbackTarget.put())) ||
            FAILED(hr = m_gfx->dcompDevice->CreateVisual(m_fallbackVisual.put())) ||
            FAILED(hr = m_fallbackVisual->SetContent(m_swapChain.get())) ||
            FAILED(hr = m_fallbackTarget->SetRoot(m_fallbackVisual.get()))) {
            outError = L"Inisialisasi DirectComposition fallback untuk StatusWidget gagal.";
            return false;
        }
        m_gfx->dcompDevice->Commit();
    }

    return BindSwapChainTarget();
}

bool StatusWidget::Initialize(
    HINSTANCE hInstance,
    windock::core::GraphicsContext& gfx,
    IDWriteFactory* dwriteFactory,
    void* sharedCompositorAbi,
    const std::wstring& themeId,
    std::wstring& outError) {
    Shutdown();

    m_hInstance = hInstance;
    m_gfx = &gfx;
    m_dwriteFactory = dwriteFactory;
    m_themeId = themeId;

    if (!CreateTextResources()) {
        outError = L"Gagal membuat resource DirectWrite untuk StatusWidget.";
        return false;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kStatusClassName;
    if (!RegisterClassExW(&wc)) {
        outError = L"Gagal mendaftarkan window class StatusWidget.";
        return false;
    }
    m_classRegistered = true;

    m_dpi = static_cast<float>(GetDpiForSystem());
    m_widthPx = 180;
    m_heightPx = 58;

    // Indikator pasif click-through: tidak mencuri fokus, tidak memblokir klik maupun sensor Auto-Hide.
    constexpr DWORD kExStyle =
        WS_EX_NOREDIRECTIONBITMAP |
        WS_EX_TOPMOST |
        WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE |
        WS_EX_TRANSPARENT;

    m_hwnd = CreateWindowExW(
        kExStyle,
        kStatusClassName,
        kStatusTitle,
        WS_POPUP,
        0, 0,
        static_cast<int>(m_widthPx),
        static_cast<int>(m_heightPx),
        nullptr,
        nullptr,
        hInstance,
        this);
    if (!m_hwnd) {
        outError = L"Gagal membuat jendela StatusWidget.";
        return false;
    }

    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    const BOOL useHostBackdrop = TRUE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &useHostBackdrop, sizeof(useHostBackdrop));

    if (!InitializePresentation(sharedCompositorAbi, outError)) {
        Shutdown();
        return false;
    }

    RegisterPowerNotifications();
    ReadClockAndDate();
    ReadBatteryStatus();
    UpdateLayoutAndPosition();
    Render();
    ScheduleNextMinuteTimer();

    return true;
}

void StatusWidget::Shutdown() {
    if (m_hwnd) {
        KillTimer(m_hwnd, kClockTimerId);
    }
    UnregisterPowerNotifications();

    m_visible = false;
    if (m_hwnd) {
        ShowWindow(m_hwnd, SW_HIDE);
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
        } catch (const winrt::hresult_error&) {
        }
        m_comp->desktopTarget = nullptr;
        // Compositor dimiliki DockWindow: cukup lepas referensi, JANGAN panggil .Close().
        m_comp->compositor = nullptr;
        m_comp.reset();
    }

    m_swapChain = nullptr;
    m_batteryFormat = nullptr;
    m_dateFormat = nullptr;
    m_timeFormat = nullptr;

    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_classRegistered && m_hInstance) {
        UnregisterClassW(kStatusClassName, m_hInstance);
        m_classRegistered = false;
    }

    m_usingHostBackdrop = false;
    m_canAnimateBlur = false;
    m_dwriteFactory = nullptr;
    m_gfx = nullptr;
}

void StatusWidget::RegisterPowerNotifications() {
    if (!m_hwnd) {
        return;
    }
    m_powerNotifyPercent = RegisterPowerSettingNotification(
        m_hwnd, &kGuidBatteryPercentageRemaining, DEVICE_NOTIFY_WINDOW_HANDLE);
    m_powerNotifyAcDc = RegisterPowerSettingNotification(
        m_hwnd, &kGuidAcdcPowerSource, DEVICE_NOTIFY_WINDOW_HANDLE);
    m_powerNotifySaver = RegisterPowerSettingNotification(
        m_hwnd, &kGuidPowerSavingStatus, DEVICE_NOTIFY_WINDOW_HANDLE);
}

void StatusWidget::UnregisterPowerNotifications() {
    if (m_powerNotifyPercent) {
        UnregisterPowerSettingNotification(m_powerNotifyPercent);
        m_powerNotifyPercent = nullptr;
    }
    if (m_powerNotifyAcDc) {
        UnregisterPowerSettingNotification(m_powerNotifyAcDc);
        m_powerNotifyAcDc = nullptr;
    }
    if (m_powerNotifySaver) {
        UnregisterPowerSettingNotification(m_powerNotifySaver);
        m_powerNotifySaver = nullptr;
    }
}

void StatusWidget::ApplyThemeToBackdrop() {
    if (!m_comp || !m_usingHostBackdrop || !m_comp->backdropVisual) {
        return;
    }
    const auto& theme = GetThemeStyle(m_themeId);
    m_comp->backdropVisual.IsVisible(theme.useBackdropBlur);
    if (m_canAnimateBlur && m_comp->backdropBrush && theme.useBackdropBlur) {
        try {
            m_comp->backdropBrush.Properties().InsertScalar(
                L"WinDockStatusBlur.BlurAmount", theme.blurRadius);
        } catch (const winrt::hresult_error&) {
        }
    }
}

void StatusWidget::ApplyTheme(const std::wstring& themeId) {
    m_themeId = themeId;
    ApplyThemeToBackdrop();
    if (m_visible) {
        Render();
    }
}

void StatusWidget::SetVisible(bool visible) {
    if (!m_hwnd) {
        m_visible = false;
        return;
    }
    if (visible) {
        const bool clockChanged = ReadClockAndDate();
        const bool batChanged = ReadBatteryStatus();
        if (clockChanged || batChanged || !m_visible) {
            UpdateLayoutAndPosition();
            Render();
        }
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ScheduleNextMinuteTimer();
        m_visible = true;
    } else if (m_visible) {
        KillTimer(m_hwnd, kClockTimerId);
        ShowWindow(m_hwnd, SW_HIDE);
        m_visible = false;
    }
}

void StatusWidget::SyncGeometry(
    float dockPillHeightDip,
    float dockBottomGapDip,
    float dockPillRadiusDip,
    bool taskbarHidden) {
    m_dockPillHeightDip = dockPillHeightDip;
    m_dockBottomGapDip = dockBottomGapDip;
    m_dockPillRadiusDip = dockPillRadiusDip;
    m_taskbarHidden = taskbarHidden;
    if (!m_hwnd) {
        return;
    }
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    UpdateLayoutAndPosition();
    if (m_visible) {
        Render();
    }
}

void StatusWidget::RefreshNow() {
    if (!m_hwnd) {
        return;
    }
    ReadClockAndDate();
    ReadBatteryStatus();
    UpdateLayoutAndPosition();
    if (m_visible) {
        Render();
    }
    ScheduleNextMinuteTimer();
}

bool StatusWidget::ReadClockAndDate() {
    SYSTEMTIME st{};
    GetLocalTime(&st);

    wchar_t timeBuf[64]{};
    if (GetTimeFormatEx(
            LOCALE_NAME_USER_DEFAULT,
            TIME_NOSECONDS,
            &st,
            nullptr,
            timeBuf,
            static_cast<int>(std::size(timeBuf))) == 0) {
        swprintf_s(timeBuf, L"%02u:%02u", st.wHour, st.wMinute);
    }

    wchar_t dateBuf[64]{};
    if (GetDateFormatEx(
            LOCALE_NAME_USER_DEFAULT,
            DATE_SHORTDATE,
            &st,
            nullptr,
            dateBuf,
            static_cast<int>(std::size(dateBuf)),
            nullptr) == 0) {
        swprintf_s(dateBuf, L"%02u/%02u/%04u", st.wDay, st.wMonth, st.wYear);
    }

    const bool changed = (m_timeText != timeBuf) || (m_dateText != dateBuf);
    m_timeText = timeBuf;
    m_dateText = dateBuf;
    return changed;
}

bool StatusWidget::ReadBatteryStatus() {
    SYSTEM_POWER_STATUS sps{};
    if (!GetSystemPowerStatus(&sps)) {
        return false;
    }

    const bool hasBat = (sps.BatteryFlag != 255 &&
                         (sps.BatteryFlag & 128) == 0 &&
                         sps.BatteryLifePercent <= 100);
    const int pct = hasBat ? static_cast<int>(sps.BatteryLifePercent) : 100;
    const bool charging = (sps.ACLineStatus == 1);
    const bool saver = (sps.SystemStatusFlag == 1);
    const std::wstring text = hasBat ? (std::to_wstring(pct) + L"%") : L"";

    const bool changed =
        (m_hasBattery != hasBat) ||
        (m_batteryPercent != pct) ||
        (m_isCharging != charging) ||
        (m_isPowerSaver != saver) ||
        (m_batteryText != text);

    m_hasBattery = hasBat;
    m_batteryPercent = pct;
    m_isCharging = charging;
    m_isPowerSaver = saver;
    m_batteryText = text;
    return changed;
}

void StatusWidget::ScheduleNextMinuteTimer() {
    if (!m_hwnd) {
        return;
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const int msToNext = (60 - static_cast<int>(st.wSecond)) * 1000 -
                         static_cast<int>(st.wMilliseconds) + 60;
    const UINT delayMs = static_cast<UINT>(std::clamp(msToNext, 250, 61000));
    SetTimer(m_hwnd, kClockTimerId, delayMs, nullptr);
}

void StatusWidget::UpdateLayoutAndPosition() {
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
    const float statusPillH = std::clamp(m_dockPillHeightDip, 38.0f, 52.0f);
    m_pillRadiusDip = std::min(m_dockPillRadiusDip, statusPillH * 0.42f);

    const float timeW = std::ceil(MeasureTextWidthDip(m_dwriteFactory, m_timeFormat.get(), m_timeText, 20.0f));
    const float dateW = std::ceil(MeasureTextWidthDip(m_dwriteFactory, m_dateFormat.get(), m_dateText, 16.0f));
    const float clockColW = std::max(44.0f, std::max(timeW, dateW) + 2.0f);

    float pillW = kPadXDip * 2.0f + clockColW;
    float batColW = 0.0f;
    m_showDivider = m_hasBattery;
    if (m_hasBattery) {
        const float pctW = std::ceil(MeasureTextWidthDip(m_dwriteFactory, m_batteryFormat.get(), m_batteryText, 18.0f));
        batColW = kBatteryIconWDip + 2.0f + kBatteryTextGapDip + std::max(28.0f, pctW + 1.0f);
        pillW += batColW + kSectionGapDip + 1.0f + kSectionGapDip;
    }

    m_canvasWidthDip = pillW + kOuterMarginDip * 2.0f;
    m_canvasHeightDip = statusPillH + kOuterMarginDip * 2.0f;
    m_pillRectDip = D2D1::RectF(
        kOuterMarginDip,
        kOuterMarginDip,
        kOuterMarginDip + pillW,
        kOuterMarginDip + statusPillH);

    float cursorX = m_pillRectDip.left + kPadXDip;
    if (m_hasBattery) {
        m_batterySectionRectDip = D2D1::RectF(
            cursorX,
            m_pillRectDip.top,
            cursorX + batColW,
            m_pillRectDip.bottom);
        cursorX += batColW + kSectionGapDip;
        m_dividerXDip = cursorX + 0.5f;
        cursorX += 1.0f + kSectionGapDip;
    } else {
        m_batterySectionRectDip = {};
        m_dividerXDip = 0.0f;
    }

    const float textCenterY = (m_pillRectDip.top + m_pillRectDip.bottom) * 0.5f;
    m_clockRectDip = D2D1::RectF(
        cursorX,
        textCenterY - 15.5f,
        m_pillRectDip.right - kPadXDip,
        textCenterY + 1.0f);
    m_dateRectDip = D2D1::RectF(
        cursorX,
        textCenterY - 0.5f,
        m_pillRectDip.right - kPadXDip,
        textCenterY + 15.5f);

    const UINT newW = std::max(1u, static_cast<UINT>(std::lround(m_canvasWidthDip * scale)));
    const UINT newH = std::max(1u, static_cast<UINT>(std::lround(m_canvasHeightDip * scale)));

    const int anchorBottom = m_taskbarHidden ? mi.rcMonitor.bottom : mi.rcWork.bottom;
    const int dockPillCenterScreenY =
        anchorBottom - static_cast<int>(std::lround((m_dockBottomGapDip + m_dockPillHeightDip * 0.5f) * scale));
    const int statusPillHPx = static_cast<int>(std::lround(statusPillH * scale));
    const int marginPx = static_cast<int>(std::lround(kOuterMarginDip * scale));

    int pillTopScreenY = dockPillCenterScreenY - statusPillHPx / 2;
    const int maxPillBottom = anchorBottom - static_cast<int>(std::lround(2.0f * scale));
    if (pillTopScreenY + statusPillHPx > maxPillBottom) {
        pillTopScreenY = maxPillBottom - statusPillHPx;
    }

    const int pillRightScreenX = mi.rcMonitor.right - static_cast<int>(std::lround(kRightMarginDip * scale));
    const int pillWidthPx = static_cast<int>(std::lround(pillW * scale));
    const int posX = (pillRightScreenX - pillWidthPx) - marginPx;
    const int posY = pillTopScreenY - marginPx;

    SetWindowPos(
        m_hwnd,
        HWND_TOPMOST,
        posX,
        posY,
        static_cast<int>(newW),
        static_cast<int>(newH),
        SWP_NOACTIVATE);

    const bool sizeChanged = (newW != m_widthPx || newH != m_heightPx);
    m_widthPx = newW;
    m_heightPx = newH;

    if (sizeChanged && m_swapChain) {
        if (m_gfx && m_gfx->d2dContext) {
            m_gfx->d2dContext->SetTarget(nullptr);
        }
        m_targetBitmap = nullptr;
        if (SUCCEEDED(m_swapChain->ResizeBuffers(0, m_widthPx, m_heightPx, DXGI_FORMAT_UNKNOWN, 0))) {
            BindSwapChainTarget();
        }
    }

    SyncCompositionClip();
    UpdateWindowRegion();
}

void StatusWidget::SyncCompositionClip() {
    if (!m_comp || !m_usingHostBackdrop) {
        return;
    }
    const float scale = m_dpi / 96.0f;
    const winrt::Windows::Foundation::Numerics::float2 winSizePx{
        static_cast<float>(m_widthPx),
        static_cast<float>(m_heightPx)
    };
    m_comp->rootVisual.Size(winSizePx);
    m_comp->backdropVisual.Size(winSizePx);
    m_comp->contentVisual.Size(winSizePx);

    const float clipLeft = m_pillRectDip.left * scale;
    const float clipTop = m_pillRectDip.top * scale;
    const float clipW = (m_pillRectDip.right - m_pillRectDip.left) * scale;
    const float clipH = (m_pillRectDip.bottom - m_pillRectDip.top) * scale;
    const float clipRadius = m_pillRadiusDip * scale;

    m_comp->clipGeom.Offset({ clipLeft, clipTop });
    m_comp->clipGeom.Size({ clipW, clipH });
    m_comp->clipGeom.CornerRadius({ clipRadius, clipRadius });
}

void StatusWidget::UpdateWindowRegion() {
    if (!m_hwnd || m_widthPx == 0 || m_heightPx == 0) {
        return;
    }
    const float scale = m_dpi / 96.0f;
    const int l = std::max(0, static_cast<int>(std::floor(m_pillRectDip.left * scale)) - 2);
    const int t = std::max(0, static_cast<int>(std::floor(m_pillRectDip.top * scale)) - 2);
    const int r = std::min(static_cast<int>(m_widthPx), static_cast<int>(std::ceil(m_pillRectDip.right * scale)) + 3);
    const int b = std::min(static_cast<int>(m_heightPx), static_cast<int>(std::ceil(m_pillRectDip.bottom * scale)) + 4);
    const int diam = std::max(4, static_cast<int>(std::lround(m_pillRadiusDip * 2.0f * scale)));
    HRGN rgn = CreateRoundRectRgn(l, t, r, b, diam, diam);
    if (rgn) {
        if (SetWindowRgn(m_hwnd, rgn, FALSE) == 0) {
            DeleteObject(rgn);
        }
    }
}

void StatusWidget::Render() {
    if (!m_gfx || !m_gfx->d2dContext || !m_swapChain || !m_targetBitmap) {
        return;
    }

    auto* ctx = m_gfx->d2dContext.get();
    ctx->SetTarget(m_targetBitmap.get());
    ctx->SetDpi(m_dpi, m_dpi);
    ctx->BeginDraw();
    ctx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const auto& theme = GetThemeStyle(m_themeId);
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, theme.shadowAlpha * 0.45f), brush.put());

    // 1. Bayangan lembut 2 lapis.
    const D2D1_ROUNDED_RECT outerShadow = D2D1::RoundedRect(
        D2D1::RectF(
            m_pillRectDip.left + 0.5f,
            m_pillRectDip.top + 2.5f,
            m_pillRectDip.right - 0.5f,
            m_pillRectDip.bottom + 2.5f),
        m_pillRadiusDip,
        m_pillRadiusDip);
    ctx->FillRoundedRectangle(outerShadow, brush.get());

    brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, theme.shadowAlpha * 0.55f));
    const D2D1_ROUNDED_RECT nearShadow = D2D1::RoundedRect(
        D2D1::RectF(
            m_pillRectDip.left + 0.5f,
            m_pillRectDip.top + 1.2f,
            m_pillRectDip.right - 0.5f,
            m_pillRectDip.bottom + 1.2f),
        m_pillRadiusDip,
        m_pillRadiusDip);
    ctx->FillRoundedRectangle(nearShadow, brush.get());

    // 2. Base tint kaca translucent sesuai tema.
    const D2D1_ROUNDED_RECT pillRounded = D2D1::RoundedRect(m_pillRectDip, m_pillRadiusDip, m_pillRadiusDip);
    const float tintAlpha = m_usingHostBackdrop ? theme.tintAlphaBlur : theme.tintAlphaFallback;
    brush->SetColor(D2D1::ColorF(theme.tintColor.r, theme.tintColor.g, theme.tintColor.b, tintAlpha));
    ctx->FillRoundedRectangle(pillRounded, brush.get());

    // 3. Gradasi kilau atas/bawah.
    winrt::com_ptr<ID2D1GradientStopCollection> sheenStops;
    const D2D1_GRADIENT_STOP sheenData[] = {
        { 0.00f, theme.topSheenColor },
        { 0.28f, theme.midSheenColor },
        { 0.56f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) },
        { 0.85f, WithAlpha(theme.bottomSheenColor, 0.35f) },
        { 1.00f, theme.bottomSheenColor }
    };
    if (SUCCEEDED(ctx->CreateGradientStopCollection(sheenData, 5, sheenStops.put()))) {
        winrt::com_ptr<ID2D1LinearGradientBrush> sheenBrush;
        if (SUCCEEDED(ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(0.0f, m_pillRectDip.top),
                    D2D1::Point2F(0.0f, m_pillRectDip.bottom)),
                sheenStops.get(),
                sheenBrush.put()))) {
            ctx->FillRoundedRectangle(pillRounded, sheenBrush.get());
        }
    }

    // 4. Rim border kaca 3-stop & inner rim.
    winrt::com_ptr<ID2D1GradientStopCollection> borderStops;
    const D2D1_GRADIENT_STOP borderData[] = {
        { 0.00f, theme.borderTopColor },
        { 0.50f, theme.borderMidColor },
        { 1.00f, theme.borderBottomColor }
    };
    if (SUCCEEDED(ctx->CreateGradientStopCollection(borderData, 3, borderStops.put()))) {
        winrt::com_ptr<ID2D1LinearGradientBrush> borderBrush;
        if (SUCCEEDED(ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(0.0f, m_pillRectDip.top),
                    D2D1::Point2F(0.0f, m_pillRectDip.bottom)),
                borderStops.get(),
                borderBrush.put()))) {
            ctx->DrawRoundedRectangle(pillRounded, borderBrush.get(), 1.0f);
        }
    }

    brush->SetColor(theme.innerRimColor);
    const D2D1_ROUNDED_RECT innerRim = D2D1::RoundedRect(
        D2D1::RectF(
            m_pillRectDip.left + 1.0f,
            m_pillRectDip.top + 1.0f,
            m_pillRectDip.right - 1.0f,
            m_pillRectDip.bottom - 1.0f),
        std::max(1.0f, m_pillRadiusDip - 1.0f),
        std::max(1.0f, m_pillRadiusDip - 1.0f));
    ctx->DrawRoundedRectangle(innerRim, brush.get(), 0.75f);

    // 5. Ikon baterai vektor + persentase + separator (hanya pada laptop / perangkat berbaterai).
    const bool drawTextShadow = (theme.statusTextShadowColor.a > 0.01f);
    if (m_hasBattery) {
        const float cy = (m_pillRectDip.top + m_pillRectDip.bottom) * 0.5f;
        const float bodyLeft = m_batterySectionRectDip.left;
        const float bodyTop = cy - kBatteryIconHDip * 0.5f;
        const D2D1_RECT_F bodyRect = D2D1::RectF(
            bodyLeft, bodyTop, bodyLeft + kBatteryIconWDip, bodyTop + kBatteryIconHDip);
        const D2D1_ROUNDED_RECT bodyRounded = D2D1::RoundedRect(bodyRect, 2.6f, 2.6f);

        // Kutub positif baterai di kanan.
        const D2D1_ROUNDED_RECT nubRect = D2D1::RoundedRect(
            D2D1::RectF(
                bodyRect.right + 0.8f,
                cy - 2.3f,
                bodyRect.right + 2.4f,
                cy + 2.3f),
            0.8f,
            0.8f);

        if (drawTextShadow) {
            const D2D1_ROUNDED_RECT shadowBody = D2D1::RoundedRect(
                D2D1::RectF(bodyRect.left, bodyRect.top + 0.8f, bodyRect.right, bodyRect.bottom + 0.8f),
                2.6f,
                2.6f);
            const D2D1_ROUNDED_RECT shadowNub = D2D1::RoundedRect(
                D2D1::RectF(
                    nubRect.rect.left,
                    nubRect.rect.top + 0.8f,
                    nubRect.rect.right,
                    nubRect.rect.bottom + 0.8f),
                0.8f,
                0.8f);
            brush->SetColor(WithAlpha(theme.statusTextShadowColor, 0.72f));
            ctx->DrawRoundedRectangle(shadowBody, brush.get(), 1.15f);
            ctx->FillRoundedRectangle(shadowNub, brush.get());
        }

        const D2D1_COLOR_F textColor = theme.statusTextColor;
        brush->SetColor(WithAlpha(textColor, 0.82f));
        ctx->DrawRoundedRectangle(bodyRounded, brush.get(), 1.15f);
        ctx->FillRoundedRectangle(nubRect, brush.get());

        // Warna isi baterai sesuai kondisi.
        D2D1_COLOR_F fillColor = WithAlpha(textColor, 0.92f);
        if (m_isCharging) {
            fillColor = D2D1::ColorF(0.20f, 0.83f, 0.60f, 0.96f);
        } else if (m_isPowerSaver) {
            fillColor = D2D1::ColorF(0.96f, 0.62f, 0.04f, 0.96f);
        } else if (m_batteryPercent <= 20) {
            fillColor = D2D1::ColorF(0.97f, 0.44f, 0.44f, 0.96f);
        }

        const float frac = std::clamp(static_cast<float>(m_batteryPercent) / 100.0f, 0.04f, 1.0f);
        const float maxFillW = (bodyRect.right - bodyRect.left) - 4.0f;
        const float fillW = std::max(2.0f, maxFillW * frac);
        const D2D1_ROUNDED_RECT fillRounded = D2D1::RoundedRect(
            D2D1::RectF(
                bodyRect.left + 2.0f,
                bodyRect.top + 2.0f,
                bodyRect.left + 2.0f + fillW,
                bodyRect.bottom - 2.0f),
            1.4f,
            1.4f);
        brush->SetColor(fillColor);
        ctx->FillRoundedRectangle(fillRounded, brush.get());

        // Ikon petir tipis saat mengisi daya.
        if (m_isCharging && m_gfx->d2dFactory) {
            winrt::com_ptr<ID2D1PathGeometry> bolt;
            if (SUCCEEDED(m_gfx->d2dFactory->CreatePathGeometry(bolt.put()))) {
                winrt::com_ptr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(bolt->Open(sink.put()))) {
                    const float bx = (bodyRect.left + bodyRect.right) * 0.5f;
                    const float by = cy;
                    sink->BeginFigure(D2D1::Point2F(bx + 0.9f, by - 4.2f), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(D2D1::Point2F(bx - 2.2f, by + 0.3f));
                    sink->AddLine(D2D1::Point2F(bx + 0.1f, by + 0.3f));
                    sink->AddLine(D2D1::Point2F(bx - 0.9f, by + 4.2f));
                    sink->AddLine(D2D1::Point2F(bx + 2.2f, by - 0.3f));
                    sink->AddLine(D2D1::Point2F(bx - 0.1f, by - 0.3f));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();

                    brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f));
                    ctx->FillGeometry(bolt.get(), brush.get());
                    brush->SetColor(D2D1::ColorF(0.05f, 0.18f, 0.12f, 0.55f));
                    ctx->DrawGeometry(bolt.get(), brush.get(), 0.45f);
                }
            }
        }

        const D2D1_RECT_F pctRect = D2D1::RectF(
            bodyRect.right + 2.0f + kBatteryTextGapDip,
            m_pillRectDip.top,
            m_batterySectionRectDip.right,
            m_pillRectDip.bottom);
        if (drawTextShadow) {
            const D2D1_RECT_F pctShadowRect = D2D1::RectF(
                pctRect.left, pctRect.top + 0.8f, pctRect.right, pctRect.bottom + 0.8f);
            brush->SetColor(theme.statusTextShadowColor);
            ctx->DrawText(
                m_batteryText.c_str(),
                static_cast<UINT32>(m_batteryText.size()),
                m_batteryFormat.get(),
                pctShadowRect,
                brush.get());
        }
        brush->SetColor(theme.statusTextColor);
        ctx->DrawText(
            m_batteryText.c_str(),
            static_cast<UINT32>(m_batteryText.size()),
            m_batteryFormat.get(),
            pctRect,
            brush.get());

        if (m_showDivider) {
            brush->SetColor(theme.statusDividerColor);
            ctx->DrawLine(
                D2D1::Point2F(m_dividerXDip, m_pillRectDip.top + 10.0f),
                D2D1::Point2F(m_dividerXDip, m_pillRectDip.bottom - 10.0f),
                brush.get(),
                1.0f);
        }
    }

    // 6. Jam (baris atas) & Tanggal (baris bawah).
    if (drawTextShadow) {
        const D2D1_RECT_F clockShadowRect = D2D1::RectF(
            m_clockRectDip.left, m_clockRectDip.top + 0.8f, m_clockRectDip.right, m_clockRectDip.bottom + 0.8f);
        const D2D1_RECT_F dateShadowRect = D2D1::RectF(
            m_dateRectDip.left, m_dateRectDip.top + 0.8f, m_dateRectDip.right, m_dateRectDip.bottom + 0.8f);
        brush->SetColor(theme.statusTextShadowColor);
        ctx->DrawText(
            m_timeText.c_str(),
            static_cast<UINT32>(m_timeText.size()),
            m_timeFormat.get(),
            clockShadowRect,
            brush.get());
        ctx->DrawText(
            m_dateText.c_str(),
            static_cast<UINT32>(m_dateText.size()),
            m_dateFormat.get(),
            dateShadowRect,
            brush.get());
    }

    brush->SetColor(theme.statusTextColor);
    ctx->DrawText(
        m_timeText.c_str(),
        static_cast<UINT32>(m_timeText.size()),
        m_timeFormat.get(),
        m_clockRectDip,
        brush.get());

    brush->SetColor(theme.statusSubtextColor);
    ctx->DrawText(
        m_dateText.c_str(),
        static_cast<UINT32>(m_dateText.size()),
        m_dateFormat.get(),
        m_dateRectDip,
        brush.get());

    const HRESULT endHr = ctx->EndDraw();
    if (SUCCEEDED(endHr)) {
        m_swapChain->Present(0, 0);
        if (!m_usingHostBackdrop && m_gfx->dcompDevice) {
            m_gfx->dcompDevice->Commit();
        }
    }
    ctx->SetTarget(nullptr);
}

LRESULT CALLBACK StatusWidget::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    StatusWidget* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<StatusWidget*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) {
            self->m_hwnd = hwnd;
        }
    } else {
        self = reinterpret_cast<StatusWidget*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT StatusWidget::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_NCHITTEST:
        return HTTRANSPARENT;

    case WM_TIMER:
        if (wParam == kClockTimerId) {
            const bool clockChanged = ReadClockAndDate();
            const bool batChanged = ReadBatteryStatus();
            if (clockChanged || batChanged) {
                UpdateLayoutAndPosition();
                if (m_visible) {
                    Render();
                }
            }
            ScheduleNextMinuteTimer();
        }
        return 0;

    case WM_TIMECHANGE:
        RefreshNow();
        return 0;

    case WM_POWERBROADCAST:
        if (wParam == PBT_POWERSETTINGCHANGE ||
            wParam == PBT_APMPOWERSTATUSCHANGE ||
            wParam == PBT_APMRESUMEAUTOMATIC) {
            const bool batChanged = ReadBatteryStatus();
            const bool clockChanged = (wParam == PBT_APMRESUMEAUTOMATIC) ? ReadClockAndDate() : false;
            if (batChanged || clockChanged) {
                UpdateLayoutAndPosition();
                if (m_visible) {
                    Render();
                }
            }
            if (wParam == PBT_APMRESUMEAUTOMATIC) {
                ScheduleNextMinuteTimer();
            }
        }
        return TRUE;

    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

} // namespace windock::dock
