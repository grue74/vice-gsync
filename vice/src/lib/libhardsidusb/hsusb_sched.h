/*
 * hsusb_sched.h - The scheduler: emulated writes onto the unit's timeline.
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

/** \file   hsusb_sched.h
 * \brief   The scheduler: turns the producer's records into device ops at
 *          the right time, and keeps the unit fed
 *
 * Pure logic over a device, with the time passed in: the tests run it
 * against a mock transport and a fake clock. One thread (the service's)
 * uses it.
 *
 * Timeline mode: an epoch starts at a BEGIN (cycle c0); the restore of its
 * image plays at track(c0) + L, and every later write at track(c) + L, where
 * track() is the late envelope of the heartbeats (the host time at which the
 * emulation was at a cycle, on its real-time track). The headroom of the
 * heartbeats (play time minus arrival time) is held at L by a trim: up at
 * once when writes come close to late (under a floor, or short at all in an
 * epoch's first second, or short by more than 3 ms for 300 ms: time lost
 * for good), up slowly when it is short by less in both headroom buckets
 * (drift; a dip the emulation catches up from moves nothing), down slowly
 * when there is more than enough (2,000 ppm; 5,000 until the trim first
 * settles). Fillers carry the timeline through
 * stretches without writes, up to the latest heartbeat.
 *
 * Low-latency mode: writes closer than the gap form a burst on a timeline
 * of its own, sent as soon as the heartbeat passes its end.
 *
 * Either way: a gate (device ready, epoch begun, heartbeat live and fresh)
 * decides whether anything plays; when it shuts the unit's queue is aborted
 * and the chips silenced, and a new BEGIN is asked for.
 */

#ifndef HSUSB_SCHED_H
#define HSUSB_SCHED_H

#include <stddef.h>
#include <stdint.h>

#include "hsusb.h"
#include "hsusb_device.h"
#include "hsusb_ring.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief  Where the scheduler's log lines go (called on its thread) */
typedef void (*hsusb_sched_log_fn_t)(void *context, int level, const char *text);

typedef struct hsusb_sched_stats_s {
    uint64_t writes;            /**< writes handed to the device */
    uint64_t late_writes;
    uint64_t underruns;         /**< the unit ran dry while the emulation ran */
    uint64_t stalls;            /**< ... while the emulation stood still (no heartbeat) */
    uint64_t dropped;           /**< writes dropped (no socket, outside an epoch, halted) */
    uint64_t epochs;            /**< timelines started */
    uint64_t halts;             /**< aborts with silence */
    uint64_t stuck_restarts;
    uint64_t trim_steps;        /**< immediate steps up of the timeline */
    int64_t trim_cycles;        /**< the trim applied so far in this epoch */
    int64_t queue_us;           /**< what the unit holds */
    int64_t headroom_us;        /**< smallest headroom of the last second */
    int64_t worst_headroom_us;  /**< smallest since the epoch began */
} hsusb_sched_stats_t;

typedef struct hsusb_sched_s hsusb_sched_t;

hsusb_sched_t *hsusb_sched_create(hsusb_sched_log_fn_t log, void *log_context);
void hsusb_sched_destroy(hsusb_sched_t *s);

/** \brief  Apply the configuration's timing part (map, clocks, pitch, mode,
 *          latency, gap)
 *
 * When anything that changes what plays differs, the unit is halted and a
 * BEGIN is asked for. The device isn't touched outside a tick: a halt is
 * carried out by the next hsusb_sched_tick().
 */
void hsusb_sched_configure(hsusb_sched_t *s, const hsusb_config_t *cfg);

/** \brief  A device has just been opened: its sockets in \a socket_mask were
 *          reset with $18 = 0 by the open sequence. A BEGIN is asked for. */
void hsusb_sched_attach(hsusb_sched_t *s, hsusb_device_t *dev, unsigned socket_mask);

/** \brief  The device is going away (closed, unplugged, failed) */
void hsusb_sched_detach(hsusb_sched_t *s);

/** \brief  Drain the ring, play, keep the unit fed
 *
 * \param[in]   now_ns  the host's time (hsusb_time_ns(), or the tests')
 *
 * \return  HSUSB_OK, or the device's failure (HSUSB_GONE, HSUSB_FAILED,
 *          HSUSB_IN_USE): the caller then closes the device and detaches
 */
hsusb_result_t hsusb_sched_tick(hsusb_sched_t *s, int64_t now_ns, hsusb_ring_t *ring);

/** \brief  When the next tick is due (2 ms while playing, 10 ms while
 *          halted, 50 ms with nothing to do) */
int64_t hsusb_sched_next_wake_ns(const hsusb_sched_t *s);

/** \brief  Abort and silence every socket of the open mask with $18 = 0,
 *          and send it all (the close and the shutdown)
 */
hsusb_result_t hsusb_sched_quiesce(hsusb_sched_t *s, int64_t now_ns);

/** \brief  Whether a BEGIN is wanted; reading clears nothing (the producer
 *          clears it by pushing a BEGIN) */
uint32_t *hsusb_sched_begin_owed_flag(hsusb_sched_t *s);

/** \brief  Whether a timeline plays now */
int hsusb_sched_playing(const hsusb_sched_t *s);

const hsusb_sched_stats_t *hsusb_sched_stats(const hsusb_sched_t *s);

#ifdef __cplusplus
}
#endif

#endif
