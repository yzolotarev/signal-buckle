#!/usr/bin/env python3
"""Generate original dry test material for A/B checks (docs/TZ.md section 6.1).
Everything here is synthesized or spoken by a local TTS voice, so the demos can be published.

usage: python3 tools/make_test_material.py OUT_DIR [--voice PATH_TO_PIPER_ONNX]
writes music_long_notes.wav, speech.wav, drums_noise.wav (48 kHz, stereo, float32)
"""
import argparse, os, subprocess, tempfile, wave
import numpy as np

SR = 48000


def write_wav(path, x):
    x = np.asarray(x, dtype=np.float32)
    if x.ndim == 1:
        x = np.stack([x, x], 1)
    import struct
    data = x.astype("<f4").tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE")
        f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 3, x.shape[1], SR, SR * 4 * x.shape[1], 4 * x.shape[1], 32))
        f.write(b"data" + struct.pack("<I", len(data)) + data)


def one_pole_lp(x, fc):
    a = np.exp(-2 * np.pi * fc / SR)
    y = np.empty_like(x)
    s = 0.0
    for i, v in enumerate(x):
        s = (1 - a) * v + a * s
        y[i] = s
    return y


def saw(f, n, phase=0.0):
    t = np.arange(n) / SR
    return 2 * ((f * t + phase) % 1.0) - 1


def adsr(n, a=0.05, r=0.4):
    e = np.ones(n)
    na, nr = int(a * SR), int(r * SR)
    e[:na] = np.linspace(0, 1, na)
    e[-nr:] *= np.linspace(1, 0, nr)
    return e


def note_hz(m):
    return 440.0 * 2 ** ((m - 69) / 12)


def music():
    """Slow chords with long notes: pad spread wide, bass and lead in the centre."""
    bar = 4.0
    chords = [[57, 60, 64], [53, 57, 60], [48, 52, 55], [55, 59, 62]]  # Am F C G
    bass = [45, 41, 36, 43]
    lead = [[76, 74], [72, 69], [67, 72], [71, 74]]
    n = int(bar * len(chords) * SR)
    L = np.zeros(n); R = np.zeros(n)
    rng = np.random.default_rng(3)
    for k, ch in enumerate(chords):
        s, m = int(k * bar * SR), int(bar * SR)
        env = adsr(m, 0.6, 1.0)
        for j, note in enumerate(ch):
            for det, pan in ((-0.06, 0.15), (0.06, 0.85)):  # two detuned voices per note, hard-ish panned
                v = saw(note_hz(note) * 2 ** (det / 12), m, rng.random()) * env * 0.07
                v = one_pole_lp(v, 1800)
                L[s:s + m] += v * np.cos(pan * np.pi / 2) * 1.2
                R[s:s + m] += v * np.sin(pan * np.pi / 2) * 1.2
        t = np.arange(m) / SR
        b = (0.5 * np.sin(2 * np.pi * note_hz(bass[k]) * t) + 0.15 * one_pole_lp(saw(note_hz(bass[k]), m), 400)) * adsr(m, 0.02, 0.3) * 0.5
        L[s:s + m] += b; R[s:s + m] += b
        half = m // 2
        for j, note in enumerate(lead[k]):  # two long lead notes per bar, plain (no vibrato) so wow is audible
            seg = np.arange(half) / SR
            f = note_hz(note)
            v = (np.sin(2 * np.pi * f * seg) + 0.3 * np.sin(4 * np.pi * f * seg) + 0.12 * np.sin(6 * np.pi * f * seg))
            v *= adsr(half, 0.03, 0.25) * 0.16
            L[s + j * half:s + (j + 1) * half] += v; R[s + j * half:s + (j + 1) * half] += v
    x = np.stack([L, R], 1)
    return x / np.max(np.abs(x)) * 0.7


def speech(voice):
    text = ("Сигнал идёт ровно, голос звучит близко и чисто. "
            "Потом плёнка будто цепляется, звук сужается и уходит вдаль. "
            "А через секунду всё снова открывается, как будто ничего не было. "
            "Раз, два, три, четыре. Проверка длинной фразы с паузами и согласными.")
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "s.wav")
        subprocess.run(["piper", "-m", voice, "-f", p], input=text.encode(), check=True, capture_output=True)
        raw = subprocess.run(["ffmpeg", "-v", "error", "-i", p, "-ar", str(SR), "-ac", "1", "-f", "f32le", "-"],
                             check=True, capture_output=True).stdout
    x = np.frombuffer(raw, dtype=np.float32).astype(np.float64)
    x = np.concatenate([np.zeros(int(0.3 * SR)), x, np.zeros(int(0.5 * SR))])
    return x / np.max(np.abs(x)) * 0.6  # dual mono on purpose: must stay mono through the effect


def drums_noise():
    bpm, bars = 110, 4
    beat = 60 / bpm
    n = int(bars * 4 * beat * SR)
    L = np.zeros(n); R = np.zeros(n)
    rng = np.random.default_rng(7)

    def put(sig, at, pan=0.5):
        i = int(at * SR); j = min(n, i + len(sig))
        L[i:j] += sig[:j - i] * np.cos(pan * np.pi / 2) * 1.41
        R[i:j] += sig[:j - i] * np.sin(pan * np.pi / 2) * 1.41

    t = np.arange(int(0.45 * SR)) / SR
    kick = np.sin(2 * np.pi * (45 * t + (120 - 45) * 0.04 * (1 - np.exp(-t / 0.04)))) * np.exp(-t / 0.18) * 0.9
    ts = np.arange(int(0.25 * SR)) / SR
    snare = (rng.standard_normal(len(ts)) * 0.35 * np.exp(-ts / 0.06) + 0.4 * np.sin(2 * np.pi * 185 * ts) * np.exp(-ts / 0.05))
    th = np.arange(int(0.06 * SR)) / SR
    hat_src = rng.standard_normal(len(th))
    hat = (hat_src - one_pole_lp(hat_src, 7000)) * np.exp(-th / 0.015) * 0.5
    for b in range(bars * 4):
        at = b * beat
        if b % 2 == 0: put(kick, at)
        else: put(snare, at, 0.45)
        for h in range(2):
            put(hat * (1.0 if h == 0 else 0.6), at + h * beat / 2, 0.25 if (b + h) % 2 else 0.75)
    drums = np.stack([L, R], 1)
    # then 4 s of independent L/R pink-ish noise (wide), to hear narrowing and filters on broadband sound
    w = rng.standard_normal((int(4 * SR), 2))
    pink = np.stack([one_pole_lp(w[:, c], 800) * 3 + w[:, c] * 0.3 for c in range(2)], 1)
    pink *= 0.25 / np.max(np.abs(pink))
    x = np.concatenate([drums, np.zeros((int(0.3 * SR), 2)), pink])
    return x / np.max(np.abs(x)) * 0.7


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("out_dir")
    ap.add_argument("--voice", default=os.path.expanduser("~/.local/share/piper/voices/ru_RU-irina-medium.onnx"))
    a = ap.parse_args()
    os.makedirs(a.out_dir, exist_ok=True)
    write_wav(os.path.join(a.out_dir, "music_long_notes.wav"), music())
    write_wav(os.path.join(a.out_dir, "speech.wav"), speech(a.voice))
    write_wav(os.path.join(a.out_dir, "drums_noise.wav"), drums_noise())
    print("written to", a.out_dir)
