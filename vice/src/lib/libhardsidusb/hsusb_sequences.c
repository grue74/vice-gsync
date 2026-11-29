/*
 * hsusb_sequences.c - Silence, reset and test tone sequences.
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

/** \file   hsusb_sequences.c
 * \brief   Op sequences that silence, reset or test a socket's chip
 *
 * Plain register lists of our own, derived from how the chip works and not
 * taken from another player. Ported from flipSID's
 * src/core/sidout/sequences.cpp.
 */

#include <string.h>

#include "hsusb_sequences.h"

#define VOICE_COUNT             3
/* A voice's registers, from its base ($00, $07, $0E). */
#define VOICE_STRIDE            7
#define REG_FREQ_LO             0
#define REG_FREQ_HI             1
#define REG_PULSE_LO            2
#define REG_PULSE_HI            3
#define REG_CONTROL             4
#define REG_ATTACK_DECAY        5
#define REG_SUSTAIN_RELEASE     6
#define REG_FILTER_CUTOFF_LO    0x15
#define REG_FILTER_CUTOFF_HI    0x16
#define REG_FILTER_CONTROL      0x17
#define REG_VOLUME              0x18

#define GATE_BIT                0x01
#define TEST_BIT                0x08

static unsigned voice_reg(unsigned voice, unsigned reg)
{
    return voice * VOICE_STRIDE + reg;
}

/* The sockets to act on: in the caller's order, without bad or repeated
 * ones, so a sequence can't outgrow hsusb_sequence_t or reach the wire as
 * another command. */
typedef struct socket_list_s {
    const hsusb_socket_state_t *items[HSUSB_MAX_SOCKETS];
    size_t size;
} socket_list_t;

static void valid_sockets(const hsusb_socket_state_t *sockets, size_t count, int only_sounding,
                          socket_list_t *list)
{
    unsigned seen = 0;
    size_t i;

    list->size = 0;
    if (sockets == NULL) {
        return;
    }
    for (i = 0; i < count; i++) {
        const hsusb_socket_state_t *state = &sockets[i];
        if (state->socket >= HSUSB_MAX_SOCKETS || (seen & (1u << state->socket)) != 0) {
            continue;
        }
        seen |= 1u << state->socket;
        if (only_sounding && state->silent) {
            continue;
        }
        list->items[list->size++] = state;
    }
}

/* Appends writes the write gap apart, or a longer wait where asked. */
typedef struct writer_s {
    hsusb_sequence_t *sequence;
    uint32_t next_delay;
} writer_t;

static void writer_init(writer_t *w, hsusb_sequence_t *sequence)
{
    memset(sequence, 0, sizeof *sequence);
    w->sequence = sequence;
    w->next_delay = HSUSB_SEQUENCE_WRITE_GAP;
}

static void write_reg(writer_t *w, unsigned socket, unsigned reg, unsigned value)
{
    hsusb_sequence_t *s = w->sequence;

    s->ops[s->size++] = hsusb_write_op(w->next_delay, socket, reg, value);
    w->next_delay = HSUSB_SEQUENCE_WRITE_GAP;
}

/* The next write waits this long instead of the usual gap. */
static void wait_before_next(writer_t *w, uint32_t cycles)
{
    w->next_delay = cycles;
}

static void append_silence(writer_t *out, const socket_list_t *sockets, int zero_volume)
{
    size_t i;
    unsigned voice;

    if (sockets->size == 0) {
        return;
    }
    /* Rates first, so the release that the gate write starts is the fastest
     * one. */
    for (i = 0; i < sockets->size; i++) {
        const hsusb_socket_state_t *state = sockets->items[i];
        for (voice = 0; voice < VOICE_COUNT; voice++) {
            write_reg(out, state->socket, voice_reg(voice, REG_ATTACK_DECAY), 0);
            write_reg(out, state->socket, voice_reg(voice, REG_SUSTAIN_RELEASE), 0);
            write_reg(out, state->socket, voice_reg(voice, REG_CONTROL),
                      (unsigned)(state->control[voice] & ~GATE_BIT) & 0xFF);
        }
    }
    /* One wait for all sockets, counted from the last gate write: every voice
     * then gets the settle time or a little more. */
    wait_before_next(out, HSUSB_SILENCE_SETTLE_CYCLES);
    for (i = 0; i < sockets->size; i++) {
        const hsusb_socket_state_t *state = sockets->items[i];
        for (voice = 0; voice < VOICE_COUNT; voice++) {
            write_reg(out, state->socket, voice_reg(voice, REG_FREQ_LO), 0);
            write_reg(out, state->socket, voice_reg(voice, REG_FREQ_HI), 0);
            write_reg(out, state->socket, voice_reg(voice, REG_CONTROL), 0);
        }
        /* Last, with the envelopes at 0, so the step is the only thing
         * heard. */
        if (zero_volume) {
            write_reg(out, state->socket, REG_VOLUME, 0);
        }
    }
}

static void append_reset(writer_t *out, const socket_list_t *sockets, int zero_volume)
{
    size_t i;
    unsigned voice;

    for (i = 0; i < sockets->size; i++) {
        unsigned socket = sockets->items[i]->socket;
        for (voice = 0; voice < VOICE_COUNT; voice++) {
            write_reg(out, socket, voice_reg(voice, REG_CONTROL), TEST_BIT);
        }
        /* These nine writes are also what holds the test bit: no wait of its
         * own. */
        for (voice = 0; voice < VOICE_COUNT; voice++) {
            write_reg(out, socket, voice_reg(voice, REG_PULSE_LO), 0);
            write_reg(out, socket, voice_reg(voice, REG_PULSE_HI), 0);
        }
        write_reg(out, socket, REG_FILTER_CUTOFF_LO, 0);
        write_reg(out, socket, REG_FILTER_CUTOFF_HI, 0);
        write_reg(out, socket, REG_FILTER_CONTROL, 0);
        if (zero_volume) {
            write_reg(out, socket, REG_VOLUME, 0);
        }
        for (voice = 0; voice < VOICE_COUNT; voice++) {
            write_reg(out, socket, voice_reg(voice, REG_CONTROL), 0);
        }
    }
}

/* Silent means the image is in the state the silence leaves. (That says
 * nothing about a release still running: the caller knows when it queued
 * the silence.) */
hsusb_socket_state_t hsusb_socket_state_from_image(unsigned socket,
                                                   const uint8_t image[HSUSB_SID_REGISTERS])
{
    static const uint8_t sounding_regs[] = {
        REG_FREQ_LO, REG_FREQ_HI, REG_CONTROL, REG_ATTACK_DECAY, REG_SUSTAIN_RELEASE
    };
    hsusb_socket_state_t state;
    unsigned voice;
    size_t i;

    memset(&state, 0, sizeof state);
    state.socket = (uint8_t)(socket > 0xFF ? 0xFF : socket);
    state.silent = 1;
    for (voice = 0; voice < VOICE_COUNT; voice++) {
        state.control[voice] = image[voice_reg(voice, REG_CONTROL)];
        for (i = 0; i < sizeof sounding_regs; i++) {
            if (image[voice_reg(voice, sounding_regs[i])] != 0) {
                state.silent = 0;
            }
        }
    }
    return state;
}

void hsusb_silence_sequence(const hsusb_socket_state_t *sockets, size_t count,
                            int zero_volume, hsusb_sequence_t *out)
{
    writer_t w;
    socket_list_t list;

    writer_init(&w, out);
    valid_sockets(sockets, count, 0, &list);
    append_silence(&w, &list, zero_volume);
}

void hsusb_reset_sequence(const hsusb_socket_state_t *sockets, size_t count,
                          int zero_volume, hsusb_sequence_t *out)
{
    writer_t w;
    socket_list_t list;

    writer_init(&w, out);
    /* The reset writes $18 itself, so the silence in front of it never
     * does. */
    valid_sockets(sockets, count, 1, &list);
    append_silence(&w, &list, 0);
    valid_sockets(sockets, count, 0, &list);
    append_reset(&w, &list, zero_volume);
}

/* Volume 15 with the filter off, voice 1's frequency, the fastest attack
 * with sustain 15, and the gate last, so the level stays the same until the
 * silence. Eight writes, 8 cycles apart. */
void hsusb_test_tone_sequence(unsigned socket, hsusb_sequence_t *out)
{
    writer_t w;

    writer_init(&w, out);
    if (socket >= HSUSB_MAX_SOCKETS) {
        return;
    }
    write_reg(&w, socket, REG_VOLUME, 0x0F);
    write_reg(&w, socket, voice_reg(0, REG_FREQ_LO), HSUSB_TEST_TONE_FREQUENCY & 0xFF);
    write_reg(&w, socket, voice_reg(0, REG_FREQ_HI), HSUSB_TEST_TONE_FREQUENCY >> 8);
    write_reg(&w, socket, voice_reg(0, REG_PULSE_LO), 0x00);
    write_reg(&w, socket, voice_reg(0, REG_PULSE_HI), 0x08);
    write_reg(&w, socket, voice_reg(0, REG_ATTACK_DECAY), 0x00);
    write_reg(&w, socket, voice_reg(0, REG_SUSTAIN_RELEASE), 0xF0);
    write_reg(&w, socket, voice_reg(0, REG_CONTROL), HSUSB_TEST_TONE_CONTROL);
}

uint64_t hsusb_sequence_cycles(const hsusb_sequence_t *seq)
{
    return hsusb_ops_total_delay(seq->ops, seq->size);
}
