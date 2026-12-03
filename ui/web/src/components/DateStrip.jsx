import { adjacentDate, nearbyDates, nearestDate } from '../lib/dates.js';
import { dayOfMonth, formatDate, monthShort, plural, weekdayShort } from '../lib/format.js';

/**
 * Date navigation for a season: previous / next match day, a strip of nearby match days,
 * a date picker (it snaps to the closest day that has matches) and a jump to the next fixtures.
 */
export function DateStrip({ dates, selected, nextDate, firstDate, lastDate, onSelect }) {
  const prev = adjacentDate(dates, selected, -1);
  const next = adjacentDate(dates, selected, 1);
  const visible = nearbyDates(dates, selected, 3);

  return (
    <nav className="date-strip" aria-label="Match days">
      <button type="button" className="icon-button" onClick={() => prev && onSelect(prev)} disabled={!prev} aria-label={prev ? `Previous match day, ${formatDate(prev)}` : 'No earlier match day'}>
        ‹
      </button>
      <ul className="date-chips">
        {visible.map((d) => (
          <li key={d.date}>
            <button
              type="button"
              className={`date-chip ${d.date === selected ? 'is-selected' : ''}`}
              aria-current={d.date === selected ? 'date' : undefined}
              onClick={() => onSelect(d.date)}
              title={`${formatDate(d.date)}: ${plural(d.matches, 'match', 'matches')}`}
            >
              <span className="chip-weekday">{weekdayShort(d.date)}</span>
              <span className="chip-day">{dayOfMonth(d.date)}</span>
              <span className="chip-month">{monthShort(d.date)}</span>
              {d.upcoming > 0 ? <span className="chip-dot" aria-label="upcoming matches" /> : null}
            </button>
          </li>
        ))}
      </ul>
      <button type="button" className="icon-button" onClick={() => next && onSelect(next)} disabled={!next} aria-label={next ? `Next match day, ${formatDate(next)}` : 'No later match day'}>
        ›
      </button>
      <span className="date-tools">
        <label className="date-picker">
          <span className="visually-hidden">Jump to a date</span>
          <input
            type="date"
            value={selected ?? ''}
            min={firstDate}
            max={lastDate}
            onChange={(event) => {
              const value = event.target.value;
              const target = value ? nearestDate(dates, value) : null;
              if (target) onSelect(target);
            }}
          />
        </label>
        {nextDate && nextDate !== selected ? (
          <button type="button" className="button button-small" onClick={() => onSelect(nextDate)}>
            Next fixtures
          </button>
        ) : null}
      </span>
    </nav>
  );
}
