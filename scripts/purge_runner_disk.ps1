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
    'C:\vcpkg',
    'C:\tools\kotlinc',
    'C:\tools\php',
    'C:\tools\Apache24',
    'C:\selenium',
    'C:\SeleniumWebDrivers',
    'C:\Program Files\R',
    'C:\Program Files (x86)\R',
    'C:\ProgramData\Package Cache'
)

$procs = @()
foreach ($t in $targets) {
    if (Test-Path $t) {
        $procs += Start-Process -FilePath 'cmd.exe' -ArgumentList "/c rd /s /q `"$t`"" -WindowStyle Hidden -PassThru
    }
}

$wildcards = @(
    'C:\tools\nginx-*',
    'C:\rtools*',
    'C:\Program Files\Google\Chrome*',
    'C:\Program Files (x86)\Google\Chrome*',
    'C:\Program Files\Mozilla Firefox*',
    'C:\hostedtoolcache\windows\Go*',
    'C:\hostedtoolcache\windows\Ruby*',
    'C:\hostedtoolcache\windows\PyPy*',
    'C:\hostedtoolcache\windows\Java_*',
    'C:\hostedtoolcache\windows\NuGet*'
)
foreach ($w in $wildcards) {
    Get-Item $w -ErrorAction SilentlyContinue | ForEach-Object {
        $procs += Start-Process -FilePath 'cmd.exe' -ArgumentList "/c rd /s /q `"$($_.FullName)`"" -WindowStyle Hidden -PassThru
    }
}
Get-ChildItem 'C:\ProgramData\Microsoft\VisualStudio\Packages' -Exclude _Instances -ErrorAction SilentlyContinue | ForEach-Object {
    $procs += Start-Process -FilePath 'cmd.exe' -ArgumentList "/c rd /s /q `"$($_.FullName)`"" -WindowStyle Hidden -PassThru
}

if ($procs.Count -gt 0) {
    $procs | Wait-Process -ErrorAction SilentlyContinue
}

$after = (Get-PSDrive C).Free / 1GB
Write-Host ("[TSB Disk Purge] Free C:\ space: {0:N1} GB -> {1:N1} GB" -f $before, $after)
exit 0
