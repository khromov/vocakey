#include "core/menukey.h"

menukey_role_t menukey_role(bool boot, bool flipped)
{
    return boot != flipped ? MENUKEY_TOP : MENUKEY_BOTTOM;
}

bool menukey_is_menus(menukey_role_t role, bool shown, bool closing)
{
    return shown || (closing && role == MENUKEY_BOTTOM);
}

menukey_action_t menukey_action(menukey_role_t role, const menukey_ctx_t *c)
{
    if (!c->lit || role == MENUKEY_TOP) {
        return MENUKEY_NOTHING;
    }
    switch (c->layer) {
    case MENUKEY_LAYER_UPDATE:
        return c->update_asking ? MENUKEY_NOT_NOW : MENUKEY_NOTHING; /* not once restarting, or on its way out */
    case MENUKEY_LAYER_SETUP:
        return c->setup_back ? MENUKEY_SETUP_BACK : MENUKEY_NOTHING;
    case MENUKEY_LAYER_SCREEN:
        return MENUKEY_BACK;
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
    case MENUKEY_NOT_NOW: return "Not now";
    case MENUKEY_SETUP_BACK: return "setup Back";
    case MENUKEY_NOTHING:
    default: return "nothing";
    }
}
