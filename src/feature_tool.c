/*
 * feature_tool: builds the version-1 feature file from the historical matches
 * and prints a report (schema, row counts, missing values, split statistics).
 *
 *   feature_tool MATCHES_CSV OUT_CSV [REPORT_MD]
 *
 * Example:
 *   feature_tool data/external/pl_history_dashboard/matches.csv data/features_v1.csv data/features_v1_report.md
 *
 * MATCHES_CSV is only read. The report goes to the screen and, if REPORT_MD
 * is given, also to that file. This is a separate program on purpose: the
 * football_system application does not need it to run.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "feature_builder.h"
#include "historical_data.h"

static const char *role_name(FeatureRole role)
{
    switch (role)
    {
    case FEATURE_ROLE_META: return "identifies the match";
    case FEATURE_ROLE_DIAGNOSTIC: return "diagnostic, NOT a model input";
    case FEATURE_ROLE_INPUT: return "model input";
    case FEATURE_ROLE_TARGET: return "target (never an input)";
    }
    return "?";
}

static double percent(size_t part, size_t whole)
{
    return whole > 0 ? 100.0 * (double)part / (double)whole : 0.0;
}

static void write_report(FILE *out, const char *matches_path, const char *out_path, const FeatureRow rows[], size_t count,
                         const FeatureBuildReport *build)
{
    FeatureSplitStats st[SPLIT_COUNT];
    size_t missing_all[FEATURE_COLUMN_COUNT];
    feature_split_stats(rows, count, st);
    feature_missing_counts(rows, count, missing_all);

    size_t usable = 0;
    for (int s = 0; s < SPLIT_COUNT; s++)
        usable += st[s].usable;

    fprintf(out, "# Feature file report (version 1)\n\n");
    fprintf(out, "- Source: `%s` (read only)\n- Output: `%s`\n", matches_path, out_path);
    fprintf(out, "- Rows: %zu (one per match), distinct match dates: %zu\n", build->rows, build->dates);
    fprintf(out, "- Team histories dropped because the previous match was more than %d days earlier: %zu\n",
            FEATURE_RESET_GAP_DAYS, build->history_resets);
    fprintf(out, "- Windows: form %d, venue %d, head-to-head %d matches; rest days capped at %d\n",
            FEATURE_FORM_WINDOW, FEATURE_VENUE_WINDOW, FEATURE_H2H_WINDOW, FEATURE_REST_CAP_DAYS);
    fprintf(out, "- Usable for training/evaluation (both teams have at least %d previous matches): %zu of %zu (%.1f%%)\n\n",
            FEATURE_MIN_HISTORY, usable, count, percent(usable, count));

    fprintf(out, "## Schema (%d columns)\n\n| # | column | role | empty cells (all rows) |\n|---|---|---|---|\n", FEATURE_COLUMN_COUNT);
    for (int c = 0; c < FEATURE_COLUMN_COUNT; c++)
    {
        if (c >= FC_H_N5 && c < FC_RESULT)
            fprintf(out, "| %d | `%s` | %s | %zu (%.1f%%) |\n", c + 1, feature_column_name(c), role_name(feature_column_role(c)),
                    missing_all[c], percent(missing_all[c], count));
        else
            fprintf(out, "| %d | `%s` | %s | - |\n", c + 1, feature_column_name(c), role_name(feature_column_role(c)));
    }

    fprintf(out, "\nA missing value is an EMPTY cell in the file. The trainer must impute the missing venue and head-to-head "
                 "statistics with values computed on the TRAINING split only; the `*_missing` columns tell the model which "
                 "rows were imputed.\n\n");

    fprintf(out, "## Split statistics (chronological, by season)\n\n");
    fprintf(out, "Train: seasons up to %d-%02d, validation: up to %d-%02d, test: later. Matches with fewer than %d previous "
                 "matches for either team are excluded from training and evaluation.\n\n",
            FEATURE_TRAIN_LAST_SEASON, (FEATURE_TRAIN_LAST_SEASON + 1) % 100,
            FEATURE_VALIDATION_LAST_SEASON, (FEATURE_VALIDATION_LAST_SEASON + 1) % 100, FEATURE_MIN_HISTORY);
    fprintf(out, "| split | seasons | dates | matches | usable | excluded | usable H | usable D | usable A |\n|---|---|---|---|---|---|---|---|---|\n");
    for (int s = 0; s < SPLIT_COUNT; s++)
    {
        const FeatureSplitStats *p = &st[s];
        fprintf(out, "| %s | %d..%d | %s .. %s | %zu | %zu | %zu | %zu (%.1f%%) | %zu (%.1f%%) | %zu (%.1f%%) |\n",
                split_name((SplitId)s), p->first_season, p->last_season, p->first_date, p->last_date, p->rows, p->usable, p->excluded,
                p->result_usable[0], percent(p->result_usable[0], p->usable),
                p->result_usable[1], percent(p->result_usable[1], p->usable),
                p->result_usable[2], percent(p->result_usable[2], p->usable));
    }

    fprintf(out, "\nResults over ALL matches of each split (before the history filter):\n\n| split | H | D | A |\n|---|---|---|---|\n");
    for (int s = 0; s < SPLIT_COUNT; s++)
        fprintf(out, "| %s | %zu (%.1f%%) | %zu (%.1f%%) | %zu (%.1f%%) |\n", split_name((SplitId)s),
                st[s].result_all[0], percent(st[s].result_all[0], st[s].rows),
                st[s].result_all[1], percent(st[s].result_all[1], st[s].rows),
                st[s].result_all[2], percent(st[s].result_all[2], st[s].rows));

    fprintf(out, "\n## Missing values among USABLE rows (the rows a model would see)\n\n");
    fprintf(out, "| column | train | validation | test |\n|---|---|---|---|\n");
    bool any = false;
    for (int c = FC_H_N5; c < FC_RESULT; c++)
    {
        if (st[0].missing_usable[c] + st[1].missing_usable[c] + st[2].missing_usable[c] == 0)
            continue;

        any = true;
        fprintf(out, "| `%s` | %zu (%.2f%%) | %zu (%.2f%%) | %zu (%.2f%%) |\n", feature_column_name(c),
                st[0].missing_usable[c], percent(st[0].missing_usable[c], st[0].usable),
                st[1].missing_usable[c], percent(st[1].missing_usable[c], st[1].usable),
                st[2].missing_usable[c], percent(st[2].missing_usable[c], st[2].usable));
    }
    if (!any)
        fprintf(out, "| (none) | 0 | 0 | 0 |\n");
    fprintf(out, "\nAll columns not listed have no empty cell among usable rows.\n");
}

int main(int argc, char **argv)
{
    if (argc < 3 || argc > 4)
    {
        fprintf(stderr, "Usage: %s MATCHES_CSV OUT_CSV [REPORT_MD]\n", argv[0]);
        return EXIT_FAILURE;
    }

    const char *matches_path = argv[1];
    const char *out_path = argv[2];
    const char *report_path = argc == 4 ? argv[3] : NULL;
    char error[300];

    if (strcmp(matches_path, out_path) == 0 || (report_path != NULL && (strcmp(matches_path, report_path) == 0 || strcmp(out_path, report_path) == 0)))
    {
        fprintf(stderr, "The input, the feature file and the report must be three different files.\n");
        return EXIT_FAILURE;
    }

    HistoricalMatch *matches = NULL;
    size_t match_count = 0;
    HistoricalLoadReport load;

    if (historical_load_matches(matches_path, &matches, &match_count, &load, error, sizeof error) != 0)
    {
        fprintf(stderr, "Cannot read %s: %s\n", matches_path, error);
        return EXIT_FAILURE;
    }

    if (load.invalid_rows > 0 || load.duplicate_ids > 0)
        fprintf(stderr, "Warning: %zu invalid rows and %zu duplicate ids were dropped (%s)\n",
                load.invalid_rows, load.duplicate_ids, load.first_problem);

    FeatureRow *rows = NULL;
    size_t row_count = 0;
    FeatureBuildReport build;

    if (feature_build(matches, match_count, &rows, &row_count, &build, error, sizeof error) != 0)
    {
        fprintf(stderr, "Cannot build the features: %s\n", error);
        free(matches);
        return EXIT_FAILURE;
    }

    free(matches);

    if (feature_write_csv(out_path, rows, row_count, error, sizeof error) != 0)
    {
        fprintf(stderr, "%s\n", error);
        free(rows);
        return EXIT_FAILURE;
    }

    write_report(stdout, matches_path, out_path, rows, row_count, &build);

    if (report_path != NULL)
    {
        FILE *f = fopen(report_path, "wb");

        if (f == NULL)
        {
            fprintf(stderr, "Cannot create %s\n", report_path);
            free(rows);
            return EXIT_FAILURE;
        }

        write_report(f, matches_path, out_path, rows, row_count, &build);

        if (fclose(f) != 0)
        {
            fprintf(stderr, "Could not write %s\n", report_path);
            free(rows);
            return EXIT_FAILURE;
        }
    }

    free(rows);
    return EXIT_SUCCESS;
}