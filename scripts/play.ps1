# Build and start Doom on a Maschine+ developer image.
param(
    [string]$HostName = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$sshBase = @('-o', 'BatchMode=yes', '-o', 'ConnectTimeout=6', '-o', 'StrictHostKeyChecking=accept-new')

function Find-Maschine {
    param([string]$Preferred)
    $candidates = @()
    if ($Preferred) { $candidates += $Preferred }
    $candidates += @('192.168.199.1', 'maschine-plus.local')
    foreach ($name in $candidates) {
        & ssh @sshBase "root@$name" 'test -f /etc/os-release && grep -q ni-maschine-plus-developer /etc/os-release'
        if ($LASTEXITCODE -eq 0) { return $name }
    }
    throw 'No Maschine+ developer image answered. Connect USB Ethernet, or pass -HostName.'
}

& "$PSScriptRoot\fetch-wad.ps1"
$hostName = Find-Maschine -Preferred $HostName
Write-Host "Using $hostName"

& ssh @sshBase "root@$hostName" 'mkdir -p /data/doom/src'
& scp @sshBase -r "$root\fbDOOM\fbdoom" "root@${hostName}:/data/doom/src/"
& scp @sshBase "$root\wad\doom1.wad" "$root\device\play.sh" "$root\device\stop.sh" "root@${hostName}:/data/doom/"
if ($LASTEXITCODE -ne 0) { throw 'copy to the Maschine failed' }

$remote = @'
set -e
sed -i "s/\r$//" /data/doom/play.sh /data/doom/stop.sh
chmod +x /data/doom/play.sh /data/doom/stop.sh
make -C /data/doom/src/fbdoom NOSDL=1 -j4
install -m 0755 /data/doom/src/fbdoom/fbdoom /data/doom/fbdoom
/data/doom/play.sh
'@
& ssh @sshBase "root@$hostName" $remote
if ($LASTEXITCODE -ne 0) { throw 'build or launch failed' }

Write-Host ''
Write-Host 'Controls'
Write-Host '  Encoder turn: turn. Tilt left/right: strafe'
Write-Host '  Encoder up/down: look up and down, or move the menu'
Write-Host '  Encoder push: fire, or Enter in a menu'
Write-Host '  SHIFT: run'
Write-Host '  FILE: menu'
Write-Host '  Blue pads: weapons'
Write-Host '  Cyan movement pads: forward, back, turn'
Write-Host '  Yellow: use'
Write-Host '  Right pad column: health'
Write-Host ''
Write-Host "Stop with: .\scripts\stop.ps1 -HostName $hostName"
