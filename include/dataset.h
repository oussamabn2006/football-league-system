#ifndef DATASET_H
#define DATASET_H

#include <stdbool.h>
#include <stddef.h>
#include "match.h"

/* A dataset may hold at most this many seasons (one file per season). */
#define DATASET_MAX_SEASONS 32

typedef struct
{
    int season;
    size_t matches;
    size_t finished;
    size_t upcoming;
    size_t teams;
    char first_date[DATE_SIZE];
    char last_date[DATE_SIZE];

    /* Every team met every other team home and away, and all are finished. */
    bool complete;
} SeasonSummary;

typedef struct
{
    SeasonSummary seasons[DATASET_MAX_SEASONS];   /* sorted by season */
    size_t season_count;

    size_t files_loaded;
    size_t invalid;          /* records dropped by validation              */
    size_t duplicates;       /* records dropped as duplicates              */
    size_t wrong_season;     /* records whose season differs from the file */
} DatasetReport;

/*
 * Builds the file name used for one season: "<dir>/matches_<league>_<season>.csv"
 * (just "matches_<league>_<season>.csv" when dir is empty).
 * Returns 0 on success, -1 if an argument is bad or the buffer is too small.
 */
int dataset_season_path(
    char *out,
    size_t out_size,
    const char *dir,
    const char *league,
    int season
);

/*
 * Loads the season files from..to (inclusive) and merges them into one list:
 * validated, duplicates removed (also between files), oldest match first.
 *
 * Returns 0 on success, -1 on error (nothing is returned then and a message
 * for the user is written to `error`, which may be NULL). Every file of the
 * range must exist: a missing season is an error, not silently skipped.
 * The caller must free(*matches_out).
 */
int dataset_load_seasons(
    const char *dir,
    const char *league,
    int from,
    int to,
    Match **matches_out,
    size_t *count_out,
    DatasetReport *report,
    char *error,
    size_t error_size
);

/* Fills report->seasons from the matches (other report fields are untouched). */
void dataset_summarize(
    const Match matches[],
    size_t count,
    DatasetReport *report
);

/* Prints one line per season and a warning for anything suspicious. */
void dataset_print_report(const DatasetReport *report);

#endif