# The measurement harness

What the performance work (`PERF_REPORT.md`) is measured with, on the host and on the board, so that every item is
judged against the same yardstick and can show that it changes nothing it should not.

| | What | Where |
|---|---|---|
| Host | The level stage against a frozen copy of itself, byte for byte | `test/host/test_cleanup_equiv.c`, `make equiv-clips` |
| Host | What every layout types for a fixed corpus, against golden numbers | `test/host/test_typesnap.c` |
| Board, every build | One timing line per upload | `main/stt_client.c` |
| Board, bring-up builds | `stt bench`: an upload of a canned dictation through the dictation's own path; `stt level`: its level stage alone | `main/perf_bench.c` |
| Board, bring-up builds | `kbd type`: a paragraph typed through the real typing path, timed. **It types.** | `main/perf_bench.c` |
| Host + board | One command: boot, heap, stacks, CPU, uploads, frame rate, into JSON; compare runs | `test/device/perf_run.py` |
| Host + board | Snapshots of eight screens, and a pixel compare | `test/device/perf_run.py shots` |
| Host + board | Any build's console recorded, and ms per typed character from it | `test/device/perf_run.py listen`, `typing` |

## Safety first: the board is someone's real device

The rules of `tools/video/README.md` ("Safety first") hold here too. In short:

- Only bring-up builds (`sdkconfig.bringup`) are flashed and reset. `perf_run.py` resets the board through the
  USB-Serial-JTAG port's RTS line, the way esptool does: the app boots again, nothing is erased or written. It finds
  that port by its USB id (303a:1001), which a shipping build does not have, and stops if the boot does not say
  `USB HID disabled`.
- Synthetic touches only after the board has confirmed `demo=1`. `perf_run.py` checks that itself and leaves demo
  mode off, confirmed, when it ends (`tools/halo.py demo off` if a run was cut short).
- Never `pwr`, `power`, `boot`, `flip`; `pwr long`/`pwr edge` only in demo mode. `perf_run.py` refuses to send them.
- **`kbd type` types into the paired computer.** Only with the owner's say-so and a scratch editor focused on that
  computer. `perf_run.py` never sends it.
- `stt bench` uploads to the configured endpoint with the owner's key. It is allowed for latency measurements; keep
  it to about 20 minutes of audio per session. One `perf_run.py run` uploads 3 × 5 s + 3 × 30 s = 105 s.
- The console shows the network's name, addresses and the key's last characters (`config:` line). `perf_run.py`
  takes them out of the logs it stores (`NAME.log`); keep them out of anything shared anyway.

## On the board

### The timing line (every build)

Every upload that gets an answer logs, from `net_stt`'s own clock:

```
stt: timing: connect 1343 ms, waited for levelling 2 ms, body 1122 ms (142 KB/s), answer 1333 ms, total 3803 ms
```

| Field | From → to |
|---|---|
| connect | `esp_http_client_open()`: DNS, TCP and the TLS handshake, and the request's headers. The handshake is a full one for the boot's first upload, and after the endpoint changes or an upload fails; otherwise it resumes the last upload's session, and the `POST` line ends `, resuming TLS` |
| waited for levelling | connected → the WAV starts going out: the multipart preamble's write, then the wait for the level stage's release part, which runs alongside the connection (`stt_body_ready()`; the high-pass and the frames ran while the clip was recorded). About 0–2 ms whenever connecting takes longer than levelling, as a full handshake does; a resumed one can finish first, and this is then the rest of the levelling |
| body | the WAV and the closing boundary written into the socket; KB/s is WAV bytes per millisecond (1 KB = 1000 B). Written, not delivered: a write returns once lwIP has queued the data, so when this ends up to a send buffer's worth (`CONFIG_LWIP_TCP_SND_BUF_DEFAULT`, 64 KB) is still on its way. KB/s reads about clip / (clip − buffer) times the rate the data left at: with 64 KB, up to 1.7× for a 5 s clip, 7 % for 30 s |
| answer | last byte written → the whole answer read: the rest of the body's way out (up to the send buffer), the server's work, and the response's way back |
| total | the request task's start → the answer read (everything above plus the request's set-up) |

Compare builds with different send buffers by `total` or end to end (the bench's T), not by KB/s or body: a larger
buffer moves time from body to answer.

The level stage logs its own line between the request's `POST` line and the timing line:
`audio: levelled in N ms: speech …; limiter on M samples …`. N is the part the release runs: the level, the gain,
the limiter and the fades. The high-pass and the frame energies ran on the capture task as the clip was recorded
(`core/cleanup.h`'s stream), and cost no time at the release.

### `stt bench [RUNS [SECONDS [GAP [DB]]]]` (bring-up builds)

Uploads `test/device/bench_speech.wav` (one sentence, 4.5 s, at the level the microphone gives speech; made by
`make_bench_clip.py`, embedded only in bring-up builds), repeated to SECONDS (whole sentences, then a quiet hiss),
RUNS times, GAP seconds apart. Defaults 1, 5, 3; at most 50 runs of 60 s.

DB (0 to 40, default 0) records the clip that much louder, held at full scale, as a voice close to the microphone
would. The level stage's limiter never engages on the clip as it is: the gain that brings its speech to the target
leaves every peak under the ceiling. From about 28 dB it does: speech at -14 dBFS, no gain, the peaks over -1 dBFS
limited (5% of the samples, at most 0.3 dB, about what a loud real dictation gives); at 30 the peaks clip and half
the samples are limited; from 34, 80% and more.

- The clip goes into the recorder's own PSRAM buffer (`audio_clip_load()`), which feeds it to the level stage's
  first pass as the capture task feeds a recording, 5 ms at a time, and logs what that took (`audio: bench clip
  high-passed and measured in N ms`: a recording spreads it over its length). Then through `app_sm_bench_upload()`,
  which runs the very function a dictation's release runs (`upload_clip()` in `app_sm.c`: `stt_start()`, the level
  stage while the request connects, then `stt_body_ready()`). A change to that path shows in the bench.
- The answer goes to the bench, not to the state machine (`stt_bench_start()` in `stt_client.c`, which the bench's
  `upload_clip()` calls where a dictation's calls `stt_start()`): nothing is typed, nothing touches Undo or the
  screen, and the error, if any, is not shown later.
- It runs only while the device is Ready and no upload is running, checked before each run. A real press is not
  blocked, but from loading the clip until its upload has started the bench holds the clip and the level stage
  (`audio_clip_load()` to `audio_clip_unload()`), and the recording waits for it: a press while the clip loads
  makes the bench give up at its next 5 ms chunk (`refused: a recording is running or starting`; the press waited
  0–41 ms on the board, the most while a 60 s clip was being written); one while it levels waits for the levelling
  (the release part: about 5 ms per second of clip, more for a loud one), and the run then says `not a
  measurement`, since that recording goes over the clip as it uploads (`perf_run.py` leaves the run out). A press
  during the upload records over the clip the same way, unannounced. That dictation then fails with "Still finishing
  the last upload" if the bench's upload is still running. Don't save settings from the LAN page during a bench
  either (the bench uploads with the settings the state machine holds).
- Before each run the bench does what a press does: the CPU to 240 MHz, then the screen lit (`ui_full_speed()`,
  `ui_note_hw_button()`), and it lights it again every second while it waits. A dimmed or dark screen runs the CPU at
  80 MHz (`ui_power.h`), which no dictation does: benched on a dimmed screen (before the bench did this), a full TLS
  handshake took 3.4 s instead of 1.4, and a 30 s clip levelled in 490 ms instead of 180.
- The level stage runs on the bench's task: core 1 at priority 5 like `app_sm`, with its stack in PSRAM so that the
  bench leaves internal RAM as a dictation does. In a dictation the Transcribing screen is up meanwhile, and its
  animation runs on core 1 at the same priority (Halo's frame task): with Ready on the screen the stage is faster than
  in a dictation (a 30 s clip's release part: 91 ms against 144; before the high-pass moved into the recording,
  the whole stage took 180–190 ms against about 280). `perf_run.py` puts the Transcribing screen up
  for its benches (`ui state transcribing`); compare `levelled in` between builds measured the same way.
- Each run ends with `bench: stt i/N: levelled clip crc32 X`, the CRC of the WAV as uploaded (header and levelled
  samples), then `bench: stt i/N S s: OK in T ms: "<transcript>"` (or EMPTY, FAIL with the reason, NO ANSWER);
  T runs from just before the upload starts (`stt_bench_start()`) to the answer, the level stage's release part
  included (as a dictation's release → transcript; loading the clip came before). The CRC
  is the same on two builds that level the same clip the same way, byte for byte (a level stage that must not change
  the audio is checked with it on the board), and the transcript is in the log so that a run that changes what the
  server hears shows.
  `bench: stt: done, K of N ok` closes the set.

### `stt level [RUNS [SECONDS [DB]]]` (bring-up builds)

The same clip as `stt bench` (SECONDS long, DB louder) through the level stage alone, on the bench's task, uploaded
nowhere: per run, `audio: bench clip high-passed and measured in N ms` (what a recording does as it goes),
`audio: levelled in N ms …` (what the release does) and `bench: level i/N: levelled clip crc32 X`. The stage's time
without a connection running beside it (in a dictation, and in `stt bench`, it shares PSRAM and the cores with the
TLS handshake), as many runs as wanted at no upload. Defaults 1, 5, 0. Refused like the bench unless the device is
Ready with no upload running, and it holds the clip as the bench does, here until the CRC is taken: a press waits
for that (`bench: level i/N: a press waited for this run`). At full speed, like the bench; with whatever screen is up
(`ui state transcribing` for a dictation's).

### `kbd type [ascii|intl]` (bring-up builds) — TYPES INTO THE COMPUTER

Types a fixed paragraph (about 300 characters; `ascii` by default, `intl` with accents, dead keys and AltGr
characters) through `hid_kbd_type()`, the path a transcript takes, over whatever link a dictation would use (a
bring-up build types over Bluetooth only), and logs `kbd: typed N characters in T ms, X ms per character`. Refused
unless the device is Ready with no dictation waiting for Send or Undo (Undo would then backspace over the
paragraph) and a computer is connected. The screen lit and the CPU at 240 MHz throughout, as for a dictation (the
upload bench, above): typed under a dimmed screen, at 80 MHz, the `ascii` paragraph took 17.8–18.4 ms per character
over Bluetooth instead of 16.8 (a test build with every report zeroed). For T1/T2, in the acceptance session, with a
scratch editor focused; check the typed text character for character. The USB numbers need a shipping build, which
has no console input: there, use M4 in `PERF_REPORT.md` (a real dictation's log), as below.

### `sleep`, `sleep window S`, `sleep saver 0|1`, `sleep locks` (bring-up builds)

The chip's light sleep while the screen is dark (`main/sleep_gate.h`), which happens only with Battery saver
switched on: a setting, off by default. A computer on the USB cable keeps the chip awake too, and a bring-up build
takes any cable with power for its console's computer, so by itself a board on the bench never sleeps.

- `sleep saver 1` switches Battery saver on for the gate alone, and `sleep saver 0` off: nothing is stored, and the
  stored setting is back at the next save of the settings or restart. It is how to measure the sleep on a device
  whose setting is off and leave it so.
- `ui saver 0|1` (`main/ui/ui_debug.h`) stores the setting as the switch in Settings → Battery saver does: the
  switch's own job, so the screens' copy follows and the state machine applies it at its next quiet point.
- `ui saver 0|1 S` stores it as a save from the settings page does, S seconds from now (1 to 3600), by a timer:
  the store is written and the state machine told, and the screens hear of it as they do after such a save. Begun
  before a `sleep window`, it is a change that arrives in the dark. It is dropped if demo mode has begun by then.
  Put the device's setting back after either.
- `sleep` prints what the gate holds and why (`Battery saver is off`, `a computer on USB`, `the screen is lit`,
  `may sleep`), and since the last `sleep`: the naps, their mean length, the share of the time asleep, how many
  sleeps the chip refused, how many a pin ended, how far the tick count ran ahead of the clock, and the levels of
  BOOT, the panel's TE and the touch chip's interrupt.
- `sleep window S` takes the console's own cable for a charger's for S seconds: with Battery saver on and the screen
  dark (`ui dim`, or its own time) the chip then sleeps. The console's USB pad is off for that long, so the port is
  silent: the computer keeps it, and it answers again when the window is over. (Left alone, light sleep switches
  that pad off and on twenty times a second, and after minutes of a port that answered only now and then macOS no
  longer took it up by itself.) Nothing can end a window early, since nothing typed arrives: close the port, wait
  it out, open the port again and ask `sleep`. It opened at the first try after windows of 20 s to 25 minutes.
- `sleep locks` prints ESP-IDF's table of power-management locks (who held the chip awake, for how long) and the
  time spent in each mode. The `awake` lock is the gate's own. `CONFIG_PM_PROFILING`, bring-up builds only.

Every build's `diag` line ends with `asleep P% in N naps, S s in all`: the last 5 s, and the sum since the start.

### `radio`, `radio ps 0|1`, `radio ble 0|1` (bring-up builds)

What the radios and the network stack do to the chip's sleep, counted since the last `radio` (`main/radio_probe.h`).
It stands in front of seven calls (`esp_phy_enable()` and `esp_phy_disable()`, `esp_vhci_host_send_packet()`,
NimBLE's `ble_transport_to_hs_evt_impl()` and `ble_transport_to_hs_acl_impl()`, the two I²C transfers: `-Wl,--wrap`,
bring-up builds only) and passes each on as it came. Print it once before a `sleep window`, to start the count, and
once after:

- **Each radio's wake-ups:** how often Wi-Fi and Bluetooth each switched the radio's front end on, per second, and the
  share of the time each held it. Under both, two rows of bands: how long after the wake-up before it each one came,
  and how long the radio then stayed on.
  - Wi-Fi, a beacon every 102 ms: every beacon is the `<150 ms` band, one in three the `<400 ms` band.
  - Bluetooth at 15 ms with latency 22: a wake-up at every 23rd event is the `<400 ms` band (345 ms). One in the
    `<20 ms` band came one connection interval after the last. A radio left on across two events shows in the "on
    for" row instead (`<25 ms` or longer, where one event is `<6 ms` or `<12 ms`).
- **Bluetooth's wake-ups at the very next connection event, in runs.** Each of them is one the peripheral latency
  did not save, and together they are the whole excess over "every skip taken" (below). How many came in a row says
  why:
  - runs of 1 or 2: an event that failed (interference, Wi-Fi's turn at the radio, a late wake-up) and was tried
    again at the next one, or a packet from the computer and its answer;
  - runs of 2–3 about every 30 s: the computer's LE Ping;
  - a longer run: the controller listens to every event from the moment the computer announces a change until it
    takes effect. Measured on a Mac's link (PR #31): a new channel map makes a run of about 30 (the `16-63` band,
    0.45 s of every event), 2 to 14 times a minute, and those runs are nearly all of the excess. The channel map
    line under it says whether the map changed between two `radio`s.
- **The Bluetooth link:** interval, peripheral latency and supervision timeout as the stack has them now, and what
  they come to in events a second with every skip taken and with none.
- **The Bluetooth controller:** `SHUT DOWN` while Bluetooth is switched off (the stack is not running, and the main
  crystal stops in a light sleep). Otherwise `HELD AWAKE for keys` if `ble_kbd_keying(true)` was the last word (it
  must not be, between typings), how often it was held and let go, whether it is asleep at this moment, and how many
  commands and data packets the host handed it. Each of those wakes it: at rest there should be none but the one
  command `radio` itself sends for the channel map. And what the controller handed the host: data packets are the
  computer's own traffic (a read of an attribute, the Caps Lock LED).
- **Wi-Fi's power saving:** as the driver has it, whether coexistence power management is on, who asked (upload,
  quiet, somebody at the settings page), the listen interval the access point was told and the one the quiet uses.
  Printed after a window it is the awake state again: `MIN_MODEM`, off. The driver logs each change itself
  (`wifi:Set ps type: 2, coexist: 1`), and the access point's beacon interval and DTIM period at each connect.
- **TCP connections:** active, in TIME_WAIT, listening. An active one or one in TIME_WAIT keeps lwIP's 250 ms timer
  running: a dictation's connection is in TIME_WAIT for two minutes after it, because the device closes first.
  Measured (PR #31): one in TIME_WAIT in the minute after an upload and about two naps a second more, none three
  minutes after it.
- **I²C transfers a second:** between 9 and 10 while quiet (5 for PWR, 2 for the cable's power, the battery's five
  registers every two seconds), 12.8 awake.

`radio ps 0` leaves Wi-Fi at every beacon while quiet, as when not quiet, and `radio ps 1` goes back to one in
`CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS`: an A/B in one boot, with no reflash between the legs. Until the next restart.

`radio ble 0` switches Bluetooth off as the switch in the settings does, the stack shut down and the paired computer
let go, and `radio ble 1` switches it on again. Nothing is stored and the settings' own switch stays where it was, so
the next restart starts as the settings say. Each waits for the work to be done, 5 s at most (`STILL AT IT` if it is
not). The log says what each took: `ble: switched off: the stack gave back N KB internal; ...`, `ble: switched on:
the stack took N KB internal; ...`, and after either `ble: the switch's task is done, N bytes of its stack never
used`. On the board, over ten offs and ons: each off gave back 33 KB and each on took 34, to the same figures every
time (184 KB free, largest block 82, with it off; 150 and 78 with it on); the task left 4,760 bytes or more of its
stack unused in a stop and 2,376 in a start; and the paired Mac was on an encrypted link again 0.3 to 1.3 s after each
on, with no pairing request. Not yet tried: the settings' own switch (the device's screen, the settings page), a
dictation after an off and on, and a board powered on with Bluetooth off.

- Several digits are several switches 20 ms apart, with the wait after the last: `radio ble 10` is on, and off again
  on its heels, before the host's task has begun; `radio ble 1010` twice that. On the board `10`, `01`, `1010` and
  `0101` each ended in the state of its last digit. A stop straight after a start (in `1010` and `0101`) logs
  `E NimBLE: HCI wait for ack returned 19` and takes the 2 s the stop waits for the host, then ends as any other: not
  a failure.
- `radio ble fail STARTS [STOPS]` makes that many of the next starts and stops fail with nothing changed, as a start
  that finds no room in the internal heap and a host that will not begin to stop do. What follows is the real thing:
  the tries 1, 2, 4 ... s apart (`again in N s`), `diag`'s `ble did not start`, "Didn't start" on the device's
  Bluetooth screen and "Bluetooth didn't start" on the settings page, and the link coming back when a try works. On
  the board: three failed starts were tried again after 1, 2 and 4 s, and Bluetooth was up 7.0 s after the first,
  with `diag` and the screen saying so meanwhile; two failed stops after 1 and 2 s, off 3.0 s after the first, the
  controller `asleep` between and not `SHUT DOWN`; and switched on while a stop was failing, it advertised again
  and the Mac reconnected. The settings page's line was not looked at there: its end-to-end test has it, against
  the mock device.

### USB typing (T1): shipping builds, in the acceptance session

A dictation typed over USB, timed by the device's clock in its console log. It needs the owner: the board's buttons
for every flash (hold BOOT, tap PWR, release BOOT), a scratch editor focused on the computer, and the dictations.

1. Two shipping builds, each in a fresh directory: the commit before T1 (`5edc0ed`, from a worktree) as the base,
   `perf-pass` HEAD as the variant. An old `sdkconfig` keeps the interval it was made with:
   `grep KEY_INTERVAL build-acc-*/sdkconfig` must say 6 for the base and 4 for the variant.
   ```sh
   tools/idf.sh -B build-acc-var -DSDKCONFIG=build-acc-var/sdkconfig build
   ```
2. On the board, Bluetooth off (Settings): with a computer paired, typing goes over Bluetooth instead. The layout
   under test chosen on the board and on the computer. Flash with the board in download mode
   (`BUILD_DIR=build-acc-var tools/flash.sh`); it boots the new image by itself.
3. `$PY test/device/perf_run.py listen -o build-acc/var-macos-us-1.log` records the console of the shipping build's
   CDC port (303a:4004; it appears when TinyUSB starts, the last step of boot), sends nothing, and prints each typing
   and Undo as it ends.
4. Dictate the `kbd type ascii` paragraph (about 300 characters), three times; then Undo three times. Each layout:
   `us`, `abnt2` (Portuguese: dead keys), `de` (AltGr); each computer. Interleave builds: variant, base, variant.
5. `$PY test/device/perf_run.py typing build-acc/var-*.log`, and the same for `base-*`: every run, and the median
   per kind, link and layout. A typing runs from `sm: UPLOADING --STT_OK--> TYPING` to
   `hid: typed N bytes (M undoable characters) over USB`, divided by M (the trailing space included); an Undo from
   `sm: IDLE_READY --UNDO--> SENDING` to `hid: undid N characters`, divided by N. Both stamps are the device's ms.

What to expect on a computer that polls every 4 ms (bInterval 5 rounded down: macOS, Windows, Linux): every report
goes from 6 to 4 ms, so every time is two thirds of the base's. ASCII on `us` and Undo are two reports per character:
12.0 → 8.0 ms per character, 537 characters 6.4 → 4.3 s. Dead-key and AltGr characters take more reports, in the same
ratio. A computer that keeps 5 ms: 12 → 10. One that polls faster than asked: 12 → 8 (the 4 ms floor sets the pace).

- **Pass:** the variant's median is about two thirds of the base's for the same computer, layout and text (ASCII on
  `us` 7.9–8.3 ms per character), and every run types exactly what `stt: transcript: "…"` says, plus a space.
- **Fail:** any character lost, doubled or wrong (accents included), a key that repeats by itself, an Undo that leaves
  or takes too much, a Send that sends twice or not at all, or any `hid:` warning (`HID endpoint never became
  ready`, `typing aborted`, `operation ended with a key down`), which `listen` and `typing` list. If one computer,
  KVM or remote-desktop client loses keys only on the variant, `CONFIG_VOCAKEY_KEY_INTERVAL_MS=6` gives back the old
  pace exactly (`test/host/test_pace.c`); say which.

### Bluetooth typing (T2): bring-up builds, in the acceptance session

A bring-up build types over Bluetooth only, so no buttons are needed to flash it. It needs the owner: a scratch
editor focused on the paired computer, and the dictations.

1. Two bring-up builds, each in a fresh directory: the commit before T2 (`413953c`, from a worktree) as the base,
   `perf-pass` HEAD as the variant (the A/B commands below). The layout under test chosen on the board and on the
   computer. After a flash the board's log says the interval the computer chose: macOS moves every keyboard to
   `ble: link parameters: interval 15.00 ms, latency 22, timeout 2000 ms` about a second after it connects.
2. `kbd type`, its result on the device's clock: `tools/halo.py do "kbd type ascii" "wait 12" | tee
   build-acc/ble-var-macos-us-1.log`, then `intl` the same way (`wait 15`). Check the typed text character for
   character against `KBD_TEXT` in `main/perf_bench.c`, plus one space.
3. Dictations and Undo: `$PY test/device/perf_run.py listen -o build-acc/ble-var-macos-us-2.log` (not at the same
   time as step 2: one program at a time on the port). Dictate the `ascii` paragraph three times, then Undo three
   times.
4. Each layout: `us`, `abnt2` (dead keys), `de` (AltGr). Interleave builds: variant, base, variant.
5. `$PY test/device/perf_run.py typing build-acc/ble-var-*.log`, and the same for `ble-base-*`: medians per kind and
   layout (`over Bluetooth`).

What to expect at macOS's 15 ms: a report every 8 ms instead of every 12, so 24.9 → about 17 ms per character for
ASCII and Undo (two reports each; 537 characters 13.4 → 9.1 s), 26.7 → 18.0 for the `intl` paragraph on `us`
(numbers from the typing path with every report zeroed, test build, 2026-12-04). macOS takes at most two reports
per connection event and skips the odd event, so 8 ms is about what the link carries: now and then the stack holds a
report back until the link has caught up (`ble_kbd_send_report()`), which slows nothing down. Another computer:
half its interval, rounded up, 2 to 12 ms (`pace_ble_gap_ms()`); with an interval longer than 24 ms the link sets
the pace.

- **Pass:** the variant's ASCII median is about 17 ms per character (16.5-18.5), about 0.7 of the base's, and every
  run types exactly the text, nothing lost, doubled or wrong (accents included); Undo removes exactly what the
  dictation typed.
- **Fail:** any character lost, doubled or wrong, a key that repeats by itself, a Send that sends twice or not at
  all, `ble: report not sent` (`link congested` or `host gone`), `NIMBLE_HIDD` errors, or any `hid:` warning
  (`typing aborted`, `operation ended with a key down`).

## `perf_run.py`

Run it with esptool's Python, which has pyserial: `PY=~/.local/share/uv/tools/esptool/bin/python`.

CI has no board: it compiles the script and runs its `--help` and every subcommand's (with pyserial installed), so
argument parsing must not open the port. The firmware side (`perf_bench.c`, the bench commands) is compiled by CI's
bring-up build.

### `run`: one boot, everything measured

```sh
$PY test/device/perf_run.py run -o build-perf-x/var-1.json --label var
```

1. Resets the board and reads the boot log from its first line, through Ready and `main: boot complete`,
   whichever comes later (with a quick DHCP, Ready comes first).
2. 30 s at Ready (`--settle`), then the next `diag` line, then `sys` twice, 10 s apart: the second one's CPU column
   covers those 10 s (the first covers the whole boot).
3. The Transcribing screen up (`ui state transcribing`), as in a dictation, and `sys`: unless the CPU is at 240 MHz,
   no benches (`stt_cpu_mhz` in the JSON). Then `stt bench 3 5 3` and `stt bench 3 30 3` (`--stt`, `--stt-secs`,
   `--gap`, `--stt-db` for DB; `--no-stt` skips them).
4. `sys` again: the lowest internal heap the uploads left (`lowest ever`), and the CPU still at 240 MHz. Then the
   real screen back (`ui state real`).
5. Demo mode on (confirmed), the screens' made-up world (`tools/video/scene.py`'s), then for each of Ready,
   listening (`ui voice 1`), transcribing, and Settings opened and closed (the gear, then `back`, every 1.5 s): two
   of Halo's 5 s frame-rate lines after the one in which the screen changed, and Halo's `bench` of the screen at
   rest (for Settings: the list, open). Demo mode off,
   confirmed. `--no-frames` skips it.
6. `sys` once more.

It takes about three minutes, and writes `NAME.json` and `NAME.log` (the console, redacted).

What the JSON holds:

| Key | What |
|---|---|
| `boot.ms` | device ms at each milestone: bootloader, `esp_psram` found, PSRAM memory test start/OK, `app_main`, Halo's `vocakey start`, `display … ok`, `touch:`, `halo: started`, `internal heap after display`, PMIC, Wi-Fi driver, `beep: speaker up`, `Bluetooth took`, `boot complete`, BLE host connected, `wifi:connected`, `got ip`, Ready. Halo's own lines carry no timestamp: those (listed in `boot.estimated`) are taken from when they arrived, capped by the next timestamped line; `after_display` is the exact one right behind `halo: started` |
| `boot.*` | `psram_memtest_ms`, `dhcp_ms` (connected → got ip), `wifi_retries` (disconnects before Ready), and the boot's heap lines: `after_display_kb`, `bt_took_kb`, `bt_left_kb`, `bt_left_blk_kb`, `boot_free_kb` |
| `idle_diag` | the `diag` line at Ready + 30 s: internal heap and largest block, DMA heap and largest block, PSRAM, beats |
| `idle_sys` | `sys` at Ready + 40 s: internal free / largest / lowest ever, DMA, PSRAM (KB, rounded down), CPU load per core and per task over 10 s, every task's stack high-water mark (bytes free) |
| `stt_cpu_mhz` | the CPU's clock with the Transcribing screen up, before the benches: 240, or no benches |
| `stt` | per upload: `level_ms`, the levelling report, `connect_ms`, `waited_ms`, `body_ms`, `kbps`, `answer_ms`, `total_ms`, `end_to_end_ms` (the bench's T), result, transcript, `clip_crc`, endpoint host and model; `void` on a run a press spoiled (left out of the medians) |
| `sys_after_stt` | `sys` after the uploads: `internal_lowest_kb` is the dictation path's low point |
| `frames` | per screen: the fps lines (`frame_ms` average and `frame_max_ms`, `fps`, `behind_pct` of frames drawn behind the scan, `update_ms`, `missed`, `late`) and `bench_ms`, Halo's whole frame drawn on one core |
| `sys_end` | `sys` at the end; Halo's `bench` has kept 11.8 KB of internal RAM by then |

Heap is measured before anything that keeps memory for the rest of the boot: Halo's `bench` and `shot` each keep an
11.8 KB internal band (`halo_frame.cpp`), so they come last, and `shots` runs in a boot of its own.

### `compare`: medians, side by side

```sh
$PY test/device/perf_run.py compare 'base=build-perf-x/base-*.json' 'var=build-perf-x/var-*.json'
$PY test/device/perf_run.py compare build-perf-baseline/ build-perf-x/      # a directory is a group
```

Quote a `NAME=` argument that has a `*` (zsh refuses an unmatched glob; the tool expands it itself). One column
per group, each figure the median over the group's runs (and within a run, over its uploads and fps
lines), and the last column minus the first. Then every levelled clip's CRC and every transcript each group got,
with how often.

### `listen` and `typing`: ms per typed character

```sh
$PY test/device/perf_run.py listen -o build-acc/var-1.log [--secs S]   # until Ctrl-C without --secs
$PY test/device/perf_run.py typing build-acc/var-*.log
```

`listen` opens the board's console, whichever build runs (a shipping build's CDC port, 303a:4004, or a bring-up
build's USB-Serial-JTAG port, 303a:1001), the way `run` opens it: nothing is reset or sent. It stores the console,
redacted, and prints each typing, Undo and `kbd type` as it ends, with ms per character, and any `hid:` warning or
`ble: report not sent`. `typing` does the same from stored logs (any capture of the console will do), then the median
per kind, link and layout. Bluetooth typings show as `over Bluetooth`.

### `shots` and `compare-shots`: the screens, pixel for pixel

```sh
$PY test/device/perf_run.py shots -o build-perf-x/shots-var
$PY test/device/perf_run.py compare-shots build-perf-baseline/shots build-perf-x/shots-var
```

Resets the board, waits for Ready, then in demo mode with Halo's clock paused (`pause`, and `step N` waited for until
the board has computed the frames) takes a `shot` of: Ready, listening (level 60, 0:04), transcribing, Settings,
the Wi-Fi page, the layout picker, the PWR countdown (`pwr long`), and the setup screen (`ui setup 3`). Every screen
shows the made-up world, nothing of the board's. PNGs and `shots.json` go into the directory. `compare-shots` exits
0 when every screen is identical; the countdown's ring may differ by a few dozen anti-aliased pixels between two boots
of the same firmware (its start is read in real time), which it reports as jitter. None of these screens shows the
firmware version, so two commits compare cleanly. Leave the board with a fresh boot afterwards (a `run` does that).

## An A/B, the way the owner wants it

Both as bring-up builds, each in its own directory with a fresh sdkconfig; the base from a worktree of the commit
before yours (the brief has the details), interleaved variant, base, variant, and medians:

```sh
tools/idf.sh -B build-pp-ITEM-var -DSDKCONFIG=build-pp-ITEM-var/sdkconfig \
    -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bringup" build
# the base: the same in a worktree of HEAD~1, into build-pp-ITEM-base
PY=~/.local/share/uv/tools/esptool/bin/python
for i in 1 2 3; do
  BUILD_DIR=build-pp-ITEM-var tools/flash.sh && $PY test/device/perf_run.py run -o build-pp-ITEM/var-$i.json --label var
  BUILD_DIR=<base build dir> tools/flash.sh && $PY test/device/perf_run.py run -o build-pp-ITEM/base-$i.json --label base
done
$PY test/device/perf_run.py compare 'base=build-pp-ITEM/base-*.json' 'var=build-pp-ITEM/var-*.json'
```

(Flashing ends with a watchdog reset; esptool may end in `OSError` as the port drops. `run` resets the board again
anyway, so it always starts from a fresh boot.) Then `shots` on both, and `compare-shots`.

Fewer runs where the item cannot change the rest: `--no-frames` for a network item, `--no-stt` for a screen item.
For an item that changes typing, `kbd type` in the acceptance session.

## The baseline

`build-perf-baseline/` at the repository root (gitignored) holds three `run`s and one `shots` of the bring-up build
of the commit that added this harness, with a `README.txt` naming the commit. Compare against it for a first look;
the A/B against the commit before yours is what counts.

## On the host

- `make test` runs `test_cleanup_equiv` twice (host flags, and `-O2 -ffp-contract=fast` as the device builds
  `cleanup.c`): 6,840 generated clips, byte-identical output and bit-identical report against `cleanup_ref.c`, the
  level stage as it was before the performance work. Never edit `cleanup_ref.c`. 5,671 of them are about the
  limiter's shortcuts (PERF_REPORT.md L6): peaks in the first and last windows, at the look-ahead's edge, where
  its scan's stretches end, back to back, at the limit and either side, as the reduction settles, long after it
  has, and in very short clips.
- Every one of those clips also goes through the stream the recorder uses (`cleanup_stream_*`, PERF_REPORT.md L7):
  fed in runs of 1, 77, 80, 160 or 320 samples or of random lengths, followed by up to 2,000 more samples that the
  clip then ends before (what `audio_record_cut()` takes off; loud, silent or quiet, or the recording's own
  continuation for the tail cuts), which must not count: the same bytes and report as `cleanup_ref.c`'s, and the
  same peak as a stream fed only the clip. Then a matrix of every run length against every cut on a few clips, and
  cuts deeper than `CLEANUP_RECENT`, where the stream has only an upper bound of the peak (`apply()` in
  `cleanup.c` says why that changes nothing). `make equiv-mutants` (about 20 s) puts eight mistakes such a stream
  could make into copies of `cleanup.c` and checks that the test fails every one.
- `make equiv-clips` runs the same on every WAV in `scripts/audio-tap/clips/` (the owner's dictations; local only,
  never committed, nothing printed but counts): at +0, +6 and +12 dB, 30 tail cuts each, and all of them end to end.
- `test_typesnap` freezes what every layout types for 18 transcripts. If a change is meant to change what is typed,
  regenerate with `./test_typesnap --print > typesnap_golden.inc` and say so in the commit.
