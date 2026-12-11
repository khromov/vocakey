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

/* The evidence of one start: the chip's reason and the ROM's code, then the flags, one bit each. */
enum { F_PMIC = 1, F_ON = 2, F_UPDATE = 4, F_USB = 8, F_RTC = 16, F_GUESS = 32, F_ALL = 63 };

static resetwhy_chip_t classify(resetwhy_esp_t esp, uint8_t rom, unsigned f)
{
    const resetwhy_evidence_t e = {
        .esp         = esp,
        .rom         = rom,
        .pmic        = (f & F_PMIC) != 0,
        .switched_on = (f & F_ON) != 0,
        .update      = (f & F_UPDATE) != 0,
        .usb         = (f & F_USB) != 0,
        .rtc_kept    = (f & F_RTC) != 0,
        .guess_flash = (f & F_GUESS) != 0,
    };
    return resetwhy_classify(&e);
}

/* A name that says no fault happened. */
static bool harmless(resetwhy_chip_t c)
{
    return c == RESETWHY_POWER_ON || c == RESETWHY_UPDATE || c == RESETWHY_FLASH || c == RESETWHY_USB;
}

static const char *running(uint64_t seconds)
{
    static char out[RESETWHY_RUNNING_CAP];
    const size_t n = resetwhy_running(seconds, out, sizeof(out));
    CHECK_EQ_INT(n, strlen(out));
    return out;
}

TEST_MAIN("resetwhy", {
    /* --- which restart it was --- */
    /* What the board showed after tools/flash.sh: reason power-on, ROM 0x01, RTC memory emptied, USB power there,
     * and the AXP2101 had switched nothing. With the request before it (a shipping build): an update */
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_UPDATE | F_USB), RESETWHY_UPDATE);
    /* A bring-up build, which esptool resets into the bootloader without asking: a flash, by guess */
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_USB | F_GUESS), RESETWHY_FLASH);
    /* The AXP2101 switched the board on: by the key, by the cable */
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_ON), RESETWHY_POWER_ON);
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_ON | F_USB), RESETWHY_POWER_ON);

    /* A fault on a charger is not a flash (review 3, finding 1). The chip's own brownout reset and its super
     * watchdog share ROM code 0x01 with a power-on, leave the AXP2101 as it was and may empty RTC memory; a charger
     * is USB power. A shipping build calls that the chip's own reset... */
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_USB), RESETWHY_CHIP);
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_USB | F_RTC), RESETWHY_CHIP);
    /* ...and so it does on battery, whoever is asked */
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC), RESETWHY_CHIP);
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_GUESS), RESETWHY_CHIP);
    /* A bring-up build guesses a flash only as esptool leaves the chip: RTC memory whole is not that */
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_USB | F_RTC | F_GUESS), RESETWHY_CHIP);

    /* A note left for an update that never came does not win (finding 2). The bootloader left by switching the
     * board off and on: the AXP2101 switched it on, and that is what it was */
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_ON | F_UPDATE), RESETWHY_POWER_ON);
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_PMIC | F_ON | F_UPDATE | F_USB), RESETWHY_POWER_ON);
    /* The start after the flash froze before it took the note: the watchdog that follows is a watchdog */
    CHECK_EQ_INT(classify(RESETWHY_ESP_WDT, 0x10, F_PMIC | F_UPDATE | F_USB), RESETWHY_RTC_WDT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_PANIC, 0x0c, F_PMIC | F_UPDATE | F_USB), RESETWHY_PANIC);

    /* The AXP2101 did not answer: nothing is known beyond the chip's word, a power-on */
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, 0), RESETWHY_POWER_ON);
    CHECK_EQ_INT(classify(RESETWHY_ESP_POWERON, 0x01, F_UPDATE | F_USB | F_GUESS), RESETWHY_POWER_ON);

    /* "Other watchdogs" by the ROM's code */
    CHECK_EQ_INT(classify(RESETWHY_ESP_WDT, 0x09, F_PMIC), RESETWHY_RTC_WDT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_WDT, 0x0d, F_PMIC), RESETWHY_RTC_WDT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_WDT, 0x10, F_PMIC), RESETWHY_RTC_WDT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_WDT, 0x12, F_PMIC), RESETWHY_SUPER_WDT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_WDT, 0x0b, F_PMIC), RESETWHY_WDT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_WDT, 0x11, F_PMIC), RESETWHY_WDT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_WDT, 0x00, F_PMIC), RESETWHY_WDT);

    /* The rest, one for one */
    CHECK_EQ_INT(classify(RESETWHY_ESP_SOFTWARE, 0x0c, F_PMIC), RESETWHY_SOFTWARE);
    CHECK_EQ_INT(classify(RESETWHY_ESP_PANIC, 0x0c, F_PMIC), RESETWHY_PANIC);
    CHECK_EQ_INT(classify(RESETWHY_ESP_INT_WDT, 0x08, F_PMIC), RESETWHY_INT_WDT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_TASK_WDT, 0x07, F_PMIC), RESETWHY_TASK_WDT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_BROWNOUT, 0x0f, F_PMIC), RESETWHY_BROWNOUT);
    CHECK_EQ_INT(classify(RESETWHY_ESP_USB, 0x15, F_PMIC | F_USB), RESETWHY_USB);
    CHECK_EQ_INT(classify(RESETWHY_ESP_UNKNOWN, 0x13, F_PMIC), RESETWHY_UNKNOWN);
    CHECK_EQ_INT(classify((resetwhy_esp_t)99, 0x00, F_ALL), RESETWHY_UNKNOWN);

    /* --- the whole matrix: every reason, every ROM code that matters, every combination of the six flags --- */
    {
        static const resetwhy_esp_t fault[] = {RESETWHY_ESP_PANIC,    RESETWHY_ESP_INT_WDT, RESETWHY_ESP_TASK_WDT,
                                               RESETWHY_ESP_WDT,      RESETWHY_ESP_BROWNOUT, RESETWHY_ESP_SOFTWARE,
                                               RESETWHY_ESP_UNKNOWN};
        static const uint8_t rom[] = {0x00, 0x01, 0x03, 0x07, 0x08, 0x09, 0x0b, 0x0c, 0x0d, 0x0f, 0x10, 0x11, 0x12, 0x13};
        int hidden = 0, moved = 0;
        for (size_t r = 0; r < sizeof(fault) / sizeof(fault[0]); r++) {
            for (size_t c = 0; c < sizeof(rom); c++) {
                const resetwhy_chip_t plain = classify(fault[r], rom[c], 0);
                for (unsigned f = 0; f <= F_ALL; f++) {
                    const resetwhy_chip_t got = classify(fault[r], rom[c], f);
                    hidden += harmless(got); /* a crash, a watchdog, a brownout: never a flash or a power-on */
                    moved += got != plain;   /* and no flag changes what it is called */
                }
            }
        }
        CHECK_EQ_INT(hidden, 0);
        CHECK_EQ_INT(moved, 0);

        /* The chip's "power-on", by the rule in core/resetwhy.h, written out again here */
        int wrong = 0, flashes = 0, updates = 0, chips = 0, ons = 0;
        for (unsigned f = 0; f <= F_ALL; f++) {
            const bool pmic = f & F_PMIC, on = f & F_ON, update = f & F_UPDATE, usb = f & F_USB, rtc = f & F_RTC,
                       guess = f & F_GUESS;
            const resetwhy_chip_t got = classify(RESETWHY_ESP_POWERON, 0x01, f);
            resetwhy_chip_t want;
            if (!pmic || on) want = RESETWHY_POWER_ON;
            else if (update) want = RESETWHY_UPDATE;
            else if (guess && usb && !rtc) want = RESETWHY_FLASH;
            else want = RESETWHY_CHIP;
            wrong += got != want;
            /* The properties the rule is there for, each on its own */
            wrong += pmic && on && got != RESETWHY_POWER_ON;      /* switched on wins over any note */
            wrong += got == RESETWHY_UPDATE && !(pmic && update && !on); /* an update only on its note */
            wrong += got == RESETWHY_FLASH && !guess;             /* a shipping build never guesses a flash */
            wrong += got == RESETWHY_FLASH && (!usb || rtc);      /* nor does anyone without a cable */
            wrong += pmic && !on && !update && !guess && got != RESETWHY_CHIP; /* shipping, unexplained: a fault */
            flashes += got == RESETWHY_FLASH, updates += got == RESETWHY_UPDATE;
            chips += got == RESETWHY_CHIP, ons += got == RESETWHY_POWER_ON;
        }
        CHECK_EQ_INT(wrong, 0);
        CHECK_EQ_INT(ons, 32 + 16); /* no answer from the AXP2101, or it switched the board on */
        CHECK_EQ_INT(updates, 8);
        CHECK_EQ_INT(flashes, 1);
        CHECK_EQ_INT(chips, 7);
    }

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
    CHECK_EQ_STR(tag(RESETWHY_SUPER_WDT, false, 0, 0), "super watchdog (rom 0x10)");
    CHECK_EQ_STR(tag(RESETWHY_WDT, false, 0, 0), "watchdog (rom 0x10)");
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
    CHECK_EQ_STR(phrase(RESETWHY_SUPER_WDT, false, 0, 0), "Last restart: froze");
    CHECK_EQ_STR(phrase(RESETWHY_WDT, false, 0, 0), "Last restart: froze");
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
