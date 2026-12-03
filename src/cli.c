#include "cli.h"

#include <ctype.h>
#include <string.h>

/* Reads a year such as 2024. Returns false for anything else. */
static bool parse_year(const char *text, int *year)
{
    if (text == NULL || strlen(text) != 4)
    {
        return false;
    }

    int value = 0;

    for (int i = 0; i < 4; i++)
    {
        if (!isdigit((unsigned char)text[i]))
        {
            return false;
        }

        value = value * 10 + (text[i] - '0');
    }

    if (value < 1900 || value > 2100)
    {
        return false;
    }

    *year = value;
    return true;
}

/* Reads a date written YYYY-MM-DD (shape and month/day range only). */
static bool parse_iso_date(const char *text)
{
    if (text == NULL || strlen(text) != 10 || text[4] != '-' || text[7] != '-')
    {
        return false;
    }

    for (int i = 0; i < 10; i++)
    {
        if (i != 4 && i != 7 && !isdigit((unsigned char)text[i]))
        {
            return false;
        }
    }

    int month = (text[5] - '0') * 10 + (text[6] - '0');
    int day = (text[8] - '0') * 10 + (text[9] - '0');

    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

/* Writes "prefix" + "detail" into the error buffer (if there is one). */
static int fail(
    char *error,
    size_t error_size,
    const char *prefix,
    const char *detail
)
{
    if (error != NULL && error_size > 0)
    {
        snprintf(error, error_size, "%s%s", prefix, detail);
    }

    return -1;
}

int cli_parse(
    int argc,
    char **argv,
    CliOptions *options,
    char *error,
    size_t error_size
)
{
    if (options == NULL || (argc > 0 && argv == NULL))
    {
        return fail(error, error_size, "Invalid arguments.", "");
    }

    memset(options, 0, sizeof(*options));

    for (int i = 1; i < argc; i++)
    {
        const char *arg = argv[i];

        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0)
        {
            options->help = true;
        }
        else if (strcmp(arg, "--fetch") == 0)
        {
            options->fetch = true;
        }
        else if (strcmp(arg, "--no-menu") == 0)
        {
            options->no_menu = true;
        }
        else if (strcmp(arg, "--load") == 0)
        {
            if (options->load_path != NULL)
            {
                return fail(error, error_size,
                    "--load was given more than once.", "");
            }

            /* The next argument must be a file name, not another option. */
            if (i + 1 >= argc ||
                argv[i + 1][0] == '\0' ||
                strncmp(argv[i + 1], "--", 2) == 0)
            {
                return fail(error, error_size,
                    "--load needs a file name.", "");
            }

            options->load_path = argv[++i];
        }
        else if (strcmp(arg, "--import-history") == 0)
        {
            if (options->import_path != NULL)
            {
                return fail(error, error_size,
                    "--import-history was given more than once.", "");
            }

            if (i + 1 >= argc ||
                argv[i + 1][0] == '\0' ||
                strncmp(argv[i + 1], "--", 2) == 0)
            {
                return fail(error, error_size,
                    "--import-history needs the path of matches.csv.", "");
            }

            options->import_path = argv[++i];
        }
        else if (strcmp(arg, "--season") == 0)
        {
            if (options->season != 0)
            {
                return fail(error, error_size,
                    "--season was given more than once.", "");
            }

            if (i + 1 >= argc || !parse_year(argv[i + 1], &options->season))
            {
                return fail(error, error_size,
                    "--season needs a year such as 2025.", "");
            }

            i++;
        }
        else if (strcmp(arg, "--load-seasons") == 0)
        {
            if (options->seasons_from != 0)
            {
                return fail(error, error_size,
                    "--load-seasons was given more than once.", "");
            }

            if (i + 2 >= argc ||
                !parse_year(argv[i + 1], &options->seasons_from) ||
                !parse_year(argv[i + 2], &options->seasons_to))
            {
                options->seasons_from = 0;
                options->seasons_to = 0;
                return fail(error, error_size,
                    "--load-seasons needs two years, for example: "
                    "--load-seasons 2021 2025", "");
            }

            i += 2;

            if (options->seasons_to < options->seasons_from)
            {
                return fail(error, error_size,
                    "--load-seasons: the first year must not be after the second.", "");
            }

            if (options->seasons_to - options->seasons_from + 1 > 32)
            {
                return fail(error, error_size,
                    "--load-seasons: at most 32 seasons.", "");
            }
        }
        else if (strcmp(arg, "--predict") == 0)
        {
            if (options->predict_home != NULL)
            {
                return fail(error, error_size,
                    "--predict was given more than once.", "");
            }

            if (i + 2 >= argc ||
                argv[i + 1][0] == '\0' || argv[i + 2][0] == '\0' ||
                strncmp(argv[i + 1], "--", 2) == 0 ||
                strncmp(argv[i + 2], "--", 2) == 0)
            {
                return fail(error, error_size,
                    "--predict needs two team names: --predict HOME AWAY", "");
            }

            options->predict_home = argv[++i];
            options->predict_away = argv[++i];
        }
        else if (strcmp(arg, "--date") == 0)
        {
            if (options->predict_date != NULL)
            {
                return fail(error, error_size,
                    "--date was given more than once.", "");
            }

            if (i + 1 >= argc || !parse_iso_date(argv[i + 1]))
            {
                return fail(error, error_size,
                    "--date needs a date written YYYY-MM-DD.", "");
            }

            options->predict_date = argv[++i];
        }
        else if (strcmp(arg, "--model") == 0)
        {
            if (options->model_prefix != NULL)
            {
                return fail(error, error_size,
                    "--model was given more than once.", "");
            }

            if (i + 1 >= argc ||
                argv[i + 1][0] == '\0' ||
                strncmp(argv[i + 1], "--", 2) == 0)
            {
                return fail(error, error_size,
                    "--model needs a file prefix such as data/stage5.", "");
            }

            options->model_prefix = argv[++i];
        }
        else if (strcmp(arg, "--model-status") == 0)
        {
            options->model_status = true;
        }
        else if (strcmp(arg, "--json") == 0)
        {
            options->json = true;
        }
        else if (arg[0] == '-')
        {
            return fail(error, error_size, "Unknown option: ", arg);
        }
        else
        {
            return fail(error, error_size, "Unexpected argument: ", arg);
        }
    }

    /* Asking for help always wins; nothing else is checked. */
    if (options->help)
    {
        return 0;
    }

    if (options->fetch && options->load_path != NULL)
    {
        return fail(error, error_size,
            "--fetch and --load cannot be used together.", "");
    }

    if (options->import_path != NULL &&
        (options->fetch || options->load_path != NULL ||
         options->season != 0 || options->seasons_from != 0))
    {
        return fail(error, error_size,
            "--import-history cannot be combined with --fetch, --load, "
            "--season or --load-seasons.", "");
    }

    if (options->load_path != NULL && options->season != 0)
    {
        return fail(error, error_size,
            "--load and --season cannot be used together.", "");
    }

    if (options->seasons_from != 0 &&
        (options->fetch || options->load_path != NULL || options->season != 0))
    {
        return fail(error, error_size,
            "--load-seasons cannot be combined with --fetch, --load or --season.", "");
    }

    if (options->model_status &&
        (options->fetch || options->load_path != NULL || options->season != 0 ||
         options->seasons_from != 0 || options->import_path != NULL ||
         options->predict_home != NULL || options->predict_date != NULL))
    {
        return fail(error, error_size,
            "--model-status only checks the model; it cannot be combined with "
            "other data or prediction options.", "");
    }

    if (options->predict_home != NULL &&
        (options->fetch || options->import_path != NULL))
    {
        return fail(error, error_size,
            "--predict cannot be combined with --fetch or --import-history.", "");
    }

    if (options->predict_date != NULL && options->predict_home == NULL)
    {
        return fail(error, error_size, "--date needs --predict.", "");
    }

    if ((options->json || options->model_prefix != NULL) &&
        options->predict_home == NULL && !options->model_status)
    {
        return fail(error, error_size,
            "--json and --model are only used with --predict or --model-status.", "");
    }

    return 0;
}

void cli_print_usage(FILE *out, const char *program)
{
    fprintf(out,
        "Usage: %s [options]\n"
        "\n"
        "With no options the menu opens, and the saved season file is\n"
        "loaded first if it exists.\n"
        "\n"
        "Options:\n"
        "  --fetch       Download the season from the API, validate it and\n"
        "                save it to the CSV file\n"
        "  --load FILE   Load the matches from FILE (a CSV file)\n"
        "  --season YEAR Work with another season (default 2026). Together with\n"
        "                --fetch it downloads that season to\n"
        "                data/matches_epl_YEAR.csv; otherwise it loads that file\n"
        "  --import-history FILE\n"
        "                Convert the historical matches.csv (see data/external/)\n"
        "                into one data/matches_epl_YEAR.csv per season, then exit.\n"
        "                Existing season files are never overwritten.\n"
        "  --load-seasons FROM TO\n"
        "                Load and merge the saved seasons FROM..TO (for example\n"
        "                2021 2025) into one chronological dataset\n"
        "  --no-menu     Do not open the menu: print the standings and exit\n"
        "  --predict HOME AWAY\n"
        "                Predict home/draw/away probabilities for a match that has\n"
        "                not been played, with the frozen model (no odds), then exit.\n"
        "                Load the history first, for example\n"
        "                --load-seasons 1995 2026. Without --date the scheduled\n"
        "                match of the two teams in the loaded data is used.\n"
        "  --date YYYY-MM-DD\n"
        "                The date of the match to predict\n"
        "  --model PREFIX\n"
        "                Frozen model files PREFIX_frozen_model.txt and\n"
        "                PREFIX_manifest.txt (default data/stage5)\n"
        "  --model-status\n"
        "                Verify the frozen model and its manifest, then exit\n"
        "  --json        With --predict or --model-status: JSON output\n"
        "  -h, --help    Show this help\n",
        program
    );
}

int parse_menu_choice(const char *line, int min, int max)
{
    if (line == NULL)
    {
        return -1;
    }

    while (isspace((unsigned char)*line))
    {
        line++;
    }

    if (!isdigit((unsigned char)*line))
    {
        return -1;
    }

    long value = 0;

    while (isdigit((unsigned char)*line))
    {
        value = value * 10 + (*line - '0');

        /* Far beyond any menu; also keeps the number from overflowing. */
        if (value > 1000000)
        {
            return -1;
        }

        line++;
    }

    while (isspace((unsigned char)*line))
    {
        line++;
    }

    if (*line != '\0')
    {
        return -1;
    }

    return (value >= min && value <= max) ? (int)value : -1;
}