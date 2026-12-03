import { useCallback, useEffect, useRef, useState } from 'react';

/**
 * Runs `loader(signal)` whenever `deps` change and reports { status, data, error, reload }.
 * A request that is no longer wanted is aborted and its answer is ignored.
 */
export function useAsync(loader, deps) {
  const [state, setState] = useState({ status: 'loading', data: null, error: null });
  const [tick, setTick] = useState(0);
  const loaderRef = useRef(loader);
  loaderRef.current = loader;

  useEffect(() => {
    const controller = new AbortController();
    setState({ status: 'loading', data: null, error: null });
    loaderRef.current(controller.signal).then(
      (data) => {
        if (!controller.signal.aborted) setState({ status: 'ready', data, error: null });
      },
      (error) => {
        if (!controller.signal.aborted && error?.name !== 'AbortError') setState({ status: 'error', data: null, error });
      },
    );
    return () => controller.abort();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [...deps, tick]);

  const reload = useCallback(() => setTick((t) => t + 1), []);
  return { ...state, reload };
}

/** Sets the browser tab title. */
export function useTitle(title) {
  useEffect(() => {
    document.title = title ? `${title} · Football` : 'Football';
  }, [title]);
}
