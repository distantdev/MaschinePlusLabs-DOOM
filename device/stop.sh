#!/bin/sh
# Stop Doom and give the displays back to the developer-image demo.
killall fbdoom 2>/dev/null || true
killall script 2>/dev/null || true
systemctl start ni-mh1071-console.service || true
systemctl start ni-maschine-plus-demo.service || true
echo "Doom stopped"
