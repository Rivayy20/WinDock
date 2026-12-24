param(
    [int]$DurationSec = 15,
    [int]$IntervalMs = 1000
)

$ErrorActionPreference = "Stop"

$dockProc = Get-Process -Name "windock" -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $dockProc) {
    Write-Host "[ERROR] Proses windock.exe belum berjalan." -ForegroundColor Red
    Write-Host "Jalankan dulu: .\build\vs2022-x64\Release\windock.exe" -ForegroundColor Yellow
    exit 1
}

$watchdogProc = Get-Process -Name "windock-watchdog" -ErrorAction SilentlyContinue | Select-Object -First 1
$cpuCount = [Environment]::ProcessorCount
$samples = [Math]::Max(2, [int](($DurationSec * 1000) / $IntervalMs))

Write-Host "=== WinDock v1.0 - Profiling Idle ($DurationSec detik) ===" -ForegroundColor Cyan
Write-Host "Biarkan kursor diam (tidak meng-hover Dock) selama pengukuran..."
Write-Host ""

$prevCpu = $dockProc.TotalProcessorTime.TotalSeconds
$prevTime = [DateTime]::UtcNow

$cpuList = @()
$privateList = @()
$wsList = @()
$lastHandles = 0
$lastThreads = 0

for ($i = 1; $i -le $samples; $i++) {
    Start-Sleep -Milliseconds $IntervalMs
    $dockProc.Refresh()
    if ($dockProc.HasExited) {
        Write-Host "[WARN] windock.exe berhenti di tengah pengukuran." -ForegroundColor Yellow
        break
    }

    $nowCpu = $dockProc.TotalProcessorTime.TotalSeconds
    $nowTime = [DateTime]::UtcNow
    $wallSec = ($nowTime - $prevTime).TotalSeconds
    $cpuPct = if ($wallSec -gt 0) { (($nowCpu - $prevCpu) / ($wallSec * $cpuCount)) * 100.0 } else { 0.0 }

    $prevCpu = $nowCpu
    $prevTime = $nowTime

    $privMb = $dockProc.PrivateMemorySize64 / 1MB
    $wsMb = $dockProc.WorkingSet64 / 1MB
    $lastHandles = $dockProc.HandleCount
    $lastThreads = $dockProc.Threads.Count

    $cpuList += $cpuPct
    $privateList += $privMb
    $wsList += $wsMb

    Write-Host ("[{0,2}/{1,2}] CPU: {2,5:F2}% | Private RAM: {3,5:F1} MB | Working Set: {4,5:F1} MB | Handles: {5}" -f `
        $i, $samples, $cpuPct, $privMb, $wsMb, $lastHandles)
}

if ($cpuList.Count -eq 0) {
    exit 1
}

$avgCpu = ($cpuList | Measure-Object -Average).Average
$peakCpu = ($cpuList | Measure-Object -Maximum).Maximum
$avgPriv = ($privateList | Measure-Object -Average).Average
$avgWs = ($wsList | Measure-Object -Average).Average

Write-Host ""
Write-Host "=== Ringkasan Hasil ===" -ForegroundColor Cyan
Write-Host ("windock.exe          | Avg CPU: {0:F2}% | Peak CPU: {1:F2}% | Avg Private: {2:F1} MB | Avg WS: {3:F1} MB | Threads: {4} | Handles: {5}" -f `
    $avgCpu, $peakCpu, $avgPriv, $avgWs, $lastThreads, $lastHandles)

if ($watchdogProc -and -not $watchdogProc.HasExited) {
    $watchdogProc.Refresh()
    $wdPriv = $watchdogProc.PrivateMemorySize64 / 1MB
    $wdWs = $watchdogProc.WorkingSet64 / 1MB
    Write-Host ("windock-watchdog.exe | Private: {0:F1} MB | WS: {1:F1} MB | Threads: {2} | Handles: {3}" -f `
        $wdPriv, $wdWs, $watchdogProc.Threads.Count, $watchdogProc.HandleCount)
}

Write-Host ""
$ramOk = $avgPriv -lt 50.0
$cpuOk = $avgCpu -lt 1.0

Write-Host ("Target RAM Private < 50 MB : {0} ({1:F1} MB)" -f $(if ($ramOk) { "PASS" } else { "WARN" }), $avgPriv) -ForegroundColor $(if ($ramOk) { "Green" } else { "Yellow" })
Write-Host ("Target CPU Idle    <  1%   : {0} ({1:F2}%)" -f $(if ($cpuOk) { "PASS" } else { "WARN" }), $avgCpu) -ForegroundColor $(if ($cpuOk) { "Green" } else { "Yellow" })
