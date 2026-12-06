// The keyboard layouts the device can type with, as the settings page lists them. The HOST decodes our keystrokes
// through its own layout, so the choice must match the computer being typed into, not a preference.
//
// US has no AltGr layer, so one table is right on every OS. The rest are per OS: Windows and Linux share the
// national layouts these tables come from (tools/gen_keymap.py); macOS arranges its Option layer its own way, so
// its tables come from macOS itself (tools/gen_keymap_mac.py).
//
// The values are the names in keymap_layouts[] (components/core/keymap.c). scripts/build.ts refuses to build while
// the two lists differ, so a layout added to the firmware must be added here too.

export type Layout = [value: string, label: string];

export const ANY_COMPUTER: Layout = ['us', 'English (US) — any computer'];

export const LAYOUT_GROUPS: [group: string, layouts: Layout[]][] = [
  [
    'Windows / Linux',
    [
      ['uk', 'English (UK)'],
      ['us-intl', 'English (US International)'],
      ['de', 'Deutsch'],
      ['es', 'Español — España'],
      ['es-la', 'Español — Latinoamérica'],
      ['fr', 'Français (AZERTY)'],
      ['it', 'Italiano'],
      ['abnt2', 'Português — Brasil (ABNT2)'],
      ['pt', 'Português — Portugal'],
      ['se', 'Svenska'],
      ['ua', 'Українська (Enhanced)'],
    ],
  ],
  [
    'macOS',
    [
      ['se-mac', 'Svenska (Swedish - Pro)'],
      ['ua-mac', 'Українська (Ukrainian)'],
    ],
  ],
];

/** Every value, for the build's check against the firmware (a function, so the page itself does not carry it). */
export function layoutValues(): string[] {
  return [ANY_COMPUTER[0], ...LAYOUT_GROUPS.flatMap(([, l]) => l.map(([v]) => v))];
}
