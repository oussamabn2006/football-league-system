/*
 * Tests for feature_builder.c (leakage-free features, version 1).
 *
 * The central test compares the builder with a deliberately naive "oracle"
 * written in this file: for every match it scans the past with plain loops
 * and recomputes every feature from scratch. The oracle shares no code with
 * the builder (it has its own calendar and its own history-reset rule).
 *
 * Usage:   test_features [folder with the real matches.csv]
 * If <folder>/matches.csv exists (default data/external/pl_history_dashboard)
 * the oracle is also run on all real matches. The file is only read.
 *
 * Exit code: 0 = all checks passed, 1 = at least one failed.
 */

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "csv_reader.h"
#include "feature_builder.h"
#include "historical_data.h"
#include "test_util.h"

#define CSV_TMP "test_tmp_features.csv"

/* ------------------------------------------------------------------ */
/* Helpers                                                            */
/* ------------------------------------------------------------------ */

static HistoricalMatch mk(const char *id, const char *date, const char *home, const char *away, int hg, int ag)
{
    HistoricalMatch m;
    memset(&m, 0, sizeof m);
    copy_text(m.match_id, sizeof m.match_id, id);
    copy_text(m.date, sizeof m.date, date);
    copy_text(m.home_team, sizeof m.home_team, home);
    copy_text(m.away_team, sizeof m.away_team, away);
    m.season_start = atoi(date);
    m.home_goals = hg;
    m.away_goals = ag;
    m.result = hg > ag ? 'H' : hg == ag ? 'D' : 'A';
    return m;
}

static bool near(double a, double b)
{
    if (isnan(a) || isnan(b))
        return isnan(a) && isnan(b);
    return fabs(a - b) < 1e-9;
}

/* True if all feature columns of two rows are equal (the target is NOT compared). */
static bool same_features(const FeatureRow *a, const FeatureRow *b)
{
    if (strcmp(a->match_id, b->match_id) != 0 || strcmp(a->date, b->date) != 0 ||
        strcmp(a->home_team, b->home_team) != 0 || strcmp(a->away_team, b->away_team) != 0 ||
        a->season_start != b->season_start)
        return false;

    for (int c = FC_H_N5; c < FC_RESULT; c++)
    {
        double x = 0, y = 0;
        bool hx = feature_value(a, c, &x);
        bool hy = feature_value(b, c, &y);

        if (hx != hy || (hx && !near(x, y)))
            return false;
    }

    return true;
}

static FeatureRow *build_or_die(const HistoricalMatch *m, size_t n, size_t *rows, FeatureBuildReport *report)
{
    FeatureRow *r = NULL;
    char error[200];

    if (feature_build(m, n, &r, rows, report, error, sizeof error) != 0)
    {
        printf("    feature_build failed: %s\n", error);
        exit(2);
    }

    return r;
}

/* ------------------------------------------------------------------ */
/* An independent calendar and oracle                                 */
/* ------------------------------------------------------------------ */

static int month_length(int year, int month)
{
    static const int L[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : L[month - 1];
}

static long naive_days(const char *iso)
{
    int y = atoi(iso), mo = atoi(iso + 5), d = atoi(iso + 8);
    long days = 0;

    for (int yy = 1970; yy < y; yy++)
        days += month_length(yy, 2) == 29 ? 366 : 365;

    for (int mm = 1; mm < mo; mm++)
        days += month_length(y, mm);

    return days + d - 1;
}

typedef struct
{
    size_t count;
    int *home_id, *away_id;      /* team ids */
    long *day;
    size_t *sorted;              /* match indexes sorted by (day, match_id) */
    size_t *position;            /* position of each match in `sorted` */
    int team_count;
    size_t **team_list;          /* per team: positions in `sorted`, ascending */
    size_t *team_len;
} Oracle;

static const HistoricalMatch *g_oracle_src;
static long *g_oracle_day;

static int oracle_cmp(const void *a, const void *b)
{
    size_t x = *(const size_t *)a, y = *(const size_t *)b;

    if (g_oracle_day[x] != g_oracle_day[y])
        return g_oracle_day[x] < g_oracle_day[y] ? -1 : 1;

    return strcmp(g_oracle_src[x].match_id, g_oracle_src[y].match_id);
}

static void oracle_init(Oracle *o, const HistoricalMatch *m, size_t n)
{
    memset(o, 0, sizeof *o);
    o->count = n;
    o->home_id = malloc(n * sizeof(int));
    o->away_id = malloc(n * sizeof(int));
    o->day = malloc(n * sizeof(long));
    o->sorted = malloc(n * sizeof(size_t));
    o->position = malloc(n * sizeof(size_t));

    char (*names)[TEAM_NAME_SIZE] = malloc(2 * n * sizeof *names);
    int teams = 0;

    for (size_t i = 0; i < n; i++)
    {
        const char *pair[2] = { m[i].home_team, m[i].away_team };
        int id[2];

        for (int k = 0; k < 2; k++)
        {
            id[k] = -1;
            for (int t = 0; t < teams; t++)
                if (strcmp(names[t], pair[k]) == 0)
                    id[k] = t;
            if (id[k] < 0)
            {
                strcpy(names[teams], pair[k]);
                id[k] = teams++;
            }
        }

        o->home_id[i] = id[0];
        o->away_id[i] = id[1];
        o->day[i] = naive_days(m[i].date);
        o->sorted[i] = i;
    }

    free(names);
    o->team_count = teams;

    g_oracle_src = m;
    g_oracle_day = o->day;
    qsort(o->sorted, n, sizeof(size_t), oracle_cmp);

    o->team_list = calloc((size_t)teams, sizeof(size_t *));
    o->team_len = calloc((size_t)teams, sizeof(size_t));

    for (int t = 0; t < teams; t++)
        o->team_list[t] = malloc(n * sizeof(size_t));

    for (size_t p = 0; p < n; p++)
    {
        size_t i = o->sorted[p];
        o->position[i] = p;
        o->team_list[o->home_id[i]][o->team_len[o->home_id[i]]++] = p;
        o->team_list[o->away_id[i]][o->team_len[o->away_id[i]]++] = p;
    }
}

static void oracle_free(Oracle *o)
{
    for (int t = 0; t < o->team_count; t++)
        free(o->team_list[t]);
    free(o->team_list);
    free(o->team_len);
    free(o->home_id);
    free(o->away_id);
    free(o->day);
    free(o->sorted);
    free(o->position);
}

typedef struct { int n; double pts, gf, ga; } Sums;

/* Statistics of team `t` for match i: the previous matches of the CURRENT RUN
 * (no gap of more than 365 days), filtered by venue (0 any, 1 home, 2 away),
 * last `window` of them. */
static Sums oracle_team(const Oracle *o, const HistoricalMatch *m, size_t i, int t, int venue, int window)
{
    Sums s = {0, 0, 0, 0};
    long today = o->day[i];
    size_t len = o->team_len[t];
    long next_day = today;                  /* the later match of the pair we look at */
    int taken = 0;

    for (size_t k = len; k-- > 0;)
    {
        size_t j = o->sorted[o->team_list[t][k]];

        if (o->day[j] >= today)             /* today or later: not past */
            continue;

        if (next_day - o->day[j] > 365)     /* a gap of more than a year: older history is gone */
            break;

        next_day = o->day[j];

        bool at_home = o->home_id[j] == t;

        if ((venue == 1 && !at_home) || (venue == 2 && at_home))
            continue;

        if (taken == window)
            continue;                       /* keep walking only to be strict about the gap rule */

        taken++;
        int gf = at_home ? m[j].home_goals : m[j].away_goals;
        int ga = at_home ? m[j].away_goals : m[j].home_goals;
        s.n++;
        s.pts += gf > ga ? 3 : gf == ga ? 1 : 0;
        s.gf += gf;
        s.ga += ga;
    }

    return s;
}

static int oracle_rest(const Oracle *o, size_t i, int t)
{
    long best = -1;

    for (size_t k = 0; k < o->team_len[t]; k++)
    {
        size_t j = o->sorted[o->team_list[t][k]];

        if (o->day[j] < o->day[i] && o->day[j] > best)
            best = o->day[j];
    }

    if (best < 0)
        return -1;

    long gap = o->day[i] - best;
    return gap > 60 ? 60 : (int)gap;
}

/* Counts the columns where the builder row differs from the oracle. */
static int oracle_compare(const Oracle *o, const HistoricalMatch *m, size_t i, const FeatureRow *r, bool verbose)
{
    int bad = 0;
    int h = o->home_id[i], a = o->away_id[i];

#define EXPECT(ok, what) do { if (!(ok)) { bad++; if (verbose) printf("    %s: %s differs\n", r->match_id, what); } } while (0)

    Sums hf = oracle_team(o, m, i, h, 0, 5), af = oracle_team(o, m, i, a, 0, 5);
    Sums hv = oracle_team(o, m, i, h, 1, 10), av = oracle_team(o, m, i, a, 2, 10);

    EXPECT(r->h_n5 == hf.n && r->a_n5 == af.n, "n5");
    EXPECT(near(r->h_pts5, hf.n ? hf.pts : NAN) && near(r->a_pts5, af.n ? af.pts : NAN), "pts5");
    EXPECT(near(r->h_gf5, hf.n ? hf.gf / hf.n : NAN) && near(r->a_gf5, af.n ? af.gf / af.n : NAN), "gf5");
    EXPECT(near(r->h_ga5, hf.n ? hf.ga / hf.n : NAN) && near(r->a_ga5, af.n ? af.ga / af.n : NAN), "ga5");
    EXPECT(near(r->h_gd5, hf.n ? (hf.gf - hf.ga) / hf.n : NAN) && near(r->a_gd5, af.n ? (af.gf - af.ga) / af.n : NAN), "gd5");
    EXPECT(r->h_home_n10 == hv.n && r->a_away_n10 == av.n, "venue n10");
    EXPECT(near(r->h_home_ppg10, hv.n ? hv.pts / hv.n : NAN) && near(r->a_away_ppg10, av.n ? av.pts / av.n : NAN), "venue ppg10");
    EXPECT(near(r->h_home_gd10, hv.n ? (hv.gf - hv.ga) / hv.n : NAN) && near(r->a_away_gd10, av.n ? (av.gf - av.ga) / av.n : NAN), "venue gd10");
    EXPECT(r->h_rest_days == oracle_rest(o, i, h) && r->a_rest_days == oracle_rest(o, i, a), "rest days");
    EXPECT(r->h_home_missing == (hv.n == 0) && r->a_away_missing == (av.n == 0), "venue missing flags");

    /* head-to-head: previous meetings of the two teams, last 5, home team's view */
    int n = 0;
    double pts = 0, gd = 0;

    for (size_t k = o->team_len[h]; k-- > 0 && n < 5;)
    {
        size_t j = o->sorted[o->team_list[h][k]];

        if (o->day[j] >= o->day[i])
            continue;

        bool same_pair = (o->home_id[j] == h && o->away_id[j] == a) || (o->home_id[j] == a && o->away_id[j] == h);

        if (!same_pair)
            continue;

        int gf = o->home_id[j] == h ? m[j].home_goals : m[j].away_goals;
        int ga = o->home_id[j] == h ? m[j].away_goals : m[j].home_goals;
        n++;
        pts += gf > ga ? 3 : gf == ga ? 1 : 0;
        gd += gf - ga;
    }

    EXPECT(r->h2h_n == n, "h2h_n");
    EXPECT(near(r->h2h_ppg, n ? pts / n : NAN) && near(r->h2h_gd, n ? gd / n : NAN), "h2h values");
    EXPECT(r->h2h_missing == (n == 0), "h2h missing flag");
    EXPECT(r->result == m[i].result, "result copied");
#undef EXPECT
    return bad;
}

/* All rows of the builder against the oracle. Rows are in (date, id) order. */
static int oracle_check_all(const HistoricalMatch *m, size_t n, const FeatureRow *rows, size_t row_count)
{
    if (row_count != n)
        return (int)n;

    Oracle o;
    oracle_init(&o, m, n);
    int bad = 0;

    for (size_t p = 0; p < n; p++)
    {
        size_t i = o.sorted[p];
        const FeatureRow *r = &rows[p];

        if (strcmp(r->match_id, m[i].match_id) != 0)
        {
            bad++;
            continue;
        }

        bad += oracle_compare(&o, m, i, r, bad < 5);
    }

    oracle_free(&o);
    return bad;
}

/* ------------------------------------------------------------------ */
/* Synthetic seasons: many same-date matches and long absences        */
/* ------------------------------------------------------------------ */

static unsigned g_seed;

static unsigned rnd(void)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return g_seed >> 8;
}

static HistoricalMatch *synthetic(unsigned seed, size_t *count)
{
    enum { TEAMS = 10, DAYS = 2600, MAX = 4000 };
    HistoricalMatch *list = malloc(MAX * sizeof *list);
    size_t n = 0;
    int y = 2010, mo = 1, d = 1;

    g_seed = seed;

    for (int day = 0; day < DAYS && n + 4 < MAX; day++)
    {
        char date[40];
        snprintf(date, sizeof date, "%04d-%02d-%02d", y, mo, d);

        if (rnd() % 100 < 55)
        {
            bool used[TEAMS] = {false};
            int games = 1 + (int)(rnd() % 4);

            for (int g = 0; g < games; g++)
            {
                int a, b, tries = 0;

                do
                {
                    a = (int)(rnd() % TEAMS);
                    b = (int)(rnd() % TEAMS);
                    tries++;
                }
                while (tries < 50 && (a == b || used[a] || used[b] ||
                       /* T9 and T8 are away from the league for a long time */
                       ((a == 9 || b == 9) && day >= 400 && day < 900) ||
                       ((a == 8 || b == 8) && ((day >= 200 && day < 700) || (day >= 1400 && day < 1900)))));

                if (tries >= 50)
                    continue;

                used[a] = used[b] = true;
                char id[HIST_ID_SIZE], ta[16], tb[16];
                snprintf(id, sizeof id, "G%05zu", n);
                snprintf(ta, sizeof ta, "T%d", a);
                snprintf(tb, sizeof tb, "T%d", b);
                list[n++] = mk(id, date, ta, tb, (int)(rnd() % 4), (int)(rnd() % 3));
            }
        }

        if (++d > month_length(y, mo))
        {
            d = 1;
            if (++mo > 12)
            {
                mo = 1;
                y++;
            }
        }
    }

    *count = n;
    return list;
}

/* ------------------------------------------------------------------ */
/* Tests                                                              */
/* ------------------------------------------------------------------ */

static void test_dates(void)
{
    CHECK(feature_date_to_days("1970-01-01") == 0, "epoch");
    CHECK(feature_date_to_days("1970-01-02") == 1, "day after epoch");
    CHECK(feature_date_to_days("2000-03-01") - feature_date_to_days("2000-02-28") == 2, "2000 is a leap year");
    CHECK(feature_date_to_days("1900-03-01") - feature_date_to_days("1900-02-28") == 1, "1900 is not a leap year");
    CHECK(feature_date_to_days("2021-01-01") - feature_date_to_days("2020-01-01") == 366, "2020 has 366 days");
    CHECK(feature_date_to_days("2022-01-01") - feature_date_to_days("2021-01-01") == 365, "2021 has 365 days");
    CHECK(feature_date_to_days("1969-12-31") == -1, "before the epoch");

    /* the two calendars agree over many days */
    long bad = 0;
    for (int y = 1992; y <= 2026; y++)
        for (int mo = 1; mo <= 12; mo++)
            for (int dd = 1; dd <= month_length(y, mo); dd++)
            {
                char s[40];
                snprintf(s, sizeof s, "%04d-%02d-%02d", y, mo, dd);
                bad += feature_date_to_days(s) != naive_days(s);
            }
    CHECK(bad == 0, "%ld dates differ between the two calendars", bad);
}

static void test_columns(void)
{
    CHECK(FEATURE_COLUMN_COUNT == 30, "30 columns, got %d", FEATURE_COLUMN_COUNT);
    CHECK(strcmp(feature_column_name(FC_MATCH_ID), "match_id") == 0 && strcmp(feature_column_name(FC_RESULT), "result") == 0, "names");
    CHECK(feature_column_role(FC_RESULT) == FEATURE_ROLE_TARGET, "result is the target");
    CHECK(feature_column_role(FC_H_N5) == FEATURE_ROLE_DIAGNOSTIC && feature_column_role(FC_A_N5) == FEATURE_ROLE_DIAGNOSTIC,
          "n5 columns are diagnostics, not model inputs");

    int inputs = 0, meta = 0, diag = 0, target = 0;
    for (int c = 0; c < FEATURE_COLUMN_COUNT; c++)
    {
        FeatureRole role = feature_column_role(c);
        inputs += role == FEATURE_ROLE_INPUT;
        meta += role == FEATURE_ROLE_META;
        diag += role == FEATURE_ROLE_DIAGNOSTIC;
        target += role == FEATURE_ROLE_TARGET;
        CHECK(feature_column_name(c)[0] != '\0', "column %d has no name", c);
        for (int d = c + 1; d < FEATURE_COLUMN_COUNT; d++)
            CHECK(strcmp(feature_column_name(c), feature_column_name(d)) != 0, "duplicate column name %s", feature_column_name(c));
    }
    CHECK(meta == 5 && diag == 2 && inputs == 22 && target == 1, "roles: %d meta, %d diagnostic, %d inputs, %d target", meta, diag, inputs, target);
    CHECK(feature_column_name(-1)[0] == '\0' && feature_column_name(FEATURE_COLUMN_COUNT)[0] == '\0', "out-of-range column");

    double v;
    FeatureRow r;
    memset(&r, 0, sizeof r);
    CHECK(!feature_value(&r, FC_MATCH_ID, &v) && !feature_value(&r, FC_RESULT, &v), "identifying columns have no numeric value");
}

static void test_hand_scenario(void)
{
    HistoricalMatch m[] = {
        mk("a1", "2020-01-01", "A", "B", 2, 0),
        mk("a2", "2020-01-08", "B", "C", 1, 1),
        mk("a3", "2020-01-15", "A", "C", 0, 3),
        mk("a4", "2020-01-22", "B", "A", 1, 0),
    };
    size_t n;
    FeatureBuildReport rep;
    FeatureRow *r = build_or_die(m, 4, &n, &rep);

    CHECK(n == 4 && rep.rows == 4 && rep.dates == 4 && rep.history_resets == 0, "report");

    /* first match: no history at all */
    CHECK(r[0].h_n5 == 0 && r[0].a_n5 == 0 && isnan(r[0].h_pts5) && isnan(r[0].h_gf5) && isnan(r[0].a_gd5), "first match has no form");
    CHECK(r[0].h_rest_days == FEATURE_MISSING_DAYS && r[0].a_rest_days == FEATURE_MISSING_DAYS, "first match has no rest days");
    CHECK(r[0].h_home_missing && r[0].a_away_missing && r[0].h2h_missing && r[0].h2h_n == 0 && isnan(r[0].h2h_ppg), "first match flags");
    CHECK(r[0].result == 'H', "target is copied");

    /* a3: A at home against C. A has only m1 (home, 2-0); C has only m2 (away, 1-1) */
    CHECK(r[2].h_n5 == 1 && near(r[2].h_pts5, 3) && near(r[2].h_gf5, 2) && near(r[2].h_ga5, 0) && near(r[2].h_gd5, 2), "a3 home form");
    CHECK(r[2].a_n5 == 1 && near(r[2].a_pts5, 1) && near(r[2].a_gf5, 1) && near(r[2].a_ga5, 1) && near(r[2].a_gd5, 0), "a3 away form");
    CHECK(r[2].h_home_n10 == 1 && near(r[2].h_home_ppg10, 3) && near(r[2].h_home_gd10, 2) && !r[2].h_home_missing, "a3 home venue form");
    CHECK(r[2].a_away_n10 == 1 && near(r[2].a_away_ppg10, 1) && near(r[2].a_away_gd10, 0), "a3 away venue form");
    CHECK(r[2].h_rest_days == 14 && r[2].a_rest_days == 7, "a3 rest days %d %d", r[2].h_rest_days, r[2].a_rest_days);
    CHECK(r[2].h2h_n == 0 && r[2].h2h_missing, "a3 no meeting yet");

    /* a4: B at home against A */
    CHECK(r[3].h_n5 == 2 && near(r[3].h_pts5, 1) && near(r[3].h_gf5, 0.5) && near(r[3].h_ga5, 1.5) && near(r[3].h_gd5, -1.0), "a4 home form");
    CHECK(r[3].a_n5 == 2 && near(r[3].a_pts5, 3) && near(r[3].a_gf5, 1.0) && near(r[3].a_ga5, 1.5) && near(r[3].a_gd5, -0.5), "a4 away form");
    CHECK(r[3].h_home_n10 == 1 && near(r[3].h_home_ppg10, 1) && near(r[3].h_home_gd10, 0), "a4 B at home (only m2)");
    CHECK(r[3].a_away_n10 == 0 && r[3].a_away_missing && isnan(r[3].a_away_ppg10) && isnan(r[3].a_away_gd10), "a4 A has no away match yet");
    CHECK(r[3].h_rest_days == 14 && r[3].a_rest_days == 7, "a4 rest days");
    CHECK(r[3].h2h_n == 1 && near(r[3].h2h_ppg, 0) && near(r[3].h2h_gd, -2) && !r[3].h2h_missing, "a4 head-to-head seen from B: B lost 0-2 at A");
    CHECK(r[3].result == 'H', "a4 target");

    free(r);
}

static void test_h2h_perspective_and_window(void)
{
    HistoricalMatch m[] = {
        mk("h1", "2020-01-01", "A", "B", 3, 0),
        mk("h2", "2020-02-01", "A", "B", 1, 1),
        mk("h3", "2020-03-01", "B", "A", 0, 2),     /* A won away */
        mk("h4", "2020-04-01", "B", "A", 0, 0),
        mk("h5", "2020-05-01", "A", "B", 1, 0),
        mk("h6", "2020-06-01", "B", "A", 4, 1),     /* B wins at home */
        mk("h7", "2020-07-01", "A", "B", 0, 0),     /* A at home; look back at 5 meetings */
        mk("h8", "2020-08-01", "B", "A", 0, 0),     /* B at home; same meetings, B's view */
    };
    size_t n;
    FeatureRow *r = build_or_die(m, 8, &n, NULL);

    /* before h7: the last 5 meetings are h2..h6. From A's view: D(1-1), W(2-0), D(0-0), W(1-0), L(1-4) */
    CHECK(r[6].h2h_n == 5, "window is 5 meetings (not 6), got %d", r[6].h2h_n);
    CHECK(near(r[6].h2h_ppg, (1 + 3 + 1 + 3 + 0) / 5.0), "A ppg %.3f", r[6].h2h_ppg);
    CHECK(near(r[6].h2h_gd, (0 + 2 + 0 + 1 - 3) / 5.0), "A gd %.3f", r[6].h2h_gd);

    /* before h8 the window is h3..h7; seen from B at home */
    CHECK(r[7].h2h_n == 5, "h8 window");
    /* B's view of h3 (L 0-2), h4 (D 0-0), h5 (L 0-1), h6 (W 4-1), h7 (D 0-0) */
    CHECK(near(r[7].h2h_ppg, (0 + 1 + 0 + 3 + 1) / 5.0), "B ppg %.3f", r[7].h2h_ppg);
    CHECK(near(r[7].h2h_gd, (-2 + 0 - 1 + 3 + 0) / 5.0), "B gd %.3f", r[7].h2h_gd);

    /* the same two teams, seen from the other side, have opposite goal differences when the window is the same */
    CHECK(r[1].h2h_n == 1 && near(r[1].h2h_gd, 3) && near(r[1].h2h_ppg, 3), "h2: A beat B 3-0 before");
    free(r);
}

static void test_reset_after_long_absence(void)
{
    HistoricalMatch m[] = {
        mk("r1", "2020-03-01", "A", "B", 2, 0),
        mk("r2", "2021-03-01", "A", "C", 1, 0),     /* A: gap of exactly 365 days: history kept */
        mk("r3", "2022-03-02", "A", "D", 1, 1),     /* A: gap of 366 days: history dropped */
        mk("r4", "2022-03-09", "A", "B", 0, 1),     /* B: last match 2020-03-01: more than a year ago */
    };
    size_t n;
    FeatureBuildReport rep;
    FeatureRow *r = build_or_die(m, 4, &n, &rep);

    CHECK(feature_date_to_days("2021-03-01") - feature_date_to_days("2020-03-01") == 365, "test dates");
    CHECK(r[1].h_n5 == 1 && near(r[1].h_pts5, 3) && r[1].h_home_n10 == 1, "365 days: the history stays");
    CHECK(r[1].h_rest_days == 60, "rest days are capped at 60, got %d", r[1].h_rest_days);

    CHECK(r[2].h_n5 == 0 && isnan(r[2].h_pts5) && r[2].h_home_n10 == 0 && r[2].h_home_missing,
          "366 days: overall and venue history are dropped (n5=%d)", r[2].h_n5);
    CHECK(r[2].h_rest_days == 60, "rest days are still given (and capped) after a reset");

    /* r4: A has only r3; B's old history is gone, but the head-to-head with A is kept */
    CHECK(r[3].h_n5 == 1 && near(r[3].h_pts5, 1), "A starts a new history with r3");
    CHECK(r[3].a_n5 == 0 && r[3].a_away_missing && r[3].a_rest_days == 60, "B's history expired");
    CHECK(r[3].h2h_n == 1 && near(r[3].h2h_ppg, 3) && near(r[3].h2h_gd, 2) && !r[3].h2h_missing,
          "head-to-head is not reset (A beat B 2-0 in 2020)");
    CHECK(rep.history_resets == 2, "resets: A at r3 and B at r4, got %zu", rep.history_resets);
    free(r);
}

static void test_same_date_matches(void)
{
    /*
     * Five matches on 2020-02-01. Team A plays TWICE that day (s05 and s08b):
     * normally a team plays once a day, but if the data ever has two matches
     * of one team on one date (no kick-off times in the file), the second must
     * not see the first.
     */
    HistoricalMatch base[] = {
        mk("s01", "2020-01-01", "A", "B", 1, 0),
        mk("s02", "2020-01-01", "C", "D", 2, 2),
        mk("s03", "2020-01-10", "B", "C", 0, 1),
        mk("s04", "2020-01-10", "D", "A", 3, 0),
        mk("s05", "2020-02-01", "A", "C", 1, 1),
        mk("s06", "2020-02-01", "B", "D", 2, 0),
        mk("s07", "2020-02-01", "E", "F", 0, 0),
        mk("s08", "2020-02-01", "F", "E", 5, 0),
        mk("s08b", "2020-02-01", "A", "E", 4, 0),
        mk("s09", "2020-02-08", "A", "B", 0, 0),
    };
    enum { N = 10, LAST_SAME_DATE = 8, NEXT = 9 };
    size_t n0;
    FeatureRow *ref = build_or_die(base, N, &n0, NULL);

    for (size_t changed = 4; changed <= LAST_SAME_DATE; changed++)
    {
        HistoricalMatch alt[N];
        memcpy(alt, base, sizeof alt);

        /* turn the result of one match of that date upside down */
        if (base[changed].result == 'H')
        {
            alt[changed].home_goals = 0;
            alt[changed].away_goals = base[changed].away_goals + 4;
            alt[changed].result = 'A';
        }
        else
        {
            alt[changed].home_goals = base[changed].home_goals + 4;
            alt[changed].result = 'H';
        }

        size_t n1;
        FeatureRow *r = build_or_die(alt, N, &n1, NULL);

        for (size_t i = 0; i <= LAST_SAME_DATE; i++)     /* everything up to and including the date */
            CHECK(same_features(&ref[i], &r[i]), "changing %s changed the features of %s", base[changed].match_id, ref[i].match_id);

        CHECK(r[changed].result != ref[changed].result, "the target of the changed match must change");

        /* the next match is reached only through the teams that played in the changed one */
        bool involves_a_or_b = changed == 4 || changed == 5 || changed == 8;
        CHECK(same_features(&ref[NEXT], &r[NEXT]) != involves_a_or_b,
              "changing %s: effect on the next match is wrong (expected %s)", base[changed].match_id, involves_a_or_b ? "a change" : "no change");
        free(r);
    }

    /* A's two matches of that date have the same past: same form, same rest days */
    CHECK(ref[4].h_n5 == ref[8].h_n5 && near(ref[4].h_pts5, ref[8].h_pts5) && ref[4].h_rest_days == ref[8].h_rest_days,
          "A's two same-day matches must have identical form and rest days");

    free(ref);
}

static void test_changing_a_score_only_affects_the_future(void)
{
    size_t n;
    HistoricalMatch *m = synthetic(11, &n);
    FeatureRow *ref = build_or_die(m, n, &n, NULL);
    size_t reached = 0, tried = 0;

    for (size_t k = 0; k < 12; k++)
    {
        size_t pick = (n / 13) * (k + 1);       /* spread over the data */
        const char *pick_id = ref[pick].match_id;
        size_t i = 0;

        while (strcmp(m[i].match_id, pick_id) != 0)
            i++;

        HistoricalMatch *alt = malloc(n * sizeof *alt);
        memcpy(alt, m, n * sizeof *alt);
        alt[i].home_goals += 3;
        alt[i].result = 'H';

        size_t n2;
        FeatureRow *r = build_or_die(alt, n, &n2, NULL);
        bool later_changed = false;
        tried++;

        for (size_t p = 0; p < n; p++)
        {
            if (strcmp(ref[p].date, ref[pick].date) <= 0)
                CHECK(same_features(&ref[p], &r[p]), "a result of %s changed the features of %s (same or earlier date)", pick_id, ref[p].match_id);
            else if (!same_features(&ref[p], &r[p]))
                later_changed = true;
        }

        reached += later_changed;
        free(r);
        free(alt);
    }

    CHECK(reached >= tried - 2, "a score reached later matches only %zu times out of %zu: the test would be vacuous", reached, tried);
    free(ref);
    free(m);
}

static void test_input_order_does_not_matter(void)
{
    size_t n;
    HistoricalMatch *m = synthetic(5, &n);
    FeatureRow *ref = build_or_die(m, n, &n, NULL);

    g_seed = 99;
    for (size_t i = n; i > 1; i--)               /* shuffle */
    {
        size_t j = rnd() % i;
        HistoricalMatch t = m[i - 1];
        m[i - 1] = m[j];
        m[j] = t;
    }

    size_t n2;
    FeatureRow *r = build_or_die(m, n, &n2, NULL);
    size_t different = 0;

    CHECK(n2 == n, "row count");
    for (size_t p = 0; p < n && n2 == n; p++)
        different += !same_features(&ref[p], &r[p]) || ref[p].result != r[p].result;
    CHECK(different == 0, "%zu rows changed after shuffling the input", different);

    free(r);
    free(ref);
    free(m);
}

static void test_oracle_on_synthetic_data(void)
{
    unsigned seeds[] = {1, 2, 3, 4, 7, 21};
    FeatureBuildReport rep;
    size_t total_resets = 0, max_n5 = 0;

    for (size_t s = 0; s < sizeof seeds / sizeof seeds[0]; s++)
    {
        size_t n, rows;
        HistoricalMatch *m = synthetic(seeds[s], &n);
        FeatureRow *r = build_or_die(m, n, &rows, &rep);

        CHECK(rows == n && n > 500, "seed %u: %zu matches", seeds[s], n);
        CHECK(oracle_check_all(m, n, r, rows) == 0, "seed %u: the builder disagrees with the oracle", seeds[s]);

        total_resets += rep.history_resets;
        for (size_t i = 0; i < rows; i++)
            if ((size_t)r[i].h_n5 > max_n5)
                max_n5 = (size_t)r[i].h_n5;

        free(r);
        free(m);
    }

    CHECK(total_resets > 0, "the synthetic data never triggers a history reset: the test is weak");
    CHECK(max_n5 == FEATURE_FORM_WINDOW, "the form window is %d", FEATURE_FORM_WINDOW);
}

static void test_errors_and_edge_cases(void)
{
    FeatureRow *r = NULL;
    size_t n = 7;
    char error[200];

    CHECK(feature_build(NULL, 0, &r, &n, NULL, error, sizeof error) == 0 && r == NULL && n == 0, "empty input is fine");

    HistoricalMatch bad_date = mk("e1", "2020-13-01", "A", "B", 1, 0);
    CHECK(feature_build(&bad_date, 1, &r, &n, NULL, error, sizeof error) == -1 && strstr(error, "e1") != NULL && r == NULL && n == 0,
          "bad date: '%s'", error);

    HistoricalMatch same_team = mk("e2", "2020-01-01", "A", "A", 1, 0);
    CHECK(feature_build(&same_team, 1, &r, &n, NULL, error, sizeof error) == -1, "home == away");

    HistoricalMatch negative = mk("e3", "2020-01-01", "A", "B", -1, 0);
    CHECK(feature_build(&negative, 1, &r, &n, NULL, error, sizeof error) == -1, "negative goals");

    HistoricalMatch bad_result = mk("e4", "2020-01-01", "A", "B", 1, 0);
    bad_result.result = '?';
    CHECK(feature_build(&bad_result, 1, &r, &n, NULL, error, sizeof error) == -1, "bad result");

    CHECK(feature_build(NULL, 1, &r, &n, NULL, error, sizeof error) == -1, "NULL list with a count");
    CHECK(feature_build(&bad_date, 1, NULL, &n, NULL, error, sizeof error) == -1, "no output pointer");

    HistoricalMatch one = mk("e5", "2020-01-01", "A", "B", 1, 0);
    CHECK(feature_build(&one, 1, &r, &n, NULL, NULL, 0) == 0 && n == 1, "NULL error buffer and NULL report are accepted");
    free(r);

    /* the input is not changed */
    HistoricalMatch twice[2] = { mk("x2", "2020-02-01", "A", "B", 1, 0), mk("x1", "2020-01-01", "B", "A", 2, 2) };
    HistoricalMatch copy[2];
    memcpy(copy, twice, sizeof twice);
    r = build_or_die(twice, 2, &n, NULL);
    CHECK(memcmp(copy, twice, sizeof twice) == 0, "the input array must not be changed");
    CHECK(strcmp(r[0].match_id, "x1") == 0 && strcmp(r[1].match_id, "x2") == 0, "output is sorted by date");
    free(r);

    /* two matches with the same date and id order by id */
    HistoricalMatch same_day[2] = { mk("z2", "2020-01-01", "A", "B", 1, 0), mk("z1", "2020-01-01", "C", "D", 1, 0) };
    r = build_or_die(same_day, 2, &n, NULL);
    CHECK(strcmp(r[0].match_id, "z1") == 0, "same date: ordered by match_id");
    free(r);
}

static void test_csv_output(void)
{
    size_t n, rows;
    HistoricalMatch *m = synthetic(3, &n);
    FeatureRow *r = build_or_die(m, n, &rows, NULL);
    char error[300];

    CHECK(feature_write_csv(CSV_TMP, r, rows, error, sizeof error) == 0, "%s", error);
    CHECK(feature_write_csv("no_such_folder_xyz/out.csv", r, rows, error, sizeof error) == -1 && error[0] != '\0', "unwritable path");

    CsvReader *reader = csv_open(CSV_TMP, error, sizeof error);
    CHECK(reader != NULL, "%s", error);

    if (reader != NULL)
    {
        int col[FEATURE_COLUMN_COUNT];
        const char *names[FEATURE_COLUMN_COUNT];

        for (int c = 0; c < FEATURE_COLUMN_COUNT; c++)
            names[c] = feature_column_name(c);

        CHECK(csv_require_columns(reader, names, col, FEATURE_COLUMN_COUNT, error, sizeof error) == 0, "%s", error);

        /* the columns are in the documented order */
        for (int c = 0; c < FEATURE_COLUMN_COUNT; c++)
            CHECK(col[c] == c, "column %s is at position %d", names[c], col[c]);

        size_t read = 0, bad = 0, empty_cells = 0;
        int status;

        while ((status = csv_next(reader, error, sizeof error)) == 1 && read < rows)
        {
            const FeatureRow *row = &r[read++];

            if (strcmp(csv_get(reader, FC_MATCH_ID), row->match_id) != 0 || strcmp(csv_get(reader, FC_DATE), row->date) != 0 ||
                strcmp(csv_get(reader, FC_HOME_TEAM), row->home_team) != 0 || csv_get(reader, FC_RESULT)[0] != row->result)
                bad++;

            for (int c = FC_H_N5; c < FC_RESULT; c++)
            {
                double expected, parsed;
                bool present = feature_value(row, c, &expected);
                const char *cell = csv_get(reader, c);

                if (!present)
                {
                    empty_cells++;
                    bad += cell[0] != '\0';
                }
                else if (!csv_parse_double(cell, &parsed) || fabs(parsed - expected) > 1e-9)
                    bad++;
            }
        }

        CHECK(status == 0 && read == rows, "read %zu of %zu rows (status %d)", read, rows, status);
        CHECK(bad == 0, "%zu cells differ between the rows and the file", bad);
        CHECK(empty_cells > 0, "some cells must be empty (missing values)");
        csv_close(reader);
    }

    remove(CSV_TMP);
    free(r);
    free(m);
}

static void test_split_and_statistics(void)
{
    CHECK(feature_split_of(1992) == SPLIT_TRAIN && feature_split_of(2015) == SPLIT_TRAIN, "train boundary");
    CHECK(feature_split_of(2016) == SPLIT_VALIDATION && feature_split_of(2020) == SPLIT_VALIDATION, "validation boundary");
    CHECK(feature_split_of(2021) == SPLIT_TEST && feature_split_of(2025) == SPLIT_TEST, "test boundary");
    CHECK(strcmp(split_name(SPLIT_TRAIN), "train") == 0 && strcmp(split_name(SPLIT_VALIDATION), "validation") == 0 &&
          strcmp(split_name(SPLIT_TEST), "test") == 0, "split names");

    FeatureRow rows[5];
    memset(rows, 0, sizeof rows);

    for (int i = 0; i < 5; i++)
    {
        rows[i].h_n5 = rows[i].a_n5 = 5;
        rows[i].h_home_n10 = rows[i].a_away_n10 = 3;
        rows[i].h2h_n = 2;
        rows[i].h_pts5 = rows[i].a_pts5 = 5;
        rows[i].h_rest_days = rows[i].a_rest_days = 7;
        rows[i].result = "HDAHD"[i];
    }

    rows[0].season_start = 2015; copy_text(rows[0].date, DATE_SIZE, "2016-05-01");
    rows[1].season_start = 2016; copy_text(rows[1].date, DATE_SIZE, "2016-08-20");
    rows[2].season_start = 2020; copy_text(rows[2].date, DATE_SIZE, "2021-05-01");
    rows[3].season_start = 2021; copy_text(rows[3].date, DATE_SIZE, "2021-08-14");
    rows[4].season_start = 2021; copy_text(rows[4].date, DATE_SIZE, "2021-08-15");
    rows[4].a_n5 = 4;                                       /* not enough history: excluded */
    rows[1].h2h_n = 0; rows[1].h2h_missing = true; rows[1].h2h_ppg = rows[1].h2h_gd = NAN;
    rows[2].a_away_n10 = 0; rows[2].a_away_missing = true; rows[2].a_away_ppg10 = rows[2].a_away_gd10 = NAN;

    for (int i = 0; i < 5; i++)
    {
        /* fill the remaining numbers so that only the cases above are missing */
        if (!rows[i].h2h_missing) rows[i].h2h_ppg = rows[i].h2h_gd = 0;
        if (!rows[i].a_away_missing) rows[i].a_away_ppg10 = rows[i].a_away_gd10 = 0;
        rows[i].h_gf5 = rows[i].a_gf5 = rows[i].h_ga5 = rows[i].a_ga5 = rows[i].h_gd5 = rows[i].a_gd5 = 0;
        rows[i].h_home_ppg10 = rows[i].h_home_gd10 = 0;
    }

    FeatureSplitStats st[SPLIT_COUNT];
    feature_split_stats(rows, 5, st);

    CHECK(st[SPLIT_TRAIN].rows == 1 && st[SPLIT_VALIDATION].rows == 2 && st[SPLIT_TEST].rows == 2, "rows per split");
    CHECK(st[SPLIT_TEST].usable == 1 && st[SPLIT_TEST].excluded == 1, "the row with a_n5=4 is excluded");
    CHECK(st[SPLIT_TRAIN].result_all[0] == 1, "train: one home win");
    CHECK(st[SPLIT_VALIDATION].result_all[1] == 1 && st[SPLIT_VALIDATION].result_all[2] == 1, "validation: one draw, one away win");
    CHECK(st[SPLIT_TEST].result_all[0] == 1 && st[SPLIT_TEST].result_all[1] == 1 && st[SPLIT_TEST].result_usable[0] == 1 &&
          st[SPLIT_TEST].result_usable[1] == 0, "test: all rows vs usable rows");
    CHECK(st[SPLIT_VALIDATION].missing_usable[FC_H2H_PPG] == 1 && st[SPLIT_VALIDATION].missing_usable[FC_A_AWAY_PPG10] == 1 &&
          st[SPLIT_VALIDATION].missing_usable[FC_H_HOME_PPG10] == 0, "missing values among usable rows");
    CHECK(st[SPLIT_VALIDATION].missing_usable[FC_H2H_MISSING] == 0, "an indicator column is never missing");
    CHECK(st[SPLIT_TRAIN].first_season == 2015 && st[SPLIT_TEST].first_season == 2021 && st[SPLIT_TEST].last_season == 2021, "seasons");
    CHECK(strcmp(st[SPLIT_TEST].first_date, "2021-08-14") == 0 && strcmp(st[SPLIT_TEST].last_date, "2021-08-15") == 0, "dates");

    size_t counts[FEATURE_COLUMN_COUNT];
    feature_missing_counts(rows, 5, counts);
    CHECK(counts[FC_H2H_PPG] == 1 && counts[FC_A_AWAY_GD10] == 1 && counts[FC_H_PTS5] == 0, "missing counts over all rows");
}

static const char *g_folder = "data/external/pl_history_dashboard";

static bool file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;
    fclose(f);
    return true;
}

static void test_real_matches(void)
{
    char path[512], error[300];
    snprintf(path, sizeof path, "%s/matches.csv", g_folder);

    if (!file_exists(path))
    {
        printf("    skipped: %s not found\n", path);
        return;
    }

    HistoricalMatch *m = NULL;
    size_t n = 0;
    HistoricalLoadReport lr;
    CHECK(historical_load_matches(path, &m, &n, &lr, error, sizeof error) == 0, "%s", error);
    CHECK(n == 13166, "expected all 13,166 matches, got %zu", n);

    FeatureBuildReport rep;
    size_t rows_n;
    FeatureRow *rows = build_or_die(m, n, &rows_n, &rep);

    CHECK(rows_n == n && rep.rows == n, "one feature row per match");
    printf("    %zu rows, %zu distinct dates, %zu history resets\n", rows_n, rep.dates, rep.history_resets);

    int bad = oracle_check_all(m, n, rows, rows_n);
    CHECK(bad == 0, "%d differences between the builder and the naive oracle on the real data", bad);

    /* the real files: every row of the first matchday has no history; sanity ranges */
    size_t first_day_no_history = 0, out_of_range = 0, usable_wrong = 0, sorted_bad = 0;

    for (size_t i = 0; i < rows_n; i++)
    {
        const FeatureRow *r = &rows[i];

        if (i > 0 && strcmp(rows[i - 1].date, r->date) > 0)
            sorted_bad++;

        if (strcmp(r->date, rows[0].date) == 0)
            first_day_no_history += r->h_n5 == 0 && r->a_n5 == 0 && r->h_rest_days == FEATURE_MISSING_DAYS;

        out_of_range += r->h_n5 < 0 || r->h_n5 > 5 || r->a_n5 > 5 || r->h_home_n10 > 10 || r->a_away_n10 > 10 || r->h2h_n > 5;
        out_of_range += r->h_rest_days > 60 || r->a_rest_days > 60;
        out_of_range += (!isnan(r->h_home_ppg10) && (r->h_home_ppg10 < 0 || r->h_home_ppg10 > 3)) ||
                        (!isnan(r->a_away_ppg10) && (r->a_away_ppg10 < 0 || r->a_away_ppg10 > 3)) ||
                        (!isnan(r->h_pts5) && (r->h_pts5 < 0 || r->h_pts5 > 15));

        if (feature_is_usable(r))
            usable_wrong += r->h_n5 != 5 || r->a_n5 != 5;
    }

    CHECK(sorted_bad == 0, "output is not in date order");
    CHECK(first_day_no_history >= 1, "the very first matchday has no history");
    CHECK(out_of_range == 0, "%zu values outside their range", out_of_range);
    CHECK(usable_wrong == 0, "usable rows must have n5 == 5 for both teams");

    /* split statistics are calculated, not assumed */
    FeatureSplitStats st[SPLIT_COUNT];
    feature_split_stats(rows, rows_n, st);
    size_t sum_rows = 0, sum_usable = 0, sum_excluded = 0;

    for (int s = 0; s < SPLIT_COUNT; s++)
    {
        sum_rows += st[s].rows;
        sum_usable += st[s].usable;
        sum_excluded += st[s].excluded;
        CHECK(st[s].result_all[0] + st[s].result_all[1] + st[s].result_all[2] == st[s].rows, "%s: H+D+A = rows", split_name((SplitId)s));
        CHECK(st[s].result_usable[0] + st[s].result_usable[1] + st[s].result_usable[2] == st[s].usable, "%s: usable H+D+A", split_name((SplitId)s));
        CHECK(st[s].rows > 0 && st[s].usable > 0, "%s must not be empty", split_name((SplitId)s));
        printf("    %-10s seasons %d..%d  rows %zu  usable %zu  excluded %zu  usable H/D/A %zu/%zu/%zu\n",
               split_name((SplitId)s), st[s].first_season, st[s].last_season, st[s].rows, st[s].usable, st[s].excluded,
               st[s].result_usable[0], st[s].result_usable[1], st[s].result_usable[2]);
    }

    CHECK(sum_rows == n && sum_usable + sum_excluded == n, "the three splits partition all matches");
    CHECK(strcmp(st[SPLIT_TRAIN].last_date, st[SPLIT_VALIDATION].first_date) < 0 &&
          strcmp(st[SPLIT_VALIDATION].last_date, st[SPLIT_TEST].first_date) < 0, "splits are in chronological order without overlap");

    /* usable rows never have a missing form value or a missing rest day */
    for (int s = 0; s < SPLIT_COUNT; s++)
        for (int c = FC_H_PTS5; c <= FC_A_GD5; c++)
            CHECK(st[s].missing_usable[c] == 0, "%s: %s is missing in usable rows", split_name((SplitId)s), feature_column_name(c));

    /* the generated file */
    CHECK(feature_write_csv(CSV_TMP, rows, rows_n, error, sizeof error) == 0, "%s", error);
    CsvReader *reader = csv_open(CSV_TMP, error, sizeof error);
    size_t lines = 0;
    if (reader != NULL)
    {
        while (csv_next(reader, error, sizeof error) == 1)
            lines++;
        csv_close(reader);
    }
    CHECK(lines == n, "feature file has %zu data lines, expected %zu", lines, n);
    remove(CSV_TMP);

    free(rows);
    free(m);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        g_folder = argv[1];

    run_test("calendar",                                   test_dates);
    run_test("columns and roles",                          test_columns);
    run_test("hand-computed scenario",                     test_hand_scenario);
    run_test("head-to-head: view and window",              test_h2h_perspective_and_window);
    run_test("history reset after more than 365 days",     test_reset_after_long_absence);
    run_test("same-date matches do not see each other",    test_same_date_matches);
    run_test("a changed score only affects the future",    test_changing_a_score_only_affects_the_future);
    run_test("input order does not matter",                test_input_order_does_not_matter);
    run_test("builder equals naive oracle (synthetic)",    test_oracle_on_synthetic_data);
    run_test("errors and edge cases",                      test_errors_and_edge_cases);
    run_test("CSV output",                                 test_csv_output);
    run_test("split and statistics",                       test_split_and_statistics);
    run_test("real data: all matches",                     test_real_matches);

    return test_summary();
}