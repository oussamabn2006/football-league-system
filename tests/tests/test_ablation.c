/*
 * Tests for the Stage 3 ablation (ablation.c).
 *
 * The study is run on synthetic data in which the effect of every feature group
 * is known (V1 input 0 and one DR input carry the signal, the other groups are
 * noise, the market inputs are a noisy copy of the true probabilities), and
 * every reported number is recomputed here with a deliberately naive oracle.
 *
 * Usage:   test_ablation [ignored: folder of the real data]
 * The real-data anchor check lives in ablation_tool (variant 7 against the
 * recorded Stage 2 log loss), not here.
 */

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ablation.h"
#include "test_util.h"

#define ROWS_PER_SEASON 60
#define TRAIN_FIRST 1996
#define TRAIN_LAST 2015
#define VAL_FIRST 2016
#define VAL_LAST 2020
#define TMP_PREFIX "test_tmp_ablation"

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

static void add_row(Ml2Data *d, int season, int index_in_season)
{
    double w[ML2_WIDE];
    for (int i = 0; i < ML2_WIDE; i++)
        w[i] = next_normal();

    double x0 = w[0], dr = w[22];
    double lh = 1.2 * x0 + 0.8 * dr + 0.3, ld = 0.0, la = -1.2 * x0 - 0.8 * dr;
    double eh = exp(lh), ed = exp(ld), ea = exp(la), s = eh + ed + ea;
    double u = next_uniform();
    int cls = u < eh / s ? 0 : (u < (eh + ed) / s ? 1 : 2);
    bool odds = season >= 2000;

    if (odds)
    {
        double qh = eh / s * exp(0.15 * next_normal()), qd = ed / s * exp(0.15 * next_normal()), qa = ea / s * exp(0.15 * next_normal());
        double t = qh + qd + qa;
        w[43] = qh / t;
        w[44] = qd / t;
        w[45] = fabs(qh / t - qa / t);
    }
    else
        w[43] = w[44] = w[45] = NAN;

    if (index_in_season % 3 == 0)
        g_day_counter++;

    ml2_data_append(d, w, cls, season, season * 400 + g_day_counter % 300, odds);
}

/* force_rate: the training draw rate is exactly 318/1200 = 26.5% */
static void make_data(Ml2Data parts[SPLIT_COUNT], unsigned seed, bool force_rate, bool with_test)
{
    memset(parts, 0, SPLIT_COUNT * sizeof *parts);
    g_state = seed;
    g_day_counter = 0;

    for (int s = TRAIN_FIRST; s <= TRAIN_LAST; s++)
        for (int i = 0; i < ROWS_PER_SEASON; i++)
            add_row(&parts[SPLIT_TRAIN], s, i);

    for (int s = VAL_FIRST; s <= VAL_LAST; s++)
        for (int i = 0; i < ROWS_PER_SEASON; i++)
            add_row(&parts[SPLIT_VALIDATION], s, i);

    if (with_test)
        for (int s = 2021; s <= 2022; s++)
            for (int i = 0; i < ROWS_PER_SEASON; i++)
                add_row(&parts[SPLIT_TEST], s, i);

    if (force_rate)
    {
        Ml2Data *t = &parts[SPLIT_TRAIN];
        size_t draws = 0;
        for (size_t i = 0; i < t->count; i++)
            draws += t->y[i] == 1;
        for (size_t i = 0; i < t->count && draws > 318; i++)
            if (t->y[i] == 1) { t->y[i] = 0; draws--; }
        for (size_t i = 0; i < t->count && draws < 318; i++)
            if (t->y[i] != 1) { t->y[i] = 1; draws++; }
    }
}

static void scramble(Ml2Data *d, int lo, int hi)
{
    for (size_t i = 0; i < d->count; i++)
        if (d->season[i] >= lo && d->season[i] <= hi)
            d->y[i] = (d->y[i] + 1 + (int)(i % 2)) % 3;
}

static Ml2PipelineOptions g_pipeline;
static double g_grid[2] = { 0.01, 0.1 };

static AblOptions test_options(void)
{
    AblOptions o = abl_default_options();
    g_pipeline = ml2_default_pipeline_options();
    g_pipeline.lambdas = g_grid;
    g_pipeline.lambda_count = 2;
    g_pipeline.training.max_iterations = 120;
    o.resamples = 200;      /* the real run uses the default 2000; the tests recompute with the study's own count */
    o.pipeline = &g_pipeline;
    return o;
}

/* the main study, run once */
static Ml2Data g_parts[SPLIT_COUNT];
static AblStudy g_study;
static bool g_ready;
static char g_error[512];

static void ensure_study(void)
{
    if (g_ready)
        return;
    make_data(g_parts, 12345u, true, false);
    AblOptions o = test_options();
    int rc = abl_run(g_parts, &o, &g_study, g_error, sizeof g_error);
    CHECK(rc == 0, "the study must run: %s", g_error);
    g_ready = rc == 0;
}

/* ---- oracle ---- */

static double clampp(double p) { return p < 1e-15 ? 1e-15 : (p > 1.0 ? 1.0 : p); }

static double o_logloss(const double *p, const int *y, size_t n)
{
    double s = 0;
    for (size_t i = 0; i < n; i++)
        s -= log(clampp(p[i * 3 + y[i]]));
    return s / (double)n;
}

static double o_brier(const double *p, const int *y, size_t n)
{
    double s = 0;
    for (size_t i = 0; i < n; i++)
        for (int k = 0; k < 3; k++)
        {
            double d = p[i * 3 + k] - (y[i] == k ? 1.0 : 0.0);
            s += d * d;
        }
    return s / (double)n;
}

static int o_argmax(const double *p)
{
    int b = 0;
    if (p[1] > p[b]) b = 1;
    if (p[2] > p[b]) b = 2;
    return b;
}

static double o_auc(const double *p, const int *y, size_t n)
{
    double wins = 0;
    size_t pos = 0, neg = 0;
    for (size_t i = 0; i < n; i++)
    {
        if (y[i] != 1) { neg++; continue; }
        pos++;
        for (size_t j = 0; j < n; j++)
            if (y[j] != 1)
                wins += p[i * 3 + 1] > p[j * 3 + 1] ? 1.0 : (p[i * 3 + 1] == p[j * 3 + 1] ? 0.5 : 0.0);
    }
    return wins / ((double)pos * (double)neg);
}

static const double *g_sort_p;
static int cmp_draw_desc(const void *a, const void *b)
{
    size_t i = *(const size_t *)a, j = *(const size_t *)b;
    double pi = g_sort_p[i * 3 + 1], pj = g_sort_p[j * 3 + 1];
    if (pi > pj) return -1;
    if (pi < pj) return 1;
    return i < j ? -1 : (i > j ? 1 : 0);
}

/* quota rule: top ceil(0.265 n) by P(draw) are draws, the rest the larger of H and A (home on ties) */
static size_t o_quota(const double *p, const int *y, size_t n, double *precision, double *recall, double *accuracy)
{
    size_t k = (265 * n + 999) / 1000;
    size_t *order = malloc(n * sizeof *order);
    int *pred = malloc(n * sizeof *pred);
    for (size_t i = 0; i < n; i++) { order[i] = i; pred[i] = p[i * 3 + 2] > p[i * 3] ? 2 : 0; }
    g_sort_p = p;
    qsort(order, n, sizeof *order, cmp_draw_desc);
    for (size_t i = 0; i < k; i++)
        pred[order[i]] = 1;
    size_t tp = 0, actual = 0, correct = 0;
    for (size_t i = 0; i < n; i++)
    {
        tp += pred[i] == 1 && y[i] == 1;
        actual += y[i] == 1;
        correct += pred[i] == y[i];
    }
    *precision = k ? (double)tp / (double)k : 0.0;
    *recall = actual ? (double)tp / (double)actual : 0.0;
    *accuracy = (double)correct / (double)n;
    free(order); free(pred);
    return k;
}

static size_t rows_in(const AblVariantResult *r, int lo, int hi, size_t *idx)
{
    size_t n = 0;
    for (size_t i = 0; i < r->validation_rows; i++)
        if (r->season_of[i] >= lo && r->season_of[i] <= hi)
            idx[n++] = i;
    return n;
}

static void pull(const AblVariantResult *r, const size_t *idx, size_t n, int *y, double *p)
{
    for (size_t i = 0; i < n; i++)
    {
        y[i] = r->y[idx[i]];
        memcpy(p + i * 3, r->proba + idx[i] * 3, 3 * sizeof(double));
    }
}

/* ---- tests ---- */

static void expect_inputs(int id, const int *ranges, int range_count)
{
    Ml2FeatureSet set;
    int expected[ML2_WIDE], count = 0;
    for (int r = 0; r < range_count; r++)
        for (int i = ranges[2 * r]; i <= ranges[2 * r + 1]; i++)
            expected[count++] = i;

    CHECK(abl_variant_set(id, &set) == 0, "variant %d must have a feature set", id);
    CHECK(set.count == count, "variant %d: %d inputs, expected %d", id, set.count, count);
    for (int i = 0; i < count && i < set.count; i++)
        CHECK(set.input[i] == expected[i], "variant %d: input %d is %d, expected %d", id, i, set.input[i], expected[i]);
}

static void test_definitions(void)
{
    /* V1 = 0-21, DR = 22-27, GAP = 28-33, LOW = 34-39, H2H = 40-41, LG = 42, MKT = 43-45 */
    const int v1[] = { 0, 21 };
    const int add_dr[] = { 0, 27 }, add_gap[] = { 0, 21, 28, 33 }, add_low[] = { 0, 21, 34, 39 };
    const int add_h2h[] = { 0, 21, 40, 41 }, add_lg[] = { 0, 21, 42, 42 }, all43[] = { 0, 42 };
    const int m_dr[] = { 0, 21, 28, 42 }, m_gap[] = { 0, 27, 34, 42 }, m_low[] = { 0, 33, 40, 42 };
    const int m_h2h[] = { 0, 39, 42, 42 }, m_lg[] = { 0, 41 };
    const int mkt[] = { 43, 45 }, v1m[] = { 0, 21, 43, 45 }, all46[] = { 0, 45 };

    expect_inputs(1, v1, 1);
    expect_inputs(2, add_dr, 1);
    expect_inputs(3, add_gap, 2);
    expect_inputs(4, add_low, 2);
    expect_inputs(5, add_h2h, 2);
    expect_inputs(6, add_lg, 2);
    expect_inputs(7, all43, 1);
    expect_inputs(8, m_dr, 2);
    expect_inputs(9, m_gap, 2);
    expect_inputs(10, m_low, 2);
    expect_inputs(11, m_h2h, 2);
    expect_inputs(12, m_lg, 1);
    expect_inputs(13, v1, 1);
    expect_inputs(14, mkt, 1);
    expect_inputs(15, v1m, 2);
    expect_inputs(16, all43, 1);
    expect_inputs(17, all46, 1);
    expect_inputs(19, v1, 1);
    expect_inputs(20, v1m, 2);
    expect_inputs(21, all46, 1);

    Ml2FeatureSet set;
    CHECK(abl_variant_set(18, &set) != 0, "the raw odds benchmark has no feature set");
    CHECK(abl_variant(0) == NULL && abl_variant(22) == NULL, "ids outside 1..21 are rejected");

    static const AblPopulation pops[ABL_VARIANTS] = {
        ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL, ABL_POP_FULL,
        ABL_POP_ODDS, ABL_POP_ODDS, ABL_POP_ODDS, ABL_POP_ODDS, ABL_POP_ODDS, ABL_POP_NONE, ABL_POP_FROM2007, ABL_POP_FROM2007, ABL_POP_FROM2007 };
    for (int id = 1; id <= ABL_VARIANTS; id++)
        CHECK(abl_variant(id) != NULL && abl_variant(id)->id == id && abl_variant(id)->population == pops[id - 1], "variant %d population", id);

    /* the 18 pairs: A minus B, with their roles */
    static const int ab[ABL_PAIRS][2] = { {2,1},{3,1},{4,1},{5,1},{6,1},{7,8},{7,9},{7,10},{7,11},{7,12},{7,1},{15,13},{17,16},{14,13},{14,18},{17,18},{20,19},{21,19} };
    int roles[4] = {0};
    for (int p = 0; p < ABL_PAIRS; p++)
    {
        const AblPairDef *d = abl_pair(p);
        CHECK(d != NULL && d->a == ab[p][0] && d->b == ab[p][1], "pair %d must be %d vs %d", p + 1, ab[p][0], ab[p][1]);
        if (d)
            roles[d->role]++;
        /* A pair never mixes the odds-free full population with sensitivity rows, nor the 2007 rows with the others */
        if (d && d->role == ABL_ROLE_SENSITIVITY)
            CHECK(abl_variant(d->a)->population == ABL_POP_FROM2007 && abl_variant(d->b)->population == ABL_POP_FROM2007, "sensitivity pair %d stays in the 2007 population", p + 1);
        if (d && d->role == ABL_ROLE_DECISION)
            CHECK(abl_variant(d->a)->population == ABL_POP_FULL && abl_variant(d->b)->population == ABL_POP_FULL, "decision pair %d uses the full odds-free population", p + 1);
    }
    CHECK(roles[ABL_ROLE_DECISION] == 10 && roles[ABL_ROLE_INFO] == 1 && roles[ABL_ROLE_MARKET] == 5 && roles[ABL_ROLE_SENSITIVITY] == 2, "roles %d/%d/%d/%d", roles[0], roles[1], roles[2], roles[3]);
    CHECK(abl_pair(-1) == NULL && abl_pair(18) == NULL, "pair index range");
    CHECK(fabs(ABL_QUOTA - 0.265) < 1e-12, "the quota constant is 0.265");
    AblOptions defaults = abl_default_options();
    CHECK(defaults.resamples == 2000 && defaults.seed == 20261126u && defaults.selection_last_season == 2018 && defaults.check_quota_rate && !defaults.skip_sensitivity, "default options");
}

static void test_populations(void)
{
    ensure_study();
    if (!g_ready) return;

    size_t odds_rows = 0, rows2007 = 0, full = g_parts[SPLIT_TRAIN].count;
    for (size_t i = 0; i < full; i++)
    {
        odds_rows += g_parts[SPLIT_TRAIN].season[i] >= 2000;
        rows2007 += g_parts[SPLIT_TRAIN].season[i] >= 2007;
    }

    CHECK(odds_rows == 16 * ROWS_PER_SEASON && rows2007 == 9 * ROWS_PER_SEASON, "test data population counts");
    CHECK(g_study.full_train_rows == full && g_study.odds_train_rows == odds_rows && g_study.from2007_train_rows == rows2007,
          "population sizes %zu/%zu/%zu", g_study.full_train_rows, g_study.odds_train_rows, g_study.from2007_train_rows);

    for (int id = 1; id <= ABL_VARIANTS; id++)
    {
        const AblVariantResult *r = &g_study.variant[id - 1];
        const AblVariantDef *d = abl_variant(id);
        size_t expected = d->population == ABL_POP_FULL ? full : d->population == ABL_POP_ODDS ? odds_rows : d->population == ABL_POP_FROM2007 ? rows2007 : 0;

        CHECK(r->ran, "variant %d ran", id);
        CHECK(r->train_rows == expected, "variant %d: %zu training rows, expected %zu", id, r->train_rows, expected);

        /* identical validation rows for every variant, compared with the loaded validation split */
        CHECK(r->validation_rows == g_parts[SPLIT_VALIDATION].count, "variant %d: validation rows", id);
        bool same = r->validation_rows == g_parts[SPLIT_VALIDATION].count;
        for (size_t i = 0; same && i < r->validation_rows; i++)
            same = r->index[i] == i && r->y[i] == g_parts[SPLIT_VALIDATION].y[i] && r->season_of[i] == g_parts[SPLIT_VALIDATION].season[i] && r->day[i] == g_parts[SPLIT_VALIDATION].day[i];
        CHECK(same, "variant %d scored different validation rows", id);

        if (id == 18)
            CHECK(isnan(r->lambda) && r->features == 0, "the benchmark has no lambda and no inputs");
        else
            CHECK(isfinite(r->lambda) && (r->lambda == 0.01 || r->lambda == 0.1), "variant %d lambda %g is from the grid", id, r->lambda);
    }

    CHECK(g_study.variant[0].features == 22 && g_study.variant[6].features == 43 && g_study.variant[16].features == 46 && g_study.variant[13].features == 3, "feature counts");
    CHECK(g_study.selection_rows == 3 * ROWS_PER_SEASON && g_study.confirmation_rows == 2 * ROWS_PER_SEASON, "selection %zu / confirmation %zu rows", g_study.selection_rows, g_study.confirmation_rows);
}

static void test_quota(void)
{
    ensure_study();
    if (!g_ready) return;

    CHECK((265 * 200 + 999) / 1000 == 53, "oracle quota for n=200 is 53");

    for (int id = 1; id <= ABL_VARIANTS; id++)
    {
        const AblVariantResult *r = &g_study.variant[id - 1];
        for (int w = 0; w < ABL_W_COUNT; w++)
            CHECK(r->window[w].quota_draws == (265 * r->window[w].n + 999) / 1000, "variant %d window %d quota draws %zu for n=%zu", id, w, r->window[w].quota_draws, r->window[w].n);
        for (size_t k = 0; k < r->season_count; k++)
            CHECK(r->season[k].quota_draws == (265 * r->season[k].n + 999) / 1000, "variant %d season %d quota draws", id, r->season[k].season);
    }

    /* the quota does not follow the data: on data with another draw rate it is still 26.5% */
    Ml2Data other[SPLIT_COUNT];
    make_data(other, 777u, false, false);
    size_t draws = 0;
    for (size_t i = 0; i < other[SPLIT_TRAIN].count; i++)
        draws += other[SPLIT_TRAIN].y[i] == 1;
    long rounded = (long)floor((double)draws / (double)other[SPLIT_TRAIN].count * 1000.0 + 0.5);
    CHECK(rounded != 265, "this dataset must not have a 26.5%% draw rate (it has %ld per mille)", rounded);

    AblStudy s;
    char err[400] = "";
    AblOptions o = test_options();
    CHECK(abl_run(other, &o, &s, err, sizeof err) != 0 && strstr(err, "quota") != NULL, "a training draw rate far from 26.5%% must abort: %s", err);

    o.check_quota_rate = false;
    o.skip_sensitivity = true;
    CHECK(abl_run(other, &o, &s, err, sizeof err) == 0, "with the guard off the study runs: %s", err);
    if (s.variant[0].ran)
        for (int w = 0; w < ABL_W_COUNT; w++)
            CHECK(s.variant[0].window[w].quota_draws == (265 * s.variant[0].window[w].n + 999) / 1000, "the quota stays 26.5%% on other data");
    abl_study_free(&s);
    ml2_data_free_all(other);
}

static void test_metrics_oracle(void)
{
    ensure_study();
    if (!g_ready) return;

    static const int ids[] = { 1, 7, 14, 17, 18 };
    for (size_t t = 0; t < sizeof ids / sizeof ids[0]; t++)
    {
        const AblVariantResult *r = &g_study.variant[ids[t] - 1];
        size_t cap = r->validation_rows;
        size_t *idx = malloc(cap * sizeof *idx);
        int *y = malloc(cap * sizeof *y);
        double *p = malloc(cap * 3 * sizeof *p);

        for (int w = 0; w < ABL_W_COUNT; w++)
        {
            size_t n = w == ABL_W_SELECTION ? rows_in(r, -1000000, 2018, idx) : w == ABL_W_CONFIRMATION ? rows_in(r, 2019, 1000000, idx) : rows_in(r, -1000000, 1000000, idx);
            const AblWindow *x = &r->window[w];
            pull(r, idx, n, y, p);

            CHECK(x->n == n, "variant %d window %d: n %zu, expected %zu", ids[t], w, x->n, n);

            size_t correct = 0;
            int pred_draws = 0;
            for (size_t i = 0; i < n; i++)
            {
                correct += o_argmax(p + i * 3) == y[i];
                pred_draws += o_argmax(p + i * 3) == 1;
            }

            CHECK(fabs(x->argmax.accuracy - (double)correct / (double)n) < 1e-12, "variant %d window %d accuracy", ids[t], w);
            CHECK(fabs(x->argmax.log_loss - o_logloss(p, y, n)) < 1e-12, "variant %d window %d log loss %.9f vs %.9f", ids[t], w, x->argmax.log_loss, o_logloss(p, y, n));
            CHECK(fabs(x->argmax.brier - o_brier(p, y, n)) < 1e-12, "variant %d window %d Brier", ids[t], w);
            CHECK(fabs(x->draw_auc - o_auc(p, y, n)) < 1e-12, "variant %d window %d draw AUC", ids[t], w);
            CHECK(x->argmax.confusion[0][1] + x->argmax.confusion[1][1] + x->argmax.confusion[2][1] == (size_t)pred_draws, "variant %d window %d argmax draws", ids[t], w);

            double prec, rec, acc;
            size_t k = o_quota(p, y, n, &prec, &rec, &acc);
            CHECK(x->quota_draws == k, "variant %d window %d quota draws", ids[t], w);
            CHECK(fabs(x->quota.precision[1] - prec) < 1e-12 && fabs(x->quota.recall[1] - rec) < 1e-12, "variant %d window %d quota draw precision/recall", ids[t], w);
            CHECK(fabs(x->quota.accuracy - acc) < 1e-12, "variant %d window %d quota accuracy", ids[t], w);

            for (int c = 0; c < 3; c++)
            {
                Ml2CalGroup g[ML2_CAL_GROUPS];
                double gap = ml2_calibration(p, y, n, c, g);
                CHECK(fabs(x->calibration_gap[c] - gap) < 1e-12, "variant %d window %d calibration gap for class %d", ids[t], w, c);
            }
        }

        /* per season */
        for (size_t k = 0; k < r->season_count; k++)
        {
            int s = r->season[k].season;
            size_t n = rows_in(r, s, s, idx);
            pull(r, idx, n, y, p);
            CHECK(k == 0 || r->season[k - 1].season < s, "seasons ascend");
            CHECK(s >= VAL_FIRST && s <= VAL_LAST && n == ROWS_PER_SEASON && r->season[k].n == n, "variant %d season %d rows %zu", ids[t], s, r->season[k].n);
            CHECK(fabs(r->season[k].argmax.log_loss - o_logloss(p, y, n)) < 1e-12, "variant %d season %d log loss", ids[t], s);
        }
        CHECK(r->season_count == 5, "variant %d has %zu seasons", ids[t], r->season_count);

        free(idx); free(y); free(p);
    }
}

static void test_benchmark(void)
{
    ensure_study();
    if (!g_ready) return;

    const AblVariantResult *r = &g_study.variant[17];
    for (size_t i = 0; i < r->validation_rows; i++)
    {
        const double *w = g_parts[SPLIT_VALIDATION].x + i * ML2_WIDE;
        const double *p = r->proba + i * 3;
        CHECK(p[0] == w[43] && p[1] == w[44] && fabs(p[2] - (1.0 - w[43] - w[44])) < 1e-15, "benchmark row %zu is (ip_h, ip_d, 1 - ip_h - ip_d)", i);
        CHECK(fabs(p[0] + p[1] + p[2] - 1.0) < 1e-12 && p[2] > 0.0, "benchmark row %zu is a normalised probability triple", i);
    }
}

static void test_pairs(void)
{
    ensure_study();
    if (!g_ready) return;

    for (int p = 0; p < ABL_PAIRS; p++)
    {
        const AblPairDef *d = abl_pair(p);
        const AblPairResult *pr = &g_study.pair[p];
        const AblVariantResult *a = &g_study.variant[d->a - 1], *b = &g_study.variant[d->b - 1];
        size_t cap = a->validation_rows;
        size_t *idx = malloc(cap * sizeof *idx);
        int *y = malloc(cap * sizeof *y), *yb = malloc(cap * sizeof *yb), *day = malloc(cap * sizeof *day);
        double *pa = malloc(cap * 3 * sizeof *pa), *pb = malloc(cap * 3 * sizeof *pb);

        CHECK(pr->ran, "pair %d ran", p + 1);

        for (int w = 0; w < ABL_W_COUNT; w++)
        {
            size_t n = w == ABL_W_SELECTION ? rows_in(a, -1000000, 2018, idx) : w == ABL_W_CONFIRMATION ? rows_in(a, 2019, 1000000, idx) : rows_in(a, -1000000, 1000000, idx);
            pull(a, idx, n, y, pa);
            pull(b, idx, n, yb, pb);
            CHECK(memcmp(y, yb, n * sizeof(int)) == 0, "pair %d window %d: different rows", p + 1, w);
            CHECK(pr->paired[w].rows == n, "pair %d window %d rows %zu, expected %zu", p + 1, w, pr->paired[w].rows, n);
            CHECK(fabs(pr->paired[w].delta_log_loss - (o_logloss(pa, y, n) - o_logloss(pb, y, n))) < 1e-12, "pair %d window %d delta log loss is A minus B", p + 1, w);
            CHECK(fabs(pr->paired[w].delta_auc - (o_auc(pa, y, n) - o_auc(pb, y, n))) < 1e-12, "pair %d window %d delta draw AUC is A minus B", p + 1, w);
            CHECK(pr->paired[w].ll_lo <= pr->paired[w].delta_log_loss + 1e-9 && pr->paired[w].ll_hi >= pr->paired[w].delta_log_loss - 1e-9, "pair %d window %d interval brackets the estimate", p + 1, w);

            /* the same bootstrap, the documented seed and resample count */
            for (size_t i = 0; i < n; i++)
                day[i] = a->day[idx[i]];
            Ml2PairedResult again;
            CHECK(ml2_bootstrap_paired(pa, pb, y, day, n, g_study.options.resamples, g_study.options.seed, &again) == 0, "bootstrap again");
            CHECK(again.ll_lo == pr->paired[w].ll_lo && again.ll_hi == pr->paired[w].ll_hi && again.auc_lo == pr->paired[w].auc_lo && again.auc_hi == pr->paired[w].auc_hi && again.resamples == 200,
                  "pair %d window %d uses the study seed and 200 resamples", p + 1, w);
        }

        CHECK(pr->decision == ml2_keep_decision(&pr->paired[ABL_W_SELECTION]), "pair %d: the decision comes from the selection rows", p + 1);
        CHECK(pr->confirmation_agrees == ((pr->paired[ABL_W_SELECTION].delta_log_loss < 0) == (pr->paired[ABL_W_CONFIRMATION].delta_log_loss < 0)), "pair %d confirmation sign", p + 1);

        free(idx); free(y); free(yb); free(day); free(pa); free(pb);
    }

    /* known effects in the synthetic data: DR carries signal, GAP is noise; the market is informative */
    CHECK(g_study.pair[0].decision == ML2_KEEP && g_study.pair[0].paired[ABL_W_SELECTION].delta_log_loss < 0, "adding DR must be KEEP");
    CHECK(g_study.pair[5].decision == ML2_KEEP && g_study.pair[5].paired[ABL_W_SELECTION].delta_log_loss < 0, "removing DR from the 43-input model must hurt (KEEP)");
    CHECK(g_study.pair[1].decision == ML2_REJECT, "adding the noise group GAP must be REJECT");
    CHECK(g_study.pair[11].paired[ABL_W_SELECTION].delta_log_loss < 0, "the market improves V1 on matched rows");

    /* a decision pair is never fed by market or sensitivity rows */
    for (int p = 0; p < ABL_PAIRS; p++)
        if (abl_pair(p)->role == ABL_ROLE_DECISION)
            CHECK(abl_variant(abl_pair(p)->a)->population == ABL_POP_FULL, "decision pair %d population", p + 1);
}

static bool same_window(const AblWindow *a, const AblWindow *b)
{
    return memcmp(&a->argmax, &b->argmax, sizeof a->argmax) == 0 && memcmp(&a->quota, &b->quota, sizeof a->quota) == 0 &&
           a->n == b->n && a->quota_draws == b->quota_draws &&
           (a->draw_auc == b->draw_auc || (isnan(a->draw_auc) && isnan(b->draw_auc)));
}

static void test_selection_only_decisions(void)
{
    ensure_study();
    if (!g_ready) return;

    /* scrambling the CONFIRMATION seasons changes nothing that was decided on the selection rows */
    Ml2Data d[SPLIT_COUNT];
    AblStudy s;
    char err[400];
    AblOptions o = test_options();
    make_data(d, 12345u, true, false);
    scramble(&d[SPLIT_VALIDATION], 2019, 2020);
    CHECK(abl_run(d, &o, &s, err, sizeof err) == 0, "scrambled confirmation run: %s", err);

    bool confirmation_changed = false;
    for (int id = 1; id <= ABL_VARIANTS && s.variant[0].ran; id++)
    {
        const AblVariantResult *x = &g_study.variant[id - 1], *y = &s.variant[id - 1];
        CHECK(x->lambda == y->lambda || (isnan(x->lambda) && isnan(y->lambda)), "variant %d: lambda must not depend on the confirmation rows", id);
        CHECK(same_window(&x->window[ABL_W_SELECTION], &y->window[ABL_W_SELECTION]), "variant %d: selection metrics must not depend on the confirmation rows", id);
        confirmation_changed = confirmation_changed || !same_window(&x->window[ABL_W_CONFIRMATION], &y->window[ABL_W_CONFIRMATION]);
        if (id != 18)
            CHECK(memcmp(x->proba, y->proba, x->validation_rows * 3 * sizeof(double)) == 0, "variant %d: the fitted model must not depend on validation labels", id);
    }
    CHECK(confirmation_changed, "the confirmation metrics must change when the confirmation labels do");

    for (int p = 0; p < ABL_PAIRS && s.variant[0].ran; p++)
    {
        CHECK(g_study.pair[p].decision == s.pair[p].decision, "pair %d: the decision must not depend on the confirmation rows", p + 1);
        CHECK(g_study.pair[p].paired[ABL_W_SELECTION].delta_log_loss == s.pair[p].paired[ABL_W_SELECTION].delta_log_loss &&
              g_study.pair[p].paired[ABL_W_SELECTION].ll_lo == s.pair[p].paired[ABL_W_SELECTION].ll_lo, "pair %d: the selection bootstrap must not depend on the confirmation rows", p + 1);
    }
    abl_study_free(&s);
    ml2_data_free_all(d);

    /* scrambling the SELECTION seasons does change them (the test above is not vacuous) */
    make_data(d, 12345u, true, false);
    scramble(&d[SPLIT_VALIDATION], 2016, 2018);
    CHECK(abl_run(d, &o, &s, err, sizeof err) == 0, "scrambled selection run: %s", err);
    CHECK(!same_window(&g_study.variant[0].window[ABL_W_SELECTION], &s.variant[0].window[ABL_W_SELECTION]), "selection metrics follow the selection labels");
    CHECK(s.pair[0].decision != g_study.pair[0].decision || s.pair[0].paired[ABL_W_SELECTION].delta_log_loss != g_study.pair[0].paired[ABL_W_SELECTION].delta_log_loss, "decisions follow the selection labels");
    abl_study_free(&s);
    ml2_data_free_all(d);
}

static void test_test_rows_refused(void)
{
    Ml2Data d[SPLIT_COUNT];
    AblStudy s;
    char err[400] = "";
    AblOptions o = test_options();

    make_data(d, 12345u, true, true);
    CHECK(d[SPLIT_TEST].count > 0, "this dataset has test rows");
    CHECK(abl_run(d, &o, &s, err, sizeof err) != 0 && strstr(err, "Test rows") != NULL, "test rows in memory are refused: %s", err);
    for (int i = 0; i < ABL_VARIANTS; i++)
        CHECK(!s.variant[i].ran, "nothing may run when test rows are present");
    ml2_data_free_all(d);
}

static void test_matched_rows_guard(void)
{
    Ml2Data d[SPLIT_COUNT];
    AblStudy s;
    char err[400] = "";
    AblOptions o = test_options();

    /* a validation row without odds: a market variant cannot score it, so the study aborts instead of dropping the row */
    make_data(d, 12345u, true, false);
    d[SPLIT_VALIDATION].has_odds[10] = 0;
    d[SPLIT_VALIDATION].x[10 * ML2_WIDE + 43] = NAN;
    d[SPLIT_VALIDATION].x[10 * ML2_WIDE + 44] = NAN;
    d[SPLIT_VALIDATION].x[10 * ML2_WIDE + 45] = NAN;
    CHECK(abl_run(d, &o, &s, err, sizeof err) != 0 && strstr(err, "validation") != NULL, "a validation row without odds must abort: %s", err);
    ml2_data_free_all(d);

    /* odds flagged present but the implied draw probability missing: the raw odds benchmark must not score NaN */
    make_data(d, 12345u, true, false);
    d[SPLIT_VALIDATION].x[10 * ML2_WIDE + 44] = NAN;
    err[0] = 0;
    CHECK(abl_run(d, &o, &s, err, sizeof err) != 0, "a validation row with a missing implied probability must abort");
    ml2_data_free_all(d);

    /* empty sets */
    memset(d, 0, sizeof d);
    CHECK(abl_run(d, &o, &s, err, sizeof err) != 0, "empty data is refused");
}

static void test_sensitivity_isolation(void)
{
    ensure_study();
    if (!g_ready) return;

    AblStudy s;
    char err[400];
    AblOptions o = test_options();
    o.skip_sensitivity = true;
    CHECK(abl_run(g_parts, &o, &s, err, sizeof err) == 0, "run without sensitivity: %s", err);

    for (int id = 1; id <= ABL_VARIANTS; id++)
    {
        bool sensitivity = abl_variant(id)->population == ABL_POP_FROM2007;
        CHECK(s.variant[id - 1].ran == !sensitivity, "variant %d presence", id);
        if (!sensitivity)
            CHECK(memcmp(s.variant[id - 1].proba, g_study.variant[id - 1].proba, g_study.variant[id - 1].validation_rows * 3 * sizeof(double)) == 0, "variant %d is bitwise identical without the sensitivity variants", id);
    }

    for (int p = 0; p < ABL_PAIRS; p++)
    {
        bool sensitivity = abl_pair(p)->role == ABL_ROLE_SENSITIVITY;
        CHECK(s.pair[p].ran == !sensitivity, "pair %d presence", p + 1);
        if (!sensitivity)
            CHECK(memcmp(&s.pair[p].paired[ABL_W_SELECTION], &g_study.pair[p].paired[ABL_W_SELECTION], sizeof(Ml2PairedResult)) == 0 && s.pair[p].decision == g_study.pair[p].decision, "pair %d is identical without the sensitivity variants", p + 1);
    }
    abl_study_free(&s);
}

/* ---- output files ---- */

static char *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    size_t got = fread(b, 1, (size_t)n, f);
    b[got] = 0;
    fclose(f);
    if (size) *size = got;
    return b;
}

static size_t count_lines(const char *text)
{
    size_t n = 0;
    for (const char *p = text; *p; p++)
        n += *p == '\n';
    return n;
}

static size_t commas(const char *line_start, const char *line_end)
{
    size_t n = 0;
    for (const char *p = line_start; p < line_end; p++)
        n += *p == ',';
    return n;
}

static void csv_shape(const char *text, size_t expected_lines, const char *name)
{
    const char *p = text;
    const char *eol = strchr(p, '\n');
    size_t header = eol ? commas(p, eol) : 0;
    size_t lines = 0;

    while (*p)
    {
        eol = strchr(p, '\n');
        if (!eol) break;
        CHECK(commas(p, eol) == header, "%s line %zu has %zu commas, header has %zu", name, lines + 1, commas(p, eol), header);
        lines++;
        p = eol + 1;
    }
    CHECK(lines == expected_lines, "%s has %zu lines, expected %zu", name, lines, expected_lines);
}

/* field `column` (by header name) of the first line starting with `key` */
static bool csv_field(const char *text, const char *key, const char *column, char *out, size_t size)
{
    const char *eol = strchr(text, '\n');
    int col = -1, i = 0;
    const char *p = text;
    size_t clen = strlen(column);

    while (p < eol)
    {
        const char *q = p;
        while (q < eol && *q != ',') q++;
        if ((size_t)(q - p) == clen && strncmp(p, column, clen) == 0) col = i;
        i++;
        p = q < eol ? q + 1 : eol;
    }
    if (col < 0) return false;

    const char *line = strstr(text, key);
    while (line && line != text && line[-1] != '\n')
        line = strstr(line + 1, key);
    if (!line) return false;

    for (int k = 0; k < col; k++)
    {
        line = strchr(line, ',');
        if (!line) return false;
        line++;
    }
    const char *end = line;
    while (*end && *end != ',' && *end != '\n') end++;
    size_t len = (size_t)(end - line);
    if (len >= size) return false;
    memcpy(out, line, len);
    out[len] = 0;
    return true;
}

static void test_outputs(void)
{
    ensure_study();
    if (!g_ready) return;

    char err[300], path[200];
    CHECK(abl_write_reports(&g_study, TMP_PREFIX, err, sizeof err) == 0, "write reports: %s", err);

    static const char *const suffix[5] = { "_report.md", "_variants.csv", "_pairs.csv", "_seasons.csv", "_calibration.csv" };
    char *text[5];
    for (int k = 0; k < 5; k++)
    {
        snprintf(path, sizeof path, "%s%s", TMP_PREFIX, suffix[k]);
        text[k] = read_file(path, NULL);
        CHECK(text[k] != NULL && strlen(text[k]) > 100, "%s exists and is not empty", path);
        if (!text[k]) { text[k] = malloc(1); text[k][0] = 0; }
    }

    csv_shape(text[1], 1 + 21 * 3, "variants.csv");
    csv_shape(text[2], 1 + 18 * 3, "pairs.csv");
    csv_shape(text[3], 1 + 21 * 5, "seasons.csv");
    CHECK(count_lines(text[4]) > 21 * 3 * 3, "calibration.csv has rows for every variant, window and class");
    csv_shape(text[4], count_lines(text[4]), "calibration.csv");

    /* a few values are read back by column name (a swapped or dropped column would fail) */
    char f[64], expect[64];
    const AblWindow *w = &g_study.variant[0].window[ABL_W_SELECTION];
    CHECK(csv_field(text[1], "1,control_v1,full,22,1200,0.", "log_loss", f, sizeof f) || csv_field(text[1], "1,control_v1,full,22,1200,", "log_loss", f, sizeof f), "variants.csv has a control row");
    snprintf(expect, sizeof expect, "%.6f", w->argmax.log_loss);
    CHECK(strcmp(f, expect) == 0, "variants.csv log_loss %s vs %s", f, expect);
    CHECK(csv_field(text[1], "1,control_v1,full,22,1200,", "brier", f, sizeof f), "brier column");
    snprintf(expect, sizeof expect, "%.6f", w->argmax.brier);
    CHECK(strcmp(f, expect) == 0, "variants.csv brier %s vs %s", f, expect);
    CHECK(csv_field(text[1], "1,control_v1,full,22,1200,", "draw_auc", f, sizeof f), "draw_auc column");
    snprintf(expect, sizeof expect, "%.6f", w->draw_auc);
    CHECK(strcmp(f, expect) == 0, "variants.csv draw_auc %s vs %s", f, expect);
    CHECK(csv_field(text[1], "1,control_v1,full,22,1200,", "quota_draws", f, sizeof f) && (size_t)atoi(f) == w->quota_draws, "quota_draws column");
    CHECK(csv_field(text[1], "1,control_v1,full,22,1200,", "cal_gap_draw", f, sizeof f), "cal_gap_draw column");
    snprintf(expect, sizeof expect, "%.6f", w->calibration_gap[1]);
    CHECK(strcmp(f, expect) == 0, "variants.csv cal_gap_draw %s vs %s", f, expect);

    const AblPairResult *pr = &g_study.pair[0];
    CHECK(csv_field(text[2], "1,decision,2,v1+DR,1,control_v1", "delta_log_loss", f, sizeof f), "pairs.csv first row");
    snprintf(expect, sizeof expect, "%.6f", pr->paired[ABL_W_SELECTION].delta_log_loss);
    CHECK(strcmp(f, expect) == 0, "pairs.csv delta_log_loss %s vs %s", f, expect);
    CHECK(csv_field(text[2], "1,decision,2,v1+DR,1,control_v1", "decision", f, sizeof f) && strcmp(f, pr->decision == ML2_KEEP ? "KEEP" : "REJECT") == 0, "pairs.csv decision");

    CHECK(csv_field(text[3], "1,control_v1,2016,", "log_loss", f, sizeof f), "seasons.csv 2016 row");
    snprintf(expect, sizeof expect, "%.6f", g_study.variant[0].season[0].argmax.log_loss);
    CHECK(strcmp(f, expect) == 0, "seasons.csv log loss for 2016");

    CHECK(strstr(text[0], "Test rows in memory: 0") != NULL, "the report states that no test rows were used");
    CHECK(strstr(text[0], "NOT confirmed pre-match") != NULL, "the report does not call the odds pre-match");
    CHECK(strstr(text[0], "26.5%") != NULL && strstr(text[0], "Multiple comparisons") != NULL, "quota and multiple-comparison notes");
    for (int k = 0; k < 4; k++)       /* "provenance" and "info" contain nan/inf: look for numbers only */
        CHECK(strstr(text[k], " nan") == NULL && strstr(text[k], ",nan") == NULL && strstr(text[k], "-nan") == NULL &&
              strstr(text[k], ",inf,") == NULL && strstr(text[k], " inf ") == NULL && strstr(text[k], "-inf") == NULL,
              "no nan or inf value in output file %d", k);

    /* implied draw probability by era, recomputed */
    for (int e = 0; e < ABL_ERAS; e++)
    {
        double sum = 0, sq = 0;
        size_t n = 0;
        for (int sp = 0; sp < 2; sp++)
            for (size_t i = 0; i < g_parts[sp].count; i++)
                if (g_parts[sp].has_odds[i] && g_parts[sp].season[i] >= g_study.era[e].first_season && g_parts[sp].season[i] <= g_study.era[e].last_season)
                {
                    double v = g_parts[sp].x[i * ML2_WIDE + 44];
                    sum += v; sq += v * v; n++;
                }
        CHECK(n == g_study.era[e].rows && n > 0, "era %d rows", e);
        CHECK(fabs(sum / (double)n - g_study.era[e].implied_draw_mean) < 1e-12, "era %d implied draw mean", e);
        CHECK(fabs(sqrt(sq / (double)n - (sum / (double)n) * (sum / (double)n)) - g_study.era[e].implied_draw_sd) < 1e-9, "era %d implied draw sd", e);
    }

    /* determinism: a second full run writes byte-identical files */
    AblStudy again;
    AblOptions o = test_options();
    CHECK(abl_run(g_parts, &o, &again, err, sizeof err) == 0, "second run: %s", err);
    CHECK(abl_write_reports(&again, TMP_PREFIX "_b", err, sizeof err) == 0, "write second reports");
    for (int k = 0; k < 5; k++)
    {
        snprintf(path, sizeof path, "%s_b%s", TMP_PREFIX, suffix[k]);
        char *b = read_file(path, NULL);
        CHECK(b != NULL && strcmp(b, text[k]) == 0, "%s is byte-identical on a second run", suffix[k]);
        free(b);
        remove(path);
        snprintf(path, sizeof path, "%s%s", TMP_PREFIX, suffix[k]);
        remove(path);
        free(text[k]);
    }
    abl_study_free(&again);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    setvbuf(stdout, NULL, _IONBF, 0);

    run_test("variant and pair definitions", test_definitions);
    run_test("populations: training rows and identical validation rows", test_populations);
    run_test("fixed 26.5% quota", test_quota);
    run_test("metrics against an independent oracle", test_metrics_oracle);
    run_test("raw odds benchmark", test_benchmark);
    run_test("paired comparisons: orientation, bootstrap, decisions", test_pairs);
    run_test("decisions use the selection rows only", test_selection_only_decisions);
    run_test("test rows are refused", test_test_rows_refused);
    run_test("matched-row guards", test_matched_rows_guard);
    run_test("sensitivity variants do not touch the primary results", test_sensitivity_isolation);
    run_test("output files and determinism", test_outputs);

    abl_study_free(&g_study);
    ml2_data_free_all(g_parts);
    return test_summary();
}
