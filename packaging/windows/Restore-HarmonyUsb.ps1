# Run from an elevated Windows PowerShell. -CheckOnly needs no elevation.
[CmdletBinding()]
param([switch]$CheckOnly)

$ErrorActionPreference = 'Stop'
$env:PSModulePath = Join-Path $PSHOME 'Modules'

function Test-HarmonyPort {
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $pending = $client.ConnectAsync('169.254.1.2', 3074)
        return ($pending.Wait(1200) -and $client.Connected)
    } catch {
        return $false
    } finally {
        $client.Dispose()
    }
}

try {
    $devices = @(Get-CimInstance Win32_PnPEntity -Filter "PNPClass='Net'" -OperationTimeoutSec 8 |
        Where-Object { $_.Present -and $_.PNPDeviceID -like 'USB\VID_046D&PID_C11F\*' })
    if ($devices.Count -ne 1) {
        throw "Expected one connected Harmony USBLAN adapter. Found $($devices.Count)."
    }
    $device = $devices[0]
    Write-Host "Harmony USB: $($device.PNPDeviceID), PnP code $($device.ConfigManagerErrorCode)"
    if (Test-HarmonyPort) {
        Write-Host 'Harmony service is reachable.'
        exit 0
    }
    if ($CheckOnly) {
        Write-Host 'Harmony service is unreachable.'
        exit 2
    }
    $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Open Windows PowerShell as administrator and run the script again.'
    }
    Write-Host 'Restarting the Harmony USB device once...'
    $restart = Start-Process -FilePath (Join-Path ([Environment]::SystemDirectory) 'pnputil.exe') -ArgumentList @('/restart-device', ('"{0}"' -f $device.PNPDeviceID)) -WindowStyle Hidden -PassThru
    try {
        if (-not $restart.WaitForExit(20000)) {
            $restart.Kill()
            Write-Warning 'PnPUtil timed out. Windows may still be processing the restart.'
        } else {
            Write-Host "PnPUtil exit code: $($restart.ExitCode)"
        }
    } finally {
        $restart.Dispose()
    }
    $wait = [Diagnostics.Stopwatch]::StartNew()
    do {
        if (Test-HarmonyPort) {
            Write-Host 'Harmony service is reachable.'
            exit 0
        }
        Start-Sleep -Milliseconds 500
    } while ($wait.Elapsed.TotalSeconds -lt 20)
    Write-Warning 'Harmony service still unreachable. Try a direct USB port on the computer.'
    exit 2
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
}
