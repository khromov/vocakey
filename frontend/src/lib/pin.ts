// The PIN is fixed until replaced on the device, so the browser keeps it. Storage can be missing or refuse
// writes (private windows, captive-portal sheets); the page works without it, the PIN is just asked for every
// time. The key keeps the project's old name, so browsers that remember the PIN from before the rename still go
// straight in.
const KEY = 'taptalk.pin';

export function savedPin(): string {
  try {
    return localStorage.getItem(KEY) || '';
  } catch {
    return '';
  }
}

/** Remembers the PIN, or forgets it given ''. */
export function keepPin(v: string) {
  try {
    if (v) localStorage.setItem(KEY, v);
    else localStorage.removeItem(KEY);
  } catch {}
}

export function storageWorks(): boolean {
  try {
    localStorage.length;
    return true;
  } catch {
    return false;
  }
}
