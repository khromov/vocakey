import { describe, expect, test } from 'bun:test';
import { device, firmwareLayouts } from '../scripts/device';
import { PageError, withoutEsmEnv } from '../scripts/page';
import { host, tlsHost } from '../src/lib/endpoint';
import { layoutValues } from '../src/lib/layouts';
import { tidy, used, utf8 } from '../src/lib/phrases';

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
    expect(d.max).toEqual({ ssid: 32, pass: 64, key: 255, url: 255, model: 63, lang: 15 });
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
