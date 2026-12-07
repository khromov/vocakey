# The settings page

The page the device serves on its setup hotspot and, behind a PIN, on the home network: a Svelte 5 app
(TypeScript), bundled and run by [Bun](https://bun.sh): `Bun.build` with `bun-plugin-svelte`, no Vite.

```sh
bun install          # once
bun run build        # build, and write ../main/settings_page.html, which the firmware embeds (not in git)
bun run typecheck    # svelte-check
bun run test         # unit tests (tests/)
bun run e2e          # build, then the page in headless Chrome against the mock device (e2e/)
bun run dev          # the page on :5174 (hotspot) and :5175 (PIN step), rebuilt and reloaded on save
```

## How it reaches the device

`bun run build` (`scripts/build.ts`, `scripts/page.ts`) has `Bun.build` bundle `src/main.ts` (the components
through `bun-plugin-svelte`) into one classic script and one stylesheet, in memory, and puts both inline into
`src/shell.html`. That becomes `main/settings_page.html`, which `main/CMakeLists.txt` embeds as it is
(`EMBED_FILES`). `main/provisioning.c` sends `<!doctype html><html lang=en class=ap>` (or `class=lan`) first, then
the file: the class tells the script which page to be.

Bun's bundler needs one helper to make a production Svelte bundle: Svelte's runtime guards its development code with
`if (DEV)`, `DEV` imported from `esm-env`, and Bun neither picks esm-env's production side by itself nor carries a
constant from one module into another. So a small plugin in `scripts/page.ts` turns those imports in Svelte's own
files into constants, found with acorn (Svelte's own parser), and Bun then drops the branches. An esm-env use it does
not know stops the build.

`bun run dev` (`scripts/dev.ts`) starts the mock device and serves the page as the device does, built the same way,
on :5174 (hotspot) and :5175 (home network), passing the page's requests to the mock. A change under `src/` rebuilds
it (about 0.1 s) and the browser reloads.

The built file is not in git. The firmware is built in the ESP-IDF container, which has no Bun, so the page is
built before it: by `tools/idf.sh` on the host before every firmware build (`build`, `all`, `app`), and in CI by the
frontend job, which hands it to both firmware builds as an artifact. `main/CMakeLists.txt` stops if it is missing.

The build reads from the firmware what the page must agree with (`scripts/device.ts`):

- the service defaults the reset buttons put back, and each field's limit, from `main/config_store.h`;
- the phrases' count and shared space, from `components/core/include/core/phrases.h`;
- the keyboard layouts the firmware has (`keymap_layouts[]` in `components/core/keymap.c`): the build refuses to
  run while `src/lib/layouts.ts` lists others.

Change one of those and the next build of the page follows it.

## What it supports

Bun's bundler does not lower syntax for older browsers, so the script is what Svelte's runtime is written in:
private class fields and methods, logical assignment, `replaceAll`. That needs Safari 15, Chrome 85 or Firefox 90.
An older browser (the hand-written page before this one worked in any captive-portal web view) cannot run the
script; a last, plain ES3 script in the shell then says the browser is too old, rather than leave the page black. The page uses XMLHttpRequest, not fetch, and the stylesheet avoids flex
`gap`.

## Talking to the device

As a form would: `application/x-www-form-urlencoded`, built from the form's own fields in their order, with
`clearkey`/`clearpass` before an emptied key or password and the PIN last on the home network. A success
(`200`) replaces the page with the device's answer page. `e2e/` checks those bodies byte for byte. Run against
another checkout with `E2E_ROOT=/path/to/checkout bun run e2e` (it uses that checkout's page and mock), the same
tests compare two versions of the page.

## The settings file

`src/lib/settingsfile.ts` writes and reads it; `src/components/SettingsFile.svelte` is its part of the page. The
device never sees the file: an export is built in the browser from `/config` (hotspot) or `/unlock` (home network,
asked again with the PIN, so the file is what the device has now, not what the page loaded), and an import fills the
form, which **Save** sends as usual. Version 1, indented JSON, every key always present:

```json
{
  "format": "vocakey-settings",
  "version": 1,
  "device": "VocaKey-A1B2",
  "firmware": "1.0-0614a31",
  "exported": "2026-12-07T10:00:00.000Z",
  "wifi": { "network": "HomeWiFi", "password": "<the Wi-Fi password>" },
  "transcription": {
    "endpoint": "https://api.openai.com/v1/audio/transcriptions",
    "model": "gpt-transcribe",
    "language": "",
    "apiKey": "<the API key>",
    "acceptAnyCertificate": false
  },
  "keyboard": { "layout": "se-mac", "sendKey": "cmd-enter" },
  "phrases": ["On my way!"],
  "display": { "rotation": "auto", "brightness": 6, "alwaysOn": true, "dimAfterSeconds": 30 },
  "sound": { "volume": 65 },
  "bluetooth": { "on": true },
  "updates": { "withoutAsking": false }
}
```

`sendKey` is one of `enter`, `cmd-enter`, `ctrl-enter`, `shift-enter` (send_key_t's order); `rotation` one of
`upright`, `upside-down`, `auto`; `dimAfterSeconds` 0 (never) or 15 to 300; `brightness` 0 to 8; `volume` 0 to 100.
An empty endpoint or model on the device is written as the default it stands for.

Reading one checks every value against the firmware's own limits (the same `DEVICE` the fields' `maxlength` comes
from, in bytes of UTF-8 as the device counts them) and refuses the whole file on any wrong type, length or range, or
an unknown `format` or `version`. A layout, Send key or rotation this firmware lacks is the exception: that setting
stays as it is, with a note. Display, Sound and the Bluetooth switch have no fields on the page: after an import, five
hidden fields carry them in the save, `bright`, `aon`, `dim`, `beep` and `ble`, after `orient`. A save without them
leaves the device's preferences alone; the device takes all five or refuses the save. `tests/settingsfile.test.ts`
covers the reading; `e2e/` the dialog, the download, the paste and the exact bodies.

With **Include the Bluetooth pairing** ticked in the dialog, the export also asks `POST /bonds` (the PIN on the home
network), and `bluetooth` gains the device's address and a line per pairing, which the page passes through as the
device wrote them (`core/bonds.h` has the grammar; the page checks only that, the device everything). `/bonds` also
says how many pairings the device has that a file cannot hold (`left`); the export's note says so, rather than that
nothing is paired, and the file never carries it:

```json
"bluetooth": {
  "on": true,
  "identity": "public C4:DE:E2:12:34:56",
  "pairings": ["b1.p0123456789ab.13-10-0000-…-00000000.13-10-0000-…-00000000.0003-0002-0_002a-0001-0.01"]
}
```

On import, a file's pairings go with the save only if the device's Bluetooth is running and its address (`btid`,
which `/config` and `/unlock` carry then) is the file's `identity`; the page asks the device again first. They go as
`btid` and `bond0`, `bond1`, ... after the preferences. Otherwise the page says why they are left out, and the rest
is imported.

## tools/cdp.ts: the page in Chrome, a command at a time

For testing by hand or by an agent: a small server keeps a Chrome running (headless unless `--headed`), and each
command is one call.

```sh
bun tools/cdp.ts serve --port 9444 &              # MOCK_PORT=4174 by default: `open mock-ap`, `open mock-lan`
bun tools/cdp.ts --port 9444 open mock-ap
bun tools/cdp.ts --port 9444 type '#ssid' 'My network'
bun tools/cdp.ts --port 9444 net                  # the requests so far, bodies included
bun tools/cdp.ts --port 9444 shot /tmp/page.png --full
bun tools/cdp.ts                                  # every command
```

On a real device, `--secrets FILE` names a JSON file, kept out of the repo, with the device's address and PIN:
`{"host": "192.168.1.23", "pin": "123456"}`. `open device` goes there, and `seed-pin` and `type-pin` use the PIN
without showing it. Everything the tool prints is filtered first: the PIN, the address, and the SSID, Wi-Fi
password and API key that the device itself sends are replaced with «labels», and a screenshot of the device's
page has those fields covered. It is a guard against showing them by accident, not a wall.
