$ErrorActionPreference = 'SilentlyContinue'
$before = (Get-PSDrive C).Free / 1GB
Get-Service docker | Stop-Service
wsl --shutdown 2>$null

$targets = @(
    'C:\Android\android-sdk',
    'C:\Program Files\dotnet',
    'C:\Miniconda',
    'C:\msys64',
    "$env:USERPROFILE\.cargo",
    "$env:USERPROFILE\.rustup",
    "$env:LOCALAPPDATA\Docker",
    'C:\ProgramData\DockerDesktop',
    'C:\Program Files\PostgreSQL',
    'C:\PostgreSQL',
    'C:\Program Files\MongoDB',
    'C:\Program Files\MySQL',
    'C:\ghcup',
    'C:\cabal',
    'C:\Program Files\LLVM',
    'C:\vcpkg',
    'C:\tools\kotlinc',
    'C:\tools\php',
    'C:\tools\Apache24',
    'C:\tools\nginx-*',
    'C:\selenium',
    'C:\SeleniumWebDrivers',
    'C:\Program Files\R',
    'C:\Program Files (x86)\R',
    'C:\rtools*',
    'C:\Program Files\Google\Chrome*',
    'C:\Program Files (x86)\Google\Chrome*',
    'C:\Program Files\Mozilla Firefox*',
    'C:\ProgramData\Package Cache'
)
foreach ($t in $targets) {
    Remove-Item $t -Recurse -Force -ErrorAction SilentlyContinue
}
Get-ChildItem 'C:\ProgramData\Microsoft\VisualStudio\Packages' -Exclude _Instances | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item C:\hostedtoolcache\windows\Go*, C:\hostedtoolcache\windows\Ruby*, C:\hostedtoolcache\windows\PyPy*, C:\hostedtoolcache\windows\Java_*, C:\hostedtoolcache\windows\NuGet* -Recurse -Force -ErrorAction SilentlyContinue

$after = (Get-PSDrive C).Free / 1GB
Write-Host ("[TSB Disk Purge] Free C:\ space: {0:N1} GB -> {1:N1} GB" -f $before, $after)
exit 0
