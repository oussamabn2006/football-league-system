/*
 * The local bridge between the browser and the C program.
 *
 *  - listens on 127.0.0.1 only and refuses requests whose Host header is not local (DNS-rebinding guard);
 *  - GET only for data (plus POST /api/reload); no CORS headers: the page and the API share one origin;
 *  - every parameter is validated against a strict pattern before it reaches the C program, which is
 *    started with an argument array (never a shell);
 *  - performs NO football calculation: it forwards what the C program computed;
 *  - serves the built web page (ui/web/dist) with a restrictive content-security policy.
 */
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { BackendError } from './backend.js';

const SEASON = /^\d{4}$/;
const DATE = /^\d{4}-\d{2}-\d{2}$/;
// eslint-disable-next-line no-control-regex
const SAFE_TEXT = /^[^\u0000-\u001f\u007f]+$/;

const STATUS_BY_CODE = {
  bad_request: 400,
  unknown_season: 404,
  unknown_team: 404,
  unknown_match: 404,
  no_data: 503,
  backend_unavailable: 503,
  timeout: 504,
  backend_exited: 502,
  bad_response: 502,
  internal: 500,
};

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.jpg': 'image/jpeg',
  '.jpeg': 'image/jpeg',
  '.ico': 'image/x-icon',
  '.woff2': 'font/woff2',
  '.txt': 'text/plain; charset=utf-8',
  '.map': 'application/json; charset=utf-8',
};

const SECURITY_HEADERS = {
  'X-Content-Type-Options': 'nosniff',
  'Referrer-Policy': 'no-referrer',
  'X-Frame-Options': 'DENY',
  'Content-Security-Policy': "default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'",
};

function sendJson(res, status, body) {
  const text = JSON.stringify(body);
  res.writeHead(status, {
    ...SECURITY_HEADERS,
    'Content-Type': 'application/json; charset=utf-8',
    'Cache-Control': 'no-store',
    'Content-Length': Buffer.byteLength(text),
  });
  res.end(text);
}

function sendError(res, status, code, message) {
  sendJson(res, status, { error: { code, message } });
}

/** Maps a request path to the fields that are sent to the C program, or throws a BackendError. */
export function routeToFields(pathname, searchParams) {
  const parts = pathname.split('/').filter((p) => p !== '');
  let decoded;
  try {
    decoded = parts.map(decodeURIComponent);
  } catch {
    throw new BackendError('bad_request', 'The address contains an invalid escape sequence.');
  }
  const [api, a, b, c, d] = decoded;
  if (api !== 'api') return null;
  const bad = (message) => new BackendError('bad_request', message);

  if (a === 'meta' && decoded.length === 2) return ['meta'];
  if (a === 'seasons' && b !== undefined) {
    if (!SEASON.test(b)) throw bad('The season must be a four-digit year.');
    if (c === 'dates' && decoded.length === 4) return ['dates', b];
    if (c === 'standings' && decoded.length === 4) return ['standings', b];
    if (c === 'fixtures' && decoded.length === 4) {
      const date = searchParams.get('date');
      if (!date || !DATE.test(date)) throw bad('The date must be YYYY-MM-DD.');
      return ['fixtures', b, date];
    }
    if (c === 'teams' && d !== undefined && decoded.length === 5) {
      if (d.length > 99 || !SAFE_TEXT.test(d)) throw bad('The team name is not valid.');
      return ['team', b, d];
    }
  }
  if (a === 'matches' && b !== undefined && decoded.length === 3) {
    if (b.length > 63 || !SAFE_TEXT.test(b)) throw bad('The match id is not valid.');
    return ['match', b];
  }
  return undefined; // an unknown API route
}

function isLocalHost(hostHeader) {
  if (!hostHeader) return false;
  const host = hostHeader.startsWith('[') ? hostHeader.slice(0, hostHeader.indexOf(']') + 1) : hostHeader.split(':')[0];
  return host === 'localhost' || host === '127.0.0.1' || host === '[::1]';
}

export function createServer({ backend, staticDir, updater = null, cacheTtlMs = 60000, cacheLimit = 500, now = () => Date.now() }) {
  const cache = new Map();

  function cacheGet(key) {
    const hit = cache.get(key);
    if (!hit) return undefined;
    if (now() - hit.time > cacheTtlMs) {
      cache.delete(key);
      return undefined;
    }
    return hit.value;
  }

  function cacheSet(key, value) {
    if (cache.size >= cacheLimit) cache.delete(cache.keys().next().value);
    cache.set(key, { time: now(), value });
  }

  async function forward(res, fields, { cacheable }) {
    const key = fields.join('\t');
    if (cacheable) {
      const hit = cacheGet(key);
      if (hit !== undefined) return sendJson(res, 200, hit);
    }
    let answer;
    try {
      answer = await backend.request(fields);
    } catch (error) {
      if (error instanceof BackendError) return sendError(res, STATUS_BY_CODE[error.code] ?? 500, error.code, error.message);
      return sendError(res, 500, 'internal', 'The bridge failed.');
    }
    if (answer && answer.ok === true && 'result' in answer) {
      if (cacheable) cacheSet(key, answer.result);
      return sendJson(res, 200, answer.result);
    }
    if (answer && answer.ok === false && answer.error) {
      const { code = 'internal', message = 'The C program reported an error.' } = answer.error;
      return sendError(res, STATUS_BY_CODE[code] ?? 500, String(code), String(message));
    }
    return sendError(res, 502, 'bad_response', 'The C program sent an unexpected answer.');
  }

  function serveStatic(req, res, pathname) {
    if (!staticDir) return sendError(res, 404, 'not_found', 'The web page is not built. Run: npm run build (in ui/).');
    let relative;
    try {
      relative = decodeURIComponent(pathname);
    } catch {
      return sendError(res, 400, 'bad_request', 'Invalid address.');
    }
    if (relative.includes('\0')) return sendError(res, 400, 'bad_request', 'Invalid address.');
    const root = path.resolve(staticDir);
    let file = path.resolve(root, `.${path.posix.normalize(`/${relative}`)}`);
    if (file !== root && !file.startsWith(root + path.sep)) return sendError(res, 403, 'forbidden', 'Forbidden.');
    let stat = null;
    try {
      stat = fs.statSync(file);
      if (stat.isDirectory()) {
        file = path.join(file, 'index.html');
        stat = fs.statSync(file);
      }
    } catch {
      stat = null;
    }
    if (!stat) {
      // a page address of the single-page app (no extension): serve the app and let it route
      if (path.extname(relative) === '') {
        file = path.join(root, 'index.html');
        try {
          stat = fs.statSync(file);
        } catch {
          return sendError(res, 404, 'not_found', 'The web page is not built. Run: npm run build (in ui/).');
        }
      } else {
        return sendError(res, 404, 'not_found', 'Not found.');
      }
    }
    const ext = path.extname(file).toLowerCase();
    const headers = {
      ...SECURITY_HEADERS,
      'Content-Type': MIME[ext] ?? 'application/octet-stream',
      'Content-Length': stat.size,
      'Cache-Control': file.includes(`${path.sep}assets${path.sep}`) ? 'public, max-age=31536000, immutable' : 'no-cache',
    };
    res.writeHead(200, headers);
    if (req.method === 'HEAD') return res.end();
    fs.createReadStream(file).pipe(res);
  }

  const server = http.createServer(async (req, res) => {
    try {
      if (!isLocalHost(req.headers.host)) return sendError(res, 403, 'forbidden', 'Only local requests are served.');
      const url = new URL(req.url ?? '/', 'http://localhost');
      const { pathname } = url;

      if (pathname === '/api/health') {
        if (req.method !== 'GET') return sendError(res, 405, 'method_not_allowed', 'Use GET.');
        return sendJson(res, 200, { ok: true, backend_running: backend.running, ready: backend.ready });
      }

      if (pathname === '/api/update') {
        if (!updater) return sendError(res, 404, 'not_found', 'Automatic updates are not configured.');
        if (req.method === 'GET') return sendJson(res, 200, updater.status());
        if (req.method !== 'POST') return sendError(res, 405, 'method_not_allowed', 'Use GET or POST.');
        return sendJson(res, 200, await updater.run());
      }

      if (pathname === '/api/reload') {
        if (req.method !== 'POST') return sendError(res, 405, 'method_not_allowed', 'Use POST.');
        cache.clear();
        return forward(res, ['reload'], { cacheable: false });
      }

      if (pathname.startsWith('/api/')) {
        if (req.method !== 'GET') return sendError(res, 405, 'method_not_allowed', 'Use GET.');
        let fields;
        try {
          fields = routeToFields(pathname, url.searchParams);
        } catch (error) {
          return sendError(res, 400, error.code ?? 'bad_request', error.message);
        }
        if (!fields) return sendError(res, 404, 'not_found', 'Unknown API route.');
        return forward(res, fields, { cacheable: true });
      }

      if (req.method !== 'GET' && req.method !== 'HEAD') return sendError(res, 405, 'method_not_allowed', 'Use GET.');
      return serveStatic(req, res, pathname);
    } catch {
      if (!res.headersSent) sendError(res, 500, 'internal', 'The bridge failed.');
      else res.end();
    }
  });

  server.clearCache = () => cache.clear();
  return server;
}
