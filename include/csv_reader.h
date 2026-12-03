#ifndef CSV_READER_H
#define CSV_READER_H

#include <stdbool.h>
#include <stddef.h>

/*
 * A small streaming reader for CSV files with a header line.
 *
 * - Reads one row at a time (the file is never loaded as a whole).
 * - Columns are found by NAME, so extra columns and a different column
 *   order do not matter.
 * - Handles LF and CRLF line ends, a UTF-8 byte-order mark, empty fields,
 *   and quoted fields ("a,b" and "" for a quote). A quoted field cannot
 *   contain a line break.
 * - Strict: a row whose number of fields differs from the header, an
 *   unterminated quote, text after a closing quote, or a line longer than
 *   CSV_LINE_SIZE are errors with the line number. Blank lines are skipped.
 */

#define CSV_MAX_COLUMNS 64
#define CSV_LINE_SIZE 4096

typedef struct CsvReader CsvReader;

/* Opens the file and reads its header. Returns NULL on error (see `error`). */
CsvReader *csv_open(const char *path, char *error, size_t error_size);

void csv_close(CsvReader *reader);

/* Index of a column, or -1 if the header has no such column. */
int csv_column(const CsvReader *reader, const char *name);

/*
 * Finds several required columns at once. Fills indexes[i] for names[i].
 * Returns 0, or -1 with an error naming the first missing column.
 */
int csv_require_columns(
    const CsvReader *reader,
    const char *const names[],
    int indexes[],
    size_t count,
    char *error,
    size_t error_size
);

/*
 * Reads the next row.
 * Returns 1 = a row is available, 0 = end of the file, -1 = error.
 */
int csv_next(CsvReader *reader, char *error, size_t error_size);

/* Text of a column in the current row ("" if empty). Valid until csv_next. */
const char *csv_get(const CsvReader *reader, int column);

/* Line number (1 = header) of the current row. */
size_t csv_line_number(const CsvReader *reader);

/* Strict number parsing: the whole text must be a number (empty is not). */
bool csv_parse_int(const char *text, int *out);
bool csv_parse_double(const char *text, double *out);

#endif