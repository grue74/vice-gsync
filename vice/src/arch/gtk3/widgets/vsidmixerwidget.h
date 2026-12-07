/** \file   vsidmixerwidget.h
 * \brief   GTK3 mixer widget for VSID - header
 *
 * \author  Bas Wassink <b.wassink@ziggo.nl>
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

#ifndef VICE_VSIDMIXERWIDGET_H
#define VICE_VSIDMIXERWIDGET_H

#include "vice.h"
#include <gtk/gtk.h>

GtkWidget *vsid_mixer_widget_create(void);
void       vsid_mixer_widget_update(void);

/* Set the function the panel's "Export tune..." button calls (VSID only) */
void       vsid_mixer_widget_set_export_handler(void (*handler)(void));

/* Editor of an extra SID's own filter settings (chipno 1 = SID #2): reSIDfp
 * 6581 sliders that write Sid<n>ProfileData. on_changed: the SID's profile
 * name changed (may be NULL). */
void       sid_profile_editor_open(int chipno, GtkWidget *from, void (*on_changed)(void));
void       sid_profile_editor_close(int chipno);
gboolean   sid_profile_editor_possible(int chipno);

#endif
