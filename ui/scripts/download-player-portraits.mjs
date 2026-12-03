import { mkdir, readFile, rename, stat, writeFile } from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const seasons = ['2025/26', '2026/27'];
const projectRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const imageDirectory = path.join(projectRoot, 'web', 'public', 'player-images');
const manifestPath = path.join(projectRoot, 'web', 'src', 'data', 'player-portraits.json');
const delay = (milliseconds) => new Promise((resolve) => setTimeout(resolve, milliseconds));

function slug(value) {
  return String(value ?? '')
    .normalize('NFD')
    .replace(/[\u0300-\u036f]/g, '')
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, '-')
    .replace(/^-|-$/g, '');
}

async function fetchText(url) {
  const response = await fetch(url, { signal: AbortSignal.timeout(60_000) });
  if (!response.ok) throw new Error(`Request failed (${response.status}): ${url}`);
  return response.text();
}

async function downloadAsset(asset, player, destination) {
  const filename = `${asset.k}.png`;
  const filePath = path.join(destination, filename);
  try {
    if ((await stat(filePath)).size > 8) return filename;
  } catch (error) {
    if (error.code !== 'ENOENT') throw error;
  }

  const season = asset.photoSeason || asset.s || asset.season;
  const type = asset.f || asset.label || 'portrait';
  const downloadName = [player.n, asset.c || asset.collection, season, type]
    .map(slug)
    .filter(Boolean)
    .join('-')
    .slice(0, 175)
    .replace(/-$/, '') + '-footylogos.png';
  const url = new URL(`/downloads/player/${asset.k}/${downloadName}`, 'https://www.footylogos.com');

  for (let attempt = 0; attempt < 4; attempt += 1) {
    try {
      const response = await fetch(url, { signal: AbortSignal.timeout(60_000) });
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      const bytes = Buffer.from(await response.arrayBuffer());
      if (bytes.length < 8 || !bytes.subarray(0, 8).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]))) {
        throw new Error('Response was not a PNG image');
      }
      const temporaryPath = `${filePath}.part`;
      await writeFile(temporaryPath, bytes);
      await rename(temporaryPath, filePath);
      return filename;
    } catch (error) {
      if (attempt === 3) throw new Error(`${url}: ${error.message}`);
      await delay(500 * (attempt + 1));
    }
  }
  throw new Error(`Failed to download ${url}`);
}

async function main() {
  await mkdir(imageDirectory, { recursive: true });

  const items = [];
  const catalogues = new Map();
  for (const season of seasons) {
    const pageUrl = `https://www.footylogos.com/player-pngs/premier-league/${season.replace('/', '-')}`;
    const page = await fetchText(pageUrl);
    const bankPath = /data-bank="([^"]+)"/.exec(page)?.[1];
    if (!bankPath) throw new Error(`Could not find the ${season} image catalogue on the source page.`);

    const catalogueUrl = new URL(bankPath.replaceAll('&amp;', '&'), pageUrl);
    let catalogue = catalogues.get(catalogueUrl.href);
    if (!catalogue) {
      catalogue = JSON.parse(await fetchText(catalogueUrl));
      catalogues.set(catalogueUrl.href, catalogue);
    }

    for (const player of catalogue.players ?? []) {
      const membership = (player.m ?? []).find((item) => item.g === 'premier-league' && item.s === season);
      if (!membership) continue;
      for (const asset of player.a ?? []) {
        const availableSeasons = asset.ss ?? [];
        if (asset.g !== 'premier-league' || asset.f !== 'portrait' || asset.l !== 'Portrait' || asset.o !== 'PNG') continue;
        if (asset.s !== season && !availableSeasons.includes(season)) continue;
        items.push({
          name: player.n,
          aliases: player.alias ?? [],
          club: membership.c,
          season,
          file: `/player-images/${asset.k}.png`,
          asset,
        });
      }
    }
  }
  if (!items.length) throw new Error('No standard Premier League portraits were found for the requested seasons.');

  const uniqueAssets = new Map(items.map((item) => [item.asset.k, item]));
  const assetsToDownload = [...uniqueAssets.values()];
  const failures = [];
  let next = 0;
  let completed = 0;
  async function worker() {
    while (next < assetsToDownload.length) {
      const item = assetsToDownload[next];
      next += 1;
      try {
        await downloadAsset(item.asset, { n: item.name }, imageDirectory);
      } catch (error) {
        failures.push(error.message);
      }
      completed += 1;
      if (completed % 25 === 0 || completed === assetsToDownload.length) {
        console.log(`Downloaded ${completed}/${assetsToDownload.length} unique standard portrait files`);
      }
    }
  }
  await Promise.all(Array.from({ length: 4 }, worker));
  if (failures.length) throw new Error(`${failures.length} portrait downloads failed:\n${failures.slice(0, 10).join('\n')}`);

  const manifest = {
    source: 'FootyLogos',
    sourceUrl: 'https://www.footylogos.com/player-pngs/premier-league',
    seasons,
    items: items.map(({ name, aliases, club, season, file }) => ({ name, aliases, club, season, file })),
  };
  await mkdir(path.dirname(manifestPath), { recursive: true });
  await writeFile(manifestPath, `${JSON.stringify(manifest, null, 2)}\n`, 'utf8');

  const existing = JSON.parse(await readFile(manifestPath, 'utf8'));
  console.log(`Saved ${existing.items.length} portrait mappings across ${seasons.join(' and ')} to ${manifestPath}`);
}

main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
