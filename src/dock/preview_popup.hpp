#pragma once

#include "capture/window_capture.hpp"
#include "core/diagnostics.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

struct IDWriteFactory;
struct IDWriteTextFormat;
struct IDWriteInlineObject;

namespace windock::dock {

struct PreviewWindowCardInput {
    HWND hwnd = nullptr;
    std::wstring title;
    bool isMinimized = false;
    bool isForeground = false;
    bool isElevated = false;
    capture::CapturedFrame snapshot;
};

class PreviewPopup {
public:
    PreviewPopup();
    ~PreviewPopup();

    PreviewPopup(const PreviewPopup&) = delete;
    PreviewPopup& operator=(const PreviewPopup&) = delete;

    bool Initialize(
        HINSTANCE hInstance,
        windock::core::GraphicsContext& gfx,
        IDWriteFactory* dwriteFactory,
        std::wstring& outError);
    void Shutdown();

    void SetCallbacks(
        std::function<void(HWND, int)> onSelectWindow,
        std::function<void(HWND)> onCloseWindow,
        std::function<void()> onMouseEnter,
        std::function<void()> onMouseLeave);

    void Show(
        const std::wstring& appKey,
        const std::wstring& appName,
        int itemIndex,
        const RECT& anchorIconScreenRect,
        const std::wstring& themeId,
        ID2D1Bitmap* appIcon,
        std::vector<PreviewWindowCardInput> cards);

    void Hide();
    void TrimIdleMemory();
    void ApplyTheme(const std::wstring& themeId);

    bool IsVisible() const noexcept { return m_visible; }
    bool IsMouseInside() const noexcept { return m_mouseInside; }
    const std::wstring& ActiveAppKey() const noexcept { return m_activeAppKey; }
    HWND Hwnd() const noexcept { return m_hwnd; }

private:
    struct CompositionState;

    struct CardEntry {
        HWND hwnd = nullptr;
        std::wstring title;
        bool isMinimized = false;
        bool isForeground = false;
        bool isElevated = false;
        winrt::com_ptr<ID2D1Bitmap1> thumbBitmap;
        UINT texW = 0;
        UINT texH = 0;
        float uvLeft = 0.0f;
        float uvTop = 0.0f;
        float uvRight = 1.0f;
        float uvBottom = 1.0f;
        D2D1_RECT_F cardRectDip{};
        D2D1_RECT_F thumbRectDip{};
        D2D1_RECT_F closeRectDip{};
        D2D1_RECT_F titleRectDip{};
        D2D1_RECT_F iconRectDip{};
    };

    bool CreateTextResources();
    bool InitializePresentation(std::wstring& outError);
    void ReleasePresentation();
    bool BindSwapChainTarget();
    void SyncCompositionSize();
    void ApplyThemeToBackdrop();
    void LayoutAndPosition(const RECT& anchorIconScreenRect);
    void Render();
    void UpdateHover(float xDip, float yDip);
    void UpdateWindowRegion();

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_hInstance = nullptr;
    HWND m_hwnd = nullptr;
    bool m_classRegistered = false;

    windock::core::GraphicsContext* m_gfx = nullptr;
    IDWriteFactory* m_dwriteFactory = nullptr;

    std::unique_ptr<CompositionState> m_comp;
    bool m_usingHostBackdrop = false;
    bool m_canAnimateBlur = false;

    winrt::com_ptr<IDXGISwapChain1> m_swapChain;
    winrt::com_ptr<ID2D1Bitmap1> m_targetBitmap;
    winrt::com_ptr<IDCompositionTarget> m_fallbackTarget;
    winrt::com_ptr<IDCompositionVisual> m_fallbackVisual;

    winrt::com_ptr<IDWriteTextFormat> m_titleFormat;
    winrt::com_ptr<IDWriteTextFormat> m_headerFormat;
    winrt::com_ptr<IDWriteTextFormat> m_badgeFormat;
    winrt::com_ptr<IDWriteInlineObject> m_ellipsisTrimming;

    std::function<void(HWND, int)> m_onSelectWindow;
    std::function<void(HWND)> m_onCloseWindow;
    std::function<void()> m_onMouseEnter;
    std::function<void()> m_onMouseLeave;

    std::wstring m_activeAppKey;
    std::wstring m_appName;
    std::wstring m_themeId = L"liquid_glass";
    int m_itemIndex = -1;
    int m_overflowCount = 0;
    winrt::com_ptr<ID2D1Bitmap> m_appIcon;
    std::vector<CardEntry> m_cards;

    float m_dpi = 96.0f;
    UINT m_widthPx = 0;
    UINT m_heightPx = 0;
    float m_canvasWidthDip = 220.0f;
    float m_canvasHeightDip = 160.0f;
    D2D1_RECT_F m_panelRectDip{};
    float m_panelRadiusDip = 16.0f;

    int m_hoveredCardIndex = -1;
    int m_hoveredCloseIndex = -1;
    bool m_visible = false;
    bool m_mouseInside = false;
    bool m_trackingMouseLeave = false;
};

} // namespace windock::dock
