#!/usr/bin/env bash
# Real VSTGUI controls in a disposable X server; no changes to the user's desktop.
set -euo pipefail
B=${1:-build/rel}
SHOTS=${2:-$B/motion_gui}
mkdir -p "$SHOTS"
LOG=$(mktemp -d /tmp/opencode/sb-motion-gui.XXXXXX)
D=""
for n in $(seq 91 99); do [ -e /tmp/.X11-unix/X$n ] || { D=":$n"; break; }; done
[ -n "$D" ]
Xvfb "$D" -screen 0 1280x1024x24 -nolisten tcp > "$LOG/x.log" 2>&1 &
XPID=$!
trap 'kill $XPID 2>/dev/null || true; rm -rf "$LOG"' EXIT
export DISPLAY=$D
for _ in $(seq 50); do xdpyinfo > /dev/null 2>&1 && break; sleep .1; done
GUI="$B/bin/Release/sbgui"
PLUG="$B/VST3/Release/SignalBuckle.vst3"
for mode in frame context; do
    "$GUI" "$PLUG" --seconds 1 --runloop "$mode" > "$LOG/$mode.log" 2>&1
    grep -q "editor attached 1100x820" "$LOG/$mode.log"
    grep -q "handlers left: 0 fds, 0 timers" "$LOG/$mode.log"
done
"$GUI" "$PLUG" --seconds 14 --dump > "$SHOTS/session.log" 2>&1 &
GPID=$!
sleep 1
import -window root -crop 1100x820+0+0 "$SHOTS/01_initial.png"
xdotool mousemove 80 614 click 1
sleep 1.8
import -window root -crop 1100x820+0+0 "$SHOTS/02_launch.png"
# Add a point, move it, adjust curvature. This must create a Custom curve in host parameters.
xdotool mousemove 360 250 click --repeat 2 --delay 70 1
xdotool mousemove 360 250 mousedown 1 mousemove 390 220 mouseup 1
xdotool click 4
sleep .2
import -window root -crop 1100x820+0+0 "$SHOTS/03_custom.png"
# XY selects Manual, Speed and Depth; impacts may be layered over manual playback.
xdotool mousemove 885 210 mousedown 1 mousemove 920 180 mouseup 1
xdotool mousemove 214 614 click 1
sleep .1
xdotool click 1
xdotool mousemove 610 614 click 1
sleep 1.7
import -window root -crop 1100x820+0+0 "$SHOTS/04_hold.png"
xdotool mousemove 742 614 click 1
# Keyboard activation of Hit.
xdotool mousemove 214 614 click 1
xdotool key space
wait "$GPID"
S="$SHOTS/session.log"
grep -q "edit id=4 value=1.0000" "$S"
grep -q "edit id=25 value=1.0000" "$S"
grep -q "edit id=60 " "$S"
grep -q "edit id=24 value=0.3333" "$S"
grep -q "edit id=26 " "$S"
grep -q "edit id=33 value=1.0000" "$S"
grep -q "edit id=36 value=1.0000" "$S"
grep -q "edit id=37 value=1.0000" "$S"
grep -q "state=Effect" "$S"
grep -q "state=Hold" "$S"
grep -q "handlers left: 0 fds, 0 timers" "$S"
echo "motion GUI: passed; screenshots in $SHOTS"
