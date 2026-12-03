/*
 * Tests for feature_builder_v2.c and market_features.c (version-2 features).
 *
 * The central test compares the builder with a deliberately naive ORACLE
 * written in this file: for every match it scans all earlier matches with plain
 * loops and recomputes every new column from scratch. The oracle shares no code
 * with the builder: it has its own calendar, its own team numbering and its own
 * history-reset rule.
 *
 * Usage:   test_features_v2 [folder with the real matches.csv]
 * If <folder>/matches.csv exists (default data/external/pl_history_dashboard) the
 * oracle also runs on all real matches. The file is only read.
 *
 * Exit code: 0 = all checks passed, 1 = at least one failed.
 */

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "feature_builder.h"
#include "feature_builder_v2.h"
#include "historical_data.h"
#include "market_features.h"
#include "test_util.h"

#define CSV_TMP "test_tmp_features_v2.csv"
#define MARKET_TMP "test_tmp_features_v2_market.csv"

static const char *g_real_folder = "data/external/pl_history_dashboard";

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

/* Independent calendar (days from civil, H. Hinnant). */
static long days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153L * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(long z, int *y, int *m, int *d)
{
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long yy = yoe + era * 400;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yy + (*m <= 2));
}

static long day_of(const char *iso)
{
    int y = 0, m = 0, d = 0;
    sscanf(iso, "%d-%d-%d", &y, &m, &d);
    return days_from_civil(y, m, d);
}

typedef struct { unsigned long long s; } Rng;

static unsigned rng_next(Rng *r)
{
    r->s ^= r->s << 13;
    r->s ^= r->s >> 7;
    r->s ^= r->s << 17;
    return (unsigned)(r->s >> 16);
}

static int g_sort_dummy;

static int cmp_date_id(const void *a, const void *b)
{
    const HistoricalMatch *x = a, *y = b;
    int c = strcmp(x->date, y->date);
    (void)g_sort_dummy;
    return c != 0 ? c : strcmp(x->match_id, y->match_id);
}

/* Random league with absences longer than a year, several matches per date, a team twice on one date, and odds. */
static size_t gen_dataset(unsigned seed, int teams, size_t count, int first_year, HistoricalMatch *out)
{
    Rng rng = { 88172645463325252ULL ^ ((unsigned long long)seed * 2654435761ULL) };
    long base = days_from_civil(first_year, 8, 1);
    long pool[200];
    int pool_n = 150;

    for (int i = 0; i < pool_n; i++)
        pool[i] = (long)(rng_next(&rng) % 1900);

    long absent_from[16], absent_to[16];

    for (int t = 0; t < teams; t++)
    {
        absent_from[t] = (long)(rng_next(&rng) % 1200);
        absent_to[t] = absent_from[t] + ((rng_next(&rng) % 3 == 0) ? 380 : 40);
    }

    for (size_t i = 0; i < count; i++)
    {
        long day = pool[rng_next(&rng) % (unsigned)pool_n];
        int h, a;
        int tries = 0;

        do
        {
            h = (int)(rng_next(&rng) % (unsigned)teams);
            a = (int)(rng_next(&rng) % (unsigned)teams);
            tries++;
        }
        while ((h == a || (day >= absent_from[h] && day < absent_to[h]) || (day >= absent_from[a] && day < absent_to[a])) && tries < 200);

        if (h == a)
            a = (h + 1) % teams;

        int y, m, d;
        char date[DATE_SIZE], id[HIST_ID_SIZE], hn[TEAM_NAME_SIZE], an[TEAM_NAME_SIZE];
        static const int GOALS[20] = {0,0,0,0,0,0,1,1,1,1,1,1,1,2,2,2,2,3,3,4};

        civil_from_days(base + day, &y, &m, &d);
        snprintf(date, sizeof date, "%04d-%02d-%02d", y, m, d);
        snprintf(id, sizeof id, "G%02u-%04u", seed % 100, (unsigned)(i % 10000));
        snprintf(hn, sizeof hn, "T%d", h);
        snprintf(an, sizeof an, "T%d", a);

        out[i] = mk(id, date, hn, an, GOALS[rng_next(&rng) % 20], GOALS[rng_next(&rng) % 20]);

        unsigned r = rng_next(&rng) % 10;

        if (r < 7)
        {
            out[i].has_odds = true;
            out[i].odds_home = 1.2 + (rng_next(&rng) % 500) / 100.0;
            out[i].odds_draw = 2.5 + (rng_next(&rng) % 200) / 100.0;
            out[i].odds_away = 1.2 + (rng_next(&rng) % 600) / 100.0;
        }
        else if (r < 8)
        {
            out[i].has_odds = false;       /* the loader turns odds <= 1 into "no odds" */
        }
    }

    return count;
}

static FeatureRowV2 *build_v2(const HistoricalMatch *m, size_t n, size_t *rows_n, FeatureBuildReport *report)
{
    FeatureRowV2 *rows = NULL;
    char error[200] = "";
    int rc = feature2_build(m, n, &rows, rows_n, report, error, sizeof error);

    CHECK(rc == 0, "feature2_build failed: %s", error);
    return rc == 0 ? rows : NULL;
}

static MarketRow *build_market(const HistoricalMatch *m, size_t n, size_t *rows_n)
{
    MarketRow *rows = NULL;
    char error[200] = "";
    int rc = market_build(m, n, &rows, rows_n, error, sizeof error);

    CHECK(rc == 0, "market_build failed: %s", error);
    return rc == 0 ? rows : NULL;
}

/* All feature columns of the new part and of version 1 (not the target). */
static bool same_features(const FeatureRowV2 *a, const FeatureRowV2 *b)
{
    if (strcmp(a->v1.match_id, b->v1.match_id) != 0 || strcmp(a->v1.date, b->v1.date) != 0 ||
        strcmp(a->v1.home_team, b->v1.home_team) != 0 || strcmp(a->v1.away_team, b->v1.away_team) != 0)
        return false;

    for (int c = F2C_V1_FIRST; c < F2C_RESULT; c++)
    {
        double x = 0, y = 0;
        bool hx = feature2_value(a, c, &x), hy = feature2_value(b, c, &y);

        if (hx != hy || (hx && !near(x, y)))
            return false;
    }

    return true;
}

static int index_of(const FeatureRowV2 *rows, size_t n, const char *id)
{
    for (size_t i = 0; i < n; i++)
        if (strcmp(rows[i].v1.match_id, id) == 0)
            return (int)i;

    return -1;
}

/* ------------------------------------------------------------------ */
/* The oracle                                                         */
/* ------------------------------------------------------------------ */

typedef struct { int gf, ga; bool home; long day; } Ev;
typedef struct { int n, points, gf, ga, draws, low; } S;

static S stats_of(const Ev *e, int from, int to)
{
    S s = {0, 0, 0, 0, 0, 0};

    for (int i = from; i < to; i++)
    {
        s.n++;
        s.points += e[i].gf > e[i].ga ? 3 : (e[i].gf == e[i].ga ? 1 : 0);
        s.gf += e[i].gf;
        s.ga += e[i].ga;
        s.draws += e[i].gf == e[i].ga;
        s.low += e[i].gf + e[i].ga <= 2;
    }

    return s;
}

static double rat(int a, int b) { return b > 0 ? (double)a / b : NAN; }
static double absdiff(double a, double b) { return (isnan(a) || isnan(b)) ? NAN : fabs(a - b); }

/* The team's usable history before `today`: events [*start, len). */
static int usable_start(const Ev *e, int len, long today)
{
    if (len == 0)
        return 0;

    if (today - e[len - 1].day > 365)
        return len;                      /* previous match too long ago: nothing counts */

    int s = 0;

    for (int t = 1; t < len; t++)
        if (e[t].day - e[t - 1].day > 365)
            s = t;                       /* the history starts after the last long gap */

    return s;
}

typedef struct
{
    int count;
    const HistoricalMatch *m;           /* sorted by (date, id) */
    int *hid, *aid;
    long *day;
    Ev *buf_h, *buf_a, *buf_v;
} Oracle;

static void oracle_init(Oracle *o, const HistoricalMatch *sorted, int count)
{
    char names[400][TEAM_NAME_SIZE];
    int nn = 0;

    o->count = count;
    o->m = sorted;
    o->hid = malloc((size_t)count * sizeof(int));
    o->aid = malloc((size_t)count * sizeof(int));
    o->day = malloc((size_t)count * sizeof(long));
    o->buf_h = malloc((size_t)count * sizeof(Ev));
    o->buf_a = malloc((size_t)count * sizeof(Ev));
    o->buf_v = malloc((size_t)count * sizeof(Ev));

    for (int i = 0; i < count; i++)
    {
        const char *pair[2] = { sorted[i].home_team, sorted[i].away_team };
        int id[2];

        for (int k = 0; k < 2; k++)
        {
            int f = -1;

            for (int t = 0; t < nn; t++)
                if (strcmp(names[t], pair[k]) == 0)
                    f = t;

            if (f < 0)
            {
                memcpy(names[nn], pair[k], TEAM_NAME_SIZE);
                f = nn++;
            }

            id[k] = f;
        }

        o->hid[i] = id[0];
        o->aid[i] = id[1];
        o->day[i] = day_of(sorted[i].date);
    }
}

static void oracle_free(Oracle *o)
{
    free(o->hid); free(o->aid); free(o->day); free(o->buf_h); free(o->buf_a); free(o->buf_v);
}

static int events_of(const Oracle *o, int team, int prefix, Ev *out)
{
    int len = 0;

    for (int j = 0; j < prefix; j++)
    {
        if (o->hid[j] == team)
            out[len++] = (Ev){ o->m[j].home_goals, o->m[j].away_goals, true, o->day[j] };
        else if (o->aid[j] == team)
            out[len++] = (Ev){ o->m[j].away_goals, o->m[j].home_goals, false, o->day[j] };
    }

    return len;
}

/* last `window` events with home == want, among [s, len) */
static S venue_stats(const Ev *e, int s, int len, bool want, int window, Ev *tmp)
{
    int k = 0;

    for (int i = s; i < len; i++)
        if (e[i].home == want)
            tmp[k++] = e[i];

    return stats_of(tmp, k > window ? k - window : 0, k);
}

/* Recomputes every new column (and the version-1 inputs the gaps need) of sorted match k. */
static void oracle_row(Oracle *o, int k, FeatureRowV2 *r)
{
    int prefix = k;

    while (prefix > 0 && strcmp(o->m[prefix - 1].date, o->m[k].date) == 0)
        prefix--;                        /* only dates strictly before */

    long today = o->day[k];
    int h = o->hid[k], a = o->aid[k];
    int lh = events_of(o, h, prefix, o->buf_h), la = events_of(o, a, prefix, o->buf_a);
    int sh = usable_start(o->buf_h, lh, today), sa = usable_start(o->buf_a, la, today);
    const Ev *eh = o->buf_h, *ea = o->buf_a;

#define LAST(e, s, len, w) stats_of(e, (len) - (s) > (w) ? (len) - (w) : (s), len)
    S h5 = LAST(eh, sh, lh, 5), a5 = LAST(ea, sa, la, 5);
    S h10 = LAST(eh, sh, lh, 10), a10 = LAST(ea, sa, la, 10);
    S h20 = LAST(eh, sh, lh, 20), a20 = LAST(ea, sa, la, 20);
#undef LAST
    S hv = venue_stats(eh, sh, lh, true, 10, o->buf_v);
    S av = venue_stats(ea, sa, la, false, 10, o->buf_v);

    memset(r, 0, sizeof *r);
    r->h_n10 = h10.n; r->a_n10 = a10.n; r->h_n20 = h20.n; r->a_n20 = a20.n;
    r->h_dr5 = rat(h5.draws, h5.n); r->a_dr5 = rat(a5.draws, a5.n);
    r->h_dr10 = rat(h10.draws, h10.n); r->a_dr10 = rat(a10.draws, a10.n);
    r->h_home_dr10 = rat(hv.draws, hv.n); r->a_away_dr10 = rat(av.draws, av.n);

    /* version-1 quantities, recomputed independently, for the gaps */
    double hp5 = h5.n ? h5.points : NAN, ap5 = a5.n ? a5.points : NAN;
    double hg5 = rat(h5.gf - h5.ga, h5.n), ag5 = rat(a5.gf - a5.ga, a5.n);

    r->gap_pts5 = absdiff(hp5, ap5);
    r->gap_gd5 = absdiff(hg5, ag5);
    r->gap_venue_ppg10 = absdiff(rat(hv.points, hv.n), rat(av.points, av.n));
    r->gap_venue_gd10 = absdiff(rat(hv.gf - hv.ga, hv.n), rat(av.gf - av.ga, av.n));
    r->gap_ppg20 = absdiff(rat(h20.points, h20.n), rat(a20.points, a20.n));
    r->gap_gd20 = absdiff(rat(h20.gf - h20.ga, h20.n), rat(a20.gf - a20.ga, a20.n));

    r->h_gf10 = rat(h10.gf, h10.n); r->a_gf10 = rat(a10.gf, a10.n);
    r->h_ga10 = rat(h10.ga, h10.n); r->a_ga10 = rat(a10.ga, a10.n);
    r->h_low10 = rat(h10.low, h10.n); r->a_low10 = rat(a10.low, a10.n);

    /* head-to-head: the last 10 previous meetings, any venue, never reset */
    int flags[4000], nf = 0;

    for (int j = 0; j < prefix; j++)
        if ((o->hid[j] == h && o->aid[j] == a) || (o->hid[j] == a && o->aid[j] == h))
            flags[nf++] = o->m[j].home_goals == o->m[j].away_goals;

    int from = nf > 10 ? nf - 10 : 0, dr = 0;

    for (int i = from; i < nf; i++)
        dr += flags[i];

    r->h2h10_n = nf - from;
    r->h2h10_dr = rat(dr, nf - from);

    /* league: the last 760 previous matches */
    int lf = prefix > 760 ? prefix - 760 : 0, ld = 0;

    for (int j = lf; j < prefix; j++)
        ld += o->m[j].home_goals == o->m[j].away_goals;

    r->lg_n = prefix - lf;
    r->lg_dr760 = (prefix - lf) >= 100 ? rat(ld, prefix - lf) : NAN;
}

/* Compares the builder with the oracle for every match; one CHECK per row. Returns the number of mismatching rows. */
static int compare_with_oracle(const HistoricalMatch *input, size_t n, const char *label)
{
    HistoricalMatch *sorted = malloc(n * sizeof *sorted);
    memcpy(sorted, input, n * sizeof *sorted);
    qsort(sorted, n, sizeof *sorted, cmp_date_id);

    size_t rows_n = 0;
    FeatureRowV2 *rows = build_v2(sorted, n, &rows_n, NULL);
    int bad = 0;

    CHECK(rows != NULL && rows_n == n, "%s: wrong row count", label);

    if (rows != NULL && rows_n == n)
    {
        Oracle o;
        oracle_init(&o, sorted, (int)n);

        for (size_t k = 0; k < n; k++)
        {
            FeatureRowV2 want;
            bool ok = strcmp(rows[k].v1.match_id, sorted[k].match_id) == 0;

            oracle_row(&o, (int)k, &want);

            for (int c = F2C_H_N10; ok && c < F2C_RESULT; c++)
            {
                double x = 0, y = 0;
                bool hx = feature2_value(&rows[k], c, &x), hy = feature2_value(&want, c, &y);

                if (hx != hy || (hx && !near(x, y)))
                {
                    ok = false;

                    if (bad < 5)
                        printf("    %s: row %s column %s: builder %g (%d), oracle %g (%d)\n", label, sorted[k].match_id,
                               feature2_column_name(c), x, hx, y, hy);
                }
            }

            CHECK(ok, "%s: row %s differs from the oracle", label, sorted[k].match_id);
            bad += !ok;
        }

        oracle_free(&o);
    }

    free(rows);
    free(sorted);
    return bad;
}

/* ------------------------------------------------------------------ */
/* Tests                                                              */
/* ------------------------------------------------------------------ */

static void test_schema(void)
{
    int inputs = 0, groups[F2G_COUNT] = {0}, diag = 0;

    CHECK(FEATURE2_COLUMN_COUNT == 56, "expected 56 columns, got %d", FEATURE2_COLUMN_COUNT);

    for (int c = 0; c < FEATURE2_COLUMN_COUNT; c++)
    {
        FeatureRole role = feature2_column_role(c);

        inputs += role == FEATURE_ROLE_INPUT;
        diag += role == FEATURE_ROLE_DIAGNOSTIC;

        if (role == FEATURE_ROLE_INPUT)
            groups[feature2_column_group(c)]++;

        for (int d = c + 1; d < FEATURE2_COLUMN_COUNT; d++)
            CHECK(strcmp(feature2_column_name(c), feature2_column_name(d)) != 0, "duplicate column name %s", feature2_column_name(c));

        const char *name = feature2_column_name(c);
        CHECK(strstr(name, "odds") == NULL && strncmp(name, "ip_", 3) != 0 && strstr(name, "overround") == NULL &&
              strstr(name, "margin") == NULL, "odds-free file has an odds column: %s", name);
    }

    CHECK(inputs == 43, "43 model inputs expected, got %d", inputs);
    CHECK(diag == 7, "7 diagnostic columns expected (h_n5, a_n5, 5 new), got %d", diag);
    CHECK(groups[F2G_V1] == 22 && groups[F2G_DR] == 6 && groups[F2G_GAP] == 6 && groups[F2G_LOW] == 6 &&
          groups[F2G_H2H] == 2 && groups[F2G_LG] == 1, "group sizes wrong");

    for (int c = 0; c < F2C_H_N10; c++)
        CHECK(strcmp(feature2_column_name(c), feature_column_name(c)) == 0 && feature2_column_role(c) == feature_column_role(c),
              "version-1 column %d changed", c);

    CHECK(feature2_column_role(F2C_RESULT) == FEATURE_ROLE_TARGET && F2C_RESULT == FEATURE2_COLUMN_COUNT - 1, "result must be the last column");
    CHECK(feature2_column_role(FC_H_N5) == FEATURE_ROLE_DIAGNOSTIC && feature2_column_role(FC_A_N5) == FEATURE_ROLE_DIAGNOSTIC, "h_n5 and a_n5 must stay diagnostic");

    /* the market file */
    int m_inputs = 0, m_diag = 0;

    for (int c = 0; c < MARKET_COLUMN_COUNT; c++)
    {
        m_inputs += market_column_role(c) == FEATURE_ROLE_INPUT;
        m_diag += market_column_role(c) == FEATURE_ROLE_DIAGNOSTIC;
    }

    CHECK(MARKET_COLUMN_COUNT == 9 && m_inputs == 3 && m_diag == 3, "market schema wrong");
    CHECK(market_column_role(MC_OVERROUND) == FEATURE_ROLE_DIAGNOSTIC, "overround must be a diagnostic, never an input");
}

static void test_hand_cases(void)
{
    /* A and B draw twice, then A beats C 3-0. Everything below is computed by hand. */
    HistoricalMatch m[] = {
        mk("a1", "2005-08-13", "A", "B", 1, 1),     /* draw, total 2 goals: low */
        mk("a2", "2005-08-20", "B", "A", 0, 0),     /* draw, 0 goals: low */
        mk("a3", "2005-08-27", "A", "C", 3, 0),     /* A wins, 3 goals: not low */
        mk("a4", "2005-09-03", "A", "B", 2, 1),     /* the match under test: A's history is a1,a2,a3 */
    };
    size_t n = 0;
    FeatureRowV2 *r = build_v2(m, 4, &n, NULL);

    if (r == NULL || n != 4)
    {
        free(r);
        return;
    }

    int i = index_of(r, n, "a4");
    const FeatureRowV2 *x = &r[i];

    /* A (home) before a4: a1 draw 1-1 (home), a2 draw 0-0 (away), a3 win 3-0 (home) */
    CHECK(x->h_n10 == 3 && x->h_n20 == 3, "A has 3 previous matches");
    CHECK(near(x->h_dr5, 2.0 / 3) && near(x->h_dr10, 2.0 / 3), "A draw share 2/3, got %g", x->h_dr5);
    CHECK(near(x->h_home_dr10, 0.5), "A home matches a1 (draw) and a3 (win): draw share 1/2, got %g", x->h_home_dr10);
    CHECK(near(x->h_gf10, 4.0 / 3) && near(x->h_ga10, 1.0 / 3), "A goals 4/3 scored, 1/3 conceded");
    CHECK(near(x->h_low10, 2.0 / 3), "two of three matches have at most 2 goals, got %g", x->h_low10);

    /* B (away) before a4: a1 draw 1-1 (away), a2 draw 0-0 (home) */
    CHECK(x->a_n10 == 2 && near(x->a_dr5, 1.0) && near(x->a_dr10, 1.0), "B drew both");
    CHECK(near(x->a_away_dr10, 1.0), "B's one away match was a draw");
    CHECK(near(x->a_gf10, 0.5) && near(x->a_ga10, 0.5) && near(x->a_low10, 1.0), "B goals and low-scoring share");

    /* gaps: A pts5 = 1+1+3 = 5, B pts5 = 2; A gd5 = (0+0+3)/3 = 1, B gd5 = 0 */
    CHECK(near(x->gap_pts5, 3.0) && near(x->gap_gd5, 1.0), "gap_pts5 3, gap_gd5 1, got %g %g", x->gap_pts5, x->gap_gd5);
    /* A at home: a1 1 point, a3 3 points -> ppg 2.0, gd (0+3)/2 = 1.5; B away: a1 1 point, gd 0 */
    CHECK(near(x->gap_venue_ppg10, 1.0) && near(x->gap_venue_gd10, 1.5), "venue gaps 1.0 and 1.5, got %g %g", x->gap_venue_ppg10, x->gap_venue_gd10);
    /* 20-window equals all history: A ppg 5/3, B ppg 1.0 -> 2/3; A gd 1, B gd 0 */
    CHECK(near(x->gap_ppg20, 5.0 / 3 - 1.0) && near(x->gap_gd20, 1.0), "20-match gaps");

    /* head-to-head: A-B met twice before (a1, a2), both draws */
    CHECK(x->h2h10_n == 2 && near(x->h2h10_dr, 1.0), "two meetings, both draws");

    /* league: 3 previous matches only, below the minimum of 100 */
    CHECK(x->lg_n == 3 && isnan(x->lg_dr760), "league context needs 100 matches");

    /* the very first match has nothing */
    const FeatureRowV2 *f = &r[index_of(r, n, "a1")];
    CHECK(f->h_n10 == 0 && f->a_n10 == 0 && f->h2h10_n == 0, "first match has no history");
    CHECK(isnan(f->h_dr5) && isnan(f->h_dr10) && isnan(f->h_gf10) && isnan(f->h_low10) && isnan(f->h2h10_dr) &&
          isnan(f->gap_ppg20) && isnan(f->gap_pts5), "first match: undefined values must be empty, not 0");

    /* low-scoring threshold: exactly 2 goals is low, 3 is not (a1 = 2 goals, a3 = 3 goals) */
    HistoricalMatch t[] = {
        mk("t1", "2005-08-13", "P", "Q", 1, 1),
        mk("t2", "2005-08-20", "P", "R", 2, 1),
        mk("t3", "2005-08-27", "P", "S", 0, 0),
    };
    size_t tn = 0;
    FeatureRowV2 *tr = build_v2(t, 3, &tn, NULL);

    if (tr != NULL)
    {
        CHECK(near(tr[2].h_low10, 0.5), "P: 1-1 is low, 2-1 is not: share 1/2, got %g", tr[2].h_low10);
        free(tr);
    }

    free(r);
}

static void test_oracle_synthetic(void)
{
    static HistoricalMatch data[400];

    for (unsigned seed = 1; seed <= 6; seed++)
    {
        size_t n = 220 + seed * 25;
        char label[40];

        gen_dataset(seed, 6 + (int)(seed % 3), n, 2005 + (int)(seed % 3), data);
        snprintf(label, sizeof label, "synthetic %u", seed);
        compare_with_oracle(data, n, label);
    }
}

static void test_oracle_real(void)
{
    char path[400], error[300];
    HistoricalMatch *m = NULL;
    size_t n = 0;
    HistoricalLoadReport lr;

    snprintf(path, sizeof path, "%s/matches.csv", g_real_folder);

    FILE *f = fopen(path, "rb");

    if (f == NULL)
    {
        printf("    (real matches.csv not found at %s: real-data checks skipped)\n", path);
        return;
    }

    fclose(f);

    if (historical_load_matches(path, &m, &n, &lr, error, sizeof error) != 0)
    {
        CHECK(false, "cannot load real matches: %s", error);
        return;
    }

    CHECK(n == 13166, "expected 13166 real matches, got %zu", n);
    int bad = compare_with_oracle(m, n, "real data");
    CHECK(bad == 0, "real data: %d rows differ from the oracle", bad);

    /* the odds-free rows and V1 agree on the real data, and so do the market rows */
    size_t rn = 0, v1n = 0;
    FeatureRowV2 *rows = build_v2(m, n, &rn, NULL);
    FeatureRow *v1 = NULL;

    if (rows != NULL && feature_build(m, n, &v1, &v1n, NULL, error, sizeof error) == 0)
    {
        bool ok = rn == v1n;

        for (size_t i = 0; ok && i < rn; i++)
        {
            ok = strcmp(rows[i].v1.match_id, v1[i].match_id) == 0 && rows[i].v1.result == v1[i].result;

            for (int c = FC_H_N5; ok && c < FC_RESULT; c++)
            {
                double x = 0, y = 0;
                bool hx = feature_value(&rows[i].v1, c, &x), hy = feature_value(&v1[i], c, &y);
                ok = hx == hy && (!hx || near(x, y));
            }

            /* the draw denominators are exactly V1's form window counts */
            ok = ok && rows[i].v1.h_n5 == (rows[i].h_n10 < 5 ? rows[i].h_n10 : 5) && rows[i].v1.a_n5 == (rows[i].a_n10 < 5 ? rows[i].a_n10 : 5);
        }

        CHECK(ok, "real data: version-1 columns inside the V2 rows differ from feature_build");
    }

    free(v1);
    free(rows);
    free(m);
}

static void test_v1_unchanged_synthetic(void)
{
    static HistoricalMatch data[300];

    for (unsigned seed = 11; seed <= 14; seed++)
    {
        size_t n = 260;
        gen_dataset(seed, 7, n, 2006, data);

        size_t rn = 0, v1n = 0;
        FeatureRowV2 *rows = build_v2(data, n, &rn, NULL);
        FeatureRow *v1 = NULL;
        char error[200];

        CHECK(feature_build(data, n, &v1, &v1n, NULL, error, sizeof error) == 0, "feature_build failed");

        bool ok = rows != NULL && v1 != NULL && rn == v1n;

        for (size_t i = 0; ok && i < rn; i++)
        {
            ok = strcmp(rows[i].v1.match_id, v1[i].match_id) == 0 && rows[i].v1.result == v1[i].result;

            for (int c = FC_H_N5; ok && c < FC_RESULT; c++)
            {
                double x = 0, y = 0;
                bool hx = feature_value(&rows[i].v1, c, &x), hy = feature_value(&v1[i], c, &y);
                ok = hx == hy && (!hx || near(x, y));
            }

            ok = ok && rows[i].v1.h_n5 == (rows[i].h_n10 < 5 ? rows[i].h_n10 : 5);
        }

        CHECK(ok, "synthetic %u: V1 columns differ from feature_build", seed);
        free(rows);
        free(v1);
    }
}

static void test_change_scores(void)
{
    static HistoricalMatch data[300];
    size_t n = 240;
    int later_changed_total = 0;

    gen_dataset(21, 7, n, 2005, data);

    size_t base_n = 0;
    FeatureRowV2 *base = build_v2(data, n, &base_n, NULL);

    for (size_t pick = 5; base != NULL && pick < n; pick += 17)
    {
        static HistoricalMatch changed[300];
        memcpy(changed, data, n * sizeof data[0]);

        HistoricalMatch *m = &changed[pick];

        /* flip draw/no-draw and change the goals */
        if (m->home_goals == m->away_goals)
            m->home_goals += 2;
        else
            m->away_goals = m->home_goals;

        m->result = m->home_goals > m->away_goals ? 'H' : m->home_goals == m->away_goals ? 'D' : 'A';

        size_t cn = 0;
        FeatureRowV2 *c = build_v2(changed, n, &cn, NULL);

        if (c == NULL || cn != base_n)
        {
            free(c);
            continue;
        }

        const char *date = data[pick].date;
        bool early_same = true;
        int later_changed = 0;

        for (size_t i = 0; i < base_n; i++)
        {
            bool same = same_features(&base[i], &c[i]);

            if (strcmp(base[i].v1.date, date) <= 0)
                early_same = early_same && same;
            else
                later_changed += !same;
        }

        CHECK(early_same, "changing the score of %s altered the features of an earlier or same-date match", data[pick].match_id);
        later_changed_total += later_changed;
        free(c);
    }

    CHECK(later_changed_total > 0, "no later match reacted to any score change: the test would be vacuous");
    free(base);
}

static void test_same_date(void)
{
    /* history first, then on one date: A-B, A-C (A plays twice) and D-E */
    HistoricalMatch base[] = {
        mk("h1", "2005-08-06", "A", "B", 2, 2),
        mk("h2", "2005-08-06", "C", "D", 0, 1),
        mk("h3", "2005-08-13", "A", "C", 1, 0),
        mk("h4", "2005-08-13", "B", "D", 3, 3),
        mk("s1", "2005-08-20", "A", "B", 1, 1),
        mk("s2", "2005-08-20", "A", "C", 0, 2),
        mk("s3", "2005-08-20", "D", "E", 4, 0),
        mk("l1", "2005-08-27", "A", "D", 1, 0),
    };
    size_t n0 = 0;
    FeatureRowV2 *b = build_v2(base, 8, &n0, NULL);

    if (b == NULL)
        return;

    const char *same_day[3] = { "s1", "s2", "s3" };

    for (int who = 0; who < 3; who++)
    {
        HistoricalMatch c[8];
        memcpy(c, base, sizeof base);

        HistoricalMatch *m = &c[4 + who];
        m->home_goals = m->home_goals == m->away_goals ? 3 : m->away_goals;     /* draw <-> win */
        m->result = m->home_goals > m->away_goals ? 'H' : m->home_goals == m->away_goals ? 'D' : 'A';

        size_t n1 = 0;
        FeatureRowV2 *x = build_v2(c, 8, &n1, NULL);

        if (x == NULL)
            continue;

        for (int other = 0; other < 3; other++)
        {
            int i = index_of(b, n0, same_day[other]), j = index_of(x, n1, same_day[other]);
            CHECK(i >= 0 && j >= 0 && same_features(&b[i], &x[j]),
                  "changing the result of %s changed the features of %s on the same date", same_day[who], same_day[other]);
        }

        /* it must reach the next date */
        int i = index_of(b, n0, "l1"), j = index_of(x, n1, "l1");
        CHECK(i >= 0 && j >= 0 && !same_features(&b[i], &x[j]), "the result of %s did not reach the next date", same_day[who]);
        free(x);
    }

    free(b);
}

static void test_shuffle(void)
{
    static HistoricalMatch data[300], shuffled[300];
    size_t n = 250;

    gen_dataset(31, 8, n, 2005, data);
    memcpy(shuffled, data, n * sizeof data[0]);

    Rng rng = { 12345 };

    for (size_t i = n - 1; i > 0; i--)
    {
        size_t j = rng_next(&rng) % (i + 1);
        HistoricalMatch t = shuffled[i];
        shuffled[i] = shuffled[j];
        shuffled[j] = t;
    }

    size_t an = 0, bn = 0, am = 0, bm = 0;
    FeatureRowV2 *a = build_v2(data, n, &an, NULL), *b = build_v2(shuffled, n, &bn, NULL);
    MarketRow *ma = build_market(data, n, &am), *mb = build_market(shuffled, n, &bm);

    bool ok = a != NULL && b != NULL && an == bn && am == bm && ma != NULL && mb != NULL;

    for (size_t i = 0; ok && i < an; i++)
    {
        ok = same_features(&a[i], &b[i]) && a[i].v1.result == b[i].v1.result;
        ok = ok && strcmp(ma[i].match_id, mb[i].match_id) == 0 && ma[i].has_odds == mb[i].has_odds &&
             near(ma[i].ip_h, mb[i].ip_h) && near(ma[i].ip_d, mb[i].ip_d) && near(ma[i].overround, mb[i].overround);
    }

    CHECK(ok, "shuffling the input changed the output");
    free(a); free(b); free(ma); free(mb);
}

static void test_reset_boundary(void)
{
    /* X-Y draw on 2000-01-01 (2000 is a leap year: 2000-12-31 is 365 days later, 2001-01-01 is 366) */
    HistoricalMatch keep[] = {
        mk("r1", "2000-01-01", "X", "Y", 1, 1),
        mk("r2", "2000-12-31", "X", "Z", 3, 0),
    };
    HistoricalMatch drop[] = {
        mk("r1", "2000-01-01", "X", "Y", 1, 1),
        mk("r2", "2001-01-01", "X", "Z", 3, 0),
    };
    size_t n = 0;
    FeatureRowV2 *a = build_v2(keep, 2, &n, NULL);
    FeatureRowV2 *b = build_v2(drop, 2, &n, NULL);

    CHECK(days_from_civil(2000, 12, 31) - days_from_civil(2000, 1, 1) == 365, "test calendar sanity");

    if (a != NULL)
    {
        int i = index_of(a, n, "r2");
        CHECK(a[i].h_n10 == 1 && a[i].h_n20 == 1 && near(a[i].h_dr10, 1.0), "gap of exactly 365 days keeps the history");
        free(a);
    }

    if (b != NULL)
    {
        int i = index_of(b, n, "r2");
        CHECK(b[i].h_n10 == 0 && b[i].h_n20 == 0 && isnan(b[i].h_dr10) && isnan(b[i].h_gf10) && isnan(b[i].gap_ppg20),
              "gap of 366 days drops the history");
        free(b);
    }

    /* head-to-head and league context are NOT reset: X-Y meet again 486 days later */
    HistoricalMatch h2h[] = {
        mk("q1", "2000-01-01", "X", "Y", 1, 1),
        mk("q2", "2001-05-01", "Y", "X", 0, 2),
    };
    size_t hn = 0;
    FeatureRowV2 *h = build_v2(h2h, 2, &hn, NULL);

    if (h != NULL)
    {
        int i = index_of(h, hn, "q2");
        CHECK(h[i].h_n10 == 0 && h[i].a_n10 == 0, "both teams' form history is dropped after 486 days");
        CHECK(h[i].h2h10_n == 1 && near(h[i].h2h10_dr, 1.0), "head-to-head must not be reset");
        CHECK(h[i].lg_n == 1, "league context must not be reset");
        free(h);
    }

    /* a team that plays twice on one date: the second match is not in the history of the first */
    HistoricalMatch twice[] = {
        mk("w1", "2005-08-13", "X", "Y", 1, 1),
        mk("w2", "2005-08-20", "X", "Z", 2, 0),
        mk("w3", "2005-08-20", "W", "X", 0, 0),
    };
    size_t tn = 0;
    FeatureRowV2 *t = build_v2(twice, 3, &tn, NULL);

    if (t != NULL)
    {
        CHECK(t[index_of(t, tn, "w2")].h_n10 == 1 && t[index_of(t, tn, "w3")].a_n10 == 1,
              "a team playing twice on one date sees only earlier dates");
        free(t);
    }
}

static void test_league_window(void)
{
    static HistoricalMatch data[800];
    const char *teams[4] = { "N", "O", "P", "Q" };
    size_t n = 800;
    Rng rng = { 777 };

    for (size_t i = 0; i < n; i++)
    {
        int y, m, d;
        char date[DATE_SIZE], id[HIST_ID_SIZE];
        int h = (int)(i % 4), a = (int)((i + 1 + i / 4 % 3) % 4);

        if (a == h)
            a = (h + 1) % 4;

        civil_from_days(days_from_civil(2004, 1, 1) + (long)i, &y, &m, &d);
        snprintf(date, sizeof date, "%04d-%02d-%02d", y, m, d);
        snprintf(id, sizeof id, "L%04u", (unsigned)(i % 10000));
        data[i] = mk(id, date, teams[h], teams[a], (int)(rng_next(&rng) % 3), (int)(rng_next(&rng) % 3));
    }

    size_t rn = 0;
    FeatureRowV2 *r = build_v2(data, n, &rn, NULL);

    if (r == NULL)
        return;

    CHECK(r[0].lg_n == 0 && isnan(r[0].lg_dr760), "first match: no league context");
    CHECK(r[99].lg_n == 99 && isnan(r[99].lg_dr760), "99 previous matches: lg_dr760 must be empty");
    CHECK(r[100].lg_n == 100 && !isnan(r[100].lg_dr760), "100 previous matches: lg_dr760 defined");
    CHECK(r[760].lg_n == 760 && r[799].lg_n == 760, "window is capped at 760");

    int draws = 0;

    for (size_t j = 799 - 760; j < 799; j++)
        draws += data[j].home_goals == data[j].away_goals;

    CHECK(near(r[799].lg_dr760, draws / 760.0), "lg_dr760 of the last row must use matches 39..798 exactly");

    compare_with_oracle(data, n, "league window");
    free(r);
}

static double expected_margin_odds(double margin)
{
    return 3.0 / (1.0 + margin);        /* three equal odds with the given margin */
}

static void test_market(void)
{
    double ih, id, ia, over;

    /* hand computed: odds 2.0 / 3.4 / 3.8 */
    CHECK(market_implied(2.0, 3.4, 3.8, &ih, &id, &ia, &over), "valid odds");
    double qh = 0.5, qd = 1.0 / 3.4, qa = 1.0 / 3.8, s = qh + qd + qa;
    CHECK(near(ih, qh / s) && near(id, qd / s) && near(ia, qa / s), "normalised probabilities");
    CHECK(near(ih + id + ia, 1.0), "probabilities sum to 1");
    CHECK(near(over, s - 1.0) && over > 0.05 && over < 0.06, "overround 0.0573, got %g", over);

    CHECK(!market_implied(1.0, 3.4, 3.8, &ih, &id, &ia, &over), "odds of exactly 1 are invalid");
    CHECK(!market_implied(0.5, 3.4, 3.8, &ih, &id, &ia, &over), "odds below 1 are invalid");
    CHECK(!market_implied(2.0, 0.0, 3.8, &ih, &id, &ia, &over), "odds of 0 are invalid");
    CHECK(!market_implied(2.0, 3.4, NAN, &ih, &id, &ia, &over), "NAN odds are invalid");
    CHECK(!market_implied(2.0, INFINITY, 3.8, &ih, &id, &ia, &over), "infinite odds are invalid");
    CHECK(market_implied(1.01, 20.0, 30.0, &ih, &id, &ia, &over), "odds just above 1 are valid");

    /* rows */
    /* ip_gap is an absolute value: the away team is the favourite here (odds 4.0 / 3.5 / 1.8) */
    HistoricalMatch fav = mk("f0", "2005-09-01", "A", "B", 0, 1);
    fav.has_odds = true;
    fav.odds_home = 4.0; fav.odds_draw = 3.5; fav.odds_away = 1.8;

    size_t fn = 0;
    MarketRow *fr = build_market(&fav, 1, &fn);

    if (fr != NULL)
    {
        double qs = 1 / 4.0 + 1 / 3.5 + 1 / 1.8;
        double ph = (1 / 4.0) / qs, pa = (1 / 1.8) / qs;
        CHECK(pa > ph && fr[0].ip_gap > 0 && near(fr[0].ip_gap, pa - ph), "ip_gap must be |ip_h - ip_a| = %g, got %g", pa - ph, fr[0].ip_gap);
        free(fr);
    }

    /* era boundaries */
    int want_era[][2] = { {1999, -1}, {2000, 0}, {2002, 0}, {2003, 1}, {2006, 1}, {2007, 2}, {2011, 2},
                          {2012, 3}, {2018, 3}, {2019, 4}, {2025, 4}, {2026, -1} };

    for (size_t i = 0; i < sizeof want_era / sizeof want_era[0]; i++)
        CHECK(market_era_of(want_era[i][0]) == want_era[i][1], "era of %d should be %d", want_era[i][0], want_era[i][1]);

    HistoricalMatch m[6];
    m[0] = mk("m0", "2002-09-01", "A", "B", 1, 0);        /* margin 0.5 but before 2003: not suspicious */
    m[1] = mk("m1", "2003-09-01", "A", "B", 1, 0);        /* margin 0.13: suspicious */
    m[2] = mk("m2", "2003-09-08", "A", "B", 1, 0);        /* margin 0.11: fine */
    m[3] = mk("m3", "2005-09-01", "A", "B", 1, 0);        /* no odds */
    m[4] = mk("m4", "2005-09-08", "A", "B", 1, 0);        /* has_odds but invalid values */
    m[5] = mk("m5", "2005-09-15", "A", "B", 1, 0);        /* clean */

    double margins[6] = { 0.5, 0.13, 0.11, 0, 0, 0.05 };

    for (int i = 0; i < 6; i++)
    {
        m[i].has_odds = i != 3;
        m[i].odds_home = m[i].odds_draw = m[i].odds_away = i == 4 ? 1.0 : expected_margin_odds(margins[i]);
    }

    size_t n = 0;
    MarketRow *r = build_market(m, 6, &n);

    if (r != NULL)
    {
        CHECK(n == 6, "6 market rows");
        CHECK(r[0].has_odds && !r[0].margin_suspect && near(r[0].overround, 0.5), "a 50%% margin before 2003 is not flagged");
        CHECK(r[1].margin_suspect && near(r[1].overround, 0.13), "13%% margin from 2003 on is flagged");
        CHECK(!r[2].margin_suspect, "11%% margin is not flagged");
        CHECK(!r[3].has_odds && isnan(r[3].ip_h) && isnan(r[3].ip_d) && isnan(r[3].ip_gap) && isnan(r[3].overround) && !r[3].margin_suspect,
              "missing odds give empty values");
        CHECK(!r[4].has_odds && isnan(r[4].ip_d), "invalid odds give empty values");
        CHECK(near(r[5].ip_h, 1.0 / 3) && near(r[5].ip_d, 1.0 / 3) && near(r[5].ip_gap, 0.0), "equal odds: probabilities 1/3, gap 0");
        free(r);
    }

    /* the era stats agree with a naive computation */
    static HistoricalMatch data[300];
    size_t dn = 300;

    gen_dataset(41, 8, dn, 2005, data);

    size_t mn = 0;
    MarketRow *rows = build_market(data, dn, &mn);

    if (rows != NULL)
    {
        MarketEraStats es[MARKET_ERA_COUNT];
        MarketSeasonStats ss[MARKET_SEASON_SLOTS];
        market_era_stats(rows, mn, es);
        market_season_stats(rows, mn, ss);

        for (int e = 0; e < MARKET_ERA_COUNT; e++)
        {
            double sum = 0, sum2 = 0, cnt = 0, mar = 0;

            for (size_t i = 0; i < dn; i++)
            {
                double a, b, c, o;

                if (market_era_of(data[i].season_start) != e || !data[i].has_odds ||
                    !market_implied(data[i].odds_home, data[i].odds_draw, data[i].odds_away, &a, &b, &c, &o))
                    continue;

                sum += b; sum2 += b * b; mar += o; cnt++;
            }

            CHECK(es[e].with_odds == (size_t)cnt, "era %d: odds count", e);

            if (cnt > 0)
            {
                double mean = sum / cnt;
                CHECK(near(es[e].ipd_mean, mean) && near(es[e].ipd_sd, sqrt(sum2 / cnt - mean * mean)) && near(es[e].margin_mean, mar / cnt),
                      "era %d statistics differ from the naive computation", e);
            }
        }

        size_t with = 0, all = 0;

        for (int i = 0; i < MARKET_SEASON_SLOTS; i++)
        {
            with += ss[i].with_odds;
            all += ss[i].matches;
        }

        size_t want = 0;

        for (size_t i = 0; i < mn; i++)
            want += rows[i].has_odds;

        CHECK(all == dn && with == want, "season statistics must account for every match");
        free(rows);
    }
}

static void test_market_isolation(void)
{
    static HistoricalMatch data[300], changed[300];
    size_t n = 230;

    gen_dataset(51, 7, n, 2005, data);

    size_t a_n = 0, b_n = 0, ma_n = 0, mb_n = 0;
    FeatureRowV2 *a = build_v2(data, n, &a_n, NULL);
    MarketRow *ma = build_market(data, n, &ma_n);

    /* 1. changing every odd: the odds-free features do not change at all */
    memcpy(changed, data, n * sizeof data[0]);

    for (size_t i = 0; i < n; i++)
    {
        changed[i].has_odds = true;
        changed[i].odds_home = 1.5 + (double)(i % 7);
        changed[i].odds_draw = 3.0 + (double)(i % 3);
        changed[i].odds_away = 2.0 + (double)(i % 5);
    }

    FeatureRowV2 *b = build_v2(changed, n, &b_n, NULL);
    bool ok = a != NULL && b != NULL && a_n == b_n;

    for (size_t i = 0; ok && i < a_n; i++)
        ok = same_features(&a[i], &b[i]) && a[i].v1.result == b[i].v1.result;

    CHECK(ok, "odds must not influence the odds-free features");
    free(b);

    /* 2. changing the scores: the market rows do not change at all */
    memcpy(changed, data, n * sizeof data[0]);

    for (size_t i = 0; i < n; i++)
    {
        changed[i].home_goals = (int)(i % 5);
        changed[i].away_goals = (int)((i / 3) % 4);
        changed[i].result = changed[i].home_goals > changed[i].away_goals ? 'H' : changed[i].home_goals == changed[i].away_goals ? 'D' : 'A';
    }

    MarketRow *mb = build_market(changed, n, &mb_n);
    ok = ma != NULL && mb != NULL && ma_n == mb_n;

    for (size_t i = 0; ok && i < ma_n; i++)
        ok = strcmp(ma[i].match_id, mb[i].match_id) == 0 && ma[i].has_odds == mb[i].has_odds && near(ma[i].ip_h, mb[i].ip_h) &&
             near(ma[i].ip_d, mb[i].ip_d) && near(ma[i].ip_gap, mb[i].ip_gap) && near(ma[i].overround, mb[i].overround);

    CHECK(ok, "scores must not influence the market rows");
    free(mb);

    /* 3. changing the odds of one match: only its own market row changes */
    memcpy(changed, data, n * sizeof data[0]);
    changed[100].has_odds = true;
    changed[100].odds_home = 1.31;
    changed[100].odds_draw = 5.5;
    changed[100].odds_away = 9.1;
    mb = build_market(changed, n, &mb_n);

    int differing = 0;

    for (size_t i = 0; mb != NULL && ma != NULL && i < ma_n; i++)
    {
        bool same = ma[i].has_odds == mb[i].has_odds && near(ma[i].ip_h, mb[i].ip_h) && near(ma[i].ip_d, mb[i].ip_d) && near(ma[i].overround, mb[i].overround);

        if (!same)
        {
            differing++;
            CHECK(strcmp(ma[i].match_id, data[100].match_id) == 0, "odds of %s changed the market row of %s", data[100].match_id, ma[i].match_id);
        }
    }

    CHECK(differing <= 1, "only one market row may change, %d did", differing);
    free(mb); free(a); free(ma);
}

/* Reads a CSV written by the module: returns lines split on commas (no quotes in these files). */
static int read_csv_lines(const char *path, char lines[][1200], int max)
{
    FILE *f = fopen(path, "rb");
    int n = 0;

    if (f == NULL)
        return -1;

    while (n < max && fgets(lines[n], 1200, f) != NULL)
    {
        size_t len = strlen(lines[n]);

        while (len > 0 && (lines[n][len - 1] == '\n' || lines[n][len - 1] == '\r'))
            lines[n][--len] = '\0';

        n++;
    }

    fclose(f);
    return n;
}

static int split_commas(char *line, char *cells[], int max)
{
    int n = 0;
    char *p = line;

    cells[n++] = p;

    while (*p != '\0' && n < max)
    {
        if (*p == ',')
        {
            *p = '\0';
            cells[n++] = p + 1;
        }

        p++;
    }

    return n;
}

static void test_csv_round_trip(void)
{
    static HistoricalMatch data[300];
    static char lines[260][1200];
    size_t n = 200;
    char error[200];

    gen_dataset(61, 7, n, 2005, data);

    size_t rn = 0, mn = 0;
    FeatureRowV2 *rows = build_v2(data, n, &rn, NULL);
    MarketRow *market = build_market(data, n, &mn);

    if (rows == NULL || market == NULL)
    {
        free(rows);
        free(market);
        return;
    }

    CHECK(feature2_write_csv(CSV_TMP, rows, rn, error, sizeof error) == 0, "write failed: %s", error);
    CHECK(market_write_csv(MARKET_TMP, market, mn, error, sizeof error) == 0, "market write failed: %s", error);

    int got = read_csv_lines(CSV_TMP, lines, 260);
    CHECK(got == (int)rn + 1, "feature file has %d lines, expected %zu", got, rn + 1);

    if (got == (int)rn + 1)
    {
        char header[1200], *cells[80];
        snprintf(header, sizeof header, "%s", lines[0]);
        int hc = split_commas(header, cells, 80);

        CHECK(hc == FEATURE2_COLUMN_COUNT, "header has %d columns", hc);

        for (int c = 0; c < hc && c < FEATURE2_COLUMN_COUNT; c++)
            CHECK(strcmp(cells[c], feature2_column_name(c)) == 0, "header column %d is %s", c, cells[c]);

        bool ok = true;

        for (size_t i = 0; i < rn && ok; i++)
        {
            char line[1200], *v[80];
            snprintf(line, sizeof line, "%s", lines[i + 1]);
            int vc = split_commas(line, v, 80);
            ok = vc == FEATURE2_COLUMN_COUNT && strcmp(v[0], rows[i].v1.match_id) == 0 && v[FEATURE2_COLUMN_COUNT - 1][0] == rows[i].v1.result;

            for (int c = F2C_V1_FIRST; ok && c < F2C_RESULT; c++)
            {
                double x = 0;
                bool has = feature2_value(&rows[i], c, &x);

                if (!has)
                    ok = v[c][0] == '\0';
                else
                    ok = v[c][0] != '\0' && fabs(atof(v[c]) - x) < 1e-8 * (1.0 + fabs(x));
            }
        }

        CHECK(ok, "the feature file does not read back to the same values");
    }

    got = read_csv_lines(MARKET_TMP, lines, 260);
    CHECK(got == (int)mn + 1, "market file has %d lines", got);

    if (got == (int)mn + 1)
    {
        char header[1200], *cells[20];
        snprintf(header, sizeof header, "%s", lines[0]);
        int hc = split_commas(header, cells, 20);
        CHECK(hc == MARKET_COLUMN_COUNT, "market header has %d columns", hc);

        bool ok = true;

        for (size_t i = 0; i < mn && ok; i++)
        {
            char line[1200], *v[20];
            snprintf(line, sizeof line, "%s", lines[i + 1]);
            int vc = split_commas(line, v, 20);
            ok = vc == MARKET_COLUMN_COUNT && strcmp(v[0], market[i].match_id) == 0 && atoi(v[MC_HAS_ODDS]) == (market[i].has_odds ? 1 : 0) &&
                 atoi(v[MC_MARGIN_SUSPECT]) == (market[i].margin_suspect ? 1 : 0);

            if (market[i].has_odds)
                ok = ok && fabs(atof(v[MC_IP_D]) - market[i].ip_d) < 1e-9 && fabs(atof(v[MC_OVERROUND]) - market[i].overround) < 1e-9;
            else
                ok = ok && v[MC_IP_H][0] == '\0' && v[MC_IP_D][0] == '\0' && v[MC_OVERROUND][0] == '\0';
        }

        CHECK(ok, "the market file does not read back to the same values");
    }

    remove(CSV_TMP);
    remove(MARKET_TMP);
    free(rows);
    free(market);
}

static void test_stats_and_labels(void)
{
    static HistoricalMatch data[1500];
    size_t n = 1400;

    gen_dataset(71, 14, n, 2004, data);

    /* shift the dates so the data covers train, validation and test seasons */
    for (size_t i = 0; i < n; i++)
    {
        long d = day_of(data[i].date) + (long)(i % 3) * 3650;
        int y, m, dd;
        civil_from_days(d, &y, &m, &dd);
        snprintf(data[i].date, sizeof data[i].date, "%04d-%02d-%02d", y, m, dd);
        data[i].season_start = (m >= 8) ? y : y - 1;
    }

    size_t rn = 0, v1n = 0;
    FeatureRowV2 *rows = build_v2(data, n, &rn, NULL);
    FeatureRow *v1 = NULL;
    char error[200];

    CHECK(feature_build(data, n, &v1, &v1n, NULL, error, sizeof error) == 0, "feature_build");

    if (rows == NULL || v1 == NULL)
    {
        free(rows);
        free(v1);
        return;
    }

    Feature2SplitStats st[SPLIT_COUNT];
    FeatureSplitStats s1[SPLIT_COUNT];

    feature2_split_stats(rows, rn, st);
    feature_split_stats(v1, v1n, s1);

    for (int s = 0; s < SPLIT_COUNT; s++)
        CHECK(st[s].rows == s1[s].rows && st[s].usable == s1[s].usable && st[s].excluded == s1[s].excluded,
              "split %d counts differ from version 1", s);

    CHECK(!st[SPLIT_TEST].labels_counted && st[SPLIT_TEST].result_usable[0] + st[SPLIT_TEST].result_usable[1] + st[SPLIT_TEST].result_usable[2] == 0,
          "test labels must never be counted");
    CHECK(st[SPLIT_TEST].usable > 0, "the synthetic data must reach the test split");
    CHECK(st[SPLIT_TRAIN].labels_counted && st[SPLIT_TRAIN].result_usable[0] + st[SPLIT_TRAIN].result_usable[1] + st[SPLIT_TRAIN].result_usable[2] == st[SPLIT_TRAIN].usable,
          "train labels are counted for every usable row");

    /* redundancy: the V1 gd5 columns are exact linear combinations, so the rank cannot be full */
    Feature2Redundancy red;
    int rc = feature2_redundancy(rows, rn, SPLIT_TRAIN, 0.9, &red);

    CHECK(rc == 0 && red.input_columns == 43, "redundancy analysis ran");

    if (rc == 0)
    {
        CHECK(red.rank <= red.input_columns - red.constant_count - 2, "rank %d must show the two exact dependences (gd5 = gf5 - ga5)", red.rank);
        CHECK(red.rank >= 10, "rank %d is implausibly small", red.rank);
    }

    free(rows);
    free(v1);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        g_real_folder = argv[1];

    run_test("schema: 56 columns, 43 odds-free inputs, no odds column", test_schema);
    run_test("hand-computed cases", test_hand_cases);
    run_test("oracle on six synthetic leagues", test_oracle_synthetic);
    run_test("version-1 columns are unchanged", test_v1_unchanged_synthetic);
    run_test("score changes never reach the past or the same date", test_change_scores);
    run_test("same-date results never see each other", test_same_date);
    run_test("shuffled input gives identical output", test_shuffle);
    run_test("365/366-day reset boundary, H2H and league not reset", test_reset_boundary);
    run_test("league window (100 minimum, 760 cap)", test_league_window);
    run_test("market features: normalisation, invalid odds, flags, era stats", test_market);
    run_test("market file and odds-free file are independent", test_market_isolation);
    run_test("CSV round trips", test_csv_round_trip);
    run_test("split statistics, test labels never counted, redundancy", test_stats_and_labels);
    run_test("oracle on all real matches", test_oracle_real);

    return test_summary();
}