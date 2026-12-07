/* The two hardware buttons while a menu is open: which of them is on top, and
 * what a press does there.
 *
 * Upright, BOOT is the upper of the two buttons at the board's edge and PWR
 * the lower. Turned upside down (Display -> Rotation, or Automatic) the board
 * is too, and PWR is on top. The roles follow the picture.
 *
 * The bottom button goes back: one screen back (from the first one opened,
 * to the main screen), Not now on the question a computer's request to flash
 * raises, Back on the setup screen where it offers one.
 *
 * The top button does nothing in a menu. The owner's rule is that it works a
 * screen's control only where the screen has exactly one: never in a
 * scrollable list (Settings, a picker, Phrases), nor where there are several
 * (Wi-Fi, Bluetooth, Display), nor on a slider (Sound). The two screens that
 * have exactly one keep it for a tap. The question's Restart: upright, the
 * top button is BOOT, the Send and dictation key used without looking, and a
 * computer that wants to flash the device chooses when the question is up
 * (it reads the console, and may ask again and again). The Updates switch:
 * switched on, any computer may flash the device with no question at all.
 * The press is still the menu's: it neither dictates, sends nor undoes.
 *
 * Which presses are the menu's (menukey_is_menus): every one while a menu is
 * on the screen. While it is closing (the first screen over the main one on
 * its way back to it, after the bottom button or a back swipe let go; or the
 * update question fading out after its answer), a press of the top button is
 * the main screen's already, so that upright BOOT dictates at once after a
 * back; one of the bottom button is still the menu's, where it does nothing,
 * so that a Back or Not now pressed twice does not become an Undo (or,
 * upside down, a Send).
 *
 * A press that comes while the screen is dimming, dimmed or dark only lights
 * it: the person may not be looking, and a button, unlike a touch, is pressed
 * without aiming at anything. The power-off countdown (PWR held) is not a
 * menu: over a menu, that menu's presses do nothing; over the main screen,
 * BOOT does what it always did there.
 *
 * Pure; main/ui/ui.cpp asks it once per press. */
#pragma once

#include <stdbool.h>

typedef enum {
    MENUKEY_TOP,
    MENUKEY_BOTTOM,
} menukey_role_t;

/* Which one a press of BOOT (boot = true) or of PWR is, with the picture
 * upright or upside down. */
menukey_role_t menukey_role(bool boot, bool flipped);

/* Whether a press is the menu's rather than the main screen's (a dictation, a
 * Send, an Undo). shown: a menu is on the screen and not closing; closing: the
 * menu is closing (see above). */
bool menukey_is_menus(menukey_role_t role, bool shown, bool closing);

/* What covers the screen, the uppermost first */
typedef enum {
    MENUKEY_LAYER_COUNTDOWN, /* PWR held: the countdown to the power going off */
    MENUKEY_LAYER_UPDATE,    /* the question a computer's request to flash raises */
    MENUKEY_LAYER_SETUP,     /* the setup hotspot's screen */
    MENUKEY_LAYER_SCREEN,    /* a screen over the main one: Settings and what it opens, Phrases */
    MENUKEY_LAYER_MAIN,      /* the main screen: no menu (or the last one closing to it) */
} menukey_layer_t;

typedef struct {
    menukey_layer_t layer;
    bool lit;           /* the screen was lit when the press came: not dimmed, not dark */
    bool update_asking; /* the question is up and not yet answered */
    bool setup_back;    /* the setup screen offers Back (the device has a network to go back to) */
} menukey_ctx_t;

typedef enum {
    MENUKEY_NOTHING,    /* nothing (the press has still lit the screen) */
    MENUKEY_BACK,       /* one screen back; from the first one opened, the main screen */
    MENUKEY_NOT_NOW,    /* the question's Not now */
    MENUKEY_SETUP_BACK, /* the setup screen's Back */
} menukey_action_t;

menukey_action_t menukey_action(menukey_role_t role, const menukey_ctx_t *c);

/* For the log */
const char *menukey_action_name(menukey_action_t a);
