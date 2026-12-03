#include "ml_model.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC "football-logreg-v1"

static void set_error(char *error, size_t size, const char *format, ...)
{
    if (error == NULL || size == 0)
        return;

    va_list args;
    va_start(args, format);
    vsnprintf(error, size, format, args);
    va_end(args);
}

void ml_model_proba(const MlModel *model, const double raw[ML_INPUTS], double p[ML_CLASSES])
{
    double x[ML_INPUTS];
    ml_transform_row(&model->pre, raw, x);
    logreg_proba(&model->regression, x, p);
}

int ml_model_save(const char *path, const MlModel *model, char *error, size_t error_size)
{
    FILE *f = fopen(path, "wb");

    if (f == NULL)
    {
        set_error(error, error_size, "Cannot create %s", path);
        return -1;
    }

    fprintf(f, "%s\n", MAGIC);
    fprintf(f, "trained_on %s\n", model->trained_on);
    fprintf(f, "lambda %.17g\n", model->lambda);
    fprintf(f, "train_seasons %d %d\n", model->first_season, model->last_season);
    fprintf(f, "features %d\n", ML_INPUTS);

    for (int k = 0; k < ML_INPUTS; k++)
        fprintf(f, "feature %s %.17g %.17g %.17g\n", ml_input_name(k), model->pre.fill[k], model->pre.mean[k], model->pre.scale[k]);

    for (int c = 0; c < ML_CLASSES; c++)
    {
        fprintf(f, "weights %c", ml_class_letter(c));

        for (int j = 0; j <= ML_INPUTS; j++)         /* the last number is the bias */
            fprintf(f, " %.17g", model->regression.w[c][j]);

        fputc('\n', f);
    }

    int failed = ferror(f);

    if (fclose(f) != 0 || failed)
    {
        set_error(error, error_size, "Could not write %s", path);
        return -1;
    }

    return 0;
}

static bool read_double(const char **cursor, double *out)
{
    char *end;
    *out = strtod(*cursor, &end);

    if (end == *cursor || isnan(*out) || isinf(*out))
        return false;

    *cursor = end;
    return true;
}

int ml_model_load(const char *path, MlModel *model, char *error, size_t error_size)
{
    memset(model, 0, sizeof *model);

    FILE *f = fopen(path, "rb");

    if (f == NULL)
    {
        set_error(error, error_size, "Cannot open %s", path);
        return -1;
    }

    char line[1024];
    int features = 0;
    int feature_lines = 0, weight_lines = 0;
    bool ok = fgets(line, sizeof line, f) != NULL && strncmp(line, MAGIC, strlen(MAGIC)) == 0;

    if (!ok)
    {
        fclose(f);
        set_error(error, error_size, "%s is not a model file (expected '%s' on the first line).", path, MAGIC);
        return -1;
    }

    bool have_trained = false, have_lambda = false, have_seasons = false;

    while (ok && fgets(line, sizeof line, f) != NULL)
    {
        line[strcspn(line, "\r\n")] = '\0';

        if (strncmp(line, "trained_on ", 11) == 0)
        {
            snprintf(model->trained_on, sizeof model->trained_on, "%.63s", line + 11);
            have_trained = true;
        }
        else if (strncmp(line, "lambda ", 7) == 0)
        {
            const char *c = line + 7;
            have_lambda = read_double(&c, &model->lambda) && model->lambda >= 0;
            ok = have_lambda;
        }
        else if (strncmp(line, "train_seasons ", 14) == 0)
        {
            have_seasons = sscanf(line + 14, "%d %d", &model->first_season, &model->last_season) == 2;
            ok = have_seasons;
        }
        else if (strncmp(line, "features ", 9) == 0)
        {
            ok = sscanf(line + 9, "%d", &features) == 1 && features == ML_INPUTS;
        }
        else if (strncmp(line, "feature ", 8) == 0)
        {
            char name[64];
            int consumed = 0;

            ok = feature_lines < ML_INPUTS && sscanf(line + 8, "%63s %n", name, &consumed) == 1 &&
                 strcmp(name, ml_input_name(feature_lines)) == 0;

            if (ok)
            {
                const char *c = line + 8 + consumed;
                int k = feature_lines++;
                ok = read_double(&c, &model->pre.fill[k]) && read_double(&c, &model->pre.mean[k]) &&
                     read_double(&c, &model->pre.scale[k]) && model->pre.scale[k] > 0;
            }

            if (!ok)
                set_error(error, error_size, "Bad or unexpected feature line %d in %s (feature names and order must match).", feature_lines + 1, path);
        }
        else if (strncmp(line, "weights ", 8) == 0)
        {
            ok = weight_lines < ML_CLASSES && line[8] == ml_class_letter(weight_lines) && line[9] == ' ';

            if (ok)
            {
                const char *c = line + 10;
                int cls = weight_lines++;

                for (int j = 0; ok && j <= ML_INPUTS; j++)
                    ok = read_double(&c, &model->regression.w[cls][j]);

                while (*c == ' ')
                    c++;

                ok = ok && *c == '\0';          /* exactly 23 numbers */
            }
        }
        else if (line[0] != '\0')
        {
            ok = false;
        }
    }

    fclose(f);

    if (!ok || !have_trained || !have_lambda || !have_seasons || features != ML_INPUTS ||
        feature_lines != ML_INPUTS || weight_lines != ML_CLASSES)
    {
        if (error != NULL && error_size > 0 && error[0] == '\0')
            set_error(error, error_size, "%s is damaged or incomplete.", path);

        memset(model, 0, sizeof *model);
        return -1;
    }

    model->regression.features = ML_INPUTS;
    return 0;
}