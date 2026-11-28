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
 * $VICERES CrtcCRTShaderCurved     xpet xcbm2
 * $VICERES TEDCRTShaderCurved      xplus4
 * $VICERES VDCCRTShaderCurved      x128
 * $VICERES VICCRTShaderCurved      xvic
 * $VICERES VICIICRTShaderCurved    x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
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
 * $VICERES CrtcCRTShaderBeamWidth  xpet xcbm2
 * $VICERES TEDCRTShaderBeamWidth   xplus4
 * $VICERES VDCCRTShaderBeamWidth   x128
 * $VICERES VICCRTShaderBeamWidth   xvic
 * $VICERES VICIICRTShaderBeamWidth x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderBeamGrow   xpet xcbm2
 * $VICERES TEDCRTShaderBeamGrow    xplus4
 * $VICERES VDCCRTShaderBeamGrow    x128
 * $VICERES VICCRTShaderBeamGrow    xvic
 * $VICERES VICIICRTShaderBeamGrow  x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderMaskType    xpet xcbm2
 * $VICERES TEDCRTShaderMaskType     xplus4
 * $VICERES VDCCRTShaderMaskType     x128
 * $VICERES VICCRTShaderMaskType     xvic
 * $VICERES VICIICRTShaderMaskType   x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderMask        xpet xcbm2
 * $VICERES TEDCRTShaderMask         xplus4
 * $VICERES VDCCRTShaderMask         x128
 * $VICERES VICCRTShaderMask         xvic
 * $VICERES VICIICRTShaderMask       x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderMaskSize    xpet xcbm2
 * $VICERES TEDCRTShaderMaskSize     xplus4
 * $VICERES VDCCRTShaderMaskSize     x128
 * $VICERES VICCRTShaderMaskSize     xvic
 * $VICERES VICIICRTShaderMaskSize   x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderBloom       xpet xcbm2
 * $VICERES TEDCRTShaderBloom        xplus4
 * $VICERES VDCCRTShaderBloom        x128
 * $VICERES VICCRTShaderBloom        xvic
 * $VICERES VICIICRTShaderBloom      x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderHalation    xpet xcbm2
 * $VICERES TEDCRTShaderHalation     xplus4
 * $VICERES VDCCRTShaderHalation     x128
 * $VICERES VICCRTShaderHalation     xvic
 * $VICERES VICIICRTShaderHalation   x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderVignette    xpet xcbm2
 * $VICERES TEDCRTShaderVignette     xplus4
 * $VICERES VDCCRTShaderVignette     x128
 * $VICERES VICCRTShaderVignette     xvic
 * $VICERES VICIICRTShaderVignette   x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderAfterglow  xpet xcbm2
 * $VICERES TEDCRTShaderAfterglow   xplus4
 * $VICERES VDCCRTShaderAfterglow   x128
 * $VICERES VICCRTShaderAfterglow   xvic
 * $VICERES VICIICRTShaderAfterglow x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderConvergence      xpet xcbm2
 * $VICERES TEDCRTShaderConvergence       xplus4
 * $VICERES VDCCRTShaderConvergence       x128
 * $VICERES VICCRTShaderConvergence       xvic
 * $VICERES VICIICRTShaderConvergence     x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
 * $VICERES CrtcCRTShaderAfterglowColour  xpet xcbm2
 * $VICERES TEDCRTShaderAfterglowColour   xplus4
 * $VICERES VDCCRTShaderAfterglowColour   x128
 * $VICERES VICCRTShaderAfterglowColour   xvic
 * $VICERES VICIICRTShaderAfterglowColour x64 x64sc xscpu64 xdtv64 x128 xcbm5x0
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


/** \brief  Where the next GPU CRT shader control goes */
typedef struct shader_layout_s {
    GtkWidget *grid;    /**< grid to add to */
    int        row;     /**< next free row */
    gboolean   compact; /**< label and control on one row (own window), else
                             the control below its label (settings page) */
} shader_layout_t;


/** \brief  Add a label and a control for one GPU CRT shader setting
 *
 * \param[in,out]   lay     layout
 * \param[in]       text    label text
 * \param[in]       tip     tooltip
 * \param[in]       control the control
 */
static void add_shader_row(shader_layout_t *lay, const char *text, const char *tip,
                           GtkWidget *control)
{
    GtkWidget *label = gtk_label_new(text);

    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_widget_set_tooltip_text(label, tip);
    gtk_widget_set_tooltip_text(control, tip);
    /* greyed out together with the control, see set_row_sensitive() */
    g_object_set_data(G_OBJECT(control), "RowLabel", label);

    if (lay->compact) {
        gtk_grid_attach(GTK_GRID(lay->grid), label, 0, lay->row, 1, 1);
        gtk_grid_attach(GTK_GRID(lay->grid), control, 1, lay->row, 1, 1);
        lay->row++;
    } else {
        gtk_widget_set_margin_start(label, 16);
        gtk_widget_set_margin_start(control, 16);
        gtk_grid_attach(GTK_GRID(lay->grid), label, 0, lay->row, 1, 1);
        gtk_grid_attach(GTK_GRID(lay->grid), control, 0, lay->row + 1, 1, 1);
        lay->row += 2;
    }
}


/** \brief  Grey out or enable a control and its label
 *
 * \param[in]   control     control added with add_shader_row()
 * \param[in]   sensitive   enable
 */
static void set_row_sensitive(GtkWidget *control, gboolean sensitive)
{
    GtkWidget *label = g_object_get_data(G_OBJECT(control), "RowLabel");

    gtk_widget_set_sensitive(control, sensitive);
    if (label != NULL) {
        gtk_widget_set_sensitive(label, sensitive);
    }
}


/** \brief  Add a labelled slider for one GPU CRT shader resource
 *
 * \param[in,out]   lay     layout
 * \param[in]       text    label text
 * \param[in]       tip     tooltip
 * \param[in]       fmt     resource name format, "%s" is the chip
 * \param[in]       chip    video chip prefix
 *
 * \return  the slider
 */
static GtkWidget *add_shader_slider(shader_layout_t *lay, const char *text,
                                    const char *tip, const char *fmt, const char *chip)
{
    GtkWidget *scale;

    scale = vice_gtk3_resource_scale_int_new_sprintf(fmt, GTK_ORIENTATION_HORIZONTAL,
                                                     0, 100, 5, chip);
    gtk_widget_set_hexpand(scale, TRUE);
    if (lay->compact) {
        gtk_widget_set_size_request(scale, 280, -1);
    }
    add_shader_row(lay, text, tip, scale);
    return scale;
}


/** \brief  Phosphor mask types */
static const vice_gtk3_combo_entry_int_t mask_types[] = {
    { "Off",                       0 },
    { "Aperture grille (stripes)", 1 },
    { "Slot mask",                 2 },
    { "Dot mask",                  3 },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};


/** \brief  Phosphor mask sizes */
static const vice_gtk3_combo_entry_int_t mask_sizes[] = {
    { "Auto",     0 },
    { "2 pixels", 2 },
    { "3 pixels", 3 },
    { "4 pixels", 4 },
    { "6 pixels", 6 },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};


/** \brief  Add a labelled combo box for one GPU CRT shader resource
 *
 * \param[in,out]   lay     layout
 * \param[in]       text    label text
 * \param[in]       tip     tooltip
 * \param[in]       fmt     resource name format, "%s" is the chip
 * \param[in]       entries combo box entries
 * \param[in]       chip    video chip prefix
 *
 * \return  the combo box
 */
static GtkWidget *add_shader_combo(shader_layout_t *lay, const char *text,
                                   const char *tip, const char *fmt,
                                   const vice_gtk3_combo_entry_int_t *entries,
                                   const char *chip)
{
    GtkWidget *combo;

    combo = vice_gtk3_resource_combo_int_new_sprintf(fmt, entries, chip);
    gtk_widget_set_halign(combo, GTK_ALIGN_START);
    add_shader_row(lay, text, tip, combo);
    return combo;
}


/** \brief  Handler for the 'changed' event of the phosphor mask type combo box
 *
 * \param[in]   combo       combo box
 * \param[in]   controls    GPtrArray of the other mask controls
 */
static void on_mask_type_changed(GtkWidget *combo, gpointer controls)
{
    GPtrArray *array = controls;
    gboolean on = gtk_combo_box_get_active(GTK_COMBO_BOX(combo)) > 0;
    guint i;

    for (i = 0; i < array->len; i++) {
        set_row_sensitive(g_ptr_array_index(array, i), on);
    }
}


/** \brief  Handler for the 'toggled' event of the "Curved screen" check button
 *
 * The curvature strength only matters while the screen is curved.
 *
 * \param[in]   check   check button
 * \param[in]   scale   curvature slider
 */
static void on_curved_toggled(GtkWidget *check, gpointer scale)
{
    set_row_sensitive(GTK_WIDGET(scale),
                      gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check)));
}


/** \brief  Add all GPU CRT shader controls
 *
 * Used by the settings page and by the shader controls window, so both have
 * the same set.
 *
 * \param[in,out]   lay     layout
 * \param[in]       chip    video chip prefix
 */
static void add_shader_controls(shader_layout_t *lay, const char *chip)
{
    GtkWidget *curved;
    GtkWidget *curvature;
    GtkWidget *mask_type;
    GPtrArray *mask_controls;

    curved = vice_gtk3_resource_check_button_new_sprintf("%sCRTShaderCurved",
                                                         "Curved screen",
                                                         chip);
    gtk_widget_set_tooltip_text(curved,
            "Bulge the picture like a CRT tube. Untick for a flat screen; "
            "the curvature strength below is kept for when you turn it back on.");
    if (lay->compact) {
        gtk_grid_attach(GTK_GRID(lay->grid), curved, 0, lay->row, 2, 1);
    } else {
        gtk_widget_set_margin_start(curved, 16);
        gtk_grid_attach(GTK_GRID(lay->grid), curved, 0, lay->row, 1, 1);
    }
    lay->row++;

    curvature = add_shader_slider(lay, "Screen curvature (%)",
                                  "How much the picture bulges like a CRT tube. 0 = flat.",
                                  "%sCRTShaderCurvature", chip);
    g_signal_connect(curved, "toggled", G_CALLBACK(on_curved_toggled), curvature);
    on_curved_toggled(curved, curvature);

    add_shader_slider(lay, "Rounded corners (%)",
                      "Size of the rounded picture corners. 0 = square.",
                      "%sCRTShaderCorner", chip);
    add_shader_slider(lay, "Scanlines (%)",
                      "Darkness of the gaps between the lines. The lines are drawn as beams: "
                      "bright lines are wider than dark ones. 0 = no scanlines.",
                      "%sCRTShaderScanlines", chip);
    add_shader_slider(lay, "Line thickness (%)",
                      "Height of the scanline beam. Low = thin sharp lines with wide dark gaps "
                      "(like a sharp monitor), high = thick soft lines (like a TV).",
                      "%sCRTShaderBeamWidth", chip);
    add_shader_slider(lay, "Bright line widening (%)",
                      "How much brighter lines grow taller than dark ones, so bright areas "
                      "close the gaps like on a real tube. 0 = all lines the same height.",
                      "%sCRTShaderBeamGrow", chip);

    mask_type = add_shader_combo(lay, "Phosphor mask",
            "The pattern of red, green and blue phosphors on the tube, drawn in screen "
            "pixels. Aperture grille = stripes (Trinitron), slot mask = stripes with "
            "breaks (most TVs, Commodore 1084), dot mask = staggered dots.",
            "%sCRTShaderMaskType", mask_types, chip);

    /* mask settings, greyed while the mask is off */
    mask_controls = g_ptr_array_new();
    g_ptr_array_add(mask_controls, add_shader_combo(lay, "Mask size",
            "Screen pixels per red-green-blue group. Auto picks 2 below 1100 pixels "
            "picture height, 3 below 1800 and 4 above (4K). The size of 6 suits screens "
            "whose own subpixels clash with thin stripes (QD-OLED).",
            "%sCRTShaderMaskSize", mask_sizes, chip));
    g_ptr_array_add(mask_controls, add_shader_slider(lay, "Mask strength (%)",
            "How dark the gaps between the phosphors are. The picture is brightened to "
            "keep the same average brightness.",
            "%sCRTShaderMask", chip));
    g_ptr_array_add(mask_controls, add_shader_slider(lay, "Bloom (%)",
            "Bright colours need more light than a masked pixel can give. Bloom spreads "
            "that light over the gaps, so highlights stay bright and the mask fades in "
            "them, as on a real tube. 0 = the mask darkens highlights.",
            "%sCRTShaderBloom", chip));
    g_object_set_data_full(G_OBJECT(mask_type), "MaskControls", mask_controls,
                           (GDestroyNotify)g_ptr_array_unref);
    g_signal_connect(mask_type, "changed", G_CALLBACK(on_mask_type_changed), mask_controls);
    on_mask_type_changed(mask_type, mask_controls);

    add_shader_slider(lay, "Halation (%)",
            "A wide soft glow around bright areas, from light scattered in the thick "
            "tube glass. It also softens the scanlines and the mask: above about 30 % "
            "they start to wash out. 0 = none.",
            "%sCRTShaderHalation", chip);
    add_shader_slider(lay, "Vignette (%)",
            "Darker edges and corners, like the brightness falloff of a tube. 0 = none.",
            "%sCRTShaderVignette", chip);
    add_shader_slider(lay, "Convergence error (%)",
            "The red and blue beams land a little beside the green one, more towards "
            "the edges, giving thin colour fringes on sharp edges. 100 = one C64 pixel "
            "at the corners. 0 = perfect convergence.",
            "%sCRTShaderConvergence", chip);
    add_shader_slider(lay, "Phosphor afterglow (ms)",
            "How long the phosphor keeps glowing after a frame, so moving "
            "objects leave a short fading trail. 0 = none, 10-30 = typical TV.",
            "%sCRTShaderAfterglow", chip);
    add_shader_slider(lay, "Afterglow colour (%)",
            "Real phosphors fade at different speeds: blue first, red last, so moving "
            "bright objects leave a warm trail. 100 = green and blue fade in 65 % and "
            "30 % of the time. 0 = all colours fade alike.",
            "%sCRTShaderAfterglowColour", chip);
}


/** \brief  Create the GPU CRT shader controls, one row per setting
 *
 * For the shader controls window.
 *
 * \param[in]   chip    video chip prefix
 *
 * \return  GtkGrid
 */
GtkWidget *video_crt_shader_controls_create(const char *chip)
{
    shader_layout_t lay;

    lay.grid = gtk_grid_new();
    lay.row = 0;
    lay.compact = TRUE;
    gtk_grid_set_row_spacing(GTK_GRID(lay.grid), 4);
    gtk_grid_set_column_spacing(GTK_GRID(lay.grid), 16);
    add_shader_controls(&lay, chip);
    gtk_widget_show_all(lay.grid);
    return lay.grid;
}


/** \brief  Show the GPU CRT shader sliders only while that filter is chosen
 *
 * \param[in]   shader_grid grid holding the shader title and sliders
 * \param[in]   chip        video chip prefix
 */
static void update_shader_visibility(GtkWidget *shader_grid, const char *chip)
{
    int filter = VIDEO_FILTER_NONE;

    if (resources_get_int_sprintf("%sFilter", &filter, chip) < 0) {
        filter = VIDEO_FILTER_NONE;
    }
    gtk_widget_set_visible(shader_grid, filter == VIDEO_FILTER_GPU);
}


/** \brief  Handler for the 'toggled' event of the render filter radio buttons
 *
 * Connected after the radio group's own handler, so the resource is set.
 *
 * \param[in]   button      radio button
 * \param[in]   shader_grid grid holding the shader title and sliders
 */
static void on_filter_toggled(GtkWidget *button, gpointer shader_grid)
{
    const char *chip;

    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button))) {
        return;
    }
    chip = g_object_get_data(G_OBJECT(shader_grid), "Chip");
    if (chip != NULL) {
        update_shader_visibility(GTK_WIDGET(shader_grid), chip);
    }
}


/** \brief  Connect on_filter_toggled() to one radio button of the group
 *
 * \param[in]   child       child widget of the radio group
 * \param[in]   shader_grid grid holding the shader title and sliders
 */
static void connect_filter_toggled(GtkWidget *child, gpointer shader_grid)
{
    if (GTK_IS_RADIO_BUTTON(child)) {
        g_signal_connect(child, "toggled", G_CALLBACK(on_filter_toggled), shader_grid);
    }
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
    GtkWidget *shader_grid;
    GtkWidget *label;
    GtkWidget *render;
    shader_layout_t lay;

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

    /* shader title and sliders, shown only while the GPU filter is chosen */
    shader_grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(shader_grid), 8);
    g_object_set_data_full(G_OBJECT(shader_grid), "Chip", g_strdup(chip), g_free);
    gtk_grid_attach(GTK_GRID(grid), shader_grid, 0, 2, 1, 1);

    label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label), "<b>GPU CRT shader</b>");
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_widget_set_margin_top(label, 8);
    gtk_grid_attach(GTK_GRID(shader_grid), label, 0, 0, 1, 1);

    lay.grid = shader_grid;
    lay.row = 1;
    lay.compact = FALSE;
    add_shader_controls(&lay, chip);

    gtk_container_foreach(GTK_CONTAINER(render), connect_filter_toggled, shader_grid);

    gtk_widget_show_all(grid);
    /* keep a later show_all of the settings page from showing hidden sliders */
    gtk_widget_set_no_show_all(shader_grid, TRUE);
    update_shader_visibility(shader_grid, chip);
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
