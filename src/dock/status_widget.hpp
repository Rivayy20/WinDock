#pragma once

#include "core/diagnostics.hpp"

#include <memory>
#include <string>

struct IDWriteFactory;
struct IDWriteTextFormat;

namespace windock::dock {

class StatusWidget {
public:
    StatusWidget();
    ~StatusWidget();

    StatusWidget(const StatusWidget&) = delete;
    StatusWidget& operator=(const StatusWidget&) = delete;

    // sharedCompositorAbi adalah ABI pointer milik DockWindow::Compositor (opsional; dipinjam, tidak di-Close).
    bool Initialize(
        HINSTANCE hInstance,
        windock::core::GraphicsContext& gfx,
        IDWriteFactory* dwriteFactory,
        void* sharedCompositorAbi,
        const std::wstring& themeId,
        std::wstring& outError);

    void Shutdown();

    void SyncGeometry(
        float dockPillHeightDip,
        float dockBottomGapDip,
        float dockPillRadiusDip,
        bool taskbarHidden);

    void ApplyTheme(const std::wstring& themeId);
    void SetVisible(bool visible);
    void RefreshNow();

    HWND Hwnd() const noexcept { return m_hwnd; }
    bool IsVisible() const noexcept { return m_visible; }

private:
    struct CompositionState;

    bool CreateTextResources();
    bool InitializePresentation(void* sharedCompositorAbi, std::wstring& outError);
    bool BindSwapChainTarget();
    void ApplyThemeToBackdrop();
    void RegisterPowerNotifications();
    void UnregisterPowerNotifications();
    bool ReadClockAndDate();
    bool ReadBatteryStatus();
    void ScheduleNextMinuteTimer();
    void UpdateLayoutAndPosition();
    void SyncCompositionClip();
    void UpdateWindowRegion();
    void Render();

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_hInstance = nullptr;
    HWND m_hwnd = nullptr;
    bool m_classRegistered = false;
    bool m_visible = false;

    windock::core::GraphicsContext* m_gfx = nullptr;
    IDWriteFactory* m_dwriteFactory = nullptr;

    std::unique_ptr<CompositionState> m_comp;
    bool m_usingHostBackdrop = false;
    bool m_canAnimateBlur = false;

    winrt::com_ptr<IDXGISwapChain1> m_swapChain;
    winrt::com_ptr<ID2D1Bitmap1> m_targetBitmap;
    winrt::com_ptr<IDCompositionTarget> m_fallbackTarget;
    winrt::com_ptr<IDCompositionVisual> m_fallbackVisual;

    winrt::com_ptr<IDWriteTextFormat> m_timeFormat;
    winrt::com_ptr<IDWriteTextFormat> m_dateFormat;
    winrt::com_ptr<IDWriteTextFormat> m_batteryFormat;

    HPOWERNOTIFY m_powerNotifyPercent = nullptr;
    HPOWERNOTIFY m_powerNotifyAcDc = nullptr;
    HPOWERNOTIFY m_powerNotifySaver = nullptr;

    std::wstring m_themeId = L"liquid_glass";
    std::wstring m_timeText;
    std::wstring m_dateText;
    std::wstring m_batteryText;

    bool m_hasBattery = false;
    int m_batteryPercent = 100;
    bool m_isCharging = false;
    bool m_isPowerSaver = false;

    float m_dpi = 96.0f;
    float m_dockPillHeightDip = 46.0f;
    float m_dockBottomGapDip = 2.0f;
    float m_dockPillRadiusDip = 16.0f;
    bool m_taskbarHidden = true;

    UINT m_widthPx = 0;
    UINT m_heightPx = 0;
    float m_canvasWidthDip = 180.0f;
    float m_canvasHeightDip = 58.0f;
    float m_pillRadiusDip = 16.0f;
    D2D1_RECT_F m_pillRectDip{};
    D2D1_RECT_F m_batterySectionRectDip{};
    D2D1_RECT_F m_clockRectDip{};
    D2D1_RECT_F m_dateRectDip{};
    float m_dividerXDip = 0.0f;
    bool m_showDivider = false;
};

} // namespace windock::dock
