/*
 * Tests for Stage 5 (stage5.c): the frozen C0 configuration, the Stage 4 decision check, the test-split
 * eligibility scan (season / history counts only), the frozen fit, the output files and the closed gate.
 *
 * Synthetic data only. No real data, no test split, no final evaluation (there is none to test).
 *
 * Usage:   test_stage5
 */

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stage5.h"
#include "test_util.h"

#define FIRST_SEASON 1996
#define LAST_VAL 2020
#define TMP "test_tmp_stage5"

_Static_assert(S5_FINAL_ENABLED == 0, "the final evaluation must stay disabled in Stage 5");
_Static_assert(S5_TEST_FIRST_SEASON == 2021 && S5_TEST_LAST_SEASON == 2025, "test seasons");
_Static_assert(S5_FROZEN_INPUTS == 43 && S5_FROZEN_FIRST_SEASON == 1992, "frozen configuration");

/* ---- synthetic data ---- */

static unsigned g_state;
static int g_day_counter;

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

static void add_row(Ml2Data *d, int season, int index_in_season)
{
    double w[ML2_WIDE];

    for (int i = 0; i < ML2_WIDE; i++)
        w[i] = next_normal();

    for (int i = 28; i <= 33; i++)
        w[i] = fabs(w[i]);

    if (index_in_season % 11 == 0)
        w[30] = NAN;

    w[43] = w[44] = w[45] = NAN;

    double lh = 1.2 * w[0] + 0.8 * w[22] + 0.3, la = -1.2 * w[0] - 0.8 * w[22];
    double eh = exp(lh), ed = 1.0, ea = exp(la), s = eh + ed + ea, u = next_uniform();
    int cls = u < eh / s ? 0 : (u < (eh + ed) / s ? 1 : 2);

    if (index_in_season % 3 == 0)
        g_day_counter++;

    ml2_data_append(d, w, cls, season, season * 400 + g_day_counter % 300, false);
}

static double g_grid[2] = { 0.01, 0.1 };
static Ml2PipelineOptions g_pipeline;
static S4Rows g_rows;
static Ml2Data g_test_like[SPLIT_COUNT];   /* [SPLIT_TEST] holds SYNTHETIC rows of 2021, only used to build the direct comparison */
static bool g_ready;
static char g_error[512];

static void setup(void)
{
    Ml2Data parts[SPLIT_COUNT];

    g_pipeline = ml2_default_pipeline_options();
    g_pipeline.lambdas = g_grid;
    g_pipeline.lambda_count = 2;
    g_pipeline.training.max_iterations = 120;

    memset(parts, 0, sizeof parts);
    memset(g_test_like, 0, sizeof g_test_like);
    g_state = 31337u;
    g_day_counter = 0;

    for (int s = FIRST_SEASON; s <= LAST_VAL; s++)
        for (int i = 0; i < 40; i++)
            add_row(&parts[s <= 2015 ? SPLIT_TRAIN : SPLIT_VALIDATION], s, i);

    for (int i = 0; i < 40; i++)
        add_row(&g_test_like[SPLIT_TEST], 2021, i);

    g_ready = s4_rows_from_ml2(&g_rows, parts, g_error, sizeof g_error) == 0;
    ml2_data_free_all(parts);
}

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

static void scramble(S4Rows *r, int lo, int hi)
{
    for (size_t i = 0; i < r->count; i++)
        if (r->season[i] >= lo && r->season[i] <= hi)
            r->y[i] = (r->y[i] + 1 + (int)(i % 2)) % 3;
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

static char *normalized_newlines(const char *text)
{
    size_t length = strlen(text);
    char *normalized = malloc(length + 1);
    const char *read = text;
    char *write = normalized;

    if (normalized == NULL)
        return NULL;

    while (*read)
    {
        if (read[0] == '\r' && read[1] == '\n')
            read++;
        *write++ = *read++;
    }

    *write = '\0';
    return normalized;
}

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

static unsigned long long naive_fnv(const char *text, size_t n)
{
    unsigned long long h = 14695981039346656037ULL;

    for (size_t i = 0; i < n; i++)
    {
        h ^= (unsigned char)text[i];
        h *= 1099511628211ULL;
    }

    return h;
}

/* ================================================================== */

static void test_frozen_config(void)
{
    char error[300] = { 0 };

    CHECK(s5_verify_frozen(error, sizeof error) == 0, "frozen configuration: %s", error);

    for (int i = 0; i < S5_FROZEN_INPUTS; i++)
        CHECK(strcmp(s5_frozen_name(i), ml2_input_name(i)) == 0 && s5_frozen_name(i)[0] != '\0', "frozen input %d is %s, ML2 says %s", i, s5_frozen_name(i), ml2_input_name(i));

    CHECK(strcmp(s5_frozen_name(0), "h_pts5") == 0 && strcmp(s5_frozen_name(28), "gap_pts5") == 0 && strcmp(s5_frozen_name(34), "h_gf10") == 0 &&
          strcmp(s5_frozen_name(42), "lg_dr760") == 0, "anchor names");
    CHECK(s5_frozen_name(43)[0] == '\0' && s5_frozen_name(-1)[0] == '\0', "out-of-range names are empty");

    /* no market input and no Stage 4 addition can be in the frozen set */
    for (int j = 0; j < s4_candidate(0)->count; j++)
        CHECK(s4_candidate(0)->input[j] == j && s4_candidate(0)->input[j] < 43, "C0 input %d", j);

    /* the frozen lambda grid is the ML2 default */
    Ml2PipelineOptions o = ml2_default_pipeline_options();
    static const double GRID[6] = { 0.0, 1e-4, 1e-3, 1e-2, 1e-1, 1.0 };

    CHECK(o.lambda_count == 6, "grid size %zu", o.lambda_count);
    for (size_t g = 0; g < 6 && g < o.lambda_count; g++)
        CHECK(o.lambdas[g] == GRID[g], "grid value %zu", g);
}

static int write_decision(const char *path, const char *cand, const char *first, const char *inputs, const char *primary, const char *test_flag,
                          int skip_input, int rename_input)
{
    FILE *f = fopen(path, "w");

    if (f == NULL)
        return -1;

    fprintf(f, "stage4_decision\n");
    if (cand) fprintf(f, "candidate=%s\n", cand);
    fprintf(f, "description=all 43 odds-free inputs (the Stage 3 all-43 baseline)\n");
    if (first) fprintf(f, "first_training_season=%s\n", first);
    if (inputs) fprintf(f, "inputs=%s\n", inputs);

    for (int j = 0; j < 43; j++)
    {
        if (j == skip_input)
            continue;
        if (j == rename_input)
            fprintf(f, "input=%d:%s_x\n", j, s5_frozen_name(j));
        else
            fprintf(f, "input=%d:%s\n", j, s5_frozen_name(j));
    }

    fprintf(f, "lambda_procedure=whatever\nbootstrap_resamples=10000\nbootstrap_seed=20261127\n");
    if (primary) fprintf(f, "primary_only=%s\n", primary);
    fprintf(f, "reason=no candidate passed every rule, or the walk-forward check was not run; C0 kept\n");
    if (test_flag) fprintf(f, "test_split_evaluated=%s\n", test_flag);
    return fclose(f);
}

static void test_decision_file(void)
{
    const char *path = TMP "_decision.txt";
    char error[300];

    error[0] = '\0';
    CHECK(write_decision(path, "C0", "1992", "43", "no", "no", -1, -1) == 0 && s5_verify_decision_file(path, error, sizeof error) == 0, "a correct decision file is accepted: %s", error);

    error[0] = '\0';
    write_decision(path, "C1", "1992", "43", "no", "no", -1, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1 && strstr(error, "C1") != NULL, "another candidate is refused: %s", error);

    write_decision(path, "C4b", "1992", "43", "no", "no", -1, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "C4b is refused");

    write_decision(path, NULL, "1992", "43", "no", "no", -1, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "a missing candidate line is refused");

    write_decision(path, "C0", "2000", "43", "no", "no", -1, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "another first season is refused");

    write_decision(path, "C0", "1992", "42", "no", "no", -1, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "another input count is refused");

    write_decision(path, "C0", "1992", "43", "yes", "no", -1, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "a primary-only decision is refused");

    write_decision(path, "C0", "1992", "43", "no", "yes", -1, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "test_split_evaluated=yes is refused");

    write_decision(path, "C0", "1992", "43", "no", NULL, -1, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "a missing test_split_evaluated line is refused");

    write_decision(path, "C0", "1992", "43", "no", "no", 17, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "a missing input line is refused");

    write_decision(path, "C0", "1992", "43", "no", "no", -1, 30);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "a renamed input is refused");

    write_decision(path, "C0", "1992", "43", "no", "no", 42, -1);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1, "a missing last input is refused");

    remove(path);
    CHECK(s5_verify_decision_file(path, error, sizeof error) == -1 && strstr(error, "Cannot open") != NULL, "a missing file is refused: %s", error);
}

/* a features CSV in which only season, h_n5 and a_n5 are meaningful; everything else is garbage */
static int write_scan_csv(const char *path, const int rows[][3], int count, bool full_header, bool bad_cell)
{
    FILE *f = fopen(path, "w");
    const char *names[3] = { feature2_column_name(FC_SEASON), feature2_column_name(FC_H_N5), feature2_column_name(FC_A_N5) };

    if (f == NULL)
        return -1;

    if (full_header)
    {
        for (int c = 0; c < FEATURE2_COLUMN_COUNT; c++)
            fprintf(f, "%s%s", c ? "," : "", feature2_column_name(c));
        fprintf(f, "\n");

        for (int r = 0; r < count; r++)
        {
            for (int c = 0; c < FEATURE2_COLUMN_COUNT; c++)
            {
                if (c)
                    fputc(',', f);

                if (c == FC_SEASON)
                    fprintf(f, "%d", rows[r][0]);
                else if (c == FC_H_N5)
                    fprintf(f, "%d", rows[r][1]);
                else if (c == FC_A_N5)
                {
                    if (bad_cell && r == 1)
                        fprintf(f, "x");
                    else
                        fprintf(f, "%d", rows[r][2]);
                }
                else if (c == F2C_RESULT)
                    fprintf(f, "ZZZ");              /* never a valid result letter */
                else
                    fprintf(f, "garbage");
            }

            fprintf(f, "\n");
        }
    }
    else
    {
        fprintf(f, "%s,%s,%s\n", names[0], names[1], names[2]);
        for (int r = 0; r < count; r++)
            fprintf(f, "%d,%d,%d\n", rows[r][0], rows[r][1], rows[r][2]);
    }

    return fclose(f);
}

static void test_scan(void)
{
    static const int ROWS[11][3] = {
        { 2019, 9, 9 }, { 2020, 3, 9 },                                     /* validation: only the season is looked at */
        { 2021, 5, 5 }, { 2021, 4, 9 }, { 2021, 9, 4 }, { 2021, 0, 0 },     /* 2021: 1 of 4 scorable */
        { 2022, 5, 5 }, { 2022, 30, 30 },                                   /* 2022: 2 of 2 */
        { 2025, 7, 7 },                                                     /* 2025: 1 of 1 */
        { 2026, 9, 9 },                                                     /* after the scored seasons */
        { 2031, 9, 9 }                                                      /* beyond the scan range */
    };
    const char *path = TMP "_scan.csv";
    char error[300] = { 0 };
    S5TestScan s;

    CHECK(write_scan_csv(path, ROWS, 11, true, false) == 0, "write scan csv");
    CHECK(s5_scan_test_eligibility(path, &s, error, sizeof error) == 0, "the scan must not need a result letter or any feature value: %s", error);

    CHECK(s.rows_scanned == 11 && s.nontest_rows == 2 && s.test_rows == 9, "rows %zu non-test %zu test %zu", s.rows_scanned, s.nontest_rows, s.test_rows);
    CHECK(s.total[0] == 4 && s.eligible[0] == 1, "2021: %zu / %zu", s.eligible[0], s.total[0]);
    CHECK(s.total[1] == 2 && s.eligible[1] == 2, "2022: %zu / %zu", s.eligible[1], s.total[1]);
    CHECK(s.total[2] == 0 && s.total[3] == 0, "2023 and 2024 are empty");
    CHECK(s.total[4] == 1 && s.eligible[4] == 1, "2025: %zu / %zu", s.eligible[4], s.total[4]);
    CHECK(s.total[5] == 1 && s.eligible[5] == 1, "2026 is counted but out of scope");
    CHECK(s.beyond_scan == 1, "beyond the scan range: %zu", s.beyond_scan);
    CHECK(s5_scan_scored_total(&s) == 7 && s5_scan_scored_eligible(&s) == 4, "scored %zu / %zu", s5_scan_scored_eligible(&s), s5_scan_scored_total(&s));
    CHECK(s5_scan_out_of_scope(&s) == 2, "out of scope %zu", s5_scan_out_of_scope(&s));

    /* the same numbers from a file that has nothing but the three columns */
    S5TestScan t;
    CHECK(write_scan_csv(path, ROWS, 11, false, false) == 0 && s5_scan_test_eligibility(path, &t, error, sizeof error) == 0 &&
          t.test_rows == s.test_rows && t.eligible[0] == s.eligible[0] && s5_scan_scored_total(&t) == 7, "three columns are enough");

    /* history boundary: exactly FEATURE_MIN_HISTORY is enough, one less is not */
    static const int EDGE[4][3] = { { 2021, 5, 5 }, { 2021, 4, 5 }, { 2021, 5, 4 }, { 2021, 6, 6 } };
    CHECK(write_scan_csv(path, EDGE, 4, true, false) == 0 && s5_scan_test_eligibility(path, &t, error, sizeof error) == 0 && t.total[0] == 4 && t.eligible[0] == 2,
          "history boundary: %zu of %zu", t.eligible[0], t.total[0]);

    /* a bad season or history cell is an error naming the line */
    CHECK(write_scan_csv(path, ROWS, 11, true, true) == 0 && s5_scan_test_eligibility(path, &t, error, sizeof error) == -1 && strstr(error, "line 3") != NULL,
          "a bad history count is refused: %s", error);

    /* a missing column and a missing file */
    FILE *f = fopen(path, "w");
    fprintf(f, "%s,%s\n2021,5\n", feature2_column_name(FC_SEASON), feature2_column_name(FC_H_N5));
    fclose(f);
    CHECK(s5_scan_test_eligibility(path, &t, error, sizeof error) == -1, "a missing column is refused");

    remove(path);
    CHECK(s5_scan_test_eligibility(path, &t, error, sizeof error) == -1, "a missing file is refused");
}

static void test_freeze_fit(void)
{
    CHECK(g_ready, "synthetic rows not ready: %s", g_error);

    if (!g_ready)
        return;

    static S5Freeze fz, again;
    char error[300] = { 0 };

    CHECK(s5_freeze_fit(&g_rows, &g_pipeline, &fz, error, sizeof error) == 0, "frozen fit: %s", error);
    CHECK(strcmp(fz.model.trained_on, "train+validation") == 0 && fz.model.last_season == 2020 && fz.model.first_season == FIRST_SEASON, "model seasons %d-%d (%s)",
          fz.model.first_season, fz.model.last_season, fz.model.trained_on);
    CHECK(strcmp(fz.model.label, "stage5-C0-frozen") == 0, "label '%s'", fz.model.label);
    CHECK(fz.model.set.count == 43, "43 inputs");

    for (int j = 0; j < fz.model.set.count && j < 43; j++)
        CHECK(fz.model.set.input[j] == j, "input %d", j);

    CHECK(fz.inner_last_season == 2018 && fz.val_first_season == 2019 && fz.val_last_season == 2020, "seasons %d / %d-%d", fz.inner_last_season, fz.val_first_season, fz.val_last_season);
    CHECK(fz.inner_train_rows == count_rows(&g_rows, FIRST_SEASON, 2018), "inner train rows %zu", fz.inner_train_rows);
    CHECK(fz.inner_val_rows == count_rows(&g_rows, 2019, 2020), "inner validation rows %zu", fz.inner_val_rows);
    CHECK(fz.final_rows == count_rows(&g_rows, FIRST_SEASON, 2020), "final rows %zu", fz.final_rows);
    CHECK(fz.grid_count == 2 && fz.grid_lambda[0] == 0.01 && fz.grid_lambda[1] == 0.1, "grid");

    size_t best = fz.grid_selection_log_loss[1] < fz.grid_selection_log_loss[0] ? 1 : 0;     /* ties: the smaller lambda */
    CHECK(fz.lambda == fz.grid_lambda[best] && fz.model.lambda == fz.lambda, "lambda %g is not the arg-min of the grid", fz.lambda);
    CHECK(fz.inner_val_log_loss == fz.grid_selection_log_loss[best], "inner validation log loss");

    /* it equals the Stage 4 style nested procedure run directly with REAL-LOOKING test rows in the test slot: no test row matters */
    Ml2Data parts[SPLIT_COUNT];
    Ml2FeatureSet set;
    Ml2Experiment e = { 0 };
    Ml2PipelineOptions o = g_pipeline;

    memset(parts, 0, sizeof parts);
    memset(&set, 0, sizeof set);
    set.count = 43;
    for (int j = 0; j < 43; j++)
        set.input[j] = j;

    for (size_t i = 0; i < g_rows.count; i++)
    {
        double w[ML2_WIDE];
        memcpy(w, g_rows.x + i * S4_WIDE, sizeof w);
        ml2_data_append(&parts[g_rows.season[i] <= 2018 ? SPLIT_TRAIN : SPLIT_VALIDATION], w, g_rows.y[i], g_rows.season[i], g_rows.day[i], false);
    }

    for (size_t i = 0; i < g_test_like[SPLIT_TEST].count; i++)
        ml2_data_append(&parts[SPLIT_TEST], g_test_like[SPLIT_TEST].x + i * ML2_WIDE, g_test_like[SPLIT_TEST].y[i], g_test_like[SPLIT_TEST].season[i],
                        g_test_like[SPLIT_TEST].day[i], false);

    o.selection_last_season = 2020;
    CHECK(ml2_run_experiment(parts, &set, true, &o, &e, error, sizeof error) == 0, "direct run: %s", error);
    CHECK(e.model.lambda == fz.model.lambda, "direct lambda %g against %g", e.model.lambda, fz.model.lambda);
    CHECK(memcmp(&e.model.regression, &fz.model.regression, sizeof e.model.regression) == 0, "the frozen weights differ from the nested procedure run directly");
    CHECK(memcmp(e.model.pre.mean, fz.model.pre.mean, 43 * sizeof(double)) == 0 && memcmp(e.model.pre.scale, fz.model.pre.scale, 43 * sizeof(double)) == 0 &&
          memcmp(e.model.pre.fill, fz.model.pre.fill, 43 * sizeof(double)) == 0, "the frozen preprocessing differs");
    ml2_experiment_free(&e);
    ml2_data_free_all(parts);

    /* deterministic */
    CHECK(s5_freeze_fit(&g_rows, &g_pipeline, &again, error, sizeof error) == 0 && memcmp(&again.model.regression, &fz.model.regression, sizeof fz.model.regression) == 0, "the fit is deterministic");

    /* rows after 2020 are refused: the frozen fit uses seasons up to 2020 only */
    S4Rows copy;
    S5Freeze late;
    double w[S4_WIDE];

    copy_rows(&copy, &g_rows);
    memcpy(w, g_rows.x, sizeof w);
    s4_rows_append(&copy, w, 1, 2021, 99999);
    error[0] = '\0';
    CHECK(s5_freeze_fit(&copy, &g_pipeline, &late, error, sizeof error) == -1 && strstr(error, "2020") != NULL, "a row of 2021 must be refused: %s", error);
    s4_rows_free(&copy);

    /* A 2019-only selection ignores 2020; this deterministic perturbation must change the selected lambda. */
    copy_rows(&copy, &g_rows);
    scramble(&copy, 2020, 2020);
    memset(&late, 0, sizeof late);
    error[0] = '\0';
    CHECK(s5_freeze_fit(&copy, &g_pipeline, &late, error, sizeof error) == 0 && late.lambda != fz.lambda,
          "the 2020 validation labels do not influence lambda selection: %s", error);
    s4_rows_free(&copy);

    /* labels of the inner validation seasons and of the inner train both matter; nothing else exists to matter */
    copy_rows(&copy, &g_rows);
    scramble(&copy, 2019, 2020);
    CHECK(s5_freeze_fit(&copy, &g_pipeline, &late, error, sizeof error) == 0 && memcmp(&late.model.regression, &fz.model.regression, sizeof fz.model.regression) != 0,
          "the 2019-2020 labels do not influence the frozen model");
    s4_rows_free(&copy);

    copy_rows(&copy, &g_rows);
    scramble(&copy, FIRST_SEASON, 2018);
    CHECK(s5_freeze_fit(&copy, &g_pipeline, &late, error, sizeof error) == 0 && memcmp(&late.model.regression, &fz.model.regression, sizeof fz.model.regression) != 0,
          "the labels up to 2018 do not influence the frozen model");
    s4_rows_free(&copy);

    /* only the first 43 master inputs are used: the SQ columns and the market columns are irrelevant */
    copy_rows(&copy, &g_rows);
    for (size_t i = 0; i < copy.count; i++)
        for (int j = 43; j < S4_WIDE; j++)
            copy.x[i * S4_WIDE + j] = 12345.0;

    CHECK(s5_freeze_fit(&copy, &g_pipeline, &late, error, sizeof error) == 0 && memcmp(&late.model.regression, &fz.model.regression, sizeof fz.model.regression) == 0,
          "inputs 43..51 must not influence the frozen model");
    s4_rows_free(&copy);

    /* every one of the 43 inputs does */
    copy_rows(&copy, &g_rows);
    for (size_t i = 0; i < copy.count; i++)
        copy.x[i * S4_WIDE + 42] = (double)(i % 7);

    CHECK(s5_freeze_fit(&copy, &g_pipeline, &late, error, sizeof error) == 0 && memcmp(&late.model.regression, &fz.model.regression, sizeof fz.model.regression) != 0,
          "input 42 is not used by the frozen model");
    s4_rows_free(&copy);
}

static void fill_scan(S5TestScan *s)
{
    memset(s, 0, sizeof *s);
    s->total[0] = 4;  s->eligible[0] = 1;
    s->total[1] = 2;  s->eligible[1] = 2;
    s->total[4] = 1;  s->eligible[4] = 1;
    s->total[5] = 1;  s->eligible[5] = 1;
    s->beyond_scan = 1;
}

static void test_outputs(void)
{
    if (!g_ready)
        return;

    static S5Freeze fz;
    S5TestScan scan;
    char error[300] = { 0 };
    char model_path[100], manifest_path[100], report_path[100];

    snprintf(model_path, sizeof model_path, "%s_frozen_model.txt", TMP);
    snprintf(manifest_path, sizeof manifest_path, "%s_manifest.txt", TMP);
    snprintf(report_path, sizeof report_path, "%s_preparation_report.md", TMP);
    remove(model_path); remove(manifest_path); remove(report_path);

    CHECK(s5_freeze_fit(&g_rows, &g_pipeline, &fz, error, sizeof error) == 0, "fit: %s", error);
    fill_scan(&scan);

    CHECK(s5_write_outputs(TMP, &fz, &scan, 0.973310, false, error, sizeof error) == 0, "write outputs: %s", error);

    char *model = read_file(model_path), *manifest = read_file(manifest_path), *report = read_file(report_path);
    char *manifest_text = manifest != NULL ? normalized_newlines(manifest) : NULL;
    char *report_text = report != NULL ? normalized_newlines(report) : NULL;
    CHECK(model && manifest && report, "the three files exist");
    CHECK(manifest_text && report_text, "the manifest and report can be normalized for text assertions");

    if (model && manifest && report && manifest_text && report_text)
    {
        unsigned long long h = naive_fnv(model, strlen(model));
        char want[160], fingerprint[17];

        snprintf(fingerprint, sizeof fingerprint, "%016llx", h);
        snprintf(want, sizeof want, "model_fingerprint_fnv1a64=%s\n", fingerprint);
        CHECK(strstr(manifest_text, want) != NULL, "the manifest fingerprint is not the FNV-1a of the model file");
        snprintf(want, sizeof want, "Model fingerprint (FNV-1a 64 of the saved model file): `%s`.", fingerprint);
        CHECK(strstr(report_text, want) != NULL, "the report fingerprint does not match the model file");

        unsigned long long hh = 0;
        CHECK(s5_fingerprint_file(model_path, &hh) == 0 && hh == h, "s5_fingerprint_file");

        CHECK(strstr(manifest_text, "frozen_candidate=C0\n") && strstr(manifest_text, "first_training_season=1992\n") && strstr(manifest_text, "inputs=43\n"), "frozen candidate lines");
        CHECK(strstr(manifest_text, "input=0:h_pts5\n") && strstr(manifest_text, "input=28:gap_pts5\n") && strstr(manifest_text, "input=42:lg_dr760\n") && strstr(manifest_text, "input=43:") == NULL, "input lines");
        CHECK(strstr(manifest_text, "odds_used=no\n") && strstr(manifest_text, "final_evaluation_enabled=no\n") && strstr(manifest_text, "test_labels_accessed=no\n") &&
              strstr(manifest_text, "test_rows_loaded=0\n"), "protection lines");
        CHECK(strstr(manifest_text, "test_season_2021=total:4 eligible:1 excluded:3\n") && strstr(manifest_text, "test_season_2022=total:2 eligible:2 excluded:0\n") &&
              strstr(manifest_text, "test_season_2025=total:1 eligible:1 excluded:0\n") && strstr(manifest_text, "test_season_2026") == NULL, "per-season counts");
        CHECK(strstr(manifest_text, "test_scored_total=7\n") && strstr(manifest_text, "test_scored_eligible=4\n") && strstr(manifest_text, "test_out_of_scope_rows=2\n"), "totals");
        CHECK(strstr(manifest_text, "fit_protocol=inner train 1992..2018, lambda on 2019-2020, refit on 1992..2020 once\n"), "fit protocol line");
        CHECK(strstr(manifest_text, "stage3_anchor_log_loss=0.973310\n"), "anchor line");

        char lambda_line[80];
        snprintf(lambda_line, sizeof lambda_line, "lambda=%.17g\n", fz.lambda);
        CHECK(strstr(manifest_text, lambda_line) != NULL, "lambda line");

        CHECK(strstr(report_text, "DISABLED") && strstr(report_text, "Test rows loaded: 0") && strstr(report_text, "never read"), "report states the protections");
        CHECK(strstr(report_text, "2020-21") != NULL, "the report mentions the 2020-21 risk");
        CHECK(!has_nonfinite(manifest_text) && !has_nonfinite(report_text) && !has_nonfinite(model), "no nan or inf in the outputs");

        /* the saved model can be loaded back and is the frozen model */
        Ml2Model loaded;
        CHECK(ml2_model_load(model_path, &loaded, error, sizeof error) == 0, "load back: %s", error);
        CHECK(loaded.set.count == 43 && loaded.lambda == fz.lambda && memcmp(loaded.regression.w, fz.model.regression.w, sizeof loaded.regression.w) == 0, "loaded model equals the frozen model");
        CHECK(strstr(model, "label stage5-C0-frozen") != NULL && strstr(model, "trained_on train+validation") != NULL && strstr(model, "seasons 1996 2020") != NULL, "model header");

        /* refreezing is refused unless asked, and then reproduces the same files */
        CHECK(s5_write_outputs(TMP, &fz, &scan, 0.973310, false, error, sizeof error) == -1 && strstr(error, "already exists") != NULL, "an existing frozen model is not replaced: %s", error);
        char *again = read_file(manifest_path);
        CHECK(again && strcmp(again, manifest) == 0, "a refused write leaves the manifest untouched");
        free(again);
        CHECK(s5_write_outputs(TMP, &fz, &scan, 0.973310, true, error, sizeof error) == 0, "explicit refreeze: %s", error);
        again = read_file(manifest_path);
        CHECK(again && strcmp(again, manifest) == 0, "a second write is byte-identical");
        free(again);
    }

    free(model); free(manifest); free(report); free(manifest_text); free(report_text);
    remove(model_path); remove(manifest_path); remove(report_path);

    /* the protocol printout */
    const char *path = TMP "_protocol.txt";
    FILE *f = fopen(path, "w");
    CHECK(f != NULL, "protocol file");

    if (f != NULL)
    {
        s5_print_protocol(f);
        fclose(f);
        char *p = read_file(path);
        CHECK(p && strstr(p, "DISABLED") && strstr(p, "2021..2025") && strstr(p, "never refitted") && strstr(p, "1992..2018") && strstr(p, "1992..2020") &&
              strstr(p, "S5_FINAL_ENABLED = 0") && strstr(p, S5_APPROVAL_TOKEN), "protocol text");
        CHECK(p && !has_nonfinite(p), "protocol has no nan or inf");
        free(p);
        remove(path);
    }
}

static void test_manifest_lambda_precision(void)
{
    S5Freeze freeze = { 0 };
    S5TestScan scan = { 0 };
    char manifest[4096], expected[80];
    FILE *f = tmpfile();

    CHECK(f != NULL, "temporary manifest stream");

    if (f == NULL)
        return;

    freeze.lambda = 0.0123456789012345;
    s5_write_manifest(f, &freeze, &scan, 0, S5_ANCHOR_LOG_LOSS);

    bool readable = fflush(f) == 0 && fseek(f, 0, SEEK_SET) == 0;
    CHECK(readable, "manifest stream can be read back");

    if (readable)
    {
        size_t length = fread(manifest, 1, sizeof manifest - 1, f);
        manifest[length] = '\0';
        snprintf(expected, sizeof expected, "lambda=%.17g", freeze.lambda);
        CHECK(strstr(manifest, expected) != NULL, "manifest loses lambda precision: expected %s", expected);
    }

    fclose(f);
}

static void test_gate(void)
{
    const char *approval = TMP "_approval.txt", *lock = TMP "_lock";
    char error[300];
    FILE *f;

    remove(approval);
    remove(lock);

    /* the real gate is closed, whatever files exist */
    f = fopen(approval, "w");
    fprintf(f, "%s\n", S5_APPROVAL_TOKEN);
    fclose(f);
    error[0] = '\0';
    CHECK(s5_final_gate(approval, lock, error, sizeof error) == -1 && strstr(error, "disabled") != NULL, "the real gate must be closed in Stage 5: %s", error);

    /* the logic behind it */
    error[0] = '\0';
    CHECK(s5_final_gate_check(false, approval, lock, error, sizeof error) == -1 && strstr(error, "disabled") != NULL, "disabled is refused even with approval");

    CHECK(s5_final_gate_check(true, approval, lock, error, sizeof error) == 0, "enabled, approved, no lock: open (%s)", error);

    remove(approval);
    error[0] = '\0';
    CHECK(s5_final_gate_check(true, approval, lock, error, sizeof error) == -1 && strstr(error, "approval") != NULL, "no approval file is refused: %s", error);

    f = fopen(approval, "w");
    fprintf(f, "I approve\nplease run it\n");
    fclose(f);
    error[0] = '\0';
    CHECK(s5_final_gate_check(true, approval, lock, error, sizeof error) == -1, "a wrong approval text is refused");

    f = fopen(approval, "w");
    fprintf(f, "note\r\n%s\r\nnote\n", S5_APPROVAL_TOKEN);
    fclose(f);
    CHECK(s5_final_gate_check(true, approval, lock, error, sizeof error) == 0, "the approval line may be anywhere and may end in CRLF");

    f = fopen(approval, "w");
    fprintf(f, "%s extra\n", S5_APPROVAL_TOKEN);
    fclose(f);
    CHECK(s5_final_gate_check(true, approval, lock, error, sizeof error) == -1, "the approval line must be exact");

    f = fopen(approval, "w");
    fprintf(f, "%s\n", S5_APPROVAL_TOKEN);
    fclose(f);

    CHECK(s5_lock_create(lock, error, sizeof error) == 0, "create the lock: %s", error);
    error[0] = '\0';
    CHECK(s5_lock_create(lock, error, sizeof error) == -1 && strstr(error, "already exists") != NULL, "a second lock is refused: %s", error);
    error[0] = '\0';
    CHECK(s5_final_gate_check(true, approval, lock, error, sizeof error) == -1 && strstr(error, "lock") != NULL, "an existing lock closes the gate: %s", error);

    remove(lock);
    remove(approval);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    setvbuf(stdout, NULL, _IONBF, 0);

    setup();

    run_test("frozen C0 configuration", test_frozen_config);
    run_test("Stage 4 decision file check", test_decision_file);
    run_test("test-split eligibility scan reads no labels or features", test_scan);
    run_test("frozen fit: seasons <= 2020 only, equals the nested procedure", test_freeze_fit);
    run_test("output files, fingerprint, refreeze protection, protocol text", test_outputs);
    run_test("manifest preserves nonzero lambda precision", test_manifest_lambda_precision);
    run_test("the final-evaluation gate is closed", test_gate);

    s4_rows_free(&g_rows);
    ml2_data_free_all(g_test_like);
    return test_summary();
}
