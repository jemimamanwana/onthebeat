"""Beat extraction shared by train.py and export_c.py.

MIT-BIH lead MLII (first channel for records without it), 256-sample windows centred on
the annotated R peak, z-scored per window, AAMI classes (ANSI/AAMI EC57):
  N: N L R e j      S: A a J S      V: V E      F: F      Q: / f Q
Inter-patient split of de Chazal et al. (2004); paced records 102 104 107 217 excluded.
"""
import os

import numpy as np
import wfdb

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "data", "mitdb")

DS1 = "101 106 108 109 112 114 115 116 118 119 122 124 201 203 205 207 208 209 215 220 223 230".split()
DS2 = "100 103 105 111 113 117 121 123 200 202 210 212 213 214 219 221 222 228 231 232 233 234".split()

CLASSES = ["N", "S", "V", "F", "Q"]
AAMI = {}
for sym in "NLRej":
    AAMI[sym] = 0
for sym in "AaJS":
    AAMI[sym] = 1
for sym in "VE":
    AAMI[sym] = 2
AAMI["F"] = 3
for sym in "/fQ":
    AAMI[sym] = 4

WIN = 256
HALF = WIN // 2


def zscore(w: np.ndarray) -> np.ndarray:
    w = w.astype(np.float32)
    return (w - w.mean()) / (w.std() + 1e-6)


def load_record(rec: str) -> tuple[np.ndarray, np.ndarray]:
    """Return (windows [n, 256] float32, labels [n] int64) for one record."""
    path = os.path.join(SRC, rec)
    r = wfdb.rdrecord(path, physical=False)
    names = list(r.sig_name)
    ch = names.index("MLII") if "MLII" in names else 0
    sig = r.d_signal[:, ch].astype(np.float32)
    a = wfdb.rdann(path, "atr")
    xs, ys = [], []
    for s, sym in zip(a.sample, a.symbol):
        if sym not in AAMI or s < HALF or s + HALF > len(sig):
            continue
        xs.append(zscore(sig[s - HALF : s + HALF]))
        ys.append(AAMI[sym])
    return np.stack(xs), np.array(ys, dtype=np.int64)


def load_set(records: list[str]) -> tuple[np.ndarray, np.ndarray]:
    parts = [load_record(r) for r in records]
    return np.concatenate([p[0] for p in parts]), np.concatenate([p[1] for p in parts])
