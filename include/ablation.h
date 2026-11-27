#ifndef ABLATION_H
#define ABLATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "ml_metrics.h"
#include "ml2_dataset.h"
#include "ml2_metrics.h"
#include "ml2_pipeline.h"

/*
 * Stage 3: controlled ablation of the version-2 feature groups. EXPLORATORY.
 * Nothing here freezes a configuration, and the TEST split is never used:
 * the study refuses to run if any test row is in memory, and it only calls
 * ml2_run_experiment with final == false.
 *
 * 21 variants (see abl_variant) in three row populations:
 *   FULL      all usable training rows (variants 1-12 and the benchmark 18)
 *   ODDS      training rows WITH odds only (variants 13-17: the matched control)
 *   FROM2007  training rows with odds from season 2007 on (variants 19-21: sensitivity)
 * and 18 paired comparisons (see abl_pair). Every comparison is made on exactly
 * the same validation rows. Decisions use the SELECTION rows (validation seasons
 * up to 2018) only; the CONFIRMATION rows (2019-2020) are reported next to
 * them and never change a decision.
 *
 * Draw quota: the 26.5% of matches with the highest P(draw) are predicted as
 * draws. The constant is fixed (it is the training draw rate of the full
 * population, rounded) and is never recomputed from validation labels.
 *
 * The odds are NOT confirmed pre-match information; every market result is
 * exploratory and reported separately.
 */

#define ABL_VARIANTS 21
#define ABL_PAIRS 18
#define ABL_QUOTA 0.265
#define ABL_FROM2007_FIRST_SEASON 2007
#define ABL_MAX_SEASONS 8

typedef enum { ABL_POP_FULL, ABL_POP_ODDS, ABL_POP_FROM2007, ABL_POP_NONE, ABL_POP_COUNT } AblPopulation;
typedef enum { ABL_W_SELECTION, ABL_W_CONFIRMATION, ABL_W_ALL, ABL_W_COUNT } AblWindowId;
typedef enum { ABL_ROLE_DECISION, ABL_ROLE_INFO, ABL_ROLE_MARKET, ABL_ROLE_SENSITIVITY } AblRole;

typedef struct
{
    int id;                         /* 1 .. 21 */
    const char *name;
    AblPopulation population;       /* ABL_POP_NONE: the raw odds benchmark (no fit) */
    unsigned mask;                  /* feature groups; 0 for the benchmark */
} AblVariantDef;

typedef struct
{
    int a, b;                       /* variant ids; the bootstrap compares A minus B */
    AblRole role;
    const char *label;
} AblPairDef;

const AblVariantDef *abl_variant(int id);       /* NULL if out of range */
const AblPairDef *abl_pair(int index);          /* 0 .. 17 */
const char *abl_role_name(AblRole role);
const char *abl_window_name(AblWindowId window);
int abl_variant_set(int id, Ml2FeatureSet *set);    /* -1 for the benchmark */

typedef struct
{
    size_t n;
    int season;                     /* seasons only */
    MlMetrics argmax;
    MlMetrics quota;                /* fixed-quota draw rule */
    size_t quota_draws;
    double draw_auc;
    double calibration_gap[3];      /* H, D, A */
    Ml2CalGroup calibration[3][ML2_CAL_GROUPS];
} AblWindow;

typedef struct
{
    bool ran;
    size_t train_rows, validation_rows;
    int features;
    double lambda;                  /* NAN for the benchmark */
    AblWindow window[ABL_W_COUNT];
    AblWindow season[ABL_MAX_SEASONS];
    size_t season_count;
    /* the validation rows scored, in order (for independent checks and pairing) */
    size_t *index;
    int *y, *season_of, *day;
    double *proba;                  /* validation_rows * 3 */
} AblVariantResult;

typedef struct
{
    bool ran;
    Ml2PairedResult paired[ABL_W_COUNT];    /* selection, confirmation, all validation */
    Ml2Decision decision;                   /* keep rule on the SELECTION rows */
    bool confirmation_agrees;               /* same sign of delta_log_loss in the confirmation rows */
} AblPairResult;

typedef struct
{
    int selection_last_season;      /* default 2018 */
    size_t resamples;               /* default 2000 */
    unsigned seed;                  /* default ABL_DEFAULT_SEED, the same for every pair */
    bool check_quota_rate;          /* abort if the full training draw rate does not round to 26.5% */
    bool skip_sensitivity;          /* do not run variants 19-21 (and their pairs) */
    const Ml2PipelineOptions *pipeline;     /* NULL: defaults */
    FILE *progress;                 /* NULL: silent */
} AblOptions;

#define ABL_DEFAULT_SEED 20261126u

#define ABL_ERAS 3

typedef struct
{
    int first_season, last_season;
    size_t rows;                    /* train + validation rows with odds in the era */
    double implied_draw_mean, implied_draw_sd;
} AblEra;

typedef struct
{
    AblVariantResult variant[ABL_VARIANTS];
    AblEra era[ABL_ERAS];
    AblPairResult pair[ABL_PAIRS];
    size_t full_train_rows, odds_train_rows, from2007_train_rows;
    double full_train_draw_rate;
    size_t selection_rows, confirmation_rows;
    AblOptions options;
} AblStudy;

AblOptions abl_default_options(void);

/*
 * Runs the study on the loaded FULL population (parts must come from ml2_load /
 * ml2_from_rows with load_test == false; the other populations are derived from
 * it). 0 or -1 with a message. Free with abl_study_free.
 */
int abl_run(const Ml2Data parts[SPLIT_COUNT], const AblOptions *options, AblStudy *study, char *error, size_t error_size);
void abl_study_free(AblStudy *study);

/* Writes <prefix>_report.md, _variants.csv, _pairs.csv, _seasons.csv, _calibration.csv. 0 or -1. */
int abl_write_reports(const AblStudy *study, const char *prefix, char *error, size_t error_size);
void abl_write_variants_csv(const AblStudy *study, FILE *out);
void abl_write_pairs_csv(const AblStudy *study, FILE *out);
void abl_write_seasons_csv(const AblStudy *study, FILE *out);
void abl_write_calibration_csv(const AblStudy *study, FILE *out);
void abl_write_report(const AblStudy *study, FILE *out);

#endif
