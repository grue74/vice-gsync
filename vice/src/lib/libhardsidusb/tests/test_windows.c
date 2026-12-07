/*
 * test_windows.c - Tests of libhardsidusb's Windows code (Windows only).
 *
 * Written by
 *  Max A. Vilkki a.k.a. codise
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

/** \file   test_windows.c
 * \brief   The Win32 side of hsusb_platform.c and hsusb_windows.c
 *
 * The other tests run the library against a simulated unit with a fake
 * clock, so on Windows they touch little of what is Windows' own: the
 * QueryPerformanceCounter() clock, Sleep(), the critical section and
 * condition variable, the thread priority, the 1 ms timer, and the search
 * for libusb's completion thread. These run them for real (no unit needed).
 * Built by the Makefile on MinGW only.
 */

#ifndef _WIN32
#error "test_windows.c is for Windows only"
#endif

#include <process.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hsusb_platform.h"
#include "hsusb_transport.h"
#include "hsusb_windows.h"
#include "hsusb_test.h"

/* ------------------------------------------------------------------------ */
/* Helpers */

/* The system timer's current resolution, in 100 ns units (0: unknown). */
static unsigned long timer_resolution(void)
{
    typedef LONG (WINAPI *query_t)(PULONG, PULONG, PULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    query_t query;
    ULONG coarsest = 0;
    ULONG finest = 0;
    ULONG current = 0;

    if (ntdll == NULL) {
        return 0;
    }
    query = (query_t)(void (*)(void))GetProcAddress(ntdll, "NtQueryTimerResolution");
    if (query == NULL || query(&coarsest, &finest, &current) < 0) {
        return 0;
    }
    return current;
}

/* A thread of our own, started with _beginthreadex() as libusb's is. */
typedef struct waiter_s {
    HANDLE port;            /* wait on this completion port, or */
    HANDLE event;           /* on this event */
    volatile LONG id;
    HANDLE handle;
} waiter_t;

static unsigned __stdcall waiter_main(void *p)
{
    waiter_t *w = p;
    DWORD bytes;
    ULONG_PTR key;
    OVERLAPPED *overlapped;

    InterlockedExchange(&w->id, (LONG)GetCurrentThreadId());
    if (w->port != NULL) {
        GetQueuedCompletionStatus(w->port, &bytes, &key, &overlapped, INFINITE);
    } else {
        WaitForSingleObject(w->event, INFINITE);
    }
    return 0;
}

static void waiter_start(waiter_t *w, int on_port)
{
    memset(w, 0, sizeof *w);
    if (on_port) {
        w->port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    } else {
        w->event = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    w->handle = (HANDLE)_beginthreadex(NULL, 0, waiter_main, w, 0, NULL);
    /* Until it is in its wait (as the system sees it). */
    while (InterlockedCompareExchange(&w->id, 0, 0) == 0) {
        Sleep(1);
    }
    Sleep(50);
}

static void waiter_stop(waiter_t *w)
{
    if (w->port != NULL) {
        PostQueuedCompletionStatus(w->port, 0, 0, NULL);
    } else {
        SetEvent(w->event);
    }
    WaitForSingleObject(w->handle, INFINITE);
    CloseHandle(w->handle);
    CloseHandle(w->port != NULL ? w->port : w->event);
}

/* ------------------------------------------------------------------------ */
/* Time */

HSUSB_TEST(clock_is_monotonic_and_consistent)
{
    int64_t last = hsusb_time_ns();
    int backwards = 0;
    int i;

    for (i = 0; i < 200000; i++) {
        int64_t now = hsusb_time_ns();
        if (now < last) {
            backwards++;
        }
        last = now;
    }
    CHECK_EQ(backwards, 0);
    {
        int64_t ns = hsusb_time_ns();
        int64_t us = hsusb_time_us();
        CHECK(us >= ns / 1000);
        CHECK(us - ns / 1000 < 1000000);
    }
}

HSUSB_TEST(clock_runs_at_the_right_rate)
{
    /* Against the tick count over half a second: within 2 %. */
    ULONGLONG tick0 = GetTickCount64();
    int64_t t0 = hsusb_time_ns();
    int64_t elapsed;
    ULONGLONG ticks;

    Sleep(500);
    elapsed = hsusb_time_ns() - t0;
    ticks = GetTickCount64() - tick0;
    CHECK(elapsed > 0);
    CHECK((double)elapsed / 1e6 > (double)ticks * 0.98 - 16.0);
    CHECK((double)elapsed / 1e6 < (double)ticks * 1.02 + 16.0);
}

HSUSB_TEST(sleep_is_at_least_as_long_as_asked)
{
    static const int64_t asked[] = { 1, 999, 1000, 1001, 1500, 5000, 20000 };
    size_t i;

    hsusb_fine_timer_begin();
    for (i = 0; i < sizeof asked / sizeof asked[0]; i++) {
        int64_t t0 = hsusb_time_us();
        int64_t slept;

        hsusb_sleep_us(asked[i]);
        slept = hsusb_time_us() - t0;
        /* Sleep() may come back a fraction of a timer tick early. */
        CHECK(slept >= asked[i] - 500);
        CHECK(slept < asked[i] + 100000);
    }
    hsusb_fine_timer_end();
}

HSUSB_TEST(sleep_zero_or_less_yields)
{
    int64_t t0 = hsusb_time_us();

    hsusb_sleep_us(0);
    hsusb_sleep_us(-5);
    CHECK(hsusb_time_us() - t0 < 50000);
}

HSUSB_TEST(fine_timer_gives_1_ms_sleeps)
{
    int64_t t0;
    int64_t mean;
    unsigned long resolution;
    int i;

    hsusb_fine_timer_begin();
    resolution = timer_resolution();
    if (resolution != 0) {
        /* 1 ms or finer (100 ns units), while ours is held. */
        CHECK(resolution <= 10000);
    }
    t0 = hsusb_time_us();
    for (i = 0; i < 50; i++) {
        hsusb_sleep_us(1000);
    }
    mean = (hsusb_time_us() - t0) / 50;
    printf("  fine timer: resolution %.3f ms, Sleep(1) %.3f ms on average\n",
           resolution / 10000.0, mean / 1000.0);
    /* 15.6 ms without it. */
    CHECK(mean < 4000);
    hsusb_fine_timer_end();
}

HSUSB_TEST(fine_timer_is_counted)
{
    /* An end without its begin does nothing; nested begins need as many
     * ends. Nothing to see from here but that it doesn't break: the
     * resolution afterwards is someone else's. */
    hsusb_fine_timer_end();
    hsusb_fine_timer_begin();
    hsusb_fine_timer_begin();
    hsusb_fine_timer_end();
    {
        unsigned long resolution = timer_resolution();
        if (resolution != 0) {
            CHECK(resolution <= 10000);     /* one begin still held */
        }
    }
    hsusb_fine_timer_end();
    hsusb_fine_timer_end();
    hsusb_fine_timer_begin();
    hsusb_fine_timer_end();
}

/* ------------------------------------------------------------------------ */
/* Mutex and condition variable */

typedef struct counter_s {
    hsusb_mutex_t lock;
    long value;
} counter_t;

static void count_up(void *p)
{
    counter_t *c = p;
    int i;

    for (i = 0; i < 200000; i++) {
        hsusb_mutex_lock(&c->lock);
        c->value++;
        hsusb_mutex_unlock(&c->lock);
    }
}

HSUSB_TEST(mutex_excludes)
{
    counter_t c;
    hsusb_thread_t threads[4];
    int i;

    hsusb_mutex_init(&c.lock);
    c.value = 0;
    for (i = 0; i < 4; i++) {
        CHECK_EQ(hsusb_thread_start(&threads[i], count_up, &c), 0);
    }
    for (i = 0; i < 4; i++) {
        hsusb_thread_join(&threads[i]);
        CHECK_EQ(threads[i].started, 0);
    }
    CHECK_EQ(c.value, 4 * 200000);
    hsusb_mutex_destroy(&c.lock);
}

HSUSB_TEST(cond_times_out)
{
    static const int64_t timeouts_ns[] = { 1, 500000, 1000000, 2500000, 20000000 };
    hsusb_mutex_t m;
    hsusb_cond_t c;
    size_t i;

    hsusb_mutex_init(&m);
    hsusb_cond_init(&c);
    hsusb_fine_timer_begin();
    hsusb_mutex_lock(&m);
    for (i = 0; i < sizeof timeouts_ns / sizeof timeouts_ns[0]; i++) {
        int64_t t0 = hsusb_time_ns();
        int timed_out = 0;
        int64_t waited;

        /* A spurious wake returns 0: wait out the rest. */
        while (!timed_out && hsusb_time_ns() - t0 < timeouts_ns[i]) {
            timed_out = hsusb_cond_timedwait(&c, &m, timeouts_ns[i] - (hsusb_time_ns() - t0));
        }
        waited = hsusb_time_ns() - t0;
        CHECK(waited >= timeouts_ns[i] - 500000);
        CHECK(waited < timeouts_ns[i] + 100000000);
    }
    /* Zero and less: at once, as a timeout. */
    {
        int64_t t0 = hsusb_time_ns();
        CHECK_EQ(hsusb_cond_timedwait(&c, &m, 0), 1);
        CHECK_EQ(hsusb_cond_timedwait(&c, &m, -1000), 1);
        CHECK(hsusb_time_ns() - t0 < 50000000);
    }
    hsusb_mutex_unlock(&m);
    hsusb_fine_timer_end();
    hsusb_cond_destroy(&c);
    hsusb_mutex_destroy(&m);
}

typedef struct signaller_s {
    hsusb_mutex_t m;
    hsusb_cond_t c;
    volatile int flag;
} signaller_t;

static void signal_later(void *p)
{
    signaller_t *s = p;

    Sleep(100);
    hsusb_mutex_lock(&s->m);
    s->flag = 1;
    hsusb_cond_signal(&s->c);
    hsusb_mutex_unlock(&s->m);
}

/* A wait longer than a DWORD of milliseconds (clamped below INFINITE) still
 * wakes on a signal. */
static void wait_for_signal(int64_t timeout_ns)
{
    signaller_t s;
    hsusb_thread_t thread;
    int64_t t0;
    int timeouts = 0;

    hsusb_mutex_init(&s.m);
    hsusb_cond_init(&s.c);
    s.flag = 0;
    t0 = hsusb_time_ns();
    hsusb_mutex_lock(&s.m);
    CHECK_EQ(hsusb_thread_start(&thread, signal_later, &s), 0);
    while (!s.flag && hsusb_time_ns() - t0 < 5000000000LL) {
        /* A spurious wake may return 0 early, but a timeout must not come:
         * a length cut short (a DWORD wrapped to a few ms) would. */
        timeouts += hsusb_cond_timedwait(&s.c, &s.m, timeout_ns);
    }
    hsusb_mutex_unlock(&s.m);
    hsusb_thread_join(&thread);
    CHECK_EQ(s.flag, 1);
    CHECK_EQ(timeouts, 0);
    CHECK(hsusb_time_ns() - t0 < 2000000000LL);
    hsusb_cond_destroy(&s.c);
    hsusb_mutex_destroy(&s.m);
}

HSUSB_TEST(cond_wakes_on_signal)
{
    wait_for_signal(10000000000LL);                         /* 10 s */
    wait_for_signal((int64_t)0xFFFFFFFE * 1000000 - 1);     /* just under the clamp */
    wait_for_signal((int64_t)0xFFFFFFFE * 1000000);         /* at it */
    wait_for_signal((int64_t)0x100000000LL * 1000000);      /* 2^32 ms: 0 if truncated */
    wait_for_signal((int64_t)0x100000005LL * 1000000);      /* 5 ms if truncated */
    wait_for_signal(INT64_MAX);                             /* far past it */
}

/* ------------------------------------------------------------------------ */
/* The service thread's priority */

typedef struct raised_s {
    char text[160];
    int priority;
} raised_t;

static void raise_self(void *p)
{
    raised_t *r = p;

    hsusb_thread_raise(1000, 500, r->text, sizeof r->text);
    r->priority = GetThreadPriority(GetCurrentThread());
    hsusb_thread_raise(1000, 500, NULL, 0);     /* no text wanted */
}

HSUSB_TEST(thread_raise_sets_highest)
{
    raised_t r;
    hsusb_thread_t thread;

    memset(&r, 0, sizeof r);
    CHECK_EQ(hsusb_thread_start(&thread, raise_self, &r), 0);
    hsusb_thread_join(&thread);
    CHECK_EQ(r.priority, THREAD_PRIORITY_HIGHEST);
    CHECK(strcmp(r.text, "THREAD_PRIORITY_HIGHEST") == 0);
}

/* ------------------------------------------------------------------------ */
/* libusb's completion thread */

static int in_snapshot(const hsusb_win_threads_t *s, unsigned long id)
{
    int i;

    for (i = 0; i < s->count; i++) {
        if (s->ids[i] == id) {
            return 1;
        }
    }
    return 0;
}

HSUSB_TEST(snapshot_has_this_thread)
{
    hsusb_win_threads_t snap;

    memset(&snap, 0, sizeof snap);
    hsusb_win_thread_snapshot(&snap);
    CHECK(snap.count >= 1);
    CHECK(snap.count <= HSUSB_WIN_MAX_THREADS);
    CHECK(in_snapshot(&snap, GetCurrentThreadId()));
}

HSUSB_TEST(raises_only_new_completion_port_threads)
{
    waiter_t old_port;
    waiter_t new_port;
    waiter_t new_event;
    hsusb_win_threads_t before;

    /* There before the snapshot: left alone. */
    waiter_start(&old_port, 1);
    hsusb_win_thread_snapshot(&before);
    CHECK(in_snapshot(&before, (unsigned long)old_port.id));

    /* New, but waiting on an event, not a port: left alone. */
    waiter_start(&new_event, 0);
    CHECK_EQ(hsusb_win_raise_new_completion_threads(&before, 50), 0);
    CHECK_EQ(GetThreadPriority(new_event.handle), THREAD_PRIORITY_NORMAL);

    /* New and on a port, started in the C runtime as libusb's: raised. */
    waiter_start(&new_port, 1);
    CHECK_EQ(hsusb_win_raise_new_completion_threads(&before, 2000), 1);
    CHECK_EQ(GetThreadPriority(new_port.handle), THREAD_PRIORITY_TIME_CRITICAL);
    CHECK_EQ(GetThreadPriority(old_port.handle), THREAD_PRIORITY_NORMAL);
    CHECK_EQ(GetThreadPriority(new_event.handle), THREAD_PRIORITY_NORMAL);

    waiter_stop(&new_port);
    waiter_stop(&new_event);
    waiter_stop(&old_port);
}

HSUSB_TEST(raise_gives_up_after_its_patience)
{
    hsusb_win_threads_t now;
    int64_t t0;
    int64_t waited;

    hsusb_win_thread_snapshot(&now);
    t0 = hsusb_time_us();
    CHECK_EQ(hsusb_win_raise_new_completion_threads(&now, 200), 0);
    waited = hsusb_time_us() - t0;
    CHECK(waited >= 150000);
    CHECK(waited < 3000000);
}

/* ------------------------------------------------------------------------ */
/* The device tree (whatever is plugged in: only what holds on any machine) */

HSUSB_TEST(unusable_units_answers)
{
    hsusb_unusable_unit_t units[8];
    int count = hsusb_win_unusable_units(units, 8);
    int i;

    CHECK(count >= 0);
    CHECK_EQ(hsusb_win_unusable_units(NULL, 0), count);
    for (i = 0; i < count && i < 8; i++) {
        CHECK(units[i].reason == HSUSB_UNUSABLE_NO_DRIVER
              || units[i].reason == HSUSB_UNUSABLE_NO_BANDWIDTH);
        CHECK(units[i].product_id != 0);
    }
    printf("  unusable HardSID units: %d\n", count);
}

HSUSB_TEST(audio_beside_answers)
{
    char names[512];
    char tiny[4];
    int count;

    memset(names, 'x', sizeof names);
    count = hsusb_win_audio_beside(names, sizeof names);
    CHECK(count >= 0);
    CHECK(memchr(names, '\0', sizeof names) != NULL);
    CHECK((count == 0) == (names[0] == '\0'));
    printf("  USB audio beside a HardSID: %d%s%s\n", count, count ? ": " : "", names);

    /* Cut short, still terminated, the same count. */
    memset(tiny, 'x', sizeof tiny);
    CHECK_EQ(hsusb_win_audio_beside(tiny, sizeof tiny), count);
    CHECK(memchr(tiny, '\0', sizeof tiny) != NULL);
    CHECK_EQ(hsusb_win_audio_beside(NULL, 0), count);
}

HSUSB_TEST_MAIN(
    HSUSB_TEST_ENTRY(clock_is_monotonic_and_consistent),
    HSUSB_TEST_ENTRY(clock_runs_at_the_right_rate),
    HSUSB_TEST_ENTRY(sleep_is_at_least_as_long_as_asked),
    HSUSB_TEST_ENTRY(sleep_zero_or_less_yields),
    HSUSB_TEST_ENTRY(fine_timer_gives_1_ms_sleeps),
    HSUSB_TEST_ENTRY(fine_timer_is_counted),
    HSUSB_TEST_ENTRY(mutex_excludes),
    HSUSB_TEST_ENTRY(cond_times_out),
    HSUSB_TEST_ENTRY(cond_wakes_on_signal),
    HSUSB_TEST_ENTRY(thread_raise_sets_highest),
    HSUSB_TEST_ENTRY(snapshot_has_this_thread),
    HSUSB_TEST_ENTRY(raises_only_new_completion_port_threads),
    HSUSB_TEST_ENTRY(raise_gives_up_after_its_patience),
    HSUSB_TEST_ENTRY(unusable_units_answers),
    HSUSB_TEST_ENTRY(audio_beside_answers)
)
