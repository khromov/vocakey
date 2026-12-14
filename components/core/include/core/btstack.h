/* When the Bluetooth stack runs.
 *
 * The Bluetooth controller keeps the chip's 40 MHz crystal powered through
 * every light sleep for as long as it is initialised: the crystal is its
 * sleep clock (the board has no 32 kHz one), and ESP-IDF asks for it when the
 * controller is initialised and lets go of it when it is deinitialised, not
 * when the last connection closes. At the cable that crystal is 18 mW of the
 * dark board's draw (docs/hardware.md). So Bluetooth switched off in the
 * settings is the whole stack down, the NimBLE host and then the controller,
 * and switched on again is both brought up as at power-on:
 *
 *   - down, and the switch is on: a start;
 *   - up, and the switch is off: a stop;
 *   - up and silent (a stop failed), and the switch is on again: nothing to
 *     bring up, it advertises.
 *
 * The controller's memory is given back to the heap, never released for good
 * (esp_bt_controller_mem_release() cannot be undone), so a start can always
 * follow a stop. The pairings are in flash, and neither touches them.
 *
 * Either can fail, in two ways:
 *
 *   - with nothing changed: a start that left nothing behind (no room for
 *     it in the internal heap, btstack_room; the controller refused), a stop
 *     the host would not begin. It is tried again for as long as the switch
 *     asks for it: after 1 s, then twice as long each time, 32 s at most. A
 *     person at the switch does not wait for that, and a failed try of what
 *     is no longer wanted holds nothing back;
 *   - half way, where ESP-IDF has no way on or back: a host it could not
 *     finish making, a teardown that returned an error. The stack is then
 *     neither up nor down ("stuck"), and nothing more is tried until the
 *     device is switched off and on: trying again would leak, or fail the
 *     same way for ever.
 *
 * Pure; main/ble_kbd.c does what this says. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Zeroed: down, never started, no failure. */
typedef struct {
    bool up;       /* the controller and the host are running */
    bool begun;    /* they have run at least once since power-on */
    bool silent;   /* up, after a stop that failed: off the air until the switch says on again */
    bool stuck;    /* neither up nor down: nothing more is tried */
    bool tried_on; /* what `fails` counts: starts (true) or stops */
    uint8_t fails; /* tries of that in a row which changed nothing */
} btstack_rec_t;

typedef enum {
    BTSTACK_KEEP,      /* nothing to do, or nothing yet */
    BTSTACK_START,     /* bring the controller and the host up */
    BTSTACK_STOP,      /* take the host and the controller down */
    BTSTACK_ADVERTISE, /* up already: only say so again on the air */
} btstack_act_t;

/* At a look: the switch stands at `want`. `waited`: the wait after the last
 * failure is over, or the look is the switch's own. */
btstack_act_t btstack_next(const btstack_rec_t *r, bool want, bool waited);

typedef enum {
    BTSTACK_OK,     /* a start: both run. A stop: both are down */
    BTSTACK_FAILED, /* nothing changed; to be tried again */
    BTSTACK_STUCK,  /* it ended half way */
} btstack_result_t;

/* A start or a stop was tried. Each returns how long to wait before the next
 * try, in ms: 0 unless it is to be tried again. */
uint32_t btstack_started(btstack_rec_t *r, btstack_result_t how);
uint32_t btstack_stopped(btstack_rec_t *r, btstack_result_t how);
/* It advertises again (BTSTACK_ADVERTISE was done). */
void btstack_spoke(btstack_rec_t *r);

/* The switch is on and nothing runs, and not because it has not been tried
 * yet: a start failed and waits for its next try, or the stack is stuck. What
 * the screens then say instead of "no computer". */
bool btstack_failed(const btstack_rec_t *r, bool want);

/* Whether a start may be tried with this much of the internal heap free, in
 * all and in one piece. A start takes 34 KB of it (measured on the board:
 * the boot log's "Bluetooth took N KB internal"), in pieces of which the
 * largest known are three tasks' stacks of about 4 KB. Tried with less than
 * it takes, it fails half way through, inside ESP-IDF's controller or host;
 * tried with just enough, it leaves the rest of the firmware none. So: what
 * it takes and about as much again left over, and two stacks' worth in one
 * piece. The board has over 190 KB free when Bluetooth starts at power-on
 * (the same boot log), and with Bluetooth up its lowest after uploads is
 * 104 KB (PERF_REPORT.md): the floor is for the day something else has eaten
 * the heap. */
#define BTSTACK_COST       (34u * 1024)
#define BTSTACK_ROOM_FREE  (64u * 1024)
#define BTSTACK_ROOM_BLOCK (8u * 1024)
bool btstack_room(size_t free_bytes, size_t largest_block);

/* The end of the pairing window as a start finds it. The window opens for
 * `window_us` when the stack first comes up after power-on. A later start is
 * not a power-on: it leaves the window where it was (`until_us`), open or
 * shut, or throwing the switch off and on would let a new computer pair. */
int64_t btstack_pair_until(const btstack_rec_t *r, int64_t now_us, int64_t until_us, int64_t window_us);

/* Where a dictation is typed. With Bluetooth switched on and a computer
 * paired, over Bluetooth and nowhere else, cable or no cable: which of two
 * computers is meant is not the board's to guess. Otherwise (Bluetooth off,
 * or on with nothing paired yet) over USB.
 *
 * `bonded` is "a computer is paired", not "the stack says so now": while the
 * stack is down with the switch on (it is starting, or a start failed), the
 * caller answers from what the store last held. A stack that did not start
 * must not send the text to whatever is on the cable. */
typedef enum {
    BTSTACK_TYPE_NONE, /* nobody to type into now: the text waits */
    BTSTACK_TYPE_USB,
    BTSTACK_TYPE_BLE,
} btstack_type_t;
btstack_type_t btstack_typing(bool on, bool bonded, bool ble_ready, bool usb_up);

#ifdef __cplusplus
}
#endif
