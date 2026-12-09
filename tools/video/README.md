# Recording the device's UI as video

These tools record the real firmware's screens, frame by frame, and turn them into high-resolution video:

- **`capture.py`** runs a *scene script* (a timeline of states, touches and gestures) on the board and writes one
  lossless PNG per 1/60 s of UI time: exactly the picture the firmware computes for that frame, at the panel's native
  368×448.
- **`render.py`** scales the frames up, cuts the panel's rounded corners, optionally puts a drawn device body around
  them, and encodes H.264 MP4, ProRes 4444 (with alpha), VP9 WebM (with alpha) or an RGBA PNG sequence.
- **`compare.py`** checks two takes for identical pixels.
- **`compose.py`** edits takes into the published videos: the 16:9 showcase and a loop of the screen alone
  ([below](#the-finished-videos-composepy)).

The same scene gives the same frames on every run (checked: two runs of `scenes/proof.scene`, 444 of 444 frames
identical).

```sh
PY=build/assets-venv/bin/python                    # Python with pyserial, Pillow, numpy
$PY tools/video/capture.py tools/video/scenes/proof.scene -o /tmp/take      # ~45 s for this 7.4 s take
$PY tools/video/render.py /tmp/take -o /tmp/take.mp4                        # ~12 s
$PY tools/video/capture.py release                                           # when you are done for the day
```

## Safety first: the board is someone's real device

The board this was built on is the owner's own: on their Wi-Fi with a paid speech-to-text key, and paired over
Bluetooth with their computer as a keyboard. **A real press of the big button records, uploads and types the
transcript into whatever window is focused on that computer.** Undo and Send strike keys on it. Settings changes
are stored, and some act at once (Bluetooth off, forget the computer, a new PIN, the setup hotspot).

So everything here runs in **demo mode** (`main/ui/ui_debug.h`, bring-up builds only): the screens play exactly as
for real — presses, animations, transitions, a switch flipping — but nothing leaves the UI. No event reaches the state
machine, no tone plays, the worker gets no jobs (PIN, pairing, Bluetooth on/off, stored settings), PWR's Undo is
dropped, and the brightness slider moves without the panel following. A setting changed on screen changes a copy that
is put back when demo mode ends. The states the screens show come from overrides (`ui state listening`, `ui pending 1`,
…), which the scene sets.

Rules:

- `capture.py` turns demo mode on and **waits for the firmware to confirm it** before it sends anything else; it
  refuses to run against firmware that does not answer the `ui` command. Do not bypass it: never send `tap`, `press`,
  `drag`, `fling` or `swipe` to the board (with `tools/halo.py` or anything else) unless `ui` reports `demo=1`
  (`tools/halo.py demo on` / `capture.py status`).
- Never send `pwr` (outside demo mode it is a real PWR click: Undo of the last dictation, typed on the computer), and
  never `power`, `boot`, `flip` or `ui demo 0` in the middle of work. Scenes cannot contain them. (`pwr long` and
  `pwr edge` type nothing: they put up and take down the countdown that holding PWR shows, with no power-off behind
  it. In demo mode, like every other synthetic press.)
- `ui key boot|pwr` presses BOOT or PWR for an open menu (the bottom one goes back, or is Not now on the update
  question), and nothing when no menu takes it. It acts as a real press would, so it is demo mode only, like `tap`.
- Demo mode cannot stop the **physical BOOT button**: on the main screen it starts a real dictation. Nobody touches the board during a
  take (a real finger on the glass would also become part of the take).
- Demo mode is not stored: a reset or a reflash ends it (and the next capture turns it on again).
- Flash only bring-up builds (`sdkconfig.bringup`); never the HID build, never `esptool erase-*`.
- When you are finished: `capture.py release` (overrides off, demo mode off, clock running). It prints `demo mode off`.

`capture.py` leaves demo mode **on** after each take (so a stray command between takes cannot act for real), with the
clock running and grabbing off.

## Requirements

- A bring-up build with this firmware (the `ui demo`/`ui grab` commands), flashed:

  ```sh
  tools/idf.sh -B build-bringup -DSDKCONFIG=build-bringup/sdkconfig \
      -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bringup" build
  BUILD_DIR=build-bringup tools/flash.sh /dev/cu.usbmodem101
  ```

  (esptool may end with `OSError: Device not configured` after "Hard resetting with a watchdog": the port vanishes
  while the board resets. If every "Hash of data verified" is there, the flash is good.)
- Python 3 with pyserial, Pillow and numpy: `build/assets-venv/bin/python` has them.
- ffmpeg with libx264, prores_ks and libvpx-vp9 (`/opt/homebrew/bin/ffmpeg`; or set `$FFMPEG`).

## How a capture works

Halo, the UI engine, has a virtual animation clock: everything that moves takes its time from it, including the
synthetic finger. `pause` stops it; `step N` computes N more frames, each exactly 1/60 s later (16,667 µs). The
screens in `main/ui/` were checked for anything driven by real time instead: the dimming timer and the burn-in shift
(`ui_power.h`, `esp_timer`), the microphone level (written by the audio task 50 times a second), the battery
(polled from the power chip), and what the worker learns from Wi-Fi/Bluetooth twice a second. In demo mode the screen
never dims, the level comes only from `ui level`/`ui voice` (a generator stepped by the virtual clock), the battery
and everything else from the hardware are held, and the overrides supply the rest. The transcribing arc restarts from
12 o'clock in demo mode (it otherwise continues from wherever the previous dictation left it).

`capture.py`:

1. demo mode on (confirmed), the default world and the scene's world (below), back to the main screen;
2. `pause`, then 2 s of `step` so every spring and transition comes to rest — the same starting picture every time;
3. `ui grab on`, then for every frame *i*: that frame's actions, `step 1`, `ui grab i`.

While grabbing is on, the firmware renders each computed frame whole at the end of the frame — the same 16-row bands
and the same `draw()` Halo's own `shot` uses, into internal RAM — compares each band word by word with the frame it
sent last (in PSRAM) and encodes only the bands that changed (skip / run of one colour / literal pixels, 16-bit
tokens). `ui grab i` sends frame *i* with an Adler-32. The tool checks that every frame arrives as the device's frame
number *i* with the clock exactly 16,667 µs on from the last, rebuilds the picture, and writes the PNG. A damaged
transfer is asked for again (`ui grab again`, whole). `--check-shot K` also takes Halo's `shot` every K frames and
requires it to be pixel-identical (it has been on every check made: 20 frames checked inside takes of two scenes, and
a 20-frame `--method shot` take identical to the same frames grabbed).

What you get is the logical picture the firmware draws — not the panel's brightness, not the 180° flip, and not
affected by how Halo chose to update the panel (it is rendered whole, not from damage).

### Why this mechanism (measured on the board)

| method | main screen, idle | listening wave | notes |
|---|---|---|---|
| Halo `shot` after each `step 1` | 566 ms/frame | 578 ms/frame | 330 KB raw per frame at ~570 KB/s: a 30 s take ≈ 17–21 min. Kept as `--method shot`, the cross-check |
| Halo `rec` (its PSRAM frame recorder) | — | 121 ms/frame | records only frames with damage; its buffer (one pool usable with one drawing core, ~1.2 MB with the free PSRAM) overflowed after 29 frames of the wave (41 KB each) and drops the rest; would need chunked takes, each starting with a whole frame |
| **`ui grab` (this)** | **34 ms/frame** | **67 ms/frame** | 0.1 / 6.7 KB per frame; the link runs at ~640 KB/s |

Real takes: `scenes/proof.scene` (7.4 s, 444 frames) captures in ~41 s; `scenes/tour.scene` (30 s, 1800 frames,
26.6 MB transferred) in **2.0 min** including the preamble. Busy screens cost more per frame: the Settings list while
it scrolls is ~25 KB and ~9 frames/s; an unchanged frame ~30 frames/s. Rendering with `render.py` takes ~1.5 s of wall
time per second of video at 3× (H.264), ~4 s per second for ProRes.

## The scene script

Plain text, one action per line (or several, separated by `;`). `#` starts a comment.

```
# lines without a time, before the first timed line: the world before the take
battery 76
ssid Kitchen

TIME  ACTION [ARGS] [; ACTION [ARGS]]...
```

**TIME** is UI time from frame 0: `2.5` (or `2.5s`) seconds, `+0.5` seconds after the previous timed line, or `f150`
for frame 150. Frame *i* is the picture at *i*/60 s; an action at time T is applied just before frame round(T·60) is
computed, so it shows in that frame (a finger lands in it). Several actions at the same time run in the order written.
**`TIME end`** is required: the take is frames 0 … round(T·60)−1.

### The world

Before the scene's own world lines, every take starts from this default world (`DEFAULT_WORLD` in `scene.py`), so
nothing on screen comes from the real board — not its state, battery, network name, address or PIN:

| | default |
|---|---|
| state | ready ("Ready"), no dictation pending, no error or status remark, setup screen down |
| status icons | USB power on, Bluetooth connected (a computer paired), Wi-Fi on, battery 82 % |
| where typing goes | Bluetooth ("Bluetooth keyboard") |
| microphone | silent (`level off`, `voice off`); recording length counts itself (`clip auto`) |
| Wi-Fi pages | network "Home", `http://192.168.1.42`, PIN 482913 |
| settings shown | layout English (US), Send key Enter, rotation upright, brightness 6/8, Always On, dim after 30 s, tones 65 %, Bluetooth on |

The UI then settles for `--settle` seconds (default 2) on the main screen before frame 0.

### Actions

States and the world (each is a `ui` override; they can also be used at any time in the take):

| action | |
|---|---|
| `state NAME` | ready, listening, transcribing, typing, sending, notready, error, connecting, setup, starting |
| `pending on\|off` | a dictation typed and waiting: Undo and Send lit, "Send or undo" |
| `error TEXT` / `error off` | an error line in amber (with `state error`, the title says "Error") |
| `status TEXT` / `status off` | a remark under "Ready" ("No speech detected") |
| `wifi on\|off` | on a network (the icon; "Ready" needs it) |
| `bluetooth connected\|pairing\|off` | the Bluetooth link |
| `bonded on\|off` | a computer is paired |
| `host usb\|bluetooth\|none` | where typing goes ("USB keyboard" / "Bluetooth keyboard" / "No computer connected") |
| `usb on\|off` | USB power (the icon) |
| `battery N [charging]` / `battery off` | the battery icon and the About page; off: no battery |
| `level N` / `level off` | the microphone, 0–100 (only visible while listening) |
| `voice on\|off\|SEED` | a speech-like level: syllables at ~5/s in words and phrases with pauses; each seed is a different "sentence" |
| `clip auto\|MS\|from MS` | the recording's length (timer and ring); auto counts from when the state turned to listening; `from MS` counts the same way but starts at MS, as if the recording were already that far along |
| `ssid TEXT`, `ip TEXT`, `pin TEXT` | what the Wi-Fi pages show |
| `setup on\|back\|off` | the setup screen (back: with its Back button) |
| `hotspot SSID PASSWORD` | the setup screen's network and QR code, and the name the Bluetooth page shows (on the device they are one name; VocaKey-5E1A, made up, until a scene gives one) (world line or any time) |
| `set KEY N` | a setting as the screens show it: layout 0–13, sendkey 0–3, rotation 0–2, bright 0–8, alwayson 0/1, dim (s, 0 never), volume 0–100, bluetooth 0/1 |
| `ui …` | a `ui` override directly (state, setup, pending, wifi, ble, bonded, host, usb, level, voice, clip, batt, error, status, ssid, ip, pin, set, hotspot, phrases) |

Touch (Halo's synthetic finger; coordinates are the 368×448 screen's, as in the PNGs):

| action | |
|---|---|
| `tap X Y` / `tap TARGET` | a tap (the finger is down 5 frames) |
| `press X Y S` / `press TARGET S` | held for S seconds — exactly round(S·60) frames |
| `drag X0 Y0 X1 Y1 S` | a drag that speeds up and slows down (lifts nearly still: no fling) |
| `fling up\|down\|left\|right [SPEED] [DIST] [from X Y]` | a flick: steady speed, lifts while moving (default 1500 px/s over 160 px; up starts at 184,300, down at 184,150). *up* is the finger's direction: the list moves towards its end |
| `swipe up\|down\|left\|right [edge]` | Halo's swipe (250 px in 0.28 s; edge: from 10 px off the edge) |
| `swipe back` | the back gesture: from the left edge, rightwards |
| `back` | close the top screen (Halo's `back` command: the same animation as a released back swipe) |
| `wait` | nothing (a timed line that only marks time) |

Targets: `talk` 184,224 (the big button) · `undo` 56,224 · `send` 312,224 · `settings` 104,362 (gear) ·
`phrases` 264,362 (speech bubble) · `center`. The Wi-Fi page has no button of its own on the main screen: it is the first card in Settings.

The macro **`talk S [voice SEED | quiet]`** is a dictation as the real device plays it: the big button held for S
seconds; one frame after the finger lands (as the state machine answers) the state turns to listening with a voice
(seed 1 for the first `talk` in the scene, 2 for the second, …), and one frame after it lifts, to transcribing with the
voice off. Typing, the result and errors are yours to script (`state typing`, `state ready; pending on`, …).

**Anything the real device would do in response to a touch is scripted, because in demo mode nothing responds.**
Send → `state sending` then `state ready; pending off`; the Bluetooth switch → `bluetooth off` (and `bluetooth
connected` a moment after it is switched back on: the page says "Turning on" until then); Setup hotspot → `setup back`;
the setup screen's Back → `setup off`. The screens' own reactions (opening pages, switches, sliders, pickers, the
check mark in a picker) happen by themselves.

Places on the other screens (at rest):

| screen | where |
|---|---|
| Settings list, scrolled to the top | Wi-Fi card y 188 · Bluetooth card y 300 (x anywhere 30–338); the rest after scrolling |
| Wi-Fi page | New PIN 184,316 · Setup hotspot 184,390 |
| Bluetooth page | the switch 184,134 · Pair a computer 184,316 · Forget computer 184,390 (tap twice within 3 s) |
| Display page | brightness − 60,142 / + 308,142 · Always On 184,228 · Dim after 184,300 · Rotation 184,372 |
| Sound page | volume − 60,212 / + 308,212 |
| Setup screen | Back 62,44 |

To find anything else: capture a preview (`--every 30`) and read coordinates off the PNGs.

### A complete example

`scenes/proof.scene`, 7.4 s: a dictation from press to "Send or undo", then Settings and back.

```
0      state ready
0.4    talk 2.2                 # hold the big button 2.2 s: listening with a voice, then transcribing
3.4    state typing
3.9    state ready; pending on  # typed: Undo and Send light up
4.5    tap settings             # the gear
5.3    fling up 1400 220        # flick the list towards its end
6.4    swipe back               # from the left edge: back to the main screen
7.4    end
```

`--dry-run` prints what it compiles to:

```
frame     0 ( 0.000 s): ui state ready
frame    24 ( 0.400 s): press 184 224 2191.67
frame    25 ( 0.417 s): ui state listening; ui voice 1
frame   157 ( 2.617 s): ui voice off; ui state transcribing
frame   204 ( 3.400 s): ui state typing
frame   234 ( 3.900 s): ui state ready; ui pending 1
frame   270 ( 4.500 s): tap 104 362
frame   318 ( 5.300 s): fling 184 300 1400 220 up
frame   384 ( 6.400 s): swipe right edge
end: 444 frames = 7.400 s
```

More: `scenes/bluetooth-switch.scene` (Settings → Bluetooth, scripted link), `scenes/tour.scene` (30 s: a dictation
sent, the Wi-Fi page, a failed dictation, Bluetooth, the list), `scenes/undo.scene` (a dictation typed, then Undo
pressed), the two the published videos are made from: `scenes/dictation.scene` and `scenes/settings-tour.scene`
([below](#the-finished-videos-composepy)), and the website's `scenes/site-*.scene` ([below](#the-websites-screens)).

## capture.py

```
capture.py SCENE -o DIR [-p PORT] [--settle S] [--range A:B] [--every N] [--check-shot K] [--method grab|shot]
capture.py SCENE --dry-run
capture.py status            # ui: demo=… grab=… home=… frames=… clock_us=…, and the overrides
capture.py release           # overrides off, demo mode off, clock running
```

- `DIR/frame_00000.png …` — RGB, 368×448, one per frame (old `frame_*.png` in DIR are deleted first);
  `DIR/take.json` — the scene and its SHA-1, frame count, timings, bytes; `DIR/device.log` — every command sent and
  everything the board printed.
- `--range A:B` — only frames A … B−1 (to redo part of a take; the frames before are computed, not sent, and the result
  is identical to the same frames of a whole take). Files keep their frame numbers.
- `--every N` — every Nth frame, numbered 0, 1, 2 … (a preview to check positions; not a video, and it saves only
  about half the time: the skipped frames are still computed at the panel's pace).
- `--check-shot K` — also take Halo's `shot` every K frames and stop if it differs (+0.6 s per check).
- `--method shot` — every frame by `shot` (slow; exact; the fast path's cross-check).
- `--settle S` — seconds the world settles before frame 0 (default 2).

A take that fails stops with the reason (`take failed: …`), leaves grabbing off and the clock running; just run it
again. The board's port is `/dev/cu.usbmodem101`; the tool opens it without resetting the board.

## render.py

```
render.py TAKE -o OUT.mp4 | OUT.mov | OUT.webm | DIR/ | --still N -o FRAME.png
          [--scale 3] [--filter lanczos|bicubic|nearest] [--body simple|none] [--bg '#15171A'|transparent]
          [--pad PX] [--canvas WxH] [--no-shadow] [--start S] [--end S] [--crf 12]
```

- **Scale**: the screen at `--scale`× (default 3: 1104×1344). Lanczos by default (smooth, for showing the product);
  `--filter nearest` with a whole scale keeps every panel pixel as a crisp square.
- **Corners**: the panel's 44 px radius (Halo's `HALO_CORNER`), scaled, as an anti-aliased alpha mask.
- **Body**: `--body simple` (default) draws a plain device around the screen: black glass bezel, a thin metal-grey rim
  lit from above, a soft shadow (`--no-shadow` to drop it). Drawn from shapes here, no outside artwork. `--body none`:
  the screen alone.
- **Background**: `.mp4` is opaque (`--bg`, default `#15171A`). `.mov`, `.webm` and PNGs are transparent unless
  `--bg` is given. `--canvas 1920x1080` places the device in the middle of a fixed frame (shrink `--scale` to fit).
- **Encodes**, all at the take's 60 fps:
  - `.mp4` — H.264 High, yuv420p, CRF 12, `-tune animation`, BT.709 tags, faststart. For playback, sharing, most
    editors. (A 7.4 s take at 3× with body: ~3.3 MB.)
  - `.mov` — ProRes 4444 with a 16-bit alpha channel (`yuva444p12le`), BT.709. **For compositing**: an editor (Final
    Cut, Premiere, Resolve, After Effects) places the device over any background. Big: ~78 MB per second at 3×.
  - `.webm` — VP9 with alpha, for the web.
  - `DIR/` — RGBA PNGs, for anything else.
- `--still N` renders one frame exactly as the video would (check the look before encoding).

The device frame size is the screen plus 2 × (13 + 3.2) × scale for the body, plus padding (8 % of the screen's
height): 1418×1658 at the default 3×.

## compare.py

`compare.py A B` — exit 0 if both takes have the same `frame_*.png` with the same pixels; otherwise lists the first
differences (count, bounding box).

## The finished videos: compose.py

`compose.py` edits two takes into the videos the project publishes, all in `web/static/media/` (the website serves
them from `media/`):

| file | what | takes |
|---|---|---|
| `vocakey-showcase.mp4` | 16:9 for social posts: 1920×1080, 60 fps, 31 s, H.264 High yuv420p, `+faststart`, a silent AAC track; ~4.8 MB. An opening line; a dictation with a drawn computer beside the device, where the words appear as the device types them and leave with Send; the settings tour; the name | `dictation`, `settings-tour` |
| `vocakey-showcase.jpg` | its poster with a play button, linked from `README.md` | |
| `hero.mp4`, `hero.webm` | the screen alone at 2× (736×896), a seamless 9.9 s loop of the dictation, with no case and square corners; ~640 / ~460 KB | `dictation` |
| `hero-poster.jpg` | the loop's first frame ("Send or undo"), to show before playback or instead of it | |

After a UI change, with the board plugged in and running a bring-up build of it:

```sh
PY=build/assets-venv/bin/python
$PY tools/video/compose.py all --capture     # ~4 min: capturing ~2.5, composing and encoding ~1.5
$PY tools/video/capture.py release
```

Then look at the results (and commit `web/static/media/`). The takes go to `build/video/takes/<scene>/`; `--capture` captures
only the ones that are missing or whose scene file has changed since (`take.json` keeps the scene's SHA-1, so even a
comment counts). Without `--capture` the takes are used as they are, and a missing or stale one stops it with the
command that captures it. `compose.py hero` or `showcase` makes one of the two; `--still 8.9 --out DIR` writes one
frame of the showcase as a PNG, to check a change to the drawing in a second. `--takes` and `--out` move the
directories.

Everything is composed from the takes' PNGs and encoded once. What `compose.py` adds is drawn there, from shapes and
the UI's own typeface (Google Sans Flex at the UI's axes, from the HaloWatch submodule): the background, the device
body (`render.py`'s), the captions, the computer, and a mark where the synthetic finger touches — it follows Halo's
finger exactly as the scene drives it (where it lands, how a drag, fling or swipe moves, when it lifts), so a scene
change moves the marks with it. Where things are tied to the scenes:

- The computer types `SENTENCE` (in `compose.py`) from the frame of `state typing`, at a Bluetooth keyboard's 40 keys a
  second, and sends it two frames after `state sending`. The voice in `dictation.scene` (seed 148) has the sentence's
  rhythm; a new sentence wants a seed to match (each seed is a fixed pattern of syllables, words and breaths).
- The captions are timed in seconds of the take they sit over (`Showcase.layers`); the showcase cuts from the
  dictation to the tour on the frame where the dictation is back to its first picture, pixel for pixel (the tour starts
  on that picture), so the cut cannot be seen. A scene retimed by more than a little wants the captions retimed too.
- The screen loop starts at `HERO_START` (7.35 s, in the still "Send or undo" pause) and ends on the frame before.
- The loop's seam: an encoder codes the first frame as a key frame and the last as the end of a chain of predicted
  ones, so the same picture comes out a little different at both ends (measured on the first encode: up to 27 levels
  on the edges of 22,000 pixels, a faint flicker each time round). The H.264 encode codes both ends at a fine fixed
  quantizer, the VP9 one puts a key frame where the still run that ends the loop begins; what is left is at most 5–8
  levels on a few dozen pixels.

## The website's screens

The 3D device on the website plays real captures on its screen: `scenes/site-boot`, `dictation`, `undo`, `site-usb`,
`site-pair`, `site-phrases` and `site-setup`, captured into `build/video/takes-site/<scene>/` and cut by `tools/site_screens.py`.
`site-smooth` is the 60 fps callout's loop: the same tool renders it to `web/static/media/smooth.mp4` with `render.py`.

```sh
PY=build/assets-venv/bin/python
for s in site-boot dictation undo site-usb site-pair site-phrases site-setup site-smooth; do
  $PY tools/video/capture.py tools/video/scenes/$s.scene -o build/video/takes-site/$s
done
$PY tools/site_screens.py
$PY tools/video/capture.py release
```

## The firmware side

Everything is in `main/ui/ui_debug.h` (bring-up builds only; its header comment is the reference), with a few hooks
in `ui.cpp` and the screens that compile to the identical shipping code when `CONFIG_VOCAKEY_ENABLE_HID=y`:

| command | |
|---|---|
| `ui` | status: `ui: demo=… want=… grab=… home=… menu=… closing=… flip=… frames=… clock_us=…` and the overrides |
| `ui demo 1\|0` | demo mode, taken at the start of the next frame (so the clock must run, or a `step` must come, for it to change; `ui` shows `want` at once and `demo` when it has) |
| `ui state/setup/pending/wifi/ble/bonded/host/usb/level/voice/clip/batt/error/status/ssid/ip/pin …` | overrides (see the header) |
| `ui set KEY N`, `ui hotspot SSID PASS` | demo mode only |
| `ui off` | every override off — demo mode stays as it is |
| `ui key boot\|pwr` | BOOT or PWR pressed for an open menu (`core/menukey.h`); nothing when no menu takes it. Like `tap`: demo mode only |
| `ui grab on\|off` | render every computed frame (1 MB of PSRAM, 12 KB internal RAM while on) / stop and free |
| `ui grab [key] [N]` | send frame N since `ui grab on` (waits up to 2 s), as changes or whole |
| `ui grab again` | the last frame sent, whole |

Halo commands used: `pause`, `resume`, `step N`, `tap`, `press`, `drag`, `fling`, `swipe`, `back`, `shot`.

Packet format: `GRAB <frame> <clock_us> <bytes> <key> <render_us> <wait_us> <encode_us>\n`, the tokens, then
`\nGRAB END <adler32>\n`. Tokens are 16-bit little-endian words over the picture in raster order: `00`+n — n pixels as
in the last frame sent; `01`+n — n pixels of the one RGB565 colour that follows (big-endian); `10`+n — n pixels that
follow; n is 14 bits. `key 1`: against black.

## Limits

- 60 fps only (Halo's step is 1/60 s); one frame is 16,667 µs, so 60 frames are 1.00002 s of UI time.
- The logical picture only: no panel brightness or dimming, no flip. Demo mode keeps the screen lit.
- Nothing responds in demo mode: the scene scripts every state change the real device would make on its own.
- The firmware version on the Settings list and About page is the build's own (the release number and the commit,
  e.g. `1.0.0+b8610f2-dirty`), which `tools/idf.sh` takes from git on every build. Two builds can therefore differ in
  those pixels and nowhere else. For a clean string, build from a clean, committed checkout.
- A command line on the device is at most 63 characters (an `error` text ≤ 54); no `#` in texts (comments).
- With grabbing on and the clock **running**, every frame is rendered (~20–30 ms each): the UI runs at ~20 fps and
  grabbing switches itself off after 300 frames nobody asked for. `capture.py` only grabs with the clock paused.
- While the clock is paused the board's diagnostics may log "THE UI HAS NOT RUN A FRAME FOR 5000 ms" — expected.

## Troubleshooting

- **`the device does not answer ui`** — not a bring-up build with demo mode, the board is booting, or another program
  has the port (`lsof /dev/cu.usbmodem101`). `tools/halo.py log 5` shows what it prints.
- **`demo mode did not come on`** — the frame task is not running frames; check `tools/halo.py log 5` for crashes.
- **`could not get back to the main screen`** — something modal is up; `capture.py status` (home=0?), then
  `tools/halo.py do back` after `tools/halo.py demo on`.
- **`not in step` / `GRAB NONE`** — the device computed more or fewer frames than asked (another program sending
  `step`/`resume`?). Rerun the take.
- **`damaged in transfer`** — retried automatically (3×) as a whole frame; persistent damage means something else is
  printing on the port mid-frame.
- **A take looks different from the last one** — run `compare.py` on the two to see where. Something shown came
  from outside the scene: the firmware was rebuilt with different screens, or a scene line was changed. Everything the
  screens show from the board is either set by `DEFAULT_WORLD` or held in demo mode, and the 2 s settle brings every
  animation to rest, so the same scene on the same firmware gives the same frames.
- **Leaving the board**: `capture.py release`, then `capture.py status` shows `demo=0` and no overrides.
