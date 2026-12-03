#ifndef ML2_PIPELINE_H
#define ML2_PIPELINE_H

#include "logreg.h"
#include "ml_metrics.h"
#include "ml2_dataset.h"
#include "ml2_model.h"

/*
 * One experiment for one feature set, in the order that keeps the test set clean:
 *
 *  1. the preprocessing is fitted on the TRAIN rows only;
 *  2. for every lambda of the grid: train on TRAIN, measure on the SELECTION
 *     rows (validation seasons up to selection_last_season);
 *  3. the lambda with the lowest SELECTION log loss wins (ties: the smaller lambda);
 *  4. the model of that lambda is also measured on the CONFIRMATION rows
 *     (the later validation seasons) and on all validation rows. The
 *     confirmation rows never influence a choice and must not be tuned against;
 *  5. (final == false) stop: the model is the one trained on train;
 *     (final == true)  refit the preprocessing and the model on TRAIN +
 *     VALIDATION with that lambda, then evaluate TEST exactly once.
 *
 * The test split is only touched when final is true, and then only after the
 * lambda is fixed. Use selection_last_season = ML2_SELECTION_ALL to select on
 * the whole validation split (this reproduces the version-1 protocol exactly).
 *
 * A feature set with market inputs only uses rows with odds (train, validation
 * and test); the number of rows left out is reported.
 */
#define ML2_MAX_GRID 16
#define ML2_SELECTION_ALL 9999

typedef struct
{
    double lambda;
    double train_log_loss;          /* data loss on the training rows */
    double selection_log_loss;
    double selection_accuracy;
    double selection_macro_f1;
    int iterations;
    bool converged;
} Ml2GridEntry;

typedef struct
{
    const double *lambdas;          /* ascending */
    size_t lambda_count;
    LogregOptions training;         /* its lambda is ignored */
    int selection_last_season;      /* validation seasons <= this select; later ones confirm */
} Ml2PipelineOptions;

typedef struct
{
    bool final;
    Ml2GridEntry grid[ML2_MAX_GRID];
    size_t grid_count;
    size_t chosen;
    Ml2Model model;                 /* the model to use / save */
    LogregFit fit;

    size_t train_rows, validation_rows, selection_rows, confirmation_rows;
    size_t train_rows_without_odds, validation_rows_without_odds;   /* left out (market sets only) */

    MlMetrics fit_set;              /* chosen model (trained on train) on the training rows */
    MlMetrics selection;            /* the model trained on TRAIN, on the selection rows */
    MlMetrics confirmation;         /* ... on the confirmation rows (only if confirmation_rows > 0) */
    MlMetrics validation;           /* ... on all validation rows */

    /* all validation rows the feature set uses, for paired comparisons (same order for the same rows) */
    size_t *validation_index;       /* row number in parts[SPLIT_VALIDATION] */
    int *validation_y, *validation_season, *validation_day, *validation_predicted;
    double *validation_proba;       /* validation_rows * 3 */

    bool test_evaluated;
    size_t test_rows;
    MlMetrics test;
    int *test_y, *test_predicted;
    double *test_proba;
} Ml2Experiment;

Ml2PipelineOptions ml2_default_pipeline_options(void);      /* grid as in version 1, selection up to 2018 */

int ml2_run_experiment(
    const Ml2Data parts[SPLIT_COUNT],
    const Ml2FeatureSet *set,
    bool final,
    const Ml2PipelineOptions *options,
    Ml2Experiment *result,
    char *error,
    size_t error_size
);

void ml2_experiment_free(Ml2Experiment *result);

#endif