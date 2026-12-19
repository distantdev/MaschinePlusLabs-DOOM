param(
    [string]$HostName = '192.168.199.1'
)

$ErrorActionPreference = 'Stop'
$sshBase = @('-o', 'BatchMode=yes', '-o', 'ConnectTimeout=6')
& ssh @sshBase "root@$HostName" '/data/doom/stop.sh'
if ($LASTEXITCODE -ne 0) {
    & ssh @sshBase 'root@maschine-plus.local' '/data/doom/stop.sh'
}
