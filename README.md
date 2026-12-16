# VocaKey

**Hold a button. Speak. Let go.** VocaKey turns the final transcript into
keystrokes, over USB or Bluetooth. To the connected host, it is simply a
standard keyboard.

*Formerly TapTalk Keyboard, forked from
[jrfferreira/taptalk-keyboard](https://github.com/jrfferreira/taptalk-keyboard).*

[![A 30-second video: the device beside a computer. Holding its button turns it into a red wave that follows the voice, the words are typed into the computer, and Send presses Enter; then its settings and the setup QR code. Click to play.](web/static/media/vocakey-showcase.jpg)](web/static/media/vocakey-showcase.mp4)

*30 seconds, no sound. The device's screen is the real firmware, recorded frame
by frame ([`tools/video`](tools/video/README.md#the-finished-videos-composepy)).*

### [→ Install it from your browser](https://vocakey.dev/)

No toolchain, no command line. Chrome or Edge, a USB-C data cable, about a
minute. After setup, there is no driver, desktop app, browser tab, or companion
software on the computer: plug it into any host that accepts a standard USB
keyboard and it types there. Give it your Wi-Fi and it works, with no account:
it starts on a free transcription service, and your own transcription endpoint
(plus an API key when it needs one) is one switch away.

| Ready | Listening | Transcribing | Send or undo |
| :---: | :---: | :---: | :---: |
| ![The main screen, ready to record](docs/screenshots/main.png) | ![Recording, 47 seconds in](docs/screenshots/listening.png) | ![Transcribing](docs/screenshots/transcribing.png) | ![A dictation waiting for Send or Undo](docs/screenshots/pending.png) |
| **Settings** | **Keyboard layout** | **Display** | **Setup hotspot** |
| ![The Settings list](docs/screenshots/settings.png) | ![The keyboard layout picker](docs/screenshots/layout.png) | ![Display settings](docs/screenshots/display.png) | ![The setup hotspot's QR code](docs/screenshots/setup.png) |

Captured from the device itself with `tools/halo.py` (see
[the bring-up build](#bring-up-build)).

---

## The board

Firmware for the **Waveshare [ESP32-S3-Touch-AMOLED-1.8](https://www.waveshare.com/esp32-s3-touch-amoled-1.8.htm?&aff_id=202794)**
(affiliate link) — a 1.8" round-cornered
AMOLED with touch, a microphone, and USB wired straight to the ESP32-S3.

Waveshare first sold this board as **V1**. It sells only **V2** now, and this
firmware runs on V2 only.

| | Display | Touch | This firmware |
|---|---|---|---|
| **V2** | CO5300 | CST820 | ✅ supported, confirmed on hardware |
| **V1** | SH8601 | FT3168 | ❌ not supported |

[docs/hardware.md](docs/hardware.md) has the details: which chip is driven by
what, the boot order, and how to reflash.

## How it works

```
hold the button             →  16 kHz mono WAV into PSRAM
release                     →  multipart HTTP(S) POST to a transcription endpoint
transcript comes back       →  typed as USB or Bluetooth HID keystrokes
```

It types only after the final transcript arrives. Streaming speech-to-text
revises its guesses, and a keyboard cannot take a word back without a volley of
backspaces.

## Your transcription, your choice

VocaKey is not tied to an account or a hosted service. Each transcription
profile on its setup page is one of two things:

- **Use VocaKey server**, the default: a free service, with no account and no
  API key of your own.
  [Getting started](docs/getting-started.md#use-your-own-speech-service) says
  what it is.
- **Use my server**: any OpenAI-compatible `POST /v1/audio/transcriptions`
  endpoint, model name, an optional language, and an optional bearer key. It
  starts as OpenAI's, for your own key there.

With **Use my server** you can:

- Use OpenAI with your own key.
- Point it at a compatible provider.
- Point it at your own server on your LAN; a local server can omit the key,
  and one with a self-signed certificate works with **Accept any certificate**.
- Keep up to four of them as **profiles** and switch between them on the
  device: a cloud service and your own server, say, or the same service in two
  languages.

The ESP32 records and sends the audio, then behaves as a keyboard. It does not
run a general-purpose speech-to-text model itself. See
[docs/custom-endpoints.md](docs/custom-endpoints.md) for the exact request
format and local-network security guidance.

## Setup

No credentials are compiled in. On first boot the device has no stored SSID, so
it raises its own Wi-Fi network and shows a QR code.

1. Scan the QR code, or join `VocaKey-XXXX` with the eight-digit password on
   screen. That password is regenerated from the hardware RNG every boot.
   `VocaKey-XXXX` is the device's name, four hex digits from its MAC address,
   the same every boot; the Bluetooth keyboard has the same name.
2. A setup page opens by itself. Pick your Wi-Fi from the nearby networks (or
   type its name), and choose the keyboard layout your computer is set to.
   **Transcription** can stay as it is; **Use my server** there shows the
   endpoint, the model and the API key, set to OpenAI's to start with. If the
   computer will be
   reached over Bluetooth rather than a USB cable, the page's **Bluetooth**
   section says the device is ready to pair: pair it from the computer now, or
   later. It is listed under the hotspot's name, `VocaKey-XXXX`.
3. The device saves the settings and joins your network. It does not reboot:
   on this board a software reset powers it off.

**Transcription profiles.** The **Transcription** section of the page holds up
to four profiles, numbered 1 to 4, each a whole service: a name (optional), the
endpoint, the model, the language, the API key and **Accept any certificate**.
At the top of each is the choice of the two above: the default (also for a
profile you add) leaves only the name and the language to set, and **Use my
server** shows the rest. A profile on the default never holds an API key:
switching a profile to it deletes that profile's stored key with the save
(the [security notes](docs/security.md#the-vocakey-server) have the rest).
Tap a number's tab to see or change that profile, **Add profile** on an empty
one, **Use this profile** to make it the one in use, and **Remove profile** to
delete one that is not in use; Save applies it all. On the device,
**Settings → Transcription** lists the profiles by name (without one, by the
service's name or the endpoint's host) and a tap puts one in use, from the
next dictation on. While a profile other than 1 is in use, the main screen shows its number on
a small disc in its colour, left of the Wi-Fi icon.

Once it is on your network, the same settings page is served at the device's
address. Open **Settings → Wi-Fi** on the device (the gear button at the left
under the big one, then the first card) to see that address and the six-digit
**PIN**.
The page asks for the PIN before it shows any settings,
and the device checks it again on every save and erase; five wrong PINs lock
the page until you open that Wi-Fi screen again. The PIN stays the same across
restarts, so your browser remembers it and goes straight in next time, and
**New PIN** on that screen replaces it. **Setup hotspot** brings back the setup
network above; while the device has a network to return to, the setup screen
has a **Back** button. Erasing your details also erases the PIN, the device's
own preferences and any Bluetooth pairings.

The page also has the device's **Bluetooth** screen: the switch, what the link
is doing, **Pair a computer** and **Forget computer**. Those act at once, as
they do on the device, rather than on Save.

**Settings file.** Under **Settings file**, near the bottom of the page,
**Export settings** saves everything the device has stored to a file named for
it, `vocakey-XXXX-settings.json`: the Wi-Fi network and its password, the
transcription profiles with their API keys and the one in use, the keyboard layout, the Send key, the
phrases, Update firmware without asking, and what is set on the device itself
(Display, Sound and the Bluetooth switch). It asks first, because the file
holds the Wi-Fi password and the API keys as plain text: keep it as you would
keep the keys. **Import settings** fills the page in from a file; nothing
changes on the device until you tap **Save**, which applies it as any save
does (after the dictation under way, if there is one). The file can come from
another VocaKey, to set a new one up like an old one. The PIN is not in it,
nor the Bluetooth pairing, nor anything the device finds out for itself (the
networks nearby, whether a computer is connected). So after an erase, an
import brings every setting back but not the pairing: remove the device from
the computer's Bluetooth settings, then pair it again as the first time. A
phone's sign-in sheet, where the setup page usually opens, may neither save
nor open files: **No file? Show the text** shows the file's text to copy, and
**Paste a file's text instead** takes it back.

## Using it

- **Talk:** hold the big button on the screen (or the words above it, "Ready"
  and the line under it: they are part of the button), or the **BOOT** button,
  and speak. Release to transcribe and type. While you hold it, the button becomes
  a red wave that moves with your voice, and the ring around it fills over the
  two minutes a recording may last, turning amber for the last 15 seconds.
  On the main screen BOOT works without looking: the tones confirm the press,
  the release, and any error. (In a menu it does not dictate: see below.)
- **Send / Undo:** once a dictation has been typed, the Undo and Send buttons
  either side of the big button light up. Send strikes Enter (or the chord
  chosen in settings); Undo backspaces the dictation just typed. On the
  hardware buttons, a short tap of **BOOT** is Send, while holding it starts
  another recording, so you can dictate several phrases before sending; a tap
  of **PWR** is Undo, and plays the error tone when there is nothing to undo.
  Undo takes the phrases back one at a time, newest first, as far back as the
  last Send. Typing into another computer, or typing or an Undo being cut
  short, starts the count again.
- **Phrases:** the speech-bubble button beside Settings opens a list of up to
  ten fixed texts, written on the settings page under **Phrases**. They share
  one space of 4,000 bytes: about 4,000 characters of English, half that of
  accented or Cyrillic text, in one phrase or spread over ten. A bar under the
  title shows how much is used, and a save over it is refused. Tap one and
  it is typed, then sent with the Send key, as if dictated and sent in one go;
  the screen goes back to the main one to show it going out. It needs a
  computer to type into, not Wi-Fi. A dictation still waiting for Send goes
  with it (the Send key submits both), and neither can be undone after. The
  cards are numbered as the page numbers them. A phrase with a character the
  computer's layout cannot type (an emoji, Cyrillic on a Latin layout) is not
  typed at all, since it would be sent incomplete; an accent the layout lacks
  is typed as its bare letter, as in a dictation.
- **Buttons in the menus:** while Settings, a screen it opens, Phrases, the
  setup screen or the firmware-update question is open, the two hardware
  buttons are the menu's: neither dictates, sends nor undoes there, and they
  play no tone. The **bottom** one goes back one screen (from the first, to
  the main screen), answers the update question with Not now, and is the
  setup screen's Back when it has one. The **top** one does nothing in a
  menu; once you go back to the main screen it does its main-screen job at
  once, even before the animation has finished (upright, BOOT dictates).
  Upright, BOOT is on top and PWR under it; with the screen turned upside
  down (by Rotation, or Automatic) PWR is on top. A press on a screen that is
  dimming, dimmed or dark only lights it. Restart on the update
  question and the "Without asking" switch take a tap: a button pressed
  without looking must never let a computer flash the device.
- **Power off:** hold **PWR** for four seconds. After the first second the
  screen shows a ring closing as the time runs out; let go before it closes and
  the board stays on. A short press of PWR switches it back on.
- **USB or Bluetooth:** the switch in Settings → Bluetooth decides. Switched
  on, with a computer paired, it types over Bluetooth and nowhere else, whether
  or not a USB cable is in (so it works the same on a computer's port, a
  charger, a power bank or its battery). Switched off, or on with nothing
  paired yet, it types over USB. Pair it from the computer's Bluetooth
  settings, where it is listed as `VocaKey-XXXX`: the name the Bluetooth
  screen shows under its title ("Shown as"), the same as the setup hotspot's.
  A new computer can pair only while nothing is paired yet, in the first three
  minutes after power-on, or for three minutes after **Pair a computer** on the
  device or on its settings page.
  Earlier firmware called the keyboard "VocaKey Keyboard". A computer that
  paired with it under that name may go on showing the old name until you
  remove the device there and pair it again; it still connects and types
  meanwhile, since the pairing itself is kept.
  There is one connection at a time, so a second computer can pair only while
  the first is not connected (that button is unavailable while it is). The
  Bluetooth icon next to USB is blue while pairing is open and green while a
  paired computer is connected. **Forget computer** (tap it twice) deletes
  every pairing. Bluetooth is on by default, and while nothing is paired
  anyone nearby can pair: switch it off if you only type over USB, or pair
  your own computer first ([security notes](docs/security.md#bluetooth)).
- **Nothing to type into yet:** press to talk with no USB computer attached
  and no computer paired over Bluetooth (or with Bluetooth switched off), and
  the device opens its Bluetooth screen instead of recording, with the error
  tone: that is where a computer is paired. With a computer paired but out of
  range it only says "No computer connected".
- **Settings on the device:** the gear button at the left under the big one opens Settings — Wi-Fi,
  Bluetooth, Transcription (which profile is in use), the keyboard layout, the
  Send key, Display (brightness, Always On, how soon the screen dims, rotation),
  Battery saver, Sound (the tones' volume, or silent) and About (firmware,
  battery, network, how long the device has been running and what last
  restarted it). A swipe from the left edge goes back.
  Whatever needs typing (the Wi-Fi password, the endpoint, the model, the
  language, the API key) is on the settings page.
- **Always On:** left alone for the time set in Display → Dim after (15
  seconds to 5 minutes, or never), the screen fades to near-dark and stays
  there, the same screen at a very low brightness, nudged a few pixels once a
  minute so nothing burns in. A touch or either hardware button brings it back
  to full brightness, and the touch presses what it lands on, as on a lit
  screen: hold the big button to dictate, or tap Settings, straight from the
  dimmed screen. The screen rests, and the processor slows to a third of its
  speed until it lights again; Wi-Fi, Bluetooth and USB stay up. With Always
  On switched off, the screen goes black instead, and the touch that lights it
  presses nothing. The panel then sleeps rather than go on scanning a black
  picture; it lights about a tenth of a second later than a dimmed one does.
  The microphone and the speaker's codec rest with it, and the touch screen
  looks for a finger less often: a very light, quick tap on the black screen
  may take a second one. BOOT still starts a dictation at once, with its tone.
- **Battery saver:** saves battery while the screen is off. It is off by
  default. Turn it on in Settings → Battery saver on the device, or under
  Display on the settings page; it applies at once. It only works when Always
  On is off, because only then does the screen go fully off. With it on, the
  processor sleeps while the screen is off and no computer is on the USB
  cable (on the battery or a charger). Wi-Fi and Bluetooth stay connected,
  and BOOT, a touch or PWR wake the device as before (PWR within a fifth of a
  second). Wi-Fi then listens to the network less often, so the settings page
  can take a moment longer to open while the screen is off. If something
  doesn't work as expected, turn it off: the device then works as it did
  before.
- **Orientation:** upright by default, with both buttons under your right
  thumb. Display → Rotation also offers upside down, and Automatic, which uses
  the board's accelerometer to pick between the two.

> [!WARNING]
> The endpoints and API keys (every profile's) are stored **unencrypted**. Sixty seconds with the
> board and a USB cable is enough to read them back. Use a dedicated, limited
> key where your service requires one, and erase it before the board leaves your
> hands.
> [docs/security.md](docs/security.md) explains the trade-off rather than
> pretending it away.

## Status

Confirmed on hardware, end to end: **hold → speak → release → the transcript is
typed into the host.**

| | |
|---|---|
| Display, touch and UI (Halo) | ✅ on hardware |
| Settings on the device | ✅ on hardware |
| Dimming and Always On | ✅ implemented; hardware validation pending |
| PMIC, Wi-Fi, microphone capture | ✅ on hardware |
| Setup portal (SoftAP + captive portal) | ✅ on hardware |
| Transcription over HTTPS (multipart, OpenAI) | ✅ on hardware |
| Configurable OpenAI-compatible endpoint | ✅ implemented; hardware validation pending |
| A free default service, with no API key of your own | ✅ implemented; hardware validation pending |
| USB HID typing, composite with a CDC console | ✅ on hardware |
| Browser installer | ✅ works |
| Driver or companion software on the host | ✅ none required |
| Confirmation beeps, diagnostics heartbeat | ⚠️ shipped, not yet re-tested on the board |
| Bluetooth LE keyboard (NimBLE) | ✅ on hardware |
| BOOT hold-to-talk | ✅ on hardware |
| BOOT tap Send, PWR tap Undo | ✅ implemented; hardware validation pending |
| BOOT and PWR in the menus: the bottom one goes back (Not now, setup Back) | ✅ implemented; hardware validation pending |
| Phrases: up to ten, typed and sent with one tap | ✅ implemented; hardware validation pending |
| PWR hold to power off after 4 s, with a countdown on screen | ✅ the PMIC's setting and the countdown on hardware; the hold itself, with a finger on the button: hardware validation pending |
| Settings page on the LAN, PIN first | ✅ on hardware, from Chromium and WebKit; on a phone: validation pending |
| Bluetooth on the settings page | ✅ on hardware: the state and the switch, from Chromium and WebKit; Forget from Chromium; Pair against a mock device only |
| Settings file: export and import on the settings page | ✅ on hardware, on the home network, from Chromium: export, an import that changed the device's own preferences, and an import back that left every setting as it was; the hotspot and a phone's sign-in sheet: validation pending |
| The Bluetooth screen opening when there is no computer to type into | ✅ the screen opening, on hardware; a real press with no computer: validation pending |
| Upright, upside down, and auto-flip (QMI8658) | ✅ implemented; hardware validation pending |
| Selectable keyboard layouts — 14, see below | ✅ implemented; macOS tables checked against macOS's own layout data, hardware validation pending |
| Cyrillic: Ukrainian | ✅ implemented; hardware validation pending |

The setup page asks which layout the *computer* is set to — the host decodes
our keystrokes through its own layout, so the two must match.

- **For Windows and Linux** (12): US, UK, US International, Portuguese
  (Brazil ABNT2 and Portugal), Spanish (Spain and Latin America), French
  AZERTY, German QWERTZ, Italian, Swedish, and Ukrainian (Enhanced).
- **For macOS** (2): Swedish - Pro and Ukrainian. US works on any computer.

Accents type natively (dead keys where the layout composes them). A character
the layout cannot produce falls back to its bare letter (`ação` arrives as
`acao` on US), and emoji are skipped rather than mangled. A Cyrillic layout
has no Latin letters at all, so English words inside a Ukrainian dictation are
dropped unless you switch the computer's layout.

No table is written from memory. The Windows/Linux tables are generated from
Microsoft's layout definitions by `tools/gen_keymap.py`. macOS places its
Option layer differently (on Swedish - Pro, `{ [ ] } \ |` and `€` all move),
so the macOS tables come from macOS itself: `tools/gen_keymap_mac.py` types
every key through an installed layout with `UCKeyTranslate`. Adding a layout is
one generator run, an `<option>` in the portal and an entry in the device's
picker (`LAYOUTS` in `main/ui/ui.cpp`). Chinese and Japanese cannot be typed by
any driverless keyboard: those scripts need an IME on the host, which composes
text interactively on screen.

## Develop

### Get the source

The display engine comes from a git submodule, so clone with it:

```sh
git clone --recurse-submodules https://github.com/khromov/vocakey.git
```

In a clone made without it, run `git submodule update --init` once.

`third_party/HaloWatch` is [HaloWatch](https://github.com/khromov/HaloWatch)
(MIT), whose Halo library drives the display, the touch screen and the UI. The
submodule is never edited: `components/halo/` copies the library's sources into
the build directory, applies `components/halo/patches/*.patch` to that copy in
name order, and compiles it with a small Arduino-API shim
(`components/halo/shim/`). If the submodule moves and a patch stops applying,
the build stops and names the patch. The patches:

| Patch | What it does |
|---|---|
| `0001-flip-180` | Turns the picture and the touch screen 180° at run time (`halo_flip`) |
| `0002-keep-log-levels` | Keeps the app's per-tag log levels while Halo streams a screenshot |
| `0003-safe-mode-one-start` | Halo's no-display safe mode after two crash resets lasts one start, not until power is cut |
| `0004-dma-prefill-and-priority` | Starts each band's SPI clock only once the DMA has data ready, and gives the display's DMA channel priority |
| `0005-pwr-button-edges` | Reports that the PWR button went down or came up, which is how a hold that was let go is told from one that powers the board off |
| `0006-esp-idf-6` | Builds against ESP-IDF 6: a GDMA header that moved, a renamed constant, the light-sleep wake cause read the new way |
| `0007-cold-draw-in-flash` | Keeps the drawing primitives the screens never or seldom draw in flash, not IRAM |
| `0008-task-stacks-in-psram` | Puts the frame and touch tasks' stacks in PSRAM |
| `0009-no-serial-wait` | Starts without waiting 300 ms for a USB serial terminal, and makes the second drawing core's semaphores only when it draws |
| `0010-idle-frame-rate` | Lets a still screen be updated on only every n-th refresh (`halo_frame_every`), woken for the next refresh by anything that changes (`halo_frame_wake`, touch reports, the battery); the TE interrupt wakes the frame task only at the refresh it waits for |
| `0011-panel-sleep-wake` | With the panel asleep (`halo_display_on(false)`), runs the frames by the clock instead of waiting for a TE that never comes, so a wake goes straight to Sleep Out; keeps Display Off until the whole new picture is in the panel's memory, so the stale one from before the sleep is never shown |
| `0013-nav-closing` | Says when the one screen over the main one is closing for good (`halo_nav_closing`): a back let go, or the back command. A top-button press is then the main screen's at once (upright, BOOT dictates) instead of waiting out the animation |
| `0014-touch-low-power-scan` | Lets the app put the touch chip in its own low-power scan while the panel sleeps and the board stays awake (`halo_touch_low_power`), and bring it back as Halo's own sleep does: after its next report if a finger woke it, by its reset pin if not |
| `0015-light-sleep` | What ESP-IDF's automatic light sleep needs of Halo while the panel sleeps. The display's SPI bus goes back to the driver from Sleep In to Sleep Out (held, it holds a power-management lock for good). The app can space out what Halo does by the clock: the sleeping panel's frames (`halo_frame_asleep_ms`), the looks at the power chip (`halo_pwr_poll_ms`), and its own loop (`halo_loop_step`, without the 5 ms wait), and be told of a PWR press instead of asking (`halo_pwr_notify`). The touch pin can wake the chip (`halo_touch_wake`: its interrupt then goes by level, taken once per report, and armed again at once only if the pin is high: behind a low one after a wait that grows; `halo_touch_woke` reads the report whose pulse the sleeping chip missed). With the panel asleep the clock drops to 80 MHz at the first frame, not the thirtieth |

### Build

Needs Docker, and [Bun](https://bun.sh) for the settings page, which
`tools/idf.sh` builds on the host first. There is no ESP-IDF on the host, and no
credentials are compiled in.

```sh
tools/idf.sh build
```

The application image is about 1.9 MB, in a 4 MB slot.

### Test

Needs only a C compiler and Python 3. Runs in about a second.

```sh
cd test/host && make test        # 19,738 checks across 10 suites
```

`components/core/` deliberately includes no `esp_*` headers, which is what lets
the same sources compile natively. `interop.py` re-checks the generated WAV and
multipart body with Python's `wave` and `email` modules — parsers that did not
write the bytes — and the FLAC with ffmpeg, when it is installed.

### Flash

The browser installer is the easy path. Like `tools/flash.sh`, it keeps the
settings, unless you tick **Erase device** in it. From a terminal, note that
Docker on macOS cannot see the USB port, so building and flashing are separate
steps:

```sh
python3 -m pip install --user esptool esp-idf-monitor   # once
tools/flash.sh
```

> [!NOTE]
> **This board has no RESET button** — `CHIP_PU` is driven by the AXP2101. And
> once the firmware runs, it owns the USB port as a keyboard. So
> `tools/flash.sh`, like the installer on the website, *asks* it to restart
> into the bootloader: the device shows
> the question, and **you tap Restart on its screen**. Once it is up, nothing
> else on the computer can make it restart, unless you switch on **Update
> firmware without asking** (Settings → Updates, or the settings page). In the
> second or two after it is switched on, the chip's own USB port can: see
> [docs/security.md](docs/security.md). Firmware too old to ask, or a board
> that does not start: switch it off (hold PWR until the screen goes dark; while
> it runs, a tap of PWR is Undo), then **hold BOOT, tap PWR, release BOOT**, and
> flash. Tapped Restart and nothing flashed it? It waits in its bootloader: hold
> PWR until it switches off, then switch it on.

### Bring-up build

`sdkconfig.bringup` leaves the USB keyboard out. The console then stays on the
USB-Serial-JTAG port for the whole run, esptool can reset the board into the
bootloader by itself (no BOOT + PWR), and the display engine accepts commands
on the console. Transcripts are typed over Bluetooth only.

```sh
tools/idf.sh -B build-bringup -DSDKCONFIG=build-bringup/sdkconfig \
    -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bringup" build
BUILD_DIR=build-bringup tools/flash.sh
```

`tools/halo.py` drives those commands from the computer: taps and swipes
without a finger, and screenshots of what the panel shows. The firmware adds a
`ui` command that shows the screens in states the hardware is not in
(`main/ui/ui_debug.h` lists them).

```sh
python3 -m pip install --user pyserial pillow    # once
tools/halo.py shot main.png
tools/halo.py do "tap 104 362" "shot settings.png" "back"
tools/halo.py do "ui pending 1" "shot pending.png" "ui off"
```

The shipping build takes one line from its console and nothing else: the
request to restart into the bootloader, which `tools/flash.sh` sends and the
device then puts to you on its screen. Its console is a CDC interface of the
keyboard itself, so any computer it is plugged into could otherwise drive the
screen and read it, PIN included, or flash it with firmware of its own.

### The settings page

The page the device serves is a Svelte 5 app in `frontend/`, bundled by
[Bun](https://bun.sh) into one file, `main/settings_page.html`, with its
script and stylesheet inline. The firmware embeds that file as it is. It is not
in git: `tools/idf.sh build` builds it before the firmware, and CI in a job whose
page both firmware builds take. `tools/preview_portal.py` serves it on the
computer from a mock device, in both of the ways the device serves it, with no
board:

```sh
cd frontend && bun install        # once
bun run build                     # main/settings_page.html (tools/idf.sh build runs this first)
bun run dev                       # rebuilt and reloaded on save: :5174 hotspot, :5175 PIN step (starts the mock)
bun run test && bun run e2e       # unit tests; the page in headless Chrome against the mock
python3 tools/preview_portal.py   # setup hotspot on :4174, home network on :4175 (prints the PIN)
```

`frontend/README.md` has the rest, including `tools/cdp.ts`, which drives the
page in Chrome one command at a time (on the mock or a real device) with the
device's secrets masked.

### Fonts and icons

`tools/ui_assets.sh` regenerates `main/ui/src/halo_assets.{h,cpp}` from
`main/ui/assets/halo.conf` with HaloWatch's own generator, downloading the
fonts on first use. The output is committed, so a normal build does not need
it.

### Website

The website and its browser installer are a SvelteKit app in `web/`. CI builds
it and publishes it to [vocakey.dev](https://vocakey.dev/) with the firmware
beside it, as a Bun server in an image (`web/Dockerfile`) that CapRover runs: the
four parts `web/static/manifest.json` names, each written at its own offset so
the settings survive an update ([what a flash writes](docs/hardware.md#usb-the-console-and-reflashing)),
and the same as one merged image for other flashers. The same server answers
the free transcription API, `POST /v1/audio/transcriptions`
([AGENTS.md](AGENTS.md#the-transcription-api) has how it works). Needs
[Bun](https://bun.sh), the version `web/package.json` pins.

```sh
cd web && bun install && bun run dev
```

After `tools/release.sh`, the local site's installer flashes the firmware it built.

The share image, `web/static/og.png`, and the share video, `web/static/og.mp4`
(the same card with the device swaying, the image as its poster), are rendered
from the site's `/og/` page by `web/scripts/og.mjs` and `web/scripts/og-video.mjs`;
each script's header says how to run it. Whenever `og.png` changes, render
`og.mp4` again too. The favicon, `web/static/favicon.ico`, is rendered from
`favicon.svg` by `web/scripts/favicon.mjs`: run it whenever the SVG changes.
The picture the home page shows where the 3D device goes, until the 3D has
drawn it, is rendered the same way, from `/placeholder/` by
`web/scripts/placeholder.mjs`: render it again whenever the device's model, its
materials, its first pose or the screen's Ready picture changes. The promo
video, `web/static/media/vocakey-promo.mp4`, is filmed from the site's `/promo/`
page by `web/scripts/promo-video.mjs`: film it again whenever its words
(`copy.text.promo` in `web/src/lib/copy.ts`), its timing (`web/src/lib/promo.ts`)
or what it shows changes.

The site's docs pages (`/docs/`) are `docs/getting-started.md`, `boards.md`
(the Hardware page), `what-is-saved.md` (the Security page) and
`custom-endpoints.md`, rendered at build time: the Markdown in `docs/` stays the
one source. They are written for people who use the device. `docs/hardware.md`
and `docs/security.md` are the developer's references, on GitHub only. A link
that does not resolve fails the build, and `bun run check:links` checks every
link in the built site.

The 3D device's screen plays real captures of the firmware:
`tools/video/scenes/site-*.scene`, `dictation.scene` and `undo.scene`, captured
into `build/video/takes-site/<scene>/` with `tools/video/capture.py`
([tools/video](tools/video/README.md#the-websites-screens)), then cut into
frames for the page (and `site-smooth.scene` into the 60 fps loop under
`web/static/media/`):

```sh
build/assets-venv/bin/python tools/site_screens.py
```

## Layout

```
third_party/HaloWatch/
                   git submodule: HaloWatch, whose Halo library is the display
                   driver, the touch driver and the UI engine (MIT); never edited
components/halo/   builds Halo from the submodule: stages its sources in the
                   build directory and applies patches/*.patch there; shim/ is
                   the few Arduino functions it calls, over ESP-IDF
components/core/   pure C, no esp_* headers, host-testable
  sm.c             transition function: (state, event, guards) -> (next, actions)
  keymap*.c        codepoint -> HID keystroke sequence (dead keys need two);
                   most are generated by tools/gen_keymap.py (Windows/Linux)
                   or tools/gen_keymap_mac.py (macOS)
  typeplan.c       press/release framing; "aa" is not one keypress
  pace.c           the least time between two USB reports, from the one before
  textnorm.c       UTF-8, de-accenting, whitespace (a stray '\n' would press Enter)
  formdec.c        setup-portal form parsing; untrusted input
  phrases.c        the settings page's phrase fields: tidied, gaps closed
  menukey.c        BOOT and PWR in a menu: which is on top, whose press it is, what it does
  sleepgate.c      when the chip may sleep: Battery saver on, the screen dark,
                   no computer on USB
  devname.c        the device's name, VocaKey-A1B2: the hotspot's and the Bluetooth keyboard's
  vkserver.c       the default service: which endpoint is its, the built-in key its host gets
                   in place of a profile's own, and its certificate always checked
  sttresp.c        the transcript out of a service's answer; what the screen says of a refusal
  seed.c           main/secrets.h: which of its values were filled in
  audiopath.c      whether the codec and I2S should be up: asleep under a dark screen
  resetwhy.c       why the device last restarted, in words for the log and for About
                   until a recording or a tone wants them
  dnsreply.c       captive-portal DNS; untrusted input, fuzzed
  sttfmt.c         which services get FLAC (by their host), which the WAV
  wav.c  multipart.c  jsonesc.c

main/              hardware. app_sm.c runs the actions sm.c returns.
  app_main.c       the boot order, and why it is that order
  board.c          I2S and the ES8311 codec: the microphone and the speaker, and
                   their sleep while the screen is dark
  pmic.c           AXP2101: the microphone's rail, which Halo switches off;
                   what last switched the board on and off
  ui.h             the screen's C interface: setters any task may call
  ui/              the screens, C++ on Halo: ui.cpp (the model, the frame, the
                   worker), ui_record.h (main screen), ui_settings.h,
                   ui_phrases.h (the Phrases list),
                   ui_setup.h (setup hotspot), ui_power.h (dimming, Always On),
                   ui_shape.h (the big button's wave, from HaloWatch),
                   ui_widgets.h, ui_debug.h (bring-up builds only)
  ui/assets/       halo.conf: the fonts and icons; ui/src/halo_assets.* is
                   generated from it by tools/ui_assets.sh
  linker.lf        puts the statics of the screens and four other files in PSRAM
  hw_button.c      BOOT: hold to talk, tap to Send; PWR (read by Halo): tap to Undo;
                   in a menu, the menu's (core/menukey.c)
  sleep_gate.c     light sleep while the screen is dark (core/sleepgate.c says
                   when): the lock that keeps the chip awake otherwise, and
                   what goes quiet so that it can sleep
  net_wifi.c       the station, its retries, and Wi-Fi's power saving: fewer
                   beacons while the chip may sleep, awake for an upload
  orient.c         upright, upside down, or picked by the QMI8658 accelerometer
  config_store.c   settings and phrases in NVS, plaintext (see docs/security.md)
  provisioning.c   the settings page: SoftAP + captive portal, and on the LAN
  audio_capture.c  16 kHz mono into one static PSRAM clip, high-passed as it is
                   recorded; levelled at the release (core/cleanup.c). Decides
                   when the audio path sleeps (a dark screen) and wakes
  stt_client.c     streams multipart straight out of PSRAM; never copies the WAV;
                   FLAC frame by frame where the service takes it (chunked);
                   resumes the last upload's TLS session
  flac_upload.cpp  the FLAC encoder for that: esphome/micro-flac, behind a C face
  hid_kbd.c        composite CDC + HID, so installing HID does not blind the console
  ble_kbd.c        Bluetooth LE keyboard (NimBLE), with a gated pairing window;
                   named after the device (net_wifi.c's net_device_name())
  beeper.c         press/release tones; the board has no haptics
  diagnostics.c    heartbeat: names whichever task has wedged; and why the chip
                   last restarted, found once at boot (core/resetwhy.c)
  psram_task.h     a task with its stack in PSRAM, for tasks that never touch flash
  perf_bench.c     `stt bench` and `kbd type`, the measurement harness's
                   console commands (bring-up builds only)
  radio_probe.c    `radio`: each radio's wake-ups, the Bluetooth link, Wi-Fi's power
                   saving and lwIP's connections, counted (bring-up builds only)

test/host/         Makefile + a C compiler; no cmake needed
test/device/       the measurement harness: perf_run.py (boot, heap, uploads,
                   frame rate, screenshots; compare), the canned dictation
tools/             idf.sh (docker build), flash.sh (native esptool; BUILD_DIR
                   picks the build), release.sh, halo.py (taps and screenshots,
                   bring-up builds), ui_assets.sh, gen_keymap.py (Windows .klc ->
                   keymap table), gen_keymap_mac.py, preview_portal.py (the
                   settings page from a mock device), video/ (records the
                   screens as video), site_screens.py (the website's screen
                   frames)
frontend/          the settings page: Svelte 5, bundled by Bun; built into
                   main/settings_page.html, which the firmware embeds
sdkconfig.bringup  the bring-up build's overrides
web/               the website and browser installer (SvelteKit) and the free
                   transcription API: a Bun server, published to vocakey.dev
                   by CapRover (Dockerfile)
```

## Docs

- [docs/getting-started.md](docs/getting-started.md) — from a new board to
  your first dictation: install, set up, connect, talk, update
- [docs/boards.md](docs/boards.md) — the board VocaKey runs on, in a few
  lines (the site's Hardware page)
- [docs/what-is-saved.md](docs/what-is-saved.md) — what the device saves, and
  what to do if you lose it or give it away (the site's Security page)
- [docs/hardware.md](docs/hardware.md) — for developers: the board, the pin
  map, which code drives which chip, the boot order, internal RAM, and
  reflashing
- [docs/security.md](docs/security.md) — for developers: where the key lives,
  who can read it, and the threat model stated plainly
- [docs/custom-endpoints.md](docs/custom-endpoints.md) — the request the device
  sends, and when HTTP is acceptable
- [docs/streaming-transcription.md](docs/streaming-transcription.md) — a design
  exploration for transcribing while you speak; not shipped

All but the last are also on the website, under
[Docs](https://vocakey.dev/docs/).

## License

Original source is under the [MIT License](LICENSE). Binaries built from this repo
statically link Apache-2.0 and MIT components, and carry glyphs from fonts under
the SIL Open Font License and icons under CC BY 4.0. The website bundles Svelte,
SvelteKit and three.js (MIT), ESP Web Tools (Apache-2.0) and fonts under the SIL
Open Font License. See [NOTICE](NOTICE).
