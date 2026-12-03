/*
 * feature_tool_v2: builds the version-2 feature files and prints a report.
 *
 *   feature_tool_v2 MATCHES_CSV OUT_FEATURES_CSV OUT_MARKET_CSV [REPORT_MD]
 *
 * Example:
 *   feature_tool_v2 data/external/pl_history_dashboard/matches.csv data/features_v2.csv \
 *                   data/features_v2_market.csv data/features_v2_report.md
 *
 * MATCHES_CSV is only read. OUT_FEATURES_CSV has NO odds columns (the odds-free
 * model's file); OUT_MARKET_CSV holds the exploratory bookmaker features, kept
 * apart on purpose. The report never shows a label statistic of the test split.
 * This is a separate program: football_system does not need it.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "feature_builder.h"
#include "feature_builder_v2.h"
#include "historical_data.h"
#include "market_features.h"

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

static bool same_value(bool ha, double a, bool hb, double b)
{
    return ha == hb && (!ha || fabs(a - b) < 1e-12);
}

static void write_report(FILE *out, const char *matches_path, const char *features_path, const char *market_path,
                         const FeatureRowV2 rows[], const MarketRow market[], size_t count,
                         const FeatureBuildReport *build, bool v1_identical)
{
    Feature2SplitStats st[SPLIT_COUNT];
    int first_season[SPLIT_COUNT], last_season[SPLIT_COUNT];
    size_t odds_rows[SPLIT_COUNT] = {0}, odds_usable[SPLIT_COUNT] = {0};

    feature2_split_stats(rows, count, st);

    for (int s = 0; s < SPLIT_COUNT; s++)
        first_season[s] = last_season[s] = 0;

    for (size_t i = 0; i < count; i++)
    {
        SplitId s = feature_split_of(rows[i].v1.season_start);
        int season = rows[i].v1.season_start;

        if (first_season[s] == 0 || season < first_season[s]) first_season[s] = season;
        if (last_season[s] == 0 || season > last_season[s]) last_season[s] = season;

        if (market[i].has_odds)
        {
            odds_rows[s]++;
            odds_usable[s] += feature2_is_usable(&rows[i]);
        }
    }

    size_t usable = 0;
    for (int s = 0; s < SPLIT_COUNT; s++)
        usable += st[s].usable;

    fprintf(out, "# Feature file report (version 2)\n\n");
    fprintf(out, "- Source: `%s` (read only)\n- Odds-free features: `%s`\n- Market features (exploratory, separate): `%s`\n",
            matches_path, features_path, market_path);
    fprintf(out, "- Rows: %zu (one per match), distinct match dates: %zu\n", build->rows, build->dates);
    fprintf(out, "- Team histories dropped because the previous match was more than %d days earlier: %zu\n",
            FEATURE_RESET_GAP_DAYS, build->history_resets);
    fprintf(out, "- Windows: V1 form %d / venue %d / head-to-head %d; V2 draw+goal+low-scoring %d, strength %d, head-to-head %d meetings, league %d matches (minimum %d)\n",
            FEATURE_FORM_WINDOW, FEATURE_VENUE_WINDOW, FEATURE_H2H_WINDOW, FEATURE2_RECENT_WINDOW,
            FEATURE2_STRENGTH_WINDOW, FEATURE2_H2H_WINDOW, FEATURE2_LEAGUE_WINDOW, FEATURE2_LEAGUE_MIN);
    fprintf(out, "- Usable rows (both teams have at least %d previous matches): %zu of %zu (%.1f%%)\n",
            FEATURE_MIN_HISTORY, usable, count, percent(usable, count));
    fprintf(out, "- The version-1 columns inside the odds-free file are identical to an independent `feature_build` run: **%s**\n\n",
            v1_identical ? "yes" : "NO");

    /* 1. schema */
    int inputs = 0;
    for (int c = 0; c < FEATURE2_COLUMN_COUNT; c++)
        inputs += feature2_column_role(c) == FEATURE_ROLE_INPUT;

    fprintf(out, "## 1. Schema of the odds-free file (%d columns, %d model inputs)\n\n", FEATURE2_COLUMN_COUNT, inputs);
    fprintf(out, "| # | column | group | role |\n|---|---|---|---|\n");

    for (int c = 0; c < FEATURE2_COLUMN_COUNT; c++)
        fprintf(out, "| %d | `%s` | %s | %s |\n", c + 1, feature2_column_name(c),
                feature2_group_name(feature2_column_group(c)), role_name(feature2_column_role(c)));

    fprintf(out, "\nThe file contains no odds column.\n\n");
    fprintf(out, "### Market file (%d columns, exploratory)\n\n| # | column | role |\n|---|---|---|\n", MARKET_COLUMN_COUNT);

    for (int c = 0; c < MARKET_COLUMN_COUNT; c++)
        fprintf(out, "| %d | `%s` | %s |\n", c + 1, market_column_name(c), role_name(market_column_role(c)));

    /* 2. splits */
    fprintf(out, "\n## 2. Split statistics\n\n");
    fprintf(out, "Same chronological split as version 1 (train ..%d, validation ..%d, test after). "
                 "Result shares are shown for train and validation only; no label statistic of the test split is computed or shown here.\n\n",
            FEATURE_TRAIN_LAST_SEASON, FEATURE_VALIDATION_LAST_SEASON);
    fprintf(out, "| split | seasons | rows | usable | excluded | usable H / D / A |\n|---|---|---|---|---|---|\n");

    for (int s = 0; s < SPLIT_COUNT; s++)
    {
        char shares[80];

        if (st[s].labels_counted && st[s].usable > 0)
            snprintf(shares, sizeof shares, "%.1f%% / %.1f%% / %.1f%%", percent(st[s].result_usable[0], st[s].usable),
                     percent(st[s].result_usable[1], st[s].usable), percent(st[s].result_usable[2], st[s].usable));
        else
            snprintf(shares, sizeof shares, "not shown");

        fprintf(out, "| %s | %d-%d | %zu | %zu | %zu | %s |\n", split_name((SplitId)s), first_season[s], last_season[s] % 100,
                st[s].rows, st[s].usable, st[s].excluded, shares);
    }

    /* 3. missing values */
    fprintf(out, "\n## 3. Empty cells among usable rows (odds-free file)\n\n");
    fprintf(out, "| column | train | validation | test |\n|---|---|---|---|\n");

    bool any = false;

    for (int c = F2C_V1_FIRST; c < F2C_RESULT; c++)
    {
        if (st[0].missing_usable[c] + st[1].missing_usable[c] + st[2].missing_usable[c] == 0)
            continue;

        any = true;
        fprintf(out, "| `%s` | %zu (%.2f%%) | %zu (%.2f%%) | %zu (%.2f%%) |\n", feature2_column_name(c),
                st[0].missing_usable[c], percent(st[0].missing_usable[c], st[0].usable),
                st[1].missing_usable[c], percent(st[1].missing_usable[c], st[1].usable),
                st[2].missing_usable[c], percent(st[2].missing_usable[c], st[2].usable));
    }

    if (!any)
        fprintf(out, "| (none) | 0 | 0 | 0 |\n");

    fprintf(out, "\nEmpty cells are filled later (Stage 2) with training-split means only; the `h2h_missing`, `h_home_missing` and `a_away_missing` indicators already say where history was missing.\n");

    /* 4. redundancy */
    Feature2Redundancy red;
    fprintf(out, "\n## 4. Redundancy check (training usable rows, features only, no label read)\n\n");

    if (feature2_redundancy(rows, count, SPLIT_TRAIN, 0.9, &red) == 0)
    {
        fprintf(out, "- Model inputs: %d. Constant on the training rows (excluded below): %d", red.input_columns, red.constant_count);

        for (int i = 0; i < red.constant_count; i++)
            fprintf(out, "%s`%s`", i == 0 ? " (" : ", ", feature2_column_name(red.constant_columns[i]));

        fprintf(out, "%s\n", red.constant_count > 0 ? ")" : "");
        fprintf(out, "- Rank of the correlation matrix of the other %d inputs: **%d**. Rank below the column count means exact linear dependence. "
                     "Known from version 1: `h_gd5 = h_gf5 - h_ga5` and `a_gd5 = a_gf5 - a_ga5`, so a deficit of 2 is expected.\n",
                red.input_columns - red.constant_count, red.rank);
        fprintf(out, "- Pairs with |r| > 0.9: %d\n\n", red.pair_count);

        if (red.pair_count > 0)
        {
            fprintf(out, "| column A | column B | r |\n|---|---|---|\n");

            for (int i = 0; i < red.pair_count && i < FEATURE2_MAX_PAIRS; i++)
                fprintf(out, "| `%s` | `%s` | %.3f |\n", feature2_column_name(red.pairs[i].column_a),
                        feature2_column_name(red.pairs[i].column_b), red.pairs[i].r);
        }
    }
    else
        fprintf(out, "Not enough training rows.\n");

    /* 5. odds diagnostics */
    MarketSeasonStats ss[MARKET_SEASON_SLOTS];
    MarketEraStats es[MARKET_ERA_COUNT];
    size_t suspicious_total = 0;

    market_season_stats(market, count, ss);
    market_era_stats(market, count, es);

    fprintf(out, "\n## 5. Bookmaker odds diagnostics (exploratory, provenance UNVERIFIED)\n\n");
    fprintf(out, "**Read this first.** The file has one unlabelled odds triple per match: no bookmaker name and no collection time. "
                 "The likely upstream is football-data.co.uk, whose odds were collected before kick-off (pre-closing; closing odds only since 2019/20), "
                 "but this was not verified for this dataset. The statistics below show numerical behaviour only. "
                 "Numerical plausibility is not verified provenance, and the odds are not confirmed pre-match information. "
                 "No match result is used anywhere in this section.\n\n");
    fprintf(out, "Matches with odds by split (usable rows in brackets): ");

    for (int s = 0; s < SPLIT_COUNT; s++)
        fprintf(out, "%s %zu (%zu)%s", split_name((SplitId)s), odds_rows[s], odds_usable[s], s + 1 < SPLIT_COUNT ? ", " : "\n\n");

    fprintf(out, "### Overround (bookmaker margin) by season\n\n| season start | matches | with odds | mean | min | max | margin > %.0f%% (from %d) |\n|---|---|---|---|---|---|---|\n",
            100 * MARKET_SUSPECT_MARGIN, MARKET_SUSPECT_FIRST_SEASON);

    for (int s = 0; s < MARKET_SEASON_SLOTS; s++)
    {
        if (ss[s].matches == 0)
            continue;

        suspicious_total += ss[s].suspicious;

        if (ss[s].with_odds == 0)
            fprintf(out, "| %d | %zu | 0 | - | - | - | - |\n", MARKET_FIRST_SEASON + s, ss[s].matches);
        else
            fprintf(out, "| %d | %zu | %zu | %.4f | %.4f | %.4f | %zu |\n", MARKET_FIRST_SEASON + s, ss[s].matches,
                    ss[s].with_odds, ss[s].margin_mean, ss[s].margin_min, ss[s].margin_max, ss[s].suspicious);
    }

    fprintf(out, "\nSuspicious margins (above %.0f%% in a season starting %d or later): **%zu**", 100 * MARKET_SUSPECT_MARGIN,
            MARKET_SUSPECT_FIRST_SEASON, suspicious_total);

    if (suspicious_total > 0)
    {
        fprintf(out, " (kept in the file and flagged, not removed): ");
        size_t listed = 0;

        for (size_t i = 0; i < count && listed < 30; i++)
        {
            if (!market[i].margin_suspect)
                continue;

            fprintf(out, "%s%s (%.4f)", listed > 0 ? ", " : "", market[i].match_id, market[i].overround);
            listed++;
        }
    }

    fprintf(out, "\n\n### Implied probabilities by era\n\nProbabilities are `(1/odds) / sum(1/odds)`. Eras are fixed in advance.\n\n");
    fprintf(out, "| era | with odds | mean overround | implied draw: mean | implied draw: sd | mean ip_gap | suspicious |\n|---|---|---|---|---|---|---|\n");

    for (int e = 0; e < MARKET_ERA_COUNT; e++)
        fprintf(out, "| %s | %zu | %.4f | %.4f | %.4f | %.4f | %zu |\n", market_era_name(e), es[e].with_odds, es[e].margin_mean,
                es[e].ipd_mean, es[e].ipd_sd, es[e].gap_mean, es[e].suspicious);

    fprintf(out, "\nThe margin and the spread of the implied draw probability change a lot between eras, which looks like different bookmakers or aggregates "
                 "in different periods (an interpretation, not a verified fact). Market results must therefore be reported by era (Stage 3).\n");

    /* 6. verification */
    fprintf(out, "\n## 6. Verification\n\nRun `ctest` (test `features_v2`): brute-force oracle on synthetic data and all real matches, "
                 "unchanged version-1 columns, score-change and same-date invariance, shuffled input, boundary cases, odds cases, "
                 "CSV round trips and schema checks. The test output is part of the Stage 1 hand-over.\n");
}

int main(int argc, char **argv)
{
    if (argc < 4 || argc > 5)
    {
        fprintf(stderr, "Usage: %s MATCHES_CSV OUT_FEATURES_CSV OUT_MARKET_CSV [REPORT_MD]\n", argv[0]);
        return 1;
    }

    char error[300] = "";
    HistoricalMatch *matches = NULL;
    size_t count = 0;
    HistoricalLoadReport load;

    if (historical_load_matches(argv[1], &matches, &count, &load, error, sizeof error) != 0)
    {
        fprintf(stderr, "Cannot read matches: %s\n", error);
        return 1;
    }

    printf("Read %zu matches (%zu invalid rows dropped, %zu duplicate ids).\n", load.loaded, load.invalid_rows, load.duplicate_ids);

    FeatureRowV2 *rows = NULL;
    MarketRow *market = NULL;
    size_t n = 0, nm = 0;
    FeatureBuildReport build;

    if (feature2_build(matches, count, &rows, &n, &build, error, sizeof error) != 0 ||
        market_build(matches, count, &market, &nm, error, sizeof error) != 0 || n != nm)
    {
        fprintf(stderr, "Cannot build features: %s\n", error);
        free(matches);
        return 1;
    }

    /* independent version-1 run: the V1 columns must be identical */
    FeatureRow *v1 = NULL;
    size_t n1 = 0;
    bool identical = feature_build(matches, count, &v1, &n1, NULL, error, sizeof error) == 0 && n1 == n;

    for (size_t i = 0; identical && i < n; i++)
    {
        identical = strcmp(rows[i].v1.match_id, v1[i].match_id) == 0 && rows[i].v1.result == v1[i].result;

        for (int c = FC_H_N5; identical && c < FC_RESULT; c++)
        {
            double a = 0, b = 0;
            bool ha = feature_value(&rows[i].v1, c, &a), hb = feature_value(&v1[i], c, &b);
            identical = same_value(ha, a, hb, b);
        }

        identical = identical && strcmp(market[i].match_id, rows[i].v1.match_id) == 0;
    }

    free(v1);

    if (feature2_write_csv(argv[2], rows, n, error, sizeof error) != 0 || market_write_csv(argv[3], market, nm, error, sizeof error) != 0)
    {
        fprintf(stderr, "%s\n", error);
        free(rows); free(market); free(matches);
        return 1;
    }

    printf("Wrote %zu rows to %s and %s.\n", n, argv[2], argv[3]);

    write_report(stdout, argv[1], argv[2], argv[3], rows, market, n, &build, identical);

    if (argc == 5)
    {
        FILE *f = fopen(argv[4], "wb");

        if (f == NULL)
            fprintf(stderr, "Cannot create report %s\n", argv[4]);
        else
        {
            write_report(f, argv[1], argv[2], argv[3], rows, market, n, &build, identical);
            fclose(f);
            printf("Report written to %s\n", argv[4]);
        }
    }

    free(rows);
    free(market);
    free(matches);
    return identical ? 0 : 1;
}