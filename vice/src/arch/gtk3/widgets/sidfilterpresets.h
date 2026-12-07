/** \file   sidfilterpresets.h
 * \brief   Saved SID filter settings ("My settings") - header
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

#ifndef VICE_SIDFILTERPRESETS_H
#define VICE_SIDFILTERPRESETS_H

#include "vice.h"

#include <gtk/gtk.h>

/* Create the saved-settings controls (list + Delete, name + Save, status).
 * on_loaded is called after a preset was loaded, so the host can show the new
 * values on its sliders. It may be NULL. */
GtkWidget *sid_filter_presets_widget_create(void (*on_loaded)(void));

#ifdef HAVE_RESIDFP
/* Create SID #1's reSIDfp 6581 chip profile list (filter settings fitted to
 * real chips). on_applied is called after a profile was set; it may be NULL. */
GtkWidget *sid_chip_profile_combo_create(void (*on_applied)(void));

/* "Import profile..." and "Export profile..." in a box (profile files, see
 * sidprofilefile.c). An import goes into every list and is set on SID #1,
 * then on_applied (may be NULL) is called; Export asks which SID's settings
 * to save. */
GtkWidget *sid_profile_io_buttons_create(void (*on_applied)(void));

/* Create the chip profile list of an extra SID (chipno 1 = SID #2): "Same as
 * SID #1" (Sid<n>Profile empty), or a profile of its own (Sid<n>Profile and
 * Sid<n>ProfileData). */
GtkWidget *sid_extra_profile_combo_create(int chipno);

/* Every chip profile setting as "Resource=value;...": SID #1's current
 * settings (data NULL), or the values of data with defaults for the missing
 * ones. g_free() the result. */
char *sid_profile_full_values(const char *data);

/* Is there a built-in or imported profile of that name? */
gboolean sid_profile_is_listed(const char *name);

/* Ask a name and keep values as an imported profile (in every profile list).
 * Returns the name it got (g_free()) or NULL if cancelled. */
char *sid_profile_save_values(GtkWidget *from, const char *values, const char *suggested);
#endif

#endif
