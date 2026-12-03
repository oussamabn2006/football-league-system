#ifndef ML2_MODEL_H
#define ML2_MODEL_H

#include "logreg.h"
#include "ml2_dataset.h"

/*
 * A trained version-2 model: the feature set, the preprocessing fitted on the
 * training rows and the logistic regression. It predicts from a RAW wide row
 * (ML2_WIDE values, NAN for a missing value).
 *
 * The plain-text file ("football-logreg-v2") stores the feature NAMES, so a
 * model can only be loaded against inputs that exist, in the order it was trained.
 */
typedef struct
{
    Ml2FeatureSet set;
    Ml2Pre pre;
    LogregModel regression;
    double lambda;
    int first_season, last_season;      /* seasons the model was fitted on */
    char trained_on[64];                /* "train" or "train+validation" */
    char label[64];                     /* free text, no spaces needed */
} Ml2Model;

void ml2_model_proba(const Ml2Model *model, const double wide[ML2_WIDE], double p[LOGREG_CLASSES]);

int ml2_model_save(const char *path, const Ml2Model *model, char *error, size_t error_size);
int ml2_model_load(const char *path, Ml2Model *model, char *error, size_t error_size);

#endif