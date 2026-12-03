import { defineConfig } from 'vite';
import react from '@vitejs/plugin-react';

// Development: Vite serves the page and forwards /api to the local bridge (npm run server).
// Production: "vite build" writes ui/dist, which the bridge serves itself.
export default defineConfig({
  plugins: [react()],
  publicDir: 'web/public',
  server: { host: '127.0.0.1', port: 5173, proxy: { '/api': 'http://127.0.0.1:8787' } },
  build: { outDir: 'dist', emptyOutDir: true },
});
