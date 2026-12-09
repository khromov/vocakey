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
