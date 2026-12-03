#ifndef STAGE4_H
#define STAGE4_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "ml_metrics.h"
#include "ml2_dataset.h"
#include "ml2_metrics.h"
#include "ml2_pipeline.h"

/*
 * Stage 4: rolling-origin comparison of six pre-registered odds-free candidates.
 * EXPLORATORY model improvement; the TEST split is never loaded or evaluated.
 *
 * Master layout (S4_WIDE = 52 inputs). Indices 0..45 are exactly the wide inputs
 * of ml2_dataset.h and are never changed or reinterpreted:
 *     0-21 V1, 22-27 DR, 28-33 GAP (|home - away|), 34-39 LOW, 40-41 H2H, 42 LG,
 *     43-45 market (left EMPTY here: Stage 4 never reads the odds)
 * Appended: 46-51 SQ = the squares of the six GAP inputs 28..33 (a hypothesis
 * about nonlinear strength-imbalance effects; no claim is made that it helps).
 * Capacity: the model code holds at most LOGREG_MAX_FEATURES = 64 inputs and the
 * ML2 pipeline rows are ML2_WIDE = 46 wide, so each candidate is PACKED into the
 * first k slots of an ordinary Ml2Data row (k <= 43) and run with an identity
 * feature set. For C0 the packed columns are exactly inputs 0..42 in order, so C0
 * is the original all-43 model.
 *
 * Candidates (fixed before any run):
 *   C0  all 43 odds-free inputs (0..42)                first training season 1992
 *   C1  V1 + GAP        (0..21, 28..33)                1992
 *   C2  V1 + SQ         (0..21, 46..51)                1992
 *   C3  V1 + GAP + SQ   (0..21, 28..33, 46..51)        1992
 *   C4a all 43 inputs, historical-window sensitivity   2000
 *   C4b all 43 inputs, historical-window sensitivity   2004
 *
 * Folds, identical for every candidate. For an evaluated season S and a first
 * training season F:   outer training = F..S-1;   inner train = F..S-3;
 * inner validation = S-2..S-1;   evaluation = S.
 * Preprocessing and lambda are fitted from seasons before S only: lambda by the
 * lowest log loss on the inner validation seasons (inner-train fit, preprocessing
 * from the inner train), then the model and its preprocessing are refitted on the
 * whole outer training set and season S is scored once.
 * Primary folds S = 2011..2015; walk-forward historical check S = 2016..2020.
 * The 2016-2020 seasons were used in Stage 2 and 3 decisions: they are NOT fresh.
 */

#define S4_WIDE 52
#define S4_SQ_FIRST 46
#define S4_SQ_COUNT 6
#define S4_GAP_FIRST 28
#define S4_CANDIDATES 6
#define S4_MAX_INPUTS 46

#define S4_PRIMARY_FIRST 2011
#define S4_PRIMARY_LAST 2015
#define S4_WALK_FIRST 2016
#define S4_WALK_LAST 2020
#define S4_FOLDS_PRIMARY 5
#define S4_FOLDS_WALK 5
#define S4_FOLDS_TOTAL 10
#define S4_LAST_ALLOWED_SEASON 2020

#define S4_QUOTA 0.265
#define S4_DEFAULT_RESAMPLES 10000
#define S4_DEFAULT_SEED 20261127u
#define S4_MIN_EFFECT 0.002             /* R2: pooled delta log loss must be <= -S4_MIN_EFFECT */
#define S4_MIN_FOLDS_BETTER 4           /* R3: of the 5 primary folds */

/* ---- candidates and folds ---- */

typedef struct
{
    const char *id;                 /* "C0" ... "C4b" */
    const char *description;
    int count;
    int input[S4_MAX_INPUTS];       /* master input indices, ascending */
    int first_season;               /* first training season */
} S4Candidate;

const S4Candidate *s4_candidate(int index);         /* 0..5, NULL otherwise */
const char *s4_input_name(int master_index);        /* 0..45 as ml2_input_name, 46..51 "sq_<gap name>", "" otherwise */

typedef struct
{
    int eval_season;
    int outer_first, outer_last;    /* outer training seasons */
    int inner_first, inner_last;    /* inner train */
    int val_first, val_last;        /* inner validation */
} S4Fold;

/* 0, or -1 if the inner train is empty (first_season > eval_season - 3). */
int s4_fold(int eval_season, int first_season, S4Fold *fold);

/* ---- rows ---- */

typedef struct
{
    size_t count, capacity;
    double *x;                      /* count * S4_WIDE, NAN = missing */
    int *y;                         /* 0 = H, 1 = D, 2 = A */
    int *season;
    int *day;
} S4Rows;

void s4_rows_free(S4Rows *rows);
int s4_rows_append(S4Rows *rows, const double wide[S4_WIDE], int y, int season, int day);

/* sq[k] = wide[28 + k]^2 (NAN stays NAN). */
void s4_squares(const double *wide, double sq[S4_SQ_COUNT]);

/*
 * Master rows from the TRAIN and VALIDATION parts of a loaded ML2 dataset. Refuses
 * a dataset with test rows in memory or any row of a season after 2020.
 */
int s4_rows_from_ml2(S4Rows *rows, const Ml2Data parts[SPLIT_COUNT], char *error, size_t error_size);

/* ---- one fold of one candidate ---- */

typedef struct
{
    bool ran;
    int eval_season;
    size_t outer_train_rows, inner_train_rows, inner_val_rows, eval_rows;
    double lambda;                  /* chosen on the inner validation seasons only */
    double inner_val_log_loss;
    int *y, *day;                   /* the evaluation rows, in order */
    double *proba;                  /* eval_rows * 3 */
} S4FoldResult;

typedef struct
{
    S4FoldResult fold[S4_FOLDS_TOTAL];      /* 0..4 primary (2011..2015), 5..9 walk-forward (2016..2020) */
} S4CandidateResult;

/* ---- statistics ---- */

typedef struct
{
    size_t rows, blocks;
    double mean;                    /* pooled mean of the per-match differences */
    double lo95, hi95;              /* two-sided 95% interval (2.5th and 97.5th percentiles) */
    double upper99;                 /* one-sided 99th percentile (Bonferroni over 5 comparisons) */
} S4Bootstrap;

/* -log(p[y]) with p clamped to [1e-15, 1], as in ml_metrics. */
double s4_match_log_loss(const double p[3], int y);

/*
 * Bootstrap over match dates. Blocks = distinct day values in ascending order, a
 * resample draws `blocks` blocks with replacement (xorshift64*, splitmix64 seed)
 * and takes the mean of the block sums over the number of rows. Percentiles are
 * nearest-rank: the sorted value at index ceil(q*B) - 1 (q in per mille, integer
 * arithmetic). 0 or -1.
 */
int s4_bootstrap(const double *diff, const int *day, size_t n, size_t resamples, unsigned seed, S4Bootstrap *out);

typedef enum { S4_NOT_ADOPTED, S4_ADOPTED } S4Verdict;

#define S4_FAIL_R1 1u
#define S4_FAIL_R2 2u
#define S4_FAIL_R3 4u
#define S4_FAIL_R4 8u

/*
 * R1 upper99 < 0;  R2 delta <= -S4_MIN_EFFECT;  R3 folds_better >= 4;
 * R4 walk-forward pooled delta <= 0 (needs walk_known; otherwise R4 fails).
 * `failed` receives the S4_FAIL_* bits (may be NULL).
 */
S4Verdict s4_decide(double delta, double upper99, int folds_better, bool walk_known, double walk_delta, unsigned *failed);

typedef enum { S4_ROLE_PRIMARY, S4_ROLE_INFO } S4Role;

typedef struct
{
    int a, b;                       /* candidate indices; the difference is A minus B */
    S4Role role;
} S4PairDef;

#define S4_PAIRS 7
const S4PairDef *s4_pair(int index);                /* 0..6: C1..C4b against C0 (primary), then C3 vs C1 and C3 vs C2 (info) */

typedef struct
{
    bool ran;
    S4Bootstrap primary;            /* pooled rolling-origin folds 2011..2015 */
    double fold_delta[S4_FOLDS_PRIMARY];
    int folds_better;
    bool walk_ran;
    S4Bootstrap walk;               /* pooled walk-forward folds 2016..2020 (historical, not fresh) */
    unsigned failed;
    S4Verdict verdict;              /* meaningful for primary pairs only */
} S4PairResult;

typedef struct
{
    const Ml2PipelineOptions *pipeline;     /* NULL: ml2_default_pipeline_options() (grid 0,1e-4,..,1) */
    size_t resamples;                       /* default S4_DEFAULT_RESAMPLES */
    unsigned seed;                          /* default S4_DEFAULT_SEED */
    bool primary_only;                      /* skip the 2016..2020 walk-forward folds */
    FILE *progress;
} S4Options;

typedef struct
{
    S4CandidateResult cand[S4_CANDIDATES];
    S4PairResult pair[S4_PAIRS];
    size_t primary_rows;
    double pooled_log_loss[S4_CANDIDATES];  /* primary folds */
    int adopted;                            /* candidate index: 0 (C0) unless a primary pair is ADOPTED */
    S4Options options;
} S4Study;

S4Options s4_default_options(void);

/* One fold of one candidate (the unit the study is built from). 0 or -1 with a message. */
int s4_run_fold(const S4Rows *rows, const S4Candidate *candidate, int eval_season, const Ml2PipelineOptions *pipeline,
                S4FoldResult *out, char *error, size_t error_size);
void s4_fold_result_free(S4FoldResult *result);

/* The whole study. Free with s4_study_free. 0 or -1. */
int s4_run(const S4Rows *rows, const S4Options *options, S4Study *study, char *error, size_t error_size);
void s4_study_free(S4Study *study);

/*
 * The Stage 3 anchor: candidate C0 run in the original Stage 3 protocol (train seasons
 * up to 2015, validation 2016..2020, lambda selected on the validation seasons up to
 * 2018) through the same packing path. Returns the validation log loss (and, if given,
 * the ml2 experiment's chosen lambda), or -1.0 on error.
 */
double s4_stage3_anchor(const S4Rows *rows, double *lambda, char *error, size_t error_size);

/* ---- output ---- */

void s4_print_design(FILE *out);
void s4_write_report(const S4Study *study, FILE *out);
void s4_write_folds_csv(const S4Study *study, FILE *out);
void s4_write_pairs_csv(const S4Study *study, FILE *out);
void s4_write_calibration_csv(const S4Study *study, FILE *out);
void s4_write_decision(const S4Study *study, FILE *out);
/* <prefix>_report.md, _folds.csv, _pairs.csv, _calibration.csv, _decision.txt */
int s4_write_reports(const S4Study *study, const char *prefix, char *error, size_t error_size);

#endif
