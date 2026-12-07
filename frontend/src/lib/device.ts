import type { Device } from '../../scripts/device';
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
  url?: string;
  model?: string;
  lang?: string;
  layout?: string;
  key?: string;
  pass?: string;
  /** the address computers know the Bluetooth keyboard by ("public C4:DE:E2:12:34:56"); absent while its stack is
   *  not running */
  btid?: string;
  sendkey?: number;
  orient?: number;
  insecure?: number;
  unasked?: number;
  has_pass?: number;
  has_key?: number;
  lan?: number;
  phrases?: string[];
  /** the preferences set on the device itself, which the page has no fields for: for the settings file */
  prefs?: Prefs;
  bt?: Bt;
}

/** bt_json(): `on` the switch, `bonded` a computer is paired, `st` 0 nothing, 1 a new computer may pair now,
 *  2 a paired one is connected; `name` what the computer's Bluetooth list calls the keyboard ("VocaKey-A1B2", the
 *  setup hotspot's name too). */
export interface Bt {
  on?: number;
  bonded?: number;
  st?: number;
  name?: string;
}
