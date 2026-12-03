#include "ml_metrics.h"

#include <math.h>
#include <string.h>

int ml_metrics_compute(MlMetrics *m, const int *y, const int *predicted, const double *proba, size_t n)
{
    memset(m, 0, sizeof *m);

    if (n == 0 || y == NULL || predicted == NULL)
        return -1;

    for (size_t i = 0; i < n; i++)
    {
        if (y[i] < 0 || y[i] >= ML_CLASSES || predicted[i] < 0 || predicted[i] >= ML_CLASSES)
            return -1;

        m->confusion[y[i]][predicted[i]]++;
    }

    m->n = n;

    size_t actual[ML_CLASSES] = {0}, guessed[ML_CLASSES] = {0};

    for (int a = 0; a < ML_CLASSES; a++)
    {
        for (int p = 0; p < ML_CLASSES; p++)
        {
            actual[a] += m->confusion[a][p];
            guessed[p] += m->confusion[a][p];
        }

        m->correct += m->confusion[a][a];
    }

    m->accuracy = (double)m->correct / (double)n;
    m->accuracy_margin = 1.96 * sqrt(m->accuracy * (1.0 - m->accuracy) / (double)n);

    for (int k = 0; k < ML_CLASSES; k++)
    {
        double tp = (double)m->confusion[k][k];
        m->precision[k] = guessed[k] > 0 ? tp / (double)guessed[k] : 0.0;
        m->recall[k] = actual[k] > 0 ? tp / (double)actual[k] : 0.0;
        double sum = m->precision[k] + m->recall[k];
        m->f1[k] = sum > 0 ? 2.0 * m->precision[k] * m->recall[k] / sum : 0.0;
        m->macro_f1 += m->f1[k] / ML_CLASSES;
    }

    if (proba != NULL)
    {
        m->has_probabilities = true;

        for (size_t i = 0; i < n; i++)
        {
            double p = proba[i * ML_CLASSES + (size_t)y[i]];

            if (p < 1e-15)
                p = 1e-15;

            m->log_loss -= log(p);

            for (int k = 0; k < ML_CLASSES; k++)
            {
                double d = proba[i * ML_CLASSES + (size_t)k] - (k == y[i] ? 1.0 : 0.0);
                m->brier += d * d;
            }
        }

        m->log_loss /= (double)n;
        m->brier /= (double)n;
    }

    return 0;
}

size_t ml_accuracy_by_season(const int *season, const int *y, const int *predicted, size_t n, MlSeasonAccuracy *out, size_t max_out)
{
    size_t seasons = 0;

    for (size_t i = 0; i < n; i++)
    {
        size_t s = 0;

        while (s < seasons && out[s].season != season[i])
            s++;

        if (s == seasons)
        {
            if (seasons == max_out)
                continue;

            out[seasons].season = season[i];
            out[seasons].n = 0;
            out[seasons].correct = 0;
            seasons++;
        }

        out[s].n++;
        out[s].correct += y[i] == predicted[i];
    }

    return seasons;
}

void ml_calibration_home(const double *proba, const int *y, size_t n, MlCalibrationBin bins[ML_CALIBRATION_BINS])
{
    double predicted_sum[ML_CALIBRATION_BINS] = {0};
    size_t wins[ML_CALIBRATION_BINS] = {0};

    memset(bins, 0, ML_CALIBRATION_BINS * sizeof bins[0]);

    for (size_t i = 0; i < n; i++)
    {
        double p = proba[i * ML_CLASSES];
        int b = (int)(p * ML_CALIBRATION_BINS);

        if (b < 0)
            b = 0;

        if (b >= ML_CALIBRATION_BINS)
            b = ML_CALIBRATION_BINS - 1;

        bins[b].n++;
        predicted_sum[b] += p;
        wins[b] += y[i] == 0;
    }

    for (int b = 0; b < ML_CALIBRATION_BINS; b++)
    {
        if (bins[b].n > 0)
        {
            bins[b].mean_predicted = predicted_sum[b] / (double)bins[b].n;
            bins[b].observed = (double)wins[b] / (double)bins[b].n;
        }
    }
}