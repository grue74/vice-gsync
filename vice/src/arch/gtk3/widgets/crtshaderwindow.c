/** \file   crtshaderwindow.c
 * \brief   GTK3 GPU CRT shader panel, settings page and window for live tuning
 *
 * The panel holds a "GPU CRT shader on" switch, "Reset to defaults" and all
 * the shader settings. It is used by the "GPU CRT shader" settings page and
 * by a small window that stays open next to the emulator window, where
 * every change shows at once while the emulation keeps running.
 *
 * \author  Jarkko Lehti
 */

/*
 * $VICERES CrtcFilter      xpet xcbm2
 * $VICERES TEDFilter       xplus4
 * $VICERES VDCFilter       x128
 * $VICERES VICFilter       xvic
 * $VICERES VICIIFilter     x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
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
#include <stdio.h>

#include "machine.h"
#include "resources.h"
#include "ui.h"
#include "uivideo.h"
#include "video.h"
#include "videorenderfilterwidget.h"

#include "crtshaderwindow.h"


/** \brief  The window, NULL while closed */
static GtkWidget *shader_window = NULL;


/** \brief  Shader resources reset by "Reset to defaults", without the chip */
static const char * const shader_resources[] = {
    "CRTShaderMonitor",
    "CRTShaderCurved",
    "CRTShaderCurvature",
    "CRTShaderCorner",
    "CRTShaderScanlines",
    "CRTShaderBeamWidth",
    "CRTShaderBeamGrow",
    "CRTShaderMaskType",
    "CRTShaderMask",
    "CRTShaderMaskSize",
    "CRTShaderBloom",
    "CRTShaderHalation",
    "CRTShaderVignette",
    "CRTShaderConvergence",
    "CRTShaderAfterglow",
    "CRTShaderAfterglowColour",
    "CRTShaderPALEmulation",
    NULL
};


/** \brief  Video chip of a panel
 *
 * \param[in]   panel   panel from crt_shader_panel_create()
 *
 * \return  chip prefix
 */
static const char *panel_chip(GtkWidget *panel)
{
    return g_object_get_data(G_OBJECT(panel), "Chip");
}


/** \brief  Set the panel's "GPU CRT shader on" check button from the render filter
 *
 * \param[in]   panel   panel
 */
static void sync_enable_check(GtkWidget *panel)
{
    GtkWidget *check = g_object_get_data(G_OBJECT(panel), "EnableCheck");
    int filter = VIDEO_FILTER_NONE;

    if (resources_get_int_sprintf("%sFilter", &filter, panel_chip(panel)) < 0) {
        filter = VIDEO_FILTER_NONE;
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check), filter == VIDEO_FILTER_GPU);
}


/** \brief  (Re)create the controls of a panel
 *
 * \param[in]   panel   panel
 */
static void build_controls(GtkWidget *panel)
{
    GtkWidget *box = g_object_get_data(G_OBJECT(panel), "ControlsBox");
    GList *children = gtk_container_get_children(GTK_CONTAINER(box));
    GList *child;

    for (child = children; child != NULL; child = child->next) {
        gtk_widget_destroy(GTK_WIDGET(child->data));
    }
    g_list_free(children);

    gtk_box_pack_start(GTK_BOX(box), video_crt_shader_controls_create(panel_chip(panel)),
                       TRUE, TRUE, 0);
}


/** \brief  Handler for the 'toggled' event of "GPU CRT shader on"
 *
 * Switches the render filter between the GPU shader and VICE's own CRT
 * emulation.
 *
 * \param[in]   check   check button
 * \param[in]   panel   panel
 */
static void on_enable_toggled(GtkWidget *check, gpointer panel)
{
    const char *chip = panel_chip(GTK_WIDGET(panel));
    int filter = VIDEO_FILTER_NONE;
    int wanted = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check))
                 ? VIDEO_FILTER_GPU : VIDEO_FILTER_CRT;

    resources_get_int_sprintf("%sFilter", &filter, chip);
    if (filter != wanted) {
        resources_set_int_sprintf("%sFilter", wanted, chip);
    }
}


/** \brief  Handler for the 'clicked' event of "Reset to defaults"
 *
 * \param[in]   button  button
 * \param[in]   panel   panel
 */
static void on_reset_clicked(GtkWidget *button, gpointer panel)
{
    const char *chip = panel_chip(GTK_WIDGET(panel));
    char name[64];
    int value;
    int i;

    for (i = 0; shader_resources[i] != NULL; i++) {
        snprintf(name, sizeof name, "%s%s", chip, shader_resources[i]);
        if (resources_get_default_value(name, &value) == 0) {
            resources_set_int(name, value);
        }
    }
    /* the controls read their resources when created */
    build_controls(GTK_WIDGET(panel));
}


/** \brief  Handler for the 'map' event of a panel
 *
 * The render filter may have been changed elsewhere meanwhile.
 *
 * \param[in]   panel   panel
 * \param[in]   data    unused
 */
static void on_panel_map(GtkWidget *panel, gpointer data)
{
    sync_enable_check(panel);
}


/** \brief  Create the GPU CRT shader panel for one video chip
 *
 * "GPU CRT shader on", "Reset to defaults" and all the shader settings.
 *
 * \param[in]   chip    video chip prefix
 *
 * \return  GtkBox
 */
GtkWidget *crt_shader_panel_create(const char *chip)
{
    GtkWidget *panel;
    GtkWidget *top;
    GtkWidget *check;
    GtkWidget *reset;
    GtkWidget *box;

    panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    g_object_set_data_full(G_OBJECT(panel), "Chip", g_strdup(chip), g_free);

    /* on/off and reset */
    top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    check = gtk_check_button_new_with_label("GPU CRT shader on");
    gtk_widget_set_tooltip_text(check,
            "Render filter: GPU CRT shader when ticked, VICE's own CRT emulation when not.");
    g_object_set_data(G_OBJECT(panel), "EnableCheck", check);
    sync_enable_check(panel);
    g_signal_connect(check, "toggled", G_CALLBACK(on_enable_toggled), panel);
    gtk_box_pack_start(GTK_BOX(top), check, FALSE, FALSE, 0);
    reset = gtk_button_new_with_label("Reset to defaults");
    gtk_widget_set_tooltip_text(reset, "Set all the shader settings below back to their defaults.");
    g_signal_connect(reset, "clicked", G_CALLBACK(on_reset_clicked), panel);
    gtk_box_pack_end(GTK_BOX(top), reset, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(panel), top, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(panel), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),
                       FALSE, FALSE, 0);

    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_object_set_data(G_OBJECT(panel), "ControlsBox", box);
    gtk_box_pack_start(GTK_BOX(panel), box, TRUE, TRUE, 0);
    build_controls(panel);

    g_signal_connect(panel, "map", G_CALLBACK(on_panel_map), NULL);
    gtk_widget_show_all(panel);
    return panel;
}


/** \brief  Video chip of the emulator window that is active now
 *
 * \return  chip prefix ("VDC" for the C128's secondary window)
 */
static const char *active_chip(void)
{
    if (machine_class == VICE_MACHINE_C128 && ui_get_main_window_index() == SECONDARY_WINDOW) {
        return "VDC";
    }
    return uivideo_chip_name();
}


/** \brief  Handler for the 'focus-in-event' of the window
 *
 * The render filter may have been changed in the settings dialog meanwhile.
 *
 * \return  FALSE (let other handlers run)
 */
static gboolean on_focus_in(GtkWidget *window, GdkEvent *event, gpointer panel)
{
    sync_enable_check(GTK_WIDGET(panel));
    return FALSE;
}


/** \brief  Handler for the 'destroy' event of the window */
static void on_destroy(GtkWidget *window, gpointer data)
{
    shader_window = NULL;
}


/** \brief  Show the GPU CRT shader window, or bring it to the front
 *
 * Controls the video chip of the emulator window that is active now.
 */
void crt_shader_window_show(void)
{
    GtkWidget *vbox;
    GtkWidget *panel;
    GtkWidget *note;
    GtkWindow *parent;
    const char *chip;
    char title[64];

    if (shader_window != NULL) {
        gtk_window_present(GTK_WINDOW(shader_window));
        return;
    }

    chip = active_chip();
    parent = ui_get_active_window();

    shader_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    snprintf(title, sizeof title, "GPU CRT shader (%s)", chip);
    gtk_window_set_title(GTK_WINDOW(shader_window), title);
    if (parent != NULL) {
        gtk_window_set_transient_for(GTK_WINDOW(shader_window), parent);
        gtk_window_set_destroy_with_parent(GTK_WINDOW(shader_window), TRUE);
    }
    g_signal_connect(shader_window, "destroy", G_CALLBACK(on_destroy), NULL);

    vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 12);
    gtk_container_add(GTK_CONTAINER(shader_window), vbox);

    panel = crt_shader_panel_create(chip);
    gtk_box_pack_start(GTK_BOX(vbox), panel, TRUE, TRUE, 0);
    g_signal_connect(shader_window, "focus-in-event", G_CALLBACK(on_focus_in), panel);

    note = gtk_label_new("Changes show at once. Keep them with Settings \u2192 Save settings.");
    gtk_widget_set_halign(note, GTK_ALIGN_START);
    gtk_widget_set_sensitive(note, FALSE);
    gtk_box_pack_start(GTK_BOX(vbox), note, FALSE, FALSE, 0);

    gtk_widget_show_all(shader_window);
}
