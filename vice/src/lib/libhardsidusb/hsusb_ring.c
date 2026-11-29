/*
 * hsusb_ring.c - The record ring from the producer to the service.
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

#include <string.h>

#include "hsusb_platform.h"
#include "hsusb_ring.h"

/* head and tail run freely and wrap at 2^32; the capacity is a power of
 * two, so head - tail is always the fill. The producer only stores head and
 * the consumer only stores tail; each publishes with a sequentially
 * consistent store after its records are written or read. */

void hsusb_ring_init(hsusb_ring_t *r)
{
    memset(r, 0, sizeof *r);
}

size_t hsusb_ring_free(hsusb_ring_t *r)
{
    uint32_t head = hsusb_atomic_load32(&r->head);
    uint32_t tail = hsusb_atomic_load32(&r->tail);

    return HSUSB_RING_CAPACITY - (size_t)(uint32_t)(head - tail);
}

int hsusb_ring_push(hsusb_ring_t *r, const hsusb_record_t *records, size_t count)
{
    uint32_t head = hsusb_atomic_load32(&r->head);
    uint32_t tail = hsusb_atomic_load32(&r->tail);
    size_t i;

    if (count > HSUSB_RING_CAPACITY - (size_t)(uint32_t)(head - tail)) {
        return 0;
    }
    for (i = 0; i < count; i++) {
        r->records[(head + (uint32_t)i) & (HSUSB_RING_CAPACITY - 1)] = records[i];
    }
    hsusb_atomic_store32(&r->head, head + (uint32_t)count);
    return 1;
}

size_t hsusb_ring_pop(hsusb_ring_t *r, hsusb_record_t *out, size_t max)
{
    uint32_t tail = hsusb_atomic_load32(&r->tail);
    uint32_t head = hsusb_atomic_load32(&r->head);
    size_t fill = (size_t)(uint32_t)(head - tail);
    size_t count = fill < max ? fill : max;
    size_t i;

    for (i = 0; i < count; i++) {
        out[i] = r->records[(tail + (uint32_t)i) & (HSUSB_RING_CAPACITY - 1)];
    }
    hsusb_atomic_store32(&r->tail, tail + (uint32_t)count);
    return count;
}
