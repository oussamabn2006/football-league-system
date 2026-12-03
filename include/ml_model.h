#ifndef ML_MODEL_H
#define ML_MODEL_H

#include "logreg.h"
#include "ml_dataset.h"

/*
 * A trained, ready-to-use model: the preprocessing fitted on the training
 * rows plus the logistic regression. It predicts from a RAW feature row (the
 * 22 model inputs in the order of ml_input_name, NAN for a missing value).
 */

typedef struct
{
    Preprocessor pre;
    LogregModel regression;
    double lambda;
    int first_season, last_season;      /* seasons the model was fitted on */
    char trained_on[64];                /* "train" or "train+validation" */
} MlModel;

/* Probabilities {home win, draw, away win} for one raw row. */
void ml_model_proba(const MlModel *model, const double raw[ML_INPUTS], double p[ML_CLASSES]);

/* Plain-text file (readable, one number per field, exact round trip). 0 or -1. */
int ml_model_save(const char *path, const MlModel *model, char *error, size_t error_size);
int ml_model_load(const char *path, MlModel *model, char *error, size_t error_size);

#endif