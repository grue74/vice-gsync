/*
 * hsusb_adapter.h - Emulated cycles to the unit's clock.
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

/** \file   hsusb_adapter.h
 * \brief   The clock adapter: emulated SID writes to device ops on the
 *          unit's own clock
 *
 * A HardSID unit runs its chips at about 1 MHz whatever the machine, so:
 *
 * - Tempo, always: device cycles = emulated cycles x device Hz / machine Hz,
 *   with an integer remainder, so no rounding error builds up however long
 *   it plays. The machine's clock is any rational (VICE gives integers:
 *   PAL 985248, NTSC 1022730, PAL-N 1023440).
 * - Pitch, an option: the three frequency registers are rescaled by
 *   machine Hz / device Hz, which puts the notes back where they belong
 *   (PAL is 25.7 cents sharp at 1 MHz, NTSC 38.9 cents flat). "Raw" passes
 *   the values through.
 * - The write gap: at least 6 device cycles between two writes, whatever
 *   their sockets. What that adds is taken back out of later delays.
 *
 * Pure: no I/O, no allocation, no clock of its own. One thread uses an
 * adapter.
 */

#ifndef HSUSB_ADAPTER_H
#define HSUSB_ADAPTER_H

#include <stddef.h>
#include <stdint.h>

#include "hsusb_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/** VICE's SIDs: SID 1 and up to nine more */
#define HSUSB_MAX_CHIPS         10
#define HSUSB_VOICES_PER_CHIP   3
/** Measured on a 4U (flipSID runs 14-16): a delay and its write take 6
 *  cycles at least; from 6 up the unit is exact. */
#define HSUSB_MIN_WRITE_GAP     6
/** A frequency write whose scaled other byte changes goes out as two */
#define HSUSB_MAX_OPS_PER_WRITE 2

#define HSUSB_MIN_DEVICE_MILLIHZ   500000000ULL
#define HSUSB_MAX_DEVICE_MILLIHZ  2000000000ULL

typedef enum hsusb_pitch_e {
    HSUSB_PITCH_CORRECTED = 0,  /**< frequency registers rescaled to the unit's clock */
    HSUSB_PITCH_RAW             /**< the values as written */
} hsusb_pitch_t;

typedef struct hsusb_adapter_s {
    hsusb_pitch_t pitch;
    uint64_t clock_num;         /**< machine clock in Hz = num / den */
    uint64_t clock_den;
    uint64_t device_millihz;
    uint64_t ratio_num;         /**< device cycles = cycles x num / den */
    uint64_t ratio_den;
    uint64_t last_cycle;
    uint64_t remainder;
    uint64_t ideal;
    uint64_t emitted;
    uint64_t since_write;
    uint64_t behind;
    uint64_t worst_behind;
    uint16_t tune_frequency[HSUSB_MAX_CHIPS][HSUSB_VOICES_PER_CHIP];
    uint16_t chip_frequency[HSUSB_MAX_CHIPS][HSUSB_VOICES_PER_CHIP];
} hsusb_adapter_t;

/** \brief  Set the clocks and the pitch mode and start at cycle 0
 *
 * \param[in]   clock_num, clock_den    the machine's clock in Hz
 * \param[in]   device_millihz          the unit's clock in mHz (1e9 nominal)
 *
 * \return  1; 0 with nothing changed when the unit's clock is out of
 *          0.5-2 MHz or the machine's is 0
 */
int hsusb_adapter_configure(hsusb_adapter_t *a, uint64_t clock_num, uint64_t clock_den,
                            uint64_t device_millihz, hsusb_pitch_t pitch);

/** \brief  A new timeline starting at \a cycle: nothing owed, and every
 *          chip's frequency registers count as 0 (what a reset leaves)
 */
void hsusb_adapter_start(hsusb_adapter_t *a, uint64_t cycle);

/** \brief  Restart the timeline at \a cycle like hsusb_adapter_start(), but
 *          keep the frequency registers as the chips hold them (low-latency
 *          mode starts a timeline at every burst)
 */
void hsusb_adapter_rebase(hsusb_adapter_t *a, uint64_t cycle);

/** \brief  A write at \a cycle to \a reg of chip \a chip, which plays on
 *          \a socket
 *
 * Gives one op, or two for a frequency register whose other byte changes
 * with it (high first, then low); the first op's delay counts from the op
 * before. A cycle earlier than the last is taken as the last (counted in
 * \c behind).
 *
 * \return  the number of ops in \a out (0 for a chip or register out of
 *          range)
 */
size_t hsusb_adapter_write(hsusb_adapter_t *a, uint64_t cycle, unsigned chip, unsigned socket,
                           unsigned reg, unsigned value,
                           hsusb_op_t out[HSUSB_MAX_OPS_PER_WRITE]);

/** \brief  Bring the timeline up to \a cycle with a delay and no write
 *
 * \return  1 with \a out set; 0, \a out untouched, when fewer than the write
 *          gap's cycles are missing (they go into the next op)
 */
int hsusb_adapter_fill(hsusb_adapter_t *a, uint64_t cycle, hsusb_op_t *out);

/** \brief  min(0xFFFF, round(fn x machine Hz / device Hz)); fn in raw mode */
uint16_t hsusb_adapter_scale_frequency(const hsusb_adapter_t *a, uint16_t fn);

/** \brief  Device cycles of \a cycles machine cycles (no remainder kept) */
uint64_t hsusb_adapter_device_cycles(const hsusb_adapter_t *a, uint64_t cycles);

/** \brief  Where the last cycle given falls on the unit's timeline, exactly */
uint64_t hsusb_adapter_ideal(const hsusb_adapter_t *a);

/** \brief  The delays handed out so far */
uint64_t hsusb_adapter_emitted(const hsusb_adapter_t *a);

/** \brief  Cycles the write gap added that later delays haven't repaid */
uint64_t hsusb_adapter_debt(const hsusb_adapter_t *a);

#ifdef __cplusplus
}
#endif

#endif
