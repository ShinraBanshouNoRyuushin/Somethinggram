param(
    [string]$Arch = 'x64',
    [string]$Sdk = '10.0.26100.0',
    [string]$Toolset = '14.44'
)
$ErrorActionPreference = 'Stop'

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found at $vswhere"
}
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw "No Visual Studio installation with VC.Tools found"
}
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvarsall.bat'
Write-Host "[TSB MSVC] Using $vcvars (arch=$Arch, sdk=$Sdk, toolset=$Toolset)"

$beforePaths = @{}
foreach ($p in ($env:PATH -split ';')) {
    if ($p) { $beforePaths[$p.TrimEnd('\').ToLowerInvariant()] = $true }
}

$argsList = "$Arch $Sdk -vcvars_ver=$Toolset"
$cmdLine = "`"$vcvars`" $argsList && set"
$output = cmd /c $cmdLine 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "[TSB MSVC] Fallback without explicit toolset pin (using installed default VC toolset)..."
    $cmdLine = "`"$vcvars`" $Arch $Sdk && set"
    $output = cmd /c $cmdLine 2>&1
    if ($LASTEXITCODE -ne 0) {
        $cmdLine = "`"$vcvars`" $Arch && set"
        $output = cmd /c $cmdLine 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw "vcvarsall.bat failed: $output"
        }
    }
}

$newPaths = @()
$envLines = @()
foreach ($line in $output) {
    if ($line -match '^([^=]+)=(.*)$') {
        $k = $matches[1]
        $v = $matches[2]
        if ($k -ieq 'PSModulePath') { continue }
        if ($k -eq 'Path' -or $k -eq 'PATH') {
            foreach ($p in ($v -split ';')) {
                $clean = $p.Trim()
                if (-not $clean) { continue }
                if ($clean -match 'WindowsApps') { continue }
                $norm = $clean.TrimEnd('\').ToLowerInvariant()
                if (-not $beforePaths.ContainsKey($norm)) {
                    $newPaths += $clean
                    $beforePaths[$norm] = $true
                }
            }
        } else {
            $envLines += "$k=$v"
        }
    }
}
if ($newPaths.Count -gt 0) {
    # GitHub Actions prepends each GITHUB_PATH line sequentially, which reverses order;
    # reverse here so VS 2022 MSBuild 17.x / VC Tools stay ahead of .NET Framework 4.0.
    [Array]::Reverse($newPaths)
    Add-Content -Path $env:GITHUB_PATH -Value $newPaths
}
Add-Content -Path $env:GITHUB_ENV -Value $envLines
Write-Host "[TSB MSVC] Exported $($envLines.Count) MSVC env vars and $($newPaths.Count) new PATH entries cleanly (preserving Python PATH)."
