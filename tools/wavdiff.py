#!/usr/bin/env python3
"""Compare two float/PCM WAV files sample by sample.
usage: wavdiff.py A.wav B.wav [--from SEC] [--to SEC] [--max-db DB]
Prints the peak difference in dBFS; exit 1 if it is above --max-db (default: must be bit-identical)."""
import argparse, struct, sys
import numpy as np


def read(path):
    d = open(path, "rb").read()
    assert d[:4] == b"RIFF" and d[8:12] == b"WAVE", path
    pos, fmt, data = 12, None, None
    while pos + 8 <= len(d):
        cid, ln = d[pos:pos + 4], struct.unpack("<I", d[pos + 4:pos + 8])[0]
        body = d[pos + 8:pos + 8 + ln]
        if cid == b"fmt ":
            tag, ch, sr, _, _, bits = struct.unpack("<HHIIHH", body[:16])
            if tag == 0xFFFE: tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, ch, sr, bits)
        elif cid == b"data":
            data = body
        pos += 8 + ln + (ln & 1)
    tag, ch, sr, bits = fmt
    if tag == 3 and bits == 32: x = np.frombuffer(data, "<f4")
    elif tag == 1 and bits == 16: x = np.frombuffer(data, "<i2") / 32768.0
    elif tag == 1 and bits == 24:
        b = np.frombuffer(data, np.uint8).reshape(-1, 3).astype(np.int32)
        x = ((b[:, 0] << 8) | (b[:, 1] << 16) | (b[:, 2] << 24)) / 2147483648.0
    else: raise SystemExit(f"unsupported format {fmt}")
    return x.reshape(-1, ch).astype(np.float64), sr


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("a"); ap.add_argument("b")
    ap.add_argument("--from", dest="t0", type=float, default=0.0)
    ap.add_argument("--to", dest="t1", type=float)
    ap.add_argument("--max-db", type=float)
    ap.add_argument("--label", default="")
    a = ap.parse_args()
    x, sr = read(a.a); y, sr2 = read(a.b)
    n = min(len(x), len(y))
    i0 = int(a.t0 * sr); i1 = n if a.t1 is None else min(n, int(a.t1 * sr))
    d = np.abs(x[i0:i1] - y[i0:i1])
    peak = d.max() if d.size else 0.0
    db = 20 * np.log10(peak) if peak > 0 else -np.inf
    where = (i0 + int(np.argmax(d.max(axis=1)))) / sr if peak > 0 else None
    ok = peak == 0 if a.max_db is None else db <= a.max_db
    verdict = "OK " if ok else "BAD"
    detail = "bit-identical" if peak == 0 else f"peak diff {db:.1f} dBFS at {where:.4f} s"
    print(f"{verdict} {a.label or (a.a + ' vs ' + a.b)}: {detail}  [{i0/sr:.2f}-{i1/sr:.2f} s]")
    sys.exit(0 if ok else 1)
