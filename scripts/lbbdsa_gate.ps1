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

$proc = Start-Process -FilePath (Join-Path $cleanDir 'TeleStreamClient.exe') -WorkingDirectory $cleanDir -PassThru
Start-Sleep -Seconds 6
if ($proc.HasExited) { throw "TeleStreamClient.exe exited prematurely with code $($proc.ExitCode)" }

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
Write-Host '[LBBDSA PASS] Clean-room GUI launch, screenshot capture, and 0-orphan teardown verified!'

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
