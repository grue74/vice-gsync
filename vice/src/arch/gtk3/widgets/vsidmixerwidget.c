/** \file   vsidmixerwidget.c
 * \brief   GTK3 mixer widget for VSID
 *
 * Needs some way of switching between SID model to display the proper values.
 *
 * \author  Bas Wassink <b.wassink@ziggo.nl>
 */

/*
 * $VICERES SidResidPassband        vsid
 * $VICERES SidResidGain            vsid
 * $VICERES SidResidFilterBias      vsid
 * $VICERES SidResid8580Passband    vsid
 * $VICERES SidResid8580Gain        vsid
 * $VICERES SidResid8580FilterBias  vsid
 * $VICERES SidResid6581FilterCurve vsid
 * $VICERES SidResid6581FilterRange vsid
 * $VICERES SidResid8580FilterCurve vsid
 * $VICERES SidResidCombinedWaveformStrength vsid
 * $VICERES SidResidFilterC1        vsid
 * $VICERES SidResidFilterC2        vsid
 * $VICERES SidResid6581OldCaps     vsid
 * $VICERES SidResid6581DacRatio    vsid
 * $VICERES SidResid6581Snake       vsid
 * $VICERES SidResidResonanceStrength vsid
 * $VICERES SidResid6581OpampGain   vsid
 * $VICERES SidResid6581ResonanceQ  vsid
 * $VICERES SidResid6581WaveOffset  vsid
 * $VICERES SidResid6581VoiceRange  vsid
 * $VICERES SidResid6581SummerSpread  vsid
 * $VICERES SidResid6581MixerSpread   vsid
 * $VICERES SidFilters              vsid
 * $VICERES SidEngine               vsid
 * $VICERES SidModel                vsid
 * $VICERES SidStereo               vsid
 * $VICERES SidPanning              vsid
 * $VICERES SidPan                  vsid
 * $VICERES Sid2Pan                 vsid
 * $VICERES Sid2AddressStart        vsid
 * $VICERES Sid2Model               vsid
 * $VICERES Sid2Profile             vsid
 * $VICERES Sid2ProfileData         vsid
 *  (and up to Sid10...)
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
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <gtk/gtk.h>

#include "vice_gtk3.h"
#include "archdep.h"
#include "debug.h"
#include "util.h"
#include "machine.h"
#include "lib.h"
#include "log.h"
#include "resources.h"
#include "sid.h"
#include "mainlock.h"

#include "sound.h"

#include "sidfilterpresets.h"
#include "sidenginemodelwidget.h"
#include "sidcurvewidget.h"
#include "vsidmixerwidget.h"


#if defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)

/*
 * SID panel of the VSID main window: engine and model, filter on/off, Export,
 * and a table of the SIDs (SID #1 and the extra ones: address, model, chip
 * profile, pan), the number of extra SIDs and stereo panning. Rebuilt when the
 * SID setup changes (a tune with several SIDs sets its own). Below the table:
 * Import profile... / Export profile... (reSIDfp).
 *
 * SID #1's "Edit..." opens a separate window with all filter sliders of the
 * current engine and model (SID #1's, and those of every extra SID set to
 * "Same as SID #1"), and (reSIDfp) the filter capacitors C1/C2 with their
 * presets. That window is rebuilt when the engine or the model changes.
 */

/** \brief  CSS for the scales: less vertical space, fixed width value */
#define SLIDER_CSS \
    "scale {\n" \
    "  margin-top:    -2px;\n" \
    "  margin-bottom: -2px;\n" \
    "}\n" \
    "scale value {\n" \
    "  min-width: 5em;\n" \
    "}"

/** \brief  CSS for the labels: less vertical space */
#define LABEL_CSS \
   "label {\n" \
   "  margin-top:    -2px;\n" \
   "  margin-bottom: -2px;\n" \
   "}"

/** \brief  Most sliders on the panel at once */
#define MAX_SCALES  16

/** \brief  CSS provider for a label */
static GtkCssProvider *label_css_provider;
/** \brief  CSS provider for a scale  */
static GtkCssProvider *scale_css_provider;

/** \brief  The slider panel (a GtkGrid) in the filter settings window */
static GtkWidget *main_grid;

/** \brief  Sliders on the panel now, for "Reset to defaults" */
static GtkWidget *scale_widgets[MAX_SCALES];
static int scale_count = 0;

#ifdef HAVE_RESIDFP
/** \brief  C1 and C2 sliders, for the presets */
static GtkWidget *cap_scales[2];
#endif

/** \brief  Engine and model the panel was built for */
static int shown_engine = -1;
static int shown_model = -1;

/** \brief  A rebuild is queued */
static guint rebuild_source = 0;

static void rebuild(void);

/** \brief  Information on a slider */
typedef struct mixer_scale_s {
    const char *label;          /**< label in front of the scale */
    const char *resource_name;  /**< resource name */
    const char *display_format; /**< format string for the value */
    gint        resource_low;   /**< resource value lower bound */
    gint        resource_high;  /**< resource value upper bound */
    gdouble     display_low;    /**< displayed value lower bound */
    gdouble     display_high;   /**< displayed value upper bound */
    gdouble     display_step;   /**< stepping for the scale */
    const char *tooltip;        /**< tooltip, or NULL */
} mixer_scale_t;

#ifdef HAVE_RESID
static const mixer_scale_t scales_6581[] = {
    { "Passband", "SidResidPassband", "%3.0f%%",
      RESID_6581_PASSBAND_MIN, RESID_6581_PASSBAND_MAX,
      RESID_6581_PASSBAND_MIN, RESID_6581_PASSBAND_MAX, 1.0, NULL },
    { "Gain", "SidResidGain", "%3.0f%%",
      RESID_6581_FILTER_GAIN_MIN, RESID_6581_FILTER_GAIN_MAX,
      RESID_6581_FILTER_GAIN_MIN, RESID_6581_FILTER_GAIN_MAX, 1.0, NULL },
    { "Filter bias", "SidResidFilterBias", "%+1.2fmV",
      RESID_6581_FILTER_BIAS_MIN, RESID_6581_FILTER_BIAS_MAX,
      (RESID_6581_FILTER_BIAS_MIN / RESID_6581_FILTER_BIAS_ONE),
      (RESID_6581_FILTER_BIAS_MAX / RESID_6581_FILTER_BIAS_ONE), 0.01, NULL },
    { NULL, NULL, NULL, 0, 0, 0, 0, 0, NULL }
};

static const mixer_scale_t scales_8580[] = {
    { "Passband", "SidResid8580Passband", "%3.0f%%",
      RESID_8580_PASSBAND_MIN, RESID_8580_PASSBAND_MAX,
      RESID_8580_PASSBAND_MIN, RESID_8580_PASSBAND_MAX, 1.0, NULL },
    { "Gain", "SidResid8580Gain", "%3.0f%%",
      RESID_8580_FILTER_GAIN_MIN, RESID_8580_FILTER_GAIN_MAX,
      RESID_8580_FILTER_GAIN_MIN, RESID_8580_FILTER_GAIN_MAX, 1.0, NULL },
    { "Filter bias", "SidResid8580FilterBias", "%+1.2fmV",
      RESID_8580_FILTER_BIAS_MIN, RESID_8580_FILTER_BIAS_MAX,
      (RESID_8580_FILTER_BIAS_MIN / RESID_8580_FILTER_BIAS_ONE),
      (RESID_8580_FILTER_BIAS_MAX / RESID_8580_FILTER_BIAS_ONE), 0.01, NULL },
    { NULL, NULL, NULL, 0, 0, 0, 0, 0, NULL }
};
#endif

#ifdef HAVE_RESIDFP
static const mixer_scale_t fp_scales_6581[] = {
    { "Filter range", "SidResid6581FilterRange", "%1.2f",
      RESIDFP_6581_FILTER_RANGE_MIN, RESIDFP_6581_FILTER_RANGE_MAX,
      RESIDFP_6581_FILTER_RANGE_MIN / RESIDFP_6581_FILTER_RANGE_ONE,
      RESIDFP_6581_FILTER_RANGE_MAX / RESIDFP_6581_FILTER_RANGE_ONE, 0.01,
      "Widens or narrows the 6581 cutoff range" },
    { "DAC kink (2R/R)", "SidResid6581DacRatio", "%1.3f",
      RESIDFP_6581_DAC_RATIO_MIN, RESIDFP_6581_DAC_RATIO_MAX,
      (double)RESIDFP_6581_DAC_RATIO_MIN / RESIDFP_6581_DAC_RATIO_ONE,
      (double)RESIDFP_6581_DAC_RATIO_MAX / RESIDFP_6581_DAC_RATIO_ONE, 0.005,
      "2R/R ratio of the 6581 cutoff DAC. 2.000 is an ideal, smooth DAC;"
      " higher values deepen the cutoff drops at FC 256, 512 and 1024"
      " (2.200 is the reSIDfp default). Applies while playing." },
    { "Snake resistor", "SidResid6581Snake", "\xc3\x97%1.2f",
      RESIDFP_6581_SNAKE_MIN, RESIDFP_6581_SNAKE_MAX,
      (double)RESIDFP_6581_SNAKE_MIN / RESIDFP_6581_SNAKE_ONE,
      (double)RESIDFP_6581_SNAKE_MAX / RESIDFP_6581_SNAKE_ONE, 0.01,
      "Width of the 6581 snake transistor (the fixed resistor beside the cutoff"
      " transistor), relative to nominal. It sets the floor of the cutoff curve:"
      " higher = lower resistance = higher minimum cutoff. The top of the curve"
      " barely moves. Applies while playing." },
    { "Op-amp gain", "SidResid6581OpampGain", "\xc3\x97%1.2f",
      RESIDFP_6581_OPAMP_GAIN_MIN, RESIDFP_6581_OPAMP_GAIN_MAX,
      (double)RESIDFP_6581_OPAMP_GAIN_MIN / RESIDFP_6581_OPAMP_GAIN_ONE,
      (double)RESIDFP_6581_OPAMP_GAIN_MAX / RESIDFP_6581_OPAMP_GAIN_ONE, 0.01,
      "Gain of the 6581's NMOS op-amps around their working point. Their low"
      " gain makes the filter lossy and limits the resonance (even at resonance"
      " 15). Higher = stronger resonance peak and a different distortion, but"
      " also a higher cutoff (about x2 at 2.00): compensate with Filter range."
      " Applied when the slider stops moving." },
    { "Resonance Q", "SidResid6581ResonanceQ", "\xc3\x97%1.2f",
      RESIDFP_6581_RESONANCE_Q_MIN, RESIDFP_6581_RESONANCE_Q_MAX,
      (double)RESIDFP_6581_RESONANCE_Q_MIN / RESIDFP_6581_RESONANCE_Q_ONE,
      (double)RESIDFP_6581_RESONANCE_Q_MAX / RESIDFP_6581_RESONANCE_Q_ONE, 0.01,
      "Scales the 6581 filter Q at every resonance value, 15 included, without"
      " moving the cutoff or raising the bandpass level. Resonance strength has"
      " no effect at resonance 15; this does. Applies while playing." },
    { "Wave offset", "SidResid6581WaveOffset", "%.0f",
      RESIDFP_6581_WAVE_OFFSET_MIN, RESIDFP_6581_WAVE_OFFSET_MAX,
      RESIDFP_6581_WAVE_OFFSET_MIN, RESIDFP_6581_WAVE_OFFSET_MAX, 1,
      "Zero level of the 6581 waveform DAC (raw DAC value, 896 default):"
      " the DC level of the voices going into the filter and mixer. Moves"
      " the filter working point, so the filter distortion changes, and"
      " sets how loud volume register writes (digis, clicks) are."
      " Applies while playing." },
    { "Voice range", "SidResid6581VoiceRange", "\xc3\x97%1.2f",
      RESIDFP_6581_VOICE_RANGE_MIN, RESIDFP_6581_VOICE_RANGE_MAX,
      (double)RESIDFP_6581_VOICE_RANGE_MIN / RESIDFP_6581_VOICE_RANGE_ONE,
      (double)RESIDFP_6581_VOICE_RANGE_MAX / RESIDFP_6581_VOICE_RANGE_ONE, 0.01,
      "Swing of the voice signals going into the 6581 filter and mixer"
      " (x1.00 = reSIDfp's 1.5 V). More drives the filter harder: earlier"
      " distortion and saturation. Applies while playing." },
    { "Summer spread", "SidResid6581SummerSpread", "%1.2f",
      RESIDFP_6581_SUMMER_SPREAD_MIN, RESIDFP_6581_SUMMER_SPREAD_MAX,
      (double)RESIDFP_6581_SUMMER_SPREAD_MIN / RESIDFP_6581_SUMMER_SPREAD_ONE,
      (double)RESIDFP_6581_SUMMER_SPREAD_MAX / RESIDFP_6581_SUMMER_SPREAD_ONE, 0.01,
      "The 6581 filter input (summer) has one transistor per input; reSIDfp"
      " treats them as one fed the average (0.00). Higher lets each conduct on"
      " its own: extra distortion that grows with how different the inputs"
      " are, so with several voices through the filter. 0.73 fits real 6581R4"
      " chips driven hard. Applies while playing." },
    { "Mixer spread", "SidResid6581MixerSpread", "%1.2f",
      RESIDFP_6581_MIXER_SPREAD_MIN, RESIDFP_6581_MIXER_SPREAD_MAX,
      (double)RESIDFP_6581_MIXER_SPREAD_MIN / RESIDFP_6581_MIXER_SPREAD_ONE,
      (double)RESIDFP_6581_MIXER_SPREAD_MAX / RESIDFP_6581_MIXER_SPREAD_ONE, 0.01,
      "The same for the 6581 output mixer: higher mixes several filter modes"
      " (LP+BP, all three) and several unfiltered voices quieter, as real"
      " chips do. Applies while playing." },
    { NULL, NULL, NULL, 0, 0, 0, 0, 0, NULL }
};

/** \brief  6581 sliders of the "Experimental" section (no chip profile uses
 *          them: the curve knots replaced the filter curve)
 */
static const mixer_scale_t fp_scales_6581_exp[] = {
    { "Filter curve", "SidResid6581FilterCurve", "%1.2f",
      RESIDFP_6581_FILTER_CURVE_MIN, RESIDFP_6581_FILTER_CURVE_MAX,
      RESIDFP_6581_FILTER_CURVE_MIN / RESIDFP_6581_FILTER_CURVE_ONE,
      RESIDFP_6581_FILTER_CURVE_MAX / RESIDFP_6581_FILTER_CURVE_ONE, 0.01,
      "Shifts the 6581 cutoff curve: reSIDfp's own setting. The chip profiles"
      " leave it at 0.00 and shape the curve with the knots in the graph." },
    { NULL, NULL, NULL, 0, 0, 0, 0, 0, NULL }
};

static const mixer_scale_t fp_scales_8580[] = {
    { "Filter curve", "SidResid8580FilterCurve", "%1.2f",
      RESIDFP_8580_FILTER_CURVE_MIN, RESIDFP_8580_FILTER_CURVE_MAX,
      RESIDFP_8580_FILTER_CURVE_MIN / RESIDFP_8580_FILTER_CURVE_ONE,
      RESIDFP_8580_FILTER_CURVE_MAX / RESIDFP_8580_FILTER_CURVE_ONE, 0.01,
      "Shifts the 8580 cutoff curve" },
    { NULL, NULL, NULL, 0, 0, 0, 0, 0, NULL }
};

/** \brief  Resonance strength, both models */
static const mixer_scale_t fp_scales_resonance[] = {
    { "Resonance strength", "SidResidResonanceStrength", "\xc3\x97%1.2f",
      RESIDFP_RESONANCE_STRENGTH_MIN, RESIDFP_RESONANCE_STRENGTH_MAX,
      (double)RESIDFP_RESONANCE_STRENGTH_MIN / RESIDFP_RESONANCE_STRENGTH_ONE,
      (double)RESIDFP_RESONANCE_STRENGTH_MAX / RESIDFP_RESONANCE_STRENGTH_ONE, 0.01,
      "Scales the resonance ladder: Q is multiplied by this (x2.00 = double Q,"
      " x0.50 = half). On the 8580 it controls Q fully; on the 6581 it works"
      " below resonance 15 (use Op-amp gain for the top). Applied when the"
      " slider stops moving." },
    { NULL, NULL, NULL, 0, 0, 0, 0, 0, NULL }
};

/** \brief  Filter capacitors, both models */
static const mixer_scale_t fp_scales_caps[] = {
    { "Filter cap C1", "SidResidFilterC1", "%+5.1f%%",
      RESIDFP_FILTER_CAP_MIN, RESIDFP_FILTER_CAP_MAX,
      RESIDFP_FILTER_CAP_MIN / RESIDFP_FILTER_CAP_ONE,
      RESIDFP_FILTER_CAP_MAX / RESIDFP_FILTER_CAP_ONE, 0.1,
      "CAP1 (lowpass integrator), deviation from nominal. Real boards use"
      " 10 % parts. C1\xc3\x97" "C2 moves the cutoff. Applies while playing." },
    { "Filter cap C2", "SidResidFilterC2", "%+5.1f%%",
      RESIDFP_FILTER_CAP_MIN, RESIDFP_FILTER_CAP_MAX,
      RESIDFP_FILTER_CAP_MIN / RESIDFP_FILTER_CAP_ONE,
      RESIDFP_FILTER_CAP_MAX / RESIDFP_FILTER_CAP_ONE, 0.1,
      "CAP2 (bandpass integrator), deviation from nominal. C2 larger than C1"
      " gives more resonance, smaller gives less. Applies while playing." },
    { NULL, NULL, NULL, 0, 0, 0, 0, 0, NULL }
};

/** \brief  Combined waveform strength (SidResidCombinedWaveformStrength) */
static const vice_gtk3_combo_entry_int_t combined_strengths[] = {
    { "Weak",    0 },
    { "Average", 1 },
    { "Strong",  2 },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};
#endif

/** \brief  Handler for the 'destroy' event of the panel: unref CSS providers */
static void on_destroy(GtkWidget *self, gpointer data)
{
    if (rebuild_source != 0) {
        g_source_remove(rebuild_source);
        rebuild_source = 0;
    }
    main_grid = NULL;
}

/** \brief  "Reset to defaults": all sliders on the panel to factory values */
static void on_reset_clicked(GtkWidget *widget, gpointer data)
{
    int i;

    for (i = 0; i < scale_count; i++) {
        vice_gtk3_resource_scale_custom_factory(scale_widgets[i]);
    }
}

/** \brief  Slider labels of the panel being built: as wide in the main
 *          part and in the "Experimental" section, so the sliders line up
 */
static GtkSizeGroup *label_group = NULL;

/** \brief  The "Experimental" section is open (kept over rebuilds) */
static gboolean experimental_open = FALSE;

/** \brief  The "Experimental" section was opened or closed */
static void on_experimental_toggled(GObject *expander, GParamSpec *pspec, gpointer data)
{
    experimental_open = gtk_expander_get_expanded(GTK_EXPANDER(expander));
}

/** \brief  Create the grid of an "Experimental" section
 *
 * \param[in]   like    grid of the main part (for the spacing)
 */
static GtkWidget *create_experimental_grid(GtkWidget *like)
{
    GtkWidget *sub = gtk_grid_new();

    gtk_grid_set_column_spacing(GTK_GRID(sub), gtk_grid_get_column_spacing(GTK_GRID(like)));
    gtk_grid_set_row_spacing(GTK_GRID(sub), gtk_grid_get_row_spacing(GTK_GRID(like)));
    gtk_widget_set_hexpand(sub, TRUE);
    gtk_widget_set_margin_top(sub, 4);
    return sub;
}

/** \brief  Create a left-aligned label using Pango markup */
static GtkWidget *create_label(const char *markup)
{
    GtkWidget *label;

    label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label), markup);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    vice_gtk3_css_provider_add(label, label_css_provider);
    return label;
}

/** \brief  Add a row of sliders to the panel
 *
 * \return  next free row
 */
static int add_scales(GtkWidget *grid, int row, const mixer_scale_t *scales)
{
    int i;

    for (i = 0; scales[i].label != NULL && scale_count < MAX_SCALES; i++) {
        GtkWidget *label;
        GtkWidget *scale;

        label = create_label(scales[i].label);
        if (label_group != NULL) {
            gtk_size_group_add_widget(label_group, label);
        }
        scale = vice_gtk3_resource_scale_custom_new(scales[i].resource_name,
                                                    GTK_ORIENTATION_HORIZONTAL,
                                                    scales[i].resource_low,
                                                    scales[i].resource_high,
                                                    scales[i].display_low,
                                                    scales[i].display_high,
                                                    scales[i].display_step,
                                                    scales[i].display_format);
        gtk_widget_set_hexpand(scale, TRUE);
        gtk_widget_set_halign(scale, GTK_ALIGN_FILL);
        gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
        gtk_scale_set_draw_value(GTK_SCALE(scale), TRUE);
        vice_gtk3_css_provider_add(scale, scale_css_provider);
        if (scales[i].tooltip != NULL) {
            gtk_widget_set_tooltip_text(scale, scales[i].tooltip);
            gtk_widget_set_tooltip_text(label, scales[i].tooltip);
        }
        gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), scale, 1, row, 1, 1);
        scale_widgets[scale_count++] = scale;
        row++;
    }
    return row;
}

/** \brief  Engine combo box changed (the model is kept if the engine has it) */
static void on_engine_model_changed(GtkComboBox *combo, gpointer data)
{
    const char *id = gtk_combo_box_get_active_id(combo);

    if (id != NULL && sid_engine_select(atoi(id)) > 0) {
        vsid_mixer_widget_update();
    }
}

/** \brief  SID #1's model was picked in its model box */
static void on_first_model_changed(void)
{
    vsid_mixer_widget_update();
}

/** \brief  Create the engine combo box (engines only: SID #1's model is in
 *          the table)
 */
static GtkWidget *create_engine_model_combo(void)
{
    GtkWidget *combo = gtk_combo_box_text_new();
    int engines[16];
    const char *names[16];
    int count;
    int engine = 0;
    char id[16];
    int i;

    resources_get_int("SidEngine", &engine);
    count = sid_engines_get(engines, names, 16);
    for (i = 0; i < count; i++) {
        g_snprintf(id, sizeof id, "%d", engines[i]);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), id, names[i]);
    }
    g_snprintf(id, sizeof id, "%d", engine);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), id);
    gtk_widget_set_hexpand(combo, TRUE);
    g_signal_connect(combo, "changed", G_CALLBACK(on_engine_model_changed), NULL);
    return combo;
}

#ifdef HAVE_RESIDFP
/** \brief  One random 10 % part: normal, tolerance at 2 sigma, parts outside
 *          the tolerance rejected
 *
 * \return  deviation in 0.1 %
 */
static int random_part(void)
{
    const double tolerance = 10.0;
    const double sigma = tolerance / 2.0;
    double z;

    do {
        double u = g_random_double();
        double v = g_random_double();
        if (u < 1e-12) {
            u = 1e-12;
        }
        z = sqrt(-2.0 * log(u)) * cos(2.0 * G_PI * v) * sigma;
    } while (fabs(z) > tolerance);

    return (int)lround(z * RESIDFP_FILTER_CAP_ONE);
}

/** \brief  Capacitor presets: 0 random board, 1 matched pair, 2 most
 *          resonance, 3 least resonance
 */
static void on_cap_preset(GtkWidget *button, gpointer data)
{
    int c1 = 0;
    int c2 = 0;

    switch (GPOINTER_TO_INT(data)) {
        case 0:
            c1 = random_part();
            c2 = random_part();
            break;
        case 2:
            c1 = -100;
            c2 = 100;
            break;
        case 3:
            c1 = 100;
            c2 = -100;
            break;
        default:
            break;
    }
    if (cap_scales[0] != NULL && cap_scales[1] != NULL) {
        vice_gtk3_resource_scale_custom_set(cap_scales[0], c1);
        vice_gtk3_resource_scale_custom_set(cap_scales[1], c2);
    }
}

/** \brief  Create the 2x2 grid of capacitor preset buttons */
static GtkWidget *create_cap_presets(void)
{
    static const char *names[4] = {
        "Random board", "Matched pair", "Most resonance", "Least resonance"
    };
    static const char *tips[4] = {
        "Two random 10 % capacitors, as on a real board",
        "C1 and C2 both nominal",
        "C1 -10 %, C2 +10 %",
        "C1 +10 %, C2 -10 %"
    };
    GtkWidget *grid = gtk_grid_new();
    int i;

    gtk_grid_set_column_spacing(GTK_GRID(grid), 4);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    for (i = 0; i < 4; i++) {
        GtkWidget *button = gtk_button_new_with_label(names[i]);
        gtk_widget_set_tooltip_text(button, tips[i]);
        g_signal_connect(button, "clicked", G_CALLBACK(on_cap_preset), GINT_TO_POINTER(i));
        gtk_grid_attach(GTK_GRID(grid), button, i % 2, i / 2, 1, 1);
    }
    return grid;
}
#endif


static void queue_rebuild(void);
static void queue_panel_rebuild(void);

/* SID #1's profile was set or a profile imported: both panels show it (the
   extra SIDs' lists get the new profile) */
static void on_profile_applied(void)
{
    queue_rebuild();
    queue_panel_rebuild();
}

/** \brief  Opens the export dialog; set by VSID itself (see
 *          vsid_mixer_widget_set_export_handler), since this file is also
 *          linked into the other emulators, which have no PSID player
 */
static void (*export_handler)(void) = NULL;

void vsid_mixer_widget_set_export_handler(void (*handler)(void))
{
    export_handler = handler;
}

/** \brief  "Export tune..." button */
static void on_export_clicked(GtkWidget *button, gpointer data)
{
    if (export_handler != NULL) {
        export_handler();
    }
}

/** \brief  CSS providers, made once (both panels use them) */
static void css_init(void)
{
    if (label_css_provider == NULL) {
        label_css_provider = vice_gtk3_css_provider_new(LABEL_CSS);
    }
    if (scale_css_provider == NULL) {
        scale_css_provider = vice_gtk3_css_provider_new(SLIDER_CSS);
    }
}

/** \brief  Fill the slider panel for the current engine and model */
static void populate(GtkWidget *grid)
{
    GtkWidget *label;
    GtkWidget *widget;
    int engine = 0;
    int model = 0;
    int is_8580;
    int row = 0;

    resources_get_int("SidEngine", &engine);
    resources_get_int("SidModel", &model);
    shown_engine = engine;
    shown_model = model;
    is_8580 = (model == SID_MODEL_8580 || model == SID_MODEL_8580D);
    scale_count = 0;
    label_group = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
#ifdef HAVE_RESIDFP
    cap_scales[0] = NULL;
    cap_scales[1] = NULL;
#endif

    label = gtk_label_new("These are the filter settings of SID #1, and of every extra SID"
                          " set to \"Same as SID #1\". An extra SID with a chip profile"
                          " of its own keeps it.");
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0);
    gtk_widget_set_margin_bottom(label, 8);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row++, 2, 1);

#ifdef HAVE_RESID
    if (engine == SID_ENGINE_RESID) {
        row = add_scales(grid, row, is_8580 ? scales_8580 : scales_6581);
#ifndef HAVE_NEW_8580_FILTER
        if (is_8580) {
            int i;
            /* the old 8580 filter has no settings */
            for (i = 0; i < scale_count; i++) {
                gtk_widget_set_sensitive(scale_widgets[i], FALSE);
            }
        }
#endif
    }
#endif
#ifdef HAVE_RESIDFP
    if (engine == SID_ENGINE_RESIDFP) {
        if (!is_8580) {
            /* chip profiles (shared with Settings > Audio > SID) */
            gtk_grid_attach(GTK_GRID(grid), create_label("6581 profile"), 0, row, 1, 1);
            gtk_grid_attach(GTK_GRID(grid), sid_chip_profile_combo_create(on_profile_applied),
                            1, row++, 1, 1);
        }
        row = add_scales(grid, row, is_8580 ? fp_scales_8580 : fp_scales_6581);

        widget = vice_gtk3_resource_combo_int_new("SidResidCombinedWaveformStrength",
                                                  combined_strengths);
        gtk_widget_set_tooltip_text(widget, "How strongly combined waveforms come through");
        gtk_grid_attach(GTK_GRID(grid), create_label("Combined waves"), 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), widget, 1, row++, 1, 1);

        if (!is_8580) {
            gtk_grid_attach(GTK_GRID(grid), sid_curve_widget_create(), 0, row++, 2, 1);
        }

        /* the settings no chip profile uses: out of the way, closed at first */
        {
            GtkWidget *expander = gtk_expander_new("Experimental (no chip profile uses these)");
            GtkWidget *sub = create_experimental_grid(grid);
            int subrow = 0;
            int first;

            if (!is_8580) {
                subrow = add_scales(sub, subrow, fp_scales_6581_exp);
            }
            subrow = add_scales(sub, subrow, fp_scales_resonance);
            first = scale_count;
            subrow = add_scales(sub, subrow, fp_scales_caps);
            cap_scales[0] = scale_widgets[first];
            cap_scales[1] = scale_widgets[first + 1];
            gtk_grid_attach(GTK_GRID(sub), create_cap_presets(), 1, subrow++, 1, 1);
            if (!is_8580) {
                widget = vice_gtk3_resource_check_button_new("SidResid6581OldCaps",
                                                             "Old 2200 pF filter capacitors");
                gtk_grid_attach(GTK_GRID(sub), widget, 1, subrow++, 1, 1);
            }
            gtk_container_add(GTK_CONTAINER(expander), sub);
            gtk_expander_set_expanded(GTK_EXPANDER(expander), experimental_open);
            g_signal_connect(G_OBJECT(expander), "notify::expanded",
                             G_CALLBACK(on_experimental_toggled), NULL);
            gtk_widget_set_margin_top(expander, 4);
            gtk_grid_attach(GTK_GRID(grid), expander, 0, row++, 2, 1);
        }
    }
#endif
    if (engine != SID_ENGINE_RESID && engine != SID_ENGINE_RESIDFP) {
        gtk_grid_attach(GTK_GRID(grid),
                        create_label("This SID engine has no filter settings."),
                        0, row++, 2, 1);
    }

    /* saved filter settings (shared with Settings > Audio > SID) */
    widget = create_label("My settings");
    gtk_widget_set_valign(widget, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), widget, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), sid_filter_presets_widget_create(queue_rebuild), 1, row++, 1, 1);

    if (scale_count > 0) {
        widget = gtk_button_new_with_label("Reset sliders to defaults");
        g_signal_connect(G_OBJECT(widget), "clicked", G_CALLBACK(on_reset_clicked), NULL);
        gtk_widget_set_margin_top(widget, 4);
        gtk_grid_attach(GTK_GRID(grid), widget, 0, row++, 2, 1);
    }

    g_object_unref(label_group);
    label_group = NULL;
    gtk_widget_show_all(grid);
}

/** \brief  Remove everything from the slider panel and fill it again */
static void rebuild(void)
{
    GList *children;
    GList *iter;

    if (main_grid == NULL) {
        return;
    }
    children = gtk_container_get_children(GTK_CONTAINER(main_grid));
    for (iter = children; iter != NULL; iter = g_list_next(iter)) {
        gtk_widget_destroy(GTK_WIDGET(iter->data));
    }
    g_list_free(children);
    populate(main_grid);
}

/** \brief  Idle callback: rebuild outside of the signal handler that asked */
static gboolean rebuild_idle(gpointer data)
{
    rebuild_source = 0;
    rebuild();
    return G_SOURCE_REMOVE;
}

/** \brief  Rebuild the slider panel from the main loop (the caller may be one
 *          of the widgets the rebuild destroys)
 */
static void queue_rebuild(void)
{
    if (main_grid != NULL && rebuild_source == 0) {
        rebuild_source = g_idle_add(rebuild_idle, NULL);
    }
}

/** \brief  Create the slider panel
 *
 * \return  GtkGrid
 */
static GtkWidget *create_slider_panel(void)
{
    GtkWidget *grid;

    css_init();
    grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    gtk_widget_set_hexpand(grid, TRUE);
    main_grid = grid;

    populate(grid);

    g_signal_connect_unlocked(G_OBJECT(grid), "destroy", G_CALLBACK(on_destroy), NULL);
    return grid;
}


/* ---- filter settings window ---------------------------------------------- */

/** \brief  The filter settings window, or NULL when closed */
static GtkWidget *slider_window = NULL;

/** \brief  The filter settings window was closed */
static void on_slider_window_destroy(GtkWidget *widget, gpointer data)
{
    slider_window = NULL;
}

/** \brief  "Filter settings...": open the window (or bring it to the front) */
static void on_filter_settings_clicked(GtkWidget *button, gpointer data)
{
    GtkWidget *top;
    GtkWidget *scroll;

    if (slider_window != NULL) {
        gtk_window_present(GTK_WINDOW(slider_window));
        return;
    }
    slider_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(slider_window), "SID #1 filter settings");
    top = gtk_widget_get_toplevel(button);
    if (GTK_IS_WINDOW(top)) {
        gtk_window_set_transient_for(GTK_WINDOW(slider_window), GTK_WINDOW(top));
        gtk_window_set_destroy_with_parent(GTK_WINDOW(slider_window), TRUE);
    }
    gtk_window_set_default_size(GTK_WINDOW(slider_window), 560, 720);

    scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_set_border_width(GTK_CONTAINER(scroll), 8);
    gtk_container_add(GTK_CONTAINER(scroll), create_slider_panel());
    gtk_container_add(GTK_CONTAINER(slider_window), scroll);
    g_signal_connect(G_OBJECT(slider_window), "destroy",
                     G_CALLBACK(on_slider_window_destroy), NULL);
    gtk_widget_show_all(slider_window);
}


/* ---- SID panel of the main window ---------------------------------------- */

/** \brief  Models for the extra SIDs */
static const vice_gtk3_combo_entry_int_t extra_sid_models[] = {
    { "Same as SID #1",    SID_MODEL_SAME_AS_FIRST },
    { "6581",              SID_MODEL_6581 },
    { "8580",              SID_MODEL_8580 },
    { "8580 + digi boost", SID_MODEL_8580D },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};

/** \brief  I/O addresses of the extra SIDs ($D400: together with SID #1) */
static const int extra_sid_addresses[] = {
    0xd400, 0xd420, 0xd440, 0xd460, 0xd480, 0xd4a0, 0xd4c0, 0xd4e0,
    0xd500, 0xd520, 0xd540, 0xd560, 0xd580, 0xd5a0, 0xd5c0, 0xd5e0,
    0xd600, 0xd620, 0xd640, 0xd660, 0xd680, 0xd6a0, 0xd6c0, 0xd6e0,
    0xd700, 0xd720, 0xd740, 0xd760, 0xd780, 0xd7a0, 0xd7c0, 0xd7e0,
    0xde00, 0xde20, 0xde40, 0xde60, 0xde80, 0xdea0, 0xdec0, 0xdee0,
    0xdf00, 0xdf20, 0xdf40, 0xdf60, 0xdf80, 0xdfa0, 0xdfc0, 0xdfe0,
    -1
};

/** \brief  What the SID panel shows: engine, model, number of extra SIDs,
 *          panning, and the address and model of each extra SID
 */
#define PANEL_SIG_LEN (4 + 2 * SOUND_SIDS_MAX)

/** \brief  The SID panel (a GtkGrid) */
static GtkWidget *panel_grid = NULL;

/** \brief  The setup the panel was built for */
static int panel_sig[PANEL_SIG_LEN];

/** \brief  A panel rebuild is queued */
static guint panel_rebuild_source = 0;

/** \brief  The current SID setup, see PANEL_SIG_LEN */
static void panel_signature(int *sig)
{
    int n;

    memset(sig, 0, sizeof(int) * PANEL_SIG_LEN);
    resources_get_int("SidEngine", &sig[0]);
    resources_get_int("SidModel", &sig[1]);
    resources_get_int("SidStereo", &sig[2]);
    resources_get_int("SidPanning", &sig[3]);
    for (n = 1; n < SOUND_SIDS_MAX; n++) {
        resources_get_int_sprintf("Sid%dAddressStart", &sig[4 + 2 * n], n + 1);
        resources_get_int_sprintf("Sid%dModel", &sig[5 + 2 * n], n + 1);
    }
}

static void populate_panel(GtkWidget *grid);

/** \brief  Idle callback: rebuild the SID panel */
static gboolean panel_rebuild_idle(gpointer data)
{
    GList *children;
    GList *iter;

    panel_rebuild_source = 0;
    if (panel_grid == NULL) {
        return G_SOURCE_REMOVE;
    }
    children = gtk_container_get_children(GTK_CONTAINER(panel_grid));
    for (iter = children; iter != NULL; iter = g_list_next(iter)) {
        gtk_widget_destroy(GTK_WIDGET(iter->data));
    }
    g_list_free(children);
    populate_panel(panel_grid);
    return G_SOURCE_REMOVE;
}

/** \brief  Rebuild the SID panel from the main loop */
static void queue_panel_rebuild(void)
{
    if (panel_grid != NULL && panel_rebuild_source == 0) {
        panel_rebuild_source = g_idle_add(panel_rebuild_idle, NULL);
    }
}

/** \brief  Number of extra SIDs or panning changed */
static void on_panel_setup_changed(GtkWidget *widget, gpointer data)
{
    queue_panel_rebuild();
}

/** \brief  The SID panel is destroyed (VSID quits) */
static void on_panel_destroy(GtkWidget *widget, gpointer data)
{
    if (panel_rebuild_source != 0) {
        g_source_remove(panel_rebuild_source);
        panel_rebuild_source = 0;
    }
    panel_grid = NULL;
}

/** \brief  "Edit..." of an extra SID: its own sliders */
static void on_edit_profile_clicked(GtkWidget *button, gpointer data)
{
    sid_profile_editor_open(GPOINTER_TO_INT(data), button, queue_panel_rebuild);
}

/** \brief  Pan spin button of a SID (0 = SID #1) */
static GtkWidget *create_pan_spin(int chipno, int panning)
{
    GtkWidget *spin;

    if (chipno == 0) {
        spin = vice_gtk3_resource_spin_int_new("SidPan", -100, 100, 10);
    } else {
        spin = vice_gtk3_resource_spin_int_new_sprintf("Sid%dPan", -100, 100, 10, chipno + 1);
    }
    gtk_widget_set_hexpand(spin, FALSE);
    gtk_widget_set_tooltip_text(spin, "-100: left, 0: middle, 100: right"
                                " (with \"Stereo panning\" on)");
    gtk_widget_set_sensitive(spin, panning);
    return spin;
}

/** \brief  Fill the SID panel */
static void populate_panel(GtkWidget *grid)
{
    GtkWidget *widget;
    GtkWidget *box;
    int engine = 0;
    int model = 0;
    int extras = 0;
    int panning = 0;
    int is_residfp;
    int row = 0;
    int n;

    panel_signature(panel_sig);
    engine = panel_sig[0];
    model = panel_sig[1];
    extras = panel_sig[2];
    panning = panel_sig[3];
    is_residfp = (engine == SID_ENGINE_RESIDFP);
    if (extras > SOUND_SIDS_MAX - 1) {
        extras = SOUND_SIDS_MAX - 1;
    }

    /* title, Export */
    gtk_grid_attach(GTK_GRID(grid), create_label("<b>SID</b>"), 0, row, 1, 1);
    if (export_handler != NULL) {
        widget = gtk_button_new_with_label("Export tune...");
        gtk_widget_set_tooltip_text(widget,
                "Save the tune (or all its subtunes) as MP3, FLAC, Ogg Vorbis or WAV,"
                " with the current SID and filter settings");
        gtk_widget_set_halign(widget, GTK_ALIGN_END);
        g_signal_connect(widget, "clicked", G_CALLBACK(on_export_clicked), NULL);
        gtk_grid_attach(GTK_GRID(grid), widget, 1, row, 4, 1);
    }
    row++;

    /* engine and model of SID #1, filter on/off, filter settings window */
    gtk_grid_attach(GTK_GRID(grid), create_label("Engine"), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), create_engine_model_combo(), 1, row++, 4, 1);

    widget = vice_gtk3_resource_check_button_new("SidFilters", "Filter emulation");
    gtk_grid_attach(GTK_GRID(grid), widget, 1, row++, 4, 1);

    /* the SIDs */
    widget = create_label("Address");
    gtk_widget_set_margin_top(widget, 6);
    gtk_grid_attach(GTK_GRID(grid), widget, 1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), create_label("Model"), 2, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), create_label(is_residfp ? "6581 profile" : "Filter"),
                    3, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), create_label("Pan"), 4, row++, 1, 1);

    gtk_grid_attach(GTK_GRID(grid), create_label("SID #1"), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), create_label("$D400"), 1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), sid_model_box_create(on_first_model_changed), 2, row, 1, 1);
    {
        /* SID #1: its profile (reSIDfp 6581), "Edit...": its filter window */
        GtkWidget *cell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);

#ifdef HAVE_RESIDFP
        if (is_residfp) {
            if (model == SID_MODEL_6581) {
                widget = sid_chip_profile_combo_create(on_profile_applied);
            } else {
                widget = create_label("(6581 only)");
            }
            gtk_widget_set_hexpand(widget, TRUE);
            gtk_box_pack_start(GTK_BOX(cell), widget, TRUE, TRUE, 0);
        }
#endif
        widget = gtk_button_new_with_label("Edit...");
        gtk_widget_set_tooltip_text(widget,
                "All filter sliders of SID #1 (and of every extra SID set to"
                " \"Same as SID #1\"), in a window of their own");
        g_signal_connect(widget, "clicked", G_CALLBACK(on_filter_settings_clicked), NULL);
        gtk_box_pack_end(GTK_BOX(cell), widget, FALSE, FALSE, 0);
        gtk_grid_attach(GTK_GRID(grid), cell, 3, row, 1, 1);
    }
    gtk_grid_attach(GTK_GRID(grid), create_pan_spin(0, panning), 4, row++, 1, 1);

    for (n = 1; n <= extras; n++) {
        char text[16];

        g_snprintf(text, sizeof text, "SID #%d", n + 1);
        gtk_grid_attach(GTK_GRID(grid), create_label(text), 0, row, 1, 1);
        {
            char resource[32];

            g_snprintf(resource, sizeof resource, "Sid%dAddressStart", n + 1);
            widget = vice_gtk3_resource_combo_hex_new_list(resource, extra_sid_addresses);
        }
        gtk_grid_attach(GTK_GRID(grid), widget, 1, row, 1, 1);
        widget = vice_gtk3_resource_combo_int_new_sprintf("Sid%dModel", extra_sid_models, n + 1);
        gtk_grid_attach(GTK_GRID(grid), widget, 2, row, 1, 1);
#ifdef HAVE_RESIDFP
        if (is_residfp) {
            GtkWidget *cell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
            GtkWidget *edit;

            widget = sid_extra_profile_combo_create(n);
            gtk_widget_set_hexpand(widget, TRUE);
            gtk_box_pack_start(GTK_BOX(cell), widget, TRUE, TRUE, 0);
            edit = gtk_button_new_with_label("Edit...");
            gtk_widget_set_tooltip_text(edit,
                    "This SID's own filter sliders (reSIDfp, 6581 only)");
            gtk_widget_set_sensitive(edit, sid_profile_editor_possible(n));
            g_signal_connect(G_OBJECT(edit), "clicked",
                             G_CALLBACK(on_edit_profile_clicked), GINT_TO_POINTER(n));
            gtk_box_pack_start(GTK_BOX(cell), edit, FALSE, FALSE, 0);
            gtk_grid_attach(GTK_GRID(grid), cell, 3, row, 1, 1);
        }
#endif
        gtk_grid_attach(GTK_GRID(grid), create_pan_spin(n, panning), 4, row++, 1, 1);
    }

#ifdef HAVE_RESIDFP
    /* profile files, below the list */
    if (is_residfp) {
        widget = sid_profile_io_buttons_create(on_profile_applied);
        gtk_widget_set_halign(widget, GTK_ALIGN_END);
        gtk_grid_attach(GTK_GRID(grid), widget, 3, row++, 1, 1);
    }
#endif

    /* number of extra SIDs, panning */
    box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_top(box, 4);
    gtk_box_pack_start(GTK_BOX(box), create_label("Extra SIDs"), FALSE, FALSE, 0);
    widget = vice_gtk3_resource_spin_int_new("SidStereo", 0, SOUND_SIDS_MAX - 1, 1);
    gtk_widget_set_tooltip_text(widget,
            "Your extra SIDs, for tunes with one SID; a tune with several SIDs"
            " sets its own while it plays");
    g_signal_connect_after(G_OBJECT(widget), "value-changed",
                           G_CALLBACK(on_panel_setup_changed), NULL);
    gtk_box_pack_start(GTK_BOX(box), widget, FALSE, FALSE, 0);
    widget = vice_gtk3_resource_check_button_new("SidPanning", "Stereo panning");
    gtk_widget_set_tooltip_text(widget,
            "On: each SID at its own pan. Off: SID #1 left, SID #2 right, ...");
    g_signal_connect_after(G_OBJECT(widget), "toggled",
                           G_CALLBACK(on_panel_setup_changed), NULL);
    gtk_box_pack_end(GTK_BOX(box), widget, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(grid), box, 0, row++, 5, 1);

    gtk_widget_show_all(grid);
}

/** \brief  Create the SID panel of the VSID main window
 *
 * \return  GtkGrid
 */
GtkWidget *vsid_mixer_widget_create(void)
{
    GtkWidget *grid;

    css_init();
    grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    gtk_widget_set_hexpand(grid, TRUE);
    panel_grid = grid;

    populate_panel(grid);

    g_signal_connect_unlocked(G_OBJECT(grid), "destroy", G_CALLBACK(on_panel_destroy), NULL);
    return grid;
}

/** \brief  Update the panels if the SID setup changed
 *
 * Called on tune load, after the settings dialog changed the engine/model, by
 * the panel's own engine selector, and from the VSID UI update (a tune's SID
 * setup is set when its driver starts, after the load). Cheap when nothing
 * changed. The rebuilds run from the main loop, since the caller may be a
 * widget a rebuild destroys.
 */
void vsid_mixer_widget_update(void)
{
    int engine = 0;
    int model = 0;

    if (main_grid != NULL) {
        resources_get_int("SidEngine", &engine);
        resources_get_int("SidModel", &model);
        if ((engine != shown_engine || model != shown_model) && rebuild_source == 0) {
            rebuild_source = g_idle_add(rebuild_idle, NULL);
        }
    }
    if (panel_grid != NULL && panel_rebuild_source == 0) {
        int sig[PANEL_SIG_LEN];

        panel_signature(sig);
        if (memcmp(sig, panel_sig, sizeof sig) != 0) {
            queue_panel_rebuild();
        }
    }
}

#ifdef HAVE_RESIDFP
/* ---- editor of an extra SID's own filter settings ------------------------ */

/** \brief  Most sliders in the editor */
#define EDITOR_MAX_SCALES 16

/** \brief  An open editor of an extra SID's settings */
typedef struct profile_editor_s {
    int          chipno;                        /**< 1 = SID #2 */
    GtkWidget   *window;                        /**< its window */
    GtkWidget   *title;                         /**< whose settings these are */
    gchar      **keys;                          /**< setting names, in order */
    int         *values;                        /**< their values */
    int          count;                         /**< number of settings */
    GtkWidget   *scale[EDITOR_MAX_SCALES];      /**< sliders */
    const mixer_scale_t *decl[EDITOR_MAX_SCALES]; /**< what each slider is */
    int          nscales;                       /**< number of sliders */
    GtkWidget   *combined;                      /**< combined waves list */
    guint        write_source;                  /**< a write is queued */
    gboolean     loading;                       /**< setting the widgets: no writes */
    void       (*on_changed)(void);             /**< the SID's profile name changed */
} profile_editor_t;

/** \brief  Open editors, by SID number */
static profile_editor_t *editors[SOUND_SIDS_MAX];

/** \brief  Slider tables of the editor (all reSIDfp 6581 profile settings with
 *          a slider on SID #1's window); the first EDITOR_MAIN_TABLES are the
 *          main part, the rest go into the "Experimental" section
 */
static const mixer_scale_t * const editor_tables[] = {
    fp_scales_6581, fp_scales_6581_exp, fp_scales_resonance, fp_scales_caps, NULL
};

/** \brief  Number of editor tables in the main part */
#define EDITOR_MAIN_TABLES 1

/** \brief  Take "Resource=value;..." (all settings) as the editor's values */
static void editor_parse(profile_editor_t *ed, const char *full)
{
    gchar **pairs = g_strsplit(full, ";", -1);
    int n = 0;
    int i;

    g_strfreev(ed->keys);
    g_free(ed->values);
    ed->count = (int)g_strv_length(pairs);
    ed->keys = g_new0(gchar *, ed->count + 1);
    ed->values = g_new0(int, ed->count + 1);
    for (i = 0; pairs[i] != NULL; i++) {
        gchar *eq = strchr(pairs[i], '=');

        if (eq != NULL) {
            *eq = '\0';
            ed->keys[n] = g_strdup(pairs[i]);
            ed->values[n] = atoi(eq + 1);
            n++;
        }
    }
    ed->count = n;
    g_strfreev(pairs);
}

/** \brief  The editor's values as "Resource=value;..." (g_free()) */
static char *editor_values_string(profile_editor_t *ed)
{
    GString *s = g_string_new(NULL);
    int i;

    for (i = 0; i < ed->count; i++) {
        g_string_append_printf(s, "%s%s=%d", i ? ";" : "", ed->keys[i], ed->values[i]);
    }
    return g_string_free(s, FALSE);
}

/** \brief  Index of a setting in the editor, or -1 */
static int editor_find(profile_editor_t *ed, const char *name)
{
    int i;

    for (i = 0; i < ed->count; i++) {
        if (strcmp(ed->keys[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

/** \brief  Resource value -> slider value */
static double editor_to_display(const mixer_scale_t *d, int value)
{
    return d->display_low + (double)(value - d->resource_low)
           * (d->display_high - d->display_low) / (d->resource_high - d->resource_low);
}

/** \brief  Slider value -> resource value */
static int editor_from_display(const mixer_scale_t *d, double value)
{
    double v = d->resource_low + (value - d->display_low)
               * (d->resource_high - d->resource_low) / (d->display_high - d->display_low);

    return (int)floor(v + 0.5);
}

/** \brief  Show the values on the widgets */
static void editor_sync_widgets(profile_editor_t *ed)
{
    int i;
    int idx;

    ed->loading = TRUE;
    for (i = 0; i < ed->nscales; i++) {
        idx = editor_find(ed, ed->decl[i]->resource_name);
        if (idx >= 0) {
            gtk_range_set_value(GTK_RANGE(ed->scale[i]),
                                editor_to_display(ed->decl[i], ed->values[idx]));
        }
    }
    idx = editor_find(ed, "SidResidCombinedWaveformStrength");
    if (idx >= 0 && ed->combined != NULL) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(ed->combined), ed->values[idx]);
    }
    ed->loading = FALSE;
}

/** \brief  Say whose settings the editor shows */
static void editor_update_title(profile_editor_t *ed)
{
    const char *name = NULL;
    char *text;

    resources_get_string_sprintf("Sid%dProfile", &name, ed->chipno + 1);
    if (name == NULL || *name == '\0') {
        text = g_strdup_printf("SID #%d uses the settings of SID #1. Moving a slider"
                               " gives it settings of its own, starting from these.",
                               ed->chipno + 1);
    } else if (sid_profile_is_listed(name)) {
        text = g_strdup_printf("SID #%d: profile \"%s\". Moving a slider makes an"
                               " edited copy of it for this SID.", ed->chipno + 1, name);
    } else {
        text = g_strdup_printf("SID #%d: its own settings \"%s\". Changes apply"
                               " while it plays.", ed->chipno + 1, name);
    }
    gtk_label_set_text(GTK_LABEL(ed->title), text);
    g_free(text);
}

/** \brief  Write the values to the SID (Sid<n>ProfileData); the first change of
 *          "Same as SID #1" or a listed profile gives the SID a name of its own
 *          (a listed name would get the list's values back)
 */
static void editor_write(profile_editor_t *ed)
{
    const char *name = NULL;
    char *values = editor_values_string(ed);
    char *new_name = NULL;

    if (ed->write_source != 0) {
        g_source_remove(ed->write_source);
        ed->write_source = 0;
    }
    mainlock_obtain();
    resources_get_string_sprintf("Sid%dProfile", &name, ed->chipno + 1);
    if (name == NULL || *name == '\0') {
        new_name = g_strdup_printf("My SID #%d", ed->chipno + 1);
    } else if (sid_profile_is_listed(name)) {
        new_name = g_str_has_suffix(name, " (edited)")
                   ? g_strdup_printf("%s again", name)
                   : g_strdup_printf("%s (edited)", name);
    }
    /* values first: the name makes the SID use them */
    resources_set_string_sprintf("Sid%dProfileData", values, ed->chipno + 1);
    if (new_name != NULL) {
        resources_set_string_sprintf("Sid%dProfile", new_name, ed->chipno + 1);
    }
    mainlock_release();
    g_free(values);
    if (new_name != NULL) {
        g_free(new_name);
        editor_update_title(ed);
        if (ed->on_changed != NULL) {
            ed->on_changed();
        }
    }
}

/** \brief  Timeout: the slider stopped long enough, write */
static gboolean editor_write_timeout(gpointer data)
{
    profile_editor_t *ed = data;

    ed->write_source = 0;
    editor_write(ed);
    return G_SOURCE_REMOVE;
}

/** \brief  Write soon (the setters of op-amp gain and resonance strength are
 *          slow: those when the slider has stopped)
 */
static void editor_queue_write(profile_editor_t *ed, const char *key)
{
    guint delay = (strcmp(key, "SidResid6581OpampGain") == 0
                   || strcmp(key, "SidResidResonanceStrength") == 0) ? 400 : 120;

    if (ed->write_source != 0) {
        g_source_remove(ed->write_source);
    }
    ed->write_source = g_timeout_add(delay, editor_write_timeout, ed);
}

/** \brief  A slider moved */
static void on_editor_scale_changed(GtkRange *range, gpointer data)
{
    profile_editor_t *ed = data;
    const mixer_scale_t *d = g_object_get_data(G_OBJECT(range), "decl");
    int idx;

    if (ed->loading || d == NULL) {
        return;
    }
    idx = editor_find(ed, d->resource_name);
    if (idx >= 0) {
        ed->values[idx] = editor_from_display(d, gtk_range_get_value(range));
        editor_queue_write(ed, d->resource_name);
    }
}

/** \brief  Show a slider's value in its display format */
static gchar *on_editor_format_value(GtkScale *scale, gdouble value, gpointer data)
{
    const mixer_scale_t *d = g_object_get_data(G_OBJECT(scale), "decl");

    return g_strdup_printf(d != NULL ? d->display_format : "%f", value);
}

/** \brief  Combined waves changed */
static void on_editor_combined_changed(GtkComboBox *combo, gpointer data)
{
    profile_editor_t *ed = data;
    int idx = editor_find(ed, "SidResidCombinedWaveformStrength");

    if (ed->loading || idx < 0 || gtk_combo_box_get_active(combo) < 0) {
        return;
    }
    ed->values[idx] = gtk_combo_box_get_active(combo);
    editor_queue_write(ed, "SidResidCombinedWaveformStrength");
}

/** \brief  "Copy SID #1's settings" */
static void on_editor_copy_clicked(GtkWidget *button, gpointer data)
{
    profile_editor_t *ed = data;
    char *full = sid_profile_full_values(NULL);

    editor_parse(ed, full);
    g_free(full);
    editor_sync_widgets(ed);
    editor_write(ed);
}

/** \brief  "Save as profile...": keep the values as a listed profile, and the
 *          SID uses it under that name
 */
static void on_editor_save_clicked(GtkWidget *button, gpointer data)
{
    profile_editor_t *ed = data;
    const char *name = NULL;
    char *values;
    char *suggested;
    char *saved;

    if (ed->write_source != 0) {
        editor_write(ed);
    }
    resources_get_string_sprintf("Sid%dProfile", &name, ed->chipno + 1);
    suggested = (name != NULL && *name != '\0') ? g_strdup(name)
                : g_strdup_printf("My SID #%d", ed->chipno + 1);
    values = editor_values_string(ed);
    saved = sid_profile_save_values(button, values, suggested);
    if (saved != NULL) {
        mainlock_obtain();
        resources_set_string_sprintf("Sid%dProfileData", values, ed->chipno + 1);
        resources_set_string_sprintf("Sid%dProfile", saved, ed->chipno + 1);
        mainlock_release();
        editor_update_title(ed);
        if (ed->on_changed != NULL) {
            ed->on_changed();
        }
        g_free(saved);
    }
    g_free(values);
    g_free(suggested);
}

/** \brief  Close: write what is pending first */
static void editor_close(profile_editor_t *ed)
{
    if (ed->write_source != 0) {
        editor_write(ed);
    }
    gtk_widget_destroy(ed->window);
}

/** \brief  "Close" button */
static void on_editor_close_clicked(GtkWidget *button, gpointer data)
{
    editor_close(data);
}

/** \brief  The window's close button */
static gboolean on_editor_delete(GtkWidget *window, GdkEvent *event, gpointer data)
{
    editor_close(data);
    return TRUE;
}

/** \brief  The window is gone (closed, or with its parent) */
static void on_editor_destroy(GtkWidget *window, gpointer data)
{
    profile_editor_t *ed = data;

    if (ed->write_source != 0) {
        g_source_remove(ed->write_source);
    }
    editors[ed->chipno] = NULL;
    g_strfreev(ed->keys);
    g_free(ed->values);
    g_free(ed);
}

/** \brief  Open the editor of an extra SID's filter settings
 *
 * The sliders of SID #1's window, for this SID only: they write its own
 * settings (Sid<n>ProfileData), which apply while it plays.
 *
 * \param[in]   chipno      number of the SID, 1 for SID #2
 * \param[in]   from        widget it is opened from (its window is the parent;
 *                          a modal parent makes the editor modal too)
 * \param[in]   on_changed  called when the SID's profile name changed (the
 *                          host shows it in its list), may be NULL
 */
void sid_profile_editor_open(int chipno, GtkWidget *from, void (*on_changed)(void))
{
    profile_editor_t *ed;
    GtkWidget *top;
    GtkWidget *box;
    GtkWidget *grid;
    GtkWidget *scroll;
    GtkWidget *buttons;
    GtkWidget *widget;
    GtkWidget *expander;
    GtkWidget *sub;
    GtkSizeGroup *group;
    const char *name = NULL;
    char *full;
    char *title;
    int row = 0;
    int subrow = 0;
    int t;

    if (chipno < 1 || chipno >= SOUND_SIDS_MAX) {
        return;
    }
    if (editors[chipno] != NULL) {
        editors[chipno]->on_changed = on_changed;
        gtk_window_present(GTK_WINDOW(editors[chipno]->window));
        return;
    }
    css_init();
    ed = g_new0(profile_editor_t, 1);
    ed->chipno = chipno;
    ed->on_changed = on_changed;
    editors[chipno] = ed;

    /* this SID's values; "Same as SID #1": SID #1's, all of them */
    resources_get_string_sprintf("Sid%dProfile", &name, chipno + 1);
    if (name == NULL || *name == '\0') {
        full = sid_profile_full_values(NULL);
    } else {
        const char *data = NULL;

        resources_get_string_sprintf("Sid%dProfileData", &data, chipno + 1);
        full = sid_profile_full_values(data != NULL ? data : "");
    }
    editor_parse(ed, full);
    g_free(full);

    ed->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    title = g_strdup_printf("SID #%d filter settings", chipno + 1);
    gtk_window_set_title(GTK_WINDOW(ed->window), title);
    g_free(title);
    top = from != NULL ? gtk_widget_get_toplevel(from) : NULL;
    if (top != NULL && GTK_IS_WINDOW(top)) {
        gtk_window_set_transient_for(GTK_WINDOW(ed->window), GTK_WINDOW(top));
        gtk_window_set_destroy_with_parent(GTK_WINDOW(ed->window), TRUE);
        gtk_window_set_modal(GTK_WINDOW(ed->window), gtk_window_get_modal(GTK_WINDOW(top)));
    }
    gtk_window_set_default_size(GTK_WINDOW(ed->window), 560, 640);

    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 8);
    ed->title = gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(ed->title), TRUE);
    gtk_label_set_xalign(GTK_LABEL(ed->title), 0.0);
    gtk_box_pack_start(GTK_BOX(box), ed->title, FALSE, FALSE, 0);
    editor_update_title(ed);

    grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    gtk_widget_set_hexpand(grid, TRUE);
    sub = create_experimental_grid(grid);
    group = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    for (t = 0; editor_tables[t] != NULL; t++) {
        const mixer_scale_t *d;
        GtkWidget *to = t < EDITOR_MAIN_TABLES ? grid : sub;
        int *to_row = t < EDITOR_MAIN_TABLES ? &row : &subrow;

        for (d = editor_tables[t]; d->label != NULL && ed->nscales < EDITOR_MAX_SCALES; d++) {
            GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,
                                                        d->display_low, d->display_high,
                                                        d->display_step);

            gtk_widget_set_hexpand(scale, TRUE);
            gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
            g_object_set_data(G_OBJECT(scale), "decl", (gpointer)d);
            vice_gtk3_css_provider_add(scale, scale_css_provider);
            if (d->tooltip != NULL) {
                gtk_widget_set_tooltip_text(scale, d->tooltip);
            }
            g_signal_connect_unlocked(G_OBJECT(scale), "format-value",
                                      G_CALLBACK(on_editor_format_value), NULL);
            g_signal_connect(G_OBJECT(scale), "value-changed",
                             G_CALLBACK(on_editor_scale_changed), ed);
            widget = create_label(d->label);
            gtk_size_group_add_widget(group, widget);
            gtk_grid_attach(GTK_GRID(to), widget, 0, *to_row, 1, 1);
            gtk_grid_attach(GTK_GRID(to), scale, 1, (*to_row)++, 1, 1);
            ed->decl[ed->nscales] = d;
            ed->scale[ed->nscales++] = scale;
        }
    }
    ed->combined = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ed->combined), "Weak");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ed->combined), "Average");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ed->combined), "Strong");
    gtk_widget_set_tooltip_text(ed->combined, "How strongly combined waveforms come through");
    g_signal_connect(G_OBJECT(ed->combined), "changed",
                     G_CALLBACK(on_editor_combined_changed), ed);
    gtk_grid_attach(GTK_GRID(grid), create_label("Combined waves"), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), ed->combined, 1, row++, 1, 1);
    g_object_unref(group);
    expander = gtk_expander_new("Experimental (no chip profile uses these)");
    gtk_container_add(GTK_CONTAINER(expander), sub);
    gtk_widget_set_margin_top(expander, 4);
    gtk_grid_attach(GTK_GRID(grid), expander, 0, row++, 2, 1);
    widget = gtk_label_new("The curve knots and the settings without a slider keep their"
                           " values (from SID #1 or the profile this started from).");
    gtk_label_set_line_wrap(GTK_LABEL(widget), TRUE);
    gtk_label_set_xalign(GTK_LABEL(widget), 0.0);
    gtk_widget_set_margin_top(widget, 6);
    gtk_grid_attach(GTK_GRID(grid), widget, 0, row++, 2, 1);
    editor_sync_widgets(ed);

    scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), grid);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

    buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    widget = gtk_button_new_with_label("Copy SID #1's settings");
    gtk_widget_set_tooltip_text(widget, "Start again from the settings of SID #1");
    g_signal_connect(G_OBJECT(widget), "clicked", G_CALLBACK(on_editor_copy_clicked), ed);
    gtk_box_pack_start(GTK_BOX(buttons), widget, FALSE, FALSE, 0);
    widget = gtk_button_new_with_label("Save as profile...");
    gtk_widget_set_tooltip_text(widget,
            "Keep these settings as a profile: in every SID's list, and Export... can"
            " save it for others");
    g_signal_connect(G_OBJECT(widget), "clicked", G_CALLBACK(on_editor_save_clicked), ed);
    gtk_box_pack_start(GTK_BOX(buttons), widget, FALSE, FALSE, 0);
    widget = gtk_button_new_with_label("Close");
    g_signal_connect(G_OBJECT(widget), "clicked", G_CALLBACK(on_editor_close_clicked), ed);
    gtk_box_pack_end(GTK_BOX(buttons), widget, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), buttons, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(ed->window), box);
    g_signal_connect(G_OBJECT(ed->window), "delete-event", G_CALLBACK(on_editor_delete), ed);
    g_signal_connect_unlocked(G_OBJECT(ed->window), "destroy",
                              G_CALLBACK(on_editor_destroy), ed);
    gtk_widget_show_all(ed->window);
}

/** \brief  Close the editor of a SID, if open (its profile was picked in a
 *          list: the editor would write its old values over it)
 */
void sid_profile_editor_close(int chipno)
{
    if (chipno >= 1 && chipno < SOUND_SIDS_MAX && editors[chipno] != NULL) {
        profile_editor_t *ed = editors[chipno];

        if (ed->write_source != 0) {
            g_source_remove(ed->write_source);
            ed->write_source = 0;
        }
        gtk_widget_destroy(ed->window);
    }
}

/** \brief  Can the SID's own settings be edited (reSIDfp, a 6581)? */
gboolean sid_profile_editor_possible(int chipno)
{
    int engine = 0;

    resources_get_int("SidEngine", &engine);
    return engine == SID_ENGINE_RESIDFP && sid_get_chip_model(chipno) == SID_MODEL_6581;
}
#endif  /* HAVE_RESIDFP */

#else   /* no reSID engine */

GtkWidget *vsid_mixer_widget_create(void)
{
    GtkWidget *grid;
    grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_widget_set_hexpand(grid, TRUE);

    return grid;
}

void vsid_mixer_widget_update(void)
{
}

#endif

#ifndef HAVE_RESIDFP
void sid_profile_editor_open(int chipno, GtkWidget *from, void (*on_changed)(void))
{
}

void sid_profile_editor_close(int chipno)
{
}

gboolean sid_profile_editor_possible(int chipno)
{
    return FALSE;
}
#endif
