# Stage 2 — Odds-free ML experiment

- Features: data/features_v2.csv
- Feature set: all 43 odds-free inputs
- Test loading: disabled
- Final evaluation: disabled
- Selection cutoff: 2018
- Confirmation: later validation seasons

Loading dataset...
Rows read: 13166
Usable rows loaded: 10815
Excluded for insufficient history: 451
Test rows skipped unread: 1900
Train rows filtered: 0

Train rows: 8987
Validation rows: 1828
Test rows in memory: 0

Starting experiment (final=false)...

## Experiment configuration
Features used: 43
Training rows used: 8987
Selection rows: 1097
Confirmation rows: 731
Validation rows: 1828

## Lambda grid

| Lambda | Selection log loss | Accuracy | Macro-F1 | Iterations | Converged |
|---:|---:|---:|---:|---:|---|
| 0 | 0.953607 | 0.5561 | 0.4196 | 1931 | yes |
| 0.0001 | 0.953606 | 0.5542 | 0.4163 | 1910 | yes |
| 0.001 | 0.953596 | 0.5542 | 0.4163 | 1750 | yes |
| 0.01 | 0.953672 | 0.5524 | 0.4101 | 971 | yes |
| 0.1 | 0.956115 | 0.5515 | 0.4012 | 202 | yes |
| 1 | 0.973988 | 0.5515 | 0.3861 | 107 | yes |

Selected lambda: 0.001

### Training (n=8987)
Accuracy: 0.5055 (95% margin: 0.0103)
Macro-F1: 0.3678
Log loss: 1.005118 | Brier: 0.601018

| Class | Precision | Recall | F1 |
|---|---:|---:|---:|
| Home | 0.5218 | 0.8533 | 0.6476 |
| Draw | 0.3883 | 0.0168 | 0.0322 |
| Away | 0.4587 | 0.3932 | 0.4235 |

Confusion matrix (rows=true, columns=predicted):
| | Home | Draw | Away |
|---|---:|---:|---:|
| Home | 3536 | 40 | 568 |
| Draw | 1771 | 40 | 573 |
| Away | 1469 | 23 | 967 |

### Selection (n=1097)
Accuracy: 0.5542 (95% margin: 0.0294)
Macro-F1: 0.4163
Log loss: 0.953596 | Brier: 0.564748

| Class | Precision | Recall | F1 |
|---|---:|---:|---:|
| Home | 0.5711 | 0.8314 | 0.6771 |
| Draw | 0.4211 | 0.0329 | 0.0611 |
| Away | 0.5220 | 0.5000 | 0.5108 |

Confusion matrix (rows=true, columns=predicted):
| | Home | Draw | Away |
|---|---:|---:|---:|
| Home | 434 | 5 | 83 |
| Draw | 166 | 8 | 69 |
| Away | 160 | 6 | 166 |

### Confirmation (n=731)
Accuracy: 0.5048 (95% margin: 0.0362)
Macro-F1: 0.3844
Log loss: 1.002895 | Brier: 0.597099

| Class | Precision | Recall | F1 |
|---|---:|---:|---:|
| Home | 0.5053 | 0.7855 | 0.6150 |
| Draw | 0.2308 | 0.0179 | 0.0331 |
| Away | 0.5182 | 0.4923 | 0.5049 |

Confusion matrix (rows=true, columns=predicted):
| | Home | Draw | Away |
|---|---:|---:|---:|
| Home | 238 | 7 | 58 |
| Draw | 104 | 3 | 61 |
| Away | 129 | 3 | 128 |

### Full validation (n=1828)
Accuracy: 0.5345 (95% margin: 0.0229)
Macro-F1: 0.4039
Log loss: 0.973310 | Brier: 0.577685

| Class | Precision | Recall | F1 |
|---|---:|---:|---:|
| Home | 0.5459 | 0.8145 | 0.6537 |
| Draw | 0.3438 | 0.0268 | 0.0497 |
| Away | 0.5204 | 0.4966 | 0.5082 |

Confusion matrix (rows=true, columns=predicted):
| | Home | Draw | Away |
|---|---:|---:|---:|
| Home | 672 | 12 | 141 |
| Draw | 270 | 11 | 130 |
| Away | 289 | 9 | 294 |

## Draw diagnostics — full validation
Draw AUC: 0.573069
Draw calibration mean absolute gap: 0.043556

| Group | Rows | Mean predicted draw | Observed draw rate |
|---:|---:|---:|---:|
| 1 | 182 | 0.1476 | 0.1264 |
| 2 | 183 | 0.2033 | 0.1475 |
| 3 | 183 | 0.2324 | 0.2077 |
| 4 | 183 | 0.2524 | 0.2623 |
| 5 | 183 | 0.2658 | 0.1585 |
| 6 | 182 | 0.2779 | 0.2967 |
| 7 | 183 | 0.2889 | 0.2404 |
| 8 | 183 | 0.3007 | 0.2787 |
| 9 | 183 | 0.3145 | 0.2350 |
| 10 | 183 | 0.3426 | 0.2951 |

Model saved: data/model_v2_odds_free.txt

## Artifact verification
Model reload: successful
Validation predictions checked: 1828
Maximum probability difference: 0

## Test-set protection
Test rows loaded: 0
Test evaluation performed: NO
Final refit performed: NO

STATUS: SUCCESS
Report saved: data/model_v2_odds_free_report.md
