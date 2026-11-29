/*
 * test_adapter.c - Tests of the clock adapter.
 *
 * Written by
 *  Max A. Vilkki a.k.a. codise
 *
 * Ported from the HardSID USB driver of flipSID
 * (https://gitlab.com/dahliazone/c64/flipsid), by the same author.
 * The port was written with the help of Claude Opus 5.5 (Anthropic);
 * this note is about the code's origin, not a copyright claim.
 *
 * This file is part of libhardsidusb, distributed with VICE, the
 * Versatile Commodore Emulator. See README for copyright notice.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA
 *  02111-1307  USA.
 *
 */

/** \file   test_adapter.c
 * \brief   The clock adapter: exact tempo, rescaled frequencies, the write gap
 *
 * The tempo conversion is exact however the cycles arrive, frequency
 * registers are rescaled to the check values of flipSID's design, and two
 * writes are never closer than 6 device cycles, with the padding taken back
 * out of the delays after it. Ported from flipSID's
 * tests/sidout_clock_test.cpp; flipSID's PAL and NTSC are the exact
 * fractions 17,734,475 / 18 and 14,318,180 / 14 Hz, which reproduce its
 * vectors. VICE's integer clocks get tests of their own at the end.
 */

#include <stdint.h>

#include "hsusb_adapter.h"
#include "hsusb_test.h"

#define PAL_NUM     17734475ULL
#define PAL_DEN     18ULL
#define NTSC_NUM    14318180ULL
#define NTSC_DEN    14ULL
#define DEVICE_MHZ  1000000000ULL   /* 1 MHz in millihertz */

/* A register no pitch correction touches: voice 1's control register. */
#define REG_CONTROL 0x04
#define SOCKET      2

typedef enum clock_e { PAL, NTSC, VICE_PAL, VICE_NTSC } clock_t_;

static hsusb_adapter_t adapter_for(clock_t_ clock, hsusb_pitch_t pitch, uint64_t device_millihz)
{
    hsusb_adapter_t a;
    uint64_t num = PAL_NUM;
    uint64_t den = PAL_DEN;

    switch (clock) {
        case PAL:
            break;
        case NTSC:
            num = NTSC_NUM;
            den = NTSC_DEN;
            break;
        case VICE_PAL:
            num = 985248;
            den = 1;
            break;
        case VICE_NTSC:
            num = 1022730;
            den = 1;
            break;
    }
    memset(&a, 0, sizeof a);
    CHECK(hsusb_adapter_configure(&a, num, den, device_millihz, pitch));
    return a;
}

static hsusb_adapter_t pal(void)
{
    return adapter_for(PAL, HSUSB_PITCH_CORRECTED, DEVICE_MHZ);
}

/* One write the test expects to be a single op. */
static hsusb_op_t one_on(hsusb_adapter_t *a, uint64_t cycle, unsigned reg, unsigned value,
                         unsigned chip)
{
    hsusb_op_t ops[HSUSB_MAX_OPS_PER_WRITE];
    size_t count;

    memset(ops, 0, sizeof ops);
    count = hsusb_adapter_write(a, cycle, chip, SOCKET, reg, value, ops);
    CHECK_EQ(count, 1);
    return ops[0];
}

static hsusb_op_t one(hsusb_adapter_t *a, uint64_t cycle, unsigned reg, unsigned value)
{
    return one_on(a, cycle, reg, value, 0);
}

static int op_eq(hsusb_op_t op, hsusb_op_t want)
{
    return op.delay == want.delay && op.socket == want.socket && op.reg == want.reg
           && op.value == want.value && op.flags == want.flags;
}

/* A billion machine cycles (17 minutes) in steps of every size, some with a
 * write and some with only a filler. Returns the sum of the delays handed
 * out. */
static uint64_t run_a_billion(hsusb_adapter_t *a)
{
    const uint64_t total = 1000000000ULL;
    uint64_t delays = 0;
    uint64_t cycle = 0;
    uint32_t random = 12345;

    while (cycle < total) {
        uint64_t step;

        random = random * 1664525u + 1013904223u;
        /* From 1 cycle (a digi's rate and faster) to several frames. */
        step = (random >> 8) % 3 == 0 ? 1 + (random >> 12) % 60000 : 1 + (random >> 12) % 40;
        cycle = cycle + step > total ? total : cycle + step;
        if ((random >> 4) % 4 == 0) {
            hsusb_op_t filler;
            if (hsusb_adapter_fill(a, cycle, &filler)) {
                CHECK(!(filler.flags & HSUSB_OP_WRITE));
                delays += filler.delay;
            }
        } else {
            delays += one(a, cycle, REG_CONTROL, 0x11).delay;
        }
    }
    return delays;
}

HSUSB_TEST(test_pal_billion)
{
    hsusb_adapter_t a = pal();
    uint64_t delays = run_a_billion(&a);
    /* 1e9 x 1,000,000 x 18 / 17,734,475, rounded down: 1,014,972,250 and a
     * fraction. */
    uint64_t exact = 1000000000ULL * 18000000ULL / 17734475ULL;

    CHECK_EQ(exact, 1014972250ULL);
    CHECK_EQ(hsusb_adapter_ideal(&a), exact);
    CHECK_EQ(delays, hsusb_adapter_emitted(&a));
    /* What the last ops left: padding still owed, or what a filler kept
     * back, which is less than the gap. */
    CHECK(delays + HSUSB_MIN_WRITE_GAP > exact);
    CHECK(delays <= exact + hsusb_adapter_debt(&a));
    CHECK(hsusb_adapter_debt(&a) <= HSUSB_MIN_WRITE_GAP);
    CHECK_EQ(a.behind, 0);
}

HSUSB_TEST(test_ntsc_billion)
{
    hsusb_adapter_t a = adapter_for(NTSC, HSUSB_PITCH_CORRECTED, DEVICE_MHZ);
    uint64_t delays = run_a_billion(&a);
    /* 1e9 x 1,000,000 x 14 / 14,318,180, rounded down. */
    uint64_t exact = 1000000000ULL * 14000000ULL / 14318180ULL;

    CHECK_EQ(exact, 977777901ULL);
    CHECK_EQ(hsusb_adapter_ideal(&a), exact);
    CHECK_EQ(delays, hsusb_adapter_emitted(&a));
    CHECK(delays + HSUSB_MIN_WRITE_GAP > exact);
    CHECK(delays <= exact + hsusb_adapter_debt(&a));
}

HSUSB_TEST(test_long_stretch)
{
    /* Far more than the adapter multiplies in one step. */
    hsusb_adapter_t a = pal();
    hsusb_op_t filler;
    uint64_t exact;

    CHECK(hsusb_adapter_fill(&a, 3000000000ULL, &filler));
    CHECK_EQ(filler.delay, 3000000000ULL * 18000000ULL / 17734475ULL);
    CHECK_EQ(hsusb_adapter_ideal(&a), filler.delay);

    /* More than an op's 32 bits hold: the rest stays owed to the next op. */
    CHECK(hsusb_adapter_fill(&a, 13000000000ULL, &filler));
    CHECK_EQ(filler.delay, 0xFFFFFFFFu);
    exact = 13000000000ULL * 720000ULL / 709379ULL;
    CHECK_EQ(hsusb_adapter_ideal(&a), exact);
    while (hsusb_adapter_fill(&a, 13000000000ULL, &filler)) {
    }
    CHECK_EQ(hsusb_adapter_emitted(&a), exact);
}

HSUSB_TEST(test_device_rate_sets_tempo)
{
    hsusb_adapter_t a;
    hsusb_op_t filler;

    /* A unit 500 ppm fast gets 500 ppm more cycles for the same stretch of
     * the tune. */
    a = adapter_for(PAL, HSUSB_PITCH_CORRECTED, 1000500000ULL);
    CHECK_EQ(a.device_millihz, 1000500000ULL);
    CHECK(hsusb_adapter_fill(&a, 17734475, &filler));   /* 18 s of PAL */
    CHECK_EQ(filler.delay, 18 * 1000500);

    /* And one running at the PAL clock itself gets the cycles as they are
     * (17,734,475 / 18 Hz to the nearest millihertz). */
    a = adapter_for(PAL, HSUSB_PITCH_CORRECTED, 985248611ULL);
    CHECK(hsusb_adapter_fill(&a, 985249, &filler));
    CHECK(filler.delay >= 985248);
    CHECK(filler.delay <= 985249);
    CHECK_EQ(hsusb_adapter_scale_frequency(&a, 7493), 7493);
}

HSUSB_TEST(test_configure_refuses)
{
    hsusb_adapter_t a = adapter_for(NTSC, HSUSB_PITCH_RAW, 999000000ULL);

    CHECK(!hsusb_adapter_configure(&a, PAL_NUM, PAL_DEN, 0, HSUSB_PITCH_CORRECTED));
    CHECK(!hsusb_adapter_configure(&a, PAL_NUM, PAL_DEN, 100000000ULL, HSUSB_PITCH_CORRECTED));
    CHECK(!hsusb_adapter_configure(&a, PAL_NUM, PAL_DEN, 3000000000ULL, HSUSB_PITCH_CORRECTED));
    CHECK(!hsusb_adapter_configure(&a, 0, 1, DEVICE_MHZ, HSUSB_PITCH_CORRECTED));
    CHECK(!hsusb_adapter_configure(&a, PAL_NUM, 0, DEVICE_MHZ, HSUSB_PITCH_CORRECTED));
    CHECK_EQ(a.clock_num, NTSC_NUM);
    CHECK_EQ(a.clock_den, NTSC_DEN);
    CHECK_EQ(a.pitch, HSUSB_PITCH_RAW);
    CHECK_EQ(a.device_millihz, 999000000ULL);
    /* The range's ends are in it. */
    CHECK(hsusb_adapter_configure(&a, PAL_NUM, PAL_DEN, HSUSB_MIN_DEVICE_MILLIHZ,
                                  HSUSB_PITCH_CORRECTED));
    CHECK(hsusb_adapter_configure(&a, PAL_NUM, PAL_DEN, HSUSB_MAX_DEVICE_MILLIHZ,
                                  HSUSB_PITCH_CORRECTED));
}

HSUSB_TEST(test_frequencies_rescaled)
{
    hsusb_adapter_t a = pal();
    hsusb_adapter_t n = adapter_for(NTSC, HSUSB_PITCH_CORRECTED, DEVICE_MHZ);
    hsusb_adapter_t raw = adapter_for(PAL, HSUSB_PITCH_RAW, DEVICE_MHZ);

    /* A4 on a PAL C64: Fn 7493 is 440 Hz there, and 7382 is 440 Hz at
     * 1 MHz. */
    CHECK_EQ(hsusb_adapter_scale_frequency(&a, 7493), 7382);
    CHECK_EQ(hsusb_adapter_scale_frequency(&a, 0), 0);
    CHECK_EQ(hsusb_adapter_scale_frequency(&a, 1), 1);
    CHECK_EQ(hsusb_adapter_scale_frequency(&a, 0xFFFF), 64568);

    CHECK_EQ(hsusb_adapter_scale_frequency(&n, 64078), 65534);
    CHECK_EQ(hsusb_adapter_scale_frequency(&n, 64079), 0xFFFF);
    /* Higher values have nowhere to go. */
    CHECK_EQ(hsusb_adapter_scale_frequency(&n, 64080), 0xFFFF);
    CHECK_EQ(hsusb_adapter_scale_frequency(&n, 0xFFFF), 0xFFFF);

    CHECK_EQ(hsusb_adapter_scale_frequency(&raw, 7493), 7493);
}

static size_t all(hsusb_adapter_t *a, uint64_t cycle, unsigned reg, unsigned value,
                  unsigned chip, hsusb_op_t ops[HSUSB_MAX_OPS_PER_WRITE])
{
    memset(ops, 0, sizeof *ops * HSUSB_MAX_OPS_PER_WRITE);
    return hsusb_adapter_write(a, cycle, chip, SOCKET, reg, value, ops);
}

HSUSB_TEST(test_frequency_high_before_low)
{
    hsusb_adapter_t a = pal();
    hsusb_op_t ops[HSUSB_MAX_OPS_PER_WRITE];

    /* Low byte first, as most players write it: 0x0045 scales to 68, the high
     * byte stays 0. */
    CHECK_EQ(all(&a, 1000, 0x00, 0x45, 0, ops), 1);
    CHECK(op_eq(ops[0], hsusb_write_op(1014, SOCKET, 0x00, 68)));

    /* The high byte makes it 7493, which is 7382 = 0x1CD6 on the unit: both
     * bytes change. */
    CHECK_EQ(all(&a, 1010, 0x01, 0x1D, 0, ops), 2);
    CHECK(op_eq(ops[0], hsusb_write_op(11, SOCKET, 0x01, 0x1C)));
    CHECK(op_eq(ops[1], hsusb_write_op(HSUSB_MIN_WRITE_GAP, SOCKET, 0x00, 0xD6)));

    /* A low byte that carries into the scaled high byte: 0x1DFF is 7566 =
     * 0x1D8E. */
    CHECK_EQ(all(&a, 2000, 0x00, 0xFF, 0, ops), 2);
    CHECK_EQ(ops[0].reg, 0x01);
    CHECK_EQ(ops[0].value, 0x1D);
    CHECK_EQ(ops[1].reg, 0x00);
    CHECK_EQ(ops[1].value, 0x8E);
    CHECK_EQ(ops[1].delay, HSUSB_MIN_WRITE_GAP);

    /* A low byte that leaves the scaled high byte alone is one write. */
    CHECK_EQ(all(&a, 3000, 0x00, 0xF0, 0, ops), 1);    /* 0x1DF0 is 7551 = 0x1D7F */
    CHECK_EQ(ops[0].reg, 0x00);
    CHECK_EQ(ops[0].value, 0x7F);

    /* The register the tune wrote goes out even when nothing changes. */
    CHECK_EQ(all(&a, 4000, 0x01, 0x1D, 0, ops), 1);
    CHECK_EQ(ops[0].reg, 0x01);
    CHECK_EQ(ops[0].value, 0x1D);
}

HSUSB_TEST(test_frequency_per_voice_and_chip)
{
    hsusb_adapter_t a = pal();
    hsusb_op_t ops[HSUSB_MAX_OPS_PER_WRITE];

    /* Voice 3 of chip 0 ($0E, $0F) to 7493. */
    CHECK_EQ(all(&a, 100, 0x0E, 0x45, 0, ops), 1);
    CHECK_EQ(all(&a, 200, 0x0F, 0x1D, 0, ops), 2);
    CHECK_EQ(ops[0].reg, 0x0F);
    CHECK_EQ(ops[0].value, 0x1C);
    CHECK_EQ(ops[1].reg, 0x0E);
    CHECK_EQ(ops[1].value, 0xD6);

    /* Voice 2 and chip 1 still hold 0: their high bytes scale from
     * nothing. */
    CHECK_EQ(all(&a, 300, 0x08, 0x1D, 0, ops), 2);
    CHECK_EQ(ops[0].reg, 0x08);
    CHECK_EQ(ops[0].value, 0x1C);  /* 0x1D00 is 7314 = 0x1C92 */
    CHECK_EQ(ops[1].reg, 0x07);
    CHECK_EQ(ops[1].value, 0x92);
    CHECK_EQ(all(&a, 400, 0x0F, 0x1D, 1, ops), 2);
    CHECK_EQ(ops[1].reg, 0x0E);
    CHECK_EQ(ops[1].value, 0x92);

    /* The last chip VICE has is tracked too. */
    CHECK_EQ(all(&a, 500, 0x0F, 0x1D, HSUSB_MAX_CHIPS - 1, ops), 2);
    CHECK_EQ(ops[1].value, 0x92);

    /* start() forgets them all. */
    hsusb_adapter_start(&a, 0);
    CHECK_EQ(all(&a, 100, 0x0F, 0x1D, 0, ops), 2);
    CHECK_EQ(ops[1].value, 0x92);
}

HSUSB_TEST(test_other_registers_pass_through)
{
    hsusb_adapter_t a = pal();
    hsusb_op_t ops[HSUSB_MAX_OPS_PER_WRITE];
    uint64_t cycle = 0;
    uint64_t ideal;
    unsigned reg;

    for (reg = 0; reg <= HSUSB_LAST_REGISTER; reg++) {
        unsigned in_voice = reg % 7;
        hsusb_op_t op;

        if (reg < 21 && in_voice < 2) {
            continue;
        }
        cycle += 100;
        op = one(&a, cycle, reg, 0xA5);
        CHECK_EQ(op.reg, reg);
        CHECK_EQ(op.value, 0xA5);
        CHECK_EQ(op.socket, SOCKET);
        CHECK(op.flags & HSUSB_OP_WRITE);
    }
    /* Out of range: nothing, and the timeline doesn't move. (flipSID has
     * three chips; VICE's ten.) */
    ideal = hsusb_adapter_ideal(&a);
    CHECK_EQ(hsusb_adapter_write(&a, cycle + 100, 0, SOCKET, 0x19, 1, ops), 0);
    CHECK_EQ(hsusb_adapter_write(&a, cycle + 100, HSUSB_MAX_CHIPS, SOCKET, 0x04, 1, ops), 0);
    CHECK_EQ(hsusb_adapter_ideal(&a), ideal);
}

HSUSB_TEST(test_raw_mode)
{
    hsusb_adapter_t a = adapter_for(PAL, HSUSB_PITCH_RAW, DEVICE_MHZ);
    hsusb_adapter_t n = adapter_for(NTSC, HSUSB_PITCH_RAW, DEVICE_MHZ);

    CHECK(op_eq(one(&a, 1000, 0x00, 0x45), hsusb_write_op(1014, SOCKET, 0x00, 0x45)));
    CHECK(op_eq(one(&a, 1010, 0x01, 0x1D), hsusb_write_op(11, SOCKET, 0x01, 0x1D)));
    CHECK_EQ(one(&a, 2000, 0x00, 0xFF).value, 0xFF);

    /* 14,318,180 / 14 cycles are one second. */
    CHECK(op_eq(one(&n, 1022727, 0x0F, 0xFF), hsusb_write_op(999999, SOCKET, 0x0F, 0xFF)));
}

HSUSB_TEST(test_write_gap)
{
    hsusb_adapter_t a = pal();

    CHECK_EQ(HSUSB_MIN_WRITE_GAP, 6);
    /* The first write of a timeline has nothing before it to keep clear
     * of. */
    CHECK_EQ(one(&a, 0, REG_CONTROL, 0x01).delay, 0);
    /* Three more in the same cycle (two chips can be written 4 cycles apart
     * at best, and a tune's cycles shrink or grow on the way here). */
    CHECK_EQ(one(&a, 0, REG_CONTROL, 0x02).delay, 6);
    CHECK_EQ(one_on(&a, 0, REG_CONTROL, 0x03, 1).delay, 6);
    CHECK_EQ(one(&a, 2, REG_CONTROL, 0x04).delay, 6);
    CHECK_EQ(hsusb_adapter_debt(&a), 16);   /* 18 handed out, cycle 2 is device cycle 2 */

    /* 20 machine cycles on, device cycle 22, is 4 after the last write: the
     * gap again, so 2 of the debt stay... */
    CHECK_EQ(one(&a, 22, REG_CONTROL, 0x05).delay, 6);
    CHECK_EQ(hsusb_adapter_debt(&a), 2);
    /* ...and a delay with the room gives back all of it and keeps the
     * rest. */
    CHECK_EQ(one(&a, 40, REG_CONTROL, 0x05).delay, 40 - 24);
    CHECK_EQ(hsusb_adapter_debt(&a), 0);
    /* From there the timeline is exact again. */
    CHECK_EQ(one(&a, 1000, REG_CONTROL, 0x06).delay, 1014 - 40);
    CHECK_EQ(hsusb_adapter_emitted(&a), hsusb_adapter_ideal(&a));
}

HSUSB_TEST(test_large_debt)
{
    hsusb_adapter_t a = pal();
    hsusb_op_t filler;
    int i;

    CHECK_EQ(one(&a, 0, REG_CONTROL, 1).delay, 0);
    for (i = 0; i < 5; i++) {
        CHECK_EQ(one(&a, 0, REG_CONTROL, 2).delay, 6);
    }
    CHECK_EQ(hsusb_adapter_debt(&a), 30);
    /* Each is due 8 device cycles after the one before, and gets the floor
     * instead. */
    CHECK_EQ(one(&a, 8, REG_CONTROL, 3).delay, 6);
    CHECK_EQ(hsusb_adapter_debt(&a), 28);
    CHECK_EQ(one(&a, 16, REG_CONTROL, 3).delay, 6);
    CHECK_EQ(hsusb_adapter_debt(&a), 26);
    /* A filler can't repay: it would have to go back. */
    CHECK(!hsusb_adapter_fill(&a, 20, &filler));
    CHECK_EQ(one(&a, 100, REG_CONTROL, 4).delay, 101 - 42);
    CHECK_EQ(hsusb_adapter_debt(&a), 0);
}

HSUSB_TEST(test_short_delay_is_gap)
{
    hsusb_adapter_t a = pal();
    hsusb_op_t filler;

    CHECK_EQ(one(&a, 0, REG_CONTROL, 1).delay, 0);
    CHECK(hsusb_adapter_fill(&a, 1000, &filler));
    CHECK(op_eq(filler, hsusb_delay_op(1014)));
    /* Due 3 device cycles after the filler: a HardSID has no delay that
     * short. */
    CHECK_EQ(one(&a, 1002, REG_CONTROL, 2).delay, 6);
    CHECK_EQ(hsusb_adapter_debt(&a), 3);
    CHECK_EQ(one(&a, 2000, REG_CONTROL, 3).delay, 2029 - 1020);
    /* Due 5 after the write before, device cycle 2034: the unit would take 6
     * for that. */
    CHECK_EQ(one(&a, 2004, REG_CONTROL, 3).delay, 6);
    CHECK_EQ(hsusb_adapter_debt(&a), 1);
    /* And 6 are 6. */
    CHECK_EQ(one(&a, 2011, REG_CONTROL, 3).delay, 6);
    CHECK_EQ(hsusb_adapter_debt(&a), 0);

    /* Right at the filler's end no delay is needed at all: the filler was the
     * gap. */
    CHECK(hsusb_adapter_fill(&a, 3000, &filler));
    CHECK_EQ(one(&a, 3000, REG_CONTROL, 4).delay, 0);
    /* But a filler too short to be a gap doesn't count as one. */
    CHECK_EQ(one(&a, 3001, REG_CONTROL, 5).delay, 6);
}

HSUSB_TEST(test_filler)
{
    hsusb_adapter_t a = pal();
    hsusb_op_t filler = hsusb_write_op(7, 1, 2, 3);

    CHECK(!hsusb_adapter_fill(&a, 0, &filler));
    CHECK(!hsusb_adapter_fill(&a, 5, &filler));    /* device cycle 5 */
    CHECK(op_eq(filler, hsusb_write_op(7, 1, 2, 3)));  /* untouched */
    CHECK(hsusb_adapter_fill(&a, 6, &filler));
    CHECK(op_eq(filler, hsusb_delay_op(6)));
    CHECK(hsusb_adapter_fill(&a, 5000, &filler));
    CHECK(op_eq(filler, hsusb_delay_op(5074 - 6)));
    CHECK_EQ(hsusb_adapter_emitted(&a), 5074);
    /* The next write is timed from its own cycle, so the filler shifted
     * nothing. */
    CHECK_EQ(one(&a, 6000, REG_CONTROL, 1).delay, 6089 - 5074);
}

HSUSB_TEST(test_cycle_goes_back)
{
    hsusb_adapter_t a = pal();
    hsusb_op_t filler;

    CHECK(hsusb_adapter_fill(&a, 5000, &filler));
    /* A filler that went too far: the write goes out at once, 26 cycles
     * late. */
    CHECK_EQ(one(&a, 4974, REG_CONTROL, 1).delay, 0);
    CHECK_EQ(a.behind, 1);
    CHECK_EQ(a.worst_behind, 26);
    CHECK_EQ(one(&a, 4980, REG_CONTROL, 2).delay, HSUSB_MIN_WRITE_GAP);
    CHECK_EQ(a.behind, 2);
    /* Back in step once the cycles pass where the filler ended. */
    CHECK_EQ(one(&a, 6000, REG_CONTROL, 3).delay, 6089 - 5074 - HSUSB_MIN_WRITE_GAP);
    CHECK_EQ(a.behind, 2);
}

HSUSB_TEST(test_timeline_start)
{
    hsusb_adapter_t a = pal();

    hsusb_adapter_start(&a, 1000000);
    CHECK_EQ(one(&a, 1001000, REG_CONTROL, 1).delay, 1014);
    hsusb_adapter_start(&a, 500);
    CHECK_EQ(hsusb_adapter_emitted(&a), 0);
    CHECK_EQ(hsusb_adapter_ideal(&a), 0);
    CHECK_EQ(one(&a, 500, REG_CONTROL, 1).delay, 0);
}

/* ------------------------------------------------------------------------ */
/* VICE's integer clocks */

HSUSB_TEST(test_vice_pal_one_second)
{
    hsusb_adapter_t a = adapter_for(VICE_PAL, HSUSB_PITCH_CORRECTED, DEVICE_MHZ);
    hsusb_op_t filler;

    /* 985,248 cycles are one second of VICE's PAL: a million device
     * cycles. */
    CHECK(hsusb_adapter_fill(&a, 985248, &filler));
    CHECK_EQ(filler.delay, 1000000);
    CHECK_EQ(hsusb_adapter_device_cycles(&a, 985248), 1000000);
    CHECK_EQ(hsusb_adapter_device_cycles(&a, 985248ULL * 3600), 3600000000ULL);
    /* Fn 7493 is A4 there too, to a hundredth of a cent. */
    CHECK_EQ(hsusb_adapter_scale_frequency(&a, 7493), 7382);
}

HSUSB_TEST(test_vice_billion)
{
    hsusb_adapter_t a = adapter_for(VICE_PAL, HSUSB_PITCH_CORRECTED, DEVICE_MHZ);
    hsusb_adapter_t n = adapter_for(VICE_NTSC, HSUSB_PITCH_CORRECTED, 999950000ULL);
    uint64_t delays;
    uint64_t exact;

    delays = run_a_billion(&a);
    exact = 1000000000ULL * 1000000ULL / 985248ULL;
    CHECK_EQ(hsusb_adapter_ideal(&a), exact);
    CHECK_EQ(delays, hsusb_adapter_emitted(&a));
    CHECK(delays + HSUSB_MIN_WRITE_GAP > exact);
    CHECK(delays <= exact + hsusb_adapter_debt(&a));

    /* A unit 50 ppm slow, measured to the millihertz. */
    delays = run_a_billion(&n);
    exact = 1000000000ULL * 999950000ULL / (1022730ULL * 1000);
    CHECK_EQ(hsusb_adapter_ideal(&n), exact);
    CHECK_EQ(delays, hsusb_adapter_emitted(&n));
    CHECK(delays + HSUSB_MIN_WRITE_GAP > exact);
}

HSUSB_TEST(test_vice_extremes)
{
    /* The adapter's limits on both clocks at once: a 2 MHz unit with a
     * machine clock of denominator 1,000, over a stretch long enough to need
     * many steps. */
    hsusb_adapter_t a;
    hsusb_op_t filler;
    uint64_t exact;

    memset(&a, 0, sizeof a);
    CHECK(hsusb_adapter_configure(&a, 985248123ULL, 1000, HSUSB_MAX_DEVICE_MILLIHZ,
                                  HSUSB_PITCH_CORRECTED));
    CHECK(!hsusb_adapter_configure(&a, 985248ULL, 1001, DEVICE_MHZ, HSUSB_PITCH_CORRECTED));
    CHECK(hsusb_adapter_fill(&a, 2000000000ULL, &filler));
    /* 2e9 x 2e12 x 1000 overflows 64 bits; 2e9 / 985,248.123 x 2e6 is
     * 4,059,891,012 and a fraction. */
    exact = 4059891012ULL;
    CHECK_EQ(hsusb_adapter_ideal(&a), exact);
    CHECK_EQ(filler.delay, exact);
}

HSUSB_TEST_MAIN(
    HSUSB_TEST_ENTRY(test_pal_billion),
    HSUSB_TEST_ENTRY(test_ntsc_billion),
    HSUSB_TEST_ENTRY(test_long_stretch),
    HSUSB_TEST_ENTRY(test_device_rate_sets_tempo),
    HSUSB_TEST_ENTRY(test_configure_refuses),
    HSUSB_TEST_ENTRY(test_frequencies_rescaled),
    HSUSB_TEST_ENTRY(test_frequency_high_before_low),
    HSUSB_TEST_ENTRY(test_frequency_per_voice_and_chip),
    HSUSB_TEST_ENTRY(test_other_registers_pass_through),
    HSUSB_TEST_ENTRY(test_raw_mode),
    HSUSB_TEST_ENTRY(test_write_gap),
    HSUSB_TEST_ENTRY(test_large_debt),
    HSUSB_TEST_ENTRY(test_short_delay_is_gap),
    HSUSB_TEST_ENTRY(test_filler),
    HSUSB_TEST_ENTRY(test_cycle_goes_back),
    HSUSB_TEST_ENTRY(test_timeline_start),
    HSUSB_TEST_ENTRY(test_vice_pal_one_second),
    HSUSB_TEST_ENTRY(test_vice_billion),
    HSUSB_TEST_ENTRY(test_vice_extremes)
)
