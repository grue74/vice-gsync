/** \file   videorenderfilterwidget.c
 * \brief   GTK3 widget to select renderer filter
 *
 * \author  Bas Wassink <b.wassink@ziggo.nl>
 */

/*
 * $VICERES CrtcFilter      xpet xcbm2
 * $VICERES TEDFilter       xplus4
 * $VICERES VDCFilter       x128
 * $VICERES VICFilter       xvic
 * $VICERES VICIIFilter     x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderCurvature  xpet xcbm2
 * $VICERES TEDCRTShaderCurvature   xplus4
 * $VICERES VDCCRTShaderCurvature   x128
 * $VICERES VICCRTShaderCurvature   xvic
 * $VICERES VICIICRTShaderCurvature x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderCorner     xpet xcbm2
 * $VICERES TEDCRTShaderCorner      xplus4
 * $VICERES VDCCRTShaderCorner      x128
 * $VICERES VICCRTShaderCorner      xvic
 * $VICERES VICIICRTShaderCorner    x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderScanlines  xpet xcbm2
 * $VICERES TEDCRTShaderScanlines   xplus4
 * $VICERES VDCCRTShaderScanlines   x128
 * $VICERES VICCRTShaderScanlines   xvic
 * $VICERES VICIICRTShaderScanlines x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderAfterglow  xpet xcbm2
 * $VICERES TEDCRTShaderAfterglow   xplus4
 * $VICERES VDCCRTShaderAfterglow   x128
 * $VICERES VICCRTShaderAfterglow   xvic
 * $VICERES VICIICRTShaderAfterglow x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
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

#include "debug_gtk3.h"
#include "resources.h"
#include "vice_gtk3.h"
#include "video.h"

#include "videorenderfilterwidget.h"



/** \brief  List of radio buttons
 */
static const vice_gtk3_radiogroup_entry_t filters[] = {
    { "Unfiltered",     VIDEO_FILTER_NONE },
    { "CRT emulation",  VIDEO_FILTER_CRT },
    { "Scale2x",        VIDEO_FILTER_SCALE2X },
    { "GPU CRT shader", VIDEO_FILTER_GPU },
    { NULL,             -1 }
};


/** \brief  Add a labelled slider for one GPU CRT shader resource
 *
 * \param[in]   grid    grid to add to
 * \param[in]   row     grid row for the label (the slider goes below it)
 * \param[in]   text    label text
 * \param[in]   tip     tooltip
 * \param[in]   fmt     resource name format, "%s" is the chip
 * \param[in]   chip    video chip prefix
 */
static void add_shader_slider(GtkWidget *grid, int row, const char *text,
                              const char *tip, const char *fmt, const char *chip)
{
    GtkWidget *label;
    GtkWidget *scale;

    label = gtk_label_new(text);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_widget_set_margin_start(label, 16);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);

    scale = vice_gtk3_resource_scale_int_new_sprintf(fmt, GTK_ORIENTATION_HORIZONTAL,
                                                     0, 100, 5, chip);
    gtk_widget_set_hexpand(scale, TRUE);
    gtk_widget_set_margin_start(scale, 16);
    gtk_widget_set_tooltip_text(scale, tip);
    gtk_grid_attach(GTK_GRID(grid), scale, 0, row + 1, 1, 1);
}


/** \brief  Create widget to control render filter resources
 *
 * \param[in]   chip    video chip prefix
 *
 * \return  GtkGrid
 */
GtkWidget *video_render_filter_widget_create(const char *chip)
{
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *render;

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label), "<b>Render filter</b>");
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);

    render = vice_gtk3_resource_radiogroup_new_sprintf("%sFilter",
                                                       filters,
                                                       GTK_ORIENTATION_VERTICAL,
                                                       chip);
    gtk_grid_attach(GTK_GRID(grid), render, 0, 1, 1, 1);
    gtk_widget_set_tooltip_text(render,
            "GPU CRT shader: VICE's PAL/NTSC colour emulation, with screen curvature, "
            "scanlines and phosphor afterglow drawn by the GPU (DirectX and OpenGL 3+).");

    label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label), "<b>GPU CRT shader</b>");
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_widget_set_margin_top(label, 8);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 2, 1, 1);

    add_shader_slider(grid, 3, "Screen curvature (%)",
                      "How much the picture bulges like a CRT tube. 0 = flat.",
                      "%sCRTShaderCurvature", chip);
    add_shader_slider(grid, 5, "Rounded corners (%)",
                      "Size of the rounded picture corners. 0 = square.",
                      "%sCRTShaderCorner", chip);
    add_shader_slider(grid, 7, "Scanlines (%)",
                      "Darkness of the gaps between the lines. The lines are drawn as beams: "
                      "bright lines are wider than dark ones. 0 = no scanlines.",
                      "%sCRTShaderScanlines", chip);
    add_shader_slider(grid, 9, "Phosphor afterglow (ms)",
                      "How long the phosphor keeps glowing after a frame, so moving "
                      "objects leave a short fading trail. 0 = none, 10-30 = typical TV.",
                      "%sCRTShaderAfterglow", chip);

    gtk_widget_show_all(grid);
    return grid;
}


/** \brief  Set callback function to trigger on radio button toggles
 *
 * \param[in,out]   widget      render filter widget
 * \param[in]       callback    function accepting the radio button and its value
 */
void video_render_filter_widget_add_callback(GtkWidget *widget,
                                             void (*callback)(GtkWidget *, int))
{
    GtkWidget *group;

    group = gtk_grid_get_child_at(GTK_GRID(widget), 0, 1);
    vice_gtk3_resource_radiogroup_add_callback(group, callback);
}
