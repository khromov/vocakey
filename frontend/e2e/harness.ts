// The end-to-end tests' harness: a mock device (tools/preview_portal.py) and Chrome, driven over the DevTools
// protocol. Each test gets a fresh tab and a mock reset to how it started; every POST the page sends is recorded,
// body and all, so a test can say exactly what went to the device.
//
// E2E_ROOT runs the tests against another checkout's page and mock (an older commit's, in a git worktree) to see
// both pages behave the same. CHROME names the browser; the default is Google Chrome where it usually is.
import { afterAll, beforeAll, beforeEach } from 'bun:test';
import { existsSync } from 'node:fs';
import { join, resolve } from 'node:path';
import puppeteer, { type Browser, type HTTPRequest, type Page } from 'puppeteer-core';

export const PIN = '123456';
const ROOT = resolve(process.env.E2E_ROOT || join(import.meta.dir, '..', '..'));
const PORT = Number(process.env.E2E_PORT || 4374);
export const AP = `http://127.0.0.1:${PORT}`;
export const LAN = `http://127.0.0.1:${PORT + 1}`;

function chromePath(): string {
  if (process.env.CHROME) return process.env.CHROME;
  for (const p of [
    '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
    '/usr/bin/google-chrome',
    '/usr/bin/google-chrome-stable',
    '/usr/bin/chromium',
  ])
    if (existsSync(p)) return p;
  throw new Error('no Chrome found: set CHROME to its executable');
}

let mock: ReturnType<typeof Bun.spawn> | undefined;
let browser: Browser;
export let page: Page;
/** Every POST the page has sent since the test began: where to, and the body. */
export let posts: { path: string; body: string }[] = [];

async function startMock() {
  mock = Bun.spawn(['python3', join(ROOT, 'tools/preview_portal.py'), '--port', String(PORT), '--pin', PIN], {
    stdout: 'pipe',
    stderr: 'inherit',
  });
  const reader = (mock.stdout as ReadableStream<Uint8Array>).getReader();
  let seen = '';
  while (!seen.includes('home network')) {
    const { value, done } = await reader.read();
    if (done) throw new Error(`the mock device did not start:\n${seen}`);
    seen += new TextDecoder().decode(value);
  }
  reader.releaseLock();
}

/** The hooks: each test file calls this once, at its top. */
export function setup() {
  beforeAll(async () => {
    await startMock();
    // Chrome's sandbox needs user namespaces, which GitHub's Ubuntu runners restrict: none there.
    const args = ['--no-first-run', ...(process.env.CI ? ['--no-sandbox'] : [])];
    browser = await puppeteer.launch({ executablePath: chromePath(), headless: true, args });
  });
  afterAll(async () => {
    await browser?.close();
    mock?.kill();
    page = undefined as unknown as Page;
  });
  beforeEach(fresh);
}

async function fresh() {
  await fetch(`${AP}/__reset`);
  if (page && !page.isClosed()) await page.close();
  // Each test in a browser context of its own: no remembered PIN from the one before.
  const context = await browser.createBrowserContext();
  page = await context.newPage();
  await page.setViewport({ width: 420, height: 900 });
  posts = [];
  page.on('request', (r: HTTPRequest) => {
    if (r.method() == 'POST') posts.push({ path: new URL(r.url()).pathname, body: r.postData() || '' });
  });
  page.on('pageerror', (e) => console.error('page error:', e));
}

/** A hook of the mock's (tools/preview_portal.py): what the device's own screen would do. */
export async function device(port: string, what: string) {
  const r = await fetch(`${port}${what}`);
  if (!r.ok) throw new Error(`${what}: ${r.status}`);
}

export async function open(url: string) {
  await page.goto(url, { waitUntil: 'load' });
}

export const text = (sel: string) => page.$eval(sel, (e) => (e as HTMLElement).innerText.trim());
export const value = (sel: string) => page.$eval(sel, (e) => (e as HTMLInputElement).value);
export const prop = <T>(sel: string, name: string) => page.$eval(sel, (e, n) => (e as any)[n], name) as Promise<T>;
export const attr = (sel: string, name: string) => page.$eval(sel, (e, n) => e.getAttribute(n), name);
export const focused = () => page.evaluate(() => document.activeElement?.id || '');

/** Whether the element is there and takes up room (not hidden, nor inside something hidden). */
export const visible = (sel: string) =>
  page.evaluate((s) => {
    const e = document.querySelector(s) as HTMLElement | null;
    return !!e && e.getClientRects().length > 0;
  }, sel);

/** Waits for a condition in the page, and says which when it does not come. */
export async function until(what: string, fn: string, timeout = 5000) {
  try {
    await page.waitForFunction(fn, { timeout, polling: 50 });
  } catch {
    throw new Error(`timed out waiting for ${what}`);
  }
}

export const untilText = (sel: string, want: string, timeout = 5000) =>
  until(
    `${sel} to say ${JSON.stringify(want)}`,
    `(() => { const e = document.querySelector(${JSON.stringify(sel)}); return !!e && e.innerText.trim() == ${JSON.stringify(want)} })()`,
    timeout,
  );

export const untilVisible = (sel: string, timeout = 5000) =>
  until(
    `${sel} to show`,
    `(() => { const e = document.querySelector(${JSON.stringify(sel)}); return !!e && e.getClientRects().length > 0 })()`,
    timeout,
  );

/** Sets a field the way typing would end (one input event), much faster than typing thousands of letters. */
export async function set(sel: string, v: string) {
  await page.$eval(
    sel,
    (e, v) => {
      const i = e as HTMLInputElement;
      i.value = v;
      i.dispatchEvent(new Event('input', { bubbles: true }));
    },
    v,
  );
}

/** Replaces what a field holds by typing, as a person would. */
export async function retype(sel: string, v: string) {
  await set(sel, '');
  await page.type(sel, v);
}

/** Picks an option of a select as a person would: the value changes, and change fires. */
export async function choose(sel: string, v: string) {
  await page.select(sel, v);
}

/** The PIN step, then the settings. */
export async function unlock(pin = PIN) {
  await open(LAN);
  await page.type('#pi', pin);
  await untilVisible('#sf');
}

export const lastPost = (path: string) => [...posts].reverse().find((p) => p.path == path);

/** Waits until a POST to `path` has gone, and gives its body. */
export async function posted(path: string, timeout = 5000): Promise<string> {
  const end = Date.now() + timeout;
  for (;;) {
    const p = lastPost(path);
    if (p) return p.body;
    if (Date.now() > end) throw new Error(`no POST to ${path}`);
    await Bun.sleep(25);
  }
}

/** The settings the mock device has stored, through the page's own door: /config on the hotspot, /unlock on the
 *  home network. */
export async function stored(port: string): Promise<Record<string, any>> {
  const r =
    port == AP
      ? await fetch(`${AP}/config`)
      : await fetch(`${LAN}/unlock`, {
          method: 'POST',
          headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
          body: `pin=${PIN}`,
        });
  return r.json();
}
