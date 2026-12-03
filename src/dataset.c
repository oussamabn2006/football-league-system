#include "dataset.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "match_query.h"
#include "match_storage.h"
#include "match_validation.h"

#define PATH_SIZE 260

/* Writes a message into the caller's error buffer (if there is one). */
static int fail(char *error, size_t error_size, const char *message)
{
    if (error != NULL && error_size > 0)
    {
        snprintf(error, error_size, "%s", message);
    }

    return -1;
}

int dataset_season_path(
    char *out,
    size_t out_size,
    const char *dir,
    const char *league,
    int season
)
{
    if (out == NULL || out_size == 0 || dir == NULL || league == NULL ||
        league[0] == '\0' || season <= 0)
    {
        return -1;
    }

    int written;

    if (dir[0] == '\0')
    {
        written = snprintf(out, out_size, "matches_%s_%d.csv", league, season);
    }
    else
    {
        written = snprintf(out, out_size, "%s/matches_%s_%d.csv", dir, league, season);
    }

    if (written < 0 || (size_t)written >= out_size)
    {
        out[0] = '\0';
        return -1;
    }

    return 0;
}

/* ---------------- summary ---------------- */

static size_t season_index(const DatasetReport *report, int season)
{
    for (size_t i = 0; i < report->season_count; i++)
    {
        if (report->seasons[i].season == season)
        {
            return i;
        }
    }

    return (size_t)-1;
}

void dataset_summarize(const Match matches[], size_t count, DatasetReport *report)
{
    if (report == NULL)
    {
        return;
    }

    report->season_count = 0;

    if (matches == NULL)
    {
        return;
    }

    /* Collect the seasons, in ascending order. */
    for (size_t i = 0; i < count; i++)
    {
        int season = matches[i].season;

        if (season_index(report, season) != (size_t)-1 ||
            report->season_count >= DATASET_MAX_SEASONS)
        {
            continue;
        }

        size_t at = report->season_count++;

        while (at > 0 && report->seasons[at - 1].season > season)
        {
            report->seasons[at] = report->seasons[at - 1];
            at--;
        }

        memset(&report->seasons[at], 0, sizeof report->seasons[at]);
        report->seasons[at].season = season;
    }

    for (size_t s = 0; s < report->season_count; s++)
    {
        SeasonSummary *summary = &report->seasons[s];
        Match *own = malloc((count > 0 ? count : 1) * sizeof *own);

        if (own == NULL)
        {
            continue;
        }

        size_t own_count = 0;

        for (size_t i = 0; i < count; i++)
        {
            const Match *m = &matches[i];

            if (m->season != summary->season)
            {
                continue;
            }

            own[own_count++] = *m;
            summary->matches++;

            if (match_is_finished(m))
            {
                summary->finished++;
            }
            else if (match_is_upcoming(m))
            {
                summary->upcoming++;
            }

            if (summary->first_date[0] == '\0' ||
                strcmp(m->date, summary->first_date) < 0)
            {
                memcpy(summary->first_date, m->date, DATE_SIZE);
            }

            if (strcmp(m->date, summary->last_date) > 0)
            {
                memcpy(summary->last_date, m->date, DATE_SIZE);
            }
        }

        TeamList teams;
        summary->teams = list_teams(own, own_count, &teams);
        free(own);

        summary->complete =
            summary->teams >= 2 &&
            summary->teams < MAX_LISTED_TEAMS &&
            summary->matches == summary->teams * (summary->teams - 1) &&
            summary->finished == summary->matches;
    }
}

void dataset_print_report(const DatasetReport *report)
{
    if (report == NULL)
    {
        return;
    }

    printf("\n%-8s %8s %9s %9s %6s  %-10s  %-10s  %s\n",
           "SEASON", "MATCHES", "FINISHED", "UPCOMING", "TEAMS",
           "FIRST", "LAST", "");

    for (size_t i = 0; i < report->season_count; i++)
    {
        const SeasonSummary *s = &report->seasons[i];

        printf("%-8d %8zu %9zu %9zu %6zu  %-10s  %-10s  %s\n",
               s->season, s->matches, s->finished, s->upcoming, s->teams,
               s->first_date, s->last_date,
               s->complete ? "complete" : "partial");
    }

    if (report->invalid > 0 || report->duplicates > 0)
    {
        printf("Dropped: %zu invalid, %zu duplicate records.\n",
               report->invalid, report->duplicates);
    }

    if (report->wrong_season > 0)
    {
        printf("Warning: %zu records are in a file of another season.\n",
               report->wrong_season);
    }
}

/* ---------------- loading ---------------- */

int dataset_load_seasons(
    const char *dir,
    const char *league,
    int from,
    int to,
    Match **matches_out,
    size_t *count_out,
    DatasetReport *report,
    char *error,
    size_t error_size
)
{
    if (matches_out == NULL || count_out == NULL || report == NULL ||
        dir == NULL || league == NULL)
    {
        return fail(error, error_size, "Invalid arguments.");
    }

    *matches_out = NULL;
    *count_out = 0;
    memset(report, 0, sizeof *report);

    if (from <= 0 || to < from || to - from + 1 > DATASET_MAX_SEASONS)
    {
        return fail(error, error_size, "Invalid season range.");
    }

    Match *all = NULL;
    size_t total = 0;

    for (int season = from; season <= to; season++)
    {
        char path[PATH_SIZE];

        if (dataset_season_path(path, sizeof path, dir, league, season) != 0)
        {
            free(all);
            return fail(error, error_size, "A season file name is too long.");
        }

        Match *part = NULL;
        size_t part_count = 0;

        if (load_matches_csv(path, &part, &part_count) != 0)
        {
            free(all);

            if (error != NULL && error_size > 0)
            {
                snprintf(error, error_size,
                    "Cannot load %s (missing or damaged). "
                    "To download that season: --season %d --fetch",
                    path, season);
            }

            return -1;
        }

        report->files_loaded++;

        for (size_t i = 0; i < part_count; i++)
        {
            if (part[i].season != season)
            {
                report->wrong_season++;
            }
        }

        if (part_count > 0)
        {
            if (total > SIZE_MAX / sizeof(Match) - part_count)
            {
                free(part);
                free(all);
                return fail(error, error_size, "Too many matches.");
            }

            Match *bigger = realloc(all, (total + part_count) * sizeof *bigger);

            if (bigger == NULL)
            {
                free(part);
                free(all);
                return fail(error, error_size, "Not enough memory.");
            }

            all = bigger;
            memcpy(all + total, part, part_count * sizeof *part);
            total += part_count;
        }

        free(part);
    }

    if (total == 0)
    {
        free(all);
        return fail(error, error_size, "The season files contain no matches.");
    }

    ValidationReport validation;

    if (validate_and_deduplicate_matches(all, &total, &validation) != 0)
    {
        free(all);
        return fail(error, error_size, "Match validation failed.");
    }

    if (total == 0)
    {
        free(all);
        return fail(error, error_size, "The season files contain no valid matches.");
    }

    report->invalid = validation.invalid_count;
    report->duplicates = validation.duplicate_count;

    sort_matches_by_date(all, total, false);
    dataset_summarize(all, total, report);

    *matches_out = all;
    *count_out = total;
    return 0;
}