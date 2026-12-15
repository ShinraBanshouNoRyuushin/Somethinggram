<#
.SYNOPSIS
    ci_win_disk_guard.ps1 — Universal Toolchain-Safe Windows VM Space Check & Early-Exit Clearance Guard (v2.1).
.DESCRIPTION
    Canonical Control Division utility (Private-Control-Repository/scripts/ci_win_disk_guard.ps1).
    Enforces fast threshold-first Windows VM disk space checks and tiered parallel clearance
    across all GitHub Actions Windows runs without ever breaking active repo toolchains or 7-Zip PATH.

    Hardened fixes in v2.1 (generalized from TeleStreamBot v2 + bug fixes):
      1. Fast Threshold Skip (<1s): Checks free C:\ space first; skips cleanup completely if >= MinFreeGb.
      2. Deduplicated Largest-First Targets: Removes duplicate nested paths (e.g. C:\Android\android-sdk
         vs C:\Android) and purges the largest single-hit SDKs first to cross MinFreeGb rapidly.
      3. Never-Touch Protected List: Never deletes 7-Zip, Visual Studio, Windows Kits, Python, or Node runtime.
      4. True Early-Exit Parallel Clearance (MaxParallel=8): Continuously polls free space while workers
         run and immediately terminates remaining background rd workers the instant MinFreeGb is met.
      5. PowerShell 5.1 & PowerShell 7 Safe Worker Termination: Uses Process.Kill($true) on .NET Core / pwsh
         with automatic fallback to `taskkill /F /T /PID` on Windows PowerShell 5.1 + Dispose() (zero orphans/leaks).
      6. Consistent Toolchain Tagging: Both C:\ghcup and C:\cabal share Tag='haskell' so -KeepToolchains haskell works.
      7. Self-Healing 7-Zip PATH + Critical Low-Disk Fail-Fast (-CriticalMinGb) + GITHUB_STEP_SUMMARY log.
#>
param(
    [double]$MinFreeGb = 25.0,
    [double]$CriticalMinGb = 10.0,
    [string[]]$KeepToolchains = @(),
    [int]$MaxParallel = 8
)

$ErrorActionPreference = 'Continue'
$keepSet = @{}
foreach ($k in $KeepToolchains) {
    if ($k) { $keepSet[$k.Trim().ToLowerInvariant()] = $true }
}

function Get-FreeGb {
    return [math]::Round(((Get-PSDrive C).Free / 1GB), 2)
}

function Stop-RemainingWorkers {
    param([System.Collections.Generic.List[System.Diagnostics.Process]]$Workers)
    foreach ($p in $Workers) {
        try {
            if (-not $p.HasExited) {
                $killed = $false
                try {
                    # PowerShell 7 / .NET 5+ process-tree kill
                    $p.Kill($true)
                    $killed = $true
                } catch {
                    # Windows PowerShell 5.1 fallback: kill entire process tree via taskkill
                    try {
                        & cmd.exe /c "taskkill /F /T /PID $($p.Id) >nul 2>&1" | Out-Null
                        $killed = $true
                    } catch {}
                }
                if (-not $killed -and -not $p.HasExited) {
                    try { $p.Kill() } catch {}
                }
                try { [void]$p.WaitForExit(2000) } catch {}
            }
        } catch {}
        finally {
            try { $p.Dispose() } catch {}
        }
    }
    $Workers.Clear()
}

function Remove-ExitedWorkers {
    param([System.Collections.Generic.List[System.Diagnostics.Process]]$Workers)
    for ($i = $Workers.Count - 1; $i -ge 0; $i--) {
        $p = $Workers[$i]
        $exited = $true
        try { $exited = $p.HasExited } catch { $exited = $true }
        if ($exited) {
            try { $p.Dispose() } catch {}
            $Workers.RemoveAt($i)
        }
    }
}

function Invoke-ParallelPurge {
    param([array]$Entries, [double]$TargetGb, [bool]$StopAtTarget)
    $active = [System.Collections.Generic.List[System.Diagnostics.Process]]::new()
    foreach ($entry in $Entries) {
        if ($StopAtTarget -and (Get-FreeGb) -ge $TargetGb) {
            Write-Host ("[DISK GUARD] Early-exit: target {0:N1} GB reached ({1:N2} GB free). Stopping remaining workers." -f $TargetGb, (Get-FreeGb))
            Stop-RemainingWorkers -Workers $active
            return
        }
        $tag = $entry.Tag.ToLowerInvariant()
        if ($keepSet.ContainsKey($tag)) {
            Write-Host ("[DISK GUARD] Keeping protected toolchain '{0}': {1}" -f $tag, $entry.Path)
            continue
        }
        if (-not (Test-Path -LiteralPath $entry.Path)) {
            continue
        }
        while ($active.Count -ge $MaxParallel) {
            if ($StopAtTarget -and (Get-FreeGb) -ge $TargetGb) {
                Write-Host ("[DISK GUARD] Early-exit mid-wait: target {0:N1} GB reached ({1:N2} GB free). Stopping remaining workers." -f $TargetGb, (Get-FreeGb))
                Stop-RemainingWorkers -Workers $active
                return
            }
            Start-Sleep -Milliseconds 250
            Remove-ExitedWorkers -Workers $active
        }
        Write-Host ("[DISK GUARD] Purging ({0}/{1}): {2}" -f $entry.Tier, $tag, $entry.Path)
        $psi = [System.Diagnostics.ProcessStartInfo]::new()
        $psi.FileName = 'cmd.exe'
        $psi.Arguments = "/c rd /s /q `"$($entry.Path)`" >nul 2>&1"
        $psi.UseShellExecute = $false
        $psi.CreateNoWindow = $true
        $proc = [System.Diagnostics.Process]::Start($psi)
        if ($null -ne $proc) { $active.Add($proc) }
    }
    while ($active.Count -gt 0) {
        if ($StopAtTarget -and (Get-FreeGb) -ge $TargetGb) {
            Write-Host ("[DISK GUARD] Early-exit drain: target {0:N1} GB reached ({1:N2} GB free). Stopping remaining workers." -f $TargetGb, (Get-FreeGb))
            Stop-RemainingWorkers -Workers $active
            return
        }
        Start-Sleep -Milliseconds 250
        Remove-ExitedWorkers -Workers $active
    }
}

$beforeGb = Get-FreeGb
Write-Host ("[DISK GUARD] Initial C:\ free space: {0:N2} GB (threshold: {1:N1} GB, critical: {2:N1} GB)" -f $beforeGb, $MinFreeGb, $CriticalMinGb)

$actionTaken = 'SKIPPED (threshold already met)'
if ($beforeGb -lt $MinFreeGb) {
    $actionTaken = 'PURGED (early-exit)'

    # Tier 1: Largest universally unused SDKs first (deduplicated — no nested Android/android-sdk collision)
    $tier1 = @(
        @{ Tier = 'Tier1'; Tag = 'android';   Path = 'C:\Android' },
        @{ Tier = 'Tier1'; Tag = 'codeql';    Path = 'C:\hostedtoolcache\windows\CodeQL' },
        @{ Tier = 'Tier1'; Tag = 'haskell';   Path = 'C:\ghcup' },
        @{ Tier = 'Tier1'; Tag = 'java';      Path = 'C:\hostedtoolcache\windows\Java_Temurin-Hotspot_jdk' },
        @{ Tier = 'Tier1'; Tag = 'java';      Path = 'C:\hostedtoolcache\windows\Java_Adopt_jdk' },
        @{ Tier = 'Tier1'; Tag = 'perl';      Path = 'C:\Strawberry' },
        @{ Tier = 'Tier1'; Tag = 'azure';     Path = 'C:\Program Files\Microsoft SDKs\Azure' },
        @{ Tier = 'Tier1'; Tag = 'postgres';  Path = 'C:\Program Files\PostgreSQL' },
        @{ Tier = 'Tier1'; Tag = 'mysql';     Path = 'C:\Program Files\MySQL' },
        @{ Tier = 'Tier1'; Tag = 'mongodb';   Path = 'C:\Program Files\MongoDB' },
        @{ Tier = 'Tier1'; Tag = 'aws';       Path = 'C:\Program Files\Amazon' },
        @{ Tier = 'Tier1'; Tag = 'rtools';    Path = 'C:\rtools44' },
        @{ Tier = 'Tier1'; Tag = 'rtools';    Path = 'C:\rtools45' },
        @{ Tier = 'Tier1'; Tag = 'julia';     Path = 'C:\Julia' },
        @{ Tier = 'Tier1'; Tag = 'ruby';      Path = 'C:\hostedtoolcache\windows\Ruby' },
        @{ Tier = 'Tier1'; Tag = 'pypy';      Path = 'C:\hostedtoolcache\windows\PyPy' },
        @{ Tier = 'Tier1'; Tag = 'haskell';   Path = 'C:\cabal' },
        @{ Tier = 'Tier1'; Tag = 'selenium';  Path = 'C:\SeleniumWebDrivers' },
        @{ Tier = 'Tier1'; Tag = 'cobertura'; Path = 'C:\cobertura-2.1.1' }
    )
    Invoke-ParallelPurge -Entries $tier1 -TargetGb $MinFreeGb -StopAtTarget $true

    # Tier 2: Optional toolchains (only if still below MinFreeGb AND not protected by -KeepToolchains)
    # NEVER touches 7-Zip, Visual Studio, Windows Kits, Python, or Node runtime.
    if ((Get-FreeGb) -lt $MinFreeGb) {
        $tier2 = @(
            @{ Tier = 'Tier2'; Tag = 'dotnet';    Path = 'C:\Program Files\dotnet' },
            @{ Tier = 'Tier2'; Tag = 'miniconda'; Path = 'C:\Miniconda' },
            @{ Tier = 'Tier2'; Tag = 'go';        Path = 'C:\hostedtoolcache\windows\go' },
            @{ Tier = 'Tier2'; Tag = 'llvm';      Path = 'C:\Program Files\LLVM' },
            @{ Tier = 'Tier2'; Tag = 'msys64';    Path = 'C:\msys64' },
            @{ Tier = 'Tier2'; Tag = 'vcpkg';     Path = 'C:\vcpkg' }
        )
        Invoke-ParallelPurge -Entries $tier2 -TargetGb $MinFreeGb -StopAtTarget $true
    }
}

# Self-healing 7-Zip PATH preservation (prevents Chocolatey/PATH purge regressions)
if (-not (Get-Command 7z -ErrorAction SilentlyContinue) -and (Test-Path 'C:\Program Files\7-Zip\7z.exe')) {
    if ($env:GITHUB_PATH) {
        Add-Content -Path $env:GITHUB_PATH -Value 'C:\Program Files\7-Zip'
    }
    $env:PATH = "C:\Program Files\7-Zip;$env:PATH"
    Write-Host '[DISK GUARD] Restored C:\Program Files\7-Zip to PATH and GITHUB_PATH.'
}

$afterGb = Get-FreeGb
$reclaimedGb = [math]::Round(($afterGb - $beforeGb), 2)
Write-Host ("[DISK GUARD] Final C:\ free space: {0:N2} GB (action: {1}, reclaimed: +{2:N2} GB)" -f $afterGb, $actionTaken, $reclaimedGb)

if ($env:GITHUB_STEP_SUMMARY) {
    $summary = @(
        "### Windows VM Disk Guard (v2.1)",
        "- **Action:** $actionTaken",
        "- **C:\ Free Space:** ${beforeGb} GB -> **${afterGb} GB** (+${reclaimedGb} GB)",
        "- **Threshold / Critical:** ${MinFreeGb} GB / ${CriticalMinGb} GB | **KeepToolchains:** $(if ($KeepToolchains.Count -gt 0) { $KeepToolchains -join ', ' } else { '(default protected set)' })",
        ""
    )
    Add-Content -Path $env:GITHUB_STEP_SUMMARY -Value ($summary -join "`n")
}

if ($afterGb -lt $CriticalMinGb) {
    Write-Error ("[DISK GUARD] CRITICAL: Only {0:N2} GB free on C:\ (below critical floor {1:N1} GB)!" -f $afterGb, $CriticalMinGb)
    exit 1
}
exit 0
