/* Bluetooth LE keyboard (HID over GATT), on NimBLE.
 *
 * The other way to reach a host, beside USB; hid_kbd.c decides which one a
 * dictation goes to (hid_kbd_host()). Same report format as USB (report ID 1,
 * 8-byte boot keyboard report), so typeplan's frames go out unchanged.
 *
 * It can be switched off (ble_kbd_set_enabled): the board then neither
 * advertises nor keeps a connection. Switched off at power-on, the Bluetooth
 * stack is not started at all, which leaves its ~35 KB of internal RAM free.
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
} ble_kbd_status_t;

/* Brings up the controller, the NimBLE host and the HID service, and starts
 * advertising. Call after nvs_flash_init(): bonds live in NVS. */
esp_err_t ble_kbd_start(void);

/* Switches the Bluetooth keyboard on or off. On: starts the stack if it is
 * not running yet (ble_kbd_start), then advertises to the paired host, and to
 * new ones while the pairing window is open. Off: drops the connection and
 * goes silent; pairings are kept. Safe from any task. */
void ble_kbd_set_enabled(bool on);
bool ble_kbd_enabled(void);

/* The battery level a computer reads, 0-100. Not pushed: notifying it would
 * move the attributes that paired computers remember. */
void ble_kbd_set_battery(uint8_t percent);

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

/* At least one host is paired (a bond is stored). */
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
    bool connected;
    uint16_t itvl, latency, timeout;
    bool held, asleep;
    uint32_t holds, releases;
    bool map_ok;    /* the channel map was read: one HCI command, which wakes the controller */
    uint8_t map[5]; /* 37 data channels, bit 0 of map[0] first */
} ble_kbd_probe_t;
void ble_kbd_probe(ble_kbd_probe_t *out);
#endif

/* Opens the pairing window for BLE_PAIR_WINDOW_S from now, even with hosts
 * already paired, and advertises as discoverable straight away -- or, if a host
 * is connected, as soon as it disconnects, if the window is still open then.
 * Calling it again restarts the window. */
void ble_kbd_open_pairing(void);

/* Deletes every bond, drops any connection, and reopens pairing (open until a
 * host pairs, since none is paired). Returns once the bonds are gone. */
void ble_kbd_forget_all(void);

#ifdef __cplusplus
}
#endif
