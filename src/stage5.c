#include "stage5.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "csv_reader.h"
#include "feature_builder.h"
#include "feature_builder_v2.h"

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
/* frozen configuration                                               */
/* ------------------------------------------------------------------ */

static const char *const FROZEN_NAME[S5_FROZEN_INPUTS] = {
    "h_pts5", "a_pts5", "h_gf5", "a_gf5", "h_ga5", "a_ga5", "h_gd5", "a_gd5",
    "h_home_n10", "h_home_ppg10", "h_home_gd10", "a_away_n10", "a_away_ppg10", "a_away_gd10",
    "h_rest_days", "a_rest_days", "h2h_n", "h2h_ppg", "h2h_gd",
    "h_home_missing", "a_away_missing", "h2h_missing",
    "h_dr5", "a_dr5", "h_dr10", "a_dr10", "h_home_dr10", "a_away_dr10",
    "gap_pts5", "gap_gd5", "gap_venue_ppg10", "gap_venue_gd10", "gap_ppg20", "gap_gd20",
    "h_gf10", "a_gf10", "h_ga10", "a_ga10", "h_low10", "a_low10",
    "h2h10_n", "h2h10_dr", "lg_dr760"
};

const char *s5_frozen_name(int i)
{
    return i >= 0 && i < S5_FROZEN_INPUTS ? FROZEN_NAME[i] : "";
}

int s5_verify_frozen(char *error, size_t error_size)
{
    const S4Candidate *c0 = s4_candidate(0);
    Ml2FeatureSet set;

    if (c0 == NULL || strcmp(c0->id, "C0") != 0)
    {
        set_error(error, error_size, "Stage 4 candidate 0 is not C0.");
        return -1;
    }

    if (c0->count != S5_FROZEN_INPUTS || c0->first_season != S5_FROZEN_FIRST_SEASON)
    {
        set_error(error, error_size, "C0 has %d inputs from season %d; the frozen model has %d inputs from %d.", c0->count, c0->first_season,
                  S5_FROZEN_INPUTS, S5_FROZEN_FIRST_SEASON);
        return -1;
    }

    if (ml2_feature_set_from_groups(ML2_MASK_ODDS_FREE, &set) != 0 || set.count != S5_FROZEN_INPUTS || ml2_feature_set_uses_odds(&set))
    {
        set_error(error, error_size, "The ML2 odds-free set is not the 43 odds-free inputs.");
        return -1;
    }

    for (int j = 0; j < S5_FROZEN_INPUTS; j++)
    {
        if (c0->input[j] != j || set.input[j] != j)
        {
            set_error(error, error_size, "Frozen input %d is mapped to %d (C0) / %d (ML2 odds-free set).", j, c0->input[j], set.input[j]);
            return -1;
        }

        if (strcmp(ml2_input_name(j), FROZEN_NAME[j]) != 0)
        {
            set_error(error, error_size, "Frozen input %d is named '%s' by ml2_input_name, expected '%s'.", j, ml2_input_name(j), FROZEN_NAME[j]);
            return -1;
        }
    }

    return 0;
}

enum { D_CAND = 1, D_FIRST = 2, D_COUNT = 4, D_PRIMARY = 8, D_TEST = 16 };

int s5_verify_decision_file(const char *path, char *error, size_t error_size)
{
    FILE *f = fopen(path, "r");
    char line[512];
    unsigned seen = 0;
    int inputs = 0;

    if (f == NULL)
    {
        set_error(error, error_size, "Cannot open %s (run the Stage 4 tool first).", path);
        return -1;
    }

    while (fgets(line, sizeof line, f) != NULL)
    {
        size_t n = strlen(line);

        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';

        if (strcmp(line, "candidate=C0") == 0)
            seen |= D_CAND;
        else if (strncmp(line, "candidate=", 10) == 0)
        {
            set_error(error, error_size, "%s names '%s', not C0.", path, line + 10);
            fclose(f);
            return -1;
        }
        else if (strcmp(line, "first_training_season=1992") == 0)
            seen |= D_FIRST;
        else if (strcmp(line, "inputs=43") == 0)
            seen |= D_COUNT;
        else if (strcmp(line, "primary_only=no") == 0)
            seen |= D_PRIMARY;
        else if (strcmp(line, "test_split_evaluated=no") == 0)
            seen |= D_TEST;
        else if (strncmp(line, "input=", 6) == 0)
        {
            int index = -1;
            char name[80] = { 0 };

            if (sscanf(line + 6, "%d:%79s", &index, name) != 2 || index != inputs || inputs >= S5_FROZEN_INPUTS || strcmp(name, FROZEN_NAME[index]) != 0)
            {
                set_error(error, error_size, "%s: input line '%s' is not frozen input %d (%s).", path, line, inputs, s5_frozen_name(inputs));
                fclose(f);
                return -1;
            }

            inputs++;
        }
        else if (strncmp(line, "test_split_evaluated=", 21) == 0 || strncmp(line, "first_training_season=", 22) == 0 ||
                 strncmp(line, "inputs=", 7) == 0 || strncmp(line, "primary_only=", 13) == 0)
        {
            set_error(error, error_size, "%s: unexpected value in '%s'.", path, line);
            fclose(f);
            return -1;
        }
    }

    fclose(f);

    if (seen != (D_CAND | D_FIRST | D_COUNT | D_PRIMARY | D_TEST) || inputs != S5_FROZEN_INPUTS)
    {
        set_error(error, error_size, "%s is incomplete (flags %u, %d of %d input lines).", path, seen, inputs, S5_FROZEN_INPUTS);
        return -1;
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/* test-split eligibility: season, h_n5, a_n5 only                    */
/* ------------------------------------------------------------------ */

int s5_scan_test_eligibility(const char *features_path, S5TestScan *scan, char *error, size_t error_size)
{
    const char *names[3] = { feature2_column_name(FC_SEASON), feature2_column_name(FC_H_N5), feature2_column_name(FC_A_N5) };
    int col[3];
    CsvReader *reader;
    int status;

    memset(scan, 0, sizeof *scan);
    reader = csv_open(features_path, error, error_size);

    if (reader == NULL)
        return -1;

    if (csv_require_columns(reader, names, col, 3, error, error_size) != 0)
    {
        csv_close(reader);
        return -1;
    }

    while ((status = csv_next(reader, error, error_size)) == 1)
    {
        int season, h_n5, a_n5;

        scan->rows_scanned++;

        /* the only three cells that are ever read: no result letter, no feature value */
        if (!csv_parse_int(csv_get(reader, col[0]), &season) || !csv_parse_int(csv_get(reader, col[1]), &h_n5) ||
            !csv_parse_int(csv_get(reader, col[2]), &a_n5))
        {
            set_error(error, error_size, "line %zu: bad season or history count", csv_line_number(reader));
            csv_close(reader);
            return -1;
        }

        if (feature_split_of(season) != SPLIT_TEST)
        {
            scan->nontest_rows++;
            continue;
        }

        scan->test_rows++;

        if (season - S5_TEST_FIRST_SEASON >= S5_SCAN_SEASONS)
        {
            scan->beyond_scan++;
            continue;
        }

        scan->total[season - S5_TEST_FIRST_SEASON]++;

        if (h_n5 >= FEATURE_MIN_HISTORY && a_n5 >= FEATURE_MIN_HISTORY)
            scan->eligible[season - S5_TEST_FIRST_SEASON]++;
    }

    csv_close(reader);
    return status == 0 ? 0 : -1;
}

static size_t sum_range(const size_t *v, int first, int last)
{
    size_t n = 0;

    for (int i = first; i <= last; i++)
        n += v[i];

    return n;
}

size_t s5_scan_scored_total(const S5TestScan *scan)
{
    return sum_range(scan->total, 0, S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON);
}

size_t s5_scan_scored_eligible(const S5TestScan *scan)
{
    return sum_range(scan->eligible, 0, S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON);
}

size_t s5_scan_out_of_scope(const S5TestScan *scan)
{
    return sum_range(scan->total, S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON + 1, S5_SCAN_SEASONS - 1) + scan->beyond_scan;
}

/* ------------------------------------------------------------------ */
/* the frozen fit                                                     */
/* ------------------------------------------------------------------ */

/* The frozen inputs 0..42 of the master rows of seasons lo..hi, in the first 43 slots of ML2 rows (the Stage 4 packing of C0). */
static int pack_frozen(Ml2Data *to, const S4Rows *rows, int lo, int hi)
{
    for (size_t i = 0; i < rows->count; i++)
    {
        double wide[ML2_WIDE];

        if (rows->season[i] < lo || rows->season[i] > hi)
            continue;

        for (int j = 0; j < ML2_WIDE; j++)
            wide[j] = j < S5_FROZEN_INPUTS ? rows->x[i * S4_WIDE + (size_t)j] : NAN;

        if (ml2_data_append(to, wide, rows->y[i], rows->season[i], rows->day[i], false) != 0)
            return -1;
    }

    return 0;
}

int s5_freeze_fit(const S4Rows *rows, const Ml2PipelineOptions *pipeline, S5Freeze *out, char *error, size_t error_size)
{
    S4Fold fold;
    Ml2Data parts[SPLIT_COUNT];
    Ml2FeatureSet set;
    Ml2PipelineOptions options = pipeline != NULL ? *pipeline : ml2_default_pipeline_options();
    Ml2Experiment e;
    char message[300];
    double placeholder[ML2_WIDE];
    int rc = -1;

    memset(out, 0, sizeof *out);
    memset(parts, 0, sizeof parts);
    memset(&e, 0, sizeof e);

    for (size_t i = 0; i < rows->count; i++)
        if (rows->season[i] > S4_LAST_ALLOWED_SEASON)
        {
            set_error(error, error_size, "Row %zu has season %d: the frozen fit uses seasons up to %d only.", i, rows->season[i], S4_LAST_ALLOWED_SEASON);
            return -1;
        }

    /* the Stage 4 fold geometry for the first test season: inner train ..2018, lambda on 2019-2020 */
    if (s4_fold(S5_TEST_FIRST_SEASON, S5_FROZEN_FIRST_SEASON, &fold) != 0 || fold.val_last != S4_LAST_ALLOWED_SEASON)
    {
        set_error(error, error_size, "Unexpected fold geometry for the frozen fit.");
        return -1;
    }

    if (pack_frozen(&parts[SPLIT_TRAIN], rows, fold.inner_first, fold.inner_last) != 0 ||
        pack_frozen(&parts[SPLIT_VALIDATION], rows, fold.val_first, fold.val_last) != 0)
    {
        set_error(error, error_size, "Out of memory.");
        goto done;
    }

    if (parts[SPLIT_TRAIN].count == 0 || parts[SPLIT_VALIDATION].count == 0)
    {
        set_error(error, error_size, "Empty frozen-fit part (train %zu, validation %zu).", parts[SPLIT_TRAIN].count, parts[SPLIT_VALIDATION].count);
        goto done;
    }

    /*
     * the pipeline's final mode is the tested path that selects lambda on the validation rows and refits on
     * train + validation, but it also wants a "test" part. That slot receives ONE copy of the last 2020 validation
     * row, a row the model is trained on anyway; its score is never read or reported. No row of the real test
     * split exists in memory.
     */
    memcpy(placeholder, parts[SPLIT_VALIDATION].x + (parts[SPLIT_VALIDATION].count - 1) * ML2_WIDE, sizeof placeholder);

    if (ml2_data_append(&parts[SPLIT_TEST], placeholder, parts[SPLIT_VALIDATION].y[parts[SPLIT_VALIDATION].count - 1],
                        fold.val_last, parts[SPLIT_VALIDATION].day[parts[SPLIT_VALIDATION].count - 1], false) != 0)
    {
        set_error(error, error_size, "Out of memory.");
        goto done;
    }

    memset(&set, 0, sizeof set);
    set.count = S5_FROZEN_INPUTS;
    for (int j = 0; j < S5_FROZEN_INPUTS; j++)
        set.input[j] = j;

    options.selection_last_season = fold.val_last;          /* both inner validation seasons select lambda */

    if (ml2_run_experiment(parts, &set, true, &options, &e, message, sizeof message) != 0)
    {
        set_error(error, error_size, "Frozen fit: %s", message);
        goto done;
    }

    if (!e.test_evaluated || e.test_rows != 1 || strcmp(e.model.trained_on, "train+validation") != 0 || e.model.last_season != fold.val_last)
    {
        set_error(error, error_size, "The pipeline did not return a model refitted on seasons up to %d.", fold.val_last);
        goto done;
    }

    out->model = e.model;
    snprintf(out->model.label, sizeof out->model.label, "stage5-C0-frozen");
    out->lambda = e.model.lambda;
    out->grid_count = e.grid_count;

    for (size_t g = 0; g < e.grid_count && g < ML2_MAX_GRID; g++)
    {
        out->grid_lambda[g] = e.grid[g].lambda;
        out->grid_selection_log_loss[g] = e.grid[g].selection_log_loss;
    }

    out->inner_val_log_loss = e.grid[e.chosen].selection_log_loss;
    out->inner_train_rows = parts[SPLIT_TRAIN].count;
    out->inner_val_rows = parts[SPLIT_VALIDATION].count;
    out->final_rows = parts[SPLIT_TRAIN].count + parts[SPLIT_VALIDATION].count;
    out->inner_last_season = fold.inner_last;
    out->val_first_season = fold.val_first;
    out->val_last_season = fold.val_last;
    rc = 0;

done:
    ml2_experiment_free(&e);
    ml2_data_free_all(parts);
    return rc;
}

/* ------------------------------------------------------------------ */
/* outputs                                                            */
/* ------------------------------------------------------------------ */

int s5_fingerprint_file(const char *path, unsigned long long *hash)
{
    FILE *f = fopen(path, "rb");
    unsigned long long h = 14695981039346656037ULL;
    int c;

    if (f == NULL)
        return -1;

    while ((c = fgetc(f)) != EOF)
    {
        h ^= (unsigned char)c;
        h *= 1099511628211ULL;
    }

    fclose(f);
    *hash = h;
    return 0;
}

void s5_print_protocol(FILE *out)
{
    fprintf(out, "Stage 5 protocol (frozen C0; the final evaluation is DISABLED in this build)\n\n");
    fprintf(out, "Frozen model: multinomial logistic regression, the 43 odds-free inputs 0..42 of Stage 4 candidate C0, training from season %d. No odds, no market input.\n", S5_FROZEN_FIRST_SEASON);
    fprintf(out, "Fit (once, seasons <= 2020 only): inner train 1992..2018, lambda = argmin log loss on the seasons 2019-2020 over the grid 0, 1e-4, 1e-3, 1e-2, 1e-1, 1 (ties: the smaller lambda);\n");
    fprintf(out, "  preprocessing (imputation means, standardisation) and the model are then refitted on 1992..2020 with that lambda. No test row or label takes part.\n");
    fprintf(out, "Scoring: that single frozen model scores every test match of seasons %d..%d (season start years). It is never refitted on test labels, even between test seasons.\n", S5_TEST_FIRST_SEASON, S5_TEST_LAST_SEASON);
    fprintf(out, "Rows: a test match is scored only if both teams have at least %d previous matches (the training rule); excluded matches are counted and reported by season. Seasons after %d are never scored.\n", FEATURE_MIN_HISTORY, S5_TEST_LAST_SEASON);
    fprintf(out, "Metrics (final run only): log loss, Brier, accuracy, macro-F1, per-class precision/recall/F1, confusion matrix, draw AUC, calibration, class counts; a fixed %.1f%% draw quota as a secondary report.\n", S4_QUOTA * 100.0);
    fprintf(out, "Single use: the final run needs the approval file (line \"%s\"), refuses if the lock file exists, creates the lock before scoring, and scores only the frozen model file whose fingerprint is in the manifest.\n", S5_APPROVAL_TOKEN);
    fprintf(out, "Status: S5_FINAL_ENABLED = %d. This build contains no code that loads test rows or labels.\n", S5_FINAL_ENABLED);
}

static void put_input_lines(FILE *out)
{
    for (int j = 0; j < S5_FROZEN_INPUTS; j++)
        fprintf(out, "input=%d:%s\n", j, FROZEN_NAME[j]);
}

void s5_write_manifest(FILE *out, const S5Freeze *freeze, const S5TestScan *scan, unsigned long long model_fingerprint, double anchor)
{
    fprintf(out, "stage5_manifest\n");
    fprintf(out, "frozen_candidate=C0\n");
    fprintf(out, "first_training_season=%d\n", S5_FROZEN_FIRST_SEASON);
    fprintf(out, "inputs=%d\n", S5_FROZEN_INPUTS);
    put_input_lines(out);
    fprintf(out, "odds_used=no\n");
    fprintf(out, "final_evaluation_enabled=%s\n", S5_FINAL_ENABLED ? "yes" : "no");
    fprintf(out, "test_labels_accessed=no\n");
    fprintf(out, "test_rows_loaded=0\n");
    fprintf(out, "fit_protocol=inner train 1992..%d, lambda on %d-%d, refit on 1992..%d once\n", freeze->inner_last_season, freeze->val_first_season,
            freeze->val_last_season, freeze->val_last_season);
    fprintf(out, "lambda_grid=0,1e-4,1e-3,1e-2,1e-1,1\n");
    fprintf(out, "lambda=%.17g\n", freeze->lambda);
    fprintf(out, "inner_validation_log_loss=%.6f\n", freeze->inner_val_log_loss);
    fprintf(out, "inner_train_rows=%zu\n", freeze->inner_train_rows);
    fprintf(out, "inner_validation_rows=%zu\n", freeze->inner_val_rows);
    fprintf(out, "final_fit_rows=%zu\n", freeze->final_rows);
    fprintf(out, "stage3_anchor_log_loss=%.6f\n", anchor);
    fprintf(out, "model_fingerprint_fnv1a64=%016llx\n", model_fingerprint);
    fprintf(out, "test_seasons=%d-%d\n", S5_TEST_FIRST_SEASON, S5_TEST_LAST_SEASON);

    for (int s = 0; s <= S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON; s++)
        fprintf(out, "test_season_%d=total:%zu eligible:%zu excluded:%zu\n", S5_TEST_FIRST_SEASON + s, scan->total[s], scan->eligible[s], scan->total[s] - scan->eligible[s]);

    fprintf(out, "test_scored_total=%zu\n", s5_scan_scored_total(scan));
    fprintf(out, "test_scored_eligible=%zu\n", s5_scan_scored_eligible(scan));
    fprintf(out, "test_out_of_scope_rows=%zu\n", s5_scan_out_of_scope(scan));
}

void s5_write_report(FILE *out, const S5Freeze *freeze, const S5TestScan *scan, unsigned long long model_fingerprint, double anchor)
{
    fprintf(out, "# Stage 5 - frozen C0 model and final-evaluation preparation\n\n");
    fprintf(out, "## Status\n\n- Final evaluation: **%s** (compile-time switch S5_FINAL_ENABLED = %d). Test rows loaded: 0. Test result letters and test feature values were never read.\n",
            S5_FINAL_ENABLED ? "ENABLED" : "DISABLED", S5_FINAL_ENABLED);
    fprintf(out, "- The only test-split information used is, per test row, its season and the two history counts (h_n5, a_n5), to count how many matches can be scored.\n");
    fprintf(out, "- Odds and market inputs: not used and not read.\n\n");

    fprintf(out, "## Frozen configuration\n\n- Stage 4 winner C0: 43 odds-free inputs (indices 0-42), training from season %d, multinomial logistic regression with L2 regularisation.\n", S5_FROZEN_FIRST_SEASON);
    fprintf(out, "- Anchor: C0 in the Stage 3 protocol reproduces validation log loss %.6f (recorded %.6f).\n", anchor, S5_ANCHOR_LOG_LOSS);
    fprintf(out, "- Fit: inner train 1992-%d (%zu matches), lambda chosen on %d-%d (%zu matches), then refit once on 1992-%d (%zu matches).\n", freeze->inner_last_season, freeze->inner_train_rows,
            freeze->val_first_season, freeze->val_last_season, freeze->inner_val_rows, freeze->val_last_season, freeze->final_rows);
    fprintf(out, "- Chosen lambda %g (inner validation log loss %.6f).\n", freeze->lambda, freeze->inner_val_log_loss);
    fprintf(out, "- Model fingerprint (FNV-1a 64 of the saved model file): `%016llx`. The final evaluation may only score this file.\n\n", model_fingerprint);

    fprintf(out, "## Lambda grid (inner train 1992-%d, scored on %d-%d)\n\n| lambda | log loss |\n|--:|--:|\n", freeze->inner_last_season, freeze->val_first_season, freeze->val_last_season);

    for (size_t g = 0; g < freeze->grid_count; g++)
        fprintf(out, "| %g | %.6f |%s\n", freeze->grid_lambda[g], freeze->grid_selection_log_loss[g], freeze->grid_lambda[g] == freeze->lambda ? " chosen" : "");

    fprintf(out, "\nSeasons 2019-2020 include the 2020-21 season played mostly without spectators; the choice of lambda there is a known risk and is not tuned further.\n\n");

    fprintf(out, "## Test matches that can be scored (counted without reading labels or features)\n\n| Season | Matches | Scorable | Excluded (short history) |\n|--:|--:|--:|--:|\n");

    for (int s = 0; s <= S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON; s++)
        fprintf(out, "| %d | %zu | %zu | %zu |\n", S5_TEST_FIRST_SEASON + s, scan->total[s], scan->eligible[s], scan->total[s] - scan->eligible[s]);

    fprintf(out, "| total | %zu | %zu | %zu |\n", s5_scan_scored_total(scan), s5_scan_scored_eligible(scan), s5_scan_scored_total(scan) - s5_scan_scored_eligible(scan));
    fprintf(out, "\nRows of seasons after %d (never scored): %zu.\n", S5_TEST_LAST_SEASON, s5_scan_out_of_scope(scan));
}

static int file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");

    if (f == NULL)
        return 0;

    fclose(f);
    return 1;
}

int s5_write_outputs(const char *prefix, const S5Freeze *freeze, const S5TestScan *scan, double anchor, bool overwrite, char *error, size_t error_size)
{
    char model_path[1024], manifest_path[1024], report_path[1024];
    unsigned long long hash = 0;
    FILE *f;

    if (snprintf(model_path, sizeof model_path, "%s_frozen_model.txt", prefix) >= (int)sizeof model_path ||
        snprintf(manifest_path, sizeof manifest_path, "%s_manifest.txt", prefix) >= (int)sizeof manifest_path ||
        snprintf(report_path, sizeof report_path, "%s_preparation_report.md", prefix) >= (int)sizeof report_path)
    {
        set_error(error, error_size, "The output prefix is too long.");
        return -1;
    }

    if (!overwrite && (file_exists(manifest_path) || file_exists(model_path)))
    {
        set_error(error, error_size, "%s or %s already exists: the frozen model is not silently replaced (use --refreeze, and say why).", manifest_path, model_path);
        return -1;
    }

    if (ml2_model_save(model_path, &freeze->model, error, error_size) != 0)
        return -1;

    if (s5_fingerprint_file(model_path, &hash) != 0)
    {
        set_error(error, error_size, "Cannot read back %s.", model_path);
        return -1;
    }

    f = fopen(manifest_path, "w");
    if (f == NULL)
    {
        set_error(error, error_size, "Cannot create %s.", manifest_path);
        return -1;
    }
    s5_write_manifest(f, freeze, scan, hash, anchor);
    if (fclose(f) != 0)
    {
        set_error(error, error_size, "Cannot write %s.", manifest_path);
        return -1;
    }

    f = fopen(report_path, "w");
    if (f == NULL)
    {
        set_error(error, error_size, "Cannot create %s.", report_path);
        return -1;
    }
    s5_write_report(f, freeze, scan, hash, anchor);
    if (fclose(f) != 0)
    {
        set_error(error, error_size, "Cannot write %s.", report_path);
        return -1;
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/* the gate                                                           */
/* ------------------------------------------------------------------ */

int s5_lock_create(const char *lock_path, char *error, size_t error_size)
{
    FILE *f;

    if (file_exists(lock_path))
    {
        set_error(error, error_size, "The lock file %s already exists: the final evaluation has been started before.", lock_path);
        return -1;
    }

    f = fopen(lock_path, "wb");
    if (f == NULL)
    {
        set_error(error, error_size, "Cannot create the lock file %s.", lock_path);
        return -1;
    }

    fputs("stage5 final evaluation started\n", f);

    if (fclose(f) != 0)
    {
        set_error(error, error_size, "Cannot write the lock file %s.", lock_path);
        return -1;
    }

    return 0;
}

int s5_final_gate_check(bool enabled, const char *approval_path, const char *lock_path, char *error, size_t error_size)
{
    FILE *f;
    char line[256];
    bool approved = false;

    if (!enabled)
    {
        set_error(error, error_size, "The final evaluation is disabled in this build (S5_FINAL_ENABLED = 0). It needs the project owner's explicit approval and a separate implementation step.");
        return -1;
    }

    if (file_exists(lock_path))
    {
        set_error(error, error_size, "The lock file %s exists: the final evaluation was already started and must not be repeated.", lock_path);
        return -1;
    }

    f = fopen(approval_path, "r");
    if (f == NULL)
    {
        set_error(error, error_size, "No approval file %s.", approval_path);
        return -1;
    }

    while (fgets(line, sizeof line, f) != NULL)
    {
        size_t n = strlen(line);

        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';

        if (strcmp(line, S5_APPROVAL_TOKEN) == 0)
            approved = true;
    }

    fclose(f);

    if (!approved)
    {
        set_error(error, error_size, "The approval file %s does not contain the approval line.", approval_path);
        return -1;
    }

    return 0;
}

int s5_final_gate(const char *approval_path, const char *lock_path, char *error, size_t error_size)
{
    return s5_final_gate_check(S5_FINAL_ENABLED != 0, approval_path, lock_path, error, error_size);
}
