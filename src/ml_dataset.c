#include "ml_dataset.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "csv_reader.h"

/* ------------------------------------------------------------------ */
/* Inputs and classes                                                 */
/* ------------------------------------------------------------------ */

int ml_input_column(int input)
{
    int seen = 0;

    for (int c = 0; c < FEATURE_COLUMN_COUNT; c++)
    {
        if (feature_column_role(c) == FEATURE_ROLE_INPUT)
        {
            if (seen == input)
                return c;

            seen++;
        }
    }

    return -1;
}

const char *ml_input_name(int input)
{
    int column = input >= 0 ? ml_input_column(input) : -1;
    return column >= 0 ? feature_column_name(column) : "";
}

int ml_class_of_result(char result)
{
    return result == 'H' ? 0 : result == 'D' ? 1 : result == 'A' ? 2 : -1;
}

char ml_class_letter(int cls)
{
    return cls == 0 ? 'H' : cls == 1 ? 'D' : cls == 2 ? 'A' : '?';
}

/* ------------------------------------------------------------------ */
/* MlData                                                             */
/* ------------------------------------------------------------------ */

void ml_data_free(MlData *data)
{
    free(data->x);
    free(data->y);
    free(data->season);
    memset(data, 0, sizeof *data);
}

void ml_data_free_all(MlData parts[SPLIT_COUNT])
{
    for (int s = 0; s < SPLIT_COUNT; s++)
        ml_data_free(&parts[s]);
}

int ml_data_append(MlData *data, const double x[ML_INPUTS], int cls, int season)
{
    if (data->count == data->capacity)
    {
        size_t capacity = data->capacity == 0 ? 256 : data->capacity * 2;
        double *nx = realloc(data->x, capacity * ML_INPUTS * sizeof *nx);

        if (nx == NULL)
            return -1;

        data->x = nx;

        int *ny = realloc(data->y, capacity * sizeof *ny);

        if (ny == NULL)
            return -1;

        data->y = ny;

        int *ns = realloc(data->season, capacity * sizeof *ns);

        if (ns == NULL)
            return -1;

        data->season = ns;
        data->capacity = capacity;
    }

    memcpy(&data->x[data->count * ML_INPUTS], x, ML_INPUTS * sizeof(double));
    data->y[data->count] = cls;
    data->season[data->count] = season;
    data->count++;
    return 0;
}

static void set_error(char *error, size_t size, const char *format, ...)
{
    if (error == NULL || size == 0)
        return;

    va_list args;
    va_start(args, format);
    vsnprintf(error, size, format, args);
    va_end(args);
}

int ml_from_feature_rows(const FeatureRow rows[], size_t count, MlData parts[SPLIT_COUNT], MlLoadReport *report)
{
    MlLoadReport local;

    if (report == NULL)
        report = &local;

    memset(report, 0, sizeof *report);
    memset(parts, 0, SPLIT_COUNT * sizeof parts[0]);

    for (size_t i = 0; i < count; i++)
    {
        report->rows_read++;

        if (!feature_is_usable(&rows[i]))
        {
            report->excluded++;
            continue;
        }

        double x[ML_INPUTS];

        for (int k = 0; k < ML_INPUTS; k++)
        {
            double v;
            x[k] = feature_value(&rows[i], ml_input_column(k), &v) ? v : NAN;
        }

        int cls = ml_class_of_result(rows[i].result);

        if (cls < 0 || ml_data_append(&parts[feature_split_of(rows[i].season_start)], x, cls, rows[i].season_start) != 0)
        {
            ml_data_free_all(parts);
            return -1;
        }

        report->usable++;
    }

    return 0;
}

int ml_load_features(const char *path, MlData parts[SPLIT_COUNT], MlLoadReport *report, char *error, size_t error_size)
{
    MlLoadReport local;

    if (report == NULL)
        report = &local;

    memset(report, 0, sizeof *report);
    memset(parts, 0, SPLIT_COUNT * sizeof parts[0]);

    CsvReader *reader = csv_open(path, error, error_size);

    if (reader == NULL)
        return -1;

    int col[FEATURE_COLUMN_COUNT];
    const char *names[FEATURE_COLUMN_COUNT];

    for (int c = 0; c < FEATURE_COLUMN_COUNT; c++)
        names[c] = feature_column_name(c);

    if (csv_require_columns(reader, names, col, FEATURE_COLUMN_COUNT, error, error_size) != 0)
    {
        csv_close(reader);
        return -1;
    }

    int status;

    while ((status = csv_next(reader, error, error_size)) == 1)
    {
        report->rows_read++;
        size_t line = csv_line_number(reader);

        int season, h_n5, a_n5;
        const char *result = csv_get(reader, col[FC_RESULT]);

        if (!csv_parse_int(csv_get(reader, col[FC_SEASON]), &season) ||
            !csv_parse_int(csv_get(reader, col[FC_H_N5]), &h_n5) ||
            !csv_parse_int(csv_get(reader, col[FC_A_N5]), &a_n5))
        {
            set_error(error, error_size, "line %zu: bad season or history count", line);
            goto fail;
        }

        int cls = result[0] != '\0' && result[1] == '\0' ? ml_class_of_result(result[0]) : -1;

        if (cls < 0)
        {
            set_error(error, error_size, "line %zu: bad result '%s' (expected H, D or A)", line, result);
            goto fail;
        }

        double x[ML_INPUTS];

        for (int k = 0; k < ML_INPUTS; k++)
        {
            int c = ml_input_column(k);
            const char *cell = csv_get(reader, col[c]);

            if (cell[0] == '\0')
                x[k] = NAN;
            else if (!csv_parse_double(cell, &x[k]))
            {
                set_error(error, error_size, "line %zu: column %s: '%s' is not a number", line, feature_column_name(c), cell);
                goto fail;
            }
        }

        if (h_n5 < FEATURE_MIN_HISTORY || a_n5 < FEATURE_MIN_HISTORY)
        {
            report->excluded++;
            continue;
        }

        if (ml_data_append(&parts[feature_split_of(season)], x, cls, season) != 0)
        {
            set_error(error, error_size, "Out of memory.");
            goto fail;
        }

        report->usable++;
    }

    csv_close(reader);

    if (status < 0)
    {
        ml_data_free_all(parts);
        return -1;
    }

    return 0;

fail:
    csv_close(reader);
    ml_data_free_all(parts);
    return -1;
}

/* ------------------------------------------------------------------ */
/* Preprocessor                                                       */
/* ------------------------------------------------------------------ */

int ml_fit_preprocessor(Preprocessor *pre, const MlData *const parts[], size_t part_count)
{
    memset(pre, 0, sizeof *pre);

    size_t total = 0;

    for (size_t p = 0; p < part_count; p++)
        total += parts[p]->count;

    if (total == 0)
        return -1;

    for (int k = 0; k < ML_INPUTS; k++)
    {
        /* pass 1: mean of the values that are present */
        double sum = 0;
        size_t present = 0;

        for (size_t p = 0; p < part_count; p++)
        {
            for (size_t i = 0; i < parts[p]->count; i++)
            {
                double v = parts[p]->x[i * ML_INPUTS + (size_t)k];

                if (!isnan(v))
                {
                    sum += v;
                    present++;
                }
            }
        }

        pre->fill[k] = present > 0 ? sum / (double)present : 0.0;

        /* pass 2: mean and standard deviation after imputation */
        double mean = 0;

        for (size_t p = 0; p < part_count; p++)
        {
            for (size_t i = 0; i < parts[p]->count; i++)
            {
                double v = parts[p]->x[i * ML_INPUTS + (size_t)k];
                mean += isnan(v) ? pre->fill[k] : v;
            }
        }

        mean /= (double)total;

        double square = 0;

        for (size_t p = 0; p < part_count; p++)
        {
            for (size_t i = 0; i < parts[p]->count; i++)
            {
                double v = parts[p]->x[i * ML_INPUTS + (size_t)k];
                double d = (isnan(v) ? pre->fill[k] : v) - mean;
                square += d * d;
            }
        }

        double sd = sqrt(square / (double)total);

        pre->mean[k] = mean;
        pre->scale[k] = sd > 1e-12 ? sd : 1.0;
    }

    return 0;
}

void ml_transform_row(const Preprocessor *pre, const double raw[ML_INPUTS], double out[ML_INPUTS])
{
    for (int k = 0; k < ML_INPUTS; k++)
    {
        double v = isnan(raw[k]) ? pre->fill[k] : raw[k];
        out[k] = (v - pre->mean[k]) / pre->scale[k];
    }
}

double *ml_transform(const Preprocessor *pre, const MlData *data)
{
    if (data->count == 0)
        return NULL;

    double *out = malloc(data->count * ML_INPUTS * sizeof *out);

    if (out == NULL)
        return NULL;

    for (size_t i = 0; i < data->count; i++)
        ml_transform_row(pre, &data->x[i * ML_INPUTS], &out[i * ML_INPUTS]);

    return out;
}