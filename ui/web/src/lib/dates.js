import { parseIsoDate } from './format.js';

export function dayNumber(iso) {
  const p = parseIsoDate(iso);
  return p ? Math.round(Date.UTC(p.y, p.m - 1, p.d) / 86400000) : NaN;
}

/** The match date closest to `value` (ties go to the earlier one). `dates` is [{date,...}] sorted ascending. */
export function nearestDate(dates, value) {
  if (!dates.length) return null;
  const target = dayNumber(value);
  if (!Number.isFinite(target)) return null;
  let best = dates[0].date;
  let bestDistance = Math.abs(dayNumber(best) - target);
  for (const { date } of dates) {
    const distance = Math.abs(dayNumber(date) - target);
    if (distance < bestDistance) {
      best = date;
      bestDistance = distance;
    }
  }
  return best;
}

/** The previous (-1) or next (+1) date that has matches, or null at either end. */
export function adjacentDate(dates, selected, direction) {
  const index = dates.findIndex((d) => d.date === selected);
  if (index < 0) return null;
  return dates[index + direction]?.date ?? null;
}

/** Up to 2*radius+1 dates around the selected one (the window slides at either end of the season). */
export function nearbyDates(dates, selected, radius = 3) {
  if (!dates.length) return [];
  let index = dates.findIndex((d) => d.date === selected);
  if (index < 0) {
    const near = nearestDate(dates, selected);
    index = Math.max(0, dates.findIndex((d) => d.date === near));
  }
  const size = Math.min(dates.length, radius * 2 + 1);
  const start = Math.min(Math.max(0, index - radius), dates.length - size);
  return dates.slice(start, start + size);
}

/** The date a fixtures page opens on: the one in the address if it is valid, else the next fixtures, else the last date. */
export function defaultDate(datesInfo, requested) {
  const dates = datesInfo.dates ?? [];
  if (requested && dates.some((d) => d.date === requested)) return requested;
  if (requested) return nearestDate(dates, requested) ?? datesInfo.next_date ?? datesInfo.last_date;
  return datesInfo.next_date ?? datesInfo.last_date ?? null;
}
