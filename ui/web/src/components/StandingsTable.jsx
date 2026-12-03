import { Fragment } from 'react';
import { Link } from 'react-router-dom';
import { Crest } from './Badge.jsx';
import { FormLetters } from './FormPills.jsx';
import { signed } from '../lib/format.js';
import { teamPath } from '../lib/nav.js';

function qualificationZone(position, teamCount) {
  if (position <= 4) return 'champions';
  if (position === 5) return 'europa';
  if (teamCount >= 10 && position > teamCount - 3) return 'relegation';
  return null;
}

const ZONE_LABELS = {
  champions: 'Champions League',
  europa: 'Europa League',
  relegation: 'Relegation',
};

export function StandingsTable({ season, rows }) {
  return (
    <div className="table-wrap">
      <table className="table standings">
        <caption className="visually-hidden">League table</caption>
        <thead>
          <tr>
            <th scope="col" className="num">#</th>
            <th scope="col" className="left">Team</th>
            <th scope="col" className="num" title="Played">P</th>
            <th scope="col" className="num" title="Won">W</th>
            <th scope="col" className="num" title="Drawn">D</th>
            <th scope="col" className="num" title="Lost">L</th>
            <th scope="col" className="num hide-small" title="Goals for">GF</th>
            <th scope="col" className="num hide-small" title="Goals against">GA</th>
            <th scope="col" className="num" title="Goal difference">GD</th>
            <th scope="col" className="num strong" title="Points">Pts</th>
            <th scope="col" className="left hide-small">Form</th>
          </tr>
        </thead>
        <tbody>
          {rows.map((r, index) => {
            const zone = qualificationZone(r.position, rows.length);
            const previousZone = index > 0 ? qualificationZone(rows[index - 1].position, rows.length) : null;
            return (
              <Fragment key={r.team}>
                {zone && zone !== previousZone ? (
                  <tr className={`zone-break zone-break-${zone}`}>
                    <td colSpan="11">
                      <span className={`zone-swatch zone-swatch-${zone}`} />
                      {ZONE_LABELS[zone]}
                    </td>
                  </tr>
                ) : null}
                <tr className={zone ? `standing-row-${zone}` : undefined}>
                  <td className="num pos">{r.position}</td>
                  <th scope="row" className="left team-cell">
                    <Link to={teamPath(season, r.team)} className="team-link">
                      <Crest name={r.team} size="sm" />
                      <span>{r.team}</span>
                    </Link>
                  </th>
                  <td className="num">{r.played}</td>
                  <td className="num">{r.won}</td>
                  <td className="num">{r.drawn}</td>
                  <td className="num">{r.lost}</td>
                  <td className="num hide-small">{r.goals_for}</td>
                  <td className="num hide-small">{r.goals_against}</td>
                  <td className="num">{signed(r.goal_difference)}</td>
                  <td className="num strong">{r.points}</td>
                  <td className="left hide-small">
                    <FormLetters letters={r.form} />
                  </td>
                </tr>
              </Fragment>
            );
          })}
        </tbody>
      </table>
    </div>
  );
}
