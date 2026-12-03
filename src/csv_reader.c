#include "csv_reader.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAME_BUFFER_SIZE 1024

struct CsvReader
{
    FILE *file;
    char path[260];

    char line[CSV_LINE_SIZE];
    char text[CSV_LINE_SIZE];        /* unescaped fields of the current row */
    const char *fields[CSV_MAX_COLUMNS];
    size_t field_count;

    char names[NAME_BUFFER_SIZE];    /* header names, one after another */
    const char *columns[CSV_MAX_COLUMNS];
    size_t column_count;

    size_t line_number;
};

/* Writes a formatted message into the caller's error buffer (if any). */
static void set_error(char *error, size_t size, const char *format, ...)
{
    if (error == NULL || size == 0)
    {
        return;
    }

    va_list arguments;
    va_start(arguments, format);
    vsnprintf(error, size, format, arguments);
    va_end(arguments);
}

/*
 * Splits `line` into fields. The unescaped text goes into `storage`
 * (same size as the line is always enough). Returns the number of
 * fields, or -1 for malformed quoting or too many fields.
 */
static int split_line(
    const char *line,
    char *storage,
    const char *fields[],
    size_t max_fields
)
{
    size_t count = 0;
    char *out = storage;
    const char *p = line;

    for (;;)
    {
        if (count >= max_fields)
        {
            return -1;
        }

        fields[count++] = out;

        if (*p == '"')
        {
            p++;

            for (;;)
            {
                if (*p == '\0')
                {
                    return -1;              /* unterminated quote */
                }

                if (*p == '"')
                {
                    if (p[1] == '"')
                    {
                        *out++ = '"';
                        p += 2;
                        continue;
                    }

                    p++;
                    break;
                }

                *out++ = *p++;
            }

            if (*p != ',' && *p != '\0')
            {
                return -1;                  /* text after the closing quote */
            }
        }
        else
        {
            while (*p != ',' && *p != '\0')
            {
                if (*p == '"')
                {
                    return -1;              /* a quote inside an unquoted field */
                }

                *out++ = *p++;
            }
        }

        *out++ = '\0';

        if (*p == '\0')
        {
            return (int)count;
        }

        p++;    /* skip the comma */
    }
}

/* Reads the next non-blank line into reader->line. 1 = ok, 0 = end, -1 = error. */
static int read_line(CsvReader *reader, char *error, size_t error_size)
{
    for (;;)
    {
        if (fgets(reader->line, sizeof reader->line, reader->file) == NULL)
        {
            if (ferror(reader->file))
            {
                set_error(error, error_size, "%s: read error.", reader->path);
                return -1;
            }

            return 0;
        }

        reader->line_number++;

        size_t length = strlen(reader->line);

        if (length > 0 && reader->line[length - 1] == '\n')
        {
            length--;
        }
        else if (!feof(reader->file))
        {
            set_error(error, error_size, "%s: line %zu is too long.", reader->path, reader->line_number);
            return -1;
        }

        while (length > 0 && reader->line[length - 1] == '\r')
        {
            length--;
        }

        reader->line[length] = '\0';

        const char *p = reader->line;

        while (*p == ' ' || *p == '\t')
        {
            p++;
        }

        if (*p != '\0')
        {
            return 1;
        }
        /* blank line: skip */
    }
}

CsvReader *csv_open(const char *path, char *error, size_t error_size)
{
    if (path == NULL)
    {
        set_error(error, error_size, "No file name.");
        return NULL;
    }

    if (strlen(path) >= sizeof(((CsvReader *)0)->path))
    {
        set_error(error, error_size, "The file name is too long.");
        return NULL;
    }

    CsvReader *reader = calloc(1, sizeof *reader);

    if (reader == NULL)
    {
        set_error(error, error_size, "Not enough memory.");
        return NULL;
    }

    snprintf(reader->path, sizeof reader->path, "%s", path);
    reader->file = fopen(path, "rb");

    if (reader->file == NULL)
    {
        set_error(error, error_size, "Cannot open %s.", path);
        free(reader);
        return NULL;
    }

    int status = read_line(reader, error, error_size);

    if (status != 1)
    {
        if (status == 0)
        {
            set_error(error, error_size, "%s is empty.", path);
        }

        csv_close(reader);
        return NULL;
    }

    /* Skip a UTF-8 byte-order mark. */
    const char *header = reader->line;

    if ((unsigned char)header[0] == 0xEF &&
        (unsigned char)header[1] == 0xBB &&
        (unsigned char)header[2] == 0xBF)
    {
        header += 3;
    }

    char storage[CSV_LINE_SIZE];
    const char *fields[CSV_MAX_COLUMNS];
    int count = split_line(header, storage, fields, CSV_MAX_COLUMNS);

    if (count < 1)
    {
        set_error(error, error_size, "%s: the header line is malformed.", path);
        csv_close(reader);
        return NULL;
    }

    size_t used = 0;

    for (int i = 0; i < count; i++)
    {
        size_t length = strlen(fields[i]);

        if (length == 0 || used + length + 1 > sizeof reader->names)
        {
            set_error(error, error_size, "%s: the header line is malformed.", path);
            csv_close(reader);
            return NULL;
        }

        for (int j = 0; j < i; j++)
        {
            if (strcmp(reader->columns[j], fields[i]) == 0)
            {
                set_error(error, error_size, "%s: the header repeats a column name.", path);
                csv_close(reader);
                return NULL;
            }
        }

        memcpy(reader->names + used, fields[i], length + 1);
        reader->columns[i] = reader->names + used;
        used += length + 1;
    }

    reader->column_count = (size_t)count;
    return reader;
}

void csv_close(CsvReader *reader)
{
    if (reader == NULL)
    {
        return;
    }

    if (reader->file != NULL)
    {
        fclose(reader->file);
    }

    free(reader);
}

int csv_column(const CsvReader *reader, const char *name)
{
    if (reader == NULL || name == NULL)
    {
        return -1;
    }

    for (size_t i = 0; i < reader->column_count; i++)
    {
        if (strcmp(reader->columns[i], name) == 0)
        {
            return (int)i;
        }
    }

    return -1;
}

int csv_require_columns(
    const CsvReader *reader,
    const char *const names[],
    int indexes[],
    size_t count,
    char *error,
    size_t error_size
)
{
    for (size_t i = 0; i < count; i++)
    {
        indexes[i] = csv_column(reader, names[i]);

        if (indexes[i] < 0)
        {
            set_error(error, error_size, "%s: the column '%s' is missing.",
                      reader != NULL ? reader->path : "", names[i]);
            return -1;
        }
    }

    return 0;
}

int csv_next(CsvReader *reader, char *error, size_t error_size)
{
    if (reader == NULL)
    {
        return -1;
    }

    reader->field_count = 0;

    int status = read_line(reader, error, error_size);

    if (status != 1)
    {
        return status;
    }

    int count = split_line(reader->line, reader->text, reader->fields, CSV_MAX_COLUMNS);

    if (count < 0)
    {
        set_error(error, error_size, "%s: line %zu is malformed.", reader->path, reader->line_number);
        return -1;
    }

    if ((size_t)count != reader->column_count)
    {
        set_error(error, error_size, "%s: line %zu has the wrong number of fields.",
                  reader->path, reader->line_number);
        return -1;
    }

    reader->field_count = (size_t)count;
    return 1;
}

const char *csv_get(const CsvReader *reader, int column)
{
    if (reader == NULL || column < 0 || (size_t)column >= reader->field_count)
    {
        return "";
    }

    return reader->fields[column];
}

size_t csv_line_number(const CsvReader *reader)
{
    return reader != NULL ? reader->line_number : 0;
}

bool csv_parse_int(const char *text, int *out)
{
    if (text == NULL || text[0] == '\0')
    {
        return false;
    }

    char *end = NULL;
    errno = 0;
    long value = strtol(text, &end, 10);

    if (errno != 0 || *end != '\0' || value < INT_MIN || value > INT_MAX)
    {
        return false;
    }

    /* strtol accepts leading spaces; a data field must not have them. */
    if (text[0] == ' ' || text[0] == '\t')
    {
        return false;
    }

    *out = (int)value;
    return true;
}

bool csv_parse_double(const char *text, double *out)
{
    if (text == NULL || text[0] == '\0' || text[0] == ' ' || text[0] == '\t')
    {
        return false;
    }

    char *end = NULL;
    errno = 0;
    double value = strtod(text, &end);

    if (errno != 0 || *end != '\0')
    {
        return false;
    }

    /* Reject "nan" and "inf": they are not data. */
    if (value != value || value > 1e300 || value < -1e300)
    {
        return false;
    }

    *out = value;
    return true;
}