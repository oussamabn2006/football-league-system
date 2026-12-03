/*
 * Starts the bridge:   node server/index.js
 *
 * Environment (all optional):
 *   FOOTBALL_API_BIN       path of the football_api program   (default ../build/football_api[.exe])
 *   FOOTBALL_DATA_DIR      folder with matches_epl_<year>.csv  (default ../data)
 *   FOOTBALL_MODEL_PREFIX  frozen-model prefix                  (default <data dir>/stage5)
 *   FOOTBALL_SYSTEM_BIN    path of football_system, used to download new results (default ../build/football_system[.exe])
 *   FOOTBALL_REFRESH_MINUTES  how often to download new results (default 30; 0 = only with the Update button)
 *   FOOTBALL_FETCH_SEASON  season year to download (default: the program's configured season)
 *   FOOTBALL_AUTO_UPDATE   set to 0 to never download (the page then shows only the files on disk)
 *   FOOTBALL_HISTORY_DIR   historical dataset folder for match details (default <data dir>/external/pl_history_dashboard)
 *   PORT                   port on 127.0.0.1                    (default 8787)
 */
import path from 'node:path';
import fs from 'node:fs';
import { fileURLToPath } from 'node:url';
import { CBackend } from './backend.js';
import { createServer } from './server.js';
import { Updater } from './updater.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const projectRoot = path.resolve(here, '..', '..');
const exe = process.platform === 'win32' ? '.exe' : '';
const command = process.env.FOOTBALL_API_BIN ?? path.join(projectRoot, 'build', `football_api${exe}`);
const dataDir = process.env.FOOTBALL_DATA_DIR ?? path.join(projectRoot, 'data');
const modelPrefix = process.env.FOOTBALL_MODEL_PREFIX ?? path.join(dataDir, 'stage5');
const backendDataDir = path.relative(projectRoot, path.resolve(dataDir)) || '.';
const backendModelPrefix = path.relative(projectRoot, path.resolve(modelPrefix)) || '.';
const backendHistoryDir = process.env.FOOTBALL_HISTORY_DIR
  ? path.relative(projectRoot, path.resolve(process.env.FOOTBALL_HISTORY_DIR)) || '.'
  : null;
const port = Number(process.env.PORT ?? 8787);

if (!Number.isInteger(port) || port < 1 || port > 65535) {
  console.error(`Invalid PORT: ${process.env.PORT}`);
  process.exit(1);
}

const staticDir = path.join(here, '..', 'dist'); // written by "npm run build"
const backend = new CBackend({
  command,
  args: [
    '--data-dir', backendDataDir,
    '--model', backendModelPrefix,
    ...(backendHistoryDir ? ['--history-dir', backendHistoryDir] : []),
    '--stdio',
  ],
  cwd: projectRoot,
});
const systemBin = process.env.FOOTBALL_SYSTEM_BIN ?? path.join(projectRoot, 'build', `football_system${exe}`);
const refreshMinutes = Number(process.env.FOOTBALL_REFRESH_MINUTES ?? 30);
const fetchSeason = process.env.FOOTBALL_FETCH_SEASON;
let disabledReason = null;
if (process.env.FOOTBALL_AUTO_UPDATE === '0') disabledReason = 'Updates are switched off (FOOTBALL_AUTO_UPDATE=0).';
else if (!Number.isFinite(refreshMinutes) || refreshMinutes < 0) disabledReason = `Invalid FOOTBALL_REFRESH_MINUTES: ${process.env.FOOTBALL_REFRESH_MINUTES}`;
else if (fetchSeason !== undefined && !/^\d{4}$/.test(fetchSeason)) disabledReason = `Invalid FOOTBALL_FETCH_SEASON: ${fetchSeason}`;
else if (!fs.existsSync(systemBin)) disabledReason = `football_system not found at ${systemBin}. Build it, or set FOOTBALL_SYSTEM_BIN.`;
else if (path.resolve(dataDir) !== path.join(projectRoot, 'data')) disabledReason = 'Downloads go to the project data folder; FOOTBALL_DATA_DIR points elsewhere.';

let server;
const updater = new Updater({
  command: systemBin,
  args: [...(fetchSeason ? ['--season', fetchSeason] : []), '--fetch', '--no-menu'],
  cwd: projectRoot, // the C program reads .env (API_NINJAS_KEY) and writes data/ relative to here
  intervalMs: Math.round(refreshMinutes * 60000),
  disabledReason,
  onUpdated: async () => {
    server.clearCache();
    const answer = await backend.request(['reload']);
    if (!answer || answer.ok !== true) throw new Error(answer?.error?.message ?? 'reload failed');
    server.clearCache();
  },
});
server = createServer({ backend, staticDir: fs.existsSync(staticDir) ? staticDir : null, updater });

server.listen(port, '127.0.0.1', () => {
  console.log(`Football interface bridge: http://localhost:${port}`);
  console.log(`  C program : ${command}`);
  console.log(`  data      : ${dataDir}`);
  console.log(`  model     : ${modelPrefix}`);
  console.log(updater.status().enabled ? `  updates   : football_system --fetch every ${refreshMinutes} min (0 = manual)` : `  updates   : off (${updater.status().disabled_reason})`);
  updater.start();
  if (!fs.existsSync(staticDir)) console.log('  (web page not built: run "npm run build", or use "npm run dev" for development)');
});

function stop() {
  updater.stop();
  backend.close();
  server.close(() => process.exit(0));
  setTimeout(() => process.exit(0), 1500).unref();
}
process.on('SIGINT', stop);
process.on('SIGTERM', stop);
