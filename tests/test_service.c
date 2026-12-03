#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api_client.h"
#include "match_parser.h"
#include "match_service.h"

static int g_api_calls;
static char g_last_endpoint[256];
static int g_failed;

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL: %s\n", message); \
        g_failed++; \
    } \
} while (0)

int api_get(const char *endpoint, char **response_out, long *http_status)
{
    g_api_calls++;
    snprintf(g_last_endpoint, sizeof(g_last_endpoint), "%s", endpoint);
    *response_out = strdup(g_api_calls == 1 ? "page1" : "page2");
    *http_status = 200;
    return *response_out != NULL ? 0 : -1;
}

int parse_matches(const char *json, Match **matches_out, size_t *count_out)
{
    size_t count = strcmp(json, "page1") == 0 ? 50 : 2;
    Match *matches = count == 0 ? NULL : calloc(count, sizeof(*matches));

    if (matches == NULL)
    {
        *matches_out = NULL;
        *count_out = 0;
        return -1;
    }

    for (size_t i = 0; i < count; i++)
    {
        snprintf(matches[i].game_id, sizeof(matches[i].game_id), "match-%zu", i);
    }

    *matches_out = matches;
    *count_out = count;
    return 0;
}

static void test_arguments(void)
{
    Match *matches = NULL;
    size_t count = 0;

    CHECK(fetch_season_matches(NULL, 2026, &matches, &count) == -1, "NULL league");
    CHECK(matches == NULL && count == 0, "NULL league leaves outputs");
}

static void test_pagination(void)
{
    g_api_calls = 0;
    Match *matches = NULL;
    size_t count = 0;

    CHECK(fetch_season_matches("epl", 2026, &matches, &count) == 0, "fetch succeeds");
    CHECK(g_api_calls == 2, "two pages requested");
    CHECK(count == 52, "combined match count");
    CHECK(matches != NULL, "matches allocated");
    CHECK(strstr(g_last_endpoint, "offset=50") != NULL, "second page offset");

    free(matches);
}

int main(void)
{
    test_arguments();
    test_pagination();
    return g_failed == 0 ? 0 : 1;
}
