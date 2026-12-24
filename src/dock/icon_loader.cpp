#include "dock/icon_loader.hpp"

#include <shellapi.h>
#include <shobjidl_core.h>
#include <wincodec.h>

namespace windock::dock {
namespace {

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

struct IconGuard {
    HICON icon = nullptr;
    explicit IconGuard(HICON i) : icon(i) {}
    ~IconGuard() {
        if (icon) {
            DestroyIcon(icon);
        }
    }
    IconGuard(const IconGuard&) = delete;
    IconGuard& operator=(const IconGuard&) = delete;
};

} // namespace

IconLoader::~IconLoader() {
    Shutdown();
}

bool IconLoader::Initialize(ID2D1DeviceContext* d2dContext) {
    Shutdown();
    if (!d2dContext) {
        return false;
    }

    m_d2dContext = d2dContext;
    const HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        __uuidof(IWICImagingFactory),
        m_wicFactory.put_void());
    return SUCCEEDED(hr) && m_wicFactory != nullptr;
}

void IconLoader::Shutdown() {
    m_cache.clear();
    m_wicFactory = nullptr;
    m_d2dContext = nullptr;
}

void IconLoader::ClearCache() {
    m_cache.clear();
}

winrt::com_ptr<ID2D1Bitmap> IconLoader::ConvertHBitmapToD2D(HBITMAP hbm) {
    if (!hbm || !m_wicFactory || !m_d2dContext) {
        return nullptr;
    }

    winrt::com_ptr<IWICBitmap> wicBitmap;
    HRESULT hr = m_wicFactory->CreateBitmapFromHBITMAP(
        hbm, nullptr, WICBitmapUseAlpha, wicBitmap.put());
    if (FAILED(hr) || !wicBitmap) {
        return nullptr;
    }

    winrt::com_ptr<IWICFormatConverter> converter;
    hr = m_wicFactory->CreateFormatConverter(converter.put());
    if (FAILED(hr) || !converter) {
        return nullptr;
    }

    hr = converter->Initialize(
        wicBitmap.get(),
        GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) {
        return nullptr;
    }

    winrt::com_ptr<ID2D1Bitmap> d2dBitmap;
    hr = m_d2dContext->CreateBitmapFromWicBitmap(
        converter.get(), nullptr, d2dBitmap.put());
    if (FAILED(hr)) {
        return nullptr;
    }
    return d2dBitmap;
}

winrt::com_ptr<ID2D1Bitmap> IconLoader::ConvertHIconToD2D(HICON hIcon) {
    if (!hIcon || !m_wicFactory || !m_d2dContext) {
        return nullptr;
    }

    winrt::com_ptr<IWICBitmap> wicBitmap;
    HRESULT hr = m_wicFactory->CreateBitmapFromHICON(hIcon, wicBitmap.put());
    if (FAILED(hr) || !wicBitmap) {
        return nullptr;
    }

    winrt::com_ptr<IWICFormatConverter> converter;
    hr = m_wicFactory->CreateFormatConverter(converter.put());
    if (FAILED(hr) || !converter) {
        return nullptr;
    }

    hr = converter->Initialize(
        wicBitmap.get(),
        GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) {
        return nullptr;
    }

    winrt::com_ptr<ID2D1Bitmap> d2dBitmap;
    hr = m_d2dContext->CreateBitmapFromWicBitmap(
        converter.get(), nullptr, d2dBitmap.put());
    if (FAILED(hr)) {
        return nullptr;
    }
    return d2dBitmap;
}

winrt::com_ptr<ID2D1Bitmap> IconLoader::LoadFromPath(const std::wstring& exePath) {
    if (exePath.empty()) {
        return nullptr;
    }

    // Jalur utama: IShellItemImageFactory menghasilkan ikon High-DPI 128x128 agar tetap tajam saat magnification.
    winrt::com_ptr<IShellItemImageFactory> factory;
    const HRESULT hr = SHCreateItemFromParsingName(
        exePath.c_str(),
        nullptr,
        __uuidof(IShellItemImageFactory),
        factory.put_void());
    if (SUCCEEDED(hr) && factory) {
        SIZE requestedSize{ 128, 128 };
        HBITMAP rawBmp = nullptr;
        const HRESULT imgHr = factory->GetImage(
            requestedSize,
            SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK,
            &rawBmp);
        if (SUCCEEDED(imgHr) && rawBmp) {
            BitmapGuard guard(rawBmp);
            auto bitmap = ConvertHBitmapToD2D(rawBmp);
            if (bitmap) {
                return bitmap;
            }
        }
    }

    // Jalur cadangan: SHGetFileInfoW (wajib DestroyIcon karena kita pemilik handle).
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(
            exePath.c_str(),
            0,
            &sfi,
            sizeof(sfi),
            SHGFI_ICON | SHGFI_LARGEICON) != 0 && sfi.hIcon) {
        IconGuard iconGuard(sfi.hIcon);
        return ConvertHIconToD2D(sfi.hIcon);
    }

    return nullptr;
}

winrt::com_ptr<ID2D1Bitmap> IconLoader::LoadFromHwnd(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return nullptr;
    }

    // Jangan DestroyIcon handle yang didapat dari WM_GETICON / GCLP_HICON (milik window target).
    HICON hIcon = nullptr;
    DWORD_PTR result = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 80, &result) && result) {
        hIcon = reinterpret_cast<HICON>(result);
    }
    if (!hIcon && SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 80, &result) && result) {
        hIcon = reinterpret_cast<HICON>(result);
    }
    if (!hIcon) {
        hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    }
    if (!hIcon) {
        hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    }

    if (hIcon) {
        return ConvertHIconToD2D(hIcon);
    }
    return nullptr;
}

ID2D1Bitmap* IconLoader::GetOrLoadIcon(
    const std::wstring& appKey,
    const std::wstring& exePath,
    HWND fallbackHwnd) {
    auto it = m_cache.find(appKey);
    if (it != m_cache.end()) {
        return it->second.get();
    }

    winrt::com_ptr<ID2D1Bitmap> loaded;
    if (!exePath.empty()) {
        loaded = LoadFromPath(exePath);
    }
    if (!loaded && fallbackHwnd) {
        loaded = LoadFromHwnd(fallbackHwnd);
    }

    // Cache hasil termasuk nullptr agar aplikasi tanpa ikon tidak di-query berulang tiap frame.
    auto [insertedIt, ok] = m_cache.emplace(appKey, std::move(loaded));
    (void)ok;
    return insertedIt->second.get();
}

void IconLoader::PruneUnused(const std::unordered_set<std::wstring>& activeKeys) {
    for (auto it = m_cache.begin(); it != m_cache.end(); ) {
        if (activeKeys.find(it->first) == activeKeys.end()) {
            it = m_cache.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace windock::dock
