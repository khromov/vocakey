// `bun run dev`: the settings page while you work on it, at http://127.0.0.1:5174 (the setup hotspot) and :5175 (the
// home network, PIN step first). It is the page the device serves, built the same way (scripts/page.ts), rebuilt
// whenever something under src/ changes, and reloaded in the browser when it has been. Everything the page asks the
// device goes to the mock device, tools/preview_portal.py, which this starts on 4174/4175 (it prints the PIN).
import { watch } from 'node:fs';
import { join } from 'node:path';
import { buildPage, PageError, writePage } from './page.ts';
import { ROOT } from './device.ts';

const MOCK = 4174;
// The line the device sends ahead of the page (PAGE_TOP_* in main/provisioning.c).
const TOP = { ap: '<!doctype html><html lang=en class=ap>', lan: '<!doctype html><html lang=en class=lan>' };
// What the page asks the device, and the mock's own hooks (the device's screen): passed through to the mock.
const DEVICE_PATHS = ['/scan', '/config', '/unlock', '/save', '/erase', '/bt', '/__device', '/__reset'];
// Development only: the page reloads itself when it has been rebuilt.
const RELOAD = "<script>new EventSource('/__dev/reload').onmessage=function(){location.reload()}</script>";

const mock = Bun.spawn(['python3', join(ROOT, 'tools/preview_portal.py'), '--port', String(MOCK)], {
  stdout: 'inherit',
  stderr: 'inherit',
});
process.on('SIGINT', () => {
  mock.kill();
  process.exit(0);
});

let page = '';
const listeners = new Set<ReadableStreamDefaultController<string>>();

async function rebuild() {
  const started = performance.now();
  try {
    const built = await buildPage();
    page = built.page;
    writePage(page); // so the mock's own pages (4174/4175) show it too
    console.log(`built in ${Math.round(performance.now() - started)} ms: ${built.report}`);
    for (const c of listeners) c.enqueue('data: reload\n\n');
  } catch (e) {
    console.error(e instanceof PageError ? `error: ${e.message}` : e);
  }
}

await rebuild();
let pending: ReturnType<typeof setTimeout> | undefined;
watch(join(ROOT, 'frontend/src'), { recursive: true }, () => {
  clearTimeout(pending);
  pending = setTimeout(rebuild, 50);
});

for (const [mode, port, mockPort] of [['ap', 5174, MOCK], ['lan', 5175, MOCK + 1]] as const) {
  Bun.serve({
    hostname: '127.0.0.1',
    port,
    idleTimeout: 0,
    async fetch(req) {
      const url = new URL(req.url);
      if (url.pathname == '/__dev/reload') {
        let me: ReadableStreamDefaultController<string>;
        return new Response(
          new ReadableStream<string>({
            start: (c) => void listeners.add((me = c)),
            cancel: () => void listeners.delete(me),
          }),
          { headers: { 'Content-Type': 'text/event-stream', 'Cache-Control': 'no-store' } },
        );
      }
      if (DEVICE_PATHS.some((p) => url.pathname.startsWith(p))) {
        return fetch(`http://127.0.0.1:${mockPort}${url.pathname}${url.search}`, {
          method: req.method,
          headers: req.headers,
          body: req.method == 'GET' ? undefined : await req.arrayBuffer(),
        });
      }
      // As on the device, every other GET is the page.
      return new Response(TOP[mode] + page + RELOAD, {
        headers: { 'Content-Type': 'text/html', 'Cache-Control': 'no-store' },
      });
    },
  });
}
console.log('setup hotspot  http://127.0.0.1:5174\nhome network   http://127.0.0.1:5175   (the PIN is printed above)');
