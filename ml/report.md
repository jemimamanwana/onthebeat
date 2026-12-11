# Beat classifier report

Advisory only: this classifier never gates an alarm or a shock.

- Model: 1D CNN, 8037 parameters (`ml/train.py`), float32, C forward pass in `core/cnn.c`.
- Training: DS1 (51000 beats), 12 epochs, Adam lr 0.001, batch 256, sqrt inverse-frequency class weights, seed 7. Fixed in advance; nothing tuned on DS2.
- Test: DS2 (49693 beats), inter-patient (de Chazal 2004), evaluated once.
- Overall DS2 accuracy: 91.94% (dominated by class N; read the per-class table).

| class | DS2 beats | Se | +P |
|---|---:|---:|---:|
| N | 44241 | 97.3% | 94.1% |
| S | 1837 | 1.3% | 4.2% |
| V | 3220 | 81.4% | 77.8% |
| F | 388 | 0.0% | 0.0% |
| Q | 7 | 0.0% | nan% |

Confusion matrix (rows = truth, columns = prediction):

| | N | S | V | F | Q |
|---|---:|---:|---:|---:|---:|
| **N** | 43044 | 545 | 634 | 18 | 0 |
| **S** | 1787 | 24 | 23 | 3 | 0 |
| **V** | 587 | 2 | 2620 | 11 | 0 |
| **F** | 303 | 0 | 85 | 0 | 0 |
| **Q** | 1 | 0 | 6 | 0 | 0 |

Known weakness: S (supraventricular ectopic) beats look like normal beats in a single
beat window; inter-patient S detection is hard for every published method, and this
small model is no exception. That is one reason the classifier is advisory.

RR-interval features (previous RR, next RR, RR ratio) were tried as a v2 and rejected:
on 5-fold cross-validation on DS1 the best setting with them scored macro F1 0.379 vs
0.396 without, and they did not fix S. See `docs/DECISIONS.md` D13; the v2 code is not in
this repository.
