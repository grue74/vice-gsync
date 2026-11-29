/*
 * hsusb_platform.h - Clock, threads, locks and atomics for libhardsidusb.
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

/** \file   hsusb_platform.h
 * \brief   The few operating system services the library needs
 *
 * A 64-bit monotonic clock in nanoseconds, sleeping, a thread, a mutex, a
 * condition variable, 32-bit and 64-bit atomics and the service thread's
 * priority. pthreads on POSIX systems, Win32 threads on Windows (so the
 * library builds with MinGW and with MSVC alike).
 *
 * Nothing here depends on VICE.
 */

#ifndef HSUSB_PLATFORM_H
#define HSUSB_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
# ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
# endif
# ifndef NOMINMAX
#  define NOMINMAX
# endif
# include <windows.h>
#else
# include <pthread.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------ */
/* Time */

/** \brief  Monotonic time in nanoseconds since an arbitrary start
 *
 * Never goes back and never wraps in practice (64 bits of nanoseconds is
 * 292 years). mach_absolute_time() on macOS, CLOCK_MONOTONIC elsewhere on
 * POSIX, QueryPerformanceCounter() on Windows.
 */
int64_t hsusb_time_ns(void);

/** \brief  Monotonic time in microseconds (hsusb_time_ns() / 1000) */
int64_t hsusb_time_us(void);

/** \brief  Sleep for at least \a us microseconds (0 or less: yield) */
void hsusb_sleep_us(int64_t us);

/* ------------------------------------------------------------------------ */
/* Mutex and condition variable */

typedef struct hsusb_mutex_s {
#ifdef _WIN32
    CRITICAL_SECTION cs;
#else
    pthread_mutex_t m;
#endif
} hsusb_mutex_t;

typedef struct hsusb_cond_s {
#ifdef _WIN32
    CONDITION_VARIABLE cv;
#else
    pthread_cond_t c;
#endif
} hsusb_cond_t;

void hsusb_mutex_init(hsusb_mutex_t *m);
void hsusb_mutex_destroy(hsusb_mutex_t *m);
void hsusb_mutex_lock(hsusb_mutex_t *m);
void hsusb_mutex_unlock(hsusb_mutex_t *m);

void hsusb_cond_init(hsusb_cond_t *c);
void hsusb_cond_destroy(hsusb_cond_t *c);
void hsusb_cond_signal(hsusb_cond_t *c);

/** \brief  Wait on \a c with \a m held, at most \a timeout_ns
 *
 * \return  0 when signalled (or spuriously woken), 1 on timeout
 */
int hsusb_cond_timedwait(hsusb_cond_t *c, hsusb_mutex_t *m, int64_t timeout_ns);

/* ------------------------------------------------------------------------ */
/* Thread */

typedef struct hsusb_thread_s {
#ifdef _WIN32
    HANDLE handle;
#else
    pthread_t thread;
#endif
    int started;
} hsusb_thread_t;

/** \brief  Start a thread running \a fn(\a arg)
 *
 * \return  0 on success, -1 on failure
 */
int hsusb_thread_start(hsusb_thread_t *t, void (*fn)(void *arg), void *arg);

/** \brief  Wait for a thread started by hsusb_thread_start() to end */
void hsusb_thread_join(hsusb_thread_t *t);

/** \brief  Raise the calling thread for real-time service work
 *
 * macOS: the time-constraint policy (period \a period_us, computation
 * \a computation_us), with QoS user-interactive as the fallback. Windows:
 * THREAD_PRIORITY_HIGHEST. Linux: SCHED_FIFO 10 when RLIMIT_RTPRIO allows
 * it, else the lowest nice down to -11.
 *
 * \param[out]  text    what was done, for the log (may be NULL)
 * \param[in]   size    size of \a text
 */
void hsusb_thread_raise(unsigned period_us, unsigned computation_us,
                        char *text, size_t size);

/** \brief  Ask for a 1 ms system timer while a unit is open (Windows)
 *
 * Counted: every hsusb_fine_timer_begin() needs one hsusb_fine_timer_end().
 * Does nothing on other systems.
 */
void hsusb_fine_timer_begin(void);
void hsusb_fine_timer_end(void);

/* ------------------------------------------------------------------------ */
/* Atomics
 *
 * Sequentially consistent loads, stores, exchange and add on aligned 32-bit
 * and 64-bit integers. GCC and clang builtins, Interlocked functions on
 * MSVC.
 */

#if defined(_MSC_VER) && !defined(__clang__)

# define hsusb_atomic_load32(p)      ((uint32_t)InterlockedCompareExchange((volatile LONG *)(p), 0, 0))
# define hsusb_atomic_store32(p, v)  ((void)InterlockedExchange((volatile LONG *)(p), (LONG)(v)))
# define hsusb_atomic_add32(p, v)    ((uint32_t)InterlockedExchangeAdd((volatile LONG *)(p), (LONG)(v)) + (uint32_t)(v))
# define hsusb_atomic_xchg32(p, v)   ((uint32_t)InterlockedExchange((volatile LONG *)(p), (LONG)(v)))
# define hsusb_atomic_load64(p)      ((uint64_t)InterlockedCompareExchange64((volatile LONG64 *)(p), 0, 0))
# define hsusb_atomic_store64(p, v)  ((void)InterlockedExchange64((volatile LONG64 *)(p), (LONG64)(v)))

#else

# define hsusb_atomic_load32(p)      __atomic_load_n((p), __ATOMIC_SEQ_CST)
# define hsusb_atomic_store32(p, v)  __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)
# define hsusb_atomic_add32(p, v)    __atomic_add_fetch((p), (v), __ATOMIC_SEQ_CST)
# define hsusb_atomic_xchg32(p, v)   __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
# define hsusb_atomic_load64(p)      __atomic_load_n((p), __ATOMIC_SEQ_CST)
# define hsusb_atomic_store64(p, v)  __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)

#endif

/* ------------------------------------------------------------------------ */
/* Small helpers */

/** \brief  snprintf() that always terminates and never warns about truncation */
void hsusb_format(char *buf, size_t size, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;

#ifdef __cplusplus
}
#endif

#endif
