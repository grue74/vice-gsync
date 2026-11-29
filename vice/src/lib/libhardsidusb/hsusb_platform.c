/*
 * hsusb_platform.c - Clock, threads and locks for libhardsidusb.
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

/** \file   hsusb_platform.c
 * \brief   The few operating system services the library needs
 *
 * pthreads and the POSIX clock on macOS, Linux and the BSDs; Win32 threads,
 * QueryPerformanceCounter() and the multimedia timer on Windows (link with
 * winmm). The service thread's priority is ported from flipSID's
 * src/platform/thread_priority.cpp, the fine timer from
 * src/hardsid/windows_usb.cpp.
 */

/* Feature macros before any system header: the clock, nanosleep() and the
 * scheduler calls are outside strict C99. */
#if !defined(_WIN32)
# if defined(__linux__) && !defined(_GNU_SOURCE)
#  define _GNU_SOURCE
# endif
# if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#  define _DARWIN_C_SOURCE
# endif
# if !defined(_POSIX_C_SOURCE) && !defined(__APPLE__) && !defined(__linux__)
#  define _POSIX_C_SOURCE 200809L
# endif
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hsusb_platform.h"

#if defined(_WIN32)
# include <process.h>
# include <mmsystem.h>
#else
# include <errno.h>
# include <sched.h>
# include <time.h>
# include <unistd.h>
#endif

#if defined(__APPLE__)
# include <mach/mach.h>
# include <mach/mach_time.h>
# include <mach/thread_policy.h>
# include <sys/qos.h>
#endif

#if defined(__linux__)
# include <sys/resource.h>
# include <sys/syscall.h>
#endif

/* ------------------------------------------------------------------------ */
/* Small helpers */

void hsusb_format(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;

    if (buf == NULL || size == 0) {
        return;
    }
    va_start(ap, fmt);
    if (vsnprintf(buf, size, fmt, ap) < 0) {
        buf[0] = '\0';
    }
    va_end(ap);
    buf[size - 1] = '\0';
}

/* ------------------------------------------------------------------------ */
/* Time */

#if defined(_WIN32)

int64_t hsusb_time_ns(void)
{
    static LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    int64_t freq;

    if (frequency.QuadPart == 0) {
        QueryPerformanceFrequency(&frequency);
    }
    QueryPerformanceCounter(&counter);
    freq = frequency.QuadPart;
    /* In two parts, so the product can't overflow. */
    return (counter.QuadPart / freq) * 1000000000LL
           + (counter.QuadPart % freq) * 1000000000LL / freq;
}

void hsusb_sleep_us(int64_t us)
{
    if (us <= 0) {
        Sleep(0);
        return;
    }
    /* At least as long as asked: whole milliseconds, rounded up. */
    Sleep((DWORD)((us + 999) / 1000));
}

#elif defined(__APPLE__)

int64_t hsusb_time_ns(void)
{
    static mach_timebase_info_data_t timebase;
    uint64_t t;

    if (timebase.denom == 0) {
        mach_timebase_info(&timebase);
    }
    t = mach_absolute_time();
    /* 1/1 on Intel, 125/3 on Apple silicon; in two parts, so the product
     * can't overflow. */
    return (int64_t)((t / timebase.denom) * timebase.numer
                     + (t % timebase.denom) * timebase.numer / timebase.denom);
}

#else

int64_t hsusb_time_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

#endif

#if !defined(_WIN32)

void hsusb_sleep_us(int64_t us)
{
    struct timespec req;
    struct timespec rem;

    if (us <= 0) {
        sched_yield();
        return;
    }
    req.tv_sec = (time_t)(us / 1000000);
    req.tv_nsec = (long)((us % 1000000) * 1000);
    while (nanosleep(&req, &rem) != 0 && errno == EINTR) {
        req = rem;
    }
}

#endif

int64_t hsusb_time_us(void)
{
    return hsusb_time_ns() / 1000;
}

/* ------------------------------------------------------------------------ */
/* Mutex and condition variable */

#if defined(_WIN32)

void hsusb_mutex_init(hsusb_mutex_t *m)
{
    InitializeCriticalSection(&m->cs);
}

void hsusb_mutex_destroy(hsusb_mutex_t *m)
{
    DeleteCriticalSection(&m->cs);
}

void hsusb_mutex_lock(hsusb_mutex_t *m)
{
    EnterCriticalSection(&m->cs);
}

void hsusb_mutex_unlock(hsusb_mutex_t *m)
{
    LeaveCriticalSection(&m->cs);
}

void hsusb_cond_init(hsusb_cond_t *c)
{
    InitializeConditionVariable(&c->cv);
}

void hsusb_cond_destroy(hsusb_cond_t *c)
{
    /* A CONDITION_VARIABLE needs no clean-up. */
    (void)c;
}

void hsusb_cond_signal(hsusb_cond_t *c)
{
    WakeConditionVariable(&c->cv);
}

int hsusb_cond_timedwait(hsusb_cond_t *c, hsusb_mutex_t *m, int64_t timeout_ns)
{
    DWORD ms;

    if (timeout_ns <= 0) {
        ms = 0;
    } else if (timeout_ns >= (int64_t)0xFFFFFFFE * 1000000) {
        ms = 0xFFFFFFFE;    /* INFINITE is 0xFFFFFFFF: stay below it */
    } else {
        ms = (DWORD)((timeout_ns + 999999) / 1000000);
    }
    if (SleepConditionVariableCS(&c->cv, &m->cs, ms)) {
        return 0;
    }
    return GetLastError() == ERROR_TIMEOUT ? 1 : 0;
}

#else

void hsusb_mutex_init(hsusb_mutex_t *m)
{
    pthread_mutex_init(&m->m, NULL);
}

void hsusb_mutex_destroy(hsusb_mutex_t *m)
{
    pthread_mutex_destroy(&m->m);
}

void hsusb_mutex_lock(hsusb_mutex_t *m)
{
    pthread_mutex_lock(&m->m);
}

void hsusb_mutex_unlock(hsusb_mutex_t *m)
{
    pthread_mutex_unlock(&m->m);
}

void hsusb_cond_init(hsusb_cond_t *c)
{
#if defined(__APPLE__)
    /* Waits are relative (pthread_cond_timedwait_relative_np()): no clock
     * to choose. */
    pthread_cond_init(&c->c, NULL);
#else
    /* On the monotonic clock, so a change of the wall clock can't stretch or
     * cut a wait. */
    pthread_condattr_t attr;

    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&c->c, &attr);
    pthread_condattr_destroy(&attr);
#endif
}

void hsusb_cond_destroy(hsusb_cond_t *c)
{
    pthread_cond_destroy(&c->c);
}

void hsusb_cond_signal(hsusb_cond_t *c)
{
    pthread_cond_signal(&c->c);
}

int hsusb_cond_timedwait(hsusb_cond_t *c, hsusb_mutex_t *m, int64_t timeout_ns)
{
    struct timespec ts;
    int result;

    if (timeout_ns < 0) {
        timeout_ns = 0;
    }
#if defined(__APPLE__)
    ts.tv_sec = (time_t)(timeout_ns / 1000000000LL);
    ts.tv_nsec = (long)(timeout_ns % 1000000000LL);
    result = pthread_cond_timedwait_relative_np(&c->c, &m->m, &ts);
#else
    {
        struct timespec now;
        int64_t nsec;

        clock_gettime(CLOCK_MONOTONIC, &now);
        nsec = (int64_t)now.tv_nsec + timeout_ns % 1000000000LL;
        ts.tv_sec = now.tv_sec + (time_t)(timeout_ns / 1000000000LL) + (time_t)(nsec / 1000000000LL);
        ts.tv_nsec = (long)(nsec % 1000000000LL);
    }
    result = pthread_cond_timedwait(&c->c, &m->m, &ts);
#endif
    return result == ETIMEDOUT ? 1 : 0;
}

#endif

/* ------------------------------------------------------------------------ */
/* Thread */

/* What the new thread runs; freed by the thread itself. */
typedef struct thread_start_s {
    void (*fn)(void *arg);
    void *arg;
} thread_start_t;

#if defined(_WIN32)

static unsigned __stdcall thread_main(void *p)
{
    thread_start_t start = *(thread_start_t *)p;

    free(p);
    start.fn(start.arg);
    return 0;
}

int hsusb_thread_start(hsusb_thread_t *t, void (*fn)(void *arg), void *arg)
{
    thread_start_t *start = malloc(sizeof *start);
    uintptr_t handle;

    t->started = 0;
    if (start == NULL) {
        return -1;
    }
    start->fn = fn;
    start->arg = arg;
    handle = _beginthreadex(NULL, 0, thread_main, start, 0, NULL);
    if (handle == 0) {
        free(start);
        return -1;
    }
    t->handle = (HANDLE)handle;
    t->started = 1;
    return 0;
}

void hsusb_thread_join(hsusb_thread_t *t)
{
    if (!t->started) {
        return;
    }
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    t->started = 0;
}

#else

static void *thread_main(void *p)
{
    thread_start_t start = *(thread_start_t *)p;

    free(p);
    start.fn(start.arg);
    return NULL;
}

int hsusb_thread_start(hsusb_thread_t *t, void (*fn)(void *arg), void *arg)
{
    thread_start_t *start = malloc(sizeof *start);

    t->started = 0;
    if (start == NULL) {
        return -1;
    }
    start->fn = fn;
    start->arg = arg;
    if (pthread_create(&t->thread, NULL, thread_main, start) != 0) {
        free(start);
        return -1;
    }
    t->started = 1;
    return 0;
}

void hsusb_thread_join(hsusb_thread_t *t)
{
    if (!t->started) {
        return;
    }
    pthread_join(t->thread, NULL);
    t->started = 0;
}

#endif

/* ------------------------------------------------------------------------ */
/* The service thread's priority */

#if defined(__linux__)

/* Below PipeWire's and JACK's own threads (88 and 83 by default, rtkit's cap
 * is 20) and below an audio callback thread, whose work we feed: ours only
 * has to beat the time-sharing threads. */
#define LINUX_REALTIME_PRIORITY 10
/* What PipeWire's own threads get when they can't have real time
 * (pipewire.conf). */
#define LINUX_LOWEST_NICE       (-11)
/* miniaudio's callback thread's (MA_PTHREAD_REALTIME_THREAD_PRIORITY), the
 * one flipSID feeds: real time for ours only when that is allowed too. */
#define LINUX_CALLBACK_PRIORITY 11
/* Below any nice there is: getpriority() failed. */
#define UNKNOWN_NICE            100

#ifndef SCHED_RESET_ON_FORK
# define SCHED_RESET_ON_FORK    0x40000000
#endif

/* RLIMIT_RTPRIO: the highest SCHED_FIFO priority an unprivileged thread may
 * take, 0 on a stock system; realtime groups and PAM limits (audio setups)
 * raise it. Ours only when the callback's is allowed too: real time for the
 * threads that feed it and not for the callback would starve the consumer
 * instead. */
static int realtime_allowed(void)
{
    struct rlimit limit;

    if (getrlimit(RLIMIT_RTPRIO, &limit) != 0) {
        return 0;
    }
    return limit.rlim_cur == RLIM_INFINITY || limit.rlim_cur >= LINUX_CALLBACK_PRIORITY
           ? LINUX_REALTIME_PRIORITY : 0;
}

/* RLIMIT_NICE allows a nice down to 20 - its value (0 on a stock system: no
 * lower than 20, so no raise at all). */
static int lowest_nice_allowed(void)
{
    struct rlimit limit;

    if (getrlimit(RLIMIT_NICE, &limit) != 0) {
        return 20;
    }
    if (limit.rlim_cur == RLIM_INFINITY || limit.rlim_cur > 40) {
        return -20;
    }
    return 20 - (int)limit.rlim_cur;
}

/* The calling thread's nice, lowered first as far as the limits allow (down
 * to LINUX_LOWEST_NICE); UNKNOWN_NICE when the kernel won't say. On Linux
 * PRIO_PROCESS with a thread id sets that thread alone. */
static int lower_own_nice(int *lowered)
{
    id_t tid = (id_t)syscall(SYS_gettid);
    int current;
    int target;

    *lowered = 0;
    errno = 0;
    current = getpriority(PRIO_PROCESS, tid);
    if (errno != 0) {
        return UNKNOWN_NICE;
    }
    target = lowest_nice_allowed();
    if (target < LINUX_LOWEST_NICE) {
        target = LINUX_LOWEST_NICE;
    }
    if (target < current && setpriority(PRIO_PROCESS, tid, target) == 0) {
        *lowered = 1;
        return target;
    }
    return current;
}

#endif

#if defined(__APPLE__)

static uint32_t mach_ticks(unsigned us, const mach_timebase_info_data_t *timebase)
{
    /* 1/1 on Intel, 125/3 on Apple silicon. */
    return (uint32_t)((uint64_t)us * 1000 * timebase->denom / timebase->numer);
}

/* A time-constraint policy for the calling thread, with its constraint at
 * the period. */
static kern_return_t set_time_constraint(unsigned period_us, unsigned computation_us)
{
    mach_timebase_info_data_t timebase;
    thread_time_constraint_policy_data_t policy;

    mach_timebase_info(&timebase);
    memset(&policy, 0, sizeof policy);
    policy.period = mach_ticks(period_us, &timebase);
    policy.computation = mach_ticks(computation_us, &timebase);
    policy.constraint = policy.period;
    policy.preemptible = TRUE;
    /* pthread_mach_thread_np() takes no port reference, unlike
     * mach_thread_self(). */
    return thread_policy_set(pthread_mach_thread_np(pthread_self()),
                             THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&policy,
                             THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

#endif

void hsusb_thread_raise(unsigned period_us, unsigned computation_us,
                        char *text, size_t size)
{
    char done[160];

    hsusb_format(done, sizeof done, "default priority");
#if defined(__APPLE__)
    {
        kern_return_t result;

        /* QoS first: what the thread keeps if the kernel refuses the policy.
         * The policy is for the thread's life, since a thread that had one
         * can't take a QoS again (pthread_set_qos_class_self_np() says
         * EPERM). It acts on this thread alone, and ours blocks while
         * idle. */
        if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0) {
            hsusb_format(done, sizeof done, "QoS user-interactive");
        }
        result = set_time_constraint(period_us, computation_us);
        if (result == KERN_SUCCESS) {
            hsusb_format(done, sizeof done, "time-constraint %g/%g ms",
                         period_us / 1000.0, computation_us / 1000.0);
        } else {
            char base[sizeof done];
            hsusb_format(base, sizeof base, "%s", done);
            hsusb_format(done, sizeof done, "%s (time-constraint refused, error %d)",
                         base, (int)result);
        }
    }
#elif defined(_WIN32)
    (void)period_us;
    (void)computation_us;
    if (SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0) {
        hsusb_format(done, sizeof done, "THREAD_PRIORITY_HIGHEST");
    }
#elif defined(__linux__)
    {
        /* Real time first: a nice only weighs the thread's share against the
         * time-sharing threads, and a load at a lower nice than ours starved
         * flipSID's HardSID. Reset on fork, so a process started later
         * doesn't inherit it. */
        int priority = realtime_allowed();
        struct sched_param param;

        (void)period_us;
        (void)computation_us;
        memset(&param, 0, sizeof param);
        param.sched_priority = priority;
        if (priority > 0 && sched_setscheduler(0, SCHED_FIFO | SCHED_RESET_ON_FORK, &param) == 0) {
            hsusb_format(done, sizeof done, "SCHED_FIFO %d", priority);
        } else {
            int lowered = 0;
            int nice = lower_own_nice(&lowered);
            /* RLIMIT_RTPRIO allowed it but the kernel didn't, or the limit is
             * under 11. */
            const char *why = priority > 0 ? "SCHED_FIFO refused" : "no RLIMIT_RTPRIO";
            /* Lowered now, or already at our target (raised before on this
             * thread). */
            if (lowered || nice <= LINUX_LOWEST_NICE) {
                hsusb_format(done, sizeof done, "nice %d (%s)", nice, why);
            } else if (nice != UNKNOWN_NICE) {
                hsusb_format(done, sizeof done,
                             "default priority, nice %d (%s, no RLIMIT_NICE)", nice, why);
            }
        }
    }
#else
    (void)period_us;
    (void)computation_us;
#endif
    if (text != NULL && size > 0) {
        hsusb_format(text, size, "%s", done);
    }
}

/* ------------------------------------------------------------------------ */
/* The fine timer (Windows) */

#if defined(_WIN32)

static volatile LONG fine_timer_count = 0;

void hsusb_fine_timer_begin(void)
{
#if defined(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION)
    /* Once is enough, and a Windows without it (10 before 22H2's SDK says
     * so) refuses it harmlessly: the resolution is then kept as long as the
     * window is visible. */
    static volatile LONG throttling_done = 0;

    if (InterlockedExchange(&throttling_done, 1) == 0) {
        /* Looked up at run time: MinGW declares SetProcessInformation only
         * for _WIN32_WINNT >= 0x0602 (its default is 0x0601), and Windows 7
         * doesn't have it at all, so a direct call wouldn't even load there. */
        typedef BOOL (WINAPI *set_process_information_t)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
        HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
        set_process_information_t set_process_information = NULL;

        if (kernel32 != NULL) {
            set_process_information = (set_process_information_t)(void (*)(void))
                GetProcAddress(kernel32, "SetProcessInformation");
        }
        if (set_process_information != NULL) {
            PROCESS_POWER_THROTTLING_STATE state;

            memset(&state, 0, sizeof state);
            state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
            state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
            state.StateMask = 0;    /* never ignored */
            set_process_information(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof state);
        }
    }
#endif
    InterlockedIncrement(&fine_timer_count);
    timeBeginPeriod(1);
}

void hsusb_fine_timer_end(void)
{
    /* Never below 0: an end without its begin does nothing. */
    for (;;) {
        LONG count = fine_timer_count;
        if (count <= 0) {
            return;
        }
        if (InterlockedCompareExchange(&fine_timer_count, count - 1, count) == count) {
            break;
        }
    }
    timeEndPeriod(1);
}

#else

void hsusb_fine_timer_begin(void)
{
}

void hsusb_fine_timer_end(void)
{
}

#endif
