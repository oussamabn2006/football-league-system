#include "ml2_model.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ml2_model_proba(const Ml2Model *model, const double wide[ML2_WIDE], double p[LOGREG_CLASSES])
{
    double x[ML2_WIDE];

    ml2_transform_row(&model->pre, &model->set, wide, x);
    logreg_proba(&model->regression, x, p);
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

int ml2_model_save(const char *path, const Ml2Model *m, char *error, size_t error_size)
{
    FILE *f = fopen(path, "wb");

    if (f == NULL)
    {
        set_error(error, error_size, "Cannot create %s", path);
        return -1;
    }

    fprintf(f, "football-logreg-v2\n");
    fprintf(f, "trained_on %s\n", m->trained_on[0] ? m->trained_on : "unknown");
    fprintf(f, "label %s\n", m->label[0] ? m->label : "-");
    fprintf(f, "lambda %.17g\n", m->lambda);
    fprintf(f, "seasons %d %d\n", m->first_season, m->last_season);
    fprintf(f, "features %d\n", m->set.count);

    for (int k = 0; k < m->set.count; k++)
        fprintf(f, "feature %s %.17g %.17g %.17g\n", ml2_input_name(m->set.input[k]), m->pre.fill[k], m->pre.mean[k], m->pre.scale[k]);

    for (int c = 0; c < LOGREG_CLASSES; c++)
    {
        fprintf(f, "weights %d", c);

        for (int j = 0; j <= m->set.count; j++)
            fprintf(f, " %.17g", m->regression.w[c][j]);

        fprintf(f, "\n");
    }

    if (fclose(f) != 0)
    {
        set_error(error, error_size, "Cannot write %s", path);
        return -1;
    }

    return 0;
}

static bool read_line(FILE *f, char *line, size_t size, int *number)
{
    if (fgets(line, (int)size, f) == NULL)
        return false;

    size_t len = strlen(line);

    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        line[--len] = '\0';

    (*number)++;
    return true;
}

int ml2_model_load(const char *path, Ml2Model *m, char *error, size_t error_size)
{
    FILE *f = fopen(path, "rb");
    char line[1024];
    int no = 0;

    memset(m, 0, sizeof *m);

    if (f == NULL)
    {
        set_error(error, error_size, "Cannot open %s", path);
        return -1;
    }

    if (!read_line(f, line, sizeof line, &no) || strcmp(line, "football-logreg-v2") != 0)
    {
        set_error(error, error_size, "%s: not a version-2 model file", path);
        goto fail;
    }

    char word[64], text[64];
    int features = 0;

    if (!read_line(f, line, sizeof line, &no) || sscanf(line, "trained_on %63s", m->trained_on) != 1)
    {
        set_error(error, error_size, "line %d: expected trained_on", no);
        goto fail;
    }

    if (!read_line(f, line, sizeof line, &no) || sscanf(line, "label %63s", m->label) != 1)
    {
        set_error(error, error_size, "line %d: expected label", no);
        goto fail;
    }

    if (!read_line(f, line, sizeof line, &no) || sscanf(line, "lambda %lf", &m->lambda) != 1 || m->lambda < 0 || !isfinite(m->lambda))
    {
        set_error(error, error_size, "line %d: bad lambda", no);
        goto fail;
    }

    if (!read_line(f, line, sizeof line, &no) || sscanf(line, "seasons %d %d", &m->first_season, &m->last_season) != 2)
    {
        set_error(error, error_size, "line %d: bad seasons", no);
        goto fail;
    }

    if (!read_line(f, line, sizeof line, &no) || sscanf(line, "features %d", &features) != 1 || features < 1 || features > LOGREG_MAX_FEATURES)
    {
        set_error(error, error_size, "line %d: bad feature count", no);
        goto fail;
    }

    m->set.count = features;
    m->pre.count = features;
    m->regression.features = (size_t)features;

    for (int k = 0; k < features; k++)
    {
        double fill, mean, scale;

        if (!read_line(f, line, sizeof line, &no) || sscanf(line, "%63s %63s %lf %lf %lf", word, text, &fill, &mean, &scale) != 5 ||
            strcmp(word, "feature") != 0)
        {
            set_error(error, error_size, "line %d: bad feature line", no);
            goto fail;
        }

        int input = ml2_input_by_name(text);

        if (input < 0)
        {
            set_error(error, error_size, "line %d: unknown feature '%s'", no, text);
            goto fail;
        }

        if (k > 0 && input <= m->set.input[k - 1])
        {
            set_error(error, error_size, "line %d: features must be in the order of the feature file", no);
            goto fail;
        }

        if (!isfinite(fill) || !isfinite(mean) || !isfinite(scale) || scale <= 0)
        {
            set_error(error, error_size, "line %d: bad preprocessing numbers", no);
            goto fail;
        }

        m->set.input[k] = input;
        m->pre.fill[k] = fill;
        m->pre.mean[k] = mean;
        m->pre.scale[k] = scale;
    }

    for (int c = 0; c < LOGREG_CLASSES; c++)
    {
        if (!read_line(f, line, sizeof line, &no))
        {
            set_error(error, error_size, "line %d: missing weights", no + 1);
            goto fail;
        }

        char *p = line;
        int cls = -1, used = 0;

        if (sscanf(p, "weights %d%n", &cls, &used) != 1 || cls != c)
        {
            set_error(error, error_size, "line %d: expected weights %d", no, c);
            goto fail;
        }

        p += used;

        for (int j = 0; j <= features; j++)
        {
            char *end;
            double v = strtod(p, &end);

            if (end == p || !isfinite(v))
            {
                set_error(error, error_size, "line %d: bad weight %d", no, j);
                goto fail;
            }

            m->regression.w[c][j] = v;
            p = end;
        }

        while (*p == ' ')
            p++;

        if (*p != '\0')
        {
            set_error(error, error_size, "line %d: too many weights", no);
            goto fail;
        }
    }

    fclose(f);
    return 0;

fail:
    fclose(f);
    memset(m, 0, sizeof *m);
    return -1;
}