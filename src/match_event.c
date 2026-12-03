#include "match_event.h"

#include <stdio.h>
#include <string.h>

#include "csv_reader.h"

enum { C_MATCH_ID, C_MINUTE, C_EVENT, C_TEAM, C_PLAYER_ID, C_PLAYER, C_ASSIST_ID, C_ASSIST, C_COUNT };

static const char *const COLUMN_NAMES[C_COUNT] = {
    "match_id", "minute", "event", "team", "player_pl_id", "player", "assist_pl_id", "assist"
};

static const struct { const char *name; EventType type; } TYPES[] = {
    {"Goal", EVENT_GOAL}, {"Penalty goal", EVENT_PENALTY_GOAL}, {"Own goal", EVENT_OWN_GOAL},
    {"Yellow card", EVENT_YELLOW_CARD}, {"Second yellow card", EVENT_SECOND_YELLOW},
    {"Red card", EVENT_RED_CARD}
};

const char *event_type_name(EventType type)
{
    for (size_t i = 0; i < sizeof TYPES / sizeof TYPES[0]; i++)
        if (TYPES[i].type == type)
            return TYPES[i].name;

    return "Unknown";
}

static bool copy_required(char *destination, size_t size, const char *source)
{
    size_t length = strlen(source);

    if (length == 0 || length >= size)
        return false;

    memcpy(destination, source, length + 1);
    return true;
}

static const char *parse_row(const CsvReader *reader, const int col[], MatchEvent *e)
{
    memset(e, 0, sizeof *e);

#define FIELD(c) csv_get(reader, col[c])

    if (!copy_required(e->match_id, sizeof e->match_id, FIELD(C_MATCH_ID)))
        return "bad match_id";

    if (!csv_parse_int(FIELD(C_MINUTE), &e->minute) || e->minute < 0 || e->minute > 130)
        return "bad minute";

    bool known = false;

    for (size_t i = 0; i < sizeof TYPES / sizeof TYPES[0]; i++)
    {
        if (strcmp(FIELD(C_EVENT), TYPES[i].name) == 0)
        {
            e->type = TYPES[i].type;
            known = true;
            break;
        }
    }

    if (!known)
        return "unknown event type";

    if (!copy_required(e->team, sizeof e->team, FIELD(C_TEAM)))
        return "bad team";

    if (!csv_parse_int(FIELD(C_PLAYER_ID), &e->player_id) || e->player_id <= 0 ||
        !copy_required(e->player, sizeof e->player, FIELD(C_PLAYER)))
        return "bad player";

    const char *assist_id = FIELD(C_ASSIST_ID);
    const char *assist = FIELD(C_ASSIST);

    if (assist_id[0] != '\0' || assist[0] != '\0')
    {
        if (e->type != EVENT_GOAL && e->type != EVENT_PENALTY_GOAL)
            return "assist on an event that is not a goal";

        if (!csv_parse_int(assist_id, &e->assist_id) || e->assist_id <= 0 ||
            !copy_required(e->assist, sizeof e->assist, assist))
            return "bad assist";

        e->has_assist = true;
    }

#undef FIELD
    return NULL;
}

int match_events_stream(
    const char *path,
    MatchEventCallback callback,
    void *context,
    EventLoadReport *report,
    char *error,
    size_t error_size
)
{
    EventLoadReport local;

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

        MatchEvent event;
        const char *problem = parse_row(reader, col, &event);

        if (problem != NULL)
        {
            report->invalid_rows++;

            if (report->first_problem[0] == '\0')
                snprintf(report->first_problem, sizeof report->first_problem,
                         "line %zu: %s", csv_line_number(reader), problem);

            continue;
        }

        report->delivered++;

        if (!callback(&event, context))
        {
            report->stopped_early = true;
            break;
        }
    }

    csv_close(reader);
    return status < 0 ? -1 : 0;
}