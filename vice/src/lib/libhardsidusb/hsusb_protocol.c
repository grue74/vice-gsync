/*
 * hsusb_protocol.c - The HardSID USB wire format.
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

/** \file   hsusb_protocol.c
 * \brief   The HardSID USB wire format: ops, the package encoder, the command
 *          blocks, the status and the UPlay's and Uno's control sequences
 *
 * Ported from flipSID's src/hardsid/protocol.cpp; the bytes it makes are the
 * same.
 */

#include <assert.h>
#include <string.h>

#include "hsusb_protocol.h"

/* The largest EF word: 0xFF00 cycles. Taking these off a delay above one
 * pair always leaves 256 or more, so the remainder never needs the floor. */
#define MAX_HIGH_DELAY  0xFF00u

static uint64_t u64min(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

/* ------------------------------------------------------------------------ */
/* Models */

hsusb_model_t hsusb_model_of(unsigned product_id)
{
    switch (product_id) {
        case HSUSB_PRODUCT_4U:
            return HSUSB_MODEL_4U;
        case HSUSB_PRODUCT_UPLAY:
            return HSUSB_MODEL_UPLAY;
        case HSUSB_PRODUCT_UNO:
            return HSUSB_MODEL_UNO;
        default:
            return HSUSB_MODEL_NONE;
    }
}

const char *hsusb_model_name(hsusb_model_t model)
{
    switch (model) {
        case HSUSB_MODEL_4U:
            return "HardSID 4U";
        case HSUSB_MODEL_UPLAY:
            return "HardSID UPlay";
        case HSUSB_MODEL_UNO:
            return "HardSID Uno";
        default:
            return "unknown";
    }
}

unsigned hsusb_socket_count(hsusb_model_t model)
{
    switch (model) {
        case HSUSB_MODEL_4U:
            return 4;
        case HSUSB_MODEL_UPLAY:
            return 2;
        case HSUSB_MODEL_UNO:
            return 1;
        default:
            return 0;
    }
}

/* Sockets that can sound at the same time: a UPlay's relay connects one of
 * its two. */
unsigned hsusb_live_socket_count(hsusb_model_t model)
{
    switch (model) {
        case HSUSB_MODEL_4U:
            return 4;
        case HSUSB_MODEL_UPLAY:
        case HSUSB_MODEL_UNO:
            return 1;
        default:
            return 0;
    }
}

/* A UPlay or a Uno takes every SID write as the 4U's socket 4 would: the
 * relay, not the command, says which chip gets it. */
uint8_t hsusb_write_command(hsusb_model_t model, unsigned socket, unsigned reg)
{
    if (model == HSUSB_MODEL_4U) {
        return (uint8_t)(((socket << 5) | reg) & 0xFF);
    }
    return (uint8_t)((0x80 | reg) & 0xFF);
}

/* ------------------------------------------------------------------------ */
/* Ops */

/* Out-of-range sockets and registers saturate instead of wrapping, so
 * hsusb_op_valid() still refuses them (256 must not become socket 0). */
static uint8_t saturate8(unsigned v)
{
    return (uint8_t)(v > 0xFF ? 0xFF : v);
}

hsusb_op_t hsusb_write_op(uint32_t delay, unsigned socket, unsigned reg, unsigned value)
{
    hsusb_op_t op;

    op.delay = delay;
    op.socket = saturate8(socket);
    op.reg = saturate8(reg);
    op.value = (uint8_t)(value & 0xFF);
    op.flags = HSUSB_OP_WRITE;
    return op;
}

hsusb_op_t hsusb_delay_op(uint32_t delay)
{
    hsusb_op_t op;

    op.delay = delay;
    op.socket = 0;
    op.reg = 0;
    op.value = 0;
    op.flags = 0;
    return op;
}

/* A word for the unit itself, not a SID: a UPlay's or a Uno's power and
 * relay. It counts as a write for the delay floors, and hsusb_op_valid()
 * says no to it, so nothing takes it for a register. */
hsusb_op_t hsusb_control_op(uint32_t delay, unsigned command, unsigned data)
{
    hsusb_op_t op;

    op.delay = delay;
    op.socket = 0;
    op.reg = (uint8_t)(command & 0xFF);
    op.value = (uint8_t)(data & 0xFF);
    op.flags = HSUSB_OP_WRITE | HSUSB_OP_CONTROL;
    return op;
}

int hsusb_op_valid(const hsusb_op_t *op)
{
    if (!(op->flags & HSUSB_OP_WRITE)) {
        return 1;
    }
    return !(op->flags & HSUSB_OP_CONTROL)
           && op->socket < HSUSB_MAX_SOCKETS
           && op->reg <= HSUSB_LAST_REGISTER;
}

uint64_t hsusb_ops_total_delay(const hsusb_op_t *ops, size_t count)
{
    uint64_t cycles = 0;
    size_t i;

    for (i = 0; i < count; i++) {
        cycles += ops[i].delay;
    }
    return cycles;
}

/* ------------------------------------------------------------------------ */
/* The UPlay's and the Uno's control words
 *
 * The reference's sequences (JSIDPlay2's hardsid.js), word for word. Its
 * first "wait 4" is no real wait but an opening delay word, as the
 * scheduler's throwaway prime delay is. Never run on a unit.
 */

static uint8_t power_word(int off, int reset_released, int muted)
{
    return (uint8_t)((off ? HSUSB_POWER_OFF_BIT : 0)
                     | (reset_released ? HSUSB_POWER_RESET_RELEASED_BIT : 0)
                     | (muted ? HSUSB_POWER_MUTE_BIT : 0));
}

/* 5 V on with the reset held, then the reset let go and the output unmuted,
 * and the reference's "security" wait of 10 cycles. */
static size_t append_power_on(hsusb_op_t *out, size_t count, uint32_t lead)
{
    out[count++] = hsusb_control_op(lead, HSUSB_CMD_POWER, power_word(0, 0, 1));
    out[count++] = hsusb_control_op(HSUSB_POWER_SETTLE_CYCLES, HSUSB_CMD_POWER,
                                    power_word(0, 1, 0));
    out[count++] = hsusb_delay_op(10);
    return count;
}

size_t hsusb_power_on_ops(hsusb_op_t *out)
{
    out[0] = hsusb_delay_op(HSUSB_MIN_DELAY);
    return append_power_on(out, 1, HSUSB_POWER_LEAD_CYCLES);
}

size_t hsusb_power_off_ops(hsusb_op_t *out)
{
    out[0] = hsusb_control_op(HSUSB_POWER_LEAD_CYCLES, HSUSB_CMD_POWER, power_word(0, 1, 1));
    out[1] = hsusb_control_op(HSUSB_POWER_SETTLE_CYCLES, HSUSB_CMD_POWER, power_word(1, 1, 1));
    return 2;
}

size_t hsusb_relay_ops(unsigned socket, hsusb_op_t *out)
{
    size_t count = 0;
    uint64_t used;

    if (socket > 1) {
        return 0;
    }
    out[count++] = hsusb_delay_op(HSUSB_MIN_DELAY);
    out[count++] = hsusb_control_op(0, HSUSB_CMD_POWER, power_word(0, 1, 1));
    out[count++] = hsusb_control_op(HSUSB_POWER_SETTLE_CYCLES, HSUSB_CMD_POWER,
                                    power_word(1, 1, 1));
    out[count++] = hsusb_control_op(HSUSB_RELAY_SETTLE_CYCLES,
                                    socket == 0 ? HSUSB_CMD_RELAY_SID1 : HSUSB_CMD_RELAY_SID2, 0);
    out[count++] = hsusb_control_op(HSUSB_RELAY_SETTLE_CYCLES, HSUSB_CMD_RELAY_RELEASE, 0);
    count = append_power_on(out, count, HSUSB_RELAY_SETTLE_CYCLES);
    /* What is left of the interval, so that a second switch can't follow
     * sooner. */
    used = hsusb_ops_total_delay(out, count);
    out[count++] = hsusb_delay_op((uint32_t)(HSUSB_RELAY_INTERVAL_CYCLES - used));
    return count;
}

/* ------------------------------------------------------------------------ */
/* The package encoder */

/* What a delay word waits, in cycles; 0 for a write. */
static uint64_t delay_cycles(uint8_t data, uint8_t command)
{
    if (command == HSUSB_CMD_DELAY_LOW) {
        return data;
    }
    if (command == HSUSB_CMD_DELAY_HIGH) {
        return (uint64_t)data << 8;
    }
    return 0;
}

/* How many more words a delay word can become, each of 4 cycles or more. */
static size_t split_room(uint8_t data, uint8_t command)
{
    uint64_t cycles = delay_cycles(data, command);

    return cycles < 2 * HSUSB_MIN_DELAY ? 0 : (size_t)(cycles / HSUSB_MIN_DELAY) - 1;
}

/* Shape A stops at 254 words: room for the FF FF, and one zero word. */
static size_t capacity(const hsusb_encoder_t *e)
{
    return e->shape == HSUSB_SHAPE_A ? HSUSB_SHAPE_A_MAX_WORDS : HSUSB_WORDS_PER_PACKAGE;
}

static void put(hsusb_encoder_t *e, uint8_t data, uint8_t command)
{
    assert(e->words < HSUSB_WORDS_PER_PACKAGE);
    e->buffer[2 * e->words] = data;
    e->buffer[2 * e->words + 1] = command;
    e->words++;
}

/* Emits the held delay into the open package as far as it fits. 1 when all
 * of it went. */
static int emit_carry(hsusb_encoder_t *e)
{
    while (e->carry > 0) {
        size_t room = capacity(e) - e->words;
        uint8_t high;
        uint8_t low;

        if (room == 0) {
            return 0;
        }
        if (e->carry > HSUSB_MAX_PAIR_DELAY) {
            put(e, 0xFF, HSUSB_CMD_DELAY_HIGH);
            e->cycles += MAX_HIGH_DELAY;
            e->carry -= MAX_HIGH_DELAY;
            continue;
        }
        high = (uint8_t)(e->carry >> 8);
        low = (uint8_t)(e->carry & 0xFF);
        if (high != 0 && low != 0 && room < 2) {
            /* A pair would straddle. One EE word here instead, sized so that
             * the rest is still 4 cycles or more; it is encoded afresh in the
             * next package. */
            uint8_t part = (uint8_t)u64min(0xFF, e->carry - HSUSB_MIN_DELAY);
            put(e, part, HSUSB_CMD_DELAY_LOW);
            e->cycles += part;
            e->carry -= part;
            continue;
        }
        if (high != 0) {
            put(e, high, HSUSB_CMD_DELAY_HIGH);
            e->cycles += (uint64_t)high << 8;
        }
        if (low != 0) {
            /* The floor: 1-3 cycles go out as 4, and the difference is
             * owed. */
            uint8_t sent = low < HSUSB_MIN_DELAY ? (uint8_t)HSUSB_MIN_DELAY : low;
            put(e, sent, HSUSB_CMD_DELAY_LOW);
            e->cycles += sent;
            e->debt += (uint64_t)(sent - low);
        }
        e->carry = 0;
    }
    return 1;
}

/* Moves what is held (the rest of a delay, then the write it belongs to)
 * into the open package, and marks the package full when something stays
 * behind. */
static void advance(hsusb_encoder_t *e)
{
    if (!emit_carry(e)) {
        e->full = 1;
        return;
    }
    if (e->has_held_write) {
        if (e->words == capacity(e)) {
            e->full = 1;
            return;
        }
        put(e, e->held_data, e->held_command);
        e->writes++;
        e->has_held_write = 0;
    }
}

void hsusb_encoder_init(hsusb_encoder_t *e, hsusb_shape_t shape, hsusb_model_t model)
{
    memset(e, 0, sizeof *e);
    e->shape = shape;
    e->next_shape = shape;
    e->model = model;
}

void hsusb_encoder_set_shape(hsusb_encoder_t *e, hsusb_shape_t shape)
{
    e->next_shape = shape;
    if (e->words == 0) {
        e->shape = shape;
    }
}

int hsusb_encoder_add(hsusb_encoder_t *e, const hsusb_op_t *op)
{
    uint64_t delay;
    uint64_t floor;
    int write;
    int control;
    int accepted;

    if (e->full) {
        return 0;
    }
    write = (op->flags & HSUSB_OP_WRITE) != 0;
    control = (op->flags & HSUSB_OP_CONTROL) != 0;
    delay = op->delay;
    floor = write ? HSUSB_MIN_WRITE_DELAY : HSUSB_MIN_DELAY;
    if (delay != 0 && delay < floor) {
        /* The unit would take the floor's time for it; sent as that, it is
         * on the books. (1-3 cycles with no write get their floor in
         * emit_carry().) */
        if (write) {
            e->debt += floor - delay;
            delay = floor;
        }
    } else if (e->debt > 0 && delay > floor) {
        /* Repay from what this delay has above the floor. */
        uint64_t paid = u64min(e->debt, delay - floor);
        delay -= paid;
        e->debt -= paid;
    }
    e->carry = delay;
    if (write) {
        if (control) {
            accepted = e->model == HSUSB_MODEL_UPLAY || e->model == HSUSB_MODEL_UNO;
        } else {
            accepted = hsusb_op_valid(op) && op->socket < hsusb_socket_count(e->model);
        }
        if (accepted) {
            e->has_held_write = 1;
            e->held_data = op->value;
            e->held_command = control ? op->reg
                                      : hsusb_write_command(e->model, op->socket, op->reg);
        } else {
            e->rejected++;
        }
    }
    advance(e);
    return 1;
}

size_t hsusb_encoder_add_many(hsusb_encoder_t *e, const hsusb_op_t *ops, size_t count)
{
    size_t taken = 0;

    while (taken < count && hsusb_encoder_add(e, &ops[taken])) {
        taken++;
    }
    return taken;
}

int hsusb_encoder_empty(const hsusb_encoder_t *e)
{
    return e->words == 0;
}

int hsusb_encoder_full(const hsusb_encoder_t *e)
{
    return e->full;
}

size_t hsusb_encoder_words(const hsusb_encoder_t *e)
{
    return e->words;
}

/* Shape B, and the vendor's shape at 255 words: brings a part-filled package
 * to 256 words without changing what it does. The delay words are split from
 * the last one backwards, so the package's front, and with it a throwaway
 * first delay, stays as it was written; the usual case is a trailing filler
 * delay that takes all of it. */
static void fill_to_capacity(hsusb_encoder_t *e)
{
    uint8_t old[HSUSB_PACKAGE_SIZE];
    size_t need = HSUSB_WORDS_PER_PACKAGE - e->words;
    size_t first = e->words;
    size_t first_extra = 0;
    size_t old_words;
    size_t i;

    /* Backwards: every delay word after `first` gives all its room, `first`
     * gives the rest. */
    for (i = e->words; need > 0 && i-- > 0;) {
        size_t room = split_room(e->buffer[2 * i], e->buffer[2 * i + 1]);
        if (room == 0) {
            continue;
        }
        first_extra = need < room ? need : room;
        need -= first_extra;
        first = i;
    }

    memcpy(old, e->buffer, sizeof old);
    old_words = e->words;
    e->words = first;
    for (i = first; i < old_words; i++) {
        uint8_t data = old[2 * i];
        uint8_t command = old[2 * i + 1];
        size_t extra = i == first ? first_extra : split_room(data, command);
        uint64_t rest;
        size_t after;

        if (extra == 0) {
            put(e, data, command);
            continue;
        }
        /* One word's delay as extra + 1 words: the largest word that leaves
         * 4 cycles for each one after it, every time. For a single word's
         * value (4-255, or a multiple of 256) that comes out exact for any
         * count from 2 up. */
        rest = delay_cycles(data, command);
        for (after = extra + 1; after-- > 0;) {
            uint64_t budget = rest - (uint64_t)HSUSB_MIN_DELAY * after;
            if (budget >= 256) {
                uint8_t high = (uint8_t)u64min(budget >> 8, 0xFF);
                put(e, high, HSUSB_CMD_DELAY_HIGH);
                rest -= (uint64_t)high << 8;
            } else {
                put(e, (uint8_t)budget, HSUSB_CMD_DELAY_LOW);
                rest -= budget;
            }
        }
        assert(rest == 0);
    }

    /* Too little delay in the package to split: 4-cycle words on credit,
     * after everything else, repaid from the next packages' delays like any
     * padding. */
    for (; need > 0; need--) {
        put(e, (uint8_t)HSUSB_MIN_DELAY, HSUSB_CMD_DELAY_LOW);
        e->cycles += HSUSB_MIN_DELAY;
        e->debt += HSUSB_MIN_DELAY;
    }
    assert(e->words == HSUSB_WORDS_PER_PACKAGE);
}

int hsusb_encoder_take(hsusb_encoder_t *e, uint8_t out[HSUSB_PACKAGE_SIZE],
                       hsusb_package_info_t *info)
{
    if (e->words == 0) {
        return 0;
    }
    if (e->shape == HSUSB_SHAPE_B || e->words == HSUSB_WORDS_PER_PACKAGE - 1) {
        /* 255 words happen in the vendor's shape only (A stops at 254): the
         * marker would be the package's last word with nothing after it, and
         * whether FF FF swallows the word that follows, across packages too,
         * is unverified. One more delay word instead, as shape B does, and no
         * marker. */
        if (e->words < HSUSB_WORDS_PER_PACKAGE) {
            fill_to_capacity(e);
        }
    } else if (e->words < HSUSB_WORDS_PER_PACKAGE) {
        /* The rest of the buffer is zero since the package was opened. */
        e->buffer[2 * e->words] = 0xFF;
        e->buffer[2 * e->words + 1] = HSUSB_CMD_END;
    }
    memcpy(out, e->buffer, HSUSB_PACKAGE_SIZE);
    if (info != NULL) {
        info->words = (uint16_t)e->words;
        info->writes = e->writes;
        info->cycles = e->cycles;
    }

    memset(e->buffer, 0, sizeof e->buffer);
    e->words = 0;
    e->writes = 0;
    e->cycles = 0;
    e->full = 0;
    e->shape = e->next_shape;
    advance(e);
    return 1;
}

uint64_t hsusb_encoder_debt(const hsusb_encoder_t *e)
{
    return e->debt;
}

uint64_t hsusb_encoder_held_cycles(const hsusb_encoder_t *e)
{
    return e->carry;
}

uint64_t hsusb_encoder_rejected(const hsusb_encoder_t *e)
{
    return e->rejected;
}

void hsusb_encoder_reset(hsusb_encoder_t *e)
{
    memset(e->buffer, 0, sizeof e->buffer);
    e->words = 0;
    e->writes = 0;
    e->cycles = 0;
    e->carry = 0;
    e->debt = 0;
    e->has_held_write = 0;
    e->full = 0;
    e->shape = e->next_shape;
}

/* ------------------------------------------------------------------------ */
/* Command blocks
 *
 * Measured (flipSID bring-up log, runs 5, 6, 8 and 10): the cursors read "one
 * package in the unit" after either, and pkg_count counts from 0 again. The
 * abort block takes the slot at circ_cursor and the play cursor goes onto
 * it; after the mode block on a cold unit the play cursor read 0x3E00, one
 * slot behind a circ_cursor that stayed at 0x2000.
 */

void hsusb_mode_block(uint8_t out[HSUSB_PACKAGE_SIZE])
{
    memset(out, 0, HSUSB_PACKAGE_SIZE);
    out[0] = 0xFF;
    out[1] = HSUSB_CMD_END;
    out[2] = 0x01;
    out[3] = 0x00;
}

void hsusb_abort_block(uint8_t out[HSUSB_PACKAGE_SIZE])
{
    memset(out, 0, HSUSB_PACKAGE_SIZE);
    out[0] = 0xFF;
    out[1] = HSUSB_CMD_END;
    out[2] = 0xFF;
    out[3] = 0xFF;
}

/* ------------------------------------------------------------------------ */
/* Status */

static uint16_t le16(const uint8_t *bytes, size_t at)
{
    return (uint16_t)(bytes[at] | (bytes[at + 1] << 8));
}

int hsusb_parse_status(const uint8_t *bytes, size_t size, hsusb_status_block_t *out)
{
    if (bytes == NULL || size != HSUSB_STATUS_SIZE) {
        return 0;
    }
    memcpy(out->raw, bytes, HSUSB_STATUS_SIZE);
    out->pkg_count = le16(bytes, HSUSB_STATUS_OFFSET_PKG_COUNT);
    out->play_cursor = le16(bytes, HSUSB_STATUS_OFFSET_PLAY_CURSOR);
    out->circ_cursor = le16(bytes, HSUSB_STATUS_OFFSET_CIRC_CURSOR);
    out->sys_mode = le16(bytes, HSUSB_STATUS_OFFSET_SYS_MODE);
    return 1;
}

/* Word 0x12 read 0x2000 and word 0x16 0x07D0 in every block so far; what
 * they mean isn't known. 0x20-0x3F fit, in every block of runs 3-10, the
 * first 32 bytes of the ring's first slot (0x2000): 0xFF on a cold unit and
 * after an abort, else the head of whatever landed in that slot last.
 * Inferred, not tested on purpose. */
uint16_t hsusb_status_word(const hsusb_status_block_t *s, size_t offset)
{
    return offset < HSUSB_STATUS_SIZE - 1 ? le16(s->raw, offset) : 0;
}

int hsusb_mode_needs_setting(uint16_t sys_mode)
{
    return (sys_mode & 0x0F) != 1;
}

/* The distance between the two cursors. An idle unit reads 1 (the play
 * cursor stays on the last slot it executed), a cold one 0, so 1 means "one
 * executing, or none": only time tells those apart. */
unsigned hsusb_packages_in_unit(uint16_t play_cursor, uint16_t circ_cursor)
{
    return (((unsigned)circ_cursor - (unsigned)play_cursor) & (HSUSB_RING_SIZE - 1u))
           / HSUSB_PACKAGE_SIZE;
}

/* An idle unit counts as holding one, so it takes 7. By the cursors only:
 * pkg_count is a 16-bit running count, and it reads HSUSB_PKG_COUNT_ABORTING
 * after 65,535 packages too (16 min 22 s of play without an abort). Refusing
 * then stopped the unit for good, since nothing more was sent to move the
 * count on (flipSID #423, seen on the unit). The driver's own abort is
 * waited out before anything else goes. */
int hsusb_may_take_packages(const hsusb_status_block_t *s, unsigned count)
{
    return hsusb_packages_in_unit(s->play_cursor, s->circ_cursor) + count
           <= HSUSB_MAX_PENDING_PACKAGES;
}

/* With the cursors equal it says the whole ring: right for a cold unit, but
 * 16 packages in the unit would read the same, like
 * hsusb_packages_in_unit()'s 0. That is why the fill rule stops at half the
 * ring. An idle unit reads one slot less than the whole ring, because the
 * play cursor rests on the last slot it executed. */
uint16_t hsusb_ring_free_bytes(uint16_t play_cursor, uint16_t circ_cursor)
{
    if (play_cursor < circ_cursor) {
        return (uint16_t)(play_cursor + HSUSB_RING_SIZE - circ_cursor);
    }
    if (play_cursor > circ_cursor) {
        return (uint16_t)(play_cursor - circ_cursor);
    }
    return HSUSB_RING_SIZE;
}
