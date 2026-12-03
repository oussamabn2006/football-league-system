#ifndef LOGREG_H
#define LOGREG_H

#include <stdbool.h>
#include <stddef.h>

/*
 * Multinomial logistic regression (softmax regression) with L2
 * regularisation, trained by full-batch gradient descent.
 *
 *   z_k = w_k . x + b_k           (k = 0..2: home win, draw, away win)
 *   p_k = exp(z_k) / sum_j exp(z_j)
 *   loss = mean over rows of -log p_(true class)  +  lambda/2 * sum of w^2
 *
 * The biases b_k are not penalised. Weights start at zero and nothing is
 * random, so the same data always gives exactly the same model.
 * Inputs must be standardised by the caller (see ml_dataset.h).
 */

#define LOGREG_CLASSES 3
#define LOGREG_MAX_FEATURES 64

typedef struct
{
    size_t features;
    /* w[k][0..features-1] = weights of class k, w[k][features] = its bias */
    double w[LOGREG_CLASSES][LOGREG_MAX_FEATURES + 1];
} LogregModel;

typedef struct
{
    double lambda;              /* L2 strength (0 = none) */
    double learning_rate;       /* first step size; it is halved automatically if the loss goes up */
    int max_iterations;
    double tolerance;           /* stop when the largest gradient component is below this */
} LogregOptions;

typedef struct
{
    int iterations;
    double loss;                /* final loss, including the penalty */
    double max_gradient;        /* largest gradient component at the end */
    bool converged;             /* false: stopped by max_iterations */
} LogregFit;

LogregOptions logreg_default_options(double lambda);

void logreg_init(LogregModel *model, size_t features);

/* Probabilities of the three classes for one standardised row; they sum to 1. */
void logreg_proba(const LogregModel *model, const double *x, double p[LOGREG_CLASSES]);

/* Most probable class (the lowest index wins a tie). */
int logreg_class(const LogregModel *model, const double *x);

/*
 * Loss over n rows (x is n * features values, y the class of each row) and,
 * if `gradient` is not NULL, its derivative with respect to every weight and bias.
 */
double logreg_loss_and_gradient(
    const LogregModel *model,
    const double *x,
    const int *y,
    size_t n,
    double lambda,
    double gradient[LOGREG_CLASSES][LOGREG_MAX_FEATURES + 1]
);

/* Trains from zero weights. Returns 0, or -1 with a message (no rows, bad class, too many features). */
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
);

#endif