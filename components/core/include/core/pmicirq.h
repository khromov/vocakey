/* The AXP2101's interrupt line, let go of at every start.
 *
 * The power chip has three interrupt enable registers, 0x40-0x42, and three
 * flag registers, 0x48-0x4A, with a source's flag at the place of its enable
 * bit: 23 sources and one reserved bit. A flag is cleared by writing 1 to it,
 * and some also clear when the opposite event comes (USB power out clears
 * "in", charging started clears "done"). The chip's IRQ pin is open-drain.
 *
 * What the datasheet says of the pin ("AXP2101 Single Cell NVDC PMU" v1.4,
 * 6.12.1, and the tables of REG 40 to REG 4A, 6.13.2.40 to 6.13.2.45): when
 * an event occurs and its enable bit is 1, its flag is set and the pin is
 * pulled down, and the host writes 1 to the flag. It does not say what a flag
 * does once its source is switched off, nor whether a source that is off
 * still sets its flag. On the one board looked at, a source that is off
 * still set its flag, and the flag pulled the pin only while its source was
 * on: a flag that comes back after a start does not hold the line.
 * XPowersLib's XPowersParams.hpp has the same bits:
 *
 *        0x40 / 0x48                0x41 / 0x49            0x42 / 0x4A
 *   7  charge under level 2       USB power, in          the watchdog (off)
 *   6  charge under level 1       USB power, out         an LDO over-current
 *   5  the gauge's watchdog       a battery, in          reserved
 *   4  the gauge, a new percent   a battery, out         charging done
 *   3  battery hot, charging      PWR, a short press     charging started
 *   2  battery cold, charging     PWR, a long press      the chip hot
 *   1  battery hot, in use        PWR, down (off)        the charger's timer
 *   0  battery cold, in use       PWR, up (off)          battery over-voltage
 *
 * The chip switches the board on with 20 of the 23 enabled (0xFF, 0xFC,
 * 0x5F: all but the three marked off), and puts the enables back so at every
 * power-on. Most of the flags it keeps for as long as it has a battery or USB
 * power, through the board being switched off.
 *
 * The reserved bit, 0x42 and 0x4A bit 5, is read-only 0 in the datasheet;
 * XPowersLib calls it the battery switch's over-current. On the one board
 * looked at its enable read 0, its flag read 1, and the flag cleared when 1
 * was written to it. So it is written like the others, and read back like
 * them: on a chip where it stays set and holds the line by itself, nothing
 * here lets the line go.
 *
 * On this board the pin ends at an input of the IO expander, pulled up
 * through 10 kOhm. Nothing is told when it goes low, and only the PWR key's
 * four flags are ever read and cleared (Halo, which polls 0x49). So any other
 * flag, once set, held the line low from then on: one cable plugged in was
 * enough, since one of "in" and "out" is set ever after. A line held low
 * draws 0.2 to 0.3 mA through that resistor (by the voltage of the chip's RTC
 * supply, which it is pulled up to), for nothing. At the cable, the one
 * board measured drew about 2 mW less with the line let go
 * (docs/hardware.md).
 *
 * So pmic.c runs pmicirq_release() at every start: six steps, one register
 * each, the enables first and then the flags, so that no source is still
 * enabled behind the clearing of its flag.
 *
 * Two things in these registers are somebody's. They are written back as
 * they were read, never changed:
 *
 *   PMICIRQ_MARK, bit 0 of 0x40: pmic.c's mark that the chip has switched
 *   the board on (pmic.h), which pmic.c reads and clears itself, before this.
 *   Its flag, bit 0 of 0x48, is nobody's and is cleared with the rest: the
 *   source was enabled from the power-on until the mark was cleared.
 *
 *   PMICIRQ_KEY, bits 3:0 of 0x41 and of 0x49: the PWR key's four sources,
 *   which Halo enables once, in ui_init(), and their flags, which Halo reads
 *   and clears. Writing 0 to a flag leaves it, so 0x49 is only ever written
 *   with those four as 0: a flag cleared here would be a press lost.
 *
 * Pure: no hardware in here. The chip is reached through the two functions
 * of a pmicirq_bus_t, which pmic.c gives it. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PMICIRQ_MARK 0x01
#define PMICIRQ_KEY  0x0F

#define PMICIRQ_STEPS 6

/* The register that step n (0 to PMICIRQ_STEPS - 1) reads, and may then
 * write: 0x40, 0x41, 0x42, then 0x48, 0x49, 0x4A. 0 for any other n. */
uint8_t pmicirq_reg(unsigned step);

/* What step n writes to its register, given what it has read there. False:
 * nothing, the register is as it should be (and for an n that is no step).
 *
 * An enable register gets what it had without the sources nobody reads. A
 * flag register gets the flags found set that nobody reads, which clears
 * exactly those. Either way *val has no bit that found has not: no step can
 * switch a source on. */
bool pmicirq_write(unsigned step, uint8_t found, uint8_t *val);

/* One register of the chip read into *val, or val written to it. False: the
 * transfer failed (after whatever retries the caller makes). */
typedef struct {
    bool (*read)(void *ctx, uint8_t reg, uint8_t *val);
    bool (*write)(void *ctx, uint8_t reg, uint8_t val);
    void *ctx;
} pmicirq_bus_t;

typedef enum {
    PMICIRQ_AS_IS = 0, /* read, and nothing to write */
    PMICIRQ_DONE,      /* written, and read back as it should be */
    PMICIRQ_NO_READ,   /* it did not read, or not the same twice: not written */
    PMICIRQ_NO_WRITE,  /* the write failed */
    PMICIRQ_NO_PROOF,  /* written, but it did not read back */
    PMICIRQ_STUCK,     /* written, and read back otherwise: an enable register not as
                        * written, or a flag that was written 1 still set */
} pmicirq_result_t;

/* What became of one step. found: the register as read first (not after
 * PMICIRQ_NO_READ). wrote: what was written, if anything was. now: the
 * register as last read, after the write if one was made: only after
 * PMICIRQ_AS_IS, PMICIRQ_DONE and PMICIRQ_STUCK. After the other three what
 * the register holds is not known. */
typedef struct {
    uint8_t reg;
    uint8_t found, wrote, now;
    uint8_t result; /* pmicirq_result_t */
} pmicirq_step_t;

/* Step n on the chip behind bus: read the register, write what
 * pmicirq_write() says if anything, and read it back.
 *
 * Before 0x40 or 0x41 is written, it is read a second time, and written only
 * if both reads agree: what is written back to the mark's bit and the PWR
 * key's four is what was read there, and a misread one would switch a key
 * source off until the next start. After the write, an enable register that
 * does not read back as written is written once more. A flag register is
 * written once; what then still reads as set is reported, not written again.
 *
 * A step that fails leaves its register as it was, as far as its writes
 * went, and says so in *out. Nothing is done for an n that is no step. */
void pmicirq_step(const pmicirq_bus_t *bus, unsigned step, pmicirq_step_t *out);

/* The PMICIRQ_STEPS steps, in order, each whatever became of the ones
 * before it. */
void pmicirq_release(const pmicirq_bus_t *bus, pmicirq_step_t out[PMICIRQ_STEPS]);

#ifdef __cplusplus
}
#endif
