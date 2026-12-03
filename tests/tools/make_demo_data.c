/*
 * Writes SYNTHETIC demo data (a made-up league and a frozen model fitted on it) into a folder, so the
 * interface can be tried without any real or protected data:
 *
 *     make_demo_data DIR            then:  football_api --data-dir DIR --model DIR/stage5 --stdio
 *
 * Never writes into the real data folder: it refuses a folder that already holds season files or a model.
 */
#include <stdio.h>
#include <stdlib.h>

#include "api_fixture.h"

int main(int argc, char **argv)
{
    char error[600] = { 0 }, probe[400];
    FILE *f;

    if (argc != 2)
    {
        fprintf(stderr, "Usage: make_demo_data NEW_DIRECTORY\n");
        return EXIT_FAILURE;
    }

    snprintf(probe, sizeof probe, "%s/matches_epl_%d.csv", argv[1], FIX_FIRST);
    f = fopen(probe, "rb");

    if (f != NULL)
    {
        fclose(f);
        fprintf(stderr, "make_demo_data: '%s' already holds season files; choose a new folder.\n", argv[1]);
        return EXIT_FAILURE;
    }

    snprintf(probe, sizeof probe, "%s/stage5_frozen_model.txt", argv[1]);
    f = fopen(probe, "rb");

    if (f != NULL)
    {
        fclose(f);
        fprintf(stderr, "make_demo_data: '%s' already holds a model; choose a new folder.\n", argv[1]);
        return EXIT_FAILURE;
    }

    if (api_fixture_write(argv[1], error, sizeof error) != 0)
    {
        fprintf(stderr, "make_demo_data: %s\n", error);
        return EXIT_FAILURE;
    }

    printf("Synthetic demo data written to %s (seasons %d-%d, model prefix %s/stage5).\n", argv[1], FIX_FIRST, FIX_LAST, argv[1]);
    return EXIT_SUCCESS;
}
