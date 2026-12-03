import { useCallback, useEffect, useRef, useState } from 'react';
import { api } from '../api.js';
import { useMeta } from '../meta-context.jsx';

/** "Updated 5 min ago" + an Update button. Also notices updates the bridge made on its own and refreshes the page data. */
export function UpdateStatus({ pollMs = 60000 }) {
  const meta = useMeta();
  const [status, setStatus] = useState(null);
  const [busy, setBusy] = useState(false);
  const [now, setNow] = useState(() => Date.now());
  const seen = useRef(null);

  const apply = useCallback((next) => {
    setStatus(next);
    if (next?.last_success && seen.current && next.last_success !== seen.current) meta.reload();
    if (next) seen.current = next.last_success ?? seen.current ?? '';
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [meta.reload]);

  useEffect(() => {
    let alive = true;
    const poll = () => api.updateStatus().then((s) => alive && apply(s), () => {});
    poll();
    const id = setInterval(() => { poll(); setNow(Date.now()); }, pollMs);
    return () => { alive = false; clearInterval(id); };
  }, [apply, pollMs]);

  async function update() {
    setBusy(true);
    try {
      apply(await api.update());
    } catch (e) {
      setStatus((s) => ({ ...(s ?? {}), last_error: e.message }));
    } finally {
      setBusy(false);
    }
  }

  if (!status) return null;
  if (!status.enabled) {
    return <span className="update update-off" title={status.disabled_reason}>Showing saved data</span>;
  }
  const running = busy || status.running;
  const ago = status.last_success ? minutesAgo(status.last_success, now) : null;
  return (
    <span className="update">
      <span className={`update-text ${status.last_error ? 'is-error' : ''}`} title={status.last_error ?? ''}>
        {running ? 'Updating…' : status.last_error ? 'Update failed' : ago === null ? 'Not updated yet' : `Updated ${ago}`}
      </span>
      <button type="button" className="button button-small" onClick={update} disabled={running}>Update</button>
    </span>
  );
}

export function minutesAgo(iso, now = Date.now()) {
  const m = Math.max(0, Math.round((now - Date.parse(iso)) / 60000));
  if (m < 1) return 'just now';
  if (m < 60) return `${m} min ago`;
  const h = Math.floor(m / 60);
  return h < 24 ? `${h} h ago` : `${Math.floor(h / 24)} d ago`;
}
