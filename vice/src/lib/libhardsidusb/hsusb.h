/*
 * hsusb.h - libhardsidusb, the public API.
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

/** \file   hsusb.h
 * \brief   libhardsidusb: real SID chips in HardSID USB units (4U, UPlay,
 *          Uno), driven directly over USB
 *
 * No vendor driver: IOKit on macOS, libusb on Linux (with a udev rule) and
 * on Windows (WinUSB bound with Zadig).
 *
 * The library runs one service thread that does all of the USB I/O. A
 * program (the "producer", e.g. an emulator's CPU thread) hands it register
 * writes stamped with the emulated cycle, and a heartbeat that ties the
 * emulated clock to the host's. The library plays each write at its exact
 * cycle, a set latency behind the emulation ("timeline" mode), or as soon as
 * a burst of writes is complete ("low latency" mode).
 *
 * The producer side (hsusb_write, hsusb_clock, hsusb_begin, hsusb_stop,
 * hsusb_begin_owed, hsusb_log_next) must be called from one thread at a
 * time and never blocks on USB. The rest may be called from any thread.
 *
 * Writes are grouped in epochs. hsusb_begin() starts one with the register
 * image of every SID at that cycle; it is needed at the start, after any
 * jump of the emulated clock (reset, snapshot), and whenever
 * hsusb_begin_owed() says so (after a pause, an underrun, a reopen of the
 * unit, a configuration change). Writes outside an epoch are dropped.
 */

#ifndef HSUSB_H
#define HSUSB_H

#include <stddef.h>
#include <stdint.h>

#include "hsusb_adapter.h"
#include "hsusb_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HSUSB_VERSION_STRING "1.0.0"

typedef struct hsusb_s hsusb_t;

/* ------------------------------------------------------------------------ */
/* Configuration */

typedef enum hsusb_timing_e {
    /** Every write at its emulated cycle, latency_ms behind the emulation,
     *  with drift trim: cycle-exact. */
    HSUSB_TIMING_TIMELINE = 0,
    /** Writes closer than gap_cycles form a burst, timed exactly inside; a
     *  burst goes out as soon as it is complete. Lowest latency; the timing
     *  between bursts follows the host. */
    HSUSB_TIMING_LOW_LATENCY
} hsusb_timing_t;

/** No socket: the SID isn't played */
#define HSUSB_SOCKET_NONE   0xFF

#define HSUSB_MIN_LATENCY_MS     10
#define HSUSB_MAX_LATENCY_MS    200
#define HSUSB_DEFAULT_LATENCY_MS 40
#define HSUSB_DEFAULT_GAP_CYCLES 1000

typedef struct hsusb_config_s {
    /** 0: leave the unit alone (closed). */
    int active;
    /** USB location of the unit ("1-2.3"); "" or "auto": the first found */
    char location[32];
    /** VICE SID n plays on socket sid_socket[n] (0-3), or HSUSB_SOCKET_NONE */
    uint8_t sid_socket[HSUSB_MAX_CHIPS];
    /** The sockets that hold a chip (bit n: socket n): these are reset at
     *  the open and silenced at the close. 0 means "sid_socket's sockets". */
    unsigned socket_mask;
    /** The machine's clock in Hz, as num / den (VICE: cycles_per_sec / 1) */
    uint64_t clock_num;
    uint64_t clock_den;
    /** The unit's clock against 1 MHz, -2000 to 2000 ppm (0 nominal) */
    int clock_ppm;
    hsusb_pitch_t pitch;
    hsusb_timing_t timing;
    /** Timeline mode: how far behind the emulation the unit plays */
    unsigned latency_ms;
    /** Low-latency mode: a gap longer than this many machine cycles ends a
     *  burst */
    unsigned gap_cycles;
} hsusb_config_t;

/** \brief  A configuration with the defaults (inactive, PAL, sockets 1-4
 *          for SIDs 1-4, corrected pitch, timeline mode, 40 ms) */
void hsusb_config_init(hsusb_config_t *cfg);

/* ------------------------------------------------------------------------ */
/* Status */

typedef enum hsusb_state_e {
    HSUSB_STATE_INACTIVE = 0,   /**< not configured to play */
    HSUSB_STATE_NOT_CONNECTED,  /**< no unit found (looked for every 2 s) */
    HSUSB_STATE_IN_USE,         /**< another program has the unit */
    HSUSB_STATE_FAILED,         /**< the unit failed; see the log */
    HSUSB_STATE_OPENING,
    HSUSB_STATE_READY,          /**< open, nothing to play */
    HSUSB_STATE_PLAYING
} hsusb_state_t;

const char *hsusb_state_name(hsusb_state_t state);

typedef struct hsusb_status_s {
    hsusb_state_t state;
    hsusb_model_t model;
    char location[32];
    char text[160];             /**< one line for a UI: what is happening */
    uint64_t writes;            /**< writes sent to the unit */
    uint64_t late_writes;
    uint64_t underruns;         /**< the unit ran dry while the emulation ran */
    uint64_t stalls;            /**< the emulation stood still longer than the queue */
    uint64_t dropped;           /**< writes dropped (no socket, ring full) */
    uint64_t epochs;
    int64_t queue_us;           /**< what the unit holds, in time */
    int64_t headroom_us;        /**< timeline mode: the smallest headroom of the last second */
} hsusb_status_t;

/* ------------------------------------------------------------------------ */
/* Life */

/** \brief  Make the library's state and start its service thread
 *
 * Opens nothing until hsusb_set_config() gives an active configuration.
 *
 * \return  NULL when the thread can't be started
 */
hsusb_t *hsusb_create(void);

/** \brief  Silence every socket with $18 = 0, wait for the unit's queue (at
 *          most \a budget_ms), close the unit, end the thread and free
 */
void hsusb_destroy(hsusb_t *h, unsigned budget_ms);

/** \brief  Apply a configuration (any thread)
 *
 * A change of unit, sockets, clock or pitch silences the unit and asks for
 * a new epoch (hsusb_begin_owed()). Inactive closes the unit (after the
 * silence).
 */
void hsusb_set_config(hsusb_t *h, const hsusb_config_t *cfg);

void hsusb_get_status(hsusb_t *h, hsusb_status_t *out);

/* ------------------------------------------------------------------------ */
/* Finding units */

typedef struct hsusb_unit_info_s {
    hsusb_model_t model;
    char location[32];
    char name[48];              /**< "HardSID 4U at 0-1.2" */
} hsusb_unit_info_t;

/** \brief  The units plugged in; opens nothing (any thread)
 *
 * \return  how many there are (only \a max are filled), -1 on an error
 */
int hsusb_list(hsusb_unit_info_t *out, int max);

/* ------------------------------------------------------------------------ */
/* Producer side: one thread at a time, never blocks on USB */

/** \brief  Monotonic host time in ns, the clock hsusb_clock() wants */
int64_t hsusb_now_ns(void);

/** \brief  A register write of SID \a sid (0-9) at emulated \a cycle
 *
 * $19-$1F are ignored. Cycles must not go back within an epoch (a write
 * earlier than the one before is played as soon as possible).
 *
 * \return  1 when queued; 0 when dropped (no epoch, no socket, ring full)
 */
int hsusb_write(hsusb_t *h, unsigned sid, uint64_t cycle, unsigned reg, unsigned value);

/** \brief  The heartbeat: the emulation is at \a cycle at host time
 *          \a host_ns (hsusb_now_ns()); \a live is 0 while it doesn't run in
 *          real time (paused, warp, a menu)
 *
 * Call it at least every few ms of emulated time (VICE: about every 1,000
 * cycles). When it stops coming for max(50 ms, latency), the unit is
 * silenced as for live = 0.
 */
void hsusb_clock(hsusb_t *h, uint64_t cycle, int64_t host_ns, int live);

/** \brief  Start an epoch at \a cycle with the registers of \a sids SIDs
 *          (\a image[sid][reg], $00-$18)
 *
 * What sounds is silenced, then the image is written to the chips (control
 * registers last) and the writes that follow play from there.
 *
 * \return  1 when queued; 0 when the ring has no room (try again later)
 */
int hsusb_begin(hsusb_t *h, uint64_t cycle, unsigned sids,
                const uint8_t (*image)[HSUSB_SID_REGISTERS]);

/** \brief  End the epoch: the unit is silenced, and writes are dropped until
 *          the next hsusb_begin() */
void hsusb_stop(hsusb_t *h);

/** \brief  The library wants a new hsusb_begin() (after a pause, an
 *          underrun, a reopen or a configuration change) */
int hsusb_begin_owed(hsusb_t *h);

/* ------------------------------------------------------------------------ */
/* Logging: the service thread never calls out; its lines wait here */

#define HSUSB_LOG_ERROR     0
#define HSUSB_LOG_WARNING   1
#define HSUSB_LOG_INFO      2
#define HSUSB_LOG_DEBUG     3

/** \brief  Take the oldest log line waiting
 *
 * \return  1 with \a level and \a buf filled, 0 when there is none
 */
int hsusb_log_next(hsusb_t *h, int *level, char *buf, size_t size);

/** \brief  Whether debug lines are kept (off by default) */
void hsusb_log_set_debug(hsusb_t *h, int enabled);

#ifdef __cplusplus
}
#endif

#endif
