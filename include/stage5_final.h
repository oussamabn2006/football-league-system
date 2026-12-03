#ifndef STAGE5_FINAL_H
#define STAGE5_FINAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "ml2_dataset.h"
#include "ml2_metrics.h"
#include "ml2_model.h"
#include "ml_metrics.h"
#include "stage4.h"
#include "stage5.h"

/*
 * The one-shot final evaluation of the frozen model C0 (protocol "proposal A + bootstrap intervals").
 *
 * This module is SEPARATE from stage5.c: stage5.c / stage5.h and S5_FINAL_ENABLED stay untouched.
 * The tool that uses this module carries its own gate (approval file with S5_APPROVAL_TOKEN, one-shot lock
 * file created BEFORE any test row is loaded).
 *
 * The single frozen model (trained on seasons <= 2020, never refitted) scores every usable match of the
 * seasons 2021..2025. Nothing is tuned on these rows. Baselines use only information up to 2020.
 */

#define S5F_SEASONS (S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON + 1)
#define S5F_DEFAULT_RESAMPLES 10000
#define S5F_BOOTSTRAP_SEED 20260101u
#define S5F_DRAW_QUOTA 0.265            /* secondary rule only (fixed, from the draw investigation) */

typedef struct
{
    int season;
    size_t total;                       /* all matches of the season in the file (scan) */
    size_t scored;                      /* usable matches scored */
    double log_loss, accuracy;          /* model */
    double baseline_log_loss;           /* class-frequency constant predictor */
    double home_accuracy;               /* always predict a home win */
} S5FSeason;

typedef struct
{
    size_t n;                           /* matches scored (seasons 2021..2025, both teams >= 5 earlier matches) */
    size_t total, excluded;             /* matches in the seasons / excluded for too little history */
    S5FSeason season[S5F_SEASONS];

    double prior[3];                    /* class frequencies of the usable rows of seasons <= 2020 */
    size_t prior_rows;
    MlMetrics model;                    /* log loss, Brier, accuracy, per-class P/R/F1, macro-F1, confusion */
    MlMetrics prior_model;              /* baseline: constant class-frequency probabilities */
    MlMetrics home_model;               /* baseline: always home (no probabilities) */
    double draw_auc;
    double cal_gap[3];                  /* mean absolute calibration gap per class */
    Ml2CalGroup cal[3][ML2_CAL_GROUPS];
    double quota_accuracy, quota_macro_f1;   /* secondary: fixed draw quota */
    size_t quota_predicted_draws;

    size_t resamples;
    unsigned seed;
    S4Bootstrap ci_log_loss;            /* mean per-match log loss (values, not differences) */
    S4Bootstrap ci_accuracy;            /* mean correctness */
    S4Bootstrap ci_ll_vs_prior;         /* model minus class-frequency baseline, log loss (negative: model better) */
    S4Bootstrap ci_acc_vs_home;         /* model minus always-home, accuracy (positive: model better) */

    unsigned long long model_fingerprint;
    int *y, *day, *season_of;           /* the scored rows, for the prediction file */
    double *proba;                      /* n * 3 */
} S5FResult;

/*
 * Scores the usable rows of `test` with seasons 2021..2025 using `model` (no fitting of anything).
 * `earlier` = the train and validation parts (seasons <= 2020), used only for the baseline frequencies.
 * `scan` (may be NULL) supplies total/excluded counts; if given, the scored count must equal its eligible count.
 * 0 or -1 with a message.
 */
int s5f_evaluate(const Ml2Model *model, const Ml2Data *train, const Ml2Data *validation, const Ml2Data *test,
                 const S5TestScan *scan, size_t resamples, unsigned seed, S5FResult *out, char *error, size_t error_size);
void s5f_result_free(S5FResult *result);

/* Frozen-model identity: C0, 43 inputs, label, trained 1992..2020 on train+validation. 0 or -1. */
int s5f_check_model(const Ml2Model *model, char *error, size_t error_size);

void s5f_print_protocol(FILE *out);
void s5f_write_report(FILE *out, const S5FResult *result);
int s5f_write_outputs(const char *prefix, const S5FResult *result, char *error, size_t error_size);   /* _results.md, _per_season.csv, _predictions.csv */

#endif
