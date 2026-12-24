#Requires -Version 5.1
<#
.SYNOPSIS
    Mengecek kesiapan environment build WinDock (C++20, MSVC, Windows 11 SDK, CMake, Ninja).
#>

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Write-Check {
    param(
        [string]$Status,
        [string]$Label,
        [string]$Detail
    )
    $color = 'White'
    if ($Status -eq 'OK') {
        $color = 'Green'
    } elseif ($Status -eq 'PERLU INSTALL') {
        $color = 'Red'
    } elseif ($Status -eq 'INFO') {
        $color = 'Yellow'
    }
    Write-Host ("[{0,-13}] {1}: {2}" -f $Status, $Label, $Detail) -ForegroundColor $color
}

Write-Host "=== WinDock - Cek Environment Fase 0 ===" -ForegroundColor Cyan
Write-Host ""

$missingRequired = @()

# 1. Cek versi Windows (minimal Build 22000 untuk Windows 11)
$osVersion = [System.Environment]::OSVersion.Version
$osBuild = $osVersion.Build
if ($osBuild -ge 22000) {
    Write-Check -Status 'OK' -Label 'Sistem Operasi' -Detail "Windows 11 (Build $osBuild)"
} else {
    Write-Check -Status 'INFO' -Label 'Sistem Operasi' -Detail "Windows Build $osBuild (target utama adalah Windows 11 >= 22000)"
}

# 2. Cek Visual Studio / Build Tools 2022 + MSVC x64 via vswhere
$vsInstallPath = $null
$vswherePath = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path $vswherePath) {
    $vsFound = & $vswherePath -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
    if ($vsFound) {
        $vsInstallPath = ($vsFound | Select-Object -First 1).Trim()
    }
}

if ($vsInstallPath) {
    Write-Check -Status 'OK' -Label 'MSVC Build Tools' -Detail $vsInstallPath
} else {
    Write-Check -Status 'PERLU INSTALL' -Label 'MSVC Build Tools' -Detail 'Visual Studio 2022 / Build Tools dengan workload C++ belum ditemukan'
    $missingRequired += 'Microsoft.VisualStudio.2022.BuildTools'
}

# 3. Cek Windows 10/11 SDK & header C++/WinRT Windows.Graphics.Capture.h
$sdkIncludeRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Include'
$latestSdk = $null
$hasWgcHeader = $false
if (Test-Path $sdkIncludeRoot) {
    $sdkDirs = Get-ChildItem -Path $sdkIncludeRoot -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^10\.0\.\d+\.\d+$' } |
        Sort-Object { [version]$_.Name } -Descending
    if ($sdkDirs) {
        $latestSdk = $sdkDirs | Select-Object -First 1
        $wgcHeaderPath = Join-Path $latestSdk.FullName 'cppwinrt\winrt\Windows.Graphics.Capture.h'
        $hasWgcHeader = Test-Path $wgcHeaderPath
    }
}

if ($latestSdk -and $hasWgcHeader) {
    Write-Check -Status 'OK' -Label 'Windows SDK + WGC' -Detail "Versi $($latestSdk.Name) (header Windows.Graphics.Capture.h tersedia)"
} elseif ($latestSdk) {
    Write-Check -Status 'PERLU INSTALL' -Label 'Windows SDK + WGC' -Detail "Versi $($latestSdk.Name) ditemukan, tetapi cppwinrt\winrt\Windows.Graphics.Capture.h tidak ada"
    $missingRequired += 'WindowsSDK-CppWinRT'
} else {
    Write-Check -Status 'PERLU INSTALL' -Label 'Windows SDK + WGC' -Detail 'Windows Kits\10\Include belum ditemukan'
    $missingRequired += 'WindowsSDK'
}

# 4. Cek CMake (PATH, Program Files, atau bundel Visual Studio)
$cmakePath = $null
$cmakeCmd = Get-Command cmake -ErrorAction SilentlyContinue
if ($cmakeCmd) {
    $cmakePath = $cmakeCmd.Source
}
if (-not $cmakePath) {
    $stdCmake = Join-Path $env:ProgramFiles 'CMake\bin\cmake.exe'
    if (Test-Path $stdCmake) {
        $cmakePath = $stdCmake
    }
}
if (-not $cmakePath -and $vsInstallPath) {
    $vsCmake = Join-Path $vsInstallPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    if (Test-Path $vsCmake) {
        $cmakePath = $vsCmake
    }
}

if ($cmakePath) {
    $cmakeVerLine = (& $cmakePath --version 2>$null | Select-Object -First 1)
    Write-Check -Status 'OK' -Label 'CMake' -Detail "$cmakeVerLine ($cmakePath)"
} else {
    Write-Check -Status 'PERLU INSTALL' -Label 'CMake' -Detail 'cmake.exe belum ditemukan'
    $missingRequired += 'Kitware.CMake'
}

# 5. Cek Ninja (opsional, untuk build cepat)
$ninjaPath = $null
$ninjaCmd = Get-Command ninja -ErrorAction SilentlyContinue
if ($ninjaCmd) {
    $ninjaPath = $ninjaCmd.Source
}
if (-not $ninjaPath -and $vsInstallPath) {
    $vsNinja = Join-Path $vsInstallPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
    if (Test-Path $vsNinja) {
        $ninjaPath = $vsNinja
    }
}

if ($ninjaPath) {
    Write-Check -Status 'OK' -Label 'Ninja (opsional)' -Detail $ninjaPath
} else {
    Write-Check -Status 'INFO' -Label 'Ninja (opsional)' -Detail 'Belum ditemukan (boleh dilewati jika memakai preset vs2022-x64)'
}

# 6. Cek git (opsional)
$gitCmd = Get-Command git -ErrorAction SilentlyContinue
if ($gitCmd) {
    Write-Check -Status 'OK' -Label 'Git (opsional)' -Detail $gitCmd.Source
} else {
    Write-Check -Status 'INFO' -Label 'Git (opsional)' -Detail 'Tidak ditemukan'
}

Write-Host ""
if ($missingRequired.Count -eq 0) {
    Write-Host "Semua kebutuhan wajib sudah siap! Kamu bisa langsung configure & build Fase 0." -ForegroundColor Green
    exit 0
} else {
    Write-Host "Beberapa tools wajib belum terpasang. Jalankan perintah berikut di PowerShell:" -ForegroundColor Yellow
    Write-Host ""
    if ($missingRequired -contains 'Microsoft.VisualStudio.2022.BuildTools' -or
        $missingRequired -contains 'WindowsSDK' -or
        $missingRequired -contains 'WindowsSDK-CppWinRT') {
        Write-Host '  winget install --id Microsoft.VisualStudio.2022.BuildTools --override "--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"' -ForegroundColor Cyan
    }
    if ($missingRequired -contains 'Kitware.CMake') {
        Write-Host '  winget install --id Kitware.CMake' -ForegroundColor Cyan
    }
    Write-Host ""
    Write-Host "Setelah instalasi selesai, tutup lalu buka ulang terminal, kemudian jalankan ulang skrip ini." -ForegroundColor Yellow
    exit 1
}
