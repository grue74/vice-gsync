/** \file   settings_hardsidusb.c
 * \brief   HardSID USB settings page
 *
 * \author  Max A. Vilkki a.k.a. codise
 *
 * Written with the help of Claude Opus 5.5 (Anthropic); this note is about
 * the code's origin, not a copyright claim.
 */

/*
 * $VICERES SidHardSIDUSBDevice         x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBTiming         x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBLatency        x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBPitch          x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBSocketChip1    x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBSocketChip2    x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBSocketChip3    x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBSocketChip4    x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBSocketAddress1 x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBSocketAddress2 x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBSocketAddress3 x64 x64sc xscpu64 x128 vsid
 * $VICERES SidHardSIDUSBSocketAddress4 x64 x64sc xscpu64 x128 vsid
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
#include <string.h>

#include "hardsidusb.h"
#include "lib.h"
#include "mainlock.h"
#include "resources.h"
#include "sid.h"
#include "vice_gtk3.h"

#include "settings_hardsidusb.h"

#ifdef HAVE_HARDSIDUSB

/** \brief  Values of SidHardSIDUSBTiming */
static const vice_gtk3_combo_entry_int_t hsusb_timings[] = {
    { "Cycle exact",    HARDSIDUSB_TIMING_CYCLE_EXACT },
    { "Low latency",    HARDSIDUSB_TIMING_LOW_LATENCY },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};

/** \brief  Values of SidHardSIDUSBPitch */
static const vice_gtk3_combo_entry_int_t hsusb_pitches[] = {
    { "Corrected to the machine's clock",   HARDSIDUSB_PITCH_CORRECTED },
    { "Raw (as written)",                   HARDSIDUSB_PITCH_RAW },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};

/** \brief  Values of SidHardSIDUSBSocketChip<n> */
static const vice_gtk3_combo_entry_int_t hsusb_chips[] = {
    { "6581",           HARDSIDUSB_CHIP_6581 },
    { "8580",           HARDSIDUSB_CHIP_8580 },
    { "None",           HARDSIDUSB_CHIP_NONE },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};

/** \brief  Values of SidHardSIDUSBSocketAddress<n>: not played, $D400-$D7E0,
 *          $DE00-$DFE0 (made once)
 */
static vice_gtk3_combo_entry_int_t hsusb_addresses[1 + 32 + 16 + 1];

/** \brief  Names of the addresses in hsusb_addresses */
static char hsusb_address_names[32 + 16][8];

/** \brief  The status line */
static GtkWidget *hsusb_status = NULL;

/** \brief  What each socket plays, next to its address */
static GtkWidget *hsusb_socket_plays[HARDSIDUSB_SOCKETS];

/** \brief  Fill hsusb_addresses (once) */
static void hsusb_addresses_init(void)
{
    static char not_played[] = "Not played";
    int n = 0;
    int a;

    if (hsusb_addresses[0].name != NULL) {
        return;
    }
    hsusb_addresses[n].name = not_played;
    hsusb_addresses[n].id = 0;
    n++;
    for (a = 0xd400; a <= 0xdfe0; a += 0x20) {
        if (a >= 0xd800 && a < 0xde00) {
            continue;
        }
        g_snprintf(hsusb_address_names[n - 1], sizeof hsusb_address_names[0], "$%04X",
                   (unsigned int)a);
        hsusb_addresses[n].name = hsusb_address_names[n - 1];
        hsusb_addresses[n].id = a;
        n++;
    }
    hsusb_addresses[n].name = NULL;
    hsusb_addresses[n].id = -1;
}

/** \brief  Show what each socket plays */
static void hsusb_sockets_update(void)
{
    int s;

    for (s = 0; s < HARDSIDUSB_SOCKETS; s++) {
        int sid;
        char text[64];

        if (hsusb_socket_plays[s] == NULL) {
            continue;
        }
        sid = hardsidusb_socket_sid(s);
        if (sid >= 0) {
            g_snprintf(text, sizeof text, "SID #%d", sid + 1);
        } else if (sid == HARDSIDUSB_SOCKET_NO_SID) {
            g_snprintf(text, sizeof text, "silent: no SID at this address");
        } else if (sid == HARDSIDUSB_SOCKET_TAKEN) {
            g_snprintf(text, sizeof text, "silent: add another SID at this address");
        } else {
            g_snprintf(text, sizeof text, "-");
        }
        gtk_label_set_text(GTK_LABEL(hsusb_socket_plays[s]), text);
    }
}

/** \brief  The timer that refreshes it */
static guint hsusb_status_timer = 0;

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

/** \brief  Refresh the status line
 *
 * \param[in]   data    unused
 *
 * \return  G_SOURCE_CONTINUE
 */
static gboolean hsusb_status_update(gpointer data)
{
    char text[256];
    int engine = 0;

    if (hsusb_status != NULL) {
        /* the engine can be switched away on the VICE thread (a snapshot,
           the monitor): ask under the main lock */
        mainlock_obtain();
        resources_get_int("SidEngine", &engine);
        if (engine == SID_ENGINE_HARDSIDUSB) {
            hardsidusb_status_text(text, sizeof text);
        } else {
            g_snprintf(text, sizeof text,
                       "Not in use: choose \"HardSID USB\" as the SID engine on the SID page.");
        }
        hsusb_sockets_update();
        mainlock_release();
        gtk_label_set_text(GTK_LABEL(hsusb_status), text);
    }
    return G_SOURCE_CONTINUE;
}

/** \brief  Stop the status timer when the page goes
 *
 * \param[in]   widget  the page
 * \param[in]   data    unused
 */
static void on_destroy(GtkWidget *widget, gpointer data)
{
    if (hsusb_status_timer != 0) {
        g_source_remove(hsusb_status_timer);
        hsusb_status_timer = 0;
    }
    hsusb_status = NULL;
    memset(hsusb_socket_plays, 0, sizeof hsusb_socket_plays);
}

/** \brief  Create the unit combo: "auto" and the units plugged in now
 *
 * \return  GtkComboBox
 */
static GtkWidget *create_device_combo(void)
{
    vice_gtk3_combo_entry_str_t entries[12];
    hardsidusb_unit_t units[8];
    const char *current = NULL;
    int count;
    int n = 0;
    int i;
    int have_current = 0;
    GtkWidget *combo;

    resources_get_string("SidHardSIDUSBDevice", &current);
    entries[n].id = lib_strdup("auto");
    entries[n].value = lib_strdup("The first unit found");
    n++;
    count = hardsidusb_list_units(units, 8);
    for (i = 0; i < count; i++) {
        entries[n].id = lib_strdup(units[i].location);
        entries[n].value = lib_strdup(units[i].name);
        if (current != NULL && strcmp(current, units[i].location) == 0) {
            have_current = 1;
        }
        n++;
    }
    if (current != NULL && strcmp(current, "auto") != 0 && !have_current) {
        /* keep a unit that isn't plugged in now selectable */
        entries[n].id = lib_strdup(current);
        entries[n].value = lib_msprintf("%s (not plugged in)", current);
        n++;
    }
    entries[n].id = NULL;
    entries[n].value = NULL;
    combo = vice_gtk3_resource_combo_str_new("SidHardSIDUSBDevice", entries);
    for (i = 0; i < n; i++) {
        lib_free(entries[i].id);
        lib_free(entries[i].value);
    }
    return combo;
}

#endif /* HAVE_HARDSIDUSB */

/** \brief  Create the HardSID USB settings page
 *
 * \param[in]   parent  parent widget (unused)
 *
 * \return  GtkGrid
 */
GtkWidget *settings_hardsidusb_widget_create(GtkWidget *parent)
{
    GtkWidget *grid;
#ifdef HAVE_HARDSIDUSB
    GtkWidget *sockets;
    GtkWidget *label;
    int row = 0;
    int i;

    grid = vice_gtk3_grid_new_spaced(16, 8);

    hsusb_status = gtk_label_new("");
    gtk_widget_set_halign(hsusb_status, GTK_ALIGN_START);
    gtk_label_set_line_wrap(GTK_LABEL(hsusb_status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(hsusb_status), 60);
    gtk_grid_attach(GTK_GRID(grid), hsusb_status, 0, row++, 4, 1);

    gtk_grid_attach(GTK_GRID(grid), label_new("Unit"), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), create_device_combo(), 1, row, 3, 1);
    row++;

    gtk_grid_attach(GTK_GRID(grid), label_new("Timing"), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid),
                    vice_gtk3_resource_combo_int_new("SidHardSIDUSBTiming", hsusb_timings),
                    1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), label_new("Latency (ms)"), 2, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid),
                    vice_gtk3_resource_spin_int_new("SidHardSIDUSBLatency", 10, 200, 1),
                    3, row, 1, 1);
    row++;

    gtk_grid_attach(GTK_GRID(grid), label_new("Pitch"), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid),
                    vice_gtk3_resource_combo_int_new("SidHardSIDUSBPitch", hsusb_pitches),
                    1, row, 3, 1);
    row++;

    gtk_grid_attach(GTK_GRID(grid), label_new("Clock correction (ppm)"), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid),
                    vice_gtk3_resource_spin_int_new("SidHardSIDUSBClockPPM", -2000, 2000, 1),
                    1, row, 1, 1);
    row++;
    label = label_new("<small>The unit's SIDs run from its own 1 MHz crystal, which is a little "
                      "off on every unit: how much, in parts per million (+100 = 1.0001 MHz). "
                      "VICE uses it to time the writes and to correct the pitch to the "
                      "emulated machine's clock. 0 is fine for most units; 100 ppm is about "
                      "0.2 cents of pitch. A change restarts the playback.</small>");
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 60);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row++, 4, 1);

    label = label_new("<b>Sockets</b>");
    gtk_widget_set_margin_top(label, 8);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row++, 4, 1);

    hsusb_addresses_init();
    sockets = vice_gtk3_grid_new_spaced(16, 8);
    gtk_grid_attach(GTK_GRID(sockets), label_new("Socket"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(sockets), label_new("Chip"), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(sockets), label_new("Address"), 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(sockets), label_new("Plays"), 3, 0, 1, 1);
    for (i = 1; i <= HARDSIDUSB_SOCKETS; i++) {
        char text[16];
        GtkWidget *combo;

        g_snprintf(text, sizeof text, "%d", i);
        gtk_grid_attach(GTK_GRID(sockets), label_new(text), 0, i, 1, 1);
        gtk_grid_attach(GTK_GRID(sockets),
                        vice_gtk3_resource_combo_int_new_sprintf("SidHardSIDUSBSocketChip%d",
                                                                 hsusb_chips, i),
                        1, i, 1, 1);
        combo = vice_gtk3_resource_combo_int_new_sprintf("SidHardSIDUSBSocketAddress%d",
                                                         hsusb_addresses, i);
        gtk_widget_set_tooltip_text(combo,
                "The SID this socket plays: the one at this address (SID #1 is"
                " $D400, the extra SIDs are set on the SID page)");
        gtk_grid_attach(GTK_GRID(sockets), combo, 2, i, 1, 1);
        hsusb_socket_plays[i - 1] = label_new("");
        gtk_grid_attach(GTK_GRID(sockets), hsusb_socket_plays[i - 1], 3, i, 1, 1);
    }
    gtk_grid_attach(GTK_GRID(grid), sockets, 0, row++, 4, 1);
    label = label_new("<small>Each socket plays the SID at its address. VICE has SID #1 at "
                      "$D400 and the extra SIDs where the SID page puts them: a socket at "
                      "an address without a SID stays silent. Two sockets at one address "
                      "need two SIDs there (an extra SID can share an address).</small>");
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 60);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row++, 4, 1);

    hsusb_status_update(NULL);
    hsusb_status_timer = g_timeout_add(500, hsusb_status_update, NULL);
    g_signal_connect(grid, "destroy", G_CALLBACK(on_destroy), NULL);
#else
    grid = gtk_label_new("HardSID USB support is not built in.");
#endif
    gtk_widget_show_all(grid);
    return grid;
}
