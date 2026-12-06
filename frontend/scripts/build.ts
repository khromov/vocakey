// Builds the settings page the device serves: Vite compiles the Svelte app into one script and one stylesheet
// (dist/), and this puts both inline into index.html's shell, which becomes main/settings_page.html. The firmware
// embeds that file as it is (EMBED_FILES in main/CMakeLists.txt) and sends it after the line that says which
// mode the page is in, `<!doctype html><html lang=en class=ap|lan>` (PAGE_TOP_* in main/provisioning.c); so the
// shell's own first line, which stands in for that one while developing, is left out.
//
// The shell's last script is plain ES3 and runs at load: where the app's script cannot run (a browser older than
// the build's target, or an error while it starts), the page would otherwise stay black, since <noscript> shows
// only with scripting off.
//
//   bun run build    build, and write main/settings_page.html
//   bun run check    build, and fail if main/settings_page.html is not what the build makes (CI runs this)
import { readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { gzipSync } from 'node:zlib';
import { build } from 'vite';
import { layoutValues } from '../src/lib/layouts.ts';
import { firmwareLayouts, ROOT } from './device.ts';

const PAGE = join(ROOT, 'main/settings_page.html');
const HERE = join(ROOT, 'frontend');
const check = process.argv.includes('--check');

function fail(msg: string): never {
  console.error(`error: ${msg}`);
  process.exit(1);
}

// The layouts the page offers are the layouts the firmware has, in any order: a save naming one the firmware
// lacks is refused, and one the page leaves out cannot be chosen.
const firmware = firmwareLayouts();
const missing = firmware.filter((l) => !layoutValues().includes(l));
const extra = layoutValues().filter((l) => !firmware.includes(l));
if (missing.length || extra.length)
  fail(
    'frontend/src/lib/layouts.ts and keymap_layouts[] in components/core/keymap.c disagree:' +
      (missing.length ? ` the page lacks ${missing.join(', ')};` : '') +
      (extra.length ? ` the firmware lacks ${extra.join(', ')};` : ''),
  );

await build({ root: HERE, logLevel: 'warn' });
// The device serves this one file and nothing else (every other path gets the page again), so anything Vite wrote
// beside the script and the stylesheet (an image too big to inline, a split-off chunk) would be missing there.
const stray = readdirSync(join(HERE, 'dist')).filter((f) => f != 'app.js' && f != 'app.css');
if (stray.length) fail(`the build wrote ${stray.join(', ')} besides app.js and app.css; the device cannot serve it: inline it`);
const js = readFileSync(join(HERE, 'dist/app.js'), 'utf8').trim();
const css = readFileSync(join(HERE, 'dist/app.css'), 'utf8').trim();

// The script and the stylesheet go into the page as they are, so nothing in them may end their element early or
// change how the browser reads it. In a script that is `</script`, and `<script`: after a `<!--` (Svelte's runtime
// holds one, in "<!---->"), that would make the parser read past the real end.
for (const [what, text, bad] of [
  ['script', js, /<\/?script/i],
  ['stylesheet', css, /<\/style/i],
] as const) {
  const m = text.match(bad);
  if (m) fail(`the ${what} holds ${JSON.stringify(m[0])}, which would break it out of its element`);
}

const shell = readFileSync(join(HERE, 'index.html'), 'utf8').split('\n');
if (!/^<!doctype html><html lang=en class=ap>$/.test(shell[0]))
  fail('index.html must start with the line the device sends ahead of the page');
const entry = '<script type=module src=/src/main.ts></script>';
let page = shell
  .slice(1)
  .map((l) => l.trim())
  .filter(Boolean)
  .join('');
if (!page.includes(entry) || !page.includes('<body>')) fail(`index.html must have <body> and ${entry}`);
page = page.replace('<body>', () => `<style>${css}</style><body>`).replace(entry, () => `<script>${js}</script>`) + '\n';

const size = (s: string) => Buffer.byteLength(s);
const kb = (n: number) => `${(n / 1024).toFixed(1)} KB`;
const report = `${kb(size(page))} (script ${kb(size(js))}, stylesheet ${kb(size(css))}; ${kb(gzipSync(page, { level: 9 }).length)} gzipped)`;

if (check) {
  let committed = '';
  try {
    committed = readFileSync(PAGE, 'utf8');
  } catch {}
  if (committed != page)
    fail('main/settings_page.html is not what frontend/ builds. Run `bun run build` in frontend/ and commit it.');
  console.log(`main/settings_page.html is up to date: ${report}`);
} else {
  writeFileSync(PAGE, page);
  console.log(`main/settings_page.html: ${report}`);
}
