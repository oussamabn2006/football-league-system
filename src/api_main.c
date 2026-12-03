/*
 * football_api: the machine interface of the football system (Stage 7).
 *
 *   football_api [--data-dir DIR] [--league CODE] [--model PREFIX] [--history-dir DIR] --stdio
 *   football_api [--data-dir DIR] [--league CODE] [--model PREFIX] [--history-dir DIR] COMMAND [ARGUMENT...]
 *
 * --stdio keeps the data in memory and answers one request per input line (fields separated by TAB),
 * with exactly one JSON line per request on standard output. The first line is a ready message:
 *   {"event":"ready","ok":true,"matches":12160}   or   {"event":"ready","ok":false,"error":"..."}
 * Standard output carries ONLY these JSON lines; every diagnostic goes to standard error.
 *
 * Without --stdio one command is answered and the program ends (exit code 0 for a success answer).
 * The program only reads: no match, data file or model artifact is ever written.
 * It has no network code; the local Node bridge (ui/server) is what exposes it to the browser.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api_service.h"
#include "predictor.h"

static void usage(FILE *out)
{
    fprintf(out,
            "Usage: football_api [--data-dir DIR] [--league CODE] [--model PREFIX] [--history-dir DIR] (--stdio | COMMAND [ARGUMENT...])\n"
            "Commands: meta | dates SEASON | fixtures SEASON DATE | standings SEASON | team SEASON NAME | match GAME_ID | reload\n");
}

int main(int argc, char **argv)
{
    const char *dir = "data", *league = "epl", *model = PRED_DEFAULT_PREFIX, *history = NULL;
    bool stdio_mode = false;
    int i = 1;
    static ApiContext context;
    char error[400] = { 0 };
    JsonBuf out;
    int exit_code = EXIT_SUCCESS;
    bool loaded;

    for (; i < argc; i++)
    {
        if (strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc)
            dir = argv[++i];
        else if (strcmp(argv[i], "--league") == 0 && i + 1 < argc)
            league = argv[++i];
        else if (strcmp(argv[i], "--model") == 0 && i + 1 < argc)
            model = argv[++i];
        else if (strcmp(argv[i], "--history-dir") == 0 && i + 1 < argc)
            history = argv[++i];
        else if (strcmp(argv[i], "--stdio") == 0)
            stdio_mode = true;
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
        {
            usage(stdout);
            return EXIT_SUCCESS;
        }
        else
            break;
    }

    if (!stdio_mode && i >= argc)
    {
        usage(stderr);
        return EXIT_FAILURE;
    }

    api_init(&context);
    json_init(&out);
    loaded = api_load_with_history(&context, dir, league, model, history, error, sizeof error) == 0;

    if (!loaded)
        fprintf(stderr, "football_api: %s\n", error);

    if (stdio_mode)
    {
        char line[API_LINE_MAX + 8];

        json_begin_object(&out);
        json_kstring(&out, "event", "ready");
        json_kbool(&out, "ok", loaded);

        if (loaded)
            json_kint(&out, "matches", (long long)context.count);
        else
            json_kstring(&out, "error", error);

        json_end_object(&out);
        printf("%s\n", json_text(&out));
        fflush(stdout);

        while (fgets(line, sizeof line, stdin) != NULL)
        {
            if (strchr(line, '\n') == NULL && !feof(stdin))
            {
                /* a line longer than the limit: swallow the rest of it and refuse it */
                int c;

                while ((c = getchar()) != EOF && c != '\n')
                    ;

                printf("{\"ok\":false,\"error\":{\"code\":\"bad_request\",\"message\":\"The request is too long.\"}}\n");
                fflush(stdout);
                continue;
            }

            if (strcmp(line, "quit\n") == 0 || strcmp(line, "quit") == 0)
                break;

            api_handle(&context, line, &out);
            printf("%s\n", json_text(&out));
            fflush(stdout);
        }
    }
    else
    {
        char request[API_LINE_MAX] = { 0 };
        size_t used = 0;

        for (; i < argc; i++)
        {
            size_t length = strlen(argv[i]);

            if (used + length + 2 >= sizeof request)
            {
                fprintf(stderr, "football_api: the command is too long.\n");
                json_free(&out);
                api_free(&context);
                return EXIT_FAILURE;
            }

            if (used > 0)
                request[used++] = '\t';

            memcpy(request + used, argv[i], length);
            used += length;
            request[used] = '\0';
        }

        exit_code = api_handle(&context, request, &out) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
        printf("%s\n", json_text(&out));
    }

    json_free(&out);
    api_free(&context);
    return exit_code;
}
