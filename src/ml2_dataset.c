#include "ml2_dataset.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "csv_reader.h"
#include "logreg.h"

/* ------------------------------------------------------------------ */
/* Inputs and groups                                                  */
/* ------------------------------------------------------------------ */

static const char *const MARKET_NAMES[3] = { "ip_h", "ip_d", "ip_gap" };

/* feature2 column of every odds-free wide input (computed once) */
static int g_column[ML2_ODDS_FREE_INPUTS];
static bool g_ready = false;

static void init_columns(void)
{
    if (g_ready)
        return;

    int k = 0;

    for (int c = 0; c < FEATURE2_COLUMN_COUNT && k < ML2_ODDS_FREE_INPUTS; c++)
        if (feature2_column_role(c) == FEATURE_ROLE_INPUT)
            g_column[k++] = c;

    g_ready = true;
}

int ml2_input_count(void)
{
    return ML2_WIDE;
}

const char *ml2_input_name(int input)
{
    init_columns();

    if (input < 0 || input >= ML2_WIDE)
        return "";

    return input < ML2_ODDS_FREE_INPUTS ? feature2_column_name(g_column[input]) : MARKET_NAMES[input - ML2_ODDS_FREE_INPUTS];
}

Ml2Group ml2_input_group(int input)
{
    init_columns();

    if (input >= ML2_ODDS_FREE_INPUTS)
        return ML2_G_MKT;

    switch (feature2_column_group(g_column[input]))
    {
    case F2G_DR: return ML2_G_DR;
    case F2G_GAP: return ML2_G_GAP;
    case F2G_LOW: return ML2_G_LOW;
    case F2G_H2H: return ML2_G_H2H;
    case F2G_LG: return ML2_G_LG;
    default: return ML2_G_V1;
    }
}

const char *ml2_group_name(Ml2Group group)
{
    static const char *const names[ML2_GROUP_COUNT] = { "V1", "DR", "GAP", "LOW", "H2H", "LG", "MKT" };
    return group >= 0 && group < ML2_GROUP_COUNT ? names[group] : "?";
}

int ml2_input_by_name(const char *name)
{
    for (int i = 0; i < ML2_WIDE; i++)
        if (strcmp(ml2_input_name(i), name) == 0)
            return i;

    return -1;
}

int ml2_feature_set_from_groups(unsigned mask, Ml2FeatureSet *set)
{
    set->count = 0;

    for (int i = 0; i < ML2_WIDE; i++)
        if (mask & ML2_MASK(ml2_input_group(i)))
            set->input[set->count++] = i;

    return set->count > 0 ? 0 : -1;
}

bool ml2_feature_set_uses_odds(const Ml2FeatureSet *set)
{
    for (int k = 0; k < set->count; k++)
        if (set->input[k] >= ML2_ODDS_FREE_INPUTS)
            return true;

    return false;
}

/* ------------------------------------------------------------------ */
/* Data                                                               */
/* ------------------------------------------------------------------ */

Ml2LoadOptions ml2_default_load_options(void)
{
    Ml2LoadOptions o = { false, false, 0 };
    return o;
}

static void data_free(Ml2Data *d)
{
    free(d->x);
    free(d->y);
    free(d->season);
    free(d->day);
    free(d->has_odds);
    memset(d, 0, sizeof *d);
}

void ml2_data_free_all(Ml2Data parts[SPLIT_COUNT])
{
    for (int s = 0; s < SPLIT_COUNT; s++)
        data_free(&parts[s]);
}

int ml2_data_append(Ml2Data *d, const double wide[ML2_WIDE], int cls, int season, int day, bool has_odds)
{
    if (d->count == d->capacity)
    {
        size_t capacity = d->capacity == 0 ? 256 : d->capacity * 2;
        double *nx = realloc(d->x, capacity * ML2_WIDE * sizeof *nx);

        if (nx == NULL)
            return -1;

        d->x = nx;

        int *ny = realloc(d->y, capacity * sizeof *ny);

        if (ny == NULL)
            return -1;

        d->y = ny;

        int *ns = realloc(d->season, capacity * sizeof *ns);

        if (ns == NULL)
            return -1;

        d->season = ns;

        int *nd = realloc(d->day, capacity * sizeof *nd);

        if (nd == NULL)
            return -1;

        d->day = nd;

        unsigned char *no = realloc(d->has_odds, capacity * sizeof *no);

        if (no == NULL)
            return -1;

        d->has_odds = no;
        d->capacity = capacity;
    }

    memcpy(&d->x[d->count * ML2_WIDE], wide, ML2_WIDE * sizeof(double));
    d->y[d->count] = cls;
    d->season[d->count] = season;
    d->day[d->count] = day;
    d->has_odds[d->count] = has_odds ? 1 : 0;
    d->count++;
    return 0;
}

static void set_error(char *error, size_t size, const char *format, ...)
{
    if (error == NULL || size == 0)
        return;

    va_list args;
    va_start(args, format);
    vsnprintf(error, size, format, args);
    va_end(args);
}

static int class_of(char result)
{
    return result == 'H' ? 0 : result == 'D' ? 1 : result == 'A' ? 2 : -1;
}

/* Applies the options that concern the train split; true if the row is kept. */
static bool keep_row(const Ml2LoadOptions *o, SplitId split, int season, bool has_odds, Ml2LoadReport *report)
{
    if (split != SPLIT_TRAIN)
        return true;

    if ((o->train_first_season > 0 && season < o->train_first_season) || (o->train_requires_odds && !has_odds))
    {
        report->train_filtered++;
        return false;
    }

    return true;
}

int ml2_from_rows(const FeatureRowV2 rows[], const MarketRow market[], size_t count, const Ml2LoadOptions *options,
                  Ml2Data parts[SPLIT_COUNT], Ml2LoadReport *report, char *error, size_t error_size)
{
    Ml2LoadReport local;
    Ml2LoadOptions defaults = ml2_default_load_options();

    init_columns();

    if (report == NULL)
        report = &local;

    if (options == NULL)
        options = &defaults;

    memset(report, 0, sizeof *report);
    memset(parts, 0, SPLIT_COUNT * sizeof parts[0]);

    for (size_t i = 0; i < count; i++)
    {
        const FeatureRowV2 *r = &rows[i];
        SplitId split = feature_split_of(r->v1.season_start);

        report->rows_read++;

        /* the test split is skipped before anything about its result is looked at */
        if (split == SPLIT_TEST && !options->load_test)
        {
            report->skipped_test_rows++;
            continue;
        }

        if (!feature2_is_usable(r))
        {
            report->excluded++;
            continue;
        }

        bool has_odds = false;
        double wide[ML2_WIDE];

        if (market != NULL)
        {
            if (strcmp(market[i].match_id, r->v1.match_id) != 0)
            {
                set_error(error, error_size, "Market row %zu belongs to %s, not to %s.", i, market[i].match_id, r->v1.match_id);
                ml2_data_free_all(parts);
                return -1;
            }

            has_odds = market[i].has_odds;
        }

        if (!keep_row(options, split, r->v1.season_start, has_odds, report))
            continue;

        for (int k = 0; k < ML2_ODDS_FREE_INPUTS; k++)
        {
            double v;
            wide[k] = feature2_value(r, g_column[k], &v) ? v : NAN;
        }

        wide[43] = has_odds ? market[i].ip_h : NAN;
        wide[44] = has_odds ? market[i].ip_d : NAN;
        wide[45] = has_odds ? market[i].ip_gap : NAN;

        int cls = class_of(r->v1.result);

        if (cls < 0 || ml2_data_append(&parts[split], wide, cls, r->v1.season_start, (int)feature_date_to_days(r->v1.date), has_odds) != 0)
        {
            set_error(error, error_size, cls < 0 ? "Bad result letter." : "Out of memory.");
            ml2_data_free_all(parts);
            return -1;
        }

        report->usable++;
    }

    return 0;
}

/* The market file, looked up by match_id. */
typedef struct
{
    char id[HIST_ID_SIZE];
    unsigned char has;
    double ip[3];
} MarketEntry;

static int cmp_entry(const void *a, const void *b)
{
    return strcmp(((const MarketEntry *)a)->id, ((const MarketEntry *)b)->id);
}

static int load_market(const char *path, MarketEntry **out, size_t *count, char *error, size_t error_size)
{
    CsvReader *reader = csv_open(path, error, error_size);
    *out = NULL;
    *count = 0;

    if (reader == NULL)
        return -1;

    const char *names[5] = { "match_id", "has_odds", "ip_h", "ip_d", "ip_gap" };
    int col[5];

    if (csv_require_columns(reader, names, col, 5, error, error_size) != 0)
    {
        csv_close(reader);
        return -1;
    }

    size_t capacity = 0;
    MarketEntry *entries = NULL;
    int status;

    while ((status = csv_next(reader, error, error_size)) == 1)
    {
        size_t line = csv_line_number(reader);

        if (*count == capacity)
        {
            capacity = capacity == 0 ? 1024 : capacity * 2;
            MarketEntry *grown = realloc(entries, capacity * sizeof *entries);

            if (grown == NULL)
            {
                set_error(error, error_size, "Out of memory.");
                free(entries);
                csv_close(reader);
                return -1;
            }

            entries = grown;
        }

        MarketEntry *e = &entries[*count];
        int has;

        snprintf(e->id, sizeof e->id, "%s", csv_get(reader, col[0]));

        if (!csv_parse_int(csv_get(reader, col[1]), &has) || (has != 0 && has != 1))
        {
            set_error(error, error_size, "%s line %zu: bad has_odds", path, line);
            free(entries);
            csv_close(reader);
            return -1;
        }

        e->has = (unsigned char)has;

        for (int k = 0; k < 3; k++)
        {
            const char *cell = csv_get(reader, col[2 + k]);

            if (!has)
                e->ip[k] = NAN;
            else if (cell[0] == '\0' || !csv_parse_double(cell, &e->ip[k]))
            {
                set_error(error, error_size, "%s line %zu: bad %s", path, line, names[2 + k]);
                free(entries);
                csv_close(reader);
                return -1;
            }
        }

        (*count)++;
    }

    csv_close(reader);

    if (status < 0)
    {
        free(entries);
        return -1;
    }

    qsort(entries, *count, sizeof *entries, cmp_entry);
    *out = entries;
    return 0;
}

int ml2_load(const char *features_path, const char *market_path, const Ml2LoadOptions *options,
             Ml2Data parts[SPLIT_COUNT], Ml2LoadReport *report, char *error, size_t error_size)
{
    Ml2LoadReport local;
    Ml2LoadOptions defaults = ml2_default_load_options();
    MarketEntry *market = NULL;
    size_t market_count = 0;

    init_columns();

    if (report == NULL)
        report = &local;

    if (options == NULL)
        options = &defaults;

    memset(report, 0, sizeof *report);
    memset(parts, 0, SPLIT_COUNT * sizeof parts[0]);

    if (market_path != NULL && load_market(market_path, &market, &market_count, error, error_size) != 0)
        return -1;

    CsvReader *reader = csv_open(features_path, error, error_size);

    if (reader == NULL)
    {
        free(market);
        return -1;
    }

    int col[FEATURE2_COLUMN_COUNT];
    const char *names[FEATURE2_COLUMN_COUNT];

    for (int c = 0; c < FEATURE2_COLUMN_COUNT; c++)
        names[c] = feature2_column_name(c);

    if (csv_require_columns(reader, names, col, FEATURE2_COLUMN_COUNT, error, error_size) != 0)
    {
        csv_close(reader);
        free(market);
        return -1;
    }

    int status;

    while ((status = csv_next(reader, error, error_size)) == 1)
    {
        report->rows_read++;
        size_t line = csv_line_number(reader);
        int season, h_n5, a_n5;

        if (!csv_parse_int(csv_get(reader, col[FC_SEASON]), &season) ||
            !csv_parse_int(csv_get(reader, col[FC_H_N5]), &h_n5) ||
            !csv_parse_int(csv_get(reader, col[FC_A_N5]), &a_n5))
        {
            set_error(error, error_size, "line %zu: bad season or history count", line);
            goto fail;
        }

        SplitId split = feature_split_of(season);

        /* test rows: skipped here, before their result letter or any value is parsed */
        if (split == SPLIT_TEST && !options->load_test)
        {
            report->skipped_test_rows++;
            continue;
        }

        if (h_n5 < FEATURE_MIN_HISTORY || a_n5 < FEATURE_MIN_HISTORY)
        {
            report->excluded++;
            continue;
        }

        bool has_odds = false;
        const MarketEntry *entry = NULL;

        if (market != NULL)
        {
            MarketEntry key;
            snprintf(key.id, sizeof key.id, "%s", csv_get(reader, col[FC_MATCH_ID]));
            entry = bsearch(&key, market, market_count, sizeof *market, cmp_entry);

            if (entry == NULL)
            {
                set_error(error, error_size, "line %zu: match %s is not in the market file", line, key.id);
                goto fail;
            }

            has_odds = entry->has != 0;
        }

        if (!keep_row(options, split, season, has_odds, report))
            continue;

        const char *result = csv_get(reader, col[F2C_RESULT]);
        int cls = result[0] != '\0' && result[1] == '\0' ? class_of(result[0]) : -1;

        if (cls < 0)
        {
            set_error(error, error_size, "line %zu: bad result '%s' (expected H, D or A)", line, result);
            goto fail;
        }

        double wide[ML2_WIDE];

        for (int k = 0; k < ML2_ODDS_FREE_INPUTS; k++)
        {
            const char *cell = csv_get(reader, col[g_column[k]]);

            if (cell[0] == '\0')
                wide[k] = NAN;
            else if (!csv_parse_double(cell, &wide[k]))
            {
                set_error(error, error_size, "line %zu: column %s: '%s' is not a number", line, feature2_column_name(g_column[k]), cell);
                goto fail;
            }
        }

        for (int k = 0; k < 3; k++)
            wide[43 + k] = has_odds ? entry->ip[k] : NAN;

        int day = (int)feature_date_to_days(csv_get(reader, col[FC_DATE]));

        if (ml2_data_append(&parts[split], wide, cls, season, day, has_odds) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto fail;
        }

        report->usable++;
    }

    csv_close(reader);
    free(market);

    if (status < 0)
    {
        ml2_data_free_all(parts);
        return -1;
    }

    return 0;

fail:
    csv_close(reader);
    free(market);
    ml2_data_free_all(parts);
    return -1;
}

/* ------------------------------------------------------------------ */
/* Preprocessing                                                      */
/* ------------------------------------------------------------------ */

bool ml2_row_used(const Ml2FeatureSet *set, const Ml2Data *data, size_t i)
{
    return !ml2_feature_set_uses_odds(set) || data->has_odds[i];
}

int ml2_fit_pre(Ml2Pre *pre, const Ml2FeatureSet *set, const Ml2Data *const parts[], size_t part_count)
{
    memset(pre, 0, sizeof *pre);
    pre->count = set->count;

    bool odds = ml2_feature_set_uses_odds(set);
    size_t total = 0;

    for (size_t p = 0; p < part_count; p++)
        for (size_t i = 0; i < parts[p]->count; i++)
            total += !odds || parts[p]->has_odds[i];

    if (total == 0)
        return -1;

    for (int k = 0; k < set->count; k++)
    {
        size_t col = (size_t)set->input[k];
        double sum = 0;
        size_t present = 0;

        for (size_t p = 0; p < part_count; p++)
        {
            for (size_t i = 0; i < parts[p]->count; i++)
            {
                if (odds && !parts[p]->has_odds[i])
                    continue;

                double v = parts[p]->x[i * ML2_WIDE + col];

                if (!isnan(v))
                {
                    sum += v;
                    present++;
                }
            }
        }

        pre->fill[k] = present > 0 ? sum / (double)present : 0.0;

        double mean = 0;

        for (size_t p = 0; p < part_count; p++)
        {
            for (size_t i = 0; i < parts[p]->count; i++)
            {
                if (odds && !parts[p]->has_odds[i])
                    continue;

                double v = parts[p]->x[i * ML2_WIDE + col];
                mean += isnan(v) ? pre->fill[k] : v;
            }
        }

        mean /= (double)total;

        double square = 0;

        for (size_t p = 0; p < part_count; p++)
        {
            for (size_t i = 0; i < parts[p]->count; i++)
            {
                if (odds && !parts[p]->has_odds[i])
                    continue;

                double v = parts[p]->x[i * ML2_WIDE + col];
                double d = (isnan(v) ? pre->fill[k] : v) - mean;
                square += d * d;
            }
        }

        double sd = sqrt(square / (double)total);

        pre->mean[k] = mean;
        pre->scale[k] = sd > 1e-12 ? sd : 1.0;
    }

    return 0;
}

void ml2_transform_row(const Ml2Pre *pre, const Ml2FeatureSet *set, const double wide[ML2_WIDE], double *out)
{
    for (int k = 0; k < set->count; k++)
    {
        double v = wide[set->input[k]];

        if (isnan(v))
            v = pre->fill[k];

        out[k] = (v - pre->mean[k]) / pre->scale[k];
    }
}

void ml2_matrix_free(Ml2Matrix *m)
{
    free(m->x);
    free(m->y);
    free(m->season);
    free(m->day);
    free(m->index);
    memset(m, 0, sizeof *m);
}

int ml2_matrix(const Ml2Pre *pre, const Ml2FeatureSet *set, const Ml2Data *data, Ml2Matrix *m)
{
    memset(m, 0, sizeof *m);

    size_t n = 0;

    for (size_t i = 0; i < data->count; i++)
        n += ml2_row_used(set, data, i);

    if (n == 0)
        return 0;

    m->x = malloc(n * (size_t)set->count * sizeof *m->x);
    m->y = malloc(n * sizeof *m->y);
    m->season = malloc(n * sizeof *m->season);
    m->day = malloc(n * sizeof *m->day);
    m->index = malloc(n * sizeof *m->index);

    if (m->x == NULL || m->y == NULL || m->season == NULL || m->day == NULL || m->index == NULL)
    {
        ml2_matrix_free(m);
        return -1;
    }

    size_t r = 0;

    for (size_t i = 0; i < data->count; i++)
    {
        if (!ml2_row_used(set, data, i))
            continue;

        ml2_transform_row(pre, set, &data->x[i * ML2_WIDE], &m->x[r * (size_t)set->count]);
        m->y[r] = data->y[i];
        m->season[r] = data->season[i];
        m->day[r] = data->day[i];
        m->index[r] = i;
        r++;
    }

    m->n = n;
    return 0;
}