import { useNavigate, useParams, useSearchParams } from 'react-router-dom';
import { api } from '../api.js';
import { useAsync, useTitle } from '../hooks.js';
import { useMeta } from '../meta-context.jsx';
import { DateStrip } from '../components/DateStrip.jsx';
import { MatchRow } from '../components/MatchRow.jsx';
import { Empty, ErrorBox, Loading } from '../components/States.jsx';
import { defaultDate } from '../lib/dates.js';
import { formatDate, plural, seasonLabel } from '../lib/format.js';
import { fixturesPath } from '../lib/nav.js';

export function FixturesPage() {
  const { season } = useParams();
  const [search] = useSearchParams();
  const navigate = useNavigate();
  const { data: meta } = useMeta();
  const requested = search.get('date');
  const label = meta.seasons.find((s) => String(s.season) === season)?.label ?? seasonLabel(season);
  useTitle(`Fixtures ${label}`);

  const datesState = useAsync((signal) => api.dates(season, { signal }), [season]);
  const date = datesState.status === 'ready' ? defaultDate(datesState.data, requested) : null;
  const fixtures = useAsync((signal) => (date ? api.fixtures(season, date, { signal }) : Promise.resolve(null)), [season, date]);

  const select = (d) => navigate(fixturesPath(season, d));

  if (datesState.status === 'loading') return <Loading label="Loading match days" />;
  if (datesState.status === 'error') return <ErrorBox error={datesState.error} onRetry={datesState.reload} />;
  const info = datesState.data;
  if (!date) return <Empty title={`No matches in ${label}`}>This season has no match days in the loaded data.</Empty>;

  const adjusted = requested && requested !== date;
  const matches = fixtures.status === 'ready' && fixtures.data ? fixtures.data.matches : [];

  return (
    <section className="page" aria-labelledby="fixtures-title">
      <div className="page-head">
        <h1 id="fixtures-title">Fixtures · {label}</h1>
        <p className="muted">Season runs {formatDate(info.first_date, { weekday: false })} to {formatDate(info.last_date, { weekday: false })}.</p>
      </div>
      <DateStrip dates={info.dates} selected={date} nextDate={info.next_date} firstDate={info.first_date} lastDate={info.last_date} onSelect={select} />
      <h2 className="day-title">{formatDate(date)}</h2>
      {adjusted ? <p className="notice">No matches on {formatDate(requested)}; showing the closest match day.</p> : null}
      {fixtures.status === 'loading' ? <Loading label="Loading matches" /> : null}
      {fixtures.status === 'error' ? <ErrorBox error={fixtures.error} onRetry={fixtures.reload} /> : null}
      {fixtures.status === 'ready' && fixtures.data ? (
        matches.length === 0 ? (
          <Empty title="No matches on this day" />
        ) : (
          <>
            <p className="muted small">{plural(matches.length, 'match', 'matches')}</p>
            <div className="card match-list">
              {matches.map((m) => (
                <MatchRow key={m.game_id} match={m} />
              ))}
            </div>
            {!fixtures.data.model_ready && matches.some((m) => !m.finished) ? (
              <p className="notice">The prediction model is not available, so no probabilities are shown.</p>
            ) : null}
          </>
        )
      ) : null}
    </section>
  );
}
