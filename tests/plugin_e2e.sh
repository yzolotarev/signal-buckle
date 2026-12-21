#!/usr/bin/env bash
# End-to-end checks on the BUILT plug-in binary through a real VST3 hosting path (tools/sbhost):
# realtime == offline, any block split, save/reopen, transport jump, plug-in == engine renderer.
# usage: tests/plugin_e2e.sh [BUILD_DIR]   (needs demo/dry from tools/make_test_material.py)
set -uo pipefail
B=${1:-build/rel}
H="$B/bin/Release/sbhost"; R="$B/sbrender"; P="$B/VST3/Release/SignalBuckle.vst3"
D=demo/dry; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fail=0
diff_() { python3 -I tools/wavdiff.py "$@" || fail=$((fail+1)); }
EV=(--preset wavering --trigger 1.0 --trigger 1.6 --hold 4.0:10.0 --ramp 5:7 wow_depth=12:35 --ramp 7:8 high_cut=2800:1100 --trigger 12.0)

"$H" "$P" $D/music_long_notes.wav "$T/off.wav" --mode offline  --block 512 "${EV[@]}" >/dev/null || exit 1
"$H" "$P" $D/music_long_notes.wav "$T/rt.wav"  --mode realtime --block 512 "${EV[@]}" >/dev/null
diff_ "$T/off.wav" "$T/rt.wav" --label "plug-in realtime vs offline"
for b in 32 64 128 1024 random:3 random:77; do
  "$H" "$P" $D/music_long_notes.wav "$T/b.wav" --block $b "${EV[@]}" >/dev/null
  diff_ "$T/off.wav" "$T/b.wav" --label "plug-in block $b vs 512"
done
"$H" "$P" $D/music_long_notes.wav "$T/reopen.wav" --reopen "${EV[@]}" >/dev/null
diff_ "$T/off.wav" "$T/reopen.wav" --label "plug-in saved + reopened vs original"

# plug-in vs engine renderer: same events (Trigger as a 20 ms pulse = one rising edge)
"$R" $D/music_long_notes.wav "$T/eng.wav" --preset wavering --trigger 1.0 --trigger 1.6 --hold 4.0:10.0 \
     --ramp 5:7 wow_depth=12:35 --ramp 7:8 high_cut=2800:1100 --trigger 12.0 >/dev/null
diff_ "$T/off.wav" "$T/eng.wav" --max-db -100 --label "plug-in vs engine renderer (normalisation round-off allowed)"

# factory .vstpreset files load and sound exactly like the same values set as automation
for pr in wavering:Wavering_Tail buckle:Short_Buckle collapse:Signal_Collapse_exp; do
  "$H" "$P" $D/speech.wav "$T/pa.wav" --preset ${pr%%:*} --trigger 3.0 --hold 8:12 >/dev/null
  "$H" "$P" $D/speech.wav "$T/pb.wav" --vstpreset presets/${pr##*:}.vstpreset --trigger 3.0 --hold 8:12 >/dev/null
  diff_ "$T/pa.wav" "$T/pb.wav" --label "preset file ${pr##*:}.vstpreset == built-in values"
done
# A fresh instance starts as the playback instrument's Launch gesture.
"$H" "$P" $D/speech.wav "$T/fresh.wav" --trigger 3.0 --hold 8:12 >/dev/null
"$H" "$P" $D/speech.wav "$T/pa.wav" --set mode=2 --set gesture=0 --set duration=1340 --trigger 3.0 --hold 8:12 >/dev/null
diff_ "$T/fresh.wav" "$T/pa.wav" --label "fresh instance == Launch"

# bypass / no events: output equals input after latency compensation
"$H" "$P" $D/speech.wav "$T/idle.wav" --preset buckle >/dev/null
diff_ $D/speech.wav "$T/idle.wav" --label "plug-in without events == dry"
"$H" "$P" $D/speech.wav "$T/byp.wav" --preset buckle --set bypass=1 --hold 1:15 >/dev/null
diff_ $D/speech.wav "$T/byp.wav" --label "plug-in bypassed with Hold on == dry"

# sample-rate matrix through the plug-in: null without events, reported 1500 ms compensated
for r in 44100 96000; do
  ffmpeg -v error -y -i $D/speech.wav -ar $r -c:a pcm_f32le "$T/sr$r.wav"
  out=$("$H" "$P" "$T/sr$r.wav" "$T/sr${r}_o.wav" --preset wavering)
  diff_ "$T/sr$r.wav" "$T/sr${r}_o.wav" --label "plug-in at $r Hz without events == dry ($out)"
  "$H" "$P" "$T/sr$r.wav" "$T/sr${r}_h.wav" --preset wavering --block random:5 --hold 2:6 >/dev/null
  "$H" "$P" "$T/sr$r.wav" "$T/sr${r}_h2.wav" --preset wavering --block 64 --mode realtime --hold 2:6 >/dev/null
  diff_ "$T/sr${r}_h.wav" "$T/sr${r}_h2.wav" --label "plug-in at $r Hz: Hold render, random blocks offline == 64 realtime"
done

# transport: a 4 s Collapse fired at 1.0 s, playback jumps at 1.5 s back to 0.2 s.
# The running event fades out on pre-jump audio, so output from the jump on (output 1.5 s =
# timeline 0.2 s) must be exactly dry until timeline 1.0 s, where the Trigger lane fires again.
"$H" "$P" $D/music_long_notes.wav "$T/jump.wav" --preset collapse --trigger 1.0 --jump 1.5:0.2 >/dev/null
python3 -I - "$D/music_long_notes.wav" "$T/jump.wav" <<'PY' || fail=$((fail+1))
import sys; sys.path.insert(0, "tools")
from wavdiff import read
import numpy as np
dry, sr = read(sys.argv[1]); out, _ = read(sys.argv[2])
seg_out = out[int(1.5 * sr):int(2.3 * sr)]   # output 1.5..2.3 s = timeline 0.2..1.0 s
seg_dry = dry[int(0.2 * sr):int(1.0 * sr)]
pre = np.abs(out[int(1.0 * sr):int(1.4 * sr)] - dry[int(1.0 * sr):int(1.4 * sr)]).max()
assert pre > 0.01, "the event before the jump did not play at timeline 1.0 s"
assert np.abs(out[int(0.9 * sr):int(1.0 * sr)] - dry[int(0.9 * sr):int(1.0 * sr)]).max() == 0, "event started early"
n = min(len(seg_out), len(seg_dry)); d = np.abs(seg_out[:n] - seg_dry[:n]).max()
ok = d == 0
print(("OK " if ok else "BAD") + f" transport jump: no stale event after the jump (peak diff {d:.3g})")
sys.exit(0 if ok else 1)
PY
echo; [ $fail -eq 0 ] && echo "plug-in e2e: all passed" || echo "plug-in e2e: $fail failed"
exit $fail
