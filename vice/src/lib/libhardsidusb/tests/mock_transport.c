/*
 * mock_transport.c - A simulated HardSID 4U behind the transport seam, for the tests.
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

/** \file   mock_transport.c
 * \brief   A simulated HardSID unit on a fake clock (see mock_transport.h)
 *
 * The unit runs lazily: run_to() executes words up to a time, and every
 * transfer and every reader calls it with the fake clock's now first. A
 * package that lands therefore always finds the unit as it is by then: what
 * has ended has, and an idle unit starts the package at once.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mock_transport.h"

#define PS_PER_US       1000000LL
#define SCRIPT_MAX      32
#define SMALL_SCRIPT    8
#define NEVER           INT64_MAX

typedef struct scripted_s {
    hsusb_usb_result_t result;
    size_t bytes;
} scripted_t;

struct mock_unit_s {
    /* Must come first: the device sees a hsusb_transport_t. */
    hsusb_transport_t base;

    /* The fake clock */
    int64_t now_us;
    uint64_t sleeps;
    int64_t slept_us;

    /* Settings */
    int64_t cycle_ps;
    int64_t out_time_us;
    int64_t in_time_us;
    int timeouts_take_time;
    int64_t abort_delay_us;
    int64_t mode_delay_us;
    hsusb_model_t model;

    /* USB */
    int plugged;
    int open;
    int claimed;
    int configuration;
    hsusb_usb_result_t open_refusal;
    char raw_owner[HSUSB_OWNER_SIZE];
    scripted_t out_script[SCRIPT_MAX];
    size_t out_script_count;
    scripted_t in_script[SCRIPT_MAX];
    size_t in_script_count;
    hsusb_usb_result_t claim_script[SMALL_SCRIPT];
    size_t claim_script_count;
    hsusb_usb_result_t config_script[SMALL_SCRIPT];
    size_t config_script_count;
    mock_status_hook_t status_hook;
    void *status_hook_context;

    /* Bytes of a package still arriving (a partial send) */
    uint8_t incoming[HSUSB_PACKAGE_SIZE];
    size_t incoming_size;

    /* The unit */
    uint8_t ring[HSUSB_RING_PACKAGES][HSUSB_PACKAGE_SIZE];
    uint16_t play;
    uint16_t circ;
    uint16_t pkg_count;
    uint16_t sys_mode;
    unsigned live;
    size_t word;            /* the next word of the package at play */
    int64_t word_ps;        /* when it starts */
    uint64_t executed;      /* cycles of the words done */
    int64_t last_write_ps;
    int has_written;
    int64_t last_end_ps;
    int64_t abort_done_ps;  /* NEVER: no abort under way */
    int64_t mode_done_ps;   /* NEVER: no mode block under way */
    int frozen;
    int hold_mode;
    int hold_abort;
    unsigned relay_socket;  /* UPlay */

    /* Logs */
    mock_event_t *events;
    size_t event_count;
    size_t event_capacity;
    mock_package_t *packages;
    size_t package_count;
    size_t package_capacity;
    mock_counters_t counters;
};

static mock_unit_t *unit_of(hsusb_transport_t *t)
{
    return (mock_unit_t *)(void *)t;
}

static int64_t now_ps(const mock_unit_t *mu)
{
    return mu->now_us * PS_PER_US;
}

static uint16_t slot_after(uint16_t cursor, unsigned slots)
{
    return (uint16_t)(HSUSB_RING_BASE
                      + ((unsigned)(cursor - HSUSB_RING_BASE) + slots * HSUSB_PACKAGE_SIZE)
                      % HSUSB_RING_SIZE);
}

static size_t slot_index(uint16_t cursor)
{
    return (size_t)((cursor - HSUSB_RING_BASE) / HSUSB_PACKAGE_SIZE) % HSUSB_RING_PACKAGES;
}

static unsigned in_unit(const mock_unit_t *mu)
{
    return hsusb_packages_in_unit(mu->play, mu->circ);
}

static void *grow(void *array, size_t *capacity, size_t size)
{
    size_t wanted = *capacity == 0 ? 256 : *capacity * 2;
    void *bigger = realloc(array, wanted * size);

    if (bigger == NULL) {
        fprintf(stderr, "mock_transport: out of memory\n");
        abort();
    }
    *capacity = wanted;
    return bigger;
}

/* ------------------------------------------------------------------------ */
/* Execution */

static void log_event(mock_unit_t *mu, mock_event_kind_t kind, unsigned socket, unsigned reg,
                      unsigned value)
{
    mock_event_t *e;

    if (mu->event_count == mu->event_capacity) {
        mu->events = grow(mu->events, &mu->event_capacity, sizeof *mu->events);
    }
    e = &mu->events[mu->event_count++];
    e->time_ps = mu->word_ps;
    e->time_us = mu->word_ps / PS_PER_US;
    e->cycle = mu->executed;
    e->socket = (uint8_t)socket;
    e->reg = (uint8_t)reg;
    e->value = (uint8_t)value;
    e->kind = (uint8_t)kind;
}

/* A word that is neither a delay nor the end. */
static void execute_word(mock_unit_t *mu, uint8_t data, uint8_t command)
{
    unsigned socket;
    unsigned reg;

    if (mu->model == HSUSB_MODEL_4U) {
        if (command >= 0x80) {
            /* No such word on a 4U (control words are the UPlay's and the
             * Uno's): the encoder must never make one. */
            mu->counters.protocol_errors++;
            log_event(mu, MOCK_EVENT_CONTROL, 0, command, data);
            return;
        }
        socket = command >> 5;
        reg = command & 0x1Fu;
    } else {
        if (command == HSUSB_CMD_POWER || command == HSUSB_CMD_RELAY_SID1
            || command == HSUSB_CMD_RELAY_SID2) {
            if (command == HSUSB_CMD_RELAY_SID1) {
                mu->relay_socket = 0;
            } else if (command == HSUSB_CMD_RELAY_SID2) {
                mu->relay_socket = 1;
            }
            log_event(mu, MOCK_EVENT_CONTROL, 0, command, data);
            return;
        }
        if ((command & 0xE0) != 0x80) {
            mu->counters.protocol_errors++;
            log_event(mu, MOCK_EVENT_CONTROL, 0, command, data);
            return;
        }
        socket = mu->model == HSUSB_MODEL_UPLAY ? mu->relay_socket : 0;
        reg = command & 0x1Fu;
    }
    if (reg > HSUSB_LAST_REGISTER) {
        mu->counters.protocol_errors++;
    }
    if (mu->has_written && mu->word_ps - mu->last_write_ps < HSUSB_MIN_WRITE_DELAY * mu->cycle_ps) {
        mu->counters.writes_under_floor++;
    }
    mu->has_written = 1;
    mu->last_write_ps = mu->word_ps;
    mu->counters.writes_executed++;
    log_event(mu, MOCK_EVENT_WRITE, socket, reg, data);
}

/* The package at play has ended at word_ps. */
static void finish_package(mock_unit_t *mu)
{
    mu->live--;
    mu->word = 0;
    if (mu->live != 0) {
        mu->play = slot_after(mu->play, 1);
    } else {
        mu->counters.idle_periods++;
        mu->last_end_ps = mu->word_ps;
    }
}

static void run_to(mock_unit_t *mu, int64_t to_ps)
{
    if (mu->abort_done_ps != NEVER && to_ps >= mu->abort_done_ps) {
        /* The block takes the slot at circ; play goes onto it (run 10). The
         * status dumps show 0xFF in the first slot's head afterwards. */
        memset(mu->ring, 0xFF, sizeof mu->ring);
        mu->play = mu->circ;
        mu->circ = slot_after(mu->circ, 1);
        mu->pkg_count = 0;
        mu->abort_done_ps = NEVER;
    }
    if (mu->mode_done_ps != NEVER && to_ps >= mu->mode_done_ps) {
        mu->sys_mode = HSUSB_SYS_MODE_READY;
        mu->mode_done_ps = NEVER;
    }
    if (mu->frozen) {
        return;
    }
    while (mu->live != 0) {
        const uint8_t *slot = mu->ring[slot_index(mu->play)];
        uint8_t data;
        uint8_t command;

        if (mu->word >= HSUSB_WORDS_PER_PACKAGE) {
            finish_package(mu);
            continue;
        }
        data = slot[2 * mu->word];
        command = slot[2 * mu->word + 1];
        if (command == HSUSB_CMD_END) {
            /* FF FF ends a package; any other FF word is no word we know. */
            if (data != 0xFF) {
                mu->counters.protocol_errors++;
            }
            finish_package(mu);
            continue;
        }
        if (command == HSUSB_CMD_DELAY_LOW || command == HSUSB_CMD_DELAY_HIGH) {
            uint64_t cycles = command == HSUSB_CMD_DELAY_LOW ? data : (uint64_t)data << 8;
            int64_t end = mu->word_ps + (int64_t)cycles * mu->cycle_ps;
            if (end > to_ps) {
                return;
            }
            mu->word_ps = end;
            mu->executed += cycles;
            mu->word++;
            continue;
        }
        if (mu->word_ps > to_ps) {
            return;
        }
        execute_word(mu, data, command);
        mu->word++;
    }
}

static void run_now(mock_unit_t *mu)
{
    run_to(mu, now_ps(mu));
}

static uint64_t package_cycles(const uint8_t *bytes)
{
    uint64_t cycles = 0;
    size_t i;

    for (i = 0; i < HSUSB_WORDS_PER_PACKAGE; i++) {
        uint8_t data = bytes[2 * i];
        uint8_t command = bytes[2 * i + 1];
        if (command == HSUSB_CMD_END) {
            break;
        }
        if (command == HSUSB_CMD_DELAY_LOW) {
            cycles += data;
        } else if (command == HSUSB_CMD_DELAY_HIGH) {
            cycles += (uint64_t)data << 8;
        }
    }
    return cycles;
}

static void log_package(mock_unit_t *mu, const uint8_t *bytes, mock_package_kind_t kind)
{
    mock_package_t *p;

    if (mu->package_count == mu->package_capacity) {
        mu->packages = grow(mu->packages, &mu->package_capacity, sizeof *mu->packages);
    }
    p = &mu->packages[mu->package_count++];
    p->time_us = mu->now_us;
    p->kind = (uint8_t)kind;
    p->cycles = kind == MOCK_PACKAGE_DATA ? package_cycles(bytes) : 0;
    p->in_unit = in_unit(mu);
    memcpy(p->bytes, bytes, HSUSB_PACKAGE_SIZE);
}

/* Cycles of the delay word under way that have run by now. */
static uint64_t partial_cycles(const mock_unit_t *mu)
{
    const uint8_t *slot;
    uint8_t data;
    uint8_t command;
    uint64_t cycles;
    uint64_t into;

    if (mu->live == 0 || mu->frozen || mu->word >= HSUSB_WORDS_PER_PACKAGE
        || now_ps(mu) <= mu->word_ps) {
        return 0;
    }
    slot = mu->ring[slot_index(mu->play)];
    data = slot[2 * mu->word];
    command = slot[2 * mu->word + 1];
    if (command != HSUSB_CMD_DELAY_LOW && command != HSUSB_CMD_DELAY_HIGH) {
        return 0;
    }
    cycles = command == HSUSB_CMD_DELAY_LOW ? data : (uint64_t)data << 8;
    into = (uint64_t)((now_ps(mu) - mu->word_ps) / mu->cycle_ps);
    return into < cycles ? into : cycles;
}

/* Drops what is queued (an abort, a mode block): what ran of the delay
 * under way has run. */
static void drop_queue(mock_unit_t *mu)
{
    mu->executed += partial_cycles(mu);
    mu->counters.dropped_by_abort += mu->live;
    mu->live = 0;
    mu->word = 0;
}

/* A whole package has landed, now. */
static void receive(mock_unit_t *mu, const uint8_t *bytes)
{
    run_now(mu);
    if (bytes[0] == 0xFF && bytes[1] == HSUSB_CMD_END) {
        if (mu->abort_done_ps != NEVER) {
            mu->counters.protocol_errors++;
        }
        if (bytes[2] == 0xFF && bytes[3] == 0xFF) {
            mu->counters.aborts++;
            drop_queue(mu);
            mu->pkg_count = HSUSB_PKG_COUNT_ABORTING;
            mu->abort_done_ps = mu->hold_abort ? NEVER - 1
                                               : now_ps(mu) + mu->abort_delay_us * PS_PER_US;
            log_package(mu, bytes, MOCK_PACKAGE_ABORT);
            return;
        }
        if (bytes[2] == 0x01 && bytes[3] == 0x00) {
            /* The vendor never sends it into a queue that isn't empty, and
             * what a unit makes of that is unknown. */
            if (mu->live != 0) {
                mu->counters.protocol_errors++;
            }
            mu->counters.mode_blocks++;
            drop_queue(mu);
            /* On a cold unit: the block's bytes at circ, play one slot
             * behind it, circ where it was (run 5). */
            memcpy(mu->ring[slot_index(mu->circ)], bytes, HSUSB_PACKAGE_SIZE);
            mu->play = slot_after(mu->circ, HSUSB_RING_PACKAGES - 1);
            mu->pkg_count = 0;
            mu->mode_done_ps = mu->hold_mode ? NEVER - 1
                                             : now_ps(mu) + mu->mode_delay_us * PS_PER_US;
            log_package(mu, bytes, MOCK_PACKAGE_MODE);
            return;
        }
        mu->counters.protocol_errors++;
        log_package(mu, bytes, MOCK_PACKAGE_UNKNOWN_COMMAND);
        return;
    }
    if (mu->abort_done_ps != NEVER) {
        /* The driver waits the abort out before anything else goes. */
        mu->counters.protocol_errors++;
        log_package(mu, bytes, MOCK_PACKAGE_DROPPED);
        return;
    }
    if (mu->live >= HSUSB_RING_PACKAGES) {
        /* It would land on the slot executing. */
        mu->counters.ring_overflows++;
        log_package(mu, bytes, MOCK_PACKAGE_DROPPED);
        return;
    }
    if (mu->sys_mode != HSUSB_SYS_MODE_READY) {
        mu->counters.packages_before_mode++;
    }
    memcpy(mu->ring[slot_index(mu->circ)], bytes, HSUSB_PACKAGE_SIZE);
    if (mu->live == 0) {
        /* An idle unit starts it at once. */
        mu->play = mu->circ;
        mu->word = 0;
        mu->word_ps = now_ps(mu);
    }
    mu->circ = slot_after(mu->circ, 1);
    mu->pkg_count++;
    mu->live++;
    mu->counters.packages_received++;
    if (in_unit(mu) > mu->counters.most_in_unit) {
        mu->counters.most_in_unit = in_unit(mu);
    }
    if (mu->live > mu->counters.most_live) {
        mu->counters.most_live = mu->live;
    }
    log_package(mu, bytes, MOCK_PACKAGE_DATA);
    /* A package without delay ends at once. */
    run_now(mu);
}

static void put16(uint8_t *bytes, size_t at, uint16_t value)
{
    bytes[at] = (uint8_t)(value & 0xFF);
    bytes[at + 1] = (uint8_t)(value >> 8);
}

void mock_unit_status_bytes(mock_unit_t *mu, uint8_t out[HSUSB_STATUS_SIZE])
{
    run_now(mu);
    memset(out, 0, HSUSB_STATUS_SIZE);
    put16(out, 0x12, 0x2000);
    put16(out, 0x16, 0x07D0);
    put16(out, HSUSB_STATUS_OFFSET_PKG_COUNT, mu->pkg_count);
    put16(out, HSUSB_STATUS_OFFSET_PLAY_CURSOR, mu->play);
    put16(out, HSUSB_STATUS_OFFSET_CIRC_CURSOR, mu->circ);
    put16(out, HSUSB_STATUS_OFFSET_SYS_MODE, mu->sys_mode);
    memcpy(out + 0x20, mu->ring[0], 32);
}

/* ------------------------------------------------------------------------ */
/* The fake clock */

static void clock_move(mock_unit_t *mu, int64_t us)
{
    if (us > 0) {
        mu->now_us += us;
    }
    run_now(mu);
}

static int64_t clock_now(void *context)
{
    return ((mock_unit_t *)context)->now_us;
}

static void clock_sleep(void *context, int64_t us)
{
    mock_unit_t *mu = context;

    mu->sleeps++;
    if (us > 0) {
        mu->slept_us += us;
    }
    clock_move(mu, us);
}

hsusb_clock_t mock_unit_clock(mock_unit_t *mu)
{
    hsusb_clock_t clock;

    clock.now_us = clock_now;
    clock.sleep_us = clock_sleep;
    clock.context = mu;
    return clock;
}

int64_t mock_unit_now_us(const mock_unit_t *mu)
{
    return mu->now_us;
}

void mock_unit_advance_us(mock_unit_t *mu, int64_t us)
{
    clock_move(mu, us);
}

uint64_t mock_unit_sleeps(const mock_unit_t *mu)
{
    return mu->sleeps;
}

int64_t mock_unit_slept_us(const mock_unit_t *mu)
{
    return mu->slept_us;
}

/* ------------------------------------------------------------------------ */
/* The transport */

static int take_scripted(scripted_t *script, size_t *count, scripted_t *out)
{
    if (*count == 0) {
        return 0;
    }
    *out = script[0];
    memmove(script, script + 1, (*count - 1) * sizeof *script);
    (*count)--;
    return 1;
}

static int take_result(hsusb_usb_result_t *script, size_t *count, hsusb_usb_result_t *out)
{
    if (*count == 0) {
        return 0;
    }
    *out = script[0];
    memmove(script, script + 1, (*count - 1) * sizeof *script);
    (*count)--;
    return 1;
}

static hsusb_usb_result_t t_open(hsusb_transport_t *t)
{
    mock_unit_t *mu = unit_of(t);

    mu->counters.opens++;
    if (!mu->plugged) {
        return HSUSB_USB_NOT_FOUND;
    }
    if (mu->open_refusal != HSUSB_USB_OK) {
        return mu->open_refusal;
    }
    mu->open = 1;
    return HSUSB_USB_OK;
}

static hsusb_usb_result_t t_get_configuration(hsusb_transport_t *t, int *value)
{
    mock_unit_t *mu = unit_of(t);

    if (!mu->plugged) {
        return HSUSB_USB_GONE;
    }
    if (!mu->open) {
        mu->counters.protocol_errors++;
        return HSUSB_USB_ERROR;
    }
    *value = mu->configuration;
    return HSUSB_USB_OK;
}

static hsusb_usb_result_t t_set_configuration(hsusb_transport_t *t, int value)
{
    mock_unit_t *mu = unit_of(t);
    hsusb_usb_result_t result = HSUSB_USB_OK;

    mu->counters.set_configurations++;
    if (!mu->plugged) {
        return HSUSB_USB_GONE;
    }
    if (!mu->open) {
        mu->counters.protocol_errors++;
        return HSUSB_USB_ERROR;
    }
    take_result(mu->config_script, &mu->config_script_count, &result);
    if (result == HSUSB_USB_OK) {
        mu->configuration = value;
    }
    return result;
}

static hsusb_usb_result_t t_claim(hsusb_transport_t *t, int interface_number)
{
    mock_unit_t *mu = unit_of(t);
    hsusb_usb_result_t result = HSUSB_USB_OK;

    mu->counters.claims++;
    if (!mu->plugged) {
        return HSUSB_USB_GONE;
    }
    if (!mu->open || interface_number != HSUSB_USB_INTERFACE
        || mu->configuration != HSUSB_USB_CONFIGURATION) {
        mu->counters.protocol_errors++;
        return HSUSB_USB_ERROR;
    }
    take_result(mu->claim_script, &mu->claim_script_count, &result);
    if (result == HSUSB_USB_OK) {
        mu->claimed = 1;
    }
    return result;
}

static hsusb_xfer_t xfer(hsusb_usb_result_t result, size_t transferred)
{
    hsusb_xfer_t x;

    x.result = result;
    x.transferred = transferred;
    return x;
}

static hsusb_xfer_t t_bulk_out(hsusb_transport_t *t, uint8_t endpoint, const uint8_t *data,
                               size_t size, unsigned timeout_ms)
{
    mock_unit_t *mu = unit_of(t);
    scripted_t outcome;
    size_t moved;
    size_t i;

    mu->counters.transfers_out++;
    if (!mu->plugged) {
        return xfer(HSUSB_USB_GONE, 0);
    }
    if (!mu->claimed || endpoint != HSUSB_ENDPOINT_OUT || timeout_ms != HSUSB_TRANSFER_TIMEOUT_MS
        || size == 0 || data == NULL) {
        mu->counters.protocol_errors++;
        if (!mu->claimed || size == 0 || data == NULL) {
            return xfer(HSUSB_USB_ERROR, 0);
        }
    }
    outcome.result = HSUSB_USB_OK;
    outcome.bytes = size;
    take_scripted(mu->out_script, &mu->out_script_count, &outcome);
    moved = outcome.bytes < size ? outcome.bytes : size;
    if (outcome.result == HSUSB_USB_TIMEOUT && mu->timeouts_take_time) {
        clock_move(mu, (int64_t)timeout_ms * 1000);
    } else {
        clock_move(mu, mu->out_time_us);
    }
    for (i = 0; i < moved; i++) {
        mu->incoming[mu->incoming_size++] = data[i];
        if (mu->incoming_size == HSUSB_PACKAGE_SIZE) {
            receive(mu, mu->incoming);
            mu->incoming_size = 0;
        }
    }
    mu->counters.bytes_out += moved;
    return xfer(outcome.result, moved);
}

static hsusb_xfer_t t_bulk_in(hsusb_transport_t *t, uint8_t endpoint, uint8_t *data,
                              size_t size, unsigned timeout_ms)
{
    mock_unit_t *mu = unit_of(t);
    uint8_t status[HSUSB_STATUS_SIZE];
    scripted_t outcome;
    size_t moved;

    mu->counters.transfers_in++;
    if (!mu->plugged) {
        return xfer(HSUSB_USB_GONE, 0);
    }
    if (!mu->claimed || endpoint != HSUSB_ENDPOINT_IN || size != HSUSB_STATUS_SIZE
        || timeout_ms != HSUSB_TRANSFER_TIMEOUT_MS || data == NULL) {
        mu->counters.protocol_errors++;
        if (!mu->claimed || data == NULL) {
            return xfer(HSUSB_USB_ERROR, 0);
        }
    }
    outcome.result = HSUSB_USB_OK;
    outcome.bytes = HSUSB_STATUS_SIZE;
    take_scripted(mu->in_script, &mu->in_script_count, &outcome);
    if (outcome.result == HSUSB_USB_TIMEOUT && mu->timeouts_take_time) {
        clock_move(mu, (int64_t)timeout_ms * 1000);
    } else {
        clock_move(mu, mu->in_time_us);
    }
    mock_unit_status_bytes(mu, status);
    if (mu->status_hook != NULL) {
        mu->status_hook(mu->status_hook_context, status);
    }
    moved = outcome.bytes < size ? outcome.bytes : size;
    if (moved > HSUSB_STATUS_SIZE) {
        moved = HSUSB_STATUS_SIZE;
    }
    memcpy(data, status, moved);
    return xfer(outcome.result, moved);
}

static void t_close(hsusb_transport_t *t)
{
    mock_unit_t *mu = unit_of(t);

    mu->counters.closes++;
    mu->open = 0;
    mu->claimed = 0;
    /* What was half sent stays in the unit's way: the next open aborts it.
     * Here it is simply forgotten. */
    mu->incoming_size = 0;
}

static void t_exclusive_owner(hsusb_transport_t *t, char *out, size_t size)
{
    hsusb_owner_text(unit_of(t)->raw_owner, out, size);
}

static void t_destroy(hsusb_transport_t *t)
{
    /* The mock owns itself: mock_unit_destroy(). */
    (void)t;
}

static const hsusb_transport_ops_t mock_ops = {
    t_open,
    t_get_configuration,
    t_set_configuration,
    t_claim,
    t_bulk_out,
    t_bulk_in,
    t_close,
    t_exclusive_owner,
    t_destroy
};

/* ------------------------------------------------------------------------ */
/* Making one */

static void make_cold(mock_unit_t *mu)
{
    memset(mu->ring, 0xFF, sizeof mu->ring);
    mu->play = HSUSB_RING_BASE;
    mu->circ = HSUSB_RING_BASE;
    mu->pkg_count = 0;
    mu->sys_mode = 0;
    mu->live = 0;
    mu->word = 0;
    mu->word_ps = now_ps(mu);
    mu->abort_done_ps = NEVER;
    mu->mode_done_ps = NEVER;
    mu->configuration = 0;
    mu->incoming_size = 0;
    mu->relay_socket = 0;
}

mock_unit_t *mock_unit_create(void)
{
    mock_unit_t *mu = calloc(1, sizeof *mu);

    if (mu == NULL) {
        return NULL;
    }
    mu->base.ops = &mock_ops;
    mu->base.info.vendor_id = HSUSB_VENDOR_ID;
    mu->base.info.product_id = HSUSB_PRODUCT_4U;
    mu->base.info.configurations = 1;
    mu->base.info.bus = 1;
    mu->base.info.ports[0] = 2;
    mu->base.info.port_count = 1;
    hsusb_device_info_make_location(&mu->base.info);
    mu->model = HSUSB_MODEL_4U;
    mu->now_us = MOCK_START_US;
    mu->cycle_ps = PS_PER_US;
    mu->abort_delay_us = MOCK_ABORT_DELAY_US;
    mu->mode_delay_us = MOCK_MODE_DELAY_US;
    mu->plugged = 1;
    mu->open_refusal = HSUSB_USB_OK;
    make_cold(mu);
    return mu;
}

void mock_unit_destroy(mock_unit_t *mu)
{
    if (mu == NULL) {
        return;
    }
    free(mu->events);
    free(mu->packages);
    free(mu);
}

hsusb_transport_t *mock_unit_transport(mock_unit_t *mu)
{
    return &mu->base;
}

void mock_unit_set_product(mock_unit_t *mu, uint16_t product_id)
{
    mu->base.info.product_id = product_id;
    mu->model = hsusb_model_of(product_id);
    if (mu->model == HSUSB_MODEL_NONE) {
        mu->model = HSUSB_MODEL_4U;
    }
}

/* ------------------------------------------------------------------------ */
/* Settings */

void mock_unit_set_cycle_ps(mock_unit_t *mu, int64_t ps)
{
    run_now(mu);
    mu->cycle_ps = ps > 0 ? ps : PS_PER_US;
}

void mock_unit_set_out_time_us(mock_unit_t *mu, int64_t us)
{
    mu->out_time_us = us;
}

void mock_unit_set_in_time_us(mock_unit_t *mu, int64_t us)
{
    mu->in_time_us = us;
}

void mock_unit_set_timeouts_take_time(mock_unit_t *mu, int on)
{
    mu->timeouts_take_time = on;
}

void mock_unit_set_abort_delay_us(mock_unit_t *mu, int64_t us)
{
    mu->abort_delay_us = us;
}

void mock_unit_set_mode_delay_us(mock_unit_t *mu, int64_t us)
{
    mu->mode_delay_us = us;
}

/* ------------------------------------------------------------------------ */
/* The unit's state */

void mock_unit_power_cycle(mock_unit_t *mu)
{
    make_cold(mu);
    mu->open = 0;
    mu->claimed = 0;
}

void mock_unit_make_idle(mock_unit_t *mu, uint16_t circ, uint16_t pkg_count)
{
    run_now(mu);
    mu->executed += partial_cycles(mu);
    mu->live = 0;
    mu->word = 0;
    mu->abort_done_ps = NEVER;
    mu->mode_done_ps = NEVER;
    mu->circ = slot_after(circ, 0);
    mu->play = slot_after(mu->circ, HSUSB_RING_PACKAGES - 1);
    mu->pkg_count = pkg_count;
    mu->sys_mode = HSUSB_SYS_MODE_READY;
    mu->configuration = HSUSB_USB_CONFIGURATION;
}

void mock_unit_inject(mock_unit_t *mu, const uint8_t package[HSUSB_PACKAGE_SIZE])
{
    receive(mu, package);
}

void mock_unit_set_configuration(mock_unit_t *mu, int value)
{
    mu->configuration = value;
}

int mock_unit_configuration(const mock_unit_t *mu)
{
    return mu->configuration;
}

unsigned mock_unit_live(mock_unit_t *mu)
{
    run_now(mu);
    return mu->live;
}

uint16_t mock_unit_play_cursor(mock_unit_t *mu)
{
    run_now(mu);
    return mu->play;
}

uint16_t mock_unit_circ_cursor(mock_unit_t *mu)
{
    run_now(mu);
    return mu->circ;
}

uint16_t mock_unit_pkg_count(mock_unit_t *mu)
{
    run_now(mu);
    return mu->pkg_count;
}

uint16_t mock_unit_sys_mode(mock_unit_t *mu)
{
    run_now(mu);
    return mu->sys_mode;
}

void mock_unit_set_pkg_count(mock_unit_t *mu, uint16_t pkg_count)
{
    run_now(mu);
    mu->pkg_count = pkg_count;
}

uint64_t mock_unit_executed_cycles(mock_unit_t *mu)
{
    run_now(mu);
    return mu->executed + partial_cycles(mu);
}

int64_t mock_unit_last_end_us(mock_unit_t *mu)
{
    int64_t end_ps;
    size_t i;
    unsigned n;

    run_now(mu);
    if (mu->live == 0) {
        return mu->last_end_ps / PS_PER_US;
    }
    /* What is left of the running package and the ones behind it. */
    end_ps = mu->word_ps;
    for (n = 0; n < mu->live; n++) {
        const uint8_t *slot = mu->ring[slot_index(slot_after(mu->play, n))];
        for (i = n == 0 ? mu->word : 0; i < HSUSB_WORDS_PER_PACKAGE; i++) {
            uint8_t data = slot[2 * i];
            uint8_t command = slot[2 * i + 1];
            if (command == HSUSB_CMD_END) {
                break;
            }
            if (command == HSUSB_CMD_DELAY_LOW) {
                end_ps += (int64_t)data * mu->cycle_ps;
            } else if (command == HSUSB_CMD_DELAY_HIGH) {
                end_ps += ((int64_t)data << 8) * mu->cycle_ps;
            }
        }
    }
    return end_ps / PS_PER_US;
}

int mock_unit_is_open(const mock_unit_t *mu)
{
    return mu->open;
}

int mock_unit_is_claimed(const mock_unit_t *mu)
{
    return mu->claimed;
}

/* ------------------------------------------------------------------------ */
/* Logs */

const mock_event_t *mock_unit_events(mock_unit_t *mu, size_t *count)
{
    run_now(mu);
    if (count != NULL) {
        *count = mu->event_count;
    }
    return mu->events;
}

void mock_unit_clear_events(mock_unit_t *mu)
{
    run_now(mu);
    mu->event_count = 0;
}

size_t mock_unit_count_writes(mock_unit_t *mu, int socket, int reg)
{
    size_t found = 0;
    size_t i;

    run_now(mu);
    for (i = 0; i < mu->event_count; i++) {
        const mock_event_t *e = &mu->events[i];
        if (e->kind == MOCK_EVENT_WRITE && (socket < 0 || e->socket == socket)
            && (reg < 0 || e->reg == reg)) {
            found++;
        }
    }
    return found;
}

const mock_package_t *mock_unit_packages(const mock_unit_t *mu, size_t *count)
{
    if (count != NULL) {
        *count = mu->package_count;
    }
    return mu->packages;
}

void mock_unit_clear_packages(mock_unit_t *mu)
{
    mu->package_count = 0;
}

const mock_counters_t *mock_unit_counters(mock_unit_t *mu)
{
    run_now(mu);
    return &mu->counters;
}

/* ------------------------------------------------------------------------ */
/* Faults */

void mock_unit_script_out(mock_unit_t *mu, hsusb_usb_result_t result, size_t max_bytes)
{
    if (mu->out_script_count < SCRIPT_MAX) {
        mu->out_script[mu->out_script_count].result = result;
        mu->out_script[mu->out_script_count].bytes = max_bytes;
        mu->out_script_count++;
    }
}

void mock_unit_script_in(mock_unit_t *mu, hsusb_usb_result_t result, size_t bytes)
{
    if (mu->in_script_count < SCRIPT_MAX) {
        mu->in_script[mu->in_script_count].result = result;
        mu->in_script[mu->in_script_count].bytes = bytes;
        mu->in_script_count++;
    }
}

void mock_unit_fail_next(mock_unit_t *mu, mock_direction_t direction,
                         hsusb_usb_result_t result, unsigned count)
{
    unsigned i;

    for (i = 0; i < count; i++) {
        if (direction & MOCK_OUT) {
            mock_unit_script_out(mu, result, 0);
        }
        if (direction & MOCK_IN) {
            mock_unit_script_in(mu, result, 0);
        }
    }
}

void mock_unit_unplug(mock_unit_t *mu)
{
    run_now(mu);
    mu->plugged = 0;
    mu->open = 0;
    mu->claimed = 0;
    mu->incoming_size = 0;
}

void mock_unit_replug(mock_unit_t *mu)
{
    mu->plugged = 1;
}

void mock_unit_refuse_open(mock_unit_t *mu, hsusb_usb_result_t result, const char *raw_owner)
{
    mu->open_refusal = result;
    snprintf(mu->raw_owner, sizeof mu->raw_owner, "%s", raw_owner != NULL ? raw_owner : "");
}

void mock_unit_script_claim(mock_unit_t *mu, hsusb_usb_result_t result)
{
    if (mu->claim_script_count < SMALL_SCRIPT) {
        mu->claim_script[mu->claim_script_count++] = result;
    }
}

void mock_unit_script_set_configuration(mock_unit_t *mu, hsusb_usb_result_t result)
{
    if (mu->config_script_count < SMALL_SCRIPT) {
        mu->config_script[mu->config_script_count++] = result;
    }
}

void mock_unit_freeze(mock_unit_t *mu, int on)
{
    run_now(mu);
    if (mu->frozen && !on && mu->live != 0 && mu->word_ps < now_ps(mu)) {
        /* Thawed: it goes on from now, not from when it stopped. */
        mu->word_ps = now_ps(mu);
    }
    mu->frozen = on;
}

void mock_unit_hold_mode(mock_unit_t *mu, int on)
{
    mu->hold_mode = on;
}

void mock_unit_hold_abort(mock_unit_t *mu, int on)
{
    mu->hold_abort = on;
}

void mock_unit_set_status_hook(mock_unit_t *mu, mock_status_hook_t hook, void *context)
{
    mu->status_hook = hook;
    mu->status_hook_context = context;
}
