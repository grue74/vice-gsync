/** \file   settings_crtshader.c
 * \brief   GTK3 settings page for the GPU CRT shader
 *
 * \author  Jarkko Lehti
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

#include "crtshaderwindow.h"
#include "machine.h"
#include "uivideo.h"

#include "settings_crtshader.h"


/** \brief  Create the GPU CRT shader settings page
 *
 * The same panel as the GPU CRT shader controls window. The C128 gets a tab
 * each for the VICII and the VDC, like the CRT page.
 *
 * \param[in]   parent  parent widget (ignored)
 *
 * \return  GtkGrid
 */
GtkWidget *settings_crtshader_widget_create(GtkWidget *parent)
{
    GtkWidget *grid;

    grid = gtk_grid_new();

    if (machine_class == VICE_MACHINE_C128) {
        GtkWidget *stack;
        GtkWidget *switcher;

        stack = gtk_stack_new();
        gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_NONE);
        gtk_stack_add_titled(GTK_STACK(stack), crt_shader_panel_create("VICII"), "VICII", "VICIIe");
        gtk_stack_add_titled(GTK_STACK(stack), crt_shader_panel_create("VDC"), "VDC", "VDC");

        switcher = gtk_stack_switcher_new();
        gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), GTK_STACK(stack));
        gtk_widget_set_halign(switcher, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_bottom(switcher, 8);

        gtk_grid_attach(GTK_GRID(grid), switcher, 0, 0, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), stack, 0, 1, 1, 1);
    } else {
        gtk_grid_attach(GTK_GRID(grid), crt_shader_panel_create(uivideo_chip_name()), 0, 0, 1, 1);
    }

    gtk_widget_show_all(grid);
    return grid;
}
