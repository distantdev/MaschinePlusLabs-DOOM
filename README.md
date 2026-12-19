# Maschine+ Doom

Classic Doom on a Native Instruments Maschine+, drawn across both screens and played with the encoder and the pads.

This is an unofficial port. It is not made or supported by Native Instruments.

## What you need

- A Maschine+ updated to system 2.4.0 or later
- The advanced features unlocked on the device
- The Maschine+ developer image written to a USB stick of at least 16 GB
- A USB cable from this computer to the Maschine+ computer port
- 7-Zip, if you are on Windows

The developer image boots from the USB stick and leaves the internal Maschine system alone. Unlocking the device is permanent. Native Instruments says changes made after unlocking are unsupported and may void the warranty.

## One-time device setup

1. Unlock the Maschine+: **SETTINGS**, **SYSTEM**, **ADVANCED**, **UNLOCK**.
2. Write the developer image to a USB stick. The image is on the [Maschine+ Lab](https://docs.native-instruments.com/online-guides/maschine-plus-manual/en/maschine-plus-lab) page.
3. Put the stick in one USB-A port and boot the Maschine+.
4. On the right screen, which is a root console, run:

```sh
ni-system-tools-cli otg set ethernet
```

5. Connect this computer to the Maschine+ computer USB port. The Maschine appears at `192.168.199.1`.

## Play

From this folder on Windows:

```powershell
.\scripts\play.ps1
```

That command downloads the shareware game data, copies the engine to the Maschine, builds it there, and starts it.

Stop and give the screens back to the developer-image demo:

```powershell
.\scripts\stop.ps1
```

If the Maschine is on Wi-Fi instead of USB Ethernet:

```powershell
.\scripts\play.ps1 -HostName maschine-plus.local
```

After the first successful run, the Maschine can start the game by itself:

```sh
ssh root@192.168.199.1 /data/doom/play.sh
```

## Controls

- Turn the encoder to turn. Tilt it left or right to strafe. Tilt it up or down to look. Push it to fire, or to confirm a menu.
- Hold SHIFT to run.
- FILE opens the menu.
- Blue pads select weapons 1 to 7.
- Cyan movement pads are forward, back, and turn.
- Yellow is use.
- The right column of pads is a health meter. It fills from the bottom.

## Game data

The repository does not contain Doom game data. `scripts/fetch-wad.ps1` downloads the unmodified shareware `doom1.wad` and checks its SHA-256 hash. That episode is the freely redistributable shareware release. Do not add a registered `doom.wad` or `doom2.wad` to a public copy of this repository.

## License

The engine and the Maschine+ port code are under the GNU General Public License, version 2 or later. See `COPYING` and `NOTICE`.

The shareware IWAD is not covered by that license.
