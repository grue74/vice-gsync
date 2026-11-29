/*
 * hsusb_ring.h - The record ring from the producer to the service.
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

/** \file   hsusb_ring.h
 * \brief   A wait-free single-producer, single-consumer ring of records
 *
 * The producer (the emulation's thread) pushes register writes, heartbeats
 * and epoch markers; the service thread drains them in order. One ring
 * carries all three, so a heartbeat can never overtake the writes before
 * it.
 */

#ifndef HSUSB_RING_H
#define HSUSB_RING_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hsusb_record_kind_e {
    HSUSB_RECORD_WRITE = 1, /**< cycle, sid, reg, value */
    HSUSB_RECORD_CLOCK,     /**< cycle, host_ns, value = live */
    HSUSB_RECORD_BEGIN,     /**< cycle, host_ns, value = SIDs in the image; IMAGE records follow */
    HSUSB_RECORD_IMAGE,     /**< sid, reg, value of the BEGIN's image */
    HSUSB_RECORD_STOP       /**< the epoch ends */
} hsusb_record_kind_t;

typedef struct hsusb_record_s {
    uint64_t cycle;
    int64_t host_ns;
    uint8_t kind;
    uint8_t sid;
    uint8_t reg;
    uint8_t value;
    uint32_t epoch;
} hsusb_record_t;

/** 16,384 records of 24 bytes: 3 s of a 4-SID digi at 20,000 writes/s */
#define HSUSB_RING_CAPACITY 16384

typedef struct hsusb_ring_s {
    hsusb_record_t records[HSUSB_RING_CAPACITY];
    uint32_t head;      /**< written by the producer: records pushed */
    uint32_t tail;      /**< written by the consumer: records taken */
} hsusb_ring_t;

void hsusb_ring_init(hsusb_ring_t *r);

/** \brief  Free slots, as the producer sees them */
size_t hsusb_ring_free(hsusb_ring_t *r);

/** \brief  Push \a count records, all or none (producer)
 *
 * \return  1 when pushed, 0 when there was no room
 */
int hsusb_ring_push(hsusb_ring_t *r, const hsusb_record_t *records, size_t count);

/** \brief  Take up to \a max records (consumer)
 *
 * \return  how many were taken
 */
size_t hsusb_ring_pop(hsusb_ring_t *r, hsusb_record_t *out, size_t max);

#ifdef __cplusplus
}
#endif

#endif
