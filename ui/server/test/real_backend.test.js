// Integration test with the REAL football_api program on SYNTHETIC demo data (made by make_demo_data).
// Skipped unless FOOTBALL_API_BIN and FOOTBALL_DEMO_DIR are set (CTest sets them).
import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import { CBackend } from '../backend.js';
import { createServer } from '../server.js';

const bin = process.env.FOOTBALL_API_BIN;
const dir = process.env.FOOTBALL_DEMO_DIR;
const skip = !bin || !dir ? 'FOOTBALL_API_BIN / FOOTBALL_DEMO_DIR not set' : false;

function get(port, url) {
  return new Promise((resolve, reject) => {
    http.get({ host: '127.0.0.1', port, path: url }, (res) => {
      let text = '';
      res.on('data', (c) => (text += c));
      res.on('end', () => resolve({ status: res.statusCode, json: JSON.parse(text) }));
    }).on('error', reject);
  });
}

test('browser API -> bridge -> football_api on synthetic data', { skip }, async () => {
  const backend = new CBackend({ command: bin, args: ['--data-dir', dir, '--model', `${dir}/stage5`, '--stdio'] });
  const server = createServer({ backend, staticDir: null });
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  const port = server.address().port;
  try {
    const meta = (await get(port, '/api/meta')).json;
    assert.equal(meta.current_season, 2021);
    assert.equal(meta.model.ready, true);
    assert.equal(meta.seasons.length, 13);

    const dates = (await get(port, '/api/seasons/2021/dates')).json;
    assert.ok(dates.next_date);
    const fixtures = (await get(port, `/api/seasons/2021/fixtures?date=${dates.next_date}`)).json;
    assert.equal(fixtures.matches.length, 4);
    for (const m of fixtures.matches) {
      assert.equal(m.prediction.status, 'ok');
      const { home, draw, away } = m.prediction;
      assert.ok(Math.abs(home + draw + away - 1) < 1e-7);
    }

    const standings = (await get(port, '/api/seasons/2015/standings')).json;
    assert.equal(standings.rows.length, 8);
    assert.equal(standings.rows[0].position, 1);

    const team = (await get(port, `/api/seasons/2021/teams/${encodeURIComponent('Alpha FC')}`)).json;
    assert.equal(team.overall.played, 6);

    const id = fixtures.matches[0].game_id;
    const match = (await get(port, `/api/matches/${id}`)).json;
    assert.equal(match.prediction.status, 'ok');
    assert.deepEqual(match.prediction.home, fixtures.matches[0].prediction.home);

    const past = (await get(port, `/api/seasons/2015/fixtures?date=2015-08-10`)).json;
    assert.ok(past.matches.length > 0);
    assert.ok(past.matches.every((m) => m.prediction === null && m.finished));

    const missing = await get(port, '/api/seasons/1990/standings');
    assert.equal(missing.status, 404);
    assert.equal(missing.json.error.code, 'unknown_season');
  } finally {
    backend.close();
    await new Promise((r) => server.close(r));
  }
});
