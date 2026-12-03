import { signed } from '../lib/format.js';

/** Overall / home / away record of a team (numbers computed by the C program). */
export function RecordTable({ overall, home, away }) {
  const rows = [
    ['Overall', overall],
    ['Home', home],
    ['Away', away],
  ];
  return (
    <div className="table-wrap">
      <table className="table records">
        <caption className="visually-hidden">Team record</caption>
        <thead>
          <tr>
            <th scope="col" className="left"> </th>
            <th scope="col" className="num">P</th>
            <th scope="col" className="num">W</th>
            <th scope="col" className="num">D</th>
            <th scope="col" className="num">L</th>
            <th scope="col" className="num">GF</th>
            <th scope="col" className="num">GA</th>
            <th scope="col" className="num">GD</th>
            <th scope="col" className="num strong">Pts</th>
          </tr>
        </thead>
        <tbody>
          {rows.map(([label, r]) => (
            <tr key={label}>
              <th scope="row" className="left">{label}</th>
              <td className="num">{r.played}</td>
              <td className="num">{r.won}</td>
              <td className="num">{r.drawn}</td>
              <td className="num">{r.lost}</td>
              <td className="num">{r.goals_for}</td>
              <td className="num">{r.goals_against}</td>
              <td className="num">{signed(r.goal_difference)}</td>
              <td className="num strong">{r.points}</td>
            </tr>
          ))}
        </tbody>
      </table>
    </div>
  );
}
