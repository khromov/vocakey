#include "core/resetwhy.h"
#include "test_util.h"

#include <string.h>

static const char *tag(resetwhy_chip_t chip, bool pmic, uint8_t on, uint8_t off)
{
    static char out[RESETWHY_TAG_CAP];
    const resetwhy_t w = {.chip = chip, .rom = 0x10, .pmic = pmic, .pmic_on = on, .pmic_off = off};
    const size_t n = resetwhy_tag(&w, out, sizeof(out));
    CHECK_EQ_INT(n, strlen(out));
    return out;
}

static const char *phrase(resetwhy_chip_t chip, bool pmic, uint8_t on, uint8_t off)
{
    const resetwhy_t w = {.chip = chip, .pmic = pmic, .pmic_on = on, .pmic_off = off};
    return resetwhy_phrase(&w);
}

static const char *running(uint64_t seconds)
{
    static char out[RESETWHY_RUNNING_CAP];
    const size_t n = resetwhy_running(seconds, out, sizeof(out));
    CHECK_EQ_INT(n, strlen(out));
    return out;
}

TEST_MAIN("resetwhy", {
    /* --- the log's line: the chip's own reasons stand alone --- */
    CHECK_EQ_STR(tag(RESETWHY_PANIC, true, 0x01, 0x20), "panic");
    CHECK_EQ_STR(tag(RESETWHY_BROWNOUT, true, 0x01, 0x20), "brownout");
    CHECK_EQ_STR(tag(RESETWHY_INT_WDT, false, 0, 0), "interrupt watchdog");
    CHECK_EQ_STR(tag(RESETWHY_TASK_WDT, false, 0, 0), "task watchdog");
    /* Which watchdog (0x10: into or out of a sleep, the bootloader, or esptool after a flash; 0x09: a hung panic
     * handler) only the ROM's code says */
    CHECK_EQ_STR(tag(RESETWHY_RTC_WDT, false, 0, 0), "rtc watchdog (rom 0x10)");
    CHECK_EQ_STR(tag(RESETWHY_SOFTWARE, false, 0, 0), "software");
    /* The chip reset whole with its power kept, by esptool after a flash or by itself: not the AXP2101's doing, so
     * its registers, which still name the power-on before (here the key), are not this reset's */
    CHECK_EQ_STR(tag(RESETWHY_FLASH, true, 0x01, 0x20), "flash (chip reset, power kept)");
    CHECK_EQ_STR(tag(RESETWHY_CHIP, true, 0x01, 0x20), "chip reset, power kept");
    CHECK_EQ_STR(tag(RESETWHY_USB, false, 0, 0), "usb");
    CHECK_EQ_STR(tag(RESETWHY_UPDATE, true, 0x01, 0x20), "firmware update");
    CHECK_EQ_STR(tag(RESETWHY_UNKNOWN, false, 0, 0), "unknown (rom 0x10)");
    CHECK_EQ_STR(tag((resetwhy_chip_t)99, false, 0, 0), "unknown (rom 0x10)");

    /* --- a power-on is the AXP2101's: who asked, and what it last switched off for --- */
    /* What this board has shown at every start so far: 0x20 = 0x01, 0x21 = 0x20 */
    CHECK_EQ_STR(tag(RESETWHY_POWER_ON, true, 0x01, 0x20), "power on by pwr key, pmic last off: dcdc under-voltage");
    CHECK_EQ_STR(tag(RESETWHY_POWER_ON, true, 0x04, 0x01), "power on by usb power, pmic last off: pwr key held");
    CHECK_EQ_STR(tag(RESETWHY_POWER_ON, true, 0x05, 0x08),
                 "power on by pwr key + usb power, pmic last off: vsys under-voltage");
    CHECK_EQ_STR(tag(RESETWHY_POWER_ON, true, 0x00, 0x00), "power on by none, pmic last off: none");
    CHECK_EQ_STR(tag(RESETWHY_POWER_ON, false, 0x01, 0x20), "power on, pmic not read");

    /* --- every bit of the two registers --- */
    {
        char out[160];
        resetwhy_pmic_on(0x3F, out, sizeof(out));
        CHECK_EQ_STR(out, "pwr key + irq pin + usb power + battery charged + battery connected + en pin");
        resetwhy_pmic_off(0xFF, out, sizeof(out));
        CHECK_EQ_STR(out, "pwr key held + software + en pin + vsys under-voltage + usb over-voltage + "
                          "dcdc under-voltage + dcdc over-voltage + over-temperature");
        resetwhy_pmic_off(0x02, out, sizeof(out));
        CHECK_EQ_STR(out, "software");
        resetwhy_pmic_off(0x80, out, sizeof(out));
        CHECK_EQ_STR(out, "over-temperature");
    }

    /* --- too small a buffer: cut, terminated, and the length is what is there --- */
    {
        char out[20];
        const resetwhy_t w = {.chip = RESETWHY_POWER_ON, .pmic = true, .pmic_on = 0x3F, .pmic_off = 0xFF};
        memset(out, 'x', sizeof(out));
        const size_t n = resetwhy_tag(&w, out, sizeof(out));
        CHECK_EQ_INT(n, sizeof(out) - 1);
        CHECK_EQ_STR(out, "power on by pwr key");
        char full[RESETWHY_TAG_CAP];
        CHECK_EQ_INT(resetwhy_tag(&w, full, sizeof(full)), sizeof(full) - 1); /* the worst case, cut */
        CHECK_EQ_INT(strlen(full), sizeof(full) - 1);
        char one[1] = {'x'};
        CHECK_EQ_INT(resetwhy_tag(&w, one, sizeof(one)), 0);
        CHECK_EQ_INT(one[0], '\0');
        CHECK_EQ_INT(resetwhy_tag(&w, one, 0), 0);
        CHECK_EQ_INT(resetwhy_pmic_on(0x01, one, sizeof(one)), 0);
        CHECK_EQ_INT(resetwhy_running(5, one, sizeof(one)), 0);
    }

    /* --- About's line: plain words --- */
    CHECK_EQ_STR(phrase(RESETWHY_POWER_ON, true, 0x01, 0x20), "Last restart: power button");
    /* The key counts first, whatever else was true when it was pressed */
    CHECK_EQ_STR(phrase(RESETWHY_POWER_ON, true, 0x05, 0x00), "Last restart: power button");
    CHECK_EQ_STR(phrase(RESETWHY_POWER_ON, true, 0x04, 0x00), "Last restart: plugged in");
    CHECK_EQ_STR(phrase(RESETWHY_POWER_ON, true, 0x08, 0x08), "Last restart: battery charged");
    CHECK_EQ_STR(phrase(RESETWHY_POWER_ON, true, 0x10, 0x00), "Last restart: battery connected");
    CHECK_EQ_STR(phrase(RESETWHY_POWER_ON, true, 0x02, 0x00), "Last restart: switched on");
    CHECK_EQ_STR(phrase(RESETWHY_POWER_ON, true, 0x00, 0x00), "Last restart: switched on");
    /* The registers not read: their bytes mean nothing */
    CHECK_EQ_STR(phrase(RESETWHY_POWER_ON, false, 0x01, 0x00), "Last restart: switched on");
    /* What it was last switched off for may be old (0x21 is never cleared): the phrase does not go by it */
    CHECK_EQ_STR(phrase(RESETWHY_POWER_ON, true, 0x01, 0x28), "Last restart: power button");
    CHECK_EQ_STR(phrase(RESETWHY_PANIC, true, 0x01, 0x20), "Last restart: crashed");
    CHECK_EQ_STR(phrase(RESETWHY_INT_WDT, false, 0, 0), "Last restart: froze");
    CHECK_EQ_STR(phrase(RESETWHY_TASK_WDT, false, 0, 0), "Last restart: froze");
    CHECK_EQ_STR(phrase(RESETWHY_RTC_WDT, false, 0, 0), "Last restart: froze");
    CHECK_EQ_STR(phrase(RESETWHY_BROWNOUT, false, 0, 0), "Last restart: power dipped");
    CHECK_EQ_STR(phrase(RESETWHY_UPDATE, false, 0, 0), "Last restart: new firmware");
    CHECK_EQ_STR(phrase(RESETWHY_USB, false, 0, 0), "Last restart: by the computer");
    CHECK_EQ_STR(phrase(RESETWHY_SOFTWARE, false, 0, 0), "Last restart: restarted itself");
    CHECK_EQ_STR(phrase(RESETWHY_CHIP, true, 0x01, 0x20), "Last restart: restarted itself");
    /* A flash never reads as the power button, whatever the AXP2101 still says of the power-on before it */
    CHECK_EQ_STR(phrase(RESETWHY_FLASH, true, 0x01, 0x20), "Last restart: new firmware");
    CHECK_EQ_STR(phrase(RESETWHY_UPDATE, true, 0x01, 0x20), "Last restart: new firmware");
    CHECK_EQ_STR(phrase(RESETWHY_USB, true, 0x01, 0x20), "Last restart: by the computer");
    CHECK_EQ_STR(phrase(RESETWHY_PANIC, true, 0x04, 0x20), "Last restart: crashed");
    CHECK_EQ_STR(phrase(RESETWHY_RTC_WDT, true, 0x01, 0x20), "Last restart: froze");
    CHECK_EQ_STR(phrase(RESETWHY_BROWNOUT, true, 0x01, 0x20), "Last restart: power dipped");
    CHECK_EQ_STR(phrase(RESETWHY_UNKNOWN, false, 0, 0), "Last restart: unknown");
    CHECK_EQ_STR(phrase((resetwhy_chip_t)99, false, 0, 0), "Last restart: unknown");

    /* --- how long it has been running --- */
    CHECK_EQ_STR(running(0), "less than a minute");
    CHECK_EQ_STR(running(59), "less than a minute");
    CHECK_EQ_STR(running(60), "1 min");
    CHECK_EQ_STR(running(59 * 60 + 59), "59 min");
    CHECK_EQ_STR(running(3600), "1 h 0 min");
    CHECK_EQ_STR(running(3 * 3600 + 12 * 60 + 40), "3 h 12 min");
    CHECK_EQ_STR(running(24 * 3600 - 1), "23 h 59 min");
    CHECK_EQ_STR(running(24 * 3600), "1 day 0 h");
    CHECK_EQ_STR(running(2 * 86400 + 3 * 3600 + 59 * 60), "2 days 3 h");
    CHECK_EQ_STR(running(400ull * 86400 + 23 * 3600), "400 days 23 h");
    /* A clock gone wrong still fits the line */
    CHECK_EQ_STR(running(UINT64_MAX), "9999 days 7 h");
    CHECK(strlen(running(UINT64_MAX)) < RESETWHY_RUNNING_CAP);
})
