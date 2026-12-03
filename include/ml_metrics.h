#ifndef ML_METRICS_H
#define ML_METRICS_H

#include <stddef.h>
#include "ml_dataset.h"

/*
 * Evaluation of predictions. Classes: 0 = H, 1 = D, 2 = A.
 * Rows of the confusion matrix are the TRUE class, columns the PREDICTED one.
 */

typedef struct
{
    size_t n;
    size_t confusion[ML_CLASSES][ML_CLASSES];
    size_t correct;
    double accuracy;
    double accuracy_margin;                 /* half-width of the 95% interval (normal approximation) */
    double precision[ML_CLASSES];           /* 0 when the class is never predicted */
    double recall[ML_CLASSES];              /* 0 when the class never occurs */
    double f1[ML_CLASSES];
    double macro_f1;                        /* mean of the three F1 values */
    bool has_probabilities;
    double log_loss;                        /* mean -log p(true class), probabilities clamped to [1e-15, 1] */
    double brier;                           /* mean sum_k (p_k - 1[true = k])^2 */
} MlMetrics;

/*
 * proba may be NULL (predictions without probabilities: log loss and Brier
 * are then not available). Returns -1 for n == 0 or a class outside 0..2.
 */
int ml_metrics_compute(MlMetrics *m, const int *y, const int *predicted, const double *proba, size_t n);

typedef struct { int season; size_t n; size_t correct; } MlSeasonAccuracy;

/* Accuracy per season (in order of first appearance). Returns the number of seasons written (at most max_out). */
size_t ml_accuracy_by_season(const int *season, const int *y, const int *predicted, size_t n, MlSeasonAccuracy *out, size_t max_out);

#define ML_CALIBRATION_BINS 10

typedef struct { size_t n; double mean_predicted; double observed; } MlCalibrationBin;

/* Predicted probability of a home win (equal-width bins 0..1) against the observed home-win frequency. */
void ml_calibration_home(const double *proba, const int *y, size_t n, MlCalibrationBin bins[ML_CALIBRATION_BINS]);

#endif