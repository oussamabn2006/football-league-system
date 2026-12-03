#include "feature_builder_v2.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Columns                                                            */
/* ------------------------------------------------------------------ */

static const struct { const char *name; Feature2Group group; } NEW_COLUMNS[FEATURE2_COLUMN_COUNT - F2C_H_N10] = {
    { "h_n10", F2G_DIAGNOSTIC }, { "a_n10", F2G_DIAGNOSTIC }, { "h_n20", F2G_DIAGNOSTIC },
    { "a_n20", F2G_DIAGNOSTIC }, { "lg_n", F2G_DIAGNOSTIC },
    { "h_dr5", F2G_DR }, { "a_dr5", F2G_DR }, { "h_dr10", F2G_DR }, { "a_dr10", F2G_DR },
    { "h_home_dr10", F2G_DR }, { "a_away_dr10", F2G_DR },
    { "gap_pts5", F2G_GAP }, { "gap_gd5", F2G_GAP }, { "gap_venue_ppg10", F2G_GAP },
    { "gap_venue_gd10", F2G_GAP }, { "gap_ppg20", F2G_GAP }, { "gap_gd20", F2G_GAP },
    { "h_gf10", F2G_LOW }, { "a_gf10", F2G_LOW }, { "h_ga10", F2G_LOW }, { "a_ga10", F2G_LOW },
    { "h_low10", F2G_LOW }, { "a_low10", F2G_LOW },
    { "h2h10_n", F2G_H2H }, { "h2h10_dr", F2G_H2H },
    { "lg_dr760", F2G_LG },
    { "result", F2G_NONE }
};

const char *feature2_column_name(int column)
{
    if (column < 0 || column >= FEATURE2_COLUMN_COUNT)
        return "?";

    if (column < F2C_H_N10)
        return feature_column_name(column);

    return NEW_COLUMNS[column - F2C_H_N10].name;
}

FeatureRole feature2_column_role(int column)
{
    if (column < F2C_H_N10)
        return feature_column_role(column);

    if (column == F2C_RESULT)
        return FEATURE_ROLE_TARGET;

    return NEW_COLUMNS[column - F2C_H_N10].group == F2G_DIAGNOSTIC ? FEATURE_ROLE_DIAGNOSTIC : FEATURE_ROLE_INPUT;
}

Feature2Group feature2_column_group(int column)
{
    if (column < 0 || column >= FEATURE2_COLUMN_COUNT)
        return F2G_NONE;

    if (column < F2C_V1_FIRST)
        return F2G_NONE;

    if (column <= F2C_V1_LAST)
        return F2G_V1;

    return NEW_COLUMNS[column - F2C_H_N10].group;
}

const char *feature2_group_name(Feature2Group group)
{
    switch (group)
    {
    case F2G_NONE: return "-";
    case F2G_V1: return "V1";
    case F2G_DR: return "DR";
    case F2G_GAP: return "GAP";
    case F2G_LOW: return "LOW";
    case F2G_H2H: return "H2H";
    case F2G_LG: return "LG";
    case F2G_DIAGNOSTIC: return "diag";
    default: return "?";
    }
}

bool feature2_value(const FeatureRowV2 *r, int c, double *value)
{
    double x;

    if (c >= F2C_V1_FIRST && c <= F2C_V1_LAST)
        return feature_value(&r->v1, c, value);

    switch (c)
    {
    case F2C_H_N10: *value = r->h_n10; return true;
    case F2C_A_N10: *value = r->a_n10; return true;
    case F2C_H_N20: *value = r->h_n20; return true;
    case F2C_A_N20: *value = r->a_n20; return true;
    case F2C_LG_N: *value = r->lg_n; return true;
    case F2C_H2H10_N: *value = r->h2h10_n; return true;
    case F2C_H_DR5: x = r->h_dr5; break;
    case F2C_A_DR5: x = r->a_dr5; break;
    case F2C_H_DR10: x = r->h_dr10; break;
    case F2C_A_DR10: x = r->a_dr10; break;
    case F2C_H_HOME_DR10: x = r->h_home_dr10; break;
    case F2C_A_AWAY_DR10: x = r->a_away_dr10; break;
    case F2C_GAP_PTS5: x = r->gap_pts5; break;
    case F2C_GAP_GD5: x = r->gap_gd5; break;
    case F2C_GAP_VENUE_PPG10: x = r->gap_venue_ppg10; break;
    case F2C_GAP_VENUE_GD10: x = r->gap_venue_gd10; break;
    case F2C_GAP_PPG20: x = r->gap_ppg20; break;
    case F2C_GAP_GD20: x = r->gap_gd20; break;
    case F2C_H_GF10: x = r->h_gf10; break;
    case F2C_A_GF10: x = r->a_gf10; break;
    case F2C_H_GA10: x = r->h_ga10; break;
    case F2C_A_GA10: x = r->a_ga10; break;
    case F2C_H_LOW10: x = r->h_low10; break;
    case F2C_A_LOW10: x = r->a_low10; break;
    case F2C_H2H10_DR: x = r->h2h10_dr; break;
    case F2C_LG_DR760: x = r->lg_dr760; break;
    default: return false;
    }

    if (feature_is_missing(x))
        return false;

    *value = x;
    return true;
}

bool feature2_is_usable(const FeatureRowV2 *row)
{
    return feature_is_usable(&row->v1);
}

/* ------------------------------------------------------------------ */
/* State                                                              */
/* ------------------------------------------------------------------ */

#define RING_CAP 20

typedef struct
{
    int gf[RING_CAP];
    int ga[RING_CAP];
    int count;
} Ring;

static void ring_clear(Ring *r)
{
    r->count = 0;
}

static void ring_push(Ring *r, int gf, int ga)
{
    if (r->count == RING_CAP)
    {
        memmove(&r->gf[0], &r->gf[1], (RING_CAP - 1) * sizeof r->gf[0]);
        memmove(&r->ga[0], &r->ga[1], (RING_CAP - 1) * sizeof r->ga[0]);
        r->count--;
    }

    r->gf[r->count] = gf;
    r->ga[r->count] = ga;
    r->count++;
}

typedef struct
{
    int n, points, gf, ga, draws, low;
} Sums;

static Sums ring_sums(const Ring *r, int window)
{
    Sums s = {0, 0, 0, 0, 0, 0};
    int from = r->count > window ? r->count - window : 0;

    for (int i = from; i < r->count; i++)
    {
        s.n++;
        s.points += r->gf[i] > r->ga[i] ? 3 : r->gf[i] == r->ga[i] ? 1 : 0;
        s.gf += r->gf[i];
        s.ga += r->ga[i];
        s.draws += r->gf[i] == r->ga[i];
        s.low += r->gf[i] + r->ga[i] <= FEATURE2_LOW_GOALS;
    }

    return s;
}

typedef struct
{
    Ring overall, home, away;
    bool has_last;
    long last_day;
} TeamState;

typedef struct
{
    int count;
    unsigned char draw[FEATURE2_H2H_WINDOW];
} PairState;

typedef struct
{
    int count;
    unsigned char draw[FEATURE2_LEAGUE_WINDOW];
} LeagueState;

/* Same rule as version 1: history is ignored when the previous match is MORE than 365 days earlier. */
static bool expired(const TeamState *t, long today)
{
    return t->has_last && today - t->last_day > FEATURE_RESET_GAP_DAYS;
}

static void add_to_team(TeamState *t, long today, int gf, int ga, bool at_home)
{
    if (expired(t, today))
    {
        ring_clear(&t->overall);
        ring_clear(&t->home);
        ring_clear(&t->away);
    }

    ring_push(&t->overall, gf, ga);
    ring_push(at_home ? &t->home : &t->away, gf, ga);
    t->has_last = true;
    t->last_day = today;
}

static void add_to_pair(PairState *p, bool draw)
{
    if (p->count == FEATURE2_H2H_WINDOW)
    {
        memmove(&p->draw[0], &p->draw[1], (FEATURE2_H2H_WINDOW - 1) * sizeof p->draw[0]);
        p->count--;
    }

    p->draw[p->count++] = draw;
}

static void add_to_league(LeagueState *l, bool draw)
{
    if (l->count == FEATURE2_LEAGUE_WINDOW)
    {
        memmove(&l->draw[0], &l->draw[1], (FEATURE2_LEAGUE_WINDOW - 1) * sizeof l->draw[0]);
        l->count--;
    }

    l->draw[l->count++] = draw;
}

static double ratio(int part, int whole)
{
    return whole > 0 ? (double)part / (double)whole : NAN;
}

static double gap(double a, double b)
{
    return (isnan(a) || isnan(b)) ? NAN : fabs(a - b);
}

/* PHASE 1: reads the state, never changes it. Fills only the new columns. */
static void compute_new(
    FeatureRowV2 *o, const TeamState *h, const TeamState *a, long today, const PairState *pair, const LeagueState *league)
{
    const Sums zero = {0, 0, 0, 0, 0, 0};
    bool he = expired(h, today), ae = expired(a, today);

    Sums h5 = he ? zero : ring_sums(&h->overall, FEATURE_FORM_WINDOW);
    Sums a5 = ae ? zero : ring_sums(&a->overall, FEATURE_FORM_WINDOW);
    Sums h10 = he ? zero : ring_sums(&h->overall, FEATURE2_RECENT_WINDOW);
    Sums a10 = ae ? zero : ring_sums(&a->overall, FEATURE2_RECENT_WINDOW);
    Sums h20 = he ? zero : ring_sums(&h->overall, FEATURE2_STRENGTH_WINDOW);
    Sums a20 = ae ? zero : ring_sums(&a->overall, FEATURE2_STRENGTH_WINDOW);
    Sums hv = he ? zero : ring_sums(&h->home, FEATURE2_RECENT_WINDOW);
    Sums av = ae ? zero : ring_sums(&a->away, FEATURE2_RECENT_WINDOW);

    o->h_n10 = h10.n;
    o->a_n10 = a10.n;
    o->h_n20 = h20.n;
    o->a_n20 = a20.n;

    o->h_dr5 = ratio(h5.draws, h5.n);
    o->a_dr5 = ratio(a5.draws, a5.n);
    o->h_dr10 = ratio(h10.draws, h10.n);
    o->a_dr10 = ratio(a10.draws, a10.n);
    o->h_home_dr10 = ratio(hv.draws, hv.n);
    o->a_away_dr10 = ratio(av.draws, av.n);

    o->gap_pts5 = gap(o->v1.h_pts5, o->v1.a_pts5);
    o->gap_gd5 = gap(o->v1.h_gd5, o->v1.a_gd5);
    o->gap_venue_ppg10 = gap(o->v1.h_home_ppg10, o->v1.a_away_ppg10);
    o->gap_venue_gd10 = gap(o->v1.h_home_gd10, o->v1.a_away_gd10);
    o->gap_ppg20 = gap(ratio(h20.points, h20.n), ratio(a20.points, a20.n));
    o->gap_gd20 = gap(ratio(h20.gf - h20.ga, h20.n), ratio(a20.gf - a20.ga, a20.n));

    o->h_gf10 = ratio(h10.gf, h10.n);
    o->a_gf10 = ratio(a10.gf, a10.n);
    o->h_ga10 = ratio(h10.ga, h10.n);
    o->a_ga10 = ratio(a10.ga, a10.n);
    o->h_low10 = ratio(h10.low, h10.n);
    o->a_low10 = ratio(a10.low, a10.n);

    int pair_draws = 0;

    for (int i = 0; i < pair->count; i++)
        pair_draws += pair->draw[i];

    o->h2h10_n = pair->count;
    o->h2h10_dr = ratio(pair_draws, pair->count);

    int league_draws = 0;

    for (int i = 0; i < league->count; i++)
        league_draws += league->draw[i];

    o->lg_n = league->count;
    o->lg_dr760 = league->count >= FEATURE2_LEAGUE_MIN ? ratio(league_draws, league->count) : NAN;
}

/* ------------------------------------------------------------------ */
/* Build                                                              */
/* ------------------------------------------------------------------ */

static const HistoricalMatch *g_sort_matches;

static int compare_order(const void *a, const void *b)
{
    const HistoricalMatch *x = &g_sort_matches[*(const size_t *)a];
    const HistoricalMatch *y = &g_sort_matches[*(const size_t *)b];
    int c = strcmp(x->date, y->date);

    if (c != 0)
        return c;

    c = strcmp(x->match_id, y->match_id);

    if (c != 0)
        return c;

    size_t i = *(const size_t *)a, j = *(const size_t *)b;
    return (i > j) - (i < j);
}

static int team_id(char names[][TEAM_NAME_SIZE], size_t team_count, const char *name)
{
    for (size_t i = 0; i < team_count; i++)
        if (strcmp(names[i], name) == 0)
            return (int)i;

    return -1;
}

static void set_error(char *error, size_t size, const char *text)
{
    if (error != NULL && size > 0)
        snprintf(error, size, "%s", text);
}

int feature2_build(
    const HistoricalMatch matches[],
    size_t count,
    FeatureRowV2 **rows_out,
    size_t *count_out,
    FeatureBuildReport *report,
    char *error,
    size_t error_size)
{
    FeatureRow *v1 = NULL;
    size_t v1_count = 0;

    if (rows_out != NULL)
        *rows_out = NULL;

    if (count_out != NULL)
        *count_out = 0;

    /* version 1 validates the matches and builds its own columns */
    if (feature_build(matches, count, &v1, &v1_count, report, error, error_size) != 0)
        return -1;

    if (rows_out == NULL || count_out == NULL)
    {
        free(v1);
        return -1;
    }

    if (count == 0)
    {
        free(v1);
        return 0;
    }

    size_t *order = malloc(count * sizeof *order);
    char (*names)[TEAM_NAME_SIZE] = malloc(2 * count * sizeof *names);
    FeatureRowV2 *rows = calloc(count, sizeof *rows);

    if (order == NULL || names == NULL || rows == NULL)
    {
        free(v1); free(order); free(names); free(rows);
        set_error(error, error_size, "Out of memory.");
        return -1;
    }

    for (size_t i = 0; i < count; i++)
        order[i] = i;

    g_sort_matches = matches;
    qsort(order, count, sizeof *order, compare_order);

    size_t team_count = 0;

    for (size_t i = 0; i < count; i++)
    {
        const char *pair[2] = { matches[i].home_team, matches[i].away_team };

        for (int k = 0; k < 2; k++)
        {
            if (team_id(names, team_count, pair[k]) < 0)
            {
                memcpy(names[team_count], pair[k], TEAM_NAME_SIZE);
                team_count++;
            }
        }
    }

    TeamState *teams = calloc(team_count, sizeof *teams);
    PairState *pairs = calloc(team_count * team_count, sizeof *pairs);
    LeagueState *league = calloc(1, sizeof *league);

    if (teams == NULL || pairs == NULL || league == NULL)
    {
        free(v1); free(order); free(names); free(rows); free(teams); free(pairs); free(league);
        set_error(error, error_size, "Out of memory.");
        return -1;
    }

    for (size_t k = 0; k < count; k++)
    {
        if (strcmp(v1[k].match_id, matches[order[k]].match_id) != 0)
        {
            free(v1); free(order); free(names); free(rows); free(teams); free(pairs); free(league);
            set_error(error, error_size, "Internal error: version-1 and version-2 row order differ.");
            return -1;
        }

        rows[k].v1 = v1[k];
    }

    size_t start = 0;

    while (start < count)
    {
        const char *date = matches[order[start]].date;
        size_t end = start;

        while (end < count && strcmp(matches[order[end]].date, date) == 0)
            end++;

        long today = feature_date_to_days(date);

        /* PHASE 1: features of every match of the date, from the state before the date */
        for (size_t k = start; k < end; k++)
        {
            const HistoricalMatch *m = &matches[order[k]];
            int h = team_id(names, team_count, m->home_team);
            int a = team_id(names, team_count, m->away_team);
            int low = h < a ? h : a;
            int high = h < a ? a : h;

            compute_new(&rows[k], &teams[h], &teams[a], today, &pairs[(size_t)low * team_count + (size_t)high], league);
        }

        /* PHASE 2: only now do the results of this date enter the state */
        for (size_t k = start; k < end; k++)
        {
            const HistoricalMatch *m = &matches[order[k]];
            int h = team_id(names, team_count, m->home_team);
            int a = team_id(names, team_count, m->away_team);
            int low = h < a ? h : a;
            int high = h < a ? a : h;
            bool draw = m->home_goals == m->away_goals;

            add_to_team(&teams[h], today, m->home_goals, m->away_goals, true);
            add_to_team(&teams[a], today, m->away_goals, m->home_goals, false);
            add_to_pair(&pairs[(size_t)low * team_count + (size_t)high], draw);
            add_to_league(league, draw);
        }

        start = end;
    }

    free(v1);
    free(order);
    free(names);
    free(teams);
    free(pairs);
    free(league);

    *rows_out = rows;
    *count_out = count;
    return 0;
}

/* ------------------------------------------------------------------ */
/* CSV                                                                */
/* ------------------------------------------------------------------ */

int feature2_write_csv(const char *path, const FeatureRowV2 rows[], size_t count, char *error, size_t error_size)
{
    FILE *f = fopen(path, "wb");

    if (f == NULL)
    {
        if (error != NULL && error_size > 0)
            snprintf(error, error_size, "Cannot create %s", path);
        return -1;
    }

    for (int c = 0; c < FEATURE2_COLUMN_COUNT; c++)
        fprintf(f, "%s%s", c > 0 ? "," : "", feature2_column_name(c));

    fputs("\r\n", f);

    for (size_t i = 0; i < count; i++)
    {
        const FeatureRowV2 *r = &rows[i];

        fprintf(f, "%s,%d,%s,%s,%s", r->v1.match_id, r->v1.season_start, r->v1.date, r->v1.home_team, r->v1.away_team);

        for (int c = FC_H_N5; c < F2C_RESULT; c++)
        {
            double v;

            if (feature2_value(r, c, &v))
                fprintf(f, ",%.10g", v);
            else
                fputc(',', f);
        }

        fprintf(f, ",%c\r\n", r->v1.result);
    }

    if (fclose(f) != 0)
    {
        if (error != NULL && error_size > 0)
            snprintf(error, error_size, "Cannot write %s", path);
        return -1;
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/* Statistics                                                         */
/* ------------------------------------------------------------------ */

void feature2_split_stats(const FeatureRowV2 rows[], size_t count, Feature2SplitStats stats[SPLIT_COUNT])
{
    memset(stats, 0, SPLIT_COUNT * sizeof stats[0]);

    for (int s = 0; s < SPLIT_COUNT; s++)
        stats[s].labels_counted = s != SPLIT_TEST;

    for (size_t i = 0; i < count; i++)
    {
        const FeatureRowV2 *r = &rows[i];
        Feature2SplitStats *s = &stats[feature_split_of(r->v1.season_start)];

        s->rows++;

        if (!feature2_is_usable(r))
        {
            s->excluded++;
            continue;
        }

        s->usable++;

        /* the labels of the test split are never counted, so no report can show them */
        if (s->labels_counted)
            s->result_usable[r->v1.result == 'H' ? 0 : r->v1.result == 'D' ? 1 : 2]++;

        for (int c = F2C_V1_FIRST; c < F2C_RESULT; c++)
        {
            double v;

            if (!feature2_value(r, c, &v))
                s->missing_usable[c]++;
        }
    }
}

int feature2_redundancy(const FeatureRowV2 rows[], size_t count, SplitId split, double threshold, Feature2Redundancy *out)
{
    memset(out, 0, sizeof *out);

    int cols[FEATURE2_COLUMN_COUNT];
    int n_cols = 0;

    for (int c = F2C_V1_FIRST; c < F2C_RESULT; c++)
        if (feature2_column_role(c) == FEATURE_ROLE_INPUT)
            cols[n_cols++] = c;

    out->input_columns = n_cols;

    size_t n = 0;

    for (size_t i = 0; i < count; i++)
        if (feature_split_of(rows[i].v1.season_start) == split && feature2_is_usable(&rows[i]))
            n++;

    out->rows = n;

    if (n < 3)
        return -1;

    double *x = malloc(n * (size_t)n_cols * sizeof *x);

    if (x == NULL)
        return -1;

    double mean[FEATURE2_COLUMN_COUNT], sd[FEATURE2_COLUMN_COUNT];

    for (int j = 0; j < n_cols; j++)
    {
        size_t r = 0, present = 0;
        double sum = 0;

        for (size_t i = 0; i < count; i++)
        {
            if (feature_split_of(rows[i].v1.season_start) != split || !feature2_is_usable(&rows[i]))
                continue;

            double v;
            bool has = feature2_value(&rows[i], cols[j], &v);

            x[r * (size_t)n_cols + (size_t)j] = has ? v : NAN;

            if (has)
            {
                sum += v;
                present++;
            }

            r++;
        }

        mean[j] = present > 0 ? sum / (double)present : 0.0;

        double ss = 0;

        for (size_t r2 = 0; r2 < n; r2++)
        {
            double *p = &x[r2 * (size_t)n_cols + (size_t)j];

            if (isnan(*p))
                *p = mean[j];

            ss += (*p - mean[j]) * (*p - mean[j]);
        }

        sd[j] = sqrt(ss / (double)n);
    }

    int keep[FEATURE2_COLUMN_COUNT], n_keep = 0;

    for (int j = 0; j < n_cols; j++)
    {
        if (sd[j] < 1e-12)
            out->constant_columns[out->constant_count++] = cols[j];
        else
            keep[n_keep++] = j;
    }

    double *corr = malloc((size_t)n_keep * (size_t)n_keep * sizeof *corr);

    if (corr == NULL)
    {
        free(x);
        return -1;
    }

    for (int a = 0; a < n_keep; a++)
    {
        for (int b = a; b < n_keep; b++)
        {
            double s = 0;

            for (size_t r = 0; r < n; r++)
                s += (x[r * (size_t)n_cols + (size_t)keep[a]] - mean[keep[a]]) *
                     (x[r * (size_t)n_cols + (size_t)keep[b]] - mean[keep[b]]);

            double v = s / ((double)n * sd[keep[a]] * sd[keep[b]]);

            corr[(size_t)a * (size_t)n_keep + (size_t)b] = v;
            corr[(size_t)b * (size_t)n_keep + (size_t)a] = v;

            if (a != b && fabs(v) > threshold)
            {
                if (out->pair_count < FEATURE2_MAX_PAIRS)
                {
                    out->pairs[out->pair_count].column_a = cols[keep[a]];
                    out->pairs[out->pair_count].column_b = cols[keep[b]];
                    out->pairs[out->pair_count].r = v;
                }

                out->pair_count++;
            }
        }
    }

    /* rank by Gaussian elimination with full pivoting on a copy */
    int rank = 0;

    for (int col = 0; col < n_keep; col++)
    {
        int best = -1;
        double best_abs = 1e-8;

        for (int r = rank; r < n_keep; r++)
        {
            double v = fabs(corr[(size_t)r * (size_t)n_keep + (size_t)col]);

            if (v > best_abs)
            {
                best_abs = v;
                best = r;
            }
        }

        if (best < 0)
            continue;

        if (best != rank)
        {
            for (int k = 0; k < n_keep; k++)
            {
                double t = corr[(size_t)best * (size_t)n_keep + (size_t)k];
                corr[(size_t)best * (size_t)n_keep + (size_t)k] = corr[(size_t)rank * (size_t)n_keep + (size_t)k];
                corr[(size_t)rank * (size_t)n_keep + (size_t)k] = t;
            }
        }

        for (int r = rank + 1; r < n_keep; r++)
        {
            double f = corr[(size_t)r * (size_t)n_keep + (size_t)col] / corr[(size_t)rank * (size_t)n_keep + (size_t)col];

            for (int k = col; k < n_keep; k++)
                corr[(size_t)r * (size_t)n_keep + (size_t)k] -= f * corr[(size_t)rank * (size_t)n_keep + (size_t)k];
        }

        rank++;
    }

    out->rank = rank;
    free(corr);
    free(x);
    return 0;
}