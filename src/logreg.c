#include "logreg.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

LogregOptions logreg_default_options(double lambda)
{
    LogregOptions o;
    o.lambda = lambda;
    o.learning_rate = 0.3;
    o.max_iterations = 3000;
    o.tolerance = 1e-6;
    return o;
}

void logreg_init(LogregModel *model, size_t features)
{
    memset(model, 0, sizeof *model);
    model->features = features;
}

static void scores(const LogregModel *model, const double *x, double z[LOGREG_CLASSES])
{
    for (int k = 0; k < LOGREG_CLASSES; k++)
    {
        double s = model->w[k][model->features];

        for (size_t j = 0; j < model->features; j++)
            s += model->w[k][j] * x[j];

        z[k] = s;
    }
}

/* log(sum exp(z)), computed without overflow */
static double log_sum_exp(const double z[LOGREG_CLASSES])
{
    double top = z[0];

    for (int k = 1; k < LOGREG_CLASSES; k++)
        if (z[k] > top)
            top = z[k];

    double sum = 0;

    for (int k = 0; k < LOGREG_CLASSES; k++)
        sum += exp(z[k] - top);

    return top + log(sum);
}

void logreg_proba(const LogregModel *model, const double *x, double p[LOGREG_CLASSES])
{
    double z[LOGREG_CLASSES];
    scores(model, x, z);
    double lse = log_sum_exp(z);

    for (int k = 0; k < LOGREG_CLASSES; k++)
        p[k] = exp(z[k] - lse);
}

int logreg_class(const LogregModel *model, const double *x)
{
    double z[LOGREG_CLASSES];
    scores(model, x, z);

    int best = 0;

    for (int k = 1; k < LOGREG_CLASSES; k++)
        if (z[k] > z[best])
            best = k;

    return best;
}

double logreg_loss_and_gradient(
    const LogregModel *model,
    const double *x,
    const int *y,
    size_t n,
    double lambda,
    double gradient[LOGREG_CLASSES][LOGREG_MAX_FEATURES + 1]
)
{
    size_t f = model->features;
    double loss = 0;

    if (gradient != NULL)
        memset(gradient, 0, LOGREG_CLASSES * (LOGREG_MAX_FEATURES + 1) * sizeof(double));

    for (size_t i = 0; i < n; i++)
    {
        const double *row = &x[i * f];
        double z[LOGREG_CLASSES];
        scores(model, row, z);
        double lse = log_sum_exp(z);

        loss += lse - z[y[i]];

        if (gradient != NULL)
        {
            for (int k = 0; k < LOGREG_CLASSES; k++)
            {
                double error = exp(z[k] - lse) - (k == y[i] ? 1.0 : 0.0);

                for (size_t j = 0; j < f; j++)
                    gradient[k][j] += error * row[j];

                gradient[k][f] += error;
            }
        }
    }

    loss /= n > 0 ? (double)n : 1.0;

    double penalty = 0;

    for (int k = 0; k < LOGREG_CLASSES; k++)
        for (size_t j = 0; j < f; j++)
            penalty += model->w[k][j] * model->w[k][j];

    loss += 0.5 * lambda * penalty;

    if (gradient != NULL)
    {
        double inverse = 1.0 / (n > 0 ? (double)n : 1.0);

        for (int k = 0; k < LOGREG_CLASSES; k++)
        {
            for (size_t j = 0; j <= f; j++)
                gradient[k][j] *= inverse;

            for (size_t j = 0; j < f; j++)
                gradient[k][j] += lambda * model->w[k][j];
        }
    }

    return loss;
}

static double largest_component(const LogregModel *model, double g[LOGREG_CLASSES][LOGREG_MAX_FEATURES + 1])
{
    double m = 0;

    for (int k = 0; k < LOGREG_CLASSES; k++)
        for (size_t j = 0; j <= model->features; j++)
            if (fabs(g[k][j]) > m)
                m = fabs(g[k][j]);

    return m;
}

static void set_error(char *error, size_t size, const char *text)
{
    if (error != NULL && size > 0)
        snprintf(error, size, "%s", text);
}

int logreg_train(
    LogregModel *model,
    const double *x,
    const int *y,
    size_t n,
    size_t features,
    const LogregOptions *options,
    LogregFit *fit,
    char *error,
    size_t error_size
)
{
    LogregFit local;

    if (fit == NULL)
        fit = &local;

    memset(fit, 0, sizeof *fit);
    logreg_init(model, features);

    if (n == 0 || x == NULL || y == NULL || options == NULL)
    {
        set_error(error, error_size, "No training rows.");
        return -1;
    }

    if (features == 0 || features > LOGREG_MAX_FEATURES)
    {
        set_error(error, error_size, "Unsupported number of features.");
        return -1;
    }

    if (options->lambda < 0 || options->learning_rate <= 0 || options->max_iterations < 1)
    {
        set_error(error, error_size, "Bad training options.");
        return -1;
    }

    for (size_t i = 0; i < n; i++)
    {
        if (y[i] < 0 || y[i] >= LOGREG_CLASSES)
        {
            set_error(error, error_size, "A training row has a class outside 0..2.");
            return -1;
        }
    }

    double learning_rate = options->learning_rate;
    double gradient[LOGREG_CLASSES][LOGREG_MAX_FEATURES + 1];
    double previous_gradient[LOGREG_CLASSES][LOGREG_MAX_FEATURES + 1];
    LogregModel previous = *model;
    double previous_loss = 0;
    double loss = logreg_loss_and_gradient(model, x, y, n, options->lambda, gradient);

    for (int iteration = 0; iteration < options->max_iterations; iteration++)
    {
        fit->iterations = iteration;
        fit->loss = loss;
        fit->max_gradient = largest_component(model, gradient);

        if (fit->max_gradient < options->tolerance)
        {
            fit->converged = true;
            return 0;
        }

        previous = *model;
        previous_loss = loss;
        memcpy(previous_gradient, gradient, sizeof gradient);

        /* step; if the loss goes up, go back and use half the step size */
        for (int halvings = 0; halvings < 40; halvings++)
        {
            for (int k = 0; k < LOGREG_CLASSES; k++)
                for (size_t j = 0; j <= features; j++)
                    model->w[k][j] = previous.w[k][j] - learning_rate * previous_gradient[k][j];

            loss = logreg_loss_and_gradient(model, x, y, n, options->lambda, gradient);

            if (loss <= previous_loss + 1e-15)
                break;

            learning_rate *= 0.5;
        }

        if (loss > previous_loss)       /* no improvement possible: keep the better point */
        {
            *model = previous;
            fit->loss = previous_loss;
            fit->converged = true;
            return 0;
        }
    }

    fit->iterations = options->max_iterations;
    fit->loss = loss;
    fit->max_gradient = largest_component(model, gradient);
    fit->converged = fit->max_gradient < options->tolerance;
    return 0;
}