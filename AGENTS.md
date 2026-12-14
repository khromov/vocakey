# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

VocaKey (formerly TapTalk Keyboard; the repo keeps the old name): ESP-IDF firmware (ESP32-S3, C plus C++ for the
screens) that records speech while a button is held, posts it to an OpenAI-compatible transcription endpoint, and
types the transcript as a USB or Bluetooth LE HID keyboard. Target: the Waveshare ESP32-S3-Touch-AMOLED-1.8 **V2**
(CO5300 + CST820) only. `README.md` is the user manual and has the full module map; `docs/hardware.md` has the pin
map and boot order, `docs/security.md` the threat model. `PERF_REPORT.md` and `DSP_REPORT.md` record why the
performance and audio code is the way it is, measured on the board; comments cite their item numbers.

## Commands

There is no ESP-IDF on the host. Builds run in the pinned `espressif/idf:v6.1.1` container. That tag is also in
`.github/workflows/deploy.yml`, `test/host/Makefile` and `tools/release.sh`; change all four together. The
settings page is built on the host by [Bun](https://bun.sh) (pinned in `frontend/package.json`): `tools/idf.sh` builds
it before every firmware build, so a firmware build needs Bun as well as Docker.

```sh
git submodule update --init                 # once: third_party/HaloWatch is needed to build
tools/idf.sh build                          # shipping build -> build/  (any idf.py subcommand except flash/monitor)
tools/flash.sh                              # flash build/ from the host (Docker on macOS cannot see USB)

# Bring-up build: no USB HID, console stays on USB-Serial-JTAG, Halo accepts serial commands
tools/idf.sh -B build-bringup -DSDKCONFIG=build-bringup/sdkconfig \
    -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bringup" build
BUILD_DIR=build-bringup tools/flash.sh

cd test/host && make test                   # every host suite + interop.py (C compiler and python3 only, ~5 s)
cd test/host && make test_sm && ./test_sm   # one suite
cd test/host && make test-linux             # same suites on glibc in the IDF container; run before pushing host-code changes

cd frontend && bun install                  # once: the settings page's toolchain (Bun, Svelte 5)
cd frontend && bun run build                # main/settings_page.html, not in git (tools/idf.sh build runs this first)
cd frontend && bun run test && bun run e2e  # unit tests; the page in headless Chrome against the mock device
python3 tools/preview_portal.py             # settings page from a mock device: hotspot :4174, LAN :4175
cd frontend && bun run dev                  # the page, rebuilt and reloaded on save: :5174 hotspot, :5175 PIN step
tools/ui_assets.sh                          # regenerate main/ui/src/halo_assets.* from main/ui/assets/halo.conf
tools/release.sh                            # reproduce CI's firmware parts and merged image into web/static/firmware/
tools/idf.sh size --format json2 --output-file build/size.json \
    && python3 tools/size_report.py build --size-json build/size.json   # CI's size report on build/ (ceilings: tools/size_budget.json)

# The measurement harness (test/device/README.md), on a bring-up board: boot, heap, stacks, CPU, uploads
# (`stt bench`, never types), frame rate into JSON; compare runs; screen snapshots. With esptool's Python (pyserial)
~/.local/share/uv/tools/esptool/bin/python test/device/perf_run.py run -o build-perf-x/run-1.json
cd test/host && make equiv-clips            # the level stage vs its frozen copy, on scripts/audio-tap/clips/ (local)
cd test/host && make equiv-mutants          # broken copies of the streamed level stage that test_cleanup_equiv must fail

cd web && npm ci                            # once, and after package-lock.json changes (Node 22.17+ or 24+)
cd web && npm run dev                       # the website; its installer flashes what release.sh put in static/firmware/
cd web && npm run check                     # svelte-check; CI runs it
cd web && npm run build                     # -> web/build/, served from the domain root (BASE_PATH for a prefix)
build/assets-venv/bin/python tools/site_screens.py   # build/video/takes-site/<scene> -> the 3D device's screen frames
```

`make test-linux` exists because glibc under `-std=c11` hides POSIX extras that Apple's libm exposes (`M_PI` once
passed on macOS and failed CI).

CI (`deploy.yml`) runs the host tests and a smoke test of the measurement harness (`perf_run.py` compiles; its
`--help` and every subcommand's parse), and the settings page's job: `bun run build`, whose page both firmware builds
take as an artifact, then `typecheck`, `test` and `e2e`. Then two firmware builds run in parallel (on a pull request a
third, main's, for the size report's comparison, below), and both refuse to build if `main/secrets.h` exists:

- The bring-up build is the only one that compiles the harness's firmware side and the debug code. Nothing of it
  is published.
- The shipping build reports its size and copies the installer's parts where `web/static/manifest.json` points
  (`tools/web_firmware.py assemble`, held to `build/flash_args` and checked before any is copied). It merges them into
  one image and checks both (`tools/web_firmware.py check --merged`).

The website builds alongside them (`npm run check`, `npm run build`). The firmware is then put next to the site's
`manifest.json`, checked again, and built with it into an nginx image (`web/Dockerfile`, `web/nginx.conf`). Only on
`main`, or in a manual run, does the image go to GHCR (`ghcr.io/khromov/vocakey-site`), and CapRover runs it as the
app `vocakey` at https://vocakey.dev/ (secrets `CAPROVER_SERVER`, `CAPROVER_APP_TOKEN`). The check holds the
partition table to `partitions.csv`, and NVS to where installed boards keep it (`INSTALLED_NVS`, 0x9000 + 0x6000): a
table that moves it fails, since an update from the site would lose the settings.

The size report is report-only and never fails CI. It compares the image and the static RAM (DIRAM
.text/.data/.bss, `_heap_start`, IRAM, PSRAM .bss) with the ceilings in `tools/size_budget.json`. The table goes on
the job summary, and on a pull request from this repository into one comment that each push edits. On a pull request from this
repository CI also builds main's shipping image (`base-page`, `firmware-base`): main as the PR's own build was merged
with it, on the ESP-IDF image main's `tools/idf.sh` names (so a toolchain bump shows its cost), measured by the PR's own
`tools/size_report.py`. The comment's table then has a "vs main" column (`size-diff`, a read-only job, so that the job
that comments never runs the PR's code). None of the three can fail the workflow: without main's figures the column
says so.

## Architecture

### Pure core vs. hardware

- `components/core/` is pure C with **no `esp_*` headers** and an empty `REQUIRES`. That is what lets
  `test/host/` compile the same sources natively. Keep it that way: logic that can be pure goes here and gets a host
  test.
- `main/` is the hardware side: drivers, tasks, the network, and the screens.
- Adding a core source file: list it in `components/core/CMakeLists.txt`, whose `SRCS` is explicit and does not
  glob. Then add it to `SRC` in `test/host/Makefile`, which globs only `keymap_*.c`. A new test suite goes in
  `TESTS` in the Makefile and in `.gitignore`.

### State machine: pure decision, impure execution

- `core/sm.c` holds `sm_step(state, event, guards) -> {next, actions bitmask}` and has no side effects. Every
  transition is tested in `test_sm.c`.
- `main/app_sm.c` owns the state, drains a FreeRTOS event queue, latches the guards from the events themselves, and
  executes the `ACT_*` bits.
- Other tasks only `app_sm_post()` events and read snapshots (`app_sm_state()`, `app_sm_has_pending()`). They never
  drive the flow directly. The file-level statics in `app_sm.c` are written only by the sm task.
- A `(state, event)` pair the machine does not handle is a deliberate no-op, because events really do arrive out of
  order. A new behavior means a new event and/or action in `sm.h`, a transition in `sm.c`, a test in `test_sm.c`,
  and the action's execution in `app_sm.c`.
- A settings save from the LAN page that arrives mid-dictation is deferred until the machine is quiet.

### Screens: Halo is single-threaded

- `third_party/HaloWatch` (submodule) provides Halo, the display driver, touch driver and UI engine.
- Only Halo's frame task may touch what is drawn. Other tasks call the setters in `main/ui.h`, which write a model
  under a spinlock; `update()` copies it once per frame. Slow work a tap asks for (NVS, Wi-Fi, Bluetooth) goes to
  the UI worker task as a job.
- Several task stacks live in PSRAM: Halo's frame and touch tasks (patch 0008) and `hid_type`, `button`, `orient`,
  `diag`, `beeper` (`main/psram_task.h`). Such a task must never start a flash operation, NVS reads included (the
  cache goes off, PSRAM with it, and spi_flash asserts): so no NVS in `update()`, `draw()` or a tap handler. `app_sm`,
  the `ui` worker, the NimBLE host, `net_stt`, `httpd` and `audio_cap` stay internal.
- `main/ui/ui.cpp` is one translation unit that `#include`s the screen headers (`ui_record.h`, `ui_settings.h`, …).
  It is compiled at `-O2`, whatever the project's level (`-Os`), because the wave rasterizer misses the frame budget
  at `-Og`.
- `main/linker.lf` places the zero-initialised statics of the screens and a few other files in PSRAM (its header says
  what may not go there). Internal RAM is the scarce resource on this board (the BLE controller alone takes a lot), so
  report internal-heap impact when adding anything resident.
- In a menu, the two hardware buttons follow the rotation (`core/menukey.c`): the top one is BOOT when upright and
  PWR when flipped. The bottom one goes back, or answers Not now. The owner's rule is that the top button does
  nothing in a menu, Restart and the Updates switch included (both are touch-only for security). Read
  `core/menukey.h` before you give it an action.

### Halo is never edited in place

`components/halo/CMakeLists.txt` copies the submodule's `libraries/Halo/src` into the build directory, applies
`components/halo/patches/*.patch` in name order, and compiles that copy with an Arduino shim
(`components/halo/shim/`). To change Halo, add or refresh a patch: a plain `git diff` taken at the HaloWatch repo
root. A patch that stops applying fails the build and names itself.

### Boot order is load-bearing (`main/app_main.c`)

1. NVS.
2. `ui_init()`. Halo creates the shared I2C bus and switches every AXP2101 LDO off, including the microphone's
   rail.
3. `pmic_init()` restores that rail, then the state machine, orientation, audio, beeper, buttons and BLE start.
4. TinyUSB **last**. Installing it moves the console from USB-Serial-JTAG to the composite CDC interface, so earlier
   logs appear only on the port you flashed from. `CONFIG_VOCAKEY_HID_DELAY_MS` holds it back for debugging.

### Dictation and typing path

1. `audio_capture.c` records 16 kHz mono into one static PSRAM clip. The level stage (`core/cleanup.c`) high-passes
   each chunk and measures its frames as the capture task keeps it; the release does the rest
   (`audio_clip_level()`, while the request connects), byte for byte what levelling the whole clip would. The
   device's own tones are kept out of the clip by timing, not by listening: `core/tonegate.c` takes when
   `beeper.c` played each tone and when I2S finished each microphone buffer. While the screen is dark the codec
   and I2S are off (`audio_capture_dark()`, `board_audio_sleep()`); a tone or a recording wakes them in about
   5 ms, on the beeper's or the capture task, never on Halo's frame task. Whether the path should be up is
   `core/audiopath.c`'s answer, and so is whether the speaker's amplifier sleeps with them (in the quiet only).
   `docs/hardware.md` has what stays on and why, measured.
2. `stt_client.c` streams a multipart body (`core/wav.c`, `core/multipart.c`) straight from PSRAM without copying.
   It asks for `response_format=json` (OpenAI's gpt-4o transcribe models accept nothing else), and
   `core/sttresp.c` takes the `text` member out of the answer; a plain-text answer is taken as is.
3. `hid_kbd_type()` runs `core/textnorm.c`, then `core/keymap*.c` (codepoint to HID step sequence; dead keys take
   two steps), then `core/typeplan.c` (press/release framing). `test_typesnap` freezes the exact reports this path
   produces for every layout and a fixed corpus, as hashes, so any change to what is typed fails it. Regenerate the
   golden table with `./test_typesnap --print` only when the change is meant to alter typing, and say so in the
   commit. If you change the path in `stt_client.c` or `hid_kbd.c`, mirror it in `test_typesnap.c`.
4. It types over USB or BLE (`hid_kbd_link()`). `core/pace.c` spaces the reports: at least
   `CONFIG_VOCAKEY_KEY_INTERVAL_MS` on USB, and the connection interval on BLE.
5. `core/undo.c` tracks the dictations since the last Send. Anything that could desync the host's text from the
   stack clears it.
6. A phrase joins at step 3. Up to 10 are written on the settings page (`core/phrases.c` tidies them), sharing
   `PHRASES_BYTES_MAX` (4,000 bytes), and kept in NVS as one blob, apart from `app_config_t`, whose copies would each
   grow by 4 KB. The Phrases screen (`ui_phrases.h`) posts
   `app_sm_phrase(k)`; `app_sm.c` reads phrase k from NVS, and `hid_kbd_phrase()` types it and then the Send chord,
   in `ST_SENDING`. It needs a host, not Wi-Fi, and leaves nothing for Undo.

### Light sleep while the screen is dark

- With Battery saver on, the screen dark and no computer on the USB cable the chip sleeps between the moments the
  radios need it (ESP-IDF's automatic light sleep). `core/sleepgate.c` decides (pure, `test_sleepgate.c`);
  `main/sleep_gate.c` gathers what it asks and holds the one power-management lock, `awake`, that keeps the chip up
  the rest of the time: Battery saver off, the screen lit or dimmed, a computer on the cable (or, for 5 s, new power
  on it or a sign of a computer on the bus), a button being dealt with. `docs/hardware.md` has the measurements.
- **Battery saver** is the owner's setting for all of this (`app_config_t.battery_saver`; Settings → Battery saver
  on the device, under Display on the settings page, `display.batterySaver` in a settings file), and it is **off by
  default**, also on a device that updates. Off, the gate never lets go of the lock and it is never quiet: the
  firmware must then run as it did before it could sleep (`docs/hardware.md` lists what still differs). So
  anything new that belongs to the sleep goes behind the gate's "quiet", not beside it. The state machine tells the
  gate (`sleep_gate_saver()`) at the start and whenever it applies the stored settings: no restart.
- A computer on the cable is known two ways. TinyUSB tells the gate from its interrupt handler
  (`tud_event_hook_cb()`, `sleep_gate_usb_seen()`): a request and a configuration always count, a reset of the bus
  once. The state machine's tick reads the power chip twice a second; "a computer has the keyboard"
  (`hid_kbd_usb_host()`) ends only at two readings in a row without power, never at one, and they are counted from
  when the computer configured the keyboard (`sleepgate_host_t` in core; both tasks use it under one lock).
- ESP-IDF's power management is on for the sleep alone. It is given one CPU frequency for every mode, so it never
  switches the clock, which stays Halo's (`components/halo/shim/arduino_shim.cpp`). Never give `esp_pm_configure()`
  a range of frequencies.
- "Quiet" is the state in which a sleep can happen. A task that wakes by the clock more often than every 8 ms stops
  the sleep altogether, and every other periodic wake-up costs one: periodic work waits for an event while quiet
  (`ui_quiet()`, `hw_button_quiet()`, `orient_quiet()` are told when), or its comment says what it costs.
- Those waits each run "a period from now". Putting them all on one grid, so that they wake the chip together, was
  built and measured on the board at 0 ± 2 mW, and removed (PR #31, `PERF_REPORT.md`): do not bring it back
  unmeasured.
- Wi-Fi's power saving has one owner, `net_wifi.c`: quiet, it listens to one beacon in
  `CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS` (`WIFI_PS_MAX_MODEM`, with `esp_wifi_coex_pwr_configure(true)`: with
  Bluetooth up the listen interval counts for nothing without it); a request to the settings page puts it back to
  every beacon for half a minute; an upload has the radio awake and wins (`sleepgate_wifi()` in core). Never call
  `esp_wifi_set_ps()` anywhere else. The calls wait for the Wi-Fi task, so the UI worker makes them
  (`net_wifi_ps_sync()`), never the task that starts or ends the quiet.
- An enabled driver holds a lock of its own (I2S, the display's SPI bus, I2C during a transfer, the radios while
  on). `sleep locks` on a bring-up console says who holds what. USB does not run in the sleep, and nothing on USB
  can wake the chip: that is why a computer on the cable keeps it awake.
- A pin that must end a sleep is armed with `gpio_wakeup_enable()`, by level, and its interrupt then goes by the
  level too: taken once and re-armed by its task (`hw_button.c`; the touch pin in Halo patch 0015). Every wired pin
  keeps in the sleep what it has awake (`board_sleep_pins()`): a new one goes on that list.
- While the chip sleeps the tick count runs up to 3 % fast; `esp_timer` stays exact. Time that matters is counted
  with `esp_timer`.
- A bring-up build's console keeps the chip awake as any computer does. `sleep window S` on that console takes the
  cable for a charger's for S seconds, to measure the sleep. The console's port is silent for that long (its USB pad
  is off) and answers again by itself: wait it out. `sleep` says what the gate holds and how much the chip slept.
  `sleep saver 1` switches Battery saver on for the gate alone, with nothing stored, to measure on a device whose
  setting is off; `ui saver 0|1` stores it as the switch on the device does.
- In the quiet the speaker's amplifier sleeps with the audio path (`core/audiopath.c`), and a press out of it waits
  `AMP_START_US` (board.c) for its tone, and its clip with it. Anywhere else it stays on in the dark. `sleep amp 0`
  keeps it on in the quiet too, to measure.

### Keyboard layouts are generated, never written from memory

- Windows/Linux tables come from `tools/gen_keymap.py` (Microsoft `.klc` files, which are not committed).
- macOS tables come from `tools/gen_keymap_mac.py` (`UCKeyTranslate` on an installed layout).
- `keymap_us`, `keymap_abnt2` and `keymap_pt` are maintained by hand.
- Adding a layout takes:
  - the generator run
  - the file in `components/core/CMakeLists.txt`
  - an entry in `keymap_layouts[]` (`components/core/keymap.c`)
  - an entry in `frontend/src/lib/layouts.ts` (then `bun run build` in frontend/, which refuses while the two lists
    differ)
  - an entry in `LAYOUTS` in `main/ui/ui.cpp`

### Settings page

- `frontend/` is the source: a Svelte 5 app (TypeScript), bundled by Bun itself (`Bun.build` with
  `bun-plugin-svelte`; no Vite). `bun run build` compiles it to one script and one stylesheet and puts both inline
  into `main/settings_page.html`, which `main/CMakeLists.txt`
  embeds (`EMBED_FILES`) and `provisioning.c` sends after the `<html class=ap|lan>` line that tells the script its
  mode. The built file is not in git: the IDF container has no Bun, so `tools/idf.sh` builds it on the host before
  every firmware build, and CI in its frontend job; `main/CMakeLists.txt` stops if it is missing.
- The build reads the service defaults, the field limits and the phrases' limits from `main/config_store.h` and
  `core/phrases.h`, and checks its layout list against `keymap_layouts[]`.
- The page talks to the device as a form would (`application/x-www-form-urlencoded`, built from the form's own
  fields, in their order) and shows the device's answer page after a save. The end-to-end tests
  (`frontend/e2e/`, headless Chrome against `tools/preview_portal.py`) check the exact bodies; `E2E_ROOT` runs them
  against another checkout, to compare two versions of the page. `frontend/tools/cdp.ts` drives the page one command
  at a time, on the mock or a real device, with the device's secrets masked in everything it prints.
- The same page is served on the setup SoftAP (captive portal, `core/dnsreply.c`) and on the LAN behind a PIN. Form
  parsing (`core/formdec.c`, `core/phrases.c`), DNS, and SSID escaping for the `/scan` JSON (`core/jsonesc.c`) all
  handle untrusted input; the host tests cover them, and fuzz the DNS replies. The page shows every value as text
  (Svelte's `{...}`); never `{@html}`.
- The settings file (`frontend/src/lib/settingsfile.ts`, format in `frontend/README.md`) is JSON the page writes and
  reads; the device never parses it. An import fills the form, and Save sends it as any save, with the device's own
  preferences (`bright`, `aon`, `dim`, `beep`, `ble`), which the state machine applies at its next quiet point. The
  Bluetooth pairings are never in it, by the owner's decision: the device has no way to export or import them, and
  after an erase the computer pairs again.
- The device's name, `VocaKey-A1B2` (`core/devname.c`, `net_device_name()`), is the setup hotspot's SSID and the
  Bluetooth keyboard's name; take it from there, never from the MAC directly.

### Configuration

- `sdkconfig` is generated and gitignored. Persistent options go in `sdkconfig.defaults`, or in `sdkconfig.bringup`
  for the bring-up build.
- An existing `sdkconfig` or build directory keeps its old values when `sdkconfig.defaults` changes. Delete them to
  pick the change up.
- App options are the `CONFIG_VOCAKEY_*` entries in `main/Kconfig.projbuild`.
- The version is `VOCAKEY_RELEASE` plus the git hash (`CMakeLists.txt`). `tools/idf.sh` passes it in because the
  container cannot read git from a worktree.
- Transcription profiles (`core/sttprof.h`): up to four, each a whole Transcription section, profile 0 under the NVS
  keys a single service always had (older firmware still reads it). `app_config_t.stt` is the profile in use, read by
  `config_load()`; `config_save()` writes neither it nor which one is in use: `config_save_profile()` and
  `config_use_profile()` do. The page sends profile 0's fields under their old names (`url`, `key`, ...) and the
  others' with a suffix (`url1`, ...), and `prof` only when it changed the one in use there.
- `main/secrets.h` (copy of `secrets.example.h`) optionally seeds NVS for bench builds. It is gitignored, and no
  image built with it may be shared.
- An install from the site keeps NVS, so it can hold a string too long for this firmware's field (TapTalk's, or a
  later VocaKey's). `config_load()` leaves it empty and marks it in `app_config_t.unreadable` (`core/cfgread.h`), never
  a default in its place: while the endpoint or the key is unreadable nothing is uploaded and a press says so, a key
  whose endpoint is unreadable is withheld, and a save leaves an unreadable value stored until the field gets one.

### Website

SvelteKit 3 in `web/`: config in `web/vite.config.ts` (no `svelte.config.js`), Svelte 5 runes, adapter-static, one
prerendered page. Imports use the `#lib` alias with the file extension (`'#lib/story.ts'`). The chapters in
`web/src/lib/story.ts` drive the copy, the three.js stage and the screen player. The device's screen plays frames cut
by `tools/site_screens.py` from captures of `tools/video/scenes/site-*.scene`, `dictation` and `undo`.
`web/static/manifest.json` points at four parts in `firmware/` (bootloader, partition table, blank otadata, app), which
CI (or `tools/release.sh`) supplies; they are never committed. Each is written at its own offset, never over NVS, so an
update from the site keeps the settings; ESP Web Tools' own "Erase device" box (`new_install_prompt_erase`) is the fresh
start. Never point the manifest at the merged image: its padding blanks NVS. ESP Web Tools' last step after a
successful install, an RTS reset that leaves this board in the ROM bootloader with the screen dark, is replaced by
`web/src/lib/install-reset.ts`: the RTC watchdog, armed to fire about 3 s after the install (the `espWebToolsReset`
plugin in `web/vite.config.ts` swaps it into `esp-web-tools/dist/flash.js`). Its error paths keep the RTS reset, which
leaves the board in the bootloader for a retry. A new ESP Web Tools whose code there differs, or that the build takes
in without the swap, stops the build until the replacement is checked against it. The install button's click is taken
too (`InstallSection.svelte`, `web/src/lib/installer.ts`): a port that is a running VocaKey (303a:4004) gets the update
request (`vocakey update`, as `tools/update_mode.py` sends it) and `UpdateDialog.svelte` waits for the tap on Restart.
Then the bootloader's port (303a:1001) goes to ESP Web Tools' dialog. Any other port goes there at once, as ESP Web
Tools' own `connect()` sends it. The share image `web/static/og.png` and
the share video `web/static/og.mp4` (its first frame is the image, which is also its poster) are rendered from the
`/og/` page by `web/scripts/og.mjs` and `web/scripts/og-video.mjs` (Playwright installed with `--no-save`; the video
also needs ffmpeg). Whenever `og.png` changes, run `og-video.mjs` too, and commit both. Likewise `favicon.ico` is
rendered from `favicon.svg` by `web/scripts/favicon.mjs`: run it whenever the SVG changes. Until the 3D stage draws its
first frame, the home page shows that frame as a picture, the screen on boot's Ready (`DevicePlaceholder.svelte`; the
intro's is inlined into the page's CSS so it comes with the first paint): `web/src/lib/stage/placeholder/`, rendered
from the `/placeholder/` page by `web/scripts/placeholder.mjs`. Run it again, and commit what it writes, whenever the
stage's first frame changes (the device's model or materials, the hero or the intro's first pose, the camera, the
lights) or boot's still does. So that the 3D takes over unseen, in a cross-fade, the screen comes on already at rest on
Ready at the first chapter (the boot scene plays only when scrolled back to), and the camera starts at `INTRO_DISTANCE`
on every screen, the distance the picture is taken from.

The docs pages (`/docs/<slug>/`) render `docs/*.md` at build time (`web/src/lib/server/docs.ts`, with `marked`), so
the Markdown stays the one source and reads the same on GitHub. Headings get GitHub's ids (`server/headings.js`, which
the link check shares); links to another published doc go to its page, anything else in the repo to GitHub, and a link
or anchor that does not resolve fails the build. Raw HTML shows as text, and a link may leave the repo only by http(s)
or mailto. `npm run check:links` (in CI after the build) checks every link in the built site. To publish a doc: add it
to `DOCS` in `web/src/lib/docs.ts` and its name and one-line description to `docs.pages` in `copy.ts`; an image it
shows must be in `IMAGES` in `server/docs.ts`. `docs/streaming-transcription.md` is deliberately not published.

The published docs are for people who use the device and are not technical: very simple language, nothing about how it
works inside. The site's Hardware and Security pages are `docs/boards.md` and `docs/what-is-saved.md` (the slugs stay
`hardware` and `security`). `docs/hardware.md` and `docs/security.md` are the developer's references: by the owner's
decision they are not published, they keep their names because the code and this file cite them, and each short page
ends with a link to its reference. The owner's line for the Security page: it says that the device saves the API key
and the Wi-Fi password, to keep in mind if it is lost or given away, without drama and without a word on encryption.

## Working with the physical board

- The attached board may be someone's configured device: on their Wi-Fi, paired to their computer. A real press of
  the talk button, Send or Undo types into that computer.
- Send synthetic touches (`tools/halo.py tap/press/swipe/...`) **only** in demo mode: run `tools/halo.py demo on`
  and confirm `demo=1`. Never send `pwr`, and never run `esptool erase-*`. The full rules are in
  `tools/video/README.md`, under "Safety first".
- Keep network details (SSID, IP, PIN) out of screenshots and the repo. Demo mode's made-up data exists for that.
- The shipping (HID) build reads one line from its console, the request to restart into the bootloader
  (`core/updreq.h`). `tools/flash.sh` sends it, the device asks on its screen (`ui/ui_update.h`), and the person has
  to tap Restart: ask them. With "Update firmware without asking" on (Settings → Updates, `update_unasked` in
  `app_config_t`), the device restarts without asking. Firmware from before that has no such question: the person
  switches it off (holds PWR until the screen goes dark; a tap would be Undo), then holds BOOT, taps PWR and
  releases BOOT. A running bring-up build flashes without buttons. Never send the request yourself outside a flash
  the owner expects.
- `main/ui/ui_debug.h` lists the `ui` console overrides for showing screens in states the hardware is not in
  (bring-up builds only).
- The shipping build's `diag` line (every 5 s on its console) ends with how much the chip has slept, in the last 5 s
  and since the start: with a computer on the cable, never; the sum is what a night on a charger left behind.
