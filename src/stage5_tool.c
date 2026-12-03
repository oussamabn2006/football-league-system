/*
 * stage5_tool: Stage 5 preparation of the final test evaluation (the evaluation itself is DISABLED).
 *
 *   stage5_tool --print-protocol
 *   stage5_tool --verify-only [FEATURES_CSV [STAGE4_DECISION [OUT_PREFIX]]]
 *   stage5_tool --prepare [--refreeze] [FEATURES_CSV [STAGE4_DECISION [OUT_PREFIX]]]
 *   stage5_tool --final            (always refuses in this build)
 *
 * Defaults: data/features_v2.csv  data/stage4_decision.txt  data/stage5
 *
 * --verify-only checks the frozen configuration, the Stage 4 decision file and the test-split
 *   eligibility counts (season, h_n5, a_n5 only). Nothing is fitted or written.
 * --prepare additionally loads the train and validation rows (the loader skips every test row before
 *   its result letter or any feature value is parsed), checks the Stage 3 anchor, fits the frozen
 *   model from seasons <= 2020, and writes OUT_PREFIX_frozen_model.txt, _manifest.txt and
 *   _preparation_report.md. It never replaces an existing frozen model unless --refreeze is given.
 *
 * The odds are not read. No test label is read. No option evaluates the test split.
 */
#include "stage5.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int usage(const char *program)
{
    fprintf(stderr, "Usage: %s --print-protocol\n       %s --verify-only [features.csv [stage4_decision.txt [out_prefix]]]\n"
                    "       %s --prepare [--refreeze] [features.csv [stage4_decision.txt [out_prefix]]]\n       %s --final\n", program, program, program, program);
    return 2;
}

static void print_scan(const S5TestScan *scan)
{
    printf("Test-split eligibility (season, h_n5, a_n5 only; no labels, no feature values):\n");

    for (int s = 0; s <= S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON; s++)
        printf("  %d: %zu matches, %zu scorable, %zu excluded for short history\n", S5_TEST_FIRST_SEASON + s, scan->total[s], scan->eligible[s], scan->total[s] - scan->eligible[s]);

    printf("  total %d-%d: %zu matches, %zu scorable; rows of later seasons (never scored): %zu\n", S5_TEST_FIRST_SEASON, S5_TEST_LAST_SEASON,
           s5_scan_scored_total(scan), s5_scan_scored_eligible(scan), s5_scan_out_of_scope(scan));
}

int main(int argc, char **argv)
{
    enum { MODE_NONE, MODE_PROTOCOL, MODE_VERIFY, MODE_PREPARE, MODE_FINAL } mode = MODE_NONE;
    bool refreeze = false;
    int next = 1;
    char error[512] = { 0 };

    if (argc < 2)
        return usage(argv[0]);

    if (strcmp(argv[1], "--print-protocol") == 0 && argc == 2)
        mode = MODE_PROTOCOL;
    else if (strcmp(argv[1], "--verify-only") == 0)
        mode = MODE_VERIFY;
    else if (strcmp(argv[1], "--prepare") == 0)
        mode = MODE_PREPARE;
    else if (strcmp(argv[1], "--final") == 0 && argc == 2)
        mode = MODE_FINAL;
    else
        return usage(argv[0]);

    next = 2;

    if (mode == MODE_PROTOCOL)
    {
        s5_print_protocol(stdout);
        return 0;
    }

    if (mode == MODE_FINAL)
    {
        if (s5_final_gate("data/stage5_final_approval.txt", "data/stage5_final.lock", error, sizeof error) != 0)
        {
            fprintf(stderr, "Final evaluation refused: %s\n", error);
            return 3;
        }

        /* unreachable in this build: there is no evaluation code behind the gate */
        fprintf(stderr, "Internal error: the gate opened but no final evaluation is implemented.\n");
        return 3;
    }

    if (mode == MODE_PREPARE && next < argc && strcmp(argv[next], "--refreeze") == 0)
    {
        refreeze = true;
        next++;
    }

    if (argc - next > 3 || (next < argc && argv[next][0] == '-'))
        return usage(argv[0]);

    const char *features = argc > next ? argv[next] : "data/features_v2.csv";
    const char *decision = argc > next + 1 ? argv[next + 1] : "data/stage4_decision.txt";
    const char *prefix = argc > next + 2 ? argv[next + 2] : "data/stage5";
    time_t start = time(NULL);
    S5TestScan scan;

    if (s5_verify_frozen(error, sizeof error) != 0)
    {
        fprintf(stderr, "Frozen configuration check failed: %s\n", error);
        return 1;
    }

    printf("Frozen configuration: C0, %d odds-free inputs 0..%d, first training season %d: OK\n", S5_FROZEN_INPUTS, S5_FROZEN_INPUTS - 1, S5_FROZEN_FIRST_SEASON);

    if (s5_verify_decision_file(decision, error, sizeof error) != 0)
    {
        fprintf(stderr, "Stage 4 decision check failed: %s\n", error);
        return 1;
    }

    printf("Stage 4 decision file %s: C0, test_split_evaluated=no: OK\n", decision);

    if (s5_scan_test_eligibility(features, &scan, error, sizeof error) != 0)
    {
        fprintf(stderr, "Eligibility scan failed: %s\n", error);
        return 1;
    }

    print_scan(&scan);

    if (mode == MODE_VERIFY)
    {
        printf("Verify-only: nothing fitted, nothing written. Final evaluation: DISABLED.\n");
        return 0;
    }

    Ml2Data parts[SPLIT_COUNT] = { 0 };
    Ml2LoadReport load = { 0 };
    Ml2LoadOptions load_options = ml2_default_load_options();      /* load_test is false */
    S4Rows rows = { 0 };
    static S5Freeze freeze;
    double anchor, anchor_lambda = 0.0;
    int code = 1;

    if (ml2_load(features, NULL, &load_options, parts, &load, error, sizeof error) != 0)      /* market path NULL: no odds */
    {
        fprintf(stderr, "Cannot load the data: %s\n", error);
        return 1;
    }

    printf("Loaded %zu usable rows; %zu test-season rows skipped without parsing result or features; test rows in memory: %zu\n",
           load.usable, load.skipped_test_rows, parts[SPLIT_TEST].count);

    if (parts[SPLIT_TEST].count != 0)
    {
        fprintf(stderr, "Test rows are in memory. Stopping.\n");
        goto done;
    }

    if (load.skipped_test_rows != scan.test_rows)
    {
        fprintf(stderr, "The loader skipped %zu test rows but the eligibility scan counted %zu. Stopping.\n", load.skipped_test_rows, scan.test_rows);
        goto done;
    }

    if (s4_rows_from_ml2(&rows, parts, error, sizeof error) != 0)
    {
        fprintf(stderr, "%s\n", error);
        goto done;
    }

    anchor = s4_stage3_anchor(&rows, &anchor_lambda, error, sizeof error);

    if (anchor < 0.0)
    {
        fprintf(stderr, "%s\n", error);
        goto done;
    }

    printf("Anchor (C0 train <=2015, validation 2016-2020): log loss %.6f, lambda %g, recorded %.6f: %s\n", anchor, anchor_lambda, S5_ANCHOR_LOG_LOSS,
           fabs(anchor - S5_ANCHOR_LOG_LOSS) < S5_ANCHOR_TOLERANCE ? "PASS" : "FAIL");

    if (!(fabs(anchor - S5_ANCHOR_LOG_LOSS) < S5_ANCHOR_TOLERANCE))
    {
        fprintf(stderr, "The anchor does not reproduce the recorded value; stopping before the frozen fit.\n");
        goto done;
    }

    if (s5_freeze_fit(&rows, NULL, &freeze, error, sizeof error) != 0)
    {
        fprintf(stderr, "%s\n", error);
        goto done;
    }

    printf("Frozen fit: inner train 1992-%d (%zu), lambda on %d-%d (%zu) -> lambda %g, inner validation log loss %.6f; refit on %zu matches up to %d\n",
           freeze.inner_last_season, freeze.inner_train_rows, freeze.val_first_season, freeze.val_last_season, freeze.inner_val_rows, freeze.lambda,
           freeze.inner_val_log_loss, freeze.final_rows, freeze.val_last_season);

    if (s5_write_outputs(prefix, &freeze, &scan, anchor, refreeze, error, sizeof error) != 0)
    {
        fprintf(stderr, "%s\n", error);
        goto done;
    }

    printf("Written: %s_frozen_model.txt, %s_manifest.txt, %s_preparation_report.md\n", prefix, prefix, prefix);
    printf("Final evaluation: DISABLED. Runtime: %ld s. Test rows loaded: %zu.\n", (long)(time(NULL) - start), parts[SPLIT_TEST].count);
    code = 0;

done:
    s4_rows_free(&rows);
    ml2_data_free_all(parts);
    return code;
}
