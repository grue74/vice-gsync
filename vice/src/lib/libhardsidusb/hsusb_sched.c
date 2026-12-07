/*
 * hsusb_sched.c - The scheduler: emulated writes onto the unit's timeline.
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

/** \file   hsusb_sched.c
 * \brief   The scheduler (see hsusb_sched.h and HARDSID-USB-DESIGN.md §4-6)
 *
 * Terms:
 * - X: device cycles, counted like the device's own counters (cumulative
 *   since the open). x_sent is what the device has taken from us; est_x is
 *   where the unit is by the reckoning, at host time est_ns.
 * - An epoch: from a BEGIN at machine cycle c0. Its timeline puts c0 at
 *   device cycle base_x, and a cycle c at
 *   base_x + adapter(c - c0) + trim.
 * - track(c): the host time at which the emulation was at c on its
 *   real-time track; track(c0) is the BEGIN's own stamp, corrected by the
 *   headroom control. The unit plays c at track(c) + L.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hsusb_platform.h"
#include "hsusb_sched.h"
#include "hsusb_sequences.h"

/* ------------------------------------------------------------------------ */
/* Tuning */

#define BACKLOG_CAPACITY    65536       /* records; a power of two */
#define OUTBOX_CAPACITY     4096        /* ops */
#define DRAIN_CHUNK         1024

#define TICK_PLAYING_NS     2000000LL
#define TICK_HELD_NS        10000000LL
#define TICK_IDLE_NS        50000000LL

#define STALE_MIN_NS        50000000LL  /* no heartbeat this long: gate shuts */
#define PRIME_DELAY_CYCLES  4           /* the throwaway first delay (04 EE) */
#define TRIM_DEADBAND_NS    1000000LL   /* headroom within L +- 1 ms: left alone */
#define TRIM_SLEW_PPM       2000        /* up or down by at most this much of the time passed */
#define TRIM_FAST_SLEW_PPM  5000        /* ... until an epoch's trim first settles */
#define TRIM_FAST_NS        8000000000LL /* ... but no longer than this */
#define TRIM_ACQUIRE_NS     1000000000LL /* an epoch's start: any shortfall steps */
#define TRIM_FLOOR_MARGIN_NS 4000000LL  /* over a package span: a tick, the transfer, a wake-up */
#define TRIM_BUDGET_MAX_NS  200000LL
#define TRIM_STEP_MAX       50000       /* the most one op's delay grows by */
#define HEADROOM_BUCKET_NS  500000000LL /* the window is one to two buckets */
#define RECENT_BUCKETS      4           /* the recent headroom: short buckets ... */
#define RECENT_BUCKET_NS    100000000LL /* ... of 100 ms, all four short: no dip */
#define TRIM_LOSS_NS        2000000LL   /* short this much past the deadband for all of them: lost time, stepped */
#define STUCK_NS            1000000000LL
#define WEDGED_US           500000LL
#define TROUBLE_LOG_NS      1000000000LL

/* The reckoning: buckets of the best lower bound of the unit's position */
#define RECKON_BUCKETS      64
#define RECKON_BUCKET_NS    500000000LL
#define RECKON_ENVELOPE     4           /* buckets the estimate is taken from */
#define RECKON_RATE_MIN_NS  4000000000LL /* history needed to measure the rate */

/* An outbox entry that isn't an op: send the open package now. */
#define OP_FLUSH_MARK       0x80

#define HEADROOM_NONE       INT64_MAX

/** \brief  One lower bound of the unit's position: at host time t_ns it was
 *          at least at cycle x */
typedef struct reckon_obs_s {
    int64_t t_ns;
    uint64_t x;
    int valid;
} reckon_obs_t;

/* ------------------------------------------------------------------------ */

struct hsusb_sched_s {
    hsusb_sched_log_fn_t log;
    void *log_context;

    /* configuration */
    int have_config;
    hsusb_config_t config;
    uint8_t map[HSUSB_MAX_CHIPS];
    uint64_t device_millihz;
    int64_t latency_ns;
    int64_t span_cycles;
    hsusb_adapter_t adapter;

    /* the device */
    hsusb_device_t *dev;
    unsigned socket_mask;
    uint32_t begin_owed;
    int halt_requested;
    int halt_pending;               /* a halt's abort or silence didn't get through */

    /* records drained but not handled yet */
    hsusb_record_t *backlog;
    size_t backlog_head;            /* next to handle */
    size_t backlog_count;

    /* ops made but not taken by the device */
    hsusb_op_t outbox[OUTBOX_CAPACITY];
    size_t outbox_head;
    size_t outbox_count;
    uint64_t outbox_cycles;

    /* the device's timeline */
    uint64_t x_sent;
    uint64_t est_x;
    int64_t est_ns;
    uint64_t status_serial;
    /* The unit's position: lower bounds from the status reads, the best of
     * each bucket kept (see reckon_observe()) */
    reckon_obs_t obs_cur;
    reckon_obs_t obs[RECKON_BUCKETS];
    unsigned obs_count;             /* buckets kept, newest last */
    int64_t obs_bucket_ns;
    double rate;                    /* the unit's cycles per ns, as measured */
    double nominal_rate;
    uint64_t last_cycles_sent;
    int64_t last_progress_ns;

    /* the epoch */
    int epoch_live;                 /* a BEGIN seen, no halt or stop since */
    int collecting;                 /* IMAGE records still to come */
    int need_prime;
    int primed;
    uint64_t c0;
    int64_t begin_ns;
    unsigned image_sids;
    uint8_t image[HSUSB_MAX_CHIPS][HSUSB_SID_REGISTERS];
    int64_t epoch_start_ns;
    uint64_t base_x;
    int64_t track_ns0;
    int64_t trim_total;
    int64_t trim_pending;
    int64_t trim_budget_ns;
    int64_t last_trim_ns;
    int64_t hmin_cur;               /* headroom minus trim, this bucket */
    int64_t hmin_prev;
    int64_t recent[RECENT_BUCKETS]; /* headroom minus trim, short buckets */
    int recent_index;
    int64_t recent_start_ns;
    int trim_converged;             /* the trim has settled once this epoch */
    int64_t bucket_start_ns;
    int warned_unmapped;

    /* low-latency mode */
    int in_burst;
    uint64_t last_write_cycle;

    /* the latest heartbeat */
    int have_heartbeat;
    uint64_t hb_cycle;
    int64_t hb_ns;
    int hb_live;

    /* what each socket's chip last got */
    uint8_t chip[HSUSB_MAX_SOCKETS][HSUSB_SID_REGISTERS];
    int chip_silent[HSUSB_MAX_SOCKETS];

    /* status and the log */
    hsusb_sched_stats_t stats;
    hsusb_sched_stats_t logged;
    int64_t last_trouble_ns;
    int64_t last_health_ns;
    int64_t now_ns;
};

/* ------------------------------------------------------------------------ */
/* Small helpers */

static void sched_log(hsusb_sched_t *s, int level, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;

static void sched_log(hsusb_sched_t *s, int level, const char *fmt, ...)
{
    char text[256];
    va_list ap;

    if (s->log == NULL) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    s->log(s->log_context, level, text);
}

static int64_t i64min(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

static int64_t i64max(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

/* Device cycles of a host time span, and back (devHz = millihz / 1000). */
static int64_t ns_to_cycles(const hsusb_sched_t *s, int64_t ns)
{
    /* ns x mHz / 1e12, in two steps to stay inside 64 bits for spans up to
     * hours */
    int64_t whole = ns / 1000000;           /* ms */
    int64_t rest = ns % 1000000;
    return whole * (int64_t)s->device_millihz / 1000000
           + rest * (int64_t)s->device_millihz / 1000000000000LL;
}

static int64_t cycles_to_ns(const hsusb_sched_t *s, int64_t cycles)
{
    /* cycles x 1e12 / mHz; a double is exact to the ns for 100 days */
    return (int64_t)((double)cycles * 1e12 / (double)s->device_millihz);
}

static int timeline_mode(const hsusb_sched_t *s)
{
    return s->config.timing == HSUSB_TIMING_TIMELINE;
}

static int64_t stale_ns(const hsusb_sched_t *s)
{
    return i64max(STALE_MIN_NS, s->latency_ns);
}

static uint64_t device_cycles_sent(const hsusb_sched_t *s)
{
    return s->dev != NULL ? hsusb_device_cycles_sent(s->dev) : 0;
}

/* ------------------------------------------------------------------------ */
/* The outbox */

static size_t outbox_room(const hsusb_sched_t *s)
{
    return OUTBOX_CAPACITY - s->outbox_count;
}

static void outbox_push(hsusb_sched_t *s, const hsusb_op_t *op)
{
    size_t at;

    if (s->outbox_count == OUTBOX_CAPACITY) {
        return;     /* callers check the room first */
    }
    at = (s->outbox_head + s->outbox_count) % OUTBOX_CAPACITY;
    s->outbox[at] = *op;
    s->outbox_count++;
    if (!(op->flags & OP_FLUSH_MARK)) {
        s->outbox_cycles += op->delay;
    }
}

static void outbox_push_flush(hsusb_sched_t *s)
{
    hsusb_op_t mark;

    memset(&mark, 0, sizeof mark);
    mark.flags = OP_FLUSH_MARK;
    outbox_push(s, &mark);
}

static void outbox_clear(hsusb_sched_t *s)
{
    s->outbox_head = 0;
    s->outbox_count = 0;
    s->outbox_cycles = 0;
}

/* Note what an op does to its socket's chip. */
static void account_op(hsusb_sched_t *s, const hsusb_op_t *op)
{
    if ((op->flags & HSUSB_OP_WRITE) && !(op->flags & HSUSB_OP_CONTROL)
        && op->socket < HSUSB_MAX_SOCKETS && op->reg <= HSUSB_LAST_REGISTER) {
        s->chip[op->socket][op->reg] = op->value;
        s->chip_silent[op->socket] = 0;
    }
}

/* ------------------------------------------------------------------------ */
/* The reckoning: where the unit is */

/* The unit executes its queue at a constant rate (its crystal) while it
 * isn't empty. A status read tells where the executing package began, so at
 * the read's time the unit was at least there: a lower bound. Carried on at
 * the unit's rate, every bound stays a lower bound, and the latest of them
 * (the "envelope") is within the shortest time between a package's start
 * and a read: well under a millisecond over a second of reads, against a
 * package's 4-15 ms for any one read. The rate itself is measured from
 * bounds seconds apart, so a unit that runs a little fast or slow is
 * followed. When the unit runs empty, the bounds of before don't carry on:
 * they are forgotten (the rate is kept). */

static void reckon_reset(hsusb_sched_t *s)
{
    s->obs_cur.valid = 0;
    s->obs_count = 0;
    s->obs_bucket_ns = 0;
}

/* Take a fresh status read as a bound, and close buckets. */
static void reckon_observe(hsusb_sched_t *s, int64_t now)
{
    uint64_t serial;
    reckon_obs_t o;

    if (s->dev == NULL) {
        return;
    }
    if (s->obs_bucket_ns == 0) {
        s->obs_bucket_ns = now;
    }
    serial = hsusb_device_status_serial(s->dev);
    if (serial != s->status_serial) {
        s->status_serial = serial;
        o.t_ns = hsusb_device_status_us(s->dev) * 1000;
        o.x = hsusb_device_position(s->dev);
        o.valid = 1;
        /* the better of two bounds is the one further on, at one time */
        if (!s->obs_cur.valid
            || (double)o.x - (double)(o.t_ns - s->obs_cur.t_ns) * s->rate
               > (double)s->obs_cur.x) {
            s->obs_cur = o;
        }
    }
    if (now - s->obs_bucket_ns >= RECKON_BUCKET_NS) {
        s->obs_bucket_ns = now;
        if (s->obs_cur.valid) {
            if (s->obs_count == RECKON_BUCKETS) {
                memmove(&s->obs[0], &s->obs[1], sizeof s->obs[0] * (RECKON_BUCKETS - 1));
                s->obs_count--;
            }
            s->obs[s->obs_count++] = s->obs_cur;
            s->obs_cur.valid = 0;
        }
        /* the rate, from the oldest and the newest bucket */
        if (s->obs_count >= 2
            && s->obs[s->obs_count - 1].t_ns - s->obs[0].t_ns >= RECKON_RATE_MIN_NS) {
            const reckon_obs_t *a = &s->obs[0];
            const reckon_obs_t *b = &s->obs[s->obs_count - 1];
            double rate = (double)(b->x - a->x) / (double)(b->t_ns - a->t_ns);
            double lo = s->nominal_rate * (1.0 - 2000e-6);
            double hi = s->nominal_rate * (1.0 + 2000e-6);
            if (rate >= lo && rate <= hi) {
                s->rate = rate;
            }
        }
    }
}

/* Where the unit is now: the best bound carried on to now, never past what
 * it was sent. */
static void reckon_estimate(hsusb_sched_t *s, int64_t now)
{
    uint64_t sent = device_cycles_sent(s);
    double best = -1.0;
    unsigned i;
    unsigned from = s->obs_count > RECKON_ENVELOPE ? s->obs_count - RECKON_ENVELOPE : 0;

    for (i = from; i < s->obs_count; i++) {
        double v = (double)s->obs[i].x + (double)(now - s->obs[i].t_ns) * s->rate;
        if (v > best) {
            best = v;
        }
    }
    if (s->obs_cur.valid) {
        double v = (double)s->obs_cur.x + (double)(now - s->obs_cur.t_ns) * s->rate;
        if (v > best) {
            best = v;
        }
    }
    s->est_ns = now;
    if (best < 0) {
        /* no bound yet: the last reading */
        if (s->dev != NULL && hsusb_device_position(s->dev) > s->est_x) {
            s->est_x = hsusb_device_position(s->dev);
        }
    } else if (best >= (double)sent) {
        /* the unit has run empty by the reckoning: what was known before
           doesn't carry on */
        s->est_x = sent;
        reckon_reset(s);
    } else {
        uint64_t x = (uint64_t)best;
        if (x > s->est_x) {
            s->est_x = x;   /* never back */
        }
    }
    if (s->est_x > sent) {
        s->est_x = sent;
    }
}

static void advance_reckoning(hsusb_sched_t *s, int64_t now)
{
    reckon_observe(s, now);
    reckon_estimate(s, now);
}

static void correct_reckoning(hsusb_sched_t *s, int64_t now)
{
    reckon_observe(s, now);
    reckon_estimate(s, now);
}

/* The device cycle of machine cycle \a cycle in this epoch: from where the
 * adapter stands (its exact position, remainder carried), plus or minus the
 * short way to \a cycle. Cheap however long the epoch has run. */
static uint64_t x_of_cycle(const hsusb_sched_t *s, uint64_t cycle)
{
    uint64_t ideal = hsusb_adapter_ideal(&s->adapter);
    uint64_t at = s->adapter.last_cycle;
    int64_t x;

    if (cycle >= at) {
        x = (int64_t)(ideal + hsusb_adapter_device_cycles(&s->adapter, cycle - at));
    } else {
        uint64_t back = hsusb_adapter_device_cycles(&s->adapter, at - cycle);
        x = back > ideal ? 0 : (int64_t)(ideal - back);
    }
    return (uint64_t)((int64_t)s->base_x + x + s->trim_total + s->trim_pending);
}

/* Host time at which the unit reaches device cycle x. */
static int64_t play_ns_of_x(const hsusb_sched_t *s, uint64_t x)
{
    int64_t ahead = (int64_t)x - (int64_t)s->est_x;
    return s->est_ns + cycles_to_ns(s, ahead);
}

/* ------------------------------------------------------------------------ */
/* Halting */

/* Drop what the unit hasn't played and silence the chips that may sound.
 * Leaves the epoch as it is. */
static hsusb_result_t halt_device(hsusb_sched_t *s, int zero_volume, unsigned extra_mask)
{
    hsusb_socket_state_t sockets[HSUSB_MAX_SOCKETS];
    hsusb_sequence_t seq;
    size_t count = 0;
    unsigned socket;
    size_t i;
    hsusb_result_t result = HSUSB_OK;

    outbox_clear(s);
    s->primed = 0;
    s->in_burst = 0;
    if (s->dev == NULL) {
        return HSUSB_OK;
    }
    if (hsusb_device_has_unsent(s->dev) || s->est_x < device_cycles_sent(s)) {
        result = hsusb_device_abort(s->dev);
        /* whatever the abort did, the device dropped what it hadn't sent */
        s->x_sent = device_cycles_sent(s) + hsusb_device_unsent_cycles(s->dev);
        if (result == HSUSB_TIMEOUT || result == HSUSB_BUSY) {
            /* a USB hiccup: the halt is tried again at the next tick (the
               silence must not be lost: a note would drone on) */
            s->halt_pending = 1;
            return HSUSB_OK;
        }
        if (result != HSUSB_OK) {
            return result;
        }
        s->stats.halts++;
        s->x_sent = device_cycles_sent(s);
        s->est_x = hsusb_device_position(s->dev);
        s->status_serial = hsusb_device_status_serial(s->dev);
        s->last_cycles_sent = s->x_sent;
        reckon_reset(s);
    }
    s->halt_pending = 0;
    for (socket = 0; socket < HSUSB_MAX_SOCKETS; socket++) {
        unsigned bit = 1u << socket;
        if (!((s->socket_mask | extra_mask) & bit)) {
            continue;
        }
        if (s->chip_silent[socket] && !(extra_mask & bit)) {
            continue;
        }
        sockets[count] = hsusb_socket_state_from_image(socket, s->chip[socket]);
        sockets[count].silent = 0;
        count++;
    }
    if (count > 0) {
        hsusb_silence_sequence(sockets, count, zero_volume, &seq);
        for (i = 0; i < seq.size; i++) {
            outbox_push(s, &seq.ops[i]);
        }
        outbox_push_flush(s);
        for (i = 0; i < count; i++) {
            socket = sockets[i].socket;
            memset(s->chip[socket], 0, 0x15);   /* voices: what the silence leaves */
            s->chip_silent[socket] = 1;
            if (zero_volume) {
                s->chip[socket][0x18] = 0;
            }
        }
    }
    return HSUSB_OK;
}

static void drop_backlog(hsusb_sched_t *s)
{
    size_t i;

    for (i = 0; i < s->backlog_count; i++) {
        const hsusb_record_t *r = &s->backlog[(s->backlog_head + i) & (BACKLOG_CAPACITY - 1)];
        if (r->kind == HSUSB_RECORD_WRITE) {
            s->stats.dropped++;
        }
    }
    s->backlog_head = 0;
    s->backlog_count = 0;
}

/* The gate shut (pause, stale heartbeat, a configuration change, an
 * overflow): halt, end the epoch, ask for a new BEGIN. */
static hsusb_result_t close_gate(hsusb_sched_t *s, const char *why)
{
    hsusb_result_t result;

    if (s->epoch_live || s->primed) {
        sched_log(s, HSUSB_LOG_DEBUG, "halt: %s", why);
    }
    result = halt_device(s, 0, 0);

    s->epoch_live = 0;
    s->need_prime = 0;
    s->collecting = 0;
    drop_backlog(s);
    hsusb_atomic_store32(&s->begin_owed, 1);
    return result;
}

/* ------------------------------------------------------------------------ */
/* Ops with the trim */

/* Apply the pending trim to an op the adapter made: a positive trim adds
 * delay (at most TRIM_STEP_MAX an op), a negative one cuts it, never under
 * the write gap for a write. */
static void apply_trim(hsusb_sched_t *s, hsusb_op_t *op)
{
    if (s->trim_pending > 0) {
        int64_t add = i64min(s->trim_pending, TRIM_STEP_MAX);
        if ((uint64_t)op->delay + (uint64_t)add > 0xFFFFFFFFULL) {
            return;
        }
        if ((op->flags & HSUSB_OP_WRITE) && op->delay == 0 && add < HSUSB_MIN_WRITE_GAP) {
            return;     /* a zero delay only grows to the gap or more */
        }
        op->delay += (uint32_t)add;
        s->trim_pending -= add;
        s->trim_total += add;
    } else if (s->trim_pending < 0) {
        int64_t floor = (op->flags & HSUSB_OP_WRITE) ? HSUSB_MIN_WRITE_GAP : 0;
        int64_t room = (int64_t)op->delay - floor;
        int64_t cut;
        if (room <= 0) {
            return;
        }
        cut = i64min(-s->trim_pending, room);
        op->delay -= (uint32_t)cut;
        s->trim_pending += cut;
        s->trim_total -= cut;
    }
}

static void push_adapter_op(hsusb_sched_t *s, hsusb_op_t *op)
{
    if (timeline_mode(s)) {
        apply_trim(s, op);
    }
    if (!(op->flags & HSUSB_OP_WRITE) && op->delay == 0) {
        return;
    }
    outbox_push(s, op);
}

/* ------------------------------------------------------------------------ */
/* The epoch's start */

static int socket_of(const hsusb_sched_t *s, unsigned sid)
{
    if (sid >= HSUSB_MAX_CHIPS || s->map[sid] >= HSUSB_MAX_SOCKETS) {
        return -1;
    }
    return s->map[sid];
}

/* The image of every SID on its socket: frequencies (high, then low),
 * the other registers, and the control registers last, so a voice gets its
 * gate after the rest is in place. */
static void push_restore(hsusb_sched_t *s)
{
    static const uint8_t controls[3] = { 0x04, 0x0B, 0x12 };
    hsusb_op_t ops[HSUSB_MAX_OPS_PER_WRITE];
    unsigned sid;
    unsigned reg;
    unsigned voice;
    size_t n;
    size_t i;

    for (sid = 0; sid < s->image_sids; sid++) {
        int socket = socket_of(s, sid);
        if (socket < 0) {
            continue;
        }
        for (voice = 0; voice < 3; voice++) {
            unsigned base = voice * 7;
            n = hsusb_adapter_write(&s->adapter, s->c0, sid, (unsigned)socket, base + 1,
                                    s->image[sid][base + 1], ops);
            for (i = 0; i < n; i++) {
                push_adapter_op(s, &ops[i]);
            }
            n = hsusb_adapter_write(&s->adapter, s->c0, sid, (unsigned)socket, base,
                                    s->image[sid][base], ops);
            for (i = 0; i < n; i++) {
                push_adapter_op(s, &ops[i]);
            }
        }
        for (reg = 0; reg <= HSUSB_LAST_REGISTER; reg++) {
            unsigned in_voice = reg < 0x15 ? reg % 7 : 7;
            if (in_voice == 0 || in_voice == 1 || in_voice == 4) {
                continue;   /* frequency done, control below */
            }
            n = hsusb_adapter_write(&s->adapter, s->c0, sid, (unsigned)socket, reg,
                                    s->image[sid][reg], ops);
            for (i = 0; i < n; i++) {
                push_adapter_op(s, &ops[i]);
            }
        }
    }
    for (sid = 0; sid < s->image_sids; sid++) {
        int socket = socket_of(s, sid);
        if (socket < 0) {
            continue;
        }
        for (i = 0; i < 3; i++) {
            n = hsusb_adapter_write(&s->adapter, s->c0, sid, (unsigned)socket, controls[i],
                                    s->image[sid][controls[i]], ops);
            for (voice = 0; voice < n; voice++) {
                push_adapter_op(s, &ops[voice]);
            }
        }
    }
}

static void reset_headroom(hsusb_sched_t *s, int64_t now)
{
    int i;

    s->hmin_cur = HEADROOM_NONE;
    s->hmin_prev = HEADROOM_NONE;
    s->bucket_start_ns = now;
    for (i = 0; i < RECENT_BUCKETS; i++) {
        s->recent[i] = HEADROOM_NONE;
    }
    s->recent_index = 0;
    s->recent_start_ns = now;
    s->stats.headroom_us = 0;
    s->stats.worst_headroom_us = 0;
}

/* Restore ops the restore makes at most: 25 registers, two ops for each
 * frequency byte, per SID, and a few more. */
#define PRIME_OPS (HSUSB_MAX_CHIPS * (HSUSB_SID_REGISTERS + 6) + 8)

/* Start the timeline of the epoch begun at c0. */
static void prime(hsusb_sched_t *s, int64_t now)
{
    hsusb_op_t op;
    uint64_t x_end;
    int64_t t_end;
    int64_t filler_ns = 0;
    uint64_t filler = 0;
    unsigned sid;

    /* a halt just before may have taken a while (the abort's poll): its
       last status read is the latest time known */
    if (s->dev != NULL && hsusb_device_status_us(s->dev) * 1000 > now) {
        now = hsusb_device_status_us(s->dev) * 1000;
    }
    reckon_estimate(s, now);
    x_end = s->x_sent + s->outbox_cycles;
    t_end = i64max(now, s->est_ns)
            + cycles_to_ns(s, (int64_t)x_end - (int64_t)i64min((int64_t)x_end, (int64_t)s->est_x));

    s->trim_total = 0;
    s->trim_pending = 0;
    s->trim_budget_ns = 0;
    s->last_trim_ns = now;
    s->trim_converged = 0;
    reset_headroom(s, now);

    if (timeline_mode(s)) {
        /* c0 should play at track(c0) + L; the BEGIN's stamp is the first
         * guess at track(c0). When the unit can't get there in time (a
         * silence queued ahead), the track moves later. */
        s->track_ns0 = s->begin_ns;
        filler_ns = s->track_ns0 + s->latency_ns
                    - (t_end + cycles_to_ns(s, PRIME_DELAY_CYCLES + HSUSB_MIN_WRITE_GAP));
        if (filler_ns > 0) {
            filler = (uint64_t)ns_to_cycles(s, filler_ns);
            if (filler < HSUSB_MIN_DELAY) {
                filler = 0;
            }
        } else {
            s->track_ns0 = t_end + cycles_to_ns(s, PRIME_DELAY_CYCLES + HSUSB_MIN_WRITE_GAP)
                           - s->latency_ns;
        }
    }

    /* the throwaway delay (the first after an idle unit may not count), and
       the write gap after a silence or reset that may still be playing */
    op = hsusb_delay_op(PRIME_DELAY_CYCLES + HSUSB_MIN_WRITE_GAP);
    outbox_push(s, &op);
    while (filler > 0) {
        uint32_t part = filler > 0xFFFF0000ULL ? 0xFFFF0000U : (uint32_t)filler;
        op = hsusb_delay_op(part);
        outbox_push(s, &op);
        filler -= part;
    }
    /* c0 falls after everything queued so far */
    s->base_x = s->x_sent + s->outbox_cycles;

    hsusb_adapter_start(&s->adapter, s->c0);
    push_restore(s);
    if (!timeline_mode(s)) {
        outbox_push_flush(s);
    }

    s->primed = 1;
    s->need_prime = 0;
    s->in_burst = 0;
    s->last_write_cycle = s->c0;
    s->epoch_start_ns = now;
    s->warned_unmapped = 0;
    s->stats.epochs++;
    s->last_progress_ns = now;

    {
        char text[160];
        size_t used = 0;
        text[0] = '\0';
        for (sid = 0; sid < s->image_sids && used < sizeof text - 24; sid++) {
            int socket = socket_of(s, sid);
            if (socket >= 0) {
                used += (size_t)snprintf(text + used, sizeof text - used, "%sSID %u on socket %d",
                                         used ? ", " : "", sid + 1, socket + 1);
            }
        }
        sched_log(s, HSUSB_LOG_DEBUG, "epoch at cycle %llu: %s; %s%s (queued ahead %lld us, filler %lld us; est %llu, sent %llu, x_sent %llu, obs %u%s)",
                  (unsigned long long)s->c0, used ? text : "no SID mapped",
                  timeline_mode(s) ? "timeline" : "low latency",
                  filler_ns < 0 ? " (late start)" : "",
                  (long long)((t_end - now) / 1000), (long long)(filler_ns / 1000),
                  (unsigned long long)s->est_x, (unsigned long long)device_cycles_sent(s),
                  (unsigned long long)s->x_sent, s->obs_count, s->obs_cur.valid ? "+cur" : "");
    }
}

/* ------------------------------------------------------------------------ */
/* Records */

static void sample_headroom(hsusb_sched_t *s, uint64_t cycle, int64_t host_ns)
{
    uint64_t x;
    int64_t h;
    int64_t trim_ns;

    if (!s->primed || !timeline_mode(s) || cycle < s->c0) {
        return;
    }
    x = x_of_cycle(s, cycle);
    h = play_ns_of_x(s, x) - host_ns;
    trim_ns = cycles_to_ns(s, s->trim_total + s->trim_pending);
    if (h - trim_ns < s->hmin_cur) {
        s->hmin_cur = h - trim_ns;
    }
    if (h - trim_ns < s->recent[s->recent_index]) {
        s->recent[s->recent_index] = h - trim_ns;
    }
}

static void handle_clock(hsusb_sched_t *s, const hsusb_record_t *r)
{
    hsusb_op_t op;

    s->have_heartbeat = 1;
    s->hb_cycle = r->cycle;
    s->hb_ns = r->host_ns;
    s->hb_live = r->value != 0;
    if (!s->primed || !s->hb_live) {
        return;
    }
    if (timeline_mode(s)) {
        sample_headroom(s, r->cycle, r->host_ns);
        /* the filler: run on through a stretch without writes */
        if (r->cycle > s->c0 && hsusb_adapter_fill(&s->adapter, r->cycle, &op)) {
            push_adapter_op(s, &op);
        }
    } else if (s->in_burst && r->cycle > s->last_write_cycle + s->config.gap_cycles) {
        /* the burst is complete: send it */
        outbox_push_flush(s);
        s->in_burst = 0;
    }
}

static void handle_write(hsusb_sched_t *s, const hsusb_record_t *r)
{
    hsusb_op_t ops[HSUSB_MAX_OPS_PER_WRITE];
    hsusb_op_t op;
    int socket = socket_of(s, r->sid);
    uint64_t cycle = r->cycle < s->c0 ? s->c0 : r->cycle;
    size_t n;
    size_t i;

    if (r->reg > HSUSB_LAST_REGISTER) {
        return;
    }
    if (socket < 0) {
        s->stats.dropped++;
        if (!s->warned_unmapped) {
            s->warned_unmapped = 1;
            sched_log(s, HSUSB_LOG_INFO, "SID %u has no socket: its writes are not played",
                      (unsigned)r->sid + 1);
        }
        return;
    }
    if (!timeline_mode(s)) {
        if (!s->in_burst || cycle > s->last_write_cycle + s->config.gap_cycles) {
            /* a new burst: a timeline of its own from this write */
            if (s->in_burst) {
                outbox_push_flush(s);
            }
            /* the throwaway delay, and the write gap after a burst that may
               still be playing */
            op = hsusb_delay_op(PRIME_DELAY_CYCLES + HSUSB_MIN_WRITE_GAP);
            outbox_push(s, &op);
            hsusb_adapter_rebase(&s->adapter, cycle);
            s->in_burst = 1;
        }
    } else {
        /* late: the unit is already past where this write belongs */
        uint64_t x = x_of_cycle(s, cycle);
        if (x < s->est_x) {
            s->stats.late_writes++;
        }
    }
    s->last_write_cycle = cycle;
    n = hsusb_adapter_write(&s->adapter, cycle, r->sid, (unsigned)socket, r->reg, r->value, ops);
    for (i = 0; i < n; i++) {
        push_adapter_op(s, &ops[i]);
    }
}

/* A BEGIN with its image is complete. */
static hsusb_result_t begin_epoch(hsusb_sched_t *s, int64_t now)
{
    hsusb_result_t result = HSUSB_OK;

    /* Only a timeline that plays is halted: a silence or the open's reset
       still queued plays out, and the new timeline goes behind it. */
    if (s->primed) {
        result = halt_device(s, 0, 0);
    }
    s->epoch_live = 1;
    s->need_prime = 1;
    s->primed = 0;
    s->have_heartbeat = 1;
    s->hb_cycle = s->c0;
    s->hb_ns = s->begin_ns;
    s->hb_live = 1;
    (void)now;
    return result;
}

/* Handle backlog records while there is room; stops at a write that has to
 * wait for the prime. */
static hsusb_result_t handle_backlog(hsusb_sched_t *s, int64_t now)
{
    hsusb_result_t result = HSUSB_OK;

    while (s->backlog_count > 0 && outbox_room(s) > PRIME_OPS) {
        const hsusb_record_t *r = &s->backlog[s->backlog_head];

        switch (r->kind) {
            case HSUSB_RECORD_CLOCK:
                handle_clock(s, r);
                break;
            case HSUSB_RECORD_BEGIN:
                /* what plays is cut now: the new image follows a silence */
                if (s->primed) {
                    result = halt_device(s, 0, 0);
                    if (result != HSUSB_OK) {
                        return result;
                    }
                }
                s->c0 = r->cycle;
                s->begin_ns = r->host_ns;
                s->image_sids = r->value <= HSUSB_MAX_CHIPS ? r->value : HSUSB_MAX_CHIPS;
                memset(s->image, 0, sizeof s->image);
                s->collecting = (int)s->image_sids * HSUSB_SID_REGISTERS;
                s->epoch_live = 0;
                s->primed = 0;
                if (s->collecting == 0) {
                    result = begin_epoch(s, now);
                }
                break;
            case HSUSB_RECORD_IMAGE:
                if (s->collecting > 0) {
                    if (r->sid < HSUSB_MAX_CHIPS && r->reg < HSUSB_SID_REGISTERS) {
                        s->image[r->sid][r->reg] = r->value;
                    }
                    if (--s->collecting == 0) {
                        result = begin_epoch(s, now);
                    }
                }
                break;
            case HSUSB_RECORD_WRITE:
                if (s->epoch_live && !s->primed && s->need_prime) {
                    /* wait for the prime */
                    return result;
                }
                if (!s->primed) {
                    s->stats.dropped++;
                    break;
                }
                handle_write(s, r);
                break;
            case HSUSB_RECORD_STOP:
                result = halt_device(s, 0, 0);
                s->epoch_live = 0;
                s->need_prime = 0;
                break;
            default:
                break;
        }
        s->backlog_head = (s->backlog_head + 1) & (BACKLOG_CAPACITY - 1);
        s->backlog_count--;
        if (result != HSUSB_OK) {
            return result;
        }
        if (s->epoch_live && s->need_prime && !s->primed && s->dev != NULL && s->hb_live) {
            prime(s, now);
        }
    }
    return result;
}

static void drain_ring(hsusb_sched_t *s, hsusb_ring_t *ring)
{
    hsusb_record_t chunk[DRAIN_CHUNK];

    for (;;) {
        size_t room = BACKLOG_CAPACITY - s->backlog_count;
        size_t want = room < DRAIN_CHUNK ? room : DRAIN_CHUNK;
        size_t got;
        size_t i;

        if (want == 0) {
            return;
        }
        got = hsusb_ring_pop(ring, chunk, want);
        for (i = 0; i < got; i++) {
            size_t at = (s->backlog_head + s->backlog_count) & (BACKLOG_CAPACITY - 1);
            s->backlog[at] = chunk[i];
            s->backlog_count++;
        }
        if (got < want) {
            return;
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Feeding the device */

static hsusb_result_t submit_one(hsusb_sched_t *s, const hsusb_op_t *op, size_t *taken)
{
    hsusb_result_t result;

    result = hsusb_device_submit(s->dev, op, 1, taken);
    if (*taken) {
        s->x_sent += op->delay;
        account_op(s, op);
        if (op->flags & HSUSB_OP_WRITE) {
            s->stats.writes++;
        }
    }
    return result;
}

static hsusb_result_t pump(hsusb_sched_t *s, int64_t now)
{
    hsusb_result_t result = HSUSB_OK;

    while (s->outbox_count > 0) {
        hsusb_op_t op = s->outbox[s->outbox_head];
        size_t taken = 0;

        if (op.flags & OP_FLUSH_MARK) {
            result = hsusb_device_flush(s->dev);
            if (result != HSUSB_OK) {
                break;
            }
        } else {
            /* A package spans at most span_cycles of timeline: a long delay
             * is split there, so the unit gets the package in time. */
            uint64_t unsent = hsusb_device_unsent_cycles(s->dev);
            uint64_t floor = (op.flags & HSUSB_OP_WRITE) ? HSUSB_MIN_WRITE_GAP : HSUSB_MIN_DELAY;
            if (s->primed && unsent < (uint64_t)s->span_cycles
                && unsent + op.delay > (uint64_t)s->span_cycles) {
                uint64_t room = (uint64_t)s->span_cycles - unsent;
                if (room >= HSUSB_MIN_DELAY && op.delay - room >= floor) {
                    hsusb_op_t part = hsusb_delay_op((uint32_t)room);
                    result = submit_one(s, &part, &taken);
                    if (taken) {
                        s->outbox[s->outbox_head].delay -= (uint32_t)room;
                        s->outbox_cycles -= room;
                    }
                    if (result != HSUSB_OK) {
                        break;
                    }
                    result = hsusb_device_flush(s->dev);
                    if (result != HSUSB_OK) {
                        break;
                    }
                    continue;
                }
            }
            result = submit_one(s, &op, &taken);
            if (!taken) {
                break;
            }
            s->outbox_cycles -= op.delay;
        }
        s->outbox_head = (s->outbox_head + 1) % OUTBOX_CAPACITY;
        s->outbox_count--;
        if (result != HSUSB_OK) {
            break;
        }
    }
    if (result == HSUSB_BUSY || result == HSUSB_TIMEOUT) {
        return result;
    }
    if (result != HSUSB_OK) {
        return result;
    }

    /* Send the open package when it spans enough, when the unit holds less
     * than a span ahead of it, or when nothing plays (a silence). */
    if (hsusb_device_has_unsent(s->dev)) {
        uint64_t unsent = hsusb_device_unsent_cycles(s->dev);
        uint64_t sent = device_cycles_sent(s);
        uint64_t held = sent > s->est_x ? sent - s->est_x : 0;
        if (!s->primed || unsent >= (uint64_t)s->span_cycles
            || held < (uint64_t)s->span_cycles) {
            result = hsusb_device_flush(s->dev);
        }
    }
    (void)now;
    return result;
}

/* ------------------------------------------------------------------------ */
/* Watching */

static hsusb_result_t check_underrun(hsusb_sched_t *s, int64_t now)
{
    hsusb_status_block_t status;
    hsusb_result_t result;

    if (!s->primed || !timeline_mode(s) || s->dev == NULL) {
        return HSUSB_OK;
    }
    if (s->est_x < device_cycles_sent(s) || hsusb_device_has_unsent(s->dev)
        || s->outbox_count > 0 || device_cycles_sent(s) <= s->base_x) {
        return HSUSB_OK;
    }
    /* dry by the reckoning; the cursors confirm */
    result = hsusb_device_read_status(s->dev, &status);
    if (result != HSUSB_OK) {
        return result;
    }
    correct_reckoning(s, now);
    if (!hsusb_device_queue_empty(s->dev)) {
        return HSUSB_OK;
    }
    /* The unit ran dry: what it played last would sound on (a held note)
       until the next timeline, so the chips are silenced; nothing is queued,
       so there is nothing to abort. When the heartbeat has stopped too, the
       emulation stood still (a window opening, a disk loading, a dialog):
       that is a stall, not a failure to keep the unit fed. */
    if (now - s->hb_ns > s->latency_ns / 2) {
        s->stats.stalls++;
        sched_log(s, HSUSB_LOG_DEBUG, "the emulation stood still for %lld ms: the unit ran dry",
                  (long long)((now - s->hb_ns) / 1000000));
    } else {
        s->stats.underruns++;
        sched_log(s, HSUSB_LOG_DEBUG, "underrun: the unit ran dry while the emulation ran");
    }
    result = halt_device(s, 0, 0);
    s->epoch_live = 0;
    s->need_prime = 0;
    drop_backlog(s);
    hsusb_atomic_store32(&s->begin_owed, 1);
    return result;
}

static hsusb_result_t check_stuck(hsusb_sched_t *s, int64_t now)
{
    uint64_t sent = device_cycles_sent(s);

    if (s->dev == NULL) {
        return HSUSB_OK;
    }
    if (hsusb_device_cursor_still_us(s->dev) >= WEDGED_US) {
        sched_log(s, HSUSB_LOG_ERROR, "the unit stopped playing with packages queued: "
                  "it is wedged (switch the HardSID off and on)");
        return HSUSB_FAILED;
    }
    if (sent != s->last_cycles_sent || s->outbox_count == 0) {
        s->last_cycles_sent = sent;
        s->last_progress_ns = now;
        return HSUSB_OK;
    }
    if (s->primed && now - s->last_progress_ns >= STUCK_NS) {
        s->stats.stuck_restarts++;
        sched_log(s, HSUSB_LOG_WARNING, "the unit took nothing for 1 s: aborted and started again");
        s->last_progress_ns = now;
        return close_gate(s, "stuck");
    }
    return HSUSB_OK;
}

/* The headroom control (timeline mode). The headroom is the worst of a
 * window of one to two buckets, and the trim holds it at L:
 * - under the floor (or short at all in the epoch's first second, while the
 *   anchor and a start's pile-up are taken in) the timeline steps to L at
 *   once: writes come close to late;
 * - short by more than 3 ms through four 100-ms buckets (300 ms or more):
 *   time the emulation lost for good; the timeline steps to L at once, so
 *   the next stall finds the full headroom;
 * - short in both 0.5-s buckets by less (drift: a fast unit or sound card)
 *   the timeline moves later by the slew. A dip the emulation catches up
 *   from (a host hiccup: SDL2 on Windows) is gone before 300 ms (even one
 *   straddling two buckets, and another stall) and the
 *   writes that dipped can't be helped by a move, so there is none;
 * - more than enough: the timeline moves earlier by the slew.
 * The slew is fast until the trim first settles (a start's pile-up drains in
 * seconds), then 2,000 ppm. */
static void control_headroom(hsusb_sched_t *s, int64_t now)
{
    int64_t trim_ns;
    int64_t min_h;
    int64_t lasting_h;
    int64_t recent_h;
    int64_t err;
    int64_t elapsed;
    int64_t age;
    int64_t floor_ns;
    int64_t step_below;
    int64_t ppm;

    if (!s->primed || !timeline_mode(s)) {
        return;
    }
    if (now - s->bucket_start_ns >= HEADROOM_BUCKET_NS) {
        s->hmin_prev = s->hmin_cur;
        s->hmin_cur = HEADROOM_NONE;
        s->bucket_start_ns = now;
    }
    if (now - s->recent_start_ns >= RECENT_BUCKET_NS) {
        s->recent_index = (s->recent_index + 1) % RECENT_BUCKETS;
        s->recent[s->recent_index] = HEADROOM_NONE;
        s->recent_start_ns = now;
    }
    elapsed = now - s->last_trim_ns;
    s->last_trim_ns = now;
    min_h = i64min(s->hmin_cur, s->hmin_prev);
    if (min_h == HEADROOM_NONE) {
        return;
    }
    trim_ns = cycles_to_ns(s, s->trim_total + s->trim_pending);
    min_h += trim_ns;
    s->stats.headroom_us = min_h / 1000;
    if (s->stats.worst_headroom_us == 0 || min_h / 1000 < s->stats.worst_headroom_us) {
        s->stats.worst_headroom_us = min_h / 1000;
    }
    /* the better of the two buckets */
    lasting_h = s->hmin_prev == HEADROOM_NONE ? s->hmin_cur
                : s->hmin_cur == HEADROOM_NONE ? HEADROOM_NONE
                : i64max(s->hmin_cur, s->hmin_prev);
    /* the best of the short buckets: short in all of them (300 ms or
       more), the time is lost; a dip the emulation catches up from has
       gone by then */
    {
        int i;
        recent_h = HEADROOM_NONE;
        for (i = 0; i < RECENT_BUCKETS; i++) {
            if (s->recent[i] == HEADROOM_NONE) {
                recent_h = HEADROOM_NONE;
                break;
            }
            recent_h = recent_h == HEADROOM_NONE ? s->recent[i] : i64max(recent_h, s->recent[i]);
        }
    }
    age = now - s->epoch_start_ns;
    /* the floor: half the latency, or a package span and its way to the
       unit, whichever is more */
    floor_ns = i64min(s->latency_ns - TRIM_DEADBAND_NS,
                      i64max(s->latency_ns / 2,
                             cycles_to_ns(s, s->span_cycles) + TRIM_FLOOR_MARGIN_NS));
    step_below = age < TRIM_ACQUIRE_NS ? s->latency_ns - TRIM_DEADBAND_NS : floor_ns;
    ppm = !s->trim_converged && age < TRIM_FAST_NS ? TRIM_FAST_SLEW_PPM : TRIM_SLEW_PPM;
    err = min_h - s->latency_ns;
    if (min_h < step_below) {
        /* writes come close to late: the timeline moves later at once */
        s->trim_pending += ns_to_cycles(s, -err);
        s->trim_budget_ns = 0;
        s->stats.trim_steps++;
    } else if (recent_h != HEADROOM_NONE
               && recent_h + trim_ns - s->latency_ns < -(TRIM_DEADBAND_NS + TRIM_LOSS_NS)) {
        /* short all the way through the short buckets: time the emulation
           lost for good (a stall it didn't catch up from), not a dip and
           not drift (500 ppm is 0.15 ms in 300 ms). Stepped back to L at
           once, as the margin is what rides out the next stall. */
        s->trim_pending += ns_to_cycles(s, s->latency_ns - (recent_h + trim_ns));
        s->trim_budget_ns = 0;
        s->stats.trim_steps++;
    } else if (lasting_h != HEADROOM_NONE
               && lasting_h + trim_ns - s->latency_ns < -TRIM_DEADBAND_NS) {
        /* short in both buckets, by less than a loss: drift, slewed up */
        int64_t add;
        s->trim_budget_ns = i64min(TRIM_BUDGET_MAX_NS, s->trim_budget_ns + elapsed * ppm / 1000000);
        add = i64min(s->latency_ns - TRIM_DEADBAND_NS - (lasting_h + trim_ns), s->trim_budget_ns);
        if (add > 0) {
            s->trim_pending += ns_to_cycles(s, add);
            s->trim_budget_ns -= add;
        }
    } else if (err > TRIM_DEADBAND_NS) {
        int64_t cut;
        s->trim_budget_ns = i64min(TRIM_BUDGET_MAX_NS, s->trim_budget_ns + elapsed * ppm / 1000000);
        cut = i64min(err - TRIM_DEADBAND_NS, s->trim_budget_ns);
        if (cut > 0) {
            s->trim_pending -= ns_to_cycles(s, cut);
            s->trim_budget_ns -= cut;
        }
    } else if (!s->trim_converged && age >= TRIM_ACQUIRE_NS + 2 * HEADROOM_BUCKET_NS
               && lasting_h != HEADROOM_NONE
               && lasting_h + trim_ns - s->latency_ns <= TRIM_DEADBAND_NS) {
        /* both buckets within the deadband (not a dip in one over an excess
           in the other), the window begun after the start: settled */
        s->trim_converged = 1;
        sched_log(s, HSUSB_LOG_DEBUG, "trim settled at %lld cycles, %lld ms into the epoch (%llu steps)",
                  (long long)(s->trim_total + s->trim_pending), (long long)(age / 1000000),
                  (unsigned long long)s->stats.trim_steps);
    }
    s->stats.trim_cycles = s->trim_total;
}

static void log_trouble(hsusb_sched_t *s, int64_t now)
{
    if (now - s->last_trouble_ns < TROUBLE_LOG_NS) {
        return;
    }
    if (s->stats.late_writes != s->logged.late_writes
        || s->stats.underruns != s->logged.underruns
        || s->stats.stuck_restarts != s->logged.stuck_restarts) {
        sched_log(s, HSUSB_LOG_WARNING,
                  "since the last such line: late writes +%llu (%llu), underruns +%llu (%llu); "
                  "headroom %lld us (latency %lld ms)",
                  (unsigned long long)(s->stats.late_writes - s->logged.late_writes),
                  (unsigned long long)s->stats.late_writes,
                  (unsigned long long)(s->stats.underruns - s->logged.underruns),
                  (unsigned long long)s->stats.underruns,
                  (long long)s->stats.headroom_us, (long long)(s->latency_ns / 1000000));
        s->logged = s->stats;
    }
    s->last_trouble_ns = now;
}

/* ------------------------------------------------------------------------ */
/* Public */

/* The configuration's defaults live here, with what reads them. */
void hsusb_config_init(hsusb_config_t *cfg)
{
    unsigned i;

    memset(cfg, 0, sizeof *cfg);
    hsusb_format(cfg->location, sizeof cfg->location, "auto");
    for (i = 0; i < HSUSB_MAX_CHIPS; i++) {
        cfg->sid_socket[i] = i < HSUSB_MAX_SOCKETS ? (uint8_t)i : HSUSB_SOCKET_NONE;
    }
    cfg->clock_num = 985248;
    cfg->clock_den = 1;
    cfg->pitch = HSUSB_PITCH_CORRECTED;
    cfg->timing = HSUSB_TIMING_TIMELINE;
    cfg->latency_ms = HSUSB_DEFAULT_LATENCY_MS;
    cfg->gap_cycles = HSUSB_DEFAULT_GAP_CYCLES;
}


hsusb_sched_t *hsusb_sched_create(hsusb_sched_log_fn_t log, void *log_context)
{
    hsusb_sched_t *s = calloc(1, sizeof *s);
    hsusb_config_t cfg;

    if (s == NULL) {
        return NULL;
    }
    s->backlog = malloc(sizeof *s->backlog * BACKLOG_CAPACITY);
    if (s->backlog == NULL) {
        free(s);
        return NULL;
    }
    s->log = log;
    s->log_context = log_context;
    hsusb_config_init(&cfg);
    hsusb_sched_configure(s, &cfg);
    s->halt_requested = 0;
    return s;
}

void hsusb_sched_destroy(hsusb_sched_t *s)
{
    if (s != NULL) {
        free(s->backlog);
        free(s);
    }
}

void hsusb_sched_configure(hsusb_sched_t *s, const hsusb_config_t *cfg)
{
    hsusb_config_t old = s->config;
    int had = s->have_config;
    uint64_t millihz;
    int64_t span_ns;
    unsigned i;

    s->config = *cfg;
    s->have_config = 1;
    if (s->config.clock_num == 0 || s->config.clock_den == 0) {
        s->config.clock_num = 985248;
        s->config.clock_den = 1;
    }
    if (s->config.latency_ms < HSUSB_MIN_LATENCY_MS) {
        s->config.latency_ms = HSUSB_MIN_LATENCY_MS;
    }
    if (s->config.latency_ms > HSUSB_MAX_LATENCY_MS) {
        s->config.latency_ms = HSUSB_MAX_LATENCY_MS;
    }
    if (s->config.gap_cycles == 0) {
        s->config.gap_cycles = HSUSB_DEFAULT_GAP_CYCLES;
    }
    if (s->config.clock_ppm < -2000 || s->config.clock_ppm > 2000) {
        s->config.clock_ppm = 0;
    }
    millihz = (uint64_t)(1000000000LL + (int64_t)s->config.clock_ppm * 1000);
    if (millihz != s->device_millihz || s->rate == 0) {
        s->nominal_rate = (double)millihz / 1e12;   /* cycles per ns */
        s->rate = s->nominal_rate;
    }
    s->device_millihz = millihz;
    s->latency_ns = (int64_t)s->config.latency_ms * 1000000;
    span_ns = i64max(4000000LL, i64min(15000000LL, s->latency_ns / 3));
    s->span_cycles = ns_to_cycles(s, span_ns);
    for (i = 0; i < HSUSB_MAX_CHIPS; i++) {
        s->map[i] = s->config.sid_socket[i];
    }
    /* The adapter holds the epoch's position: it starts again only when its
       clocks or its pitch change (which halts and asks for a BEGIN too). */
    if (!had || old.clock_num != s->config.clock_num || old.clock_den != s->config.clock_den
        || old.clock_ppm != s->config.clock_ppm || old.pitch != s->config.pitch) {
        if (!hsusb_adapter_configure(&s->adapter, s->config.clock_num, s->config.clock_den,
                                     millihz, s->config.pitch)) {
            sched_log(s, HSUSB_LOG_ERROR, "the clock %llu/%llu Hz can't be used: PAL taken",
                      (unsigned long long)s->config.clock_num,
                      (unsigned long long)s->config.clock_den);
            s->config.clock_num = 985248;
            s->config.clock_den = 1;
            hsusb_adapter_configure(&s->adapter, 985248, 1, millihz, s->config.pitch);
        }
    }

    if (had && (memcmp(old.sid_socket, cfg->sid_socket, sizeof old.sid_socket) != 0
                || old.clock_num != s->config.clock_num || old.clock_den != s->config.clock_den
                || old.clock_ppm != s->config.clock_ppm || old.pitch != s->config.pitch
                || old.timing != s->config.timing || old.latency_ms != s->config.latency_ms
                || old.gap_cycles != s->config.gap_cycles)) {
        s->halt_requested = 1;
    }
}

void hsusb_sched_attach(hsusb_sched_t *s, hsusb_device_t *dev, unsigned socket_mask)
{
    unsigned i;

    s->dev = dev;
    s->socket_mask = socket_mask;
    outbox_clear(s);
    drop_backlog(s);
    s->x_sent = hsusb_device_cycles_sent(dev);
    /* the reckoning starts at the open sequence's last status read, so the
       time until the first tick counts */
    s->est_x = hsusb_device_position(dev);
    s->est_ns = hsusb_device_status_us(dev) * 1000;
    s->status_serial = hsusb_device_status_serial(dev) - 1;  /* the open's read counts */
    reckon_reset(s);
    s->last_cycles_sent = s->x_sent;
    s->epoch_live = 0;
    s->primed = 0;
    s->need_prime = 0;
    s->collecting = 0;
    s->halt_requested = 0;
    memset(s->chip, 0, sizeof s->chip);
    for (i = 0; i < HSUSB_MAX_SOCKETS; i++) {
        s->chip_silent[i] = 1;
    }
    hsusb_atomic_store32(&s->begin_owed, 1);
}

void hsusb_sched_detach(hsusb_sched_t *s)
{
    s->dev = NULL;
    outbox_clear(s);
    drop_backlog(s);
    s->epoch_live = 0;
    s->primed = 0;
    s->need_prime = 0;
    s->collecting = 0;
}

hsusb_result_t hsusb_sched_tick(hsusb_sched_t *s, int64_t now, hsusb_ring_t *ring)
{
    hsusb_result_t result;
    int64_t queue_ns;

    s->now_ns = now;
    drain_ring(s, ring);
    if (s->dev == NULL || hsusb_device_state(s->dev) != HSUSB_DEVICE_READY) {
        drop_backlog(s);
        return HSUSB_OK;
    }
    advance_reckoning(s, now);
    correct_reckoning(s, now);

    if (s->halt_pending) {
        result = halt_device(s, 0, 0);
        if (result != HSUSB_OK) {
            return result;
        }
    }
    if (s->halt_requested) {
        s->halt_requested = 0;
        result = close_gate(s, "the configuration changed");
        if (result != HSUSB_OK) {
            return result;
        }
    }

    result = handle_backlog(s, now);
    if (result != HSUSB_OK) {
        return result;
    }
    if (s->backlog_count == BACKLOG_CAPACITY) {
        sched_log(s, HSUSB_LOG_WARNING, "the backlog overflowed: started again");
        result = close_gate(s, "backlog overflow");
        if (result != HSUSB_OK) {
            return result;
        }
    }

    /* the gate */
    if (s->epoch_live && s->have_heartbeat
        && (!s->hb_live || now - s->hb_ns > stale_ns(s))) {
        result = close_gate(s, !s->hb_live ? "not live (pause, warp, menu)" : "stale heartbeat");
        if (result != HSUSB_OK) {
            return result;
        }
    }

    result = pump(s, now);
    if (result != HSUSB_OK && result != HSUSB_BUSY && result != HSUSB_TIMEOUT) {
        return result;
    }
    correct_reckoning(s, now);

    control_headroom(s, now);
    result = check_underrun(s, now);
    if (result != HSUSB_OK) {
        return result;
    }
    result = check_stuck(s, now);
    if (result != HSUSB_OK) {
        return result;
    }

    queue_ns = cycles_to_ns(s, (int64_t)device_cycles_sent(s) - (int64_t)s->est_x);
    s->stats.queue_us = queue_ns / 1000;
    log_trouble(s, now);
    if (s->primed && now - s->last_health_ns >= 5000000000LL) {
        s->last_health_ns = now;
        sched_log(s, HSUSB_LOG_DEBUG,
                  "playing: writes %llu, late %llu, underruns %llu, stalls %llu, dropped %llu; queue %lld us, "
                  "headroom %lld us (worst %lld), trim %lld cycles (%llu steps), unit rate %.1f ppm",
                  (unsigned long long)s->stats.writes, (unsigned long long)s->stats.late_writes,
                  (unsigned long long)s->stats.underruns, (unsigned long long)s->stats.stalls,
                  (unsigned long long)s->stats.dropped,
                  (long long)s->stats.queue_us, (long long)s->stats.headroom_us,
                  (long long)s->stats.worst_headroom_us, (long long)s->stats.trim_cycles,
                  (unsigned long long)s->stats.trim_steps,
                  (s->rate / s->nominal_rate - 1.0) * 1e6);
    }
    return HSUSB_OK;
}

int64_t hsusb_sched_next_wake_ns(const hsusb_sched_t *s)
{
    if (s->dev == NULL) {
        return s->now_ns + TICK_IDLE_NS;
    }
    if (s->primed || s->outbox_count > 0 || s->backlog_count > 0
        || (s->have_heartbeat && s->hb_live && s->now_ns - s->hb_ns <= stale_ns(s))) {
        return s->now_ns + TICK_PLAYING_NS;
    }
    if (s->epoch_live || s->est_x < device_cycles_sent(s)) {
        return s->now_ns + TICK_HELD_NS;
    }
    return s->now_ns + TICK_IDLE_NS;
}

hsusb_result_t hsusb_sched_quiesce(hsusb_sched_t *s, int64_t now)
{
    hsusb_result_t result;

    if (s->dev == NULL || hsusb_device_state(s->dev) != HSUSB_DEVICE_READY) {
        return HSUSB_NOT_OPEN;
    }
    advance_reckoning(s, now);
    correct_reckoning(s, now);
    drop_backlog(s);
    s->epoch_live = 0;
    s->need_prime = 0;
    result = halt_device(s, 1, s->socket_mask);
    if (result != HSUSB_OK) {
        return result;
    }
    {
        int64_t give_up = hsusb_time_ns() + 1000000000LL;
        while (s->halt_pending && hsusb_time_ns() < give_up) {
            hsusb_sleep_us(2000);
            result = halt_device(s, 1, s->socket_mask);
            if (result != HSUSB_OK) {
                return result;
            }
        }
        if (s->halt_pending) {
            return HSUSB_TIMEOUT;
        }
    while (s->outbox_count > 0) {
        result = pump(s, now);
        if (result == HSUSB_BUSY || result == HSUSB_TIMEOUT) {
            if (hsusb_time_ns() >= give_up) {
                return result;
            }
            hsusb_sleep_us(2000);
            now = hsusb_time_ns();
            continue;
        }
        if (result != HSUSB_OK) {
            return result;
        }
    }
    }
    return hsusb_device_flush(s->dev);
}

uint32_t *hsusb_sched_begin_owed_flag(hsusb_sched_t *s)
{
    return &s->begin_owed;
}

int hsusb_sched_playing(const hsusb_sched_t *s)
{
    return s->primed;
}

const hsusb_sched_stats_t *hsusb_sched_stats(const hsusb_sched_t *s)
{
    return &s->stats;
}
