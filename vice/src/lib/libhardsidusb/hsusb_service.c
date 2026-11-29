/*
 * hsusb_service.c - The service thread and the public API of libhardsidusb.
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

/** \file   hsusb_service.c
 * \brief   The service thread: finds and opens the unit, runs the scheduler,
 *          closes the unit silently; and the public API around it
 *
 * The thread owns the USB host, the transport, the device and the
 * scheduler: every USB call happens on it (macOS requires that). The
 * producer talks to it through the record ring; everything else goes
 * through a mutex.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hsusb.h"
#include "hsusb_device.h"
#include "hsusb_platform.h"
#include "hsusb_ring.h"
#include "hsusb_sched.h"
#include "hsusb_transport.h"

#define LOG_LINES           64
#define LOG_LINE_SIZE       224
#define RETRY_NOT_FOUND_NS  2000000000LL
#define RETRY_IN_USE_NS     2000000000LL
#define CLOSE_BUDGET_MS     1000

static const int64_t retry_failed_ns[] = { 250000000LL, 1000000000LL, 4000000000LL };

typedef struct log_line_s {
    int level;
    char text[LOG_LINE_SIZE];
} log_line_t;

struct hsusb_s {
    /* shared, under lock */
    hsusb_mutex_t lock;
    hsusb_cond_t wake;
    int quit;
    unsigned quit_budget_ms;
    int config_dirty;
    hsusb_config_t config;
    hsusb_status_t status;
    log_line_t log[LOG_LINES];
    unsigned log_head;
    unsigned log_count;
    unsigned log_lost;
    int log_debug;

    /* producer to service */
    hsusb_ring_t *ring;
    hsusb_sched_t *sched;
    uint32_t *begin_owed;
    int epoch_open;             /* producer only */
    uint32_t epoch;             /* producer only */

    /* the service thread's own */
    hsusb_thread_t thread;
    hsusb_config_t active;      /* the configuration in force */
    int have_active;
    hsusb_host_t *host;
    hsusb_transport_t *transport;
    hsusb_device_t *dev;
    hsusb_state_t state;
    unsigned mask;
    int64_t next_open_ns;
    unsigned failures;
    char last_problem[LOG_LINE_SIZE];
};

/* ------------------------------------------------------------------------ */
/* Logging */

static void log_locked(hsusb_t *h, int level, const char *text)
{
    log_line_t *line;

    if (level == HSUSB_LOG_DEBUG && !h->log_debug) {
        return;
    }
    if (h->log_count == LOG_LINES) {
        h->log_head = (h->log_head + 1) % LOG_LINES;
        h->log_count--;
        h->log_lost++;
    }
    line = &h->log[(h->log_head + h->log_count) % LOG_LINES];
    line->level = level;
    hsusb_format(line->text, sizeof line->text, "%s", text);
    h->log_count++;
}

static void service_log(hsusb_t *h, int level, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;

static void service_log(hsusb_t *h, int level, const char *fmt, ...)
{
    char text[LOG_LINE_SIZE];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    hsusb_mutex_lock(&h->lock);
    log_locked(h, level, text);
    hsusb_mutex_unlock(&h->lock);
}

/* A problem logged once until it changes (a retry every 2 s mustn't fill the
 * log). */
static void service_problem(hsusb_t *h, int level, const char *text)
{
    if (strcmp(text, h->last_problem) == 0) {
        return;
    }
    hsusb_format(h->last_problem, sizeof h->last_problem, "%s", text);
    service_log(h, level, "%s", text);
}

static void sched_log_cb(void *context, int level, const char *text)
{
    service_log((hsusb_t *)context, level, "%s", text);
}

int hsusb_log_next(hsusb_t *h, int *level, char *buf, size_t size)
{
    int found = 0;

    hsusb_mutex_lock(&h->lock);
    if (h->log_lost > 0) {
        *level = HSUSB_LOG_WARNING;
        hsusb_format(buf, size, "%u log lines were lost", h->log_lost);
        h->log_lost = 0;
        found = 1;
    } else if (h->log_count > 0) {
        log_line_t *line = &h->log[h->log_head];
        *level = line->level;
        hsusb_format(buf, size, "%s", line->text);
        h->log_head = (h->log_head + 1) % LOG_LINES;
        h->log_count--;
        found = 1;
    }
    hsusb_mutex_unlock(&h->lock);
    return found;
}

void hsusb_log_set_debug(hsusb_t *h, int enabled)
{
    hsusb_mutex_lock(&h->lock);
    h->log_debug = enabled;
    hsusb_mutex_unlock(&h->lock);
}

/* ------------------------------------------------------------------------ */
/* Configuration and names */

const char *hsusb_state_name(hsusb_state_t state)
{
    switch (state) {
        case HSUSB_STATE_INACTIVE:
            return "inactive";
        case HSUSB_STATE_NOT_CONNECTED:
            return "not connected";
        case HSUSB_STATE_IN_USE:
            return "in use";
        case HSUSB_STATE_FAILED:
            return "failed";
        case HSUSB_STATE_OPENING:
            return "opening";
        case HSUSB_STATE_READY:
            return "ready";
        case HSUSB_STATE_PLAYING:
            return "playing";
        default:
            return "unknown";
    }
}

static unsigned mask_of(const hsusb_config_t *cfg)
{
    unsigned mask = cfg->socket_mask & 0x0F;
    unsigned i;

    if (mask == 0) {
        for (i = 0; i < HSUSB_MAX_CHIPS; i++) {
            if (cfg->sid_socket[i] < HSUSB_MAX_SOCKETS) {
                mask |= 1u << cfg->sid_socket[i];
            }
        }
    }
    return mask;
}

static int same_location(const char *a, const char *b)
{
    int auto_a = a[0] == '\0' || strcmp(a, "auto") == 0;
    int auto_b = b[0] == '\0' || strcmp(b, "auto") == 0;

    return (auto_a && auto_b) || strcmp(a, b) == 0;
}

/* ------------------------------------------------------------------------ */
/* The unit: open, lose, close */

static void set_state(hsusb_t *h, hsusb_state_t state, const char *text)
{
    hsusb_mutex_lock(&h->lock);
    h->state = state;
    h->status.state = state;
    hsusb_format(h->status.text, sizeof h->status.text, "%s", text);
    hsusb_mutex_unlock(&h->lock);
}

static void drop_device(hsusb_t *h)
{
    hsusb_sched_detach(h->sched);
    if (h->dev != NULL) {
        hsusb_device_destroy(h->dev);
        h->dev = NULL;
    }
    if (h->transport != NULL) {
        h->transport->ops->destroy(h->transport);
        h->transport = NULL;
    }
}

/* Silence every socket with $18 = 0, wait for it to play, close. */
static void close_unit(hsusb_t *h, unsigned budget_ms)
{
    int64_t start = hsusb_time_ns();
    hsusb_result_t result;
    char name[64];

    if (h->dev == NULL) {
        return;
    }
    hsusb_format(name, sizeof name, "%s at %s", hsusb_model_name(hsusb_device_model(h->dev)),
                 h->transport->info.location);
    result = hsusb_sched_quiesce(h->sched, start);
    if (result == HSUSB_OK) {
        result = hsusb_device_wait_empty(h->dev, budget_ms);
    }
    hsusb_device_power_off(h->dev);
    hsusb_device_close(h->dev);
    if (result == HSUSB_OK) {
        service_log(h, HSUSB_LOG_INFO, "closed the %s, every socket silent with $18 = 0 (%lld ms)",
                    name, (long long)((hsusb_time_ns() - start) / 1000000));
    } else {
        service_log(h, HSUSB_LOG_WARNING,
                    "closed the %s WITHOUT a confirmed silence (%s): if a note still sounds, "
                    "switch the unit off and on", name, hsusb_result_name(result));
    }
    drop_device(h);
}

static void schedule_retry(hsusb_t *h, int64_t now, int64_t delay_ns)
{
    h->next_open_ns = now + delay_ns;
}

static void unusable_hint(hsusb_t *h)
{
    hsusb_unusable_unit_t units[4];
    int n = hsusb_host_unusable_units(h->host, units, 4);
    int i;

    for (i = 0; i < n && i < 4; i++) {
        if (units[i].reason == HSUSB_UNUSABLE_NO_DRIVER) {
            service_problem(h, HSUSB_LOG_WARNING,
                            "a HardSID unit is plugged in but has no WinUSB driver: remove the "
                            "vendor's driver, reboot, and bind WinUSB to it with Zadig");
        } else {
            service_problem(h, HSUSB_LOG_WARNING,
                            "a HardSID unit is plugged in but Windows couldn't start it for lack "
                            "of USB bandwidth (a USB sound card on the same controller?)");
        }
    }
}

static void try_open(hsusb_t *h, int64_t now)
{
    hsusb_open_params_t params;
    hsusb_result_t result;
    char error[160];
    char text[LOG_LINE_SIZE];

    if (h->host == NULL) {
        h->host = hsusb_host_create(error, sizeof error);
        if (h->host == NULL) {
            hsusb_format(text, sizeof text, "the USB host couldn't start: %s", error);
            service_problem(h, HSUSB_LOG_ERROR, text);
            set_state(h, HSUSB_STATE_FAILED, text);
            schedule_retry(h, now, RETRY_NOT_FOUND_NS);
            return;
        }
        hsusb_host_describe(h->host, text, sizeof text);
        service_log(h, HSUSB_LOG_INFO, "USB host: %s", text);
    }

    h->transport = hsusb_host_transport(h->host, h->active.location);
    if (h->transport == NULL) {
        if (same_location(h->active.location, "auto")) {
            hsusb_format(text, sizeof text, "no HardSID USB unit found");
        } else {
            hsusb_format(text, sizeof text, "no HardSID USB unit found at %s",
                         h->active.location);
        }
        service_problem(h, HSUSB_LOG_INFO, text);
        unusable_hint(h);
        set_state(h, HSUSB_STATE_NOT_CONNECTED, text);
        schedule_retry(h, now, RETRY_NOT_FOUND_NS);
        return;
    }

    h->dev = hsusb_device_create(h->transport, NULL);
    if (h->dev == NULL) {
        drop_device(h);
        schedule_retry(h, now, RETRY_NOT_FOUND_NS);
        return;
    }
    set_state(h, HSUSB_STATE_OPENING, "opening the unit");
    memset(&params, 0, sizeof params);
    params.shape = HSUSB_SHAPE_A;
    params.socket_mask = h->mask;
    params.reckon_guard = 1;
    result = hsusb_device_open(h->dev, &params);

    if (result == HSUSB_OK) {
        unsigned i;
        size_t used;
        hsusb_format(text, sizeof text, "opened the %s at %s: sockets",
                     hsusb_model_name(hsusb_device_model(h->dev)), h->transport->info.location);
        used = strlen(text);
        for (i = 0; i < HSUSB_MAX_SOCKETS; i++) {
            if (used + 4 < sizeof text) {
                used += (size_t)snprintf(text + used, sizeof text - used, " %c",
                                         (h->mask & (1u << i)) ? (char)('1' + i) : '-');
            }
        }
        if (used + 8 < sizeof text) {
            snprintf(text + used, sizeof text - used, " reset");
        }
        service_log(h, HSUSB_LOG_INFO, "%s", text);
        h->last_problem[0] = '\0';
        h->failures = 0;
        hsusb_sched_attach(h->sched, h->dev, h->mask);
        hsusb_mutex_lock(&h->lock);
        h->status.model = hsusb_device_model(h->dev);
        hsusb_format(h->status.location, sizeof h->status.location, "%s",
                     h->transport->info.location);
        hsusb_mutex_unlock(&h->lock);
        hsusb_format(text, sizeof text, "%s at %s: ready",
                     hsusb_model_name(hsusb_device_model(h->dev)), h->transport->info.location);
        set_state(h, HSUSB_STATE_READY, text);
        return;
    }

    if (result == HSUSB_IN_USE) {
        const char *owner = hsusb_device_owner(h->dev);
        if (owner != NULL && owner[0] != '\0') {
            hsusb_format(text, sizeof text, "the unit is in use by %s", owner);
        } else {
            hsusb_format(text, sizeof text, "another program has the unit");
        }
        service_problem(h, HSUSB_LOG_WARNING, text);
        set_state(h, HSUSB_STATE_IN_USE, text);
        drop_device(h);
        schedule_retry(h, now, RETRY_IN_USE_NS);
        return;
    }
    if (result == HSUSB_GONE) {
        hsusb_format(text, sizeof text, "the unit went away while it was opened");
        service_problem(h, HSUSB_LOG_INFO, text);
        set_state(h, HSUSB_STATE_NOT_CONNECTED, text);
        drop_device(h);
        schedule_retry(h, now, RETRY_NOT_FOUND_NS);
        return;
    }

    /* failed */
    {
        hsusb_failure_t failure = hsusb_device_failure(h->dev);
        hsusb_format(text, sizeof text, "the unit couldn't be opened: %s",
                     hsusb_failure_text(failure));
#if defined(__linux__)
        if (failure == HSUSB_FAILURE_OPEN_REFUSED) {
            size_t used = strlen(text);
            snprintf(text + used, sizeof text - used,
                     " (no permission: install the udev rule 70-hardsid.rules)");
        }
#endif
        service_problem(h, HSUSB_LOG_ERROR, text);
        set_state(h, HSUSB_STATE_FAILED, text);
        drop_device(h);
        schedule_retry(h, now, retry_failed_ns[h->failures < 2 ? h->failures : 2]);
        h->failures++;
    }
}

static void lost_unit(hsusb_t *h, hsusb_result_t result, int64_t now)
{
    char text[LOG_LINE_SIZE];

    if (result == HSUSB_GONE) {
        hsusb_format(text, sizeof text, "the unit was unplugged");
        set_state(h, HSUSB_STATE_NOT_CONNECTED, text);
        schedule_retry(h, now, RETRY_NOT_FOUND_NS);
    } else if (result == HSUSB_IN_USE) {
        hsusb_format(text, sizeof text, "another program took the unit");
        set_state(h, HSUSB_STATE_IN_USE, text);
        schedule_retry(h, now, RETRY_IN_USE_NS);
    } else {
        hsusb_format(text, sizeof text, "lost the unit: %s",
                     h->dev != NULL ? hsusb_failure_text(hsusb_device_failure(h->dev))
                                    : hsusb_result_name(result));
        set_state(h, HSUSB_STATE_FAILED, text);
        schedule_retry(h, now, retry_failed_ns[h->failures < 2 ? h->failures : 2]);
        h->failures++;
    }
    service_log(h, HSUSB_LOG_WARNING, "%s", text);
    h->last_problem[0] = '\0';
    if (h->dev != NULL) {
        hsusb_device_close(h->dev);
    }
    drop_device(h);
}

/* ------------------------------------------------------------------------ */
/* The thread */

static void apply_config(hsusb_t *h, const hsusb_config_t *cfg, int64_t now)
{
    unsigned mask = mask_of(cfg);
    int reopen = !h->have_active || cfg->active != h->active.active
                 || !same_location(cfg->location, h->active.location) || mask != h->mask;

    if (reopen && h->dev != NULL) {
        close_unit(h, CLOSE_BUDGET_MS);
    }
    h->active = *cfg;
    h->have_active = 1;
    h->mask = mask;
    hsusb_sched_configure(h->sched, cfg);
    if (reopen) {
        h->next_open_ns = now;
        h->failures = 0;
        h->last_problem[0] = '\0';
        if (!cfg->active) {
            set_state(h, HSUSB_STATE_INACTIVE, "inactive");
        }
    }
}

static void publish(hsusb_t *h)
{
    const hsusb_sched_stats_t *st = hsusb_sched_stats(h->sched);

    hsusb_mutex_lock(&h->lock);
    h->status.writes = st->writes;
    h->status.late_writes = st->late_writes;
    h->status.underruns = st->underruns;
    h->status.stalls = st->stalls;
    h->status.dropped = st->dropped;
    h->status.epochs = st->epochs;
    h->status.queue_us = st->queue_us;
    h->status.headroom_us = st->headroom_us;
    if (h->dev != NULL) {
        hsusb_state_t state = hsusb_sched_playing(h->sched) ? HSUSB_STATE_PLAYING
                                                             : HSUSB_STATE_READY;
        if (state != h->status.state) {
            h->status.state = state;
            hsusb_format(h->status.text, sizeof h->status.text, "%s at %s: %s",
                         hsusb_model_name(h->status.model), h->status.location,
                         state == HSUSB_STATE_PLAYING ? "playing" : "ready");
        }
    }
    hsusb_mutex_unlock(&h->lock);
}

static void service_main(void *arg)
{
    hsusb_t *h = arg;
    char text[160];
    unsigned budget = CLOSE_BUDGET_MS;

    hsusb_thread_raise(2000, 500, text, sizeof text);
    service_log(h, HSUSB_LOG_INFO, "service thread: %s", text);

    for (;;) {
        hsusb_config_t cfg;
        int dirty;
        int64_t now;
        int64_t wake;

        hsusb_mutex_lock(&h->lock);
        if (h->quit) {
            budget = h->quit_budget_ms;
            hsusb_mutex_unlock(&h->lock);
            break;
        }
        dirty = h->config_dirty;
        if (dirty) {
            cfg = h->config;
            h->config_dirty = 0;
        }
        hsusb_mutex_unlock(&h->lock);

        now = hsusb_time_ns();
        if (dirty) {
            apply_config(h, &cfg, now);
        }
        if (h->have_active && h->active.active && h->dev == NULL && now >= h->next_open_ns) {
            try_open(h, now);
            now = hsusb_time_ns();
        }

        {
            hsusb_result_t result = hsusb_sched_tick(h->sched, now, h->ring);
            if (h->dev != NULL && result != HSUSB_OK && result != HSUSB_BUSY
                && result != HSUSB_TIMEOUT) {
                lost_unit(h, result, now);
            }
        }
        publish(h);

        wake = hsusb_sched_next_wake_ns(h->sched);
        if (h->have_active && h->active.active && h->dev == NULL && h->next_open_ns < wake) {
            wake = h->next_open_ns;
        }
        now = hsusb_time_ns();
        hsusb_mutex_lock(&h->lock);
        if (!h->quit && !h->config_dirty && wake > now) {
            hsusb_cond_timedwait(&h->wake, &h->lock, wake - now);
        }
        hsusb_mutex_unlock(&h->lock);
    }

    close_unit(h, budget);
    if (h->host != NULL) {
        hsusb_host_destroy(h->host);
        h->host = NULL;
    }
}

/* ------------------------------------------------------------------------ */
/* Life */

hsusb_t *hsusb_create(void)
{
    hsusb_t *h = calloc(1, sizeof *h);

    if (h == NULL) {
        return NULL;
    }
    h->ring = malloc(sizeof *h->ring);
    h->sched = hsusb_sched_create(sched_log_cb, h);
    if (h->ring == NULL || h->sched == NULL) {
        free(h->ring);
        hsusb_sched_destroy(h->sched);
        free(h);
        return NULL;
    }
    hsusb_ring_init(h->ring);
    /* the clock's one-time setup (macOS: the timebase) before a second
       thread can ask for the time */
    (void)hsusb_time_ns();
    h->begin_owed = hsusb_sched_begin_owed_flag(h->sched);
    hsusb_mutex_init(&h->lock);
    hsusb_cond_init(&h->wake);
    hsusb_config_init(&h->config);
    h->status.state = HSUSB_STATE_INACTIVE;
    hsusb_format(h->status.text, sizeof h->status.text, "inactive");
    if (hsusb_thread_start(&h->thread, service_main, h) != 0) {
        hsusb_cond_destroy(&h->wake);
        hsusb_mutex_destroy(&h->lock);
        hsusb_sched_destroy(h->sched);
        free(h->ring);
        free(h);
        return NULL;
    }
    return h;
}

void hsusb_destroy(hsusb_t *h, unsigned budget_ms)
{
    if (h == NULL) {
        return;
    }
    hsusb_mutex_lock(&h->lock);
    h->quit = 1;
    h->quit_budget_ms = budget_ms;
    hsusb_cond_signal(&h->wake);
    hsusb_mutex_unlock(&h->lock);
    hsusb_thread_join(&h->thread);
    hsusb_cond_destroy(&h->wake);
    hsusb_mutex_destroy(&h->lock);
    hsusb_sched_destroy(h->sched);
    free(h->ring);
    free(h);
}

void hsusb_set_config(hsusb_t *h, const hsusb_config_t *cfg)
{
    hsusb_mutex_lock(&h->lock);
    h->config = *cfg;
    h->config_dirty = 1;
    hsusb_cond_signal(&h->wake);
    hsusb_mutex_unlock(&h->lock);
}

void hsusb_get_status(hsusb_t *h, hsusb_status_t *out)
{
    hsusb_mutex_lock(&h->lock);
    *out = h->status;
    hsusb_mutex_unlock(&h->lock);
}

int hsusb_list(hsusb_unit_info_t *out, int max)
{
    hsusb_device_info_t infos[16];
    hsusb_host_t *host;
    char error[160];
    int n;
    int i;

    host = hsusb_host_create_for_listing(error, sizeof error);
    if (host == NULL) {
        return -1;
    }
    n = hsusb_host_list_units(host, infos, 16);
    for (i = 0; i < n && i < 16 && i < max; i++) {
        out[i].model = hsusb_model_of(infos[i].product_id);
        hsusb_format(out[i].location, sizeof out[i].location, "%s", infos[i].location);
        hsusb_format(out[i].name, sizeof out[i].name, "%s at %s",
                     hsusb_model_name(out[i].model), infos[i].location);
    }
    hsusb_host_destroy(host);
    return n;
}

/* ------------------------------------------------------------------------ */
/* Producer */

int64_t hsusb_now_ns(void)
{
    return hsusb_time_ns();
}

static void owe_begin(hsusb_t *h)
{
    h->epoch_open = 0;
    hsusb_atomic_store32(h->begin_owed, 1);
}

int hsusb_write(hsusb_t *h, unsigned sid, uint64_t cycle, unsigned reg, unsigned value)
{
    hsusb_record_t r;

    if (!h->epoch_open || sid >= HSUSB_MAX_CHIPS || reg > HSUSB_LAST_REGISTER) {
        return 0;
    }
    r.cycle = cycle;
    r.host_ns = 0;
    r.kind = HSUSB_RECORD_WRITE;
    r.sid = (uint8_t)sid;
    r.reg = (uint8_t)reg;
    r.value = (uint8_t)value;
    r.epoch = h->epoch;
    if (!hsusb_ring_push(h->ring, &r, 1)) {
        owe_begin(h);
        return 0;
    }
    return 1;
}

void hsusb_clock(hsusb_t *h, uint64_t cycle, int64_t host_ns, int live)
{
    hsusb_record_t r;

    r.cycle = cycle;
    r.host_ns = host_ns;
    r.kind = HSUSB_RECORD_CLOCK;
    r.sid = 0;
    r.reg = 0;
    r.value = live ? 1 : 0;
    r.epoch = h->epoch;
    if (!hsusb_ring_push(h->ring, &r, 1)) {
        owe_begin(h);
        return;
    }
    if (!live) {
        /* a pause should be heard at once */
        hsusb_mutex_lock(&h->lock);
        hsusb_cond_signal(&h->wake);
        hsusb_mutex_unlock(&h->lock);
    }
}

int hsusb_begin(hsusb_t *h, uint64_t cycle, unsigned sids,
                const uint8_t (*image)[HSUSB_SID_REGISTERS])
{
    hsusb_record_t records[1 + HSUSB_MAX_CHIPS * HSUSB_SID_REGISTERS];
    size_t count = 0;
    unsigned sid;
    unsigned reg;

    if (sids > HSUSB_MAX_CHIPS) {
        sids = HSUSB_MAX_CHIPS;
    }
    h->epoch++;
    memset(records, 0, sizeof records[0]);
    records[0].cycle = cycle;
    records[0].host_ns = hsusb_time_ns();
    records[0].kind = HSUSB_RECORD_BEGIN;
    records[0].value = (uint8_t)sids;
    records[0].epoch = h->epoch;
    count = 1;
    for (sid = 0; sid < sids; sid++) {
        for (reg = 0; reg < HSUSB_SID_REGISTERS; reg++) {
            hsusb_record_t *r = &records[count++];
            r->cycle = cycle;
            r->host_ns = 0;
            r->kind = HSUSB_RECORD_IMAGE;
            r->sid = (uint8_t)sid;
            r->reg = (uint8_t)reg;
            r->value = image != NULL ? image[sid][reg] : 0;
            r->epoch = h->epoch;
        }
    }
    /* cleared before the push: a request raised after it asks again */
    hsusb_atomic_store32(h->begin_owed, 0);
    if (!hsusb_ring_push(h->ring, records, count)) {
        hsusb_atomic_store32(h->begin_owed, 1);
        h->epoch_open = 0;
        return 0;
    }
    h->epoch_open = 1;
    hsusb_mutex_lock(&h->lock);
    hsusb_cond_signal(&h->wake);
    hsusb_mutex_unlock(&h->lock);
    return 1;
}

void hsusb_stop(hsusb_t *h)
{
    hsusb_record_t r;

    memset(&r, 0, sizeof r);
    r.kind = HSUSB_RECORD_STOP;
    r.epoch = h->epoch;
    h->epoch_open = 0;
    if (!hsusb_ring_push(h->ring, &r, 1)) {
        /* the ring is full: the library halts and asks for a BEGIN */
        hsusb_atomic_store32(h->begin_owed, 1);
    }
    hsusb_mutex_lock(&h->lock);
    hsusb_cond_signal(&h->wake);
    hsusb_mutex_unlock(&h->lock);
}

int hsusb_begin_owed(hsusb_t *h)
{
    return hsusb_atomic_load32(h->begin_owed) != 0;
}
