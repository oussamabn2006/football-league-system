import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { CBackend, BackendError, checkField } from '../backend.js';

const fake = path.join(path.dirname(fileURLToPath(import.meta.url)), 'fake_backend.js');
const make = (options = {}) => new CBackend({ command: process.execPath, args: [fake], ...options });

test('checkField accepts normal text and rejects control characters, empty and long fields', () => {
  checkField('Brighton & Hove Albion');
  checkField('Zürich FC');
  for (const bad of ['', 'a\tb', 'a\nb', 'a\rb', 'a\u0000b', 'a\u007fb', 'x'.repeat(201), undefined, 5, null]) {
    assert.throws(() => checkField(bad), (e) => e instanceof BackendError && e.code === 'bad_request');
  }
});

test('a request is answered and the ready message is kept', async () => {
  const backend = make();
  try {
    const answer = await backend.request(['meta']);
    assert.equal(answer.ok, true);
    assert.equal(answer.result.current_season, 2026);
    assert.equal(backend.ready.event, 'ready');
    assert.equal(backend.ready.matches, 3);
    assert.equal(backend.running, true);
  } finally {
    backend.close();
  }
});

test('fields are joined with TAB and a name containing spaces and symbols arrives intact', async () => {
  const backend = make();
  try {
    const answer = await backend.request(['echo', '2024', 'Brighton & Hove Albion', "O'Brien \"FC\""]);
    assert.deepEqual(answer.result.fields, ['echo', '2024', 'Brighton & Hove Albion', "O'Brien \"FC\""]);
  } finally {
    backend.close();
  }
});

test('control characters never reach the program', async () => {
  const backend = make();
  try {
    await assert.rejects(backend.request(['echo', 'a\tb']), (e) => e.code === 'bad_request');
    await assert.rejects(backend.request(['echo', 'a\nmeta']), (e) => e.code === 'bad_request');
    assert.equal(backend.running, false, 'nothing was started for an invalid request');
  } finally {
    backend.close();
  }
});

test('many concurrent requests are answered one at a time, each with its own answer', async () => {
  const backend = make();
  try {
    const jobs = Array.from({ length: 60 }, (_, i) => backend.request(['delay', String(i % 3), `id${i}`]));
    const answers = await Promise.all(jobs);
    answers.forEach((answer, i) => assert.equal(answer.result.fields[2], `id${i}`));
  } finally {
    backend.close();
  }
});

test('a request that is never answered times out, and the next request restarts the program', async () => {
  const backend = make({ timeoutMs: 300 });
  try {
    await assert.rejects(backend.request(['slow']), (e) => e.code === 'timeout');
    const answer = await backend.request(['meta']);
    assert.equal(answer.ok, true);
    assert.equal(answer.result.calls, 1, 'a fresh process answered (counters restarted)');
  } finally {
    backend.close();
  }
});

test('a crash is reported, and the next request restarts the program', async () => {
  const backend = make();
  try {
    await assert.rejects(backend.request(['crash']), (e) => e.code === 'backend_exited');
    const answer = await backend.request(['meta']);
    assert.equal(answer.ok, true);
  } finally {
    backend.close();
  }
});

test('an answer that is not JSON is a bad_response and the program is restarted afterwards', async () => {
  const backend = make();
  try {
    await assert.rejects(backend.request(['garbage']), (e) => e.code === 'bad_response' || e.code === 'backend_exited');
    const answer = await backend.request(['meta']);
    assert.equal(answer.ok, true);
  } finally {
    backend.close();
  }
});

test('a program that does not exist gives a clear backend_unavailable error, every time', async () => {
  const backend = new CBackend({ command: path.join(path.dirname(fake), 'no_such_program'), args: [] });
  try {
    for (let i = 0; i < 2; i++) {
      await assert.rejects(backend.request(['meta']), (e) => e.code === 'backend_unavailable' && /football_api|not found|Cannot start/.test(e.message));
    }
  } finally {
    backend.close();
  }
});

test('a program that never prints the ready line times out at start-up', async () => {
  const silent = new CBackend({ command: process.execPath, args: ['-e', 'setInterval(()=>{},1000)'], startupTimeoutMs: 300 });
  try {
    await assert.rejects(silent.request(['meta']), (e) => e.code === 'timeout');
  } finally {
    silent.close();
  }
});

test('after close() requests are refused and the program ends', async () => {
  const backend = make();
  await backend.request(['meta']);
  backend.close();
  await assert.rejects(backend.request(['meta']), (e) => e.code === 'backend_unavailable');
});
