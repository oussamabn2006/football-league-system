import { Link } from 'react-router-dom';
import { teamPath } from '../lib/nav.js';
import { playerPortraitUrl } from '../lib/playerPortrait.js';
import { Crest } from './Badge.jsx';

const EVENT = {
  goal: { icons: ['soccer-ball-seeklogo.png'], label: 'Goal' },
  penalty_goal: { icons: ['soccer-ball-seeklogo.png'], label: 'Penalty goal' },
  own_goal: { icons: ['soccer-ball-seeklogo.png'], label: 'Own goal' },
  yellow_card: { icons: ['icons8-soccer-yellow-card-50.png'], label: 'Yellow card' },
  second_yellow: { icons: ['icons8-soccer-yellow-card-50.png', 'icons8-foul-48.png'], label: 'Second yellow card' },
  red_card: { icons: ['icons8-foul-48.png'], label: 'Red card' },
};

function EventIcon({ type }) {
  const event = EVENT[type];
  if (!event) return <span aria-hidden="true">•</span>;
  return event.icons.map((filename) => (
    <img key={filename} src={`/logos/${filename}`} alt="" />
  ));
}

function CardIcons({ yellow, red }) {
  if (!yellow && !red) return '–';
  return (
    <span className="card-icons">
      {Array.from({ length: yellow }, (_, i) => <img key={`yellow-${i}`} src="/logos/icons8-soccer-yellow-card-50.png" alt="Yellow card" />)}
      {red ? <img src="/logos/icons8-foul-48.png" alt="Red card" /> : null}
    </span>
  );
}

function positionRole(position) {
  const code = String(position ?? '').trim().toUpperCase();
  if (code.startsWith('G') || code.startsWith('K')) return 'keeper';
  if (code.startsWith('D')) return 'defender';
  if (code.startsWith('M')) return 'midfielder';
  if (code.startsWith('F')) return 'forward';
  return 'other';
}

function playerInitials(name) {
  return String(name ?? '').trim().split(/\s+/).filter(Boolean).slice(-2).map((part) => part[0]).join('').toUpperCase();
}

function compactPlayerName(name) {
  const parts = String(name ?? '').trim().split(/\s+/).filter(Boolean);
  if (parts.length < 2) return parts[0] ?? '';
  const first = /^[a-z]\.$/i.test(parts[0]) ? parts[0] : `${parts[0][0]}.`;
  return `${first} ${parts.slice(1).join(' ')}`;
}

function PlayerAvatar({ player, side, season, compact = false }) {
  const portrait = playerPortraitUrl(player.player, season);
  return (
    <span className={`player-avatar player-avatar-${side}${compact ? ' player-avatar-compact' : ''}`}>
      {portrait ? <img src={portrait} alt="" loading="lazy" decoding="async" /> : playerInitials(player.player)}
    </span>
  );
}

function PitchPlayers({ players, side, season }) {
  const starters = players.filter((player) => player.started);
  const counts = starters.reduce((result, player) => {
    const role = positionRole(player.position);
    result[role] = (result[role] ?? 0) + 1;
    return result;
  }, {});
  const indexes = {};
  const lanes = { keeper: 7, defender: 20, midfielder: 32, forward: 44, other: 44 };

  return (
    <ol className={`pitch-players pitch-players-${side}`} aria-label={`${side} starting players`}>
      {starters.map((player, index) => {
        const role = positionRole(player.position);
        const row = indexes[role] ?? 0;
        indexes[role] = row + 1;
        const y = role === 'keeper' ? 50 : 10 + ((row + 1) * 80) / (counts[role] + 1);
        const lane = lanes[role];
        const x = side === 'home' ? lane : 100 - lane;
        const goals = (player.goals ?? 0) + (player.own_goals ?? 0);
        return (
          <li key={`${player.player}-${index}`} className={`pitch-player pitch-player-${side}`} style={{ left: `${x}%`, top: `${y}%` }}>
            <PlayerAvatar player={player} side={side} season={season} />
            <span className="pitch-player-name" title={player.player}>
              {compactPlayerName(player.player)}
            </span>
            <span className="pitch-player-stats">
              {player.minutes != null ? <span>{player.minutes}′</span> : null}
              {goals > 0 ? <span>G {goals}{player.own_goals ? ' OG' : ''}</span> : null}
              {player.assists > 0 ? <span>A {player.assists}</span> : null}
              {player.yellow_cards || player.red_cards ? <CardIcons yellow={player.yellow_cards ?? 0} red={player.red_cards ?? 0} /> : null}
            </span>
          </li>
        );
      })}
    </ol>
  );
}

function BenchTeam({ team, season, players, side }) {
  const substitutes = players.filter((player) => !player.started);
  return (
    <section className="bench-team">
      <h4 className="bench-team-title"><Crest name={team} size="sm" /><Link to={teamPath(season, team)}>{team}</Link></h4>
      {substitutes.length ? (
        <ul className="bench-list">
          {substitutes.map((player, index) => {
            const goals = (player.goals ?? 0) + (player.own_goals ?? 0);
            return (
              <li key={`${player.player}-${index}`} className="bench-player">
                <PlayerAvatar player={player} side={side} season={season} compact />
                <span className="pos-tag">{player.position ?? '–'}</span>
                <span className="bench-player-main">
                  <span className="bench-player-name">{player.player}</span>
                  <span className="bench-player-stats">
                    {player.minutes > 0 ? `${player.minutes}′` : 'Unused'}
                    {goals ? ` · G ${player.goals ?? 0}${player.own_goals ? ` +${player.own_goals} OG` : ''}` : ''}
                    {player.assists ? ` · A ${player.assists}` : ''}
                    {player.yellow_cards || player.red_cards ? <span className="bench-player-cards"><CardIcons yellow={player.yellow_cards ?? 0} red={player.red_cards ?? 0} /></span> : null}
                  </span>
                </span>
              </li>
            );
          })}
        </ul>
      ) : <p className="muted small">No substitutes listed.</p>}
    </section>
  );
}

const STATS = [
  ['shots', 'Shots'],
  ['shots_on_target', 'Shots on target'],
  ['corners', 'Corners'],
  ['fouls', 'Fouls'],
  ['yellow_cards', 'Yellow cards'],
  ['red_cards', 'Red cards'],
];

/** Match facts supplied by the historical dataset. */
export function MatchFacts({ details }) {
  if (!details?.available) return null;
  const { info } = details;
  const facts = [
    info?.ground && ['Stadium', info.ground],
    info?.attendance != null && ['Attendance', info.attendance.toLocaleString('en-GB')],
    info?.referee && ['Referee', info.referee],
    info?.half_time && ['Half time', `${info.half_time.home}–${info.half_time.away}`],
  ].filter(Boolean);

  return (
    <section className="card pad" id="match-facts" aria-labelledby="match-facts-heading">
      <h2 id="match-facts-heading">Match facts</h2>
      {facts.length ? (
        <dl className="facts">
          {facts.map(([k, v]) => (
            <div key={k}><dt>{k}</dt><dd>{v}</dd></div>
          ))}
        </dl>
      ) : (
        <p className="muted">No match facts in the dataset.</p>
      )}
    </section>
  );
}

/** Goals, cards, statistics and line-ups of a played match, exactly as the C program read them from the dataset. */
export function MatchDetails({ details, match }) {
  if (!details || details.code === 'not_played') return null;
  if (!details.available) {
    return (
      <section className="card pad" id="match-details" aria-labelledby="match-details-heading">
        <h2 id="match-details-heading">Match details</h2>
        <p className="muted">Not available for this match. {details.message}</p>
      </section>
    );
  }
  const { info, stats, events } = details;
  const statRows = STATS.map(([key, label]) => [label, stats?.[key]]).filter(([, v]) => v);

  return (
    <div className="match-detail-sections">
      <section className="card pad" id="match-lineups" aria-labelledby="match-lineups-heading">
        <h2 id="match-lineups-heading">Line-ups</h2>
        {details.lineups_available ? (
          <>
            <div className="lineup-team-headings">
              {[['home', match.home_team], ['away', match.away_team]].map(([side, team]) => (
                <div key={side} className={`lineup-team-heading lineup-team-heading-${side}`}>
                  <Crest name={team} size="md" />
                  <Link to={teamPath(match.season, team)}>{team}</Link>
                </div>
              ))}
            </div>
            <p className="lineup-schematic-note muted small">Starting positions are schematic, based on the player role data.</p>
            <div className="pitch-scroll" role="region" aria-label="Starting lineup pitch" tabIndex={0}>
              <div className="lineup-pitch">
                <PitchPlayers players={details.lineups.home} side="home" season={match.season} />
                <PitchPlayers players={details.lineups.away} side="away" season={match.season} />
              </div>
            </div>
            {info?.referee ? (
              <div className="lineup-referee"><span className="muted small">Referee</span><strong>{info.referee}</strong></div>
            ) : null}
            <h3 className="lineup-bench-heading">Substitutes</h3>
            <div className="lineup-bench-grid">
              <BenchTeam team={match.home_team} season={match.season} players={details.lineups.home} side="home" />
              <BenchTeam team={match.away_team} season={match.season} players={details.lineups.away} side="away" />
            </div>
          </>
        ) : (
          <p className="muted">The dataset has no line-ups for this match.</p>
        )}
      </section>

      {statRows.length ? (
        <section className="card pad" id="match-statistics" aria-labelledby="match-statistics-heading">
          <h2 id="match-statistics-heading">Statistics</h2>
          <ul className="stats">
            {statRows.map(([label, v]) => {
              const total = v.home + v.away;
              const hp = total > 0 ? (v.home / total) * 100 : 50;
              return (
                <li key={label} className="stat">
                  <span className="stat-home">{v.home}</span>
                  <span className="stat-label">
                    {label}
                    <span className="stat-bar" aria-hidden="true">
                      <span className="stat-fill stat-fill-home" style={{ width: `${total > 0 ? hp : 0}%` }} />
                      <span className="stat-fill stat-fill-away" style={{ width: `${total > 0 ? 100 - hp : 0}%` }} />
                    </span>
                  </span>
                  <span className="stat-away">{v.away}</span>
                </li>
              );
            })}
          </ul>
        </section>
      ) : null}

      <section className="card pad" id="match-events" aria-labelledby="match-events-heading">
        <h2 id="match-events-heading">Match events</h2>
        {details.events_available ? (
          <>
            <ol className="events">
              {events.map((e, i) => (
                <li key={i} className={`event event-${e.side}`}>
                  <span className="event-minute">{e.minute}'</span>
                  <span className="event-icon" role="img" aria-label={EVENT[e.type]?.label ?? e.type}><EventIcon type={e.type} /></span>
                  <span className="event-text">
                    <b>{e.player}</b>
                    {e.type === 'own_goal' ? ' (own goal)' : e.type === 'penalty_goal' ? ' (penalty)' : ''}
                    {e.assist ? <span className="muted"> · assist {e.assist}</span> : null}
                    <span className="muted small"> {e.team}</span>
                  </span>
                </li>
              ))}
            </ol>
            {!details.events_complete ? <p className="notice">The goals listed do not add up to the final score, so this list may be incomplete.</p> : null}
          </>
        ) : (
          <p className="muted">The dataset has no goal or card events for this match.</p>
        )}
      </section>
    </div>
  );
}
