#pragma once

#include <windows.h>
#include <unknwn.h>
#include <d2d1_1.h>
#include <wincodec.h>
#include <winrt/base.h>

#include <string>
#include <unordered_map>
#include <unordered_set>

namespace windock::dock {

class IconLoader {
public:
    IconLoader() = default;
    ~IconLoader();

    IconLoader(const IconLoader&) = delete;
    IconLoader& operator=(const IconLoader&) = delete;

    bool Initialize(ID2D1DeviceContext* d2dContext);
    void Shutdown();
    void ClearCache();

    // Mengembalikan bitmap ikon yang di-cache. Mengembalikan nullptr jika ikon tidak tersedia.
    ID2D1Bitmap* GetOrLoadIcon(
        const std::wstring& appKey,
        const std::wstring& exePath,
        HWND fallbackHwnd);

    void PruneUnused(const std::unordered_set<std::wstring>& activeKeys);

private:
    winrt::com_ptr<ID2D1Bitmap> LoadFromPath(const std::wstring& exePath);
    winrt::com_ptr<ID2D1Bitmap> LoadFromHwnd(HWND hwnd);
    winrt::com_ptr<ID2D1Bitmap> ConvertHBitmapToD2D(HBITMAP hbm);
    winrt::com_ptr<ID2D1Bitmap> ConvertHIconToD2D(HICON hIcon);

    ID2D1DeviceContext* m_d2dContext = nullptr;
    winrt::com_ptr<IWICImagingFactory> m_wicFactory;
    std::unordered_map<std::wstring, winrt::com_ptr<ID2D1Bitmap>> m_cache;
};

} // namespace windock::dock
