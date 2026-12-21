#!/usr/bin/env bash
# End-to-end test of the playback-physics editor in the BUILT plug-in: opens it on a virtual X
# display through tools/sbgui (which plays the host: run loop, audio blocks, automation), clicks
# and types with xdotool, takes screenshots and checks what reached the host.
# Curve editing, XY pad and physics buttons are covered in depth by tests/motion_gui_e2e.sh.
# needs: Xvfb (or a compatible shim), xdotool, ImageMagick `import`
# usage: tests/gui_e2e.sh BUILD_DIR [SHOT_DIR]
set -euo pipefail
BUILD=${1:?usage: tests/gui_e2e.sh BUILD_DIR [SHOT_DIR]}
SHOTS=${2:-$BUILD/gui_shots}
PLUG="$BUILD/VST3/Release/SignalBuckle.vst3"
GUI="$BUILD/bin/Release/sbgui"
for t in Xvfb xdotool import; do command -v $t > /dev/null || { echo "SKIP: $t not installed"; exit 0; }; done
[ -x "$GUI" ] || { echo "FAIL: $GUI missing (build with SB_WITH_GUI=ON)"; exit 1; }
mkdir -p "$SHOTS"
LOG=$(mktemp -d /tmp/opencode/sb-gui.XXXXXX)
fail=0
ok() { echo "OK   $*"; }
bad() { echo "FAIL $*"; fail=1; }

D=""
for n in $(seq 91 99); do [ -e /tmp/.X11-unix/X$n ] || { D=":$n"; break; }; done
[ -n "$D" ] || { echo "FAIL: no free X display"; exit 1; }
Xvfb "$D" -screen 0 1280x1024x24 -nolisten tcp > "$LOG/xvfb.log" 2>&1 &
XPID=$!
trap 'kill $XPID 2>/dev/null || true; rm -rf "$LOG"' EXIT
for _ in $(seq 50); do xdpyinfo -display "$D" > /dev/null 2>&1 && break; sleep 0.1; done
export DISPLAY=$D
shot() { import -window root -crop 1100x820+0+0 "$SHOTS/$1.png"; }

# ---- 1. run loop offered on the view's frame / on the host context / not at all ----
for mode in frame context; do
    "$GUI" "$PLUG" --seconds 2 --runloop $mode > "$LOG/rl_$mode.log" 2>&1 || true
    if grep -q "editor attached 1100x820 (run loop via $mode)" "$LOG/rl_$mode.log" &&
       grep -q "handlers left: 0 fds, 0 timers" "$LOG/rl_$mode.log"; then
        ok "editor opens with the run loop on the $mode and leaves nothing registered on close"
    else bad "run loop via $mode"; cat "$LOG/rl_$mode.log"; fi
done
set +e; "$GUI" "$PLUG" --seconds 1 --runloop none > "$LOG/rl_none.log" 2>&1; rc=$?; set -e
if [ $rc -eq 3 ] && grep -q "refused" "$LOG/rl_none.log"; then ok "no run loop: the editor refuses, the host can show its generic editor"
else bad "no run loop (exit $rc)"; cat "$LOG/rl_none.log"; fi
if SB_SIMPLE_UI=1 "$GUI" "$PLUG" --seconds 1 2>&1 | grep -q "no editor"; then ok "SB_SIMPLE_UI=1 gives the host generic editor (simple test UI)"
else bad "SB_SIMPLE_UI"; fi

# ---- 2. a scripted session ----
"$GUI" "$PLUG" --seconds 24 --dump > "$LOG/session.log" 2>&1 &
GPID=$!
tap() { xdotool mousemove "$1" "$2"; sleep 0.15; xdotool click 1; sleep 0.15; }
dbl() { xdotool mousemove "$1" "$2"; sleep 0.15; xdotool click --repeat 2 --delay 80 1; sleep 0.15; }
sleep 1.3; shot 01_initial
xdotool mousemove 86 616; sleep 0.15
xdotool mousedown 1; sleep 0.12; xdotool mouseup 1                    # Trigger
sleep 1.8; shot 02_trigger_effect
tap 614 616                                                          # Hold Speed on
sleep 1.8; shot 03_hold
xdotool mousemove 86 523; sleep 0.15                                 # Speed knob drag up
xdotool mousedown 1; sleep 0.1
xdotool mousemove 86 505; sleep 0.05; xdotool mousemove 86 490; sleep 0.05; xdotool mouseup 1
sleep 0.3; shot 04_knob_dragged
dbl 86 523                                                           # double click = default 1x
sleep 0.3
xdotool mousemove 132 668; sleep 0.15                                # Duration slider drag
xdotool mousedown 1; sleep 0.1
xdotool mousemove 155 668; sleep 0.05; xdotool mousemove 178 668; sleep 0.05; xdotool mouseup 1
sleep 0.3
dbl 132 668                                                          # double click = default 1200 ms
sleep 0.3
tap 86 523; xdotool key Down; sleep 0.15                              # focus Speed knob; 1.00 -> 0.96 x
sleep 0.2; shot 05_keyboard_speed
tap 218 616                                                          # focus Hit button
xdotool keydown space; sleep 0.12; xdotool keyup space               # Hit from the keyboard
sleep 0.3
tap 746 616                                                          # Release Speed (reset motion)
sleep 0.3
xdotool mousemove 900 29; sleep 0.15                                 # open preset list
xdotool mousedown 1; sleep 0.12; xdotool mouseup 1
sleep 0.45; shot 06_preset_menu
xdotool mousemove 900 74; sleep 0.25
xdotool click 1                                                      # "Short Buckle"
sleep 0.8; shot 07_short_buckle
wait $GPID || true
S="$LOG/session.log"
cp "$S" "$SHOTS/session.log"

chk() { if grep -qE "$2" "$S"; then ok "$1"; else bad "$1  (expected /$2/)"; fi; }
first_t() { grep -m1 -E "$1" "$S" | sed -E 's/^t=([0-9.]+).*/\1/'; }
chk "Trigger button sends 1 then 0 (one rising edge)" "edit id=4 value=1\.0000"
chk "Trigger release sends 0" "edit id=4 value=0\.0000"
chk "processor reports Effect after the trigger" "state=Effect"
chk "Hold button toggles Speed Hold on" "edit id=36 value=1\.0000"
chk "processor reports Hold" "state=Hold"
chk "Speed knob drag edits Speed" "edit id=26 value=0\.[1-9][0-9]+"
chk "double click resets Speed to its default (1.000 x)" "edit id=26 value=0\.2500"
chk "Duration slider drag edits Duration" "edit id=2 value=0\.[0-9]+"
chk "double click resets Duration to its default (1200 ms)" "edit id=2 value=0\.6638"
chk "arrow key on Speed knob: 1.00 -> 0.96 x" "edit id=26 value=0\.2400"
chk "Release Speed button fires" "edit id=37 value=1\.0000"
chk "preset list applies Short Buckle as one group edit" "group begin"
chk "preset sets Shape to Short Buckle" "edit id=0 value=0\.5000"
chk "preset restores Legacy mode" "edit id=24 value=0\.0000"
n33=$(grep -c "edit id=33 value=1.0000" "$S" || true)
[ "$n33" -ge 2 ] && ok "Space on the focused Hit button fires it ($n33 hits in total)" || bad "keyboard Hit ($n33)"
grep -qE "^param shape +Short Buckle" "$S" && ok "final Shape is Short Buckle" || bad "final shape"
grep -qE "^param mode +Legacy" "$S" && ok "final playback mode is Legacy (factory preset)" || bad "final mode"
grep -qE "^param speed +1\\.000 x" "$S" && ok "final Speed is 1.000 x (factory preset resets it)" || bad "final speed"
grep -q "handlers left: 0 fds, 0 timers" "$S" && ok "closing the editor leaves no run loop handlers" || bad "handlers left after close"
grep -qE "key .* -> not used" "$S" && echo "note: some keys reached the host window, not the editor"

# Hold -> Hold state after the fixed 1500 ms playback latency (plus UI tick)
tH=$(first_t "edit id=36 value=1\\.0000"); tS=$(first_t "state=Hold")
python3 -c "import sys; d=$tS-$tH; print(f'     Hold state shown {d*1000:.0f} ms after the click'); sys.exit(0 if 1.45<=d<1.80 else 1)" \
    && ok "state follows Hold after the 1500 ms latency" || bad "state delay"

# screenshots: the state strip changes, the popup opens and closes, the canvas updates, nothing is blank
python3 - "$SHOTS" <<'EOF' && ok "screenshots differ where expected (state strip, knob, popup, canvas)" || { echo "FAIL screenshot checks"; exit 1; }
import sys
from PIL import Image, ImageChops
d = sys.argv[1]
names = ["01_initial", "02_trigger_effect", "03_hold", "04_knob_dragged",
         "05_keyboard_speed", "06_preset_menu", "07_short_buckle"]
im = {n: Image.open(f"{d}/{n}.png").convert("RGB") for n in names}
def diff(a, b, box):
    return ImageChops.difference(im[a].crop(box), im[b].crop(box)).getbbox() is not None
states = (716, 70, 1076, 98)
canvas = (24, 112, 740, 428)
menu = (800, 14, 1080, 110)
assert diff("01_initial", "02_trigger_effect", states), "state strip did not change on Trigger"
assert diff("02_trigger_effect", "03_hold", states), "state strip did not change on Hold"
assert diff("03_hold", "04_knob_dragged", (24, 462, 740, 584)), "Speed knob did not move"
assert diff("05_keyboard_speed", "06_preset_menu", menu), "preset list did not open"
assert diff("06_preset_menu", "07_short_buckle", menu), "preset list did not close"
assert diff("01_initial", "07_short_buckle", canvas), "canvas header did not follow preset/duration"
assert diff("01_initial", "07_short_buckle", (24, 70, 740, 100)), "mode/gesture strip did not change on preset"
assert not diff("05_keyboard_speed", "07_short_buckle", (360, 592, 484, 640)), "untouched Push button repainted dirty"
for n, i in im.items():
    assert i.size == (1100, 820) and i.getextrema() != ((0, 0), (0, 0), (0, 0)), n + " is blank"
EOF
echo "screenshots: $SHOTS"
[ $fail -eq 0 ] && echo "gui e2e: all passed" || { echo "gui e2e: FAILED"; exit 1; }
