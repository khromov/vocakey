# Hardware: Waveshare ESP32-S3-Touch-AMOLED-1.8 (V2)

## Which board

Waveshare ships **two different boards under one product name**. They share
every pin and differ in the panel and the touch controller:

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
stay up, and the chip itself does not sleep.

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
the clock registers directly, lowers it after 30 frames with nothing drawn and
raises it before any frame it draws. Whatever lights the screen raises it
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

ESP-IDF power management stays off, because Halo switches the CPU clock itself
and drives the display's SPI and DMA registers directly. FreeRTOS ticks at
1 kHz, because Halo's frame pacing and DMA timeouts are a few ticks long.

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
