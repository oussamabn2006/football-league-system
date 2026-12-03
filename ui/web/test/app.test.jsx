// Whole-application tests with a mocked API client (shapes copied from the C program's JSON).
// NOT run in the authoring environment (npm packages could not be installed there): run `npm run test:components` locally.
import { describe, it, expect, vi, beforeEach } from 'vitest';
import { render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { MemoryRouter } from 'react-router-dom';
import { App } from '../src/App.jsx';
import { ApiError } from '../src/api.js';
import { Crest } from '../src/components/Badge.jsx';
import { playerPortraitUrl } from '../src/lib/playerPortrait.js';

vi.mock('../src/api.js', async (original) => {
  const real = await original();
  return { ...real, api: { meta: vi.fn(), dates: vi.fn(), fixtures: vi.fn(), standings: vi.fn(), team: vi.fn(), match: vi.fn(), updateStatus: vi.fn(), update: vi.fn(), reload: vi.fn() } };
});
import { api } from '../src/api.js';

const rec = (p, w, d, l, gf, ga) => ({ played: p, won: w, drawn: d, lost: l, goals_for: gf, goals_against: ga, goal_difference: gf - ga, points: w * 3 + d });
const meta = {
  current_season: 2026, matches_loaded: 100, notes: ['Synthetic note'],
  seasons: [
    { season: 2026, label: '2026/27', matches: 380, finished: 10, upcoming: 370, teams: 20, complete: false },
    { season: 2025, label: '2025/26', matches: 380, finished: 380, upcoming: 0, teams: 20, complete: true },
  ],
  model: { ready: true, status: 'ok', candidate: 'C0', inputs: 43, trained_through_season: 2020, lambda: 1, fingerprint: 'abcdef0123456789abcdef', uses_odds: false },
};
const upcoming = { game_id: 'g1', season: 2026, date: '2026-12-05', start_time: '2026-12-05T15:00:00Z', home_team: 'Arsenal', away_team: 'Chelsea', status: 'scheduled', finished: false, upcoming: true, home_score: null, away_score: null, outcome: null, prediction: { status: 'ok', home: 0.6118, draw: 0.2039, away: 0.1843, most_likely: 'home', home_previous_matches: 30, away_previous_matches: 30, imputed_inputs: [] } };
const played = { ...upcoming, game_id: 'g0', date: '2026-08-22', status: 'closed', finished: true, upcoming: false, home_score: 2, away_score: 1, outcome: 'home', prediction: null };

function mount(path) {
  return render(<MemoryRouter initialEntries={[path]}><App /></MemoryRouter>);
}

beforeEach(() => {
  Object.values(api).forEach((f) => f.mockReset());
  api.updateStatus.mockResolvedValue({ enabled: false, disabled_reason: 'test' });
  api.meta.mockResolvedValue(meta);
  api.dates.mockResolvedValue({ season: 2026, first_date: '2026-08-22', last_date: '2027-05-23', next_date: '2026-12-05', dates: [{ date: '2026-08-22', matches: 1, finished: 1, upcoming: 0 }, { date: '2026-12-05', matches: 1, finished: 0, upcoming: 1 }] });
  api.fixtures.mockImplementation(async (s, d) => ({ season: 2026, date: d, model_ready: true, matches: d === '2026-12-05' ? [upcoming] : [played] }));
  api.standings.mockResolvedValue({ season: 2026, complete: false, matches_played: 10, matches_total: 380, rows: [{ position: 1, team: 'Arsenal', played: 1, won: 1, drawn: 0, lost: 0, goals_for: 2, goals_against: 1, goal_difference: 1, points: 3, form: 'W' }] });
  api.team.mockResolvedValue({ season: 2026, team: 'Arsenal', position: 1, teams_in_season: 20, overall: rec(1, 1, 0, 0, 2, 1), home: rec(1, 1, 0, 0, 2, 1), away: rec(0, 0, 0, 0, 0, 0), streak: { result: 'W', length: 1 }, form: { matches: [{ game_id: 'g0', date: '2026-08-22', opponent: 'Chelsea', venue: 'H', goals_for: 2, goals_against: 1, result: 'W' }], count: 1, points: 3 }, results: [], upcoming: [upcoming] });
  api.match.mockResolvedValue({ match: upcoming, model_ready: true, prediction: upcoming.prediction, prediction_note: null, home_form: { matches: [], count: 0, points: 0 }, away_form: { matches: [], count: 0, points: 0 }, head_to_head: { team_a: 'Arsenal', team_b: 'Chelsea', meetings: 0, team_a_wins: 0, draws: 0, team_b_wins: 0, team_a_goals: 0, team_b_goals: 0, recent: [] } });
});

describe('application', () => {
  it('opens the current season fixtures on the next match day with probability bars', async () => {
    const { container } = mount('/');
    expect(await screen.findByRole('heading', { name: /Fixtures · 2026\/27/ })).toBeInTheDocument();
    expect(await screen.findByRole('img', { name: /Home win 61%, Draw 20%, Away win 19%/ })).toBeInTheDocument();
    expect(container.querySelector('.brand-mark')).toHaveAttribute('src', '/logos/premier-league-england-logo-footylogos.png');
    expect(container.querySelector('img[src="/logos/arsenal-logo-footylogos.png"]')).not.toBeNull();
    expect(api.fixtures).toHaveBeenCalledWith('2026', '2026-12-05', expect.anything());
  });

  describe('player portraits', () => {
    it('resolves abbreviated names within the selected season only', () => {
      expect(playerPortraitUrl('M. Ødegaard', 2025)).toMatch(/^\/player-images\/[a-f0-9]{64}\.png$/);
      expect(playerPortraitUrl('M. Ødegaard', 2026)).toMatch(/^\/player-images\/[a-f0-9]{64}\.png$/);
      expect(playerPortraitUrl('M. Ødegaard', 2024)).toBeNull();
    });
  });

  it('uses bundled crests for historical Premier League clubs now in the Championship', () => {
    const teams = ['Blackburn Rovers', 'Burnley', 'Leicester City', 'Middlesbrough', 'Norwich City', 'Queens Park Rangers', 'Sheffield United', 'Southampton', 'West Bromwich Albion'];
    const { container } = render(<div>{teams.map((name) => <Crest key={name} name={name} />)}</div>);
    expect([...container.querySelectorAll('.crest-image')].map((image) => image.getAttribute('src'))).toEqual([
      '/logos/blackburn-rovers-logo-footylogos.png',
      '/logos/burnley-logo-footylogos.png',
      '/logos/leicester-logo-footylogos.png',
      '/logos/middlesbrough-logo-footylogos.png',
      '/logos/norwich-city-logo-footylogos.png',
      '/logos/queens-park-rangers-logo-footylogos.png',
      '/logos/sheffield-united-logo-footylogos.png',
      '/logos/southampton-logo-footylogos.png',
      '/logos/west-bromwich-albion-logo-footylogos.png',
    ]);
  });

  it('does not render the model information panel or its notes', async () => {
    mount('/standings/2026');
    await screen.findByRole('heading', { name: /Standings · 2026\/27/ });
    expect(screen.queryByRole('complementary', { name: /Model information/ })).not.toBeInTheDocument();
    expect(screen.queryByText('Synthetic note')).not.toBeInTheDocument();
  });

  it('shows Manchester City crest and qualification-zone labels in the table', async () => {
    const rows = Array.from({ length: 20 }, (_, i) => ({
      position: i + 1,
      team: i === 1 ? 'Manchester City' : `Club ${i + 1}`,
      played: 10, won: 5, drawn: 2, lost: 3, goals_for: 15, goals_against: 10, goal_difference: 5, points: 17, form: 'WWD',
    }));
    api.standings.mockResolvedValueOnce({ season: 2026, complete: false, matches_played: 200, matches_total: 380, rows });
    const { container } = mount('/standings/2026');
    expect(await screen.findByText('Manchester City')).toBeInTheDocument();
    expect(container.querySelector('img[src="/logos/manchester-city-logo-footylogos.png"]')).not.toBeNull();
    expect(screen.getByText('Champions League')).toBeInTheDocument();
    expect(screen.getByText('Europa League')).toBeInTheDocument();
    expect(screen.getByText('Relegation')).toBeInTheDocument();
  });

  it('switches season from the selector (a team page falls back to standings)', async () => {
    mount('/team/2026/Arsenal');
    await screen.findByRole('heading', { name: 'Arsenal' });
    await userEvent.selectOptions(screen.getByRole('combobox'), '2025');
    expect(await screen.findByRole('heading', { name: /Standings · 2025\/26/ })).toBeInTheDocument();
  });

  it('uses the match ID season in the top-bar selector', async () => {
    api.match.mockResolvedValueOnce({
      match: { ...upcoming, game_id: '2025-375', season: 2025 },
      model_ready: true,
      prediction: null,
      prediction_note: null,
      home_form: { matches: [] },
      away_form: { matches: [] },
      head_to_head: { meetings: 0 },
    });
    mount('/match/2025-375');
    expect(await screen.findByRole('combobox')).toHaveValue('2025');
  });

  it('shows the real result and no model output for a played match', async () => {
    api.match.mockResolvedValue({ match: played, model_ready: true, prediction: null, prediction_note: 'Played match: result only.', home_form: { matches: [] }, away_form: { matches: [] }, head_to_head: { meetings: 0 } });
    const { container } = mount('/match/g0');
    expect(await screen.findByLabelText('Final score 2 to 1')).toBeInTheDocument();
    expect(screen.queryByRole('img', { name: /Model estimate/ })).toBeNull();
    expect(screen.queryByText(/Played match: result only./)).not.toBeInTheDocument();
    expect(screen.getByRole('navigation', { name: 'Match sections' })).toBeInTheDocument();
    expect(screen.getByRole('complementary', { name: 'Match overview' })).toBeInTheDocument();
    expect(screen.getByRole('link', { name: 'H2H' })).toHaveAttribute('href', '#match-h2h');
    expect(container.querySelector('.match-tabs a[href="/standings/2026"]')).not.toBeNull();
  });

  it('shows goals, statistics and line-ups of a played match, and says when details are missing', async () => {
    const details = { available: true, info: { ground: 'Test Ground', attendance: 41234, referee: 'R. Ef', half_time: { home: 1, away: 0 } }, stats: { shots: { home: 9, away: 7 } },
      events: [{ minute: 12, type: 'goal', side: 'home', team: 'Arsenal', player: 'A Scorer', assist: 'A Helper' }], events_available: true, events_complete: true,
      lineups: {
        home: [{ player: 'M. Ødegaard', position: 'M', started: true, minutes: 90, goals: 1, assists: 0, own_goals: 0, yellow_cards: 1, red_cards: 1 }],
        away: [{ player: 'Away Substitute', position: 'M', started: false, minutes: 24, goals: 0, assists: 0, own_goals: 0, yellow_cards: 0, red_cards: 0 }],
      }, lineups_available: true };
    api.match.mockResolvedValue({ match: played, model_ready: true, prediction: null, prediction_note: 'x', home_form: { matches: [] }, away_form: { matches: [] }, head_to_head: { meetings: 0 }, details });
    const { container } = mount('/match/g0');
    expect(await screen.findByText('Test Ground')).toBeInTheDocument();
    expect(screen.getAllByText('A Scorer')).toHaveLength(2);
    expect(screen.getByRole('link', { name: 'Line-ups' })).toHaveAttribute('href', '#match-lineups');
    expect(screen.getByRole('link', { name: 'Statistics' })).toHaveAttribute('href', '#match-statistics');
    expect(container.querySelector('#match-facts')).not.toBeNull();
    expect(screen.getByText('M. Ødegaard')).toBeInTheDocument();
    expect(screen.getByRole('region', { name: 'Starting lineup pitch' })).toBeInTheDocument();
    expect(screen.getByRole('list', { name: 'home starting players' })).toBeInTheDocument();
    expect(screen.getByText('Substitutes')).toBeInTheDocument();
    expect(screen.getByText('Away Substitute')).toBeInTheDocument();
    expect(screen.getByText('24′')).toBeInTheDocument();
    expect(container.querySelector('img[src^="/player-images/"]')).not.toBeNull();
    expect(container.querySelector('img[src="/logos/soccer-ball-seeklogo.png"]')).not.toBeNull();
    expect(container.querySelector('img[src="/logos/icons8-soccer-yellow-card-50.png"]')).not.toBeNull();
    expect(container.querySelector('img[src="/logos/icons8-foul-48.png"]')).not.toBeNull();
  });

  it('explains missing match details without inventing any', async () => {
    api.match.mockResolvedValue({ match: played, model_ready: true, prediction: null, prediction_note: 'x', home_form: { matches: [] }, away_form: { matches: [] }, head_to_head: { meetings: 0 }, details: { available: false, code: 'not_in_history', message: 'This match is not in the historical dataset.' } });
    mount('/match/g0');
    expect(await screen.findByText(/Not available for this match/)).toBeInTheDocument();
  });

  it('shows why an estimate is unavailable', async () => {
    api.match.mockResolvedValue({ match: upcoming, model_ready: true, prediction: { status: 'unavailable', code: 'insufficient_history', message: 'x' }, home_form: { matches: [] }, away_form: { matches: [] }, head_to_head: { meetings: 0 } });
    mount('/match/g1');
    expect(await screen.findByText(/at least 5 earlier matches/)).toBeInTheDocument();
  });

  it('shows a helpful error when the bridge is down', async () => {
    api.meta.mockRejectedValue(new ApiError('network', 'Cannot reach the local bridge.', 0));
    mount('/');
    expect(await screen.findByRole('alert')).toHaveTextContent(/npm run server/);
  });

  it('team page lists records, form and upcoming fixtures', async () => {
    mount('/team/2026/Arsenal');
    expect(await screen.findByText('Overall')).toBeInTheDocument();
    expect(screen.getByText('Home')).toBeInTheDocument();
    expect(screen.getByText('Away')).toBeInTheDocument();
    await waitFor(() => expect(screen.getByText(/Upcoming fixtures/)).toBeInTheDocument());
    expect(screen.getByText(/1 win in a row/)).toBeInTheDocument();
  });

  it('unknown address shows not found', async () => {
    mount('/nowhere');
    expect(await screen.findByText('Not found')).toBeInTheDocument();
  });
});
