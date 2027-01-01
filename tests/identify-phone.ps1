# Offline checks. Every invocation supplies explicit fixtures, including an empty list.
$ErrorActionPreference = 'Stop'
$scriptPath = Join-Path $PSScriptRoot '../scripts/identify-phone.ps1'
function Get-CimInstance { throw 'Offline test attempted a live inventory query.' }
function Assert-PhoneCheck($Condition, $Message) {
    if (-not $Condition) { throw $Message }
}

$private = 'serial-123456789012345'
$records = @(
    @{ PNPDeviceID = "USB\VID_0421&PID_2720\$private"; Name = "Nokia 2720 $private"; PNPClass = 'WPD'; Present = $true }
    @{ PNPDeviceID = "usb\vid_2e04&pid_010a&mi_03\$private"; CompatibleID = @('USB\Class_06&SubClass_01&Prot_01'); PNPClass = 'USBDevice' }
    @{ PNPDeviceID = "USB\VID_05C6&PID_9008\$private"; PNPClass = 'Ports' }
    @{ PNPDeviceID = "USB\VID_18D1&PID_4EE7\$private"; PNPClass = $private }
    @{ PNPDeviceID = "USB\VID_CAFE&PID_0021&MI_02\$private"; CompatibleID = @('USB\Class_ff&SubClass_42&Prot_01') }
    @{ PNPDeviceID = "USB\VID_CAFE&PID_0022\$private"; CompatibleID = @('USB\Class_FF&SubClass_42&Prot_03') }
    @{ PNPDeviceID = "USB\VID_CAFE&PID_0023\$private"; Manufacturer = "HMD Global $private" }
    @{ PNPDeviceID = "USB\VID_CAFE&PID_0024\$private"; Name = "Keyboard $private"; PNPClass = 'Keyboard' }
    @{ PNPDeviceID = "USB\VID_0421&PID_1234\$private"; Present = $false }
    @{ PNPDeviceID = "PCI\VID_0421&PID_2720\$private"; Name = 'Nokia 2720' }
    @{ PNPDeviceID = "USB\VID_0421&PID_12345\$private" }
)
$result = @(& $scriptPath -Inventory $records -AsObject)
Assert-PhoneCheck ($result.Count -eq 7) 'Unexpected USB candidate count.'
Assert-PhoneCheck ($result[0].Candidate -eq 'Nokia 2720 name') 'Handset name hint missing.'
Assert-PhoneCheck ($result[1].VidPid -ceq '2E04/010A' -and $result[1].Interface -eq '03') 'Composite ID parsing failed.'
Assert-PhoneCheck ($result[1].UsbClass -eq '06/01/01') 'USB class missing.'
Assert-PhoneCheck ($result[3].PnpClass -eq 'Other') 'Unrecognised class was not sanitised.'
Assert-PhoneCheck ($result[4].Candidate -eq 'ADB interface') 'ADB class hint missing.'
Assert-PhoneCheck ($result[5].Candidate -eq 'Fastboot interface') 'Fastboot class hint missing.'
$json = $result | ConvertTo-Json
$display = & $scriptPath -Inventory $records | Out-String
Assert-PhoneCheck ("$json $display" -notmatch 'serial-|123456789012345|VID_|PID_|USB\\') 'Raw or private identifier leaked.'
Assert-PhoneCheck ($display -match 'cannot confirm the exact TA') 'Variant limitation missing.'
Assert-PhoneCheck ((& $scriptPath -Inventory @() | Out-String) -match 'No matching') 'Empty inventory must be handled offline.'
Write-Output 'OPENFLIP_USB_FIXTURES_OK'
