/* Why the device last restarted, in words: a precise line for the log, and
 * a plain one for the About screen. And how long it has run since.
 *
 * Two chips each know a part of it.
 *
 * The ESP32-S3 knows why it started (resetwhy_chip_t, which main/ takes
 * from esp_reset_reason()): a crash, a watchdog, its own brownout detector.
 *
 * The AXP2101 holds the board's power. There is no reset button; when the
 * AXP2101 switches the rails on, all the ESP32-S3 sees is a power-on. The
 * AXP2101's two status registers say the rest (datasheet "AXP2101 Single Cell
 * NVDC PMU", 6.13.2.18 and 6.13.2.19; XPowersLib's XPowersAXP2101.hpp has the
 * same bits):
 *
 *   0x20, PWRON status: what switched the board on. Read-only, and cleared by
 *   the chip itself at every power-on, so it always describes the last one.
 *     bit 0  the PWR key, pressed          bit 3  the battery, charged past 3.3 V
 *     bit 1  the IRQ pin, pulled low       bit 4  a battery, connected
 *     bit 2  USB power, plugged in         bit 5  the PWR pin held, in EN mode
 *
 *   0x21, PWROFF status: what switched it off. Read-only too, and cleared
 *   only when the AXP2101 itself loses all power (battery and USB both gone):
 *   it cannot be cleared from here, so what it shows may be older than the
 *   last time the board was off. The log gives it as "last off" and the About
 *   screen does not go by it.
 *     bit 0  the PWR key, held             bit 4  USB power over-voltage
 *     bit 1  software (register 0x10)      bit 5  a DCDC rail under-voltage
 *     bit 2  the PWR pin low, in EN mode   bit 6  a DCDC rail over-voltage
 *     bit 3  VSYS under-voltage            bit 7  the chip too hot
 *
 * Pure: no hardware in here. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RESETWHY_UNKNOWN = 0,
    RESETWHY_POWER_ON, /* the supply came up: the AXP2101 switched the board on. Also what esptool's
                        * reset after a flash looks like when no request went before it (a bring-up
                        * build, or a bootloader entered by the buttons): the chip reports it the
                        * same, and nothing here can tell. */
    RESETWHY_CHIP,     /* the chip calls it a power-on, but its RTC memory came through whole, which
                        * a power-off does not allow: it was reset whole with its supply up, as its
                        * super watchdog does */
    RESETWHY_SOFTWARE, /* esp_restart() */
    RESETWHY_PANIC,    /* an exception or an abort() */
    RESETWHY_INT_WDT,  /* interrupts were off, or an interrupt ran, for too long */
    RESETWHY_TASK_WDT, /* a task kept a core to itself for too long */
    RESETWHY_RTC_WDT,  /* the RTC watchdog: it guards the way into and out of a light sleep, the
                        * bootloader, and a panic handler that hangs */
    RESETWHY_BROWNOUT, /* the ESP32-S3's own detector: its 3.3 V dipped */
    RESETWHY_USB,      /* the computer, over USB-Serial-JTAG (a bring-up build's flash or monitor) */
    RESETWHY_UPDATE,   /* the first start after a restart into the bootloader that a computer
                        * asked for (core/updreq.h): new firmware was flashed. main/ knows by a
                        * note left with the AXP2101. */
} resetwhy_chip_t;

typedef struct {
    resetwhy_chip_t chip;
    uint8_t rom;      /* the ROM's own code for it (soc_reset_reason_t), which says which watchdog */
    bool pmic;        /* the two registers below were read */
    uint8_t pmic_on;  /* AXP2101 0x20 */
    uint8_t pmic_off; /* AXP2101 0x21 */
} resetwhy_t;

/* The longest resetwhy_tag(), its terminator included. */
#define RESETWHY_TAG_CAP 96

/* For the log, short: "panic", "brownout", "rtc watchdog (rom 0x10)", or for
 * a power-on what the AXP2101 says of it: "power on by pwr key, pmic last
 * off: dcdc under-voltage". Always terminated; returns the length written.
 *
 * "power on" is the ESP32-S3's supply having come up. That is the AXP2101
 * switching the board on, or the 3.3 V falling so far that the chip started
 * over without the AXP2101 switching anything; 0x20 then still names the
 * power-on before. */
size_t resetwhy_tag(const resetwhy_t *why, char *out, size_t cap);

/* The bits of 0x20 and of 0x21 by name, joined by " + " ("none" for 0).
 * Always terminated; returns the length written. */
size_t resetwhy_pmic_on(uint8_t reg, char *out, size_t cap);
size_t resetwhy_pmic_off(uint8_t reg, char *out, size_t cap);

/* For the About screen, a whole line in plain words: "Last restart: power
 * button", "Last restart: crashed". A string that lasts; never NULL. */
const char *resetwhy_phrase(const resetwhy_t *why);

/* How long the device has been running, for the About screen: "less than a
 * minute", "12 min", "3 h 12 min", "2 days 3 h". */
#define RESETWHY_RUNNING_CAP 24
size_t resetwhy_running(uint64_t seconds, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
