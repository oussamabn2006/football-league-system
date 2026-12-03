#ifndef PLAYER_MATCH_H
#define PLAYER_MATCH_H

#include <stdbool.h>
#include <stddef.h>
#include "match.h"

/*
 * One player's appearance in one match (data/external/pl_history_dashboard/
 * player_matches.csv, about 355,000 rows). It is a different entity from a
 * Match: it is linked to its match by match_id.
 *
 * LEAKAGE WARNING: goals, assists, cards, minutes... of a row describe what
 * happened IN that match. They may be used only to build features for LATER
 * matches, never for the match itself.
 */

#define PLAYER_NAME_SIZE 64
#define PLAYER_MATCH_ID_SIZE 16
#define PLAYER_MISSING_XG (-1.0)

typedef struct
{
    int player_id;
    char name[PLAYER_NAME_SIZE];
    char position;                      /* 'G', 'D', 'M', 'F', 'S' or '?' when unknown */

    int season_start;                   /* 1992 for "1992–93" */
    int game_no;                        /* the team's n-th league match of the season */
    char match_id[PLAYER_MATCH_ID_SIZE];

    char team[TEAM_NAME_SIZE];
    char opponent[TEAM_NAME_SIZE];
    bool is_home;                       /* true if `team` played at home */

    int minutes;                        /* 0..150 */
    bool started;
    int goals;
    int assists;
    int own_goals;
    bool clean_sheet;
    int yellow_cards;
    int red_cards;

    /* Expected goals / assists: only from 2022–23 on (false = not available). */
    bool has_xg;
    double expected_goals;
    bool has_xa;
    double expected_assists;
} PlayerMatch;

typedef struct
{
    size_t rows_read;
    size_t delivered;               /* rows handed to the callback               */
    size_t invalid_rows;            /* rows with a bad value, skipped            */
    bool stopped_early;             /* the callback asked to stop                */
    char first_problem[200];        /* description of the first skipped row      */
} PlayerLoadReport;

/*
 * Called once for every valid row, in file order. Return true to continue,
 * false to stop reading.
 */
typedef bool (*PlayerMatchCallback)(const PlayerMatch *record, void *context);

/*
 * Reads player_matches.csv one row at a time and passes every valid row to
 * `callback`. Nothing is kept in memory by this function, so the whole file
 * (34 MB) can be processed with a few kilobytes: a feature builder can
 * accumulate its own totals.
 *
 * A file that cannot be read, lacks a required column or has a malformed
 * line fails (-1, message in `error`); rows with bad values are skipped and
 * counted in the report. Returns 0 on success.
 */
int player_matches_stream(
    const char *path,
    PlayerMatchCallback callback,
    void *context,
    PlayerLoadReport *report,
    char *error,
    size_t error_size
);

#endif