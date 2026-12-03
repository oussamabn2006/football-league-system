/*
 * The connection to the C program (football_api --stdio).
 *
 * One long-running child process keeps the match data in memory. Requests are sent one at a time as a
 * single line (fields separated by TAB) and answered with one JSON line. Nothing is ever put into a shell:
 * the program is started with an argument array and every field is checked before it is written.
 */
import { spawn } from 'node:child_process';
import { StringDecoder } from 'node:string_decoder';

export class BackendError extends Error {
  constructor(code, message) {
    super(message);
    this.name = 'BackendError';
    this.code = code;
  }
}

const MAX_FIELD = 200;
const MAX_LINE = 64 * 1024 * 1024;

/** A field may not contain control characters (TAB would split it, a newline would end the request). */
export function checkField(field) {
  if (typeof field !== 'string' || field.length === 0 || field.length > MAX_FIELD) {
    throw new BackendError('bad_request', 'A request field is empty or too long.');
  }
  // eslint-disable-next-line no-control-regex
  if (/[\u0000-\u001f\u007f]/.test(field)) {
    throw new BackendError('bad_request', 'A request field contains control characters.');
  }
}

export class CBackend {
  #command;
  #args;
  #timeoutMs;
  #startupTimeoutMs;
  #cwd;
  #spawn;
  #child = null;
  #starting = null;
  #queue = [];
  #current = null;
  #decoder = null;
  #pending = '';
  #waitingForReady = null;
  #closed = false;
  ready = null; // the first line the program printed

  constructor({ command, args = [], cwd = process.cwd(), timeoutMs = 30000, startupTimeoutMs = 120000, spawnImpl = spawn }) {
    this.#command = command;
    this.#args = args;
    this.#cwd = cwd;
    this.#timeoutMs = timeoutMs;
    this.#startupTimeoutMs = startupTimeoutMs;
    this.#spawn = spawnImpl;
  }

  get running() {
    return this.#child !== null;
  }

  /** Sends one request and resolves with the parsed answer object ({ok:true,result} or {ok:false,error}). */
  request(fields) {
    if (this.#closed) return Promise.reject(new BackendError('backend_unavailable', 'The bridge is shutting down.'));
    try {
      fields.forEach(checkField);
    } catch (error) {
      return Promise.reject(error);
    }
    return new Promise((resolve, reject) => {
      this.#queue.push({ line: fields.join('\t'), resolve, reject });
      this.#pump();
    });
  }

  close() {
    this.#closed = true;
    for (const item of this.#queue.splice(0)) item.reject(new BackendError('backend_unavailable', 'The bridge is shutting down.'));
    if (this.#child) {
      try {
        this.#child.stdin.write('quit\n');
        this.#child.stdin.end();
      } catch {
        /* the child may already be gone */
      }
      const child = this.#child;
      setTimeout(() => child.kill(), 500).unref();
    }
  }

  async #ensureStarted() {
    if (this.#child) return;
    if (!this.#starting) {
      this.#starting = this.#start().finally(() => {
        this.#starting = null;
      });
    }
    await this.#starting;
  }

  #start() {
    return new Promise((resolve, reject) => {
      let settled = false;
      const finish = (error) => {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        this.#waitingForReady = null;
        if (error) reject(error);
        else resolve();
      };
      let child;
      try {
        child = this.#spawn(this.#command, this.#args, { cwd: this.#cwd, stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true });
      } catch (error) {
        reject(new BackendError('backend_unavailable', `Cannot start ${this.#command}: ${error.message}`));
        return;
      }
      const timer = setTimeout(() => {
        if (this.#child === child) this.#child = null;
        child.kill('SIGKILL');
        finish(new BackendError('timeout', 'The C program did not become ready in time.'));
      }, this.#startupTimeoutMs);
      this.#decoder = new StringDecoder('utf8');
      this.#pending = '';
      this.#child = child;
      this.#waitingForReady = finish;
      child.on('error', (error) => {
        if (this.#child === child) this.#child = null;
        const message =
          error.code === 'ENOENT'
            ? `The C program was not found at ${this.#command}. Build it first (cmake --build build --target football_api).`
            : `The C program could not be started: ${error.message}`;
        finish(new BackendError('backend_unavailable', message));
        this.#failCurrent(new BackendError('backend_unavailable', message));
      });
      child.on('exit', (code, signal) => {
        if (this.#child !== child) return; // a child that was discarded on purpose: nothing waits for it
        this.#child = null;
        const error = new BackendError('backend_exited', `The C program stopped (${signal ?? `exit code ${code}`}).`);
        finish(error);
        this.#failCurrent(error);
        this.#pump();
      });
      child.stdout.on('data', (chunk) => {
        if (this.#child === child) this.#onData(chunk);
      });
      child.stdin.on('error', () => {
        /* an exit event follows */
      });
    });
  }

  /** Stops the current child at once: it is forgotten immediately, so the next request starts a fresh one. */
  #discardChild() {
    const child = this.#child;
    this.#child = null;
    if (child) child.kill('SIGKILL');
  }

  #onData(chunk) {
    this.#pending += this.#decoder.write(chunk);
    if (this.#pending.length > MAX_LINE) {
      this.#failCurrent(new BackendError('bad_response', 'The C program sent an oversized answer.'));
      this.#discardChild();
      return;
    }
    let newline;
    while ((newline = this.#pending.indexOf('\n')) >= 0) {
      const line = this.#pending.slice(0, newline);
      this.#pending = this.#pending.slice(newline + 1);
      this.#onLine(line);
    }
  }

  #onLine(line) {
    let value;
    try {
      value = JSON.parse(line);
    } catch {
      this.#failCurrent(new BackendError('bad_response', 'The C program sent an answer that is not valid JSON.'));
      this.#waitingForReady?.(new BackendError('bad_response', 'The C program sent an invalid ready message.'));
      this.#discardChild();
      return;
    }
    if (this.#waitingForReady) {
      this.ready = value;
      this.#waitingForReady();
      this.#pump();
      return;
    }
    const current = this.#current;
    if (!current) return; // an unexpected extra line is ignored
    this.#current = null;
    clearTimeout(current.timer);
    current.resolve(value);
    this.#pump();
  }

  #failCurrent(error) {
    const current = this.#current;
    if (!current) return;
    this.#current = null;
    clearTimeout(current.timer);
    current.reject(error);
  }

  #pump() {
    if (this.#current || this.#queue.length === 0 || this.#closed) return;
    this.#ensureStarted().then(
      () => {
        if (this.#current || this.#queue.length === 0 || !this.#child) {
          if (!this.#child && this.#queue.length > 0 && !this.#current) this.#pump();
          return;
        }
        const item = this.#queue.shift();
        this.#current = item;
        item.timer = setTimeout(() => {
          this.#failCurrent(new BackendError('timeout', 'The C program did not answer in time.'));
          this.#discardChild();
        }, this.#timeoutMs);
        try {
          this.#child.stdin.write(`${item.line}\n`);
        } catch (error) {
          this.#failCurrent(new BackendError('backend_exited', `Writing to the C program failed: ${error.message}`));
        }
      },
      (error) => {
        // starting failed: every waiting request gets the same error, the next request tries again
        for (const item of this.#queue.splice(0)) item.reject(error);
      },
    );
  }
}
