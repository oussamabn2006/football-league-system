// Pure-logic tests: formatting, prediction display rules, date navigation, addresses, API client.
// Run: npm run test:logic   (no dependencies, no browser)
import test from 'node:test';
import assert from 'node:assert/strict';
import * as fmt from '../src/lib/format.js';
import { describePrediction, unavailableReason } from '../src/lib/predictions.js';
import * as dates from '../src/lib/dates.js';
import * as nav from '../src/lib/nav.js';
import { createApi, ApiError } from '../src/api.js';

test('seasonLabel accepts numbers and route strings', () => {
  assert.equal(fmt.seasonLabel(2025), '2025/26');
  assert.equal(fmt.seasonLabel('2025'), '2025/26');
  assert.equal(fmt.seasonLabel(1999), '1999/00');
  assert.equal(fmt.seasonLabel('abc'), 'abc');
});

test('date helpers reject impossible dates and are timezone independent', () => {
  assert.equal(fmt.parseIsoDate('2026-02-30'), null);
  assert.equal(fmt.parseIsoDate('2026-12-05').weekday, 6);
  assert.equal(fmt.formatDate('2026-12-05'), 'Sat 5 Dec 2026');
  assert.equal(fmt.formatDate('2026-12-05', { weekday: false, year: false }), '5 Dec');
  assert.equal(fmt.formatDate('nonsense'), 'nonsense');
  assert.equal(fmt.formatDate(null), '');
  assert.equal(fmt.formatKickoff('2026-12-05T15:00:00Z'), '15:00 UTC');
  assert.equal(fmt.formatKickoff('17:30'), '17:30');
  assert.equal(fmt.formatKickoff(''), '');
});

test('wholePercents always sums to 100 or refuses', () => {
  for (const v of [[0.6118, 0.2039, 0.1843], [1 / 3, 1 / 3, 1 / 3], [0.5, 0.5, 0], [1, 0, 0], [0.505, 0.255, 0.24]]) {
    const p = fmt.wholePercents(v);
    assert.equal(p.reduce((a, b) => a + b, 0), 100, JSON.stringify(v));
    assert.ok(p.every(Number.isInteger));
  }
  assert.deepEqual(fmt.wholePercents([0.6118, 0.2039, 0.1843]), [61, 20, 19]);
  for (const bad of [null, [1, 2], [NaN, 0.5, 0.5], [-0.1, 0.6, 0.5], [1.2, 0, 0], [0, 0, 0], ['a', 'b', 'c']]) assert.equal(fmt.wholePercents(bad), null);
});

test('initials, hue, plural, signed, resultWord', () => {
  assert.equal(fmt.initials('Arsenal'), 'AR');
  assert.equal(fmt.initials('Manchester United').length <= 3, true);
  assert.equal(fmt.hueFor('Arsenal'), fmt.hueFor('Arsenal'));
  assert.equal(fmt.plural(1, 'match', 'matches'), '1 match');
  assert.equal(fmt.plural(3, 'match', 'matches'), '3 matches');
  assert.equal(fmt.signed(3), '+3'); assert.equal(fmt.signed(0), '0'); assert.equal(fmt.signed(-2), '-2');
  assert.equal(fmt.resultWord('W'), 'Win'); assert.equal(fmt.resultWord('x'), '');
});

test('statusInfo covers every status and unknown ones', () => {
  assert.equal(fmt.statusInfo({ finished: true, status: 'closed' }).label, 'Full time');
  for (const s of ['scheduled', 'in_progress', 'postponed', 'delayed', 'suspended', 'canceled']) assert.ok(fmt.statusInfo({ finished: false, status: s }).label);
  assert.equal(fmt.statusInfo({ finished: false, status: 'weird' }).label, 'weird');
  assert.equal(fmt.statusInfo({ finished: false }).label, 'Unknown');
});

test('describePrediction never invents numbers', () => {
  assert.equal(describePrediction(null).kind, 'none');
  assert.equal(describePrediction(undefined).kind, 'none');
  const ok = describePrediction({ status: 'ok', home: 0.6118, draw: 0.2039, away: 0.1843, home_previous_matches: 30, away_previous_matches: 31, imputed_inputs: [] });
  assert.equal(ok.kind, 'ok'); assert.equal(ok.mostLikely, 'home'); assert.deepEqual(ok.segments.map((s) => s.percent), [61, 20, 19]);
  const un = describePrediction({ status: 'unavailable', code: 'insufficient_history', message: 'x' });
  assert.equal(un.kind, 'unavailable'); assert.match(un.reason, /5 earlier matches/);
  assert.equal(describePrediction({ status: 'ok', home: NaN, draw: 0.5, away: 0.5 }).kind, 'unavailable');
  assert.equal(describePrediction({ status: 'weird' }).kind, 'unavailable');
  assert.equal(unavailableReason('zzz', 'custom text'), 'custom text');
  assert.ok(unavailableReason('zzz'));
});

const D = ['2026-08-22', '2026-08-29', '2026-09-05', '2026-09-12', '2026-09-19', '2026-09-26', '2026-10-03'].map((date) => ({ date, matches: 10, finished: 0, upcoming: 10 }));
test('date navigation', () => {
  assert.equal(dates.nearestDate(D, '2026-09-01'), '2026-08-29');
  assert.equal(dates.nearestDate(D, '2026-09-03'), '2026-09-05');
  assert.equal(dates.nearestDate([], '2026-09-03'), null);
  assert.equal(dates.nearestDate(D, 'junk'), null);
  assert.equal(dates.adjacentDate(D, '2026-09-05', -1), '2026-08-29');
  assert.equal(dates.adjacentDate(D, '2026-08-22', -1), null);
  assert.equal(dates.adjacentDate(D, '2026-10-03', 1), null);
  assert.equal(dates.adjacentDate(D, '2000-01-01', 1), null);
  assert.equal(dates.nearbyDates(D, '2026-09-12', 2).length, 5);
  assert.equal(dates.nearbyDates(D, '2026-08-22', 3)[0].date, '2026-08-22');
  assert.equal(dates.nearbyDates(D, '2026-10-03', 3).at(-1).date, '2026-10-03');
  assert.equal(dates.nearbyDates(D.slice(0, 2), '2026-08-22', 3).length, 2);
  assert.deepEqual(dates.nearbyDates([], 'x'), []);
  const info = { dates: D, next_date: '2026-09-05', last_date: '2026-10-03' };
  assert.equal(dates.defaultDate(info, '2026-09-12'), '2026-09-12');
  assert.equal(dates.defaultDate(info, '2026-09-13'), '2026-09-12');
  assert.equal(dates.defaultDate(info, null), '2026-09-05');
  assert.equal(dates.defaultDate({ dates: D, next_date: null, last_date: '2026-10-03' }, null), '2026-10-03');
  assert.equal(dates.defaultDate({ dates: [], next_date: null, last_date: null }, null), null);
});

test('addresses and navigation', () => {
  assert.equal(nav.fixturesPath(2025), '/fixtures/2025');
  assert.equal(nav.fixturesPath(2025, '2026-01-02'), '/fixtures/2025?date=2026-01-02');
  assert.equal(nav.teamPath(2025, 'Brighton & Hove Albion'), '/team/2025/Brighton%20%26%20Hove%20Albion');
  assert.equal(nav.matchPath('a/b c'), '/match/a%2Fb%20c');
  assert.equal(nav.seasonFromMatchId('2025-375'), 2025);
  assert.equal(nav.seasonFromMatchId('epl-20261129-liv-eve'), 2026);
  assert.equal(nav.seasonFromMatchId('g0'), null);
  assert.equal(nav.seasonSwitchTarget('/standings/2024', 2020), '/standings/2020');
  assert.equal(nav.seasonSwitchTarget('/team/2024/Arsenal', 2020), '/standings/2020');
  assert.equal(nav.seasonSwitchTarget('/fixtures/2024', 2020), '/fixtures/2020');
  assert.equal(nav.seasonSwitchTarget('/match/x', 2020), '/fixtures/2020');
  assert.equal(nav.sectionOf('/team/2024/Arsenal'), 'standings');
  assert.equal(nav.sectionOf('/match/x'), 'fixtures');
  assert.equal(nav.sectionOf('/'), '');
});

function fakeFetch(handler) {
  const calls = [];
  const impl = async (url, init) => { calls.push({ url, init }); return handler(url, init); };
  impl.calls = calls;
  return impl;
}
const json = (status, body) => ({ ok: status >= 200 && status < 300, status, json: async () => body });

test('api client builds the right requests and returns bridge JSON', async () => {
  const f = fakeFetch(() => json(200, { hello: 1 }));
  const api = createApi(f);
  await api.meta(); await api.dates(2025); await api.fixtures(2025, '2026-01-02'); await api.standings(2025); await api.team(2025, 'A B'); await api.match('g/1'); await api.reload();
  assert.deepEqual(f.calls.map((c) => c.url), [
    '/api/meta', '/api/seasons/2025/dates', '/api/seasons/2025/fixtures?date=2026-01-02', '/api/seasons/2025/standings', '/api/seasons/2025/teams/A%20B', '/api/matches/g%2F1', '/api/reload',
  ]);
  assert.equal(f.calls[6].init.method, 'POST');
  assert.ok(f.calls.slice(0, 6).every((c) => c.init.method === 'GET'));
});

test('api client errors: bridge error body, bad body, network, abort', async () => {
  let e = await createApi(fakeFetch(() => json(404, { error: { code: 'not_found', message: 'No such team' } }))).team(1, 'x').catch((x) => x);
  assert.ok(e instanceof ApiError); assert.equal(e.code, 'not_found'); assert.equal(e.status, 404); assert.equal(e.message, 'No such team');
  e = await createApi(fakeFetch(() => ({ ok: false, status: 502, json: async () => { throw new Error('x'); } }))).meta().catch((x) => x);
  assert.equal(e.code, 'http_502');
  e = await createApi(fakeFetch(() => ({ ok: true, status: 200, json: async () => 'text' }))).meta().catch((x) => x);
  assert.equal(e.code, 'bad_response');
  e = await createApi(fakeFetch(() => { throw new TypeError('failed'); })).meta().catch((x) => x);
  assert.equal(e.code, 'network'); assert.match(e.message, /npm run server/);
  const abort = Object.assign(new Error('a'), { name: 'AbortError' });
  e = await createApi(fakeFetch(() => { throw abort; })).meta().catch((x) => x);
  assert.equal(e.name, 'AbortError');
});
