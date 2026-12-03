/*
 * Tests for Stage 7: json_out.c and api_service.c (the machine interface used by the web interface).
 *
 * SYNTHETIC data only: the test writes a made-up league (seasons 2009-2021) and a model fitted on it into a
 * temporary folder (api_fixture.h). No real data file, no real frozen model and no real match of 2021 or later
 * is opened. The tests check that
 *   - every answer is strictly valid JSON, with no NaN / inf and no line break;
 *   - probabilities are finite, within [0,1], sum to 1 and equal what predictor_predict returns;
 *   - a played match NEVER carries a prediction;
 *   - impossible predictions are explicit "unavailable" objects, not made-up numbers;
 *   - requests never change the loaded matches, the season files or the model artifacts;
 *   - bad requests get a structured error.
 */

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api_fixture.h"
#include "api_service.h"
#include "json_out.h"
#include "match_query.h"
#include "predictor.h"
#include "standings.h"
#include "test_util.h"

#define DIR "test_tmp_api"

/* ---------------------------------------------------------------- a strict JSON checker */

typedef struct { const char *p; int depth; } Cursor;

static void skip_ws(Cursor *c) { while (*c->p == ' ' || *c->p == '\t') c->p++; }

static bool parse_value(Cursor *c);

static bool parse_string(Cursor *c)
{
    if (*c->p != '"')
        return false;

    c->p++;

    while (*c->p != '"')
    {
        unsigned char ch = (unsigned char)*c->p;

        if (ch == '\0' || ch < 0x20)
            return false;

        if (ch == '\\')
        {
            c->p++;

            if (*c->p == 'u')
            {
                for (int i = 1; i <= 4; i++)
                    if (!isxdigit((unsigned char)c->p[i]))
                        return false;

                c->p += 4;
            }
            else if (strchr("\"\\/bfnrt", *c->p) == NULL || *c->p == '\0')
                return false;
        }

        c->p++;
    }

    c->p++;
    return true;
}

static bool parse_number(Cursor *c)
{
    const char *s = c->p;
    char *end;

    if (*s == '-')
        s++;

    if (!isdigit((unsigned char)*s))
        return false;

    if (*s == '0' && isdigit((unsigned char)s[1]))
        return false;

    strtod(c->p, &end);

    if (end == c->p)
        return false;

    c->p = end;
    return true;
}

static bool parse_value(Cursor *c)
{
    skip_ws(c);

    if (++c->depth > 64)
        return false;

    bool ok = false;

    if (*c->p == '{')
    {
        c->p++;
        skip_ws(c);
        ok = true;

        if (*c->p == '}')
            c->p++;
        else
            for (;;)
            {
                skip_ws(c);

                if (!parse_string(c)) { ok = false; break; }

                skip_ws(c);

                if (*c->p++ != ':' || !parse_value(c)) { ok = false; break; }

                skip_ws(c);

                if (*c->p == ',') { c->p++; continue; }
                if (*c->p == '}') { c->p++; break; }

                ok = false;
                break;
            }
    }
    else if (*c->p == '[')
    {
        c->p++;
        skip_ws(c);
        ok = true;

        if (*c->p == ']')
            c->p++;
        else
            for (;;)
            {
                if (!parse_value(c)) { ok = false; break; }

                skip_ws(c);

                if (*c->p == ',') { c->p++; continue; }
                if (*c->p == ']') { c->p++; break; }

                ok = false;
                break;
            }
    }
    else if (*c->p == '"')
        ok = parse_string(c);
    else if (strncmp(c->p, "true", 4) == 0) { c->p += 4; ok = true; }
    else if (strncmp(c->p, "false", 5) == 0) { c->p += 5; ok = true; }
    else if (strncmp(c->p, "null", 4) == 0) { c->p += 4; ok = true; }
    else
        ok = parse_number(c);

    c->depth--;
    return ok;
}

static bool json_valid(const char *text)
{
    Cursor c = { text, 0 };
    bool ok = parse_value(&c);

    skip_ws(&c);
    return ok && *c.p == '\0' && strchr(text, '\n') == NULL;
}

/* ---------------------------------------------------------------- helpers */

static ApiContext g_ctx;
static JsonBuf g_out;
static char g_error[600];

static char *ask(const char *request, int *status)
{
    int s = api_handle(&g_ctx, request, &g_out);
    char *copy = malloc(strlen(json_text(&g_out)) + 1);

    strcpy(copy, json_text(&g_out));

    if (status != NULL)
        *status = s;

    return copy;
}

static int count_of(const char *haystack, const char *needle)
{
    int n = 0;

    for (const char *p = haystack; (p = strstr(p, needle)) != NULL; p += strlen(needle))
        n++;

    return n;
}

static bool has(const char *text, const char *needle)
{
    return strstr(text, needle) != NULL;
}

/* Reads the number after the first occurrence of key (e.g. "\"home\":"). */
static double number_after(const char *text, const char *key)
{
    const char *p = strstr(text, key);

    return p == NULL ? NAN : strtod(p + strlen(key), NULL);
}

static bool no_bad_tokens(const char *text)
{
    return !has(text, "nan") && !has(text, "NaN") && !has(text, "inf") && !has(text, "Infinity");
}

static unsigned long long file_hash(const char *path)
{
    FILE *f = fopen(path, "rb");
    unsigned long long h = 1469598103934665603ULL;
    int c;

    if (f == NULL)
        return 0;

    while ((c = fgetc(f)) != EOF)
    {
        h ^= (unsigned char)c;
        h *= 1099511628211ULL;
    }

    fclose(f);
    return h;
}

static unsigned long long matches_hash(const ApiContext *ctx)
{
    unsigned long long h = 1469598103934665603ULL;
    const unsigned char *p = (const unsigned char *)ctx->matches;

    for (size_t i = 0; i < ctx->count * sizeof *ctx->matches; i++)
    {
        h ^= p[i];
        h *= 1099511628211ULL;
    }

    return h;
}

static char *read_all(const char *path)
{
    FILE *f = fopen(path, "rb");
    long size;
    char *text;

    if (f == NULL)
        return NULL;

    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = malloc((size_t)size + 1);

    if (text != NULL)
        text[fread(text, 1, (size_t)size, f)] = '\0';

    fclose(f);
    return text;
}

static void write_all(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");

    if (f != NULL)
    {
        fputs(text, f);
        fclose(f);
    }
}

/* ---------------------------------------------------------------- tests */

static void test_writer(void)
{
    JsonBuf j;
    char text[200];

    json_init(&j);
    json_begin_object(&j);
    json_kstring(&j, "a\"b", "line\nbreak \\ tab\t \x01 end");
    json_kint(&j, "n", -42);
    json_knumber(&j, "nan", NAN);
    json_knumber(&j, "inf", INFINITY);
    json_knumber(&j, "x", 0.5);
    json_kbool(&j, "t", true);
    json_knull(&j, "z");
    json_key(&j, "list");
    json_begin_array(&j);
    json_int(&j, 1);
    json_begin_object(&j);
    json_end_object(&j);
    json_begin_array(&j);
    json_end_array(&j);
    json_string(&j, NULL);
    json_end_array(&j);
    json_end_object(&j);
    CHECK(!json_failed(&j), "a well-formed document is not failed");
    CHECK(json_valid(json_text(&j)), "writer output is valid JSON: %s", json_text(&j));
    CHECK(has(json_text(&j), "\"nan\":null") && has(json_text(&j), "\"inf\":null"), "NaN and infinity become null");
    CHECK(has(json_text(&j), "\\n") && has(json_text(&j), "\\u0001") && has(json_text(&j), "\\\"") && !has(json_text(&j), "\n"), "escaping");
    CHECK(has(json_text(&j), "\"list\":[1,{},[],null]"), "commas and nesting: %s", json_text(&j));
    json_free(&j);

    /* misuse is detected, never silently accepted */
    json_init(&j);
    json_end_object(&j);
    CHECK(json_failed(&j), "closing nothing fails");
    json_free(&j);
    json_init(&j);
    json_begin_object(&j);
    json_key(&j, "k");
    json_end_object(&j);
    CHECK(json_failed(&j), "a key without a value fails");
    json_free(&j);
    json_init(&j);
    json_begin_object(&j);
    CHECK(json_failed(&j), "an unclosed object counts as failed");
    json_free(&j);
    json_init(&j);

    for (int i = 0; i < JSON_MAX_DEPTH + 3; i++)
        json_begin_array(&j);

    CHECK(json_failed(&j), "too deep nesting fails");
    json_free(&j);

    json_init(&j);
    json_begin_array(&j);

    for (int i = 0; i < 20000; i++)
        json_string(&j, "a longer string to force the buffer to grow several times");

    json_end_array(&j);
    CHECK(!json_failed(&j) && json_valid(json_text(&j)) && strlen(json_text(&j)) > 1000000, "the buffer grows");
    json_free(&j);

    /* the checker itself rejects what it should (so the other tests mean something) */
    snprintf(text, sizeof text, "{\"a\":NaN}");
    CHECK(!json_valid(text), "checker rejects NaN");
    snprintf(text, sizeof text, "{\"a\":1,}");
    CHECK(!json_valid(text), "checker rejects a trailing comma");
    snprintf(text, sizeof text, "{\"a\":01}");
    CHECK(!json_valid(text), "checker rejects a leading zero");
    snprintf(text, sizeof text, "[1] x");
    CHECK(!json_valid(text), "checker rejects trailing text");
}

static void test_load_and_meta(void)
{
    int status;
    char *meta;

    CHECK(api_load(&g_ctx, DIR, "epl", DIR "/stage5", g_error, sizeof g_error) == 0, "load: %s", g_error);
    CHECK(g_ctx.season_count == (size_t)(FIX_LAST - FIX_FIRST + 1), "season count %zu", g_ctx.season_count);
    CHECK(g_ctx.current_season == FIX_LAST, "the current season is the latest with matches to play: %d", g_ctx.current_season);
    CHECK(g_ctx.count == fix_count, "all matches loaded: %zu of %zu", g_ctx.count, fix_count);

    for (size_t i = 1; i < g_ctx.count; i++)
        if (strcmp(g_ctx.matches[i - 1].date, g_ctx.matches[i].date) > 0)
        {
            CHECK(false, "matches are sorted oldest first");
            break;
        }

    meta = ask("meta", &status);
    CHECK(status == 0 && json_valid(meta) && no_bad_tokens(meta), "meta is a valid success answer: %s", meta);
    CHECK(has(meta, "\"ok\":true") && has(meta, "\"ready\":true") && has(meta, "\"candidate\":\"C0\"") && has(meta, "\"inputs\":43"), "model facts");
    CHECK(has(meta, "\"trained_through_season\":2020") && has(meta, "\"uses_odds\":false"), "model training facts");
    CHECK(has(meta, "\"current_season\":2021"), "current season in meta");
    CHECK(count_of(meta, "\"label\":") == FIX_LAST - FIX_FIRST + 1 && has(meta, "\"label\":\"2020/21\""), "season labels");
    CHECK(has(meta, "\"complete\":true") && has(meta, "\"complete\":false"), "complete and partial seasons");
    CHECK(has(meta, "has not been evaluated") || has(meta, "not been evaluated"), "the notes state that the test set is unevaluated");
    free(meta);
}

static const char *next_2021_date(void)
{
    static char date[16];

    fix_date(2021, 7 * FIX_FINISHED_ROUNDS_2021, date);
    return date;
}

static void test_dates(void)
{
    int status;
    char request[100], *answer, expected[80];

    answer = ask("dates\t2021", &status);
    snprintf(expected, sizeof expected, "\"next_date\":\"%s\"", next_2021_date());
    CHECK(status == 0 && json_valid(answer) && has(answer, expected), "next_date of the running season: %s", answer);
    CHECK(count_of(answer, "\"date\":") == 14 + 1, "14 rounds plus the extra fixture date: %d", count_of(answer, "\"date\":"));
    free(answer);

    answer = ask("dates\t2015", &status);
    CHECK(status == 0 && has(answer, "\"next_date\":null") && json_valid(answer), "a finished season has no next date");
    CHECK(count_of(answer, "\"upcoming\":0") == 14, "no upcoming match in 2015");
    free(answer);

    snprintf(request, sizeof request, "dates\t%d", 1999);
    answer = ask(request, &status);
    CHECK(status == 1 && has(answer, "\"code\":\"unknown_season\"") && json_valid(answer), "unknown season");
    free(answer);
}

static void test_fixtures_and_predictions(void)
{
    int status;
    char request[100], *answer;
    Predictor predictor;
    char error[400];
    const char *date = next_2021_date();

    snprintf(request, sizeof request, "fixtures\t2021\t%s", date);
    answer = ask(request, &status);
    CHECK(status == 0 && json_valid(answer) && no_bad_tokens(answer), "fixtures answer: %s", answer);
    CHECK(count_of(answer, "\"game_id\":") == 4, "four matches on the date");
    CHECK(count_of(answer, "\"status\":\"ok\"") == 4 && count_of(answer, "\"upcoming\":true") == 4, "four predictions");
    CHECK(has(answer, "\"model_ready\":true") && has(answer, "\"home_score\":null") && has(answer, "\"outcome\":null"), "unplayed matches have no score");

    /* every probability: finite, within [0,1], sums to 1, and equal to a direct predictor call */
    CHECK(predictor_open(&predictor, DIR "/stage5", error, sizeof error) == PRED_OK, "model opens: %s", error);

    {
        const char *p = answer;
        int seen = 0;

        while ((p = strstr(p, "\"prediction\":{")) != NULL)
        {
            double h = number_after(p, "\"home\":"), d = number_after(p, "\"draw\":"), a = number_after(p, "\"away\":");
            const char *id = strstr(p, "\"status\":\"ok\"");
            (void)id;
            CHECK(isfinite(h) && isfinite(d) && isfinite(a) && h >= 0 && d >= 0 && a >= 0 && h <= 1 && d <= 1 && a <= 1, "probabilities in [0,1]");
            CHECK(fabs(h + d + a - 1.0) < 1e-7, "probabilities sum to 1: %.12f", h + d + a);
            seen++;
            p += 10;
        }

        CHECK(seen == 4, "four prediction objects");
    }

    /* parity with predictor_predict for the first match of the date (the answer lists matches in date order) */
    for (size_t i = 0; i < g_ctx.count; i++)
    {
        const Match *m = &g_ctx.matches[i];

        if (strcmp(m->date, date) == 0 && match_is_upcoming(m))
        {
            Prediction pred;
            char key[400], expected[200];

            CHECK(predictor_predict(&predictor, g_ctx.matches, g_ctx.count, m->home_team, m->away_team, m->date, &pred, error, sizeof error) == PRED_OK, "direct prediction");
            snprintf(key, sizeof key, "\"home_team\":\"%s\",\"away_team\":\"%s\"", m->home_team, m->away_team);
            const char *at = strstr(answer, key);
            CHECK(at != NULL, "match present in the answer");

            if (at != NULL)
            {
                double h = number_after(at, "\"home\":"), d = number_after(at, "\"draw\":"), a = number_after(at, "\"away\":");

                CHECK(fabs(h - pred.p[0]) < 1e-8 && fabs(d - pred.p[1]) < 1e-8 && fabs(a - pred.p[2]) < 1e-8,
                      "the probabilities equal the predictor's for %s v %s", m->home_team, m->away_team);
                snprintf(expected, sizeof expected, "\"most_likely\":\"%s\"", prediction_class_name(pred.predicted_class));
                CHECK(has(at, expected), "most likely outcome equals the predictor's");
            }
        }
    }

    predictor_close(&predictor);
    free(answer);

    /* a finished date: results, never a prediction */
    {
        char first[16];

        fix_date(2021, 0, first);
        snprintf(request, sizeof request, "fixtures\t2021\t%s", first);
        answer = ask(request, &status);
        CHECK(status == 0 && json_valid(answer) && count_of(answer, "\"prediction\":null") == 4, "played matches have prediction null: %s", answer);
        CHECK(count_of(answer, "\"finished\":true") == 4 && !has(answer, "\"most_likely\""), "no model output for played matches");
        CHECK(has(answer, "\"outcome\":\"home\"") || has(answer, "\"outcome\":\"draw\"") || has(answer, "\"outcome\":\"away\""), "results carry an outcome");
        free(answer);
    }

    /* a promoted club with too little history: explicit unavailable, no number */
    answer = ask("fixtures\t2021\t2021-12-18", &status);
    CHECK(status == 0 && json_valid(answer) && has(answer, "\"status\":\"unavailable\"") && has(answer, "\"code\":\"insufficient_history\""), "too little history is explicit: %s", answer);
    CHECK(!has(answer, "\"home\":0") && !has(answer, "\"most_likely\""), "no invented probability");
    free(answer);

    /* a date without matches is an empty list, not an error */
    answer = ask("fixtures\t2021\t2021-01-01", &status);
    CHECK(status == 0 && has(answer, "\"matches\":[]"), "a date without matches");
    free(answer);

    /* a date in a historical season: the same code path */
    {
        char d[16];

        fix_date(2012, 14, d);
        snprintf(request, sizeof request, "fixtures\t2012\t%s", d);
        answer = ask(request, &status);
        CHECK(status == 0 && count_of(answer, "\"game_id\":") == 4 && count_of(answer, "\"prediction\":null") == 4, "historical season fixtures");
        free(answer);
    }
}

static void test_no_prediction_for_any_played_match(void)
{
    int status;

    for (size_t s = 0; s < g_ctx.season_count; s++)
    {
        char request[100], *dates;
        const char *p;

        snprintf(request, sizeof request, "dates\t%d", g_ctx.seasons[s].season);
        dates = ask(request, &status);
        p = dates;

        while ((p = strstr(p, "{\"date\":\"")) != NULL)
        {
            char date[16];
            char *answer;

            memcpy(date, p + 9, 10);
            date[10] = '\0';
            snprintf(request, sizeof request, "fixtures\t%d\t%s", g_ctx.seasons[s].season, date);
            answer = ask(request, &status);
            CHECK(status == 0 && json_valid(answer), "fixtures valid for %d %s", g_ctx.seasons[s].season, date);

            /* a date holds matches in one state only: with played matches there is no model output at all */
            if (has(answer, "\"finished\":true"))
                CHECK(!has(answer, "\"most_likely\"") && !has(answer, "\"status\":\"ok\"") && !has(answer, "\"status\":\"unavailable\""),
                      "played matches carry no prediction (%d %s)", g_ctx.seasons[s].season, date);

            if (g_ctx.seasons[s].season < FIX_LAST)
                CHECK(!has(answer, "\"most_likely\""), "no model output at all in a finished season (%d %s)", g_ctx.seasons[s].season, date);

            free(answer);
            p += 9;
        }

        free(dates);
    }
}

static void test_standings(void)
{
    int status;
    char *answer;
    Match *subset = malloc(g_ctx.count * sizeof *subset);
    size_t n = 0, teams = 0;
    TeamStanding *rows = NULL;

    for (size_t i = 0; i < g_ctx.count; i++)
        if (g_ctx.matches[i].season == 2015)
            subset[n++] = g_ctx.matches[i];

    CHECK(calculate_standings(subset, n, &rows, &teams) == 0 && teams == 8, "reference standings");
    answer = ask("standings\t2015", &status);
    CHECK(status == 0 && json_valid(answer) && no_bad_tokens(answer), "standings answer");
    CHECK(count_of(answer, "\"position\":") == 8 && count_of(answer, "\"played\":14") == 8, "eight rows of fourteen matches");

    for (size_t i = 0; i < teams; i++)
    {
        char expected[300];

        snprintf(expected, sizeof expected, "\"position\":%zu,\"team\":\"%s\",\"played\":%d,\"won\":%d,\"drawn\":%d,\"lost\":%d,\"goals_for\":%d,\"goals_against\":%d,\"goal_difference\":%d,\"points\":%d",
                 i + 1, rows[i].team_name, rows[i].played, rows[i].won, rows[i].drawn, rows[i].lost, rows[i].goals_for, rows[i].goals_against, rows[i].goal_difference, rows[i].points);
        CHECK(has(answer, expected), "row %zu equals standings.c: %s", i + 1, expected);
    }

    CHECK(has(answer, "\"complete\":true") && has(answer, "\"form\":\""), "complete flag and form");
    free(answer);
    free(rows);
    free(subset);

    /* the running season: partial, upcoming matches do not count */
    answer = ask("standings\t2021", &status);
    CHECK(status == 0 && has(answer, "\"complete\":false") && has(answer, "\"matches_played\":24") && has(answer, "\"matches_total\":57"), "partial season: %s", answer);
    CHECK(count_of(answer, "\"played\":6") >= 8, "six rounds played");
    free(answer);
}

static void test_team(void)
{
    int status;
    char *answer, expected[400];
    Match *subset = malloc(g_ctx.count * sizeof *subset);
    size_t n = 0;
    TeamSummary s;

    for (size_t i = 0; i < g_ctx.count; i++)
        if (g_ctx.matches[i].season == 2021)
            subset[n++] = g_ctx.matches[i];

    CHECK(summarize_team(subset, n, "Alpha FC", &s) == 0, "reference summary");
    answer = ask("team\t2021\tAlpha FC", &status);
    CHECK(status == 0 && json_valid(answer) && no_bad_tokens(answer), "team answer: %s", answer);
    snprintf(expected, sizeof expected, "\"overall\":{\"played\":%d,\"won\":%d,\"drawn\":%d,\"lost\":%d,\"goals_for\":%d,\"goals_against\":%d,\"goal_difference\":%d,\"points\":%d}",
             s.overall.played, s.overall.won, s.overall.drawn, s.overall.lost, s.overall.goals_for, s.overall.goals_against, s.overall.goals_for - s.overall.goals_against, s.overall.points);
    CHECK(has(answer, expected), "overall record equals match_query.c: %s", expected);
    snprintf(expected, sizeof expected, "\"home\":{\"played\":%d,\"won\":%d,\"drawn\":%d,\"lost\":%d", s.home.played, s.home.won, s.home.drawn, s.home.lost);
    CHECK(has(answer, expected), "home record");
    snprintf(expected, sizeof expected, "\"away\":{\"played\":%d,\"won\":%d,\"drawn\":%d,\"lost\":%d", s.away.played, s.away.won, s.away.drawn, s.away.lost);
    CHECK(has(answer, expected), "away record");
    CHECK(s.overall.played == 6 && has(answer, "\"position\":"), "six played");
    CHECK(count_of(answer, "\"venue\":\"") >= 6 + 8, "results and upcoming carry a venue");

    {
        /* form: oldest first, matches the letters of match_query.c */
        const char *form = strstr(answer, "\"form\":{\"matches\":[");
        const char *p = form;
        char letters[FORM_LENGTH + 2] = "";
        size_t k = 0;

        CHECK(form != NULL, "form object");

        while (form != NULL && (p = strstr(p, "\"result\":\"")) != NULL && k < FORM_LENGTH && p < strstr(form, "\"count\":"))
        {
            letters[k++] = p[10];
            p += 10;
        }

        letters[k] = '\0';
        CHECK(strcmp(letters, s.form) == 0, "form letters %s equal match_query.c's %s", letters, s.form);
    }

    /* only the first five upcoming matches carry predictions; the Newcomers fixture is last */
    CHECK(count_of(answer, "\"status\":\"ok\"") == 5 || count_of(answer, "\"status\":\"ok\"") + count_of(answer, "\"status\":\"unavailable\"") == 5, "five predictions on the team page");
    free(answer);

    answer = ask("team\t2021\tNewcomers FC", &status);
    CHECK(status == 0 && json_valid(answer) && has(answer, "\"code\":\"insufficient_history\""), "newcomers: prediction unavailable");
    free(answer);

    answer = ask("team\t2021\tNo Such FC", &status);
    CHECK(status == 1 && has(answer, "\"code\":\"unknown_team\"") && json_valid(answer), "unknown team");
    free(answer);
    answer = ask("team\t2021\talpha fc", &status);
    CHECK(status == 1 && has(answer, "unknown_team"), "team names are exact (the interface sends names it got from the standings)");
    free(answer);
    answer = ask("team\t2012\tNewcomers FC", &status);
    CHECK(status == 1, "a team that did not play that season");
    free(answer);
    free(subset);
}

static void test_match(void)
{
    int status;
    char *answer, request[120];
    const Match *finished = NULL, *upcoming = NULL, *newcomers = NULL;

    for (size_t i = 0; i < g_ctx.count; i++)
    {
        const Match *m = &g_ctx.matches[i];

        if (m->season == 2021 && match_is_finished(m) && strcmp(m->home_team, "Alpha FC") == 0 && finished == NULL)
            finished = m;

        if (m->season == 2021 && match_is_upcoming(m) && upcoming == NULL && strcmp(m->away_team, "Newcomers FC") != 0)
            upcoming = m;

        if (strcmp(m->away_team, "Newcomers FC") == 0 && match_is_upcoming(m))
            newcomers = m;
    }

    CHECK(finished != NULL && upcoming != NULL && newcomers != NULL, "fixture has all kinds of matches");

    if (finished == NULL || upcoming == NULL || newcomers == NULL)
        return;

    snprintf(request, sizeof request, "match\t%s", finished->game_id);
    answer = ask(request, &status);
    CHECK(status == 0 && json_valid(answer) && no_bad_tokens(answer), "finished match answer: %s", answer);
    CHECK(has(answer, "\"prediction\":null") && has(answer, "\"prediction_note\":\"Played matches show their result only"), "a played match has no prediction");
    CHECK(!has(answer, "\"most_likely\""), "no model output");
    CHECK(has(answer, "\"home_form\":{\"matches\":[") && has(answer, "\"away_form\":{\"matches\":["), "form blocks");

    {
        /* head-to-head: independent count of earlier meetings of the two teams */
        int meetings = 0, a_wins = 0;
        char expected[120];

        for (size_t i = 0; i < g_ctx.count; i++)
        {
            const Match *m = &g_ctx.matches[i];
            bool ab = strcmp(m->home_team, finished->home_team) == 0 && strcmp(m->away_team, finished->away_team) == 0;
            bool ba = strcmp(m->home_team, finished->away_team) == 0 && strcmp(m->away_team, finished->home_team) == 0;

            if (match_is_finished(m) && strcmp(m->date, finished->date) < 0 && (ab || ba))
            {
                int ga = ab ? m->home_score : m->away_score, gb = ab ? m->away_score : m->home_score;

                meetings++;
                a_wins += ga > gb;
            }
        }

        snprintf(expected, sizeof expected, "\"meetings\":%d,\"team_a_wins\":%d,", meetings, a_wins);
        CHECK(has(answer, expected), "head-to-head totals use earlier meetings only: %s", expected);
    }

    free(answer);

    snprintf(request, sizeof request, "match\t%s", upcoming->game_id);
    answer = ask(request, &status);
    CHECK(status == 0 && json_valid(answer) && has(answer, "\"status\":\"ok\"") && has(answer, "\"prediction_note\":null"), "upcoming match has a prediction");
    CHECK(count_of(answer, "\"result\":\"") <= 10, "form lists at most five matches per team");
    free(answer);

    snprintf(request, sizeof request, "match\t%s", newcomers->game_id);
    answer = ask(request, &status);
    CHECK(has(answer, "\"code\":\"insufficient_history\""), "newcomers match: unavailable");
    free(answer);

    answer = ask("match\tno-such-id", &status);
    CHECK(status == 1 && has(answer, "\"code\":\"unknown_match\"") && json_valid(answer), "unknown match");
    free(answer);
}

static void test_bad_requests(void)
{
    static const char *const BAD[][2] = {
        { "", "bad_request" },
        { "frobnicate", "bad_request" },
        { "dates", "bad_request" },
        { "dates\t2021\t2022", "bad_request" },
        { "dates\tabcd", "bad_request" },
        { "dates\t20211", "bad_request" },
        { "dates\t-2021", "bad_request" },
        { "fixtures\t2021", "bad_request" },
        { "fixtures\t2021\t2021-13-01", "bad_request" },
        { "fixtures\t2021\t2021-1-1", "bad_request" },
        { "fixtures\t2021\t2021-09-21; rm -rf /", "bad_request" },
        { "fixtures\t2021\t../../etc/passwd", "bad_request" },
        { "standings\t1850", "unknown_season" },
        { "standings", "bad_request" },
        { "team\t2021", "bad_request" },
        { "team\t2021\t", "bad_request" },
        { "team\t2021\tA\tB", "bad_request" },
        { "match", "bad_request" },
        { "match\t", "bad_request" },
        { "meta\textra", "bad_request" },
        { "reload\textra", "bad_request" },
        { "a\tb\tc\td\te\tf\tg", "bad_request" },
        { "dates\t2021\x01", "bad_request" },
        { "dates\t2021\r\x7f", "bad_request" }
    };

    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++)
    {
        int status;
        char *answer = ask(BAD[i][0], &status);
        char expected[60];

        snprintf(expected, sizeof expected, "\"code\":\"%s\"", BAD[i][1]);
        CHECK(status == 1 && json_valid(answer) && has(answer, "\"ok\":false") && has(answer, expected), "request #%zu is refused with %s: %s", i, BAD[i][1], answer);
        free(answer);
    }

    {
        char *big = malloc(API_LINE_MAX + 100);
        int status;
        char *answer;

        memset(big, 'x', API_LINE_MAX + 50);
        big[API_LINE_MAX + 50] = '\0';
        answer = ask(big, &status);
        CHECK(status == 1 && has(answer, "bad_request") && json_valid(answer), "an overlong request is refused");
        free(answer);
        free(big);
    }

    {
        int status;
        char *answer = ask(NULL, &status);

        CHECK(status == 1 && json_valid(answer), "a NULL request is refused");
        free(answer);
    }

    /* a team name with quotes cannot break the JSON of the error answer */
    {
        int status;
        char *answer = ask("team\t2021\tEvil\"}, \"ok\":true, \"x\":{\"", &status);

        CHECK(status == 1 && json_valid(answer) && !has(answer, "\"ok\":true"), "quotes in arguments are escaped: %s", answer);
        free(answer);
    }
}

static void test_read_only(void)
{
    unsigned long long before_matches = matches_hash(&g_ctx), before_files[FIX_LAST - FIX_FIRST + 1], before_model, before_manifest;
    int status;
    char path[300];
    char *a1, *a2;

    for (int y = FIX_FIRST; y <= FIX_LAST; y++)
    {
        snprintf(path, sizeof path, DIR "/matches_epl_%d.csv", y);
        before_files[y - FIX_FIRST] = file_hash(path);
    }

    before_model = file_hash(DIR "/stage5_frozen_model.txt");
    before_manifest = file_hash(DIR "/stage5_manifest.txt");
    a1 = ask("standings\t2021", &status);

    for (int i = 0; i < 3; i++)
    {
        free(ask("fixtures\t2021\t2021-09-21", &status));
        free(ask("team\t2021\tBravo FC", &status));
        free(ask("meta", &status));
    }

    a2 = ask("standings\t2021", &status);
    CHECK(strcmp(a1, a2) == 0, "a prediction does not change the standings");
    free(a1);
    free(a2);
    CHECK(matches_hash(&g_ctx) == before_matches, "the loaded matches are unchanged (no prediction was stored as a result)");

    for (int y = FIX_FIRST; y <= FIX_LAST; y++)
    {
        snprintf(path, sizeof path, DIR "/matches_epl_%d.csv", y);
        CHECK(file_hash(path) == before_files[y - FIX_FIRST], "season file %d is unchanged", y);
    }

    CHECK(file_hash(DIR "/stage5_frozen_model.txt") == before_model && file_hash(DIR "/stage5_manifest.txt") == before_manifest, "model artifacts are unchanged");

    /* reload answers like meta and keeps everything consistent; predictions are served from the cache identically */
    a1 = ask("fixtures\t2021\t2021-09-21", &status);
    a2 = ask("reload", &status);
    CHECK(status == 0 && json_valid(a2) && has(a2, "\"matches_loaded\":"), "reload");
    free(a2);
    a2 = ask("fixtures\t2021\t2021-09-21", &status);
    CHECK(strcmp(a1, a2) == 0, "predictions are reproducible after a reload");
    free(a1);
    free(a2);
}

static void copy_file(const char *from, const char *to)
{
    char *text = read_all(from);

    if (text != NULL)
    {
        write_all(to, text);
        free(text);
    }
}

static void test_model_problems(void)
{
    ApiContext other;
    JsonBuf out;
    char error[400], path[300], *model;
    const char *date = next_2021_date();
    char request[100];

    snprintf(request, sizeof request, "fixtures\t2021\t%s", date);
    api_init(&other);
    json_init(&out);

    /* no model at all: the data still works, every prediction is explicitly unavailable */
    CHECK(api_load(&other, DIR, "epl", DIR "/no_such_model", error, sizeof error) == 0, "data loads without a model");
    api_handle(&other, "meta", &out);
    CHECK(json_valid(json_text(&out)) && has(json_text(&out), "\"ready\":false") && has(json_text(&out), "\"status\":\"model_missing\""), "meta reports the missing model: %s", json_text(&out));
    api_handle(&other, request, &out);
    CHECK(json_valid(json_text(&out)) && count_of(json_text(&out), "\"code\":\"model_missing\"") == 4 && !has(json_text(&out), "\"most_likely\""), "no model, no probability");
    api_handle(&other, "standings\t2021", &out);
    CHECK(has(json_text(&out), "\"ok\":true"), "standings work without a model");
    api_free(&other);

    /* a modified model file is refused by its fingerprint */
    FIXTURE_MKDIR(DIR "/tampered");
    copy_file(DIR "/stage5_manifest.txt", DIR "/tampered/stage5_manifest.txt");
    model = read_all(DIR "/stage5_frozen_model.txt");
    CHECK(model != NULL, "read the model");

    if (model != NULL)
    {
        char *digit = strpbrk(strstr(model, "\n") != NULL ? strstr(model, "weights") != NULL ? strstr(model, "weights") : model : model, "123456789");

        if (digit != NULL)
            *digit = *digit == '5' ? '6' : '5';

        write_all(DIR "/tampered/stage5_frozen_model.txt", model);
        free(model);
    }

    api_init(&other);
    CHECK(api_load(&other, DIR, "epl", DIR "/tampered/stage5", error, sizeof error) == 0, "load with a tampered model");
    api_handle(&other, "meta", &out);
    CHECK(has(json_text(&out), "\"ready\":false") && (has(json_text(&out), "fingerprint") || has(json_text(&out), "model_invalid") || has(json_text(&out), "manifest")), "a tampered model is refused: %s", json_text(&out));
    api_handle(&other, request, &out);
    CHECK(!has(json_text(&out), "\"most_likely\"") && count_of(json_text(&out), "\"status\":\"unavailable\"") == 4, "no prediction from a refused model");
    api_free(&other);

    snprintf(path, sizeof path, DIR "/tampered/stage5_frozen_model.txt");
    remove(path);
    remove(DIR "/tampered/stage5_manifest.txt");
    json_free(&out);
}

static void test_empty_and_gaps_and_many_seasons(void)
{
    ApiContext other;
    JsonBuf out;
    char error[400], path[300];

    api_init(&other);
    json_init(&out);

    /* an empty folder: no data, but a clean error for every request */
    FIXTURE_MKDIR(DIR "/empty");
    CHECK(api_load(&other, DIR "/empty", "epl", DIR "/empty/stage5", error, sizeof error) == -1 && strstr(error, "No season files") != NULL, "empty folder: %s", error);

    for (size_t i = 0; i < 3; i++)
    {
        static const char *const R[3] = { "dates\t2021", "standings\t2021", "match\tx" };

        api_handle(&other, R[i], &out);
        CHECK(json_valid(json_text(&out)) && has(json_text(&out), "\"code\":\"no_data\""), "no_data for %s", R[i]);
    }

    api_handle(&other, "meta", &out);
    CHECK(json_valid(json_text(&out)) && has(json_text(&out), "\"seasons\":[]"), "meta works without data");
    api_free(&other);

    /* a gap: only the contiguous run that ends with the latest season is loaded */
    FIXTURE_MKDIR(DIR "/gap");

    for (int y = FIX_FIRST; y <= FIX_LAST; y++)
    {
        char to[300];

        if (y == 2015)
            continue;

        snprintf(path, sizeof path, DIR "/matches_epl_%d.csv", y);
        snprintf(to, sizeof to, DIR "/gap/matches_epl_%d.csv", y);
        copy_file(path, to);
    }

    api_init(&other);
    CHECK(api_load(&other, DIR "/gap", "epl", DIR "/gap/stage5", error, sizeof error) == 0, "gap folder loads: %s", error);
    CHECK(other.season_count == (size_t)(FIX_LAST - 2016 + 1) && other.seasons[0].season == 2016, "only seasons 2016.. after the gap: %zu", other.season_count);
    api_free(&other);

    for (int y = FIX_FIRST; y <= FIX_LAST; y++)
    {
        snprintf(path, sizeof path, DIR "/gap/matches_epl_%d.csv", y);
        remove(path);
    }

    /* more seasons than one dataset load allows (32): 36 tiny seasons are all loaded, in order */
    FIXTURE_MKDIR(DIR "/many");

    for (int y = 1990; y <= 2025; y++)
    {
        Match m[2];

        snprintf(path, sizeof path, DIR "/many/matches_epl_%d.csv", y);
        m[0] = make_match("a", y, "2000-01-01", "15:00", "Alpha FC", "Bravo FC", 1, 0, true, "final");
        m[1] = make_match("b", y, "2000-02-01", "15:00", "Bravo FC", "Alpha FC", 2, 2, true, "final");
        snprintf(m[0].game_id, sizeof m[0].game_id, "s%d-a", y);
        snprintf(m[1].game_id, sizeof m[1].game_id, "s%d-b", y);
        snprintf(m[0].date, sizeof m[0].date, "%d-09-01", y);
        snprintf(m[1].date, sizeof m[1].date, "%d-10-01", y);
        CHECK(save_matches_csv(path, m, 2) == 0, "write tiny season %d", y);
    }

    CHECK(api_load(&other, DIR "/many", "epl", DIR "/many/stage5", error, sizeof error) == 0, "36 seasons load: %s", error);
    CHECK(other.season_count == 36 && other.count == 72 && other.seasons[0].season == 1990 && other.seasons[35].season == 2025, "all 36 seasons loaded: %zu seasons, %zu matches", other.season_count, other.count);

    for (size_t i = 1; i < other.count; i++)
        if (strcmp(other.matches[i - 1].date, other.matches[i].date) > 0)
        {
            CHECK(false, "merged chunks are sorted");
            break;
        }

    api_handle(&other, "standings\t1990", &out);
    CHECK(json_valid(json_text(&out)) && has(json_text(&out), "\"ok\":true"), "an early season can be browsed");
    api_handle(&other, "meta", &out);
    CHECK(json_valid(json_text(&out)) && count_of(json_text(&out), "\"label\":") == 36 && has(json_text(&out), "\"label\":\"1999/00\""), "36 labels, century boundary");
    api_free(&other);

    for (int y = 1990; y <= 2025; y++)
    {
        snprintf(path, sizeof path, DIR "/many/matches_epl_%d.csv", y);
        remove(path);
    }

    json_free(&out);
}


/* ---- match details (goals, cards, line-ups, stats) from a SYNTHETIC historical-dataset folder ---- */
static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");

    if (f != NULL)
    {
        fputs(text, f);
        fclose(f);
    }
}

static void test_match_details(void)
{
    static ApiContext other;
    JsonBuf out;
    char error[300], text[4000], request[120], path[300];
    const Match *played[3] = { NULL, NULL, NULL };
    int found = 0, status;
    char *answer;

    for (size_t i = 0; i < g_ctx.count && found < 3; i++)
        if (g_ctx.matches[i].season == 2021 && match_is_finished(&g_ctx.matches[i]))
            played[found++] = &g_ctx.matches[i];

    CHECK(found == 3, "three played matches in the fixture");

    if (found < 3)
        return;

    FIXTURE_MKDIR(DIR "/hist");
    /* match 0: consistent; match 1: the dataset holds a different score; match 2: not in the dataset */
    snprintf(text, sizeof text,
             "match_id,date,home,away,home_goals,away_goals,ht_home_goals,ht_away_goals,referee,home_shots,away_shots,home_shots_on_target,away_shots_on_target,home_fouls,away_fouls,home_corners,away_corners,home_yellow,away_yellow,home_red,away_red,attendance,ground\n"
             "%s,%s,%s,%s,%d,%d,1,0,Ref Eree,12,,5,2,10,11,6,3,1,0,0,0,30123,Synthetic Park\n"
             "%s,%s,%s,%s,%d,%d,0,0,,,,,,,,,,,,,,,\n",
             played[0]->game_id, played[0]->date, played[0]->home_team, played[0]->away_team, played[0]->home_score, played[0]->away_score,
             played[1]->game_id, played[1]->date, played[1]->home_team, played[1]->away_team, played[1]->home_score + 1, played[1]->away_score);
    snprintf(path, sizeof path, DIR "/hist/matches.csv");
    write_text(path, text);

    {
        /* events: the home side scores home_score goals (the first of them an own goal by an away player), the away side away_score; plus cards */
        char events[3000] = "match_id,minute,event,team,player_pl_id,player,assist_pl_id,assist\n";
        int minute = 10;

        for (int g = 0; g < played[0]->home_score; g++)
        {
            char line[300];

            if (g == 0)
                snprintf(line, sizeof line, "%s,%d,Own goal,%s,1,Unlucky Defender,,\n", played[0]->game_id, minute, played[0]->away_team);
            else if (g == 1)
                snprintf(line, sizeof line, "%s,%d,Penalty goal,%s,6,Penalty Taker,,\n", played[0]->game_id, minute, played[0]->home_team);
            else
                snprintf(line, sizeof line, "%s,%d,Goal,%s,2,Home Scorer %d,3,Home Helper\n", played[0]->game_id, minute, played[0]->home_team, g);

            strcat(events, line);
            minute += 7;
        }

        for (int g = 0; g < played[0]->away_score; g++)
        {
            char line[300];

            snprintf(line, sizeof line, "%s,%d,Goal,%s,4,Away Scorer %d,,\n", played[0]->game_id, 3 + g * 2, played[0]->away_team, g);
            strcat(events, line);
        }

        {
            char line[300];

            snprintf(line, sizeof line, "%s,55,Yellow card,%s,5,Booked Player,,\n", played[0]->game_id, played[0]->home_team);
            strcat(events, line);
        }

        write_text(DIR "/hist/match_events.csv", events);
    }

    snprintf(text, sizeof text,
             "player_id,player,position,season,game_no,match_id,team,opponent,venue,minutes,started,goals,assists,own_goals,clean_sheet,yellow_cards,red_cards,expected_goals,expected_assists\n"
             "1,Sub Player,M,2021,1,%s,%s,%s,Home,20,0,0,0,0,0,0,0,,\n"
             "2,Home Starter,F,2021,1,%s,%s,%s,Home,90,1,1,0,0,0,1,0,,\n"
             "3,Away Starter,D,2021,1,%s,%s,%s,Away,90,1,0,0,0,0,0,0,,\n",
             played[0]->game_id, played[0]->home_team, played[0]->away_team,
             played[0]->game_id, played[0]->home_team, played[0]->away_team,
             played[0]->game_id, played[0]->away_team, played[0]->home_team);
    write_text(DIR "/hist/player_matches.csv", text);

    api_init(&other);
    json_init(&out);
    CHECK(api_load_with_history(&other, DIR, "epl", DIR "/stage5", DIR "/hist", error, sizeof error) == 0, "load with history: %s", error);

    snprintf(request, sizeof request, "match\t%s", played[0]->game_id);
    status = api_handle(&other, request, &out);
    answer = malloc(strlen(json_text(&out)) + 1);
    strcpy(answer, json_text(&out));
    CHECK(status == 0 && json_valid(answer) && !has(answer, ":nan") && !has(answer, ":inf"), "details answer is valid JSON without nan or inf");
    CHECK(has(answer, "\"details\":{\"available\":true,\"source\":\"historical dataset\""), "details available");
    CHECK(has(answer, "\"referee\":\"Ref Eree\"") && has(answer, "\"ground\":\"Synthetic Park\"") && has(answer, "\"attendance\":30123"), "info block");
    CHECK(has(answer, "\"half_time\":{\"home\":1,\"away\":0}"), "half time");
    CHECK(has(answer, "\"shots\":null") && has(answer, "\"shots_on_target\":{\"home\":5,\"away\":2}") && has(answer, "\"corners\":{\"home\":6,\"away\":3}"), "a missing number makes that statistic null, others stay");
    CHECK(has(answer, "\"type\":\"own_goal\",\"side\":\"home\""), "an own goal counts for the other side (file lists the scorer's own team)");
    CHECK(played[0]->home_score >= 2 && has(answer, "\"type\":\"penalty_goal\",\"side\":\"home\"") && has(answer, "\"type\":\"yellow_card\",\"side\":\"home\""), "other events");
    CHECK(has(answer, "\"events_available\":true,\"events_complete\":true"), "goals add up to the score");
    CHECK(has(answer, "\"lineups_available\":true") && has(answer, "\"player\":\"Home Starter\"") && has(answer, "\"player\":\"Sub Player\""), "line-ups");
    CHECK(strstr(answer, "Home Starter") < strstr(answer, "Sub Player"), "starters come before substitutes");
    free(answer);

    snprintf(request, sizeof request, "match\t%s", played[1]->game_id);
    api_handle(&other, request, &out);
    CHECK(has(json_text(&out), "\"details\":{\"available\":false,\"code\":\"mismatch\""), "a different score in the dataset is refused");

    snprintf(request, sizeof request, "match\t%s", played[2]->game_id);
    api_handle(&other, request, &out);
    CHECK(has(json_text(&out), "\"code\":\"not_in_history\""), "a match the dataset does not hold");

    for (size_t i = 0; i < other.count; i++)
        if (match_is_upcoming(&other.matches[i]))
        {
            snprintf(request, sizeof request, "match\t%s", other.matches[i].game_id);
            api_handle(&other, request, &out);
            CHECK(has(json_text(&out), "\"code\":\"not_played\""), "no details for an unplayed match");
            break;
        }

    /* a context without a history folder file set: matches.csv missing */
    remove(DIR "/hist/matches.csv");
    snprintf(request, sizeof request, "match\t%s", played[0]->game_id);
    api_handle(&other, request, &out);
    CHECK(has(json_text(&out), "\"code\":\"no_history\"") && json_valid(json_text(&out)), "missing dataset is explained");

    /* reload keeps the history folder */
    CHECK(api_handle(&other, "reload", &out) == 0, "reload works");
    api_handle(&other, request, &out);
    CHECK(has(json_text(&out), "\"code\":\"no_history\""), "still the same history folder after reload");

    api_free(&other);
    json_free(&out);
    remove(DIR "/hist/match_events.csv");
    remove(DIR "/hist/player_matches.csv");
}

static void cleanup(void)
{
    char path[300];

    for (int y = FIX_FIRST; y <= FIX_LAST; y++)
    {
        snprintf(path, sizeof path, DIR "/matches_epl_%d.csv", y);
        remove(path);
    }

    remove(DIR "/stage5_frozen_model.txt");
    remove(DIR "/stage5_manifest.txt");
    remove(DIR "/stage5_preparation_report.md");
}

int main(void)
{
    cleanup();
    FIXTURE_MKDIR(DIR);

    if (api_fixture_write(DIR, g_error, sizeof g_error) != 0)
    {
        printf("cannot build the synthetic fixture: %s\n", g_error);
        return 1;
    }

    api_init(&g_ctx);
    json_init(&g_out);

    run_test("json writer", test_writer);
    run_test("load, seasons, model facts (meta)", test_load_and_meta);
    run_test("date navigation", test_dates);
    run_test("fixtures and predictions", test_fixtures_and_predictions);
    run_test("no model output for any played match", test_no_prediction_for_any_played_match);
    run_test("standings equal standings.c", test_standings);
    run_test("team page equals match_query.c", test_team);
    run_test("match page: result, form, head-to-head", test_match);
    run_test("match details from a synthetic history folder", test_match_details);
    run_test("bad requests", test_bad_requests);
    run_test("read-only behaviour", test_read_only);
    run_test("model problems", test_model_problems);
    run_test("empty folder, gap, more than 32 seasons", test_empty_and_gaps_and_many_seasons);

    api_free(&g_ctx);
    json_free(&g_out);
    free(fix_matches);
    cleanup();
    return test_summary();
}
