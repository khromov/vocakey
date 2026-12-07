// ui_setup.h — the setup hotspot's screen: how to reach the portal. A QR code that joins a phone to the hotspot, and
// under it the same thing in words — the network, its password, the address to open.
//
// It is not a screen in the navigation: the state machine puts it up (ui_show_setup) and takes it down
// (ui_show_main) whatever is open, so it is a layer of its own that covers everything while M.setup is set; what was
// open stays as it was underneath. It never dims. Where it has Back, the bottom hardware button is Back too
// (core/menukey.h); the top one does nothing here.
// Included from ui.cpp.

// Top to bottom, over the whole height of the screen
#define SU_HEAD_Y 44.0f
#define SU_HINT_Y 86.0f
#define SU_QR_Y 208.0f   // the code's middle
#define SU_QR_SIZE 176   // the modules fit into this, whole pixels each
#define SU_QR_PAD 10     // the quiet zone around them
#define SU_SSID_Y 340.0f
#define SU_PASS_Y 376.0f
#define SU_URL_Y 412.0f

static Item su_head, su_hint, su_bg, su_ssid, su_pass, su_url;
static Button su_back;
static char su_ssid_s[40], su_pass_s[40], su_url_s[40];
static uint32_t su_gen;
static int su_px, su_x0, su_y0;  // a module's size; the top left module's corner

static void setup_update(float dt) {
  const HaloView v;
  const HaloFinger &f = halo_finger;
  // Back, or the same swipe from the left edge that closes every other screen
  const bool swiped = f.released && f.edge == HALO_EDGE_LEFT && f.x - f.x0 > 90;
  if (button_update(su_back, dt, M.setup_exit) || (swiped && M.setup_exit)) SM_POST(EV_SETUP_EXIT);
  if (M.setup_gen != su_gen) {  // a new hotspot: new texts, a new code
    su_gen = M.setup_gen;
    button_reset(su_back);
    text_fit(su_ssid_s, sizeof(su_ssid_s), t24, M.prov.ssid, 340);
    snprintf(su_pass_s, sizeof(su_pass_s), "Password %s", M.prov.pass);
    snprintf(su_url_s, sizeof(su_url_s), "then open %s", M.prov.url);
    const int n = qr_n[1];
    su_px = n > 0 ? SU_QR_SIZE / n : 0;
    su_x0 = (int)CX - n * su_px / 2, su_y0 = (int)SU_QR_Y - n * su_px / 2;
    halo_damage_all();
  }
  const float side = qr_n[1] * su_px + 2 * SU_QR_PAD;
  label(su_head, v, t_title, MID_TITLE, "Setup", SU_HEAD_Y, TEXT);
  label(su_hint, v, t20, MID20, "Join this Wi-Fi from your phone", SU_HINT_Y, DIM);
  su_bg.kind = HI_RRECT, su_bg.x = CX, su_bg.y = SU_QR_Y, su_bg.w = side, su_bg.h = side, su_bg.r = 12, su_bg.scale = 1;
  su_bg.color = 0xFFFFFF, su_bg.alpha = su_px > 0 ? 1 : 0, su_bg.on_black = true;
  halo_view_commit(su_bg, v);
  label(su_ssid, v, t24, MID24, su_ssid_s, SU_SSID_Y, TEXT);
  label(su_pass, v, t24, MID24, su_pass_s, SU_PASS_Y, C_ACCENT);
  label(su_url, v, t20, MID20, su_url_s, SU_URL_Y, DIM);
  // Back, beside the title, only once the device has a network to go back to: on a first setup there is nowhere
  // else to be
  button_layout(su_back, v, 62, SU_HEAD_Y, 88, 46, "Back", CARD_HI, TEXT, M.setup_exit ? 1 : 0);
}

static void setup_draw() {
  halo_item_draw(su_head), halo_item_draw(su_hint), halo_item_draw(su_bg);
  // The dark modules, a run at a time, in the rows of this band
  const int n = qr_n[1];
  for (int my = 0; my < n && su_px > 0; my++) {
    const int y0 = su_y0 + my * su_px, y1 = y0 + su_px - 1;
    if (y1 < hb.y || y0 >= hb.y + hb.rows) continue;
    const uint64_t row = qr_rows[1][my];
    for (int mx = 0; mx < n; mx++) {
      if (!(row >> mx & 1)) continue;
      int end = mx;
      while (end + 1 < n && (row >> (end + 1) & 1)) end++;
      halo_rect(su_x0 + mx * su_px, y0, su_x0 + (end + 1) * su_px - 1, y1, 0x000000);
      mx = end;
    }
  }
  halo_item_draw(su_ssid), halo_item_draw(su_pass), halo_item_draw(su_url);
  button_draw(su_back);
}

static void setup_build() {
  su_gen = 0;
}
