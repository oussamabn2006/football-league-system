#include "ml2_metrics.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static int compare_double(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    return da < db ? -1 : da > db;
}

double ml2_auc(const double *score, const unsigned char *positive, size_t n)
{
    if (score == NULL || positive == NULL)
        return NAN;

    size_t positives = 0;
    size_t negatives = 0;

    for (size_t i = 0; i < n; i++)
    {
        positives += positive[i] != 0;
        negatives += positive[i] == 0;
    }

    if (positives == 0 || negatives == 0)
        return NAN;

    double wins = 0.0;

    for (size_t i = 0; i < n; i++)
    {
        if (positive[i] == 0)
            continue;

        for (size_t j = 0; j < n; j++)
        {
            if (positive[j] != 0)
                continue;

            if (score[i] > score[j])
                wins += 1.0;
            else if (score[i] == score[j])
                wins += 0.5;
        }
    }

    return wins / ((double)positives * (double)negatives);
}

double ml2_draw_auc(const double *proba, const int *y, size_t n)
{
    if (proba == NULL || y == NULL)
        return NAN;

    unsigned char *positive = malloc(n * sizeof *positive);
    double *score = malloc(n * sizeof *score);

    if ((n != 0) && (positive == NULL || score == NULL))
    {
        free(positive);
        free(score);
        return NAN;
    }

    for (size_t i = 0; i < n; i++)
    {
        positive[i] = y[i] == 1;
        score[i] = proba[i * 3 + 1];
    }

    double result = ml2_auc(score, positive, n);
    free(positive);
    free(score);
    return result;
}

size_t ml2_quota_count(size_t n, double quota)
{
    if (quota <= 0.0)
        return 0;
    if (quota >= 1.0)
        return n;

    double value = quota * (double)n;
    size_t count = (size_t)ceil(value);
    return count > n ? n : count;
}

void ml2_quota_predictions(const double *proba, size_t n, double quota, int *predicted)
{
    size_t count = ml2_quota_count(n, quota);

    for (size_t i = 0; i < n; i++)
    {
        if (proba[i * 3] >= proba[i * 3 + 2])
            predicted[i] = 0;
        else
            predicted[i] = 2;
    }

    if (count == 0)
        return;

    size_t *order = malloc(n * sizeof *order);
    if (order == NULL)
        return;

    for (size_t i = 0; i < n; i++)
        order[i] = i;

    for (size_t i = 0; i < n; i++)
    {
        for (size_t j = i + 1; j < n; j++)
        {
            double pi = proba[order[i] * 3 + 1];
            double pj = proba[order[j] * 3 + 1];

            if (pj > pi || (pj == pi && order[j] < order[i]))
            {
                size_t tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }

    for (size_t i = 0; i < count && i < n; i++)
        predicted[order[i]] = 1;

    free(order);
}

double ml2_calibration(const double *proba, const int *y, size_t n, int cls, Ml2CalGroup groups[ML2_CAL_GROUPS])
{
    if (n == 0 || proba == NULL || y == NULL || cls < 0 || cls >= 3)
        return NAN;

    if (groups != NULL)
        memset(groups, 0, ML2_CAL_GROUPS * sizeof *groups);

    typedef struct { size_t index; double probability; } CalRow;
    CalRow *rows = malloc(n * sizeof *rows);
    if (rows == NULL)
        return NAN;

    for (size_t i = 0; i < n; i++)
    {
        rows[i].index = i;
        rows[i].probability = proba[i * 3 + cls];
    }

    for (size_t i = 0; i < n; i++)
    {
        for (size_t j = i + 1; j < n; j++)
        {
            if (rows[j].probability < rows[i].probability)
            {
                CalRow tmp = rows[i];
                rows[i] = rows[j];
                rows[j] = tmp;
            }
        }
    }

    if (groups == NULL)
    {
        free(rows);
        return NAN;
    }

    double gap = 0.0;

    for (int b = 0; b < ML2_CAL_GROUPS; b++)
    {
        size_t first = (b * n) / ML2_CAL_GROUPS;
        size_t end = ((b + 1) * n) / ML2_CAL_GROUPS;
        size_t count = end - first;

        if (count == 0)
            continue;

        double predicted_sum = 0.0;
        size_t observed = 0;

        for (size_t i = first; i < end; i++)
        {
            predicted_sum += rows[i].probability;
            observed += y[rows[i].index] == cls;
        }

        groups[b].n = count;
        groups[b].mean_predicted = predicted_sum / (double)count;
        groups[b].observed = (double)observed / (double)count;
        gap += fabs(groups[b].observed - groups[b].mean_predicted) * (double)count / (double)n;
    }

    free(rows);
    return gap;
}

typedef struct { unsigned long long s; } Rng;

static unsigned rng_next(Rng *r)
{
    r->s ^= r->s << 13;
    r->s ^= r->s >> 7;
    r->s ^= r->s << 17;
    return (unsigned)(r->s & 0xffffffffu);
}

static double mean_log_loss(const double *proba, const int *y, const size_t *index, size_t n)
{
    double loss = 0.0;

    for (size_t i = 0; i < n; i++)
    {
        size_t r = index[i];
        double p = proba[r * 3 + (size_t)y[r]];
        if (p < 1e-15)
            p = 1e-15;
        loss -= log(p);
    }

    return n == 0 ? NAN : loss / (double)n;
}

static double auc_resampled(const double *proba, const int *y, const size_t *indices, size_t n)
{
    unsigned char *positive = malloc(n * sizeof *positive);
    double *score = malloc(n * sizeof *score);
    if ((n != 0) && (positive == NULL || score == NULL))
    {
        free(positive);
        free(score);
        return NAN;
    }
    for (size_t i = 0; i < n; i++)
    {
        positive[i] = y[indices[i]] == 1;
        score[i] = proba[indices[i] * 3 + 1];
    }
    double result = ml2_auc(score, positive, n);
    free(score);
    free(positive);
    return result;
}

static double percentile_nearest_rank(double *values, size_t n, double p)
{
    qsort(values, n, sizeof *values, compare_double);
    if (n == 0)
        return NAN;
    size_t rank = (size_t)ceil(p * (double)n);
    if (rank == 0)
        rank = 1;
    if (rank > n)
        rank = n;
    return values[rank - 1];
}

int ml2_bootstrap_paired(const double *proba_a, const double *proba_b, const int *y, const int *day, size_t n,
                         size_t resamples, unsigned seed, Ml2PairedResult *out)
{
    if (n == 0 || resamples == 0 || proba_a == NULL || proba_b == NULL || y == NULL || day == NULL || out == NULL)
        return -1;

    memset(out, 0, sizeof *out);
    out->rows = n;
    out->resamples = resamples;

    int *block_day = malloc(n * sizeof *block_day);
    if (block_day == NULL)
        return -1;

    size_t block_count = 0;
    for (size_t i = 0; i < n; i++)
    {
        size_t k = 0;
        while (k < block_count && block_day[k] != day[i])
            k++;
        if (k == block_count)
            block_day[block_count++] = day[i];
    }

    size_t *offset = calloc(block_count + 1, sizeof *offset);
    size_t *rows = malloc(n * sizeof *rows);
    if (offset == NULL || rows == NULL)
    {
        free(rows);
        free(offset);
        free(block_day);
        return -1;
    }

    for (size_t i = 0; i < n; i++)
    {
        size_t b = 0;
        while (b < block_count && block_day[b] != day[i])
            b++;
        offset[b + 1]++;
    }

    for (size_t b = 0; b < block_count; b++)
        offset[b + 1] += offset[b];

    size_t *used = calloc(block_count, sizeof *used);
    if (used == NULL)
    {
        free(rows);
        free(offset);
        free(block_day);
        return -1;
    }

    for (size_t i = 0; i < n; i++)
    {
        size_t b = 0;
        while (b < block_count && block_day[b] != day[i])
            b++;
        rows[offset[b] + used[b]++] = i;
    }

    free(used);
    out->blocks = block_count;

    size_t *all_indices = malloc(n * sizeof *all_indices);
    if (all_indices == NULL)
    {
        free(rows);
        free(offset);
        free(block_day);
        return -1;
    }
    for (size_t i = 0; i < n; i++)
        all_indices[i] = i;

    double loss_a = mean_log_loss(proba_a, y, all_indices, n);
    double loss_b = mean_log_loss(proba_b, y, all_indices, n);
    out->delta_log_loss = loss_a - loss_b;
    out->delta_auc = ml2_draw_auc(proba_a, y, n) - ml2_draw_auc(proba_b, y, n);

    double *ll = malloc(resamples * sizeof *ll);
    double *auc = malloc(resamples * sizeof *auc);
    if (ll == NULL || auc == NULL)
    {
        free(auc);
        free(ll);
        free(all_indices);
        free(rows);
        free(offset);
        free(block_day);
        return -1;
    }

    Rng rng = { 1000u + (unsigned long long)seed };
    size_t valid_auc = 0;

    for (size_t r = 0; r < resamples; r++)
    {
        size_t total = 0;
        size_t *drawn = malloc(block_count * sizeof *drawn);
        if (drawn == NULL)
        {
            free(auc);
            free(ll);
            free(all_indices);
            free(rows);
            free(offset);
            free(block_day);
            return -1;
        }

        for (size_t b = 0; b < block_count; b++)
        {
            drawn[b] = rng_next(&rng) % block_count;
            total += offset[drawn[b] + 1] - offset[drawn[b]];
        }

        size_t *indices = malloc(total * sizeof *indices);
        if (indices == NULL)
        {
            free(drawn);
            free(auc);
            free(ll);
            free(all_indices);
            free(rows);
            free(offset);
            free(block_day);
            return -1;
        }

        size_t pos = 0;
        for (size_t b = 0; b < block_count; b++)
        {
            size_t db = drawn[b];
            for (size_t i = offset[db]; i < offset[db + 1]; i++)
                indices[pos++] = rows[i];
        }
        free(drawn);

        double la = mean_log_loss(proba_a, y, indices, total);
        double lb = mean_log_loss(proba_b, y, indices, total);
        ll[r] = la - lb;

        double aa = auc_resampled(proba_a, y, indices, total);
        double ab = auc_resampled(proba_b, y, indices, total);

        if (isnan(aa) || isnan(ab))
        {
            auc[r] = NAN;
        }
        else
        {
            auc[r] = aa - ab;
            valid_auc++;
        }

        free(indices);
    }

    out->ll_lo = percentile_nearest_rank(ll, resamples, 0.025);
    out->ll_hi = percentile_nearest_rank(ll, resamples, 0.975);

    if (valid_auc > 0)
    {
        double *valid = malloc(valid_auc * sizeof *valid);
        if (valid != NULL)
        {
            size_t pos = 0;
            for (size_t i = 0; i < resamples; i++)
                if (!isnan(auc[i]))
                    valid[pos++] = auc[i];
            out->auc_lo = percentile_nearest_rank(valid, valid_auc, 0.025);
            out->auc_hi = percentile_nearest_rank(valid, valid_auc, 0.975);
            free(valid);
        }
    }
    else
    {
        out->auc_lo = NAN;
        out->auc_hi = NAN;
    }

    out->valid_auc_resamples = valid_auc;

    free(auc);
    free(ll);
    free(all_indices);
    free(rows);
    free(offset);
    free(block_day);
    return 0;
}

Ml2Decision ml2_keep_decision(const Ml2PairedResult *r)
{
    if (r == NULL)
        return ML2_REJECT;

    if (isfinite(r->ll_lo) && isfinite(r->ll_hi) && r->ll_hi < 0.0)
        return ML2_KEEP;

    if (isfinite(r->delta_log_loss) &&
        isfinite(r->ll_hi) &&
        r->delta_log_loss <= 0.0 &&
        isfinite(r->auc_lo) && isfinite(r->auc_hi) &&
        r->auc_lo > 0.0)
        return ML2_KEEP;

    return ML2_REJECT;
}
