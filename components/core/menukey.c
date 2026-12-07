#include "core/menukey.h"

menukey_role_t menukey_role(bool boot, bool flipped)
{
    return boot != flipped ? MENUKEY_TOP : MENUKEY_BOTTOM;
}

menukey_action_t menukey_action(menukey_role_t role, const menukey_ctx_t *c)
{
    if (!c->lit) {
        return MENUKEY_NOTHING;
    }
    const bool top = role == MENUKEY_TOP;
    switch (c->layer) {
    case MENUKEY_LAYER_UPDATE:
        if (!c->update_asking) {
            return MENUKEY_NOTHING; /* restarting, or on its way out */
        }
        if (top) {
            return c->update_armed ? MENUKEY_RESTART : MENUKEY_NOTHING;
        }
        return MENUKEY_NOT_NOW;
    case MENUKEY_LAYER_SETUP:
        return !top && c->setup_back ? MENUKEY_SETUP_BACK : MENUKEY_NOTHING;
    case MENUKEY_LAYER_SCREEN:
        return top ? MENUKEY_PRIMARY : MENUKEY_BACK;
    case MENUKEY_LAYER_COUNTDOWN:
    case MENUKEY_LAYER_MAIN:
    default:
        return MENUKEY_NOTHING;
    }
}

const char *menukey_action_name(menukey_action_t a)
{
    switch (a) {
    case MENUKEY_BACK: return "back";
    case MENUKEY_PRIMARY: return "the screen's one control";
    case MENUKEY_RESTART: return "Restart";
    case MENUKEY_NOT_NOW: return "Not now";
    case MENUKEY_SETUP_BACK: return "setup Back";
    case MENUKEY_NOTHING:
    default: return "nothing";
    }
}
