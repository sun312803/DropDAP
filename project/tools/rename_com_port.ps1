# Renames the DropDAP virtual COM port from "USB Serial Device (COMx)" to
# "DropDAP Virtual COM Port (COMx)" on this PC.
#
# Windows' inbox usbser.inf names every CDC port "USB Serial Device" and ignores
# the name the device reports, so the friendly name is set per device instance
# instead. Needs administrator rights; the name survives replugging and reboots.
# Run it again if the port gets a new COM number.
param([string]$Name = 'DropDAP Virtual COM Port', [switch]$List)

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $List -and -not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Please run as administrator (right click -> Run as administrator).' -ForegroundColor Red
    exit 1
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class SetupApi
{
    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA
    {
        public int cbSize;
        public Guid ClassGuid;
        public int DevInst;
        public IntPtr Reserved;
    }

    public const int DIGCF_PRESENT = 0x02;
    public const int DIGCF_ALLCLASSES = 0x04;
    public const int SPDRP_FRIENDLYNAME = 0x0C;

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern IntPtr SetupDiGetClassDevs(IntPtr classGuid, string enumerator, IntPtr hwnd, int flags);

    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiEnumDeviceInfo(IntPtr set, int index, ref SP_DEVINFO_DATA data);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern bool SetupDiGetDeviceInstanceId(IntPtr set, ref SP_DEVINFO_DATA data, StringBuilder id, int size, out int required);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern bool SetupDiSetDeviceRegistryProperty(IntPtr set, ref SP_DEVINFO_DATA data, int property, byte[] buffer, int size);

    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
}
'@

$set = [SetupApi]::SetupDiGetClassDevs([IntPtr]::Zero, 'USB', [IntPtr]::Zero, [SetupApi]::DIGCF_PRESENT -bor [SetupApi]::DIGCF_ALLCLASSES)
$done = 0
for ($i = 0; ; $i++) {
    $data = New-Object SetupApi+SP_DEVINFO_DATA
    $data.cbSize = [Runtime.InteropServices.Marshal]::SizeOf($data)
    if (-not [SetupApi]::SetupDiEnumDeviceInfo($set, $i, [ref]$data)) { break }

    $sb = New-Object Text.StringBuilder 512
    $req = 0
    [void][SetupApi]::SetupDiGetDeviceInstanceId($set, [ref]$data, $sb, $sb.Capacity, [ref]$req)
    $id = $sb.ToString()
    # interface 0 of the DropDAP composite device = the cdc port
    if ($id -notmatch '^USB\\VID_2E3C&PID_57D0&MI_00\\') { continue }

    $port = (Get-ItemProperty "HKLM:\SYSTEM\CurrentControlSet\Enum\$id\Device Parameters" -ErrorAction SilentlyContinue).PortName
    $friendly = if ($port) { "$Name ($port)" } else { $Name }
    if ($List) { Write-Host "found $id, would rename to: $friendly"; $done++; continue }
    $bytes = [Text.Encoding]::Unicode.GetBytes($friendly + [char]0)
    if ([SetupApi]::SetupDiSetDeviceRegistryProperty($set, [ref]$data, [SetupApi]::SPDRP_FRIENDLYNAME, $bytes, $bytes.Length)) {
        Write-Host "renamed $id -> $friendly" -ForegroundColor Green
        $done++
    }
    else {
        Write-Host "failed on $id, error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" -ForegroundColor Red
    }
}
[void][SetupApi]::SetupDiDestroyDeviceInfoList($set)
if ($done -eq 0) { Write-Host 'No DropDAP COM port found. Is the DropDAP plugged in?' -ForegroundColor Yellow }
