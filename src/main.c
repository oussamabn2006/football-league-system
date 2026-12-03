#include <stdio.h>
#include <stdlib.h>

#include "app.h"
#include "app_predict.h"
#include <stdbool.h>

#include "cli.h"
#include "dataset.h"

#define PROGRAM_NAME "football_system"

/* Folder with one CSV file per season: matches_<league>_<season>.csv */
#define DATA_DIR "data"

/* Settings for the competition we work with. */
static const AppConfig CONFIG = {
    "epl",
    2026,
    "data/matches_epl_2026.csv"
};

/*
 * Application entry point.
 *
 * main only decides what to do at start-up; the work itself is done by
 * the app module (and the modules below it).
 */
int main(int argc, char **argv)
{
    CliOptions options;
    char error[160];

    if (cli_parse(argc, argv, &options, error, sizeof(error)) != 0)
    {
        fprintf(stderr, "Error: %s\n\n", error);
        cli_print_usage(stderr, PROGRAM_NAME);
        return EXIT_FAILURE;
    }

    if (options.help)
    {
        cli_print_usage(stdout, PROGRAM_NAME);
        return EXIT_SUCCESS;
    }

    if (options.model_status)
    {
        return app_model_status(options.model_prefix, options.json) == 0
            ? EXIT_SUCCESS
            : EXIT_FAILURE;
    }

    if (options.import_path != NULL)
    {
        return app_import_history(options.import_path, DATA_DIR, CONFIG.league) == 0
            ? EXIT_SUCCESS
            : EXIT_FAILURE;
    }

    /* --season YEAR changes the season and the file that goes with it. */
    AppConfig config = CONFIG;
    char season_path[260];

    if (options.season != 0)
    {
        config.season = options.season;

        if (dataset_season_path(season_path, sizeof(season_path),
                                DATA_DIR, config.league, config.season) != 0)
        {
            fprintf(stderr, "Error: the file name for the season is too long.\n");
            return EXIT_FAILURE;
        }

        config.csv_path = season_path;
    }

    AppState state;
    app_init(&state);

    bool start_ok = true;

    if (options.seasons_from != 0)
    {
        start_ok = (app_load_seasons(&state, DATA_DIR, config.league,
                                     options.seasons_from,
                                     options.seasons_to) == 0);
    }
    else if (options.fetch)
    {
        start_ok = (app_fetch(&state, &config) == 0);
    }
    else if (options.load_path != NULL)
    {
        start_ok = (app_load_csv(&state, options.load_path) == 0);
    }
    else if (app_file_exists(config.csv_path))
    {
        /* In the menu a bad file is not fatal: the user can load another. */
        bool loaded = (app_load_csv(&state, config.csv_path) == 0);
        start_ok = loaded || !options.no_menu;
    }
    else if (options.no_menu || options.season != 0 || options.predict_home != NULL)
    {
        fprintf(stderr,
            "There is no saved data (%s). Run with --fetch first.\n",
            config.csv_path);
        start_ok = false;
    }
    else
    {
        printf("No saved data found (%s).\n"
               "Choose 1 to fetch the season from the API, or 2 to load a CSV file.\n",
               config.csv_path);
    }

    int exit_code = EXIT_SUCCESS;

    if (!start_ok)
    {
        exit_code = EXIT_FAILURE;
    }
    else if (options.predict_home != NULL)
    {
        /* a prediction is read-only: it changes no match, no standings and no model file */
        if (app_predict(&state, options.model_prefix, options.predict_home, options.predict_away,
                        options.predict_date, options.json) != 0)
        {
            exit_code = EXIT_FAILURE;
        }
    }
    else if (options.no_menu)
    {
        app_show_standings(&state);
    }
    else
    {
        app_run_menu(&state, &config, stdin);
    }

    app_free(&state);
    return exit_code;
}