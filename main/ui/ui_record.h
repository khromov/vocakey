// ui_record.h — the main screen, laid out as HaloWatch's music player (player.h there; every size is its):
//
//   usb  bt                       wifi  batt     what is connected
//                  Ready                         what the device is doing
//              USB keyboard                      and what it needs you to know: the host, a hint, an error
//
//      ( Undo )   (  mic  )   ( Send )           the big button is hold-to-talk, and so are the two lines of text
//                                                above it; Undo and Send act on what was typed since the last Send
//                                                (Undo a dictation at a time, newest first) and are dimmed when
//                                                there is none
//          ( gear )   ( phrases )                Settings (Wi-Fi, with the settings page's address and PIN, is its
//                                                first row), and Phrases: the stored phrases, one tap types one and
//                                                strikes the Send key (ui_phrases.h)
//
//   * the big button is a circle at rest and a wave of 10 lobes while recording, slowly turning, its lobes as deep
//     as the microphone is loud; pressing any of the three buttons squeezes it into a pill;
//   * the ring around it fills over the two minutes a recording may last, from a short red stroke that is there
//     as soon as the recording is (amber for the last 15 s), and is an arc going round while the dictation is
//     transcribed and typed;
//   * the row of buttons is a group: the pressed one grows, the neighbours give way.
//
// The wave and the ring are drawn straight into the band (ui_shape.h) and report their own changes (rc_damage);
// everything else is items. The screen follows the state machine through M: record_tick runs every frame, whatever
// covers the screen, and record_update — the finger — only while it is up.
// Included from ui.cpp after ui_settings.h.

#define RC_STATUS_Y 30.0f  // the status icons
#define RC_TITLE_Y 76.0f
#define RC_SUB_Y 114.0f
#define RC_TEXT_TOP 48.0f  // the two lines of text are the talk button too: from here down to the button's own
#define RC_TEXT_HW 164.0f  // area, this far either side of the middle
#define RC_SIDE_H 108.0f
#define RC_SIDE_PAD 30.0f  // a side capsule is its cell minus this
#define RC_SET_Y 362.0f  // Settings and Phrases: a pair under the row, either side of the middle, each big enough to
#define RC_SET_W 140.0f  // hit without aiming — Settings is the way to everything that is not dictating
#define RC_SET_H 76.0f
#define RC_SET_DX 80.0f  // each one's middle from the screen's: 20 px between them
#define RC_RING_HW 4.0f
#define RC_FILL_MIN_DEG 12.0f  // the ring's red stroke at the start of a recording, before it has grown at all
#define RC_WARN_MS 15000   // the ring turns amber this long before the recording's cap
#define C_NOT_READY 0x23453A     // the big button when a press would be refused
#define C_ON_NOT_READY 0x7FA898

static Press rc_grp[3], rc_center, rc_low[2];
static int rc_armed = -1, rc_last = 1;
static int rc_low_armed = -1;  // the finger came down on Settings (0) or Phrases (1)
// Their icons, the gear and a speech bubble, and each one's middle in the 32 px icon font (halo_text_mid)
static const char *const RC_LOW_IC[2] = {"\uf013", "\uf4ad"};
static float rc_low_mid[2];
static bool rc_active;   // the screen is up this frame (record_update ran)
static bool rc_talking;  // the on-screen button is holding a recording open
static float rc_rot, rc_spin;
// 0..1 each: recording; being transcribed or typed; a press would be accepted; the wave is out; Undo / Send would act
static HaloSpring rc_rec, rc_busy, rc_ready, rc_wave, rc_can;
static HaloSpring rc_amp = {3.44f, 0, 3.44f};  // the wave's depth, px
static HaloView rc_v;  // this frame's view of the screen (layout → draw)

// A line of text that changes by the old one sliding out and fading while the new one slides in
struct Line {
  char s[2][72];  // [0] — the one shown, [1] — the one leaving
  uint32_t color[2];
  const HaloFont *font[2];
  float t;  // seconds since it changed
  HaloItem it[2];
};
static Line rc_title, rc_sub;

static float font_mid(const HaloFont *f) {
  return f == &t_title ? MID_TITLE : f == &t24 ? MID24 : MID20;
}
// swap = false — in place, with no animation (a running timer)
static void line_set(Line &l, const char *s, const HaloFont &f, uint32_t color, bool swap = true) {
  if (!strcmp(l.s[0], s) && l.font[0] == &f && l.color[0] == color) return;
  if (swap && l.font[0]) {
    memcpy(l.s[1], l.s[0], sizeof(l.s[0]));
    l.color[1] = l.color[0], l.font[1] = l.font[0], l.t = 0;
  }
  strlcpy(l.s[0], s, sizeof(l.s[0]));
  l.color[0] = color, l.font[0] = &f;
}
static void line_layout(Line &l, const HaloView &v, float y) {
  for (int which = 0; which < 2; which++) {  // 20 px of travel, 300 ms; the new one starts 60 ms after the old
    HaloItem &it = l.it[which];
    const HaloFont *f = l.font[which];
    const float p = halo_ease(EASE_EMPH, (l.t - (which ? 0 : 0.06f)) / 0.3f);
    const float a = !f ? 0 : which ? 1 - p : p, off = which ? 20 * p : -20 * (1 - p);
    text_mid(it, f ? *f : t24, l.s[which], font_mid(f), CX + off, y, 1, l.color[which], a, &halo_black);
    it.on_black = true;
    halo_view_commit(it, v);
  }
}
static void line_draw(const Line &l) {
  halo_item_draw(l.it[1]), halo_item_draw(l.it[0]);
}

// The row's cells (a button group): widths from the press springs; the whole width of the screen
static void rc_cells(float w[3], float x[3]) {
  w[0] = 104, w[1] = W - 208, w[2] = 104;
  const float gl = rc_grp[0].s.x * 24, gr = rc_grp[2].s.x * 24, gm = rc_grp[1].s.x * 12;
  w[0] += gl, w[1] -= gl;
  w[2] += gr, w[1] -= gr;
  w[1] += 2 * gm, w[0] -= gm, w[2] -= gm;
  x[0] = w[0] / 2 + 4, x[1] = w[0] + w[1] / 2, x[2] = w[0] + w[1] + w[2] / 2 - 4;
}

static bool rc_is_busy() {
  return M.state == ST_UPLOADING || M.state == ST_TYPING || M.state == ST_SENDING;
}
static bool rc_can_act() {  // Undo and Send have something to act on
  return M.state == ST_IDLE_READY && M.pending;
}

// ---------- Tick (every frame) ----------
static void record_tick(float dt) {
  const HaloFinger &f = halo_finger;
  const app_state_t st = M.state;
  const bool rec = st == ST_RECORDING, busy = rc_is_busy();
  const bool ready = st == ST_IDLE_READY && M.wifi && I.host != HID_HOST_NONE;

  // The on-screen button holds the recording open until the finger lifts, wherever it has wandered meanwhile
  if (rc_talking && !f.down) {
    rc_talking = false;
    TONE(BEEP_RELEASE);
    SM_POST(EV_BTN_RELEASE);
  }

  rc_rec.target = rec, rc_busy.target = busy, rc_ready.target = ready || rec || busy, rc_wave.target = rec;
  rc_can.target = rc_can_act();
  rc_amp.target = rec ? 2.6f + 5.4f * (MIC_LEVEL() / 100.0f) : 3.44f;
  for (HaloSpring *s : {&rc_rec, &rc_busy, &rc_ready, &rc_can}) halo_spring_run(*s, K_M3_FAST, dt);
  halo_spring_run(rc_wave, K_M3_DEFAULT, dt);
  halo_spring_run(rc_amp, K_LEVEL, dt);

  // Presses. The big button gives way to the wave once the recording it started is running: a pill held under the
  // finger for the whole dictation would hide the one thing that shows the microphone hears you
  const bool held = f.down && rc_active;
  for (int i = 0; i < 3; i++) press_update(rc_grp[i], held && rc_armed == i && !(i == 1 && rec), dt, K_GROUP_PRESS);
  press_update(rc_center, held && rc_armed >= 0 && !rec, dt, K_GROUP_PRESS);
  for (int i = 0; i < 2; i++) press_update(rc_low[i], held && rc_low_armed == i, dt);
  rc_active = false;  // record_update sets it again while the screen is up

  if (rc_wave.x > 0.01f && rc_center.s.x < 0.001f) {  // the wave turns: −36° in 3 s (the shape repeats every 36°)
    rc_rot -= dt * (2 * HALO_PI / 10) / 3;
    if (rc_rot < -2 * HALO_PI / 10) rc_rot += 2 * HALO_PI / 10;
  } else if (rc_wave.x <= 0.01f) {
    rc_rot = 0;
  }
  sh_c10 = cosf(10 * rc_rot), sh_s10 = sinf(10 * rc_rot);
  if (busy) {  // the arc goes round once in 1.2 s
    rc_spin += dt * 2 * HALO_PI / 1.2f;
    if (rc_spin > 2 * HALO_PI) rc_spin -= 2 * HALO_PI;
  } else if (DEMO) {
    rc_spin = 0;  // demo mode: every take's arc starts from 12 o'clock, not where the last one stopped
  }

  // What the device is doing
  const char *title = "Starting";
  switch (st) {
    case ST_WIFI_CONNECTING: title = "Connecting"; break;
    case ST_IDLE_READY: title = ready ? "Ready" : "Not ready"; break;
    case ST_RECORDING: title = "Listening"; break;
    case ST_UPLOADING: title = "Transcribing"; break;
    case ST_TYPING: title = "Typing"; break;
    case ST_SENDING: title = "Sending"; break;
    case ST_NOT_READY: title = "Not ready"; break;
    case ST_ERROR: title = "Error"; break;
    case ST_PROVISIONING: title = "Setup"; break;
    default: break;
  }
  line_set(rc_title, title, t_title, C_ON_SURFACE);

  // And under it, the first of: what went wrong; how long the recording is; a passing remark; what to do next; what
  // is missing; where the typing goes
  char sub[72];
  uint32_t color = DIM;
  bool timer = false;
  if (M.error[0]) {
    strlcpy(sub, M.error, sizeof(sub)), color = C_WARN;
  } else if (rec) {
    const unsigned s = M.clip_ms / 1000;
    snprintf(sub, sizeof(sub), "%u:%02u", s / 60, s % 60), timer = true;
  } else if (M.status[0] && st == ST_IDLE_READY) {
    strlcpy(sub, M.status, sizeof(sub));
  } else if (busy) {
    sub[0] = 0;
  } else if (rc_can_act()) {
    strlcpy(sub, "Send or undo", sizeof(sub));
  } else if (st == ST_WIFI_CONNECTING || st == ST_BOOT || st == ST_PMIC_INIT) {
    sub[0] = 0;
  } else if (!M.wifi) {
    strlcpy(sub, "Wi-Fi not connected", sizeof(sub));
  } else if (I.host == HID_HOST_NONE) {
    strlcpy(sub, "No computer connected", sizeof(sub));
  } else {
    strlcpy(sub, I.host == HID_HOST_USB ? "USB keyboard" : "Bluetooth keyboard", sizeof(sub));
  }
  static bool was_timer;
  const HaloFont &sf = halo_text_width(t24, sub) <= 336 ? t24 : t20;  // a long error — in the smaller size
  char fit[72];
  text_fit(fit, sizeof(fit), sf, sub, 344);
  line_set(rc_sub, fit, sf, color, !(timer && was_timer));
  was_timer = timer;
  rc_title.t = fminf(rc_title.t + dt, 9), rc_sub.t = fminf(rc_sub.t + dt, 9);
}

// ---------- Update: the finger, only while the screen is up ----------
static void record_update(float dt) {
  (void)dt;
  HaloFinger &f = halo_finger;
  rc_active = true;
  float w[3], x[3];
  rc_cells(w, x);
  if (f.pressed && !f.owner) {
    rc_armed = -1;
    if (fabsf(f.y0 - CY) < 80)
      for (int i = 0; i < 3; i++)
        if (fabsf(f.x0 - x[i]) < w[i] / 2) rc_armed = i;
    // "Ready" and the line under it are the big button as well: the words say what a press will do, and a thumb
    // reaching for the button from above lands on them as often as on it. The status icons over them are not
    if (f.y0 >= RC_TEXT_TOP && f.y0 < CY - 80 && fabsf(f.x0 - CX) < RC_TEXT_HW) rc_armed = 1;
    // Settings and Phrases take a touch a little outside their pills as well: nothing else is near them, and the gap
    // between the two goes half to each
    rc_low_armed = fabsf(f.y0 - RC_SET_Y) < RC_SET_H / 2 + 12 && fabsf(f.x0 - CX) < RC_SET_DX + RC_SET_W / 2 + 14
                       ? (f.x0 < CX ? 0 : 1)
                       : -1;
    if (rc_armed == 1) {
      // Hold-to-talk: the recording starts the moment the finger lands, not when it lifts. The tone is bound to the
      // button, not to what the state machine makes of the press: a refused press still clicks (and then gets the
      // error tone). While a dictation is being transcribed or typed the button is inert
      if (rc_is_busy()) {
        rc_armed = -1;
      } else {
        rc_talking = true;
        TONE(BEEP_PRESS);
        SM_POST(EV_BTN_PRESS);
      }
    } else if (rc_armed >= 0 && !rc_can_act()) {
      rc_armed = -1;  // Undo and Send with nothing typed: inert
    }
  }
  if (rc_talking) {
    halo_finger_claim(&rc_talking);  // not a gesture, however far the finger moves; record_tick ends it
  } else {
    if (f.dragging) rc_armed = -1, rc_low_armed = -1;
    if (f.tap && (rc_armed == 0 || rc_armed == 2)) {
      TONE(BEEP_PRESS);
      SM_POST(rc_armed == 0 ? EV_UNDO : EV_SEND);
    }
    if (f.tap && rc_low_armed == 0) halo_nav_open(SETTINGS);
    if (f.tap && rc_low_armed == 1) halo_nav_open(PHRASES);
  }
  if (rc_armed >= 0) rc_last = rc_armed;
  if (!f.down) rc_armed = -1, rc_low_armed = -1;
}

// ---------- Layout and drawing ----------
static struct {
  ShapeK kb, kr;
  RingK rk;
  float cx, cy, r_in, r_out, b_in, b_out;
  uint32_t c_btn;
} BK;
static Item rc_side[2], rc_side_ic[2], rc_big_ic, rc_low_bg[2], rc_low_ic[2], rc_st[4];
static Item rc_prof[2];  // the profile badge: its disc, its number
struct RcDmg {
  uint32_t h;
  float r[4];
};
static RcDmg rc_dmg_big;

static inline uint32_t rc_mix(uint32_t h, float v) {
  const int32_t q = (int32_t)(v * 64);
  return (h ^ (uint32_t)q) * 16777619u;
}
// A custom-drawn part changed (its state hash or its place) — redraw the old place and the new one
static void rc_damage(RcDmg &d, uint32_t h, float x0, float y0, float x1, float y1) {
  if (h == d.h && x0 == d.r[0] && y0 == d.r[1] && x1 == d.r[2] && y1 == d.r[3]) return;
  if (d.h) halo_damage_f(d.r[0], d.r[1], d.r[2], d.r[3]);
  halo_damage_f(x0, y0, x1, y1);
  d.h = h, d.r[0] = x0, d.r[1] = y0, d.r[2] = x1, d.r[3] = y1;
}

// The button (radius 64) or the ring's middle line (76): a circle, or — recording — the wave, a little smaller so its
// crests reach where the circle was; held — a pill
static void rc_shape(ShapeK &k, bool ring, float w_pill, float h_pill, float s) {
  const float wv = halo_clamp01(rc_wave.x);
  k.a = ((ring ? 76 : 64) - 3.16f * wv) * s;
  k.b = wv > 0.01f ? rc_amp.x * wv * s : 0;
  k.ia = 1 / k.a;
  k.pw = w_pill / 2 * s, k.ph = h_pill / 2 * s, k.m = halo_clamp01(rc_center.s.x);
}

static void record_layout(const HaloView &v0) {
  const HaloView v = shifted(v0);
  rc_v = v;
  const float s = v.s;
  float w[3], x[3];
  rc_cells(w, x);
  line_layout(rc_title, v, RC_TITLE_Y);
  line_layout(rc_sub, v, RC_SUB_Y);

  // The status row: USB power and Bluetooth at the left, the profile badge, Wi-Fi and the battery at the right
  const HaloBattery batt = BATTERY();
  const bool has_batt = batt.ok && batt.present;
  static const char *const BATT[5] = {"\uf244", "\uf243", "\uf242", "\uf241", "\uf240"};  // empty … full
  const char *bglyph = BATT[has_batt ? constrain((batt.percent + 12) / 25, 0, 4) : 0];
  const uint32_t c_on = C_PRIMARY_DIM, c_off = C_ICON_OFF;
  const uint32_t c_bt = M.ble == BLE_KBD_CONNECTED ? c_on : M.ble == BLE_KBD_PAIRABLE ? (uint32_t)C_PAIRING : c_off;
  const uint32_t c_batt = batt.charging ? c_on : batt.percent <= 15 ? (uint32_t)C_WARN : (uint32_t)DIM;
  const struct {
    const HaloFont *f;
    const char *glyph;
    float x;
    uint32_t color;
    bool on;
  } st[4] = {
      {&ib18, "\uf287", 46, M.usb ? c_on : c_off, true},
      {&ib18, "\uf294", 78, c_bt, true},
      {&ic18, "\uf1eb", has_batt ? W - 84.0f : W - 46.0f, M.wifi ? c_on : c_off, true},
      {&ic18, bglyph, W - 46.0f, c_batt, has_batt},
  };
  for (int i = 0; i < 4; i++) {
    text_mid(rc_st[i], *st[i].f, st[i].glyph, MID_IC18, st[i].x, RC_STATUS_Y, 1, st[i].color, st[i].on ? 1 : 0,
             &halo_black);
    rc_st[i].on_black = true;
    halo_view_commit(rc_st[i], v);
  }
  // The transcription profile in use, when it is not the first: its number on a small disc of its colour, left of
  // Wi-Fi (Settings, Transcription; ui_settings.h). Profile 1 shows nothing: the device as it always was
  const int prof = I.profile > 0 && I.profile < CONFIG_PROFILES ? I.profile : 0;
  const float px = st[2].x - 30;
  HaloItem &pd = rc_prof[0];
  pd.kind = HI_CIRCLE, pd.x = px, pd.y = RC_STATUS_Y, pd.r = 9.5f, pd.scale = 1, pd.color = PROFILE_COLOR[prof];
  pd.alpha = prof ? 1 : 0, pd.on_black = true;
  halo_view_commit(pd, v);
  text_mid(rc_prof[1], n13, PROFILE_NUM[prof], MID_N13, px, RC_STATUS_Y, 1, C_ON_DISC, prof ? 1 : 0, &pd);
  halo_view_commit(rc_prof[1], v);

  // Side buttons: capsules (cell − RC_SIDE_PAD) × 108. Undo at the left, Send at the right; dark while they would
  // do nothing
  const float can = halo_clamp01(rc_can.x);
  for (int i = 0; i < 2; i++) {
    const int c = i ? 2 : 0;
    HaloItem &b = rc_side[i];
    b.kind = HI_RRECT, b.x = x[c], b.y = CY, b.w = w[c] - RC_SIDE_PAD, b.h = RC_SIDE_H, b.r = RC_SIDE_H / 2, b.scale = 1;
    b.color = mix_rgb(C_OFF, C_PRIMARY_DIM, can), b.alpha = 1, b.on_black = true;
    halo_view_commit(b, v);
    text_mid(rc_side_ic[i], ic32, i ? "\uf1d8" : "\uf0e2", MID_IC32, x[c], CY, 1, mix_rgb(C_ON_OFF, C_ON_PRIMARY, can),
             1, &b);
    halo_view_commit(rc_side_ic[i], v);
  }

  // The big button: shapes, ring sectors and caps — once a frame (drawn in record_draw)
  const bool mid = rc_last == 1, rec = M.state == ST_RECORDING;
  rc_shape(BK.kb, false, mid ? 152 : 104, 128, s);
  rc_shape(BK.kr, true, mid ? 176 : 128, 152, s);
  BK.cx = halo_view_x(v, x[1]), BK.cy = halo_view_y(v, CY);
  const ShapeK &r = BK.kr, &k = BK.kb;
  const bool pr = r.m > 0.001f;
  BK.rk.hw = RC_RING_HW * s;
  BK.r_in = (pr ? fminf(r.a - r.b, fminf(r.pw, r.ph)) : r.a - r.b) - BK.rk.hw - 1;
  BK.r_out = (pr ? fmaxf(r.a + r.b, fmaxf(r.pw, r.ph)) : r.a + r.b) + BK.rk.hw + 1;
  BK.b_in = (pr ? fminf(k.a - k.b, fminf(k.pw, k.ph)) : k.a - k.b) - 1;
  BK.b_out = (pr ? fmaxf(k.a + k.b, fmaxf(k.pw, k.ph)) : k.a + k.b) + 1;
  // The ring: recording — filled from 12 o'clock as the clip grows toward its cap, gaps of 4° at the fill's ends;
  // busy — a quarter going round; otherwise whole and plain.
  // The fill has a gap and a round end either side of it, so on a plain scale there would be nothing of it to draw
  // for the first 2.7 s of a recording, which is longer than many dictations last. It starts as a short stroke
  // instead, out within a few frames of the button turning red, and grows from that to the whole ring over the same
  // two minutes
  const float gap = 4.05f * HALO_PI / 180, cap_ms = AUDIO_MAX_SECONDS * 1000.0f;
  float ends[4] = {0, 0, 0, 2 * HALO_PI};
  uint32_t c_fill = C_RING;
  if (rec) {
    const float p0 = 2 * gap + RC_FILL_MIN_DEG * HALO_PI / 180 * halo_clamp01(rc_rec.x);
    const float prog = p0 + (2 * HALO_PI - p0) * halo_clamp01(M.clip_ms / cap_ms);
    ends[0] = gap, ends[1] = prog - gap, ends[2] = prog + gap, ends[3] = 2 * HALO_PI - gap;
    c_fill = M.clip_ms + RC_WARN_MS >= (uint32_t)cap_ms ? C_WARN : C_REC;
  } else if (rc_busy.target > 0.5f) {
    const float a = rc_spin, arc = HALO_PI / 2;
    ends[0] = a, ends[1] = a + arc, ends[2] = a + arc + 2 * gap, ends[3] = a + 2 * HALO_PI - 2 * gap;
  }
  BK.rk.fill = sector_make(ends[0], ends[1]), BK.rk.track = sector_make(ends[2], ends[3]);
  for (int e = 0; e < 4; e++) {  // the ends' centers — on the ring's middle line
    const float ux = sinf(ends[e]), uy = -cosf(ends[e]);
    float rr = 76 * s;
    for (int it = 0; it < 3; it++) rr -= shape_dist(BK.kr, ux * rr, uy * rr);
    BK.rk.cap[e][0] = BK.cx + ux * rr, BK.rk.cap[e][1] = BK.cy + uy * rr;
  }
  const float ka = v.a;
  uint32_t c_btn = mix_rgb(C_NOT_READY, C_PRIMARY, rc_ready.x), c_ic = mix_rgb(C_ON_NOT_READY, C_ON_PRIMARY, rc_ready.x);
  c_btn = mix_rgb(c_btn, C_BUSY, rc_busy.x);
  c_btn = mix_rgb(c_btn, C_REC, rc_rec.x), c_ic = mix_rgb(c_ic, C_ON_REC, rc_rec.x);
  BK.rk.c_fill = halo_dim(c_fill, (int)(ka * 256)), BK.rk.c_track = halo_dim(C_RING_TRACK, (int)(ka * 256));
  BK.c_btn = halo_dim(c_btn, (int)(ka * 256));
  uint32_t h = 2166136261u;
  for (float q : {BK.cx, BK.cy, s, r.a, r.b, r.m, r.pw, k.pw, ends[0] * 50, ends[1] * 50, ends[2] * 50, ends[3] * 50,
                  rc_rot * 400, ka, (float)(BK.c_btn >> 4), (float)(BK.rk.c_fill >> 4)})
    h = rc_mix(h, q);
  rc_damage(rc_dmg_big, ka > 0.004f ? h | 1 : 1, BK.cx - BK.r_out - 2, BK.cy - BK.r_out - 2, BK.cx + BK.r_out + 2,
            BK.cy + BK.r_out + 2);
  text_mid(rc_big_ic, ic56, "\uf130", MID_IC56, x[1], CY, 1, c_ic, 1, nullptr);  // the microphone, on the wave
  halo_view_commit(rc_big_ic, v);

  // Settings and Phrases: pills, their corners squeezing from round to 18 while pressed
  for (int i = 0; i < 2; i++) {
    const float p = halo_clamp01(rc_low[i].s.x), x = CX + (i ? RC_SET_DX : -RC_SET_DX);
    HaloItem &b = rc_low_bg[i];
    b.kind = HI_RRECT, b.x = x, b.y = RC_SET_Y, b.w = RC_SET_W, b.h = RC_SET_H, b.scale = 1;
    b.r = RC_SET_H / 2 + (18 - RC_SET_H / 2) * p, b.color = C_SMALL, b.alpha = 1, b.on_black = true;
    halo_view_commit(b, v);
    text_mid(rc_low_ic[i], ic32, RC_LOW_IC[i], rc_low_mid[i], x, RC_SET_Y, 1, C_ON_SURFACE, 1, &b);
    halo_view_commit(rc_low_ic[i], v);
  }
  if (rc_wave.x > 0.01f || rc_title.t < 0.4f || rc_sub.t < 0.4f) halo_subpixel = true;
}

static void record_draw() {
  if (rc_v.a <= 0.004f) return;
  line_draw(rc_title), line_draw(rc_sub);
  for (auto &it : rc_st) halo_item_draw(it);
  for (auto &it : rc_prof) halo_item_draw(it);
  for (int i = 0; i < 2; i++) halo_item_draw(rc_side[i]), halo_item_draw(rc_side_ic[i]);
  shape_draw(BK.cx, BK.cy, BK.kr, BK.r_in, BK.r_out, 0, &BK.rk);
  shape_draw(BK.cx, BK.cy, BK.kb, BK.b_in, BK.b_out, BK.c_btn, nullptr);
  halo_item_draw(rc_big_ic);
  for (int i = 0; i < 2; i++) halo_item_draw(rc_low_bg[i]), halo_item_draw(rc_low_ic[i]);
}

static void record_enter() {
  rc_armed = -1, rc_low_armed = -1;
}

static const HaloScreen RECORD = {record_enter, record_update, record_layout, record_draw, false, 0};

static void record_build() {
  for (int i = 0; i < 2; i++) rc_low_mid[i] = halo_text_mid(ic32, RC_LOW_IC[i]);
  line_set(rc_title, "Starting", t_title, C_ON_SURFACE);
  rc_title.t = rc_sub.t = 9;
}
