#ifndef API_SERVICE_H
#define API_SERVICE_H

#include <stdbool.h>
#include <stddef.h>

#include "json_out.h"
#include "match.h"
#include "predictor.h"

/*
 * Stage 7: the machine interface that the user interface (through the local Node bridge) talks to.
 *
 * ALL football calculations stay in C: standings, team records, form, head-to-head and the frozen
 * model's probabilities are computed here from the loaded matches; the bridge and the web page only
 * display what this module returns.
 *
 * Request: one line of text, fields separated by TAB (team names contain spaces):
 *   meta
 *   dates      SEASON
 *   fixtures   SEASON DATE
 *   standings  SEASON
 *   team       SEASON TEAM_NAME
 *   match      GAME_ID
 *   reload
 * Answer: one JSON document without line breaks:
 *   {"ok":true,"result":{...}}   or   {"ok":false,"error":{"code":"...","message":"..."}}
 *
 * Rules:
 *  - Read-only. Nothing here changes a match, a score, the standings, a data file or a model artifact.
 *  - A probability is only ever produced for a match that has NOT been played. A finished match is
 *    shown with its result and never with a model probability (that would compare the frozen model
 *    with outcomes it was trained on, or with the protected final-test seasons).
 *  - A prediction that cannot be made (not enough history, model not ready) is an explicit
 *    {"status":"unavailable","code":...} object, never a made-up number.
 */
#define API_MAX_SEASONS 64
#define API_CACHE_SIZE 256
#define API_LINE_MAX 1024
#define API_MAX_ARGS 6

typedef struct
{
    int season;
    size_t matches, finished, upcoming, teams;
    char first_date[DATE_SIZE];
    char last_date[DATE_SIZE];
    bool complete;          /* a full double round robin, all finished */
} ApiSeason;

typedef struct
{
    char home[TEAM_NAME_SIZE];
    char away[TEAM_NAME_SIZE];
    char date[DATE_SIZE];
    PredictorCode code;
    Prediction prediction;
    char error[400];
} ApiCacheEntry;

typedef struct
{
    char dir[260];
    char league[16];
    char model_prefix[260];
    char history_dir[320];      /* historical dataset folder (match details); default <dir>/external/pl_history_dashboard */

    Match *matches;             /* every loaded season, oldest first */
    size_t count;
    size_t dropped_invalid, dropped_duplicate;

    ApiSeason seasons[API_MAX_SEASONS];
    size_t season_count;
    int current_season;         /* the latest season that still has matches to play, else the latest season */

    Predictor predictor;
    PredictorCode model_code;
    char model_error[400];

    ApiCacheEntry *cache;       /* predictions already made (they depend only on the loaded data) */
    size_t cache_count;
    size_t cache_next;
} ApiContext;

void api_init(ApiContext *context);
void api_free(ApiContext *context);

/*
 * Loads every season file matches_<league>_<year>.csv found in `dir` (the contiguous run that ends with
 * the latest year) and opens the frozen model at `model_prefix` (NULL = default). A model problem is NOT
 * an error here: it is reported by "meta" and by every prediction. Returns 0 if matches were loaded,
 * -1 (message in `error`) otherwise; the context is then empty but usable (every request answers no_data).
 */
int api_load(ApiContext *context, const char *dir, const char *league, const char *model_prefix, char *error, size_t error_size);
/* same, with an explicit historical-dataset folder (NULL = the default under `dir`) */
int api_load_with_history(ApiContext *context, const char *dir, const char *league, const char *model_prefix, const char *history_dir, char *error, size_t error_size);

/* Answers one request line. Returns 0 if the answer is a success, 1 if it is an error answer. `out` is reset first. */
int api_handle(ApiContext *context, const char *line, JsonBuf *out);

#endif
