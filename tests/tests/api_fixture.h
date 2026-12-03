/*
 * Synthetic data for the Stage 7 tests and for the demo data tool: a made-up league (eight teams plus a
 * promoted club with two matches), seasons 2009-2021 as season files matches_epl_<year>.csv, and a frozen
 * model fitted by the Stage 5 code on the finished matches of seasons <= 2020.
 * Season 2021 is "in progress": its first six rounds are finished, the rest are scheduled.
 *
 * Nothing here is real data. No real file, no real frozen model, no match of a real 2021+ season is opened.
 */
#ifndef API_FIXTURE_H
#define API_FIXTURE_H

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define FIXTURE_MKDIR(path) _mkdir(path)
#else
#include <sys/stat.h>
#define FIXTURE_MKDIR(path) mkdir(path, 0777)
#endif

#include "feature_builder.h"
#include "feature_builder_v2.h"
#include "historical_data.h"
#include "match.h"
#include "match_storage.h"
#include "ml2_pipeline.h"
#include "stage4.h"
#include "stage5.h"

#define FIX_TEAMS 8
#define FIX_FIRST 2009
#define FIX_LAST 2021
#define FIX_FROZEN_LAST 2020
#define FIX_FINISHED_ROUNDS_2021 6

static unsigned fix_state;
static Match *fix_matches;
static size_t fix_count, fix_capacity;

static double fix_uniform(void)
{
    fix_state = fix_state * 1664525u + 1013904223u;
    return ((double)(fix_state >> 8) + 0.5) / 16777216.0;
}

static double fix_normal(void)
{
    double s = 0.0;

    for (int i = 0; i < 12; i++)
        s += fix_uniform();

    return s - 6.0;
}

static const char *const FIX_TEAM[FIX_TEAMS] = { "Alpha FC", "Bravo FC", "Charlie FC", "Delta FC", "Echo FC", "Foxtrot FC", "Golf FC", "Hotel FC" };
static const double FIX_STRENGTH[FIX_TEAMS] = { 2.4, 1.6, 0.8, 0.3, -0.3, -0.8, -1.6, -2.4 };

static void fix_add(int season, const char *date, const char *home, const char *away, bool played, int hg, int ag)
{
    Match m;

    if (fix_count == fix_capacity)
    {
        fix_capacity = fix_capacity ? fix_capacity * 2 : 1024;
        fix_matches = realloc(fix_matches, fix_capacity * sizeof *fix_matches);
    }

    memset(&m, 0, sizeof m);
    snprintf(m.game_id, sizeof m.game_id, "fx%05zu", fix_count);
    m.season = season;
    snprintf(m.date, sizeof m.date, "%s", date);
    snprintf(m.start_time, sizeof m.start_time, "%s", "15:00");
    snprintf(m.home_team, sizeof m.home_team, "%s", home);
    snprintf(m.away_team, sizeof m.away_team, "%s", away);
    m.home_score = played ? hg : 0;
    m.away_score = played ? ag : 0;
    m.has_score = played;
    snprintf(m.status, sizeof m.status, "%s", played ? "final" : "scheduled");
    fix_matches[fix_count++] = m;
}

static void fix_date(int year, int offset_days, char *out)
{
    static const int LEN[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int month = 8, day = 10 + offset_days;

    while (day > LEN[month - 1])
    {
        day -= LEN[month - 1];
        month++;
    }

    char text[40];

    snprintf(text, sizeof text, "%04d-%02d-%02d", year, month, day);
    memcpy(out, text, 11);
}

static int fix_goals(double mean)
{
    double v = mean + 0.9 * fix_normal();
    return v < 0.0 ? 0 : v > 6.0 ? 6 : (int)(v + 0.5);
}

static void fix_build_league(void)
{
    fix_state = 20261129u;
    fix_count = 0;

    for (int season = FIX_FIRST; season <= FIX_LAST; season++)
        for (int round = 0; round < 14; round++)
        {
            int order[FIX_TEAMS], r = round % 7;
            char date[16];
            bool played = season < FIX_LAST || round < FIX_FINISHED_ROUNDS_2021;

            order[0] = 0;

            for (int i = 1; i < FIX_TEAMS; i++)
                order[i] = 1 + (i - 1 + r) % 7;

            fix_date(season, 7 * round, date);

            for (int i = 0; i < FIX_TEAMS / 2; i++)
            {
                int h = order[i], a = order[FIX_TEAMS - 1 - i];

                if (round >= 7)
                {
                    int t = h;
                    h = a;
                    a = t;
                }

                fix_add(season, date, FIX_TEAM[h], FIX_TEAM[a], played,
                        fix_goals(1.4 + 0.35 * (FIX_STRENGTH[h] - FIX_STRENGTH[a])), fix_goals(1.1 - 0.35 * (FIX_STRENGTH[h] - FIX_STRENGTH[a])));
            }
        }

    /* a promoted club with only two matches in 2020, and a 2021 fixture for it: too little history for a prediction */
    fix_add(2020, "2020-12-05", "Alpha FC", "Newcomers FC", true, 1, 1);
    fix_add(2020, "2020-12-12", "Bravo FC", "Newcomers FC", true, 0, 2);
    fix_add(2021, "2021-12-18", "Alpha FC", "Newcomers FC", false, 0, 0);
}

/* Writes <dir>/matches_epl_<year>.csv for every season and <dir>/stage5_frozen_model.txt + stage5_manifest.txt. */
static int api_fixture_write(const char *dir, char *error, size_t error_size)
{
    static double grid[2] = { 0.01, 0.1 };
    Ml2PipelineOptions pipeline = ml2_default_pipeline_options();
    Ml2LoadOptions options = ml2_default_load_options();
    Ml2LoadReport load;
    Ml2Data parts[SPLIT_COUNT];
    FeatureRowV2 *rows_v2 = NULL;
    size_t row_count = 0, played_count = 0;
    HistoricalMatch *played;
    S4Rows rows = { 0 };
    static S5Freeze freeze;
    S5TestScan scan;
    char path[300], prefix[300];
    bool ok;

    FIXTURE_MKDIR(dir);
    fix_build_league();
    pipeline.lambdas = grid;
    pipeline.lambda_count = 2;
    pipeline.training.max_iterations = 120;
    played = calloc(fix_count + 1, sizeof *played);

    if (played == NULL)
        return -1;

    /* the frozen model sees finished matches of seasons <= 2020 only, like the real one */
    for (size_t i = 0; i < fix_count; i++)
    {
        const Match *m = &fix_matches[i];
        HistoricalMatch *h = &played[played_count];

        if (!m->has_score || m->season > FIX_FROZEN_LAST)
            continue;

        snprintf(h->match_id, sizeof h->match_id, "t%06u", (unsigned)(i % 1000000u));
        h->season_start = m->season;
        snprintf(h->date, sizeof h->date, "%s", m->date);
        snprintf(h->home_team, sizeof h->home_team, "%s", m->home_team);
        snprintf(h->away_team, sizeof h->away_team, "%s", m->away_team);
        h->home_goals = m->home_score;
        h->away_goals = m->away_score;
        h->result = h->home_goals > h->away_goals ? 'H' : h->home_goals < h->away_goals ? 'A' : 'D';
        played_count++;
    }

    memset(parts, 0, sizeof parts);
    snprintf(prefix, sizeof prefix, "%s/stage5", dir);
    ok = feature2_build(played, played_count, &rows_v2, &row_count, NULL, error, error_size) == 0 &&
         ml2_from_rows(rows_v2, NULL, row_count, &options, parts, &load, error, error_size) == 0 &&
         s4_rows_from_ml2(&rows, parts, error, error_size) == 0 &&
         s5_freeze_fit(&rows, &pipeline, &freeze, error, error_size) == 0;

    if (ok)
    {
        memset(&scan, 0, sizeof scan);
        ok = s5_write_outputs(prefix, &freeze, &scan, 0.97331, true, error, error_size) == 0;
    }

    s4_rows_free(&rows);
    ml2_data_free_all(parts);
    free(rows_v2);
    free(played);

    if (!ok)
        return -1;

    for (int season = FIX_FIRST; season <= FIX_LAST; season++)
    {
        Match *part = malloc((fix_count + 1) * sizeof *part);
        size_t n = 0;

        if (part == NULL)
            return -1;

        for (size_t i = 0; i < fix_count; i++)
            if (fix_matches[i].season == season)
                part[n++] = fix_matches[i];

        snprintf(path, sizeof path, "%s/matches_epl_%d.csv", dir, season);

        if (save_matches_csv(path, part, n) != 0)
        {
            free(part);
            snprintf(error, error_size, "cannot write %s", path);
            return -1;
        }

        free(part);
    }

    return 0;
}

#endif
