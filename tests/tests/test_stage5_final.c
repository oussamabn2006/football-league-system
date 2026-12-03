/*
 * Tests for the final-evaluation module (stage5_final.c). Synthetic data and hand-made models only:
 * no real data, no frozen artifacts. Also checks that S5_FINAL_ENABLED is still 0 in stage5.h.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stage5_final.h"
#include "test_util.h"

_Static_assert(S5_FINAL_ENABLED == 0, "stage5.h must stay closed");

static unsigned g_state = 7;
static double uni(void)
{
    g_state = g_state * 1664525u + 1013904223u;
    return ((double)(g_state >> 8) + 0.5) / 16777216.0;
}

static void make_model(Ml2Model *m, double signal)
{
    int i;

    memset(m, 0, sizeof *m);
    ml2_feature_set_from_groups(ML2_MASK_ODDS_FREE, &m->set);
    m->pre.count = m->set.count;
    for (i = 0; i < m->set.count; i++)
        m->pre.scale[i] = 1.0;
    m->regression.features = (size_t)m->set.count;
    m->regression.w[0][0] = signal;      /* home logit rises with input 0, away falls */
    m->regression.w[2][0] = -signal;
    m->first_season = 1992;
    m->last_season = 2020;
    snprintf(m->label, sizeof m->label, "stage5-C0-frozen");
    snprintf(m->trained_on, sizeof m->trained_on, "train+validation");
}

/* rows: x0 random; class drawn from the signal model's own probabilities */
static void fill(Ml2Data *d, const Ml2Model *gen, int season_first, int season_last, int per_season)
{
    int s, k, day = 1000;

    for (s = season_first; s <= season_last; s++)
        for (k = 0; k < per_season; k++)
        {
            double w[ML2_WIDE] = { 0 }, p[3], u = uni();
            int cls;

            w[0] = (uni() - 0.5) * 4.0;
            ml2_model_proba(gen, w, p);
            cls = u < p[0] ? 0 : (u < p[0] + p[1] ? 1 : 2);
            ml2_data_append(d, w, cls, s, day + k / 3 + (s - season_first) * 400, false);
        }
}

static void test_flat_model_is_ln3(void)
{
    Ml2Model flat, gen;
    Ml2Data tr = { 0 }, va = { 0 }, te = { 0 };
    S5FResult r;
    char err[256] = "";

    make_model(&flat, 0.0);
    make_model(&gen, 1.5);
    fill(&tr, &gen, 2010, 2015, 100);
    fill(&va, &gen, 2016, 2020, 100);
    fill(&te, &gen, 2021, 2025, 200);

    CHECK(s5f_evaluate(&flat, &tr, &va, &te, NULL, 500, 1u, &r, err, sizeof err) == 0, "evaluate: %s", err);
    CHECK(r.n == 1000, "n %zu", r.n);
    CHECK(fabs(r.model.log_loss - log(3.0)) < 1e-9, "flat model log loss %.9f", r.model.log_loss);
    CHECK(fabs(r.model.brier - 2.0 / 3.0) < 1e-9, "flat Brier %.9f", r.model.brier);
    CHECK(fabs(r.ci_log_loss.mean - log(3.0)) < 1e-9 && fabs(r.ci_log_loss.lo95 - log(3.0)) < 1e-9, "constant loss: zero-width interval");
    CHECK(r.prior_model.log_loss < log(3.0) + 1e-9, "the frequency baseline is no worse than flat");
    s5f_result_free(&r);
    ml2_data_free_all((Ml2Data[]){ tr, va, te });
}

static void test_signal_model_beats_baseline(void)
{
    Ml2Model gen;
    Ml2Data tr = { 0 }, va = { 0 }, te = { 0 };
    S5FResult r;
    char err[256] = "";
    int s;
    size_t sum = 0;
    FILE *f;

    make_model(&gen, 1.5);
    g_state = 99;
    fill(&tr, &gen, 2010, 2015, 150);
    fill(&va, &gen, 2016, 2020, 150);
    fill(&te, &gen, 2021, 2025, 300);

    CHECK(s5f_evaluate(&gen, &tr, &va, &te, NULL, 1000, S5F_BOOTSTRAP_SEED, &r, err, sizeof err) == 0, "evaluate: %s", err);
    CHECK(r.model.log_loss < r.prior_model.log_loss, "model %.4f beats baseline %.4f", r.model.log_loss, r.prior_model.log_loss);
    CHECK(r.ci_ll_vs_prior.hi95 < 0, "interval of the log-loss difference is below 0 [%.4f, %.4f]", r.ci_ll_vs_prior.lo95, r.ci_ll_vs_prior.hi95);
    CHECK(r.ci_log_loss.lo95 <= r.model.log_loss && r.model.log_loss <= r.ci_log_loss.hi95, "estimate inside its interval");
    CHECK(fabs(r.ci_log_loss.mean - r.model.log_loss) < 1e-9 && fabs(r.ci_accuracy.mean - r.model.accuracy) < 1e-9, "bootstrap means equal the plain metrics");
    CHECK(fabs(r.prior[0] + r.prior[1] + r.prior[2] - 1.0) < 1e-12 && r.prior_rows == 1650, "prior from <= 2020 rows only");
    CHECK(r.home_model.accuracy == (double)r.home_model.confusion[0][0] / (double)r.n, "always-home accuracy");
    CHECK(r.draw_auc >= 0.0 && r.draw_auc <= 1.0, "draw AUC");

    for (s = 0; s < S5F_SEASONS; s++)
    {
        CHECK(r.season[s].season == 2021 + s && r.season[s].scored == 300, "season %d scored %zu", r.season[s].season, r.season[s].scored);
        sum += r.season[s].scored;
    }
    CHECK(sum == r.n, "seasons add up");

    /* same seed, same result */
    {
        S5FResult r2;
        CHECK(s5f_evaluate(&gen, &tr, &va, &te, NULL, 1000, S5F_BOOTSTRAP_SEED, &r2, err, sizeof err) == 0, "again");
        CHECK(r2.ci_log_loss.lo95 == r.ci_log_loss.lo95 && r2.ci_log_loss.hi95 == r.ci_log_loss.hi95, "deterministic bootstrap");
        s5f_result_free(&r2);
    }

    /* outputs */
    CHECK(s5f_write_outputs("test_tmp_s5final", &r, err, sizeof err) == 0, "outputs: %s", err);
    f = fopen("test_tmp_s5final_predictions.csv", "rb");
    CHECK(f != NULL, "predictions file");
    if (f)
        fclose(f);
    remove("test_tmp_s5final_results.md");
    remove("test_tmp_s5final_per_season.csv");
    remove("test_tmp_s5final_predictions.csv");

    s5f_result_free(&r);
    ml2_data_free_all((Ml2Data[]){ tr, va, te });
}

static void test_refusals(void)
{
    Ml2Model gen, bad;
    Ml2Data tr = { 0 }, va = { 0 }, te = { 0 };
    S5FResult r;
    S5TestScan scan;
    char err[256] = "";

    make_model(&gen, 1.0);
    g_state = 5;
    fill(&tr, &gen, 2010, 2015, 50);
    fill(&va, &gen, 2016, 2020, 50);
    fill(&te, &gen, 2021, 2026, 50);        /* 2026 rows must be ignored */

    CHECK(s5f_evaluate(&gen, &tr, &va, &te, NULL, 200, 1u, &r, err, sizeof err) == 0 && r.n == 250, "2026 never scored (n=%zu)", r.n);
    s5f_result_free(&r);

    bad = gen;
    bad.last_season = 2021;
    CHECK(s5f_check_model(&bad, err, sizeof err) != 0, "model trained through 2021 is refused");
    bad = gen;
    snprintf(bad.label, sizeof bad.label, "other");
    CHECK(s5f_check_model(&bad, err, sizeof err) != 0, "wrong label is refused");
    bad = gen;
    bad.set.count = 22;
    CHECK(s5f_check_model(&bad, err, sizeof err) != 0, "22-input model is refused");

    memset(&scan, 0, sizeof scan);
    scan.eligible[0] = 10;
    scan.total[0] = 12;
    CHECK(s5f_evaluate(&gen, &tr, &va, &te, &scan, 200, 1u, &r, err, sizeof err) != 0, "scan count mismatch is refused");

    /* a training row after 2020 is refused */
    ml2_data_append(&tr, (double[ML2_WIDE]){ 0 }, 0, 2021, 5000, false);
    CHECK(s5f_evaluate(&gen, &tr, &va, &te, NULL, 200, 1u, &r, err, sizeof err) != 0, "leaked training row is refused");

    ml2_data_free_all((Ml2Data[]){ tr, va, te });
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    run_test("flat model has log loss ln 3", test_flat_model_is_ln3);
    run_test("signal model beats the frequency baseline, intervals", test_signal_model_beats_baseline);
    run_test("refusals: bad model, leaked rows, scan mismatch, 2026 ignored", test_refusals);
    return test_summary();
}
