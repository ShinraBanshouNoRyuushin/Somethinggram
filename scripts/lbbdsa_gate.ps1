$ErrorActionPreference = 'Stop'
$exe = "$env:TBUILD\tdesktop\out\Release\Telegram.exe"
if (-not (Test-Path $exe)) { throw "Telegram.exe not found at $exe" }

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
New-Item -ItemType Directory -Force -Path $cleanDir | Out-Null
Copy-Item $exe (Join-Path $cleanDir 'TeleStreamClient.exe')
Get-ChildItem -Path $releaseDir -Filter '*.dll' -ErrorAction SilentlyContinue | ForEach-Object {
    Copy-Item $_.FullName -Destination $cleanDir -Force
}
if (Test-Path (Join-Path $releaseDir 'modules')) {
    Copy-Item (Join-Path $releaseDir 'modules') -Destination (Join-Path $cleanDir 'modules') -Recurse -Force
}

# Launch with TSB_SHOW_PANEL=1 so LBBDSA captures Telegram Desktop with native Settings::ShowTeleStreamBox rendered INSIDE Telegram's window
$env:TSB_SHOW_PANEL = '1'
$proc = Start-Process -FilePath (Join-Path $cleanDir 'TeleStreamClient.exe') -WorkingDirectory $cleanDir -PassThru
Start-Sleep -Seconds 8
if ($proc.HasExited) { throw "TeleStreamClient.exe exited prematurely with code $($proc.ExitCode)" }

# Programmatic Zero-Trust Loopback API & DNS-Rebinding Security Verification
try {
    $health = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/health' -TimeoutSec 5
    if (-not $health.ok) { throw 'TeleStream /api/health returned ok=false' }
    Write-Host "[TELEMETRY PASS] /api/health -> service=$($health.service) version=$($health.version) loopback_only=$($health.loopback_only) port=$($health.port)"

    $status = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/status' -TimeoutSec 5
    if (-not $status.native_telegram_ui) { throw 'TeleStream /api/status did not confirm native_telegram_ui=true' }
    Write-Host "[TELEMETRY PASS] /api/status -> native_telegram_ui=$($status.native_telegram_ui) slots=$($status.max_concurrent_uploads) fair_share_32mb=$($status.fair_share_32mb_enabled)"

    # Verify Zero-Trust token enforcement on /stream/1 (missing token MUST return HTTP 401)
    $c401 = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 8080)
    $s401 = $c401.GetStream()
    $b401 = [System.Text.Encoding]::ASCII.GetBytes("GET /stream/1 HTTP/1.1`r`nHost: 127.0.0.1:8080`r`nConnection: close`r`n`r`n")
    $s401.Write($b401, 0, $b401.Length)
    $r401 = (New-Object System.IO.StreamReader($s401)).ReadLine()
    $c401.Close()
    if ($r401 -notmatch '401') { throw "Stream token guard failed! Expected HTTP 401, got: $r401" }
    Write-Host "[SECURITY PASS] Zero-Trust /stream/1 token guard verified ($r401)"

    # Verify DNS-rebinding rejection (non-loopback Host header MUST return HTTP 403)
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
$bmp = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
$bmp.Save((Join-Path $cleanDir 'lbbdsa_launch.png'), [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $bmp.Dispose()

taskkill /F /T /PID $proc.Id | Out-Null
Start-Sleep -Seconds 2
$lingering = Get-Process -Name 'TeleStreamClient' -ErrorAction SilentlyContinue
if ($lingering) { throw 'Lingering process detected after teardown!' }
Write-Host '[LBBDSA PASS] Clean-room unified native Telegram+TeleStream GUI launch, Zero-Trust loopback API audit, screenshot capture, and 0-orphan teardown verified!'

$pkgDir = Join-Path $env:RUNNER_TEMP 'telegram_release_pkg'
New-Item -ItemType Directory -Force -Path $pkgDir | Out-Null
Copy-Item $exe (Join-Path $pkgDir 'Telegram.exe') -Force
Get-ChildItem -Path $releaseDir -Filter '*.dll' -ErrorAction SilentlyContinue | ForEach-Object {
    Copy-Item $_.FullName -Destination $pkgDir -Force
}
if (Test-Path (Join-Path $releaseDir 'modules')) {
    Copy-Item (Join-Path $releaseDir 'modules') -Destination (Join-Path $pkgDir 'modules') -Recurse -Force
}
Write-Host "[PACKAGE PASS] Staged hardened Release Telegram.exe package at $pkgDir"
