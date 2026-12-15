import react from '@vitejs/plugin-react';
import tailwindcss from '@tailwindcss/vite';
import { defineConfig } from 'electron-vite';

export default defineConfig({
  main: {
    // node-pty is native: loaded from node_modules at run time, never bundled.
    build: { externalizeDeps: { include: ['node-pty'] } },
  },
  preload: {
    // A sandboxed preload must be one CommonJS file without imports.
    build: { externalizeDeps: false },
  },
  renderer: {
    plugins: [react(), tailwindcss()],
    build: {
      chunkSizeWarningLimit: 2048,
      minify: true,
    },
  },
});
