#ifndef ML_BASELINE_H
#define ML_BASELINE_H

#include "ml_dataset.h"

/* Simple reference predictors the model has to beat. */

/* Class frequencies of the given sets (they sum to 1). Returns -1 for no rows. */
int ml_baseline_prior(const MlData *const parts[], size_t part_count, double prior[ML_CLASSES]);

/* Most frequent class of a prior (the lowest index wins a tie). */
int ml_baseline_prior_class(const double prior[ML_CLASSES]);

/*
 * Form heuristic from the RAW (not standardised) row: home win if the home
 * team took more points in its last 5 matches than the away team, away win if
 * fewer, draw if equal.
 */
int ml_baseline_form_class(const double raw[ML_INPUTS]);

#endif