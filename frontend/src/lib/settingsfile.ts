// The settings file: everything the device has stored, as JSON, to keep or to set a device up from. Built here from
// what the device answers (/config on the hotspot, /unlock on the home network), and read back here: the device
// never sees the file, only the form a save sends, which it checks as it checks any other.
//
// A file is untrusted input (anyone can write one, or change one), so reading it checks every value: its type, its
// length in bytes as the device counts them, and that it is one of the values the device has. A file that fails is
// refused whole, with what failed. A choice this firmware does not have (a keyboard layout added later, say) is the
// one exception: the rest is taken, and that setting stays as it is, with a note.
import type { Stored } from './device';
import { tidy, used, utf8 } from './phrases';

export const FORMAT = 'vocakey-settings';
export const VERSION = 1;

/** The Send key's names, in send_key_t's order (main/config_store.h): the index is what the form sends. */
export const SEND_KEYS = ['enter', 'cmd-enter', 'ctrl-enter', 'shift-enter'];
/** Rotation's names, and orient_t's stored values (2 and 3 are retired). */
export const ROTATIONS: Record<string, number> = { upright: 0, 'upside-down': 1, auto: 4 };

/** The device's own preferences (ui_prefs_t), as /config sends them and a save takes them: brightness 0-8,
 *  always on, the seconds before the screen dims (0: never; else 15-300), the tones' volume 0-100, Bluetooth on. */
export interface Prefs {
  bright: number;
  aon: number;
  dim: number;
  beep: number;
  ble: number;
}

/** The file, as written. */
export interface SettingsFile {
  format: string;
  version: number;
  device: string;
  firmware: string;
  exported: string;
  wifi: { network: string; password: string };
  transcription: { endpoint: string; model: string; language: string; apiKey: string; acceptAnyCertificate: boolean };
  keyboard: { layout: string; sendKey: string };
  phrases: string[];
  display: { rotation: string; brightness: number; alwaysOn: boolean; dimAfterSeconds: number };
  sound: { volume: number };
  /** identity and pairings only when the person chose to include the pairings */
  bluetooth: { on: boolean; identity?: string; pairings?: string[] };
  updates: { withoutAsking: boolean };
}

/** The Bluetooth pairings, as POST /bonds answers: the address the computers know this keyboard by, and a line
 *  for each pairing (core/bonds.h). */
export interface Pairings {
  identity: string;
  pairings: string[];
  /** /bonds only, never in a file: how many pairings the device has that a file cannot hold */
  left?: number;
}

/** A file, read and checked: what the form takes. A null choice is one this firmware does not have: keep the
 *  form's. */
export interface Imported {
  device: string;
  firmware: string;
  exported: string;
  ssid: string;
  pass: string;
  url: string;
  model: string;
  lang: string;
  key: string;
  insecure: boolean;
  unasked: boolean;
  layout: string | null;
  sendkey: string | null;
  orient: string | null;
  phrases: string[];
  prefs: Prefs;
  /** the file's pairings, if it has any */
  bonds: Pairings | null;
}

/** What the device allows, which a file is checked against (DEVICE and the layout list, in the page). */
export interface Limits {
  max: { ssid: number; pass: number; key: number; url: number; model: number; lang: number };
  phrasesMax: number;
  phrasesBytes: number;
  bondsMax: number;
  bondCccdsMax: number;
  layouts: string[];
  /** the endpoint and model a device with nothing stored uses */
  url: string;
  model: string;
}

/** "vocakey-A1B2-settings.json", from the device's name ("VocaKey-A1B2"); without the name if it has none. */
export function fileName(id: string | undefined): string {
  const m = /^VocaKey-([0-9A-F]{4})$/.exec(id || '');
  return m ? `vocakey-${m[1]}-settings.json` : 'vocakey-settings.json';
}

/** The address computers know the keyboard by, as the device writes it (bond_id_to_text). */
export const IDENTITY = /^(public|random) [0-9A-F]{2}(:[0-9A-F]{2}){5}$/;

/** One pairing's line, as the device writes it (bond_to_text in components/core/bonds.c): the grammar only. The
 *  device reads each again before it stores anything, and checks what the values mean. */
export function pairingRule(limits: Limits): RegExp {
  const keys = '[0-9a-f]{2}-[0-9a-f]{2}-[0-9a-f]{4}-[0-9a-f]{16}-[0-9a-f]{32}-[0-9a-f]{32}-[0-9a-f]{32}-[0-9a-f]{8}';
  const cccd = '[0-9a-f]{4}-[0-9a-f]{4}-[01]';
  return new RegExp(
    `^b1\\.[pr][0-9a-f]{12}\\.${keys}\\.${keys}\\.(${cccd}(_${cccd}){0,${limits.bondCccdsMax - 1}})?\\.([0-9a-f]{2})?$`,
  );
}

/** What /bonds answered, checked; null if it is not that. */
export function readPairings(j: unknown, limits: Limits): Pairings | null {
  const rule = pairingRule(limits);
  if (!isObject(j) || typeof j.id != 'string' || !IDENTITY.test(j.id) || !Array.isArray(j.pairings)) return null;
  if (j.pairings.length > limits.bondsMax || !j.pairings.every((p: unknown) => typeof p == 'string' && rule.test(p)))
    return null;
  const left = typeof j.left == 'number' && Number.isInteger(j.left) && j.left > 0 ? j.left : 0;
  return { identity: j.id, pairings: j.pairings.slice(), left };
}

/** The file for what the device answered, or a message if the answer lacks something it must have (a cut-off or
 *  garbled one): a file must never hold less than the device has. With `bonds`, the pairings too. */
export function toFile(c: Stored, limits: Limits, now: Date, bonds?: Pairings): SettingsFile | string {
  const p = c.prefs;
  const n = (v: unknown) => typeof v == 'number' && Number.isInteger(v);
  if (
    typeof c.ssid != 'string' ||
    typeof c.pass != 'string' ||
    typeof c.key != 'string' ||
    !Array.isArray(c.phrases) ||
    !p ||
    ![p.bright, p.aon, p.dim, p.beep, p.ble].every(n)
  )
    return 'The device’s answer was incomplete. Try again.';
  // A device that was never set up: a file of it could not be imported (a network is needed).
  if (!c.ssid) return 'Nothing to export yet: save the settings first.';
  const rotation = Object.keys(ROTATIONS).find((k) => ROTATIONS[k] == (c.orient || 0)) || 'upright';
  return {
    format: FORMAT,
    version: VERSION,
    device: c.id || '',
    firmware: c.fw || '',
    exported: now.toISOString(),
    wifi: { network: c.ssid, password: c.pass },
    transcription: {
      // Empty is what a device that was never given one stores: it means the default, which the file spells out.
      endpoint: c.url || limits.url,
      model: c.model || limits.model,
      language: c.lang || '',
      apiKey: c.key,
      acceptAnyCertificate: !!c.insecure,
    },
    keyboard: { layout: c.layout || 'us', sendKey: SEND_KEYS[c.sendkey || 0] || 'enter' },
    phrases: c.phrases.slice(),
    display: { rotation, brightness: p.bright, alwaysOn: !!p.aon, dimAfterSeconds: p.dim },
    sound: { volume: p.beep },
    bluetooth: bonds ? { on: !!p.ble, identity: bonds.identity, pairings: bonds.pairings } : { on: !!p.ble },
    updates: { withoutAsking: !!c.unasked },
  };
}

/** The file as it is saved: indented, so that a person can read it. */
export function fileText(f: SettingsFile): string {
  return JSON.stringify(f, null, 2) + '\n';
}

/** Read no further than this: the largest real file is about 45 KB (ten phrases of 4,000 bytes, as \u escapes). */
export const TEXT_MAX = 256 * 1024;

class Bad extends Error {}

const ASCII = /^[!-~]*$/; // printable ASCII, no space: what the device takes for the key, the model and the language
const URL_RULE = /^https?:\/\/[!-?A-~]+$/; // the device's own rule: http:// or https://, printable ASCII, no '@'

/** Reads a file and checks it. Either the values for the form, with notes on what was left as it is, or why the
 *  file cannot be taken. */
export function readFile(
  text: string,
  limits: Limits,
): { file: Imported; notes: string[] } | { error: string } {
  if (text.length > TEXT_MAX) return { error: 'This file is too large to be a VocaKey settings file.' };
  let j: unknown;
  try {
    j = JSON.parse(text.replace(/^﻿/, ''));
  } catch {
    return { error: 'This is not a VocaKey settings file.' };
  }
  if (!isObject(j) || j.format !== FORMAT) return { error: 'This is not a VocaKey settings file.' };
  if (typeof j.version != 'number' || !Number.isInteger(j.version) || j.version < 1)
    return { error: 'This settings file has no version this page knows.' };
  if (j.version > VERSION)
    return {
      error: `This settings file is from newer firmware (format version ${j.version}). Update this device, then import it again.`,
    };
  const notes: string[] = [];
  try {
    const wifi = section(j, 'wifi');
    const tr = section(j, 'transcription');
    const kb = section(j, 'keyboard');
    const di = section(j, 'display');
    const so = section(j, 'sound');
    const bt = section(j, 'bluetooth');
    const up = section(j, 'updates');
    const m = limits.max;

    const url = str(tr, 'transcription.endpoint', m.url);
    if (!URL_RULE.test(url)) throw new Bad('transcription.endpoint must be an http:// or https:// address, with no spaces or @');
    const model = str(tr, 'transcription.model', m.model);
    if (!model || !ASCII.test(model)) throw new Bad('transcription.model must be a model name, with no spaces');
    const lang = str(tr, 'transcription.language', m.lang);
    if (!ASCII.test(lang)) throw new Bad('transcription.language must be a code such as en, with no spaces');
    const key = str(tr, 'transcription.apiKey', m.key);
    if (!ASCII.test(key)) throw new Bad('transcription.apiKey must have no spaces');
    const ssid = str(wifi, 'wifi.network', m.ssid);
    if (!ssid) throw new Bad('wifi.network is empty');

    const layout = str(kb, 'keyboard.layout', 16);
    const sendKey = str(kb, 'keyboard.sendKey', 16);
    const rotation = str(di, 'display.rotation', 16);
    const known = (ok: boolean, what: string, v: string) => {
      if (!ok) notes.push(`This firmware has no ${what} “${v}”: the one set here stays.`);
      return ok;
    };

    if (!Array.isArray(j.phrases)) throw new Bad('phrases must be a list');
    if (j.phrases.length > limits.phrasesMax) throw new Bad(`phrases has more than ${limits.phrasesMax}`);
    const phrases: string[] = [];
    j.phrases.forEach((v: unknown, i: number) => {
      if (typeof v != 'string') throw new Bad(`phrases[${i}] must be text`);
      if (utf8(v) > limits.phrasesBytes) throw new Bad(`phrases[${i}] is too long`);
      const t = tidy(v); // as the device would keep it: a line break a space, not dropped by the field
      if (t) phrases.push(t);
    });
    if (used(phrases) > limits.phrasesBytes) throw new Bad('the phrases are too long together');

    const dim = int(di, 'display.dimAfterSeconds', 0, 300);
    if (dim > 0 && dim < 15) throw new Bad('display.dimAfterSeconds must be 0 (never) or 15 to 300');

    // The pairings: both the address and the list, or neither.
    let bonds: Pairings | null = null;
    if ('identity' in bt || 'pairings' in bt) {
      const identity = str(bt, 'bluetooth.identity', 24);
      if (!IDENTITY.test(identity)) throw new Bad('bluetooth.identity must be an address such as public C4:DE:E2:12:34:56');
      if (!Array.isArray(bt.pairings)) throw new Bad('bluetooth.pairings must be a list');
      if (bt.pairings.length > limits.bondsMax) throw new Bad(`bluetooth.pairings has more than ${limits.bondsMax}`);
      const rule = pairingRule(limits);
      bt.pairings.forEach((p: unknown, i: number) => {
        if (typeof p != 'string' || !rule.test(p)) throw new Bad(`bluetooth.pairings[${i}] is not a pairing`);
      });
      bonds = { identity, pairings: bt.pairings.slice() };
    }

    const file: Imported = {
      device: str(j, 'device', 32),
      firmware: str(j, 'firmware', 64),
      exported: str(j, 'exported', 40),
      ssid,
      pass: str(wifi, 'wifi.password', m.pass),
      url,
      model,
      lang,
      key,
      // Only an https:// endpoint has a certificate to accept.
      insecure: bool(tr, 'transcription.acceptAnyCertificate') && url.slice(0, 8) == 'https://',
      unasked: bool(up, 'updates.withoutAsking'),
      layout: known(limits.layouts.includes(layout), 'keyboard layout', layout) ? layout : null,
      sendkey: known(SEND_KEYS.includes(sendKey), 'Send key', sendKey) ? String(SEND_KEYS.indexOf(sendKey)) : null,
      orient: known(Object.prototype.hasOwnProperty.call(ROTATIONS, rotation), 'rotation', rotation) ? String(ROTATIONS[rotation]) : null,
      phrases,
      prefs: {
        bright: int(di, 'display.brightness', 0, 8),
        aon: bool(di, 'display.alwaysOn') ? 1 : 0,
        dim,
        beep: int(so, 'sound.volume', 0, 100),
        ble: bool(bt, 'bluetooth.on') ? 1 : 0,
      },
      bonds,
    };
    return { file, notes };
  } catch (e) {
    if (e instanceof Bad) return { error: `This file cannot be imported: ${e.message}.` };
    throw e;
  }
}

function isObject(v: unknown): v is Record<string, any> {
  return typeof v == 'object' && v != null && !Array.isArray(v);
}

function section(j: Record<string, any>, name: string): Record<string, any> {
  if (!isObject(j[name])) throw new Bad(`${name} is missing`);
  return j[name];
}

const last = (path: string) => path.slice(path.lastIndexOf('.') + 1);

/** Text, at most `max` bytes of UTF-8, as the device's buffers count them. */
function str(o: Record<string, any>, path: string, max: number): string {
  const v = o[last(path)];
  if (typeof v != 'string') throw new Bad(`${path} must be text`);
  // The device keeps every one as a C string: a NUL would cut it short there (an SSID to nothing).
  if (v.includes('\0')) throw new Bad(`${path} has a NUL character in it`);
  if (utf8(v) > max) throw new Bad(`${path} is too long`);
  return v;
}

function bool(o: Record<string, any>, path: string): boolean {
  const v = o[last(path)];
  if (typeof v != 'boolean') throw new Bad(`${path} must be true or false`);
  return v;
}

function int(o: Record<string, any>, path: string, min: number, max: number): number {
  const v = o[last(path)];
  if (typeof v != 'number' || !Number.isInteger(v) || v < min || v > max)
    throw new Bad(`${path} must be a whole number from ${min} to ${max}`);
  return v;
}
