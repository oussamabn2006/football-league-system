// Renders the presentational components to HTML with a tiny stand-in for React and feeds them the REAL JSON
// produced by football_api (synthetic demo data). It checks what a user would read on screen.
// Needs: TypeScript's "tsc" on PATH (JSX transpile only), FOOTBALL_API_BIN, FOOTBALL_DEMO_DIR. Skipped otherwise.
// Run: npm run test:render
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const src = path.resolve(here, '../src');
const bin = process.env.FOOTBALL_API_BIN;
const dir = process.env.FOOTBALL_DEMO_DIR;
const tsc = spawnSync('tsc', ['--version'], { shell: process.platform === 'win32' });
const skip = !bin || !dir ? 'FOOTBALL_API_BIN / FOOTBALL_DEMO_DIR not set' : tsc.status !== 0 ? 'tsc not found' : false;

function ask(...args) {
  const history = process.env.RENDER_HISTORY_DIR ? ['--history-dir', process.env.RENDER_HISTORY_DIR] : [];
  const out = execFileSync(bin, ['--data-dir', dir, '--model', `${dir}/stage5`, ...history, ...args], { encoding: 'utf8' });
  const answer = JSON.parse(out);
  assert.equal(answer.ok, true, out);
  return answer.result;
}

const STUB_RUNTIME = `
const esc = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
export class Html { constructor(s) { this.s = s; } toString() { return this.s; } }
export const Fragment = Symbol('fragment');
const flat = (c) => (Array.isArray(c) ? c.flatMap(flat) : c === null || c === undefined || c === false || c === true ? [] : [c]);
const text = (c) => (c instanceof Html ? c.s : esc(c));
const VOID = new Set(['input', 'br', 'img']);
function render(type, props) {
  const { children, key, ...rest } = props ?? {};
  if (type === Fragment) return new Html(flat(children).map(text).join(''));
  if (typeof type === 'function') return type(props ?? {});
  const attrs = Object.entries(rest).filter(([k, v]) => v !== undefined && v !== null && v !== false && !k.startsWith('on'))
    .map(([k, v]) => k === 'style' ? ' style="' + esc(Object.entries(v).map(([a, b]) => a + ':' + b).join(';')) + '"' : ' ' + (k === 'className' ? 'class' : k) + (v === true ? '' : '="' + esc(v) + '"')).join('');
  if (VOID.has(type)) return new Html('<' + type + attrs + '>');
  return new Html('<' + type + attrs + '>' + flat(children).map(text).join('') + '</' + type + '>');
}
export const jsx = render; export const jsxs = render;
`;

function setup() {
  const out = fs.mkdtempSync(path.join(os.tmpdir(), 'render-'));
  execFileSync('tsc', ['--jsx', 'react-jsx', '--allowJs', '--outDir', path.join(out, 'src'), '--target', 'es2022', '--module', 'esnext', '--moduleResolution', 'bundler', '--skipLibCheck', '--noCheck', '--rootDir', src,
    ...['Badge', 'ProbBar', 'FormPills', 'MatchRow', 'StandingsTable', 'RecordTable', 'H2HSummary', 'MatchHeader', 'States', 'DateStrip', 'MatchDetails'].map((n) => path.join(src, 'components', `${n}.jsx`))],
    { shell: process.platform === 'win32', stdio: 'pipe' });
  fs.writeFileSync(path.join(out, 'package.json'), '{"type":"module"}');
  const mod = (name, body, extra = {}) => { const d = path.join(out, 'node_modules', name); fs.mkdirSync(d, { recursive: true }); fs.writeFileSync(path.join(d, 'package.json'), JSON.stringify({ name, type: 'module', exports: extra.exports ?? './index.js' })); fs.writeFileSync(path.join(d, 'index.js'), body); return d; };
  const rt = mod('react', 'export {};', { exports: { '.': './index.js', './jsx-runtime': './jsx-runtime.js' } });
  fs.writeFileSync(path.join(rt, 'jsx-runtime.js'), STUB_RUNTIME);
  mod('react-router-dom', `import { jsx } from 'react/jsx-runtime'; export function Link({ to, children, ...rest }) { return jsx('a', { href: to, ...rest, children }); }`);
  // rewrite ".jsx" imports to ".js" (tsc keeps the specifier)
  for (const f of fs.readdirSync(path.join(out, 'src', 'components'))) {
    const p = path.join(out, 'src', 'components', f);
    fs.writeFileSync(p, fs.readFileSync(p, 'utf8').replace(/\.jsx'/g, ".js'"));
  }
  return out;
}

// Components return stand-in HTML objects; the tests read them as plain strings (null stays null).
const load = async (out, name) => {
  const mod = await import(pathToFileURL(path.join(out, 'src', 'components', `${name}.js`)).href);
  return Object.fromEntries(Object.entries(mod).map(([k, v]) => [k, (props) => { const r = v(props); return r === null ? null : String(r); }]));
};

test('components show the real C output', { skip }, async () => {
  const out = setup();
  try {
    const meta = ask('meta');
    const season = meta.current_season;
    const dates = ask('dates', String(season));
    const fixtures = ask('fixtures', String(season), dates.next_date);
    const { MatchRow } = await load(out, 'MatchRow');
    const { ProbBar } = await load(out, 'ProbBar');
    const { StandingsTable } = await load(out, 'StandingsTable');
    const { RecordTable } = await load(out, 'RecordTable');
    const { FormPills, FormLetters } = await load(out, 'FormPills');
    const { H2HSummary } = await load(out, 'H2HSummary');
    const { MatchHeader } = await load(out, 'MatchHeader');
    const { DateStrip } = await load(out, 'DateStrip');
    const { MatchDetails, MatchFacts } = await load(out, 'MatchDetails');
    const { ErrorBox, Loading, Empty } = await load(out, 'States');

    // upcoming row with a model estimate
    const up = fixtures.matches[0];
    const html = MatchRow({ match: up });
    assert.match(html, new RegExp(`href="/match/${encodeURIComponent(up.game_id)}"`));
    assert.ok(html.includes(up.home_team) && html.includes(up.away_team));
    const pct = ['home', 'draw', 'away'].map((k) => up.prediction[k]);
    assert.match(html, /role="img" aria-label="Model estimate: Home win \d+%, Draw \d+%, Away win \d+%"/);
    const shown = [...html.matchAll(/<b>(\d+)%<\/b>/g)].map((m) => Number(m[1]));
    assert.equal(shown.length, 3); assert.equal(shown.reduce((a, b) => a + b, 0), 100);
    assert.ok(pct.every((p) => p >= 0 && p <= 1));

    // finished row: score, no probability bar
    const done = ask('fixtures', String(season), dates.dates.find((d) => d.finished > 0).date).matches.find((m) => m.finished);
    const doneHtml = MatchRow({ match: done });
    assert.match(doneHtml, /FT/); assert.ok(doneHtml.includes(`>${done.home_score}</b>`)); assert.doesNotMatch(doneHtml, /prob-bar/);

    // prediction states
    assert.equal(ProbBar({ prediction: null }), null);
    assert.match(ProbBar({ prediction: { status: 'unavailable', code: 'insufficient_history', message: 'm' }, size: 'lg' }), /5 earlier matches/);
    assert.match(ProbBar({ prediction: { status: 'ok', home: NaN, draw: 0.5, away: 0.5 } }), /No estimate/);

    // standings + team + match pages' building blocks
    const st = ask('standings', String(season));
    const table = StandingsTable({ season, rows: st.rows });
    assert.equal([...table.matchAll(/class="team-link"/g)].length, st.rows.length);
    assert.ok(table.includes(`href="/team/${season}/${encodeURIComponent(st.rows[0].team)}"`));
    const team = ask('team', String(season), st.rows[0].team);
    const rec = RecordTable({ overall: team.overall, home: team.home, away: team.away });
    assert.match(rec, /Overall/); assert.match(rec, /Home/); assert.match(rec, /Away/);
    assert.match(FormPills({ matches: team.form.matches }), /pill-[WDL]/);
    assert.match(FormPills({ matches: [] }), /No earlier matches/);
    assert.match(FormLetters({ letters: 'WDL' }), /Win, Draw, Loss/);

    const detail = ask('match', up.game_id);
    const header = MatchHeader({ match: detail.match });
    assert.match(header, /Not played yet/); assert.ok(header.includes(detail.match.home_team));
    assert.match(H2HSummary({ h2h: detail.head_to_head }), /meeting|No earlier meetings/);
    assert.match(H2HSummary({ h2h: { meetings: 0 } }), /No earlier meetings/);
    const played = ask('match', done.game_id);
    assert.match(MatchHeader({ match: played.match }), /Final score/);
    assert.equal(played.prediction, null);

    // match details: synthetic history files written for this one played match; the C program reads them
    const hist = path.join(out, 'hist'); fs.mkdirSync(hist);
    const pm = played.match;
    fs.writeFileSync(path.join(hist, 'matches.csv'), `match_id,date,home,away,home_goals,away_goals,ht_home_goals,ht_away_goals,referee,home_shots,away_shots,home_shots_on_target,away_shots_on_target,home_fouls,away_fouls,home_corners,away_corners,home_yellow,away_yellow,home_red,away_red,attendance,ground\n${pm.game_id},${pm.date},${pm.home_team},${pm.away_team},${pm.home_score},${pm.away_score},0,0,Ref <b>,9,7,4,3,10,12,5,2,1,0,0,0,41234,Test Ground\n`);
    let ev = 'match_id,minute,event,team,player_pl_id,player,assist_pl_id,assist\n';
    for (let g = 0; g < pm.home_score; g++) ev += `${pm.game_id},${10 + g},Goal,${pm.home_team},1,Scorer <i>${g},,\n`;
    for (let g = 0; g < pm.away_score; g++) ev += `${pm.game_id},${50 + g},Goal,${pm.away_team},2,Away Scorer ${g},3,Helper\n`;
    fs.writeFileSync(path.join(hist, 'match_events.csv'), ev);
    fs.writeFileSync(path.join(hist, 'player_matches.csv'), `player_id,player,position,season,game_no,match_id,team,opponent,venue,minutes,started,goals,assists,own_goals,clean_sheet,yellow_cards,red_cards,expected_goals,expected_assists\n1,Home Starter,F,2021,1,${pm.game_id},${pm.home_team},${pm.away_team},Home,90,1,1,0,0,0,0,0,,\n2,Away Sub,M,2021,1,${pm.game_id},${pm.away_team},${pm.home_team},Away,15,0,0,0,0,0,1,0,,\n`);
    process.env.RENDER_HISTORY_DIR = hist;
    const withDetails = ask('match', done.game_id);
    const detailsHtml = MatchDetails({ details: withDetails.details, match: withDetails.match });
    const factsHtml = MatchFacts({ details: withDetails.details });
    assert.match(factsHtml, /Test Ground/); assert.match(factsHtml, /41,234/);
    assert.match(detailsHtml, /Match events/); assert.match(detailsHtml, /match-lineups/);
    assert.match(detailsHtml, /Home Starter/); assert.match(detailsHtml, /Away Sub/); assert.match(detailsHtml, /\(sub\)/);
    assert.doesNotMatch(detailsHtml, /<b>Ref|<i>/); assert.match(detailsHtml, /Ref &lt;b&gt;/);
    assert.equal((detailsHtml.match(/class="event event-/g) ?? []).length, pm.home_score + pm.away_score);
    delete process.env.RENDER_HISTORY_DIR;
    const none = ask('match', done.game_id);
    assert.equal(none.details.available, false);
    assert.match(MatchDetails({ details: none.details, match: none.match }), /Not available for this match/);
    assert.equal(MatchDetails({ details: { available: false, code: 'not_played' }, match: none.match }), null);
    assert.equal(MatchDetails({ details: null, match: none.match }), null);

    // date strip
    const strip = DateStrip({ dates: dates.dates, selected: dates.next_date, nextDate: dates.next_date, firstDate: dates.first_date, lastDate: dates.last_date, onSelect() {} });
    assert.match(strip, /aria-current="date"/); assert.match(strip, /type="date"/);

    // states and escaping
    assert.match(ErrorBox({ error: { code: 'network', message: 'down' } }), /npm run server/);
    assert.match(ErrorBox({ error: { code: 'no_data', message: 'none' } }), /matches_epl_/);
    assert.match(Loading({}), /role="status"/);
    assert.match(Empty({ title: 'T' }), /T/);
    const evil = MatchRow({ match: { ...up, home_team: '<script>x</script>' } });
    assert.doesNotMatch(evil, /<script>/);
  } finally {
    fs.rmSync(out, { recursive: true, force: true });
  }
});
