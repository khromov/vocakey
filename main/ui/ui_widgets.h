// ui_widgets.h — the parts the screens are assembled from: text placement, the press animation, a pill button, a
// stepped slider, a switch, and a scrolling list of cards. Halo itself has only shapes, text and the list's physics;
// these follow how the HaloWatch sketch builds its own (HaloWatch.ino, settings.h, display.h).
// Included from ui.cpp.

// ---------- Text ----------
// Text by the middle of its letters (mid — halo_text_mid) at (x, y). on — what it lies on (a solid card, a circle or
// &halo_black): the letters' edges then come in ready colours, with no blending
static void text_mid(HaloItem &it, const HaloFont &f, const char *s, float mid, float x, float y, float sc,
                     uint32_t color, float alpha, const HaloItem *on) {
  it.kind = HI_TEXT, it.font = &f, it.text = s, it.align = 1, it.color = color, it.on_black = false, it.on = on;
  it.x = x, it.y = y + (f.line / 2.0f - mid) * sc, it.scale = sc, it.alpha = alpha;
}
// Text from the left edge x, the baseline at y
static void text_base(HaloItem &it, const HaloFont &f, const char *s, float x, float y, float sc, uint32_t color,
                      float alpha, const HaloItem *on) {
  it.kind = HI_TEXT, it.font = &f, it.text = s, it.align = 0, it.color = color, it.on_black = false, it.on = on;
  it.x = x, it.y = y + (f.line / 2.0f - f.ascent) * sc, it.scale = sc, it.alpha = alpha;
}

// s into out for font f: a character the font cannot draw becomes "?", and the result is cut to fit max_w pixels,
// with "…" where it was cut (at a UTF-8 character boundary). The "?" is for what the UI did not write — a network
// name is 32 bytes of anything, and a letter silently left out makes another name of it ("Mller" for "Müller"), or
// no name at all
static void text_fit(char *out, size_t cap, const HaloFont &f, const char *s, float max_w) {
  size_t n = 0;
  while (*s) {
    const char *from = s;
    const bool drawn = halo_glyph(f, halo_utf8_next(s)) != nullptr;
    const size_t len = drawn ? (size_t)(s - from) : 1;
    if (n + len + 1 > cap) break;
    if (drawn) memcpy(out + n, from, len);
    else out[n] = '?';
    n += len;
  }
  if (cap) out[n < cap ? n : cap - 1] = 0;
  if (halo_text_width(f, out) <= max_w) return;
  while (n > 0) {
    do n--;
    while (n > 0 && ((uint8_t)out[n] & 0xC0) == 0x80);
    while (n > 0 && out[n - 1] == ' ') n--;
    if (n + 4 > cap) continue;
    memcpy(out + n, "…", 4);  // three bytes and the terminator
    if (halo_text_width(f, out) <= max_w) return;
  }
  out[0] = 0;
}

static uint32_t mix_rgb(uint32_t a, uint32_t b, float t) {
  const int k = (int)(halo_clamp01(t) * 256);
  uint32_t out = 0;
  for (int sh = 0; sh <= 16; sh += 8) {
    const int ca = a >> sh & 255, cb = b >> sh & 255;
    out |= (uint32_t)(ca + (((cb - ca) * k) >> 8)) << sh;
  }
  return out;
}

// ---------- Press (as on Wear OS buttons) ----------
// 0 — released, 1 — pressed. The press is a very fast spring, the release a slow one with a bounce. Even a short tap
// plays the press out to at least 0.75 and only then releases: the press is always visible
struct Press {
  HaloSpring s;
  bool going_down;
};
static void press_update(Press &p, bool held, float dt, const HaloSpringK &k_down = K_PRESS) {
  if (held) p.going_down = true;
  else if (p.going_down && p.s.x >= 0.75f) p.going_down = false;
  p.s.target = p.going_down ? 1 : 0;
  halo_spring_run(p.s, p.going_down ? k_down : K_RELEASE, dt);
}
static void press_reset(Press &p) {
  halo_spring_set(p.s, 0), p.going_down = false;
}

// ---------- A pill button with a label ----------
struct Button {
  HaloItem bg, label;
  Press press;
  bool armed;
  float x, y, w, h;  // where it was laid out last (for the finger)
};
static void button_reset(Button &b) {
  press_reset(b.press), b.armed = false;
}
// In a screen's update. True — tapped this frame
static bool button_update(Button &b, float dt, bool enabled = true) {
  const HaloFinger &f = halo_finger;
  if (f.pressed) b.armed = enabled && !f.owner && fabsf(f.x0 - b.x) < b.w / 2 && fabsf(f.y0 - b.y) < b.h / 2 + 6;
  if (f.dragging) b.armed = false;
  const bool hit = f.tap && b.armed;
  press_update(b.press, b.armed && f.down, dt);
  if (!f.down) b.armed = false;
  return hit;
}
static void button_layout(Button &b, const HaloView &v, float x, float y, float w, float h, const char *text,
                          uint32_t bg, uint32_t fg, float alpha = 1) {
  const float p = halo_clamp01(b.press.s.x);
  b.x = x, b.y = y, b.w = w, b.h = h;
  HaloItem &g = b.bg;  // pressed — the corners squeeze, as on the cards
  g.kind = HI_RRECT, g.x = x, g.y = y, g.w = w, g.h = h, g.r = h / 2 + (h / 4 - h / 2) * p, g.scale = 1;
  g.color = bg, g.alpha = alpha, g.on_black = true;
  halo_view_commit(g, v);
  text_mid(b.label, t24, text, MID24, x, y, 1, fg, alpha, &g);
  halo_view_commit(b.label, v);
}
static void button_draw(const Button &b) {
  halo_item_draw(b.bg), halo_item_draw(b.label);
}

// ---------- A stepped slider: "−", a bar, "+" in one pill (the Wear OS inline slider, as HaloWatch's display.h) ----
#define SL_W 328.0f
#define SL_H 88.0f
#define SL_BTN 80.0f  // the "−" and "+" zones
#define SL_STEPS_MAX 8
struct Slider {
  int steps, value;
  float shown, from, t;  // in steps; a 150 ms catch-up
  Press press[2];
  int armed;  // −1 — "−", 1 — "+", 2 — the bar, 0 — nothing
  uint32_t hold_at;
  float y;
  HaloItem pill, track, fill, dot[SL_STEPS_MAX - 1], circle[2], icon[2];
};
static void slider_init(Slider &s, int steps, int value) {
  s.steps = steps, s.value = value, s.shown = s.from = value, s.t = 9, s.armed = 0;
}
static void slider_reset(Slider &s) {
  s.armed = 0;
  for (auto &p : s.press) press_reset(p);
}
static void slider_set(Slider &s, int v) {
  v = constrain(v, 0, s.steps);
  if (v == s.value) return;
  s.from = s.shown, s.t = 0, s.value = v;
}
// In a screen's update. True — the value changed this frame
static bool slider_update(Slider &s, float dt) {
  const HaloFinger &f = halo_finger;
  const int before = s.value;
  const float x0 = CX - SL_W / 2, x1 = CX + SL_W / 2, bx = x0 + SL_BTN, bw = SL_W - 2 * SL_BTN;
  const bool on_pill = fabsf(f.y0 - s.y) < SL_H / 2 && f.x0 > x0 && f.x0 < x1;
  if (f.pressed) {
    s.armed = !on_pill || f.owner ? 0 : f.x0 < bx ? -1 : f.x0 > bx + bw ? 1 : 2;
    s.hold_at = halo_ms() + 500;
  }
  if (s.armed == 2 && f.down && (!f.dragging || f.horiz) && halo_finger_claim(&s.armed))  // the bar: by position
    slider_set(s, (int)lroundf(halo_clamp01((f.x - bx) / bw) * s.steps));
  if ((s.armed == -1 || s.armed == 1) && f.dragging) s.armed = 0;  // moved — a swipe, not a press
  if ((s.armed == -1 || s.armed == 1) && f.tap) slider_set(s, s.value + s.armed);
  if ((s.armed == -1 || s.armed == 1) && f.down && (int32_t)(halo_ms() - s.hold_at) >= 0)  // held: a repeat
    slider_set(s, s.value + s.armed), s.hold_at = halo_ms() + 90;
  press_update(s.press[0], s.armed == -1 && f.down, dt);
  press_update(s.press[1], s.armed == 1 && f.down, dt);
  if (!f.down) s.armed = 0;
  s.t = fminf(s.t + dt, 9);
  s.shown = s.from + (s.value - s.from) * halo_ease(EASE_SHARP, s.t / 0.15f);
  return s.value != before;
}
static void slider_layout(Slider &s, const HaloView &v, float y) {
  s.y = y;
  HaloItem &pl = s.pill;
  pl.kind = HI_RRECT, pl.x = CX, pl.y = y, pl.w = SL_W, pl.h = SL_H, pl.r = SL_H / 2;
  pl.scale = 1, pl.alpha = 1, pl.color = CARD_HI, pl.on_black = true;
  halo_view_commit(pl, v);
  for (int i = 0; i < 2; i++) {
    const float p = halo_clamp01(s.press[i].s.x), cx = i ? CX + SL_W / 2 - SL_BTN / 2 : CX - SL_W / 2 + SL_BTN / 2;
    HaloItem &c = s.circle[i];
    c.kind = HI_CIRCLE, c.x = cx, c.y = y, c.r = 36 * p, c.scale = 1, c.color = C_TRACK, c.on_black = false;
    c.alpha = p > 0.01f ? 1 : 0;
    halo_view_commit(c, v);
    text_mid(s.icon[i], ic32, i ? "\uf067" : "\uf068", MID_IC32, cx, y, 1, TEXT, 1, nullptr);
    halo_view_commit(s.icon[i], v);
  }
  // The bar: the empty part thin, the filled one thick, round ends; dots between the steps
  const float bx = CX - SL_W / 2 + SL_BTN, bw = SL_W - 2 * SL_BTN, r = halo_clamp01(s.shown / s.steps), filled = bw * r;
  HaloItem &tr = s.track, &fl = s.fill;
  tr.kind = HI_RRECT, tr.x = bx + bw / 2, tr.y = y, tr.w = bw, tr.h = 8, tr.r = 4;
  tr.scale = 1, tr.alpha = 1, tr.color = C_TRACK, tr.on_black = false;
  fl.kind = HI_RRECT, fl.x = bx + filled / 2, fl.y = y, fl.w = filled, fl.h = 24, fl.r = 12;
  fl.scale = 1, fl.alpha = filled > 1 ? 1 : 0, fl.color = C_ACCENT, fl.on_black = false;
  halo_view_commit(tr, v), halo_view_commit(fl, v);
  for (int i = 1; i < SL_STEPS_MAX; i++) {  // at the filled part's round end — no dot: the end itself marks the step
    HaloItem &d = s.dot[i - 1];
    d.kind = HI_CIRCLE, d.x = bx + i * (bw + 8) / s.steps - 4, d.y = y, d.r = 4, d.scale = 1;
    d.alpha = i < s.steps ? halo_clamp01((fabsf(d.x - (bx + filled)) - 6) / 6) : 0;
    d.color = d.x < bx + filled ? C_ON_ACCENT : C_OUTLINE, d.on_black = false;
    halo_view_commit(d, v);
  }
}
static void slider_draw(const Slider &s) {
  halo_item_draw(s.pill);
  for (int i = 0; i < 2; i++) halo_item_draw(s.circle[i]), halo_item_draw(s.icon[i]);
  halo_item_draw(s.track), halo_item_draw(s.fill);
  for (auto &d : s.dot) halo_item_draw(d);
}

// ---------- A switch, at the right end of a card ----------
struct Switch {
  HaloItem track, knob;
  HaloSpring s;  // 0 — off, 1 — on
};
static void switch_layout(Switch &w, const HaloView &v, float x, float y, float sc, bool on, float alpha, float dt) {
  w.s.target = on ? 1 : 0;
  halo_spring_run(w.s, K_M3_FAST, dt);
  const float k = halo_clamp01(w.s.x);
  HaloItem &t = w.track, &n = w.knob;
  t.kind = HI_RRECT, t.x = x, t.y = y, t.w = 60, t.h = 36, t.r = 18, t.scale = sc;
  t.color = mix_rgb(C_TRACK, C_ACCENT, k), t.alpha = alpha, t.on_black = false;
  n.kind = HI_CIRCLE, n.x = x + (k - 0.5f) * 24 * sc, n.y = y, n.r = 12 + 2 * k, n.scale = sc;
  n.color = mix_rgb(C_OUTLINE, C_ON_ACCENT, k), n.alpha = alpha, n.on_black = false;
  halo_view_commit(t, v), halo_view_commit(n, v);
}
static void switch_draw(const Switch &w) {
  halo_item_draw(w.track), halo_item_draw(w.knob);
}

// ---------- A scrolling list of cards under a header (Wear OS TransformingLazyColumn: halo_list does the physics) --
// A card has a title and, optionally, a subtitle, an icon in a coloured disc at the left, and at the right either a
// check mark or a switch. Whoever owns the list describes row k each frame through a callback; a row's texts may
// change from frame to frame (the items notice).
#define CL_ROWS 16
#define CL_W 328.0f    // 20 px to each screen edge
#define CL_H 104.0f    // a card with a subtitle
#define CL_H1 80.0f    // a card with a title only
#define CL_HEAD 64.0f
#define CL_STILL 48.0f  // px/s: a list moving faster than this is in motion, and a touch stops it, pressing nothing
struct CardRow {
  const char *title = "", *sub = nullptr;
  const HaloFont *ifont = nullptr;  // an icon in a disc at the left (nullptr — none)
  const char *icon = "";
  float imid = 0;                   // its middle in ifont (halo_text_mid; 0 — an icon of ic24's)
  uint32_t color = 0;               // the disc
  bool mark = false;                // a check at the right
  int sw = -1;                      // a switch at the right: 0 — off, 1 — on (−1 — none)
};
typedef void (*CardRowFn)(int k, CardRow &r);
struct CardList {
  HaloList list;
  int n = 0, armed = -1;
  bool subs = true;
  const char *head = "";
  CardRowFn row = nullptr;
  float dt = 0;
  HaloItem i_head, bg[CL_ROWS], disc[CL_ROWS], icon[CL_ROWS], title[CL_ROWS], sub[CL_ROWS], mark[CL_ROWS];
  Switch sw[CL_ROWS];
  Press press[CL_ROWS];
  char fit_title[CL_ROWS][48], fit_sub[CL_ROWS][48];
};
static void cards_init(CardList &c, const char *head, int n, bool subs, CardRowFn row) {
  float h[CL_ROWS + 1];
  c.n = n < CL_ROWS ? n : CL_ROWS, c.subs = subs, c.head = head, c.row = row;
  h[0] = CL_HEAD;
  for (int i = 0; i < c.n; i++) h[i + 1] = subs ? CL_H : CL_H1;
  halo_list_init(c.list, h, c.n + 1, 64, H - 40, true);
}
static void cards_enter(CardList &c) {  // from the top
  halo_list_reset(c.list);
  c.armed = -1;
  for (auto &p : c.press) press_reset(p);
}
// To show row k: scroll so that it sits in the middle (a picker opens on its current choice)
static void cards_show(CardList &c, int k) {
  const float hh = c.subs ? CL_H : CL_H1, want = CY - hh / 2 - (c.list.cum[k + 1]);
  const float lo = halo_list_min(c.list), hi = c.list.top;
  c.list.scroll = lo < hi ? fminf(hi, fmaxf(lo, want)) : hi;
  c.list.fling_v = 0, c.list.flinging = c.list.back_on = false;
  halo_list_update(c.list, 0, false);  // lays it out there
}
// In the screen's update. Returns the row tapped this frame, or −1
static int cards_update(CardList &c, float dt) {
  const HaloFinger &f = halo_finger;
  c.dt = dt;
  // A finger that comes down on a list in motion stops it, and that is all it does: the row that happened to be
  // passing under it is not pressed (in a picker that would store whichever layout the fling was caught on). Slower
  // than CL_STILL the rows are as good as where they will stay, and a tap means the row. Taken before the list's
  // own update, which is what stops the fling
  const float speed = c.list.flinging ? fabsf(c.list.fling_v) : c.list.back_on ? fabsf(c.list.back.v) : 0;
  halo_list_update(c.list, dt);
  if (f.pressed) {  // which row the finger came down on (rows are the list's items 1..)
    const int i = halo_list_hit(c.list, f.y0) - 1;
    c.armed = !f.owner && speed < CL_STILL && i >= 0 && i < c.n && fabsf(f.x0 - CX) < CL_W / 2 * c.list.fx[i + 1].s ? i : -1;
  }
  if (f.dragging) c.armed = -1;
  const int hit = f.tap ? c.armed : -1;
  for (int i = 0; i < c.n; i++) press_update(c.press[i], i == c.armed && f.down, dt);
  if (!f.down) c.armed = -1;
  return hit;
}
static void cards_layout(CardList &c, const HaloView &v) {
  const HaloListFx &h = c.list.fx[0];
  if (c.list.moving && v.a > 0 && v.s >= 0.999f) halo_subpixel = true;
  text_mid(c.i_head, t_title, c.head, MID_TITLE, CX, h.top + CL_HEAD / 2, 1, TEXT, h.a_bg, &halo_black);
  c.i_head.on_black = true;
  halo_view_commit(c.i_head, v);
  const float ch = c.subs ? CL_H : CL_H1;
  for (int k = 0; k < c.n; k++) {
    const HaloListFx &f = c.list.fx[k + 1];
    CardRow d;
    c.row(k, d);
    const bool vis = halo_list_item_visible(c.list, k + 1), has_sub = c.subs && d.sub && *d.sub;
    const float s = f.s, hh = ch * s, w = CL_W * s, x0 = CX - w / 2, y0 = f.top;
    const float p = halo_clamp01(c.press[k].s.x), ac = vis ? f.a_c : 0;
    const float tx = x0 + (d.ifont ? 104 : 36) * s, right = d.mark || d.sw >= 0 ? 84 : 28;
    const float tw = CL_W - (d.ifont ? 104 : 36) - right;
    HaloItem &bg = c.bg[k];  // pressed — the corners squeeze
    bg.kind = HI_RRECT, bg.x = CX, bg.y = y0 + hh / 2, bg.w = CL_W, bg.h = ch, bg.scale = s;
    bg.r = ch / 2 + (ch / 2 - 16 - ch / 2) * p, bg.color = CARD_HI, bg.alpha = vis ? f.a_bg : 0, bg.on_black = true;
    halo_view_commit(bg, v);
    HaloItem &dc = c.disc[k];
    dc.kind = HI_CIRCLE, dc.x = x0 + 56 * s, dc.y = y0 + hh / 2, dc.r = 32, dc.scale = s, dc.color = d.color;
    dc.alpha = d.ifont ? ac : 0, dc.on_black = true;
    halo_view_commit(dc, v);
    text_mid(c.icon[k], d.ifont ? *d.ifont : ic24, d.icon, d.imid ? d.imid : MID_IC24, x0 + 56 * s, y0 + hh / 2, s,
             C_ON_DISC, d.ifont ? ac : 0, &dc);
    halo_view_commit(c.icon[k], v);
    text_fit(c.fit_title[k], sizeof(c.fit_title[k]), t24, d.title, tw);
    text_fit(c.fit_sub[k], sizeof(c.fit_sub[k]), t20, has_sub ? d.sub : "", tw);
    if (has_sub) {
      text_base(c.title[k], t24, c.fit_title[k], tx, y0 + 46 * s, s, TEXT, ac, &bg);
      text_base(c.sub[k], t20, c.fit_sub[k], tx, y0 + 80 * s, s, DIM, ac, &bg);
    } else {  // one line — in the card's middle
      text_mid(c.title[k], t24, c.fit_title[k], MID24, tx, y0 + hh / 2, s, TEXT, ac, &bg);
      c.title[k].align = 0;
      text_base(c.sub[k], t20, "", tx, y0, s, DIM, 0, &bg);
    }
    halo_view_commit(c.title[k], v), halo_view_commit(c.sub[k], v);
    text_mid(c.mark[k], ic24, "\uf00c", MID_IC24, x0 + w - 48 * s, y0 + hh / 2, s, C_ACCENT, d.mark ? ac : 0, &bg);
    halo_view_commit(c.mark[k], v);
    switch_layout(c.sw[k], v, x0 + w - 58 * s, y0 + hh / 2, s, d.sw > 0, d.sw >= 0 ? ac : 0, c.dt);
  }
  c.dt = 0;  // the switches move once a frame, however many times the screen is laid out
}
// Rows from `from` on are gone while the list is on screen (it got shorter): their items are taken off, which redraws
// where they were. Rows that were never shown cost nothing
static void cards_hide_from(CardList &c, int from) {
  for (int k = from < 0 ? 0 : from; k < CL_ROWS; k++)
    for (HaloItem *it : {&c.bg[k], &c.disc[k], &c.icon[k], &c.title[k], &c.sub[k], &c.mark[k], &c.sw[k].track,
                         &c.sw[k].knob}) {
      it->alpha = 0;
      halo_item_commit(*it);
    }
}
static void cards_draw(const CardList &c) {
  halo_item_draw(c.i_head);
  for (int k = 0; k < c.n; k++) {
    halo_item_draw(c.bg[k]), halo_item_draw(c.disc[k]), halo_item_draw(c.icon[k]);
    halo_item_draw(c.title[k]), halo_item_draw(c.sub[k]), halo_item_draw(c.mark[k]);
    switch_draw(c.sw[k]);
  }
}
