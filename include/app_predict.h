#ifndef APP_PREDICT_H
#define APP_PREDICT_H

#include <stdbool.h>
#include <stdio.h>

#include "app.h"

/*
 * The application's connection to the frozen model (Stage 6). Both functions only READ the model
 * files and the matches held in the state; they never change a match, a score, the standings or the
 * model artifacts, and a prediction is never stored as a result.
 *
 * With json = true the answer is one JSON object on standard output, for success and for errors
 * alike (see predictor.h); otherwise a text answer goes to standard output and errors to standard error.
 */

/* Verifies the frozen model against its manifest and fingerprint and reports readiness. 0 = ready, -1 = not. */
int app_model_status(const char *model_prefix, bool json);

/*
 * Predicts home/draw/away probabilities for `home_query` v `away_query` (team names as in the
 * browse menu: part of a name is enough, case does not matter, but it must identify one team).
 * `date` ("YYYY-MM-DD") may be NULL: then the earliest scheduled (not yet played) match of these two
 * teams, at home and away as given, in the loaded data decides the date.
 * 0 on success, -1 on any error (nothing loaded, unknown or ambiguous team, no scheduled match,
 * insufficient history, model not ready, ...).
 */
int app_predict(const AppState *state, const char *model_prefix, const char *home_query, const char *away_query, const char *date, bool json);

/* The same, writing the answer to `out` and (text mode) error messages to `err`; used by the tests. */
int app_model_status_to(FILE *out, const char *model_prefix, bool json);
int app_predict_to(FILE *out, FILE *err, const AppState *state, const char *model_prefix, const char *home_query, const char *away_query, const char *date, bool json);

#endif
