#include "pmic.h"

#include "board.h"
#include "core/pmicirq.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "pmic";

#define AXP2101_ADDR 0x34
#define I2C_TIMEOUT_MS 100

/* Register map cross-checked against XPowersLib (MIT), which X-Powers
 * endorses, and the AXP2101 datasheet v1.4. */
#define REG_STATUS1   0x00
#define REG_STATUS2   0x01
#define REG_CHIP_ID   0x03
#define REG_NOTE      0x04 /* DATA_BUFFER 0: a byte the chip only keeps (pmic_note()) */
#define REG_PWRON_STS 0x20
#define REG_PWROFF_STS 0x21
#define REG_PWROFF_EN 0x22 /* bit1: holding PWR for OFFLEVEL powers the board off */
#define REG_DCDC_PROT 0x23 /* bits 3:0: DCDC4..1 under 85 % of its voltage switches the board off */
#define REG_VSYS_OFF  0x24 /* bits 2:0: VSYS under 2.6 V + 0.1 V * N switches the board off */
/* How long the PWR key takes to do things. Bits 5:4 IRQLEVEL, when a press
 * turns from short into long: 1, 1.5, 2 or 2.5 s. Bits 3:2 OFFLEVEL, how long
 * it is held to power the board off: 4, 6, 8 or 10 s. Bits 1:0 ONLEVEL, how
 * long it is pressed to power on: 0.128, 0.512, 1 or 2 s. */
#define REG_PWRKEY_TIMES 0x27
/* IRQ enable 0. Bit 0 is the mark pmic_power_sources() goes by (pmic.h): set
 * by the chip whenever it switches the board on, cleared here. The register's
 * other bits, and 0x41, 0x42 and 0x48-0x4A, are irq_line_release()'s. */
#define REG_IRQ_EN0 0x40
#define IRQ_EN0_MARK 0x01
_Static_assert(IRQ_EN0_MARK == PMICIRQ_MARK, "core/pmicirq.c writes the mark's bit back as it reads it");
#define PWRKEY_IRQLEVEL_SHIFT 4
#define PWRKEY_OFFLEVEL_SHIFT 2
#define PWRKEY_LEVEL_MASK 0x03
#define REG_DCDC_ONOFF 0x80 /* DO NOT WRITE: bit0 is DCDC1 = the 3.3 V rail
                             * powering the ESP32-S3 itself. Clearing it kills
                             * the board mid-instruction. Read only. */
#define REG_DCDC1_VOL 0x82  /* DO NOT WRITE: re-rails the whole system. */
#define REG_LDO_ONOFF0 0x90 /* bit0=ALDO1 .. bit3=ALDO4, bit4=BLDO1, ... */
#define REG_ALDO1_VOL 0x92  /* bits[4:0]; bits[7:5] reserved, must be preserved */
#define REG_ALDO2_VOL 0x93
#define REG_ALDO3_VOL 0x94
#define REG_ALDO4_VOL 0x95
#define REG_BAT_PCT   0xA4

#define CHIP_ID_A 0x4A /* what XPowersLib requires */
#define CHIP_ID_B 0x47 /* reported by some dies */

#define ALDO1_EN_BIT 0x01
#define ALDO_VOL_MASK 0x1F
#define ALDO_VOL_RESERVED 0xE0

/* Vout(mV) = 500 + N * 100, N in [0, 31]. */
static uint8_t aldo_mv_to_code(uint16_t mv) { return (uint8_t)((mv - 500u) / 100u); }
static uint16_t aldo_code_to_mv(uint8_t code) { return (uint16_t)(500u + (code & ALDO_VOL_MASK) * 100u); }

static i2c_master_dev_handle_t s_dev;

/* Called twice on purpose: once from app_main() straight after ui_init(),
 * before the codec is opened, and once as the state machine's first action so
 * the UI can report the result. */
static bool s_done;
static pmic_status_t s_status;

/* The PWR key's times as the chip has them (pmic_pwr_times()). */
static uint16_t s_pwr_long_ms = PMIC_PWR_LONG_MS, s_pwr_off_ms = PMIC_PWR_OFF_MS;

/* What switched the board on and off last, as the chip had it at
 * pmic_init() (pmic_power_sources()). */
static bool s_sources_read, s_switched_on = true;
static uint8_t s_pwron_sts, s_pwroff_sts;

/* The chip answered and is an AXP2101: what pmic_note() needs. Not s_done,
 * which also wants ALDO1 set up: a pmic_init() that fails there has still
 * found the chip, and its note is to be taken all the same. */
static bool s_chip_ok;

static esp_err_t reg_read(uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1, I2C_TIMEOUT_MS);
}

#define STATUS1_VBUS_GOOD (1u << 5)

bool pmic_vbus_present(void)
{
    /* A read that fails (the bus is shared with the touch chip, the codec and
     * the accelerometer) says nothing about the cable: try once more, and then
     * keep the last answer. Typing over USB stops when this turns false. */
    static bool last;
    if (s_dev == NULL) {
        return false;
    }
    uint8_t v;
    if (reg_read(REG_STATUS1, &v) != ESP_OK && reg_read(REG_STATUS1, &v) != ESP_OK) {
        return last;
    }
    last = (v & STATUS1_VBUS_GOOD) != 0;
    return last;
}

static esp_err_t reg_write(uint8_t reg, uint8_t val)
{
    const uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), I2C_TIMEOUT_MS);
}

/* The same, tried once more if it fails: for what is read or written once and
 * then gone by (the power-on mark, the note). The bus is shared, and Halo's
 * touch task is on it from ui_init() on; pmic_vbus_present() does likewise. */
static esp_err_t reg_read_twice(uint8_t reg, uint8_t *val)
{
    const esp_err_t err = reg_read(reg, val);
    return err == ESP_OK ? ESP_OK : reg_read(reg, val);
}

static esp_err_t reg_write_twice(uint8_t reg, uint8_t val)
{
    const esp_err_t err = reg_write(reg, val);
    return err == ESP_OK ? ESP_OK : reg_write(reg, val);
}

/* Preserve every bit we are not deliberately changing. A blind byte write to
 * the wrong register here powers the board off. */
static esp_err_t reg_update(uint8_t reg, uint8_t clear_mask, uint8_t set_mask)
{
    uint8_t v;
    ESP_RETURN_ON_ERROR(reg_read(reg, &v), TAG, "read 0x%02x", reg);
    const uint8_t nv = (uint8_t)((v & (uint8_t)~clear_mask) | set_mask);
    if (nv == v) {
        return ESP_OK;
    }
    return reg_write(reg, nv);
}

static void dump_rails(const char *when)
{
    static const uint8_t regs[] = {REG_STATUS1,   REG_STATUS2,    REG_PWRON_STS, REG_PWROFF_STS,
                                   REG_PWROFF_EN, REG_DCDC_PROT,  REG_VSYS_OFF,  REG_PWRKEY_TIMES,
                                   REG_IRQ_EN0,
                                   REG_DCDC_ONOFF, REG_DCDC1_VOL, REG_LDO_ONOFF0, REG_ALDO1_VOL,
                                   REG_ALDO2_VOL,  REG_ALDO3_VOL, REG_ALDO4_VOL,  REG_BAT_PCT};
    ESP_LOGI(TAG, "--- AXP2101 registers (%s) ---", when);
    for (size_t i = 0; i < sizeof(regs); i++) {
        uint8_t v = 0;
        if (reg_read(regs[i], &v) == ESP_OK) {
            ESP_LOGI(TAG, "  0x%02X = 0x%02X", regs[i], v);
        } else {
            ESP_LOGW(TAG, "  0x%02X = <read failed>", regs[i]);
        }
    }
    uint8_t ldo = 0;
    if (reg_read(REG_LDO_ONOFF0, &ldo) == ESP_OK) {
        ESP_LOGI(TAG, "  ALDO1=%d ALDO2=%d ALDO3=%d ALDO4=%d", !!(ldo & 0x01), !!(ldo & 0x02),
                 !!(ldo & 0x04), !!(ldo & 0x08));
    }
}

/* The six interrupt registers on one line (core/pmicirq.h has the bits).
 * Reading 0x49 takes no press from Halo: a flag goes only when 1 is written
 * to it. */
static void dump_irq(void)
{
    uint8_t v[PMICIRQ_STEPS] = {0};
    for (unsigned n = 0; n < PMICIRQ_STEPS; n++) {
        if (reg_read(pmicirq_reg(n), &v[n]) != ESP_OK) {
            ESP_LOGW(TAG, "  0x%02X = <read failed>", pmicirq_reg(n));
            return;
        }
    }
    ESP_LOGI(TAG, "  interrupts: enables 0x40-0x42 = %02X %02X %02X, flags 0x48-0x4A = %02X %02X %02X", v[0],
             v[1], v[2], v[3], v[4], v[5]);
}

void pmic_log_registers(const char *when)
{
    if (s_dev != NULL) {
        dump_rails(when);
        dump_irq();
    }
}

/* core/pmicirq.c's way to the chip: one register read or written, tried
 * twice, as the power-on mark and the note are. */
static bool irq_read(void *ctx, uint8_t reg, uint8_t *val)
{
    (void)ctx;
    return reg_read_twice(reg, val) == ESP_OK;
}

static bool irq_write(void *ctx, uint8_t reg, uint8_t val)
{
    (void)ctx;
    return reg_write_twice(reg, val) == ESP_OK;
}

/* A register for the log: two hex digits, or "--" if it is not known. */
static void irq_hex(char out[3], bool known, uint8_t v)
{
    static const char digit[] = "0123456789ABCDEF";
    out[0] = known ? digit[v >> 4] : '-';
    out[1] = known ? digit[v & 15] : '-';
    out[2] = '\0';
}

/* The chip's interrupt line let go of: the sources nobody reads switched
 * off, then their flags cleared. core/pmicirq.c has the steps, which the
 * host tests run on a stand-in for the chip: which registers, in what order,
 * what is written and how it is checked. The PWR key's four sources and
 * flags are Halo's and the power-on mark is pmic_init()'s own: they are
 * written back as read, never changed.
 *
 * A step that fails leaves its register as every start before this one left
 * all six, and does not stop the steps behind it. Nothing here is gone by
 * afterwards: a line still held low costs its current and nothing else.
 *
 * The log has each register as it was found and as it read back after its
 * write, not what was meant to be there ("--": not known, which a register
 * whose write failed is too). */
static void irq_line_release(void)
{
    const pmicirq_bus_t bus = {.read = irq_read, .write = irq_write};
    pmicirq_step_t step[PMICIRQ_STEPS] = {0};
    pmicirq_release(&bus, step);

    char was[PMICIRQ_STEPS][3], is[PMICIRQ_STEPS][3];
    for (unsigned n = 0; n < PMICIRQ_STEPS; n++) {
        const pmicirq_step_t *st = &step[n];
        irq_hex(was[n], st->result != PMICIRQ_NO_READ, st->found);
        irq_hex(is[n],
                st->result == PMICIRQ_AS_IS || st->result == PMICIRQ_DONE || st->result == PMICIRQ_STUCK,
                st->now);
        static const char *const why[] = {
            [PMICIRQ_NO_READ]  = "did not read, or not the same twice; not written",
            [PMICIRQ_NO_WRITE] = "was not written",
            [PMICIRQ_NO_PROOF] = "was written and did not read back",
            [PMICIRQ_STUCK]    = "was written and reads back otherwise",
        };
        if (st->result < sizeof(why) / sizeof(why[0]) && why[st->result] != NULL) {
            ESP_LOGW(TAG, "interrupts: 0x%02X %s", st->reg, why[st->result]);
        }
    }
    ESP_LOGI(TAG,
             "interrupts: enables 0x40-0x42 were %s %s %s, are %s %s %s; "
             "flags 0x48-0x4A were %s %s %s, are %s %s %s",
             was[0], was[1], was[2], is[0], is[1], is[2], was[3], was[4], was[5], is[3], is[4], is[5]);
}

bool pmic_power_sources(uint8_t *on, uint8_t *off, bool *switched_on)
{
    *on          = s_pwron_sts;
    *off         = s_pwroff_sts;
    *switched_on = s_switched_on;
    return s_sources_read;
}

void pmic_note(uint8_t note)
{
    if (!s_chip_ok || reg_write_twice(REG_NOTE, note) != ESP_OK) {
        ESP_LOGW(TAG, "note 0x%02X not left with the chip", note);
    }
}

uint8_t pmic_note_take(void)
{
    uint8_t note = 0;
    if (!s_chip_ok || reg_read_twice(REG_NOTE, &note) != ESP_OK) {
        return 0;
    }
    /* Taken means gone, so that it counts once. If it cannot be cleared it
     * is not passed on either: it would be found again at every start. */
    if (note != 0 && reg_write_twice(REG_NOTE, 0) != ESP_OK) {
        ESP_LOGW(TAG, "note 0x%02X found and not cleared; ignored", note);
        return 0;
    }
    return note;
}

void pmic_pwr_times(uint16_t *long_ms, uint16_t *off_ms)
{
    *long_ms = s_pwr_long_ms;
    *off_ms  = s_pwr_off_ms;
}

/* IRQLEVEL: 1 s and three steps of 0.5 s. OFFLEVEL: 4 s and three of 2 s. */
static void pwr_times_read(void)
{
    uint8_t v;
    if (reg_read(REG_PWRKEY_TIMES, &v) != ESP_OK) {
        ESP_LOGW(TAG, "PWR key times did not read; taking them as %u and %u ms", s_pwr_long_ms,
                 s_pwr_off_ms);
        return;
    }
    s_pwr_long_ms = (uint16_t)(1000u + 500u * ((v >> PWRKEY_IRQLEVEL_SHIFT) & PWRKEY_LEVEL_MASK));
    s_pwr_off_ms  = (uint16_t)(4000u + 2000u * ((v >> PWRKEY_OFFLEVEL_SHIFT) & PWRKEY_LEVEL_MASK));
    ESP_LOGI(TAG, "PWR key: a long press after %u ms, power off after %u ms (0x27 = 0x%02X)",
             s_pwr_long_ms, s_pwr_off_ms, v);
}

esp_err_t pmic_init(pmic_status_t *out)
{
    if (s_done) {
        if (out != NULL) {
            *out = s_status;
        }
        return s_status.present ? ESP_OK : ESP_ERR_NOT_FOUND;
    }
    if (out != NULL) {
        *out = (pmic_status_t){0};
    }

    /* Halo has a handle on this chip too, for the PWR key and the battery.
     * The i2c_master driver serialises the two, transaction by transaction. */
    if (s_dev == NULL) {
        i2c_master_bus_handle_t bus;
        ESP_RETURN_ON_ERROR(board_i2c_bus(&bus), TAG, "no I2C bus");
        const i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address  = AXP2101_ADDR,
            .scl_speed_hz    = 100000,
        };
        ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &dev_cfg, &s_dev), TAG, "add axp2101");
    }

    uint8_t id = 0;
    if (reg_read(REG_CHIP_ID, &id) != ESP_OK) {
        ESP_LOGE(TAG, "AXP2101 did not answer at 0x%02X", AXP2101_ADDR);
        return ESP_ERR_NOT_FOUND;
    }
    if (id != CHIP_ID_A && id != CHIP_ID_B) {
        /* Refuse to write registers on a chip we have not identified. */
        ESP_LOGE(TAG, "unexpected chip id 0x%02X (want 0x%02X or 0x%02X); not writing", id,
                 CHIP_ID_A, CHIP_ID_B);
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "AXP2101 found, chip id 0x%02X", id);

    s_chip_ok = true;

    /* How the board was last switched on and off, for diag_reset_init().
     * Nothing here changes either register, and nothing could. And whether
     * the chip has switched the board on since the last start: its mark,
     * which is then cleared for the next start to find (pmic.h). If it does
     * not clear, the next start takes itself for a power-on as well.
     *
     * Once per start, whatever becomes of the rest of this function: a
     * second call (the state machine's, after this one failed further down)
     * would find the mark already cleared, and call a power-on none. */
    uint8_t on = 0, off = 0, irq0 = 0;
    if (!s_sources_read && reg_read_twice(REG_PWRON_STS, &on) == ESP_OK &&
        reg_read_twice(REG_PWROFF_STS, &off) == ESP_OK && reg_read_twice(REG_IRQ_EN0, &irq0) == ESP_OK) {
        s_pwron_sts    = on;
        s_pwroff_sts   = off;
        s_switched_on  = (irq0 & IRQ_EN0_MARK) != 0;
        s_sources_read = true;
        if (s_switched_on && reg_write_twice(REG_IRQ_EN0, irq0 & (uint8_t)~IRQ_EN0_MARK) != ESP_OK) {
            ESP_LOGW(TAG, "the power-on mark (0x40 bit 0) did not clear");
        }
    }

    /* The interrupt sources nobody reads, off, and their flags cleared, so
     * that the chip lets its interrupt line go. Behind the mark, whose bit it
     * writes back as it reads it, and ahead of everything below that can
     * give up: at every start that finds the chip, and again at the state
     * machine's call if this one fails further down, which finishes
     * whatever a step here could not. */
    irq_line_release();

    dump_rails("before");

    /* Two of the writes made here to what the chip does, with the interrupt
     * line's above and the PWR key's times below. (The others are to what it
     * only keeps: the power-on mark, and pmic_note()'s spare byte.) ALDO1 =
     * 3.3 V, then enable it. Voltage
     * first, so the rail never comes up at the wrong level. Halo has just
     * switched ALDO1 off (see pmic.h), so "before" shows it off and the enable
     * is a real write on every boot, not a formality. */
    const uint8_t code = aldo_mv_to_code(3300); /* == 0x1C */
    ESP_RETURN_ON_ERROR(reg_update(REG_ALDO1_VOL, ALDO_VOL_MASK, code), TAG, "set ALDO1 voltage");
    ESP_RETURN_ON_ERROR(reg_update(REG_LDO_ONOFF0, 0x00, ALDO1_EN_BIT), TAG, "enable ALDO1");

    /* The last: how long the PWR key takes. Holding it powers
     * the board off, in the chip itself: after 4 s now, not the chip's own 6.
     * And a press stops being a tap (Undo) after 1 s instead of 1.5, which is
     * when the screen starts its countdown to that power-off (ui_off.h): three
     * of the four seconds are then visibly a hold, with a way out. ONLEVEL,
     * the press that powers the board on, stays as it is. Only these four bits
     * change. If the write fails the chip keeps its times, and the read-back
     * below is what the screen goes by. */
    _Static_assert(PMIC_PWR_LONG_MS >= 1000 && PMIC_PWR_LONG_MS <= 2500 && PMIC_PWR_LONG_MS % 500 == 0,
                   "IRQLEVEL is 1 to 2.5 s in steps of 0.5");
    _Static_assert(PMIC_PWR_OFF_MS >= 4000 && PMIC_PWR_OFF_MS <= 10000 && PMIC_PWR_OFF_MS % 2000 == 0,
                   "OFFLEVEL is 4 to 10 s in steps of 2");
    const uint8_t levels = (uint8_t)((((PMIC_PWR_LONG_MS - 1000) / 500) << PWRKEY_IRQLEVEL_SHIFT) |
                                     (((PMIC_PWR_OFF_MS - 4000) / 2000) << PWRKEY_OFFLEVEL_SHIFT));
    if (reg_update(REG_PWRKEY_TIMES,
                   (PWRKEY_LEVEL_MASK << PWRKEY_IRQLEVEL_SHIFT) | (PWRKEY_LEVEL_MASK << PWRKEY_OFFLEVEL_SHIFT),
                   levels) != ESP_OK) {
        ESP_LOGW(TAG, "PWR key times not set; the chip keeps its own");
    }
    pwr_times_read();

    dump_rails("after");

    uint8_t ldo = 0, vol = 0;
    ESP_RETURN_ON_ERROR(reg_read(REG_LDO_ONOFF0, &ldo), TAG, "verify enable");
    ESP_RETURN_ON_ERROR(reg_read(REG_ALDO1_VOL, &vol), TAG, "verify voltage");

    s_status = (pmic_status_t){
        .present  = true,
        .chip_id  = id,
        .aldo1_on = (ldo & ALDO1_EN_BIT) != 0,
        .aldo1_mv = aldo_code_to_mv(vol),
    };
    s_done = true;
    if (out != NULL) {
        *out = s_status;
    }
    ESP_LOGI(TAG, "ALDO1 (codec + mic analog): %s @ %u mV",
             (ldo & ALDO1_EN_BIT) ? "on" : "OFF", aldo_code_to_mv(vol));

    (void)ALDO_VOL_RESERVED; /* documented above; reg_update preserves it via clear_mask */
    return ESP_OK;
}

