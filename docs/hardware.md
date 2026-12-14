# Hardware: Waveshare ESP32-S3-Touch-AMOLED-1.8 (V2)

## Which board

Two boards have been sold under this product name: V1 first, then V2, the only
one Waveshare sells now. They share every pin and differ in the panel and the
touch controller:

| Revision | Display | Touch (I²C) | This firmware |
|---|---|---|---|
| V2 | CO5300 | CST820 at `0x15` | supported |
| V1 | SH8601 | FT3168 at `0x38` | **not supported** |

The display engine looks for the touch controller at start and names the
board in the boot log, on the port you flashed from:

```
board: AMOLED-1.8 V2 (CO5300, CST820)
```

## What is on the board

From the sticker and the [schematic](https://files.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-1.8/ESP32-S3-Touch-AMOLED-1.8.pdf):

- **MCU** ESP32-S3R8 — 16 MB external flash (W25Q128), **8 MB in-package OCTAL PSRAM**
- **Display** CO5300, 368×448 AMOLED, QSPI, with a tearing-effect (TE) line
- **Touch** CST820 on I²C
- **Audio** ES8311 codec; **analog** microphone into its ADC; NS4150B amp + speaker
- **PMIC** AXP2101
- **IO expander** TCA9554 — owns `LCD_RESET`, the panel's power, `TP_RESET`
- **IMU** QMI8658 · **RTC** PCF85063 (unused here) · microSD
- **Buttons** BOOT and PWR. **There is no RESET button.**

### Pin map

Everything on I²C shares one bus.

| Signal | GPIO |
|---|---|
| I²C SCL / SDA | 14 / 15 |
| Display QSPI SD0–SD3 | 4, 5, 6, 7 |
| Display QSPI SCLK / CS | 11 / 12 |
| Display TE | 13 |
| Touch INT | 21 |
| I²S MCLK | 16 |
| I²S BCLK (SCLK) | 9 |
| I²S LRCK (WS) | 45 |
| I²S DOUT (ESP32-S3 → codec) | 8 |
| I²S DSIN (codec → ESP32-S3) | 10 |
| Speaker amplifier enable | 46 |
| BOOT | 0 |
| USB D− / D+ | 19 / 20 |

The TCA9554 (`0x20`) carries the panel's reset (P0) and power (P1), the touch
reset (P2), and the SD card's CS (P7) as outputs. The RTC interrupt, the PWR
key, the AXP2101's IRQ and the IMU's INT1 are inputs on the other pins. The
expander's own interrupt line reaches no ESP32 pin, so those inputs can only be
polled.

The I²C devices: CST820 `0x15`, ES8311 `0x18`, TCA9554 `0x20`, AXP2101 `0x34`,
PCF85063 `0x51`, QMI8658 `0x6B` (`orient.c` also tries `0x6A`).

## Who drives what

The display, the touch screen and the UI are **Halo**, the engine of
[HaloWatch](https://github.com/khromov/HaloWatch), built from the
`third_party/HaloWatch` submodule by `components/halo/`. Halo creates the I²C
bus and owns the chips the screen needs; everything else adds its own device to
Halo's bus. The ESP-IDF `i2c_master` driver serialises transactions between
devices, so nobody has to coordinate with Halo beyond not touching its chips.

| Part | Driven by |
|---|---|
| I²C bus (`I2C_NUM_0`) | Halo creates it in `ui_init()`; `board_i2c_bus()` hands it to the rest |
| TCA9554, CO5300 (QSPI + DMA), CST820 | Halo |
| AXP2101 | Halo, for the PWR key and the battery gauge; `main/pmic.c`, for the microphone's rail and VBUS |
| QMI8658 | `main/orient.c`, through the `waveshare/qmi8658` component |
| I2S1, ES8311, NS4150B | `main/board.c`, through `espressif/esp_codec_dev` |
| BOOT (GPIO0) | `main/hw_button.c` |
| USB PHY | USB-Serial-JTAG until `hid_kbd_start()`, then TinyUSB (see below) |

## Boot order, and why

`main/app_main.c` brings the board up in this order, and the order is
load-bearing:

1. **Wait 200 ms.** The rails and the I²C devices need a moment after the
   AXP2101 lets go.
2. **NVS.** The screen reads its brightness from it for the very first frame.
3. **Halo (`ui_init()`).** It creates the I²C bus, powers the panel and resets
   it and the touch chip through the expander, starts the panel and the touch
   chip, and on the way switches the AXP2101's unused rails off — **ALDO1, the
   microphone's rail, included** (next section).
4. **`pmic_init()`**, straight after, to put ALDO1 back.
5. Networking and the stored settings, then the state machine.
6. **The orientation task**, which finds the accelerometer on Halo's bus by
   itself while the boot goes on.
7. **Audio:** the microphone, then the speaker. ALDO1 is up by now, and
   microphone first, then speaker, is the order the ES8311's two halves are
   known to come up in.
8. **The BOOT button**, after the speaker, so the very first press already
   clicks.
9. **Bluetooth**, before TinyUSB so its bring-up still logs on the port you
   flashed from, and so the boot log can say how much internal RAM it took.
10. **TinyUSB, last.** Installing it costs the USB-Serial-JTAG console (see
    [USB](#usb-the-console-and-reflashing)), so everything worth watching has
    already logged by then.

If Halo does not start, the rest carries on without a screen.

**The panel needs powering up at every start.** A chip reset, such as the one
esptool does after flashing, leaves the panel and the expander in whatever
state the previous firmware left them, and from there a panel can stay black.
So Halo drives the expander's reset and power lines low, then high, on every
start, and waits 150 ms before it looks for the touch chip.

**The CO5300's columns start 16 pixels in**; Halo offsets for it.

## The microphone's rail (AXP2101)

Per the schematic, **ALDO1 supplies the ES8311's analog rail and the
microphone**. With ALDO1 off, the codec still enumerates on I²C and
`esp_codec_dev_read()` still succeeds. It just returns silence, and nothing in
any log explains why.

The AXP2101 powers up with every rail on: read on a board before anything had
written to it, `0x90 = 0xFF` (ALDO1–4 all on) and `0x92 = 0x1C` (ALDO1 at
3.3 V), chip ID `0x4A`.

Halo's bring-up switches off the rails that have nothing on them — DCDC2–4, and
the whole of register `0x90`, which includes ALDO1. On the watch it was written
for, the audio module switches ALDO1 back on around each sound it plays; that
module is never started here. So `pmic_init()` runs after `ui_init()` and before
the codec is opened, and puts ALDO1 back at 3.3 V itself: read the chip ID from
register `0x03` (expect `0x4A`; some dies report `0x47`), set
`0x92[4:0] = 0x1C` (3.3 V), set `0x90` bit 0. It dumps the rails before and after, so the log shows ALDO1 off
and then on, at every boot.

**Registers that must never be blind-written:**

| Register | Why |
|---|---|
| `0x80` bit 0 | DCDC1 enable — the 3.3 V rail powering the ESP32-S3. Clearing it kills the board mid-instruction. |
| `0x82` | DCDC1 voltage — re-rails the whole system. |
| `0x10`, `0x12`, `0x14`, `0x22`, `0x23`, `0x24`, `0x25`, `0x27` | Power sequencing, BATFET, under-voltage shutdown. |

Every write in `pmic.c` is read-modify-write, and it refuses to write at all if
the chip ID does not match.

Two more things live on this chip:

- **The PWR key.** Halo enables its interrupt flags (`0x41`), and reads and
  clears them (`0x49`) every 100 ms, handing short and long presses and the
  key's edges to `hw_button.c`. `pmic.c` never touches those registers: a
  second reader would steal presses.
- **Powering off.** Holding PWR powers the board off, and that is the PMIC's
  own doing: no firmware takes part, and none can stop it. `pmic.c` only sets
  how long it takes, in register `0x27`: the hold is 4 s (`OFFLEVEL`; the chip
  comes up with 6), and a press counts as long after 1 s (`IRQLEVEL`; 1.5 by
  default). It reads the register back, and the screen goes by what it read.
  The press that powers the board on (`ONLEVEL`, 128 ms) is left alone.

  From the long press on, the screen shows a ring that closes as the four
  seconds run out (`main/ui/ui_off.h`). The chip never says "released": it
  reports the key's edges without saying which, and after a long press the
  next edge can only be the release, which takes the ring down. A finger still
  on PWR from switching on counts as a hold like any other, so the ring is held
  back for the first 2.5 s after start. A press that only started the board is
  over by then, and one that is still going really is about to switch it off
  again.

  Half a second before the end, the board leaves the Wi-Fi network. Otherwise
  the access point keeps the association for minutes, and with Protected
  Management Frames refuses the next power-on's at first (`main/net_wifi.c`).
  If you let go after that, it rejoins.
- **USB power.** TinyUSB is configured bus-powered, so it assumes VBUS is
  present whenever the firmware runs. But this board keeps running on battery
  after the cable is pulled, so the USB icon follows the AXP2101's
  VBUS-good bit (`0x00` bit 5) instead, and `hid_kbd.c` believes "a host has
  enumerated us" only while that bit is set.

## Audio

`main/board.c` runs I2S1 as one duplex pair at **16 kHz**, 16-bit mono, with
two `esp_codec_dev` handles on the one ES8311: the microphone, and the speaker.
The pair shares its clocks, so the speaker plays at the microphone's rate. A
tone rendered at any other rate plays at the wrong pitch, and a recording
clocked at any other rate transcribes as gibberish. `audio_capture.c` checks
the two rates match at compile time.

## What rests while the screen is dark

With Always On off the screen goes black after its time (`main/ui/ui_power.h`,
`PW_DARK`), and three things rest with it. Wi-Fi, the Bluetooth link and USB
stay up. With Battery saver switched on and no computer on the USB cable the
chip itself sleeps as well: the next section.

- **The panel** is in Sleep In, and Halo computes a frame only 15 times a
  second.
- **The audio path** (`board_audio_sleep()`): both I2S channels stopped, and
  the ES8311 in the standby its driver gives it, with the ADC, the DAC, the
  microphone's amplifier and bias and the references powered down. The capture
  task waits instead of reading a buffer every 5 ms. The chip's datasheet gives
  8 mA running and microamps in standby.
- **The touch chip's full-rate scan**: with no touch for 2 s the CST820 goes
  over to its own low-power scan (`0xFE = 0`, Halo's `halo_touch_low_power`).
  It no longer answers I²C then, until a touch wakes it; the touch is reported
  as ever, a little later, and a very light, quick tap can be missed. Lit or
  dimmed it scans at full rate.

**Coming back.** A touch or a button lights the screen as before. The audio
path is woken by whichever needs it first, the screen lighting, a recording or
a tone, on the capture task or the beeper's and never on Halo's frame task:
about 5 ms, nearly all of it thirteen register writes to the codec over I²C
at 100 kHz. A BOOT press out of the dark therefore gets its tone and starts
its recording 5 ms later than under a lit screen (the clip begins 112 ms after
the press instead of 108: when the tone that was really played has died away,
`core/tonegate.h`). Whether the path should be up is `core/audiopath.c`'s
answer. The touch chip, if no finger woke it, is brought out
of its scan by its reset pin, 170 ms during which the screen is already lit.

**What stays on, and why** (all measured on the board with its own
microphone, 8 December 2026):

- **The speaker's amplifier (NS4150B).** It takes 160 ms from its enable to
  its first sound: with it switched off in the dark, the tone of a press out of
  the dark, and the recording behind it, would come that much later. Its
  enable goes low while the codec powers down and straight back up. About
  3–4 mA by its datasheet: the price of a tone that is on time.
  `CONFIG_VOCAKEY_DARK_AMP_OFF` switches it off with the codec instead, for
  whoever prefers the milliamps: the tone of a press out of the dark then
  comes about 195 ms after the press instead of 15, and its recording begins
  292 ms after it instead of 112.
- **ALDO1**, the codec's analog rail and the microphone's supply. With the
  rail cut for a minute, the microphone came back 700 counts off its level
  100 ms after the wake and still 370 off at 120 ms; with it left on, 130 and
  45. Standby already takes the chip to microamps, so the rail has next to
  nothing left to save.

**What the wake has to get right** (measured the same way):

- **I2S's transmit queue is primed.** A just-started channel plays a tone
  written at once a whole turn of its DMA buffers late, 88 ms measured, and
  later than the tone gate takes it to be: the tone would be in the clip. One
  sample of silence loaded before the start (`i2s_channel_preload_data()`)
  puts the queue in order.
- **The microphone's first 30 ms are not kept.** Powered up, the ADC takes
  20 ms to come up (clicks of up to a fifth of full scale); then its level
  sits about 1200 counts low, back within 600 after 60 ms, 120 after 100 ms
  and 40 after 120 ms. With the press tone a clip starts at 112 ms anyway.
  With the tones muted it starts 30 ms after the ADC was powered
  (`AUDIO_WAKE_SETTLE_MS`: 33 ms after the press), however long the wake
  itself took, and the level stage's high-pass and fade-in take out what is
  left of the settling: under 7 counts, below the noise. The microphone's
  channel is started last, behind the chip, and its clock is told where the
  count stands (`miclock_restart()`), so every buffer is timed exactly even
  if the capture task comes to it late.
- **Every transfer to the codec is checked.** The chip is put in standby and
  brought back register by register from `main/board.c`, which reads what the
  standby will change before it and writes it back after. Not through the
  driver's `enable()`: once a transfer fails, that leaves the driver's own
  bookkeeping wrong, and drops the result of several of its writes. A
  transfer is tried three times. A standby that stops half way still ends
  asleep, and the next wake writes every register again. A wake that fails
  leaves nothing running, and is tried again every 200 ms for as long as
  something wants the path. Each of these was made to happen on the board by
  failing transfers on purpose: the chip's 70 registers were the same before
  and after every one.

**The Bluetooth controller's modem sleep** (`CONFIG_BT_CTRL_MODEM_SLEEP`, with
the main crystal as its sleep clock: the board has no 32 kHz crystal) is on all
the time, not only in the dark: the controller lets go of the radio's front
end between its events instead of holding it for as long as Bluetooth is on.
While keys go out it is held awake (`ble_kbd_keying()`): a report handed to a
sleeping controller can miss its connection event, and the typing bench then
took 18.2 ms a character instead of 16.8.

## The chip asleep while the screen is dark

With **Battery saver** switched on, dark, and with no computer on the USB
cable, the ESP32-S3 itself sleeps between the moments something needs it:
ESP-IDF's automatic light sleep (`CONFIG_PM_ENABLE`, tickless idle). The CPUs
and most clocks stop, memory stays, Wi-Fi and Bluetooth stay connected (each
wakes the chip for its own beacons and events), and a wake takes about a
millisecond. `main/sleep_gate.c` holds the one lock, `awake`, that keeps the
chip up the rest of the time; `core/sleepgate.c` decides, and
`test_sleepgate.c` holds it to that.

**Battery saver** is a setting, **off by default**: on a new device, and on
one that updates to this firmware (`battery_saver` in `app_config_t`, one
NVS key; a device without the key reads off). It is switched in Settings →
Battery saver on the device and under Display on the settings page, and a
settings file carries it (`display.batterySaver`). Either way the state
machine tells the gate when it next applies the stored settings
(`sleep_gate_saver()`), so it takes effect at once, with no restart: switched
off in the dark, the chip is awake and the loops poll again within the same
call. It is applied live, not by a restart, because it is one more thing the
gate asks, and both of the gate's steps, into the quiet and out of it, already
run every time the screen goes dark or lights and every time a cable goes in:
switching the setting takes the same two paths and adds none. Power management
is configured the same at start either way, so there is nothing that only a
restart could change; and a restart is the fragile thing on this board, where
`esp_restart()` switches the power chip off (which is why the firmware changes
networks in place). The switch is there because the sleep changes how the
device wakes, how the touch chip's interrupt is taken and what a USB cable is
taken for, none of which could be tried with a hand at the device before it
was merged: whoever finds that something does not work as expected turns it
off and has the firmware as it was. The note under the switch, on the device and on the page:
"Saves battery while the screen is off. Only works when Always On is off. If
something doesn't work as expected, turn this off."

Off, the gate's answer is "never" before it asks anything else, and it is
never "quiet" either (`test_sleepgate.c` goes through every combination of the
other inputs): the lock stays held, no loop is slowed, and no pin's interrupt
goes by its level. What is still not as it was before the sleep existed:

| With Battery saver off, still | Harmless because |
|---|---|
| ESP-IDF's power management and tickless idle are compiled in (`CONFIG_PM_ENABLE`, `CONFIG_FREERTOS_USE_TICKLESS_IDLE`), and configured at start with light sleep allowed | The `awake` lock is held from before the first driver starts and is never let go, so the chip's mode is never "light sleep": the idle task skips the sleep and waits for the next interrupt, as it did. The clock is still Halo's alone (one frequency for every mode). Drivers take and release their own locks, a few instructions each |
| About 2 KB less internal heap, and 1.3 KB more static internal RAM | The same with the setting on: it is the price of having the sleep in the image (Internal RAM, below) |
| Halo gives the display's SPI bus back to the driver while the panel sleeps (patch `0015`) | Nothing is sent to a sleeping panel; taking the bus again before Sleep Out writes no register. The bus's lock is one of several nobody is waiting for |
| The CPU goes to 80 MHz at the first frame after the panel sleeps, not after 30 idle frames (2 s) | Two seconds sooner at the lower clock, in the dark; before any frame is drawn the clock is back at 240 MHz, as ever |
| Every wired pin has a configuration for the sleep (`board_sleep_pins()`) | It is used only in a sleep |
| The UI worker's 5 ms wait ends at once when a job is left for it | Sooner, never later; it still wakes every 5 ms |
| BOOT has an interrupt handler, with its interrupt off; Halo notifies the button task of a PWR event; the wake-up by pin and the sleep's callback are registered | Nothing calls the handler or the callback, and the button task, which polls, does not wait for the notification |
| Bluetooth's controller is set to keep the main crystal powered in a light sleep (`CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP`) | It is the clock it runs from awake too, and there is no sleep |
| TinyUSB tells the gate of a request, a configuration or a reset of the bus; the state machine tells it of the cable twice a second | A time is written down under a spinlock. Nothing is decided from it while the setting is off |
| The `diag` line ends with `asleep 0% in 0 naps, 0 s in all` | Two calls every 5 s |

**When the chip may sleep.** All of:

- **Battery saver is on** (above).
- **The screen is dark.** Lit or dimmed, never: nothing about those changes.
- **No computer has the keyboard on the USB cable**, awake or asleep. USB
  does not run in light sleep (its controller has no clock), and on this chip
  nothing on the bus can end a sleep, so a computer that talked to a sleeping
  keyboard would get no answer. Power on the cable also runs the board, so
  there is no battery to save.
- **Power on the cable is not new.** For 5 s after it arrives the chip stays
  up, for a computer to enumerate the keyboard. A charger never does, and
  after that the cable is taken for a charger's: power alone does not keep
  the chip awake. The power chip has no interrupt line to the ESP32, so the
  state machine asks it twice a second, and new power is noticed up to half
  a second late.
- **No computer has just shown on the bus.** A request (SETUP), the keyboard
  configured or let go of, a reset of the bus: each keeps the chip up for the
  same 5 s, and the next renews them. TinyUSB says so from its interrupt
  handler (`tud_event_hook_cb()` in `hid_kbd.c`), which takes the lock in
  that call: a computer that is enumerating the keyboard has the chip awake
  from its first word that arrives, not from the state machine's next look.
  One that resets the bus as it wakes up (or a KVM switching) and configures
  the keyboard again a moment later finds it awake throughout.
  A request is only ever a computer's. A reset is both data lines low, and
  what a charger's or a power-only cable's lines look like to a controller
  that sleeps and wakes twenty times a second was not measured: so a reset
  is believed once, and the next are not until a computer has talked or the
  cable has had its power anew (`sleepgate_bus()`). A cable that only looks
  like a computer costs one wait of 5 s a plug.
- **No button is being dealt with.** BOOT's interrupt takes the lock back in
  the handler itself.

"A computer has the keyboard" is: one configured it, and the cable has not
been without power since. A cable pulled out leaves the USB stack saying
"mounted", so that alone is not believed. One reading of the power chip that
finds no power is not believed either: a host configures a keyboard once, so
a flag cleared by a reading that was wrong (a dip, a read that failed, a
reading from the moment before the plug) would stay cleared, and the chip
would sleep under a computer that is polling it. Two readings in a row, half
a second apart, are an unplug, and they are counted from the moment the
computer configured the keyboard: a reading from before that is of a cable
this computer was not yet on, and counted, one more stale reading after it
would let go of a computer that had only just arrived (`sleepgate_host_t` in
`core/sleepgate.c`, in `test_sleepgate.c`; the USB stack's task and the state
machine's are on two cores and use it under one lock). So a cable moved from a computer to a charger
has to be out for a second or more, or the charger is taken for the computer
until it is.

A bring-up build has no USB keyboard and takes any cable with power for its
console's computer. Light sleep switches the console's USB pad off and on
around every sleep, and a computer whose port answered only now and then for
seven minutes gave up on it; `sleep window` (`test/device/README.md`), which
is how to measure the sleep on such a build all the same, keeps that pad off
for as long as it lasts.

**A limit.** With power on the cable all along and a computer that only turns
up later (a hub whose computer was off, a computer that powers its ports
while shut down), nothing announces that computer but its own reset of the
bus and its requests, and the chip is asleep for seven tenths of them. One
that is caught is enough, and a computer tries more than once: macOS, which
resets the bus about 0.3 s and again about 1.45 s after the keyboard shows,
had it configured 0.4 to 1.6 s after it showed, four times of four (below).
A computer that tries once, or a hub whose reset is shorter than a sleep
(10 ms against 31), may still miss it, and then the keyboard does not appear
until the cable is plugged again. Bluetooth typing is not affected. The
whole fix would be a wake-up from the USB lines, which the S3 does not have
in light sleep; waking on D+ as a GPIO was not tried.

**What had to change for a sleep to happen at all.** ESP-IDF sleeps only when
no task is due for 8 ms and nobody holds a power-management lock:

- **The display's SPI bus** was held by Halo for good, and with it the
  driver's lock. Halo patch `0015` gives it back from the panel's Sleep In to
  its Sleep Out.
- **I2S** holds a lock per enabled channel: both are stopped in the dark
  already (above).
- **The Bluetooth controller** sleeps between its events (above); its sleep
  clock, the main crystal, stays powered through the chip's sleep
  (`CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP`), or the controller would
  hold the chip awake itself.
  - **It wakes more often than the link's latency says: the computer's
    channel map updates.** A Mac's link (15 ms, latency 22) needs 2.9 events
    a second at rest; measured, 3 to 9.5 wake-ups a second by the leg and
    5.1 over an hour, as much awake as asleep, with Wi-Fi off, and whichever
    beacons Wi-Fi listens to. Each is one short connection event (5.5–5.9 ms
    of radio). The excess comes in runs of about 30 events in a row, each at
    the very next connection event (0.45 s of listening), 2 to 14 times a
    minute by the leg and 4.5 over the hour, which is the excess: 2.2
    wake-ups a second. A probe that read the channel map every 2.8 s for two
    minutes saw three such runs, and the map had changed at two of them and
    at no other look. A Mac next to Wi-Fi sends a new map as it pleases, and
    the controller listens to every event from the map's announcement to its
    instant. Nothing of ours wakes it: at rest the host handed the
    controller no data and no command but the probe's own, and the keying
    hold (`ble_kbd_keying()`) was never taken. Read from ESP-IDF and the
    controller's library, the latency is honoured otherwise, nothing caps
    it, and the coexistence scheme does not wake the controller. It cannot
    be changed from here: the link layer is a library, and the interval, the
    latency and the map are the Mac's choice. `radio` on a bring-up console
    counts the runs (`test/device/README.md`).
  - **Before each of its wake-ups the chip is held awake for 7 % of the
    sleep that led to it**: 24 ms before an event 345 ms after the last.
    ESP-IDF's glue (`btdm_sleep_enter_phase1_wrapper()` in
    `bt/controller/esp32c3/bt.c`) sets the timer that takes the controller's
    power-management lock that much early whenever the main crystal runs
    through light sleep and the slow clock is the internal RC, as here (no
    32 kHz crystal), to cover that clock's drift. It is a constant in
    ESP-IDF, with no option. Measured as the source says: in every one of 14
    legs the `bt` lock was held for 6.9 to 7.8 points of the time more than
    Bluetooth had the radio (`sleep locks` against `radio`).
- **Wi-Fi listens to one beacon in twelve** while it is quiet (one in three
  until #38), and to every one the rest of the time, as it always did. The access point sends a
  beacon every 102 ms, and a station in ESP-IDF's default power saving
  (`WIFI_PS_MIN_MODEM`) wakes for each that delivers held traffic: every one,
  on an access point with a DTIM period of 1. That was most of what still
  woke the chip, 10.8 times a second.
  - `WIFI_PS_MAX_MODEM` listens once per listen interval instead
    (`CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS`; three beacons by ESP-IDF's
    default), which the access point is told when the device joins. Alone
    it changed nothing on this board: with Bluetooth up
    the driver takes its beacon schedule from the coexistence scheme, whose
    period for "Wi-Fi connected, Bluetooth on" is one beacon, and consults
    neither the type nor the interval (read from the driver's library; an
    earlier try logged `Set ps type: 2, coexist: 1` and kept waking 11.7
    times a second). `CONFIG_ESP_COEX_POWER_MANAGEMENT` with
    `esp_wifi_coex_pwr_configure(true)` is ESP-IDF's switch for that: the
    scheme's period then follows the listen interval.
  - `net_wifi.c` owns the power saving (`net_wifi_ps_quiet()`,
    `net_wifi_ps_upload()`; the rule is `sleepgate_wifi()` in core). Quiet:
    `WIFI_PS_MAX_MODEM`, then the coexistence switch on. Not quiet: the
    switch off, then `WIFI_PS_MIN_MODEM`, which is the state the firmware
    always ran in; a device that is never quiet never calls either. An upload
    has the radio awake throughout (`WIFI_PS_NONE`), whichever of the two
    asked first. Nothing re-associates. The calls wait for the Wi-Fi task, so
    the UI worker makes them, not whoever starts or ends the quiet (Halo's
    frame task, for one). With Bluetooth up the driver only marks a change
    of the type, and takes it at the next beacon the station receives: up
    to one listen interval later (`pm_set_sleep_type()` skips its immediate
    wake while the coexistence scheme runs, `coex_status_get() == 1`).
    Without Bluetooth a change to `WIFI_PS_NONE` wakes the station at once
    (`pm_go_to_wake()`). Read from the driver's library, not measured.
  - **What it costs, only while quiet.** What the access point holds for the
    device reaches it up to twelve beacons late: the settings page's first
    packet waits 1.23 s at most, 0.61 s on average (at three beacons 0.3
    and 0.15 s), where it waited 0.1 s at most. Only the first: a request to the settings server puts the
    station back to every beacon for half a minute from the last one
    (`net_wifi_ps_page()`, from every handler), or every pause of 50 ms in
    the page's loading would wait for a listened beacon again. Every
    request that reaches a handler counts, the PIN's page too: something on
    the network that asks the server every half minute keeps the station at
    every beacon, as it was before. A connection that sends nothing (a port
    scan) does not, nor a request the server turns away before any handler. The device's own traffic: a
    dictation ends the quiet at its press, and the station is back at every
    beacon by the next one it listens to, up to 1.2 s later (above). An
    upload that starts sooner, after a dictation of a second or less, can
    have its first answers held until then.
  - **Broadcast is heard at one beacon in twelve**, and that is the larger
    cost, for a computer or phone that has no ARP entry for the device:
    one that has not reached it since it came onto the network (or was
    away or asleep for longer than its entry lasts, 20 minutes on a Mac;
    not tested). One that has reached it keeps its entry: the device
    announces its address every 60 s (ESP-IDF's periodic gratuitous ARP,
    `CONFIG_LWIP_ESP_GRATUITOUS_ARP`, on by default), and on the board a
    Mac's entry did not age out in 40 minutes without traffic, and the
    page opened from it (#38's validation). Those announcements are one
    frame a minute beside the 49 beacons listened to in it: about 0.1 mW
    at most [estimate]. A computer without the entry asks "who has this
    address?" by broadcast, which the access point sends after its next
    DTIM beacon: the device hears it only if that is a beacon it listens
    to. A computer repeats the question a second apart, three (Linux,
    Windows) to five (macOS) times. At three beacons (0.307 s) those tries
    fall at different points between two listened beacons, and one is
    heard within a second or two. At twelve (1.229 s) each try falls
    0.23 s further on than the last, and an attempt of three to five tries
    is heard, by the access point's DTIM period (simulated, not measured;
    #38 has the test):

    | DTIM period | 1 | 2 | 3 | 4 | 5 | 6 |
    |---|---|---|---|---|---|---|
    | Heard, 3 tries | 25 % | 50 % | 62 % | 71 % | 55 % | 87 % |
    | Heard, 5 tries | 42 % | 83 % | 99 % | 100 % | 59 % | 100 % |

    The others fail ("host is down"). Ten beacons would be worse, which is
    one reason for twelve: they are 1.024 s, nearly the second between two
    tries, so every try falls at almost the same point (15–19 % at a DTIM
    period of 1, 25–29 % at 2). At 6 beacons and a DTIM period of 1 it
    would be 50–73 %, for about 2.5 mW less saved.
  - **Waking the device brings the page back.** A touch or a button ends
    the quiet, and as its listening goes back to every beacon the device
    announces its address (a gratuitous ARP, `announce_address()` in
    `net_wifi.c`). A computer takes the address from that at once. Without
    it a Mac would not even ask again for 20 s: after five unanswered
    tries macOS marks the address unreachable for that long (`arp_maxtries`
    and `arpt_down` in xnu's `in_arp.c`), and any ARP packet from the
    device ends that.
  - **Measured** (PR #31): a USB power meter on the board's cable, the
    battery full, the screen dark, Battery saver on, a Mac on Bluetooth, an
    access point with a DTIM period of 1. Bring-up builds, 240 s windows in
    one boot, with `radio ps 0` and `radio ps 1` in turn, two of each:

    | | Every beacon | One in three |
    |---|---|---|
    | Power | 0.1045 W | 0.0828 W |
    | Wi-Fi's wake-ups a second | 9.9 | 3.6 |
    | Wi-Fi has the radio | 8.4 % of the time | 3.5 % |
    | Naps a second, and their length | 21.2 of 33 ms | 12.0 of 66 ms |
    | Asleep | 70.9 % | 79.7 % |

    An hour of one beacon in three averaged 0.076 W, 83.7 % asleep, its
    ten-minute averages 0.074 to 0.078 W. Shipping builds on a charger,
    410 s each: `main` 0.119 W, the branch 0.091 W, the branch built with
    `CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS=0` 0.122 W (the branch still had
    its grid for the timers then: below). Bluetooth's share of the radio did
    not change with the coexistence period of three beacons (3.9 and 5.5 %
    against 5.3 and 3.8 %: its own spread). The settings page, fetched
    while quiet: the connection took 0.04 to 0.30 s at a first request (six
    of them) and 0.01 to 0.07 s at one straight after it, against 0.01 to
    0.09 s awake; the whole page came in 0.3 to 0.8 s every time. The option
    is ESP-IDF's (v5.4 on), off by default there and undocumented. `radio`
    on a bring-up console counts each radio's wake-ups, and `radio ps 0`
    switches this off for an A/B in one boot (`test/device/README.md`).
  - **Twelve beacons** (#38). The power-floor survey (#35,
    `PERF_IMPROVEMENTS_REPORT_NEW.md`) measured 3, 5
    and 10: the floor firmware drew 23.0, 18.0 and 16.1 mW, and the full
    firmware 4 mW less at 5 and 7 mW less at 10 than at 3, with no
    disconnection and no beacon timeout in any leg. Twelve was estimated
    from those three at about 7.5 mW less than 3, and then measured on the
    board (#38's validation, in one boot: three readings of 210 s at 3
    and at 12, two at 10): 6 to 8 mW less than 3 at the same Bluetooth
    wake rate (67 to 68 mW against 78 to 88, as read), and about 1 mW
    less than 10; 50 minutes of it without a loss. The owner chose it
    over ten for what follows: it is the number the driver does not round
    up on ordinary access points, and broadcast fares better with it.
    - **The number is 802.11's listen interval**, a field of the
      (re)association request: for how many beacon intervals the access
      point must at least hold what it has for a dozing station. ESP-IDF
      sends `wifi_sta_config_t.listen_interval` there and nowhere else
      (read from the driver's library), so another number takes another
      association, and `net_wifi.c` sets it only just before one. The
      field is 16 bits wide, and ESP-IDF sets no limit of its own.
    - **`WIFI_PS_MAX_MODEM` sleeps by the same field**, rounded to the
      nearest multiple of the access point's DTIM period, upwards when two
      are as near. `WIFI_PS_MIN_MODEM` sleeps by the DTIM period and does
      not look at the field, so the wake-ups outside the quiet do not
      change. What 12 comes to (10 would be 12 at a period of 4 or 6, two
      beacons more than was said):

      | DTIM period | 1, 2, 3, 4, 6 | 5 | 7 | 8 |
      |---|---|---|---|---|
      | Beacons slept, 12 said | 12 | 10 | 14 | 16 |

    - **So 12 is in spec at a DTIM period of 1, 2, 3, 4 or 6**, where what
      is said and what is slept are the same, and at 5, where the station
      sleeps less than it said. **A known limit remains at 7 and 8**
      (rare): there it sleeps 14 or 16 beacons having said 12, the access
      point need only hold its traffic for the 12, and "1.23 s at most" is
      1.4 or 1.6 s. The same where beacons come faster than every
      102.4 ms: the driver reckons the interval in time (12 × 102.4 ms),
      so it sleeps more beacons than it said. The firmware cannot correct
      either: ESP-IDF tells an application neither the DTIM period nor the
      beacon interval (`wifi_ap_record_t` has neither), and has one field
      for what it says and what it sleeps by. The driver logs both
      (`wifi:dp: 1, bi: 102400, li: 12, scale listen interval from ... us
      to ... us`).
    - **The beacon timeout** is 6 s without a beacon
      (`esp_wifi_set_inactive_time()`'s default): about 4.9 listened
      beacons at twelve, where three had about twenty. The driver then
      asks the access point five times before it gives the link up.
    - **Only with Battery saver on.** With it off there is no quiet, and
      the station says 3 as it always did, so an access point that minds a
      long number never sees one. Switched on with a link that said 3, the
      station leaves the network at the next quiet's start and joins again
      saying 12: a few seconds without Wi-Fi, once, when the screen is
      dark, nothing uploads and nobody is at the settings page. Not at the
      switch itself, where somebody is at the device or at the page, whose
      answer would be lost. Switched off, the link keeps its number, which
      nothing sleeps by then.
    - **A network that cannot take it gets three again**, until the next
      restart or other credentials (`core/listen.h`, tested on the host;
      opening setup and leaving it keeps what was learned).
      - It does not get in: three attempts in a row without an address
        while saying 12, then one saying 3. If that one gets an address,
        12 is given up; if not, it was not the number. Any reason counts
        (ESP-IDF reports a refusal for the listen interval, status 51, as
        any other refusal, `WIFI_REASON_ASSOC_FAIL`; an access point may
        also not answer, or take the station and send it away), except
        "no access point found", and a failed key exchange on credentials
        that have not had an address yet, which is a wrong password.
      - It does not hold: three losses while the station listened that
        far apart, each within six hours of the one before. A loss is a
        link that ended or a beacon timeout, also one the link survives
        (the device then leaves and rejoins, saying 3). A key renewal
        that fails every hour or two is caught; one loss a night (an
        access point restarted) never adds up, and a loss while it
        listens to every beacon does not count.
      - Neither has run against an access point. A bring-up console can
        make the second happen (`radio drop`, `test/device/README.md`).
- **The loops that polled.** While it is quiet (dark, no computer on USB):

  | What | Lit, dimmed, or a computer on USB | Quiet |
  |---|---|---|
  | BOOT (`hw_button.c`) | polled every 5 ms | its interrupt, which also wakes the chip; polled again from there until the press is over |
  | The UI worker (`ui.cpp`) | every 5 ms | waits for a job; looks round once a second, at the network, the host and the Bluetooth store too |
  | The dark screen's frames (Halo) | 15 a second | 1 a second, at once for whatever lights the screen, and one for each battery reading that differs from the last (about one in two seconds) |
  | The power chip, for PWR (Halo) | every 120 ms | every 200 ms |
  | The power chip, for the battery (Halo) | 5 registers every 2 s | the same, at the first look for PWR that comes 2 s after the last reading |
  | Automatic rotation (`orient.c`) | 5 reads a second | 1 a second |
  | The state machine's tick | every 0.5 s | the same: it is what watches the cable |
  | The `diag` line | every 5 s | every 5 s |

  The capture task already waits while the path sleeps. Each of these waits
  runs "a period from now", so they end wherever their task started them:
  ten or so timer wake-ups a second in all, fewer when two fall together.

- **Built, measured and removed: one grid for those waits** (PR #31). A
  timer that runs out while the chip sleeps is a wake-up of its own. The
  branch had every wait in the Quiet column end on the tick count's
  multiples of 200 ms instead (the state machine's tick on every other,
  0.4 s), so that one wake-up served every task that was due, and it left
  the battery and the worker's look at the network unread until the quiet
  ended. Measured on the board against `main`, both at every beacon
  (bring-up builds, 240 s windows, medians of four and five):

  | | `main` | With the grid |
  |---|---|---|
  | Naps a second, and their length | 23.4 of 31 ms | 21.7 of 33 ms |
  | Asleep | 73.1 % | 72.7 % |
  | Power | 0.1001 W | 0.1016 W |

  It took 1.7 wake-ups a second away and the chip slept no more for it:
  0 ± 2 mW, which is the spread between legs. As shipping builds on a
  charger, 0.122 W with the grid alone against `main`'s 0.119 W. It was the
  most invasive part of the branch (a Halo patch, six call sites, the state
  machine's tick), so it was taken out, and every wait is as the table
  says. An earlier variant also took the look at the power chip early,
  whenever a radio had woken the chip, and was dropped in review before
  any of this: a look taken off the grid has its next one due 200 ms
  later, off the grid too, and nothing brings it back, so it made more
  wake-ups than the grid alone unless the radios woke the chip three times
  a second or more.

  What else wakes the chip by the clock is not the firmware's own: the
  radios (above), and lwIP's timers, once a second each for ARP, DHCP and
  IPv6's neighbours [from the code, not measured], and every 250 ms for TCP
  while a connection is open or in TIME_WAIT, which the one a dictation
  closes is for two minutes afterwards. That one is measured and not fixed.
  In the minute after an upload `radio` showed one connection in TIME_WAIT
  and the chip took 15.5 and 15.0 naps a second (two uploads); three
  minutes after the upload it showed none, and 13.1 and 13.0. So about two
  naps a second more and a few points less of the time asleep, for two
  minutes after each dictation: a few milliwatts at most, which windows of
  a minute do not tell from Bluetooth's own spread. Closing the
  transcription's connection with a reset, or a shorter
  `CONFIG_LWIP_TCP_MSL`, would end it; neither was tried.

**What wakes it.**

- **BOOT** (GPIO0), by its level: the press is counted 4.8–6.3 ms after the
  contact closes, where polling counts it after 5–10 ms. Measured with the
  pin driven low by a timer that runs through the sleep, twelve times, seven
  of them out of a sleep (and three more after the review's fixes, all out
  of a sleep: 5.6–6.1 ms). A press's tone and recording, begun out of a
  sleep, come as out of the dark before: the tone 20–45 ms after the press,
  the clip as long to a sample as one begun awake, which starts 112 ms after
  the press, and no microphone buffer dropped. With the amplifier set to
  sleep too (`CONFIG_VOCAKEY_DARK_AMP_OFF`) its pin is low through the
  sleeps, the tone comes at 205–230 ms and the clip 180 ms later than
  without, at 292 ms, as that setting has them awake.
- **A touch**, by the touch chip's interrupt line (GPIO21). ESP-IDF wakes on a
  level only, and a pin's interrupt then goes by that level too: taken once
  per report, in Halo, and re-armed by its touch task. The chip's pulse is
  about a millisecond and can be over before the sleeping chip can take the
  interrupt, so the report is read anyway after every sleep that a pin
  ended, unless BOOT is what is down. And after every sleep the chip refused:
  a pulse on the way into a sleep makes it refuse, the refusal takes a
  millisecond or more with interrupts off, and it names no cause. A refusal
  for another reason costs one read that finds no finger (one every ten
  seconds, measured). What is left: a pulse that begins and ends inside the
  way into a sleep before the chip can refuse. The touch chip reports for as
  long as the finger is down, so the next pulse, some milliseconds later,
  does it. Halo's touch task no longer arms the interrupt again at once
  while the pin is still low: it waits 2 ms first, and twice as long each
  time the pin is still low after the wait, up to 128 ms, so a line held low
  cannot take the core.
  Not tried with a finger: nobody was at the board.
- **PWR** has no line to the chip (the power chip's interrupt ends at the IO
  expander). It is asked every 200 ms while quiet: a press is noticed up to
  200 ms after the power chip latches it, where it was 150.
- **Wi-Fi and Bluetooth**, each for its own beacons and connection events,
  and **every timer**: a sleep ends when the next one is due.

**The pins.** ESP-IDF gives every pin of the S3 a second configuration for
the sleep and sets it to "not connected" (its guard against a floating input
resetting the chip, `CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND`). On a wired pin
that would let go of the line at every sleep, thirty times a second. So every
wired pin keeps in the sleep what it has awake (`board_sleep_pins()`):

| Pins | In the sleep |
|---|---|
| 46, the amplifier's enable | driven, as `board_audio_sleep()` left it: high, or low with `CONFIG_VOCAKEY_DARK_AMP_OFF` |
| 14, 15, I²C | high, on the board's pull-ups and the chip's |
| 4–7, 11, 12, the panel's bus and chip select | driven: chip select high, the panel not selected |
| 13, the panel's TE | an input; the sleeping panel holds it low |
| 16, 9, 45, 8, the codec's clocks and data | driven, still (the channels are stopped) |
| 10, the codec's data out | an input, driven by the codec |
| 0, BOOT, and 21, the touch chip's interrupt | inputs, pulled up; they end the sleep |
| the IO expander's lines (the panel's reset and power, the touch chip's reset) | the expander's own outputs: they do not know the chip sleeps |
| every other pin | not connected, ESP-IDF's default |

**The clock stays Halo's.** Halo switches the CPU between 240 and 80 MHz
itself (under Internal RAM, below), and ESP-IDF's power management would
normally do its own switching: 240 at every interrupt, down again whenever
both cores idle. Two masters would fight. It
is therefore configured with one frequency for every mode, and then never
writes the clock (it compares its own table's entries, all the same); the
sleep itself reads the clock on the way in and puts it back on the way out.
The other way, ESP-IDF's scaling with a lock held while the screen is lit,
was built and measured for one dark leg of seven minutes: the same share
asleep (73 % of its window against 73 and 70.5), but 13.6 % of the time at
240 MHz where the fixed clock spends 11.5 % at 80, switching up and down
hundreds of times a second (a core came out of its idle 870 times a second),
and it would have changed the dimmed screen too, which keeps the panel's
interrupts coming: 240 MHz at each of them instead of 80 all along.

**The tick count runs fast in the sleep**, 2.0 % ahead of the clock over
seven minutes asleep 71 % of the time: each sleep steps it forward by its own
length, and a little of that is counted twice.
`esp_timer` stays exact. What is counted in ticks while the chip sleeps is
only the firmware's own waits in the dark (a frame a second, the power chip
every 200 ms, the state machine's tick): each comes that much early. The
dim timer, the tone gate and the microphone's clock are `esp_timer`'s, and
so are the error screen's four seconds and the wait before the next Wi-Fi
attempt, which were counted in the state machine's ticks before (and which
a run of events could then put off for as long as it lasted). Typing is
paced in ticks, but always under a lit screen.

**What it costs.**

- **Internal RAM:** 2 KB. The shipping build has 151 KB free at Ready, the
  largest block 76 KB, where it had 153 and 78. 1.3 KB of that is static (the
  heap begins that much later). The CPU stays powered in the sleep
  (`CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP` off): powering it down, ESP-IDF's
  default, takes 16 KB more for the registers and cache tags it puts back
  (137 KB free at Ready instead of 153, the largest block 64 KB instead of
  80, measured), for 0.65 mA of sleep current by ESP-IDF's own figure.
- **Flash:** 11.4 KB of image.
- **PWR:** noticed up to 200 ms after the power chip latches it, where it
  was 150.
- **The settings page while the device sleeps:** nothing measurable. Its
  first page (106 KB) came in 0.49 s asleep, 0.52 s dark and awake, 0.45 s
  lit (medians of 15 fetches each, back to back; the first byte after 0.12 s
  in all three). Wi-Fi wakes the chip for the request as for any packet.
- **Lit and dimmed:** nothing. Frame times, uploads, typing and boot measured
  the same with and without (below).

**Measured** (8 December 2026; no current: there was no meter). Bring-up
builds of the change before this one and of this, interleaved, two legs each
of seven minutes, dark, on Wi-Fi with a computer connected over Bluetooth
(medians). A bring-up build's console is a computer on the cable, so this
build's legs ran in a `sleep window` (`test/device/README.md`):

| Dark, 7 minutes | Before | Now, with Battery saver on |
|---|---|---|
| Asleep (ESP-IDF's count) | never | 71 % (71.6, 70.5) |
| Sleeps a second, and their length | – | 22, of 31 ms |
| Awake for a radio (Wi-Fi's or Bluetooth's lock held) | – | 14 % |
| Awake with a core running | – | 12 % |
| Radio front end (PHY) held, by either radio | 11.4 % | 12.2 % |
| Chip temperature, the last 3 minutes | 34.4 °C (34.8, 34.0) | 31.2 °C (31.1, 31.3) |
| I²C transactions a second (all to the power chip) | 12.8 | 9.6 |
| The UI worker / the frames / the button task, % of a core | 1.1 / 0.9 / 0.6 | 0.2 / 0.1 / 0.0 |
| Wi-Fi and Bluetooth | connected throughout | connected throughout |

**An hour of it** (65 minutes dark in one window, the same build and
board): 90,139 sleeps and 339 refused, asleep 70.8 % of the time; Wi-Fi
associated throughout with no disconnection, the same Bluetooth connection at
the end as at the start, no reset, the heap where it was (150 KB free, the
largest block 76 KB), and the screen lit at 60 frames a second afterwards.
The settings page was fetched from the LAN every 30 s meanwhile, with 10 s
for each: 74 of 108 came in time. For the first 51 minutes the network was
slow (3–9 s a fetch or more, and as slow in the minutes before the window,
awake); for the last 13 every fetch took 0.3–0.6 s, the chip asleep as
before.

**Again after the review's fixes** (the branch on the change before it as it
is now): a dark leg of 4 minutes slept 72 % of its window (22.5 sleeps a
second of 30.9 ms, 25 refused), and 25 minutes in one window 70 % (34,189
sleeps, 113 refused), with Wi-Fi associated throughout, the same Bluetooth
connection, no reset and the heap where it was. Once in those 25 minutes a
pin woke the chip and the screen was lit for 15 s (the display's and the
audio path's locks were taken once more, for 15.5 s), then went dark and the
chip slept on: a report from the touch chip, as far as the counters can
tell, with nobody known to have been at the board. Nothing was uploaded (the
heap's lowest mark did not move).

**With the setting** (9 December 2026, bring-up builds of the head that has
Battery saver; dark, in `sleep window`s on the Mac's cable, on Wi-Fi with the
Mac connected over Bluetooth throughout). The setting was switched by the
bring-up console: `ui saver`, which leaves the worker the job the switch on
the device leaves, so it is stored and the state machine applies it; with a
delay, it arrives in the dark, as a save from the settings page can. No
restart between any two rows:

| Battery saver | Asleep | Sleeps | The UI worker / the frames / the button task / the touch task, % of a core |
|---|---|---|---|
| Off, as a device that updates has it; 90 s dark | never: the lock held, not quiet | 0 | 1.3 / 1.0 / 0.7 / 0.5 (the change before this one: 1.1 / 0.9 / 0.6 / 0.5) |
| Switched on, then dark for 120 s | 68 % of the window (81.6 s) | 2,602 of 31.4 ms, 13 refused | 0.2 / 0.1 / 0.0 / 0.3 |
| Switched off in the dark, 41 s into a window of 120 s | 28.9 s, 70 % of the 41 s before the switch; none after | 938 | – |
| Switched on in the dark, 41 s into a window of 120 s | none before the switch; 56.8 s, 72 % of the 79 s after | 1,771 | – |
| Switched off, then dark for 120 s | never | 0 | 1.3 / 1.0 / 0.6 / 0.5 |

The log has the gate's own line (`Battery saver on: the chip may sleep while
the screen is dark`) 21 ms after the worker began to store the setting. Restarted with the setting stored on, the gate had
it on from the start; the heap at Ready was the same with it on and off
(157 KB free, the largest block 84 KB, in this bring-up build with no
measuring code in it), and the lit frames were where they were (listening
15.65 ms, transcribing 4.91, Settings 14.02; 60 a second, none missed). Not
tried: a tap on the device's own switch outside demo mode
(the switch was tapped in demo mode, where nothing is stored), and a save of
the setting from the settings page to this board, which needs its PIN: the
page's part is tested against the mock device, exact bodies included.

After a second review the same was done with the delayed `ui saver` storing
exactly as a page save does (the store written, the state machine told, the
screens not), in windows of 60 s: switched on 14 s into one, the chip slept
32.0 s, 70 % of the 45 s that were left; switched off 14 s into the next, it
slept 10.0 s, all of it before the change. And with the Battery saver screen
left open on the device, such a change turned its switch on, and off again:
the screens read the stored settings again whenever the state machine applies
them.

**The shipping build** has no console command to open a window with, and
with a computer on the cable it does not sleep: dark on the Mac's cable its
`diag` line reads `asleep 0% in 0 naps`. So a test build of it left the bus
by itself, as a pulled cable would have it (`tud_disconnect()`, and its
computer let go of as two readings without power do), with the cable's power
still there, as a charger's. Before the review, three times for two minutes:
it slept 85, 83 and 84 s of the 120. After it, four times for 75 s: it slept
46, 48, 48 and 42 s of the 67 that were counted, and the bus reported
nothing meanwhile (no reset, no request).

Each time it then came back onto the bus with the chip still sleeping, which
is what a computer turning up on that cable finds. Three times nothing else
was told to the gate: the Mac's reset of the bus was caught 0.31, 1.47 and
0.34 s later, the chip stayed awake from there, and the keyboard was
configured at 0.40, 1.57 and 0.40 s. (The second time the Mac's first try
fell into a sleep, and its next, a second later, was the one.) The fourth
time the cable's power was "noticed" half a second later as well, as for a
cable just plugged in: 1.46 and 1.59 s, the first try missed again before
that. The Mac had the keyboard and its console again every time. After each
round one reading of "no power" was fed in with the computer on: it kept the
keyboard.

The time not asleep is the radios' own (a Wi-Fi beacon every 102 ms,
Bluetooth's connection events a few times a second) and what each wake costs
around them. ESP-IDF sleeps only
when nothing is due for 8 ms (`CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP`, its
default at this tick rate without its sleep code in RAM); a prototype with 3
slept 76 % on this board. Whoever goes there by putting that code in RAM
(`CONFIG_PM_SLP_IRAM_OPT`): the sleep's callback and what it calls are in
flash (`on_wake()` in `sleep_gate.c`, `ui_touch_woke()`), which is right only
while that option is off, and would have to move too. They read nothing in
PSRAM. Wi-Fi's own power saving, which is most of that 14 %, was not changed
then; while quiet it is now (above: one beacon in twelve).

What else was tried or proposed for the dark screen and is not in the
firmware, each with its number and why it was set aside, is listed in one
place: [PERF_REPORT.md, "Power: what was tried, measured, and set
aside"](../PERF_REPORT.md#power-what-was-tried-measured-and-set-aside).

## Internal RAM

Internal RAM is the pool this board runs out of first. The display's DMA
buffers, the Wi-Fi driver, the Bluetooth controller and every task stack all
come out of it, and on the S3 any code left in IRAM is carved from the same
SRAM. What keeps it in hand:

- **Statics in PSRAM.** `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` lets
  zero-initialised statics live in PSRAM, which moves the `.bss` of lwIP and
  the Wi-Fi libraries there by itself. `main/linker.lf` moves those of the
  screens, the beeper's tones, the settings page, the settings store and the
  state machine there too (about 28 KB; the file says why each is safe there).
  Only `.bss` moves, so the screens declare their drawing items as `Item`, whose
  constructor keeps them out of `.data` (`main/ui/ui.cpp`). The Settings lists'
  items, some 15 KB each, are allocated in PSRAM too.
- **lwIP's buffers and Wi-Fi's dynamic ones in PSRAM**
  (`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`). Wi-Fi's static DMA buffers are not:
  `esp_wifi_init()` takes 65 KB of internal RAM, most of it 16 receive and 16
  send buffers of 1.7 KB. Eight send buffers would give 13.9 KB back, but with
  the 64 KB TCP send buffer an upload then runs 8–10 % slower (measured on a
  quiet network, `sdkconfig.defaults`), so they stay at 16. The receive ones
  stay too: with PSRAM the block-ack window must be at least 16, and the static
  receive buffers at least the window.
- **Task stacks in PSRAM** for the tasks that never touch flash: Halo's frame
  and touch tasks (`components/halo/patches/0008`), and `hid_type`, `button`,
  `orient`, `diag` and `beeper` (`main/psram_task.h`): 25.5 KB. A flash operation
  turns the cache off, and PSRAM with it, so a task with its stack there must
  never start one (NVS reads included). One started by another task is safe,
  as both cores' schedulers are held while it runs. The state machine, the UI worker,
  the NimBLE host and the settings page write NVS, and the recorder is the
  5 ms loop: their stacks stay internal.
- **A lean display engine.** Halo draws on one core, with two 11.8 KB DMA band
  buffers rather than three: one being drawn while the other goes out. A second
  drawing core would mean a helper task on core 0, the radio's core. The frame
  task waits for its half of every band with no timeout, so a busy Wi-Fi or
  Bluetooth stack would freeze the screen.
- **Code out of IRAM:** the BLE controller (`CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY`)
  and Wi-Fi's fast paths (`CONFIG_ESP_WIFI_IRAM_OPT=n`,
  `CONFIG_ESP_WIFI_RX_IRAM_OPT=n`). A keyboard sends a few reports a second,
  and the only bulk transfer is one clip upload per dictation. Also Halo's
  drawing primitives the screens never or seldom draw (ring, rectangle, arc,
  mask, image: `components/halo/patches/0007`), the SPI master driver's
  interrupt path (Halo uses the driver only at start-up, then drives SPI2
  itself), and the octal flash chip's driver (the flash is quad).
- **Nothing idle that nobody uses:** the FreeRTOS timer task is off (everything
  uses `esp_timer`), and the USB console's CDC endpoint and receive buffers are
  64 bytes, one full-speed packet.
- **NimBLE and mbedTLS allocate from PSRAM**, and TLS frees its handshake
  buffers between requests.

Measured on the device in setup-hotspot mode with Bluetooth on: about 60 KB of
internal heap free, largest block 31 KB. The boot log prints the internal heap
after the display comes up, and what Bluetooth took.

The CPU runs at 240 MHz while the screen is lit and at 80 MHz while it is
dimmed or dark (`main/ui/ui_power.h`). Halo's own clock scaling, which writes
the clock registers directly, lowers it after 30 frames with nothing drawn
(with the panel asleep, at the first) and raises it before any frame it draws. Whatever lights the screen raises it
first, and BOOT and PWR raise it before their tone (`ui_full_speed()`). While
the screen is lit, Halo never touches it, so an upload or typing under a lit
screen runs at full speed.

Both clocks come from the PLL, so the switch moves nothing else:

- the APB clock stays at 80 MHz (SPI, UART, the watchdogs);
- I2C counts the crystal, and I2S the PLL's 160 MHz;
- the FreeRTOS tick and `esp_timer` count the systimer (crystal);
- flash and PSRAM keep their speed (the S3 changes it only for a crystal CPU
  clock);
- `esp_rom_delay_us()` is rescaled with the switch.

Those are the registers ESP-IDF's own frequency scaling writes when it moves
between 240 and 80 MHz (`esp_pm/pm_impl.c`, `do_switch()`), with the radios
running. And 80 MHz is a CPU clock ESP-IDF supports with Wi-Fi and Bluetooth on
(`CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_80`; its Wi-Fi power-save example's default
maximum).

When the switch comes is not ESP-IDF's, though. Its scaling holds the maximum
while either core runs anything (it lowers the clock once both are idle, and
raises it in the interrupt that ends an idle), so no busy-wait ever spans a
switch. Here the clock moves when the screen dims or lights (on core 1),
whatever core 0 is doing. A busy-wait that spans the switch and counts CPU
cycles (`esp_rom_delay_us()`: the switch updates its rate, not the end a wait
already counts to) ends up to three times early on 80 → 240 MHz, or up to three
times late on 240 → 80.

**Residual risk:** a driver whose short busy-wait is a timing requirement (a
radio's, on core 0, say) could have it cut short when the screen lights. It has
not been seen: 72 forced switches in a review and a 190-minute soak (uploads,
Bluetooth, the settings page, NVS writes) went without a fault. Making it safe
would take switching at a moment no such wait is under way, which nothing here
can know.

ESP-IDF's power management is on for the light sleep alone (above), and
configured so that it never switches the clock: Halo switches the CPU clock
itself and drives the display's SPI and DMA registers directly. FreeRTOS ticks
at 1 kHz, because Halo's frame pacing and DMA timeouts are a few ticks long.

## The vector unit (PIE)

The S3's cores have a SIMD extension, PIE: eight 128-bit registers (`q0`-`q7`),
16-byte loads and stores, and lane-wise integer arithmetic (8- and 16-bit
multiplies, no 32-bit multiply, no float lanes). Nothing uses it on its own:
GCC (esp-15.2) never emits it, no ESP-IDF code in the image uses it, and
`memcpy` and `memset` are the ROM's 32-bit loops. Halo uses it, in inline
assembly, for two loops that only move memory (`components/halo/patches/0012`):
clearing a band and turning it 180° for the Upside down rotation, each about
three times as fast as the plain loop; `bench pie` checks both against the
plain loops on the board. The rest of drawing is float maths and 32-bit
products, and the level stage is float too: PIE has nothing to offer them.

FreeRTOS treats the unit as coprocessor 3 and saves it lazily, like the FPU: a
task switch disables it, and the next task that uses it traps once while the
registers change owner (`_xt_coproc_exc`, `components/xtensa/xtensa_vectors.S`
in ESP-IDF; the save area is already on every task's stack). Any task may use
it; an interrupt handler may not. With `CONFIG_FREERTOS_FPU_IN_ISR` off, the
trap panics there, and while the interrupted task holds the unit there is no
trap at all: the handler would overwrite that task's registers. For the same
reason `memcpy` must not become a PIE copy (2.5 times faster on a band), as
interrupt handlers call it.

The lazy save covers a switch that an interrupt makes: preemption, and the
kernel's blocking calls, which also switch through one. A task's own
`taskYIELD()` (`vPortYield`) saves nothing of the unit: its registers are
caller-saved. GCC has no names for them either, so an inline assembly statement
cannot list them as clobbered. Each statement in the patch therefore loads what
it uses and leaves nothing in the registers for the next.

## The accelerometer

**The QMI8658 keeps its state across an ESP32 reset.** Until it is soft-reset
at boot (`0x60` ← `0xB0`, in `main/orient.c`), every sample can read 0, 0, 0.
The component's own `qmi8658_reset()` does not do this: it writes `0x80` to
CTRL1, which selects 3-wire SPI rather than resetting anything.

Held upright (the panel's native portrait frame), it reads +1 g on X, and −1 g
on X turned 180°. Automatic rotation acts only on a clear reading along X held
for three samples; lying flat or on its side (gravity along Y), the screen
stays as it was.

**It runs only while Rotation is Automatic.** In the other modes both its
sensors are off (CTRL7 = 0: about 15 µA instead of 133 µA at 62.5 Hz, the
configuration kept) and nothing reads it. Switched on, its first good sample
takes 3 ms plus three samples (51 ms); the first read comes a 200 ms poll later.
While the board is quiet (the screen dark, the chip free to sleep) it is read
once a second instead of five times: a turn is then followed after three
seconds, and from the moment the screen lights as fast as ever (0.6 s).

## USB, the console, and reflashing

The single USB-C port is wired **directly to the S3's native USB pins**
(GPIO19/20) through 22 Ω series resistors. There is **no CH343/CP2102 UART
bridge** anywhere on the board. That is what makes USB HID possible at all.

It also means the USB-Serial-JTAG controller and the USB-OTG controller share
one PHY. Once `hid_kbd_start()` installs TinyUSB to become a keyboard, the PHY
belongs to the OTG controller, for the rest of that boot:

**The console moves.** Every log line before that call arrives on the
USB-Serial-JTAG port you flashed from. Everything after arrives on the
composite CDC interface, because `tinyusb_console_init()` redirects it. The
device re-enumerates at that moment, so your monitor will drop; reattach it to
the new port. This is why TinyUSB is the *last* thing boot does.

**Reflashing asks the device.** esptool can no longer reset the board into the
ROM bootloader over USB, because the port it would talk to is a keyboard, and
there is no RESET button (`CHIP_PU` is driven by the AXP2101's `PWROK`). So
`tools/flash.sh` (through `tools/update_mode.py`) writes one line to the
keyboard's console, `vocakey update` (`core/updreq.h`). The device asks on its
screen (`main/ui/ui_update.h`), and only a tap on **Restart** acts on it.

On that tap, the UI worker leaves Wi-Fi. Then
`hid_kbd_restart_to_bootloader()` takes the keyboard off the bus, gives the USB
PHY back to USB-Serial-JTAG (TinyUSB had switched it to USB-OTG with
`sw_usb_phy_sel` and `sw_hw_usb_phy_sel` in `RTC_CNTL_USB_CONF_REG`, which a
restart leaves as they are), sets `RTC_CNTL_FORCE_DOWNLOAD_BOOT` in
`RTC_CNTL_OPTION1_REG` and restarts. The ROM bootloader then comes up as
`303a:1001`, as if BOOT had been held.

It waits there until something flashes it (`flash.sh` ends with a watchdog
reset, which starts the new firmware) or the power goes. The screen keeps its
last frame meanwhile, "Restarting into update mode" with **To cancel, hold
PWR** under it: the ROM does not drive the panel, whose power stays on, and no
firmware runs to read a button. If you tap Restart and no flash follows, hold
PWR until the board switches off, and switch it on again.
The power chip does that whatever the chip is running, and a power cycle
clears `RTC_CNTL_FORCE_DOWNLOAD_BOOT`.

The computer can only ask, on purpose: a computer allowed to restart its
keyboard into the bootloader could flash it with firmware that types whatever
it likes into the next computer it is plugged into. (Except at power-on: until
`hid_kbd_start()` the port is USB-Serial-JTAG, whose reset lines can put the
chip into the bootloader, as esptool does with a bring-up build. Only an eFuse
closes that, and it would close this way of flashing too.) The owner can switch the
question off (**Update firmware without asking**: Settings → Updates, or the
settings page), and the UI worker then restarts at once. It reads that setting
from the store for each request, so switching it off takes effect at once.

With firmware from before the question, or a board that does not start, force
the ROM bootloader with the buttons. They do not reset the board while the
firmware runs: BOOT is hold-to-talk and a tap of PWR is Undo. BOOT (GPIO0) picks
the ROM bootloader only as the chip comes up, so switch the board off and hold
BOOT while it comes back on:

    hold PWR until the screen goes dark, then
    hold BOOT, tap PWR (or unplug/replug USB-C), release BOOT

Then flash. The browser installer asks too, when the port picked is the running
keyboard: it sends the same line (`web/src/lib/installer.ts`), and goes on with
the bootloader's port once the device has restarted. `tools/flash.sh` passes
`--after watchdog-reset`: a USB-Serial-JTAG reset is only a *core* reset and
does not re-sample the strapping pins, so without it the chip can get stuck in
download mode. The browser installer gets out the same way. ESP Web Tools would
end a successful install with that RTS reset, so the site puts
`web/src/lib/install-reset.ts` in its place. It arms the same RTC watchdog, set
to fire about three seconds later: the installer still reopens the port to say
the install is complete, and the board starts its new firmware just after. A
failed install keeps the RTS reset, so the board stays in its bootloader and the
installer can try again.

**What a flash writes.** `tools/flash.sh` writes what `idf.py flash` would:
the parts `build/flash_args` lists, each at its own offset. They are the
bootloader at 0x0, the partition table at 0x8000, a blank otadata at 0xF000
(so the bootloader starts the app in `ota_0`) and the app at 0x20000. The
browser installer writes the same four, and CI holds them to
`build/flash_args` and `partitions.csv` (`tools/web_firmware.py`). Nothing
goes between them, so the settings in NVS (0x9000–0xEFFF) survive an update.
The installer's **Erase device** box erases the whole chip first. The site
also has the four as one merged image, for other flashers; written at 0x0, it
blanks NVS with the padding between the parts.

**The shipping build takes no console input** but the one line above. Halo has
commands for taps, swipes and screenshots, but on the shipping build the
console is the keyboard's own CDC interface, and any computer it is plugged
into could drive the screen and read it, the settings PIN included. So input
there is ignored (`halo_serial_in` in `main/ui/ui.cpp`); `hid_kbd.c` reads it
only for the request, and drops the rest.

**The bring-up build** skips all of this. `sdkconfig.bringup` leaves the USB
keyboard out, so the USB-Serial-JTAG console survives the whole run: esptool
resets the board into the bootloader by itself, and Halo accepts its commands.
Transcripts go out over Bluetooth only, and are logged when no computer is
connected.

    tools/idf.sh -B build-bringup -DSDKCONFIG=build-bringup/sdkconfig \
        -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bringup" build
    BUILD_DIR=build-bringup tools/flash.sh

`tools/halo.py` sends those commands and turns `shot` into a PNG; the `ui`
command (`main/ui/ui_debug.h`) shows the screens in states the hardware is not
in.

**A crash loop does not leave the board stuck.** Halo counts crash resets in
RTC memory, and clears the count once the board has run for five seconds.
After two in a row it starts once in safe mode, without the display and the
touch screen, and the log names the start-up stage that crashed. The firmware
then makes the I²C bus itself (`board_i2c_create`), so the power chip, the
microphone, the tones, the BOOT button and the radios still work: BOOT still
dictates, with no screen. The PWR key is read by Halo's touch task, so it does
nothing in that start (holding it still powers the board off: that is the
chip's own). The start after that is a normal one again
(`0003-safe-mode-one-start.patch`). Without that patch, a fixed firmware would
keep starting in safe mode until the power was cut, because `tools/flash.sh`
restarts the board with a watchdog reset, which Halo counts as a crash.
