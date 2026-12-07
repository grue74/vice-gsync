/** \file   mixerwidget.c
 * \brief   GTK3 mixer widget for emus other than VSID
 *
 * \author  Bas Wassink <b.wassink@ziggo.nl>
 */

/*
 * $VICERES SoundVolume             -vsid
 * $VICERES SidResidPassband        -vsid
 * $VICERES SidResidGain            -vsid
 * $VICERES SidResidFilterBias      -vsid
 * $VICERES SidResid8580Passband    -vsid
 * $VICERES SidResid8580Gain        -vsid
 * $VICERES SidResid8580FilterBias  -vsid
 * $VICERES CB2Lowpass              xpet
 * $VICERES SidResid6581FilterCurve -vsid
 * $VICERES SidResid6581FilterRange -vsid
 * $VICERES SidResid8580FilterCurve -vsid
 * $VICERES SidResidCombinedWaveformStrength -vsid
 * $VICERES SidResidFilterC1        -vsid
 * $VICERES SidResidFilterC2        -vsid
 * $VICERES SidResid6581DacRatio    -vsid
 * $VICERES SidResid6581Snake       -vsid
 * $VICERES SidResid6581OpampGain   -vsid
 * $VICERES SidResid6581ResonanceQ  -vsid
 * $VICERES SidResid6581WaveOffset  -vsid
 * $VICERES SidResidResonanceStrength -vsid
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
#include <gtk/gtk.h>

#include "vice_gtk3.h"
#include "debug.h"
#include "machine.h"
#include "lib.h"
#include "log.h"
#include "resources.h"
#include "sid/sid.h"

#include "mixerwidget.h"


/** \brief  CSS for the scales
 *
 * This makes the sliders take up less vertical space. The margin can be set
 * to a negative value (in px) to allow the slider to be larger than the scale
 * itself.
 *
 * Probably will require some testing/tweaking to get this to look acceptable
 * with various themes (and OSes).
 */
#define SLIDER_CSS \
    "scale slider {\n" \
    "    min-width: 10px;\n" \
    "    min-height: 10px;\n" \
    "    margin: -3px;\n" \
    "}\n" \
    "scale {\n" \
    "    margin-top: -8px;\n" \
    "    margin-bottom: -8px;\n" \
    "}\n" \
    "scale value {\n" \
    "    min-width: 4em;\n" \
    "}\n"


/** \brief  CSS for the labels
 *
 * Make font smaller and reduce the vertical size the labels use
 *
 * Here Be Dragons!
 */
#define LABEL_CSS \
    "label {\n" \
    "    font-size: 80%;\n" \
    "    margin-top: -2px;\n" \
    "    margin-bottom: -2px;\n" \
    "}\n"


/** \brief  Main volume slider */
static GtkWidget *volume;

/** \brief  CB2 low pass filter setting (PETs only) */
static GtkWidget *lowpass;

#ifdef HAVE_RESID

/** \brief  ReSID 6581 passband slider */
static GtkWidget *passband6581;

/** \brief  ReSID 6581 gain slider */
static GtkWidget *gain6581;

/** \brief  ReSID 6581 filter bias slider */
static GtkWidget *bias6581;

/** \brief  ReSID 8580 passband slider */
static GtkWidget *passband8580;

/** \brief  ReSID 8580 gain slider */
static GtkWidget *gain8580;

/** \brief  ReSID 8580 filter bias slider */
static GtkWidget *bias8580;

/** \brief  ReSID 6581 passband label */
static GtkWidget *passband6581label;

/** \brief  ReSID 6581 gain label */
static GtkWidget *gain6581label;

/** \brief  ReSID 6581 filter bias label */
static GtkWidget *bias6581label;

/** \brief  ReSID 8580 passband label */
static GtkWidget *passband8580label;

/** \brief  ReSID 8580 gain label */
static GtkWidget *gain8580label;

/** \brief  ReSID 8580 filter bias label */
static GtkWidget *bias8580label;

#endif

#ifdef HAVE_RESIDFP

/** \brief  ReSIDfp 6581 filter range slider */
static GtkWidget *range6581;

/** \brief  ReSIDfp 6581 filter curve slider */
static GtkWidget *curve6581;

/** \brief  ReSIDfp 6581 cutoff DAC 2R/R ratio ("kink") slider and label */
static GtkWidget *dac6581;
static GtkWidget *dac6581label;

/** \brief  ReSIDfp 6581 snake resistor and op-amp gain sliders and labels */
static GtkWidget *snake6581;
static GtkWidget *snake6581label;
static GtkWidget *opamp6581;
static GtkWidget *opamp6581label;
static GtkWidget *resq6581;
static GtkWidget *wofs6581;
static GtkWidget *resq6581label;
static GtkWidget *wofs6581label;

/** \brief  ReSIDfp resonance strength slider and label (both models) */
static GtkWidget *resstrength;
static GtkWidget *resstrengthlabel;

/** \brief  ReSIDfp 8580 filter curve slider */
static GtkWidget *curve8580;

/** \brief  ReSIDfp combined waveform strength slider */
static GtkWidget *combinedstrength;

/** \brief  ReSIDfp 6581 filter range label */
static GtkWidget *range6581label;

/** \brief  ReSIDfp 6581 filter curve label */
static GtkWidget *curve6581label;

/** \brief  ReSIDfp 8580 filter curve label */
static GtkWidget *curve8580label;

/** \brief  ReSIDfp combined waveform strength label */
static GtkWidget *combinedstrengthlabel;

/** \brief  ReSIDfp filter capacitor C1 / C2 deviation sliders */
static GtkWidget *capc1;
static GtkWidget *capc2;

/** \brief  ReSIDfp filter capacitor C1 / C2 labels */
static GtkWidget *capc1label;
static GtkWidget *capc2label;

#endif

/** \brief  CSS provider for labels
 */
static GtkCssProvider *label_css_provider;

/** \brief  CSS provider for scales (sliders)
 */
static GtkCssProvider *scale_css_provider;



/** \brief  Depending on what SID type is being used, show the right widgets
 */
void mixer_widget_sid_type_changed(void)
{
#ifdef HAVE_RESID
# ifdef HAVE_NEW_8580_FILTER
#  define FILTER_8580 TRUE
# else
#  define FILTER_8580 FALSE
# endif

    int model  = 0;
    int engine = 0;

    if (machine_class == VICE_MACHINE_VSID) {
        /* VSID has its own mechanism to toggle SID models and their widgets */
        return;
    }

    resources_get_int("SidModel",  &model);
    resources_get_int("SidEngine", &engine);

#ifdef HAVE_RESID
    if (engine != SID_ENGINE_RESID) {
        gtk_widget_hide(passband6581label);
        gtk_widget_hide(gain6581label);
        gtk_widget_hide(bias6581label);
        gtk_widget_hide(passband8580label);
        gtk_widget_hide(gain8580label);
        gtk_widget_hide(bias8580label);

        gtk_widget_hide(passband6581);
        gtk_widget_hide(gain6581);
        gtk_widget_hide(bias6581);
        gtk_widget_hide(passband8580);
        gtk_widget_hide(gain8580);
        gtk_widget_hide(bias8580);
    }
#endif
#ifdef HAVE_RESIDFP
    if (engine != SID_ENGINE_RESIDFP) {
        gtk_widget_hide(curve6581label);
        gtk_widget_hide(curve6581);
        gtk_widget_hide(range6581label);
        gtk_widget_hide(range6581);
        gtk_widget_hide(dac6581label);
        gtk_widget_hide(dac6581);
        gtk_widget_hide(snake6581label);
        gtk_widget_hide(snake6581);
        gtk_widget_hide(opamp6581label);
        gtk_widget_hide(opamp6581);
        gtk_widget_hide(resq6581label);
        gtk_widget_hide(wofs6581label);
        gtk_widget_hide(resq6581);
        gtk_widget_hide(wofs6581);
        gtk_widget_hide(resstrengthlabel);
        gtk_widget_hide(resstrength);
        gtk_widget_hide(curve8580label);
        gtk_widget_hide(curve8580);
        gtk_widget_hide(combinedstrengthlabel);
        gtk_widget_hide(combinedstrength);
        gtk_widget_hide(capc1label);
        gtk_widget_hide(capc1);
        gtk_widget_hide(capc2label);
        gtk_widget_hide(capc2);
    }
#endif

    if (engine == SID_ENGINE_RESIDFP) {
#ifdef HAVE_RESIDFP
        if ((model == SID_MODEL_8580) ||
            (model == SID_MODEL_8580D)) {
            gtk_widget_show(curve8580label);
            gtk_widget_show(curve8580);
            gtk_widget_hide(curve6581label);
            gtk_widget_hide(curve6581);
            gtk_widget_hide(range6581label);
            gtk_widget_hide(range6581);
            gtk_widget_hide(dac6581label);
            gtk_widget_hide(dac6581);
            gtk_widget_hide(snake6581label);
            gtk_widget_hide(snake6581);
            gtk_widget_hide(opamp6581label);
            gtk_widget_hide(opamp6581);
            gtk_widget_hide(resq6581label);
            gtk_widget_hide(wofs6581label);
            gtk_widget_hide(resq6581);
            gtk_widget_hide(wofs6581);
        } else {
            gtk_widget_show(curve6581label);
            gtk_widget_show(curve6581);
            gtk_widget_show(range6581label);
            gtk_widget_show(range6581);
            gtk_widget_show(dac6581label);
            gtk_widget_show(dac6581);
            gtk_widget_show(snake6581label);
            gtk_widget_show(snake6581);
            gtk_widget_show(opamp6581label);
            gtk_widget_show(opamp6581);
            gtk_widget_show(resq6581label);
            gtk_widget_show(wofs6581label);
            gtk_widget_show(resq6581);
            gtk_widget_show(wofs6581);
            gtk_widget_hide(curve8580label);
            gtk_widget_hide(curve8580);
        }
        gtk_widget_show(combinedstrengthlabel);
        gtk_widget_show(combinedstrength);
        gtk_widget_show(resstrengthlabel);
        gtk_widget_show(resstrength);
        gtk_widget_show(capc1label);
        gtk_widget_show(capc1);
        gtk_widget_show(capc2label);
        gtk_widget_show(capc2);
#endif
    } else if (engine == SID_ENGINE_RESID) {
#ifdef HAVE_RESID
        if ((model == SID_MODEL_8580) ||
            (model == SID_MODEL_8580D)) {
            gtk_widget_show(passband8580);
            gtk_widget_show(gain8580);
            gtk_widget_show(bias8580);
            gtk_widget_show(passband8580label);
            gtk_widget_show(gain8580label);
            gtk_widget_show(bias8580label);
        } else {
            gtk_widget_show(passband6581);
            gtk_widget_show(gain6581);
            gtk_widget_show(bias6581);
            gtk_widget_show(passband6581label);
            gtk_widget_show(gain6581label);
            gtk_widget_show(bias6581label);
        }
#endif
    }

    if (engine == SID_ENGINE_FASTSID) {
#ifdef HAVE_RESID
        gtk_widget_set_sensitive(passband6581, FALSE);
        gtk_widget_set_sensitive(gain6581,     FALSE);
        gtk_widget_set_sensitive(bias6581,     FALSE);
        gtk_widget_set_sensitive(passband8580, FALSE);
        gtk_widget_set_sensitive(gain8580,     FALSE);
        gtk_widget_set_sensitive(bias8580,     FALSE);
#endif
#ifdef HAVE_RESIDFP
        gtk_widget_set_sensitive(curve8580, FALSE);
        gtk_widget_set_sensitive(curve6581, FALSE);
        gtk_widget_set_sensitive(range6581, FALSE);
        gtk_widget_set_sensitive(dac6581, FALSE);
        gtk_widget_set_sensitive(snake6581, FALSE);
        gtk_widget_set_sensitive(opamp6581, FALSE);
        gtk_widget_set_sensitive(resq6581, FALSE);
        gtk_widget_set_sensitive(wofs6581, FALSE);
        gtk_widget_set_sensitive(resstrength, FALSE);
        gtk_widget_set_sensitive(capc1, FALSE);
        gtk_widget_set_sensitive(capc2, FALSE);
#endif
    }

    if (engine == SID_ENGINE_RESID) {
#ifdef HAVE_RESID
        gtk_widget_set_sensitive(passband6581, TRUE);
        gtk_widget_set_sensitive(gain6581,     TRUE);
        gtk_widget_set_sensitive(bias6581,     TRUE);
        /* enable/disable 8580 filter controls based on --enable-new8580filter */
        gtk_widget_set_sensitive(passband8580, FILTER_8580);
        gtk_widget_set_sensitive(gain8580,     FILTER_8580);
        gtk_widget_set_sensitive(bias8580,     FILTER_8580);
#endif
#ifdef HAVE_RESIDFP
        gtk_widget_set_sensitive(curve8580, FALSE);
        gtk_widget_set_sensitive(curve6581, FALSE);
        gtk_widget_set_sensitive(range6581, FALSE);
        gtk_widget_set_sensitive(dac6581, FALSE);
        gtk_widget_set_sensitive(snake6581, FALSE);
        gtk_widget_set_sensitive(opamp6581, FALSE);
        gtk_widget_set_sensitive(resq6581, FALSE);
        gtk_widget_set_sensitive(wofs6581, FALSE);
        gtk_widget_set_sensitive(resstrength, FALSE);
        gtk_widget_set_sensitive(capc1, FALSE);
        gtk_widget_set_sensitive(capc2, FALSE);
#endif
    }

    if (engine == SID_ENGINE_RESIDFP) {
#ifdef HAVE_RESID
        gtk_widget_set_sensitive(passband6581, FALSE);
        gtk_widget_set_sensitive(gain6581,     FALSE);
        gtk_widget_set_sensitive(bias6581,     FALSE);
        gtk_widget_set_sensitive(passband8580, FALSE);
        gtk_widget_set_sensitive(gain8580,     FALSE);
        gtk_widget_set_sensitive(bias8580,     FALSE);
#endif
#ifdef HAVE_RESIDFP
        gtk_widget_set_sensitive(curve8580, TRUE);
        gtk_widget_set_sensitive(curve6581, TRUE);
        gtk_widget_set_sensitive(range6581, TRUE);
        gtk_widget_set_sensitive(dac6581, TRUE);
        gtk_widget_set_sensitive(snake6581, TRUE);
        gtk_widget_set_sensitive(opamp6581, TRUE);
        gtk_widget_set_sensitive(resq6581, TRUE);
        gtk_widget_set_sensitive(wofs6581, TRUE);
        gtk_widget_set_sensitive(resstrength, TRUE);
        gtk_widget_set_sensitive(capc1, TRUE);
        gtk_widget_set_sensitive(capc2, TRUE);
#endif
    }
# undef FILTER_8580
#endif  /* HAVE_RESID */
}

/** \brief  Handler for the 'clicked' event of the reset button
 *
 * Resets the slider to when the widget was created.
 *
 * \param[in]   widget  button (unused)
 * \param[in]   data    extra event data (unused)
 */
static void on_reset_clicked(GtkWidget *widget, gpointer data)
{
    int value = 0;
#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
    int model = 0;
#endif
    int engine = 0;

    mixer_widget_sid_type_changed();
    resources_get_default_value("SoundVolume", &value);
    gtk_range_set_value(GTK_RANGE(volume), (gdouble)value);
    if (lowpass) {
        resources_get_default_value("CB2Lowpass", &value);
        vice_gtk3_resource_exp_range_set_value(GTK_RANGE(lowpass), (gdouble)value);
    }

    resources_get_int("SidEngine", &engine);
#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
    resources_get_int("SidModel", &model);
#endif

#ifdef HAVE_RESID
    if ((model == SID_MODEL_8580) || (model == SID_MODEL_8580D)) {
        vice_gtk3_resource_scale_custom_factory(passband8580);
        vice_gtk3_resource_scale_custom_factory(gain8580);
        vice_gtk3_resource_scale_custom_factory(bias8580);
    } else if (model == SID_MODEL_6581) {
        vice_gtk3_resource_scale_custom_factory(passband6581);
        vice_gtk3_resource_scale_custom_factory(gain6581);
        vice_gtk3_resource_scale_custom_factory(bias6581);
    }
#endif
#ifdef HAVE_RESIDFP
    if ((model == SID_MODEL_8580) || (model == SID_MODEL_8580D)) {
        vice_gtk3_resource_scale_custom_factory(curve8580);
    } else if (model == SID_MODEL_6581) {
        vice_gtk3_resource_scale_custom_factory(curve6581);
        vice_gtk3_resource_scale_custom_factory(range6581);
        vice_gtk3_resource_scale_custom_factory(dac6581);
        vice_gtk3_resource_scale_custom_factory(snake6581);
        vice_gtk3_resource_scale_custom_factory(opamp6581);
        vice_gtk3_resource_scale_custom_factory(resq6581);
        vice_gtk3_resource_scale_custom_factory(wofs6581);
    }
    if (engine == SID_ENGINE_RESIDFP) {
        vice_gtk3_resource_scale_custom_factory(resstrength);
        vice_gtk3_resource_scale_custom_factory(capc1);
        vice_gtk3_resource_scale_custom_factory(capc2);
    }
#endif
}


/** \brief  Create a horizontally aligned label
 *
 * \param[in]   text        text for the label
 * \param[in]   minimal     use CSS to reduce size of use as statusbar widget
 * \param[in]   alignment   label alignment (see `GtkAlingn` enum`)
 *
 * \return  GtkLabel
 */
static GtkWidget *create_label(const char *text,
                               gboolean minimal,
                               GtkAlign alignment)
{
    GtkWidget *label;

    label = gtk_label_new(text);
    gtk_widget_set_halign(label, alignment);

    if (minimal) {
        vice_gtk3_css_provider_add(label, label_css_provider);
    }
    return label;
}


/** \brief  Create a customized GtkScale for \a resource
 *
 * \param[in]   resource    resource name
 * \param[in]   low         lower bound
 * \param[in]   high        upper bound
 * \param[in]   reslow      resource lower bound
 * \param[in]   reshigh     resource upper bound
 * \param[in]   step        step used to increase/decrease slider value
 * \param[in]   minimal     reduce slider size to be used in the statusbar
 *
 * \return  GtkScale
 */
static GtkWidget *create_slider(
        const char *resource,
        const char *resfmt,
        double low, double high,
        int reslow, int reshigh, float step,
        gboolean minimal)
{
    GtkWidget *scale;

    scale = vice_gtk3_resource_scale_custom_new_printf("%s",
                                                       GTK_ORIENTATION_HORIZONTAL,
                                                       reslow,
                                                       reshigh,
                                                       low,
                                                       high,
                                                       step,
                                                       resfmt,
                                                       resource);
    gtk_widget_set_hexpand(scale, TRUE);
    gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
    /* vice_gtk3_resource_scale_int_set_marks(scale, step); */

    if (minimal) {
        /* use CSS to make sliders use less space */
        vice_gtk3_css_provider_add(scale, scale_css_provider);
    }

    /*    gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE); */

    return scale;
}

/** \brief  Create an exponential GtkScale for \a resource
 *
 * \param[in]   resource    resource name without the video \a chip name prefix
 * \param[in]   power       exponent
 * \param[in]   low         lower bound
 * \param[in]   high        upper bound
 * \param[in]   step        step used to increase/decrease slider value
 * \param[in]   minimal     reduce slider size to be used in the statusbar
 *
 * \return  GtkScale
 */
static GtkWidget *create_exp_slider(
        const char *resource,
        double power,
        int low, int high, int step,
        gboolean minimal)
{
    GtkWidget *scale;

    scale = vice_gtk3_resource_scale_exp_new(resource,
            GTK_ORIENTATION_HORIZONTAL, power, low, high, step, "%d");
    gtk_widget_set_hexpand(scale, TRUE);
    gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
    /* vice_gtk3_resource_scale_int_set_marks(scale, step); */

    if (minimal) {
        /* use CSS to make sliders use less space */
        vice_gtk3_css_provider_add(scale, scale_css_provider);
    }

    /*    gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE); */
    return scale;
}

/* Commented out for now, the idea here is to allow more fine-grained control
 * over ReSID filter resources, which is still a TODO
 */
#if 0
static GtkWidget *create_spin(
        const char *resource,
        int low, int high, int step)
{
    GtkWidget *spin;

    spin = vice_gtk3_resource_spin_int_new(resource, low, high, step);
    return spin;
}
#endif


/** \brief  Create slider for main volume
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_volume_widget(gboolean minimal)
{
    return create_slider("SoundVolume", "%3.0f%%", 0, MASTER_VOLUME_MAX, 0, MASTER_VOLUME_MAX, 1, minimal);
}


/** \brief  Create slider for CB2 low pass filter
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_lowpass_widget(gboolean minimal)
{
    /*
     * 3.8118 is chosen so that the default setting of 16000
     * (1/3 of the full range) is at 75% on the slider:
     * (0.75)^3.8118 ~ 0.33.
     */
    return create_exp_slider("CB2Lowpass", 3.81184, 1, 48000, 1000, minimal);
}


#ifdef HAVE_RESID

/** \brief  Create slider for ReSID passband
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_passband6581_widget(gboolean minimal)
{
    return create_slider("SidResidPassBand", "%3.0f%%",
                         RESID_6581_PASSBAND_MIN, RESID_6581_PASSBAND_MAX,
                         RESID_6581_PASSBAND_MIN, RESID_6581_PASSBAND_MAX, 1, minimal);
}


/** \brief  Create slider for ReSID gain
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_gain6581_widget(gboolean minimal)
{
    return create_slider("SidResidGain", "%3.0f%%",
                         RESID_6581_FILTER_GAIN_MIN, RESID_6581_FILTER_GAIN_MAX,
                         RESID_6581_FILTER_GAIN_MIN, RESID_6581_FILTER_GAIN_MAX, 1, minimal);
}


/** \brief  Create slider for ReSID filter bias
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_bias6581_widget(gboolean minimal)
{
    return create_slider("SidResidFilterBias", "%+1.2fmV",
                         (RESID_6581_FILTER_BIAS_MIN / RESID_6581_FILTER_BIAS_ONE),
                         (RESID_6581_FILTER_BIAS_MAX / RESID_6581_FILTER_BIAS_ONE),
                         RESID_6581_FILTER_BIAS_MIN, RESID_6581_FILTER_BIAS_MAX, 0.01f, minimal);
}

/** \brief  Create slider for ReSID 8580 passband
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_passband8580_widget(gboolean minimal)
{
    return create_slider("SidResid8580PassBand", "%3.0f%%",
                         RESID_8580_PASSBAND_MIN, RESID_8580_PASSBAND_MAX,
                         RESID_8580_PASSBAND_MIN, RESID_8580_PASSBAND_MAX, 1, minimal);
}


/** \brief  Create slider for ReSID 8580 gain
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_gain8580_widget(gboolean minimal)
{
    return create_slider("SidResid8580Gain", "%3.0f%%",
                         RESID_8580_FILTER_GAIN_MIN, RESID_8580_FILTER_GAIN_MAX,
                         RESID_8580_FILTER_GAIN_MIN, RESID_8580_FILTER_GAIN_MAX, 1, minimal);
}


/** \brief  Create slider for ReSID 8580 filter bias
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_bias8580_widget(gboolean minimal)
{
    return create_slider("SidResid8580FilterBias", "%+1.2fmV",
                         (RESID_8580_FILTER_BIAS_MIN / RESID_8580_FILTER_BIAS_ONE),
                         (RESID_8580_FILTER_BIAS_MAX / RESID_8580_FILTER_BIAS_ONE),
                         RESID_8580_FILTER_BIAS_MIN, RESID_8580_FILTER_BIAS_MAX, 0.01f, minimal);
}
#endif  /* ifdef HAVE_RESID */

#ifdef HAVE_RESIDFP

/** \brief  Create slider for ReSIDfp 8580 filter curve
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_curve8580fp_widget(gboolean minimal)
{
    return create_slider("SidResid8580FilterCurve", "%1.2f",
                         RESIDFP_8580_FILTER_CURVE_MIN / RESIDFP_8580_FILTER_CURVE_ONE,
                         RESIDFP_8580_FILTER_CURVE_MAX / RESIDFP_8580_FILTER_CURVE_ONE,
                         RESIDFP_8580_FILTER_CURVE_MIN, RESIDFP_8580_FILTER_CURVE_MAX, 0.01f, minimal);
}

/** \brief  Create slider for ReSIDfp 6581 filter curve
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_curve6581fp_widget(gboolean minimal)
{
    return create_slider("SidResid6581FilterCurve", "%1.2f",
                         RESIDFP_6581_FILTER_CURVE_MIN / RESIDFP_6581_FILTER_CURVE_ONE,
                         RESIDFP_6581_FILTER_CURVE_MAX / RESIDFP_6581_FILTER_CURVE_ONE,
                         RESIDFP_6581_FILTER_CURVE_MIN, RESIDFP_6581_FILTER_CURVE_MAX, 0.01f, minimal);
}

/** \brief  Create slider for ReSIDfp 6581 filter range
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_range6581fp_widget(gboolean minimal)
{
    return create_slider("SidResid6581FilterRange", "%1.2f",
                         RESIDFP_6581_FILTER_RANGE_MIN / RESIDFP_6581_FILTER_RANGE_ONE,
                         RESIDFP_6581_FILTER_RANGE_MAX / RESIDFP_6581_FILTER_RANGE_ONE,
                         RESIDFP_6581_FILTER_RANGE_MIN, RESIDFP_6581_FILTER_RANGE_MAX, 0.01f, minimal);
}

/** \brief  Create slider for ReSIDfp combined waveform strength
 *
 * \param[in]   minimal resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_combined_waveform_strength_widget(gboolean minimal)
{
    return create_slider("SidResidCombinedWaveformStrength", "%1.0f",
                         RESIDFP_COMBINED_WAVEFORM_STRENGTH_MIN / RESIDFP_COMBINED_WAVEFORM_STRENGTH_ONE,
                         RESIDFP_COMBINED_WAVEFORM_STRENGTH_MAX / RESIDFP_COMBINED_WAVEFORM_STRENGTH_ONE,
                         RESIDFP_COMBINED_WAVEFORM_STRENGTH_MIN, RESIDFP_COMBINED_WAVEFORM_STRENGTH_MAX, 1.0f, minimal);
}

/** \brief  Create slider for a reSIDfp filter capacitor (C1 or C2)
 *
 * Deviation from the nominal value in percent, applied while playing.
 *
 * \param[in]   resource    "SidResidFilterC1" or "SidResidFilterC2"
 * \param[in]   minimal     resize slider to minimal size
 *
 * \return  GtkScale
 */
static GtkWidget *create_filter_cap_widget(const char *resource, gboolean minimal)
{
    GtkWidget *scale;

    scale = create_slider(resource, "%+5.1f%%",
                          RESIDFP_FILTER_CAP_MIN / RESIDFP_FILTER_CAP_ONE,
                          RESIDFP_FILTER_CAP_MAX / RESIDFP_FILTER_CAP_ONE,
                          RESIDFP_FILTER_CAP_MIN, RESIDFP_FILTER_CAP_MAX, 0.1f, minimal);
    gtk_scale_add_mark(GTK_SCALE(scale), -10.0, GTK_POS_BOTTOM, NULL);
    gtk_scale_add_mark(GTK_SCALE(scale),   0.0, GTK_POS_BOTTOM, NULL);
    gtk_scale_add_mark(GTK_SCALE(scale),  10.0, GTK_POS_BOTTOM, NULL);
    return scale;
}
#endif  /* ifdef HAVE_RESIDFP */


/** \brief  Create mixer widget
 *
 * \param[in]   minimal     minimize side of sliders and labels
 * \param[in]   alignment   alignment of labels
 *
 * \return  GtkGrid
 *
 */
GtkWidget *mixer_widget_create(gboolean minimal, GtkAlign alignment)
{
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *button;
    int row = 0;
    int model = 0;
#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
    gboolean sid_present = TRUE;
    int tmp;

    if (machine_class == VICE_MACHINE_PET
            || machine_class == VICE_MACHINE_VIC20
            || machine_class == VICE_MACHINE_PLUS4) {
        /* check for presence of SidCart */
        if (resources_get_int("SidCart", &tmp) < 0) {
            log_error(LOG_DEFAULT,
                    "failed to get value for resource SidCart, bailing!");
            return NULL;
        }
        sid_present = (gboolean)tmp;
    }
#endif

    grid = vice_gtk3_grid_new_spaced(16, 0);
    gtk_widget_set_margin_start(grid, 8);
    gtk_widget_set_margin_end(grid, 8);
    gtk_widget_set_hexpand(grid, TRUE);

    /* create reusable CSS providers */
    label_css_provider = vice_gtk3_css_provider_new(LABEL_CSS);
    if (label_css_provider == NULL) {
        return NULL;
    }
    scale_css_provider = vice_gtk3_css_provider_new(SLIDER_CSS);
    if (scale_css_provider == NULL) {
        return NULL;
    }

    if (minimal) {
        /*
         * 'minimal' is used when this widget is used under the statusbar,
         * in which case we add a label to make the difference between the
         * CRT and the mixer controls more clear
         */
        label = gtk_label_new(NULL);
        gtk_label_set_markup(GTK_LABEL(label),
                "<b><small>Mixer settings</small></b>");
        gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
        gtk_widget_set_halign(label, GTK_ALIGN_START);
    }


    button = gtk_button_new_with_label("Reset");
    gtk_grid_attach(GTK_GRID(grid), button, 1, 0, 1, 1);
    gtk_widget_set_halign(button, GTK_ALIGN_END);
    gtk_widget_set_hexpand(button, FALSE);
    g_signal_connect(button, "clicked", G_CALLBACK(on_reset_clicked), NULL);
    row++;

    label = create_label("Volume", minimal, alignment);
    volume = create_volume_widget(minimal);
    gtk_widget_set_hexpand(volume, TRUE);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), volume, 1,row, 1, 1);
    row++;

    /* Only make this slider when the resource is available, i.e. on PETs */
    if (resources_query_type("CB2Lowpass") == RES_INTEGER) {
        label = create_label("CB2 Low Pass", minimal, alignment);
        lowpass = create_lowpass_widget(minimal);
        gtk_widget_set_hexpand(lowpass, TRUE);
        gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), lowpass, 1,row, 1, 1);
        row++;
    } else {
        lowpass = NULL;
    }

    if (resources_get_int("SidModel", &model) < 0) {
        log_error(LOG_DEFAULT, "failed to get SidModel resource");
        return NULL;
    }

#ifdef HAVE_RESID
    /*
     * 6581 ReSID resources
     */

    passband6581label = create_label("ReSID 6581 Passband", minimal, alignment);
    passband6581 = create_passband6581_widget(minimal);
    gtk_widget_set_sensitive(passband6581, sid_present);
    gtk_widget_set_hexpand(passband6581, TRUE);
    gtk_grid_attach(GTK_GRID(grid), passband6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), passband6581, 1, row, 1, 1);
    row++;

    gain6581label = create_label("ReSID 6581 Gain", minimal, alignment);
    gain6581 = create_gain6581_widget(minimal);
    gtk_widget_set_sensitive(gain6581, sid_present);
    gtk_widget_set_hexpand(gain6581, TRUE);
    gtk_grid_attach(GTK_GRID(grid), gain6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gain6581, 1, row, 1, 1);
    row++;

    bias6581label = create_label("ReSID 6581 Filter Bias", minimal, alignment);
    bias6581 = create_bias6581_widget(minimal);
    gtk_widget_set_hexpand(bias6581, TRUE);
    gtk_widget_set_sensitive(bias6581, sid_present);
    gtk_grid_attach(GTK_GRID(grid), bias6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), bias6581, 1, row, 1, 1);
    row++;

    /*
     * 8580 ReSID resources
     */

    passband8580label = create_label("ReSID 8580 Passband", minimal, alignment);
    passband8580 = create_passband8580_widget(minimal);
    gtk_widget_set_sensitive(passband8580, sid_present);
    gtk_widget_set_hexpand(passband8580, TRUE);
    gtk_grid_attach(GTK_GRID(grid), passband8580label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), passband8580, 1, row, 1, 1);
    row++;

    gain8580label = create_label("ReSID 8580 Gain", minimal, alignment);
    gain8580 = create_gain8580_widget(minimal);
    gtk_widget_set_sensitive(gain8580, sid_present);
    gtk_widget_set_hexpand(gain8580, TRUE);
    gtk_grid_attach(GTK_GRID(grid), gain8580label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gain8580, 1, row, 1, 1);
    row++;

    bias8580label = create_label("ReSID 8580 Filter Bias", minimal, alignment);
    bias8580 = create_bias8580_widget(minimal);
    gtk_widget_set_hexpand(bias8580, TRUE);
    gtk_widget_set_sensitive(bias8580, sid_present);
    gtk_grid_attach(GTK_GRID(grid), bias8580label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), bias8580, 1, row, 1, 1);
    row++;
#endif

#if defined(HAVE_RESIDFP)
    /*
     * 6581 ReSIDfp resources
     */

    curve6581label = create_label("reSIDfp-grue 6581 Filter curve", minimal, alignment);
    curve6581 = create_curve6581fp_widget(minimal);
    gtk_widget_set_sensitive(curve6581, sid_present);
    gtk_widget_set_hexpand(curve6581, TRUE);
    gtk_grid_attach(GTK_GRID(grid), curve6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), curve6581, 1, row, 1, 1);
    row++;

    range6581label = create_label("reSIDfp-grue 6581 Filter range", minimal, alignment);
    range6581 = create_range6581fp_widget(minimal);
    gtk_widget_set_sensitive(curve6581, sid_present);
    gtk_widget_set_hexpand(curve6581, TRUE);
    gtk_grid_attach(GTK_GRID(grid), range6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), range6581, 1, row, 1, 1);
    row++;

    dac6581label = create_label("reSIDfp-grue 6581 DAC kink (2R/R)", minimal, alignment);
    dac6581 = create_slider("SidResid6581DacRatio", "%1.3f",
                            (double)RESIDFP_6581_DAC_RATIO_MIN / RESIDFP_6581_DAC_RATIO_ONE,
                            (double)RESIDFP_6581_DAC_RATIO_MAX / RESIDFP_6581_DAC_RATIO_ONE,
                            RESIDFP_6581_DAC_RATIO_MIN, RESIDFP_6581_DAC_RATIO_MAX, 0.005f, minimal);
    gtk_widget_set_sensitive(dac6581, sid_present);
    gtk_widget_set_tooltip_text(dac6581,
            "2R/R ratio of the 6581 cutoff DAC. 2.000 is an ideal, smooth DAC;"
            " higher values deepen the cutoff drops at FC 256, 512 and 1024"
            " (2.200 is the reSIDfp default). Applies while playing.");
    gtk_grid_attach(GTK_GRID(grid), dac6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), dac6581, 1, row, 1, 1);
    row++;

    snake6581label = create_label("reSIDfp-grue 6581 snake resistor", minimal, alignment);
    snake6581 = create_slider("SidResid6581Snake", "\xc3\x97%1.2f",
                              (double)RESIDFP_6581_SNAKE_MIN / RESIDFP_6581_SNAKE_ONE,
                              (double)RESIDFP_6581_SNAKE_MAX / RESIDFP_6581_SNAKE_ONE,
                              RESIDFP_6581_SNAKE_MIN, RESIDFP_6581_SNAKE_MAX, 0.01f, minimal);
    gtk_widget_set_sensitive(snake6581, sid_present);
    gtk_widget_set_tooltip_text(snake6581,
            "Width of the 6581 snake transistor (the fixed resistor beside the cutoff"
            " transistor), relative to nominal. Higher = higher minimum cutoff; the"
            " top of the curve barely moves. Applies while playing.");
    gtk_grid_attach(GTK_GRID(grid), snake6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), snake6581, 1, row, 1, 1);
    row++;

    opamp6581label = create_label("reSIDfp-grue 6581 op-amp gain", minimal, alignment);
    opamp6581 = create_slider("SidResid6581OpampGain", "\xc3\x97%1.2f",
                              (double)RESIDFP_6581_OPAMP_GAIN_MIN / RESIDFP_6581_OPAMP_GAIN_ONE,
                              (double)RESIDFP_6581_OPAMP_GAIN_MAX / RESIDFP_6581_OPAMP_GAIN_ONE,
                              RESIDFP_6581_OPAMP_GAIN_MIN, RESIDFP_6581_OPAMP_GAIN_MAX, 0.01f, minimal);
    gtk_widget_set_sensitive(opamp6581, sid_present);
    gtk_widget_set_tooltip_text(opamp6581,
            "Gain of the 6581's NMOS op-amps. Higher = stronger resonance (also at"
            " resonance 15) and a different distortion, but also a higher cutoff"
            " (about x2 at 2.00). Applied when the slider stops moving.");
    gtk_grid_attach(GTK_GRID(grid), opamp6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), opamp6581, 1, row, 1, 1);
    row++;

    resq6581label = create_label("reSIDfp-grue 6581 resonance Q", minimal, alignment);
    resq6581 = create_slider("SidResid6581ResonanceQ", "\xc3\x97%1.2f",
                             (double)RESIDFP_6581_RESONANCE_Q_MIN / RESIDFP_6581_RESONANCE_Q_ONE,
                             (double)RESIDFP_6581_RESONANCE_Q_MAX / RESIDFP_6581_RESONANCE_Q_ONE,
                             RESIDFP_6581_RESONANCE_Q_MIN, RESIDFP_6581_RESONANCE_Q_MAX, 0.01f, minimal);
    gtk_widget_set_sensitive(resq6581, sid_present);
    gtk_widget_set_tooltip_text(resq6581,
            "Scales the 6581 filter Q at every resonance value, 15 included,"
            " without moving the cutoff. Applies while playing.");
    gtk_grid_attach(GTK_GRID(grid), resq6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), resq6581, 1, row, 1, 1);
    row++;

    wofs6581label = create_label("reSIDfp-grue 6581 wave offset", minimal, alignment);
    wofs6581 = create_slider("SidResid6581WaveOffset", "%.0f",
                             RESIDFP_6581_WAVE_OFFSET_MIN, RESIDFP_6581_WAVE_OFFSET_MAX,
                             RESIDFP_6581_WAVE_OFFSET_MIN, RESIDFP_6581_WAVE_OFFSET_MAX, 1.0f, minimal);
    gtk_widget_set_sensitive(wofs6581, sid_present);
    gtk_widget_set_tooltip_text(wofs6581,
            "Zero level of the 6581 waveform DAC (896 default): the DC level"
            " of the voices into the filter and mixer. Changes the filter"
            " distortion and the volume register click level. Applies while playing.");
    gtk_grid_attach(GTK_GRID(grid), wofs6581label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), wofs6581, 1, row, 1, 1);
    row++;

    /*
     * 8580 ReSIDfp resources
     */

    curve8580label = create_label("reSIDfp-grue 8580 Filter curve", minimal, alignment);
    curve8580 = create_curve8580fp_widget(minimal);
    gtk_widget_set_sensitive(curve8580, sid_present);
    gtk_widget_set_hexpand(curve8580, TRUE);
    gtk_grid_attach(GTK_GRID(grid), curve8580label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), curve8580, 1, row, 1, 1);
    row++;

    combinedstrengthlabel = create_label("reSIDfp-grue combined waveform strength", minimal, alignment);
    combinedstrength = create_combined_waveform_strength_widget(minimal);
    gtk_widget_set_sensitive(combinedstrength, sid_present);
    gtk_widget_set_hexpand(combinedstrength, TRUE);
    gtk_grid_attach(GTK_GRID(grid), combinedstrengthlabel, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), combinedstrength, 1, row, 1, 1);
    row++;

    resstrengthlabel = create_label("reSIDfp-grue resonance strength", minimal, alignment);
    resstrength = create_slider("SidResidResonanceStrength", "\xc3\x97%1.2f",
                                (double)RESIDFP_RESONANCE_STRENGTH_MIN / RESIDFP_RESONANCE_STRENGTH_ONE,
                                (double)RESIDFP_RESONANCE_STRENGTH_MAX / RESIDFP_RESONANCE_STRENGTH_ONE,
                                RESIDFP_RESONANCE_STRENGTH_MIN, RESIDFP_RESONANCE_STRENGTH_MAX,
                                0.01f, minimal);
    gtk_widget_set_sensitive(resstrength, sid_present);
    gtk_widget_set_tooltip_text(resstrength,
            "Multiplies the filter's Q (x2.00 = double). Fully on the 8580; on the"
            " 6581 below resonance 15. Applied when the slider stops moving.");
    gtk_grid_attach(GTK_GRID(grid), resstrengthlabel, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), resstrength, 1, row, 1, 1);
    row++;

    /* filter capacitors, both models: C1*C2 moves the cutoff, C2/C1 the resonance */
    capc1label = create_label("reSIDfp-grue filter cap C1 (lowpass)", minimal, alignment);
    capc1 = create_filter_cap_widget("SidResidFilterC1", minimal);
    gtk_widget_set_sensitive(capc1, sid_present);
    gtk_widget_set_tooltip_text(capc1,
            "Deviation of CAP1 from its nominal value (10 % parts on real boards)."
            " Together with C2 it moves the cutoff. Applies while playing.");
    gtk_grid_attach(GTK_GRID(grid), capc1label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), capc1, 1, row, 1, 1);
    row++;

    capc2label = create_label("reSIDfp-grue filter cap C2 (bandpass)", minimal, alignment);
    capc2 = create_filter_cap_widget("SidResidFilterC2", minimal);
    gtk_widget_set_sensitive(capc2, sid_present);
    gtk_widget_set_tooltip_text(capc2,
            "Deviation of CAP2 from its nominal value. C2 larger than C1 gives"
            " more resonance, smaller gives less. Applies while playing.");
    gtk_grid_attach(GTK_GRID(grid), capc2label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), capc2, 1, row, 1, 1);
    row++;

#endif

    gtk_widget_show_all(grid);
    mixer_widget_sid_type_changed();
    return grid;
}
