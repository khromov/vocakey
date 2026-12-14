// ui_debug.h — bring-up builds only (CONFIG_VOCAKEY_ENABLE_HID=n, where Halo takes commands from the console): show
// the screens in states the hardware is not in, play them through with nothing leaving the screen, and hand whole
// frames to the computer — to look at the screens, take screenshots (tools/halo.py) and record videos (tools/video).
//
// Overrides: what the screen shows, whatever the hardware says.
//   ui state N|NAME    the state machine's state: app_state_t N, or starting, setup, connecting, ready, listening,
//                      transcribing, typing, sending, notready, error (ui state -1 or real — the real one)
//   ui setup 0|1|3     the setup screen down / up / up with Back       ui pending 0|1   a dictation waits for Send
//   ui wifi 0|1        on a network (the status icon, "Ready", the Wi-Fi pages)
//   ui ble 0..3        Bluetooth off / pairing / connected / switched on and it didn't start (ble_kbd_status_t)
//   ui bonded 0|1      a computer is paired
//   ui host 0..2       where typing goes: none, USB, Bluetooth          ui usb 0|1       USB power
//   ui level N         the microphone, 0..100       ui voice SEED|off   a voice in it: syllables, words, pauses
//   ui clip MS|auto    the recording's length (auto — counted from when the state turned to listening)
//   ui clip from MS    counted like auto, but starting at MS: a recording already that far along, for a take too
//                      short to show the ring filling (it fills over the two minutes a recording may last)
//   ui error [TEXT]    an error line (no text — none)    ui status [TEXT]   a remark under "Ready" (no text — none)
//   ui ssid TEXT       ui ip TEXT       ui pin TEXT        the network, the settings page's address and its PIN
//   ui batt N|off|real [charging]       the battery: N %, none, or the real one
//   ui dim             dim now (not in demo mode)                       ui off   every override off (what shows
//                      then: the device itself, or in demo mode the device as it was when demo mode began)
//   ui                 what is on: demo, grab, home (the main screen is up), menu and closing (whose a BOOT or PWR
//                      press is: ui_menu_take), flip, frames, the clock, the overrides
//   ui pmic            the power chip's registers, to the log (read only)
//   ui show bluetooth  open the Bluetooth screen, as a press does that finds no computer to type into
//   ui ask update      the question a computer's request to flash raises (ui_update.h), as from the keyboard's
//                      console in a shipping build. Restart restarts into the bootloader (not in demo mode)
//   ui key boot|pwr    a press of BOOT or PWR as the button task offers it to the menus (ui_menu_take, core/menukey.h):
//                      which of the two is the top one follows the rotation. One the menus do not take is not simulated
//                      (the real press would talk, Send or Undo). Halo's own `pwr` is the real PWR tap
//   ui saver 0|1       Battery saver switched as its switch in Settings does it (ui_settings.h): the same job, so it is
//                      stored, the screens' copy follows at once, and the state machine tells the sleep's gate when
//                      it next applies the settings. Not in demo mode
//   ui saver 0|1 S     ...and as a save from the settings page does it, S seconds from now (1..3600), by a timer: the
//                      store is written and the state machine told, the screens are not, and hear of it as after
//                      such a save (ui_settings_changed). It can arrive in the dark, while the console is silent in
//                      a `sleep window`. Dropped if demo mode has begun by then. `sleep saver` (sleep_gate.c) tells
//                      the gate alone and stores nothing
//   ui model state NAME | clip MS   not an override: what the state machine (ui_set_state) and the capture task
//                      (ui_set_clip) tell the screen, said by hand, to see what the screen makes of their order.
//                      Nothing records or types; the state machine itself is not told, and its next transition
//                      says the real state again. No effect in demo mode, which does not read the model
// The countdown that holding PWR shows (ui_off.h) answers to Halo's own `pwr long` (held past a tap) and `pwr edge`
// (let go); the chip is not involved, so nothing powers off.
//
// Demo mode — for recording the screens on a board that is someone's real, configured device. Nothing leaves the
// screen: no event reaches the state machine, no tone plays, the worker gets no jobs (no PIN, no pairing, no
// Bluetooth switch, no stored setting), the PWR button's Undo is dropped. Every press, animation and screen still
// plays exactly as for real, and a setting changed on the screen visibly changes — in a copy, put back when demo mode
// ends. The overrides above supply the states. What the screen shows stops following the hardware (the model and the
// worker's findings are held as they were, the overrides on top), the microphone is silent unless `ui level` or
// `ui voice` says otherwise, the recording's length counts itself, the PIN is blank unless `ui pin` sets one, the
// device's name on the Bluetooth screen is a made-up one (`ui hotspot`), and the screen never dims. A real BOOT press
// on the main screen still starts a real dictation: nobody touches the board during a take.
//   ui demo 1|0        on / off (off by default, and after every reset)
//   ui set KEY N       demo mode only — a setting as the screens show it: layout (0..13), sendkey (0..3), rotation
//                      (0 upright, 1 upside down, 2 automatic), bright (0..8), alwayson (0|1), dim (seconds, 0 never),
//                      volume (0..100), bluetooth (0|1), saver (0|1: Battery saver), profile (1..4: the transcription
//                      profile in use, among demo mode's four made-up ones; the stored ones never show in demo mode)
//   ui hotspot SSID PASS   demo mode only — the setup screen's network and its QR code (show it with ui setup 3), and
//                      the name the Bluetooth screen shows, which on the device is the same: VocaKey-5E1A (made up)
//                      until this gives another
//   ui phrases N|all   demo mode only — the Phrases list: the first N of its made-up phrases (0 — none, the empty
//                      list; all, as demo mode starts and after ui off). The stored ones never show in demo mode
//
// Frames to the computer, exact and lossless (tools/video/capture.py). With Halo's clock paused, `step 1` computes one
// frame; while grabbing is on, the frame task then renders that frame whole (the same bands and draw() as Halo's
// `shot`), and `ui grab` sends what changed since the frame it sent last:
//   GRAB <frame> <clock_us> <bytes> <key> <render_us> <wait_us> <encode_us>\n <tokens> \nGRAB END <adler32>\n
// frame — the frame's number since `ui grab on` (a skipped one was computed and not sent); clock_us — Halo's animation
// clock (halo_us) for it; then what rendering it took, how long the command waited for it, what encoding took. Tokens are 16-bit words, low byte first, over the 368×448 picture in raster order: 00nn… —
// n pixels as in the frame sent before; 01nn… — n pixels of the one colour that follows; 10nn… — the n pixels that
// follow; n is the low 14 bits. A pixel is RGB565, high byte first (the panel's order). Pixels after the last token are
// as before. key 1: "before" is black (the first frame after `ui grab on`, ui grab key, ui grab again).
//   ui grab on|off     render every frame from now on, numbering them from 1 / stop and free the 1 MB of PSRAM
//                      (it also goes off by itself, and frees it, after 300 frames that no `ui grab` asked for: the
//                      clock running)
//   ui grab [key] [N]  wait (up to 2 s) for frame N (none: the next one not sent yet) and send it, as the changes
//                      since the frame sent last (key — whole). If frames were computed meanwhile, it is the newest
//   ui grab again      the frame sent last, again, whole (after a transfer went wrong)
//
// Included from ui.cpp.

#include <ctype.h>

static void draw();  // ui.cpp

static const struct {
  const char *name;
  int state;
} DBG_STATES[] = {
    {"real", -1},
    {"starting", ST_BOOT},
    {"setup", ST_PROVISIONING},
    {"connecting", ST_WIFI_CONNECTING},
    {"ready", ST_IDLE_READY},
    {"listening", ST_RECORDING},
    {"transcribing", ST_UPLOADING},
    {"typing", ST_TYPING},
    {"sending", ST_SENDING},
    {"notready", ST_NOT_READY},
    {"error", ST_ERROR},
};
// What `ui set` changes, in the order of its bits
enum {
  SET_LAYOUT, SET_SENDKEY, SET_ROTATION, SET_BRIGHT, SET_ALWAYSON, SET_DIM, SET_VOLUME, SET_BLUETOOTH, SET_SAVER,
  SET_PROFILE, SET_N
};
static const char *const DBG_SETS[SET_N] = {"layout", "sendkey", "rotation",  "bright", "alwayson",
                                            "dim",    "volume",  "bluetooth", "saver",  "profile"};
// Demo mode's transcription profiles (Settings, Transcription): made up, as its title and the line under it
static const char *const DEMO_PROFILES[CONFIG_PROFILES][2] = {
    {"OpenAI", "api.openai.com"},
    {"Groq", "api.groq.com"},
    {"Home server", "whisper.lan:8000"},
    {"Portuguese", "api.openai.com"},
};

// A voice for the wave: syllables of 0.11–0.26 s in words of one to four, words in phrases of two to six with short
// gaps between them and a breath between phrases, every one of them as loud as a draw of a seeded generator makes it.
// What the screen gets is the microphone's meter (audio_capture.c): a peak at once, falling back by 7/8 every 20 ms,
// shown as its square root. Advanced once a frame by the animation clock — the same level in the same frame of every
// take
struct Voice {
  uint32_t rng;
  float t0, t1;  // the segment: from, to (seconds since the voice started)
  float peak;    // how loud its syllable is (0 — a gap)
  int syl, words;  // syllables left in this word, words left in this phrase
  float meter;
  uint32_t start_us, last_us;
};

static struct {
  // The overrides (−1 — none), written by the command, applied by the frame task every frame
  volatile int state = -1, setup = -1, pending = -1, wifi = -1, ble = -1, bonded = -1, host = -1, usb = -1, level = -1;
  volatile int clip = -1;   // −2 — auto
  volatile int clip_from = 0;  // auto: where the count starts, ms (`ui clip from`)
  volatile int batt = -2;   // −2 — the real battery, −1 — none, 0..100 — that much
  volatile bool batt_charging = false, dim = false;
  volatile uint32_t voice = 0;  // the voice's seed (0 — none)
  // Texts: has_… goes off while the text is being written
  volatile bool has_error = false, has_status = false, has_ssid = false, has_ip = false, has_pin = false;
  char error[72] = "", status[48] = "", ssid[33] = "", ip[16] = "", pin[8] = "";
  volatile bool want_demo = false;  // asked for; the frame task takes it into `demo` at the start of a frame
  volatile uint32_t set_bits = 0;   // `ui set` values waiting for the frame task
  volatile int set_val[SET_N] = {};
  volatile uint32_t hotspot = 0;    // a demo hotspot was made (how many so far)
  volatile int phrases = -1;        // demo mode: how many made-up phrases the Phrases list shows (−1 — all)
  volatile int page_saver = -1;     // the delayed `ui saver` has come due: 0 / 1, for the worker (−1 — no)
  volatile uint32_t frames = 0;     // frames computed since power-on (updates)
  // The frame task's own
  int level_now = 0;                // the microphone as this frame sees it
  bool was_rec = false;
  uint32_t rec_us = 0;              // when the state turned to listening (halo_us)
  uint32_t voice_seed = 0, hotspot_seen = 0;
  char name[PROV_AP_SSID_CAP] = "VocaKey-5E1A";  // demo mode's device name: made up, or the last `ui hotspot`'s SSID
  Voice v = {};
  Model m0 = {};                    // demo mode: the device as it was when demo mode began, which the overrides
  Info i0 = {};                     // stand on
  ui_prefs_t prefs = {};            // demo mode: the real preferences, kept aside
  bool save_pending = false;        // and whether they were waiting to be stored
  HaloBattery batt_real = {};       // demo mode: the battery as it was
} dbg;

// ---------- The voice ----------
static float voice_rand(Voice &v) {  // xorshift32, 0..1
  v.rng ^= v.rng << 13, v.rng ^= v.rng >> 17, v.rng ^= v.rng << 5;
  return (v.rng >> 8) * (1.0f / 16777216.0f);
}
static void voice_start(Voice &v, uint32_t seed) {
  v = {};
  v.rng = seed * 2654435761u | 1;
  for (int i = 0; i < 4; i++) voice_rand(v);
  v.t1 = 0.12f + 0.1f * voice_rand(v);  // a breath before the first word
  v.words = 2 + (int)(voice_rand(v) * 4.99f), v.syl = 1 + (int)(voice_rand(v) * 3.99f);
  v.start_us = v.last_us = halo_us();
}
static void voice_next(Voice &v) {  // the segment after the one ending at t1
  v.t0 = v.t1, v.peak = 0;
  if (v.syl > 0) {
    v.syl--;
    v.peak = 0.3f + 0.7f * voice_rand(v);
    v.t1 += 0.11f + 0.15f * voice_rand(v);
  } else if (v.words > 1) {  // between two words
    v.words--, v.syl = 1 + (int)(voice_rand(v) * 3.99f);
    v.t1 += 0.03f + 0.09f * voice_rand(v);
  } else {  // a breath, then a new phrase
    v.words = 2 + (int)(voice_rand(v) * 4.99f), v.syl = 1 + (int)(voice_rand(v) * 3.99f);
    v.t1 += 0.25f + 0.4f * voice_rand(v);
  }
}
static int voice_level(Voice &v) {  // once a frame
  const uint32_t now = halo_us();
  const float t = (int32_t)(now - v.start_us) / 1e6f, dt = (int32_t)(now - v.last_us) / 1e6f;
  v.last_us = now;
  while (t >= v.t1) voice_next(v);
  const float jitter = 0.8f + 0.4f * voice_rand(v);  // drawn every frame, used or not: the sequence stays the same
  float raw = 0.003f * jitter;                          // the room
  if (v.peak > 0) raw = v.peak * powf(fmaxf(0, sinf(HALO_PI * (t - v.t0) / (v.t1 - v.t0))), 0.7f) * jitter;
  v.meter = fmaxf(raw, v.meter * powf(0.875f, dt / 0.02f));
  return (int)lroundf(sqrtf(fminf(v.meter, 1)) * 100);
}

// ---------- What the screens take from outside and send out (ui.cpp's MIC_LEVEL, BATTERY, DEV_NAME, SM_POST, TONE) ---
static int dbg_level() {
  return dbg.level_now;
}
// The device's name. Never the board's own in demo mode: there, the setup hotspot's network as `ui hotspot` last made
// it up (on the device the two are one name), and VocaKey-5E1A until it has
static const char *dbg_name() {
  return demo ? dbg.name : dev_name;
}
static HaloBattery dbg_battery() {
  const int b = dbg.batt;
  if (b == -2) return demo ? dbg.batt_real : halo_battery();
  HaloBattery r = {};
  r.ok = true, r.present = b >= 0, r.charging = b >= 0 && dbg.batt_charging, r.usb = M.usb || r.charging;
  r.percent = b >= 0 ? b : -1, r.mv = b >= 0 ? 3500 + 7 * b : 0;
  return r;
}
static void dbg_post(app_event_t e) {
  if (!demo) app_sm_post(e);
}
static void dbg_tone(beep_t t) {
  if (!demo) beeper_play(t);
}
static void dbg_phrase(int k, uint32_t gen) {
  if (!demo) app_sm_phrase(k, gen);
}

// Demo mode's phrases: made up, so that a recording never shows the stored ones. Prompts for an AI agent, the use the
// website shows (tools/video/scenes/site-phrases.scene taps the first)
static const char *const DEMO_PHRASES[] = {
    "Run the tests and fix what fails",
    "Explain what this error means",
    "Review this diff for bugs",
    "Write a commit message for this",
    "Keep going",
    "Looks good, ship it",
};
#define N_DEMO_PHRASES (int)(sizeof(DEMO_PHRASES) / sizeof(DEMO_PHRASES[0]))

// ---------- Frames to the computer ----------
// The frame task does the work as it renders: each band is drawn into internal RAM (as Halo draws one for the panel and
// for shot), compared word for word with the same band of the frame sent last (PSRAM), and only if it differs turned
// into tokens and kept (cur). `ui grab` then only sends the tokens, and makes the bands it sent the new "last sent".
// A frame computed and not sent changes nothing: the next one is again told against the last one sent
#define GRAB_PX (W * H)
#define GRAB_BAND_PX (W * HALO_ROWS)
static struct {
  uint16_t *cur, *prev;  // PSRAM: the newest frame's changed bands; the frame sent last
  uint16_t *band;        // internal RAM: the band being drawn
  uint8_t *out;          // the newest frame's tokens
  size_t out_len;
  bool out_key;              // they are against black (nothing sent yet), not against the last one sent
  bool out_ok;               // they are the newest frame's (not overwritten by `ui grab again` or `key`)
  bool changed[HALO_BANDS];  // the newest frame's bands that differ from the last one sent
  SemaphoreHandle_t sem;     // given by the frame task for every frame rendered
  volatile bool armed, busy, writing;
  volatile uint32_t rendered, clock;  // frames rendered since `ui grab on`; halo_us of the newest
  uint32_t render_us, wait_us;        // what the newest took to render; how long `ui grab` waited for it
  uint32_t sent, sent_clock;          // the same for the last one sent (sent_clock 0 — none yet)
  volatile uint32_t unasked;          // frames rendered since `ui grab` last asked for one
  volatile bool expired;              // went off by itself: the worker frees the buffers (dbg_worker)
} gr;

static uint16_t *put_skip(uint16_t *o, int n) {  // n pixels as before
  for (; n > 0; n -= 16383) *o++ = n < 16383 ? n : 16383;
  return o;
}

// Tokens for n pixels of cur against prev (nullptr — against black), every one of them accounted for. At most 2 bytes
// a pixel and a token: a literal of one pixel (4 bytes) always comes before two unchanged pixels (2) or a run of three
static uint16_t *put_px(const uint16_t *cur, const uint16_t *prev, int n, uint16_t *o) {
  auto same = [&](int k) { return cur[k] == (prev ? prev[k] : 0); };
  int i = 0;
  while (i < n) {
    int j = i;  // as before
    while (j < n && same(j)) j++;
    if (j - i >= 2 || j == n) {
      o = put_skip(o, j - i);
      if ((i = j) == n) break;
    }
    // i changed (or a single unchanged pixel before a changed one): a run of one colour…
    const uint16_t c = cur[i];
    int k = i + 1;
    while (k < n && cur[k] == c && k - i < 16383) k++;
    if (k - i >= 3) {
      *o++ = 0x4000 | (k - i), *o++ = c;
      i = k;
      continue;
    }
    // …or pixels as they are, up to two unchanged ones or a run of three
    const int s = i;
    while (i < n && i - s < 16383) {
      if (i + 1 < n && same(i) && same(i + 1)) break;
      if (i + 2 < n && cur[i] == cur[i + 1] && cur[i] == cur[i + 2]) break;
      i++;
    }
    *o++ = 0x8000 | (i - s);
    memcpy(o, cur + s, (i - s) * 2);
    o += i - s;
  }
  return o;
}

static bool same_px(const uint16_t *a, const uint16_t *b, int n) {  // n even, both 4-byte aligned
  const uint32_t *x = (const uint32_t *)a, *y = (const uint32_t *)b;
  for (int i = 0; i < n / 2; i++)
    if (x[i] != y[i]) return false;
  return true;
}

static inline int band_px(int b) {
  return (H - b * HALO_ROWS < HALO_ROWS ? H - b * HALO_ROWS : HALO_ROWS) * W;
}

// The frame task, at the end of update: the frame just computed, whole — the bands and draw() of Halo's shot
static void dbg_frame() {
  if (!gr.armed) return;
  gr.writing = true;
  if (gr.busy) {  // `ui grab` is sending: not now (with the clock paused this never happens)
    gr.writing = false;
    return;
  }
  const uint32_t t0 = (uint32_t)esp_timer_get_time();
  const bool key = !gr.sent_clock;
  uint16_t *o = (uint16_t *)gr.out;
  const HaloBand saved = hb;
  for (int b = 0; b < HALO_BANDS; b++) {
    const int y = b * HALO_ROWS, n = band_px(b);
    hb = {gr.band, y, n / W, 0, W - 1, 0, W};
    memset(gr.band, 0, n * 2);  // the black background
    draw();
    const uint16_t *last = gr.prev + y * W;
    gr.changed[b] = key || !same_px(gr.band, last, n);
    if (!gr.changed[b]) {
      o = put_skip(o, n);
      continue;
    }
    memcpy(gr.cur + y * W, gr.band, n * 2);
    o = put_px(gr.band, key ? nullptr : last, n, o);
  }
  hb = saved;
  gr.out_len = (uint8_t *)o - gr.out, gr.out_key = key, gr.out_ok = true;
  gr.render_us = (uint32_t)esp_timer_get_time() - t0;
  gr.clock = halo_us();
  gr.rendered = gr.rendered + 1;
  gr.writing = false;
  xSemaphoreGive(gr.sem);
  // A render takes longer than a frame. With the clock paused that is one step, asked for; with it running the frame
  // task would never wait for the panel again, and nothing below it on this core would run: not the worker that reads
  // the commands (`ui grab off` among them), not the idle task the watchdog watches. So: a pause after each, and
  // grabbing goes off by itself after 5 s of frames nobody asks for
  gr.unasked = gr.unasked + 1;
  if (gr.unasked > 300) {
    gr.armed = false;
    gr.expired = true;
    LOG("ui grab: off (300 frames nobody asked for; ui grab on again)\n");
  }
  vTaskDelay(1);
}

// The worker, for what the frame task did not prepare: the newest frame (newest) or the last one sent, whole (key) or
// against the last one sent
static void grab_encode(bool newest, bool key) {
  uint16_t *o = (uint16_t *)gr.out;
  for (int b = 0; b < HALO_BANDS; b++) {
    const int y = b * HALO_ROWS, n = band_px(b);
    const uint16_t *last = gr.prev + y * W, *now = newest && gr.changed[b] ? gr.cur + y * W : last;
    o = !key && now == last ? put_skip(o, n) : put_px(now, key ? nullptr : last, n, o);
  }
  gr.out_len = (uint8_t *)o - gr.out, gr.out_key = key, gr.out_ok = false;
}

static uint32_t adler32(const uint8_t *p, size_t n) {
  uint32_t a = 1, b = 0;
  while (n) {
    const size_t k = n < 5552 ? n : 5552;  // the most bytes before b could overflow
    for (size_t i = 0; i < k; i++) a += p[i], b += a;
    a %= 65521, b %= 65521, p += k, n -= k;
  }
  return b << 16 | a;
}

// One frame out: GRAB <frame> <clock_us> <bytes> <key> <render_us> <wait_us> <encode_us>, the tokens, GRAB END
static void grab_send(uint32_t no, uint32_t clock, uint32_t enc_us) {
  const uint32_t sum = adler32(gr.out, gr.out_len);
  halo_serial_binary(true);
  Serial.printf("GRAB %lu %lu %u %d %lu %lu %lu\n", (unsigned long)no, (unsigned long)clock, (unsigned)gr.out_len,
                gr.out_key, (unsigned long)gr.render_us, (unsigned long)gr.wait_us, (unsigned long)enc_us);
  for (size_t off = 0; off < gr.out_len;)
    off += Serial.write(gr.out + off, gr.out_len - off < 4096 ? gr.out_len - off : 4096);
  Serial.printf("\nGRAB END %lu\n", (unsigned long)sum);
  halo_serial_binary(false);
}

static void grab_free() {
  gr.armed = false;
  gr.expired = false;
  while (gr.writing) delay(1);
  for (void *p : {(void *)gr.cur, (void *)gr.prev, (void *)gr.band, (void *)gr.out}) heap_caps_free(p);
  gr.cur = gr.prev = gr.band = nullptr, gr.out = nullptr;
}

// The worker, every round: grabbing that switched itself off gives its megabyte of PSRAM and its band of internal
// RAM back. Here and not where it went off, on the frame task: the buffers are the worker's (`ui grab` sends from
// them), and only freeing them on the task that uses them cannot pull one from under it
static void dbg_worker() {
  if (gr.expired) grab_free();
}

static void dbg_grab(const char *a) {
  if (!strcmp(a, "on")) {
    if (!gr.sem) gr.sem = xSemaphoreCreateBinary();
    if (!gr.cur) {
      gr.cur = (uint16_t *)heap_caps_malloc(GRAB_PX * 2, MALLOC_CAP_SPIRAM);
      gr.prev = (uint16_t *)heap_caps_malloc(GRAB_PX * 2, MALLOC_CAP_SPIRAM);
      gr.band = (uint16_t *)heap_caps_malloc(GRAB_BAND_PX * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
      gr.out = (uint8_t *)heap_caps_malloc(GRAB_PX * 2 + 4096, MALLOC_CAP_SPIRAM);
    }
    if (!gr.sem || !gr.cur || !gr.prev || !gr.band || !gr.out) {
      grab_free();
      LOG("ui grab: no memory\n");
      return;
    }
    gr.rendered = gr.sent = 0;  // frames count from here; the first one goes out whole
    gr.unasked = 0;
    gr.expired = false;
    gr.sent_clock = 0;
    gr.armed = true;
    LOG("ui grab: on\n");
    return;
  }
  if (!strcmp(a, "off")) {
    grab_free();
    LOG("ui grab: off\n");
    return;
  }
  if (!gr.armed) {
    LOG("ui grab: not on (ui grab on)\n");
    return;
  }
  if (!strcmp(a, "again")) {
    if (!gr.sent_clock) {
      Serial.printf("GRAB NONE\n");
      return;
    }
    const uint32_t t0 = (uint32_t)esp_timer_get_time();
    grab_encode(false, true);
    grab_send(gr.sent, gr.sent_clock, (uint32_t)esp_timer_get_time() - t0);
    return;
  }
  // Which frame: N — that one (frames count from `ui grab on`: the steps sent since then; a `step 5` is still
  // computing its frames after the command returns); none — the next one not sent yet
  const bool key = !strncmp(a, "key", 3);
  const char *num = key ? a + 3 : a;
  num += strspn(num, " ");
  const uint32_t want = isdigit((unsigned char)*num) ? strtoul(num, nullptr, 10) : gr.sent + 1;
  gr.unasked = 0;
  const uint32_t t0 = (uint32_t)esp_timer_get_time();
  while ((int32_t)(gr.rendered - want) < 0) {
    if ((uint32_t)esp_timer_get_time() - t0 > 2000000) {
      Serial.printf("GRAB NONE\n");
      return;
    }
    xSemaphoreTake(gr.sem, pdMS_TO_TICKS(20));
  }
  const uint32_t t1 = (uint32_t)esp_timer_get_time();
  gr.wait_us = t1 - t0;
  gr.busy = true;
  while (gr.writing) delay(1);  // a frame being rendered right now (the clock running): let it finish
  if (!gr.out_ok || (key && !gr.out_key)) grab_encode(true, key);
  grab_send(gr.rendered, gr.clock, (uint32_t)esp_timer_get_time() - t1);
  for (int b = 0; b < HALO_BANDS; b++)  // what was sent is what the next one is told against
    if (gr.changed[b]) memcpy(gr.prev + b * GRAB_BAND_PX, gr.cur + b * GRAB_BAND_PX, band_px(b) * 2);
  memset(gr.changed, 0, sizeof(gr.changed));
  gr.out_ok = false;
  gr.sent = gr.rendered, gr.sent_clock = gr.clock | 1;
  gr.busy = false;
}

// ---------- The command ----------
static void dbg_text(volatile bool &has, char *dst, size_t cap, const char *s) {
  has = false;
  strlcpy(dst, s, cap);
  has = true;
}

static void dbg_status() {
  LOG("ui: demo=%d want=%d grab=%d home=%d menu=%d closing=%d flip=%d frames=%lu clock_us=%lu\n", demo, dbg.want_demo,
      gr.armed, halo_nav_at_home(), mk_state & MK_SHOWN ? 1 : 0, mk_state & MK_CLOSING ? 1 : 0, halo_flipped(),
      (unsigned long)dbg.frames, (unsigned long)halo_us());
  LOG("ui: state=%d setup=%d pending=%d wifi=%d ble=%d bonded=%d host=%d usb=%d level=%d voice=%lu clip=%d batt=%d\n",
      dbg.state, dbg.setup, dbg.pending, dbg.wifi, dbg.ble, dbg.bonded, dbg.host, dbg.usb, dbg.level,
      (unsigned long)dbg.voice, dbg.clip, dbg.batt);
}

static void dbg_command(const char *a) {
  char key[12] = "";
  int n = 0;
  sscanf(a, "%11s%n", key, &n);
  const char *rest = a + n;
  while (*rest == ' ') rest++;
  const int v = atoi(rest);
  const bool off = !strncmp(rest, "off", 3);
  if (!key[0]) {
    dbg_status();
  } else if (!strcmp(key, "state")) {
    int s = isdigit((unsigned char)*rest) || *rest == '-' ? v : -2;
    for (const auto &d : DBG_STATES)
      if (!strcmp(rest, d.name)) s = d.state;
    if (s >= -1 && s < ST_COUNT) dbg.state = s;
    else LOG("ui state: N, or real starting setup connecting ready listening transcribing typing sending notready error\n");
  } else if (!strcmp(key, "setup")) {
    dbg.setup = v;
  } else if (!strcmp(key, "pending")) {
    dbg.pending = v;
  } else if (!strcmp(key, "wifi")) {
    dbg.wifi = v;
  } else if (!strcmp(key, "ble")) {
    dbg.ble = v;
  } else if (!strcmp(key, "bonded")) {
    dbg.bonded = v;
  } else if (!strcmp(key, "host")) {
    dbg.host = v;
  } else if (!strcmp(key, "usb")) {
    dbg.usb = v;
  } else if (!strcmp(key, "level")) {
    dbg.level = off ? -1 : v;
  } else if (!strcmp(key, "voice")) {
    dbg.voice = off || !strcmp(rest, "0") ? 0 : v > 0 ? v : 1;  // on — seed 1
  } else if (!strcmp(key, "clip")) {
    int from = 0;
    if (sscanf(rest, "from %d", &from) == 1) {  // counted like auto, from there
      dbg.clip_from = from > 0 ? from : 0;
      dbg.clip = -2;
    } else {
      dbg.clip_from = 0;
      dbg.clip = !strcmp(rest, "auto") ? -2 : off ? -1 : v;
    }
  } else if (!strcmp(key, "batt")) {
    dbg.batt = !strncmp(rest, "real", 4) || v < 0 ? -2 : off ? -1 : v > 100 ? 100 : v;
    dbg.batt_charging = strstr(rest, "charging") != nullptr;
  } else if (!strcmp(key, "dim")) {
    dbg.dim = true;
  } else if (!strcmp(key, "error")) {
    dbg_text(dbg.has_error, dbg.error, sizeof(dbg.error), rest);
  } else if (!strcmp(key, "status")) {
    dbg_text(dbg.has_status, dbg.status, sizeof(dbg.status), rest);
  } else if (!strcmp(key, "ssid")) {
    dbg_text(dbg.has_ssid, dbg.ssid, sizeof(dbg.ssid), rest);
  } else if (!strcmp(key, "ip")) {
    dbg_text(dbg.has_ip, dbg.ip, sizeof(dbg.ip), rest);
  } else if (!strcmp(key, "pin")) {
    dbg_text(dbg.has_pin, dbg.pin, sizeof(dbg.pin), rest);
  } else if (!strcmp(key, "off")) {
    for (volatile int *p : {&dbg.state, &dbg.setup, &dbg.pending, &dbg.wifi, &dbg.ble, &dbg.bonded, &dbg.host,
                            &dbg.usb, &dbg.level, &dbg.clip})
      *p = -1;
    for (volatile bool *p : {&dbg.has_error, &dbg.has_status, &dbg.has_ssid, &dbg.has_ip, &dbg.has_pin}) *p = false;
    dbg.batt = -2;
    dbg.phrases = -1;
    dbg.voice = 0;
    dbg.clip_from = 0;
  } else if (!strcmp(key, "demo")) {
    dbg.want_demo = v != 0;
    LOG("ui: demo %s from the next frame\n", v ? "on" : "off");
  } else if (!strcmp(key, "set")) {
    char what[12] = "";
    int val = 0;
    int k = SET_N;
    if (sscanf(rest, "%11s %d", what, &val) == 2)
      for (k = 0; k < SET_N && strcmp(what, DBG_SETS[k]); k++) {
      }
    if (!dbg.want_demo) LOG("ui set: demo mode only (ui demo 1)\n");
    else if (k == SET_N) LOG("ui set layout|sendkey|rotation|bright|alwayson|dim|volume|bluetooth|saver|profile N\n");
    else dbg.set_val[k] = val, __atomic_fetch_or(&dbg.set_bits, 1u << k, __ATOMIC_RELEASE);
  } else if (!strcmp(key, "phrases")) {
    if (!dbg.want_demo) LOG("ui phrases N: demo mode only (ui demo 1)\n");
    else dbg.phrases = !strncmp(rest, "all", 3) ? -1 : v;
  } else if (!strcmp(key, "hotspot")) {
    prov_info_t p = {};
    if (!dbg.want_demo || sscanf(rest, "%23s %15s", p.ssid, p.pass) != 2) {
      LOG("ui hotspot SSID PASS: demo mode only (ui demo 1)\n");
      return;
    }
    strlcpy(p.url, "http://192.168.4.1", sizeof(p.url));
    // ui_show_setup makes the QR code and puts the hotspot into the model; whether the setup screen is up stays as it
    // was (in demo mode `ui setup` says that), and the frame task takes the rest from the model
    portENTER_CRITICAL(&model_mux);
    const bool up = model.setup, can_exit = model.setup_exit;
    portEXIT_CRITICAL(&model_mux);
    ui_show_setup(&p, true);
    portENTER_CRITICAL(&model_mux);
    model.setup = up, model.setup_exit = can_exit;
    portEXIT_CRITICAL(&model_mux);
    dbg.hotspot = dbg.hotspot + 1;
  } else if (!strcmp(key, "grab")) {
    dbg_grab(rest);
  } else if (!strcmp(key, "pmic")) {
    pmic_log_registers("now");
  } else if (!strcmp(key, "show") && !strcmp(rest, "bluetooth")) {
    ui_show_bluetooth();
  } else if (!strcmp(key, "ask") && !strcmp(rest, "update")) {
    ui_ask_update();
  } else if (!strcmp(key, "key")) {
    const bool boot = !strcmp(rest, "boot");
    if (!boot && strcmp(rest, "pwr")) LOG("ui key boot|pwr\n");
    else if (!ui_menu_take(boot)) LOG("ui key: not a menu's press: %s would %s; not simulated\n", boot ? "BOOT" : "PWR", boot ? "talk" : "undo");
  } else if (!strcmp(key, "saver")) {
    static esp_timer_handle_t later;  // made at the first `ui saver V S`, and kept
    static volatile int later_val;
    // "V" or "V S": whole numbers, and nothing after them
    int val = -1, after = 0, n = 0;
    bool ok = sscanf(rest, "%d%n", &val, &n) == 1 && (val == 0 || val == 1);
    const char *p = rest + (ok ? n : 0);
    while (*p == ' ') p++;
    if (ok && *p) {
      n = 0;
      ok = sscanf(p, "%d%n", &after, &n) == 1 && after >= 1 && after <= 3600;
      p += ok ? n : 0;
      while (*p == ' ') p++;
      ok = ok && !*p;
    }
    if (!ok || dbg.want_demo) {
      LOG("ui saver 0|1 [S]: S from 1 to 3600; not in demo mode\n");
    } else if (!after) {
      job_saver = val, worker_wake();
    } else {
      esp_timer_create_args_t args = {};
      args.callback = [](void *) { dbg.page_saver = later_val, worker_wake(); };
      args.name = "ui_saver";
      if (!later && esp_timer_create(&args, &later) != ESP_OK) later = nullptr;
      if (later) {
        esp_timer_stop(later);
        later_val = val;
        esp_timer_start_once(later, (uint64_t)after * 1000000);
        LOG("ui saver: %d in %d s, as a save from the settings page\n", val, after);
      }
    }
  } else if (!strcmp(key, "model")) {
    char what[8] = "", val[16] = "";
    int st = -2;
    if (sscanf(rest, "%7s %15s", what, val) == 2 && !strcmp(what, "state")) {
      for (const auto &d : DBG_STATES)
        if (!strcmp(val, d.name)) st = d.state;
    }
    if (st >= 0) ui_set_state((app_state_t)st);
    else if (!strcmp(what, "clip") && isdigit((unsigned char)val[0])) ui_set_clip(strtoul(val, nullptr, 10), 0);
    else LOG("ui model state NAME | clip MS\n");
  } else {
    LOG("ui [state|setup|pending|wifi|ble|bonded|host|usb|level|voice|clip|batt|error|status|ssid|ip|pin|dim|off|"
        "demo|set|hotspot|phrases|grab|pmic|show|ask|key|saver|model] ... (main/ui/ui_debug.h)\n");
  }
  halo_frame_wake();  // an override shows at the next refresh, on a still screen too (ui_power.h)
}

// ---------- The worker ----------
// Every turn of its loop: the delayed `ui saver`, come due. As a save from the settings page: the store written in one
// step and the state machine told; the screens' copy is not touched here. Not if demo mode has begun since the command:
// demo mode stores nothing
static void dbg_worker(uint32_t erase_seen) {
  const int v = __atomic_exchange_n(&dbg.page_saver, -1, __ATOMIC_RELAXED);
  if (v < 0) return;
  if (DEMO || dbg.want_demo) {
    LOG("ui saver: dropped, demo mode began meanwhile\n");
    return;
  }
  bool on = v == 1;
  const esp_err_t err = config_update(
      [](app_config_t *cfg, void *arg) { cfg->battery_saver = *(const bool *)arg; }, &on, erase_seen);
  if (err == ESP_OK) app_sm_post(EV_SETTINGS_CHANGED);
  else LOG("ui saver: not stored (%s)\n", esp_err_to_name(err));
}

// ---------- The frame task ----------
// At the start of every frame: demo mode on or off from this frame on
static void dbg_latch() {
  dbg.frames = dbg.frames + 1;
  const bool want = dbg.want_demo;
  if (want == demo) return;
  if (want) {  // the real preferences aside (and a save that was waiting for them); the screens play with a copy
    portENTER_CRITICAL(&model_mux);
    dbg.m0 = model;
    portEXIT_CRITICAL(&model_mux);
    portENTER_CRITICAL(&info_mux);
    dbg.i0 = info;
    portEXIT_CRITICAL(&info_mux);
    dbg.prefs = prefs;
    dbg.save_pending = prefs_save_at != 0;
    prefs_save_at = 0;
    dbg.batt_real = halo_battery();
  } else {  // the real ones back; the model, the worker's findings and the phrases are taken afresh
    prefs = dbg.prefs;
    info_seen = info_gen - 1;
    phrase_seen = phrase_gen - 1;
    profile_seen = profile_gen - 1;
    dbg.phrases = -1;  // the next demo starts with all of its phrases again
  }
  demo = want;
  if (!want && dbg.save_pending) prefs_changed();
}

// After the model has been taken (in demo mode: instead), on the frame task
static void dbg_apply() {
  // `ui set` and `ui hotspot`: demo mode's copy of the settings, and the setup screen's network
  const uint32_t sets = __atomic_exchange_n(&dbg.set_bits, 0, __ATOMIC_ACQUIRE);
  for (int k = 0; k < SET_N && demo; k++) {
    if (!(sets >> k & 1)) continue;
    const int x = dbg.set_val[k];
    switch (k) {
      case SET_LAYOUT: I.layout = constrain(x, 0, N_LAYOUTS - 1); break;
      case SET_SENDKEY: I.send_key = constrain(x, 0, SEND_KEY_COUNT - 1); break;
      case SET_ROTATION: I.orient = x == 1 ? ORIENT_FLIPPED : x == 2 ? ORIENT_AUTO : ORIENT_UPRIGHT; break;
      case SET_BRIGHT: prefs.brightness = constrain(x, 0, UI_PREFS_BRIGHTNESS_MAX); break;
      case SET_ALWAYSON: prefs.always_on = x != 0; break;
      case SET_DIM: prefs.dim_s = x <= 0 ? UI_PREFS_DIM_NEVER : constrain(x, UI_PREFS_DIM_MIN_S, UI_PREFS_DIM_MAX_S); break;
      case SET_VOLUME: prefs.beep_volume = constrain(x, 0, 100); break;
      case SET_BLUETOOTH: prefs.bluetooth = x != 0; break;
      case SET_SAVER: I.battery_saver = x != 0; break;
      case SET_PROFILE: I.profile = constrain(x, 1, CONFIG_PROFILES) - 1; break;
    }
  }
  if (dbg.hotspot != dbg.hotspot_seen) {
    dbg.hotspot_seen = dbg.hotspot;
    portENTER_CRITICAL(&model_mux);
    M.prov = model.prov, M.setup_gen = model.setup_gen;
    memcpy(qr_rows[1], qr_rows[0], sizeof(qr_rows[0])), qr_n[1] = qr_n[0];
    portEXIT_CRITICAL(&model_mux);
    strlcpy(dbg.name, M.prov.ssid, sizeof(dbg.name));  // the Bluetooth screen's name, as on the device
  }

  // Demo mode holds the device as it was when it began, with the overrides on top. Put back every frame, so that an
  // override taken off (`ui off`, `ui state real`, `ui wifi -1`) shows the device again and not the override's last
  // value: a setup screen that `ui off` could not take down, for one
  if (demo) {
    M.state = dbg.m0.state, M.setup = dbg.m0.setup, M.setup_exit = dbg.m0.setup_exit, M.pending = dbg.m0.pending;
    M.wifi = dbg.m0.wifi, M.ble = dbg.m0.ble, M.usb = dbg.m0.usb;
    memcpy(M.error, dbg.m0.error, sizeof(M.error)), memcpy(M.status, dbg.m0.status, sizeof(M.status));
    I.sta = dbg.i0.sta, I.ble_bonded = dbg.i0.ble_bonded, I.host = dbg.i0.host;
    memcpy(I.ssid, dbg.i0.ssid, sizeof(I.ssid)), memcpy(I.ip, dbg.i0.ip, sizeof(I.ip));
    const int np = dbg.phrases < 0 || dbg.phrases > N_DEMO_PHRASES ? N_DEMO_PHRASES : (int)dbg.phrases;
    memset(&P, 0, sizeof(P));
    P.n = np;
    for (int k = 0; k < np; k++) strlcpy(P.s[k], DEMO_PHRASES[k], sizeof(P.s[k]));
    memset(&PL, 0, sizeof(PL));
    for (int k = 0; k < CONFIG_PROFILES; k++) {
      strlcpy(PL.title[k], DEMO_PROFILES[k][0], sizeof(PL.title[k]));
      strlcpy(PL.sub[k], DEMO_PROFILES[k][1], sizeof(PL.sub[k]));
      PL.used |= 1u << k;
    }
  }
  if (dbg.state >= 0 && dbg.state < ST_COUNT) M.state = (app_state_t)(int)dbg.state;
  if (dbg.setup >= 0) M.setup = dbg.setup & 1, M.setup_exit = dbg.setup > 1 ? true : M.setup_exit;  // 3 — with Back
  if (dbg.pending >= 0) M.pending = dbg.pending;
  if (dbg.wifi >= 0) M.wifi = I.sta = dbg.wifi;
  if (dbg.ble >= 0) M.ble = dbg.ble;
  if (dbg.bonded >= 0) I.ble_bonded = dbg.bonded;
  if (dbg.usb >= 0) M.usb = dbg.usb;
  if (dbg.host >= 0) I.host = dbg.host;
  if (dbg.has_error) strlcpy(M.error, dbg.error, sizeof(M.error));
  if (dbg.has_status) strlcpy(M.status, dbg.status, sizeof(M.status));
  if (dbg.has_ssid) strlcpy(I.ssid, dbg.ssid, sizeof(I.ssid));
  if (dbg.has_ip) strlcpy(I.ip, dbg.ip, sizeof(I.ip));
  if (dbg.has_pin) strlcpy(I.pin, dbg.pin, sizeof(I.pin));
  else if (demo) I.pin[0] = 0;  // the real one never shows in a recording

  // The recording's length: as the hardware says, set, or counted from when the state turned to listening
  const bool rec = M.state == ST_RECORDING;
  if (rec && !dbg.was_rec) dbg.rec_us = halo_us();
  dbg.was_rec = rec;
  if (dbg.clip >= 0) M.clip_ms = dbg.clip;
  else if (dbg.clip == -2 || demo) M.clip_ms = rec ? dbg.clip_from + (uint32_t)(halo_us() - dbg.rec_us) / 1000 : 0;

  // The microphone: the voice, a level, or (outside demo mode) the real one — read once, for the whole frame
  const uint32_t seed = dbg.voice;
  if (seed != dbg.voice_seed) {
    dbg.voice_seed = seed;
    if (seed) voice_start(dbg.v, seed);
  }
  dbg.level_now = seed ? voice_level(dbg.v) : dbg.level >= 0 ? dbg.level : demo ? 0 : (int)model_level;
}
