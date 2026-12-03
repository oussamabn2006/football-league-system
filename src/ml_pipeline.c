#include "ml_pipeline.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ml_baseline.h"

MlPipelineOptions ml_default_pipeline_options(void)
{
    static const double GRID[] = {0.0, 1e-4, 1e-3, 1e-2, 1e-1, 1.0};
    MlPipelineOptions o;
    o.lambdas = GRID;
    o.lambda_count = sizeof GRID / sizeof GRID[0];
    o.training = logreg_default_options(0.0);
    return o;
}

static void set_error(char *error, size_t size, const char *text)
{
    if (error != NULL && size > 0)
        snprintf(error, size, "%s", text);
}

void ml_experiment_free(MlExperiment *r)
{
    free(r->validation_predicted);
    free(r->validation_proba);
    free(r->test_predicted);
    free(r->test_proba);
    memset(r, 0, sizeof *r);
}

/* Predictions and probabilities of a model on already standardised rows. */
static int predict_all(const LogregModel *model, const double *x, size_t n, int **predicted, double **proba)
{
    *predicted = malloc(n * sizeof **predicted);
    *proba = malloc(n * ML_CLASSES * sizeof **proba);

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
        logreg_proba(model, &x[i * ML_INPUTS], &(*proba)[i * ML_CLASSES]);
        (*predicted)[i] = logreg_class(model, &x[i * ML_INPUTS]);
    }

    return 0;
}

static void seasons_of(const MlData *const parts[], size_t count, int *first, int *last)
{
    bool any = false;

    *first = *last = 0;

    for (size_t p = 0; p < count; p++)
    {
        for (size_t i = 0; i < parts[p]->count; i++)
        {
            int s = parts[p]->season[i];

            if (!any || s < *first)
                *first = s;

            if (!any || s > *last)
                *last = s;

            any = true;
        }
    }
}

/* The three baselines on one set of raw rows. */
static int baselines(const MlData *data, const double prior[ML_CLASSES], MlMetrics *home, MlMetrics *prior_metrics, MlMetrics *form)
{
    size_t n = data->count;
    int *predicted = malloc(n * sizeof *predicted);
    double *proba = malloc(n * ML_CLASSES * sizeof *proba);
    int rc = -1;

    if (predicted != NULL && proba != NULL)
    {
        for (size_t i = 0; i < n; i++)
            predicted[i] = 0;

        rc = ml_metrics_compute(home, data->y, predicted, NULL, n);

        int prior_class = ml_baseline_prior_class(prior);

        for (size_t i = 0; i < n; i++)
        {
            predicted[i] = prior_class;
            memcpy(&proba[i * ML_CLASSES], prior, ML_CLASSES * sizeof(double));
        }

        rc |= ml_metrics_compute(prior_metrics, data->y, predicted, proba, n);

        for (size_t i = 0; i < n; i++)
            predicted[i] = ml_baseline_form_class(&data->x[i * ML_INPUTS]);

        rc |= ml_metrics_compute(form, data->y, predicted, NULL, n);
    }

    free(predicted);
    free(proba);
    return rc == 0 ? 0 : -1;
}

int ml_run_experiment(
    const MlData parts[SPLIT_COUNT],
    bool final,
    const MlPipelineOptions *options,
    MlExperiment *result,
    char *error,
    size_t error_size
)
{
    memset(result, 0, sizeof *result);
    result->final = final;

    if (error != NULL && error_size > 0)
        error[0] = '\0';

    const MlData *train = &parts[SPLIT_TRAIN];
    const MlData *validation = &parts[SPLIT_VALIDATION];
    const MlData *test = &parts[SPLIT_TEST];

    if (train->count == 0 || validation->count == 0)
    {
        set_error(error, error_size, "The training and validation sets must not be empty.");
        return -1;
    }

    if (final && test->count == 0)
    {
        set_error(error, error_size, "The test set is empty.");
        return -1;
    }

    if (options->lambda_count == 0 || options->lambda_count > ML_MAX_GRID)
    {
        set_error(error, error_size, "The lambda grid must have between 1 and 16 values.");
        return -1;
    }

    char message[200];
    double *train_x = NULL, *validation_x = NULL;
    Preprocessor pre;
    const MlData *train_only[] = { train };

    /* 1. preprocessing from TRAIN only */
    if (ml_fit_preprocessor(&pre, train_only, 1) != 0)
    {
        set_error(error, error_size, "Cannot fit the preprocessing.");
        return -1;
    }

    train_x = ml_transform(&pre, train);
    validation_x = ml_transform(&pre, validation);

    if (train_x == NULL || validation_x == NULL)
    {
        free(train_x);
        free(validation_x);
        set_error(error, error_size, "Out of memory.");
        return -1;
    }

    /* 2 + 3. grid on validation; keep the model of the best lambda */
    LogregModel best_model;
    LogregFit best_fit;
    int rc = -1;
    double *test_x = NULL, *fit_x = NULL;
    int *fit_y = NULL;

    for (size_t g = 0; g < options->lambda_count; g++)
    {
        LogregOptions training = options->training;
        training.lambda = options->lambdas[g];

        LogregModel model;
        LogregFit fit;

        if (logreg_train(&model, train_x, train->y, train->count, ML_INPUTS, &training, &fit, message, sizeof message) != 0)
        {
            set_error(error, error_size, message);
            goto done;
        }

        int *predicted;
        double *proba;

        if (predict_all(&model, validation_x, validation->count, &predicted, &proba) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        MlMetrics m;
        ml_metrics_compute(&m, validation->y, predicted, proba, validation->count);

        MlGridEntry *entry = &result->grid[g];
        entry->lambda = options->lambdas[g];
        entry->train_log_loss = logreg_loss_and_gradient(&model, train_x, train->y, train->count, 0.0, NULL);
        entry->validation_log_loss = m.log_loss;
        entry->validation_accuracy = m.accuracy;
        entry->validation_macro_f1 = m.macro_f1;
        entry->iterations = fit.iterations;
        entry->converged = fit.converged;
        result->grid_count = g + 1;

        /* strictly lower loss wins: on an exact tie the smaller lambda is kept */
        if (g == 0 || m.log_loss < result->grid[result->chosen].validation_log_loss)
        {
            result->chosen = g;
            best_model = model;
            best_fit = fit;
            free(result->validation_predicted);
            free(result->validation_proba);
            result->validation_predicted = predicted;
            result->validation_proba = proba;
            result->validation = m;
        }
        else
        {
            free(predicted);
            free(proba);
        }
    }

    double chosen_lambda = result->grid[result->chosen].lambda;

    {
        const MlData *base_parts[] = { train };
        ml_baseline_prior(base_parts, 1, result->prior[0]);
    }

    if (baselines(validation, result->prior[0], &result->baseline_home[0], &result->baseline_prior[0], &result->baseline_form[0]) != 0)
    {
        set_error(error, error_size, "Cannot compute the baselines.");
        goto done;
    }

    if (!final)
    {
        result->model.pre = pre;
        result->model.regression = best_model;
        result->model.lambda = chosen_lambda;
        snprintf(result->model.trained_on, sizeof result->model.trained_on, "train");
        {
            const MlData *used[] = { train };
            seasons_of(used, 1, &result->model.first_season, &result->model.last_season);
        }
        result->fit = best_fit;

        int *p;
        double *q;

        if (predict_all(&best_model, train_x, train->count, &p, &q) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        ml_metrics_compute(&result->fit_set, train->y, p, q, train->count);
        free(p);
        free(q);
        rc = 0;
        goto done;
    }

    /* 4. final: refit on train + validation (lambda is fixed now), then the test set, once */
    {
        const MlData *both[] = { train, validation };
        Preprocessor final_pre;

        if (ml_fit_preprocessor(&final_pre, both, 2) != 0)
        {
            set_error(error, error_size, "Cannot fit the final preprocessing.");
            goto done;
        }

        size_t n = train->count + validation->count;
        fit_x = malloc(n * ML_INPUTS * sizeof *fit_x);
        fit_y = malloc(n * sizeof *fit_y);

        if (fit_x == NULL || fit_y == NULL)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        for (size_t i = 0; i < train->count; i++)
        {
            ml_transform_row(&final_pre, &train->x[i * ML_INPUTS], &fit_x[i * ML_INPUTS]);
            fit_y[i] = train->y[i];
        }

        for (size_t i = 0; i < validation->count; i++)
        {
            ml_transform_row(&final_pre, &validation->x[i * ML_INPUTS], &fit_x[(train->count + i) * ML_INPUTS]);
            fit_y[train->count + i] = validation->y[i];
        }

        LogregOptions training = options->training;
        training.lambda = chosen_lambda;

        if (logreg_train(&result->model.regression, fit_x, fit_y, n, ML_INPUTS, &training, &result->fit, message, sizeof message) != 0)
        {
            set_error(error, error_size, message);
            goto done;
        }

        result->model.pre = final_pre;
        result->model.lambda = chosen_lambda;
        snprintf(result->model.trained_on, sizeof result->model.trained_on, "train+validation");
        seasons_of(both, 2, &result->model.first_season, &result->model.last_season);

        int *p;
        double *q;

        if (predict_all(&result->model.regression, fit_x, n, &p, &q) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        ml_metrics_compute(&result->fit_set, fit_y, p, q, n);
        free(p);
        free(q);

        /* the test set: first time it is touched */
        test_x = ml_transform(&final_pre, test);

        if (test_x == NULL || predict_all(&result->model.regression, test_x, test->count, &result->test_predicted, &result->test_proba) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto done;
        }

        ml_metrics_compute(&result->test, test->y, result->test_predicted, result->test_proba, test->count);
        result->test_evaluated = true;

        ml_baseline_prior(both, 2, result->prior[1]);

        if (baselines(test, result->prior[1], &result->baseline_home[1], &result->baseline_prior[1], &result->baseline_form[1]) != 0)
        {
            set_error(error, error_size, "Cannot compute the baselines.");
            result->test_evaluated = false;
            goto done;
        }

        rc = 0;
    }

done:
    free(train_x);
    free(validation_x);
    free(test_x);
    free(fit_x);
    free(fit_y);

    if (rc != 0)
        ml_experiment_free(result);

    return rc;
}