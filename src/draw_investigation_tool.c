/*
 * draw_investigation_tool: read-only analysis of the draw weakness.
 *
 * Loads the SAVED model (trained on train only) and the VALIDATION rows.
 * It never retrains, never changes the model, and never reads test labels:
 * rows of test seasons are dropped while the feature file is copied to a
 * temporary file, before any parser sees them.
 *
 * Usage: draw_investigation_tool FEATURES_CSV MODEL_TXT REPORT_MD
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ml_baseline.h"
#include "ml_dataset.h"
#include "ml_metrics.h"
#include "ml_model.h"

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double percentile(const double *sorted, size_t n, double q)
{
    if (n == 0) return NAN;
    double pos = q * (double)(n - 1);
    size_t lo = (size_t)floor(pos), hi = (size_t)ceil(pos);
    return sorted[lo] + (sorted[hi] - sorted[lo]) * (pos - (double)lo);
}

/* Copies the feature file without the rows of test seasons. */
static int filter_without_test(const char *in, const char *out)
{
    FILE *f = fopen(in, "rb"), *g = fopen(out, "wb");
    char line[8192];
    int first = 1, kept = 0;
    if (!f || !g) { if (f) fclose(f); if (g) fclose(g); return -1; }
    while (fgets(line, sizeof line, f))
    {
        if (!first)
        {
            const char *c1 = strchr(line, ',');
            int season = c1 ? atoi(c1 + 1) : 0;
            if (feature_split_of(season) == SPLIT_TEST) continue;
            kept++;
        }
        first = 0;
        fputs(line, g);
    }
    fclose(f);
    fclose(g);
    return kept;
}

typedef struct { const double *p; const double *raw; const int *y; const int *season; size_t n; } Val;

static int argmax3(const double *p) { return p[0] >= p[1] && p[0] >= p[2] ? 0 : (p[1] >= p[2] ? 1 : 2); }
static int argmax_ha(const double *p) { return p[0] >= p[2] ? 0 : 2; }

typedef enum { RULE_ARGMAX, RULE_THRESHOLD, RULE_MARGIN, RULE_SCALE } Rule;

static int decide(Rule r, double param, const double *p)
{
    switch (r)
    {
    case RULE_ARGMAX: return argmax3(p);
    case RULE_THRESHOLD: return p[1] >= param ? 1 : argmax_ha(p);
    case RULE_MARGIN: return fabs(p[0] - p[2]) < param ? 1 : argmax_ha(p);
    case RULE_SCALE: { double q[3] = { p[0], p[1] * param, p[2] }; return argmax3(q); }
    }
    return 0;
}

/* Evaluates a rule on rows with lo <= season <= hi. */
static int eval_rule(const Val *v, Rule r, double param, int lo, int hi, MlMetrics *m, size_t counts[3])
{
    int *y = malloc(v->n * sizeof *y), *pr = malloc(v->n * sizeof *pr);
    size_t k = 0;
    counts[0] = counts[1] = counts[2] = 0;
    for (size_t i = 0; i < v->n; i++)
    {
        if (v->season[i] < lo || v->season[i] > hi) continue;
        y[k] = v->y[i];
        pr[k] = decide(r, param, v->p + 3 * i);
        counts[pr[k]]++;
        k++;
    }
    int rc = k ? ml_metrics_compute(m, y, pr, NULL, k) : -1;
    free(y); free(pr);
    return rc;
}

static void row(FILE *o, const char *label, const MlMetrics *m, const size_t c[3])
{
    fprintf(o, "| %s | %zu / %zu / %zu | %.1f%% | %.3f | %.2f / %.2f | %.2f / %.2f | %.2f / %.2f |\n", label,
            c[0], c[1], c[2], 100 * m->accuracy, m->macro_f1, m->precision[0], m->recall[0],
            m->precision[1], m->recall[1], m->precision[2], m->recall[2]);
}
static void head(FILE *o, const char *first)
{
    fprintf(o, "| %s | predicted H / D / A | accuracy | macro-F1 | H prec / rec | D prec / rec | A prec / rec |\n"
               "|---|---|---|---|---|---|---|\n", first);
}

static void sweep(FILE *o, const Val *v, Rule r, const char *name, const double *params, size_t np,
                  double *best_f1_param, double *best_acc_param)
{
    double bf = -1, ba = -1;
    head(o, name);
    for (size_t i = 0; i < np; i++)
    {
        MlMetrics m; size_t c[3]; char lab[40];
        eval_rule(v, r, params[i], 0, 9999, &m, c);
        snprintf(lab, sizeof lab, "%.3f", params[i]);
        row(o, lab, &m, c);
        if (m.macro_f1 > bf) { bf = m.macro_f1; *best_f1_param = params[i]; }
        if (m.accuracy > ba) { ba = m.accuracy; *best_acc_param = params[i]; }
    }
    fprintf(o, "\n");
}

typedef struct { double p; int hit; } Pr;
static int cmp_pr(const void *x, const void *y)
{
    double d = ((const Pr *)x)->p - ((const Pr *)y)->p;
    return (d > 0) - (d < 0);
}

static void calibration(FILE *o, const Val *v, int cls, const char *name)
{
    size_t *idx = malloc(v->n * sizeof *idx);
    for (size_t i = 0; i < v->n; i++) idx[i] = i;
    /* simple insertion-free sort by probability via qsort on pairs */
    Pr *a = malloc(v->n * sizeof *a);
    for (size_t i = 0; i < v->n; i++) { a[i].p = v->p[3 * i + cls]; a[i].hit = v->y[i] == cls; }
    qsort(a, v->n, sizeof *a, cmp_pr);
    fprintf(o, "**%s** (ten groups of equal size, sorted by predicted probability)\n\n"
               "| group | n | mean predicted | observed | gap (obs - pred) |\n|---|---|---|---|---|\n", name);
    double ece = 0;
    for (int b = 0; b < 10; b++)
    {
        size_t s = v->n * (size_t)b / 10, e = v->n * (size_t)(b + 1) / 10, h = 0;
        double sp = 0;
        for (size_t i = s; i < e; i++) { sp += a[i].p; h += (size_t)a[i].hit; }
        double mp = sp / (double)(e - s), ob = (double)h / (double)(e - s);
        ece += fabs(ob - mp) * (double)(e - s) / (double)v->n;
        fprintf(o, "| %d | %zu | %.3f | %.3f | %+.3f |\n", b + 1, e - s, mp, ob, ob - mp);
    }
    fprintf(o, "\nWeighted mean absolute gap: %.4f\n\n", ece);
    free(a); free(idx);
}

int main(int argc, char **argv)
{
    if (argc != 4) { fprintf(stderr, "Usage: %s FEATURES_CSV MODEL_TXT REPORT_MD\n", argv[0]); return 1; }
    char tmp[512], err[300];
    snprintf(tmp, sizeof tmp, "%s.validation_only.tmp", argv[3]);
    if (filter_without_test(argv[1], tmp) < 0) { fprintf(stderr, "Cannot filter %s\n", argv[1]); return 1; }

    MlData parts[SPLIT_COUNT]; MlLoadReport lr; MlModel model;
    if (ml_load_features(tmp, parts, &lr, err, sizeof err) != 0) { fprintf(stderr, "%s\n", err); return 1; }
    remove(tmp);
    if (ml_model_load(argv[2], &model, err, sizeof err) != 0) { fprintf(stderr, "%s\n", err); return 1; }
    if (parts[SPLIT_TEST].count != 0) { fprintf(stderr, "Test rows leaked into memory\n"); return 1; }

    const MlData *V = &parts[SPLIT_VALIDATION];
    size_t n = V->count;
    double *p = malloc(n * 3 * sizeof *p);
    for (size_t i = 0; i < n; i++) ml_model_proba(&model, V->x + i * ML_INPUTS, p + 3 * i);
    Val v = { p, V->x, V->y, V->season, n };

    FILE *o = fopen(argv[3], "wb");
    if (!o) { fprintf(stderr, "Cannot create %s\n", argv[3]); return 1; }

    fprintf(o, "# Draw-prediction investigation (validation only)\n\n"
               "- Model: `%s` (trained on: %s, lambda %g, seasons %d-%d), unchanged.\n"
               "- Data: %zu validation rows. Test-season rows were removed before loading; no test label was read.\n"
               "- No retraining, no class weights, no `--final`. All probabilities are the original ones.\n\n",
            argv[2], model.trained_on, model.lambda, model.first_season, model.last_season, n);

    /* 1. draw probability distribution */
    size_t nd = 0, nn = 0;
    double *pd = malloc(n * sizeof *pd), *pn = malloc(n * sizeof *pn);
    size_t rank[3] = {0, 0, 0};
    for (size_t i = 0; i < n; i++)
    {
        const double *q = p + 3 * i;
        if (v.y[i] == 1)
        {
            pd[nd++] = q[1];
            int better = (q[0] > q[1]) + (q[2] > q[1]);
            rank[better]++;
        }
        else pn[nn++] = q[1];
    }
    qsort(pd, nd, sizeof *pd, cmp_double);
    qsort(pn, nn, sizeof *pn, cmp_double);
    double sd = 0, sn = 0;
    for (size_t i = 0; i < nd; i++) sd += pd[i];
    for (size_t i = 0; i < nn; i++) sn += pn[i];

    fprintf(o, "## 1. Predicted draw probability P(D)\n\n"
               "| group | n | mean | min | p5 | p25 | median | p75 | p90 | p95 | max |\n|---|---|---|---|---|---|---|---|---|---|---|\n");
    fprintf(o, "| actual draws | %zu | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f |\n", nd, sd / (double)nd,
            pd[0], percentile(pd, nd, .05), percentile(pd, nd, .25), percentile(pd, nd, .5), percentile(pd, nd, .75),
            percentile(pd, nd, .9), percentile(pd, nd, .95), pd[nd - 1]);
    fprintf(o, "| other results | %zu | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f |\n\n", nn, sn / (double)nn,
            pn[0], percentile(pn, nn, .05), percentile(pn, nn, .25), percentile(pn, nn, .5), percentile(pn, nn, .75),
            percentile(pn, nn, .9), percentile(pn, nn, .95), pn[nn - 1]);

    /* AUC of P(D) for draw vs non-draw */
    double wins = 0;
    for (size_t i = 0; i < nd; i++)
        for (size_t j = 0; j < nn; j++) wins += pd[i] > pn[j] ? 1.0 : (pd[i] == pn[j] ? 0.5 : 0.0);
    fprintf(o, "Ranking power of P(D): AUC (draw vs not draw) = %.3f (0.5 = no signal).\n\n", wins / ((double)nd * (double)nn));

    fprintf(o, "## 2. Rank of Draw among the three probabilities, for actual draws\n\n"
               "| rank of Draw | draws | share |\n|---|---|---|\n"
               "| highest (argmax = D) | %zu | %.1f%% |\n| second | %zu | %.1f%% |\n| lowest | %zu | %.1f%% |\n\n",
            rank[0], 100.0 * (double)rank[0] / (double)nd, rank[1], 100.0 * (double)rank[1] / (double)nd,
            rank[2], 100.0 * (double)rank[2] / (double)nd);

    /* 3. counts + baseline decision */
    MlMetrics base; size_t c[3];
    eval_rule(&v, RULE_ARGMAX, 0, 0, 9999, &base, c);
    fprintf(o, "## 3. Predictions per class (original argmax)\n\nH = %zu, D = %zu, A = %zu (expected from the earlier report: 1246 / 7 / 575).\n\n", c[0], c[1], c[2]);
    size_t td[3] = {0, 0, 0};
    for (size_t i = 0; i < n; i++) td[v.y[i]]++;
    fprintf(o, "Actual: H = %zu, D = %zu, A = %zu.\n\n", td[0], td[1], td[2]);

    /* 4/5. decision rules */
    fprintf(o, "## 4. Decision rules on validation (probabilities unchanged)\n\n"
               "Rules: **threshold** = predict D when P(D) >= t, otherwise the larger of P(H), P(A). "
               "**margin** = predict D when |P(H) - P(A)| < m. **scale** = argmax after multiplying P(D) by w.\n\n");
    head(o, "rule");
    row(o, "argmax (original)", &base, c);
    fprintf(o, "\n");

    double th[32], mg[32], sc[32]; size_t nt = 0, nm = 0, ns = 0;
    for (double t = 0.20; t <= 0.341; t += 0.01) th[nt++] = t;
    for (double m = 0.02; m <= 0.321; m += 0.02) mg[nm++] = m;
    for (double w = 1.0; w <= 2.001; w += 0.1) sc[ns++] = w;
    double bf_t, ba_t, bf_m, ba_m, bf_s, ba_s;
    fprintf(o, "### 4a. Threshold on P(D)\n\n"); sweep(o, &v, RULE_THRESHOLD, "t", th, nt, &bf_t, &ba_t);
    fprintf(o, "### 4b. Margin |P(H) - P(A)|\n\n"); sweep(o, &v, RULE_MARGIN, "m", mg, nm, &bf_m, &ba_m);
    fprintf(o, "### 4c. Draw probability multiplier\n\n"); sweep(o, &v, RULE_SCALE, "w", sc, ns, &bf_s, &ba_s);

    /* honest check: choose on 2016-2018, evaluate on 2019-2020 */
    fprintf(o, "### 4d. Honest check inside validation\n\n"
               "Parameter chosen by macro-F1 on seasons 2016-2018 only, then measured on seasons 2019-2020 (not used for the choice). "
               "A gain that disappears here is selection noise.\n\n");
    head(o, "rule (chosen on 2016-18) -> evaluated on 2019-20");
    struct { const char *name; Rule r; const double *par; size_t np; } rules[3] =
        { { "threshold", RULE_THRESHOLD, th, nt }, { "margin", RULE_MARGIN, mg, nm }, { "scale", RULE_SCALE, sc, ns } };
    MlMetrics m0; size_t c0[3];
    eval_rule(&v, RULE_ARGMAX, 0, 2019, 9999, &m0, c0);
    row(o, "argmax -> 2019-20", &m0, c0);
    for (int k = 0; k < 3; k++)
    {
        double best = -1, bp = rules[k].par[0];
        for (size_t i = 0; i < rules[k].np; i++)
        {
            MlMetrics mm; size_t cc[3];
            if (eval_rule(&v, rules[k].r, rules[k].par[i], 0, 2018, &mm, cc) == 0 && mm.macro_f1 > best) { best = mm.macro_f1; bp = rules[k].par[i]; }
        }
        MlMetrics mm; size_t cc[3]; char lab[64];
        eval_rule(&v, rules[k].r, bp, 2019, 9999, &mm, cc);
        snprintf(lab, sizeof lab, "%s %.2f -> 2019-20", rules[k].name, bp);
        row(o, lab, &mm, cc);
    }
    fprintf(o, "\n");

    /* 6. form heuristic */
    int *fp = malloc(n * sizeof *fp); MlMetrics fm;
    size_t fc[3] = {0, 0, 0};
    for (size_t i = 0; i < n; i++) { fp[i] = ml_baseline_form_class(V->x + i * ML_INPUTS); fc[fp[i]]++; }
    ml_metrics_compute(&fm, v.y, fp, NULL, n);
    fprintf(o, "## 5. Why the form heuristic has a higher macro-F1\n\n");
    head(o, "predictor");
    row(o, "logistic regression (argmax)", &base, c);
    row(o, "form heuristic", &fm, fc);
    fprintf(o, "\nForm heuristic confusion matrix (rows true H/D/A, columns predicted H/D/A):\n\n");
    for (int a = 0; a < 3; a++) fprintf(o, "- %c: %zu / %zu / %zu\n", ml_class_letter(a), fm.confusion[a][0], fm.confusion[a][1], fm.confusion[a][2]);
    fprintf(o, "\nF1 per class: model H %.3f D %.3f A %.3f; form H %.3f D %.3f A %.3f.\n\n",
            base.f1[0], base.f1[1], base.f1[2], fm.f1[0], fm.f1[1], fm.f1[2]);

    /* 7. margin */
    double acc = base.accuracy, half = 1.96 * sqrt(acc * (1 - acc) / (double)n);
    double z = 1.96, nf = (double)n, centre = (acc + z * z / (2 * nf)) / (1 + z * z / nf);
    double w = z * sqrt(acc * (1 - acc) / nf + z * z / (4 * nf * nf)) / (1 + z * z / nf);
    fprintf(o, "## 6. The accuracy uncertainty\n\n"
               "`accuracy_margin = 1.96 * sqrt(acc * (1 - acc) / n)` (src/ml_metrics.c line 37): the normal-approximation 95%% interval for a proportion. "
               "Here acc = %.4f, n = %zu: 1.96 * sqrt(%.4f * %.4f / %zu) = %.4f, i.e. +/-%.1f points.\n"
               "Wilson interval for comparison: %.1f%% to %.1f%%.\n"
               "It treats the 1828 matches as independent draws and ignores that the model was tuned on this same set. "
               "It describes sampling noise of this one set, not the difference between two predictors, and not future seasons.\n\n",
            acc, n, acc, 1 - acc, n, half, 100 * half, 100 * (centre - w), 100 * (centre + w));

    /* 8. calibration */
    fprintf(o, "## 7. Calibration for all three classes (one-vs-rest)\n\n");
    calibration(o, &v, 0, "Home win"); calibration(o, &v, 1, "Draw"); calibration(o, &v, 2, "Away win");

    fclose(o);
    ml_data_free_all(parts);
    free(p); free(pd); free(pn); free(fp);
    printf("Report written to %s\n", argv[3]);
    return 0;
}