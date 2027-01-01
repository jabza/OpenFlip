<#
.SYNOPSIS
Read Windows USB Plug and Play metadata for possible OpenFlip handsets.
.DESCRIPTION
Run with a phone connected in normal mode. Only Windows inventory is queried.
One handset can expose several interfaces. A matching vendor or interface
does not establish the model or exact TA variant. No device tools are invoked.
.PARAMETER Inventory
Use supplied records for offline tests, including an explicitly empty array.
.PARAMETER AsObject
Return only sanitised candidate objects for a caller to inspect.
#>
[CmdletBinding()]
param(
    [object[]] $Inventory,
    [switch] $AsObject
)

if (-not $PSBoundParameters.ContainsKey('Inventory')) {
    try {
        $Inventory = @(Get-CimInstance -ClassName Win32_PnPEntity -Filter "Present=True AND PNPDeviceID LIKE 'USB%'" -Property PNPDeviceID, Name, Manufacturer, PNPClass, CompatibleID, Present -ErrorAction Stop)
    } catch {
        throw 'Unable to read Windows USB inventory. Run this check in Windows PowerShell with the CIM cmdlets available.'
    }
}

$vendors = @{
    '0421' = 'Nokia'
    '2E04' = 'Nokia/HMD'
    '05C6' = 'Qualcomm'
    '18D1' = 'Google/Android'
}
$classes = @('USB', 'USBDevice', 'WPD', 'Ports', 'Modem', 'Net', 'AndroidUsbDeviceClass', 'AndroidDevice', 'DiskDrive')

$candidates = @(foreach ($record in $Inventory) {
    if ($record.Present -eq $false) { continue }
    # Restrict parsing to the device descriptor before the instance/serial field.
    if ($record.PNPDeviceID -notmatch '^USB\\VID_([A-F0-9]{4})&PID_([A-F0-9]{4})((?:&(?:MI_[A-F0-9]{2}|REV_[A-F0-9]{4}))*)\\') { continue }
    $vendorId = $Matches[1].ToUpperInvariant()
    $productId = $Matches[2].ToUpperInvariant()
    $suffix = $Matches[3]
    $interface = '-'
    if ($suffix -match '&MI_([A-F0-9]{2})') { $interface = $Matches[1].ToUpperInvariant() }

    # Keep all free-form strings local. Never emit names, serials or full IDs.
    $hint = $vendors[$vendorId]
    $name = "$($record.Name) $($record.Manufacturer)"
    if ($name -match '\bNokia\b.*\b2720\b') { $hint = 'Nokia 2720 name' }
    elseif ($name -match '\b(Nokia|HMD Global|KaiOS)\b') { $hint = 'Nokia/HMD/KaiOS name' }
    elseif ($name -match '\bQualcomm\b') { $hint = 'Qualcomm name' }
    elseif ($name -match '\b(Android|ADB|Fastboot)\b') { $hint = 'Android interface' }

    $usbClass = '-'
    foreach ($id in $record.CompatibleID) {
        if ($id -match '^USB\\Class_([A-F0-9]{2})&SubClass_([A-F0-9]{2})&Prot_([A-F0-9]{2})$') {
            $usbClass = "$($Matches[1])/$($Matches[2])/$($Matches[3])".ToUpperInvariant()
            break
        }
    }
    if ($usbClass -eq 'FF/42/03') { $hint = 'Fastboot interface' }
    elseif ($usbClass -eq 'FF/42/01') { $hint = 'ADB interface' }
    if (-not $hint) { continue }
    $class = $classes | Where-Object { $_ -eq $record.PNPClass } | Select-Object -First 1
    if (-not $class) { $class = 'Other' }
    [pscustomobject]@{
        Candidate = $hint
        VidPid = "$vendorId/$productId"
        Interface = $interface
        PnpClass = $class
        UsbClass = $usbClass
    }
})

if ($AsObject) { return $candidates }
if ($candidates.Count) {
    $candidates | Format-Table -AutoSize
    Write-Output 'Each row is a possible USB interface. Several rows can belong to one phone.'
} else {
    Write-Output 'No matching USB interface found. A charging-only cable or mode may hide the phone.'
}
Write-Output 'USB metadata cannot confirm the exact TA variant. Check the model label separately.'
