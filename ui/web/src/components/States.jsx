/** Loading, empty and error states shared by every page. */
export function Loading({ label = 'Loading' }) {
  return (
    <div className="state state-loading" role="status" aria-live="polite">
      <span className="spinner" aria-hidden="true" />
      <span>{label}…</span>
    </div>
  );
}

export function Empty({ title, children }) {
  return (
    <div className="state state-empty">
      <strong>{title}</strong>
      {children ? <p>{children}</p> : null}
    </div>
  );
}

const HINTS = {
  network: 'The page cannot reach the local bridge. Start it with "npm run server" (in the ui folder) and reload.',
  backend_unavailable: 'The C program is not available. Build it with "cmake --build build --target football_api", then reload.',
  no_data: 'No match data is loaded. Put the season files (matches_epl_<year>.csv) into the data folder, then use Reload data.',
  timeout: 'The C program took too long to answer. Try again.',
};

export function ErrorBox({ error, onRetry }) {
  const code = error?.code ?? 'error';
  return (
    <div className="state state-error" role="alert">
      <strong>Something went wrong</strong>
      <p>{error?.message ?? 'Unknown error.'}</p>
      {HINTS[code] ? <p className="hint">{HINTS[code]}</p> : null}
      {onRetry ? (
        <button type="button" className="button" onClick={onRetry}>
          Try again
        </button>
      ) : null}
    </div>
  );
}
