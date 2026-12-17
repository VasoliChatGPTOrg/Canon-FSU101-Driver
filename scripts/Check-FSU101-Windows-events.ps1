# Read-only report about the Windows event provider for the exact USB device.
$ErrorActionPreference = 'Stop'
$scanners = @(Get-PnpDevice -PresentOnly | Where-Object { $_.Class -eq 'Image' -and $_.InstanceId -like 'USB\VID_1083&PID_162E*' })
if (!$scanners.Count) {
    Write-Output 'No connected FSU101 USB imaging device was found.'
    return
}
$manager = New-Object -ComObject WIA.DeviceManager
foreach ($scanner in $scanners) {
    $driverKey = (Get-PnpDeviceProperty -InstanceId $scanner.InstanceId -KeyName 'DEVPKEY_Device_Driver').Data
    $matches = @($manager.DeviceInfos | Where-Object { $_.DeviceID -eq $driverKey })
    if (!$matches.Count) {
        Write-Output "Windows has no WIA device registration matching $($scanner.InstanceId). START is handled in an open TWAIN source window."
        continue
    }
    foreach ($info in $matches) {
        $device = $info.Connect()
        $actions = @($device.Events | Where-Object { ($_.Type -band 2) -ne 0 })
        if (!$actions.Count) {
            Write-Output 'The WIA provider reports no action events for this FSU101.'
        }
        foreach ($action in $actions) {
            Write-Output "Windows WIA action event: $($action.Name) $($action.EventID)"
        }
        if ($actions.Count) {
            Write-Output 'Windows uses the assignment in the scanner properties, Events tab. An event listed here does not prove a program is assigned.'
        }
    }
}
