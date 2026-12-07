/** \file   settings_usbsid.c
 * \brief   USBSID-Pico settings page
 *
 * The USBSID-Pico options, moved here from the SID page.
 */

/*
 * $VICERES SidUSBSIDReadMode           all
 * $VICERES SidUSBSIDAudioMode          all
 * $VICERES SidUSBSIDDiffSize           all
 * $VICERES SidUSBSIDBufferSize         all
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

#include "vice.h"

#include <gtk/gtk.h>

#include "resources.h"
#include "sid.h"
#include "vice_gtk3.h"

#include "settings_usbsid.h"

#ifdef HAVE_USBSID

/** \brief  Values for the "SidUSBSIDDiffSize" resource */
static const vice_gtk3_radiogroup_entry_t us_diffsizes_radio[] = {
    { "32",   32 },
    { "64",   64 },
    { "128", 128 },
    { "256", 256 },
    { NULL,   -1 }
};

/** \brief  Values for the "SidUSBSIDBufferSize" resource */
static const vice_gtk3_radiogroup_entry_t us_buffsizes_radio[] = {
    { "512",     512 },
    { "1024",   1024 },
    { "2048",   2048 },
    { "4092",   4092 },
    { "8192",   8192 },
    { "16384", 16384 },
    { NULL,   -1 }
};

/** \brief  Make a left-aligned label (with Pango markup)
 *
 * \param[in]   text    label text
 *
 * \return  GtkLabel
 */
static GtkWidget *label_new(const char *text)
{
    GtkWidget *label = gtk_label_new(NULL);

    gtk_label_set_markup(GTK_LABEL(label), text);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    return label;
}

/** \brief  A titled block: the title above the widget
 *
 * \param[in]   title   title (Pango markup)
 * \param[in]   widget  the widget
 *
 * \return  GtkGrid
 */
static GtkWidget *titled(const char *title, GtkWidget *widget)
{
    GtkWidget *grid = gtk_grid_new();

    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_attach(GTK_GRID(grid), label_new(title), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), widget, 0, 1, 1, 1);
    return grid;
}

#endif /* HAVE_USBSID */

/** \brief  Create the USBSID-Pico settings page
 *
 * \param[in]   parent  parent widget (unused)
 *
 * \return  GtkGrid
 */
GtkWidget *settings_usbsid_widget_create(GtkWidget *parent)
{
    GtkWidget *grid;
#ifdef HAVE_USBSID
    GtkWidget *switches;
    GtkWidget *label;
    int engine = 0;

    grid = vice_gtk3_grid_new_spaced(32, 16);

    resources_get_int("SidEngine", &engine);
    label = label_new(engine == SID_ENGINE_USBSID
                      ? "These settings are in use: the SID engine is USBSID-Pico."
                      : "Not in use: choose \"USBSID-Pico\" as the SID engine on the"
                        " SID page.");
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 60);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 3, 1);

    switches = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(switches), 8);
    gtk_grid_attach(GTK_GRID(switches),
                    vice_gtk3_resource_check_button_new("SidUSBSIDReadMode",
                                                        "Enable read mode"),
                    0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(switches),
                    vice_gtk3_resource_check_button_new("SidUSBSIDAudioMode",
                                                        "Enable stereo mode"),
                    0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), titled("<b>Options</b>", switches), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid),
                    titled("<b>Buffer diff</b>",
                           vice_gtk3_resource_radiogroup_new("SidUSBSIDDiffSize",
                                                             us_diffsizes_radio,
                                                             GTK_ORIENTATION_VERTICAL)),
                    1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid),
                    titled("<b>Buffer size</b>",
                           vice_gtk3_resource_radiogroup_new("SidUSBSIDBufferSize",
                                                             us_buffsizes_radio,
                                                             GTK_ORIENTATION_VERTICAL)),
                    2, 1, 1, 1);
#else
    grid = gtk_label_new("USBSID-Pico support is not built in.");
#endif
    gtk_widget_show_all(grid);
    return grid;
}
