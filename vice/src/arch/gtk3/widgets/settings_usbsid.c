/** \file   settings_usbsid.c
 * \brief   USBSID-Pico settings page
 *
 * The USBSID-Pico options, moved here from the SID page. The board order
 * list (upstream's multiboard support) is shown with more than one board.
 */

/*
 * $VICERES SidUSBSIDReadMode           all
 * $VICERES SidUSBSIDAudioMode          all
 * $VICERES SidUSBSIDDiffSize           all
 * $VICERES SidUSBSIDBufferSize         all
 * $VICERES SidUSBSIDBoards             all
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

#include "resources.h"
#include "sid.h"
#include "usbsid.h"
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

/** rief  USBSID board combo boxes, one per board row */
static GtkWidget *us_board_combos[USBSID_MAX_BOARDS];
/** rief  Number of valid entries in us_board_combos */
static int us_board_rows = 0;
/** rief  Guard flag: ignore combo signals while filling the combos */
static gboolean us_boards_updating = FALSE;

/** \brief  Rebuild the "SidUSBSIDBoards" resource from the board combos
 *
 * Collects the serials selected in rows Board 1..N in order, skips "none"
 * entries and duplicate serials, and stores the comma separated list.
 */
static void us_boards_update_resource(void)
{
    const char *serials[USBSID_MAX_BOARDS];
    GString    *list;
    int         count = 0;
    int         row;

    list = g_string_new(NULL);
    for (row = 0; row < us_board_rows; row++) {
        const char *id;
        gboolean    dup = FALSE;
        int         i;

        id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(us_board_combos[row]));
        if (id == NULL || *id == '\0') {
            continue;   /* "none" */
        }
        for (i = 0; i < count; i++) {
            if (strcmp(serials[i], id) == 0) {
                dup = TRUE;
                break;
            }
        }
        if (dup) {
            continue;
        }
        if (count > 0) {
            g_string_append_c(list, ',');
        }
        g_string_append(list, id);
        serials[count++] = id;
    }
    resources_set_string("SidUSBSIDBoards", list->str);
    g_string_free(list, TRUE);
}

/** \brief  Handler for the 'changed' event of a USBSID board combo
 *
 * \param[in]   combo   combo box (unused)
 * \param[in]   data    extra event data (unused)
 */
static void on_us_board_changed(GtkComboBox *combo, gpointer data)
{
    if (!us_boards_updating) {
        us_boards_update_resource();
    }
}

/** \brief  Create widget to select the USBSID boards and their order
 *
 * One row per detected board (at most USBSID_MAX_BOARDS), each row holds a
 * combo box with the detected serials. Rows after the first also offer
 * "none". A serial in "SidUSBSIDBoards" that is not detected is added to
 * its row as "<serial> (not connected)".
 *
 * \return  GtkGrid
 */
static GtkWidget *create_us_boards_widget(void)
{
    GtkWidget  *grid;
    GtkWidget  *label;
    const char *current = NULL;
    char      **tokens;
    char        serials[USBSID_MAX_BOARDS][64];
    int         numsids[USBSID_MAX_BOARDS];
    int         detected;
    int         ntokens;
    int         row;
    int         i;

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);

    label = label_new("<b>Boards</b>");
    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 2, 1);

    detected = 0;
    for (i = 0; i < usbsid_board_count() && detected < USBSID_MAX_BOARDS; i++) {
        if (usbsid_board_info(i,
                              serials[detected],
                              sizeof serials[detected],
                              &numsids[detected]) == 0) {
            detected++;
        }
    }

    if (resources_get_string("SidUSBSIDBoards", &current) < 0 || current == NULL) {
        current = "";
    }
    tokens = g_strsplit(current, ",", USBSID_MAX_BOARDS + 1);
    ntokens = (int)g_strv_length(tokens);

    us_boards_updating = TRUE;
    us_board_rows = detected;
    for (row = 0; row < detected; row++) {
        GtkWidget  *row_label;
        GtkWidget  *combo;
        char       *text;
        const char *wanted = NULL;
        gboolean    found = FALSE;

        text = g_strdup_printf("Board %d", row + 1);
        row_label = gtk_label_new(text);
        g_free(text);
        gtk_widget_set_halign(row_label, GTK_ALIGN_START);
        gtk_widget_set_margin_start(row_label, 16);

        combo = gtk_combo_box_text_new();
        if (row > 0) {
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), "", "none");
        }
        for (i = 0; i < detected; i++) {
            if (numsids[i] >= 0) {
                text = g_strdup_printf("%s (%d SIDs)", serials[i], numsids[i]);
            } else {
                text = g_strdup(serials[i]);
            }
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), serials[i], text);
            g_free(text);
        }

        if (row < ntokens) {
            wanted = g_strstrip(tokens[row]);
            if (*wanted == '\0') {
                wanted = NULL;
            }
        }
        if (wanted != NULL) {
            for (i = 0; i < detected; i++) {
                if (strcmp(serials[i], wanted) == 0) {
                    found = TRUE;
                    break;
                }
            }
            if (!found) {
                text = g_strdup_printf("%s (not connected)", wanted);
                gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), wanted, text);
                g_free(text);
            }
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), wanted);
        } else {
            /* row 1 without serial: first detected board, other rows: "none" */
            gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
        }

        g_signal_connect(combo, "changed", G_CALLBACK(on_us_board_changed), NULL);
        us_board_combos[row] = combo;

        gtk_grid_attach(GTK_GRID(grid), row_label, 0, row + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), combo,     1, row + 1, 1, 1);
    }
    us_boards_updating = FALSE;
    g_strfreev(tokens);

    gtk_widget_show_all(grid);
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
    if (usbsid_board_count() > 1) {
        gtk_grid_attach(GTK_GRID(grid), create_us_boards_widget(), 0, 2, 3, 1);
    }
#else
    grid = gtk_label_new("USBSID-Pico support is not built in.");
#endif
    gtk_widget_show_all(grid);
    return grid;
}
