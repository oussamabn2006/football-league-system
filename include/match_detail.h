#ifndef MATCH_DETAIL_H
#define MATCH_DETAIL_H

#include "json_out.h"
#include "match.h"

/*
 * Stage 7b: what happened INSIDE a played match (goals with minute and assist, cards, line-ups with minutes,
 * shots, corners, fouls, referee, attendance, ground, half-time score).
 *
 * Source: the historical dataset folder (matches.csv, match_events.csv, player_matches.csv). It is read
 * only, one request at a time, streamed (nothing is stored), and it is DISPLAY ONLY: none of it feeds the
 * frozen model or any evaluation.
 *
 * Writes ONE JSON value (the value of the "details" key):
 *   {"available":false,"code":"...","message":"..."}     when nothing can be shown, with the reason
 *   {"available":true,"source":"historical dataset","info":{...},"stats":{...},"events":[...],
 *    "events_complete":bool,"lineups":{"home":[...],"away":[...]}}
 * Nothing is invented: a value the files do not hold is null, and a match whose data disagrees with the
 * season file (teams, date or score) is reported as unavailable instead of being shown.
 *
 * Codes: not_played, no_history, not_in_history, mismatch, read_error.
 */
void match_detail_write(JsonBuf *json, const char *history_dir, const Match *match);

#endif
