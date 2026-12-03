/*
 * Tests for the model code: ml_dataset, logreg, ml_metrics, ml_baseline,
 * ml_model and ml_pipeline.
 *
 * Usage:   test_ml [folder with the real matches.csv]
 * If <folder>/matches.csv exists (default data/external/pl_history_dashboard)
 * the whole pipeline is also run on the real data in TUNING mode. The test
 * set of the real data is never evaluated by this program.
 *
 * Exit code: 0 = all checks passed, 1 = at least one failed.
 */

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "csv_reader.h"
#include "feature_builder.h"
#include "historical_data.h"
#include "logreg.h"
#include "ml_baseline.h"
#include "ml_dataset.h"
#include "ml_metrics.h"
#include "ml_model.h"
#include "ml_pipeline.h"
#include "test_util.h"

#define TMP_CSV "test_tmp_ml_features.csv"
#define TMP_MODEL "test_tmp_ml_model.txt"

static bool close_to(double a, double b, double tol)
{
    return fabs(a - b) <= tol;
}

static int input_index(const char *name)
{
    for (int i = 0; i < ML_INPUTS; i++)
        if (strcmp(ml_input_name(i), name) == 0)
            return i;

    return -1;
}

/* ------------------------------------------------------------------ */
/* Synthetic data with a real signal                                  */
/* ------------------------------------------------------------------ */

static unsigned g_seed = 1;

static double uniform(void)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (double)(g_seed >> 8) / 16777216.0;
}

static double normal(void)
{
    return uniform() + uniform() + uniform() + uniform() - 2.0;      /* roughly N(0, 1/3) * ... good enough */
}

/* The first 4 inputs decide the class; the others are noise. Missing h2h values at random. */
static void make_part(MlData *d, size_t n, int season_first, int seasons, unsigned seed)
{
    static const double W[3][4] = { { 1.4, -0.6, 0.3, 0.0 }, { 0.0, 0.0, 0.0, 0.0 }, { -1.4, 0.6, -0.3, 0.5 } };
    int h2h = input_index("h2h_ppg");

    memset(d, 0, sizeof *d);
    g_seed = seed;

    for (size_t i = 0; i < n; i++)
    {
        double x[ML_INPUTS], u[ML_INPUTS], z[3], p[3];

        for (int j = 0; j < ML_INPUTS; j++)
        {
            u[j] = normal() * 1.7;
            x[j] = 3.0 + 2.0 * (double)j * 0.1 + 1.5 * u[j];       /* raw scale differs from column to column */
        }

        for (int k = 0; k < 3; k++)
        {
            z[k] = 0;
            for (int j = 0; j < 4; j++)
                z[k] += W[k][j] * u[j];
        }

        double top = z[0] > z[1] ? (z[0] > z[2] ? z[0] : z[2]) : (z[1] > z[2] ? z[1] : z[2]);
        double sum = 0;

        for (int k = 0; k < 3; k++)
            sum += (p[k] = exp(z[k] - top));

        double r = uniform() * sum;
        int cls = r < p[0] ? 0 : r < p[0] + p[1] ? 1 : 2;

        if (uniform() < 0.1)
            x[h2h] = NAN;

        if (ml_data_append(d, x, cls, season_first + (int)(i % (size_t)seasons)) != 0)
            exit(2);
    }
}

typedef struct { MlData parts[SPLIT_COUNT]; } Synthetic;

static void make_synthetic(Synthetic *s, unsigned seed)
{
    make_part(&s->parts[SPLIT_TRAIN], 1200, 2000, 5, seed);
    make_part(&s->parts[SPLIT_VALIDATION], 400, 2005, 1, seed + 1);
    make_part(&s->parts[SPLIT_TEST], 400, 2006, 1, seed + 2);
}

static MlPipelineOptions small_options(const double *grid, size_t count)
{
    MlPipelineOptions o = ml_default_pipeline_options();
    o.lambdas = grid;
    o.lambda_count = count;
    o.training.max_iterations = 800;
    return o;
}

static bool same_model(const MlModel *a, const MlModel *b)
{
    return memcmp(&a->pre, &b->pre, sizeof a->pre) == 0 && memcmp(&a->regression, &b->regression, sizeof a->regression) == 0 &&
           a->lambda == b->lambda && a->first_season == b->first_season && a->last_season == b->last_season &&
           strcmp(a->trained_on, b->trained_on) == 0;
}

/* ------------------------------------------------------------------ */
/* Tests                                                              */
/* ------------------------------------------------------------------ */

static void test_inputs_and_classes(void)
{
    CHECK(ML_INPUTS == 22, "22 inputs");

    int roles = 0;
    for (int c = 0; c < FEATURE_COLUMN_COUNT; c++)
        roles += feature_column_role(c) == FEATURE_ROLE_INPUT;
    CHECK(roles == ML_INPUTS, "the feature file has %d input columns, the model expects %d", roles, ML_INPUTS);

    CHECK(strcmp(ml_input_name(0), "h_pts5") == 0 && strcmp(ml_input_name(ML_INPUTS - 1), "h2h_missing") == 0, "first and last input");
    CHECK(ml_input_name(-1)[0] == '\0' && ml_input_name(ML_INPUTS)[0] == '\0', "out of range");

    for (int i = 0; i < ML_INPUTS; i++)
    {
        CHECK(strcmp(ml_input_name(i), "h_n5") != 0 && strcmp(ml_input_name(i), "a_n5") != 0 && strcmp(ml_input_name(i), "result") != 0,
              "input %d is a diagnostic or the target", i);
        CHECK(ml_input_column(i) >= 0, "column of input %d", i);
    }

    CHECK(ml_class_of_result('H') == 0 && ml_class_of_result('D') == 1 && ml_class_of_result('A') == 2 && ml_class_of_result('x') == -1, "classes");
    CHECK(ml_class_letter(0) == 'H' && ml_class_letter(1) == 'D' && ml_class_letter(2) == 'A' && ml_class_letter(7) == '?', "letters");
}

static void test_softmax(void)
{
    LogregModel m;
    logreg_init(&m, 1);
    m.w[0][0] = 1000;                       /* huge score for class 0 */
    m.w[1][0] = -1000;
    double x[1] = { 1.0 }, p[3];
    logreg_proba(&m, x, p);
    CHECK(close_to(p[0], 1.0, 1e-12) && p[1] >= 0 && p[2] >= 0 && !isnan(p[0] + p[1] + p[2]), "no overflow with huge scores: %g %g %g", p[0], p[1], p[2]);
    CHECK(close_to(p[0] + p[1] + p[2], 1.0, 1e-12), "sum is 1");

    int y1[1] = { 1 };
    double loss = logreg_loss_and_gradient(&m, x, y1, 1, 0.0, NULL);
    CHECK(isfinite(loss) && loss > 1000 - 1e-6 && loss < 3000, "loss for a wrong confident prediction is finite: %g", loss);

    logreg_init(&m, 2);
    double zero[2] = { 0, 0 };
    logreg_proba(&m, zero, p);
    CHECK(close_to(p[0], 1.0 / 3, 1e-15) && close_to(p[1], 1.0 / 3, 1e-15), "untrained model: equal probabilities");
    CHECK(logreg_class(&m, zero) == 0, "a tie goes to the lowest class");
    int y0[1] = { 0 };
    CHECK(close_to(logreg_loss_and_gradient(&m, zero, y0, 1, 0.0, NULL), log(3.0), 1e-12), "initial loss is ln 3");
}

static void test_gradient_check(void)
{
    enum { F = 4, N = 30 };
    double x[N * F];
    int y[N];

    g_seed = 7;
    for (int i = 0; i < N; i++)
    {
        for (int j = 0; j < F; j++)
            x[i * F + j] = normal() * 2;
        y[i] = (int)(uniform() * 3) % 3;
    }

    LogregModel m;
    logreg_init(&m, F);
    for (int k = 0; k < 3; k++)
        for (int j = 0; j <= F; j++)
            m.w[k][j] = normal();

    for (int pass = 0; pass < 2; pass++)
    {
        double lambda = pass == 0 ? 0.0 : 0.37;
        double g[3][LOGREG_MAX_FEATURES + 1];
        logreg_loss_and_gradient(&m, x, y, N, lambda, g);

        double worst = 0;
        for (int k = 0; k < 3; k++)
        {
            for (int j = 0; j <= F; j++)
            {
                LogregModel up = m, down = m;
                up.w[k][j] += 1e-6;
                down.w[k][j] -= 1e-6;
                double numeric = (logreg_loss_and_gradient(&up, x, y, N, lambda, NULL) - logreg_loss_and_gradient(&down, x, y, N, lambda, NULL)) / 2e-6;
                double diff = fabs(numeric - g[k][j]);
                if (diff > worst)
                    worst = diff;
            }
        }
        CHECK(worst < 1e-7, "lambda %.2f: analytic and numeric gradients differ by %g", lambda, worst);
    }
}

static void test_training(void)
{
    /* separable in x0: class 0 below -1, class 2 above 1, class 1 between */
    enum { N = 400 };
    double x[N * 2];
    int y[N];

    for (int i = 0; i < N; i++)
    {
        double v = -3.0 + 6.0 * i / (N - 1);
        x[i * 2] = v;
        x[i * 2 + 1] = sin(7.0 * i);                    /* noise */
        y[i] = v < -1 ? 0 : v > 1 ? 2 : 1;
    }

    LogregModel m;
    LogregFit fit;
    LogregOptions o = logreg_default_options(0.0);
    o.max_iterations = 6000;
    char error[200];
    CHECK(logreg_train(&m, x, y, N, 2, &o, &fit, error, sizeof error) == 0, "%s", error);

    size_t right = 0;
    for (int i = 0; i < N; i++)
        right += logreg_class(&m, &x[i * 2]) == y[i];
    CHECK(right >= 0.97 * N, "separable data: %zu of %d right", right, N);
    CHECK(fit.loss < log(3.0) - 0.5, "the loss went down: %g", fit.loss);

    /* the same data gives bit-for-bit the same model */
    LogregModel again;
    CHECK(logreg_train(&again, x, y, N, 2, &o, NULL, NULL, 0) == 0 && memcmp(&m, &again, sizeof m) == 0, "training is deterministic");

    /* a stronger penalty gives smaller weights */
    double norm[3];
    double lambdas[3] = { 0.0001, 0.01, 1.0 };
    for (int i = 0; i < 3; i++)
    {
        LogregOptions oo = logreg_default_options(lambdas[i]);
        LogregModel mm;
        CHECK(logreg_train(&mm, x, y, N, 2, &oo, NULL, NULL, 0) == 0, "train");
        norm[i] = 0;
        for (int k = 0; k < 3; k++)
            for (int j = 0; j < 2; j++)
                norm[i] += mm.w[k][j] * mm.w[k][j];
    }
    CHECK(norm[0] > norm[1] && norm[1] > norm[2], "weight norms %g %g %g should shrink with lambda", norm[0], norm[1], norm[2]);

    /* the bias is not penalised: with constant features and a huge lambda the biases still learn the class frequencies */
    double zero_x[10] = {0};
    int mostly_two[5] = { 2, 2, 2, 2, 0 };
    LogregOptions big = logreg_default_options(1000.0);
    big.max_iterations = 5000;
    CHECK(logreg_train(&m, zero_x, mostly_two, 5, 2, &big, NULL, NULL, 0) == 0, "train");
    double p[3];
    logreg_proba(&m, zero_x, p);
    CHECK(close_to(p[2], 0.8, 1e-3) && close_to(p[0], 0.2, 1e-3) && p[1] < 1e-3, "biases learn the class frequencies: %.3f %.3f %.3f", p[0], p[1], p[2]);

    /* errors */
    int bad_class[2] = { 0, 3 };
    CHECK(logreg_train(&m, x, bad_class, 2, 2, &o, NULL, error, sizeof error) == -1 && error[0], "class outside 0..2");
    CHECK(logreg_train(&m, x, y, 0, 2, &o, NULL, error, sizeof error) == -1, "no rows");
    CHECK(logreg_train(&m, x, y, N, LOGREG_MAX_FEATURES + 1, &o, NULL, error, sizeof error) == -1, "too many features");
    LogregOptions neg = o;
    neg.lambda = -1;
    CHECK(logreg_train(&m, x, y, N, 2, &neg, NULL, error, sizeof error) == -1, "negative lambda");
}

static void test_preprocessor(void)
{
    MlData a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);

    double row[ML_INPUTS];
    double first[4] = { 1, 2, 3, NAN };

    for (int i = 0; i < 4; i++)
    {
        for (int j = 0; j < ML_INPUTS; j++)
            row[j] = 5.0;
        row[0] = first[i];
        CHECK(ml_data_append(&a, row, i % 3, 2000) == 0, "append");
    }

    for (int j = 0; j < ML_INPUTS; j++)
        row[j] = 100.0;                         /* very different second set */
    CHECK(ml_data_append(&b, row, 0, 2001) == 0, "append");

    Preprocessor p, p_both, p_again;
    const MlData *only_a[] = { &a };
    const MlData *both[] = { &a, &b };

    CHECK(ml_fit_preprocessor(&p, only_a, 1) == 0, "fit");
    CHECK(close_to(p.fill[0], 2.0, 1e-12) && close_to(p.mean[0], 2.0, 1e-12) && close_to(p.scale[0], sqrt(0.5), 1e-12),
          "input 0: fill %g mean %g scale %g (expected 2, 2, 0.7071)", p.fill[0], p.mean[0], p.scale[0]);
    CHECK(close_to(p.fill[1], 5, 1e-12) && close_to(p.mean[1], 5, 1e-12) && p.scale[1] == 1.0, "constant column: scale 1");

    double out[ML_INPUTS], missing[ML_INPUTS];
    for (int j = 0; j < ML_INPUTS; j++)
        missing[j] = NAN;
    ml_transform_row(&p, missing, out);
    CHECK(close_to(out[0], 0.0, 1e-12) && close_to(out[1], 0.0, 1e-12), "a missing value becomes the training mean, i.e. 0 after standardising");
    row[0] = 3.0;
    for (int j = 1; j < ML_INPUTS; j++)
        row[j] = 5.0;
    ml_transform_row(&p, row, out);
    CHECK(close_to(out[0], 1.0 / sqrt(0.5), 1e-12), "standardised value");

    /* only the given sets are used: changing set b changes nothing when fitting on a alone */
    for (int j = 0; j < ML_INPUTS; j++)
        b.x[j] = -7.0;
    CHECK(ml_fit_preprocessor(&p_again, only_a, 1) == 0 && memcmp(&p, &p_again, sizeof p) == 0, "fit on `a` does not depend on `b`");
    CHECK(ml_fit_preprocessor(&p_both, both, 2) == 0 && !close_to(p_both.mean[1], 5.0, 1e-9), "fit on both uses both");

    double *all = ml_transform(&p, &a);
    bool any_nan = false;
    for (size_t i = 0; i < a.count * ML_INPUTS; i++)
        any_nan = any_nan || isnan(all[i]);
    CHECK(all != NULL && !any_nan, "no NAN after transform");
    free(all);

    MlData empty;
    memset(&empty, 0, sizeof empty);
    const MlData *none[] = { &empty };
    CHECK(ml_fit_preprocessor(&p, none, 1) == -1 && ml_transform(&p, &empty) == NULL, "no rows");

    ml_data_free(&a);
    ml_data_free(&b);
}

static void test_metrics(void)
{
    int y[10] = { 0, 0, 0, 1, 1, 2, 2, 2, 2, 0 };
    int pred[10] = { 0, 0, 1, 1, 2, 2, 2, 0, 2, 0 };
    double proba[30];

    for (int i = 0; i < 10; i++)
        for (int k = 0; k < 3; k++)
            proba[i * 3 + k] = k == y[i] ? 0.7 : (k == (y[i] + 1) % 3 ? 0.2 : 0.1);

    MlMetrics m;
    CHECK(ml_metrics_compute(&m, y, pred, proba, 10) == 0, "compute");
    CHECK(m.confusion[0][0] == 3 && m.confusion[0][1] == 1 && m.confusion[0][2] == 0 &&
          m.confusion[1][0] == 0 && m.confusion[1][1] == 1 && m.confusion[1][2] == 1 &&
          m.confusion[2][0] == 1 && m.confusion[2][1] == 0 && m.confusion[2][2] == 3, "confusion matrix");
    CHECK(m.correct == 7 && close_to(m.accuracy, 0.7, 1e-12), "accuracy");
    CHECK(close_to(m.accuracy_margin, 1.96 * sqrt(0.7 * 0.3 / 10), 1e-12), "margin");
    CHECK(close_to(m.precision[0], 0.75, 1e-12) && close_to(m.recall[0], 0.75, 1e-12) && close_to(m.f1[0], 0.75, 1e-12), "class 0");
    CHECK(close_to(m.precision[1], 0.5, 1e-12) && close_to(m.recall[1], 0.5, 1e-12) && close_to(m.f1[1], 0.5, 1e-12), "class 1");
    CHECK(close_to(m.precision[2], 0.75, 1e-12) && close_to(m.recall[2], 0.75, 1e-12), "class 2");
    CHECK(close_to(m.macro_f1, (0.75 + 0.5 + 0.75) / 3, 1e-12), "macro F1");
    CHECK(m.has_probabilities && close_to(m.log_loss, -log(0.7), 1e-12) && close_to(m.brier, 0.14, 1e-12), "log loss %g, Brier %g", m.log_loss, m.brier);

    /* a class that is never predicted has precision 0 (no division by zero) */
    int all_home[4] = { 0, 0, 0, 0 };
    int truth[4] = { 0, 1, 2, 0 };
    CHECK(ml_metrics_compute(&m, truth, all_home, NULL, 4) == 0 && m.precision[1] == 0 && m.recall[1] == 0 && m.f1[1] == 0 && !m.has_probabilities,
          "never predicted");
    CHECK(close_to(m.macro_f1, (2.0 * (0.5 * 1.0) / 1.5 + 0 + 0) / 3, 1e-12), "macro F1 with two empty classes: %g", m.macro_f1);

    /* a probability of 0 for the true class is clamped, not infinite */
    double zero[3] = { 0, 1, 0 };
    int t0[1] = { 0 }, p0[1] = { 1 };
    CHECK(ml_metrics_compute(&m, t0, p0, zero, 1) == 0 && isfinite(m.log_loss) && m.log_loss > 30, "clamped log loss %g", m.log_loss);

    int bad[1] = { 5 };
    CHECK(ml_metrics_compute(&m, bad, p0, NULL, 1) == -1 && ml_metrics_compute(&m, y, pred, NULL, 0) == -1, "bad input");

    /* per season */
    int season[6] = { 2000, 2000, 2001, 2001, 2001, 2002 };
    int ys[6] = { 0, 1, 2, 0, 1, 2 }, ps[6] = { 0, 0, 2, 0, 0, 2 };
    MlSeasonAccuracy s[2];
    size_t count = ml_accuracy_by_season(season, ys, ps, 6, s, 2);
    CHECK(count == 2 && s[0].season == 2000 && s[0].n == 2 && s[0].correct == 1 && s[1].season == 2001 && s[1].n == 3 && s[1].correct == 2,
          "per season (output limited to 2 seasons)");

    /* calibration */
    double cp[12] = { 0.05, 0.9, 0.05,   0.15, 0.8, 0.05,   0.95, 0.03, 0.02,   0.99, 0.0, 0.01 };
    int cy[4] = { 0, 1, 0, 2 };
    MlCalibrationBin bins[ML_CALIBRATION_BINS];
    ml_calibration_home(cp, cy, 4, bins);
    CHECK(bins[0].n == 1 && close_to(bins[0].mean_predicted, 0.05, 1e-12) && bins[0].observed == 1.0, "bin 0");
    CHECK(bins[1].n == 1 && bins[1].observed == 0.0, "bin 1");
    CHECK(bins[9].n == 2 && close_to(bins[9].mean_predicted, 0.97, 1e-12) && close_to(bins[9].observed, 0.5, 1e-12), "bin 9");
    CHECK(bins[5].n == 0, "empty bin");
}

static void test_baselines(void)
{
    MlData d;
    memset(&d, 0, sizeof d);
    double x[ML_INPUTS] = {0};
    int classes[5] = { 0, 0, 1, 2, 2 };

    for (int i = 0; i < 5; i++)
        CHECK(ml_data_append(&d, x, classes[i], 2000) == 0, "append");

    const MlData *parts[] = { &d };
    double prior[3];
    CHECK(ml_baseline_prior(parts, 1, prior) == 0 && close_to(prior[0], 0.4, 1e-12) && close_to(prior[1], 0.2, 1e-12) && close_to(prior[2], 0.4, 1e-12), "prior");
    CHECK(ml_baseline_prior_class(prior) == 0, "tie: lowest class");
    double p2[3] = { 0.2, 0.3, 0.5 };
    CHECK(ml_baseline_prior_class(p2) == 2, "prior class");

    MlData empty;
    memset(&empty, 0, sizeof empty);
    const MlData *none[] = { &empty };
    CHECK(ml_baseline_prior(none, 1, prior) == -1, "no rows");

    double raw[ML_INPUTS] = {0};
    int h = input_index("h_pts5"), a = input_index("a_pts5");
    raw[h] = 9; raw[a] = 4;
    CHECK(ml_baseline_form_class(raw) == 0, "more points at home: H");
    raw[h] = 3; raw[a] = 4;
    CHECK(ml_baseline_form_class(raw) == 2, "fewer points at home: A");
    raw[h] = 4;
    CHECK(ml_baseline_form_class(raw) == 1, "equal points: D");

    ml_data_free(&d);
}

static FeatureRow make_row(const char *id, int season, const char *date, int h_n5, int a_n5, char result, bool missing_h2h)
{
    FeatureRow r;
    memset(&r, 0, sizeof r);
    copy_text(r.match_id, sizeof r.match_id, id);
    copy_text(r.date, sizeof r.date, date);
    copy_text(r.home_team, sizeof r.home_team, "Home FC");
    copy_text(r.away_team, sizeof r.away_team, "Away FC");
    r.season_start = season;
    r.h_n5 = h_n5;
    r.a_n5 = a_n5;
    r.h_pts5 = 7; r.a_pts5 = 5; r.h_gf5 = 1.4; r.a_gf5 = 1.0; r.h_ga5 = 0.8; r.a_ga5 = 1.2; r.h_gd5 = 0.6; r.a_gd5 = -0.2;
    r.h_home_n10 = 4; r.h_home_ppg10 = 2.25; r.h_home_gd10 = 1.0;
    r.a_away_n10 = 3; r.a_away_ppg10 = 0.667; r.a_away_gd10 = -1.0;
    r.h_rest_days = 7; r.a_rest_days = 6;
    r.h2h_n = missing_h2h ? 0 : 2; r.h2h_ppg = missing_h2h ? NAN : 1.5; r.h2h_gd = missing_h2h ? NAN : 0.5;
    r.h2h_missing = missing_h2h;
    r.result = result;
    return r;
}

static void test_loading(void)
{
    FeatureRow rows[7] = {
        make_row("a", 2010, "2010-09-01", 5, 5, 'H', false),
        make_row("b", 2015, "2016-04-01", 5, 5, 'D', true),         /* train (2015) */
        make_row("c", 2016, "2016-09-01", 5, 5, 'A', false),        /* validation */
        make_row("d", 2020, "2021-04-01", 5, 5, 'H', true),         /* validation */
        make_row("e", 2021, "2021-09-01", 5, 5, 'D', false),        /* test */
        make_row("f", 2021, "2021-09-02", 4, 5, 'A', false),        /* too little history */
        make_row("g", 2021, "2021-09-03", 5, 0, 'H', false),        /* too little history */
    };

    MlData parts[SPLIT_COUNT];
    MlLoadReport rep;
    CHECK(ml_from_feature_rows(rows, 7, parts, &rep) == 0, "from rows");
    CHECK(rep.rows_read == 7 && rep.usable == 5 && rep.excluded == 2, "report %zu/%zu/%zu", rep.rows_read, rep.usable, rep.excluded);
    CHECK(parts[SPLIT_TRAIN].count == 2 && parts[SPLIT_VALIDATION].count == 2 && parts[SPLIT_TEST].count == 1, "split sizes");
    CHECK(parts[SPLIT_TRAIN].y[0] == 0 && parts[SPLIT_TRAIN].y[1] == 1 && parts[SPLIT_VALIDATION].y[0] == 2, "classes in file order");
    CHECK(parts[SPLIT_TRAIN].season[1] == 2015, "seasons");
    int ppg = input_index("h2h_ppg");
    CHECK(isnan(parts[SPLIT_TRAIN].x[ML_INPUTS + (size_t)ppg]) && !isnan(parts[SPLIT_TRAIN].x[ppg]), "missing h2h stays NAN, present value kept");
    CHECK(close_to(parts[SPLIT_TRAIN].x[input_index("h_gf5")], 1.4, 1e-12), "value");

    char error[300];
    CHECK(feature_write_csv(TMP_CSV, rows, 7, error, sizeof error) == 0, "%s", error);

    MlData loaded[SPLIT_COUNT];
    MlLoadReport lrep;
    CHECK(ml_load_features(TMP_CSV, loaded, &lrep, error, sizeof error) == 0, "%s", error);
    CHECK(lrep.rows_read == 7 && lrep.usable == 5 && lrep.excluded == 2, "file report");

    bool same = true;
    for (int s = 0; s < SPLIT_COUNT; s++)
    {
        same = same && loaded[s].count == parts[s].count;
        for (size_t i = 0; same && i < parts[s].count; i++)
        {
            same = same && loaded[s].y[i] == parts[s].y[i] && loaded[s].season[i] == parts[s].season[i];
            for (int j = 0; j < ML_INPUTS; j++)
            {
                double a = parts[s].x[i * ML_INPUTS + (size_t)j], b = loaded[s].x[i * ML_INPUTS + (size_t)j];
                same = same && (isnan(a) ? isnan(b) : close_to(a, b, 1e-9));
            }
        }
    }
    CHECK(same, "reading the written file gives the same data");
    ml_data_free_all(loaded);
    ml_data_free_all(parts);

    /* a file with a bad cell / bad result / missing column / missing file */
    FILE *f = fopen(TMP_CSV, "rb");
    char text[20000];
    size_t len = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[len] = '\0';

    char broken[20000];
    char *p = strstr(text, ",7,5,");                 /* h_pts5 of the first data row */
    CHECK(p != NULL, "find a cell to damage");
    if (p != NULL)
    {
        snprintf(broken, sizeof broken, "%.*s,abc,5,%s", (int)(p - text), text, p + 5);
        f = fopen(TMP_CSV, "wb");
        fputs(broken, f);
        fclose(f);
        CHECK(ml_load_features(TMP_CSV, loaded, NULL, error, sizeof error) == -1 && strstr(error, "line 2") && strstr(error, "abc"),
              "bad number is reported with its line: '%s'", error);
    }

    f = fopen(TMP_CSV, "wb");
    fputs("match_id,season\r\n", f);
    fclose(f);
    CHECK(ml_load_features(TMP_CSV, loaded, NULL, error, sizeof error) == -1 && error[0], "missing columns");
    CHECK(ml_load_features("test_tmp_ml_nothing.csv", loaded, NULL, error, sizeof error) == -1, "missing file");

    FeatureRow bad = make_row("z", 2010, "2010-09-01", 5, 5, 'H', false);
    FeatureRow one[1] = { bad };
    CHECK(feature_write_csv(TMP_CSV, one, 1, error, sizeof error) == 0, "write");
    f = fopen(TMP_CSV, "rb");
    len = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[len] = '\0';
    char *r = strrchr(text, 'H');                     /* the result letter at the end of the line */
    if (r != NULL)
    {
        *r = 'X';
        f = fopen(TMP_CSV, "wb");
        fputs(text, f);
        fclose(f);
        CHECK(ml_load_features(TMP_CSV, loaded, NULL, error, sizeof error) == -1 && strstr(error, "result"), "bad result letter: '%s'", error);
    }

    remove(TMP_CSV);
}

static void test_pipeline_on_synthetic_data(void)
{
    Synthetic s;
    make_synthetic(&s, 11);

    static const double grid[] = { 0.0, 0.001, 0.01, 0.1 };
    MlPipelineOptions o = small_options(grid, 4);
    MlExperiment r;
    char error[300];

    CHECK(ml_run_experiment(s.parts, false, &o, &r, error, sizeof error) == 0, "%s", error);
    CHECK(!r.final && !r.test_evaluated && r.test.n == 0 && r.test_predicted == NULL && r.test_proba == NULL, "tuning mode does not touch the test set");
    CHECK(r.grid_count == 4 && r.chosen < 4, "grid");

    double best = 1e9;
    for (size_t g = 0; g < r.grid_count; g++)
        if (r.grid[g].validation_log_loss < best)
            best = r.grid[g].validation_log_loss;
    CHECK(close_to(r.grid[r.chosen].validation_log_loss, best, 1e-15), "the chosen lambda has the lowest validation log loss");
    CHECK(close_to(r.validation.log_loss, best, 1e-12), "validation metrics are those of the chosen lambda");
    CHECK(strcmp(r.model.trained_on, "train") == 0 && r.model.lambda == r.grid[r.chosen].lambda, "model description");
    CHECK(r.model.first_season == 2000 && r.model.last_season == 2004, "seasons of the training set: %d..%d", r.model.first_season, r.model.last_season);

    /* the model learned the signal: better than the prior on validation */
    CHECK(r.validation.log_loss < r.baseline_prior[0].log_loss - 0.02, "model %.4f vs prior %.4f", r.validation.log_loss, r.baseline_prior[0].log_loss);
    CHECK(r.validation.accuracy > r.baseline_home[0].accuracy, "accuracy %.3f vs always home %.3f", r.validation.accuracy, r.baseline_home[0].accuracy);
    CHECK(r.validation.n == 400 && r.baseline_home[0].n == 400 && r.baseline_form[0].n == 400, "validation size");

    /* preprocessing of the tuning model comes from train only */
    Preprocessor train_only, with_validation;
    const MlData *t[] = { &s.parts[SPLIT_TRAIN] };
    const MlData *tv[] = { &s.parts[SPLIT_TRAIN], &s.parts[SPLIT_VALIDATION] };
    ml_fit_preprocessor(&train_only, t, 1);
    ml_fit_preprocessor(&with_validation, tv, 2);
    CHECK(memcmp(&r.model.pre, &train_only, sizeof train_only) == 0, "tuning preprocessing = train only");
    CHECK(memcmp(&train_only, &with_validation, sizeof train_only) != 0, "(sanity) train+validation would give another preprocessing");

    /* prior of the baselines = train frequencies */
    double prior[3];
    ml_baseline_prior(t, 1, prior);
    CHECK(memcmp(prior, r.prior[0], sizeof prior) == 0, "prior baseline uses train frequencies");

    /* it can predict from a raw row */
    double p[3];
    ml_model_proba(&r.model, &s.parts[SPLIT_VALIDATION].x[0], p);
    CHECK(close_to(p[0] + p[1] + p[2], 1.0, 1e-12) && close_to(p[0], r.validation_proba[0], 1e-12), "model probabilities from a raw row equal the pipeline's");

    /* same input -> identical output */
    MlExperiment r2;
    CHECK(ml_run_experiment(s.parts, false, &o, &r2, error, sizeof error) == 0 && same_model(&r.model, &r2.model) &&
          memcmp(r.grid, r2.grid, sizeof r.grid) == 0, "deterministic");
    ml_experiment_free(&r2);

    /* FINAL mode */
    MlExperiment f;
    CHECK(ml_run_experiment(s.parts, true, &o, &f, error, sizeof error) == 0, "%s", error);
    CHECK(f.final && f.test_evaluated && f.test.n == 400 && f.test_predicted != NULL && f.test_proba != NULL, "final mode evaluates the test set");
    CHECK(f.chosen == r.chosen, "same lambda as in tuning mode (it is fixed before the test set is used)");
    CHECK(memcmp(f.grid, r.grid, sizeof r.grid) == 0, "the grid results do not depend on the mode");
    CHECK(strcmp(f.model.trained_on, "train+validation") == 0 && f.model.first_season == 2000 && f.model.last_season == 2005, "final model description");
    CHECK(memcmp(&f.model.pre, &with_validation, sizeof with_validation) == 0, "final preprocessing = train + validation");
    CHECK(f.fit_set.n == 1600, "final model fitted on 1600 rows, got %zu", f.fit_set.n);
    CHECK(f.test.log_loss < f.baseline_prior[1].log_loss - 0.02, "test: model %.4f vs prior %.4f", f.test.log_loss, f.baseline_prior[1].log_loss);

    const MlData *both[] = { &s.parts[SPLIT_TRAIN], &s.parts[SPLIT_VALIDATION] };
    ml_baseline_prior(both, 2, prior);
    CHECK(memcmp(prior, f.prior[1], sizeof prior) == 0, "the final prior baseline uses train + validation, not test");

    ml_experiment_free(&f);
    ml_experiment_free(&r);
    ml_data_free_all(s.parts);
}

static void test_no_leakage_from_validation_or_test(void)
{
    Synthetic a, b;
    make_synthetic(&a, 21);
    make_synthetic(&b, 21);                                  /* identical copy */

    static const double grid[] = { 0.0, 0.01, 0.1 };
    MlPipelineOptions o = small_options(grid, 3);
    char error[300];

    /* B: the test set is replaced by garbage (other values, shuffled labels, missing values) */
    MlData *test = &b.parts[SPLIT_TEST];
    for (size_t i = 0; i < test->count; i++)
    {
        for (int j = 0; j < ML_INPUTS; j++)
            test->x[i * ML_INPUTS + (size_t)j] = (i % 3 == 0) ? NAN : 1000.0 * (double)j - (double)i;
        test->y[i] = (test->y[i] + 1) % 3;
    }

    MlExperiment ra, rb;
    CHECK(ml_run_experiment(a.parts, false, &o, &ra, error, sizeof error) == 0 && ml_run_experiment(b.parts, false, &o, &rb, error, sizeof error) == 0, "run");
    CHECK(same_model(&ra.model, &rb.model) && memcmp(ra.grid, rb.grid, sizeof ra.grid) == 0 && ra.chosen == rb.chosen &&
          memcmp(&ra.validation, &rb.validation, sizeof ra.validation) == 0, "tuning mode: the test set has no influence at all");
    ml_experiment_free(&ra);
    ml_experiment_free(&rb);

    /* final mode: everything that is decided before the test is evaluated is independent of the test data */
    CHECK(ml_run_experiment(a.parts, true, &o, &ra, error, sizeof error) == 0 && ml_run_experiment(b.parts, true, &o, &rb, error, sizeof error) == 0, "run final");
    CHECK(same_model(&ra.model, &rb.model) && memcmp(ra.grid, rb.grid, sizeof ra.grid) == 0 && ra.chosen == rb.chosen &&
          memcmp(&ra.fit_set, &rb.fit_set, sizeof ra.fit_set) == 0, "final mode: model, lambda and imputation do not depend on the test data");
    CHECK(ra.test_evaluated && rb.test_evaluated && memcmp(&ra.test, &rb.test, sizeof ra.test) != 0, "(sanity) the test metrics do react to the test data");
    CHECK(memcmp(ra.prior[1], rb.prior[1], sizeof ra.prior[1]) == 0, "the prior baseline does not depend on the test data");
    ml_experiment_free(&ra);
    ml_experiment_free(&rb);

    /* the TRAINING stage does not depend on the validation data: change validation labels and values */
    MlData *validation = &b.parts[SPLIT_VALIDATION];
    for (size_t i = 0; i < validation->count; i++)
    {
        validation->y[i] = (validation->y[i] + 2) % 3;
        validation->x[i * ML_INPUTS] += 5.0;
    }

    MlExperiment rc;
    CHECK(ml_run_experiment(a.parts, false, &o, &ra, error, sizeof error) == 0 && ml_run_experiment(b.parts, false, &o, &rc, error, sizeof error) == 0, "run");
    bool train_stage_same = true;
    for (size_t g = 0; g < 3; g++)
        train_stage_same = train_stage_same && ra.grid[g].train_log_loss == rc.grid[g].train_log_loss && ra.grid[g].iterations == rc.grid[g].iterations;
    CHECK(train_stage_same, "tuning: the models trained on train do not depend on the validation data");
    CHECK(memcmp(&ra.model.pre, &rc.model.pre, sizeof ra.model.pre) == 0, "tuning: imputation and scaling do not depend on the validation data");
    CHECK(ra.grid[0].validation_log_loss != rc.grid[0].validation_log_loss, "(sanity) validation results do react to validation data");
    ml_experiment_free(&ra);
    ml_experiment_free(&rc);

    ml_data_free_all(a.parts);
    ml_data_free_all(b.parts);
}

static void test_pipeline_errors(void)
{
    Synthetic s;
    make_synthetic(&s, 3);
    static const double grid[] = { 0.0, 0.1 };
    MlPipelineOptions o = small_options(grid, 2);
    MlExperiment r;
    char error[300];

    /* the test set may be empty in tuning mode, but not in final mode */
    MlData saved = s.parts[SPLIT_TEST];
    memset(&s.parts[SPLIT_TEST], 0, sizeof s.parts[SPLIT_TEST]);
    CHECK(ml_run_experiment(s.parts, false, &o, &r, error, sizeof error) == 0 && !r.test_evaluated, "tuning without a test set");
    ml_experiment_free(&r);
    CHECK(ml_run_experiment(s.parts, true, &o, &r, error, sizeof error) == -1 && error[0] && r.validation_proba == NULL, "final without a test set: '%s'", error);
    s.parts[SPLIT_TEST] = saved;

    MlData train = s.parts[SPLIT_TRAIN];
    memset(&s.parts[SPLIT_TRAIN], 0, sizeof s.parts[SPLIT_TRAIN]);
    CHECK(ml_run_experiment(s.parts, false, &o, &r, error, sizeof error) == -1, "empty training set");
    s.parts[SPLIT_TRAIN] = train;

    MlPipelineOptions none = o;
    none.lambda_count = 0;
    CHECK(ml_run_experiment(s.parts, false, &none, &r, error, sizeof error) == -1, "empty grid");
    none.lambda_count = ML_MAX_GRID + 1;
    CHECK(ml_run_experiment(s.parts, false, &none, &r, error, sizeof error) == -1, "grid too long");

    ml_data_free_all(s.parts);
}

static void test_model_file(void)
{
    Synthetic s;
    make_synthetic(&s, 5);
    static const double grid[] = { 0.0, 0.01 };
    MlPipelineOptions o = small_options(grid, 2);
    MlExperiment r;
    char error[300];
    CHECK(ml_run_experiment(s.parts, false, &o, &r, error, sizeof error) == 0, "%s", error);

    CHECK(ml_model_save(TMP_MODEL, &r.model, error, sizeof error) == 0, "%s", error);
    MlModel loaded;
    CHECK(ml_model_load(TMP_MODEL, &loaded, error, sizeof error) == 0, "%s", error);
    CHECK(same_model(&r.model, &loaded), "the loaded model is identical (exact round trip)");

    double a[3], b[3];
    bool same = true;
    for (size_t i = 0; i < 50; i++)
    {
        ml_model_proba(&r.model, &s.parts[SPLIT_TEST].x[i * ML_INPUTS], a);
        ml_model_proba(&loaded, &s.parts[SPLIT_TEST].x[i * ML_INPUTS], b);
        same = same && a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
    }
    CHECK(same, "the loaded model predicts exactly the same");

    /* damaged files */
    FILE *f = fopen(TMP_MODEL, "rb");
    static char text[20000];
    size_t len = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[len] = '\0';

    CHECK(ml_model_load("test_tmp_ml_nothing.txt", &loaded, error, sizeof error) == -1, "missing file");

    char *variants[6];
    const char *names[6] = { "wrong first line", "truncated (no weights)", "wrong feature name", "22 weights instead of 23", "negative scale", "unknown line" };
    for (int v = 0; v < 6; v++)
    {
        variants[v] = malloc(len + 200);
        strcpy(variants[v], text);
    }

    memcpy(variants[0], "something-else", 14);
    *strstr(variants[1], "weights H") = '\0';
    memcpy(strstr(variants[2], "feature h_gf5") + 8, "h_zzz5", 6);
    {
        char *w = strstr(variants[3], "weights A");
        char *last_space = strrchr(w, ' ');
        *last_space = '\n';
        last_space[1] = '\0';
    }
    {
        char *c = strstr(variants[4], "feature h_pts5 ");
        char *end = strchr(c, '\n');
        char *last_space = end;
        while (*last_space != ' ')
            last_space--;
        strcpy(last_space, " -1\n");
        strcat(variants[4], strchr(strstr(text, "feature h_pts5"), '\n'));       /* keep it simple: the rest is then wrong anyway */
    }
    strcat(variants[5], "mystery 1 2 3\n");

    for (int v = 0; v < 6; v++)
    {
        f = fopen(TMP_MODEL, "wb");
        fputs(variants[v], f);
        fclose(f);
        error[0] = '\0';
        CHECK(ml_model_load(TMP_MODEL, &loaded, error, sizeof error) == -1 && error[0] != '\0', "damaged file (%s) must be rejected", names[v]);
        free(variants[v]);
    }

    remove(TMP_MODEL);
    CHECK(ml_model_save("no_such_folder_xyz/model.txt", &r.model, error, sizeof error) == -1 && error[0], "unwritable path");

    ml_experiment_free(&r);
    ml_data_free_all(s.parts);
}

static const char *g_folder = "data/external/pl_history_dashboard";

static void test_real_data(void)
{
    char path[512], error[300];
    snprintf(path, sizeof path, "%s/matches.csv", g_folder);
    FILE *f = fopen(path, "rb");

    if (f == NULL)
    {
        printf("    skipped: %s not found\n", path);
        return;
    }

    fclose(f);

    HistoricalMatch *m = NULL;
    size_t n = 0;
    CHECK(historical_load_matches(path, &m, &n, NULL, error, sizeof error) == 0 && n > 0, "%s", error);

    FeatureRow *rows = NULL;
    size_t row_count = 0;
    CHECK(feature_build(m, n, &rows, &row_count, NULL, error, sizeof error) == 0, "%s", error);

    FeatureSplitStats st[SPLIT_COUNT];
    feature_split_stats(rows, row_count, st);

    MlData parts[SPLIT_COUNT];
    MlLoadReport rep;
    CHECK(ml_from_feature_rows(rows, row_count, parts, &rep) == 0, "load");

    for (int s = 0; s < SPLIT_COUNT; s++)
        CHECK(parts[s].count == st[s].usable, "%s: %zu rows loaded, %zu usable", split_name((SplitId)s), parts[s].count, st[s].usable);

    /* the file written by feature_write_csv loads to the same data */
    CHECK(feature_write_csv(TMP_CSV, rows, row_count, error, sizeof error) == 0, "%s", error);
    MlData from_file[SPLIT_COUNT];
    CHECK(ml_load_features(TMP_CSV, from_file, NULL, error, sizeof error) == 0, "%s", error);
    for (int s = 0; s < SPLIT_COUNT; s++)
        CHECK(from_file[s].count == parts[s].count && memcmp(from_file[s].y, parts[s].y, parts[s].count * sizeof(int)) == 0, "file and memory agree (%s)", split_name((SplitId)s));
    ml_data_free_all(from_file);
    remove(TMP_CSV);

    /* only missing values among usable rows: the two head-to-head statistics */
    size_t missing_elsewhere = 0;
    int ppg = input_index("h2h_ppg"), gd = input_index("h2h_gd");
    for (int s = 0; s < SPLIT_COUNT; s++)
        for (size_t i = 0; i < parts[s].count; i++)
            for (int j = 0; j < ML_INPUTS; j++)
                if (isnan(parts[s].x[i * ML_INPUTS + (size_t)j]) && j != ppg && j != gd)
                    missing_elsewhere++;
    CHECK(missing_elsewhere == 0, "%zu unexpected missing values among usable rows", missing_elsewhere);

    /* tuning mode only: the real test set is not evaluated here */
    static const double grid[] = { 0.0, 0.01 };
    MlPipelineOptions o = small_options(grid, 2);
    o.training.max_iterations = 400;
    MlExperiment r;
    CHECK(ml_run_experiment(parts, false, &o, &r, error, sizeof error) == 0, "%s", error);
    CHECK(!r.test_evaluated && r.test_proba == NULL, "the real test set is not evaluated by this test");
    CHECK(r.validation.log_loss < log(3.0), "validation log loss %.4f is better than a uniform guess (%.4f)", r.validation.log_loss, log(3.0));
    CHECK(r.validation.log_loss < r.baseline_prior[0].log_loss, "validation: model %.4f vs prior %.4f", r.validation.log_loss, r.baseline_prior[0].log_loss);
    printf("    real data, tuning mode, 400 iterations: validation accuracy %.1f%%, log loss %.4f (prior %.4f)\n",
           100 * r.validation.accuracy, r.validation.log_loss, r.baseline_prior[0].log_loss);

    ml_experiment_free(&r);
    ml_data_free_all(parts);
    free(rows);
    free(m);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        g_folder = argv[1];

    run_test("inputs and classes",                     test_inputs_and_classes);
    run_test("softmax is stable",                      test_softmax);
    run_test("gradient equals numeric derivative",     test_gradient_check);
    run_test("training",                               test_training);
    run_test("preprocessing (imputation + scaling)",   test_preprocessor);
    run_test("metrics",                                test_metrics);
    run_test("baselines",                              test_baselines);
    run_test("loading the feature file",               test_loading);
    run_test("pipeline on synthetic data",             test_pipeline_on_synthetic_data);
    run_test("no leakage from validation or test",     test_no_leakage_from_validation_or_test);
    run_test("pipeline errors",                        test_pipeline_errors);
    run_test("model file",                             test_model_file);
    run_test("real data (tuning mode only)",           test_real_data);

    return test_summary();
}