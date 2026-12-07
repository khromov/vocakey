// What the page must agree on with the firmware, read from the firmware's own headers when the page is built, so
// the two cannot drift: the service defaults the reset buttons put back, each field's limit, the phrases' count and
// shared space, and the keyboard layouts the firmware has. The page is built before every firmware build, so a
// header that changes reaches it at the next one.
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

export const ROOT = fileURLToPath(new URL('../..', import.meta.url));

// C source with its comments taken out, so that a #define or a table entry inside one is not read as real. String
// and character literals are stepped over whole: the default endpoint holds a "//".
const read = (path: string) =>
  readFileSync(join(ROOT, path), 'utf8').replace(
    /("(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*')|\/\*[\s\S]*?\*\/|\/\/[^\n]*/g,
    (_, literal) => literal ?? '',
  );

function define(text: string, name: string, file: string): string {
  const m = text.match(new RegExp(`^[ \\t]*#define\\s+${name}\\s+("(?:[^"\\\\]|\\\\.)*"|\\d+)`, 'm'));
  if (!m) throw new Error(`${file}: no #define ${name}`);
  return m[1].startsWith('"') ? JSON.parse(m[1]) : m[1];
}

export interface Device {
  url: string;
  model: string;
  phrasesMax: number;
  phrasesBytes: number;
  /** how many Bluetooth pairings a settings file may hold, and subscriptions each (core/bonds.h) */
  bondsMax: number;
  bondCccdsMax: number;
  /** maxlength of each field: its buffer in app_config_t, less the terminator */
  max: { ssid: number; pass: number; key: number; url: number; model: number; lang: number };
}

export function device(): Device {
  const cfgFile = 'main/config_store.h';
  const phFile = 'components/core/include/core/phrases.h';
  const bondsFile = 'components/core/include/core/bonds.h';
  const cfg = read(cfgFile);
  const ph = read(phFile);
  const bonds = read(bondsFile);
  const cap = (name: string) => Number(define(cfg, name, cfgFile)) - 1;
  return {
    url: define(cfg, 'CONFIG_DEFAULT_STT_URL', cfgFile),
    model: define(cfg, 'CONFIG_DEFAULT_STT_MODEL', cfgFile),
    phrasesMax: Number(define(ph, 'PHRASES_MAX', phFile)),
    phrasesBytes: Number(define(ph, 'PHRASES_BYTES_MAX', phFile)),
    bondsMax: Number(define(bonds, 'BONDS_MAX', bondsFile)),
    bondCccdsMax: Number(define(bonds, 'BOND_CCCDS_MAX', bondsFile)),
    max: {
      ssid: cap('CONFIG_SSID_CAP'),
      pass: cap('CONFIG_PASS_CAP'),
      key: cap('CONFIG_API_KEY_CAP'),
      url: cap('CONFIG_STT_URL_CAP'),
      model: cap('CONFIG_STT_MODEL_CAP'),
      lang: cap('CONFIG_STT_LANGUAGE_CAP'),
    },
  };
}

/** The layout names in keymap_layouts[] (components/core/keymap.c), in its order: what a save may choose. */
export function firmwareLayouts(): string[] {
  const dir = 'components/core';
  const names = new Map<string, string>();
  for (const f of readdirSync(join(ROOT, dir)).filter((f) => /^keymap_\w+\.c$/.test(f))) {
    const m = read(`${dir}/${f}`).match(/keymap_layout_t\s+(keymap_\w+)\s*=\s*\{[^}]*?\.name\s*=\s*"([^"]+)"/);
    if (m) names.set(m[1], m[2]);
  }
  const table = read(`${dir}/keymap.c`).match(/keymap_layouts\[\]\s*=\s*\{([^}]*)\}/);
  if (!table) throw new Error(`${dir}/keymap.c: no keymap_layouts[]`);
  return [...table[1].matchAll(/&(keymap_\w+)/g)].map(([, sym]) => {
    const name = names.get(sym);
    if (!name) throw new Error(`${dir}: no .name for ${sym}`);
    return name;
  });
}
