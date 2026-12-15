#requires -Version 7
param([Parameter(Mandatory)][ValidatePattern('^(?:[A-Fa-f0-9]{2}:){5}[A-Fa-f0-9]{2}$')][string]$Address)
$id=$Address.Replace(':','')
$present=@(Get-PnpDevice -PresentOnly -ErrorAction Stop)
$hid=@($present | Where-Object { $_.InstanceId -like "BTHLEDEVICE\{00001812-*$id*" })
if (!$hid.Count) { throw "Windows has no present HID service for $Address" }
$items=foreach ($node in $present) {
    # Windows embeds the peer address in each Bluetooth HID instance path.
    if ($node.InstanceId -notlike "HID\{00001812-*_$id*") { continue }
    $props=@(Get-PnpDeviceProperty -InstanceId $node.InstanceId -KeyName DEVPKEY_Device_HardwareIds,DEVPKEY_Device_CompatibleIds)
    $ids=@(($props | Where-Object KeyName -eq DEVPKEY_Device_HardwareIds).Data)+@(($props | Where-Object KeyName -eq DEVPKEY_Device_CompatibleIds).Data)
    [pscustomobject]@{Name=$node.FriendlyName; Status=$node.Status; Instance=$node.InstanceId; Usage=@($ids | Where-Object { $_ -like 'HID_DEVICE_UP*' }) }
}
[pscustomobject]@{ Address=$Address; Collections=@($items); PrecisionPresent=[bool]($items | Where-Object { $_.Status -eq 'OK' -and $_.Usage -contains 'HID_DEVICE_UP:000D_U:0005' }) } | ConvertTo-Json -Depth 4
