// Every address of the app is built here, so links cannot disagree with the routes.
const enc = encodeURIComponent;

export const fixturesPath = (season, date) => (date ? `/fixtures/${season}?date=${enc(date)}` : `/fixtures/${season}`);
export const standingsPath = (season) => `/standings/${season}`;
export const teamPath = (season, name) => `/team/${season}/${enc(name)}`;
export const matchPath = (id) => `/match/${enc(id)}`;

/** Match IDs may begin with a season year (for example, `2025-375` or `epl-20261129-...`). */
export function seasonFromMatchId(id) {
  const match = /^(?:epl-)?(\d{4})/.exec(String(id ?? ''));
  return match ? Number(match[1]) : null;
}

/**
 * Where the season selector goes when the user picks another season while on `pathname`.
 * A team page may not exist in the other season, so it goes to that season's standings.
 */
export function seasonSwitchTarget(pathname, season) {
  if (pathname.startsWith('/standings/') || pathname.startsWith('/team/')) return standingsPath(season);
  return fixturesPath(season);
}

/** Which top-level section a pathname belongs to (for highlighting the navigation). */
export function sectionOf(pathname) {
  if (pathname.startsWith('/standings/') || pathname.startsWith('/team/')) return 'standings';
  if (pathname.startsWith('/fixtures/') || pathname.startsWith('/match/')) return 'fixtures';
  return '';
}
