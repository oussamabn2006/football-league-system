/*
 * One-shot final evaluation of the frozen model C0 (proposal A + bootstrap intervals).
 *
 *   stage5_final_tool --print-protocol
 *   stage5_final_tool --check [options]     verifies artifacts and the approval, counts matches; reads no labels; no lock
 *   stage5_final_tool --run   [options]     creates the lock, then scores seasons 2021..2025 ONCE
 *
 * options: --features P (data/features_v2.csv) --model-prefix P (data/stage5) --approval P (data/stage5_final_approval.txt)
 *          --lock P (data/stage5_final.lock) --out P (data/stage5_final) --resamples N (10000)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "predictor.h"
#include "stage5_final.h"

static int usage(const char *name)
{
    fprintf(stderr, "Usage: %s --print-protocol | --check [options] | --run [options]\n", name);
    return 2;
}

int main(int argc, char **argv)
{
    const char *features = "data/features_v2.csv", *prefix = "data/stage5", *approval = "data/stage5_final_approval.txt";
    const char *lock = "data/stage5_final.lock", *out_prefix = "data/stage5_final";
    size_t resamples = S5F_DEFAULT_RESAMPLES;
    bool run;
    int i;
    char error[512] = { 0 }, model_path[600], manifest_path[600];
    Predictor predictor;
    S5TestScan scan;

    if (argc < 2)
        return usage(argv[0]);

    if (strcmp(argv[1], "--print-protocol") == 0)
    {
        s5f_print_protocol(stdout);
        return 0;
    }

    if (strcmp(argv[1], "--run") == 0)
        run = true;
    else if (strcmp(argv[1], "--check") == 0)
        run = false;
    else
        return usage(argv[0]);

    for (i = 2; i < argc; i += 2)
    {
        if (i + 1 >= argc)
            return usage(argv[0]);
        if (strcmp(argv[i], "--features") == 0) features = argv[i + 1];
        else if (strcmp(argv[i], "--model-prefix") == 0) prefix = argv[i + 1];
        else if (strcmp(argv[i], "--approval") == 0) approval = argv[i + 1];
        else if (strcmp(argv[i], "--lock") == 0) lock = argv[i + 1];
        else if (strcmp(argv[i], "--out") == 0) out_prefix = argv[i + 1];
        else if (strcmp(argv[i], "--resamples") == 0) resamples = (size_t)strtoul(argv[i + 1], NULL, 10);
        else return usage(argv[0]);
    }

    if (resamples < 100)
    {
        fprintf(stderr, "At least 100 resamples are needed.\n");
        return 2;
    }

    /* the tool's own gate: approval line present and no lock yet (stage5.c's S5_FINAL_ENABLED stays 0) */
    if (s5_final_gate_check(true, approval, lock, error, sizeof error) != 0)
    {
        fprintf(stderr, "Final evaluation refused: %s\n", error);
        return 3;
    }

    if (s5_verify_frozen(error, sizeof error) != 0)
    {
        fprintf(stderr, "Frozen configuration check failed: %s\n", error);
        return 1;
    }

    snprintf(model_path, sizeof model_path, "%s_frozen_model.txt", prefix);
    snprintf(manifest_path, sizeof manifest_path, "%s_manifest.txt", prefix);

    if (predictor_open_files(&predictor, model_path, manifest_path, error, sizeof error) != PRED_OK)
    {
        fprintf(stderr, "Frozen model check failed: %s\n", error);
        return 1;
    }

    if (s5f_check_model(&predictor.model, error, sizeof error) != 0)
    {
        fprintf(stderr, "Frozen model check failed: %s\n", error);
        return 1;
    }

    if (s5_scan_test_eligibility(features, &scan, error, sizeof error) != 0)
    {
        fprintf(stderr, "Eligibility scan failed: %s\n", error);
        return 1;
    }

    printf("Model %s: fingerprint %016llx matches the manifest, trained %d..%d, lambda %g.\n", model_path, predictor.fingerprint,
           predictor.model.first_season, predictor.model.last_season, predictor.model.lambda);
    printf("Seasons %d-%d: %zu matches, %zu scorable, %zu excluded (too little history).\n", S5_TEST_FIRST_SEASON, S5_TEST_LAST_SEASON,
           s5_scan_scored_total(&scan), s5_scan_scored_eligible(&scan), s5_scan_scored_total(&scan) - s5_scan_scored_eligible(&scan));

    if (!run)
    {
        printf("Check passed. Nothing was scored and no lock was created. Run with --run to evaluate ONCE.\n");
        return 0;
    }

    /* one-shot: the lock exists BEFORE any test row is loaded */
    if (s5_lock_create(lock, error, sizeof error) != 0)
    {
        fprintf(stderr, "Final evaluation refused: %s\n", error);
        return 3;
    }

    {
        Ml2Data parts[SPLIT_COUNT];
        Ml2LoadOptions options = ml2_default_load_options();
        Ml2LoadReport report;
        S5FResult result;

        options.load_test = true;
        if (ml2_load(features, NULL, &options, parts, &report, error, sizeof error) != 0)
        {
            fprintf(stderr, "Loading failed (the lock stays): %s\n", error);
            return 1;
        }

        if (s5f_evaluate(&predictor.model, &parts[SPLIT_TRAIN], &parts[SPLIT_VALIDATION], &parts[SPLIT_TEST], &scan, resamples,
                         S5F_BOOTSTRAP_SEED, &result, error, sizeof error) != 0)
        {
            fprintf(stderr, "Evaluation failed (the lock stays): %s\n", error);
            ml2_data_free_all(parts);
            return 1;
        }

        result.model_fingerprint = predictor.fingerprint;
        s5f_write_report(stdout, &result);

        if (s5f_write_outputs(out_prefix, &result, error, sizeof error) != 0)
            fprintf(stderr, "Writing outputs failed: %s (the results above are complete)\n", error);
        else
            printf("\nWritten: %s_results.md, %s_per_season.csv, %s_predictions.csv\n", out_prefix, out_prefix, out_prefix);

        s5f_result_free(&result);
        ml2_data_free_all(parts);
    }

    return 0;
}
