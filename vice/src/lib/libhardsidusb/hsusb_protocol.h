/*
 * hsusb_protocol.h - The HardSID USB wire format.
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

/** \file   hsusb_protocol.h
 * \brief   The HardSID USB wire format: constants, ops, packages, status
 *
 * Pure code with no I/O, so all of it can be tested without a unit.
 *
 * Evidence for the protocol (flipSID docs/hardsid-usb.md): a single vendor
 * lineage (every implementation found descends from the vendor's client
 * library), one third-party USB capture of ACID64 driving a real 4U, and
 * flipSID's own runs on a 4U. The UPlay's and the Uno's control words come
 * from JSIDPlay2's hardsid.js only and have never run on a unit.
 */

#ifndef HSUSB_PROTOCOL_H
#define HSUSB_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------ */
/* Identity and USB topology */

#define HSUSB_VENDOR_ID         0x6581
#define HSUSB_PRODUCT_4U        0x8580  /**< measured */
#define HSUSB_PRODUCT_UPLAY     0x8581  /**< from JSIDPlay2 only, never run */
#define HSUSB_PRODUCT_UNO       0x8582  /**< from JSIDPlay2 only, never run */

#define HSUSB_USB_CONFIGURATION 1
#define HSUSB_USB_INTERFACE     0
#define HSUSB_ENDPOINT_OUT      0x02    /**< bulk: packages and command blocks */
#define HSUSB_ENDPOINT_IN       0x81    /**< bulk: the 64-byte status */
#define HSUSB_ENDPOINT_ISO_OUT  0x04    /**< isochronous, unused (512 B/ms) */
#define HSUSB_ENDPOINT_ISO_IN   0x83    /**< isochronous, unused (64 B/ms) */
#define HSUSB_USB_PACKET_SIZE   64      /**< full speed */

#define HSUSB_TRANSFER_TIMEOUT_MS   250 /**< every bulk transfer */
#define HSUSB_POLL_TIMEOUT_MS       500 /**< every poll loop (mode, abort, queue) */

/** \brief  The HardSID USB models */
typedef enum hsusb_model_e {
    HSUSB_MODEL_NONE = 0,
    HSUSB_MODEL_4U,     /**< four sockets, all live at once */
    HSUSB_MODEL_UPLAY,  /**< two sockets, a relay connects one at a time */
    HSUSB_MODEL_UNO     /**< one socket, powered on at the open */
} hsusb_model_t;

/** \brief  The model of a product id, HSUSB_MODEL_NONE when not a HardSID */
hsusb_model_t hsusb_model_of(unsigned product_id);

/** \brief  "HardSID 4U", "HardSID UPlay", "HardSID Uno" or "unknown" */
const char *hsusb_model_name(hsusb_model_t model);

/** \brief  Sockets of the model: 4, 2, 1 (0 for none) */
unsigned hsusb_socket_count(hsusb_model_t model);

/** \brief  Sockets that can sound at once: 4, 1, 1 (0 for none) */
unsigned hsusb_live_socket_count(hsusb_model_t model);

/* ------------------------------------------------------------------------ */
/* Words
 *
 * A word is 2 bytes: data first, then command.
 */

#define HSUSB_CMD_DELAY_LOW     0xEE    /**< wait data cycles */
#define HSUSB_CMD_DELAY_HIGH    0xEF    /**< wait data * 256 cycles */
#define HSUSB_CMD_END           0xFF    /**< FF FF: end of package */

/** No EE word below 4 cycles (the vendor's note). */
#define HSUSB_MIN_DELAY         4
/** Measured (flipSID runs 14-16): a delay and a write take max(delay, 6). */
#define HSUSB_MIN_WRITE_DELAY   6
#define HSUSB_MAX_PAIR_DELAY    0xFFFF

#define HSUSB_MAX_SOCKETS       4
#define HSUSB_LAST_REGISTER     0x18    /**< $19-$1F are never written */
#define HSUSB_SID_REGISTERS     25

/* UPlay and Uno control words (untested on a unit) */
#define HSUSB_CMD_POWER         0xF0
#define HSUSB_POWER_OFF_BIT     0x01
#define HSUSB_POWER_RESET_RELEASED_BIT 0x02
#define HSUSB_POWER_MUTE_BIT    0x04
#define HSUSB_CMD_RELAY_SID1    0xA0
#define HSUSB_CMD_RELAY_SID2    0xC0
#define HSUSB_CMD_RELAY_RELEASE 0x80
#define HSUSB_POWER_SETTLE_CYCLES   60000
#define HSUSB_RELAY_SETTLE_CYCLES   30000
#define HSUSB_POWER_LEAD_CYCLES     5000
#define HSUSB_RELAY_INTERVAL_CYCLES 250000
#define HSUSB_MAX_CONTROL_OPS   10

/** \brief  The command byte of a SID write for the model
 *
 * 4U: (socket << 5) | reg. UPlay and Uno: 0x80 | reg (the relay or the one
 * socket decides the chip).
 */
uint8_t hsusb_write_command(hsusb_model_t model, unsigned socket, unsigned reg);

/* ------------------------------------------------------------------------ */
/* Device ops: "wait delay device cycles (1 MHz), then write" */

#define HSUSB_OP_WRITE      0x01
#define HSUSB_OP_CONTROL    0x02

typedef struct hsusb_op_s {
    uint32_t delay;     /**< device cycles before the write */
    uint8_t socket;     /**< 0-3 */
    uint8_t reg;        /**< $00-$18, or the command byte of a control op */
    uint8_t value;
    uint8_t flags;      /**< HSUSB_OP_WRITE, HSUSB_OP_CONTROL; 0 = a bare delay */
} hsusb_op_t;

hsusb_op_t hsusb_write_op(uint32_t delay, unsigned socket, unsigned reg, unsigned value);
hsusb_op_t hsusb_delay_op(uint32_t delay);
hsusb_op_t hsusb_control_op(uint32_t delay, unsigned command, unsigned data);

/** \brief  Whether an op may become a word: a bare delay, or a SID write to a
 *          valid socket and register. Control ops are not valid SID writes.
 *
 * Critical: a write to socket 7 register $0E would encode as 0xEE, a delay
 * word, so unchecked values must never reach the encoder.
 */
int hsusb_op_valid(const hsusb_op_t *op);

/** \brief  Sum of the ops' delays */
uint64_t hsusb_ops_total_delay(const hsusb_op_t *ops, size_t count);

/** \brief  The Uno's power-on ops (5 V on with reset held and muted, then
 *          released and unmuted). Writes at most HSUSB_MAX_CONTROL_OPS ops.
 * \return  the number of ops
 */
size_t hsusb_power_on_ops(hsusb_op_t *out);

/** \brief  The UPlay's and the Uno's power-off ops, sent at the close */
size_t hsusb_power_off_ops(hsusb_op_t *out);

/** \brief  The UPlay's relay switch to \a socket (0 or 1); it power-cycles
 *          and resets that chip and takes 250 ms on the unit's timeline
 */
size_t hsusb_relay_ops(unsigned socket, hsusb_op_t *out);

/* ------------------------------------------------------------------------ */
/* Packages and the unit's ring */

#define HSUSB_PACKAGE_SIZE      512     /**< one slot of the unit's ring */
#define HSUSB_WORDS_PER_PACKAGE 256
#define HSUSB_SHAPE_A_MAX_WORDS 254
#define HSUSB_VENDOR_TRANSFER_SIZE (4 * HSUSB_PACKAGE_SIZE)
#define HSUSB_RING_SIZE         0x2000  /**< 8,192 bytes, 16 slots */
#define HSUSB_RING_PACKAGES     16
#define HSUSB_RING_BASE         0x2000  /**< cursors run 0x2000-0x3E00 and wrap */
/** The fill rule: at most this many packages in the unit, the executing
 *  one included. Half the ring, where the vendor reports busy; writing into
 *  a full ring was never tested. */
#define HSUSB_MAX_PENDING_PACKAGES 8

/** \brief  How a package is laid out */
typedef enum hsusb_shape_e {
    /** Up to 254 words, then FF FF, then zeros (the default, the only shape
     *  run on a unit). */
    HSUSB_SHAPE_A = 0,
    /** Exactly 256 words and no FF FF: a part-filled package is filled by
     *  splitting its delays into words of 4 cycles or more, and with 4-cycle
     *  words on credit when it holds too little delay. */
    HSUSB_SHAPE_B,
    /** The vendor's: a full package is 256 words with no FF FF, sent four at
     *  once; only a flush ends with FF FF. A flush of 255 words is filled to
     *  256 as in shape B, so FF FF is never a package's last word. */
    HSUSB_SHAPE_STREAM
} hsusb_shape_t;

typedef struct hsusb_package_info_s {
    uint16_t words;     /**< without the FF FF */
    uint16_t writes;
    uint64_t cycles;    /**< the sum of its delay words */
} hsusb_package_info_t;

/** \brief  Packs device ops into packages
 *
 * A stream encoder: it carries the delay debt, and what didn't fit, from
 * one package to the next. Nothing here allocates.
 *
 * Delays (the vendor's encoding, with our floor):
 * - 0 sends nothing; below 256 `n EE`; a low byte of 0 `hi EF`; otherwise
 *   `hi EF`, `lo EE`. Above 65,535 `FF EF` words (65,280 cycles each) come
 *   first.
 * - Floor: an EE word is never under 4 cycles, so 1-3 cycles go out as 4
 *   (0x0102 becomes `01 EF 04 EE`). A write's delay of 1-5 cycles goes out
 *   as 6, which is what the unit takes for it anyway. The cycles added are a
 *   debt, repaid from later delays, which are shortened but never below
 *   their floor.
 * - A hi/lo pair never straddles two packages. With one word of room, the
 *   delay is split instead: one EE word here, and the rest, 4 cycles or
 *   more, opens the next package.
 *
 * A write is never reordered or dropped, with one exception: an op that
 * hsusb_op_valid() refuses (or a control op on a 4U) keeps its delay and
 * loses its write (counted in \c rejected).
 *
 * Treat the fields as private; use the functions.
 */
typedef struct hsusb_encoder_s {
    uint8_t buffer[HSUSB_PACKAGE_SIZE];
    size_t words;
    uint16_t writes;
    uint64_t cycles;
    uint64_t carry;     /**< delay still to emit before the held write */
    uint64_t debt;
    uint64_t rejected;
    uint8_t held_data;
    uint8_t held_command;
    int has_held_write;
    int full;
    hsusb_shape_t shape;
    hsusb_shape_t next_shape;
    hsusb_model_t model;
} hsusb_encoder_t;

void hsusb_encoder_init(hsusb_encoder_t *e, hsusb_shape_t shape, hsusb_model_t model);

/** \brief  Shape of the next package; the open one keeps its shape unless
 *          it is still empty */
void hsusb_encoder_set_shape(hsusb_encoder_t *e, hsusb_shape_t shape);

/** \brief  Add an op to the open package
 *
 * \return  1 when taken; 0, with nothing taken, when the package is full
 *          (take it first). An op that was taken is never handed back: what
 *          didn't fit of it opens the next package.
 */
int hsusb_encoder_add(hsusb_encoder_t *e, const hsusb_op_t *op);

/** \brief  Add ops while they are taken; returns how many were */
size_t hsusb_encoder_add_many(hsusb_encoder_t *e, const hsusb_op_t *ops, size_t count);

/** \brief  Nothing to send: take would return 0 */
int hsusb_encoder_empty(const hsusb_encoder_t *e);

/** \brief  add would refuse */
int hsusb_encoder_full(const hsusb_encoder_t *e);

size_t hsusb_encoder_words(const hsusb_encoder_t *e);

/** \brief  Close the open package into \a out (all 512 bytes) and open the
 *          next with whatever was held over
 *
 * \return  1 with \a info filled; 0, \a out untouched, when there is nothing
 *          to send. An empty package is never made: its first word would be
 *          FF FF, which the unit reads as a command ("set mode") there.
 */
int hsusb_encoder_take(hsusb_encoder_t *e, uint8_t out[HSUSB_PACKAGE_SIZE],
                       hsusb_package_info_t *info);

/** \brief  Cycles added that later delays haven't repaid yet */
uint64_t hsusb_encoder_debt(const hsusb_encoder_t *e);

/** \brief  Delay accepted but not in a package yet */
uint64_t hsusb_encoder_held_cycles(const hsusb_encoder_t *e);

/** \brief  Writes dropped for an out-of-range socket or register, and
 *          control words for a 4U */
uint64_t hsusb_encoder_rejected(const hsusb_encoder_t *e);

/** \brief  After an abort: forget the open package, what was held over and
 *          the debt (not the rejected count) */
void hsusb_encoder_reset(hsusb_encoder_t *e);

/* ------------------------------------------------------------------------ */
/* Command blocks: the only two packages whose first word is FF FF */

/** \brief  FF FF 01 00 and zeros: "set mode 1"
 *
 * Sent when hsusb_mode_needs_setting(); the status then reads
 * HSUSB_SYS_MODE_READY (3 ms on the unit).
 */
void hsusb_mode_block(uint8_t out[HSUSB_PACKAGE_SIZE]);

/** \brief  FF FF FF FF and zeros: drop what is queued
 *
 * pkg_count is then polled back to 0: it reads HSUSB_PKG_COUNT_ABORTING
 * first, then 0 some 6-12 ms later, with the cursors moved.
 */
void hsusb_abort_block(uint8_t out[HSUSB_PACKAGE_SIZE]);

/* ------------------------------------------------------------------------ */
/* Status */

#define HSUSB_STATUS_SIZE               64
#define HSUSB_STATUS_OFFSET_PKG_COUNT   0x18
#define HSUSB_STATUS_OFFSET_PLAY_CURSOR 0x1A
#define HSUSB_STATUS_OFFSET_CIRC_CURSOR 0x1C
#define HSUSB_STATUS_OFFSET_SYS_MODE    0x1E
#define HSUSB_SYS_MODE_READY            0x0081
#define HSUSB_PKG_COUNT_ABORTING        0xFFFF

/** \brief  The 64-byte status block, as measured (flipSID runs 3-10) */
typedef struct hsusb_status_block_s {
    /** A running count of the packages received since the last abort or
     *  mode block. Never goes down by itself; 16 bits, so it wraps. Not a
     *  queue length. */
    uint16_t pkg_count;
    /** The slot of the package executing, or executed last. */
    uint16_t play_cursor;
    /** Where the next package lands; moves as soon as one is received. */
    uint16_t circ_cursor;
    /** 0x0000 cold, 0x0081 after the mode block. */
    uint16_t sys_mode;
    uint8_t raw[HSUSB_STATUS_SIZE];
} hsusb_status_block_t;

/** \brief  Parse a status block
 *
 * \return  1 on success; 0 unless there are exactly 64 bytes (a short read
 *          is the transport's failure, not a status to guess from)
 */
int hsusb_parse_status(const uint8_t *bytes, size_t size, hsusb_status_block_t *out);

/** \brief  A little-endian word of the raw block */
uint16_t hsusb_status_word(const hsusb_status_block_t *s, size_t offset);

/** \brief  The mode block is skipped when the low nibble already reads 1 */
int hsusb_mode_needs_setting(uint16_t sys_mode);

/** \brief  Packages in the unit, the executing one included
 *
 * An idle unit reads 1 (the play cursor stays on the last slot it
 * executed), a cold one 0.
 */
unsigned hsusb_packages_in_unit(uint16_t play_cursor, uint16_t circ_cursor);

/** \brief  The fill rule: \a count more packages may go while the unit then
 *          holds at most HSUSB_MAX_PENDING_PACKAGES
 *
 * By the cursors only: gating on pkg_count stopped the unit for good after
 * 65,535 packages in flipSID (#423).
 */
int hsusb_may_take_packages(const hsusb_status_block_t *s, unsigned count);

/** \brief  Free bytes in the unit's ring (the vendor's arithmetic;
 *          informational) */
uint16_t hsusb_ring_free_bytes(uint16_t play_cursor, uint16_t circ_cursor);

#ifdef __cplusplus
}
#endif

#endif
