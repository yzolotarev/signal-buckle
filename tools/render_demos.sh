#!/usr/bin/env bash
# Render the A/B demo set: the same dry material with and without the effect.
# Outside events the output equals the dry input sample for sample, so A and B are level-matched
# by construction (no per-burst normalising). Each WAV gets a .txt with the exact parameters.
# usage: tools/render_demos.sh [BUILD_DIR] [DRY_DIR] [OUT_DIR]
set -euo pipefail
B=${1:-build/dsp}; D=${2:-demo/dry}; O=${3:-demo/ab}
R="$B/sbrender"
mkdir -p "$O"
# sbrender wants IN OUT first; wrap so the call sites read naturally
render() { local in=$1 out=$2; shift 2; "$R" "$D/$in.wav" "$O/$out.wav" --report "$O/$out.txt" "$@"; }

# --- Trigger: short events ---------------------------------------------------------------------
render music_long_notes music__wavering_trigger      --preset wavering --trigger 3.0 --trigger 9.5
render music_long_notes music__wavering_trigger_nopitch --preset wavering --set wow_depth=0 --set flutter_depth=0 --trigger 3.0 --trigger 9.5
render music_long_notes music__buckle_trigger        --preset buckle --trigger 2.5 --trigger 6.5 --trigger 10.5
render music_long_notes music__collapse_trigger      --preset collapse --trigger 4.0
render speech           speech__wavering_trigger     --preset wavering --trigger 3.0 --trigger 10.0
render speech           speech__buckle_trigger       --preset buckle --trigger 5.0 --trigger 14.0
render speech           speech__collapse_trigger     --preset collapse --trigger 8.0
render drums_noise      drums__wavering_trigger      --preset wavering --trigger 2.0 --trigger 10.0
render drums_noise      drums__buckle_trigger        --preset buckle --trigger 3.0 --trigger 5.0 --trigger 10.5

# --- Hold: any length, automated while held -----------------------------------------------------
# music: 9 s held Wavering Tail; wobble deepens, tone darkens, stereo partly comes back, then a splice
render music_long_notes music__wavering_hold_automated --preset wavering --hold 4.0:13.0 \
    --ramp 6:9 wow_depth=12:30 --ramp 9:11 high_cut=2800:1200 --ramp 11:12.5 width=5:60
# same hold, smooth return (release 400 ms) instead of the splice
render music_long_notes music__wavering_hold_smooth_return --preset wavering --set release=400 --hold 4.0:13.0
render speech           speech__buckle_hold          --preset buckle --hold 6.0:18.0
render drums_noise      drums__collapse_hold_on_noise --preset collapse --set duration=1500 --hold 9.0:12.6
echo "done: $O"
