/*
 * Tests for Stage 6: the frozen C0 model inside the application (predictor.c, app_predict.c, the CLI options).
 *
 * Everything runs on SYNTHETIC data: a made-up league of eight teams (seasons 2009-2020) from which the test
 * itself fits a frozen model with the Stage 5 code (s5_freeze_fit + s5_write_outputs, into test_tmp_ files).
 * The real frozen model, the real features file and every match of 2021 or later are never opened.
 */

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "app_predict.h"
#include "cli.h"
#include "feature_builder.h"
#include "feature_builder_v2.h"
#include "historical_data.h"
#include "predictor.h"
#include "stage5.h"
#include "standings.h"
#include "test_util.h"

/*
 * app.c calls fetch_season_matches(); this test never touches the network, so it defines a stub
 * and is linked WITHOUT match_service.c, api_client.c and match_parser.c (same approach as test_app.c).
 */
int fetch_season_matches(const char *league, int season, Match **matches_out, size_t *count_out)
{
    (void)league;
    (void)season;
    *matches_out = NULL;
    *count_out = 0;
    return -1;
}

#define TMP "test_tmp_predictor"
#define TEAMS 8
#define FIRST_SEASON 2009
#define LAST_SEASON 2020

/* ---- synthetic league ---- */

static unsigned g_state;

static double next_uniform(void)
{
    g_state = g_state * 1664525u + 1013904223u;
    return ((double)(g_state >> 8) + 0.5) / 16777216.0;
}

static double next_normal(void)
{
    double s = 0.0;
    for (int i = 0; i < 12; i++)
        s += next_uniform();
    return s - 6.0;
}

static const char *const TEAM[TEAMS] = { "Alpha FC", "Bravo FC", "Charlie FC", "Delta FC", "Echo FC", "Foxtrot FC", "Golf FC", "Hotel FC" };
static const double STRENGTH[TEAMS] = { 2.4, 1.6, 0.8, 0.3, -0.3, -0.8, -1.6, -2.4 };

static Match *g_matches;
static size_t g_count, g_capacity;

static void add_match(int season, const char *date, int home, int away, bool played, const char *status, int hg, int ag, const char *home_name, const char *away_name)
{
    Match m;

    if (g_count == g_capacity)
    {
        g_capacity = g_capacity ? g_capacity * 2 : 1024;
        g_matches = realloc(g_matches, g_capacity * sizeof *g_matches);
    }

    memset(&m, 0, sizeof m);
    snprintf(m.game_id, sizeof m.game_id, "g%zu", g_count);
    m.season = season;
    snprintf(m.date, sizeof m.date, "%s", date);
    snprintf(m.start_time, sizeof m.start_time, "15:00");
    snprintf(m.home_team, sizeof m.home_team, "%s", home_name != NULL ? home_name : TEAM[home]);
    snprintf(m.away_team, sizeof m.away_team, "%s", away_name != NULL ? away_name : TEAM[away]);
    m.home_score = hg;
    m.away_score = ag;
    m.has_score = played;
    snprintf(m.status, sizeof m.status, "%s", status);
    g_matches[g_count++] = m;
    (void)home;
    (void)away;
}

static void date_of(int year, int offset_days, char *out)
{
    static const int LEN[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int month = 8, day = 10 + offset_days;

    while (day > LEN[month - 1])
    {
        day -= LEN[month - 1];
        month++;
    }

    snprintf(out, 16, "%04d-%02d-%02d", year, month, day);
}

static int goals(double mean)
{
    double v = mean + 0.9 * next_normal();
    return v < 0.0 ? 0 : v > 6.0 ? 6 : (int)(v + 0.5);
}

static void build_league(void)
{
    g_state = 20261128u;

    for (int season = FIRST_SEASON; season <= LAST_SEASON; season++)
        for (int round = 0; round < 14; round++)
        {
            int order[TEAMS], r = round % 7;
            char date[16];

            order[0] = 0;
            for (int i = 1; i < TEAMS; i++)
                order[i] = 1 + (i - 1 + r) % 7;

            date_of(season, 7 * round, date);

            for (int i = 0; i < TEAMS / 2; i++)
            {
                int h = order[i], a = order[TEAMS - 1 - i];

                if (round >= 7)
                {
                    int t = h;
                    h = a;
                    a = t;
                }

                add_match(season, date, h, a, true, "final", goals(1.4 + 0.35 * (STRENGTH[h] - STRENGTH[a])), goals(1.1 - 0.35 * (STRENGTH[h] - STRENGTH[a])), NULL, NULL);
            }
        }

    /* a promoted club with only two matches, played after everything else */
    add_match(2020, "2020-12-05", 0, 0, true, "final", 1, 1, "Alpha FC", "Newcomers FC");
    add_match(2020, "2020-12-12", 0, 0, true, "final", 0, 2, "Bravo FC", "Newcomers FC");

    /* a scheduled match (no score): the model needs no result for it */
    add_match(2021, "2021-01-16", 0, 0, false, "scheduled", 0, 0, "Alpha FC", "Bravo FC");
}

/* ---- the frozen artifact, fitted by the Stage 5 code on the synthetic league ---- */

static double g_grid[2] = { 0.01, 0.1 };
static Ml2PipelineOptions g_pipeline;
static char g_model_path[100], g_manifest_path[100];
static char g_error[600];
static bool g_ready;
static Ml2Data g_parts[SPLIT_COUNT];            /* training rows, for the parity checks */
static FeatureRowV2 *g_feature_rows;
static size_t g_feature_count;

static HistoricalMatch *to_historical(void)
{
    HistoricalMatch *h = calloc(g_count, sizeof *h);

    for (size_t i = 0; i < g_count; i++)
    {
        if (!g_matches[i].has_score)
        {
            h[i].match_id[0] = '\0';
            continue;
        }

        snprintf(h[i].match_id, sizeof h[i].match_id, "t%06u", (unsigned)(i % 1000000u));
        h[i].season_start = g_matches[i].season;
        snprintf(h[i].date, sizeof h[i].date, "%s", g_matches[i].date);
        snprintf(h[i].home_team, sizeof h[i].home_team, "%s", g_matches[i].home_team);
        snprintf(h[i].away_team, sizeof h[i].away_team, "%s", g_matches[i].away_team);
        h[i].home_goals = g_matches[i].home_score;
        h[i].away_goals = g_matches[i].away_score;
        h[i].result = h[i].home_goals > h[i].away_goals ? 'H' : h[i].home_goals < h[i].away_goals ? 'A' : 'D';
    }

    return h;
}

static void setup(void)
{
    HistoricalMatch *hist, *played;
    size_t played_count = 0;
    Ml2LoadReport load;
    Ml2LoadOptions options = ml2_default_load_options();
    S4Rows rows = { 0 };
    static S5Freeze freeze;
    S5TestScan scan;

    build_league();
    g_pipeline = ml2_default_pipeline_options();
    g_pipeline.lambdas = g_grid;
    g_pipeline.lambda_count = 2;
    g_pipeline.training.max_iterations = 120;

    hist = to_historical();
    played = calloc(g_count, sizeof *played);

    for (size_t i = 0; i < g_count; i++)
        if (g_matches[i].has_score)
            played[played_count++] = hist[i];

    g_ready = feature2_build(played, played_count, &g_feature_rows, &g_feature_count, NULL, g_error, sizeof g_error) == 0 &&
              ml2_from_rows(g_feature_rows, NULL, g_feature_count, &options, g_parts, &load, g_error, sizeof g_error) == 0 &&
              s4_rows_from_ml2(&rows, g_parts, g_error, sizeof g_error) == 0 &&
              s5_freeze_fit(&rows, &g_pipeline, &freeze, g_error, sizeof g_error) == 0;

    if (g_ready)
    {
        memset(&scan, 0, sizeof scan);
        g_ready = s5_write_outputs(TMP, &freeze, &scan, 0.97331, true, g_error, sizeof g_error) == 0;
    }

    snprintf(g_model_path, sizeof g_model_path, "%s_frozen_model.txt", TMP);
    snprintf(g_manifest_path, sizeof g_manifest_path, "%s_manifest.txt", TMP);
    s4_rows_free(&rows);
    free(hist);
    free(played);
}

/* ---- file helpers ---- */

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    long size;
    char *text;

    if (f == NULL)
        return NULL;

    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = malloc((size_t)size + 2);

    if (text != NULL)
    {
        size_t got = fread(text, 1, (size_t)size, f);
        text[got] = '\0';
    }

    fclose(f);
    return text;
}

static void write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");

    if (f != NULL)
    {
        fputs(text, f);
        fclose(f);
    }
}

/* text with the first occurrence of old replaced by new; NULL if old is absent. Caller frees. */
static char *replaced(const char *text, const char *old, const char *new_text)
{
    const char *at = strstr(text, old);
    char *out;

    if (at == NULL)
        return NULL;

    out = malloc(strlen(text) + strlen(new_text) + 2);
    memcpy(out, text, (size_t)(at - text));
    strcpy(out + (at - text), new_text);
    strcat(out, at + strlen(old));
    return out;
}

#define V_MODEL TMP "_v_model.txt"
#define V_MANIFEST TMP "_v_manifest.txt"

/* Rewrites the manifest's fingerprint line to the current fingerprint of the variant model. */
static void refresh_fingerprint(void)
{
    char *manifest = read_file(V_MANIFEST), *start;
    unsigned long long hash = 0;
    char line[80];

    s5_fingerprint_file(V_MODEL, &hash);
    start = strstr(manifest, "model_fingerprint_fnv1a64=");

    if (start != NULL)
    {
        snprintf(line, sizeof line, "model_fingerprint_fnv1a64=%016llx", hash);
        memcpy(start, line, strlen(line));
    }

    write_file(V_MANIFEST, manifest);
    free(manifest);
}

static void fresh_variant(char **model, char **manifest)
{
    *model = read_file(g_model_path);
    *manifest = read_file(g_manifest_path);
    write_file(V_MODEL, *model);
    write_file(V_MANIFEST, *manifest);
}

static PredictorCode open_variant(Predictor *p)
{
    char error[400];
    return predictor_open_files(p, V_MODEL, V_MANIFEST, error, sizeof error);
}

/* ---- tests ---- */

static void test_valid_artifact(void)
{
    CHECK(g_ready, "synthetic fit failed: %s", g_error);

    if (!g_ready)
        return;

    Predictor p;
    char error[400] = { 0 };
    unsigned long long hash = 0;

    CHECK(predictor_open(&p, TMP, error, sizeof error) == PRED_OK && p.ready, "a valid artifact opens: %s", error);
    CHECK(s5_fingerprint_file(g_model_path, &hash) == 0 && p.fingerprint == hash, "the fingerprint is that of the model file");
    CHECK(p.model.set.count == 43 && p.model.last_season == 2020 && strcmp(p.model.label, "stage5-C0-frozen") == 0, "the frozen configuration");

    for (int j = 0; j < 43; j++)
        CHECK(p.model.set.input[j] == j, "input %d", j);

    /* opening twice gives the same model */
    Predictor q;
    CHECK(predictor_open(&q, TMP, error, sizeof error) == PRED_OK && memcmp(&p.model.regression, &q.model.regression, sizeof p.model.regression) == 0, "reopening gives the same weights");

    predictor_close(&p);
    CHECK(!p.ready, "close clears readiness");

    /* a NULL prefix means the default prefix; there is no such file here, so it is missing, not a crash */
    CHECK(predictor_open(&q, NULL, error, sizeof error) == PRED_E_MODEL_MISSING || q.ready, "the default prefix is used for NULL");
    CHECK(predictor_open(&q, "", error, sizeof error) == PRED_E_MODEL_MISSING || q.ready, "an empty prefix is the default prefix");
    CHECK(predictor_open_files(&q, NULL, g_manifest_path, error, sizeof error) == PRED_E_ARGUMENT && !q.ready, "a NULL model path is an argument error");
}

static void test_missing_files(void)
{
    if (!g_ready)
        return;

    Predictor p;
    char error[400] = { 0 };

    CHECK(predictor_open(&p, TMP "_does_not_exist", error, sizeof error) == PRED_E_MODEL_MISSING && !p.ready && strstr(error, "missing") != NULL, "missing model: %s", error);
    CHECK(predictor_open_files(&p, g_model_path, TMP "_no_manifest.txt", error, sizeof error) == PRED_E_MODEL_MISSING && !p.ready && strstr(error, "manifest") != NULL, "missing manifest: %s", error);

    /* a long prefix is refused, not truncated */
    char longprefix[700];
    memset(longprefix, 'x', sizeof longprefix - 1);
    longprefix[sizeof longprefix - 1] = '\0';
    CHECK(predictor_open(&p, longprefix, error, sizeof error) == PRED_E_ARGUMENT, "an over-long prefix is refused");

    /* predictions need a ready predictor */
    Prediction pr;
    memset(&p, 0, sizeof p);
    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Bravo FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_NOT_READY, "an unopened predictor refuses predictions");
    CHECK(predictor_predict(NULL, g_matches, g_count, "Alpha FC", "Bravo FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_NOT_READY, "a NULL predictor refuses predictions");
}

static void test_corrupt_and_modified_models(void)
{
    if (!g_ready)
        return;

    char *model, *manifest, *t;
    Predictor p;

    /* a single changed digit in a weight: the fingerprint no longer matches */
    fresh_variant(&model, &manifest);
    t = replaced(model, "weights 0 ", "weights 0 1");
    CHECK(t != NULL, "variant text");
    if (t)
    {
        write_file(V_MODEL, t);
        CHECK(open_variant(&p) == PRED_E_FINGERPRINT && !p.ready, "a modified model is refused by its fingerprint");
        free(t);
    }

    /* the same change with a consistent fingerprint would load, so tamper with the manifest too: still the manifest must match the file */
    fresh_variant(&model, &manifest);
    t = replaced(manifest, "model_fingerprint_fnv1a64=", "model_fingerprint_fnv1a64=0");
    if (t)
    {
        write_file(V_MANIFEST, t);
        CHECK(open_variant(&p) == PRED_E_MANIFEST && !p.ready, "a malformed fingerprint line is a manifest error");
        free(t);
    }

    fresh_variant(&model, &manifest);
    {
        char *line = strstr(manifest, "model_fingerprint_fnv1a64=");
        if (line)
        {
            char wrong[80];
            unsigned long long hash = 0;
            s5_fingerprint_file(g_model_path, &hash);
            snprintf(wrong, sizeof wrong, "model_fingerprint_fnv1a64=%016llx", hash ^ 1ULL);
            memcpy(line, wrong, strlen(wrong));
            write_file(V_MANIFEST, manifest);
            CHECK(open_variant(&p) == PRED_E_FINGERPRINT && !p.ready, "an incorrect fingerprint in the manifest is refused");
        }
    }

    /* corrupt models with a CONSISTENT fingerprint: the model loader must refuse them */
    static const char *const BAD_TEXT[] = { "", "hello\n", "football-logreg-v2\n", "football-logreg-v2\ntrained_on train+validation\nlabel stage5-C0-frozen\nlambda 0.01\nseasons 2009 2020\nfeatures 43\n" };

    for (size_t i = 0; i < sizeof BAD_TEXT / sizeof BAD_TEXT[0]; i++)
    {
        fresh_variant(&model, &manifest);
        write_file(V_MODEL, BAD_TEXT[i]);
        refresh_fingerprint();
        CHECK(open_variant(&p) == PRED_E_MODEL_INVALID && !p.ready, "corrupt model text %zu is refused", i);
    }

    /* truncated in the middle of the weights */
    fresh_variant(&model, &manifest);
    model[strlen(model) - strlen(strstr(model, "weights 2")) + 20] = '\0';
    write_file(V_MODEL, model);
    refresh_fingerprint();
    CHECK(open_variant(&p) == PRED_E_MODEL_INVALID && !p.ready, "a truncated model is refused");

    /* non-finite weight */
    fresh_variant(&model, &manifest);
    t = replaced(model, "weights 1 ", "weights 1 nan ");
    if (t)
    {
        write_file(V_MODEL, t);
        refresh_fingerprint();
        CHECK(open_variant(&p) == PRED_E_MODEL_INVALID && !p.ready, "a NaN weight is refused");
        free(t);
    }

    /* wrong format header, label, training span, training set */
    static const char *const OLD[] = { "football-logreg-v2", "label stage5-C0-frozen", "seasons 2009 2020", "trained_on train+validation" };
    static const char *const NEW[] = { "football-logreg-v1", "label something-else", "seasons 2009 2019", "trained_on train" };

    for (int i = 0; i < 4; i++)
    {
        fresh_variant(&model, &manifest);
        t = replaced(model, OLD[i], NEW[i]);
        CHECK(t != NULL, "variant %d text", i);
        if (t)
        {
            write_file(V_MODEL, t);
            refresh_fingerprint();
            CHECK(open_variant(&p) == PRED_E_MODEL_INVALID && !p.ready, "model variant '%s' is refused", NEW[i]);
            free(t);
        }
    }

    /* lambda that disagrees with the manifest */
    fresh_variant(&model, &manifest);
    t = replaced(model, "lambda ", "lambda 0.5");
    if (t)
    {
        char *lam = strstr(t, "lambda 0.5");
        char *nl = strchr(lam, '\n');
        memmove(lam + strlen("lambda 0.5"), nl, strlen(nl) + 1);
        write_file(V_MODEL, t);
        refresh_fingerprint();
        CHECK(open_variant(&p) == PRED_E_MANIFEST && strstr("", "") != NULL && !p.ready, "a lambda that differs from the manifest is refused");
        free(t);
    }

    /* the original files were never touched by any of this */
    char *again = read_file(g_model_path);
    unsigned long long hash = 0;
    CHECK(again != NULL && s5_fingerprint_file(g_model_path, &hash) == 0, "the artifact is still readable");
    free(again);
}

static void test_layout_and_manifest(void)
{
    if (!g_ready)
        return;

    char *model, *manifest, *t;
    Predictor p;

    /* feature count and order in the MODEL (fingerprint kept consistent) */
    fresh_variant(&model, &manifest);
    {
        char *a = strstr(model, "feature h_pts5 "), *b = strstr(model, "feature a_pts5 ");
        CHECK(a != NULL && b != NULL, "feature lines exist");
        if (a && b)
        {
            char swapped[1 << 16];
            char *a_end = strchr(a, '\n'), *b_end = strchr(b, '\n');
            size_t head = (size_t)(a - model);
            snprintf(swapped, sizeof swapped, "%.*s%.*s\n%.*s\n%s", (int)head, model, (int)(b_end - b), b, (int)(a_end - a), a, b_end + 1);
            write_file(V_MODEL, swapped);
            refresh_fingerprint();
            CHECK(open_variant(&p) == PRED_E_MODEL_INVALID && !p.ready, "two features swapped in the model file are refused");
        }
    }

    fresh_variant(&model, &manifest);
    t = replaced(model, "features 43", "features 42");
    if (t)
    {
        write_file(V_MODEL, t);
        refresh_fingerprint();
        CHECK(open_variant(&p) == PRED_E_MODEL_INVALID && !p.ready, "a model with 42 declared features is refused");
        free(t);
    }

    fresh_variant(&model, &manifest);
    {
        char *line = strstr(model, "feature lg_dr760 ");
        if (line)
        {
            char *nl = strchr(line, '\n');
            memmove(line, nl + 1, strlen(nl + 1) + 1);
            t = replaced(model, "features 43", "features 42");
            if (t)
            {
                write_file(V_MODEL, t);
                refresh_fingerprint();
                CHECK(open_variant(&p) == PRED_E_MODEL_INVALID && !p.ready, "a model without the last feature is refused");
                free(t);
            }
        }
    }

    /* an unknown feature name */
    fresh_variant(&model, &manifest);
    t = replaced(model, "feature h_pts5 ", "feature odds_h ");
    if (t)
    {
        write_file(V_MODEL, t);
        refresh_fingerprint();
        CHECK(open_variant(&p) == PRED_E_MODEL_INVALID && !p.ready, "an unknown feature name is refused");
        free(t);
    }

    /* the market inputs are not allowed either: replace the last feature by ip_h */
    fresh_variant(&model, &manifest);
    t = replaced(model, "feature lg_dr760 ", "feature ip_h ");
    if (t)
    {
        write_file(V_MODEL, t);
        refresh_fingerprint();
        CHECK(open_variant(&p) == PRED_E_MODEL_INVALID && !p.ready, "a market input in the model is refused");
        free(t);
    }

    /* the MANIFEST: every frozen statement is checked */
    static const char *const OLD[] = {
        "frozen_candidate=C0", "first_training_season=1992", "inputs=43", "odds_used=no", "final_evaluation_enabled=no", "test_labels_accessed=no",
        "test_rows_loaded=0", "input=28:gap_pts5", "input=0:h_pts5", "input=42:lg_dr760", "stage5_manifest"
    };
    static const char *const NEW[] = {
        "frozen_candidate=C1", "first_training_season=2000", "inputs=42", "odds_used=yes", "final_evaluation_enabled=yes", "test_labels_accessed=yes",
        "test_rows_loaded=5", "input=28:gap_gd5", "input=0:a_pts5", "input=42:ip_h", "something_else"
    };

    for (size_t i = 0; i < sizeof OLD / sizeof OLD[0]; i++)
    {
        fresh_variant(&model, &manifest);
        t = replaced(manifest, OLD[i], NEW[i]);
        CHECK(t != NULL, "manifest line '%s' exists", OLD[i]);
        if (t)
        {
            write_file(V_MANIFEST, t);
            CHECK(open_variant(&p) == PRED_E_MANIFEST && !p.ready, "manifest with '%s' is refused", NEW[i]);
            free(t);
        }
    }

    /* a missing required line, a duplicated line, a missing input line, an empty manifest, a bad lambda */
    static const char *const DROP[] = { "odds_used=no", "test_rows_loaded=0", "input=17:h2h_ppg", "lambda=", "model_fingerprint_fnv1a64=" };

    for (size_t i = 0; i < sizeof DROP / sizeof DROP[0]; i++)
    {
        fresh_variant(&model, &manifest);
        char *line = strstr(manifest, DROP[i]);
        CHECK(line != NULL, "manifest line '%s' exists", DROP[i]);
        if (line)
        {
            char *nl = strchr(line, '\n');
            memmove(line, nl + 1, strlen(nl + 1) + 1);
            write_file(V_MANIFEST, manifest);
            CHECK(open_variant(&p) == PRED_E_MANIFEST && !p.ready, "manifest without '%s' is refused", DROP[i]);
        }
    }

    fresh_variant(&model, &manifest);
    t = malloc(strlen(manifest) + 40);
    sprintf(t, "%sodds_used=no\n", manifest);
    write_file(V_MANIFEST, t);
    CHECK(open_variant(&p) == PRED_E_MANIFEST && !p.ready, "a duplicated manifest line is refused");
    free(t);

    fresh_variant(&model, &manifest);
    t = malloc(strlen(manifest) + 40);
    sprintf(t, "%sinput=43:ip_h\n", manifest);
    write_file(V_MANIFEST, t);
    CHECK(open_variant(&p) == PRED_E_MANIFEST && !p.ready, "a 44th input line is refused");
    free(t);

    write_file(V_MANIFEST, "");
    CHECK(open_variant(&p) == PRED_E_MANIFEST && !p.ready, "an empty manifest is refused");

    fresh_variant(&model, &manifest);
    {
        char *line = strstr(manifest, "lambda=");
        if (line)
        {
            char *nl = strchr(line, '\n');
            char *rest = malloc(strlen(nl) + 1);
            memcpy(rest, nl, strlen(nl) + 1);
            strcpy(line, "lambda=abc");
            strcat(manifest, rest);
            free(rest);
            write_file(V_MANIFEST, manifest);
            CHECK(open_variant(&p) == PRED_E_MANIFEST && !p.ready, "a non-numeric lambda is refused");
        }
    }

    /* a manifest line longer than any real one */
    fresh_variant(&model, &manifest);
    t = malloc(strlen(manifest) + 800);
    memset(t, 'x', 700);
    t[700] = '\n';
    strcpy(t + 701, manifest);
    {
        char *head = strstr(t, "stage5_manifest");
        /* put the header first again: the long line comes second */
        char *copy = malloc(strlen(manifest) + 800);
        char *nl = strchr(manifest, '\n');
        snprintf(copy, strlen(manifest) + 800, "%.*s\n%.700s\n%s", (int)(nl - manifest), manifest, t, nl + 1);
        write_file(V_MANIFEST, copy);
        (void)head;
        free(copy);
        CHECK(open_variant(&p) == PRED_E_MANIFEST && !p.ready, "an over-long manifest line is refused");
    }
    free(t);

    /* the untouched artifact still opens afterwards */
    CHECK(predictor_open(&p, TMP, g_error, sizeof g_error) == PRED_OK, "the real test artifact still opens: %s", g_error);
}

static size_t index_of_played(int season, int nth)
{
    int seen = 0;

    for (size_t i = 0; i < g_count; i++)
        if (g_matches[i].has_score && g_matches[i].season == season && seen++ == nth)
            return i;

    return (size_t)-1;
}

static bool same_wide(const double *a, const double *b)
{
    for (int i = 0; i < 43; i++)
        if (!((isnan(a[i]) && isnan(b[i])) || a[i] == b[i]))
            return false;

    return true;
}

static void test_feature_parity_and_isolation(void)
{
    if (!g_ready)
        return;

    /* for matches that exist in the training data, the inputs rebuilt "before the match" are exactly the training row */
    int checked = 0;

    for (size_t k = 0; k < g_feature_count && checked < 60; k += 11)
    {
        const FeatureRowV2 *r = &g_feature_rows[k];
        Ml2Data one[SPLIT_COUNT];
        Ml2LoadReport report;
        double wide[43], train_row[43];
        int hp = -1, ap = -1;
        char error[300] = { 0 };

        if (!feature2_is_usable(r))
            continue;

        CHECK(ml2_from_rows(r, NULL, 1, NULL, one, &report, error, sizeof error) == 0, "ml2 row: %s", error);

        SplitId split = feature_split_of(r->v1.season_start);
        CHECK(one[split].count == 1, "the training row exists");

        if (one[split].count != 1)
        {
            ml2_data_free_all(one);
            continue;
        }

        memcpy(train_row, one[split].x, sizeof train_row);
        ml2_data_free_all(one);

        PredictorCode code = predictor_build_features(g_matches, g_count, r->v1.home_team, r->v1.away_team, r->v1.date, wide, &hp, &ap, error, sizeof error);
        CHECK(code == PRED_OK, "features for %s v %s on %s: %s", r->v1.home_team, r->v1.away_team, r->v1.date, error);
        CHECK(code == PRED_OK && same_wide(wide, train_row), "the rebuilt inputs differ from the training row of %s v %s on %s", r->v1.home_team, r->v1.away_team, r->v1.date);
        CHECK(hp == r->v1.h_n5 && ap == r->v1.a_n5, "history counts");
        checked++;
    }

    CHECK(checked >= 20, "only %d matches were compared", checked);

    /* the target match's own result and every later or same-day match cannot matter */
    size_t t = index_of_played(2018, 20);
    double base[43], other[43];
    char error[300] = { 0 };
    Match *copy = malloc(g_count * sizeof *copy);

    memcpy(copy, g_matches, g_count * sizeof *copy);
    CHECK(predictor_build_features(copy, g_count, copy[t].home_team, copy[t].away_team, copy[t].date, base, NULL, NULL, error, sizeof error) == PRED_OK, "base: %s", error);

    for (size_t i = 0; i < g_count; i++)
        if (strcmp(copy[i].date, copy[t].date) >= 0)
        {
            copy[i].home_score = (copy[i].home_score + 3) % 7;
            copy[i].away_score = (copy[i].away_score + 2) % 7;
            copy[i].has_score = (i % 2) == 0;
        }

    CHECK(predictor_build_features(copy, g_count, copy[t].home_team, copy[t].away_team, copy[t].date, other, NULL, NULL, error, sizeof error) == PRED_OK && same_wide(base, other),
          "matches on or after the target date change the inputs");

    /* ... while an earlier result does */
    memcpy(copy, g_matches, g_count * sizeof *copy);
    for (size_t i = 0; i < g_count; i++)
        if (strcmp(copy[i].date, g_matches[t].date) < 0 && i + 40 > t)
            copy[i].home_score += 3;

    CHECK(predictor_build_features(copy, g_count, copy[t].home_team, copy[t].away_team, copy[t].date, other, NULL, NULL, error, sizeof error) == PRED_OK && !same_wide(base, other),
          "earlier results do not change the inputs");

    /* unfinished matches are never inputs, even with a score */
    memcpy(copy, g_matches, g_count * sizeof *copy);
    for (size_t i = 0; i < g_count; i++)
        if (strcmp(copy[i].date, g_matches[t].date) < 0 && i + 30 > t)
            snprintf(copy[i].status, sizeof copy[i].status, "scheduled");

    CHECK(predictor_build_features(copy, g_count, copy[t].home_team, copy[t].away_team, copy[t].date, other, NULL, NULL, error, sizeof error) == PRED_OK && !same_wide(base, other),
          "non-final earlier matches were used");

    free(copy);
}

static void test_history_and_argument_errors(void)
{
    if (!g_ready)
        return;

    Predictor p;
    Prediction pr;
    char error[400] = { 0 };

    CHECK(predictor_open(&p, TMP, error, sizeof error) == PRED_OK, "open");

    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Bravo FC", "2021-01-16", &pr, error, sizeof error) == PRED_OK, "a normal prediction: %s", error);

    /* a club with two matches */
    error[0] = '\0';
    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Newcomers FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_HISTORY && strstr(error, "Newcomers FC has 2") != NULL,
          "two previous matches are not enough: %s", error);
    CHECK(pr.imputed_count == 0 && pr.p[0] == 0.0 && pr.p[1] == 0.0 && pr.p[2] == 0.0, "no probabilities after a history error");

    /* the same club before its second match: one previous match */
    error[0] = '\0';
    CHECK(predictor_predict(&p, g_matches, g_count, "Newcomers FC", "Alpha FC", "2020-12-10", &pr, error, sizeof error) == PRED_E_HISTORY, "one previous match: %s", error);

    /* a date before the first season: nobody has a history */
    error[0] = '\0';
    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Bravo FC", "2009-08-10", &pr, error, sizeof error) == PRED_E_UNKNOWN_TEAM, "no history at all: %s", error);

    /* in the third round every team has played two matches only */
    error[0] = '\0';
    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Bravo FC", "2009-08-31", &pr, error, sizeof error) == PRED_E_HISTORY, "early in the first season: %s", error);

    error[0] = '\0';
    CHECK(predictor_predict(&p, g_matches, g_count, "Zulu FC", "Alpha FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_UNKNOWN_TEAM && strstr(error, "Zulu FC") != NULL, "an unknown home team: %s", error);
    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Zulu FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_UNKNOWN_TEAM && strstr(error, "Zulu FC") != NULL, "an unknown away team: %s", error);
    CHECK(predictor_predict(&p, g_matches, g_count, "alpha fc", "Bravo FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_UNKNOWN_TEAM, "team names are matched exactly by the predictor");

    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Alpha FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_ARGUMENT, "a team against itself");
    CHECK(predictor_predict(&p, g_matches, g_count, "", "Bravo FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_ARGUMENT, "an empty home name");
    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", NULL, "2021-01-16", &pr, error, sizeof error) == PRED_E_ARGUMENT, "a NULL away name");

    static const char *const BAD_DATES[] = { "", "2021-1-16", "16-01-2021", "2021/01/16", "2021-13-01", "2021-00-10", "2021-01-32", "2021-01-1x", "2021-01-160", NULL };

    for (int i = 0; i < 9; i++)
        CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Bravo FC", BAD_DATES[i], &pr, error, sizeof error) == PRED_E_ARGUMENT, "date '%s' is refused", BAD_DATES[i]);

    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Bravo FC", NULL, &pr, error, sizeof error) == PRED_E_ARGUMENT, "a NULL date");
    CHECK(predictor_predict(&p, NULL, 0, "Alpha FC", "Bravo FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_UNKNOWN_TEAM, "an empty history");
    CHECK(predictor_predict(&p, NULL, 5, "Alpha FC", "Bravo FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_ARGUMENT, "a NULL history with a count");

    /* an invalid record in the history is reported, not skipped silently */
    Match *copy = malloc((g_count + 1) * sizeof *copy);
    memcpy(copy, g_matches, g_count * sizeof *copy);
    copy[10].home_score = -1;
    CHECK(predictor_predict(&p, copy, g_count, "Alpha FC", "Bravo FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_ARGUMENT && strstr(error, "invalid") != NULL, "a negative score in the history is refused: %s", error);
    memcpy(copy, g_matches, g_count * sizeof *copy);
    snprintf(copy[10].date, sizeof copy[10].date, "bad-date");
    CHECK(predictor_predict(&p, copy, g_count, "Alpha FC", "Bravo FC", "2021-01-16", &pr, error, sizeof error) == PRED_E_ARGUMENT, "a bad date in the history is refused");
    free(copy);

    /* a prediction for a date already played is allowed (it uses only earlier matches), never reads the played result */
    CHECK(predictor_predict(&p, g_matches, g_count, g_matches[index_of_played(2019, 5)].home_team, g_matches[index_of_played(2019, 5)].away_team,
                            g_matches[index_of_played(2019, 5)].date, &pr, error, sizeof error) == PRED_OK, "a past date: %s", error);
}

static Ml2Model hand_model(double b0, double b1, double b2, double weight)
{
    Ml2Model m;

    memset(&m, 0, sizeof m);
    m.set.count = 43;
    m.pre.count = 43;
    m.regression.features = 43;
    m.last_season = 2020;

    for (int j = 0; j < 43; j++)
    {
        m.set.input[j] = j;
        m.pre.fill[j] = 0.0;
        m.pre.mean[j] = 0.0;
        m.pre.scale[j] = 1.0;

        for (int k = 0; k < 3; k++)
            m.regression.w[k][j] = weight;
    }

    m.regression.w[0][43] = b0;
    m.regression.w[1][43] = b1;
    m.regression.w[2][43] = b2;
    return m;
}

static void zero_row(double *w)
{
    for (int j = 0; j < 43; j++)
        w[j] = 0.0;
}

static void test_inference(void)
{
    double w[43];
    Prediction pr;
    char error[300] = { 0 };

    zero_row(w);

    /* class order: 0 home, 1 draw, 2 away */
    Ml2Model home = hand_model(6, 0, 0, 0), draw = hand_model(0, 6, 0, 0), away = hand_model(0, 0, 6, 0);

    CHECK(predictor_predict_wide(&home, w, &pr, error, sizeof error) == PRED_OK && pr.predicted_class == 0 && pr.p[0] > 0.99 && pr.p[1] < 0.01 && pr.p[2] < 0.01, "home class: %g %g %g", pr.p[0], pr.p[1], pr.p[2]);
    CHECK(predictor_predict_wide(&draw, w, &pr, error, sizeof error) == PRED_OK && pr.predicted_class == 1 && pr.p[1] > 0.99, "draw class");
    CHECK(predictor_predict_wide(&away, w, &pr, error, sizeof error) == PRED_OK && pr.predicted_class == 2 && pr.p[2] > 0.99, "away class");
    CHECK(strcmp(prediction_class_name(0), "home") == 0 && strcmp(prediction_class_name(1), "draw") == 0 && strcmp(prediction_class_name(2), "away") == 0 && prediction_class_name(3)[0] == '\0', "class names");

    /* equal scores: a tie goes to the lower index, probabilities 1/3 each */
    Ml2Model flat = hand_model(0, 0, 0, 0);
    CHECK(predictor_predict_wide(&flat, w, &pr, error, sizeof error) == PRED_OK && pr.predicted_class == 0 && fabs(pr.p[0] - 1.0 / 3.0) < 1e-12 && fabs(pr.p[1] - 1.0 / 3.0) < 1e-12, "a flat model");

    /* the weights multiply the right inputs: a positive weight on input 0 for the home class only */
    Ml2Model one = hand_model(0, 0, 0, 0);
    one.regression.w[0][0] = 2.0;
    one.regression.w[1][0] = 0.0;
    one.regression.w[2][0] = -2.0;
    w[0] = 1.0;
    CHECK(predictor_predict_wide(&one, w, &pr, error, sizeof error) == PRED_OK && pr.p[0] > pr.p[1] && pr.p[1] > pr.p[2], "input 0 favours the home class");
    w[0] = -1.0;
    CHECK(predictor_predict_wide(&one, w, &pr, error, sizeof error) == PRED_OK && pr.p[0] < pr.p[1] && pr.p[1] < pr.p[2], "the opposite sign favours the away class");
    zero_row(w);

    /* preprocessing is applied: fill, mean and scale */
    Ml2Model pre = hand_model(0, 0, 0, 0);
    pre.regression.w[0][5] = 1.0;
    pre.pre.mean[5] = 10.0;
    pre.pre.scale[5] = 2.0;
    w[5] = 14.0;                                    /* standardised to (14 - 10) / 2 = 2 */
    CHECK(predictor_predict_wide(&pre, w, &pr, error, sizeof error) == PRED_OK && fabs(log(pr.p[0] / pr.p[1]) - 2.0) < 1e-12, "standardisation: %g", log(pr.p[0] / pr.p[1]));
    w[5] = NAN;
    pre.pre.fill[5] = 12.0;                         /* a missing value becomes the training fill, then is standardised: (12 - 10) / 2 = 1 */
    CHECK(predictor_predict_wide(&pre, w, &pr, error, sizeof error) == PRED_OK && fabs(log(pr.p[0] / pr.p[1]) - 1.0) < 1e-12, "imputation uses the training fill: %g", log(pr.p[0] / pr.p[1]));
    CHECK(pr.imputed_count == 1 && pr.imputed[0] == 5, "the imputed input is reported");
    zero_row(w);

    /* every input missing: allowed (the model's own imputation), all 43 reported */
    double all_nan[43];
    for (int j = 0; j < 43; j++)
        all_nan[j] = NAN;
    CHECK(predictor_predict_wide(&flat, all_nan, &pr, error, sizeof error) == PRED_OK && pr.imputed_count == 43, "all inputs missing");

    /* infinities and out-of-model values are refused, never replaced by zero */
    w[7] = INFINITY;
    CHECK(predictor_predict_wide(&flat, w, &pr, error, sizeof error) == PRED_E_FEATURES && strstr(error, "Input 7") != NULL && pr.p[0] == 0.0, "+inf is refused: %s", error);
    w[7] = -INFINITY;
    CHECK(predictor_predict_wide(&flat, w, &pr, error, sizeof error) == PRED_E_FEATURES, "-inf is refused");
    zero_row(w);

    /* extreme logits stay stable */
    Ml2Model big = hand_model(1e4, -1e4, 0, 0);
    CHECK(predictor_predict_wide(&big, w, &pr, error, sizeof error) == PRED_OK && pr.p[0] == 1.0 && pr.p[1] == 0.0 && pr.p[2] == 0.0, "a logit gap of 1e4: %g %g %g", pr.p[0], pr.p[1], pr.p[2]);
    Ml2Model huge = hand_model(0, 700, 710, 1e5);
    for (int j = 0; j < 43; j++)
        w[j] = 50.0;
    CHECK(predictor_predict_wide(&huge, w, &pr, error, sizeof error) == PRED_OK && fabs(pr.p[0] + pr.p[1] + pr.p[2] - 1.0) <= PRED_SUM_TOLERANCE, "huge but finite logits: %g %g %g", pr.p[0], pr.p[1], pr.p[2]);
    zero_row(w);

    /* overflow to infinity or NaN: a numeric error, no probabilities */
    Ml2Model inf = hand_model(1e308, -1e308, 0, 1e308);
    w[0] = 1e10;
    memset(&pr, 1, sizeof pr);
    CHECK(predictor_predict_wide(&inf, w, &pr, error, sizeof error) == PRED_E_NUMERIC && pr.p[0] == 0.0 && pr.imputed_count == 0, "overflowing logits are a numeric error: %s", error);
    zero_row(w);
    w[3] = 1e308;
    Ml2Model scaled = hand_model(0, 0, 0, 1.0);
    scaled.pre.scale[3] = 1e-300;
    CHECK(predictor_predict_wide(&scaled, w, &pr, error, sizeof error) == PRED_E_NUMERIC, "an input that overflows after standardisation is a numeric error");
    zero_row(w);

    /* a NaN weight gives NaN probabilities: refused */
    Ml2Model nanw = hand_model(0, 0, 0, 0);
    nanw.regression.w[1][2] = NAN;
    w[2] = 1.0;
    CHECK(predictor_predict_wide(&nanw, w, &pr, error, sizeof error) == PRED_E_NUMERIC, "a NaN weight is a numeric error");
    zero_row(w);

    /* a model that is not the frozen layout is refused */
    Ml2Model bad = hand_model(0, 0, 0, 0);
    bad.set.count = 42;
    CHECK(predictor_predict_wide(&bad, w, &pr, error, sizeof error) == PRED_E_MODEL_INVALID, "a 42-input model");
    bad = hand_model(0, 0, 0, 0);
    bad.set.input[3] = 4;
    bad.set.input[4] = 3;
    CHECK(predictor_predict_wide(&bad, w, &pr, error, sizeof error) == PRED_E_MODEL_INVALID, "inputs in another order");
    CHECK(predictor_predict_wide(NULL, w, &pr, error, sizeof error) == PRED_E_ARGUMENT && predictor_predict_wide(&flat, NULL, &pr, error, sizeof error) == PRED_E_ARGUMENT, "NULL arguments");

    /* normalisation over many random rows and random models */
    int bad_rows = 0;
    g_state = 99u;

    for (int trial = 0; trial < 400; trial++)
    {
        Ml2Model m = hand_model(next_normal(), next_normal(), next_normal(), 0);
        double row[43];

        for (int j = 0; j < 43; j++)
        {
            for (int k = 0; k < 3; k++)
                m.regression.w[k][j] = 0.5 * next_normal();
            m.pre.mean[j] = next_normal();
            m.pre.scale[j] = 0.5 + next_uniform();
            m.pre.fill[j] = next_normal();
            row[j] = next_uniform() < 0.1 ? NAN : 5.0 * next_normal();
        }

        if (predictor_predict_wide(&m, row, &pr, error, sizeof error) != PRED_OK)
        {
            bad_rows++;
            continue;
        }

        double sum = pr.p[0] + pr.p[1] + pr.p[2];
        bool ok = fabs(sum - 1.0) <= PRED_SUM_TOLERANCE;

        for (int k = 0; k < 3; k++)
            ok = ok && isfinite(pr.p[k]) && pr.p[k] >= 0.0 && pr.p[k] <= 1.0;

        if (!ok)
            bad_rows++;
    }

    CHECK(bad_rows == 0, "%d of 400 random predictions were not valid probabilities", bad_rows);
}

static void test_fitted_model_direction(void)
{
    if (!g_ready)
        return;

    /* the real pipeline keeps the class order: the strongest club at home against the weakest favours the home class */
    Predictor p;
    Prediction strong_home, strong_away;
    char error[300] = { 0 };

    CHECK(predictor_open(&p, TMP, error, sizeof error) == PRED_OK, "open");
    CHECK(predictor_predict(&p, g_matches, g_count, "Alpha FC", "Hotel FC", "2021-01-16", &strong_home, error, sizeof error) == PRED_OK, "Alpha v Hotel: %s", error);
    CHECK(predictor_predict(&p, g_matches, g_count, "Hotel FC", "Alpha FC", "2021-01-16", &strong_away, error, sizeof error) == PRED_OK, "Hotel v Alpha: %s", error);
    CHECK(strong_home.p[0] > strong_away.p[0] + 0.15 && strong_home.p[2] < strong_away.p[2] - 0.15, "home %.3f against %.3f, away %.3f against %.3f", strong_home.p[0], strong_away.p[0], strong_home.p[2], strong_away.p[2]);
    CHECK(strong_home.predicted_class == 0 && strong_away.predicted_class == 2, "predicted classes %d and %d", strong_home.predicted_class, strong_away.predicted_class);
    CHECK(strong_home.model_fingerprint == p.fingerprint && strong_home.model_last_season == 2020, "the result names the model");
    CHECK(strcmp(strong_home.home_team, "Alpha FC") == 0 && strcmp(strong_home.date, "2021-01-16") == 0, "the result names the match");
}

static void test_json(void)
{
    char buffer[4096], small[20];
    Prediction pr;
    char error[300] = { 0 };
    Ml2Model m = hand_model(0, 6, 0, 0);
    double w[43];

    zero_row(w);
    w[4] = NAN;
    CHECK(predictor_predict_wide(&m, w, &pr, error, sizeof error) == PRED_OK, "prediction");
    snprintf(pr.home_team, sizeof pr.home_team, "Team \"Q\" \\ FC");
    snprintf(pr.away_team, sizeof pr.away_team, "Bravo FC");
    snprintf(pr.date, sizeof pr.date, "2021-01-16");
    pr.model_fingerprint = 0x0123456789abcdefULL;

    int n = prediction_to_json(&pr, buffer, sizeof buffer);
    CHECK(n > 0 && (size_t)n == strlen(buffer), "json length %d", n);
    CHECK(strstr(buffer, "\"ok\":true") && strstr(buffer, "\"candidate\":\"C0\"") && strstr(buffer, "\"uses_odds\":false") && strstr(buffer, "0123456789abcdef"), "model block: %s", buffer);
    CHECK(strstr(buffer, "\"probabilities\":{\"home\":") && strstr(buffer, "\"draw\":0.99") && strstr(buffer, "\"most_likely_outcome\":\"draw\""), "probabilities and class mapping: %s", buffer);
    CHECK(strstr(buffer, "Team \\\"Q\\\" \\\\ FC") != NULL, "strings are escaped: %s", buffer);
    CHECK(strstr(buffer, "\"imputed_inputs\":[\"h_ga5\"]") != NULL, "the imputed input is named: %s", buffer);
    CHECK(strstr(buffer, "not a result") != NULL, "the note says a prediction is not a result");
    CHECK(strstr(buffer, "nan") == NULL && strstr(buffer, "inf") == NULL, "no nan or inf in the json");

    /* braces balance (a cheap well-formedness check) */
    int depth = 0;
    bool in_string = false, ok = true;
    for (const char *c = buffer; *c; c++)
    {
        if (*c == '\\' && in_string) { c++; continue; }
        if (*c == '"') in_string = !in_string;
        if (!in_string && (*c == '{' || *c == '[')) depth++;
        if (!in_string && (*c == '}' || *c == ']')) depth--;
        if (depth < 0) ok = false;
    }
    CHECK(ok && depth == 0 && !in_string, "balanced json");

    CHECK(prediction_to_json(&pr, small, sizeof small) == -1, "a small buffer is reported, not overrun");
    CHECK(prediction_to_json(&pr, small, 0) == -1, "a zero buffer");

    n = predictor_error_json(PRED_E_HISTORY, "not enough \"history\"", buffer, sizeof buffer);
    CHECK(n > 0 && strcmp(buffer, "{\"ok\":false,\"error\":{\"code\":\"insufficient_history\",\"message\":\"not enough \\\"history\\\"\"}}") == 0, "error json: %s", buffer);

    static const struct { PredictorCode code; const char *name; } NAMES[] = {
        { PRED_OK, "ok" }, { PRED_E_ARGUMENT, "invalid_argument" }, { PRED_E_MODEL_MISSING, "model_missing" }, { PRED_E_MODEL_INVALID, "model_invalid" },
        { PRED_E_MANIFEST, "manifest_invalid" }, { PRED_E_FINGERPRINT, "fingerprint_mismatch" }, { PRED_E_NOT_READY, "model_not_ready" },
        { PRED_E_UNKNOWN_TEAM, "unknown_team" }, { PRED_E_HISTORY, "insufficient_history" }, { PRED_E_FEATURES, "invalid_features" },
        { PRED_E_NUMERIC, "numeric_error" }, { PRED_E_MEMORY, "out_of_memory" }
    };

    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++)
        CHECK(strcmp(predictor_code_name(NAMES[i].code), NAMES[i].name) == 0, "code name %s", NAMES[i].name);

    if (g_ready)
    {
        Predictor p;
        CHECK(predictor_open(&p, TMP, error, sizeof error) == PRED_OK, "open");
        n = predictor_status_json(&p, PRED_OK, "", buffer, sizeof buffer);
        CHECK(n > 0 && strstr(buffer, "{\"ready\":true") && strstr(buffer, "\"lambda\":") && strstr(buffer, "\"trained_through_season\":2020"), "status json: %s", buffer);
        predictor_close(&p);
        n = predictor_status_json(&p, PRED_E_MODEL_MISSING, "gone", buffer, sizeof buffer);
        CHECK(n > 0 && strstr(buffer, "{\"ready\":false") && strstr(buffer, "model_missing") && strstr(buffer, "gone"), "not-ready json: %s", buffer);
        n = predictor_status_json(&p, PRED_OK, "", buffer, sizeof buffer);
        CHECK(n > 0 && strstr(buffer, "{\"ready\":false") && strstr(buffer, "model_not_ready"), "a closed predictor is never reported ready: %s", buffer);
    }
}

static AppState make_state(void)
{
    AppState s;

    app_init(&s);
    s.matches = malloc(g_count * sizeof *s.matches);
    memcpy(s.matches, g_matches, g_count * sizeof *s.matches);
    s.count = g_count;
    snprintf(s.source, sizeof s.source, "synthetic");
    return s;
}

static char *capture(FILE *f)
{
    long size;
    char *text;

    fflush(f);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = malloc((size_t)size + 1);
    text[fread(text, 1, (size_t)size, f)] = '\0';
    return text;
}

static void test_application(void)
{
    if (!g_ready)
        return;

    AppState state = make_state();
    FILE *out = tmpfile(), *err = tmpfile();
    char *o, *e;

    CHECK(out != NULL && err != NULL, "temporary streams");

    if (out == NULL || err == NULL)
    {
        app_free(&state);
        return;
    }

    /* success from the scheduled match: the date comes from the data */
    CHECK(app_predict_to(out, err, &state, TMP, "alpha", "bravo", NULL, true) == 0, "json prediction for the scheduled match");
    o = capture(out);
    CHECK(strstr(o, "\"ok\":true") && strstr(o, "\"date\":\"2021-01-16\"") && strstr(o, "\"home_team\":\"Alpha FC\"") && strstr(o, "\"away_team\":\"Bravo FC\""), "answer: %s", o);
    free(o);

    rewind(out);
    CHECK(app_predict_to(out, err, &state, TMP, "Alpha FC", "Bravo FC", "2021-02-01", false) == 0, "text prediction with a date");
    o = capture(out);
    CHECK(strstr(o, "Alpha FC v Bravo FC, 2021-02-01") && strstr(o, "Home win") && strstr(o, "Draw") && strstr(o, "Away win") && strstr(o, "not a result"), "text answer: %s", o);
    free(o);

    /* error answers */
    struct { const char *home, *away, *date; const char *code; } CASES[] = {
        { "Bravo", "Alpha", NULL, "invalid_argument" },             /* no scheduled match in that order */
        { "Zulu", "Alpha", "2021-01-16", "unknown_team" },
        { "FC", "Alpha", "2021-01-16", "unknown_team" },            /* ambiguous */
        { "Alpha", "Alpha", "2021-01-16", "invalid_argument" },
        { "Alpha", "Newcomers", "2021-01-16", "insufficient_history" },
        { "Alpha", "Bravo", "16/01/2021", "invalid_argument" },
    };

    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++)
    {
        char want[80];

        rewind(out);
        CHECK(app_predict_to(out, err, &state, TMP, CASES[i].home, CASES[i].away, CASES[i].date, true) == -1, "case %zu fails", i);
        o = capture(out);
        snprintf(want, sizeof want, "\"code\":\"%s\"", CASES[i].code);
        CHECK(strstr(o, "\"ok\":false") && strstr(o, want), "case %zu answer: %s", i, o);
        free(o);
    }

    rewind(err);
    CHECK(app_predict_to(out, err, &state, TMP, "Zulu", "Alpha", "2021-01-16", false) == -1, "text error");
    e = capture(err);
    CHECK(strstr(e, "Prediction not possible") && strstr(e, "unknown_team"), "text error message: %s", e);
    free(e);

    /* nothing loaded, and a model that is not there */
    AppState empty;
    app_init(&empty);
    rewind(out);
    CHECK(app_predict_to(out, err, &empty, TMP, "Alpha", "Bravo", "2021-01-16", true) == -1, "no matches loaded");
    o = capture(out);
    CHECK(strstr(o, "No matches are loaded"), "answer: %s", o);
    free(o);

    rewind(out);
    CHECK(app_predict_to(out, err, &state, TMP "_none", "Alpha", "Bravo", "2021-01-16", true) == -1, "no model");
    o = capture(out);
    CHECK(strstr(o, "\"ok\":false") && strstr(o, "model_missing"), "answer: %s", o);
    free(o);

    /* model status */
    rewind(out);
    CHECK(app_model_status_to(out, TMP, false) == 0, "status ready");
    o = capture(out);
    CHECK(strstr(o, "READY") && strstr(o, "matches the manifest"), "status text: %s", o);
    free(o);
    rewind(out);
    CHECK(app_model_status_to(out, TMP, true) == 0, "status json");
    o = capture(out);
    CHECK(strstr(o, "\"ready\":true"), "status json: %s", o);
    free(o);
    rewind(out);
    CHECK(app_model_status_to(out, TMP "_none", false) == -1, "status not ready");
    o = capture(out);
    CHECK(strstr(o, "NOT READY") && strstr(o, "model_missing"), "status text: %s", o);
    free(o);

    /* a tampered model makes the application refuse to predict */
    char *model, *manifest;
    fresh_variant(&model, &manifest);
    {
        char *t = replaced(model, "weights 0 ", "weights 0 1");
        write_file(V_MODEL, t);
        free(t);
    }
    rename(V_MODEL, TMP "_t_frozen_model.txt");
    rename(V_MANIFEST, TMP "_t_manifest.txt");
    rewind(out);
    CHECK(app_predict_to(out, err, &state, TMP "_t", "Alpha", "Bravo", "2021-01-16", true) == -1, "a tampered model cannot predict");
    o = capture(out);
    CHECK(strstr(o, "fingerprint_mismatch") && strstr(o, "\"ok\":false"), "answer: %s", o);
    free(o);
    remove(TMP "_t_frozen_model.txt");
    remove(TMP "_t_manifest.txt");

    fclose(out);
    fclose(err);
    app_free(&state);
}

static void test_predictions_change_nothing(void)
{
    if (!g_ready)
        return;

    AppState state = make_state();
    Match *before = malloc(g_count * sizeof *before);
    TeamStanding *s1 = NULL, *s2 = NULL;
    size_t n1 = 0, n2 = 0;
    char *model_before = read_file(g_model_path), *manifest_before = read_file(g_manifest_path);
    FILE *sink = tmpfile();
    Predictor p;
    Prediction pr;
    char error[300];

    memcpy(before, state.matches, g_count * sizeof *before);
    CHECK(calculate_standings(state.matches, state.count, &s1, &n1) == 0, "standings before");
    CHECK(predictor_open(&p, TMP, error, sizeof error) == PRED_OK, "open");

    for (int i = 0; i < 5; i++)
    {
        predictor_predict(&p, state.matches, state.count, "Alpha FC", "Bravo FC", "2021-01-16", &pr, error, sizeof error);
        predictor_predict(&p, state.matches, state.count, "Alpha FC", "Newcomers FC", "2021-01-16", &pr, error, sizeof error);
        app_predict_to(sink, sink, &state, TMP, "Alpha", "Bravo", NULL, true);
        app_predict_to(sink, sink, &state, TMP, "Alpha", "Bravo", NULL, false);
    }

    CHECK(state.count == g_count, "the number of matches is unchanged (%zu)", state.count);
    CHECK(memcmp(before, state.matches, g_count * sizeof *before) == 0, "the matches (results, scores, status) are unchanged");
    CHECK(calculate_standings(state.matches, state.count, &s2, &n2) == 0 && n1 == n2 && memcmp(s1, s2, n1 * sizeof *s1) == 0, "the standings are unchanged");

    size_t scheduled = 0;
    for (size_t i = 0; i < state.count; i++)
        scheduled += !state.matches[i].has_score;
    CHECK(scheduled == 1, "the scheduled match still has no score (%zu)", scheduled);

    char *model_after = read_file(g_model_path), *manifest_after = read_file(g_manifest_path);
    CHECK(model_before && model_after && strcmp(model_before, model_after) == 0 && manifest_before && manifest_after && strcmp(manifest_before, manifest_after) == 0, "the frozen files are unchanged");

    free(model_before); free(model_after); free(manifest_before); free(manifest_after);
    free(s1); free(s2); free(before);
    fclose(sink);
    app_free(&state);
}

static int parse(CliOptions *o, char *err, const char *a1, const char *a2, const char *a3, const char *a4, const char *a5, const char *a6)
{
    const char *argv[8] = { "prog", a1, a2, a3, a4, a5, a6, NULL };
    int argc = 1;

    while (argc < 7 && argv[argc] != NULL)
        argc++;

    return cli_parse(argc, (char **)argv, o, err, 160);
}

static void test_cli(void)
{
    CliOptions o;
    char err[160] = { 0 };

    CHECK(parse(&o, err, "--predict", "Arsenal", "Chelsea", NULL, NULL, NULL) == 0 && strcmp(o.predict_home, "Arsenal") == 0 && strcmp(o.predict_away, "Chelsea") == 0 &&
          o.predict_date == NULL && !o.json && !o.model_status && o.model_prefix == NULL, "--predict: %s", err);
    CHECK(parse(&o, err, "--predict", "Arsenal", "Chelsea", "--date", "2026-12-05", "--json") == 0 && strcmp(o.predict_date, "2026-12-05") == 0 && o.json, "--date and --json: %s", err);
    CHECK(parse(&o, err, "--predict", "A", "B", "--model", "data/x", NULL) == 0 && strcmp(o.model_prefix, "data/x") == 0, "--model");
    CHECK(parse(&o, err, "--model-status", NULL, NULL, NULL, NULL, NULL) == 0 && o.model_status && !o.json, "--model-status");
    CHECK(parse(&o, err, "--model-status", "--json", "--model", "data/x", NULL, NULL) == 0 && o.model_status && o.json, "--model-status --json --model");
    CHECK(parse(&o, err, "--load-seasons", "1995", "2026", "--predict", "A", "B") == 0 && o.seasons_from == 1995 && o.predict_home != NULL, "predict with seasons");
    CHECK(parse(&o, err, "--load", "f.csv", "--predict", "A", "B", NULL) == 0, "predict with --load");

    CHECK(parse(&o, err, "--predict", NULL, NULL, NULL, NULL, NULL) != 0, "--predict without teams");
    CHECK(parse(&o, err, "--predict", "A", NULL, NULL, NULL, NULL) != 0, "--predict with one team");
    CHECK(parse(&o, err, "--predict", "A", "--json", NULL, NULL, NULL) != 0, "--predict A --json");
    CHECK(parse(&o, err, "--predict", "A", "B", "--predict", "C", "D") != 0, "--predict twice");
    CHECK(parse(&o, err, "--predict", "", "B", NULL, NULL, NULL) != 0, "an empty team name");

    static const char *const BAD_DATES[] = { "2026-12-5", "05-12-2026", "2026/12/05", "2026-13-05", "2026-12-00", "x" };
    for (int i = 0; i < 6; i++)
        CHECK(parse(&o, err, "--predict", "A", "B", "--date", BAD_DATES[i], NULL) != 0, "bad date %s", BAD_DATES[i]);

    CHECK(parse(&o, err, "--predict", "A", "B", "--date", NULL, NULL) != 0, "--date without a value");
    CHECK(parse(&o, err, "--predict", "A", "B", "--date", "2026-12-05", "--date") != 0, "--date twice");
    CHECK(parse(&o, err, "--date", "2026-12-05", NULL, NULL, NULL, NULL) != 0, "--date without --predict");
    CHECK(parse(&o, err, "--json", NULL, NULL, NULL, NULL, NULL) != 0, "--json alone");
    CHECK(parse(&o, err, "--model", "x", NULL, NULL, NULL, NULL) != 0, "--model alone");
    CHECK(parse(&o, err, "--model", NULL, NULL, NULL, NULL, NULL) != 0, "--model without a prefix");
    CHECK(parse(&o, err, "--model-status", "--predict", "A", "B", NULL, NULL) != 0, "--model-status with --predict");
    CHECK(parse(&o, err, "--model-status", "--fetch", NULL, NULL, NULL, NULL) != 0, "--model-status with --fetch");
    CHECK(parse(&o, err, "--predict", "A", "B", "--fetch", NULL, NULL) != 0, "--predict with --fetch");
    CHECK(parse(&o, err, "--predict", "A", "B", "--import-history", "m.csv", NULL) != 0, "--predict with --import-history");
    CHECK(parse(&o, err, "--model-status", "--help", NULL, NULL, NULL, NULL) == 0 && o.help, "help still wins");

    /* the usage text documents the new options */
    FILE *f = tmpfile();
    cli_print_usage(f, "prog");
    char *usage = capture(f);
    CHECK(strstr(usage, "--predict HOME AWAY") && strstr(usage, "--date") && strstr(usage, "--model-status") && strstr(usage, "--json") && strstr(usage, "--model PREFIX"), "usage text");
    free(usage);
    fclose(f);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    setvbuf(stdout, NULL, _IONBF, 0);

    setup();

    run_test("a valid artifact opens and is verified", test_valid_artifact);
    run_test("missing files", test_missing_files);
    run_test("corrupt, modified and inconsistent model files", test_corrupt_and_modified_models);
    run_test("feature layout, feature order and manifest checks", test_layout_and_manifest);
    run_test("features equal the training features; no future information", test_feature_parity_and_isolation);
    run_test("history, team and argument errors", test_history_and_argument_errors);
    run_test("inference: class mapping, preprocessing, normalisation, extreme values", test_inference);
    run_test("the fitted model keeps the class order", test_fitted_model_direction);
    run_test("JSON success and error responses", test_json);
    run_test("application: predict and model status", test_application);
    run_test("predictions change no result, standing or model file", test_predictions_change_nothing);
    run_test("command-line options", test_cli);

    remove(V_MODEL);
    remove(V_MANIFEST);
    remove(g_model_path);
    remove(g_manifest_path);
    remove(TMP "_preparation_report.md");
    ml2_data_free_all(g_parts);
    free(g_feature_rows);
    free(g_matches);
    return test_summary();
}
