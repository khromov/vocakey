import type { Device } from '../../scripts/device';
import type { StoredProfile } from './profiles';
import type { Prefs } from './settingsfile';

declare const __DEVICE__: Device;

/** The firmware's defaults and limits, read from its headers when the page is built (scripts/device.ts). */
export const DEVICE: Device = __DEVICE__;

/** What /config (on the hotspot) and /unlock (on the home network) answer: send_config() in main/provisioning.c. */
export interface Stored {
  /** the device's name, as its hotspot is called: "VocaKey-A1B2" */
  id?: string;
  fw?: string;
  ssid?: string;
  layout?: string;
  pass?: string;
  sendkey?: number;
  orient?: number;
  unasked?: number;
  /** Battery saver: the chip may sleep while the screen is dark (absent from firmware without it: off) */
  saver?: number;
  has_pass?: number;
  lan?: number;
  /** the transcription profile in use, from 0 */
  prof?: number;
  /** every profile slot, CONFIG_PROFILES of them: another than the first without an endpoint is not set up */
  profiles?: StoredProfile[];
  phrases?: string[];
  /** the preferences set on the device itself, which the page has no fields for: for the settings file */
  prefs?: Prefs;
  bt?: Bt;
}

/** bt_json(): `on` the switch, `bonded` a computer is paired, `st` 0 nothing, 1 a new computer may pair now,
 *  2 a paired one is connected, 3 switched on and it did not start; `name` what the computer's Bluetooth list calls
 *  the keyboard ("VocaKey-A1B2", the setup hotspot's name too). */
export interface Bt {
  on?: number;
  bonded?: number;
  st?: number;
  name?: string;
}
