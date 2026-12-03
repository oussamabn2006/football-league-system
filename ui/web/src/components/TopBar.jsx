import { Link, useLocation, useNavigate } from 'react-router-dom';
import { useMeta } from '../meta-context.jsx';
import { fixturesPath, seasonFromMatchId, sectionOf, seasonSwitchTarget, standingsPath } from '../lib/nav.js';
import { UpdateStatus } from './UpdateStatus.jsx';
import { seasonLabel } from '../lib/format.js';

/** The same bar on every page: sections, season selector. */
export function TopBar() {
  const { status, data } = useMeta();
  const location = useLocation();
  const navigate = useNavigate();
  const section = sectionOf(location.pathname);
  const seasons = status === 'ready' ? [...data.seasons].sort((a, b) => b.season - a.season) : [];

  const m = /^\/(?:fixtures|standings|team)\/(\d+)/.exec(location.pathname);
  const fromPath = m ? Number(m[1]) : null;
  const matchPath = /^\/match\/([^/]+)/.exec(location.pathname);
  const fromMatch = matchPath ? seasonFromMatchId(matchPath[1]) : null;
  const active = fromPath ?? fromMatch ?? (status === 'ready' ? data.current_season : null);

  return (
    <header className="topbar">
      <div className="topbar-inner">
        <Link to="/" className="brand" aria-label="Premier League, home">
          <img className="brand-mark" src="/logos/premier-league-england-logo-footylogos.png" alt="" />
          <span className="brand-name">Premier League</span>
        </Link>
        {active != null ? (
          <nav className="sections" aria-label="Sections">
            <Link to={fixturesPath(active)} className={`section-link ${section === 'fixtures' ? 'is-active' : ''}`} aria-current={section === 'fixtures' ? 'page' : undefined}>
              Fixtures
            </Link>
            <Link to={standingsPath(active)} className={`section-link ${section === 'standings' ? 'is-active' : ''}`} aria-current={section === 'standings' ? 'page' : undefined}>
              Standings
            </Link>
          </nav>
        ) : null}
        <UpdateStatus />
        {seasons.length > 0 && active != null ? (
          <label className="season-select">
            <span className="visually-hidden">Season</span>
            <select value={String(active)} onChange={(e) => navigate(seasonSwitchTarget(location.pathname, Number(e.target.value)))}>
              {seasons.map((s) => (
                <option key={s.season} value={s.season}>
                  {s.label ?? seasonLabel(s.season)}
                  {s.season === data.current_season ? ' (current)' : ''}
                </option>
              ))}
            </select>
          </label>
        ) : null}
      </div>
    </header>
  );
}
