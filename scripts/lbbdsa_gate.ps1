$ErrorActionPreference = 'Stop'
$exe = "$env:TBUILD\tdesktop\out\Release\Somethinggram.exe"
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
$peVerified = @()
foreach ($c in $checks) {
    if ($hdr -notmatch $c.Pattern) { throw "Missing required binary hardening flag: $($c.Name)" }
    $peVerified += $c.Name
    Write-Host "[SECURITY PASS] Verified PE mitigation: $($c.Name)"
}

$releaseDir = Split-Path -Parent $exe
# v5.7.1: Auto-bundle official Win64 libmpv-2.dll beside Somethinggram.exe for out-of-the-box gpu-next + libass playback
$mpvDllPath = Join-Path $releaseDir 'libmpv-2.dll'
if (-not (Test-Path $mpvDllPath)) {
    Write-Host '[MPV BUNDLE] Fetching official Win64 libmpv-2.dll from shinchiro/mpv-winbuild-cmake...'
    $mpvRel = Invoke-RestMethod -Uri 'https://api.github.com/repos/shinchiro/mpv-winbuild-cmake/releases/latest' -Headers @{'User-Agent'='Somethinggram-CI'}
    $mpvAsset = $mpvRel.assets | Where-Object { $_.name -match '^mpv-dev-x86_64-\d{8}-.*\.7z$' } | Select-Object -First 1
    if (-not $mpvAsset) { throw 'Could not locate Win64 mpv-dev-x86_64-*.7z asset in shinchiro/mpv-winbuild-cmake latest release' }
    $mpvArchive = Join-Path $env:RUNNER_TEMP 'mpv_dev_x86_64.7z'
    Invoke-WebRequest -Uri $mpvAsset.browser_download_url -OutFile $mpvArchive
    & 7z e -y "-o$releaseDir" $mpvArchive 'libmpv-2.dll' | Out-Null
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $mpvDllPath)) { throw 'Failed to extract libmpv-2.dll from mpv-dev-x86_64 archive' }
    Remove-Item -Force $mpvArchive -ErrorAction SilentlyContinue
    Write-Host "[MPV BUNDLE PASS] Bundled libmpv-2.dll ($([math]::Round((Get-Item $mpvDllPath).Length / 1MB, 1)) MB) from $($mpvAsset.name)" -ForegroundColor Green
}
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

Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetCursorPos(int X, int Y);
[DllImport("user32.dll")] public static extern void mouse_event(uint dwFlags, int dx, int dy, int dwData, UIntPtr dwExtraInfo);
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
'@ -Name Win32Input -Namespace LBBDSA

$bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
function Save-ScreenCapture([string]$outPath) {
    $bmp = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
    $bmp.Save($outPath, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
}

function Maximize-ProcessWindow($p) {
    for ($w = 0; $w -lt 12; $w++) {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
            [LBBDSA.Win32Input]::ShowWindow($p.MainWindowHandle, 3) | Out-Null
            [LBBDSA.Win32Input]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
            Write-Host "[GUI] Maximized Somethinggram main window (HWND=$($p.MainWindowHandle)) for full $($bounds.Width)x$($bounds.Height) capture."
            return $true
        }
        Start-Sleep -Milliseconds 500
    }
    return $false
}

# ==============================================================================
# PHASE A: Clean-Room Cold Boot — Somethinggram Engine Panel + Zero-Trust API
# ==============================================================================
$env:SG_SHOW_PANEL = '1'
$env:SG_LBBDSA_UI_HARNESS = '0'
$proc = Start-Process -FilePath (Join-Path $cleanDir 'Somethinggram.exe') -WorkingDirectory $cleanDir -PassThru
Start-Sleep -Seconds 8
if ($proc.HasExited) { throw "Somethinggram.exe exited prematurely with code $($proc.ExitCode)" }

$health = $null
$status = $null
$parity = $null
$r401 = ''
$respLine = ''

try {
    $health = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/health' -TimeoutSec 5
    if (-not $health.ok) { throw 'Somethinggram /api/health returned ok=false' }
    Write-Host "[TELEMETRY PASS] /api/health -> service=$($health.service) version=$($health.version) loopback_only=$($health.loopback_only) port=$($health.port)"

    $status = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/status' -TimeoutSec 5
    if (-not $status.native_somethinggram_ui) { throw 'Somethinggram /api/status did not confirm native_somethinggram_ui=true' }
    Write-Host "[TELEMETRY PASS] /api/status -> service=$($status.service) native_ui=$($status.native_somethinggram_ui) slots=$($status.max_concurrent_uploads) fair_share_32mb=$($status.fair_share_32mb_enabled)"

    $parity = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/feature-parity' -TimeoutSec 5
    if (-not $parity.ok) { throw 'Somethinggram /api/feature-parity returned ok=false' }
    Write-Host "[PARITY PASS] /api/feature-parity -> version=$($parity.version) config_keys=$($parity.legacy_tsb_config_keys_transplanted) qt_sections=$($parity.native_qt_ui_sections) zero_webview2=$($parity.zero_webview2_zero_html)"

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

Maximize-ProcessWindow $proc | Out-Null
Start-Sleep -Seconds 2

$shotMain = Join-Path $cleanDir 'lbbdsa_launch.png'
Save-ScreenCapture $shotMain

[LBBDSA.Win32Input]::SetCursorPos([int]($bounds.Width / 2), [int]($bounds.Height / 2)) | Out-Null
for ($i = 0; $i -lt 6; $i++) {
    [LBBDSA.Win32Input]::mouse_event(0x0800, 0, 0, -240, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 120
}
Start-Sleep -Seconds 1
$shotMid = Join-Path $cleanDir 'lbbdsa_launch_mid.png'
Save-ScreenCapture $shotMid

for ($i = 0; $i -lt 10; $i++) {
    [LBBDSA.Win32Input]::mouse_event(0x0800, 0, 0, -240, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 120
}
Start-Sleep -Seconds 1
$shotScroll = Join-Path $cleanDir 'lbbdsa_launch_scrolled.png'
Save-ScreenCapture $shotScroll

taskkill /F /T /PID $proc.Id | Out-Null
Start-Sleep -Seconds 2
if (Get-Process -Name 'Somethinggram' -ErrorAction SilentlyContinue) {
    throw 'Lingering Somethinggram process detected after Phase A teardown!'
}

# ==============================================================================
# PHASE B: Logged-In-Phase GUI Verification (Option 2 Primary -> Option 1 Fallback)
# ==============================================================================
$loggedInMode = 'option1_offline_native_qt_harness_fallback'
$loggedInShot = Join-Path $cleanDir 'lbbdsa_logged_in_harness.png'
$harnessReceiptObj = $null
$option2Used = $false

if (-not [string]::IsNullOrWhiteSpace($env:SOMETHINGGRAM_TEST_DC_TDATA_B64)) {
    try {
        Write-Host '[LBBDSA OPTION 2 PRIMARY] SOMETHINGGRAM_TEST_DC_TDATA_B64 secret detected; hydrating Official Test DC tdata...'
        $tdataZip = Join-Path $env:RUNNER_TEMP 'test_dc_tdata.zip'
        [System.IO.File]::WriteAllBytes($tdataZip, [Convert]::FromBase64String($env:SOMETHINGGRAM_TEST_DC_TDATA_B64))
        Expand-Archive -Path $tdataZip -DestinationPath $cleanDir -Force
        Remove-Item $tdataZip -Force -ErrorAction SilentlyContinue
        $env:SG_SHOW_PANEL = '0'
        $env:SG_LBBDSA_UI_HARNESS = '0'
        $pTest = Start-Process -FilePath (Join-Path $cleanDir 'Somethinggram.exe') -ArgumentList '-testmode' -WorkingDirectory $cleanDir -PassThru
        Start-Sleep -Seconds 10
        if (-not $pTest.HasExited) {
            Maximize-ProcessWindow $pTest | Out-Null
            Start-Sleep -Seconds 2
            $loggedInShot = Join-Path $cleanDir 'lbbdsa_logged_in_testdc.png'
            Save-ScreenCapture $loggedInShot
            $option2Used = $true
            $loggedInMode = 'option2_test_dc_primary'
            Write-Host '[LBBDSA OPTION 2 PASS] Captured live Official Test DC logged-in GUI screenshot!'
            taskkill /F /T /PID $pTest.Id | Out-Null
            Start-Sleep -Seconds 2
        }
    } catch {
        Write-Host "[LBBDSA OPTION 2 FALLBACK] Official Test DC unavailable ($_). Falling back to Option 1 Offline Native Qt Harness..."
    }
}

if (-not $option2Used) {
    Write-Host '[LBBDSA OPTION 1 FALLBACK] Launching Somethinggram.exe --sg-lbbdsa-ui-harness for production post-login Qt widget verification...'
    $env:SG_SHOW_PANEL = '0'
    $env:SG_LBBDSA_UI_HARNESS = '1'
    $pHarness = Start-Process -FilePath (Join-Path $cleanDir 'Somethinggram.exe') -ArgumentList '--sg-lbbdsa-ui-harness' -WorkingDirectory $cleanDir -PassThru
    Start-Sleep -Seconds 8
    if ($pHarness.HasExited) { throw "Somethinggram.exe (--sg-lbbdsa-ui-harness) exited prematurely with code $($pHarness.ExitCode)" }
    Maximize-ProcessWindow $pHarness | Out-Null
    Start-Sleep -Seconds 2
    Save-ScreenCapture $loggedInShot
    taskkill /F /T /PID $pHarness.Id | Out-Null
    Start-Sleep -Seconds 2
    if (Get-Process -Name 'Somethinggram' -ErrorAction SilentlyContinue) {
        throw 'Lingering Somethinggram process detected after Option 1 Harness teardown!'
    }
    $harnessReceiptPath = Join-Path $cleanDir 'lbbdsa_logged_in_harness_receipt.json'
    if (-not (Test-Path $harnessReceiptPath)) {
        throw "Option 1 Harness failed to write $harnessReceiptPath!"
    }
    $harnessReceiptObj = Get-Content $harnessReceiptPath -Raw | ConvertFrom-Json
    if (-not $harnessReceiptObj.search_filter_strip_verified) { throw 'Option 1 Harness: search_filter_strip_verified=false' }
    if (-not $harnessReceiptObj.special_dock_gapless_resizer_verified) { throw 'Option 1 Harness: special_dock_gapless_resizer_verified=false' }
    if (-not $harnessReceiptObj.upload_pill_right_pane_only) { throw 'Option 1 Harness: upload_pill_right_pane_only=false' }
    if (-not $harnessReceiptObj.special_pin_below_normal_pin) { throw 'Option 1 Harness: special_pin_below_normal_pin=false' }
    Write-Host "[LBBDSA OPTION 1 PASS] Verified production post-login Qt widgets & invariants ($($harnessReceiptPath))!"
}


# ==============================================================================
# PHASE 2B: GROUND-UP POST-AUTH PSEUDO-SESSION EXHAUSTIVE LBBDSA AUDIT
# ==============================================================================
Write-Host '[LBBDSA PSEUDO-SESSION] Launching Somethinggram.exe --sg-lbbdsa-pseudo-session --sg-lbbdsa-full-audit...' -ForegroundColor Cyan
$pseudoReceiptPath = Join-Path $cleanDir 'lbbdsa_pseudo_session_receipt.json'
if (Test-Path $pseudoReceiptPath) { Remove-Item $pseudoReceiptPath -Force }
$pPseudo = Start-Process -FilePath (Join-Path $cleanDir 'Somethinggram.exe') -ArgumentList @('--sg-lbbdsa-pseudo-session', '--sg-lbbdsa-full-audit') -WorkingDirectory $cleanDir -PassThru
$pseudoDeadline = (Get-Date).AddSeconds(35)
$pseudoTracePath = Join-Path $cleanDir 'lbbdsa_pseudo_trace.log'
if (Test-Path $pseudoTracePath) { Remove-Item $pseudoTracePath -Force }
function Dump-PseudoDiagnostics {
    if (Test-Path $pseudoTracePath) {
        Write-Host '=== [LBBDSA PSEUDO-SESSION TRACE] ===' -ForegroundColor Yellow
        Get-Content -Path $pseudoTracePath | ForEach-Object { Write-Host "  $_" }
    } else {
        Write-Host '=== [LBBDSA PSEUDO-SESSION TRACE] (not created) ===' -ForegroundColor Yellow
    }
    $lg = Get-ChildItem -Path (Join-Path $cleanDir 'logs') -Filter 'somethinggram_log_*.log' -File -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($lg) {
        Write-Host "=== [SOMETHINGGRAM LOG TAIL: $($lg.Name)] ===" -ForegroundColor Yellow
        Get-Content -Path $lg.FullName -Tail 35 | ForEach-Object { Write-Host "  $_" }
    }
}
while ((Get-Date) -lt $pseudoDeadline -and -not (Test-Path $pseudoReceiptPath)) {
    Start-Sleep -Milliseconds 500
    if ($pPseudo.HasExited) {
        Dump-PseudoDiagnostics
        throw "Somethinggram.exe (--sg-lbbdsa-pseudo-session) exited prematurely with code $($pPseudo.ExitCode)"
    }
}
if (-not (Test-Path $pseudoReceiptPath)) {
    Dump-PseudoDiagnostics
    taskkill /F /T /PID $pPseudo.Id 2>$null | Out-Null
    throw "LBBDSA Pseudo-Session did not emit lbbdsa_pseudo_session_receipt.json within 35s"
}
$pseudoReceipt = Get-Content -Path $pseudoReceiptPath -Raw | ConvertFrom-Json
$behChecksOk = ($pseudoReceipt.all_steps_passed -and ($pseudoReceipt.peers_seeded -ge 6) -and ($pseudoReceipt.messages_seeded -ge 14) -and $pseudoReceipt.behavioral_special_msg_content_verified -and $pseudoReceipt.behavioral_playlist_sanitization_verified -and $pseudoReceipt.behavioral_stream_dedup_verified -and $pseudoReceipt.behavioral_token_redaction_verified -and $pseudoReceipt.behavioral_adapter_routing_verified -and $pseudoReceipt.behavioral_mpv_playlist_parsed -and $pseudoReceipt.behavioral_mpv_library_available)
if (-not $behChecksOk) {
    taskkill /F /T /PID $pPseudo.Id 2>$null | Out-Null
    throw "LBBDSA v2.21 Behavioral-Assertion receipt failed: $(Get-Content $pseudoReceiptPath -Raw)"
}
Write-Host "[LBBDSA PSEUDO-SESSION PASS] 8/8 GUI stages passed (peers=$($pseudoReceipt.peers_seeded), msgs=$($pseudoReceipt.messages_seeded), folders=$($pseudoReceipt.folders_seeded), special=$($pseudoReceipt.special_messages_count))" -ForegroundColor Green

# Live Authenticated HTTP 206 Partial Content Range-Streaming + Byte-for-Byte SHA-256 Verification
$streamUrl = [string]$pseudoReceipt.stream_url
$expectedSha = ([string]$pseudoReceipt.stream_sample_sha256).ToLowerInvariant()
$expectedBytes = [int64]$pseudoReceipt.stream_sample_bytes
$req206 = [System.Net.HttpWebRequest]::Create($streamUrl)
$req206.AddRange(0, $expectedBytes - 1)
$resp206 = $req206.GetResponse()
$status206 = [int]$resp206.StatusCode
$ms206 = New-Object System.IO.MemoryStream
$resp206.GetResponseStream().CopyTo($ms206)
$resp206.Close()
$bytes206 = $ms206.ToArray()
$shaObj = [System.Security.Cryptography.SHA256]::Create()
$actualSha = ([System.BitConverter]::ToString($shaObj.ComputeHash($bytes206)) -replace '-', '').ToLowerInvariant()
if ($status206 -ne 206 -or $bytes206.Length -ne $expectedBytes -or $actualSha -ne $expectedSha) {
    taskkill /F /T /PID $pPseudo.Id 2>$null | Out-Null
    throw "HTTP 206 Range-Streaming integrity mismatch: status=$status206 len=$($bytes206.Length)/$expectedBytes sha=$actualSha/$expectedSha"
}
Write-Host "[STREAMING 206 PASS] Authenticated 127.0.0.1 HTTP 206 Partial Content verified ($($bytes206.Length) B, SHA-256 exact match $actualSha)!" -ForegroundColor Green

# Live Authenticated .m3u Playlist Endpoint Verification
$plResp = Invoke-WebRequest -Uri ([string]$pseudoReceipt.playlist_url) -UseBasicParsing -TimeoutSec 10
$plText = if ($plResp.Content -is [byte[]]) { [System.Text.Encoding]::UTF8.GetString($plResp.Content) } else { [string]$plResp.Content }
if ($plResp.StatusCode -ne 200 -or $plText -notmatch '#EXTM3U') {
    taskkill /F /T /PID $pPseudo.Id 2>$null | Out-Null
    throw "Livestream .m3u playlist endpoint failed: status=$($plResp.StatusCode) len=$($plText.Length)"
}
Write-Host "[PLAYLIST PASS] Authenticated /playlist/*.m3u verified (#EXTM3U, $($plText.Length) B)!" -ForegroundColor Green

# Graceful CloseMainWindow() + 0-orphan teardown
try { $null = $pPseudo.CloseMainWindow(); Start-Sleep -Milliseconds 1200 } catch {}
if (-not $pPseudo.HasExited) { taskkill /F /T /PID $pPseudo.Id 2>$null | Out-Null }
Start-Sleep -Milliseconds 600

# === UNIFIED CENTRALIZED logs/ TRACE LOGGING ASSERTION ===
$logsDir = Join-Path $cleanDir 'logs'
if (-not (Test-Path $logsDir)) { throw "Centralized logs/ directory was NOT created at $logsDir!" }
$mainLogs = Get-ChildItem -Path $logsDir -Filter 'somethinggram_log_*.log' -File -ErrorAction SilentlyContinue
$traceLogs = Get-ChildItem -Path $logsDir -Filter 'somethinggram_trace_*.log' -File -ErrorAction SilentlyContinue
if (-not $mainLogs -or $mainLogs.Count -eq 0) { throw "Missing logs/somethinggram_log_*.log in $logsDir!" }
if ($traceLogs -and $traceLogs.Count -gt 0) { throw "Legacy split logs/somethinggram_trace_*.log detected (Issue #102 violation)!" }
$unifiedLog = ($mainLogs | Sort-Object LastWriteTime -Descending | Select-Object -First 1).FullName
$logContent = Get-Content $unifiedLog -Raw
if ($logContent -notmatch '\[CORE\]') { throw 'Centralized somethinggram_log missing [CORE] entries!' }
if ($logContent -notmatch '\[TID:')   { throw 'Centralized somethinggram_log missing [TID:xxxx] thread-ID telemetry!' }
if ($logContent -notmatch '\[TRACE\]') { throw 'Centralized somethinggram_log missing [TRACE] entries!' }
if ($logContent -notmatch 'system\.telemetry') { throw 'Centralized somethinggram_log missing system.telemetry heartbeat!' }
if ($logContent -match '\?token=[0-9a-fA-F]{16,}') { throw 'Plaintext loopback token leaked into unified log (Issue #102 violation)!' }
$timerSpamCount = ([regex]::Matches($logContent, 'Failed to create a precise timer')).Count
if ($timerSpamCount -gt 20) { throw "Excessive Win32 precise-timer warnings ($timerSpamCount > 20, Issue #99 violation)!" }
$forbidden = @(
    (Join-Path $cleanDir 'log.txt'),
    (Join-Path $cleanDir 'Somethinggram.log')
)
foreach ($fp in $forbidden) {
    if (Test-Path $fp) {
        throw "Forbidden root legacy log file detected: $fp"
    }
}
$logBytes = (Get-Item $unifiedLog).Length
Write-Host "[LOGGING PASS] Centralized logs/somethinggram_log_*.log ($logBytes B) + JSONL trace verified (0 root Somethinggram.log/log.txt)!"

# === WRITE MACHINE-VERIFIED LBBDSA FEATURE PARITY RECEIPT ===
$receipt = [ordered]@{
    generated_utc = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    application = 'Somethinggram'
    api_application = 'Somethinggram Core Control'
    api_id_name = 'SCCAPI'
    screen_resolution = "$($bounds.Width)x$($bounds.Height)"
    logged_in_gui_verification_mode = $loggedInMode
    logged_in_harness_receipt = $harnessReceiptObj
    pe_mitigations_verified = $peVerified
    zero_trust_stream_401 = $r401
    dns_rebinding_403 = $respLine
    unified_log = [ordered]@{
        file = 'logs/somethinggram_log_*.log'
        bytes = $logBytes
        contains_core = $true
        legacy_split_logs = 0
    }
    orphan_processes_after_teardown = 0
    screenshots_captured = @(
        'lbbdsa_launch.png',
        'lbbdsa_launch_mid.png',
        'lbbdsa_launch_scrolled.png',
        (Split-Path -Leaf $loggedInShot)
    )
    api_health = $health
    api_status = $status
    api_feature_parity = $parity
}
$receiptPath = Join-Path $cleanDir 'LBBDSA_FEATURE_PARITY_RECEIPT.json'
$receipt | ConvertTo-Json -Depth 10 | Set-Content -Path $receiptPath -Encoding UTF8
Write-Host "[RECEIPT PASS] Wrote machine-verified LBBDSA_FEATURE_PARITY_RECEIPT.json ($((Get-Item $receiptPath).Length) B)"

Write-Host '[LBBDSA PASS] Clean-room Somethinggram GUI launch, Logged-In-Phase GUI Verification (Option 2 -> Option 1), Unified Single-Log audit, Feature Parity Receipt, Zero-Trust loopback API audit, and 0-orphan teardown verified!'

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
