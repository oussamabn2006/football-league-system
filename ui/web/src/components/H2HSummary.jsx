import { Link } from 'react-router-dom';
import { formatDate, plural } from '../lib/format.js';
import { matchPath } from '../lib/nav.js';

/** Earlier meetings of the two teams (all seasons loaded), computed by the C program. */
export function H2HSummary({ h2h }) {
  if (!h2h || h2h.meetings === 0) return <p className="muted">No earlier meetings in the loaded data.</p>;
  return (
    <div className="h2h">
      <div className="h2h-totals">
        <div><b>{h2h.team_a_wins}</b><span>{h2h.team_a} wins</span></div>
        <div><b>{h2h.draws}</b><span>Draws</span></div>
        <div><b>{h2h.team_b_wins}</b><span>{h2h.team_b} wins</span></div>
      </div>
      <p className="muted small">
        {plural(h2h.meetings, 'meeting')} · goals {h2h.team_a_goals}–{h2h.team_b_goals}
      </p>
      {h2h.recent?.length ? (
        <ul className="h2h-list">
          {h2h.recent.map((m) => (
            <li key={m.game_id}>
              <Link to={matchPath(m.game_id)} className="result-line">
                <span className="muted small">{formatDate(m.date, { weekday: false })}</span>
                <span className="result-venue">{m.home_team} v {m.away_team}</span>
                <b>{m.home_score}–{m.away_score}</b>
              </Link>
            </li>
          ))}
        </ul>
      ) : null}
    </div>
  );
}
