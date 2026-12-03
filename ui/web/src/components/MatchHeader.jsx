import { Link } from 'react-router-dom';
import { Crest, StatusBadge } from './Badge.jsx';
import { formatDate, formatKickoff, seasonLabel, statusInfo } from '../lib/format.js';
import { teamPath } from '../lib/nav.js';

/** Teams, score or kick-off time, and status of one match. */
export function MatchHeader({ match, details }) {
  const info = statusInfo(match);
  const kickoff = formatKickoff(match.start_time);
  const goalTypes = new Set(['goal', 'penalty_goal', 'own_goal']);
  const goals = details?.events_available && Array.isArray(details.events)
    ? details.events.filter((event) => goalTypes.has(event.type))
    : [];

  return (
    <header className="match-header">
      <p className="match-competition">Premier League · {seasonLabel(match.season)}</p>
      <p className="match-header-date muted small">{formatDate(match.date)}{kickoff ? ` · ${kickoff}` : ''}</p>
      <div className="match-header-grid">
        <Link to={teamPath(match.season, match.home_team)} className="match-team">
          <Crest name={match.home_team} size="lg" />
          <span>{match.home_team}</span>
        </Link>
        <div className="match-centre">
          {match.finished ? (
            <div className="big-score" aria-label={`Final score ${match.home_score} to ${match.away_score}`}>
              {match.home_score} – {match.away_score}
            </div>
          ) : (
            <div className="big-score big-score-pending" aria-label="Not played yet">v</div>
          )}
          <StatusBadge {...info} />
        </div>
        <Link to={teamPath(match.season, match.away_team)} className="match-team">
          <Crest name={match.away_team} size="lg" />
          <span>{match.away_team}</span>
        </Link>
      </div>
      {goals.length ? (
        <div className="match-goal-summary" aria-label="Goal scorers">
          {['home', 'away'].map((side) => (
            <ul key={side} className={`match-goal-list match-goal-list-${side}`}>
              {goals.filter((event) => event.side === side).map((event, index) => (
                <li key={`${event.minute}-${event.player}-${index}`}>
                  <img src="/logos/soccer-ball-seeklogo.png" alt="" />
                  <span>{event.player}{event.type === 'own_goal' ? ' (own goal)' : event.type === 'penalty_goal' ? ' (penalty)' : ''}</span>
                  <span className="muted">{event.minute}′</span>
                </li>
              ))}
            </ul>
          ))}
        </div>
      ) : null}
    </header>
  );
}
