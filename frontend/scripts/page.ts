// The settings page the device serves, built: Bun's bundler compiles the Svelte app (src/main.ts, the components
// through bun-plugin-svelte) into one classic script and one stylesheet, and both go inline into src/shell.html.
// The result is main/settings_page.html, which the firmware embeds as it is (EMBED_FILES in main/CMakeLists.txt) and
// sends after the line that says which mode the page is in, `<!doctype html><html lang=en class=ap|lan>`
// (PAGE_TOP_* in main/provisioning.c).
//
// The shell's last script is plain ES3 and runs at load: where the app's script cannot run (a browser older than the
// bundle's syntax, or an error while it starts), the page would otherwise stay black, since <noscript> shows only
// with scripting off.
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { gzipSync } from 'node:zlib';
import * as acorn from 'acorn';
import type { BunPlugin } from 'bun';
import { SveltePlugin } from 'bun-plugin-svelte';
import { layoutValues } from '../src/lib/layouts.ts';
import { device, firmwareLayouts, ROOT } from './device.ts';

export const PAGE = join(ROOT, 'main/settings_page.html');
const HERE = join(ROOT, 'frontend');

export class PageError extends Error {}

// Svelte's runtime checks `if (DEV)` everywhere, DEV imported from esm-env, and a production bundle should hold none
// of what those guard (about a quarter of the script). Bun's bundler does not get there by itself: it resolves
// esm-env through its own "development" condition unless NODE_ENV was production when the process started, and even
// with DEV false it keeps the branches, since it does not carry a constant from one module into another. Within a
// module it does: so in Svelte's own files each esm-env import becomes constants, found in the module's syntax tree
// (acorn, the parser Svelte itself uses), and the branches go. Any other use of esm-env stops the build, so that a
// newer Svelte cannot bring its development code back unnoticed.
const ESM_ENV: Record<string, string> = { DEV: 'false', BROWSER: 'true', NODE: 'false' };

export function withoutEsmEnv(code: string, path: string): string {
  if (!code.includes('esm-env')) return code;
  const ast = acorn.parse(code, { ecmaVersion: 'latest', sourceType: 'module' });
  const edits: [start: number, end: number, text: string][] = [];
  for (const node of ast.body) {
    if (node.type == 'ImportDeclaration' && node.source.value == 'esm-env') {
      const consts = node.specifiers.map((s) => {
        const name = s.type == 'ImportSpecifier' && s.imported.type == 'Identifier' ? s.imported.name : '';
        if (!(name in ESM_ENV))
          throw new PageError(`${path}: an esm-env import this build does not know: ${code.slice(node.start, node.end)}`);
        return `const ${s.local.name} = ${ESM_ENV[name]};`;
      });
      edits.push([node.start, node.end, consts.join(' ')]);
    } else if ('source' in node && node.source && node.source.value == 'esm-env')
      throw new PageError(`${path}: esm-env used in a way this build does not know: ${code.slice(node.start, node.end)}`);
  }
  for (const [start, end, text] of edits.reverse()) code = code.slice(0, start) + text + code.slice(end);
  if (code.includes("'esm-env'") || code.includes('"esm-env"'))
    throw new PageError(`${path}: esm-env is still used after its imports were replaced`);
  return code;
}

// How many of Svelte's modules had their esm-env imports replaced, in the build under way: none means Svelte no
// longer switches its development code off this way, and the bundle would carry it unnoticed.
let rewritten = 0;
const svelteProduction: BunPlugin = {
  name: 'svelte-production',
  setup(build) {
    // Svelte's runtime modules; its .svelte.js ones go to bun-plugin-svelte (none of them use esm-env today).
    build.onLoad({ filter: /[\\/]node_modules[\\/]svelte[\\/]src[\\/].*\.js$/ }, async ({ path }) => {
      if (path.endsWith('.svelte.js')) return undefined;
      const text = await Bun.file(path).text();
      const contents = withoutEsmEnv(text, path);
      if (contents != text) rewritten++;
      return { contents, loader: 'js' };
    });
  },
};

/** The page, and a line saying how big it is. Throws PageError with what to fix. */
export async function buildPage(): Promise<{ page: string; report: string }> {
  // The layouts the page offers are the layouts the firmware has, in any order: a save naming one the firmware
  // lacks is refused, and one the page leaves out cannot be chosen.
  const firmware = firmwareLayouts();
  const offered = layoutValues();
  const missing = firmware.filter((l) => !offered.includes(l));
  const extra = offered.filter((l) => !firmware.includes(l));
  const twice = offered.filter((l, i) => offered.indexOf(l) != i);
  if (missing.length || extra.length || twice.length)
    throw new PageError(
      'frontend/src/lib/layouts.ts and keymap_layouts[] in components/core/keymap.c disagree:' +
        (missing.length ? ` the page lacks ${missing.join(', ')};` : '') +
        (extra.length ? ` the firmware lacks ${extra.join(', ')};` : '') +
        (twice.length ? ` the page lists ${twice.join(', ')} twice;` : ''),
    );

  // bun-plugin-svelte compiles components with hot-reload code unless NODE_ENV says production.
  process.env.NODE_ENV = 'production';
  rewritten = 0;
  const result = await Bun.build({
    entrypoints: [join(HERE, 'src/main.ts')],
    target: 'browser',
    format: 'iife',
    minify: true,
    define: { __DEVICE__: JSON.stringify(device()), 'process.env.NODE_ENV': '"production"' },
    plugins: [svelteProduction, SveltePlugin({ compilerOptions: { runes: true } })],
    throw: false,
  });
  if (!result.success) throw new PageError(result.logs.map(String).join('\n'));
  if (!rewritten)
    throw new PageError(
      "no Svelte module imported esm-env, so its development code may be in the bundle: see how this Svelte " +
        'switches it off, and teach scripts/page.ts (svelteProduction)',
    );

  // The device serves this one file and nothing else (every other path gets the page again), so anything the
  // bundler made beside the script and the stylesheet (an asset, a split-off chunk) would be missing there.
  const scripts = result.outputs.filter((o) => o.path.endsWith('.js'));
  const sheets = result.outputs.filter((o) => o.path.endsWith('.css'));
  const stray = result.outputs.filter((o) => !scripts.includes(o) && !sheets.includes(o));
  if (scripts.length != 1 || sheets.length > 1 || stray.length)
    throw new PageError(
      `the bundle is ${result.outputs.map((o) => o.path).join(', ')}, not one script and one stylesheet: ` +
        'the device can serve only the one page, so inline it',
    );
  const js = (await scripts[0].text()).trim();
  const css = sheets.length ? (await sheets[0].text()).trim() : '';

  // The script and the stylesheet go into the page as they are, so nothing in them may end their element early or
  // change how the browser reads it. In a script that is `</script`, and `<script`: after a `<!--` (Svelte's
  // runtime holds one, in "<!---->"), that would make the parser read past the real end.
  for (const [what, text, bad] of [
    ['script', js, /<\/?script/i],
    ['stylesheet', css, /<\/style/i],
  ] as const) {
    const m = text.match(bad);
    if (m) throw new PageError(`the ${what} holds ${JSON.stringify(m[0])}, which would break it out of its element`);
  }

  const shell = readFileSync(join(HERE, 'src/shell.html'), 'utf8');
  for (const marker of ['<style>/*app.css*/</style>', '<script>/*app.js*/</script>'])
    if (shell.split(marker).length != 2) throw new PageError(`src/shell.html must hold ${marker} once`);
  const page =
    shell
      .split('\n')
      .map((l) => l.trim())
      .filter(Boolean)
      .join('')
      .replace('<style>/*app.css*/</style>', () => `<style>${css}</style>`)
      .replace('<script>/*app.js*/</script>', () => `<script>${js}</script>`) + '\n';

  const kb = (n: number) => `${(n / 1024).toFixed(1)} KB`;
  const report =
    `${kb(Buffer.byteLength(page))} (script ${kb(Buffer.byteLength(js))}, stylesheet ${kb(Buffer.byteLength(css))}; ` +
    `${kb(gzipSync(page, { level: 9 }).length)} gzipped)`;
  return { page, report };
}

/** Writes the page where the firmware build takes it, only if it changed (the firmware build re-embeds and relinks
 *  whenever the file is newer). Says whether it wrote. */
export function writePage(page: string): boolean {
  let before = '';
  try {
    before = readFileSync(PAGE, 'utf8');
  } catch {}
  if (before == page) return false;
  writeFileSync(PAGE, page);
  return true;
}
