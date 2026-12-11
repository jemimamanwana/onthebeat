"""Convert MIT-BIH records (ml/data/mitdb) into the simple binary format the C code reads.

Output per record, in ml/data/bin/ (or --out):
  <rec>.ecg : b"OTB1", uint32 n, uint32 fs, then n x int16 (MLII, baseline-centred ADC units)
  <rec>.ann : b"OTA1", uint32 n, then n x (uint32 sample, uint8 symbol, 3 pad bytes)
  <rec>.exc : b"OTX1", uint32 n, then n x (uint32 start, uint32 end) sample ranges of
              ventricular flutter/fibrillation, which ANSI/AAMI EC57 excludes from
              beat-detection scoring (there are no beats to detect there)

Only beat annotations are written. Records 102 and 104 have no MLII lead; their first
channel is used instead and this is printed.

Usage: python ml/export_records.py [--out DIR] [--seconds S] [records...]
"""
import argparse
import os
import struct
import sys

import numpy as np
import wfdb

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "data", "mitdb")

# MIT-BIH beat annotation symbols (everything else is rhythm/noise/comment).
BEAT_SYMBOLS = set("NLRBAaJSVrFejnE/fQ?")


def export(rec: str, out: str, seconds: float | None) -> tuple[int, int]:
    path = os.path.join(SRC, rec)
    sampto = None if seconds is None else int(seconds * 360)
    r = wfdb.rdrecord(path, physical=False, sampto=sampto)
    names = list(r.sig_name)
    ch = names.index("MLII") if "MLII" in names else 0
    if names[ch] != "MLII":
        print(f"  {rec}: no MLII lead, using {names[ch]}", file=sys.stderr)
    sig = r.d_signal[:, ch].astype(np.int32) - int(r.adc_zero[ch])
    sig = np.clip(sig, -32768, 32767).astype("<i2")

    a = wfdb.rdann(path, "atr", sampto=sampto)
    beats = [(int(s), sym) for s, sym in zip(a.sample, a.symbol) if sym in BEAT_SYMBOLS]

    # ventricular flutter/fibrillation episodes from the rhythm annotations
    exc, start = [], None
    for samp, note in zip(a.sample, a.aux_note):
        note = (note or "").replace("\x00", "").strip()
        if not note.startswith("("):
            continue
        if note == "(VFL" and start is None:
            start = int(samp)
        elif start is not None and note != "(VFL":
            exc.append((start, int(samp)))
            start = None
    if start is not None:
        exc.append((start, len(sig)))

    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, rec + ".exc"), "wb") as f:
        f.write(b"OTX1" + struct.pack("<I", len(exc)))
        for s0, s1 in exc:
            f.write(struct.pack("<II", s0, s1))
    with open(os.path.join(out, rec + ".ecg"), "wb") as f:
        f.write(b"OTB1" + struct.pack("<II", len(sig), int(r.fs)))
        f.write(sig.tobytes())
    with open(os.path.join(out, rec + ".ann"), "wb") as f:
        f.write(b"OTA1" + struct.pack("<I", len(beats)))
        for s, sym in beats:
            f.write(struct.pack("<IB3x", s, ord(sym)))
    return len(sig), len(beats)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(HERE, "data", "bin"))
    ap.add_argument("--seconds", type=float, default=None, help="export only the first S seconds")
    ap.add_argument("records", nargs="*")
    args = ap.parse_args()
    recs = args.records or sorted(f[:-4] for f in os.listdir(SRC) if f.endswith(".atr"))
    for rec in recs:
        n, b = export(rec, args.out, args.seconds)
        print(f"{rec}: {n} samples, {b} beats")
    return 0


if __name__ == "__main__":
    sys.exit(main())
