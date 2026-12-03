#include "match_detail.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "csv_reader.h"
#include "match_query.h"

#define MAX_EVENTS 160
#define MAX_PLAYERS 48
#define NAME_SIZE 80

typedef struct
{
    int minute;
    char kind[20];          /* goal, penalty_goal, own_goal, yellow_card, second_yellow, red_card */
    int side;               /* 0 home, 1 away: the side the goal counts for / the side of the carded player */
    char player[NAME_SIZE];
    char assist[NAME_SIZE];
} Event;

typedef struct
{
    char name[NAME_SIZE];
    char position[8];
    int minutes, started, goals, assists, own_goals, yellow, red;
} Player;

static void unavailable(JsonBuf *json, const char *code, const char *message)
{
    json_begin_object(json);
    json_kbool(json, "available", false);
    json_kstring(json, "code", code);
    json_kstring(json, "message", message);
    json_end_object(json);
}

static void path_join(char *out, size_t size, const char *dir, const char *file)
{
    snprintf(out, size, "%s/%s", dir, file);
}

static void optional_int(JsonBuf *json, const char *key, const char *text)
{
    int value;

    if (csv_parse_int(text, &value))
        json_kint(json, key, value);
    else
        json_knull(json, key);
}

/* {"home":n,"away":n}, or null when either number is missing */
static void stat_pair(JsonBuf *json, const char *key, const char *home, const char *away)
{
    int h, a;

    json_key(json, key);

    if (csv_parse_int(home, &h) && csv_parse_int(away, &a))
    {
        json_begin_object(json);
        json_kint(json, "home", h);
        json_kint(json, "away", a);
        json_end_object(json);
    }
    else
        json_null(json);
}

static int event_kind(const char *name, char *kind, size_t size)
{
    static const struct { const char *file_name, *kind; } table[] = {
        { "Goal", "goal" }, { "Penalty goal", "penalty_goal" }, { "Own goal", "own_goal" },
        { "Yellow card", "yellow_card" }, { "Second yellow card", "second_yellow" }, { "Red card", "red_card" },
    };

    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++)
        if (strcmp(name, table[i].file_name) == 0)
        {
            snprintf(kind, size, "%s", table[i].kind);
            return 0;
        }

    return -1;
}

/* the match row of matches.csv: checked against the season file, then the extra fields are written */
static int write_info_and_stats(JsonBuf *json, const char *dir, const Match *m, const char **code, const char **message)
{
    static const char *const need[] = {
        "match_id", "date", "home", "away", "home_goals", "away_goals", "ht_home_goals", "ht_away_goals", "referee",
        "home_shots", "away_shots", "home_shots_on_target", "away_shots_on_target", "home_fouls", "away_fouls",
        "home_corners", "away_corners", "home_yellow", "away_yellow", "home_red", "away_red", "attendance", "ground",
    };
    char path[400], error[200];
    int col[sizeof need / sizeof need[0]];
    CsvReader *reader;
    int status;

    path_join(path, sizeof path, dir, "matches.csv");
    reader = csv_open(path, error, sizeof error);

    if (reader == NULL)
    {
        *code = "no_history";
        *message = "The historical dataset (matches.csv) was not found, so match details are not available.";
        return -1;
    }

    if (csv_require_columns(reader, need, col, sizeof need / sizeof need[0], error, sizeof error) != 0)
    {
        csv_close(reader);
        *code = "read_error";
        *message = "matches.csv does not have the expected columns.";
        return -1;
    }

    while ((status = csv_next(reader, error, sizeof error)) == 1)
    {
        int hg, ag;

        if (strcmp(csv_get(reader, col[0]), m->game_id) != 0)
            continue;

        if (strcmp(csv_get(reader, col[1]), m->date) != 0 || strcmp(csv_get(reader, col[2]), m->home_team) != 0 ||
            strcmp(csv_get(reader, col[3]), m->away_team) != 0 || !csv_parse_int(csv_get(reader, col[4]), &hg) ||
            !csv_parse_int(csv_get(reader, col[5]), &ag) || hg != m->home_score || ag != m->away_score)
        {
            csv_close(reader);
            *code = "mismatch";
            *message = "The historical dataset describes a different match under this id, so its details are not shown.";
            return -1;
        }

        json_key(json, "info");
        json_begin_object(json);
        json_kstring(json, "referee", csv_get(reader, col[8])[0] != '\0' ? csv_get(reader, col[8]) : NULL);
        json_kstring(json, "ground", csv_get(reader, col[22])[0] != '\0' ? csv_get(reader, col[22]) : NULL);
        optional_int(json, "attendance", csv_get(reader, col[21]));
        json_key(json, "half_time");

        {
            int h, a;

            if (csv_parse_int(csv_get(reader, col[6]), &h) && csv_parse_int(csv_get(reader, col[7]), &a))
            {
                json_begin_object(json);
                json_kint(json, "home", h);
                json_kint(json, "away", a);
                json_end_object(json);
            }
            else
                json_null(json);
        }

        json_end_object(json);
        json_key(json, "stats");
        json_begin_object(json);
        stat_pair(json, "shots", csv_get(reader, col[9]), csv_get(reader, col[10]));
        stat_pair(json, "shots_on_target", csv_get(reader, col[11]), csv_get(reader, col[12]));
        stat_pair(json, "corners", csv_get(reader, col[15]), csv_get(reader, col[16]));
        stat_pair(json, "fouls", csv_get(reader, col[13]), csv_get(reader, col[14]));
        stat_pair(json, "yellow_cards", csv_get(reader, col[17]), csv_get(reader, col[18]));
        stat_pair(json, "red_cards", csv_get(reader, col[19]), csv_get(reader, col[20]));
        json_end_object(json);
        csv_close(reader);
        return 0;
    }

    csv_close(reader);

    if (status < 0)
    {
        *code = "read_error";
        *message = "matches.csv could not be read.";
    }
    else
    {
        *code = "not_in_history";
        *message = "This match is not in the historical dataset (it covers seasons up to 2025/26).";
    }

    return -1;
}

static int by_minute(const void *a, const void *b)
{
    const Event *x = a, *y = b;
    return x->minute != y->minute ? (x->minute < y->minute ? -1 : 1) : 0;
}

static int read_events(const char *dir, const Match *m, Event *events, int *count, int *goals_home, int *goals_away)
{
    static const char *const need[] = { "match_id", "minute", "event", "team", "player", "assist" };
    char path[400], error[200];
    int col[6];
    CsvReader *reader;
    int status;

    *count = 0;
    *goals_home = *goals_away = 0;
    path_join(path, sizeof path, dir, "match_events.csv");
    reader = csv_open(path, error, sizeof error);

    if (reader == NULL)
        return -1;

    if (csv_require_columns(reader, need, col, 6, error, sizeof error) != 0)
    {
        csv_close(reader);
        return -1;
    }

    while ((status = csv_next(reader, error, sizeof error)) == 1)
    {
        Event e;
        int minute, file_side;
        const char *team;

        if (strcmp(csv_get(reader, col[0]), m->game_id) != 0)
            continue;

        team = csv_get(reader, col[3]);
        memset(&e, 0, sizeof e);

        if (!csv_parse_int(csv_get(reader, col[1]), &minute) || event_kind(csv_get(reader, col[2]), e.kind, sizeof e.kind) != 0)
            continue;

        if (strcmp(team, m->home_team) == 0)
            file_side = 0;
        else if (strcmp(team, m->away_team) == 0)
            file_side = 1;
        else
            continue;

        e.minute = minute;
        /* in the file an own goal is listed under the team of the player who scored it: the goal counts for the other side */
        e.side = strcmp(e.kind, "own_goal") == 0 ? 1 - file_side : file_side;
        snprintf(e.player, sizeof e.player, "%s", csv_get(reader, col[4]));
        snprintf(e.assist, sizeof e.assist, "%s", csv_get(reader, col[5]));

        if (strcmp(e.kind, "goal") == 0 || strcmp(e.kind, "penalty_goal") == 0 || strcmp(e.kind, "own_goal") == 0)
        {
            if (e.side == 0)
                (*goals_home)++;
            else
                (*goals_away)++;
        }

        if (*count < MAX_EVENTS)
            events[(*count)++] = e;
    }

    csv_close(reader);

    if (status < 0)
        return -1;

    qsort(events, (size_t)*count, sizeof events[0], by_minute);
    return 0;
}

static int read_players(const char *dir, const Match *m, Player side[2][MAX_PLAYERS], int counts[2])
{
    static const char *const need[] = { "match_id", "player", "position", "team", "minutes", "started", "goals", "assists", "own_goals", "yellow_cards", "red_cards" };
    char path[400], error[200];
    int col[11];
    CsvReader *reader;
    int status;

    counts[0] = counts[1] = 0;
    path_join(path, sizeof path, dir, "player_matches.csv");
    reader = csv_open(path, error, sizeof error);

    if (reader == NULL)
        return -1;

    if (csv_require_columns(reader, need, col, 11, error, sizeof error) != 0)
    {
        csv_close(reader);
        return -1;
    }

    while ((status = csv_next(reader, error, sizeof error)) == 1)
    {
        Player p;
        int s;
        const char *team;

        if (strcmp(csv_get(reader, col[0]), m->game_id) != 0)
            continue;

        team = csv_get(reader, col[3]);
        s = strcmp(team, m->home_team) == 0 ? 0 : strcmp(team, m->away_team) == 0 ? 1 : -1;

        if (s < 0 || counts[s] >= MAX_PLAYERS)
            continue;

        memset(&p, 0, sizeof p);
        snprintf(p.name, sizeof p.name, "%s", csv_get(reader, col[1]));
        snprintf(p.position, sizeof p.position, "%s", csv_get(reader, col[2]));

        if (!csv_parse_int(csv_get(reader, col[4]), &p.minutes) || !csv_parse_int(csv_get(reader, col[5]), &p.started))
            continue;

        (void)csv_parse_int(csv_get(reader, col[6]), &p.goals);
        (void)csv_parse_int(csv_get(reader, col[7]), &p.assists);
        (void)csv_parse_int(csv_get(reader, col[8]), &p.own_goals);
        (void)csv_parse_int(csv_get(reader, col[9]), &p.yellow);
        (void)csv_parse_int(csv_get(reader, col[10]), &p.red);
        side[s][counts[s]++] = p;
    }

    csv_close(reader);
    return status < 0 ? -1 : 0;
}

static void write_lineup(JsonBuf *json, const char *key, const Player *list, int count)
{
    json_key(json, key);
    json_begin_array(json);

    for (int pass = 0; pass < 2; pass++)           /* starters first, then substitutes who played */
        for (int i = 0; i < count; i++)
            if ((list[i].started != 0) == (pass == 0))
            {
                json_begin_object(json);
                json_kstring(json, "player", list[i].name);
                json_kstring(json, "position", list[i].position[0] != '\0' ? list[i].position : NULL);
                json_kbool(json, "started", list[i].started != 0);
                json_kint(json, "minutes", list[i].minutes);
                json_kint(json, "goals", list[i].goals);
                json_kint(json, "assists", list[i].assists);
                json_kint(json, "own_goals", list[i].own_goals);
                json_kint(json, "yellow_cards", list[i].yellow);
                json_kint(json, "red_cards", list[i].red);
                json_end_object(json);
            }

    json_end_array(json);
}

void match_detail_write(JsonBuf *json, const char *history_dir, const Match *m)
{
    JsonBuf body;
    const char *code = NULL, *message = NULL;
    Event events[MAX_EVENTS];
    Player players[2][MAX_PLAYERS];
    int event_count = 0, goals_home = 0, goals_away = 0, counts[2] = { 0, 0 };
    bool events_ok, players_ok;

    if (!match_is_finished(m))
    {
        unavailable(json, "not_played", "Details appear after the match has been played.");
        return;
    }

    if (history_dir == NULL || history_dir[0] == '\0')
    {
        unavailable(json, "no_history", "No historical dataset folder is configured, so match details are not available.");
        return;
    }

    json_init(&body);
    json_begin_object(&body);
    json_kbool(&body, "available", true);
    json_kstring(&body, "source", "historical dataset");

    if (write_info_and_stats(&body, history_dir, m, &code, &message) != 0)
    {
        json_free(&body);
        unavailable(json, code, message);
        return;
    }

    events_ok = read_events(history_dir, m, events, &event_count, &goals_home, &goals_away) == 0;
    players_ok = read_players(history_dir, m, players, counts) == 0;

    json_key(&body, "events");
    json_begin_array(&body);

    for (int i = 0; events_ok && i < event_count; i++)
    {
        json_begin_object(&body);
        json_kint(&body, "minute", events[i].minute);
        json_kstring(&body, "type", events[i].kind);
        json_kstring(&body, "side", events[i].side == 0 ? "home" : "away");
        json_kstring(&body, "team", events[i].side == 0 ? m->home_team : m->away_team);
        json_kstring(&body, "player", events[i].player);
        json_kstring(&body, "assist", events[i].assist[0] != '\0' ? events[i].assist : NULL);
        json_end_object(&body);
    }

    json_end_array(&body);
    /* complete = the goals listed add up to the final score; otherwise the page says the list may be incomplete */
    json_kbool(&body, "events_available", events_ok && event_count > 0);
    json_kbool(&body, "events_complete", events_ok && goals_home == m->home_score && goals_away == m->away_score);
    json_key(&body, "lineups");
    json_begin_object(&body);
    write_lineup(&body, "home", players[0], players_ok ? counts[0] : 0);
    write_lineup(&body, "away", players[1], players_ok ? counts[1] : 0);
    json_end_object(&body);
    json_kbool(&body, "lineups_available", players_ok && counts[0] > 0 && counts[1] > 0);
    json_end_object(&body);

    if (json_failed(&body))
        unavailable(json, "read_error", "The match details could not be built.");
    else
        json_raw_value(json, json_text(&body));

    json_free(&body);
}
