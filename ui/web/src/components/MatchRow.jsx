import { Link } from 'react-router-dom';
import { Crest, StatusBadge } from './Badge.jsx';
import { ProbBar } from './ProbBar.jsx';
import { formatKickoff, statusInfo } from '../lib/format.js';
import { matchPath } from '../lib/nav.js';

/** One fixture or result in a list. The whole row opens the match page. */
export function MatchRow({ match }) {
  const info = statusInfo(match);
  const kickoff = formatKickoff(match.start_time);
  const winner = match.outcome;
  const label = match.finished
    ? `${match.home_team} ${match.home_score}, ${match.away_team} ${match.away_score}, full time`
    : `${match.home_team} against ${match.away_team}, ${info.label}`;

  return (
    <Link to={matchPath(match.game_id)} className="match-row" aria-label={label}>
      <span className="match-time">
        {match.finished ? <span className="ft">FT</span> : kickoff ? <span>{kickoff.replace(' UTC', '')}</span> : null}
        {!match.finished && match.status !== 'scheduled' ? <StatusBadge {...info} /> : null}
      </span>
      <span className="match-teams">
        <span className={`team-line ${winner === 'home' ? 'is-winner' : ''}`}>
          <Crest name={match.home_team} size="sm" />
          <span className="team-name">{match.home_team}</span>
          {match.finished ? <b className="score">{match.home_score}</b> : null}
        </span>
        <span className={`team-line ${winner === 'away' ? 'is-winner' : ''}`}>
          <Crest name={match.away_team} size="sm" />
          <span className="team-name">{match.away_team}</span>
          {match.finished ? <b className="score">{match.away_score}</b> : null}
        </span>
      </span>
      <span className="match-side">
        {match.prediction ? <ProbBar prediction={match.prediction} size="sm" /> : null}
        {!match.finished && !match.prediction ? <span className="muted small">{info.label}</span> : null}
      </span>
    </Link>
  );
}
