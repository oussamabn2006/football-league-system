/*
 * Tests for historical_data.c (matches.csv) and player_match.c
 * (player_matches.csv).
 *
 * Most tests write small files in the real column layout into the current
 * folder (test_tmp_hist_*.csv) and remove them at the end.
 *
 * Usage:   test_historical [folder with the real files]
 *
 * If the folder (default data/external/pl_history_dashboard) holds matches.csv
 * and player_matches.csv, the real files are checked too: every row must load
 * and every player row must belong to a known match. If the files are not
 * there that one test is skipped. The real files are only read.
 *
 * Exit code: 0 = all checks passed, 1 = at least one failed.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "historical_data.h"
#include "player_match.h"
#include "test_util.h"

#define MATCHES_TMP "test_tmp_hist_matches.csv"
#define PLAYERS_TMP "test_tmp_hist_players.csv"

#define MATCH_HEADER \
    "match_id,season,date,home,away,home_goals,away_goals,result,ht_home_goals,ht_away_goals,referee," \
    "home_shots,away_shots,home_shots_on_target,away_shots_on_target,home_fouls,away_fouls," \
    "home_corners,away_corners,home_yellow,away_yellow,home_red,away_red," \
    "odds_home,odds_draw,odds_away,attendance,ground\r\n"

#define PLAYER_HEADER \
    "player_id,player,position,season,game_no,match_id,team,opponent,venue,minutes,started," \
    "goals,assists,own_goals,clean_sheet,yellow_cards,red_cards,expected_goals,expected_assists\r\n"

/* Three real-looking rows: no statistics (1992), full statistics, 1999–2000 label. */
#define ROW_1992 "1992-001,1992\xE2\x80\x93" "93,1992-08-15,Arsenal,Norwich City,2,4,A,2,0,Alan Gunn,,,,,,,,,0,1,0,0,,,,24030,Highbury\r\n"
#define ROW_2005 "2005-010,2005\xE2\x80\x93" "06,2005-10-02,Chelsea,Liverpool,4,1,H,2,1,Mike Riley,15,6,8,3,10,12,7,4,2,1,0,0,1.5,3.6,6.5,41890,Stamford Bridge\r\n"
#define ROW_1999 "1999-001,1999\xE2\x80\x93" "2000,1999-08-07,Arsenal,Leicester City,2,1,H,1,0,Rob Harris,14,9,7,3,13,17,9,3,1,2,0,0,1.4,4.2,7.0,38128,Highbury\r\n"

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL)
    {
        printf("    cannot create %s\n", path);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}

static void write_matches(const char *rows)
{
    char *text = malloc(strlen(MATCH_HEADER) + strlen(rows) + 1);
    if (text == NULL)
        exit(2);
    strcpy(text, MATCH_HEADER);
    strcat(text, rows);
    write_text(MATCHES_TMP, text);
    free(text);
}

static void write_players(const char *rows)
{
    char *text = malloc(strlen(PLAYER_HEADER) + strlen(rows) + 1);
    if (text == NULL)
        exit(2);
    strcpy(text, PLAYER_HEADER);
    strcat(text, rows);
    write_text(PLAYERS_TMP, text);
    free(text);
}

/* Loads the temporary matches file; the caller frees *m. */
static int load(HistoricalMatch **m, size_t *n, HistoricalLoadReport *r, char *error, size_t error_size)
{
    return historical_load_matches(MATCHES_TMP, m, n, r, error, error_size);
}

/* ------------------------------------------------------------------ */
/* Season labels                                                      */
/* ------------------------------------------------------------------ */

static void test_season_labels(void)
{
    int y = 0;

    CHECK(historical_parse_season("1992\xE2\x80\x93" "93", &y) && y == 1992, "1992–93");
    CHECK(historical_parse_season("1992-93", &y) && y == 1992, "ASCII hyphen");
    CHECK(historical_parse_season("1999\xE2\x80\x93" "2000", &y) && y == 1999, "1999–2000");
    CHECK(historical_parse_season("1999-00", &y) && y == 1999, "1999-00");
    CHECK(historical_parse_season("2025\xE2\x80\x93" "26", &y) && y == 2025, "2025–26");
    CHECK(historical_parse_season("2099\xE2\x80\x93" "2100", &y) && y == 2099, "2099–2100");

    CHECK(!historical_parse_season("1992\xE2\x80\x93" "94", &y), "wrong end year");
    CHECK(!historical_parse_season("1992\xE2\x80\x93" "2001", &y), "wrong long end year");
    CHECK(!historical_parse_season("1992", &y), "no end year");
    CHECK(!historical_parse_season("1992-9", &y), "one-digit end year");
    CHECK(!historical_parse_season("1992-993", &y), "three-digit end year");
    CHECK(!historical_parse_season("92-93", &y), "two-digit start year");
    CHECK(!historical_parse_season("1992\xE2\x80\x94" "93", &y), "em dash");
    CHECK(!historical_parse_season("abcd-ef", &y) && !historical_parse_season("", &y) &&
          !historical_parse_season(NULL, &y), "garbage");
    CHECK(!historical_parse_season("1992-93x", &y), "text after the label");
    CHECK(!historical_parse_season("1700-01", &y), "year too early");
}

/* ------------------------------------------------------------------ */
/* Matches                                                            */
/* ------------------------------------------------------------------ */

static void test_load_good_rows(void)
{
    /* Written out of order on purpose. */
    write_matches(ROW_2005 ROW_1992 ROW_1999);

    HistoricalMatch *m = NULL;
    size_t n = 0;
    HistoricalLoadReport r;
    char error[200];

    CHECK(load(&m, &n, &r, error, sizeof error) == 0, "load failed: %s", error);
    CHECK(n == 3 && r.rows_read == 3 && r.loaded == 3 && r.invalid_rows == 0 && r.duplicate_ids == 0,
          "report: read %zu loaded %zu invalid %zu dup %zu", r.rows_read, r.loaded, r.invalid_rows, r.duplicate_ids);

    if (m != NULL && n == 3)
    {
        CHECK(strcmp(m[0].match_id, "1992-001") == 0 && strcmp(m[1].match_id, "1999-001") == 0 &&
              strcmp(m[2].match_id, "2005-010") == 0, "not in date order");

        /* 1992: no statistics, no odds. */
        CHECK(m[0].season_start == 1992 && strcmp(m[0].date, "1992-08-15") == 0, "1992 season/date");
        CHECK(strcmp(m[0].home_team, "Arsenal") == 0 && strcmp(m[0].away_team, "Norwich City") == 0, "teams");
        CHECK(m[0].home_goals == 2 && m[0].away_goals == 4 && m[0].result == 'A', "score and result");
        CHECK(m[0].ht_home_goals == 2 && m[0].ht_away_goals == 0, "half-time");
        CHECK(m[0].home_shots == HIST_MISSING && m[0].away_corners == HIST_MISSING &&
              m[0].home_fouls == HIST_MISSING && m[0].home_shots_on_target == HIST_MISSING,
              "missing statistics must be HIST_MISSING");
        CHECK(m[0].home_yellow == 0 && m[0].away_yellow == 1 && m[0].home_red == 0, "cards");
        CHECK(!m[0].has_odds, "no odds in 1992");
        CHECK(m[0].attendance == 24030 && strcmp(m[0].referee, "Alan Gunn") == 0 &&
              strcmp(m[0].ground, "Highbury") == 0, "attendance, referee, ground");

        /* 1999–2000 label. */
        CHECK(m[1].season_start == 1999, "1999–2000 season");

        /* 2005: everything present. */
        CHECK(m[2].home_shots == 15 && m[2].away_shots == 6 && m[2].home_shots_on_target == 8 &&
              m[2].away_shots_on_target == 3 && m[2].home_fouls == 10 && m[2].away_fouls == 12 &&
              m[2].home_corners == 7 && m[2].away_corners == 4, "statistics");
        CHECK(m[2].home_yellow == 2 && m[2].away_yellow == 1, "yellow cards");
        CHECK(m[2].has_odds && m[2].odds_home > 1.49 && m[2].odds_home < 1.51 &&
              m[2].odds_draw > 3.59 && m[2].odds_away > 6.49, "odds");
    }

    free(m);
}

static void test_columns_in_other_order(void)
{
    /* Same data, only a few columns, in another order, plus an unknown one. */
    write_text(MATCHES_TMP, "x\r\n");   /* just to make sure the old file is replaced */

    /* All required columns must still be present, so build the header reversed. */
    const char *names[] = { "match_id", "season", "date", "home", "away", "home_goals", "away_goals", "result",
        "ht_home_goals", "ht_away_goals", "referee", "home_shots", "away_shots", "home_shots_on_target",
        "away_shots_on_target", "home_fouls", "away_fouls", "home_corners", "away_corners", "home_yellow",
        "away_yellow", "home_red", "away_red", "odds_home", "odds_draw", "odds_away", "attendance", "ground" };
    const char *values[] = { "1992-001", "1992-93", "1992-08-15", "Arsenal", "Norwich City", "2", "4", "A",
        "2", "0", "Alan Gunn", "", "", "", "", "", "", "", "", "0", "1", "0", "0", "", "", "", "24030", "Highbury" };
    size_t n_cols = sizeof names / sizeof names[0];

    char header[2048] = "";
    char row[2048] = "";
    for (size_t i = n_cols; i > 0; i--)
    {
        strcat(header, names[i - 1]);
        strcat(header, ",");
        strcat(row, values[i - 1]);
        strcat(row, ",");
    }
    strcat(header, "extra_column\n");
    strcat(row, "whatever\n");

    char text[4200];
    snprintf(text, sizeof text, "%s%s", header, row);
    write_text(MATCHES_TMP, text);

    HistoricalMatch *m = NULL;
    size_t n = 0;
    char error[200];
    CHECK(load(&m, &n, NULL, error, sizeof error) == 0 && n == 1, "load failed: %s", error);
    CHECK(m != NULL && strcmp(m[0].home_team, "Arsenal") == 0 && m[0].away_goals == 4 &&
          m[0].attendance == 24030, "values read through the column names");
    free(m);
}

/* One bad row among good ones: the bad row is dropped, the others load. */
static void expect_row_dropped(const char *row, const char *what)
{
    write_matches(ROW_1992 "" ROW_2005);

    char text[4096];
    snprintf(text, sizeof text, "%s%s%s%s", MATCH_HEADER, ROW_1992, row, ROW_2005);
    write_text(MATCHES_TMP, text);

    HistoricalMatch *m = NULL;
    size_t n = 0;
    HistoricalLoadReport r;
    char error[200];

    CHECK(load(&m, &n, &r, error, sizeof error) == 0, "%s: the whole file failed: %s", what, error);
    CHECK(n == 2 && r.invalid_rows == 1 && r.rows_read == 3, "%s: loaded %zu, invalid %zu", what, n, r.invalid_rows);
    CHECK(strstr(r.first_problem, "line 3") != NULL, "%s: first_problem '%s'", what, r.first_problem);
    free(m);
}

static void test_bad_rows_are_dropped(void)
{
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-02-30,A,B,1,0,H,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "impossible date");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993/08/15,A,B,1,0,H,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "date format");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,1,0,A,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "result disagrees with goals");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,1,0,HH,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "result with two letters");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,-1,0,A,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "negative goals");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,x,0,A,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "goals not a number");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,,0,A,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "goals missing");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,A,1,0,H,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "a team plays itself");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,,B,1,0,H,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "empty team");
    expect_row_dropped(",1993\xE2\x80\x93" "94,1993-08-15,A,B,1,0,H,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "empty match_id");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "95,1993-08-15,A,B,1,0,H,,,,,,,,,,,,0,0,0,0,,,,,\r\n", "season label");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,1,0,H,,,,,,,,,,,,0,0,0,0,2.0,3.0,,,\r\n", "only some odds");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,1,0,H,,,,,,,,,,,,0,0,0,0,0.9,3.0,4.0,,\r\n", "odds not above 1");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,1,0,H,,,,,,,,,,,,0,0,0,0,a,b,c,,\r\n", "odds not numbers");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,1,0,H,,,,,,,,,,,,x,0,0,0,,,,,\r\n", "card count not a number");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,1,0,H,,,,,,,,,,,,0,0,0,0,,,,-5,\r\n", "negative attendance");
    expect_row_dropped("X-001,1993\xE2\x80\x93" "94,1993-08-15,A,B,1,0,H,,,xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,,,,,,,,,0,0,0,0,,,,,\r\n", "referee too long");
}

static void test_duplicates_and_order(void)
{
    /* The same id twice (the first one must be kept), plus a third copy. */
    char text[8192];
    snprintf(text, sizeof text, "%s%s%s%s%s", MATCH_HEADER,
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,Arsenal,Norwich City,2,4,A,,,,,,,,,,,,0,0,0,0,,,,,\r\n",
        ROW_2005,
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,Arsenal,Norwich City,9,0,H,,,,,,,,,,,,0,0,0,0,,,,,\r\n",
        "1992-001,1992\xE2\x80\x93" "93,1992-08-15,Arsenal,Norwich City,7,0,H,,,,,,,,,,,,0,0,0,0,,,,,\r\n");
    write_text(MATCHES_TMP, text);

    HistoricalMatch *m = NULL;
    size_t n = 0;
    HistoricalLoadReport r;
    char error[200];

    CHECK(load(&m, &n, &r, error, sizeof error) == 0, "load failed: %s", error);
    CHECK(n == 2 && r.duplicate_ids == 2 && r.rows_read == 4, "loaded %zu, duplicates %zu", n, r.duplicate_ids);
    CHECK(m != NULL && m[0].home_goals == 2 && m[0].away_goals == 4, "the FIRST copy must be kept");
    free(m);

    /* Same date: ordered by match_id. */
    snprintf(text, sizeof text, "%s%s%s", MATCH_HEADER,
        "1995-020,1995\xE2\x80\x93" "96,1995-08-19,C,D,1,1,D,,,,,,,,,,,,0,0,0,0,,,,,\r\n",
        "1995-003,1995\xE2\x80\x93" "96,1995-08-19,A,B,1,1,D,,,,,,,,,,,,0,0,0,0,,,,,\r\n");
    write_text(MATCHES_TMP, text);
    CHECK(load(&m, &n, &r, error, sizeof error) == 0 && n == 2 &&
          strcmp(m[0].match_id, "1995-003") == 0, "same-day order by id");
    free(m);
}

static void test_file_level_errors(void)
{
    HistoricalMatch *m = (HistoricalMatch *)&m;     /* garbage: must be reset */
    size_t n = 99;
    HistoricalLoadReport r;
    char error[200];

    CHECK(historical_load_matches("test_tmp_nothing_here.csv", &m, &n, &r, error, sizeof error) != 0,
          "missing file accepted");
    CHECK(m == NULL && n == 0, "outputs not reset after a failure");

    /* A required column is missing. */
    write_text(MATCHES_TMP, "match_id,season,date\r\n1992-001,1992-93,1992-08-15\r\n");
    CHECK(load(&m, &n, &r, error, sizeof error) != 0, "file without the required columns accepted");
    CHECK(strstr(error, "missing") != NULL, "message: '%s'", error);
    CHECK(m == NULL && n == 0, "outputs not empty");

    /* A line with the wrong number of fields: the whole file is refused. */
    write_matches(ROW_1992 "1992-002,1992-93,1992-08-15,Chelsea\r\n" ROW_2005);
    CHECK(load(&m, &n, &r, error, sizeof error) != 0, "a malformed line was accepted");
    CHECK(strstr(error, "line 3") != NULL, "message must give the line: '%s'", error);
    CHECK(m == NULL && n == 0, "outputs not empty after a malformed line");

    /* Header only: success with no matches. */
    write_matches("");
    CHECK(load(&m, &n, &r, error, sizeof error) == 0 && m == NULL && n == 0 && r.rows_read == 0,
          "header-only file");

    CHECK(historical_load_matches(MATCHES_TMP, NULL, &n, &r, error, sizeof error) != 0, "NULL matches_out");
    CHECK(historical_load_matches(MATCHES_TMP, &m, NULL, &r, error, sizeof error) != 0, "NULL count_out");
    CHECK(historical_load_matches(NULL, &m, &n, &r, error, sizeof error) != 0, "NULL path");
    write_matches(ROW_1992);
    CHECK(historical_load_matches(MATCHES_TMP, &m, &n, NULL, NULL, 0) == 0 && n == 1, "no report, no error buffer");
    free(m);
}

static void test_conversion_and_lookup(void)
{
    write_matches(ROW_2005 ROW_1992 ROW_1999);

    HistoricalMatch *h = NULL;
    size_t n = 0;
    char error[200];
    CHECK(load(&h, &n, NULL, error, sizeof error) == 0 && n == 3, "load failed: %s", error);
    if (h == NULL || n != 3)
        return;

    /* Conversion to the Match of the application. */
    Match one;
    historical_to_match(&h[2], &one);
    CHECK(strcmp(one.game_id, "2005-010") == 0 && one.season == 2005 && strcmp(one.date, "2005-10-02") == 0 &&
          strcmp(one.home_team, "Chelsea") == 0 && strcmp(one.away_team, "Liverpool") == 0 &&
          one.home_score == 4 && one.away_score == 1 && one.has_score && strcmp(one.status, "final") == 0 &&
          one.start_time[0] == '\0', "converted match");

    Match *all = NULL;
    size_t all_count = 99;
    CHECK(historical_to_matches(h, n, &all, &all_count) == 0 && all_count == 3 && all != NULL, "convert list");
    CHECK(all != NULL && strcmp(all[0].game_id, "1992-001") == 0 && all[0].away_score == 4, "converted list order");
    free(all);
    CHECK(historical_to_matches(h, 0, &all, &all_count) == 0 && all == NULL && all_count == 0, "empty list");
    CHECK(historical_to_matches(NULL, 1, &all, &all_count) != 0, "NULL list with a count");
    CHECK(historical_to_matches(h, n, NULL, &all_count) != 0, "NULL output");

    /* Lookup by match_id. */
    MatchLookup lookup;
    CHECK(match_lookup_build(&lookup, h, n) == 0, "build");
    const HistoricalMatch *found = match_lookup_find(&lookup, "1999-001");
    CHECK(found != NULL && found == &h[1], "find an existing id");
    CHECK(match_lookup_find(&lookup, "2005-010") == &h[2] && match_lookup_find(&lookup, "1992-001") == &h[0],
          "find first and last");
    CHECK(match_lookup_find(&lookup, "1999-002") == NULL && match_lookup_find(&lookup, "") == NULL &&
          match_lookup_find(&lookup, NULL) == NULL && match_lookup_find(NULL, "1999-001") == NULL,
          "unknown id, empty id, NULLs");
    match_lookup_free(&lookup);
    CHECK(lookup.sorted == NULL && lookup.count == 0, "free resets the lookup");
    match_lookup_free(&lookup);        /* twice is fine */
    match_lookup_free(NULL);

    CHECK(match_lookup_build(&lookup, h, 0) == 0 && match_lookup_find(&lookup, "1999-001") == NULL,
          "empty lookup");
    match_lookup_free(&lookup);
    CHECK(match_lookup_build(NULL, h, n) != 0, "NULL lookup");

    free(h);
}

/* ------------------------------------------------------------------ */
/* Players                                                            */
/* ------------------------------------------------------------------ */

typedef struct
{
    size_t seen;
    size_t stop_after;                 /* 0 = never */
    PlayerMatch first;
    PlayerMatch last;
} Collector;

static bool collect(const PlayerMatch *p, void *context)
{
    Collector *c = context;
    if (c->seen == 0)
        c->first = *p;
    c->last = *p;
    c->seen++;
    return c->stop_after == 0 || c->seen < c->stop_after;
}

#define P_GOOD_HOME "1957,Steve Bould,D,1992\xE2\x80\x93" "93,1,1992-001,Arsenal,Norwich City,Home,90,1,1,0,0,0,0,0,,\r\n"
#define P_GOOD_AWAY "386,Mark Robins,F,1992\xE2\x80\x93" "93,1,1992-001,Norwich City,Arsenal,Away,67,1,0,0,1,0,1,0,,\r\n"
#define P_XG "9001,Bukayo Saka,M,2023\xE2\x80\x93" "24,5,2023-010,Arsenal,Spurs,Home,81,1,1,1,0,0,0,0,0.45,0.31\r\n"

static int stream(Collector *c, PlayerLoadReport *r, char *error, size_t error_size)
{
    return player_matches_stream(PLAYERS_TMP, collect, c, r, error, error_size);
}

static void test_players_good_rows(void)
{
    write_players(P_GOOD_HOME P_GOOD_AWAY P_XG
        "5,No Position,,1992\xE2\x80\x93" "93,2,1992-002,Arsenal,Chelsea,Home,0,0,0,0,0,0,0,0,,\r\n"
        "6,Sub Player,S,1992\xE2\x80\x93" "93,2,1992-002,Arsenal,Chelsea,Home,12,0,0,0,0,0,0,0,,\r\n");

    Collector c;
    memset(&c, 0, sizeof c);
    PlayerLoadReport r;
    char error[200];

    CHECK(stream(&c, &r, error, sizeof error) == 0, "stream failed: %s", error);
    CHECK(c.seen == 5 && r.rows_read == 5 && r.delivered == 5 && r.invalid_rows == 0 && !r.stopped_early,
          "seen %zu, delivered %zu, invalid %zu", c.seen, r.delivered, r.invalid_rows);

    const PlayerMatch *p = &c.first;
    CHECK(p->player_id == 1957 && strcmp(p->name, "Steve Bould") == 0 && p->position == 'D', "player");
    CHECK(p->season_start == 1992 && p->game_no == 1 && strcmp(p->match_id, "1992-001") == 0, "season, game, match");
    CHECK(strcmp(p->team, "Arsenal") == 0 && strcmp(p->opponent, "Norwich City") == 0 && p->is_home, "team and venue");
    CHECK(p->minutes == 90 && p->started && p->goals == 1 && p->assists == 0 && p->own_goals == 0 &&
          !p->clean_sheet && p->yellow_cards == 0 && p->red_cards == 0, "match numbers");
    CHECK(!p->has_xg && !p->has_xa && p->expected_goals == PLAYER_MISSING_XG, "no xG before 2022");

    CHECK(c.last.position == 'S' && c.last.minutes == 12 && !c.last.started, "last row (substitute)");
}

static void test_players_bad_rows(void)
{
    struct { const char *row; const char *what; } cases[] = {
        { "x,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,90,1,0,0,0,0,0,0,,\r\n",              "player_id not a number" },
        { "0,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,90,1,0,0,0,0,0,0,,\r\n",              "player_id zero" },
        { "7,,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,90,1,0,0,0,0,0,0,,\r\n",                  "empty name" },
        { "7,Name,Q,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,90,1,0,0,0,0,0,0,,\r\n",              "unknown position" },
        { "7,Name,D,1992\xE2\x80\x93" "95,1,1992-001,A,B,Home,90,1,0,0,0,0,0,0,,\r\n",              "bad season" },
        { "7,Name,D,1992\xE2\x80\x93" "93,x,1992-001,A,B,Home,90,1,0,0,0,0,0,0,,\r\n",              "bad game_no" },
        { "7,Name,D,1992\xE2\x80\x93" "93,1,,A,B,Home,90,1,0,0,0,0,0,0,,\r\n",                      "empty match_id" },
        { "7,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,A,Home,90,1,0,0,0,0,0,0,,\r\n",              "team equals opponent" },
        { "7,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Neutral,90,1,0,0,0,0,0,0,,\r\n",           "venue" },
        { "7,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,200,1,0,0,0,0,0,0,,\r\n",             "minutes above 150" },
        { "7,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,-1,1,0,0,0,0,0,0,,\r\n",              "negative minutes" },
        { "7,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,90,2,0,0,0,0,0,0,,\r\n",              "started = 2" },
        { "7,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,90,1,-1,0,0,0,0,0,,\r\n",             "negative goals" },
        { "7,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,90,1,0,0,0,5,0,0,,\r\n",              "clean_sheet = 5" },
        { "7,Name,D,1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,90,1,0,0,0,0,x,0,,\r\n",              "yellow cards not a number" },
        { "7,Name,D,2023\xE2\x80\x93" "24,1,2023-001,A,B,Home,90,1,0,0,0,0,0,0,-0.5,0.1\r\n",       "negative xG" },
        { "7,Name,D,2023\xE2\x80\x93" "24,1,2023-001,A,B,Home,90,1,0,0,0,0,0,0,abc,0.1\r\n",        "xG not a number" },
        { "7,Aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,D,"
          "1992\xE2\x80\x93" "93,1,1992-001,A,B,Home,90,1,0,0,0,0,0,0,,\r\n",                          "name too long" },
    };

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
    {
        char text[2048];
        snprintf(text, sizeof text, "%s%s%s%s", PLAYER_HEADER, P_GOOD_HOME, cases[i].row, P_GOOD_AWAY);
        write_text(PLAYERS_TMP, text);

        Collector c;
        memset(&c, 0, sizeof c);
        PlayerLoadReport r;
        char error[200];

        CHECK(stream(&c, &r, error, sizeof error) == 0, "%s: the whole file failed: %s", cases[i].what, error);
        CHECK(c.seen == 2 && r.invalid_rows == 1 && r.rows_read == 3,
              "%s: seen %zu, invalid %zu", cases[i].what, c.seen, r.invalid_rows);
        CHECK(strstr(r.first_problem, "line 3") != NULL, "%s: first_problem '%s'", cases[i].what, r.first_problem);
    }
}

static void test_players_stop_and_errors(void)
{
    write_players(P_GOOD_HOME P_GOOD_AWAY P_XG);

    Collector c;
    memset(&c, 0, sizeof c);
    c.stop_after = 2;
    PlayerLoadReport r;
    char error[200];

    CHECK(stream(&c, &r, error, sizeof error) == 0, "stream failed");
    CHECK(c.seen == 2 && r.stopped_early && r.delivered == 2, "stopped after %zu rows", c.seen);

    /* xG rows carry the numbers. */
    memset(&c, 0, sizeof c);
    CHECK(stream(&c, &r, error, sizeof error) == 0 && c.seen == 3, "full read");
    CHECK(c.last.has_xg && c.last.has_xa && c.last.expected_goals > 0.44 && c.last.expected_goals < 0.46 &&
          c.last.expected_assists > 0.30 && c.last.expected_assists < 0.32, "xG and xA");
    /* A file that starts with the away player. */
    write_players(P_GOOD_AWAY P_XG);
    memset(&c, 0, sizeof c);
    CHECK(stream(&c, &r, error, sizeof error) == 0 && c.seen == 2, "second read");
    CHECK(c.first.position == 'F' && !c.first.is_home && !c.first.clean_sheet &&
          c.first.goals == 0 && c.first.assists == 0 && c.first.own_goals == 1 &&
          c.first.yellow_cards == 1 && c.first.red_cards == 0 && c.first.minutes == 67,
          "away row details");

    /* File-level errors. */
    CHECK(player_matches_stream("test_tmp_nothing_here.csv", collect, &c, &r, error, sizeof error) != 0, "missing file");
    CHECK(player_matches_stream(PLAYERS_TMP, NULL, &c, &r, error, sizeof error) != 0, "NULL callback");
    CHECK(player_matches_stream(NULL, collect, &c, &r, error, sizeof error) != 0, "NULL path");

    write_text(PLAYERS_TMP, "player_id,player\r\n1,x\r\n");
    CHECK(stream(&c, &r, error, sizeof error) != 0 && strstr(error, "missing") != NULL,
          "missing columns: '%s'", error);

    write_players(P_GOOD_HOME "1,Short\r\n" P_GOOD_AWAY);
    memset(&c, 0, sizeof c);
    CHECK(stream(&c, &r, error, sizeof error) != 0 && strstr(error, "line 3") != NULL,
          "malformed line: '%s'", error);
    CHECK(c.seen == 1, "rows before the malformed line were delivered (%zu)", c.seen);

    write_players("");
    memset(&c, 0, sizeof c);
    CHECK(stream(&c, &r, error, sizeof error) == 0 && c.seen == 0, "header-only file");
    CHECK(player_matches_stream(PLAYERS_TMP, collect, &c, NULL, NULL, 0) == 0, "no report, no error buffer");
}

/* ------------------------------------------------------------------ */
/* Linking players to matches                                         */
/* ------------------------------------------------------------------ */

typedef struct
{
    const MatchLookup *lookup;
    const HistoricalMatch *base;
    size_t unknown_match;
    size_t wrong_teams;
    size_t wrong_season;
    int *home_sum;
    int *away_sum;
} Linker;

static bool link_row(const PlayerMatch *p, void *context)
{
    Linker *l = context;
    const HistoricalMatch *m = match_lookup_find(l->lookup, p->match_id);

    if (m == NULL)
    {
        l->unknown_match++;
        return true;
    }

    const char *home = p->is_home ? p->team : p->opponent;
    const char *away = p->is_home ? p->opponent : p->team;

    if (strcmp(home, m->home_team) != 0 || strcmp(away, m->away_team) != 0)
        l->wrong_teams++;

    if (p->season_start != m->season_start)
        l->wrong_season++;

    /* Goals of a player count for his team; own goals for the opponent. */
    size_t at = (size_t)(m - l->base);

    if (p->is_home)
    {
        l->home_sum[at] += p->goals;
        l->away_sum[at] += p->own_goals;
    }
    else
    {
        l->away_sum[at] += p->goals;
        l->home_sum[at] += p->own_goals;
    }

    return true;
}

static void test_linking_small(void)
{
    write_matches(ROW_1992);      /* Arsenal 2 - 4 Norwich City */
    write_players(
        "1957,Steve Bould,D,1992\xE2\x80\x93" "93,1,1992-001,Arsenal,Norwich City,Home,90,1,2,0,0,0,0,0,,\r\n"
        "386,Mark Robins,F,1992\xE2\x80\x93" "93,1,1992-001,Norwich City,Arsenal,Away,67,1,3,0,0,0,0,0,,\r\n"
        "387,Own Goaler,D,1992\xE2\x80\x93" "93,1,1992-001,Arsenal,Norwich City,Home,90,1,0,0,1,0,0,0,,\r\n"
        "99,Ghost,M,1992\xE2\x80\x93" "93,1,1992-999,Arsenal,Spurs,Home,90,1,0,0,0,0,0,0,,\r\n");

    HistoricalMatch *m = NULL;
    size_t n = 0;
    char error[200];
    CHECK(load(&m, &n, NULL, error, sizeof error) == 0 && n == 1, "load failed: %s", error);

    MatchLookup lookup;
    CHECK(match_lookup_build(&lookup, m, n) == 0, "build");

    int home_sum[1] = { 0 }, away_sum[1] = { 0 };
    Linker l = { &lookup, m, 0, 0, 0, home_sum, away_sum };
    CHECK(player_matches_stream(PLAYERS_TMP, link_row, &l, NULL, error, sizeof error) == 0, "stream failed");

    CHECK(l.unknown_match == 1, "the unknown match id must be detected (%zu)", l.unknown_match);
    CHECK(l.wrong_teams == 0 && l.wrong_season == 0, "teams/season agree with the match");
    CHECK(home_sum[0] == 2 && away_sum[0] == 4 + 0, "player goals add up to the score: %d - %d", home_sum[0], away_sum[0]);

    match_lookup_free(&lookup);
    free(m);
}

/* ------------------------------------------------------------------ */
/* The real files (optional)                                          */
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

static void test_real_files(void)
{
    char matches_path[512], players_path[512];
    snprintf(matches_path, sizeof matches_path, "%s/matches.csv", g_folder);
    snprintf(players_path, sizeof players_path, "%s/player_matches.csv", g_folder);

    if (!file_exists(matches_path) || !file_exists(players_path))
    {
        printf("    skipped: %s or %s not found\n", matches_path, players_path);
        return;
    }

    HistoricalMatch *m = NULL;
    size_t n = 0;
    HistoricalLoadReport r;
    char error[300];

    CHECK(historical_load_matches(matches_path, &m, &n, &r, error, sizeof error) == 0, "matches: %s", error);
    CHECK(n > 0 && r.invalid_rows == 0 && r.duplicate_ids == 0 && r.loaded == r.rows_read,
          "matches: read %zu, loaded %zu, invalid %zu (%s)", r.rows_read, r.loaded, r.invalid_rows, r.first_problem);
    printf("    matches.csv: %zu matches\n", n);

    size_t home = 0, draw = 0, away = 0;
    bool sorted = true;
    for (size_t i = 0; i < n; i++)
    {
        home += m[i].result == 'H';
        draw += m[i].result == 'D';
        away += m[i].result == 'A';
        if (i > 0 && strcmp(m[i - 1].date, m[i].date) > 0)
            sorted = false;
    }
    CHECK(home + draw + away == n, "every match has a result");
    CHECK(sorted, "matches are not in chronological order");
    CHECK(home > draw && home > away, "home wins should be the most frequent result");
    printf("    results: %zu home, %zu draws, %zu away\n", home, draw, away);

    /* Every match has a conversion that the existing pipeline accepts. */
    Match *converted = NULL;
    size_t converted_count = 0;
    CHECK(historical_to_matches(m, n, &converted, &converted_count) == 0 && converted_count == n, "conversion");
    free(converted);

    /* Players: every row valid, linked to a known match, consistent teams. */
    MatchLookup lookup;
    CHECK(match_lookup_build(&lookup, m, n) == 0, "lookup");

    int *home_sum = calloc(n, sizeof *home_sum);
    int *away_sum = calloc(n, sizeof *away_sum);
    CHECK(home_sum != NULL && away_sum != NULL, "memory");

    if (home_sum != NULL && away_sum != NULL)
    {
        Linker l = { &lookup, m, 0, 0, 0, home_sum, away_sum };
        PlayerLoadReport pr;

        CHECK(player_matches_stream(players_path, link_row, &l, &pr, error, sizeof error) == 0, "players: %s", error);
        CHECK(pr.invalid_rows == 0, "players: %zu invalid rows (%s)", pr.invalid_rows, pr.first_problem);
        CHECK(l.unknown_match == 0, "%zu player rows belong to no known match", l.unknown_match);
        CHECK(l.wrong_teams == 0, "%zu player rows disagree with their match about the teams", l.wrong_teams);
        CHECK(l.wrong_season == 0, "%zu player rows disagree with their match about the season", l.wrong_season);
        printf("    player_matches.csv: %zu rows\n", pr.delivered);

        /* Goals by players (+ own goals) must reproduce the score almost always. */
        size_t sides = 0, differ = 0;
        for (size_t i = 0; i < n; i++)
        {
            sides += 2;
            differ += (home_sum[i] != m[i].home_goals);
            differ += (away_sum[i] != m[i].away_goals);
        }
        CHECK(differ * 1000 <= sides, "player goals differ from the score for %zu of %zu team-matches", differ, sides);
        printf("    player goals differ from the score in %zu of %zu team-matches\n", differ, sides);
    }

    free(home_sum);
    free(away_sum);
    match_lookup_free(&lookup);
    free(m);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        g_folder = argv[1];

    run_test("season labels",                         test_season_labels);
    run_test("matches: good rows",                    test_load_good_rows);
    run_test("matches: columns found by name",        test_columns_in_other_order);
    run_test("matches: bad rows are dropped",         test_bad_rows_are_dropped);
    run_test("matches: duplicates and order",         test_duplicates_and_order);
    run_test("matches: file-level errors",            test_file_level_errors);
    run_test("matches: conversion and lookup",        test_conversion_and_lookup);
    run_test("players: good rows",                    test_players_good_rows);
    run_test("players: bad rows are skipped",         test_players_bad_rows);
    run_test("players: stopping and errors",          test_players_stop_and_errors);
    run_test("players: linked to their match",        test_linking_small);
    run_test("real files",                            test_real_files);

    remove(MATCHES_TMP);
    remove(PLAYERS_TMP);
    return test_summary();
}