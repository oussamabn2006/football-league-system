/*
 * stage4_tool: Stage 4 rolling-origin comparison of six odds-free candidates (exploratory).
 *
 *   stage4_tool [--primary-only] [FEATURES_CSV [MARKET_CSV [OUT_PREFIX]]]
 *   stage4_tool --print-design
 *
 * Defaults: data/features_v2.csv  (market file argument is accepted for symmetry with
 * ablation_tool and IGNORED: Stage 4 never reads the odds)  data/stage4
 * Writes OUT_PREFIX_report.md, _folds.csv, _pairs.csv, _calibration.csv, _decision.txt.
 *
 * The test split is never loaded and there is no option to change that.
 * No model file is written.
 */
#include "stage4.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

int main(int argc, char **argv)
{
    int first = 1;
    bool primary_only = false;

    if (argc == 2 && strcmp(argv[1], "--print-design") == 0)
    {
        s4_print_design(stdout);
        return 0;
    }

    if (argc > first && strcmp(argv[first], "--primary-only") == 0)
    {
        primary_only = true;
        first++;
    }

    if (argc - first > 3 || (argc > first && argv[first][0] == '-'))
    {
        fprintf(stderr, "Usage: %s [--primary-only] [features.csv [market.csv(ignored) [out_prefix]]]\n       %s --print-design\n", argv[0], argv[0]);
        return 2;
    }

    const char *features = argc > first ? argv[first] : "data/features_v2.csv";
    const char *prefix = argc > first + 2 ? argv[first + 2] : "data/stage4";
    Ml2Data parts[SPLIT_COUNT] = {0};
    Ml2LoadReport load = {0};
    Ml2LoadOptions load_options = ml2_default_load_options();      /* load_test is false */
    S4Options options = s4_default_options();
    S4Rows rows = {0};
    static S4Study study;
    char error[512] = {0};
    time_t start = time(NULL);
    double lambda = 0.0, anchor;
    bool ok;
    int code = 1;

    options.primary_only = primary_only;
    options.progress = stdout;

    /* market_path is NULL: the odds file is not opened */
    if (ml2_load(features, NULL, &load_options, parts, &load, error, sizeof error) != 0)
    {
        fprintf(stderr, "Cannot load the data: %s\n", error);
        return 1;
    }

    printf("Loaded %zu usable rows; %zu test-season rows skipped without parsing result or features (includes rows excluded for short history); test rows in memory: %zu\n",
           load.usable, load.skipped_test_rows, parts[SPLIT_TEST].count);

    if (s4_rows_from_ml2(&rows, parts, error, sizeof error) != 0)
    {
        fprintf(stderr, "%s\n", error);
        goto done;
    }

    /* the Stage 3 anchor, through the same packing path as the candidates */
    anchor = s4_stage3_anchor(&rows, &lambda, error, sizeof error);

    if (anchor < 0.0)
    {
        fprintf(stderr, "%s\n", error);
        goto done;
    }

    ok = fabs(anchor - 0.973310) < 5e-6;
    printf("Anchor (C0 train <=2015, validation 2016-2020: log loss %.6f, lambda %g, recorded Stage 3 value 0.973310): %s\n", anchor, lambda, ok ? "PASS" : "FAIL");

    if (!ok)
    {
        fprintf(stderr, "The anchor does not reproduce the Stage 3 all-43 model; stopping before the study.\n");
        goto done;
    }

    if (s4_run(&rows, &options, &study, error, sizeof error) != 0)
    {
        fprintf(stderr, "Stage 4 failed: %s\n", error);
        goto done;
    }

    if (s4_write_reports(&study, prefix, error, sizeof error) != 0)
    {
        fprintf(stderr, "%s\n", error);
        goto done;
    }

    {
        char path[1100];
        snprintf(path, sizeof path, "%s_report.md", prefix);
        FILE *f = fopen(path, "a");

        if (f != NULL)
        {
            fprintf(f, "\n## Anchor self-check\n\n- C0 in the Stage 3 protocol (train <=2015, validation 2016-2020) gives validation log loss %.6f against the recorded 0.973310: PASS\n"
                       "- Test rows loaded: %zu (test-season rows skipped without parsing result or features: %zu, which includes rows excluded for short history)\n"
                       "- Odds files read: none\n", anchor, parts[SPLIT_TEST].count, load.skipped_test_rows);
            fclose(f);
        }
    }

    printf("Primary pooled matches: %zu. Adopted candidate: %s%s\n", study.primary_rows, s4_candidate(study.adopted)->id,
           primary_only ? " (primary-only run: nothing can be adopted)" : "");
    printf("Reports: %s_report.md, _folds.csv, _pairs.csv, _calibration.csv, _decision.txt\n", prefix);
    printf("Runtime: %ld s. Test rows loaded: %zu.\n", (long)(time(NULL) - start), parts[SPLIT_TEST].count);
    code = 0;

done:
    s4_study_free(&study);
    s4_rows_free(&rows);
    ml2_data_free_all(parts);
    return code;
}
