import react from '@vitejs/plugin-react';
import { defineConfig } from 'vite';

// base './' makes every asset path relative, so the same build works at
// http://localhost:8000/ and at https://<user>.github.io/bptree/.
export default defineConfig({
  base: './',
  plugins: [react()],
  build: { outDir: 'dist', emptyOutDir: true, target: 'es2022' },
  server: { port: 5173 },
});
