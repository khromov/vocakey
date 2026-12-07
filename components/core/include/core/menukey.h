/* The two hardware buttons while a menu is open: which of them is on top, and
 * what a press does there.
 *
 * Upright, BOOT is the upper of the two buttons at the board's edge and PWR
 * the lower. Turned upside down (Display -> Rotation, or Automatic) the board
 * is too, and PWR is on top. The roles follow the picture: the top button
 * enters or toggles, the bottom one goes back.
 *
 * The top button does something only where what is open has exactly one
 * control for it: the Updates screen's switch, and Restart on the question a
 * computer's request to flash raises. In a scrollable list (Settings, a
 * picker, Phrases), on a screen with several controls (Wi-Fi, Bluetooth,
 * Display), on one whose only control is a slider (Sound: the sliders stay the
 * finger's) or that has none (About, the setup screen), it does nothing. Each
 * screen says for itself whether it takes MENUKEY_PRIMARY (main/ui/).
 *
 * A press that comes while the screen is dimmed or dark only lights it: the
 * person may not be looking, and a button, unlike a touch, is pressed without
 * aiming at anything. Holding PWR (the power-off countdown) covers everything,
 * and a press then does nothing.
 *
 * Pure; the frame task asks it once per press (main/ui/ui.cpp). */
#pragma once

#include <stdbool.h>

typedef enum {
    MENUKEY_TOP,
    MENUKEY_BOTTOM,
} menukey_role_t;

/* Which one a press of BOOT (boot = true) or of PWR is, with the picture
 * upright or upside down. */
menukey_role_t menukey_role(bool boot, bool flipped);

/* What covers the screen, the uppermost first */
typedef enum {
    MENUKEY_LAYER_COUNTDOWN, /* PWR held: the countdown to the power going off */
    MENUKEY_LAYER_UPDATE,    /* the question a computer's request to flash raises */
    MENUKEY_LAYER_SETUP,     /* the setup hotspot's screen */
    MENUKEY_LAYER_SCREEN,    /* a screen over the main one: Settings and what it opens, Phrases */
    MENUKEY_LAYER_MAIN,      /* the main screen: no menu */
} menukey_layer_t;

typedef struct {
    menukey_layer_t layer;
    bool lit;           /* the screen was lit when the press came: not dimmed, not dark */
    bool update_asking; /* the question is up and not yet answered */
    bool update_armed;  /* ...and has been up long enough for Restart to take a press */
    bool setup_back;    /* the setup screen offers Back (the device has a network to go back to) */
} menukey_ctx_t;

typedef enum {
    MENUKEY_NOTHING,    /* nothing (the press has still lit the screen) */
    MENUKEY_BACK,       /* one screen back; from the first one opened, the main screen */
    MENUKEY_PRIMARY,    /* the one control of the screen in place, if it has exactly one */
    MENUKEY_RESTART,    /* the question's Restart */
    MENUKEY_NOT_NOW,    /* the question's Not now */
    MENUKEY_SETUP_BACK, /* the setup screen's Back */
} menukey_action_t;

menukey_action_t menukey_action(menukey_role_t role, const menukey_ctx_t *c);

/* For the log */
const char *menukey_action_name(menukey_action_t a);
