#ifndef ML2_DATASET_H
#define ML2_DATASET_H

#include <stdbool.h>
#include <stddef.h>
#include "feature_builder.h"
#include "feature_builder_v2.h"
#include "market_features.h"

/*
 * Variable-width training data for the version-2 experiments. This module is
 * independent of the version-1 dataset (ml_dataset.h, ML_INPUTS = 22).
 *
 * Every row stores ALL "wide" inputs: the 43 odds-free model inputs of
 * features_v2.csv (22 version-1 inputs first, then the groups DR, GAP, LOW,
 * H2H, LG) and the 3 EXPLORATORY market inputs (ip_h, ip_d, ip_gap) from
 * features_v2_market.csv. A feature set (Ml2FeatureSet) selects which wide
 * inputs a model uses, so many variants can share one loaded dataset.
 *
 * Rules:
 *  - only usable rows are kept (both teams have at least 5 previous matches);
 *  - rows are split by season exactly like version 1 (feature_split_of);
 *  - missing values stay NAN; the preprocessing replaces them by a mean fitted
 *    on the rows it is given (the training rows) and on nothing else;
 *  - the rows of the TEST split are not loaded at all unless load_test is set:
 *    they are skipped before their result letter or any value is parsed.
 *  - a feature set that uses market inputs only uses rows WITH odds (in every
 *    split); the odds-free sets use all rows.
 */

#define ML2_WIDE 46
#define ML2_ODDS_FREE_INPUTS 43

typedef enum { ML2_G_V1, ML2_G_DR, ML2_G_GAP, ML2_G_LOW, ML2_G_H2H, ML2_G_LG, ML2_G_MKT, ML2_GROUP_COUNT } Ml2Group;

#define ML2_MASK(group) (1u << (group))
#define ML2_MASK_ODDS_FREE (ML2_MASK(ML2_G_V1) | ML2_MASK(ML2_G_DR) | ML2_MASK(ML2_G_GAP) | ML2_MASK(ML2_G_LOW) | ML2_MASK(ML2_G_H2H) | ML2_MASK(ML2_G_LG))
#define ML2_MASK_ALL (ML2_MASK_ODDS_FREE | ML2_MASK(ML2_G_MKT))

const char *ml2_group_name(Ml2Group group);
int ml2_input_count(void);                          /* ML2_WIDE */
const char *ml2_input_name(int input);              /* "" if out of range */
Ml2Group ml2_input_group(int input);
int ml2_input_by_name(const char *name);            /* -1 if unknown */

typedef struct
{
    int count;                      /* number of inputs used (at most LOGREG_MAX_FEATURES) */
    int input[ML2_WIDE];            /* wide input indices, ascending */
} Ml2FeatureSet;

/* All inputs of the groups in `mask`, in wide order. Returns -1 for an empty set. */
int ml2_feature_set_from_groups(unsigned mask, Ml2FeatureSet *set);
bool ml2_feature_set_uses_odds(const Ml2FeatureSet *set);

typedef struct
{
    size_t count;
    size_t capacity;
    double *x;                      /* count * ML2_WIDE raw values (NAN = missing) */
    int *y;                         /* 0 = H, 1 = D, 2 = A */
    int *season;
    int *day;                       /* days number of the match date: rows of one date share it */
    unsigned char *has_odds;
} Ml2Data;

typedef struct
{
    bool load_test;                 /* false: test rows are skipped unread */
    bool train_requires_odds;       /* train split only: keep only rows with odds (matched control) */
    int train_first_season;         /* train split only: drop earlier seasons (0 = keep all) */
} Ml2LoadOptions;

typedef struct
{
    size_t rows_read;
    size_t usable;                  /* rows kept in memory */
    size_t excluded;                /* too little history */
    size_t skipped_test_rows;       /* test rows skipped unread (load_test false) */
    size_t train_filtered;          /* train rows dropped by train_requires_odds / train_first_season */
} Ml2LoadReport;

Ml2LoadOptions ml2_default_load_options(void);      /* load_test false, no train filter */

void ml2_data_free_all(Ml2Data parts[SPLIT_COUNT]);

/* Appends one row of ML2_WIDE raw values. 0 or -1 (out of memory). */
int ml2_data_append(Ml2Data *data, const double wide[ML2_WIDE], int cls, int season, int day, bool has_odds);

/*
 * From files written by feature_tool_v2. market_path may be NULL (then no row has odds).
 * A malformed file fails with -1 and a message naming the line.
 */
int ml2_load(const char *features_path, const char *market_path, const Ml2LoadOptions *options,
             Ml2Data parts[SPLIT_COUNT], Ml2LoadReport *report, char *error, size_t error_size);

/* Same, from rows in memory (market may be NULL; otherwise market[i] belongs to rows[i]). */
int ml2_from_rows(const FeatureRowV2 rows[], const MarketRow market[], size_t count, const Ml2LoadOptions *options,
                  Ml2Data parts[SPLIT_COUNT], Ml2LoadReport *report, char *error, size_t error_size);

/* Is row i of `data` used by a model with this feature set? */
bool ml2_row_used(const Ml2FeatureSet *set, const Ml2Data *data, size_t i);

/*
 * Imputation + standardisation, fitted on the rows it is given and on nothing
 * else (the training rows). Same arithmetic as the version-1 Preprocessor.
 */
typedef struct
{
    int count;
    double fill[ML2_WIDE];          /* by position in the feature set */
    double mean[ML2_WIDE];
    double scale[ML2_WIDE];         /* standard deviation after imputation, 1 if (almost) zero */
} Ml2Pre;

int ml2_fit_pre(Ml2Pre *pre, const Ml2FeatureSet *set, const Ml2Data *const parts[], size_t part_count);
void ml2_transform_row(const Ml2Pre *pre, const Ml2FeatureSet *set, const double wide[ML2_WIDE], double *out);

/* Standardised rows of a set (only the rows the feature set uses). */
typedef struct
{
    size_t n;
    double *x;                      /* n * set->count */
    int *y, *season, *day;
    size_t *index;                  /* row number in the source Ml2Data */
} Ml2Matrix;

int ml2_matrix(const Ml2Pre *pre, const Ml2FeatureSet *set, const Ml2Data *data, Ml2Matrix *matrix);
void ml2_matrix_free(Ml2Matrix *matrix);

#endif