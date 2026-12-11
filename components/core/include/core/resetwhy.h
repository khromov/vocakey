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
    RESETWHY_POWER_ON,  /* the supply came up: the AXP2101 switched the board on */
    RESETWHY_UPDATE,    /* new firmware was flashed after a restart into the bootloader that a
                         * computer asked for (core/updreq.h) */
    RESETWHY_FLASH,     /* a bring-up build's guess at the same without the request: see
                         * resetwhy_classify() */
    RESETWHY_CHIP,      /* the chip calls it a power-on, but the AXP2101 switched nothing and no
                         * flash explains it: the chip reset itself whole with its supply up, by
                         * its super watchdog or its own brownout reset. A fault. */
    RESETWHY_SOFTWARE,  /* esp_restart() */
    RESETWHY_PANIC,     /* an exception or an abort() */
    RESETWHY_INT_WDT,   /* interrupts were off, or an interrupt ran, for too long */
    RESETWHY_TASK_WDT,  /* a task kept a core to itself for too long */
    RESETWHY_RTC_WDT,   /* the RTC watchdog: it guards the way into and out of a light sleep, the
                         * bootloader, and a panic handler that hangs */
    RESETWHY_SUPER_WDT, /* the super watchdog, which watches the RTC watchdog's own clock */
    RESETWHY_WDT,       /* a watchdog that reset one CPU alone; the ROM's code says which */
    RESETWHY_BROWNOUT,  /* the ESP32-S3's own detector: its 3.3 V dipped */
    RESETWHY_USB,       /* the computer, over USB-Serial-JTAG (a bring-up build's flash or monitor) */
} resetwhy_chip_t;

/* What the chip itself gives as its reason: esp_reset_reason(), one for one
 * (main/ maps it; no ESP-IDF header in here). */
typedef enum {
    RESETWHY_ESP_UNKNOWN = 0,
    RESETWHY_ESP_POWERON,  /* ESP_RST_POWERON */
    RESETWHY_ESP_SOFTWARE, /* ESP_RST_SW */
    RESETWHY_ESP_PANIC,    /* ESP_RST_PANIC */
    RESETWHY_ESP_INT_WDT,  /* ESP_RST_INT_WDT */
    RESETWHY_ESP_TASK_WDT, /* ESP_RST_TASK_WDT */
    RESETWHY_ESP_WDT,      /* ESP_RST_WDT, "other watchdogs" */
    RESETWHY_ESP_BROWNOUT, /* ESP_RST_BROWNOUT */
    RESETWHY_ESP_USB,      /* ESP_RST_USB, ESP_RST_JTAG */
} resetwhy_esp_t;

/* Everything a start knows about why it happened. */
typedef struct {
    resetwhy_esp_t esp;
    uint8_t rom;      /* the ROM's own code (soc_reset_reason_t, esp_rom_get_reset_reason(0)) */
    bool pmic;        /* the AXP2101 answered: the two below mean something */
    bool switched_on; /* it has switched the board on since the firmware last started (pmic.h) */
    bool update;      /* its spare byte says a computer had asked for the bootloader */
    bool usb;         /* USB power is there now */
    bool rtc_kept;    /* RTC memory came through whole, which a power-off does not allow */
    bool guess_flash; /* a bring-up build: see RESETWHY_FLASH below */
} resetwhy_evidence_t;

/* Which restart it was. The rule throughout: a fault is never given a
 * harmless name. A restart is only called a flash on evidence that it was
 * one, and nothing the chip reports as a crash, a watchdog or a brownout is
 * ever called anything else.
 *
 * The chip's "power-on" (ROM code 0x01) is several different things, which
 * only the AXP2101 can tell apart:
 *   - It switched the board on: RESETWHY_POWER_ON, whatever else is true. A
 *     note left for an update that never came (the bootloader left by
 *     switching off) does not change that.
 *   - It switched nothing, and a computer had asked for the bootloader:
 *     RESETWHY_UPDATE. esptool starts what it has flashed with a reset of the
 *     whole chip that reports as this code (seen on the board: reason 1, ROM
 *     0x01, RTC memory emptied).
 *   - It switched nothing and nobody asked: RESETWHY_CHIP, the chip's own
 *     reset. Also what a flash through a bootloader entered some other way
 *     looks like, which in a shipping build is the price of never calling a
 *     fault a flash: a charger is USB power too.
 *   - The same in a bring-up build (guess_flash), with USB power there and RTC
 *     memory emptied: RESETWHY_FLASH. Every flash of such a build looks like
 *     that, because esptool resets it into the bootloader without asking.
 *   - The AXP2101 did not answer: RESETWHY_POWER_ON, the chip's word for it.
 *
 * "Other watchdogs" is told apart by the ROM's code: the RTC watchdog (0x09,
 * 0x0d, 0x10), the super watchdog (0x12), or one that reset a single CPU
 * (RESETWHY_WDT). The note for an update never makes a watchdog an update. */
resetwhy_chip_t resetwhy_classify(const resetwhy_evidence_t *e);

typedef struct {
    resetwhy_chip_t chip;
    uint8_t rom;      /* the ROM's own code for it, which says which watchdog */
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
 * The AXP2101's account is given for RESETWHY_POWER_ON alone. The ESP32-S3
 * says "power-on" for other resets too (RESETWHY_UPDATE, RESETWHY_FLASH,
 * RESETWHY_CHIP), where 0x20 still names the power-on before. */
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
