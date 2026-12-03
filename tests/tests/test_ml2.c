/*
 * Tests for the version-2 ML modules: ml2_dataset, ml2_model, ml2_metrics, ml2_pipeline,
 * and for LOGREG_MAX_FEATURES = 64.
 *
 * Main groups of checks:
 *  - REGRESSION: with the version-1 inputs and the version-1 protocol (selection on all
 *    validation rows) the new pipeline reproduces the version-1 pipeline, and the version-1
 *    pipeline reproduces numbers recorded from the code before LOGREG_MAX_FEATURES was raised
 *    from 32 to 64 (so the raise changed nothing);
 *  - LEAKAGE: nothing decided before the test set depends on test or confirmation data;
 *  - TEST GUARD: test rows are skipped unread unless asked for;
 *  - metrics, bootstrap and the keep/drop rule, with hand-computed cases.
 *
 * Usage:   test_ml2 [folder with the real matches.csv]
 * Exit code: 0 = all checks passed, 1 = at least one failed.
 */

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "feature_builder.h"
#include "feature_builder_v2.h"
#include "historical_data.h"
#include "logreg.h"
#include "market_features.h"
#include "ml2_dataset.h"
#include "ml2_metrics.h"
#include "ml2_model.h"
#include "ml2_pipeline.h"
#include "ml_dataset.h"
#include "ml_pipeline.h"
#include "test_util.h"

#define FEATURES_TMP "test_tmp_ml2_features.csv"
#define MARKET_TMP "test_tmp_ml2_market.csv"
#define MODEL_TMP "test_tmp_ml2_model.txt"

static const char *g_real_folder = "data/external/pl_history_dashboard";

/* Numbers recorded from the VERSION-1 code with LOGREG_MAX_FEATURES = 32 (grid {0, 1e-3}, train only). */
#define GOLDEN_TRAIN 8987
#define GOLDEN_VALIDATION 1828
#define GOLDEN_CHOSEN 0
#define GOLDEN_VAL_LL_0 0.97787823575798316
#define GOLDEN_VAL_LL_1 0.97793657962610059
#define GOLDEN_TRAIN_LL_0 1.0095246706655427
#define GOLDEN_VAL_ACC 0.53555798687089717
#define GOLDEN_WEIGHTS_ABS_SUM 3.0529426661066887
#define GOLDEN_W_0_0 -0.0080027880858549432
#define GOLDEN_W_1_3 0.0081753655830682295
#define GOLDEN_W_2_21 -0.043137835980669725
#define GOLDEN_BIAS_0 0.36033162816092812
#define GOLDEN_SUM_P0 810.60004725315514
#define GOLDEN_SUM_P1 486.87888702073309
#define GOLDEN_SUM_P2 530.5210657261116

/* ------------------------------------------------------------------ */
/* Helpers                                                            */
/* ------------------------------------------------------------------ */

static bool near(double a, double b, double tol)
{
    if (isnan(a) || isnan(b))
        return isnan(a) && isnan(b);
    return fabs(a - b) <= tol * (1.0 + fabs(b));
}

static bool bits_equal(double a, double b)
{
    return (isnan(a) && isnan(b)) || memcmp(&a, &b, sizeof a) == 0;
}

typedef struct { unsigned long long s; } Rng;

static unsigned rng_next(Rng *r)
{
    r->s ^= r->s << 13;
    r->s ^= r->s >> 7;
    r->s ^= r->s << 17;
    return (unsigned)(r->s >> 16);
}

static double rng_unit(Rng *r)
{
    return (double)(rng_next(r) % 1000003u) / 1000003.0;
}

static HistoricalMatch mk(const char *id, const char *date, const char *home, const char *away, int hg, int ag)
{
    HistoricalMatch m;
    memset(&m, 0, sizeof m);
    copy_text(m.match_id, sizeof m.match_id, id);
    copy_text(m.date, sizeof m.date, date);
    copy_text(m.home_team, sizeof m.home_team, home);
    copy_text(m.away_team, sizeof m.away_team, away);
    m.season_start = atoi(date);
    m.home_goals = hg;
    m.away_goals = ag;
    m.result = hg > ag ? 'H' : hg == ag ? 'D' : 'A';
    return m;
}

static long days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153L * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(long z, int *y, int *m, int *d)
{
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long yy = yoe + era * 400;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yy + (*m <= 2));
}

static int poisson(Rng *rng, double mean)
{
    double limit = exp(-mean), p = 1.0;
    int k = 0;

    do
    {
        k++;
        p *= rng_unit(rng);
    }
    while (p > limit && k < 12);

    return k - 1;
}

/* An 8-team league, a double round robin per season, strengths that drive the results; odds from season 2000 on. */
#define SYN_TEAMS 8
#define SYN_PER_SEASON 56

static size_t gen_league(unsigned seed, int first_season, int last_season, HistoricalMatch *out)
{
    Rng rng = { 0x9E3779B97F4A7C15ULL ^ ((unsigned long long)seed * 2654435761ULL) };
    double strength[SYN_TEAMS];
    size_t n = 0;

    for (int t = 0; t < SYN_TEAMS; t++)
        strength[t] = 2.0 * rng_unit(&rng) - 1.0;

    for (int season = first_season; season <= last_season; season++)
    {
        for (int round = 0; round < 14; round++)
        {
            int leg = round / 7, r = round % 7;

            for (int k = 0; k < SYN_TEAMS / 2; k++)
            {
                /* circle method */
                int a = k == 0 ? SYN_TEAMS - 1 : (r + k) % (SYN_TEAMS - 1);
                int b = (r + SYN_TEAMS - 1 - k) % (SYN_TEAMS - 1);
                int h = leg == 0 ? a : b, w = leg == 0 ? b : a;

                if (k == 0)
                {
                    a = SYN_TEAMS - 1;
                    b = r;
                    h = leg == 0 ? a : b;
                    w = leg == 0 ? b : a;
                }

                double diff = strength[h] - strength[w];
                int hg = poisson(&rng, 1.35 * exp(0.45 * diff + 0.1)), ag = poisson(&rng, 1.1 * exp(-0.45 * diff));
                int y, m, d;
                char date[DATE_SIZE], id[HIST_ID_SIZE], hn[TEAM_NAME_SIZE], an[TEAM_NAME_SIZE];

                civil_from_days(days_from_civil(season, 8, 14) + 7L * round, &y, &m, &d);
                snprintf(date, sizeof date, "%04d-%02d-%02d", y, m, d);
                snprintf(id, sizeof id, "Y%04u-%02u-%u", (unsigned)(season % 10000), (unsigned)(round % 100), (unsigned)(k % 10));
                snprintf(hn, sizeof hn, "S%d", h);
                snprintf(an, sizeof an, "S%d", w);
                out[n] = mk(id, date, hn, an, hg, ag);

                if (season >= 2000)
                {
                    double eh = exp(0.55 * diff), ea = exp(-0.55 * diff), ed = 1.0 + 0.4 * exp(-fabs(diff));
                    double s = eh + ea + ed, margin = 1.06;

                    out[n].has_odds = true;
                    out[n].odds_home = s / eh / margin;
                    out[n].odds_draw = s / ed / margin;
                    out[n].odds_away = s / ea / margin;
                }

                n++;
            }
        }
    }

    return n;
}

typedef struct
{
    Ml2Data parts[SPLIT_COUNT];
    FeatureRowV2 *rows;
    MarketRow *market;
    size_t count;
    HistoricalMatch *matches;
} Syn;

static bool syn_make(Syn *s, unsigned seed, int first, int last, const Ml2LoadOptions *options)
{
    size_t cap = (size_t)(last - first + 1) * SYN_PER_SEASON;
    char error[200];

    memset(s, 0, sizeof *s);
    s->matches = malloc(cap * sizeof *s->matches);

    if (s->matches == NULL)
        return false;

    size_t n = gen_league(seed, first, last, s->matches);

    if (feature2_build(s->matches, n, &s->rows, &s->count, NULL, error, sizeof error) != 0 ||
        market_build(s->matches, n, &s->market, &s->count, error, sizeof error) != 0)
    {
        CHECK(false, "synthetic build failed: %s", error);
        return false;
    }

    if (ml2_from_rows(s->rows, s->market, s->count, options, s->parts, NULL, error, sizeof error) != 0)
    {
        CHECK(false, "ml2_from_rows failed: %s", error);
        return false;
    }

    return true;
}

static void syn_free(Syn *s)
{
    ml2_data_free_all(s->parts);
    free(s->rows);
    free(s->market);
    free(s->matches);
    memset(s, 0, sizeof *s);
}

/* Deep copy of the parts (for mutation tests). */
static void copy_parts(const Ml2Data src[SPLIT_COUNT], Ml2Data dst[SPLIT_COUNT])
{
    memset(dst, 0, SPLIT_COUNT * sizeof dst[0]);

    for (int s = 0; s < SPLIT_COUNT; s++)
        for (size_t i = 0; i < src[s].count; i++)
            ml2_data_append(&dst[s], &src[s].x[i * ML2_WIDE], src[s].y[i], src[s].season[i], src[s].day[i], src[s].has_odds[i] != 0);
}

static int run(const Ml2Data parts[SPLIT_COUNT], unsigned mask, bool final, const Ml2PipelineOptions *o, Ml2Experiment *e)
{
    Ml2FeatureSet set;
    char error[200] = "";

    ml2_feature_set_from_groups(mask, &set);

    int rc = ml2_run_experiment(parts, &set, final, o, e, error, sizeof error);

    if (rc != 0)
        printf("    run failed: %s\n", error);

    return rc;
}

static bool same_model(const Ml2Model *a, const Ml2Model *b)
{
    if (a->set.count != b->set.count || a->regression.features != b->regression.features)
        return false;

    for (int k = 0; k < a->set.count; k++)
        if (a->set.input[k] != b->set.input[k] || !bits_equal(a->pre.fill[k], b->pre.fill[k]) ||
            !bits_equal(a->pre.mean[k], b->pre.mean[k]) || !bits_equal(a->pre.scale[k], b->pre.scale[k]))
            return false;

    for (int c = 0; c < 3; c++)
        for (size_t j = 0; j <= a->regression.features; j++)
            if (!bits_equal(a->regression.w[c][j], b->regression.w[c][j]))
                return false;

    return true;
}

/* ------------------------------------------------------------------ */
/* Tests                                                              */
/* ------------------------------------------------------------------ */

static void test_inputs_and_sets(void)
{
    CHECK(ml2_input_count() == ML2_WIDE && ML2_WIDE == 46 && ML2_ODDS_FREE_INPUTS == 43, "46 wide inputs, 43 odds-free");
    CHECK(LOGREG_MAX_FEATURES == 64 && ML2_WIDE <= LOGREG_MAX_FEATURES, "LOGREG_MAX_FEATURES must be 64");

    /* the first 22 inputs are exactly the version-1 inputs, in the same order */
    for (int k = 0; k < ML_INPUTS; k++)
        CHECK(strcmp(ml2_input_name(k), ml_input_name(k)) == 0 && ml2_input_group(k) == ML2_G_V1, "input %d is not the version-1 input %s", k, ml_input_name(k));

    for (int i = 0; i < ML2_WIDE; i++)
    {
        CHECK(ml2_input_by_name(ml2_input_name(i)) == i, "name lookup of %s", ml2_input_name(i));

        for (int j = i + 1; j < ML2_WIDE; j++)
            CHECK(strcmp(ml2_input_name(i), ml2_input_name(j)) != 0, "duplicate input name");
    }

    CHECK(ml2_input_by_name("nonsense") == -1 && ml2_input_by_name("h_n5") == -1 && ml2_input_by_name("result") == -1 &&
          ml2_input_by_name("overround") == -1 && ml2_input_by_name("has_odds") == -1, "diagnostics and the target are not inputs");

    struct { unsigned mask; int count; bool odds; } cases[] = {
        { ML2_MASK(ML2_G_V1), 22, false },
        { ML2_MASK(ML2_G_V1) | ML2_MASK(ML2_G_DR), 28, false },
        { ML2_MASK(ML2_G_V1) | ML2_MASK(ML2_G_GAP), 28, false },
        { ML2_MASK(ML2_G_V1) | ML2_MASK(ML2_G_LOW), 28, false },
        { ML2_MASK(ML2_G_V1) | ML2_MASK(ML2_G_H2H), 24, false },
        { ML2_MASK(ML2_G_V1) | ML2_MASK(ML2_G_LG), 23, false },
        { ML2_MASK_ODDS_FREE, 43, false },
        { ML2_MASK(ML2_G_MKT), 3, true },
        { ML2_MASK(ML2_G_V1) | ML2_MASK(ML2_G_MKT), 25, true },
        { ML2_MASK_ALL, 46, true },
    };

    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++)
    {
        Ml2FeatureSet set;

        CHECK(ml2_feature_set_from_groups(cases[c].mask, &set) == 0, "set %zu", c);
        CHECK(set.count == cases[c].count && ml2_feature_set_uses_odds(&set) == cases[c].odds, "set %zu: %d inputs, odds %d", c, set.count, ml2_feature_set_uses_odds(&set));

        for (int k = 1; k < set.count; k++)
            CHECK(set.input[k] > set.input[k - 1], "inputs must be ascending");
    }

    Ml2FeatureSet empty;
    CHECK(ml2_feature_set_from_groups(0, &empty) == -1, "an empty set is refused");
}

static void test_preprocessing(void)
{
    /* feature set of inputs 0 and 1; column 0: 1, 2, 3, missing; column 1: constant 5 */
    Ml2FeatureSet set = { 2, { 0, 1 } };
    Ml2Data d;
    double row[ML2_WIDE];

    memset(&d, 0, sizeof d);

    for (int i = 0; i < 4; i++)
    {
        for (int k = 0; k < ML2_WIDE; k++)
            row[k] = 100.0 + k;

        row[0] = i < 3 ? 1.0 + i : NAN;
        row[1] = 5.0;
        ml2_data_append(&d, row, i % 3, 2000, 1000 + i, true);
    }

    Ml2Pre pre;
    const Ml2Data *parts[] = { &d };

    CHECK(ml2_fit_pre(&pre, &set, parts, 1) == 0, "fit");
    CHECK(near(pre.fill[0], 2.0, 1e-12) && near(pre.mean[0], 2.0, 1e-12) && near(pre.scale[0], sqrt(0.5), 1e-12), "column 0: fill 2, mean 2, sd sqrt(0.5)");
    CHECK(near(pre.fill[1], 5.0, 1e-12) && near(pre.scale[1], 1.0, 1e-12), "a constant column gets scale 1");

    double out[2];
    ml2_transform_row(&pre, &set, &d.x[3 * ML2_WIDE], out);
    CHECK(near(out[0], 0.0, 1e-12) && near(out[1], 0.0, 1e-12), "a missing value becomes the mean, i.e. 0 after standardising");
    ml2_transform_row(&pre, &set, &d.x[0], out);
    CHECK(near(out[0], -1.0 / sqrt(0.5), 1e-12), "standardised value of 1: -1/sd, got %g", out[0]);

    /* a feature set with odds only uses rows with odds */
    d.has_odds[1] = 0;
    d.has_odds[2] = 0;

    Ml2FeatureSet mset = { 2, { 0, 44 } };
    Ml2Pre mpre;

    for (int i = 0; i < 4; i++)
        d.x[(size_t)i * ML2_WIDE + 44] = 0.1 * (i + 1);

    CHECK(ml2_fit_pre(&mpre, &mset, parts, 1) == 0, "fit with odds");
    CHECK(near(mpre.fill[1], (0.1 + 0.4) / 2, 1e-12), "the fill of an odds input comes from rows with odds only, got %g", mpre.fill[1]);
    /* column 0 has values 1, 2, 3, missing; only rows 0 and 3 have odds, so its fill is the value of row 0 alone */
    CHECK(near(mpre.fill[0], 1.0, 1e-12) && near(mpre.mean[0], 1.0, 1e-12), "the fill of an ordinary input also uses rows with odds only: fill %g, mean %g", mpre.fill[0], mpre.mean[0]);

    Ml2Matrix m;
    CHECK(ml2_matrix(&mpre, &mset, &d, &m) == 0 && m.n == 2 && m.index[0] == 0 && m.index[1] == 3, "the matrix keeps rows 0 and 3");
    ml2_matrix_free(&m);

    for (int i = 0; i < 4; i++)
        d.has_odds[i] = 0;

    CHECK(ml2_fit_pre(&mpre, &mset, parts, 1) == -1, "no row with odds: refused");

    free(d.x); free(d.y); free(d.season); free(d.day); free(d.has_odds);
}

static void test_logreg_wide(void)
{
    /* gradient check with 46 features: analytic against numeric differences */
    enum { F = 46, N = 120 };
    static double x[N * F];
    static int y[N];
    Rng rng = { 4242 };
    LogregModel model;
    double grad[3][LOGREG_MAX_FEATURES + 1];

    for (int i = 0; i < N; i++)
    {
        for (int j = 0; j < F; j++)
            x[i * F + j] = 2.0 * rng_unit(&rng) - 1.0;

        y[i] = (int)(rng_next(&rng) % 3);
    }

    logreg_init(&model, F);

    for (int k = 0; k < 3; k++)
        for (int j = 0; j <= F; j++)
            model.w[k][j] = 0.2 * (rng_unit(&rng) - 0.5);

    double lambda = 0.05;
    logreg_loss_and_gradient(&model, x, y, N, lambda, grad);

    int checks[][2] = { {0, 0}, {1, 17}, {2, 33}, {0, 40}, {1, 45}, {2, 46}, {0, 46} };

    for (size_t c = 0; c < sizeof checks / sizeof checks[0]; c++)
    {
        int k = checks[c][0], j = checks[c][1];
        double h = 1e-6, saved = model.w[k][j];

        model.w[k][j] = saved + h;
        double up = logreg_loss_and_gradient(&model, x, y, N, lambda, NULL);
        model.w[k][j] = saved - h;
        double down = logreg_loss_and_gradient(&model, x, y, N, lambda, NULL);
        model.w[k][j] = saved;

        CHECK(fabs((up - down) / (2 * h) - grad[k][j]) < 1e-6, "gradient [%d][%d]: analytic %g, numeric %g", k, j, grad[k][j], (up - down) / (2 * h));
    }

    /* training works up to 64 features and is refused for 65 */
    static double big[N * 65];
    char error[200] = "";
    LogregOptions o = logreg_default_options(0.01);
    LogregFit fit;

    o.max_iterations = 50;

    for (int i = 0; i < N * 65; i++)
        big[i] = 2.0 * rng_unit(&rng) - 1.0;

    CHECK(logreg_train(&model, big, y, N, 64, &o, &fit, error, sizeof error) == 0, "64 features must train: %s", error);
    CHECK(logreg_train(&model, big, y, N, 65, &o, &fit, error, sizeof error) == -1 && error[0] != '\0', "65 features must be refused");
}

static void test_synthetic_pipeline(void)
{
    Syn s;

    if (!syn_make(&s, 7, 1996, 2022, NULL))
        return;

    CHECK(s.parts[SPLIT_TEST].count == 0, "test rows are not loaded by default");
    CHECK(s.parts[SPLIT_TRAIN].count > 500 && s.parts[SPLIT_VALIDATION].count > 200, "the synthetic league has train and validation rows");

    Ml2PipelineOptions o = ml2_default_pipeline_options();
    Ml2Experiment e, e2;

    if (run(s.parts, ML2_MASK_ODDS_FREE, false, &o, &e) != 0)
    {
        syn_free(&s);
        return;
    }

    CHECK(e.grid_count == 6 && e.chosen < 6, "six lambdas, one chosen");
    CHECK(e.train_rows == s.parts[SPLIT_TRAIN].count && e.validation_rows == s.parts[SPLIT_VALIDATION].count, "an odds-free set uses every row");
    CHECK(e.selection_rows + e.confirmation_rows == e.validation_rows && e.selection_rows > 0 && e.confirmation_rows > 0, "selection + confirmation = validation");
    CHECK(e.selection.n == e.selection_rows && e.confirmation.n == e.confirmation_rows && e.validation.n == e.validation_rows, "metric sizes");
    CHECK(!e.test_evaluated && e.test_proba == NULL && e.test_rows == 0, "the test set is not evaluated without final");
    CHECK(strcmp(e.model.trained_on, "train") == 0 && e.model.set.count == 43, "model trained on train with 43 inputs");

    for (size_t g = 0; g < e.grid_count; g++)
        CHECK(e.grid[g].selection_log_loss >= e.grid[e.chosen].selection_log_loss - 1e-15, "the chosen lambda must have the lowest selection log loss");

    /* probabilities sum to 1 and agree with the saved-model prediction from the RAW row */
    bool sums = true, agree = true;

    for (size_t i = 0; i < e.validation_rows; i++)
    {
        double p[3];
        const double *w = &s.parts[SPLIT_VALIDATION].x[e.validation_index[i] * ML2_WIDE];

        ml2_model_proba(&e.model, w, p);
        sums = sums && fabs(e.validation_proba[i * 3] + e.validation_proba[i * 3 + 1] + e.validation_proba[i * 3 + 2] - 1.0) < 1e-12;

        for (int k = 0; k < 3; k++)
            agree = agree && near(p[k], e.validation_proba[i * 3 + (size_t)k], 1e-12);
    }

    CHECK(sums, "probabilities must sum to 1");
    CHECK(agree, "ml2_model_proba from the raw row must equal the pipeline's probabilities");

    /* the model has learned something: it beats the class frequencies of train */
    double prior[3] = {0, 0, 0}, prior_ll = 0;

    for (size_t i = 0; i < s.parts[SPLIT_TRAIN].count; i++)
        prior[s.parts[SPLIT_TRAIN].y[i]] += 1.0 / (double)s.parts[SPLIT_TRAIN].count;

    for (size_t i = 0; i < e.validation_rows; i++)
        prior_ll -= log(prior[e.validation_y[i]]) / (double)e.validation_rows;

    CHECK(e.validation.log_loss < prior_ll, "the model (%.4f) must beat the prior (%.4f) on this synthetic league", e.validation.log_loss, prior_ll);

    /* determinism */
    CHECK(run(s.parts, ML2_MASK_ODDS_FREE, false, &o, &e2) == 0, "second run");
    CHECK(same_model(&e.model, &e2.model) && e.chosen == e2.chosen && bits_equal(e.validation.log_loss, e2.validation.log_loss), "two runs must give identical results");
    ml2_experiment_free(&e2);

    /* a market set only uses rows with odds: the seasons before 2000 have none */
    Ml2Experiment em;

    if (run(s.parts, ML2_MASK(ML2_G_V1) | ML2_MASK(ML2_G_MKT), false, &o, &em) == 0)
    {
        size_t train_with_odds = 0;

        for (size_t i = 0; i < s.parts[SPLIT_TRAIN].count; i++)
            train_with_odds += s.parts[SPLIT_TRAIN].has_odds[i];

        CHECK(em.train_rows == train_with_odds && em.train_rows < s.parts[SPLIT_TRAIN].count, "market set: train rows are the rows with odds");
        CHECK(em.train_rows_without_odds == s.parts[SPLIT_TRAIN].count - train_with_odds && em.train_rows_without_odds > 0, "rows left out are reported");
        CHECK(em.validation_rows == s.parts[SPLIT_VALIDATION].count && em.validation_rows_without_odds == 0, "every validation row has odds");
        CHECK(em.validation_rows == e.validation_rows && em.validation_index[0] == e.validation_index[0], "same validation rows for paired comparisons");
        ml2_experiment_free(&em);
    }

    ml2_experiment_free(&e);
    syn_free(&s);
}

static void test_leakage(void)
{
    Syn s;

    if (!syn_make(&s, 9, 1996, 2022, NULL))
        return;

    /* a full copy with test rows loaded, to be able to mutate them */
    Ml2LoadOptions lo = ml2_default_load_options();
    Ml2Data full[SPLIT_COUNT];
    char error[200];

    lo.load_test = true;
    CHECK(ml2_from_rows(s.rows, s.market, s.count, &lo, full, NULL, error, sizeof error) == 0, "load with test rows");
    CHECK(full[SPLIT_TEST].count > 100, "the synthetic data reaches the test split");

    Ml2PipelineOptions o = ml2_default_pipeline_options();
    Ml2Experiment base, e;

    if (run(full, ML2_MASK_ODDS_FREE, false, &o, &base) != 0)
    {
        ml2_data_free_all(full);
        syn_free(&s);
        return;
    }

    /* the test rows were present but must not have been read */
    CHECK(!base.test_evaluated && base.test_proba == NULL && base.test_y == NULL, "test rows present, not evaluated");

    Ml2Data m[SPLIT_COUNT];
    Rng rng = { 99 };

    /* (a) scramble the TEST rows and the CONFIRMATION seasons (labels and values) */
    copy_parts(full, m);

    for (size_t i = 0; i < m[SPLIT_TEST].count; i++)
    {
        m[SPLIT_TEST].y[i] = (m[SPLIT_TEST].y[i] + 1) % 3;

        for (int k = 0; k < ML2_WIDE; k++)
            m[SPLIT_TEST].x[i * ML2_WIDE + (size_t)k] = 50.0 * rng_unit(&rng);
    }

    for (size_t i = 0; i < m[SPLIT_VALIDATION].count; i++)
    {
        if (m[SPLIT_VALIDATION].season[i] <= o.selection_last_season)
            continue;

        m[SPLIT_VALIDATION].y[i] = (m[SPLIT_VALIDATION].y[i] + 1) % 3;

        for (int k = 0; k < ML2_WIDE; k++)
            m[SPLIT_VALIDATION].x[i * ML2_WIDE + (size_t)k] = 50.0 * rng_unit(&rng);
    }

    CHECK(run(m, ML2_MASK_ODDS_FREE, false, &o, &e) == 0, "run with scrambled test and confirmation data");
    CHECK(same_model(&base.model, &e.model), "test and confirmation data changed the preprocessing or the weights");
    CHECK(e.chosen == base.chosen && bits_equal(e.selection.log_loss, base.selection.log_loss), "test and confirmation data changed the lambda or the selection result");

    for (size_t g = 0; g < 6; g++)
        CHECK(bits_equal(e.grid[g].selection_log_loss, base.grid[g].selection_log_loss), "grid entry %zu changed", g);

    CHECK(!bits_equal(e.confirmation.log_loss, base.confirmation.log_loss), "the confirmation result must react to its own data (else the test is vacuous)");
    ml2_experiment_free(&e);
    ml2_data_free_all(m);

    /* (b) scramble the SELECTION seasons: the preprocessing and all training losses are unchanged, the selection result changes */
    copy_parts(full, m);

    for (size_t i = 0; i < m[SPLIT_VALIDATION].count; i++)
    {
        if (m[SPLIT_VALIDATION].season[i] > o.selection_last_season)
            continue;

        m[SPLIT_VALIDATION].y[i] = (m[SPLIT_VALIDATION].y[i] + 2) % 3;
    }

    CHECK(run(m, ML2_MASK_ODDS_FREE, false, &o, &e) == 0, "run with scrambled selection labels");

    bool same_pre = true;

    for (int k = 0; k < base.model.set.count; k++)
        same_pre = same_pre && bits_equal(base.model.pre.fill[k], e.model.pre.fill[k]) && bits_equal(base.model.pre.mean[k], e.model.pre.mean[k]) &&
                   bits_equal(base.model.pre.scale[k], e.model.pre.scale[k]);

    CHECK(same_pre, "validation data changed the preprocessing");

    for (size_t g = 0; g < 6; g++)
        CHECK(bits_equal(e.grid[g].train_log_loss, base.grid[g].train_log_loss), "validation data changed the training of lambda %zu", g);

    CHECK(!bits_equal(e.selection.log_loss, base.selection.log_loss), "the selection result must react to its own labels");
    ml2_experiment_free(&e);
    ml2_data_free_all(m);

    /* (c) changing a TRAIN row does change the preprocessing and the weights */
    copy_parts(full, m);
    m[SPLIT_TRAIN].x[5] += 3.0;
    m[SPLIT_TRAIN].y[0] = (m[SPLIT_TRAIN].y[0] + 1) % 3;
    CHECK(run(m, ML2_MASK_ODDS_FREE, false, &o, &e) == 0, "run with a changed train row");
    CHECK(!same_model(&base.model, &e.model), "a changed train row must change the model (else the test is vacuous)");
    ml2_experiment_free(&e);
    ml2_data_free_all(m);

    ml2_experiment_free(&base);
    ml2_data_free_all(full);
    syn_free(&s);
}

static void test_final_and_guard(void)
{
    Syn s;
    Ml2LoadOptions lo = ml2_default_load_options();

    if (!syn_make(&s, 13, 1996, 2022, NULL))
        return;

    lo.load_test = true;

    Ml2Data full[SPLIT_COUNT];
    Ml2PipelineOptions o = ml2_default_pipeline_options();
    Ml2Experiment e, e2, none;
    char error[200];
    Ml2FeatureSet set;

    CHECK(ml2_from_rows(s.rows, s.market, s.count, &lo, full, NULL, error, sizeof error) == 0, "load with test");
    ml2_feature_set_from_groups(ML2_MASK_ODDS_FREE, &set);

    /* final without test rows is refused */
    CHECK(ml2_run_experiment(s.parts, &set, true, &o, &none, error, sizeof error) == -1 && error[0] != '\0', "final without test rows must be refused");

    if (run(full, ML2_MASK_ODDS_FREE, true, &o, &e) == 0)
    {
        CHECK(e.final && e.test_evaluated && e.test_rows == full[SPLIT_TEST].count && e.test.n == e.test_rows, "final evaluates the test rows");
        CHECK(strcmp(e.model.trained_on, "train+validation") == 0, "final model: train+validation");
        CHECK(e.model.last_season <= 2020 && e.model.first_season == full[SPLIT_TRAIN].season[0], "the final model has never seen a test season (last season %d)", e.model.last_season);
        CHECK(e.model.last_season >= 2016, "the final model has seen the validation seasons (last season %d)", e.model.last_season);

        /* the final preprocessing is exactly the fit on train + validation, which is not the fit on train alone */
        {
            const Ml2Data *both[] = { &full[SPLIT_TRAIN], &full[SPLIT_VALIDATION] };
            const Ml2Data *only[] = { &full[SPLIT_TRAIN] };
            Ml2Pre expected, train_only;
            bool same_both = true, same_only = true;

            CHECK(ml2_fit_pre(&expected, &set, both, 2) == 0 && ml2_fit_pre(&train_only, &set, only, 1) == 0, "reference fits");

            for (int k = 0; k < set.count; k++)
            {
                same_both = same_both && bits_equal(expected.fill[k], e.model.pre.fill[k]) && bits_equal(expected.mean[k], e.model.pre.mean[k]) && bits_equal(expected.scale[k], e.model.pre.scale[k]);
                same_only = same_only && bits_equal(train_only.mean[k], e.model.pre.mean[k]) && bits_equal(train_only.scale[k], e.model.pre.scale[k]);
            }

            CHECK(same_both, "the final preprocessing must be the fit on train + validation");
            CHECK(!same_only, "the final preprocessing must differ from the train-only fit");
        }

        /* the preprocessing of the final model comes from train+validation only: scrambling TEST changes neither it nor lambda nor weights */
        Ml2Data m[SPLIT_COUNT];
        Rng rng = { 5 };

        copy_parts(full, m);

        for (size_t i = 0; i < m[SPLIT_TEST].count; i++)
        {
            m[SPLIT_TEST].y[i] = (m[SPLIT_TEST].y[i] + 1) % 3;

            for (int k = 0; k < ML2_WIDE; k++)
                m[SPLIT_TEST].x[i * ML2_WIDE + (size_t)k] = 30.0 * rng_unit(&rng);
        }

        CHECK(run(m, ML2_MASK_ODDS_FREE, true, &o, &e2) == 0, "final run with scrambled test rows");
        CHECK(same_model(&e.model, &e2.model) && e.chosen == e2.chosen, "the test rows changed the final model");
        CHECK(!bits_equal(e.test.log_loss, e2.test.log_loss), "the test result must react to the test data (else the test is vacuous)");
        ml2_experiment_free(&e2);
        ml2_data_free_all(m);
        ml2_experiment_free(&e);
    }

    ml2_data_free_all(full);
    syn_free(&s);
}

/* Replaces the last character before the line end (the result letter) and a cell in the test-season rows. */
static void corrupt_test_rows(const char *in, const char *out)
{
    FILE *f = fopen(in, "rb"), *g = fopen(out, "wb");
    char line[4096];
    bool first = true;

    while (f != NULL && g != NULL && fgets(line, sizeof line, f) != NULL)
    {
        if (!first)
        {
            const char *c1 = strchr(line, ',');
            int season = c1 ? atoi(c1 + 1) : 0;

            if (feature_split_of(season) == SPLIT_TEST)
            {
                size_t len = strlen(line);

                while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
                    len--;

                if (len > 0)
                    line[len - 1] = 'Z';        /* an impossible result letter */

                /* and a non-numeric first model input */
                char *p = line;

                for (int commas = 0; commas < 7 && p != NULL; commas++)
                {
                    p = strchr(p, ',');

                    if (p != NULL)
                        p++;
                }

                if (p != NULL && p[0] >= '0' && p[0] <= '9')
                    p[0] = 'x';
            }
        }

        first = false;
        fputs(line, g);
    }

    if (f) fclose(f);
    if (g) fclose(g);
}

static void test_loader(void)
{
    Syn s;
    Ml2LoadOptions lo = ml2_default_load_options();
    char error[300];

    lo.load_test = true;

    if (!syn_make(&s, 17, 1996, 2022, &lo))
        return;

    CHECK(feature2_write_csv(FEATURES_TMP, s.rows, s.count, error, sizeof error) == 0, "write features");
    CHECK(market_write_csv(MARKET_TMP, s.market, s.count, error, sizeof error) == 0, "write market");

    /* the memory loader against the source rows, walked independently: labels, days, seasons, every input, the market inputs */
    {
        int cols[ML2_ODDS_FREE_INPUTS], nc = 0;
        size_t idx[SPLIT_COUNT] = {0, 0, 0};
        bool ok = true;

        for (int c = 0; c < FEATURE2_COLUMN_COUNT; c++)
            if (feature2_column_role(c) == FEATURE_ROLE_INPUT)
                cols[nc++] = c;

        CHECK(nc == ML2_ODDS_FREE_INPUTS, "43 input columns");

        for (size_t i = 0; i < s.count; i++)
        {
            const FeatureRowV2 *r = &s.rows[i];
            SplitId sp = feature_split_of(r->v1.season_start);

            if (!feature2_is_usable(r))
                continue;

            const Ml2Data *p = &s.parts[sp];
            size_t k = idx[sp]++;
            int y = 0, yr, mo, dy;

            if (k >= p->count)
            {
                ok = false;
                break;
            }

            sscanf(r->v1.date, "%d-%d-%d", &yr, &mo, &dy);
            y = r->v1.result == 'H' ? 0 : r->v1.result == 'D' ? 1 : 2;
            ok = ok && p->y[k] == y && p->season[k] == r->v1.season_start && p->day[k] == (int)days_from_civil(yr, mo, dy) &&
                 (p->has_odds[k] != 0) == s.market[i].has_odds;

            for (int j = 0; ok && j < ML2_ODDS_FREE_INPUTS; j++)
            {
                double v;
                bool has = feature2_value(r, cols[j], &v);
                double got = p->x[k * ML2_WIDE + (size_t)j];
                ok = has ? near(got, v, 1e-12) : isnan(got);
            }

            double mk3[3] = { s.market[i].ip_h, s.market[i].ip_d, s.market[i].ip_gap };

            for (int j = 0; ok && j < 3; j++)
                ok = near(p->x[k * ML2_WIDE + 43 + (size_t)j], mk3[j], 1e-12);
        }

        CHECK(ok && idx[SPLIT_TRAIN] == s.parts[SPLIT_TRAIN].count && idx[SPLIT_VALIDATION] == s.parts[SPLIT_VALIDATION].count &&
              idx[SPLIT_TEST] == s.parts[SPLIT_TEST].count, "the memory loader does not match the source rows");
    }

    /* file loader == memory loader */
    Ml2Data f[SPLIT_COUNT];
    Ml2LoadReport rep;

    CHECK(ml2_load(FEATURES_TMP, MARKET_TMP, &lo, f, &rep, error, sizeof error) == 0, "file load: %s", error);

    for (int sp = 0; sp < SPLIT_COUNT; sp++)
    {
        CHECK(f[sp].count == s.parts[sp].count, "split %d: %zu rows from the file, %zu from memory", sp, f[sp].count, s.parts[sp].count);

        bool same = f[sp].count == s.parts[sp].count;

        for (size_t i = 0; same && i < f[sp].count; i++)
        {
            same = f[sp].y[i] == s.parts[sp].y[i] && f[sp].season[i] == s.parts[sp].season[i] && f[sp].day[i] == s.parts[sp].day[i] &&
                   f[sp].has_odds[i] == s.parts[sp].has_odds[i];

            for (int k = 0; same && k < ML2_WIDE; k++)
                same = near(f[sp].x[i * ML2_WIDE + (size_t)k], s.parts[sp].x[i * ML2_WIDE + (size_t)k], 1e-8);
        }

        CHECK(same, "split %d: the file loader and the memory loader disagree", sp);
    }

    CHECK(rep.usable == f[0].count + f[1].count + f[2].count && rep.skipped_test_rows == 0, "report counts");
    ml2_data_free_all(f);

    /* the test guard: skipped unread */
    corrupt_test_rows(FEATURES_TMP, "test_tmp_ml2_features_bad.csv");

    Ml2LoadOptions guarded = ml2_default_load_options();

    CHECK(ml2_load("test_tmp_ml2_features_bad.csv", MARKET_TMP, &guarded, f, &rep, error, sizeof error) == 0,
          "test rows with a bad result letter and a bad number must be skipped unread: %s", error);
    CHECK(f[SPLIT_TEST].count == 0 && rep.skipped_test_rows > 100, "the test split is empty, %zu rows skipped", rep.skipped_test_rows);
    CHECK(f[SPLIT_TRAIN].count == s.parts[SPLIT_TRAIN].count && f[SPLIT_VALIDATION].count == s.parts[SPLIT_VALIDATION].count, "train and validation unaffected");
    ml2_data_free_all(f);

    CHECK(ml2_load("test_tmp_ml2_features_bad.csv", MARKET_TMP, &lo, f, &rep, error, sizeof error) == -1 && strstr(error, "line") != NULL,
          "with load_test the corrupt rows must be rejected with a line number (%s)", error);

    /* matched control: the filters only touch the train split */
    Ml2LoadOptions matched = ml2_default_load_options();
    size_t train_with_odds = 0, train_from_2007 = 0;

    matched.train_requires_odds = true;

    for (size_t i = 0; i < s.parts[SPLIT_TRAIN].count; i++)
    {
        train_with_odds += s.parts[SPLIT_TRAIN].has_odds[i];
        train_from_2007 += s.parts[SPLIT_TRAIN].season[i] >= 2007;
    }

    CHECK(ml2_load(FEATURES_TMP, MARKET_TMP, &matched, f, &rep, error, sizeof error) == 0, "matched load");
    CHECK(f[SPLIT_TRAIN].count == train_with_odds && rep.train_filtered == s.parts[SPLIT_TRAIN].count - train_with_odds, "train_requires_odds keeps exactly the rows with odds");
    CHECK(f[SPLIT_VALIDATION].count == s.parts[SPLIT_VALIDATION].count, "validation rows are never filtered");
    ml2_data_free_all(f);

    Ml2LoadOptions later = ml2_default_load_options();
    later.train_first_season = 2007;
    CHECK(ml2_load(FEATURES_TMP, MARKET_TMP, &later, f, &rep, error, sizeof error) == 0, "train_first_season load");
    CHECK(f[SPLIT_TRAIN].count == train_from_2007 && f[SPLIT_VALIDATION].count == s.parts[SPLIT_VALIDATION].count, "train_first_season only cuts the train split");

    bool all_late = true;

    for (size_t i = 0; i < f[SPLIT_TRAIN].count; i++)
        all_late = all_late && f[SPLIT_TRAIN].season[i] >= 2007;

    CHECK(all_late, "no train season before 2007");
    ml2_data_free_all(f);

    /* the train filters must not touch the other splits, even where they would match there:
       a cut-off inside the validation seasons, and validation/test rows without odds */
    {
        Ml2LoadOptions inside = ml2_default_load_options();
        Ml2LoadOptions both_filters = ml2_default_load_options();
        Ml2Data plain[SPLIT_COUNT], cut[SPLIT_COUNT], odds_cut[SPLIT_COUNT];
        MarketRow *holes = malloc(s.count * sizeof *holes);

        inside.load_test = true;
        inside.train_first_season = 2018;               /* later than the first validation seasons 2016 and 2017 */
        both_filters.load_test = true;
        both_filters.train_requires_odds = true;

        CHECK(holes != NULL, "memory");

        for (size_t i = 0; holes != NULL && i < s.count; i++)
        {
            holes[i] = s.market[i];

            if (holes[i].season_start >= 2016 && i % 5 == 0)
            {
                holes[i].has_odds = false;                  /* validation and test rows without odds */
                holes[i].ip_h = holes[i].ip_d = holes[i].ip_gap = NAN;
            }
        }

        CHECK(ml2_from_rows(s.rows, s.market, s.count, &lo, plain, NULL, error, sizeof error) == 0, "plain load");
        CHECK(ml2_from_rows(s.rows, s.market, s.count, &inside, cut, &rep, error, sizeof error) == 0, "cut-off load");
        CHECK(cut[SPLIT_VALIDATION].count == plain[SPLIT_VALIDATION].count && cut[SPLIT_TEST].count == plain[SPLIT_TEST].count,
              "a train cut-off inside the validation seasons must not drop validation or test rows (%zu of %zu)",
              cut[SPLIT_VALIDATION].count, plain[SPLIT_VALIDATION].count);
        CHECK(cut[SPLIT_TRAIN].count < plain[SPLIT_TRAIN].count, "the cut-off must drop train rows");

        if (holes != NULL)
        {
            CHECK(ml2_from_rows(s.rows, holes, s.count, &both_filters, odds_cut, &rep, error, sizeof error) == 0, "odds-hole load");

            size_t val_without = 0, val_plain_without = 0;

            for (size_t i = 0; i < odds_cut[SPLIT_VALIDATION].count; i++)
                val_without += !odds_cut[SPLIT_VALIDATION].has_odds[i];

            for (size_t i = 0; i < plain[SPLIT_VALIDATION].count; i++)
                val_plain_without += !plain[SPLIT_VALIDATION].has_odds[i];

            CHECK(odds_cut[SPLIT_VALIDATION].count == plain[SPLIT_VALIDATION].count && val_without > 0 && val_plain_without == 0,
                  "train_requires_odds must keep validation rows that have no odds (%zu rows, %zu without odds)",
                  odds_cut[SPLIT_VALIDATION].count, val_without);
            CHECK(odds_cut[SPLIT_TEST].count == plain[SPLIT_TEST].count, "nor test rows");
            ml2_data_free_all(odds_cut);
        }

        ml2_data_free_all(plain);
        ml2_data_free_all(cut);
        free(holes);
    }

    /* a market array that does not belong to the rows is refused; so is a market file with missing matches */
    {
        MarketRow *shifted = malloc(s.count * sizeof *shifted);
        Ml2Data tmp[SPLIT_COUNT];

        for (size_t i = 0; shifted != NULL && i < s.count; i++)
            shifted[i] = s.market[(i + 1) % s.count];

        CHECK(shifted != NULL && ml2_from_rows(s.rows, shifted, s.count, &lo, tmp, NULL, error, sizeof error) == -1 && strstr(error, "belongs") != NULL,
              "market rows of other matches must be refused (%s)", error);
        free(shifted);

        CHECK(market_write_csv(MARKET_TMP, s.market, s.count / 2, error, sizeof error) == 0, "write half market");
        CHECK(ml2_load(FEATURES_TMP, MARKET_TMP, &lo, tmp, &rep, error, sizeof error) == -1 && strstr(error, "not in the market file") != NULL,
              "a market file without some matches must be refused (%s)", error);
    }

    /* errors */
    CHECK(ml2_load("no_such_file.csv", NULL, NULL, f, &rep, error, sizeof error) == -1 && error[0] != '\0', "missing file");
    CHECK(ml2_load(FEATURES_TMP, "no_such_market.csv", NULL, f, &rep, error, sizeof error) == -1, "missing market file");

    /* a file without market data: no row has odds */
    CHECK(ml2_load(FEATURES_TMP, NULL, NULL, f, &rep, error, sizeof error) == 0, "load without market");

    bool none = true;

    for (size_t i = 0; i < f[SPLIT_TRAIN].count; i++)
        none = none && !f[SPLIT_TRAIN].has_odds[i] && isnan(f[SPLIT_TRAIN].x[i * ML2_WIDE + 44]);

    CHECK(none, "without a market file no row has odds");
    ml2_data_free_all(f);

    remove(FEATURES_TMP);
    remove("test_tmp_ml2_features_bad.csv");
    remove(MARKET_TMP);
    syn_free(&s);
}

static void test_model_file(void)
{
    Syn s;
    char error[300];

    if (!syn_make(&s, 21, 1996, 2022, NULL))
        return;

    Ml2PipelineOptions o = ml2_default_pipeline_options();
    Ml2Experiment e;
    static const double grid[] = { 1e-3 };

    o.lambdas = grid;
    o.lambda_count = 1;

    if (run(s.parts, ML2_MASK(ML2_G_V1) | ML2_MASK(ML2_G_DR) | ML2_MASK(ML2_G_MKT), false, &o, &e) != 0)
    {
        syn_free(&s);
        return;
    }

    snprintf(e.model.label, sizeof e.model.label, "roundtrip-test");

    Ml2Model back;

    CHECK(ml2_model_save(MODEL_TMP, &e.model, error, sizeof error) == 0, "save");
    CHECK(ml2_model_load(MODEL_TMP, &back, error, sizeof error) == 0, "load: %s", error);
    CHECK(same_model(&e.model, &back) && bits_equal(e.model.lambda, back.lambda) && strcmp(back.label, "roundtrip-test") == 0 &&
          strcmp(back.trained_on, "train") == 0 && back.first_season == e.model.first_season && back.last_season == e.model.last_season,
          "the loaded model differs from the saved one");

    bool same = true;

    for (size_t i = 0; i < s.parts[SPLIT_VALIDATION].count; i++)
    {
        double a[3], b[3];
        const double *w = &s.parts[SPLIT_VALIDATION].x[i * ML2_WIDE];

        ml2_model_proba(&e.model, w, a);
        ml2_model_proba(&back, w, b);

        for (int k = 0; k < 3; k++)
            same = same && bits_equal(a[k], b[k]);
    }

    CHECK(same, "the loaded model must predict exactly the same");

    /* the file names its features */
    FILE *f = fopen(MODEL_TMP, "rb");
    char text[20000];
    size_t len = f ? fread(text, 1, sizeof text - 1, f) : 0;

    text[len] = '\0';

    if (f)
        fclose(f);

    CHECK(strncmp(text, "football-logreg-v2\n", 19) == 0 && strstr(text, "feature h_dr5 ") != NULL && strstr(text, "feature ip_gap ") != NULL, "the file holds the feature names");

    /* damaged files are refused with a message */
    struct { const char *what; const char *from; const char *to; } damage[] = {
        { "wrong header", "football-logreg-v2", "football-logreg-v1" },
        { "unknown feature", "feature h_dr5 ", "feature h_dr99 " },
        { "unknown FIRST feature", "feature h_pts5 ", "feature h_pts99 " },
        { "duplicate feature (wrong order)", "feature h_dr5 ", "feature h_pts5 " },
        { "negative lambda", "lambda ", "lambda -" },
        { "bad feature count", "features ", "features 9999 " },
        { "bad weight", "weights 1 ", "weights 1 abc " },
        { "wrong class order", "weights 2 ", "weights 0 " },
    };

    for (size_t d = 0; d < sizeof damage / sizeof damage[0]; d++)
    {
        char bad[20000];
        char *at = strstr(text, damage[d].from);

        if (at == NULL)
        {
            CHECK(false, "damage %s: pattern not found", damage[d].what);
            continue;
        }

        size_t head = (size_t)(at - text), flen = strlen(damage[d].from);
        snprintf(bad, sizeof bad, "%.*s%s%s", (int)head, text, damage[d].to, at + flen);

        FILE *g = fopen(MODEL_TMP, "wb");
        fputs(bad, g);
        fclose(g);

        Ml2Model m;
        CHECK(ml2_model_load(MODEL_TMP, &m, error, sizeof error) == -1 && error[0] != '\0', "a model file with %s must be refused", damage[d].what);
    }

    /* truncated file */
    {
        FILE *g = fopen(MODEL_TMP, "wb");
        fwrite(text, 1, len / 2, g);
        fclose(g);

        Ml2Model m;
        CHECK(ml2_model_load(MODEL_TMP, &m, error, sizeof error) == -1, "a truncated model file must be refused");
    }

    CHECK(ml2_model_load("no_such_model.txt", &back, error, sizeof error) == -1, "missing model file");
    remove(MODEL_TMP);
    ml2_experiment_free(&e);
    syn_free(&s);
}

static void test_metrics(void)
{
    /* AUC: scores 0.1 0.4 0.35 0.8, positives are the last two: pairs (pos,neg): 0.35>0.1 yes, 0.35>0.4 no, 0.8>0.1 yes, 0.8>0.4 yes -> 3/4 */
    double score[] = { 0.1, 0.4, 0.35, 0.8 };
    unsigned char pos[] = { 0, 0, 1, 1 };

    CHECK(near(ml2_auc(score, pos, 4), 0.75, 1e-12), "AUC 0.75, got %g", ml2_auc(score, pos, 4));

    double tie_score[] = { 0.5, 0.5, 0.5, 0.5 };
    CHECK(near(ml2_auc(tie_score, pos, 4), 0.5, 1e-12), "all scores equal: AUC 0.5");

    double mixed[] = { 0.2, 0.5, 0.5, 0.9 };
    unsigned char pos2[] = { 0, 0, 1, 1 };       /* pos 0.5 vs neg 0.2: win, vs neg 0.5: tie; pos 0.9: two wins -> (1 + 0.5 + 2) / 4 */
    CHECK(near(ml2_auc(mixed, pos2, 4), 0.875, 1e-12), "AUC with a tie: 0.875, got %g", ml2_auc(mixed, pos2, 4));

    unsigned char all_neg[] = { 0, 0, 0, 0 };
    CHECK(isnan(ml2_auc(score, all_neg, 4)), "AUC of one class only is undefined");
    CHECK(near(ml2_auc(score, pos, 4), 1.0 - ml2_auc((double[]){ -0.1, -0.4, -0.35, -0.8 }, pos, 4), 1e-12), "negating the scores flips the AUC");

    /* draw AUC from probabilities */
    double proba[] = { 0.5, 0.1, 0.4,   0.4, 0.3, 0.3,   0.2, 0.6, 0.2,   0.3, 0.2, 0.5 };
    int y[] = { 0, 1, 1, 2 };            /* draws are rows 1 and 2 with P(D) 0.3 and 0.6; non-draws 0.1 and 0.2 -> all four pairs won */
    CHECK(near(ml2_draw_auc(proba, y, 4), 1.0, 1e-12), "draw AUC 1.0, got %g", ml2_draw_auc(proba, y, 4));

    /* quota rule */
    CHECK(ml2_quota_count(10, 0.0) == 0 && ml2_quota_count(10, 1.0) == 10 && ml2_quota_count(10, 0.25) == 3 && ml2_quota_count(10, 0.3) == 3 &&
          ml2_quota_count(10, 0.31) == 4 && ml2_quota_count(1828, 0.265) == 485, "quota counts (ceiling)");

    double q[] = { 0.6, 0.1, 0.3,    /* argmax H */
                   0.1, 0.5, 0.4,    /* highest P(D) */
                   0.2, 0.2, 0.6,    /* argmax A */
                   0.3, 0.4, 0.3,    /* second highest P(D) */
                   0.4, 0.2, 0.4,    /* H/A tie: home */
                   0.3, 0.4, 0.3 };  /* P(D) tie with row 3: the lower row number wins */
    int pred[6];

    ml2_quota_predictions(q, 6, 2.0 / 6.0, pred);
    CHECK(pred[0] == 0 && pred[1] == 1 && pred[2] == 2 && pred[3] == 1 && pred[4] == 0 && pred[5] == 0, "quota 2/6: draws for rows 1 and 3 (tie to the lower row), got %d %d %d %d %d %d", pred[0], pred[1], pred[2], pred[3], pred[4], pred[5]);

    ml2_quota_predictions(q, 6, 0.0, pred);
    CHECK(pred[0] == 0 && pred[1] == 2 && pred[2] == 2 && pred[3] == 0 && pred[4] == 0 && pred[5] == 0, "quota 0 predicts no draw (larger of H and A, home on a tie)");

    int draws = 0;
    ml2_quota_predictions(q, 6, 1.0, pred);

    for (int i = 0; i < 6; i++)
        draws += pred[i] == 1;

    CHECK(draws == 6, "quota 1 predicts only draws");

    /* calibration: 20 rows, probabilities 0.05 .. 1.00; observed hits chosen by hand */
    double cp[60];
    int cy[20];

    for (int i = 0; i < 20; i++)
    {
        cp[i * 3] = 0.05 * (i + 1);
        cp[i * 3 + 1] = 0.5 * (1.0 - cp[i * 3]);
        cp[i * 3 + 2] = 0.5 * (1.0 - cp[i * 3]);
        cy[i] = (i % 4 == 3 || i == 18) ? 0 : 1;        /* class 0 (home win) occurs for i = 3, 7, 11, 15, 18, 19 */
    }

    Ml2CalGroup g[ML2_CAL_GROUPS];
    double gap = ml2_calibration(cp, cy, 20, 0, g);

    /* sorted ascending by P(H): rows 0..19; group b = rows 2b, 2b+1; hits: rows 3, 7, 11, 15, 18, 19 */
    double want_obs[10] = { 0, 0.5, 0, 0.5, 0, 0.5, 0, 0.5, 0, 1.0 };
    bool ok = true;
    double want_gap = 0;

    for (int b = 0; b < 10; b++)
    {
        double mean_p = 0.05 * (2 * b + 1) + 0.025;      /* mean of 0.05(2b+1) and 0.05(2b+2) */
        ok = ok && g[b].n == 2 && near(g[b].observed, want_obs[b], 1e-12) && near(g[b].mean_predicted, mean_p, 1e-12);
        want_gap += fabs(want_obs[b] - mean_p) * 2.0 / 20.0;
    }

    CHECK(ok, "calibration groups of the home-win probability");
    CHECK(near(gap, want_gap, 1e-12), "mean absolute gap %g, expected %g", gap, want_gap);

    /* the three classes sum: group sizes cover every row */
    size_t covered = 0;
    ml2_calibration(cp, cy, 20, 1, g);

    for (int b = 0; b < 10; b++)
        covered += g[b].n;

    CHECK(covered == 20, "all rows in a group");
    CHECK(isnan(ml2_calibration(cp, cy, 0, 0, g)), "no rows: NAN");
}

static void make_pair(size_t n, double skill, unsigned seed, double *pa, double *pb, int *y, int *day, int rows_per_day)
{
    Rng rng = { 1000 + seed };

    for (size_t i = 0; i < n; i++)
    {
        y[i] = (int)(rng_next(&rng) % 3);
        day[i] = 1000 + (int)(i / (size_t)rows_per_day);

        double a[3] = { 0.3, 0.3, 0.3 };

        a[y[i]] += skill * (0.2 + 1.6 * rng_unit(&rng));   /* A knows the result a little, by a varying amount; B knows nothing */
        double s = a[0] + a[1] + a[2];

        for (int k = 0; k < 3; k++)
        {
            pa[i * 3 + (size_t)k] = a[k] / s;
            pb[i * 3 + (size_t)k] = 1.0 / 3.0;
        }
    }
}

static void test_bootstrap(void)
{
    enum { N = 600 };
    static double pa[N * 3], pb[N * 3];
    static int y[N], day[N];
    Ml2PairedResult r, r2, r3;

    /* identical models: every difference is 0 */
    make_pair(N, 0.0, 1, pa, pb, y, day, 3);
    CHECK(ml2_bootstrap_paired(pa, pa, y, day, N, 500, 7, &r) == 0, "bootstrap");
    CHECK(near(r.delta_log_loss, 0, 1e-12) && near(r.ll_lo, 0, 1e-12) && near(r.ll_hi, 0, 1e-12) && near(r.delta_auc, 0, 1e-12) && near(r.auc_lo, 0, 1e-12) && near(r.auc_hi, 0, 1e-12),
          "identical models: all differences are zero");
    CHECK(ml2_keep_decision(&r) == ML2_REJECT, "no difference: reject");
    CHECK(r.rows == N && r.blocks == N / 3 && r.resamples == 500, "blocks are the distinct dates: %zu", r.blocks);

    /* a model that knows the result beats a flat one: log loss lower, interval below 0 */
    make_pair(N, 0.4, 2, pa, pb, y, day, 3);
    CHECK(ml2_bootstrap_paired(pa, pb, y, day, N, 500, 7, &r) == 0, "bootstrap");
    CHECK(r.delta_log_loss < -0.05 && r.ll_hi < 0 && r.ll_lo <= r.delta_log_loss + 1e-9 && r.ll_hi >= r.delta_log_loss - 1e-9, "A clearly better: delta %g, interval [%g, %g]", r.delta_log_loss, r.ll_lo, r.ll_hi);

    /* the flat model has a constant P(D): its draw AUC is 0.5; A's is above 0.5 */
    CHECK(near(ml2_draw_auc(pb, y, N), 0.5, 1e-12) && r.delta_auc > 0.1 && r.auc_lo > 0, "draw AUC gain: %g [%g, %g]", r.delta_auc, r.auc_lo, r.auc_hi);
    CHECK(ml2_keep_decision(&r) == ML2_KEEP, "a clearly better model is kept");

    /* swapping the models flips the signs */
    CHECK(ml2_bootstrap_paired(pb, pa, y, day, N, 500, 7, &r2) == 0 && near(r2.delta_log_loss, -r.delta_log_loss, 1e-12) && near(r2.delta_auc, -r.delta_auc, 1e-12) && r2.ll_lo > 0, "swapped models: opposite sign");
    CHECK(ml2_keep_decision(&r2) == ML2_REJECT, "a worse model is rejected");

    /* determinism and the seed */
    CHECK(ml2_bootstrap_paired(pa, pb, y, day, N, 500, 7, &r3) == 0 && bits_equal(r3.ll_lo, r.ll_lo) && bits_equal(r3.ll_hi, r.ll_hi) && bits_equal(r3.auc_lo, r.auc_lo) && bits_equal(r3.auc_hi, r.auc_hi),
          "the same seed must give the same interval");
    CHECK(ml2_bootstrap_paired(pa, pb, y, day, N, 500, 8, &r3) == 0 && (!bits_equal(r3.ll_lo, r.ll_lo) || !bits_equal(r3.ll_hi, r.ll_hi)), "another seed must give another resample");

    /* dates are resampled as blocks: one date for all rows gives a single block and a zero-width interval */
    static int one_day[N];

    for (int i = 0; i < N; i++)
        one_day[i] = 5000;

    CHECK(ml2_bootstrap_paired(pa, pb, y, one_day, N, 200, 7, &r3) == 0 && r3.blocks == 1, "one date is one block");
    CHECK(near(r3.ll_lo, r3.delta_log_loss, 1e-12) && near(r3.ll_hi, r3.delta_log_loss, 1e-12), "one block: every resample is the whole data");

    /* resampling whole dates gives a WIDER interval than resampling single matches when the matches of a date share their error */
    static double pc[N * 3], pd[N * 3];
    static int yc[N], dayc[N], day_single[N];

    for (int i = 0; i < N; i++)
    {
        int d = i / 30;                               /* 30 matches per date, the whole date is "easy" or "hard" for A */
        yc[i] = i % 3;
        dayc[i] = 2000 + d;
        day_single[i] = 3000 + i;

        double a = (d % 2 == 0) ? 0.8 : -0.15;        /* even dates: A knows the result, odd dates: A is slightly wrong */

        for (int k = 0; k < 3; k++)
        {
            double v = (k == yc[i]) ? 0.3 + a : 0.3;

            if (v < 0.02)
                v = 0.02;

            pc[i * 3 + k] = v;
            pd[i * 3 + k] = 1.0;
        }

        double sc = pc[i * 3] + pc[i * 3 + 1] + pc[i * 3 + 2];

        for (int k = 0; k < 3; k++)
        {
            pc[i * 3 + k] /= sc;
            pd[i * 3 + k] = 1.0 / 3.0;
        }
    }

    Ml2PairedResult by_date, by_match;

    CHECK(ml2_bootstrap_paired(pc, pd, yc, dayc, N, 1000, 3, &by_date) == 0 && ml2_bootstrap_paired(pc, pd, yc, day_single, N, 1000, 3, &by_match) == 0, "bootstrap by date and by match");
    CHECK(by_date.blocks == 20 && by_match.blocks == N, "20 dates, 600 single matches");
    CHECK(by_date.ll_hi - by_date.ll_lo > 2.0 * (by_match.ll_hi - by_match.ll_lo), "date blocks widen the interval: %g against %g", by_date.ll_hi - by_date.ll_lo, by_match.ll_hi - by_match.ll_lo);
    CHECK(near(by_date.delta_log_loss, by_match.delta_log_loss, 1e-12), "the point estimate does not depend on the blocks");

    /* the interval is the 2.5% / 97.5% percentile of the resamples. With 3 dates of one match each, a resample mean is the
       mean of three draws; the extreme values (all three draws the same date) have probability 1/27 = 3.7%, which is more than
       2.5%, so the 2.5% and 97.5% percentiles are EXACTLY the smallest and the largest single-date difference
       (a 5% / 95% interval would not be). */
    {
        double a3[9] = { 0.6, 0.2, 0.2,   0.25, 0.5, 0.25,   0.3, 0.3, 0.4 };
        double b3[9] = { 1.0 / 3, 1.0 / 3, 1.0 / 3,   1.0 / 3, 1.0 / 3, 1.0 / 3,   1.0 / 3, 1.0 / 3, 1.0 / 3 };
        int y3[3] = { 0, 1, 2 };
        int day3[3] = { 100, 200, 300 };
        double d0 = -log(0.6) - log(3.0), d1 = -log(0.5) - log(3.0), d2 = -log(0.4) - log(3.0);   /* loss of A minus loss of B */
        double dmin = d0 < d1 ? (d0 < d2 ? d0 : d2) : (d1 < d2 ? d1 : d2);
        double dmax = d0 > d1 ? (d0 > d2 ? d0 : d2) : (d1 > d2 ? d1 : d2);
        Ml2PairedResult r4;

        CHECK(ml2_bootstrap_paired(a3, b3, y3, day3, 3, 4000, 11, &r4) == 0 && r4.blocks == 3, "three dates, three blocks");
        CHECK(near(r4.delta_log_loss, (d0 + d1 + d2) / 3.0, 1e-12), "point estimate is the mean of the three differences");
        CHECK(near(r4.ll_lo, dmin, 1e-12), "2.5%% percentile must be the smallest date difference %.6f, got %.6f", dmin, r4.ll_lo);
        CHECK(near(r4.ll_hi, dmax, 1e-12), "97.5%% percentile must be the largest date difference %.6f, got %.6f", dmax, r4.ll_hi);
    }

    CHECK(ml2_bootstrap_paired(pa, pb, y, day, 0, 100, 1, &r3) == -1 && ml2_bootstrap_paired(pa, pb, y, day, N, 0, 1, &r3) == -1, "empty input is refused");
}

static void test_keep_rule(void)
{
    Ml2PairedResult r;
    double nan = NAN;

    /* log loss clearly better */
    r = (Ml2PairedResult){ 0, 0, 0, 0, -0.01, -0.02, -0.001, 0.00, -0.01, 0.01 };
    CHECK(ml2_keep_decision(&r) == ML2_KEEP, "interval of delta log loss below 0: keep");

    /* log loss interval touches 0 */
    r = (Ml2PairedResult){ 0, 0, 0, 0, -0.01, -0.02, 0.0, 0.00, -0.01, 0.01 };
    CHECK(ml2_keep_decision(&r) == ML2_REJECT, "interval touching 0 is not entirely below 0: reject");

    /* AUC clearly better, log loss not worse */
    r = (Ml2PairedResult){ 0, 0, 0, 0, -0.002, -0.01, 0.005, 0.02, 0.005, 0.04 };
    CHECK(ml2_keep_decision(&r) == ML2_KEEP, "AUC interval above 0 and log loss not worse: keep");

    /* AUC clearly better but log loss worse */
    r = (Ml2PairedResult){ 0, 0, 0, 0, 0.003, -0.01, 0.01, 0.02, 0.005, 0.04 };
    CHECK(ml2_keep_decision(&r) == ML2_REJECT, "AUC gain with a worse log loss: reject");

    /* AUC interval touches 0 */
    r = (Ml2PairedResult){ 0, 0, 0, 0, -0.002, -0.01, 0.005, 0.02, 0.0, 0.04 };
    CHECK(ml2_keep_decision(&r) == ML2_REJECT, "AUC interval touching 0: reject");

    /* neither */
    r = (Ml2PairedResult){ 0, 0, 0, 0, 0.0, -0.01, 0.01, 0.0, -0.02, 0.02 };
    CHECK(ml2_keep_decision(&r) == ML2_REJECT, "no evidence: reject");

    /* undefined values never keep */
    r = (Ml2PairedResult){ 0, 0, 0, 0, nan, nan, nan, nan, nan, nan };
    CHECK(ml2_keep_decision(&r) == ML2_REJECT, "undefined intervals: reject");
}

/* The version-1 pipeline and the version-2 pipeline on the real data, against the recorded numbers. */
static void test_regression_real(void)
{
    char path[400], error[300];
    HistoricalMatch *matches = NULL;
    size_t n = 0;
    HistoricalLoadReport lr;

    snprintf(path, sizeof path, "%s/matches.csv", g_real_folder);

    FILE *f = fopen(path, "rb");

    if (f == NULL)
    {
        printf("    (real matches.csv not found at %s: regression checks skipped)\n", path);
        return;
    }

    fclose(f);

    if (historical_load_matches(path, &matches, &n, &lr, error, sizeof error) != 0)
    {
        CHECK(false, "cannot load real matches: %s", error);
        return;
    }

    static const double grid[] = { 0.0, 1e-3 };

    /* VERSION 1, untouched modules, compiled with LOGREG_MAX_FEATURES = 64 */
    FeatureRow *v1rows = NULL;
    size_t v1n = 0;
    MlData v1parts[SPLIT_COUNT];
    MlExperiment v1;
    MlPipelineOptions v1o = ml_default_pipeline_options();

    CHECK(feature_build(matches, n, &v1rows, &v1n, NULL, error, sizeof error) == 0, "feature_build");
    ml_from_feature_rows(v1rows, v1n, v1parts, NULL);
    v1o.lambdas = grid;
    v1o.lambda_count = 2;
    CHECK(ml_run_experiment(v1parts, false, &v1o, &v1, error, sizeof error) == 0, "version-1 experiment: %s", error);

    CHECK(v1parts[SPLIT_TRAIN].count == GOLDEN_TRAIN && v1parts[SPLIT_VALIDATION].count == GOLDEN_VALIDATION, "row counts as recorded");
    CHECK(v1.chosen == GOLDEN_CHOSEN, "version 1 still chooses lambda %d, got %zu", GOLDEN_CHOSEN, v1.chosen);
    CHECK(near(v1.grid[0].validation_log_loss, GOLDEN_VAL_LL_0, 1e-12) && near(v1.grid[1].validation_log_loss, GOLDEN_VAL_LL_1, 1e-12), "version 1: validation log losses as recorded before the change");
    CHECK(near(v1.grid[0].train_log_loss, GOLDEN_TRAIN_LL_0, 1e-12) && near(v1.validation.accuracy, GOLDEN_VAL_ACC, 1e-12), "version 1: train loss and accuracy as recorded");

    const LogregModel *r = &v1.model.regression;
    double abs_sum = 0;

    for (int k = 0; k < 3; k++)
        for (size_t j = 0; j <= r->features; j++)
            abs_sum += fabs(r->w[k][j]);

    CHECK(near(abs_sum, GOLDEN_WEIGHTS_ABS_SUM, 1e-11) && near(r->w[0][0], GOLDEN_W_0_0, 1e-10) && near(r->w[1][3], GOLDEN_W_1_3, 1e-10) &&
          near(r->w[2][21], GOLDEN_W_2_21, 1e-10) && near(r->w[0][22], GOLDEN_BIAS_0, 1e-10), "version 1: weights as recorded before the change");

    double sp[3] = {0, 0, 0};

    for (size_t i = 0; i < v1.validation.n; i++)
        for (int k = 0; k < 3; k++)
            sp[k] += v1.validation_proba[i * 3 + (size_t)k];

    CHECK(near(sp[0], GOLDEN_SUM_P0, 1e-10) && near(sp[1], GOLDEN_SUM_P1, 1e-10) && near(sp[2], GOLDEN_SUM_P2, 1e-10), "version 1: validation probabilities as recorded");

    /* VERSION 2 pipeline with the version-1 inputs and the version-1 protocol */
    FeatureRowV2 *rows2 = NULL;
    MarketRow *market = NULL;
    size_t n2 = 0, nm = 0;
    Ml2Data parts2[SPLIT_COUNT];
    Ml2LoadReport rep;

    CHECK(feature2_build(matches, n, &rows2, &n2, NULL, error, sizeof error) == 0 && market_build(matches, n, &market, &nm, error, sizeof error) == 0 && n2 == nm, "version-2 build");
    CHECK(ml2_from_rows(rows2, market, n2, NULL, parts2, &rep, error, sizeof error) == 0, "version-2 load: %s", error);
    CHECK(parts2[SPLIT_TEST].count == 0 && rep.skipped_test_rows == 1900, "test rows skipped unread: %zu", rep.skipped_test_rows);
    CHECK(parts2[SPLIT_TRAIN].count == GOLDEN_TRAIN && parts2[SPLIT_VALIDATION].count == GOLDEN_VALIDATION, "version-2 data has the same rows");

    Ml2PipelineOptions o2 = ml2_default_pipeline_options();
    Ml2Experiment v2;

    o2.lambdas = grid;
    o2.lambda_count = 2;
    o2.selection_last_season = ML2_SELECTION_ALL;     /* the version-1 protocol */
    CHECK(run(parts2, ML2_MASK(ML2_G_V1), false, &o2, &v2) == 0, "version-2 experiment");

    CHECK(v2.chosen == v1.chosen && v2.selection_rows == v2.validation_rows && v2.confirmation_rows == 0, "same lambda, selection on all validation rows");

    for (size_t g = 0; g < 2; g++)
        CHECK(near(v2.grid[g].selection_log_loss, v1.grid[g].validation_log_loss, 1e-12) && near(v2.grid[g].train_log_loss, v1.grid[g].train_log_loss, 1e-12) &&
              near(v2.grid[g].selection_accuracy, v1.grid[g].validation_accuracy, 1e-12), "grid entry %zu differs between the two pipelines", g);

    bool same_w = v2.model.regression.features == v1.model.regression.features;

    for (int k = 0; same_w && k < 3; k++)
        for (size_t j = 0; j <= v1.model.regression.features; j++)
            same_w = same_w && near(v2.model.regression.w[k][j], v1.model.regression.w[k][j], 1e-10);

    CHECK(same_w, "the weights of the two pipelines differ");

    bool same_p = v2.validation_rows == v1.validation.n;

    for (size_t i = 0; same_p && i < v2.validation_rows * 3; i++)
        same_p = near(v2.validation_proba[i], v1.validation_proba[i], 1e-11);

    CHECK(same_p, "the validation probabilities of the two pipelines differ");
    CHECK(near(v2.validation.log_loss, v1.validation.log_loss, 1e-12) && near(v2.validation.brier, v1.validation.brier, 1e-12) && v2.validation.correct == v1.validation.correct, "validation metrics differ");

    for (int a = 0; a < 3; a++)
        for (int b = 0; b < 3; b++)
            CHECK(v2.validation.confusion[a][b] == v1.validation.confusion[a][b], "confusion matrix [%d][%d]", a, b);

    /* a smoke run on the real data: the odds-free set and the market set under the version-2 protocol (row counts only) */
    static const double one[] = { 1e-2 };
    Ml2PipelineOptions o3 = ml2_default_pipeline_options();
    Ml2Experiment free_set, market_set;

    o3.lambdas = one;
    o3.lambda_count = 1;
    o3.training.max_iterations = 100;      /* a structural smoke run only: the numbers are not converged and are not reported */

    if (run(parts2, ML2_MASK_ODDS_FREE, false, &o3, &free_set) == 0)
    {
        CHECK(free_set.model.set.count == 43 && free_set.train_rows == GOLDEN_TRAIN && free_set.validation_rows == GOLDEN_VALIDATION, "odds-free set on real data: rows %zu / %zu", free_set.train_rows, free_set.validation_rows);
        CHECK(free_set.selection_rows + free_set.confirmation_rows == GOLDEN_VALIDATION && free_set.selection_rows > 1000 && free_set.confirmation_rows > 500, "2016-18 select, 2019-20 confirm: %zu + %zu", free_set.selection_rows, free_set.confirmation_rows);
        CHECK(free_set.validation.log_loss > 0.9 && free_set.validation.log_loss < 1.1, "log loss %.4f is plausible", free_set.validation.log_loss);

        if (run(parts2, ML2_MASK_ALL, false, &o3, &market_set) == 0)
        {
            CHECK(market_set.model.set.count == 46 && market_set.train_rows == 5850 && market_set.train_rows_without_odds == GOLDEN_TRAIN - 5850, "market set trains on the 5850 rows with odds: %zu", market_set.train_rows);
            CHECK(market_set.validation_rows == GOLDEN_VALIDATION && market_set.validation_rows_without_odds == 0 &&
                  market_set.validation_index[0] == free_set.validation_index[0] && market_set.validation_index[GOLDEN_VALIDATION - 1] == free_set.validation_index[GOLDEN_VALIDATION - 1],
                  "the market set is evaluated on exactly the same validation rows");
            ml2_experiment_free(&market_set);
        }

        ml2_experiment_free(&free_set);
    }

    ml2_experiment_free(&v2);
    ml_experiment_free(&v1);
    ml_data_free_all(v1parts);
    ml2_data_free_all(parts2);
    free(v1rows);
    free(rows2);
    free(market);
    free(matches);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        g_real_folder = argv[1];

    setvbuf(stdout, NULL, _IONBF, 0);       /* a failed check stays visible even if a later test crashes */

    run_test("inputs, groups and feature sets (46 wide, 43 odds-free)", test_inputs_and_sets);
    run_test("preprocessing: hand-computed, odds rows only", test_preprocessing);
    run_test("logistic regression with up to 64 features", test_logreg_wide);
    run_test("synthetic pipeline: selection/confirmation, determinism, market rows", test_synthetic_pipeline);
    run_test("leakage: test, confirmation and selection data", test_leakage);
    run_test("final run and test-set guard", test_final_and_guard);
    run_test("loader: files, unread test rows, matched-control filters", test_loader);
    run_test("model file: round trip and damaged files", test_model_file);
    run_test("metrics: AUC, quota rule, calibration", test_metrics);
    run_test("paired bootstrap over dates", test_bootstrap);
    run_test("keep/drop rule", test_keep_rule);
    run_test("regression on real data: version 1 vs version 2 vs recorded numbers", test_regression_real);

    return test_summary();
}