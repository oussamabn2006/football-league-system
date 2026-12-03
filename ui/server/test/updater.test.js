import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import { Updater } from '../updater.js';
import { createServer } from '../server.js';

const okExec = (log) => (cmd, args, opts, cb) => { log.push({ cmd, args, opts }); setImmediate(() => cb(null, 'done\n', '')); };
const failExec = (message) => (cmd, args, opts, cb) => setImmediate(() => cb(Object.assign(new Error('exit 1'), { code: 1 }), '', `line\n${message}\n`));

test('a successful update runs the command without a shell, then reloads, and records the time', async () => {
  const log = []; let reloads = 0;
  const u = new Updater({ command: 'football_system', args: ['--fetch', '--no-menu'], cwd: '/p', execImpl: okExec(log), onUpdated: async () => { reloads++; }, now: () => Date.parse('2026-11-30T10:00:00Z') });
  const s = await u.run();
  assert.equal(reloads, 1); assert.equal(s.last_success, '2026-11-30T10:00:00.000Z'); assert.equal(s.last_error, null); assert.equal(s.running, false);
  assert.deepEqual(log[0].args, ['--fetch', '--no-menu']); assert.equal(log[0].opts.cwd, '/p'); assert.equal(log[0].opts.shell, undefined);
});

test('a failed download keeps the old success time, reports the reason and does not reload', async () => {
  let reloads = 0;
  const u = new Updater({ command: 'x', execImpl: failExec('The API returned no valid matches. Existing data was not changed.'), onUpdated: async () => { reloads++; } });
  const s = await u.run();
  assert.equal(reloads, 0); assert.equal(s.last_success, null); assert.match(s.last_error, /Existing data was not changed/);
});

test('a reload failure is reported; concurrent runs share one execution; disabled never runs', async () => {
  let runs = 0;
  const slow = (c, a, o, cb) => { runs++; setTimeout(() => cb(null, '', ''), 20); };
  const u = new Updater({ command: 'x', execImpl: slow, onUpdated: async () => { throw new Error('boom'); } });
  const [a, b] = await Promise.all([u.run(), u.run()]);
  assert.equal(runs, 1); assert.match(a.last_error, /reloading failed: boom/); assert.deepEqual(a, b);
  const d = new Updater({ command: 'x', execImpl: slow, disabledReason: 'no binary' });
  const s = await d.run();
  assert.equal(runs, 1); assert.equal(s.enabled, false); assert.equal(s.disabled_reason, 'no binary');
});

test('start() updates immediately and then on the interval', async () => {
  let runs = 0;
  const u = new Updater({ command: 'x', intervalMs: 15, execImpl: (c, a, o, cb) => { runs++; setImmediate(() => cb(null, '', '')); }, onUpdated: async () => {} });
  u.start();
  await new Promise((r) => setTimeout(r, 80));
  u.stop();
  assert.ok(runs >= 3, `runs=${runs}`);
});

function call(port, url, method = 'GET') {
  return new Promise((resolve, reject) => {
    const req = http.request({ host: '127.0.0.1', port, path: url, method }, (res) => {
      let t = ''; res.on('data', (c) => (t += c)); res.on('end', () => resolve({ status: res.statusCode, json: JSON.parse(t) }));
    });
    req.on('error', reject); req.end();
  });
}

test('/api/update: GET status, POST runs, other methods refused, 404 without updater', async () => {
  const backend = { running: true, ready: true, request: async () => ({ ok: true, result: {} }) };
  const u = new Updater({ command: 'x', execImpl: okExec([]), onUpdated: async () => {} });
  const server = createServer({ backend, staticDir: null, updater: u });
  const bare = createServer({ backend, staticDir: null });
  await Promise.all([server, bare].map((s) => new Promise((r) => s.listen(0, '127.0.0.1', r))));
  try {
    const p = server.address().port;
    assert.equal((await call(p, '/api/update')).json.last_success, null);
    const post = await call(p, '/api/update', 'POST');
    assert.equal(post.status, 200); assert.ok(post.json.last_success);
    assert.equal((await call(p, '/api/update', 'DELETE')).status, 405);
    assert.equal((await call(bare.address().port, '/api/update')).status, 404);
  } finally { server.close(); bare.close(); }
});
