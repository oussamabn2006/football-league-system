/*
 * Keeps the match files fresh: runs the project's own fetch command (football_system --fetch), then tells the
 * C interface to reload. It never edits data itself; the fetch program validates what it downloads and leaves the
 * existing file untouched when the download fails.
 *
 * Runs once at start, then every `intervalMs` (0 = only when asked), and on demand (POST /api/update).
 * One update at a time. No shell is used.
 */
import { execFile } from 'node:child_process';

function lastLine(text) {
  const lines = String(text ?? '').split(/\r?\n/).map((l) => l.trim()).filter(Boolean);
  return lines.length ? lines[lines.length - 1].slice(0, 300) : '';
}

export class Updater {
  #state;
  #inflight = null;
  #timer = null;

  constructor({ command, args = [], cwd, intervalMs = 0, timeoutMs = 120000, onUpdated = async () => {}, execImpl = execFile, now = () => Date.now(), disabledReason = null }) {
    Object.assign(this, { command, args, cwd, intervalMs, timeoutMs, onUpdated, execImpl, now });
    this.#state = { enabled: !disabledReason, disabled_reason: disabledReason, running: false, last_attempt: null, last_success: null, last_error: null, interval_minutes: Math.round(intervalMs / 60000) };
  }

  status() {
    return { ...this.#state };
  }

  start() {
    if (!this.#state.enabled) return;
    this.run().catch(() => {});
    if (this.intervalMs > 0) {
      this.#timer = setInterval(() => this.run().catch(() => {}), this.intervalMs);
      this.#timer.unref?.();
    }
  }

  stop() {
    if (this.#timer) clearInterval(this.#timer);
    this.#timer = null;
  }

  /** Runs one update (or joins the one already running) and returns the new status. */
  run() {
    if (!this.#state.enabled) return Promise.resolve(this.status());
    if (this.#inflight) return this.#inflight;
    this.#state.running = true;
    this.#state.last_attempt = new Date(this.now()).toISOString();
    this.#inflight = this.#execute().then(() => {
      this.#state.running = false;
      this.#inflight = null;
      return this.status();
    });
    return this.#inflight;
  }

  #execute() {
    return new Promise((resolve) => {
      this.execImpl(this.command, this.args, { cwd: this.cwd, timeout: this.timeoutMs, windowsHide: true, maxBuffer: 4 * 1024 * 1024 }, async (error, stdout, stderr) => {
        if (error) {
          const why = error.killed ? 'The download took too long.' : error.code === 'ENOENT' ? `Cannot start ${this.command}.` : lastLine(stderr) || lastLine(stdout) || error.message;
          this.#state.last_error = why;
          return resolve(this.status());
        }
        try {
          await this.onUpdated();
          this.#state.last_success = new Date(this.now()).toISOString();
          this.#state.last_error = null;
        } catch (reloadError) {
          this.#state.last_error = `Data downloaded, but reloading failed: ${reloadError.message}`;
        }
        resolve(this.status());
      });
    });
  }
}
