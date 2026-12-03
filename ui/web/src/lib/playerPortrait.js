import portraitManifest from '../data/player-portraits.json';

function normalizePlayerName(name) {
  return String(name ?? '')
    .normalize('NFD')
    .replace(/[\u0300-\u036f]/g, '')
    .replace(/[ø]/gi, 'o')
    .replace(/[^a-z0-9]+/gi, ' ')
    .trim()
    .toLowerCase()
    .replace(/\s+/g, ' ');
}

const pathsByName = new Map();
const pathsBySurname = new Map();
for (const item of portraitManifest.items) {
  const season = item.season;
  if (!pathsByName.has(season)) pathsByName.set(season, new Map());
  if (!pathsBySurname.has(season)) pathsBySurname.set(season, new Map());
  const seasonNames = pathsByName.get(season);
  const seasonSurnames = pathsBySurname.get(season);
  for (const candidate of [item.name, ...(item.aliases ?? [])]) {
    const key = normalizePlayerName(candidate);
    if (!key) continue;
    if (!seasonNames.has(key)) seasonNames.set(key, new Set());
    seasonNames.get(key).add(item.file);

    const parts = key.split(' ');
    const surname = parts[parts.length - 1];
    if (!seasonSurnames.has(surname)) seasonSurnames.set(surname, new Set());
    seasonSurnames.get(surname).add(item.file);
  }
}

function uniquePath(paths) {
  return paths?.size === 1 ? paths.values().next().value : null;
}

function seasonLabel(season) {
  const year = Number(season);
  if (Number.isInteger(year)) return `${year}/${String((year + 1) % 100).padStart(2, '0')}`;
  return String(season ?? '').replace('-', '/');
}

export function playerPortraitUrl(name, season) {
  const key = normalizePlayerName(name);
  if (!key) return null;
  const edition = seasonLabel(season);
  const seasonNames = pathsByName.get(edition);
  const seasonSurnames = pathsBySurname.get(edition);
  if (!seasonNames) return null;

  const exact = uniquePath(seasonNames.get(key));
  if (exact) return exact;

  const parts = key.split(' ');
  if (parts.some((part) => part.length === 1)) {
    const abbreviatedMatches = new Set();
    for (const [fullName, paths] of seasonNames) {
      const fullParts = fullName.split(' ');
      if (parts.length !== fullParts.length) continue;
      const matches = parts.every((part, index) => (
        part.length === 1 ? fullParts[index].startsWith(part) : fullParts[index] === part
      ));
      if (matches) for (const path of paths) abbreviatedMatches.add(path);
    }
    const abbreviated = uniquePath(abbreviatedMatches);
    if (abbreviated) return abbreviated;
  }

  return uniquePath(seasonSurnames.get(parts[parts.length - 1]));
}
