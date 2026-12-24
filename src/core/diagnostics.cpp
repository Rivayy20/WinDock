#include "core/diagnostics.hpp"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>

namespace windock::core {
namespace {

std::wstring FormatHResult(HRESULT hr) {
    std::wostringstream oss;
    oss << L"0x" << std::uppercase << std::hex << std::setw(8) << std::setfill(L'0')
        << static_cast<unsigned long>(hr);
    return oss.str();
}

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    const int sizeNeeded = WideCharToMultiByte(
        CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (sizeNeeded <= 0) {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(sizeNeeded), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
        utf8.data(), sizeNeeded, nullptr, nullptr);
    return utf8;
}

bool QueryTrueWindowsVersion(DWORD& outMajor, DWORD& outMinor, DWORD& outBuild) {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) {
        return false;
    }
    const auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(
        GetProcAddress(ntdll, "RtlGetVersion"));
    if (!rtlGetVersion) {
        return false;
    }
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (rtlGetVersion(&info) != 0) {
        return false;
    }
    outMajor = info.dwMajorVersion;
    outMinor = info.dwMinorVersion;
    outBuild = info.dwBuildNumber;
    return true;
}

bool IsProcessElevated(bool& outElevated) {
    outElevated = false;
    HANDLE rawToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawToken)) {
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD returnedSize = 0;
    const BOOL ok = GetTokenInformation(
        rawToken, TokenElevation, &elevation, sizeof(elevation), &returnedSize);
    CloseHandle(rawToken);
    if (!ok) {
        return false;
    }
    outElevated = (elevation.TokenIsElevated != 0);
    return true;
}

std::wstring FeatureLevelToString(D3D_FEATURE_LEVEL level) {
    switch (level) {
    case D3D_FEATURE_LEVEL_12_2: return L"12_2";
    case D3D_FEATURE_LEVEL_12_1: return L"12_1";
    case D3D_FEATURE_LEVEL_12_0: return L"12_0";
    case D3D_FEATURE_LEVEL_11_1: return L"11_1";
    case D3D_FEATURE_LEVEL_11_0: return L"11_0";
    case D3D_FEATURE_LEVEL_10_1: return L"10_1";
    case D3D_FEATURE_LEVEL_10_0: return L"10_0";
    case D3D_FEATURE_LEVEL_9_3:  return L"9_3";
    case D3D_FEATURE_LEVEL_9_2:  return L"9_2";
    case D3D_FEATURE_LEVEL_9_1:  return L"9_1";
    default:                     return L"Unknown";
    }
}

HRESULT TryCreateD3D11Device(
    D3D_DRIVER_TYPE driverType,
    UINT baseFlags,
    const D3D_FEATURE_LEVEL* featureLevels,
    UINT featureLevelCount,
    D3D_FEATURE_LEVEL& outLevel,
    GraphicsContext& outGfx) {
#ifdef _DEBUG
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        driverType,
        nullptr,
        baseFlags | D3D11_CREATE_DEVICE_DEBUG,
        featureLevels,
        featureLevelCount,
        D3D11_SDK_VERSION,
        outGfx.d3dDevice.put(),
        &outLevel,
        outGfx.d3dContext.put());
    if (SUCCEEDED(hr)) {
        return hr;
    }
    // Graphics Tools opsional belum tentu terinstall; coba ulang tanpa debug layer.
    outGfx.d3dDevice = nullptr;
    outGfx.d3dContext = nullptr;
#endif
    return D3D11CreateDevice(
        nullptr,
        driverType,
        nullptr,
        baseFlags,
        featureLevels,
        featureLevelCount,
        D3D11_SDK_VERSION,
        outGfx.d3dDevice.put(),
        &outLevel,
        outGfx.d3dContext.put());
}

} // namespace

DiagnosticsReport RunSystemDiagnostics(GraphicsContext& outGfx, bool preferLowMemoryWarp) {
    outGfx = {};
    DiagnosticsReport report{};

    // 1. Versi Windows (harus RtlGetVersion agar tidak terkena shim manifest lama)
    {
        DWORD major = 0;
        DWORD minor = 0;
        DWORD build = 0;
        if (QueryTrueWindowsVersion(major, minor, build)) {
            std::wostringstream oss;
            oss << major << L"." << minor << L"." << build;
            report.windowsVersion = oss.str();

            const bool isWin11 = (build >= 22000);
            report.items.push_back(CheckItem{
                L"Windows Version",
                isWin11
                    ? (L"Windows 11 (Build " + std::to_wstring(build) + L")")
                    : (L"Build " + std::to_wstring(build) + L" (< 22000, bukan Windows 11)"),
                isWin11,
                false
            });
        } else {
            report.windowsVersion = L"Unknown";
            report.items.push_back(CheckItem{
                L"Windows Version",
                L"Gagal memanggil RtlGetVersion",
                false,
                false
            });
        }
    }

    // 2. Privilege Level (desain WinDock tidak mewajibkan Admin)
    {
        bool elevated = false;
        if (IsProcessElevated(elevated)) {
            report.items.push_back(CheckItem{
                L"Privilege Level",
                elevated
                    ? L"Elevated (Admin) — disarankan jalankan sebagai Standard User"
                    : L"Standard User (asInvoker) — sesuai target keamanan",
                true,
                false
            });
        } else {
            report.items.push_back(CheckItem{
                L"Privilege Level",
                L"Tidak dapat membaca token elevasi proses",
                false,
                false
            });
        }
    }

    // 3. Direct3D 11 Device (BGRA wajib untuk interop Direct2D)
    {
        constexpr D3D_FEATURE_LEVEL kLevels[] = {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0
        };
        D3D_FEATURE_LEVEL achievedLevel = D3D_FEATURE_LEVEL_11_0;
        constexpr UINT kFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

        bool usingWarp = false;
        HRESULT hr = E_FAIL;
        if (preferLowMemoryWarp) {
            usingWarp = true;
            hr = TryCreateD3D11Device(
                D3D_DRIVER_TYPE_WARP,
                kFlags,
                kLevels,
                static_cast<UINT>(std::size(kLevels)),
                achievedLevel,
                outGfx);

            if (FAILED(hr)) {
                usingWarp = false;
                hr = TryCreateD3D11Device(
                    D3D_DRIVER_TYPE_HARDWARE,
                    kFlags,
                    kLevels,
                    static_cast<UINT>(std::size(kLevels)),
                    achievedLevel,
                    outGfx);
            }
        } else {
            hr = TryCreateD3D11Device(
                D3D_DRIVER_TYPE_HARDWARE,
                kFlags,
                kLevels,
                static_cast<UINT>(std::size(kLevels)),
                achievedLevel,
                outGfx);

            if (FAILED(hr)) {
                usingWarp = true;
                hr = TryCreateD3D11Device(
                    D3D_DRIVER_TYPE_WARP,
                    kFlags,
                    kLevels,
                    static_cast<UINT>(std::size(kLevels)),
                    achievedLevel,
                    outGfx);
            }
        }

        if (SUCCEEDED(hr) && outGfx.d3dDevice) {
            hr = outGfx.d3dDevice->QueryInterface(
                __uuidof(IDXGIDevice), outGfx.dxgiDevice.put_void());
        }

        if (SUCCEEDED(hr) && outGfx.dxgiDevice) {
            winrt::com_ptr<IDXGIAdapter> adapter;
            if (SUCCEEDED(outGfx.dxgiDevice->GetAdapter(adapter.put()))) {
                DXGI_ADAPTER_DESC desc{};
                if (SUCCEEDED(adapter->GetDesc(&desc))) {
                    report.gpuName = desc.Description;
                }
            }
            if (report.gpuName.empty()) {
                report.gpuName = usingWarp ? L"WARP Software Adapter" : L"Hardware Adapter";
            }

            const std::wstring modeLabel = usingWarp
                ? (preferLowMemoryWarp
                    ? L" (WARP Hemat RAM — blur kaca tetap di GPU DWM)"
                    : L" (WARP fallback)")
                : L" (Hardware)";
            report.items.push_back(CheckItem{
                L"Direct3D 11",
                report.gpuName + L" | FL " + FeatureLevelToString(achievedLevel) + modeLabel,
                true,
                true
            });
        } else {
            report.items.push_back(CheckItem{
                L"Direct3D 11",
                L"Gagal inisialisasi D3D11/DXGI (" + FormatHResult(hr) + L")",
                false,
                true
            });
        }
    }

    // 4. Direct2D 1.1 Factory, Device, dan DeviceContext
    {
        HRESULT hr = outGfx.dxgiDevice ? S_OK : E_POINTER;
        if (SUCCEEDED(hr)) {
            D2D1_FACTORY_OPTIONS options{};
            options.debugLevel = D2D1_DEBUG_LEVEL_NONE;
            hr = D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED,
                __uuidof(ID2D1Factory1),
                &options,
                outGfx.d2dFactory.put_void());
        }
        if (SUCCEEDED(hr)) {
            hr = outGfx.d2dFactory->CreateDevice(
                outGfx.dxgiDevice.get(), outGfx.d2dDevice.put());
        }
        if (SUCCEEDED(hr)) {
            hr = outGfx.d2dDevice->CreateDeviceContext(
                D2D1_DEVICE_CONTEXT_OPTIONS_NONE, outGfx.d2dContext.put());
        }

        report.items.push_back(CheckItem{
            L"Direct2D 1.1",
            SUCCEEDED(hr)
                ? L"Factory, Device, dan DeviceContext siap"
                : (L"Gagal inisialisasi Direct2D (" + FormatHResult(hr) + L")"),
            SUCCEEDED(hr),
            true
        });
    }

    // 5. DirectComposition
    {
        HRESULT hr = outGfx.dxgiDevice ? S_OK : E_POINTER;
        if (SUCCEEDED(hr)) {
            hr = DCompositionCreateDevice(
                outGfx.dxgiDevice.get(),
                __uuidof(IDCompositionDevice),
                outGfx.dcompDevice.put_void());
        }

        report.items.push_back(CheckItem{
            L"DirectComposition",
            SUCCEEDED(hr)
                ? L"IDCompositionDevice siap digunakan"
                : (L"Gagal membuat IDCompositionDevice (" + FormatHResult(hr) + L")"),
            SUCCEEDED(hr),
            true
        });
    }

    // 6. Windows.Graphics.Capture & status metadata IsBorderRequired
    if (preferLowMemoryWarp) {
        report.items.push_back(CheckItem{
            L"Graphics Capture API",
            L"Mode hemat RAM — WGC dimuat on-demand saat fallback (PrintWindow primer)",
            true,
            false
        });
        report.items.push_back(CheckItem{
            L"WGC IsBorderRequired",
            L"Diperiksa on-demand saat fallback WGC digunakan",
            true,
            false
        });
    } else {
        try {
            const bool supported =
                winrt::Windows::Graphics::Capture::GraphicsCaptureSession::IsSupported();
            report.items.push_back(CheckItem{
                L"Graphics Capture API",
                supported
                    ? L"Windows.Graphics.Capture didukung oleh OS"
                    : L"IsSupported() mengembalikan false",
                supported,
                false
            });
        } catch (const winrt::hresult_error& ex) {
            report.items.push_back(CheckItem{
                L"Graphics Capture API",
                L"Error: " + std::wstring(ex.message().c_str()) + L" (" + FormatHResult(ex.code()) + L")",
                false,
                false
            });
        }

        try {
            const bool hasBorderProp =
                winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
                    L"Windows.Graphics.Capture.GraphicsCaptureSession",
                    L"IsBorderRequired");
            report.items.push_back(CheckItem{
                L"WGC IsBorderRequired",
                hasBorderProp
                    ? L"Properti tersedia (efek borderless di unpackaged .exe diuji di Fase 1)"
                    : L"Properti IsBorderRequired tidak tersedia di build ini",
                hasBorderProp,
                false
            });
        } catch (const winrt::hresult_error& ex) {
            report.items.push_back(CheckItem{
                L"WGC IsBorderRequired",
                L"Error cek metadata: " + FormatHResult(ex.code()),
                false,
                false
            });
        }
    }

    // 7. Deteksi Taskbar asli (hanya dibaca, TIDAK disembunyikan di Fase 0)
    {
        HWND trayHwnd = FindWindowW(L"Shell_TrayWnd", nullptr);
        report.items.push_back(CheckItem{
            L"Taskbar (Shell_TrayWnd)",
            trayHwnd
                ? (L"Terdeteksi (HWND " + FormatHResult(static_cast<HRESULT>(reinterpret_cast<ULONG_PTR>(trayHwnd))) + L") — tidak dimodifikasi")
                : L"Tidak ditemukan saat ini (Explorer mungkin tidak berjalan)",
            trayHwnd != nullptr,
            false
        });
    }

    report.allCriticalPassed = true;
    for (const auto& item : report.items) {
        if (item.critical && !item.passed) {
            report.allCriticalPassed = false;
            break;
        }
    }

    return report;
}

bool WriteDiagnosticsReportToFile(const DiagnosticsReport& report, const std::wstring& filePath) {
    std::ofstream file(std::filesystem::path(filePath), std::ios::out | std::ios::trunc | std::ios::binary);
    if (!file.is_open()) {
        return false;
    }

    std::wostringstream oss;
    oss << L"=== WinDock Fase 0 - Laporan Diagnostik ===\r\n";
    oss << L"Windows Version : " << report.windowsVersion << L"\r\n";
    oss << L"GPU Adapter     : " << report.gpuName << L"\r\n";
    oss << L"Critical Status : " << (report.allCriticalPassed ? L"LULUS" : L"GAGAL") << L"\r\n";
    oss << L"-------------------------------------------\r\n";

    for (const auto& item : report.items) {
        const wchar_t* tag = item.passed ? L"[PASS]" : (item.critical ? L"[FAIL]" : L"[WARN]");
        oss << tag << L" " << item.name << L": " << item.detail << L"\r\n";
    }

    const std::string utf8 = WideToUtf8(oss.str());
    file.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    return file.good();
}

std::wstring GetExecutableDirectory() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return L".";
        }
        if (length < buffer.size()) {
            buffer.resize(length);
            return std::filesystem::path(buffer).parent_path().wstring();
        }
        buffer.resize(buffer.size() * 2);
    }
}

} // namespace windock::core
