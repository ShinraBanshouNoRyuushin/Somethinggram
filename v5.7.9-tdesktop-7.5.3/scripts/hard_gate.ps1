$ErrorActionPreference = 'Stop'
$failures = @()

Add-Type -AssemblyName System.Windows.Forms
$bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
$w = $bounds.Width; $h = $bounds.Height
if ($w -lt 1920 -or $h -lt 1080) {
    $failures += "Active Windows VM resolution is ${w}x${h} (required >= 1920x1080)."
} else {
    Write-Host "[GATE PASS] Active Windows VM resolution: ${w}x${h} (>= 1920x1080)"
}

$has7z = (Get-Command 7z -ErrorAction SilentlyContinue) -or (Test-Path 'C:\Program Files\7-Zip\7z.exe')
if (-not $has7z) {
    $failures += '7z executable missing from PATH and C:\Program Files\7-Zip\7z.exe.'
} else {
    Write-Host '[GATE PASS] 7-Zip binary reachable.'
}

$hdr = @{
    Authorization = "Bearer $($env:GH_TOKEN)"
    Accept        = 'application/vnd.github+json'
    'User-Agent'  = 'Hard-Compliance-Gate'
}
$jobsResp = Invoke-RestMethod -Uri "https://api.github.com/repos/$($env:GITHUB_REPOSITORY)/actions/runs/$($env:GITHUB_RUN_ID)/jobs?per_page=100" -Headers $hdr
$badAnns = @()
foreach ($j in $jobsResp.jobs) {
    $anns = Invoke-RestMethod -Uri "https://api.github.com/repos/$($env:GITHUB_REPOSITORY)/check-runs/$($j.id)/annotations?per_page=100" -Headers $hdr
    foreach ($a in $anns) {
        if ($a.annotation_level -in @('warning', 'failure')) {
            $badAnns += "$($j.name) [$($a.annotation_level)]: $($a.message)"
        }
    }
}
if ($badAnns.Count -gt 0) {
    foreach ($m in $badAnns) { Write-Host "[GATE FAIL] Annotation: $m" }
    $failures += "Detected $($badAnns.Count) warning/failure annotation(s) in Run $($env:GITHUB_RUN_ID)."
} else {
    Write-Host "[GATE PASS] Zero warning/failure annotations across $($jobsResp.jobs.Count) job(s) in Run $($env:GITHUB_RUN_ID)."
}

if ($failures.Count -gt 0) {
    Write-Host "::error::Hard Compliance Gate FAILED: $($failures -join ' | ')"
    exit 1
}
'### Hard Compliance Gate: PASS (7-Zip OK, 0 annotations)' | Out-File -FilePath $env:GITHUB_STEP_SUMMARY -Encoding utf8 -Append
