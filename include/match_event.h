#ifndef MATCH_EVENT_H
#define MATCH_EVENT_H

#include <stdbool.h>
#include <stddef.h>
#include "match.h"

/*
 * One event inside a match (match_events.csv): a goal, card... linked to its
 * match by match_id and to players by player_id (the same ids as in
 * player_matches.csv).
 *
 * LEAKAGE WARNING: events happen DURING the match. Use them only to build
 * features for later matches. 78 matches have no events at all; the absence
 * of events is therefore NOT proof that nothing happened.
 */

#define EVENT_MATCH_ID_SIZE 16
#define EVENT_NAME_SIZE 64

typedef enum
{
    EVENT_GOAL,
    EVENT_PENALTY_GOAL,
    EVENT_OWN_GOAL,
    EVENT_YELLOW_CARD,
    EVENT_SECOND_YELLOW,
    EVENT_RED_CARD
} EventType;

typedef struct
{
    char match_id[EVENT_MATCH_ID_SIZE];
    int minute;                       /* 0..130 */
    EventType type;
    char team[TEAM_NAME_SIZE];        /* team the event is credited to (for an own goal: see file semantics) */
    int player_id;
    char player[EVENT_NAME_SIZE];
    bool has_assist;
    int assist_id;
    char assist[EVENT_NAME_SIZE];
} MatchEvent;

typedef struct
{
    size_t rows_read;
    size_t delivered;
    size_t invalid_rows;
    bool stopped_early;
    char first_problem[200];
} EventLoadReport;

typedef bool (*MatchEventCallback)(const MatchEvent *event, void *context);

/* Name of an event type ("Goal", "Yellow card"...), as in the file. */
const char *event_type_name(EventType type);

/*
 * Streams match_events.csv row by row (nothing stored). Same contract as the
 * other streams. A row is bad when: unknown event type, minute not in
 * 0..130, missing player, or an assist given for something that is not a
 * goal / penalty goal.
 */
int match_events_stream(
    const char *path,
    MatchEventCallback callback,
    void *context,
    EventLoadReport *report,
    char *error,
    size_t error_size
);

#endif