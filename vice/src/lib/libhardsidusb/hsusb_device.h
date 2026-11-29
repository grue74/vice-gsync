/*
 * hsusb_device.h - A HardSID USB unit over a transport.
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

/** \file   hsusb_device.h
 * \brief   A HardSID USB unit: the open sequence, the fill rule, the
 *          reckoning of its position and the failure rules
 *
 * Over a transport (hsusb_transport.h) and a clock that the tests can fake.
 * Everything here blocks: a transfer takes up to 250 ms and a poll loop up
 * to 500 ms. Call it from one thread, the one that made the transport.
 */

#ifndef HSUSB_DEVICE_H
#define HSUSB_DEVICE_H

#include <stddef.h>
#include <stdint.h>

#include "hsusb_protocol.h"
#include "hsusb_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hsusb_device_state_e {
    HSUSB_DEVICE_CLOSED = 0,
    HSUSB_DEVICE_CLAIMED,       /**< the interface is ours; nothing sent yet */
    HSUSB_DEVICE_READY,         /**< the open sequence ran: packages may go */
    HSUSB_DEVICE_NOT_CONNECTED, /**< not found at the open, or unplugged since */
    HSUSB_DEVICE_IN_USE,        /**< another program has the unit */
    HSUSB_DEVICE_FAILED         /**< see the failure; reopen from scratch */
} hsusb_device_state_t;

/** \brief  The results of the device's calls */
typedef enum hsusb_result_e {
    HSUSB_OK = 0,
    HSUSB_BUSY,         /**< the fill rule says no: nothing sent, try later */
    HSUSB_TIMEOUT,      /**< one transfer timed out and nothing went out; still open */
    HSUSB_GONE,         /**< unplugged; closed */
    HSUSB_IN_USE,       /**< another program has the unit; closed */
    HSUSB_FAILED,       /**< closed; the failure says why */
    HSUSB_NOT_OPEN      /**< the call needs an open device */
} hsusb_result_t;

typedef enum hsusb_failure_e {
    HSUSB_FAILURE_NONE = 0,
    HSUSB_FAILURE_OPEN_REFUSED,     /**< the system wouldn't open it (Linux: no udev rule) */
    HSUSB_FAILURE_CONFIGURATION,
    HSUSB_FAILURE_CLAIM,
    HSUSB_FAILURE_TRANSFER,
    HSUSB_FAILURE_SHORT_STATUS,
    HSUSB_FAILURE_MODE_TIMEOUT,
    HSUSB_FAILURE_ABORT_TIMEOUT,
    HSUSB_FAILURE_PARTIAL_SEND,
    HSUSB_FAILURE_NOT_RESPONDING,   /**< three timeouts in a row */
    HSUSB_FAILURE_QUEUE_STUCK       /**< the open sequence's reset couldn't be queued */
} hsusb_failure_t;

const char *hsusb_device_state_name(hsusb_device_state_t state);
const char *hsusb_result_name(hsusb_result_t result);
/** \brief  A short English reason, for the log */
const char *hsusb_failure_text(hsusb_failure_t failure);

#define HSUSB_CLAIM_ATTEMPTS        3
#define HSUSB_CLAIM_RETRY_US        20000
#define HSUSB_POLL_INTERVAL_US      2000
#define HSUSB_MAX_TIMEOUTS_IN_A_ROW 3
#define HSUSB_RECKON_PULL_DIVISOR   128
#define HSUSB_RECKON_PULL_MAX_US    2000

/** \brief  The device's clock: microseconds, and sleeping. The tests pass a
 *          fake; NULL functions mean the real one (hsusb_platform.h). */
typedef struct hsusb_clock_s {
    int64_t (*now_us)(void *context);
    void (*sleep_us)(void *context, int64_t us);
    void *context;
} hsusb_clock_t;

typedef struct hsusb_open_params_s {
    hsusb_shape_t shape;
    /** Bit n: socket n has a chip; each is reset (with $18 = 0) at the end of
     *  the open sequence. 0: no SID write is sent at all. */
    unsigned socket_mask;
    /** A second fill limit, by the host's clock (reckoned pending packages) */
    int reckon_guard;
} hsusb_open_params_t;

typedef struct hsusb_device_stats_s {
    uint64_t packages_sent;
    uint64_t transfers_out;     /**< packages and command blocks */
    uint64_t cycles_sent;       /**< the delay sum of the packages sent */
    uint64_t writes_sent;
    uint64_t status_reads;
    uint64_t busy;              /**< sends the fill rule put off */
    uint64_t timeouts;
    uint64_t partial_sends;
    uint64_t mode_blocks;
    uint64_t aborts;            /**< abort blocks sent */
} hsusb_device_stats_t;

typedef struct hsusb_device_s hsusb_device_t;

/** \brief  A device over \a transport (owned by the caller, which must keep
 *          it alive; the device never destroys it)
 *
 * \param[in]   clock   NULL for the real clock
 */
hsusb_device_t *hsusb_device_create(hsusb_transport_t *transport, const hsusb_clock_t *clock);

/** \brief  Close (no transfer) and free */
void hsusb_device_destroy(hsusb_device_t *dev);

hsusb_model_t hsusb_device_model(const hsusb_device_t *dev);

/** \brief  Open, set configuration 1 if needed, claim interface 0 */
hsusb_result_t hsusb_device_claim(hsusb_device_t *dev);

/** \brief  The whole open sequence: claim, status, mode block (after an
 *          abort when the queue isn't empty), abort, then the reset of the
 *          sockets in the mask (the Uno is powered on first)
 */
hsusb_result_t hsusb_device_open(hsusb_device_t *dev, const hsusb_open_params_t *params);

/** \brief  Read the status now */
hsusb_result_t hsusb_device_read_status(hsusb_device_t *dev, hsusb_status_block_t *out);

/** \brief  The status of the last read */
const hsusb_status_block_t *hsusb_device_last_status(const hsusb_device_t *dev);

/** \brief  Drop what isn't sent, then abort the unit's queue (when it isn't
 *          empty) and wait until pkg_count reads 0 */
hsusb_result_t hsusb_device_abort(hsusb_device_t *dev);

/** \brief  Encode ops and send the packages that fill up, as the fill rule
 *          lets them go
 *
 * \param[out]  accepted    ops taken from the front of \a ops; they are
 *                          never handed back, also on HSUSB_BUSY
 */
hsusb_result_t hsusb_device_submit(hsusb_device_t *dev, const hsusb_op_t *ops, size_t count,
                                   size_t *accepted);

/** \brief  Send the open package too (no I/O when there is nothing) */
hsusb_result_t hsusb_device_flush(hsusb_device_t *dev);

/** \brief  Ops taken but not sent: an open package or a pending transfer */
int hsusb_device_has_unsent(const hsusb_device_t *dev);

/** \brief  Device cycles taken but not sent yet (open package included) */
uint64_t hsusb_device_unsent_cycles(const hsusb_device_t *dev);

/** \brief  Forget what isn't sent (no I/O) */
void hsusb_device_discard_unsent(hsusb_device_t *dev);

/** \brief  Poll the status every 2 ms until the queue is empty */
hsusb_result_t hsusb_device_wait_empty(hsusb_device_t *dev, unsigned timeout_ms);

/** \brief  Packages in the unit by the last status */
unsigned hsusb_device_packages_in_unit(const hsusb_device_t *dev);

/** \brief  Nothing left to execute, by the cursors and the reckoning */
int hsusb_device_queue_empty(const hsusb_device_t *dev);

/** \brief  Device cycles executed since the open, by the last status read
 *          (good to one package; never goes back)
 *
 * Cumulative since hsusb_device_open(), like hsusb_device_cycles_sent():
 * an abort doesn't reset either. After a successful abort, position equals
 * cycles sent (what was queued is executed or dropped).
 */
uint64_t hsusb_device_position(const hsusb_device_t *dev);

/** \brief  Device cycles sent since the open (the delay sum of the packages
 *          sent; cumulative, see hsusb_device_position()) */
uint64_t hsusb_device_cycles_sent(const hsusb_device_t *dev);

/** \brief  Host time (us, the device's clock) of the last status read */
int64_t hsusb_device_status_us(const hsusb_device_t *dev);

/** \brief  Counts every status read; tells a caller when position moved */
uint64_t hsusb_device_status_serial(const hsusb_device_t *dev);

/** \brief  Packages the host's clock says are still to run */
unsigned hsusb_device_reckoned_pending(const hsusb_device_t *dev);

/** \brief  How long the play cursor stood still with more than one package
 *          in the unit (0 otherwise); 500 ms means the unit is wedged */
int64_t hsusb_device_cursor_still_us(const hsusb_device_t *dev);

/** \brief  How long the last abort took (block and poll), in us */
int64_t hsusb_device_last_abort_us(const hsusb_device_t *dev);

/** \brief  The UPlay's and the Uno's power-off, sent and not waited for */
void hsusb_device_power_off(hsusb_device_t *dev);

/** \brief  Release and close (no transfer: the silence is the caller's job) */
void hsusb_device_close(hsusb_device_t *dev);

hsusb_device_state_t hsusb_device_state(const hsusb_device_t *dev);
hsusb_failure_t hsusb_device_failure(const hsusb_device_t *dev);
hsusb_usb_result_t hsusb_device_last_usb_result(const hsusb_device_t *dev);
const hsusb_device_stats_t *hsusb_device_stats(const hsusb_device_t *dev);

/** \brief  Who has the unit after HSUSB_IN_USE ("" when unknown) */
const char *hsusb_device_owner(const hsusb_device_t *dev);

/** \brief  One line about the device's state, for a log */
void hsusb_device_state_text(const hsusb_device_t *dev, char *out, size_t size);

#ifdef __cplusplus
}
#endif

#endif
