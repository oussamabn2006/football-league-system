#include "ml2_pipeline.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Ml2PipelineOptions ml2_default_pipeline_options(void)
{
    static const double GRID[] = {0.0, 1e-4, 1e-3, 1e-2, 1e-1, 1.0};
    Ml2PipelineOptions o;

    o.lambdas = GRID;
    o.lambda_count = sizeof GRID / sizeof GRID[0];
    o.training = logreg_default_options(0.0);
    o.selection_last_season = 2018;
    return o;
}

static void set_error(char *error, size_t size, const char *text)
{
    if (error != NULL && size > 0)
        snprintf(error, size, "%s", text);
}

void ml2_experiment_free(Ml2Experiment *r)
{
    free(r->validation_index);
    free(r->validation_y);
    free(r->validation_season);
    free(r->validation_day);
    free(r->validation_predicted);
    free(r->validation_proba);
    free(r->test_y);
    free(r->test_predicted);
    free(r->test_proba);
    memset(r, 0, sizeof *r);
}

static int predict_all(const LogregModel *model, const double *x, size_t n, int **predicted, double **proba)
{
    *predicted = malloc((n > 0 ? n : 1) * sizeof **predicted);
    *proba = malloc((n > 0 ? n : 1) * 3 * sizeof **proba);

    if (*predicted == NULL || *proba == NULL)
    {
        free(*predicted);
        free(*proba);
        *predicted = NULL;
        *proba = NULL;
        return -1;
    }

    for (size_t i = 0; i < n; i++)
    {
        logreg_proba(model, &x[i * model->features], &(*proba)[i * 3]);
        (*predicted)[i] = logreg_class(model, &x[i * model->features]);
    }

    return 0;
}

/* Metrics of the rows with lo <= season <= hi. Returns the number of rows (0: metrics not computed). */
static size_t metrics_for_seasons(MlMetrics *m, const int *y, const int *season, const int *predicted, const double *proba, size_t n, int lo, int hi)
{
    int *yy = malloc((n > 0 ? n : 1) * sizeof *yy), *pp = malloc((n > 0 ? n : 1) * sizeof *pp);
    double *qq = malloc((n > 0 ? n : 1) * 3 * sizeof *qq);
    size_t k = 0;

    memset(m, 0, sizeof *m);

    if (yy != NULL && pp != NULL && qq != NULL)
    {
        for (size_t i = 0; i < n; i++)
        {
            if (season[i] < lo || season[i] > hi)
                continue;

            yy[k] = y[i];
            pp[k] = predicted[i];
            memcpy(&qq[k * 3], &proba[i * 3], 3 * sizeof(double));
            k++;
        }

        if (k > 0 && ml_metrics_compute(m, yy, pp, qq, k) != 0)
            k = 0;
    }

    free(yy);
    free(pp);
    free(qq);
    return k;
}

static void seasons_of(const Ml2Matrix *const mats[], size_t count, int *first, int *last)
{
    bool any = false;

    *first = *last = 0;

    for (size_t p = 0; p < count; p++)
    {
        for (size_t i = 0; i < mats[p]->n; i++)
        {
            int s = mats[p]->season[i];

            if (!any || s < *first)
                *first = s;

            if (!any || s > *last)
                *last = s;

            any = true;
        }
    }
}

int ml2_run_experiment(
    const Ml2Data parts[SPLIT_COUNT],
    const Ml2FeatureSet *set,
    bool final,
    const Ml2PipelineOptions *options,
    Ml2Experiment *result,
    char *error,
    size_t error_size)
{
    memset(result, 0, sizeof *result);
    result->final = final;

    if (error != NULL && error_size > 0)
        error[0] = '\0';

    const Ml2Data *train = &parts[SPLIT_TRAIN];
    const Ml2Data *validation = &parts[SPLIT_VALIDATION];
    const Ml2Data *test = &parts[SPLIT_TEST];
    bool odds = ml2_feature_set_uses_odds(set);

    if (set->count < 1 || set->count > LOGREG_MAX_FEATURES)
    {
        set_error(error, error_size, "The feature set must have between 1 and 64 inputs.");
        return -1;
    }

    if (options->lambda_count == 0 || options->lambda_count > ML2_MAX_GRID)
    {
        set_error(error, error_size, "The lambda grid must have between 1 and 16 values.");
        return -1;
    }

    if (final && test->count == 0)
    {
        set_error(error, error_size, "The test set is empty (it was not loaded, or the final run is not allowed).");
        return -1;
    }

    Ml2Pre pre;
    Ml2Matrix train_m = {0}, val_m = {0}, test_m = {0}, both_m = {0};
    double *val_proba = NULL, *best_val_proba = NULL, *p_fit = NULL, *q_test = NULL;
    int *val_pred = NULL, *best_val_pred = NULL, *p_pred = NULL;
    int rc = -1;
    char message[200];
    const Ml2Data *train_only[] = { train };
    LogregModel best_model;
    LogregFit best_fit;
    size_t f = (size_t)set->count;

    /* 1. preprocessing from TRAIN only */
    if (ml2_fit_pre(&pre, set, train_only, 1) != 0)
    {
        set_error(error, error_size, "No training rows for this feature set.");
        return -1;
    }

    if (ml2_matrix(&pre, set, train, &train_m) != 0 || ml2_matrix(&pre, set, validation, &val_m) != 0)
    {
        set_error(error, error_size, "Out of memory.");
        goto done;
    }

    result->train_rows = train_m.n;
    result->validation_rows = val_m.n;
    result->train_rows_without_odds = odds ? train->count - train_m.n : 0;
    result->validation_rows_without_odds = odds ? validation->count - val_m.n : 0;

    if (train_m.n == 0 || val_m.n == 0)
    {
        set_error(error, error_size, "The training and validation sets must not be empty.");
        goto done;
    }

    for (size_t i = 0; i < val_m.n; i++)
    {
        if (val_m.season[i] <= options->selection_last_season)
            result->selection_rows++;
        else
            result->confirmation_rows++;
    }

    if (result->selection_rows == 0)
    {
        set_error(error, error_size, "No validation rows to select the lambda on.");
        goto done;
    }

    /* 2 + 3. grid on the selection rows */
    for (size_t g = 0; g < options->lambda_count; g++)
    {
        LogregOptions training = options->training;
        LogregModel model;
        LogregFit fit;
        MlMetrics m;

        training.lambda = options->lambdas[g];

        if (logreg_train(&model, train_m.x, train_m.y, train_m.n, f, &training, &fit, message, sizeof message) != 0)
        {
            set_error(error, error_size, message);
            goto done;
        }

        if (predict_all(&model, val_m.x, val_m.n, &val_pred, &val_proba) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        if (metrics_for_seasons(&m, val_m.y, val_m.season, val_pred, val_proba, val_m.n, -1000000, options->selection_last_season) == 0)
        {
            set_error(error, error_size, "Cannot measure the selection rows.");
            goto done;
        }

        Ml2GridEntry *entry = &result->grid[g];
        entry->lambda = options->lambdas[g];
        entry->train_log_loss = logreg_loss_and_gradient(&model, train_m.x, train_m.y, train_m.n, 0.0, NULL);
        entry->selection_log_loss = m.log_loss;
        entry->selection_accuracy = m.accuracy;
        entry->selection_macro_f1 = m.macro_f1;
        entry->iterations = fit.iterations;
        entry->converged = fit.converged;
        result->grid_count = g + 1;

        if (g == 0 || m.log_loss < result->grid[result->chosen].selection_log_loss)
        {
            result->chosen = g;
            best_model = model;
            best_fit = fit;
            free(best_val_pred);
            free(best_val_proba);
            best_val_pred = val_pred;
            best_val_proba = val_proba;
            result->selection = m;
        }
        else
        {
            free(val_pred);
            free(val_proba);
        }

        val_pred = NULL;
        val_proba = NULL;
    }

    double chosen_lambda = result->grid[result->chosen].lambda;

    /* 4. the chosen model on the confirmation rows and on all validation rows */
    if (result->confirmation_rows > 0 &&
        metrics_for_seasons(&result->confirmation, val_m.y, val_m.season, best_val_pred, best_val_proba, val_m.n,
                            options->selection_last_season + 1, 1000000) == 0)
    {
        set_error(error, error_size, "Cannot measure the confirmation rows.");
        goto done;
    }

    if (metrics_for_seasons(&result->validation, val_m.y, val_m.season, best_val_pred, best_val_proba, val_m.n, -1000000, 1000000) == 0)
    {
        set_error(error, error_size, "Cannot measure the validation rows.");
        goto done;
    }

    result->validation_index = val_m.index;     /* ownership moves to the result */
    result->validation_y = val_m.y;
    result->validation_season = val_m.season;
    result->validation_day = val_m.day;
    val_m.index = NULL; val_m.y = NULL; val_m.season = NULL; val_m.day = NULL;
    result->validation_predicted = best_val_pred;
    result->validation_proba = best_val_proba;
    best_val_pred = NULL;
    best_val_proba = NULL;

    if (!final)
    {
        result->model.set = *set;
        result->model.pre = pre;
        result->model.regression = best_model;
        result->model.lambda = chosen_lambda;
        snprintf(result->model.trained_on, sizeof result->model.trained_on, "train");

        const Ml2Matrix *used[] = { &train_m };
        seasons_of(used, 1, &result->model.first_season, &result->model.last_season);
        result->fit = best_fit;

        if (predict_all(&best_model, train_m.x, train_m.n, &p_pred, &p_fit) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        ml_metrics_compute(&result->fit_set, train_m.y, p_pred, p_fit, train_m.n);
        rc = 0;
        goto done;
    }

    /* 5. final: refit on train + validation (lambda is fixed now), then the test set, once */
    {
        const Ml2Data *both[] = { train, validation };
        Ml2Pre final_pre;
        Ml2Matrix tr2 = {0}, va2 = {0};

        if (ml2_fit_pre(&final_pre, set, both, 2) != 0 || ml2_matrix(&final_pre, set, train, &tr2) != 0 ||
            ml2_matrix(&final_pre, set, validation, &va2) != 0)
        {
            ml2_matrix_free(&tr2);
            ml2_matrix_free(&va2);
            set_error(error, error_size, "Cannot fit the final preprocessing.");
            goto done;
        }

        size_t n = tr2.n + va2.n;
        both_m.x = malloc(n * f * sizeof *both_m.x);
        both_m.y = malloc(n * sizeof *both_m.y);
        both_m.season = malloc(n * sizeof *both_m.season);

        if (both_m.x == NULL || both_m.y == NULL || both_m.season == NULL)
        {
            ml2_matrix_free(&tr2);
            ml2_matrix_free(&va2);
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        memcpy(both_m.x, tr2.x, tr2.n * f * sizeof(double));
        memcpy(both_m.x + tr2.n * f, va2.x, va2.n * f * sizeof(double));
        memcpy(both_m.y, tr2.y, tr2.n * sizeof(int));
        memcpy(both_m.y + tr2.n, va2.y, va2.n * sizeof(int));
        memcpy(both_m.season, tr2.season, tr2.n * sizeof(int));
        memcpy(both_m.season + tr2.n, va2.season, va2.n * sizeof(int));
        both_m.n = n;
        ml2_matrix_free(&tr2);
        ml2_matrix_free(&va2);

        LogregOptions training = options->training;
        training.lambda = chosen_lambda;

        if (logreg_train(&result->model.regression, both_m.x, both_m.y, n, f, &training, &result->fit, message, sizeof message) != 0)
        {
            set_error(error, error_size, message);
            goto done;
        }

        result->model.set = *set;
        result->model.pre = final_pre;
        result->model.lambda = chosen_lambda;
        snprintf(result->model.trained_on, sizeof result->model.trained_on, "train+validation");

        const Ml2Matrix *used[] = { &both_m };
        seasons_of(used, 1, &result->model.first_season, &result->model.last_season);

        if (predict_all(&result->model.regression, both_m.x, n, &p_pred, &p_fit) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        ml_metrics_compute(&result->fit_set, both_m.y, p_pred, p_fit, n);

        /* the test set, once */
        if (ml2_matrix(&final_pre, set, test, &test_m) != 0 || test_m.n == 0)
        {
            set_error(error, error_size, "No test rows for this feature set.");
            goto done;
        }

        int *test_pred = NULL;

        if (predict_all(&result->model.regression, test_m.x, test_m.n, &test_pred, &q_test) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        ml_metrics_compute(&result->test, test_m.y, test_pred, q_test, test_m.n);
        result->test_evaluated = true;
        result->test_rows = test_m.n;
        result->test_y = test_m.y;
        test_m.y = NULL;
        result->test_predicted = test_pred;
        result->test_proba = q_test;
        q_test = NULL;
        rc = 0;
    }

done:
    ml2_matrix_free(&train_m);
    ml2_matrix_free(&val_m);
    ml2_matrix_free(&test_m);
    free(both_m.x); free(both_m.y); free(both_m.season);
    free(val_pred); free(val_proba); free(best_val_pred); free(best_val_proba);
    free(p_fit); free(p_pred); free(q_test);

    if (rc != 0)
        ml2_experiment_free(result);

    return rc;
}