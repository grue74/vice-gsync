/*
 * hsusb_sequences.h - Silence, reset and test tone sequences.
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

/** \file   hsusb_sequences.h
 * \brief   Op sequences that silence, reset or test a socket's chip
 *
 * Rules shared by all of them:
 * - writes are 8 device cycles apart, the first included;
 * - registers $19-$1F are never written;
 * - $18 (volume and filter mode) is left alone unless the caller asks: a
 *   volume step clicks on a 6581. It is zeroed only when a unit is opened
 *   and at the close;
 * - nothing is pitch-corrected: the only frequency written is 0, and the
 *   delays are device cycles as they stand.
 */

#ifndef HSUSB_SEQUENCES_H
#define HSUSB_SEQUENCES_H

#include <stddef.h>
#include <stdint.h>

#include "hsusb_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HSUSB_SEQUENCE_WRITE_GAP        8
/** The wait between the two halves of the silence. The envelope's rate
 *  counter has 15 bits, so after a rate change it can run up to 32,768
 *  cycles before it matches again (the ADSR delay bug); the fastest release
 *  then takes about 6,000 more. Rounded up. */
#define HSUSB_SILENCE_SETTLE_CYCLES     40000
#define HSUSB_SILENCE_WRITES_PER_SOCKET 18
#define HSUSB_RESET_WRITES_PER_SOCKET   15
#define HSUSB_MAX_SEQUENCE_OPS \
    (HSUSB_MAX_SOCKETS * (HSUSB_SILENCE_WRITES_PER_SOCKET + HSUSB_RESET_WRITES_PER_SOCKET + 1))

/** The control register a test tone leaves in voice 1: sawtooth, gate on */
#define HSUSB_TEST_TONE_CONTROL         0x21
/** A4 on a chip clocked at 1 MHz: 440 Hz x 2^24 / 1,000,000 */
#define HSUSB_TEST_TONE_FREQUENCY       7382

/** \brief  One socket to act on, with what its chip last got */
typedef struct hsusb_socket_state_s {
    uint8_t socket;     /**< 0-3 */
    /** $04, $0B and $12 as last written, so the silence clears the gate bit
     *  and nothing else. Zero when unknown: the voices then lose their
     *  waveform at once while the envelope still ramps down. */
    uint8_t control[3];
    /** The silence has run since the chip last sounded: the reset skips it */
    int silent;
} hsusb_socket_state_t;

/** \brief  A sequence by value, so making one never allocates */
typedef struct hsusb_sequence_s {
    hsusb_op_t ops[HSUSB_MAX_SEQUENCE_OPS];
    size_t size;
} hsusb_sequence_t;

/** \brief  The state of a socket from a 25-register image of its chip
 *
 * Silent means every voice has frequency, control, attack/decay and
 * sustain/release at 0 (the state the silence leaves).
 */
hsusb_socket_state_t hsusb_socket_state_from_image(unsigned socket,
                                                   const uint8_t image[HSUSB_SID_REGISTERS]);

/** \brief  Silence every socket given (repeated and invalid ones skipped)
 *
 * 18 writes a socket and one 40,000-cycle wait for all of them together
 * (40.6 ms on four sockets). Per voice: attack/decay and sustain/release to
 * 0, the fastest rates, then the control register with only its gate bit
 * cleared, so the envelope ramps down instead of clicking. After the wait:
 * frequency 0 and control 0, which stops a 6581 leaking the waveform at
 * envelope 0. With \a zero_volume, $18 = 0 at the end as well.
 */
void hsusb_silence_sequence(const hsusb_socket_state_t *sockets, size_t count,
                            int zero_volume, hsusb_sequence_t *out);

/** \brief  Reset every socket given
 *
 * The silence for the sockets that aren't \c silent, then 15 writes a
 * socket: per voice the test bit (it zeroes the oscillator), pulse width and
 * $15-$17 to 0, then control 0. Afterwards $00-$17 hold 0, and $18 too with
 * \a zero_volume. A noise register locked by a tune isn't restored (it would
 * take about 58,000 cycles on a 6581 and 9.8 s on an 8580).
 */
void hsusb_reset_sequence(const hsusb_socket_state_t *sockets, size_t count,
                          int zero_volume, hsusb_sequence_t *out);

/** \brief  The start of a socket's test tone
 *
 * Volume 15 with the filter off, voice 1 at A4, the fastest attack with
 * sustain 15, and the gate last. The caller lets it sound, then sends the
 * silence with HSUSB_TEST_TONE_CONTROL as voice 1's control.
 */
void hsusb_test_tone_sequence(unsigned socket, hsusb_sequence_t *out);

/** \brief  How long a sequence takes on the unit, in its cycles */
uint64_t hsusb_sequence_cycles(const hsusb_sequence_t *seq);

#ifdef __cplusplus
}
#endif

#endif
