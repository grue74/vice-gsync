/*
 * hsusb_device.c - A HardSID USB unit over a transport.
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

/** \file   hsusb_device.c
 * \brief   A HardSID 4U (or, untested, a UPlay or a Uno) over a transport:
 *          the open sequence, the status read, package submission under the
 *          fill rule, the partial-send rule, the abort and the mode block
 *
 * It decides nothing about timing: the scheduler hands it device ops and
 * asks where the unit is.
 *
 * Every call is bounded: a transfer by 250 ms, a poll loop by 500 ms. One
 * thread uses a device. Nothing in submit, flush or the status read
 * allocates.
 *
 * How the unit's status is read here was measured on a 4U (flipSID's
 * bring-up log, runs 3-11): the two cursors say what is in the unit,
 * pkg_count only that something was received since the last abort or mode
 * block.
 *
 * Ported from flipSID's src/hardsid/device.cpp.
 */

#include <stdlib.h>
#include <string.h>

#include "hsusb_device.h"
#include "hsusb_platform.h"
#include "hsusb_sequences.h"

#define POLL_TIMEOUT_US ((int64_t)HSUSB_POLL_TIMEOUT_MS * 1000)
#define MAX_TRANSFER_PACKAGES (HSUSB_VENDOR_TRANSFER_SIZE / HSUSB_PACKAGE_SIZE)

/** \brief  A package sent: what position and the reckoning go by */
typedef struct sent_package_s {
    uint64_t cycles;
    int64_t end_us;     /**< reckoned, and corrected by the cursors */
} sent_package_t;

struct hsusb_device_s {
    hsusb_transport_t *transport;
    hsusb_clock_t clock;
    hsusb_model_t model;
    hsusb_device_state_t state;
    hsusb_failure_t failure;
    hsusb_usb_result_t last_usb;
    hsusb_device_stats_t stats;
    hsusb_status_block_t status;
    int has_status;
    uint64_t status_serial;
    /* Counted for each direction on its own: the status may still answer
     * while the OUT endpoint refuses every package, and that unit is wedged
     * all the same. */
    unsigned in_timeouts;
    unsigned out_timeouts;
    int configuration_was_set;
    int configuration_read;
    int reckon_guard;
    int64_t last_abort_us;
    int64_t last_mode_us;
    int64_t cursor_moved_us;
    int64_t status_us;
    char owner[HSUSB_OWNER_SIZE];

    hsusb_encoder_t encoder;
    /* Closed packages waiting for their transfer: one, or four with the
     * vendor's shape. */
    uint8_t pending[HSUSB_VENDOR_TRANSFER_SIZE];
    hsusb_package_info_t pending_info[MAX_TRANSFER_PACKAGES];
    size_t pending_packages;

    /* The last packages sent, newest last: what the position and the
     * reckoning go by. */
    sent_package_t sent[HSUSB_RING_PACKAGES];
    size_t sent_count;
    int64_t reckoned_end_us;
    uint64_t position;
    uint64_t queued_cycles;
};

/* ------------------------------------------------------------------------ */
/* Small helpers */

static int64_t i64max(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

static int64_t i64min(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

static int64_t now_us(const hsusb_device_t *dev)
{
    if (dev->clock.now_us != NULL) {
        return dev->clock.now_us(dev->clock.context);
    }
    return hsusb_time_us();
}

static void sleep_us(hsusb_device_t *dev, int64_t us)
{
    if (dev->clock.sleep_us != NULL) {
        dev->clock.sleep_us(dev->clock.context, us);
    } else if (us > 0) {
        hsusb_sleep_us(us);
    }
}

static int is_open(const hsusb_device_t *dev)
{
    return dev->state == HSUSB_DEVICE_CLAIMED || dev->state == HSUSB_DEVICE_READY;
}

static size_t transfer_packages(const hsusb_device_t *dev)
{
    return dev->encoder.shape == HSUSB_SHAPE_STREAM ? MAX_TRANSFER_PACKAGES : 1;
}

/* ------------------------------------------------------------------------ */
/* Names */

const char *hsusb_device_state_name(hsusb_device_state_t state)
{
    switch (state) {
        case HSUSB_DEVICE_CLOSED:
            return "closed";
        case HSUSB_DEVICE_CLAIMED:
            return "claimed";
        case HSUSB_DEVICE_READY:
            return "ready";
        case HSUSB_DEVICE_NOT_CONNECTED:
            return "not connected";
        case HSUSB_DEVICE_IN_USE:
            return "in use";
        case HSUSB_DEVICE_FAILED:
            return "failed";
    }
    return "?";
}

const char *hsusb_result_name(hsusb_result_t result)
{
    switch (result) {
        case HSUSB_OK:
            return "ok";
        case HSUSB_BUSY:
            return "busy";
        case HSUSB_TIMEOUT:
            return "timeout";
        case HSUSB_GONE:
            return "gone";
        case HSUSB_IN_USE:
            return "in use";
        case HSUSB_FAILED:
            return "failed";
        case HSUSB_NOT_OPEN:
            return "not open";
    }
    return "?";
}

const char *hsusb_failure_text(hsusb_failure_t failure)
{
    switch (failure) {
        case HSUSB_FAILURE_NONE:
            return "no failure";
        case HSUSB_FAILURE_OPEN_REFUSED:
            return "the system refused to open the unit";
        case HSUSB_FAILURE_CONFIGURATION:
            return "the USB configuration couldn't be read or set";
        case HSUSB_FAILURE_CLAIM:
            return "the USB interface couldn't be claimed";
        case HSUSB_FAILURE_TRANSFER:
            return "a USB transfer failed";
        case HSUSB_FAILURE_SHORT_STATUS:
            return "the status read was short";
        case HSUSB_FAILURE_MODE_TIMEOUT:
            return "the mode didn't read 0x0081 in time";
        case HSUSB_FAILURE_ABORT_TIMEOUT:
            return "the queue didn't empty after the abort";
        case HSUSB_FAILURE_PARTIAL_SEND:
            return "a package went out only in part";
        case HSUSB_FAILURE_NOT_RESPONDING:
            return "not responding: switch the HardSID off and on";
        case HSUSB_FAILURE_QUEUE_STUCK:
            return "the reset couldn't be queued";
    }
    return "?";
}

/* ------------------------------------------------------------------------ */
/* Create and destroy */

hsusb_device_t *hsusb_device_create(hsusb_transport_t *transport, const hsusb_clock_t *clock)
{
    hsusb_device_t *dev;

    if (transport == NULL || transport->ops == NULL) {
        return NULL;
    }
    dev = calloc(1, sizeof *dev);
    if (dev == NULL) {
        return NULL;
    }
    dev->transport = transport;
    if (clock != NULL) {
        dev->clock = *clock;
    }
    dev->model = hsusb_model_of(transport->info.product_id);
    if (dev->model == HSUSB_MODEL_NONE) {
        dev->model = HSUSB_MODEL_4U;
    }
    dev->state = HSUSB_DEVICE_CLOSED;
    dev->reckon_guard = 1;
    dev->last_abort_us = -1;
    dev->last_mode_us = -1;
    hsusb_encoder_init(&dev->encoder, HSUSB_SHAPE_A, dev->model);
    return dev;
}

void hsusb_device_destroy(hsusb_device_t *dev)
{
    if (dev == NULL) {
        return;
    }
    hsusb_device_close(dev);
    free(dev);
}

hsusb_model_t hsusb_device_model(const hsusb_device_t *dev)
{
    return dev->model;
}

/* ------------------------------------------------------------------------ */
/* Failures */

static void drop_unsent(hsusb_device_t *dev)
{
    hsusb_encoder_reset(&dev->encoder);
    dev->pending_packages = 0;
}

/* Nothing of ours counts as in the unit any more: after an abort, and at a
 * claim. */
static void forget_queue(hsusb_device_t *dev)
{
    dev->sent_count = 0;
    dev->reckoned_end_us = 0;
    dev->queued_cycles = 0;
    dev->position = dev->stats.cycles_sent;
}

static hsusb_result_t fail(hsusb_device_t *dev, hsusb_failure_t failure, hsusb_usb_result_t usb)
{
    dev->transport->ops->close(dev->transport);
    drop_unsent(dev);
    dev->state = HSUSB_DEVICE_FAILED;
    dev->failure = failure;
    dev->last_usb = usb;
    return HSUSB_FAILED;
}

static hsusb_result_t gone(hsusb_device_t *dev)
{
    dev->transport->ops->close(dev->transport);
    drop_unsent(dev);
    dev->state = HSUSB_DEVICE_NOT_CONNECTED;
    dev->last_usb = HSUSB_USB_GONE;
    return HSUSB_GONE;
}

static hsusb_result_t in_use(hsusb_device_t *dev, hsusb_usb_result_t usb)
{
    dev->transport->ops->close(dev->transport);
    drop_unsent(dev);
    dev->state = HSUSB_DEVICE_IN_USE;
    dev->last_usb = usb;
    return HSUSB_IN_USE;
}

static hsusb_result_t timed_out(hsusb_device_t *dev, unsigned *in_a_row)
{
    dev->stats.timeouts++;
    if (++*in_a_row >= HSUSB_MAX_TIMEOUTS_IN_A_ROW) {
        return fail(dev, HSUSB_FAILURE_NOT_RESPONDING, HSUSB_USB_TIMEOUT);
    }
    dev->last_usb = HSUSB_USB_TIMEOUT;
    return HSUSB_TIMEOUT;
}

/* ------------------------------------------------------------------------ */
/* Close and power */

void hsusb_device_close(hsusb_device_t *dev)
{
    if (is_open(dev)) {
        dev->transport->ops->close(dev->transport);
    }
    drop_unsent(dev);
    dev->state = HSUSB_DEVICE_CLOSED;
    dev->failure = HSUSB_FAILURE_NONE;
}

void hsusb_device_power_off(hsusb_device_t *dev)
{
    hsusb_op_t ops[HSUSB_MAX_CONTROL_OPS];
    size_t count;
    size_t accepted = 0;

    if (dev->model == HSUSB_MODEL_4U || dev->state != HSUSB_DEVICE_READY) {
        return;
    }
    /* Behind whatever is queued (the silence of a shutdown), and not waited
     * for: the unit carries it out after the close. */
    count = hsusb_power_off_ops(ops);
    if (hsusb_device_submit(dev, ops, count, &accepted) == HSUSB_OK) {
        hsusb_device_flush(dev);
    }
}

/* ------------------------------------------------------------------------ */
/* Status */

static unsigned packages_in_unit(const hsusb_device_t *dev)
{
    return hsusb_packages_in_unit(dev->status.play_cursor, dev->status.circ_cursor);
}

unsigned hsusb_device_reckoned_pending(const hsusb_device_t *dev)
{
    int64_t now = now_us(dev);
    unsigned pending = 0;
    size_t i;

    for (i = 0; i < dev->sent_count; i++) {
        if (dev->sent[i].end_us > now) {
            pending++;
        }
    }
    return pending;
}

int hsusb_device_queue_empty(const hsusb_device_t *dev)
{
    return packages_in_unit(dev) <= 1 && hsusb_device_reckoned_pending(dev) == 0;
}

/* Brings the reckoned end times in line with what the cursors just said.
 * The reckoning runs at exactly 1 MHz and the unit won't (a crystal is some
 * hundred ppm off), so over a queue that never empties the two part by a
 * package every few seconds to minutes. */
static void correct_reckoning(hsusb_device_t *dev, int64_t now, int64_t since_last_us)
{
    size_t in_unit = packages_in_unit(dev);
    size_t i;

    /* The unit is behind: every package after the play cursor's slot has
     * still to start. Without this a slow unit's last package would read as
     * ended while it runs, and the queue as empty too early. No limit: later
     * end times only make the guard stricter. */
    if (in_unit >= 2) {
        size_t waiting = in_unit - 1 < dev->sent_count ? in_unit - 1 : dev->sent_count;
        if (waiting != 0) {
            size_t first = dev->sent_count - waiting;
            int64_t start_us = dev->sent[first].end_us - (int64_t)dev->sent[first].cycles;
            if (start_us < now) {
                for (i = first; i < dev->sent_count; i++) {
                    dev->sent[i].end_us += now - start_us;
                }
                dev->reckoned_end_us += now - start_us;
            }
        }
    }

    /* The unit is ahead: what was sent before the packages the cursors still
     * count has ended. Without this the guard would hold a fast unit to the
     * host's 1 MHz, and it would run empty between packages. Limited to a
     * fraction of the time since the status read before this one, and
     * nothing is saved up, so a status that reads low can't talk the guard
     * away: it would have to read low for seconds on end. Not with the
     * cursors equal: a unit that got a package never reads 0 again, short of
     * a full ring. */
    if (in_unit >= 1 && dev->sent_count > in_unit) {
        int64_t lag_us = dev->sent[dev->sent_count - in_unit - 1].end_us - now;
        int64_t allowed_us = i64min(since_last_us / HSUSB_RECKON_PULL_DIVISOR,
                                    HSUSB_RECKON_PULL_MAX_US);
        int64_t pull_us = i64min(lag_us, allowed_us);
        if (pull_us > 0) {
            for (i = 0; i < dev->sent_count; i++) {
                if (dev->sent[i].end_us > now) {
                    dev->sent[i].end_us -= pull_us;
                }
            }
            dev->reckoned_end_us -= pull_us;
        }
    }
}

static hsusb_result_t read_status_now(hsusb_device_t *dev)
{
    uint8_t bytes[HSUSB_STATUS_SIZE];
    hsusb_status_block_t parsed;
    hsusb_xfer_t transfer;
    size_t got;
    int64_t now;
    int64_t since_last_us;
    int moved;
    size_t pending;
    uint64_t queued = 0;
    uint64_t floor;
    size_t i;

    memset(bytes, 0, sizeof bytes);
    transfer = dev->transport->ops->bulk_in(dev->transport, HSUSB_ENDPOINT_IN, bytes,
                                            sizeof bytes, HSUSB_TRANSFER_TIMEOUT_MS);
    dev->stats.status_reads++;
    if (transfer.result == HSUSB_USB_GONE) {
        return gone(dev);
    }
    if (transfer.result == HSUSB_USB_TIMEOUT) {
        return timed_out(dev, &dev->in_timeouts);
    }
    if (transfer.result != HSUSB_USB_OK) {
        return fail(dev, HSUSB_FAILURE_TRANSFER, transfer.result);
    }
    got = transfer.transferred < sizeof bytes ? transfer.transferred : sizeof bytes;
    if (!hsusb_parse_status(bytes, got, &parsed)) {
        return fail(dev, HSUSB_FAILURE_SHORT_STATUS, transfer.result);
    }
    dev->in_timeouts = 0;

    now = now_us(dev);
    /* With one package or none in the unit a cursor at rest is no sign of
     * trouble: it stays on the last slot it executed. */
    moved = !dev->has_status
            || hsusb_packages_in_unit(parsed.play_cursor, parsed.circ_cursor) <= 1
            || packages_in_unit(dev) <= 1
            || parsed.play_cursor != dev->status.play_cursor;
    if (moved) {
        dev->cursor_moved_us = now;
    }
    since_last_us = dev->has_status ? now - dev->status_us : 0;
    dev->status_us = now;
    dev->status = parsed;
    dev->has_status = 1;
    dev->status_serial++;

    correct_reckoning(dev, now, since_last_us);

    /* Where the unit is, taken now: a package sent after this read must not
     * look queued in place of one this status still counted.
     * The slot the play cursor is on counts as in the unit, and it still
     * does when its package has ended with nothing after it; the reckoning
     * says which of the two it is then. That slot can also be an abort's or
     * a mode block's, or a package of before the claim: sent_count is 0
     * then, and nothing of ours is pending. */
    pending = packages_in_unit(dev);
    if (pending > dev->sent_count) {
        pending = dev->sent_count;
    }
    if (pending == 1 && hsusb_device_reckoned_pending(dev) == 0) {
        pending = 0;
    }
    for (i = dev->sent_count - pending; i < dev->sent_count; i++) {
        queued += dev->sent[i].cycles;
    }
    /* Never back. Right after a send to an idle unit the cursor can still be
     * on the slot it rested on, with the new packages behind it: one more in
     * the unit than are pending, and the count above would take the last
     * executed package for a queued one. */
    floor = dev->stats.cycles_sent - queued;
    if (floor > dev->position) {
        dev->position = floor;
    }
    dev->queued_cycles = dev->stats.cycles_sent - dev->position;
    return HSUSB_OK;
}

hsusb_result_t hsusb_device_read_status(hsusb_device_t *dev, hsusb_status_block_t *out)
{
    hsusb_result_t result;

    if (!is_open(dev)) {
        return HSUSB_NOT_OPEN;
    }
    result = read_status_now(dev);
    if (result == HSUSB_OK && out != NULL) {
        *out = dev->status;
    }
    return result;
}

const hsusb_status_block_t *hsusb_device_last_status(const hsusb_device_t *dev)
{
    return &dev->status;
}

int64_t hsusb_device_cursor_still_us(const hsusb_device_t *dev)
{
    return dev->has_status && packages_in_unit(dev) > 1
           ? dev->status_us - dev->cursor_moved_us : 0;
}

unsigned hsusb_device_packages_in_unit(const hsusb_device_t *dev)
{
    return packages_in_unit(dev);
}

hsusb_result_t hsusb_device_wait_empty(hsusb_device_t *dev, unsigned timeout_ms)
{
    int64_t start;

    if (!is_open(dev)) {
        return HSUSB_NOT_OPEN;
    }
    start = now_us(dev);
    for (;;) {
        hsusb_result_t result = read_status_now(dev);
        if (result == HSUSB_OK && hsusb_device_queue_empty(dev)) {
            return HSUSB_OK;
        }
        if (result != HSUSB_OK && result != HSUSB_TIMEOUT) {
            return result;
        }
        if (now_us(dev) - start >= (int64_t)timeout_ms * 1000) {
            return HSUSB_TIMEOUT;
        }
        sleep_us(dev, HSUSB_POLL_INTERVAL_US);
    }
}

/* ------------------------------------------------------------------------ */
/* Transfers out */

static hsusb_result_t send_bytes(hsusb_device_t *dev, const uint8_t *bytes, size_t size)
{
    hsusb_xfer_t first;
    hsusb_xfer_t second;
    size_t sent;
    size_t rest;

    first = dev->transport->ops->bulk_out(dev->transport, HSUSB_ENDPOINT_OUT, bytes, size,
                                          HSUSB_TRANSFER_TIMEOUT_MS);
    dev->stats.transfers_out++;
    if (first.result == HSUSB_USB_GONE) {
        return gone(dev);
    }
    sent = first.transferred < size ? first.transferred : size;
    if (sent == size) {
        /* All of it went, whatever the result says: a timeout can fire as the
         * last packet is acknowledged (libusb on Linux cancels a transfer
         * whose URB still completes; Darwin adds the bytes of a timed-out
         * one). There is no rest to send, and a rest of nothing would be a
         * zero-length packet, which no source shows the unit getting. */
        dev->out_timeouts = 0;
        return HSUSB_OK;
    }
    if (sent == 0) {
        /* Nothing went out, so the caller still has the whole package to
         * send. */
        if (first.result == HSUSB_USB_TIMEOUT) {
            return timed_out(dev, &dev->out_timeouts);
        }
        return fail(dev, HSUSB_FAILURE_TRANSFER, first.result);
    }

    /* It stopped part-way (on Darwin a timed-out transfer reports what it
     * did send). The unit has the front of a package, so exactly the rest
     * must follow, or its ring holds half a package and what comes next
     * would be read from the wrong offset. */
    dev->stats.partial_sends++;
    rest = size - sent;
    second = dev->transport->ops->bulk_out(dev->transport, HSUSB_ENDPOINT_OUT, bytes + sent,
                                           rest, HSUSB_TRANSFER_TIMEOUT_MS);
    if (second.result == HSUSB_USB_GONE) {
        return gone(dev);
    }
    if (second.result == HSUSB_USB_OK && second.transferred == rest) {
        dev->out_timeouts = 0;
        return HSUSB_OK;
    }
    return fail(dev, HSUSB_FAILURE_PARTIAL_SEND, second.result);
}

/* lastAbortUs is cleared by the public call, not here: the open sequence
 * comes by twice. */
static hsusb_result_t abort_from_status(hsusb_device_t *dev)
{
    uint8_t block[HSUSB_PACKAGE_SIZE];
    hsusb_result_t result;
    int64_t start;

    if (dev->status.pkg_count == 0 && hsusb_device_queue_empty(dev)) {
        /* Nothing was received since the last abort or mode block, so there
         * is nothing to drop. The reverse doesn't hold: pkg_count stays up on
         * a unit that has executed everything, and that idle unit gets the
         * block. It takes it without harm (run 8). Not by pkg_count alone: it
         * is 16 bits, and reads 0 again after 65,536 packages with the queue
         * full (flipSID #423). */
        return HSUSB_OK;
    }
    hsusb_abort_block(block);
    result = send_bytes(dev, block, sizeof block);
    if (result != HSUSB_OK) {
        return result;
    }
    dev->stats.aborts++;
    start = now_us(dev);
    for (;;) {
        /* 0xFFFF shows first, which isn't 0 either; 0 came about 12 ms after
         * it on the unit. */
        result = read_status_now(dev);
        if (result == HSUSB_OK && dev->status.pkg_count == 0) {
            dev->last_abort_us = now_us(dev) - start;
            /* What was queued is gone, and with it the reckoning that it is
             * still there. The cursors now read one package in the unit: the
             * abort block's own slot. */
            forget_queue(dev);
            return HSUSB_OK;
        }
        if (result != HSUSB_OK && result != HSUSB_TIMEOUT) {
            return result;
        }
        if (now_us(dev) - start >= POLL_TIMEOUT_US) {
            return fail(dev, HSUSB_FAILURE_ABORT_TIMEOUT, HSUSB_USB_TIMEOUT);
        }
        sleep_us(dev, HSUSB_POLL_INTERVAL_US);
    }
}

static hsusb_result_t mode_from_status(hsusb_device_t *dev)
{
    uint8_t block[HSUSB_PACKAGE_SIZE];
    hsusb_result_t result;
    int64_t start;

    dev->last_mode_us = -1;
    if (!hsusb_mode_needs_setting(dev->status.sys_mode)) {
        return HSUSB_OK;
    }
    /* The vendor's order: drop what is queued, then the mode block. The only
     * source never puts a mode block into a queue that isn't empty. */
    result = abort_from_status(dev);
    if (result != HSUSB_OK) {
        return result;
    }
    hsusb_mode_block(block);
    result = send_bytes(dev, block, sizeof block);
    if (result != HSUSB_OK) {
        return result;
    }
    dev->stats.mode_blocks++;
    start = now_us(dev);
    for (;;) {
        result = read_status_now(dev);
        if (result == HSUSB_OK && dev->status.sys_mode == HSUSB_SYS_MODE_READY) {
            dev->last_mode_us = now_us(dev) - start;
            return HSUSB_OK;
        }
        if (result != HSUSB_OK && result != HSUSB_TIMEOUT) {
            return result;
        }
        if (now_us(dev) - start >= POLL_TIMEOUT_US) {
            return fail(dev, HSUSB_FAILURE_MODE_TIMEOUT, HSUSB_USB_TIMEOUT);
        }
        sleep_us(dev, HSUSB_POLL_INTERVAL_US);
    }
}

hsusb_result_t hsusb_device_abort(hsusb_device_t *dev)
{
    hsusb_result_t result;

    if (!is_open(dev)) {
        return HSUSB_NOT_OPEN;
    }
    drop_unsent(dev);
    dev->last_abort_us = -1;
    result = read_status_now(dev);
    return result == HSUSB_OK ? abort_from_status(dev) : result;
}

int64_t hsusb_device_last_abort_us(const hsusb_device_t *dev)
{
    return dev->last_abort_us;
}

/* ------------------------------------------------------------------------ */
/* Packages */

static void note_sent(hsusb_device_t *dev, const hsusb_package_info_t *info, int64_t now)
{
    dev->stats.packages_sent++;
    dev->stats.cycles_sent += info->cycles;
    dev->stats.writes_sent += info->writes;

    /* A package starts when the one before it ends, or now if the unit was
     * idle. One device cycle is taken as one microsecond; the unit's real
     * rate is some hundred ppm off that, which the status reads take out
     * again (correct_reckoning()). */
    dev->reckoned_end_us = i64max(dev->reckoned_end_us, now) + (int64_t)info->cycles;
    if (dev->sent_count == HSUSB_RING_PACKAGES) {
        memmove(&dev->sent[0], &dev->sent[1], (HSUSB_RING_PACKAGES - 1) * sizeof dev->sent[0]);
        dev->sent_count--;
    }
    dev->sent[dev->sent_count].cycles = info->cycles;
    dev->sent[dev->sent_count].end_us = dev->reckoned_end_us;
    dev->sent_count++;
}

static hsusb_result_t send_pending(hsusb_device_t *dev)
{
    hsusb_result_t result;
    size_t count;
    int64_t now;
    size_t i;

    /* The fill rule needs the unit's own cursors, so this is where the
     * status is read: once for each transfer that is due. It goes by the
     * cursors, as the vendor's code does; pkg_count only counts what was
     * received. */
    result = read_status_now(dev);
    if (result != HSUSB_OK) {
        return result;
    }
    count = dev->pending_packages;
    if (!hsusb_may_take_packages(&dev->status, (unsigned)count)
        || (dev->reckon_guard
            && hsusb_device_reckoned_pending(dev) + count > HSUSB_MAX_PENDING_PACKAGES)) {
        dev->stats.busy++;
        return HSUSB_BUSY;
    }
    result = send_bytes(dev, dev->pending, count * HSUSB_PACKAGE_SIZE);
    if (result != HSUSB_OK) {
        /* On a timeout nothing went out and the packages stay for the next
         * try. */
        return result;
    }
    now = now_us(dev);
    for (i = 0; i < count; i++) {
        note_sent(dev, &dev->pending_info[i], now);
    }
    dev->pending_packages = 0;
    return HSUSB_OK;
}

/* Moves closed packages from the encoder to the transfer buffer and sends
 * the buffer when it holds a transfer's worth. Without \a flushing it only
 * makes room in the encoder. */
static hsusb_result_t stage(hsusb_device_t *dev, int flushing)
{
    for (;;) {
        int transfer_full = dev->pending_packages == transfer_packages(dev);
        if (transfer_full
            || (flushing && dev->pending_packages != 0 && hsusb_encoder_empty(&dev->encoder))) {
            hsusb_result_t result = send_pending(dev);
            if (result != HSUSB_OK) {
                return result;
            }
        }
        if (!hsusb_encoder_full(&dev->encoder)
            && !(flushing && !hsusb_encoder_empty(&dev->encoder))) {
            return HSUSB_OK;
        }
        if (!hsusb_encoder_take(&dev->encoder,
                                dev->pending + dev->pending_packages * HSUSB_PACKAGE_SIZE,
                                &dev->pending_info[dev->pending_packages])) {
            return HSUSB_OK;
        }
        dev->pending_packages++;
    }
}

hsusb_result_t hsusb_device_submit(hsusb_device_t *dev, const hsusb_op_t *ops, size_t count,
                                   size_t *accepted)
{
    size_t taken = 0;
    hsusb_result_t result = HSUSB_OK;

    if (accepted != NULL) {
        *accepted = 0;
    }
    if (dev->state != HSUSB_DEVICE_READY) {
        return HSUSB_NOT_OPEN;
    }
    if (dev->pending_packages == transfer_packages(dev)) {
        /* A transfer is due from an earlier call that ended Busy or timed
         * out: it goes first, and until it has gone nothing more is taken. */
        result = send_pending(dev);
        if (result != HSUSB_OK) {
            return result;
        }
    }
    while (taken < count) {
        if (hsusb_encoder_add(&dev->encoder, &ops[taken])) {
            taken++;
            if (accepted != NULL) {
                *accepted = taken;
            }
            continue;
        }
        result = stage(dev, 0);
        if (result != HSUSB_OK) {
            return result;
        }
    }
    return HSUSB_OK;
}

hsusb_result_t hsusb_device_flush(hsusb_device_t *dev)
{
    if (dev->state != HSUSB_DEVICE_READY) {
        return HSUSB_NOT_OPEN;
    }
    return stage(dev, 1);
}

int hsusb_device_has_unsent(const hsusb_device_t *dev)
{
    return dev->pending_packages != 0 || !hsusb_encoder_empty(&dev->encoder);
}

uint64_t hsusb_device_unsent_cycles(const hsusb_device_t *dev)
{
    uint64_t cycles = dev->encoder.cycles + hsusb_encoder_held_cycles(&dev->encoder);
    size_t i;

    for (i = 0; i < dev->pending_packages; i++) {
        cycles += dev->pending_info[i].cycles;
    }
    return cycles;
}

void hsusb_device_discard_unsent(hsusb_device_t *dev)
{
    drop_unsent(dev);
}

/* ------------------------------------------------------------------------ */
/* Open */

hsusb_result_t hsusb_device_claim(hsusb_device_t *dev)
{
    const hsusb_transport_ops_t *ops = dev->transport->ops;
    hsusb_usb_result_t usb;
    int configuration = 0;
    unsigned attempt;

    hsusb_device_close(dev);
    dev->last_usb = HSUSB_USB_OK;
    dev->in_timeouts = 0;
    dev->out_timeouts = 0;
    dev->has_status = 0;
    dev->configuration_was_set = 0;
    dev->configuration_read = 0;
    dev->owner[0] = '\0';
    memset(&dev->status, 0, sizeof dev->status);
    /* The counters are since the open (hsusb_device.h): position and cycles
     * sent start again from 0 here, with the other statistics. */
    memset(&dev->stats, 0, sizeof dev->stats);
    dev->position = 0;
    /* What the unit did while it wasn't ours is unknown (a power cycle shows
     * as nothing but a fresh device), so the open sequence's own status read
     * and abort say what is in it, not the packages counted before. Left in
     * place, a count of 8 against a unit that reads empty would hold the
     * reset back until the old end times had passed. */
    forget_queue(dev);

    usb = ops->open(dev->transport);
    if (usb == HSUSB_USB_NOT_FOUND || usb == HSUSB_USB_GONE) {
        dev->state = HSUSB_DEVICE_NOT_CONNECTED;
        dev->last_usb = usb;
        return HSUSB_GONE;
    }
    if (usb == HSUSB_USB_ACCESS && ops->exclusive_owner != NULL) {
        ops->exclusive_owner(dev->transport, dev->owner, sizeof dev->owner);
        dev->owner[sizeof dev->owner - 1] = '\0';
    }
    if (usb == HSUSB_USB_ACCESS && dev->owner[0] != '\0') {
        /* The system names who has it open (macOS refuses a second open, not
         * the claim): another program, not a missing permission. Nothing is
         * open here either. */
        dev->state = HSUSB_DEVICE_IN_USE;
        dev->last_usb = usb;
        return HSUSB_IN_USE;
    }
    if (usb != HSUSB_USB_OK) {
        /* Nothing is open, so there is nothing to close. */
        dev->state = HSUSB_DEVICE_FAILED;
        dev->failure = HSUSB_FAILURE_OPEN_REFUSED;
        dev->last_usb = usb;
        return HSUSB_FAILED;
    }

    usb = ops->get_configuration(dev->transport, &configuration);
    if (usb != HSUSB_USB_OK) {
        return usb == HSUSB_USB_GONE ? gone(dev) : fail(dev, HSUSB_FAILURE_CONFIGURATION, usb);
    }
    dev->configuration_read = configuration;
    if (configuration != HSUSB_USB_CONFIGURATION) {
        /* Only when it isn't set (macOS leaves a cold unit unconfigured, and
         * the setting then outlives the close: runs 2 and 3). Whether setting
         * it again resets the unit is unverified. */
        usb = ops->set_configuration(dev->transport, HSUSB_USB_CONFIGURATION);
        if (usb == HSUSB_USB_GONE) {
            return gone(dev);
        }
        if (usb == HSUSB_USB_ACCESS || usb == HSUSB_USB_BUSY) {
            /* Refused because someone else has an interface claimed. */
            return in_use(dev, usb);
        }
        if (usb != HSUSB_USB_OK) {
            return fail(dev, HSUSB_FAILURE_CONFIGURATION, usb);
        }
        dev->configuration_was_set = 1;
    }

    for (attempt = 1;; attempt++) {
        usb = ops->claim(dev->transport, HSUSB_USB_INTERFACE);
        if (usb == HSUSB_USB_OK) {
            dev->state = HSUSB_DEVICE_CLAIMED;
            return HSUSB_OK;
        }
        if (usb == HSUSB_USB_ACCESS || usb == HSUSB_USB_BUSY) {
            /* Another program has it. Not retried here: the caller tries
             * again later (a re-plug, a reopen). */
            return in_use(dev, usb);
        }
        if (usb == HSUSB_USB_GONE) {
            return gone(dev);
        }
        if (attempt >= HSUSB_CLAIM_ATTEMPTS) {
            return fail(dev, HSUSB_FAILURE_CLAIM, usb);
        }
        sleep_us(dev, HSUSB_CLAIM_RETRY_US);
    }
}

/* A lone timeout leaves a device open elsewhere; an open sequence that
 * didn't get through leaves nothing half-open. */
static hsusb_result_t open_step_result(hsusb_device_t *dev, hsusb_result_t step)
{
    return step == HSUSB_TIMEOUT ? fail(dev, HSUSB_FAILURE_TRANSFER, HSUSB_USB_TIMEOUT) : step;
}

hsusb_result_t hsusb_device_open(hsusb_device_t *dev, const hsusb_open_params_t *params)
{
    hsusb_socket_state_t sockets[HSUSB_MAX_SOCKETS];
    hsusb_sequence_t reset;
    hsusb_op_t all[HSUSB_MAX_CONTROL_OPS + HSUSB_MAX_SEQUENCE_OPS];
    hsusb_open_params_t defaults;
    hsusb_result_t result;
    size_t count = 0;
    size_t total = 0;
    size_t offset = 0;
    unsigned socket;
    int64_t start;
    size_t i;

    if (params == NULL) {
        memset(&defaults, 0, sizeof defaults);
        defaults.shape = HSUSB_SHAPE_A;
        defaults.reckon_guard = 1;
        params = &defaults;
    }
    result = hsusb_device_claim(dev);
    if (result != HSUSB_OK) {
        return result;
    }
    hsusb_encoder_init(&dev->encoder, params->shape, dev->model);
    dev->reckon_guard = params->reckon_guard;

    result = read_status_now(dev);
    if (result != HSUSB_OK) {
        return open_step_result(dev, result);
    }
    dev->last_abort_us = -1;
    /* Sends its own abort first when it has a block to send and pkg_count
     * isn't 0. */
    result = mode_from_status(dev);
    if (result != HSUSB_OK) {
        return open_step_result(dev, result);
    }
    /* For a unit whose mode was set already, and for whatever shows up after
     * the mode block: the status is the mode poll's last one then. A warm
     * unit that ever got a package has a pkg_count that isn't 0, so this is
     * where it gets its abort block, executing something or not. */
    result = abort_from_status(dev);
    if (result != HSUSB_OK) {
        return open_step_result(dev, result);
    }
    dev->state = HSUSB_DEVICE_READY;

    /* What the chips hold is unknown here (a unit just powered, or left
     * droning by a crash), so the control values are 0 and nothing counts as
     * silent: the reset runs its silence first. */
    memset(sockets, 0, sizeof sockets);
    for (socket = 0; socket < HSUSB_MAX_SOCKETS; socket++) {
        if (params->socket_mask & (1u << socket)) {
            sockets[count++].socket = (uint8_t)socket;
        }
    }
    if (count == 0) {
        return HSUSB_OK;
    }
    hsusb_reset_sequence(sockets, count, 1, &reset);
    /* A Uno's chip has no power until it is switched on (flipSID #304); the
     * hardware reset that comes with it zeroes the registers, and the reset
     * sequence silences them anyway. */
    if (dev->model == HSUSB_MODEL_UNO) {
        total = hsusb_power_on_ops(all);
    }
    for (i = 0; i < reset.size; i++) {
        all[total++] = reset.ops[i];
    }

    /* One or two packages into a unit that holds nothing but the abort's or
     * the mode block's own slot: Busy isn't expected, and is waited out only
     * as long as any other poll. */
    start = now_us(dev);
    for (;;) {
        /* Afresh each time round: once every op is taken only the flush is
         * left, and a Busy or a lone timeout there must be tried again like
         * one in submit. With one to three sockets the whole reset is that
         * one flush. */
        result = HSUSB_OK;
        if (offset < total) {
            size_t accepted = 0;
            result = hsusb_device_submit(dev, all + offset, total - offset, &accepted);
            offset += accepted;
        }
        if (result == HSUSB_OK) {
            result = hsusb_device_flush(dev);
            if (result == HSUSB_OK) {
                return HSUSB_OK;
            }
        }
        if (result != HSUSB_BUSY && result != HSUSB_TIMEOUT) {
            return result;
        }
        if (now_us(dev) - start >= POLL_TIMEOUT_US) {
            return fail(dev, HSUSB_FAILURE_QUEUE_STUCK, HSUSB_USB_TIMEOUT);
        }
        sleep_us(dev, HSUSB_POLL_INTERVAL_US);
    }
}

/* ------------------------------------------------------------------------ */
/* Position and state */

uint64_t hsusb_device_position(const hsusb_device_t *dev)
{
    return dev->position;
}

uint64_t hsusb_device_cycles_sent(const hsusb_device_t *dev)
{
    return dev->stats.cycles_sent;
}

int64_t hsusb_device_status_us(const hsusb_device_t *dev)
{
    return dev->status_us;
}

uint64_t hsusb_device_status_serial(const hsusb_device_t *dev)
{
    return dev->status_serial;
}

hsusb_device_state_t hsusb_device_state(const hsusb_device_t *dev)
{
    return dev->state;
}

hsusb_failure_t hsusb_device_failure(const hsusb_device_t *dev)
{
    return dev->failure;
}

hsusb_usb_result_t hsusb_device_last_usb_result(const hsusb_device_t *dev)
{
    return dev->last_usb;
}

const hsusb_device_stats_t *hsusb_device_stats(const hsusb_device_t *dev)
{
    return &dev->stats;
}

const char *hsusb_device_owner(const hsusb_device_t *dev)
{
    return dev->owner;
}

void hsusb_device_state_text(const hsusb_device_t *dev, char *out, size_t size)
{
    const hsusb_status_block_t *s = &dev->status;

    if (dev->state == HSUSB_DEVICE_FAILED) {
        hsusb_format(out, size, "%s: %s (%s)", hsusb_device_state_name(dev->state),
                     hsusb_failure_text(dev->failure), hsusb_usb_result_name(dev->last_usb));
        return;
    }
    if (dev->state == HSUSB_DEVICE_IN_USE && dev->owner[0] != '\0') {
        hsusb_format(out, size, "in use by %s", dev->owner);
        return;
    }
    hsusb_format(out, size,
                 "%s: pkg_count 0x%04X, play 0x%04X, circ 0x%04X, sys_mode 0x%04X: "
                 "%u in the unit, %u pending by the reckoning, %s",
                 hsusb_device_state_name(dev->state), s->pkg_count, s->play_cursor,
                 s->circ_cursor, s->sys_mode, packages_in_unit(dev),
                 hsusb_device_reckoned_pending(dev),
                 hsusb_device_has_unsent(dev) ? "a package unsent" : "nothing unsent");
}
