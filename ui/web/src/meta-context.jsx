import { createContext, useContext, useMemo } from 'react';
import { api } from './api.js';
import { useAsync } from './hooks.js';

const MetaContext = createContext(null);

/** Loads /api/meta once: the seasons that exist, the current season and the model's facts. */
export function MetaProvider({ children, client = api }) {
  const result = useAsync((signal) => client.meta({ signal }), []);
  const value = useMemo(() => result, [result.status, result.data, result.error, result.reload]);
  return <MetaContext.Provider value={value}>{children}</MetaContext.Provider>;
}

export function useMeta() {
  const value = useContext(MetaContext);
  if (!value) throw new Error('useMeta must be used inside MetaProvider');
  return value;
}
