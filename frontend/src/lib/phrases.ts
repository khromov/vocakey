// The space the phrases take, counted as the device counts it (core/phrases.c): each tidied as the device will
// tidy it (control characters out, then whitespace runs one space, the ends trimmed), in bytes of UTF-8, and a
// byte between each two.

export function tidy(v: string): string {
  return v
    .replace(/[\x00-\x08\x0b\x0c\x0e-\x1f]/g, '')
    .replace(/[ \r\n\t ]+/g, ' ')
    .replace(/^ | $/g, '');
}

/** Bytes of UTF-8. A string the encoder refuses (a lone surrogate) counts three a unit, as the most it could be. */
export function utf8(v: string): number {
  try {
    return unescape(encodeURIComponent(v)).length;
  } catch {
    return v.length * 3;
  }
}

export function used(phrases: string[]): number {
  let n = 0;
  let k = 0;
  for (const p of phrases) {
    const t = tidy(p);
    if (t) n += utf8(t) + (k++ ? 1 : 0);
  }
  return n;
}
