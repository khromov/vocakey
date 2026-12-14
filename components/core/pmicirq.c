#include "core/pmicirq.h"

#define REG_ENABLE 0x40
#define REG_FLAGS  0x48
#define REGS       3

/* Per register pair: the enable bits that are somebody's and are written
 * back as read, and the flags that somebody reads and clears. The mark is in
 * the first list only: its enable bit is pmic.c's, its flag is nobody's. */
static const uint8_t ENABLE_KEPT[REGS] = {PMICIRQ_MARK, PMICIRQ_KEY, 0x00};
static const uint8_t FLAGS_READ[REGS]  = {0x00, PMICIRQ_KEY, 0x00};

_Static_assert(PMICIRQ_STEPS == 2 * REGS, "a step for each enable register, then one for each flag register");

uint8_t pmicirq_reg(unsigned step)
{
    if (step < REGS) {
        return (uint8_t)(REG_ENABLE + step);
    }
    if (step < PMICIRQ_STEPS) {
        return (uint8_t)(REG_FLAGS + (step - REGS));
    }
    return 0;
}

bool pmicirq_write(unsigned step, uint8_t found, uint8_t *val)
{
    if (step < REGS) {
        *val = found & ENABLE_KEPT[step];
        return *val != found;
    }
    if (step < PMICIRQ_STEPS) {
        *val = found & (uint8_t)~FLAGS_READ[step - REGS];
        return *val != 0;
    }
    return false;
}

void pmicirq_step(const pmicirq_bus_t *bus, unsigned step, pmicirq_step_t *out)
{
    if (step >= PMICIRQ_STEPS) {
        return;
    }
    const bool enable = step < REGS;
    const uint8_t reg = pmicirq_reg(step);
    *out              = (pmicirq_step_t){.reg = reg, .result = PMICIRQ_NO_READ};

    uint8_t found;
    if (!bus->read(bus->ctx, reg, &found)) {
        return;
    }
    out->found = out->now = found;
    uint8_t val;
    if (!pmicirq_write(step, found, &val)) {
        out->result = PMICIRQ_AS_IS;
        return;
    }

    /* Somebody's bits go back as they were read. A register that has any is
     * read once more first, and left alone unless it reads the same. */
    if (enable && ENABLE_KEPT[step] != 0) {
        uint8_t again;
        if (!bus->read(bus->ctx, reg, &again) || again != found) {
            return;
        }
    }

    if (!bus->write(bus->ctx, reg, val)) {
        out->result = PMICIRQ_NO_WRITE;
        return;
    }
    out->wrote  = val;
    out->result = PMICIRQ_NO_PROOF;
    uint8_t now;
    if (!bus->read(bus->ctx, reg, &now)) {
        return;
    }
    if (enable && now != val) {
        /* Not what was written, somebody's bits perhaps among it: once more. */
        (void)bus->write(bus->ctx, reg, val);
        if (!bus->read(bus->ctx, reg, &now)) {
            return;
        }
    }
    out->now    = now;
    out->result = (enable ? now == val : (now & val) == 0) ? PMICIRQ_DONE : PMICIRQ_STUCK;
}

void pmicirq_release(const pmicirq_bus_t *bus, pmicirq_step_t out[PMICIRQ_STEPS])
{
    for (unsigned n = 0; n < PMICIRQ_STEPS; n++) {
        pmicirq_step(bus, n, &out[n]);
    }
}
