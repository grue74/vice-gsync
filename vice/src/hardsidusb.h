/*
 * hardsidusb.h - HardSID USB (4U, UPlay, Uno) SID engine, driven directly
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

#ifndef VICE_HARDSIDUSB_H
#define VICE_HARDSIDUSB_H

#include "vice.h"

#include "types.h"

/** \brief  Most SIDs the engine maps (VICE's SID 1 and up to nine more) */
#define HARDSIDUSB_MAXSID       10

/** \brief  Sockets of a 4U */
#define HARDSIDUSB_SOCKETS      4

/* What a socket plays, besides a SID (hardsidusb_socket_sid()) */
#define HARDSIDUSB_SOCKET_UNUSED    -1  /* no address, or no chip */
#define HARDSIDUSB_SOCKET_NO_SID    -2  /* no SID at its address */
#define HARDSIDUSB_SOCKET_TAKEN     -3  /* the SIDs there play on lower sockets */

/* Values of SidHardSIDUSBSocketChip<n> */
#define HARDSIDUSB_CHIP_NONE    0
#define HARDSIDUSB_CHIP_6581    1
#define HARDSIDUSB_CHIP_8580    2

/* Values of SidHardSIDUSBTiming */
#define HARDSIDUSB_TIMING_CYCLE_EXACT   0
#define HARDSIDUSB_TIMING_LOW_LATENCY   1

/* Values of SidHardSIDUSBPitch */
#define HARDSIDUSB_PITCH_CORRECTED      0
#define HARDSIDUSB_PITCH_RAW            1

/** \brief  One unit plugged in, for a device list in a UI */
typedef struct hardsidusb_unit_s {
    char location[32];      /**< the value for SidHardSIDUSBDevice */
    char name[48];          /**< "HardSID 4U at 0-1.2" */
} hardsidusb_unit_t;

/* Always declared, so the UIs can ask without an #ifdef */
int hardsidusb_available(void);
int hardsidusb_machine_supported(void);

#ifdef HAVE_HARDSIDUSB

struct sid_hsusb_snapshot_state_s;

int hardsidusb_resources_init(void);
void hardsidusb_resources_shutdown(void);
int hardsidusb_cmdline_options_init(void);

int hardsidusb_open(void);
int hardsidusb_close(void);
void hardsidusb_shutdown(void);
void hardsidusb_reset(void);
int hardsidusb_read(uint16_t addr, int chipno);
void hardsidusb_store(uint16_t addr, uint8_t val, int chipno);
void hardsidusb_set_machine_parameter(long cycles_per_sec);
void hardsidusb_sound_changed(void);
void hardsidusb_suspend(void);
void hardsidusb_resume(void);

void hardsidusb_state_read(int chipno, struct sid_hsusb_snapshot_state_s *sid_state);
void hardsidusb_state_write(int chipno, struct sid_hsusb_snapshot_state_s *sid_state);

int hardsidusb_list_units(hardsidusb_unit_t *units, int max);

/** \brief  The SID a socket plays now
 *
 * \param[in]   socket  socket number, 0 for socket 1
 *
 * \return  VICE's SID number (0 for SID #1), or HARDSIDUSB_SOCKET_UNUSED,
 *          HARDSIDUSB_SOCKET_NO_SID or HARDSIDUSB_SOCKET_TAKEN
 */
int hardsidusb_socket_sid(int socket);
void hardsidusb_status_text(char *buf, size_t size);

#endif /* HAVE_HARDSIDUSB */

#endif /* VICE_HARDSIDUSB_H */
