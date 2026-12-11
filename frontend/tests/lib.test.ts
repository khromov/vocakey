import { describe, expect, test } from 'bun:test';
import { device, firmwareLayouts } from '../scripts/device';
import { PageError, withoutEsmEnv } from '../scripts/page';
import { host, tlsHost } from '../src/lib/endpoint';
import { layoutValues } from '../src/lib/layouts';
import { tidy, used, utf8 } from '../src/lib/phrases';
import { added, fromStored, inUse, suffix, title, unused } from '../src/lib/profiles';

describe('phrases, counted as the device counts them (core/phrases.c)', () => {
  test('tidied as a transcript is: control characters out, whitespace runs one space, the ends trimmed', () => {
    expect(tidy('  a \t\r\n b  ')).toBe('a b');
    expect(tidy('a  b')).toBe('a b');
    expect(tidy('a\x00\x07b\x1fc')).toBe('abc');
    expect(tidy('   ')).toBe('');
  });

  test('in bytes of UTF-8, a lone surrogate at the most it could be', () => {
    expect(utf8('abc')).toBe(3);
    expect(utf8('å')).toBe(2);
    expect(utf8('Привіт')).toBe(12);
    expect(utf8('😀')).toBe(4);
    expect(utf8('\ud800')).toBe(3);
  });

  test('one byte between each two, and nothing for an empty one', () => {
    expect(used([])).toBe(0);
    expect(used(['', '  ', ''])).toBe(0);
    expect(used(['ab'])).toBe(2);
    expect(used(['ab', '', 'cd'])).toBe(5);
    expect(used([' a ', 'b'])).toBe(3);
  });
});

describe('the certificate switch vouches for one https:// host', () => {
  test('host', () => {
    expect(host('https://api.example.com/v1/x')).toBe('api.example.com');
    expect(host('http://10.0.0.2:8000/v1')).toBe('10.0.0.2:8000');
    expect(host('nothing')).toBe('nothing');
  });

  test('tlsHost', () => {
    expect(tlsHost('https://a.b/c')).toBe('a.b');
    expect(tlsHost('http://a.b/c')).toBe('');
    expect(tlsHost('HTTPS://a.b/c')).toBe('');
    expect(tlsHost('')).toBe('');
  });
});

describe('what the page reads from the firmware', () => {
  test('the defaults and limits', () => {
    const d = device();
    expect(d.url).toBe('https://api.openai.com/v1/audio/transcriptions');
    expect(d.model).toBe('gpt-transcribe');
    expect(d.phrasesMax).toBe(10);
    expect(d.phrasesBytes).toBe(4000);
    expect(d.max).toEqual({ ssid: 32, pass: 64, key: 255, url: 255, model: 63, lang: 15, name: 24 });
    expect(d.profiles).toBe(4);
    expect(d.profileColors).toEqual(['#34D399', '#7CACF8', '#FDD663', '#F6B5EA']);
  });

  test('the page offers every layout the firmware has, and no other', () => {
    expect(layoutValues().sort()).toEqual([...firmwareLayouts()].sort());
  });
});

describe("Svelte's development code switched off at build time (scripts/page.ts)", () => {
  test('esm-env imports become constants, aliases kept, nothing else touched', () => {
    const code = "import { DEV, BROWSER as B } from 'esm-env';\nimport x from 'y';\nif (DEV) x(B);";
    expect(withoutEsmEnv(code, 'a.js')).toBe("const DEV = false; const B = true;\nimport x from 'y';\nif (DEV) x(B);");
    expect(withoutEsmEnv("import x from 'y';", 'b.js')).toBe("import x from 'y';");
  });

  test('any other use of esm-env stops the build', () => {
    for (const code of [
      "import env from 'esm-env';",
      "import * as env from 'esm-env';",
      "export { DEV } from 'esm-env';",
      "export * from 'esm-env';",
      "const m = import('esm-env');",
      "import { FOO } from 'esm-env';",
    ])
      expect(() => withoutEsmEnv(code, 'c.js')).toThrow(PageError);
  });
});

describe('transcription profiles (lib/profiles.ts)', () => {
  const D = { url: 'https://default/v1', model: 'm-default' };

  test('the form fields of profile 0 are named as before profiles, the others after their index', () => {
    expect([0, 1, 2, 3].map(suffix)).toEqual(['', '1', '2', '3']);
  });

  test('from what the device sends: profile 0 always set up, its empty endpoint and model the defaults', () => {
    const p = fromStored(
      [
        { name: '', url: '', model: '', lang: '', key: 'sk-0', insecure: 0, has_key: 1 },
        { name: 'Groq', url: 'https://groq/v1', model: 'w3', lang: 'sv', key: 'gsk', insecure: 1, has_key: 1 },
        { name: 'ghost', url: '', model: 'x', lang: '', key: 'k', insecure: 1, has_key: 1 },
      ],
      4,
      D,
    );
    expect(p).toEqual([
      { used: true, name: '', url: D.url, model: D.model, lang: '', key: 'sk-0', insecure: false },
      { used: true, name: 'Groq', url: 'https://groq/v1', model: 'w3', lang: 'sv', key: 'gsk', insecure: true },
      unused(),
      unused(),
    ]);
    // Garbled: still four, profile 0 the defaults
    expect(fromStored(undefined, 4, D)).toEqual([added(D), unused(), unused(), unused()]);
    expect(fromStored([{ url: 5 as any, key: null as any }], 4, D)[0]).toEqual(added(D));
  });

  test('the one in use is one that is set up, or the first', () => {
    const p = fromStored([{}, { url: 'https://a/v1' }], 4, D);
    expect(inUse(1, p)).toBe(1);
    for (const v of [2, 3, 4, -1, 1.5, '1', null, undefined]) expect(inUse(v, p)).toBe(0);
  });

  test('a profile is called by its name, else its server, else its number', () => {
    expect(title({ ...added(D), name: '  Work ' }, 1)).toBe('Work');
    expect(title({ ...added(D), url: 'http://10.0.0.2:8000/v1' }, 1)).toBe('10.0.0.2:8000');
    expect(title({ ...added(D), url: '' }, 2)).toBe('Profile 3');
  });
});
