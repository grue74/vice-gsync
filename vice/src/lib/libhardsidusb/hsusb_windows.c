/*
 * hsusb_windows.c - Windows-only helpers of libhardsidusb: CfgMgr32 and libusb's thread.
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

/** \file   hsusb_windows.c
 * \brief   hsusb_windows.h over CfgMgr32 and ntdll
 *
 * Found on a Windows 11 machine, 2026-10-27, with a 4U and a Razer USB
 * Sound Card on the same AMD xHCI root hub: libusb doesn't list a unit it
 * can't open, so a 4U with no driver (CM_PROB_FAILED_INSTALL) and one that
 * WinUSB couldn't start (CM_PROB_FAILED_START, STATUS_INSUFFICIENT_RESOURCES:
 * the sound card had the bandwidth) both looked unplugged. Whichever of the
 * two starts first keeps its bandwidth, and the other is refused: the sound
 * card's open failed "Resource unavailable" while the 4U ran.
 *
 * Read from the system's device tree: no device is opened.
 *
 * Builds with MinGW-w64 and with MSVC. Link with cfgmgr32.
 */

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
/* CM_Get_DevNode_PropertyW() and CM_GETIDLIST_FILTER_PRESENT are declared
 * from Windows 7 on: raised to that when the build asks for less, left to
 * the SDK's default otherwise. */
#if defined(_WIN32_WINNT) && _WIN32_WINNT < 0x0601
# undef _WIN32_WINNT
# define _WIN32_WINNT 0x0601
#endif
#if defined(WINVER) && WINVER < 0x0601
# undef WINVER
# define WINVER 0x0601
#endif
#include <windows.h>
/* The property keys are defined, not only declared, in this one file. */
#include <initguid.h>
#include <devpkey.h>
#include <cfgmgr32.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "hsusb_transport.h"
#include "hsusb_windows.h"

/* What WinUSB's start failed with when the controller had no bandwidth
 * left. */
#define STATUS_INSUFFICIENT_RESOURCES_VALUE 0xC000009Aul

/** Host controllers and audio device names remembered at most */
#define MAX_CONTROLLERS 16
#define MAX_NAMES       16
#define NAME_SIZE       256

/* ------------------------------------------------------------------------ */
/* CfgMgr32 */

/** \brief  ASCII case-insensitive comparison of the first \a n characters */
static int wide_prefix_ieq(const WCHAR *text, const WCHAR *prefix, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        WCHAR a = text[i];
        WCHAR b = prefix[i];

        if (a >= L'a' && a <= L'z') {
            a = (WCHAR)(a - L'a' + L'A');
        }
        if (b >= L'a' && b <= L'z') {
            b = (WCHAR)(b - L'a' + L'A');
        }
        if (a != b) {
            return 0;
        }
        if (a == 0) {
            return 1;
        }
    }
    return 1;
}

/** \brief  ASCII case-insensitive equality of two strings */
static int wide_ieq(const WCHAR *a, const WCHAR *b)
{
    size_t n = wcslen(a);

    return n == wcslen(b) && wide_prefix_ieq(a, b, n);
}

/** \brief  The present USB devices' instance ids
 *          ("USB\VID_6581&PID_8580\6&3365FBAF&0&8"), one after another, each
 *          terminated, the list ending with an empty one
 *
 * \return  a malloc'd list for free(), or NULL
 */
static WCHAR *present_usb_devices(void)
{
    const ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    ULONG size = 0;
    WCHAR *list;

    if (CM_Get_Device_ID_List_SizeW(&size, L"USB", flags) != CR_SUCCESS || size == 0) {
        return NULL;
    }
    list = calloc((size_t)size + 1, sizeof(WCHAR));
    if (list == NULL) {
        return NULL;
    }
    if (CM_Get_Device_ID_ListW(L"USB", list, size, flags) != CR_SUCCESS) {
        free(list);
        return NULL;
    }
    return list;
}

static int locate(const WCHAR *id, DEVINST *node)
{
    *node = 0;
    return CM_Locate_DevNodeW(node, (DEVINSTID_W)id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS;
}

/** \brief  A text property of a device node ("" when it has none) */
static void text_property(DEVINST node, ULONG property, WCHAR *text, ULONG count)
{
    ULONG bytes = count * (ULONG)sizeof(WCHAR);

    memset(text, 0, bytes);
    if (CM_Get_DevNode_Registry_PropertyW(node, property, NULL, text, &bytes, 0) != CR_SUCCESS) {
        text[0] = 0;
    }
    text[count - 1] = 0;
}

static void device_id(DEVINST node, WCHAR *id)
{
    memset(id, 0, MAX_DEVICE_ID_LEN * sizeof(WCHAR));
    if (CM_Get_Device_IDW(node, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) {
        id[0] = 0;
    }
    id[MAX_DEVICE_ID_LEN - 1] = 0;
}

/** \brief  The HardSID's product id, for the device itself and not one of
 *          its interfaces (4 hex digits followed by '\')
 *
 * \return  the product id, or 0 when \a id isn't a supported HardSID
 */
static unsigned int hardsid_product(const WCHAR *id)
{
    static const WCHAR prefix[] = L"USB\\VID_6581&PID_";
    const size_t prefix_size = (sizeof(prefix) / sizeof(prefix[0])) - 1;
    const size_t digits = 4;
    WCHAR hex[5];
    unsigned long product;

    if (wcslen(id) <= prefix_size + digits || !wide_prefix_ieq(id, prefix, prefix_size)
            || id[prefix_size + digits] != L'\\') {
        return 0;
    }
    memcpy(hex, id + prefix_size, digits * sizeof(WCHAR));
    hex[digits] = 0;
    product = wcstoul(hex, NULL, 16);
    return hsusb_is_supported_product((unsigned int)product) ? (unsigned int)product : 0;
}

/** \brief  The host controller a USB device hangs from: the first ancestor
 *          that isn't on USB itself (a PCI device)
 *
 * \param[out]  id  its instance id, "" if the tree ends first
 */
static void controller_of(DEVINST node, WCHAR *id)
{
    DEVINST at = node;

    for (;;) {
        DEVINST parent = 0;

        if (CM_Get_Parent(&parent, at, 0) != CR_SUCCESS) {
            id[0] = 0;
            return;
        }
        device_id(parent, id);
        if (!wide_prefix_ieq(id, L"USB\\", 4)) {
            return;
        }
        at = parent;
    }
}

static int started(DEVINST node)
{
    ULONG status = 0;
    ULONG problem = 0;

    return CM_Get_DevNode_Status(&status, &problem, node, 0) == CR_SUCCESS
        && (status & DN_STARTED) != 0;
}

int hsusb_win_unusable_units(hsusb_unusable_unit_t *out, int max)
{
    WCHAR *ids = present_usb_devices();
    const WCHAR *id;
    int found = 0;

    if (ids == NULL) {
        return 0;
    }
    for (id = ids; *id != 0; id += wcslen(id) + 1) {
        unsigned int product = hardsid_product(id);
        hsusb_unusable_reason_t reason;
        WCHAR service[256];
        DEVINST node;
        ULONG status = 0;
        ULONG problem = 0;
        LONG why = 0;   /* an NTSTATUS */
        DEVPROPTYPE type = 0;
        ULONG bytes = sizeof(why);

        if (product == 0 || !locate(id, &node)) {
            continue;
        }
        text_property(node, CM_DRP_SERVICE, service, 256);
        if (!wide_ieq(service, L"WinUSB")) {
            reason = HSUSB_UNUSABLE_NO_DRIVER;
        } else {
            if (CM_Get_DevNode_Status(&status, &problem, node, 0) != CR_SUCCESS
                    || (status & DN_HAS_PROBLEM) == 0 || problem != CM_PROB_FAILED_START) {
                continue;   /* started, or failed for another reason: libusb's to say */
            }
            if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_ProblemStatus, &type,
                                         (PBYTE)&why, &bytes, 0) != CR_SUCCESS
                    || (unsigned long)(ULONG)why != STATUS_INSUFFICIENT_RESOURCES_VALUE) {
                continue;
            }
            reason = HSUSB_UNUSABLE_NO_BANDWIDTH;
        }
        if (out != NULL && found < max) {
            out[found].product_id = (uint16_t)product;
            out[found].reason = reason;
        }
        found++;
    }
    free(ids);
    return found;
}

/** \brief  Append \a text to \a out, separated by "; ", as far as it fits */
static void append_name(char *out, size_t size, const char *text)
{
    size_t used = strlen(out);

    if (used > 0 && used + 2 < size) {
        memcpy(out + used, "; ", 2);
        used += 2;
        out[used] = '\0';
    }
    while (*text != '\0' && used + 1 < size) {
        out[used++] = *text++;
    }
    out[used] = '\0';
}

int hsusb_win_audio_beside(char *out, size_t size)
{
    WCHAR controllers[MAX_CONTROLLERS][MAX_DEVICE_ID_LEN];
    char names[MAX_NAMES][NAME_SIZE];
    WCHAR *ids;
    const WCHAR *id;
    int controller_count = 0;
    int name_count = 0;
    int i;

    if (out != NULL && size > 0) {
        out[0] = '\0';
    }
    ids = present_usb_devices();
    if (ids == NULL) {
        return 0;
    }
    for (id = ids; *id != 0 && controller_count < MAX_CONTROLLERS; id += wcslen(id) + 1) {
        DEVINST node;

        if (hardsid_product(id) != 0 && locate(id, &node) && started(node)) {
            controller_of(node, controllers[controller_count]);
            controller_count++;
        }
    }
    for (id = ids; *id != 0 && controller_count > 0; id += wcslen(id) + 1) {
        WCHAR service[256];
        WCHAR controller[MAX_DEVICE_ID_LEN];
        WCHAR name[NAME_SIZE];
        char text[NAME_SIZE];
        DEVINST node;
        int shared = 0;
        int known = 0;
        int bytes;

        if (!locate(id, &node)) {
            continue;
        }
        /* The audio function of a sound card, which is the one that streams. */
        text_property(node, CM_DRP_SERVICE, service, 256);
        if (!wide_prefix_ieq(service, L"usbaudio", 8)) {
            continue;
        }
        controller_of(node, controller);
        for (i = 0; i < controller_count; i++) {
            if (controllers[i][0] != 0 && wcscmp(controllers[i], controller) == 0) {
                shared = 1;
            }
        }
        if (!shared) {
            continue;
        }
        text_property(node, CM_DRP_FRIENDLYNAME, name, NAME_SIZE);
        if (name[0] == 0) {
            text_property(node, CM_DRP_DEVICEDESC, name, NAME_SIZE);
        }
        bytes = WideCharToMultiByte(CP_UTF8, 0, name, -1, text, (int)sizeof(text), NULL, NULL);
        if (bytes <= 1) {
            continue;   /* empty, or too long for the buffer */
        }
        text[sizeof(text) - 1] = '\0';
        for (i = 0; i < name_count; i++) {
            if (strcmp(names[i], text) == 0) {
                known = 1;
            }
        }
        if (known || name_count >= MAX_NAMES) {
            continue;
        }
        memcpy(names[name_count], text, sizeof(text));
        name_count++;
        if (out != NULL && size > 0) {
            append_name(out, size, text);
        }
    }
    free(ids);
    return name_count;
}

/* ------------------------------------------------------------------------ */
/* libusb's completion thread
 *
 * libusb completes every transfer on a thread of its own (windows_common.c,
 * windows_iocp_thread), at normal priority and out of our reach: a machine
 * busy with threads of the same priority or higher starved it, and the
 * unit's queue ran dry whatever priority the service thread had (flipSID
 * #448). Take this process's thread ids before libusb's init; after it,
 * lift the threads that weren't there before and wait on an I/O completion
 * port, which libusb's does and our own threads don't (the system's
 * thread-pool workers, which do too, are told apart by starting in ntdll),
 * to THREAD_PRIORITY_TIME_CRITICAL (MMCSS registers only the calling
 * thread).
 */

/* What NtQuerySystemInformation(SystemProcessInformation) returns, as
 * Process Hacker's headers have it (winternl.h hides most of it, and
 * MinGW's differs): one record per process, its threads right after it. */
typedef struct hsusb_system_thread_information_s {
    LARGE_INTEGER kernel_time;
    LARGE_INTEGER user_time;
    LARGE_INTEGER create_time;
    ULONG wait_time;
    PVOID start_address;
    HANDLE unique_process;
    HANDLE unique_thread;
    LONG priority;
    LONG base_priority;
    ULONG context_switches;
    ULONG thread_state;
    ULONG wait_reason;
} hsusb_system_thread_information_t;

typedef struct hsusb_system_process_information_s {
    ULONG next_entry_offset;
    ULONG number_of_threads;
    LARGE_INTEGER working_set_private_size;
    ULONG hard_fault_count;
    ULONG number_of_threads_high_watermark;
    ULONGLONG cycle_time;
    LARGE_INTEGER create_time;
    LARGE_INTEGER user_time;
    LARGE_INTEGER kernel_time;
    USHORT image_name_length;
    USHORT image_name_maximum_length;
    PWSTR image_name_buffer;
    LONG base_priority;
    HANDLE unique_process_id;
    HANDLE inherited_from_unique_process_id;
    ULONG handle_count;
    ULONG session_id;
    ULONG_PTR unique_process_key;
    SIZE_T peak_virtual_size;
    SIZE_T virtual_size;
    ULONG page_fault_count;
    SIZE_T peak_working_set_size;
    SIZE_T working_set_size;
    SIZE_T quota_peak_paged_pool_usage;
    SIZE_T quota_paged_pool_usage;
    SIZE_T quota_peak_non_paged_pool_usage;
    SIZE_T quota_non_paged_pool_usage;
    SIZE_T pagefile_usage;
    SIZE_T peak_pagefile_usage;
    SIZE_T private_page_count;
    LARGE_INTEGER io_counters[6];
} hsusb_system_process_information_t;

/* The sizes the system uses; a compile error (negative array size) when the
 * declarations above don't match them. */
typedef char hsusb_check_thread_information_size[
    (sizeof(hsusb_system_thread_information_t) == (sizeof(void *) == 8 ? 0x50 : 0x40)) ? 1 : -1];
typedef char hsusb_check_process_information_size[
    (sizeof(hsusb_system_process_information_t) == (sizeof(void *) == 8 ? 0x100 : 0xb8)) ? 1 : -1];

#define SYSTEM_PROCESS_INFORMATION_CLASS        5
#define STATUS_INFO_LENGTH_MISMATCH_VALUE       ((LONG)0xC0000004ul)
#define THREAD_STATE_WAITING                    5
#define WAIT_REASON_WR_QUEUE                    15  /* a wait on a kernel queue: an I/O completion port */
#define THREAD_QUERY_SET_WIN32_START_ADDRESS    9

typedef LONG (WINAPI *query_system_information_t)(ULONG, PVOID, ULONG, PULONG);
typedef LONG (WINAPI *query_information_thread_t)(HANDLE, ULONG, PVOID, ULONG, PULONG);

typedef struct thread_wait_s {
    unsigned long id;
    int on_completion_port;
} thread_wait_t;

/* Cast through void (*)(void), which GCC's -Wcast-function-type accepts. */
static void (*ntdll_function(const char *name))(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");

    if (ntdll == NULL) {
        return NULL;
    }
    return (void (*)(void))GetProcAddress(ntdll, name);
}

/* The system's thread-pool workers idle on a completion port too, and one
 * may start while libusb does; they start in ntdll (TppWorkerThread), and
 * libusb's thread starts in the C runtime, as every _beginthreadex thread
 * does. SystemProcessInformation leaves the start address out, so it is
 * asked of the thread (ThreadQuerySetWin32StartAddress). */
static int starts_in_ntdll(HANDLE thread)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    query_information_thread_t query =
        (query_information_thread_t)ntdll_function("NtQueryInformationThread");
    MEMORY_BASIC_INFORMATION info;
    void *start = NULL;

    if (query == NULL
            || query(thread, THREAD_QUERY_SET_WIN32_START_ADDRESS, &start,
                     (ULONG)sizeof(start), NULL) < 0
            || start == NULL) {
        return 0;
    }
    memset(&info, 0, sizeof(info));
    return VirtualQuery(start, &info, sizeof(info)) != 0
        && info.AllocationBase == (PVOID)ntdll;
}

/** \brief  This process's threads, and whether each waits on a completion
 *          port
 *
 * \return  how many were put in \a out (at most \a max)
 */
static int threads_of_this_process(thread_wait_t *out, int max)
{
    query_system_information_t query =
        (query_system_information_t)ntdll_function("NtQuerySystemInformation");
    /* Every process on the system, a few hundred KB: grown until it fits.
     * In 64-bit words, for the records' alignment. */
    size_t words = 64 * 1024;
    uint64_t *buffer;
    ULONG needed = 0;
    LONG status = 0;
    size_t offset = 0;
    ULONG_PTR self = (ULONG_PTR)GetCurrentProcessId();
    int count = 0;
    int tries;

    if (query == NULL) {
        return 0;
    }
    buffer = malloc(words * sizeof(uint64_t));
    if (buffer == NULL) {
        return 0;
    }
    for (tries = 0; tries < 8; tries++) {
        uint64_t *grown;
        size_t wanted;

        needed = 0;
        status = query(SYSTEM_PROCESS_INFORMATION_CLASS, buffer,
                       (ULONG)(words * sizeof(uint64_t)), &needed);
        if (status != STATUS_INFO_LENGTH_MISMATCH_VALUE) {
            break;
        }
        wanted = needed / sizeof(uint64_t) + 4096;
        words = words * 2 > wanted ? words * 2 : wanted;
        grown = realloc(buffer, words * sizeof(uint64_t));
        if (grown == NULL) {
            free(buffer);
            return 0;
        }
        buffer = grown;
    }
    if (status < 0) {
        free(buffer);
        return 0;
    }
    for (;;) {
        const unsigned char *base = (const unsigned char *)buffer;
        const hsusb_system_process_information_t *process;

        if (offset + sizeof(*process) > words * sizeof(uint64_t)) {
            break;
        }
        process = (const hsusb_system_process_information_t *)(const void *)(base + offset);
        if ((ULONG_PTR)process->unique_process_id == self) {
            const hsusb_system_thread_information_t *thread =
                (const hsusb_system_thread_information_t *)(const void *)(process + 1);
            ULONG i;

            for (i = 0; i < process->number_of_threads && count < max; i++, thread++) {
                out[count].id = (unsigned long)(ULONG_PTR)thread->unique_thread;
                out[count].on_completion_port =
                    thread->thread_state == THREAD_STATE_WAITING
                    && thread->wait_reason == WAIT_REASON_WR_QUEUE;
                count++;
            }
            break;
        }
        if (process->next_entry_offset == 0) {
            break;
        }
        offset += process->next_entry_offset;
    }
    free(buffer);
    return count;
}

void hsusb_win_thread_snapshot(hsusb_win_threads_t *out)
{
    thread_wait_t threads[HSUSB_WIN_MAX_THREADS];
    int count = threads_of_this_process(threads, HSUSB_WIN_MAX_THREADS);
    int i;

    for (i = 0; i < count; i++) {
        out->ids[i] = threads[i].id;
    }
    out->count = count;
}

static int known(const hsusb_win_threads_t *before, unsigned long id)
{
    int i;

    for (i = 0; i < before->count; i++) {
        if (before->ids[i] == id) {
            return 1;
        }
    }
    return 0;
}

int hsusb_win_raise_new_completion_threads(const hsusb_win_threads_t *before, int patience_ms)
{
    thread_wait_t threads[HSUSB_WIN_MAX_THREADS];
    int waited;

    /* The thread may not have reached GetQueuedCompletionStatus() yet when
     * init returns. */
    for (waited = 0;; waited += 5) {
        int count = threads_of_this_process(threads, HSUSB_WIN_MAX_THREADS);
        int raised = 0;
        int i;

        for (i = 0; i < count; i++) {
            HANDLE handle;

            if (!threads[i].on_completion_port || known(before, threads[i].id)) {
                continue;
            }
            handle = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION, FALSE,
                                (DWORD)threads[i].id);
            if (handle == NULL) {
                continue;
            }
            if (!starts_in_ntdll(handle)
                    && SetThreadPriority(handle, THREAD_PRIORITY_TIME_CRITICAL) != 0) {
                raised++;
            }
            CloseHandle(handle);
        }
        if (raised > 0 || waited >= patience_ms) {
            return raised;
        }
        Sleep(5);
    }
}

#else

/* ISO C wants something in every translation unit. */
typedef int hsusb_windows_unused_t;

#endif /* _WIN32 */
