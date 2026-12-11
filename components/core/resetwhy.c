#include "core/resetwhy.h"

#include <stdio.h>
#include <string.h>

/* snprintf's answer as a length that fits: what was written, never what
 * would have been. */
static size_t written(int n, size_t cap)
{
    if (n < 0 || cap == 0) {
        return 0;
    }
    return (size_t)n < cap ? (size_t)n : cap - 1;
}

static size_t bits(uint8_t reg, const char *const name[8], char *out, size_t cap)
{
    size_t n = 0;
    if (cap == 0) {
        return 0;
    }
    out[0] = '\0';
    for (int b = 0; b < 8; b++) {
        if (!(reg & (1u << b))) {
            continue;
        }
        n += written(snprintf(out + n, cap - n, "%s%s", n ? " + " : "", name[b]), cap - n);
    }
    if (n == 0) {
        n = written(snprintf(out, cap, "none"), cap);
    }
    return n;
}

#define PMIC_ON_KEY     (1u << 0)
#define PMIC_ON_USB     (1u << 2)
#define PMIC_ON_CHARGED (1u << 3)
#define PMIC_ON_BATTERY (1u << 4)

size_t resetwhy_pmic_on(uint8_t reg, char *out, size_t cap)
{
    static const char *const name[8] = {"pwr key",         "irq pin", "usb power", "battery charged",
                                        "battery connected", "en pin",  "bit 6",     "bit 7"};
    return bits(reg, name, out, cap);
}

size_t resetwhy_pmic_off(uint8_t reg, char *out, size_t cap)
{
    static const char *const name[8] = {"pwr key held",       "software",          "en pin",
                                        "vsys under-voltage", "usb over-voltage",  "dcdc under-voltage",
                                        "dcdc over-voltage",  "over-temperature"};
    return bits(reg, name, out, cap);
}

resetwhy_chip_t resetwhy_classify(const resetwhy_evidence_t *e)
{
    switch (e->esp) {
    case RESETWHY_ESP_POWERON:
        /* In this order. What the AXP2101 did comes first: a board it
         * switched on was switched on, whatever note is still lying there.
         * Then the note, then the bring-up build's guess, and what is left
         * is the chip's own doing. */
        if (!e->pmic || e->switched_on) {
            return RESETWHY_POWER_ON;
        }
        if (e->update) {
            return RESETWHY_UPDATE;
        }
        if (e->guess_flash && e->usb && !e->rtc_kept) {
            return RESETWHY_FLASH;
        }
        return RESETWHY_CHIP;
    case RESETWHY_ESP_SOFTWARE:
        return RESETWHY_SOFTWARE;
    case RESETWHY_ESP_PANIC:
        return RESETWHY_PANIC;
    case RESETWHY_ESP_INT_WDT:
        return RESETWHY_INT_WDT;
    case RESETWHY_ESP_TASK_WDT:
        return RESETWHY_TASK_WDT;
    case RESETWHY_ESP_WDT:
        /* soc_reset_reason_t, ESP32-S3: 0x09 the RTC watchdog resets the
         * digital core, 0x0d one CPU, 0x10 the core and the RTC; 0x12 the
         * super watchdog; 0x0b and 0x11 a timer group's watchdog resets one
         * CPU. */
        switch (e->rom) {
        case 0x09:
        case 0x0d:
        case 0x10:
            return RESETWHY_RTC_WDT;
        case 0x12:
            return RESETWHY_SUPER_WDT;
        default:
            return RESETWHY_WDT;
        }
    case RESETWHY_ESP_BROWNOUT:
        return RESETWHY_BROWNOUT;
    case RESETWHY_ESP_USB:
        return RESETWHY_USB;
    case RESETWHY_ESP_UNKNOWN:
    default:
        return RESETWHY_UNKNOWN;
    }
}

size_t resetwhy_tag(const resetwhy_t *why, char *out, size_t cap)
{
    static const char *const chip[] = {
        [RESETWHY_UNKNOWN] = "unknown",      [RESETWHY_POWER_ON] = "power on",
        [RESETWHY_FLASH] = "flash (chip reset, power kept)",
        [RESETWHY_CHIP] = "chip reset, power kept",
        [RESETWHY_SOFTWARE] = "software",    [RESETWHY_PANIC] = "panic",
        [RESETWHY_INT_WDT] = "interrupt watchdog", [RESETWHY_TASK_WDT] = "task watchdog",
        [RESETWHY_RTC_WDT] = "rtc watchdog", [RESETWHY_BROWNOUT] = "brownout",
        [RESETWHY_SUPER_WDT] = "super watchdog", [RESETWHY_WDT] = "watchdog",
        [RESETWHY_USB] = "usb",              [RESETWHY_UPDATE] = "firmware update",
    };
    if (cap == 0) {
        return 0;
    }
    const unsigned c = (unsigned)why->chip < sizeof(chip) / sizeof(chip[0]) ? (unsigned)why->chip : 0;
    size_t n = written(snprintf(out, cap, "%s", chip[c]), cap);
    if (c == RESETWHY_RTC_WDT || c == RESETWHY_SUPER_WDT || c == RESETWHY_WDT || c == RESETWHY_UNKNOWN) {
        /* Which watchdog and how far its reset went, or what else: only
         * the ROM's code says. */
        return n + written(snprintf(out + n, cap - n, " (rom 0x%02x)", why->rom), cap - n);
    }
    if (c != RESETWHY_POWER_ON) {
        return n;
    }
    /* A power-on is the AXP2101's doing: who asked it, and what it last
     * switched the board off for. */
    if (!why->pmic) {
        return n + written(snprintf(out + n, cap - n, ", pmic not read"), cap - n);
    }
    n += written(snprintf(out + n, cap - n, " by "), cap - n);
    n += resetwhy_pmic_on(why->pmic_on, out + n, cap - n);
    n += written(snprintf(out + n, cap - n, ", pmic last off: "), cap - n);
    n += resetwhy_pmic_off(why->pmic_off, out + n, cap - n);
    return n;
}

const char *resetwhy_phrase(const resetwhy_t *why)
{
    switch (why->chip) {
    case RESETWHY_POWER_ON:
        /* The key first: a press is what a person did, whatever else was
         * true at that moment (the cable in, the battery charged). */
        if (why->pmic && (why->pmic_on & PMIC_ON_KEY)) {
            return "Last restart: power button";
        }
        if (why->pmic && (why->pmic_on & PMIC_ON_USB)) {
            return "Last restart: plugged in";
        }
        if (why->pmic && (why->pmic_on & PMIC_ON_CHARGED)) {
            return "Last restart: battery charged";
        }
        if (why->pmic && (why->pmic_on & PMIC_ON_BATTERY)) {
            return "Last restart: battery connected";
        }
        return "Last restart: switched on";
    case RESETWHY_PANIC:
        return "Last restart: crashed";
    case RESETWHY_INT_WDT:
    case RESETWHY_TASK_WDT:
    case RESETWHY_RTC_WDT:
    case RESETWHY_SUPER_WDT:
    case RESETWHY_WDT:
        return "Last restart: froze";
    case RESETWHY_BROWNOUT:
        return "Last restart: power dipped";
    case RESETWHY_UPDATE:
    case RESETWHY_FLASH:
        return "Last restart: new firmware";
    case RESETWHY_USB:
        return "Last restart: by the computer";
    case RESETWHY_CHIP:
    case RESETWHY_SOFTWARE:
        return "Last restart: restarted itself";
    case RESETWHY_UNKNOWN:
    default:
        return "Last restart: unknown";
    }
}

size_t resetwhy_running(uint64_t seconds, char *out, size_t cap)
{
    if (cap == 0) {
        return 0;
    }
    const uint64_t minutes = seconds / 60, hours = minutes / 60, days = hours / 24;
    int n;
    if (minutes == 0) {
        n = snprintf(out, cap, "less than a minute");
    } else if (hours == 0) {
        n = snprintf(out, cap, "%u min", (unsigned)minutes);
    } else if (days == 0) {
        n = snprintf(out, cap, "%u h %u min", (unsigned)hours, (unsigned)(minutes % 60));
    } else {
        /* Past 9999 days the number is no longer one: an uptime that long is
         * a clock gone wrong, and the line must still fit. */
        const unsigned d = days > 9999 ? 9999u : (unsigned)days;
        n = snprintf(out, cap, "%u day%s %u h", d, d == 1 ? "" : "s", (unsigned)(hours % 24));
    }
    return written(n, cap);
}
