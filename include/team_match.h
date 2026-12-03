#ifndef TEAM_MATCH_H
#define TEAM_MATCH_H

#include <stdbool.h>
#include <stddef.h>
#include "match.h"

/*
 * One team's side of one match (team_matches.csv, 2 rows per match). It is
 * linked to historical matches by match_id.
 *
 * LEAKAGE WARNINGS
 *  - goals, shots, corners, cards... describe what happened IN this match:
 *    use them only for features of LATER matches.
 *  - the fields *_after_match are cumulative league values that ALREADY
 *    INCLUDE this match (the file calls them cum_*). For a feature of this
 *    match you need the value after the team's PREVIOUS match instead
 *    (or recompute from strictly earlier matches).
 */

#define TEAM_MATCH_ID_SIZE 16
#define TEAM_STAT_MISSING (-1)   /* shots, fouls and corners: not recorded before 2000-01 */

typedef struct
{
    char match_id[TEAM_MATCH_ID_SIZE];
    int season_start;
    char date[16];                    /* YYYY-MM-DD */
    int game_no;                      /* the team's n-th league match of the season */
    char team[TEAM_NAME_SIZE];
    char opponent[TEAM_NAME_SIZE];
    bool is_home;

    int goals_for, goals_against;
    char result;                      /* 'W', 'D' or 'L' from this team's view */
    int points;                       /* 3, 1 or 0 */
    int ht_goals_for, ht_goals_against;

    int shots, shots_against;                         /* TEAM_STAT_MISSING if unknown */
    int shots_on_target, shots_on_target_against;
    int fouls, fouls_against;
    int corners, corners_against;
    bool has_detailed_stats;          /* false when the six pairs above are missing */

    int yellow_cards, red_cards;

    /* Cumulative, INCLUDING this match (see warning above). */
    int points_after_match;
    int goal_diff_after_match;
    int goals_for_after_match;
    int deduction_after_match;
    int position_after_match;
} TeamMatch;

typedef struct
{
    size_t rows_read;
    size_t delivered;
    size_t invalid_rows;
    bool stopped_early;
    char first_problem[200];
} TeamLoadReport;

typedef bool (*TeamMatchCallback)(const TeamMatch *record, void *context);

/*
 * Streams team_matches.csv row by row (nothing is stored). Same contract as
 * player_matches_stream: unreadable file / missing column / malformed line
 * -> -1 with a message; bad values -> row skipped and counted.
 * A row is bad when: result does not agree with the goals, points do not
 * agree with the result, team == opponent, a count is negative, or only some
 * of the detailed statistics are present.
 */
int team_matches_stream(
    const char *path,
    TeamMatchCallback callback,
    void *context,
    TeamLoadReport *report,
    char *error,
    size_t error_size
);

#endif