# Model report (logistic regression, features version 1)

- Features: `data/features_v1.csv` (13166 rows, 12643 usable, 523 excluded for too little history)
- Rows: train 8987, validation 1828, test 1828 (usable rows, chronological split by season)
- Mode: TUNING (the test set was NOT used)

## Choosing lambda (train on train, measure on validation)

| lambda | train log loss | validation log loss | validation accuracy | validation macro-F1 | iterations | converged |
|---|---|---|---|---|---|---|
| 0 **(chosen)** | 1.0095 | 0.9779 | 53.6% | 0.391 | 1582 | yes |
| 0.0001 | 1.0095 | 0.9779 | 53.6% | 0.391 | 1571 | yes |
| 0.001 | 1.0095 | 0.9779 | 53.4% | 0.390 | 1471 | yes |
| 0.01 | 1.0096 | 0.9785 | 53.5% | 0.391 | 900 | yes |
| 0.1 | 1.0111 | 0.9818 | 53.5% | 0.388 | 200 | yes |
| 1 | 1.0224 | 1.0018 | 52.2% | 0.359 | 104 | yes |

The lambda with the lowest validation log loss is chosen (log loss rewards honest probabilities).

## Validation set (model trained on the training set only)

| predictor | accuracy | macro-F1 | log loss | Brier |
|---|---|---|---|---|
| **logistic regression** | 53.6% | 0.391 | 0.9779 | 0.5806 |
| always home win | 45.1% | 0.207 | - | - |
| class frequencies (prior) | 45.1% | 0.207 | 1.0674 | 0.6451 |
| form heuristic (last-5 points) | 47.9% | 0.400 | - | - |

**Logistic regression on validation** (1828 matches): accuracy 53.6% (±2.3), macro-F1 0.391, log loss 0.9779, Brier 0.5806

| class | precision | recall | F1 |
|---|---|---|---|
| home win | 0.544 | 0.822 | 0.655 |
| draw | 0.143 | 0.002 | 0.005 |
| away win | 0.522 | 0.507 | 0.514 |

Confusion matrix (rows: true result, columns: predicted):

| true \ predicted | H | D | A |
|---|---|---|---|
| H | 678 | 2 | 145 |
| D | 280 | 1 | 130 |
| A | 288 | 4 | 300 |

Accuracy per validation season:

| season | matches | accuracy |
|---|---|---|
| 2016-17 | 366 | 54.6% |
| 2017-18 | 366 | 52.2% |
| 2018-19 | 365 | 57.8% |
| 2019-20 | 365 | 54.2% |
| 2020-21 | 366 | 48.9% |

Calibration on validation:

| predicted home-win probability | matches | mean predicted | observed home wins |
|---|---|---|---|
| 0.0-0.1 | 15 | 0.083 | 0.133 |
| 0.1-0.2 | 126 | 0.160 | 0.127 |
| 0.2-0.3 | 262 | 0.253 | 0.252 |
| 0.3-0.4 | 354 | 0.352 | 0.364 |
| 0.4-0.5 | 399 | 0.448 | 0.459 |
| 0.5-0.6 | 315 | 0.548 | 0.511 |
| 0.6-0.7 | 215 | 0.646 | 0.712 |
| 0.7-0.8 | 114 | 0.742 | 0.798 |
| 0.8-0.9 | 28 | 0.833 | 0.857 |

Class frequencies of the training set: H 46.1%, D 26.5%, A 27.4%.

## Test set

Not evaluated. Run with `--final` once the model design is frozen.
