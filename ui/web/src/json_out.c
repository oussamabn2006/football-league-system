#include "json_out.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool reserve(JsonBuf *json, size_t extra)
{
    if (json->failed)
        return false;

    if (extra > ((size_t)-1) - json->length - 1)
    {
        json->failed = true;
        return false;
    }

    size_t need = json->length + extra + 1;

    if (need > json->capacity)
    {
        size_t capacity = json->capacity != 0 ? json->capacity : 1024;

        while (capacity < need)
        {
            if (capacity > ((size_t)-1) / 2)
            {
                json->failed = true;
                return false;
            }

            capacity *= 2;
        }

        char *data = realloc(json->data, capacity);

        if (data == NULL)
        {
            json->failed = true;
            return false;
        }

        json->data = data;
        json->capacity = capacity;
    }

    return true;
}

static void put(JsonBuf *json, const char *text, size_t length)
{
    if (!reserve(json, length))
        return;

    memcpy(json->data + json->length, text, length);
    json->length += length;
    json->data[json->length] = '\0';
}

static void put_text(JsonBuf *json, const char *text)
{
    put(json, text, strlen(text));
}

void json_init(JsonBuf *json)
{
    memset(json, 0, sizeof *json);
}

void json_free(JsonBuf *json)
{
    free(json->data);
    memset(json, 0, sizeof *json);
}

void json_reset(JsonBuf *json)
{
    json->length = 0;
    json->failed = false;
    json->depth = 0;
    json->after_key = false;
    memset(json->has_item, 0, sizeof json->has_item);

    if (json->data != NULL)
        json->data[0] = '\0';
}

bool json_failed(const JsonBuf *json)
{
    return json->failed || json->depth != 0 || json->after_key;
}

const char *json_text(const JsonBuf *json)
{
    return json->data != NULL ? json->data : "";
}

/* Called before every value (and before a container opens): writes the comma that separates items. */
static void before_value(JsonBuf *json)
{
    if (json->after_key)
    {
        json->after_key = false;
        return;
    }

    if (json->depth > 0)
    {
        if (json->has_item[json->depth - 1])
            put(json, ",", 1);

        json->has_item[json->depth - 1] = true;
    }
}

static void open_container(JsonBuf *json, char bracket)
{
    before_value(json);

    if (json->depth >= JSON_MAX_DEPTH)
    {
        json->failed = true;
        return;
    }

    put(json, &bracket, 1);
    json->has_item[json->depth] = false;
    json->depth++;
}

static void close_container(JsonBuf *json, char bracket)
{
    if (json->depth <= 0 || json->after_key)
    {
        json->failed = true;
        return;
    }

    json->depth--;
    put(json, &bracket, 1);
}

void json_begin_object(JsonBuf *json) { open_container(json, '{'); }
void json_end_object(JsonBuf *json) { close_container(json, '}'); }
void json_begin_array(JsonBuf *json) { open_container(json, '['); }
void json_end_array(JsonBuf *json) { close_container(json, ']'); }

static void put_quoted(JsonBuf *json, const char *text)
{
    put(json, "\"", 1);

    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++)
    {
        char escape[8];

        switch (*p)
        {
        case '"': put(json, "\\\"", 2); break;
        case '\\': put(json, "\\\\", 2); break;
        case '\n': put(json, "\\n", 2); break;
        case '\r': put(json, "\\r", 2); break;
        case '\t': put(json, "\\t", 2); break;
        default:
            if (*p < 0x20 || *p == 0x7f)
            {
                snprintf(escape, sizeof escape, "\\u%04x", (unsigned)*p);
                put_text(json, escape);
            }
            else
                put(json, (const char *)p, 1);
        }
    }

    put(json, "\"", 1);
}

void json_key(JsonBuf *json, const char *key)
{
    if (json->depth <= 0 || json->after_key || key == NULL)
    {
        json->failed = true;
        return;
    }

    if (json->has_item[json->depth - 1])
        put(json, ",", 1);

    json->has_item[json->depth - 1] = true;
    put_quoted(json, key);
    put(json, ":", 1);
    json->after_key = true;
}

void json_string(JsonBuf *json, const char *value)
{
    if (value == NULL)
    {
        json_null(json);
        return;
    }

    before_value(json);
    put_quoted(json, value);
}

void json_int(JsonBuf *json, long long value)
{
    char text[32];

    before_value(json);
    snprintf(text, sizeof text, "%lld", value);
    put_text(json, text);
}

void json_number(JsonBuf *json, double value)
{
    char text[40];

    before_value(json);

    if (!isfinite(value))
    {
        put_text(json, "null");
        return;
    }

    snprintf(text, sizeof text, "%.9g", value);
    put_text(json, text);
}

void json_bool(JsonBuf *json, bool value)
{
    before_value(json);
    put_text(json, value ? "true" : "false");
}

void json_null(JsonBuf *json)
{
    before_value(json);
    put_text(json, "null");
}

void json_raw_value(JsonBuf *json, const char *complete_value)
{
    before_value(json);
    put_text(json, complete_value);
}

void json_kstring(JsonBuf *json, const char *key, const char *value) { json_key(json, key); json_string(json, value); }
void json_kint(JsonBuf *json, const char *key, long long value) { json_key(json, key); json_int(json, value); }
void json_knumber(JsonBuf *json, const char *key, double value) { json_key(json, key); json_number(json, value); }
void json_kbool(JsonBuf *json, const char *key, bool value) { json_key(json, key); json_bool(json, value); }
void json_knull(JsonBuf *json, const char *key) { json_key(json, key); json_null(json); }
