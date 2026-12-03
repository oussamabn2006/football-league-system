import { describePrediction } from '../lib/predictions.js';

/**
 * Home / draw / away estimate of the model. `prediction` is the object the C program returned.
 * Shows an explicit message when no estimate exists; never a made-up number.
 */
export function ProbBar({ prediction, size = 'md', showLabels = true }) {
  const view = describePrediction(prediction);

  if (view.kind === 'none') return null;

  if (view.kind === 'unavailable') {
    return (
      <p className={`prob-unavailable prob-${size}`} title={view.reason}>
        No estimate{size === 'lg' ? `: ${view.reason}` : ''}
      </p>
    );
  }

  const text = view.segments.map((s) => `${s.label} ${s.percent}%`).join(', ');
  return (
    <div className={`prob prob-${size}`}>
      <div className="prob-bar" role="img" aria-label={`Model estimate: ${text}`}>
        {view.segments.map((s) => (
          <span key={s.key} className={`prob-seg prob-${s.key} ${s.key === view.mostLikely ? 'is-top' : ''}`} style={{ flexGrow: Math.max(s.value, 0.0001) }} />
        ))}
      </div>
      <div className="prob-values" aria-hidden="true">
        {view.segments.map((s) => (
          <span key={s.key} className={`prob-value prob-${s.key} ${s.key === view.mostLikely ? 'is-top' : ''}`}>
            {showLabels && size === 'lg' ? <small>{s.label}</small> : null}
            <b>{s.percent}%</b>
          </span>
        ))}
      </div>
    </div>
  );
}
