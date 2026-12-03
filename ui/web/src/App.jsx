import { Navigate, Route, Routes } from 'react-router-dom';
import { MetaProvider, useMeta } from './meta-context.jsx';
import { TopBar } from './components/TopBar.jsx';
import { ErrorBox, Loading } from './components/States.jsx';
import { fixturesPath } from './lib/nav.js';
import { FixturesPage } from './pages/FixturesPage.jsx';
import { StandingsPage } from './pages/StandingsPage.jsx';
import { TeamPage } from './pages/TeamPage.jsx';
import { MatchPage } from './pages/MatchPage.jsx';
import { NotFoundPage } from './pages/NotFoundPage.jsx';

function Home() {
  const { status, data } = useMeta();
  if (status === 'ready' && data.current_season != null) return <Navigate to={fixturesPath(data.current_season)} replace />;
  return <NotFoundPage message="No season is available in the loaded data." />;
}

function Shell() {
  const meta = useMeta();
  return (
    <div className="app">
      <a className="skip-link" href="#main">Skip to content</a>
      <TopBar />
      <main id="main" className="main">
        {meta.status === 'loading' ? <Loading label="Starting" /> : null}
        {meta.status === 'error' ? <ErrorBox error={meta.error} onRetry={meta.reload} /> : null}
        {meta.status === 'ready' ? (
          <Routes>
            <Route path="/" element={<Home />} />
            <Route path="/fixtures/:season" element={<FixturesPage />} />
            <Route path="/standings/:season" element={<StandingsPage />} />
            <Route path="/team/:season/:name" element={<TeamPage />} />
            <Route path="/match/:id" element={<MatchPage />} />
            <Route path="*" element={<NotFoundPage />} />
          </Routes>
        ) : null}
      </main>
    </div>
  );
}

export function App() {
  return (
    <MetaProvider>
      <Shell />
    </MetaProvider>
  );
}
