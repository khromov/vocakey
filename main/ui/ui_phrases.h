// ui_phrases.h — Phrases: the stored phrases as a list of cards, opened by the button beside Settings on the main
// screen. A tap types the phrase and then strikes the Send key (app_sm_phrase), and the main screen comes back, where
// the state machine shows it going out ("Sending"), or what stops it (no computer: the error line, and the Bluetooth
// screen if none is paired). The phrases are written on the settings page; with none there yet, this screen says so,
// and where that page is.
//
// The hardware buttons (core/menukey.h): the bottom one goes back; the top one does nothing in a list.
//
// Each card has its number in a disc, as the settings page numbers the fields ("Phrase 3"): the font has Latin letters
// only, so a Cyrillic phrase shows as question marks (text_fit), and the number is then what tells two of them apart.
// Included from ui.cpp after ui_settings.h.

#define C_PHRASE 0xC58AF9  // the discs: the settings page's colour for its Phrases section

static CardList *cl_phr;
static int ph_n = -1;  // how many cards the list was made for
static float ph_mid;   // the middle of the digits in t24 (halo_text_mid)
static Item ph_none[4];
static char ph_url[32];
static const char *const PH_NUM[PHRASES_MAX] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10"};

// The states the state machine takes a phrase in (EV_PHRASE, core/sm.c): nothing in flight, and past connecting
static bool phrases_can_type() {
  return M.state == ST_IDLE_READY || M.state == ST_NOT_READY || M.state == ST_ERROR;
}

static void phrases_row(int k, CardRow &r) {
  r.title = k < P.n ? P.s[k] : "";
  r.ifont = &t24, r.icon = k < PHRASES_MAX ? PH_NUM[k] : "", r.imid = ph_mid, r.color = C_PHRASE;
}
static void phrases_cards() {  // the cards for the list as it is now, from the top
  if (P.n < ph_n) cards_hide_from(*cl_phr, P.n);  // gone while on screen: nothing else would redraw where they were
  ph_n = P.n;
  cards_init(*cl_phr, "Phrases", P.n, false, phrases_row);
  cards_enter(*cl_phr);
}
// The list changed under the screen (a save from the settings page, or the worker's first look after it opened):
// in the update, so a tap is told against the cards on screen, and in the layout, which runs during the opening
// transition too, when the update does not
static void phrases_sync() {
  if (P.n != ph_n) phrases_cards();
}
static void phrases_enter() {
  phrases_cards();
  job(JOB_PHRASES | JOB_INFO);  // the settings page may have changed them; and the address, for an empty list
}
static void phrases_update(float dt) {
  phrases_sync();
  const int k = cards_update(*cl_phr, dt);
  if (k < 0 || k >= P.n) return;
  // One the machine can take now goes; while a dictation is in flight, or the device is still connecting, the error
  // tone instead. Either way back to the main screen, which says what the device is doing
  if (phrases_can_type()) {
    TONE(BEEP_PRESS);
    PHRASE_POST(k);
  } else {
    TONE(BEEP_ERROR);
  }
  nav_back();
}
static void phrases_layout(const HaloView &v0) {
  const HaloView v = shifted(v0);
  phrases_sync();
  cards_layout(*cl_phr, v);
  // None yet: where they are written
  const float a = P.n == 0 ? 1 : 0;
  if (I.sta) snprintf(ph_url, sizeof(ph_url), "http://%s", I.ip);
  else ph_url[0] = 0;
  label(ph_none[0], v, t24, MID24, "No phrases yet", 176, TEXT, a);
  label(ph_none[1], v, t20, MID20, "Add up to 10 on the", 220, DIM, a);
  label(ph_none[2], v, t20, MID20, I.sta ? "settings page, at" : "settings page", 248, DIM, a);
  label(ph_none[3], v, t20, MID20, ph_url, 288, C_ACCENT, a);
}
static void phrases_draw() {
  cards_draw(*cl_phr);
  for (auto &it : ph_none) halo_item_draw(it);
}
static const HaloScreen PHRASES = {phrases_enter, phrases_update, phrases_layout, phrases_draw, false, 0};

static void phrases_build() {
  ph_mid = halo_text_mid(t24, "0123456789");
  cl_phr = cards_new();
  phrases_cards();
}
