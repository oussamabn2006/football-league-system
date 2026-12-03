#include "api_service.h"
#include "match_detail.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dataset.h"
#include "match_query.h"
#include "ml2_model.h"
#include "standings.h"

#define FIRST_POSSIBLE_YEAR 1990
#define LAST_POSSIBLE_YEAR 2099
#define FORM_ENTRIES 5
#define H2H_LISTED 8
#define TEAM_PAGE_PREDICTIONS 5
#define FAR_FUTURE "9999-12-31"

typedef struct
{
    const char *code;
    char message[320];
} ApiError;

static int fail(ApiError *error, const char *code, const char *format, ...)
{
    va_list args;

    error->code = code;
    va_start(args, format);
    vsnprintf(error->message, sizeof error->message, format, args);
    va_end(args);
    return -1;
}

/* ---------------------------------------------------------------- loading */

void api_init(ApiContext *context)
{
    memset(context, 0, sizeof *context);
    context->model_code = PRED_E_NOT_READY;
    snprintf(context->model_error, sizeof context->model_error, "model not opened");
}

void api_free(ApiContext *context)
{
    predictor_close(&context->predictor);
    free(context->matches);
    free(context->cache);
    api_init(context);
}

static bool file_exists(const char *path)
{
    FILE *file = fopen(path, "rb");

    if (file == NULL)
        return false;

    fclose(file);
    return true;
}

static void summarize_seasons(ApiContext *context)
{
    context->season_count = 0;
    context->current_season = 0;

    for (size_t i = 0; i < context->count;)
    {
        int season = context->matches[i].season;
        size_t j = i;
        ApiSeason *s;
        TeamList teams;

        /* the list is sorted by date, so a season's matches are not guaranteed to be adjacent: collect by scan */
        if (context->season_count >= API_MAX_SEASONS)
            break;

        bool known = false;

        for (size_t k = 0; k < context->season_count; k++)
            if (context->seasons[k].season == season)
                known = true;

        if (known)
        {
            i++;
            continue;
        }

        s = &context->seasons[context->season_count++];
        memset(s, 0, sizeof *s);
        s->season = season;

        Match *subset = malloc(context->count * sizeof *subset);
        size_t n = 0;

        if (subset == NULL)
        {
            context->season_count--;
            return;
        }

        for (j = 0; j < context->count; j++)
            if (context->matches[j].season == season)
                subset[n++] = context->matches[j];

        s->matches = n;

        for (size_t k = 0; k < n; k++)
        {
            if (match_is_finished(&subset[k]))
                s->finished++;
            else if (match_is_upcoming(&subset[k]))
                s->upcoming++;

            if (s->first_date[0] == '\0' || strcmp(subset[k].date, s->first_date) < 0)
                snprintf(s->first_date, sizeof s->first_date, "%s", subset[k].date);

            if (strcmp(subset[k].date, s->last_date) > 0)
                snprintf(s->last_date, sizeof s->last_date, "%s", subset[k].date);
        }

        s->teams = list_teams(subset, n, &teams);
        s->complete = s->teams >= 2 && s->finished == s->matches && s->matches == s->teams * (s->teams - 1);
        free(subset);
        i++;
    }

    /* seasons in ascending order */
    for (size_t a = 0; a + 1 < context->season_count; a++)
        for (size_t b = a + 1; b < context->season_count; b++)
            if (context->seasons[b].season < context->seasons[a].season)
            {
                ApiSeason t = context->seasons[a];
                context->seasons[a] = context->seasons[b];
                context->seasons[b] = t;
            }

    for (size_t k = 0; k < context->season_count; k++)
    {
        if (context->seasons[k].upcoming > 0)
            context->current_season = context->seasons[k].season;
    }

    if (context->current_season == 0 && context->season_count > 0)
        context->current_season = context->seasons[context->season_count - 1].season;
}

int api_load(ApiContext *context, const char *dir, const char *league, const char *model_prefix, char *error, size_t error_size)
{
    return api_load_with_history(context, dir, league, model_prefix, NULL, error, error_size);
}

int api_load_with_history(ApiContext *context, const char *dir, const char *league, const char *model_prefix, const char *history_dir, char *error, size_t error_size)
{
    char path[300], chunk_error[200] = { 0 };
    int latest = 0, from;
    Match *all = NULL;
    size_t total = 0;

    api_free(context);
    api_init(context);
    snprintf(context->dir, sizeof context->dir, "%s", dir != NULL ? dir : "data");
    snprintf(context->league, sizeof context->league, "%s", league != NULL ? league : "epl");
    snprintf(context->model_prefix, sizeof context->model_prefix, "%s", model_prefix != NULL ? model_prefix : PRED_DEFAULT_PREFIX);

    if (history_dir != NULL && history_dir[0] != '\0')
        snprintf(context->history_dir, sizeof context->history_dir, "%s", history_dir);
    else
        snprintf(context->history_dir, sizeof context->history_dir, "%s/external/pl_history_dashboard", context->dir);

    /* the model is opened (and verified against its manifest and fingerprint) first: a problem is reported, not fatal */
    context->model_code = predictor_open(&context->predictor, context->model_prefix, context->model_error, sizeof context->model_error);

    for (int year = FIRST_POSSIBLE_YEAR; year <= LAST_POSSIBLE_YEAR; year++)
        if (dataset_season_path(path, sizeof path, context->dir, context->league, year) == 0 && file_exists(path))
            latest = year;

    if (latest == 0)
    {
        snprintf(error, error_size, "No season files (matches_%s_<year>.csv) were found in '%s'.", context->league, context->dir);
        return -1;
    }

    /* the contiguous run of seasons that ends with the latest one */
    from = latest;

    while (from - 1 >= FIRST_POSSIBLE_YEAR && dataset_season_path(path, sizeof path, context->dir, context->league, from - 1) == 0 && file_exists(path))
        from--;

    for (int start = from; start <= latest; start += DATASET_MAX_SEASONS)
    {
        int end = start + DATASET_MAX_SEASONS - 1 < latest ? start + DATASET_MAX_SEASONS - 1 : latest;
        Match *part = NULL;
        size_t part_count = 0;
        DatasetReport report;
        Match *grown;

        memset(&report, 0, sizeof report);

        if (dataset_load_seasons(context->dir, context->league, start, end, &part, &part_count, &report, chunk_error, sizeof chunk_error) != 0)
        {
            snprintf(error, error_size, "%s", chunk_error);
            free(all);
            return -1;
        }

        context->dropped_invalid += report.invalid;
        context->dropped_duplicate += report.duplicates;
        grown = realloc(all, (total + part_count + 1) * sizeof *all);

        if (grown == NULL)
        {
            free(part);
            free(all);
            snprintf(error, error_size, "Out of memory.");
            return -1;
        }

        all = grown;

        if (part_count > 0)
            memcpy(all + total, part, part_count * sizeof *all);

        total += part_count;
        free(part);
    }

    if (total == 0)
    {
        free(all);
        snprintf(error, error_size, "The season files in '%s' contain no valid match.", context->dir);
        return -1;
    }

    sort_matches_by_date(all, total, false);
    context->matches = all;
    context->count = total;
    summarize_seasons(context);
    return 0;
}

/* ---------------------------------------------------------------- argument checks */

static bool is_date(const char *text)
{
    if (text == NULL || strlen(text) != 10)
        return false;

    for (int i = 0; i < 10; i++)
        if (i == 4 || i == 7 ? text[i] != '-' : !isdigit((unsigned char)text[i]))
            return false;

    int month = (text[5] - '0') * 10 + (text[6] - '0');
    int day = (text[8] - '0') * 10 + (text[9] - '0');
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

static bool clean_text(const char *text, size_t limit)
{
    size_t length;

    if (text == NULL)
        return false;

    length = strlen(text);

    if (length == 0 || length >= limit)
        return false;

    for (size_t i = 0; i < length; i++)
        if ((unsigned char)text[i] < 0x20 || text[i] == 0x7f)
            return false;

    return true;
}

static const ApiSeason *find_season(const ApiContext *context, const char *text, ApiError *error)
{
    char *end = NULL;
    long value;

    if (text == NULL || text[0] == '\0' || strlen(text) > 4)
    {
        fail(error, "bad_request", "The season must be a four-digit start year.");
        return NULL;
    }

    value = strtol(text, &end, 10);

    if (*end != '\0')
    {
        fail(error, "bad_request", "The season must be a four-digit start year.");
        return NULL;
    }

    for (size_t i = 0; i < context->season_count; i++)
        if (context->seasons[i].season == value)
            return &context->seasons[i];

    fail(error, "unknown_season", "Season %ld is not in the loaded data.", value);
    return NULL;
}

/* A sorted copy of the matches of one season (caller frees). */
static Match *season_subset(const ApiContext *context, int season, size_t *count)
{
    Match *subset = malloc((context->count + 1) * sizeof *subset);
    size_t n = 0;

    *count = 0;

    if (subset == NULL)
        return NULL;

    for (size_t i = 0; i < context->count; i++)
        if (context->matches[i].season == season)
            subset[n++] = context->matches[i];

    sort_matches_by_date(subset, n, false);
    *count = n;
    return subset;
}

/* ---------------------------------------------------------------- shared writers */

static const char *outcome_name(const Match *m)
{
    return m->home_score > m->away_score ? "home" : m->home_score < m->away_score ? "away" : "draw";
}

static void season_label(int season, char *out, size_t size)
{
    snprintf(out, size, "%d/%02d", season, (season + 1) % 100);
}

static void write_record(JsonBuf *json, const char *key, const Record *r)
{
    json_key(json, key);
    json_begin_object(json);
    json_kint(json, "played", r->played);
    json_kint(json, "won", r->won);
    json_kint(json, "drawn", r->drawn);
    json_kint(json, "lost", r->lost);
    json_kint(json, "goals_for", r->goals_for);
    json_kint(json, "goals_against", r->goals_against);
    json_kint(json, "goal_difference", r->goals_for - r->goals_against);
    json_kint(json, "points", r->points);
    json_end_object(json);
}

static void write_match_core(JsonBuf *json, const Match *m)
{
    bool finished = match_is_finished(m);

    json_kstring(json, "game_id", m->game_id);
    json_kint(json, "season", m->season);
    json_kstring(json, "date", m->date);
    json_kstring(json, "start_time", m->start_time);
    json_kstring(json, "home_team", m->home_team);
    json_kstring(json, "away_team", m->away_team);
    json_kstring(json, "status", m->status);
    json_kbool(json, "finished", finished);
    json_kbool(json, "upcoming", match_is_upcoming(m));

    if (finished)
    {
        json_kint(json, "home_score", m->home_score);
        json_kint(json, "away_score", m->away_score);
        json_kstring(json, "outcome", outcome_name(m));
    }
    else
    {
        json_knull(json, "home_score");
        json_knull(json, "away_score");
        json_knull(json, "outcome");
    }
}

/* ---------------------------------------------------------------- predictions (only for matches not yet played) */

static const ApiCacheEntry *get_prediction(ApiContext *context, const Match *m)
{
    ApiCacheEntry *entry;

    for (size_t i = 0; i < context->cache_count; i++)
    {
        const ApiCacheEntry *e = &context->cache[i];

        if (strcmp(e->home, m->home_team) == 0 && strcmp(e->away, m->away_team) == 0 && strcmp(e->date, m->date) == 0)
            return e;
    }

    if (context->cache == NULL)
    {
        context->cache = calloc(API_CACHE_SIZE, sizeof *context->cache);

        if (context->cache == NULL)
            return NULL;
    }

    if (context->cache_count < API_CACHE_SIZE)
        entry = &context->cache[context->cache_count++];
    else
    {
        entry = &context->cache[context->cache_next];
        context->cache_next = (context->cache_next + 1) % API_CACHE_SIZE;
    }

    memset(entry, 0, sizeof *entry);
    snprintf(entry->home, sizeof entry->home, "%s", m->home_team);
    snprintf(entry->away, sizeof entry->away, "%s", m->away_team);
    snprintf(entry->date, sizeof entry->date, "%s", m->date);

    if (context->model_code != PRED_OK)
    {
        entry->code = context->model_code;
        snprintf(entry->error, sizeof entry->error, "%s", context->model_error);
    }
    else
        entry->code = predictor_predict(&context->predictor, context->matches, context->count, m->home_team, m->away_team, m->date,
                                        &entry->prediction, entry->error, sizeof entry->error);

    return entry;
}

static void write_prediction(ApiContext *context, JsonBuf *json, const Match *m)
{
    const ApiCacheEntry *entry = get_prediction(context, m);

    json_begin_object(json);

    if (entry == NULL)
    {
        json_kstring(json, "status", "unavailable");
        json_kstring(json, "code", "memory");
        json_kstring(json, "message", "Out of memory.");
    }
    else if (entry->code != PRED_OK)
    {
        json_kstring(json, "status", "unavailable");
        json_kstring(json, "code", predictor_code_name(entry->code));
        json_kstring(json, "message", entry->error);
    }
    else
    {
        const Prediction *p = &entry->prediction;

        json_kstring(json, "status", "ok");
        json_knumber(json, "home", p->p[0]);
        json_knumber(json, "draw", p->p[1]);
        json_knumber(json, "away", p->p[2]);
        json_kstring(json, "most_likely", prediction_class_name(p->predicted_class));
        json_kint(json, "home_previous_matches", p->home_previous);
        json_kint(json, "away_previous_matches", p->away_previous);
        json_key(json, "imputed_inputs");
        json_begin_array(json);

        for (int i = 0; i < p->imputed_count; i++)
            json_string(json, ml2_input_name(p->imputed[i]));

        json_end_array(json);
    }

    json_end_object(json);
}

/* ---------------------------------------------------------------- form and head-to-head */

/* Up to `max` finished matches of `team` dated strictly before `before`, oldest first. `list` is sorted oldest first. */
static size_t recent_matches(const Match *list, size_t n, const char *team, const char *before, const Match **out, size_t max)
{
    size_t found = 0;

    for (size_t i = n; i > 0 && found < max; i--)
    {
        const Match *m = &list[i - 1];

        if (!match_is_finished(m) || strcmp(m->date, before) >= 0)
            continue;

        if (strcmp(m->home_team, team) == 0 || strcmp(m->away_team, team) == 0)
            out[found++] = m;
    }

    for (size_t a = 0, b = found; a + 1 < b; a++, b--)
    {
        const Match *t = out[a];
        out[a] = out[b - 1];
        out[b - 1] = t;
    }

    return found;
}

static void write_form(JsonBuf *json, const char *key, const Match *list, size_t n, const char *team, const char *before)
{
    const Match *recent[FORM_ENTRIES];
    size_t found = recent_matches(list, n, team, before, recent, FORM_ENTRIES);
    int points = 0;

    json_key(json, key);
    json_begin_object(json);
    json_key(json, "matches");
    json_begin_array(json);

    for (size_t i = 0; i < found; i++)
    {
        const Match *m = recent[i];
        bool home = strcmp(m->home_team, team) == 0;
        int gf = home ? m->home_score : m->away_score;
        int ga = home ? m->away_score : m->home_score;

        points += gf > ga ? 3 : gf == ga ? 1 : 0;
        json_begin_object(json);
        json_kstring(json, "game_id", m->game_id);
        json_kstring(json, "date", m->date);
        json_kstring(json, "opponent", home ? m->away_team : m->home_team);
        json_kstring(json, "venue", home ? "H" : "A");
        json_kint(json, "goals_for", gf);
        json_kint(json, "goals_against", ga);
        json_kstring(json, "result", gf > ga ? "W" : gf == ga ? "D" : "L");
        json_end_object(json);
    }

    json_end_array(json);
    json_kint(json, "count", (long long)found);
    json_kint(json, "points", points);
    json_end_object(json);
}

static void write_h2h(JsonBuf *json, const Match *list, size_t n, const char *team_a, const char *team_b, const char *before)
{
    int a_wins = 0, draws = 0, b_wins = 0, a_goals = 0, b_goals = 0, total = 0, listed = 0;

    json_key(json, "head_to_head");
    json_begin_object(json);

    /* totals over every earlier meeting, either venue */
    for (size_t i = 0; i < n; i++)
    {
        const Match *m = &list[i];
        bool a_home;
        int ga, gb;

        if (!match_is_finished(m) || strcmp(m->date, before) >= 0)
            continue;

        a_home = strcmp(m->home_team, team_a) == 0 && strcmp(m->away_team, team_b) == 0;

        if (!a_home && !(strcmp(m->home_team, team_b) == 0 && strcmp(m->away_team, team_a) == 0))
            continue;

        ga = a_home ? m->home_score : m->away_score;
        gb = a_home ? m->away_score : m->home_score;
        total++;
        a_goals += ga;
        b_goals += gb;

        if (ga > gb)
            a_wins++;
        else if (ga < gb)
            b_wins++;
        else
            draws++;
    }

    json_kstring(json, "team_a", team_a);
    json_kstring(json, "team_b", team_b);
    json_kint(json, "meetings", total);
    json_kint(json, "team_a_wins", a_wins);
    json_kint(json, "draws", draws);
    json_kint(json, "team_b_wins", b_wins);
    json_kint(json, "team_a_goals", a_goals);
    json_kint(json, "team_b_goals", b_goals);
    json_key(json, "recent");
    json_begin_array(json);

    for (size_t i = n; i > 0 && listed < H2H_LISTED; i--)
    {
        const Match *m = &list[i - 1];

        if (!match_is_finished(m) || strcmp(m->date, before) >= 0)
            continue;

        if (!((strcmp(m->home_team, team_a) == 0 && strcmp(m->away_team, team_b) == 0) ||
              (strcmp(m->home_team, team_b) == 0 && strcmp(m->away_team, team_a) == 0)))
            continue;

        json_begin_object(json);
        json_kstring(json, "game_id", m->game_id);
        json_kint(json, "season", m->season);
        json_kstring(json, "date", m->date);
        json_kstring(json, "home_team", m->home_team);
        json_kstring(json, "away_team", m->away_team);
        json_kint(json, "home_score", m->home_score);
        json_kint(json, "away_score", m->away_score);
        json_end_object(json);
        listed++;
    }

    json_end_array(json);
    json_end_object(json);
}

/* ---------------------------------------------------------------- requests */

static const char *const NOTES[] = {
    "Probabilities come from the frozen model C0 and exist only for matches that have not been played.",
    "Played matches show their result only: a model probability for a played match would compare the model with outcomes it was trained on or with protected test seasons.",
    "The model uses no betting odds. Its predictive performance on unseen matches has not been measured here, and the final test set has not been evaluated.",
    "Standings use points, goal difference, goals scored and wins; the official head-to-head tie-breakers are not implemented."
};

static int do_meta(ApiContext *context, JsonBuf *json, ApiError *error)
{
    (void)error;
    json_begin_object(json);
    json_kstring(json, "league", context->league);
    json_kint(json, "current_season", context->current_season);
    json_kint(json, "matches_loaded", (long long)context->count);
    json_kint(json, "dropped_invalid", (long long)context->dropped_invalid);
    json_kint(json, "dropped_duplicate", (long long)context->dropped_duplicate);
    json_key(json, "seasons");
    json_begin_array(json);

    for (size_t i = 0; i < context->season_count; i++)
    {
        const ApiSeason *s = &context->seasons[i];
        char label[16];

        season_label(s->season, label, sizeof label);
        json_begin_object(json);
        json_kint(json, "season", s->season);
        json_kstring(json, "label", label);
        json_kint(json, "matches", (long long)s->matches);
        json_kint(json, "finished", (long long)s->finished);
        json_kint(json, "upcoming", (long long)s->upcoming);
        json_kint(json, "teams", (long long)s->teams);
        json_kbool(json, "complete", s->complete);
        json_kstring(json, "first_date", s->first_date);
        json_kstring(json, "last_date", s->last_date);
        json_end_object(json);
    }

    json_end_array(json);
    json_key(json, "model");
    json_begin_object(json);
    json_kbool(json, "ready", context->model_code == PRED_OK);
    json_kstring(json, "status", predictor_code_name(context->model_code));

    if (context->model_code == PRED_OK)
    {
        char fingerprint[20];

        snprintf(fingerprint, sizeof fingerprint, "%016llx", context->predictor.fingerprint);
        json_kstring(json, "candidate", "C0");
        json_kint(json, "inputs", PRED_INPUTS);
        json_kint(json, "trained_through_season", context->predictor.model.last_season);
        json_knumber(json, "lambda", context->predictor.model.lambda);
        json_kstring(json, "fingerprint", fingerprint);
        json_kbool(json, "uses_odds", false);
    }
    else
        json_kstring(json, "message", context->model_error);

    json_end_object(json);
    json_key(json, "notes");
    json_begin_array(json);

    for (size_t i = 0; i < sizeof NOTES / sizeof NOTES[0]; i++)
        json_string(json, NOTES[i]);

    json_end_array(json);
    json_end_object(json);
    return 0;
}

static int do_dates(ApiContext *context, char **args, int argc, JsonBuf *json, ApiError *error)
{
    const ApiSeason *season;
    Match *subset;
    size_t n;
    char next_date[DATE_SIZE] = "";

    if (argc != 2)
        return fail(error, "bad_request", "dates needs one argument: the season.");

    season = find_season(context, args[1], error);

    if (season == NULL)
        return -1;

    subset = season_subset(context, season->season, &n);

    if (subset == NULL)
        return fail(error, "internal", "Out of memory.");

    for (size_t i = 0; i < n; i++)
        if (match_is_upcoming(&subset[i]))
        {
            snprintf(next_date, sizeof next_date, "%s", subset[i].date);
            break;
        }

    json_begin_object(json);
    json_kint(json, "season", season->season);
    json_kstring(json, "first_date", season->first_date);
    json_kstring(json, "last_date", season->last_date);

    if (next_date[0] != '\0')
        json_kstring(json, "next_date", next_date);
    else
        json_knull(json, "next_date");

    json_key(json, "dates");
    json_begin_array(json);

    for (size_t i = 0; i < n;)
    {
        size_t j = i;
        long long finished = 0, upcoming = 0;

        while (j < n && strcmp(subset[j].date, subset[i].date) == 0)
        {
            if (match_is_finished(&subset[j]))
                finished++;
            else if (match_is_upcoming(&subset[j]))
                upcoming++;

            j++;
        }

        json_begin_object(json);
        json_kstring(json, "date", subset[i].date);
        json_kint(json, "matches", (long long)(j - i));
        json_kint(json, "finished", finished);
        json_kint(json, "upcoming", upcoming);
        json_end_object(json);
        i = j;
    }

    json_end_array(json);
    json_end_object(json);
    free(subset);
    return 0;
}

static int do_fixtures(ApiContext *context, char **args, int argc, JsonBuf *json, ApiError *error)
{
    const ApiSeason *season;
    Match *subset;
    size_t n;

    if (argc != 3)
        return fail(error, "bad_request", "fixtures needs two arguments: the season and the date.");

    season = find_season(context, args[1], error);

    if (season == NULL)
        return -1;

    if (!is_date(args[2]))
        return fail(error, "bad_request", "The date must be YYYY-MM-DD.");

    subset = season_subset(context, season->season, &n);

    if (subset == NULL)
        return fail(error, "internal", "Out of memory.");

    json_begin_object(json);
    json_kint(json, "season", season->season);
    json_kstring(json, "date", args[2]);
    json_kbool(json, "model_ready", context->model_code == PRED_OK);
    json_key(json, "matches");
    json_begin_array(json);

    for (size_t i = 0; i < n; i++)
    {
        if (strcmp(subset[i].date, args[2]) != 0)
            continue;

        json_begin_object(json);
        write_match_core(json, &subset[i]);
        json_key(json, "prediction");

        if (match_is_upcoming(&subset[i]))
            write_prediction(context, json, &subset[i]);
        else
            json_null(json);

        json_end_object(json);
    }

    json_end_array(json);
    json_end_object(json);
    free(subset);
    return 0;
}

static int standings_row_order(const TeamStanding *rows, size_t count, const char *team)
{
    for (size_t i = 0; i < count; i++)
        if (strcmp(rows[i].team_name, team) == 0)
            return (int)i + 1;

    return 0;
}

static int do_standings(ApiContext *context, char **args, int argc, JsonBuf *json, ApiError *error)
{
    const ApiSeason *season;
    Match *subset;
    size_t n, teams = 0;
    TeamStanding *rows = NULL;

    if (argc != 2)
        return fail(error, "bad_request", "standings needs one argument: the season.");

    season = find_season(context, args[1], error);

    if (season == NULL)
        return -1;

    subset = season_subset(context, season->season, &n);

    if (subset == NULL)
        return fail(error, "internal", "Out of memory.");

    if (calculate_standings(subset, n, &rows, &teams) != 0)
    {
        free(subset);
        return fail(error, "internal", "The standings could not be calculated for season %d.", season->season);
    }

    json_begin_object(json);
    json_kint(json, "season", season->season);
    json_kbool(json, "complete", season->complete);
    json_kint(json, "matches_played", (long long)season->finished);
    json_kint(json, "matches_total", (long long)season->matches);
    json_key(json, "rows");
    json_begin_array(json);

    for (size_t i = 0; i < teams; i++)
    {
        TeamSummary summary;
        const TeamStanding *r = &rows[i];

        json_begin_object(json);
        json_kint(json, "position", (long long)i + 1);
        json_kstring(json, "team", r->team_name);
        json_kint(json, "played", r->played);
        json_kint(json, "won", r->won);
        json_kint(json, "drawn", r->drawn);
        json_kint(json, "lost", r->lost);
        json_kint(json, "goals_for", r->goals_for);
        json_kint(json, "goals_against", r->goals_against);
        json_kint(json, "goal_difference", r->goal_difference);
        json_kint(json, "points", r->points);

        if (summarize_team(subset, n, r->team_name, &summary) == 0)
            json_kstring(json, "form", summary.form);
        else
            json_kstring(json, "form", "");

        json_end_object(json);
    }

    json_end_array(json);
    json_end_object(json);
    free(rows);
    free(subset);
    return 0;
}

static void write_team_match(ApiContext *context, JsonBuf *json, const Match *m, const char *team, bool with_prediction)
{
    bool home = strcmp(m->home_team, team) == 0;

    json_begin_object(json);
    write_match_core(json, m);
    json_kstring(json, "venue", home ? "H" : "A");
    json_kstring(json, "opponent", home ? m->away_team : m->home_team);

    if (match_is_finished(m))
    {
        int gf = home ? m->home_score : m->away_score;
        int ga = home ? m->away_score : m->home_score;

        json_kstring(json, "result", gf > ga ? "W" : gf == ga ? "D" : "L");
    }
    else
        json_knull(json, "result");

    json_key(json, "prediction");

    if (match_is_upcoming(m) && with_prediction)
        write_prediction(context, json, m);
    else
        json_null(json);

    json_end_object(json);
}

static int do_team(ApiContext *context, char **args, int argc, JsonBuf *json, ApiError *error)
{
    const ApiSeason *season;
    Match *subset;
    size_t n, teams_n = 0, standing_count = 0;
    TeamList teams;
    TeamSummary summary;
    TeamStanding *standing = NULL;
    char team[TEAM_NAME_SIZE] = "";
    size_t predicted = 0;

    if (argc != 3)
        return fail(error, "bad_request", "team needs two arguments: the season and the team name.");

    season = find_season(context, args[1], error);

    if (season == NULL)
        return -1;

    if (!clean_text(args[2], TEAM_NAME_SIZE))
        return fail(error, "bad_request", "The team name is empty, too long or contains control characters.");

    subset = season_subset(context, season->season, &n);

    if (subset == NULL)
        return fail(error, "internal", "Out of memory.");

    teams_n = list_teams(subset, n, &teams);

    for (size_t i = 0; i < teams_n; i++)
        if (strcmp(teams.names[i], args[2]) == 0)
            snprintf(team, sizeof team, "%s", teams.names[i]);

    if (team[0] == '\0')
    {
        free(subset);
        return fail(error, "unknown_team", "'%s' did not play in season %d.", args[2], season->season);
    }

    if (summarize_team(subset, n, team, &summary) != 0 || calculate_standings(subset, n, &standing, &standing_count) != 0)
    {
        free(subset);
        free(standing);
        return fail(error, "internal", "The team summary could not be calculated.");
    }

    json_begin_object(json);
    json_kint(json, "season", season->season);
    json_kstring(json, "team", team);
    json_kint(json, "position", standings_row_order(standing, standing_count, team));
    json_kint(json, "teams_in_season", (long long)standing_count);
    write_record(json, "overall", &summary.overall);
    write_record(json, "home", &summary.home);
    write_record(json, "away", &summary.away);

    if (summary.streak_result != '\0')
    {
        char letter[2] = { summary.streak_result, '\0' };

        json_key(json, "streak");
        json_begin_object(json);
        json_kstring(json, "result", letter);
        json_kint(json, "length", summary.streak_length);
        json_end_object(json);
    }
    else
        json_knull(json, "streak");

    write_form(json, "form", subset, n, team, FAR_FUTURE);

    json_key(json, "results");
    json_begin_array(json);

    for (size_t i = n; i > 0; i--)
    {
        const Match *m = &subset[i - 1];

        if (match_is_finished(m) && (strcmp(m->home_team, team) == 0 || strcmp(m->away_team, team) == 0))
            write_team_match(context, json, m, team, false);
    }

    json_end_array(json);
    json_key(json, "upcoming");
    json_begin_array(json);

    for (size_t i = 0; i < n; i++)
    {
        const Match *m = &subset[i];

        if (match_is_upcoming(m) && (strcmp(m->home_team, team) == 0 || strcmp(m->away_team, team) == 0))
        {
            bool with = predicted < TEAM_PAGE_PREDICTIONS;

            write_team_match(context, json, m, team, with);
            predicted++;
        }
    }

    json_end_array(json);
    json_kint(json, "predictions_included", predicted < TEAM_PAGE_PREDICTIONS ? (long long)predicted : TEAM_PAGE_PREDICTIONS);
    json_end_object(json);
    free(standing);
    free(subset);
    return 0;
}

static int do_match(ApiContext *context, char **args, int argc, JsonBuf *json, ApiError *error)
{
    const Match *found = NULL;
    if (argc != 2)
        return fail(error, "bad_request", "match needs one argument: the match id.");

    if (!clean_text(args[1], GAME_ID_SIZE))
        return fail(error, "bad_request", "The match id is empty, too long or contains control characters.");

    for (size_t i = 0; i < context->count; i++)
        if (strcmp(context->matches[i].game_id, args[1]) == 0)
        {
            found = &context->matches[i];
            break;
        }

    if (found == NULL)
        return fail(error, "unknown_match", "No match has the id '%s'.", args[1]);

    json_begin_object(json);
    json_key(json, "match");
    json_begin_object(json);
    write_match_core(json, found);
    json_end_object(json);
    json_kbool(json, "model_ready", context->model_code == PRED_OK);
    json_key(json, "prediction");

    if (match_is_upcoming(found))
    {
        write_prediction(context, json, found);
        json_knull(json, "prediction_note");
    }
    else
    {
        json_null(json);
        json_kstring(json, "prediction_note", match_is_finished(found)
                     ? "Played matches show their result only; the model's probabilities are produced for matches that have not been played."
                     : "No prediction is made for a match with this status.");
    }

    write_form(json, "home_form", context->matches, context->count, found->home_team, found->date);
    write_form(json, "away_form", context->matches, context->count, found->away_team, found->date);
    write_h2h(json, context->matches, context->count, found->home_team, found->away_team, found->date);
    json_key(json, "details");
    match_detail_write(json, context->history_dir, found);
    json_end_object(json);
    return 0;
}

static int do_reload(ApiContext *context, JsonBuf *json, ApiError *error)
{
    char dir[sizeof context->dir], league[sizeof context->league], prefix[sizeof context->model_prefix], history[sizeof context->history_dir], message[300];

    snprintf(dir, sizeof dir, "%s", context->dir);
    snprintf(league, sizeof league, "%s", context->league);
    snprintf(prefix, sizeof prefix, "%s", context->model_prefix);
    snprintf(history, sizeof history, "%s", context->history_dir);

    if (api_load_with_history(context, dir, league, prefix, history, message, sizeof message) != 0)
        return fail(error, "no_data", "%s", message);

    return do_meta(context, json, error);
}

/* ---------------------------------------------------------------- entry point */

static int split_tabs(char *line, char **args, int max)
{
    int argc = 0;
    char *p = line;

    args[argc++] = p;

    for (; *p != '\0'; p++)
        if (*p == '\t')
        {
            *p = '\0';

            if (argc >= max)
                return max + 1;

            args[argc++] = p + 1;
        }

    return argc;
}

static void write_error(JsonBuf *out, const ApiError *error)
{
    json_reset(out);
    json_begin_object(out);
    json_kbool(out, "ok", false);
    json_key(out, "error");
    json_begin_object(out);
    json_kstring(out, "code", error->code);
    json_kstring(out, "message", error->message);
    json_end_object(out);
    json_end_object(out);
}

int api_handle(ApiContext *context, const char *request, JsonBuf *out)
{
    char line[API_LINE_MAX], *args[API_MAX_ARGS];
    ApiError error = { "internal", "" };
    JsonBuf result;
    int argc, status = -1;

    json_reset(out);

    if (request == NULL || strlen(request) >= sizeof line)
    {
        fail(&error, "bad_request", "The request is missing or too long.");
        write_error(out, &error);
        return 1;
    }

    snprintf(line, sizeof line, "%s", request);

    for (size_t i = strlen(line); i > 0 && (line[i - 1] == '\n' || line[i - 1] == '\r'); i--)
        line[i - 1] = '\0';

    for (const char *p = line; *p != '\0'; p++)
        if (((unsigned char)*p < 0x20 && *p != '\t') || *p == 0x7f)
        {
            fail(&error, "bad_request", "The request contains control characters.");
            write_error(out, &error);
            return 1;
        }

    argc = split_tabs(line, args, API_MAX_ARGS);

    if (argc > API_MAX_ARGS)
    {
        fail(&error, "bad_request", "Too many arguments.");
        write_error(out, &error);
        return 1;
    }

    json_init(&result);

    if (strcmp(args[0], "reload") == 0 && argc == 1)
        status = do_reload(context, &result, &error);
    else if (strcmp(args[0], "meta") == 0 && argc == 1)
        status = do_meta(context, &result, &error);
    else if (context->count == 0)
        status = fail(&error, "no_data", "No match data is loaded. Put season files matches_%s_<year>.csv into '%s' and reload.", context->league, context->dir);
    else if (strcmp(args[0], "dates") == 0)
        status = do_dates(context, args, argc, &result, &error);
    else if (strcmp(args[0], "fixtures") == 0)
        status = do_fixtures(context, args, argc, &result, &error);
    else if (strcmp(args[0], "standings") == 0)
        status = do_standings(context, args, argc, &result, &error);
    else if (strcmp(args[0], "team") == 0)
        status = do_team(context, args, argc, &result, &error);
    else if (strcmp(args[0], "match") == 0)
        status = do_match(context, args, argc, &result, &error);
    else
        status = fail(&error, "bad_request", "Unknown command '%s'.", args[0]);

    if (status != 0 || json_failed(&result))
    {
        if (status == 0)
            fail(&error, "internal", "The answer could not be built.");

        write_error(out, &error);
        json_free(&result);
        return 1;
    }

    json_begin_object(out);
    json_kbool(out, "ok", true);
    json_key(out, "result");
    json_raw_value(out, json_text(&result));
    json_end_object(out);
    json_free(&result);

    if (json_failed(out))
    {
        fail(&error, "internal", "The answer could not be built.");
        write_error(out, &error);
        return 1;
    }

    return 0;
}
