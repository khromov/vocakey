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
it before every firmware build, so a firmware build needs Bun as well as Docker. The website is built, tested and run
by Bun too, pinned in `web/package.json` and as the base image's tag in `web/Dockerfile`: change the two together (the
image's build stops if they differ).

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
# (`stt bench`, never types), frame rate into JSON; compare runs; screen snapshots. With esptool's Python (pyserial).
# It refuses to bench a board whose endpoint is the VocaKey server (--vocakey-server, or --no-stt for the rest)
~/.local/share/uv/tools/esptool/bin/python test/device/perf_run.py run -o build-perf-x/run-1.json
python3 test/device/perf_run_test.py        # what of the harness needs no board: where a bench uploads, and that rule
cd test/host && make equiv-clips            # the level stage vs its frozen copy, on scripts/audio-tap/clips/ (local)
cd test/host && make equiv-mutants          # broken copies of the streamed level stage that test_cleanup_equiv must fail

cd web && bun install                       # once, and after bun.lock changes
cd web && bun run dev                       # the website, and the transcription API with the mock engine (no model);
                                            # its installer flashes what release.sh put in static/firmware/
cd web && bun run check                     # svelte-check; CI runs it
cd web && bun run test                      # the transcription API's unit tests (mock engine) and the speech
                                            # engine's that need no model (~15 s)
cd web && bun run build                     # -> web/build/, a Bun server, for the domain root (BASE_PATH for a prefix)
cd web && bun run preview                   # that server on :3000 with the mock engine (bun run start: with the model)
cd web && bun run check:links               # every link in the built pages
cd web && bun run check:server              # the built server answers as nginx did, and the API answers
cd web && bun run check:runtime             # the installed ONNX Runtime loads and runs a small model (no speech model)
cd web && bun run e2e                       # builds, then the API over HTTP against the built server
cd web && bun scripts/stt-bench.ts --model-dir .model --text    # the speech engine here: downloads the model (295 MB)
                                            # into web/.model, times it, prints what it hears
cd web && STT_MODEL_DIR=.model bun test tests/stt e2e/engine.test.ts   # the engine with the model, against the
                                            # reference (~1 min), and the built server with it (after bun run build)
build/assets-venv/bin/python tools/site_screens.py   # build/video/takes-site/<scene> -> the 3D device's screen frames
cd web && node scripts/promo-video.mjs      # with npm run dev up: the 30 s promo -> web/static/media/vocakey-promo.mp4
```

`make test-linux` exists because glibc under `-std=c11` hides POSIX extras that Apple's libm exposes (`M_PI` once
passed on macOS and failed CI).

CI (`deploy.yml`) runs the host tests and a smoke test of the measurement harness (`perf_run.py` compiles; its
`--help` and every subcommand's parse; `perf_run_test.py`), and the settings page's job: `bun run build`, whose page
both firmware builds take as an artifact, then `typecheck`, `test` and `e2e`. Then two firmware builds run in parallel
(on a pull request a third, main's, for the size report's comparison, below), and both refuse to build if
`main/secrets.h` exists:

- The bring-up build is the only one that compiles the harness's firmware side and the debug code. Nothing of it
  is published.
- The shipping build reports its size and copies the installer's parts where `web/static/manifest.json` points
  (`tools/web_firmware.py assemble`, held to `build/flash_args` and checked before any is copied). It merges them into
  one image and checks both (`tools/web_firmware.py check --merged`).

The website builds alongside them, with Bun: `bun run check`, `test` (the speech engine's tests that need no model
among them), `build`, `check:links`, `check:server` and the API's tests against the built server (`bun test e2e`).
The engine with its real model runs only when asked for (the `engine` job: a manual run with `real_model` ticked, or
a pull request with the label `real-model`): the model's download and checksums, `stt-bench.ts`, the engine's tests
against the reference and `e2e/engine.test.ts`, on the runner's x86-64, with the model kept in the cache.

The firmware is then put next to the site's `manifest.json` (`web/build/client/firmware/`), checked again
(`tools/web_firmware.py check web/build/client`), and built with the site into an image (`web/Dockerfile`: Bun, the
built server, its run-time packages). The image is started there with the mock engine and checked from inside its
container (`check-server.ts --firmware`: every file, each firmware part whole and with its compressed copies, the
API), and its ONNX Runtime, which the mock engine never loads, runs a small model there (`check-runtime.ts`), before
the image goes anywhere. Only on `main`, or in a manual run, does the image go to GHCR
(`ghcr.io/khromov/vocakey-site`), and CapRover runs it as the app `vocakey` at https://vocakey.dev/ (secrets
`CAPROVER_SERVER`, `CAPROVER_APP_TOKEN`). The firmware check holds the partition table to `partitions.csv`, and NVS to
where installed boards keep it (`INSTALLED_NVS`, 0x9000 + 0x6000): a table that moves it fails, since an update from
the site would lose the settings.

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
   `core/audiopath.c`'s answer. `docs/hardware.md` has what stays on and why, measured.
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
  default**. Off, the gate never lets go of the lock and it is never quiet: the firmware must then run as it did
  before it could sleep (`docs/hardware.md` lists what still differs). So anything new that belongs to the sleep goes
  behind the gate's "quiet", not beside it. The state machine tells the gate (`sleep_gate_saver()`) at the start and
  whenever it applies the stored settings: no restart.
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
- Transcription profiles (`core/sttprof.h`): up to four, each a whole Transcription section, profile 0 under NVS keys
  with no number in them (`stt_url`, `apikey`, ...). `app_config_t.stt` is the profile in use, read by
  `config_load()`; `config_save()` writes neither it nor which one is in use: `config_save_profile()` and
  `config_use_profile()` do. The page sends profile 0's fields with no suffix (`url`, `key`, ...) and the others' with
  one (`url1`, ...), and `prof` only when it changed the one in use there.
- The default service is the VocaKey server, the free one at vocakey.dev (`CONFIG_DEFAULT_STT_URL` and `_MODEL` in
  `main/config_store.h`; `core/vkserver.h`): the owner's decision, with no migration from OpenAI's, the default
  before it. The model a request there names is `vocakey`, an alias that means the VocaKey server's current model:
  the server chooses the real one and can change it without a firmware update, so never put a model's own name
  there. On the settings page each profile is **Use VocaKey server** or **Use my server**
  (`frontend/src/lib/profiles.ts`). Nothing is stored for the choice: a VocaKey profile is one whose endpoint is that
  URL, and a new device or profile starts as one. `CONFIG_MY_SERVER_STT_URL` and `_MODEL` (OpenAI's) are what **Use my
  server** starts from. A profile's own API key never goes to the VocaKey server: the page sends `clearkey` with every
  save of such a profile, and for any request to its host (`vkserver_host()`) `stt_client.c` sends the firmware's
  built-in key in its place, whatever is stored. Copy about the server says that recordings and their transcripts
  are never saved (or not kept), and never "nothing is saved" or "no logging": the server writes log lines about its
  work (timings, never a recording or a transcript), and the proxy in front of it logs connections.
- What guards or reads a request to the VocaKey server goes by the endpoint's **host** (`vkserver_host()`: any
  scheme, port, path or capitals), never by the URL to the letter (`vkserver_is()`, which only names a profile): the
  key, as above; "Accept any certificate", never stored, read back or used for that host (`vkserver_any_cert()`); and
  the screen's line for a refusal (`sttresp_refusal()`: its 429 and 503 read "Server busy - try again", since the
  device never has two requests under way). A new rule about that server goes by the host too. The page has the same
  test (`atVocaKey()` in `profiles.ts`), and so have the mock device and `perf_run.py`; each is held to the
  `vkserver_host()` cases of `test/host/test_vkserver.c`, so add a case there, not a fourth list.
- A key that comes with a profile on the VocaKey server (stored beside that endpoint, or in a settings file) is
  never shown or sent there, and an export leaves it out; **Use my server** puts it in the key field, at OpenAI's, to
  keep or to clear (`moded()` in `profiles.ts`).
- The built-in key (`VKSERVER_KEY_B64` in `core/vkserver.h`, decoded for each request by `vkserver_key()`) is a speed
  bump against scanners and casual reuse of the address, the same in every device, and not a secret: never call it
  one. The repo holds it in base64 only. **Never write it out decoded anywhere in the repo**: not in code, a test, a
  comment, a document or a commit message (the host test checks its length and that it is printable, no more). It is
  never stored in NVS, shown on the settings page or written to a settings file. Changing it cuts off older firmware,
  whose 401 from that host reads "Update the firmware".
- `main/secrets.h` (copy of `secrets.example.h`) optionally seeds NVS for bench builds. It is gitignored, and no
  image built with it may be shared. Only a value that was filled in counts (`core/seed.h`): with an API key the
  seed sets profile 1 to OpenAI's; without one (left as the example has it, or emptied) the device starts on the
  VocaKey server.
- The firmware reads only the settings it writes itself: nothing is kept for another firmware's (TapTalk's, an older
  or a later VocaKey's), by the owner's decision, since no device but the owner's own is in use. A setting that is not
  stored gets its default, which is how a new device starts and how a new setting appears. A stored string that does
  not fit its field, or that is not a string, is taken as not stored (`get_str()` in `main/config_store.c`). A stored
  number that is not a value is the default (the Send key, the rotation, the two switches); the preferences set on
  the device's own screens (brightness, dimming, the tones' volume) are instead clamped to the nearest value in range
  (`clamp_ui_prefs()`). Nothing stored may stop the boot. A profile slot without an endpoint is no profile, whatever
  else is left under its keys: it reads back all empty, and a profile made there later gets no key from it
  (`sttprof_load()`, `sttprof_keeps_key()` in `core/sttprof.h`).
- Three things stay as they are for the device in use: the NVS namespace (`taptalk`), every key's name, and the size
  of every stored string's field. Never rename a key, and **never make a field smaller** (it may grow). A stored
  value that no longer fits reads as not stored, so firmware with a shorter endpoint field would take a long endpoint
  for none: profile 1's recordings would go to the VocaKey server unasked, and the other profiles would be gone,
  deleted for good by the next save from the settings page. `main/config_store.c` holds each field, and the phrases'
  count and space, to a floor (`NEVER_SMALLER`): raise the floor when a field grows, never lower one.

### Website

SvelteKit 3 in `web/`: config in `web/vite.config.ts` (no `svelte.config.js`), Svelte 5 runes, adapter-bun (a Bun
server, below), every page prerendered. Imports use the `#lib` alias with the file extension (`'#lib/story.ts'`). The
chapters in `web/src/lib/story.ts` drive the copy, the three.js stage and the screen player. The device's screen plays
frames cut by `tools/site_screens.py` from captures of `tools/video/scenes/site-*.scene`, `dictation` and `undo`.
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
also needs ffmpeg; these, `favicon.mjs` and `placeholder.mjs` are the site's only scripts that run on Node, which is
what Playwright supports). Whenever `og.png` changes, run `og-video.mjs` too, and commit both. Likewise `favicon.ico` is
rendered from `favicon.svg` by `web/scripts/favicon.mjs`: run it whenever the SVG changes. Until the 3D stage draws its
first frame, the home page shows that frame as a picture, the screen on boot's Ready (`DevicePlaceholder.svelte`; the
intro's is inlined into the page's CSS so it comes with the first paint): `web/src/lib/stage/placeholder/`, rendered
from the `/placeholder/` page by `web/scripts/placeholder.mjs`. Run it again, and commit what it writes, whenever the
stage's first frame changes (the device's model or materials, the hero or the intro's first pose, the camera, the
lights) or boot's still does. So that the 3D takes over unseen, in a cross-fade, the screen comes on already at rest on
Ready at the first chapter (the boot scene plays only when scrolled back to), and the camera starts at `INTRO_DISTANCE`
on every screen, the distance the picture is taken from.

The promo video, `web/static/media/vocakey-promo.mp4` (1920 × 1080, 30 fps, 30 s; committed, linked from no page), is
filmed from the `/promo/` page by `web/scripts/promo-video.mjs` (Playwright and ffmpeg, as for the share video; a few
minutes). It tells the home page's story with the site's own parts: the 3D device (placed by the page itself,
`StageOptions.framing`, larger than the home page's layout rule has it), the real screen frames, the chat card and the
display face, then an end card in the share image's composition. What it says is `copy.text.promo` in `copy.ts`, per
beat; when, and which chapter the 3D story is in meanwhile, is `BEATS` in `web/src/lib/promo.ts`. A story beat must last
as long as its chapter's screen scene, the last one counted only up to where the story's device starts to fade
(`DIP_OUT` before the end card): the page checks that against the frames' manifest before it films, and the build checks
that the story's beats are its chapters in order (a chapter added, removed or reordered between them stops `npm run
build` until `BEATS` follows). Open `/promo/` on the dev server to watch it play with the frames it will be filmed with
(`?t=S` opens it paused at S seconds), and `--still S` films one frame. Every frame is the same on every run, and the
same filmed in order or reached by fast-forward: the stage is stepped a frame at a time (`StageOptions.manual` and
`StageHandle.advance()`; a manual stage ignores the pointer), the screen player has every scene loaded first
(`preload()`), the chat card is stepped too (`manual`, `advance()`), and the page's CSS and Svelte animations are held
on the film's clock (`createAnimationClock()` in `promo.ts`, which also runs Svelte's transition hand-overs itself
instead of leaving them to the browser's next frame). The soundtrack is silent until the owner supplies the music:
`--music FILE` when filming, or with `--remux` on the existing video, without filming again. `--frames DIR` keeps the
frames, and `--frames DIR --encode-only` encodes the ones already in it without filming: what to run after an encode
that failed, which keeps its frames and says where. Film it again, and commit the video, whenever its words, its timing,
or what it shows (the stage, the screen frames, the chat card, the sticker) change.

The docs pages (`/docs/<slug>/`) render `docs/*.md` at build time (`web/src/lib/server/docs.ts`, with `marked`), so
the Markdown stays the one source and reads the same on GitHub. Headings get GitHub's ids (`server/headings.js`, which
the link check shares); links to another published doc go to its page, anything else in the repo to GitHub, and a link
or anchor that does not resolve fails the build. Raw HTML shows as text, and a link may leave the repo only by http(s)
or mailto. `bun run check:links` (in CI after the build) checks every link in the built site. To publish a doc: add it
to `DOCS` in `web/src/lib/docs.ts` and its name and one-line description to `docs.pages` in `copy.ts`; an image it
shows must be in `IMAGES` in `server/docs.ts`. `docs/streaming-transcription.md` is deliberately not published.

The published docs are for people who use the device and are not technical: very simple language, nothing about how it
works inside. The site's Hardware and Security pages are `docs/boards.md` and `docs/what-is-saved.md` (the slugs stay
`hardware` and `security`). `docs/hardware.md` and `docs/security.md` are the developer's references: by the owner's
decision they are not published, they keep their names because the code and this file cite them, and each short page
ends with a link to its reference. The owner's line for the Security page: it says that the device saves the API key
and the Wi-Fi password, to keep in mind if it is lost or given away, without drama and without a word on encryption.

The owner's rule for the VocaKey server in what people read: it is described once, and named almost nowhere else.
The published docs have it in two places, both in `docs/getting-started.md`: one short sentence in the introduction
(out of the box it is the free VocaKey server), and the one full description at the top of "Use your own speech
service" (free; Cohere Transcribe 2.0 Nano, an open speech-recognition model by Cohere, on a server in the EU;
recordings and their transcripts never saved; its 14 languages), which also recommends an account of one's own. Setup's
step 4 only says to leave Transcription as it is. `docs/what-is-saved.md`, `docs/custom-endpoints.md` and
`docs/boards.md` do not mention it, and `README.md` names it once, with a link to that section. Do not explain it
anywhere else, and do not add a line about it to the Security page. The developer's references (`docs/security.md`,
this file, `frontend/README.md`) keep their detail.

### The site's server

`bun run build` makes a Bun server in `web/build/` (`@sveltejs/adapter-bun`; `bun ./build` runs it): the pages in
`prerendered/`, every other file in `client/`, each text file with its `.br` and `.gz` copies, the server's code in
`server/`. It took nginx's place, and answers as nginx did. `web/scripts/check-server.ts` holds the built server to
that, file by file, in CI and again inside the image:

- The pages, `manifest.json` and the firmware keep their names from one release to the next, so each must be asked
  about again before it is used (`Cache-Control: no-cache`): an install must never write the last release's firmware
  from a cache. Only `/_app/immutable/`, named after its content, is kept (`public, max-age=31536000, immutable`).
- adapter-bun sets no `Cache-Control` on a page or a static file, and answers them before SvelteKit and its hooks see
  the request. So `web/src/lib/server/front.ts` goes around the adapter's own call to `Bun.serve`, from
  `web/src/instrumentation.server.ts` (the file SvelteKit runs before the server starts), and adds `no-cache` to
  whatever does not say otherwise, and `charset=utf-8` to every text type. A new adapter-bun that hands Bun its files
  another way would lose that without a word: `check-server.ts` is what says so.
- The front serves the firmware itself, from `build/client/firmware/` as it is when the server starts. The adapter's
  table of files is made at build time, CI adds the firmware afterwards, and the adapter compresses no `.bin`:
  `web/scripts/compress.ts` makes the firmware's `.gz` and `.br` copies, in the image's build.
- `/docs/hardware` goes to `/docs/hardware/` by a path alone (`./hardware/`), never by a URL with this server's own
  scheme and port, which would leave https. The pages' links are relative (`paths.relative`), so they need that slash.
- Only what the built server loads when it runs is in `dependencies`; the image installs those and nothing else. What
  the pages use (three.js, the fonts, ESP Web Tools) is bundled at build time: `devDependencies`.

The image (`web/Dockerfile`) is `oven/bun:<version>-slim`: Debian, because ONNX Runtime, which runs the speech model,
is built for glibc. `onnxruntime-node` comes with ONNX Runtime for every platform (297 MB): the image keeps its own
(46 MB for linux/x64, chosen by the build's `TARGETARCH`) and drops Bun's install cache, which holds it all again.
`web/scripts/check-runtime.ts` runs a model on what is kept, on the main thread and on a worker's (CI, in the image):
change what the image keeps only with that check. It runs no package's scripts, and `onnxruntime-node`'s postinstall
must stay that way (it only fetches GPU providers): never add it to `trustedDependencies`. The server listens on port
80 in its container, where CapRover expects the app, and runs as root. It keeps the model in `/data/model`
(`MODEL_DIR`): `/data` is to be a persistent directory of the CapRover app, or the model is downloaded again at every
deploy. CapRover's nginx is the one proxy in front, so the image sets `ADDRESS_HEADER=X-Forwarded-For` and
`XFF_DEPTH=1` (adapter-bun's settings): the address nginx adds, the last in the header, is the client's. With another
proxy in front of that one `XFF_DEPTH` is 2. Without the header (the image run by hand) every client counts as one
address.

### The transcription API

The same server answers `POST /v1/audio/transcriptions` (https://vocakey.dev/v1/audio/transcriptions): OpenAI's
transcription request, free and best effort. The code is `web/src/lib/server/stt/` (pure of SvelteKit, so `bun test`
runs it) and the two routes in `web/src/routes/v1/`; `service.ts`'s header has the order a request goes through.

- **The key.** A request must carry `Authorization: Bearer <key>`, the key every VocaKey firmware carries
  (`stt/key.ts`). It is a speed bump, not a secret: it turns away a client that is not VocaKey and found the address.
  The repository and the firmware keep it in base64 only, to have the phrase out of plain sight: never write it
  decoded, anywhere (tests decode it when they run). It is checked first, and a request without it gets 401, "Update
  the VocaKey firmware.", and takes no place in the queue and none of its address's share. It is not free: its upload
  is still read to its end and thrown away, like every early answer's (below). `VOCAKEY_KEYS`
  (base64 keys, separated by commas) replaces the built-in key with a list, so that a new key can be taken beside the
  old one during a change; taking the old one off the list cuts off every firmware that still carries it. The firmware carries the same base64
  (`VKSERVER_KEY_B64`, `core/vkserver.h`), and `test/host/vkkey.py` (in `make test`, so in CI) fails if the two differ.
- **The request** is OpenAI's multipart form. `file` is a PCM WAV: the device's 16 kHz mono 16-bit, or any other
  (8/16/24/32-bit integers, 32-bit floats, any channels, 8 to 48 kHz), averaged to one channel and resampled
  (`wav.ts`). Anything else is a 400 that says what is accepted. `language` goes to the engine when it is one of the
  engine's own (`types.ts`), else the engine detects it; `response_format` is `json` (the default), `text` or
  `verbose_json`; `prompt` and `temperature` are ignored, and so is `model`: the firmware sends `vocakey` for a
  VocaKey profile, which means whatever model this server runs, so the server can change it without a firmware update. The upload is read by the service itself and
  counted as it comes, so the 4 MiB limit holds for the whole body, with or without a `Content-Length`, and for
  whatever is in it; a form has 32 parts at most, counted before it is taken apart. They are counted by the boundary
  in the `Content-Type`, and the parser is handed that same boundary, never the header as it came, so the two cannot
  read it differently. So the header must be `multipart/form-data` with one `boundary`: 1 to 70 of RFC 2046's
  characters, in quotes or not, a space only in quotes and not last; and beside it, before or after, a `charset` at
  most, which is not used (`boundaryOf()`, `service.ts`). Anything else, another parameter or a space by the `=`, is a
  400 ("The form's boundary could not be read."), not a guess: Bun's own parser once read a boundary in such a header
  that the count had not seen. The headers common clients send are taken, and the tests send them: the firmware's,
  curl's, Python's requests' and httpx's, Node's fetch's (the openai package), the browsers', .NET's (quoted), Go's,
  and with a `charset` Apache HttpClient's (5 by default, so openai-java's; 4 when one is set) and feign-form's.
- **Nothing heavy on the main thread**, which also serves the website. Of a recording the service reads the WAV's
  header and no more; the job carries the file as it was uploaded, and the engine's thread converts it (mono,
  16 kHz) when the job's turn comes, before it transcribes it: up to a quarter of a second for 4 MiB at an odd rate,
  3 ms for the device's own. The mock engine converts where it is called. Keep it so: no `decodeWav()` in
  `service.ts`.
- **The answers.** Errors are OpenAI's `{"error": {"message", "type", "code"}}`, and each message is one short
  sentence, for the device's screen. The device maps the status: 401 no key, 400 a request that cannot be used, 413
  over 120 s of audio or 4 MiB, 408 an upload still coming after 60 s (the device shows "Server error 408"), 429 the
  address already has two requests in flight, 503 busy (the queue is full, or the uploads being read hold 64 MiB) or
  not ready yet, 500 the transcription failed. `GET /v1/health` says `{"ready", "running", "waiting"}`, needs no key,
  and tells nothing about anyone. `GET /v1/whoami` tells a requester the address the server takes its request to
  come from (`address`, which its requests are counted by, and `forwarded_for`), and nothing is kept or logged.
  After a deploy, `curl https://vocakey.dev/v1/whoami` should show your own public address: if it shows a private
  address or the proxy's, `XFF_DEPTH` is wrong, and every client is counted as one.
- **The queue** is the owner's [bun-boss](https://github.com/khromov/bun-boss) on SQLite in memory (`queue.ts`): no
  database server, nothing on disk. One transcription at a time, on two threads (`STT_SLOTS`, `STT_THREADS`), up to 20
  more wait in the order they came (`STT_QUEUE_MAX`, below), nothing is retried. A job is an id; the recording stays
  in the service's memory, and the job's row is deleted when the job ends. bun-boss's workers poll, and SQLite has
  no LISTEN/NOTIFY, so adding a job wakes them (`notifyWorker`): a job reaches an idle worker in about 2 ms, where
  the poll alone took a second.
- **The queue's limit** is a count, by the owner's decision: 20 recordings may wait (`STT_QUEUE_MAX`; 0 is no waiting
  at all), not counting the one being transcribed, and a request that finds the queue full gets 503 at once, "VocaKey
  server is busy. Try again soon.", before its upload is looked at. Nothing else is weighed: not how long the
  recordings are, nor how fast the server is. So the server sets no time on a wait, and the device stops waiting
  after 60 s (`STT_TIMEOUT_MS`, `main/stt_client.c`): **with long recordings, the last ones in a full queue can wait
  longer than that, and then time out on the device.** At the speeds measured (0.09 to 0.25 s of work for a second of
  audio, below), twenty dictations of 10 s ahead are 18 to 50 s of work; twenty of a minute each are two to five
  minutes. The server once worked out when each recording would be done, from what a second of audio cost, and
  refused by a deadline; the owner took that out for this count (PR #39): do not bring it back. A request is counted
  in the same step as it is let in, with nothing awaited between (`#transcribe`, once its upload is in): requests
  that arrive together must not all be let in on one count, and of a burst of 30 one is transcribed, 20 wait and 9
  get 503. What is counted is every job against the slots and the places together (`#full()`), not the waiting ones
  alone: a job waits for some milliseconds even when a slot is free for it. The job of a client that hung up leaves
  the queue and frees its place, and one that is being transcribed is given up: the engine gets the request's signal
  and stops at its next step; until the engine has let go, that job keeps its slot and its address's place, and
  `/v1/health` counts it as running. A job that has started and still has its client runs to its end. The server is
  reached over IPv4 only, so an address counts as it is given (`address.ts`); requests with none (no proxy header)
  count together.
- **Uploads in memory.** The uploads being read, from every address together, hold 64 MiB at most
  (`maxUploadBytes`, `service.ts`), whatever the queue holds: until it is a job, an upload takes about 3.5 times its
  size at its peak, while it is read and taken apart (measured on Bun 1.4.5), so 64 MiB, 16 recordings of 4 MiB at
  once, take some 220 MiB, in the process that also serves the site. An address's share alone would let many
  addresses take as much as they liked. What is counted is the bytes that have come, piece by piece, and not the
  number of uploads or what they say their length is: an upload that is slow from its start holds next to nothing,
  and turns nobody away (a count of uploads did, in PR #48's first version: 32 that sent a byte every few seconds
  took every place). A request that finds the 64 MiB held gets the full queue's 503 at once, and one whose next piece
  would pass them gets it then; either upload is thrown away as every early answer's is, and what it held is let go
  of when it is answered. **The budget bounds memory, and no more.** Senders that send nearly 4 MiB each at full
  speed and then stall hold it until their 408, and can come again: 8 addresses with two connections each held all
  64 MiB for 75 s, at about 1.1 MB/s, and an honest device got 503 throughout. What protects against that is
  CapRover's nginx, which reads a request's whole body before Bun sees any of it (`proxy_request_buffering on`, its
  default): behind nginx the same senders held nothing, and the device got 200 every time. So Bun must never be
  reached directly, and that buffering must not be turned off.
- **Early answers still read the upload**, to its end, and throw it away. Bun closes the connection under a client
  that is still sending, and a device, which reads the answer only once it has sent everything, would see a broken
  connection in place of the status (so would nginx: a 502). Keep `drain()` in `service.ts`. It waits 60 s at most
  (`drainSeconds`, as long as a device waits for anything) and then lets go of the upload: a client that sends a
  byte now and then would otherwise have its request read, and its answer held back, for as long as it liked, and
  without the key at no cost. An upload that is read for its form has 60 s too (`uploadSeconds`), however it
  trickles (Bun's idle timeout starts again at every byte): one still coming then is let go of and answered 408,
  "Upload too slow: 60 seconds at most." A device's takes some seconds (`PERF_REPORT.md`). After either end the
  answer goes out, and Bun keeps the connection all the same: it throws away whatever more comes on it, holding none
  of it (memory stayed flat, measured on Bun 1.4.5), until the client closes it or is silent for 120 s.
- **Nothing of a request is kept**, and that is the service's promise: the recording is in memory until its job ends,
  the transcript goes into the response and nowhere else, an address is remembered only while it has a request in
  flight. The log gets one line for each transcription, by the owner's decision: when (UTC), how many seconds of
  audio, how long it took and how long it waited (`stt: 2026-12-14T13:05:12Z transcribed 4.5 s of audio in 0.31 s
  (waited 0.0 s)`), and a line when one fails. Never an address, a recording, a transcript, the language or a header,
  and no line for a request that was refused.
- **The engine** is behind `types.ts`'s `Engine` (below). `STT_ENGINE=onnx` (the default) downloads the model into
  `MODEL_DIR` if it is not there (`model.ts`) and loads it (`engine.ts`); `mock` answers a fixed text after a wait in
  proportion to the audio, and is the default under `bun run dev` and what the server's own tests run. The server
  never waits for the engine: the site answers from the first moment, the API answers 503 until the engine has
  loaded, and an engine that does not start is tried again, ever more rarely.
- **Stopping.** At SIGTERM the service stops at once (`hooks.server.ts`): whoever waits or is being transcribed gets
  503, so does a request whose upload is still coming once it has come, and the process ends when the engine's
  threads have. adapter-bun alone would wait for the requests under way, for longer than Docker gives a container.
  Nothing may end the process before `stopStt()` is done: a thread cut off in the middle of a model run crashes Bun.
  `stopStt()` is one stop however often it is called, and covers a start that is still under way: the queue that is
  starting is closed, the model's download is broken off (the stop signal goes into `ensureModel()`; what it had of
  a file is removed), and an engine that is loading is closed when it has loaded. It never rejects: nothing waits for
  it at the signal, and Bun ends the process at once on a rejection that nobody handles. Each step that fails is
  logged (`stt: the stop failed: ` and the error's first line) and the next is taken all the same, so that no failure
  hides another: the engine's close, the queue's stop (one that was still starting too), the close of an engine that
  was loading. The start under way is still waited for, and the service is let go of, even when the log itself
  throws.

Its settings, all from the environment (`stt/config.ts`; a value that cannot be used stops the server at its start):
`STT_ENGINE`, `MODEL_DIR` (`./.model`; `/data/model` in the image), `STT_SLOTS` (1: transcriptions at a time),
`STT_THREADS` (2: the engine's threads for each), `STT_QUEUE_MAX` (20: recordings that may wait for a slot),
`STT_PER_IP` (2), `VOCAKEY_KEYS`, and for the mock `STT_MOCK_COST` and `STT_MOCK_TEXT`. `STT_DEADLINE_S` and
`STT_COST_SEED` were the estimate's and are gone: left in an environment, they are not read. Three limits are the
build's, in `web/vite.config.ts`: Bun reads 8 MiB of a body at most (the API's own limit, 4 MiB, answers in OpenAI's
shape below that, at the byte that passes it); it gives a silent connection 120 s, twice what a device waits (Bun's
default is 10 s; `CONNECTION_IDLE_TIMEOUT` sets another); and SvelteKit's check of a form's origin is off
(`csrf.trustedOrigins: ['*']`), because a device sends no `Origin` and the site has no login, cookies or form actions
for that check to protect. Do not add any without turning it back on for them. The 120 s end an upload that has
stalled and a connection kept open after its answer. They do not end a wait for a transcription, in the queue or
under way (measured on Bun 1.4.5): that ends when the client hangs up, or the proxy in front does.

### The speech engine

What transcribes is Cohere Transcribe 2.0 Nano (Apache-2.0), on the CPU, by `onnxruntime-node`. The rest of
`web/src/lib/server/stt/` is the engine's:

- **The model** (`model.ts`). Cohere publishes PyTorch weights only; what runs is a community export to ONNX with
  4-bit weights, and Cohere's own tokenizer. `MODEL` pins every file to a repository, a commit and a SHA-256 (295 MB
  in all), so the weights that were compared with the reference are the weights that run. `ensureModel()` downloads
  what is missing into `MODEL_DIR` at the server's start, to a temporary name until a file is whole and checked, and
  is safe at every start. Changing the model means changing `MODEL` and running the comparison again.
- **The engine** (`engine.ts`, `worker.ts`) keeps `STT_SLOTS` copies of the model, each in a worker thread of its
  own: a model run holds its thread for seconds, and on the main thread it would stop the website for as long. A run
  cannot be broken off, so a clip is given up (its signal aborts) and a thread is stopped (`close()`) only between two
  runs: at the next decoder step, or when the encoder is through with the piece it is on, some seconds at most. A
  clip that was given up fails for its caller only then, when its thread has let go and the slot is free (one that
  still waited for a slot fails at once): the service takes a call's end for a free slot, and hands out its next
  job. The engine takes samples or a WAV file as it was uploaded (`types.ts`), which the thread converts.
- **What a thread does** apart from the model (the messages, a clip given up, the stop) is `slot.ts`, which
  `worker.ts` runs with the model and `tests/stt/stand-in-worker.ts` with a transcriber that only waits, in steps
  that cannot be broken off. `tests/stt/slots.test.ts` holds the engine's handling of its threads to that with every
  `bun run test`, with no model: who gets which clip, a clip given up, a thread that dies or will not stop.
- **One clip** (`transcriber.ts`): the log-mel features (`features.ts`, with PyTorch's dither noise, `dither.ts`), the
  encoder, a greedy decode, the tokens back to text (`tokens.ts`). A clip over 35 s is cut where it is quiet and its
  texts are joined (`chunks.ts`). All of it is transformers' own front end written again, and held to it by the
  tests. The transcript is the model's `clean` mode. A clip under a tenth of a second is answered '' with no model
  run. `language` is one of `types.ts`'s `LANGUAGES`, or the model detects it.
- **In the built server** the worker is a chunk of its own: a plugin in `web/vite.config.ts` (`sttWorker`) replaces
  the engine's `new URL('./worker.ts', import.meta.url)` with that chunk's path, and stops the build if the line is
  not the one it knows. From the sources (dev, the tests, the scripts) Bun runs the line as it stands.
- **The reference** is Cohere's own code on Cohere's own weights: `web/scripts/stt-reference/reference.py` (run by
  `uv`, with transformers) writes `web/tests/stt/fixtures/reference.json`, the transcripts, tokens and sample
  features of the committed clips (`make-fixtures.ts` speaks them with macOS's voices; the WAVs are committed because
  another macOS may speak differently). `tests/stt/` holds the engine to it: `features`, `tokens`, `model` and `slots`
  need no model and run with every `bun run test`; `engine.test.ts` needs `STT_MODEL_DIR`. `web/scripts/stt-compare.ts
  --model-dir .model --fixtures` prints the engine's transcripts against the reference, clip by clip.
  `web/e2e/engine.test.ts` (with `STT_MODEL_DIR`) runs the built server with the model.
- **How fast it is** on a machine, and what it takes: `cd web && bun install && bun scripts/stt-bench.ts --model-dir
  .model --text` (on the server too: it downloads the model there). It prints the seconds of computing for a second of
  audio, alone and with every slot busy, the memory, and how late a timer on the main thread was meanwhile. Measured:
  0.09 on an M3 with one slot on two threads (the default), peaking at about 0.7 GB of memory. With two slots on one
  thread each: 0.15 on an M3, 0.155 on CI's x86-64 runner, 0.20 to 0.25 in a 2-core linux/arm64 container, and 1.0 to
  1.3 GB at the peak, since each slot loads its own copy of the model (onnxruntime-node cannot share one between
  threads). One slot on two threads is the default for that memory, and because a lone request, the usual case on a
  free service, is answered about 1.6 times as fast; two slots get through about a fifth more audio when busy.
  Nothing in the server goes by that figure: it says how long a full queue takes (the queue's limit, above).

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
