import { Link } from 'react-router-dom';
import { formatDate, resultWord } from '../lib/format.js';
import { matchPath } from '../lib/nav.js';

/** Result letters of a team's last matches, oldest first; each pill opens that match. */
export function FormPills({ matches, empty = 'No earlier matches' }) {
  if (!matches || matches.length === 0) return <span className="muted">{empty}</span>;
  return (
    <span className="pills" role="list">
      {matches.map((m) => (
        <Link
          key={m.game_id}
          role="listitem"
          to={matchPath(m.game_id)}
          className={`pill pill-${m.result}`}
          title={`${resultWord(m.result)} ${m.goals_for}-${m.goals_against} vs ${m.opponent} (${m.venue === 'H' ? 'home' : 'away'}), ${formatDate(m.date)}`}
          aria-label={`${resultWord(m.result)} ${m.goals_for} to ${m.goals_against} against ${m.opponent}, ${formatDate(m.date)}`}
        >
          {m.result}
        </Link>
      ))}
    </span>
  );
}

/** Plain letters (the standings table only has the letters, e.g. "WDLWW"). */
export function FormLetters({ letters }) {
  if (!letters) return <span className="muted">–</span>;
  return (
    <span className="pills" aria-label={`Last results: ${letters.split('').map(resultWord).join(', ')}`}>
      {letters.split('').map((l, i) => (
        <span key={i} className={`pill pill-${l} pill-static`} aria-hidden="true">
          {l}
        </span>
      ))}
    </span>
  );
}
