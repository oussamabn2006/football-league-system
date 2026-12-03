#ifndef ML_DATASET_H
#define ML_DATASET_H

#include <stdbool.h>
#include <stddef.h>
#include "feature_builder.h"

/*
 * Training data for the match-outcome model, read from the feature file
 * written by feature_tool (features_v1.csv).
 *
 * - Only USABLE rows are kept (both teams have at least 5 previous matches).
 * - Rows are split chronologically by season (feature_split_of): train,
 *   validation, test. Nothing is shuffled.
 * - The model inputs are the 22 columns whose role is FEATURE_ROLE_INPUT.
 *   h_n5 / a_n5 (constant 5 after filtering) and the target are not inputs.
 * - A missing value stays NAN in MlData. The Preprocessor below replaces it
 *   by a mean computed on the TRAINING rows only.
 */

#define ML_INPUTS 22
#define ML_CLASSES 3                /* 0 = home win (H), 1 = draw (D), 2 = away win (A) */

const char *ml_input_name(int input);       /* "h_pts5"... or "" if out of range */
int ml_input_column(int input);             /* column number in the feature file */
int ml_class_of_result(char result);        /* 'H' -> 0, 'D' -> 1, 'A' -> 2, else -1 */
char ml_class_letter(int cls);

typedef struct
{
    size_t count;
    size_t capacity;
    double *x;          /* count * ML_INPUTS raw values, row after row (NAN = missing) */
    int *y;             /* class of each row */
    int *season;        /* season (starting year) of each row */
} MlData;

typedef struct
{
    size_t rows_read;
    size_t usable;
    size_t excluded;    /* rows with too little history */
} MlLoadReport;

void ml_data_free(MlData *data);
void ml_data_free_all(MlData parts[SPLIT_COUNT]);

/*
 * Reads the feature file. parts[SPLIT_TRAIN/VALIDATION/TEST] are filled; the
 * caller must call ml_data_free_all. A malformed file (missing column, bad
 * number, bad result letter) fails with -1 and a message naming the line.
 */
int ml_load_features(const char *path, MlData parts[SPLIT_COUNT], MlLoadReport *report, char *error, size_t error_size);

/* Same split, from rows in memory (used by tests and, later, by the application). */
int ml_from_feature_rows(const FeatureRow rows[], size_t count, MlData parts[SPLIT_COUNT], MlLoadReport *report);

/* Appends one row (used by the loaders and by tests). 0 or -1 (out of memory). */
int ml_data_append(MlData *data, const double x[ML_INPUTS], int cls, int season);

/*
 * Imputation + standardisation, fitted on the rows it is given and on
 * nothing else. Fit it on the training rows only (or on train + validation
 * for the final model) and then apply it to every other set.
 */
typedef struct
{
    double fill[ML_INPUTS];     /* value that replaces a missing value (mean of the present values) */
    double mean[ML_INPUTS];     /* mean after imputation */
    double scale[ML_INPUTS];    /* standard deviation after imputation, 1 if it is (almost) zero */
} Preprocessor;

/* Fits on the union of `parts`. Returns -1 when there are no rows. */
int ml_fit_preprocessor(Preprocessor *pre, const MlData *const parts[], size_t part_count);

/* raw (may contain NAN) -> standardised, no NAN */
void ml_transform_row(const Preprocessor *pre, const double raw[ML_INPUTS], double out[ML_INPUTS]);

/* Whole set; the caller must free() the result (count * ML_INPUTS values). NULL if empty or out of memory. */
double *ml_transform(const Preprocessor *pre, const MlData *data);

#endif