#!/bin/sh
# Start Doom on a Maschine+ running the developer image.
set -e

ROOT=/data/doom
BIN=$ROOT/fbdoom
WAD=$ROOT/doom1.wad
LOG=$ROOT/fbdoom.log

if [ ! -x "$BIN" ]; then
    echo "missing $BIN" >&2
    exit 1
fi
if [ ! -f "$WAD" ]; then
    echo "missing $WAD" >&2
    exit 1
fi

killall fbdoom 2>/dev/null || true
systemctl stop ni-maschine-plus-demo.service || true

# Reloading the display driver leaves the panel output disabled.
# The console tool turns that output back on.
layout=$(cat /sys/module/ni_mh1071_display/parameters/layout 2>/dev/null || true)
if [ "$layout" != "single" ]; then
    systemctl stop ni-mh1071-console.service || true
    modprobe -r ni_mh1071_display || true
    modprobe ni_mh1071_display layout=single
    sleep 1
fi

ni-mh1071-console both >/dev/null
for vt in /sys/class/vtconsole/vtcon*; do
    if grep -q "frame buffer" "$vt/name"; then
        echo 0 > "$vt/bind"
    fi
done

enabled=$(cat /sys/class/drm/card0-USB-1/enabled 2>/dev/null || echo unknown)
if [ "$enabled" != "enabled" ]; then
    echo "display output is $enabled" >&2
    exit 1
fi

cd "$ROOT"
# fbDOOM reads keys from a terminal. The panel is read separately.
nohup script -q -c "$BIN -iwad $WAD -stretch" "$LOG" >/dev/null 2>&1 </dev/null &

i=0
while [ $i -lt 20 ]; do
    if pidof fbdoom >/dev/null 2>&1; then
        # When the game quits, give the screens back to the console and demo.
        nohup sh -c 'while pidof fbdoom >/dev/null 2>&1; do sleep 1; done; systemctl start ni-mh1071-console.service; systemctl start ni-maschine-plus-demo.service' >/dev/null 2>&1 </dev/null &
        echo "Doom is running"
        exit 0
    fi
    i=$((i + 1))
    sleep 1
done

echo "Doom did not start. See $LOG" >&2
exit 1
