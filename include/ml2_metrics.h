#ifndef ML2_METRICS_H
#define ML2_METRICS_H

#include <stdbool.h>
#include <stddef.h>

/*
 * Extra metrics for the draw investigation (version 2). Classes: 0 = H, 1 = D, 2 = A.
 * The ordinary metrics (accuracy, macro-F1, precision/recall, log loss, Brier,
 * confusion matrix) come from ml_metrics.h.
 */

/* Area under the ROC curve of `score` for the rows with positive != 0; ties count 1/2. NAN if one class is empty. */
double ml2_auc(const double *score, const unsigned char *positive, size_t n);

/* AUC of P(draw) (proba[i*3+1]) for "this match was a draw". */
double ml2_draw_auc(const double *proba, const int *y, size_t n);

/*
 * Fixed-quota draw rule: the ceil(quota * n) matches with the highest P(D) are
 * predicted as draws (a tie goes to the lower row number); every other match
 * gets the larger of P(H) and P(A) (home wins a tie). quota in [0, 1].
 */
size_t ml2_quota_count(size_t n, double quota);
void ml2_quota_predictions(const double *proba, size_t n, double quota, int *predicted);

/* Calibration of one class, one-vs-rest, in ten groups of equal size sorted by the predicted probability. */
#define ML2_CAL_GROUPS 10
typedef struct { size_t n; double mean_predicted; double observed; } Ml2CalGroup;

/* Returns the mean absolute gap (observed - predicted), weighted by group size; NAN for n == 0. */
double ml2_calibration(const double *proba, const int *y, size_t n, int cls, Ml2CalGroup groups[ML2_CAL_GROUPS]);

/*
 * Paired bootstrap over DATES (not matches): all matches of one date are drawn
 * together, because matches played on the same day are not independent.
 *
 * Both models must have predicted exactly the same rows (same order).
 * Differences are A minus B:
 *   delta_log_loss = log loss of A - log loss of B     (negative: A is better)
 *   delta_auc      = draw AUC of A - draw AUC of B     (positive: A is better)
 * Intervals are the 2.5% and 97.5% percentiles of the resamples. The resampling
 * is deterministic for a given seed.
 */
typedef struct
{
    size_t rows, blocks, resamples, valid_auc_resamples;
    double delta_log_loss, ll_lo, ll_hi;
    double delta_auc, auc_lo, auc_hi;
} Ml2PairedResult;

int ml2_bootstrap_paired(const double *proba_a, const double *proba_b, const int *y, const int *day, size_t n,
                         size_t resamples, unsigned seed, Ml2PairedResult *out);

/*
 * The pre-declared rule for keeping a feature group (A = with the group, B = control):
 * KEEP if the 95% interval of delta_log_loss lies entirely below 0, or if the interval
 * of delta_auc lies entirely above 0 and delta_log_loss is not positive. Otherwise REJECT.
 * The result of this rule is exploratory.
 */
typedef enum { ML2_REJECT = 0, ML2_KEEP = 1 } Ml2Decision;
Ml2Decision ml2_keep_decision(const Ml2PairedResult *r);

#endif