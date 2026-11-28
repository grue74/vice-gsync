/** \file   crtshaderwindow.c
 * \brief   GTK3 window with the GPU CRT shader settings, for live tuning
 *
 * A small window that stays open next to the emulator window: every change
 * shows at once while the emulation keeps running. It holds the same
 * controls as the GPU CRT shader part of Settings -> Video.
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

/** \brief  Video chip the open window controls */
static char shader_chip[16];

/** \brief  Box holding the controls grid (rebuilt after a reset) */
static GtkWidget *controls_box = NULL;

/** \brief  "GPU CRT shader on" check button */
static GtkWidget *enable_check = NULL;


/** \brief  Shader resources reset by "Reset to defaults", without the chip */
static const char * const shader_resources[] = {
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
    NULL
};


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


/** \brief  Set the "GPU CRT shader on" check button from the render filter */
static void sync_enable_check(void)
{
    int filter = VIDEO_FILTER_NONE;

    if (enable_check == NULL) {
        return;
    }
    if (resources_get_int_sprintf("%sFilter", &filter, shader_chip) < 0) {
        filter = VIDEO_FILTER_NONE;
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(enable_check), filter == VIDEO_FILTER_GPU);
}


/** \brief  (Re)create the controls in the controls box */
static void build_controls(void)
{
    GList *children = gtk_container_get_children(GTK_CONTAINER(controls_box));
    GList *child;

    for (child = children; child != NULL; child = child->next) {
        gtk_widget_destroy(GTK_WIDGET(child->data));
    }
    g_list_free(children);

    gtk_box_pack_start(GTK_BOX(controls_box), video_crt_shader_controls_create(shader_chip),
                       TRUE, TRUE, 0);
}


/** \brief  Handler for the 'toggled' event of "GPU CRT shader on"
 *
 * Switches the render filter between the GPU shader and VICE's own CRT
 * emulation.
 *
 * \param[in]   check   check button
 * \param[in]   data    unused
 */
static void on_enable_toggled(GtkWidget *check, gpointer data)
{
    int filter = VIDEO_FILTER_NONE;
    int wanted = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check))
                 ? VIDEO_FILTER_GPU : VIDEO_FILTER_CRT;

    resources_get_int_sprintf("%sFilter", &filter, shader_chip);
    if (filter != wanted) {
        resources_set_int_sprintf("%sFilter", wanted, shader_chip);
    }
}


/** \brief  Handler for the 'clicked' event of "Reset to defaults"
 *
 * \param[in]   button  button
 * \param[in]   data    unused
 */
static void on_reset_clicked(GtkWidget *button, gpointer data)
{
    char name[64];
    int value;
    int i;

    for (i = 0; shader_resources[i] != NULL; i++) {
        snprintf(name, sizeof name, "%s%s", shader_chip, shader_resources[i]);
        if (resources_get_default_value(name, &value) == 0) {
            resources_set_int(name, value);
        }
    }
    /* the controls read their resources when created */
    build_controls();
}


/** \brief  Handler for the 'focus-in-event' of the window
 *
 * The render filter may have been changed in the settings dialog meanwhile.
 *
 * \return  FALSE (let other handlers run)
 */
static gboolean on_focus_in(GtkWidget *window, GdkEvent *event, gpointer data)
{
    sync_enable_check();
    return FALSE;
}


/** \brief  Handler for the 'destroy' event of the window */
static void on_destroy(GtkWidget *window, gpointer data)
{
    shader_window = NULL;
    controls_box = NULL;
    enable_check = NULL;
}


/** \brief  Show the GPU CRT shader window, or bring it to the front
 *
 * Controls the video chip of the emulator window that is active now.
 */
void crt_shader_window_show(void)
{
    GtkWidget *vbox;
    GtkWidget *top;
    GtkWidget *reset;
    GtkWidget *note;
    GtkWindow *parent;
    char title[64];

    if (shader_window != NULL) {
        gtk_window_present(GTK_WINDOW(shader_window));
        return;
    }

    snprintf(shader_chip, sizeof shader_chip, "%s", active_chip());
    parent = ui_get_active_window();

    shader_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    snprintf(title, sizeof title, "GPU CRT shader (%s)", shader_chip);
    gtk_window_set_title(GTK_WINDOW(shader_window), title);
    if (parent != NULL) {
        gtk_window_set_transient_for(GTK_WINDOW(shader_window), parent);
        gtk_window_set_destroy_with_parent(GTK_WINDOW(shader_window), TRUE);
    }
    g_signal_connect(shader_window, "destroy", G_CALLBACK(on_destroy), NULL);
    g_signal_connect(shader_window, "focus-in-event", G_CALLBACK(on_focus_in), NULL);

    vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 12);
    gtk_container_add(GTK_CONTAINER(shader_window), vbox);

    /* on/off and reset */
    top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    enable_check = gtk_check_button_new_with_label("GPU CRT shader on");
    gtk_widget_set_tooltip_text(enable_check,
            "Render filter: GPU CRT shader when ticked, VICE's own CRT emulation when not.");
    sync_enable_check();
    g_signal_connect(enable_check, "toggled", G_CALLBACK(on_enable_toggled), NULL);
    gtk_box_pack_start(GTK_BOX(top), enable_check, FALSE, FALSE, 0);
    reset = gtk_button_new_with_label("Reset to defaults");
    gtk_widget_set_tooltip_text(reset, "Set all the shader settings below back to their defaults.");
    g_signal_connect(reset, "clicked", G_CALLBACK(on_reset_clicked), NULL);
    gtk_box_pack_end(GTK_BOX(top), reset, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), top, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),
                       FALSE, FALSE, 0);

    controls_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(vbox), controls_box, TRUE, TRUE, 0);
    build_controls();

    note = gtk_label_new("Changes show at once. Keep them with Settings → Save settings.");
    gtk_widget_set_halign(note, GTK_ALIGN_START);
    gtk_widget_set_sensitive(note, FALSE);
    gtk_box_pack_start(GTK_BOX(vbox), note, FALSE, FALSE, 0);

    gtk_widget_show_all(shader_window);
}
