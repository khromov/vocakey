/* USB HID keyboard, on a composite device that also carries a CDC console.
 *
 * Installing TinyUSB hands the USB PHY from the USB-Serial-JTAG controller to
 * the OTG controller, which kills the serial console. Rather than lose it, we
 * enumerate as CDC + HID and redirect the log to the CDC interface. The cost
 * is that esptool can no longer reset the board into the bootloader over USB:
 * reflashing means holding BOOT and tapping PWR. See docs/hardware.md. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Installs TinyUSB and starts the typing task. Call once, late in boot: it
 * takes the console with it. */
esp_err_t hid_kbd_start(void);

/* Selects the keymap transcripts are typed with, by its stored settings name
 * ("us", "abnt2", ...). Call before hid_kbd_start(); an unknown name falls
 * back to US rather than fail. */
void hid_kbd_set_layout(const char *name);

/* True once a host has enumerated us. There is no point recording with nobody
 * to type into, so this gates the record button. */
bool hid_kbd_mounted(void);

/* Where a keystroke would go if one were typed now: USB while a host has
 * enumerated us there, otherwise Bluetooth while a paired host is connected
 * and encrypted, otherwise nowhere. The same rule each typing operation uses
 * to pick its host (once, at its start). Safe from any task. */
typedef enum {
    HID_HOST_NONE,
    HID_HOST_USB,
    HID_HOST_BLE,
} hid_host_t;

hid_host_t hid_kbd_host(void);

/* Which connection a keystroke would go over now: the host hid_kbd_host()
 * names, and which time that host was connected. The cable moved to another
 * computer, a KVM switching, Bluetooth dropping and coming back: each makes a
 * new link, however briefly the old one was gone, so that text typed over one
 * link is never acted on over another. HID_LINK_NONE when there is no host.
 * Safe from any task. */
typedef uint32_t hid_link_t;
#define HID_LINK_NONE 0u

hid_link_t hid_kbd_link(void);

/* Bluetooth is switched on (the Bluetooth screen's switch). It decides where
 * typing goes -- see hid_kbd_host(). */
void hid_kbd_set_bluetooth(bool on);

/* USB-C is delivering power, as the PMIC reports it. TinyUSB is configured
 * bus-powered and never notices the cable being pulled, so "a host has
 * enumerated us" is only believed while there is power on the cable. */
void hid_kbd_set_usb_power(bool present);

/* A computer has the keyboard on the cable: one configured it, and the cable
 * has not been without power since. "Without power" takes two looks in a row
 * by hid_kbd_set_usb_power() (it is asked twice a second), so one reading of
 * the power chip that is wrong, or older than the cable, never makes a
 * computer that is there go away; a cable moved from a computer to a charger
 * within a second still reads as the computer. True while that computer
 * sleeps, too. In a bring-up build, which has no USB keyboard: the cable has
 * power, by the same two looks, so that any powered cable is its console's
 * computer. For the sleep gate (sleep_gate.h), which TinyUSB's task and
 * interrupt handler also tell directly of a computer on the bus
 * (sleep_gate_usb_seen()); typing asks hid_kbd_host(). */
bool hid_kbd_usb_host(void);

/* Types `utf8` on the typing task and posts EV_TYPE_DONE, or EV_TYPE_ABORT if
 * the host went away mid-string. Safe to call from the state machine task. */
esp_err_t hid_kbd_type(const char *utf8);

/* Strikes one chord (hold `mod`, tap `key`, release) on the typing task and
 * reports back with the same EV_TYPE_DONE / EV_TYPE_ABORT events. This is how
 * Send submits a dictation -- typically Enter, or a modifier + Enter. */
esp_err_t hid_kbd_send(uint8_t mod, uint8_t key);

/* Types `utf8` (a stored phrase, already tidied: core/phrases.h) and then
 * strikes the chord, as hid_kbd_send() does, over one host, on the typing
 * task; reports back once, with EV_TYPE_DONE or EV_TYPE_ABORT. Unlike
 * hid_kbd_type() it adds no trailing space and leaves hid_kbd_last_typed()
 * as it was: the chord has submitted the phrase, and there is nothing of it
 * for Send or Undo. */
esp_err_t hid_kbd_phrase(const char *utf8, uint8_t mod, uint8_t key);

/* True if the layout typing goes out with now can type every character of
 * `utf8` (phrase_typeable(), core/phrases.h). From the state machine's task,
 * which is also what changes the layout. */
bool hid_kbd_can_type(const char *utf8);

/* What the last hid_kbd_type() put on screen: the characters that advanced
 * the cursor, including any trailing space, so that this many Backspaces take
 * it back exactly. *link (may be NULL) is the link it went over. Read it after
 * EV_TYPE_DONE; 0 if the typing was cut short or typed nothing, or has not
 * finished yet. */
int hid_kbd_last_typed(hid_link_t *link);

/* Strikes `chars` Backspaces over the link the last dictation was typed over:
 * how Undo takes one dictation back, given the count hid_kbd_last_typed()
 * reported for it. Reports back with EV_TYPE_DONE / EV_TYPE_ABORT; does
 * nothing (still EV_TYPE_DONE) if typing now goes over a different link. */
esp_err_t hid_kbd_undo(int chars);

void hid_kbd_abort(void);

/* Restarts into the ROM bootloader, where tools/flash.sh finds it, as after
 * BOOT held through a power-on. Does not return. Only after the person at the
 * device has said yes (ui_update.h), or the owner has set it to update without
 * asking (app_config_t.update_unasked); the computer only asks
 * (core/updreq.h). Stop typing (hid_kbd_abort) and leave the Wi-Fi network
 * (net_wifi_leave) first. */
void hid_kbd_restart_to_bootloader(void);

#ifdef __cplusplus
}
#endif
