#include "settings/settings_window.hpp"

#include <commctrl.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace windock::settings {
namespace {

constexpr wchar_t kSettingsClassName[] = L"WinDockSettingsWindow";
constexpr wchar_t kSettingsTitle[] = L"Pengaturan WinDock";

constexpr int kIdIconSizeSlider = 1001;
constexpr int kIdThemeCombo = 1002;
constexpr int kIdAutoHideCheck = 1003;
constexpr int kIdPreviewCheck = 1004;
constexpr int kIdStatusWidgetCheck = 1005;

constexpr int kIdMagEnableCheck = 1010;
constexpr int kIdMagScaleSlider = 1011;
constexpr int kIdMagRadiusSlider = 1012;

constexpr int kIdAnimEnableCheck = 1020;
constexpr int kIdAnimStyleCombo = 1021;
constexpr int kIdOpenCloseCheck = 1022;
constexpr int kIdAutoStartCheck = 1023;
constexpr int kIdLowMemoryCheck = 1024;

constexpr int kIdBtnRefreshStats = 1030;
constexpr int kIdBtnReset = 1031;
constexpr int kIdBtnOpenJson = 1032;
constexpr int kIdBtnClose = 1033;

struct ThemeOption {
    const wchar_t* id;
    const wchar_t* label;
};

constexpr ThemeOption kThemeOptions[] = {
    { L"liquid_glass",  L"Liquid Glass (Glassmorphism)" },
    { L"clear_glass",   L"Clear Glass (Ultra Bening)" },
    { L"frosted_light", L"Frosted Light (macOS Terang)" },
    { L"frosted_dark",  L"Frosted Dark (macOS Gelap)" },
    { L"solid_dark",    L"Solid Dark (Hemat GPU)" }
};

int ThemeIdToIndex(const std::wstring& id) {
    const std::wstring norm = NormalizeThemeId(id);
    for (std::size_t i = 0; i < std::size(kThemeOptions); ++i) {
        if (norm == kThemeOptions[i].id) {
            return static_cast<int>(i);
        }
    }
    return 0;
}

const wchar_t* IndexToThemeId(int idx) {
    if (idx >= 0 && idx < static_cast<int>(std::size(kThemeOptions))) {
        return kThemeOptions[idx].id;
    }
    return L"liquid_glass";
}

int ScalePx(int dip, UINT dpi) {
    return MulDiv(dip, static_cast<int>(dpi), 96);
}

void EnsureCommonControls() {
    static bool s_initialized = false;
    if (!s_initialized) {
        INITCOMMONCONTROLSEX icc{};
        icc.dwSize = sizeof(icc);
        icc.dwICC = ICC_STANDARD_CLASSES | ICC_BAR_CLASSES;
        InitCommonControlsEx(&icc);
        s_initialized = true;
    }
}

} // namespace

SettingsWindow::~SettingsWindow() {
    Shutdown();
}

void SettingsWindow::Show(
    HINSTANCE hInstance,
    HWND ownerHwnd,
    const DockConfig& currentConfig,
    std::function<void(const DockConfig&, bool immediateSave)> onConfigChanged,
    std::function<void()> onOpenJson,
    std::function<RuntimeStats()> onQueryStats) {
    m_hInstance = hInstance;
    m_config = currentConfig;
    m_onConfigChanged = std::move(onConfigChanged);
    m_onOpenJson = std::move(onOpenJson);
    m_onQueryStats = std::move(onQueryStats);

    if (IsOpen()) {
        SyncConfig(currentConfig);
        RefreshStatsLabel();
        if (IsIconic(m_hwnd)) {
            ShowWindow(m_hwnd, SW_RESTORE);
        }
        SetForegroundWindow(m_hwnd);
        return;
    }

    EnsureCommonControls();

    if (!m_classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = hInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        wc.lpszClassName = kSettingsClassName;
        if (!RegisterClassExW(&wc)) {
            if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
                return;
            }
        }
        m_classRegistered = true;
    }

    HMONITOR monitor = ownerHwnd
        ? MonitorFromWindow(ownerHwnd, MONITOR_DEFAULTTOPRIMARY)
        : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(monitor, &mi);

    m_dpi = GetDpiForSystem();
    if (ownerHwnd) {
        const UINT ownerDpi = GetDpiForWindow(ownerHwnd);
        if (ownerDpi > 0) {
            m_dpi = ownerDpi;
        }
    }

    const int clientW = ScalePx(488, m_dpi);
    const int clientH = ScalePx(578, m_dpi);
    constexpr DWORD kStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

    RECT wr{ 0, 0, clientW, clientH };
    AdjustWindowRectExForDpi(&wr, kStyle, FALSE, 0, m_dpi);
    const int winW = wr.right - wr.left;
    const int winH = wr.bottom - wr.top;

    const int workW = mi.rcWork.right - mi.rcWork.left;
    const int workH = mi.rcWork.bottom - mi.rcWork.top;
    const int posX = mi.rcWork.left + (workW - winW) / 2;
    const int posY = mi.rcWork.top + (workH - winH) / 2;

    m_hwnd = CreateWindowExW(
        0,
        kSettingsClassName,
        kSettingsTitle,
        kStyle,
        posX,
        posY,
        winW,
        winH,
        nullptr,
        nullptr,
        hInstance,
        this);
    if (!m_hwnd) {
        return;
    }

    // Sudut membulat native Windows 11.
    const DWM_WINDOW_CORNER_PREFERENCE cornerPref = DWMWCP_ROUND;
    DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    ShowWindow(m_hwnd, SW_SHOW);
    UpdateWindow(m_hwnd);
    SetForegroundWindow(m_hwnd);
}

void SettingsWindow::SyncConfig(const DockConfig& config) {
    m_config = config;
    if (IsOpen()) {
        PopulateControlsFromConfig(m_config);
        RefreshStatsLabel();
    }
}

void SettingsWindow::Shutdown() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;

    if (m_font) {
        DeleteObject(m_font);
        m_font = nullptr;
    }
    if (m_boldFont) {
        DeleteObject(m_boldFont);
        m_boldFont = nullptr;
    }
    if (m_classRegistered && m_hInstance) {
        UnregisterClassW(kSettingsClassName, m_hInstance);
        m_classRegistered = false;
    }
}

void SettingsWindow::BuildControls() {
    const int fontH = -MulDiv(9, static_cast<int>(m_dpi), 72);
    const int boldH = -MulDiv(9, static_cast<int>(m_dpi), 72);
    m_font = CreateFontW(
        fontH, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    m_boldFont = CreateFontW(
        boldH, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    auto sx = [&](int v) { return ScalePx(v, m_dpi); };

    auto makeLabel = [&](const wchar_t* text, int x, int y, int w, int h, bool bold = false) {
        HWND ctrl = CreateWindowExW(
            0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
            sx(x), sx(y), sx(w), sx(h), m_hwnd, nullptr, m_hInstance, nullptr);
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? m_boldFont : m_font), TRUE);
        return ctrl;
    };

    auto makeGroup = [&](const wchar_t* text, int x, int y, int w, int h) {
        HWND ctrl = CreateWindowExW(
            0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            sx(x), sx(y), sx(w), sx(h), m_hwnd, nullptr, m_hInstance, nullptr);
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(m_boldFont), TRUE);
        return ctrl;
    };

    auto makeCheck = [&](int id, const wchar_t* text, int x, int y, int w, int h) {
        HWND ctrl = CreateWindowExW(
            0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            sx(x), sx(y), sx(w), sx(h), m_hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), m_hInstance, nullptr);
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), TRUE);
        return ctrl;
    };

    auto makeSlider = [&](int id, int x, int y, int w, int h, int minVal, int maxVal) {
        HWND ctrl = CreateWindowExW(
            0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            sx(x), sx(y), sx(w), sx(h), m_hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), m_hInstance, nullptr);
        SendMessageW(ctrl, TBM_SETRANGE, TRUE, MAKELPARAM(minVal, maxVal));
        SendMessageW(ctrl, TBM_SETPAGESIZE, 0, 4);
        return ctrl;
    };

    auto makeCombo = [&](int id, int x, int y, int w, int h) {
        HWND ctrl = CreateWindowExW(
            0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
            sx(x), sx(y), sx(w), sx(h), m_hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), m_hInstance, nullptr);
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), TRUE);
        return ctrl;
    };

    auto makeButton = [&](int id, const wchar_t* text, int x, int y, int w, int h) {
        HWND ctrl = CreateWindowExW(
            0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            sx(x), sx(y), sx(w), sx(h), m_hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), m_hInstance, nullptr);
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), TRUE);
        return ctrl;
    };

    // Grup 1: Tampilan & Dock
    makeGroup(L"Tampilan & Dock", 16, 12, 456, 172);
    makeLabel(L"Ukuran Ikon", 32, 38, 120, 20);
    m_iconSizeSlider = makeSlider(kIdIconSizeSlider, 154, 34, 232, 26, 24, 72);
    m_iconSizeValue = makeLabel(L"48 px", 394, 38, 62, 20);

    makeLabel(L"Tema Dock", 32, 71, 120, 20);
    m_themeCombo = makeCombo(kIdThemeCombo, 154, 67, 294, 180);
    for (const auto& opt : kThemeOptions) {
        SendMessageW(m_themeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(opt.label));
    }

    m_autoHideCheck = makeCheck(kIdAutoHideCheck, L"Auto-Hide Dock saat kursor menjauh", 32, 102, 400, 22);
    m_previewCheck = makeCheck(kIdPreviewCheck, L"Tampilkan preview jendela saat hover ikon", 32, 128, 400, 22);
    m_statusWidgetCheck = makeCheck(kIdStatusWidgetCheck, L"Tampilkan jam, tanggal & baterai di pojok kanan bawah", 32, 154, 420, 22);

    // Grup 2: Magnification (Zoom Hover)
    makeGroup(L"Magnification (Zoom saat Hover)", 16, 194, 456, 114);
    m_magEnableCheck = makeCheck(kIdMagEnableCheck, L"Aktifkan efek pembesaran ikon saat kursor mendekat", 32, 218, 420, 22);

    makeLabel(L"Tingkat Zoom", 32, 248, 120, 20);
    m_magScaleSlider = makeSlider(kIdMagScaleSlider, 154, 244, 232, 26, 100, 200);
    m_magScaleValue = makeLabel(L"1.60x", 394, 248, 62, 20);

    makeLabel(L"Radius Efek", 32, 276, 120, 20);
    m_magRadiusSlider = makeSlider(kIdMagRadiusSlider, 154, 272, 232, 26, 70, 220);
    m_magRadiusValue = makeLabel(L"115 px", 394, 276, 62, 20);

    // Grup 3: Animasi & Sistem
    makeGroup(L"Animasi & Sistem", 16, 318, 456, 158);
    m_animEnableCheck = makeCheck(kIdAnimEnableCheck, L"Aktifkan animasi jendela (matikan sementara animasi Windows)", 32, 342, 420, 22);

    makeLabel(L"Gaya Minimize", 32, 373, 120, 20);
    m_animStyleCombo = makeCombo(kIdAnimStyleCombo, 154, 369, 294, 120);
    SendMessageW(m_animStyleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Genie (ala macOS)"));
    SendMessageW(m_animStyleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Scale (Ringkas & Cepat)"));

    m_openCloseCheck = makeCheck(kIdOpenCloseCheck, L"Animasi buka & tutup jendela", 32, 402, 400, 22);
    m_autoStartCheck = makeCheck(kIdAutoStartCheck, L"Jalankan otomatis saat Windows menyala (Auto-Start)", 32, 426, 420, 22);
    m_lowMemoryCheck = makeCheck(kIdLowMemoryCheck, L"Mode Hemat RAM (WARP Renderer — berlaku setelah restart)", 32, 450, 424, 22);

    // Grup 4: Diagnostik & Info Pemulihan
    makeGroup(L"Info Performa & Pemulihan Taskbar", 16, 484, 456, 48);
    m_statsLabel = makeLabel(L"Membaca statistik...", 30, 504, 430, 22);

    // Baris tombol aksi
    m_btnRefreshStats = makeButton(kIdBtnRefreshStats, L"Refresh Info", 16, 542, 98, 28);
    m_btnReset = makeButton(kIdBtnReset, L"Reset Default", 122, 542, 108, 28);
    m_btnOpenJson = makeButton(kIdBtnOpenJson, L"Buka JSON", 238, 542, 96, 28);
    m_btnClose = makeButton(kIdBtnClose, L"Tutup", 376, 542, 96, 28);

    PopulateControlsFromConfig(m_config);
    RefreshStatsLabel();
}

void SettingsWindow::PopulateControlsFromConfig(const DockConfig& cfg) {
    m_suppressEvents = true;

    const int iconPos = std::clamp(cfg.iconSize, 24, 72);
    SendMessageW(m_iconSizeSlider, TBM_SETPOS, TRUE, iconPos);
    SendMessageW(m_themeCombo, CB_SETCURSEL, ThemeIdToIndex(cfg.theme), 0);
    SendMessageW(m_autoHideCheck, BM_SETCHECK, cfg.autoHide ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(m_previewCheck, BM_SETCHECK, cfg.windowPreviewEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(m_statusWidgetCheck, BM_SETCHECK, cfg.statusWidgetEnabled ? BST_CHECKED : BST_UNCHECKED, 0);

    SendMessageW(m_magEnableCheck, BM_SETCHECK, cfg.magnificationEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    const int scalePos = std::clamp(static_cast<int>(std::lround(cfg.magnificationScale * 100.0f)), 100, 200);
    const int radPos = std::clamp(static_cast<int>(std::lround(cfg.magnificationRadius)), 70, 220);
    SendMessageW(m_magScaleSlider, TBM_SETPOS, TRUE, scalePos);
    SendMessageW(m_magRadiusSlider, TBM_SETPOS, TRUE, radPos);

    SendMessageW(m_animEnableCheck, BM_SETCHECK, cfg.animationsEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    const bool isScale = (NormalizeAnimationStyle(cfg.minimizeAnimationStyle) == L"scale");
    SendMessageW(m_animStyleCombo, CB_SETCURSEL, isScale ? 1 : 0, 0);
    SendMessageW(m_openCloseCheck, BM_SETCHECK, cfg.openCloseAnimationsEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(m_autoStartCheck, BM_SETCHECK, cfg.autoStart ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(m_lowMemoryCheck, BM_SETCHECK, cfg.lowMemoryRenderer ? BST_CHECKED : BST_UNCHECKED, 0);

    UpdateValueLabels();
    UpdateMagnificationControlsEnabled();

    m_suppressEvents = false;
}

void SettingsWindow::UpdateValueLabels() {
    if (m_iconSizeValue) {
        const std::wstring txt = std::to_wstring(m_config.iconSize) + L" px";
        SetWindowTextW(m_iconSizeValue, txt.c_str());
    }
    if (m_magScaleValue) {
        std::wostringstream oss;
        oss << std::fixed << std::setprecision(2) << m_config.magnificationScale << L"x";
        SetWindowTextW(m_magScaleValue, oss.str().c_str());
    }
    if (m_magRadiusValue) {
        const std::wstring txt = std::to_wstring(static_cast<int>(std::lround(m_config.magnificationRadius))) + L" px";
        SetWindowTextW(m_magRadiusValue, txt.c_str());
    }
}

void SettingsWindow::UpdateMagnificationControlsEnabled() {
    const BOOL magOn = m_config.magnificationEnabled ? TRUE : FALSE;
    EnableWindow(m_magScaleSlider, magOn);
    EnableWindow(m_magScaleValue, magOn);
    EnableWindow(m_magRadiusSlider, magOn);
    EnableWindow(m_magRadiusValue, magOn);

    const BOOL animOn = m_config.animationsEnabled ? TRUE : FALSE;
    EnableWindow(m_animStyleCombo, animOn);
    EnableWindow(m_openCloseCheck, animOn);
}

void SettingsWindow::RefreshStatsLabel() {
    if (!m_statsLabel) {
        return;
    }
    if (!m_onQueryStats) {
        SetWindowTextW(m_statsLabel, L"Hotkey darurat pemulih taskbar: Ctrl+Alt+Shift+R");
        return;
    }
    const RuntimeStats st = m_onQueryStats();
    std::wostringstream oss;
    oss << L"RAM Private: " << std::fixed << std::setprecision(1) << st.privateMb << L" MB"
        << L"  |  Working Set: " << st.workingSetMb << L" MB"
        << L"  |  Cache: " << st.cachedSnapshots
        << L"  |  Darurat: Ctrl+Alt+Shift+R";
    SetWindowTextW(m_statsLabel, oss.str().c_str());
}

void SettingsWindow::EmitConfigChange(bool immediateSave) {
    if (m_suppressEvents) {
        return;
    }
    UpdateValueLabels();
    UpdateMagnificationControlsEnabled();
    if (m_onConfigChanged) {
        m_onConfigChanged(m_config, immediateSave);
    }
}

LRESULT CALLBACK SettingsWindow::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) {
            self->m_hwnd = hwnd;
        }
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        BuildControls();
        return 0;

    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkColor(hdc, GetSysColor(COLOR_WINDOW));
        SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }

    case WM_HSCROLL: {
        if (m_suppressEvents) {
            return 0;
        }
        HWND src = reinterpret_cast<HWND>(lParam);
        const bool finished = (LOWORD(wParam) == TB_ENDTRACK);
        if (src == m_iconSizeSlider) {
            m_config.iconSize = static_cast<int>(SendMessageW(m_iconSizeSlider, TBM_GETPOS, 0, 0));
            EmitConfigChange(finished);
        } else if (src == m_magScaleSlider) {
            const int raw = static_cast<int>(SendMessageW(m_magScaleSlider, TBM_GETPOS, 0, 0));
            m_config.magnificationScale = static_cast<float>(raw) / 100.0f;
            EmitConfigChange(finished);
        } else if (src == m_magRadiusSlider) {
            const int raw = static_cast<int>(SendMessageW(m_magRadiusSlider, TBM_GETPOS, 0, 0));
            m_config.magnificationRadius = static_cast<float>(raw);
            EmitConfigChange(finished);
        }
        return 0;
    }

    case WM_COMMAND: {
        if (m_suppressEvents) {
            return 0;
        }
        const int id = LOWORD(wParam);
        const int notify = HIWORD(wParam);

        switch (id) {
        case kIdThemeCombo:
            if (notify == CBN_SELCHANGE) {
                const int sel = static_cast<int>(SendMessageW(m_themeCombo, CB_GETCURSEL, 0, 0));
                m_config.theme = IndexToThemeId(sel);
                EmitConfigChange(true);
            }
            return 0;

        case kIdAnimStyleCombo:
            if (notify == CBN_SELCHANGE) {
                const int sel = static_cast<int>(SendMessageW(m_animStyleCombo, CB_GETCURSEL, 0, 0));
                m_config.minimizeAnimationStyle = (sel == 1) ? L"scale" : L"genie";
                EmitConfigChange(true);
            }
            return 0;

        case kIdAutoHideCheck:
            if (notify == BN_CLICKED) {
                m_config.autoHide = (SendMessageW(m_autoHideCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                EmitConfigChange(true);
            }
            return 0;

        case kIdPreviewCheck:
            if (notify == BN_CLICKED) {
                m_config.windowPreviewEnabled = (SendMessageW(m_previewCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                EmitConfigChange(true);
            }
            return 0;

        case kIdStatusWidgetCheck:
            if (notify == BN_CLICKED) {
                m_config.statusWidgetEnabled = (SendMessageW(m_statusWidgetCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                EmitConfigChange(true);
            }
            return 0;

        case kIdMagEnableCheck:
            if (notify == BN_CLICKED) {
                m_config.magnificationEnabled = (SendMessageW(m_magEnableCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                EmitConfigChange(true);
            }
            return 0;

        case kIdAnimEnableCheck:
            if (notify == BN_CLICKED) {
                m_config.animationsEnabled = (SendMessageW(m_animEnableCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                EmitConfigChange(true);
            }
            return 0;

        case kIdOpenCloseCheck:
            if (notify == BN_CLICKED) {
                m_config.openCloseAnimationsEnabled = (SendMessageW(m_openCloseCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                EmitConfigChange(true);
            }
            return 0;

        case kIdAutoStartCheck:
            if (notify == BN_CLICKED) {
                m_config.autoStart = (SendMessageW(m_autoStartCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                EmitConfigChange(true);
            }
            return 0;

        case kIdLowMemoryCheck:
            if (notify == BN_CLICKED) {
                m_config.lowMemoryRenderer = (SendMessageW(m_lowMemoryCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                EmitConfigChange(true);
            }
            return 0;

        case kIdBtnRefreshStats:
            RefreshStatsLabel();
            return 0;

        case kIdBtnReset: {
            DockConfig def = CreateDefaultConfig();
            def.pinnedApps = m_config.pinnedApps; // Pertahankan daftar aplikasi yang sudah di-pin user.
            m_config = def;
            PopulateControlsFromConfig(m_config);
            EmitConfigChange(true);
            RefreshStatsLabel();
            return 0;
        }

        case kIdBtnOpenJson:
            if (m_onOpenJson) {
                m_onOpenJson();
            }
            return 0;

        case kIdBtnClose:
            DestroyWindow(m_hwnd);
            return 0;

        default:
            break;
        }
        break;
    }

    case WM_CLOSE:
        DestroyWindow(m_hwnd);
        return 0;

    case WM_DESTROY:
        m_iconSizeSlider = nullptr;
        m_iconSizeValue = nullptr;
        m_themeCombo = nullptr;
        m_autoHideCheck = nullptr;
        m_previewCheck = nullptr;
        m_statusWidgetCheck = nullptr;
        m_magEnableCheck = nullptr;
        m_magScaleSlider = nullptr;
        m_magScaleValue = nullptr;
        m_magRadiusSlider = nullptr;
        m_magRadiusValue = nullptr;
        m_animEnableCheck = nullptr;
        m_animStyleCombo = nullptr;
        m_openCloseCheck = nullptr;
        m_autoStartCheck = nullptr;
        m_lowMemoryCheck = nullptr;
        m_statsLabel = nullptr;
        m_btnRefreshStats = nullptr;
        m_btnReset = nullptr;
        m_btnOpenJson = nullptr;
        m_btnClose = nullptr;
        if (m_font) {
            DeleteObject(m_font);
            m_font = nullptr;
        }
        if (m_boldFont) {
            DeleteObject(m_boldFont);
            m_boldFont = nullptr;
        }
        m_hwnd = nullptr;
        return 0;

    default:
        break;
    }

    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

} // namespace windock::settings
