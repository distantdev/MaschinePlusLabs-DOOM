# Download the unmodified Doom shareware IWAD and check its hash.
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$wadDir = Join-Path $root 'wad'
$wad = Join-Path $wadDir 'doom1.wad'
$expected = '1d7d43be501e67d927e415e0b8f3e29c3bf33075e859721816f652a526cac771'
$url = 'https://deb.debian.org/debian/pool/non-free/d/doom-wad-shareware/doom-wad-shareware_1.9.fixed.orig.tar.gz'

New-Item -ItemType Directory -Force -Path $wadDir | Out-Null
if (Test-Path $wad) {
    $hash = (Get-FileHash $wad -Algorithm SHA256).Hash.ToLower()
    if ($hash -eq $expected) {
        Write-Host "doom1.wad already present"
        exit 0
    }
}

$archive = Join-Path $wadDir 'doom-wad-shareware.tar.gz'
$tarDir = Join-Path $wadDir 'extract'
curl.exe -L --fail --retry 3 -o $archive $url
if (Test-Path $tarDir) { Remove-Item -Recurse -Force $tarDir }
New-Item -ItemType Directory -Force -Path $tarDir | Out-Null

$seven = 'C:\Program Files\7-Zip\7z.exe'
if (-not (Test-Path $seven)) { throw '7-Zip is required to unpack the shareware archive' }
& $seven x -y "-o$tarDir" $archive | Out-Null
$inner = Get-ChildItem $tarDir -Filter '*.tar' | Select-Object -First 1
& $seven x -y "-o$tarDir" $inner.FullName | Out-Null
$found = Get-ChildItem $tarDir -Recurse -Filter 'doom1.wad' | Select-Object -First 1
if (-not $found) { throw 'doom1.wad was not in the shareware archive' }
Copy-Item $found.FullName $wad -Force

$hash = (Get-FileHash $wad -Algorithm SHA256).Hash.ToLower()
if ($hash -ne $expected) { throw "doom1.wad hash mismatch: $hash" }
Write-Host "doom1.wad ready"
