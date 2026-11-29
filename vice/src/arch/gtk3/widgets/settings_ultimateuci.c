/** \file   settings_ultimateuci.c
 * \brief   Settings widget for the Ultimate Command Interface (UCI)
 *
 * The 1541 Ultimate-II / Ultimate 64 command interface at $DF1C-$DF1F
 * (DOS, network and control targets), used by netsid and other software.
 */

/*
 * $VICERES UltimateUCI             x64 x64sc xscpu64 x128
 * $VICERES UltimateUCIProduct      x64 x64sc xscpu64 x128
 * $VICERES UltimateUCIMAC          x64 x64sc xscpu64 x128
 * $VICERES UltimateUCIIP           x64 x64sc xscpu64 x128
 * $VICERES UltimateUCILoadConfig   x64 x64sc xscpu64 x128
 * $VICERES UltimateUCITempFS       x64 x64sc xscpu64 x128
 * $VICERES UltimateUCIEmptyCloses  x64 x64sc xscpu64 x128
 * $VICERES UltimateUCIReadWait     x64 x64sc xscpu64 x128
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
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 *  02111-1307  USA.
 *
 */

#include "vice.h"
#include <gtk/gtk.h>

#include "vice_gtk3.h"

#include "settings_ultimateuci.h"


/** \brief  Widgets greyed out while the interface is off */
static GtkWidget *options_grid = NULL;


/** \brief  Create left-aligned label with markup
 *
 * \param[in]   text    label text (Pango markup)
 *
 * \return  GtkLabel
 */
static GtkWidget *create_label(const char *text)
{
    GtkWidget *label = gtk_label_new(NULL);

    gtk_label_set_markup(GTK_LABEL(label), text);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0);
    return label;
}

/** \brief  Add a label and a text entry for a string resource
 *
 * The entry sets the resource on Enter or when it loses focus; an invalid
 * value (a bad MAC or IP address) is not taken and the old one comes back.
 *
 * \param[in]   grid        grid to add to
 * \param[in]   row         row in \a grid
 * \param[in]   title       label text
 * \param[in]   resource    resource name
 * \param[in]   hint        tooltip text
 */
static void add_entry(GtkWidget *grid, int row, const char *title,
                      const char *resource, const char *hint)
{
    GtkWidget *label = create_label(title);
    GtkWidget *entry = vice_gtk3_resource_entry_new(resource);

    gtk_widget_set_hexpand(entry, TRUE);
    gtk_widget_set_tooltip_text(entry, hint);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), entry, 1, row, 1, 1);
}

/** \brief  Handler for the 'toggled' event of the enable check button
 *
 * \param[in]   widget  check button
 * \param[in]   data    unused
 */
static void on_enable_toggled(GtkWidget *widget, gpointer data)
{
    gtk_widget_set_sensitive(options_grid,
                             gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget)));
}

/** \brief  Create widget for the Ultimate Command Interface settings
 *
 * \param[in]   parent  parent widget (unused)
 *
 * \return  GtkGrid
 */
GtkWidget *settings_ultimateuci_widget_create(GtkWidget *parent)
{
    GtkWidget *grid;
    GtkWidget *enable;
    GtkWidget *label;
    GtkWidget *check;
    GtkWidget *spin;
    GtkWidget *wait_box;
    int row = 0;
    int orow = 0;

    grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    enable = vice_gtk3_resource_check_button_new("UltimateUCI",
            "Enable the Ultimate Command Interface ($DF1C-$DF1F)");
    gtk_grid_attach(GTK_GRID(grid), enable, 0, row++, 2, 1);

    label = create_label("The command interface of the 1541 Ultimate-II and the"
                         " Ultimate 64: a file system in memory, network sockets"
                         " on the host (TCP and UDP) and the hardware info"
                         " commands. Used by netsid and other Ultimate software.");
    gtk_grid_attach(GTK_GRID(grid), label, 0, row++, 2, 1);

    /* everything below is greyed out while the interface is off */
    options_grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(options_grid), 16);
    gtk_grid_set_row_spacing(GTK_GRID(options_grid), 8);
    gtk_grid_attach(GTK_GRID(grid), options_grid, 0, row++, 2, 1);

    label = create_label("<b>Reported hardware</b>");
    gtk_widget_set_margin_top(label, 8);
    gtk_grid_attach(GTK_GRID(options_grid), label, 0, orow++, 2, 1);

    add_entry(options_grid, orow++, "Product name", "UltimateUCIProduct",
              "Name GET_HWINFO reports, e.g. \"Ultimate 64 Elite\" or \"Ultimate II+\"");
    add_entry(options_grid, orow++, "MAC address", "UltimateUCIMAC",
              "aa:bb:cc:dd:ee:ff");
    add_entry(options_grid, orow++, "IP address", "UltimateUCIIP",
              "ip[/netmask[/gateway]], e.g. 192.168.64.64 (netmask 255.255.255.0 and"
              " gateway x.x.x.1 by default). A program can change it with SET_IPADDR;"
              " that address stays over a C64 reset, as on the Ultimate.");

    label = create_label("<small>Press Enter (or leave the field) to apply a change."
                         " The network sockets are real sockets of this computer;"
                         " the MAC and IP address are only reported to the C64.</small>");
    gtk_grid_attach(GTK_GRID(options_grid), label, 0, orow++, 2, 1);

    label = create_label("<b>Firmware details</b>");
    gtk_widget_set_margin_top(label, 8);
    gtk_grid_attach(GTK_GRID(options_grid), label, 0, orow++, 2, 1);

    check = vice_gtk3_resource_check_button_new("UltimateUCILoadConfig",
            "LOAD_CONFIG command ($50, firmware 3.15 and later)");
    gtk_grid_attach(GTK_GRID(options_grid), check, 0, orow++, 2, 1);

    check = vice_gtk3_resource_check_button_new("UltimateUCITempFS",
            "New files can be made in /Temp (not on U64 firmware 3.15a)");
    gtk_grid_attach(GTK_GRID(options_grid), check, 0, orow++, 2, 1);

    check = vice_gtk3_resource_check_button_new("UltimateUCIEmptyCloses",
            "An empty UDP datagram closes the socket (firmware 3.15a)");
    gtk_grid_attach(GTK_GRID(options_grid), check, 0, orow++, 2, 1);

    label = create_label("Socket read wait");
    wait_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    spin = vice_gtk3_resource_spin_int_new("UltimateUCIReadWait", 0, 10000, 10);
    gtk_widget_set_tooltip_text(spin,
            "A socket read with no data waiting stays busy this long, like the"
            " firmware's 40 ms receive timeout (0 = answer at once)");
    gtk_box_pack_start(GTK_BOX(wait_box), spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(wait_box), create_label("ms (firmware: 40)"), FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(options_grid), label,    0, orow, 1, 1);
    gtk_grid_attach(GTK_GRID(options_grid), wait_box, 1, orow++, 1, 1);

    g_signal_connect(enable, "toggled", G_CALLBACK(on_enable_toggled), NULL);
    on_enable_toggled(enable, NULL);

    gtk_widget_show_all(grid);
    return grid;
}
