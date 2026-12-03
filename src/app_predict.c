#include "app_predict.h"

#include <stdio.h>
#include <string.h>

#include "match_query.h"
#include "predictor.h"

#define JSON_BUFFER 4096

static int report_error(FILE *out, FILE *err, bool json, PredictorCode code, const char *message)
{
    char buffer[JSON_BUFFER];

    if (json)
    {
        if (predictor_error_json(code, message, buffer, sizeof buffer) < 0)
            fprintf(out, "{\"ok\":false,\"error\":{\"code\":\"%s\",\"message\":\"(message too long)\"}}\n", predictor_code_name(code));
        else
            fprintf(out, "%s\n", buffer);
    }
    else
        fprintf(err, "Prediction not possible (%s): %s\n", predictor_code_name(code), message);

    return -1;
}

int app_model_status_to(FILE *out, const char *model_prefix, bool json)
{
    Predictor predictor;
    char error[400] = { 0 };
    char buffer[JSON_BUFFER];
    PredictorCode code = predictor_open(&predictor, model_prefix, error, sizeof error);

    if (json)
    {
        if (predictor_status_json(&predictor, code, error, buffer, sizeof buffer) < 0)
            fprintf(out, "{\"ready\":false}\n");
        else
            fprintf(out, "%s\n", buffer);
    }
    else if (code == PRED_OK)
    {
        fprintf(out, "Frozen model: READY\n");
        fprintf(out, "  candidate C0, %d odds-free inputs, trained on seasons up to %d, lambda %g\n", PRED_INPUTS, predictor.model.last_season, predictor.model.lambda);
        fprintf(out, "  fingerprint %016llx (matches the manifest)\n", predictor.fingerprint);
        fprintf(out, "  files: %s, %s\n", predictor.model_path, predictor.manifest_path);
    }
    else
        fprintf(out, "Frozen model: NOT READY (%s)\n  %s\n", predictor_code_name(code), error);

    predictor_close(&predictor);
    return code == PRED_OK ? 0 : -1;
}

/* One team for a query: exactly one match, or an error message. */
static bool resolve_team(const AppState *state, const char *query, const char *role, char *name, size_t size, char *error, size_t error_size)
{
    TeamList found;
    size_t n = find_teams(state->matches, state->count, query, &found);

    if (n == 1)
    {
        snprintf(name, size, "%s", found.names[0]);
        return true;
    }

    if (n == 0)
        snprintf(error, error_size, "No team matches '%s' (%s team).", query != NULL ? query : "", role);
    else
    {
        size_t used = (size_t)snprintf(error, error_size, "'%s' matches %zu teams (%s team):", query, n, role);

        for (size_t i = 0; i < n && i < 6 && used < error_size; i++)
            used += (size_t)snprintf(error + used, error_size - used, " %s%s", found.names[i], i + 1 < n ? ";" : "");

        if (used < error_size && n > 6)
            snprintf(error + used, error_size - used, " ...");
    }

    return false;
}

int app_predict_to(FILE *out, FILE *err, const AppState *state, const char *model_prefix, const char *home_query, const char *away_query, const char *date, bool json)
{
    Predictor predictor;
    Prediction prediction;
    char home[TEAM_NAME_SIZE], away[TEAM_NAME_SIZE], error[600] = { 0 }, buffer[JSON_BUFFER], chosen_date[DATE_SIZE] = { 0 };
    PredictorCode code;
    int rc = -1;

    if (state == NULL || state->matches == NULL || state->count == 0)
        return report_error(out, err, json, PRED_E_ARGUMENT, "No matches are loaded. The model needs the match history (for example --load-seasons 1995 2026).");

    if (!resolve_team(state, home_query, "home", home, sizeof home, error, sizeof error) || !resolve_team(state, away_query, "away", away, sizeof away, error, sizeof error))
        return report_error(out, err, json, PRED_E_UNKNOWN_TEAM, error);

    if (strcmp(home, away) == 0)
        return report_error(out, err, json, PRED_E_ARGUMENT, "A team cannot play against itself.");

    if (date != NULL)
        snprintf(chosen_date, sizeof chosen_date, "%s", date);
    else
    {
        for (size_t i = 0; i < state->count; i++)
        {
            const Match *m = &state->matches[i];

            if (match_is_upcoming(m) && strcmp(m->home_team, home) == 0 && strcmp(m->away_team, away) == 0 &&
                (chosen_date[0] == '\0' || strcmp(m->date, chosen_date) < 0))
                snprintf(chosen_date, sizeof chosen_date, "%s", m->date);
        }

        if (chosen_date[0] == '\0')
        {
            snprintf(error, sizeof error, "There is no scheduled match %s v %s in the loaded data. Give the date with --date YYYY-MM-DD.", home, away);
            return report_error(out, err, json, PRED_E_ARGUMENT, error);
        }
    }

    code = predictor_open(&predictor, model_prefix, error, sizeof error);

    if (code != PRED_OK)
        return report_error(out, err, json, code, error);

    code = predictor_predict(&predictor, state->matches, state->count, home, away, chosen_date, &prediction, error, sizeof error);

    if (code != PRED_OK)
    {
        predictor_close(&predictor);
        return report_error(out, err, json, code, error);
    }

    if (json)
    {
        if (prediction_to_json(&prediction, buffer, sizeof buffer) < 0)
            rc = report_error(out, err, json, PRED_E_NUMERIC, "The JSON answer does not fit its buffer.");
        else
        {
            fprintf(out, "%s\n", buffer);
            rc = 0;
        }
    }
    else
    {
        fprintf(out, "Prediction by the frozen model (candidate C0, %d odds-free inputs, trained on seasons up to %d)\n", PRED_INPUTS, prediction.model_last_season);
        fprintf(out, "  %s v %s, %s\n", prediction.home_team, prediction.away_team, prediction.date);
        fprintf(out, "  Home win %5.1f%%   Draw %5.1f%%   Away win %5.1f%%\n", prediction.p[0] * 100.0, prediction.p[1] * 100.0, prediction.p[2] * 100.0);
        fprintf(out, "  Most likely outcome: %s\n", prediction_class_name(prediction.predicted_class));

        if (prediction.imputed_count > 0)
        {
            fprintf(out, "  Inputs missing by definition and filled with the training means:");
            for (int i = 0; i < prediction.imputed_count; i++)
                fprintf(out, " %s", ml2_input_name(prediction.imputed[i]));
            fprintf(out, "\n");
        }

        fprintf(out, "This is a model probability for a match that has not been played. It is not a result and is not stored as one.\n");
        rc = 0;
    }

    predictor_close(&predictor);
    return rc;
}

int app_model_status(const char *model_prefix, bool json)
{
    return app_model_status_to(stdout, model_prefix, json);
}

int app_predict(const AppState *state, const char *model_prefix, const char *home_query, const char *away_query, const char *date, bool json)
{
    return app_predict_to(stdout, stderr, state, model_prefix, home_query, away_query, date, json);
}
