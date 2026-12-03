#include "predictor.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "feature_builder.h"
#include "feature_builder_v2.h"
#include "historical_data.h"
#include "ml2_dataset.h"
#include "stage5.h"

static void set_error(char *error, size_t size, const char *fmt, ...)
{
    va_list args;

    if (error == NULL || size == 0)
        return;

    va_start(args, fmt);
    vsnprintf(error, size, fmt, args);
    va_end(args);
}

const char *predictor_code_name(PredictorCode code)
{
    switch (code)
    {
        case PRED_OK: return "ok";
        case PRED_E_ARGUMENT: return "invalid_argument";
        case PRED_E_MODEL_MISSING: return "model_missing";
        case PRED_E_MODEL_INVALID: return "model_invalid";
        case PRED_E_MANIFEST: return "manifest_invalid";
        case PRED_E_FINGERPRINT: return "fingerprint_mismatch";
        case PRED_E_NOT_READY: return "model_not_ready";
        case PRED_E_UNKNOWN_TEAM: return "unknown_team";
        case PRED_E_HISTORY: return "insufficient_history";
        case PRED_E_FEATURES: return "invalid_features";
        case PRED_E_NUMERIC: return "numeric_error";
        case PRED_E_MEMORY: return "out_of_memory";
    }

    return "unknown";
}

const char *prediction_class_name(int cls)
{
    return cls == 0 ? "home" : cls == 1 ? "draw" : cls == 2 ? "away" : "";
}

/* ------------------------------------------------------------------ */
/* the frozen artifact: manifest + model + fingerprint                */
/* ------------------------------------------------------------------ */

typedef struct
{
    unsigned seen;
    int inputs_seen;
    double lambda;
    unsigned long long fingerprint;
} Manifest;

enum { K_HEAD = 1, K_CAND = 2, K_FIRST = 4, K_COUNT = 8, K_ODDS = 16, K_FINAL = 32, K_LABELS = 64, K_ROWS = 128, K_LAMBDA = 256, K_FP = 512 };

static bool parse_hex16(const char *s, unsigned long long *out)
{
    unsigned long long v = 0;

    if (strlen(s) != 16)
        return false;

    for (int i = 0; i < 16; i++)
    {
        int d;

        if (s[i] >= '0' && s[i] <= '9')
            d = s[i] - '0';
        else if (s[i] >= 'a' && s[i] <= 'f')
            d = s[i] - 'a' + 10;
        else
            return false;

        v = v * 16 + (unsigned)d;
    }

    *out = v;
    return true;
}

/* One required key, exactly once. */
static bool take(Manifest *m, unsigned flag, const char *line, const char *want, char *error, size_t size)
{
    if (strcmp(line, want) != 0)
        return false;

    if (m->seen & flag)
    {
        set_error(error, size, "manifest: duplicate line '%s'", line);
        return false;
    }

    m->seen |= flag;
    return true;
}

static PredictorCode read_manifest(const char *path, Manifest *m, char *error, size_t error_size)
{
    FILE *f = fopen(path, "rb");
    char line[512];
    int number = 0;

    memset(m, 0, sizeof *m);

    if (f == NULL)
    {
        set_error(error, error_size, "Cannot open the manifest %s.", path);
        return PRED_E_MODEL_MISSING;
    }

    while (fgets(line, sizeof line, f) != NULL)
    {
        size_t n = strlen(line);

        number++;

        if (n > 0 && line[n - 1] != '\n' && !feof(f))
        {
            set_error(error, error_size, "manifest line %d is too long.", number);
            fclose(f);
            return PRED_E_MANIFEST;
        }

        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';

        if (number == 1)
        {
            if (strcmp(line, "stage5_manifest") != 0)
            {
                set_error(error, error_size, "%s is not a Stage 5 manifest.", path);
                fclose(f);
                return PRED_E_MANIFEST;
            }

            m->seen |= K_HEAD;
            continue;
        }

        error[0] = '\0';

        if (take(m, K_CAND, line, "frozen_candidate=C0", error, error_size) || take(m, K_FIRST, line, "first_training_season=1992", error, error_size) ||
            take(m, K_COUNT, line, "inputs=43", error, error_size) || take(m, K_ODDS, line, "odds_used=no", error, error_size) ||
            take(m, K_FINAL, line, "final_evaluation_enabled=no", error, error_size) || take(m, K_LABELS, line, "test_labels_accessed=no", error, error_size) ||
            take(m, K_ROWS, line, "test_rows_loaded=0", error, error_size))
            continue;

        if (error[0] != '\0')
        {
            fclose(f);
            return PRED_E_MANIFEST;
        }

        if (strncmp(line, "input=", 6) == 0)
        {
            int index = -1;
            char name[80] = { 0 };

            if (sscanf(line + 6, "%d:%79s", &index, name) != 2 || index != m->inputs_seen || index >= PRED_INPUTS || strcmp(name, s5_frozen_name(index)) != 0)
            {
                set_error(error, error_size, "manifest: input line '%s' is not frozen input %d (%s).", line, m->inputs_seen, s5_frozen_name(m->inputs_seen));
                fclose(f);
                return PRED_E_MANIFEST;
            }

            m->inputs_seen++;
        }
        else if (strncmp(line, "lambda=", 7) == 0)
        {
            char *end;

            if (m->seen & K_LAMBDA)
            {
                set_error(error, error_size, "manifest: duplicate lambda.");
                fclose(f);
                return PRED_E_MANIFEST;
            }

            m->lambda = strtod(line + 7, &end);

            if (end == line + 7 || *end != '\0' || !isfinite(m->lambda) || m->lambda < 0)
            {
                set_error(error, error_size, "manifest: bad lambda '%s'.", line + 7);
                fclose(f);
                return PRED_E_MANIFEST;
            }

            m->seen |= K_LAMBDA;
        }
        else if (strncmp(line, "model_fingerprint_fnv1a64=", 26) == 0)
        {
            if ((m->seen & K_FP) || !parse_hex16(line + 26, &m->fingerprint))
            {
                set_error(error, error_size, "manifest: bad or duplicate fingerprint.");
                fclose(f);
                return PRED_E_MANIFEST;
            }

            m->seen |= K_FP;
        }
        else if (strncmp(line, "frozen_candidate=", 17) == 0 || strncmp(line, "first_training_season=", 22) == 0 || strncmp(line, "inputs=", 7) == 0 ||
                 strncmp(line, "odds_used=", 10) == 0 || strncmp(line, "final_evaluation_enabled=", 25) == 0 ||
                 strncmp(line, "test_labels_accessed=", 21) == 0 || strncmp(line, "test_rows_loaded=", 17) == 0)
        {
            set_error(error, error_size, "manifest: unexpected value in '%s'.", line);
            fclose(f);
            return PRED_E_MANIFEST;
        }
        /* other lines (protocol text, row counts, per-season counts) are informational */
    }

    fclose(f);

    if ((m->seen & (K_HEAD | K_CAND | K_FIRST | K_COUNT | K_ODDS | K_FINAL | K_LABELS | K_ROWS | K_LAMBDA | K_FP)) !=
            (K_HEAD | K_CAND | K_FIRST | K_COUNT | K_ODDS | K_FINAL | K_LABELS | K_ROWS | K_LAMBDA | K_FP) || m->inputs_seen != PRED_INPUTS)
    {
        set_error(error, error_size, "manifest %s is incomplete (%d of %d input lines).", path, m->inputs_seen, PRED_INPUTS);
        return PRED_E_MANIFEST;
    }

    return PRED_OK;
}

static bool is_frozen_layout(const Ml2Model *model)
{
    if (model->set.count != PRED_INPUTS || model->pre.count != PRED_INPUTS || model->regression.features != PRED_INPUTS)
        return false;

    for (int j = 0; j < PRED_INPUTS; j++)
        if (model->set.input[j] != j)
            return false;

    return true;
}

void predictor_close(Predictor *predictor)
{
    memset(predictor, 0, sizeof *predictor);
}

PredictorCode predictor_open_files(Predictor *predictor, const char *model_path, const char *manifest_path, char *error, size_t error_size)
{
    Manifest manifest;
    Ml2Model model;
    unsigned long long before = 0, after = 0;
    char message[300] = { 0 };
    PredictorCode code;
    FILE *probe;

    memset(predictor, 0, sizeof *predictor);

    if (model_path == NULL || manifest_path == NULL || model_path[0] == '\0' || manifest_path[0] == '\0')
    {
        set_error(error, error_size, "The model and manifest paths are needed.");
        return PRED_E_ARGUMENT;
    }

    if (strlen(model_path) >= sizeof predictor->model_path || strlen(manifest_path) >= sizeof predictor->manifest_path)
    {
        set_error(error, error_size, "The model path is too long.");
        return PRED_E_ARGUMENT;
    }

    probe = fopen(model_path, "rb");
    if (probe == NULL)
    {
        set_error(error, error_size, "The frozen model %s is missing. Run stage5_tool --prepare first.", model_path);
        return PRED_E_MODEL_MISSING;
    }
    fclose(probe);

    code = read_manifest(manifest_path, &manifest, message, sizeof message);
    if (code != PRED_OK)
    {
        set_error(error, error_size, "%s", message);
        return code;
    }

    /* the code's own copy of the frozen configuration must agree with Stage 4's C0 and the ML2 odds-free set */
    if (s5_verify_frozen(message, sizeof message) != 0)
    {
        set_error(error, error_size, "This build does not agree with the frozen configuration: %s", message);
        return PRED_E_MODEL_INVALID;
    }

    if (s5_fingerprint_file(model_path, &before) != 0)
    {
        set_error(error, error_size, "Cannot read the frozen model %s.", model_path);
        return PRED_E_MODEL_MISSING;
    }

    if (before != manifest.fingerprint)
    {
        set_error(error, error_size, "The model file %s does not match the manifest fingerprint (file %016llx, manifest %016llx): it was modified or replaced.",
                  model_path, before, manifest.fingerprint);
        return PRED_E_FINGERPRINT;
    }

    if (ml2_model_load(model_path, &model, message, sizeof message) != 0)
    {
        set_error(error, error_size, "The model file is corrupt: %s", message);
        return PRED_E_MODEL_INVALID;
    }

    /* the file must not have changed between the check and the load */
    if (s5_fingerprint_file(model_path, &after) != 0 || after != before)
    {
        set_error(error, error_size, "The model file changed while it was being loaded.");
        return PRED_E_FINGERPRINT;
    }

    if (!is_frozen_layout(&model))
    {
        set_error(error, error_size, "The model does not use the 43 frozen inputs 0..42 in order.");
        return PRED_E_MODEL_INVALID;
    }

    if (strcmp(model.label, PRED_FROZEN_LABEL) != 0 || strcmp(model.trained_on, "train+validation") != 0 || model.last_season != S4_LAST_ALLOWED_SEASON)
    {
        set_error(error, error_size, "The model is not the frozen Stage 5 model (label %s, trained on %s, last season %d).", model.label, model.trained_on, model.last_season);
        return PRED_E_MODEL_INVALID;
    }

    if (model.lambda != manifest.lambda)
    {
        set_error(error, error_size, "The model's lambda (%.17g) differs from the manifest's (%.17g).", model.lambda, manifest.lambda);
        return PRED_E_MANIFEST;
    }

    predictor->model = model;
    predictor->fingerprint = before;
    snprintf(predictor->model_path, sizeof predictor->model_path, "%s", model_path);
    snprintf(predictor->manifest_path, sizeof predictor->manifest_path, "%s", manifest_path);
    predictor->ready = true;
    return PRED_OK;
}

PredictorCode predictor_open(Predictor *predictor, const char *prefix, char *error, size_t error_size)
{
    char model_path[600], manifest_path[600];

    if (prefix == NULL || prefix[0] == '\0')
        prefix = PRED_DEFAULT_PREFIX;

    if (snprintf(model_path, sizeof model_path, "%s_frozen_model.txt", prefix) >= (int)sizeof model_path ||
        snprintf(manifest_path, sizeof manifest_path, "%s_manifest.txt", prefix) >= (int)sizeof manifest_path)
    {
        memset(predictor, 0, sizeof *predictor);
        set_error(error, error_size, "The model prefix is too long.");
        return PRED_E_ARGUMENT;
    }

    return predictor_open_files(predictor, model_path, manifest_path, error, error_size);
}

/* ------------------------------------------------------------------ */
/* inference                                                          */
/* ------------------------------------------------------------------ */

PredictorCode predictor_predict_wide(const Ml2Model *model, const double wide[PRED_INPUTS], Prediction *out, char *error, size_t error_size)
{
    double raw[ML2_WIDE], p[PRED_CLASSES], sum = 0.0;
    int best = 0;

    memset(out, 0, sizeof *out);

    if (model == NULL || wide == NULL || !is_frozen_layout(model))
    {
        set_error(error, error_size, "The model does not use the 43 frozen inputs 0..42 in order.");
        return model == NULL || wide == NULL ? PRED_E_ARGUMENT : PRED_E_MODEL_INVALID;
    }

    for (int j = 0; j < ML2_WIDE; j++)
        raw[j] = NAN;

    for (int j = 0; j < PRED_INPUTS; j++)
    {
        if (isinf(wide[j]))
        {
            set_error(error, error_size, "Input %d (%s) is infinite.", j, s5_frozen_name(j));
            return PRED_E_FEATURES;
        }

        raw[j] = wide[j];

        if (isnan(wide[j]))
            out->imputed[out->imputed_count++] = j;
    }

    ml2_model_proba(model, raw, p);

    for (int k = 0; k < PRED_CLASSES; k++)
    {
        if (!isfinite(p[k]) || p[k] < 0.0 || p[k] > 1.0)
        {
            set_error(error, error_size, "The probability of class %d is %g: the model produced a non-finite or out-of-range value.", k, p[k]);
            memset(out, 0, sizeof *out);
            return PRED_E_NUMERIC;
        }

        sum += p[k];

        if (p[k] > p[best])
            best = k;
    }

    /*
     * Softmax outputs sum to 1 up to rounding. With extreme scores (|z| around 1e8) the subtraction z - log-sum-exp
     * loses digits and the sum can be off by 1e-8; that is rounding, not a broken model, so such a sum is divided out.
     * A sum further from 1 than PRED_RAW_SUM_TOLERANCE is refused. After this step the sum is within PRED_SUM_TOLERANCE.
     */
    if (!(fabs(sum - 1.0) <= PRED_RAW_SUM_TOLERANCE))
    {
        set_error(error, error_size, "The probabilities sum to %.12f, not 1 within %g.", sum, PRED_RAW_SUM_TOLERANCE);
        memset(out, 0, sizeof *out);
        return PRED_E_NUMERIC;
    }

    {
        const double total = p[0] + p[1] + p[2];

        sum = 0.0;
        for (int k = 0; k < PRED_CLASSES; k++)
        {
            p[k] /= total;
            sum += p[k];
        }
    }

    if (!(fabs(sum - 1.0) <= PRED_SUM_TOLERANCE))
    {
        set_error(error, error_size, "The normalised probabilities sum to %.12f, not 1 within %g.", sum, PRED_SUM_TOLERANCE);
        memset(out, 0, sizeof *out);
        return PRED_E_NUMERIC;
    }

    best = 0;
    for (int k = 1; k < PRED_CLASSES; k++)
        if (p[k] > p[best])
            best = k;

    memcpy(out->p, p, sizeof p);
    out->predicted_class = best;
    out->model_last_season = model->last_season;
    return PRED_OK;
}

static bool valid_date(const char *s)
{
    int month, day;

    if (s == NULL || strlen(s) != 10 || s[4] != '-' || s[7] != '-')
        return false;

    for (int i = 0; i < 10; i++)
        if (i != 4 && i != 7 && !isdigit((unsigned char)s[i]))
            return false;

    month = (s[5] - '0') * 10 + (s[6] - '0');
    day = (s[8] - '0') * 10 + (s[9] - '0');
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

static int season_of(const char *date)
{
    int year = (date[0] - '0') * 1000 + (date[1] - '0') * 100 + (date[2] - '0') * 10 + (date[3] - '0');
    int month = (date[5] - '0') * 10 + (date[6] - '0');

    return month >= 7 ? year : year - 1;
}

static int g_column[PRED_INPUTS];
static bool g_column_ready;

static bool init_columns(void)
{
    if (g_column_ready)
        return true;

    for (int i = 0; i < PRED_INPUTS; i++)
    {
        g_column[i] = -1;

        for (int c = 0; c < FEATURE2_COLUMN_COUNT; c++)
            if (strcmp(feature2_column_name(c), s5_frozen_name(i)) == 0)
                g_column[i] = c;

        if (g_column[i] < 0)
            return false;
    }

    g_column_ready = true;
    return true;
}

PredictorCode predictor_build_features(const Match history[], size_t count, const char *home, const char *away, const char *date,
                                       double wide[PRED_INPUTS], int *home_previous, int *away_previous, char *error, size_t error_size)
{
    HistoricalMatch *list = NULL;
    FeatureRowV2 *rows = NULL;
    size_t used = 0, built = 0, target = (size_t)-1;
    bool home_seen = false, away_seen = false;
    char message[300] = { 0 };
    PredictorCode code = PRED_E_ARGUMENT;

    if (home == NULL || away == NULL || home[0] == '\0' || away[0] == '\0' || strlen(home) >= TEAM_NAME_SIZE || strlen(away) >= TEAM_NAME_SIZE)
    {
        set_error(error, error_size, "Two team names are needed.");
        return PRED_E_ARGUMENT;
    }

    if (strcmp(home, away) == 0)
    {
        set_error(error, error_size, "A team cannot play against itself.");
        return PRED_E_ARGUMENT;
    }

    if (!valid_date(date))
    {
        set_error(error, error_size, "The date must be written YYYY-MM-DD.");
        return PRED_E_ARGUMENT;
    }

    if (history == NULL && count > 0)
    {
        set_error(error, error_size, "No history.");
        return PRED_E_ARGUMENT;
    }

    if (!init_columns())
    {
        set_error(error, error_size, "The feature columns of the frozen model are not available in this build.");
        return PRED_E_MODEL_INVALID;
    }

    list = calloc(count + 1, sizeof *list);

    if (list == NULL)
    {
        set_error(error, error_size, "Out of memory.");
        return PRED_E_MEMORY;
    }

    for (size_t i = 0; i < count; i++)
    {
        const Match *m = &history[i];
        HistoricalMatch *h;

        if (!m->has_score || strcmp(m->status, "final") != 0)
            continue;                                   /* not finished: never an input */

        /* the date must be checked BEFORE it is compared: "bad-date" would sort after every real date and be skipped silently */
        if (valid_date(m->date) && strcmp(m->date, date) >= 0)
            continue;                                   /* same day or later: never an input */

        if (!valid_date(m->date) || m->home_score < 0 || m->away_score < 0 || m->home_team[0] == '\0' || m->away_team[0] == '\0')
        {
            set_error(error, error_size, "History match %zu (%s) has an invalid date, score or team.", i, m->game_id);
            code = PRED_E_ARGUMENT;
            goto done;
        }

        h = &list[used];
        snprintf(h->match_id, sizeof h->match_id, "h%07zu", used);
        h->season_start = m->season > 0 ? m->season : season_of(m->date);
        snprintf(h->date, sizeof h->date, "%s", m->date);
        snprintf(h->home_team, sizeof h->home_team, "%s", m->home_team);
        snprintf(h->away_team, sizeof h->away_team, "%s", m->away_team);
        h->home_goals = m->home_score;
        h->away_goals = m->away_score;
        h->result = m->home_score > m->away_score ? 'H' : m->home_score < m->away_score ? 'A' : 'D';
        h->ht_home_goals = h->ht_away_goals = HIST_MISSING;
        h->home_shots = h->away_shots = h->home_shots_on_target = h->away_shots_on_target = HIST_MISSING;
        h->home_fouls = h->away_fouls = h->home_corners = h->away_corners = h->home_yellow = h->away_yellow = h->home_red = h->away_red = HIST_MISSING;
        h->attendance = HIST_MISSING;
        h->has_odds = false;                            /* odds are never carried */

        home_seen = home_seen || strcmp(m->home_team, home) == 0 || strcmp(m->away_team, home) == 0;
        away_seen = away_seen || strcmp(m->home_team, away) == 0 || strcmp(m->away_team, away) == 0;
        used++;
    }

    if (!home_seen || !away_seen)
    {
        set_error(error, error_size, "The team '%s' does not occur in the history before %s.", !home_seen ? home : away, date);
        code = PRED_E_UNKNOWN_TEAM;
        goto done;
    }

    /*
     * The target match: appended on its own date. The builder computes every row's features from matches on
     * strictly earlier dates only, and a result enters the state only after the features of its date are
     * computed, so this placeholder result can influence nothing, and nothing after it exists.
     */
    {
        HistoricalMatch *t = &list[used];

        snprintf(t->match_id, sizeof t->match_id, "zz-target");
        t->season_start = season_of(date);
        snprintf(t->date, sizeof t->date, "%s", date);
        snprintf(t->home_team, sizeof t->home_team, "%s", home);
        snprintf(t->away_team, sizeof t->away_team, "%s", away);
        t->home_goals = t->away_goals = 0;
        t->result = 'D';
        t->ht_home_goals = t->ht_away_goals = HIST_MISSING;
        t->home_shots = t->away_shots = t->home_shots_on_target = t->away_shots_on_target = HIST_MISSING;
        t->home_fouls = t->away_fouls = t->home_corners = t->away_corners = t->home_yellow = t->away_yellow = t->home_red = t->away_red = HIST_MISSING;
        t->attendance = HIST_MISSING;
        t->has_odds = false;
    }

    if (feature2_build(list, used + 1, &rows, &built, NULL, message, sizeof message) != 0)
    {
        set_error(error, error_size, "The features cannot be built: %s", message);
        code = PRED_E_FEATURES;
        goto done;
    }

    for (size_t i = 0; i < built; i++)
        if (strcmp(rows[i].v1.match_id, "zz-target") == 0)
            target = i;

    if (target == (size_t)-1)
    {
        set_error(error, error_size, "Internal error: the target row was not built.");
        code = PRED_E_FEATURES;
        goto done;
    }

    if (home_previous != NULL)
        *home_previous = rows[target].v1.h_n5;
    if (away_previous != NULL)
        *away_previous = rows[target].v1.a_n5;

    if (!feature2_is_usable(&rows[target]))
    {
        set_error(error, error_size, "Not enough history before %s: %s has %d previous match(es) and %s has %d; both need at least %d. No prediction is made.", date,
                  home, rows[target].v1.h_n5, away, rows[target].v1.a_n5, PRED_MIN_HISTORY);
        code = PRED_E_HISTORY;
        goto done;
    }

    for (int i = 0; i < PRED_INPUTS; i++)
    {
        double v;
        wide[i] = feature2_value(&rows[target], g_column[i], &v) ? v : NAN;
    }

    code = PRED_OK;

done:
    free(list);
    free(rows);
    return code;
}

PredictorCode predictor_predict(const Predictor *predictor, const Match history[], size_t count, const char *home, const char *away,
                                const char *date, Prediction *out, char *error, size_t error_size)
{
    double wide[PRED_INPUTS];
    int hp = 0, ap = 0;
    PredictorCode code;

    memset(out, 0, sizeof *out);

    if (predictor == NULL || !predictor->ready)
    {
        set_error(error, error_size, "The frozen model is not ready; predictions are not allowed.");
        return PRED_E_NOT_READY;
    }

    code = predictor_build_features(history, count, home, away, date, wide, &hp, &ap, error, error_size);

    if (code != PRED_OK)
        return code;

    code = predictor_predict_wide(&predictor->model, wide, out, error, error_size);

    if (code != PRED_OK)
        return code;

    snprintf(out->home_team, sizeof out->home_team, "%s", home);
    snprintf(out->away_team, sizeof out->away_team, "%s", away);
    snprintf(out->date, sizeof out->date, "%s", date);
    out->home_previous = hp;
    out->away_previous = ap;
    out->model_fingerprint = predictor->fingerprint;
    return PRED_OK;
}

/* ------------------------------------------------------------------ */
/* JSON                                                               */
/* ------------------------------------------------------------------ */

typedef struct
{
    char *buffer;
    size_t size, length;
    bool overflow;
} Out;

static void put(Out *o, const char *fmt, ...)
{
    va_list args;
    int n;

    if (o->overflow)
        return;

    va_start(args, fmt);
    n = vsnprintf(o->buffer + o->length, o->size - o->length, fmt, args);
    va_end(args);

    if (n < 0 || (size_t)n >= o->size - o->length)
    {
        o->overflow = true;
        return;
    }

    o->length += (size_t)n;
}

static void put_string(Out *o, const char *s)
{
    put(o, "\"");

    for (; *s; s++)
    {
        unsigned char c = (unsigned char)*s;

        if (c == '"')
            put(o, "\\\"");
        else if (c == '\\')
            put(o, "\\\\");
        else if (c == '\n')
            put(o, "\\n");
        else if (c == '\r')
            put(o, "\\r");
        else if (c == '\t')
            put(o, "\\t");
        else if (c < 0x20)
            put(o, "\\u%04x", c);
        else
            put(o, "%c", c);
    }

    put(o, "\"");
}

static int finish(Out *o)
{
    return o->overflow ? -1 : (int)o->length;
}

static Out start(char *buffer, size_t size)
{
    Out o = { buffer, size, 0, false };

    if (size > 0)
        buffer[0] = '\0';
    else
        o.overflow = true;

    return o;
}

static void put_error_object(Out *o, PredictorCode code, const char *message)
{
    put(o, "\"error\":{\"code\":");
    put_string(o, predictor_code_name(code));
    put(o, ",\"message\":");
    put_string(o, message != NULL ? message : "");
    put(o, "}");
}

int predictor_error_json(PredictorCode code, const char *message, char *buffer, size_t size)
{
    Out o = start(buffer, size);

    put(&o, "{\"ok\":false,");
    put_error_object(&o, code, message);
    put(&o, "}");
    return finish(&o);
}

int prediction_to_json(const Prediction *p, char *buffer, size_t size)
{
    Out o = start(buffer, size);

    put(&o, "{\"ok\":true,\"model\":{\"candidate\":\"C0\",\"inputs\":%d,\"trained_through_season\":%d,\"fingerprint\":\"%016llx\",\"uses_odds\":false},",
        PRED_INPUTS, p->model_last_season, p->model_fingerprint);
    put(&o, "\"match\":{\"home_team\":");
    put_string(&o, p->home_team);
    put(&o, ",\"away_team\":");
    put_string(&o, p->away_team);
    put(&o, ",\"date\":");
    put_string(&o, p->date);
    put(&o, "},\"probabilities\":{\"home\":%.9f,\"draw\":%.9f,\"away\":%.9f},", p->p[0], p->p[1], p->p[2]);
    put(&o, "\"most_likely_outcome\":\"%s\",", prediction_class_name(p->predicted_class));
    put(&o, "\"history\":{\"home_previous_matches\":%d,\"away_previous_matches\":%d},\"imputed_inputs\":[", p->home_previous, p->away_previous);

    for (int i = 0; i < p->imputed_count; i++)
    {
        if (i > 0)
            put(&o, ",");
        put_string(&o, s5_frozen_name(p->imputed[i]));
    }

    put(&o, "],\"note\":\"A model probability for a match that has not been played. It is not a result and is not stored as one.\"}");
    return finish(&o);
}

int predictor_status_json(const Predictor *predictor, PredictorCode code, const char *message, char *buffer, size_t size)
{
    Out o = start(buffer, size);

    if (predictor != NULL && predictor->ready && code == PRED_OK)
        put(&o, "{\"ready\":true,\"model\":{\"candidate\":\"C0\",\"inputs\":%d,\"trained_through_season\":%d,\"lambda\":%.17g,\"fingerprint\":\"%016llx\",\"uses_odds\":false}}",
            PRED_INPUTS, predictor->model.last_season, predictor->model.lambda, predictor->fingerprint);
    else
    {
        put(&o, "{\"ready\":false,");
        put_error_object(&o, code == PRED_OK ? PRED_E_NOT_READY : code, message);
        put(&o, "}");
    }

    return finish(&o);
}
