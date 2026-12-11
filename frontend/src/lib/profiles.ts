// Transcription profiles: up to CONFIG_PROFILES services (main/config_store.h), each a whole Transcription section,
// one of them in use. Numbered 1 to 4 on the page and the device, 0 to 3 here and in what the page and the device say
// to each other. Profile 0 always exists; another exists while it has an endpoint.
//
// Pure, so that the unit tests hold it: the firmware's defaults come in as an argument, not from DEVICE.
import { host } from './endpoint';

/** One profile, as the form holds it. */
export interface Profile {
  /** set up: profile 0 always; another while the page has it */
  used: boolean;
  name: string;
  url: string;
  model: string;
  lang: string;
  key: string;
  insecure: boolean;
}

/** What /config and /unlock send of each profile (send_config() in main/provisioning.c). */
export interface StoredProfile {
  name?: string;
  url?: string;
  model?: string;
  lang?: string;
  key?: string;
  insecure?: number;
  has_key?: number;
}

/** The endpoint and model a device with nothing stored uses. */
export interface Defaults {
  url: string;
  model: string;
}

/** What a profile's form fields are called after: nothing for profile 0 (url, key, ...: the names a page from before
 *  profiles sent, which the device still reads as profile 0's), its index for the others (url1, key1, ...). */
export const suffix = (k: number) => (k ? String(k) : '');

/** A slot with no profile in it. */
export const unused = (): Profile => ({ used: false, name: '', url: '', model: '', lang: '', key: '', insecure: false });

/** A new profile, as a device with nothing stored starts: the default service, no name, language or key. */
export const added = (d: Defaults): Profile => ({
  used: true,
  name: '',
  url: d.url,
  model: d.model,
  lang: '',
  key: '',
  insecure: false,
});

const text = (v: unknown) => (typeof v == 'string' ? v : '');

/** The profiles as the device has them, `count` of them. Profile 0's empty endpoint and model are the defaults they
 *  stand for, as they always were; another profile without an endpoint is not set up. */
export function fromStored(list: StoredProfile[] | undefined, count: number, d: Defaults): Profile[] {
  return Array.from({ length: count }, (_, k) => {
    const s = (Array.isArray(list) && list[k]) || {};
    const url = text(s.url);
    if (k > 0 && !url) return unused();
    return {
      used: true,
      name: text(s.name),
      url: url || d.url,
      model: text(s.model) || d.model,
      lang: text(s.lang),
      key: text(s.key),
      insecure: !!s.insecure,
    };
  });
}

/** The profile in use as the device takes it: the one named, if it is set up; else profile 0. */
export function inUse(prof: unknown, profiles: Profile[]): number {
  return typeof prof == 'number' && Number.isInteger(prof) && prof >= 0 && prof < profiles.length && profiles[prof].used
    ? prof
    : 0;
}

/** What a profile is called: its name, else its endpoint's host, else its number. */
export function title(p: Profile, k: number): string {
  return p.name.trim() || host(p.url) || `Profile ${k + 1}`;
}
