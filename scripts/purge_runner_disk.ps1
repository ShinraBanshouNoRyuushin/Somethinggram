$ErrorActionPreference = 'SilentlyContinue'
$before = (Get-PSDrive C).Free / 1GB
$targets = @(
    'C:\Android\android-sdk',
    'C:\Android',
    'C:\Program Files\dotnet',
    'C:\Miniconda',
    'C:\msys64',
    'C:\vcpkg',
    'C:\ghcup',
    'C:\cabal',
    'C:\Strawberry',
    'C:\Julia',
    'C:\SeleniumWebDrivers',
    'C:\cobertura-2.1.1',
    'C:\rtools44',
    'C:\rtools45',
    'C:\ProgramData\chocolatey',
    'C:\Program Files\PostgreSQL',
    'C:\Program Files\MySQL',
    'C:\Program Files\MongoDB',
    'C:\Program Files\LLVM',
    'C:\Program Files\Amazon',
    'C:\Program Files\Microsoft SDKs\Azure',
    'C:\hostedtoolcache\windows\CodeQL',
    'C:\hostedtoolcache\windows\Java_Temurin-Hotspot_jdk',
    'C:\hostedtoolcache\windows\Java_Adopt_jdk',
    'C:\hostedtoolcache\windows\Ruby',
    'C:\hostedtoolcache\windows\PyPy',
    'C:\hostedtoolcache\windows\go',
    'C:\hostedtoolcache\windows\node'
)
foreach ($t in $targets) {
    if (Test-Path $t) {
        cmd.exe /c "rd /s /q `"$t`"" 2>$null
    }
}
$after = (Get-PSDrive C).Free / 1GB
Write-Host ("[TSB Disk Purge] Free C:\ space: {0:N1} GB -> {1:N1} GB" -f $before, $after)
exit 0
