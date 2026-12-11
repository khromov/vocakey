// ui_power.h — the panel's brightness, and dimming.
//
// Left alone for prefs.dim_s the screen fades to near-dark and stays there, showing what it showed: the same screen,
// only dim (Always On). A touch or either hardware button brings full brightness back at once, and the touch presses
// what it lands on, as on a lit screen: held on the big button it records, a tap on Settings opens it — the point of a
// screen that stays visible. With Always On switched off the screen goes black instead, and the touch that lights it
// presses nothing: on a black screen there was nothing to aim at. A finger that lands while the screen fades out
// counts as landing on what the fade ends in. With "Dim after: Never" it stays lit.
//
// Black, the panel sleeps (halo_display_on(false): Display Off and Sleep In): at brightness 0 it went on scanning 60
// times a second with its boosters up. Its TE stops with it, and the frames run by the clock instead (halo_frame.cpp).
// Whatever lights the screen wakes it first: Sleep Out, the whole picture drawn into its memory, then Display On, so the
// first picture is the new one, whole — about a tenth of a second later than lighting a scanning panel took (its
// boosters). Asleep, Halo shows the screens no finger, so a touch is taken from the touch chip's reports directly.
//
// Dimmed, only the picture dims. Dark, what nobody can use until the screen lights goes quiet with the panel, and comes
// back with it (power_tick, where the panel is put to sleep):
//   - The audio path: the codec in standby, I2S stopped, the capture task waiting instead of reading every 5 ms
//     (audio_capture_dark). A tone or a recording wakes it without waiting for the screen, in about 5 ms, so BOOT
//     still starts a recording at once, with its tone.
//   - The touch chip's full-rate scan: dark, it scans by itself, slowly, once it has seen no touch for 2 s
//     (halo_touch_low_power). A touch still wakes it and the screen, but is noticed later, and a very light, quick tap
//     may take a second one. Lit or dimmed it scans at full rate, as a touch there presses what it lands on.
//   - The chip itself, if Battery saver is switched on (a setting, off by default) and no computer is on the USB
//     cable: ESP-IDF's automatic light sleep (sleep_gate.h), between the moments the radios need it. Wi-Fi and the
//     Bluetooth link stay up through it; BOOT, a touch and PWR end it. What polled by the clock is spaced out or waits
//     for events meanwhile (ui_quiet, ui.h), the frames of this screen included: a second apart, and at once for
//     whatever lights it.
// Halo's own sleep (halo_sleep) is not used: it takes the radios down.
//
// A screen that shows the same picture for hours wears its pixels unevenly, so while dimmed the whole picture sits a
// few pixels off its place, somewhere else every minute (pw_shift_x / pw_shift_y, which every screen's layout applies
// through shifted()). The screens hit-test a finger against their layout without the shift, and the touch that lights
// a dimmed screen puts the shift back to 0 in the frame it lands: so that finger is taken as the screens' layout would
// have it on the picture it was aimed at, moved by that picture's shift, until it lifts (pw_fx / pw_fy). A press on
// the edge of a button as drawn is that button's, and the picture settling back under the held finger changes nothing.
//
// Dimmed or dark, the screen stands still, so the frames are computed only every fourth refresh, 15 a second, once
// nothing has moved for half a second (halo_frame_every): update() is most of what an idle board does. What can change
// the picture or wake the screen wakes the frames as well, for the next refresh as before (halo_frame_wake: a touch,
// BOOT and PWR, whatever ui.h's setters change, the worker's findings, the battery); what this screen does by the clock
// alone — the minute's shift — comes at most three refreshes late.
//
// Dimmed or dark, the CPU also runs at 80 MHz instead of 240: Halo's own clock scaling (halo_cpu_scaling), which lowers
// it after 30 frames with nothing drawn (2 s; with the panel asleep, at its first frame) and goes back to full speed
// before any frame it draws. Lit, it stays
// at 240 MHz all along, as it always did. Whatever lights the screen passes through power_tick, which puts the clock
// back before the rest of the frame is computed; BOOT and PWR do not wait for that: the button task puts it back
// itself, before the tone (ui_full_speed). A dictation lights the screen at its press, so its recording, upload and
// typing all run at 240 MHz, and so do Send and Undo (busy, below). What runs while the screen stays dimmed — the
// radios' upkeep, a Bluetooth host coming back, the settings page on the LAN — runs at 80: a clock ESP-IDF supports
// with Wi-Fi and Bluetooth on (an 80 MHz default CPU clock; its Wi-Fi power-save example's maximum). The switch writes
// the registers its frequency scaling writes, radios running (arduino_shim.cpp), but not at the moments it would (only
// with both cores idle): it comes whenever the screen says, whatever core 0 is doing. The peripherals do not notice:
// the APB clock stays 80 MHz, the tick and esp_timer count the crystal, I2S runs from the PLL's 160 MHz, I2C from the
// crystal. esp_rom_delay_us() is rescaled for a wait that starts after the switch; one under way then ends early or
// late (docs/hardware.md: a risk not seen to matter).
// Included from ui.cpp, last.

#define PW_DIM_BRIGHT 28  // the dimmed panel (of 255); never more than half of the brightness set
#define PW_STILL_EVERY 4  // dimmed or dark: a frame every 4th refresh while nothing moves

enum { PW_ACTIVE, PW_FADING, PW_DIM, PW_DARK };
static int pw_mode = PW_ACTIVE;
static HaloSpring pw_power = {1, 0, 1};  // 1 — full brightness, 0 — dimmed (or off)
static float pw_shown;                   // the brightness setting as shown: the slider's steps glide
static int64_t pw_active_us;             // the last touch, button or dictation
static bool pw_swallow;                  // the finger that woke a black screen is still down: it presses nothing
static float pw_fx, pw_fy;               // the finger that woke a dimmed screen: the shift of the picture it landed on
static bool pw_fmoved;                   // halo_finger holds that finger moved by it (power_finger_raw puts it back)
static int pw_sent = -1;                 // the brightness last sent to the panel
static bool pw_awake = true;             // the panel as last asked (halo_display_on): asleep while dark
static bool pw_slow;                     // Halo may lower the CPU's clock (dimmed or dark); under pw_cpu_mux
static portMUX_TYPE pw_cpu_mux = portMUX_INITIALIZER_UNLOCKED;

// The CPU's clock as the screen wants it: lit — full speed, at once; dimmed or dark — Halo's to lower once nothing is
// drawn. From the frame task every frame (a register read when nothing changes), and from ui_full_speed() on any task
// (lit = true), which takes Halo's scaling away until the next frame looks again: the screen then either lights (the
// press's ui_note_hw_button) and keeps it, or is still dimmed and hands it back
static void pw_cpu(bool lit) {
  portENTER_CRITICAL(&pw_cpu_mux);
  if (pw_slow == lit) halo_cpu_scaling(pw_slow = !lit);
  if (lit && getCpuFrequencyMhz() != CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ) setCpuFrequencyMhz(CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
  portEXIT_CRITICAL(&pw_cpu_mux);
}

static uint8_t pw_start_level() {  // the first frame's brightness
#if UI_DEBUG
  const uint8_t b = demo ? dbg.prefs.brightness : prefs.brightness;  // demo mode: the setting from before it
#else
  const uint8_t b = prefs.brightness;
#endif
  return BRIGHT[b <= BRIGHT_STEPS ? b : BRIGHT_STEPS];
}

// Every frame, right before halo_finger_update: the finger back where the touch chip has it, for Halo's own reckoning
// (its drag threshold is measured from where the finger came down)
static void power_finger_raw() {
  if (!pw_fmoved) return;
  HaloFinger &f = halo_finger;
  f.x += pw_fx, f.y += pw_fy, f.x0 += pw_fx, f.y0 += pw_fy;
  pw_fmoved = false;
}

// Every frame, right after the finger
static void power_tick(float dt) {
  HaloFinger &f = halo_finger;
  const int64_t now = esp_timer_get_time();
  // A button, or a settings file's preferences taken (ui.cpp): either wakes the screen, and starts its time again
  const bool hw = __atomic_exchange_n(&model_hw_button, false, __ATOMIC_RELAXED) |
                  __atomic_exchange_n(&model_prefs_taken, false, __ATOMIC_RELAXED);
  // A dictation in flight, or Send and Undo keying (an Undo queued behind another can run for longer than dim_s)
  const bool busy =
      M.state == ST_RECORDING || M.state == ST_UPLOADING || M.state == ST_TYPING || M.state == ST_SENDING;
  // A finger on the glass as the touch chip reports it: Halo shows the screens none while the panel is asleep
  HaloTouchSample ts;
  const bool finger = halo_touch_samples(&ts, 1) > 0;
#if UI_DEBUG
  if (dbg.dim && pw_mode == PW_ACTIVE) pw_mode = PW_FADING, pw_power.target = 0;  // `ui dim`
  else if (dbg.dim) pw_active_us = 0;
  dbg.dim = false;
  if (demo) {  // demo mode: lit all along — a take is never dimmed, and a touch never only wakes the screen
    if (pw_mode != PW_ACTIVE) pw_mode = PW_ACTIVE, halo_spring_set(pw_power, 1);
    pw_active_us = now, pw_power.target = 1;
  }
#endif
  // A new finger: on a dimmed screen, on the picture as shifted (the shift goes back to 0 below)
  if (f.pressed) pw_fx = pw_mode == PW_DIM ? pw_shift_x : 0, pw_fy = pw_mode == PW_DIM ? pw_shift_y : 0;
  switch (pw_mode) {
    case PW_ACTIVE:
    case PW_FADING:
      if (f.down || hw || busy || M.setup || off_up || upd_up) {  // in use: lit (a fade under way turns back)
        // A finger that lands while the screen fades to black is reaching for a screen that already looks dark: it
        // wakes it and presses nothing, as on a black one. Fading to dimmed (Always On), it presses, as on a dimmed one
        if (pw_mode == PW_FADING && f.down && !prefs.always_on) pw_swallow = true;
        pw_active_us = now, pw_mode = PW_ACTIVE, pw_power.target = 1;
      } else if (pw_mode == PW_ACTIVE) {
        if (prefs.dim_s && now - pw_active_us > (int64_t)prefs.dim_s * 1000000) pw_mode = PW_FADING, pw_power.target = 0;
      } else if (pw_power.x < 0.01f) {
        pw_mode = prefs.always_on ? PW_DIM : PW_DARK;
      }
      break;
    case PW_DIM:
    case PW_DARK: {
      const bool touch = pw_mode == PW_DARK ? finger : f.pressed;  // dark: the panel asleep, halo_finger up
      if (touch || hw || busy || M.setup || off_up || upd_up) {  // back at once, where it was
        pw_swallow = pw_mode == PW_DARK && (f.down || touch);  // dimmed, the touch presses what it lands on
        pw_mode = PW_ACTIVE, pw_active_us = now;
        halo_spring_set(pw_power, 1);
      }
      break;
    }
  }
  pw_cpu(pw_mode != PW_DIM && pw_mode != PW_DARK);  // lit again: full speed before the rest of this frame
  // The touch that woke a black screen is nobody's: hidden from every screen until the finger has lifted. From a dark
  // screen halo_finger first shows it a frame later, once the panel is awake: until the touch chip has let go too
  if (pw_swallow) {
    if (!f.down && !f.released && !finger) pw_swallow = false;
    else f.down = f.pressed = f.released = f.tap = f.dragging = f.drag_start = false;
  }
  // The touch that woke a dimmed screen: where it landed on the picture it saw, until it lifts
  if ((pw_fx || pw_fy) && (f.down || f.released))
    f.x -= pw_fx, f.y -= pw_fy, f.x0 -= pw_fx, f.y0 -= pw_fy, pw_fmoved = true;
  // Dimmed: eight places on a 7 px circle, one a minute
  static const int8_t SX[8] = {0, 5, 7, 5, 0, -5, -7, -5}, SY[8] = {-7, -5, 0, 5, 7, 5, 0, -5};
  const int place = (int)(now / 60000000) & 7;
  pw_shift_x = pw_mode == PW_DIM ? SX[place] : 0, pw_shift_y = pw_mode == PW_DIM ? SY[place] : 0;

  halo_spring_run(pw_power, K_POWER, dt);
  const float want = pw_start_level();
  pw_shown += (want - pw_shown) * fminf(1, dt * 14);
  if (fabsf(want - pw_shown) < 0.5f) pw_shown = want;
  const float k = halo_clamp01(pw_power.x), low = prefs.always_on ? fminf(PW_DIM_BRIGHT, pw_shown / 2) : 0;
  int level = (int)lroundf(low + (pw_shown - low) * k * k);  // the eye: the fade's end is the slow part
  if (pw_mode == PW_DARK) level = 0;
  if (level != pw_sent) halo_brightness(level), pw_sent = level;
  // Dark: the panel asleep, and with it the audio path and the touch chip's full scan (the header). Whatever ends the
  // dark wakes them, demo mode too, and this frame waits for neither: the audio path is woken on its own tasks, and
  // the touch chip, if no finger has woken it, by its reset pin on the touch task. Going dark writes the touch chip one
  // register from here
  const bool awake = pw_mode != PW_DARK;
  if (awake != pw_awake) {
    halo_display_on(awake), pw_awake = awake;
    halo_touch_low_power(!awake);
    audio_capture_dark(!awake);
  }
  // And, dark, the chip itself may sleep, if Battery saver is on and no computer is on USB (sleep_gate.h). Told every
  // frame; it acts on a change
  sleep_gate_dark(!awake);
  halo_frame_every(pw_mode == PW_DIM || pw_mode == PW_DARK ? PW_STILL_EVERY : 1);
}

static void power_build() {
  pw_shown = pw_start_level();
  pw_active_us = esp_timer_get_time();
}
