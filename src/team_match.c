#include "team_match.h"

#include <stdio.h>
#include <string.h>

#include "csv_reader.h"
#include "historical_data.h"

enum
{
    C_MATCH_ID, C_SEASON, C_DATE, C_GAME_NO, C_TEAM, C_OPPONENT, C_VENUE,
    C_GF, C_GA, C_RESULT, C_POINTS, C_HT_GF, C_HT_GA,
    C_SHOTS, C_SHOTS_A, C_SOT, C_SOT_A, C_FOULS, C_FOULS_A, C_CORNERS, C_CORNERS_A,
    C_YELLOW, C_RED, C_CUM_POINTS, C_CUM_GD, C_CUM_GF, C_CUM_DEDUCTION, C_POSITION,
    C_COUNT
};

static const char *const COLUMN_NAMES[C_COUNT] = {
    "match_id", "season", "date", "game_no", "team", "opponent", "venue",
    "goals_for", "goals_against", "result", "points", "ht_goals_for", "ht_goals_against",
    "shots", "shots_against", "shots_on_target", "shots_on_target_against",
    "fouls", "fouls_against", "corners", "corners_against",
    "yellow_cards", "red_cards", "cum_points", "cum_goal_diff", "cum_goals_for",
    "cum_deduction", "position"
};

static bool copy_required(char *destination, size_t size, const char *source)
{
    size_t length = strlen(source);

    if (length == 0 || length >= size)
        return false;

    memcpy(destination, source, length + 1);
    return true;
}

static bool count_field(const char *text, int *out)
{
    return csv_parse_int(text, out) && *out >= 0;
}

static bool iso_date(const char *text)
{
    if (strlen(text) != 10 || text[4] != '-' || text[7] != '-')
        return false;

    for (int i = 0; i < 10; i++)
        if (i != 4 && i != 7 && (text[i] < '0' || text[i] > '9'))
            return false;

    int month = (text[5] - '0') * 10 + (text[6] - '0');
    int day = (text[8] - '0') * 10 + (text[9] - '0');
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

/* Reads one of the 8 detailed statistics: "" -> missing. */
static bool stat_field(const char *text, int *out, bool *present)
{
    if (text[0] == '\0')
    {
        *out = TEAM_STAT_MISSING;
        *present = false;
        return true;
    }

    *present = true;
    return count_field(text, out);
}

static const char *parse_row(const CsvReader *reader, const int col[], TeamMatch *t)
{
    memset(t, 0, sizeof *t);

#define FIELD(c) csv_get(reader, col[c])

    if (!copy_required(t->match_id, sizeof t->match_id, FIELD(C_MATCH_ID)))
        return "bad match_id";

    if (!historical_parse_season(FIELD(C_SEASON), &t->season_start))
        return "bad season";

    if (!iso_date(FIELD(C_DATE)) || !copy_required(t->date, sizeof t->date, FIELD(C_DATE)))
        return "bad date";

    if (!count_field(FIELD(C_GAME_NO), &t->game_no))
        return "bad game_no";

    if (!copy_required(t->team, sizeof t->team, FIELD(C_TEAM)) ||
        !copy_required(t->opponent, sizeof t->opponent, FIELD(C_OPPONENT)) ||
        strcmp(t->team, t->opponent) == 0)
        return "bad team or opponent";

    if (strcmp(FIELD(C_VENUE), "Home") == 0)
        t->is_home = true;
    else if (strcmp(FIELD(C_VENUE), "Away") == 0)
        t->is_home = false;
    else
        return "bad venue";

    if (!count_field(FIELD(C_GF), &t->goals_for) ||
        !count_field(FIELD(C_GA), &t->goals_against) ||
        !count_field(FIELD(C_HT_GF), &t->ht_goals_for) ||
        !count_field(FIELD(C_HT_GA), &t->ht_goals_against))
        return "bad goals";

    const char *result = FIELD(C_RESULT);
    char expected = t->goals_for > t->goals_against ? 'W' : t->goals_for == t->goals_against ? 'D' : 'L';

    if (result[0] != expected || result[1] != '\0')
        return "result does not agree with goals";

    t->result = expected;

    if (!count_field(FIELD(C_POINTS), &t->points) ||
        t->points != (expected == 'W' ? 3 : expected == 'D' ? 1 : 0))
        return "points do not agree with result";

    bool present[8];
    int *stats[8] = {&t->shots, &t->shots_against, &t->shots_on_target, &t->shots_on_target_against,
                     &t->fouls, &t->fouls_against, &t->corners, &t->corners_against};
    const int stat_columns[8] = {C_SHOTS, C_SHOTS_A, C_SOT, C_SOT_A, C_FOULS, C_FOULS_A, C_CORNERS, C_CORNERS_A};
    int present_count = 0;

    for (int i = 0; i < 8; i++)
    {
        if (!stat_field(FIELD(stat_columns[i]), stats[i], &present[i]))
            return "bad shots, fouls or corners";

        present_count += present[i] ? 1 : 0;
    }

    if (present_count != 0 && present_count != 8)
        return "only some detailed statistics present";

    t->has_detailed_stats = present_count == 8;

    if (!count_field(FIELD(C_YELLOW), &t->yellow_cards) || !count_field(FIELD(C_RED), &t->red_cards))
        return "bad cards";

    if (!csv_parse_int(FIELD(C_CUM_POINTS), &t->points_after_match) ||
        !csv_parse_int(FIELD(C_CUM_GD), &t->goal_diff_after_match) ||
        !csv_parse_int(FIELD(C_CUM_GF), &t->goals_for_after_match) ||
        !csv_parse_int(FIELD(C_CUM_DEDUCTION), &t->deduction_after_match) ||
        !csv_parse_int(FIELD(C_POSITION), &t->position_after_match) ||
        t->position_after_match < 1)
        return "bad cumulative values";

#undef FIELD
    return NULL;
}

int team_matches_stream(
    const char *path,
    TeamMatchCallback callback,
    void *context,
    TeamLoadReport *report,
    char *error,
    size_t error_size
)
{
    TeamLoadReport local;

    if (report == NULL)
        report = &local;

    memset(report, 0, sizeof *report);

    if (callback == NULL)
    {
        if (error != NULL && error_size > 0)
            snprintf(error, error_size, "No callback given.");

        return -1;
    }

    CsvReader *reader = csv_open(path, error, error_size);

    if (reader == NULL)
        return -1;

    int col[C_COUNT];

    if (csv_require_columns(reader, COLUMN_NAMES, col, C_COUNT, error, error_size) != 0)
    {
        csv_close(reader);
        return -1;
    }

    int status;

    while ((status = csv_next(reader, error, error_size)) == 1)
    {
        report->rows_read++;

        TeamMatch record;
        const char *problem = parse_row(reader, col, &record);

        if (problem != NULL)
        {
            report->invalid_rows++;

            if (report->first_problem[0] == '\0')
                snprintf(report->first_problem, sizeof report->first_problem,
                         "line %zu: %s", csv_line_number(reader), problem);

            continue;
        }

        report->delivered++;

        if (!callback(&record, context))
        {
            report->stopped_early = true;
            break;
        }
    }

    csv_close(reader);
    return status < 0 ? -1 : 0;
}