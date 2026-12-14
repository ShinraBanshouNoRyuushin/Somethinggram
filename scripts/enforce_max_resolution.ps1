$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class WinDisplayMax {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DEVMODEW {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
        public ushort dmSpecVersion; public ushort dmDriverVersion;
        public ushort dmSize; public ushort dmDriverExtra; public uint dmFields;
        public int dmPositionX; public int dmPositionY;
        public uint dmDisplayOrientation; public uint dmDisplayFixedOutput;
        public short dmColor; public short dmDuplex; public short dmYResolution;
        public short dmTTOption; public short dmCollate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
        public ushort dmLogPixels; public uint dmBitsPerPel;
        public uint dmPelsWidth; public uint dmPelsHeight;
        public uint dmDisplayFlags; public uint dmDisplayFrequency;
        public uint dmICMMethod; public uint dmICMIntent; public uint dmMediaType;
        public uint dmDitherType; public uint dmReserved1; public uint dmReserved2;
        public uint dmPanningWidth; public uint dmPanningHeight;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern bool EnumDisplaySettingsW(IntPtr dev, int modeNum, ref DEVMODEW dm);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int ChangeDisplaySettingsExW(IntPtr dev, ref DEVMODEW dm, IntPtr hwnd, uint flags, IntPtr lParam);
    public const int ENUM_CURRENT_SETTINGS = -1;
    public const uint CDS_UPDATEREGISTRY = 0x00000001;
    public const uint DM_BITSPERPEL = 0x00040000;
    public const uint DM_PELSWIDTH = 0x00080000;
    public const uint DM_PELSHEIGHT = 0x00100000;
    public const uint DM_DISPLAYFREQUENCY = 0x00400000;
}
'@

$dm = New-Object WinDisplayMax+DEVMODEW
$dm.dmSize = [uint16][System.Runtime.InteropServices.Marshal]::SizeOf($dm)
$best = $null
$bestArea = [uint64]0
for ($m = 0; [WinDisplayMax]::EnumDisplaySettingsW([IntPtr]::Zero, $m, [ref]$dm); $m++) {
    $area = [uint64]$dm.dmPelsWidth * [uint64]$dm.dmPelsHeight
    if ($area -gt $bestArea -or ($area -eq $bestArea -and $best -ne $null -and $dm.dmBitsPerPel -ge $best.dmBitsPerPel -and $dm.dmDisplayFrequency -ge $best.dmDisplayFrequency)) {
        $best = $dm
        $bestArea = $area
    }
    $dm = New-Object WinDisplayMax+DEVMODEW
    $dm.dmSize = [uint16][System.Runtime.InteropServices.Marshal]::SizeOf($dm)
}
if ($null -eq $best) { throw 'FATAL: EnumDisplaySettingsW returned zero display modes.' }

$best.dmFields = [WinDisplayMax]::DM_PELSWIDTH -bor [WinDisplayMax]::DM_PELSHEIGHT -bor [WinDisplayMax]::DM_BITSPERPEL -bor [WinDisplayMax]::DM_DISPLAYFREQUENCY
$rc = [WinDisplayMax]::ChangeDisplaySettingsExW([IntPtr]::Zero, [ref]$best, [IntPtr]::Zero, [WinDisplayMax]::CDS_UPDATEREGISTRY, [IntPtr]::Zero)

$cur = New-Object WinDisplayMax+DEVMODEW
$cur.dmSize = [uint16][System.Runtime.InteropServices.Marshal]::SizeOf($cur)
[void][WinDisplayMax]::EnumDisplaySettingsW([IntPtr]::Zero, [WinDisplayMax]::ENUM_CURRENT_SETTINGS, [ref]$cur)

Write-Host "[DISPLAY] ChangeDisplaySettingsExW rc=$rc | Active: $($cur.dmPelsWidth)x$($cur.dmPelsHeight)@$($cur.dmDisplayFrequency)Hz | Max Enumerated: $($best.dmPelsWidth)x$($best.dmPelsHeight)@$($best.dmDisplayFrequency)Hz"
if ($cur.dmPelsWidth -lt $best.dmPelsWidth -or $cur.dmPelsHeight -lt $best.dmPelsHeight) {
    throw "FATAL: Windows VM active resolution ($($cur.dmPelsWidth)x$($cur.dmPelsHeight)) is below enumerated max ($($best.dmPelsWidth)x$($best.dmPelsHeight))!"
}
if ($best.dmPelsWidth -gt 1024 -and $cur.dmPelsWidth -le 1024 -and $cur.dmPelsHeight -le 768) {
    throw 'FATAL: Windows VM remained stuck at 1024x768 despite higher supported display mode!'
}
