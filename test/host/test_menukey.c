#include "core/menukey.h"
#include "test_util.h"

static menukey_ctx_t ctx(menukey_layer_t layer)
{
    menukey_ctx_t c = {.layer = layer, .lit = true};
    return c;
}

static menukey_action_t top(const menukey_ctx_t *c)
{
    return menukey_action(MENUKEY_TOP, c);
}

static menukey_action_t bottom(const menukey_ctx_t *c)
{
    return menukey_action(MENUKEY_BOTTOM, c);
}

TEST_MAIN("menukey", {
    /* --- which one is on top: BOOT upright, PWR upside down --- */
    CHECK_EQ_INT(menukey_role(true, false), MENUKEY_TOP);
    CHECK_EQ_INT(menukey_role(false, false), MENUKEY_BOTTOM);
    CHECK_EQ_INT(menukey_role(true, true), MENUKEY_BOTTOM);
    CHECK_EQ_INT(menukey_role(false, true), MENUKEY_TOP);

    /* --- a screen over the main one: top for its one control, bottom back --- */
    {
        menukey_ctx_t c = ctx(MENUKEY_LAYER_SCREEN);
        CHECK_EQ_INT(top(&c), MENUKEY_PRIMARY);
        CHECK_EQ_INT(bottom(&c), MENUKEY_BACK);
        /* The question's and the setup screen's flags are not this layer's */
        c.update_asking = c.update_armed = c.setup_back = true;
        CHECK_EQ_INT(top(&c), MENUKEY_PRIMARY);
        CHECK_EQ_INT(bottom(&c), MENUKEY_BACK);
    }

    /* --- the main screen and the power-off countdown: nothing --- */
    {
        menukey_ctx_t c = ctx(MENUKEY_LAYER_MAIN);
        CHECK_EQ_INT(top(&c), MENUKEY_NOTHING);
        CHECK_EQ_INT(bottom(&c), MENUKEY_NOTHING);
        c = ctx(MENUKEY_LAYER_COUNTDOWN);
        c.update_asking = c.update_armed = c.setup_back = true;
        CHECK_EQ_INT(top(&c), MENUKEY_NOTHING);
        CHECK_EQ_INT(bottom(&c), MENUKEY_NOTHING);
    }

    /* --- the question: Restart once armed, Not now at once; nothing once answered --- */
    {
        menukey_ctx_t c = ctx(MENUKEY_LAYER_UPDATE);
        c.update_asking = true;
        CHECK_EQ_INT(top(&c), MENUKEY_NOTHING); /* not armed yet: a press already on its way is not a yes */
        CHECK_EQ_INT(bottom(&c), MENUKEY_NOT_NOW);
        c.update_armed = true;
        CHECK_EQ_INT(top(&c), MENUKEY_RESTART);
        CHECK_EQ_INT(bottom(&c), MENUKEY_NOT_NOW);
        c.update_asking = false; /* restarting, or fading out after an answer */
        CHECK_EQ_INT(top(&c), MENUKEY_NOTHING);
        CHECK_EQ_INT(bottom(&c), MENUKEY_NOTHING);
        /* Whatever the setup screen under it offers */
        c.setup_back = true;
        CHECK_EQ_INT(bottom(&c), MENUKEY_NOTHING);
    }

    /* --- the setup screen: bottom is Back where Back is offered; top nothing --- */
    {
        menukey_ctx_t c = ctx(MENUKEY_LAYER_SETUP);
        CHECK_EQ_INT(top(&c), MENUKEY_NOTHING);
        CHECK_EQ_INT(bottom(&c), MENUKEY_NOTHING); /* a first setup: nowhere to go back to */
        c.setup_back = true;
        CHECK_EQ_INT(top(&c), MENUKEY_NOTHING);
        CHECK_EQ_INT(bottom(&c), MENUKEY_SETUP_BACK);
    }

    /* --- dimmed or dark: a press only lights the screen, on every layer --- */
    {
        for (int l = MENUKEY_LAYER_COUNTDOWN; l <= MENUKEY_LAYER_MAIN; l++) {
            menukey_ctx_t c = ctx((menukey_layer_t)l);
            c.lit = false;
            c.update_asking = c.update_armed = c.setup_back = true;
            CHECK_EQ_INT(top(&c), MENUKEY_NOTHING);
            CHECK_EQ_INT(bottom(&c), MENUKEY_NOTHING);
        }
    }

    /* --- the names, for the log --- */
    CHECK_EQ_STR(menukey_action_name(MENUKEY_BACK), "back");
    CHECK_EQ_STR(menukey_action_name(MENUKEY_NOTHING), "nothing");
    CHECK_EQ_STR(menukey_action_name((menukey_action_t)99), "nothing");
})
