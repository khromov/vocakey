#include "core/pmicirq.h"
#include "test_util.h"

/* A stand-in for the AXP2101's six interrupt registers and its IRQ pin, which
 * pmicirq_release() is run on through the same two functions pmic.c gives it
 * for the real chip.
 *
 * The datasheet says a flag is set when "the events occur and their IRQ
 * enabled bits are set", and that the pin is then pulled down. It does not
 * say what a flag does once its source is switched off. So the chip is stood
 * in for both ways, and the steps have to let the line go in each:
 *
 *   GATED_FLAG  a flag is set only while its source is enabled, and any flag
 *               that is set holds the line low, its source enabled or not.
 *               Switching sources off is then not enough: the flags must be
 *               cleared too, and after it.
 *   GATED_PIN   a flag is set whether its source is enabled or not, and the
 *               line is low while a flag of an enabled source is set. Here a
 *               flag can come back at any time, and must not matter.
 *
 * (A chip whose flags were set and whose pin was pulled with every source
 * off could not be kept quiet by anything done once at a start. The one
 * board looked at is not that one: it is GATED_PIN, docs/hardware.md.)
 *
 * And 0x4A bit 5, which the datasheet reserves as read-only and whose enable
 * bit always reads 0: on the one board looked at it read 1 and cleared when 1
 * was written (ro5 false). With ro5 it is as the datasheet has it, and a 1
 * written leaves it. */
enum { GATED_FLAG, GATED_PIN };

enum { W_MAX = 16, NEVER = -1 };

typedef struct {
    int kind;
    bool ro5;
    uint8_t en[3], st[3];
    uint8_t sticky[3]; /* enable bits that take no 0: for a register that does not read back as written */

    unsigned transfers, reads, writes; /* so far; a failed one counts */
    uint8_t wreg[W_MAX], wval[W_MAX];  /* the writes that reached the chip */
    unsigned landed;
    bool stray; /* something outside the six registers was read or written */

    unsigned long fail; /* bit k: transfer k fails */
    bool fail_lands;    /* ...and if it is a write, the chip has taken it all the same */
    int misread_at;     /* read number k succeeds with its value xor misread */
    uint8_t misread;
    int miswrite_at;    /* write number k succeeds, and the chip gets its value xor miswrite */
    uint8_t miswrite;
    int ev_at; /* just before transfer k (or after the last, if there are fewer): an event of... */
    unsigned ev_reg;
    uint8_t ev_bits; /* ...these sources of register pair ev_reg */
} chip_t;

static chip_t chip(int kind, bool ro5, uint8_t e0, uint8_t e1, uint8_t e2, uint8_t s0, uint8_t s1, uint8_t s2)
{
    return (chip_t){.kind        = kind,
                    .ro5         = ro5,
                    .en          = {e0, e1, e2},
                    .st          = {s0, s1, s2},
                    .misread_at  = NEVER,
                    .miswrite_at = NEVER,
                    .ev_at       = NEVER};
}

/* The events of these sources happen (reg 0 to 2: 0x40/0x48 and so on). */
static void chip_event(chip_t *c, unsigned reg, uint8_t bits)
{
    c->st[reg] |= c->kind == GATED_FLAG ? (uint8_t)(bits & c->en[reg]) : bits;
}

static bool chip_low(const chip_t *c)
{
    for (unsigned i = 0; i < 3; i++) {
        if (c->kind == GATED_FLAG ? c->st[i] != 0 : (c->st[i] & c->en[i]) != 0) {
            return true;
        }
    }
    return false;
}

static void chip_set(chip_t *c, uint8_t reg, uint8_t v)
{
    if (c->landed < W_MAX) {
        c->wreg[c->landed] = reg;
        c->wval[c->landed] = v;
    }
    c->landed++;
    if (reg >= 0x40 && reg <= 0x42) {
        const unsigned i = reg - 0x40u;
        if (i == 2) {
            v &= (uint8_t)~0x20; /* the reserved bit has no enable to write */
        }
        c->en[i] = v | (uint8_t)(c->en[i] & c->sticky[i]);
    } else if (reg >= 0x48 && reg <= 0x4A) {
        if (reg == 0x4A && c->ro5) {
            v &= (uint8_t)~0x20;
        }
        c->st[reg - 0x48] &= (uint8_t)~v; /* 1 clears, 0 leaves */
    } else {
        c->stray = true;
    }
}

/* What every transfer begins with: the event that is due, and whether this one fails. */
static bool chip_transfer_fails(chip_t *c)
{
    const unsigned k = c->transfers++;
    if (c->ev_at != NEVER && (unsigned)c->ev_at == k) {
        chip_event(c, c->ev_reg, c->ev_bits);
        c->ev_at = NEVER;
    }
    return k < 8 * sizeof(c->fail) && ((c->fail >> k) & 1) != 0;
}

static bool chip_read(void *ctx, uint8_t reg, uint8_t *v)
{
    chip_t *c = ctx;
    const bool failed  = chip_transfer_fails(c);
    const unsigned num = c->reads++;
    if (failed) {
        return false;
    }
    if (reg >= 0x40 && reg <= 0x42) {
        *v = c->en[reg - 0x40];
    } else if (reg >= 0x48 && reg <= 0x4A) {
        *v = c->st[reg - 0x48];
    } else {
        c->stray = true;
        return false;
    }
    if (c->misread_at != NEVER && (unsigned)c->misread_at == num) {
        *v ^= c->misread;
    }
    return true;
}

static bool chip_write(void *ctx, uint8_t reg, uint8_t v)
{
    chip_t *c = ctx;
    const bool failed  = chip_transfer_fails(c);
    const unsigned num = c->writes++;
    if (c->miswrite_at != NEVER && (unsigned)c->miswrite_at == num) {
        v ^= c->miswrite;
    }
    if (!failed || c->fail_lands) {
        chip_set(c, reg, v);
    }
    return !failed;
}

/* A start: pmicirq_release() on the chip, as pmic.c's irq_line_release() runs
 * it. An event still due after the last transfer happens then. */
static void run(chip_t *c, pmicirq_step_t out[PMICIRQ_STEPS])
{
    const pmicirq_bus_t bus = {.read = chip_read, .write = chip_write, .ctx = c};
    pmicirq_step_t mine[PMICIRQ_STEPS];
    c->transfers = c->reads = c->writes = c->landed = 0;
    pmicirq_release(&bus, out ? out : mine);
    if (c->ev_at != NEVER) {
        chip_event(c, c->ev_reg, c->ev_bits);
        c->ev_at = NEVER;
    }
}

/* The same steps with the flags' before the enables': what the order is for. */
static void run_flags_first(chip_t *c)
{
    static const unsigned order[PMICIRQ_STEPS] = {3, 4, 5, 0, 1, 2};
    const pmicirq_bus_t bus = {.read = chip_read, .write = chip_write, .ctx = c};
    c->transfers = c->reads = c->writes = c->landed = 0;
    for (unsigned i = 0; i < PMICIRQ_STEPS; i++) {
        pmicirq_step_t out;
        pmicirq_step(&bus, order[i], &out);
    }
    if (c->ev_at != NEVER) {
        chip_event(c, c->ev_reg, c->ev_bits);
        c->ev_at = NEVER;
    }
}

/* What each register is left holding when all went well: only what is
 * somebody's. Enables 0x40-0x42, then flags 0x48-0x4A. */
static const uint8_t LEFT[PMICIRQ_STEPS] = {PMICIRQ_MARK, PMICIRQ_KEY, 0x00, 0x00, PMICIRQ_KEY, 0x00};

static uint8_t chip_reg(const chip_t *c, unsigned n) { return n < 3 ? c->en[n] : c->st[n - 3]; }

TEST_MAIN("pmicirq", {
    /* --- the six registers, the enables before the flags --- */
    {
        static const uint8_t want[PMICIRQ_STEPS] = {0x40, 0x41, 0x42, 0x48, 0x49, 0x4A};
        for (unsigned n = 0; n < PMICIRQ_STEPS; n++) {
            CHECK_EQ_INT(pmicirq_reg(n), want[n]);
        }
        CHECK_EQ_INT(pmicirq_reg(PMICIRQ_STEPS), 0);
        CHECK_EQ_INT(pmicirq_reg(~0u), 0);
        uint8_t v = 0x5A;
        CHECK(!pmicirq_write(PMICIRQ_STEPS, 0xFF, &v));
        CHECK(!pmicirq_write(~0u, 0xFF, &v));
        CHECK_EQ_INT(v, 0x5A);
        /* No step, nothing done: not a transfer, and the report not touched */
        chip_t c = chip(GATED_FLAG, false, 0xFE, 0xFF, 0x5F, 0x10, 0xA0, 0x30);
        const pmicirq_bus_t bus = {.read = chip_read, .write = chip_write, .ctx = &c};
        pmicirq_step_t out = {.reg = 0x77, .result = 0x66};
        pmicirq_step(&bus, PMICIRQ_STEPS, &out);
        CHECK_EQ_INT(c.transfers, 0);
        CHECK_EQ_INT(out.reg, 0x77);
        CHECK_EQ_INT(out.result, 0x66);
    }

    /* --- what to write: every step, every value found --- */
    {
        int adds = 0, wrong = 0, idle = 0, again = 0;
        for (unsigned n = 0; n < PMICIRQ_STEPS; n++) {
            for (unsigned f = 0; f < 256; f++) {
                const bool flags = n >= 3;
                uint8_t v = 0xEE;
                const bool w = pmicirq_write(n, (uint8_t)f, &v);
                const uint8_t after = !w ? (uint8_t)f : flags ? (uint8_t)(f & ~v) : v;
                if (w && (v & ~f)) adds++;               /* a bit that was not found: a source switched on */
                if (after != (f & LEFT[n])) wrong++;     /* the others gone, somebody's as found */
                if (w == (after == f)) idle++;           /* a write exactly when it changes something */
                uint8_t v2;
                if (pmicirq_write(n, after, &v2)) again++; /* done once is done */
            }
        }
        CHECK_EQ_INT(adds, 0);
        CHECK_EQ_INT(wrong, 0);
        CHECK_EQ_INT(idle, 0);
        CHECK_EQ_INT(again, 0);
    }
    /* The mark is the enable bit, and stays for pmic.c: set if its clearing failed, clear if it worked */
    {
        uint8_t v;
        CHECK(pmicirq_write(0, 0xFF, &v));
        CHECK_EQ_INT(v, 0x01);
        CHECK(pmicirq_write(0, 0xFE, &v));
        CHECK_EQ_INT(v, 0x00);
        CHECK(!pmicirq_write(0, 0x01, &v));
        CHECK(!pmicirq_write(0, 0x00, &v));
        /* Its flag is nobody's */
        CHECK(pmicirq_write(3, 0x01, &v));
        CHECK_EQ_INT(v, 0x01);
    }
    /* The PWR key's four enables as found, whichever of them are on: Halo's four, the chip's own two, none */
    {
        uint8_t v;
        CHECK(pmicirq_write(1, 0xFF, &v));
        CHECK_EQ_INT(v, 0x0F);
        CHECK(pmicirq_write(1, 0xFC, &v));
        CHECK_EQ_INT(v, 0x0C);
        CHECK(pmicirq_write(1, 0xF0, &v));
        CHECK_EQ_INT(v, 0x00);
        CHECK(!pmicirq_write(1, 0x0F, &v));
        /* A press waiting for Halo is not touched: only the cable's and the battery's flags go */
        CHECK(pmicirq_write(4, 0xA8, &v));
        CHECK_EQ_INT(v, 0xA0);
        CHECK(!pmicirq_write(4, 0x0F, &v));
        CHECK(!pmicirq_write(4, 0x04, &v));
    }

    /* --- the board as the survey found it: 0x40-0x42 = FE FF 5F, 0x48-0x4A = 10 A0 30, the line low,
     *     and the reserved flag cleared by the 1 written to it, as it did there --- */
    for (int kind = GATED_FLAG; kind <= GATED_PIN; kind++) {
        chip_t c = chip(kind, false, 0xFE, 0xFF, 0x5F, 0x10, 0xA0, 0x30);
        pmicirq_step_t s[PMICIRQ_STEPS];
        CHECK(chip_low(&c));
        run(&c, s);
        CHECK(!chip_low(&c));
        static const uint8_t reg[6]   = {0x40, 0x41, 0x42, 0x48, 0x49, 0x4A};
        static const uint8_t found[6] = {0xFE, 0xFF, 0x5F, 0x10, 0xA0, 0x30};
        static const uint8_t wrote[6] = {0x00, 0x0F, 0x00, 0x10, 0xA0, 0x30};
        static const uint8_t now[6]   = {0x00, 0x0F, 0x00, 0x00, 0x00, 0x00};
        CHECK_EQ_INT(c.landed, 6);
        for (unsigned i = 0; i < 6; i++) {
            CHECK_EQ_INT(chip_reg(&c, i), now[i]);
            CHECK_EQ_INT(c.wreg[i], reg[i]);
            CHECK_EQ_INT(c.wval[i], wrote[i]);
            /* The report: found, written, and as read back */
            CHECK_EQ_INT(s[i].reg, reg[i]);
            CHECK_EQ_INT(s[i].result, PMICIRQ_DONE);
            CHECK_EQ_INT(s[i].found, found[i]);
            CHECK_EQ_INT(s[i].wrote, wrote[i]);
            CHECK_EQ_INT(s[i].now, now[i]);
        }
        /* 0x40 and 0x41 read twice before their write; every write read back */
        CHECK_EQ_INT(c.reads, 14);
        CHECK(!c.stray);

        /* The next start, the rails up in between: six reads, nothing to write */
        run(&c, s);
        CHECK_EQ_INT(c.writes, 0);
        CHECK_EQ_INT(c.reads, 6);
        for (unsigned i = 0; i < 6; i++) {
            CHECK_EQ_INT(s[i].result, PMICIRQ_AS_IS);
            CHECK_EQ_INT(s[i].found, now[i]);
            CHECK_EQ_INT(s[i].now, now[i]);
        }
        CHECK(!chip_low(&c));

        /* A cable out and in, charging, a new percent: the line stays up, and
         * a start after it has at most flags to clear */
        chip_event(&c, 0, 0x10);
        chip_event(&c, 1, 0xC0);
        chip_event(&c, 2, 0x18);
        CHECK(!chip_low(&c));
        run(&c, NULL);
        CHECK(!chip_low(&c));
        CHECK_EQ_INT(c.writes, kind == GATED_FLAG ? 0 : 3);
        CHECK_EQ_INT(c.en[1], 0x0F);

        /* A power-on: the chip has its enables back (Halo adds the key's two
         * edges, pmic.c takes the mark), and the flags of the cable that
         * switched it on */
        c = chip(kind, false, 0xFF, 0xFC, 0x5F, 0x00, 0x00, 0x00);
        chip_event(&c, 1, 0xA0);
        chip_event(&c, 2, 0x08);
        c.en[1] |= PMICIRQ_KEY;
        c.en[0] &= (uint8_t)~PMICIRQ_MARK;
        CHECK(chip_low(&c));
        run(&c, NULL);
        CHECK(!chip_low(&c));
        CHECK_EQ_INT(c.en[0], 0x00);
        CHECK_EQ_INT(c.en[1], 0x0F);
        CHECK_EQ_INT(c.en[2], 0x00);
    }

    /* --- the same board with the reserved flag as the datasheet has it, read-only: it stays, the
     *     report says so, and whether the line is let go is the chip's to say --- */
    for (int kind = GATED_FLAG; kind <= GATED_PIN; kind++) {
        chip_t c = chip(kind, true, 0xFE, 0xFF, 0x5F, 0x10, 0xA0, 0x30);
        pmicirq_step_t s[PMICIRQ_STEPS];
        for (int start = 0; start < 2; start++) {
            run(&c, s);
            /* Everything else is done all the same */
            CHECK_EQ_INT(c.en[0], 0x00);
            CHECK_EQ_INT(c.en[1], 0x0F);
            CHECK_EQ_INT(c.en[2], 0x00);
            CHECK_EQ_INT(c.st[0], 0x00);
            CHECK_EQ_INT(c.st[1], 0x00);
            CHECK_EQ_INT(c.st[2], 0x20);
            for (unsigned i = 0; i < 5; i++) {
                CHECK_EQ_INT(s[i].result, start == 0 ? PMICIRQ_DONE : PMICIRQ_AS_IS);
            }
            /* Read back, not assumed: still set, and written once a start, not again and again */
            CHECK_EQ_INT(s[5].result, PMICIRQ_STUCK);
            CHECK_EQ_INT(s[5].found, start == 0 ? 0x30 : 0x20);
            CHECK_EQ_INT(s[5].wrote, start == 0 ? 0x30 : 0x20);
            CHECK_EQ_INT(s[5].now, 0x20);
            CHECK_EQ_INT(c.writes, start == 0 ? 6 : 1);
            /* Its enable bit reads 0. If the pin goes by enables the line is let go; if a set
             * flag holds it whatever its enable, it is held, and this start saved nothing */
            CHECK_EQ_INT(chip_low(&c), kind == GATED_FLAG);
        }
    }

    /* --- the PWR key still works: its flags pull the line and wait for Halo --- */
    for (int kind = GATED_FLAG; kind <= GATED_PIN; kind++) {
        chip_t c = chip(kind, false, 0xFE, 0xFF, 0x5F, 0x10, 0xA0, 0x30);
        pmicirq_step_t s[PMICIRQ_STEPS];
        chip_event(&c, 1, 0x09); /* pressed and let go before the start got here: a short press and an edge */
        run(&c, s);
        CHECK_EQ_INT(c.st[1], 0x09);
        CHECK_EQ_INT(s[4].result, PMICIRQ_DONE); /* the flags written are clear; the press is not its business */
        CHECK_EQ_INT(s[4].wrote, 0xA0);
        CHECK_EQ_INT(s[4].now, 0x09);
        CHECK(chip_low(&c));
        chip_set(&c, 0x49, 0x09); /* Halo's poll */
        CHECK(!chip_low(&c));
        /* And every later press: enabled, so set whichever way the chip works */
        for (unsigned b = 0; b < 4; b++) {
            chip_event(&c, 1, (uint8_t)(1u << b));
            CHECK_EQ_INT(c.st[1], 1u << b);
            CHECK(chip_low(&c));
            chip_set(&c, 0x49, (uint8_t)(1u << b));
            CHECK(!chip_low(&c));
        }
    }

    /* --- an event of any other source at any moment of the start, between any two transfers: the
     *     line ends up let go --- */
    {
        int low = 0, enables = 0, left_set = 0, order_matters = 0, moments = 0;
        for (int kind = GATED_FLAG; kind <= GATED_PIN; kind++) {
            for (int at = 0; at <= 24; at++) {
                for (unsigned reg = 0; reg < 3; reg++) {
                    for (unsigned b = 0; b < 8; b++) {
                        if (reg == 1 && b < 4) continue; /* the key's: above */
                        chip_t c  = chip(kind, false, 0xFE, 0xFF, 0x5F, 0x10, 0xA0, 0x30);
                        c.ev_at   = at;
                        c.ev_reg  = reg;
                        c.ev_bits = (uint8_t)(1u << b);
                        run(&c, NULL);
                        if ((int)c.transfers > moments) moments = (int)c.transfers;
                        if (chip_low(&c)) low++;
                        if (c.en[0] != 0x00 || c.en[1] != 0x0F || c.en[2] != 0x00) enables++;
                        if (kind == GATED_FLAG && (c.st[0] | c.st[1] | c.st[2])) left_set++;

                        /* The same with the flags cleared first: a source still
                         * enabled behind its flag's clearing sets it again, and
                         * nothing clears it after */
                        chip_t m  = chip(kind, false, 0xFE, 0xFF, 0x5F, 0x10, 0xA0, 0x30);
                        m.ev_at   = at;
                        m.ev_reg  = reg;
                        m.ev_bits = (uint8_t)(1u << b);
                        run_flags_first(&m);
                        if (chip_low(&m)) order_matters++;
                    }
                }
            }
        }
        CHECK_EQ_INT(low, 0);
        CHECK_EQ_INT(enables, 0);
        CHECK_EQ_INT(left_set, 0);
        CHECK(order_matters > 0);
        CHECK_EQ_INT(moments, 20); /* every moment was among the 0 to 24 tried */
    }

    /* --- transfers that fail, in every combination: nothing is made worse, and the report is true --- */
    {
        int on = 0, key = 0, mark = 0, flag_new = 0, half = 0, undone = 0, stray = 0, low = 0, lied = 0, most = 0;
        for (int kind = GATED_FLAG; kind <= GATED_PIN; kind++) {
            for (int lands = 0; lands < 2; lands++) {
                for (unsigned long fail = 0; fail < 1ul << 20; fail++) {
                    /* The mark still set (its own clearing failed too), a press waiting */
                    chip_t c       = chip(kind, false, 0xFF, 0xFF, 0x5F, 0x11, 0xA9, 0x30);
                    const chip_t b = c;
                    pmicirq_step_t s[PMICIRQ_STEPS];
                    c.fail       = fail;
                    c.fail_lands = lands != 0;
                    run(&c, s);
                    if ((int)c.transfers > most) most = (int)c.transfers;
                    const bool clean = (fail & ((1ul << c.transfers) - 1)) == 0;
                    for (unsigned n = 0; n < PMICIRQ_STEPS; n++) {
                        const uint8_t was = chip_reg(&b, n), is = chip_reg(&c, n), want = was & LEFT[n];
                        if ((is & ~was) && n < 3) on++; /* no source switched on */
                        if ((is & ~was) && n >= 3) flag_new++; /* no flag made */
                        /* A register is as it was, as every start before this left it, or done: never between */
                        if (is != was && is != want) half++;
                        const uint8_t r = s[n].result;
                        /* What the report says is so */
                        if (s[n].reg != pmicirq_reg(n)) lied++;
                        if (r != PMICIRQ_NO_READ && s[n].found != was) lied++;
                        if ((r == PMICIRQ_AS_IS || r == PMICIRQ_DONE || r == PMICIRQ_STUCK) && s[n].now != is) lied++;
                        if ((r == PMICIRQ_DONE || r == PMICIRQ_NO_PROOF) && is != want) lied++;
                        if (r == PMICIRQ_NO_READ && is != was) lied++;
                        if (r == PMICIRQ_NO_WRITE && !lands && is != was) lied++;
                        if (r == PMICIRQ_AS_IS || r == PMICIRQ_STUCK) lied++; /* this chip has work for every step, and takes it */
                        /* With nothing failed, every step is done */
                        if (clean && (r != PMICIRQ_DONE || is != want)) undone++;
                    }
                    if ((c.en[1] ^ b.en[1]) & PMICIRQ_KEY) key++;
                    if ((c.st[1] ^ b.st[1]) & PMICIRQ_KEY) key++;
                    if ((c.en[0] ^ b.en[0]) & PMICIRQ_MARK) mark++;
                    if (c.stray) stray++;
                    /* Nothing failed: only the press holds the line, until Halo has it
                     * (the mark's source is still enabled here, with no flag) */
                    if (clean) {
                        chip_set(&c, 0x49, 0x09);
                        if (chip_low(&c)) low++;
                    }
                }
            }
        }
        CHECK_EQ_INT(on, 0);
        CHECK_EQ_INT(flag_new, 0);
        CHECK_EQ_INT(half, 0);
        CHECK_EQ_INT(lied, 0);
        CHECK_EQ_INT(undone, 0);
        CHECK_EQ_INT(key, 0);
        CHECK_EQ_INT(mark, 0);
        CHECK_EQ_INT(stray, 0);
        CHECK_EQ_INT(low, 0);
        CHECK_EQ_INT(most, 20); /* the 20 bits tried cover every transfer */
    }

    /* --- a read that goes wrong and says nothing: any one read of a start, any wrong bits. The
     *     key's sources stay on, the mark stays, no press is lost, no source is switched on --- */
    {
        static const uint8_t starts[][6] = {
            {0xFE, 0xFF, 0x5F, 0x10, 0xA9, 0x30}, /* after a power-on, a press waiting */
            {0xFF, 0xFF, 0x5F, 0x11, 0xA0, 0x30}, /* the mark still set */
            {0xFF, 0xFC, 0x5F, 0x00, 0x04, 0x08}, /* Halo not started: the chip's own two key sources */
            {0x00, 0x0F, 0x00, 0x00, 0x08, 0x00}, /* a start with the rails up: nothing to do */
            {0x01, 0x0F, 0x00, 0x00, 0x00, 0x20},
        };
        int key = 0, mark = 0, on = 0, press = 0, cases = 0, caught = 0;
        for (unsigned i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
            const uint8_t *v = starts[i];
            for (int at = 0; at < 14; at++) {
                for (unsigned x = 1; x < 256; x++) {
                    chip_t c       = chip(GATED_FLAG, false, v[0], v[1], v[2], v[3], v[4], v[5]);
                    const chip_t b = c;
                    pmicirq_step_t s[PMICIRQ_STEPS];
                    c.misread_at = at;
                    c.misread    = (uint8_t)x;
                    run(&c, s);
                    if ((unsigned)at >= c.reads) continue; /* this start had no such read */
                    cases++;
                    if ((c.en[1] ^ b.en[1]) & PMICIRQ_KEY) key++;
                    if ((c.en[0] ^ b.en[0]) & PMICIRQ_MARK) mark++;
                    if ((c.st[1] ^ b.st[1]) & PMICIRQ_KEY) press++;
                    for (unsigned n = 0; n < 3; n++) {
                        if (c.en[n] & ~b.en[n]) on++;
                    }
                    if (s[0].result == PMICIRQ_NO_READ || s[1].result == PMICIRQ_NO_READ) caught++;
                }
            }
        }
        CHECK_EQ_INT(key, 0);
        CHECK_EQ_INT(mark, 0);
        CHECK_EQ_INT(press, 0);
        CHECK_EQ_INT(on, 0);
        CHECK(cases > 10000);
        CHECK(caught > 1000); /* 0x40 or 0x41 not reading the same twice: left alone */
    }

    /* --- a write to an enable register that arrives wrong: read back, and written once more --- */
    {
        int wrong = 0, cases = 0, twice = 0;
        for (int at = 0; at < 3; at++) {
            for (unsigned x = 1; x < 256; x++) {
                chip_t c = chip(GATED_FLAG, false, 0xFE, 0xFF, 0x5F, 0x10, 0xA9, 0x30);
                pmicirq_step_t s[PMICIRQ_STEPS];
                c.miswrite_at = at;
                c.miswrite    = (uint8_t)x;
                run(&c, s);
                cases++;
                /* 0x42's reserved bit takes no write: there the wrong bit never arrived */
                if (c.writes == 7) twice++;
                if (c.en[0] != 0x00 || c.en[1] != 0x0F || c.en[2] != 0x00) wrong++;
                if (c.st[0] != 0x00 || c.st[1] != 0x09 || c.st[2] != 0x00) wrong++;
                for (unsigned n = 0; n < PMICIRQ_STEPS; n++) {
                    if (s[n].result != PMICIRQ_DONE) wrong++;
                }
            }
        }
        CHECK_EQ_INT(wrong, 0);
        CHECK_EQ_INT(cases, 3 * 255);
        CHECK_EQ_INT(twice, 3 * 255 - 1);
    }
    /* An enable register that does not read back as written is written twice, not for ever, and
     * reported with what it reads; the other steps are done all the same */
    for (int kind = GATED_FLAG; kind <= GATED_PIN; kind++) {
        chip_t c = chip(kind, false, 0xFE, 0xFF, 0x5F, 0x10, 0xA0, 0x10);
        pmicirq_step_t s[PMICIRQ_STEPS];
        c.sticky[2] = 0x40;
        run(&c, s);
        CHECK_EQ_INT(s[2].result, PMICIRQ_STUCK);
        CHECK_EQ_INT(s[2].found, 0x5F);
        CHECK_EQ_INT(s[2].wrote, 0x00);
        CHECK_EQ_INT(s[2].now, 0x40);
        CHECK_EQ_INT(c.en[2], 0x40);
        CHECK_EQ_INT(c.writes, 7);
        for (unsigned n = 0; n < PMICIRQ_STEPS; n++) {
            if (n != 2) CHECK_EQ_INT(s[n].result, PMICIRQ_DONE);
        }
        CHECK_EQ_INT(c.en[0], 0x00);
        CHECK_EQ_INT(c.en[1], 0x0F);
        CHECK_EQ_INT(c.st[0] | c.st[1] | c.st[2], 0);
    }
})
