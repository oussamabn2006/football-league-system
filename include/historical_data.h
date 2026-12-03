#ifndef HISTORICAL_DATA_H
#define HISTORICAL_DATA_H

#include <stdbool.h>
#include <stddef.h>
#include "match.h"

/*
 * Historical Premier League matches (data/external/pl_history_dashboard/
 * matches.csv). This is a separate entity from Match: it carries extra
 * statistics that the API does not give us. historical_to_match() converts
 * it to the Match that the rest of the application uses.
 *
 * LEAKAGE WARNING: everything except the date, the two team names and the
 * betting odds is only known AFTER the match. Never use the score, shots,
 * fouls, corners, cards, attendance or referee of a match as an input for
 * predicting that same match.
 */

#define HIST_ID_SIZE 16
#define HIST_TEXT_SIZE 64

/* Value of a number that the file leaves empty (for example shots before 2000). */
#define HIST_MISSING (-1)

typedef struct
{
    char match_id[HIST_ID_SIZE];        /* "1992-001": unique */
    int season_start;                   /* 1992 for the season "1992–93" */
    char date[DATE_SIZE];               /* "YYYY-MM-DD" */

    char home_team[TEAM_NAME_SIZE];
    char away_team[TEAM_NAME_SIZE];

    int home_goals;
    int away_goals;
    char result;                        /* 'H', 'D' or 'A' (always consistent with the goals) */

    int ht_home_goals;                  /* half-time score, HIST_MISSING if unknown */
    int ht_away_goals;

    /* Match statistics, HIST_MISSING where the file has no value. */
    int home_shots, away_shots;
    int home_shots_on_target, away_shots_on_target;
    int home_fouls, away_fouls;
    int home_corners, away_corners;
    int home_yellow, away_yellow;
    int home_red, away_red;

    /* Betting odds (known before the match); has_odds is false if missing. */
    bool has_odds;
    double odds_home, odds_draw, odds_away;

    int attendance;                     /* HIST_MISSING if unknown */
    char referee[HIST_TEXT_SIZE];
    char ground[HIST_TEXT_SIZE];
} HistoricalMatch;

typedef struct
{
    size_t rows_read;
    size_t loaded;
    size_t invalid_rows;            /* rows with a bad value, dropped          */
    size_t duplicate_ids;           /* rows with an already seen match_id      */
    char first_problem[200];        /* description of the first dropped row     */
} HistoricalLoadReport;

/*
 * Reads matches.csv.
 *
 * - A file that cannot be read, has a wrong header (a required column is
 *   missing) or a malformed line fails as a whole: returns -1, a message for
 *   the user is written to `error` (may be NULL) and nothing is returned.
 * - A row with a bad value (not a number, impossible date, result that does
 *   not agree with the goals, season label that does not parse...) is dropped
 *   and counted in the report.
 * - The result is sorted oldest first (date, then match_id).
 *
 * The caller must free(*matches_out).
 */
int historical_load_matches(
    const char *path,
    HistoricalMatch **matches_out,
    size_t *count_out,
    HistoricalLoadReport *report,
    char *error,
    size_t error_size
);

/* Converts one historical match to the Match used by the application. */
void historical_to_match(const HistoricalMatch *source, Match *out);

/* Converts a list; the caller must free(*matches_out). Returns 0 or -1. */
int historical_to_matches(
    const HistoricalMatch matches[],
    size_t count,
    Match **matches_out,
    size_t *count_out
);

/*
 * Looks matches up by match_id (needed to connect player and event rows to
 * their match). Built once, then searched in O(log n).
 */
typedef struct
{
    const HistoricalMatch **sorted;     /* pointers into the caller's array */
    size_t count;
} MatchLookup;

int match_lookup_build(MatchLookup *lookup, const HistoricalMatch matches[], size_t count);
void match_lookup_free(MatchLookup *lookup);

/* Returns the match with this id, or NULL. */
const HistoricalMatch *match_lookup_find(const MatchLookup *lookup, const char *match_id);

/*
 * Parses a season label ("1992–93", also "1999–2000"; en dash or plain
 * hyphen) and returns its first year (1992). False if the label is not valid
 * or the end year is not the year after the start.
 */
bool historical_parse_season(const char *label, int *season_start);

#endif