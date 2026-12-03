// The browser's only data source: the local bridge (/api/...). It returns what the C program computed.
export class ApiError extends Error {
  constructor(code, message, status) {
    super(message);
    this.name = 'ApiError';
    this.code = code;
    this.status = status;
  }
}

export function createApi(fetchImpl = (...args) => fetch(...args), base = '') {
  async function getJson(path, { signal, method = 'GET' } = {}) {
    let response;
    try {
      response = await fetchImpl(`${base}${path}`, { signal, method, headers: { Accept: 'application/json' } });
    } catch (error) {
      if (error?.name === 'AbortError') throw error;
      throw new ApiError('network', 'Cannot reach the local bridge. Start it with "npm run server" in the ui folder.', 0);
    }
    let body = null;
    try {
      body = await response.json();
    } catch {
      body = null;
    }
    if (!response.ok) {
      throw new ApiError(body?.error?.code ?? `http_${response.status}`, body?.error?.message ?? `The bridge answered HTTP ${response.status}.`, response.status);
    }
    if (body === null || typeof body !== 'object') throw new ApiError('bad_response', 'The bridge sent an unreadable answer.', response.status);
    return body;
  }

  const enc = encodeURIComponent;
  return {
    meta: (options) => getJson('/api/meta', options),
    dates: (season, options) => getJson(`/api/seasons/${enc(season)}/dates`, options),
    fixtures: (season, date, options) => getJson(`/api/seasons/${enc(season)}/fixtures?date=${enc(date)}`, options),
    standings: (season, options) => getJson(`/api/seasons/${enc(season)}/standings`, options),
    team: (season, name, options) => getJson(`/api/seasons/${enc(season)}/teams/${enc(name)}`, options),
    match: (id, options) => getJson(`/api/matches/${enc(id)}`, options),
    updateStatus: (options) => getJson('/api/update', options),
    update: (options) => getJson('/api/update', { ...options, method: 'POST' }),
    reload: (options) => getJson('/api/reload', { ...options, method: 'POST' }),
  };
}

export const api = createApi();
