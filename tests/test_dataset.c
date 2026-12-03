/*
 * Tests for dataset.c: season file names, loading several seasons, the
 * per-season report.
 *
 * The test writes small season files into the current folder
 * (matches_tstds_<year>.csv) and removes them at the end.
 *
 * Usage:   test_dataset
 * Exit code: 0 = all checks passed, 1 = at least one failed.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dataset.h"
#include "match.h"
#include "match_storage.h"
#include "test_util.h"

#define LEAGUE "tstds"

static void remove_files(void)
{
    for (int year = 2019; year <= 2030; year++)
    {
        char path[128];
        if (dataset_season_path(path, sizeof path, "", LEAGUE, year) == 0)
            remove(path);
    }
}

/*
 * A season of `teams` teams (named T1..Tn): every team meets every other team
 * at home. Match i is on a distinct day; the last `unplayed` matches are
 * scheduled. Game ids are unique per season.
 */
static size_t make_season(Match *out, int season, int teams, size_t unplayed)
{
    size_t n = 0;

    for (int h = 1; h <= teams; h++)
    {
        for (int a = 1; a <= teams; a++)
        {
            if (h == a)
                continue;

            char id[32], date[32], home[16], away[16];
            snprintf(id, sizeof id, "s%d_%zu", season, n);
            snprintf(date, sizeof date, "%d-%02d-%02d", season, 8 + (int)(n / 28), 1 + (int)(n % 28));
            snprintf(home, sizeof home, "T%d", h);
            snprintf(away, sizeof away, "T%d", a);

            out[n] = make_match(id, season, date, "15:00", home, away,
                                (int)(n % 3), (int)(n % 2), true, "final");
            n++;
        }
    }

    for (size_t i = 0; i < unplayed && i < n; i++)
    {
        Match *m = &out[n - 1 - i];
        m->has_score = false;
        m->home_score = 0;
        m->away_score = 0;
        copy_text(m->status, sizeof m->status, "scheduled");
    }

    return n;
}

static void write_season(int file_year, const Match *m, size_t n)
{
    char path[128];
    CHECK(dataset_season_path(path, sizeof path, "", LEAGUE, file_year) == 0, "path for %d", file_year);
    CHECK(save_matches_csv(path, m, n) == 0, "could not write %s", path);
}

/* ------------------------------------------------------------------ */

static void test_paths(void)
{
    char path[64];

    CHECK(dataset_season_path(path, sizeof path, "data", "epl", 2025) == 0 &&
          strcmp(path, "data/matches_epl_2025.csv") == 0, "'%s'", path);
    CHECK(dataset_season_path(path, sizeof path, "", "epl", 2025) == 0 &&
          strcmp(path, "matches_epl_2025.csv") == 0, "empty dir: '%s'", path);

    char tiny[8];
    CHECK(dataset_season_path(tiny, sizeof tiny, "data", "epl", 2025) != 0, "short buffer accepted");
    CHECK(dataset_season_path(path, sizeof path, "data", "", 2025) != 0, "empty league accepted");
    CHECK(dataset_season_path(path, sizeof path, "data", "epl", 0) != 0, "season 0 accepted");
    CHECK(dataset_season_path(path, sizeof path, NULL, "epl", 2025) != 0, "NULL dir accepted");
    CHECK(dataset_season_path(NULL, 10, "d", "epl", 2025) != 0, "NULL buffer accepted");
}

static void test_summarize(void)
{
    Match a[12], b[6];
    size_t na = make_season(a, 2024, 4, 0);    /* complete: 12 matches */
    size_t nb = make_season(b, 2025, 3, 2);    /* 6 matches, 2 unplayed */
    CHECK(na == 12 && nb == 6, "setup");

    Match all[18];
    memcpy(all, b, nb * sizeof b[0]);          /* newest season first on purpose */
    memcpy(all + nb, a, na * sizeof a[0]);

    DatasetReport r;
    memset(&r, 0, sizeof r);
    dataset_summarize(all, nb + na, &r);

    CHECK(r.season_count == 2, "seasons: %zu", r.season_count);
    CHECK(r.seasons[0].season == 2024 && r.seasons[1].season == 2025, "not sorted by season");

    CHECK(r.seasons[0].matches == 12 && r.seasons[0].finished == 12 && r.seasons[0].upcoming == 0 &&
          r.seasons[0].teams == 4 && r.seasons[0].complete, "2024 summary wrong");
    CHECK(r.seasons[1].matches == 6 && r.seasons[1].finished == 4 && r.seasons[1].upcoming == 2 &&
          r.seasons[1].teams == 3 && !r.seasons[1].complete, "2025 summary wrong");

    CHECK(strcmp(r.seasons[0].first_date, "2024-08-01") == 0 &&
          strcmp(r.seasons[0].last_date, "2024-08-12") == 0,
          "dates %s .. %s", r.seasons[0].first_date, r.seasons[0].last_date);

    /* A season with a missing match is partial even if all are finished. */
    Match gap[11];
    memcpy(gap, a, sizeof gap);
    dataset_summarize(gap, 11, &r);
    CHECK(r.season_count == 1 && !r.seasons[0].complete, "11 of 12 matches called complete");

    dataset_summarize(NULL, 0, &r);
    CHECK(r.season_count == 0, "NULL matches");
    dataset_summarize(all, 0, &r);
    CHECK(r.season_count == 0, "no matches");
    dataset_summarize(all, 3, NULL);   /* must not crash */
}

static void test_load_three_seasons(void)
{
    remove_files();

    Match s1[12], s2[12], s3[6];
    size_t n1 = make_season(s1, 2021, 4, 0);
    size_t n2 = make_season(s2, 2022, 4, 0);
    size_t n3 = make_season(s3, 2023, 3, 3);

    write_season(2023, s3, n3);     /* written in any order */
    write_season(2021, s1, n1);
    write_season(2022, s2, n2);

    Match *m = NULL;
    size_t n = 0;
    DatasetReport r;
    char err[200];

    CHECK(dataset_load_seasons("", LEAGUE, 2021, 2023, &m, &n, &r, err, sizeof err) == 0,
          "load failed: %s", err);
    CHECK(n == 30, "expected 30 matches, got %zu", n);
    CHECK(r.files_loaded == 3 && r.invalid == 0 && r.duplicates == 0 && r.wrong_season == 0,
          "report: files %zu invalid %zu dup %zu wrong %zu",
          r.files_loaded, r.invalid, r.duplicates, r.wrong_season);

    /* Oldest first across the seasons. */
    bool sorted = true;
    for (size_t i = 1; m != NULL && i < n; i++)
        if (strcmp(m[i - 1].date, m[i].date) > 0)
            sorted = false;
    CHECK(sorted, "matches are not in chronological order");
    CHECK(m != NULL && m[0].season == 2021 && m[n - 1].season == 2023, "first/last season");

    CHECK(r.season_count == 3 && r.seasons[0].complete && r.seasons[1].complete &&
          !r.seasons[2].complete && r.seasons[2].upcoming == 3, "per-season report wrong");

    free(m);

    /* A single season is a range of one. */
    CHECK(dataset_load_seasons("", LEAGUE, 2022, 2022, &m, &n, &r, err, sizeof err) == 0 &&
          n == 12 && r.season_count == 1, "single season");
    free(m);

    remove_files();
}

static void test_missing_file(void)
{
    remove_files();

    Match s1[12], s3[12];
    write_season(2021, s1, make_season(s1, 2021, 4, 0));
    write_season(2023, s3, make_season(s3, 2023, 4, 0));

    Match *m = (Match *)&m;   /* garbage: must be reset */
    size_t n = 99;
    DatasetReport r;
    char err[200] = "";

    CHECK(dataset_load_seasons("", LEAGUE, 2021, 2023, &m, &n, &r, err, sizeof err) != 0,
          "a missing middle season was accepted");
    CHECK(m == NULL && n == 0, "outputs not empty after the failure");
    CHECK(strstr(err, "2022") != NULL && strstr(err, "--season 2022 --fetch") != NULL,
          "message does not say which season is missing: '%s'", err);

    CHECK(dataset_load_seasons("", LEAGUE, 2021, 2023, &m, &n, &r, NULL, 0) != 0,
          "no error buffer");

    remove_files();
}

static void test_bad_arguments(void)
{
    Match *m = NULL;
    size_t n = 0;
    DatasetReport r;
    char err[200];

    CHECK(dataset_load_seasons("", LEAGUE, 2025, 2021, &m, &n, &r, err, sizeof err) != 0, "reversed range");
    CHECK(dataset_load_seasons("", LEAGUE, 0, 2021, &m, &n, &r, err, sizeof err) != 0, "season 0");
    CHECK(dataset_load_seasons("", LEAGUE, 1990, 2030, &m, &n, &r, err, sizeof err) != 0, "range over 32 seasons");
    CHECK(dataset_load_seasons("", NULL, 2021, 2022, &m, &n, &r, err, sizeof err) != 0, "NULL league");
    CHECK(dataset_load_seasons(NULL, LEAGUE, 2021, 2022, &m, &n, &r, err, sizeof err) != 0, "NULL dir");
    CHECK(dataset_load_seasons("", LEAGUE, 2021, 2022, NULL, &n, &r, err, sizeof err) != 0, "NULL output");
    CHECK(dataset_load_seasons("", LEAGUE, 2021, 2022, &m, &n, NULL, err, sizeof err) != 0, "NULL report");
}

static void test_cleaning_across_files(void)
{
    remove_files();

    Match s1[12], s2[12];
    size_t n1 = make_season(s1, 2021, 4, 0);
    size_t n2 = make_season(s2, 2022, 4, 0);

    /* The same match in two files, one invalid record, one record that
     * belongs to another season. */
    s2[0] = s1[5];                                         /* duplicate id of a 2021 match */
    s2[1].home_score = -4;                                 /* invalid                       */
    s2[2].season = 2023;                                   /* wrong season for this file    */

    write_season(2021, s1, n1);
    write_season(2022, s2, n2);

    Match *m = NULL;
    size_t n = 0;
    DatasetReport r;
    char err[200];

    CHECK(dataset_load_seasons("", LEAGUE, 2021, 2022, &m, &n, &r, err, sizeof err) == 0,
          "load failed: %s", err);
    CHECK(r.duplicates == 1, "duplicates: %zu", r.duplicates);
    CHECK(r.invalid == 1, "invalid: %zu", r.invalid);
    /* The copied 2021 match sits in the 2022 file, so it counts as well. */
    CHECK(r.wrong_season == 2, "wrong season: %zu", r.wrong_season);
    CHECK(n == 22, "expected 22 matches, got %zu", n);

    free(m);
    remove_files();
}

static void test_no_usable_matches(void)
{
    remove_files();

    /* A season file that exists but holds nothing valid. */
    Match bad[1];
    bad[0] = make_match("x", 2021, "2021-13-45", "15:00", "A", "B", 1, 1, true, "final");
    write_season(2021, bad, 1);

    Match *m = NULL;
    size_t n = 0;
    DatasetReport r;
    char err[200] = "";

    CHECK(dataset_load_seasons("", LEAGUE, 2021, 2021, &m, &n, &r, err, sizeof err) != 0,
          "a file with no valid match was accepted");
    CHECK(m == NULL && n == 0, "outputs not empty");

    remove_files();
}

static void test_print_report(void)
{
    /* Only checks that printing does not crash. */
    Match a[12];
    size_t na = make_season(a, 2024, 4, 1);
    DatasetReport r;
    memset(&r, 0, sizeof r);
    dataset_summarize(a, na, &r);
    r.invalid = 2;
    r.duplicates = 1;
    r.wrong_season = 3;
    dataset_print_report(&r);
    dataset_print_report(NULL);
}

int main(void)
{
    remove_files();

    run_test("season file names",              test_paths);
    run_test("summary per season",             test_summarize);
    run_test("load three seasons",             test_load_three_seasons);
    run_test("missing season file",            test_missing_file);
    run_test("bad arguments",                  test_bad_arguments);
    run_test("cleaning across files",          test_cleaning_across_files);
    run_test("files without usable matches",   test_no_usable_matches);
    run_test("printing the report",            test_print_report);

    remove_files();
    return test_summary();
}