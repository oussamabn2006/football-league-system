#ifndef FEATURE_BUILDER_V2_H
#define FEATURE_BUILDER_V2_H

#include <stdbool.h>
#include <stddef.h>
#include "feature_builder.h"
#include "historical_data.h"

/*
 * Leakage-free features, version 2 (ODDS-FREE file). Version 1 is not changed:
 * the 24 version-1 columns are produced by feature_build() and copied into
 * every row; this module adds 21 model inputs and 5 diagnostic counts.
 *
 * Betting odds are NOT in this file on purpose (see market_features.h), so the
 * odds-free model cannot pick them up by accident.
 *
 * Rules (same as version 1):
 *  - "prior" means a match on a date strictly BEFORE the target date. Matches
 *    are processed one date at a time: the features of every match of the date
 *    first, the results of the date only afterwards;
 *  - a team's overall and venue history is ignored (and dropped) when its
 *    previous match was MORE than FEATURE_RESET_GAP_DAYS earlier;
 *    head-to-head and league context are never reset;
 *  - `result` is copied to the row only at the end and is never part of a
 *    state used for features;
 *  - a statistic with nothing to average is NAN (an empty cell in the CSV).
 *
 * A draw is goals_for == goals_against. A "low scoring" match has at most
 * FEATURE2_LOW_GOALS goals in total (both teams).
 */

#define FEATURE2_STRENGTH_WINDOW 20     /* overall matches, strength gap       */
#define FEATURE2_RECENT_WINDOW 10       /* overall matches, draw/goal/low rate */
#define FEATURE2_H2H_WINDOW 10          /* previous meetings                   */
#define FEATURE2_LEAGUE_WINDOW 760      /* previous league matches             */
#define FEATURE2_LEAGUE_MIN 100         /* fewer previous matches: lg_dr760 empty */
#define FEATURE2_LOW_GOALS 2

/* Columns 0..28 are exactly the version-1 columns (same index, same meaning). */
enum
{
    F2C_V1_FIRST = FC_H_N5,
    F2C_V1_LAST = FC_H2H_MISSING,

    /* new diagnostics (not model inputs) */
    F2C_H_N10 = FC_RESULT, F2C_A_N10, F2C_H_N20, F2C_A_N20, F2C_LG_N,

    /* group DR: draw history */
    F2C_H_DR5, F2C_A_DR5, F2C_H_DR10, F2C_A_DR10, F2C_H_HOME_DR10, F2C_A_AWAY_DR10,

    /* group GAP: absolute differences (closeness of the teams) */
    F2C_GAP_PTS5, F2C_GAP_GD5, F2C_GAP_VENUE_PPG10, F2C_GAP_VENUE_GD10, F2C_GAP_PPG20, F2C_GAP_GD20,

    /* group LOW: goals scored / conceded and low-scoring tendency */
    F2C_H_GF10, F2C_A_GF10, F2C_H_GA10, F2C_A_GA10, F2C_H_LOW10, F2C_A_LOW10,

    /* group H2H: head-to-head draw frequency */
    F2C_H2H10_N, F2C_H2H10_DR,

    /* group LG: league context */
    F2C_LG_DR760,

    F2C_RESULT,
    FEATURE2_COLUMN_COUNT
};

typedef enum
{
    F2G_NONE,       /* identifying columns, target */
    F2G_V1,
    F2G_DR,
    F2G_GAP,
    F2G_LOW,
    F2G_H2H,
    F2G_LG,
    F2G_DIAGNOSTIC, /* new diagnostic counts */
    F2G_COUNT
} Feature2Group;

typedef struct
{
    FeatureRow v1;                  /* all version-1 columns, unchanged */

    int h_n10, a_n10;               /* overall matches in the 10-match window (0..10) */
    int h_n20, a_n20;               /* overall matches in the 20-match window (0..20) */
    int lg_n;                       /* previous league matches in the window (0..760) */

    double h_dr5, a_dr5;            /* draw share, last 5 overall matches */
    double h_dr10, a_dr10;          /* draw share, last 10 overall matches */
    double h_home_dr10;             /* draw share, home team's last 10 home matches */
    double a_away_dr10;             /* draw share, away team's last 10 away matches */

    double gap_pts5, gap_gd5;                   /* |h - a| of V1's pts5, gd5 */
    double gap_venue_ppg10, gap_venue_gd10;     /* |h_home - a_away| of V1's venue ppg, gd */
    double gap_ppg20, gap_gd20;                 /* |h - a| over the last 20 overall matches */

    double h_gf10, a_gf10, h_ga10, a_ga10;      /* mean goals scored / conceded, last 10 */
    double h_low10, a_low10;                    /* share of the last 10 with <= 2 goals in total */

    int h2h10_n;                    /* previous meetings in the window (0..10) */
    double h2h10_dr;                /* draws / meetings, NAN without meetings */

    double lg_dr760;                /* league draw share, NAN if lg_n < 100 */
} FeatureRowV2;

const char *feature2_column_name(int column);
FeatureRole feature2_column_role(int column);
Feature2Group feature2_column_group(int column);
const char *feature2_group_name(Feature2Group group);

/* Value of a numeric column; false if missing. Not for identifying columns or F2C_RESULT. */
bool feature2_value(const FeatureRowV2 *row, int column, double *value);

bool feature2_is_usable(const FeatureRowV2 *row);   /* same rule as version 1 */

/*
 * Builds one row per match, sorted by (date, match_id). The caller must
 * free(*rows_out). `report` (may be NULL) is the version-1 report.
 */
int feature2_build(
    const HistoricalMatch matches[],
    size_t count,
    FeatureRowV2 **rows_out,
    size_t *count_out,
    FeatureBuildReport *report,
    char *error,
    size_t error_size
);

/* Header + one line per row; an empty cell is a missing value. 0 or -1. */
int feature2_write_csv(const char *path, const FeatureRowV2 rows[], size_t count, char *error, size_t error_size);

typedef struct
{
    size_t rows;
    size_t usable;
    size_t excluded;
    bool labels_counted;            /* false for the TEST split: its labels are never counted here */
    size_t result_usable[3];        /* H, D, A over usable rows (0 when labels_counted is false) */
    size_t missing_usable[FEATURE2_COLUMN_COUNT];   /* empty cells among usable rows */
} Feature2SplitStats;

void feature2_split_stats(const FeatureRowV2 rows[], size_t count, Feature2SplitStats stats[SPLIT_COUNT]);

/* Redundancy diagnostics over the model INPUT columns of the usable rows of ONE split
 * (the report uses the training split). Features only: no label is read.
 * Empty cells are replaced by the column mean of that split before correlations. */
#define FEATURE2_MAX_PAIRS 128

typedef struct
{
    int column_a, column_b;
    double r;
} Feature2Pair;

typedef struct
{
    size_t rows;                    /* usable rows of the split */
    int input_columns;              /* model inputs considered */
    int constant_count;             /* zero-variance inputs (excluded from the rank) */
    int constant_columns[FEATURE2_COLUMN_COUNT];
    int rank;                       /* rank of the correlation matrix of the non-constant inputs */
    int pair_count;                 /* pairs with |r| above the threshold (at most FEATURE2_MAX_PAIRS kept) */
    Feature2Pair pairs[FEATURE2_MAX_PAIRS];
} Feature2Redundancy;

int feature2_redundancy(const FeatureRowV2 rows[], size_t count, SplitId split, double threshold, Feature2Redundancy *out);

#endif