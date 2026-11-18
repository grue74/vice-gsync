/*
 * test_protocol.c - Tests of the HardSID USB wire format.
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

/** \file   test_protocol.c
 * \brief   The HardSID USB wire format on hand-made byte vectors
 *
 * Delay words with the 4-cycle floor, the 6-cycle floor of a write's delay
 * and their repayment, the package shapes, the two command blocks and the
 * status block, byte-exact with flipSID's tests/hardsid_protocol_test.cpp.
 * No USB anywhere.
 */

#include <stdint.h>

#include "hsusb_protocol.h"
#include "hsusb_sequences.h"
#include "hsusb_test.h"

typedef uint8_t package_t[HSUSB_PACKAGE_SIZE];

/* A package that starts with these bytes and is zero after them. */
static void package_of(package_t out, const uint8_t *head, size_t n)
{
    memset(out, 0, HSUSB_PACKAGE_SIZE);
    if (n > 0) {
        memcpy(out, head, n);
    }
}

#define COUNT(a) (sizeof (a) / sizeof (a)[0])

/* CHECK_MEM of a package against its head */
#define CHECK_PACKAGE(pkg, ...) \
    do { \
        static const uint8_t head_[] = { __VA_ARGS__ }; \
        package_t want_; \
        package_of(want_, head_, sizeof head_); \
        CHECK_MEM((pkg), want_, HSUSB_PACKAGE_SIZE); \
    } while (0)

#define CHECK_INFO(info, w, wr, cy) \
    do { \
        CHECK_EQ((info).words, (w)); \
        CHECK_EQ((info).writes, (wr)); \
        CHECK_EQ((info).cycles, (cy)); \
    } while (0)

/* One op into a fresh shape A encoder, and the package that makes. */
typedef struct single_s {
    int taken;
    hsusb_package_info_t info;
    package_t package;
    uint64_t debt;
} single_t;

static single_t encode_one(hsusb_op_t op)
{
    hsusb_encoder_t e;
    single_t s;

    memset(&s, 0, sizeof s);
    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    CHECK(hsusb_encoder_add(&e, &op));
    s.taken = hsusb_encoder_take(&e, s.package, &s.info);
    s.debt = hsusb_encoder_debt(&e);
    return s;
}

/* ------------------------------------------------------------------------ */
/* A reference decoder: what a unit would make of the packages */

typedef struct timed_write_s {
    uint64_t at;
    uint8_t socket, reg, value;
} timed_write_t;

#define MAX_TIMELINE_WRITES 100000

typedef struct timeline_s {
    uint64_t now;
    size_t count;
    timed_write_t writes[MAX_TIMELINE_WRITES];
} timeline_t;

typedef struct layout_s {
    size_t words;       /* before the end marker */
    size_t writes;
    uint64_t cycles;
    int end_marker;
    int zero_after_marker;
    int well_formed;    /* only words we may send, and no EE word under 4 cycles */
} layout_t;

static layout_t decode(const package_t package, timeline_t *timeline)
{
    layout_t layout;
    size_t word;

    memset(&layout, 0, sizeof layout);
    layout.zero_after_marker = 1;
    layout.well_formed = 1;
    for (word = 0; word < HSUSB_WORDS_PER_PACKAGE; word++) {
        uint8_t data = package[2 * word];
        uint8_t command = package[2 * word + 1];
        if (data == 0xFF && command == 0xFF) {
            size_t at;
            layout.end_marker = 1;
            for (at = 2 * word + 2; at < HSUSB_PACKAGE_SIZE; at++) {
                layout.zero_after_marker = layout.zero_after_marker && package[at] == 0;
            }
            break;
        }
        if (command == 0xEE) {
            layout.well_formed = layout.well_formed && data >= 4;
            timeline->now += data;
            layout.cycles += data;
        } else if (command == 0xEF) {
            layout.well_formed = layout.well_formed && data >= 1;
            timeline->now += (uint64_t)data << 8;
            layout.cycles += (uint64_t)data << 8;
        } else if (command < 0x80 && (command & 0x1F) <= 0x18) {
            if (timeline->count < MAX_TIMELINE_WRITES) {
                timed_write_t *w = &timeline->writes[timeline->count];
                w->at = timeline->now;
                w->socket = (uint8_t)(command >> 5);
                w->reg = (uint8_t)(command & 0x1F);
                w->value = data;
            }
            timeline->count++;
            layout.writes++;
        } else {
            layout.well_formed = 0;
        }
        layout.words++;
    }
    return layout;
}

/* Everything the shape promises about one package. */
static int shape_holds(hsusb_shape_t shape, const layout_t *layout)
{
    if (!layout->well_formed || layout->words == 0) {
        return 0;   /* an empty package would start with FF FF */
    }
    switch (shape) {
        case HSUSB_SHAPE_A:
            return layout->words <= HSUSB_SHAPE_A_MAX_WORDS && layout->end_marker
                   && layout->zero_after_marker;
        case HSUSB_SHAPE_B:
            return layout->words == HSUSB_WORDS_PER_PACKAGE && !layout->end_marker;
        case HSUSB_SHAPE_STREAM:
            /* The marker is never the last word: a zero word follows it, as in
             * shape A. */
            return layout->words == HSUSB_WORDS_PER_PACKAGE
                   ? !layout->end_marker
                   : layout->words <= HSUSB_SHAPE_A_MAX_WORDS && layout->end_marker
                     && layout->zero_after_marker;
    }
    return 0;
}

/* Big enough for the random streams; static, not on the stack. */
static timeline_t timeline_a;

static timeline_t *fresh_timeline(void)
{
    timeline_a.now = 0;
    timeline_a.count = 0;
    return &timeline_a;
}

/* ------------------------------------------------------------------------ */
/* Constants */

HSUSB_TEST(test_identity_and_geometry)
{
    CHECK_EQ(HSUSB_VENDOR_ID, 0x6581);
    CHECK_EQ(HSUSB_PRODUCT_4U, 0x8580);
    CHECK_EQ(HSUSB_PRODUCT_UPLAY, 0x8581);
    CHECK_EQ(HSUSB_PRODUCT_UNO, 0x8582);
    CHECK_EQ(HSUSB_ENDPOINT_OUT, 0x02);
    CHECK_EQ(HSUSB_ENDPOINT_IN, 0x81);
    CHECK_EQ(HSUSB_USB_PACKET_SIZE, 64);
    CHECK_EQ(HSUSB_PACKAGE_SIZE, 512);
    CHECK_EQ(HSUSB_WORDS_PER_PACKAGE, 256);
    CHECK_EQ(HSUSB_SHAPE_A_MAX_WORDS, 254);
    CHECK_EQ(HSUSB_VENDOR_TRANSFER_SIZE, 2048);
    CHECK_EQ(HSUSB_RING_SIZE, 8192);
    CHECK_EQ(HSUSB_RING_PACKAGES, 16);
    CHECK_EQ(HSUSB_RING_BASE + HSUSB_RING_SIZE - HSUSB_PACKAGE_SIZE, 0x3E00);
    CHECK_EQ(HSUSB_STATUS_SIZE, 64);
    CHECK_EQ(HSUSB_TRANSFER_TIMEOUT_MS, 250);
    CHECK_EQ(HSUSB_POLL_TIMEOUT_MS, 500);
    CHECK_EQ(HSUSB_MIN_WRITE_DELAY, 6);
}

/* ------------------------------------------------------------------------ */
/* Words */

HSUSB_TEST(test_write_word)
{
    single_t s;
    unsigned socket;
    unsigned reg;

    CHECK_EQ(hsusb_write_command(HSUSB_MODEL_4U, 0, 0x00), 0x00);
    CHECK_EQ(hsusb_write_command(HSUSB_MODEL_4U, 1, 0x04), 0x24);
    CHECK_EQ(hsusb_write_command(HSUSB_MODEL_4U, 3, 0x18), 0x78);

    s = encode_one(hsusb_write_op(0, 3, 0x18, 0x0F));
    CHECK_PACKAGE(s.package, 0x0F, 0x78, 0xFF, 0xFF);
    s = encode_one(hsusb_write_op(0, 1, 0x04, 0x41));
    CHECK_PACKAGE(s.package, 0x41, 0x24, 0xFF, 0xFF);
    s = encode_one(hsusb_write_op(0, 0, 0x00, 0x00));
    CHECK_PACKAGE(s.package, 0x00, 0x00, 0xFF, 0xFF);
    /* The delay comes first. */
    s = encode_one(hsusb_write_op(8, 2, 0x12, 0xFF));
    CHECK_PACKAGE(s.package, 0x08, 0xEE, 0xFF, 0x52, 0xFF, 0xFF);

    /* No write's command can be one of the three special ones. */
    for (socket = 0; socket < 4; socket++) {
        for (reg = 0; reg <= 0x18; reg++) {
            uint8_t command = hsusb_write_command(HSUSB_MODEL_4U, socket, reg);
            CHECK(command < 0x80);
            CHECK_EQ(command >> 5, socket);
            CHECK_EQ(command & 0x1F, reg);
        }
    }
}

typedef struct delay_case_s {
    uint32_t delay;
    uint8_t words[12];
    size_t size;
    uint64_t debt;
} delay_case_t;

HSUSB_TEST(test_delay_words)
{
    static const delay_case_t cases[] = {
        { 4, { 0x04, 0xEE }, 2, 0 },
        { 5, { 0x05, 0xEE }, 2, 0 },
        { 255, { 0xFF, 0xEE }, 2, 0 },
        { 256, { 0x01, 0xEF }, 2, 0 },
        { 0x0104, { 0x01, 0xEF, 0x04, 0xEE }, 4, 0 },
        { 0x1234, { 0x12, 0xEF, 0x34, 0xEE }, 4, 0 },
        { 0x4C1E, { 0x4C, 0xEF, 0x1E, 0xEE }, 4, 0 },
        { 0x4C00, { 0x4C, 0xEF }, 2, 0 },
        { 0xFF00, { 0xFF, 0xEF }, 2, 0 },
        { 65535, { 0xFF, 0xEF, 0xFF, 0xEE }, 4, 0 },
        /* Above one pair: FF EF words of 65,280 cycles, which always leave
         * 256 or more. */
        { 65536, { 0xFF, 0xEF, 0x01, 0xEF }, 4, 0 },
        { 65540, { 0xFF, 0xEF, 0x01, 0xEF, 0x04, 0xEE }, 6, 0 },
        { 0x1FFFF, { 0xFF, 0xEF, 0xFF, 0xEF, 0x01, 0xEF, 0xFF, 0xEE }, 8, 0 },
        { 0x20000, { 0xFF, 0xEF, 0xFF, 0xEF, 0x02, 0xEF }, 6, 0 },
        { 200000, { 0xFF, 0xEF, 0xFF, 0xEF, 0xFF, 0xEF, 0x10, 0xEF, 0x40, 0xEE }, 10, 0 },
        /* The floor: 1-3 cycles are sent as 4, also as the low word of a
         * pair. */
        { 1, { 0x04, 0xEE }, 2, 3 },
        { 2, { 0x04, 0xEE }, 2, 2 },
        { 3, { 0x04, 0xEE }, 2, 1 },
        { 0x0101, { 0x01, 0xEF, 0x04, 0xEE }, 4, 3 },
        { 0x0102, { 0x01, 0xEF, 0x04, 0xEE }, 4, 2 },
        { 0x0103, { 0x01, 0xEF, 0x04, 0xEE }, 4, 1 },
        { 0xFF02, { 0xFF, 0xEF, 0x04, 0xEE }, 4, 2 },
        { 65537, { 0xFF, 0xEF, 0x01, 0xEF, 0x04, 0xEE }, 6, 3 },
    };
    size_t i;

    for (i = 0; i < COUNT(cases); i++) {
        const delay_case_t *c = &cases[i];
        single_t s = encode_one(hsusb_delay_op(c->delay));
        uint8_t head[16];
        package_t want;
        layout_t layout;

        memcpy(head, c->words, c->size);
        head[c->size] = 0xFF;
        head[c->size + 1] = 0xFF;
        package_of(want, head, c->size + 2);
        CHECK_MEM(s.package, want, HSUSB_PACKAGE_SIZE);
        CHECK(s.taken);
        CHECK_EQ(s.info.words, c->size / 2);
        CHECK_EQ(s.info.writes, 0);
        /* What the unit waits is what was asked plus what the floor added. */
        CHECK_EQ(s.info.cycles, c->delay + c->debt);
        CHECK_EQ(s.debt, c->debt);

        layout = decode(s.package, fresh_timeline());
        CHECK(shape_holds(HSUSB_SHAPE_A, &layout));
        CHECK_EQ(layout.cycles, c->delay + c->debt);
    }
}

HSUSB_TEST(test_write_delay_floor)
{
    /* Measured: the unit takes 6 cycles for a delay of 4 or 5 and its write,
     * so that is what goes out, and the difference is on the books. */
    static const delay_case_t cases[] = {
        { 1, { 0x06, 0xEE }, 2, 5 },
        { 2, { 0x06, 0xEE }, 2, 4 },
        { 3, { 0x06, 0xEE }, 2, 3 },
        { 4, { 0x06, 0xEE }, 2, 2 },
        { 5, { 0x06, 0xEE }, 2, 1 },
        { 6, { 0x06, 0xEE }, 2, 0 },
        { 7, { 0x07, 0xEE }, 2, 0 },
        { 255, { 0xFF, 0xEE }, 2, 0 },
        { 256, { 0x01, 0xEF }, 2, 0 },
        /* Only the whole delay counts: 04 EE after an EF word is exact on the
         * unit. */
        { 0x0104, { 0x01, 0xEF, 0x04, 0xEE }, 4, 0 },
        { 0x0105, { 0x01, 0xEF, 0x05, 0xEE }, 4, 0 },
        /* The EE word's own floor is still 4. */
        { 0x0102, { 0x01, 0xEF, 0x04, 0xEE }, 4, 2 },
        { 65540, { 0xFF, 0xEF, 0x01, 0xEF, 0x04, 0xEE }, 6, 0 },
    };
    size_t i;
    single_t s;
    uint32_t delay;

    for (i = 0; i < COUNT(cases); i++) {
        const delay_case_t *c = &cases[i];
        uint8_t head[16];
        package_t want;

        s = encode_one(hsusb_write_op(c->delay, 2, 0x18, 0x0F));
        memcpy(head, c->words, c->size);
        head[c->size] = 0x0F;
        head[c->size + 1] = 0x58;
        head[c->size + 2] = 0xFF;
        head[c->size + 3] = 0xFF;
        package_of(want, head, c->size + 4);
        CHECK_MEM(s.package, want, HSUSB_PACKAGE_SIZE);
        CHECK(s.taken);
        CHECK_EQ(s.info.words, c->size / 2 + 1);
        CHECK_EQ(s.info.writes, 1);
        CHECK_EQ(s.info.cycles, c->delay + c->debt);
        CHECK_EQ(s.debt, c->debt);
    }

    /* With no write after it a delay word is exact from 4: nothing is
     * added. */
    for (delay = 4; delay <= 5; delay++) {
        uint8_t head[4];
        package_t want;

        head[0] = (uint8_t)delay;
        head[1] = 0xEE;
        head[2] = 0xFF;
        head[3] = 0xFF;
        package_of(want, head, 4);
        s = encode_one(hsusb_delay_op(delay));
        CHECK_MEM(s.package, want, HSUSB_PACKAGE_SIZE);
        CHECK_EQ(s.debt, 0);
    }

    /* A write the wire can't carry leaves its delay as it was sent: 6, and 3
     * owed. */
    s = encode_one(hsusb_write_op(3, 4, 0x00, 0x01));
    CHECK_PACKAGE(s.package, 0x06, 0xEE, 0xFF, 0xFF);
    CHECK_EQ(s.debt, 3);
}

static int add(hsusb_encoder_t *e, hsusb_op_t op)
{
    return hsusb_encoder_add(e, &op);
}

HSUSB_TEST(test_delay_zero)
{
    hsusb_encoder_t e;
    package_t package;
    hsusb_package_info_t info;
    static const uint8_t marker[] = { 0xAB };

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    package_of(package, marker, 1);
    CHECK(add(&e, hsusb_delay_op(0)));
    CHECK(hsusb_encoder_empty(&e));
    CHECK(!hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0xAB);

    /* Between two writes too. */
    CHECK(add(&e, hsusb_write_op(0, 2, 0x00, 0x11)));
    CHECK(add(&e, hsusb_write_op(0, 2, 0x01, 0x22)));
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x11, 0x40, 0x22, 0x41, 0xFF, 0xFF);
}

HSUSB_TEST(test_debt_repaid)
{
    hsusb_encoder_t e;
    package_t package;
    hsusb_package_info_t info;

    /* at once, when the next delay has the room */
    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    add(&e, hsusb_write_op(2, 0, 0x00, 0xA1));      /* sent as 6: 4 owed */
    CHECK_EQ(hsusb_encoder_debt(&e), 4);
    add(&e, hsusb_write_op(10, 0, 0x01, 0xA2));     /* 10 - 4 */
    CHECK_EQ(hsusb_encoder_debt(&e), 0);
    add(&e, hsusb_write_op(10, 0, 0x02, 0xA3));     /* nothing owed any more */
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x06, 0xEE, 0xA1, 0x00, 0x06, 0xEE, 0xA2, 0x01, 0x0A, 0xEE,
                  0xA3, 0x02, 0xFF, 0xFF);
    CHECK_EQ(info.cycles, 22);
    CHECK_EQ(info.writes, 3);

    /* never below 6 cycles before a write: the gap between two writes stays
     * legal */
    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    add(&e, hsusb_write_op(1, 0, 0x00, 0xA1));      /* 5 owed */
    add(&e, hsusb_write_op(7, 0, 0x01, 0xA2));      /* can give 1 */
    CHECK_EQ(hsusb_encoder_debt(&e), 4);
    add(&e, hsusb_write_op(6, 0, 0x02, 0xA3));      /* can give nothing */
    add(&e, hsusb_write_op(0, 0, 0x03, 0xA4));      /* nor can no delay at all */
    CHECK_EQ(hsusb_encoder_debt(&e), 4);
    add(&e, hsusb_write_op(100, 0, 0x04, 0xA5));    /* the rest */
    CHECK_EQ(hsusb_encoder_debt(&e), 0);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x06, 0xEE, 0xA1, 0x00, 0x06, 0xEE, 0xA2, 0x01, 0x06, 0xEE,
                  0xA3, 0x02, 0xA4, 0x03, 0x60, 0xEE, 0xA5, 0x04, 0xFF, 0xFF);

    /* a delay with no write gives down to 4 cycles, a write's delay down to 6 */
    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    add(&e, hsusb_write_op(1, 0, 0x00, 0xA1));      /* 5 owed */
    add(&e, hsusb_delay_op(7));                     /* gives 3 */
    CHECK_EQ(hsusb_encoder_debt(&e), 2);
    add(&e, hsusb_delay_op(4));                     /* can give nothing */
    CHECK_EQ(hsusb_encoder_debt(&e), 2);
    add(&e, hsusb_write_op(7, 0, 0x01, 0xA2));      /* gives 1 */
    CHECK_EQ(hsusb_encoder_debt(&e), 1);
    add(&e, hsusb_write_op(5, 0, 0x02, 0xA3));      /* under its floor itself: 1 more owed */
    CHECK_EQ(hsusb_encoder_debt(&e), 2);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x06, 0xEE, 0xA1, 0x00, 0x04, 0xEE, 0x04, 0xEE, 0x06, 0xEE,
                  0xA2, 0x01, 0x06, 0xEE, 0xA3, 0x02, 0xFF, 0xFF);
    CHECK_EQ(info.cycles, 1 + 7 + 4 + 7 + 5 + 2);

    /* debts add up, and a repaid delay is floored again if it must be */
    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    add(&e, hsusb_delay_op(0x0102));    /* 01 EF 04 EE: 2 owed */
    add(&e, hsusb_delay_op(3));         /* 04 EE: 3 owed */
    CHECK_EQ(hsusb_encoder_debt(&e), 3);
    add(&e, hsusb_delay_op(0x0305));    /* less 3 is 0x0302: 03 EF 04 EE, 2 owed again */
    CHECK_EQ(hsusb_encoder_debt(&e), 2);
    add(&e, hsusb_delay_op(0x0306));    /* less 2 is 0x0304: exact */
    CHECK_EQ(hsusb_encoder_debt(&e), 0);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x01, 0xEF, 0x04, 0xEE, 0x04, 0xEE, 0x03, 0xEF, 0x04, 0xEE,
                  0x03, 0xEF, 0x04, 0xEE, 0xFF, 0xFF);
    CHECK_EQ(info.cycles, 0x0102 + 3 + 0x0305 + 0x0306);

    /* across packages */
    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    add(&e, hsusb_write_op(3, 1, 0x00, 0x01));
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_EQ(hsusb_encoder_debt(&e), 3);
    add(&e, hsusb_write_op(50, 1, 0x01, 0x02));
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x2F, 0xEE, 0x02, 0x21, 0xFF, 0xFF);
    CHECK_EQ(hsusb_encoder_debt(&e), 0);
}

HSUSB_TEST(test_rejected_write)
{
    hsusb_encoder_t e;
    package_t package;
    hsusb_package_info_t info;
    hsusb_op_t op;

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    op = hsusb_write_op(0, 4, 0x00, 0);
    CHECK(!hsusb_op_valid(&op));
    op = hsusb_write_op(0, 0, 0x19, 0);
    CHECK(!hsusb_op_valid(&op));
    /* Wrapping a socket of 256 to 0 would make it valid: it saturates. */
    op = hsusb_write_op(0, 256, 0x00, 0);
    CHECK(!hsusb_op_valid(&op));
    op = hsusb_delay_op(5);
    CHECK(hsusb_op_valid(&op));
    /* Socket 7, register $0E would read as a delay command; register $1F on
     * socket 7 as the end marker's command. */
    CHECK(add(&e, hsusb_write_op(16, 7, 0x0E, 0x99)));
    CHECK(add(&e, hsusb_write_op(16, 7, 0x1F, 0xFF)));
    CHECK(add(&e, hsusb_write_op(16, 0, 0x19, 0x99)));
    CHECK(add(&e, hsusb_write_op(16, 3, 0x18, 0x0F)));
    CHECK_EQ(hsusb_encoder_rejected(&e), 3);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x10, 0xEE, 0x10, 0xEE, 0x10, 0xEE, 0x10, 0xEE, 0x0F, 0x78,
                  0xFF, 0xFF);
    CHECK_EQ(info.writes, 1);
    CHECK_EQ(info.cycles, 64);
}

/* ------------------------------------------------------------------------ */
/* Shape A */

/* Zero-delay writes with a recognisable value in each. */
static hsusb_op_t numbered_write(size_t index)
{
    return hsusb_write_op(0, (unsigned)(index % 4), (unsigned)(index % 25),
                          (unsigned)((index * 7 + 1) & 0xFF));
}

/* The bytes of numbered writes first..first+count-1 at out; returns the
 * number of bytes. */
static size_t numbered_write_bytes(uint8_t *out, size_t first, size_t count)
{
    size_t n = 0;
    size_t index;

    for (index = first; index < first + count; index++) {
        out[n++] = (uint8_t)((index * 7 + 1) & 0xFF);
        out[n++] = (uint8_t)(((index % 4) << 5) | (index % 25));
    }
    return n;
}

HSUSB_TEST(test_shape_a_capacity)
{
    hsusb_encoder_t e;
    package_t package;
    package_t want;
    hsusb_package_info_t info;
    uint8_t expected[HSUSB_PACKAGE_SIZE];
    size_t n;
    size_t i;

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    for (i = 0; i < 254; i++) {
        CHECK(add(&e, numbered_write(i)));
    }
    CHECK_EQ(hsusb_encoder_words(&e), 254);
    CHECK(!hsusb_encoder_full(&e));
    /* One more is accepted and held for the next package; then it says
     * full. */
    CHECK(add(&e, numbered_write(254)));
    CHECK(hsusb_encoder_full(&e));
    CHECK(!add(&e, numbered_write(255)));
    CHECK_EQ(hsusb_encoder_words(&e), 254);

    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_INFO(info, 254, 254, 0);
    n = numbered_write_bytes(expected, 0, 254);
    expected[n++] = 0xFF;
    expected[n++] = 0xFF;
    expected[n++] = 0x00;
    expected[n++] = 0x00;
    CHECK_EQ(n, 512);
    package_of(want, expected, n);
    CHECK_MEM(package, want, HSUSB_PACKAGE_SIZE);

    /* The held write opened the next package. */
    CHECK(!hsusb_encoder_full(&e));
    CHECK_EQ(hsusb_encoder_words(&e), 1);
    CHECK(add(&e, numbered_write(255)));
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_INFO(info, 2, 2, 0);
    n = numbered_write_bytes(expected, 254, 2);
    expected[n++] = 0xFF;
    expected[n++] = 0xFF;
    package_of(want, expected, n);
    CHECK_MEM(package, want, HSUSB_PACKAGE_SIZE);
    CHECK(!hsusb_encoder_take(&e, package, &info));
}

HSUSB_TEST(test_add_many_stops_at_full)
{
    static hsusb_op_t ops[300];
    hsusb_encoder_t e;
    package_t package;
    hsusb_package_info_t info;
    size_t i;

    for (i = 0; i < 300; i++) {
        ops[i] = numbered_write(i);
    }
    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    CHECK_EQ(hsusb_encoder_add_many(&e, ops, 300), 255);   /* 254 in the package and one held */
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_EQ(hsusb_encoder_add_many(&e, ops + 255, 45), 45);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_EQ(info.words, 46);
}

static void fill_to(hsusb_encoder_t *e, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++) {
        CHECK(add(e, numbered_write(i)));
    }
}

static int word_is(const package_t p, size_t word, uint8_t data, uint8_t command)
{
    return p[2 * word] == data && p[2 * word + 1] == command;
}

HSUSB_TEST(test_no_straddling)
{
    hsusb_encoder_t e;
    package_t first;
    package_t second;
    hsusb_package_info_t info;
    uint32_t delay;
    size_t i;

    /* 0x1234: one EE word here, the rest as its own pair in the next */
    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    fill_to(&e, 253);
    CHECK(add(&e, hsusb_write_op(0x1234, 3, 0x18, 0x0F)));
    CHECK(hsusb_encoder_full(&e));
    CHECK_EQ(hsusb_encoder_held_cycles(&e), 0x1234 - 255);
    CHECK(hsusb_encoder_take(&e, first, &info));
    CHECK_INFO(info, 254, 253, 255);
    CHECK(word_is(first, 253, 0xFF, 0xEE));
    CHECK(word_is(first, 254, 0xFF, 0xFF));
    CHECK_EQ(hsusb_encoder_held_cycles(&e), 0);
    CHECK(hsusb_encoder_take(&e, second, &info));
    /* 0x1234 - 255 = 0x1135. */
    CHECK_PACKAGE(second, 0x11, 0xEF, 0x35, 0xEE, 0x0F, 0x78, 0xFF, 0xFF);
    CHECK_INFO(info, 3, 1, 0x1135);
    CHECK_EQ(hsusb_encoder_debt(&e), 0);

    /* 257-260: both parts stay at 4 cycles or more, and nothing is owed */
    for (delay = 257; delay <= 260; delay++) {
        uint8_t part = (uint8_t)(delay - 4 < 255 ? delay - 4 : 255);
        uint8_t head[4];
        package_t want;

        hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
        fill_to(&e, 253);
        CHECK(add(&e, hsusb_delay_op(delay)));
        CHECK(hsusb_encoder_take(&e, first, &info));
        CHECK(word_is(first, 253, part, 0xEE));
        CHECK(hsusb_encoder_take(&e, second, &info));
        head[0] = (uint8_t)(delay - part);
        head[1] = 0xEE;
        head[2] = 0xFF;
        head[3] = 0xFF;
        package_of(want, head, 4);
        CHECK_MEM(second, want, HSUSB_PACKAGE_SIZE);
        CHECK_EQ(hsusb_encoder_debt(&e), 0);
    }

    /* a delay of one word still goes into the last slot */
    {
        static const struct {
            uint32_t delay;
            uint8_t data, command;
        } cases[] = { { 0x0200, 0x02, 0xEF }, { 100, 0x64, 0xEE }, { 2, 0x06, 0xEE } };

        for (i = 0; i < COUNT(cases); i++) {
            hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
            fill_to(&e, 253);
            CHECK(add(&e, hsusb_write_op(cases[i].delay, 3, 0x18, 0x0F)));
            CHECK_EQ(hsusb_encoder_held_cycles(&e), 0);
            CHECK(hsusb_encoder_take(&e, first, &info));
            CHECK(word_is(first, 253, cases[i].data, cases[i].command));
            /* Its write opens the next package. */
            CHECK(hsusb_encoder_take(&e, second, &info));
            CHECK_PACKAGE(second, 0x0F, 0x78, 0xFF, 0xFF);
        }
    }

    /* with two words of room the pair fits */
    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    fill_to(&e, 252);
    CHECK(add(&e, hsusb_write_op(0x1234, 3, 0x18, 0x0F)));
    CHECK(hsusb_encoder_take(&e, first, &info));
    CHECK(word_is(first, 252, 0x12, 0xEF));
    CHECK(word_is(first, 253, 0x34, 0xEE));
    CHECK(hsusb_encoder_take(&e, second, &info));
    CHECK_PACKAGE(second, 0x0F, 0x78, 0xFF, 0xFF);

    /* shape B: the same in its last slot, word 255 */
    hsusb_encoder_init(&e, HSUSB_SHAPE_B, HSUSB_MODEL_4U);
    fill_to(&e, 255);
    CHECK(add(&e, hsusb_write_op(0x1234, 3, 0x18, 0x0F)));
    CHECK(hsusb_encoder_take(&e, first, &info));
    CHECK_INFO(info, 256, 255, 255);
    CHECK(word_is(first, 255, 0xFF, 0xEE));
    CHECK_EQ(hsusb_encoder_words(&e), 3);  /* 11 EF 35 EE and the write */

    /* a delay too long for a whole package carries on in the next */
    {
        /* 254 FF EF words fill a shape A package: 16.6 s. Nothing real does
         * this. */
        uint32_t longest = 254u * 0xFF00u + 0xFF00u + 0x0204u;

        hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
        CHECK(add(&e, hsusb_write_op(longest, 0, 0x00, 0x55)));
        CHECK(hsusb_encoder_full(&e));
        CHECK(hsusb_encoder_take(&e, first, &info));
        CHECK_INFO(info, 254, 0, 254u * 0xFF00u);
        CHECK(hsusb_encoder_take(&e, second, &info));
        CHECK_PACKAGE(second, 0xFF, 0xEF, 0x02, 0xEF, 0x04, 0xEE, 0x55, 0x00, 0xFF, 0xFF);
    }
}

/* ------------------------------------------------------------------------ */
/* Shape B */

/* `count` words of 04 EE from byte `at` of a buffer; returns the next byte. */
static size_t fours(uint8_t *out, size_t at, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++) {
        out[at++] = 0x04;
        out[at++] = 0xEE;
    }
    return at;
}

HSUSB_TEST(test_shape_b)
{
    hsusb_encoder_t e;
    package_t package;
    package_t want;
    hsusb_package_info_t info;
    uint8_t expected[HSUSB_PACKAGE_SIZE];
    size_t n;

    /* a full package is sent as it is */
    hsusb_encoder_init(&e, HSUSB_SHAPE_B, HSUSB_MODEL_4U);
    fill_to(&e, 256);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_INFO(info, 256, 256, 0);
    n = numbered_write_bytes(expected, 0, 256);
    CHECK_MEM(package, expected, HSUSB_PACKAGE_SIZE);
    CHECK(!hsusb_encoder_take(&e, package, &info));

    /* 1,024 cycles are 256 words of 4 */
    hsusb_encoder_init(&e, HSUSB_SHAPE_B, HSUSB_MODEL_4U);
    add(&e, hsusb_delay_op(1024));
    CHECK(hsusb_encoder_take(&e, package, &info));
    n = fours(expected, 0, 256);
    CHECK_MEM(package, expected, HSUSB_PACKAGE_SIZE);
    CHECK_INFO(info, 256, 0, 1024);
    CHECK_EQ(hsusb_encoder_debt(&e), 0);

    /* a 15 ms filler: split into words of 4 or more, the same 15,000
     * cycles */
    hsusb_encoder_init(&e, HSUSB_SHAPE_B, HSUSB_MODEL_4U);
    add(&e, hsusb_delay_op(15000));     /* 3A EF 98 EE before the fill */
    CHECK(hsusb_encoder_take(&e, package, &info));
    /* 0x36 * 256 + 0xA0 + 254 * 4 = 15,000. */
    expected[0] = 0x36;
    expected[1] = 0xEF;
    expected[2] = 0xA0;
    expected[3] = 0xEE;
    n = fours(expected, 4, 254);
    CHECK_EQ(n, 512);
    CHECK_MEM(package, expected, HSUSB_PACKAGE_SIZE);
    CHECK_INFO(info, 256, 0, 15000);
    CHECK_EQ(hsusb_encoder_debt(&e), 0);

    /* the fill comes from the last delays: the front stays as written */
    {
        static const uint8_t front[] = {
            0x04, 0xEE, 0x08, 0xEE, 0x41, 0x44, 0x01, 0xEF,
            0x2C, 0xEE, 0x11, 0x4B, 0x0F, 0xEF, 0xA8, 0xEE
        };

        hsusb_encoder_init(&e, HSUSB_SHAPE_B, HSUSB_MODEL_4U);
        add(&e, hsusb_delay_op(4));     /* the throwaway first delay of an epoch */
        add(&e, hsusb_write_op(8, 2, 0x04, 0x41));
        add(&e, hsusb_write_op(300, 2, 0x0B, 0x11));
        add(&e, hsusb_delay_op(5000));  /* the filler: 13 EF 88 EE before the fill */
        CHECK(hsusb_encoder_take(&e, package, &info));
        /* 248 words to add: the 0x88 gives 33 (34 words of 4), the 13 EF the
         * other 215 (0x0F * 256 + 0xA8 + 214 * 4 = 4,864). */
        memcpy(expected, front, sizeof front);
        n = fours(expected, sizeof front, 214 + 34);
        CHECK_EQ(n, 512);
        CHECK_MEM(package, expected, HSUSB_PACKAGE_SIZE);
        CHECK_INFO(info, 256, 2, 4 + 8 + 300 + 5000);
        CHECK_EQ(hsusb_encoder_debt(&e), 0);
    }

    /* too little delay to split: 4-cycle words on credit, repaid later */
    hsusb_encoder_init(&e, HSUSB_SHAPE_B, HSUSB_MODEL_4U);
    add(&e, hsusb_write_op(0, 3, 0x18, 0x0F));
    CHECK(hsusb_encoder_take(&e, package, &info));
    expected[0] = 0x0F;
    expected[1] = 0x78;
    n = fours(expected, 2, 255);
    package_of(want, expected, n);
    CHECK_MEM(package, want, HSUSB_PACKAGE_SIZE);
    CHECK_INFO(info, 256, 1, 1020);
    CHECK_EQ(hsusb_encoder_debt(&e), 1020);

    /* The next delay pays for it, down to a write's floor. */
    add(&e, hsusb_write_op(1000, 3, 0x18, 0x00));
    CHECK_EQ(hsusb_encoder_debt(&e), 1020 - (1000 - HSUSB_MIN_WRITE_DELAY));
    add(&e, hsusb_write_op(2048, 3, 0x18, 0x0F));
    CHECK_EQ(hsusb_encoder_debt(&e), 0);
    CHECK(hsusb_encoder_take(&e, package, &info));
    /* 06 EE, the write, then 2,022 and the write (07 EF E6 EE before the fill
     * splits it); 251 words to add. */
    CHECK_EQ(package[0], 0x06);
    CHECK_EQ(package[1], 0xEE);
    CHECK_EQ(package[2], 0x00);
    CHECK_EQ(package[3], 0x78);
    CHECK_EQ(info.cycles, 6 + 2022);
    CHECK_EQ(hsusb_encoder_debt(&e), 0);
}

/* `writes` words taken, then one delay: the fill has to make 256 - writes
 * delay words of it. Every whole 4 cycles of the delay can be a word; the
 * words still missing are lent. */
static size_t fill_packages;
static size_t fill_too_long;
static size_t fill_bad;

static void run_fill(size_t writes, uint32_t delay)
{
    hsusb_encoder_t e;
    package_t package;
    hsusb_package_info_t info;
    uint64_t floor_debt;
    uint64_t sent;
    uint64_t delay_words;
    uint64_t lent;
    layout_t layout;
    timeline_t *timeline = fresh_timeline();
    size_t i;
    int taken;
    int ok;

    hsusb_encoder_init(&e, HSUSB_SHAPE_B, HSUSB_MODEL_4U);
    for (i = 0; i < writes; i++) {
        add(&e, numbered_write(i));
    }
    add(&e, hsusb_delay_op(delay));
    if (hsusb_encoder_full(&e)) {
        fill_too_long++;    /* the delay didn't fit the room: not a fill */
        return;
    }
    floor_debt = hsusb_encoder_debt(&e);
    memset(package, 0, sizeof package);
    taken = hsusb_encoder_take(&e, package, &info);
    layout = decode(package, timeline);
    sent = delay + floor_debt;
    delay_words = 256 - writes;
    lent = sent / 4 >= delay_words ? 0 : 4 * (delay_words - sent / 4);
    ok = taken && shape_holds(HSUSB_SHAPE_B, &layout) && layout.writes == writes
         && layout.cycles == sent + lent && info.cycles == layout.cycles
         && hsusb_encoder_debt(&e) == floor_debt + lent && hsusb_encoder_held_cycles(&e) == 0
         && hsusb_encoder_empty(&e);
    fill_packages++;
    if (!ok) {
        fill_bad++;
        if (fill_bad <= 10) {
            fprintf(stderr, "fill: writes %u, delay %u\n", (unsigned)writes, (unsigned)delay);
        }
    }
}

HSUSB_TEST(test_shape_b_fill_exact)
{
    static const uint32_t lows[] = { 0, 1, 3, 4, 5, 0x80, 0xFC, 0xFF };
    static const uint32_t longs[] = { 65536, 65537, 70000, 131072, 200000, 1000003 };
    size_t writes;
    uint32_t delay;
    uint32_t high;
    size_t i;

    fill_packages = 0;
    fill_too_long = 0;
    fill_bad = 0;
    for (writes = 0; writes <= 254; writes += (writes < 16 || writes > 236) ? 1 : 9) {
        for (delay = 1; delay <= 1100; delay++) {
            run_fill(writes, delay);
        }
        for (high = 1; high <= 255; high += 2) {
            for (i = 0; i < COUNT(lows); i++) {
                run_fill(writes, (high << 8) | lows[i]);
            }
        }
        for (i = 0; i < COUNT(longs); i++) {
            run_fill(writes, longs[i]);
        }
    }
    CHECK(fill_packages > 100000);
    /* Only the delays above one pair, in the last two or three words of
     * room. */
    CHECK(fill_too_long < 40);
    CHECK_EQ(fill_bad, 0);
}

/* ------------------------------------------------------------------------ */
/* The vendor's way */

HSUSB_TEST(test_stream_transfer)
{
    static uint8_t transfer[2 * HSUSB_VENDOR_TRANSFER_SIZE + HSUSB_PACKAGE_SIZE];
    static uint8_t expected[1030 * 4];
    hsusb_encoder_t e;
    package_t package;
    package_t want;
    hsusb_package_info_t info;
    uint8_t tail[HSUSB_PACKAGE_SIZE];
    size_t transferred = 0;
    size_t n = 0;
    size_t i;

    /* 1,030 writes, each after a 16-cycle delay: 2,060 words. */
    hsusb_encoder_init(&e, HSUSB_SHAPE_STREAM, HSUSB_MODEL_4U);
    for (i = 0; i < 1030; i++) {
        hsusb_op_t op = numbered_write(i);
        op.delay = 16;
        while (!hsusb_encoder_add(&e, &op)) {
            CHECK(hsusb_encoder_take(&e, package, &info));
            CHECK_INFO(info, 256, 128, 128 * 16);
            if (transferred + HSUSB_PACKAGE_SIZE <= sizeof transfer) {
                memcpy(transfer + transferred, package, HSUSB_PACKAGE_SIZE);
            }
            transferred += HSUSB_PACKAGE_SIZE;
        }
        expected[n++] = 0x10;
        expected[n++] = 0xEE;
        n += numbered_write_bytes(expected + n, i, 1);
    }
    /* Eight full packages, two transfers, with no FF FF anywhere in them. */
    CHECK_EQ(transferred, 2 * HSUSB_VENDOR_TRANSFER_SIZE);
    CHECK_MEM(transfer, expected, 2 * HSUSB_VENDOR_TRANSFER_SIZE);

    /* The flush: the part-filled rest ends with FF FF and zeros. */
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_INFO(info, 12, 6, 6 * 16);
    memcpy(tail, expected + 4096, n - 4096);
    tail[n - 4096] = 0xFF;
    tail[n - 4096 + 1] = 0xFF;
    package_of(want, tail, n - 4096 + 2);
    CHECK_MEM(package, want, HSUSB_PACKAGE_SIZE);

    /* 254 words: the marker, and a zero word after it. */
    fill_to(&e, 254);
    CHECK(hsusb_encoder_take(&e, package, &info));
    n = numbered_write_bytes(tail, 0, 254);
    tail[n++] = 0xFF;
    tail[n++] = 0xFF;
    package_of(want, tail, n);
    CHECK_MEM(package, want, HSUSB_PACKAGE_SIZE);
    CHECK_EQ(package[510], 0x00);
    CHECK_EQ(package[511], 0x00);
}

HSUSB_TEST(test_stream_flush_255)
{
    /* FF FF in bytes 510-511 would have nothing after it in its package: if
     * it swallows the next word (unverified), that is the first word of
     * whatever is sent next. */
    hsusb_encoder_t e;
    package_t package;
    package_t want;
    hsusb_package_info_t info;
    uint8_t expected[HSUSB_PACKAGE_SIZE];
    size_t n;
    size_t words;
    layout_t layout;
    timeline_t *timeline;

    /* writes only: one 4-cycle word on credit, repaid from the next delay */
    hsusb_encoder_init(&e, HSUSB_SHAPE_STREAM, HSUSB_MODEL_4U);
    fill_to(&e, 255);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_INFO(info, 256, 255, 4);
    n = numbered_write_bytes(expected, 0, 255);
    expected[n++] = 0x04;
    expected[n++] = 0xEE;
    package_of(want, expected, n);
    CHECK_MEM(package, want, HSUSB_PACKAGE_SIZE);
    CHECK_EQ(hsusb_encoder_debt(&e), 4);

    CHECK(add(&e, hsusb_delay_op(100)));
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x60, 0xEE, 0xFF, 0xFF);
    CHECK_EQ(hsusb_encoder_debt(&e), 0);

    /* with a delay to split: the same cycles in one more word */
    hsusb_encoder_init(&e, HSUSB_SHAPE_STREAM, HSUSB_MODEL_4U);
    CHECK(add(&e, hsusb_delay_op(100)));
    fill_to(&e, 254);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_EQ(info.words, 256);
    CHECK_EQ(info.writes, 254);
    CHECK_EQ(info.cycles, 100);
    CHECK_EQ(hsusb_encoder_debt(&e), 0);
    timeline = fresh_timeline();
    layout = decode(package, timeline);
    CHECK(layout.well_formed);
    CHECK_EQ(layout.words, 256);
    CHECK(!layout.end_marker);
    CHECK_EQ(layout.cycles, 100);
    CHECK_EQ(timeline->count, 254);
    CHECK_EQ(timeline->writes[0].at, 100);

    /* no package of any length ends with the marker */
    for (words = 1; words <= 256; words++) {
        hsusb_encoder_init(&e, HSUSB_SHAPE_STREAM, HSUSB_MODEL_4U);
        fill_to(&e, words);
        CHECK(hsusb_encoder_take(&e, package, &info));
        CHECK(!(package[510] == 0xFF && package[511] == 0xFF));
    }
}

/* ------------------------------------------------------------------------ */
/* Invariants over many streams */

HSUSB_TEST(test_first_word_never_marker)
{
    static const hsusb_shape_t shapes[] = { HSUSB_SHAPE_A, HSUSB_SHAPE_B, HSUSB_SHAPE_STREAM };
    static const uint8_t marker[] = { 0x12, 0x34 };
    size_t i;

    for (i = 0; i < COUNT(shapes); i++) {
        hsusb_encoder_t e;
        package_t package;
        package_t made;
        hsusb_package_info_t info;

        /* Nothing to send makes no package at all: FF FF up front would be
         * "set mode". */
        package_of(package, marker, 2);
        hsusb_encoder_init(&e, shapes[i], HSUSB_MODEL_4U);
        CHECK(!hsusb_encoder_take(&e, package, &info));
        add(&e, hsusb_delay_op(0));
        add(&e, hsusb_delay_op(0));
        CHECK(!hsusb_encoder_take(&e, package, &info));
        CHECK_PACKAGE(package, 0x12, 0x34);

        /* A write of $FF to the highest command there is. */
        add(&e, hsusb_write_op(0, 3, 0x18, 0xFF));
        CHECK(hsusb_encoder_take(&e, made, &info));
        CHECK_EQ(made[0], 0xFF);
        CHECK_EQ(made[1], 0x78);
        CHECK(!hsusb_encoder_take(&e, package, &info));
    }
}

/* A small deterministic generator (xorshift64*); the streams only need to be
 * varied, not the same as flipSID's mt19937. */
static uint64_t rng_state;

static uint32_t pick(uint32_t low, uint32_t high)
{
    uint64_t x = rng_state;

    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return low + (uint32_t)(((x * 2685821657736338717ULL) >> 32) % ((uint64_t)high - low + 1));
}

typedef struct random_run_s {
    hsusb_encoder_t encoder;
    hsusb_shape_t shape;
    timeline_t *timeline;
    uint64_t info_cycles;
    uint64_t info_writes;
    size_t packages;
    size_t bad_shape;
    size_t bad_info;
    size_t first_word_marker;
} random_run_t;

static int take_one(random_run_t *r)
{
    package_t package;
    hsusb_package_info_t info;
    uint64_t before;
    size_t writes_before;
    layout_t layout;

    if (!hsusb_encoder_take(&r->encoder, package, &info)) {
        return 0;
    }
    before = r->timeline->now;
    writes_before = r->timeline->count;
    layout = decode(package, r->timeline);
    r->packages++;
    r->bad_shape += shape_holds(r->shape, &layout) ? 0 : 1;
    r->first_word_marker += (package[0] == 0xFF && package[1] == 0xFF) ? 1 : 0;
    r->bad_info += (info.words == layout.words && info.cycles == r->timeline->now - before
                    && info.writes == r->timeline->count - writes_before) ? 0 : 1;
    r->info_cycles += info.cycles;
    r->info_writes += info.writes;
    return 1;
}

#define RANDOM_OPS 60000

static timed_write_t asked[RANDOM_OPS];
static uint64_t asked_gap[RANDOM_OPS];  /* the delay in front of each write */

HSUSB_TEST(test_random_streams)
{
    static const hsusb_shape_t shapes[] = { HSUSB_SHAPE_A, HSUSB_SHAPE_B, HSUSB_SHAPE_STREAM };
    static random_run_t run;
    size_t s;

    for (s = 0; s < COUNT(shapes); s++) {
        random_run_t *r = &run;
        size_t asked_count = 0;
        uint64_t asked_now = 0;
        size_t wrong_write = 0;
        size_t early = 0;
        size_t gap_too_short = 0;
        uint64_t worst_late = 0;
        size_t i;

        memset(r, 0, sizeof *r);
        r->shape = shapes[s];
        r->timeline = fresh_timeline();
        hsusb_encoder_init(&r->encoder, shapes[s], HSUSB_MODEL_4U);
        rng_state = 0x6581u + (uint64_t)s * 0x9E3779B97F4A7C15ULL;

        for (i = 0; i < RANDOM_OPS; i++) {
            uint32_t delay = 0;
            hsusb_op_t op;

            switch (pick(0, 9)) {
                case 0:
                    delay = 0;
                    break;
                case 1:
                    delay = pick(1, 3);
                    break;
                case 2:
                case 3:
                case 4:
                    delay = pick(4, 40);
                    break;
                case 5:
                case 6:
                    delay = pick(41, 600);
                    break;
                case 7:
                    delay = pick(1, 80) << 8;
                    delay |= pick(0, 4);    /* a low byte of 1-3 is floored */
                    break;
                case 8:
                    delay = pick(601, 30000);
                    break;
                default:
                    delay = pick(0, 99) == 0 ? pick(60000, 300000) : pick(4, 20000);
                    break;
            }
            op = hsusb_delay_op(delay);
            if (pick(0, 4) != 0) {
                op = hsusb_write_op(delay, pick(0, 3), pick(0, 0x18), pick(0, 255));
            }
            while (!hsusb_encoder_add(&r->encoder, &op)) {
                if (!take_one(r)) {
                    CHECK(0);
                    break;
                }
            }
            asked_now += delay;
            if (op.flags & HSUSB_OP_WRITE) {
                asked[asked_count].at = asked_now;
                asked[asked_count].socket = op.socket;
                asked[asked_count].reg = op.reg;
                asked[asked_count].value = op.value;
                asked_gap[asked_count] = delay;
                asked_count++;
            }
            /* Flush now and then, as the scheduler does when a package's span
             * is up. */
            if (pick(0, 60) == 0) {
                take_one(r);
            }
        }
        while (take_one(r)) {
        }

        CHECK(r->packages > 100);
        CHECK_EQ(r->bad_shape, 0);
        CHECK_EQ(r->bad_info, 0);
        CHECK_EQ(r->first_word_marker, 0);
        CHECK_EQ(hsusb_encoder_rejected(&r->encoder), 0);
        CHECK_EQ(hsusb_encoder_held_cycles(&r->encoder), 0);
        CHECK_EQ(r->info_writes, asked_count);
        CHECK_EQ(r->info_cycles, r->timeline->now);

        /* Every write arrives, in order, never early; what it is late by is
         * the debt of the moment, and the whole stream ends exactly that much
         * behind. */
        CHECK_EQ(r->timeline->count, asked_count);
        if (r->timeline->count != asked_count) {
            continue;
        }
        CHECK_EQ(r->timeline->now, asked_now + hsusb_encoder_debt(&r->encoder));
        for (i = 0; i < asked_count; i++) {
            const timed_write_t *got = &r->timeline->writes[i];
            wrong_write += (got->socket == asked[i].socket && got->reg == asked[i].reg
                            && got->value == asked[i].value) ? 0 : 1;
            early += got->at < asked[i].at ? 1 : 0;
            if (got->at >= asked[i].at && got->at - asked[i].at > worst_late) {
                worst_late = got->at - asked[i].at;
            }
            /* A write asked any time after the one before comes a write's
             * floor after it or later, whatever was repaid in between. */
            if (i > 0 && asked_gap[i] != 0
                && got->at - r->timeline->writes[i - 1].at < HSUSB_MIN_WRITE_DELAY) {
                gap_too_short++;
            }
        }
        CHECK_EQ(wrong_write, 0);
        CHECK_EQ(early, 0);
        CHECK_EQ(gap_too_short, 0);
        /* The floors lend 5 cycles at most at a time; only shape B's fill
         * lends more. */
        if (shapes[s] != HSUSB_SHAPE_B) {
            CHECK(worst_late <= 64);
        }
    }
}

/* ------------------------------------------------------------------------ */
/* With the sequences */

HSUSB_TEST(test_silence_one_package)
{
    hsusb_socket_state_t sockets[4];
    static hsusb_sequence_t silence;
    hsusb_encoder_t e;
    package_t package;
    hsusb_package_info_t info;
    layout_t layout;
    timeline_t *timeline;
    uint64_t now = 0;
    size_t i;

    memset(sockets, 0, sizeof sockets);
    sockets[0].socket = 0;
    sockets[0].control[0] = sockets[0].control[1] = sockets[0].control[2] = 0x41;
    sockets[1].socket = 1;
    sockets[2].socket = 2;
    sockets[2].control[0] = 0x21;
    sockets[2].control[1] = 0x11;
    sockets[2].control[2] = 0x81;
    sockets[3].socket = 3;
    hsusb_silence_sequence(sockets, 4, 1, &silence);

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    CHECK_EQ(hsusb_encoder_add_many(&e, silence.ops, silence.size), silence.size);
    CHECK(hsusb_encoder_take(&e, package, &info));
    /* 76 writes, 76 delays, and one more word for the 40,000 (9C EF 40 EE). */
    CHECK_INFO(info, 153, 76, hsusb_sequence_cycles(&silence));
    CHECK_EQ(hsusb_encoder_debt(&e), 0);
    CHECK(!hsusb_encoder_take(&e, package, &info));

    timeline = fresh_timeline();
    layout = decode(package, timeline);
    CHECK(shape_holds(HSUSB_SHAPE_A, &layout));
    CHECK_EQ(timeline->count, silence.size);
    for (i = 0; i < silence.size && i < timeline->count; i++) {
        now += silence.ops[i].delay;
        CHECK_EQ(timeline->writes[i].at, now);
        CHECK_EQ(timeline->writes[i].socket, silence.ops[i].socket);
        CHECK_EQ(timeline->writes[i].reg, silence.ops[i].reg);
        CHECK_EQ(timeline->writes[i].value, silence.ops[i].value);
    }

    /* The settle wait, after the 36 release writes. */
    CHECK_EQ(package[2 * 72], 0x9C);
    CHECK_EQ(package[2 * 72 + 1], 0xEF);
    CHECK_EQ(package[2 * 73], 0x40);
    CHECK_EQ(package[2 * 73 + 1], 0xEE);
}

HSUSB_TEST(test_largest_reset_two_packages)
{
    static const hsusb_shape_t shapes[] = { HSUSB_SHAPE_A, HSUSB_SHAPE_B };
    hsusb_socket_state_t sockets[4];
    static hsusb_sequence_t reset;
    size_t s;
    size_t i;

    memset(sockets, 0, sizeof sockets);
    for (i = 0; i < 4; i++) {
        sockets[i].socket = (uint8_t)i;
    }
    hsusb_reset_sequence(sockets, 4, 1, &reset);
    for (s = 0; s < COUNT(shapes); s++) {
        hsusb_encoder_t e;
        package_t package;
        hsusb_package_info_t info;
        layout_t layout;
        timeline_t *timeline = fresh_timeline();
        size_t packages = 0;

        hsusb_encoder_init(&e, shapes[s], HSUSB_MODEL_4U);
        for (i = 0; i < reset.size; i++) {
            while (!hsusb_encoder_add(&e, &reset.ops[i])) {
                CHECK(hsusb_encoder_take(&e, package, &info));
                layout = decode(package, timeline);
                CHECK(shape_holds(shapes[s], &layout));
                packages++;
            }
        }
        while (hsusb_encoder_take(&e, package, &info)) {
            layout = decode(package, timeline);
            CHECK(shape_holds(shapes[s], &layout));
            packages++;
        }
        CHECK_EQ(packages, 2);
        CHECK_EQ(timeline->count, reset.size);
        /* All writes are 8 cycles apart, so nothing is floored and every
         * write is on time. Shape B's first package is simply full; its
         * second has only 8-cycle delays to split, so it ends with words on
         * credit, after the last write. */
        if (timeline->count > 0) {
            CHECK_EQ(timeline->writes[timeline->count - 1].at, hsusb_sequence_cycles(&reset));
        }
        CHECK_EQ(hsusb_encoder_debt(&e) == 0, shapes[s] == HSUSB_SHAPE_A);
    }
}

/* ------------------------------------------------------------------------ */
/* Encoder housekeeping */

HSUSB_TEST(test_shape_changes_with_next_package)
{
    hsusb_encoder_t e;
    package_t package;
    hsusb_package_info_t info;

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    CHECK_EQ(e.shape, HSUSB_SHAPE_A);

    /* Empty: at once. */
    hsusb_encoder_set_shape(&e, HSUSB_SHAPE_B);
    CHECK_EQ(e.shape, HSUSB_SHAPE_B);
    hsusb_encoder_set_shape(&e, HSUSB_SHAPE_A);

    add(&e, hsusb_write_op(0, 0, 0x00, 0x01));
    hsusb_encoder_set_shape(&e, HSUSB_SHAPE_B);
    CHECK_EQ(e.shape, HSUSB_SHAPE_A);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x01, 0x00, 0xFF, 0xFF);
    CHECK_EQ(e.shape, HSUSB_SHAPE_B);

    add(&e, hsusb_delay_op(1024));
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_EQ(package[2], 0x04);
    CHECK_EQ(package[511], 0xEE);
}

HSUSB_TEST(test_reset_forgets)
{
    hsusb_encoder_t e;
    package_t package;
    hsusb_package_info_t info;
    static const uint8_t marker[] = { 0x77 };

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    package_of(package, marker, 1);
    fill_to(&e, 253);
    add(&e, hsusb_delay_op(1));     /* 04 EE in the last slot: 3 owed */
    /* No room: its delay and its write are held. The delay is held as the 6
     * cycles it will go out as, and the 3 that adds are owed from now on, on
     * top of the 3 above. */
    add(&e, hsusb_write_op(3, 1, 0x00, 0x42));
    CHECK(hsusb_encoder_full(&e));
    CHECK_EQ(hsusb_encoder_debt(&e), 3 + 3);
    CHECK_EQ(hsusb_encoder_held_cycles(&e), HSUSB_MIN_WRITE_DELAY);

    hsusb_encoder_reset(&e);
    CHECK(hsusb_encoder_empty(&e));
    CHECK(!hsusb_encoder_full(&e));
    CHECK_EQ(hsusb_encoder_debt(&e), 0);
    CHECK_EQ(hsusb_encoder_held_cycles(&e), 0);
    CHECK(!hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x77);

    add(&e, hsusb_write_op(8, 1, 0x00, 0x42));
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_PACKAGE(package, 0x08, 0xEE, 0x42, 0x20, 0xFF, 0xFF);
}

HSUSB_TEST(test_reset_keeps_rejected)
{
    hsusb_encoder_t e;

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    add(&e, hsusb_write_op(8, 5, 0x00, 0x42));
    CHECK_EQ(hsusb_encoder_rejected(&e), 1);
    hsusb_encoder_reset(&e);
    CHECK_EQ(hsusb_encoder_rejected(&e), 1);
}

/* ------------------------------------------------------------------------ */
/* Command blocks */

HSUSB_TEST(test_command_blocks)
{
    package_t block;

    memset(block, 0xAA, sizeof block);
    hsusb_mode_block(block);
    CHECK_PACKAGE(block, 0xFF, 0xFF, 0x01, 0x00);
    memset(block, 0xAA, sizeof block);
    hsusb_abort_block(block);
    CHECK_PACKAGE(block, 0xFF, 0xFF, 0xFF, 0xFF);
}

/* ------------------------------------------------------------------------ */
/* Status */

/* A status block as the one USB capture shows it, by flipSID DESIGN's
 * account of it: 0x2000 at 0x12, 0x07D0 at 0x16, cursors that move in steps
 * of 0x200 from 0x2000, mode 0x0081, and an echo of sent bytes from 0x20. */
static void capture_like_status(uint8_t bytes[64])
{
    size_t at;

    memset(bytes, 0, 64);
    bytes[0x12] = 0x00;
    bytes[0x13] = 0x20;
    bytes[0x16] = 0xD0;
    bytes[0x17] = 0x07;
    bytes[0x18] = 0x03;     /* pkg_count 3 */
    bytes[0x19] = 0x00;
    bytes[0x1A] = 0x00;     /* play_cursor 0x2400 */
    bytes[0x1B] = 0x24;
    bytes[0x1C] = 0x00;     /* circ_cursor 0x2A00 */
    bytes[0x1D] = 0x2A;
    bytes[0x1E] = 0x81;     /* sys_mode 0x0081 */
    bytes[0x1F] = 0x00;
    for (at = 0x20; at < 0x40; at++) {
        bytes[at] = (uint8_t)at;
    }
}

HSUSB_TEST(test_status_little_endian)
{
    uint8_t bytes[65];
    uint8_t other[64];
    hsusb_status_block_t status;
    hsusb_status_block_t parsed;

    capture_like_status(bytes);
    bytes[64] = 0;
    CHECK(hsusb_parse_status(bytes, 64, &status));
    CHECK_EQ(status.pkg_count, 3);
    CHECK_EQ(status.play_cursor, 0x2400);
    CHECK_EQ(status.circ_cursor, 0x2A00);
    CHECK_EQ(status.sys_mode, 0x0081);
    CHECK_EQ(status.sys_mode, HSUSB_SYS_MODE_READY);
    /* Every byte is kept, the ones without a name too, for a probe to
     * print. */
    CHECK_MEM(status.raw, bytes, 64);
    CHECK_EQ(hsusb_status_word(&status, 0x12), 0x2000);
    CHECK_EQ(hsusb_status_word(&status, 0x16), 0x07D0);
    CHECK_EQ(hsusb_status_word(&status, 0x18), status.pkg_count);
    CHECK_EQ(hsusb_status_word(&status, 0x3E), 0x3F3E);
    CHECK_EQ(hsusb_status_word(&status, 0x3F), 0);  /* off the end */
    CHECK_EQ(hsusb_status_word(&status, 1000), 0);
    /* Three packages between the cursors: 13 slots free. */
    CHECK_EQ(hsusb_packages_in_unit(status.play_cursor, status.circ_cursor), 3);
    CHECK_EQ(hsusb_ring_free_bytes(status.play_cursor, status.circ_cursor), 13 * 512);

    /* the high bytes count */
    memset(other, 0, sizeof other);
    other[0x18] = 0xFF;     /* 0xFFFF shows briefly during an abort */
    other[0x19] = 0xFF;
    other[0x1A] = 0x34;
    other[0x1B] = 0x12;
    other[0x1C] = 0x78;
    other[0x1D] = 0x56;
    other[0x1E] = 0xBC;
    other[0x1F] = 0x9A;
    CHECK(hsusb_parse_status(other, sizeof other, &parsed));
    CHECK_EQ(parsed.pkg_count, 0xFFFF);
    CHECK_EQ(parsed.play_cursor, 0x1234);
    CHECK_EQ(parsed.circ_cursor, 0x5678);
    CHECK_EQ(parsed.sys_mode, 0x9ABC);

    /* anything but 64 bytes isn't a status */
    CHECK(!hsusb_parse_status(bytes, 0, &parsed));
    CHECK(!hsusb_parse_status(NULL, 64, &parsed));
    CHECK(!hsusb_parse_status(bytes, 63, &parsed));
    CHECK(!hsusb_parse_status(bytes, 0x20, &parsed));
    CHECK(!hsusb_parse_status(bytes, 65, &parsed));
}

/* The 64 bytes a real 4U answered with (flipSID docs/hardsid-bringup-log.md,
 * 2026-10-10), from the probe's hex dumps. 0x00-0x11 were 0 in every one of
 * them. */
static void unit_status(uint8_t bytes[64], const uint8_t from0x10[16],
                        const uint8_t *from0x20, size_t from0x20_size, uint8_t rest)
{
    memset(bytes, 0, 64);
    memcpy(bytes + 0x10, from0x10, 16);
    memset(bytes + 0x20, rest, 0x20);
    if (from0x20_size > 0) {
        memcpy(bytes + 0x20, from0x20, from0x20_size);
    }
}

HSUSB_TEST(test_status_real_unit)
{
    uint8_t bytes[64];
    hsusb_status_block_t status;
    package_t mode;

    /* run 3: cold, nothing ever sent */
    {
        static const uint8_t from0x10[16] = {
            0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0xD0, 0x07, 0x00, 0x00,
            0x00, 0x20, 0x00, 0x20, 0x00, 0x00
        };
        unit_status(bytes, from0x10, NULL, 0, 0xFF);
        CHECK(hsusb_parse_status(bytes, 64, &status));
        CHECK_EQ(status.pkg_count, 0);
        CHECK_EQ(status.play_cursor, 0x2000);
        CHECK_EQ(status.circ_cursor, 0x2000);
        CHECK_EQ(status.sys_mode, 0x0000);
        CHECK_EQ(hsusb_status_word(&status, 0x12), 0x2000);
        CHECK_EQ(hsusb_status_word(&status, 0x16), 0x07D0);
        CHECK_EQ(hsusb_status_word(&status, 0x20), 0xFFFF);
        CHECK(hsusb_mode_needs_setting(status.sys_mode));
        CHECK_EQ(hsusb_packages_in_unit(status.play_cursor, status.circ_cursor), 0);
        CHECK_EQ(hsusb_ring_free_bytes(status.play_cursor, status.circ_cursor), HSUSB_RING_SIZE);
        CHECK(hsusb_may_take_packages(&status, 8));
        CHECK(!hsusb_may_take_packages(&status, 9));
    }
    /* run 5: after the mode block, the play cursor one slot behind */
    {
        static const uint8_t from0x10[16] = {
            0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0xD0, 0x07, 0x00, 0x00,
            0x00, 0x3E, 0x00, 0x20, 0x81, 0x00
        };
        static const uint8_t from0x20[] = { 0xFF, 0xFF, 0x01, 0x00 };
        unit_status(bytes, from0x10, from0x20, sizeof from0x20, 0x00);
        CHECK(hsusb_parse_status(bytes, 64, &status));
        CHECK_EQ(status.pkg_count, 0);
        CHECK_EQ(status.play_cursor, 0x3E00);
        CHECK_EQ(status.circ_cursor, 0x2000);
        CHECK_EQ(status.sys_mode, HSUSB_SYS_MODE_READY);
        CHECK(!hsusb_mode_needs_setting(status.sys_mode));
        /* The head of the mode block, which landed in the ring's first
         * slot. */
        hsusb_mode_block(mode);
        CHECK_MEM(bytes + 0x20, mode, 4);
        CHECK_EQ(hsusb_packages_in_unit(status.play_cursor, status.circ_cursor), 1);
        CHECK_EQ(hsusb_ring_free_bytes(status.play_cursor, status.circ_cursor), 15 * 512);
        CHECK(hsusb_may_take_packages(&status, 7));
        CHECK(!hsusb_may_take_packages(&status, 8));
    }
    /* run 8: after the abort block to an idle unit (as dumped when run 9
     * began) */
    {
        static const uint8_t from0x10[16] = {
            0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0xD0, 0x07, 0x00, 0x00,
            0x00, 0x38, 0x00, 0x3A, 0x81, 0x00
        };
        unit_status(bytes, from0x10, NULL, 0, 0xFF);
        CHECK(hsusb_parse_status(bytes, 64, &status));
        CHECK_EQ(status.pkg_count, 0);
        CHECK_EQ(status.play_cursor, 0x3800);   /* the abort block's own slot */
        CHECK_EQ(status.circ_cursor, 0x3A00);
        CHECK_EQ(status.sys_mode, HSUSB_SYS_MODE_READY);
        CHECK_EQ(hsusb_status_word(&status, 0x20), 0xFFFF);
        CHECK_EQ(hsusb_packages_in_unit(status.play_cursor, status.circ_cursor), 1);
        CHECK(hsusb_may_take_packages(&status, 1));
    }
    /* run 10: idle after 1,000 packages, pkg_count still at 1,000 */
    {
        static const uint8_t from0x10[16] = {
            0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0xD0, 0x07, 0xE8, 0x03,
            0x00, 0x28, 0x00, 0x2A, 0x81, 0x00
        };
        static const uint8_t from0x20[] = { 0x13, 0xEF, 0x88, 0xEE, 0xFF, 0xFF };
        unit_status(bytes, from0x10, from0x20, sizeof from0x20, 0x00);
        CHECK(hsusb_parse_status(bytes, 64, &status));
        CHECK_EQ(status.pkg_count, 1000);
        CHECK_EQ(status.play_cursor, 0x2800);
        CHECK_EQ(status.circ_cursor, 0x2A00);
        /* A running count, not a queue length: one slot between the cursors,
         * and room. */
        CHECK_EQ(hsusb_packages_in_unit(status.play_cursor, status.circ_cursor), 1);
        CHECK(hsusb_may_take_packages(&status, 7));
        /* A 5,000-cycle delay package of run 9: the one that landed at 0x2000
         * last. */
        CHECK_EQ(hsusb_status_word(&status, 0x20), 0xEF13);
        CHECK_EQ(hsusb_status_word(&status, 0x22), 0xEE88);
    }
}

HSUSB_TEST(test_packages_in_unit)
{
    unsigned play;
    unsigned slots;

    /* Cold: equal. Idle: the play cursor one slot behind, for good. */
    CHECK_EQ(hsusb_packages_in_unit(0x2000, 0x2000), 0);
    CHECK_EQ(hsusb_packages_in_unit(0x2E00, 0x3000), 1);
    /* Run 7: four packages of 250 ms sent to that idle unit, the first one
     * executing. */
    CHECK_EQ(hsusb_packages_in_unit(0x3000, 0x3200), 1);
    CHECK_EQ(hsusb_packages_in_unit(0x3000, 0x3800), 4);
    CHECK_EQ(hsusb_packages_in_unit(0x3600, 0x3800), 1);
    /* Run 10, with the ring wrapped between them: play 0x3A00, circ
     * 0x2400. */
    CHECK_EQ(hsusb_packages_in_unit(0x3A00, 0x2400), 5);
    CHECK_EQ(hsusb_packages_in_unit(0x3E00, 0x2000), 1);
    CHECK_EQ(hsusb_packages_in_unit(0x3C00, 0x2C00), 8);

    /* Every pair of slot positions: the distance round the ring, 0 to 15.
     * Sixteen in the unit would read as none, which the fill rule's limit of
     * 8 keeps far away. */
    for (play = 0x2000; play <= 0x3E00; play += 0x200) {
        for (slots = 0; slots < HSUSB_RING_PACKAGES; slots++) {
            unsigned circ = 0x2000 + (play - 0x2000 + slots * 0x200) % 0x2000;
            CHECK_EQ(hsusb_packages_in_unit((uint16_t)play, (uint16_t)circ), slots);
        }
    }
}

HSUSB_TEST(test_mode_and_fill_rule)
{
    hsusb_status_block_t status;

    /* Cold 0x0000 needs the mode block; warm 0x0081 doesn't: only the low
     * nibble counts. */
    CHECK(hsusb_mode_needs_setting(0x0000));
    CHECK(!hsusb_mode_needs_setting(0x0081));
    CHECK(!hsusb_mode_needs_setting(0x0001));
    CHECK(hsusb_mode_needs_setting(0x0080));
    CHECK(hsusb_mode_needs_setting(0x0082));
    CHECK(hsusb_mode_needs_setting(0x0010));

    /* The fill rule goes by the cursors: a send with 7 in the unit, none with
     * 8. */
    memset(&status, 0, sizeof status);
    status.play_cursor = 0x3C00;
    status.circ_cursor = 0x2A00;    /* 7, across the wrap */
    CHECK(hsusb_may_take_packages(&status, 1));
    CHECK(!hsusb_may_take_packages(&status, 2));
    status.circ_cursor = 0x2C00;    /* 8 */
    CHECK(!hsusb_may_take_packages(&status, 1));
    /* A transfer of four needs room for four. */
    status.circ_cursor = 0x2400;    /* 4 */
    CHECK(hsusb_may_take_packages(&status, 4));
    status.circ_cursor = 0x2600;    /* 5 */
    CHECK(!hsusb_may_take_packages(&status, 4));
    /* pkg_count is a running count and plays no part, however high it
     * reads... */
    status.circ_cursor = 0x3E00;    /* 1: idle */
    status.pkg_count = 1000;
    CHECK(hsusb_may_take_packages(&status, 7));
    CHECK(!hsusb_may_take_packages(&status, 8));
    /* ...0xFFFF included: the 65,535th package reads it too, and refusing
     * then stopped the unit for good (flipSID #423). The driver waits its own
     * abort out before it sends. */
    status.pkg_count = HSUSB_PKG_COUNT_ABORTING;
    CHECK(hsusb_may_take_packages(&status, 1));
}

HSUSB_TEST(test_ring_free_bytes)
{
    unsigned play;
    unsigned circ;

    /* play < circ: the writer is ahead in the ring. */
    CHECK_EQ(hsusb_ring_free_bytes(0x2000, 0x2200), 0x1E00);
    CHECK_EQ(hsusb_ring_free_bytes(0x2000, 0x3E00), 0x0200);
    CHECK_EQ(hsusb_ring_free_bytes(0x2400, 0x2A00), 0x1A00);
    /* play > circ: the writer has wrapped. */
    CHECK_EQ(hsusb_ring_free_bytes(0x2200, 0x2000), 0x0200);
    CHECK_EQ(hsusb_ring_free_bytes(0x3E00, 0x2000), 0x1E00);
    CHECK_EQ(hsusb_ring_free_bytes(0x3000, 0x2E00), 0x0200);
    /* Equal: the whole ring, so a full ring would read as an empty one. This
     * is why the fill rule stops at half the ring. */
    CHECK_EQ(hsusb_ring_free_bytes(0x2000, 0x2000), 0x2000);
    CHECK_EQ(hsusb_ring_free_bytes(0x3E00, 0x3E00), 0x2000);

    /* Every pair of slot positions: never more than the ring, never 0, whole
     * slots. */
    for (play = 0x2000; play <= 0x3E00; play += 0x200) {
        for (circ = 0x2000; circ <= 0x3E00; circ += 0x200) {
            unsigned free_bytes = hsusb_ring_free_bytes((uint16_t)play, (uint16_t)circ);
            unsigned used = (circ - play) & 0x1FFF;
            CHECK_EQ(free_bytes, used == 0 ? 0x2000 : 0x2000 - used);
        }
    }
}

/* ------------------------------------------------------------------------ */
/* The UPlay and the Uno
 *
 * From the reference code (JSIDPlay2's hardsid.js) alone: nobody has run
 * these on a unit.
 */

/* The words of one package of `ops` up to the FF FF; returns the bytes. */
static size_t encode_all(const hsusb_op_t *ops, size_t count, hsusb_model_t model,
                         uint8_t *bytes)
{
    hsusb_encoder_t e;
    package_t package;
    hsusb_package_info_t info;
    size_t n = 0;
    size_t at;

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, model);
    CHECK_EQ(hsusb_encoder_add_many(&e, ops, count), count);
    CHECK(hsusb_encoder_take(&e, package, &info));
    CHECK_EQ(hsusb_encoder_rejected(&e), 0);
    for (at = 0; at + 1 < HSUSB_PACKAGE_SIZE; at += 2) {
        if (package[at] == 0xFF && package[at + 1] == 0xFF) {
            break;
        }
        bytes[n++] = package[at];
        bytes[n++] = package[at + 1];
    }
    return n;
}

#define CHECK_ENCODED(ops, count, model, ...) \
    do { \
        static const uint8_t want_[] = { __VA_ARGS__ }; \
        uint8_t got_[HSUSB_PACKAGE_SIZE]; \
        size_t n_ = encode_all((ops), (count), (model), got_); \
        CHECK_EQ(n_, sizeof want_); \
        if (n_ == sizeof want_) { \
            CHECK_MEM(got_, want_, sizeof want_); \
        } \
    } while (0)

HSUSB_TEST(test_models)
{
    CHECK_EQ(hsusb_model_of(0x8580), HSUSB_MODEL_4U);
    CHECK_EQ(hsusb_model_of(0x8581), HSUSB_MODEL_UPLAY);
    CHECK_EQ(hsusb_model_of(0x8582), HSUSB_MODEL_UNO);
    CHECK_EQ(hsusb_model_of(0x8583), HSUSB_MODEL_NONE);
    CHECK_EQ(hsusb_socket_count(HSUSB_MODEL_4U), 4);
    CHECK_EQ(hsusb_socket_count(HSUSB_MODEL_UPLAY), 2);
    CHECK_EQ(hsusb_socket_count(HSUSB_MODEL_UNO), 1);
    CHECK_EQ(hsusb_socket_count(HSUSB_MODEL_NONE), 0);
    CHECK_EQ(hsusb_live_socket_count(HSUSB_MODEL_4U), 4);
    CHECK_EQ(hsusb_live_socket_count(HSUSB_MODEL_UPLAY), 1);
    CHECK_EQ(hsusb_live_socket_count(HSUSB_MODEL_UNO), 1);
    CHECK(strcmp(hsusb_model_name(HSUSB_MODEL_4U), "HardSID 4U") == 0);
    CHECK(strcmp(hsusb_model_name(HSUSB_MODEL_UPLAY), "HardSID UPlay") == 0);
    CHECK(strcmp(hsusb_model_name(HSUSB_MODEL_UNO), "HardSID Uno") == 0);
    CHECK(strcmp(hsusb_model_name(HSUSB_MODEL_NONE), "unknown") == 0);
}

HSUSB_TEST(test_uplay_uno_write)
{
    hsusb_op_t uplay[2];
    hsusb_op_t uno[1];

    CHECK_EQ(hsusb_write_command(HSUSB_MODEL_4U, 1, 0x04), 0x24);
    CHECK_EQ(hsusb_write_command(HSUSB_MODEL_UPLAY, 0, 0x04), 0x84);
    CHECK_EQ(hsusb_write_command(HSUSB_MODEL_UPLAY, 1, 0x18), 0x98);
    CHECK_EQ(hsusb_write_command(HSUSB_MODEL_UNO, 0, 0x00), 0x80);

    uplay[0] = hsusb_write_op(0, 1, 0x04, 0x41);
    uplay[1] = hsusb_write_op(8, 0, 0x18, 0x0F);
    CHECK_ENCODED(uplay, 2, HSUSB_MODEL_UPLAY, 0x41, 0x84, 0x08, 0xEE, 0x0F, 0x98);
    uno[0] = hsusb_write_op(0, 0, 0x12, 0x21);
    CHECK_ENCODED(uno, 1, HSUSB_MODEL_UNO, 0x21, 0x92);
}

static uint64_t rejected_by(hsusb_op_t op, hsusb_model_t model)
{
    hsusb_encoder_t e;

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, model);
    CHECK(hsusb_encoder_add(&e, &op));
    return hsusb_encoder_rejected(&e);
}

HSUSB_TEST(test_model_rejects)
{
    hsusb_op_t control = hsusb_control_op(0, HSUSB_CMD_POWER, 2);

    CHECK_EQ(rejected_by(hsusb_write_op(0, 2, 0x00, 0), HSUSB_MODEL_UPLAY), 1);
    CHECK_EQ(rejected_by(hsusb_write_op(0, 1, 0x00, 0), HSUSB_MODEL_UPLAY), 0);
    CHECK_EQ(rejected_by(hsusb_write_op(0, 1, 0x00, 0), HSUSB_MODEL_UNO), 1);
    CHECK_EQ(rejected_by(hsusb_write_op(0, 3, 0x00, 0), HSUSB_MODEL_4U), 0);
    CHECK_EQ(rejected_by(control, HSUSB_MODEL_4U), 1);
    CHECK_EQ(rejected_by(control, HSUSB_MODEL_UNO), 0);
    CHECK_EQ(rejected_by(control, HSUSB_MODEL_UPLAY), 0);
    /* Nothing takes a control word for a register. */
    CHECK(!hsusb_op_valid(&control));
}

HSUSB_TEST(test_uno_power)
{
    hsusb_op_t ops[HSUSB_MAX_CONTROL_OPS];
    size_t count;

    count = hsusb_power_on_ops(ops);
    CHECK_EQ(count, 4);
    /* Wait 4; 5 ms, 5 V on with the reset held and muted; 60 ms, the reset
     * let go and unmuted; 10 cycles. */
    CHECK_ENCODED(ops, count, HSUSB_MODEL_UNO,
                  0x04, 0xEE, 0x13, 0xEF, 0x88, 0xEE, 0x04, 0xF0, 0xEA, 0xEF,
                  0x60, 0xEE, 0x02, 0xF0, 0x0A, 0xEE);
    count = hsusb_power_off_ops(ops);
    CHECK_EQ(count, 2);
    /* 5 ms, muted; 60 ms, 5 V off. */
    CHECK_ENCODED(ops, count, HSUSB_MODEL_UNO,
                  0x13, 0xEF, 0x88, 0xEE, 0x06, 0xF0, 0xEA, 0xEF, 0x60, 0xEE, 0x07, 0xF0);
}

HSUSB_TEST(test_uplay_relay)
{
    hsusb_op_t ops[HSUSB_MAX_CONTROL_OPS];
    size_t count;

    count = hsusb_relay_ops(1, ops);
    CHECK_EQ(count, 9);
    CHECK_EQ(hsusb_ops_total_delay(ops, count), HSUSB_RELAY_INTERVAL_CYCLES);
    CHECK_ENCODED(ops, count, HSUSB_MODEL_UPLAY,
                  0x04, 0xEE,                           /* wait 4 */
                  0x06, 0xF0,                           /* muted */
                  0xEA, 0xEF, 0x60, 0xEE, 0x07, 0xF0,   /* 60 ms, 5 V off */
                  0x75, 0xEF, 0x30, 0xEE, 0x00, 0xC0,   /* 30 ms, the relay to SID 2 */
                  0x75, 0xEF, 0x30, 0xEE, 0x00, 0x80,   /* 30 ms, the coil let go */
                  0x75, 0xEF, 0x30, 0xEE, 0x04, 0xF0,   /* 30 ms, 5 V on, the reset held */
                  0xEA, 0xEF, 0x60, 0xEE, 0x02, 0xF0,   /* 60 ms, the reset let go, unmuted */
                  0x0A, 0xEE,                           /* 10 cycles */
                  0x9C, 0xEF, 0x32, 0xEE);              /* the rest of the 250 ms */
    count = hsusb_relay_ops(0, ops);
    CHECK(count > 3);
    CHECK_EQ(ops[3].delay, HSUSB_RELAY_SETTLE_CYCLES);
    CHECK_EQ(ops[3].reg, HSUSB_CMD_RELAY_SID1);
    CHECK_EQ(ops[3].value, 0);
    CHECK_EQ(ops[3].flags, HSUSB_OP_WRITE | HSUSB_OP_CONTROL);
    CHECK_EQ(hsusb_relay_ops(2, ops), 0);
}

HSUSB_TEST_MAIN(
    HSUSB_TEST_ENTRY(test_identity_and_geometry),
    HSUSB_TEST_ENTRY(test_write_word),
    HSUSB_TEST_ENTRY(test_delay_words),
    HSUSB_TEST_ENTRY(test_write_delay_floor),
    HSUSB_TEST_ENTRY(test_delay_zero),
    HSUSB_TEST_ENTRY(test_debt_repaid),
    HSUSB_TEST_ENTRY(test_rejected_write),
    HSUSB_TEST_ENTRY(test_shape_a_capacity),
    HSUSB_TEST_ENTRY(test_add_many_stops_at_full),
    HSUSB_TEST_ENTRY(test_no_straddling),
    HSUSB_TEST_ENTRY(test_shape_b),
    HSUSB_TEST_ENTRY(test_shape_b_fill_exact),
    HSUSB_TEST_ENTRY(test_stream_transfer),
    HSUSB_TEST_ENTRY(test_stream_flush_255),
    HSUSB_TEST_ENTRY(test_first_word_never_marker),
    HSUSB_TEST_ENTRY(test_random_streams),
    HSUSB_TEST_ENTRY(test_silence_one_package),
    HSUSB_TEST_ENTRY(test_largest_reset_two_packages),
    HSUSB_TEST_ENTRY(test_shape_changes_with_next_package),
    HSUSB_TEST_ENTRY(test_reset_forgets),
    HSUSB_TEST_ENTRY(test_reset_keeps_rejected),
    HSUSB_TEST_ENTRY(test_command_blocks),
    HSUSB_TEST_ENTRY(test_status_little_endian),
    HSUSB_TEST_ENTRY(test_status_real_unit),
    HSUSB_TEST_ENTRY(test_packages_in_unit),
    HSUSB_TEST_ENTRY(test_mode_and_fill_rule),
    HSUSB_TEST_ENTRY(test_ring_free_bytes),
    HSUSB_TEST_ENTRY(test_models),
    HSUSB_TEST_ENTRY(test_uplay_uno_write),
    HSUSB_TEST_ENTRY(test_model_rejects),
    HSUSB_TEST_ENTRY(test_uno_power),
    HSUSB_TEST_ENTRY(test_uplay_relay)
)
