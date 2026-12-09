/** \file   sidprofilefile.h
 * \brief   reSIDfp 6581 chip profile files (XML) - header
 */

/*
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

#ifndef VICE_SIDPROFILEFILE_H
#define VICE_SIDPROFILEFILE_H

#include <glib.h>

/** \brief  Profile level this build understands
 *
 * A profile file names the level it needs; a VICE whose level is lower
 * refuses it (and says which release it needs), so an older binary never
 * plays a newer profile with a different sound.
 *
 * BUMP THIS when a resource is added to the profile resources
 * (sidfilterpresets.c profile_resources[]), when a resource's range or scale
 * changes, or when model code changes what existing values sound like. New
 * resources must default to the old behaviour, so files of a lower level keep
 * their sound in newer builds.
 *
 * Level 1: vice-gsync 3.10-gsync-16 (the 31 resources of profile_resources[]
 * on 3 Dec 2026, DAC saturation setting included).
 * Level 2: vice-gsync 3.10-gsync-20 (+ SidResid6581MixerSpread, 8 Dec 2026; a
 * level 1 file sets it to 0 = the old sound).
 */
#define SID_PROFILE_LEVEL 2

/** \brief  First vice-gsync release with this level (written into exported
 *          files, shown by older builds that refuse them): keep in step with
 *          SID_PROFILE_LEVEL */
#define SID_PROFILE_RELEASE "3.10-gsync-20"

/** \brief  Largest profile file read (bytes) */
#define SID_PROFILE_MAX_FILE    65536
/** \brief  Most settings in one profile */
#define SID_PROFILE_MAX_SETTINGS 128
/** \brief  Longest profile name (characters) */
#define SID_PROFILE_MAX_NAME    64

/** \brief  A parsed profile file (strings are UTF-8, g_free()d by
 *          sid_profile_file_free()) */
typedef struct sid_profile_file_s {
    char *name;         /**< profile name, shown in the list */
    char *chip;         /**< chip markings (may be NULL) */
    char *description;  /**< free text (may be NULL) */
    char *release;      /**< first release that reads the file (may be NULL) */
    int   level;        /**< profile level the file needs */
    char *values;       /**< "Resource=value;..." of the settings */
} sid_profile_file_t;

sid_profile_file_t *sid_profile_file_parse(const char *text,
                                           gsize len,
                                           const char * const *allowed,
                                           int build_level,
                                           char **error);
sid_profile_file_t *sid_profile_file_load(const char *path,
                                          const char * const *allowed,
                                          int build_level,
                                          char **error);
void sid_profile_file_free(sid_profile_file_t *profile);
char *sid_profile_file_to_xml(const sid_profile_file_t *profile);

#endif
