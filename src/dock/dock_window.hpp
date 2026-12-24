#pragma once

#include "animation/genie_animator.hpp"
#include "capture/window_capture.hpp"
#include "core/diagnostics.hpp"
#include "dock/icon_loader.hpp"
#include "dock/preview_popup.hpp"
#include "dock/status_widget.hpp"
#include "settings/autostart.hpp"
#include "settings/config.hpp"
#include "settings/settings_window.hpp"
#include "taskbar/taskbar_manager.hpp"
#include "window_tracker/window_tracker.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct IDWriteFactory;
struct IDWriteTextFormat;

namespace windock::dock {

struct DockItem {
    std::wstring appKey;
    std::wstring name;
    std::wstring exePath;
    bool isPinned = false;
    bool isRunning = false;
    bool isActive = false;
    bool allMinimized = false;
    bool isElevated = false;
    std::vector<HWND> windows;
    std::vector<tracker::TrackedWindow> windowInfos;

    // State layout & animasi (Fase 3: magnification + bounce)
    float baseCenterXDip = 0.0f;
    float currentScale = 1.0f;
    float targetScale = 1.0f;
    float bounceOffsetDip = 0.0f;
    float bounceSquashX = 1.0f;
    float bounceSquashY = 1.0f;
    D2D1_RECT_F drawRectDip{};
    D2D1_RECT_F hitRectDip{};
};

class DockWindow {
public:
    DockWindow();
    ~DockWindow();

    DockWindow(const DockWindow&) = delete;
    DockWindow& operator=(const DockWindow&) = delete;

    bool Initialize(
        HINSTANCE hInstance,
        windock::core::GraphicsContext& gfx,
        const std::wstring& configPath,
        windock::taskbar::TaskbarGuard* taskbarGuard,
        std::wstring& outError);

    int RunMessageLoop();
    void Shutdown();

    HWND Hwnd() const noexcept { return m_hwnd; }
    const std::wstring& BackdropStatus() const noexcept { return m_backdropStatus; }
    const std::wstring& AnimatorStatus() const noexcept { return m_animatorStatus; }

private:
    struct CompositionState;

    struct BounceState {
        double elapsedSec = 0.0;
        double maxDurationSec = 6.0;
        int maxCycles = 0; // 0 = terus memantul sampai app berjalan / timeout
        bool stopRequested = false;
    };

    struct CachedWindowSnapshot {
        capture::CapturedFrame frame;
        std::uint64_t lastUsedSeq = 0;
        ULONGLONG capturedTickMs = 0;
        bool wasMinimized = false;
    };

    bool CreateTextResources();
    bool InitializePresentation(std::wstring& outError);
    void ApplyThemeToBackdrop();
    void UpdateBackdropVisibility(float visAlpha);
    bool BindSwapChainTarget();
    void RefreshItems(bool forceRender);
    void UpdateLayoutAndPosition();
    void UpdateDynamicVisualLayout();
    void SyncCompositionClip();
    void ComputeTooltipRect(D2D1_RECT_F& outRect, bool& outValid) const;
    void UpdateWindowHitRegion(bool force = false);
    bool CreateAutoHideSensorWindow();
    void DestroyAutoHideSensorWindow();
    void SyncAutoHideSensorWindow(bool forceTopmost = false);
    RECT GetAutoHideSensorRectPx() const;
    bool IsPointInAutoHideSensor(float xDip, float yDip) const;
    void RevealFromAutoHide();
    bool IsPointInDockInteractive(float xDip, float yDip) const;
    void UpdateTargetScales();
    bool IsDockVisualAnimationActive() const noexcept;
    bool IsAnimationActive() const noexcept;
    void TickAnimationAndRender();
    void StartBounce(const std::wstring& appKey, int maxCycles = 0);
    animation::AnimationStyle CurrentMinimizeStyle() const noexcept;
    RECT GetIconScreenRect(int itemIndex) const;
    RECT FindIconScreenRectForHwnd(HWND hwnd) const;
    HWND OverlayInsertAfterHwnd() const noexcept;
    capture::CapturedFrame CaptureBestSnapshot(HWND hwnd, bool allowWgcFallback, UINT maxDimension = 0);
    void StoreSnapshotInCache(HWND hwnd, capture::CapturedFrame frame, bool wasMinimized);
    void PruneSnapshotCache();
    void ScheduleSnapshotCapture(HWND hwnd, UINT delayMs);
    void AnimateMinimizeWindow(HWND targetHwnd, int itemIndex, bool isElevated);
    void AnimateRestoreWindow(HWND targetHwnd, int itemIndex);
    void HandleWindowAnimEvent(tracker::WindowAnimEvent ev, HWND hwnd);
    std::wstring FormatTooltipText(const DockItem& item) const;
    void OpenPreviewForItem(int itemIndex);
    void UpdatePreviewHoverState(int hoveredIndex);
    void SyncPreviewIfVisible();
    void UpdateMinimizeMouseHook();
    void ApplyConfigFromSettings(const settings::DockConfig& newConfig, bool immediateSave);
    settings::RuntimeStats QueryRuntimeStats() const;
    void ScheduleIdleTrim(UINT delayMs = 5000);
    void TrimGraphicsMemory();
    void Render();
    int HitTestIcon(float xDip, float yDip) const;
    void HandleLeftClick(int itemIndex);
    void ShowContextMenu(int itemIndex, POINT screenPt);
    void UpdateFullscreenVisibility();
    void UpdateStartMenuTaskbarState();
    void SyncStatusWidgetGeometry();
    void UpdateStatusWidgetVisibility();

    static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SensorWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_hInstance = nullptr;
    HWND m_hwnd = nullptr;
    HWND m_autoHideSensorHwnd = nullptr;
    bool m_classRegistered = false;
    bool m_sensorClassRegistered = false;
    bool m_sensorVisible = false;
    RECT m_lastSensorRect{};
    bool m_sensorIgnoreSamePt = false;
    POINT m_sensorRearmCursorPt{};

    windock::core::GraphicsContext* m_gfx = nullptr;
    windock::taskbar::TaskbarGuard* m_taskbarGuard = nullptr;
    UINT m_taskbarCreatedMsg = 0;
    std::wstring m_configPath;
    settings::DockConfig m_config;
    tracker::WindowTracker m_tracker;
    IconLoader m_iconLoader;
    PreviewPopup m_previewPopup;
    StatusWidget m_statusWidget;
    settings::SettingsWindow m_settingsWindow;
    std::wstring m_pendingPreviewAppKey;
    bool m_configSavePending = false;

    std::unique_ptr<CompositionState> m_comp;
    bool m_usingHostBackdrop = false;
    bool m_canAnimateBlur = false;
    std::wstring m_backdropStatus;

    winrt::com_ptr<IDXGISwapChain1> m_swapChain;
    winrt::com_ptr<ID2D1Bitmap1> m_targetBitmap;
    winrt::com_ptr<IDCompositionTarget> m_fallbackTarget;
    winrt::com_ptr<IDCompositionVisual> m_fallbackVisual;

    winrt::com_ptr<IDWriteFactory> m_dwriteFactory;
    winrt::com_ptr<IDWriteTextFormat> m_tooltipFormat;
    winrt::com_ptr<IDWriteTextFormat> m_monogramFormat;

    std::vector<DockItem> m_items;
    std::size_t m_pinnedCountInView = 0;
    bool m_hasSeparator = false;
    std::unordered_map<std::wstring, BounceState> m_bounces;

    animation::GenieAnimator m_animator;
    bool m_animatorReady = false;
    std::wstring m_animatorStatus;
    HHOOK m_mouseHook = nullptr;
    std::unordered_map<HWND, CachedWindowSnapshot> m_snapshotCache;
    std::uint64_t m_snapshotSeq = 0;
    std::unordered_set<HWND> m_knownOpenHwnds;
    HWND m_pendingSnapshotHwnd = nullptr;
    HWND m_pendingOpenHwnd = nullptr;
    HWND m_suppressMinimizeHwnd = nullptr;
    ULONGLONG m_suppressMinimizeUntilMs = 0;
    HWND m_suppressRestoreHwnd = nullptr;
    ULONGLONG m_suppressRestoreUntilMs = 0;
    HWND m_recentMinimizedHwnd = nullptr;
    ULONGLONG m_recentMinimizedUntilMs = 0;

    float m_dpi = 96.0f;
    UINT m_widthPx = 0;
    UINT m_heightPx = 0;
    float m_effectiveIconDip = 48.0f;
    float m_pillPadXDip = 14.0f;
    float m_pillPadTopDip = 8.0f;
    float m_pillPadBottomDip = 13.0f;
    float m_iconGapDip = 10.0f;
    float m_bottomGapDip = 8.0f;
    float m_pillRadiusDip = 20.0f;
    float m_topSpaceDip = 96.0f;
    float m_canvasWidthDip = 320.0f;
    float m_canvasHeightDip = 160.0f;
    D2D1_RECT_F m_basePillRectDip{};
    D2D1_RECT_F m_currentPillRectDip{};
    D2D1_RECT_F m_lastTooltipRectDip{};
    bool m_hasTooltipRect = false;
    RECT m_lastRegionSummary{};
    int m_lastRegionMode = -1;
    LONG m_visibleBottomPx = 0;

    int m_hoveredIndex = -1;
    bool m_mouseInside = false;
    bool m_trackingMouseLeave = false;
    float m_mouseXDip = 0.0f;
    float m_mouseYDip = 0.0f;
    float m_hoverStrength = 0.0f;
    float m_autoHideProgress = 0.0f; // 0 = tampil penuh, 1 = tersembunyi di tepi bawah
    float m_autoHideTarget = 0.0f;
    ULONGLONG m_autoHideRevealGraceUntilMs = 0;
    bool m_contextMenuOpen = false;

    LARGE_INTEGER m_qpcFreq{};
    LARGE_INTEGER m_lastAnimTick{};
    bool m_hasAnimTick = false;

    bool m_hiddenForFullscreen = false;
    bool m_hiddenForStartMenu = false;
};

} // namespace windock::dock
