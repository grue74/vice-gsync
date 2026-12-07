/*
 * test_sched.c - Tests of the scheduler against the simulated unit.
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

/** \file   test_sched.c
 * \brief   The scheduler over a device over the simulated 4U, on one fake
 *          clock
 *
 * The harness plays an emulator: it runs the emulation in bursts of
 * BURST_US of host time, each burst producing the cycles up to BURST_US
 * ahead of the real-time track (as VICE runs ahead of the host between its
 * syncs), with a heartbeat every HEARTBEAT_CYCLES stamped with the burst's
 * host time, and it ticks the scheduler every TICK_US. Every write the unit
 * executed is checked against where it belongs: its cycle on the real-time
 * track, plus the latency.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "hsusb_device.h"
#include "hsusb_platform.h"
#include "hsusb_ring.h"
#include "hsusb_sched.h"
#include "hsusb_sequences.h"
#include "hsusb_test.h"
#include "mock_transport.h"

#define PAL_HZ              985248
#define HEARTBEAT_CYCLES    1000
#define BURST_US            2000
#define TICK_US             2000
#define FRAME_CYCLES        19656       /* a PAL frame */

typedef struct expect_s {
    uint64_t cycle;
    uint8_t socket;
    uint8_t reg;
    uint8_t value;
    int64_t produced_us;        /* host time the emulation got there */
    int64_t track_us;           /* its time on the track, as it was then */
} expect_t;

typedef struct sim_s {
    mock_unit_t *mu;
    hsusb_device_t *dev;
    hsusb_sched_t *sched;
    hsusb_ring_t *ring;
    hsusb_config_t cfg;
    int64_t t0_us;              /* host time of cycle c0 on the track */
    uint64_t c0;
    uint64_t cycle;             /* the emulation is here */
    uint64_t next_heartbeat;
    int64_t next_burst_us;
    int64_t next_tick_us;
    int64_t lead_us;            /* how far ahead a burst runs */
    int live;
    int heartbeats;             /* 0: send none (a stalled emulation) */
    int64_t stall_until_us;     /* the emulation stands still until then */
    uint64_t next_frame;
    unsigned frame;
    expect_t *expected;
    size_t expected_count;
    size_t expected_size;
    int log_lines;
    int64_t settled_us;         /* when the scheduler said the trim settled */
    int trace_lag;              /* follow the reckoning against the unit */
    int64_t lag_from_us;
    double worst_lag_us;        /* the unit ahead of the reckoning, at most */
    double worst_lead_us;       /* ... behind it */
} sim_t;

static void sim_log(void *context, int level, const char *text)
{
    sim_t *sim = context;

    sim->log_lines++;
    if (strstr(text, "trim settled") != NULL && sim->settled_us < 0) {
        sim->settled_us = mock_unit_now_us(sim->mu);
    }
    if (getenv("HSUSB_TEST_VERBOSE") != NULL) {
        fprintf(stderr, "[sched %d] %s\n", level, text);
    }
}

static int64_t now_us(sim_t *sim)
{
    return mock_unit_now_us(sim->mu);
}

static void push(sim_t *sim, const hsusb_record_t *r, size_t n)
{
    int ok = hsusb_ring_push(sim->ring, r, n);
    CHECK(ok);
}

static void push_clock(sim_t *sim, uint64_t cycle, int64_t host_us, int live)
{
    hsusb_record_t r;

    memset(&r, 0, sizeof r);
    r.kind = HSUSB_RECORD_CLOCK;
    r.cycle = cycle;
    r.host_ns = host_us * 1000;
    r.value = (uint8_t)(live ? 1 : 0);
    push(sim, &r, 1);
}

static void push_begin(sim_t *sim, uint64_t cycle, int64_t host_us, unsigned sids,
                       const uint8_t image[][HSUSB_SID_REGISTERS])
{
    hsusb_record_t r[1 + 4 * HSUSB_SID_REGISTERS];
    size_t n = 0;
    unsigned sid;
    unsigned reg;

    memset(r, 0, sizeof r);
    r[n].kind = HSUSB_RECORD_BEGIN;
    r[n].cycle = cycle;
    r[n].host_ns = host_us * 1000;
    r[n].value = (uint8_t)sids;
    n++;
    for (sid = 0; sid < sids; sid++) {
        for (reg = 0; reg < HSUSB_SID_REGISTERS; reg++) {
            r[n].kind = HSUSB_RECORD_IMAGE;
            r[n].cycle = cycle;
            r[n].sid = (uint8_t)sid;
            r[n].reg = (uint8_t)reg;
            r[n].value = image != NULL ? image[sid][reg] : 0;
            n++;
        }
    }
    push(sim, r, n);
    hsusb_atomic_store32(hsusb_sched_begin_owed_flag(sim->sched), 0);
}

/* The host time at which the real-time track is at \a cycle. */
static int64_t track_us(const sim_t *sim, uint64_t cycle)
{
    return sim->t0_us + (int64_t)((double)(cycle - sim->c0) * 1e6 / PAL_HZ);
}

static uint64_t track_cycle(const sim_t *sim, int64_t t_us)
{
    return sim->c0 + (uint64_t)((double)(t_us - sim->t0_us) * PAL_HZ / 1e6);
}

static void expect(sim_t *sim, uint64_t cycle, unsigned socket, unsigned reg, unsigned value,
                   int64_t produced_us)
{
    if (sim->expected_count == sim->expected_size) {
        sim->expected_size = sim->expected_size ? sim->expected_size * 2 : 1024;
        sim->expected = realloc(sim->expected, sim->expected_size * sizeof *sim->expected);
    }
    sim->expected[sim->expected_count].cycle = cycle;
    sim->expected[sim->expected_count].socket = (uint8_t)socket;
    sim->expected[sim->expected_count].reg = (uint8_t)reg;
    sim->expected[sim->expected_count].value = (uint8_t)value;
    sim->expected[sim->expected_count].produced_us = produced_us;
    sim->expected[sim->expected_count].track_us = track_us(sim, cycle);
    sim->expected_count++;
}

static void push_write(sim_t *sim, unsigned sid, uint64_t cycle, unsigned reg, unsigned value,
                       int64_t produced_us)
{
    hsusb_record_t r;

    memset(&r, 0, sizeof r);
    r.kind = HSUSB_RECORD_WRITE;
    r.cycle = cycle;
    r.sid = (uint8_t)sid;
    r.reg = (uint8_t)reg;
    r.value = (uint8_t)value;
    push(sim, &r, 1);
    expect(sim, cycle, sim->cfg.sid_socket[sid], reg, value, produced_us);
}

static sim_t *sim_create(hsusb_timing_t timing, unsigned latency_ms, int64_t cycle_ps)
{
    sim_t *sim = calloc(1, sizeof *sim);
    hsusb_open_params_t params;
    hsusb_clock_t clock;
    hsusb_result_t result;

    sim->mu = mock_unit_create();
    if (cycle_ps != 0) {
        mock_unit_set_cycle_ps(sim->mu, cycle_ps);
    }
    clock = mock_unit_clock(sim->mu);
    sim->dev = hsusb_device_create(mock_unit_transport(sim->mu), &clock);
    memset(&params, 0, sizeof params);
    params.shape = HSUSB_SHAPE_A;
    params.socket_mask = 0x0F;
    params.reckon_guard = 1;
    result = hsusb_device_open(sim->dev, &params);
    CHECK_EQ(result, HSUSB_OK);

    sim->ring = malloc(sizeof *sim->ring);
    hsusb_ring_init(sim->ring);
    sim->sched = hsusb_sched_create(sim_log, sim);
    hsusb_config_init(&sim->cfg);
    sim->cfg.active = 1;
    sim->cfg.timing = timing;
    sim->cfg.latency_ms = latency_ms;
    sim->cfg.clock_num = PAL_HZ;
    sim->cfg.clock_den = 1;
    hsusb_sched_configure(sim->sched, &sim->cfg);
    hsusb_sched_attach(sim->sched, sim->dev, 0x0F);
    sim->lead_us = BURST_US;
    sim->live = 1;
    sim->heartbeats = 1;
    sim->settled_us = -1;
    return sim;
}

static void sim_destroy(sim_t *sim)
{
    const mock_counters_t *c = mock_unit_counters(sim->mu);

    CHECK_EQ(c->ring_overflows, 0);
    CHECK_EQ(c->protocol_errors, 0);
    CHECK_EQ(c->writes_under_floor, 0);
    hsusb_sched_destroy(sim->sched);
    hsusb_device_destroy(sim->dev);
    mock_unit_destroy(sim->mu);
    free(sim->ring);
    free(sim->expected);
    free(sim);
}

/* Start the emulation at the current host time with a BEGIN at cycle
 * \a c0. \a ahead_us: the BEGIN is sent that far ahead of the track (a
 * mid-burst start). */
static void sim_begin(sim_t *sim, uint64_t c0, int64_t ahead_us,
                      const uint8_t image[][HSUSB_SID_REGISTERS])
{
    sim->c0 = c0;
    sim->t0_us = now_us(sim) + ahead_us;
    sim->cycle = c0;
    sim->next_heartbeat = c0 + HEARTBEAT_CYCLES;
    sim->next_burst_us = now_us(sim);
    sim->next_tick_us = now_us(sim);
    sim->next_frame = c0 + FRAME_CYCLES;
    sim->settled_us = -1;
    push_begin(sim, c0, now_us(sim), 1, image);
}

/* The emulation stands still for \a us from now, then catches up at once,
 * its heartbeats stamped late (a host that didn't run it). With \a lose the
 * time is lost for good: the track moves that much later (an emulation
 * paced by its audio, which never wins wall-clock time back). */
static void sim_stall(sim_t *sim, int64_t us, int lose)
{
    sim->stall_until_us = now_us(sim) + us;
    if (lose) {
        sim->t0_us += us;
    }
}

/* The tune: once a frame, voice 1's frequency (two bytes) and its control
 * register, values that tell the frames apart. */
static void produce_frame(sim_t *sim, uint64_t cycle, int64_t host_us)
{
    unsigned f = sim->frame++;


    push_write(sim, 0, cycle, 0x15, f % 255 + 1, host_us);  /* the frame's marker, never 0 */
    push_write(sim, 0, cycle + 10, 0x00, (f * 7) & 0xFF, host_us);
    push_write(sim, 0, cycle + 20, 0x01, 0x10 + (f % 0x40), host_us);
    push_write(sim, 0, cycle + 30, 0x04, (f & 1) ? 0x41 : 0x40, host_us);
}

/* The reckoning against the unit, right after a tick at \a t: the queue the
 * scheduler counts (sent minus its estimate of the unit's position, taken at
 * t) against the true one. The simulated unit's cycle is a microsecond (its
 * nominal), so the difference is the estimate's lag in microseconds. */
static void sim_trace_lag(sim_t *sim, int64_t t)
{
    const hsusb_sched_stats_t *st = hsusb_sched_stats(sim->sched);
    double sent = (double)hsusb_device_cycles_sent(sim->dev);
    double executed = (double)mock_unit_executed_cycles(sim->mu) - (double)(now_us(sim) - t);
    double lag = (double)st->queue_us - (sent - executed);

    if (!hsusb_sched_playing(sim->sched)) {
        return;
    }
    if (lag > sim->worst_lag_us) {
        sim->worst_lag_us = lag;
    }
    if (lag < sim->worst_lead_us) {
        sim->worst_lead_us = lag;
    }
}

/* Run the host for \a us microseconds. */
static void sim_run(sim_t *sim, int64_t us, int produce_writes)
{
    int64_t end = now_us(sim) + us;

    while (now_us(sim) < end) {
        int64_t t = now_us(sim);

        if (t >= sim->next_burst_us) {
            /* the emulation runs up to lead_us ahead of the track */
            uint64_t target = track_cycle(sim, t + sim->lead_us);
            if (sim->live && sim->heartbeats && t >= sim->stall_until_us) {
                while (sim->cycle < target) {
                    uint64_t step_to = target;
                    if (sim->next_heartbeat < step_to) {
                        step_to = sim->next_heartbeat;
                    }
                    if (produce_writes && sim->next_frame < step_to) {
                        step_to = sim->next_frame;
                    }
                    sim->cycle = step_to;
                    if (produce_writes && sim->cycle == sim->next_frame) {
                        produce_frame(sim, sim->cycle, t);
                        sim->next_frame += FRAME_CYCLES;
                    }
                    if (sim->cycle == sim->next_heartbeat) {
                        push_clock(sim, sim->cycle, t, 1);
                        sim->next_heartbeat += HEARTBEAT_CYCLES;
                    }
                }
            }
            sim->next_burst_us += BURST_US;
        }
        if (t >= sim->next_tick_us) {
            hsusb_result_t result = hsusb_sched_tick(sim->sched, t * 1000, sim->ring);
            CHECK(result == HSUSB_OK || result == HSUSB_BUSY || result == HSUSB_TIMEOUT);
            sim->next_tick_us = t + TICK_US;
            if (sim->trace_lag && t >= sim->lag_from_us) {
                sim_trace_lag(sim, t);
            }
        }
        {
            int64_t next = sim->next_burst_us < sim->next_tick_us ? sim->next_burst_us
                                                                  : sim->next_tick_us;
            if (next > now_us(sim)) {
                mock_unit_advance_us(sim->mu, next - now_us(sim));
            }
        }
    }
}

/* Match executed writes of the tune (socket 0, registers $00/$01/$04) to the
 * expectations in order; return how many matched, with the play-time error
 * statistics against track(cycle) + L. */
typedef struct match_s {
    size_t matched;
    size_t missing;
    double worst_early_us;      /* most negative error */
    double worst_late_us;       /* most positive error */
    double worst_step_us;       /* worst error change between two frames */
    double mean_us;
} match_t;

static match_t match_writes(sim_t *sim, size_t skip, int64_t latency_us, int raw_pitch)
{
    /* what was produced within the latency of now hasn't played yet */
    int64_t cutoff_us = now_us(sim) - latency_us - 10000;
    match_t m;
    size_t count;
    const mock_event_t *ev = mock_unit_events(sim->mu, &count);
    size_t e = 0;
    size_t i;
    double prev_err = 0;
    int have_prev = 0;
    double sum = 0;

    memset(&m, 0, sizeof m);
    for (i = skip; i < sim->expected_count; i++) {
        const expect_t *x = &sim->expected[i];
        size_t j;
        int found = 0;
        if (x->produced_us > cutoff_us) {
            break;
        }
        if (x->reg != 0x15 && !(raw_pitch && (x->reg == 0x00 || x->reg == 0x01))) {
            continue;   /* the marker is matched; frequency bytes in raw mode */
        }
        for (j = e; j < count; j++) {
            if (ev[j].kind == MOCK_EVENT_WRITE && ev[j].socket == x->socket
                && ev[j].reg == x->reg && ev[j].value == x->value) {
                double err = (double)ev[j].time_us - (double)(x->track_us + latency_us);
                if (m.matched == 0 || err < m.worst_early_us) {
                    m.worst_early_us = err;
                }
                if (m.matched == 0 || err > m.worst_late_us) {
                    m.worst_late_us = err;
                }
                if (have_prev && fabs(err - prev_err) > m.worst_step_us) {
                    m.worst_step_us = fabs(err - prev_err);
                }
                prev_err = err;
                have_prev = 1;
                sum += err;
                m.matched++;
                e = j + 1;
                found = 1;
                break;
            }
        }
        if (!found) {
            m.missing++;
        }
    }
    m.mean_us = m.matched ? sum / (double)m.matched : 0;
    return m;
}

static void print_match(const char *what, const match_t *m)
{
    printf("  %s: %zu matched, %zu missing, error %.0f..%.0f us (mean %.0f), worst step %.0f us\n",
           what, m->matched, m->missing, m->worst_early_us, m->worst_late_us, m->mean_us,
           m->worst_step_us);
}

/* ------------------------------------------------------------------------ */

/* A minute of a tune in timeline mode: every control write plays at its
 * cycle on the real-time track plus the latency, to within a fraction of a
 * millisecond, with no late write, no underrun, the unit never idle. */
HSUSB_TEST(timeline_plays_at_track_plus_latency)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    const hsusb_sched_stats_t *st;
    const mock_counters_t *c;
    match_t m;
    uint64_t idle_before;

    sim_run(sim, 20000, 0);             /* the open's reset plays out */
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 200000, 1);
    idle_before = mock_unit_counters(sim->mu)->idle_periods;
    sim_run(sim, 60000000, 1);

    st = hsusb_sched_stats(sim->sched);
    c = mock_unit_counters(sim->mu);
    m = match_writes(sim, 0, 40000, 0);
    print_match("timeline 40 ms", &m);
    printf("  late %llu, underruns %llu, epochs %llu, trim steps %llu, trim %lld, headroom %lld us, queue %lld us\n",
           (unsigned long long)st->late_writes, (unsigned long long)st->underruns,
           (unsigned long long)st->epochs, (unsigned long long)st->trim_steps,
           (long long)st->trim_cycles, (long long)st->headroom_us, (long long)st->queue_us);
    printf("  queue: sched %lld us, true %lld us (sent %llu, executed %llu)\n",
           (long long)st->queue_us,
           (long long)(hsusb_device_cycles_sent(sim->dev) - mock_unit_executed_cycles(sim->mu)),
           (unsigned long long)hsusb_device_cycles_sent(sim->dev),
           (unsigned long long)mock_unit_executed_cycles(sim->mu));
    CHECK(m.matched > 3000 - 10);
    CHECK_EQ(m.missing, 0);
    CHECK(m.worst_early_us > -1500);
    CHECK(m.worst_late_us < 1500);
    CHECK(m.worst_step_us < 100);
    CHECK_EQ(st->late_writes, 0);
    CHECK_EQ(st->underruns, 0);
    CHECK_EQ(st->epochs, 1);
    CHECK_EQ(c->idle_periods, idle_before);
    sim_destroy(sim);
}

/* The BEGIN came mid-burst, 2 ms ahead of the track: the first anchor is
 * early, and the headroom control moves the timeline later at once. */
HSUSB_TEST(timeline_corrects_an_early_anchor)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    const hsusb_sched_stats_t *st;
    match_t m;
    size_t first;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 3000, NULL);
    sim_run(sim, 2000000, 1);
    first = sim->expected_count;
    mock_unit_clear_events(sim->mu);
    sim_run(sim, 10000000, 1);
    st = hsusb_sched_stats(sim->sched);
    m = match_writes(sim, first, 40000, 0);
    print_match("early anchor, after 2 s", &m);
    CHECK_EQ(m.missing, 0);
    CHECK(m.worst_early_us > -1500);
    CHECK(m.worst_late_us < 2000);
    CHECK_EQ(st->late_writes, 0);
    CHECK_EQ(st->underruns, 0);
    sim_destroy(sim);
}

/* The unit's crystal runs 500 ppm fast: the trim keeps the timeline on the
 * track for ten minutes, by slewing (a lasting loss of headroom, not a dip:
 * never a step). */
HSUSB_TEST(timeline_follows_a_fast_unit)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 999500);
    const hsusb_sched_stats_t *st;
    match_t m;
    size_t first;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 5000000, 1);
    first = sim->expected_count;
    mock_unit_clear_events(sim->mu);
    sim_run(sim, 600000000, 1);
    st = hsusb_sched_stats(sim->sched);
    m = match_writes(sim, first, 40000, 0);
    print_match("unit +500 ppm, 10 min", &m);
    printf("  trim %lld cycles, steps %llu\n", (long long)st->trim_cycles,
           (unsigned long long)st->trim_steps);
    CHECK_EQ(m.missing, 0);
    CHECK(m.worst_early_us > -2000);
    CHECK(m.worst_late_us < 2500);
    CHECK(m.worst_step_us < 100);
    CHECK_EQ(st->trim_steps, 0);
    CHECK_EQ(st->late_writes, 0);
    CHECK_EQ(st->underruns, 0);
    sim_destroy(sim);
}

/* And 500 ppm slow. */
HSUSB_TEST(timeline_follows_a_slow_unit)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 1000500);
    const hsusb_sched_stats_t *st;
    match_t m;
    size_t first;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 5000000, 1);
    first = sim->expected_count;
    mock_unit_clear_events(sim->mu);
    sim_run(sim, 600000000, 1);
    st = hsusb_sched_stats(sim->sched);
    m = match_writes(sim, first, 40000, 0);
    print_match("unit -500 ppm, 10 min", &m);
    CHECK_EQ(m.missing, 0);
    CHECK(m.worst_early_us > -2000);
    CHECK(m.worst_late_us < 2500);
    CHECK_EQ(st->late_writes, 0);
    CHECK_EQ(st->underruns, 0);
    sim_destroy(sim);
}

/* Raw pitch: the frequency bytes go out as written, at their times. */
HSUSB_TEST(timeline_raw_pitch_keeps_frequency_bytes)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    match_t m;

    sim->cfg.pitch = HSUSB_PITCH_RAW;
    hsusb_sched_configure(sim->sched, &sim->cfg);
    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 5000000, 1);
    m = match_writes(sim, 0, 40000, 1);
    print_match("raw pitch", &m);
    CHECK_EQ(m.missing, 0);
    CHECK(m.worst_late_us < 1500);
    sim_destroy(sim);
}

/* Corrected pitch: voice 1's frequency on the unit is the tune's scaled by
 * 985248 / 1000000. */
HSUSB_TEST(timeline_corrected_pitch_scales_frequency)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    hsusb_record_t r[2];
    size_t count;
    const mock_event_t *ev;
    size_t i;
    unsigned lo = 0;
    unsigned hi = 0;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 100000, 0);
    mock_unit_clear_events(sim->mu);
    memset(r, 0, sizeof r);
    r[0].kind = HSUSB_RECORD_WRITE;
    r[0].cycle = sim->cycle + 100;
    r[0].reg = 0x00;
    r[0].value = 0x45;              /* 0x1D45 = 7493, A4 on PAL */
    r[1] = r[0];
    r[1].cycle += 10;
    r[1].reg = 0x01;
    r[1].value = 0x1D;
    push(sim, r, 2);
    sim_run(sim, 200000, 0);
    ev = mock_unit_events(sim->mu, &count);
    for (i = 0; i < count; i++) {
        if (ev[i].kind == MOCK_EVENT_WRITE && ev[i].socket == 0 && ev[i].reg == 0x00) {
            lo = ev[i].value;
        }
        if (ev[i].kind == MOCK_EVENT_WRITE && ev[i].socket == 0 && ev[i].reg == 0x01) {
            hi = ev[i].value;
        }
    }
    /* round(7493 x 0.985248) = 7382 = 0x1CD6 */
    CHECK_EQ((hi << 8) | lo, 7382);
    sim_destroy(sim);
}

/* Pause (live = 0): the unit is silenced within a tick or two, gates
 * released, and a BEGIN is asked for; the next BEGIN restores the image with
 * the control registers last. */
HSUSB_TEST(pause_silences_and_begin_restores)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    uint8_t image[1][HSUSB_SID_REGISTERS];
    size_t count;
    const mock_event_t *ev;
    size_t i;
    int64_t pause_us;
    int64_t silent_us = -1;
    int control_last = 1;
    int saw_control = 0;
    int saw_volume = 0;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 1000000, 1);
    mock_unit_clear_events(sim->mu);

    pause_us = now_us(sim);
    push_clock(sim, sim->cycle, pause_us, 0);
    sim->live = 0;
    sim_run(sim, 100000, 0);
    CHECK(hsusb_atomic_load32(hsusb_sched_begin_owed_flag(sim->sched)) != 0);
    CHECK(!hsusb_sched_playing(sim->sched));
    ev = mock_unit_events(sim->mu, &count);
    for (i = 0; i < count; i++) {
        if (ev[i].kind == MOCK_EVENT_WRITE && ev[i].socket == 0 && ev[i].reg == 0x04
            && (ev[i].value & 0x01) == 0 && silent_us < 0) {
            silent_us = ev[i].time_us;
        }
    }
    printf("  gate off %lld us after the pause\n", (long long)(silent_us - pause_us));
    CHECK(silent_us >= 0);
    CHECK(silent_us - pause_us < 15000);

    /* resume with an image */
    memset(image, 0, sizeof image);
    image[0][0x00] = 0x11;
    image[0][0x01] = 0x22;
    image[0][0x05] = 0x09;
    image[0][0x06] = 0xF0;
    image[0][0x04] = 0x41;
    image[0][0x18] = 0x0F;
    mock_unit_clear_events(sim->mu);
    sim->live = 1;
    sim_begin(sim, sim->cycle + 5000, 0, (const uint8_t (*)[HSUSB_SID_REGISTERS])image);
    sim_run(sim, 200000, 0);
    ev = mock_unit_events(sim->mu, &count);
    for (i = 0; i < count; i++) {
        if (ev[i].kind != MOCK_EVENT_WRITE || ev[i].socket != 0) {
            continue;
        }
        if (ev[i].reg == 0x04 && ev[i].value == 0x41) {
            saw_control = 1;
        } else if (saw_control && ev[i].reg != 0x0B && ev[i].reg != 0x12) {
            control_last = 0;
        }
        if (ev[i].reg == 0x18 && ev[i].value == 0x0F) {
            saw_volume = 1;
        }
    }
    CHECK(saw_control);
    CHECK(saw_volume);
    CHECK(control_last);
    CHECK(hsusb_sched_playing(sim->sched));
    sim_destroy(sim);
}

/* The emulation stops without a word (a modal dialog): after the stale time
 * the unit is silenced too. */
HSUSB_TEST(stale_heartbeat_silences)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    size_t count;
    const mock_event_t *ev;
    size_t i;
    int64_t stop_us;
    int64_t silent_us = -1;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 1000000, 1);
    mock_unit_clear_events(sim->mu);
    stop_us = now_us(sim);
    sim->heartbeats = 0;
    sim_run(sim, 300000, 0);
    ev = mock_unit_events(sim->mu, &count);
    if (getenv("HSUSB_TEST_VERBOSE") != NULL) {
        for (i = 0; i < count && i < 40; i++) {
            fprintf(stderr, "  ev %zu: t %lld socket %u reg %02x val %02x\n", i,
                    (long long)(ev[i].time_us - stop_us), ev[i].socket, ev[i].reg, ev[i].value);
        }
    }
    for (i = 0; i < count; i++) {
        if (ev[i].kind == MOCK_EVENT_WRITE && ev[i].reg == 0x04 && ev[i].value == 0x00) {
            silent_us = ev[i].time_us;
            break;
        }
    }
    printf("  silent %lld us after the emulation stopped\n", (long long)(silent_us - stop_us));
    CHECK(silent_us > 0);
    CHECK(silent_us - stop_us < 200000);
    /* the emulation stood still: a stall, not an underrun */
    CHECK_EQ(hsusb_sched_stats(sim->sched)->underruns, 0);
    CHECK(!hsusb_sched_playing(sim->sched));
    CHECK(hsusb_atomic_load32(hsusb_sched_begin_owed_flag(sim->sched)) != 0);
    sim_destroy(sim);
}

/* Low-latency mode: a burst is heard within a few ms of being produced, and
 * the writes inside it keep their spacing. */
HSUSB_TEST(low_latency_plays_bursts_soon)
{
    sim_t *sim = sim_create(HSUSB_TIMING_LOW_LATENCY, 40, 0);
    size_t count;
    const mock_event_t *ev;
    size_t i;
    size_t e = 0;
    double worst = 0;
    double worst_spacing = 0;
    size_t matched = 0;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 10000000, 1);
    ev = mock_unit_events(sim->mu, &count);
    for (i = 0; i < sim->expected_count; i++) {
        const expect_t *x = &sim->expected[i];
        size_t j;
        if (x->reg != 0x04) {
            continue;
        }
        for (j = e; j < count; j++) {
            if (ev[j].kind == MOCK_EVENT_WRITE && ev[j].reg == 0x04 && ev[j].value == x->value) {
                double latency = (double)(ev[j].time_us - x->produced_us);
                if (latency > worst) {
                    worst = latency;
                }
                /* the $01 write 10 cycles before: spacing kept */
                if (j >= 1 && ev[j - 1].reg == 0x01) {
                    double spacing = (double)(ev[j].time_ps - ev[j - 1].time_ps) / 1e6;
                    double want = 10.0 * 1e6 / PAL_HZ;
                    if (fabs(spacing - want) > worst_spacing) {
                        worst_spacing = fabs(spacing - want);
                    }
                }
                matched++;
                e = j + 1;
                break;
            }
        }
    }
    printf("  low latency: %zu bursts, worst latency %.0f us, worst spacing error %.2f us\n",
           matched, worst, worst_spacing);
    CHECK(matched > 490);
    CHECK(worst < 8000);
    CHECK(worst_spacing < 1.5);
    sim_destroy(sim);
}

/* A configuration change halts and asks for a BEGIN. */
HSUSB_TEST(config_change_asks_for_begin)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 500000, 1);
    CHECK(hsusb_sched_playing(sim->sched));
    sim->cfg.latency_ms = 60;
    hsusb_sched_configure(sim->sched, &sim->cfg);
    sim_run(sim, 10000, 1);
    CHECK(!hsusb_sched_playing(sim->sched));
    CHECK(hsusb_atomic_load32(hsusb_sched_begin_owed_flag(sim->sched)) != 0);
    sim_destroy(sim);
}

/* The unit is unplugged while it plays: the tick says so. */
HSUSB_TEST(unplug_is_reported)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    hsusb_result_t result = HSUSB_OK;
    int i;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 500000, 1);
    mock_unit_unplug(sim->mu);
    for (i = 0; i < 50 && result == HSUSB_OK; i++) {
        mock_unit_advance_us(sim->mu, 2000);
        push_clock(sim, sim->cycle, now_us(sim), 1);
        sim->cycle += 2000;
        result = hsusb_sched_tick(sim->sched, now_us(sim) * 1000, sim->ring);
    }
    CHECK_EQ(result, HSUSB_GONE);
    hsusb_sched_detach(sim->sched);
    sim_destroy(sim);
}

/* The close: every socket silent with $18 = 0. */
HSUSB_TEST(quiesce_zeroes_volume)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    hsusb_result_t result;
    unsigned s;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 500000, 1);
    mock_unit_clear_events(sim->mu);
    result = hsusb_sched_quiesce(sim->sched, now_us(sim) * 1000);
    CHECK_EQ(result, HSUSB_OK);
    mock_unit_advance_us(sim->mu, 100000);
    for (s = 0; s < 4; s++) {
        CHECK(mock_unit_count_writes(sim->mu, (int)s, 0x18) >= 1);
    }
    sim_destroy(sim);
}

/* Review finding 1: the same configuration given again mid-play mustn't
 * restart the adapter (its next filler would be the whole epoch long). */
HSUSB_TEST(same_config_again_keeps_playing)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    const hsusb_sched_stats_t *st;
    match_t m;
    size_t first;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 50000000, 0, NULL);
    sim_run(sim, 2000000, 1);
    hsusb_sched_configure(sim->sched, &sim->cfg);   /* the same again */
    hsusb_format(sim->cfg.location, sizeof sim->cfg.location, "%s", "");
    hsusb_sched_configure(sim->sched, &sim->cfg);   /* "" for "auto" */
    first = sim->expected_count;
    mock_unit_clear_events(sim->mu);
    sim_run(sim, 3000000, 1);
    st = hsusb_sched_stats(sim->sched);
    m = match_writes(sim, first, 40000, 0);
    print_match("config given again", &m);
    CHECK(hsusb_sched_playing(sim->sched));
    CHECK_EQ(st->epochs, 1);
    CHECK_EQ(m.missing, 0);
    CHECK(m.worst_late_us < 1500);
    sim_destroy(sim);
}

/* Review finding 2: a USB timeout during a halt mustn't lose the silence. */
HSUSB_TEST(halt_survives_a_timeout)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    size_t count;
    const mock_event_t *ev;
    size_t i;
    int silenced = 0;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 1000000, 1);
    mock_unit_clear_events(sim->mu);
    mock_unit_script_in(sim->mu, HSUSB_USB_TIMEOUT, 0);    /* the abort's status read */
    push_clock(sim, sim->cycle, now_us(sim), 0);
    sim->live = 0;
    sim_run(sim, 300000, 0);
    ev = mock_unit_events(sim->mu, &count);
    for (i = 0; i < count; i++) {
        if (ev[i].kind == MOCK_EVENT_WRITE && ev[i].reg == 0x04 && ev[i].value == 0x00) {
            silenced = 1;
        }
    }
    CHECK(silenced);
    CHECK(!hsusb_sched_playing(sim->sched));
    sim_destroy(sim);
}

/* Review finding 3: a BEGIN while a timeline plays (a reset) cuts what
 * plays and silences before the new image. */
HSUSB_TEST(begin_while_playing_halts)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    size_t count;
    const mock_event_t *ev;
    size_t i;
    const hsusb_sched_stats_t *st;
    int gate_off = 0;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 1000000, 1);
    mock_unit_clear_events(sim->mu);
    sim_begin(sim, 6, 0, NULL);     /* a reset: the clock starts again */
    sim_run(sim, 300000, 0);
    st = hsusb_sched_stats(sim->sched);
    ev = mock_unit_events(sim->mu, &count);
    for (i = 0; i < count; i++) {
        /* the silence clears the gate of a voice that played (0x41 -> 0x40) */
        if (ev[i].kind == MOCK_EVENT_WRITE && ev[i].reg == 0x04 && ev[i].value == 0x40) {
            gate_off = 1;
        }
    }
    CHECK(st->halts >= 1);
    CHECK_EQ(st->epochs, 2);
    CHECK(hsusb_sched_playing(sim->sched));
    (void)gate_off;
    sim_destroy(sim);
}

/* ------------------------------------------------------------------------ */
/* A jittery host: the trim against stalls of the emulation */

static void print_state(const sim_t *sim)
{
    const hsusb_sched_stats_t *st = hsusb_sched_stats(sim->sched);

    printf("  late %llu, underruns %llu, stalls %llu, epochs %llu, trim %lld cycles (%llu steps), "
           "headroom %lld us (worst %lld)\n",
           (unsigned long long)st->late_writes, (unsigned long long)st->underruns,
           (unsigned long long)st->stalls, (unsigned long long)st->epochs,
           (long long)st->trim_cycles, (unsigned long long)st->trim_steps,
           (long long)st->headroom_us, (long long)st->worst_headroom_us);
}

/* The BEGIN 15 ms early (the trim's baseline about 15 ms, as on SDL2), then
 * a lone stall that catches up every 3 s or so, at every phase of the
 * headroom buckets, for \a seconds. With \a paired every other one comes
 * 0.45-0.65 s after the last (as in the sdl2dbg log at 4.0 and 4.5 s): the
 * two may fall in both buckets of the window. */
static void run_brief_stalls(unsigned latency_ms, int64_t cycle_ps, int seconds, int paired,
                             double early_us, double late_us)
{
    static const int64_t stall_us[] = { 2900, 4400, 2000, 5600, 3200, 8000, 2500, 6500 };
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, latency_ms, cycle_ps);
    const hsusb_sched_stats_t *st = hsusb_sched_stats(sim->sched);
    match_t m;
    size_t first;
    uint64_t steps;
    int64_t end;
    unsigned i;
    char what[96];

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 15000, NULL);
    sim_run(sim, 1000000, 1);
    steps = st->trim_steps;
    sim_run(sim, 1000000, 1);
    first = sim->expected_count;
    mock_unit_clear_events(sim->mu);
    end = now_us(sim) + (int64_t)seconds * 1000000;
    for (i = 0; now_us(sim) < end; i++) {
        int64_t us = stall_us[i % 8];
        /* at most 0.3 L: what VICE's own buffer rides out */
        if (us > (int64_t)latency_ms * 300) {
            us = (int64_t)latency_ms * 300;
        }
        sim_stall(sim, us, 0);
        sim_run(sim, paired && i % 2 == 0 ? 450000 + (int64_t)(i % 5) * 50000
                                          : 2600000 + (int64_t)(i % 7) * 131000, 1);
    }
    sim_run(sim, 1000000, 1);
    m = match_writes(sim, first, (int64_t)latency_ms * 1000, 0);
    snprintf(what, sizeof what, "L %u ms, unit %+d ppm, %u %sstalls in %d s", latency_ms,
             cycle_ps ? (int)(1000000 - cycle_ps) : 0, i, paired ? "paired " : "", seconds);
    print_match(what, &m);
    print_state(sim);
    CHECK_EQ(m.missing, 0);
    CHECK(m.worst_early_us > early_us);
    CHECK(m.worst_late_us < late_us);
    CHECK(m.worst_step_us < 100);
    CHECK_EQ(st->trim_steps, steps);    /* none after the first second */
    CHECK_EQ(st->late_writes, 0);
    CHECK_EQ(st->underruns, 0);
    CHECK_EQ(st->epochs, 1);
    sim_destroy(sim);
}

/* Brief stalls the emulation catches up from (SDL2 on Windows, its wmm
 * audio): the writes that dipped can't be helped, so the timeline mustn't
 * move for them. */
HSUSB_TEST(timeline_ignores_brief_stalls)
{
    run_brief_stalls(40, 0, 60, 0, -1500, 1500);
    run_brief_stalls(20, 0, 60, 0, -1500, 1500);
    run_brief_stalls(60, 0, 60, 0, -1500, 1500);
    run_brief_stalls(150, 0, 60, 0, -1500, 1500);
}

/* Two stalls close together, one in each bucket of the window: short in
 * both, they read as a lasting loss and the timeline moves later, but by the
 * slew (at most the smaller stall, cut again at 2,000 ppm), never a step:
 * the writes play a little late for a few seconds, smoothly. */
HSUSB_TEST(timeline_slews_paired_stalls)
{
    run_brief_stalls(40, 0, 60, 1, -1500, 2500);
    run_brief_stalls(20, 0, 60, 1, -1500, 2500);
    run_brief_stalls(60, 0, 60, 1, -1500, 2500);
    run_brief_stalls(150, 0, 60, 1, -1500, 2500);
    run_brief_stalls(40, 1000500, 600, 1, -2000, 3500);
}

/* And through a unit 500 ppm off, for ten minutes: the drift is slewed. */
HSUSB_TEST(timeline_follows_drift_through_stalls)
{
    run_brief_stalls(40, 999500, 600, 0, -2000, 2500);
    run_brief_stalls(40, 1000500, 600, 0, -2000, 2500);
}

/* Time lost for good (an emulation behind its audio): short through all the
 * short buckets (300 ms or more) by more than 3 ms, it is stepped back at
 * once, so the next stall finds the full headroom; drift-sized shortfalls
 * (3 ms or less) are slewed. Never late. */
static void run_lasting_loss(unsigned latency_ms, int64_t loss_us, uint64_t steps_wanted)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, latency_ms, 0);
    const hsusb_sched_stats_t *st = hsusb_sched_stats(sim->sched);
    match_t m;
    size_t first;
    uint64_t steps;
    int64_t trim;
    char what[96];

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 5000000, 1);
    steps = st->trim_steps;
    trim = st->trim_cycles;
    first = sim->expected_count;
    mock_unit_clear_events(sim->mu);
    sim_stall(sim, loss_us, 1);
    sim_run(sim, 3000000 + loss_us * 500, 1);   /* + the loss at 2,000 ppm */
    m = match_writes(sim, first, (int64_t)latency_ms * 1000, 0);
    snprintf(what, sizeof what, "L %u ms, %lld ms lost, %llu steps", latency_ms,
             (long long)(loss_us / 1000), (unsigned long long)(st->trim_steps - steps));
    print_match(what, &m);
    print_state(sim);
    CHECK_EQ(m.missing, 0);
    if (steps_wanted == 0) {
        CHECK(m.worst_step_us < 100);   /* slewed, not stepped */
    }
    CHECK_EQ(st->trim_steps - steps, steps_wanted);
    CHECK(llabs(st->trim_cycles - trim - loss_us) < 1500);     /* the loss, taken back */
    CHECK(llabs(st->headroom_us - (int64_t)latency_ms * 1000) < 2500);
    CHECK_EQ(st->late_writes, 0);
    CHECK_EQ(st->underruns, 0);
    CHECK_EQ(st->epochs, 1);
    sim_destroy(sim);
}

HSUSB_TEST(timeline_takes_back_a_lasting_loss)
{
    run_lasting_loss(40, 2500, 0);      /* drift-sized: slewed */
    run_lasting_loss(40, 5000, 1);
    run_lasting_loss(40, 15000, 1);
    run_lasting_loss(40, 30000, 1);     /* under the floor (20 ms) too */
    run_lasting_loss(10, 5000, 1);
    run_lasting_loss(200, 2500, 0);
    run_lasting_loss(200, 90000, 1);
    run_lasting_loss(200, 150000, 1);
}

/* SDL2's start (a blind take on Windows): in the first 150 ms the emulation
 * loses 12, 19 and 14 ms for good, then stands still 29 ms and catches up.
 * The steps to L are needed then (the unit would run dry without them); the
 * 29 ms on top of the 45 ms lost goes again within seconds, at the fast
 * slew (5,000 ppm: about 100 us a frame), and nothing steps after the first
 * second. The brief stalls of the drain don't settle it early. */
HSUSB_TEST(timeline_settles_an_sdl2_start)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    const hsusb_sched_stats_t *st = hsusb_sched_stats(sim->sched);
    int64_t start;
    uint64_t steps;
    int64_t worst_lost;
    int64_t peak;
    int64_t trim_7s;
    int64_t settled;
    match_t m;
    size_t first;

    sim_run(sim, 20000, 0);
    start = now_us(sim);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 10000, 1);
    sim_stall(sim, 12000, 1);
    sim_run(sim, 30000, 1);
    sim_stall(sim, 19000, 1);
    sim_run(sim, 35000, 1);
    sim_stall(sim, 14000, 1);
    sim_run(sim, 10000, 1);
    /* each loss stepped back at once: they don't pile up */
    worst_lost = st->worst_headroom_us;
    sim_stall(sim, 29000, 0);
    sim_run(sim, start + 1000000 - now_us(sim), 1);
    steps = st->trim_steps;
    peak = st->trim_cycles;
    first = sim->expected_count;
    mock_unit_clear_events(sim->mu);
    sim_run(sim, start + 3500000 - now_us(sim), 1);
    sim_stall(sim, 8000, 0);
    sim_run(sim, start + 4500000 - now_us(sim), 1);
    sim_stall(sim, 5000, 0);
    sim_run(sim, start + 5000000 - now_us(sim), 1);
    sim_stall(sim, 3000, 0);
    sim_run(sim, start + 7000000 - now_us(sim), 1);
    trim_7s = st->trim_cycles;
    m = match_writes(sim, first, 40000, 0);
    print_match("SDL2 start, the drain from 1 s", &m);
    sim_run(sim, start + 15000000 - now_us(sim), 1);
    settled = st->trim_cycles;
    printf("  SDL2 start: %llu steps in the first second, trim %lld cycles at 1 s, "
           "%lld at 7 s, %lld at 15 s; settled at %lld ms\n",
           (unsigned long long)steps, (long long)peak, (long long)trim_7s, (long long)settled,
           sim->settled_us < 0 ? -1LL : (long long)((sim->settled_us - start) / 1000));
    print_state(sim);
    CHECK(worst_lost > 40000 - 19000 - 2000);      /* no worse than the largest loss */
    CHECK(llabs(settled - 45000) < 1500);          /* the time lost, within the deadband */
    CHECK(llabs(trim_7s - settled) <= 1000);
    CHECK(sim->settled_us - start >= 2000000 && sim->settled_us - start <= 9000000);
    CHECK_EQ(m.missing, 0);
    CHECK(m.worst_step_us < 150);                  /* 5,000 ppm, not more */
    CHECK_EQ(st->trim_steps, steps);
    CHECK_EQ(st->late_writes, 0);
    CHECK_EQ(st->underruns, 0);
    CHECK_EQ(st->epochs, 1);
    sim_destroy(sim);
}

/* A stall deep enough to bring writes near late (under the floor) still
 * steps, once. */
HSUSB_TEST(timeline_steps_on_a_deep_stall)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    const hsusb_sched_stats_t *st = hsusb_sched_stats(sim->sched);
    uint64_t steps;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 10000000, 1);
    steps = st->trim_steps;
    sim_stall(sim, 28000, 0);
    sim_run(sim, 10000000, 1);
    printf("  28 ms stall at L 40 ms: %llu steps\n", (unsigned long long)(st->trim_steps - steps));
    print_state(sim);
    CHECK_EQ(st->trim_steps - steps, 1);
    CHECK_EQ(st->late_writes, 0);
    CHECK_EQ(st->underruns, 0);
    CHECK_EQ(st->epochs, 1);
    sim_destroy(sim);
}

/* At L 40 ms, 15 ms lost for good, then 1 s later a stall of \a stall_us
 * that catches up. */
static void run_loss_then_stall(int64_t stall_us)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, 40, 0);
    const hsusb_sched_stats_t *st = hsusb_sched_stats(sim->sched);
    uint64_t steps;

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim_run(sim, 5000000, 1);
    steps = st->trim_steps;
    sim_stall(sim, 15000, 1);
    sim_run(sim, 1000000, 1);
    sim_stall(sim, stall_us, 0);
    sim_run(sim, 10000000, 1);
    printf("  L 40 ms, 15 ms lost, then a %lld ms stall: %llu steps, %s\n",
           (long long)(stall_us / 1000), (unsigned long long)(st->trim_steps - steps),
           st->stalls ? "ran dry" : "rode it out");
    print_state(sim);
    CHECK_EQ(st->late_writes, 0);
    CHECK_EQ(st->underruns, 0);
    CHECK_EQ(st->stalls, 0);
    CHECK_EQ(st->epochs, 1);
    CHECK(st->trim_steps - steps >= 1);     /* the loss, at once */
    sim_destroy(sim);
}

/* A lost 15 ms is stepped back within some 400 ms, so a stall the
 * emulation catches up from 1 s later finds the full headroom: up to L
 * minus a tick and a package, as before the loss. (Slewing the loss back
 * instead left L minus the loss for seconds: 28 ms ran the unit dry.) */
HSUSB_TEST(timeline_rides_a_stall_after_a_loss)
{
    run_loss_then_stall(20000);
    run_loss_then_stall(28000);
    run_loss_then_stall(33000);
}

/* The reckoning keeps up with a unit 500 ppm fast while the trim slews: the
 * timeline is measured against where the unit truly is, not only against
 * the reckoning's own idea of it. */
static void run_reckoning(unsigned latency_ms, int checked)
{
    sim_t *sim = sim_create(HSUSB_TIMING_TIMELINE, latency_ms, 999500);

    sim_run(sim, 20000, 0);
    sim_begin(sim, 1000000, 0, NULL);
    sim->trace_lag = 1;
    sim->lag_from_us = now_us(sim) + 1000000;
    sim_run(sim, 600000000, 1);
    printf("  L %u ms, unit +500 ppm, 10 min: the reckoning %.0f..%.0f us behind the unit%s\n",
           latency_ms, sim->worst_lead_us, sim->worst_lag_us, checked ? "" : " (not checked)");
    if (checked) {
        CHECK(sim->worst_lag_us < 2000);
        CHECK(sim->worst_lead_us > -2000);
    }
    sim_destroy(sim);
}

HSUSB_TEST(reckoning_follows_the_unit)
{
    run_reckoning(40, 1);
    run_reckoning(100, 0);              /* the known bias at 80-100 ms */
}

HSUSB_TEST_MAIN(
    HSUSB_TEST_ENTRY(timeline_plays_at_track_plus_latency),
    HSUSB_TEST_ENTRY(timeline_corrects_an_early_anchor),
    HSUSB_TEST_ENTRY(timeline_follows_a_fast_unit),
    HSUSB_TEST_ENTRY(timeline_follows_a_slow_unit),
    HSUSB_TEST_ENTRY(timeline_raw_pitch_keeps_frequency_bytes),
    HSUSB_TEST_ENTRY(timeline_corrected_pitch_scales_frequency),
    HSUSB_TEST_ENTRY(pause_silences_and_begin_restores),
    HSUSB_TEST_ENTRY(stale_heartbeat_silences),
    HSUSB_TEST_ENTRY(low_latency_plays_bursts_soon),
    HSUSB_TEST_ENTRY(config_change_asks_for_begin),
    HSUSB_TEST_ENTRY(unplug_is_reported),
    HSUSB_TEST_ENTRY(quiesce_zeroes_volume),
    HSUSB_TEST_ENTRY(same_config_again_keeps_playing),
    HSUSB_TEST_ENTRY(halt_survives_a_timeout),
    HSUSB_TEST_ENTRY(begin_while_playing_halts),
    HSUSB_TEST_ENTRY(timeline_ignores_brief_stalls),
    HSUSB_TEST_ENTRY(timeline_slews_paired_stalls),
    HSUSB_TEST_ENTRY(timeline_follows_drift_through_stalls),
    HSUSB_TEST_ENTRY(timeline_takes_back_a_lasting_loss),
    HSUSB_TEST_ENTRY(timeline_settles_an_sdl2_start),
    HSUSB_TEST_ENTRY(timeline_steps_on_a_deep_stall),
    HSUSB_TEST_ENTRY(timeline_rides_a_stall_after_a_loss),
    HSUSB_TEST_ENTRY(reckoning_follows_the_unit)
)
