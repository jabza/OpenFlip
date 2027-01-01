# Use the in-distro bind mount when configured, otherwise the legacy VHDX.
[CmdletBinding()]
param(
    [ValidateSet("prepare","rootfs","test","frames","phone-parity","phone-cover","phone-trial","phone-inventory","phone-squashfs","phone-firmware-copy","kernel","parity-kernel","smoke-ro","smoke","web-source","jsc-compare","wpe-sdk","wpe-sdk-config","wpe-runtime-base","wpe","wpe-configure")]
    [string]$Target = "prepare",
    [string]$Disk = "D:\OpenFlip-Build\OpenFlip-Build.vhdx",
    [string]$Distro = "Ubuntu-26.04",
    [switch]$Full
)
$ErrorActionPreference = 'Stop'
$volume = "/mnt/wsl/openflip-build"
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    wsl.exe -d $Distro --exec test -d /srv/openflip-build
    $integrated = $LASTEXITCODE -eq 0
    if ($integrated) {
        # WSL sets up its own /mnt/wsl after reading fstab. A hidden mount
        # can still appear in mountinfo, so compare the visible inodes.
        $bind = @'
set -eu
v=/mnt/wsl/openflip-build
local_dir=/srv/openflip-build
test "$(realpath -e "$local_dir")" = "$local_dir"
test "$(stat -c %d "$local_dir")" = "$(stat -c %d /)"
test "$(realpath -e /mnt/wsl)" = /mnt/wsl
test "$(stat -f -c %T /mnt/wsl)" = tmpfs
test ! -L "$v"
test -d "$v" || mkdir -m 0755 "$v"
test "$v" -ef "$local_dir" && exit 0
test "$(stat -c %u "$v")" = 0
test "$(stat -c %d "$v")" = "$(stat -c %d /mnt/wsl)"
test -z "$(ls -A "$v")"
mount "$v"
test "$v" -ef "$local_dir"
'@
        wsl.exe -d $Distro -u root --exec bash -c ($bind.Replace([string][char]13, ''))
        if ($LASTEXITCODE) { throw 'Could not mount the in-distro OpenFlip directory from fstab.' }
    } else {
        wsl.exe -d $Distro --exec mountpoint -q $volume
    }
    if ($LASTEXITCODE -ne 0) {
        $item = Get-Item -LiteralPath $Disk
        if ($item.PSIsContainer -or $item.Extension -ne '.vhdx' -or $item.LinkType) {
            throw 'Expected the dedicated OpenFlip build VHDX.'
        }
        $messages = wsl.exe --mount $item.FullName --vhd --name openflip-build --type ext4 2>&1
        if ($LASTEXITCODE) {
            # WSL can retain the VHD attachment after losing the ext4 mount.
            # Its Windows diagnostics may be UTF-16 even in a UTF-8 console.
            $message = ($messages -join "`n").Replace("`0", '')
            if ($message -notmatch 'WSL_E_DISK_ALREADY_MOUNTED') {
                throw "Could not attach the OpenFlip Linux volume. $message"
            }
            $size = (Get-DiskImage -ImagePath $item.FullName -ErrorAction Stop).Size
            $devices = @(wsl.exe -d $Distro --exec lsblk -bnrpo NAME,TYPE,FSTYPE,LABEL,SIZE,MOUNTPOINTS |
                Where-Object { $_ -match '\sOPENFLIP_BUILD(\s|$)' })
            if ($LASTEXITCODE -or $devices.Count -ne 1 -or
                $devices[0].Trim() -cnotmatch "^/dev/sd[a-z]+ disk ext4 OPENFLIP_BUILD $size$") {
                throw 'Expected one unmounted OPENFLIP_BUILD ext4 disk matching the VHDX size.'
            }
            $device = $devices[0].Split(' ')[0]
            $check = @'
set -eu
test "$(realpath -e "$1")" = "$1"
test "$(stat -c %u "$1")" = 0
test -d "$1"
contents=$(ls -A "$1")
test -z "$contents"
test "$(readlink -f /dev/disk/by-label/OPENFLIP_BUILD)" = "$2"
'@
            wsl.exe -d $Distro --exec bash -c ($check.Replace("`r", '')) openflip $volume $device
            if ($LASTEXITCODE) { throw 'Unexpected OpenFlip device or mount directory.' }
            wsl.exe -d $Distro -u root --exec /usr/bin/mount -t ext4 -o nosuid,nodev /dev/disk/by-label/OPENFLIP_BUILD $volume
            if ($LASTEXITCODE) { throw 'Could not remount the attached OpenFlip build volume.' }
        }
    }
    # Read the launcher once. DrvFS can invalidate a live script descriptor if
    # the Windows editor replaces the file while a long build is running.
    $mode = if ($Full) { 'full' } else { 'incremental' }
    wsl.exe -d $Distro --exec bash -c 'set -e; text=$(cat scripts/volume-build.sh); test -n "$text"; exec bash -c "$text" scripts/volume-build.sh "$1" "$2"' openflip $Target $mode
    if ($LASTEXITCODE) { throw "OpenFlip build failed for $Target." }
} finally {
    Pop-Location
}
