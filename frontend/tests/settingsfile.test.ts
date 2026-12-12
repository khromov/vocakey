import { describe, expect, test } from 'bun:test';
import { device, firmwareLayouts } from '../scripts/device';
import type { Stored } from '../src/lib/device';
import { fileName, fileText, FORMAT, readFile, toFile, type Limits, type SettingsFile } from '../src/lib/settingsfile';

const d = device();
const LIMITS: Limits = { ...d, layouts: firmwareLayouts() };

const NONE = { name: '', url: '', model: '', lang: '', key: '', insecure: 0, has_key: 0 };

const STORED: Stored = {
  id: 'VocaKey-A1B2',
  fw: '1.0-abc1234',
  ssid: 'HomeWiFi',
  pass: 'correct horse',
  layout: 'se-mac',
  sendkey: 1,
  orient: 4,
  unasked: 0,
  saver: 1,
  has_pass: 1,
  prof: 2,
  profiles: [
    { name: '', url: 'https://example.com/v1/audio/transcriptions', model: 'whisper-1', lang: 'sv', key: 'sk-test-123', insecure: 1, has_key: 1 },
    NONE,
    { name: 'Home', url: 'http://10.0.0.2:8000/v1/audio/transcriptions', model: 'large-v3', lang: '', key: '', insecure: 0, has_key: 0 },
    NONE,
  ],
  phrases: ['On my way!', 'Thanks'],
  prefs: { bright: 4, aon: 0, dim: 60, beep: 40, ble: 1 },
};

const NOW = new Date('2026-12-07T10:00:00.000Z');

function exported(): SettingsFile {
  const f = toFile(STORED, LIMITS, NOW);
  if (typeof f == 'string') throw new Error(f);
  return f;
}

/** The exported file, changed by `edit`, read back. */
function read(edit: (f: any) => void = () => {}) {
  const f: any = JSON.parse(fileText(exported()));
  edit(f);
  return readFile(JSON.stringify(f), LIMITS);
}

function error(edit: (f: any) => void): string {
  const r = read(edit);
  if (!('error' in r)) throw new Error('read without an error');
  return r.error;
}

describe('the settings file, written', () => {
  test('everything the device sent, with names for the choices', () => {
    expect(exported()).toEqual({
      format: FORMAT,
      version: 2,
      device: 'VocaKey-A1B2',
      firmware: '1.0-abc1234',
      exported: '2026-12-07T10:00:00.000Z',
      wifi: { network: 'HomeWiFi', password: 'correct horse' },
      transcription: {
        inUse: 3,
        profiles: [
          {
            name: '',
            endpoint: 'https://example.com/v1/audio/transcriptions',
            model: 'whisper-1',
            language: 'sv',
            apiKey: 'sk-test-123',
            acceptAnyCertificate: true,
          },
          null,
          {
            name: 'Home',
            endpoint: 'http://10.0.0.2:8000/v1/audio/transcriptions',
            model: 'large-v3',
            language: '',
            apiKey: '',
            acceptAnyCertificate: false,
          },
          null,
        ],
      },
      keyboard: { layout: 'se-mac', sendKey: 'cmd-enter' },
      phrases: ['On my way!', 'Thanks'],
      display: { rotation: 'auto', brightness: 4, alwaysOn: false, dimAfterSeconds: 60, batterySaver: true },
      sound: { volume: 40 },
      bluetooth: { on: true },
      updates: { withoutAsking: false },
    });
  });

  test('a device that was never given an endpoint, a model or a layout: the defaults, spelled out', () => {
    const f = toFile({ ...STORED, profiles: [{ ...NONE }, NONE, NONE, NONE], prof: 0, layout: '', sendkey: 0, orient: 0 }, LIMITS, NOW);
    expect(f).toMatchObject({
      transcription: {
        inUse: 1,
        profiles: [{ name: '', endpoint: d.url, model: d.model, language: '', apiKey: '', acceptAnyCertificate: false }, null, null, null],
      },
      keyboard: { layout: 'us', sendKey: 'enter' },
      display: { rotation: 'upright' },
    });
  });

  test('a profile in use that is not set up: the first is, as on the device', () => {
    for (const prof of [1, 3, 7, -1, undefined]) expect(toFile({ ...STORED, prof }, LIMITS, NOW)).toMatchObject({ transcription: { inUse: 1 } });
  });

  test('Battery saver is written as on or off; a device whose firmware has none says nothing, and that is off', () => {
    const { saver: _, ...before } = STORED;
    expect(toFile(before, LIMITS, NOW)).toMatchObject({ display: { batterySaver: false } });
    expect(toFile({ ...STORED, saver: 0 }, LIMITS, NOW)).toMatchObject({ display: { batterySaver: false } });
    expect(toFile({ ...STORED, saver: 1 }, LIMITS, NOW)).toMatchObject({ display: { batterySaver: true } });
  });

  test('an answer without what a file must hold is not written as a file', () => {
    const cut = STORED.profiles!.map((p, k) => (k ? p : { ...p, key: undefined }));
    for (const c of [
      { ...STORED, prefs: undefined },
      { ...STORED, phrases: undefined },
      { ...STORED, profiles: undefined },
      { ...STORED, profiles: STORED.profiles!.slice(0, 3) },
      { ...STORED, profiles: cut },
      { ...STORED, profiles: [null as any, NONE, NONE, NONE] },
    ])
      expect(toFile(c, LIMITS, NOW)).toBe('The device’s answer was incomplete. Try again.');
    expect(toFile({ ...STORED, prefs: { ...STORED.prefs!, dim: '30' as any } }, LIMITS, NOW)).toBeTypeOf('string');
  });

  test('a device that was never set up has nothing to export', () => {
    expect(toFile({ ...STORED, ssid: '' }, LIMITS, NOW)).toBe('Nothing to export yet: save the settings first.');
  });

  test('its name, from the device’s', () => {
    expect(fileName('VocaKey-A1B2')).toBe('vocakey-A1B2-settings.json');
    expect(fileName('')).toBe('vocakey-settings.json');
    expect(fileName(undefined)).toBe('vocakey-settings.json');
    expect(fileName('../etc/passwd')).toBe('vocakey-settings.json');
  });
});

describe('the settings file, read back', () => {
  test('what was written comes back as the form’s values', () => {
    const r = read();
    expect(r).toEqual({
      file: {
        device: 'VocaKey-A1B2',
        firmware: '1.0-abc1234',
        exported: '2026-12-07T10:00:00.000Z',
        ssid: 'HomeWiFi',
        pass: 'correct horse',
        profiles: [
          {
            name: '',
            url: 'https://example.com/v1/audio/transcriptions',
            model: 'whisper-1',
            lang: 'sv',
            key: 'sk-test-123',
            insecure: true,
          },
          null,
          { name: 'Home', url: 'http://10.0.0.2:8000/v1/audio/transcriptions', model: 'large-v3', lang: '', key: '', insecure: false },
          null,
        ],
        inUse: 2,
        unasked: false,
        saver: true,
        layout: 'se-mac',
        sendkey: '1',
        orient: '4',
        phrases: ['On my way!', 'Thanks'],
        prefs: { bright: 4, aon: 0, dim: 60, beep: 40, ble: 1 },
      },
      notes: [],
    });
  });

  test('not ours, or not a file at all', () => {
    for (const text of ['', 'nope', '[]', 'null', '{}', '{"format":"other","version":1}', '"vocakey-settings"'])
      expect(readFile(text, LIMITS)).toEqual({ error: 'This is not a VocaKey settings file.' });
    expect(readFile('x'.repeat(300 * 1024), LIMITS)).toEqual({
      error: 'This file is too large to be a VocaKey settings file.',
    });
  });

  test('a version this page does not know', () => {
    expect(error((f) => (f.version = 3))).toBe(
      'This settings file is from newer firmware (format version 3). Update this device, then import it again.',
    );
    for (const v of [0, -1, 1.5, '1', null, undefined])
      expect(error((f) => (f.version = v))).toBe('This settings file has no version this page knows.');
  });

  test('a byte-order mark in front is fine', () => {
    expect('file' in readFile('﻿' + fileText(exported()), LIMITS)).toBe(true);
  });

  test('every value is checked: type, length in bytes, range', () => {
    const cases: [(f: any) => void, string][] = [
      [(f) => delete f.wifi, 'wifi is missing'],
      [(f) => (f.transcription = []), 'transcription is missing'],
      [(f) => (f.wifi.network = 5), 'wifi.network must be text'],
      [(f) => (f.wifi.network = ''), 'wifi.network is empty'],
      [(f) => (f.wifi.network = 'å'.repeat(17)), 'wifi.network is too long'], // 34 bytes, 17 letters
      [(f) => (f.wifi.password = 'p'.repeat(65)), 'wifi.password is too long'],
      [(f) => delete f.wifi.password, 'wifi.password must be text'],
      [(f) => (f.transcription.profiles[0].endpoint = 'ftp://x'), 'transcription.profiles[0].endpoint must be an http:// or https:// address, with no spaces or @'],
      [(f) => (f.transcription.profiles[0].endpoint = 'https://u@evil'), 'transcription.profiles[0].endpoint must be an http:// or https:// address, with no spaces or @'],
      [(f) => (f.transcription.profiles[0].endpoint = 'https://' + 'a'.repeat(250)), 'transcription.profiles[0].endpoint is too long'],
      [(f) => (f.transcription.profiles[0].model = ''), 'transcription.profiles[0].model must be a model name, with no spaces'],
      [(f) => (f.transcription.profiles[0].model = 'a b'), 'transcription.profiles[0].model must be a model name, with no spaces'],
      [(f) => (f.transcription.profiles[0].language = 'e n'), 'transcription.profiles[0].language must be a code such as en, with no spaces'],
      [(f) => (f.transcription.profiles[0].apiKey = 'sk- x'), 'transcription.profiles[0].apiKey must have no spaces'],
      [(f) => (f.transcription.profiles[0].apiKey = 'sk-\nx'), 'transcription.profiles[0].apiKey has a line break in it'],
      [(f) => (f.transcription.profiles[0].apiKey = 'k'.repeat(256)), 'transcription.profiles[0].apiKey is too long'],
      [(f) => (f.transcription.profiles[0].acceptAnyCertificate = 1), 'transcription.profiles[0].acceptAnyCertificate must be true or false'],
      [(f) => (f.keyboard.layout = 7), 'keyboard.layout must be text'],
      [(f) => (f.phrases = 'hi'), 'phrases must be a list'],
      [(f) => (f.phrases = Array(11).fill('x')), 'phrases has more than 10'],
      [(f) => (f.phrases = ['ok', 3]), 'phrases[1] must be text'],
      [(f) => (f.phrases = ['x'.repeat(4001)]), 'phrases[0] is too long'],
      [(f) => (f.phrases = ['x'.repeat(2500), 'y'.repeat(2500)]), 'the phrases are too long together'],
      [(f) => (f.display.brightness = 9), 'display.brightness must be a whole number from 0 to 8'],
      [(f) => (f.display.brightness = 2.5), 'display.brightness must be a whole number from 0 to 8'],
      [(f) => (f.display.brightness = '4'), 'display.brightness must be a whole number from 0 to 8'],
      [(f) => (f.display.alwaysOn = 'yes'), 'display.alwaysOn must be true or false'],
      [(f) => (f.display.batterySaver = 1), 'display.batterySaver must be true or false'],
      [(f) => (f.display.batterySaver = 'on'), 'display.batterySaver must be true or false'],
      [(f) => (f.display.batterySaver = null), 'display.batterySaver must be true or false'],
      [(f) => (f.display.dimAfterSeconds = 301), 'display.dimAfterSeconds must be a whole number from 0 to 300'],
      [(f) => (f.display.dimAfterSeconds = 10), 'display.dimAfterSeconds must be one of 0, 15, 30, 60, 300 (0 is never)'],
      [(f) => (f.display.dimAfterSeconds = 299), 'display.dimAfterSeconds must be one of 0, 15, 30, 60, 300 (0 is never)'],
      [(f) => (f.sound.volume = -1), 'sound.volume must be a whole number from 0 to 100'],
      [(f) => (f.bluetooth.on = null), 'bluetooth.on must be true or false'],
      [(f) => (f.updates.withoutAsking = 'false'), 'updates.withoutAsking must be true or false'],
      [(f) => (f.device = { x: 1 }), 'device must be text'],
      [(f) => (f.firmware = 'f'.repeat(65)), 'firmware is too long'],
    ];
    for (const [edit, what] of cases) expect(error(edit)).toBe(`This file cannot be imported: ${what}.`);
  });

  test('the limits the device has', () => {
    const r = read((f) => {
      f.wifi.network = 'n'.repeat(32);
      f.wifi.password = 'p'.repeat(64);
      f.transcription.profiles[0].apiKey = 'k'.repeat(255);
      f.phrases = ['x'.repeat(1999), 'y'.repeat(2000)]; // with the byte between them: 4,000
      f.display.dimAfterSeconds = 0;
      f.display.brightness = 0;
      f.sound.volume = 100;
    });
    expect('file' in r).toBe(true);
  });

  test('empty phrases are left out, as the device drops them', () => {
    const r = read((f) => (f.phrases = ['', 'a', '   ', 'b']));
    expect('file' in r && r.file.phrases).toEqual(['a', 'b']);
  });

  test('phrases come back tidied, as the device keeps them: a line break is a space, padding goes', () => {
    const r = read((f) => (f.phrases = ['Hello\nworld', '  ' + 'x'.repeat(5) + '  ', '\t']));
    expect('file' in r && r.file.phrases).toEqual(['Hello world', 'xxxxx']);
  });

  test('a NUL in any text is refused: the device would cut the value short there', () => {
    expect(error((f) => (f.wifi.network = '\u0000'))).toContain('wifi.network has a NUL character');
    expect(error((f) => (f.wifi.password = 'ab\u0000cd'))).toContain('wifi.password has a NUL character');
    expect(error((f) => (f.transcription.profiles[0].apiKey = 'sk\u0000'))).toContain('transcription.profiles[0].apiKey has a NUL');
  });

  test('a line break in a one-line value is refused: the field would drop it without a word', () => {
    expect(error((f) => (f.wifi.network = 'My\nNet'))).toContain('wifi.network has a line break in it');
    expect(error((f) => (f.wifi.network = '\n'))).toContain('wifi.network has a line break in it');
    expect(error((f) => (f.wifi.password = 'my\r\npass'))).toContain('wifi.password has a line break in it');
  });

  test('half of a UTF-16 pair, which a save could not send, is refused', () => {
    expect(error((f) => (f.wifi.network = 'Net\ud800'))).toContain('wifi.network has a broken character in it');
    expect(error((f) => (f.wifi.password = '\udc00pw'))).toContain('wifi.password has a broken character in it');
    expect(error((f) => (f.phrases = ['Hi\ud800there']))).toContain('phrases[0] has a broken character in it');
    // A whole pair is a character like any other
    const r = read((f) => (f.phrases = ['Thumbs up \ud83d\udc4d']));
    expect('file' in r && r.file.phrases).toEqual(['Thumbs up \ud83d\udc4d']);
  });

  test('an endpoint must name a server the endpoint field takes', () => {
    for (const url of ['https:///v1', 'https://:8000/v1', 'https://host:abc/v1'])
      expect(error((f) => (f.transcription.profiles[0].endpoint = url))).toContain('transcription.profiles[0].endpoint must name a server');
    const r = read((f) => (f.transcription.profiles[0].endpoint = 'http://10.0.0.2:8000/v1/audio/transcriptions'));
    expect('file' in r).toBe(true);
  });

  test('Battery saver: on or off as the file says; a file from before the setting has none, and says nothing', () => {
    for (const on of [true, false]) {
      const r = read((f) => (f.display.batterySaver = on));
      expect('file' in r && r.file.saver).toBe(on);
    }
    // Written by a page that did not know the setting: everything else is taken, with no note, and the form (so
    // the device) keeps the setting it has
    const r = read((f) => delete f.display.batterySaver);
    if (!('file' in r)) throw new Error(r.error);
    expect(r.file.saver).toBe(null);
    expect(r.file.prefs).toEqual({ bright: 4, aon: 0, dim: 60, beep: 40, ble: 1 });
    expect(r.notes).toEqual([]);
  });

  test('the dimming times are the Display screen’s own', () => {
    for (const s of [0, 15, 30, 60, 300]) {
      const r = read((f) => (f.display.dimAfterSeconds = s));
      expect('file' in r && r.file.prefs.dim).toBe(s);
    }
  });

  test('a choice named like something every object has is still not a choice', () => {
    for (const name of ['toString', 'constructor', '__proto__', 'hasOwnProperty']) {
      const r = read((f) => (f.display.rotation = name));
      if (!('file' in r)) throw new Error(r.error);
      expect(r.file.orient).toBe(null);
      expect(r.notes).toEqual([`This firmware has no rotation “${name}”: the one set here stays.`]);
    }
  });

  test('a choice this firmware does not have keeps the current one, with a note', () => {
    const r = read((f) => {
      f.keyboard.layout = 'klingon';
      f.keyboard.sendKey = 'alt-enter';
      f.display.rotation = 'sideways';
    });
    if (!('file' in r)) throw new Error(r.error);
    expect([r.file.layout, r.file.sendkey, r.file.orient]).toEqual([null, null, null]);
    expect(r.notes).toEqual([
      'This firmware has no keyboard layout “klingon”: the one set here stays.',
      'This firmware has no Send key “alt-enter”: the one set here stays.',
      'This firmware has no rotation “sideways”: the one set here stays.',
    ]);
  });

  test('accepting any certificate needs an https:// endpoint', () => {
    const r = read((f) => (f.transcription.profiles[0].endpoint = 'http://10.0.0.2:8000/v1/audio/transcriptions'));
    expect('file' in r && r.file.profiles[0]!.insecure).toBe(false);
  });

  test('markup is only text', () => {
    const r = read((f) => {
      f.wifi.network = '<img src=x onerror=alert(1)>';
      f.phrases = ['<script>alert(1)</script>'];
    });
    expect('file' in r && [r.file.ssid, r.file.phrases[0]]).toEqual(['<img src=x onerror=alert(1)>', '<script>alert(1)</script>']);
  });

  test('keys it does not know are ignored', () => {
    expect('file' in read((f) => (f.extra = { anything: true }))).toBe(true);
  });

  test('a file from an earlier build, with Bluetooth pairings in it, is read as if they were not there', () => {
    // Such a build could write the device's Bluetooth address and its pairings' keys into the file. They are ignored,
    // as any key this page does not know, never checked, kept or sent: the rest is imported as from any other file.
    const without = read((f) => (f.bluetooth = { on: false }));
    expect('file' in without).toBe(true);
    const old = {
      on: false,
      identity: 'public 24:0A:C4:00:1A:2B',
      pairings: ['b1.pc4dee2123456.13-10-0000-0000000000000000-101112131415161718191a1b1c1d1e1f'],
    };
    expect(read((f) => (f.bluetooth = old))).toEqual(without);
    // Even ones that earlier build would have refused: nothing reads them now.
    expect(read((f) => (f.bluetooth = { on: false, identity: 7, pairings: 'not a list' }))).toEqual(without);
  });
});

describe('the settings file, its profiles (version 2)', () => {
  test('a slot with no profile, which is null, and which one is in use', () => {
    const r = read((f) => {
      f.transcription.profiles[1] = { ...f.transcription.profiles[0], name: 'Groq', endpoint: 'https://api.groq.com/v1' };
      f.transcription.inUse = 2;
    });
    if (!('file' in r)) throw new Error(r.error);
    expect(r.file.inUse).toBe(1);
    expect(r.file.profiles.map((p) => p && p.name)).toEqual(['', 'Groq', 'Home', null]);
  });

  test('every profile is checked as the first is, and named in a refusal', () => {
    const cases: [(f: any) => void, string][] = [
      [(f) => (f.transcription.profiles = f.transcription.profiles.slice(0, 3)), 'transcription.profiles must be a list of 4'],
      [(f) => (f.transcription.profiles = {}), 'transcription.profiles must be a list of 4'],
      [(f) => (f.transcription.profiles[0] = null), 'transcription.profiles[0] must be a profile: the first is always set up'],
      [(f) => (f.transcription.profiles[3] = 'x'), 'transcription.profiles[3] must be a profile, or null'],
      [(f) => (f.transcription.profiles[2].endpoint = 'ftp://x'), 'transcription.profiles[2].endpoint must be an http:// or https:// address, with no spaces or @'],
      [(f) => (f.transcription.profiles[2].model = ''), 'transcription.profiles[2].model must be a model name, with no spaces'],
      [(f) => delete f.transcription.profiles[2].apiKey, 'transcription.profiles[2].apiKey must be text'],
      [(f) => (f.transcription.profiles[2].name = 7), 'transcription.profiles[2].name must be text'],
      [(f) => (f.transcription.profiles[2].name = 'n'.repeat(25)), 'transcription.profiles[2].name is too long'],
      [(f) => (f.transcription.profiles[2].name = 'å'.repeat(13)), 'transcription.profiles[2].name is too long'], // 26 bytes
      [(f) => (f.transcription.profiles[2].name = 'Ho\tme'), 'transcription.profiles[2].name has a control character in it'],
      [(f) => (f.transcription.profiles[2].name = 'Ho\nme'), 'transcription.profiles[2].name has a line break in it'],
      [(f) => (f.transcription.inUse = 0), 'transcription.inUse must be a whole number from 1 to 4'],
      [(f) => (f.transcription.inUse = 5), 'transcription.inUse must be a whole number from 1 to 4'],
      [(f) => (f.transcription.inUse = '1'), 'transcription.inUse must be a whole number from 1 to 4'],
      [(f) => (f.transcription.inUse = 2), 'transcription.inUse must name a profile the file has'],
    ];
    for (const [edit, what] of cases) expect(error(edit)).toBe(`This file cannot be imported: ${what}.`);
  });

  test('a name of 24 bytes is the most there is room for', () => {
    const r = read((f) => (f.transcription.profiles[2].name = 'å'.repeat(12)));
    expect('file' in r && r.file.profiles[2]!.name).toBe('å'.repeat(12));
  });
});

describe('the settings file, from before profiles (version 1)', () => {
  /** A version 1 file: one service, where version 2 has its profiles. */
  function v1(edit: (f: any) => void = () => {}) {
    const f: any = JSON.parse(fileText(exported()));
    f.version = 1;
    f.transcription = {
      endpoint: 'https://stt.example.com/v1/audio/transcriptions',
      model: 'whisper-1',
      language: 'de',
      apiKey: 'sk-file-1',
      acceptAnyCertificate: true,
    };
    edit(f);
    return readFile(JSON.stringify(f), LIMITS);
  }

  test('its one service is profile 1, put in use; the file says nothing of the others', () => {
    const r = v1();
    if (!('file' in r)) throw new Error(r.error);
    expect(r.file.profiles).toEqual([
      { name: null, url: 'https://stt.example.com/v1/audio/transcriptions', model: 'whisper-1', lang: 'de', key: 'sk-file-1', insecure: true },
    ]);
    expect(r.file.inUse).toBe(0);
  });

  test('checked as it always was, by the names it has', () => {
    for (const [edit, what] of [
      [(f: any) => (f.transcription.endpoint = 'ftp://x'), 'transcription.endpoint must be an http:// or https:// address, with no spaces or @'],
      [(f: any) => (f.transcription.apiKey = 'sk- x'), 'transcription.apiKey must have no spaces'],
      [(f: any) => delete f.transcription.model, 'transcription.model must be text'],
    ] as [(f: any) => void, string][]) {
      const r = v1(edit);
      expect('error' in r && r.error).toBe(`This file cannot be imported: ${what}.`);
    }
  });

  test('a name in one is not read: version 1 had none, and profile 1 keeps the one it has', () => {
    const r = v1((f) => (f.transcription.name = 'n'.repeat(99)));
    expect('file' in r && r.file.profiles[0]!.name).toBe(null);
  });
});
