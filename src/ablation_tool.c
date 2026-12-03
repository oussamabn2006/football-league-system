/*
 * ablation_tool: Stage 3 feature-group ablation (exploratory).
 *
 *   ablation_tool [FEATURES_CSV [MARKET_CSV [OUT_PREFIX]]]
 *   ablation_tool --list-variants
 *
 * Defaults: data/features_v2.csv  data/features_v2_market.csv  data/ablation
 * Writes OUT_PREFIX_report.md, _variants.csv, _pairs.csv, _seasons.csv, _calibration.csv.
 *
 * The test split is never loaded (the loader skips it unread) and there is no
 * option to change that. No model file is written.
 */
#include "ablation.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static void list_variants(void)
{
    for (int id = 1; id <= ABL_VARIANTS; id++)
    {
        const AblVariantDef *v = abl_variant(id);
        Ml2FeatureSet set;

        printf("%2d %-16s", id, v->name);

        if (abl_variant_set(id, &set) != 0)
        {
            printf(" (no fit: normalised implied probabilities ip_h, ip_d, 1-ip_h-ip_d)\n");
            continue;
        }

        printf(" %2d inputs:", set.count);
        for (int i = 0; i < set.count; i++)
            printf(" %s", ml2_input_name(set.input[i]));
        printf("\n");
    }
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--list-variants") == 0)
    {
        list_variants();
        return 0;
    }

    if (argc > 4 || (argc > 1 && argv[1][0] == '-'))
    {
        fprintf(stderr, "Usage: %s [features.csv [market.csv [out_prefix]]]\n       %s --list-variants\n", argv[0], argv[0]);
        return 2;
    }

    const char *features = argc > 1 ? argv[1] : "data/features_v2.csv";
    const char *market = argc > 2 ? argv[2] : "data/features_v2_market.csv";
    const char *prefix = argc > 3 ? argv[3] : "data/ablation";
    Ml2Data parts[SPLIT_COUNT] = {0};
    Ml2LoadReport load = {0};
    Ml2LoadOptions load_options = ml2_default_load_options();   /* load_test is false */
    AblOptions options = abl_default_options();
    static AblStudy study;
    char error[512] = {0};
    time_t start = time(NULL);
    int code = 1;

    options.progress = stdout;

    if (ml2_load(features, market, &load_options, parts, &load, error, sizeof error) != 0)
    {
        fprintf(stderr, "Cannot load the data: %s\n", error);
        return 1;
    }

    printf("Loaded %zu usable rows; %zu test-season rows skipped without parsing result or features; test rows in memory: %zu\n",
           load.usable, load.skipped_test_rows, parts[SPLIT_TEST].count);

    if (abl_run(parts, &options, &study, error, sizeof error) != 0)
    {
        fprintf(stderr, "Ablation failed: %s\n", error);
        goto done;
    }

    if (abl_write_reports(&study, prefix, error, sizeof error) != 0)
    {
        fprintf(stderr, "%s\n", error);
        goto done;
    }

    /* anchor self-check against the numbers recorded in Stage 2 (variant 7 = the 43-input model) */
    {
        double ll7 = study.variant[6].window[ABL_W_ALL].argmax.log_loss;
        bool ok = fabs(ll7 - 0.973310) < 5e-6;
        char path[1100];
        snprintf(path, sizeof path, "%s_report.md", prefix);
        FILE *f = fopen(path, "a");

        if (f != NULL)
        {
            fprintf(f, "\n## Anchor self-check\n\n- Variant 7 validation log loss %.6f against the recorded Stage 2 value 0.973310: %s\n"
                       "- Test rows loaded: %zu (test-season rows skipped without parsing result or features: %zu, which includes rows excluded for short history)\n", ll7, ok ? "PASS" : "FAIL", parts[SPLIT_TEST].count, load.skipped_test_rows);
            fclose(f);
        }

        printf("Anchor (variant 7 log loss %.6f vs 0.973310): %s\n", ll7, ok ? "PASS" : "FAIL");
        code = ok ? 0 : 1;
    }

    printf("Reports: %s_report.md, _variants.csv, _pairs.csv, _seasons.csv, _calibration.csv\n", prefix);
    printf("Runtime: %ld s. Test rows loaded: %zu.\n", (long)(time(NULL) - start), parts[SPLIT_TEST].count);

done:
    abl_study_free(&study);
    ml2_data_free_all(parts);
    return code;
}