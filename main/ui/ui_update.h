// ui_update.h — the computer asks to flash new firmware: the screen asks the person at the device.
//
// tools/flash.sh writes one line to the keyboard's console (core/updreq.h), and hid_kbd.c hears it (ui_ask_update).
// The computer can only ask. Restart is what puts the device into the ROM bootloader, where the computer can flash it;
// Not now, or half a minute without an answer, and nothing happens. Without this, flashing a shipping build takes
// BOOT held while PWR is tapped. A computer that may simply restart its keyboard into the bootloader could also flash
// it with firmware that types whatever it likes into the next computer it is plugged into: so a person decides, every
// time, unless the owner has chosen otherwise. Set to update without asking (Settings, Updates; or the settings page,
// off by default), the device does not ask: it shows the restart and goes.
//
// A layer of its own, over whatever is up, like the setup screen and the power-off countdown; what was open stays as
// it was underneath. It lights a dark screen and keeps it lit while it is up. In demo mode it shows, and Restart does
// nothing (the worker takes no jobs there).
// Included from ui.cpp, before ui_power.h.

#define UPD_TIMEOUT_MS 30000   // unanswered this long, the question goes away
#define UPD_RESTART_MS 4000    // after Restart: the device is gone well before this, except in demo mode
#define UPD_ON_WARN 0x2B1700   // the text on the amber Restart button

static volatile uint32_t upd_asked;  // goes up with every request, once the worker has read whether to ask
static volatile bool upd_unasked;    // set to update without asking (the worker, before upd_asked): no question
static uint32_t upd_seen;            // the last request this layer took up
static uint32_t upd_until;           // halo_ms() at which the question goes away; 0 — not asked
static bool upd_restarting;          // Restart was tapped: the worker is restarting the device
static HaloSpring upd_show;          // 0 — not there, 1 — up
static bool upd_up;                  // the layer is what this frame shows
static Item upd_title, upd_line1, upd_line2, upd_line3;
static Button upd_yes, upd_no;

// Every frame, before the brightness: a new request opens the question (again: another request restarts its time)
static void upd_tick(float dt) {
  const uint32_t asked = upd_asked;
  if (asked != upd_seen) {
    upd_seen = asked;
    if (upd_unasked) {  // not to be asked: the worker is already restarting the device
      upd_restarting = true;
      upd_until = (halo_ms() + UPD_RESTART_MS) | 1;
    } else if (!upd_restarting) {
      upd_until = (halo_ms() + UPD_TIMEOUT_MS) | 1;
      button_reset(upd_yes), button_reset(upd_no);
    }
  }
  if (upd_until && (int32_t)(halo_ms() - upd_until) >= 0) upd_until = 0, upd_restarting = false;
  upd_show.target = upd_until ? 1 : 0;
  halo_spring_run(upd_show, K_M3_FAST, dt);
  upd_up = upd_until || upd_show.x > 0.01f;
}

static void upd_update(float dt) {
  const HaloView v;
  const float a = halo_clamp01(upd_show.x);
  const bool asking = upd_until && !upd_restarting;
  if (button_update(upd_yes, dt, asking)) {
    upd_restarting = true;
    upd_until = (halo_ms() + UPD_RESTART_MS) | 1;
    job(JOB_BOOTLOADER);
  }
  if (button_update(upd_no, dt, asking)) upd_until = 0;
  label(upd_title, v, t_title, MID_TITLE, "Update", 56, TEXT, a);
  if (upd_restarting) {
    label(upd_line1, v, t24, MID24, "Restarting into", 168, TEXT, a);
    label(upd_line2, v, t24, MID24, "update mode", 204, TEXT, a);
    label(upd_line3, v, t20, MID20, "The computer flashes it now", 252, DIM, a);
  } else {
    label(upd_line1, v, t24, MID24, "The computer asks to", 136, TEXT, a);
    label(upd_line2, v, t24, MID24, "install new firmware", 172, TEXT, a);
    label(upd_line3, v, t20, MID20, "Only if you started it", 214, DIM, a);
  }
  // Well apart: 44 pixels between the pills, and between their touch areas (button_update, 6 beyond each) a band
  // that is neither. A finger aimed at one lands on the other otherwise (14 apart, it did)
  const float b = asking ? a : 0;
  button_layout(upd_yes, v, CX, 286, 240, 64, "Restart", C_WARN, UPD_ON_WARN, b);
  button_layout(upd_no, v, CX, 394, 240, 64, "Not now", CARD_HI, TEXT, b);
}

static void upd_draw() {
  halo_item_draw(upd_title), halo_item_draw(upd_line1), halo_item_draw(upd_line2), halo_item_draw(upd_line3);
  button_draw(upd_yes), button_draw(upd_no);
}
