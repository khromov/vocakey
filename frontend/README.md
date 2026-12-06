# The settings page

The page the device serves on its setup hotspot and, behind a PIN, on the home network: a Svelte 5 app
(TypeScript), built with Vite and run by [Bun](https://bun.sh).

```sh
bun install          # once
bun run build        # build, and write ../main/settings_page.html, which the firmware embeds (not in git)
bun run typecheck    # svelte-check
bun run test         # unit tests (tests/)
bun run e2e          # build, then the page in headless Chrome against the mock device (e2e/)
bun run dev          # hot reload on :5174; run `python3 tools/preview_portal.py` first (dev:lan: the PIN step)
```

## How it reaches the device

`bun run build` (`scripts/build.ts`) has Vite compile `src/main.ts` into one classic script (`dist/app.js`) and one
stylesheet (`dist/app.css`), and puts both inline into `index.html`'s shell. That becomes `main/settings_page.html`,
which `main/CMakeLists.txt` embeds as it is (`EMBED_FILES`). `main/provisioning.c` sends
`<!doctype html><html lang=en class=ap>` (or `class=lan`) first, then the file: the class tells the script which
page to be. The shell's own first line stands in for that one while developing, so the build leaves it out.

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

Svelte 5's runtime needs `String.prototype.replaceAll` (Safari 13.1, Chrome 85), and the bundle is ES2020, so the
build targets Safari 14, Chrome 87 and Firefox 78. An older browser (the hand-written page before this one worked in
any captive-portal web view) cannot run the script; a last, plain ES3 script in the shell then says the browser is
too old, rather than leave the page black. The page uses XMLHttpRequest, not fetch, and the stylesheet avoids flex
`gap`.

## Talking to the device

As a form would: `application/x-www-form-urlencoded`, built from the form's own fields in their order, with
`clearkey`/`clearpass` before an emptied key or password and the PIN last on the home network. A success
(`200`) replaces the page with the device's answer page. `e2e/` checks those bodies byte for byte. Run against
another checkout with `E2E_ROOT=/path/to/checkout bun run e2e` (it uses that checkout's page and mock), the same
tests compare two versions of the page.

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
