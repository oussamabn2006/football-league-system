#include "stage5_final.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static void set_error(char *error, size_t size, const char *format, ...)
{
    va_list args;

    if (error == NULL || size == 0)
        return;

    va_start(args, format);
    vsnprintf(error, size, format, args);
    va_end(args);
}

static int argmax3(const double *p)
{
    int best = 0;

    if (p[1] > p[best])
        best = 1;
    if (p[2] > p[best])
        best = 2;

    return best;
}

int s5f_check_model(const Ml2Model *model, char *error, size_t error_size)
{
    int i;

    if (model->set.count != S5_FROZEN_INPUTS)
    {
        set_error(error, error_size, "The model has %d inputs, the frozen C0 has %d.", model->set.count, S5_FROZEN_INPUTS);
        return -1;
    }

    for (i = 0; i < S5_FROZEN_INPUTS; i++)
        if (model->set.input[i] != i || strcmp(ml2_input_name(i), s5_frozen_name(i)) != 0)
        {
            set_error(error, error_size, "Model input %d is not frozen input %d (%s).", i, i, s5_frozen_name(i));
            return -1;
        }

    if (model->first_season != S5_FROZEN_FIRST_SEASON || model->last_season != 2020)
    {
        set_error(error, error_size, "The model was fitted on seasons %d..%d, the frozen model uses %d..2020.", model->first_season, model->last_season, S5_FROZEN_FIRST_SEASON);
        return -1;
    }

    if (strcmp(model->label, "stage5-C0-frozen") != 0)
    {
        set_error(error, error_size, "The model label is '%s', not stage5-C0-frozen.", model->label);
        return -1;
    }

    return 0;
}

void s5f_result_free(S5FResult *r)
{
    if (r == NULL)
        return;

    free(r->y);
    free(r->day);
    free(r->season_of);
    free(r->proba);
    r->y = r->day = r->season_of = NULL;
    r->proba = NULL;
}

static void season_metrics(S5FResult *r, const int *pred, const double *base_ll)
{
    int s;
    size_t i;

    for (s = 0; s < S5F_SEASONS; s++)
    {
        S5FSeason *q = &r->season[s];
        double ll = 0, bl = 0;
        size_t correct = 0, home = 0;

        for (i = 0; i < r->n; i++)
            if (r->season_of[i] == q->season)
            {
                ll += s4_match_log_loss(&r->proba[i * 3], r->y[i]);
                bl += base_ll[i];
                correct += (size_t)(pred[i] == r->y[i]);
                home += (size_t)(r->y[i] == 0);
            }

        q->scored = 0;
        for (i = 0; i < r->n; i++)
            q->scored += (size_t)(r->season_of[i] == q->season);

        q->log_loss = q->scored ? ll / (double)q->scored : NAN;
        q->baseline_log_loss = q->scored ? bl / (double)q->scored : NAN;
        q->accuracy = q->scored ? (double)correct / (double)q->scored : NAN;
        q->home_accuracy = q->scored ? (double)home / (double)q->scored : NAN;
    }
}

int s5f_evaluate(const Ml2Model *model, const Ml2Data *train, const Ml2Data *validation, const Ml2Data *test,
                 const S5TestScan *scan, size_t resamples, unsigned seed, S5FResult *out, char *error, size_t error_size)
{
    size_t i, n = 0, counts[3] = { 0, 0, 0 };
    int *pred = NULL, *home = NULL, *quota = NULL;
    double *prior_p = NULL, *base_ll = NULL, *d_ll = NULL, *d_acc = NULL, *ll = NULL, *acc = NULL, wide_p[3];
    int rc = -1, s;

    memset(out, 0, sizeof *out);

    if (s5f_check_model(model, error, error_size) != 0)
        return -1;

    for (i = 0; i < train->count; i++)
        if (train->season[i] > 2020)
        {
            set_error(error, error_size, "A training row is after 2020.");
            return -1;
        }

    for (i = 0; i < validation->count; i++)
        if (validation->season[i] > 2020)
        {
            set_error(error, error_size, "A validation row is after 2020.");
            return -1;
        }

    /* baseline frequencies: usable rows of seasons <= 2020 only */
    for (i = 0; i < train->count; i++)
        counts[train->y[i]]++;
    for (i = 0; i < validation->count; i++)
        counts[validation->y[i]]++;

    out->prior_rows = counts[0] + counts[1] + counts[2];
    if (out->prior_rows == 0)
    {
        set_error(error, error_size, "No rows of seasons <= 2020 for the baseline.");
        return -1;
    }
    for (s = 0; s < 3; s++)
        out->prior[s] = (double)counts[s] / (double)out->prior_rows;

    for (i = 0; i < test->count; i++)
        if (test->season[i] >= S5_TEST_FIRST_SEASON && test->season[i] <= S5_TEST_LAST_SEASON && ml2_row_used(&model->set, test, i))
            n++;

    if (n == 0)
    {
        set_error(error, error_size, "No scorable test rows in seasons %d..%d.", S5_TEST_FIRST_SEASON, S5_TEST_LAST_SEASON);
        return -1;
    }

    if (scan != NULL && n != s5_scan_scored_eligible(scan))
    {
        set_error(error, error_size, "Scored rows (%zu) differ from the scan's eligible count (%zu).", n, s5_scan_scored_eligible(scan));
        return -1;
    }

    out->n = n;
    out->y = malloc(n * sizeof *out->y);
    out->day = malloc(n * sizeof *out->day);
    out->season_of = malloc(n * sizeof *out->season_of);
    out->proba = malloc(n * 3 * sizeof *out->proba);
    pred = malloc(n * sizeof *pred);
    home = calloc(n, sizeof *home);
    quota = malloc(n * sizeof *quota);
    prior_p = malloc(n * 3 * sizeof *prior_p);
    base_ll = malloc(n * sizeof *base_ll);
    d_ll = malloc(n * sizeof *d_ll);
    d_acc = malloc(n * sizeof *d_acc);
    ll = malloc(n * sizeof *ll);
    acc = malloc(n * sizeof *acc);

    if (!out->y || !out->day || !out->season_of || !out->proba || !pred || !home || !quota || !prior_p || !base_ll || !d_ll || !d_acc || !ll || !acc)
    {
        set_error(error, error_size, "Out of memory.");
        goto done;
    }

    n = 0;
    for (i = 0; i < test->count; i++)
    {
        if (test->season[i] < S5_TEST_FIRST_SEASON || test->season[i] > S5_TEST_LAST_SEASON || !ml2_row_used(&model->set, test, i))
            continue;

        ml2_model_proba(model, &test->x[i * ML2_WIDE], wide_p);
        for (s = 0; s < 3; s++)
            if (!isfinite(wide_p[s]))
            {
                set_error(error, error_size, "Non-finite probability for a test row.");
                goto done;
            }

        memcpy(&out->proba[n * 3], wide_p, sizeof wide_p);
        out->y[n] = test->y[i];
        out->day[n] = test->day[i];
        out->season_of[n] = test->season[i];
        n++;
    }

    for (i = 0; i < n; i++)
    {
        pred[i] = argmax3(&out->proba[i * 3]);
        memcpy(&prior_p[i * 3], out->prior, sizeof out->prior);
        base_ll[i] = s4_match_log_loss(out->prior, out->y[i]);
        ll[i] = s4_match_log_loss(&out->proba[i * 3], out->y[i]);
        acc[i] = pred[i] == out->y[i] ? 1.0 : 0.0;
        d_ll[i] = ll[i] - base_ll[i];
        d_acc[i] = acc[i] - (out->y[i] == 0 ? 1.0 : 0.0);
    }

    if (ml_metrics_compute(&out->model, out->y, pred, out->proba, n) != 0 ||
        ml_metrics_compute(&out->home_model, out->y, home, NULL, n) != 0)
    {
        set_error(error, error_size, "Metric computation failed.");
        goto done;
    }

    {
        int prior_pred[1];
        int *pp = malloc(n * sizeof *pp);

        if (pp == NULL)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }
        prior_pred[0] = argmax3(out->prior);
        for (i = 0; i < n; i++)
            pp[i] = prior_pred[0];
        i = (size_t)ml_metrics_compute(&out->prior_model, out->y, pp, prior_p, n);
        free(pp);
        if (i != 0)
        {
            set_error(error, error_size, "Baseline metric computation failed.");
            goto done;
        }
    }

    out->draw_auc = ml2_draw_auc(out->proba, out->y, n);
    for (s = 0; s < 3; s++)
        out->cal_gap[s] = ml2_calibration(out->proba, out->y, n, s, out->cal[s]);

    ml2_quota_predictions(out->proba, n, S5F_DRAW_QUOTA, quota);
    {
        MlMetrics q;
        if (ml_metrics_compute(&q, out->y, quota, out->proba, n) == 0)
        {
            out->quota_accuracy = q.accuracy;
            out->quota_macro_f1 = q.macro_f1;
        }
        for (i = 0; i < n; i++)
            out->quota_predicted_draws += (size_t)(quota[i] == 1);
    }

    for (s = 0; s < S5F_SEASONS; s++)
    {
        out->season[s].season = S5_TEST_FIRST_SEASON + s;
        out->season[s].total = scan != NULL ? scan->total[s] : 0;
    }
    season_metrics(out, pred, base_ll);

    if (scan != NULL)
    {
        out->total = s5_scan_scored_total(scan);
        out->excluded = out->total - s5_scan_scored_eligible(scan);
    }

    out->resamples = resamples;
    out->seed = seed;
    out->model_fingerprint = 0;

    if (s4_bootstrap(ll, out->day, n, resamples, seed, &out->ci_log_loss) != 0 ||
        s4_bootstrap(acc, out->day, n, resamples, seed, &out->ci_accuracy) != 0 ||
        s4_bootstrap(d_ll, out->day, n, resamples, seed, &out->ci_ll_vs_prior) != 0 ||
        s4_bootstrap(d_acc, out->day, n, resamples, seed, &out->ci_acc_vs_home) != 0)
    {
        set_error(error, error_size, "Bootstrap failed.");
        goto done;
    }

    rc = 0;

done:
    free(pred); free(home); free(quota); free(prior_p); free(base_ll); free(d_ll); free(d_acc); free(ll); free(acc);
    if (rc != 0)
        s5f_result_free(out);
    return rc;
}

/* ---- text outputs ---- */

void s5f_print_protocol(FILE *out)
{
    fputs(
        "Final evaluation protocol (proposal A + bootstrap intervals)\n"
        "  Model:     the frozen C0 (43 odds-free inputs), trained on seasons 1992..2020, fingerprint checked against the manifest.\n"
        "  Scored:    seasons 2021..2025, one pass, no refitting, no tuning, no repeat (one-shot lock file).\n"
        "  Excluded:  matches where a team has fewer than 5 earlier matches (counted and reported).\n"
        "  Headline:  log loss. Also: accuracy, macro-F1, Brier score, draw AUC, calibration, per-season results.\n"
        "  Baselines: class frequencies of seasons <= 2020 (constant probabilities), always-home.\n"
        "  Intervals: 95% bootstrap over match dates (10000 resamples, fixed seed) for log loss, accuracy,\n"
        "             model-minus-baseline log loss and model-minus-always-home accuracy.\n"
        "  Secondary: fixed draw quota 26.5% (reported separately, never the headline).\n", out);
}

static void put_ci(FILE *out, const char *name, const S4Bootstrap *b, const char *unit)
{
    fprintf(out, "| %s | %.4f | [%.4f, %.4f] | %s |\n", name, b->mean, b->lo95, b->hi95, unit);
}

void s5f_write_report(FILE *out, const S5FResult *r)
{
    static const char *cls[3] = { "Home", "Draw", "Away" };
    int s, k, j;

    fprintf(out, "# Final evaluation of the frozen model C0\n\n");
    fprintf(out, "Model fingerprint: %016llx. Scored matches: %zu of %zu in seasons %d-%d (%zu excluded: fewer than 5 earlier matches for a team).\n\n",
            r->model_fingerprint, r->n, r->total, S5_TEST_FIRST_SEASON, S5_TEST_LAST_SEASON, r->excluded);

    fprintf(out, "## Headline\n\n| Measure | Model | Class-frequency baseline | Always home |\n|---|---|---|---|\n");
    fprintf(out, "| Log loss | %.4f | %.4f | - |\n", r->model.log_loss, r->prior_model.log_loss);
    fprintf(out, "| Brier | %.4f | %.4f | - |\n", r->model.brier, r->prior_model.brier);
    fprintf(out, "| Accuracy | %.4f | %.4f | %.4f |\n", r->model.accuracy, r->prior_model.accuracy, r->home_model.accuracy);
    fprintf(out, "| Macro-F1 | %.4f | %.4f | %.4f |\n\n", r->model.macro_f1, r->prior_model.macro_f1, r->home_model.macro_f1);
    fprintf(out, "Baseline frequencies (<= 2020, %zu rows): home %.4f, draw %.4f, away %.4f. Draw AUC of P(draw): %.4f.\n\n",
            r->prior_rows, r->prior[0], r->prior[1], r->prior[2], r->draw_auc);

    fprintf(out, "## 95%% bootstrap intervals over match dates (%zu resamples, seed %u)\n\n| Quantity | Estimate | 95%% interval | Note |\n|---|---|---|---|\n", r->resamples, r->seed);
    put_ci(out, "Log loss", &r->ci_log_loss, "lower is better");
    put_ci(out, "Accuracy", &r->ci_accuracy, "");
    put_ci(out, "Log loss, model minus baseline", &r->ci_ll_vs_prior, "negative: model better");
    put_ci(out, "Accuracy, model minus always-home", &r->ci_acc_vs_home, "positive: model better");

    fprintf(out, "\n## Per class\n\n| Class | Precision | Recall | F1 |\n|---|---|---|---|\n");
    for (k = 0; k < 3; k++)
        fprintf(out, "| %s | %.4f | %.4f | %.4f |\n", cls[k], r->model.precision[k], r->model.recall[k], r->model.f1[k]);

    fprintf(out, "\n## Confusion matrix (rows true, columns predicted)\n\n| | Home | Draw | Away |\n|---|---|---|---|\n");
    for (k = 0; k < 3; k++)
        fprintf(out, "| %s | %zu | %zu | %zu |\n", cls[k], r->model.confusion[k][0], r->model.confusion[k][1], r->model.confusion[k][2]);

    fprintf(out, "\n## Per season\n\n| Season | Matches | Scored | Log loss | Baseline log loss | Accuracy | Always-home |\n|---|---|---|---|---|---|---|\n");
    for (s = 0; s < S5F_SEASONS; s++)
        fprintf(out, "| %d | %zu | %zu | %.4f | %.4f | %.4f | %.4f |\n", r->season[s].season, r->season[s].total, r->season[s].scored,
                r->season[s].log_loss, r->season[s].baseline_log_loss, r->season[s].accuracy, r->season[s].home_accuracy);

    fprintf(out, "\n## Calibration (ten equal-size groups, one class against the rest)\n\nMean absolute gap: home %.4f, draw %.4f, away %.4f.\n\n", r->cal_gap[0], r->cal_gap[1], r->cal_gap[2]);
    for (k = 0; k < 3; k++)
    {
        fprintf(out, "%s: ", cls[k]);
        for (j = 0; j < ML2_CAL_GROUPS; j++)
            fprintf(out, "%s%.3f/%.3f", j ? "  " : "", r->cal[k][j].mean_predicted, r->cal[k][j].observed);
        fputs("  (predicted/observed)\n\n", out);
    }

    fprintf(out, "## Secondary: fixed draw quota %.1f%%\n\nAccuracy %.4f, macro-F1 %.4f, %zu matches predicted as draws. Not a headline result.\n",
            S5F_DRAW_QUOTA * 100.0, r->quota_accuracy, r->quota_macro_f1, r->quota_predicted_draws);
}

int s5f_write_outputs(const char *prefix, const S5FResult *r, char *error, size_t error_size)
{
    char path[640];
    FILE *f;
    size_t i;
    int s;

    snprintf(path, sizeof path, "%s_results.md", prefix);
    if ((f = fopen(path, "wb")) == NULL) { set_error(error, error_size, "Cannot write %s.", path); return -1; }
    s5f_write_report(f, r);
    if (fclose(f) != 0) { set_error(error, error_size, "Cannot write %s.", path); return -1; }

    snprintf(path, sizeof path, "%s_per_season.csv", prefix);
    if ((f = fopen(path, "wb")) == NULL) { set_error(error, error_size, "Cannot write %s.", path); return -1; }
    fputs("season,matches,scored,log_loss,baseline_log_loss,accuracy,always_home_accuracy\n", f);
    for (s = 0; s < S5F_SEASONS; s++)
        fprintf(f, "%d,%zu,%zu,%.6f,%.6f,%.6f,%.6f\n", r->season[s].season, r->season[s].total, r->season[s].scored,
                r->season[s].log_loss, r->season[s].baseline_log_loss, r->season[s].accuracy, r->season[s].home_accuracy);
    if (fclose(f) != 0) { set_error(error, error_size, "Cannot write %s.", path); return -1; }

    snprintf(path, sizeof path, "%s_predictions.csv", prefix);
    if ((f = fopen(path, "wb")) == NULL) { set_error(error, error_size, "Cannot write %s.", path); return -1; }
    fputs("season,day,result,p_home,p_draw,p_away\n", f);
    for (i = 0; i < r->n; i++)
        fprintf(f, "%d,%d,%c,%.8f,%.8f,%.8f\n", r->season_of[i], r->day[i], "HDA"[r->y[i]], r->proba[i * 3], r->proba[i * 3 + 1], r->proba[i * 3 + 2]);
    if (fclose(f) != 0) { set_error(error, error_size, "Cannot write %s.", path); return -1; }

    return 0;
}
