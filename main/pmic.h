/* AXP2101 power management.
 *
 * Per the board schematic, ALDO1 supplies the ES8311's analog rail and the
 * microphone. With ALDO1 off the codec still enumerates on I2C and records
 * pure silence, with nothing in any log to explain why.
 *
 * Halo's board bring-up, inside ui_init(), writes register 0x90 = 0x00: every
 * LDO off, ALDO1 included. (Halo's own audio module would switch ALDO1 back on
 * around each sound it plays; that module is never started here.) So
 * pmic_init() runs after ui_init() and before the codec is opened, and puts
 * ALDO1 back at 3.3 V itself.
 *
 * Halo also owns the PWR key: it enables the key's interrupt flags (0x41),
 * reads and clears them (0x49) every 100 ms, and hands presses to the UI. This
 * file never changes those four bits of either register -- a second reader
 * would steal presses. Where it writes the two registers (below), the four
 * enables go back as they were read, and the four flags are written 0, which
 * leaves them. What it does set is how long the key takes (0x27): see
 * pmic_pwr_times().
 *
 * The chip's other interrupt sources nobody reads, and one flag of theirs was
 * enough to hold its interrupt line low, against a 10 kOhm pull-up, until the
 * chip lost all power. pmic_init() switches them off and clears their flags
 * at every start that finds the chip (core/pmicirq.h). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool present;      /* chip answered on I2C with a plausible ID */
    uint8_t chip_id;   /* register 0x03 */
    bool aldo1_on;     /* after our write */
    uint16_t aldo1_mv; /* after our write */
} pmic_status_t;

/* Probes the AXP2101 on the shared I2C bus, dumps its rail configuration to
 * the log, then ensures ALDO1 is enabled at 3.3 V. Every write is
 * read-modify-write.
 *
 * The bus is Halo's (board_i2c_bus()), so this must run after ui_init();
 * before it, it returns ESP_ERR_INVALID_STATE. Returns ESP_ERR_NOT_FOUND if
 * the chip does not answer or is not an AXP2101, in which case no write is
 * attempted.
 *
 * Idempotent: the first success is cached, and later calls (the state
 * machine's first action) return that result without touching the chip. A
 * failed call is not cached, so a later one tries again. */
esp_err_t pmic_init(pmic_status_t *out);

/* Is USB-C delivering power right now?
 *
 * TinyUSB's tud_mounted() is configured bus-powered (self_powered = false), so
 * it assumes VBUS is present whenever the firmware is running -- and this board
 * keeps running on battery after the cable is pulled, so tud_mounted() never
 * reports the unplug and the "USB" icon would stay lit forever. The AXP2101, as
 * the power-path controller, always knows: register 0x00 ("PMU status 1")
 * bit 5 is VBUS-good. Returns false if the chip is absent or the read fails. */
bool pmic_vbus_present(void);

/* The PWR key's two times, as the chip has them after pmic_init(), read back
 * rather than assumed: how long a press lasts before the chip calls it a long
 * one, and how long the key is held before the chip powers the board off. That
 * power-off is the chip's own doing; no firmware is involved, and none can
 * stop it. pmic_init() asks for PMIC_PWR_LONG_MS and PMIC_PWR_OFF_MS (the
 * chip's defaults are 1.5 s and 6 s). Before pmic_init(), or if the chip did
 * not answer, the values asked for. */
#define PMIC_PWR_LONG_MS 1000
#define PMIC_PWR_OFF_MS  4000
void pmic_pwr_times(uint16_t *long_ms, uint16_t *off_ms);

/* The chip's registers to the log, as pmic_init() prints them. */
void pmic_log_registers(const char *when);

/* What the chip says switched the board on last (register 0x20) and off
 * (0x21), as pmic_init() read them; core/resetwhy.h has the bits. Both are
 * read-only: the chip clears 0x20 itself at every power-on, and 0x21 only
 * when it loses all power, so there is nothing to clear here, and 0x21 may
 * describe an older power-off than the last.
 *
 * *switched_on: whether the chip has switched the board on since the firmware
 * last started. The ESP32-S3 cannot tell: it reports a reset of the whole chip
 * (esptool's, after a flash) exactly as a power-on, and 0x20 then still names
 * the power-on before. So pmic_init() keeps a mark on the chip: bit 0 of
 * register 0x40, the interrupt enable for a battery too cold in use, which
 * the chip sets again whenever it switches the board on (a "system reset"
 * register, datasheet 6.5.4.5) and pmic_init() clears. Found clear, the rails
 * have stayed up since the last start. The interrupt itself is nobody's: Halo
 * polls register 0x49 for the key and has switched the temperature pin's
 * measuring off, so the bit does nothing either way. (Its flag, 0x48 bit 0,
 * is cleared with the other unread ones, in case the source fired before the
 * mark was cleared: core/pmicirq.h.)
 *
 * False (0, 0, and switched on) before pmic_init(), or if the chip did not
 * answer. */
bool pmic_power_sources(uint8_t *on, uint8_t *off, bool *switched_on);

/* One byte the chip keeps for the firmware: its DATA_BUFFER 0 (register
 * 0x04), which does nothing else. It outlasts every restart, and the board
 * being switched off, for as long as the chip has a battery or USB power; 0
 * once it has lost both. pmic_note() writes it. pmic_note_take() returns what
 * is there and leaves 0 behind (0 too before pmic_init() has found the chip,
 * or if it does not answer). diagnostics.c keeps "a computer asked for the
 * bootloader" in it, across the flash. */
void pmic_note(uint8_t note);
uint8_t pmic_note_take(void);

#ifdef __cplusplus
}
#endif
