/*
 * hsusb_adapter.c - Emulated cycles to the unit's clock.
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

#include "hsusb_adapter.h"

/* A voice's registers, from its base ($00, $07, $0E). */
#define VOICE_STRIDE    7
#define REG_FREQ_LO     0
#define REG_FREQ_HI     1

/* The ratio's numerator stays under 2^41 (2 MHz in millihertz times a
 * denominator up to 1,000), so a step of this many machine cycles can be
 * multiplied by it in 64 bits. Longer stretches go in pieces. */
#define MAX_STEP_CYCLES (1ULL << 22)

/* "No write yet": the first write of a timeline needn't wait for a gap. */
#define LONG_AGO        (1ULL << 62)

static uint64_t u64min(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

int hsusb_adapter_configure(hsusb_adapter_t *a, uint64_t clock_num, uint64_t clock_den,
                            uint64_t device_millihz, hsusb_pitch_t pitch)
{
    if (device_millihz < HSUSB_MIN_DEVICE_MILLIHZ || device_millihz > HSUSB_MAX_DEVICE_MILLIHZ
        || clock_num == 0 || clock_den == 0 || clock_den > 1000) {
        return 0;
    }
    memset(a, 0, sizeof *a);
    a->pitch = pitch;
    a->clock_num = clock_num;
    a->clock_den = clock_den;
    a->device_millihz = device_millihz;
    /* device Hz / machine Hz, with both in millihertz over the clock's own
     * denominator */
    a->ratio_num = device_millihz * clock_den;
    a->ratio_den = clock_num * 1000;
    hsusb_adapter_start(a, 0);
    return 1;
}

void hsusb_adapter_start(hsusb_adapter_t *a, uint64_t cycle)
{
    a->last_cycle = cycle;
    a->remainder = 0;
    a->ideal = 0;
    a->emitted = 0;
    a->since_write = LONG_AGO;
    a->behind = 0;
    a->worst_behind = 0;
    memset(a->tune_frequency, 0, sizeof a->tune_frequency);
    memset(a->chip_frequency, 0, sizeof a->chip_frequency);
}

void hsusb_adapter_rebase(hsusb_adapter_t *a, uint64_t cycle)
{
    a->last_cycle = cycle;
    a->remainder = 0;
    a->ideal = 0;
    a->emitted = 0;
    a->since_write = LONG_AGO;
}

uint16_t hsusb_adapter_scale_frequency(const hsusb_adapter_t *a, uint16_t fn)
{
    uint64_t scaled;

    if (a->pitch == HSUSB_PITCH_RAW) {
        return fn;
    }
    /* fn x machine Hz / device Hz, rounded to nearest: the inverse of the
     * delay ratio */
    scaled = (2 * (uint64_t)fn * a->ratio_den + a->ratio_num) / (2 * a->ratio_num);
    return (uint16_t)u64min(scaled, 0xFFFF);
}

uint64_t hsusb_adapter_device_cycles(const hsusb_adapter_t *a, uint64_t cycles)
{
    uint64_t result = 0;
    uint64_t remainder = 0;

    /* The remainder carries from step to step, as in advance_to(): flooring
     * each step on its own would lose up to a cycle a step. */
    while (cycles != 0) {
        uint64_t step = u64min(cycles, MAX_STEP_CYCLES);
        uint64_t scaled = step * a->ratio_num + remainder;
        result += scaled / a->ratio_den;
        remainder = scaled % a->ratio_den;
        cycles -= step;
    }
    return result;
}

static void advance_to(hsusb_adapter_t *a, uint64_t cycle)
{
    uint64_t delta;

    if (cycle < a->last_cycle) {
        a->behind++;
        if (a->last_cycle - cycle > a->worst_behind) {
            a->worst_behind = a->last_cycle - cycle;
        }
        return;
    }
    delta = cycle - a->last_cycle;
    a->last_cycle = cycle;
    while (delta != 0) {
        uint64_t step = u64min(delta, MAX_STEP_CYCLES);
        uint64_t scaled = step * a->ratio_num + a->remainder;
        a->ideal += scaled / a->ratio_den;
        a->remainder = scaled % a->ratio_den;
        delta -= step;
    }
}

/* The next write, at the ideal time reached: after whatever is missing up
 * to there, and never closer than the gap to the write before. What the gap
 * adds leaves emitted ahead of ideal, and the delays that follow come out
 * that much shorter: the repayment. */
static hsusb_op_t emit(hsusb_adapter_t *a, unsigned socket, unsigned reg, unsigned value)
{
    uint64_t delay = a->ideal > a->emitted ? a->ideal - a->emitted : 0;

    if (a->since_write < HSUSB_MIN_WRITE_GAP
        && delay < HSUSB_MIN_WRITE_GAP - a->since_write) {
        delay = HSUSB_MIN_WRITE_GAP - a->since_write;
    }
    /* A HardSID takes a delay under the gap for the gap: the encoder would
     * round it up and keep a debt of its own. Rounded here, there is one
     * account. */
    if (delay != 0 && delay < HSUSB_MIN_WRITE_GAP) {
        delay = HSUSB_MIN_WRITE_GAP;
    }
    /* An op holds 32 bits; what is cut off is still missing, so the next op
     * gets it. */
    delay = u64min(delay, 0xFFFFFFFFULL);
    a->emitted += delay;
    a->since_write = 0;
    return hsusb_write_op((uint32_t)delay, socket, reg, value);
}

size_t hsusb_adapter_write(hsusb_adapter_t *a, uint64_t cycle, unsigned chip, unsigned socket,
                           unsigned reg, unsigned value,
                           hsusb_op_t out[HSUSB_MAX_OPS_PER_WRITE])
{
    unsigned voice;
    unsigned voice_reg;
    uint16_t *tune;
    uint16_t *held;
    uint16_t scaled;
    unsigned high;
    unsigned low;
    unsigned base;
    int send_high;
    int send_low;
    size_t count = 0;

    if (chip >= HSUSB_MAX_CHIPS || reg > HSUSB_LAST_REGISTER) {
        return 0;
    }
    advance_to(a, cycle);

    voice = reg / VOICE_STRIDE;
    voice_reg = reg % VOICE_STRIDE;
    if (voice >= HSUSB_VOICES_PER_CHIP
        || (voice_reg != REG_FREQ_LO && voice_reg != REG_FREQ_HI)
        || a->pitch == HSUSB_PITCH_RAW) {
        out[0] = emit(a, socket, reg, value & 0xFF);
        return 1;
    }

    tune = &a->tune_frequency[chip][voice];
    held = &a->chip_frequency[chip][voice];
    if (voice_reg == REG_FREQ_LO) {
        *tune = (uint16_t)((*tune & 0xFF00) | (value & 0xFF));
    } else {
        *tune = (uint16_t)((*tune & 0x00FF) | ((value & 0xFF) << 8));
    }
    scaled = hsusb_adapter_scale_frequency(a, *tune);
    high = (unsigned)(scaled >> 8);
    low = (unsigned)(scaled & 0xFF);
    base = voice * VOICE_STRIDE;
    /* The register written always goes out, so the chip gets a write where
     * the program made one; the other byte only when scaling changed it.
     * High first, the write gap apart; the pitch between the two is wrong
     * for that long. */
    send_high = voice_reg == REG_FREQ_HI || high != (unsigned)(*held >> 8);
    send_low = voice_reg == REG_FREQ_LO || low != (unsigned)(*held & 0xFF);
    *held = scaled;
    if (send_high) {
        out[count++] = emit(a, socket, base + REG_FREQ_HI, high);
    }
    if (send_low) {
        out[count++] = emit(a, socket, base + REG_FREQ_LO, low);
    }
    return count;
}

int hsusb_adapter_fill(hsusb_adapter_t *a, uint64_t cycle, hsusb_op_t *out)
{
    uint64_t delay;

    advance_to(a, cycle);
    if (a->ideal < a->emitted + HSUSB_MIN_WRITE_GAP) {
        return 0;
    }
    delay = u64min(a->ideal - a->emitted, 0xFFFFFFFFULL);
    a->emitted += delay;
    a->since_write = u64min(a->since_write + delay, LONG_AGO);
    *out = hsusb_delay_op((uint32_t)delay);
    return 1;
}

uint64_t hsusb_adapter_ideal(const hsusb_adapter_t *a)
{
    return a->ideal;
}

uint64_t hsusb_adapter_emitted(const hsusb_adapter_t *a)
{
    return a->emitted;
}

uint64_t hsusb_adapter_debt(const hsusb_adapter_t *a)
{
    return a->emitted > a->ideal ? a->emitted - a->ideal : 0;
}
