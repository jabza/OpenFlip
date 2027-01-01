<#
.SYNOPSIS
Read the temporary OpenFlip RAM probe's USB serial counters on Windows.
.DESCRIPTION
Run during a diagnostic boot. Wait for one USB 1D6B:0104 serial port.
The Linux test ID is shared by other gadgets. Unplug those before starting.
By default, listen only. With -SyncClock, send one local display-time sample
to the interactive OpenFlip RAM session after verifying a matching status line.
No device IDs or raw text are printed.
.EXAMPLE
.\scripts\watch-phone.ps1 -TimeoutSeconds 150
.EXAMPLE
.\scripts\watch-phone.ps1 -SelfTest
#>
[CmdletBinding()]
param(
    [ValidateRange(1, 300)] [int] $TimeoutSeconds = 150,
    [switch] $SyncClock,
    [switch] $SelfTest
)

function Find-OpenFlipPort([object[]] $Inventory) {
    $ports = @($Inventory | Where-Object {
        $_.PNPDeviceID -match '^USB\\VID_1D6B&PID_0104(?:&(?:MI_[0-9A-F]{2}|REV_[0-9A-F]{4}))*\\[^\\]+$'
    })
    if ($ports.Count -gt 1) {
        throw 'Multiple Linux test serial ports found. Disconnect other gadgets and retry.'
    }
    if ($ports.Count -eq 1) {
        if ($ports[0].DeviceID -notmatch '\ACOM[1-9][0-9]{0,3}\z') {
            throw 'The matching device has no usable Windows COM port.'
        }
        return $ports[0].DeviceID
    }
}

function ConvertFrom-OpenFlipChunk([hashtable] $State, [string] $Chunk) {
    # Linux's tty output processing may add a second CR before LF.
    $pattern = '\AOPENFLIP_RAM nokia-beatles modules_failed=([0-9]{1,2}) display=([01]) key_presses=([0-9]{1,10}) switches=([0-9]{1,10}) remaining=([0-9]{1,3})\r{0,2}\z'
    foreach ($char in $Chunk.ToCharArray()) {
        if ([int]$char -ne 10) {
            if ($State.Line.Length -ge 160) { $State.Skip = $true }
            if (-not $State.Skip) { $State.Line += $char }
            continue
        }
        $line = $State.Line
        $skip = $State.Skip
        # Accept storage only immediately before its RAM line, even across reads.
        $storage = $State.Storage
        $State.Storage = $null
        $power = $State.Power
        $State.Power = $null
        $State.Line = ''
        $State.Skip = $false
        if ($skip) { continue }
        if ($line -cmatch '\AOPENFLIP_POWER (-?[0-9]{1,10}(?: -?[0-9]{1,10}){9})\r{0,2}\z') {
            $values = [long[]]($Matches[1].Split(' '))
            if (($values | Where-Object { $_ -lt [int]::MinValue -or $_ -gt [int]::MaxValue }).Count) { continue }
            $p = [object[]]$values
            for ($i = 0; $i -lt $p.Length; $i++) {
                if ($p[$i] -eq [int]::MinValue) { $p[$i] = $null }
            }
            if ($p[0] -notin @($null,0,1) -or $p[8] -notin @($null,0,1) -or
                $p[1] -notin @($null,1,2,3,4) -or
                ($null -ne $p[2] -and ($p[2] -lt 0 -or $p[2] -gt 100))) { continue }
            $State.Power = [pscustomobject]@{
                Present = $p[0]
                Status = @('Unknown','Charging','Discharging','Not charging','Full')[[int]$p[1]]
                Percent = $p[2]
                VoltageUV = $p[3]
                OpenCircuitUV = $p[4]
                ChargeUAh = $p[5]
                CurrentUA = $p[6]
                TempDeciC = $p[7]
                UsbOnline = $p[8]
                ChargeLimitUA = $p[9]
            }
            continue
        }
        if ($line -cmatch '\AOPENFLIP_STORAGE (MATCH|MISSING|AMBIGUOUS|TYPE|IO|SIZE|INDEX|COUNT|LAYOUT) ([0-9]{1,10}) ([0-9]{1,3}) ([0-9]{1,3})\r{0,2}\z') {
            if ($Matches[1] -eq 'MATCH' -and $line.TrimEnd() -cne 'OPENFLIP_STORAGE MATCH 7634944 33 0') {
                continue
            }
            $State.Power = $power
            $State.Storage = @{
                Result = $Matches[1]
                Sectors = [long]$Matches[2]
                Partitions = [int]$Matches[3]
                Mismatch = [int]$Matches[4]
            }
            continue
        }
        if ($line -cmatch '\AOPENFLIP_TIMING (\d{1,6}) (\d{1,6})\r{0,2}\z') {
            $State.MaxGapMs = [int]$Matches[1]
            $State.SkippedReports = [int]$Matches[2]
            continue
        }
        if ($line -cmatch '\AOPENFLIP_COVER ([0-9]|1[0-3])\r{0,2}\z') {
            $State.Cover = @('Main','Showing','Sleeping','Unavailable','Write failed',
                'Board','Brightness','DRM','DBI command','Firmware','Lid','Framebuffer',
                'GPIO','Blanking')[[int]$Matches[1]]
            continue
        }
        if ($line -cmatch '\AOPENFLIP_UI ([01]) ([01]) (\d{1,6}) (\d{1,4}) (\d{1,6})(?: ([01]))?\r{0,2}\z') {
            $State.UI = $true
            $State.Systemd = $Matches[1] -eq '1'
            $State.Synced = $Matches[2] -eq '1'
            $State.Frames = [int]$Matches[3]
            $State.RainFPS = [int]$Matches[4] / 10
            $State.MaxDrawMs = [int]$Matches[5]
            $State.SquashFS = $Matches[6] -eq '1'
            continue
        }
        if ($line -cmatch '\AOPENFLIP_FB (-?[0-9]{1,3}(?: [0-9]{1,10}){11})\r{0,2}\z') {
            $State.Frame = $Matches[1]
            continue
        }
        if ($line -cnotmatch $pattern) { continue }
        # The interactive handset session runs up to 300 s, the diagnostic 120 s.
        if ([int]$Matches[1] -gt 13 -or [long]$Matches[3] -gt [uint32]::MaxValue -or
            [long]$Matches[4] -gt [uint32]::MaxValue -or [int]$Matches[5] -gt 300) { continue }
        [pscustomobject]@{
            ModulesFailed = [int]$Matches[1]
            Display       = [int]$Matches[2]
            KeyPresses    = [uint32]$Matches[3]
            Switches      = [uint32]$Matches[4]
            SecondsLeft   = [int]$Matches[5]
            Power         = $power
            Storage       = $storage.Result
            StorageSectors = $storage.Sectors
            StoragePartitions = $storage.Partitions
            StorageMismatch = $storage.Mismatch
            Framebuffer   = $State.Frame
            Systemd       = $State.Systemd
            ReadOnlyUsr   = $State.SquashFS
            Cover         = $State.Cover
            Synced        = $State.Synced
            Frames        = $State.Frames
            RainFPS       = $State.RainFPS
            MaxDrawMs     = $State.MaxDrawMs
            MaxGapMs      = $State.MaxGapMs
            SkippedReports = $State.SkippedReports
        }
        $State.SquashFS = $false
    }
}

if ($SelfTest) {
    # This branch never enumerates devices or constructs a serial port.
    $good = @{ PNPDeviceID = 'USB\VID_1D6B&PID_0104&MI_00\test'; DeviceID = 'COM12' }
    $other = @{ PNPDeviceID = 'USB\VID_1D6B&PID_01040\test'; DeviceID = 'COM1' }
    if ((Find-OpenFlipPort @($other, $good)) -ne 'COM12' -or (Find-OpenFlipPort @($other))) {
        throw 'USB matching failed.'
    }
    $ambiguous = $false
    try { Find-OpenFlipPort @($good, $good) | Out-Null } catch { $ambiguous = $true }
    if (-not $ambiguous) { throw 'Ambiguous device test failed.' }
    $state = @{ Line = ''; Skip = $false }
    $valid = 'OPENFLIP_RAM nokia-beatles modules_failed=2 display=1 key_presses=42 switches=4 remaining=117'
    $lf = [char]10
    $cr = [char]13
    $invalid = @('unrelated', ('x' * 250 + $valid), ($valid + ' extra'),
        $valid.Replace('display=1','display=2'), $valid.Replace('42','4294967296'),
        $valid.Replace('117','301'), $valid.Replace('beatles','argon'))
    if ((ConvertFrom-OpenFlipChunk $state ($valid.Replace('117','300') + $lf)).SecondsLeft -ne 300) {
        throw 'Interactive session start not accepted.'
    }
    foreach ($line in $invalid) {
        if (ConvertFrom-OpenFlipChunk $state ($line + $lf)) { throw 'Invalid record accepted.' }
    }
    $sample = '14 0 240 320 16 480 153600 2 0 0 0 0'
    if (ConvertFrom-OpenFlipChunk $state ("OPENFLIP_FB $sample" + $cr + $lf)) { throw 'Premature record.' }
    if (ConvertFrom-OpenFlipChunk $state $valid.Substring(0, 20)) { throw 'Partial record accepted.' }
    $rows = @(ConvertFrom-OpenFlipChunk $state ($valid.Substring(20) + $cr + $lf + $valid + $cr + $cr + $lf))
    if ($rows.Count -ne 2 -or $rows[0].Framebuffer -ne $sample -or $rows[0].ModulesFailed -ne 2 -or $rows[0].Display -ne 1 -or
        $rows[0].KeyPresses -ne 42 -or $rows[0].Switches -ne 4 -or $rows[1].SecondsLeft -ne 117) {
        throw 'Counter decoding failed.'
    }
    $ui = ConvertFrom-OpenFlipChunk $state ("OPENFLIP_UI 1 1 360 178 29" + $lf + $valid + $lf)
    if (!$ui.Synced -or !$ui.Systemd -or $ui.RainFPS -ne 17.8) { throw 'UI counters failed.' }
    $rows = @(ConvertFrom-OpenFlipChunk $state ("OPENFLIP_UI 1 1 10 150 30 1" + $lf + $valid + $lf + $valid + $lf))
    if ($ui.ReadOnlyUsr -or !$rows[0].ReadOnlyUsr -or $rows[1].ReadOnlyUsr) { throw 'SquashFS status failed.' }
    $timing = ConvertFrom-OpenFlipChunk $state ('OPENFLIP_TIMING 72 16' + $lf + $valid + $lf)
    if ($timing.MaxGapMs -ne 72 -or $timing.SkippedReports -ne 16) { throw 'Timing counters failed.' }
    $match = 'OPENFLIP_STORAGE MATCH 7634944 33 0'
    $sample = 'OPENFLIP_POWER 1 2 85 4111000 4150000 -2147483648 -59000 -12 0 -2147483648'
    $rows = @(ConvertFrom-OpenFlipChunk $state ($sample + $lf + $match + $lf + $valid + $lf + $valid + $lf))
    $p = $rows[0].Power
    if ($p.Status -ne 'Discharging' -or $p.Percent -ne 85 -or $null -ne $p.ChargeUAh -or
        $p.CurrentUA -ne -59000 -or $p.TempDeciC -ne -12 -or $p.UsbOnline -ne 0 -or $null -ne $rows[1].Power) {
        throw 'Power data decoding failed.'
    }
    foreach ($badPower in @($sample.Replace('85','101'), $sample.Replace('85','9999999999'))) {
        if ((ConvertFrom-OpenFlipChunk $state ($badPower + $lf + $valid + $lf)).Power) { throw 'Bad power data accepted.' }
    }
    ConvertFrom-OpenFlipChunk $state $match.Substring(0, 15)
    $rows = @(ConvertFrom-OpenFlipChunk $state ($match.Substring(15) + $cr + $cr + $lf + $valid + $lf + $valid + $lf))
    if ($rows.Count -ne 2 -or $rows[0].Storage -ne 'MATCH' -or $rows[0].StorageSectors -ne 7634944 -or
        $rows[0].StoragePartitions -ne 33 -or $null -ne $rows[1].Storage) { throw 'Storage framing failed.' }
    $bad = ConvertFrom-OpenFlipChunk $state ('OPENFLIP_STORAGE LAYOUT 7634944 33 15' + $lf + $valid + $lf)
    if ($bad.Storage -ne 'LAYOUT' -or $bad.StorageMismatch -ne 15) { throw 'Storage mismatch lost.' }
    foreach ($line in @($match.Replace('33','32'), ($match + ' forbidden'), ($match + $lf + 'noise'))) {
        if ((ConvertFrom-OpenFlipChunk $state ($line + $lf + $valid + $lf)).Storage) { throw 'Invalid storage record accepted.' }
    }
    'OPENFLIP_MONITOR_OK'
    return
}

$watch = [Diagnostics.Stopwatch]::StartNew()
$portName = $null
Write-Verbose 'Waiting for a single Linux test serial port.'
while ($watch.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
    try {
        $devices = @(Get-CimInstance -ClassName Win32_SerialPort -Property PNPDeviceID,DeviceID -OperationTimeoutSec 2 -ErrorAction Stop)
    } catch {
        throw 'Cannot query Windows serial ports. Check the Windows CIM service.'
    }
    $portName = Find-OpenFlipPort $devices
    if ($portName) { break }
    Start-Sleep -Milliseconds 250
}
if (-not $portName -or $watch.Elapsed.TotalSeconds -ge $TimeoutSeconds) {
    throw 'No OpenFlip diagnostic port appeared before timeout. Check the boot stage and USB data cable.'
}

$port = [System.IO.Ports.SerialPort]::new($portName, 115200)
$port.DtrEnable = $true
$port.ReadTimeout = 250
$bytes = [byte[]]::new(256)
$state = @{ Line = ''; Skip = $false }
$received = $false
$sent = $false
try {
    try { $port.Open() } catch { throw 'Cannot open the diagnostic port. Close other serial monitors and retry.' }
    while ($watch.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
        try {
            $count = $port.Read($bytes, 0, $bytes.Length)
        } catch [TimeoutException] {
            continue
        } catch {
            if ($received) { Write-Verbose 'The diagnostic port disconnected.'; break }
            throw 'The port disconnected before a valid diagnostic record arrived.'
        }
        $chunk = [Text.Encoding]::ASCII.GetString($bytes, 0, $count)
        foreach ($record in (ConvertFrom-OpenFlipChunk $state $chunk)) {
            $received = $true
            if ($SyncClock -and $state.UI -and !$record.Synced -and !$sent) {
                $now = [DateTimeOffset]::Now
                $local = $now.ToUnixTimeMilliseconds() + [long]$now.Offset.TotalMilliseconds
                $port.Write("OF_TIME $local" + [char]10)
                $sent = $true
            }
            Write-Output $record
            if ($record.SecondsLeft -eq 0) { return }
        }
    }
} finally {
    $port.Dispose()
}
if (-not $received) { throw 'The serial port emitted no valid OpenFlip RAM counters before timeout.' }
