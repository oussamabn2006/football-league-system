#ifndef JSON_OUT_H
#define JSON_OUT_H

#include <stdbool.h>
#include <stddef.h>

/*
 * A very small JSON writer (Stage 7). It builds one JSON text in memory and takes care of commas,
 * quotes and escaping, so the code that describes football data never concatenates JSON by hand.
 *
 * Rules that make the output safe for any reader:
 *  - strings are escaped (quote, backslash, control characters); the text never contains a raw newline;
 *  - a number that is NaN or infinite is written as null, never as an invalid token;
 *  - once any call fails (out of memory, nesting too deep, bad sequence) the buffer is marked failed
 *    and json_failed() reports it; the caller must then discard the text.
 */
#define JSON_MAX_DEPTH 24

typedef struct
{
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
    int depth;
    bool has_item[JSON_MAX_DEPTH];  /* a container already holds an item (a comma is needed) */
    bool after_key;                 /* the next value belongs to a key that was just written */
} JsonBuf;

void json_init(JsonBuf *json);
void json_free(JsonBuf *json);
void json_reset(JsonBuf *json);
bool json_failed(const JsonBuf *json);
const char *json_text(const JsonBuf *json);     /* NUL-terminated; "" when nothing was written */

void json_begin_object(JsonBuf *json);
void json_end_object(JsonBuf *json);
void json_begin_array(JsonBuf *json);
void json_end_array(JsonBuf *json);
void json_key(JsonBuf *json, const char *key);

void json_string(JsonBuf *json, const char *value);     /* NULL is written as null */
void json_int(JsonBuf *json, long long value);
void json_number(JsonBuf *json, double value);          /* NaN / infinity become null */
void json_bool(JsonBuf *json, bool value);
void json_null(JsonBuf *json);
/* Inserts text that is already one complete JSON value (written by json_* calls) as a value. */
void json_raw_value(JsonBuf *json, const char *complete_value);

/* key + value in one call */
void json_kstring(JsonBuf *json, const char *key, const char *value);
void json_kint(JsonBuf *json, const char *key, long long value);
void json_knumber(JsonBuf *json, const char *key, double value);
void json_kbool(JsonBuf *json, const char *key, bool value);
void json_knull(JsonBuf *json, const char *key);

#endif
