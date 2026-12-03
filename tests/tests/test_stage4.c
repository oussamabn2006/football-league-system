/*
 * Tests for Stage 4 (stage4.c): the rolling-origin comparison of six odds-free candidates.
 *
 * The study is run on synthetic data (no real data, no test split). One dataset has no
 * special structure; a second one ("regime") reverses the relation between the inputs and
 * the result before 2004, so that a later training window is known to help and the
 * adoption path of the decision rules is exercised. Every reported number is recomputed
 * here with deliberately naive code (own bootstrap, own log loss, own fold bookkeeping).
 *
 * Usage:   test_stage4
 * The real-data anchor (C0 against the recorded Stage 3 log loss 0.973310) is checked by
 * stage4_tool, not here.
 */

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stage4.h"
#include "test_util.h"

#define FIRST_SEASON 1996
#define LAST_TRAIN 2015
#define LAST_VAL 2020
#define TMP_PREFIX "test_tmp_stage4"

_Static_assert(ML2_WIDE == 46, "the ML2 row width is part of the Stage 4 design");
_Static_assert(S4_SQ_FIRST == ML2_WIDE, "SQ is appended right after the original inputs");
_Static_assert(S4_WIDE == S4_SQ_FIRST + S4_SQ_COUNT, "master width");
_Static_assert(S4_WIDE <= LOGREG_MAX_FEATURES, "master width fits the model capacity");
_Static_assert(S4_MAX_INPUTS <= ML2_WIDE, "a packed candidate fits an ML2 row");

/* ---- synthetic data ---- */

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

static int g_day_counter;

static void add_row(Ml2Data *d, int season, int index_in_season, bool regime)
{
    double w[ML2_WIDE];

    for (int i = 0; i < ML2_WIDE; i++)
        w[i] = next_normal();

    for (int i = 28; i <= 33; i++)
        w[i] = fabs(w[i]);

    if (index_in_season % 11 == 0)
        w[30] = NAN;                                    /* some missing values */

    w[43] = w[44] = w[45] = NAN;                        /* Stage 4 never has odds */

    double sign = (regime && season < 2004) ? -1.0 : 1.0;
    double lh = sign * (1.2 * w[0] + 0.8 * w[22]) + 0.3, ld = 0.0, la = -sign * (1.2 * w[0] + 0.8 * w[22]);
    double eh = exp(lh), ed = exp(ld), ea = exp(la), s = eh + ed + ea;
    double u = next_uniform();
    int cls = u < eh / s ? 0 : (u < (eh + ed) / s ? 1 : 2);

    if (index_in_season % 3 == 0)
        g_day_counter++;

    ml2_data_append(d, w, cls, season, season * 400 + g_day_counter % 300, false);
}

static void make_parts(Ml2Data parts[SPLIT_COUNT], unsigned seed, int per_season, bool regime)
{
    memset(parts, 0, SPLIT_COUNT * sizeof *parts);
    g_state = seed;
    g_day_counter = 0;

    for (int s = FIRST_SEASON; s <= LAST_VAL; s++)
        for (int i = 0; i < per_season; i++)
            add_row(&parts[s <= LAST_TRAIN ? SPLIT_TRAIN : SPLIT_VALIDATION], s, i, regime);
}

static double g_grid[2] = { 0.01, 0.1 };
static Ml2PipelineOptions g_pipeline;

static S4Options test_options(bool primary_only)
{
    S4Options o = s4_default_options();

    g_pipeline = ml2_default_pipeline_options();
    g_pipeline.lambdas = g_grid;
    g_pipeline.lambda_count = 2;
    g_pipeline.training.max_iterations = 120;
    o.pipeline = &g_pipeline;
    o.resamples = 200;          /* the real run uses 10,000 */
    o.primary_only = primary_only;
    return o;
}

static char g_error[512];
static S4Rows g_rows, g_regime_rows;
static S4Study g_study, g_regime_study, g_regime_primary;
static bool g_ready;

static size_t count_rows(const S4Rows *r, int lo, int hi)
{
    size_t n = 0;

    for (size_t i = 0; i < r->count; i++)
        n += r->season[i] >= lo && r->season[i] <= hi;

    return n;
}

static void copy_rows(S4Rows *to, const S4Rows *from)
{
    memset(to, 0, sizeof *to);

    for (size_t i = 0; i < from->count; i++)
        s4_rows_append(to, from->x + i * S4_WIDE, from->y[i], from->season[i], from->day[i]);
}

/* ---- naive helpers ---- */

static double naive_loss(const double *p, int y)
{
    double v = p[y];
    if (v < 1e-15)
        v = 1e-15;
    return -log(v);
}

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
    text = malloc((size_t)size + 1);

    if (text != NULL)
    {
        size_t got = fread(text, 1, (size_t)size, f);
        text[got] = '\0';
    }

    fclose(f);
    return text;
}

static size_t count_lines(const char *text)
{
    size_t n = 0;

    for (; *text; text++)
        n += *text == '\n';

    return n;
}

static bool has_line(const char *text, const char *line)
{
    size_t length = strlen(line);
    const char *p = text;

    while ((p = strstr(p, line)) != NULL)
    {
        if ((p == text || p[-1] == '\n') &&
            (p[length] == '\n' || (p[length] == '\r' && p[length + 1] == '\n')))
            return true;

        p++;
    }

    return false;
}

/* a token made of [A-Za-z0-9.+-] that is nan / inf (any sign) */
static bool has_nonfinite(const char *text)
{
    const char *p = text;

    while (*p)
    {
        char token[16];
        size_t len = 0;

        while (*p && (isalnum((unsigned char)*p) || *p == '.' || *p == '+' || *p == '-' || *p == '_'))
        {
            if (len < sizeof token - 1)
                token[len++] = (char)tolower((unsigned char)*p);
            p++;
        }

        token[len] = '\0';

        if (strcmp(token, "nan") == 0 || strcmp(token, "-nan") == 0 || strcmp(token, "inf") == 0 || strcmp(token, "-inf") == 0)
            return true;

        if (len == 0)
            p++;
    }

    return false;
}

/* ================================================================== */

static void test_definitions(void)
{
    static const int C0[43] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33,
                                34, 35, 36, 37, 38, 39, 40, 41, 42 };
    static const int C1[28] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 28, 29, 30, 31, 32, 33 };
    static const int C2[28] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 46, 47, 48, 49, 50, 51 };
    static const int C3[34] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 28, 29, 30, 31, 32, 33, 46, 47, 48, 49, 50, 51 };
    static const int *const EXPECT[S4_CANDIDATES] = { C0, C1, C2, C3, C0, C0 };
    static const int COUNT[S4_CANDIDATES] = { 43, 28, 28, 34, 43, 43 };
    static const int FIRST[S4_CANDIDATES] = { 1992, 1992, 1992, 1992, 2000, 2004 };
    static const char *const ID[S4_CANDIDATES] = { "C0", "C1", "C2", "C3", "C4a", "C4b" };

    for (int c = 0; c < S4_CANDIDATES; c++)
    {
        const S4Candidate *k = s4_candidate(c);

        CHECK(k != NULL, "candidate %d exists", c);
        if (k == NULL)
            continue;

        CHECK(strcmp(k->id, ID[c]) == 0, "candidate %d id %s", c, k->id);
        CHECK(k->count == COUNT[c], "%s has %d inputs, expected %d", k->id, k->count, COUNT[c]);
        CHECK(k->first_season == FIRST[c], "%s first season %d", k->id, k->first_season);
        CHECK(k->count <= LOGREG_MAX_FEATURES && k->count <= ML2_WIDE, "%s fits the capacity", k->id);

        for (int j = 0; j < COUNT[c] && j < k->count; j++)
            CHECK(k->input[j] == EXPECT[c][j], "%s input %d is %d, expected %d", k->id, j, k->input[j], EXPECT[c][j]);

        CHECK(k->description != NULL && k->description[0] != '\0', "%s has a description", k->id);
    }

    CHECK(s4_candidate(-1) == NULL && s4_candidate(S4_CANDIDATES) == NULL, "out-of-range candidates are NULL");

    /* the original odds-free layout is untouched, the market inputs are never used */
    for (int c = 0; c < S4_CANDIDATES; c++)
        for (int j = 0; j < s4_candidate(c)->count; j++)
        {
            int in = s4_candidate(c)->input[j];
            CHECK(!(in >= 43 && in <= 45), "%s uses market input %d", s4_candidate(c)->id, in);
        }

    /* C0, C4a, C4b are the same 43 inputs, only the window differs */
    for (int j = 0; j < 43; j++)
        CHECK(s4_candidate(4)->input[j] == s4_candidate(0)->input[j] && s4_candidate(5)->input[j] == s4_candidate(0)->input[j], "C4a/C4b input %d", j);

    CHECK(strcmp(s4_input_name(0), ml2_input_name(0)) == 0, "name of input 0");
    CHECK(strcmp(s4_input_name(28), ml2_input_name(28)) == 0 && strcmp(s4_input_name(28), "gap_pts5") == 0, "name of input 28: %s", s4_input_name(28));
    CHECK(strcmp(s4_input_name(45), ml2_input_name(45)) == 0, "name of input 45");
    CHECK(strcmp(s4_input_name(46), "sq_gap_pts5") == 0, "name of input 46: %s", s4_input_name(46));
    CHECK(strcmp(s4_input_name(51), "sq_gap_gd20") == 0, "name of input 51: %s", s4_input_name(51));
    CHECK(strcmp(s4_input_name(52), "") == 0 && strcmp(s4_input_name(-1), "") == 0, "out-of-range names are empty");

    /* pairs: A minus B, the first five primary against C0, the last two informational */
    static const int PA[S4_PAIRS] = { 1, 2, 3, 4, 5, 3, 3 }, PB[S4_PAIRS] = { 0, 0, 0, 0, 0, 1, 2 };

    for (int p = 0; p < S4_PAIRS; p++)
    {
        const S4PairDef *d = s4_pair(p);

        CHECK(d != NULL && d->a == PA[p] && d->b == PB[p], "pair %d definition", p + 1);
        CHECK(d != NULL && d->role == (p < 5 ? S4_ROLE_PRIMARY : S4_ROLE_INFO), "pair %d role", p + 1);
    }

    CHECK(s4_pair(-1) == NULL && s4_pair(S4_PAIRS) == NULL, "out-of-range pairs are NULL");
}

static void test_folds(void)
{
    S4Fold f;

    CHECK(s4_fold(2011, 1992, &f) == 0, "2011 from 1992");
    CHECK(f.eval_season == 2011 && f.outer_first == 1992 && f.outer_last == 2010 && f.inner_first == 1992 && f.inner_last == 2008 &&
          f.val_first == 2009 && f.val_last == 2010, "fold 2011: outer %d-%d inner %d-%d validation %d-%d", f.outer_first, f.outer_last, f.inner_first, f.inner_last, f.val_first, f.val_last);

    CHECK(s4_fold(2015, 1992, &f) == 0 && f.outer_last == 2014 && f.inner_last == 2012 && f.val_first == 2013 && f.val_last == 2014, "fold 2015");
    CHECK(s4_fold(2016, 2000, &f) == 0 && f.outer_first == 2000 && f.inner_first == 2000 && f.inner_last == 2013 && f.val_first == 2014 && f.val_last == 2015, "fold 2016 from 2000");
    CHECK(s4_fold(2020, 2004, &f) == 0 && f.outer_last == 2019 && f.inner_last == 2017 && f.val_first == 2018 && f.val_last == 2019, "fold 2020 from 2004");

    /* the evaluated season is never inside the training data, the validation seasons follow the inner train */
    for (int s = 2011; s <= 2020; s++)
        for (int first = 1992; first <= 2004; first += 4)
        {
            CHECK(s4_fold(s, first, &f) == 0, "fold %d from %d", s, first);
            CHECK(f.outer_last < s && f.val_last < s && f.inner_last + 1 == f.val_first && f.val_last + 1 == s && f.val_last - f.val_first == 1,
                  "fold %d from %d is not chronological", s, first);
        }

    CHECK(s4_fold(1994, 1992, &f) == -1, "an empty inner train is refused");
    CHECK(s4_fold(1995, 1992, &f) == 0, "the smallest allowed fold");
    CHECK(s4_fold(2006, 2004, &f) == -1 && s4_fold(2007, 2004, &f) == 0, "C4b boundary");
}

static void test_squares_and_rows(void)
{
    double wide[ML2_WIDE], sq[S4_SQ_COUNT];

    for (int i = 0; i < ML2_WIDE; i++)
        wide[i] = 0.5 + i;

    wide[30] = NAN;
    wide[33] = -2.0;
    s4_squares(wide, sq);

    for (int k = 0; k < S4_SQ_COUNT; k++)
    {
        if (k == 2)
            CHECK(isnan(sq[k]), "a missing GAP value gives a missing square");
        else
            CHECK(sq[k] == wide[28 + k] * wide[28 + k], "square %d is %g", k, sq[k]);
    }

    CHECK(sq[5] == 4.0, "(-2)^2");

    CHECK(g_ready, "the synthetic study could not be prepared: %s", g_error);

    if (!g_ready)
        return;

    Ml2Data parts[SPLIT_COUNT];
    make_parts(parts, 4242u, 50, false);

    CHECK(g_rows.count == parts[SPLIT_TRAIN].count + parts[SPLIT_VALIDATION].count, "row count %zu", g_rows.count);

    size_t k = 0;
    for (int s = SPLIT_TRAIN; s <= SPLIT_VALIDATION; s++)
        for (size_t i = 0; i < parts[s].count; i++, k++)
        {
            const double *m = g_rows.x + k * S4_WIDE, *o = parts[s].x + i * ML2_WIDE;
            bool same = g_rows.y[k] == parts[s].y[i] && g_rows.season[k] == parts[s].season[i] && g_rows.day[k] == parts[s].day[i];

            for (int j = 0; j < ML2_WIDE; j++)
                same = same && ((isnan(o[j]) && isnan(m[j])) || o[j] == m[j]);             /* inputs 0..45 never changed */

            for (int q = 0; q < S4_SQ_COUNT; q++)
                same = same && ((isnan(o[28 + q]) && isnan(m[46 + q])) || m[46 + q] == o[28 + q] * o[28 + q]);

            if (!same)
            {
                CHECK(false, "master row %zu differs from the ML2 row", k);
                break;
            }
        }

    ml2_data_free_all(parts);

    /* refusals */
    Ml2Data bad[SPLIT_COUNT] = { 0 };
    S4Rows r;
    double w[ML2_WIDE];
    char error[300] = { 0 };

    for (int j = 0; j < ML2_WIDE; j++)
        w[j] = 1.0;

    ml2_data_append(&bad[SPLIT_TRAIN], w, 0, 2010, 1, false);
    ml2_data_append(&bad[SPLIT_VALIDATION], w, 1, 2020, 2, false);
    CHECK(s4_rows_from_ml2(&r, bad, error, sizeof error) == 0 && r.count == 2, "season 2020 is allowed");
    s4_rows_free(&r);

    ml2_data_append(&bad[SPLIT_TEST], w, 2, 2021, 3, false);
    CHECK(s4_rows_from_ml2(&r, bad, error, sizeof error) == -1 && strstr(error, "Test rows") != NULL, "test rows in memory are refused: %s", error);
    CHECK(r.count == 0 && r.x == NULL, "nothing is kept after a refusal");
    ml2_data_free_all(bad);

    memset(bad, 0, sizeof bad);
    ml2_data_append(&bad[SPLIT_TRAIN], w, 0, 2010, 1, false);
    ml2_data_append(&bad[SPLIT_VALIDATION], w, 1, 2021, 2, false);
    error[0] = '\0';
    CHECK(s4_rows_from_ml2(&r, bad, error, sizeof error) == -1 && strstr(error, "2021") != NULL, "a season after 2020 is refused: %s", error);
    CHECK(r.count == 0, "nothing is kept after the season refusal");
    ml2_data_free_all(bad);
}

/* ---- a direct ML2 run to compare against (independent of the packing code) ---- */

static void gather(int id, const double *m, double *w)
{
    for (int j = 0; j < ML2_WIDE; j++)
        w[j] = NAN;

    switch (id)
    {
        case 0:                                         /* the original 43 */
            for (int j = 0; j < 43; j++)
                w[j] = m[j];
            break;
        case 1:                                         /* V1 + GAP */
            for (int j = 0; j < 22; j++)
                w[j] = m[j];
            for (int k = 0; k < 6; k++)
                w[22 + k] = m[28 + k];
            break;
        case 2:                                         /* V1 + SQ, the squares computed here */
            for (int j = 0; j < 22; j++)
                w[j] = m[j];
            for (int k = 0; k < 6; k++)
                w[22 + k] = m[28 + k] * m[28 + k];
            break;
        default:                                        /* V1 + GAP + SQ */
            for (int j = 0; j < 22; j++)
                w[j] = m[j];
            for (int k = 0; k < 6; k++)
            {
                w[22 + k] = m[28 + k];
                w[28 + k] = m[28 + k] * m[28 + k];
            }
            break;
    }
}

static int direct_run(const S4Rows *rows, int id, int first, int S, Ml2Experiment *e)
{
    static const int COUNT[4] = { 43, 28, 28, 34 };
    Ml2Data parts[SPLIT_COUNT];
    Ml2FeatureSet set;
    Ml2PipelineOptions o = g_pipeline;
    char error[300];
    int rc;

    memset(parts, 0, sizeof parts);
    memset(&set, 0, sizeof set);
    set.count = COUNT[id];
    for (int j = 0; j < set.count; j++)
        set.input[j] = j;

    for (size_t i = 0; i < rows->count; i++)
    {
        double w[ML2_WIDE];
        int s = rows->season[i], part = -1;

        if (s >= first && s <= S - 3)
            part = SPLIT_TRAIN;
        else if (s == S - 2 || s == S - 1)
            part = SPLIT_VALIDATION;
        else if (s == S)
            part = SPLIT_TEST;

        if (part < 0)
            continue;

        gather(id, rows->x + i * S4_WIDE, w);
        ml2_data_append(&parts[part], w, rows->y[i], s, rows->day[i], false);
    }

    o.selection_last_season = S - 1;
    rc = ml2_run_experiment(parts, &set, true, &o, e, error, sizeof error);
    ml2_data_free_all(parts);
    return rc;
}

static int fold_run(const S4Rows *r, int cand, int S, S4FoldResult *out)
{
    char error[300];
    return s4_run_fold(r, s4_candidate(cand), S, &g_pipeline, out, error, sizeof error);
}

static void test_c0_and_packing_equal_direct(void)
{
    if (!g_ready)
        return;

    static const int SEASONS[2] = { 2013, 2018 };

    for (int id = 0; id < 4; id++)
        for (int t = 0; t < 2; t++)
        {
            S4FoldResult r = { 0 };
            Ml2Experiment e = { 0 };
            int S = SEASONS[t];

            CHECK(fold_run(&g_rows, id, S, &r) == 0, "fold run C%d %d", id, S);
            CHECK(direct_run(&g_rows, id, 1992, S, &e) == 0, "direct run C%d %d", id, S);

            if (r.ran && e.test_evaluated)
            {
                CHECK(r.eval_rows == e.test_rows, "C%d %d: row counts", id, S);
                CHECK(r.lambda == e.model.lambda, "C%d %d: lambda %g against %g", id, S, r.lambda, e.model.lambda);
                CHECK(r.inner_val_log_loss == e.grid[e.chosen].selection_log_loss, "C%d %d: inner validation log loss %.12f against %.12f", id, S,
                      r.inner_val_log_loss, e.grid[e.chosen].selection_log_loss);
                CHECK(r.eval_rows == e.test_rows && memcmp(r.proba, e.test_proba, e.test_rows * 3 * sizeof(double)) == 0,
                      "C%d %d: the packed candidate is not bitwise equal to the direct run", id, S);
            }

            s4_fold_result_free(&r);
            ml2_experiment_free(&e);
        }

    /* C0 is the original ODDS_FREE feature set: indices 0..42 in order */
    Ml2FeatureSet set;
    CHECK(ml2_feature_set_from_groups(ML2_MASK_ODDS_FREE, &set) == 0 && set.count == 43, "odds-free set has 43 inputs");
    for (int j = 0; j < set.count && j < 43; j++)
        CHECK(set.input[j] == s4_candidate(0)->input[j], "C0 input %d is the original input %d", j, set.input[j]);

    /* C2 really uses the squares and not the raw GAP: distinct from C1 */
    S4FoldResult a = { 0 }, b = { 0 };
    CHECK(fold_run(&g_rows, 1, 2013, &a) == 0 && fold_run(&g_rows, 2, 2013, &b) == 0, "C1 and C2 run");
    CHECK(a.ran && b.ran && memcmp(a.proba, b.proba, a.eval_rows * 3 * sizeof(double)) != 0, "C1 and C2 give different probabilities");
    s4_fold_result_free(&a);
    s4_fold_result_free(&b);

    /* the anchor: C0 in the Stage 3 protocol equals a direct ML2 run of the original odds-free set */
    Ml2Data parts[SPLIT_COUNT];
    Ml2Experiment e = { 0 };
    Ml2PipelineOptions o = ml2_default_pipeline_options();
    double lambda = -1.0, anchor;
    char error[300];

    memset(parts, 0, sizeof parts);
    for (size_t i = 0; i < g_rows.count; i++)
    {
        double w[ML2_WIDE];
        memcpy(w, g_rows.x + i * S4_WIDE, sizeof w);
        ml2_data_append(&parts[g_rows.season[i] <= LAST_TRAIN ? SPLIT_TRAIN : SPLIT_VALIDATION], w, g_rows.y[i], g_rows.season[i], g_rows.day[i], false);
    }

    CHECK(ml2_run_experiment(parts, &set, false, &o, &e, error, sizeof error) == 0, "direct Stage 3 style run: %s", error);
    anchor = s4_stage3_anchor(&g_rows, &lambda, error, sizeof error);
    CHECK(anchor == e.validation.log_loss, "anchor %.12f against the direct run %.12f", anchor, e.validation.log_loss);
    CHECK(lambda == e.model.lambda, "anchor lambda");
    ml2_experiment_free(&e);
    ml2_data_free_all(parts);
}

static bool same_fold(const S4FoldResult *a, const S4FoldResult *b)
{
    return a->ran && b->ran && a->lambda == b->lambda && a->eval_rows == b->eval_rows && memcmp(a->proba, b->proba, a->eval_rows * 3 * sizeof(double)) == 0;
}

static void test_leakage(void)
{
    if (!g_ready)
        return;

    static const int CANDS[2] = { 0, 3 };

    for (int t = 0; t < 2; t++)
    {
        int id = CANDS[t], S = 2013;
        S4FoldResult base = { 0 }, r = { 0 };
        S4Rows copy;

        CHECK(fold_run(&g_rows, id, S, &base) == 0, "baseline run");

        /* seasons after S: labels scrambled and every value replaced by garbage: no effect */
        copy_rows(&copy, &g_rows);
        for (size_t i = 0; i < copy.count; i++)
            if (copy.season[i] > S)
            {
                copy.y[i] = (copy.y[i] + 1 + (int)(i % 2)) % 3;
                for (int j = 0; j < S4_WIDE; j++)
                    copy.x[i * S4_WIDE + j] = 999.0;
            }

        CHECK(fold_run(&copy, id, S, &r) == 0 && same_fold(&base, &r), "C%d: later seasons influence the fold", id);
        s4_fold_result_free(&r);
        s4_rows_free(&copy);

        /* labels of the evaluated season: the probabilities and lambda cannot depend on them */
        copy_rows(&copy, &g_rows);
        for (size_t i = 0; i < copy.count; i++)
            if (copy.season[i] == S)
                copy.y[i] = (copy.y[i] + 1 + (int)(i % 2)) % 3;

        CHECK(fold_run(&copy, id, S, &r) == 0 && same_fold(&base, &r), "C%d: the evaluated season's labels influence the fit", id);
        CHECK(r.ran && memcmp(r.y, base.y, base.eval_rows * sizeof(int)) != 0, "the scrambled labels are what is reported as outcomes");
        s4_fold_result_free(&r);
        s4_rows_free(&copy);

        /* features of the evaluated season: only the probabilities of that season may change */
        copy_rows(&copy, &g_rows);
        for (size_t i = 0; i < copy.count; i++)
            if (copy.season[i] == S)
                for (int j = 0; j < S4_WIDE; j++)
                    copy.x[i * S4_WIDE + j] = 0.0;

        CHECK(fold_run(&copy, id, S, &r) == 0 && r.lambda == base.lambda, "C%d: evaluated-season features changed lambda", id);
        s4_fold_result_free(&r);
        s4_rows_free(&copy);

        /* the inner validation seasons S-2 and S-1 DO matter (lambda selection and the refit) */
        copy_rows(&copy, &g_rows);
        for (size_t i = 0; i < copy.count; i++)
            if (copy.season[i] == S - 1 || copy.season[i] == S - 2)
                copy.y[i] = (copy.y[i] + 1 + (int)(i % 2)) % 3;

        CHECK(fold_run(&copy, id, S, &r) == 0 && !same_fold(&base, &r), "C%d: the inner validation seasons are ignored", id);
        s4_fold_result_free(&r);
        s4_rows_free(&copy);

        /* the inner train matters too */
        copy_rows(&copy, &g_rows);
        for (size_t i = 0; i < copy.count; i++)
            if (copy.season[i] <= S - 3)
                copy.y[i] = (copy.y[i] + 1 + (int)(i % 2)) % 3;

        CHECK(fold_run(&copy, id, S, &r) == 0 && !same_fold(&base, &r), "C%d: the inner train is ignored", id);
        s4_fold_result_free(&r);
        s4_rows_free(&copy);

        /* C4b ignores seasons before 2004; C0 does not */
        s4_fold_result_free(&base);
    }

    S4FoldResult base = { 0 }, r = { 0 };
    S4Rows copy;

    CHECK(fold_run(&g_rows, 5, 2013, &base) == 0, "C4b baseline");
    copy_rows(&copy, &g_rows);
    for (size_t i = 0; i < copy.count; i++)
        if (copy.season[i] < 2004)
            copy.y[i] = (copy.y[i] + 1 + (int)(i % 2)) % 3;
    CHECK(fold_run(&copy, 5, 2013, &r) == 0 && same_fold(&base, &r), "C4b used a season before 2004");
    s4_fold_result_free(&r);

    S4FoldResult c0a = { 0 }, c0b = { 0 };
    CHECK(fold_run(&g_rows, 0, 2013, &c0a) == 0 && fold_run(&copy, 0, 2013, &c0b) == 0 && !same_fold(&c0a, &c0b), "C0 ignores the early seasons");
    s4_fold_result_free(&c0a);
    s4_fold_result_free(&c0b);
    s4_fold_result_free(&base);
    s4_rows_free(&copy);
}

static void test_fold_bookkeeping_and_guards(void)
{
    if (!g_ready)
        return;

    char error[300] = { 0 };
    S4FoldResult r = { 0 };

    CHECK(s4_run_fold(&g_rows, s4_candidate(0), 2021, &g_pipeline, &r, error, sizeof error) == -1 &&
          strstr(error, "2021") != NULL && strstr(error, "after the last allowed season") != NULL,
          "season 2021 is refused by the season guard: %s", error);
    CHECK(!r.ran, "no result after a refusal");
    CHECK(s4_run_fold(&g_rows, s4_candidate(5), 2005, &g_pipeline, &r, error, sizeof error) == -1 && strstr(error, "empty") != NULL, "an empty inner train is refused: %s", error);

    for (int c = 0; c < S4_CANDIDATES; c++)
    {
        const S4Candidate *k = s4_candidate(c);
        int first = k->first_season < FIRST_SEASON ? FIRST_SEASON : k->first_season;

        CHECK(fold_run(&g_rows, c, 2014, &r) == 0, "%s 2014", k->id);
        CHECK(r.eval_season == 2014 && r.eval_rows == count_rows(&g_rows, 2014, 2014), "%s: evaluation rows %zu", k->id, r.eval_rows);
        CHECK(r.inner_train_rows == count_rows(&g_rows, first, 2011), "%s: inner train rows %zu", k->id, r.inner_train_rows);
        CHECK(r.inner_val_rows == count_rows(&g_rows, 2012, 2013), "%s: inner validation rows %zu", k->id, r.inner_val_rows);
        CHECK(r.outer_train_rows == count_rows(&g_rows, first, 2013), "%s: outer training rows %zu", k->id, r.outer_train_rows);
        CHECK(r.lambda == g_grid[0] || r.lambda == g_grid[1], "%s: lambda %g is not on the grid", k->id, r.lambda);
        CHECK(isfinite(r.inner_val_log_loss) && r.inner_val_log_loss > 0.0, "%s: inner validation log loss", k->id);

        size_t k0 = 0;
        for (size_t i = 0; i < g_rows.count && r.ran; i++)
            if (g_rows.season[i] == 2014)
            {
                CHECK(r.y[k0] == g_rows.y[i] && r.day[k0] == g_rows.day[i], "%s: evaluation row %zu is not row %zu", k->id, k0, i);
                k0++;
            }

        for (size_t i = 0; i < r.eval_rows && r.ran; i++)
        {
            double s = r.proba[i * 3] + r.proba[i * 3 + 1] + r.proba[i * 3 + 2];
            CHECK(fabs(s - 1.0) < 1e-9, "%s: probabilities sum to %g", k->id, s);
        }

        s4_fold_result_free(&r);
    }
}

static void test_match_log_loss_and_bootstrap(void)
{
    double p[3] = { 0.5, 0.3, 0.2 }, z[3] = { 0.0, 0.0, 1.0 };
    double p14[3] = { 1e-14, 0.5, 0.5 - 1e-14 };
    double p5e13[3] = { 5e-13, 0.5, 0.5 - 5e-13 };

    CHECK(fabs(s4_match_log_loss(p, 1) + log(0.3)) < 1e-15, "log loss of 0.3");
    CHECK(fabs(s4_match_log_loss(p, 0) + log(0.5)) < 1e-15, "log loss of 0.5");
    CHECK(fabs(s4_match_log_loss(z, 0) - (-log(1e-15))) < 1e-9, "p = 0 is clamped to 1e-15, got %g", s4_match_log_loss(z, 0));
    CHECK(fabs(s4_match_log_loss(p14, 0) - (-log(1e-14))) < 1e-12, "1e-14 remains above the 1e-15 clamp");
    CHECK(fabs(s4_match_log_loss(p5e13, 0) - (-log(5e-13))) < 1e-12, "5e-13 remains above the 1e-15 clamp");
    CHECK(s4_match_log_loss(z, 2) == 0.0, "p = 1 costs nothing");

    /* naive oracle with the specified RNG */
    enum { N = 300, B = 500 };
    double diff[N], shuffled[N];
    int day[N], day_shuffled[N];

    g_state = 99u;
    for (int i = 0; i < N; i++)
    {
        diff[i] = 0.3 * next_normal() + 0.01;
        day[i] = 1000 + (i * 7) % 40;
    }

    S4Bootstrap b = { 0 };
    CHECK(s4_bootstrap(diff, day, N, B, 12345u, &b) == 0, "bootstrap runs");
    CHECK(b.rows == N && b.blocks == 40, "rows %zu blocks %zu", b.rows, b.blocks);

    double total = 0.0;
    for (int i = 0; i < N; i++)
        total += diff[i];
    CHECK(fabs(b.mean - total / N) < 1e-12, "mean");

    /* unique days by brute force */
    int days[N], nd = 0;
    for (int i = 0; i < N; i++)
    {
        bool seen = false;
        for (int k = 0; k < nd; k++)
            seen = seen || days[k] == day[i];
        if (!seen)
            days[nd++] = day[i];
    }
    for (int a = 0; a < nd; a++)
        for (int c = a + 1; c < nd; c++)
            if (days[c] < days[a]) { int t = days[a]; days[a] = days[c]; days[c] = t; }

    double bsum[N] = { 0 };
    int bn[N] = { 0 };
    for (int k = 0; k < nd; k++)
        for (int i = 0; i < N; i++)
            if (day[i] == days[k])
            {
                bsum[k] += diff[i];
                bn[k]++;
            }

    unsigned long long st = 12345u, z1;
    st += 0x9E3779B97F4A7C15ULL;
    z1 = st;
    z1 = (z1 ^ (z1 >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z1 = (z1 ^ (z1 >> 27)) * 0x94D049BB133111EBULL;
    unsigned long long rng = z1 ^ (z1 >> 31);

    double means[B];
    for (int r = 0; r < B; r++)
    {
        double sum = 0.0;
        int cnt = 0;
        for (int k = 0; k < nd; k++)
        {
            rng ^= rng >> 12;
            rng ^= rng << 25;
            rng ^= rng >> 27;
            unsigned long long v = rng * 2685821657736338717ULL;
            int pick = (int)(v % (unsigned long long)nd);
            sum += bsum[pick];
            cnt += bn[pick];
        }
        means[r] = sum / cnt;
    }

    for (int a = 1; a < B; a++)                             /* insertion sort */
    {
        double v = means[a];
        int c = a - 1;
        while (c >= 0 && means[c] > v)
        {
            means[c + 1] = means[c];
            c--;
        }
        means[c + 1] = v;
    }

    /* nearest rank: the smallest k with k/B >= q */
    int k025 = 0, k975 = 0, k990 = 0;
    while (k025 * 1000 < B * 25) k025++;
    while (k975 * 1000 < B * 975) k975++;
    while (k990 * 1000 < B * 990) k990++;

    CHECK(k025 == 13 && k975 == 488 && k990 == 495, "oracle ranks %d %d %d", k025, k975, k990);
    CHECK(fabs(b.lo95 - means[k025 - 1]) < 1e-12, "lo95 %.12f against %.12f", b.lo95, means[k025 - 1]);
    CHECK(fabs(b.hi95 - means[k975 - 1]) < 1e-12, "hi95 %.12f against %.12f", b.hi95, means[k975 - 1]);
    CHECK(fabs(b.upper99 - means[k990 - 1]) < 1e-12, "upper99 %.12f against %.12f", b.upper99, means[k990 - 1]);
    CHECK(b.lo95 < b.mean + 1e-9 && b.hi95 > b.mean - 1e-9 && b.upper99 <= means[B - 1] + 1e-12 && b.upper99 >= b.hi95 - 1e-12, "interval order");

    /* determinism, seed dependence, order independence */
    S4Bootstrap again = { 0 }, other = { 0 }, perm = { 0 };
    CHECK(s4_bootstrap(diff, day, N, B, 12345u, &again) == 0 && again.lo95 == b.lo95 && again.hi95 == b.hi95 && again.upper99 == b.upper99, "same seed, same result");
    CHECK(s4_bootstrap(diff, day, N, B, 54321u, &other) == 0 && (other.lo95 != b.lo95 || other.hi95 != b.hi95), "another seed gives another resample");

    for (int i = 0; i < N; i++)
    {
        shuffled[i] = diff[N - 1 - i];
        day_shuffled[i] = day[N - 1 - i];
    }
    CHECK(s4_bootstrap(shuffled, day_shuffled, N, B, 12345u, &perm) == 0 && fabs(perm.lo95 - b.lo95) < 1e-12 && fabs(perm.upper99 - b.upper99) < 1e-12,
          "the result does not depend on the order of the rows");

    /* one block: every resample equals the mean */
    int one[5] = { 7, 7, 7, 7, 7 };
    double d5[5] = { 1, 2, 3, 4, 5 };
    S4Bootstrap single = { 0 };
    CHECK(s4_bootstrap(d5, one, 5, 50, 1u, &single) == 0 && single.blocks == 1 && single.lo95 == 3.0 && single.hi95 == 3.0 && single.upper99 == 3.0 && single.mean == 3.0, "one block");

    /* independent blocks: matches on one date are resampled together, so 5 blocks of equal sums give a zero-width interval only if sums are equal */
    int days5[5] = { 1, 2, 3, 4, 5 };
    double eq[5] = { 2, 2, 2, 2, 2 };
    CHECK(s4_bootstrap(eq, days5, 5, 50, 1u, &single) == 0 && single.blocks == 5 && single.lo95 == 2.0 && single.hi95 == 2.0, "equal blocks");

    CHECK(s4_bootstrap(d5, one, 0, 50, 1u, &single) == -1, "no rows");
    CHECK(s4_bootstrap(d5, one, 5, 0, 1u, &single) == -1, "no resamples");
}

static void test_decide(void)
{
    unsigned failed = 99;

    CHECK(s4_decide(-0.005, -0.001, 4, true, -0.001, &failed) == S4_ADOPTED && failed == 0, "all rules met");
    CHECK(s4_decide(-0.005, -0.001, 5, true, 0.0, &failed) == S4_ADOPTED && failed == 0, "walk-forward delta exactly 0 passes R4");
    CHECK(s4_decide(-0.002, -0.001, 4, true, -0.001, &failed) == S4_ADOPTED && failed == 0, "delta exactly -0.002 passes R2");
    CHECK(s4_decide(-0.005, -0.001, 4, true, -0.001, NULL) == S4_ADOPTED, "failed may be NULL");

    CHECK(s4_decide(-0.005, 0.0, 4, true, -0.001, &failed) == S4_NOT_ADOPTED && failed == S4_FAIL_R1, "R1: an upper bound of exactly 0 fails, got %u", failed);
    CHECK(s4_decide(-0.005, 0.01, 4, true, -0.001, &failed) == S4_NOT_ADOPTED && failed == S4_FAIL_R1, "R1: a positive upper bound fails");
    CHECK(s4_decide(-0.0019, -0.001, 4, true, -0.001, &failed) == S4_NOT_ADOPTED && failed == S4_FAIL_R2, "R2: -0.0019 is too small, got %u", failed);
    CHECK(s4_decide(0.01, -0.001, 4, true, -0.001, &failed) == S4_NOT_ADOPTED && (failed & S4_FAIL_R2), "R2: a worse model fails");
    CHECK(s4_decide(-0.005, -0.001, 3, true, -0.001, &failed) == S4_NOT_ADOPTED && failed == S4_FAIL_R3, "R3: 3 of 5 folds fails, got %u", failed);
    CHECK(s4_decide(-0.005, -0.001, 4, true, 0.0001, &failed) == S4_NOT_ADOPTED && failed == S4_FAIL_R4, "R4: a worse walk-forward fails, got %u", failed);
    CHECK(s4_decide(-0.005, -0.001, 4, false, -1.0, &failed) == S4_NOT_ADOPTED && failed == S4_FAIL_R4, "R4: an unknown walk-forward fails, got %u", failed);
    CHECK(s4_decide(-0.005, -0.001, 4, true, NAN, &failed) == S4_NOT_ADOPTED && failed == S4_FAIL_R4, "R4: a NAN walk-forward fails");
    CHECK(s4_decide(NAN, NAN, 5, true, -1.0, &failed) == S4_NOT_ADOPTED && failed == (S4_FAIL_R1 | S4_FAIL_R2), "NAN statistics never pass");
    CHECK(s4_decide(0.1, 0.2, 0, false, 1.0, &failed) == S4_NOT_ADOPTED && failed == 15u, "everything fails: %u", failed);
}

/* ---- the whole study ---- */

static double fold_loss_sum(const S4Study *s, int c, int f0, int f1, size_t *n)
{
    double sum = 0.0;
    *n = 0;

    for (int f = f0; f <= f1; f++)
        for (size_t i = 0; i < s->cand[c].fold[f].eval_rows; i++, (*n)++)
            sum += naive_loss(s->cand[c].fold[f].proba + i * 3, s->cand[c].fold[f].y[i]);

    return sum;
}

static int expected_adopted(const S4Study *s)
{
    int best = 0;

    for (int p = 0; p < 5; p++)
    {
        size_t n;
        double u, v;

        if (s->pair[p].verdict != S4_ADOPTED)
            continue;

        u = fold_loss_sum(s, s4_pair(p)->a, 0, 4, &n) / (double)n;
        v = fold_loss_sum(s, best, 0, 4, &n) / (double)n;

        if (best == 0 || u < v)
            best = s4_pair(p)->a;
    }

    return best;
}

static void test_study(void)
{
    if (!g_ready)
        return;

    const S4Study *s = &g_study;
    size_t primary = count_rows(&g_rows, 2011, 2015);

    CHECK(s->primary_rows == primary, "primary rows %zu against %zu", s->primary_rows, primary);
    CHECK(s->options.resamples == 200 && s->options.seed == S4_DEFAULT_SEED && !s->options.primary_only, "options are kept");

    for (int c = 0; c < S4_CANDIDATES; c++)
        for (int f = 0; f < S4_FOLDS_TOTAL; f++)
        {
            int S = f < 5 ? 2011 + f : 2016 + (f - 5);
            const S4FoldResult *r = &s->cand[c].fold[f];

            CHECK(r->ran && r->eval_season == S && r->eval_rows == count_rows(&g_rows, S, S), "%s fold %d", s4_candidate(c)->id, S);

            if (c > 0 && r->ran)
                CHECK(r->eval_rows == s->cand[0].fold[f].eval_rows && memcmp(r->y, s->cand[0].fold[f].y, r->eval_rows * sizeof(int)) == 0 &&
                      memcmp(r->day, s->cand[0].fold[f].day, r->eval_rows * sizeof(int)) == 0, "%s was not scored on the rows of C0 in %d", s4_candidate(c)->id, S);
        }

    for (int c = 0; c < S4_CANDIDATES; c++)
    {
        size_t n;
        double sum = fold_loss_sum(s, c, 0, 4, &n);

        CHECK(n == primary, "%s pooled rows", s4_candidate(c)->id);
        CHECK(fabs(s->pooled_log_loss[c] - sum / (double)n) < 1e-12, "%s pooled log loss %.9f against %.9f", s4_candidate(c)->id, s->pooled_log_loss[c], sum / (double)n);
    }

    for (int p = 0; p < S4_PAIRS; p++)
    {
        const S4PairDef *d = s4_pair(p);
        const S4PairResult *r = &s->pair[p];
        size_t na, nb;
        double sa = fold_loss_sum(s, d->a, 0, 4, &na), sb = fold_loss_sum(s, d->b, 0, 4, &nb);
        int better = 0;

        CHECK(r->ran, "pair %d ran", p + 1);
        CHECK(fabs(r->primary.mean - (sa - sb) / (double)na) < 1e-12, "pair %d delta %.9f against %.9f", p + 1, r->primary.mean, (sa - sb) / (double)na);
        CHECK(r->primary.rows == primary && r->primary.blocks > 0, "pair %d bootstrap rows", p + 1);
        CHECK(r->primary.lo95 <= r->primary.hi95 && r->primary.hi95 <= r->primary.upper99 + 1e-12, "pair %d interval order", p + 1);

        for (int f = 0; f < 5; f++)
        {
            size_t x, y;
            double fa = fold_loss_sum(s, d->a, f, f, &x), fb = fold_loss_sum(s, d->b, f, f, &y);
            double expect = (fa - fb) / (double)x;

            CHECK(fabs(r->fold_delta[f] - expect) < 1e-12, "pair %d fold %d delta", p + 1, f);
            better += expect < 0.0;
        }

        CHECK(r->folds_better == better, "pair %d folds better %d against %d", p + 1, r->folds_better, better);

        CHECK(r->walk_ran, "pair %d walk-forward ran", p + 1);
        {
            size_t wa, wb;
            double ta = fold_loss_sum(s, d->a, 5, 9, &wa), tb = fold_loss_sum(s, d->b, 5, 9, &wb);
            CHECK(fabs(r->walk.mean - (ta - tb) / (double)wa) < 1e-12, "pair %d walk-forward delta", p + 1);
        }

        if (d->role == S4_ROLE_PRIMARY)
        {
            unsigned failed = 0;
            S4Verdict v = s4_decide(r->primary.mean, r->primary.upper99, r->folds_better, true, r->walk.mean, &failed);
            CHECK(r->verdict == v && r->failed == failed, "pair %d verdict is not the decision rule applied to its numbers", p + 1);
        }
        else
            CHECK(r->verdict == S4_NOT_ADOPTED && r->failed == 0, "informational pair %d has no verdict", p + 1);
    }

    CHECK(s->adopted == expected_adopted(s), "adopted %d, expected %d", s->adopted, expected_adopted(s));

    /* the comparison is antisymmetric in the sense of the definition: C3 vs C1 is not C1 vs C3 */
    CHECK(s->pair[5].primary.mean == s->pooled_log_loss[3] - s->pooled_log_loss[1] ||
          fabs(s->pair[5].primary.mean - (s->pooled_log_loss[3] - s->pooled_log_loss[1])) < 1e-12, "C3 minus C1");
}

static void test_regime_and_primary_only(void)
{
    if (!g_ready)
        return;

    const S4Study *s = &g_regime_study;
    int best_pooled_passer = 0;

    /* the reversed relation before 2004 makes a later window clearly better, and the rules must see it */
    CHECK(s->pair[4].primary.mean < -0.02, "C4b against C0 delta %.4f", s->pair[4].primary.mean);
    CHECK(s->pair[4].verdict == S4_ADOPTED, "C4b is not adopted although it is far better (failed rules %u)", s->pair[4].failed);
    CHECK(s->adopted == 4 || s->adopted == 5, "adopted candidate %d", s->adopted);
    CHECK(s->adopted == expected_adopted(s), "the adopted candidate is not the passer with the lowest pooled primary log loss");

    for (int p = 0; p < 5; p++)
        if (s->pair[p].verdict == S4_ADOPTED && (best_pooled_passer == 0 || s->pooled_log_loss[s4_pair(p)->a] < s->pooled_log_loss[best_pooled_passer]))
            best_pooled_passer = s4_pair(p)->a;

    CHECK(best_pooled_passer == s->adopted, "adoption rule");

    /* primary-only run: same primary numbers, no walk-forward, nothing can be adopted */
    const S4Study *q = &g_regime_primary;

    CHECK(q->options.primary_only, "primary_only is kept");
    CHECK(q->adopted == 0, "a primary-only run adopted candidate %d", q->adopted);

    for (int p = 0; p < S4_PAIRS; p++)
    {
        CHECK(q->pair[p].ran && !q->pair[p].walk_ran, "pair %d walk-forward in a primary-only run", p + 1);
        CHECK(q->pair[p].primary.mean == s->pair[p].primary.mean && q->pair[p].primary.upper99 == s->pair[p].primary.upper99 &&
              q->pair[p].folds_better == s->pair[p].folds_better, "pair %d primary numbers depend on the walk-forward folds", p + 1);

        if (p < 5)
            CHECK(q->pair[p].verdict == S4_NOT_ADOPTED && (q->pair[p].failed & S4_FAIL_R4), "pair %d without a walk-forward must fail R4", p + 1);
    }

    for (int c = 0; c < S4_CANDIDATES; c++)
        for (int f = S4_FOLDS_PRIMARY; f < S4_FOLDS_TOTAL; f++)
            CHECK(!q->cand[c].fold[f].ran, "a walk-forward fold ran in a primary-only run");
}

static void test_run_refuses_late_rows(void)
{
    if (!g_ready)
        return;

    S4Rows copy;
    S4Study study;
    S4Options o = test_options(true);
    char error[300] = { 0 };

    copy_rows(&copy, &g_rows);
    {
        double w[S4_WIDE];
        memcpy(w, g_rows.x, sizeof w);
        s4_rows_append(&copy, w, 0, 2021, 99999);
    }

    CHECK(s4_run(&copy, &o, &study, error, sizeof error) == -1 && strstr(error, "2021") != NULL, "a row of 2021 must stop the study: %s", error);
    CHECK(!study.pair[0].ran && !study.cand[0].fold[0].ran, "nothing is run after the refusal");
    s4_rows_free(&copy);
}

static void test_outputs(void)
{
    if (!g_ready)
        return;

    static const char *const SUFFIX[5] = { "_report.md", "_folds.csv", "_pairs.csv", "_calibration.csv", "_decision.txt" };
    char path[200], error[300] = { 0 };
    char *text[5] = { 0 }, *again[5] = { 0 };
    S4Study second;
    S4Options o = test_options(false);

    CHECK(s4_write_reports(&g_study, TMP_PREFIX, error, sizeof error) == 0, "write reports: %s", error);

    for (int k = 0; k < 5; k++)
    {
        snprintf(path, sizeof path, "%s%s", TMP_PREFIX, SUFFIX[k]);
        text[k] = read_file(path);
        CHECK(text[k] != NULL && text[k][0] != '\0', "%s exists and is not empty", path);
    }

    if (text[0] && text[1] && text[2] && text[3] && text[4])
    {
        CHECK(strstr(text[0], "Test rows in memory: 0") != NULL, "the report states that no test rows were in memory");
        CHECK(strstr(text[0], "NOT fresh") != NULL, "the report discloses that 2016-2020 are not fresh");
        CHECK(strstr(text[0], "never used") != NULL, "the report says the test split is never used");
        CHECK(strstr(text[0], "C4b") != NULL && strstr(text[0], "C3") != NULL && strstr(text[0], "Verdict") != NULL, "the report lists the candidates and verdicts");
        CHECK(strstr(text[0], "No candidate passed") != NULL || strstr(text[0], "Adopted for Stage 5") != NULL, "the report states the outcome");

        CHECK(strncmp(text[1], "candidate,first_season,fold_kind", 32) == 0 && count_lines(text[1]) == 1 + S4_CANDIDATES * S4_FOLDS_TOTAL, "folds csv has %zu lines", count_lines(text[1]));
        CHECK(strncmp(text[2], "pair,role,a,b", 13) == 0 && count_lines(text[2]) == 1 + S4_PAIRS, "pairs csv has %zu lines", count_lines(text[2]));
        CHECK(count_lines(text[3]) > 1 + S4_CANDIDATES * 3, "calibration csv has %zu lines", count_lines(text[3]));

        char want[64];
        snprintf(want, sizeof want, "candidate=%s", s4_candidate(g_study.adopted)->id);
        CHECK(has_line(text[4], want), "decision names the adopted candidate");
        CHECK(strstr(text[4], "test_split_evaluated=no") != NULL, "decision states that the test split was not evaluated");
        CHECK(strstr(text[4], "input=0:") != NULL, "decision lists the inputs");

        for (int k = 0; k < 5; k++)
            CHECK(!has_nonfinite(text[k]), "%s contains nan or inf", SUFFIX[k]);
    }

    /* a second identical run writes identical files */
    if (s4_run(&g_rows, &o, &second, error, sizeof error) == 0)
    {
        char prefix2[100];
        snprintf(prefix2, sizeof prefix2, "%s_b", TMP_PREFIX);
        CHECK(s4_write_reports(&second, prefix2, error, sizeof error) == 0, "write second reports");

        for (int k = 0; k < 5; k++)
        {
            snprintf(path, sizeof path, "%s%s", prefix2, SUFFIX[k]);
            again[k] = read_file(path);
            CHECK(again[k] != NULL && text[k] != NULL && strcmp(again[k], text[k]) == 0, "%s differs between two identical runs", SUFFIX[k]);
            remove(path);
            free(again[k]);
        }

        s4_study_free(&second);
    }
    else
        CHECK(false, "second run failed: %s", error);

    {
        FILE *decision = tmpfile();

        CHECK(decision != NULL, "temporary primary-only decision stream");

        if (decision != NULL)
        {
            char text[4096];
            size_t got;

            s4_write_decision(&g_regime_primary, decision);
            rewind(decision);
            got = fread(text, 1, sizeof text - 1, decision);
            text[got] = '\0';

            CHECK(has_line(text, "candidate=C0"), "a primary-only decision keeps C0");
            CHECK(strstr(text, "primary_only=yes") != NULL &&
                  strstr(text, "reason=no candidate can be adopted because R4 was not evaluated; C0 kept") != NULL,
                  "a primary-only decision explains that R4 was not evaluated");
            fclose(decision);
        }
    }

    for (int k = 0; k < 5; k++)
    {
        snprintf(path, sizeof path, "%s%s", TMP_PREFIX, SUFFIX[k]);
        remove(path);
        free(text[k]);
    }

    /* the pre-registered design printout */
    snprintf(path, sizeof path, "%s_design.txt", TMP_PREFIX);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL, "design file");

    if (f != NULL)
    {
        s4_print_design(f);
        fclose(f);

        char *d = read_file(path);
        CHECK(d != NULL && strstr(d, "46:sq_gap_pts5") != NULL && strstr(d, "C4a") != NULL && strstr(d, "C4b") != NULL, "design lists candidates and SQ inputs");
        CHECK(d != NULL && strstr(d, "R1") != NULL && strstr(d, "R4") != NULL && strstr(d, "NOT fresh") != NULL && strstr(d, "never loaded") != NULL, "design lists rules and protections");
        CHECK(d != NULL && strstr(d, "S=2011: outer ..2010  inner train ..2008  inner validation 2009-2010") != NULL, "design lists the fold boundaries");
        CHECK(d != NULL && !has_nonfinite(d), "design has no nan or inf");
        free(d);
        remove(path);
    }
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    setvbuf(stdout, NULL, _IONBF, 0);

    S4Options full = test_options(false);
    S4Options primary = test_options(true);

    {
        Ml2Data parts[SPLIT_COUNT];
        make_parts(parts, 4242u, 50, false);
        g_ready = s4_rows_from_ml2(&g_rows, parts, g_error, sizeof g_error) == 0;
        ml2_data_free_all(parts);

        make_parts(parts, 777u, 60, true);
        g_ready = g_ready && s4_rows_from_ml2(&g_regime_rows, parts, g_error, sizeof g_error) == 0;
        ml2_data_free_all(parts);

        g_ready = g_ready && s4_run(&g_rows, &full, &g_study, g_error, sizeof g_error) == 0;
        g_ready = g_ready && s4_run(&g_regime_rows, &full, &g_regime_study, g_error, sizeof g_error) == 0;
        g_ready = g_ready && s4_run(&g_regime_rows, &primary, &g_regime_primary, g_error, sizeof g_error) == 0;
    }

    run_test("candidate, pair and input definitions", test_definitions);
    run_test("fold boundaries", test_folds);
    run_test("squared GAP inputs and master rows; refusals", test_squares_and_rows);
    run_test("C0 and the packed candidates equal direct ML2 runs; the Stage 3 anchor", test_c0_and_packing_equal_direct);
    run_test("no leakage from later seasons or evaluation labels", test_leakage);
    run_test("fold bookkeeping and guards", test_fold_bookkeeping_and_guards);
    run_test("match log loss and the date-block bootstrap against an oracle", test_match_log_loss_and_bootstrap);
    run_test("decision rules R1-R4", test_decide);
    run_test("the study against an independent recomputation", test_study);
    run_test("adoption on a known regime change; primary-only runs", test_regime_and_primary_only);
    run_test("rows after 2020 stop the study", test_run_refuses_late_rows);
    run_test("output files, determinism and the design printout", test_outputs);

    s4_study_free(&g_study);
    s4_study_free(&g_regime_study);
    s4_study_free(&g_regime_primary);
    s4_rows_free(&g_rows);
    s4_rows_free(&g_regime_rows);
    return test_summary();
}
