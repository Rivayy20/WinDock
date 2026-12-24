#pragma once

#include "capture/window_capture.hpp"

#include <d3d11_1.h>
#include <dcomp.h>

#include <functional>
#include <string>

namespace windock::animation {

enum class AnimationStyle {
    Genie,
    Scale,
    CloseScaleFade,
    OpenPopIn
};

struct AnimationRequest {
    const capture::CapturedFrame* frame = nullptr;
    RECT targetDockRect{};
    AnimationStyle style = AnimationStyle::Genie;
    bool reverse = false; // false = minimize ke dock, true = restore dari dock
    double durationMs = 380.0;
    float initialProgress = 0.0f;
    HWND insertAfterHwnd = HWND_TOPMOST;
    double holdAfterEndMs = -1.0; // < 0: otomatis 55 ms jika onLastFramePresented ada
    std::function<void()> onFirstFramePresented;
    std::function<void()> onLastFramePresented;
};

struct AnimationStats {
    bool ok = false;
    int framesRendered = 0;
    double actualDurationMs = 0.0;
    double averageFps = 0.0;
    std::wstring errorMessage;
};

class GenieAnimator {
public:
    GenieAnimator() = default;
    ~GenieAnimator();

    GenieAnimator(const GenieAnimator&) = delete;
    GenieAnimator& operator=(const GenieAnimator&) = delete;

    bool Initialize(
        HINSTANCE hInstance,
        ID3D11Device* d3dDevice,
        ID3D11DeviceContext* d3dContext,
        IDXGIDevice* dxgiDevice,
        IDCompositionDevice* dcompDevice,
        std::wstring& outError);

    void Shutdown();

    bool Start(const AnimationRequest& request, std::wstring& outError);
    void Tick(bool waitForVBlank = true);
    void Cancel();
    void TrimIdleMemory();

    AnimationStats Play(const AnimationRequest& request);

    bool IsPlaying() const noexcept { return m_isPlaying; }
    HWND OverlayHwnd() const noexcept { return m_overlayHwnd; }

private:
    enum class Phase {
        Idle,
        Animating,
        Holding
    };

    struct Vertex {
        float x;
        float y;
        float u;
        float v;
    };

    struct FrameConstants {
        float invMonitorWidth;
        float invMonitorHeight;
        float alpha;
        float isPremultiplied;
    };

    bool CreatePipelineResources(std::wstring& outError);
    bool CreateOverlayWindow(HINSTANCE hInstance, std::wstring& outError);
    bool EnsureOverlayForMonitor(const RECT& monitorRect, std::wstring& outError);
    void ReleaseSwapChainRtv();
    void FinishAndHide();
    void UpdateMeshVertices(
        float progress,
        const RECT& monitorRect,
        const capture::CapturedFrame& frame,
        const RECT& targetDockRect,
        AnimationStyle style,
        float& outAlpha);
    void RenderSingleFrame(
        const RECT& monitorRect,
        const capture::CapturedFrame& frame,
        float alpha);

    static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    ID3D11Device* m_d3dDevice = nullptr;
    ID3D11DeviceContext* m_d3dContext = nullptr;
    winrt::com_ptr<ID3D11DeviceContext1> m_d3dContext1;
    winrt::com_ptr<ID3DDeviceContextState> m_d3dState;
    IDXGIDevice* m_dxgiDevice = nullptr;
    IDCompositionDevice* m_dcompDevice = nullptr;

    winrt::com_ptr<ID3D11VertexShader> m_vertexShader;
    winrt::com_ptr<ID3D11PixelShader> m_pixelShader;
    winrt::com_ptr<ID3D11InputLayout> m_inputLayout;
    winrt::com_ptr<ID3D11Buffer> m_vertexBuffer;
    winrt::com_ptr<ID3D11Buffer> m_indexBuffer;
    winrt::com_ptr<ID3D11Buffer> m_constantBuffer;
    winrt::com_ptr<ID3D11SamplerState> m_samplerState;
    winrt::com_ptr<ID3D11BlendState> m_blendState;
    winrt::com_ptr<ID3D11RasterizerState> m_rasterizerState;

    winrt::com_ptr<IDXGISwapChain1> m_swapChain;
    winrt::com_ptr<ID3D11RenderTargetView> m_rtv;
    winrt::com_ptr<IDCompositionTarget> m_dcompTarget;
    winrt::com_ptr<IDCompositionVisual> m_rootVisual;

    HWND m_overlayHwnd = nullptr;
    UINT m_swapWidth = 0;
    UINT m_swapHeight = 0;
    UINT m_indexCount = 0;
    bool m_classRegistered = false;
    bool m_isPlaying = false;
    Phase m_phase = Phase::Idle;
    capture::CapturedFrame m_activeFrame;
    RECT m_activeMonitorRect{};
    RECT m_activeTargetDockRect{};
    AnimationStyle m_activeStyle = AnimationStyle::Genie;
    bool m_activeReverse = false;
    double m_durationMs = 380.0;
    float m_initialProgress = 0.0f;
    double m_holdAfterEndMs = 0.0;
    std::function<void()> m_onLastFramePresented;
    LARGE_INTEGER m_qpcFreq{};
    LARGE_INTEGER m_startTick{};
    LARGE_INTEGER m_holdStartTick{};
    int m_framesRendered = 0;
    double m_actualDurationMs = 0.0;
    HINSTANCE m_hInstance = nullptr;
};

} // namespace windock::animation
