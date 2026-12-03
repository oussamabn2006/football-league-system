import { wholePercents } from './format.js';

const REASONS = {
  insufficient_history: 'Not enough match history: both teams need at least 5 earlier matches in the data.',
  model_missing: 'The frozen model files were not found, so no estimate is shown.',
  model_invalid: 'The frozen model failed verification, so no estimate is shown.',
  manifest: 'The model manifest failed verification, so no estimate is shown.',
  fingerprint: 'The model file does not match its fingerprint, so no estimate is shown.',
  unknown_team: 'A team of this match is not in the history.',
  features: 'The match inputs were not valid, so no estimate is shown.',
  numeric: 'The model output was not valid, so no estimate is shown.',
  not_ready: 'The model is not ready, so no estimate is shown.',
};

export function unavailableReason(code, message) {
  return REASONS[code] ?? (message ? String(message) : 'No estimate is available for this match.');
}

const LABELS = { home: 'Home win', draw: 'Draw', away: 'Away win' };

/**
 * What a match row or page should show for the "prediction" field the C program returned:
 *   { kind: 'none' }                                     played match or no prediction asked for
 *   { kind: 'unavailable', code, reason }                 the model could not produce an estimate
 *   { kind: 'ok', segments: [{key,label,value,percent}], mostLikely, mostLikelyLabel, ... }
 * A number is never invented: anything that does not validate becomes 'unavailable'.
 */
export function describePrediction(prediction) {
  if (prediction === null || prediction === undefined) return { kind: 'none' };
  if (prediction.status === 'unavailable') {
    return { kind: 'unavailable', code: prediction.code, reason: unavailableReason(prediction.code, prediction.message) };
  }
  if (prediction.status !== 'ok') return { kind: 'unavailable', code: 'invalid', reason: unavailableReason('invalid') };
  const values = [prediction.home, prediction.draw, prediction.away];
  const percents = wholePercents(values);
  if (!percents) return { kind: 'unavailable', code: 'invalid', reason: unavailableReason('numeric') };
  const keys = ['home', 'draw', 'away'];
  const segments = keys.map((key, i) => ({ key, label: LABELS[key], value: values[i], percent: percents[i] }));
  const best = segments.reduce((a, b) => (b.value > a.value ? b : a));
  return {
    kind: 'ok',
    segments,
    mostLikely: best.key,
    mostLikelyLabel: best.label,
    homePrevious: prediction.home_previous_matches,
    awayPrevious: prediction.away_previous_matches,
    imputed: Array.isArray(prediction.imputed_inputs) ? prediction.imputed_inputs : [],
  };
}
