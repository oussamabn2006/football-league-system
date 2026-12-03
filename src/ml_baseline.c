#include "ml_baseline.h"

#include <string.h>

int ml_baseline_prior(const MlData *const parts[], size_t part_count, double prior[ML_CLASSES])
{
    size_t counts[ML_CLASSES] = {0}, total = 0;

    for (size_t p = 0; p < part_count; p++)
    {
        for (size_t i = 0; i < parts[p]->count; i++)
        {
            counts[parts[p]->y[i]]++;
            total++;
        }
    }

    if (total == 0)
        return -1;

    for (int k = 0; k < ML_CLASSES; k++)
        prior[k] = (double)counts[k] / (double)total;

    return 0;
}

int ml_baseline_prior_class(const double prior[ML_CLASSES])
{
    int best = 0;

    for (int k = 1; k < ML_CLASSES; k++)
        if (prior[k] > prior[best])
            best = k;

    return best;
}

static int input_index(const char *name)
{
    for (int i = 0; i < ML_INPUTS; i++)
        if (strcmp(ml_input_name(i), name) == 0)
            return i;

    return -1;
}

int ml_baseline_form_class(const double raw[ML_INPUTS])
{
    static int home = -2, away = -2;

    if (home == -2)
    {
        home = input_index("h_pts5");
        away = input_index("a_pts5");
    }

    if (home < 0 || away < 0)
        return 0;

    double h = raw[home], a = raw[away];

    return h > a ? 0 : h < a ? 2 : 1;
}