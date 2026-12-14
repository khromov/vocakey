# The board's power floor, and what each switch above it costs

A survey on the owner's board (Waveshare ESP32-S3-Touch-AMOLED-1.8 V2), 13 December 2026, against `main` at
`b68970d`. It starts from the lowest the board can go and adds one chip, one sleep option or one radio at a time,
each measured at the owner's USB meter while the board rests. It changes nothing in the firmware: what is worth
doing is ranked at the end, and each of those is a change of its own.

Every number is labelled: [measured] on this board in this survey, [datasheet] a vendor's figure, [estimate] worked
out, with its basis. Watts are at the meter, on the 4.8 V the Mac's port gives, unless a line says otherwise.

## Summary

- **The floor is 7.6 mW** [measured]: the ESP32-S3 in deep sleep and every other chip at its lowest. That is the
  power chip, its two converters, the resistor the PWR key hangs on (3.5), and leakage.
- **`main` at rest is 78.6 mW** [measured; median of five 2-minute windows, 72.1-86.8]: dark, Battery saver on,
  Wi-Fi at one beacon in three, the Mac connected over Bluetooth, the amplifier on as `main` has it.
- **Where the 71 mW between them go** [measured, each step below]:

  | | mW |
  |---|---|
  | The Bluetooth link: its wake-ups, 4.2-11 a second against the 2.9 it needs, each extra one about 2 mW | 19 (13-27) |
  | The 40 MHz crystal, kept running in every light sleep for Bluetooth's sleep clock | 18.4 |
  | The speaker amplifier, on in the dark (`main`; draft #33 switches it off) | 15.8 |
  | Wi-Fi associated, one beacon in three | 10 |
  | The ESP32 in light sleep rather than deep sleep | 3.6 |
  | The firmware's own wake-ups while quiet (8.5 a second: the PWR poll, the state machine's tick, a frame) | 2.7 |
  | The panel in Sleep In rather than deep standby | 1.1-1.3 |
  | ALDO1 on (the codec's analog rail and the microphone) | 0.9 |
  | The IMU, the touch chip's low-power scan, pin settings | under 0.2 |

- **The three biggest levers**, ranked with their costs in section 5:
  1. The amplifier off while quiet (#33): 15.8 mW.
  2. Bluetooth's crystal: 18.4 mW whenever the controller is up, **also with Bluetooth switched off on the device**,
     because the switch leaves the controller running (3.4). Shutting the controller down when the switch is off gives
     those 18 mW back to whoever doesn't use Bluetooth.
  3. Wi-Fi's listen interval while quiet, 3 beacons today: about -4 mW at 5 and -7 mW at 10, measured in the full
     firmware.
- **What is already right**: DCDC1 in its automatic PFM/PWM mode (forced PWM costs 24 mW), the 136 kHz RC as the
  slow clock, the touch chip's low-power scan in the dark (its full-rate scan costs 8.4 mW).
- **What doesn't matter here**: PSRAM half-sleep, the flash's deep power-down, the pins' sleep configuration,
  `CONFIG_ESP_PHY_MAC_BB_PD`, Wi-Fi's minimum active time, its broadcast wait and its beacon-lost option. Each
  measured within the noise.

## 1. Method

**The meter.** The owner's FNIRSI FNB48P sits between the Mac's USB port and the board, and the Mac reads it over
its own HID link (`fnirsi_reader.py -c -d 0`: every sample, 100 a second, power as the mean of V × A per sample).
The port gave 4.78-4.82 V. Each leg streams the meter from a few seconds before the rest to a few after; the figure
is the mean from 10 s after the rest began to 5 s before it ended (105 s of 120), and the spread is that of its
10-second means.

**The rest is proved by the firmware, before and after every leg**, and a leg is discarded if any of these fails:

- **The charger idle**: the power chip's status read before and after (`0x01`: charge done, battery current
  standby; on `main`, `battery: ... not charging`), the gauge at 100 %. Every leg reported here passed both reads.
- **Deep sleep**: after the wake the firmware reads its reset reason (deep sleep) and its wake cause (the timer);
  nothing runs meanwhile. The 10-second means stay within ±0.2 mW.
- **Light sleep, the floor firmware**: ESP-IDF's power-management table (`esp_pm_dump_locks()`) before and after
  the window gives the time spent in the SLEEP mode: 120.0 s of the 120 for every radio-free leg that recorded it
  (all but the first two, whose draw matches the later ones within 0.04 mW). From the Wi-Fi option legs on, the
  firmware's own count of the window's sleeps, refusals and pin wake-ups too.
- **`main`'s firmware**: its `sleep` counters (sleeps, the share asleep, refusals, pin wake-ups), its `radio`
  counters (each radio's switch-ons and share on, the Bluetooth link's parameters, the host's traffic to the
  controller), the screen dark and the gate quiet before the window, and `IDLE_READY`, host up, Bluetooth
  connected around it.

Nobody touched the board. No touches were sent, no press was simulated, nothing was typed.

**How the board rests on the Mac's cable.** With a computer on its USB the board never sleeps, so every rest here
takes the console's USB pad off for a bounded time: `main`'s bring-up `sleep window 120` (the cable is then taken
for a charger's), and the same in the floor firmware's `ls 120`; or deep sleep with a timer wake (`ds 120`). Every
one ends by itself and the console comes back.

**What the reading includes.** The meter sees everything after the cable: the AXP2101's VBUS input stage and its
switching stage to VSYS (4.38 V here), DCDC1 (VSYS to the 3.3 V rail, in PFM at these loads), the RTC LDO and ALDO1,
and every chip. On battery the cell feeds VSYS directly through the BATFET (4.15 V, full), so the VBUS stage drops
out; the 3.3 V loads stay the same. How much lower a state is on battery was **not measured**: the AXP2101 has no
current ADC, and the cell cannot be put on the meter without opening the device. The differences between states
come from the 3.3 V side and carry over to battery, scaled by the input stage's efficiency, which was not
measured either.

**Repeats.** The deep-sleep states are steady (four floor legs over 40 minutes: 7.52-7.63 mW), so one leg each, with
the floor repeated through the run. The radios are not: every Wi-Fi and full-firmware state has 2-5 legs,
interleaved, and the tables give their medians and range.

**The two firmwares.**

- **The floor firmware**, written for this survey and kept local (section 7): an IDF 6.1.1 project with `main`'s
  flash, PSRAM, partition table and power-management settings, no Halo, no USB keyboard, a console on
  USB-Serial-JTAG, and a switch for every chip. It writes no flash: NVS is opened once, read-only, through a copy of
  its partition marked read-only, to read the Wi-Fi credentials; Wi-Fi keeps its settings in RAM and the PHY
  calibrates without storing. Variants of it differ in one sleep option each.
- **`main`'s bring-up build** for Bluetooth and the full firmware, with one local switch added to its `radio`
  command: `radio ble 0|1` (Bluetooth as the device's own switch does it, nothing stored) and `radio wifi 0|1` (a
  clean leave of the network, as PWR's power-off does, and back).

## 2. The ladder

From the floor up. Each row adds what it names to the row above, except where it says "instead". Rows 1-4 are the
floor firmware, rows 5-7 `main`'s bring-up build.

| # | State | mW at the meter | Difference | Evidence of rest |
|---|---|---|---|---|
| 1 | **The floor**: ESP32 in deep sleep; panel's power enable and reset low; touch chip in deep sleep; codec in standby and ALDO1 off; IMU's oscillator off; amplifier off | **7.6** (7.52-7.63, 4 legs) | | timer wake ×4, flat |
| 2 | ESP32 in light sleep instead (PM on, tickless, no radios, wired pins isolated) | **11.2** (11.18, 11.22) | +3.6 | asleep 120.0 of 120 s |
| 3 | `main`'s chips at rest: ALDO1 on, panel powered in Sleep In, touch low-power scan, IMU idle, amplifier on, wired pins kept as awake | **28.4** | +17.2 | asleep 120.0 s |
| 4 | The 40 MHz crystal kept on in the sleep, as Bluetooth's sleep clock needs | **46.8** | +18.4 | asleep 120.0 s |
| 5 | `main`'s full firmware, both radios off (Bluetooth by its switch, Wi-Fi left) | **49.4** | +2.7 | 8.5 sleeps/s, asleep 89.6 % |
| 6 | Wi-Fi associated, one beacon in three (Bluetooth still off) | **59.5** (59.1-60.1, 3 legs) | +10.1 | 10.6-11.1 sleeps/s, asleep 86.6-86.8 %; Wi-Fi 4.9 switch-ons/s |
| 7 | **`main` at rest**: the Mac connected over Bluetooth too | **78.6** (72.1-86.8, 5 legs) | +19.1 | 12.7-14.1 sleeps/s, asleep 70-78 %; Bluetooth 4.2-11.0 switch-ons/s |

For scale, the same board awake with the CPU idle and every chip at its floor [measured]: 66.3 mW at 40 MHz,
97.9 at 80 (`main`'s dark clock), 136.8 at 240.

## 3. Every switch tried

### 3.1 The chips, one at a time on the deep-sleep floor

The ESP32 in deep sleep, so that each chip's own draw stands alone; one 120 s leg each, against the floor's
7.6 mW. Back on together as `main` has them in the dark, they read 25.1 mW: within 0.5 mW of the sum of the
single rows.

| Chip, state | mW | Difference | Note |
|---|---|---|---|
| ALDO1 on, codec in standby (the microphone powered) | 8.52 | +0.9 | `docs/hardware.md` calls this "next to nothing" from the codec's datasheet; the microphone and the LDO are on the rail too |
| Panel powered, reset released: Sleep In, as after any reset | 8.68 | +1.1 | `main`'s dark state |
| Panel in deep standby (`0x4F`) | 7.41 | -0.2 | the same as its power cut |
| Touch chip, its low-power scan (`0xFE = 0`) | 7.66 | +0.1 | `main`'s dark state |
| Touch chip, full-rate scan (`0xFE = 1`) | 15.96 | **+8.4** | `main`'s lit state |
| IMU, oscillator on, sensors off | 7.62 | 0 | `main` unless rotation is Automatic |
| IMU, accelerometer at 62.5 Hz (`orient.c`'s rate) | 8.10 | +0.5 | Automatic rotation |
| Speaker amplifier on (GPIO46 held high) | 23.36 | **+15.8** | #33 measured 14 mW in the full firmware |

### 3.2 The ESP32 asleep, on the light-sleep floor (11.2 mW)

Chips at their floor, one sleep option at a time; variants of the floor firmware where the option is a build
setting. One leg each: the light-sleep floor repeated at 11.18 and 11.22.

| Option | mW | Difference | Cost |
|---|---|---|---|
| The wired pins kept as awake in the sleep (`main`'s `board_sleep_pins()`) instead of isolated | 11.19 | 0 | |
| The 40 MHz crystal on in the sleep (`esp_sleep_pd_config(ESP_PD_DOMAIN_XTAL, ON)`, what `CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP` does) | 29.30 | **+18.1** | Bluetooth's connection needs it on this board (below) |
| CPU powered down in light sleep (`CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP`) | 9.56 | **-1.6** | 16 KB internal RAM (`docs/hardware.md`) |
| The 8MD256 slow clock instead of the 136 kHz RC | 11.47 | +0.3 | |
| PSRAM half-sleep off (`CONFIG_PM_SLP_SPIRAM_HALFSLEEP_ENABLED`, on by default and in `main`) | 11.17 | 0 | |
| The flash in deep power-down in the sleep (`CONFIG_ESP_SLEEP_SET_FLASH_DPD`) | 11.19 | 0 | |

Not tried: the flash's power cut in light sleep (`ESP_PD_DOMAIN_VDDSDIO`), because the in-package PSRAM shares its
supply; and the leakage workarounds' pull-ups on the flash and PSRAM pins, which ESP-IDF says must stay without
external pull-ups (about 10 µA each [datasheet: ESP-IDF's own figure], under the meter's resolution anyway).

### 3.3 Wi-Fi, on the light-sleep floor

The floor firmware associated with the owner's access point (channel 6, RSSI -44 to -47, beacon interval
102.4 ms, DTIM period 1), chips at their floor, light sleep allowed, no Bluetooth. A listen interval is told to the
access point at the association, so each was joined anew; every leg ended still associated, with no disconnection
and no beacon timeout.

| Wi-Fi | mW, median (range, legs) | Over the floor | Sleeps a second | Asleep |
|---|---|---|---|---|
| Off (the light-sleep floor) | 11.2 | | | 100 % |
| Every beacon (`WIFI_PS_MIN_MODEM`, DTIM 1) | 40.5 (39.5-42.3, 5) | +29.3 | 10.6 | 81-85 % |
| One in 3 (`WIFI_PS_MAX_MODEM`, listen interval 3, `main`'s quiet) | 23.0 (21.7-24.7, 4) | +11.8 | 4.3 | 89-91 % |
| One in 5 | 18.0 (17.7, 18.2) | +6.8 | | 88-91 % |
| One in 10 | 16.1 (15.8, 16.4) | +4.9 | | 92-97 % |

Build options, each in its own variant, two legs every beacon and two at one in three, interleaved; against the
base's 39.5-42.3 and 21.7-24.7:

| Option | Every beacon | One in 3 | Cost |
|---|---|---|---|
| `CONFIG_ESP_PHY_MAC_BB_PD` (MAC and baseband powered down) | 39.0, 42.8 | 22.7, 23.5 | 4,152 bytes of internal heap with Wi-Fi alone [measured]; ESP-IDF gives 5.3 KB with Bluetooth too |
| `CONFIG_ESP_WIFI_SLP_DEFAULT_MIN_ACTIVE_TIME` 50 → 10 ms | 39.2, 42.5 | 22.3, 21.5 | |
| `CONFIG_ESP_WIFI_SLP_DEFAULT_WAIT_BROADCAST_DATA_TIME` 15 → 10 ms | 38.7, 42.0 | 23.2, 22.2 | |
| `CONFIG_ESP_WIFI_SLP_BEACON_LOST_OPT` | 41.9, 38.9 | 21.3, 21.8 | |

None moves the draw outside the base's own spread. The minimum active time and the beacon-lost option sit at the
low end at one in three (21.3-22.3 against a median of 23.0): if there is anything there it is about 1 mW, and it
would take many more legs to tell.

### 3.4 Bluetooth and the full firmware

`main`'s bring-up build, dark, Battery saver on for the gate, the Mac connected (interval 15 ms, latency 22,
timeout 2 s). Interleaved: full, Bluetooth off, Wi-Fi off, ...

| State | mW (legs) | Sleeps a second, asleep | Wi-Fi / Bluetooth radio switch-ons a second |
|---|---|---|---|
| Full: Wi-Fi one in three, the Mac connected | 78.6, 86.8, 82.2, 72.1, 78.3 | 12.7-14.1, 70-78 % | 4.9 / 4.2-11.0 |
| Bluetooth off by the device's switch (`ble_kbd_set_enabled(false)`) | 60.1, 59.1, 59.5 | 10.6-11.1, 87 % | 4.9 / 0 |
| Wi-Fi off (a clean leave) | 82.3, 68.7 | 8.4-9.2, 70-78 % | 0 / 11.7, 7.4 |
| Both off | 49.4 | 8.5, 89.6 % | 0 / 0 |

- **Bluetooth costs about 19 mW** while connected (78.6 against 59.5), and the figure follows the Mac. Across the
  five full legs the draw rises 2.0 mW for every extra Bluetooth wake-up a second (72.1 mW at 4.2 a second, 86.8 at
  11.0); at the link's own 2.9 a second it would be about 71 mW [estimate, the same fit]. The excess over the
  link's 2.9 events a second is the wake-ups at the very next connection event that `PERF_REPORT.md` traces to the
  Mac's channel map updates; this survey did not try to change the Mac.
- **The device's own Bluetooth switch leaves 18 mW behind.** With it off, the board reads 59.5 mW: the light-sleep
  floor with `main`'s chips and the crystal on (46.8), plus the firmware's wake-ups (2.7) and Wi-Fi (10). The
  controller stays initialised, and ESP-IDF keeps the crystal powered in every sleep for as long as it is
  (`CONFIG_BT_CTRL_MAIN_XTAL_PU_DURING_LIGHT_SLEEP`). On the floor firmware that crystal alone is 18.1 mW (3.2).
- **Wi-Fi off looks like no saving in the raw numbers** (82.3 and 68.7), because Bluetooth woke more in those two
  legs (11.7 and 7.4 a second). Against the fit at those rates it saved 6.6 and 11.7 mW, and the Bluetooth-off rows
  give 10.1 (59.5 against 49.4): about 10 mW for Wi-Fi at one in three, close to the floor firmware's 11.8.
- **The controller's other sleep options.** The sleep clock is the only one left. The board has no 32 kHz crystal
  (`PERF_REPORT.md`), and ESP-IDF says its 136 kHz RC must not be used for a connection
  (`CONFIG_BT_CTRL_LPCLK_SEL_RTC_SLOW`: "don't select this option in scenarios such as BLE connection state"). Not
  tried, so the owner's pairing was never at risk; modem sleep is already on.

**Wi-Fi's listen interval in the full firmware.** `main`'s bring-up rebuilt with
`CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS` at 10, then 5, each flashed after a clean leave of the network, and checked
to tell the access point its interval at the association. Each leg is set against the five interval-3 legs at its
own Bluetooth wake-up rate (the 2.0 mW per wake-up fit above), because the Mac moved more than the interval did:

| Listen interval | mW | Bluetooth switch-ons a second | Against interval 3 at that rate | Wi-Fi switch-ons a second |
|---|---|---|---|---|
| 3 (`main`) | 78.6, 86.8, 82.2, 72.1, 78.3 | 4.2-11.0 | (the fit) | 4.9 |
| 5 | 77.6, 78.3 | 8.6, 7.7 | -5.0, -2.6 | 3.7 |
| 10 | 67.3, 73.0, 75.0 | 6.3, 6.6, 8.3 | -10.7, -5.8, -7.1 | 2.8 |

So about **-4 mW at 5 and -7 mW at 10** [measured, 2 and 3 legs]: in line with the floor firmware's -5 and -7.
Wi-Fi stayed associated, Bluetooth connected and the screen dark through every leg; no disconnection was logged.

### 3.5 The power chip (AXP2101)

All on the deep-sleep floor (7.6 mW), each written, read back, and restored after the wake, then read back again:

| Setting | mW | Difference |
|---|---|---|
| As found: DCDC1 3.3 V (`0x82 = 0x12`), automatic PFM/PWM (`0x81 = 0x00`) | 7.6 | |
| DCDC1 forced PWM (`0x81` bit 2) | 31.51, 31.49 | **+23.9** |
| Forced CCM (`0x80` bit 6) | 7.62 | 0 |
| DCDC1 at 3.2 V (`0x82 = 0x11`) | 6.94, 6.91 | **-0.7** |
| ALDO1 on (`0x90` bit 0; section 3.1) | 8.52 | +0.9 |

In the full firmware DCDC1 at 3.2 V read 83.6 and 77.5 mW: +1.4 and -0.4 against the Bluetooth-rate fit in 3.4,
inside the ±3 mW those legs scatter by. Read back as `0x12` after each.

- **The voltages, and why 3.2 V and no lower.** Everything but the codec's analog side, the microphone and the RTC
  hangs on DCDC1 (schematic: VCC3V3 to the ESP32, the flash, the in-package PSRAM through VDD_SPI, the panel's VCI
  and VDDIO, the touch chip, the codec's digital side, the amplifier, the IMU, the expander, the card slot). The
  tightest minimum on it is 3.0 V: the ESP32-S3 and its 3.3 V flash and PSRAM supply, and the NS4150B
  [datasheet]; the flash and touch chip take 2.7 V, the rest less. The AXP2101's DCDC is ±3 % [datasheet], so 3.2 V
  is 3.10 V at worst, 0.1 V above that minimum; 3.1 V could be 3.01 V, with no margin, and was not tried. The
  panel module's own range is not in any public datasheet found. ALDO1's voltage was not changed: the microphone's
  level depends on it, and in standby it has nothing to save.
- **The rails that feed nothing** were left as found, all off (`0x90 = 0x01`, ALDO1 alone; DCDC2-4 off). On this
  board BLDOIN and VIN2-4 are not connected and ALDO2-4, DLDO1-2 and CPUSLDO go nowhere, so switching them on can
  only add their own quiescent current, and an LDO with nothing on its output may not even be stable. Not
  measured.
- **Two resistors draw from the rails all the time** [estimate, from the schematic]. The PWR key's inverter: while
  PWR is up its transistor conducts, and R11 (10 kΩ to 3.3 V) carries 0.33 mA, about 1.1 mW at the rail, read as
  `EXIO4 = 0` at every look. And the power chip's interrupt line: open-drain, pulled up by RP5 (10 kΩ to the RTC
  LDO, 1.8-3.3 V by the chip's fuses) and the expander's input. It is low whenever an enabled interrupt flag is
  set, and **`main` never clears most of them**: as found, `0x48 = 0x10` (the gauge's new SOC), `0x49 = 0xA0` (VBUS
  and battery inserted), `0x4A = 0x30` (charge done), all enabled (`0x40 = 0xFE`, `0x41 = 0xFF`, `0x42 = 0x5F`),
  the line low (`EXIO5 = 0`). Halo clears only the PWR key's four flags in `0x49`. Cleared by hand (write 1 to
  clear) the line went high, and was still high three hours later. Held low it carries 0.18-0.33 mA from the RTC
  LDO, about 0.8-1.5 mW at the meter [estimate]. The floor in this report has the line released; it could not be
  put back without an interrupt event, so its cost was not measured. (Measured since, in #36: about 2 mW; section
  5, item 4.)

**Restored.** Every register written was read back as found after its leg: `0x80 = 0x01`, `0x81 = 0x00`,
`0x82 = 0x12`, `0x90 = 0x01`. At the end, before the listening build went back on, 44 registers read through
`main`'s own `power reg` (the chip ID, the power-on and power-off settings, the under-voltage settings, the ADC,
the interrupts, the charger's, the gauge's, every DCDC and LDO) were all as found, except the three interrupt
status registers, which this survey cleared to `0x00` (status, not settings: they set again at the next such
event).

One slip: a misformed read sent `power reg 34 03 10 12 ...` as one line, twice, which Halo's power lab takes as a
write of `0x10` to register `0x03`, the chip ID. That register is read-only and read `0x4A` after each, as before.

## 4. How far `main` is from the floor

`main` at rest, 78.6 mW, is about ten times the floor. In the order of the ladder:

| Step | mW | Of the 71 above the floor | Can it go? |
|---|---|---|---|
| The Bluetooth link | 19 (13-27) | 27 % | About 8 of it is the Mac's channel map updates (3.9 wake-ups a second above the link's 2.9); not from the firmware |
| The crystal, for Bluetooth's sleep clock | 18.4 | 26 % | Not while connected (no 32 kHz crystal); yes when Bluetooth is off |
| The amplifier | 15.8 | 22 % | Yes: #33 |
| Wi-Fi at one beacon in three | 10 | 14 % | Partly: a longer listen interval, -4 to -7 (3.3, 3.4) |
| Light sleep rather than deep sleep | 3.6 | 5 % | Only by a standby the device does not have |
| The firmware's own wake-ups | 2.7 | 4 % | `PERF_REPORT.md` measured the shared grid at 0 ± 2 mW |
| The panel's Sleep In | 1.2 | 2 % | Deep standby, at about 300 ms more to light the screen [estimate] |
| ALDO1 | 0.9 | 1 % | Not without the microphone's slow settling (`docs/hardware.md`) |
| The rest (IMU, touch scan, pins) | under 0.2 | | |

## 5. Recommendations, ranked

By saving against cost and risk. "Owner's call" marks those that change what the device does.

1. **The amplifier off while quiet** (draft #33). **-15.8 mW** on the floor [measured], 14 mW in the full firmware
   (#33) [measured]. Cost: no RAM; a press out of the dark gets its tone about 195 ms after the press instead of 15,
   and its clip begins at 292 ms instead of 112 (`docs/hardware.md`). Risk low, drafted and measured. **Owner's
   call** (pending).
2. **Shut the Bluetooth controller down when Bluetooth is switched off.** **About -18 mW** for everyone who keeps
   it off [estimate from two measurements: the crystal costs 18.1 mW on the floor, and the board with the switch
   off reads 59.5 mW, what it reads with the crystal still on]. The switch today drops the link and stops
   advertising, and leaves the controller, and with it the crystal, up. The change: release the controller
   (`esp_bt_controller_disable()`/`_deinit()` with NimBLE stopped, or at least its request for the crystal) when the
   switch goes off, and start it again when it goes on. Cost: a second or two to bring the stack up again at the
   switch [estimate]. Risk: medium, in the code that owns the pairing, so it needs a careful test that the bond
   survives (it lives in NVS and is not touched). Nothing changes for anyone with Bluetooth on. Not a behaviour
   change, but the owner's say all the same, because it touches the Bluetooth stack.
3. **Wi-Fi listens to fewer beacons while quiet** (`CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS`, 3 today). **About -4 mW
   at 5, -7 mW at 10** in the full firmware [measured; 2 and 3 legs, each against the interval-3 legs at its own
   Bluetooth rate]; -5 and -7 on the floor firmware [measured].
   Cost: no RAM; the access point holds a packet for the device up to 0.5 s (5) or 1 s (10) instead of 0.3 s, so the
   settings page's first answer and a ping come that much later while the device sleeps; and an access point may
   handle a long listen interval worse (`PERF_REPORT.md`: at 10 the beacon timeout has six chances, not twenty).
   Here 0 disconnections and 0 beacon timeouts in every leg at 5 and 10. **Owner's call**; 5 is the gentler step.
4. **Clear the power chip's interrupt flags** that nothing reads (`0x48`, `0x4A`, and `0x49`'s upper bits), at
   start and when they set, or mask them in `0x40`-`0x42` (leaving `0x40` bit 0, `pmic.c`'s power-on mark, alone).
   About **-2 mW** [measured since, in #36; this survey had no reading for it and estimated -1 mW]. Cost: a few
   I²C writes; no behaviour change. Risk low.
   **#36** is this item: the unread sources masked and their flags cleared at every start (`core/pmicirq.c`). Its
   reading, in the full firmware: the lowest 1 s average 1.8-3.2 mW lower with the line let go, in each of four
   interleaved pairs of 240 s legs. On this board a source that is masked still sets its flag, and the flag does
   not pull the line.
5. **The panel in deep standby instead of Sleep In while dark.** **-1.2 mW** [measured]. Cost: a hardware reset and
   the whole set-up at every wake, about 300 ms more before the screen shows [estimate: Halo's reset path is 20 +
   20 + 150 + 120 ms plus the registers], and a full redraw. **Owner's call**; small.
6. **The CPU powered down in light sleep.** **-1.6 mW** while asleep [measured], about 1.2 mW at `main`'s 75 %
   asleep [estimate]. Cost: 16 KB of internal RAM [measured, `docs/hardware.md`], the pool the board runs out of
   first. Not recommended unless RAM is found elsewhere.
7. **DCDC1 at 3.2 V.** **-0.7 mW** on the floor [measured]; not visible in the full firmware's noise. Cost: none
   in RAM or behaviour; the margin to the ESP32's 3.0 V minimum shrinks from 0.2 to 0.1 V worst case, the setting
   outlives a reflash (the power chip keeps it until it loses all power), and a bad value can stop the board. Not
   recommended: too little for that risk.

**Keep as is**: DCDC1's automatic mode (forced PWM +24 mW), the 136 kHz RC slow clock (8MD256 +0.3 mW), the touch
chip's low-power scan in the dark (full rate +8.4 mW), PSRAM half-sleep on (no difference measured). **Not worth
doing**: `CONFIG_ESP_PHY_MAC_BB_PD` (no measurable saving for 4-5 KB of internal RAM), the Wi-Fi sleep timings and
beacon-lost option, the flash's deep power-down, ALDO1 off in the dark (0.9 mW against the microphone's settling).

## 6. Not tested, and why

- **Anything on battery.** The meter is on the cable; the cell cannot be reached without opening the device, and
  the AXP2101 measures no current (section 1).
- **The power chip's interrupt line held low**: cleared once, it stayed released, and setting it again needs an
  interrupt event (a cable, a charge ending). Its cost is the estimate in 3.5. Measured since, in #36 (section 5,
  item 4).
- **Bluetooth's sleep clock from the 136 kHz RC**, and anything else that could drop the link or the pairing.
- **The panel lit, and audio running**: this survey is of rest states.
- **DCDC1 below 3.2 V, other rails' voltages, and the unconnected rails switched on** (3.5).
- **The flash and PSRAM speeds**: they only act while the chip is awake, and at rest it sleeps; light sleep with
  every chip at its floor already sits 3.6 mW above deep sleep, of which the CPU power-down is 1.6.
- **More legs of the Wi-Fi build options**: two each showed nothing outside the base's spread; settling a 1 mW
  question would take ten or more.
- **One reading unexplained**: the very first deep sleep after the floor firmware came on (30 s, ALDO1 on) read
  13.9 mW, declining through it, against 8.5 for the same state in the ladder six minutes later. Nothing in
  the ladder depends on it; it looks like something settling after the listening build was stopped mid-run.

## 7. The experimental firmware, and the data

The floor firmware is about 750 lines of C (`floor.c`) and stays local, not in this branch. Its console:

- `axp`, `axp w R V` (only `0x80` bits 1-3 and 6, `0x81` bits 2-7, `0x82` at `0x11` or `0x12`, `0x90`, `0x91`
  bit 0; it refuses anything else, and refuses to write at all unless the chip ID reads `0x4A` or `0x47`),
  `axp clear`, `chg`;
- `exio`, `panel cut|on|deep|out|in` (commands on one line, `0x02 00 cmd 00`, over SPI), `touch full|lp|deep`,
  `codec standby` (`main`'s standby, write for write), `imu off|idle|acc`, `amp 0|1`, `i2c r|w`;
- `pins iso|keep`, `xtal 0|1`, `cpu MHZ`, `ls S` and `aw S` (a window with the USB pad off, asleep or awake),
  `ds S [hold]` (timer-bounded deep sleep), `win`, `stat`, `locks`;
- `wifi on [LI]|off|ps none|min|max|li N|stat` (credentials read-only from NVS, settings in RAM, a clean leave
  before every flash).

Its partition table is byte-for-byte `main`'s. The variants added one line each to `sdkconfig.defaults`:
`CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP=y`, `CONFIG_RTC_CLK_SRC_INT_8MD256=y`,
`CONFIG_PM_SLP_SPIRAM_HALFSLEEP_ENABLED=n`, `CONFIG_ESP_SLEEP_SET_FLASH_DPD=y`, `CONFIG_ESP_PHY_MAC_BB_PD=y`,
`CONFIG_ESP_WIFI_SLP_DEFAULT_MIN_ACTIVE_TIME=10`, `CONFIG_ESP_WIFI_SLP_DEFAULT_WAIT_BROADCAST_DATA_TIME=10`,
`CONFIG_ESP_WIFI_SLP_BEACON_LOST_OPT=y`. The bring-up patch to `main` is the `radio ble|wifi` switch in
`radio_probe.c` (about 25 lines); the listen-interval builds set `CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS` only.

Every leg's console log (masked: no network name, address or key), its meter samples and its summary were kept
with the survey's scratch files, not in the repository.
