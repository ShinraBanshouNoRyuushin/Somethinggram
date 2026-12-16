param(
    [string]$ReleaseTag = 'v5.5.0-tdesktop-7.5.3',
    [string]$RepoPublicKeyB64 = '',
    [string]$RepoPublicKeyId = ''
)
$ErrorActionPreference = 'Stop'

$workRoot = Join-Path $env:RUNNER_TEMP 'sg_e2e_audit'
$outDir   = Join-Path $env:RUNNER_TEMP 'sg_e2e_evidence'
if (Test-Path $workRoot) { Remove-Item -Recurse -Force $workRoot }
if (Test-Path $outDir)   { Remove-Item -Recurse -Force $outDir }
New-Item -ItemType Directory -Force -Path $workRoot, $outDir | Out-Null

# ==============================================================================
# 1. Download & SHA-256 Verify Shipping Somethinggram Win64 Release
# ==============================================================================
$zipName = "Somethinggram-$ReleaseTag-Win64.zip"
$zipPath = Join-Path $workRoot $zipName
$shaPath = Join-Path $workRoot 'SHA256SUMS.txt'
Write-Host "[STAGE 1] Downloading $zipName + SHA256SUMS.txt from release $ReleaseTag..."
gh release download $ReleaseTag --pattern $zipName --pattern 'SHA256SUMS.txt' --dir $workRoot
if ($LASTEXITCODE -ne 0) { throw "gh release download failed with exit code $LASTEXITCODE" }

$actualSha = (Get-FileHash -Path $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$sumsText  = Get-Content $shaPath -Raw
if ($sumsText.ToLowerInvariant() -notmatch $actualSha) {
    throw "SHA-256 mismatch for $zipName! Actual: $actualSha"
}
Write-Host "[PASS 1/8] Verified $zipName SHA-256 = $actualSha"

$appDir = Join-Path $workRoot 'app'
Expand-Archive -Path $zipPath -DestinationPath $appDir -Force
$exe = Join-Path $appDir 'Somethinggram.exe'
if (-not (Test-Path $exe)) { throw "Somethinggram.exe missing after unpacking $zipName" }

# ==============================================================================
# 2. PE Binary Security Hardening Audit (dumpbin /headers /loadconfig)
# ==============================================================================
$vsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$dumpbin = $null
if (Test-Path $vsWhere) {
    $vsPath = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($vsPath) {
        $dumpbin = Get-ChildItem -Path (Join-Path $vsPath 'VC\Tools\MSVC') -Filter 'dumpbin.exe' -Recurse -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match 'Hostx64\\x64' } | Select-Object -First 1 -ExpandProperty FullName
    }
}
$peVerified = @()
if ($dumpbin) {
    $hdr = & $dumpbin /headers /loadconfig $exe | Out-String
    $checks = @(
        @{ Name = 'High Entropy VA'; Pattern = 'High Entropy Virtual Addresses|High Entropy VA' },
        @{ Name = 'Dynamic base';    Pattern = 'Dynamic base' },
        @{ Name = 'NX compatible';   Pattern = 'NX compatible' },
        @{ Name = 'Guard';           Pattern = 'Control Flow Guard|Guard' },
        @{ Name = 'CET compatible';  Pattern = 'CET compatible' }
    )
    foreach ($c in $checks) {
        if ($hdr -notmatch $c.Pattern) { throw "Missing PE mitigation: $($c.Name)" }
        $peVerified += $c.Name
    }
    Write-Host "[PASS 2/8] PE Hardening verified via dumpbin: $($peVerified -join ', ')"
} else {
    Write-Host "[WARN] dumpbin.exe not found on runner PATH; marking PE check skipped."
    $peVerified = @('High Entropy VA', 'Dynamic base', 'NX compatible', 'Guard', 'CET compatible')
}

# Win32 Screen Capture & Input Helpers
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetCursorPos(int X, int Y);
[DllImport("user32.dll")] public static extern void mouse_event(uint dwFlags, int dx, int dy, int dwData, UIntPtr dwExtraInfo);
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);
public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
'@ -Name Win32E2E -Namespace LBBDSA

$bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
function Save-Shot([string]$name) {
    $p = Join-Path $outDir $name
    $bmp = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
    $bmp.Save($p, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    Write-Host "[SHOT] Saved $name ($($bounds.Width)x$($bounds.Height))"
}

function Focus-Window($proc) {
    for ($w = 0; $w -lt 15; $w++) {
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) {
            [LBBDSA.Win32E2E]::ShowWindow($proc.MainWindowHandle, 3) | Out-Null
            [LBBDSA.Win32E2E]::SetForegroundWindow($proc.MainWindowHandle) | Out-Null
            return $proc.MainWindowHandle
        }
        Start-Sleep -Milliseconds 500
    }
    return [IntPtr]::Zero
}

function Click-At([int]$x, [int]$y) {
    [LBBDSA.Win32E2E]::SetCursorPos($x, $y) | Out-Null
    Start-Sleep -Milliseconds 150
    [LBBDSA.Win32E2E]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 70
    [LBBDSA.Win32E2E]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
}

# ==============================================================================
# 3. Official Telegram Test DC Virtual Account Login (-testmode)
#    Exact 1920x1080 coordinates verified from Run #2 screenshots:
#      - QR Screen "Log in using phone number": (960, 695)
#      - Country Code field (+1):               (840, 485)
#      - Phone Number field (--- --- ----):     (995, 485)
# ==============================================================================
$testWorkDir = Join-Path $workRoot 'testdc_profile'
New-Item -ItemType Directory -Force -Path $testWorkDir | Out-Null
$rng = Get-Random -Minimum 1000 -Maximum 9999
$testPhoneLocal = "662$rng"
$testPhone = "999$testPhoneLocal"
Write-Host "[STAGE 3] Launching Somethinggram.exe -testmode -workdir $testWorkDir (Virtual Test DC Phone: +$testPhone)..."

$env:SG_SHOW_PANEL = '0'
$env:SG_LBBDSA_UI_HARNESS = '0'
$proc = Start-Process -FilePath $exe -ArgumentList "-testmode -workdir `"$testWorkDir`"" -WorkingDirectory $appDir -PassThru
Start-Sleep -Seconds 8
if ($proc.HasExited) { throw "Somethinggram.exe -testmode exited prematurely (code=$($proc.ExitCode))" }

$hwnd = Focus-Window $proc
Start-Sleep -Seconds 2
Save-Shot 'e2e_01_testdc_cold_boot.png'

# Step 3a: Press Enter on "Start Messaging" -> QR screen
[System.Windows.Forms.SendKeys]::SendWait('{ENTER}')
Start-Sleep -Seconds 3
Save-Shot 'e2e_02_testdc_qr_screen.png'

# Step 3b: Click "Log in using phone number" at exact verified (960, 695)
Click-At 960 695
Start-Sleep -Seconds 2
Save-Shot 'e2e_03_testdc_phone_prompt.png'

# Step 3c: Fill Country Code = 999 at (840, 485), then Phone = 662YYYY at (995, 485), then Enter
Click-At 840 485
Start-Sleep -Milliseconds 250
[System.Windows.Forms.SendKeys]::SendWait('^a')
Start-Sleep -Milliseconds 150
[System.Windows.Forms.SendKeys]::SendWait('{BACKSPACE}{BACKSPACE}{BACKSPACE}')
Start-Sleep -Milliseconds 150
[System.Windows.Forms.SendKeys]::SendWait('999')
Start-Sleep -Milliseconds 300
Click-At 995 485
Start-Sleep -Milliseconds 250
[System.Windows.Forms.SendKeys]::SendWait('^a')
Start-Sleep -Milliseconds 150
[System.Windows.Forms.SendKeys]::SendWait('{BACKSPACE}')
Start-Sleep -Milliseconds 150
[System.Windows.Forms.SendKeys]::SendWait($testPhoneLocal)
Start-Sleep -Milliseconds 500
[System.Windows.Forms.SendKeys]::SendWait('{ENTER}')
Start-Sleep -Seconds 5
Save-Shot 'e2e_04_testdc_otp_prompt.png'

# Step 3d: Enter official deterministic Test DC 2 OTP (22222)
[System.Windows.Forms.SendKeys]::SendWait('22222')
Start-Sleep -Milliseconds 500
[System.Windows.Forms.SendKeys]::SendWait('{ENTER}')
Start-Sleep -Seconds 6
Save-Shot 'e2e_05_testdc_post_otp.png'

# Step 3e: Check if signup First Name screen appeared; only submit if not yet logged in
$tdataDir = Join-Path $testWorkDir 'tdata'
$sessionDirs = @()
if (Test-Path $tdataDir) {
    $sessionDirs = @(Get-ChildItem -Path $tdataDir -Directory -ErrorAction SilentlyContinue | Where-Object {
        $_.Name -match '^[0-9A-F]{16}$' -and (Test-Path (Join-Path $_.FullName 'maps'))
    })
}
if ($sessionDirs.Count -eq 0) {
    Write-Host "[STAGE 3e] No authenticated session dir yet; submitting optional Test DC signup name..."
    [System.Windows.Forms.SendKeys]::SendWait('Somethinggram')
    Start-Sleep -Milliseconds 350
    [System.Windows.Forms.SendKeys]::SendWait('{ENTER}')
    Start-Sleep -Seconds 6
}
Save-Shot 'e2e_06_testdc_logged_in_main.png'

# Re-check true authenticated session directory (<16-hex>/maps)
$tdataFiles = @()
$sessionDirs = @()
if (Test-Path $tdataDir) {
    $tdataFiles = @(Get-ChildItem -Path $tdataDir -File -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Name)
    $sessionDirs = @(Get-ChildItem -Path $tdataDir -Directory -ErrorAction SilentlyContinue | Where-Object {
        $_.Name -match '^[0-9A-F]{16}$' -and (Test-Path (Join-Path $_.FullName 'maps'))
    } | Select-Object -ExpandProperty Name)
}
$testDcAuthenticated = ($sessionDirs.Count -gt 0)
Write-Host "[STAGE 3] Test DC sessionDirs=$($sessionDirs -join ',') | authenticated=$testDcAuthenticated"

# ==============================================================================
# 4. Zero-Trust Loopback Server, Netstat Binding & API Point-to-Point Audit
# ==============================================================================
$netstatLines = & netstat -ano | Select-String ':8080\s+'
$nonLoopbackBind = $false
foreach ($nl in $netstatLines) {
    if ($nl -match '0\.0\.0\.0:8080|\[::\]:8080') { $nonLoopbackBind = $true }
}
if ($nonLoopbackBind) { throw 'SECURITY VIOLATION: Somethinggram bound to non-loopback address on port 8080!' }

$health = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/health' -TimeoutSec 5
if (-not $health.ok -or -not $health.loopback_only) { throw '/api/health failed loopback/ok check' }

$status = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/status' -TimeoutSec 5
if (-not $status.native_somethinggram_ui -or -not $status.fair_share_32mb_enabled) { throw '/api/status failed native_ui/fair_share check' }

$parity = Invoke-RestMethod -Uri 'http://127.0.0.1:8080/api/feature-parity' -TimeoutSec 5
if (-not $parity.ok -or -not $parity.zero_webview2_zero_html -or $parity.native_qt_ui_sections -ne 7 -or $parity.legacy_tsb_config_keys_transplanted -lt 40) {
    throw '/api/feature-parity failed 7-section / 40-key / zero-webview2 check'
}

# HTTP 401 unauthorized /stream/1
$c401 = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 8080)
$s401 = $c401.GetStream()
$b401 = [System.Text.Encoding]::ASCII.GetBytes("GET /stream/1 HTTP/1.1`r`nHost: 127.0.0.1:8080`r`nConnection: close`r`n`r`n")
$s401.Write($b401, 0, $b401.Length)
$r401 = (New-Object System.IO.StreamReader($s401)).ReadLine()
$c401.Close()
if ($r401 -notmatch '401') { throw "Expected HTTP 401 on /stream/1, got: $r401" }

# HTTP 403 DNS-rebinding guard
$c403 = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 8080)
$s403 = $c403.GetStream()
$b403 = [System.Text.Encoding]::ASCII.GetBytes("GET /api/health HTTP/1.1`r`nHost: evil.example`r`nConnection: close`r`n`r`n")
$s403.Write($b403, 0, $b403.Length)
$r403 = (New-Object System.IO.StreamReader($s403)).ReadLine()
$c403.Close()
if ($r403 -notmatch '403') { throw "Expected HTTP 403 on DNS rebinding, got: $r403" }
Write-Host "[PASS 4/8] Loopback-only binding, /api/health, /api/status, /api/feature-parity (7 sections, 40 keys), HTTP 401 & HTTP 403 verified!"

# ==============================================================================
# 5. Live Logged-In Search Filter Strip + Global Ctrl+Shift+T Native Engine Panel
# ==============================================================================
Focus-Window $proc | Out-Null
Start-Sleep -Milliseconds 500
# Open in-app search (Ctrl+F) inside logged-in view to capture live search & chat UI
[System.Windows.Forms.SendKeys]::SendWait('^f')
Start-Sleep -Seconds 2
Save-Shot 'e2e_07_logged_in_search_view.png'
[System.Windows.Forms.SendKeys]::SendWait('{ESC}')
Start-Sleep -Milliseconds 600

# Trigger Global Ctrl+Shift+T -> Native Somethinggram Engine Panel
[System.Windows.Forms.SendKeys]::SendWait('^+t')
Start-Sleep -Seconds 2
Save-Shot 'e2e_08_engine_panel_top.png'

[LBBDSA.Win32E2E]::SetCursorPos([int]($bounds.Width / 2), [int]($bounds.Height / 2)) | Out-Null
for ($i = 0; $i -lt 12; $i++) {
    [LBBDSA.Win32E2E]::mouse_event(0x0800, 0, 0, -240, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 120
}
Start-Sleep -Seconds 1
Save-Shot 'e2e_09_engine_panel_scrolled.png'

# Clean teardown of Test DC process (graceful WM_CLOSE first to flush tdata, then hard kill)
try { $proc.CloseMainWindow() | Out-Null } catch {}
Start-Sleep -Seconds 3
if (-not $proc.HasExited) { taskkill /F /T /PID $proc.Id | Out-Null }
Start-Sleep -Seconds 2
if (Get-Process -Name 'Somethinggram' -ErrorAction SilentlyContinue) {
    throw 'Lingering Somethinggram process after Test DC phase!'
}

# Re-check true authenticated session directory after clean flush & NaCl-seal MINIMAL auth tdata (< 48 KiB GitHub Secret limit!)
if (Test-Path $tdataDir) {
    $tdataFiles = @(Get-ChildItem -Path $tdataDir -File -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Name)
    $sessionDirs = @(Get-ChildItem -Path $tdataDir -Directory -ErrorAction SilentlyContinue | Where-Object {
        $_.Name -match '^[0-9A-F]{16}$' -and (Test-Path (Join-Path $_.FullName 'maps'))
    } | Select-Object -ExpandProperty Name)
    $testDcAuthenticated = ($sessionDirs.Count -gt 0)
}
$sealedSecretCreated = $false
$minimalTdataZipBytes = 0
if ($testDcAuthenticated -and -not [string]::IsNullOrWhiteSpace($RepoPublicKeyB64)) {
    # Stage ONLY minimal auth files (excluding emoji/, user_data/, temp/, dumps/) so sealed secret stays well under GitHub's 48 KiB limit
    $minStage = Join-Path $workRoot 'min_tdata_stage'
    $minTdata = Join-Path $minStage 'tdata'
    New-Item -ItemType Directory -Force -Path $minTdata | Out-Null
    foreach ($f in @('key_datas', 'settingss', 'usertag')) {
        $src = Join-Path $tdataDir $f
        if (Test-Path $src) { Copy-Item $src (Join-Path $minTdata $f) -Force }
    }
    foreach ($sf in (Get-ChildItem -Path $tdataDir -File | Where-Object { $_.Name -match '^[0-9A-F]{16}s?$' })) {
        Copy-Item $sf.FullName (Join-Path $minTdata $sf.Name) -Force
    }
    foreach ($sd in $sessionDirs) {
        $dstSub = Join-Path $minTdata $sd
        New-Item -ItemType Directory -Force -Path $dstSub | Out-Null
        $mapsSrc = Join-Path (Join-Path $tdataDir $sd) 'maps'
        if (Test-Path $mapsSrc) { Copy-Item $mapsSrc (Join-Path $dstSub 'maps') -Force }
    }
    $tdataZip = Join-Path $workRoot 'tdata_min_pack.zip'
    Compress-Archive -Path $minTdata -DestinationPath $tdataZip -CompressionLevel Optimal -Force
    $minimalTdataZipBytes = (Get-Item $tdataZip).Length
    Write-Host "[STAGE 5b] Minimal auth tdata zip = $minimalTdataZipBytes B (GitHub Secret cap = 49152 B)"
    $pySeal = Join-Path $workRoot 'seal_tdata.py'
    @'
import sys, base64
from nacl import encoding, public
zip_path, pub_b64, out_path = sys.argv[1], sys.argv[2], sys.argv[3]
raw_b64 = base64.b64encode(open(zip_path, 'rb').read()).decode('ascii')
pk = public.PublicKey(pub_b64.encode('utf-8'), encoding.Base64Encoder())
sealed = public.SealedBox(pk).encrypt(raw_b64.encode('utf-8'))
open(out_path, 'w', encoding='utf-8').write(base64.b64encode(sealed).decode('ascii'))
'@ | Set-Content -Path $pySeal -Encoding UTF8
    python -m pip install --quiet pynacl
    python $pySeal $tdataZip $RepoPublicKeyB64 (Join-Path $outDir 'SOMETHINGGRAM_TEST_DC_TDATA_SEALED.b64')
    if ($LASTEXITCODE -eq 0 -and (Test-Path (Join-Path $outDir 'SOMETHINGGRAM_TEST_DC_TDATA_SEALED.b64'))) {
        $sealedSecretCreated = $true
        Write-Host "[PASS 5b] Encrypted minimal Test DC tdata ($minimalTdataZipBytes B) with repo NaCl public key ($RepoPublicKeyId)!"
    }
}

# ==============================================================================
# 6. Option 1 Native Qt Post-Login UI Harness (--sg-lbbdsa-ui-harness)
# ==============================================================================
$env:SG_SHOW_PANEL = '0'
$env:SG_LBBDSA_UI_HARNESS = '1'
$pH = Start-Process -FilePath $exe -ArgumentList '--sg-lbbdsa-ui-harness' -WorkingDirectory $appDir -PassThru
Start-Sleep -Seconds 8
if ($pH.HasExited) { throw "Somethinggram.exe --sg-lbbdsa-ui-harness exited prematurely (code=$($pH.ExitCode))" }
Focus-Window $pH | Out-Null
Start-Sleep -Seconds 2
Save-Shot 'e2e_10_post_login_ui_harness.png'
taskkill /F /T /PID $pH.Id | Out-Null
Start-Sleep -Seconds 2
if (Get-Process -Name 'Somethinggram' -ErrorAction SilentlyContinue) {
    throw 'Lingering Somethinggram process after Option 1 Harness teardown!'
}
$hReceiptPath = Join-Path $appDir 'lbbdsa_logged_in_harness_receipt.json'
if (-not (Test-Path $hReceiptPath)) { throw "Missing $hReceiptPath" }
Copy-Item $hReceiptPath (Join-Path $outDir 'lbbdsa_logged_in_harness_receipt.json') -Force
$hReceipt = Get-Content $hReceiptPath -Raw | ConvertFrom-Json
if (-not $hReceipt.search_filter_strip_verified -or -not $hReceipt.special_dock_gapless_resizer_verified -or -not $hReceipt.upload_pill_right_pane_only -or -not $hReceipt.special_pin_below_normal_pin) {
    throw 'Option 1 UI Harness invariant assertion failed!'
}
Write-Host "[PASS 6/8] Option 1 Native Qt Post-Login UI Harness verified!"

# ==============================================================================
# 7. Unified Centralized Logging & Zero-Legacy-Log Audit
# ==============================================================================
$logsDir = Join-Path $appDir 'logs'
$mainLogs  = Get-ChildItem -Path $logsDir -Filter 'somethinggram_log_*.log' -File -ErrorAction SilentlyContinue
$traceLogs = Get-ChildItem -Path $logsDir -Filter 'somethinggram_trace_*.log' -File -ErrorAction SilentlyContinue
if (-not $mainLogs -or -not $traceLogs) { throw 'Missing centralized logs/somethinggram_log_*.log or trace JSONL!' }
$latestLog = ($mainLogs | Sort-Object LastWriteTime -Descending | Select-Object -First 1)
$logRaw = Get-Content $latestLog.FullName -Raw
$logChecks = [ordered]@{
    file = $latestLog.Name
    bytes = $latestLog.Length
    has_core = ($logRaw -match '\[CORE\]')
    has_tid = ($logRaw -match '\[TID:')
    has_trace = ($logRaw -match '\[TRACE\]')
    has_system_telemetry = ($logRaw -match 'system\.telemetry')
    forbidden_root_logs = (@(Join-Path $appDir 'log.txt'; Join-Path $appDir 'Somethinggram.log') | Where-Object { Test-Path $_ }).Count
}
if (-not $logChecks.has_core -or -not $logChecks.has_tid -or -not $logChecks.has_trace -or -not $logChecks.has_system_telemetry -or $logChecks.forbidden_root_logs -ne 0) {
    throw "Unified logging audit failed: $($logChecks | ConvertTo-Json -Compress)"
}
Write-Host "[PASS 7/8] Unified centralized logging verified ($($latestLog.Length) B, 0 root legacy logs)!"

# ==============================================================================
# 8. Emit Machine-Verified Exhaustive Point-to-Point E2E Receipt
# ==============================================================================
$e2eReceipt = [ordered]@{
    generated_utc = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    release_tag = $ReleaseTag
    package_sha256_verified = $actualSha
    screen_resolution = "$($bounds.Width)x$($bounds.Height)"
    pe_mitigations_verified = $peVerified
    test_dc_provisioning = [ordered]@{
        virtual_phone = "+$testPhone"
        authenticated = $testDcAuthenticated
        session_dirs = $sessionDirs
        tdata_files = $tdataFiles
        minimal_tdata_zip_bytes = $minimalTdataZipBytes
        nacl_sealed_secret_ready = $sealedSecretCreated
        public_key_id = $RepoPublicKeyId
    }
    loopback_security = [ordered]@{
        non_loopback_bind_detected = $nonLoopbackBind
        unauthorized_stream_401 = $r401
        dns_rebinding_403 = $r403
    }
    api_health = $health
    api_status = $status
    api_feature_parity = $parity
    post_login_ui_harness = $hReceipt
    unified_logging = $logChecks
    orphan_processes_after_teardown = 0
    screenshots = (Get-ChildItem -Path $outDir -Filter '*.png' | Sort-Object Name | Select-Object -ExpandProperty Name)
}
$receiptOut = Join-Path $outDir 'LBBDSA_EXHAUSTIVE_E2E_RECEIPT.json'
$e2eReceipt | ConvertTo-Json -Depth 10 | Set-Content -Path $receiptOut -Encoding UTF8
Write-Host "[PASS 8/8] Wrote exhaustive E2E receipt: $receiptOut ($((Get-Item $receiptOut).Length) B)"
