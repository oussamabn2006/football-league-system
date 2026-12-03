import { Link, useParams } from 'react-router-dom';
import { api } from '../api.js';
import { useAsync, useTitle } from '../hooks.js';
import { FormPills } from '../components/FormPills.jsx';
import { H2HSummary } from '../components/H2HSummary.jsx';
import { MatchDetails, MatchFacts } from '../components/MatchDetails.jsx';
import { MatchHeader } from '../components/MatchHeader.jsx';
import { ProbBar } from '../components/ProbBar.jsx';
import { ErrorBox, Loading } from '../components/States.jsx';
import { describePrediction } from '../lib/predictions.js';
import { fixturesPath, standingsPath, teamPath } from '../lib/nav.js';

export function MatchPage() {
  const { id } = useParams();
  const state = useAsync((signal) => api.match(id, { signal }), [id]);
  const m = state.status === 'ready' ? state.data.match : null;
  useTitle(m ? `${m.home_team} v ${m.away_team}` : 'Match');

  if (state.status === 'loading') return <Loading label="Loading match" />;
  if (state.status === 'error') return <ErrorBox error={state.error} onRetry={state.reload} />;

  const d = state.data;
  const view = describePrediction(d.prediction);
  const detailsAvailable = d.details?.available;
  const hasStatistics = detailsAvailable && Object.values(d.details.stats ?? {}).some(Boolean);

  return (
    <section className="page match-page" aria-label="Match details">
      <p className="crumbs"><Link to={fixturesPath(m.season, m.date)}>Fixtures · {m.date}</Link> ›</p>
      <div className="card pad match-hero-card">
        <MatchHeader match={m} details={d.details} />
      </div>

      {!m.finished ? (
        <div className="card pad match-estimate">
          <h2>Model estimate</h2>
          {view.kind === 'ok' ? (
            <>
              <ProbBar prediction={d.prediction} size="lg" />
              <p className="muted small">
                Most likely outcome according to the model: <b>{view.mostLikelyLabel}</b>. Based on {view.homePrevious} earlier matches for {m.home_team} and {view.awayPrevious} for {m.away_team}.
                {view.imputed.length ? ` Some inputs had too little history and were filled with neutral values (${view.imputed.length}).` : ''}
              </p>
            </>
          ) : null}
          {view.kind === 'unavailable' ? <p className="notice">No estimate for this match: {view.reason}</p> : null}
          {!d.model_ready ? <p className="notice">The prediction model is not available.</p> : null}
        </div>
      ) : null}

      <nav className="match-tabs" aria-label="Match sections">
        {detailsAvailable ? (
          <>
            <a className="match-tab is-active" href="#match-lineups">Line-ups</a>
            {hasStatistics ? <a className="match-tab" href="#match-statistics">Statistics</a> : null}
            <a className="match-tab" href="#match-events">Events</a>
          </>
        ) : d.details && d.details.code !== 'not_played' ? (
          <a className="match-tab" href="#match-details">Details</a>
        ) : null}
        <Link className="match-tab" to={standingsPath(m.season)}>Standings</Link>
        <a className="match-tab" href="#match-form">Form</a>
        <a className="match-tab" href="#match-h2h">H2H</a>
      </nav>

      <div className="match-content-grid">
        <div className="match-primary-column">
          <MatchDetails details={d.details} match={m} />
        </div>
        <aside className="match-sidebar" aria-label="Match overview">
          <MatchFacts details={d.details} />
          <section className="card pad match-form-card" id="match-form" aria-labelledby="match-form-heading">
            <h2 id="match-form-heading">Recent form</h2>
            <div className="match-form-team">
              <h3><Link to={teamPath(m.season, m.home_team)}>{m.home_team}</Link></h3>
              <FormPills matches={d.home_form?.matches} empty="No earlier matches in the data." />
            </div>
            <div className="match-form-team">
              <h3><Link to={teamPath(m.season, m.away_team)}>{m.away_team}</Link></h3>
              <FormPills matches={d.away_form?.matches} empty="No earlier matches in the data." />
            </div>
          </section>
          <section className="card pad" id="match-h2h" aria-labelledby="match-h2h-heading">
            <h2 id="match-h2h-heading">Head to head</h2>
            <H2HSummary h2h={d.head_to_head} />
          </section>
        </aside>
      </div>
    </section>
  );
}
