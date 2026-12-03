import { useParams } from 'react-router-dom';
import { api } from '../api.js';
import { useAsync, useTitle } from '../hooks.js';
import { useMeta } from '../meta-context.jsx';
import { StandingsTable } from '../components/StandingsTable.jsx';
import { Empty, ErrorBox, Loading } from '../components/States.jsx';
import { seasonLabel } from '../lib/format.js';

export function StandingsPage() {
  const { season } = useParams();
  const { data: meta } = useMeta();
  const label = meta.seasons.find((s) => String(s.season) === season)?.label ?? seasonLabel(season);
  useTitle(`Standings ${label}`);
  const state = useAsync((signal) => api.standings(season, { signal }), [season]);

  if (state.status === 'loading') return <Loading label="Loading standings" />;
  if (state.status === 'error') return <ErrorBox error={state.error} onRetry={state.reload} />;
  const s = state.data;

  return (
    <section className="page" aria-labelledby="standings-title">
      <div className="page-head">
        <h1 id="standings-title">Standings · {label}</h1>
        <p className="muted">
          {s.complete ? 'Final table.' : `Table so far: ${s.matches_played} of ${s.matches_total} matches played.`} Points: win 3, draw 1.
        </p>
      </div>
      {s.rows.length === 0 ? <Empty title="No table yet">No finished matches in this season.</Empty> : <div className="card"><StandingsTable season={season} rows={s.rows} /></div>}
    </section>
  );
}
