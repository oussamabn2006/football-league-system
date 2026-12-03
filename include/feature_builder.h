#ifndef FEATURE_BUILDER_H
#define FEATURE_BUILDER_H

#include <stdbool.h>
#include <stddef.h>
#include "historical_data.h"

/*
 * Leakage-free features, version 1 (docs: PROJECT_OVERVIEW.md, "Feature builder").
 *
 * For every historical match the builder computes numbers that describe what
 * the two teams had done BEFORE the match. The match itself never takes part:
 *
 *  - the matches are processed one DATE at a time. First the features of every
 *    match of that date are computed from the state as it was before the date,
 *    and only then are the results of that date added to the state. So a match
 *    can not see its own result, nor the result of another match of the same
 *    day (matches.csv has no kick-off time, so the order inside a day is
 *    unknown);
 *  - the result is copied to the output row only after the features are done
 *    and is never stored in any state used for features.
 *
 * Windows (constants below):
 *  - form          last 5 matches of the team, any venue
 *  - venue form    last 10 home matches (home team) / last 10 away matches (away team)
 *  - head-to-head  last 5 meetings of the two teams, any venue, any date
 *  A team's overall and venue history is thrown away when its previous league
 *  match was MORE than 365 days before the current match (a team that was
 *  relegated for a while must build a new history). Head-to-head is not reset.
 *
 * Missing values: a statistic that has nothing to average is "missing":
 * NAN in a double (see feature_is_missing), -1 in the rest days. In the CSV a
 * missing value is an empty cell. Detailed match statistics (shots, fouls,
 * corners), odds, xG/xA, players and events are NOT used in version 1.
 */

#define FEATURE_FORM_WINDOW 5
#define FEATURE_VENUE_WINDOW 10
#define FEATURE_H2H_WINDOW 5
#define FEATURE_REST_CAP_DAYS 60
#define FEATURE_RESET_GAP_DAYS 365          /* history is dropped if the gap is MORE than this */
#define FEATURE_MIN_HISTORY 5               /* matches needed by BOTH teams to train on a row */
#define FEATURE_MISSING_DAYS (-1)

/* Last season (starting year) of the training and validation sets. */
#define FEATURE_TRAIN_LAST_SEASON 2015      /* train: ..2015-16 */
#define FEATURE_VALIDATION_LAST_SEASON 2020 /* validation: 2016-17..2020-21, test: 2021-22.. */

/* One row of the feature file. Prefix h_ = home team, a_ = away team. */
typedef struct
{
    char match_id[HIST_ID_SIZE];
    int season_start;
    char date[DATE_SIZE];
    char home_team[TEAM_NAME_SIZE];
    char away_team[TEAM_NAME_SIZE];

    int h_n5, a_n5;                         /* matches in the form window (0..5): diagnostic */
    double h_pts5, a_pts5;                  /* points in the window */
    double h_gf5, a_gf5;                    /* mean goals scored */
    double h_ga5, a_ga5;                    /* mean goals conceded */
    double h_gd5, a_gd5;                    /* mean goal difference */

    int h_home_n10;                         /* home matches in the window (0..10) */
    double h_home_ppg10, h_home_gd10;       /* mean points / goal difference at home */
    int a_away_n10;
    double a_away_ppg10, a_away_gd10;       /* mean points / goal difference away */

    int h_rest_days, a_rest_days;           /* days since the previous match, at most 60 */

    int h2h_n;                              /* previous meetings in the window (0..5) */
    double h2h_ppg, h2h_gd;                 /* from the HOME team's point of view */

    bool h_home_missing, a_away_missing, h2h_missing;   /* indicators: 1 when the statistics above are missing */

    char result;                            /* TARGET: 'H', 'D' or 'A'. Never an input. */
} FeatureRow;

typedef enum
{
    FEATURE_ROLE_META,          /* identifies the match */
    FEATURE_ROLE_DIAGNOSTIC,    /* kept for checks, not a model input (h_n5, a_n5) */
    FEATURE_ROLE_INPUT,         /* model input */
    FEATURE_ROLE_TARGET
} FeatureRole;

enum
{
    FC_MATCH_ID, FC_SEASON, FC_DATE, FC_HOME_TEAM, FC_AWAY_TEAM,
    FC_H_N5, FC_A_N5,
    FC_H_PTS5, FC_A_PTS5, FC_H_GF5, FC_A_GF5, FC_H_GA5, FC_A_GA5, FC_H_GD5, FC_A_GD5,
    FC_H_HOME_N10, FC_H_HOME_PPG10, FC_H_HOME_GD10,
    FC_A_AWAY_N10, FC_A_AWAY_PPG10, FC_A_AWAY_GD10,
    FC_H_REST, FC_A_REST,
    FC_H2H_N, FC_H2H_PPG, FC_H2H_GD,
    FC_H_HOME_MISSING, FC_A_AWAY_MISSING, FC_H2H_MISSING,
    FC_RESULT,
    FEATURE_COLUMN_COUNT
};

const char *feature_column_name(int column);
FeatureRole feature_column_role(int column);

/*
 * Value of a numeric column (not the five identifying ones, not FC_RESULT).
 * Returns false when the value is missing. Used by the CSV writer and by the
 * missing-value statistics.
 */
bool feature_value(const FeatureRow *row, int column, double *value);

static inline bool feature_is_missing(double value)
{
    return value != value;      /* NAN */
}

/* Days since 1970-01-01 of a valid "YYYY-MM-DD" date (negative before 1970). */
long feature_date_to_days(const char *iso_date);

typedef struct
{
    size_t rows;
    size_t history_resets;      /* times a team's history was dropped (gap > 365 days) */
    size_t dates;               /* distinct match dates */
} FeatureBuildReport;

/*
 * Builds one row per match. The input may be in any order and is not
 * changed; the output is sorted by (date, match_id). The caller must
 * free(*rows_out). Returns 0, or -1 with a message in `error` (bad date,
 * out of memory...). `report` may be NULL.
 */
int feature_build(
    const HistoricalMatch matches[],
    size_t count,
    FeatureRow **rows_out,
    size_t *count_out,
    FeatureBuildReport *report,
    char *error,
    size_t error_size
);

/* Writes the feature file (header + one line per row, empty cell = missing). 0 or -1. */
int feature_write_csv(const char *path, const FeatureRow rows[], size_t count, char *error, size_t error_size);

/* ---- split and statistics (used by the report and later by the trainer) ---- */

typedef enum { SPLIT_TRAIN, SPLIT_VALIDATION, SPLIT_TEST, SPLIT_COUNT } SplitId;

const char *split_name(SplitId split);

/* Chronological split by the season in which the match was played. */
SplitId feature_split_of(int season_start);

/* True when both teams have at least FEATURE_MIN_HISTORY previous matches. */
bool feature_is_usable(const FeatureRow *row);

typedef struct
{
    size_t rows;                    /* all matches of the split */
    size_t usable;                  /* rows that pass feature_is_usable */
    size_t excluded;                /* rows - usable */
    size_t result_all[3];           /* H, D, A over all rows */
    size_t result_usable[3];        /* H, D, A over usable rows */
    size_t missing_usable[FEATURE_COLUMN_COUNT];    /* empty cells among usable rows */
    int first_season, last_season;  /* 0 when the split is empty */
    char first_date[DATE_SIZE], last_date[DATE_SIZE];
} FeatureSplitStats;

void feature_split_stats(const FeatureRow rows[], size_t count, FeatureSplitStats stats[SPLIT_COUNT]);

/* Empty cells per column over ALL rows. */
void feature_missing_counts(const FeatureRow rows[], size_t count, size_t counts[FEATURE_COLUMN_COUNT]);

#endif