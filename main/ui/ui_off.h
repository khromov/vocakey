// ui_off.h — holding PWR down to switch the board off: what the screen shows meanwhile.
//
// The power chip does the switching off, by itself, once PWR has been held for as long as it is set to (four seconds,
// pmic.c). Nothing here brings that about and nothing here can stop it. A press that outlasts a tap (the chip's "long
// press", one second in) is on its way there, so from that moment the screen says so and shows how far along it is:
// a ring that closes as the power goes. Letting go takes it down again; the board stays on.
//
// When the button is let go is not something the chip says outright. It reports that the button moved, either way
// (HALO_PWR_EDGE), and after a long press the next move can only be the release.
//
// It is a layer of its own, over whatever is up, like the setup screen: what was open stays as it was underneath.
// Included from ui.cpp, before ui_power.h (holding PWR lights a dimmed screen).

// From the chip latching its long press to this code hearing of it: Halo reads the chip every 100 ms and the button
// task asks Halo every 30. The ring is drawn that much further along, so that it closes when the power goes and not
// after
#define OFF_HEARD_MS 65
// PWR is also what switched the board on, and a finger still on it a second later is a long press like any other —
// but one that wants the board on. Its countdown is real (keep holding and the chip switches off again), so it is
// shown, only not this early: by then a press that merely started the board has been let go
#define OFF_QUIET_MS 2500
// Still running this long after the ring closed: the chip did not switch off (it is set not to, or the times it
// reported are not the ones it keeps). Give the screen back
#define OFF_GIVE_UP_MS 1500

// How long before the chip switches the board off it leaves the Wi-Fi network (UI_PWR_LEAVE, net_wifi_leave()), so
// that the access point does not hold on to an association nobody answers for, and refuse the next power-on's
// (net_wifi.c, at s_last_reason). Enough for the deauthentication to go out from a busy radio and for this estimate's error
// (OFF_HEARD_MS give or take 65 ms); a finger let go later than this rejoins (UI_PWR_STAY)
#define OFF_LEAVE_MS 500

#define OFF_RING_Y 216.0f
#define OFF_RING_R 84.0f
#define OFF_RING_W 14.0f

static volatile uint32_t off_hold;  // halo_ms() | 1 when PWR's long press was heard of; 0 — not held (ui_pwr_event)
static HaloSpring off_show;         // 0 — not there, 1 — up
static float off_frac;              // the ring as drawn, 0..1
static bool off_up;                 // the layer is what this frame shows
static Item off_title, off_ring, off_icon, off_note;
static float off_mid;               // the power symbol's middle (halo_text_mid)
static uint32_t off_left;           // the hold (off_hold) that left the network; 0 — none (button task only)

// What the button task heard from Halo since it last asked (any task)
static void off_event(uint8_t ev) {
  // An edge in the same reading as the long press came after it: the press was that long, and is over
  if (ev & HALO_PWR_LONG) off_hold = ev & HALO_PWR_EDGE ? 0 : halo_ms() | 1;
  else if (ev & (HALO_PWR_EDGE | HALO_PWR_CLICK)) off_hold = 0;
}

// The button task, right after off_event: UI_PWR_LEAVE once a hold is OFF_LEAVE_MS from the power-off, UI_PWR_STAY
// once that hold is over and the board is still here
static uint8_t off_network() {
  const uint32_t hold = off_hold;
  if (!hold) {
    if (!off_left) return 0;
    off_left = 0;
    return UI_PWR_STAY;
  }
  if (hold == off_left) return 0;
  uint16_t long_ms, total_ms;
  pmic_pwr_times(&long_ms, &total_ms);
  if (long_ms + OFF_HEARD_MS + (int32_t)(halo_ms() - hold) + OFF_LEAVE_MS < total_ms) return 0;
  off_left = hold;
  return UI_PWR_LEAVE;
}

// Every frame, before the brightness
static void off_tick(float dt) {
  const uint32_t hold = off_hold;
  uint16_t long_ms, total_ms;
  pmic_pwr_times(&long_ms, &total_ms);
  bool on = false;
  float target = 0;
  if (hold) {
    const float held = long_ms + OFF_HEARD_MS + (int32_t)(halo_ms() - hold);
    if (held > total_ms + OFF_GIVE_UP_MS) off_hold = 0;
    else if (halo_ms() >= OFF_QUIET_MS) on = true, target = halo_clamp01(held / total_ms);
  }
  off_show.target = on ? 1 : 0;
  halo_spring_run(off_show, K_M3_FAST, dt);
  // The ring comes up already a quarter round (a second has gone by): it runs up to where the hold is, then keeps
  // pace with it. Let go, it stays where it stopped while the layer fades
  if (on) off_frac += (target - off_frac) * fminf(1, dt * 14);
  else if (off_show.x < 0.01f) off_frac = 0;
  off_up = on || off_show.x > 0.01f;
}

// The layer's update: its items
static void off_update() {
  const HaloView v;
  const float a = halo_clamp01(off_show.x);
  label(off_title, v, t_title, MID_TITLE, "Power off", 56, TEXT, a);
  off_ring.kind = HI_RING, off_ring.x = CX, off_ring.y = OFF_RING_Y, off_ring.r = OFF_RING_R, off_ring.w = OFF_RING_W;
  off_ring.v = halo_clamp01(off_frac), off_ring.scale = 1, off_ring.color = C_WARN, off_ring.color2 = C_TRACK;
  off_ring.alpha = a, off_ring.on_black = true;
  halo_view_commit(off_ring, v);
  text_mid(off_icon, ic56, "", off_mid, CX, OFF_RING_Y, 1, TEXT, a, &halo_black);
  off_icon.on_black = true;
  halo_view_commit(off_icon, v);
  label(off_note, v, t24, MID24, "Let go to cancel", 372, DIM, a);
}

static void off_draw() {
  halo_item_draw(off_title), halo_item_draw(off_ring), halo_item_draw(off_icon), halo_item_draw(off_note);
}

static void off_build() {
  off_mid = halo_text_mid(ic56, "");
}
