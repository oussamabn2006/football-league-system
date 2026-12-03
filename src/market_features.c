#include "market_features.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *name; FeatureRole role; } COLUMNS[MARKET_COLUMN_COUNT] = {
    { "match_id", FEATURE_ROLE_META }, { "season", FEATURE_ROLE_META }, { "date", FEATURE_ROLE_META },
    { "has_odds", FEATURE_ROLE_DIAGNOSTIC }, { "overround", FEATURE_ROLE_DIAGNOSTIC },
    { "margin_suspect", FEATURE_ROLE_DIAGNOSTIC },
    { "ip_h", FEATURE_ROLE_INPUT }, { "ip_d", FEATURE_ROLE_INPUT }, { "ip_gap", FEATURE_ROLE_INPUT }
};

const char *market_column_name(int column)
{
    return column >= 0 && column < MARKET_COLUMN_COUNT ? COLUMNS[column].name : "?";
}

FeatureRole market_column_role(int column)
{
    return column >= 0 && column < MARKET_COLUMN_COUNT ? COLUMNS[column].role : FEATURE_ROLE_META;
}

bool market_implied(double oh, double od, double oa, double *ip_h, double *ip_d, double *ip_a, double *overround)
{
    if (!isfinite(oh) || !isfinite(od) || !isfinite(oa) || oh <= 1.0 || od <= 1.0 || oa <= 1.0)
        return false;

    double qh = 1.0 / oh, qd = 1.0 / od, qa = 1.0 / oa;
    double s = qh + qd + qa;

    *ip_h = qh / s;
    *ip_d = qd / s;
    *ip_a = qa / s;
    *overround = s - 1.0;
    return true;
}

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

int market_build(const HistoricalMatch matches[], size_t count, MarketRow **rows_out, size_t *count_out, char *error, size_t error_size)
{
    if (rows_out != NULL)
        *rows_out = NULL;

    if (count_out != NULL)
        *count_out = 0;

    if (rows_out == NULL || count_out == NULL || (matches == NULL && count > 0))
    {
        if (error != NULL && error_size > 0)
            snprintf(error, error_size, "Invalid arguments for the market builder.");
        return -1;
    }

    if (count == 0)
        return 0;

    size_t *order = malloc(count * sizeof *order);
    MarketRow *rows = calloc(count, sizeof *rows);

    if (order == NULL || rows == NULL)
    {
        free(order);
        free(rows);
        if (error != NULL && error_size > 0)
            snprintf(error, error_size, "Out of memory.");
        return -1;
    }

    for (size_t i = 0; i < count; i++)
        order[i] = i;

    g_sort_matches = matches;
    qsort(order, count, sizeof *order, compare_order);

    for (size_t k = 0; k < count; k++)
    {
        const HistoricalMatch *m = &matches[order[k]];
        MarketRow *r = &rows[k];
        double ih, id, ia, over;

        memcpy(r->match_id, m->match_id, sizeof r->match_id);
        memcpy(r->date, m->date, sizeof r->date);
        r->season_start = m->season_start;
        r->has_odds = false;
        r->overround = r->ip_h = r->ip_d = r->ip_gap = NAN;

        if (m->has_odds && market_implied(m->odds_home, m->odds_draw, m->odds_away, &ih, &id, &ia, &over))
        {
            r->has_odds = true;
            r->overround = over;
            r->ip_h = ih;
            r->ip_d = id;
            r->ip_gap = fabs(ih - ia);
            r->margin_suspect = m->season_start >= MARKET_SUSPECT_FIRST_SEASON && over > MARKET_SUSPECT_MARGIN;
        }
    }

    free(order);
    *rows_out = rows;
    *count_out = count;
    return 0;
}

static void put_double(FILE *f, double v)
{
    if (isnan(v))
        fputc(',', f);
    else
        fprintf(f, ",%.10g", v);
}

int market_write_csv(const char *path, const MarketRow rows[], size_t count, char *error, size_t error_size)
{
    FILE *f = fopen(path, "wb");

    if (f == NULL)
    {
        if (error != NULL && error_size > 0)
            snprintf(error, error_size, "Cannot create %s", path);
        return -1;
    }

    for (int c = 0; c < MARKET_COLUMN_COUNT; c++)
        fprintf(f, "%s%s", c > 0 ? "," : "", market_column_name(c));

    fputs("\r\n", f);

    for (size_t i = 0; i < count; i++)
    {
        const MarketRow *r = &rows[i];

        fprintf(f, "%s,%d,%s,%d", r->match_id, r->season_start, r->date, r->has_odds ? 1 : 0);
        put_double(f, r->overround);
        fprintf(f, ",%d", r->margin_suspect ? 1 : 0);
        put_double(f, r->ip_h);
        put_double(f, r->ip_d);
        put_double(f, r->ip_gap);
        fputs("\r\n", f);
    }

    if (fclose(f) != 0)
    {
        if (error != NULL && error_size > 0)
            snprintf(error, error_size, "Cannot write %s", path);
        return -1;
    }

    return 0;
}

const char *market_era_name(int era)
{
    static const char *const names[MARKET_ERA_COUNT] = { "2000-02", "2003-06", "2007-11", "2012-18", "2019-25" };
    return era >= 0 && era < MARKET_ERA_COUNT ? names[era] : "?";
}

int market_era_of(int season_start)
{
    if (season_start >= 2000 && season_start <= 2002) return 0;
    if (season_start >= 2003 && season_start <= 2006) return 1;
    if (season_start >= 2007 && season_start <= 2011) return 2;
    if (season_start >= 2012 && season_start <= 2018) return 3;
    if (season_start >= 2019 && season_start <= 2025) return 4;
    return -1;
}

void market_season_stats(const MarketRow rows[], size_t count, MarketSeasonStats stats[MARKET_SEASON_SLOTS])
{
    double sum[MARKET_SEASON_SLOTS] = {0};

    for (int s = 0; s < MARKET_SEASON_SLOTS; s++)
    {
        memset(&stats[s], 0, sizeof stats[s]);
        stats[s].margin_mean = stats[s].margin_min = stats[s].margin_max = NAN;
    }

    for (size_t i = 0; i < count; i++)
    {
        int slot = rows[i].season_start - MARKET_FIRST_SEASON;

        if (slot < 0 || slot >= MARKET_SEASON_SLOTS)
            continue;

        MarketSeasonStats *s = &stats[slot];
        s->matches++;

        if (!rows[i].has_odds)
            continue;

        s->with_odds++;
        s->suspicious += rows[i].margin_suspect;
        sum[slot] += rows[i].overround;

        if (isnan(s->margin_min) || rows[i].overround < s->margin_min)
            s->margin_min = rows[i].overround;

        if (isnan(s->margin_max) || rows[i].overround > s->margin_max)
            s->margin_max = rows[i].overround;
    }

    for (int s = 0; s < MARKET_SEASON_SLOTS; s++)
        if (stats[s].with_odds > 0)
            stats[s].margin_mean = sum[s] / (double)stats[s].with_odds;
}

void market_era_stats(const MarketRow rows[], size_t count, MarketEraStats stats[MARKET_ERA_COUNT])
{
    double margin[MARKET_ERA_COUNT] = {0}, ipd[MARKET_ERA_COUNT] = {0}, gap[MARKET_ERA_COUNT] = {0};

    memset(stats, 0, MARKET_ERA_COUNT * sizeof stats[0]);

    for (size_t i = 0; i < count; i++)
    {
        int e = market_era_of(rows[i].season_start);

        if (e < 0 || !rows[i].has_odds)
            continue;

        stats[e].with_odds++;
        stats[e].suspicious += rows[i].margin_suspect;
        margin[e] += rows[i].overround;
        ipd[e] += rows[i].ip_d;
        gap[e] += rows[i].ip_gap;
    }

    for (int e = 0; e < MARKET_ERA_COUNT; e++)
    {
        double n = (double)stats[e].with_odds;

        if (n == 0)
        {
            stats[e].margin_mean = stats[e].ipd_mean = stats[e].ipd_sd = stats[e].gap_mean = NAN;
            continue;
        }

        stats[e].margin_mean = margin[e] / n;
        stats[e].ipd_mean = ipd[e] / n;
        stats[e].gap_mean = gap[e] / n;
    }

    double ss[MARKET_ERA_COUNT] = {0};

    for (size_t i = 0; i < count; i++)
    {
        int e = market_era_of(rows[i].season_start);

        if (e < 0 || !rows[i].has_odds)
            continue;

        ss[e] += (rows[i].ip_d - stats[e].ipd_mean) * (rows[i].ip_d - stats[e].ipd_mean);
    }

    for (int e = 0; e < MARKET_ERA_COUNT; e++)
        if (stats[e].with_odds > 0)
            stats[e].ipd_sd = sqrt(ss[e] / (double)stats[e].with_odds);
}