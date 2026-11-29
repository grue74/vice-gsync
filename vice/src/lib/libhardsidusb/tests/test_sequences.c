/*
 * test_sequences.c - Tests of the silence, reset and test tone sequences.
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

/** \file   test_sequences.c
 * \brief   The silence and reset sequences for real SIDs
 *
 * The registers they write and in which order, the gaps, the one settle
 * wait, and what they must never touch. Lists only: how they sound is for a
 * unit. Ported from flipSID's tests/sidout_sequences_test.cpp.
 */

#include <stdint.h>

#include "hsusb_sequences.h"
#include "hsusb_test.h"

#define COUNT(a) (sizeof (a) / sizeof (a)[0])

typedef uint8_t image_t[HSUSB_SID_REGISTERS];

/* What the tests expect of a write, without its delay. */
typedef struct write_s {
    uint8_t socket, reg, value;
} write_t;

static hsusb_sequence_t seq_a;
static hsusb_sequence_t seq_b;

static hsusb_socket_state_t state_of(unsigned socket, uint8_t c0, uint8_t c1, uint8_t c2,
                                     int silent)
{
    hsusb_socket_state_t s;

    memset(&s, 0, sizeof s);
    s.socket = (uint8_t)socket;
    s.control[0] = c0;
    s.control[1] = c1;
    s.control[2] = c2;
    s.silent = silent;
    return s;
}

static int writes_are(const hsusb_sequence_t *seq, const write_t *expected, size_t count)
{
    size_t i;

    if (seq->size != count) {
        return 0;
    }
    for (i = 0; i < count; i++) {
        if (seq->ops[i].socket != expected[i].socket || seq->ops[i].reg != expected[i].reg
            || seq->ops[i].value != expected[i].value) {
            fprintf(stderr, "  op %u: %u $%02X = $%02X, expected %u $%02X = $%02X\n",
                    (unsigned)i, seq->ops[i].socket, seq->ops[i].reg, seq->ops[i].value,
                    expected[i].socket, expected[i].reg, expected[i].value);
            return 0;
        }
    }
    return 1;
}

static int op_is(const hsusb_op_t *op, uint32_t delay, unsigned socket, unsigned reg,
                 unsigned value)
{
    return op->delay == delay && op->socket == socket && op->reg == reg && op->value == value
           && op->flags == HSUSB_OP_WRITE;
}

/* When each op happens, in cycles from the start of the sequence. */
static void times_of(const hsusb_sequence_t *seq, uint64_t *times)
{
    uint64_t now = 0;
    size_t i;

    for (i = 0; i < seq->size; i++) {
        now += seq->ops[i].delay;
        times[i] = now;
    }
}

/* The rules both sequences keep, whatever they are asked. */
static void check_rules(const hsusb_sequence_t *seq)
{
    size_t i;

    CHECK(seq->size <= HSUSB_MAX_SEQUENCE_OPS);
    for (i = 0; i < seq->size; i++) {
        const hsusb_op_t *op = &seq->ops[i];
        CHECK(op->flags & HSUSB_OP_WRITE);
        CHECK(hsusb_op_valid(op));
        CHECK(op->reg <= 0x18);
        CHECK(op->delay >= HSUSB_SEQUENCE_WRITE_GAP);
    }
}

/* A chip that sounds on all three voices, with something in every
 * register. */
static void sounding_image(image_t image)
{
    size_t reg;

    for (reg = 0; reg < HSUSB_SID_REGISTERS; reg++) {
        image[reg] = (uint8_t)(0xA0 + reg);
    }
    image[0x04] = 0x41;     /* pulse, gate */
    image[0x0B] = 0x11;     /* triangle, gate */
    image[0x12] = 0x89;     /* noise, test, gate */
    image[0x18] = 0x1F;
}

static void apply(image_t image, const hsusb_sequence_t *seq, unsigned socket)
{
    size_t i;

    for (i = 0; i < seq->size; i++) {
        if (seq->ops[i].socket == socket) {
            image[seq->ops[i].reg] = seq->ops[i].value;
        }
    }
}

HSUSB_TEST(test_silence_one_socket)
{
    static const write_t expected[] = {
        { 2, 0x05, 0x00 }, { 2, 0x06, 0x00 }, { 2, 0x04, 0x40 },
        { 2, 0x0C, 0x00 }, { 2, 0x0D, 0x00 }, { 2, 0x0B, 0x10 },
        { 2, 0x13, 0x00 }, { 2, 0x14, 0x00 }, { 2, 0x12, 0x88 },
        { 2, 0x00, 0x00 }, { 2, 0x01, 0x00 }, { 2, 0x04, 0x00 },
        { 2, 0x07, 0x00 }, { 2, 0x08, 0x00 }, { 2, 0x0B, 0x00 },
        { 2, 0x0E, 0x00 }, { 2, 0x0F, 0x00 }, { 2, 0x12, 0x00 },
    };
    hsusb_socket_state_t sockets[1];
    size_t i;

    sockets[0] = state_of(2, 0x41, 0x11, 0x89, 0);
    hsusb_silence_sequence(sockets, 1, 0, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, HSUSB_SILENCE_WRITES_PER_SOCKET);

    /* Rates to their fastest, then the gate bit alone cleared; after the wait
     * frequency and control to 0. */
    CHECK(writes_are(&seq_a, expected, COUNT(expected)));
    for (i = 0; i < seq_a.size; i++) {
        CHECK_EQ(seq_a.ops[i].delay, i == 9 ? 40000u : 8u);
    }
    CHECK_EQ(hsusb_sequence_cycles(&seq_a), 40000u + 17u * 8u);
}

HSUSB_TEST(test_silence_waits_once)
{
    hsusb_socket_state_t sockets[4];
    size_t waits = 0;
    size_t i;

    sockets[0] = state_of(0, 0x21, 0x21, 0x21, 0);
    sockets[1] = state_of(1, 0x41, 0x00, 0x15, 0);
    sockets[2] = state_of(2, 0, 0, 0, 0);
    sockets[3] = state_of(3, 0x81, 0x81, 0x81, 0);
    hsusb_silence_sequence(sockets, 4, 0, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, 4 * HSUSB_SILENCE_WRITES_PER_SOCKET);

    for (i = 0; i < seq_a.size; i++) {
        if (seq_a.ops[i].delay != HSUSB_SEQUENCE_WRITE_GAP) {
            CHECK_EQ(seq_a.ops[i].delay, HSUSB_SILENCE_SETTLE_CYCLES);
            waits++;
        }
    }
    CHECK_EQ(waits, 1);
    /* "The writes add about 0.6 ms on four sockets". */
    CHECK_EQ(hsusb_sequence_cycles(&seq_a), 40000u + 71u * 8u);

    /* The first half is every socket's release, in the order given; the
     * second half starts only after the wait. */
    for (i = 0; i < seq_a.size; i++) {
        CHECK_EQ(seq_a.ops[i].socket, (i % 36) / 9);
    }
    CHECK_EQ(seq_a.ops[36].delay, HSUSB_SILENCE_SETTLE_CYCLES);

    /* An unknown control register (0) is written as 0, other bits are
     * kept. */
    CHECK(op_is(&seq_a.ops[9 + 2], 8, 1, 0x04, 0x40));
    CHECK(op_is(&seq_a.ops[9 + 5], 8, 1, 0x0B, 0x00));
    CHECK(op_is(&seq_a.ops[9 + 8], 8, 1, 0x12, 0x14));
    CHECK(op_is(&seq_a.ops[18 + 2], 8, 2, 0x04, 0x00));
}

HSUSB_TEST(test_settle_time_per_voice)
{
    hsusb_socket_state_t sockets[4];
    uint64_t times[HSUSB_MAX_SEQUENCE_OPS];
    size_t count;
    unsigned socket;
    unsigned voice;
    size_t i;

    for (i = 0; i < 4; i++) {
        sockets[i] = state_of((unsigned)i, 0, 0, 0, 0);
    }
    for (count = 1; count <= 4; count++) {
        hsusb_silence_sequence(sockets, count, 0, &seq_a);
        times_of(&seq_a, times);
        for (socket = 0; socket < count; socket++) {
            for (voice = 0; voice < 3; voice++) {
                unsigned control = voice * 7 + 4;
                uint64_t control_times[4];
                size_t controls = 0;
                uint64_t frequency_time = 0;

                for (i = 0; i < seq_a.size; i++) {
                    if (seq_a.ops[i].socket != socket) {
                        continue;
                    }
                    if (seq_a.ops[i].reg == control) {
                        if (controls < 4) {
                            control_times[controls] = times[i];
                        }
                        controls++;
                    } else if (seq_a.ops[i].reg == control - 4) {
                        frequency_time = times[i];
                    }
                }
                /* Gate off, then control 0: nothing else in between touches
                 * the voice before the wait is over. */
                CHECK_EQ(controls, 2);
                if (controls == 2) {
                    CHECK(frequency_time >= control_times[0] + HSUSB_SILENCE_SETTLE_CYCLES);
                    CHECK(control_times[1] > frequency_time);
                }
            }
        }
    }
}

HSUSB_TEST(test_volume_only_when_asked)
{
    hsusb_socket_state_t sockets[2];
    size_t at[4];
    size_t found = 0;
    size_t volume_writes = 0;
    size_t i;

    sockets[0] = state_of(2, 0x41, 0x41, 0x41, 0);
    sockets[1] = state_of(3, 0, 0, 0, 0);

    hsusb_silence_sequence(sockets, 2, 0, &seq_a);
    for (i = 0; i < seq_a.size; i++) {
        CHECK(seq_a.ops[i].reg != 0x18);
    }
    hsusb_reset_sequence(sockets, 2, 0, &seq_a);
    for (i = 0; i < seq_a.size; i++) {
        CHECK(seq_a.ops[i].reg != 0x18);
    }

    /* silence on quit: last for each socket, after the settle wait */
    hsusb_silence_sequence(sockets, 2, 1, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, 2 * (HSUSB_SILENCE_WRITES_PER_SOCKET + 1));
    CHECK(op_is(&seq_a.ops[18 + 9], 8, 2, 0x18, 0x00));
    CHECK(op_is(&seq_a.ops[18 + 19], 8, 3, 0x18, 0x00));
    for (i = 0; i < seq_a.size; i++) {
        volume_writes += seq_a.ops[i].reg == 0x18 ? 1 : 0;
    }
    CHECK_EQ(volume_writes, 2);

    /* reset on open: once a socket, in the reset and not in its silence */
    hsusb_reset_sequence(sockets, 2, 1, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size,
             2 * (HSUSB_SILENCE_WRITES_PER_SOCKET + HSUSB_RESET_WRITES_PER_SOCKET + 1));
    for (i = 0; i < seq_a.size; i++) {
        if (seq_a.ops[i].reg == 0x18) {
            CHECK_EQ(seq_a.ops[i].value, 0);
            if (found < 4) {
                at[found] = i;
            }
            found++;
        }
    }
    /* After the 36 writes of the silence: $18 follows $17 in each socket's
     * reset. */
    CHECK_EQ(found, 2);
    if (found == 2) {
        CHECK_EQ(at[0], 36 + 12);
        CHECK_EQ(at[1], 36 + 16 + 12);
    }
}

HSUSB_TEST(test_reset_silent_socket)
{
    static const write_t expected[] = {
        { 3, 0x04, 0x08 }, { 3, 0x0B, 0x08 }, { 3, 0x12, 0x08 },
        { 3, 0x02, 0x00 }, { 3, 0x03, 0x00 },
        { 3, 0x09, 0x00 }, { 3, 0x0A, 0x00 },
        { 3, 0x10, 0x00 }, { 3, 0x11, 0x00 },
        { 3, 0x15, 0x00 }, { 3, 0x16, 0x00 }, { 3, 0x17, 0x00 },
        { 3, 0x04, 0x00 }, { 3, 0x0B, 0x00 }, { 3, 0x12, 0x00 },
    };
    hsusb_socket_state_t sockets[1];
    uint64_t times[HSUSB_MAX_SEQUENCE_OPS];
    size_t i;

    sockets[0] = state_of(3, 0, 0, 0, 1);
    hsusb_reset_sequence(sockets, 1, 0, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, HSUSB_RESET_WRITES_PER_SOCKET);

    /* The test bit on each voice, pulse width and the filter to 0, then
     * control 0. No silence in front, and no wait anywhere. */
    CHECK(writes_are(&seq_a, expected, COUNT(expected)));
    for (i = 0; i < seq_a.size; i++) {
        CHECK_EQ(seq_a.ops[i].delay, 8);
    }
    /* Under 1 ms after a stop or a pause, even on four sockets. */
    CHECK_EQ(hsusb_sequence_cycles(&seq_a), 15u * 8u);

    /* Each voice's test bit is held by the nine writes in between: 72 cycles
     * or more. */
    times_of(&seq_a, times);
    for (i = 0; i < 3; i++) {
        CHECK(times[12 + i] - times[i] >= 72);
    }
}

HSUSB_TEST(test_reset_silences_sounding)
{
    hsusb_socket_state_t sockets[4];
    size_t i;

    /* one sounding socket */
    sockets[0] = state_of(2, 0x41, 0x11, 0x89, 0);
    hsusb_reset_sequence(sockets, 1, 0, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, HSUSB_SILENCE_WRITES_PER_SOCKET + HSUSB_RESET_WRITES_PER_SOCKET);
    hsusb_silence_sequence(sockets, 1, 0, &seq_b);
    for (i = 0; i < seq_b.size; i++) {
        CHECK_MEM(&seq_a.ops[i], &seq_b.ops[i], sizeof seq_b.ops[i]);
    }
    /* Straight on, with no second wait: about 41 ms from the hold. */
    CHECK(op_is(&seq_a.ops[18], 8, 2, 0x04, 0x08));
    CHECK_EQ(hsusb_sequence_cycles(&seq_a), 40000u + 32u * 8u);

    /* a silent and a sounding socket: one is silenced, both are reset */
    sockets[0] = state_of(2, 0, 0, 0, 1);
    sockets[1] = state_of(3, 0x21, 0x21, 0x21, 0);
    hsusb_reset_sequence(sockets, 2, 0, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, 18 + 2 * 15);
    for (i = 0; i < 18; i++) {
        CHECK_EQ(seq_a.ops[i].socket, 3);
    }
    for (i = 18; i < 33; i++) {
        CHECK_EQ(seq_a.ops[i].socket, 2);
    }
    for (i = 33; i < 48; i++) {
        CHECK_EQ(seq_a.ops[i].socket, 3);
    }

    /* four silent sockets: 60 writes and no wait */
    for (i = 0; i < 4; i++) {
        sockets[i] = state_of((unsigned)i, 0, 0, 0, 1);
    }
    hsusb_reset_sequence(sockets, 4, 0, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, 60);
    CHECK_EQ(hsusb_sequence_cycles(&seq_a), 60u * 8u);

    /* the largest: four sounding sockets, with the volume */
    for (i = 0; i < 4; i++) {
        sockets[i] = state_of((unsigned)i, 0, 0, 0, 0);
    }
    hsusb_reset_sequence(sockets, 4, 1, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, HSUSB_MAX_SEQUENCE_OPS);
    CHECK_EQ(hsusb_sequence_cycles(&seq_a), 40000u + 135u * 8u);
}

HSUSB_TEST(test_what_sequences_leave)
{
    image_t before;
    image_t image;
    hsusb_socket_state_t state;
    hsusb_socket_state_t after;
    size_t reg;

    sounding_image(before);
    state = hsusb_socket_state_from_image(1, before);
    CHECK_EQ(state.socket, 1);
    CHECK_EQ(state.control[0], 0x41);
    CHECK_EQ(state.control[1], 0x11);
    CHECK_EQ(state.control[2], 0x89);
    CHECK(!state.silent);

    /* silence: frequency, control and the envelope rates at 0, the rest
     * untouched */
    memcpy(image, before, sizeof image);
    hsusb_silence_sequence(&state, 1, 0, &seq_a);
    apply(image, &seq_a, 1);
    for (reg = 0; reg < HSUSB_SID_REGISTERS; reg++) {
        size_t in_voice = reg % 7;
        int silenced = reg < 0x15 && in_voice != 2 && in_voice != 3;
        CHECK_EQ(image[reg], silenced ? 0 : before[reg]);
    }
    /* The image now reads as silent, so a reset that follows skips the
     * silence. */
    after = hsusb_socket_state_from_image(1, image);
    CHECK(after.silent);
    hsusb_reset_sequence(&after, 1, 0, &seq_a);
    CHECK_EQ(seq_a.size, HSUSB_RESET_WRITES_PER_SOCKET);

    /* reset: everything at 0 but the volume register */
    memcpy(image, before, sizeof image);
    hsusb_reset_sequence(&state, 1, 0, &seq_a);
    apply(image, &seq_a, 1);
    for (reg = 0; reg < 0x18; reg++) {
        CHECK_EQ(image[reg], 0);
    }
    CHECK_EQ(image[0x18], before[0x18]);
    hsusb_reset_sequence(&state, 1, 1, &seq_a);
    apply(image, &seq_a, 1);
    CHECK_EQ(image[0x18], 0);

    /* other sockets are left alone */
    memcpy(image, before, sizeof image);
    hsusb_reset_sequence(&state, 1, 1, &seq_a);
    apply(image, &seq_a, 0);
    CHECK_MEM(image, before, sizeof image);
}

HSUSB_TEST(test_silent_image)
{
    static const unsigned sounding_regs[] = {
        0x00, 0x01, 0x04, 0x05, 0x06, 0x07, 0x0B, 0x0D, 0x0F, 0x12, 0x14
    };
    image_t image;
    image_t sounding;
    size_t i;

    memset(image, 0, sizeof image);
    CHECK(hsusb_socket_state_from_image(0, image).silent);

    /* Pulse width, the filter and the volume don't make a sound by
     * themselves. */
    image[0x02] = 0xFF;
    image[0x0A] = 0x0F;
    image[0x15] = 0x07;
    image[0x17] = 0xF7;
    image[0x18] = 0x1F;
    CHECK(hsusb_socket_state_from_image(0, image).silent);

    for (i = 0; i < COUNT(sounding_regs); i++) {
        memcpy(sounding, image, sizeof sounding);
        sounding[sounding_regs[i]] = 0x10;
        CHECK(!hsusb_socket_state_from_image(0, sounding).silent);
    }
}

HSUSB_TEST(test_test_tone)
{
    static const write_t expected[] = {
        { 3, 0x18, 0x0F }, { 3, 0x00, 0xD6 }, { 3, 0x01, 0x1C }, { 3, 0x02, 0x00 },
        { 3, 0x03, 0x08 }, { 3, 0x05, 0x00 }, { 3, 0x06, 0xF0 }, { 3, 0x04, 0x21 },
    };
    hsusb_socket_state_t state;
    double hz;

    hsusb_test_tone_sequence(3, &seq_a);
    check_rules(&seq_a);
    CHECK(writes_are(&seq_a, expected, COUNT(expected)));
    /* A4 on a chip clocked at 1 MHz. */
    hz = HSUSB_TEST_TONE_FREQUENCY * 1e6 / 16777216.0;
    CHECK(hz > 440.0 * 0.9999 && hz < 440.0 * 1.0001);
    hsusb_test_tone_sequence(4, &seq_a);
    CHECK_EQ(seq_a.size, 0);

    /* Followed by the silence for that control value: the gate alone goes
     * first, then the waveform, and $18 with it. */
    state = state_of(3, HSUSB_TEST_TONE_CONTROL, 0, 0, 0);
    hsusb_silence_sequence(&state, 1, 1, &seq_a);
    CHECK_EQ(seq_a.size, HSUSB_SILENCE_WRITES_PER_SOCKET + 1);
    CHECK(op_is(&seq_a.ops[2], 8, 3, 0x04, 0x20));
    CHECK(op_is(&seq_a.ops[11], 8, 3, 0x04, 0x00));
    CHECK(op_is(&seq_a.ops[seq_a.size - 1], 8, 3, 0x18, 0x00));
}

HSUSB_TEST(test_bad_and_repeated_sockets)
{
    hsusb_socket_state_t sockets[6];
    static hsusb_socket_state_t many[64];
    size_t i;

    hsusb_silence_sequence(NULL, 0, 0, &seq_a);
    CHECK_EQ(seq_a.size, 0);
    hsusb_reset_sequence(NULL, 0, 0, &seq_a);
    CHECK_EQ(seq_a.size, 0);

    /* Socket 7 with register $0E would be a delay command on a HardSID's
     * wire. */
    sockets[0] = state_of(3, 0, 0, 0, 0);
    sockets[1] = state_of(7, 0, 0, 0, 0);
    sockets[2] = state_of(3, 0, 0, 0, 1);
    sockets[3] = state_of(4, 0, 0, 0, 0);
    sockets[4] = state_of(1, 0, 0, 0, 0);
    sockets[5] = state_of(255, 0, 0, 0, 0);
    hsusb_silence_sequence(sockets, 6, 0, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, 2 * HSUSB_SILENCE_WRITES_PER_SOCKET);
    CHECK_EQ(seq_a.ops[0].socket, 3);
    CHECK_EQ(seq_a.ops[9].socket, 1);

    /* The repeat's `silent` doesn't count: the first entry for a socket
     * decides. */
    hsusb_reset_sequence(sockets, 6, 0, &seq_a);
    check_rules(&seq_a);
    CHECK_EQ(seq_a.size, 2 * (HSUSB_SILENCE_WRITES_PER_SOCKET + HSUSB_RESET_WRITES_PER_SOCKET));

    /* More entries than a sequence could hold, were they not skipped. */
    for (i = 0; i < COUNT(many); i++) {
        many[i] = state_of(2, 0, 0, 0, 0);
    }
    hsusb_reset_sequence(many, COUNT(many), 1, &seq_a);
    CHECK_EQ(seq_a.size, 18 + 16);
}

HSUSB_TEST_MAIN(
    HSUSB_TEST_ENTRY(test_silence_one_socket),
    HSUSB_TEST_ENTRY(test_silence_waits_once),
    HSUSB_TEST_ENTRY(test_settle_time_per_voice),
    HSUSB_TEST_ENTRY(test_volume_only_when_asked),
    HSUSB_TEST_ENTRY(test_reset_silent_socket),
    HSUSB_TEST_ENTRY(test_reset_silences_sounding),
    HSUSB_TEST_ENTRY(test_what_sequences_leave),
    HSUSB_TEST_ENTRY(test_silent_image),
    HSUSB_TEST_ENTRY(test_test_tone),
    HSUSB_TEST_ENTRY(test_bad_and_repeated_sockets)
)
