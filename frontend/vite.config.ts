import { svelte } from '@sveltejs/vite-plugin-svelte';
import { defineConfig, type Plugin } from 'vite';
import { device } from './scripts/device.ts';

// `bun run dev` serves the page with hot reload and sends its requests to the mock device
// (tools/preview_portal.py, which must be running): its setup hotspot, or with PORTAL_MODE=lan
// (`bun run dev:lan`) its home network, PIN step first.
const mode = process.env.PORTAL_MODE === 'lan' ? 'lan' : 'ap';
const mock = `http://127.0.0.1:${mode === 'lan' ? 4175 : 4174}`;

// The device sends `<!doctype html><html lang=en class=ap|lan>` ahead of the page (PAGE_TOP_* in
// main/provisioning.c); index.html stands in for it here, with the dev server's mode.
const devMode = (): Plugin => ({
  name: 'portal-mode',
  apply: 'serve',
  transformIndexHtml: (html) => html.replace('class=ap', `class=${mode}`),
});

export default defineConfig({
  plugins: [svelte(), devMode()],
  define: { __DEVICE__: JSON.stringify(device()) },
  server: {
    host: '127.0.0.1',
    port: 5174,
    strictPort: true,
    proxy: Object.fromEntries(
      ['/scan', '/config', '/unlock', '/save', '/erase', '/bt', '/__device', '/__reset'].map((p) => [p, mock]),
    ),
  },
  build: {
    // One script and one stylesheet, which scripts/build.ts puts inline into the one page the device serves.
    // A classic script (IIFE), not a module: it runs where it stands in the page, with no module loader.
    target: ['es2020', 'safari14', 'chrome87', 'firefox78'],
    outDir: 'dist',
    emptyOutDir: true,
    cssCodeSplit: false,
    modulePreload: false,
    reportCompressedSize: false,
    rolldownOptions: {
      input: 'src/main.ts',
      output: { format: 'iife', entryFileNames: 'app.js', assetFileNames: 'app[extname]' },
    },
  },
});
