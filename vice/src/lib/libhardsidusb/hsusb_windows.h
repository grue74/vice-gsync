/*
 * hsusb_windows.h - Windows-only helpers of libhardsidusb.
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

/** \file   hsusb_windows.h
 * \brief   What the libusb transport needs from Windows itself
 *
 * - The units libusb can't see. Its Windows backend lists only devices it
 *   can open, so a unit with no WinUSB (no driver, or the vendor's) or one
 *   whose WinUSB failed to start for lack of bandwidth is invisible. Found
 *   through CfgMgr32 so that the log can say what to do.
 * - The priority of libusb's completion thread. libusb's Windows backend
 *   completes every transfer on a thread of its own, at normal priority; a
 *   busy machine starved it and the unit's queue ran dry whatever priority
 *   the service thread had (flipSID #448). The thread is found by what it
 *   does (it waits on an I/O completion port and doesn't start in ntdll)
 *   and raised to THREAD_PRIORITY_TIME_CRITICAL. A heuristic on
 *   undocumented NT structures: when it finds nothing it does nothing.
 */

#ifndef HSUSB_WINDOWS_H
#define HSUSB_WINDOWS_H

#include <stddef.h>

#include "hsusb_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32

#define HSUSB_WIN_MAX_THREADS 512

/** \brief  This process's thread ids at one moment */
typedef struct hsusb_win_threads_s {
    unsigned long ids[HSUSB_WIN_MAX_THREADS];
    int count;
} hsusb_win_threads_t;

/** \brief  Take this process's thread ids (before libusb's init) */
void hsusb_win_thread_snapshot(hsusb_win_threads_t *out);

/** \brief  Raise the new threads that wait on an I/O completion port and
 *          don't start in ntdll, waiting up to \a patience_ms for one
 *
 * \return  how many were raised
 */
int hsusb_win_raise_new_completion_threads(const hsusb_win_threads_t *before, int patience_ms);

/** \brief  The HardSID units plugged in that libusb can't open, and why */
int hsusb_win_unusable_units(hsusb_unusable_unit_t *out, int max);

/** \brief  USB audio devices on the host controller of a started HardSID,
 *          as "name; name"; returns how many */
int hsusb_win_audio_beside(char *out, size_t size);

#endif

#ifdef __cplusplus
}
#endif

#endif
