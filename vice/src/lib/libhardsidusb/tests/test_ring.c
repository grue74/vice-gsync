/*
 * test_ring.c - Tests of the record ring.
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

#include <stdlib.h>
#include <string.h>

#include "hsusb_platform.h"
#include "hsusb_ring.h"
#include "hsusb_test.h"

static hsusb_record_t record(uint64_t cycle)
{
    hsusb_record_t r;

    memset(&r, 0, sizeof r);
    r.cycle = cycle;
    r.kind = HSUSB_RECORD_WRITE;
    r.value = (uint8_t)cycle;
    return r;
}

HSUSB_TEST(push_pop_in_order)
{
    hsusb_ring_t *ring = malloc(sizeof *ring);
    hsusb_record_t out[8];
    hsusb_record_t r;
    uint64_t i;

    hsusb_ring_init(ring);
    CHECK_EQ(hsusb_ring_free(ring), HSUSB_RING_CAPACITY);
    for (i = 0; i < 5; i++) {
        r = record(i);
        CHECK(hsusb_ring_push(ring, &r, 1));
    }
    CHECK_EQ(hsusb_ring_free(ring), HSUSB_RING_CAPACITY - 5);
    CHECK_EQ(hsusb_ring_pop(ring, out, 8), 5);
    for (i = 0; i < 5; i++) {
        CHECK_EQ(out[i].cycle, i);
    }
    CHECK_EQ(hsusb_ring_pop(ring, out, 8), 0);
    free(ring);
}

HSUSB_TEST(all_or_nothing)
{
    hsusb_ring_t *ring = malloc(sizeof *ring);
    hsusb_record_t *many = calloc(HSUSB_RING_CAPACITY + 1, sizeof *many);
    hsusb_record_t out[4];

    hsusb_ring_init(ring);
    CHECK(!hsusb_ring_push(ring, many, HSUSB_RING_CAPACITY + 1));
    CHECK_EQ(hsusb_ring_free(ring), HSUSB_RING_CAPACITY);
    CHECK(hsusb_ring_push(ring, many, HSUSB_RING_CAPACITY - 2));
    CHECK(!hsusb_ring_push(ring, many, 3));
    CHECK(hsusb_ring_push(ring, many, 2));
    CHECK_EQ(hsusb_ring_free(ring), 0);
    CHECK_EQ(hsusb_ring_pop(ring, out, 4), 4);
    CHECK_EQ(hsusb_ring_free(ring), 4);
    free(many);
    free(ring);
}

HSUSB_TEST(wraps_around)
{
    hsusb_ring_t *ring = malloc(sizeof *ring);
    hsusb_record_t out[1000];
    uint64_t next = 0;
    uint64_t expect = 0;
    int round;
    size_t i;

    hsusb_ring_init(ring);
    /* push past the indices' wrap: start near 2^32 */
    ring->head = 0xFFFFFF00u;
    ring->tail = 0xFFFFFF00u;
    for (round = 0; round < 200; round++) {
        hsusb_record_t batch[700];
        for (i = 0; i < 700; i++) {
            batch[i] = record(next++);
        }
        CHECK(hsusb_ring_push(ring, batch, 700));
        {
            size_t got = hsusb_ring_pop(ring, out, 1000);
            CHECK_EQ(got, 700);
            for (i = 0; i < got; i++) {
                CHECK_EQ(out[i].cycle, expect);
                expect++;
            }
        }
    }
    free(ring);
}

/* One producer thread and one consumer: every record arrives once, in
 * order. */
typedef struct producer_s {
    hsusb_ring_t *ring;
    uint64_t count;
} producer_t;

static void produce(void *arg)
{
    producer_t *p = arg;
    uint64_t i = 0;

    while (i < p->count) {
        hsusb_record_t r = record(i);
        if (hsusb_ring_push(p->ring, &r, 1)) {
            i++;
        }
    }
}

HSUSB_TEST(threads)
{
    hsusb_ring_t *ring = malloc(sizeof *ring);
    producer_t p;
    hsusb_thread_t t;
    hsusb_record_t out[256];
    uint64_t expect = 0;
    int ordered = 1;

    hsusb_ring_init(ring);
    p.ring = ring;
    p.count = 2000000;
    CHECK_EQ(hsusb_thread_start(&t, produce, &p), 0);
    while (expect < p.count) {
        size_t got = hsusb_ring_pop(ring, out, 256);
        size_t i;
        for (i = 0; i < got; i++) {
            if (out[i].cycle != expect || out[i].value != (uint8_t)expect) {
                ordered = 0;
            }
            expect++;
        }
    }
    hsusb_thread_join(&t);
    CHECK(ordered);
    CHECK_EQ(expect, p.count);
    free(ring);
}

HSUSB_TEST_MAIN(
    HSUSB_TEST_ENTRY(push_pop_in_order),
    HSUSB_TEST_ENTRY(all_or_nothing),
    HSUSB_TEST_ENTRY(wraps_around),
    HSUSB_TEST_ENTRY(threads)
)
