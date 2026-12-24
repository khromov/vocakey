// ui.cpp — VocaKey's screens, on Halo (components/halo).
//
// One translation unit, the way the HaloWatch sketch is built: this file holds what every screen shares — the model
// the other tasks write, the worker that does the slow things, the frame — and includes the screens themselves:
//   ui_widgets.h   text placement, the press animation, button, slider, switch, card list
//   ui_shape.h     the big button's wave and ring (HaloWatch's player rasteriser)
//   ui_settings.h  Settings and the screens it opens
//   ui_phrases.h   Phrases: the stored phrases, one tap types one
//   ui_record.h    the main screen
//   ui_setup.h     the setup hotspot's screen
//   ui_off.h       PWR held: the countdown to the power going off
//   ui_update.h    the computer asks to flash new firmware: Restart into the bootloader, or not
//   ui_charge.h    the charging screen: the cable switched the board on, and nothing else of VocaKey runs
//   ui_power.h     brightness and dimming
//   ui_debug.h     bring-up builds only: the `ui` console command
//
// Threads. Halo calls update() once per display refresh on its frame task (core 1) and draw() for every band of the
// screen that changed; whatever a screen owns is touched only from those two. Other tasks reach the screen through
// ui.h's setters, which write `model` under a spinlock; update() takes a copy, M, once a frame. Anything slow or
// blocking that a tap asks for — NVS, the Wi-Fi API, Bluetooth — is handed to the worker task as a job, and what the
// worker learns comes back the same way, as `info` / I. BOOT and PWR, pressed while a menu is open, come the same way
// too: the button task hands the press over (ui_menu_take) and the frame acts on it (menu_keys, core/menukey.h).
#include <Halo.h>

#include "src/halo_assets.h"
#include "ui.h"

extern "C" {
#include "app_sm.h"
#include "audio_capture.h"
#include "beeper.h"
#include "ble_kbd.h"
#include "config_store.h"
#include "core/menukey.h"
#include "core/sttprof.h"
#include "core/resetwhy.h"
#include "diagnostics.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "hid_kbd.h"
#include "net_wifi.h"
#include "orient.h"
#include "perf_bench.h"
#include "pmic.h"
#include "provisioning.h"
#include "qrcode.h"
#include "radio_probe.h"
#include "sleep_gate.h"
}
#if !CONFIG_VOCAKEY_ENABLE_HID
#include "driver/usb_serial_jtag_vfs.h"
#include "hal/usb_serial_jtag_ll.h"
#endif

static const char *TAG = "ui";

#define W HALO_W
#define H HALO_H
#define CX HALO_CX
#define CY HALO_CY
#define DP 2.0f  // 1 Wear OS dp ≈ 2 pixels of this screen

// ---------- Colours: HaloWatch's Wear OS dark scheme, in emerald green ----------
// One hue (emerald, ~160°) where HaloWatch's player has its lavender: brightest for the big button, a step
// deeper for the side buttons, near-black for what is drawn on them. Recording is red and warnings
// amber whatever the base colour
#define TEXT 0xFFF8EE           // warm white
#define DIM 0x9E9E9E            // secondary text
#define CARD_HI 0x2E3034        // cards and pills (surfaceContainerHigh)
#define C_PRIMARY 0x34D399      // the big button
#define C_PRIMARY_DIM 0x10B981  // the side buttons
#define C_ON_PRIMARY 0x022C22   // icons on them
#define C_RING 0x6EE7B7         // the ring: filled
#define C_RING_TRACK 0x0D2B22   // the ring: the rest
#define C_ON_SURFACE 0xECFDF5   // the main screen's text
#define C_SMALL 0x373C39        // the small buttons
#define C_ACCENT 0x34D399       // sliders, switches, check marks, the PIN
#define C_ON_ACCENT 0x064E3B
#define C_TRACK 0x45474D        // an empty bar; a pressed "−" / "+"
#define C_OUTLINE 0x8E9099
#define C_ON_DISC 0x1B1B1F      // an icon on a card's coloured disc
#define C_REC 0xFF5449          // recording
#define C_ON_REC 0x410002
#define C_WARN 0xFFB95C         // errors; the last seconds of a recording
#define C_OFF 0x262B28          // a button that would do nothing now
#define C_ON_OFF 0x66706A
#define C_BUSY 0x1F6B54         // the big button while a dictation is being transcribed or typed
#define C_ICON_OFF 0x434A46     // a status icon: not connected
#define C_PAIRING 0x8AB4F8      // the Bluetooth icon while pairing is open

// A bring-up build can show the screens in states the hardware is not in, and play them through in a demo mode where
// nothing leaves the screen (ui_debug.h)
#define UI_DEBUG (!CONFIG_VOCAKEY_ENABLE_HID)
#if UI_DEBUG
static volatile bool demo;  // demo mode, as the frame task took it at the start of this frame
#define DEMO demo
#else
#define DEMO false
#endif

static HaloSpringK K_PRESS, K_RELEASE, K_GROUP_PRESS, K_M3_FAST, K_M3_DEFAULT, K_M3X_FAST, K_POWER, K_LEVEL;
static HaloEase EASE_SHARP, EASE_EMPH;
// The middle of the letters of each font (halo_text_mid), from a representative string: text is centred by it
static float MID_TITLE, MID24, MID20, MID_N48, MID_N13, MID_D24, MID_IC18, MID_IC24, MID_IC32, MID_IC56;

// ---------- The model: what the other tasks tell the screen ----------
struct Model {
  app_state_t state = ST_BOOT;
  uint32_t clip_ms = 0;
  bool wifi = false, usb = false, pending = false;
  int ble = 0;
  char status[48] = "", error[72] = "";
  bool setup = false, setup_exit = false;
  uint32_t setup_gen = 0;  // a new setup screen (ui_show_setup) — a new QR code to take
  prov_info_t prov = {};
};
static Model model;  // written by ui.h's setters, under model_mux
static Model M;      // the frame task's copy, taken at the start of update
static portMUX_TYPE model_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile int model_level;         // the microphone, 0..100, fifty times a second: no lock, the last one wins
static volatile bool model_hw_button;    // BOOT or PWR was pressed
static int64_t run_from_us;              // when VocaKey started: 0, or after charging when somebody pressed PWR (About)
static volatile bool model_prefs_taken;  // the worker took a settings file's preferences: the screen wakes (ui_power.h)
// The setup screen's QR code: a row of modules per word, bit x — module x. [0] — as made (under model_mux), [1] — the
// frame task's copy
#define QR_MAX 64
static uint64_t qr_rows[2][QR_MAX];
static int qr_n[2];

// ---------- What the worker learns for the screens ----------
struct Info {
  bool sta = false;  // joined a network and has an address
  char ssid[33] = "", ip[16] = "";
  char pin[8] = "";  // the settings page's PIN ("" — not fetched yet)
  int host = 0;      // hid_host_t: where a keystroke would go now
  bool ble_bonded = false;
  int layout = 0, send_key = 0, orient = 0;  // the stored settings: an index into LAYOUTS, send_key_t, orient_t
  bool update_unasked = false;               // and "Update firmware without asking" (Settings, Updates)
  bool battery_saver = false;                // and "Battery saver" (Settings, Battery saver)
  int profile = 0;                           // and the transcription profile in use (0..CONFIG_PROFILES-1)
};
static Info info;  // written by the worker, under info_mux
static Info I;     // the frame task's copy
static portMUX_TYPE info_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t info_gen;  // goes up when info changes: the frame task then takes a copy
static uint32_t info_seen;
static bool info_same(const Info &a, const Info &b) {  // every field of Info
  return a.sta == b.sta && !strcmp(a.ssid, b.ssid) && !strcmp(a.ip, b.ip) && !strcmp(a.pin, b.pin) && a.host == b.host &&
         a.ble_bonded == b.ble_bonded && a.layout == b.layout && a.send_key == b.send_key && a.orient == b.orient &&
         a.update_unasked == b.update_unasked && a.battery_saver == b.battery_saver && a.profile == b.profile;
}
// The device's name, "VocaKey-A1B2" (net_device_name): what the computer's Bluetooth list calls the keyboard, and the
// setup hotspot's network. Read once, in ui_init, before the worker and the frame task exist, and never written again:
// the frame task reads it with no lock (through DEV_NAME(), which demo mode answers with a made-up one)
static char dev_name[DEVNAME_CAP];

// The worker's findings changed: the frame task takes them, at the next refresh even while the screen is still
static void info_changed() {
  info_gen = info_gen + 1;
  halo_frame_wake();
}

// ---------- The phrases, for the Phrases screen: how many, and the start of each ----------
// The worker reads them from the store (all of them, 4 KB) and hands the screen what a card shows of each, cut to the
// cards' 48 bytes (phrase_preview, core/phrases.h). A tap names a phrase by its place in the list; the state machine
// reads the phrase itself from the store (app_sm_phrase). No initialisers: zeroed, so in .bss, which is PSRAM
struct PhraseList {
  int n;
  uint32_t gen;  // the list's generation in the store (config_each_phrase): a tap names its phrase by place and this
  char s[PHRASES_MAX][48];
};
static PhraseList phrase_list;  // written by the worker, under phrase_mux
static PhraseList P;            // the frame task's copy
static portMUX_TYPE phrase_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t phrase_gen;  // goes up when phrase_list changes: the frame task then takes a copy
static uint32_t phrase_seen;

// ---------- The transcription profiles, for Settings, Transcription: which exist, and what each is called ----------
// The worker reads them from the store whenever it reads the stored settings, and hands the screens their names and a
// line under each (the endpoint's host, or the model when the host is the name already, and the language); never a
// key. Which one is
// in use is Info's. No initialisers: zeroed, so in .bss, which is PSRAM
struct ProfileList {
  unsigned used;  // bit k: profile k exists
  char title[CONFIG_PROFILES][48], sub[CONFIG_PROFILES][48];
};
static ProfileList profile_list;  // written by the worker, under profile_mux
static ProfileList PL;            // the frame task's copy
static portMUX_TYPE profile_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t profile_gen;  // goes up when profile_list changes: the frame task then takes a copy
static uint32_t profile_seen;

// The preferences this screen owns (config_store keeps them): changed on the frame task, saved by the worker a
// moment after the last change
static ui_prefs_t prefs = {.brightness = UI_PREFS_DEFAULT_BRIGHTNESS, .always_on = UI_PREFS_DEFAULT_ALWAYS_ON, .dim_s = UI_PREFS_DEFAULT_DIM_S,
                           .beep_volume = UI_PREFS_DEFAULT_BEEP_VOL, .bluetooth = UI_PREFS_DEFAULT_BLUETOOTH};
static volatile uint32_t prefs_save_at;  // halo_ms() | 1 when to save; 0 — nothing to save

// ---------- Jobs for the worker ----------
enum : uint32_t {
  JOB_PIN = 1 << 0,         // fetch the PIN (someone is at the device: this also lifts a lock left by wrong guesses)
  JOB_PIN_NEW = 1 << 1,     // draw a new one
  JOB_BLE_PAIR = 1 << 2,    // open the pairing window
  JOB_BLE_FORGET = 1 << 3,  // forget the paired computer
  JOB_BEEP = 1 << 4,        // the volume changed: apply it and let it be heard
  JOB_INFO = 1 << 5,        // look again now
  JOB_BLE_SWITCH = 1 << 6,  // Bluetooth was switched on or off (prefs.bluetooth)
  JOB_PHRASES = 1 << 7,     // read the phrases again
  JOB_BOOTLOADER = 1 << 8,  // restart into the ROM bootloader, to be flashed (ui_update.h: the person said yes)
  JOB_UPDATE_ASKED = 1 << 9,  // a computer asked to flash: ask on the screen, or restart if set not to ask
};
static volatile uint32_t jobs;
static volatile int job_layout = -1, job_send_key = -1, job_orient = -1;  // a stored setting to change (−1 — none)
static volatile int job_unasked = -1;  // "Update firmware without asking" switched on the device: 0 / 1 (−1 — no)
static volatile int job_saver = -1;    // "Battery saver" switched on the device: 0 / 1 (−1 — no)
static volatile int job_profile = -1;  // the transcription profile chosen on the device (−1 — none)
static volatile int bt_request = -1;     // the Bluetooth switch thrown from the settings page: 0 / 1 (−1 — no)
static ui_prefs_t prefs_request;         // ui_set_prefs: every preference at once, under prefs_req_mux
static uint32_t prefs_request_erase;     // and the store's erase count at the save that brought them
static bool prefs_requested;
static portMUX_TYPE prefs_req_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t bt_show_until;  // ui_show_bluetooth: open its screen, until this halo_ms() | 1 (0 — no)
// Quiet (ui_quiet, ui.h): the chip may sleep, so nothing here wakes by the clock more often than it must. The worker
// then waits for a job instead of waking every 5 ms, which is why whoever leaves it one wakes it (worker_wake): the
// frame task, ui.h's setters
#define QUIET_FRAME_MS 1000    // the dark screen's frames
#define QUIET_PWR_POLL_MS 200  // the looks at the power chip: the longest a press of PWR waits to be noticed
#define QUIET_WORKER_MS 1000   // the worker's look at what nobody tells it of (the store erased from the settings page)
static volatile bool quiet;
static TaskHandle_t worker_handle;  // written once, by the worker as it starts
static void worker_wake() {
  const TaskHandle_t t = worker_handle;
  if (t) xTaskNotifyGive(t);
}
static void job(uint32_t bits) {
  if (DEMO) return;  // demo mode: the worker does nothing for the screens
  __atomic_fetch_or(&jobs, bits, __ATOMIC_RELAXED);
  worker_wake();
}
static void prefs_changed() {
  if (DEMO) return;  // demo mode: the screens change a copy, which is never stored
  prefs_save_at = (halo_ms() + 800) | 1;
}

// The keyboard layouts, in the settings page's order: the stored name, and what the picker calls it. The font has
// Latin letters only, so the two Ukrainian layouts are named in English here. `brief` is the system in few enough
// letters to fit after the name in the settings list, where neither "macOS" nor "PC" would tell it from another
struct LayoutChoice {
  const char *id, *label, *os, *brief = nullptr;
};
static const LayoutChoice LAYOUTS[] = {
    {"us", "English (US)", "Any computer"},
    {"uk", "English (UK)", "Windows / Linux"},
    {"us-intl", "English (US Intl)", "Windows / Linux"},
    {"de", "Deutsch", "Windows / Linux"},
    {"es", "Español (España)", "Windows / Linux"},
    {"es-la", "Español (Latam)", "Windows / Linux"},
    {"fr", "Français (AZERTY)", "Windows / Linux"},
    {"it", "Italiano", "Windows / Linux"},
    {"hu", "Magyar", "Windows / Linux"},
    {"abnt2", "Português (Brasil)", "Windows / Linux"},
    {"pt", "Português (Portugal)", "Windows / Linux"},
    {"se", "Svenska", "Windows / Linux"},
    {"ua", "Ukrainian", "Windows / Linux"},
    {"hu-mac-ansi", "Magyar", "macOS (ANSI)", "Mac ANSI"},
    {"hu-mac-iso", "Magyar", "macOS (ISO)", "Mac ISO"},
    {"se-mac", "Svenska", "macOS"},
    {"ua-mac", "Ukrainian", "macOS"},
};
#define N_LAYOUTS (int)(sizeof(LAYOUTS) / sizeof(LAYOUTS[0]))

// ---------- BOOT and PWR while a menu is open (core/menukey.h) ----------
// The button task hands a press over as the top or the bottom one (ui_menu_take), if it is the menu's; the frame acts on
// it at its next frame (menu_keys, below the screens), and says each frame, for the presses after it, what is open
static volatile uint32_t mk_queue;  // the presses since the last frame: 1 << menukey_role_t
// What is open, as of the last frame, in one byte so that a press never sees half of one frame and half of the next:
// MK_SHOWN — a menu is on the screen, and not closing; MK_CLOSING — the first screen over the main one is closing to it
enum : uint8_t { MK_SHOWN = 1, MK_CLOSING = 2 };
static volatile uint8_t mk_state;
static volatile uint32_t mk_at;     // when the frame said so (esp_timer, ms; 32 bits, read whole by the button task)

// What the screens take from outside and send out of the UI: the microphone's level, the battery, the device's name,
// an event for the state machine, a tone. A bring-up build passes them through ui_debug.h, whose overrides and demo
// mode stand in
#if UI_DEBUG
#include "ui_debug.h"
#define MIC_LEVEL() dbg_level()
#define BATTERY() dbg_battery()
#define DEV_NAME() dbg_name()
#define SM_POST(e) dbg_post(e)
#define PHRASE_POST(k) dbg_phrase(k, P.gen)
#define TONE(t) dbg_tone(t)
#else
#define MIC_LEVEL() model_level
#define BATTERY() halo_battery()
#define DEV_NAME() dev_name
#define SM_POST(e) app_sm_post(e)
#define PHRASE_POST(k) app_sm_phrase(k, P.gen)
#define TONE(t) beeper_play(t)
#endif

// While the screen is dimmed the whole picture sits a few pixels off its place (ui_power.h sets by how much): every
// screen's layout takes its view through this
static float pw_shift_x, pw_shift_y;
static HaloView shifted(const HaloView &v) {
  HaloView s = v;
  s.x += pw_shift_x, s.y += pw_shift_y;
  return s;
}

// halo_nav_back(), noted for bt_show_tick (below): the back starts only in the next frame's update
static bool nav_backing;
static void nav_back() {
  nav_backing = true;
  halo_nav_back();
}

// A screen's single drawing items are declared as Item, not HaloItem. HaloItem's members have default initialisers
// (scale 1, alpha 1, ...), so a plain static one is constant-initialised: it lands in .data, which stays in internal
// RAM (linker.lf moves only .bss to PSRAM). A constructor that is not constexpr makes the initialisation dynamic: the
// object lands in .bss, in PSRAM, and the same defaults are written into it before app_main, as they already are for
// the items inside this file's Buttons, Sliders and Options
struct Item : HaloItem {
  Item() {}
};

#include "ui_widgets.h"

#include "ui_shape.h"

#include "ui_settings.h"

#include "ui_phrases.h"

#include "ui_record.h"

#include "ui_setup.h"

#include "ui_off.h"

#include "ui_update.h"

#include "ui_charge.h"

#include "ui_power.h"

// ---------- BOOT and PWR in a menu: what this frame does with them ----------
// What covers the screen decides (core/menukey.h): the uppermost of the power-off countdown, the question to flash (up
// until it has faded, so that a press while it is still on the screen does nothing to what is under it), the setup
// screen, a screen over the main one (not one already closing to it: the press is then for the main screen, where it
// does nothing). lit — the screen as it was when the presses came, before this frame's power_tick lit it for them: a
// press on a dimmed or dark screen only lights it. The bottom one first, each against the screen as the one before left
// it: both at once, and the top one finds whatever the bottom one did
static void menu_keys(uint32_t keys, bool lit) {
  for (const menukey_role_t role : {MENUKEY_BOTTOM, MENUKEY_TOP}) {
    if (!(keys & 1u << role)) continue;
    menukey_ctx_t c = {};
    c.layer = off_up                                    ? MENUKEY_LAYER_COUNTDOWN
              : upd_up                                  ? MENUKEY_LAYER_UPDATE
              : M.setup                                 ? MENUKEY_LAYER_SETUP
              : !halo_nav_at_home() && !halo_nav_closing() ? MENUKEY_LAYER_SCREEN
                                                        : MENUKEY_LAYER_MAIN;
    c.lit = lit;
    c.update_asking = upd_asking();
    c.setup_back = M.setup_exit;
    const menukey_action_t a = menukey_action(role, &c);
    ESP_LOGI(TAG, "%s button in a menu: %s", role == MENUKEY_TOP ? "top" : "bottom", menukey_action_name(a));
    switch (a) {
      case MENUKEY_BACK: nav_back(); break;  // from the screen in place, or from the one opening (once it is in place)
      case MENUKEY_NOT_NOW: upd_not_now(); break;
      case MENUKEY_SETUP_BACK: SM_POST(EV_SETUP_EXIT); break;  // as its Back button does
      case MENUKEY_NOTHING: break;
    }
  }
}

// ---------- The frame ----------
enum { FR_NAV, FR_SETUP, FR_DARK, FR_OFF, FR_UPDATE, FR_CHARGE };
static int fr_mode = FR_NAV;  // what draw() draws: set at the end of update, so both see the same frame
static volatile bool charging;  // ui_charging(): the board charges, and VocaKey has not been started
static bool charge_up;          // its screen is up, or on its way out
#if UI_DEBUG
#define CHARGING() (charging || dbg.charge > 0)  // `ui charge 1`: the screen alone, VocaKey running behind it
#else
#define CHARGING() charging
#endif

// A press could not start a dictation for want of a computer (ui_show_bluetooth): the Bluetooth screen, over whatever
// is open — unless it is what is open, which it is if it was laid out in the frame before this one. Halo opens a
// screen only when no transition is under way, so the request is kept, for a second at most, until the screen has in
// fact been entered. Every frame the screens are up, before they are updated.
// A screen that asked to go back in the frame before (nav_back: a phrase was tapped, and that is what found no
// computer) is still up now: Halo starts the back in this frame's update, after this, and a screen opened now would be
// the one it closes. So not this frame; from the next the back is under way, and Halo opens nothing until it is over
static void bt_show_tick() {
  const bool open = bt_laid, backing = nav_backing;
  bt_laid = nav_backing = false;
  const uint32_t until = bt_show_until;
  if (!until || backing) return;
  if (open || (int32_t)(halo_ms() - until) > 0) {
    bt_show_until = 0;
    return;
  }
  bt_entered = false;
  halo_nav_open(BT_SCREEN);
  if (bt_entered) bt_show_until = 0;
}

static void model_take() {
#if UI_DEBUG
  dbg_latch();
  if (demo) return dbg_apply();  // demo mode: the model and the worker's findings stay as they were
#endif
  const uint32_t gen = M.setup_gen;
  portENTER_CRITICAL(&model_mux);
  M = model;
  if (M.setup_gen != gen) memcpy(qr_rows[1], qr_rows[0], sizeof(qr_rows[0])), qr_n[1] = qr_n[0];
  portEXIT_CRITICAL(&model_mux);
  if (info_gen != info_seen) {
    portENTER_CRITICAL(&info_mux);
    I = info, info_seen = info_gen;
    portEXIT_CRITICAL(&info_mux);
  }
  if (phrase_gen != phrase_seen) {
    portENTER_CRITICAL(&phrase_mux);
    P = phrase_list, phrase_seen = phrase_gen;
    portEXIT_CRITICAL(&phrase_mux);
  }
  if (profile_gen != profile_seen) {
    portENTER_CRITICAL(&profile_mux);
    PL = profile_list, profile_seen = profile_gen;
    portEXIT_CRITICAL(&profile_mux);
  }
#if UI_DEBUG
  dbg_apply();
#endif
}

static void update(float dt) {
  power_finger_raw();    // the finger as the touch chip has it: power_tick moves the one that woke a dimmed screen
  halo_finger_update();  // the finger — once a frame, first
  diag_beat_ui();
  model_take();
  // BOOT and PWR pressed in a menu since the last frame, and whether the screen was lit for them: fully, not on its
  // way to dimmed or dark, which halfway through already looks it. Such a press lights the screen, in this same frame
  // (power_tick takes it as a hardware button's): a menu's press needs no ui_note_hw_button, whose frame could come after
  // this one
  const uint32_t keys = __atomic_exchange_n(&mk_queue, 0, __ATOMIC_RELAXED);
  const bool lit = pw_mode == PW_ACTIVE;
  if (keys) model_hw_button = true;
  off_tick(dt);     // PWR held down: the countdown to the power chip switching the board off
  upd_tick(dt);     // the computer asks to flash new firmware
  power_tick(dt);   // dimming and brightness; hides a touch that only woke a black screen
  record_tick(dt);  // the main screen follows the state machine whatever is on top of it
  const bool charge = CHARGING();
  charge_up |= charge;
  const int mode = off_up            ? FR_OFF
                   : pw_mode == PW_DARK ? FR_DARK
                   : charge_up          ? FR_CHARGE
                   : upd_up             ? FR_UPDATE
                   : M.setup            ? FR_SETUP
                                        : FR_NAV;
  if (mode != fr_mode) fr_mode = mode, halo_damage_all();  // another layer: everything from scratch
  if (keys) menu_keys(keys, lit);
  if (mode == FR_NAV) bt_show_tick();
  switch (mode) {
    case FR_OFF: off_update(); break;
    case FR_UPDATE: upd_update(dt); break;
    case FR_SETUP: setup_update(dt); break;
    case FR_CHARGE: charge_up = charge_update(dt, !charge); break;
    case FR_NAV: halo_nav_update(dt); break;  // transitions, the top screen's update, the screens' layout
  }
  // For the presses after this frame: what is open. Closing: the first screen over the main one on its way back to
  // it, or the question fading out after its answer (or its time running out) — still the bottom button's, so that a
  // second Back or Not now is not an Undo, and no longer the top one's, which is for what is under it (a dictation,
  // upright, on the main screen). menukey_is_menus. The power-off countdown is not a menu: over a menu, that menu's
  // presses go to it and do nothing (menu_keys); over the main screen, BOOT does what it always did there
  const bool nav_closing = halo_nav_closing();
  const bool shown = upd_until || M.setup || (!halo_nav_at_home() && !nav_closing);
  const bool closing = !shown && (nav_closing || upd_up);
  mk_state = (shown ? MK_SHOWN : 0) | (closing ? MK_CLOSING : 0);
  mk_at = (uint32_t)(esp_timer_get_time() / 1000);
#if UI_DEBUG
  dbg_frame();  // `ui grab`: this frame, whole, for the computer
#endif
}

static void draw() {  // for each band with changes, on a black background
  switch (fr_mode) {
    case FR_OFF: off_draw(); break;
    case FR_UPDATE: upd_draw(); break;
    case FR_SETUP: setup_draw(); break;
    case FR_CHARGE: charge_draw(); break;
    case FR_NAV: halo_nav_draw(); break;
  }
}

// ---------- The worker: Halo's own loop, and whatever must not run on the frame task ----------
static void profiles_refresh();
static void info_refresh(bool with_config) {
  Info n;
  portENTER_CRITICAL(&info_mux);
  n = info;
  portEXIT_CRITICAL(&info_mux);
  n.sta = net_wifi_sta_info(n.ssid, sizeof(n.ssid), n.ip, sizeof(n.ip));
  if (!n.sta) n.ssid[0] = n.ip[0] = 0;
  n.host = (int)hid_kbd_host();
#if CONFIG_VOCAKEY_ENABLE_BLE
  n.ble_bonded = ble_kbd_bonded();
#endif
  if (with_config) {
    static app_config_t cfg;  // large: not on this task's stack
    if (config_load(&cfg) == ESP_OK) {
      n.layout = 0;
      for (int i = 0; i < N_LAYOUTS; i++)
        if (!strcmp(config_kbd_layout(&cfg), LAYOUTS[i].id)) n.layout = i;
      n.send_key = (int)cfg.send_key, n.orient = (int)cfg.orientation;
      n.update_unasked = cfg.update_unasked;
      n.battery_saver = cfg.battery_saver;
      n.profile = cfg.stt_profile;
      memset(&cfg, 0, sizeof(cfg));  // it held both secrets
    }
    profiles_refresh();
  }
  portENTER_CRITICAL(&info_mux);
  memcpy(n.pin, info.pin, sizeof(n.pin));  // the PIN is set by its own jobs
  const bool same = info_same(n, info);
  info = n;
  portEXIT_CRITICAL(&info_mux);
  if (!same) info_changed();
}

// The profiles from the store, for the screens: which exist, their names and the line under each. One at a time, each
// wiped after: it holds a key. A profile whose load fails is left out
static void profiles_refresh() {
  static ProfileList n;           // in PSRAM (ui is in linker.lf), not on this task's stack
  static stt_profile_t p;         // likewise
  memset(&n, 0, sizeof(n));       // every byte: the lists are compared whole
  for (int k = 0; k < CONFIG_PROFILES; k++) {
    bool used = false;
    if (config_load_profile(k, &p, &used) != ESP_OK || !used) continue;
    // Profile 0's empty endpoint is the default one
    const char *url = k == 0 ? config_stt_url(&p) : p.url;
    char host[sizeof(n.sub[0])];
    sttprof_title(k, p.name, url, n.title[k], sizeof(n.title[k]));
    sttprof_host(url, host, sizeof(host));
    // The title is the name, or without one "VocaKey server" for that server's endpoint, or the host (core/sttprof.c).
    // Under it the host, or the model when the host is the title already; and the language, if one is set: two
    // profiles of one service that differ only in it are then told apart
    const char *what = strcmp(host, n.title[k]) ? host : config_stt_model(&p);
    strlcpy(n.sub[k], what, sizeof(n.sub[k]));  // cut to fit, as the card cuts it again to its width
    if (p.language[0]) {
      if (n.sub[k][0]) strlcat(n.sub[k], ", ", sizeof(n.sub[k]));
      strlcat(n.sub[k], p.language, sizeof(n.sub[k]));
    }
    n.used |= 1u << k;
  }
  memset(&p, 0, sizeof(p));
  portENTER_CRITICAL(&profile_mux);
  const bool same = !memcmp(&n, &profile_list, sizeof(n));
  if (!same) profile_list = n;
  portEXIT_CRITICAL(&profile_mux);
  if (!same) {
    profile_gen = profile_gen + 1;
    halo_frame_wake();
  }
}

// The phrases from the store, for the screen: the start of each, read one at a time (config_each_phrase). A list that
// could not be read leaves the one shown
static void phrases_refresh() {
  static PhraseList n;  // in PSRAM (ui is in linker.lf), not on this task's stack
  memset(&n, 0, sizeof(n));  // every byte, the ones after each preview's end too: the lists are compared whole
  const esp_err_t err = config_each_phrase(
      [](int k, const char *text, void *arg) {
        PhraseList &l = *(PhraseList *)arg;
        if (k >= PHRASES_MAX) return;
        phrase_preview(text, l.s[k], sizeof(l.s[k]));
        l.n = k + 1;
      },
      &n, &n.gen);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "could not read the phrases");
    return;
  }
  portENTER_CRITICAL(&phrase_mux);
  const bool same = !memcmp(&n, &phrase_list, sizeof(n));
  if (!same) phrase_list = n;
  portEXIT_CRITICAL(&phrase_mux);
  if (!same) {
    phrase_gen = phrase_gen + 1;
    halo_frame_wake();
  }
}

static void info_pin(const char *pin) {
  portENTER_CRITICAL(&info_mux);
  strlcpy(info.pin, pin, sizeof(info.pin));
  portEXIT_CRITICAL(&info_mux);
  info_changed();
}

// A stored setting changed on the device. It is written in one step (config_update), so that a save from the
// settings page at the same moment keeps its own fields and this one keeps its own; then the state machine reloads
// and applies everything when it is quiet, as after a save from that page. What the screens know of the stored
// settings (info) follows at once: the picker has already shown the choice, and the twice-a-second look at the
// network would otherwise publish the old one again until the stored settings are next read
struct SettingEdit {
  int layout, send_key, orient, unasked, saver;  // −1 — leave as stored
};
static void store_setting(int layout, int send_key, int orient, int unasked, int saver, uint32_t erase_seen) {
  SettingEdit e = {layout >= 0 && layout < N_LAYOUTS ? layout : -1, send_key >= 0 && send_key < SEND_KEY_COUNT ? send_key : -1,
                   orient >= 0 && orient < ORIENT_COUNT ? orient : -1, unasked == 0 || unasked == 1 ? unasked : -1,
                   saver == 0 || saver == 1 ? saver : -1};
  const esp_err_t err = config_update(
      [](app_config_t *cfg, void *arg) {
        const SettingEdit &e = *(const SettingEdit *)arg;
        if (e.layout >= 0) strlcpy(cfg->kbd_layout, LAYOUTS[e.layout].id, sizeof(cfg->kbd_layout));
        if (e.send_key >= 0) cfg->send_key = (send_key_t)e.send_key;
        if (e.orient >= 0) cfg->orientation = (orient_t)e.orient;
        if (e.unasked >= 0) cfg->update_unasked = e.unasked == 1;
        if (e.saver >= 0) cfg->battery_saver = e.saver == 1;
      },
      &e, erase_seen);
  if (err == ESP_ERR_INVALID_STATE) return;  // erased meanwhile: the erase wins, and the worker reads the store again
  if (err != ESP_OK) {  // the screens go back to what is stored when it is next read (the worker, 0.4 s on)
    ESP_LOGE(TAG, "could not store the setting");
    return;
  }
  portENTER_CRITICAL(&info_mux);
  if (e.layout >= 0) info.layout = e.layout;
  if (e.send_key >= 0) info.send_key = e.send_key;
  if (e.orient >= 0) info.orient = e.orient;
  if (e.unasked >= 0) info.update_unasked = e.unasked == 1;
  if (e.saver >= 0) info.battery_saver = e.saver == 1;
  portEXIT_CRITICAL(&info_mux);
  info_changed();
  // Which way up does not wait for the state machine, which holds a reload back while a dictation is in flight
  if (e.orient >= 0) orient_set_mode((orient_t)e.orient);
  app_sm_post(EV_SETTINGS_CHANGED);
}

// A profile chosen on the device (Settings, Transcription): put in use, then the state machine reloads the settings
// when it is quiet, as after any change made here. One that has gone since the list was read (deleted on the settings
// page) is refused by the store. The picker showed it in use at the tap, ahead of the store (I.profile): the screens
// take info again, which still has the one in use, or they would go on showing the refused one, since a read of the
// store that finds info unchanged does not hand it over
static void use_profile(int k, uint32_t erase_seen) {
  const esp_err_t err = config_use_profile(k, erase_seen);
  if (err != ESP_OK) {
    // ESP_ERR_INVALID_STATE: erased meanwhile, and the erase wins
    if (err != ESP_ERR_INVALID_STATE) ESP_LOGW(TAG, "profile %d not put in use (%s)", k + 1, esp_err_to_name(err));
    info_changed();
    return;
  }
  portENTER_CRITICAL(&info_mux);
  info.profile = k;
  portEXIT_CRITICAL(&info_mux);
  info_changed();
  app_sm_post(EV_SETTINGS_CHANGED);
}

static SemaphoreHandle_t started;
static volatile bool start_ok;

static void worker_task(void *) {
  worker_handle = xTaskGetCurrentTaskHandle();
  // Before the first frame: springs, curves, text metrics, the screens' static parts, the stored preferences
  K_PRESS = halo_spring(0.222f / 3, 0.70f);        // press: 3 times faster than expressive fast
  K_RELEASE = halo_spring(HALO_M3X_SLOW);          // release — slow, with a slight bounce
  K_GROUP_PRESS = halo_spring(0.222f / 2, 0.70f);  // the main screen's row of buttons
  K_M3_FAST = halo_spring(HALO_M3_FAST);
  K_M3_DEFAULT = halo_spring(HALO_M3_DEFAULT);
  K_M3X_FAST = halo_spring(HALO_M3X_FAST);
  K_POWER = halo_spring(0.25f, 1);
  K_LEVEL = halo_spring(0.12f, 1);
  halo_ease_make(EASE_SHARP, 0, 0, 0, 1);
  halo_ease_make(EASE_EMPH, 0.4f, 0, 0.2f, 1);
  MID_TITLE = halo_text_mid(t_title, "Settings");
  MID24 = halo_text_mid(t24, "Ready");
  MID20 = halo_text_mid(t20, "Ready");
  MID_N48 = halo_text_mid(n48, "0123456789");
  MID_N13 = halo_text_mid(n13, "1234");
  MID_D24 = halo_text_mid(t24, "1234");
  MID_IC18 = halo_text_mid(ic18, "\uf1eb");
  MID_IC24 = halo_text_mid(ic24, "\uf013");
  MID_IC32 = halo_text_mid(ic32, "\uf067");
  MID_IC56 = halo_text_mid(ic56, "\uf130");
  if (config_load_ui_prefs(&prefs) != ESP_OK) ESP_LOGW(TAG, "preferences not read; using the defaults");
  beeper_set_volume(prefs.beep_volume);
  settings_build();
  phrases_build();
  record_build();
  setup_build();
  off_build();
  charge_build();
  power_build();
  halo_nav_begin(RECORD);  // home is the main screen; Settings and the rest open over it, back — from the left edge
#if UI_DEBUG
  halo_command("ui", dbg_command);
  // The measurement harness (perf_bench.h, test/device/README.md)
  halo_command("stt", perf_stt_command);
  halo_command("kbd", perf_kbd_command);
  halo_command("sleep", sleep_gate_command);  // the chip's sleep while the screen is dark (sleep_gate.h)
  halo_command("radio", radio_probe_command);  // what the radios and the network do to it (radio_probe.h)
#endif

  HaloConfig cfg;
  cfg.name = "vocakey";
  cfg.brightness = pw_start_level();
  // One core draws. The second would be a helper task on core 0, the radio's core, and the frame task waits for its
  // half of every wide band with no timeout: a busy Wi-Fi or Bluetooth stack would freeze the screen
  cfg.two_cores = false;
  // Two bands of 11.8 KB instead of three: one being drawn while the other goes out. They are internal DMA memory,
  // which the radios need more than a third band helps a single drawing core
  cfg.buffers = 2;
#if CONFIG_VOCAKEY_ENABLE_HID
  cfg.report_ms = 0;  // the frame-rate line belongs to bring-up builds
#endif
  start_ok = halo_begin(update, draw, cfg);
  if (start_ok) {
    // The clock stays at full speed while the screen is lit. Halo would drop it to 80 MHz whenever the screen is
    // still, a dictation's upload or typing under a lit screen included; ui_power.h lets it do that only while the
    // screen is dimmed or dark (pw_cpu)
    halo_cpu_scaling(false);
  }
  xSemaphoreGive(started);

  // Charging, only Halo's own loop: the rest of this task asks the network, the keyboard and Bluetooth, which have
  // not been started (charge.h)
  while (charging) {
    halo_loop_step();
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
  }

  uint32_t info_at = 0, config_at = 0, erase_seen = config_erase_count();
  bool config_seen = false, phrases_seen = false;
  for (;;) {
    // Its port commands and log (bring-up builds), then a 5 ms nap, or in the quiet a wait for a job (worker_wake).
    // Also when Halo refused to start: this loop is what tells it, five seconds in, that the start was a good one, so
    // that the next one is normal again
    halo_loop_step();
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(quiet ? QUIET_WORKER_MS : 5));
    // Wi-Fi's power saving as the quiet's start or end asked for it (net_wifi.h): from here, because the call waits
    // for the Wi-Fi task and whoever starts or ends the quiet (the frame task, for one) must not
    net_wifi_ps_sync();
#if UI_DEBUG
    dbg_worker();
#endif
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);

    // The Bluetooth switch thrown from the settings page: what a tap on it does on its own screen
    const int bt = __atomic_exchange_n(&bt_request, -1, __ATOMIC_RELAXED);
    if (bt >= 0 && !DEMO && (prefs.bluetooth != 0) != (bt != 0)) {
      prefs.bluetooth = bt != 0;
      // Stored at once, not a moment later as a tap on the screen is: the page may export right after, and reads the
      // switch back from the store (a later save of the screen's own changes, if one is due, writes the same)
      const ui_prefs_t p = prefs;
      const esp_err_t err = config_save_ui_prefs(&p, erase_seen);
      if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) ESP_LOGE(TAG, "could not store the preferences");
      job(JOB_BLE_SWITCH | JOB_INFO);
    }
    // Every preference at once, from a settings file imported on the settings page (the state machine hands them over
    // once a save of it can apply): what a tap on each control would do, so the screen follows at its next frame (an
    // open Display or Sound screen's slider too), the tones take the volume and the switch is thrown if it moved. Stored
    // at once, not a moment later as a slider's drag is: the page reads them back from the store, for the next export
    portENTER_CRITICAL(&prefs_req_mux);
    const bool asked = prefs_requested;
    const ui_prefs_t ask = prefs_request;
    const uint32_t ask_erase = prefs_request_erase;
    prefs_requested = false;
    portEXIT_CRITICAL(&prefs_req_mux);
    // Against the erase count of the save that brought them, not this loop's: an erase from the page after that save
    // makes them the device's as it was, and the store refuses them
    const esp_err_t ask_err = asked && !DEMO ? config_save_ui_prefs(&ask, ask_erase) : ESP_OK;
    if (asked && !DEMO && ask_err == ESP_ERR_INVALID_STATE) {
      ESP_LOGW(TAG, "a settings file's preferences dropped: the device was erased after the save that brought them");
    } else if (asked && !DEMO) {
      if (ask_err != ESP_OK) ESP_LOGE(TAG, "could not store the preferences");
      const bool bt_switched = (ask.bluetooth != 0) != (prefs.bluetooth != 0);
      // The file's values win over a change made on the screen and not saved yet: this replaces it. prefs_save_at stays
      // as it is, so that a change the frame task makes after this line is still saved; a save already due writes the
      // file's values again
      prefs = ask;
      // The screen wakes, as for a button: dimmed or dark, it was so under the old Always On and dimming, which the
      // frame looks at only on the way there; lit, the time to dim starts again under the new ones
      model_prefs_taken = true;
      halo_frame_wake();
      beeper_set_volume(prefs.beep_volume);
      // The rest of the save (rotation, layout, Send key, Updates) is in the store now too: the screens read it again
      uint32_t bits = JOB_INFO;
      if (bt_switched) bits |= JOB_BLE_SWITCH;
      job(bits);
      ESP_LOGI(TAG, "preferences taken from a settings file");
    }
    // An erase from the settings page wipes the preferences, the settings and the PIN along with the credentials.
    // What is held here is then of the device as it was: a preference changed a moment ago and not yet saved must not
    // be written over the defaults, nor a stored setting changed on the screen and not yet stored (the store itself
    // refuses either if it slips in after this look), the defaults are read in, the screens' copy of the stored
    // settings follows ("without asking" is off again), and the PIN the Wi-Fi screen shows is no longer the one that
    // works — that screen asks for the new one when it is up. First of all: what follows must see the store as it is
    const uint32_t erased = config_erase_count();
    if (erased != erase_seen) {
      erase_seen = erased;
      prefs_save_at = 0;
      job_layout = -1;
      job_send_key = -1;
      job_orient = -1;
      job_unasked = -1;
      job_saver = -1;
      job_profile = -1;
      ui_prefs_t p = prefs;
      if (config_load_ui_prefs(&p) == ESP_OK) {
        const bool bt_changed = p.bluetooth != prefs.bluetooth;
        prefs = p;
        halo_frame_wake();
        beeper_set_volume(p.beep_volume);
        if (bt_changed) job(JOB_BLE_SWITCH);
      }
      info_pin("");
      info_refresh(true);
      phrases_refresh();  // gone with the rest
    }
    // A stored setting changed on the screen, stored before any job is looked at: a request to flash that arrives as
    // "without asking" is switched off must find it off in the store
    const int layout = __atomic_exchange_n(&job_layout, -1, __ATOMIC_RELAXED);
    const int send_key = __atomic_exchange_n(&job_send_key, -1, __ATOMIC_RELAXED);
    const int orient = __atomic_exchange_n(&job_orient, -1, __ATOMIC_RELAXED);
    const int unasked = __atomic_exchange_n(&job_unasked, -1, __ATOMIC_RELAXED);
    const int saver = __atomic_exchange_n(&job_saver, -1, __ATOMIC_RELAXED);
    const int profile = __atomic_exchange_n(&job_profile, -1, __ATOMIC_RELAXED);
    const bool stored = layout >= 0 || send_key >= 0 || orient >= 0 || unasked >= 0 || saver >= 0 || profile >= 0;
    if (layout >= 0 || send_key >= 0 || orient >= 0 || unasked >= 0 || saver >= 0) {
      store_setting(layout, send_key, orient, unasked, saver, erase_seen);
    }
    if (profile >= 0) use_profile(profile, erase_seen);
#if UI_DEBUG
    dbg_worker(erase_seen);  // the delayed `ui saver`: a change stored as the settings page stores one
#endif
    uint32_t todo = __atomic_exchange_n(&jobs, 0, __ATOMIC_RELAXED);
    // A computer asked to flash. Whether to ask is read from the store now, not from what the screens last read
    // (info): a page that just switched "without asking" off must be obeyed at once. Asked: the question goes up.
    // Not to be asked: the layer shows the restart, and the device goes, as if Restart had been tapped
    if (todo & JOB_UPDATE_ASKED) {
      static app_config_t cfg;  // large: not on this task's stack
      // In demo mode (begun since the request) only the question: demo mode never restarts anything
      const bool unasked = !DEMO && config_load(&cfg) == ESP_OK && cfg.update_unasked;
      memset(&cfg, 0, sizeof(cfg));  // it held both secrets
      if (unasked) ESP_LOGW(TAG, "set to update without asking: restarting into the bootloader");
      upd_unasked = unasked;
      __atomic_fetch_add(&upd_asked, 1, __ATOMIC_RELAXED);
      halo_frame_wake();
      if (unasked) todo |= JOB_BOOTLOADER;
    }
    // Restart, on the question the computer's request raised. Typing stops first: the typing task lets go of any key
    // it holds while USB and Bluetooth are still up (a key left down over Bluetooth would repeat on the computer until
    // the link timed out). Then the network is left, as switching off does, so that the access point lets the device
    // straight back in after the flash (net_wifi.c); the half second is for both. Never returns
    if (todo & JOB_BOOTLOADER) {
      ESP_LOGW(TAG, "restarting into the ROM bootloader, to be flashed");
      net_wifi_leave();
      // Again and again: a typing job that starts meanwhile clears the flag it finds (hid_kbd.c)
      for (int i = 0; i < 10; i++) hid_kbd_abort(), vTaskDelay(pdMS_TO_TICKS(50));
      hid_kbd_restart_to_bootloader();
    }
    if (todo & (JOB_PIN | JOB_PIN_NEW)) {
      char pin[8] = "";
      if (todo & JOB_PIN_NEW) provisioning_new_pin(pin, sizeof(pin));
      else provisioning_pin(pin, sizeof(pin));
      info_pin(pin);
    }
#if CONFIG_VOCAKEY_ENABLE_BLE
    if (todo & JOB_BLE_SWITCH) {  // on: this is also what starts the Bluetooth stack if it was off at power-on
      const bool on = prefs.bluetooth;
      ble_kbd_set_enabled(on);
      hid_kbd_set_bluetooth(on);
    }
    if (todo & JOB_BLE_FORGET) ble_kbd_forget_all();
    if (todo & JOB_BLE_PAIR) ble_kbd_open_pairing();
#endif
    if (todo & JOB_BEEP) beeper_set_volume(prefs.beep_volume), beeper_play(BEEP_PRESS);
    // The phrases: once at the start, so that the list is there when it is first opened; then whenever it opens, and
    // after a save from the settings page
    if ((todo & JOB_PHRASES) || !phrases_seen) phrases_refresh(), phrases_seen = true;
    const uint32_t save_at = prefs_save_at;
    if (save_at && (int32_t)(halo_ms() - save_at) >= 0) {
      prefs_save_at = 0;
      const ui_prefs_t p = prefs;
      const esp_err_t err = config_save_ui_prefs(&p, erase_seen);
      if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) ESP_LOGE(TAG, "could not store the preferences");
    }

    // Twice a second: the network, the host. The stored settings, which the settings page in a browser changes
    // behind our back, only when a screen that shows them opens, and shortly after a change made here, once the
    // state machine has reloaded them
    if (stored) config_at = (now + 400) | 1;
    const bool due = config_at && (int32_t)(now - config_at) >= 0;
    if (todo || due || !config_seen || now - info_at >= 500) {
      const bool with_config = (todo & JOB_INFO) || due || !config_seen;
      info_refresh(with_config);
      info_at = now;
      if (with_config) config_seen = true, config_at = 0;
    }
  }
}

// ---------- Halo's port: commands only in a build that keeps the USB-Serial-JTAG console ----------
// With the USB keyboard in (the shipping build) the console is a CDC interface of the keyboard itself, and whatever
// computer it is plugged into could drive the screen and take screenshots of it — the PIN included. So no input there.
#if CONFIG_VOCAKEY_ENABLE_HID
extern "C" int halo_serial_in(void) {
  return -1;
}
#else
// Straight from the USB-Serial-JTAG controller's receive FIFO: a non-blocking read() of the console returns nothing
// unless that port's driver is installed, and the worker must never block here
extern "C" int halo_serial_in(void) {
  uint8_t c;
  return usb_serial_jtag_ll_read_rxfifo(&c, 1) == 1 ? c : -1;
}
// Text goes out through stdio like every other log line. A dump (a screenshot is 330 KB of pixels) goes straight into
// the controller's transmit FIFO, waiting for room: the console's own write gives up on a full FIFO after 50 ms and
// drops what did not fit, which is right for a log and ruins a picture. While a dump runs Halo keeps the log quiet,
// so nothing else is writing to the port
extern "C" size_t halo_serial_out(const uint8_t *buf, size_t n) {
  if (!halo_quiet) {
    const size_t w = fwrite(buf, 1, n, stdout);
    fflush(stdout);
    return w;
  }
  size_t done = 0;
  int64_t stalled = 0;
  while (done < n) {
    const int w = usb_serial_jtag_ll_write_txfifo(buf + done, n - done);
    if (w > 0) {
      done += w, stalled = 0;
      continue;
    }
    // Full: hand the packet over. A reading host empties the FIFO within a fraction of a millisecond, so look again
    // soon; only if it stays full give the CPU away, and after half a second of that give up
    usb_serial_jtag_ll_txfifo_flush();
    const int64_t now = esp_timer_get_time();
    if (!stalled) stalled = now;
    if (now - stalled > 500000) break;  // nobody is reading the port: let go rather than hang the worker
    if (now - stalled > 2000) vTaskDelay(1);
    else esp_rom_delay_us(40);
  }
  usb_serial_jtag_ll_txfifo_flush();
  return n;  // never 0: Halo's sender loops until everything is "written"
}
#endif

// ---------- ui.h ----------
// A setter that changes something wakes the frames (halo_frame_wake): a still screen computes a frame only every few
// refreshes (ui_power.h), and what is told here shows, or wakes the screen, at the next refresh, as on a moving one.
// The state machine repeats several of them twice a second whether or not anything changed; those wake nothing. The
// microphone's level, two hundred times a second, never does: only a recording shows it (and the screen is not still)
extern "C" esp_err_t ui_init(void) {
#if !CONFIG_VOCAKEY_ENABLE_HID
  // Halo's screenshot and trace dumps are binary: the console must not turn their 0x0A bytes into CR LF
  usb_serial_jtag_vfs_set_tx_line_endings(ESP_LINE_ENDINGS_LF);
#endif
  net_device_name(dev_name, sizeof(dev_name));  // here, on app_main's task: the frame task only reads it
  started = xSemaphoreCreateBinary();
  if (!started) return ESP_ERR_NO_MEM;
  // Core 1: Halo's interrupts (the panel's TE line, its DMA, the touch chip) land on the core that starts it, and
  // core 0 is the radio's. Priority 2: above idle, below everything that has a deadline
  if (xTaskCreatePinnedToCore(worker_task, "ui", 8192, nullptr, 2, nullptr, 1) != pdPASS) return ESP_ERR_NO_MEM;
  xSemaphoreTake(started, portMAX_DELAY);
  return start_ok ? ESP_OK : ESP_FAIL;
}

#define MODEL_SET(field, value)               \
  do {                                        \
    const auto v_ = (value);                  \
    portENTER_CRITICAL(&model_mux);           \
    const bool changed_ = model.field != v_;  \
    model.field = v_;                         \
    portEXIT_CRITICAL(&model_mux);            \
    if (changed_) halo_frame_wake();          \
  } while (0)

extern "C" void ui_set_state(app_state_t state) {
  portENTER_CRITICAL(&model_mux);
  // A recording starts from nothing. The length held here is still the last recording's: the capture task reports
  // the new one only once it has stored samples, which is after the press tone it leaves out, some frames from now.
  // Zeroed together with the state, no frame can show "Listening" over the last recording's timer and ring
  if (state == ST_RECORDING && model.state != ST_RECORDING) model.clip_ms = 0;
  const bool changed = model.state != state;
  model.state = state;
  portEXIT_CRITICAL(&model_mux);
  if (changed) halo_frame_wake();
}

extern "C" void ui_set_level(int percent) {
  model_level = percent < 0 ? 0 : percent > 100 ? 100 : percent;
}

extern "C" void ui_set_clip(uint32_t ms, int peak) {
  (void)peak;
  MODEL_SET(clip_ms, ms);
}

extern "C" void ui_note_hw_button(void) {
  model_hw_button = true;
  halo_frame_wake();
}

extern "C" bool ui_menu_take(bool boot) {
  // The top or the bottom one as the picture is turned now: as the person holding it saw the two when they pressed.
  // What is open as the last frame left it, if that was under a second ago: frames run at least 15 times a second,
  // dimmed or dark, so an older one means a frame task that has stopped, and BOOT then dictates as it does with no
  // screen at all. In the quiet the dark screen's frames are a second apart themselves (ui_quiet)
  // mk_at first, the clock after: a frame that runs between the two then only makes the clock later. The other way
  // round a frame could stamp mk_at after the clock was read, and the difference wrap to a stale one
  const uint32_t at = mk_at;
  const int32_t fresh_ms = quiet ? QUIET_FRAME_MS + 1500 : 1000;
  if (!start_ok || (int32_t)((uint32_t)(esp_timer_get_time() / 1000) - at) > fresh_ms) return false;
  const menukey_role_t role = menukey_role(boot, halo_flipped());
  const uint8_t st = mk_state;
  if (!menukey_is_menus(role, st & MK_SHOWN, st & MK_CLOSING)) return false;
  __atomic_fetch_or(&mk_queue, 1u << role, __ATOMIC_RELAXED);
  halo_frame_wake();
  return true;
}

extern "C" void ui_ask_update(void) {
  // The worker reads whether to ask, and then raises the question (upd_asked). Demo mode: the question, always
  // (its own counter, not the model, which demo mode does not read), and nothing that could restart. Demo mode asked
  // for and not yet begun (it begins at the next frame) counts: `ui demo 1` and then at once `ui ask update`
#if UI_DEBUG
  const bool demo_now = DEMO || dbg.want_demo;
#else
  const bool demo_now = DEMO;
#endif
  if (demo_now) {
    upd_unasked = false;
    __atomic_fetch_add(&upd_asked, 1, __ATOMIC_RELAXED);
    halo_frame_wake();
    return;
  }
  __atomic_fetch_or(&jobs, JOB_UPDATE_ASKED, __ATOMIC_RELAXED);
  worker_wake();
}

extern "C" void ui_full_speed(void) {
  pw_cpu(true);  // ui_power.h
}

extern "C" void ui_set_wifi(bool connected) {
  MODEL_SET(wifi, connected);
}

extern "C" void ui_set_usb(bool connected) {
  MODEL_SET(usb, connected);
}

extern "C" void ui_set_ble(int status) {
  MODEL_SET(ble, status);
}

extern "C" uint8_t ui_battery_percent(void) {
  const HaloBattery b = halo_battery();
  return b.ok && b.present ? b.percent : 100;
}

extern "C" void ui_charging(bool on) {
  charging = on;
  if (!on) run_from_us = esp_timer_get_time();
  if (!start_ok) return;  // before ui_init(): the first frame finds it
  halo_frame_wake();
  worker_wake();
}

extern "C" void ui_set_flip(bool flipped) {
  halo_flip(flipped);  // a request the frame task applies between frames
}

extern "C" void ui_set_pending(bool pending) {
  MODEL_SET(pending, pending);
}

static void model_text(char *dst, size_t cap, const char *text) {
  portENTER_CRITICAL(&model_mux);
  const bool changed = strncmp(dst, text ? text : "", cap - 1) != 0;
  strlcpy(dst, text ? text : "", cap);
  portEXIT_CRITICAL(&model_mux);
  if (changed) halo_frame_wake();
}

extern "C" void ui_set_status(const char *text) {
  model_text(model.status, sizeof(model.status), text);
}

extern "C" void ui_set_error(const char *text) {
  model_text(model.error, sizeof(model.error), text);
}

extern "C" void ui_clear_msg(void) {
  portENTER_CRITICAL(&model_mux);
  const bool changed = model.status[0] || model.error[0];
  model.status[0] = model.error[0] = 0;
  portEXIT_CRITICAL(&model_mux);
  if (changed) halo_frame_wake();
}

// The QR code's modules, as the generator hands them over
static uint64_t qr_new[QR_MAX];
static int qr_new_n;
static void qr_take(esp_qrcode_handle_t qr) {
  const int n = esp_qrcode_get_size(qr);
  if (n <= 0 || n > QR_MAX) return;
  for (int y = 0; y < n; y++) {
    uint64_t row = 0;
    for (int x = 0; x < n; x++)
      if (esp_qrcode_get_module(qr, x, y)) row |= 1ull << x;
    qr_new[y] = row;
  }
  qr_new_n = n;
}

extern "C" void ui_show_setup(const prov_info_t *info, bool can_exit) {
  // What a phone's camera reads to join the hotspot. Made here, on the caller's task: it takes a few milliseconds
  char payload[96];
  snprintf(payload, sizeof(payload), "WIFI:T:WPA;S:%s;P:%s;;", info->ssid, info->pass);
  esp_qrcode_config_t qc = ESP_QRCODE_CONFIG_DEFAULT();
  qc.display_func = qr_take;
  qc.max_qrcode_version = 10;
  qc.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
  qr_new_n = 0;
  if (esp_qrcode_generate(&qc, payload) != ESP_OK || !qr_new_n) ESP_LOGE(TAG, "no QR code for the hotspot");
  portENTER_CRITICAL(&model_mux);
  memcpy(qr_rows[0], qr_new, sizeof(qr_rows[0])), qr_n[0] = qr_new_n;
  model.prov = *info;
  model.setup = true, model.setup_exit = can_exit, model.setup_gen++;
  portEXIT_CRITICAL(&model_mux);
  halo_frame_wake();
}

extern "C" void ui_show_main(void) {
  MODEL_SET(setup, false);
}

extern "C" void ui_show_bluetooth(void) {
  bt_show_until = (halo_ms() + 1000) | 1;
  halo_frame_wake();
}

extern "C" void ui_set_bluetooth(bool on) {
  bt_request = on;
  worker_wake();
}

extern "C" void ui_set_prefs(const ui_prefs_t *p, uint32_t erase_count) {
  portENTER_CRITICAL(&prefs_req_mux);
  prefs_request = *p;
  prefs_request_erase = erase_count;
  prefs_requested = true;
  portEXIT_CRITICAL(&prefs_req_mux);
  worker_wake();
}

extern "C" void ui_phrases_changed(void) {
  // Not job(): in demo mode too. Reading them only changes the list the screen shows outside demo mode, and a demo
  // that ignored the save would leave the old list up after it
  __atomic_fetch_or(&jobs, JOB_PHRASES, __ATOMIC_RELAXED);
  worker_wake();
}

extern "C" void ui_settings_changed(void) {
  // Not job(), as ui_phrases_changed: in demo mode the worker's findings are not shown, and are taken afresh when it ends
  __atomic_fetch_or(&jobs, JOB_INFO, __ATOMIC_RELAXED);
  worker_wake();
}

extern "C" void ui_pwr_notify(TaskHandle_t task) {
  if (start_ok) halo_pwr_notify(task);
}

extern "C" void ui_quiet(bool on) {
  if (!start_ok) return;
  quiet = on;
  halo_frame_asleep_ms(on ? QUIET_FRAME_MS : 0);
  halo_pwr_poll_ms(on ? QUIET_PWR_POLL_MS : 0);
  halo_touch_wake(on);
  worker_wake();  // out of the quiet: back to its 5 ms at once
}

// From the sleep's exit callback, interrupts off. Halo's own check of its touch task is all there is to ask: start_ok
// is one of this file's statics, which linker.lf keeps in PSRAM, and this path is to read none of those
extern "C" void ui_touch_woke(void) {
  halo_touch_woke();
}

extern "C" uint8_t ui_pwr_event(void) {
  if (!start_ok) return 0;
  const uint8_t ev = halo_pwr_event();
  // Held past a tap, PWR is on its way to switching the board off, which the power chip does whatever mode this is
  // in: the countdown (ui_off.h) shows in demo mode too, and lights a dimmed screen
  off_event(ev);
  const uint8_t net = off_network();
  if (ev & HALO_PWR_LONG) {
    model_hw_button = true;
    halo_frame_wake();  // a tap wakes it by the caller's ui_note_hw_button(), after its tone
  }
  // A tap with a menu open is the menu's: handed to it here, where it is told once whether a menu is open, so that it
  // cannot also be taken for an Undo by a caller that looks again and finds the menu just closed. In demo mode too
  const uint8_t menu = (ev & HALO_PWR_CLICK) && ui_menu_take(false) ? UI_PWR_MENU : 0;
  // Demo mode: PWR's Undo stays on the board, and so does the network (a rejoin still goes out: harmless if nothing
  // was left, and the way back if demo mode began during the hold)
  if (DEMO) return (net & UI_PWR_STAY) | menu;
  return (ev & HALO_PWR_CLICK && !menu ? UI_PWR_CLICK : 0) | (ev & HALO_PWR_LONG ? UI_PWR_LONG : 0) | net | menu;
}
