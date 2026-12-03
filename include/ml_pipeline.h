#ifndef ML_PIPELINE_H
#define ML_PIPELINE_H

#include "logreg.h"
#include "ml_dataset.h"
#include "ml_metrics.h"
#include "ml_model.h"

/*
 * The whole experiment, in the order that keeps the test set clean:
 *
 *  1. fit the preprocessing (imputation + standardisation) on TRAIN only;
 *  2. for every lambda of the grid: train on TRAIN, measure on VALIDATION;
 *  3. choose the lambda with the lowest validation log loss;
 *  4. (final == false) stop here: the model is the one trained on train;
 *     (final == true)  refit the preprocessing and the model on TRAIN +
 *     VALIDATION with that lambda, then evaluate on TEST exactly once.
 *
 * The test rows are not read at all unless `final` is true, and even then
 * only after the lambda is fixed and the model is trained.
 */

#define ML_MAX_GRID 16

typedef struct
{
    double lambda;
    double train_log_loss;      /* data loss on the rows the model was trained on */
    double validation_log_loss;
    double validation_accuracy;
    double validation_macro_f1;
    int iterations;
    bool converged;
} MlGridEntry;

typedef struct
{
    const double *lambdas;      /* the grid, ascending */
    size_t lambda_count;
    LogregOptions training;     /* learning rate, iterations, tolerance (its lambda is ignored) */
} MlPipelineOptions;

typedef struct
{
    bool final;
    MlGridEntry grid[ML_MAX_GRID];
    size_t grid_count;
    size_t chosen;                  /* index in grid */

    MlModel model;                  /* the model to use / save */
    LogregFit fit;                  /* training of that model */
    MlMetrics fit_set;              /* that model on the rows it was trained on */

    MlMetrics validation;           /* the model trained on TRAIN, on validation (always) */
    int *validation_predicted;      /* allocated; validation.n values */
    double *validation_proba;       /* allocated; validation.n * 3 values */

    bool test_evaluated;
    MlMetrics test;                 /* only if test_evaluated */
    int *test_predicted;
    double *test_proba;

    /* Baselines: [0] on validation, [1] on test (only if test_evaluated). */
    double prior[2][ML_CLASSES];    /* class frequencies of train (validation) / train+validation (test) */
    MlMetrics baseline_home[2];
    MlMetrics baseline_prior[2];
    MlMetrics baseline_form[2];
} MlExperiment;

MlPipelineOptions ml_default_pipeline_options(void);

/* parts: train, validation, test (the test part may be empty when final is false). 0 or -1 with a message. */
int ml_run_experiment(
    const MlData parts[SPLIT_COUNT],
    bool final,
    const MlPipelineOptions *options,
    MlExperiment *result,
    char *error,
    size_t error_size
);

void ml_experiment_free(MlExperiment *result);

#endif