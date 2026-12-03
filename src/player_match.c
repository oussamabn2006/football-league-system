#include "player_match.h"

#include <stdio.h>
#include <string.h>

#include "csv_reader.h"
#include "historical_data.h"

enum
{
    C_PLAYER_ID, C_PLAYER, C_POSITION, C_SEASON, C_GAME_NO, C_MATCH_ID, C_TEAM,
    C_OPPONENT, C_VENUE, C_MINUTES, C_STARTED, C_GOALS, C_ASSISTS, C_OWN_GOALS,
    C_CLEAN_SHEET, C_YELLOW, C_RED, C_XG, C_XA,
    C_COUNT
};

static const char *const COLUMN_NAMES[C_COUNT] = {
    "player_id", "player", "position", "season", "game_no", "match_id", "team",
    "opponent", "venue", "minutes", "started", "goals", "assists", "own_goals",
    "clean_sheet", "yellow_cards", "red_cards", "expected_goals", "expected_assists"
};

static bool copy_required(char *destination, size_t size, const char *source)
{
    size_t length = strlen(source);

    if (length == 0 || length >= size)
    {
        return false;
    }

    memcpy(destination, source, length + 1);
    return true;
}

static bool count_field(const char *text, int *out)
{
    return csv_parse_int(text, out) && *out >= 0;
}

static bool flag_field(const char *text, bool *out)
{
    if (strcmp(text, "0") == 0)
    {
        *out = false;
        return true;
    }

    if (strcmp(text, "1") == 0)
    {
        *out = true;
        return true;
    }

    return false;
}

/* Empty = not available; otherwise a number that is not negative. */
static bool optional_decimal(const char *text, bool *present, double *value)
{
    if (text[0] == '\0')
    {
        *present = false;
        *value = PLAYER_MISSING_XG;
        return true;
    }

    *present = csv_parse_double(text, value) && *value >= 0.0;
    return *present;
}

/* Returns NULL if the row is fine, otherwise a short reason. */
static const char *parse_row(const CsvReader *reader, const int col[], PlayerMatch *p)
{
    memset(p, 0, sizeof *p);

#define FIELD(c) csv_get(reader, col[c])

    if (!csv_parse_int(FIELD(C_PLAYER_ID), &p->player_id) || p->player_id <= 0)
        return "bad player_id";

    if (!copy_required(p->name, sizeof p->name, FIELD(C_PLAYER)))
        return "bad player name";

    const char *position = FIELD(C_POSITION);

    if (position[0] == '\0')
        p->position = '?';
    else if (position[1] == '\0' && strchr("GDMFS", position[0]) != NULL)
        p->position = position[0];
    else
        return "bad position";

    if (!historical_parse_season(FIELD(C_SEASON), &p->season_start))
        return "bad season";

    if (!count_field(FIELD(C_GAME_NO), &p->game_no))
        return "bad game_no";

    if (!copy_required(p->match_id, sizeof p->match_id, FIELD(C_MATCH_ID)))
        return "bad match_id";

    if (!copy_required(p->team, sizeof p->team, FIELD(C_TEAM)) ||
        !copy_required(p->opponent, sizeof p->opponent, FIELD(C_OPPONENT)) ||
        strcmp(p->team, p->opponent) == 0)
        return "bad team or opponent";

    const char *venue = FIELD(C_VENUE);

    if (strcmp(venue, "Home") == 0)
        p->is_home = true;
    else if (strcmp(venue, "Away") == 0)
        p->is_home = false;
    else
        return "bad venue";

    if (!count_field(FIELD(C_MINUTES), &p->minutes) || p->minutes > 150)
        return "bad minutes";

    if (!flag_field(FIELD(C_STARTED), &p->started))
        return "bad started flag";

    if (!count_field(FIELD(C_GOALS), &p->goals) ||
        !count_field(FIELD(C_ASSISTS), &p->assists) ||
        !count_field(FIELD(C_OWN_GOALS), &p->own_goals) ||
        !count_field(FIELD(C_YELLOW), &p->yellow_cards) ||
        !count_field(FIELD(C_RED), &p->red_cards))
        return "bad goals, assists or cards";

    if (!flag_field(FIELD(C_CLEAN_SHEET), &p->clean_sheet))
        return "bad clean_sheet flag";

    if (!optional_decimal(FIELD(C_XG), &p->has_xg, &p->expected_goals) ||
        !optional_decimal(FIELD(C_XA), &p->has_xa, &p->expected_assists))
        return "bad expected goals or assists";

#undef FIELD
    return NULL;
}

int player_matches_stream(
    const char *path,
    PlayerMatchCallback callback,
    void *context,
    PlayerLoadReport *report,
    char *error,
    size_t error_size
)
{
    PlayerLoadReport local;

    if (report == NULL)
    {
        report = &local;
    }

    memset(report, 0, sizeof *report);

    if (callback == NULL)
    {
        if (error != NULL && error_size > 0)
        {
            snprintf(error, error_size, "No callback given.");
        }

        return -1;
    }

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

    int status;

    while ((status = csv_next(reader, error, error_size)) == 1)
    {
        report->rows_read++;

        PlayerMatch record;
        const char *problem = parse_row(reader, col, &record);

        if (problem != NULL)
        {
            report->invalid_rows++;

            if (report->first_problem[0] == '\0')
            {
                snprintf(report->first_problem, sizeof report->first_problem,
                         "line %zu: %s", csv_line_number(reader), problem);
            }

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