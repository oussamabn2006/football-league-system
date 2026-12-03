import { Link, useParams } from 'react-router-dom';
import { api } from '../api.js';
import { useAsync, useTitle } from '../hooks.js';
import { Crest } from '../components/Badge.jsx';
import { FormPills } from '../components/FormPills.jsx';
import { MatchRow } from '../components/MatchRow.jsx';
import { RecordTable } from '../components/RecordTable.jsx';
import { Empty, ErrorBox, Loading } from '../components/States.jsx';
import { formatDate, resultWord, seasonLabel } from '../lib/format.js';
import { matchPath, standingsPath } from '../lib/nav.js';

function ResultLine({ m }) {
  return (
    <Link to={matchPath(m.game_id)} className="result-line">
      <span className="muted small">{formatDate(m.date, { weekday: false })}</span>
      <span className="result-venue">{m.venue === 'H' ? 'vs' : '@'} {m.opponent}</span>
      <b>{m.goals_for}–{m.goals_against}</b>
      <span className={`pill pill-${m.result} pill-static`} title={resultWord(m.result)}>{m.result}</span>
    </Link>
  );
}

export function TeamPage() {
  const { season, name } = useParams();
  useTitle(`${name} ${seasonLabel(season)}`);
  const state = useAsync((signal) => api.team(season, name, { signal }), [season, name]);

  if (state.status === 'loading') return <Loading label="Loading team" />;
  if (state.status === 'error') {
    return (
      <>
        <ErrorBox error={state.error} onRetry={state.reload} />
        <p><Link to={standingsPath(season)}>Back to standings</Link></p>
      </>
    );
  }
  const t = state.data;
  const results = [...(t.results ?? [])].reverse();

  return (
    <section className="page" aria-labelledby="team-title">
      <p className="crumbs"><Link to={standingsPath(season)}>Standings {seasonLabel(season)}</Link> ›</p>
      <div className="team-head">
        <Crest name={t.team} size="lg" />
        <div>
          <h1 id="team-title">{t.team}</h1>
          <p className="muted">
            {t.position ? `${t.position}${ordinal(t.position)} of ${t.teams_in_season}` : 'Not ranked yet'} · {seasonLabel(season)}
            {t.streak ? ` · ${streakText(t.streak)}` : ''}
          </p>
        </div>
      </div>

      <div className="card pad">
        <h2>Record</h2>
        <RecordTable overall={t.overall} home={t.home} away={t.away} />
      </div>

      <div className="card pad">
        <h2>Recent form</h2>
        <FormPills matches={t.form?.matches} empty="No finished matches yet this season." />
        {t.form?.count ? <p className="muted small">{t.form.points} points from the last {t.form.count}.</p> : null}
      </div>

      <div className="card">
        <h2 className="pad-h">Upcoming fixtures</h2>
        {t.upcoming?.length ? t.upcoming.map((m) => <MatchRow key={m.game_id} match={m} />) : <Empty title="No upcoming fixtures">Nothing left to play in this season.</Empty>}
      </div>

      <div className="card pad">
        <h2>Results</h2>
        {results.length ? results.map((m) => <ResultLine key={m.game_id} m={m} />) : <p className="muted">No finished matches yet.</p>}
      </div>
    </section>
  );
}

function ordinal(n) {
  const v = n % 100;
  if (v >= 11 && v <= 13) return 'th';
  return ({ 1: 'st', 2: 'nd', 3: 'rd' })[n % 10] ?? 'th';
}

function streakText({ result, length }) {
  const words = { W: ['win', 'wins'], D: ['draw', 'draws'], L: ['defeat', 'defeats'] }[result];
  return words ? `${length} ${length === 1 ? words[0] : words[1]} in a row` : '';
}
