/* When the chip may sleep.
 *
 * With the screen black the board has nothing to show and nothing to listen
 * to, and ESP-IDF can put the chip into light sleep between the moments the
 * radios need it: Wi-Fi and Bluetooth stay connected, and BOOT, a touch and
 * PWR still wake everything. USB does not survive it. Asleep, the chip's USB
 * controller has no clock, a computer that talks to the keyboard gets no
 * answer, and nothing on the bus can wake the chip. So:
 *
 *   - not unless the owner asked for it: "Battery saver" in the settings, off
 *     by default. Off, the answer is never, and it is never quiet either
 *     (below): the firmware then runs as it did before it could sleep;
 *   - not while the screen is lit or dimmed: dark only;
 *   - not while a computer has the keyboard on the cable, suspended or not (a
 *     computer that wakes up resumes the bus, and would find nobody);
 *   - not for the first moments after power comes onto the cable, which is
 *     when a computer enumerates what was just plugged in. A charger never
 *     does, and after that wait the cable is taken for a charger's: power on
 *     the cable alone does not keep the chip awake;
 *   - not for the same few moments after a computer last showed on the bus:
 *     a reset, a request, the keyboard configured or let go of. A computer
 *     that is enumerating the keyboard, or one that resets the bus (as it
 *     wakes up, or a KVM switching) and configures it again a moment later,
 *     must find it awake throughout;
 *   - not while a hardware button is down or being debounced.
 *
 * "A computer has the keyboard" is the caller's to know, and to stop
 * believing: it enumerated the keyboard, and the cable has not been without
 * power since (a cable pulled out leaves the USB stack saying "configured").
 * The caller lets go of it only once the power is surely gone, not at one
 * reading of the power chip that says so: while it holds, nothing else is
 * asked, the power least of all. A bring-up build, which has no USB keyboard,
 * takes any cable with power for its console's computer.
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
    bool saver;            /* "Battery saver" is switched on (app_config_t.battery_saver) */
    bool dark;             /* the screen is black: the panel is asleep */
    bool held;             /* a hardware button is down, or its press not yet dealt with */
    bool usb_host;         /* a computer has the keyboard (above) */
    bool usb_power;        /* power on the USB cable, as the power chip last read */
    uint32_t usb_power_ms; /* for how long the cable has had power, or the board has been up if less */
    uint32_t usb_bus_ms;   /* since a computer last showed on the bus (never: a long time) */
    bool usb_ignored;      /* a bring-up build's measuring window: the cable is taken for a charger's */
} sleepgate_in_t;

typedef enum {
    SLEEPGATE_SLEEP,    /* nothing is in the way */
    SLEEPGATE_OFF,      /* Battery saver is off */
    SLEEPGATE_LIT,      /* the screen is lit or dimmed */
    SLEEPGATE_USB_HOST, /* a computer has the keyboard */
    SLEEPGATE_USB_NEW,  /* the cable has just got power, or a computer just showed on the bus: one may be enumerating */
    SLEEPGATE_HELD,     /* a button */
} sleepgate_t;

/* Whether the chip may sleep now, or the first thing that says no. */
sleepgate_t sleepgate(const sleepgate_in_t *in);

/* Quiet: sleep is allowed, or only a button is in the way. */
bool sleepgate_quiet(const sleepgate_in_t *in);

/* A sign of a computer on the bus, for usb_bus_ms: is it believed?
 *
 * A request, or the keyboard configured or let go of, always: nothing but a
 * computer makes those. A reset of the bus is a computer's first word to a
 * keyboard, and worth waking up for at once (its first request follows
 * within milliseconds, and may not be repeated for seconds). But a reset is
 * no more than both data lines low for a while, and what the lines of a
 * charger or a power-only cable look like to a controller that is switched
 * off and on around every sleep was not measured. So a reset is believed
 * once: after one, the next are not until a computer has talked or the cable
 * has had its power anew. A cable that only looks like a computer then costs
 * one wait of SLEEPGATE_USB_SETTLE_MS a plug, and cannot keep the chip
 * awake. */
typedef enum {
    SLEEPGATE_BUS_RESET, /* the bus was reset */
    SLEEPGATE_BUS_TALK,  /* a request; the keyboard configured, or let go of */
} sleepgate_bus_t;

/* Whether `sign` is a computer on the bus. `reset_spent` is the caller's to
 * keep: false at the start, and set false again when the cable gets power. */
bool sleepgate_bus(sleepgate_bus_t sign, bool *reset_spent);

/* For the log */
const char *sleepgate_name(sleepgate_t why);
