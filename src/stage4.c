#include "stage4.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* helpers                                                            */
/* ------------------------------------------------------------------ */

static void set_error(char *error, size_t size, const char *fmt, ...)
{
    if (error == NULL || size == 0)
        return;

    va_list args;
    va_start(args, fmt);
    vsnprintf(error, size, fmt, args);
    va_end(args);
}

/* ------------------------------------------------------------------ */
/* candidates, pairs, folds                                           */
/* ------------------------------------------------------------------ */

static S4Candidate g_candidate[S4_CANDIDATES];
static bool g_candidates_ready = false;

static void add_range(S4Candidate *c, int first, int last)
{
    for (int i = first; i <= last; i++)
        c->input[c->count++] = i;
}

static void init_candidates(void)
{
    if (g_candidates_ready)
        return;

    memset(g_candidate, 0, sizeof g_candidate);

    g_candidate[0].id = "C0";
    g_candidate[0].description = "all 43 odds-free inputs (the Stage 3 all-43 baseline)";
    g_candidate[0].first_season = 1992;
    add_range(&g_candidate[0], 0, 42);

    g_candidate[1].id = "C1";
    g_candidate[1].description = "V1 + GAP";
    g_candidate[1].first_season = 1992;
    add_range(&g_candidate[1], 0, 21);
    add_range(&g_candidate[1], 28, 33);

    g_candidate[2].id = "C2";
    g_candidate[2].description = "V1 + SQ (squared GAP inputs)";
    g_candidate[2].first_season = 1992;
    add_range(&g_candidate[2], 0, 21);
    add_range(&g_candidate[2], S4_SQ_FIRST, S4_SQ_FIRST + S4_SQ_COUNT - 1);

    g_candidate[3].id = "C3";
    g_candidate[3].description = "V1 + GAP + SQ";
    g_candidate[3].first_season = 1992;
    add_range(&g_candidate[3], 0, 21);
    add_range(&g_candidate[3], 28, 33);
    add_range(&g_candidate[3], S4_SQ_FIRST, S4_SQ_FIRST + S4_SQ_COUNT - 1);

    g_candidate[4].id = "C4a";
    g_candidate[4].description = "all 43 inputs, historical-window sensitivity (training from 2000)";
    g_candidate[4].first_season = 2000;
    add_range(&g_candidate[4], 0, 42);

    g_candidate[5].id = "C4b";
    g_candidate[5].description = "all 43 inputs, historical-window sensitivity (training from 2004)";
    g_candidate[5].first_season = 2004;
    add_range(&g_candidate[5], 0, 42);

    g_candidates_ready = true;
}

const S4Candidate *s4_candidate(int index)
{
    init_candidates();
    return index >= 0 && index < S4_CANDIDATES ? &g_candidate[index] : NULL;
}

const char *s4_input_name(int master_index)
{
    static char sq_name[S4_SQ_COUNT][64];

    if (master_index >= 0 && master_index < ML2_WIDE)
        return ml2_input_name(master_index);

    if (master_index >= S4_SQ_FIRST && master_index < S4_SQ_FIRST + S4_SQ_COUNT)
    {
        int k = master_index - S4_SQ_FIRST;
        snprintf(sq_name[k], sizeof sq_name[k], "sq_%s", ml2_input_name(S4_GAP_FIRST + k));
        return sq_name[k];
    }

    return "";
}

static const S4PairDef PAIRS[S4_PAIRS] = {
    { 1, 0, S4_ROLE_PRIMARY },      /* C1  against C0 */
    { 2, 0, S4_ROLE_PRIMARY },      /* C2  against C0 */
    { 3, 0, S4_ROLE_PRIMARY },      /* C3  against C0 */
    { 4, 0, S4_ROLE_PRIMARY },      /* C4a against C0 */
    { 5, 0, S4_ROLE_PRIMARY },      /* C4b against C0 */
    { 3, 1, S4_ROLE_INFO },         /* C3 against C1 */
    { 3, 2, S4_ROLE_INFO },         /* C3 against C2 */
};

const S4PairDef *s4_pair(int index)
{
    return index >= 0 && index < S4_PAIRS ? &PAIRS[index] : NULL;
}

int s4_fold(int eval_season, int first_season, S4Fold *fold)
{
    fold->eval_season = eval_season;
    fold->outer_first = first_season;
    fold->outer_last = eval_season - 1;
    fold->inner_first = first_season;
    fold->inner_last = eval_season - 3;
    fold->val_first = eval_season - 2;
    fold->val_last = eval_season - 1;

    return first_season <= eval_season - 3 ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* rows                                                               */
/* ------------------------------------------------------------------ */

void s4_rows_free(S4Rows *rows)
{
    free(rows->x);
    free(rows->y);
    free(rows->season);
    free(rows->day);
    memset(rows, 0, sizeof *rows);
}

int s4_rows_append(S4Rows *rows, const double wide[S4_WIDE], int y, int season, int day)
{
    if (rows->count == rows->capacity)
    {
        size_t capacity = rows->capacity == 0 ? 1024 : rows->capacity * 2;
        double *x = realloc(rows->x, capacity * S4_WIDE * sizeof *x);
        int *yy, *ss, *dd;

        if (x == NULL)
            return -1;
        rows->x = x;

        yy = realloc(rows->y, capacity * sizeof *yy);
        if (yy == NULL)
            return -1;
        rows->y = yy;

        ss = realloc(rows->season, capacity * sizeof *ss);
        if (ss == NULL)
            return -1;
        rows->season = ss;

        dd = realloc(rows->day, capacity * sizeof *dd);
        if (dd == NULL)
            return -1;
        rows->day = dd;

        rows->capacity = capacity;
    }

    memcpy(rows->x + rows->count * S4_WIDE, wide, S4_WIDE * sizeof(double));
    rows->y[rows->count] = y;
    rows->season[rows->count] = season;
    rows->day[rows->count] = day;
    rows->count++;
    return 0;
}

void s4_squares(const double *wide, double sq[S4_SQ_COUNT])
{
    for (int k = 0; k < S4_SQ_COUNT; k++)
        sq[k] = wide[S4_GAP_FIRST + k] * wide[S4_GAP_FIRST + k];
}

int s4_rows_from_ml2(S4Rows *rows, const Ml2Data parts[SPLIT_COUNT], char *error, size_t error_size)
{
    memset(rows, 0, sizeof *rows);

    if (parts[SPLIT_TEST].count != 0)
    {
        set_error(error, error_size, "Test rows are in memory. Stage 4 never uses the test split and refuses to run.");
        return -1;
    }

    for (int s = SPLIT_TRAIN; s <= SPLIT_VALIDATION; s++)
    {
        const Ml2Data *d = &parts[s];

        for (size_t i = 0; i < d->count; i++)
        {
            double wide[S4_WIDE];

            if (d->season[i] > S4_LAST_ALLOWED_SEASON)
            {
                set_error(error, error_size, "Row %zu has season %d, after the last allowed season %d.", i, d->season[i], S4_LAST_ALLOWED_SEASON);
                s4_rows_free(rows);
                return -1;
            }

            memcpy(wide, d->x + i * ML2_WIDE, ML2_WIDE * sizeof(double));
            s4_squares(wide, wide + S4_SQ_FIRST);

            if (s4_rows_append(rows, wide, d->y[i], d->season[i], d->day[i]) != 0)
            {
                set_error(error, error_size, "Out of memory.");
                s4_rows_free(rows);
                return -1;
            }
        }
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/* one fold                                                           */
/* ------------------------------------------------------------------ */

/* The candidate's inputs of the master rows of seasons lo..hi, packed into the first slots of ML2 rows. */
static int pack_rows(Ml2Data *to, const S4Rows *rows, const S4Candidate *c, int lo, int hi)
{
    for (size_t i = 0; i < rows->count; i++)
    {
        double wide[ML2_WIDE];

        if (rows->season[i] < lo || rows->season[i] > hi)
            continue;

        for (int j = 0; j < ML2_WIDE; j++)
            wide[j] = NAN;

        for (int j = 0; j < c->count; j++)
            wide[j] = rows->x[i * S4_WIDE + (size_t)c->input[j]];

        if (ml2_data_append(to, wide, rows->y[i], rows->season[i], rows->day[i], false) != 0)
            return -1;
    }

    return 0;
}

static void identity_set(Ml2FeatureSet *set, const S4Candidate *c)
{
    memset(set, 0, sizeof *set);
    set->count = c->count;

    for (int j = 0; j < c->count; j++)
        set->input[j] = j;
}

void s4_fold_result_free(S4FoldResult *result)
{
    free(result->y);
    free(result->day);
    free(result->proba);
    memset(result, 0, sizeof *result);
}

int s4_run_fold(const S4Rows *rows, const S4Candidate *candidate, int eval_season, const Ml2PipelineOptions *pipeline,
                S4FoldResult *out, char *error, size_t error_size)
{
    S4Fold fold;
    Ml2Data parts[SPLIT_COUNT];
    Ml2FeatureSet set;
    Ml2PipelineOptions options = pipeline != NULL ? *pipeline : ml2_default_pipeline_options();
    Ml2Experiment e;
    char message[300];
    int rc = -1;

    memset(out, 0, sizeof *out);
    memset(parts, 0, sizeof parts);
    memset(&e, 0, sizeof e);

    if (eval_season > S4_LAST_ALLOWED_SEASON)
    {
        set_error(error, error_size, "Season %d is after the last allowed season %d.", eval_season, S4_LAST_ALLOWED_SEASON);
        return -1;
    }

    if (s4_fold(eval_season, candidate->first_season, &fold) != 0)
    {
        set_error(error, error_size, "%s: the inner train is empty for season %d.", candidate->id, eval_season);
        return -1;
    }

    /* inner train, inner validation, and the evaluation season in the "test" slot of the pipeline */
    if (pack_rows(&parts[SPLIT_TRAIN], rows, candidate, fold.inner_first, fold.inner_last) != 0 ||
        pack_rows(&parts[SPLIT_VALIDATION], rows, candidate, fold.val_first, fold.val_last) != 0 ||
        pack_rows(&parts[SPLIT_TEST], rows, candidate, eval_season, eval_season) != 0)
    {
        set_error(error, error_size, "Out of memory.");
        goto done;
    }

    if (parts[SPLIT_TRAIN].count == 0 || parts[SPLIT_VALIDATION].count == 0 || parts[SPLIT_TEST].count == 0)
    {
        set_error(error, error_size, "%s, season %d: an empty fold part (train %zu, validation %zu, evaluation %zu).", candidate->id, eval_season,
                  parts[SPLIT_TRAIN].count, parts[SPLIT_VALIDATION].count, parts[SPLIT_TEST].count);
        goto done;
    }

    identity_set(&set, candidate);
    options.selection_last_season = eval_season - 1;        /* every inner validation season selects lambda */

    /*
     * ml2_run_experiment(final = true) is exactly the nested procedure: preprocessing from the inner
     * train, lambda by the inner validation log loss, refit of preprocessing and model on inner train
     * + inner validation (= all outer training seasons), then the "test" slot is scored once. Here
     * that slot holds the evaluation season of the training period; the real test split is never passed.
     */
    if (ml2_run_experiment(parts, &set, true, &options, &e, message, sizeof message) != 0)
    {
        set_error(error, error_size, "%s, season %d: %s", candidate->id, eval_season, message);
        goto done;
    }

    if (!e.test_evaluated || e.test_rows != parts[SPLIT_TEST].count || e.train_rows != parts[SPLIT_TRAIN].count ||
        e.validation_rows != parts[SPLIT_VALIDATION].count)
    {
        set_error(error, error_size, "%s, season %d: the pipeline used a different set of rows than the fold.", candidate->id, eval_season);
        goto done;
    }

    for (size_t i = 0; i < e.test_rows; i++)
    {
        if (e.test_y[i] != parts[SPLIT_TEST].y[i])
        {
            set_error(error, error_size, "%s, season %d: the evaluation rows are not in the expected order.", candidate->id, eval_season);
            goto done;
        }
    }

    out->eval_rows = e.test_rows;
    out->y = malloc(e.test_rows * sizeof *out->y);
    out->day = malloc(e.test_rows * sizeof *out->day);
    out->proba = malloc(e.test_rows * 3 * sizeof *out->proba);

    if (out->y == NULL || out->day == NULL || out->proba == NULL)
    {
        set_error(error, error_size, "Out of memory.");
        s4_fold_result_free(out);
        goto done;
    }

    for (size_t i = 0; i < e.test_rows; i++)
    {
        out->y[i] = parts[SPLIT_TEST].y[i];
        out->day[i] = parts[SPLIT_TEST].day[i];
    }

    memcpy(out->proba, e.test_proba, e.test_rows * 3 * sizeof(double));
    out->eval_season = eval_season;
    out->inner_train_rows = parts[SPLIT_TRAIN].count;
    out->inner_val_rows = parts[SPLIT_VALIDATION].count;
    out->outer_train_rows = parts[SPLIT_TRAIN].count + parts[SPLIT_VALIDATION].count;
    out->lambda = e.model.lambda;
    out->inner_val_log_loss = e.grid[e.chosen].selection_log_loss;
    out->ran = true;
    rc = 0;

done:
    ml2_experiment_free(&e);
    ml2_data_free_all(parts);
    return rc;
}

double s4_stage3_anchor(const S4Rows *rows, double *lambda, char *error, size_t error_size)
{
    const S4Candidate *c0 = s4_candidate(0);
    Ml2Data parts[SPLIT_COUNT];
    Ml2FeatureSet set;
    Ml2PipelineOptions options = ml2_default_pipeline_options();     /* grid 0..1, selection up to 2018 */
    Ml2Experiment e;
    char message[300];
    double result = -1.0;

    memset(parts, 0, sizeof parts);
    memset(&e, 0, sizeof e);

    if (pack_rows(&parts[SPLIT_TRAIN], rows, c0, c0->first_season, 2015) != 0 ||
        pack_rows(&parts[SPLIT_VALIDATION], rows, c0, 2016, 2020) != 0)
    {
        set_error(error, error_size, "Out of memory.");
        ml2_data_free_all(parts);
        return -1.0;
    }

    identity_set(&set, c0);

    if (ml2_run_experiment(parts, &set, false, &options, &e, message, sizeof message) != 0)
        set_error(error, error_size, "Stage 3 anchor: %s", message);
    else
    {
        result = e.validation.log_loss;

        if (lambda != NULL)
            *lambda = e.model.lambda;
    }

    ml2_experiment_free(&e);
    ml2_data_free_all(parts);
    return result;
}

/* ------------------------------------------------------------------ */
/* statistics                                                         */
/* ------------------------------------------------------------------ */

double s4_match_log_loss(const double p[3], int y)
{
    double v = p[y];

    if (v < 1e-15)
        v = 1e-15;
    if (v > 1.0)
        v = 1.0;

    return -log(v);
}

typedef struct { int day; size_t index; double value; } DayValue;

static int cmp_day_value(const void *a, const void *b)
{
    const DayValue *x = a, *y = b;

    if (x->day != y->day)
        return x->day < y->day ? -1 : 1;
    if (x->index != y->index)
        return x->index < y->index ? -1 : 1;
    return 0;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static unsigned long long splitmix64(unsigned long long *state)
{
    unsigned long long z;

    *state += 0x9E3779B97F4A7C15ULL;
    z = *state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static unsigned long long xorshift64star(unsigned long long *state)
{
    unsigned long long x = *state;

    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * 2685821657736338717ULL;
}

static size_t rank_index(size_t resamples, unsigned permille)
{
    size_t rank = (resamples * permille + 999u) / 1000u;

    if (rank == 0)
        rank = 1;

    return rank - 1;
}

int s4_bootstrap(const double *diff, const int *day, size_t n, size_t resamples, unsigned seed, S4Bootstrap *out)
{
    DayValue *sorted = NULL;
    double *block_sum = NULL, *means = NULL;
    size_t *block_n = NULL;
    size_t blocks = 0;
    double total = 0.0;
    unsigned long long seed_state = seed, rng;
    int rc = -1;

    memset(out, 0, sizeof *out);

    if (n == 0 || resamples == 0)
        return -1;

    sorted = malloc(n * sizeof *sorted);
    block_sum = malloc(n * sizeof *block_sum);
    block_n = malloc(n * sizeof *block_n);
    means = malloc(resamples * sizeof *means);

    if (sorted == NULL || block_sum == NULL || block_n == NULL || means == NULL)
        goto done;

    for (size_t i = 0; i < n; i++)
    {
        sorted[i].day = day[i];
        sorted[i].index = i;
        sorted[i].value = diff[i];
        total += diff[i];
    }

    qsort(sorted, n, sizeof *sorted, cmp_day_value);

    for (size_t i = 0; i < n; i++)
    {
        if (i == 0 || sorted[i].day != sorted[i - 1].day)
        {
            block_sum[blocks] = 0.0;
            block_n[blocks] = 0;
            blocks++;
        }

        block_sum[blocks - 1] += sorted[i].value;
        block_n[blocks - 1]++;
    }

    rng = splitmix64(&seed_state);
    if (rng == 0)
        rng = 1;

    for (size_t r = 0; r < resamples; r++)
    {
        double sum = 0.0;
        size_t count = 0;

        for (size_t b = 0; b < blocks; b++)
        {
            size_t pick = (size_t)(xorshift64star(&rng) % (unsigned long long)blocks);
            sum += block_sum[pick];
            count += block_n[pick];
        }

        means[r] = sum / (double)count;
    }

    qsort(means, resamples, sizeof *means, cmp_double);

    out->rows = n;
    out->blocks = blocks;
    out->mean = total / (double)n;
    out->lo95 = means[rank_index(resamples, 25)];
    out->hi95 = means[rank_index(resamples, 975)];
    out->upper99 = means[rank_index(resamples, 990)];
    rc = 0;

done:
    free(sorted);
    free(block_sum);
    free(block_n);
    free(means);
    return rc;
}

S4Verdict s4_decide(double delta, double upper99, int folds_better, bool walk_known, double walk_delta, unsigned *failed)
{
    unsigned f = 0;

    if (!(upper99 < 0.0))
        f |= S4_FAIL_R1;
    if (!(delta <= -S4_MIN_EFFECT))
        f |= S4_FAIL_R2;
    if (folds_better < S4_MIN_FOLDS_BETTER)
        f |= S4_FAIL_R3;
    if (!walk_known || !(walk_delta <= 0.0))
        f |= S4_FAIL_R4;

    if (failed != NULL)
        *failed = f;

    return f == 0 ? S4_ADOPTED : S4_NOT_ADOPTED;
}

/* ------------------------------------------------------------------ */
/* the study                                                          */
/* ------------------------------------------------------------------ */

S4Options s4_default_options(void)
{
    S4Options o;

    memset(&o, 0, sizeof o);
    o.resamples = S4_DEFAULT_RESAMPLES;
    o.seed = S4_DEFAULT_SEED;
    return o;
}

void s4_study_free(S4Study *study)
{
    for (int c = 0; c < S4_CANDIDATES; c++)
        for (int f = 0; f < S4_FOLDS_TOTAL; f++)
            s4_fold_result_free(&study->cand[c].fold[f]);

    memset(study, 0, sizeof *study);
}

static int eval_season_of(int fold_index)
{
    return fold_index < S4_FOLDS_PRIMARY ? S4_PRIMARY_FIRST + fold_index : S4_WALK_FIRST + (fold_index - S4_FOLDS_PRIMARY);
}

static size_t pooled_count(const S4CandidateResult *c, int f0, int f1)
{
    size_t n = 0;

    for (int f = f0; f <= f1; f++)
        n += c->fold[f].eval_rows;

    return n;
}

/* the evaluation rows of folds f0..f1 in order: per-match log loss, day and fold index */
static void pooled_losses(const S4CandidateResult *c, int f0, int f1, double *loss, int *day, int *fold_of)
{
    size_t k = 0;

    for (int f = f0; f <= f1; f++)
    {
        const S4FoldResult *r = &c->fold[f];

        for (size_t i = 0; i < r->eval_rows; i++, k++)
        {
            loss[k] = s4_match_log_loss(r->proba + i * 3, r->y[i]);

            if (day != NULL)
                day[k] = r->day[i];
            if (fold_of != NULL)
                fold_of[k] = f;
        }
    }
}

static int same_rows(const S4FoldResult *a, const S4FoldResult *b)
{
    return a->eval_rows == b->eval_rows &&
           memcmp(a->y, b->y, a->eval_rows * sizeof(int)) == 0 &&
           memcmp(a->day, b->day, a->eval_rows * sizeof(int)) == 0;
}

static int compare_pair(S4Study *study, int p, bool include_walk, char *error, size_t error_size)
{
    const S4PairDef *d = &PAIRS[p];
    S4PairResult *r = &study->pair[p];
    const S4CandidateResult *a = &study->cand[d->a], *b = &study->cand[d->b];
    size_t n = pooled_count(a, 0, S4_FOLDS_PRIMARY - 1);
    double *la = malloc((n + 1) * sizeof *la), *lb = malloc((n + 1) * sizeof *lb), *diff = malloc((n + 1) * sizeof *diff);
    int *day = malloc((n + 1) * sizeof *day), *fold_of = malloc((n + 1) * sizeof *fold_of);
    int rc = -1;

    if (la == NULL || lb == NULL || diff == NULL || day == NULL || fold_of == NULL)
    {
        set_error(error, error_size, "Out of memory.");
        goto done;
    }

    pooled_losses(a, 0, S4_FOLDS_PRIMARY - 1, la, day, fold_of);
    pooled_losses(b, 0, S4_FOLDS_PRIMARY - 1, lb, NULL, NULL);

    for (size_t i = 0; i < n; i++)
        diff[i] = la[i] - lb[i];

    for (int f = 0; f < S4_FOLDS_PRIMARY; f++)
    {
        double sum = 0.0;
        size_t count = 0;

        for (size_t i = 0; i < n; i++)
            if (fold_of[i] == f)
            {
                sum += diff[i];
                count++;
            }

        r->fold_delta[f] = count ? sum / (double)count : NAN;
    }

    r->folds_better = 0;
    for (int f = 0; f < S4_FOLDS_PRIMARY; f++)
        if (r->fold_delta[f] < 0.0)
            r->folds_better++;

    if (s4_bootstrap(diff, day, n, study->options.resamples, study->options.seed, &r->primary) != 0)
    {
        set_error(error, error_size, "The bootstrap failed for pair %d.", p + 1);
        goto done;
    }

    free(la); free(lb); free(diff); free(day); free(fold_of);
    la = lb = diff = NULL;
    day = fold_of = NULL;

    r->walk_ran = false;

    if (include_walk)
    {
        size_t m = pooled_count(a, S4_FOLDS_PRIMARY, S4_FOLDS_TOTAL - 1);
        la = malloc((m + 1) * sizeof *la);
        lb = malloc((m + 1) * sizeof *lb);
        diff = malloc((m + 1) * sizeof *diff);
        day = malloc((m + 1) * sizeof *day);

        if (la == NULL || lb == NULL || diff == NULL || day == NULL)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        pooled_losses(a, S4_FOLDS_PRIMARY, S4_FOLDS_TOTAL - 1, la, day, NULL);
        pooled_losses(b, S4_FOLDS_PRIMARY, S4_FOLDS_TOTAL - 1, lb, NULL, NULL);

        for (size_t i = 0; i < m; i++)
            diff[i] = la[i] - lb[i];

        if (s4_bootstrap(diff, day, m, study->options.resamples, study->options.seed, &r->walk) != 0)
        {
            set_error(error, error_size, "The walk-forward bootstrap failed for pair %d.", p + 1);
            goto done;
        }

        r->walk_ran = true;
    }

    r->failed = 0;
    r->verdict = S4_NOT_ADOPTED;

    if (d->role == S4_ROLE_PRIMARY)
        r->verdict = s4_decide(r->primary.mean, r->primary.upper99, r->folds_better, r->walk_ran, r->walk.mean, &r->failed);

    r->ran = true;
    rc = 0;

done:
    free(la); free(lb); free(diff); free(day); free(fold_of);
    return rc;
}

int s4_run(const S4Rows *rows, const S4Options *options, S4Study *study, char *error, size_t error_size)
{
    int folds = 0;
    int rc = -1;

    memset(study, 0, sizeof *study);
    study->options = options != NULL ? *options : s4_default_options();
    folds = study->options.primary_only ? S4_FOLDS_PRIMARY : S4_FOLDS_TOTAL;

    init_candidates();

    for (size_t i = 0; i < rows->count; i++)
    {
        if (rows->season[i] > S4_LAST_ALLOWED_SEASON)
        {
            set_error(error, error_size, "Row %zu has season %d, after the last allowed season %d.", i, rows->season[i], S4_LAST_ALLOWED_SEASON);
            return -1;
        }
    }

    for (int c = 0; c < S4_CANDIDATES; c++)
    {
        for (int f = 0; f < folds; f++)
        {
            if (study->options.progress != NULL)
            {
                fprintf(study->options.progress, "%s season %d ...\n", g_candidate[c].id, eval_season_of(f));
                fflush(study->options.progress);
            }

            if (s4_run_fold(rows, &g_candidate[c], eval_season_of(f), study->options.pipeline, &study->cand[c].fold[f], error, error_size) != 0)
                goto done;
        }
    }

    /* every candidate must have been scored on exactly the same evaluation rows */
    for (int c = 1; c < S4_CANDIDATES; c++)
        for (int f = 0; f < folds; f++)
            if (!same_rows(&study->cand[0].fold[f], &study->cand[c].fold[f]))
            {
                set_error(error, error_size, "%s and C0 were not evaluated on identical rows in season %d.", g_candidate[c].id, eval_season_of(f));
                goto done;
            }

    study->primary_rows = pooled_count(&study->cand[0], 0, S4_FOLDS_PRIMARY - 1);

    for (int c = 0; c < S4_CANDIDATES; c++)
    {
        size_t n = pooled_count(&study->cand[c], 0, S4_FOLDS_PRIMARY - 1);
        double *loss = malloc((n + 1) * sizeof *loss);
        double sum = 0.0;

        if (loss == NULL)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        pooled_losses(&study->cand[c], 0, S4_FOLDS_PRIMARY - 1, loss, NULL, NULL);

        for (size_t i = 0; i < n; i++)
            sum += loss[i];

        study->pooled_log_loss[c] = n ? sum / (double)n : NAN;
        free(loss);
    }

    for (int p = 0; p < S4_PAIRS; p++)
        if (compare_pair(study, p, !study->options.primary_only, error, error_size) != 0)
            goto done;

    /* the adopted candidate: among the primary pairs that pass every rule, the lowest pooled primary log loss; else C0 */
    study->adopted = 0;

    for (int p = 0; p < S4_PAIRS; p++)
    {
        if (PAIRS[p].role != S4_ROLE_PRIMARY || study->pair[p].verdict != S4_ADOPTED)
            continue;

        if (study->adopted == 0 || study->pooled_log_loss[PAIRS[p].a] < study->pooled_log_loss[study->adopted])
            study->adopted = PAIRS[p].a;
    }

    rc = 0;

done:
    if (rc != 0)
        s4_study_free(study);

    return rc;
}

/* ------------------------------------------------------------------ */
/* output                                                             */
/* ------------------------------------------------------------------ */

typedef struct
{
    MlMetrics argmax, quota;
    size_t quota_draws;
    double draw_auc;
} Summary;

static int summarise(Summary *s, const int *y, const double *proba, size_t n)
{
    int *pred = malloc((n + 1) * sizeof *pred);
    int rc = 0;

    memset(s, 0, sizeof *s);

    if (pred == NULL)
        return -1;

    for (size_t i = 0; i < n; i++)
    {
        const double *p = proba + i * 3;
        int best = 0;

        if (p[1] > p[best]) best = 1;
        if (p[2] > p[best]) best = 2;
        pred[i] = best;
    }

    rc |= ml_metrics_compute(&s->argmax, y, pred, proba, n);

    ml2_quota_predictions(proba, n, S4_QUOTA, pred);

    for (size_t i = 0; i < n; i++)
        if (pred[i] == 1)
            s->quota_draws++;

    rc |= ml_metrics_compute(&s->quota, y, pred, proba, n);
    s->draw_auc = ml2_draw_auc(proba, y, n);
    free(pred);
    return rc;
}

/* the primary pooled evaluation rows of a candidate as flat arrays (caller frees) */
static int pooled_arrays(const S4CandidateResult *c, int f0, int f1, int **y, double **proba, size_t *n)
{
    size_t total = pooled_count(c, f0, f1), k = 0;

    *y = malloc((total + 1) * sizeof **y);
    *proba = malloc((total + 1) * 3 * sizeof **proba);
    *n = total;

    if (*y == NULL || *proba == NULL)
    {
        free(*y);
        free(*proba);
        *y = NULL;
        *proba = NULL;
        return -1;
    }

    for (int f = f0; f <= f1; f++)
    {
        const S4FoldResult *r = &c->fold[f];

        memcpy(*y + k, r->y, r->eval_rows * sizeof(int));
        memcpy(*proba + k * 3, r->proba, r->eval_rows * 3 * sizeof(double));
        k += r->eval_rows;
    }

    return 0;
}

static void num(FILE *out, double v)
{
    if (isfinite(v))
        fprintf(out, "%.6f", v);
}

static const char *failed_text(unsigned failed, char *buffer, size_t size)
{
    buffer[0] = '\0';

    if (failed == 0)
        return "none";

    snprintf(buffer, size, "%s%s%s%s",
             failed & S4_FAIL_R1 ? "R1 " : "", failed & S4_FAIL_R2 ? "R2 " : "",
             failed & S4_FAIL_R3 ? "R3 " : "", failed & S4_FAIL_R4 ? "R4" : "");
    return buffer;
}

void s4_print_design(FILE *out)
{
    init_candidates();

    fprintf(out, "Stage 4 design (pre-registered; exploratory; the test split is never loaded)\n\n");
    fprintf(out, "Master inputs: 0..45 are the ML2 wide inputs (unchanged; 43..45 market, left empty), 46..51 are SQ = squares of the GAP inputs 28..33.\n");
    fprintf(out, "Capacity: LOGREG_MAX_FEATURES = 64, ML2_WIDE = 46; every candidate is packed into the first k <= 43 slots of an ordinary ML2 row.\n\n");

    fprintf(out, "Candidates\n");
    for (int c = 0; c < S4_CANDIDATES; c++)
    {
        fprintf(out, "  %-3s %s; first training season %d; %d inputs:\n    ", g_candidate[c].id, g_candidate[c].description, g_candidate[c].first_season, g_candidate[c].count);
        for (int j = 0; j < g_candidate[c].count; j++)
            fprintf(out, "%d:%s%s", g_candidate[c].input[j], s4_input_name(g_candidate[c].input[j]), j + 1 < g_candidate[c].count ? " " : "");
        fprintf(out, "\n");
    }

    fprintf(out, "\nFolds (F = the candidate's first training season): outer training F..S-1, inner train F..S-3, inner validation S-2..S-1, evaluation S.\n");
    fprintf(out, "  primary: S = %d..%d     walk-forward (historical, NOT fresh: used in Stage 2 and 3): S = %d..%d\n", S4_PRIMARY_FIRST, S4_PRIMARY_LAST, S4_WALK_FIRST, S4_WALK_LAST);

    for (int s = S4_PRIMARY_FIRST; s <= S4_WALK_LAST; s++)
    {
        S4Fold f;
        s4_fold(s, 1992, &f);
        fprintf(out, "  S=%d: outer ..%d  inner train ..%d  inner validation %d-%d%s\n", s, f.outer_last, f.inner_last, f.val_first, f.val_last, s >= S4_WALK_FIRST ? "  (walk-forward)" : "");
    }

    fprintf(out, "\nLambda grid (ML2 default): 0, 1e-4, 1e-3, 1e-2, 1e-1, 1; the lowest inner-validation log loss wins (ties: the smaller lambda).\n");
    fprintf(out, "Fixed draw quota: %.1f%% of the evaluated matches are predicted as draws (reporting only).\n\n", S4_QUOTA * 100.0);

    fprintf(out, "Comparisons (A minus B)\n");
    for (int p = 0; p < S4_PAIRS; p++)
        fprintf(out, "  %d. %s against %s (%s)\n", p + 1, g_candidate[PAIRS[p].a].id, g_candidate[PAIRS[p].b].id, PAIRS[p].role == S4_ROLE_PRIMARY ? "primary" : "informational");

    fprintf(out, "\nDecision rules for the 5 primary comparisons (pooled primary folds, per-match log loss, bootstrap over match dates, %d resamples, seed %u):\n", S4_DEFAULT_RESAMPLES, S4_DEFAULT_SEED);
    fprintf(out, "  R1  the one-sided 99th percentile of the pooled difference is below 0 (Bonferroni: 0.05 / 5)\n");
    fprintf(out, "  R2  the pooled difference is at most -%.3f\n", S4_MIN_EFFECT);
    fprintf(out, "  R3  the difference is below 0 in at least %d of the 5 primary folds\n", S4_MIN_FOLDS_BETTER);
    fprintf(out, "  R4  the pooled walk-forward difference is not above 0 (point estimate; those seasons are not fresh)\n");
    fprintf(out, "  All four must hold. Several passes: the lowest pooled primary log loss. No pass: C0 is kept.\n");
    fprintf(out, "  Draw AUC, quota draw precision/recall, Brier, accuracy, macro-F1 and calibration never decide.\n");
}

void s4_write_report(const S4Study *study, FILE *out)
{
    char buffer[32];

    init_candidates();

    fprintf(out, "# Stage 4 - rolling-origin comparison (EXPLORATORY)\n\n## Protections\n\n");
    fprintf(out, "- Test rows in memory: 0. The test split is never used. The loader skips test-season rows before parsing their result letter or any feature value "
                 "(it still reads each line's text and parses season and history counts). The odds are not read at all.\n");
    fprintf(out, "- Only seasons up to %d are used. The primary folds evaluate seasons %d-%d, each from earlier seasons only.\n", S4_LAST_ALLOWED_SEASON, S4_PRIMARY_FIRST, S4_PRIMARY_LAST);
    fprintf(out, "- Lambda is chosen on the two seasons before the evaluated season and never on the evaluated season; preprocessing is fitted on the training seasons of each step only.\n");
    fprintf(out, "- Historical disclosure: seasons 2016-2020 were used in Stage 2 and Stage 3 decisions and are NOT fresh. %s\n",
            study->options.primary_only ? "The walk-forward check was not run (primary folds only), so no candidate can be adopted." :
            "The walk-forward folds on those seasons are a secondary robustness check only.");
    fprintf(out, "- Six candidates and seven comparisons were fixed before any run (`stage4_tool --print-design`). All candidates and intervals are reported.\n");
    fprintf(out, "- Fixed draw quota %.1f%%. No class weighting, no algorithm change.\n\n", S4_QUOTA * 100.0);

    fprintf(out, "## Candidates, pooled over the primary folds (%zu matches)\n\n", study->primary_rows);
    fprintf(out, "| Candidate | Inputs | First season | Log loss | Brier | Accuracy | Macro-F1 | Draw AUC | Quota draw P | Quota draw R |\n|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|\n");

    for (int c = 0; c < S4_CANDIDATES; c++)
    {
        int *y = NULL;
        double *p = NULL;
        size_t n = 0;
        Summary s;

        if (pooled_arrays(&study->cand[c], 0, S4_FOLDS_PRIMARY - 1, &y, &p, &n) != 0 || summarise(&s, y, p, n) != 0)
        {
            fprintf(out, "| %s | (could not be summarised) |\n", g_candidate[c].id);
            free(y); free(p);
            continue;
        }

        fprintf(out, "| %s | %d | %d | %.4f | %.4f | %.4f | %.4f | %.4f | %.4f | %.4f |\n", g_candidate[c].id, g_candidate[c].count, g_candidate[c].first_season,
                s.argmax.log_loss, s.argmax.brier, s.argmax.accuracy, s.argmax.macro_f1, s.draw_auc, s.quota.precision[1], s.quota.recall[1]);
        free(y); free(p);
    }

    fprintf(out, "\nDo not rank candidates from this table: differences are small compared with the sampling noise; the paired intervals below say what is supported.\n");

    fprintf(out, "\n## Comparisons (A minus B, per-match log loss; negative favours A)\n\n");
    fprintf(out, "| # | Role | A | B | Pooled delta | 95%% interval | 99%% upper bound | Folds better | Walk-forward delta (not fresh) | Failed rules | Verdict |\n|--:|---|---|---|--:|---|--:|--:|--:|---|---|\n");

    for (int p = 0; p < S4_PAIRS; p++)
    {
        const S4PairResult *r = &study->pair[p];

        if (!r->ran)
            continue;

        fprintf(out, "| %d | %s | %s | %s | %.4f | [%.4f, %.4f] | %.4f | %d/5 | ", p + 1, PAIRS[p].role == S4_ROLE_PRIMARY ? "primary" : "info",
                g_candidate[PAIRS[p].a].id, g_candidate[PAIRS[p].b].id, r->primary.mean, r->primary.lo95, r->primary.hi95, r->primary.upper99, r->folds_better);

        if (r->walk_ran)
            fprintf(out, "%.4f", r->walk.mean);
        else
            fprintf(out, "-");

        if (PAIRS[p].role == S4_ROLE_PRIMARY)
            fprintf(out, " | %s | %s |\n", failed_text(r->failed, buffer, sizeof buffer), r->verdict == S4_ADOPTED ? "ADOPTED" : "not adopted");
        else
            fprintf(out, " | - | informational |\n");
    }

    fprintf(out, "\nRules for a primary comparison: R1 the 99%% upper bound is below 0; R2 the pooled delta is at most -%.3f; R3 better in at least %d of 5 folds; R4 the walk-forward pooled delta is not above 0. "
                 "All four are required. With about 1,900 matches the pooled standard error is roughly 0.001, so improvements of about 0.003 or less cannot be told from noise; "
                 "'not adopted' means no reliable improvement was found, not that the candidate is useless.\n", S4_MIN_EFFECT, S4_MIN_FOLDS_BETTER);

    fprintf(out, "\n## Outcome\n\n");

    if (study->adopted == 0)
        fprintf(out, "No candidate passed every rule. C0 (all 43 odds-free inputs, training from 1992) is kept. No further tuning is done in Stage 4.\n");
    else
        fprintf(out, "Adopted for Stage 5 (not evaluated on the test split): %s - %s.\n", g_candidate[study->adopted].id, g_candidate[study->adopted].description);

    fprintf(out, "\n## Lambda chosen per fold\n\n| Candidate |");
    for (int f = 0; f < (study->options.primary_only ? S4_FOLDS_PRIMARY : S4_FOLDS_TOTAL); f++)
        fprintf(out, " %d |", eval_season_of(f));
    fprintf(out, "\n|---|");
    for (int f = 0; f < (study->options.primary_only ? S4_FOLDS_PRIMARY : S4_FOLDS_TOTAL); f++)
        fprintf(out, "--:|");
    fprintf(out, "\n");

    for (int c = 0; c < S4_CANDIDATES; c++)
    {
        fprintf(out, "| %s |", g_candidate[c].id);
        for (int f = 0; f < (study->options.primary_only ? S4_FOLDS_PRIMARY : S4_FOLDS_TOTAL); f++)
            fprintf(out, " %g |", study->cand[c].fold[f].lambda);
        fprintf(out, "\n");
    }
}

void s4_write_folds_csv(const S4Study *study, FILE *out)
{
    init_candidates();
    fprintf(out, "candidate,first_season,fold_kind,eval_season,outer_train_rows,inner_train_rows,inner_val_rows,eval_rows,lambda,inner_val_log_loss,accuracy,macro_f1,log_loss,brier,draw_auc,quota_draws,quota_draw_precision,quota_draw_recall\n");

    for (int c = 0; c < S4_CANDIDATES; c++)
        for (int f = 0; f < S4_FOLDS_TOTAL; f++)
        {
            const S4FoldResult *r = &study->cand[c].fold[f];
            Summary s;

            if (!r->ran || summarise(&s, r->y, r->proba, r->eval_rows) != 0)
                continue;

            fprintf(out, "%s,%d,%s,%d,%zu,%zu,%zu,%zu,%.8g,", g_candidate[c].id, g_candidate[c].first_season, f < S4_FOLDS_PRIMARY ? "primary" : "walk",
                    r->eval_season, r->outer_train_rows, r->inner_train_rows, r->inner_val_rows, r->eval_rows, r->lambda);
            num(out, r->inner_val_log_loss); fputc(',', out);
            num(out, s.argmax.accuracy); fputc(',', out);
            num(out, s.argmax.macro_f1); fputc(',', out);
            num(out, s.argmax.log_loss); fputc(',', out);
            num(out, s.argmax.brier); fputc(',', out);
            num(out, s.draw_auc); fputc(',', out);
            fprintf(out, "%zu,", s.quota_draws);
            num(out, s.quota.precision[1]); fputc(',', out);
            num(out, s.quota.recall[1]); fputc('\n', out);
        }
}

void s4_write_pairs_csv(const S4Study *study, FILE *out)
{
    char buffer[32];

    init_candidates();
    fprintf(out, "pair,role,a,b,rows,blocks,delta,lo95,hi95,upper99,fold_2011,fold_2012,fold_2013,fold_2014,fold_2015,folds_better,walk_delta,walk_lo95,walk_hi95,failed_rules,verdict\n");

    for (int p = 0; p < S4_PAIRS; p++)
    {
        const S4PairResult *r = &study->pair[p];

        if (!r->ran)
            continue;

        fprintf(out, "%d,%s,%s,%s,%zu,%zu,", p + 1, PAIRS[p].role == S4_ROLE_PRIMARY ? "primary" : "info", g_candidate[PAIRS[p].a].id, g_candidate[PAIRS[p].b].id,
                r->primary.rows, r->primary.blocks);
        num(out, r->primary.mean); fputc(',', out);
        num(out, r->primary.lo95); fputc(',', out);
        num(out, r->primary.hi95); fputc(',', out);
        num(out, r->primary.upper99); fputc(',', out);

        for (int f = 0; f < S4_FOLDS_PRIMARY; f++)
        {
            num(out, r->fold_delta[f]);
            fputc(',', out);
        }

        fprintf(out, "%d,", r->folds_better);

        if (r->walk_ran)
        {
            num(out, r->walk.mean); fputc(',', out);
            num(out, r->walk.lo95); fputc(',', out);
            num(out, r->walk.hi95); fputc(',', out);
        }
        else
            fprintf(out, ",,,");

        if (PAIRS[p].role == S4_ROLE_PRIMARY)
            fprintf(out, "%s,%s\n", failed_text(r->failed, buffer, sizeof buffer), r->verdict == S4_ADOPTED ? "ADOPTED" : "not_adopted");
        else
            fprintf(out, "-,informational\n");
    }
}

void s4_write_calibration_csv(const S4Study *study, FILE *out)
{
    static const char *const CLASS[3] = { "home", "draw", "away" };

    init_candidates();
    fprintf(out, "candidate,class,group,n,mean_predicted,observed\n");

    for (int c = 0; c < S4_CANDIDATES; c++)
    {
        int *y = NULL;
        double *p = NULL;
        size_t n = 0;

        if (pooled_arrays(&study->cand[c], 0, S4_FOLDS_PRIMARY - 1, &y, &p, &n) != 0)
            continue;

        for (int k = 0; k < 3; k++)
        {
            Ml2CalGroup groups[ML2_CAL_GROUPS];

            ml2_calibration(p, y, n, k, groups);

            for (int g = 0; g < ML2_CAL_GROUPS; g++)
            {
                if (groups[g].n == 0)
                    continue;

                fprintf(out, "%s,%s,%d,%zu,", g_candidate[c].id, CLASS[k], g + 1, groups[g].n);
                num(out, groups[g].mean_predicted); fputc(',', out);
                num(out, groups[g].observed); fputc('\n', out);
            }
        }

        free(y); free(p);
    }
}

void s4_write_decision(const S4Study *study, FILE *out)
{
    const S4Candidate *c;

    init_candidates();
    c = &g_candidate[study->adopted];

    fprintf(out, "stage4_decision\n");
    fprintf(out, "candidate=%s\n", c->id);
    fprintf(out, "description=%s\n", c->description);
    fprintf(out, "first_training_season=%d\n", c->first_season);
    fprintf(out, "inputs=%d\n", c->count);

    for (int j = 0; j < c->count; j++)
        fprintf(out, "input=%d:%s\n", c->input[j], s4_input_name(c->input[j]));

    fprintf(out, "lambda_procedure=chosen on the last two seasons before the fitted data's end by log loss from grid 0,1e-4,1e-3,1e-2,1e-1,1; refit on all earlier seasons\n");
    fprintf(out, "bootstrap_resamples=%zu\n", study->options.resamples);
    fprintf(out, "bootstrap_seed=%u\n", study->options.seed);
    fprintf(out, "primary_only=%s\n", study->options.primary_only ? "yes" : "no");
    if (study->adopted != 0)
        fprintf(out, "reason=passed R1-R4 against C0\n");
    else if (study->options.primary_only)
        fprintf(out, "reason=no candidate can be adopted because R4 was not evaluated; C0 kept\n");
    else
        fprintf(out, "reason=no candidate passed R1-R4; C0 kept\n");
    fprintf(out, "test_split_evaluated=no\n");
}

int s4_write_reports(const S4Study *study, const char *prefix, char *error, size_t error_size)
{
    static const char *const SUFFIX[5] = { "_report.md", "_folds.csv", "_pairs.csv", "_calibration.csv", "_decision.txt" };
    char path[1024];

    for (int k = 0; k < 5; k++)
    {
        FILE *f;

        if (snprintf(path, sizeof path, "%s%s", prefix, SUFFIX[k]) >= (int)sizeof path)
        {
            set_error(error, error_size, "The output prefix is too long.");
            return -1;
        }

        f = fopen(path, "w");

        if (f == NULL)
        {
            set_error(error, error_size, "Cannot create %s.", path);
            return -1;
        }

        switch (k)
        {
            case 0: s4_write_report(study, f); break;
            case 1: s4_write_folds_csv(study, f); break;
            case 2: s4_write_pairs_csv(study, f); break;
            case 3: s4_write_calibration_csv(study, f); break;
            default: s4_write_decision(study, f); break;
        }

        if (fclose(f) != 0)
        {
            set_error(error, error_size, "Cannot write %s.", path);
            return -1;
        }
    }

    return 0;
}
