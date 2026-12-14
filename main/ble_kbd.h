/* Bluetooth LE keyboard (HID over GATT), on NimBLE.
 *
 * The other way to reach a host, beside USB; hid_kbd.c decides which one a
 * dictation goes to (hid_kbd_host()). Same report format as USB (report ID 1,
 * 8-byte boot keyboard report), so typeplan's frames go out unchanged.
 *
 * It can be switched off (ble_kbd_set_enabled): the board then neither
 * advertises nor keeps a connection, and the Bluetooth stack does not run at
 * all, controller included: not started at power-on, shut down when the
 * switch is thrown later. That leaves its 34 KB of internal RAM free, and
 * lets the chip's main crystal stop in a light sleep, which the controller
 * keeps running for as long as it is initialised (core/btstack.h). Switched
 * on again, the stack comes up as at power-on and the paired computer
 * reconnects: the pairings are in flash and are never touched by the switch.
 *
 * Pairing is gated. A NEW host can pair only while the pairing window is open:
 * whenever nothing is paired yet, for BLE_PAIR_WINDOW_S after power-on, and for
 * BLE_PAIR_WINDOW_S after ble_kbd_open_pairing(). Outside it the board is not
 * discoverable, and a host that tries anyway is dropped. A host that is already
 * paired can always reconnect. Without the gate anyone nearby could pair while
 * your computer is away and receive the next dictation.
 *
 * There is one connection slot: while a host is connected the board does not
 * advertise at all, so a second host can pair only once the first lets go.
 *
 * Advertising is fast while a host is probably looking (for 30 s after
 * power-on, a disconnect or switching on, and through a pairing window) and
 * slower otherwise. A connected host that does not set peripheral latency
 * itself (macOS does) is asked for it, so an idle link wakes the radio less
 * often. ble_kbd.c has the numbers.
 *
 * Every function here is safe from any task. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_PAIR_WINDOW_S 180

typedef enum {
    BLE_KBD_OFF,       /* not running, or no host and not pairable */
    BLE_KBD_PAIRABLE,  /* discoverable: a new host may pair now */
    BLE_KBD_CONNECTED, /* a paired host is connected and listening */
    BLE_KBD_FAILED,    /* switched on, and the stack did not start (it is tried again, or it is stuck) */
} ble_kbd_status_t;

/* Switches the Bluetooth keyboard on or off. On: brings up the controller,
 * the NimBLE host and the HID service, then advertises to the paired host,
 * and to new ones while the pairing window is open (which a switch thrown
 * off and on does not reopen). Off: drops the connection and shuts all of
 * that down; pairings are kept.
 *
 * It returns at once, from any task. The work is done by a task made for it
 * and gone after it (6 KB of internal RAM meanwhile): a start is some
 * hundred milliseconds; a stop as long as the computer takes to answer that
 * the link is closed, 2 s at most (CONFIG_BT_NIMBLE_HS_STOP_TIMEOUT_MS), and
 * after that as long as ESP-IDF's own stop takes, which has no limit of its
 * own. A stack that never answers therefore keeps that task and nothing
 * else: Bluetooth stays as it was, ble_kbd_status() says BLE_KBD_FAILED
 * after 10 s if it was to come up, and the rest of the device goes on.
 *
 * What can fail, and what is then tried again or given up, is in
 * core/btstack.h. */
void ble_kbd_set_enabled(bool on);
bool ble_kbd_enabled(void); /* the switch, whether or not the stack came up */

/* The switch at power-on, from app_main: the same, done before it returns,
 * on the caller's own stack. After nvs_flash_init(): bonds live in NVS. */
void ble_kbd_begin(bool on);

/* A start or a stop that changed nothing (no room in the internal heap for
 * a start, a host that would not begin to stop) is tried again when it is
 * due, and this is what gives that work out: call it now and then, once a
 * second is enough, from any task. It costs one look when nothing failed. */
void ble_kbd_poll(void);

/* Waits until nothing of the above is under way, wait_ms at most. False: it
 * still is. */
bool ble_kbd_settle(uint32_t wait_ms);

/* A paired host is connected over an encrypted link. */
bool ble_kbd_ready(void);

/* How many connections have been made since boot. A link that dropped and was
 * made again, by the same host or another, reads as a new number, however
 * briefly it was down: the way to tell "still the link that text was typed
 * over" from "connected again". Safe from any task. */
uint32_t ble_kbd_connections(void);

/* The connection interval the host chose, in units of 1.25 ms (as the stack
 * gives it), or 0 while no host is connected. Updated whenever the host
 * changes it. Safe from any task. */
uint16_t ble_kbd_conn_interval(void);

ble_kbd_status_t ble_kbd_status(void);

/* At least one host is paired (a bond is stored). While the stack is down
 * (switched off, starting, or a start failed) this is what its store last
 * held, or what flash held at power-on: with the switch on, "nobody is
 * paired" would send a dictation to the computer on the cable. Safe from any
 * task: flash is read only by the task that starts the stack. */
bool ble_kbd_bonded(void);

/* Sends one 8-byte keyboard report. Blocks briefly while the stack's buffers
 * drain; returns false if the host went away or the stack stayed full. Call
 * from one task only (hid_kbd.c's typing task) -- the one exception to "any
 * task" above. */
bool ble_kbd_send_report(uint8_t mod, uint8_t key);

/* An operation is about to key over Bluetooth (true), or has ended (false).
 * Between its events the controller sleeps (modem sleep, sdkconfig.defaults),
 * and a report handed to a sleeping controller waits for it to wake, which
 * can cost it the next connection event: measured, the typing bench took
 * 18.2 ms a character that way instead of 16.8. So it stays awake while keys
 * go out. From the typing task, around each operation. */
void ble_kbd_keying(bool on);

#if !CONFIG_VOCAKEY_ENABLE_HID
/* A bring-up build's `radio` (radio_probe.h): the link's parameters as they
 * are now, in the stack's units (1.25 ms, events, 10 ms), and whether the
 * controller may sleep: held awake for keys or not, how often it was held and
 * let go, and whether it is asleep at this moment. */
typedef struct {
    bool up; /* the controller is initialised (it holds the crystal): false while Bluetooth is switched off */
    bool connected;
    uint16_t itvl, latency, timeout;
    bool held, asleep;
    uint32_t holds, releases;
    bool map_ok;    /* the channel map was read: one HCI command, which wakes the controller */
    uint8_t map[5]; /* 37 data channels, bit 0 of map[0] first */
} ble_kbd_probe_t;
void ble_kbd_probe(ble_kbd_probe_t *out);

/* A bring-up build's `radio ble fail`: the next `starts` starts and `stops`
 * stops fail with nothing changed, as a start that finds no room in the heap
 * and a host that will not begin to stop do. For seeing on the board what
 * follows: the retries, what the screens say, the link coming back. */
void ble_kbd_test_fail(int starts, int stops);
#endif

/* Opens the pairing window for BLE_PAIR_WINDOW_S from now, even with hosts
 * already paired, and advertises as discoverable straight away -- or, if a host
 * is connected, as soon as it disconnects, if the window is still open then.
 * Calling it again restarts the window. */
void ble_kbd_open_pairing(void);

/* Deletes every bond, drops any connection, and reopens pairing (open until a
 * host pairs, since none is paired). Returns once the bonds are gone, or
 * after 10 s if a start or a stop that does not end is in its way (the log
 * says so, and the erase follows when it does end). From any task. */
void ble_kbd_forget_all(void);

#ifdef __cplusplus
}
#endif
