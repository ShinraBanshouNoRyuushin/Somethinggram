param(
    [Parameter(Mandatory=$true)][string]$ExePath,
    [Parameter(Mandatory=$true)][string]$WorkDir,
    [Parameter(Mandatory=$true)][string]$OutDir,
    [ValidateSet('before_fix', 'after_fix')][string]$Mode = 'before_fix'
)

$ErrorActionPreference = 'Continue'
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Write-Host "=== [GATE 12] Pseudo-Interactive Live Windows VM LBBDSA ($Mode) ===" -ForegroundColor Cyan
Write-Host "  ExePath : $ExePath"
Write-Host "  WorkDir : $WorkDir"
Write-Host "  OutDir  : $OutDir"

# 1. Provision Dual Named Windows Virtual NICs (Virtual-WiFi-NIC 10.200.1.2/24 & Virtual-USB-Tether-NIC 10.200.2.2/24)
#    via native Windows KM-TEST Loopback Adapter (root\netloop) using Win32 SetupAPI + NewDev.dll
$nicsProvisioned = $false
try {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class KmTestLoopbackInstaller {
    private static readonly Guid GUID_DEVCLASS_NET = new Guid("4d36e972-e325-11ce-bfc1-08002be10318");

    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA {
        public uint cbSize;
        public Guid ClassGuid;
        public uint DevInst;
        public IntPtr Reserved;
    }

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid ClassGuid, IntPtr hwndParent);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool SetupDiCreateDeviceInfoW(
        IntPtr DeviceInfoSet, string DeviceName, ref Guid ClassGuid,
        string DeviceDescription, IntPtr hwndParent, uint CreationFlags,
        ref SP_DEVINFO_DATA DeviceInfoData);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool SetupDiSetDeviceRegistryPropertyW(
        IntPtr DeviceInfoSet, ref SP_DEVINFO_DATA DeviceInfoData,
        uint Property, byte[] PropertyBuffer, uint PropertyBufferSize);

    [DllImport("setupapi.dll", SetLastError = true)]
    static extern bool SetupDiCallClassInstaller(
        uint InstallFunction, IntPtr DeviceInfoSet, ref SP_DEVINFO_DATA DeviceInfoData);

    [DllImport("setupapi.dll", SetLastError = true)]
    static extern bool SetupDiDestroyDeviceInfoList(IntPtr DeviceInfoSet);

    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool UpdateDriverForPlugAndPlayDevicesW(
        IntPtr hwndParent, string HardwareId, string FullInfPath,
        uint InstallFlags, out bool bRebootRequired);

    public static bool InstallOne() {
        Guid g = GUID_DEVCLASS_NET;
        IntPtr hSet = SetupDiCreateDeviceInfoList(ref g, IntPtr.Zero);
        if (hSet == new IntPtr(-1)) return false;
        try {
            SP_DEVINFO_DATA did = new SP_DEVINFO_DATA();
            did.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVINFO_DATA));
            if (!SetupDiCreateDeviceInfoW(hSet, "Net", ref g, null, IntPtr.Zero, 0x00000001, ref did)) return false;
            string hwId = "*msloop\0\0";
            byte[] buf = System.Text.Encoding.Unicode.GetBytes(hwId);
            if (!SetupDiSetDeviceRegistryPropertyW(hSet, ref did, 1, buf, (uint)buf.Length)) return false;
            if (!SetupDiCallClassInstaller(0x00000019, hSet, ref did)) return false;
            bool reboot;
            string inf = Environment.ExpandEnvironmentVariables(@"%SystemRoot%\inf\netloop.inf");
            return UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, "*msloop", inf, 0x00000001, out reboot);
        } finally {
            SetupDiDestroyDeviceInfoList(hSet);
        }
    }
}
'@ -ErrorAction Stop

    $existingBefore = @(Get-NetAdapter | Where-Object { $_.InterfaceDescription -like '*KM-TEST*' -or $_.Name -in @('Virtual-WiFi-NIC', 'Virtual-USB-Tether-NIC') })
    $needed = 2 - $existingBefore.Count
    for ($i = 0; $i -lt $needed; $i++) {
        $okInst = [KmTestLoopbackInstaller]::InstallOne()
        Write-Host "[NIC] Installed KM-TEST Loopback Adapter #$($i+1): ok=$okInst"
        Start-Sleep -Seconds 2
    }

    $kmAdapters = @(Get-NetAdapter | Where-Object { $_.InterfaceDescription -like '*KM-TEST*' -or $_.Name -in @('Virtual-WiFi-NIC', 'Virtual-USB-Tether-NIC') } | Sort-Object ifIndex)
    if ($kmAdapters.Count -ge 2) {
        if ($kmAdapters[0].Name -ne 'Virtual-WiFi-NIC') {
            Rename-NetAdapter -Name $kmAdapters[0].Name -NewName 'Virtual-WiFi-NIC' -ErrorAction SilentlyContinue
        }
        if ($kmAdapters[1].Name -ne 'Virtual-USB-Tether-NIC') {
            Rename-NetAdapter -Name $kmAdapters[1].Name -NewName 'Virtual-USB-Tether-NIC' -ErrorAction SilentlyContinue
        }
        Start-Sleep -Seconds 1
        Remove-NetIPAddress -InterfaceAlias 'Virtual-WiFi-NIC' -AddressFamily IPv4 -Confirm:$false -ErrorAction SilentlyContinue
        Remove-NetIPAddress -InterfaceAlias 'Virtual-USB-Tether-NIC' -AddressFamily IPv4 -Confirm:$false -ErrorAction SilentlyContinue
        New-NetIPAddress -InterfaceAlias 'Virtual-WiFi-NIC' -IPAddress '10.200.1.2' -PrefixLength 24 -ErrorAction Stop | Out-Null
        New-NetIPAddress -InterfaceAlias 'Virtual-USB-Tether-NIC' -IPAddress '10.200.2.2' -PrefixLength 24 -ErrorAction Stop | Out-Null
        $nicsProvisioned = $true
        Write-Host '[NIC PASS] Provisioned Virtual-WiFi-NIC (10.200.1.2/24) & Virtual-USB-Tether-NIC (10.200.2.2/24)!' -ForegroundColor Green
        Get-NetAdapter -Name 'Virtual-WiFi-NIC','Virtual-USB-Tether-NIC' | Format-Table Name, InterfaceDescription, Status, ifIndex -AutoSize
    } else {
        Write-Host "[NIC WARN] Only $($kmAdapters.Count) KM-TEST adapters visible after install." -ForegroundColor Yellow
    }
} catch {
    Write-Host "[NIC WARN] Dual Virtual NIC provisioning failed: $($_.Exception.Message)" -ForegroundColor Yellow
}

# Capture baseline Get-NetAdapterStatistics
$statsBefore = @{}
if ($nicsProvisioned) {
    foreach ($alias in @('Virtual-WiFi-NIC', 'Virtual-USB-Tether-NIC')) {
        $st = Get-NetAdapterStatistics -Name $alias -ErrorAction SilentlyContinue
        if ($st) {
            $statsBefore[$alias] = @{
                ReceivedBytes = [int64]$st.ReceivedBytes
                SentBytes     = [int64]$st.SentBytes
            }
        }
    }
}

# 2. Ensure Python Pillow + pywinauto and ffmpeg are present
python -m pip install --quiet --disable-pip-version-check pillow pywinauto 2>&1 | Out-Null
$ffmpegExe = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
if (-not $ffmpegExe) {
    Write-Host '[FFMPEG] Installing ffmpeg via choco...' -ForegroundColor Yellow
    choco install ffmpeg -y --no-progress | Out-Null
    $ffmpegExe = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
}
if (-not $ffmpegExe) { $ffmpegExe = 'ffmpeg' }
Write-Host "[TOOLS] ffmpeg=$ffmpegExe"

# 3. Run Pseudo-Interactive Live Windows VM Driver
$driverScript = Join-Path $PSScriptRoot 'lbbdsa_pseudo_driver.py'
$pyArgs = @(
    $driverScript,
    '--exe', $ExePath,
    '--workdir', $WorkDir,
    '--outdir', $OutDir,
    '--ffmpeg', $ffmpegExe,
    '--mode', $Mode,
    '--wifi-ip', '10.200.1.2',
    '--usb-ip', '10.200.2.2'
)
if ($nicsProvisioned) { $pyArgs += '--nics-provisioned' }

& python @pyArgs
$driverExit = $LASTEXITCODE

# 4. Capture post-run Get-NetAdapterStatistics delta
$statsDelta = @{}
if ($nicsProvisioned) {
    foreach ($alias in @('Virtual-WiFi-NIC', 'Virtual-USB-Tether-NIC')) {
        $st = Get-NetAdapterStatistics -Name $alias -ErrorAction SilentlyContinue
        if ($st -and $statsBefore.ContainsKey($alias)) {
            $statsDelta[$alias] = @{
                rx_delta_bytes = ([int64]$st.ReceivedBytes - $statsBefore[$alias].ReceivedBytes)
                tx_delta_bytes = ([int64]$st.SentBytes - $statsBefore[$alias].SentBytes)
            }
        }
    }
}
$statsDelta | ConvertTo-Json -Depth 4 | Out-File (Join-Path $OutDir 'lbbdsa_nic_stats.json') -Encoding UTF8

Write-Host "=== [GATE 12] Driver finished with exit code $driverExit ===" -ForegroundColor Cyan
if (Test-Path (Join-Path $OutDir 'lbbdsa_live_issues.md')) {
    Get-Content (Join-Path $OutDir 'lbbdsa_live_issues.md')
}
exit $driverExit
