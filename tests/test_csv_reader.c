/*
 * Tests for csv_reader.c (the generic streaming CSV reader).
 *
 * Writes small files into the current folder (test_tmp_csv.csv) and removes
 * them at the end.
 *
 * Usage:   test_csv_reader
 * Exit code: 0 = all checks passed, 1 = at least one failed.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "csv_reader.h"
#include "test_util.h"

#define TMP "test_tmp_csv.csv"

static void write_text(const char *text)
{
    FILE *f = fopen(TMP, "wb");
    if (f == NULL)
    {
        printf("    cannot create %s\n", TMP);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}

static CsvReader *open_text(const char *text)
{
    char error[200];
    write_text(text);
    CsvReader *r = csv_open(TMP, error, sizeof error);
    CHECK(r != NULL, "csv_open failed: %s", error);
    return r;
}

/* ------------------------------------------------------------------ */

static void test_basic(void)
{
    CsvReader *r = open_text("id,name,score\n1,Arsenal,3\n2,Chelsea,0\n");
    if (r == NULL)
        return;

    char error[200];
    int id = csv_column(r, "id"), name = csv_column(r, "name"), score = csv_column(r, "score");
    CHECK(id == 0 && name == 1 && score == 2, "column indexes");
    CHECK(csv_column(r, "nope") == -1 && csv_column(r, "") == -1 && csv_column(NULL, "id") == -1 &&
          csv_column(r, NULL) == -1, "unknown column");

    CHECK(csv_next(r, error, sizeof error) == 1, "row 1: %s", error);
    CHECK(strcmp(csv_get(r, id), "1") == 0 && strcmp(csv_get(r, name), "Arsenal") == 0, "row 1 values");
    CHECK(csv_line_number(r) == 2, "line number %zu", csv_line_number(r));

    CHECK(csv_next(r, error, sizeof error) == 1, "row 2");
    CHECK(strcmp(csv_get(r, score), "0") == 0, "row 2 score");
    CHECK(csv_next(r, error, sizeof error) == 0, "end of file");
    CHECK(csv_next(r, error, sizeof error) == 0, "end of file stays the end");

    CHECK(strcmp(csv_get(r, 99), "") == 0 && strcmp(csv_get(r, -1), "") == 0, "column out of range");
    csv_close(r);
}

static void test_line_ends_and_blank_lines(void)
{
    char error[200];

    /* CRLF, a blank line, a line with spaces only, no final line break. */
    CsvReader *r = open_text("a,b\r\n1,2\r\n\r\n   \r\n3,4");
    if (r == NULL)
        return;

    CHECK(csv_next(r, error, sizeof error) == 1 && strcmp(csv_get(r, 1), "2") == 0, "CRLF row");
    CHECK(csv_next(r, error, sizeof error) == 1 && strcmp(csv_get(r, 0), "3") == 0 &&
          strcmp(csv_get(r, 1), "4") == 0, "row without final newline");
    CHECK(csv_line_number(r) == 5, "blank lines are counted: line %zu", csv_line_number(r));
    CHECK(csv_next(r, error, sizeof error) == 0, "end");
    csv_close(r);

    /* A byte-order mark in front of the header. */
    r = open_text("\xEF\xBB\xBFid,name\n1,x\n");
    if (r != NULL)
    {
        CHECK(csv_column(r, "id") == 0, "BOM must not become part of the first column name");
        csv_close(r);
    }
}

static void test_empty_and_quoted_fields(void)
{
    char error[200];
    CsvReader *r = open_text("a,b,c,d\n,x,,\n\"1,5\",\"say \"\"hi\"\"\",\"\",z\n");
    if (r == NULL)
        return;

    CHECK(csv_next(r, error, sizeof error) == 1, "row 1: %s", error);
    CHECK(csv_get(r, 0)[0] == '\0' && strcmp(csv_get(r, 1), "x") == 0 &&
          csv_get(r, 2)[0] == '\0' && csv_get(r, 3)[0] == '\0', "empty fields");

    CHECK(csv_next(r, error, sizeof error) == 1, "row 2: %s", error);
    CHECK(strcmp(csv_get(r, 0), "1,5") == 0, "comma in quotes: '%s'", csv_get(r, 0));
    CHECK(strcmp(csv_get(r, 1), "say \"hi\"") == 0, "doubled quotes: '%s'", csv_get(r, 1));
    CHECK(csv_get(r, 2)[0] == '\0' && strcmp(csv_get(r, 3), "z") == 0, "empty quoted field");
    csv_close(r);

    /* UTF-8 text passes through unchanged (the en dash of "1992–93"). */
    r = open_text("season,player\n1992\xE2\x80\x93" "93,Jos\xC3\xA9\n");
    if (r != NULL)
    {
        CHECK(csv_next(r, error, sizeof error) == 1 &&
              strcmp(csv_get(r, 0), "1992\xE2\x80\x93" "93") == 0 &&
              strcmp(csv_get(r, 1), "Jos\xC3\xA9") == 0, "UTF-8 text");
        csv_close(r);
    }
}

static void test_columns_by_name(void)
{
    char error[200];

    /* Extra columns and another order do not matter. */
    CsvReader *r = open_text("extra,score,id\nzzz,7,42\n");
    if (r == NULL)
        return;

    const char *const wanted[] = { "id", "score" };
    int index[2];
    CHECK(csv_require_columns(r, wanted, index, 2, error, sizeof error) == 0 &&
          index[0] == 2 && index[1] == 1, "require_columns");

    CHECK(csv_next(r, error, sizeof error) == 1 &&
          strcmp(csv_get(r, index[0]), "42") == 0 && strcmp(csv_get(r, index[1]), "7") == 0,
          "values through the indexes");

    const char *const missing[] = { "id", "goals" };
    CHECK(csv_require_columns(r, missing, index, 2, error, sizeof error) != 0, "missing column accepted");
    CHECK(strstr(error, "goals") != NULL, "the message must name the column: '%s'", error);
    CHECK(csv_require_columns(r, missing, index, 2, NULL, 0) != 0, "missing column without a buffer");
    csv_close(r);
}

static void test_bad_files(void)
{
    char error[200];

    CHECK(csv_open("test_tmp_does_not_exist.csv", error, sizeof error) == NULL, "missing file");
    CHECK(strstr(error, "test_tmp_does_not_exist.csv") != NULL, "message names the file: '%s'", error);
    CHECK(csv_open(NULL, error, sizeof error) == NULL, "NULL path");
    CHECK(csv_open("test_tmp_does_not_exist.csv", NULL, 0) == NULL, "no error buffer");

    write_text("");
    CHECK(csv_open(TMP, error, sizeof error) == NULL, "empty file accepted");
    write_text("\n\n  \n");
    CHECK(csv_open(TMP, error, sizeof error) == NULL, "file with only blank lines accepted");

    write_text("a,a\n1,2\n");
    CHECK(csv_open(TMP, error, sizeof error) == NULL, "repeated column name accepted");
    CHECK(strstr(error, "repeats") != NULL, "message: '%s'", error);

    write_text("a,,c\n1,2,3\n");
    CHECK(csv_open(TMP, error, sizeof error) == NULL, "empty column name accepted");

    write_text("a,\"b\n1,2\n");
    CHECK(csv_open(TMP, error, sizeof error) == NULL, "malformed header accepted");

    /* Header only: valid, no rows. */
    CsvReader *r = open_text("a,b\n");
    if (r != NULL)
    {
        CHECK(csv_next(r, error, sizeof error) == 0, "header-only file has no rows");
        csv_close(r);
    }

    csv_close(NULL);   /* must not crash */
    CHECK(csv_next(NULL, error, sizeof error) == -1, "NULL reader");
    CHECK(csv_line_number(NULL) == 0, "NULL reader line number");
}

static void test_malformed_rows(void)
{
    char error[200];
    struct { const char *text; const char *what; } cases[] = {
        { "a,b\n1\n",                 "too few fields" },
        { "a,b\n1,2,3\n",             "too many fields" },
        { "a,b\n1,\"2\n",             "unterminated quote" },
        { "a,b\n1,\"2\"x\n",          "text after a closing quote" },
        { "a,b\n1,x\"y\n",            "quote inside an unquoted field" },
        { "a,b\n1,2\n3\n",            "bad row after a good one" },
    };

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
    {
        CsvReader *r = open_text(cases[i].text);
        if (r == NULL)
            continue;

        int status;
        int rows = 0;
        while ((status = csv_next(r, error, sizeof error)) == 1)
            rows++;

        CHECK(status == -1, "%s: not reported", cases[i].what);
        CHECK(strstr(error, "line") != NULL, "%s: message has no line number: '%s'", cases[i].what, error);
        csv_close(r);
    }

    /* The line number in the message is the right one. */
    CsvReader *r = open_text("a,b\n1,2\n\n3,4\n5\n");
    if (r != NULL)
    {
        csv_next(r, error, sizeof error);
        csv_next(r, error, sizeof error);
        CHECK(csv_next(r, error, sizeof error) == -1 && strstr(error, "line 5") != NULL,
              "expected 'line 5': '%s'", error);
        csv_close(r);
    }
}

static void test_limits(void)
{
    char error[200];

    /* A line longer than the buffer. */
    FILE *f = fopen(TMP, "wb");
    CHECK(f != NULL, "cannot create the file");
    if (f == NULL)
        return;
    fputs("a,b\n1,", f);
    for (int i = 0; i < CSV_LINE_SIZE + 10; i++)
        fputc('x', f);
    fputs("\n", f);
    fclose(f);

    CsvReader *r = csv_open(TMP, error, sizeof error);
    CHECK(r != NULL, "open");
    if (r != NULL)
    {
        CHECK(csv_next(r, error, sizeof error) == -1 && strstr(error, "too long") != NULL,
              "long line: '%s'", error);
        csv_close(r);
    }

    /* More columns than the reader supports. */
    char header[1024] = "";
    for (int i = 0; i < CSV_MAX_COLUMNS + 1; i++)
    {
        char name[16];
        snprintf(name, sizeof name, "%sc%d", i ? "," : "", i);
        strcat(header, name);
    }
    strcat(header, "\n");
    write_text(header);
    CHECK(csv_open(TMP, error, sizeof error) == NULL, "too many columns accepted");

    /* A tiny error buffer is filled safely. */
    char tiny[6];
    write_text("");
    CHECK(csv_open(TMP, tiny, sizeof tiny) == NULL && strlen(tiny) < sizeof tiny, "tiny buffer");
}

static void test_number_parsing(void)
{
    int i = -7;
    double d = -7.0;

    CHECK(csv_parse_int("42", &i) && i == 42, "42");
    CHECK(csv_parse_int("0", &i) && i == 0, "0");
    CHECK(csv_parse_int("-5", &i) && i == -5, "-5");
    CHECK(csv_parse_int("2147483647", &i) && i == 2147483647, "INT_MAX");

    CHECK(!csv_parse_int("", &i), "empty");
    CHECK(!csv_parse_int(NULL, &i), "NULL");
    CHECK(!csv_parse_int(" 1", &i) && !csv_parse_int("1 ", &i), "spaces");
    CHECK(!csv_parse_int("1.5", &i) && !csv_parse_int("1e3", &i) && !csv_parse_int("abc", &i) &&
          !csv_parse_int("12x", &i) && !csv_parse_int("0x10", &i) && !csv_parse_int("-", &i), "not integers");
    CHECK(!csv_parse_int("2147483648", &i) && !csv_parse_int("-2147483649", &i) &&
          !csv_parse_int("99999999999999999999", &i), "overflow");

    CHECK(csv_parse_double("2.35", &d) && d > 2.34 && d < 2.36, "2.35");
    CHECK(csv_parse_double("3", &d) && d == 3.0, "3");
    CHECK(csv_parse_double("1e2", &d) && d == 100.0, "1e2");
    CHECK(!csv_parse_double("", &d) && !csv_parse_double(NULL, &d) && !csv_parse_double(" 1.0", &d) &&
          !csv_parse_double("1.0x", &d) && !csv_parse_double("abc", &d), "not decimals");
    CHECK(!csv_parse_double("nan", &d) && !csv_parse_double("inf", &d) && !csv_parse_double("-inf", &d) &&
          !csv_parse_double("1e999", &d), "nan, inf and overflow are not data");
}

int main(void)
{
    run_test("basic reading",                      test_basic);
    run_test("line ends, blank lines, BOM",        test_line_ends_and_blank_lines);
    run_test("empty fields, quotes, UTF-8",        test_empty_and_quoted_fields);
    run_test("columns found by name",              test_columns_by_name);
    run_test("files that cannot be used",          test_bad_files);
    run_test("malformed rows",                     test_malformed_rows);
    run_test("size limits",                        test_limits);
    run_test("number parsing",                     test_number_parsing);

    remove(TMP);
    return test_summary();
}