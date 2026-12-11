#include "core/sm.h"

static sm_out_t out(app_state_t next, uint32_t actions)
{
    sm_out_t o = {.next = next, .actions = actions};
    return o;
}

static bool ready_to_record(const sm_guards_t *g)
{
    return g->wifi_up && g->usb_mounted;
}

/* A press records only when what it records can go somewhere: idle stays
 * idle without it (Send, Undo and the phrases need no upload), but the press
 * gets the error tone and why, as a missing network does. */
static bool can_record(const sm_guards_t *g)
{
    return ready_to_record(g) && !g->upload_refused;
}

/* A phrase, from a state with nothing in flight. It is typed and sent like a
 * dictation and a Send in one go, through ST_SENDING (whose return to idle
 * puts nothing on Undo's stack: the Send chord at its end has submitted it),
 * and it needs only somewhere to type: no Wi-Fi, no dictation waiting. With
 * no computer, the error tone and why, as a press gets. */
static sm_out_t phrase(app_state_t state, const sm_guards_t *g)
{
    return g->usb_mounted ? out(ST_SENDING, ACT_PHRASE) : out(state, ACT_HINT_NOT_READY);
}

/* States with nothing in flight: no clip, no upload, no keystrokes. Settings
 * saved from the LAN apply only here; app_sm.c holds them back until then, so a
 * new endpoint or layout never lands halfway through a dictation. */
bool sm_is_quiet(app_state_t state)
{
    return state == ST_IDLE_READY || state == ST_NOT_READY || state == ST_ERROR ||
           state == ST_WIFI_CONNECTING;
}

sm_out_t sm_step(app_state_t state, app_event_t event, const sm_guards_t *g)
{
    const sm_out_t ignore = out(state, ACT_NONE);

    if (sm_is_quiet(state)) {
        /* A new network means rejoining from scratch, so back to connecting --
         * whose retry ladder also covers a mistyped password. Anything else is
         * applied in place. */
        if (event == EV_NET_CHANGED) {
            return out(ST_WIFI_CONNECTING, ACT_CONFIG_RELOAD | ACT_WIFI_RESTART);
        }
        if (event == EV_SETTINGS_CHANGED) return out(state, ACT_CONFIG_RELOAD);
    }

    switch (state) {

    case ST_BOOT:
        /* Any event other than a deliberate start is noise this early. */
        return out(ST_PMIC_INIT, ACT_PMIC_INIT);

    case ST_PMIC_INIT:
        if (event == EV_PMIC_OK) {
            /* A device with no stored SSID has nothing to connect to. Go
             * straight to the portal rather than failing five times first. */
            return g->provisioned ? out(ST_WIFI_CONNECTING, ACT_WIFI_START)
                                  : out(ST_PROVISIONING, ACT_PROV_START);
        }
        if (event == EV_PMIC_FAIL) return out(ST_ERROR, ACT_SHOW_ERROR);
        return ignore;

    case ST_PROVISIONING:
        /* Credentials land in NVS, then we switch the radio from AP back to STA
         * in place -- tear down the portal and associate. We do NOT reboot: on
         * this AXP2101 board esp_restart() cuts the rails and the device powers
         * off (needs a manual power-on) instead of restarting. ACT_PROV_STOP
         * stops the portal and reloads the just-saved config; ACT_WIFI_START
         * connects with it. */
        if (event == EV_PROVISIONED) return out(ST_WIFI_CONNECTING, ACT_PROV_STOP | ACT_WIFI_START);
        /* The Back button, shown only when we entered setup already provisioned:
         * same path, restoring the STA the AP displaced. */
        if (event == EV_SETUP_EXIT) return out(ST_WIFI_CONNECTING, ACT_PROV_STOP | ACT_WIFI_START);
        return ignore;

    case ST_WIFI_CONNECTING:
        /* Straight to idle: nothing waits on the clock. TLS here ignores
         * certificate dates (CONFIG_MBEDTLS_HAVE_TIME_DATE is off), so a
         * clock still at 1970 does not stop HTTPS, and the device never
         * syncs one. */
        if (event == EV_WIFI_UP) return out(ST_IDLE_READY, ACT_NONE);
        /* The escape hatch for a wrong password: the user can reopen the
         * portal without waiting for the retry ladder to run out. */
        if (event == EV_ENTER_SETUP) return out(ST_PROVISIONING, ACT_PROV_START);
        /* A failed association surfaces as a disconnect, not a timeout, so
         * both must drive the retry ladder or we sit here forever. */
        if (event == EV_TIMEOUT || event == EV_WIFI_DOWN) {
            return g->wifi_retries < SM_WIFI_MAX_RETRIES
                       ? out(ST_WIFI_CONNECTING, ACT_WIFI_RETRY)
                       : out(ST_ERROR, ACT_SHOW_ERROR);
        }
        return ignore;

    case ST_IDLE_READY:
        if (event == EV_BTN_PRESS) {
            return can_record(g) ? out(ST_RECORDING, ACT_REC_START)
                                 : out(ST_IDLE_READY, ACT_HINT_NOT_READY);
        }
        if (event == EV_BTN_PRESS_QUIET) {
            return can_record(g) ? out(ST_RECORDING, ACT_REC_START) : ignore;
        }
        /* Send and Undo act on the dictation that was just typed. Both need a
         * host still listening and something pending; with neither, the buttons
         * are dimmed on screen, and a stray event here is simply ignored. */
        if (event == EV_SEND) {
            return (g->has_pending && g->usb_mounted) ? out(ST_SENDING, ACT_SEND_KEY) : ignore;
        }
        if (event == EV_UNDO) {
            return (g->has_pending && g->usb_mounted) ? out(ST_SENDING, ACT_UNDO) : ignore;
        }
        if (event == EV_PHRASE) return phrase(state, g);
        if (event == EV_ENTER_SETUP) return out(ST_PROVISIONING, ACT_PROV_START);
        if (event == EV_WIFI_DOWN || event == EV_USB_UNMOUNT) {
            return out(ST_NOT_READY, ACT_NONE);
        }
        /* Idle with no network: after a drop the radio does not rejoin by
         * itself, and connecting's own retries ran out long ago or never
         * ran. app_sm.c posts EV_RETRY, less and less often, while this
         * lasts, and each is one more attempt. (Typing, an upload lost
         * halfway, or an error cleared by itself can all end here.) */
        if (event == EV_RETRY) {
            return (!g->wifi_up && g->provisioned) ? out(ST_IDLE_READY, ACT_WIFI_RETRY) : ignore;
        }
        return ignore;

    case ST_NOT_READY:
        if (event == EV_WIFI_UP || event == EV_USB_MOUNT) {
            /* Both preconditions must hold; the guards carry the other one. */
            return ready_to_record(g) ? out(ST_IDLE_READY, ACT_NONE) : ignore;
        }
        if (event == EV_ENTER_SETUP) return out(ST_PROVISIONING, ACT_PROV_START);
        if (event == EV_BTN_PRESS) return out(ST_NOT_READY, ACT_HINT_NOT_READY);
        /* Without Wi-Fi a phrase still types: it needs nothing from the
         * network. Typed, it lands in idle like a Send, where the loss of
         * the network is still being retried (EV_RETRY). */
        if (event == EV_PHRASE) return phrase(state, g);
        /* The same as in idle: the network went, so try it again. */
        if (event == EV_RETRY) {
            return (!g->wifi_up && g->provisioned) ? out(ST_NOT_READY, ACT_WIFI_RETRY) : ignore;
        }
        return ignore;

    case ST_RECORDING:
        /* PRESS_LOST is treated exactly like a release. A finger sliding off
         * the button almost always means "I finished talking"; discarding
         * would silently eat the sentence, which is the worse failure. The
         * clip_usable guard still filters out taps and silence. */
        if (event == EV_BTN_RELEASE || event == EV_PRESS_LOST) {
            return g->clip_usable
                       ? out(ST_UPLOADING, ACT_REC_STOP | ACT_UPLOAD_START)
                       : out(ST_IDLE_READY, ACT_REC_STOP | ACT_CLIP_DISCARD | ACT_HINT_QUIET);
        }
        /* A tap after all: nothing was meant to be said, so no "too short"
         * hint either. */
        if (event == EV_REC_CANCEL) return out(ST_IDLE_READY, ACT_REC_STOP | ACT_CLIP_DISCARD);
        /* Hitting the cap uploads immediately rather than waiting for the
         * finger, so there is no "recording but not really" limbo. The later
         * release lands in ST_UPLOADING and is ignored there. */
        if (event == EV_REC_MAX) return out(ST_UPLOADING, ACT_REC_STOP | ACT_UPLOAD_START);
        if (event == EV_WIFI_DOWN || event == EV_USB_UNMOUNT) {
            return out(ST_NOT_READY, ACT_REC_STOP | ACT_CLIP_DISCARD);
        }
        return ignore;

    case ST_UPLOADING:
        if (event == EV_STT_OK)    return out(ST_TYPING, ACT_TYPE_START);
        if (event == EV_STT_EMPTY) return out(ST_IDLE_READY, ACT_CLIP_DISCARD);
        if (event == EV_STT_FAIL)  return out(ST_ERROR, ACT_SHOW_ERROR);
        if (event == EV_WIFI_DOWN || event == EV_USB_UNMOUNT) {
            return out(ST_ERROR, ACT_UPLOAD_ABORT | ACT_SHOW_ERROR);
        }
        /* The release that ended the recording, or one swallowed after
         * EV_REC_MAX. Either way the clip is already in flight. */
        if (event == EV_BTN_RELEASE || event == EV_PRESS_LOST) return ignore;
        return ignore;

    case ST_TYPING:
        if (event == EV_TYPE_DONE)  return out(ST_IDLE_READY, ACT_CLIP_DISCARD);
        if (event == EV_TYPE_ABORT) return out(ST_ERROR, ACT_SHOW_ERROR);
        if (event == EV_USB_UNMOUNT) return out(ST_ERROR, ACT_TYPE_ABORT | ACT_SHOW_ERROR);
        return ignore;

    case ST_SENDING:
        /* Send (one chord), Undo (a run of backspaces) and a phrase (its text,
         * then the chord) all go out on the typing task and report back with
         * the same TYPE_DONE / TYPE_ABORT events. There is no clip to discard,
         * so a clean finish just returns to idle. */
        if (event == EV_TYPE_DONE)  return out(ST_IDLE_READY, ACT_NONE);
        if (event == EV_TYPE_ABORT) return out(ST_ERROR, ACT_SHOW_ERROR);
        if (event == EV_USB_UNMOUNT) return out(ST_ERROR, ACT_TYPE_ABORT | ACT_SHOW_ERROR);
        return ignore;

    case ST_ERROR:
        /* Checked before EV_RETRY: a user who opens setup from the error
         * screen wants the portal, not another doomed reconnect. */
        if (event == EV_ENTER_SETUP) return out(ST_PROVISIONING, ACT_PROV_START);
        /* A press here is the user trying again. Ignoring it until the error
         * clears itself made a press right after a failure look dead -- and
         * with the screen dark (the BOOT button), indistinguishable from a
         * broken device. So record if we can; if not, say why, as idle does.
         * The new recording resets the clip, so nothing needs discarding. */
        if (event == EV_BTN_PRESS) {
            return can_record(g) ? out(ST_RECORDING, ACT_REC_START)
                                 : out(ST_ERROR, ACT_HINT_NOT_READY);
        }
        /* A phrase as well, for the same reason. Not on an unprovisioned
         * device: its error screen is where it stays (EV_TIMEOUT below), and
         * a phrase's return to idle would leave it. */
        if (event == EV_PHRASE) return g->provisioned ? phrase(state, g) : ignore;
        if (event == EV_RETRY) {
            return g->wifi_up ? out(ST_IDLE_READY, ACT_CLIP_DISCARD)
                              : out(ST_WIFI_CONNECTING, ACT_WIFI_RETRY);
        }
        /* An unprovisioned device has no idle state to fall back to; the
         * error screen would otherwise clear itself into a dead ST_IDLE_READY. */
        if (event == EV_TIMEOUT) {
            return g->provisioned ? out(ST_IDLE_READY, ACT_CLIP_DISCARD) : ignore;
        }
        return ignore;

    case ST_COUNT:
    default:
        return ignore;
    }
}

const char *sm_state_name(app_state_t state)
{
    switch (state) {
    case ST_BOOT:            return "BOOT";
    case ST_PMIC_INIT:       return "PMIC_INIT";
    case ST_PROVISIONING:    return "SETUP";
    case ST_WIFI_CONNECTING: return "WIFI_CONNECTING";
    case ST_IDLE_READY:      return "IDLE_READY";
    case ST_RECORDING:       return "RECORDING";
    case ST_UPLOADING:       return "UPLOADING";
    case ST_TYPING:          return "TYPING";
    case ST_SENDING:         return "SENDING";
    case ST_NOT_READY:       return "NOT_READY";
    case ST_ERROR:           return "ERROR";
    case ST_COUNT:
    default:                 return "?";
    }
}

const char *sm_event_name(app_event_t event)
{
    switch (event) {
    case EV_NONE:        return "NONE";
    case EV_PMIC_OK:     return "PMIC_OK";
    case EV_PMIC_FAIL:   return "PMIC_FAIL";
    case EV_WIFI_UP:     return "WIFI_UP";
    case EV_WIFI_DOWN:   return "WIFI_DOWN";
    case EV_BTN_PRESS:   return "BTN_PRESS";
    case EV_BTN_RELEASE: return "BTN_RELEASE";
    case EV_PRESS_LOST:  return "PRESS_LOST";
    case EV_SEND:        return "SEND";
    case EV_UNDO:        return "UNDO";
    case EV_REC_MAX:     return "REC_MAX";
    case EV_STT_OK:      return "STT_OK";
    case EV_STT_EMPTY:   return "STT_EMPTY";
    case EV_STT_FAIL:    return "STT_FAIL";
    case EV_TYPE_DONE:   return "TYPE_DONE";
    case EV_TYPE_ABORT:  return "TYPE_ABORT";
    case EV_USB_MOUNT:   return "USB_MOUNT";
    case EV_USB_UNMOUNT: return "USB_UNMOUNT";
    case EV_RETRY:       return "RETRY";
    case EV_TIMEOUT:     return "TIMEOUT";
    case EV_ENTER_SETUP: return "ENTER_SETUP";
    case EV_PROVISIONED: return "PROVISIONED";
    case EV_SETUP_EXIT:  return "SETUP_EXIT";
    case EV_SETTINGS_CHANGED: return "SETTINGS_CHANGED";
    case EV_NET_CHANGED: return "NET_CHANGED";
    case EV_REC_CANCEL:  return "REC_CANCEL";
    case EV_BTN_PRESS_QUIET: return "BTN_PRESS_QUIET";
    case EV_PHRASE:      return "PHRASE";
    case EV_COUNT:
    default:             return "?";
    }
}
