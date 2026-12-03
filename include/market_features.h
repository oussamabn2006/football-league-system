#ifndef MARKET_FEATURES_H
#define MARKET_FEATURES_H

#include <stdbool.h>
#include <stddef.h>
#include "feature_builder.h"
#include "historical_data.h"

/*
 * Market (bookmaker odds) features: EXPLORATORY, kept in a SEPARATE file from
 * the odds-free features (features_v2_market.csv) so the primary odds-free
 * model cannot use them by accident.
 *
 * PROVENANCE IS UNVERIFIED. matches.csv has one unlabelled odds triple per
 * match: no bookmaker name and no collection time. The numbers pass plausibility
 * checks (see the report) but that is not verified provenance, and the odds are
 * NOT confirmed pre-match information.
 *
 * Row-local: a row depends only on the odds of its own match (no history).
 *   q_k = 1 / odds_k,  S = q_h + q_d + q_a,  ip_k = q_k / S   (sums to 1)
 *   overround = S - 1 (diagnostic only, never a model input)
 *   ip_gap = |ip_h - ip_a|
 * Odds that are missing, not finite or <= 1 give empty probabilities.
 */

#define MARKET_SUSPECT_MARGIN 0.12          /* margin ABOVE this is suspicious ... */
#define MARKET_SUSPECT_FIRST_SEASON 2003    /* ... from the season starting in this year on */

enum
{
    MC_MATCH_ID, MC_SEASON, MC_DATE,
    MC_HAS_ODDS, MC_OVERROUND, MC_MARGIN_SUSPECT,       /* diagnostics */
    MC_IP_H, MC_IP_D, MC_IP_GAP,                        /* exploratory inputs */
    MARKET_COLUMN_COUNT
};

const char *market_column_name(int column);
FeatureRole market_column_role(int column);

typedef struct
{
    char match_id[HIST_ID_SIZE];
    int season_start;
    char date[DATE_SIZE];

    bool has_odds;
    double overround;               /* NAN without odds */
    bool margin_suspect;
    double ip_h, ip_d, ip_gap;      /* NAN without odds */
} MarketRow;

/* Normalised probabilities from decimal odds. False (and nothing written) if an odd is not finite or <= 1. */
bool market_implied(double odds_h, double odds_d, double odds_a, double *ip_h, double *ip_d, double *ip_a, double *overround);

/* One row per match, sorted by (date, match_id). The caller must free(*rows_out). 0 or -1. */
int market_build(const HistoricalMatch matches[], size_t count, MarketRow **rows_out, size_t *count_out, char *error, size_t error_size);

int market_write_csv(const char *path, const MarketRow rows[], size_t count, char *error, size_t error_size);

/* Fixed eras (chosen from the odds themselves, no result used): */
#define MARKET_ERA_COUNT 5
const char *market_era_name(int era);
int market_era_of(int season_start);        /* -1 outside 2000..2025 */

#define MARKET_FIRST_SEASON 1992
#define MARKET_SEASON_SLOTS 40              /* seasons 1992 .. 2031 */

typedef struct
{
    size_t matches, with_odds, suspicious;
    double margin_mean, margin_min, margin_max;     /* over matches with odds, NAN if none */
} MarketSeasonStats;

typedef struct
{
    size_t with_odds, suspicious;
    double margin_mean;
    double ipd_mean, ipd_sd;        /* implied draw probability: mean and population standard deviation */
    double gap_mean;
} MarketEraStats;

void market_season_stats(const MarketRow rows[], size_t count, MarketSeasonStats stats[MARKET_SEASON_SLOTS]);
void market_era_stats(const MarketRow rows[], size_t count, MarketEraStats stats[MARKET_ERA_COUNT]);

#endif