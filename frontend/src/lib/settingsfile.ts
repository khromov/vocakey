// The settings file: everything the device has stored, as JSON, to keep or to set a device up from. Built here from
// what the device answers (/config on the hotspot, /unlock on the home network), and read back here: the device
// never sees the file, only the form a save sends, which it checks as it checks any other.
//
// A file is untrusted input (anyone can write one, or change one), so reading it checks every value: its type, its
// length in bytes as the device counts them, and that it is one of the values the device has. A file that fails is
// refused whole, with what failed. A choice this firmware does not have (a keyboard layout added later, say) is the
// one exception: the rest is taken, and that setting stays as it is, with a note.
//
// Version 2 holds every transcription profile and which is in use; version 1, from before profiles, one service,
// which is read as profile 1 (the others stay as they are).
import type { Stored } from './device';
import { host } from './endpoint';
import { tidy, used, utf8 } from './phrases';

export const FORMAT = 'vocakey-settings';
export const VERSION = 2;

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

/** A transcription profile, as written. */
export interface FileProfile {
  name: string;
  endpoint: string;
  model: string;
  language: string;
  apiKey: string;
  acceptAnyCertificate: boolean;
}

/** The file, as written. */
export interface SettingsFile {
  format: string;
  version: number;
  device: string;
  firmware: string;
  exported: string;
  wifi: { network: string; password: string };
  /** inUse counts from 1, as the screens number them; profiles has one entry per slot, null where none is set up */
  transcription: { inUse: number; profiles: (FileProfile | null)[] };
  keyboard: { layout: string; sendKey: string };
  phrases: string[];
  display: {
    rotation: string;
    brightness: number;
    alwaysOn: boolean;
    dimAfterSeconds: number;
    batterySaver: boolean;
  };
  sound: { volume: number };
  bluetooth: { on: boolean };
  updates: { withoutAsking: boolean };
}

/** A transcription profile, read and checked: what its fields take. */
export interface ImportedProfile {
  /** null: the file has no name for it (version 1), and the form's stays */
  name: string | null;
  url: string;
  model: string;
  lang: string;
  key: string;
  insecure: boolean;
}

/** A file, read and checked: what the form takes. A null choice is one this firmware does not have: keep the
 *  form's. */
export interface Imported {
  device: string;
  firmware: string;
  exported: string;
  ssid: string;
  pass: string;
  /** the profiles the file speaks for, from profile 0: every slot (version 2), null where it has none, or profile 0
   *  alone (version 1), the others staying as the form has them */
  profiles: (ImportedProfile | null)[];
  /** the profile in use, from 0 */
  inUse: number;
  unasked: boolean;
  /** Battery saver; null: the file has none (written before the setting existed), and the device keeps its own */
  saver: boolean | null;
  layout: string | null;
  sendkey: string | null;
  orient: string | null;
  phrases: string[];
  prefs: Prefs;
}

/** What the device allows, which a file is checked against (DEVICE and the layout list, in the page). */
export interface Limits {
  max: { ssid: number; pass: number; key: number; url: number; model: number; lang: number; name: number };
  /** how many profile slots the device has */
  profiles: number;
  phrasesMax: number;
  phrasesBytes: number;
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

/** The file for what the device answered, or a message if the answer lacks something it must have (a cut-off or
 *  garbled one): a file must never hold less than the device has. */
export function toFile(c: Stored, limits: Limits, now: Date): SettingsFile | string {
  const p = c.prefs;
  const n = (v: unknown) => typeof v == 'number' && Number.isInteger(v);
  const list = c.profiles;
  if (
    typeof c.ssid != 'string' ||
    typeof c.pass != 'string' ||
    !Array.isArray(list) ||
    list.length != limits.profiles ||
    !list.every((x) => isObject(x) && typeof x.url == 'string' && typeof x.key == 'string') ||
    !Array.isArray(c.phrases) ||
    !p ||
    ![p.bright, p.aon, p.dim, p.beep, p.ble].every(n)
  )
    return 'The device’s answer was incomplete. Try again.';
  // A device that was never set up: a file of it could not be imported (a network is needed).
  if (!c.ssid) return 'Nothing to export yet: save the settings first.';
  const rotation = Object.keys(ROTATIONS).find((k) => ROTATIONS[k] == (c.orient || 0)) || 'upright';
  // Profile 0's empty endpoint or model is what a device that was never given one stores: it means the default, which
  // the file spells out. Another profile without an endpoint is not set up.
  const profiles = list.map((x, k): FileProfile | null =>
    k > 0 && !x.url
      ? null
      : {
          name: x.name || '',
          endpoint: x.url || limits.url,
          model: x.model || limits.model,
          language: x.lang || '',
          apiKey: x.key!,
          acceptAnyCertificate: !!x.insecure,
        },
  );
  const inUse = typeof c.prof == 'number' && profiles[c.prof] ? c.prof : 0;
  return {
    format: FORMAT,
    version: VERSION,
    device: c.id || '',
    firmware: c.fw || '',
    exported: now.toISOString(),
    wifi: { network: c.ssid, password: c.pass },
    transcription: { inUse: inUse + 1, profiles },
    keyboard: { layout: c.layout || 'us', sendKey: SEND_KEYS[c.sendkey || 0] || 'enter' },
    phrases: c.phrases.slice(),
    display: {
      rotation,
      brightness: p.bright,
      alwaysOn: !!p.aon,
      dimAfterSeconds: p.dim,
      batterySaver: !!c.saver,
    },
    sound: { volume: p.beep },
    bluetooth: { on: !!p.ble },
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

/** The dimming times the device's Display screen offers (DIM_S in main/ui/ui_settings.h, ui_prefs_dim_offered in
 *  main/config_store.h): the screen can name no other. */
export const DIM_CHOICES = [0, 15, 30, 60, 300];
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

    // Version 1: one service, profile 0's, put in use. Version 2: every slot, and which is in use.
    let profiles: (ImportedProfile | null)[];
    let inUse = 0;
    if (j.version == 1) profiles = [profile(tr, 'transcription', m, false)];
    else {
      if (!Array.isArray(tr.profiles) || tr.profiles.length != limits.profiles)
        throw new Bad(`transcription.profiles must be a list of ${limits.profiles}`);
      profiles = tr.profiles.map((x: unknown, k: number) => {
        const path = `transcription.profiles[${k}]`;
        if (x === null && k > 0) return null;
        if (!isObject(x)) throw new Bad(k ? `${path} must be a profile, or null` : `${path} must be a profile: the first is always set up`);
        return profile(x, path, m, true);
      });
      inUse = int(tr, 'transcription.inUse', 1, limits.profiles) - 1;
      if (!profiles[inUse]) throw new Bad('transcription.inUse must name a profile the file has');
    }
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
      if (!sendable(v)) throw new Bad(`phrases[${i}] has a broken character in it`);
      if (utf8(v) > limits.phrasesBytes) throw new Bad(`phrases[${i}] is too long`);
      const t = tidy(v); // as the device would keep it: a line break a space, not dropped by the field
      if (t) phrases.push(t);
    });
    if (used(phrases) > limits.phrasesBytes) throw new Bad('the phrases are too long together');

    const dim = int(di, 'display.dimAfterSeconds', 0, 300);
    if (!DIM_CHOICES.includes(dim))
      throw new Bad(`display.dimAfterSeconds must be one of ${DIM_CHOICES.join(', ')} (0 is never)`);

    const file: Imported = {
      device: str(j, 'device', 32),
      firmware: str(j, 'firmware', 64),
      exported: str(j, 'exported', 40),
      ssid,
      pass: str(wifi, 'wifi.password', m.pass),
      profiles,
      inUse,
      unasked: bool(up, 'updates.withoutAsking'),
      // The one key a file may lack: files written before the setting existed do. Present, it is checked as any other
      saver: di.batterySaver === undefined ? null : bool(di, 'display.batterySaver'),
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
    };
    return { file, notes };
  } catch (e) {
    if (e instanceof Bad) return { error: `This file cannot be imported: ${e.message}.` };
    throw e;
  }
}

/** One profile's values, checked as the device checks them; `path` names them in a refusal. A version 1 file's one
 *  service has no name: the name stays as the form has it (null). */
function profile(o: Record<string, any>, path: string, m: Limits['max'], named: boolean): ImportedProfile {
  const url = str(o, `${path}.endpoint`, m.url);
  if (!URL_RULE.test(url)) throw new Bad(`${path}.endpoint must be an http:// or https:// address, with no spaces or @`);
  // And one the endpoint field takes (type=url, or Save could not go), with a server in it, for the notes to name.
  let parses = false;
  try {
    parses = !!new URL(url).hostname;
  } catch {}
  if (!parses || !host(url) || host(url).startsWith(':'))
    throw new Bad(`${path}.endpoint must name a server, as in https://api.openai.com/v1/audio/transcriptions`);
  const model = str(o, `${path}.model`, m.model);
  if (!model || !ASCII.test(model)) throw new Bad(`${path}.model must be a model name, with no spaces`);
  const lang = str(o, `${path}.language`, m.lang);
  if (!ASCII.test(lang)) throw new Bad(`${path}.language must be a code such as en, with no spaces`);
  const key = str(o, `${path}.apiKey`, m.key);
  if (!ASCII.test(key)) throw new Bad(`${path}.apiKey must have no spaces`);
  const name = named ? str(o, `${path}.name`, m.name) : null;
  // The device's screen shows it on one line, and refuses what is not text
  if (name != null && /[\x00-\x1f\x7f]/.test(name)) throw new Bad(`${path}.name has a control character in it`);
  // Only an https:// endpoint has a certificate to accept.
  const insecure = bool(o, `${path}.acceptAnyCertificate`) && url.slice(0, 8) == 'https://';
  return { name, url, model, lang, key, insecure };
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
  // A one-line field drops a line break as it takes the text: the network or password would change without a word
  if (/[\r\n]/.test(v)) throw new Bad(`${path} has a line break in it`);
  if (!sendable(v)) throw new Bad(`${path} has a broken character in it`);
  if (utf8(v) > max) throw new Bad(`${path} is too long`);
  return v;
}

/** Whether a save can send it: half of a UTF-16 pair on its own (JSON allows one) cannot be encoded, and the save
 *  would fail at Save. */
function sendable(v: string): boolean {
  try {
    encodeURIComponent(v);
    return true;
  } catch {
    return false;
  }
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
