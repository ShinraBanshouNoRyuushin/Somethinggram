<#
.SYNOPSIS
    ci_win_disk_guard.ps1 — Universal Toolchain-Safe Windows VM Space Check & Early-Exit Clearance Guard.
.DESCRIPTION
    Enforces fast threshold-first Windows VM disk space checks and tiered parallel clearance
    across GitHub Actions Windows runs without ever breaking active repo toolchains or 7-Zip PATH.

    v2 Early-Exit & Largest-First Optimization:
      1. Fast Threshold Skip (<1s): Checks free C:\ space first; skips cleanup completely if >= MinFreeGb.
      2. Deduplicated Largest-First Targets: Removes duplicate nested paths (e.g. C:\Android\android-sdk
         vs C:\Android) and purges the largest single-hit SDKs first to cross MinFreeGb rapidly.
      3. Never-Touch Protected List: Never deletes 7-Zip, Visual Studio, Windows Kits, Python, or Node runtime.
      4. True Early-Exit Parallel Clearance (MaxParallel=8): Continuously polls free space while workers
         run and immediately terminates remaining background rd workers the instant MinFreeGb is met.
      5. Self-Healing 7-Zip PATH + Critical Low-Disk Fail-Fast (-CriticalMinGb) + GITHUB_STEP_SUMMARY log.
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
                $p.Kill($true)
            }
        } catch {}
    }
    $Workers.Clear()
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
            Write-Host "[DISK GUARD] Preserving requested toolchain '$($entry.Tag)': $($entry.Path)"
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
            for ($i = $active.Count - 1; $i -ge 0; $i--) {
                if ($active[$i].HasExited) { $active.RemoveAt($i) }
            }
        }
        Write-Host "[DISK GUARD] Purging ($($entry.Tier)): $($entry.Path)"
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = 'cmd.exe'
        $psi.Arguments = "/c rd /s /q `"$($entry.Path)`""
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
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
        for ($i = $active.Count - 1; $i -ge 0; $i--) {
            if ($active[$i].HasExited) { $active.RemoveAt($i) }
        }
    }
}

$beforeGb = Get-FreeGb
Write-Host ("[DISK GUARD] Initial C:\ free space: {0:N2} GB (threshold: {1:N1} GB, critical floor: {2:N1} GB)" -f $beforeGb, $MinFreeGb, $CriticalMinGb)

$actionTaken = 'SKIPPED (threshold already met)'
if ($beforeGb -lt $MinFreeGb) {
    $actionTaken = 'PURGED (early-exit)'

    # Tier 1: Largest universally unused SDKs first (deduplicated)
    $tier1 = @(
        @{ Tier = 'Tier1'; Tag = 'android';   Path = 'C:\Android' },
        @{ Tier = 'Tier1'; Tag = 'codeql';    Path = 'C:\hostedtoolcache\windows\CodeQL' },
        @{ Tier = 'Tier1'; Tag = 'ghcup';     Path = 'C:\ghcup' },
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

# Self-healing 7-Zip PATH preservation
if (-not (Get-Command 7z -ErrorAction SilentlyContinue) -and (Test-Path 'C:\Program Files\7-Zip\7z.exe')) {
    if ($env:GITHUB_PATH) {
        Add-Content -Path $env:GITHUB_PATH -Value 'C:\Program Files\7-Zip'
    }
    $env:PATH = "C:\Program Files\7-Zip;$env:PATH"
    Write-Host '[DISK GUARD] Restored C:\Program Files\7-Zip to PATH and GITHUB_PATH.'
}

$afterGb = Get-FreeGb
$reclaimedGb = [math]::Round(($afterGb - $beforeGb), 2)
Write-Host ("[DISK GUARD] Result ({0}): C:\ free space {1:N2} GB -> {2:N2} GB (delta: +{3:N2} GB)" -f $actionTaken, $beforeGb, $afterGb, $reclaimedGb)

if ($env:GITHUB_STEP_SUMMARY) {
    "- **Windows VM Disk Guard:** ``$actionTaken`` | ``$beforeGb GB -> $afterGb GB`` (threshold ``$MinFreeGb GB``)" | Out-File -FilePath $env:GITHUB_STEP_SUMMARY -Encoding utf8 -Append
}

if ($afterGb -lt $CriticalMinGb) {
    Write-Host "::error::Windows VM Disk Guard FAILED: C:\ free space ($afterGb GB) is below critical floor ($CriticalMinGb GB)."
    exit 1
}
exit 0
