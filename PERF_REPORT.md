# Performance report: where VocaKey spends RAM, time and power it doesn't need to

3 December 2026, against `main` at `e006b0d`. This collects a read-only review of the whole firmware for CPU, memory,
latency, idle power and boot time. Every proposal keeps the device's behaviour: the audio the transcriber hears,
typing on every layout, the screens, USB and Bluetooth. Each item says how to confirm the cost first, how to test a
fix off the device, and how to check it on the board. Nothing in the repository was changed apart from this file
and some gitignored `build-perf-*` directories.

## Status (5 December 2026)

The recommended items are implemented in PR #10, together with five the owner added along the way. Each item has its
own commit, and each was A/B-tested on the board against the commit before it. The section ends with an acceptance
session with the owner (typing, buttons, touch, power).

**The whole branch against `e006b0d`, measured on the board:**

| | Before | After |
|---|---|---|
| Internal heap free (largest block): at Ready / after the first upload | 82 KB (31) / 82 KB (31) | 159 KB (86) / 158 KB (72) |
| Internal heap, lowest point after uploads | 38 KB | 104–110 KB |
| TLS connect, later dictations | 1.3–1.4 s | 27–60 ms (session tickets) |
| Upload rate as written to the socket, Bluetooth connected / off | ~156 / ~380–410 KB/s | ~280–330 / ~500–560 KB/s |
| 5 s dictation, release → transcript (later dictations) | ~2.7 s | ~1.4–1.6 s |
| Bluetooth typing (`kbd type`, macOS) | 25.3 ms/char | 17.6 ms/char on a dimmed screen (80 MHz); 16.8 lit, as a dictation types (a test build, reports zeroed) |
| USB typing / Undo (real dictations, macOS) | 12.06 / 12.01 ms/char | 7.98 / 7.93 ms/char |
| `boot complete` | ~3.1 s | ~2.7 s |
| Ready after a reset the access point remembers | ~8.8 s | ~4.3 s |
| Core 1 busy, dimmed / dark | 7.2 % / 4.4 % of 240 MHz | 5.5 % / 4.6 % of 80 MHz (the work of 1.8 % / 1.5 % at 240) |
| Shipping image | 2.08 MB | 1.96 MB |

In the acceptance session, every text typed matched exactly. Recordings still started 107–108 ms after the press
(the press tone's mute). A power-off and power-on within 4 minutes associated on the first try.

**Per item:**

| Item | Result | Commit |
|---|---|---|
| Baseline | Clean-up oracle and typing snapshot tests; bring-up-only harness (`stt bench`, `stt level`, `kbd type`, `test/device/perf_run.py`) | `bebaf52`, `997e655` |
| C1–C4 | Done. The Bluetooth descriptor change ships without a migration path (owner's decision) | `c59d34a` |
| R1–R7 | Done: +41.6 KB internal (R5 gave 2.9 KB, not 3.6) | `993e0bb` |
| L1 | Done: the levelling time comes off release → upload | `8218045` |
| L2 | Done: 1.8× upload rate; 30 s clip −2.8 s, 60 s clip −5.6 s. Then 64 KB instead of 32: 1.46× again to OpenAI as written to the socket (318 → 464 KB/s; about 1.4× delivered, since the timing's body ends with up to the send buffer still queued), a 30 s clip −0.7 s end to end; 1.3× to a LAN server | `b0f59a9`, `perf-followups` |
| L4 | Done: answer −68 to −107 ms (fixed-delay server; OpenAI's spread hides it) | `5edc0ed` |
| T1 | Done: USB 12 → 8 ms/char, confirmed in acceptance | `3b59142` |
| S1+S2 | Done: +26 KB; 32-minute flash-write soak clean | `f1d8779` |
| O1 | Done: +8.9 KB. At `-Os`, IDF adds `-freorder-blocks -mno-target-align`, so `cleanup.c` negates them | `915719c` |
| L3 | Done with session tickets, which api.openai.com supports; session IDs aren't reliable there. Holds 392 B | `ce5ffbb` |
| B1 | Done: every boot milestone about 300 ms sooner | `bc60829` |
| P2 | Done: accelerometer off unless rotation is Automatic; its probe is off the boot path (−70 ms) | `c62ae4d` |
| P1 | Done: slow advertising outside pairing windows. macOS already sets latency 22, and latency doesn't help Wi-Fi coexistence | `413953c` |
| T2 | Done: Bluetooth 25 → 17 ms/char. Also fixes a back-pressure check that counted the wrong mbuf pool, which could abort typing with a key held | `6190b32` |
| L6 | Done: bit-exact; loud clips level in half the time | `252c977` |
| #16 idle CPU (owner) | Done: dimmed or dark, Halo computes a frame on every 4th refresh | `b53f97f` |
| W1 | **Not done.** The buffers are internal (66.7 KB); TX 16 → 8 would free 13.9 KB. Measured on a quiet network (7 interleaved boots of each combination): neutral with the 32 KB send buffer, but with 64 KB uploads run 8–10 % slower (a 30 s clip +0.2 s). Left at 16 | `8467959`, `perf-followups` |
| #17 association (owner) | Done. A reset leaves a stale PMF association, and the driver then blacklisted the AP. Now it retries at once, and a PWR power-off leaves Wi-Fi cleanly | `1aa49d7` |
| P3 panel Sleep In (owner) | Done, when Always On is off | `02cfd8e` |
| 80 MHz while dimmed or dark (owner) | Done; 190-minute soak clean | `a9a01ef` |
| #18 PIE (owner) | Band clear and 180° turn 3× faster; nothing else here can use it. Safe in tasks, never in ISRs | `f052de1` |
| Always On touch (owner) | Done: a touch on the dimmed screen acts at once; a black screen's first touch only wakes | `cf516d2` |
| L7 (follow-up) | Done, byte-exact: the high-pass and the frame energies run on the capture task as the clip is recorded (about 0.5 % of core 1 while recording, 8 KB PSRAM, 80 B internal). With a resumed TLS session, a 15 s clip waits 33 ms for levelling instead of 114 (5 s: 2 instead of 38); the release's part of levelling is 40–50 % shorter, and what is left is the gain pass over the clip in PSRAM | `perf-followups` |
| Two reviews of the branch | Fixed: a Bluetooth release given up on behind a stalled link left a key repeating on the host; a PWR hold's Wi-Fi leave hid the drop from the state machine and a failed rejoin was never retried; a brightness command went to the sleeping panel; Send and Undo let the screen dim and sleep at 80 MHz; the harness benched uploads at 80 MHz on a dimmed screen (since `a9a01ef`: TLS 3.4 s instead of 1.4). The clock switch's timing is now stated as a residual risk | `775a519`, `a1485a0`, `f05c10b`; the harness with this row |

**Not done, and worth knowing:**

- **Deferred (owner's call):** the DHCP ARP check (1–2.5 s per join), the PSRAM memtest (433 ms per boot), dropping
  release reports, and the ECC tables (mostly moot now that TLS resumes). Streaming the high-pass into capture (L7)
  was done afterwards, because with TLS resuming in ~30 ms levelling was back on the critical path (120–185 ms waited
  in the acceptance session). What is left of it at the release, about 5 ms per second of audio beside the
  Transcribing screen, is the gain pass, which could only go further by applying the gain as the body is sent.
- **W1 TX = 8**: with the 64 KB send buffer, 13.9 KB of internal RAM costs 8–10 % of the upload rate. Worth it only
  if internal RAM runs short again; 12 buffers were not tried.
- **Not tested:**
  - Windows and Linux hosts (USB pacing, Bluetooth interval pacing, the connection-parameter request);
  - an SPI peripheral, if one is ever added (R4 would need turning back on);
  - current, since no meter was available.
- C2's slow-trickle client can still hold the settings server for content-length × 5 s; there is no total deadline.
- The 80 ↔ 240 MHz switch comes whenever the screen dims or lights, not only when both cores are idle as ESP-IDF's
  own scaling does: a busy-wait under way then ends early or late (`docs/hardware.md`). No fault seen.
- With the 64 KB send buffer, a TCP retransmission timeout resends up to 64 KB of unacknowledged data instead of 32,
  so on a congested network the gain could shrink. Untested.

**The dark screen (8 December 2026, PR #18).** A power investigation of the black screen (Always On off) found the
chip and its radios awake all the time, and three chips never switched off. Two of this report's deferred items turned
out to be worth doing there, and one thing it never had:

| Item | Result |
|---|---|
| **X10**, the capture task at idle | Done while the screen is dark, with what the item did not count: I²S and the codec sleep with the task (`board_audio_sleep()`), 8 mA by the codec's datasheet. A press out of the dark wakes them in 5 ms; its tone and its recording come that much later (the clip starts 112 ms after the press instead of 108) |
| **X11**, the touch chip's low-power scan | Done while the screen is dark (the item asked about dimmed, where a touch presses what it lands on): 1.6–2.5 mA by the datasheets of the chip's family |
| Bluetooth modem sleep (new) | Done, always: the controller lets go of the radio's front end between its events. It is held awake while keys go out: asleep between them, typing slowed from 16.75 to 18.2 ms per character |

Measured on the board, dark, on its Wi-Fi network with a computer connected over Bluetooth: bring-up builds of
`b080764` and of the branch, interleaved, two legs each of seven minutes (medians):

| Dark | Before | After |
|---|---|---|
| Radio front end (PHY) held by Bluetooth / by either radio | 100 % / 100 % | 4.6 % / 14.3 % |
| Wake-ups a second, core 0 / core 1 | 1,428 / 1,209 | 1,040 / 1,018 |
| `audio_cap` | 1.9 % of core 1 | asleep |
| Chip temperature, the last 3 minutes of 7 | 42.8 °C | 36.3 °C |
| Touch chip answers I²C (in its low-power scan it does not) | every look | 1 look in 8 |

No current was measured: there was still no meter (M8). The speaker's amplifier (3–4 mA by its datasheet) and ALDO1
stay on in the dark; `docs/hardware.md` says why, with the measurements. Internal heap, upload rates and lit frame
times did not move (three `perf_run.py run`s of each).

**Light sleep while the screen is dark (8 December 2026, PR #19).** The same investigation's larger finding: the chip
never slept. With Battery saver switched on (a setting, off by default: off, none of this happens and the dark
state is PR #18's), the screen dark and no computer on the USB cable it now does, in ESP-IDF's automatic light sleep,
with Wi-Fi and Bluetooth connected throughout. That took four things, one of them an item of this report:

| Item | Result |
|---|---|
| **X7**, idle-path trimming | Done while it is quiet (dark, no computer on USB), where it is no longer about a percent of a core: a task that wakes every 5 ms stops the chip from ever sleeping. BOOT is waited for by its interrupt, the UI worker waits for a job, the dark screen's frames come a second apart, the power chip is asked every 200 ms. With a computer on the cable all of it is as it was |
| ESP-IDF's power management (new) | On for the sleep alone, given one CPU frequency so that it never switches the clock, which stays Halo's (the 80 MHz item above). ESP-IDF's own scaling behind a lock, built for comparison, slept the same share and ran 13.6 % of a dark leg at 240 MHz, switching hundreds of times a second |
| The display's SPI bus (new) | Halo held it, and the driver's power-management lock, for good: given back while the panel sleeps (Halo patch `0015`) |
| Wake-ups by pin (new) | BOOT and the touch chip's interrupt end a sleep. A press of BOOT is counted 4.8–6.3 ms after its edge, out of a sleep or not (polling: 5–10 ms) |

Measured on the board, dark, on its Wi-Fi network with a computer connected over Bluetooth: bring-up builds of PR #18's
head and of the branch, interleaved, two legs each of seven minutes (medians). A bring-up build's console is a
computer on the cable, so the branch's legs ran in a `sleep window` (`test/device/README.md`):

| Dark | Before (PR #18), and with Battery saver off | After, with Battery saver on |
|---|---|---|
| Asleep (ESP-IDF's count) | never | 71 % |
| Sleeps a second, and their length | – | 22, of 31 ms |
| Awake for a radio / with a core running | – | 14 % / 12 % |
| Chip temperature, the last 3 minutes of 7 | 34.4 °C | 31.2 °C |
| I²C transactions a second | 12.8 | 9.6 |
| `ui` / `halo_frames` / `button`, % of a core | 1.1 / 0.9 / 0.6 | 0.2 / 0.1 / 0.0 |
| Wi-Fi and Bluetooth | connected | connected |

With the setting off, measured again on the head that has it: no sleep in a dark leg, and the UI worker, the frames
and the button task at 1.3 / 1.0 / 0.7 % of a core, as before PR #19. Switched on, the same leg slept 68 % of its
window; switched in the dark, either way, it took effect at once, with no restart (`docs/hardware.md`).

An hour of it in one window: 90,139 sleeps, asleep 70.8 % of the time, Wi-Fi and the same Bluetooth connection up
throughout, no reset. No current was measured: there was still no meter (M8). Lit frame times, upload rates, the typing
pace and boot did not move (two `perf_run.py run`s of each, and four zeroed `kbd type`s), and the internal heap is
2 KB lower (151 KB free at Ready on the shipping build, the largest block 76 KB): `docs/hardware.md` has the numbers, what the sleep costs, and what was left alone (Wi-Fi's own power
saving, which is most of the time still awake).

**Fewer wake-ups while it sleeps (12 December 2026, PR #31).** #19's dark legs woke the chip about 22 times a
second: 10.8 for Wi-Fi's beacons, 6.3 for Bluetooth, the rest the firmware's own timers and lwIP's. Two changes were
built for that, both only while it is quiet (Battery saver on, dark, no computer on USB), and then measured on the
board: one stays, one was taken out again.

| What | Change | Measured |
|---|---|---|
| Wi-Fi's beacons | One beacon in three (`WIFI_PS_MAX_MODEM`, `CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS`), every beacon again the moment the quiet ends, and for half a minute after a request to the settings page. With Bluetooth up the listen interval counts only with ESP-IDF's coexistence power management (`CONFIG_ESP_COEX_POWER_MANAGEMENT`, `esp_wifi_coex_pwr_configure()`): without it the coexistence scheme's one-beacon period decides, which is why `WIFI_PS_MAX_MODEM` alone had changed nothing (the "Not this" under L4). Uploads still run with `WIFI_PS_NONE` (L4), and win | **Kept.** 0.1045 → 0.0828 W. Wi-Fi's wake-ups 9.9 → 3.6 a second, asleep 70.9 → 79.7 % of the time. One in twelve since #38 (§4, "Power") |
| The firmware's timers | Every wait by the clock on one 200 ms grid (a core module with its host test, a Halo patch, call sites in the touch task's look at the power chip, the dark frames, the UI worker, rotation, the `diag` line and the state machine, whose tick went to 0.4 s). With it, the battery and the worker's look at the network were not read while nothing showed them | **Removed.** 0 ± 2 mW: 1.7 naps a second fewer, the time asleep the same |
| Bluetooth | Nothing changed, and nothing here can. It wakes more often than its latency says (2.9 a second on a Mac's link, 3 to 9.5 measured) because the Mac sends channel map updates: at each the controller listens to about 30 connection events in a row, 2 to 14 times a minute. And ESP-IDF wakes the chip 7 % of each Bluetooth sleep early. `radio` on a bring-up console counts both | The runs: 4.5 a minute over an hour, 2.2 wake-ups a second. The early wake: the `bt` lock held 6.9 to 7.8 points of the time more than Bluetooth had the radio, in 14 legs of 14 |

Measured with a USB power meter on the board's cable (100 samples a second; M8's current, for the first time), the
battery full and not charging, the screen dark, a Mac connected over Bluetooth, an access point with a DTIM period of
1. First bring-up builds, the chip's sleep counted over 240 s windows (`sleep window`), medians of the legs;
`radio ps 0|1` switches the beacons within one boot:

| Build | Legs | Power | Asleep | Naps a second, and their length | Wi-Fi's wake-ups a second |
|---|---|---|---|---|---|
| `main` | 4 | 0.1001 W | 73.1 % | 23.4 of 31 ms | not counted: no `radio` there |
| The branch, every beacon: the grid alone | 5 | 0.1016 W | 72.7 % | 21.7 of 33 ms | 9.9 |
| One boot of it: every beacon | 2 | 0.1045 W | 70.9 % | 21.2 of 33 ms | 9.9 |
| The same boot: one beacon in three | 2 | 0.0828 W | 79.7 % | 12.0 of 66 ms | 3.6 |
| One beacon in three, an hour | 1 | 0.0761 W | 83.7 % | 12.6 of 66 ms | 3.4 |
| Battery saver off (no sleep): `main`, the branch, the branch built without `CONFIG_ESP_COEX_POWER_MANAGEMENT` | 2 each | 0.170, 0.167, 0.167 W | 0 | – | 11.7 |

Then shipping builds on a charger, 410 s each:

| Build | Power |
|---|---|
| `main` | 0.119 W |
| The branch: the beacons and the grid | 0.091 W |
| The branch with `CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS=0`: the grid alone | 0.122 W |

- **Wi-Fi's beacons are the whole gain:** 22 mW of 105 in the bring-up legs, 28 mW of 119 as shipping builds. With
  Battery saver off nothing moved, as intended: nothing is asked of the driver outside the quiet.
- **The grid bought nothing.** It took 1.7 wake-ups a second away, the naps grew a little longer, and the chip was
  asleep for the same share of the time: 0 ± 2 mW, which is the spread between legs. It was also the most invasive
  part of the branch, so the owner had it taken out before the merge, with what rode on it (the battery's pause, the
  worker's skipped look). Every wait by the clock runs "a period from now" again, and the state machine's tick is
  0.5 s always.
- **Dropped earlier, in review:** a variant in which the look at the power chip also "rode" on the radios, taken
  early whenever one of them had woken the chip (`CONFIG_VOCAKEY_QUIET_RIDE`). A look taken off the grid has its next
  one due 200 ms later, off the grid too, and nothing brings it back: counted with the other tasks' grid points it
  made more wake-ups than the grid alone unless the radios woke the chip three times a second or more.
- **Measured and not fixed: TCP's TIME_WAIT.** The connection a dictation closes stays in TIME_WAIT for two minutes,
  and lwIP's TCP timer runs every 250 ms meanwhile. In the minute after an upload the chip took 15.5 and 15.0 naps a
  second (two uploads, `radio` showing the connection); three minutes after it, 13.1 and 13.0. A few milliwatts at
  most for two minutes after each dictation, which windows of a minute do not tell from Bluetooth's spread. Closing
  with a reset or a shorter `CONFIG_LWIP_TCP_MSL` would end it.
- **Also on the branch:** the error screen's four seconds and the waits between Wi-Fi attempts go by `esp_timer`'s
  clock and are looked at on every pass of the state machine's loop. Counted in idle ticks, as on `main`, a steady
  run of events could put either off for as long as it lasted.

`docs/hardware.md` has each in full.

## How this was made

Six reviewers covered three areas, each area reviewed by one Claude Opus 5.5 agent and one Gemini 4 Neon agent
(through `agy`). Each pair had the same brief and was not told what the other found.

| Area | Files |
|---|---|
| Capture and upload | `audio_capture`, `beeper`, `core/cleanup`, `core/tonegate`, `stt_client`, `net_wifi`, `provisioning`, `config_store`, the Wi-Fi/lwIP/mbedTLS options |
| Typing and system | `hid_kbd`, `ble_kbd`, `core/keymap*`, `core/typeplan`, `app_sm`, `hw_button`, `orient`, `pmic`, `app_main`, every task, the FreeRTOS/USB/BLE/compiler options |
| Screens | `main/ui/*`, `main/linker.lf`, the Halo engine as patched (`components/halo`) |

- **Baseline.** All of them read one shipping build of HEAD, `build-perf-base/`, which contains the ELF, the map,
  `compile_commands.json` and `perf-reports/size*.txt`.
- **What the reviewers did.**
  - The Opus reviewers built variant firmwares with the ESP-IDF v6.1.1 container and read the Xtensa disassembly.
  - All six ran host benchmarks on the pure-C code.
  - None of them touched the board.
- **What I did.**
  - Checked every claim this report relies on against the code, the resolved `sdkconfig` and the ESP-IDF 6.1.1 source
    in the container. Items marked **checked** were confirmed that way.
  - Merged findings that two reviewers made independently. That agreement is noted as "found by".
  - Corrected or dropped the claims that did not hold up (section 4).

**Evidence tags**, as in `DSP_REPORT.md`:

| Tag | Meaning |
|---|---|
| [built] | Measured on a variant firmware build: the map, `idf.py size`, `_heap_start` |
| [static] | Read from the baseline ELF or map with the Xtensa tools |
| [host] | Run natively on a Mac |
| [code] | Read in this repository, `managed_components/` or ESP-IDF |
| [docs] | From Espressif's documentation or Kconfig help |
| [measured] | On the board, in `DSP_REPORT.md` §9 |
| [estimate] | Worked out, not run |
| [needs-device] | Only the board can settle it |

**Found by:** `Oc`, `Ot` and `Os` are Opus on capture, typing and screens; `Gc`, `Gt` and `Gs` are Gemini on the same
three areas.

## Summary

- **Internal RAM.** Today about 82 KB is free after boot, the largest block is 31 KB, and the low point after a
  dictation is 39 KB [measured].
  - Low-risk changes give back roughly 80–90 KB, which about doubles the free heap. The items overlap a little, so
    the total is approximate.
  - About 41 KB of that is already proven by building variants. It needs nothing at run time: moving statics to
    PSRAM, and taking drawing code that rarely runs and an unused SPI driver path out of IRAM (section 2).
  - Another 26 KB comes from moving seven task stacks to PSRAM.
  - The `-Os` build gives +10.8 KB [built].
  - Halving Wi-Fi's static TX buffers gives about 13 KB [needs-device].
- **Latency of a dictation**, release → transcript, against OpenAI:
  - Every dictation pays a full TLS handshake of about 1.33 s [measured]. Session resumption would save about 1.1 s
    on every dictation after the first.
  - lwIP's 5.76 KB send buffer caps the upload at one window per round trip. That costs 0.3–1.1 s on a 5 s clip and
    seconds on long clips. It never showed in `DSP_REPORT.md`, which measured against a server on the local network.
  - The level stage runs before the connection opens, though the two are independent (65–140 ms) [measured].
  - Modem sleep holds the answer until the next beacon (50–150 ms).
- **Typing** is paced by fixed sleeps, not by the CPU. A 537-character transcript takes 6.4 s over USB and 12.9 s
  over Bluetooth [estimate]. Pacing by the endpoint and by the connection interval saves 33% (USB) and 37–69% (BLE)
  without changing what the host receives.
- **Idle power.**
  - Bluetooth advertises every 30–50 ms forever when no host is connected.
  - The accelerometer is polled when auto-rotation is off.
  - With Always On off, the panel keeps scanning at brightness 0.
- **Boot.** Every boot pays three avoidable waits:

  | Wait | Cost |
  |---|---|
  | A leftover Arduino `delay(300)` in Halo | 300 ms |
  | The DHCP ARP check, on every Wi-Fi join | 1 s |
  | The 8 MB PSRAM memory test | 0.3–2 s |
- **A real bug, found along the way.** The Bluetooth HID report map caps key usages at `0x65`. ABNT2 types `/` and
  `?` as `HID_KEY_INTL1` (`0x87`), so on ABNT2 over Bluetooth those two characters are out of range for the host.
  Section 5 has this and five smaller issues.

## 1. Measuring: one procedure for every item

The board is the owner's configured device. These rules from `AGENTS.md` and `tools/video/README.md` ("Safety
first") apply to every step below:

- **Touches and buttons.**
  - Synthetic touches only in demo mode: run `tools/halo.py demo on` and confirm `demo=1`.
  - Never send `pwr`, and never run `esptool erase-*`.
  - A real press of BOOT, Send or Undo types into the paired computer, so focus a scratch editor first.
- **Flashing.**
  - The shipping build accepts no console input. To flash it, the person holds BOOT, taps PWR and releases BOOT.
  - A running bring-up build reflashes without buttons. Bring-up builds type over Bluetooth only.
  - Always finish on the shipping build.
- **Privacy.** Keep SSIDs, IPs and the PIN out of anything shared.

**M1. Builds.**
- Build the baseline and the variant as bring-up builds, each in its own directory with its own fresh `sdkconfig`. An
  existing `sdkconfig` keeps its old values when `sdkconfig.defaults` changes.

  ```sh
  tools/idf.sh -B build-ab-base -DSDKCONFIG=build-ab-base/sdkconfig \
      -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bringup" build      # on main
  tools/idf.sh -B build-ab-var  -DSDKCONFIG=build-ab-var/sdkconfig \
      -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bringup" build      # on the branch
  BUILD_DIR=build-ab-base tools/flash.sh
  ```
- **Static check.** Compare `tools/idf.sh -B <dir> -DSDKCONFIG=<dir>/sdkconfig size` (and `size-components`,
  `size-files`) with `build-perf-base/perf-reports/`.
- **Heap start.** The start of the internal heap moves by exactly what a static change frees:

  ```sh
  docker run --rm -v "$PWD:/project:ro" espressif/idf:v6.1.1 \
      xtensa-esp32s3-elf-nm /project/<dir>/vocakey.elf | grep -w _heap_start   # baseline: 0x3fcae030
  ```

**M2. Heap and stacks.**
1. Boot, wait for Ready, then wait 30 s more.
2. Record the boot lines `internal heap after display`, `Bluetooth took N KB internal` and `boot complete, free heap`.
3. Record one `diag` line (`heap NK (blk NK) dma NK (blk NK) psram NK`, every 5 s).
4. Run `tools/halo.py sys` and note internal free, largest block, lowest ever, each task's free stack, and CPU per
   task and core.
5. Have the person make one dictation, then run `sys` again for the lowest-ever figure.
- **Baseline:** 82 KB free, 31 KB largest block, 51 KB lowest after boot, 39 KB lowest after a dictation, 8% core 1
  at Ready [measured].
- **Pitfall:** don't run `shot` or `bench ring` before reading the heap. Each keeps 11.8 KB of internal RAM for the
  rest of the boot (`halo_frame.cpp:237,630`) and skews the A/B. Item X8 has the fix.

**M3. Dictation timing.**
- Put the timing patch from `build-perf-opus-capture/variant-x.diff` (`stt_client.c`) in both builds. It logs:
  `timing: connect N ms, waited for levelling N ms, body N ms (N KB/s), answer N ms`.
- The person dictates the `DSP_REPORT.md` §9 sentence five times and one 30 s paragraph.
- Use OpenAI (internet round trip) for every network item; the self-hosted LAN server hides L2 and L4.
- Record `levelled in N ms`, the timing line, and release → `transcript` from the log timestamps.
- The server's own time varies by ±0.4 s, so compare medians.

**M4. Typing timing.**
- Use a fixed ~40-word paragraph. ms per character = time from `--STT_OK--> TYPING` to `hid: typed N bytes (M undoable
  characters) over USB/BLE`, divided by M.
- Check the typed text character for character.
- Test layouts `us`, `abnt2` (dead keys), `de` (AltGr) and `ua`, on macOS, Windows and Linux.
- USB needs the shipping build; its log comes over the CDC console port.

**M5. Frame timing**, in demo mode.
- `tools/halo.py do "ui state listening" "ui voice 1"`, then `log 20` for the fps line (frame ms average/max,
  % behind the scan, missed, late). Repeat with `ui state transcribing` and with Settings opened and closed.
- For pixel identity: `pause`, a fixed state, `step N`, then `shot` on both builds and compare the images.

**M6. Boot timing.**
- Run three cold boots per build. The person power-cycles; never send `pwr`.
- Read the timestamps of: the `esp_psram` lines, `SPI SRAM memory test OK`, `vocakey start`, `display … ok`,
  `halo: started`, `boot complete`, `got ip`, and the transition to Ready. Bring-up builds log all of it.

**M7. Soak**, for anything that changes what can run while flash is being written.
- Run for 30–60 minutes on the variant.
- In demo mode, Settings animations run. From the LAN page, repeatedly save a harmless setting and revert it. Pair and
  forget a computer. The person dictates every few minutes.
- **Fail:** any reset (the boot log names the reason, and Halo counts crashes), any
  `assert failed: spi_flash_disable_interrupts_caches_and_other_cpu`, or `Cache disabled but cached memory region
  accessed`.

**M8. Current.** The AXP2101 has no current channel (`halo_powerlab.cpp:5-9`).
- Put a USB power meter between a charger, not the computer, and the board, with the battery charged full.
- Average 10 minutes per state.

## 2. What to change, ranked

| ID | Change | Gain | Risk | Effort | Evidence | Found by |
|---|---|---|---|---|---|---|
| **C1** | Bluetooth report map: allow usages up to 0xFF (ABNT2 `/` `?`) | correctness | very low | S | [code], checked | Gt |
| **R1** | Statics of beeper, provisioning, config_store, app_sm → PSRAM (`linker.lf`) | 12.0 KB internal | very low | S | [built] 11,264 B + 716 B | Oc Gc Ot Gt |
| **R2** | `HaloItem` statics `.data` → PSRAM `.bss` | 4.6 KB | very low | S | [built] | Os Gs Ot |
| **R3** | Halo draw functions VocaKey never or rarely runs out of IRAM | 12.1 KB | none at runtime | S | [built] | Os Gs |
| **R4** | SPI master/slave ISR not in IRAM (Halo drives SPI2 itself) | ~9.2 KB | low | S | [built] | Os Gt Ot |
| **R5** | MXIC octal-flash driver off (the board's flash is QIO) | 3.6 KB | none | S | [built] | Ot Gt |
| **R6** | FreeRTOS timer task off (nothing uses it) | ~2.7 KB | none at runtime | S | [static] | Ot |
| **R7** | TinyUSB CDC buffers 512 → 64 B | 1.3 KB (0.9 KB DMA) | low | S | [static] | Ot Gt |
| **S1** | Five app task stacks → PSRAM | 16.9 KB | low (asserts if broken) | S | [code], built | Ot Gt Gc |
| **S2** | Halo frame and touch stacks → PSRAM | 9.2 KB | low–medium | S | [code], linked | Os |
| **S3** | Upload task stack → PSRAM | 8 KB at the dictation low point | medium (TLS speed) | S | built | Oc Gc |
| **S4** | Trim stacks to measured need (`audio_cap`, `beeper`, `app_sm`, `httpd`) | 1.5–5 KB | low | S | [measured] HWMs | Oc Ot Gt Gc |
| **O1** | Build at `-Os` instead of IDF's debug `-Og` | +10.8 KB heap, −127 KB image | medium (A/B) | S | [built] | Ot Gt Gc |
| **W1** | Wi-Fi static TX buffers 16 → 8 (RX: measure first) | ~13 KB | low–medium | S | [docs] [needs-device] | Oc Gc |
| **L1** | Level the clip while the request connects | 65–140 ms per 5 s clip | low | S | [measured], built | Oc Ot Gs |
| **L2** | lwIP send buffer 5,760 → 32,768 B (PSRAM) | 0.3–1.1 s per 5 s clip over the internet | low | S | [code] [estimate] | Oc Gc |
| **L3** | TLS session resumption between dictations | ~1.1 s per later dictation | low–medium | M | [code] [estimate] | Oc (Gc: keep-alive) |
| **L4** | No Wi-Fi modem sleep while a request is in flight | 50–150 ms | low | S | [docs] | Oc |
| **L5** | mbedTLS fixed-point ECC tables (flash) | 100–300 ms per full handshake | low | S | [docs] [estimate] | Gc |
| **L6** | Clean-up DSP: limiter fast path and selection (bit-exact) | −43% release CPU on limited clips | none | S | [host] | Oc Gc |
| **L7** | High-pass and frame energies during capture (bit-exact) | 65–137 ms → ~10–20 ms | low | M | [host] | Oc Gc |
| **T1** | USB typing paced by the endpoint, not a 6 ms sleep | −33% typing and Undo time | low | S | [code], built | Ot Gt |
| **T2** | BLE typing paced by the connection interval | −37 to −69% | medium | S–M | [estimate] | Ot Gt |
| **T3** | Drop the release report between different keys | −42 to −46% frames | medium | M | [host] | Ot Gt |
| **P1** | BLE: slow advertising outside pairing; peripheral latency | ~2–4 mA | low–medium | S–M | [estimate] | Ot Gt |
| **P2** | Accelerometer off and unpolled unless rotation is Automatic | I²C + sensor current | low | S | [code], built | Ot Gt |
| **P3** | With Always On off: panel Sleep In, not brightness 0 | 3–10 mA, +120 ms wake | owner's call | M | [code] [estimate] | Os Gs |
| **B1** | Remove Halo's `delay(300)` | 300 ms per boot | low | S | [code], checked | Os Gs Gt |
| **B2** | Skip the DHCP ARP check | ~1.0 s per Wi-Fi join | low–medium | S | [code] | Oc |
| **B3** | Skip the 8 MB PSRAM memtest | 0.3–2 s per boot | low–medium | S | [docs] | Ot Oc Gt |
| **B4** | Beeper tones as const tables; IMU init off the boot path | ~100–200 ms per boot | very low | S | [estimate] | Oc Gt |
| **U1** | Rasteriser helpers inlined (bit-exact) | 0.3–0.8 ms per recording frame | none | S | [static] [host] | Os |

Section 3 has the details. The ones not in this table are lower value or need measuring before they are worth doing:
the flash items (F) and the measure-first items (X).

### Suggested order

- Each PR is small enough to A/B on its own. The memory note on IDF and toolchain changes applies: compare heap,
  stacks, timings and TLS against the old build on the board.
- PRs 1 and 3 change nothing at run time except where things live, so a size diff verifies most of them before the
  board is involved.

| # | PR | Contents | How to verify |
|---|---|---|---|
| 1 | Correctness | C1, then C2–C4 | |
| 2 | Static RAM | R1–R7 | M1 heap start, then one M2 + M5 pass |
| 3 | Stacks | S1, S2, S4 | M2, then M7 soak |
| 4 | `-Os` | O1 | full M2–M6 A/B |
| 5 | Upload | M3's timing patch, L1, L4, L2, W1 | M3 against OpenAI |
| 6 | TLS | L3 (and L5) | M3 |
| 7 | Typing | T1, T2 (logging first), T3 behind a Kconfig switch | M4 |
| 8 | DSP | L6, L7 | host equivalence + M3 |
| 9 | Idle and boot | P1, P2, B1–B4 | M6, M8 |

## 3. The items

### C1: Bluetooth drops ABNT2's `/` and `?` [code, checked]

- **Where:** `main/ble_kbd.c:51`. The key array declares `LOGICAL_MAXIMUM 0x65` and `USAGE_MAXIMUM 0x65`
  (`0x25, 0x65` … `0x29, 0x65`). USB's `TUD_HID_REPORT_DESC_KEYBOARD` declares 255.
- **Now:**
  - `keymap_abnt2.c:73` types `/` and `?` with `HID_KEY_INTL1` (`0x87`), which lies outside the declared range.
  - Hosts treat an out-of-range array value as no key. Over Bluetooth on ABNT2, both characters are lost, or typed
    as nothing.
  - I checked every keycode any layout emits: `INTL1` on ABNT2 is the only one above `0x65`.
- **Fix:** `0x26, 0xFF, 0x00` for the logical maximum and `0x2A, 0xFF, 0x00` for the usage maximum. Bonded hosts
  cache the report map, so after flashing, forget and re-pair the computer (the HID descriptor changed).
- **Test off-device:** a host test in `test_keymap.c` that every key any layout emits is ≤ a `HID_KEYCODE_MAX` in a
  core header. `ble_kbd.c` and the test then share the limit, so the two cannot drift apart again.
- **On the device:** bring-up build (types over Bluetooth), layout ABNT2. The person dictates a sentence that
  contains a slash ("and/or") or a question. Check the typed text, on macOS and on Windows.

### R1: Four files' statics to PSRAM (12.0 KB) [built]

- **Where:** `main/linker.lf` moves only `ui`. Still internal:

  | Static | Where | Bytes |
  |---|---|---|
  | `s_pcm`, the tone table | `beeper.c:63` | 5,760 (the largest internal static in the image) |
  | `post_save`'s `body` | `provisioning.c:1110` | 2,300 |
  | `post_save`'s `cfg` | `provisioning.c:1111` | 716 |
  | `s_stored` | `provisioning.c:724` | 716 |
  | `s_aps` | `provisioning.c:567` | 700 |
  | `config_update`'s `cfg` | `config_store.c:228` | 716 |
  | `s_cfg` | `app_sm.c:37` | 716 |
- **Fix:** under the existing entry:

  ```
  [mapping:ui]
  archive: libmain.a
  entries:
      if SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY = y:
          ui (extram_bss)
          beeper (extram_bss)
          provisioning (extram_bss)
          config_store (extram_bss)
          app_sm (extram_bss)
  ```

  It is built in `build-perf-opus-capture/variant-x.diff` (the first three files). Update the comment at the top of
  `linker.lf`, which also overstates what it moves (R2).
- **Why it's safe** [code]:
  - No ISR touches any of these.
  - Their spinlocks are initialised, so they are `.data` and stay internal.
  - `s_pcm` is only `memcpy`d by `i2s_channel_write`.
  - NVS writes from a PSRAM source go through a bounce buffer (`esp_flash_api.c:1130-1152`). The UI worker already
    saves from a PSRAM config today.
  - Keep internal: `board.c`'s `s_rx_done_at` (written in the I2S ISR) and `audio_capture.c`'s `s_chunk`/`s_kept`.
- **Gain:** DIRAM `.bss` 24,056 → 12,792 B for three files [built]; `app_sm` adds 716 B.
- **Test off-device:** `make test`; `size-files` shows 0 DIRAM `.bss` for these objects.
- **On the device (M2):**
  - Expect `boot complete, free heap` about 12 KB higher.
  - The three tones sound the same. The error tone is produced when PWR is tapped with nothing to undo; the person
    does that, never `pwr` over serial.
  - Unlock the LAN page and save it unchanged once.
  - **Fail:** a panic on Save, or a tone that sounds different.

### R2: `HaloItem` statics are `.data`, so `linker.lf` can't move them (4.6 KB) [built]

- **Where:** `ui_record.h:255`, `ui_settings.h:172,214,304,341,379`, `ui_setup.h:19`, `ui_off.h:34`.
- **Now:**
  - `HaloItem` has default member initialisers (`scale = 1`, `alpha = 1`, …). That makes a plain static
    constant-initialised, so it lands in `.data`.
  - `extram_bss` moves only `.bss`. `ui.cpp` keeps 4,674 B of `.dram0.data` internal: `rc_st` 416, `ab_value` 416,
    `ab_label` 312 and 27 single items of 104 B [static].
- **Fix:** `struct Item : HaloItem { Item() {} };` in `ui.cpp`, and declare those statics as `Item`. The
  non-constexpr constructor makes the initialisation dynamic, so they land in `.bss`, and with it in PSRAM. That is
  the path `dp_opt`, `so_slider` and `rc_title` already take.
  - The diff is in `build-perf-opus-screens/proposed/ui-changes.diff`, together with U1.
  - Gemini's alternative, one `UiItems` struct placement-new'd in PSRAM, works too but touches more lines.
- **Gain:** `ui.cpp` `.data` 4,674 → 98 B; `.ext_ram.bss` +4,576 B [built].
- **On the device:**
  - M5 `shot` of every screen in demo mode, on both builds: the images must be identical.
  - M2: about +4.5 KB.

### R3: Drawing code VocaKey never or rarely runs is in IRAM (12.1 KB) [built]

- **Where:**
  - `Halo.h:38` defines `HALO_HOT` as `IRAM_ATTR noinline`, on every primitive in `halo_draw.cpp`.
  - `halo_item_draw` references every item kind, so the linker keeps them all.
  - VocaKey never calls `halo_image`, `halo_arc` or `halo_mask`. It calls `halo_ring` only for the PWR-hold
    countdown and `halo_rect` only for the setup QR code [code].
- **Cost:** ring 5,335 + image 3,018 + arc 2,895 + mask 496 + rect 272 + literals = **12,112 B** of IRAM [static].
  On the S3, IRAM displaces the heap byte for byte.
- **Fix:** a Halo patch, `build-perf-opus-screens/proposed/0007-cold-draw-in-flash.patch` (it applies after
  0001–0006), drops `HALO_HOT` from those five functions.
  - The hot primitives stay in IRAM: `halo_rrect`, `halo_circle`, `halo_text`, `mask_*`, `halo_clip_rrect`.
  - So do the ISRs (`kick`, `dma_isr`, `te_isr`, `tp_isr`, `trace_put`).
- **Risk:** none at run time.
  - IRAM doesn't help drawing during flash writes: the other core is parked anyway.
  - `halo_edge` already lives in flash.
  - The countdown ring is cached after its first frame.
- **On the device:**
  1. M2: about +12 KB.
  2. With `demo=1` confirmed, `tools/halo.py do "pwr long" "wait 2" "pwr edge"`. Per `tools/video/README.md`, these
     two only put up and take down the countdown and type nothing; plain `pwr` stays forbidden.
  3. **Fail:** the ring stutters, or the M5 fps line shows missed frames.
- **Further, measure first:** moving the remaining 14 KB of hot drawing to flash. See X2.

### R4: The SPI master driver's ISR path is in IRAM; Halo uses the driver only at boot (~9.2 KB) [built]

- **Where:** IDF defaults `CONFIG_SPI_MASTER_ISR_IN_IRAM=y` and `CONFIG_SPI_SLAVE_ISR_IN_IRAM=y`.
- **Now:**
  - Halo calls the IDF SPI driver only in `hd_begin`, with polling transfers, then takes the bus for good
    (`spi_device_acquire_bus(…, portMAX_DELAY)`).
  - From then on it drives SPI2 and GDMA from its own IRAM code and its own DMA interrupt
    (`halo_display.cpp:404-541`).
  - Nothing else uses GP-SPI; the flash is on SPI0/1.
  - `spi_hal_iram` stays in IRAM while either option is on, so both must go.
- **Cost:** `esp_driver_spi` 4,606 + `hal_gpspi` 3,393 + small parts of `hw_support`/`hal_dma`/`driver_dma` ≈ 9.2 KB
  [built].
- **Fix:**

  ```
  # The GP-SPI master driver runs only at start-up, with polling transfers, for the display; after that Halo owns
  # SPI2 and its own interrupt (components/halo). Turn back on if an SPI peripheral (an SD card) is ever added.
  CONFIG_SPI_MASTER_ISR_IN_IRAM=n
  CONFIG_SPI_SLAVE_ISR_IN_IRAM=n
  ```

  These lines are in `build-perf-opus-screens/proposed/sdkconfig.diff`.
- **On the device:**
  1. Cold boot: the panel lights and the log says `display: CO5300 ok`.
  2. In demo mode, run the M5 animations.
  3. The person dictates while a LAN-page Save runs.
  4. **Fail:** a black panel, a panic, or `sys` stalls rising faster than on the baseline.

### R5: The MXIC octal-flash driver is linked into a QIO board (3.6 KB) [built]

- **Where and fix:** add `CONFIG_SPI_FLASH_SUPPORT_MXIC_OPI_CHIP=n`, with a comment saying the board has a quad
  W25Q128.
  - It removes `spi_flash_chip_mxic_opi` and `spi_flash_oct_flash_init`: 2,025 B of IRAM and 1,622 B of DRAM
    [built].
  - Keep the other quad-vendor drivers (about 1.3 KB). A board revision could substitute the flash chip, and GD parts
    need their own QE-bit handling.
- **On the device:** the boot log shows `detected chip: winbond`, and an NVS save works.

### R6: The FreeRTOS timer task runs, though nothing uses it (~2.7 KB) [static]

- **Where:** `CONFIG_FREERTOS_USE_TIMERS=y`, the IDF default.
  - Only `xTimerCreateTimerTask` and `prvTimerTask` are in the ELF; every `xTimer*` API is discarded at link time.
  - NimBLE (`BT_NIMBLE_USE_ESP_TIMER=y`), Wi-Fi and the app all use `esp_timer` [static].
- **Fix:** `CONFIG_FREERTOS_USE_TIMERS=n`. A future `xTimerCreate` then fails to link rather than misbehaving.
- **Gain:** the task's 2,048 B stack, its TCB, and 312 B of `.bss`.
- **On the device:**
  - `Tmr Svc` is gone from `sys`.
  - The BLE pairing window still closes after 3 minutes.
  - Wi-Fi still reconnects.

### R7: TinyUSB's CDC buffers are sized for a data link, not a log console (1.3 KB) [static]

- **Fix:** `CONFIG_TINYUSB_CDC_EP_BUFSIZE=64` and `CONFIG_TINYUSB_CDC_RX_BUFSIZE=64`; keep TX at 512.
  - Full-speed bulk packets are 64 B, and the shipping build never reads console input.
  - This saves 896 B of DMA-capable RAM and 448 B of `.bss`.
- **On the device** (shipping build): the CDC console still shows the boot and dictation logs without gaps.

### S1: Five app task stacks to PSRAM (16.9 KB) [code, built]

- **Tasks:**

  | Task | Where | Stack (B) |
  |---|---|---|
  | `hid_type` | `hid_kbd.c:221,238` | 4,096 |
  | `button` | `hw_button.c:169` | 3,584 |
  | `orient` | `orient.c:215` | 3,072 |
  | `diag` | `diagnostics.c:77` | 3,072 |
  | `beeper` | `beeper.c:223` | 3,072 |
- **The rule:** a task with its stack in PSRAM must never start a flash operation.
  - `spi_flash` asserts `esp_task_stack_is_sane_cache_disabled()` (`cache_utils.c:125`).
  - While another task writes flash, the other core is parked in an IPC task with an internal stack. So a PSRAM-stack
    task never runs with the cache off unless it writes flash itself, and then it fails at once and loudly.
  - `CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM=y` is already set.
- **Traced:** none of the five reaches NVS, `esp_partition` or `spi_flash` [code].
  - `hid_type` calls TinyUSB, NimBLE notify and `ble_store_util_count` (a RAM copy).
  - `button` calls GPIO, the PWR atomic, `beeper_play` and `app_sm_post`.
  - `orient` calls I²C and `ui_set_flip`.
  - `diag` reads heap figures and logs.
  - `beeper` writes I²S and I²C.
- **Must stay internal:** `app_sm`, the `ui` worker (NVS) and the NimBLE host (bond writes).
- **Fix:** a helper that keeps the TCB internal and falls back to an internal stack if PSRAM is short. It is built in
  `build-perf-opus-typing/variant-cfg.diff` (`main/psram_task.h`). `xTaskCreatePinnedToCoreWithCaps(…,
  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)` works too. Put a "never write NVS from this task" comment at each site.
- **On the device:**
  1. M2: expect about +16.9 KB internal, and a largest block no smaller.
  2. Run M7.
  3. M4 on the shipping build: the time per typed character must not change.

### S2: Halo's frame and touch stacks to PSRAM (9.2 KB) [code, linked]

- **Where:** `halo_frame.cpp:803` (`halo_frames`, 6,144 B; 3,980 B were free at its high-water mark [measured]) and
  `halo_touch.cpp:457` (3,072 B).
- **Traced:** neither does flash I/O [code].
  - The frame task's callees: update, draw, `beeper_play` (a queue), `app_sm_post` (a queue), `hd_*` (SPI2), `LOG`,
    `esp_app_get_description` (memory-mapped) and `heap_caps_malloc`. NVS is on the `ui` worker.
  - The touch task does I²C and logging only.
  - The notifying ISRs touch only TCBs, which stay internal.
- **Fix:** `build-perf-opus-screens/proposed/0008-task-stacks-in-psram.patch`, with an internal fallback. It adds the
  same rule as S1: never write NVS from `update()`, `draw()` or the touch task.
- **On the device:**
  - M2: about +9 KB.
  - M5: frame ms within 5% of the baseline; the stack's working set stays in the 32 KB data cache [estimate].
  - Run M7 with demo-mode animations running.
- **Not with this:** Gemini's suggestion to shrink `halo_frames` to 4 KB. Moving it saves more, and keeps the headroom.

### S3: The upload task's 8 KB stack, at the dictation's low point [built]

- **Where:** `stt_client.c:295` allocates `net_stt` per dictation from internal heap, and `:69-73` deletes it.
- **Cost:** it is two thirds of the 51 → 39 KB dip [measured], and needs an 8 KB contiguous block when the largest
  block is 31 KB.
- **Fix:** built in `variant-x.diff`: `xTaskCreatePinnedToCoreWithCaps(…SPIRAM…)` plus `vTaskDeleteWithCaps`.
  - `stt_task` does no flash operation: the certificate bundle is read through the cache mapping.
  - AES and SHA DMA accept PSRAM buffers.
- **The open question is speed.** mbedTLS bignum work runs on this stack, so a PSRAM stack could slow the handshake.
  The two Opus reviewers disagreed on whether it matters.
- **On the device:** M3, 5 dictations.
  - **Pass:** `connect` within +5% of the baseline, and the lowest-ever heap about 8 KB higher.
  - **Fail:** more than 10% slower. Keep the stack internal.
  - Combining this with a persistent upload task (L3) is cleaner than creating and deleting it each time.

### S4: Stacks well above their measured high-water marks [measured]

- **Measured free bytes at the high-water mark** (`DSP_REPORT.md` §9):

  | Task | Stack (B) | Free (B) | Used (B) |
  |---|---|---|---|
  | `audio_cap` | 4,096 | 2,936 | 1,160 |
  | `beeper` | 3,072 | 2,296 | 776 |
  | `app_sm` | 5,120 | 3,328 | 1,792 |
- **Propose:**
  - `audio_cap` 4,096 → 3,072. It stays internal: it is the 5 ms real-time loop.
  - `app_sm` 5,120 → 4,096, after measuring setup mode, which this table doesn't cover.
  - `beeper`: it goes to PSRAM in S1, so leave its size.
  - `httpd`'s 8 KB (`provisioning.c:1309`): its large locals moved to static long ago, and `send_cfg_field` holds
    about 1 KB. Measure after an unlock, a Save and a `/scan`; if it peaks under 4 KB, set 6,144.
- **On the device:**
  1. M2 after a dictation, an error tone, a LAN Save and a scan.
  2. **Fail:** any task below 512 B free.
  3. Leave `ui` (8 KB) until it has been measured across Bluetooth on/off and Forget.

### O1: The whole firmware is built at IDF's debug level, `-Og` [built]

- **Where:** `sdkconfig.defaults` sets no level, so `CONFIG_COMPILER_OPTIMIZATION_DEBUG=y`.
  - Halo (`-Os`), `ui.cpp` and `cleanup.c` (`-O2`) and mbedTLS (PERF) set their own.
  - Everything else is `-Og`, including about 90 KB of IRAM code built from source.
- **Measured** (`build-perf-opus-typing/variant-os.diff`, this one line only):

  | | `-Og` | `-Os` | Change |
  |---|---|---|---|
  | `.iram0.text` | 114,304 | 104,320 | −9,984 |
  | Heap start | 0x3fcae030 | 0x3fcab610 | **+10,784 B internal heap** |
  | Flash code | 1,343,338 | 1,239,432 | −103,906 |
  | Image | 2,084,160 | 1,957,152 | **−127,008** |

  Gemini estimated 12–19 KB. The build says 10.8 KB.
- **Fix:** `CONFIG_COMPILER_OPTIMIZATION_SIZE=y`, with a comment. Update the comments in `main/CMakeLists.txt` and
  `components/core/CMakeLists.txt` that assume `-Og`.
- **Risk:** medium, until the A/B.
  - A higher level can expose latent undefined behaviour or timing assumptions.
  - Backtraces lose some locals.
  - `CONFIG_FREERTOS_TASK_FUNCTION_WRAPPER` goes off; that only matters for a task that returns, and none does.
- **Test off-device:**
  - `make -C test/host clean && make -C test/host test CFLAGS='-std=c11 -Wall -Wextra -Werror -Os -g
    -I../../components/core/include -I.'`
  - `make test-linux`
  - the CI build
- **On the device:** the full A/B, M2 through M6.
  - Time to Ready, `sys` at Ready and after 30 s, and three M3 dictations (levelling, TLS connect, release →
    transcript).
  - The `diag` line `ui N/5s` stays about 300.
  - **Fail:** a panic, a watchdog, fewer `ui` beats, or a slower TLS connect beyond noise.

### W1: Wi-Fi keeps 32 static DMA buffers in internal RAM [docs, needs-device]

- **Where:** the resolved config has `ESP_WIFI_STATIC_RX_BUFFER_NUM=16`, `STATIC_TX_BUFFER=y`,
  `STATIC_TX_BUFFER_NUM=16` and `RX_BA_WIN=16`, allocated by `esp_wifi_init()` (`net_wifi.c:73`).
  - `SPIRAM_TRY_ALLOCATE_WIFI_LWIP` raised static RX from 10 to 16, and forces static TX: dynamic TX `depends on
    !SPIRAM_TRY_ALLOCATE_WIFI_LWIP` (`components/esp_wifi/Kconfig`) [checked].
  - Each buffer is about 1.6 KB.
  - Espressif's tuning tables for the S3 with PSRAM imply they are internal.
  - `docs/hardware.md` says "Wi-Fi and lwIP buffers in PSRAM". That holds for the dynamic buffers and lwIP, not
    necessarily for these.
- **Measure first.** Log internal free immediately before and after `esp_wifi_init()` on a bring-up build. If the
  drop is under 20 KB, these buffers are in PSRAM on this chip: drop W1 and fix nothing.
- **Fix (TX):** `CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=8`, about 12.8 KB.
  - `TX_BA_WIN` is 6, and frames beyond the static buffers queue in the 32-entry PSRAM cache-TX queue.
  - Espressif's own S3 profiles use 6–8.
- **RX is less clear.** The Kconfig help says that with PSRAM, `RX_BA_WIN` "should be 16" at minimum, and that
  static RX should be at least `RX_BA_WIN` [docs, checked].
  - Gemini's 8/8 with `RX_BA_WIN=6` breaks the first rule.
  - Opus's 8 RX with BA 16 bends the second.
  - Change RX only as a separate step, with the M3 upload test and the setup hotspot test, and only if the TX step
    was clean.
- **On the device:**
  1. M2: about 12.8 KB more internal and DMA-capable memory.
  2. M3: KB/s within 10%.
  3. Load the LAN page.
  4. Run the setup hotspot and load the captive page from a phone.
  5. **Fail:** `wifi:… alloc fail`, disconnects, or slower uploads.

### L1: Level the clip while the request connects [measured, built]

- **Where:** `app_sm.c:270-279` calls `audio_clip_level()` and only then `stt_start()`.
- **Now:**
  - Levelling runs on core 1 at the same priority as the screen's animation. It measured 65 ms and 137 ms on 5 s
    clips, 2–5× its standalone speed [measured].
  - Only then does `net_stt` start DNS, TCP and TLS on core 0.
  - The connection, the headers and the multipart preamble don't read the audio, and levelling never changes the
    length.
- **Fix:** built in `build-perf-opus-capture/variant-x.diff`.
  - Call `stt_start()` first, then `audio_clip_level()`, then a new `stt_body_ready()`.
  - `stt_task` writes the preamble, then waits on a binary semaphore (checking `s_abort` every 100 ms) before it
    writes the WAV.
  - `stt_start` clears a stale give.
  - `CONFIG_VOCAKEY_AUDIO_LEVEL=n` must give the semaphore too.
- **Gain:** the whole level stage leaves the critical path whenever connecting takes longer: always with a full
  handshake, mostly with L3. That is 65–140 ms per 5 s clip, and up to about 1.3 s on long clips.
- **Risk:**
  - The uploaded bytes are identical.
  - A connect failure while levelling still runs is handled afterwards, on the same `sm` task.
  - **Tooling:** `scripts/audio-tap` wraps `stt_start` to copy the clip. Move it to `stt_body_ready`, or it captures
    the clip before levelling.
- **On the device:** M3.
  - `waited for levelling` should be about 0 ms, and release → transcript should fall by the `levelled in` time.
  - A too-short tap still says "Too short".
  - **Fail:** "Transcribing…" sticks.
- This also does most of what the other proposals for the release slowdown were after: raising the level stage's
  priority (`DSP_REPORT.md` §9), and the spin-wait question (X3).

### L2: The upload is capped at 5,760 bytes per round trip [code, estimate]

- **Where:** `CONFIG_LWIP_TCP_SND_BUF_DEFAULT=5760`, the IDF default (4 × MSS). `send()` blocks once that much is
  unacknowledged, so throughput ≤ 5,760 B / RTT.

  | RTT | Cap | 5 s clip (160 KB) | 30 s (960 KB) | 120 s (3.84 MB) |
  |---|---|---|---|---|
  | 10 ms | 576 KB/s | 0.28 s | 1.7 s | 6.7 s |
  | 20 ms | 288 KB/s | 0.56 s | 3.3 s | 13.3 s |
  | 40 ms | 144 KB/s | 1.1 s | 6.7 s | 26.7 s |

  - A LAN server (RTT 2–5 ms), which is what `DSP_REPORT.md` measured against, barely notices.
  - At 80 ms a 120 s clip nears `STT_TIMEOUT_MS` (60 s).
- **Fix:** `CONFIG_LWIP_TCP_SND_BUF_DEFAULT=32768`, as in all four of Espressif's S3+PSRAM profiles.
  - lwIP allocates with `heap_caps_malloc_prefer(SPIRAM…)` (`lwipopts.h:1743-1745`), so the extra queue costs PSRAM
    only.
  - Gemini also raises `MBEDTLS_SSL_OUT_CONTENT_LEN` and `CHUNK` to 8 KB. That halves the TLS record count, but leave
    it out until L2 alone has been measured.
- **Verify the cost first:** M3's `KB/s` against `ping api.openai.com` from a laptop on the same Wi-Fi. If KB/s ≈
  5.76 / RTT in seconds, the window is the limit.
- **On the device:** M3, 5 × 10 s and 2 × 30 s dictations per build.
  - **Pass:** KB/s more than doubles.
  - If nothing changes, the link or the server is the limit; that measurement is also what `DSP_REPORT.md`'s FLAC
    item waits for.
  - **Fail:** `internal min` drops by more than 1 KB.

### L3: Every dictation pays a full TLS handshake (~1.33 s) [measured, code]

- **Where:** `stt_client.c:121-135` creates a client per request, and `:246-249` closes and cleans it up.
  - `CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS` is unset [checked]; `MBEDTLS_CLIENT_SSL_SESSION_TICKETS` is on.
  - `esp_http_client` already supports `save_client_session` (`esp_http_client.c:963`) [checked].
- **Fix (Opus): session resumption.**
  - Set `CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS=y`.
  - Keep one `esp_http_client` handle across dictations, with `save_client_session = true`.
  - Recreate it whenever the URL, key or "Accept any certificate" changes; key it with a hash of those.
  - Delete the `Authorization` header after each request.
  - `close`, not `cleanup`, between dictations.
  - A resumed TLS 1.2 handshake is one round trip, with no ECDHE and no certificate verification.
- **IDF 6.1.1 hazard:** a failed session save leaves `cfg.client_session` dangling (`transport_ssl.c:670-690`), so
  recreate the handle after any failure.
- **Alternative (Gemini): HTTP keep-alive** with an idle TTL of about 45 s. It also saves DNS and TCP, but only for
  dictations within the TTL, and it needs a stale-socket retry that must never double-post. Resumption covers longer
  gaps with less code.
- **Further idea (Ot): open the connection at the press** (`ACT_REC_START`), so the handshake overlaps the speaking.
  It hides the first dictation's handshake too. It needs a reconnect fallback for long recordings, and taps that end
  "Too short" waste a handshake.
- **Gain:** about 1.1 s off each later dictation while the server's ticket is valid [estimate]. Whether
  api.openai.com, which is fronted by Cloudflare, resumes TLS 1.2 sessions is **not verified**.
- **Cost:** about 3 KB of internal heap stays allocated between dictations (the handle's two 1 KB buffers and its
  structs). `CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT` gets that to about 0.5 KB.
- **On the device:** M3 with six dictations a minute apart.
  - **Pass:** the first `connect` takes about 1.3 s and the rest 0.1–0.3 s.
  - Change the endpoint: the next dictation must do a full handshake.
  - **Fail:** an esp-tls error, or every connect still takes about 1.3 s, in which case the server doesn't resume.

### L4: Modem sleep holds the answer until the next beacon [docs]

- **Where:** nothing calls `esp_wifi_set_ps`, so `WIFI_PS_MIN_MODEM` applies.
  - The station stays awake 50 ms after the last packet, then sleeps until the next DTIM beacon.
  - The transcript arrives more than 50 ms after the body, so it waits on average half a DTIM: 51–154 ms at DTIM
    1–3.
  - With RTT > 50 ms, the upload's ACKs wait too.
- **Fix:** `esp_wifi_set_ps(WIFI_PS_NONE)` when `stt_task` starts the request, and back to `WIFI_PS_MIN_MODEM` in
  `finish()`, which every exit path reaches. With Bluetooth on, Wi-Fi still yields its coexistence slots.
- **Not this:** Gemini's `WIFI_PS_MAX_MODEM` at idle works against this item (section 4, "Corrected or dropped").
  Opus expects only about 1–2 mA from it.
  - **Since PR #31** it is used all the same, but only while the chip may sleep (dark, Battery saver on), where no
    answer is being waited for: an upload sets `WIFI_PS_NONE` as here, and wins (`net_wifi.c` owns the mode).
- **On the device:** M3 with 10 dictations.
  - Compare the median and spread of `answer`.
  - **Fail:** Bluetooth warnings after the answer.

### L5: mbedTLS fixed-point ECC tables [docs]

- **Where:** `# CONFIG_MBEDTLS_ECP_FIXED_POINT_OPTIM is not set` [checked].
- **What it does:** per its Kconfig help, it speeds up fixed-point multiplication 3–4× "using pre-computed tables in
  the flash memory", costing about 29 KB of flash with every curve enabled. It costs no RAM.
- **What it would save:**
  - It speeds up each full handshake's ECDHE key generation, and the generator half of ECDSA verification.
  - The S3 has no ECC accelerator.
  - That is 100–300 ms per full handshake [estimate]. It matters most if L3 doesn't resume.
- **On the device:** M3's `connect` on full handshakes, 5 per build.

### L6: The clean-up's limiter and percentiles, bit-exact [host]

- **Where:**
  - `cleanup.c:231-261`: one sample over the ceiling sends the whole clip through the look-ahead queue, about 100
    instructions per sample.
  - `:149-158` sorts the frame levels with `qsort` twice.
- **Now:** on the board, a 5 s clip takes 137 ms with the limiter and 65 ms without [measured]. 9 of the 24 real
  dictations engage it [host].
- **Fix:** `build-perf-opus-capture/bench/cleanup_fast.c`.
  1. While `current` sits at a fixed point of its release recursion and nothing in the look-ahead exceeds the limit,
     write `to_pcm(pcm*gain*current)`, which is exactly what the slow path writes.
     - The recursion's fixed point is 1 − 2⁻²⁴, not 1.0f, so a "skip while current == 1" shortcut would never fire
       after the first limiting event.
  2. Quickselect for P95 and P10 instead of two sorts.
  - Gemini's version (`build-perf-neon-capture/bench_cleanup2.c`) skips whole 20 ms frames by their peak; it is also
    bit-exact.
- **Gain:**
  - Host: limited clips −43% (3,944 → 2,260 µs), the 120 s clip 23.5 → 10.8 ms [host].
  - Board: a limited 5 s clip should drop from 137 to about 65–75 ms [estimate].
  - Flash: +265 B.
- **Test off-device:** run the harness's equivalence check.
  - Output and report are byte-identical across all 24 real clips, +6 and +12 dB copies, 30 cut lengths each, and a
    120 s concatenation; percentiles agree with `qsort` on 20,000 random cases.
  - Add a golden-checksum limiter test to `test_cleanup.c`.
  - Run `make test` and `make test-linux`.
- **On the device:** compare `levelled in N ms … limiter on M samples` per second of audio, over 10 dictations
  including plosives.
- After L1 this time is hidden behind the connection, but it is back on the critical path once L3 makes the
  connection short.

### L7: High-pass and frame energies while recording, bit-exact [host]

- **Where:** pass 1 (`cleanup.c:108-134`: high-pass, frame energies, peak) is 59% of the release-time CPU, and reads
  and writes the whole clip in PSRAM.
- **Fix:** a streaming API in `core/cleanup`, prototyped in `build-perf-opus-capture/bench/stream.c`.
  - `begin` runs at `audio_record_begin`.
  - `feed(s_kept, n)` runs in the capture task, in internal RAM, before the `memcpy` to PSRAM.
  - `finish(pcm, n_after_cut)` runs at release.
  - The biquad is causal, so `audio_record_cut()` trimming the tail changes nothing earlier.
- **Gain:**
  - Host: release work −87%.
  - Board: 65–137 ms → about 10–20 ms [estimate], for about +0.3% of core 1 while recording.
- **Risk:**
  - Pass 1 now also runs on clips that end "Too short".
  - `scripts/audio-tap`'s raw copy (it wraps `cleanup_run`) needs its own hook.
- **Test off-device:** a host test that feeds chunks of 1, 77, 80 and 320 samples, with cuts of 0–2,000 samples, and
  compares the result byte for byte with `cleanup_run()`.
- **On the device:**
  - `levelled in` per second of audio.
  - `diag` `audio` stays about 1000 per 5 s.
  - No I²S drops.

### T1: USB typing paced by the endpoint, not a 6 ms sleep [code, built]

- **Where:** `hid_kbd.c:293-307` (`send_frame`) and `Kconfig.projbuild:35-42` (`VOCAKEY_KEY_INTERVAL_MS`, 6).
- **Now:**
  - Each report already waits for `tud_hid_ready()`, which is true once the host has taken the previous one.
  - Then the task also sleeps 6 ms.
  - Hosts schedule `bInterval=5` at 4 ms (a power of two), so reports go out at alternating 4/8 ms gaps, and every
    third poll is wasted.
- **Cost:** 12 ms per character, two reports each.

  | Transcript | Now |
  |---|---|
  | English, 537 characters | 6.4 s |
  | Portuguese on ABNT2 | 5.5 s |
  | Undo of 537 characters | 6.4 s |

  That is often longer than the handshake and upload together [estimate from the frame counts in
  `build-perf-opus-typing/bench/`].
- **Fix:** built in `variant-cfg.diff`.
  - `KEY_MS` becomes a floor from the previous send: wait until `last + KEY_MS`, then `usb_send`.
  - Kconfig default 4, with help text "minimum time between two reports; each already waits for the host to take the
    one before".
  - Optionally, a `tud_hid_report_complete_cb` notification instead of polling readiness every 1 ms.
- **Gain:** −33% on hosts that poll every 4 ms (6.4 → 4.3 s), and −17% on a host that honours 5 ms.
- **Risk:** low.
  - The host never sees a gap shorter than the 4 ms it already sees on every other report today.
  - It is still one writer, gated on ready.
  - Setting the interval back to 6 restores today's timing exactly.
- **On the device:** M4 on the shipping build, three times per host OS and layout.
  - Expect about 12 → 8 ms per character.
  - **Fail:** any lost or doubled character.
- **Further (Gemini):** `bInterval` 5 → 1 and `KEY_MS` 2 would give about 3×. It changes what the host sees, so try
  it only after T1, as a separate A/B across hosts, remote-desktop clients included.

### T2: Bluetooth typing paced by the connection interval [estimate, needs-device]

- **Where:** `hid_kbd.c:55` (`BLE_KEY_MS 12`), and `ble_kbd.c:220-308`, which has no `CONN_UPDATE` case. The interval
  is never read or logged.
- **Cost:** 24 ms per character. 537 characters take 12.9 s, and Undo takes as long.
- **Step 1, measure:**
  - Log the interval, latency and timeout at `CONNECT` and `CONN_UPDATE` (`ble_gap_conn_find`).
  - On the bring-up build, dictate the M4 paragraph three times per host OS.
  - Record the interval, the typing time, and any `link congested`.
- **Step 2, pace at half an interval:** one press and its release per connection event, clamped to 2–12 ms and never
  slower than today. The sketch is in Opus's typing report, folded here.
  - The `MIN_FREE_MBUFS` gate stays as back-pressure.
  - Optionally, request 7.5–15 ms after encryption, which helps BlueZ hosts that default to 30–50 ms.
- **Gain:** −37% at a 15 ms interval, −69% at 7.5 ms.
- **Not this:** Gemini's flat `BLE_KEY_MS 4`. It relies on several packets per connection event, which hosts don't
  all grant, and a too-fast pace ends in "link congested" aborts. Measure first, as above.
- **On the device:** M4 over Bluetooth.
  - **Fail:** "link congested", lost characters, or a stuck key.

### T3: The release report between different keys [host]

- **Where:** `typeplan.c:10-27` sends an all-zero report after every press.
  - That is needed between identical presses.
  - Between different keys with the same modifier byte, `[a] → [b]` is a rollover that every HID host decodes as
    a-up, b-down.
  - Those releases are 46% of all frames for English, 42% for Portuguese and 45% for Ukrainian [host].
- **Fix:** `typeplan_can_roll(prev, next)`, true when both are single presses with the same modifier byte and
  different nonzero keys.
  - Dead-key sequences always keep their release.
  - `type_out` holds each release back and drops it when the next character allows.
  - The last character, a skipped codepoint and an abort always flush it.
  - Put it behind a Kconfig switch, off by default at first.
- **Gain:** with T1, 537 USB characters 6.4 → 2.3 s; Bluetooth halves as well.
- **Risk:** medium. Real keyboards send exactly these rollovers, but KVMs, remote-desktop clients and "bounce keys"
  accessibility settings are unknowns.
- **Test off-device:** extend `test_typeplan.c` over every layout and a corpus. Assert:
  - no two identical consecutive presses;
  - a release always sits between two presses of the same key;
  - dead keys are intact;
  - every stream ends with a release.
- **On the device:** M4 across hosts and layouts.
  - **Fail:** any character lost, doubled or wrong, or a stuck modifier.

### P1: Bluetooth radio duty at idle [estimate, needs-device]

- **Where:**
  - `ble_kbd.c:183-188` advertises at 30–50 ms with `BLE_HS_FOREVER` whenever no host is connected. That includes a
    USB-only user who never paired, and a paired laptop that is away.
  - After encryption the device never asks for peripheral latency, so a connected-idle link wakes the radio every
    connection event.
- **Fix:**
  - Advertise fast for 30 s after boot, a disconnect or Pair, and throughout the 3-minute pairing window.
  - Otherwise advertise at about 150–210 ms (Apple's recommended set) or up to 1 s, using a one-shot `esp_timer` like
    `s_window_timer`.
  - After encryption, request a 15–30 ms interval, latency 4–10 and a 4–6 s timeout.
  - Peripheral latency delays only host → device traffic (the Caps Lock LED), never keystrokes.
- **Gain:** about 2–4 mA in each state [estimate, ±2×]. It also frees coexistence airtime during uploads.
- **On the device:** M8 with Bluetooth on and unpaired, then Bluetooth off, then the fix.
  - A paired computer must reconnect after waking, and a new one must find "VocaKey Keyboard" within seconds of Pair.
  - **Fail:** reconnects become unreliable.

### P2: The accelerometer is polled when auto-rotation is off [code, built]

- **Where:** `orient.c:107-132` reads 6 bytes over I²C every 200 ms in every mode, and discards the result unless the
  mode is Automatic. The QMI8658 stays awake at 62.5 Hz. Upright is the default.
- **Fix:** built in `variant-cfg.diff`.
  - Wait with `portMAX_DELAY` unless `applied == ORIENT_AUTO`.
  - On a mode change, call `qmi8658_enable_sensors(…, applied == ORIENT_AUTO ? QMI8658_ENABLE_ACCEL : 0)`.
  - After enabling, wait 50 ms, as `orient_start` does.
- **Gain:** −5 wake-ups and −5 I²C transactions per second on the bus that touch and the PMIC share; the sensor's
  current, about 0.1–0.2 mA [estimate].
- **On the device:** demo mode keeps settings away from the orientation task (`ui set rotation` changes only the
  screens' copy), so the person changes Display → Rotation on the device themselves.
  1. Automatic, then turn the board: it flips after about 0.6 s.
  2. Upright: it stays upright, and `orient` CPU in `sys` is 0.
  3. Automatic again: it still flips. This catches a sensor that doesn't come back from power-down.

### P3: With Always On off, the dark screen keeps the panel scanning [code]

- **Where:** `ui_power.h:86-89` sets brightness 0 in `PW_DARK` and never calls `halo_display_on(false)`.
  - Halo's own comment (`halo_display.cpp:248-253`) says brightness 0 and Display Off keep the boosters and the 60 Hz
    scan running, while Sleep In draws about 0.1 mA.
  - TE interrupts (120/s) and 60 frames a second continue.
  - HaloWatch moved its screen-off to Sleep In for this reason.
- **Fix:**
  - On entering `PW_DARK`, call `halo_display_on(false)`; on leaving it, call `halo_display_on(true)`.
  - With the display off, `halo_finger` is suppressed (`halo_ui.cpp:170`), so `power_tick` must wake on
    `halo_touch_samples()` directly and keep swallowing that touch until the finger lifts.
- **Trade-off:** about 120 ms more before the first picture on wake. BOOT still starts a recording at once. This is
  the owner's call, which is why it is not ranked higher.
- **On the device:**
  - M8 in `PW_DARK`, baseline build against the variant. The person switches Always On off and lets the screen go
    dark; demo mode keeps the screen lit, so it can't be used here.
  - Don't use Halo's `power` lab command for this: `tools/video/README.md` forbids it mid-work.
  - Film the wake with a phone.
  - The waking touch must not press the button under it.

### B1: Halo waits 300 ms for a serial port that doesn't exist [code, checked]

- **Where:** `halo_core.cpp:211-213`: `Serial.begin(115200); serial_wait(false); delay(300);`. The shim's `begin` is
  a no-op (`arduino_shim.cpp:70`).
- **Why it costs:** `app_main` blocks in `ui_init()` during the delay, so the first picture, `pmic_init`, Wi-Fi and
  everything after start 300 ms late. The panel and touch keep their own resets (20 + 150 ms in `ht_bus_begin`,
  80 + 120 ms in `hd_begin`).
- **Fix:** `build-perf-opus-screens/proposed/0009-no-serial-wait.patch`.
  - Gemini also guards the `half_go`/`half_done` semaphores behind `cfg.two_cores` (about 160 B); fold that in.
- **On the device:** M6.
  - `halo: started` arrives 300 ms earlier.
  - Five cold boots.
  - **Fail:** a black panel, or touch NOT FOUND.

### B2: Every Wi-Fi join waits 2 × 500 ms for ARP replies [code]

- **Where:** `CONFIG_LWIP_DHCP_DOES_ARP_CHECK=y` [checked].
  - After the DHCP ACK, lwIP sends 2 ARP probes, each with a 500 ms timeout (`acd_dhcp_check.c`), before using the
    address.
  - IDF's own comment: "This process lasts 1 - 2 seconds".
- **Fix:** `CONFIG_LWIP_DHCP_DOES_NOT_CHECK_OFFERED_IP=y`.
  - Optionally `CONFIG_LWIP_DHCP_RESTORE_LAST_IP=y`.
  - Optionally save the last channel and pass it in `sta.channel`.
- **Trade-off:** an address conflict is no longer detected, and no DHCP DECLINE is sent. Routers usually probe before
  offering. This is a robustness call for the owner.
- **On the device:** M6, the gap between `wifi:connected` and `got ip` (keep those lines private).
  - Expect about 1 s less, and time to Ready about 10% shorter.

### B3: The 8 MB PSRAM is memory-tested on every boot [docs]

- **Where:** `CONFIG_SPIRAM_MEMTEST=y`. IDF: "approximately 1 second per 4 MB" (`performance/speed.rst`). The Opus
  reviewer's own estimate for octal PSRAM at 80 MHz is about 0.3 s.
- **Fix:** `CONFIG_SPIRAM_MEMTEST=n`.
- **Trade-off:** a defective PSRAM would no longer abort at boot, but would fail later. That is the owner's call.
- **Verify the cost first:** M6, the gap from the `esp_psram` lines to `SPI SRAM memory test OK`. If it is under
  200 ms, drop B3.

### B4: Two smaller waits on the boot path [estimate, code]

- **Beeper:**
  - `render()` (`beeper.c:100-126`) computes about 5,200 double-precision `sin`/`cos` calls in software at boot, on
    the main task, before the button, Bluetooth and USB start. That is about 35–140 ms [estimate].
  - Generate the three tones offline as `static const int16_t` tables, as `portal_page.py` does for the page, with a
    host test comparing them to `render()`.
  - That also drops R1's largest static: 4.3 KB of flash instead of 5.8 KB of RAM.
- **Orientation:**
  - `orient_start()` probes, resets and configures the QMI8658 synchronously, about 80 ms with `vTaskDelay(30)` and
    `(50)`.
  - Move it into `orient_task`, and leave the sensor powered down unless the mode is Automatic (P2).
- **On the device:** M6 timestamps of `beep: speaker up` and `boot complete`.

### U1: The IRAM wave rasteriser calls flash helpers about 7,800 times a frame [static, host]

- **Where:** `ui_shape.h` (`shape_row_int`, `shape_row_float`, `pl_blend`, `wave_r`).
  - Halo.h's helpers carry `#pragma GCC optimize("O3","fast-math")`; `ui.cpp` is plain `-O2`. GCC won't inline across
    the mismatch.
  - So the IRAM rasteriser calls `halo_blend`, `halo_span`, `fmaxf` and `fminf` out of line, in flash.
  - `shape_row_int` has 12 call sites and `shape_row_float` 15 [static].
  - A recording frame makes about 7,800 such calls, a busy frame about 2,300 [host].
- **Fix:** local copies in `ui_shape.h`: `sh_blend`, `sh_span` (the same integer bodies) and `sh_max`/`sh_min` (the
  operands are never NaN). In `build-perf-opus-screens/proposed/ui-changes.diff`.
- **Not this:** HaloWatch's pragma around `ui_shape.h` also removes the calls, but moved 23 pixels in 19 of 400 frames
  by up to 2 levels.
- **Gain:** about 0.3–0.8 ms per recording frame [estimate], for +266 B of IRAM. It frees core 1 while recording,
  releasing and transcribing.
- **Test off-device:** 400 frames are byte-identical on the host (`build-perf-opus-screens/host/dump_frames.cpp`).
  Worth keeping as a golden-image test.
- **On the device:** M5 `frame X ms` while listening and transcribing; `shot`s identical.

## 4. Lower value, measure-first, and what didn't hold up

### Flash (F)

The image is 2.08 MB in a 4 MB slot, 51% free, so these are tidying, not needs.

| Item | Saves | Note | Found by |
|---|---|---|---|
| F1. `-Os` | 127 KB | O1 above | Ot Gt Gc |
| F2. Pack `keymap_entry_t` 12 → 6 B (`uint16_t` codepoints; `n` derived from `steps[1]`) | 11 KB | Touches both generators and the hand tables. `test_keymap`'s 13,616 checks cover it | Gt |
| F3. `CONFIG_MBEDTLS_TLS_CLIENT_ONLY=y` | 5.6 KB | No TLS server exists | Gc Oc |
| F4. Unused icon glyphs in `main/ui/assets/halo.conf` | 6.2 KB | Then `tools/ui_assets.sh` | Gs |
| F5. Gate Halo's serial commands, powerlab and trace behind bring-up builds | ~21–27 KB flash, ~2 KB internal | Shipping builds can't receive commands (`halo_serial_in()` returns −1) | Gs |
| F6. IPv6 off, Wi-Fi Enterprise off | ~20 KB and more | IPv6 only if IPv6-only endpoints are out of scope; that is the owner's call | Gc Oc |
| F7. Serve the settings page gzipped | ~12 KB | Needs `portal_page.py` and the CI check to change; Gemini notes it complicates the `class=ap`/`class=lan` prefix | Oc Gc |

### Measure first (X)

| Item | What | Why it waits |
|---|---|---|
| **X1. Heap functions to flash** (`CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH`) | 15.5 KB of IRAM, including R4's SPI part [built] | `objdump` finds IRAM callers of the heap (`wifi_malloc`, `nimble_mem_*`, the coexistence wrappers) that might run during a flash write. That would be a timing-dependent cache panic. Only after a one-hour M7 soak with the radio busy |
| **X2. The rest of `HALO_HOT` to flash** (Gemini: all 26 KB) | About 14 KB more than R3 | The hot band loops would then compete in the 16 KB instruction cache with Wi-Fi, lwIP and mbedTLS on core 0, exactly during an upload's animation. M5 `bench` and the fps line *during an upload*. Keep `shape_row_int` in IRAM in any case |
| **X3. The spin-wait between bands behind the scan** (`halo_frame.cpp:345-351`) | When a frame chases the scan, waits under 2.5 ms are spun at priority 5 on core 1, about 4 ms per 12-band frame (Opus; Gemini estimates 8–12 ms) | It shares the core with the level stage. Opus rates how often it happens low. First read `% behind the scan` around a release (M5, `trace on`/`trace dump`). After L1 the level stage no longer sits on the critical path, so this matters for CPU, not latency. If confirmed: `vTaskDelay(1)` down to about 1.2 ms, then `taskYIELD()` |
| **X4. `HALO_ROWS` 16 → 8** | Halves the two DMA bands: 11.8 KB of DMA-capable RAM | Costs per-band overhead, an estimated +2–4% on full frames. Adopt only if `missed` stays 0 and frame ms rises < 10% |
| **X5. `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` 16384 → 1–2 KB** | Gemini estimates 6–12 KB | It changes where every plain `malloc` in IDF goes. Opus calls the risk unbounded until a heap census (`heap_caps_dump` on bring-up) shows what is actually there |
| **X6. NVS cache in PSRAM** (`CONFIG_NVS_ALLOCATE_CACHE_IN_SPIRAM`) | 1–3 KB [estimate] | Log internal free around `nvs_flash_init()` first |
| **X7. Idle-path trimming** | `worker_task` wakes 200/s for `halo_loop()`; `info_refresh` bumps `info_gen` when nothing changed; `touch_task` wakes 16.7/s idle; the BOOT button is polled at 200 Hz; `update()` recomputes ring trig and `text_fit` every frame (Gemini adds an ASCII fast path for `glyph()`) | The reviewers disagree on size: Gemini estimates 1.5–5% of core 1, Opus about 0.1–0.5%. Core 1 at Ready is 8% in total [measured]. Measure `sys` CPU per task first; worth doing only where it shows. **Done while the screen is dark and no computer is on USB** (Status, "Light sleep while the screen is dark"): there a task that wakes every 5 ms keeps the chip from sleeping at all |
| **X8. `shot` and `bench ring` keep 11.8 KB internal forever** (`halo_frame.cpp:237,630`) | Bring-up only | Fix it before the A/Bs (M2's pitfall): borrow the idle DMA band instead of allocating |
| **X9. Busy-arc partial damage** (`ui_record.h:377-382`) | 12.6× fewer pixels per frame while transcribing and typing, pixel-identical [host] | About 2 s per dictation and not on the latency path |
| **X10. The capture task at idle** | Gemini: sleep `capture_task` when not recording (it wakes 200/s; the UI ignores the level outside recording, `ui_record.h:125`) | Opus: stopping the reads risks the tone gate's and miclock's timing, and I²S is duplex with the beeper; the meter maths alone is 0.1–0.3%. Measure `audio_cap` in `sys` (1.1–1.3% measured) and M8 first. **Done while the screen is dark** (Status, "The dark screen"): the task, I²S and the codec sleep together, and the tone gate and miclock were measured across a wake |
| **X11. Touch controller low-power scan while dimmed** (`ht_touch_low_power`) | About 1–2 mA [estimate] | A light tap might not wake the screen. **Done while the screen is dark** (Status, "The dark screen"), where the first touch only wakes it; dimmed, where a touch presses what it lands on, the chip still scans at full rate |
| **X12. The settings server** | `max_open_sockets = 3` (about 0.7 KB); its stack is S4 | It cannot move to PSRAM: its handlers write NVS |
| **X13. `tonegate_keep`'s 64-bit division per sample** (`tonegate.c:44`) | About 0.4% of core 1 while recording | 32-bit arithmetic when `(n-1)*period_ns < 2³²` is identical. Trivial; add a boundary case to `test_tonegate` |

### Corrected or dropped

- **Bluetooth controller roles** (Gemini F9: scan, master and DTM off for 40–54 KB of flash): **dropped.** With
  `CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY=y`, ESP-IDF skips every per-role `*_funcs_reset()` ("do nothing" branch,
  `bt/controller/esp32c3/bt.c:1357`) [checked]. The flags change nothing in this configuration.
- **Wi-Fi `RX_BA_WIN=6`** (Gemini CAP-01): **dropped.** The Kconfig asks for at least 16 with PSRAM [checked]. W1
  keeps it.
- **`-Os` saving 12–19 KB** (Gemini): **corrected** to the 10.8 KB measured in a build.
- **"8–12 ms of spin per frame"** (Gemini SC-4): **not established.** It happens only while chasing the scan, and
  Opus estimates about 4 ms there. Measure first (X3).
- **Wi-Fi `MAX_MODEM` at idle** (Gemini CAP-10): **not recommended.** Every reply would wait for a later beacon, which
  is the opposite of L4.
- **A flat `BLE_KEY_MS 4`** (Gemini F5): **replaced** by T2's measured, interval-based pacing.
- **`halo_frames` stack 6 → 4 KB** (Gemini SC-3): **superseded** by S2.

### Power: what was tried, measured, and set aside

`main` rests the dark screen as the Status section says: Bluetooth's modem sleep, the audio path asleep and the touch
chip's low-power scan (#18); automatic light sleep while it is quiet, that is dark, with no computer on USB and Battery
saver on (#19); and Wi-Fi at one beacon in three while quiet (#31). At the owner's USB meter (5 V from a charger, the
screen dark, Battery saver on) it draws 0.092 W. These are the other ideas from the two investigations behind #18 and
#19, and from #31's survey of what still wakes the chip, that are not in it.

- [measured] is on this board, [datasheet] a vendor's figure, [estimate] worked out, with its basis.
- A datasheet's mA is at the 3.3 V rail: 1 mA there is 3.3 mW before the converter's losses, against the 92 mW the
  meter reads at the cable.
- "Model" is the survey's simulation of the sleep. It gave the shared grid (the first row under the timers) 2.4–2.7
  points more time asleep; the board measured none.

**The radios.**

| Idea | Number | Why it was set aside |
|---|---|---|
| `WIFI_PS_MAX_MODEM` alone | No change: Wi-Fi woke 11.7 times a second before and after, also after re-associating [measured] | With Bluetooth up the driver follows the coexistence scheme's one-beacon period, not the type. #31 added the switch that makes it count (`CONFIG_ESP_COEX_POWER_MANAGEMENT`; L4's "Not this", `docs/hardware.md`) |
| More than three beacons (one investigation proposed ten) | 4 mW less at 5 and 7 mW less at 10 than at 3 in the full firmware; 23.0, 18.0 and 16.1 mW at 3, 5 and 10 on the floor firmware; no disconnection or beacon timeout in any leg [measured, the power-floor survey #35, `PERF_IMPROVEMENTS_REPORT_NEW.md`]. At 12, about 7.5 mW less than 3 [estimate, from those three]; 6 to 8 mW less than 3 and about 1 mW less than 10 [measured, #38's validation] | **Adopted since, at twelve** (#38, `CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS`). It was set aside because the count must be told to the access point when the device joins, and a second or more between two listens leaves the station's 6 s beacon timeout few chances (about 4.9 at twelve) and may outlast an access point's key exchange. It is told at every association while Battery saver is on, and a network that does not let the device in with it, or keeps losing the link with it, gets three again (`core/listen.h`). Twelve and not ten: ESP-IDF sleeps by the number rounded to the access point's DTIM period, which leaves 12 as it is at a period of 1, 2, 3, 4 or 6 and would make 10 into 12 at 4 or 6, more than was said; and ten beacons are in step with a computer's ARP retries. The cost is in broadcast: a computer or phone that has not reached the device since it came onto the network (one that has keeps its ARP entry, by the device's announcement every minute) finds it less easily while it is quiet [simulated, not measured], until the device is woken, which announces its address (`docs/hardware.md`) |
| Fewer Bluetooth wake-ups | 5.1 a second over an hour, where the Mac's link (15 ms, latency 22) needs 2.9. The excess, 2.2 a second, is the Mac's channel map updates [measured] | Not fixable in firmware: the link layer is a library, and the interval, the latency and the map are the Mac's (Status, "Fewer wake-ups while it sleeps") |
| Bluetooth's early wake | The `bt` lock held 6.9–7.8 points of the time more than Bluetooth had the radio, in every leg [measured]. Its power was not measured | ESP-IDF wakes the chip 7 % of each Bluetooth sleep early when the slow clock is the internal RC: a constant, with no option. Changing it means patching ESP-IDF, or another slow clock (next row) |
| A 32 kHz crystal as Bluetooth's sleep clock | Light sleep 3.3 mA with the main crystal kept on, 230 µA with a 32 kHz crystal, in Espressif's NimBLE power-save example on the S3 [datasheet; its intervals not stated] | Hardware: the board has none, and its pins (GPIO15 and 16) are in use |
| `CONFIG_ESP_PHY_MAC_BB_PD`: the radios' MAC and baseband powered down in the sleep | Not tried. About 5.3 KB of internal RAM for 1–2 mA [estimate, one investigation's; not built] | Internal RAM, the pool this board runs out of first |
| TCP's TIME_WAIT after a dictation | 15.5 and 15.0 naps a second in the minute after an upload, 13.1 and 13.0 three minutes after [measured]. A few milliwatts at most, for two minutes [estimate] | Each fix reaches beyond the quiet: a shorter `CONFIG_LWIP_TCP_MSL` changes every connection's close, an abortive close sends the server a reset. Neither tried (Status, "Fewer wake-ups while it sleeps") |
| lwIP's 1 s timers (ARP, DHCP, IPv6's neighbours) | Not measured. Under half a point of time asleep [estimate, model] | `CONFIG_LWIP_DHCP_COARSE_TIMER_SECS` 1 → 10 removes only DHCP's; IPv6 off removes the neighbours' but is the owner's call (F6). Measure first |

**The ESP32 itself.**

| Idea | Number | Why it was set aside |
|---|---|---|
| The CPU powered down in light sleep (`CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP`, ESP-IDF's default) | 16 KB of internal heap, 137 KB free at Ready instead of 153 [measured], for 0.65 mA of sleep current [datasheet, ESP-IDF's figure] | 16 KB of the scarce pool for about 2 mW (`docs/hardware.md`, "What it costs") |
| A shorter wait before a sleep (`CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP` 3 instead of 8 ticks) | One investigation's prototype slept 76 % with 3; #19 slept 71 % with 8 [measured, in builds that differ in more than this] | Not tried alone. 8 is ESP-IDF's default while its sleep code runs from flash. Moving that code to RAM (`CONFIG_PM_SLP_IRAM_OPT`) costs IRAM, which has 261 bytes left under its ceiling, and the sleep's callback would have to move too (`docs/hardware.md`, end of "The chip asleep while the screen is dark") |
| ESP-IDF's own clock scaling instead of Halo's fixed clock | Built, one dark leg: asleep 73 % either way; awake 13.6 % of the time at 240 MHz, against 11.5 % at 80 [measured] | It bought no sleep, ran the awake time at three times the clock, switched hundreds of times a second, and would change the dimmed screen (`docs/hardware.md`, "The clock stays Halo's") |

**The firmware's timers and polls**, while quiet.

| Idea | Number | Why it was set aside |
|---|---|---|
| One shared 200 ms grid for the quiet's waits, with the battery and the worker's look at the network left unread | Built: 1.7 naps a second fewer, asleep 72.7 % against 73.1 %, 0.1016 W against 0.1001: 0 ± 2 mW [measured]. As shipping builds, 0.122 W against 0.119 | It bought nothing and was the most invasive part of #31 (a Halo patch, six call sites, the state machine's tick): removed before the merge (Status, "Fewer wake-ups while it sleeps") |
| The grid riding on the radios' wake-ups (`CONFIG_VOCAKEY_QUIET_RIDE`) | 4.8–5.5 points more asleep with the grid, about 1–1.4 mA [estimate, the model's upper limit]. Never measured | Dropped in review: a look at the power chip taken off the grid has its next one off the grid too, so it made more wake-ups than the grid alone unless the radios woke the chip three times a second or more |
| Event-only dark frames and UI worker | About 0 beyond the grid [estimate, model] | It would break `diag`'s watchdog on the UI and the freshness check BOOT makes in a menu, and freeze Halo's frame clock |
| A slower PWR poll while quiet, 500 ms instead of 200 | 1.5 points more asleep beyond the grid [estimate, model] | A PWR tap is Undo, and would be noticed up to half a second late; the power-off countdown's timings (`ui_off.h`) assume about 130 ms of error at most. Not taken up |
| VBUS from the PWR read: the power chip's plug bits in the register Halo already reads | 2 I²C reads a second fewer, about 0.1 point more asleep beyond the grid [estimate, model]; a plug noticed within 200 ms instead of 500 | A Halo change, and a rework of the cable logic, which was reviewed with care. A computer on the cable already keeps the chip awake by its own reset or request (#19, review finding 2). The bits are from memory of a library's map, not checked |
| Fewer polls outside the quiet (lit, dimmed, a computer on USB) | About 0.2 mA of CPU [estimate] | The chip does not sleep there anyway |

**The chips around the ESP32.**

| Idea | Number | Why it was set aside |
|---|---|---|
| The amplifier off in the dark, while quiet | 14 mW at the cable: 0.0847 → 0.0704 W, medians of four interleaved 240 s windows each [measured] | Pending, a draft (#33): a press out of the quiet gets its tone, and its clip, about 160 ms later, which is the owner's call. Where the 160 ms come from and the options are there |
| The amplifier switched off between tones, lit and dimmed too | 3–4 mA [datasheet] | The NS4150B takes about 160 ms from its enable to its first sound [measured]: every tone would come that much later. Whether it pops at each enable was not tested |
| ALDO1 off in the dark (the codec's analog rail and the microphone's supply) | Next to nothing: the codec's standby is already microamps [datasheet] | The microphone came back 700 counts off its level 100 ms after the wake and 370 at 120 ms, against 130 and 45 with the rail left on [measured] (`docs/hardware.md`, "What stays on, and why") |
| The touch chip's deep sleep, so that only a button wakes the screen | 5–9 µA over its low-power scan [datasheet, the CST816 family; the CST820's is not public] | Touch would no longer wake the black screen, and the chip needs its 170 ms reset after every wake |
| The panel's deep standby, or its power cut | At most 0.1 mA over Sleep In [datasheet] | A full reset and set-up at every wake, about 300 ms [estimate] |
| The accelerometer off in the dark (Automatic rotation only) | About 0.12 mA: 133 µA running, 15 µA off [datasheet] | A turn in the dark would be followed only once the screen lights, 0.65 s later. Not taken up; while quiet it is read once a second |

**Bigger changes to what the device does.**

| Idea | Number | Why it was set aside |
|---|---|---|
| Wi-Fi off the network while dark | One investigation's prototype: asleep 86.4 % instead of 76.1 % [measured], the whole board about 13 mA instead of 22 [estimate]. Rejoining took 2.6 and 2.7 s [measured] | A behaviour change: the settings page is unreachable while dark, and a dictation shorter than the rejoin waits for it |
| Standby after N minutes dark: both radios off, Halo's own sleep | The whole board 1–2 mA [estimate: 0.24 mA light sleep, 0.14 mA PSRAM and the chips' sleep currents, by their datasheets]. Not prototyped | A behaviour change: Bluetooth reconnects and Wi-Fi rejoins (2.6–2.7 s [measured]) at every wake, and PWR cannot wake it. Deep sleep instead would take 4–5 s to reconnect [estimate] |

## 5. Correctness issues found along the way

| # | Issue | Where | Fix | Found by | Checked |
|---|---|---|---|---|---|
| C1 | Bluetooth drops ABNT2 `/` and `?` | `ble_kbd.c:51` | Above. The only real user-visible bug found | Gt | yes |
| C2 | One stalled LAN client holds the settings server | `provisioning.c:820-830`: `read_body()` `continue`s on `HTTPD_SOCK_ERR_TIMEOUT` forever. A client that declares a `Content-Length` and stops sending ties up the single httpd worker until it disconnects, blocking Save and `/bt` for everyone; this includes `/unlock`, before the PIN | Give up after 2–3 timeouts | Oc | yes |
| C3 | The error tone is 60 ms, not 70 | `beeper.c:19,41,104`: `MAX_MS` is 60 and `render()` clamps to it. The envelope follows the clamped length, so there is no click | Raise `MAX_MS` to 70 (free once R1 or B4 lands) or change the spec | all three | yes |
| C4 | `usb_send()` ignores the report call's result | `hid_kbd.c:189`: if `tud_hid_keyboard_report()` fails (a suspend between the ready check and the endpoint claim), the frame counts as sent and updates `s_held` | Return its result | Ot | yes |
| C5 | `/scan` drops SSIDs that contain control bytes | `provisioning.c:705`: `esc` is `ssid * 2 + 1` bytes, but `json_escape` writes `\u00XX` (6×) for bytes < 0x20, so such an SSID returns −1 and is skipped. Harmless, since such SSIDs are rare, but `send_cfg_field` already sizes for 6× | Size it the same way | Gc | yes |
| C6 | Comments that no longer match the code | listed below | Fix the comments; update `docs/hardware.md` after W1's measurement | Gc Gt Ot Os | |
| C7 | Small leaks | Halo's `dev_init` SPI device is never removed after `hd_begin` (~150 B); `ui.cpp:549` never deletes its `started` semaphore (~80 B) | | Gs | |
| C8 | A timed wait instead of a handshake | `provisioning_stop()` waits a fixed 1,200 ms for `dns_task` to exit | Give a semaphore before `vTaskDelete` | Gc | not checked |

C6's comments:

- `audio_capture.h:3-6` says the meter is live at idle; the UI reads it only while recording.
- `hid_kbd.c:61` says `s_layout` is written only at boot; `app_sm` changes it in quiet states.
- `ui.h:43-45` says a hardware button keeps a dimmed screen dim; it lights it.
- `linker.lf` overstates what it moves (R2).
- `Kconfig.projbuild:39-42` says faster than the poll loses keys; the ready gate prevents that (T1).
- `docs/hardware.md` says "Wi-Fi … buffers in PSRAM" (W1).

## 6. Where the material is

Everything below is gitignored (`build-*/`), so none of it can be committed by accident.

- **`build-perf-base/`:** the baseline shipping build of `e006b0d`.
  - `vocakey.elf`, `vocakey.map` and `compile_commands.json`.
  - `halo_src/`: Halo as patched.
  - `perf-reports/size*.txt`.
- **`build-perf-neon-{capture,typing,screens}/`:** each Gemini reviewer's full `REPORT.md` and harnesses.
  - `bench_cleanup2.c` (the frame-skipping limiter, bit-exact).
  - `bench_typing.c` (frames per layout).
  - `bench_idle_and_wave.cpp`, plus map and ELF parsers.
- **`build-perf-opus-capture/`:**
  - `variant-x.diff`: R1 for three files, S3, L6, L1 and M3's timing patch. It compiles.
  - `bench/`: the clean-up harness. `mkclips.py` rebuilds its input from `scripts/audio-tap/clips/`; the derived
    `clips.bin` was deleted after the runs.
  - `xt/`: Xtensa objects.
- **`build-perf-opus-typing/`:**
  - `variant-cfg.diff`: S1 with `psram_task.h`, T1, P2, R4's beeper part, and the R5, R6, X1, X6 and B3 config.
  - `variant-os.diff`: O1.
  - `bench/`: the typing corpus and frame counts.
  - `tools/mapsec.py` and `mapdiff.py`: map section tables and diffs.
- **`build-perf-opus-screens/proposed/`:**
  - Halo patches 0007 (R3), 0008 (S2) and 0009 (B1). They apply after 0001–0006 and go into
    `components/halo/patches/` as they are.
  - `ui-changes.diff` (R2, U1) and `sdkconfig.diff` (R4).
  - `host/`: the frame harness, `dump_frames.cpp` for golden frames, and `busy_damage.cpp`.

The Opus reviewers' full reports came back as text, not files. Their substance is folded into section 3. The variant
diffs are starting points, not finished patches: each needs its comments brought up to the repository's standard and
its own A/B.
