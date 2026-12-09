#include "core/sm.h"
#include "test_util.h"

static sm_guards_t all_ready(void)
{
    sm_guards_t g = {
        .provisioned = true, .wifi_up = true, .usb_mounted = true,
        .clip_usable = true, .has_pending = true, .wifi_retries = 0,
    };
    return g;
}

/* Addressable form, for the one-liner call sites below. */
static const sm_guards_t *ready(void)
{
    static sm_guards_t g;
    g = all_ready();
    return &g;
}

TEST_MAIN("sm", {
    sm_guards_t g;
    sm_out_t o;

    /* --- boot path --- */
    g = all_ready();
    o = sm_step(ST_BOOT, EV_NONE, &g);
    CHECK_EQ_INT(o.next, ST_PMIC_INIT);
    CHECK(o.actions & ACT_PMIC_INIT);

    o = sm_step(ST_PMIC_INIT, EV_PMIC_OK, &g);
    CHECK_EQ_INT(o.next, ST_WIFI_CONNECTING);
    CHECK(o.actions & ACT_WIFI_START);

    o = sm_step(ST_PMIC_INIT, EV_PMIC_FAIL, &g);
    CHECK_EQ_INT(o.next, ST_ERROR);

    /* --- provisioning --- */
    /* A device with no stored SSID opens the portal instead of failing to
     * associate five times against a network it was never told about. */
    g = all_ready();
    g.provisioned = false;
    o = sm_step(ST_PMIC_INIT, EV_PMIC_OK, &g);
    CHECK_EQ_INT(o.next, ST_PROVISIONING);
    CHECK(o.actions & ACT_PROV_START);
    CHECK(!(o.actions & ACT_WIFI_START));

    /* Saving credentials switches AP->STA in place -- no reboot, because this
     * board powers off on a software reset. The portal is torn down and the
     * radio associates with the new config. */
    o = sm_step(ST_PROVISIONING, EV_PROVISIONED, &g);
    CHECK_EQ_INT(o.next, ST_WIFI_CONNECTING);
    CHECK(o.actions & ACT_PROV_STOP);
    CHECK(o.actions & ACT_WIFI_START);

    /* The Back button out of setup takes the same in-place path. */
    o = sm_step(ST_PROVISIONING, EV_SETUP_EXIT, &g);
    CHECK_EQ_INT(o.next, ST_WIFI_CONNECTING);
    CHECK(o.actions & ACT_PROV_STOP);
    CHECK(o.actions & ACT_WIFI_START);

    /* The portal is reachable from every state a stuck user can be in. */
    g = all_ready();
    o = sm_step(ST_IDLE_READY, EV_ENTER_SETUP, &g);
    CHECK_EQ_INT(o.next, ST_PROVISIONING);
    CHECK(o.actions & ACT_PROV_START);
    o = sm_step(ST_NOT_READY, EV_ENTER_SETUP, &g);
    CHECK_EQ_INT(o.next, ST_PROVISIONING);
    o = sm_step(ST_ERROR, EV_ENTER_SETUP, &g);
    CHECK_EQ_INT(o.next, ST_PROVISIONING);
    /* Above all, from a wrong password: without this the user waits out the
     * retry ladder every single boot. */
    o = sm_step(ST_WIFI_CONNECTING, EV_ENTER_SETUP, &g);
    CHECK_EQ_INT(o.next, ST_PROVISIONING);
    CHECK(o.actions & ACT_PROV_START);

    /* Setup wins over retry when both could fire on the error screen. */
    g = all_ready();
    g.wifi_up = false;
    o = sm_step(ST_ERROR, EV_ENTER_SETUP, &g);
    CHECK_EQ_INT(o.next, ST_PROVISIONING);

    /* An unprovisioned device must not auto-clear its error screen into an
     * idle state it can never satisfy. */
    g = all_ready();
    g.provisioned = false;
    o = sm_step(ST_ERROR, EV_TIMEOUT, &g);
    CHECK_EQ_INT(o.next, ST_ERROR);
    CHECK_EQ_INT(o.actions, ACT_NONE);

    /* Recording must never begin while the portal is open. */
    g = all_ready();
    o = sm_step(ST_PROVISIONING, EV_BTN_PRESS, &g);
    CHECK_EQ_INT(o.next, ST_PROVISIONING);
    CHECK(!(o.actions & ACT_REC_START));

    g = all_ready();

    /* Joined: ready at once, whatever the endpoint. Nothing waits on the
     * clock, which TLS here does not read (certificate dates are ignored). */
    o = sm_step(ST_WIFI_CONNECTING, EV_WIFI_UP, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    o = sm_step(ST_IDLE_READY, EV_BTN_PRESS, &g);
    CHECK_EQ_INT(o.next, ST_RECORDING);

    /* Wi-Fi retries back off, then give up. A failed association arrives as
     * EV_WIFI_DOWN, not EV_TIMEOUT, so both must drive the ladder — otherwise
     * the device sits in WIFI_CONNECTING forever with a wrong password. */
    for (int i = 0; i < 2; i++) {
        const app_event_t drop = i == 0 ? EV_TIMEOUT : EV_WIFI_DOWN;
        g.wifi_retries = 0;
        o = sm_step(ST_WIFI_CONNECTING, drop, &g);
        CHECK_EQ_INT(o.next, ST_WIFI_CONNECTING);
        CHECK(o.actions & ACT_WIFI_RETRY);
        g.wifi_retries = SM_WIFI_MAX_RETRIES;
        o = sm_step(ST_WIFI_CONNECTING, drop, &g);
        CHECK_EQ_INT(o.next, ST_ERROR);
    }
    g.wifi_retries = 0;

    /* --- the happy path --- */
    g = all_ready();
    o = sm_step(ST_IDLE_READY, EV_BTN_PRESS, &g);
    CHECK_EQ_INT(o.next, ST_RECORDING);
    CHECK(o.actions & ACT_REC_START);

    o = sm_step(ST_RECORDING, EV_BTN_RELEASE, &g);
    CHECK_EQ_INT(o.next, ST_UPLOADING);
    CHECK(o.actions & ACT_REC_STOP);
    CHECK(o.actions & ACT_UPLOAD_START);

    o = sm_step(ST_UPLOADING, EV_STT_OK, &g);
    CHECK_EQ_INT(o.next, ST_TYPING);
    CHECK(o.actions & ACT_TYPE_START);

    o = sm_step(ST_TYPING, EV_TYPE_DONE, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK(o.actions & ACT_CLIP_DISCARD);

    /* --- press-lost commits, it does not discard --- */
    g = all_ready();
    o = sm_step(ST_RECORDING, EV_PRESS_LOST, &g);
    CHECK_EQ_INT(o.next, ST_UPLOADING);
    CHECK(o.actions & ACT_UPLOAD_START);
    CHECK(!(o.actions & ACT_CLIP_DISCARD));

    /* ...unless the clip is a tap or silence, in which case both release and
     * press-lost drop it and say nothing was heard. */
    g.clip_usable = false;
    o = sm_step(ST_RECORDING, EV_BTN_RELEASE, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK(o.actions & ACT_CLIP_DISCARD);
    CHECK(!(o.actions & ACT_UPLOAD_START));
    o = sm_step(ST_RECORDING, EV_PRESS_LOST, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK(o.actions & ACT_CLIP_DISCARD);

    /* --- a BOOT tap that started a recording drops it quietly; Send follows --- */
    g = all_ready();
    g.has_pending = true;
    o = sm_step(ST_RECORDING, EV_REC_CANCEL, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK(o.actions & ACT_REC_STOP);
    CHECK(o.actions & ACT_CLIP_DISCARD);
    CHECK(!(o.actions & ACT_UPLOAD_START));
    CHECK(!(o.actions & ACT_HINT_QUIET)); /* a tap is not a failed dictation */
    o = sm_step(ST_IDLE_READY, EV_SEND, &g);
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK(o.actions & ACT_SEND_KEY);
    /* The press was refused (not ready), so there is no recording to cancel. */
    o = sm_step(ST_IDLE_READY, EV_REC_CANCEL, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    /* Too late: the clip already hit the cap and is uploading. Leave it be. */
    o = sm_step(ST_UPLOADING, EV_REC_CANCEL, &g);
    CHECK_EQ_INT(o.next, ST_UPLOADING);
    CHECK_EQ_INT(o.actions, ACT_NONE);

    /* --- a BOOT press that may be a tap for Send records if it can, and is silent if it cannot --- */
    g = all_ready();
    g.has_pending = true;
    o = sm_step(ST_IDLE_READY, EV_BTN_PRESS_QUIET, &g);
    CHECK_EQ_INT(o.next, ST_RECORDING);
    CHECK(o.actions & ACT_REC_START);
    /* Wi-Fi went while the last dictation was typing: no recording, and no hint, since the tap's Send still works. */
    g.wifi_up = false;
    o = sm_step(ST_IDLE_READY, EV_BTN_PRESS_QUIET, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    o = sm_step(ST_IDLE_READY, EV_REC_CANCEL, &g);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    o = sm_step(ST_IDLE_READY, EV_SEND, &g);
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK(o.actions & ACT_SEND_KEY);
    /* Held past a tap, BOOT posts the plain press: now the hint is wanted. */
    o = sm_step(ST_IDLE_READY, EV_BTN_PRESS, &g);
    CHECK(o.actions & ACT_HINT_NOT_READY);
    /* Anywhere but idle it does nothing. */
    g = all_ready();
    o = sm_step(ST_UPLOADING, EV_BTN_PRESS_QUIET, &g);
    CHECK_EQ_INT(o.next, ST_UPLOADING);
    CHECK_EQ_INT(o.actions, ACT_NONE);

    /* --- an endpoint or key the device cannot read (core/cfgread.h): nothing is recorded, so nothing goes out --- */
    g = all_ready();
    g.upload_refused = true;
    /* A press: the error tone and why, from idle and from the error screen, and no recording */
    o = sm_step(ST_IDLE_READY, EV_BTN_PRESS, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_HINT_NOT_READY);
    o = sm_step(ST_ERROR, EV_BTN_PRESS, &g);
    CHECK_EQ_INT(o.next, ST_ERROR);
    CHECK_EQ_INT(o.actions, ACT_HINT_NOT_READY);
    /* The press that may be a tap for Send: silent, and the Send still goes */
    o = sm_step(ST_IDLE_READY, EV_BTN_PRESS_QUIET, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    o = sm_step(ST_IDLE_READY, EV_SEND, &g);
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK(o.actions & ACT_SEND_KEY);
    o = sm_step(ST_IDLE_READY, EV_UNDO, &g);
    CHECK(o.actions & ACT_UNDO);
    /* A phrase needs no upload */
    o = sm_step(ST_IDLE_READY, EV_PHRASE, &g);
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK(o.actions & ACT_PHRASE);
    /* The network and the computer coming back still make the device ready: it is a press that is refused */
    o = sm_step(ST_NOT_READY, EV_WIFI_UP, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    /* A save applies as it always does; with the endpoint set again, a press records */
    o = sm_step(ST_IDLE_READY, EV_SETTINGS_CHANGED, &g);
    CHECK(o.actions & ACT_CONFIG_RELOAD);
    g.upload_refused = false;
    o = sm_step(ST_IDLE_READY, EV_BTN_PRESS, &g);
    CHECK_EQ_INT(o.next, ST_RECORDING);
    CHECK(o.actions & ACT_REC_START);

    /* --- max duration uploads immediately and swallows the late release --- */
    g = all_ready();
    o = sm_step(ST_RECORDING, EV_REC_MAX, &g);
    CHECK_EQ_INT(o.next, ST_UPLOADING);
    CHECK(o.actions & ACT_UPLOAD_START);
    /* The finger is still down. Its eventual release must not disturb the
     * in-flight upload. */
    o = sm_step(ST_UPLOADING, EV_BTN_RELEASE, &g);
    CHECK_EQ_INT(o.next, ST_UPLOADING);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    o = sm_step(ST_UPLOADING, EV_PRESS_LOST, &g);
    CHECK_EQ_INT(o.next, ST_UPLOADING);
    CHECK_EQ_INT(o.actions, ACT_NONE);

    /* --- readiness gating --- */
    g = all_ready();
    g.usb_mounted = false;
    o = sm_step(ST_IDLE_READY, EV_BTN_PRESS, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK(o.actions & ACT_HINT_NOT_READY);
    CHECK(!(o.actions & ACT_REC_START));

    o = sm_step(ST_IDLE_READY, EV_USB_UNMOUNT, ready());
    CHECK_EQ_INT(o.next, ST_NOT_READY);
    o = sm_step(ST_IDLE_READY, EV_WIFI_DOWN, ready());
    CHECK_EQ_INT(o.next, ST_NOT_READY);

    /* Recovering one precondition is not enough; the guard checks the rest. */
    g = all_ready();
    g.wifi_up = false;
    o = sm_step(ST_NOT_READY, EV_USB_MOUNT, &g);
    CHECK_EQ_INT(o.next, ST_NOT_READY);
    g = all_ready();
    o = sm_step(ST_NOT_READY, EV_USB_MOUNT, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    /* Wi-Fi back after a drop is ready again, for every endpoint. When an
     * HTTPS endpoint needed the clock synced first, this stayed NOT_READY
     * until a power cycle. */
    o = sm_step(ST_NOT_READY, EV_WIFI_UP, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    g.usb_mounted = false;
    o = sm_step(ST_NOT_READY, EV_WIFI_UP, &g);
    CHECK_EQ_INT(o.next, ST_NOT_READY);

    /* --- a network lost while idle is tried again --- */
    /* The radio does not rejoin by itself after a drop: each EV_RETRY that
     * app_sm.c posts while Wi-Fi is down is one more attempt, from idle (an
     * error cleared itself, or typing ended, with the network gone) as from
     * not-ready (the drop itself). */
    g = all_ready();
    g.wifi_up = false;
    {
        const app_state_t idle[] = {ST_IDLE_READY, ST_NOT_READY};
        for (size_t i = 0; i < sizeof(idle) / sizeof(idle[0]); i++) {
            o = sm_step(idle[i], EV_RETRY, &g);
            CHECK_EQ_INT(o.next, idle[i]);
            CHECK_EQ_INT(o.actions, ACT_WIFI_RETRY);
        }
    }
    /* A failed attempt reports as one more drop, and changes nothing. */
    o = sm_step(ST_NOT_READY, EV_WIFI_DOWN, &g);
    CHECK_EQ_INT(o.next, ST_NOT_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    /* Connected already, or nothing to connect to: nothing to try. */
    g = all_ready();
    o = sm_step(ST_NOT_READY, EV_RETRY, &g);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    o = sm_step(ST_IDLE_READY, EV_RETRY, &g);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    g.wifi_up = false;
    g.provisioned = false;
    o = sm_step(ST_NOT_READY, EV_RETRY, &g);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    /* Nor while a dictation is under way. */
    g = all_ready();
    g.wifi_up = false;
    o = sm_step(ST_RECORDING, EV_RETRY, &g);
    CHECK_EQ_INT(o.next, ST_RECORDING);
    CHECK_EQ_INT(o.actions, ACT_NONE);

    /* --- losing things mid-flight --- */
    g = all_ready();
    o = sm_step(ST_RECORDING, EV_WIFI_DOWN, &g);
    CHECK_EQ_INT(o.next, ST_NOT_READY);
    CHECK(o.actions & ACT_REC_STOP);
    CHECK(o.actions & ACT_CLIP_DISCARD);

    o = sm_step(ST_UPLOADING, EV_WIFI_DOWN, &g);
    CHECK_EQ_INT(o.next, ST_ERROR);
    CHECK(o.actions & ACT_UPLOAD_ABORT);

    o = sm_step(ST_TYPING, EV_USB_UNMOUNT, &g);
    CHECK_EQ_INT(o.next, ST_ERROR);
    CHECK(o.actions & ACT_TYPE_ABORT);

    /* Silence returns to idle quietly rather than raising an error. */
    o = sm_step(ST_UPLOADING, EV_STT_EMPTY, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK(o.actions & ACT_CLIP_DISCARD);
    CHECK(!(o.actions & ACT_SHOW_ERROR));

    o = sm_step(ST_UPLOADING, EV_STT_FAIL, &g);
    CHECK_EQ_INT(o.next, ST_ERROR);

    /* --- error recovery --- */
    g = all_ready();
    o = sm_step(ST_ERROR, EV_RETRY, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    g.wifi_up = false;
    o = sm_step(ST_ERROR, EV_RETRY, &g);
    CHECK_EQ_INT(o.next, ST_WIFI_CONNECTING);
    o = sm_step(ST_ERROR, EV_TIMEOUT, ready());
    CHECK_EQ_INT(o.next, ST_IDLE_READY);

    /* --- settings saved from the LAN --- */
    /* Typing/transcription settings apply in place, in every quiet state. */
    {
        const app_state_t quiet[] = {ST_IDLE_READY, ST_NOT_READY, ST_ERROR,
                                     ST_WIFI_CONNECTING};
        for (size_t i = 0; i < sizeof(quiet) / sizeof(quiet[0]); i++) {
            CHECK(sm_is_quiet(quiet[i]));
            o = sm_step(quiet[i], EV_SETTINGS_CHANGED, ready());
            CHECK_EQ_INT(o.next, quiet[i]);
            CHECK_EQ_INT(o.actions, ACT_CONFIG_RELOAD);
            /* A new network rejoins from scratch. */
            o = sm_step(quiet[i], EV_NET_CHANGED, ready());
            CHECK_EQ_INT(o.next, ST_WIFI_CONNECTING);
            CHECK_EQ_INT(o.actions, ACT_CONFIG_RELOAD | ACT_WIFI_RESTART);
        }
        /* Never mid-dictation: app_sm.c defers them, and the machine itself
         * ignores them in busy states and in setup (which has its own save). */
        const app_state_t busy[] = {ST_RECORDING, ST_UPLOADING, ST_TYPING, ST_SENDING,
                                    ST_PROVISIONING};
        for (size_t i = 0; i < sizeof(busy) / sizeof(busy[0]); i++) {
            CHECK(!sm_is_quiet(busy[i]));
            o = sm_step(busy[i], EV_SETTINGS_CHANGED, ready());
            CHECK_EQ_INT(o.next, busy[i]);
            CHECK_EQ_INT(o.actions, ACT_NONE);
            o = sm_step(busy[i], EV_NET_CHANGED, ready());
            CHECK_EQ_INT(o.next, busy[i]);
            CHECK_EQ_INT(o.actions, ACT_NONE);
        }
    }

    /* A press on the error screen tries again rather than being swallowed
     * until the error clears itself. */
    o = sm_step(ST_ERROR, EV_BTN_PRESS, ready());
    CHECK_EQ_INT(o.next, ST_RECORDING);
    CHECK(o.actions & ACT_REC_START);
    CHECK(!(o.actions & ACT_CLIP_DISCARD)); /* would run after REC_START and wipe it */
    g = all_ready();
    g.wifi_up = false;
    o = sm_step(ST_ERROR, EV_BTN_PRESS, &g);
    CHECK_EQ_INT(o.next, ST_ERROR);
    CHECK(o.actions & ACT_HINT_NOT_READY);
    CHECK(!(o.actions & ACT_REC_START));
    /* The release that follows a refused press is ignored. */
    o = sm_step(ST_ERROR, EV_BTN_RELEASE, &g);
    CHECK_EQ_INT(o.next, ST_ERROR);
    CHECK_EQ_INT(o.actions, ACT_NONE);

    /* --- Send and Undo act on a just-typed dictation --- */
    /* A finished transcript leaves something pending; Send fires the chord and
     * parks in ST_SENDING until the typing task reports back. */
    g = all_ready();
    o = sm_step(ST_IDLE_READY, EV_SEND, &g);
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK(o.actions & ACT_SEND_KEY);
    CHECK(!(o.actions & ACT_UNDO));

    o = sm_step(ST_IDLE_READY, EV_UNDO, &g);
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK(o.actions & ACT_UNDO);
    CHECK(!(o.actions & ACT_SEND_KEY));

    /* Nothing pending: the buttons are dimmed, and a stray tap is inert. */
    g.has_pending = false;
    o = sm_step(ST_IDLE_READY, EV_SEND, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    o = sm_step(ST_IDLE_READY, EV_UNDO, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);

    /* No host to type into: refuse rather than fire into nothing. */
    g = all_ready();
    g.usb_mounted = false;
    o = sm_step(ST_IDLE_READY, EV_SEND, &g);
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);

    /* The chord (or the backspaces) finishing lands back on idle with no clip
     * to discard; a host yanked mid-send is an error, same as typing. */
    o = sm_step(ST_SENDING, EV_TYPE_DONE, ready());
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    o = sm_step(ST_SENDING, EV_TYPE_ABORT, ready());
    CHECK_EQ_INT(o.next, ST_ERROR);
    o = sm_step(ST_SENDING, EV_USB_UNMOUNT, ready());
    CHECK_EQ_INT(o.next, ST_ERROR);
    CHECK(o.actions & ACT_TYPE_ABORT);

    /* --- a phrase from the Phrases screen: typed, then the Send chord --- */
    /* It goes out like a Send, through ST_SENDING, and needs no dictation
     * waiting: it is its own text. */
    g = all_ready();
    g.has_pending = false;
    o = sm_step(ST_IDLE_READY, EV_PHRASE, &g);
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK_EQ_INT(o.actions, ACT_PHRASE);
    /* Nor the network: without Wi-Fi it still has somewhere to type. */
    g.wifi_up = false;
    o = sm_step(ST_IDLE_READY, EV_PHRASE, &g);
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK_EQ_INT(o.actions, ACT_PHRASE);
    o = sm_step(ST_NOT_READY, EV_PHRASE, &g);
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK_EQ_INT(o.actions, ACT_PHRASE);
    /* From the error screen, as a press records from it. */
    o = sm_step(ST_ERROR, EV_PHRASE, ready());
    CHECK_EQ_INT(o.next, ST_SENDING);
    CHECK_EQ_INT(o.actions, ACT_PHRASE);
    /* Typed, it lands where a Send does, with nothing on Undo's stack (that is
     * app_sm.c's, and it pushes only after ST_TYPING). */
    o = sm_step(ST_SENDING, EV_TYPE_DONE, ready());
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    /* No computer: the error tone and why, and the state stays. */
    {
        const app_state_t from[] = {ST_IDLE_READY, ST_NOT_READY, ST_ERROR};
        for (size_t i = 0; i < sizeof(from) / sizeof(from[0]); i++) {
            g = all_ready();
            g.usb_mounted = false;
            o = sm_step(from[i], EV_PHRASE, &g);
            CHECK_EQ_INT(o.next, from[i]);
            CHECK_EQ_INT(o.actions, ACT_HINT_NOT_READY);
        }
    }
    /* An unprovisioned device's error screen keeps it (the error does not
     * clear itself into an idle with no network to join). */
    g = all_ready();
    g.provisioned = false;
    o = sm_step(ST_ERROR, EV_PHRASE, &g);
    CHECK_EQ_INT(o.next, ST_ERROR);
    CHECK_EQ_INT(o.actions, ACT_NONE);
    /* Anything in flight, or no idle yet: ignored. The screen offers a phrase
     * only in the three states above. */
    {
        const app_state_t busy[] = {ST_PMIC_INIT, ST_PROVISIONING, ST_WIFI_CONNECTING, ST_RECORDING,
                                    ST_UPLOADING, ST_TYPING,       ST_SENDING};
        for (size_t i = 0; i < sizeof(busy) / sizeof(busy[0]); i++) {
            o = sm_step(busy[i], EV_PHRASE, ready());
            CHECK_EQ_INT(o.next, busy[i]);
            CHECK_EQ_INT(o.actions, ACT_NONE);
        }
    }

    /* --- total function: no (state, event) pair may crash or wander --- */
    g = all_ready();
    for (int s = 0; s < ST_COUNT; s++) {
        for (int e = 0; e < EV_COUNT; e++) {
            o = sm_step((app_state_t)s, (app_event_t)e, &g);
            CHECK(o.next >= 0 && o.next < ST_COUNT);
        }
    }
    /* Same sweep with every guard false, which is where a missing guard check
     * would let us record without Wi-Fi. */
    sm_guards_t none = {0};
    for (int s = 0; s < ST_COUNT; s++) {
        for (int e = 0; e < EV_COUNT; e++) {
            o = sm_step((app_state_t)s, (app_event_t)e, &none);
            CHECK(o.next >= 0 && o.next < ST_COUNT);
            if ((app_state_t)s == ST_IDLE_READY) {
                CHECK(!(o.actions & ACT_REC_START));
            }
            /* No computer, no keystrokes: not a phrase either. */
            CHECK(!(o.actions & ACT_PHRASE));
            /* The portal must never start a recording or an upload, in any
             * state it can be entered from, under any guard combination. */
            if ((app_state_t)s == ST_PROVISIONING) {
                CHECK(!(o.actions & (ACT_REC_START | ACT_UPLOAD_START | ACT_TYPE_START)));
            }
        }
    }

    /* Unhandled pairs are inert, not silent state changes. */
    o = sm_step(ST_IDLE_READY, EV_TYPE_DONE, ready());
    CHECK_EQ_INT(o.next, ST_IDLE_READY);
    CHECK_EQ_INT(o.actions, ACT_NONE);

    CHECK_EQ_STR(sm_state_name(ST_RECORDING), "RECORDING");

    /* Every event and state must have a name. A log line reading "--10-->"
     * costs a trip to the header; "--REC_MAX-->" says a duration cap fired
     * rather than a finger lifting. */
    for (int e = 0; e < EV_COUNT; e++) {
        const char *n = sm_event_name((app_event_t)e);
        CHECK(n != NULL);
        CHECK(n[0] != '\0');
        CHECK_EQ_STR(n, n[0] == '?' ? "unnamed event" : n); /* '?' means forgotten */
    }
    for (int s = 0; s < ST_COUNT; s++) {
        const char *n = sm_state_name((app_state_t)s);
        CHECK(n != NULL);
        CHECK(n[0] != '?');
    }
})
