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

/* "A computer has the keyboard" (usb_host above), and when to stop believing
 * it, kept here for the caller. Two tasks tell it, on two cores: the USB
 * stack's, as a computer configures the keyboard or lets go of it, and
 * whoever reads the power chip. The caller makes each call, and each look at
 * `host`, under one lock.
 *
 * A computer configures a keyboard once, so the flag is cleared only when
 * the cable is surely out: SLEEPGATE_UNPLUG_LOOKS looks at its power in a
 * row that found none, counted since the computer configured the keyboard. A
 * look from before that says nothing of this computer's cable (the reading
 * may be from just before the cable went in), and counted, one more stale
 * reading after it would forget a computer that has only just arrived, for
 * as long as it has the keyboard. */
#define SLEEPGATE_UNPLUG_LOOKS 2

typedef struct {
    bool host;      /* a computer has the keyboard */
    uint8_t absent; /* looks in a row without power on the cable, since a computer last configured the keyboard */
} sleepgate_host_t;

/* A computer configured the keyboard (true), or let go of it. */
void sleepgate_host_configured(sleepgate_host_t *h, bool configured);

/* A look at the cable's power. One that finds none is not an unplug: the
 * power chip can read low for a moment, and a read can fail. */
void sleepgate_host_power(sleepgate_host_t *h, bool present);

/* Wi-Fi's power saving, which two things ask to change (main/net_wifi.c
 * applies the answer): an upload, which wants the radio up for as long as it
 * runs, and the quiet, in which the station listens to one beacon in `listen`
 * instead of every one. The upload wins, whichever asked first. With neither
 * it is what it always was: every beacon that the access point delivers held
 * traffic at (DTIM). A `listen` of 0 or 1 leaves the quiet at that too, and
 * so does `page`: a request has just come in to the settings page, whose
 * first packet waited for a listened beacon and whose next ones are not to. */
typedef enum {
    SLEEPGATE_WIFI_DTIM,   /* every DTIM beacon: ESP-IDF's default, WIFI_PS_MIN_MODEM */
    SLEEPGATE_WIFI_AWAKE,  /* no power saving: WIFI_PS_NONE */
    SLEEPGATE_WIFI_LISTEN, /* one beacon in `listen`: WIFI_PS_MAX_MODEM */
} sleepgate_wifi_t;
sleepgate_wifi_t sleepgate_wifi(bool upload, bool quiet, bool page, unsigned listen);

/* What the driver was told of it, and whether to tell it now.
 *
 * The driver can fail to take a change, in part or whole, and can drop one
 * without saying so (main/net_wifi.c reads the type back to find out). After
 * that what it has is not known, whatever is wanted next: so a failure is
 * remembered (`pending`) until a telling has been taken whole, and that
 * telling says everything again, not only what differs from the record. A
 * failure that was forgotten when the wish went back to what the record
 * held would leave the driver in a state nobody asked for.
 *
 * Zeroed: told SLEEPGATE_WIFI_DTIM, the driver's own default, and nothing
 * pending. */
typedef struct {
    sleepgate_wifi_t told;  /* what it last took, whole */
    sleepgate_wifi_t tried; /* while pending: what the last telling that failed asked for */
    bool pending;           /* a telling failed since it last took one whole */
    uint8_t fails;          /* failed tellings in a row of what `tried` asks for */
} sleepgate_wifi_rec_t;

typedef enum {
    SLEEPGATE_WIFI_KEEP,   /* nothing to tell */
    SLEEPGATE_WIFI_TELL,   /* tell it what is wanted; what the record already has need not be said */
    SLEEPGATE_WIFI_RETELL, /* tell it everything, whatever the record has */
} sleepgate_wifi_act_t;

/* At a look: `want` is wanted. `again`: the caller wants it said even if it
 * is what the record has (a new address, after which the driver may have
 * dropped something unseen). `waited`: the wait after the last failure is
 * over, or the caller is not one that waits (an upload, a request to the
 * settings page). While a failure is pending everything is told again:
 * at once if what is wanted is no longer what failed, otherwise once
 * `waited`. */
sleepgate_wifi_act_t sleepgate_wifi_act(const sleepgate_wifi_rec_t *r, sleepgate_wifi_t want, bool again,
                                        bool waited);

/* The driver was told `want`. `ok`: it took all of it. Returns how long
 * whoever waits should wait before the next try, in ms: 0 after a telling
 * that was taken; 1 s after a first failure, twice as long after each next
 * failure of the same wish, 32 s at most. Another wish starts at 1 s again. */
uint32_t sleepgate_wifi_told(sleepgate_wifi_rec_t *r, sleepgate_wifi_t want, bool ok);

/* For the log */
const char *sleepgate_name(sleepgate_t why);
