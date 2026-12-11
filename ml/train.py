"""Train the advisory beat classifier on DS1, report once on DS2.

The model is small on purpose (~8k parameters) so the C forward pass in core/cnn.c is
cheap and auditable. Nothing here is tuned on DS2: epochs, learning rate and class
weights are fixed in advance; DS2 is evaluated once at the end.

Usage: python ml/train.py            -> ml/model.pt, ml/report.md
"""
import os
import sys
import time

import numpy as np
import torch
from torch import nn

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from beats import CLASSES, DS1, DS2, load_set  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
SEED = 7
EPOCHS = 12
BATCH = 256
LR = 1e-3


class BeatCNN(nn.Module):
    def __init__(self) -> None:
        super().__init__()
        self.c1 = nn.Conv1d(1, 16, 7)
        self.c2 = nn.Conv1d(16, 32, 5)
        self.c3 = nn.Conv1d(32, 32, 5)
        self.fc = nn.Linear(32, 5)
        self.pool = nn.MaxPool1d(2)
        self.act = nn.ReLU()

    def forward(self, x: torch.Tensor) -> torch.Tensor:  # x: [B, 1, 256]
        x = self.pool(self.act(self.c1(x)))   # 250 -> 125
        x = self.pool(self.act(self.c2(x)))   # 121 -> 60
        x = self.act(self.c3(x))              # 56
        x = x.mean(dim=2)                     # global average pool -> [B, 32]
        return self.fc(x)


def per_class(cm: np.ndarray) -> list[tuple[str, int, float, float]]:
    rows = []
    for i, c in enumerate(CLASSES):
        tp = cm[i, i]
        se = tp / cm[i].sum() if cm[i].sum() else float("nan")
        ppv = tp / cm[:, i].sum() if cm[:, i].sum() else float("nan")
        rows.append((c, int(cm[i].sum()), se, ppv))
    return rows


def main() -> int:
    torch.manual_seed(SEED)
    np.random.seed(SEED)
    torch.set_num_threads(max(1, (os.cpu_count() or 2) // 2))

    t0 = time.time()
    xtr, ytr = load_set(DS1)
    xte, yte = load_set(DS2)
    print(f"DS1 {len(ytr)} beats, DS2 {len(yte)} beats, loaded in {time.time() - t0:.0f} s")

    counts = np.bincount(ytr, minlength=5).astype(np.float64)
    # inverse-frequency weights, square-rooted to avoid over-weighting the tiny F/Q classes
    w = np.sqrt(counts.sum() / np.maximum(counts, 1))
    w = w / w.mean()
    print("DS1 class counts", dict(zip(CLASSES, counts.astype(int))), "weights", np.round(w, 2))

    model = BeatCNN()
    nparams = sum(p.numel() for p in model.parameters())
    opt = torch.optim.Adam(model.parameters(), lr=LR)
    lossf = nn.CrossEntropyLoss(weight=torch.tensor(w, dtype=torch.float32))
    X = torch.from_numpy(xtr).unsqueeze(1)
    Y = torch.from_numpy(ytr)

    for ep in range(EPOCHS):
        model.train()
        perm = torch.randperm(len(Y))
        tot = 0.0
        for i in range(0, len(Y), BATCH):
            idx = perm[i : i + BATCH]
            opt.zero_grad()
            loss = lossf(model(X[idx]), Y[idx])
            loss.backward()
            opt.step()
            tot += loss.item() * len(idx)
        print(f"epoch {ep + 1:2d}  train loss {tot / len(Y):.4f}")

    model.eval()
    with torch.no_grad():
        pred = model(torch.from_numpy(xte).unsqueeze(1)).argmax(1).numpy()
    cm = np.zeros((5, 5), dtype=np.int64)
    for t, p in zip(yte, pred):
        cm[t, p] += 1
    acc = (pred == yte).mean()

    torch.save(model.state_dict(), os.path.join(HERE, "model.pt"))

    lines = [
        "# Beat classifier report",
        "",
        "Advisory only: this classifier never gates an alarm or a shock.",
        "",
        f"- Model: 1D CNN, {nparams} parameters (`ml/train.py`), float32, C forward pass in `core/cnn.c`.",
        f"- Training: DS1 ({len(ytr)} beats), {EPOCHS} epochs, Adam lr {LR}, batch {BATCH},"
        " sqrt inverse-frequency class weights, seed 7. Fixed in advance; nothing tuned on DS2.",
        f"- Test: DS2 ({len(yte)} beats), inter-patient (de Chazal 2004), evaluated once.",
        f"- Overall DS2 accuracy: {acc * 100:.2f}% (dominated by class N; read the per-class table).",
        "",
        "| class | DS2 beats | Se | +P |",
        "|---|---:|---:|---:|",
    ]
    for c, n, se, ppv in per_class(cm):
        lines.append(f"| {c} | {n} | {se * 100:.1f}% | {ppv * 100:.1f}% |")
    lines += ["", "Confusion matrix (rows = truth, columns = prediction):", "", "| | " + " | ".join(CLASSES) + " |",
              "|---|" + "---:|" * 5]
    for i, c in enumerate(CLASSES):
        lines.append(f"| **{c}** | " + " | ".join(str(v) for v in cm[i]) + " |")
    lines += ["", "Known weakness: S (supraventricular ectopic) beats look like normal beats in a single",
              "beat window; inter-patient S detection is hard for every published method, and this",
              "small model is no exception. That is one reason the classifier is advisory."]
    with open(os.path.join(HERE, "report.md"), "w", encoding="utf8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines[10:]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
