#include "historical_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "csv_reader.h"

/* Columns we need from matches.csv; the others are ignored. */
enum
{
    C_ID, C_SEASON, C_DATE, C_HOME, C_AWAY, C_HG, C_AG, C_RESULT, C_HTH, C_HTA,
    C_REFEREE,
    C_HS, C_AS, C_HST, C_AST, C_HF, C_AF, C_HC, C_AC, C_HY, C_AY, C_HR, C_AR,
    C_OH, C_OD, C_OA, C_ATT, C_GROUND,
    C_COUNT
};

static const char *const COLUMN_NAMES[C_COUNT] = {
    "match_id", "season", "date", "home", "away", "home_goals", "away_goals",
    "result", "ht_home_goals", "ht_away_goals",
    "referee",
    "home_shots", "away_shots", "home_shots_on_target", "away_shots_on_target",
    "home_fouls", "away_fouls", "home_corners", "away_corners",
    "home_yellow", "away_yellow", "home_red", "away_red",
    "odds_home", "odds_draw", "odds_away", "attendance", "ground"
};

/* ---------------- small helpers ---------------- */

bool historical_parse_season(const char *label, int *season_start)
{
    if (label == NULL)
    {
        return false;
    }

    /* "YYYY" + a dash (ASCII '-' or the UTF-8 en dash) + "YY" */
    for (int i = 0; i < 4; i++)
    {
        if (label[i] < '0' || label[i] > '9')
        {
            return false;
        }
    }

    const char *p = label + 4;

    if (*p == '-')
    {
        p += 1;
    }
    else if ((unsigned char)p[0] == 0xE2 && (unsigned char)p[1] == 0x80 &&
             (unsigned char)p[2] == 0x93)
    {
        p += 3;
    }
    else
    {
        return false;
    }

    /* The end year has two digits ("1992–93") or, for 1999–2000, four. */
    size_t end_digits = 0;

    while (p[end_digits] >= '0' && p[end_digits] <= '9')
    {
        end_digits++;
    }

    if ((end_digits != 2 && end_digits != 4) || p[end_digits] != '\0')
    {
        return false;
    }

    int start = (label[0] - '0') * 1000 + (label[1] - '0') * 100 +
                (label[2] - '0') * 10 + (label[3] - '0');
    int end = 0;

    for (size_t i = 0; i < end_digits; i++)
    {
        end = end * 10 + (p[i] - '0');
    }

    int expected = end_digits == 2 ? (start + 1) % 100 : start + 1;

    if (start < 1800 || start > 2200 || end != expected)
    {
        return false;
    }

    *season_start = start;
    return true;
}

/* YYYY-MM-DD that exists in the calendar. */
static bool is_iso_date(const char *date)
{
    if (strlen(date) != 10)
    {
        return false;
    }

    for (int i = 0; i < 10; i++)
    {
        bool dash = (i == 4 || i == 7);

        if (dash ? date[i] != '-' : (date[i] < '0' || date[i] > '9'))
        {
            return false;
        }
    }

    int year = atoi(date);
    int month = atoi(date + 5);
    int day = atoi(date + 8);
    static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    if (year < 1800 || month < 1 || month > 12)
    {
        return false;
    }

    int limit = days[month - 1];

    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0))
    {
        limit = 29;
    }

    return day >= 1 && day <= limit;
}

/* Copies text if it fits (and is not empty when `required`). */
static bool copy_text(char *destination, size_t size, const char *source, bool required)
{
    size_t length = strlen(source);

    if (length >= size || (required && length == 0))
    {
        return false;
    }

    memcpy(destination, source, length + 1);
    return true;
}

/* A count that may be empty (-> HIST_MISSING) but must not be negative. */
static bool optional_count(const char *text, int *out)
{
    if (text[0] == '\0')
    {
        *out = HIST_MISSING;
        return true;
    }

    return csv_parse_int(text, out) && *out >= 0;
}

static bool required_count(const char *text, int *out)
{
    return csv_parse_int(text, out) && *out >= 0;
}

/* ---------------- parsing one row ---------------- */

/* Returns NULL if the row is fine, otherwise a short reason. */
static const char *parse_row(const CsvReader *reader, const int col[], HistoricalMatch *m)
{
    memset(m, 0, sizeof *m);

#define FIELD(c) csv_get(reader, col[c])

    if (!copy_text(m->match_id, sizeof m->match_id, FIELD(C_ID), true))
        return "bad match_id";

    if (!historical_parse_season(FIELD(C_SEASON), &m->season_start))
        return "bad season";

    if (!is_iso_date(FIELD(C_DATE)) || !copy_text(m->date, sizeof m->date, FIELD(C_DATE), true))
        return "bad date";

    if (!copy_text(m->home_team, sizeof m->home_team, FIELD(C_HOME), true) ||
        !copy_text(m->away_team, sizeof m->away_team, FIELD(C_AWAY), true) ||
        strcmp(m->home_team, m->away_team) == 0)
        return "bad team names";

    if (!required_count(FIELD(C_HG), &m->home_goals) ||
        !required_count(FIELD(C_AG), &m->away_goals))
        return "bad goals";

    const char *result = FIELD(C_RESULT);
    char expected = m->home_goals > m->away_goals ? 'H'
                  : m->home_goals < m->away_goals ? 'A' : 'D';

    if (result[0] != expected || result[1] != '\0')
        return "result does not agree with the goals";

    m->result = expected;

    if (!optional_count(FIELD(C_HTH), &m->ht_home_goals) ||
        !optional_count(FIELD(C_HTA), &m->ht_away_goals))
        return "bad half-time goals";

    if (!optional_count(FIELD(C_HS), &m->home_shots) ||
        !optional_count(FIELD(C_AS), &m->away_shots) ||
        !optional_count(FIELD(C_HST), &m->home_shots_on_target) ||
        !optional_count(FIELD(C_AST), &m->away_shots_on_target) ||
        !optional_count(FIELD(C_HF), &m->home_fouls) ||
        !optional_count(FIELD(C_AF), &m->away_fouls) ||
        !optional_count(FIELD(C_HC), &m->home_corners) ||
        !optional_count(FIELD(C_AC), &m->away_corners) ||
        !optional_count(FIELD(C_HY), &m->home_yellow) ||
        !optional_count(FIELD(C_AY), &m->away_yellow) ||
        !optional_count(FIELD(C_HR), &m->home_red) ||
        !optional_count(FIELD(C_AR), &m->away_red) ||
        !optional_count(FIELD(C_ATT), &m->attendance))
        return "bad statistic";

    /* Odds: all three or none. */
    const char *oh = FIELD(C_OH);
    const char *od = FIELD(C_OD);
    const char *oa = FIELD(C_OA);

    if (oh[0] == '\0' && od[0] == '\0' && oa[0] == '\0')
    {
        m->has_odds = false;
    }
    else if (csv_parse_double(oh, &m->odds_home) &&
             csv_parse_double(od, &m->odds_draw) &&
             csv_parse_double(oa, &m->odds_away) &&
             m->odds_home > 1.0 && m->odds_draw > 1.0 && m->odds_away > 1.0)
    {
        m->has_odds = true;
    }
    else
    {
        return "bad betting odds";
    }

    if (!copy_text(m->referee, sizeof m->referee, FIELD(C_REFEREE), false) ||
        !copy_text(m->ground, sizeof m->ground, FIELD(C_GROUND), false))
        return "referee or ground too long";

#undef FIELD
    return NULL;
}

/* ---------------- loading ---------------- */

static int compare_chronological(const void *a, const void *b)
{
    const HistoricalMatch *x = a;
    const HistoricalMatch *y = b;
    int c = strcmp(x->date, y->date);
    return c != 0 ? c : strcmp(x->match_id, y->match_id);
}

static int compare_ids_of_pointers(const void *a, const void *b)
{
    const HistoricalMatch *x = *(const HistoricalMatch *const *)a;
    const HistoricalMatch *y = *(const HistoricalMatch *const *)b;
    return strcmp(x->match_id, y->match_id);
}

static int compare_ids_then_position(const void *a, const void *b)
{
    const HistoricalMatch *x = *(const HistoricalMatch *const *)a;
    const HistoricalMatch *y = *(const HistoricalMatch *const *)b;
    int c = strcmp(x->match_id, y->match_id);

    if (c != 0)
    {
        return c;
    }

    return (x > y) - (x < y);
}

static void fail_message(char *error, size_t size, const char *text)
{
    if (error != NULL && size > 0)
    {
        snprintf(error, size, "%s", text);
    }
}

int historical_load_matches(
    const char *path,
    HistoricalMatch **matches_out,
    size_t *count_out,
    HistoricalLoadReport *report,
    char *error,
    size_t error_size
)
{
    HistoricalLoadReport local;

    if (report == NULL)
    {
        report = &local;
    }

    memset(report, 0, sizeof *report);

    if (matches_out == NULL || count_out == NULL)
    {
        fail_message(error, error_size, "Invalid arguments.");
        return -1;
    }

    *matches_out = NULL;
    *count_out = 0;

    CsvReader *reader = csv_open(path, error, error_size);

    if (reader == NULL)
    {
        return -1;
    }

    int col[C_COUNT];

    if (csv_require_columns(reader, COLUMN_NAMES, col, C_COUNT, error, error_size) != 0)
    {
        csv_close(reader);
        return -1;
    }

    HistoricalMatch *all = NULL;
    size_t count = 0;
    size_t capacity = 0;
    int status;

    while ((status = csv_next(reader, error, error_size)) == 1)
    {
        report->rows_read++;

        HistoricalMatch row;
        const char *problem = parse_row(reader, col, &row);

        if (problem == NULL)
        {
            /* Duplicate ids are found later, after sorting by id (see below). */
            if (count == capacity)
            {
                size_t bigger = capacity == 0 ? 1024 : capacity * 2;
                HistoricalMatch *grown = realloc(all, bigger * sizeof *all);

                if (grown == NULL)
                {
                    fail_message(error, error_size, "Not enough memory.");
                    free(all);
                    csv_close(reader);
                    return -1;
                }

                all = grown;
                capacity = bigger;
            }

            all[count++] = row;
            continue;
        }

        report->invalid_rows++;

        if (report->first_problem[0] == '\0')
        {
            snprintf(report->first_problem, sizeof report->first_problem,
                     "line %zu: %s", csv_line_number(reader), problem);
        }
    }

    csv_close(reader);

    if (status < 0)
    {
        free(all);
        return -1;
    }

    /* Remove repeated match ids (keep the first of each). */
    if (count > 1)
    {
        HistoricalMatch **by_id = malloc(count * sizeof *by_id);

        if (by_id == NULL)
        {
            fail_message(error, error_size, "Not enough memory.");
            free(all);
            return -1;
        }

        for (size_t i = 0; i < count; i++)
        {
            by_id[i] = &all[i];
        }

        /* Same id: the row that came first in the file sorts first. */
        qsort(by_id, count, sizeof *by_id, compare_ids_then_position);

        bool *drop = calloc(count, sizeof *drop);

        if (drop == NULL)
        {
            fail_message(error, error_size, "Not enough memory.");
            free(by_id);
            free(all);
            return -1;
        }

        for (size_t i = 1; i < count; i++)
        {
            if (strcmp(by_id[i - 1]->match_id, by_id[i]->match_id) == 0)
            {
                drop[by_id[i] - all] = true;
            }
        }

        size_t kept = 0;

        for (size_t i = 0; i < count; i++)
        {
            if (drop[i])
            {
                report->duplicate_ids++;

                if (report->first_problem[0] == '\0')
                {
                    snprintf(report->first_problem, sizeof report->first_problem,
                             "duplicate match_id %s", all[i].match_id);
                }

                continue;
            }

            all[kept++] = all[i];
        }

        count = kept;
        free(drop);
        free(by_id);
    }

    if (count > 1)
    {
        qsort(all, count, sizeof *all, compare_chronological);
    }

    report->loaded = count;
    *matches_out = all;
    *count_out = count;
    return 0;
}

/* ---------------- conversion ---------------- */

void historical_to_match(const HistoricalMatch *source, Match *out)
{
    memset(out, 0, sizeof *out);

    snprintf(out->game_id, sizeof out->game_id, "%s", source->match_id);
    out->season = source->season_start;
    snprintf(out->date, sizeof out->date, "%s", source->date);
    out->start_time[0] = '\0';                  /* not in the historical data */
    snprintf(out->home_team, sizeof out->home_team, "%s", source->home_team);
    snprintf(out->away_team, sizeof out->away_team, "%s", source->away_team);
    out->home_score = source->home_goals;
    out->away_score = source->away_goals;
    out->has_score = true;
    snprintf(out->status, sizeof out->status, "final");
}

int historical_to_matches(
    const HistoricalMatch matches[],
    size_t count,
    Match **matches_out,
    size_t *count_out
)
{
    if (matches_out == NULL || count_out == NULL || (matches == NULL && count > 0))
    {
        return -1;
    }

    *matches_out = NULL;
    *count_out = 0;

    if (count == 0)
    {
        return 0;
    }

    Match *converted = malloc(count * sizeof *converted);

    if (converted == NULL)
    {
        return -1;
    }

    for (size_t i = 0; i < count; i++)
    {
        historical_to_match(&matches[i], &converted[i]);
    }

    *matches_out = converted;
    *count_out = count;
    return 0;
}

/* ---------------- lookup ---------------- */

int match_lookup_build(MatchLookup *lookup, const HistoricalMatch matches[], size_t count)
{
    if (lookup == NULL || (matches == NULL && count > 0))
    {
        return -1;
    }

    lookup->sorted = NULL;
    lookup->count = 0;

    if (count == 0)
    {
        return 0;
    }

    const HistoricalMatch **sorted = malloc(count * sizeof *sorted);

    if (sorted == NULL)
    {
        return -1;
    }

    for (size_t i = 0; i < count; i++)
    {
        sorted[i] = &matches[i];
    }

    qsort(sorted, count, sizeof *sorted, compare_ids_of_pointers);

    lookup->sorted = sorted;
    lookup->count = count;
    return 0;
}

void match_lookup_free(MatchLookup *lookup)
{
    if (lookup == NULL)
    {
        return;
    }

    free(lookup->sorted);
    lookup->sorted = NULL;
    lookup->count = 0;
}

const HistoricalMatch *match_lookup_find(const MatchLookup *lookup, const char *match_id)
{
    if (lookup == NULL || match_id == NULL)
    {
        return NULL;
    }

    size_t low = 0;
    size_t high = lookup->count;

    while (low < high)
    {
        size_t middle = low + (high - low) / 2;
        int c = strcmp(lookup->sorted[middle]->match_id, match_id);

        if (c == 0)
        {
            return lookup->sorted[middle];
        }

        if (c < 0)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }

    return NULL;
}