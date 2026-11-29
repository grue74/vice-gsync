/*
 * mock_transport.h - A simulated HardSID 4U behind the transport seam, for the tests.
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

/** \file   mock_transport.h
 * \brief   A simulated HardSID 4U (or UPlay, or Uno) behind
 *          hsusb_transport_ops_t, on a fake clock the test owns
 *
 * What it models is what flipSID measured on a 4U (flipSID
 * docs/hardsid-usb.md, "Status, as measured"):
 *
 * - A ring of 16 slots of 512 bytes at 0x2000-0x3E00, with the play cursor
 *   (the slot executing, or executed last: it rests there when the unit runs
 *   empty) and the circ cursor (where the next package lands; it moves as
 *   soon as a package is received).
 * - A cold unit reads both cursors 0x2000, pkg_count 0, sys_mode 0 and is
 *   unconfigured (configuration 0). An idle warm unit reads one package in
 *   the unit: the play cursor one slot behind circ.
 * - pkg_count counts the data packages received since the last abort or
 *   mode block, 16 bits, wrapping (it reads 0xFFFF after 65,535, flipSID
 *   #423). It reads 0xFFFF while an abort is carried out.
 * - The mode block (FF FF 01 00) drops what is queued, puts the play cursor
 *   one slot behind circ (circ stays), zeroes pkg_count, and sys_mode reads
 *   0x0081 after the mode delay (default 3 ms; measured 3.2 ms).
 * - The abort block (FF FF FF FF) drops what is queued at once; pkg_count
 *   reads 0xFFFF with the cursors as they were, and after the abort delay
 *   (default 8 ms; measured 6-12 ms) the block takes the slot at circ: play
 *   goes onto it, circ one further, pkg_count 0.
 * - Data packages execute back to back on the fake timeline, one device
 *   cycle per microsecond by default (mock_unit_set_cycle_ps() changes the
 *   rate). Words: `n EE` waits n cycles, `n EF` n * 256, a SID write is
 *   `value (socket << 5 | reg)` on a 4U and `value (0x80 | reg)` on a UPlay
 *   or a Uno, `FF FF` ends the package (or 256 words do). An idle unit starts
 *   a package the moment it lands.
 * - The status block is byte-exact: little-endian words 0x12 = 0x2000,
 *   0x16 = 0x07D0, 0x18 pkg_count, 0x1A play, 0x1C circ, 0x1E sys_mode;
 *   0x20-0x3F the first 32 bytes of the slot at 0x2000 (0xFF when cold and
 *   after an abort: inferred by flipSID, not tested on purpose).
 *
 * Time: the fake clock (microseconds, starting at 1,000,000) is the one
 * source of time. The device reads it through mock_unit_clock(), whose
 * sleep moves it; the test moves it with mock_unit_advance_us(). The unit
 * runs lazily: every transfer and every reader first runs it up to now.
 * A transfer takes no time unless set (mock_unit_set_out_time_us(),
 * mock_unit_set_in_time_us()).
 *
 * Checks: anything the real unit might not survive is counted in
 * mock_unit_counters_t (ring_overflows, protocol_errors, ...); a test
 * checks those are 0.
 *
 * Not thread-safe: one thread drives the device and the mock.
 */

#ifndef MOCK_TRANSPORT_H
#define MOCK_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>

#include "hsusb_device.h"
#include "hsusb_protocol.h"
#include "hsusb_transport.h"

typedef struct mock_unit_s mock_unit_t;

#define MOCK_START_US       1000000
#define MOCK_ABORT_DELAY_US 8000
#define MOCK_MODE_DELAY_US  3000

/* ------------------------------------------------------------------------ */
/* Making one */

/** \brief  A cold 4U, plugged in, nobody else holding it */
mock_unit_t *mock_unit_create(void);
void mock_unit_destroy(mock_unit_t *mu);

/** \brief  The transport; valid until mock_unit_destroy() (its destroy op
 *          does nothing) */
hsusb_transport_t *mock_unit_transport(mock_unit_t *mu);

/** \brief  now_us and sleep_us over the fake clock (sleep moves it) */
hsusb_clock_t mock_unit_clock(mock_unit_t *mu);

/** \brief  Which model the unit is (HSUSB_PRODUCT_*). Set it before
 *          hsusb_device_create(), which reads the model from the transport. */
void mock_unit_set_product(mock_unit_t *mu, uint16_t product_id);

/* ------------------------------------------------------------------------ */
/* Time */

int64_t mock_unit_now_us(const mock_unit_t *mu);

/** \brief  Move the fake clock on and run the unit up to then */
void mock_unit_advance_us(mock_unit_t *mu, int64_t us);

/** \brief  How many times the clock's sleep_us was called, and the sum */
uint64_t mock_unit_sleeps(const mock_unit_t *mu);
int64_t mock_unit_slept_us(const mock_unit_t *mu);

/** \brief  How long one device cycle takes, in picoseconds of fake time
 *          (1,000,000 = 1 MHz, the default; 995,000 is a unit 0.5 % fast) */
void mock_unit_set_cycle_ps(mock_unit_t *mu, int64_t ps);

/** \brief  What a bulk OUT / a bulk IN takes on the fake clock (default 0);
 *          the package lands, or the status is sampled, at its end */
void mock_unit_set_out_time_us(mock_unit_t *mu, int64_t us);
void mock_unit_set_in_time_us(mock_unit_t *mu, int64_t us);

/** \brief  A transfer that times out takes its whole timeout on the clock
 *          (default: no time) */
void mock_unit_set_timeouts_take_time(mock_unit_t *mu, int on);

/** \brief  From the abort block to pkg_count reading 0 (default 8 ms) */
void mock_unit_set_abort_delay_us(mock_unit_t *mu, int64_t us);

/** \brief  From the mode block to sys_mode reading 0x0081 (default 3 ms) */
void mock_unit_set_mode_delay_us(mock_unit_t *mu, int64_t us);

/* ------------------------------------------------------------------------ */
/* The unit's state */

/** \brief  Switched off and on: cold, unconfigured, nothing queued */
void mock_unit_power_cycle(mock_unit_t *mu);

/** \brief  A warm idle unit: configured, mode 0x0081, the next package
 *          landing at \a circ (0x2000-0x3E00) with the play cursor one slot
 *          behind, and \a pkg_count received since the last abort */
void mock_unit_make_idle(mock_unit_t *mu, uint16_t circ, uint16_t pkg_count);

/** \brief  A package arrives as if over USB, from someone else (another
 *          program's queue); 512 bytes */
void mock_unit_inject(mock_unit_t *mu, const uint8_t package[HSUSB_PACKAGE_SIZE]);

void mock_unit_set_configuration(mock_unit_t *mu, int value);
int mock_unit_configuration(const mock_unit_t *mu);

/** \brief  Packages not executed to their end (the first is running) */
unsigned mock_unit_live(mock_unit_t *mu);
uint16_t mock_unit_play_cursor(mock_unit_t *mu);
uint16_t mock_unit_circ_cursor(mock_unit_t *mu);
uint16_t mock_unit_pkg_count(mock_unit_t *mu);
uint16_t mock_unit_sys_mode(mock_unit_t *mu);

/** \brief  Overwrite pkg_count (e.g. 0xFFFE to reach the #423 wrap
 *          without sending 65,535 packages) */
void mock_unit_set_pkg_count(mock_unit_t *mu, uint16_t pkg_count);

/** \brief  The 64 status bytes as the unit would answer now */
void mock_unit_status_bytes(mock_unit_t *mu, uint8_t out[HSUSB_STATUS_SIZE]);

/** \brief  Device cycles executed since the mock was made, exactly (a delay
 *          word under way counts in part; dropped packages don't count) */
uint64_t mock_unit_executed_cycles(mock_unit_t *mu);

/** \brief  Fake time (us) at which the last package received ends or ended;
 *          0 when none was */
int64_t mock_unit_last_end_us(mock_unit_t *mu);

int mock_unit_is_open(const mock_unit_t *mu);
int mock_unit_is_claimed(const mock_unit_t *mu);

/* ------------------------------------------------------------------------ */
/* What the unit executed */

typedef enum mock_event_kind_e {
    MOCK_EVENT_WRITE = 0,   /**< a SID write */
    MOCK_EVENT_CONTROL      /**< a UPlay/Uno control word (0xF0, 0xA0, 0xC0), or
                                 an unknown word on a 4U */
} mock_event_kind_t;

typedef struct mock_event_s {
    int64_t time_us;    /**< fake time it executed (rounded down) */
    int64_t time_ps;    /**< the same, exactly */
    uint64_t cycle;     /**< device cycles executed before it (mock_unit_executed_cycles()) */
    uint8_t socket;     /**< 0-3 */
    uint8_t reg;        /**< $00-$1F; the command byte for a control word */
    uint8_t value;
    uint8_t kind;       /**< mock_event_kind_t */
} mock_event_t;

/** \brief  Everything executed since the last clear, oldest first (the unit
 *          is run up to now first). Valid until the next call into the mock. */
const mock_event_t *mock_unit_events(mock_unit_t *mu, size_t *count);
void mock_unit_clear_events(mock_unit_t *mu);

/** \brief  Writes only, of one socket and register, since the last clear */
size_t mock_unit_count_writes(mock_unit_t *mu, int socket, int reg);

/** \brief  A package as it landed in the ring, whole */
typedef enum mock_package_kind_e {
    MOCK_PACKAGE_DATA = 0,
    MOCK_PACKAGE_MODE,
    MOCK_PACKAGE_ABORT,
    MOCK_PACKAGE_UNKNOWN_COMMAND,
    MOCK_PACKAGE_DROPPED    /**< a data package refused (ring overflow, abort under way) */
} mock_package_kind_t;

typedef struct mock_package_s {
    int64_t time_us;    /**< when it landed */
    uint64_t cycles;    /**< the sum of its delay words */
    unsigned in_unit;   /**< packages in the unit by the cursors right after */
    uint8_t kind;       /**< mock_package_kind_t */
    uint8_t bytes[HSUSB_PACKAGE_SIZE];
} mock_package_t;

/** \brief  Every package received since the last clear, oldest first */
const mock_package_t *mock_unit_packages(const mock_unit_t *mu, size_t *count);
void mock_unit_clear_packages(mock_unit_t *mu);

typedef struct mock_counters_s {
    uint64_t opens;
    uint64_t closes;
    uint64_t claims;
    uint64_t set_configurations;
    uint64_t transfers_out;     /**< every bulk OUT asked for */
    uint64_t transfers_in;      /**< every bulk IN asked for */
    uint64_t bytes_out;         /**< bytes that reached the unit */
    uint64_t packages_received; /**< data packages put in the ring */
    uint64_t mode_blocks;
    uint64_t aborts;
    uint64_t dropped_by_abort;  /**< data packages an abort or mode block dropped */
    uint64_t writes_executed;
    /** Times the unit ran empty after executing a package */
    uint64_t idle_periods;
    /** Data packages that came with 16 live in the ring: they would
     *  overwrite the one executing. Dropped. Always a test failure. */
    uint64_t ring_overflows;
    /** A wrong endpoint, a status size other than 64, a timeout other than
     *  250 ms, a zero-length OUT, a transfer on an unclaimed interface, a
     *  package during an abort, a mode block into a busy queue, an unknown
     *  command block, a write to a register above $18 or a socket the model
     *  hasn't. Always a test failure. */
    uint64_t protocol_errors;
    /** A write less than 6 cycles after the write before it */
    uint64_t writes_under_floor;
    /** Data packages received while sys_mode wasn't 0x0081 */
    uint64_t packages_before_mode;
    unsigned most_in_unit;      /**< by the cursors, right after a package landed */
    unsigned most_live;         /**< the most packages live at once */
} mock_counters_t;

const mock_counters_t *mock_unit_counters(mock_unit_t *mu);

/* ------------------------------------------------------------------------ */
/* Faults */

typedef enum mock_direction_e {
    MOCK_OUT = 1,
    MOCK_IN = 2,
    MOCK_BOTH = 3
} mock_direction_t;

/** \brief  The next bulk OUT moves at most \a max_bytes (they reach the
 *          unit) and returns \a result. Scripted outcomes queue up (32 at
 *          most each way) and are used in order. */
void mock_unit_script_out(mock_unit_t *mu, hsusb_usb_result_t result, size_t max_bytes);

/** \brief  The next bulk IN returns \a result with \a bytes of the status
 *          (fewer than 64: a short read) */
void mock_unit_script_in(mock_unit_t *mu, hsusb_usb_result_t result, size_t bytes);

/** \brief  The next \a count transfers of \a direction fail with \a result
 *          and move nothing (MOCK_BOTH: each direction gets \a count) */
void mock_unit_fail_next(mock_unit_t *mu, mock_direction_t direction,
                         hsusb_usb_result_t result, unsigned count);

/** \brief  Pulled out: every call says GONE (open: NOT_FOUND) until
 *          mock_unit_replug(), which keeps the unit's state (it has its own
 *          supply) */
void mock_unit_unplug(mock_unit_t *mu);
void mock_unit_replug(mock_unit_t *mu);

/** \brief  open() returns \a result (HSUSB_USB_OK: no refusal) and
 *          exclusive_owner gives \a raw_owner as the system would name it
 *          ("pid 71004, flipSID"; NULL or "": nobody named) */
void mock_unit_refuse_open(mock_unit_t *mu, hsusb_usb_result_t result, const char *raw_owner);

/** \brief  The next claim / set_configuration returns \a result (queued, 8
 *          at most each) */
void mock_unit_script_claim(mock_unit_t *mu, hsusb_usb_result_t result);
void mock_unit_script_set_configuration(mock_unit_t *mu, hsusb_usb_result_t result);

/** \brief  Wedged: takes packages and answers, executes nothing more */
void mock_unit_freeze(mock_unit_t *mu, int on);

/** \brief  The mode block never sets the mode / the abort never ends */
void mock_unit_hold_mode(mock_unit_t *mu, int on);
void mock_unit_hold_abort(mock_unit_t *mu, int on);

/** \brief  Called with the 64 status bytes before a status read returns
 *          them, to make it lie (NULL: none) */
typedef void (*mock_status_hook_t)(void *context, uint8_t bytes[HSUSB_STATUS_SIZE]);
void mock_unit_set_status_hook(mock_unit_t *mu, mock_status_hook_t hook, void *context);

#endif
