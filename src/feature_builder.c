#include "feature_builder.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Columns                                                            */
/* ------------------------------------------------------------------ */

static const struct { const char *name; FeatureRole role; } COLUMNS[FEATURE_COLUMN_COUNT] = {
    [FC_MATCH_ID] = {"match_id", FEATURE_ROLE_META},
    [FC_SEASON] = {"season", FEATURE_ROLE_META},
    [FC_DATE] = {"date", FEATURE_ROLE_META},
    [FC_HOME_TEAM] = {"home_team", FEATURE_ROLE_META},
    [FC_AWAY_TEAM] = {"away_team", FEATURE_ROLE_META},
    [FC_H_N5] = {"h_n5", FEATURE_ROLE_DIAGNOSTIC},
    [FC_A_N5] = {"a_n5", FEATURE_ROLE_DIAGNOSTIC},
    [FC_H_PTS5] = {"h_pts5", FEATURE_ROLE_INPUT},
    [FC_A_PTS5] = {"a_pts5", FEATURE_ROLE_INPUT},
    [FC_H_GF5] = {"h_gf5", FEATURE_ROLE_INPUT},
    [FC_A_GF5] = {"a_gf5", FEATURE_ROLE_INPUT},
    [FC_H_GA5] = {"h_ga5", FEATURE_ROLE_INPUT},
    [FC_A_GA5] = {"a_ga5", FEATURE_ROLE_INPUT},
    [FC_H_GD5] = {"h_gd5", FEATURE_ROLE_INPUT},
    [FC_A_GD5] = {"a_gd5", FEATURE_ROLE_INPUT},
    [FC_H_HOME_N10] = {"h_home_n10", FEATURE_ROLE_INPUT},
    [FC_H_HOME_PPG10] = {"h_home_ppg10", FEATURE_ROLE_INPUT},
    [FC_H_HOME_GD10] = {"h_home_gd10", FEATURE_ROLE_INPUT},
    [FC_A_AWAY_N10] = {"a_away_n10", FEATURE_ROLE_INPUT},
    [FC_A_AWAY_PPG10] = {"a_away_ppg10", FEATURE_ROLE_INPUT},
    [FC_A_AWAY_GD10] = {"a_away_gd10", FEATURE_ROLE_INPUT},
    [FC_H_REST] = {"h_rest_days", FEATURE_ROLE_INPUT},
    [FC_A_REST] = {"a_rest_days", FEATURE_ROLE_INPUT},
    [FC_H2H_N] = {"h2h_n", FEATURE_ROLE_INPUT},
    [FC_H2H_PPG] = {"h2h_ppg", FEATURE_ROLE_INPUT},
    [FC_H2H_GD] = {"h2h_gd", FEATURE_ROLE_INPUT},
    [FC_H_HOME_MISSING] = {"h_home_missing", FEATURE_ROLE_INPUT},
    [FC_A_AWAY_MISSING] = {"a_away_missing", FEATURE_ROLE_INPUT},
    [FC_H2H_MISSING] = {"h2h_missing", FEATURE_ROLE_INPUT},
    [FC_RESULT] = {"result", FEATURE_ROLE_TARGET},
};

const char *feature_column_name(int column)
{
    return column >= 0 && column < FEATURE_COLUMN_COUNT ? COLUMNS[column].name : "";
}

FeatureRole feature_column_role(int column)
{
    return column >= 0 && column < FEATURE_COLUMN_COUNT ? COLUMNS[column].role : FEATURE_ROLE_META;
}

bool feature_value(const FeatureRow *r, int column, double *value)
{
    double v;

    switch (column)
    {
    case FC_H_N5: v = r->h_n5; break;
    case FC_A_N5: v = r->a_n5; break;
    case FC_H_PTS5: v = r->h_pts5; break;
    case FC_A_PTS5: v = r->a_pts5; break;
    case FC_H_GF5: v = r->h_gf5; break;
    case FC_A_GF5: v = r->a_gf5; break;
    case FC_H_GA5: v = r->h_ga5; break;
    case FC_A_GA5: v = r->a_ga5; break;
    case FC_H_GD5: v = r->h_gd5; break;
    case FC_A_GD5: v = r->a_gd5; break;
    case FC_H_HOME_N10: v = r->h_home_n10; break;
    case FC_H_HOME_PPG10: v = r->h_home_ppg10; break;
    case FC_H_HOME_GD10: v = r->h_home_gd10; break;
    case FC_A_AWAY_N10: v = r->a_away_n10; break;
    case FC_A_AWAY_PPG10: v = r->a_away_ppg10; break;
    case FC_A_AWAY_GD10: v = r->a_away_gd10; break;
    case FC_H_REST:
        if (r->h_rest_days == FEATURE_MISSING_DAYS) return false;
        v = r->h_rest_days;
        break;
    case FC_A_REST:
        if (r->a_rest_days == FEATURE_MISSING_DAYS) return false;
        v = r->a_rest_days;
        break;
    case FC_H2H_N: v = r->h2h_n; break;
    case FC_H2H_PPG: v = r->h2h_ppg; break;
    case FC_H2H_GD: v = r->h2h_gd; break;
    case FC_H_HOME_MISSING: v = r->h_home_missing ? 1 : 0; break;
    case FC_A_AWAY_MISSING: v = r->a_away_missing ? 1 : 0; break;
    case FC_H2H_MISSING: v = r->h2h_missing ? 1 : 0; break;
    default: return false;
    }

    if (feature_is_missing(v))
        return false;

    *value = v;
    return true;
}

/* ------------------------------------------------------------------ */
/* Dates                                                              */
/* ------------------------------------------------------------------ */

long feature_date_to_days(const char *iso)
{
    long year = (iso[0] - '0') * 1000 + (iso[1] - '0') * 100 + (iso[2] - '0') * 10 + (iso[3] - '0');
    long month = (iso[5] - '0') * 10 + (iso[6] - '0');
    long day = (iso[8] - '0') * 10 + (iso[9] - '0');

    /* days_from_civil (proleptic Gregorian calendar) */
    year -= month <= 2;
    long era = (year >= 0 ? year : year - 399) / 400;
    long yoe = year - era * 400;
    long doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static bool valid_iso_date(const char *s)
{
    if (strlen(s) != 10 || s[4] != '-' || s[7] != '-')
        return false;

    for (int i = 0; i < 10; i++)
        if (i != 4 && i != 7 && (s[i] < '0' || s[i] > '9'))
            return false;

    int month = (s[5] - '0') * 10 + (s[6] - '0');
    int day = (s[8] - '0') * 10 + (s[9] - '0');
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

/* ------------------------------------------------------------------ */
/* State: only past matches live here                                 */
/* ------------------------------------------------------------------ */

#define RING_CAPACITY 10

/* The last (up to 10) matches of one team, oldest first: goals for / against. */
typedef struct
{
    int gf[RING_CAPACITY];
    int ga[RING_CAPACITY];
    int count;
} Ring;

static void ring_clear(Ring *r)
{
    r->count = 0;
}

static void ring_push(Ring *r, int gf, int ga)
{
    if (r->count == RING_CAPACITY)
    {
        memmove(&r->gf[0], &r->gf[1], (RING_CAPACITY - 1) * sizeof r->gf[0]);
        memmove(&r->ga[0], &r->ga[1], (RING_CAPACITY - 1) * sizeof r->ga[0]);
        r->count--;
    }

    r->gf[r->count] = gf;
    r->ga[r->count] = ga;
    r->count++;
}

static int points_of(int gf, int ga)
{
    return gf > ga ? 3 : gf == ga ? 1 : 0;
}

typedef struct
{
    int n;
    double points, gf, ga;      /* sums over the window */
} WindowSums;

/* Sums over the last `window` entries of the ring. */
static WindowSums ring_sums(const Ring *r, int window)
{
    WindowSums s = {0, 0, 0, 0};
    int from = r->count > window ? r->count - window : 0;

    for (int i = from; i < r->count; i++)
    {
        s.n++;
        s.points += points_of(r->gf[i], r->ga[i]);
        s.gf += r->gf[i];
        s.ga += r->ga[i];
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
    int goals_low[FEATURE_H2H_WINDOW];      /* goals of the team with the lower id */
    int goals_high[FEATURE_H2H_WINDOW];
} PairState;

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

    /* identical ids: keep the caller's order so the result is deterministic */
    size_t i = *(const size_t *)a, j = *(const size_t *)b;
    return (i > j) - (i < j);
}

/* Index of `name` in a sorted-unique list of names, found by linear search. */
static int team_id(char names[][TEAM_NAME_SIZE], size_t team_count, const char *name)
{
    for (size_t i = 0; i < team_count; i++)
        if (strcmp(names[i], name) == 0)
            return (int)i;

    return -1;
}

static void set_error(char *error, size_t size, const char *text, const char *detail)
{
    if (error != NULL && size > 0)
        snprintf(error, size, "%s%s", text, detail);
}

/* Mean of a sum over n values, or NAN when there are none. */
static double mean(double sum, int n)
{
    return n > 0 ? sum / n : NAN;
}

/* Form statistics of one team (all venues): the first lines of the row. */
static void fill_form(const TeamState *t, bool reset, int *n, double *pts, double *gf, double *ga, double *gd)
{
    WindowSums s = reset ? (WindowSums){0, 0, 0, 0} : ring_sums(&t->overall, FEATURE_FORM_WINDOW);

    *n = s.n;
    *pts = s.n > 0 ? s.points : NAN;
    *gf = mean(s.gf, s.n);
    *ga = mean(s.ga, s.n);
    *gd = mean(s.gf - s.ga, s.n);
}

static void fill_venue(const Ring *ring, bool reset, int *n, double *ppg, double *gd)
{
    WindowSums s = reset ? (WindowSums){0, 0, 0, 0} : ring_sums(ring, FEATURE_VENUE_WINDOW);

    *n = s.n;
    *ppg = mean(s.points, s.n);
    *gd = mean(s.gf - s.ga, s.n);
}

static int rest_days(const TeamState *t, long today)
{
    if (!t->has_last)
        return FEATURE_MISSING_DAYS;

    long gap = today - t->last_day;

    if (gap < 0)
        gap = 0;

    return gap > FEATURE_REST_CAP_DAYS ? FEATURE_REST_CAP_DAYS : (int)gap;
}

/* True when the team's history must be ignored for a match on `today`. */
static bool history_expired(const TeamState *t, long today)
{
    return t->has_last && today - t->last_day > FEATURE_RESET_GAP_DAYS;
}

/*
 * PHASE 1. Reads the state, never changes it. The result of the match is
 * only copied at the very end (it is the target, not a feature).
 */
static void compute_row(
    const HistoricalMatch *m,
    long today,
    const TeamState *home,
    const TeamState *away,
    const PairState *pair,
    bool home_is_low,
    FeatureRow *row
)
{
    memset(row, 0, sizeof *row);

    memcpy(row->match_id, m->match_id, sizeof row->match_id);
    row->season_start = m->season_start;
    memcpy(row->date, m->date, sizeof row->date);
    memcpy(row->home_team, m->home_team, sizeof row->home_team);
    memcpy(row->away_team, m->away_team, sizeof row->away_team);

    bool home_expired = history_expired(home, today);
    bool away_expired = history_expired(away, today);

    fill_form(home, home_expired, &row->h_n5, &row->h_pts5, &row->h_gf5, &row->h_ga5, &row->h_gd5);
    fill_form(away, away_expired, &row->a_n5, &row->a_pts5, &row->a_gf5, &row->a_ga5, &row->a_gd5);

    fill_venue(&home->home, home_expired, &row->h_home_n10, &row->h_home_ppg10, &row->h_home_gd10);
    fill_venue(&away->away, away_expired, &row->a_away_n10, &row->a_away_ppg10, &row->a_away_gd10);

    row->h_rest_days = rest_days(home, today);
    row->a_rest_days = rest_days(away, today);

    /* head-to-head, from the point of view of today's home team */
    double points = 0, difference = 0;

    for (int i = 0; i < pair->count; i++)
    {
        int home_goals = home_is_low ? pair->goals_low[i] : pair->goals_high[i];
        int away_goals = home_is_low ? pair->goals_high[i] : pair->goals_low[i];

        points += points_of(home_goals, away_goals);
        difference += home_goals - away_goals;
    }

    row->h2h_n = pair->count;
    row->h2h_ppg = mean(points, pair->count);
    row->h2h_gd = mean(difference, pair->count);

    row->h_home_missing = row->h_home_n10 == 0;
    row->a_away_missing = row->a_away_n10 == 0;
    row->h2h_missing = row->h2h_n == 0;

    row->result = m->result;       /* target: copied last, used by nothing above */
}

/* PHASE 2. Adds a finished match to the state. Returns 1 per history reset. */
static int add_to_team(TeamState *t, long today, int goals_for, int goals_against, bool at_home)
{
    int resets = 0;

    if (history_expired(t, today))
    {
        ring_clear(&t->overall);
        ring_clear(&t->home);
        ring_clear(&t->away);
        resets = 1;
    }

    ring_push(&t->overall, goals_for, goals_against);
    ring_push(at_home ? &t->home : &t->away, goals_for, goals_against);

    t->has_last = true;
    t->last_day = today;
    return resets;
}

static void add_to_pair(PairState *p, int goals_low, int goals_high)
{
    if (p->count == FEATURE_H2H_WINDOW)
    {
        memmove(&p->goals_low[0], &p->goals_low[1], (FEATURE_H2H_WINDOW - 1) * sizeof p->goals_low[0]);
        memmove(&p->goals_high[0], &p->goals_high[1], (FEATURE_H2H_WINDOW - 1) * sizeof p->goals_high[0]);
        p->count--;
    }

    p->goals_low[p->count] = goals_low;
    p->goals_high[p->count] = goals_high;
    p->count++;
}

int feature_build(
    const HistoricalMatch matches[],
    size_t count,
    FeatureRow **rows_out,
    size_t *count_out,
    FeatureBuildReport *report,
    char *error,
    size_t error_size
)
{
    FeatureBuildReport local;

    if (report == NULL)
        report = &local;

    memset(report, 0, sizeof *report);

    if (rows_out != NULL)
        *rows_out = NULL;

    if (count_out != NULL)
        *count_out = 0;

    if (error != NULL && error_size > 0)
        error[0] = '\0';

    if (rows_out == NULL || count_out == NULL || (matches == NULL && count > 0))
    {
        set_error(error, error_size, "Invalid arguments for the feature builder.", "");
        return -1;
    }

    if (count == 0)
        return 0;

    for (size_t i = 0; i < count; i++)
    {
        if (!valid_iso_date(matches[i].date) || matches[i].home_team[0] == '\0' ||
            matches[i].away_team[0] == '\0' || strcmp(matches[i].home_team, matches[i].away_team) == 0 ||
            matches[i].home_goals < 0 || matches[i].away_goals < 0 ||
            (matches[i].result != 'H' && matches[i].result != 'D' && matches[i].result != 'A'))
        {
            set_error(error, error_size, "Cannot build features: invalid match ", matches[i].match_id);
            return -1;
        }
    }

    size_t *order = malloc(count * sizeof *order);
    char (*names)[TEAM_NAME_SIZE] = malloc(2 * count * sizeof *names);
    FeatureRow *rows = malloc(count * sizeof *rows);

    if (order == NULL || names == NULL || rows == NULL)
    {
        free(order);
        free(names);
        free(rows);
        set_error(error, error_size, "Out of memory.", "");
        return -1;
    }

    for (size_t i = 0; i < count; i++)
        order[i] = i;

    g_sort_matches = matches;
    qsort(order, count, sizeof *order, compare_order);

    /* the distinct team names */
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

    if (teams == NULL || pairs == NULL)
    {
        free(order);
        free(names);
        free(rows);
        free(teams);
        free(pairs);
        set_error(error, error_size, "Out of memory.", "");
        return -1;
    }

    size_t start = 0;

    while (start < count)
    {
        /* all matches of one date: order[start .. end) */
        const char *date = matches[order[start]].date;
        size_t end = start;

        while (end < count && strcmp(matches[order[end]].date, date) == 0)
            end++;

        long today = feature_date_to_days(date);
        report->dates++;

        /* PHASE 1: features of every match of the date, from the state before the date */
        for (size_t k = start; k < end; k++)
        {
            const HistoricalMatch *m = &matches[order[k]];
            int h = team_id(names, team_count, m->home_team);
            int a = team_id(names, team_count, m->away_team);
            int low = h < a ? h : a;
            int high = h < a ? a : h;

            compute_row(m, today, &teams[h], &teams[a], &pairs[(size_t)low * team_count + (size_t)high], h < a, &rows[k]);
        }

        /* PHASE 2: only now do the results of this date enter the state */
        for (size_t k = start; k < end; k++)
        {
            const HistoricalMatch *m = &matches[order[k]];
            int h = team_id(names, team_count, m->home_team);
            int a = team_id(names, team_count, m->away_team);
            int low = h < a ? h : a;
            int high = h < a ? a : h;

            report->history_resets += (size_t)add_to_team(&teams[h], today, m->home_goals, m->away_goals, true);
            report->history_resets += (size_t)add_to_team(&teams[a], today, m->away_goals, m->home_goals, false);

            add_to_pair(&pairs[(size_t)low * team_count + (size_t)high],
                        h < a ? m->home_goals : m->away_goals,
                        h < a ? m->away_goals : m->home_goals);
        }

        start = end;
    }

    free(order);
    free(names);
    free(teams);
    free(pairs);

    report->rows = count;
    *rows_out = rows;
    *count_out = count;
    return 0;
}

/* ------------------------------------------------------------------ */
/* CSV                                                                */
/* ------------------------------------------------------------------ */

int feature_write_csv(const char *path, const FeatureRow rows[], size_t count, char *error, size_t error_size)
{
    FILE *f = fopen(path, "wb");

    if (f == NULL)
    {
        set_error(error, error_size, "Cannot create ", path);
        return -1;
    }

    for (int c = 0; c < FEATURE_COLUMN_COUNT; c++)
        fprintf(f, "%s%s", c > 0 ? "," : "", COLUMNS[c].name);

    fputs("\r\n", f);

    for (size_t i = 0; i < count; i++)
    {
        const FeatureRow *r = &rows[i];
        fprintf(f, "%s,%d,%s,%s,%s", r->match_id, r->season_start, r->date, r->home_team, r->away_team);

        for (int c = FC_H_N5; c < FC_RESULT; c++)
        {
            double v;

            if (feature_value(r, c, &v))
                fprintf(f, ",%.10g", v);
            else
                fputc(',', f);
        }

        fprintf(f, ",%c\r\n", r->result);
    }

    int failed = ferror(f);

    if (fclose(f) != 0 || failed)
    {
        set_error(error, error_size, "Could not write ", path);
        return -1;
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/* Split and statistics                                               */
/* ------------------------------------------------------------------ */

const char *split_name(SplitId split)
{
    switch (split)
    {
    case SPLIT_TRAIN: return "train";
    case SPLIT_VALIDATION: return "validation";
    case SPLIT_TEST: return "test";
    default: return "?";
    }
}

SplitId feature_split_of(int season_start)
{
    if (season_start <= FEATURE_TRAIN_LAST_SEASON)
        return SPLIT_TRAIN;

    if (season_start <= FEATURE_VALIDATION_LAST_SEASON)
        return SPLIT_VALIDATION;

    return SPLIT_TEST;
}

bool feature_is_usable(const FeatureRow *row)
{
    return row->h_n5 >= FEATURE_MIN_HISTORY && row->a_n5 >= FEATURE_MIN_HISTORY;
}

static int result_index(char result)
{
    return result == 'H' ? 0 : result == 'D' ? 1 : 2;
}

void feature_split_stats(const FeatureRow rows[], size_t count, FeatureSplitStats stats[SPLIT_COUNT])
{
    memset(stats, 0, SPLIT_COUNT * sizeof stats[0]);

    for (size_t i = 0; i < count; i++)
    {
        const FeatureRow *r = &rows[i];
        FeatureSplitStats *s = &stats[feature_split_of(r->season_start)];

        if (s->rows == 0 || r->season_start < s->first_season)
            s->first_season = r->season_start;

        if (s->rows == 0 || r->season_start > s->last_season)
            s->last_season = r->season_start;

        if (s->rows == 0 || strcmp(r->date, s->first_date) < 0)
            memcpy(s->first_date, r->date, sizeof s->first_date);

        if (s->rows == 0 || strcmp(r->date, s->last_date) > 0)
            memcpy(s->last_date, r->date, sizeof s->last_date);

        s->rows++;
        s->result_all[result_index(r->result)]++;

        if (!feature_is_usable(r))
        {
            s->excluded++;
            continue;
        }

        s->usable++;
        s->result_usable[result_index(r->result)]++;

        for (int c = FC_H_N5; c < FC_RESULT; c++)
        {
            double v;

            if (!feature_value(r, c, &v))
                s->missing_usable[c]++;
        }
    }
}

void feature_missing_counts(const FeatureRow rows[], size_t count, size_t counts[FEATURE_COLUMN_COUNT])
{
    memset(counts, 0, FEATURE_COLUMN_COUNT * sizeof counts[0]);

    for (size_t i = 0; i < count; i++)
    {
        for (int c = FC_H_N5; c < FC_RESULT; c++)
        {
            double v;

            if (!feature_value(&rows[i], c, &v))
                counts[c]++;
        }
    }
}