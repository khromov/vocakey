#include "core/sleepgate.h"

sleepgate_t sleepgate(const sleepgate_in_t *in)
{
    if (!in->saver) {
        return SLEEPGATE_OFF;
    }
    if (!in->dark) {
        return SLEEPGATE_LIT;
    }
    if (!in->usb_ignored) {
        if (in->usb_host) {
            return SLEEPGATE_USB_HOST;
        }
        if ((in->usb_power && in->usb_power_ms < SLEEPGATE_USB_SETTLE_MS) ||
            in->usb_bus_ms < SLEEPGATE_USB_SETTLE_MS) {
            return SLEEPGATE_USB_NEW;
        }
    }
    return in->held ? SLEEPGATE_HELD : SLEEPGATE_SLEEP;
}

bool sleepgate_quiet(const sleepgate_in_t *in)
{
    const sleepgate_t why = sleepgate(in);
    return why == SLEEPGATE_SLEEP || why == SLEEPGATE_HELD;
}

bool sleepgate_bus(sleepgate_bus_t sign, bool *reset_spent)
{
    if (sign != SLEEPGATE_BUS_RESET) {
        *reset_spent = false;
        return true;
    }
    if (*reset_spent) {
        return false;
    }
    *reset_spent = true;
    return true;
}

void sleepgate_host_configured(sleepgate_host_t *h, bool configured)
{
    h->host = configured;
    if (configured) {
        h->absent = 0; /* the looks before it were not at this computer's cable */
    }
}

void sleepgate_host_power(sleepgate_host_t *h, bool present)
{
    if (present) {
        h->absent = 0;
    } else if (h->absent < SLEEPGATE_UNPLUG_LOOKS && ++h->absent == SLEEPGATE_UNPLUG_LOOKS) {
        h->host = false; /* unplugged: once, as the count gets there, not at every look after */
    }
}

sleepgate_wifi_t sleepgate_wifi(bool upload, bool quiet, bool page, unsigned listen)
{
    if (upload) {
        return SLEEPGATE_WIFI_AWAKE;
    }
    return quiet && !page && listen >= 2 ? SLEEPGATE_WIFI_LISTEN : SLEEPGATE_WIFI_DTIM;
}

sleepgate_wifi_act_t sleepgate_wifi_act(const sleepgate_wifi_rec_t *r, sleepgate_wifi_t want, bool again,
                                        bool waited)
{
    if (r->pending) {
        return waited || want != r->tried ? SLEEPGATE_WIFI_RETELL : SLEEPGATE_WIFI_KEEP;
    }
    if (again) {
        return SLEEPGATE_WIFI_RETELL;
    }
    return want != r->told ? SLEEPGATE_WIFI_TELL : SLEEPGATE_WIFI_KEEP;
}

uint32_t sleepgate_wifi_told(sleepgate_wifi_rec_t *r, sleepgate_wifi_t want, bool ok)
{
    if (ok) {
        r->told    = want;
        r->pending = false;
        r->fails   = 0;
        return 0;
    }
    if (!r->pending || r->tried != want) {
        r->fails = 0;
    }
    r->pending = true;
    r->tried   = want;
    const uint32_t wait = 1000u << r->fails;
    if (r->fails < 5) {
        r->fails++;
    }
    return wait;
}

const char *sleepgate_name(sleepgate_t why)
{
    switch (why) {
    case SLEEPGATE_SLEEP: return "may sleep";
    case SLEEPGATE_OFF: return "Battery saver is off";
    case SLEEPGATE_LIT: return "the screen is lit";
    case SLEEPGATE_USB_HOST: return "a computer on USB";
    case SLEEPGATE_USB_NEW: return "a computer may be enumerating";
    case SLEEPGATE_HELD: return "a button";
    default: return "?";
    }
}
