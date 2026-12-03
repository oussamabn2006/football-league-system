// Pure formatting helpers (no DOM, no React): easy to test, deterministic in every time zone.
const WEEKDAYS = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'];
const MONTHS = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];

/** "2026-08-22" -> { y, m, d } or null when the text is not a real calendar date. */
export function parseIsoDate(iso) {
  const match = /^(\d{4})-(\d{2})-(\d{2})$/.exec(iso ?? '');
  if (!match) return null;
  const [y, m, d] = [Number(match[1]), Number(match[2]), Number(match[3])];
  const date = new Date(Date.UTC(y, m - 1, d));
  if (date.getUTCFullYear() !== y || date.getUTCMonth() !== m - 1 || date.getUTCDate() !== d) return null;
  return { y, m, d, weekday: date.getUTCDay() };
}

export function formatDate(iso, { weekday = true, year = true } = {}) {
  const p = parseIsoDate(iso);
  if (!p) return iso ? String(iso) : '';
  const parts = [];
  if (weekday) parts.push(WEEKDAYS[p.weekday]);
  parts.push(String(p.d), MONTHS[p.m - 1]);
  if (year) parts.push(String(p.y));
  return parts.join(' ');
}

export function weekdayShort(iso) {
  const p = parseIsoDate(iso);
  return p ? WEEKDAYS[p.weekday] : '';
}
export function dayOfMonth(iso) {
  const p = parseIsoDate(iso);
  return p ? String(p.d) : '';
}
export function monthShort(iso) {
  const p = parseIsoDate(iso);
  return p ? MONTHS[p.m - 1] : '';
}

/** "2026-08-21 start time" as the data holds it: an ISO timestamp (shown in UTC) or a plain HH:MM. */
export function formatKickoff(startTime) {
  const iso = /T(\d{2}:\d{2})/.exec(startTime ?? '');
  if (iso) return `${iso[1]} UTC`;
  const plain = /^(\d{2}:\d{2})/.exec(startTime ?? '');
  return plain ? plain[1] : '';
}

/** 2025 -> "2025/26", 1999 -> "1999/00" */
export function seasonLabel(season) {
  const year = Number(season); // route parameters arrive as text
  if (!Number.isInteger(year)) return String(season);
  return `${year}/${String((year + 1) % 100).padStart(2, '0')}`;
}

/**
 * Three probabilities -> three whole percentages that add up to exactly 100 (largest remainder method),
 * or null if any value is not a finite number in [0,1].
 */
export function wholePercents(values) {
  if (!Array.isArray(values) || values.length !== 3) return null;
  if (!values.every((v) => typeof v === 'number' && Number.isFinite(v) && v >= 0 && v <= 1)) return null;
  const total = values.reduce((a, b) => a + b, 0);
  if (total <= 0) return null;
  const exact = values.map((v) => (v / total) * 100);
  const floors = exact.map(Math.floor);
  let missing = 100 - floors.reduce((a, b) => a + b, 0);
  const order = exact.map((value, i) => ({ i, rest: value - floors[i] })).sort((a, b) => b.rest - a.rest || a.i - b.i);
  for (let k = 0; missing > 0; k = (k + 1) % 3, missing--) floors[order[k].i] += 1;
  return floors;
}

const SKIP_WORDS = new Set(['fc', 'afc', 'cf', 'and', '&', 'the']);

/** Two-letter badge text for a club name ("Brighton & Hove Albion" -> "BH"). */
export function initials(name) {
  const words = String(name ?? '')
    .split(/\s+/)
    .filter((w) => w && !SKIP_WORDS.has(w.toLowerCase()));
  if (words.length === 0) return '?';
  if (words.length === 1) return words[0].slice(0, 2).toUpperCase();
  return (words[0][0] + words[1][0]).toUpperCase();
}

/** A stable colour for a club badge, derived from its name. */
export function hueFor(name) {
  let hash = 0;
  for (const ch of String(name ?? '')) hash = (hash * 31 + ch.codePointAt(0)) % 360;
  return hash;
}

export function plural(n, singular, pluralForm = `${singular}s`) {
  return `${n} ${n === 1 ? singular : pluralForm}`;
}

const RESULT_WORDS = { W: 'Win', D: 'Draw', L: 'Loss' };
export function resultWord(letter) {
  return RESULT_WORDS[letter] ?? '';
}

export function signed(n) {
  return n > 0 ? `+${n}` : String(n);
}

/** Status text and tone for a match status coming from the data. */
export function statusInfo(match) {
  if (match.finished) return { label: 'Full time', tone: 'done' };
  switch (match.status) {
    case 'scheduled':
      return { label: 'Scheduled', tone: 'scheduled' };
    case 'in_progress':
      return { label: 'In progress', tone: 'live' };
    case 'postponed':
      return { label: 'Postponed', tone: 'warn' };
    case 'delayed':
      return { label: 'Delayed', tone: 'warn' };
    case 'suspended':
      return { label: 'Suspended', tone: 'warn' };
    case 'canceled':
      return { label: 'Canceled', tone: 'warn' };
    default:
      return { label: match.status ? String(match.status) : 'Unknown', tone: 'scheduled' };
  }
}
