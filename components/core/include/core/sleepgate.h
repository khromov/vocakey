/* When the chip may sleep.
 *
 * With the screen black the board has nothing to show and nothing to listen
 * to, and ESP-IDF can put the chip into light sleep between the moments the
 * radios need it: Wi-Fi and Bluetooth stay connected, and BOOT, a touch and
 * PWR still wake everything. USB does not survive it. Asleep, the chip's USB
 * controller has no clock, a computer that talks to the keyboard gets no
 * answer, and nothing on the bus can wake the chip. So:
 *
 *   - not while the screen is lit or dimmed: dark only;
 *   - not while a computer has the keyboard on the cable, suspended or not (a
 *     computer that wakes up resumes the bus, and would find nobody);
 *   - not for the first moments after power comes onto the cable, which is
 *     when a computer enumerates what was just plugged in. A charger never
 *     does, and after that wait the cable is taken for a charger's: power on
 *     the cable alone does not keep the chip awake;
 *   - not for the same few moments after a computer let go of the keyboard
 *     with the cable still in: one that resets the bus (as it wakes up, or a
 *     KVM switching) unconfigures the keyboard and configures it again a
 *     moment later, and must find it awake for that;
 *   - not while a hardware button is down or being debounced.
 *
 * "A computer has the keyboard" is the caller's to know: it enumerated the
 * keyboard, and the cable has had power ever since (a cable pulled out leaves
 * the USB stack believing it is still configured). A bring-up build, which
 * has no USB keyboard, takes any cable with power for its console's
 * computer.
 *
 * Everything except the button is what "quiet" means (sleepgate_quiet): the
 * state in which the firmware's own polling loops slow down or wait for
 * events and the pins that wake the chip are armed. A button press ends the
 * sleep at once and the quiet only if it lights the screen.
 *
 * Pure; main/sleep_gate.c gathers the inputs and holds the lock. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* How long a computer gets to enumerate the keyboard after the cable gets
 * power (or after the start, with power already there), or after it let go of
 * it. A host waits 100 ms and then resets the port; most have the keyboard
 * configured within a second, a hub adds its own. */
#define SLEEPGATE_USB_SETTLE_MS 5000

typedef struct {
    bool dark;             /* the screen is black: the panel is asleep */
    bool held;             /* a hardware button is down, or its press not yet dealt with */
    bool usb_power;        /* power on the USB cable */
    bool usb_host;         /* a computer has the keyboard (above); means nothing without usb_power */
    uint32_t usb_power_ms; /* for how long the cable has had power, or the board has been up if less */
    uint32_t usb_bus_ms;   /* since a computer last configured the keyboard or let go of it (never: a long time) */
    bool usb_ignored;      /* a bring-up build's measuring window: the cable is taken for a charger's */
} sleepgate_in_t;

typedef enum {
    SLEEPGATE_SLEEP,    /* nothing is in the way */
    SLEEPGATE_LIT,      /* the screen is lit or dimmed */
    SLEEPGATE_USB_HOST, /* a computer has the keyboard */
    SLEEPGATE_USB_NEW,  /* the cable has just got power, or its computer just let go: one may be about to enumerate */
    SLEEPGATE_HELD,     /* a button */
} sleepgate_t;

/* Whether the chip may sleep now, or the first thing that says no. */
sleepgate_t sleepgate(const sleepgate_in_t *in);

/* Quiet: sleep is allowed, or only a button is in the way. */
bool sleepgate_quiet(const sleepgate_in_t *in);

/* For the log */
const char *sleepgate_name(sleepgate_t why);
