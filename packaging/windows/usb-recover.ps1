# Only the Harmony device is affected. Run from an elevated Windows PowerShell.
# The legacy driver does not answer a PnP disable request while it waits for the remote, so
# the script never sends one. It enables only a device that is actually disabled, does
# nothing when the adapter already has an address, and otherwise reports what the user has
# to do: connect the remote so that the USB icon shows, then reconnect the cable — that is
# the moment the driver reads the remote and gives the adapter its address.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
# Elevated commands load only Windows modules, never modules from a user-writable path.
$env:PSModulePath = Join-Path $PSHOME 'Modules'
try {
    # The instance is also needed when the remote is not connected right now: clearing the
    # disabled flag takes effect at the next connection, when the driver binds to the device.
    $devices = @(Get-CimInstance Win32_PnPEntity | Where-Object { $_.PNPDeviceID -like 'USB\VID_046D&PID_C11F\*' })
    if ($devices.Count -eq 0) { exit 2 }
    if ($devices.Count -ne 1) { exit 3 }
    $device = $devices[0]
    $adapters = @(Get-CimInstance Win32_NetworkAdapter | Where-Object { $_.PNPDeviceID -eq $device.PNPDeviceID })
    if ($adapters.Count -ne 1) { exit 4 }

    $config = Get-CimInstance Win32_NetworkAdapterConfiguration -Filter "Index = $($adapters[0].Index)"
    $addresses = @($config.IPAddress | Where-Object { $_ -match '^\d+\.\d+\.\d+\.\d+$' })
    if ($addresses.Count -gt 0) {
        Write-Output 'ACTION:none'
        Write-Output "The adapter already has an address ($($addresses -join ', ')); nothing was changed."
        exit 0
    }

    if ($device.ConfigManagerErrorCode -eq 22) {
        Enable-PnpDevice -InstanceId $device.PNPDeviceID -Confirm:$false
        Write-Output 'ACTION:enable'
        Write-Output "The device was disabled; it is enabled now. Connect the remote and wait for the USB icon."
        exit 0
    }

    Write-Output 'ACTION:reconnect'
    Write-Output 'Nothing was changed: the device is not disabled, but the driver has not read the remote.'
    Write-Output 'Connect the remote so that the USB icon shows, then reconnect the cable.'
    exit 0
} catch { exit 6 }
