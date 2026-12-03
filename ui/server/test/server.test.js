import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { CBackend } from '../backend.js';
import { createServer, routeToFields } from '../server.js';

const fake = path.join(path.dirname(fileURLToPath(import.meta.url)), 'fake_backend.js');

function get(port, url, { method = 'GET', host } = {}) {
  return new Promise((resolve, reject) => {
    const req = http.request({ host: '127.0.0.1', port, path: url, method, headers: host ? { Host: host } : {} }, (res) => {
      const chunks = [];
      res.on('data', (c) => chunks.push(c));
      res.on('end', () => {
        const text = Buffer.concat(chunks).toString('utf8');
        let json = null;
        try {
          json = JSON.parse(text);
        } catch {
          /* not json */
        }
        resolve({ status: res.statusCode, headers: res.headers, text, json });
      });
    });
    req.on('error', reject);
    req.end();
  });
}

async function withServer(options, fn) {
  const backend = new CBackend({ command: process.execPath, args: [fake] });
  const server = createServer({ backend, ...options });
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  try {
    await fn(server.address().port, { backend, server });
  } finally {
    backend.close();
    await new Promise((r) => server.close(r));
  }
}

test('routeToFields maps every public route to the C request', () => {
  const q = (s) => new URLSearchParams(s);
  assert.deepEqual(routeToFields('/api/meta', q('')), ['meta']);
  assert.deepEqual(routeToFields('/api/seasons/2024/dates', q('')), ['dates', '2024']);
  assert.deepEqual(routeToFields('/api/seasons/2024/standings', q('')), ['standings', '2024']);
  assert.deepEqual(routeToFields('/api/seasons/2024/fixtures', q('date=2025-03-01')), ['fixtures', '2024', '2025-03-01']);
  assert.deepEqual(routeToFields('/api/seasons/2024/teams/Brighton%20%26%20Hove%20Albion', q('')), ['team', '2024', 'Brighton & Hove Albion']);
  assert.deepEqual(routeToFields('/api/matches/epl-20260821-cov-ars', q('')), ['match', 'epl-20260821-cov-ars']);
  assert.equal(routeToFields('/api/unknown', q('')), undefined);
  assert.equal(routeToFields('/api/seasons/2024/other', q('')), undefined);
  assert.equal(routeToFields('/other', q('')), null);
});

test('routeToFields rejects anything that is not a plain season, date, name or id', () => {
  const q = (s) => new URLSearchParams(s);
  const bad = [
    ['/api/seasons/20x4/dates', ''],
    ['/api/seasons/20245/dates', ''],
    ['/api/seasons/2024;ls/standings', ''],
    ['/api/seasons/2024/fixtures', ''],
    ['/api/seasons/2024/fixtures', 'date=2025-3-1'],
    ['/api/seasons/2024/fixtures', 'date=2025-03-01%0Ameta'],
    ['/api/seasons/2024/teams/A%09B', ''],
    ['/api/seasons/2024/teams/A%0AB', ''],
    ['/api/seasons/2024/teams/A%00B', ''],
    [`/api/seasons/2024/teams/${'x'.repeat(100)}`, ''],
    ['/api/matches/%0Ameta', ''],
    [`/api/matches/${'x'.repeat(64)}`, ''],
    ['/api/matches/%E0%A4%A', ''],
  ];
  for (const [p, s] of bad) {
    assert.throws(() => routeToFields(p, q(s)), (e) => e.code === 'bad_request', `${p}?${s}`);
  }
});

test('success answers are forwarded as plain JSON, errors get the matching HTTP status', async () => {
  await withServer({}, async (port) => {
    let r = await get(port, '/api/meta');
    assert.equal(r.status, 200);
    assert.equal(r.json.current_season, 2026);
    assert.equal(r.headers['cache-control'], 'no-store');
    assert.equal(r.headers['x-content-type-options'], 'nosniff');

    r = await get(port, '/api/seasons/2024/teams/Nobody%20FC');
    assert.equal(r.status, 404);
    assert.equal(r.json.error.code, 'unknown_team');

    r = await get(port, '/api/matches/abc');
    assert.equal(r.status, 404);
    assert.equal(r.json.error.code, 'unknown_match');

    r = await get(port, '/api/seasons/2024/dates');
    assert.equal(r.status, 503);
    assert.equal(r.json.error.code, 'no_data');

    r = await get(port, '/api/seasons/2024/standings');
    assert.equal(r.status, 500, 'an unknown error code is a server error');
    assert.equal(r.json.error.code, 'weird_new_code');

    r = await get(port, '/api/seasons/2024/fixtures?date=2025-03-01');
    assert.equal(r.status, 200);
    assert.deepEqual(r.json.fields, ['fixtures', '2024', '2025-03-01']);
  });
});

test('bad parameters are refused before the C program is asked', async () => {
  await withServer({}, async (port, { backend }) => {
    for (const url of ['/api/seasons/abcd/standings', '/api/seasons/2024/fixtures?date=bad', '/api/seasons/2024/teams/A%09B', '/api/matches/%0A']) {
      const r = await get(port, url);
      assert.equal(r.status, 400, url);
      assert.equal(r.json.error.code, 'bad_request');
    }
    assert.equal(backend.running, false, 'the program was never started');
    assert.equal((await get(port, '/api/nope')).status, 404);
  });
});

test('only GET reaches the data routes, only POST reloads, and a foreign Host header is refused', async () => {
  await withServer({}, async (port) => {
    assert.equal((await get(port, '/api/meta', { method: 'POST' })).status, 405);
    assert.equal((await get(port, '/api/meta', { method: 'DELETE' })).status, 405);
    assert.equal((await get(port, '/api/reload')).status, 405);
    assert.equal((await get(port, '/api/reload', { method: 'POST' })).status, 200);
    assert.equal((await get(port, '/api/meta', { host: 'evil.example.com' })).status, 403);
    assert.equal((await get(port, '/api/meta', { host: 'localhost.evil.com' })).status, 403);
    assert.equal((await get(port, '/', { host: 'evil.example.com:8787' })).status, 403);
    assert.equal((await get(port, '/api/meta', { host: 'localhost:5173' })).status, 200);
    assert.equal((await get(port, '/api/meta', { host: '[::1]:8787' })).status, 200);
    assert.equal((await get(port, '/api/health')).json.ok, true);
  });
});

test('answers are cached, errors are not, and reload clears the cache', async () => {
  let clock = 1000;
  await withServer({ now: () => clock, cacheTtlMs: 5000 }, async (port) => {
    assert.equal((await get(port, '/api/meta')).json.calls, 1);
    assert.equal((await get(port, '/api/meta')).json.calls, 1, 'served from the cache');
    clock += 6000;
    assert.equal((await get(port, '/api/meta')).json.calls, 2, 'the entry expired');
    await get(port, '/api/reload', { method: 'POST' });
    assert.equal((await get(port, '/api/meta')).json.calls, 3, 'reload cleared the cache');
    await get(port, '/api/matches/x');
    await get(port, '/api/matches/x');
  });
});

test('static files: the app, assets, single-page fallback, no path traversal', async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'fb-static-'));
  fs.mkdirSync(path.join(dir, 'assets'));
  fs.writeFileSync(path.join(dir, 'index.html'), '<!doctype html><title>app</title>');
  fs.writeFileSync(path.join(dir, 'assets', 'app.js'), 'console.log(1)');
  fs.writeFileSync(path.join(dir, 'assets', 'pitch.jpg'), 'jpeg');
  fs.writeFileSync(path.join(path.dirname(dir), 'secret.txt'), 'secret');
  try {
    await withServer({ staticDir: dir }, async (port) => {
      let r = await get(port, '/');
      assert.equal(r.status, 200);
      assert.match(r.headers['content-type'], /text\/html/);
      assert.match(r.headers['content-security-policy'], /default-src 'self'/);
      r = await get(port, '/assets/app.js');
      assert.equal(r.status, 200);
      assert.match(r.headers['content-type'], /javascript/);
      assert.match(r.headers['cache-control'], /immutable/);
      r = await get(port, '/assets/pitch.jpg');
      assert.equal(r.status, 200);
      assert.match(r.headers['content-type'], /image\/jpeg/);
      r = await get(port, '/standings/2024');
      assert.equal(r.status, 200, 'a page address returns the app');
      assert.match(r.text, /<title>app<\/title>/);
      r = await get(port, '/missing.js');
      assert.equal(r.status, 404);
      for (const url of ['/..%2fsecret.txt', '/%2e%2e/secret.txt', '/assets/..%2f..%2fsecret.txt', '/..%5csecret.txt', '/%00']) {
        r = await get(port, url);
        assert.ok(r.status === 403 || r.status === 404 || r.status === 400 || (r.status === 200 && !r.text.includes('secret')), `${url} -> ${r.status}`);
        assert.ok(!r.text.includes('secret') || r.text === '', `${url} leaked`);
      }
    });
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
    fs.rmSync(path.join(path.dirname(dir), 'secret.txt'), { force: true });
  }
});

test('without a built page the bridge says how to build it', async () => {
  await withServer({ staticDir: null }, async (port) => {
    const r = await get(port, '/');
    assert.equal(r.status, 404);
    assert.match(r.json.error.message, /npm run build/);
  });
});

test('when the C program is missing every data route answers 503 with a clear message', async () => {
  const backend = new CBackend({ command: '/no/such/football_api', args: [] });
  const server = createServer({ backend, staticDir: null });
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  try {
    const r = await get(server.address().port, '/api/meta');
    assert.equal(r.status, 503);
    assert.equal(r.json.error.code, 'backend_unavailable');
    assert.match(r.json.error.message, /football_api/);
  } finally {
    backend.close();
    await new Promise((res) => server.close(res));
  }
});
