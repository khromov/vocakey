// Drive the settings page in Chrome, over the DevTools protocol, one command at a time: for testing it by hand or
// by an agent, on the mock device (tools/preview_portal.py) or on a real one.
//
//   bun tools/cdp.ts serve [--port 9444] [--profile DIR] [--secrets FILE] [--headed]
//       starts Chrome and keeps it; the other commands talk to it. Leave it running (in the background).
//   bun tools/cdp.ts [--port 9444] COMMAND [ARGS...]     (or CDP_PORT=9444)
//
// Commands (SEL is a CSS selector; URL may be `device`, `mock-ap` or `mock-lan`):
//   open URL                 go there, and wait for the page to load
//   reload | back            the browser's own
//   text [SEL]               what the page (or SEL) shows, as text
//   html SEL                 SEL's markup
//   value SEL                a field's value
//   visible SEL              whether SEL is shown
//   click SEL | focus SEL    as a person would
//   type SEL TEXT            type into SEL, a key at a time
//   set SEL TEXT             replace SEL's value at once (one input event)
//   select SEL VALUE         pick an option
//   press KEY                a key, as puppeteer names it (Enter, Tab, Backspace...)
//   wait SEL [MS]            until SEL shows
//   waittext SEL TEXT [MS]   until SEL says TEXT
//   eval JS                  run JS in the page; prints the result as JSON
//   shot FILE [--full]       a PNG of the page, secrets masked
//   console [--clear]        the page's console messages and errors so far
//   net [--clear]            the requests so far: method, path, status, the body sent and a JSON answer
//   viewport W H             the window's size (default 420 x 900, a phone)
//   seed-pin                 remember the device's PIN in this browser, as the page would after an unlock
//   type-pin                 type the device's PIN into the PIN boxes
//   url                      where the page is
//   stop                     close Chrome and this server
//
// The secrets file (JSON, never in the repo) says where the real device is and its PIN: {"host": "...", "pin":
// "..."}. Everything this prints goes through a filter first, which replaces the PIN, the device's address, and
// the Wi-Fi network, Wi-Fi password and API key that the device itself sends (/unlock, /config) with «labels»; a
// screenshot of the device's page has those fields covered. It is a guard against showing them by accident, not a
// wall: whatever runs commands here can still ask for them on purpose.
//
// The server answers only this tool's own client: a request must carry the token the server writes, readable by
// this user only, at start, and none that a browser sends (an Origin header, another Host) is taken. Without that,
// any web page open meanwhile could post a command (`eval` in the unlocked device page) to 127.0.0.1.
import { existsSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import puppeteer, { type Browser, type HTTPResponse, type KeyInput, type Page } from 'puppeteer-core';

const argv = process.argv.slice(2);
function option(name: string, fallback?: string): string | undefined {
  const i = argv.indexOf(name);
  if (i < 0) return fallback;
  const v = argv[i + 1];
  argv.splice(i, 2);
  return v;
}
function flag(name: string): boolean {
  const i = argv.indexOf(name);
  if (i >= 0) argv.splice(i, 1);
  return i >= 0;
}

const PORT = Number(option('--port', process.env.CDP_PORT || '9444'));
const MOCK = Number(process.env.MOCK_PORT || 4174);
const TOKEN_FILE = join(tmpdir(), `vocakey-cdp-${PORT}.token`);

if (argv[0] == 'serve') {
  argv.shift();
  await serve();
} else {
  await client();
}

// ------------------------------------------------------------------ the client: one command, one request

async function client() {
  if (!argv.length) {
    console.log(readFileSync(new URL(import.meta.url), 'utf8').split('\nimport ')[0].replace(/^\/\/ ?/gm, ''));
    process.exit(2);
  }
  let r: Response;
  let token = '';
  try {
    token = readFileSync(TOKEN_FILE, 'utf8');
  } catch {}
  try {
    r = await fetch(`http://127.0.0.1:${PORT}/`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', 'X-Cdp-Token': token },
      body: JSON.stringify(argv),
    });
  } catch {
    console.error(`nothing on port ${PORT}: start it with \`bun tools/cdp.ts serve --port ${PORT}\``);
    process.exit(1);
  }
  if (r.status == 403) {
    console.error(`the server on port ${PORT} refused: its token is not ${TOKEN_FILE}'s (another user's server?)`);
    process.exit(1);
  }
  const { ok, out } = (await r.json()) as { ok: boolean; out: string };
  if (out) (ok ? console.log : console.error)(out);
  process.exit(ok ? 0 : 1);
}

// ------------------------------------------------------------------ the server: Chrome, and what it saw

interface Secrets {
  host?: string;
  pin?: string;
}

async function serve() {
  const secretsFile = option('--secrets', process.env.CDP_SECRETS);
  const profile = option('--profile', join(tmpdir(), `vocakey-cdp-${PORT}`))!;
  const headed = flag('--headed');
  const given: Secrets = secretsFile && existsSync(secretsFile) ? JSON.parse(readFileSync(secretsFile, 'utf8')) : {};
  const deviceOrigin = given.host ? `http://${given.host}` : '';

  // What to hide: value -> label. The device's answers add to it as they arrive.
  const secrets = new Map<string, string>();
  const hide = (v: unknown, label: string) => {
    if (typeof v == 'string' && v.length >= 3) secrets.set(v, label);
  };
  hide(given.pin, '«pin»');
  hide(given.host, '«device»');

  function redact(text: string): string {
    const forms: [string, string][] = [];
    for (const [s, label] of secrets) {
      forms.push([s, label], [encodeURIComponent(s), label], [JSON.stringify(s).slice(1, -1), label]);
      forms.push([encodeURIComponent(s).replace(/%20/g, '+'), label]);
    }
    forms.sort((a, b) => b[0].length - a[0].length);
    for (const [s, label] of forms) if (s) text = text.split(s).join(label);
    return text;
  }

  const browser: Browser = await puppeteer.launch({
    executablePath: chrome(),
    headless: !headed,
    userDataDir: profile,
    defaultViewport: { width: 420, height: 900 },
    args: ['--no-first-run', '--no-default-browser-check'],
  });
  const page: Page = (await browser.pages())[0] || (await browser.newPage());

  type Logged = { method: string; url: string; status?: number; sent?: string; answer?: string };
  let consoleLog: string[] = [];
  let net: Logged[] = [];
  page.on('console', (m) => consoleLog.push(`${m.type()}: ${m.text()}`));
  page.on('pageerror', (e) => consoleLog.push(`pageerror: ${e}`));
  page.on('requestfailed', (r) => consoleLog.push(`requestfailed: ${r.method()} ${r.url()} ${r.failure()?.errorText}`));
  page.on('request', (r) => {
    if (r.resourceType() == 'document' || r.resourceType() == 'xhr' || r.resourceType() == 'fetch')
      net.push({ method: r.method(), url: r.url(), sent: r.postData() });
  });
  page.on('response', async (res: HTTPResponse) => {
    const req = res.request();
    const entry = net.find((n) => n.url == req.url() && n.status == null); // the oldest still waiting
    if (entry) entry.status = res.status();
    if (!/json/.test(res.headers()['content-type'] || '')) return;
    let body = '';
    try {
      body = await res.text();
    } catch {
      return;
    }
    if (entry) entry.answer = body.length > 2000 ? body.slice(0, 2000) + '…' : body;
    // The device's settings: learn what to hide before anything shows them.
    if (deviceOrigin && res.url().startsWith(deviceOrigin + '/') && /\/(unlock|config)$/.test(new URL(res.url()).pathname)) {
      try {
        const c = JSON.parse(body);
        hide(c.ssid, '«ssid»');
        hide(c.pass, '«wifi-password»');
        // Every profile's key (and, from firmware before profiles, the one key)
        hide(c.key, '«api-key»');
        if (Array.isArray(c.profiles)) c.profiles.forEach((p: any, k: number) => hide(p?.key, k ? `«api-key-${k + 1}»` : '«api-key»'));
      } catch {}
    }
  });

  const where = (u: string) =>
    u == 'device' ? (deviceOrigin ? deviceOrigin + '/' : fail('no device: start with --secrets FILE')) :
    u == 'mock-ap' ? `http://127.0.0.1:${MOCK}/` :
    u == 'mock-lan' ? `http://127.0.0.1:${MOCK + 1}/` : u;

  // Covers what must not show, for a screenshot: the fields that hold secrets, the PIN boxes, and any text that
  // holds one. Undone after the picture.
  async function mask() {
    const onDevice = !!deviceOrigin && page.url().startsWith(deviceOrigin);
    await page.evaluate(
      (values: string[], onDevice: boolean) => {
        const boxes: DOMRect[] = [];
        const hit = (t: string) => values.some((s) => t.includes(s));
        document.querySelectorAll('input, select, textarea').forEach((e) => {
          const el = e as HTMLInputElement;
          if (hit(el.value) || (onDevice && (['ssid', 'pass', 'pi'].includes(el.id) || /^key\d?$/.test(el.id)))) boxes.push(el.getBoundingClientRect());
        });
        if (onDevice) document.querySelectorAll('#bx').forEach((e) => boxes.push(e.getBoundingClientRect()));
        const w = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
        while (w.nextNode()) {
          const n = w.currentNode as Text;
          if (!hit(n.data)) continue;
          const r = document.createRange();
          r.selectNodeContents(n);
          for (const b of Array.from(r.getClientRects())) boxes.push(b);
        }
        const root = document.createElement('div');
        root.id = '__cdp_mask';
        root.style.cssText = 'position:absolute;left:0;top:0;pointer-events:none;z-index:2147483647';
        for (const b of boxes) {
          if (!b.width && !b.height) continue;
          const d = document.createElement('div');
          d.style.cssText = `position:absolute;left:${b.left + scrollX}px;top:${b.top + scrollY}px;width:${b.width}px;height:${b.height}px;background:#6b6b6b;border-radius:6px`;
          root.appendChild(d);
        }
        document.documentElement.appendChild(root);
      },
      [...secrets.keys()],
      onDevice,
    );
  }

  async function run(cmd: string, a: string[]): Promise<string> {
    const need = (n: number) => {
      if (a.length < n) fail(`${cmd}: needs ${n} argument${n > 1 ? 's' : ''}`);
    };
    switch (cmd) {
      case 'open':
        need(1);
        await page.goto(where(a[0]), { waitUntil: 'load' });
        return page.url();
      case 'reload':
        await page.reload({ waitUntil: 'load' });
        return page.url();
      case 'back':
        await page.goBack({ waitUntil: 'load' });
        return page.url();
      case 'url':
        return page.url();
      case 'text':
        return page.$eval(a[0] || 'body', (e) => (e as HTMLElement).innerText);
      case 'html':
        need(1);
        return page.$eval(a[0], (e) => e.outerHTML);
      case 'value':
        need(1);
        return page.$eval(a[0], (e) => (e as HTMLInputElement).value);
      case 'visible':
        need(1);
        return String(await page.evaluate((s) => !!document.querySelector(s)?.getClientRects().length, a[0]));
      case 'click':
        need(1);
        await page.click(a[0]);
        return '';
      case 'focus':
        need(1);
        await page.focus(a[0]);
        return '';
      case 'type':
        need(2);
        await page.type(a[0], a[1]);
        return '';
      case 'set':
        need(2);
        await page.$eval(
          a[0],
          (e, v) => {
            (e as HTMLInputElement).value = v;
            e.dispatchEvent(new Event('input', { bubbles: true }));
          },
          a[1],
        );
        return '';
      case 'select':
        need(2);
        return (await page.select(a[0], a[1])).join(',');
      case 'press':
        need(1);
        await page.keyboard.press(a[0] as KeyInput);
        return '';
      case 'wait':
        need(1);
        await page.waitForFunction((s) => !!document.querySelector(s)?.getClientRects().length, { timeout: Number(a[1] || 5000), polling: 50 }, a[0]);
        return '';
      case 'waittext':
        need(2);
        await page.waitForFunction(
          (s, t) => (document.querySelector(s) as HTMLElement | null)?.innerText.trim() == t,
          { timeout: Number(a[2] || 5000), polling: 50 },
          a[0],
          a[1],
        );
        return '';
      case 'eval':
        need(1);
        return JSON.stringify(await page.evaluate(a.join(' ')), null, 1) ?? 'undefined';
      case 'shot': {
        need(1);
        await mask();
        try {
          await page.screenshot({ path: a[0] as `${string}.png`, fullPage: a.includes('--full') });
        } finally {
          await page.evaluate(() => document.getElementById('__cdp_mask')?.remove());
        }
        return a[0];
      }
      case 'console': {
        const out = consoleLog.join('\n');
        if (a.includes('--clear')) consoleLog = [];
        return out;
      }
      case 'net': {
        const out = net
          .map((n) => {
            const u = new URL(n.url);
            return `${n.method} ${u.origin == deviceOrigin ? 'device' : u.host}${u.pathname} -> ${n.status ?? '…'}` +
              (n.sent != null ? `\n  sent: ${n.sent}` : '') + (n.answer ? `\n  answer: ${n.answer}` : '');
          })
          .join('\n');
        if (a.includes('--clear')) net = [];
        return out;
      }
      case 'viewport':
        need(2);
        await page.setViewport({ width: Number(a[0]), height: Number(a[1]) });
        return '';
      case 'seed-pin':
        if (!deviceOrigin || !given.pin) fail('seed-pin: the secrets file has no host and pin');
        if (!page.url().startsWith(deviceOrigin)) await page.goto(deviceOrigin + '/', { waitUntil: 'load' });
        await page.evaluate((p) => localStorage.setItem('taptalk.pin', p), given.pin!);
        return 'the PIN is remembered for the device: `open device` goes straight in';
      case 'type-pin':
        if (!given.pin) fail('type-pin: the secrets file has no pin');
        await page.type('#pi', given.pin!);
        return '';
      case 'stop':
        setTimeout(async () => {
          await browser.close();
          process.exit(0);
        }, 50);
        return 'stopped';
      default:
        fail(`no command ${cmd}; run without arguments for the list`);
    }
  }

  const token = crypto.randomUUID();
  // A fresh file, so that its mode is ours: writing over an existing one keeps that one's mode.
  rmSync(TOKEN_FILE, { force: true });
  writeFileSync(TOKEN_FILE, token, { mode: 0o600, flag: 'wx' });
  Bun.serve({
    hostname: '127.0.0.1',
    port: PORT,
    async fetch(req) {
      if (
        req.headers.get('x-cdp-token') !== token ||
        req.headers.has('origin') ||
        req.headers.get('host') !== `127.0.0.1:${PORT}`
      )
        return new Response('forbidden', { status: 403 });
      const [cmd, ...a] = (await req.json()) as string[];
      try {
        return Response.json({ ok: true, out: redact(String(await run(cmd, a))) });
      } catch (e) {
        return Response.json({ ok: false, out: redact(String(e instanceof Error ? e.message : e)) });
      }
    },
  });
  console.log(`ready on port ${PORT}: Chrome ${headed ? 'in a window' : 'headless'}, profile ${profile}` +
    (deviceOrigin ? ', with a device' : ', no device (no --secrets)'));
}

function fail(msg: string): never {
  throw new Error(msg);
}

function chrome(): string {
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
