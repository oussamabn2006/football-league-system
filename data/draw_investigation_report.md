# Draw-prediction investigation (validation only)

- Model: `data/model_v1.txt` (trained on: train, lambda 0, seasons 1992-2015), unchanged.
- Data: 1828 validation rows. Test-season rows were removed before loading; no test label was read.
- No retraining, no class weights, no `--final`. All probabilities are the original ones.

## 1. Predicted draw probability P(D)

| group | n | mean | min | p5 | p25 | median | p75 | p90 | p95 | max |
|---|---|---|---|---|---|---|---|---|---|---|
| actual draws | 411 | 0.273 | 0.110 | 0.205 | 0.259 | 0.278 | 0.294 | 0.311 | 0.325 | 0.359 |
| other results | 1417 | 0.264 | 0.098 | 0.180 | 0.243 | 0.274 | 0.291 | 0.308 | 0.320 | 0.417 |

Ranking power of P(D): AUC (draw vs not draw) = 0.549 (0.5 = no signal).

## 2. Rank of Draw among the three probabilities, for actual draws

| rank of Draw | draws | share |
|---|---|---|
| highest (argmax = D) | 1 | 0.2% |
| second | 294 | 71.5% |
| lowest | 116 | 28.2% |

## 3. Predictions per class (original argmax)

H = 1246, D = 7, A = 575 (expected from the earlier report: 1246 / 7 / 575).

Actual: H = 825, D = 411, A = 592.

## 4. Decision rules on validation (probabilities unchanged)

Rules: **threshold** = predict D when P(D) >= t, otherwise the larger of P(H), P(A). **margin** = predict D when |P(H) - P(A)| < m. **scale** = argmax after multiplying P(D) by w.

| rule | predicted H / D / A | accuracy | macro-F1 | H prec / rec | D prec / rec | A prec / rec |
|---|---|---|---|---|---|---|
| argmax (original) | 1246 / 7 / 575 | 53.6% | 0.391 | 0.54 / 0.82 | 0.14 / 0.00 | 0.52 / 0.51 |

### 4a. Threshold on P(D)

| t | predicted H / D / A | accuracy | macro-F1 | H prec / rec | D prec / rec | A prec / rec |
|---|---|---|---|---|---|---|
| 0.200 | 143 / 1679 / 6 | 28.2% | 0.212 | 0.81 / 0.14 | 0.23 / 0.96 | 1.00 / 0.01 |
| 0.210 | 180 / 1633 / 15 | 29.7% | 0.235 | 0.81 / 0.18 | 0.24 / 0.94 | 0.73 / 0.02 |
| 0.220 | 220 / 1583 / 25 | 31.5% | 0.262 | 0.80 / 0.21 | 0.24 / 0.92 | 0.84 / 0.04 |
| 0.230 | 281 / 1513 / 34 | 33.6% | 0.289 | 0.77 / 0.26 | 0.24 / 0.90 | 0.85 / 0.05 |
| 0.240 | 344 / 1437 / 47 | 35.7% | 0.317 | 0.75 / 0.31 | 0.25 / 0.86 | 0.85 / 0.07 |
| 0.250 | 429 / 1336 / 63 | 38.2% | 0.345 | 0.72 / 0.38 | 0.25 / 0.82 | 0.81 / 0.09 |
| 0.260 | 522 / 1211 / 95 | 39.4% | 0.362 | 0.69 / 0.43 | 0.25 / 0.73 | 0.67 / 0.11 |
| 0.270 | 644 / 1028 / 156 | 41.9% | 0.393 | 0.65 / 0.50 | 0.24 / 0.61 | 0.63 / 0.17 |
| 0.280 | 793 / 792 / 243 | 44.8% | 0.422 | 0.61 / 0.58 | 0.24 / 0.46 | 0.61 / 0.25 |
| 0.290 | 967 / 513 / 348 | 48.2% | 0.437 | 0.58 / 0.68 | 0.25 / 0.31 | 0.55 / 0.32 |
| 0.300 | 1087 / 303 / 438 | 49.6% | 0.427 | 0.56 / 0.74 | 0.25 / 0.18 | 0.51 / 0.38 |
| 0.310 | 1159 / 180 / 489 | 51.6% | 0.427 | 0.55 / 0.77 | 0.26 / 0.11 | 0.53 / 0.44 |
| 0.320 | 1202 / 96 / 530 | 52.6% | 0.414 | 0.55 / 0.80 | 0.25 / 0.06 | 0.52 / 0.47 |
| 0.330 | 1219 / 57 / 552 | 52.8% | 0.405 | 0.55 / 0.81 | 0.26 / 0.04 | 0.52 / 0.48 |
| 0.340 | 1230 / 34 / 564 | 53.0% | 0.396 | 0.54 / 0.81 | 0.21 / 0.02 | 0.52 / 0.49 |

### 4b. Margin |P(H) - P(A)|

| m | predicted H / D / A | accuracy | macro-F1 | H prec / rec | D prec / rec | A prec / rec |
|---|---|---|---|---|---|---|
| 0.020 | 1218 / 71 / 539 | 53.2% | 0.413 | 0.55 / 0.81 | 0.27 / 0.05 | 0.53 / 0.49 |
| 0.040 | 1180 / 141 / 507 | 53.1% | 0.434 | 0.55 / 0.79 | 0.28 / 0.10 | 0.55 / 0.47 |
| 0.060 | 1141 / 208 / 479 | 52.5% | 0.445 | 0.56 / 0.77 | 0.29 / 0.15 | 0.55 / 0.45 |
| 0.080 | 1106 / 280 / 442 | 51.9% | 0.449 | 0.57 / 0.76 | 0.28 / 0.19 | 0.56 / 0.42 |
| 0.100 | 1058 / 355 / 415 | 51.8% | 0.460 | 0.58 / 0.74 | 0.28 / 0.24 | 0.57 / 0.40 |
| 0.120 | 1018 / 431 / 379 | 50.9% | 0.457 | 0.58 / 0.72 | 0.26 / 0.28 | 0.58 / 0.37 |
| 0.140 | 965 / 503 / 360 | 50.1% | 0.458 | 0.59 / 0.69 | 0.26 / 0.32 | 0.59 / 0.36 |
| 0.160 | 918 / 584 / 326 | 49.0% | 0.453 | 0.60 / 0.67 | 0.26 / 0.37 | 0.59 / 0.32 |
| 0.180 | 879 / 655 / 294 | 48.1% | 0.448 | 0.61 / 0.65 | 0.26 / 0.41 | 0.60 / 0.30 |
| 0.200 | 831 / 728 / 269 | 47.4% | 0.444 | 0.62 / 0.62 | 0.26 / 0.46 | 0.61 / 0.28 |
| 0.220 | 789 / 798 / 241 | 46.2% | 0.435 | 0.62 / 0.60 | 0.26 / 0.50 | 0.62 / 0.25 |
| 0.240 | 751 / 857 / 220 | 45.4% | 0.429 | 0.63 / 0.57 | 0.25 / 0.53 | 0.64 / 0.24 |
| 0.260 | 715 / 917 / 196 | 44.1% | 0.417 | 0.63 / 0.55 | 0.25 / 0.55 | 0.64 / 0.21 |
| 0.280 | 666 / 985 / 177 | 42.9% | 0.406 | 0.65 / 0.52 | 0.24 / 0.58 | 0.64 / 0.19 |
| 0.300 | 627 / 1041 / 160 | 42.5% | 0.402 | 0.66 / 0.50 | 0.25 / 0.62 | 0.66 / 0.18 |
| 0.320 | 575 / 1115 / 138 | 41.7% | 0.394 | 0.68 / 0.47 | 0.25 / 0.68 | 0.69 / 0.16 |

### 4c. Draw probability multiplier

| w | predicted H / D / A | accuracy | macro-F1 | H prec / rec | D prec / rec | A prec / rec |
|---|---|---|---|---|---|---|
| 1.000 | 1246 / 7 / 575 | 53.6% | 0.391 | 0.54 / 0.82 | 0.14 / 0.00 | 0.52 / 0.51 |
| 1.100 | 1230 / 35 / 563 | 53.5% | 0.403 | 0.55 / 0.82 | 0.29 / 0.02 | 0.52 / 0.50 |
| 1.200 | 1199 / 106 / 523 | 52.6% | 0.417 | 0.55 / 0.80 | 0.25 / 0.07 | 0.53 / 0.46 |
| 1.300 | 1136 / 236 / 456 | 51.4% | 0.433 | 0.56 / 0.77 | 0.25 / 0.15 | 0.54 / 0.41 |
| 1.400 | 1027 / 415 / 386 | 50.5% | 0.452 | 0.58 / 0.72 | 0.26 / 0.27 | 0.57 / 0.37 |
| 1.500 | 936 / 563 / 329 | 48.6% | 0.446 | 0.59 / 0.67 | 0.25 / 0.34 | 0.58 / 0.32 |
| 1.600 | 842 / 720 / 266 | 46.8% | 0.438 | 0.61 / 0.62 | 0.25 / 0.43 | 0.62 / 0.28 |
| 1.700 | 745 / 868 / 215 | 44.5% | 0.420 | 0.62 / 0.56 | 0.25 / 0.52 | 0.62 / 0.23 |
| 1.800 | 673 / 986 / 169 | 43.3% | 0.408 | 0.64 / 0.53 | 0.25 / 0.60 | 0.66 / 0.19 |
| 1.900 | 620 / 1066 / 142 | 41.8% | 0.393 | 0.66 / 0.49 | 0.25 / 0.64 | 0.68 / 0.16 |
| 2.000 | 557 / 1160 / 111 | 40.7% | 0.378 | 0.68 / 0.46 | 0.25 / 0.70 | 0.69 / 0.13 |

### 4d. Honest check inside validation

Parameter chosen by macro-F1 on seasons 2016-2018 only, then measured on seasons 2019-2020 (not used for the choice). A gain that disappears here is selection noise.

| rule (chosen on 2016-18) -> evaluated on 2019-20 | predicted H / D / A | accuracy | macro-F1 | H prec / rec | D prec / rec | A prec / rec |
|---|---|---|---|---|---|---|
| argmax -> 2019-20 | 474 / 3 / 254 | 51.6% | 0.381 | 0.52 / 0.81 | 0.00 / 0.00 | 0.52 / 0.51 |
| threshold 0.29 -> 2019-20 | 365 / 228 / 138 | 45.7% | 0.425 | 0.55 / 0.66 | 0.25 / 0.33 | 0.57 / 0.30 |
| margin 0.16 -> 2019-20 | 342 / 255 / 134 | 45.4% | 0.427 | 0.56 / 0.64 | 0.25 / 0.38 | 0.57 / 0.29 |
| scale 1.40 -> 2019-20 | 383 / 187 / 161 | 47.1% | 0.433 | 0.54 / 0.68 | 0.25 / 0.28 | 0.57 / 0.35 |

## 5. Why the form heuristic has a higher macro-F1

| predictor | predicted H / D / A | accuracy | macro-F1 | H prec / rec | D prec / rec | A prec / rec |
|---|---|---|---|---|---|---|
| logistic regression (argmax) | 1246 / 7 / 575 | 53.6% | 0.391 | 0.54 / 0.82 | 0.14 / 0.00 | 0.52 / 0.51 |
| form heuristic | 828 / 141 / 859 | 47.9% | 0.400 | 0.56 / 0.56 | 0.22 / 0.08 | 0.44 / 0.64 |

Form heuristic confusion matrix (rows true H/D/A, columns predicted H/D/A):

- H: 466 / 74 / 285
- D: 185 / 31 / 195
- A: 177 / 36 / 379

F1 per class: model H 0.655 D 0.005 A 0.514; form H 0.564 D 0.112 A 0.522.

## 6. The accuracy uncertainty

`accuracy_margin = 1.96 * sqrt(acc * (1 - acc) / n)` (src/ml_metrics.c line 37): the normal-approximation 95% interval for a proportion. Here acc = 0.5356, n = 1828: 1.96 * sqrt(0.5356 * 0.4644 / 1828) = 0.0229, i.e. +/-2.3 points.
Wilson interval for comparison: 51.3% to 55.8%.
It treats the 1828 matches as independent draws and ignores that the model was tuned on this same set. It describes sampling noise of this one set, not the difference between two predictors, and not future seasons.

## 7. Calibration for all three classes (one-vs-rest)

**Home win** (ten groups of equal size, sorted by predicted probability)

| group | n | mean predicted | observed | gap (obs - pred) |
|---|---|---|---|---|
| 1 | 182 | 0.165 | 0.165 | +0.000 |
| 2 | 183 | 0.254 | 0.246 | -0.009 |
| 3 | 183 | 0.316 | 0.328 | +0.012 |
| 4 | 183 | 0.370 | 0.372 | +0.002 |
| 5 | 183 | 0.415 | 0.404 | -0.010 |
| 6 | 182 | 0.460 | 0.478 | +0.018 |
| 7 | 183 | 0.509 | 0.448 | -0.061 |
| 8 | 183 | 0.566 | 0.574 | +0.008 |
| 9 | 183 | 0.635 | 0.683 | +0.048 |
| 10 | 183 | 0.744 | 0.814 | +0.071 |

Weighted mean absolute gap: 0.0238

**Draw** (ten groups of equal size, sorted by predicted probability)

| group | n | mean predicted | observed | gap (obs - pred) |
|---|---|---|---|---|
| 1 | 182 | 0.176 | 0.132 | -0.044 |
| 2 | 183 | 0.223 | 0.142 | -0.081 |
| 3 | 183 | 0.247 | 0.230 | -0.017 |
| 4 | 183 | 0.261 | 0.295 | +0.034 |
| 5 | 183 | 0.271 | 0.268 | -0.003 |
| 6 | 182 | 0.279 | 0.220 | -0.059 |
| 7 | 183 | 0.285 | 0.219 | -0.067 |
| 8 | 183 | 0.292 | 0.262 | -0.030 |
| 9 | 183 | 0.302 | 0.219 | -0.083 |
| 10 | 183 | 0.326 | 0.262 | -0.064 |

Weighted mean absolute gap: 0.0483

**Away win** (ten groups of equal size, sorted by predicted probability)

| group | n | mean predicted | observed | gap (obs - pred) |
|---|---|---|---|---|
| 1 | 182 | 0.077 | 0.071 | -0.006 |
| 2 | 183 | 0.134 | 0.137 | +0.003 |
| 3 | 183 | 0.176 | 0.191 | +0.016 |
| 4 | 183 | 0.217 | 0.246 | +0.029 |
| 5 | 183 | 0.254 | 0.290 | +0.036 |
| 6 | 182 | 0.291 | 0.357 | +0.066 |
| 7 | 183 | 0.334 | 0.350 | +0.015 |
| 8 | 183 | 0.388 | 0.437 | +0.049 |
| 9 | 183 | 0.453 | 0.519 | +0.066 |
| 10 | 183 | 0.575 | 0.639 | +0.064 |

Weighted mean absolute gap: 0.0348

