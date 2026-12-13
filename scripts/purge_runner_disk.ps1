$ErrorActionPreference = 'SilentlyContinue'
$before = (Get-PSDrive C).Free / 1GB
$targets = @(
    'C:\Android\android-sdk',
    'C:\Program Files\dotnet',
    'C:\Miniconda',
    'C:\msys64',
    'C:\vcpkg',
    'C:\ghcup'
)
foreach ($t in $targets) {
    if (Test-Path $t) {
        cmd.exe /c "rd /s /q `"$t`"" 2>$null
    }
}
$after = (Get-PSDrive C).Free / 1GB
Write-Host ("[TSB Disk Purge] Free C:\ space: {0:N1} GB -> {1:N1} GB" -f $before, $after)
exit 0
