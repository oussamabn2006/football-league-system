#ifndef PREDICTOR_H
#define PREDICTOR_H

#include <stdbool.h>
#include <stddef.h>

#include "match.h"
#include "ml2_model.h"

/*
 * Stage 6: the frozen Stage 5 model (candidate C0: 43 odds-free inputs, seasons <= 2020)
 * used for single-match predictions inside the application.
 *
 *  - predictor_open() loads data/stage5_frozen_model.txt and checks it against
 *    data/stage5_manifest.txt BEFORE any prediction is allowed. Both files are only read.
 *    Nothing is ever fitted, tuned, regenerated or written.
 *  - predictor_predict() builds the 43 inputs of a match that has not been played with the SAME
 *    feature builder that produced the training data (feature2_build): the history is converted,
 *    a placeholder row for the target match is appended on its date, and only the features of that
 *    row are used. Features only see matches on strictly earlier dates, so neither the placeholder
 *    nor any later or same-day match can influence them. The prediction is NOT a result: it lives in
 *    a Prediction value, is never added to the match list and never changes standings.
 *  - Never betting odds. A match whose teams do not both have at least 5 previous matches in the
 *    history is refused (PRED_E_HISTORY), never filled in. Inputs that are missing by definition
 *    (for example no head-to-head meeting yet) are imputed by the model's own training means, exactly
 *    as in training, and are LISTED in the result.
 *
 * Class order everywhere: 0 = home win, 1 = draw, 2 = away win (the training order).
 */

#define PRED_INPUTS 43
#define PRED_CLASSES 3
#define PRED_SUM_TOLERANCE 1e-9         /* |home + draw + away - 1| of every returned prediction must not exceed this */
#define PRED_RAW_SUM_TOLERANCE 1e-6     /* the model's own softmax sum may deviate this much (rounding) and is then divided out */
#define PRED_MIN_HISTORY 5              /* previous matches needed by BOTH teams */
#define PRED_FROZEN_LABEL "stage5-C0-frozen"
#define PRED_DEFAULT_PREFIX "data/stage5"

typedef enum
{
    PRED_OK = 0,
    PRED_E_ARGUMENT,        /* bad argument (empty name, same team twice, bad date format) */
    PRED_E_MODEL_MISSING,   /* model or manifest file cannot be opened */
    PRED_E_MODEL_INVALID,   /* corrupt model file, or not the frozen C0 configuration */
    PRED_E_MANIFEST,        /* corrupt or incompatible manifest */
    PRED_E_FINGERPRINT,     /* model file differs from the fingerprint in the manifest */
    PRED_E_NOT_READY,       /* predictor not opened */
    PRED_E_UNKNOWN_TEAM,    /* a team does not occur in the history */
    PRED_E_HISTORY,         /* a team has fewer than 5 previous matches */
    PRED_E_FEATURES,        /* non-finite or otherwise invalid input value */
    PRED_E_NUMERIC,        /* the probabilities are not finite, in [0,1] and normalised */
    PRED_E_MEMORY
} PredictorCode;

const char *predictor_code_name(PredictorCode code);        /* "ok", "model_missing", ... */

typedef struct
{
    bool ready;
    Ml2Model model;
    unsigned long long fingerprint;     /* FNV-1a 64 of the model file, equal to the manifest's */
    char model_path[512];
    char manifest_path[512];
} Predictor;

/* Opens <prefix>_frozen_model.txt and <prefix>_manifest.txt (prefix default PRED_DEFAULT_PREFIX if NULL). */
PredictorCode predictor_open(Predictor *predictor, const char *prefix, char *error, size_t error_size);
PredictorCode predictor_open_files(Predictor *predictor, const char *model_path, const char *manifest_path, char *error, size_t error_size);
void predictor_close(Predictor *predictor);

typedef struct
{
    double p[PRED_CLASSES];             /* home, draw, away */
    int predicted_class;                /* arg-max, a tie goes to the lower index */
    char home_team[TEAM_NAME_SIZE];
    char away_team[TEAM_NAME_SIZE];
    char date[DATE_SIZE];
    int home_previous, away_previous;   /* previous matches in the 5-match window (0..5) */
    int imputed_count;                  /* inputs replaced by the training mean (missing by definition) */
    int imputed[PRED_INPUTS];           /* their indices 0..42 */
    unsigned long long model_fingerprint;
    int model_last_season;
} Prediction;

/*
 * Core step on a ready-made input row (43 raw values, NAN = missing by definition). Works on any model
 * with the frozen layout, so that it can be tested with hand-made models. Rejects +-infinity, a model
 * that is not the identity layout of inputs 0..42, and probabilities that are not finite, within [0,1]
 * and normalised to PRED_SUM_TOLERANCE.
 */
PredictorCode predictor_predict_wide(const Ml2Model *model, const double wide[PRED_INPUTS], Prediction *out, char *error, size_t error_size);

/*
 * The 43 inputs of home v away on `date` ("YYYY-MM-DD") from `history`: finished matches (has_score)
 * dated strictly before `date` are used, everything else in the array is ignored and left untouched.
 * PRED_E_UNKNOWN_TEAM / PRED_E_HISTORY / PRED_E_ARGUMENT as described above.
 */
PredictorCode predictor_build_features(const Match history[], size_t count, const char *home, const char *away, const char *date,
                                       double wide[PRED_INPUTS], int *home_previous, int *away_previous, char *error, size_t error_size);

PredictorCode predictor_predict(const Predictor *predictor, const Match history[], size_t count, const char *home, const char *away,
                                const char *date, Prediction *out, char *error, size_t error_size);

/* "home", "draw" or "away" */
const char *prediction_class_name(int cls);

/*
 * JSON for the application's machine interface. Return the length, or -1 if the buffer is too small.
 *   success: {"ok":true,"model":{...},"match":{...},"probabilities":{"home":..,"draw":..,"away":..},...}
 *   error:   {"ok":false,"error":{"code":"insufficient_history","message":"..."}}
 *   status:  {"ready":true,...} or {"ready":false,"error":{...}}
 */
int prediction_to_json(const Prediction *prediction, char *buffer, size_t size);
int predictor_error_json(PredictorCode code, const char *message, char *buffer, size_t size);
int predictor_status_json(const Predictor *predictor, PredictorCode code, const char *message, char *buffer, size_t size);

#endif
