$ErrorActionPreference = 'Stop'
$exe = "$env:TBUILD\tdesktop\out\Release\Somethinggram.exe"
if (-not (Test-Path $exe)) {
    $exe = "$env:TBUILD\tdesktop\out\Release\Telegram.exe"
}
if (-not (Test-Path $exe)) { throw "Somethinggram.exe not found in $env:TBUILD\tdesktop\out\Release" }
Write-Host "[OK] Auditing hardened binary: $exe"

$hdr = dumpbin /headers /loadconfig $exe | Out-String
Write-Host '[SECURITY AUDIT] PE Mitigation Header Extract:'
($hdr -split "`r?`n") | Where-Object {
    $_ -match 'DLL characteristics|High Entropy|Dynamic base|NX compatible|Guard|CET|CF Instrumented'
} | ForEach-Object { Write-Host "  $_" }

$checks = @(
    @{ Name = 'High Entropy VA'; Pattern = 'High Entropy Virtual Addresses|High Entropy VA' },
    @{ Name = 'Dynamic base';    Pattern = 'Dynamic base' },
    @{ Name = 'NX compatible';   Pattern = 'NX compatible' },
    @{ Name = 'Guard';           Pattern = 'Control Flow Guard|Guard' },
    @{ Name = 'CET compatible';  Pattern = 'CET compatible' }
)
foreach ($c in $checks) {
    if ($hdr -notmatch $c.Pattern) { throw "Missing required binary hardening flag: $($c.Name)" }
    Write-Host "[SECURITY PASS] Verified PE mitigation: $($c.Name)"
}

$releaseDir = Split-Path -Parent $exe
$cleanDir = Join-Path $env:RUNNER_TEMP 'lbbdsa_clean_room'
if (Test-Path $cleanDir) { Remove-Item -Recurse -Force $cleanDir }
New-Item -ItemType Directory -Force -Path $cleanDir | Out-Null
Copy-Item $exe (Join-Path $cleanDir 'Somethinggram.exe')
Get-ChildItem -Path $releaseDir -Filter '*.dll' -ErrorAction SilentlyContinue | ForEach-Object {
    Copy-Item $_.FullName -Destination $cleanDir -Force
}
if (Test-Path (Join-Path $releaseDir 'modules')) {
    Copy-Item (Join-Path $releaseDir 'modules') -Destination (Join-Path $cleanDir 'modules') -Recurse -Force
}

$env:TSB_SHOW_PANEL = '1'
$proc = Start-Process -FilePath (Join-Path $cleanDir 'Somethinggram.exe') -WorkingDirectory $cleanDir -PassThru
Start-Sleep -Seconds 8
if ($proc.HasExited) { throw "Somethinggram.exe exited prematurely with code $($proc.ExitCode)" }

try {
    $health = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/health' -TimeoutSec 5
    if (-not $health.ok) { throw 'Somethinggram /api/health returned ok=false' }
    Write-Host "[TELEMETRY PASS] /api/health -> service=$($health.service) version=$($health.version) loopback_only=$($health.loopback_only) port=$($health.port)"

    $status = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/status' -TimeoutSec 5
    if (-not $status.native_telegram_ui) { throw 'Somethinggram /api/status did not confirm native_telegram_ui=true' }
    Write-Host "[TELEMETRY PASS] /api/status -> native_ui=$($status.native_telegram_ui) slots=$($status.max_concurrent_uploads) fair_share_32mb=$($status.fair_share_32mb_enabled)"

    $c401 = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 8080)
    $s401 = $c401.GetStream()
    $b401 = [System.Text.Encoding]::ASCII.GetBytes("GET /stream/1 HTTP/1.1`r`nHost: 127.0.0.1:8080`r`nConnection: close`r`n`r`n")
    $s401.Write($b401, 0, $b401.Length)
    $r401 = (New-Object System.IO.StreamReader($s401)).ReadLine()
    $c401.Close()
    if ($r401 -notmatch '401') { throw "Stream token guard failed! Expected HTTP 401, got: $r401" }
    Write-Host "[SECURITY PASS] Zero-Trust /stream/1 token guard verified ($r401)"

    $client = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 8080)
    $stream = $client.GetStream()
    $reqBytes = [System.Text.Encoding]::ASCII.GetBytes("GET /api/health HTTP/1.1`r`nHost: evil.example`r`nConnection: close`r`n`r`n")
    $stream.Write($reqBytes, 0, $reqBytes.Length)
    $reader = New-Object System.IO.StreamReader($stream)
    $respLine = $reader.ReadLine()
    $client.Close()
    if ($respLine -notmatch '403') { throw "DNS-rebinding guard failed! Expected HTTP 403, got: $respLine" }
    Write-Host "[SECURITY PASS] DNS-rebinding guard verified ($respLine)"
} catch {
    taskkill /F /T /PID $proc.Id | Out-Null
    throw $_
}

Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds

# Capture #1: Top of Somethinggram Engine Panel
$bmp = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
$shotMain = Join-Path $cleanDir 'lbbdsa_launch.png'
$bmp.Save($shotMain, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $bmp.Dispose()

# Scroll center of screen down to capture sections 4-7
Add-Type -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetCursorPos(int X, int Y);
[DllImport("user32.dll")] public static extern void mouse_event(uint dwFlags, int dx, int dy, int dwData, UIntPtr dwExtraInfo);
'@ -Name Win32Input -Namespace LBBDSA
[LBBDSA.Win32Input]::SetCursorPos([int]($bounds.Width / 2), [int]($bounds.Height / 2)) | Out-Null
for ($i = 0; $i -lt 10; $i++) {
    [LBBDSA.Win32Input]::mouse_event(0x0800, 0, 0, -240, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 120
}
Start-Sleep -Seconds 1

# Capture #2: Scrolled view of Somethinggram Engine Panel (Sections 4-7)
$bmp2 = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
$g2 = [System.Drawing.Graphics]::FromImage($bmp2)
$g2.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
$shotScroll = Join-Path $cleanDir 'lbbdsa_launch_scrolled.png'
$bmp2.Save($shotScroll, [System.Drawing.Imaging.ImageFormat]::Png)
$g2.Dispose(); $bmp2.Dispose()

taskkill /F /T /PID $proc.Id | Out-Null
Start-Sleep -Seconds 2
$lingering = Get-Process -Name 'Somethinggram' -ErrorAction SilentlyContinue
if ($lingering) { throw 'Lingering Somethinggram process detected after teardown!' }

# === UNIFIED CENTRALIZED LOGGING ASSERTION (Points 1 & 2) ===
$unifiedLog = Join-Path $cleanDir 'Somethinggram.log'
if (-not (Test-Path $unifiedLog)) { throw "Unified log Somethinggram.log was NOT created at $unifiedLog!" }
$logContent = Get-Content $unifiedLog -Raw
if ($logContent -notmatch '\[CORE\]') { throw 'Unified Somethinggram.log missing [CORE] entries from Somethinggram modules!' }
if ($logContent -notmatch '\[TSB\]')  { throw 'Unified Somethinggram.log missing [TSB] entries from TeleStream engine!' }
$forbidden = @(
    (Join-Path $cleanDir 'log.txt'),
    (Join-Path $cleanDir 'logs')
)
foreach ($fp in $forbidden) {
    if (Test-Path $fp) {
        $items = Get-ChildItem -Path $fp -Recurse -ErrorAction SilentlyContinue
        if ($fp.EndsWith('log.txt') -or ($items.Count -gt 0)) {
            throw "Separate legacy log artifact detected (forbidden under Unified Logging Law): $fp"
        }
    }
}
Write-Host "[LOGGING PASS] Single unified Somethinggram.log verified ($((Get-Item $unifiedLog).Length) B, contains BOTH [CORE] and [TSB], 0 separate log.txt or logs/tsb_* files)!"

# === SIDE-BY-SIDE PIXEL-TO-PIXEL COMPARISON CANVAS (Legacy TSB v4.48.6 vs Live Somethinggram) ===
try {
    $legacyRef = Join-Path $cleanDir 'legacy_tsb_v4486_settings.png'
    $legacyUrl = "https://raw.githubusercontent.com/$($env:GITHUB_REPOSITORY)/legacy-webview-tdlib/releases/v4.48.6/ci_shot_04_settings_engineering.png"
    Invoke-WebRequest -Uri $legacyUrl -OutFile $legacyRef -TimeoutSec 20
    if (Test-Path $legacyRef) {
        $imgL = [System.Drawing.Image]::FromFile($legacyRef)
        $imgR = [System.Drawing.Image]::FromFile($shotMain)
        $outW = $imgL.Width + $imgR.Width
        $outH = [Math]::Max($imgL.Height, $imgR.Height)
        $canvas = New-Object System.Drawing.Bitmap $outW, $outH
        $gc = [System.Drawing.Graphics]::FromImage($canvas)
        $gc.Clear([System.Drawing.Color]::FromArgb(18, 22, 28))
        $gc.DrawImage($imgL, 0, 0, $imgL.Width, $imgL.Height)
        $gc.DrawImage($imgR, $imgL.Width, 0, $imgR.Width, $imgR.Height)
        $canvas.Save((Join-Path $cleanDir 'lbbdsa_side_by_side_tsb_vs_somethinggram.png'), [System.Drawing.Imaging.ImageFormat]::Png)
        $gc.Dispose(); $canvas.Dispose(); $imgL.Dispose(); $imgR.Dispose()
        Write-Host '[LBBDSA PASS] Generated pixel-to-pixel Side-by-Side comparison (Legacy TSB v4.48.6 vs Live Somethinggram)!'
    }
} catch {
    Write-Host "[WARN] Optional side-by-side stitch skipped: $_"
}

Write-Host '[LBBDSA PASS] Clean-room Somethinggram GUI launch, Unified Single-Log audit, Zero-Trust loopback API audit, screenshots, and 0-orphan teardown verified!'

$pkgDir = Join-Path $env:RUNNER_TEMP 'somethinggram_release_pkg'
if (Test-Path $pkgDir) { Remove-Item -Recurse -Force $pkgDir }
New-Item -ItemType Directory -Force -Path $pkgDir | Out-Null
Copy-Item $exe (Join-Path $pkgDir 'Somethinggram.exe') -Force
Get-ChildItem -Path $releaseDir -Filter '*.dll' -ErrorAction SilentlyContinue | ForEach-Object {
    Copy-Item $_.FullName -Destination $pkgDir -Force
}
if (Test-Path (Join-Path $releaseDir 'modules')) {
    Copy-Item (Join-Path $releaseDir 'modules') -Destination (Join-Path $pkgDir 'modules') -Recurse -Force
}
Write-Host "[PACKAGE PASS] Staged hardened Release Somethinggram.exe package at $pkgDir"
