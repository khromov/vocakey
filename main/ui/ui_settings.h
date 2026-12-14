// ui_settings.h — Settings: a list of cards, and the screens they open.
//
//   Wi-Fi             the network, the settings page's address and PIN; New PIN; the setup hotspot
//   Bluetooth         the keyboard link: its name on the computer, on or off, pair a computer, forget it
//   Transcription     a picker over the transcription profiles the settings page has: which one is in use
//   Keyboard layout   a picker over the layouts the settings page offers
//   Send key          what the Send button strikes
//   Display           brightness, whether a dimmed screen stays visible (Always On), when to dim, which way up
//   Battery saver     whether the chip may sleep while the screen is dark (sleep_gate.h); off by default
//   Sound             how loud the confirmation tones are
//   Updates           whether a computer's request to flash new firmware is asked about first (ui_update.h)
//   About             the firmware, the battery, the network, how long it has run and why it last started
//
// Whatever needs typing — the Wi-Fi password, the API key, the endpoint — stays on the settings page in a browser.
// Every screen opens with Halo's Android 16 transition and closes with a swipe from the left edge, or the bottom
// hardware button. The top one does nothing here (core/menukey.h): the lists and the screens with several controls
// leave the choosing to the finger, and Updates' one switch, which lets any computer flash the device, is a tap. So
// is Battery saver's.
// Included from ui.cpp.
#include <new>

static CardList *cards_new() {  // some 15 KB of items each: in PSRAM, not in the internal RAM the radios need
  void *m = heap_caps_calloc(1, sizeof(CardList), MALLOC_CAP_SPIRAM);
  if (!m) m = heap_caps_calloc(1, sizeof(CardList), MALLOC_CAP_DEFAULT);
  configASSERT(m);
  return new (m) CardList();
}

// A line of text on the black screen, centred
static void label(HaloItem &it, const HaloView &v, const HaloFont &f, float mid, const char *s, float y,
                  uint32_t color, float alpha = 1, int spacing = 0) {
  text_mid(it, f, s, mid, CX, y, 1, color, alpha, &halo_black);
  it.on_black = true, it.spacing = spacing;
  halo_view_commit(it, v);
}

// ---------- A picker: one of several, the current one marked ----------
struct Picker {
  const char *head;
  int n;
  bool subs;
  const char *(*title)(int k);
  const char *(*sub)(int k);  // nullptr — none
  int (*current)();
  void (*choose)(int k);
  void (*disc)(int k, CardRow &r) = nullptr;  // a disc at the left of each row (nullptr — none)
};
static Picker pk;
static CardList *cl_pick;

static void pick_row(int k, CardRow &r) {
  r.title = pk.title(k), r.sub = pk.sub ? pk.sub(k) : nullptr, r.mark = k == pk.current();
  if (pk.disc) pk.disc(k, r);
}
static void pick_enter() {  // opens on the current choice
  cards_init(*cl_pick, pk.head, pk.n, pk.subs, pick_row);
  cards_enter(*cl_pick);
  const int cur = pk.current();
  if (cur > 1 && cur < pk.n) cards_show(*cl_pick, cur);
}
static void pick_update(float dt) {
  const int k = cards_update(*cl_pick, dt);
  if (k >= 0) pk.choose(k), halo_nav_back();
}
static void pick_layout(const HaloView &v) {
  cards_layout(*cl_pick, shifted(v));
}
static void pick_draw() {
  cards_draw(*cl_pick);
}
static const HaloScreen PICKER = {pick_enter, pick_update, pick_layout, pick_draw, false, 0};
static void pick_open(const Picker &p) {
  pk = p;
  halo_nav_open(PICKER);
}

// The keyboard layout of the computer being typed into
static const Picker PICK_LAYOUT = {
    "Layout", N_LAYOUTS, true,
    [](int k) { return LAYOUTS[k].label; },
    [](int k) { return LAYOUTS[k].os; },
    []() { return I.layout; },
    [](int k) {
      I.layout = k;
      if (!DEMO) job_layout = k;
    },
};
// What Send strikes: send_key_t, in its order
static const char *const SEND_KEYS[SEND_KEY_COUNT] = {"Enter", "Cmd / Win + Enter", "Ctrl + Enter", "Shift + Enter"};
static const Picker PICK_SEND = {
    "Send key", SEND_KEY_COUNT, false,
    [](int k) { return SEND_KEYS[k]; },
    nullptr,
    []() { return I.send_key; },
    [](int k) {
      I.send_key = k;
      if (!DEMO) job_send_key = k;
    },
};
// Which way up
static const orient_t ORIENTS[3] = {ORIENT_UPRIGHT, ORIENT_FLIPPED, ORIENT_AUTO};
static const char *const ORIENT_NAMES[3] = {"Upright", "Upside down", "Automatic"};
static int orient_index() {
  return I.orient == ORIENT_FLIPPED ? 1 : I.orient == ORIENT_AUTO ? 2 : 0;
}
static const Picker PICK_ORIENT = {
    "Rotation", 3, false,
    [](int k) { return ORIENT_NAMES[k]; },
    nullptr,
    orient_index,
    [](int k) {
      I.orient = ORIENTS[k];
      if (!DEMO) job_orient = ORIENTS[k];
    },
};
// How long the screen stays lit with nobody touching it; 0 — it never dims. A settings file may hold only these
// (config_store.h's ui_prefs_dim_offered, frontend/src/lib/settingsfile.ts's DIM_CHOICES)
static const uint16_t DIM_S[5] = {15, 30, 60, 300, UI_PREFS_DIM_NEVER};
static const char *const DIM_NAMES[5] = {"15 seconds", "30 seconds", "1 minute", "5 minutes", "Never"};
static int dim_index() {
  if (prefs.dim_s == UI_PREFS_DIM_NEVER) return 4;
  int best = 0;
  for (int i = 0; i < 4; i++)
    if (prefs.dim_s >= DIM_S[i]) best = i;
  return best;
}
static const Picker PICK_DIM = {
    "Dim after", 5, false,
    [](int k) { return DIM_NAMES[k]; },
    nullptr,
    dim_index,
    [](int k) { prefs.dim_s = DIM_S[k], prefs_changed(); },
};

// ---------- Transcription profiles ----------
// Each one's colour: its disc in the picker, and the badge left of Wi-Fi on the main screen while it is in use (none for
// profile 1). The settings page's build reads this line (frontend/scripts/device.ts), so the page's tabs match
static const uint32_t PROFILE_COLOR[CONFIG_PROFILES] = {0x34D399, 0x7CACF8, 0xFDD663, 0xF6B5EA};
static const char *const PROFILE_NUM[CONFIG_PROFILES] = {"1", "2", "3", "4"};
// The picker's rows: the profiles that exist (PL, the worker's list), in their order. Taken as the picker opens: a
// profile the settings page deletes while it is open stays a row, and choosing it is refused by the store
static int prof_slot[CONFIG_PROFILES], prof_n;
static void prof_rows() {
  prof_n = 0;
  for (int k = 0; k < CONFIG_PROFILES; k++)
    if (PL.used >> k & 1) prof_slot[prof_n++] = k;
}
// What a row or the Settings card says of profile k
static const char *prof_title(int k) {
  return k >= 0 && k < CONFIG_PROFILES && (PL.used >> k & 1) ? PL.title[k] : "";
}
static const Picker PICK_PROFILE = {
    "Transcription", 0, true,
    [](int k) { return prof_title(prof_slot[k]); },
    [](int k) { return (const char *)PL.sub[prof_slot[k]]; },
    []() {
      for (int k = 0; k < prof_n; k++)
        if (prof_slot[k] == I.profile) return k;
      return -1;
    },
    [](int k) {
      I.profile = prof_slot[k];
      if (!DEMO) job_profile = prof_slot[k];
    },
    [](int k, CardRow &r) {
      const int p = prof_slot[k];
      r.ifont = &t24, r.icon = PROFILE_NUM[p], r.imid = MID_D24, r.color = PROFILE_COLOR[p];
    },
};
static void pick_profile() {
  prof_rows();
  Picker p = PICK_PROFILE;
  p.n = prof_n;
  pick_open(p);
}

// ---------- An option: a pill with its name at the left and, at the right, a switch or the current choice ----------
#define OPT_W 328.0f
#define OPT_H 64.0f
struct Option {
  HaloItem bg, title, value;
  Switch sw;
  Press press;
  bool armed;
  float y;
};
static void option_reset(Option &o) {
  press_reset(o.press), o.armed = false;
}
static bool option_update(Option &o, float dt) {
  const HaloFinger &f = halo_finger;
  if (f.pressed) o.armed = !f.owner && fabsf(f.x0 - CX) < OPT_W / 2 && fabsf(f.y0 - o.y) < OPT_H / 2 + 3;
  if (f.dragging) o.armed = false;
  const bool hit = f.tap && o.armed;
  press_update(o.press, o.armed && f.down, dt);
  if (!f.down) o.armed = false;
  return hit;
}
static void option_layout(Option &o, const HaloView &v, float y, const char *title, const char *value, int sw,
                          float dt) {
  const float p = halo_clamp01(o.press.s.x), x0 = CX - OPT_W / 2, x1 = CX + OPT_W / 2;
  o.y = y;
  HaloItem &g = o.bg;
  g.kind = HI_RRECT, g.x = CX, g.y = y, g.w = OPT_W, g.h = OPT_H, g.r = OPT_H / 2 - 12 * p, g.scale = 1;
  g.color = CARD_HI, g.alpha = 1, g.on_black = true;
  halo_view_commit(g, v);
  text_mid(o.title, t24, title, MID24, x0 + 30, y, 1, TEXT, 1, &g);
  o.title.align = 0;
  halo_view_commit(o.title, v);
  text_mid(o.value, t20, value ? value : "", MID20, x1 - 30, y, 1, C_ACCENT, value ? 1 : 0, &g);
  o.value.align = 2;
  halo_view_commit(o.value, v);
  switch_layout(o.sw, v, x1 - 56, y, 1, sw > 0, sw >= 0 ? 1 : 0, dt);
}
static void option_draw(const Option &o) {
  halo_item_draw(o.bg), halo_item_draw(o.title), halo_item_draw(o.value);
  switch_draw(o.sw);
}

// ---------- Wi-Fi ----------
#define BTN_W 288.0f
#define BTN_H 60.0f
static Item wf_head, wf_ssid, wf_url, wf_note, wf_pin;
static Button wf_new, wf_hot;
static char wf_ssid_s[48], wf_url_s[32];
static uint32_t wf_pin_at;  // when the PIN was last asked for

static void wifi_enter() {
  button_reset(wf_new), button_reset(wf_hot);
  job(JOB_PIN | JOB_INFO), wf_pin_at = halo_ms();
}
static void wifi_update(float dt) {
  // No PIN to show: it has not arrived yet, or it went with an erase from the settings page while this screen was
  // open under the setup screen. Ask (again), rather than leave the one that no longer works or none at all
  if (I.sta && !I.pin[0] && halo_ms() - wf_pin_at > 500) job(JOB_PIN), wf_pin_at = halo_ms();
  if (button_update(wf_new, dt, I.sta)) job(JOB_PIN_NEW);
  if (button_update(wf_hot, dt)) SM_POST(EV_ENTER_SETUP);  // the state machine covers this with the setup screen
}
static void wifi_layout(const HaloView &v0) {
  const HaloView v = shifted(v0);
  const bool on = I.sta;
  text_fit(wf_ssid_s, sizeof(wf_ssid_s), t24, on ? I.ssid : M.wifi ? "Connecting" : "Not connected", 328);
  if (on) snprintf(wf_url_s, sizeof(wf_url_s), "http://%s", I.ip);
  else wf_url_s[0] = 0;
  label(wf_head, v, t_title, MID_TITLE, "Wi-Fi", 52, TEXT);
  label(wf_ssid, v, t24, MID24, wf_ssid_s, 106, TEXT);
  label(wf_url, v, t20, MID20, wf_url_s, 138, DIM);
  // Joined: the PIN the settings page asks for before it saves. Not joined: how to get there
  label(wf_note, v, t20, MID20, on ? "PIN for the settings page" : "Use the hotspot to pick a network", on ? 186 : 220,
        DIM);
  label(wf_pin, v, n48, MID_N48, I.pin, 236, C_ACCENT, on ? 1 : 0, 3);
  button_layout(wf_new, v, CX, 316, BTN_W, BTN_H, "New PIN", CARD_HI, TEXT, on ? 1 : 0);
  button_layout(wf_hot, v, CX, 390, BTN_W, BTN_H, "Setup hotspot", CARD_HI, TEXT);
}
static void wifi_draw() {
  halo_item_draw(wf_head), halo_item_draw(wf_ssid), halo_item_draw(wf_url), halo_item_draw(wf_note);
  halo_item_draw(wf_pin);
  button_draw(wf_new), button_draw(wf_hot);
}
static const HaloScreen WIFI_SCREEN = {wifi_enter, wifi_update, wifi_layout, wifi_draw, false, 0};

// ---------- Bluetooth ----------
// Under the title, the name the computer's Bluetooth list shows for this keyboard (DEV_NAME: the device's name, the
// setup hotspot's too), in every state: what to look for when pairing, and which device it is among the computer's.
// The switch decides where typing goes: on, with a computer paired, always over Bluetooth, whether or not a USB cable
// is in; off (or on with nothing paired yet), over USB. Under it, the link and what can be done about it
static Item bt_head, bt_as, bt_name, bt_state, bt_note[2];
static Option bt_switch;
static Button bt_pair, bt_forget;
static float bt_confirm;  // seconds left in which a second tap on Forget does it
static float bt_dt;
static uint32_t bt_on_at;  // when the switch went on (halo_ms | 1): the link takes a moment to come up
static bool bt_laid;     // laid out since ui.cpp's bt_show_tick last looked: this screen is open
static bool bt_entered;  // it has just been entered

static void bt_enter() {
  bt_entered = true;
  option_reset(bt_switch);
  button_reset(bt_pair), button_reset(bt_forget);
  bt_confirm = 0, bt_on_at = 0;
  job(JOB_INFO);
}
static void bt_update(float dt) {
  bt_dt = dt;
  bt_confirm = fmaxf(0, bt_confirm - dt);
#if CONFIG_VOCAKEY_ENABLE_BLE
  const bool on = prefs.bluetooth;
  if (option_update(bt_switch, dt)) {
    prefs.bluetooth = !on, prefs_changed(), job(JOB_BLE_SWITCH | JOB_INFO);
    bt_on_at = on ? 0 : halo_ms() | 1;
  }
  if (button_update(bt_pair, dt, on && M.ble == BLE_KBD_OFF)) job(JOB_BLE_PAIR);  // not connected, not already open
  if (button_update(bt_forget, dt, on && I.ble_bonded)) {  // forgetting cannot be undone from here: ask once
    if (bt_confirm > 0) job(JOB_BLE_FORGET | JOB_INFO), bt_confirm = 0;
    else bt_confirm = 3;
  }
#endif
}
#if CONFIG_VOCAKEY_ENABLE_BLE
static char bt_name_s[PROV_AP_SSID_CAP];  // the name as shown (demo mode's, from `ui hotspot`, may be any SSID)
static char bt_look_s[48];                // "Look for <name> in"
// A line of two strings, centred together, each in its own colour
static void label2(HaloItem &a, HaloItem &b, const HaloView &v, const HaloFont &f, float mid, const char *sa,
                   const char *sb, float y, uint32_t ca, uint32_t cb) {
  const float wa = halo_text_width(f, sa), x = CX - (wa + halo_text_width(f, sb)) / 2;
  text_mid(a, f, sa, mid, x, y, 1, ca, 1, &halo_black);
  text_mid(b, f, sb, mid, x + wa, y, 1, cb, 1, &halo_black);
  a.align = b.align = 0, a.on_black = b.on_black = true, a.spacing = b.spacing = 0;
  halo_view_commit(a, v), halo_view_commit(b, v);
}
#endif
static void bt_layout(const HaloView &v0) {
  const HaloView v = shifted(v0);
  bt_laid = true;
  label(bt_head, v, t_title, MID_TITLE, "Bluetooth", 42, TEXT);
#if CONFIG_VOCAKEY_ENABLE_BLE
  // "Shown as VocaKey-A1B2": the words grey, the name white. Cut to fit only in demo mode, whose name `ui hotspot`
  // may make any length; the real one is 12 characters
  static const char AS[] = "Shown as ";
  text_fit(bt_name_s, sizeof(bt_name_s), t20, DEV_NAME(), OPT_W - halo_text_width(t20, AS));
  label2(bt_as, bt_name, v, t20, MID20, AS, bt_name_s, 82, DIM, TEXT);
  char look[sizeof(bt_name_s) + 16];
  snprintf(look, sizeof(look), "Look for %s in", bt_name_s);
  text_fit(bt_look_s, sizeof(bt_look_s), t20, look, OPT_W);
  const bool on = prefs.bluetooth, bonded = on && I.ble_bonded;
  const bool pairing = on && M.ble == BLE_KBD_PAIRABLE, linked = on && M.ble == BLE_KBD_CONNECTED;
  // Just switched on: the stack starts and a paired computer reconnects within a second or so. Say only that until
  // it has, rather than flash through what the link looks like on the way
  // (signed: the stamp is forced odd so that 0 can mean "none", which can put it a millisecond ahead of the clock)
  if (bt_on_at && (int32_t)(halo_ms() - bt_on_at) >= 2000) bt_on_at = 0;
  const bool starting = on && !linked && bt_on_at;
  // Switched on and the stack did not come up (ble_kbd.h): said in so many words, with nothing offered that needs it
  const bool failed = on && !starting && M.ble == BLE_KBD_FAILED;
  // A paired computer that is not connected is "not connected", whether or not the pairing window happens to be
  // open: "ready to pair" is for a board with nobody paired
  const char *state = !on ? "Off" : linked ? "Connected" : starting ? "Turning on" : failed ? "Didn't start" : bonded ? "Not connected" : pairing ? "Ready to pair" : "No computer paired";
  const char *n0 = !on        ? "Typing goes over USB"
                   : linked   ? "All typing goes here, with"
                   : starting ? ""
                   : failed   ? "If it stays like this, switch"
                   : bonded   ? (pairing ? "Pairing is open: another" : "The paired computer is away")
                   : pairing  ? bt_look_s
                              : "Pair a computer to type";
  const char *n1 = !on        ? ""
                   : linked   ? "or without a USB cable"
                   : starting ? ""
                   : failed   ? "the device off and on"
                   : bonded   ? (pairing ? "computer can pair now" : "or has Bluetooth off")
                   : pairing  ? "the computer's Bluetooth list"
                              : "without a USB cable";
  option_layout(bt_switch, v, 134, "Bluetooth", nullptr, on ? 1 : 0, bt_dt);
  label(bt_state, v, t24, MID24, state, 192, linked ? C_ACCENT : TEXT);
  label(bt_note[0], v, t20, MID20, n0, 228, DIM);
  label(bt_note[1], v, t20, MID20, n1, 254, DIM);
  // One connection at a time, and a connected board does not advertise: a new computer can only pair while the
  // paired one is away, so with it connected the button has nothing to do
  const bool can_pair = on && !linked && !pairing && !failed;
  button_layout(bt_pair, v, CX, 316, BTN_W, BTN_H, pairing ? "Pairing is open" : "Pair a computer",
                can_pair ? CARD_HI : C_OFF, can_pair ? TEXT : C_ON_OFF);
  button_layout(bt_forget, v, CX, 390, BTN_W, BTN_H, bt_confirm > 0 ? "Tap again to forget" : "Forget computer",
                bonded ? CARD_HI : C_OFF, bonded ? (bt_confirm > 0 ? C_WARN : TEXT) : C_ON_OFF);
#else
  label(bt_state, v, t24, MID24, "Not in this firmware", 112, TEXT);
  label(bt_note[0], v, t20, MID20, "This build types over", 174, DIM);
  label(bt_note[1], v, t20, MID20, "USB only", 202, DIM);
#endif
  bt_dt = 0;
}
static void bt_draw() {
  halo_item_draw(bt_head), halo_item_draw(bt_state), halo_item_draw(bt_note[0]), halo_item_draw(bt_note[1]);
#if CONFIG_VOCAKEY_ENABLE_BLE
  halo_item_draw(bt_as), halo_item_draw(bt_name);
  option_draw(bt_switch);
  button_draw(bt_pair), button_draw(bt_forget);
#endif
}
static const HaloScreen BT_SCREEN = {bt_enter, bt_update, bt_layout, bt_draw, false, 0};

// ---------- Display ----------
#define BRIGHT_STEPS 8
// Panel brightness for each step: roughly even steps for the eye. The lowest must stay visible
static const uint8_t BRIGHT[BRIGHT_STEPS + 1] = {24, 34, 48, 66, 90, 118, 150, 180, 255};
static Item dp_head, dp_label;
static Slider dp_slider;
static Option dp_opt[3];  // Always On, Dim after, Rotation
static float dp_dt;

static void display_enter() {
  slider_reset(dp_slider);
  slider_init(dp_slider, BRIGHT_STEPS, prefs.brightness);
  for (auto &o : dp_opt) option_reset(o);
  job(JOB_INFO);
}
static void display_update(float dt) {
  dp_dt = dt;
  // Brightness set from elsewhere while this is open (a settings file): the slider follows, unless a finger holds it
  if (!dp_slider.armed && dp_slider.value != prefs.brightness) slider_set(dp_slider, prefs.brightness);
  if (slider_update(dp_slider, dt)) prefs.brightness = dp_slider.value, prefs_changed();  // ui_power.h follows it
  if (option_update(dp_opt[0], dt)) prefs.always_on = !prefs.always_on, prefs_changed();
  if (option_update(dp_opt[1], dt)) pick_open(PICK_DIM);
  if (option_update(dp_opt[2], dt)) pick_open(PICK_ORIENT);
}
static void display_layout(const HaloView &v0) {
  const HaloView v = shifted(v0);
  label(dp_head, v, t_title, MID_TITLE, "Display", 42, TEXT);
  label(dp_label, v, t20, MID20, "Brightness", 82, DIM);
  slider_layout(dp_slider, v, 142);
  option_layout(dp_opt[0], v, 228, "Always On", nullptr, prefs.always_on ? 1 : 0, dp_dt);
  option_layout(dp_opt[1], v, 300, "Dim after", DIM_NAMES[dim_index()], -1, dp_dt);
  option_layout(dp_opt[2], v, 372, "Rotation", ORIENT_NAMES[orient_index()], -1, dp_dt);
  dp_dt = 0;
}
static void display_draw() {
  halo_item_draw(dp_head), halo_item_draw(dp_label);
  slider_draw(dp_slider);
  for (auto &o : dp_opt) option_draw(o);
}
static const HaloScreen DISPLAY_SCREEN = {display_enter, display_update, display_layout, display_draw, false, 0};

// ---------- Sound ----------
#define VOL_STEPS 8
static Item so_head, so_label, so_value, so_note;
static Slider so_slider;
static char so_value_s[8];

// The slider's step for a stored volume: step 0 is silence, so anything audible is at least step 1
static int volume_step() {
  const int step = (int)lroundf(prefs.beep_volume * VOL_STEPS / 100.0f);
  return prefs.beep_volume > 0 && step == 0 ? 1 : step;
}
static void sound_enter() {
  slider_reset(so_slider);
  slider_init(so_slider, VOL_STEPS, volume_step());
}
static void sound_update(float dt) {
  // As Display's slider: the volume set from elsewhere while this is open
  if (!so_slider.armed && so_slider.value != volume_step()) slider_set(so_slider, volume_step());
  if (slider_update(so_slider, dt)) {
    prefs.beep_volume = (uint8_t)lroundf(so_slider.value * 100.0f / VOL_STEPS);
    prefs_changed();
    job(JOB_BEEP);  // hear it
  }
}
static void sound_layout(const HaloView &v0) {
  const HaloView v = shifted(v0);
  const bool on = prefs.beep_volume > 0;
  snprintf(so_value_s, sizeof(so_value_s), "%d%%", prefs.beep_volume);
  label(so_head, v, t_title, MID_TITLE, "Sound", 64, TEXT);
  label(so_label, v, t20, MID20, "Press and release tones", 138, DIM);
  slider_layout(so_slider, v, 212);
  label(so_value, v, n48, MID_N48, so_value_s, 316, C_ACCENT, on ? 1 : 0);
  label(so_note, v, t24, MID24, "Silent", 316, DIM, on ? 0 : 1);
}
static void sound_draw() {
  halo_item_draw(so_head), halo_item_draw(so_label);
  slider_draw(so_slider);
  halo_item_draw(so_value), halo_item_draw(so_note);
}
static const HaloScreen SOUND_SCREEN = {sound_enter, sound_update, sound_layout, sound_draw, false, 0};

// ---------- About ----------
// The last pair is the device's own account of itself: how long it has been running, and under it what started it
// (diagnostics.h: a press of PWR, a crash, new firmware...), so that a restart nobody asked for shows here. Both are
// worked out in the layout, so only in a frame that draws this screen: from the clock, and from what the start found
// once. No timer, task or stored value is behind them, and nothing wakes for them.
static Item ab_head, ab_label[4], ab_value[6];
static char ab_fw[48], ab_batt[32], ab_net[48], ab_url[32], ab_up[RESETWHY_RUNNING_CAP];

static void battery_text(char *out, size_t cap) {
  const HaloBattery b = BATTERY();
  if (!b.ok) strlcpy(out, "...", cap);
  else if (!b.present) strlcpy(out, b.usb ? "None, on USB power" : "None", cap);
  else snprintf(out, cap, "%d%%%s", b.percent, b.charging ? ", charging" : b.usb ? ", on USB power" : "");
}
static void about_enter() {
  text_fit(ab_fw, sizeof(ab_fw), t24, esp_app_get_description()->version, 336);
  job(JOB_INFO);
}
static void about_layout(const HaloView &v0) {
  const HaloView v = shifted(v0);
  battery_text(ab_batt, sizeof(ab_batt));
  text_fit(ab_net, sizeof(ab_net), t24, I.sta ? I.ssid : "Not connected", 336);
  if (I.sta) snprintf(ab_url, sizeof(ab_url), "http://%s", I.ip);
  else ab_url[0] = 0;
  resetwhy_running((uint64_t)esp_timer_get_time() / 1000000u, ab_up, sizeof(ab_up));
  label(ab_head, v, t_title, MID_TITLE, "About", 44, TEXT);
  label(ab_label[0], v, t20, MID20, "Firmware", 90, DIM);
  label(ab_value[0], v, t24, MID24, ab_fw, 118, TEXT);
  label(ab_label[1], v, t20, MID20, "Battery", 160, DIM);
  label(ab_value[1], v, t24, MID24, ab_batt, 188, TEXT);
  label(ab_label[2], v, t20, MID20, "Wi-Fi", 230, DIM);
  label(ab_value[2], v, t24, MID24, ab_net, 258, TEXT);
  label(ab_value[3], v, t20, MID20, ab_url, 288, C_ACCENT);
  label(ab_label[3], v, t20, MID20, "Running for", 334, DIM);
  label(ab_value[4], v, t24, MID24, ab_up, 362, TEXT);
  label(ab_value[5], v, t20, MID20, diag_reset_phrase(), 392, DIM);
}
static void about_draw() {
  halo_item_draw(ab_head);
  for (auto &it : ab_label) halo_item_draw(it);
  for (auto &it : ab_value) halo_item_draw(it);
}
static const HaloScreen ABOUT_SCREEN = {about_enter, nullptr, about_layout, about_draw, false, 0};

// ---------- Updates ----------
// A computer that wants to flash new firmware asks the device first (tools/flash.sh, ui_update.h), and the person at it
// taps Restart. Switched on, the device does not ask. Stored with the settings (app_config_t), like the settings page's
// own switch for it; as with Rotation, the screens' copy changes at once and the worker stores it
static Item up_head, up_note[3];
static Option up_switch;
static float up_dt;
static void updates_enter() {
  option_reset(up_switch);
  job(JOB_INFO);
}
static void updates_update(float dt) {
  up_dt = dt;
  if (option_update(up_switch, dt)) {
    I.update_unasked = !I.update_unasked;
    if (!DEMO) job_unasked = I.update_unasked ? 1 : 0;
  }
}
static void updates_layout(const HaloView &v0) {
  const HaloView v = shifted(v0);
  const bool on = I.update_unasked;
  label(up_head, v, t_title, MID_TITLE, "Updates", 44, TEXT);
  option_layout(up_switch, v, 106, "Without asking", nullptr, on ? 1 : 0, up_dt);
  label(up_note[0], v, t20, MID20, on ? "Any computer this is plugged into" : "A computer that installs firmware", 170,
        on ? C_WARN : DIM);
  label(up_note[1], v, t20, MID20, on ? "can install firmware on it," : "asks the device first, and you", 200,
        on ? C_WARN : DIM);
  label(up_note[2], v, t20, MID20, on ? "with no tap from you" : "tap Restart to let it", 230, on ? C_WARN : DIM);
  up_dt = 0;
}
static void updates_draw() {
  halo_item_draw(up_head);
  for (auto &it : up_note) halo_item_draw(it);
  option_draw(up_switch);
}
static const HaloScreen UPDATES_SCREEN = {updates_enter, updates_update, updates_layout, updates_draw, false, 0};

// ---------- Battery saver ----------
// Switched on, the chip may sleep while the screen is dark and no computer is on the USB cable: ESP-IDF's automatic
// light sleep, with Wi-Fi and Bluetooth still connected (sleep_gate.h). Off by default, and off the firmware never
// sleeps. The screen goes dark only with Always On off, which the note says, and the switch works either way: it is
// one setting, and Always On another. Stored with the settings (app_config_t), like the settings page's own switch
// for it; as with Updates, the screens' copy changes at once and the worker stores it. The state machine tells the
// gate when it next applies the stored settings: no restart
static Item bs_head, bs_note[6];
static Option bs_switch;
static float bs_dt;
static void saver_enter() {
  option_reset(bs_switch);
  job(JOB_INFO);
}
static void saver_update(float dt) {
  bs_dt = dt;
  if (option_update(bs_switch, dt)) {
    I.battery_saver = !I.battery_saver;
    if (!DEMO) job_saver = I.battery_saver ? 1 : 0;
  }
}
static void saver_layout(const HaloView &v0) {
  const HaloView v = shifted(v0);
  // The settings page's own words (frontend/src/App.svelte), a sentence to a block of two lines, none wider than the
  // switch above them: what it does, what it needs, and what to do if something goes wrong
  static const char *const NOTE[6] = {"Saves battery while the screen", "is off.",
                                      "Only works when",                "Always On is off.",
                                      "If something doesn't work as",   "expected, turn this off."};
  static const float NOTE_Y[6] = {168, 196, 236, 264, 304, 332};
  label(bs_head, v, t_title, MID_TITLE, "Battery saver", 44, TEXT);
  option_layout(bs_switch, v, 106, "Battery saver", nullptr, I.battery_saver ? 1 : 0, bs_dt);
  for (int i = 0; i < 6; i++) label(bs_note[i], v, t20, MID20, NOTE[i], NOTE_Y[i], DIM);
  bs_dt = 0;
}
static void saver_draw() {
  halo_item_draw(bs_head);
  for (auto &it : bs_note) halo_item_draw(it);
  option_draw(bs_switch);
}
static const HaloScreen SAVER_SCREEN = {saver_enter, saver_update, saver_layout, saver_draw, false, 0};

// ---------- The list ----------
enum { SE_WIFI, SE_BT, SE_STT, SE_LAYOUT, SE_SEND, SE_DISPLAY, SE_SAVER, SE_SOUND, SE_UPDATES, SE_ABOUT, SE_N };
static CardList *cl_main;
static char se_sound[20], se_fw[48], se_layout[40];

static void settings_row(int k, CardRow &r) {
  r.ifont = &ic24;
  switch (k) {
    case SE_WIFI:
      r.title = "Wi-Fi", r.icon = "\uf1eb", r.color = 0xA8C7FA;
      r.sub = I.sta ? I.ssid : M.wifi ? "Connecting" : "Not connected";
      break;
    case SE_BT:
      r.title = "Bluetooth", r.ifont = &ib24, r.icon = "\uf294", r.color = 0x78D9EC;
#if CONFIG_VOCAKEY_ENABLE_BLE
      r.sub = !prefs.bluetooth            ? "Off"
              : M.ble == BLE_KBD_CONNECTED  ? "Connected"
              : M.ble == BLE_KBD_FAILED   ? "Didn't start"
              : I.ble_bonded              ? "Not connected"
              : M.ble == BLE_KBD_PAIRABLE ? "Ready to pair"
                                          : "No computer paired";
#else
      r.sub = "Not in this firmware";
#endif
      break;
    case SE_STT:
      // The microphone on the colour of the profile in use, and its name under the title
      r.title = "Transcription", r.icon = "\uf130";
      r.color = PROFILE_COLOR[I.profile >= 0 && I.profile < CONFIG_PROFILES ? I.profile : 0];
      r.sub = prof_title(I.profile);
      break;
    case SE_LAYOUT: {
      r.title = "Keyboard", r.icon = "\uf11c", r.color = 0xFDD663;
      // A layout that exists once for Windows and Linux and once for macOS says which: the two share a name, and
      // the wrong twin would otherwise look right here while typing the wrong characters. "PC" because the picker's
      // own "Windows / Linux" does not fit beside the name
      const LayoutChoice &l = LAYOUTS[I.layout >= 0 && I.layout < N_LAYOUTS ? I.layout : 0];
      bool twin = false;
      for (int i = 0; i < N_LAYOUTS; i++) twin |= &LAYOUTS[i] != &l && !strcmp(LAYOUTS[i].label, l.label);
      if (twin) snprintf(se_layout, sizeof(se_layout), "%s, %s", l.label, !strcmp(l.os, "macOS") ? "macOS" : "PC");
      r.sub = twin ? se_layout : l.label;
      break;
    }
    case SE_SEND:
      r.title = "Send key", r.icon = "\uf1d8", r.color = 0xF6B5EA;
      r.sub = SEND_KEYS[I.send_key >= 0 && I.send_key < SEND_KEY_COUNT ? I.send_key : 0];
      break;
    case SE_DISPLAY:
      r.title = "Display", r.icon = "\uf042", r.color = 0xFFB030;
      r.sub = prefs.always_on ? "Always On" : "Always On off";
      break;
    case SE_SAVER:
      r.title = "Battery saver", r.icon = "\uf240", r.color = 0xF28B82;
      r.sub = I.battery_saver ? "On" : "Off";
      break;
    case SE_SOUND:
      r.title = "Sound", r.icon = prefs.beep_volume ? "\uf028" : "\uf6a9", r.color = 0x81C995;
      if (prefs.beep_volume) snprintf(se_sound, sizeof(se_sound), "Tones %d%%", prefs.beep_volume);
      else strlcpy(se_sound, "Silent", sizeof(se_sound));
      r.sub = se_sound;
      break;
    case SE_UPDATES:
      r.title = "Updates", r.icon = "\uf2f1", r.color = 0xD0BCFF;
      r.sub = I.update_unasked ? "Without asking" : "Ask first";
      break;
    case SE_ABOUT:
      r.title = "About", r.icon = "\uf05a", r.color = 0xC6C6C6;
      r.sub = se_fw;
      break;
  }
}
static void settings_enter() {  // from the top
  cards_enter(*cl_main);
  job(JOB_INFO);
}
static void settings_update(float dt) {
  switch (cards_update(*cl_main, dt)) {
    case SE_WIFI: halo_nav_open(WIFI_SCREEN); break;
    case SE_BT: halo_nav_open(BT_SCREEN); break;
    case SE_STT: pick_profile(); break;
    case SE_LAYOUT: pick_open(PICK_LAYOUT); break;
    case SE_SEND: pick_open(PICK_SEND); break;
    case SE_DISPLAY: halo_nav_open(DISPLAY_SCREEN); break;
    case SE_SAVER: halo_nav_open(SAVER_SCREEN); break;
    case SE_SOUND: halo_nav_open(SOUND_SCREEN); break;
    case SE_UPDATES: halo_nav_open(UPDATES_SCREEN); break;
    case SE_ABOUT: halo_nav_open(ABOUT_SCREEN); break;
  }
}
static void settings_layout(const HaloView &v) {
  cards_layout(*cl_main, shifted(v));
}
static void settings_draw() {
  cards_draw(*cl_main);
}
static const HaloScreen SETTINGS = {settings_enter, settings_update, settings_layout, settings_draw, false, 0};

static void settings_build() {
  cl_main = cards_new(), cl_pick = cards_new();
  cards_init(*cl_main, "Settings", SE_N, true, settings_row);
  text_fit(se_fw, sizeof(se_fw), t20, esp_app_get_description()->version, 190);
  slider_init(dp_slider, BRIGHT_STEPS, prefs.brightness);
  slider_init(so_slider, VOL_STEPS, volume_step());
}
