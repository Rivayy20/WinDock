cmake_minimum_required(VERSION 3.24)
project(WinDock VERSION 1.0.0 LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "WinDock hanya mendukung sistem operasi Windows 11.")
endif()

if(NOT MSVC)
    message(WARNING "WinDock dirancang dan diuji dengan compiler MSVC (Visual Studio Build Tools 2022).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Proses terpisah super ringan pemulih taskbar darurat (Fase 4)
add_executable(windock-watchdog WIN32
    src/watchdog/watchdog_main.cpp
    src/taskbar/taskbar_manager.cpp
    src/taskbar/taskbar_manager.hpp
    resources/windock.rc
)

target_include_directories(windock-watchdog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(windock-watchdog PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    target_compile_options(windock-watchdog PRIVATE
        /W4
        /permissive-
        /utf-8
        /EHsc
    )

    target_link_options(windock-watchdog PRIVATE
        /MANIFEST:NO
    )
endif()

target_link_libraries(windock-watchdog PRIVATE
    user32
    shell32
)

# Target utama v1.0: WinDock (Dock + Preview + Animations + Settings UI + Auto-Start + Watchdog)
add_executable(windock WIN32
    src/main.cpp
    src/core/diagnostics.cpp
    src/core/diagnostics.hpp
    src/settings/config.cpp
    src/settings/config.hpp
    src/settings/autostart.cpp
    src/settings/autostart.hpp
    src/settings/settings_window.cpp
    src/settings/settings_window.hpp
    src/taskbar/taskbar_manager.cpp
    src/taskbar/taskbar_manager.hpp
    src/window_tracker/window_tracker.cpp
    src/window_tracker/window_tracker.hpp
    src/capture/window_capture.cpp
    src/capture/window_capture.hpp
    src/animation/genie_animator.cpp
    src/animation/genie_animator.hpp
    src/dock/icon_loader.cpp
    src/dock/icon_loader.hpp
    src/dock/dock_theme.hpp
    src/dock/preview_popup.cpp
    src/dock/preview_popup.hpp
    src/dock/status_widget.cpp
    src/dock/status_widget.hpp
    src/dock/dock_window.cpp
    src/dock/dock_window.hpp
    resources/windock.rc
)

# Pastikan windock-watchdog.exe selalu ikut ter-build bersama windock.exe
add_dependencies(windock windock-watchdog)

target_include_directories(windock PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(windock PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    # Catatan: JANGAN gunakan /await karena bentrok dengan standar /std:c++20 (coroutines bawaan).
    target_compile_options(windock PRIVATE
        /W4
        /permissive-
        /utf-8
        /EHsc
    )

    # Manifest sudah di-embed lewat resources/windock.rc agar deterministik di VS & Ninja
    target_link_options(windock PRIVATE
        /MANIFEST:NO
    )
endif()

target_link_libraries(windock PRIVATE
    user32
    gdi32
    shell32
    ole32
    comctl32
    psapi
    windowscodecs
    dwmapi
    d3d11
    dxgi
    dxguid
    d2d1
    dwrite
    dcomp
    advapi32
    CoreMessaging
    windowsapp
)

# Salin default_config.json ke folder output binary setelah build
add_custom_command(TARGET windock POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:windock>/config"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/config/default_config.json"
        "$<TARGET_FILE_DIR:windock>/config/default_config.json"
    COMMENT "Menyalin default_config.json ke folder output"
)

# Target Fase 1: PoC Animasi Minimize Genie (WGC / PrintWindow + D3D11 + DirectComposition)
add_executable(poc_genie WIN32
    src/poc_genie_main.cpp
    src/core/diagnostics.cpp
    src/core/diagnostics.hpp
    src/capture/window_capture.cpp
    src/capture/window_capture.hpp
    src/animation/genie_animator.cpp
    src/animation/genie_animator.hpp
    resources/windock.rc
)

target_include_directories(poc_genie PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(poc_genie PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    target_compile_options(poc_genie PRIVATE
        /W4
        /permissive-
        /utf-8
        /EHsc
    )

    target_link_options(poc_genie PRIVATE
        /MANIFEST:NO
    )
endif()

target_link_libraries(poc_genie PRIVATE
    user32
    gdi32
    shell32
    dwmapi
    d3d11
    dxgi
    d2d1
    dwrite
    dcomp
    advapi32
    windowsapp
)
