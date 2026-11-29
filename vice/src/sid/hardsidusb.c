/*
 * hardsidusb.c - HardSID USB (4U, UPlay, Uno) SID engine, driven directly
 *                over USB.
 *
 * Written by
 *  Max A. Vilkki a.k.a. codise
 *
 * Ported from the HardSID USB support of flipSID
 * (https://gitlab.com/dahliazone/c64/flipsid), by the same author.
 * Written with the help of Claude Opus 5.5 (Anthropic); this note is
 * about the code's origin, not a copyright claim.
 *
 * This file is part of VICE, the Versatile Commodore Emulator.
 * See README for copyright notice.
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

/** \file   hardsidusb.c
 * \brief   The HardSID USB engine
 *
 * The unit is driven by libhardsidusb (src/lib/libhardsidusb), which does
 * all of the USB I/O on a thread of its own. This file is VICE's side:
 *
 * - the resources and command-line options;
 * - the register shadow of every SID (the chips can't be read back over
 *   USB; reads of $00-$18 return the shadow, $1B/$1C fall back to VICE's
 *   pseudo-random value);
 * - the heartbeat: an alarm every HEARTBEAT_CYCLES tells the library where
 *   the emulation is in host time, and whether it runs in real time
 *   ("live": not paused, not in warp, at 100 % speed);
 * - epochs: after a reset, a snapshot, a pause or warp, or when the library
 *   asks, the shadow is sent as the image a new timeline starts from;
 * - which socket each SID plays on (SidHardSIDUSBSocket<n>, with "auto" by
 *   the SID's model and SidHardSIDUSBSocketChip<n>);
 * - forwarding the library's log lines to VICE's log, on this thread;
 * - telling the user, on the status bar, when the unit can't be played
 *   (not connected, in use by another program, failed) and when it can
 *   again: the engine stays selected and the library keeps trying, so
 *   without this the emulation would just run silent.
 */

#include "vice.h"

#ifdef HAVE_HARDSIDUSB

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alarm.h"
#include "archdep.h"
#include "cmdline.h"
#include "hardsidusb.h"
#include "lib.h"
#include "log.h"
#include "machine.h"
#include "maincpu.h"
#include "resources.h"
#include "sid-snapshot.h"
#include "sid.h"
#include "sound.h"
#include "uiapi.h"
#include "util.h"
#include "vsync.h"

#include "libhardsidusb/hsusb.h"

/** \brief  Emulated cycles between two heartbeats (about 1 ms) */
#define HEARTBEAT_CYCLES    1000

/** \brief  How long the library may take to silence the unit at a close */
#define CLOSE_BUDGET_MS     1000

static log_t hsusb_log = LOG_DEFAULT;

/* The library, while the engine is selected */
static hsusb_t *hsusb = NULL;
static alarm_t *heartbeat_alarm = NULL;

/* The shadow of every SID's registers $00-$18 */
static uint8_t regs[HARDSIDUSB_MAXSID][HSUSB_SID_REGISTERS];

static long cycles_per_sec = 985248;
static int need_begin = 1;
static int suspended = 0;
static int live = 0;
static CLOCK last_clk = 0;
static int speed_check = 0;
static int speed_ok = 1;
static int atexit_done = 0;
static int hsusb_debug = 0; /* VICE_HARDSIDUSB_DEBUG */
static uint64_t heartbeats = 0;

/* Resources */
static char *res_device = NULL;
static int res_timing = HARDSIDUSB_TIMING_CYCLE_EXACT;
static int res_latency = HSUSB_DEFAULT_LATENCY_MS;
static int res_pitch = HARDSIDUSB_PITCH_CORRECTED;
static int res_clock_ppm = 0;
static int res_socket_chip[HARDSIDUSB_SOCKETS];
static int res_socket[HARDSIDUSB_MAXSID];
static char *res_prefer[2] = { NULL, NULL };    /* 6581, 8580: "2 3 1" */

/* Heartbeats between two looks at the configuration (SidStereo and the
 * models change without telling the engine) */
#define CONFIG_CHECK_HEARTBEATS 64
static int config_check = 0;

/* What the status bar was last told (see update_notice()) */
enum {
    NOTICE_NONE = 0,    /**< nothing yet since the open */
    NOTICE_OK,          /**< the unit is ready or playing */
    NOTICE_PROBLEM      /**< a problem is on the status bar */
};
static int notice = NOTICE_NONE;
static char notice_text[200];

/* The configuration last given to the library */
static hsusb_config_t last_config;
static int have_last_config = 0;

/* ------------------------------------------------------------------------- */
/* Helpers */

/* Copy a string into a buffer of \a size, always terminated. */
static void copy_text(char *dest, const char *src, size_t size)
{
    if (size == 0) {
        return;
    }
    strncpy(dest, src, size - 1);
    dest[size - 1] = '\0';
}

/* ------------------------------------------------------------------------- */
/* Log */

static void drain_log(void)
{
    char line[256];
    int level;

    if (hsusb == NULL) {
        return;
    }
    while (hsusb_log_next(hsusb, &level, line, sizeof line)) {
        switch (level) {
            case HSUSB_LOG_ERROR:
                log_error(hsusb_log, "%s", line);
                break;
            case HSUSB_LOG_WARNING:
                log_warning(hsusb_log, "%s", line);
                break;
            default:
                log_message(hsusb_log, "%s", line);
                break;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Status bar */

/* Put the unit's state on the status bar when it changes in a way the user
 * needs to know: a problem stays there (until the next message replaces it),
 * the unit coming back fades. The unit found at the start is no news, nor
 * the steps in between (opening). On this thread: the UI side takes the
 * text under a lock of its own. */
static void update_notice(void)
{
    hsusb_status_t status;
    char text[sizeof notice_text];

    if (hsusb == NULL) {
        return;
    }
    hsusb_get_status(hsusb, &status);
    switch (status.state) {
        case HSUSB_STATE_NOT_CONNECTED:
        case HSUSB_STATE_IN_USE:
        case HSUSB_STATE_FAILED:
            snprintf(text, sizeof text, "HardSID USB: %s", status.text);
            if (notice != NOTICE_PROBLEM || strcmp(text, notice_text) != 0) {
                ui_display_statustext(text, false);
                copy_text(notice_text, text, sizeof notice_text);
                notice = NOTICE_PROBLEM;
            }
            break;
        case HSUSB_STATE_READY:
        case HSUSB_STATE_PLAYING:
            if (notice == NOTICE_PROBLEM) {
                snprintf(text, sizeof text, "HardSID USB: %s", status.text);
                ui_display_statustext(text, true);
            }
            notice = NOTICE_OK;
            notice_text[0] = '\0';
            break;
        default:
            break;
    }
}

/* At a close: take a problem off the status bar, it's no longer true. */
static void clear_notice(void)
{
    if (notice == NOTICE_PROBLEM) {
        ui_display_statustext("", false);
    }
    notice = NOTICE_NONE;
    notice_text[0] = '\0';
}

/* ------------------------------------------------------------------------- */
/* Configuration */

/* The model a SID asks for: 0 for a 6581, 1 for an 8580 (8580D counts as
 * an 8580; the DTV's SID isn't a choice here). */
static int sid_wants_8580(int chipno)
{
    int model = sid_get_chip_model(chipno);

    return model == SID_MODEL_8580 || model == SID_MODEL_8580D;
}

static int sid_count(void)
{
    int stereo = 0;

    if (resources_get_int("SidStereo", &stereo) < 0) {
        stereo = 0;
    }
    stereo++;
    if (stereo > HARDSIDUSB_MAXSID) {
        stereo = HARDSIDUSB_MAXSID;
    }
    return stereo;
}

/* The sockets of a preference list ("2 3 1", "2,3,1"): their numbers - 1,
 * in order, each once; anything else in the text is skipped. */
static int parse_prefer(const char *text, int *out)
{
    int n = 0;
    unsigned seen = 0;

    for (; text != NULL && *text != '\0'; text++) {
        int s = *text - '1';
        if (s >= 0 && s < HARDSIDUSB_SOCKETS && !(seen & (1u << s))) {
            seen |= 1u << s;
            out[n++] = s;
        }
    }
    return n;
}

static void add_note(char *note, size_t note_size, size_t *len, const char *fmt, int a, int b,
                     const char *c)
{
    int n;

    if (*len >= note_size - 1) {
        return;
    }
    n = snprintf(note + *len, note_size - *len, "%s", *len ? "; " : "");
    if (n > 0) {
        *len += (size_t)n;
    }
    if (*len >= note_size - 1) {
        *len = note_size - 1;
        return;
    }
    n = snprintf(note + *len, note_size - *len, fmt, a, c, b);
    if (n > 0) {
        *len += (size_t)n;
    }
    if (*len >= note_size) {
        *len = note_size - 1;
    }
}

/* Which socket each SID plays on: the fixed ones first, then the "auto"
 * SIDs in order, each on
 * 1. the first free socket of the preference list of its model
 *    (SidHardSIDUSBPrefer6581, SidHardSIDUSBPrefer8580), whatever chip the
 *    socket is set to hold, as long as it holds one;
 * 2. else the lowest free socket holding its model;
 * 3. else the lowest free socket holding the other model (noted);
 * 4. else none (noted). */
static void resolve_sockets(uint8_t *map, int sids, char *note, size_t note_size)
{
    unsigned used = 0;
    size_t len = 0;
    int i;
    int s;

    note[0] = '\0';
    for (i = 0; i < HSUSB_MAX_CHIPS; i++) {
        map[i] = HSUSB_SOCKET_NONE;
    }
    for (i = 0; i < sids; i++) {
        int want = res_socket[i];
        if (want >= 1 && want <= HARDSIDUSB_SOCKETS) {
            if (used & (1u << (want - 1))) {
                add_note(note, note_size, &len, "SID %d%s shares socket %d", i + 1, want, "");
            }
            map[i] = (uint8_t)(want - 1);
            used |= 1u << (want - 1);
        }
    }
    for (i = 0; i < sids; i++) {
        int is8580;
        int chip;
        int prefer[HARDSIDUSB_SOCKETS];
        int nprefer;
        int found = -1;
        int k;

        if (res_socket[i] != HARDSIDUSB_SOCKET_AUTO) {
            continue;
        }
        is8580 = sid_wants_8580(i);
        chip = is8580 ? HARDSIDUSB_CHIP_8580 : HARDSIDUSB_CHIP_6581;
        nprefer = parse_prefer(res_prefer[is8580], prefer);
        for (k = 0; k < nprefer && found < 0; k++) {
            s = prefer[k];
            if (!(used & (1u << s)) && res_socket_chip[s] != HARDSIDUSB_CHIP_NONE) {
                found = s;
            }
        }
        for (s = 0; s < HARDSIDUSB_SOCKETS && found < 0; s++) {
            if (!(used & (1u << s)) && res_socket_chip[s] == chip) {
                found = s;
            }
        }
        if (found < 0) {
            for (s = 0; s < HARDSIDUSB_SOCKETS && found < 0; s++) {
                if (!(used & (1u << s)) && res_socket_chip[s] != HARDSIDUSB_CHIP_NONE) {
                    found = s;
                }
            }
            if (found >= 0) {
                add_note(note, note_size, &len,
                         "SID %d (%s) plays on socket %d, which holds the other model",
                         i + 1, found + 1, is8580 ? "8580" : "6581");
            }
        }
        if (found < 0) {
            add_note(note, note_size, &len, "SID %d%s has no free socket and is not played",
                     i + 1, 0, "");
            continue;
        }
        map[i] = (uint8_t)found;
        used |= 1u << found;
    }
}

static void build_config(hsusb_config_t *cfg, char *note, size_t note_size)
{
    int s;

    hsusb_config_init(cfg);
    cfg->active = 1;
    copy_text(cfg->location, res_device != NULL ? res_device : "auto", sizeof cfg->location);
    resolve_sockets(cfg->sid_socket, sid_count(), note, note_size);
    cfg->socket_mask = 0;
    for (s = 0; s < HARDSIDUSB_SOCKETS; s++) {
        if (res_socket_chip[s] != HARDSIDUSB_CHIP_NONE) {
            cfg->socket_mask |= 1u << s;
        }
    }
    cfg->clock_num = (uint64_t)(cycles_per_sec > 0 ? cycles_per_sec : 985248);
    cfg->clock_den = 1;
    cfg->clock_ppm = res_clock_ppm;
    cfg->pitch = res_pitch == HARDSIDUSB_PITCH_RAW ? HSUSB_PITCH_RAW : HSUSB_PITCH_CORRECTED;
    cfg->timing = res_timing == HARDSIDUSB_TIMING_LOW_LATENCY ? HSUSB_TIMING_LOW_LATENCY
                                                              : HSUSB_TIMING_TIMELINE;
    cfg->latency_ms = (unsigned)res_latency;
    cfg->gap_cycles = HSUSB_DEFAULT_GAP_CYCLES;
}

/* Give the library the configuration, when it changed. */
static void apply_config(void)
{
    hsusb_config_t cfg;
    char note[256];
    unsigned i;

    if (hsusb == NULL) {
        return;
    }
    build_config(&cfg, note, sizeof note);
    if (have_last_config && memcmp(&cfg, &last_config, sizeof cfg) == 0) {
        return;
    }
    if (note[0] != '\0') {
        log_warning(hsusb_log, "%s", note);
    }
    {
        char text[160];
        size_t len = 0;
        text[0] = '\0';
        for (i = 0; i < (unsigned)sid_count() && len < sizeof text - 24; i++) {
            if (cfg.sid_socket[i] < HSUSB_MAX_SOCKETS) {
                len += (size_t)snprintf(text + len, sizeof text - len, "%sSID %u on socket %u",
                                        len ? ", " : "", i + 1, cfg.sid_socket[i] + 1u);
            }
        }
        log_message(hsusb_log, "%s; %s, latency %d ms, pitch %s, clock %ld Hz",
                    len ? text : "no SID mapped",
                    cfg.timing == HSUSB_TIMING_TIMELINE ? "cycle exact" : "low latency",
                    res_latency, cfg.pitch == HSUSB_PITCH_RAW ? "raw" : "corrected",
                    cycles_per_sec);
    }
    memcpy(&last_config, &cfg, sizeof cfg);   /* padding too, for the memcmp */
    have_last_config = 1;
    hsusb_set_config(hsusb, &cfg);
}

/* ------------------------------------------------------------------------- */
/* Epochs and the heartbeat */

static void send_begin(CLOCK clk)
{
    if (hsusb == NULL) {
        return;
    }
    if (hsusb_begin(hsusb, (uint64_t)clk, (unsigned)sid_count(),
                    (const uint8_t (*)[HSUSB_SID_REGISTERS])regs)) {
        need_begin = 0;
        if (hsusb_debug) {
            log_message(hsusb_log, "begin at clock %llu (%d SIDs)", (unsigned long long)clk,
                        sid_count());
        }
    }
}

static int is_live(void)
{
    if (++speed_check >= 64) {
        int speed = 100;
        speed_check = 0;
        if (resources_get_int("Speed", &speed) < 0) {
            speed = 100;
        }
        speed_ok = speed == 100;
    }
    return !suspended && speed_ok && !vsync_get_warp_mode();
}

/* The emulated clock jumped back (a reset, a snapshot): a new epoch, and
 * the heartbeat goes on from here.
 *
 * A write may come a cycle or two before the heartbeat it follows, which is
 * no jump: a read-modify-write instruction stores once at clk - 1, and
 * sid_store_chip() runs the alarms that are due up to a cycle or two ahead
 * before it stores. A reset or a snapshot moves the clock back by far more
 * than CLOCK_JUMP_CYCLES. */
#define CLOCK_JUMP_CYCLES   64

static void check_clock(CLOCK clk)
{
    if (clk + CLOCK_JUMP_CYCLES < last_clk) {
        need_begin = 1;
        if (hsusb_debug) {
            log_message(hsusb_log, "the clock went back from %llu to %llu",
                        (unsigned long long)last_clk, (unsigned long long)clk);
        }
        last_clk = clk;
        if (heartbeat_alarm != NULL) {
            alarm_set(heartbeat_alarm, clk + HEARTBEAT_CYCLES);
        }
        return;
    }
    if (clk > last_clk) {
        last_clk = clk;
    }
}

static void heartbeat_handler(CLOCK offset, void *data)
{
    CLOCK clk = maincpu_clk - offset;

    (void)data;
    if (hsusb == NULL) {
        return;
    }
    check_clock(clk);
    /* the alarm only runs while the emulation does: whatever suspended the
       sound is over (sound_resume() isn't reached without a sound device) */
    suspended = 0;
    {
        int was_live = live;
        live = is_live();
        if (hsusb_debug && live != was_live) {
            log_message(hsusb_log, "live %d -> %d at clock %llu (warp %d)", was_live, live,
                        (unsigned long long)clk, vsync_get_warp_mode());
        }
    }
    if (++config_check >= CONFIG_CHECK_HEARTBEATS) {
        /* the SID count and the models change without a word to the engine
           (and the sound system may not be there to pass it on) */
        config_check = 0;
        apply_config();
        update_notice();
    }
    if (hsusb_debug && (++heartbeats % 5000) == 0) {
        log_message(hsusb_log, "heartbeat %llu at clock %llu", (unsigned long long)heartbeats,
                    (unsigned long long)clk);
    }
    hsusb_clock(hsusb, (uint64_t)clk, hsusb_now_ns(), live);
    if (live && (need_begin || hsusb_begin_owed(hsusb))) {
        send_begin(clk);
    }
    drain_log();
    alarm_set(heartbeat_alarm, clk + HEARTBEAT_CYCLES);
}

/* ------------------------------------------------------------------------- */
/* Engine */

int hardsidusb_available(void)
{
    return hardsidusb_machine_supported();
}

/* The machines whose SID runs at the CPU's clock: the engine's timing and
 * pitch take the CPU's clock for the SID's. Not the SID cartridges of the
 * VIC-20, the Plus/4 and the PET, nor the CBM-II and the DTV. */
int hardsidusb_machine_supported(void)
{
    return machine_class == VICE_MACHINE_C64 || machine_class == VICE_MACHINE_C64SC
           || machine_class == VICE_MACHINE_SCPU64 || machine_class == VICE_MACHINE_C128
           || machine_class == VICE_MACHINE_VSID;
}

static void hardsidusb_atexit(void)
{
    hardsidusb_shutdown();
}

int hardsidusb_open(void)
{
    int i;

    if (hsusb != NULL) {
        return 0;
    }
    if (hsusb_log == LOG_DEFAULT) {
        hsusb_log = log_open("HardSID USB");
    }
    if (!hardsidusb_machine_supported()) {
        log_error(hsusb_log, "HardSID USB is for the C64, the SuperCPU 64, the C128 and VSID");
        return -1;
    }
    /* the registers as the machine has them now (the engine may be chosen
       while a program plays): the first timeline starts from them */
    for (i = 0; i < HARDSIDUSB_MAXSID; i++) {
        memcpy(regs[i], sid_get_siddata((unsigned int)i), HSUSB_SID_REGISTERS);
    }
    hsusb = hsusb_create();
    if (hsusb == NULL) {
        log_error(hsusb_log, "the HardSID USB service couldn't start");
        return -1;
    }
    /* VICE_HARDSIDUSB_DEBUG=1: the library's debug lines too (epochs,
       halts, a health line every 5 s) */
    if (getenv("VICE_HARDSIDUSB_DEBUG") != NULL) {
        hsusb_debug = 1;
        hsusb_log_set_debug(hsusb, 1);
        log_message(hsusb_log, "open at clock %llu", (unsigned long long)maincpu_clk);
    }
    if (!atexit_done) {
        atexit_done = 1;
        atexit(hardsidusb_atexit);
    }
    have_last_config = 0;
    need_begin = 1;
    live = 0;
    last_clk = maincpu_clk;
    if (heartbeat_alarm == NULL) {
        heartbeat_alarm = alarm_new(maincpu_alarm_context, "HardSIDUSB", heartbeat_handler, NULL);
    }
    alarm_set(heartbeat_alarm, maincpu_clk + HEARTBEAT_CYCLES);
    apply_config();
    return 0;
}

int hardsidusb_close(void)
{
    if (hsusb_debug) {
        log_message(hsusb_log, "close at clock %llu", (unsigned long long)maincpu_clk);
    }
    if (heartbeat_alarm != NULL) {
        alarm_unset(heartbeat_alarm);
    }
    if (hsusb != NULL) {
        hsusb_t *h = hsusb;
        hsusb_stop(h);
        hsusb = NULL;
        hsusb_destroy(h, CLOSE_BUDGET_MS);
        /* the last lines (the close itself) can't be drained any more */
    }
    have_last_config = 0;
    clear_notice();
    return 0;
}

void hardsidusb_shutdown(void)
{
    if (hsusb != NULL) {
        hsusb_t *h = hsusb;
        hsusb_stop(h);
        hsusb = NULL;
        hsusb_destroy(h, CLOSE_BUDGET_MS);
    }
    if (heartbeat_alarm != NULL) {
        /* the alarm context may be gone at exit: just forget it */
        heartbeat_alarm = NULL;
    }
}

void hardsidusb_reset(void)
{
    if (hsusb_debug) {
        log_message(hsusb_log, "reset at clock %llu", (unsigned long long)maincpu_clk);
    }
    memset(regs, 0, sizeof regs);
    need_begin = 1;
    last_clk = maincpu_clk;
    if (hsusb != NULL && heartbeat_alarm != NULL) {
        alarm_set(heartbeat_alarm, maincpu_clk + HEARTBEAT_CYCLES);
    }
    apply_config();
}

int hardsidusb_read(uint16_t addr, int chipno)
{
    if (chipno >= 0 && chipno < HARDSIDUSB_MAXSID && addr <= 0x18) {
        return regs[chipno][addr];
    }
    /* $19-$1F: VICE's fallback ($1B/$1C pseudo-random, POT $FF) */
    return -1;
}

void hardsidusb_store(uint16_t addr, uint8_t val, int chipno)
{
    CLOCK clk = maincpu_clk;

    if (chipno < 0 || chipno >= HARDSIDUSB_MAXSID || addr > 0x18) {
        return;
    }
    regs[chipno][addr] = val;
    if (hsusb == NULL) {
        return;
    }
    check_clock(clk);
    if (!live) {
        return;
    }
    if (need_begin) {
        /* the image has this write in it already */
        send_begin(clk);
        return;
    }
    hsusb_write(hsusb, (unsigned)chipno, (uint64_t)clk, addr, val);
}

void hardsidusb_set_machine_parameter(long cps)
{
    if (cps > 0 && cps != cycles_per_sec) {
        cycles_per_sec = cps;
        apply_config();
    }
}

void hardsidusb_sound_changed(void)
{
    apply_config();
}

void hardsidusb_suspend(void)
{
    if (suspended) {
        return;
    }
    suspended = 1;
    live = 0;
    if (hsusb != NULL) {
        hsusb_clock(hsusb, (uint64_t)maincpu_clk, hsusb_now_ns(), 0);
    }
}

void hardsidusb_resume(void)
{
    suspended = 0;
}

void hardsidusb_state_read(int chipno, struct sid_hsusb_snapshot_state_s *sid_state)
{
    if (chipno >= 0 && chipno < HARDSIDUSB_MAXSID) {
        memcpy(sid_state->regs, regs[chipno], sizeof sid_state->regs);
    }
}

void hardsidusb_state_write(int chipno, struct sid_hsusb_snapshot_state_s *sid_state)
{
    if (chipno >= 0 && chipno < HARDSIDUSB_MAXSID) {
        memcpy(regs[chipno], sid_state->regs, sizeof regs[chipno]);
        need_begin = 1;
        last_clk = maincpu_clk;
        if (hsusb != NULL && heartbeat_alarm != NULL) {
            alarm_set(heartbeat_alarm, maincpu_clk + HEARTBEAT_CYCLES);
        }
    }
}

int hardsidusb_list_units(hardsidusb_unit_t *units, int max)
{
    hsusb_unit_info_t found[16];
    int n = hsusb_list(found, 16);
    int i;

    for (i = 0; i < n && i < 16 && i < max; i++) {
        copy_text(units[i].location, found[i].location, sizeof units[i].location);
        copy_text(units[i].name, found[i].name, sizeof units[i].name);
    }
    return n < max ? n : max;
}

void hardsidusb_status_text(char *buf, size_t size)
{
    hsusb_status_t status;

    if (hsusb == NULL) {
        copy_text(buf, "HardSID USB is not the SID engine", size);
        return;
    }
    hsusb_get_status(hsusb, &status);
    if (status.state == HSUSB_STATE_PLAYING) {
        snprintf(buf, size,
                 "%s; queue %lld ms, late writes %llu, underruns %llu (emulation stalls %llu)",
                 status.text, (long long)(status.queue_us / 1000),
                 (unsigned long long)status.late_writes, (unsigned long long)status.underruns,
                 (unsigned long long)status.stalls);
    } else {
        copy_text(buf, status.text, size);
    }
}

/* ------------------------------------------------------------------------- */
/* Resources */

static int set_device(const char *val, void *param)
{
    (void)param;
    util_string_set(&res_device, (val != NULL && *val != '\0') ? val : "auto");
    apply_config();
    return 0;
}

int hardsidusb_prefer_check(const char *text, char *normalised, size_t size)
{
    char out[16];
    size_t len = 0;
    unsigned seen = 0;
    int need_separator = 0;

    for (; text != NULL && *text != '\0'; text++) {
        if (*text == ' ' || *text == ',' || *text == '\t') {
            need_separator = 0;
            continue;
        }
        if (*text < '1' || *text > '4' || need_separator) {
            return -1;      /* not a socket, or "23" (two in a row) */
        }
        if (seen & (1u << (*text - '1'))) {
            return -1;      /* the same socket twice */
        }
        seen |= 1u << (*text - '1');
        if (len > 0) {
            out[len++] = ' ';
        }
        out[len++] = *text;
        need_separator = 1;
    }
    out[len] = '\0';
    if (normalised != NULL && size > 0) {
        copy_text(normalised, out, size);
    }
    return 0;
}

static int set_prefer(const char *val, void *param)
{
    int model = vice_ptr_to_int(param);
    char normalised[16];

    if (hardsidusb_prefer_check(val != NULL ? val : "", normalised, sizeof normalised) < 0) {
        if (hsusb_log == LOG_DEFAULT) {
            hsusb_log = log_open("HardSID USB");
        }
        log_error(hsusb_log, "\"%s\" isn't a list of sockets 1-4 (for example \"2 3\")",
                  val != NULL ? val : "");
        return -1;
    }
    util_string_set(&res_prefer[model], normalised);
    apply_config();
    return 0;
}

static int set_timing(int val, void *param)
{
    (void)param;
    if (val != HARDSIDUSB_TIMING_CYCLE_EXACT && val != HARDSIDUSB_TIMING_LOW_LATENCY) {
        return -1;
    }
    res_timing = val;
    apply_config();
    return 0;
}

static int set_latency(int val, void *param)
{
    (void)param;
    if (val < HSUSB_MIN_LATENCY_MS || val > HSUSB_MAX_LATENCY_MS) {
        return -1;
    }
    res_latency = val;
    apply_config();
    return 0;
}

static int set_pitch(int val, void *param)
{
    (void)param;
    if (val != HARDSIDUSB_PITCH_CORRECTED && val != HARDSIDUSB_PITCH_RAW) {
        return -1;
    }
    res_pitch = val;
    apply_config();
    return 0;
}

static int set_clock_ppm(int val, void *param)
{
    (void)param;
    if (val < -2000 || val > 2000) {
        return -1;
    }
    res_clock_ppm = val;
    apply_config();
    return 0;
}

static int set_socket_chip(int val, void *param)
{
    int socket = vice_ptr_to_int(param);

    if (val < HARDSIDUSB_CHIP_NONE || val > HARDSIDUSB_CHIP_8580
        || socket < 0 || socket >= HARDSIDUSB_SOCKETS) {
        return -1;
    }
    res_socket_chip[socket] = val;
    apply_config();
    return 0;
}

static int set_socket(int val, void *param)
{
    int sid = vice_ptr_to_int(param);

    if (val < HARDSIDUSB_SOCKET_OFF || val > HARDSIDUSB_SOCKETS
        || sid < 0 || sid >= HARDSIDUSB_MAXSID) {
        return -1;
    }
    res_socket[sid] = val;
    apply_config();
    return 0;
}

static const resource_string_t resources_string[] = {
    { "SidHardSIDUSBDevice", "auto", RES_EVENT_NO, NULL,
      &res_device, set_device, NULL },
    { "SidHardSIDUSBPrefer6581", "", RES_EVENT_NO, NULL,
      &res_prefer[0], set_prefer, (void *)0 },
    { "SidHardSIDUSBPrefer8580", "", RES_EVENT_NO, NULL,
      &res_prefer[1], set_prefer, (void *)1 },
    RESOURCE_STRING_LIST_END
};

static const resource_int_t resources_int[] = {
    { "SidHardSIDUSBTiming", HARDSIDUSB_TIMING_CYCLE_EXACT, RES_EVENT_NO, NULL,
      &res_timing, set_timing, NULL },
    { "SidHardSIDUSBLatency", HSUSB_DEFAULT_LATENCY_MS, RES_EVENT_NO, NULL,
      &res_latency, set_latency, NULL },
    { "SidHardSIDUSBPitch", HARDSIDUSB_PITCH_CORRECTED, RES_EVENT_NO, NULL,
      &res_pitch, set_pitch, NULL },
    { "SidHardSIDUSBClockPPM", 0, RES_EVENT_NO, NULL,
      &res_clock_ppm, set_clock_ppm, NULL },
    RESOURCE_INT_LIST_END
};

/* Names of the per-socket and per-SID resources, made once */
static char *socket_chip_names[HARDSIDUSB_SOCKETS];
static char *socket_names[HARDSIDUSB_MAXSID];
static char *chip_option_names[HARDSIDUSB_SOCKETS];
static char *socket_option_names[HARDSIDUSB_MAXSID];

int hardsidusb_resources_init(void)
{
    resource_int_t one[2];
    int i;

    if (resources_register_string(resources_string) < 0
        || resources_register_int(resources_int) < 0) {
        return -1;
    }
    memset(one, 0, sizeof one);
    for (i = 0; i < HARDSIDUSB_SOCKETS; i++) {
        socket_chip_names[i] = lib_msprintf("SidHardSIDUSBSocketChip%d", i + 1);
        one[0].name = socket_chip_names[i];
        one[0].factory_value = HARDSIDUSB_CHIP_6581;
        one[0].event_relevant = RES_EVENT_NO;
        one[0].value_ptr = &res_socket_chip[i];
        one[0].set_func = set_socket_chip;
        one[0].param = vice_int_to_ptr(i);
        if (resources_register_int(one) < 0) {
            return -1;
        }
    }
    for (i = 0; i < HARDSIDUSB_MAXSID; i++) {
        socket_names[i] = lib_msprintf("SidHardSIDUSBSocket%d", i + 1);
        one[0].name = socket_names[i];
        one[0].factory_value = HARDSIDUSB_SOCKET_AUTO;
        one[0].event_relevant = RES_EVENT_NO;
        one[0].value_ptr = &res_socket[i];
        one[0].set_func = set_socket;
        one[0].param = vice_int_to_ptr(i);
        if (resources_register_int(one) < 0) {
            return -1;
        }
    }
    return 0;
}

void hardsidusb_resources_shutdown(void)
{
    int i;

    for (i = 0; i < HARDSIDUSB_SOCKETS; i++) {
        lib_free(socket_chip_names[i]);
        socket_chip_names[i] = NULL;
    }
    for (i = 0; i < HARDSIDUSB_MAXSID; i++) {
        lib_free(socket_names[i]);
        socket_names[i] = NULL;
    }
    for (i = 0; i < HARDSIDUSB_SOCKETS; i++) {
        lib_free(chip_option_names[i]);
        chip_option_names[i] = NULL;
    }
    for (i = 0; i < HARDSIDUSB_MAXSID; i++) {
        lib_free(socket_option_names[i]);
        socket_option_names[i] = NULL;
    }
    /* the string values are ours to free (resources_shutdown() frees the
       names only) */
    lib_free(res_device);
    res_device = NULL;
    lib_free(res_prefer[0]);
    res_prefer[0] = NULL;
    lib_free(res_prefer[1]);
    res_prefer[1] = NULL;
}

/* ------------------------------------------------------------------------- */
/* Command-line options */

static const cmdline_option_t cmdline_options[] = {
    { "-hsusbdevice", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidHardSIDUSBDevice", NULL,
      "<location>", "Set the USB location of the HardSID USB unit (\"auto\": the first found)" },
    { "-hsusbprefer6581", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidHardSIDUSBPrefer6581", NULL,
      "<sockets>", "Set the HardSID USB sockets a 6581 SID on auto tries first, in order (e.g. \"2 3\")" },
    { "-hsusbprefer8580", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidHardSIDUSBPrefer8580", NULL,
      "<sockets>", "Set the HardSID USB sockets an 8580 SID on auto tries first, in order (e.g. \"4\")" },
    { "-hsusbtiming", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidHardSIDUSBTiming", NULL,
      "<mode>", "Set the HardSID USB timing (0: cycle exact, 1: low latency)" },
    { "-hsusblatency", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidHardSIDUSBLatency", NULL,
      "<ms>", "Set how far behind the emulation the HardSID USB unit plays (10-200 ms, cycle exact timing)" },
    { "-hsusbpitch", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidHardSIDUSBPitch", NULL,
      "<mode>", "Set the HardSID USB pitch (0: corrected to the machine's clock, 1: raw)" },
    { "-hsusbppm", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "SidHardSIDUSBClockPPM", NULL,
      "<ppm>", "Set the HardSID USB unit's clock against 1 MHz (-2000 to 2000 ppm)" },
    CMDLINE_LIST_END
};

int hardsidusb_cmdline_options_init(void)
{
    cmdline_option_t one[2];
    int i;

    if (!hardsidusb_machine_supported()) {
        return 0;
    }

    if (cmdline_register_options(cmdline_options) < 0) {
        return -1;
    }
    memset(one, 0, sizeof one);
    for (i = 0; i < HARDSIDUSB_SOCKETS; i++) {
        if (chip_option_names[i] == NULL) {
            chip_option_names[i] = lib_msprintf("-hsusbchip%d", i + 1);
        }
        one[0].name = chip_option_names[i];
        one[0].type = SET_RESOURCE;
        one[0].attributes = CMDLINE_ATTRIB_NEED_ARGS;
        one[0].resource_name = socket_chip_names[i];
        one[0].param_name = "<chip>";
        one[0].description = "Set the chip in this HardSID USB socket (0: none, 1: 6581, 2: 8580)";
        if (cmdline_register_options(one) < 0) {
            return -1;
        }
    }
    for (i = 0; i < HARDSIDUSB_MAXSID; i++) {
        if (socket_option_names[i] == NULL) {
            socket_option_names[i] = lib_msprintf("-hsusbsid%d", i + 1);
        }
        one[0].name = socket_option_names[i];
        one[0].type = SET_RESOURCE;
        one[0].attributes = CMDLINE_ATTRIB_NEED_ARGS;
        one[0].resource_name = socket_names[i];
        one[0].param_name = "<socket>";
        one[0].description = "Set the HardSID USB socket this SID plays on (-1: off, 0: auto, 1-4)";
        if (cmdline_register_options(one) < 0) {
            return -1;
        }
    }
    return 0;
}

#else /* HAVE_HARDSIDUSB */

#include <stddef.h>

#include "hardsidusb.h"

int hardsidusb_prefer_check(const char *text, char *normalised, size_t size)
{
    (void)text;
    (void)normalised;
    (void)size;
    return -1;
}

int hardsidusb_available(void)
{
    return 0;
}

int hardsidusb_machine_supported(void)
{
    return 0;
}

#endif /* HAVE_HARDSIDUSB */
