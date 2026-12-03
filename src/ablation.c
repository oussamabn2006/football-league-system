#include "ablation.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define M_V1 ML2_MASK(ML2_G_V1)
#define M_ADD(g) (M_V1 | ML2_MASK(g))
#define M_MINUS(g) (ML2_MASK_ODDS_FREE & ~ML2_MASK(g))
#define M_MKT ML2_MASK(ML2_G_MKT)

static const AblVariantDef VARIANTS[ABL_VARIANTS] = {
    {  1, "control_v1",        ABL_POP_FULL,     M_V1 },
    {  2, "v1+DR",             ABL_POP_FULL,     M_ADD(ML2_G_DR) },
    {  3, "v1+GAP",            ABL_POP_FULL,     M_ADD(ML2_G_GAP) },
    {  4, "v1+LOW",            ABL_POP_FULL,     M_ADD(ML2_G_LOW) },
    {  5, "v1+H2H",            ABL_POP_FULL,     M_ADD(ML2_G_H2H) },
    {  6, "v1+LG",             ABL_POP_FULL,     M_ADD(ML2_G_LG) },
    {  7, "all_43",            ABL_POP_FULL,     ML2_MASK_ODDS_FREE },
    {  8, "all_43-DR",         ABL_POP_FULL,     M_MINUS(ML2_G_DR) },
    {  9, "all_43-GAP",        ABL_POP_FULL,     M_MINUS(ML2_G_GAP) },
    { 10, "all_43-LOW",        ABL_POP_FULL,     M_MINUS(ML2_G_LOW) },
    { 11, "all_43-H2H",        ABL_POP_FULL,     M_MINUS(ML2_G_H2H) },
    { 12, "all_43-LG",         ABL_POP_FULL,     M_MINUS(ML2_G_LG) },
    { 13, "matched_v1",        ABL_POP_ODDS,     M_V1 },
    { 14, "market_only",       ABL_POP_ODDS,     M_MKT },
    { 15, "v1+market",         ABL_POP_ODDS,     M_V1 | M_MKT },
    { 16, "matched_all_43",    ABL_POP_ODDS,     ML2_MASK_ODDS_FREE },
    { 17, "all_46",            ABL_POP_ODDS,     ML2_MASK_ALL },
    { 18, "raw_odds",          ABL_POP_NONE,     0 },
    { 19, "v1_from2007",       ABL_POP_FROM2007, M_V1 },
    { 20, "v1+market_2007",    ABL_POP_FROM2007, M_V1 | M_MKT },
    { 21, "all_46_from2007",   ABL_POP_FROM2007, ML2_MASK_ALL },
};

static const AblPairDef PAIRS[ABL_PAIRS] = {
    {  2,  1, ABL_ROLE_DECISION,    "add DR to V1" },
    {  3,  1, ABL_ROLE_DECISION,    "add GAP to V1" },
    {  4,  1, ABL_ROLE_DECISION,    "add LOW to V1" },
    {  5,  1, ABL_ROLE_DECISION,    "add H2H to V1" },
    {  6,  1, ABL_ROLE_DECISION,    "add LG to V1" },
    {  7,  8, ABL_ROLE_DECISION,    "remove DR from all_43" },
    {  7,  9, ABL_ROLE_DECISION,    "remove GAP from all_43" },
    {  7, 10, ABL_ROLE_DECISION,    "remove LOW from all_43" },
    {  7, 11, ABL_ROLE_DECISION,    "remove H2H from all_43" },
    {  7, 12, ABL_ROLE_DECISION,    "remove LG from all_43" },
    {  7,  1, ABL_ROLE_INFO,        "all_43 against V1 (descriptive)" },
    { 15, 13, ABL_ROLE_MARKET,      "add market to V1 (matched rows)" },
    { 17, 16, ABL_ROLE_MARKET,      "add market to all_43 (matched rows)" },
    { 14, 13, ABL_ROLE_MARKET,      "market only against V1 (matched rows)" },
    { 14, 18, ABL_ROLE_MARKET,      "market-only model against raw odds" },
    { 17, 18, ABL_ROLE_MARKET,      "all_46 against raw odds" },
    { 20, 19, ABL_ROLE_SENSITIVITY, "add market to V1 (2007-2015 training)" },
    { 21, 19, ABL_ROLE_SENSITIVITY, "all_46 against V1 (2007-2015 training)" },
};

static const char *const ROLE_NAMES[] = { "decision", "info", "market", "sensitivity" };
static const char *const WINDOW_NAMES[] = { "selection", "confirmation", "validation" };

const AblVariantDef *abl_variant(int id) { return id >= 1 && id <= ABL_VARIANTS ? &VARIANTS[id - 1] : NULL; }
const AblPairDef *abl_pair(int index) { return index >= 0 && index < ABL_PAIRS ? &PAIRS[index] : NULL; }
const char *abl_role_name(AblRole role) { return ROLE_NAMES[role]; }
const char *abl_window_name(AblWindowId w) { return WINDOW_NAMES[w]; }

int abl_variant_set(int id, Ml2FeatureSet *set)
{
    const AblVariantDef *v = abl_variant(id);
    return v == NULL || v->mask == 0 ? -1 : ml2_feature_set_from_groups(v->mask, set);
}

AblOptions abl_default_options(void)
{
    AblOptions o;
    memset(&o, 0, sizeof o);
    o.selection_last_season = 2018;
    o.resamples = 2000;
    o.seed = ABL_DEFAULT_SEED;
    o.check_quota_rate = true;
    return o;
}

static void set_error(char *error, size_t size, const char *fmt, ...)
{
    if (error == NULL || size == 0)
        return;
    va_list args;
    va_start(args, fmt);
    vsnprintf(error, size, fmt, args);
    va_end(args);
}

void abl_study_free(AblStudy *study)
{
    for (int i = 0; i < ABL_VARIANTS; i++)
    {
        free(study->variant[i].index);
        free(study->variant[i].y);
        free(study->variant[i].season_of);
        free(study->variant[i].day);
        free(study->variant[i].proba);
    }
    memset(study, 0, sizeof *study);
}

/* ---- populations ---- */

static int copy_rows(Ml2Data *to, const Ml2Data *from, bool (*keep)(const Ml2Data *, size_t))
{
    for (size_t i = 0; i < from->count; i++)
        if (keep == NULL || keep(from, i))
            if (ml2_data_append(to, from->x + i * ML2_WIDE, from->y[i], from->season[i], from->day[i], from->has_odds[i]) != 0)
                return -1;
    return 0;
}

static bool keep_odds(const Ml2Data *d, size_t i) { return d->has_odds[i] != 0; }
static bool keep_2007(const Ml2Data *d, size_t i) { return d->has_odds[i] != 0 && d->season[i] >= ABL_FROM2007_FIRST_SEASON; }

static int derive(Ml2Data out[SPLIT_COUNT], const Ml2Data parts[SPLIT_COUNT], bool (*keep_train)(const Ml2Data *, size_t))
{
    memset(out, 0, SPLIT_COUNT * sizeof *out);
    if (copy_rows(&out[SPLIT_TRAIN], &parts[SPLIT_TRAIN], keep_train) != 0 ||
        copy_rows(&out[SPLIT_VALIDATION], &parts[SPLIT_VALIDATION], NULL) != 0)
    {
        ml2_data_free_all(out);
        return -1;
    }
    return 0;
}

/* ---- measuring ---- */

static int measure(AblWindow *w, const int *y, const double *proba, size_t n)
{
    int *pred = malloc((n > 0 ? n : 1) * sizeof *pred);
    int rc = 0;

    if (pred == NULL)
        return -1;

    memset(&w->argmax, 0, sizeof w->argmax);
    memset(&w->quota, 0, sizeof w->quota);
    w->n = n;
    w->quota_draws = 0;
    w->draw_auc = NAN;

    for (int c = 0; c < 3; c++)
        w->calibration_gap[c] = NAN;

    if (n == 0)
    {
        free(pred);
        return 0;
    }

    for (size_t i = 0; i < n; i++)
    {
        const double *p = proba + i * 3;
        int best = 0;
        if (p[1] > p[best]) best = 1;
        if (p[2] > p[best]) best = 2;
        pred[i] = best;
    }

    rc |= ml_metrics_compute(&w->argmax, y, pred, proba, n);

    ml2_quota_predictions(proba, n, ABL_QUOTA, pred);
    for (size_t i = 0; i < n; i++)
        if (pred[i] == 1)
            w->quota_draws++;

    rc |= ml_metrics_compute(&w->quota, y, pred, proba, n);
    w->draw_auc = ml2_draw_auc(proba, y, n);

    for (int c = 0; c < 3; c++)
        w->calibration_gap[c] = ml2_calibration(proba, y, n, c, w->calibration[c]);

    free(pred);
    return rc;
}

/* rows [lo, hi] of the stored validation result */
static size_t pick(const AblVariantResult *r, int lo, int hi, size_t *index)
{
    size_t n = 0;
    for (size_t i = 0; i < r->validation_rows; i++)
        if (r->season_of[i] >= lo && r->season_of[i] <= hi)
            index[n++] = i;
    return n;
}

static int gather(const AblVariantResult *r, const size_t *index, size_t n, int *y, int *day, double *proba)
{
    for (size_t i = 0; i < n; i++)
    {
        y[i] = r->y[index[i]];
        day[i] = r->day[index[i]];
        memcpy(proba + i * 3, r->proba + index[i] * 3, 3 * sizeof(double));
    }
    return 0;
}

static int measure_rows(AblWindow *w, const AblVariantResult *r, const size_t *index, size_t n)
{
    int *y = malloc((n + 1) * sizeof *y), *day = malloc((n + 1) * sizeof *day);
    double *p = malloc((n + 1) * 3 * sizeof *p);
    int rc = -1;

    if (y != NULL && day != NULL && p != NULL)
    {
        gather(r, index, n, y, day, p);
        rc = measure(w, y, p, n);
    }

    free(y); free(day); free(p);
    return rc;
}

static int measure_variant(AblVariantResult *r, int selection_last)
{
    size_t *index = malloc((r->validation_rows + 1) * sizeof *index);
    int rc = 0;

    if (index == NULL)
        return -1;

    size_t n = pick(r, -1000000, selection_last, index);
    rc |= measure_rows(&r->window[ABL_W_SELECTION], r, index, n);
    n = pick(r, selection_last + 1, 1000000, index);
    rc |= measure_rows(&r->window[ABL_W_CONFIRMATION], r, index, n);
    n = pick(r, -1000000, 1000000, index);
    rc |= measure_rows(&r->window[ABL_W_ALL], r, index, n);

    /* one window per validation season, ascending */
    r->season_count = 0;
    for (size_t i = 0; i < r->validation_rows && rc == 0; i++)
    {
        int s = r->season_of[i];
        bool seen = false;
        for (size_t k = 0; k < r->season_count; k++)
            seen = seen || r->season[k].season == s;
        if (seen)
            continue;
        if (r->season_count == ABL_MAX_SEASONS)
        {
            rc = -1;
            break;
        }
        /* insert in ascending order */
        size_t pos = r->season_count++;
        while (pos > 0 && r->season[pos - 1].season > s)
        {
            r->season[pos] = r->season[pos - 1];
            pos--;
        }
        memset(&r->season[pos], 0, sizeof r->season[pos]);
        r->season[pos].season = s;
    }

    for (size_t k = 0; k < r->season_count && rc == 0; k++)
    {
        n = pick(r, r->season[k].season, r->season[k].season, index);
        int s = r->season[k].season;
        rc |= measure_rows(&r->season[k], r, index, n);
        r->season[k].season = s;
    }

    free(index);
    return rc;
}

/* ---- one variant ---- */

static int store_validation(AblVariantResult *r, size_t n)
{
    r->validation_rows = n;
    r->index = malloc((n + 1) * sizeof *r->index);
    r->y = malloc((n + 1) * sizeof *r->y);
    r->season_of = malloc((n + 1) * sizeof *r->season_of);
    r->day = malloc((n + 1) * sizeof *r->day);
    r->proba = malloc((n + 1) * 3 * sizeof *r->proba);
    return r->index && r->y && r->season_of && r->day && r->proba ? 0 : -1;
}

static int run_fitted(const AblVariantDef *def, const Ml2Data pops[SPLIT_COUNT], const Ml2PipelineOptions *pipeline,
                      size_t expected_train, size_t expected_validation, AblVariantResult *r, char *error, size_t error_size)
{
    Ml2FeatureSet set;
    Ml2Experiment e;
    char message[300];
    memset(&e, 0, sizeof e);

    if (ml2_feature_set_from_groups(def->mask, &set) != 0)
    {
        set_error(error, error_size, "Variant %d: cannot build the feature set.", def->id);
        return -1;
    }

    if (ml2_run_experiment(pops, &set, false, pipeline, &e, message, sizeof message) != 0)
    {
        set_error(error, error_size, "Variant %d (%s): %s", def->id, def->name, message);
        return -1;
    }

    int rc = -1;

    if (e.final || e.test_evaluated || e.test_rows != 0)
        set_error(error, error_size, "Variant %d: a test evaluation was performed.", def->id);
    else if (e.train_rows != expected_train)
        set_error(error, error_size, "Variant %d (%s): %zu training rows, expected %zu (population mismatch).", def->id, def->name, e.train_rows, expected_train);
    else if (e.validation_rows != expected_validation || e.validation_rows_without_odds != 0)
        set_error(error, error_size, "Variant %d (%s): %zu validation rows scored, expected all %zu (a validation row has no odds).", def->id, def->name, e.validation_rows, expected_validation);
    else if (store_validation(r, e.validation_rows) != 0)
        set_error(error, error_size, "Out of memory.");
    else
    {
        bool aligned = true;
        for (size_t i = 0; i < e.validation_rows; i++)
            aligned = aligned && e.validation_index[i] == i;

        if (!aligned)
            set_error(error, error_size, "Variant %d (%s): the validation rows are not identical to the other variants'.", def->id, def->name);
        else
        {
            memcpy(r->index, e.validation_index, e.validation_rows * sizeof(size_t));
            memcpy(r->y, e.validation_y, e.validation_rows * sizeof(int));
            memcpy(r->season_of, e.validation_season, e.validation_rows * sizeof(int));
            memcpy(r->day, e.validation_day, e.validation_rows * sizeof(int));
            memcpy(r->proba, e.validation_proba, e.validation_rows * 3 * sizeof(double));
            r->train_rows = e.train_rows;
            r->features = set.count;
            r->lambda = e.model.lambda;
            rc = 0;
        }
    }

    ml2_experiment_free(&e);
    return rc;
}

/* the raw odds benchmark: the normalised implied probabilities, no model, no fit */
static int run_benchmark(const Ml2Data *validation, AblVariantResult *r, char *error, size_t error_size)
{
    if (store_validation(r, validation->count) != 0)
    {
        set_error(error, error_size, "Out of memory.");
        return -1;
    }

    for (size_t i = 0; i < validation->count; i++)
    {
        const double *w = validation->x + i * ML2_WIDE;

        if (!validation->has_odds[i] || !isfinite(w[43]) || !isfinite(w[44]))
        {
            set_error(error, error_size, "The raw odds benchmark needs odds on every validation row (row %zu has none).", i);
            return -1;
        }

        r->index[i] = i;
        r->y[i] = validation->y[i];
        r->season_of[i] = validation->season[i];
        r->day[i] = validation->day[i];
        r->proba[i * 3 + 0] = w[43];
        r->proba[i * 3 + 1] = w[44];
        r->proba[i * 3 + 2] = 1.0 - w[43] - w[44];
    }

    r->train_rows = 0;
    r->features = 0;
    r->lambda = NAN;
    return 0;
}

/* ---- pairs ---- */

static int run_pair(const AblStudy *study, int p, AblPairResult *out, char *error, size_t error_size)
{
    const AblPairDef *d = &PAIRS[p];
    const AblVariantResult *a = &study->variant[d->a - 1], *b = &study->variant[d->b - 1];
    int last = study->options.selection_last_season;
    size_t n = a->validation_rows;
    int rc = -1;
    size_t *index = malloc((n + 1) * sizeof *index);
    int *y = malloc((n + 1) * sizeof *y), *day = malloc((n + 1) * sizeof *day), *yb = malloc((n + 1) * sizeof *yb), *dayb = malloc((n + 1) * sizeof *dayb);
    double *pa = malloc((n + 1) * 3 * sizeof *pa), *pb = malloc((n + 1) * 3 * sizeof *pb);

    if (!index || !y || !day || !yb || !dayb || !pa || !pb)
        goto done;

    /* populations must be identical row by row before anything is compared */
    if (b->validation_rows != n || memcmp(a->index, b->index, n * sizeof(size_t)) != 0 ||
        memcmp(a->y, b->y, n * sizeof(int)) != 0 || memcmp(a->season_of, b->season_of, n * sizeof(int)) != 0 ||
        memcmp(a->day, b->day, n * sizeof(int)) != 0)
    {
        set_error(error, error_size, "Pair %d: the two variants were not scored on identical validation rows.", p + 1);
        goto done;
    }

    for (int w = 0; w < ABL_W_COUNT; w++)
    {
        size_t m = w == ABL_W_SELECTION ? pick(a, -1000000, last, index)
                 : w == ABL_W_CONFIRMATION ? pick(a, last + 1, 1000000, index)
                 : pick(a, -1000000, 1000000, index);

        if (m == 0)
            continue;

        gather(a, index, m, y, day, pa);
        gather(b, index, m, yb, dayb, pb);

        if (ml2_bootstrap_paired(pa, pb, y, day, m, study->options.resamples, study->options.seed, &out->paired[w]) != 0)
        {
            set_error(error, error_size, "Pair %d: the bootstrap failed.", p + 1);
            goto done;
        }
    }

    out->ran = true;
    out->decision = ml2_keep_decision(&out->paired[ABL_W_SELECTION]);
    out->confirmation_agrees = out->paired[ABL_W_CONFIRMATION].rows > 0 &&
        ((out->paired[ABL_W_SELECTION].delta_log_loss < 0) == (out->paired[ABL_W_CONFIRMATION].delta_log_loss < 0));
    rc = 0;

done:
    free(index); free(y); free(day); free(yb); free(dayb); free(pa); free(pb);
    return rc;
}

/* ---- eras of the implied draw probability (diagnostic) ---- */

static void compute_eras(AblStudy *study, const Ml2Data parts[SPLIT_COUNT])
{
    static const int FIRST[ABL_ERAS] = { 2000, 2007, 2016 };
    static const int LAST[ABL_ERAS] = { 2006, 2015, 2020 };

    for (int e = 0; e < ABL_ERAS; e++)
    {
        double sum = 0.0, sq = 0.0;
        size_t n = 0;

        for (int s = 0; s < 2; s++)
            for (size_t i = 0; i < parts[s].count; i++)
            {
                int season = parts[s].season[i];
                double d = parts[s].x[i * ML2_WIDE + 44];

                if (parts[s].has_odds[i] && season >= FIRST[e] && season <= LAST[e] && isfinite(d))
                {
                    sum += d;
                    sq += d * d;
                    n++;
                }
            }

        study->era[e].first_season = FIRST[e];
        study->era[e].last_season = LAST[e];
        study->era[e].rows = n;
        study->era[e].implied_draw_mean = n ? sum / (double)n : NAN;
        study->era[e].implied_draw_sd = n ? sqrt(fmax(0.0, sq / (double)n - (sum / (double)n) * (sum / (double)n))) : NAN;
    }
}

/* ---- the study ---- */

int abl_run(const Ml2Data parts[SPLIT_COUNT], const AblOptions *options, AblStudy *study, char *error, size_t error_size)
{
    Ml2PipelineOptions pipeline;
    Ml2Data pops[ABL_POP_COUNT][SPLIT_COUNT];
    size_t expected_train[ABL_POP_COUNT] = {0};
    int rc = -1;

    memset(study, 0, sizeof *study);
    memset(pops, 0, sizeof pops);
    study->options = options != NULL ? *options : abl_default_options();
    pipeline = study->options.pipeline != NULL ? *study->options.pipeline : ml2_default_pipeline_options();
    pipeline.selection_last_season = study->options.selection_last_season;

    if (parts[SPLIT_TEST].count != 0)
    {
        set_error(error, error_size, "Test rows are in memory. The ablation never uses the test split and refuses to run.");
        return -1;
    }

    if (parts[SPLIT_TRAIN].count == 0 || parts[SPLIT_VALIDATION].count == 0)
    {
        set_error(error, error_size, "The training and validation sets must not be empty.");
        return -1;
    }

    size_t draws = 0;
    for (size_t i = 0; i < parts[SPLIT_TRAIN].count; i++)
        draws += parts[SPLIT_TRAIN].y[i] == 1;

    study->full_train_rows = parts[SPLIT_TRAIN].count;
    study->full_train_draw_rate = (double)draws / (double)parts[SPLIT_TRAIN].count;

    if (study->options.check_quota_rate && (long)floor(study->full_train_draw_rate * 1000.0 + 0.5) != (long)floor(ABL_QUOTA * 1000.0 + 0.5))
    {
        set_error(error, error_size, "The training draw rate is %.4f, which does not round to the fixed quota %.3f.", study->full_train_draw_rate, ABL_QUOTA);
        return -1;
    }

    if (derive(pops[ABL_POP_ODDS], parts, keep_odds) != 0 || derive(pops[ABL_POP_FROM2007], parts, keep_2007) != 0)
    {
        set_error(error, error_size, "Out of memory.");
        goto done;
    }

    /* the full population is read through a shallow view: parts is not modified */
    Ml2Data full[SPLIT_COUNT];
    memcpy(full, parts, sizeof full);
    expected_train[ABL_POP_FULL] = parts[SPLIT_TRAIN].count;
    expected_train[ABL_POP_ODDS] = pops[ABL_POP_ODDS][SPLIT_TRAIN].count;
    expected_train[ABL_POP_FROM2007] = pops[ABL_POP_FROM2007][SPLIT_TRAIN].count;
    study->odds_train_rows = expected_train[ABL_POP_ODDS];
    study->from2007_train_rows = expected_train[ABL_POP_FROM2007];

    size_t n_val = parts[SPLIT_VALIDATION].count;

    for (int id = 1; id <= ABL_VARIANTS; id++)
    {
        const AblVariantDef *def = &VARIANTS[id - 1];
        AblVariantResult *r = &study->variant[id - 1];

        if (study->options.skip_sensitivity && def->population == ABL_POP_FROM2007)
            continue;

        if (study->options.progress != NULL)
        {
            fprintf(study->options.progress, "variant %2d/%d %s ...\n", id, ABL_VARIANTS, def->name);
            fflush(study->options.progress);
        }

        if (def->population == ABL_POP_NONE)
        {
            if (run_benchmark(&parts[SPLIT_VALIDATION], r, error, error_size) != 0)
                goto done;
        }
        else
        {
            const Ml2Data *data = def->population == ABL_POP_FULL ? full : pops[def->population];

            if (run_fitted(def, data, &pipeline, expected_train[def->population], n_val, r, error, error_size) != 0)
                goto done;
        }

        if (measure_variant(r, study->options.selection_last_season) != 0)
        {
            set_error(error, error_size, "Cannot measure variant %d.", id);
            goto done;
        }

        r->ran = true;
    }

    study->selection_rows = study->variant[0].window[ABL_W_SELECTION].n;
    study->confirmation_rows = study->variant[0].window[ABL_W_CONFIRMATION].n;

    if (study->selection_rows == 0)
    {
        set_error(error, error_size, "No selection rows.");
        goto done;
    }

    for (int p = 0; p < ABL_PAIRS; p++)
    {
        if (!study->variant[PAIRS[p].a - 1].ran || !study->variant[PAIRS[p].b - 1].ran)
            continue;
        if (run_pair(study, p, &study->pair[p], error, error_size) != 0)
            goto done;
    }

    compute_eras(study, parts);
    rc = 0;

done:
    for (int i = 0; i < ABL_POP_COUNT; i++)
        ml2_data_free_all(pops[i]);

    if (rc != 0)
        abl_study_free(study);

    return rc;
}

/* ---- output ---- */

static void num(FILE *out, double v)
{
    if (isfinite(v))
        fprintf(out, "%.6f", v);
}

static void csv_window_metrics(FILE *out, const AblWindow *w)
{
    fprintf(out, "%zu,", w->n);
    num(out, w->argmax.accuracy); fputc(',', out);
    num(out, w->argmax.macro_f1); fputc(',', out);
    num(out, w->argmax.log_loss); fputc(',', out);
    num(out, w->argmax.brier); fputc(',', out);
    num(out, w->draw_auc); fputc(',', out);
    num(out, w->argmax.precision[1]); fputc(',', out);
    num(out, w->argmax.recall[1]); fputc(',', out);
    fprintf(out, "%zu,", w->argmax.confusion[0][1] + w->argmax.confusion[1][1] + w->argmax.confusion[2][1]);
    fprintf(out, "%zu,", w->quota_draws);
    num(out, w->quota.precision[1]); fputc(',', out);
    num(out, w->quota.recall[1]); fputc(',', out);
    num(out, w->quota.macro_f1); fputc(',', out);
    num(out, w->quota.accuracy); fputc(',', out);
    num(out, w->calibration_gap[0]); fputc(',', out);
    num(out, w->calibration_gap[1]); fputc(',', out);
    num(out, w->calibration_gap[2]);
}

#define WINDOW_COLUMNS "n,accuracy,macro_f1,log_loss,brier,draw_auc,draw_precision,draw_recall,argmax_draws," \
                       "quota_draws,quota_draw_precision,quota_draw_recall,quota_macro_f1,quota_accuracy," \
                       "cal_gap_home,cal_gap_draw,cal_gap_away"

void abl_write_variants_csv(const AblStudy *study, FILE *out)
{
    fprintf(out, "id,name,population,features,train_rows,lambda,window," WINDOW_COLUMNS "\n");

    for (int i = 0; i < ABL_VARIANTS; i++)
    {
        const AblVariantResult *r = &study->variant[i];
        const AblVariantDef *d = &VARIANTS[i];

        if (!r->ran)
            continue;

        for (int w = 0; w < ABL_W_COUNT; w++)
        {
            static const char *const POP[] = { "full", "odds", "from2007", "none" };
            fprintf(out, "%d,%s,%s,%d,%zu,", d->id, d->name, POP[d->population], r->features, r->train_rows);
            if (isfinite(r->lambda))
                fprintf(out, "%.8g", r->lambda);
            fprintf(out, ",%s,", WINDOW_NAMES[w]);
            csv_window_metrics(out, &r->window[w]);
            fputc('\n', out);
        }
    }
}

void abl_write_seasons_csv(const AblStudy *study, FILE *out)
{
    fprintf(out, "id,name,season," WINDOW_COLUMNS "\n");

    for (int i = 0; i < ABL_VARIANTS; i++)
    {
        const AblVariantResult *r = &study->variant[i];

        if (!r->ran)
            continue;

        for (size_t k = 0; k < r->season_count; k++)
        {
            fprintf(out, "%d,%s,%d,", VARIANTS[i].id, VARIANTS[i].name, r->season[k].season);
            csv_window_metrics(out, &r->season[k]);
            fputc('\n', out);
        }
    }
}

void abl_write_calibration_csv(const AblStudy *study, FILE *out)
{
    static const char *const CLASS[] = { "home", "draw", "away" };
    fprintf(out, "id,name,window,class,group,n,mean_predicted,observed\n");

    for (int i = 0; i < ABL_VARIANTS; i++)
    {
        const AblVariantResult *r = &study->variant[i];

        if (!r->ran)
            continue;

        for (int w = 0; w < ABL_W_COUNT; w++)
            for (int c = 0; c < 3; c++)
                for (int g = 0; g < ML2_CAL_GROUPS; g++)
                {
                    const Ml2CalGroup *cg = &r->window[w].calibration[c][g];
                    if (cg->n == 0)
                        continue;
                    fprintf(out, "%d,%s,%s,%s,%d,%zu,", VARIANTS[i].id, VARIANTS[i].name, WINDOW_NAMES[w], CLASS[c], g + 1, cg->n);
                    num(out, cg->mean_predicted); fputc(',', out);
                    num(out, cg->observed); fputc('\n', out);
                }
    }
}

void abl_write_pairs_csv(const AblStudy *study, FILE *out)
{
    fprintf(out, "pair,role,a_id,a_name,b_id,b_name,label,window,rows,blocks,delta_log_loss,ll_lo,ll_hi,delta_draw_auc,auc_lo,auc_hi,decision,confirmation_same_direction\n");

    for (int p = 0; p < ABL_PAIRS; p++)
    {
        const AblPairDef *d = &PAIRS[p];
        const AblPairResult *r = &study->pair[p];

        if (!r->ran)
            continue;

        for (int w = 0; w < ABL_W_COUNT; w++)
        {
            const Ml2PairedResult *x = &r->paired[w];
            fprintf(out, "%d,%s,%d,%s,%d,%s,%s,%s,%zu,%zu,", p + 1, ROLE_NAMES[d->role], d->a, VARIANTS[d->a - 1].name,
                    d->b, VARIANTS[d->b - 1].name, d->label, WINDOW_NAMES[w], x->rows, x->blocks);
            num(out, x->delta_log_loss); fputc(',', out);
            num(out, x->ll_lo); fputc(',', out);
            num(out, x->ll_hi); fputc(',', out);
            num(out, x->delta_auc); fputc(',', out);
            num(out, x->auc_lo); fputc(',', out);
            num(out, x->auc_hi); fputc(',', out);

            if (w == ABL_W_SELECTION)
                fprintf(out, "%s,%s\n", r->decision == ML2_KEEP ? "KEEP" : "REJECT", r->confirmation_agrees ? "yes" : "no");
            else
                fprintf(out, ",\n");
        }
    }
}

void abl_write_report(const AblStudy *study, FILE *out)
{
    fprintf(out, "# Stage 3 - feature-group ablation (EXPLORATORY)\n\n");
    fprintf(out, "## Protections\n\n");
    fprintf(out, "- Test rows in memory: 0. The loader skips test-season rows before parsing their result letter or any feature value, and the study refuses to run if a test row is in memory (no `--final`, no test metric). "
                 "To decide which rows to skip, the loader still reads each test line's text and parses its season and history counts, and the market file's odds for test-season matches are read; none of this is stored or used.\n");
    fprintf(out, "- Decisions use the selection rows (validation seasons up to %d: %zu rows) only.\n", study->options.selection_last_season, study->selection_rows);
    fprintf(out, "- The confirmation rows (%zu rows, later validation seasons) are reported as a same-direction check and never change a decision.\n", study->confirmation_rows);
    fprintf(out, "- Fixed draw quota: %.1f%% of matches predicted as draws (training draw rate of the full population: %.2f%%). Ordinary argmax results are reported next to it.\n",
            ABL_QUOTA * 100.0, study->full_train_draw_rate * 100.0);
    fprintf(out, "- Bootstrap: %zu resamples over match dates, seed %u, the same seed for every pair.\n", study->options.resamples, study->options.seed);
    fprintf(out, "- The odds are NOT confirmed pre-match information (provenance unverified); every market result is exploratory and separate from the odds-free results.\n");
    fprintf(out, "- No model weights are saved by this tool.\n\n");

    fprintf(out, "## Training populations\n\n| Population | Training rows |\n|---|---:|\n");
    fprintf(out, "| full (variants 1-12) | %zu |\n| odds present (variants 13-17) | %zu |\n", study->full_train_rows, study->odds_train_rows);
    if (study->variant[18].ran)
        fprintf(out, "| 2007-2015 with odds (variants 19-21, sensitivity) | %zu |\n", study->from2007_train_rows);
    fprintf(out, "\nEvery variant is scored on the same %zu validation rows.\n\n", study->variant[0].validation_rows);

    fprintf(out, "## Variants\n\nValidation metrics (argmax unless stated). Lambda is chosen on the selection rows only. "
                 "Do not rank variants from this table: the differences are small compared with the sampling noise of about 1,800 matches; the paired intervals below say what is supported.\n\n");
    fprintf(out, "| # | Variant | Inputs | Train rows | Lambda | Window | n | Acc | Macro-F1 | Log loss | Brier | Draw AUC | Quota draw P | Quota draw R |\n");
    fprintf(out, "|--:|---|--:|--:|--:|---|--:|--:|--:|--:|--:|--:|--:|--:|\n");

    for (int i = 0; i < ABL_VARIANTS; i++)
    {
        const AblVariantResult *r = &study->variant[i];
        if (!r->ran)
            continue;
        for (int w = 0; w < ABL_W_COUNT; w++)
        {
            const AblWindow *x = &r->window[w];
            fprintf(out, "| %d | %s | %d | %zu | ", VARIANTS[i].id, VARIANTS[i].name, r->features, r->train_rows);
            if (isfinite(r->lambda)) fprintf(out, "%g", r->lambda); else fprintf(out, "-");
            fprintf(out, " | %s | %zu | %.4f | %.4f | %.4f | %.4f | %.4f | %.4f | %.4f |\n", WINDOW_NAMES[w], x->n,
                    x->argmax.accuracy, x->argmax.macro_f1, x->argmax.log_loss, x->argmax.brier, x->draw_auc,
                    x->quota.precision[1], x->quota.recall[1]);
        }
    }

    fprintf(out, "\n## Paired comparisons (A minus B)\n\n");
    fprintf(out, "Negative delta log loss and positive delta draw AUC favour A. Role `decision`: the keep rule on the selection rows is a decision for that group. "
                 "Other roles are informational; `market` and `sensitivity` pairs never feed a decision. For leave-one-out pairs A is the full 43-input model, so KEEP means removing the group makes the model worse.\n\n");
    fprintf(out, "The keep rule says KEEP if the whole 95%% interval of the log-loss difference is below 0 (basis: log loss), or if the log-loss estimate is not worse and the whole draw-AUC interval is above 0 (basis: draw AUC only). "
                 "REJECT means no reliable improvement was found; it is not evidence that the group is useless. "
                 "A KEEP is a lead supported on the selection rows, never a confirmed improvement: lambda was also chosen on these rows, so they are mildly optimistic, "
                 "and the confirmation column only compares the sign of the log-loss estimate in the later seasons (it does not test it). "
                 "Rows of `info`, `market` and `sensitivity` pairs show the rule for completeness and are exploratory.\n\n");
    fprintf(out, "| # | Role | A | B | Window | Rows | d log loss [95%%] | d draw AUC [95%%] | Rule | Confirmation same sign |\n|--:|---|---|---|---|--:|---|---|---|---|\n");

    for (int p = 0; p < ABL_PAIRS; p++)
    {
        const AblPairResult *r = &study->pair[p];
        if (!r->ran)
            continue;
        for (int w = 0; w < ABL_W_COUNT; w++)
        {
            const Ml2PairedResult *x = &r->paired[w];
            char rule[64] = "-";

            if (w == ABL_W_SELECTION)
            {
                const char *basis = r->decision != ML2_KEEP ? "" : (isfinite(x->ll_hi) && x->ll_hi < 0.0 ? ", log loss" : ", draw AUC only");
                snprintf(rule, sizeof rule, "%s%s%s", r->decision == ML2_KEEP ? "KEEP" : "REJECT", basis,
                         PAIRS[p].role == ABL_ROLE_DECISION ? "" : " (exploratory)");
            }

            fprintf(out, "| %d | %s | %s | %s | %s | %zu | %.4f [%.4f, %.4f] | %.4f [%.4f, %.4f] | %s | %s |\n", p + 1, ROLE_NAMES[PAIRS[p].role],
                    VARIANTS[PAIRS[p].a - 1].name, VARIANTS[PAIRS[p].b - 1].name, WINDOW_NAMES[w], x->rows,
                    x->delta_log_loss, x->ll_lo, x->ll_hi, x->delta_auc, x->auc_lo, x->auc_hi,
                    rule,
                    w == ABL_W_SELECTION ? (r->confirmation_agrees ? "yes" : "no") : "-");
        }
    }

    fprintf(out, "\n**Multiple comparisons.** Ten keep/drop decisions are made. If no group helped at all, the chance of at least one false KEEP would be roughly 25-35%% "
                 "(a rough guide that assumes independence, which does not hold). Treat a single KEEP as a lead, not as proof.\n");

    fprintf(out, "\n## Implied draw probability by era (diagnostic, train + validation rows with odds)\n\n| Seasons | Rows | Mean | SD |\n|---|--:|--:|--:|\n");
    for (int e = 0; e < ABL_ERAS; e++)
        fprintf(out, "| %d-%d | %zu | %.4f | %.4f |\n", study->era[e].first_season, study->era[e].last_season, study->era[e].rows,
                study->era[e].implied_draw_mean, study->era[e].implied_draw_sd);

    fprintf(out, "\nPer-season market results are in the seasons file (variants 14, 15, 17, 18). Overround by season and the margin diagnostics are in the Stage 1 report.\n");
}

int abl_write_reports(const AblStudy *study, const char *prefix, char *error, size_t error_size)
{
    static const char *const SUFFIX[5] = { "_report.md", "_variants.csv", "_pairs.csv", "_seasons.csv", "_calibration.csv" };
    char path[1024];

    for (int k = 0; k < 5; k++)
    {
        if (snprintf(path, sizeof path, "%s%s", prefix, SUFFIX[k]) >= (int)sizeof path)
        {
            set_error(error, error_size, "The output prefix is too long.");
            return -1;
        }

        FILE *f = fopen(path, "w");
        if (f == NULL)
        {
            set_error(error, error_size, "Cannot create %s.", path);
            return -1;
        }

        switch (k)
        {
            case 0: abl_write_report(study, f); break;
            case 1: abl_write_variants_csv(study, f); break;
            case 2: abl_write_pairs_csv(study, f); break;
            case 3: abl_write_seasons_csv(study, f); break;
            default: abl_write_calibration_csv(study, f); break;
        }

        if (fclose(f) != 0)
        {
            set_error(error, error_size, "Cannot write %s.", path);
            return -1;
        }
    }

    return 0;
}