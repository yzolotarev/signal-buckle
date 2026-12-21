#!/usr/bin/env bash
# New playback modes through the actual VST3 binary and host state round trips.
set -euo pipefail
B=${1:-build/rel}
H="$B/bin/Release/sbhost"
P="$B/VST3/Release/SignalBuckle.vst3"
T=$(mktemp -d /tmp/opencode/sb-motion-e2e.XXXXXX)
trap 'rm -rf "$T"' EXIT
D=demo/dry/music_long_notes.wav
for gesture in 0 1 2 3 4 5 6 7 8; do
    args=(--set mode=2 --set gesture="$gesture" --set duration=1340 --trigger 2)
    if [ "$gesture" = 8 ]; then
        args+=(--set point_1_speed=0.4 --set point_2_speed=1.4)
    fi
    "$H" "$P" "$D" "$T/a.wav" "${args[@]}" --block 64 > /dev/null
    "$H" "$P" "$D" "$T/b.wav" "${args[@]}" --mode realtime --block random:19 --reopen > /dev/null
    python3 tools/wavdiff.py "$T/a.wav" "$T/b.wav" --label "gesture $gesture: reopen / realtime / random blocks"
done
args=(--set mode=3 --set chaos=37)
for at in 2 2.08 2.16 2.24 2.32 2.40 2.48 2.56 2.64 2.72; do
    args+=(--trigger "$at")
done
"$H" "$P" "$D" "$T/a.wav" "${args[@]}" --block 64 > /dev/null
"$H" "$P" "$D" "$T/b.wav" "${args[@]}" --mode realtime --block random:2 --reopen > /dev/null
python3 tools/wavdiff.py "$T/a.wav" "$T/b.wav" --label "ten impacts: reopen / realtime / random blocks"
# MIDI velocity 1 is equivalent to the same physics Hit automation, at exact sample offsets.
args=(--set mode=3 --set chaos=37)
for at in 2 2.08 2.16 2.24 2.32 2.40 2.48 2.56 2.64 2.72; do
    args+=(--midi "$at:61:1")
done
"$H" "$P" "$D" "$T/midi.wav" "${args[@]}" --block random:8 > /dev/null
python3 tools/wavdiff.py "$T/a.wav" "$T/midi.wav" --label "MIDI note 61 == physics Trigger"
"$H" "$P" "$D" "$T/soft.wav" --set mode=3 --midi 2:61:0.2 > /dev/null
"$H" "$P" "$D" "$T/hard.wav" --set mode=3 --midi 2:61:1 > /dev/null
# Make an explicit mono detector stimulus, no copyrighted audio.
python3 - "$T" <<'PY'
import sys, wave
import numpy as np
sys.path.insert(0,"tools")
from wavdiff import read
a,sr=read("demo/dry/music_long_notes.wav")
x=np.zeros(len(a),dtype="<i2")
for t in [2+i*.08 for i in range(10)]:
    n=round(t*sr); x[n:n+32]=26000
with wave.open(sys.argv[1]+"/side.wav","wb") as f:
    f.setparams((1,2,sr,0,"NONE","not compressed")); f.writeframes(x.tobytes())
# Right-only transients must fire, and opposite polarity must not cancel in the detector.
for name,left in [("side_right.wav", np.zeros_like(x)), ("side_opposite.wav", -x)]:
    with wave.open(sys.argv[1]+"/"+name,"wb") as f:
        f.setparams((2,2,sr,0,"NONE","not compressed"))
        f.writeframes(np.stack([left,x], axis=1).astype("<i2").tobytes())

soft,_=read(sys.argv[1]+"/soft.wav"); hard,_=read(sys.argv[1]+"/hard.wav")
assert np.max(abs(soft-hard))>.01, "MIDI velocity has no effect"
PY
args=(--set mode=3 --set sidechain=1 --sidechain "$T/side.wav")
"$H" "$P" "$D" "$T/sc.wav" "${args[@]}" --block 64 > /dev/null
"$H" "$P" "$D" "$T/sc2.wav" "${args[@]}" --mode realtime --block random:3 --reopen > /dev/null
python3 tools/wavdiff.py "$T/sc.wav" "$T/sc2.wav" --label "sidechain: reopen / realtime / random blocks"
for variant in right opposite; do
    "$H" "$P" "$D" "$T/stereo-$variant.wav" --set mode=3 --set sidechain=1 --sidechain "$T/side_$variant.wav" --block 1024 > /dev/null
    python3 tools/wavdiff.py "$T/sc.wav" "$T/stereo-$variant.wav" --label "stereo sidechain ($variant), block 1024 == mono, block 64"
done
python3 - "$T/sc.wav" <<'PY'
import sys
sys.path.insert(0,"tools")
from wavdiff import read
import numpy as np
dry,sr=read("demo/dry/music_long_notes.wav"); wet,_=read(sys.argv[1])
assert np.array_equal(dry[:2*sr],wet[:2*sr]), "sidechain hit started early"
assert np.max(abs(dry[2*sr:3*sr]-wet[2*sr:3*sr]))>.01, "sidechain does not affect playback"
PY
echo "motion plug-in e2e: passed"
