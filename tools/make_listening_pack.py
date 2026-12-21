#!/usr/bin/env python3
"""Short A->B listening files: the dry excerpt, 0.7 s of silence, then the SAME excerpt processed.
No gain matching per file: outside events the effect output equals the dry input, so both halves
already share one level (docs/TZ.md 6.1: do not normalise each burst).
usage: python3 tools/make_listening_pack.py [AB_DIR] [DRY_DIR] [OUT_DIR]"""
import os, struct, sys
import numpy as np
sys.path.insert(0, os.path.dirname(__file__))
from wavdiff import read

AB, DRY, OUT = (sys.argv[1:] + ["demo/ab", "demo/dry", "demo/listen"][len(sys.argv) - 1:])[:3]

# (output name, processed file, dry file, from s, to s)
PAIRS = [
    ("01_wavering_tail__music", "music__wavering_trigger", "music_long_notes", 1.8, 5.2),
    ("02_wavering_tail__music_no_pitch", "music__wavering_trigger_nopitch", "music_long_notes", 1.8, 5.2),
    ("03_wavering_tail__speech", "speech__wavering_trigger", "speech", 1.6, 5.0),
    ("04_short_buckle__music", "music__buckle_trigger", "music_long_notes", 5.5, 8.0),
    ("05_short_buckle__speech", "speech__buckle_trigger", "speech", 3.8, 6.4),
    ("06_short_buckle__drums", "drums__buckle_trigger", "drums_noise", 2.0, 6.5),
    ("07_signal_collapse__music", "music__collapse_trigger", "music_long_notes", 3.0, 9.0),
    ("08_HOLD_wavering_automated__music", "music__wavering_hold_automated", "music_long_notes", 2.5, 14.5),
    ("09_HOLD_wavering_smooth_return__music", "music__wavering_hold_smooth_return", "music_long_notes", 11.0, 14.5),
    ("10_HOLD_buckle__speech", "speech__buckle_hold", "speech", 4.5, 19.5),
    ("11_HOLD_collapse__wide_noise", "drums__collapse_hold_on_noise", "drums_noise", 8.2, 13.0),
]


def write24(path, x, sr):
    x = np.clip(x, -1, 1 - 1 / 8388608)
    q = np.round(x * 8388607).astype(np.int32).reshape(-1)
    b = np.empty((q.size, 3), np.uint8)
    b[:, 0] = q & 255; b[:, 1] = (q >> 8) & 255; b[:, 2] = (q >> 16) & 255
    data = b.tobytes(); ch = x.shape[1]
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE")
        f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, ch, sr, sr * ch * 3, ch * 3, 24))
        f.write(b"data" + struct.pack("<I", len(data)) + data)


os.makedirs(OUT, exist_ok=True)
for name, proc, dry, t0, t1 in PAIRS:
    a, sr = read(f"{DRY}/{dry}.wav"); b, _ = read(f"{AB}/{proc}.wav")
    i0, i1 = int(t0 * sr), int(t1 * sr)
    fade = np.linspace(0, 1, int(0.01 * sr))[:, None]
    seg = lambda s: np.concatenate([s[:len(fade)] * fade, s[len(fade):-len(fade)], s[-len(fade):] * fade[::-1]])
    gap = np.zeros((int(0.7 * sr), a.shape[1]))
    write24(f"{OUT}/{name}.wav", np.concatenate([seg(a[i0:i1]), gap, seg(b[i0:i1])]), sr)
    print(f"{OUT}/{name}.wav   ({t1 - t0:.1f} s dry, then the same with the effect)")
