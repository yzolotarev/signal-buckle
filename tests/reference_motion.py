"""Compare C++ curves and audio to the user's approved offline prototype.

Usage: python tests/reference_motion.py /path/to/buckle_v3.py [build/rel]
Requires numpy/scipy in a test-only environment.
"""
import pathlib
import runpy
import subprocess
import sys
import tempfile
import numpy as np
from scipy.io import wavfile

reference = runpy.run_path(sys.argv[1])
build = pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else "build/rel").resolve()
rows = np.array([list(map(float, s.split())) for s in subprocess.check_output(
    [str(build / "sb_motion_tests"), "--curves"], text=True).splitlines()])
sr = 48000
names = list(reference["curves"])
with tempfile.TemporaryDirectory(prefix="sb-reference-", dir="/tmp/opencode") as directory:
    folder = pathlib.Path(directory)
    t = np.arange(8 * sr) / sr
    # Low tone exposes phase/position errors; upper band tests the same sinc resampler.
    x = np.stack([.2*np.sin(2*np.pi*110*t)+.03*np.sin(2*np.pi*7000*t),
                  .17*np.cos(2*np.pi*167*t)], axis=1).astype(np.float32)
    wavfile.write(folder / "dry.wav", sr, x)
    for k, name in enumerate(names):
        a, b = zip(*reference["curves"][name])
        full_t = np.arange(round(a[-1]*sr)+1)/sr
        r = reference["PchipInterpolator"](a, b)(full_t)-1
        if name in reference["rebound"]:
            lo, hi = reference["rebound"][name]
            w = np.sin(np.pi*np.clip((full_t-lo)/(hi-lo), 0, 1))**2
            r -= w*r.sum()/w.sum()
        subset = rows[rows[:, 0] == k]
        expected = 1+r[np.rint(subset[:, 1]*sr).astype(int)]
        error = np.max(np.abs(subset[:, 2]-expected))
        assert error < 4e-5, (name, "rate error", error)
        subprocess.run([str(build/"sbrender"),str(folder/"dry.wav"),str(folder/"wet.wav"),
                        "--set","mode=2","--set",f"gesture={k}","--set",f"duration={a[-1]*1000}",
                        "--trigger","2"], check=True)
        _, actual = wavfile.read(folder/"wet.wav")
        expected_audio = reference["run"](x,[(2,name,1)])
        # Position compensation is integrated analytically in C++, while the prototype
        # uses a discrete sum. Phase error must stay small at the fundamental.
        from scipy.signal import butter, sosfilt
        lp = butter(4, 500, fs=sr, output="sos")
        diff = sosfilt(lp, actual-expected_audio, axis=0)
        rms = np.sqrt(np.mean(diff**2))
        assert rms < .001, (name, "low-band audio RMS difference", rms)
        # Before the event, processing must be exactly transparent.
        assert np.array_equal(actual[:2*sr], x[:2*sr])
        print(f"{name:7s} rate error {error:.3g}; low-band RMS difference {rms:.3g}")
