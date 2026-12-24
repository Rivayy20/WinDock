# WinDock v1.0 (Windows 11)

Aplikasi pribadi ringan ala macOS Dock untuk Windows 11, dibangun dengan **C++20, Win32 API, C++/WinRT, Direct2D 1.1, Windows.UI.Composition / DirectComposition, dan Direct3D 11.1**.

- **0 library pihak ketiga** — JSON memakai `Windows.Data.Json`, glassmorphism memakai `Windows.UI.Composition` (`HostBackdropBrush` + `GaussianBlur`), ikon memakai `IShellItemImageFactory` + WIC, Settings UI memakai native Win32 + Common Controls v6.
- Tanpa Electron, tanpa webview, tanpa DLL injection, tanpa wajib Administrator (`asInvoker`).
- Target performa idle: **RAM < 50 MB**, **CPU ~0%** (event-driven via `SetWinEventHook`, render hanya saat berubah/hover, auto-trim swapchain overlay setelah 15 detik diam).

## Fitur Versi 1.0

1. **Dock Glassmorphism & Tema** — 5 tema (`Liquid Glass`, `Clear Glass`, `Frosted Light`, `Frosted Dark`, `Solid Dark`), sudut membulat, 4 preset ukuran (32/38/48/58 px), dan mode Auto-Hide dengan *click-through* penuh.
2. **Pinned & Running Apps** — indikator titik ganda (`• •` untuk 2 jendela, `• • •` untuk 3+), jumlah jendela di tooltip, serta **Glassmorphic Window Preview Popup** (thumbnail, judul tab, klik fokus/restore, tombol `×` per jendela).
3. **Magnification & Bounce** — pembesaran halus berbasis kurva fokus saat hover dan fisika pantulan gravitasi saat meluncurkan aplikasi.
4. **Animasi Jendela (D3D11.1)** — *Genie* / *Scale* minimize & restore (`PrintWindow` primer + `WGC` fallback) dengan intersepsi `HTMINBUTTON` bebas kedip, *Scale + Fade* saat tutup jendela, dan *Pop-In* ringan saat buka jendela baru.
5. **Sembunyikan Taskbar & Watchdog Aman** — `windock-watchdog.exe` memulihkan taskbar asli & animasi Windows saat keluar normal, *End Task*, crash, shutdown, atau hotkey darurat **`Ctrl+Alt+Shift+R`**.
6. **Settings UI Native & Auto-Start** — jendela pengaturan live (ikon, zoom, radius, tema, auto-hide, preview, gaya animasi, auto-start via `HKCU\...\Run`, info RAM live, reset default).
7. **Otomatis Nonaktif saat Fullscreen** — menyembunyikan Dock dan melepas mouse hook saat bermain game/video fullscreen.

## Struktur Folder

```text
project-taskbar/
├─ CMakeLists.txt
├─ CMakePresets.json
├─ config/
│  └─ default_config.json      # Template konfigurasi default
├─ resources/
│  ├─ windock.manifest         # Manifest asInvoker + ComCtl32 v6 + Per-Monitor V2 DPI
│  └─ windock.rc               # Embed manifest ke executable
├─ scripts/
│  ├─ check-env.ps1            # Cek kesiapan MSVC, WinSDK, CMake, Ninja
│  └─ profile-windock.ps1      # Profiling RAM/CPU/Handles idle
└─ src/
   ├─ main.cpp                 # Entry point WinDock
   ├─ poc_genie_main.cpp       # PoC animasi minimize Genie (Fase 1)
   ├─ core/                    # Diagnostik D3D11/D2D/DComp/WGC
   ├─ capture/                 # PrintWindow (primer) & WGC (fallback)
   ├─ animation/               # GenieAnimator non-blocking (D3D11.1 state guard)
   ├─ dock/                    # DockWindow, DockTheme, PreviewPopup, IconLoader
   ├─ window_tracker/          # SetWinEventHook, filter UWP, deteksi fullscreen
   ├─ settings/                # JSON config, Auto-Start Registry, SettingsWindow UI
   ├─ taskbar/                 # TaskbarManager & TaskbarGuard
   └─ watchdog/                # Proses terpisah pemulih taskbar darurat
```

## Cara Build & Jalankan

```powershell
cd D:\produktivitas\Coding\project-taskbar
cmake --build --preset vs2022-release --target windock
.\build\vs2022-x64\Release\windock.exe
```

- `windock-watchdog.exe` otomatis ikut ter-build di sebelah `windock.exe`.
- Klik kanan Dock → **`Pengaturan WinDock...`** untuk membuka Settings UI (semua perubahan langsung diterapkan tanpa restart).
- Hotkey:
  - **`Ctrl+Alt+Shift+Q`** — keluar normal & pulihkan taskbar asli
  - **`Ctrl+Alt+Shift+R`** — hotkey darurat pemulih taskbar kapan saja
- Pemulihan manual bila diperlukan:
  ```powershell
  .\build\vs2022-x64\Release\windock-watchdog.exe --restore-now
  ```

## Profiling Performa Idle

Jalankan script ini saat `windock.exe` aktif dan kursor diam:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\profile-windock.ps1 -DurationSec 15
```
