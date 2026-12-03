/*
 * Tests for team_match.c (team_matches.csv) and match_event.c (match_events.csv).
 *
 * Small files in the real column layout are written into the current folder
 * (test_tmp_te_*.csv) and removed at the end.
 *
 * Usage:   test_team_event [folder with the real files]
 * If the real matches.csv, team_matches.csv and match_events.csv are in the
 * folder (default data/external/pl_history_dashboard) they are cross-checked
 * against each other (read only); otherwise that test is skipped.
 *
 * Exit code: 0 = all checks passed, 1 = at least one failed.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "historical_data.h"
#include "match_event.h"
#include "team_match.h"
#include "test_util.h"

#define TEAMS_TMP "test_tmp_te_teams.csv"
#define EVENTS_TMP "test_tmp_te_events.csv"

#define TEAM_HEADER \
    "match_id,season,date,game_no,team,opponent,venue,goals_for,goals_against,result,points," \
    "ht_goals_for,ht_goals_against,shots,shots_against,shots_on_target,shots_on_target_against," \
    "fouls,fouls_against,corners,corners_against,yellow_cards,red_cards,referee," \
    "cum_points,cum_goal_diff,cum_goals_for,cum_deduction,position\r\n"

#define EVENT_HEADER "match_id,minute,event,team,player_pl_id,player,assist_pl_id,assist\r\n"

/* 1992 row without statistics; 2005 row with all statistics. */
#define T_1992 "1992-001,1992\xE2\x80\x93" "93,1992-08-15,1,Arsenal,Norwich City,Home,2,4,L,0,2,0,,,,,,,,,0,0,Alan Gunn,0,-2,2,0,22\r\n"
#define T_2005 "2005-010,2005\xE2\x80\x93" "06,2005-10-02,7,Chelsea,Liverpool,Home,4,1,W,3,2,1,15,6,8,3,10,12,7,4,2,0,Mike Riley,16,9,12,0,1\r\n"

static void write_file(const char *path, const char *header, const char *rows)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL)
    {
        printf("    cannot create %s\n", path);
        exit(2);
    }
    fputs(header, f);
    fputs(rows, f);
    fclose(f);
}

typedef struct { TeamMatch rows[8]; size_t n; size_t stop_after; } TeamSink;

static bool team_sink(const TeamMatch *r, void *context)
{
    TeamSink *s = context;
    if (s->n < 8)
        s->rows[s->n] = *r;
    s->n++;
    return s->stop_after == 0 || s->n < s->stop_after;
}

typedef struct { MatchEvent rows[8]; size_t n; } EventSink;

static bool event_sink(const MatchEvent *r, void *context)
{
    EventSink *s = context;
    if (s->n < 8)
        s->rows[s->n] = *r;
    s->n++;
    return true;
}

static int run_teams(const char *rows, TeamSink *s, TeamLoadReport *r, char *error, size_t size)
{
    write_file(TEAMS_TMP, TEAM_HEADER, rows);
    memset(s, 0, sizeof *s);
    return team_matches_stream(TEAMS_TMP, team_sink, s, r, error, size);
}

static int run_events(const char *rows, EventSink *s, EventLoadReport *r, char *error, size_t size)
{
    write_file(EVENTS_TMP, EVENT_HEADER, rows);
    memset(s, 0, sizeof *s);
    return match_events_stream(EVENTS_TMP, event_sink, s, r, error, size);
}

static void test_team_good_rows(void)
{
    TeamSink s;
    TeamLoadReport r;
    char error[300];

    CHECK(run_teams(T_1992 T_2005, &s, &r, error, sizeof error) == 0, "%s", error);
    CHECK(r.rows_read == 2 && r.delivered == 2 && r.invalid_rows == 0 && s.n == 2, "counts");

    const TeamMatch *a = &s.rows[0];
    CHECK(strcmp(a->match_id, "1992-001") == 0 && a->season_start == 1992 && a->game_no == 1, "ids");
    CHECK(strcmp(a->team, "Arsenal") == 0 && strcmp(a->opponent, "Norwich City") == 0 && a->is_home, "teams");
    CHECK(a->goals_for == 2 && a->goals_against == 4 && a->result == 'L' && a->points == 0, "score");
    CHECK(!a->has_detailed_stats && a->shots == TEAM_STAT_MISSING && a->corners_against == TEAM_STAT_MISSING,
          "1992 has no detailed statistics");
    CHECK(a->points_after_match == 0 && a->goal_diff_after_match == -2 && a->position_after_match == 22, "cumulative");

    const TeamMatch *b = &s.rows[1];
    CHECK(b->has_detailed_stats && b->shots == 15 && b->shots_against == 6 && b->shots_on_target == 8 &&
          b->shots_on_target_against == 3 && b->fouls == 10 && b->fouls_against == 12 &&
          b->corners == 7 && b->corners_against == 4, "2005 statistics");
    CHECK(b->yellow_cards == 2 && b->red_cards == 0 && b->result == 'W' && b->points == 3, "cards and result");
}

static void test_team_bad_rows(void)
{
    static const char *const BAD[] = {
        /* result says W but goals say L */
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,1,Arsenal,Norwich City,Home,2,4,W,0,2,0,,,,,,,,,0,0,A,0,-2,2,0,22\r\n",
        /* points wrong */
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,1,Arsenal,Norwich City,Home,2,4,L,3,2,0,,,,,,,,,0,0,A,0,-2,2,0,22\r\n",
        /* team == opponent */
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,1,Arsenal,Arsenal,Home,2,4,L,0,2,0,,,,,,,,,0,0,A,0,-2,2,0,22\r\n",
        /* bad venue */
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,1,Arsenal,Norwich City,Neutral,2,4,L,0,2,0,,,,,,,,,0,0,A,0,-2,2,0,22\r\n",
        /* negative goals */
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,1,Arsenal,Norwich City,Home,-2,4,L,0,2,0,,,,,,,,,0,0,A,0,-2,2,0,22\r\n",
        /* bad date */
        "1992-001,1992\xE2\x80\x93" "93,1992-13-15,1,Arsenal,Norwich City,Home,2,4,L,0,2,0,,,,,,,,,0,0,A,0,-2,2,0,22\r\n",
        /* only some detailed statistics */
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,1,Arsenal,Norwich City,Home,2,4,L,0,2,0,5,,,,,,,,0,0,A,0,-2,2,0,22\r\n",
        /* position 0 */
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,1,Arsenal,Norwich City,Home,2,4,L,0,2,0,,,,,,,,,0,0,A,0,-2,2,0,0\r\n",
        /* season label that does not parse */
        "1992-001,soon,1992-08-15,1,Arsenal,Norwich City,Home,2,4,L,0,2,0,,,,,,,,,0,0,A,0,-2,2,0,22\r\n",
    };

    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++)
    {
        TeamSink s;
        TeamLoadReport r;
        char error[300];
        char rows[1024];
        snprintf(rows, sizeof rows, "%s%s", BAD[i], T_2005);

        CHECK(run_teams(rows, &s, &r, error, sizeof error) == 0, "bad row %zu: %s", i, error);
        CHECK(r.rows_read == 2 && r.invalid_rows == 1 && r.delivered == 1 && s.n == 1,
              "bad row %zu: read %zu, invalid %zu, delivered %zu", i, r.rows_read, r.invalid_rows, r.delivered);
        CHECK(strstr(r.first_problem, "line 2") != NULL, "bad row %zu: problem is '%s'", i, r.first_problem);
    }
}

static void test_team_file_errors(void)
{
    TeamSink s;
    TeamLoadReport r;
    char error[300];

    CHECK(team_matches_stream("test_tmp_te_missing.csv", team_sink, &s, &r, error, sizeof error) == -1 && error[0],
          "missing file must fail with a message");
    CHECK(team_matches_stream(TEAMS_TMP, NULL, &s, &r, error, sizeof error) == -1, "no callback");

    /* a required column is missing */
    FILE *f = fopen(TEAMS_TMP, "wb");
    fputs("match_id,season\r\n1992-001,1992\xE2\x80\x93" "93\r\n", f);
    fclose(f);
    CHECK(team_matches_stream(TEAMS_TMP, team_sink, &s, &r, error, sizeof error) == -1 && strstr(error, "date") != NULL,
          "missing column must be named: '%s'", error);

    /* a line with the wrong number of fields */
    write_file(TEAMS_TMP, TEAM_HEADER, "1992-001,1992\xE2\x80\x93" "93,1992-08-15\r\n");
    CHECK(team_matches_stream(TEAMS_TMP, team_sink, &s, &r, error, sizeof error) == -1, "malformed line");

    /* callback stops the reading */
    memset(&s, 0, sizeof s);
    s.stop_after = 1;
    write_file(TEAMS_TMP, TEAM_HEADER, T_1992 T_2005);
    CHECK(team_matches_stream(TEAMS_TMP, team_sink, &s, &r, error, sizeof error) == 0 && r.stopped_early && s.n == 1,
          "stop after the first row");

    /* header only: no rows, no error */
    write_file(TEAMS_TMP, TEAM_HEADER, "");
    CHECK(run_teams("", &s, &r, error, sizeof error) == 0 && r.rows_read == 0 && s.n == 0, "empty file");
}

static void test_event_good_rows(void)
{
    EventSink s;
    EventLoadReport r;
    char error[300];

    const char *rows =
        "1992-001,28,Goal,Arsenal,9,Steve Bould,11,Nigel Winterburn\r\n"
        "1992-001,31,Yellow card,Norwich City,386,Mark Robins,,\r\n"
        "1992-001,45,Own goal,Arsenal,12,Some Player,,\r\n"
        "1992-001,60,Penalty goal,Norwich City,5,Penalty Taker,,\r\n"
        "1992-001,70,Second yellow card,Arsenal,9,Steve Bould,,\r\n"
        "1992-001,90,Red card,Arsenal,3,Defender,,\r\n";

    CHECK(run_events(rows, &s, &r, error, sizeof error) == 0, "%s", error);
    CHECK(r.rows_read == 6 && r.delivered == 6 && r.invalid_rows == 0 && s.n == 6, "counts");
    CHECK(s.rows[0].type == EVENT_GOAL && s.rows[0].minute == 28 && s.rows[0].player_id == 9 &&
          s.rows[0].has_assist && s.rows[0].assist_id == 11 && strcmp(s.rows[0].assist, "Nigel Winterburn") == 0,
          "goal with assist");
    CHECK(s.rows[1].type == EVENT_YELLOW_CARD && !s.rows[1].has_assist && strcmp(s.rows[1].team, "Norwich City") == 0,
          "yellow card");
    CHECK(s.rows[2].type == EVENT_OWN_GOAL && s.rows[3].type == EVENT_PENALTY_GOAL &&
          s.rows[4].type == EVENT_SECOND_YELLOW && s.rows[5].type == EVENT_RED_CARD, "types");
    CHECK(strcmp(event_type_name(EVENT_PENALTY_GOAL), "Penalty goal") == 0 &&
          strcmp(event_type_name(EVENT_SECOND_YELLOW), "Second yellow card") == 0, "type names");
}

static void test_event_bad_rows(void)
{
    static const char *const BAD[] = {
        "1992-001,28,Corner,Arsenal,9,Steve Bould,,\r\n",                        /* unknown type */
        "1992-001,-1,Goal,Arsenal,9,Steve Bould,,\r\n",                          /* minute < 0 */
        "1992-001,131,Goal,Arsenal,9,Steve Bould,,\r\n",                         /* minute > 130 */
        "1992-001,x,Goal,Arsenal,9,Steve Bould,,\r\n",                           /* minute not a number */
        "1992-001,28,Goal,Arsenal,,Steve Bould,,\r\n",                           /* no player id */
        "1992-001,28,Goal,Arsenal,9,,,\r\n",                                     /* no player name */
        "1992-001,28,Goal,,9,Steve Bould,,\r\n",                                 /* no team */
        "1992-001,28,Yellow card,Arsenal,9,Steve Bould,11,Nigel Winterburn\r\n", /* assist on a card */
        "1992-001,28,Goal,Arsenal,9,Steve Bould,11,\r\n",                        /* assist id without name */
        ",28,Goal,Arsenal,9,Steve Bould,,\r\n",                                  /* no match id */
    };
    const char *good = "1992-001,31,Yellow card,Norwich City,386,Mark Robins,,\r\n";

    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++)
    {
        EventSink s;
        EventLoadReport r;
        char error[300];
        char rows[512];
        snprintf(rows, sizeof rows, "%s%s", BAD[i], good);

        CHECK(run_events(rows, &s, &r, error, sizeof error) == 0, "bad row %zu: %s", i, error);
        CHECK(r.invalid_rows == 1 && r.delivered == 1 && s.n == 1 && s.rows[0].type == EVENT_YELLOW_CARD,
              "bad row %zu: invalid %zu, delivered %zu", i, r.invalid_rows, r.delivered);
    }
}

static void test_event_file_errors(void)
{
    EventSink s;
    EventLoadReport r;
    char error[300];

    CHECK(match_events_stream("test_tmp_te_missing.csv", event_sink, &s, &r, error, sizeof error) == -1 && error[0],
          "missing file");
    FILE *f = fopen(EVENTS_TMP, "wb");
    fputs("match_id,minute\r\n", f);
    fclose(f);
    CHECK(match_events_stream(EVENTS_TMP, event_sink, &s, &r, error, sizeof error) == -1 && strstr(error, "event") != NULL,
          "missing column named: '%s'", error);
    CHECK(run_events("", &s, &r, error, sizeof error) == 0 && r.rows_read == 0, "empty file");
    CHECK(event_type_name((EventType)99)[0] != '\0', "unknown type still has a name");
}

/* ------------------------------------------------------------------ */
/* Real files: cross-checks                                           */
/* ------------------------------------------------------------------ */

static bool file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;
    fclose(f);
    return true;
}

static const char *g_folder = "data/external/pl_history_dashboard";

typedef struct
{
    const MatchLookup *lookup;
    const HistoricalMatch *matches;
    int *rows_per_match;        /* team rows seen for each match */
    int *goals_per_match;       /* events that score, per match  */
    size_t unknown, disagree, no_stats_after_2000, stats_before_2000;
} Cross;

static bool team_cross(const TeamMatch *t, void *context)
{
    Cross *c = context;
    const HistoricalMatch *m = match_lookup_find(c->lookup, t->match_id);

    if (m == NULL)
    {
        c->unknown++;
        return true;
    }

    const char *home = t->is_home ? t->team : t->opponent;
    const char *away = t->is_home ? t->opponent : t->team;
    int for_goals = t->is_home ? m->home_goals : m->away_goals;
    int against = t->is_home ? m->away_goals : m->home_goals;

    if (strcmp(home, m->home_team) != 0 || strcmp(away, m->away_team) != 0 || t->goals_for != for_goals ||
        t->goals_against != against || strcmp(t->date, m->date) != 0 || t->season_start != m->season_start)
        c->disagree++;

    c->rows_per_match[m - c->matches]++;

    if (t->season_start >= 2000 && !t->has_detailed_stats)
        c->no_stats_after_2000++;
    if (t->season_start < 2000 && t->has_detailed_stats)
        c->stats_before_2000++;

    return true;
}

static bool event_cross(const MatchEvent *e, void *context)
{
    Cross *c = context;
    const HistoricalMatch *m = match_lookup_find(c->lookup, e->match_id);

    if (m == NULL)
        c->unknown++;
    else if (e->type == EVENT_GOAL || e->type == EVENT_PENALTY_GOAL || e->type == EVENT_OWN_GOAL)
        c->goals_per_match[m - c->matches]++;

    return true;
}

static void test_real_files(void)
{
    char matches_path[512], teams_path[512], events_path[512], error[300];
    snprintf(matches_path, sizeof matches_path, "%s/matches.csv", g_folder);
    snprintf(teams_path, sizeof teams_path, "%s/team_matches.csv", g_folder);
    snprintf(events_path, sizeof events_path, "%s/match_events.csv", g_folder);

    if (!file_exists(matches_path) || !file_exists(teams_path) || !file_exists(events_path))
    {
        printf("    skipped: real files not found in %s\n", g_folder);
        return;
    }

    HistoricalMatch *m = NULL;
    size_t n = 0;
    HistoricalLoadReport mr;
    CHECK(historical_load_matches(matches_path, &m, &n, &mr, error, sizeof error) == 0, "matches: %s", error);

    MatchLookup lookup;
    CHECK(match_lookup_build(&lookup, m, n) == 0, "lookup");

    Cross c = { &lookup, m, calloc(n, sizeof(int)), calloc(n, sizeof(int)), 0, 0, 0, 0 };
    CHECK(c.rows_per_match != NULL && c.goals_per_match != NULL, "memory");

    if (c.rows_per_match != NULL && c.goals_per_match != NULL)
    {
        TeamLoadReport tr;
        CHECK(team_matches_stream(teams_path, team_cross, &c, &tr, error, sizeof error) == 0, "teams: %s", error);
        CHECK(tr.invalid_rows == 0, "team rows: %zu invalid (%s)", tr.invalid_rows, tr.first_problem);
        CHECK(c.unknown == 0, "%zu team rows belong to no known match", c.unknown);
        CHECK(c.disagree == 0, "%zu team rows disagree with matches.csv", c.disagree);
        CHECK(c.no_stats_after_2000 == 0 && c.stats_before_2000 == 0, "detailed statistics should exist exactly from 2000-01");
        printf("    team_matches.csv: %zu rows\n", tr.delivered);

        size_t not_two = 0;
        for (size_t i = 0; i < n; i++)
            not_two += c.rows_per_match[i] != 2;
        CHECK(not_two == 0, "%zu matches do not have exactly two team rows", not_two);

        c.unknown = 0;
        EventLoadReport er;
        CHECK(match_events_stream(events_path, event_cross, &c, &er, error, sizeof error) == 0, "events: %s", error);
        CHECK(er.invalid_rows == 0, "event rows: %zu invalid (%s)", er.invalid_rows, er.first_problem);
        CHECK(c.unknown == 0, "%zu events belong to no known match", c.unknown);
        printf("    match_events.csv: %zu rows\n", er.delivered);

        /* Scoring events should add up to the final score for nearly every match. */
        size_t no_events = 0, differ = 0;
        for (size_t i = 0; i < n; i++)
        {
            int total = m[i].home_goals + m[i].away_goals;
            if (c.goals_per_match[i] == 0 && total > 0)
                no_events++;
            else if (c.goals_per_match[i] != total)
                differ++;
        }
        printf("    matches with goals but no events: %zu, scoring events differ from the score: %zu of %zu\n",
               no_events, differ, n);
        CHECK(no_events <= 200, "too many matches without events: %zu", no_events);
        CHECK(differ * 100 <= n, "scoring events differ from the score in %zu matches", differ);
    }

    free(c.rows_per_match);
    free(c.goals_per_match);
    match_lookup_free(&lookup);
    free(m);
}

static void cleanup(void)
{
    remove(TEAMS_TMP);
    remove(EVENTS_TMP);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        g_folder = argv[1];

    run_test("team rows: good rows",        test_team_good_rows);
    run_test("team rows: bad rows skipped", test_team_bad_rows);
    run_test("team rows: file errors",      test_team_file_errors);
    run_test("events: good rows",           test_event_good_rows);
    run_test("events: bad rows skipped",    test_event_bad_rows);
    run_test("events: file errors",         test_event_file_errors);
    run_test("real files: cross-checks",    test_real_files);

    cleanup();
    return test_summary();
}