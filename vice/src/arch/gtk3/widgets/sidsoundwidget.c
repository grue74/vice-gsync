/** \file   sidsoundwidget.c
 * \brief   Settings for SID emulation
 *
 * \author  Bas Wassink <b.wassink@ziggo.nl>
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
 */

/* Note: These only make sense with a Sid Cartridge attached for certain machines
 *
 * $VICERES SidEngine                   all
 * $VICERES SidStereo                   all
 * $VICERES SidResidSampling            all
 * $VICERES SidFilters                  all
 *
 * These are related to ReSID
 * $VICERES SidResidPassband            all
 * $VICERES SidResidGain                all
 * $VICERES SidResidFilterBias          all
 * $VICERES SidResid8580Passband        all
 * $VICERES SidResid8580Gain            all
 * $VICERES SidResid8580FilterBias      all
 *
 * These are related to ReSIDfp
 * $VICERES SidResid6581FilterCurve     all
 * $VICERES SidResid6581FilterBias      all
 * $VICERES SidResid6581OldCaps         all
 * $VICERES SidResid8580FilterCurve     all
 * $VICERES SidResidCombinedWaveformStrength     all
 * $VICERES SidResidFilterC1            all
 * $VICERES SidResidFilterC2            all
 * $VICERES SidResid6581DacRatio        all
 * $VICERES SidResid6581Snake           all
 * $VICERES SidResid6581OpampGain       all
 * $VICERES SidResid6581ResonanceQ      all
 * $VICERES SidResid6581WaveOffset      all
 * $VICERES SidResid6581VoiceRange      all
 * $VICERES SidResid6581SummerSpread    all
 * $VICERES SidResidResonanceStrength   all
 *
 * These are related to USBSID
 * $VICERES SidUSBSIDReadMode           all
 * $VICERES SidUSBSIDAudioMode          all
 * $VICERES SidUSBSIDDiffSize           all
 * $VICERES SidUSBSIDBufferSize         all
 * $VICERES SidUSBSIDBoards             all
 *
 * $VICERES Sid2AddressStart            all
 * $VICERES Sid3AddressStart            all
 *
 * $VICERES Sid4AddressStart            all
 * $VICERES Sid5AddressStart            all
 * $VICERES Sid6AddressStart            all
 * $VICERES Sid7AddressStart            all
 * $VICERES Sid8AddressStart            all
 * $VICERES Sid9AddressStart            all
 * $VICERES Sid10AddressStart            all
 * $VICERES SidPanning                  all
 * $VICERES SidPan                      all
 * $VICERES Sid2Pan                     all
 * $VICERES Sid3Pan                     all
 * $VICERES Sid4Pan                     all
 * $VICERES Sid5Pan                     all
 * $VICERES Sid6Pan                     all
 * $VICERES Sid7Pan                     all
 * $VICERES Sid8Pan                     all
 * $VICERES Sid9Pan                     all
 * $VICERES Sid10Pan                    all
 * $VICERES Sid2Model                   all
 * $VICERES Sid3Model                   all
 * $VICERES Sid4Model                   all
 * $VICERES Sid5Model                   all
 * $VICERES Sid6Model                   all
 * $VICERES Sid7Model                   all
 * $VICERES Sid8Model                   all
 * $VICERES Sid9Model                   all
 * $VICERES Sid10Model                  all
 */

#include "vice.h"
#include <gtk/gtk.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "machine.h"
#include "mixerwidget.h"
#include "resources.h"
#include "sid.h"
#include "sidenginemodelwidget.h"
#include "sound.h"
#include "unicodehelpers.h"
#ifdef HAVE_USBSID
#include "usbsid.h"
#endif
#include "vsidmixerwidget.h"
#include "vice_gtk3.h"

#include "sidfilterpresets.h"
#include "sidcurvewidget.h"
#include "sidsoundwidget.h"


/** \brief  CSS applied to scale to fix up value display
 *
 * Fixed width font to get proper alignment of the value display of the sliders,
 * slightly reduced font size to try to keep it roughly the same size as the
 * sans-serif fonts used in the Adwaita theme (on Gnome Shell anyway).
 */
#define SCALE_CSS \
    "scale value {\n" \
    "  font-family: monospace;\n" \
    "  font-size: 90%;\n" \
    "}"


#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
/** \brief  ReSID filter slider declaration
 */
typedef struct slider_s {
    const char *label;      /**< label text */
    const char *resource;   /**< resource name */
    const char *format;     /**< format string for Gtk.Scale::draw_value */
    double      min;        /**< scale minimum value */
    double      max;        /**< scale maximum value */
    int         resmin;     /**< resource minimum value */
    int         resmax;     /**< resource maximum value */
    float       step;       /**< scale stepping */
} slider_t;
#endif

#ifdef HAVE_RESID
/** \brief  ReSID filter sliders for 6581
 *
 * Extra leading space in format string is used to keep the slider knob from
 * touching the text.
 */
static const slider_t sliders_6581[] = {
    { "6581 passband", "SidResidPassband",       "%3.0f%%",
      RESID_6581_PASSBAND_MIN, RESID_6581_PASSBAND_MAX,
      RESID_6581_PASSBAND_MIN, RESID_6581_PASSBAND_MAX, 1 },
    { "6581 gain",     "SidResidGain",           "%3.0f%%",
      RESID_6581_FILTER_GAIN_MIN, RESID_6581_FILTER_GAIN_MAX,
      RESID_6581_FILTER_GAIN_MIN, RESID_6581_FILTER_GAIN_MAX, 1 },
    { "6581 bias",     "SidResidFilterBias",     "%+1.2fmV",
      (RESID_6581_FILTER_BIAS_MIN / RESID_6581_FILTER_BIAS_ONE),
      (RESID_6581_FILTER_BIAS_MAX / RESID_6581_FILTER_BIAS_ONE),
      RESID_6581_FILTER_BIAS_MIN, RESID_6581_FILTER_BIAS_MAX, 0.01f },
    { NULL,            NULL,                     NULL,          0,    0, 0,    0, 0 }
};

/** \brief  ReSID filter sliders for 8580 */
static const slider_t sliders_8580[] = {
    { "8580 passband", "SidResid8580Passband",   "%3.0f%%",
      RESID_8580_PASSBAND_MIN, RESID_8580_PASSBAND_MAX,
      RESID_8580_PASSBAND_MIN, RESID_8580_PASSBAND_MAX, 1 },
    { "8580 gain",     "SidResid8580Gain",       "%3.0f%%",
      RESID_8580_FILTER_GAIN_MIN, RESID_8580_FILTER_GAIN_MAX,
      RESID_8580_FILTER_GAIN_MIN, RESID_8580_FILTER_GAIN_MAX, 1 },
    { "8580 bias",     "SidResid8580FilterBias", "%+1.2fmV",
      (RESID_8580_FILTER_BIAS_MIN / RESID_8580_FILTER_BIAS_ONE),
      (RESID_8580_FILTER_BIAS_MAX / RESID_8580_FILTER_BIAS_ONE),
      RESID_8580_FILTER_BIAS_MIN, RESID_8580_FILTER_BIAS_MAX, 0.01f },
    { NULL,            NULL,                     NULL,          0,    0,0,    0,  0 }
};

/** \brief  Values for the "SidResidSampling" resource
 */
static const vice_gtk3_radiogroup_entry_t resid_sampling_modes[] = {
    { "Fast",            SID_RESID_SAMPLING_FAST },
    { "Interpolation",   SID_RESID_SAMPLING_INTERPOLATION },
    { "Resampling",      SID_RESID_SAMPLING_RESAMPLING },
    { "Fast resampling", SID_RESID_SAMPLING_FAST_RESAMPLING },
    { NULL,              -1 }
};
#endif

#ifdef HAVE_RESIDFP
/** \brief  ReSIDfp filter sliders for 6581
 *
 * Extra leading space in format string is used to keep the slider knob from
 * touching the text.
 */
static const slider_t fp_sliders_6581[] = {
    { "6581 filter curve", "SidResid6581FilterCurve",       "%1.2f",
      RESIDFP_6581_FILTER_CURVE_MIN / RESIDFP_6581_FILTER_CURVE_ONE,
      RESIDFP_6581_FILTER_CURVE_MAX / RESIDFP_6581_FILTER_CURVE_ONE,
      RESIDFP_6581_FILTER_CURVE_MIN, RESIDFP_6581_FILTER_CURVE_MAX, 0.01f },
    { "6581 filter range", "SidResid6581FilterRange",       "%1.2f",
      RESIDFP_6581_FILTER_RANGE_MIN / RESIDFP_6581_FILTER_RANGE_ONE,
      RESIDFP_6581_FILTER_RANGE_MAX / RESIDFP_6581_FILTER_RANGE_ONE,
      RESIDFP_6581_FILTER_RANGE_MIN, RESIDFP_6581_FILTER_RANGE_MAX, 0.01f },
    { "6581 DAC kink (2R/R)", "SidResid6581DacRatio",        "%1.3f",
      (double)RESIDFP_6581_DAC_RATIO_MIN / RESIDFP_6581_DAC_RATIO_ONE,
      (double)RESIDFP_6581_DAC_RATIO_MAX / RESIDFP_6581_DAC_RATIO_ONE,
      RESIDFP_6581_DAC_RATIO_MIN, RESIDFP_6581_DAC_RATIO_MAX, 0.005f },
    { "6581 snake resistor", "SidResid6581Snake",           "\xc3\x97%1.2f",
      (double)RESIDFP_6581_SNAKE_MIN / RESIDFP_6581_SNAKE_ONE,
      (double)RESIDFP_6581_SNAKE_MAX / RESIDFP_6581_SNAKE_ONE,
      RESIDFP_6581_SNAKE_MIN, RESIDFP_6581_SNAKE_MAX, 0.01f },
    { "6581 op-amp gain", "SidResid6581OpampGain",          "\xc3\x97%1.2f",
      (double)RESIDFP_6581_OPAMP_GAIN_MIN / RESIDFP_6581_OPAMP_GAIN_ONE,
      (double)RESIDFP_6581_OPAMP_GAIN_MAX / RESIDFP_6581_OPAMP_GAIN_ONE,
      RESIDFP_6581_OPAMP_GAIN_MIN, RESIDFP_6581_OPAMP_GAIN_MAX, 0.01f },
    { "6581 resonance Q", "SidResid6581ResonanceQ",          "\xc3\x97%1.2f",
      (double)RESIDFP_6581_RESONANCE_Q_MIN / RESIDFP_6581_RESONANCE_Q_ONE,
      (double)RESIDFP_6581_RESONANCE_Q_MAX / RESIDFP_6581_RESONANCE_Q_ONE,
      RESIDFP_6581_RESONANCE_Q_MIN, RESIDFP_6581_RESONANCE_Q_MAX, 0.01f },
    { "6581 wave offset", "SidResid6581WaveOffset",          "%.0f",
      RESIDFP_6581_WAVE_OFFSET_MIN, RESIDFP_6581_WAVE_OFFSET_MAX,
      RESIDFP_6581_WAVE_OFFSET_MIN, RESIDFP_6581_WAVE_OFFSET_MAX, 1.0f },
    { "6581 voice range", "SidResid6581VoiceRange",          "\xc3\x97%1.2f",
      (double)RESIDFP_6581_VOICE_RANGE_MIN / RESIDFP_6581_VOICE_RANGE_ONE,
      (double)RESIDFP_6581_VOICE_RANGE_MAX / RESIDFP_6581_VOICE_RANGE_ONE,
      RESIDFP_6581_VOICE_RANGE_MIN, RESIDFP_6581_VOICE_RANGE_MAX, 0.01f },
    { "6581 summer spread", "SidResid6581SummerSpread",      "%1.2f",
      (double)RESIDFP_6581_SUMMER_SPREAD_MIN / RESIDFP_6581_SUMMER_SPREAD_ONE,
      (double)RESIDFP_6581_SUMMER_SPREAD_MAX / RESIDFP_6581_SUMMER_SPREAD_ONE,
      RESIDFP_6581_SUMMER_SPREAD_MIN, RESIDFP_6581_SUMMER_SPREAD_MAX, 0.01f },
    { NULL,            NULL,                     NULL,          0,    0, 0,    0, 0 }
};

/** \brief  ReSIDfp filter sliders for 8580 */
static const slider_t fp_sliders_8580[] = {
    { "8580 filter curve", "SidResid8580FilterCurve",   "%1.2f",
      RESIDFP_8580_FILTER_CURVE_MIN / RESIDFP_8580_FILTER_CURVE_ONE,
      RESIDFP_8580_FILTER_CURVE_MAX / RESIDFP_8580_FILTER_CURVE_ONE,
      RESIDFP_8580_FILTER_CURVE_MIN, RESIDFP_8580_FILTER_CURVE_MAX, 0.01f },
    { NULL,            NULL,                     NULL,          0,    0,0,    0,  0 }
};

/** \brief  ReSIDfp sliders for both models */
static const slider_t fp_sliders_common[] = {
    /* padded with three figure spaces (U+2007, as wide as a digit) to the
       width of the "%1.2f" of the others, so that the sliders are as long */
    { "Combined waveform strength", "SidResidCombinedWaveformStrength",
      "\xe2\x80\x87\xe2\x80\x87\xe2\x80\x87%1.0f",
      RESIDFP_COMBINED_WAVEFORM_STRENGTH_MIN / RESIDFP_COMBINED_WAVEFORM_STRENGTH_ONE,
      RESIDFP_COMBINED_WAVEFORM_STRENGTH_MAX / RESIDFP_COMBINED_WAVEFORM_STRENGTH_ONE,
      RESIDFP_COMBINED_WAVEFORM_STRENGTH_MIN, RESIDFP_COMBINED_WAVEFORM_STRENGTH_MAX, 1.00f },
    { "Resonance strength", "SidResidResonanceStrength",
      "\xc3\x97%1.2f",
      (double)RESIDFP_RESONANCE_STRENGTH_MIN / RESIDFP_RESONANCE_STRENGTH_ONE,
      (double)RESIDFP_RESONANCE_STRENGTH_MAX / RESIDFP_RESONANCE_STRENGTH_ONE,
      RESIDFP_RESONANCE_STRENGTH_MIN, RESIDFP_RESONANCE_STRENGTH_MAX, 0.01f },
    { NULL,            NULL,                     NULL,          0,    0,0,    0,  0 }
};

/** \brief  Values for the "SidResidSampling" resource
 */
static const vice_gtk3_radiogroup_entry_t residfp_sampling_modes[] = {
    { "Linear Interpolation",   SID_RESID_SAMPLING_INTERPOLATION },
    { "SINC Resampling",        SID_RESID_SAMPLING_RESAMPLING },
    { NULL,              -1 }
};
#endif

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
/** \brief  Models for extra SIDs */
static const vice_gtk3_combo_entry_int_t sid_chip_models[] = {
    { "Same as SID #1",    SID_MODEL_SAME_AS_FIRST },
    { "6581",              SID_MODEL_6581 },
    { "8580",              SID_MODEL_8580 },
    { "8580 + digi boost", SID_MODEL_8580D },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};

/** \brief  I/O addresses for extra SID's for the C64 */
static int sid_addr_list_c64[] = {
    0xd400, 0xd420, 0xd440, 0xd460, 0xd480, 0xd4a0, 0xd4c0, 0xd4e0,
    0xd500, 0xd520, 0xd540, 0xd560, 0xd580, 0xd5a0, 0xd5c0, 0xd5e0,
    0xd600, 0xd620, 0xd640, 0xd660, 0xd680, 0xd6a0, 0xd6c0, 0xd6e0,
    0xd700, 0xd720, 0xd740, 0xd760, 0xd780, 0xd7a0, 0xd7c0, 0xd7e0,
    0xde00, 0xde20, 0xde40, 0xde60, 0xde80, 0xdea0, 0xdec0, 0xdee0,
    0xdf00, 0xdf20, 0xdf40, 0xdf60, 0xdf80, 0xdfa0, 0xdfc0, 0xdfe0,
    -1
};

/** \brief  I/O addresses for extra SID's for the C128 */
static int sid_addr_list_c128[] = {
    0xd400, 0xd420, 0xd440, 0xd460, 0xd480, 0xd4a0, 0xd4c0, 0xd4e0,
    0xd700, 0xd720, 0xd740, 0xd760, 0xd780, 0xd7a0, 0xd7c0, 0xd7e0,
    0xde00, 0xde20, 0xde40, 0xde60, 0xde80, 0xdea0, 0xdec0, 0xdee0,
    0xdf00, 0xdf20, 0xdf40, 0xdf60, 0xdf80, 0xdfa0, 0xdfc0, 0xdfe0,
    -1
};
#endif

static GtkWidget *sid_grid;

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
/** \brief  SID filters checkbox */
static GtkWidget *sid_filters;
#endif

#ifdef HAVE_RESID
/** \brief  ReSID sampling widget */
static GtkWidget *resid_sampling;

/** \brief  6581 widgets grid */
static GtkWidget *resid_6581_grid;

/** \brief  8580 widgets grid */
static GtkWidget *resid_8580_grid;
#endif

#ifdef HAVE_RESIDFP
/** \brief  ReSIDfp sampling widget */
static GtkWidget *residfp_sampling;

/** \brief  ReSIDfp 6581 old caps checkbox */
static GtkWidget *residfp_oldcaps;

/** \brief  ReSIDfp 6581 widgets grid */
static GtkWidget *residfp_6581_grid;

/** \brief  ReSIDfp 8580 widgets grid */
static GtkWidget *residfp_8580_grid;

/** \brief  ReSIDfp sliders for both models */
static GtkWidget *residfp_common_grid;

/** \brief  ReSIDfp filter capacitors C1/C2 block */
static GtkWidget *residfp_caps_grid;

/** \brief  Sliders of C1 and C2 (resource-bound) */
static GtkWidget *residfp_caps_scale[2];

/** \brief  Spin buttons of C1 and C2 (exact values, kept in step with the sliders) */
static GtkWidget *residfp_caps_spin[2];

/** \brief  value-changed handlers of the spin buttons (blocked while syncing) */
static gulong residfp_caps_spin_handler[2];

/** \brief  ReSIDfp 6581 chip profile drop down box */
static GtkWidget *chip_profile;

/** \brief  ReSIDfp 6581 chip profile label (only on machines without the SID
 *          table: there the profile list is in SID #1's row)
 */
static GtkWidget *chip_profile_label;

/** \brief  Show the SID #1 profile list or not (when it is not in the table) */
static void chip_profile_set_visible(gboolean visible)
{
    if (chip_profile_label != NULL) {
        gtk_widget_set_visible(chip_profile, visible);
        gtk_widget_set_visible(chip_profile_label, visible);
    }
}
#endif

/** \brief  Filter settings window (sliders, capacitors, curve, my settings) */
static GtkWidget *filter_window;

#ifdef HAVE_USBSID
/** \brief  USBSID read mode / audio mode checkbox */
static GtkWidget *us_switches;
/** \brief  USBSID diffsizes radio buttons */
static GtkWidget *us_diffsizes;
/** \brief  USBSID buffsizes radio buttons */
static GtkWidget *us_buffsizes;
/** \brief  USBSID boards grid (board order selection) */
static GtkWidget *us_boards;
/** \brief  USBSID board combo boxes, one per board row */
static GtkWidget *us_board_combos[USBSID_MAX_BOARDS];
/** \brief  Number of valid entries in us_board_combos */
static int us_board_rows = 0;
/** \brief  Guard flag: ignore combo signals while filling the combos */
static gboolean us_boards_updating = FALSE;

/** \brief  Update sensitivity of the USBSID widgets for a SID engine
 *
 * Also used as engine/model callback when no emulated SID engine is
 * compiled in.
 *
 * \param[in]   engine  SID engine ID
 * \param[in]   model   SID model ID (unused)
 */
static void us_engine_model_changed_callback(int engine, int model)
{
    gboolean is_usbsid = (engine == SID_ENGINE_USBSID);

    if (us_switches != NULL) {
        gtk_widget_set_sensitive(us_switches, is_usbsid);
    }
    if (us_diffsizes != NULL) {
        gtk_widget_set_sensitive(us_diffsizes, is_usbsid);
    }
    if (us_buffsizes != NULL) {
        gtk_widget_set_sensitive(us_buffsizes, is_usbsid);
    }
    if (us_boards != NULL) {
        gtk_widget_set_sensitive(us_boards, is_usbsid);
    }
}
#endif

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
/** \brief  Number of extra SIDs widget */
static GtkWidget *num_sids_widget;

/** \brief  Row widgets of a SID: label, address, model, pan, chip profile */
#define SID_ROW_WIDGETS 5
#define SID_ROW_PAN     3
#define SID_ROW_PROFILE 4

/** \brief  Reference to the widgets of each SID: label, address, model, pan,
 *          chip profile
 *
 * Indexed by chip number (0 = SID #1). Used to enable/disable depending on
 * the number of SIDs active and on SidPanning.
 */
static GtkWidget *sid_row_widgets[SOUND_SIDS_MAX][SID_ROW_WIDGETS];

/** \brief  Grid column of each row widget: label, address, model, pan, profile */
static const int sid_row_column[SID_ROW_WIDGETS] = { 0, 1, 2, 4, 3 };

/** \brief  The grid of the SID table */
static GtkWidget *sid_table_grid;

/** \brief  "Edit..." buttons of the extra SIDs' profiles */
static GtkWidget *sid_edit_buttons[SOUND_SIDS_MAX];

/** \brief  Import profile... / Export profile... below the SID table */
static GtkWidget *sid_profile_io_box;

static void refresh_extra_profile_lists(void);
static void on_filter_settings_clicked(GtkWidget *button, gpointer data);

/** \brief  Pan widgets on/off: SidPanning check button */
static GtkWidget *sid_panning_check;

static void update_filter_widgets(void);
#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
static void on_preset_loaded(void);
#endif

/** \brief  Set sensitivity of SID address widgets based on number of SIDs
 *
 * \param[in]   count   number of enabled SIDs
 */
static void update_sid_addresses_sensitivity(int count)
{
    int chip;
    int panning = 0;
    int engine = 0;

    if (sid_machine_can_have_multiple_sids()) {
        resources_get_int("SidPanning", &panning);
        resources_get_int("SidEngine", &engine);
        for (chip = 0; chip < sid_machine_get_max_sids(); chip++) {
            int active = (chip <= count);
            int w;

            for (w = 0; w < SID_ROW_WIDGETS; w++) {
                if (sid_row_widgets[chip][w] != NULL) {
                    int on = active;

                    if (w == SID_ROW_PAN) {
                        on = active && panning;
                    } else if (chip == 0 && w == 2) {
                        continue;   /* SID #1's model box: sensitive by itself */
                    } else if (w == SID_ROW_PROFILE && chip > 0) {
                        /* chip profiles are reSIDfp 6581 settings */
                        on = active && engine == SID_ENGINE_RESIDFP;
                    }
                    gtk_widget_set_sensitive(sid_row_widgets[chip][w], on);
                }
            }
            if (sid_edit_buttons[chip] != NULL) {
                gtk_widget_set_sensitive(sid_edit_buttons[chip],
                                         sid_profile_editor_possible(chip));
            }
        }
#ifdef HAVE_RESIDFP
        /* SID #1's Edit... (its filter window) is always there; its profile
           list only for a reSIDfp 6581 */
        if (chip_profile != NULL && chip_profile_label == NULL) {
            gtk_widget_set_sensitive(chip_profile, engine == SID_ENGINE_RESIDFP
                                     && sid_get_chip_model(0) == SID_MODEL_6581);
        }
        if (sid_profile_io_box != NULL) {
            gtk_widget_set_sensitive(sid_profile_io_box, engine == SID_ENGINE_RESIDFP);
        }
#endif
    }
}

/** \brief  "Edit..." of an extra SID: its own sliders */
static void on_edit_profile_clicked(GtkWidget *button, gpointer data)
{
    sid_profile_editor_open(GPOINTER_TO_INT(data), button, refresh_extra_profile_lists);
}

/** \brief  Profile cell of an extra SID: its list and "Edit..." */
static GtkWidget *create_extra_profile_cell(int chip)
{
    GtkWidget *cell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
#ifdef HAVE_RESIDFP
    GtkWidget *edit;

    gtk_box_pack_start(GTK_BOX(cell), sid_extra_profile_combo_create(chip), TRUE, TRUE, 0);
    edit = gtk_button_new_with_label("Edit...");
    gtk_widget_set_tooltip_text(edit, "This SID's own filter sliders (reSIDfp, 6581 only)");
    g_signal_connect(G_OBJECT(edit), "clicked",
                     G_CALLBACK(on_edit_profile_clicked), GINT_TO_POINTER(chip));
    gtk_box_pack_start(GTK_BOX(cell), edit, FALSE, FALSE, 0);
    sid_edit_buttons[chip] = edit;
#else
    gtk_box_pack_start(GTK_BOX(cell), gtk_label_new("-"), FALSE, FALSE, 0);
#endif
    return cell;
}

/** \brief  Profile lists of the extra SIDs made again (a profile was
 *          imported: they get it too)
 */
static void refresh_extra_profile_lists(void)
{
#ifdef HAVE_RESIDFP
    int chip;
    int count = 0;

    if (sid_table_grid == NULL) {
        return;
    }
    for (chip = 1; chip < sid_machine_get_max_sids(); chip++) {
        GtkWidget *old = sid_row_widgets[chip][SID_ROW_PROFILE];
        int left = 0;
        int top = 0;

        if (old == NULL) {
            continue;
        }
        gtk_container_child_get(GTK_CONTAINER(sid_table_grid), old,
                                "left-attach", &left, "top-attach", &top, NULL);
        gtk_widget_destroy(old);
        sid_row_widgets[chip][SID_ROW_PROFILE] = create_extra_profile_cell(chip);
        gtk_grid_attach(GTK_GRID(sid_table_grid), sid_row_widgets[chip][SID_ROW_PROFILE],
                        left, top, 1, 1);
        gtk_widget_show_all(sid_row_widgets[chip][SID_ROW_PROFILE]);
    }
    resources_get_int("SidStereo", &count);
    update_sid_addresses_sensitivity(count);
#endif
}

/** \brief  Extra callback of the SidPanning check button
 *
 * \param[in]   widget  check button (unused)
 * \param[in]   data    unused
 */
static void on_sid_panning_toggled(GtkWidget *widget, gpointer data)
{
    int count = 0;

    resources_get_int("SidStereo", &count);
    update_sid_addresses_sensitivity(count);
}

/** \brief  Extra callback registered to the 'number of SIDs' radiogroup
 *
 * \param[in]   widget  widget triggering the event
 * \param[in]   data    unused
 */
static void on_sid_count_changed(GtkWidget *widget, gpointer data)
{
    int count = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(widget));

    update_sid_addresses_sensitivity(count);
    update_filter_widgets();
}
#endif

static GtkWidget *label_helper(const char *text)
{
    GtkWidget *label = gtk_label_new(NULL);

    gtk_label_set_markup(GTK_LABEL(label), text);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    return label;
}

#if defined(HAVE_RESID)
static GtkWidget *create_resid_sampling_widget(void);
#endif
#if defined(HAVE_RESIDFP)
static GtkWidget *create_residfp_sampling_widget(void);
#endif

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
/** \brief  Extra callback for the SID engine/model widget
 *
 * \param[in]   engine  SID engine ID
 * \param[in]   model   SID model ID
 */
/** \brief  Show the filter settings of each model the active SIDs use
 *
 * With SIDs of both models, both the 6581 and the 8580 settings show.
 */
static void update_filter_widgets(void)
{
    int engine = 0;
    int stereo = 0;
    int chipno;
    gboolean has_6581 = FALSE;
    gboolean has_8580 = FALSE;

    resources_get_int("SidEngine", &engine);
    if (resources_get_int("SidStereo", &stereo) < 0) {
        stereo = 0;
    }
    for (chipno = 0; chipno <= stereo && chipno < SOUND_SIDS_MAX; chipno++) {
        if (sid_get_chip_model(chipno) == SID_MODEL_6581) {
            has_6581 = TRUE;
        } else {
            has_8580 = TRUE;
        }
    }
#ifdef HAVE_RESID
    if (resid_6581_grid != NULL) {
        gtk_widget_set_visible(resid_6581_grid, engine == SID_ENGINE_RESID && has_6581);
        gtk_widget_set_visible(resid_8580_grid, engine == SID_ENGINE_RESID && has_8580);
    }
#endif
#ifdef HAVE_RESIDFP
    if (residfp_6581_grid != NULL) {
        gtk_widget_set_visible(residfp_6581_grid, engine == SID_ENGINE_RESIDFP && has_6581);
        gtk_widget_set_visible(residfp_8580_grid, engine == SID_ENGINE_RESIDFP && has_8580);
        gtk_widget_set_visible(residfp_common_grid, engine == SID_ENGINE_RESIDFP);
        gtk_widget_set_visible(residfp_caps_grid, engine == SID_ENGINE_RESIDFP);
        /* the profile and the capacitors are about the 6581 */
        chip_profile_set_visible(engine == SID_ENGINE_RESIDFP && has_6581);
        gtk_widget_set_visible(residfp_oldcaps, engine == SID_ENGINE_RESIDFP && has_6581);
    }
#endif
}

/** \brief  Extra callback registered to the model widget of each further SID
 *
 * \param[in]   widget  combo box (unused)
 * \param[in]   data    unused
 */
static void on_sid_chip_model_changed(GtkWidget *widget, gpointer data)
{
    int count = 0;

    update_filter_widgets();
    resources_get_int("SidStereo", &count);
    update_sid_addresses_sensitivity(count);
}

static void engine_model_changed_callback(int engine, int model);

/** \brief  SID #1's model was picked in its model box (in the SID table, or on
 *          the page without one): show what goes with it
 */
static void on_first_sid_model_changed(void)
{
    int engine = 0;
    int model = 0;

    resources_get_int("SidEngine", &engine);
    resources_get_int("SidModel", &model);
    engine_model_changed_callback(engine, model);
}

static void engine_model_changed_callback(int engine, int model)
{
    gboolean is_fastsid = (engine == SID_ENGINE_FASTSID);
    gboolean is_resid = (engine == SID_ENGINE_RESID);
    gboolean is_residfp = (engine == SID_ENGINE_RESIDFP);

    /* Show proper ReSID slider widgets
     *
     * We can't check old model vs new model here, since the resource
     * SidModel has already been updated.
     */
    gtk_widget_hide(sid_filters);

#ifdef HAVE_RESID
    gtk_widget_hide(resid_6581_grid);
    gtk_widget_hide(resid_8580_grid);
#endif
#ifdef HAVE_RESIDFP
    gtk_widget_hide(residfp_6581_grid);
    gtk_widget_hide(residfp_8580_grid);
    chip_profile_set_visible(FALSE);
#endif

    if (is_residfp) {
#ifdef HAVE_RESIDFP
        chip_profile_set_visible(TRUE);
#endif
    }
    update_filter_widgets();
#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
    {
        int count = 0;

        resources_get_int("SidStereo", &count);
        update_sid_addresses_sensitivity(count);
    }
#endif

    /* Update mixer widget in the statusbar */
    mixer_widget_sid_type_changed();

    /* handle the "resampling type" widget */

    /* first remove/delete the old sampling mode widget */
#ifdef HAVE_RESID
    resid_sampling = gtk_grid_get_child_at(GTK_GRID(sid_grid), 1, 0);
    if (resid_sampling != NULL) {
        gtk_widget_destroy(resid_sampling);
    }
    resid_sampling = NULL;
#endif
#ifdef HAVE_RESIDFP
    residfp_sampling = gtk_grid_get_child_at(GTK_GRID(sid_grid), 1, 0);
    if (residfp_sampling != NULL) {
        gtk_widget_destroy(residfp_sampling);
    }
    residfp_sampling = NULL;
#endif

    /* attach both lists to same place, hide what what we don't need */
#ifdef HAVE_RESID
    if (engine == SID_ENGINE_RESID) {
        resid_sampling = create_resid_sampling_widget();
        gtk_widget_hide(resid_sampling);
        gtk_grid_attach(GTK_GRID(sid_grid), resid_sampling, 1, 0, 1, 1);
    }
#endif
#ifdef HAVE_RESIDFP
    if (engine == SID_ENGINE_RESIDFP) {
        residfp_sampling = create_residfp_sampling_widget();
        gtk_widget_hide(residfp_sampling);
        gtk_grid_attach(GTK_GRID(sid_grid), residfp_sampling, 1, 0, 1, 1);
    }
#endif

    gtk_widget_set_sensitive(sid_filters, TRUE);

#ifdef HAVE_RESID
    gtk_widget_set_sensitive(resid_6581_grid, is_resid);
    gtk_widget_set_sensitive(resid_8580_grid, is_resid);
#endif

#ifdef HAVE_RESIDFP
    gtk_widget_set_sensitive(residfp_oldcaps,   is_residfp);
    gtk_widget_set_sensitive(residfp_6581_grid, is_residfp);
    gtk_widget_set_sensitive(residfp_8580_grid, is_residfp);
    gtk_widget_set_sensitive(residfp_common_grid, is_residfp);
    gtk_widget_set_sensitive(residfp_caps_grid, is_residfp);
    if (chip_profile_label != NULL) {
        gtk_widget_set_sensitive(chip_profile, is_residfp);
    }
#endif

    if (is_residfp) {
#ifdef HAVE_RESIDFP
        gtk_widget_show(residfp_oldcaps);
        if (residfp_sampling) { gtk_widget_show(residfp_sampling); }
#endif
#ifdef HAVE_RESID
        if (resid_sampling) { gtk_widget_hide(resid_sampling); }
#endif
    } else if (is_resid) {
#ifdef HAVE_RESIDFP
        gtk_widget_hide(residfp_oldcaps);
        if (residfp_sampling) { gtk_widget_hide(residfp_sampling); }
#endif
#ifdef HAVE_RESID
        if (resid_sampling) {gtk_widget_show(resid_sampling); }
#endif
    } else if (is_fastsid) {
#ifdef HAVE_RESIDFP
        gtk_widget_hide(residfp_oldcaps);
        if (residfp_sampling) { gtk_widget_hide(residfp_sampling); }
#endif
#ifdef HAVE_RESID
        if (resid_sampling) { gtk_widget_hide(resid_sampling); }
#endif
    }
    gtk_widget_show(sid_filters);

    if (machine_class == VICE_MACHINE_VSID) {
        vsid_mixer_widget_update();
    }

#ifdef HAVE_USBSID
    us_engine_model_changed_callback(engine, model);
#endif
}
#endif

#ifdef HAVE_RESID
/** \brief  Create widget to control ReSID sampling method
 *
 * \return  GtkGrid
 */
static GtkWidget *create_resid_sampling_widget(void)
{
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *group;

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    label = label_helper("<b>ReSID sampling method</b>");
    group = vice_gtk3_resource_radiogroup_new("SidResidSampling",
                                              resid_sampling_modes,
                                              GTK_ORIENTATION_VERTICAL);

    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), group, 0, 1, 1, 1);
    gtk_widget_show_all(grid);
    return grid;
}
#endif


#ifdef HAVE_RESIDFP
/** \brief  Create widget to control ReSIDfp sampling method
 *
 * \return  GtkGrid
 */
static GtkWidget *create_residfp_sampling_widget(void)
{
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *group;

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    label = label_helper("<b>reSIDfp-grue sampling method</b>");
    group = vice_gtk3_resource_radiogroup_new("SidResidSampling",
                                              residfp_sampling_modes,
                                              GTK_ORIENTATION_VERTICAL);

    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), group, 0, 1, 1, 1);
    gtk_widget_show_all(grid);
    return grid;
}
#endif

#ifdef HAVE_USBSID
/** \brief  Create widget to control USBSID switches
 *
 * \return  GtkGrid
 */
static GtkWidget *create_us_switches_widget(void)
{
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *us_readmode;
    GtkWidget *us_audiomode;

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    label = label_helper("<b>USBSID options</b>");
    us_readmode = vice_gtk3_resource_check_button_new("SidUSBSIDReadMode",
                                                        "Enable read mode");
    us_audiomode = vice_gtk3_resource_check_button_new("SidUSBSIDAudioMode",
                                                        "Enable stereo mode");

    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), us_readmode, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), us_audiomode, 0, 2, 1, 1);
    gtk_widget_show_all(grid);
    return grid;
}

/** \brief  Create widget to control USBSID buffer diff
 *
 * \return  GtkGrid
 */
static GtkWidget *create_us_diffsizes_widget(void)
{
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *group;

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    label = label_helper("<b>USBSID buffer diff</b>");
    group = vice_gtk3_resource_radiogroup_new("SidUSBSIDDiffSize",
                                              us_diffsizes_radio,
                                              GTK_ORIENTATION_VERTICAL);

    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), group, 0, 1, 1, 1);
    gtk_widget_show_all(grid);
    return grid;
}

/** \brief  Create widget to control USBSID buffer size
 *
 * \return  GtkGrid
 */
static GtkWidget *create_us_buffsizes_widget(void)
{
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *group;

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    label = label_helper("<b>USBSID buffer size</b>");
    group = vice_gtk3_resource_radiogroup_new("SidUSBSIDBufferSize",
                                              us_buffsizes_radio,
                                              GTK_ORIENTATION_VERTICAL);

    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), group, 0, 1, 1, 1);
    gtk_widget_show_all(grid);
    return grid;
}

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

    label = label_helper("<b>USBSID boards</b>");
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
#endif

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
/** \brief  Create widget to set the number of emulated SID's
 *
 * \return  GtkGrid
 */
static GtkWidget *create_num_sids_widget(void)
{
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *spin;
    int        max_sids = SOUND_SIDS_MAX;

#if 0
    if (machine_class == VICE_MACHINE_VSID) {
        max_sids = SOUND_SIDS_MAX_PSID;
    }
#endif
    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    label = label_helper("<b>Extra SIDs</b>");
    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);

    /* create spinbutton for the 'SidStereo' resource */
    spin = vice_gtk3_resource_spin_int_new("SidStereo", 0, max_sids - 1, 1);
    num_sids_widget = spin;
    gtk_widget_set_halign(spin, GTK_ALIGN_START);
    gtk_widget_set_hexpand(spin, FALSE);
    g_signal_connect_unlocked(G_OBJECT(spin),
                              "value-changed",
                              G_CALLBACK(on_sid_count_changed),
                              NULL);
    gtk_grid_attach(GTK_GRID(grid), spin, 0, 1, 1, 1);
    gtk_widget_show_all(grid);
    return grid;
}

/** \brief  Create the pan spin button of a SID
 *
 * \param[in]   sid     chip number, 0 for SID #1
 *
 * \return  GtkSpinButton
 */
static GtkWidget *create_sid_pan_widget(int sid)
{
    GtkWidget *spin;

    if (sid == 0) {
        spin = vice_gtk3_resource_spin_int_new("SidPan", -100, 100, 10);
    } else {
        spin = vice_gtk3_resource_spin_int_new_sprintf("Sid%dPan", -100, 100, 10, sid + 1);
    }
    gtk_widget_set_halign(spin, GTK_ALIGN_START);
    gtk_widget_set_hexpand(spin, FALSE);
    gtk_widget_set_tooltip_text(spin, "-100: left, 0: middle, 100: right");
    return spin;
}

/** \brief  Create the widgets of SID #1: label, address and model text, pan
 *
 * \param[out]  widgets label, address, model and pan widgets
 */
static void create_first_sid_widgets(GtkWidget *widgets[SID_ROW_WIDGETS])
{
    widgets[0] = gtk_label_new("SID #1");
    gtk_widget_set_halign(widgets[0], GTK_ALIGN_START);
    widgets[1] = gtk_label_new("$D400");
    gtk_widget_set_halign(widgets[1], GTK_ALIGN_START);
    widgets[2] = sid_model_box_create(on_first_sid_model_changed);
    widgets[3] = create_sid_pan_widget(0);
    /* profile list (reSIDfp 6581) and "Edit...": the filter window */
    widgets[4] = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
#ifdef HAVE_RESIDFP
    chip_profile = sid_chip_profile_combo_create(on_preset_loaded);
    gtk_box_pack_start(GTK_BOX(widgets[4]), chip_profile, TRUE, TRUE, 0);
#endif
    {
        GtkWidget *edit = gtk_button_new_with_label("Edit...");

        gtk_widget_set_tooltip_text(edit,
                "All filter sliders of SID #1 (and of every extra SID set to"
                " \"Same as SID #1\"), the capacitors and your saved settings");
        g_signal_connect(G_OBJECT(edit), "clicked",
                         G_CALLBACK(on_filter_settings_clicked), NULL);
        gtk_box_pack_end(GTK_BOX(widgets[4]), edit, FALSE, FALSE, 0);
    }
}

/** \brief  Create the widgets of an extra SID: label, address, model and pan
 *
 * \param[in]   sid     extra SID number, 1 for SID #2
 * \param[out]  widgets label, address combo, model combo and pan spin button
 */
static void create_extra_sid_widgets(int sid, GtkWidget *widgets[SID_ROW_WIDGETS])
{
    char text[32];
    char resource[64];

    g_snprintf(resource, sizeof resource, "SID%dAddressStart", sid + 1);
    g_snprintf(text, sizeof text, "SID #%d", sid + 1);

    widgets[0] = gtk_label_new(text);
    gtk_widget_set_halign(widgets[0], GTK_ALIGN_START);
    widgets[3] = create_sid_pan_widget(sid);
    if (machine_class == VICE_MACHINE_C128) {
        widgets[1] = vice_gtk3_resource_combo_hex_new_list(resource,
                                                           sid_addr_list_c128);
    } else {
        widgets[1] = vice_gtk3_resource_combo_hex_new_list(resource,
                                                           sid_addr_list_c64);
    }
    widgets[2] = vice_gtk3_resource_combo_int_new_sprintf("Sid%dModel",
                                                          sid_chip_models,
                                                          sid + 1);
    g_signal_connect_after(G_OBJECT(widgets[2]), "changed",
                           G_CALLBACK(on_sid_chip_model_changed), NULL);
    widgets[4] = create_extra_profile_cell(sid);
}
#endif

#if defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)

/** \brief  Handler for the 'clicked' event of a reset button
 *
 * \param[in]   button  reset button (unused)
 * \param[in]   slider  slider to reset to factory
 */
static void on_reset_clicked(GtkWidget *button, gpointer slider)
{
    vice_gtk3_resource_scale_custom_factory(GTK_WIDGET(slider));
}

/** \brief  Create "Reset" (to factory) button for a slider
 *
 * \param[in]   callback    callback for the button
 *
 * \return  GtkButton
 */
static GtkWidget *create_reset_button(GtkWidget *slider)
{
    GtkWidget *button;

    button = gtk_button_new_from_icon_name("edit-undo-symbolic",
                                           GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_valign(button, GTK_ALIGN_END);
    gtk_widget_set_hexpand(button, FALSE);

    g_signal_connect(G_OBJECT(button),
                     "clicked",
                     G_CALLBACK(on_reset_clicked),
                     (gpointer)slider);
    return button;
}

/** \brief  Create grid with ReSID sliders
 *
 * Create grid with GtkLabel, GtkScale and GtkButton for \a slider_decls.
 *
 * \param[in]   slider_decls    slider declarations
 * \param[in]   title           grid title
 *
 * \return  GtkGrid
 */
/** \brief  Labels of all slider blocks, one width for all */
static GtkSizeGroup *slider_label_group = NULL;

/** \brief  All resource sliders on the page (to show a loaded preset) */
#define MAX_PAGE_SCALES 32
static GtkWidget *page_scales[MAX_PAGE_SCALES];
static int page_scale_count = 0;

static void remember_scale(GtkWidget *scale)
{
    if (page_scale_count < MAX_PAGE_SCALES) {
        page_scales[page_scale_count++] = scale;
    }
}

static GtkWidget *create_sliders(const slider_t *slider_decls,
                                 const char     *title)
{
    GtkWidget      *grid;
    GtkWidget      *label;
    GtkCssProvider *provider;
    int             row = 0;
    int             i;
    char            buffer[256];

    provider = vice_gtk3_css_provider_new(SCALE_CSS);
    if (provider == NULL) {
        return NULL;
    }

    grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);

    g_snprintf(buffer, sizeof buffer, "<b>%s</b>", title);
    label = label_helper(buffer);
    gtk_widget_set_margin_bottom(label, 8);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row, 3, 1);
    row++;

    for (i = 0; slider_decls[i].label != NULL; i++) {
        GtkWidget      *scale;
        GtkWidget      *button;
        const slider_t *decl;

        decl   = &slider_decls[i];
        label  = label_helper(decl->label);
        /* the label column is as wide in every slider block, so that the
           sliders of the 6581, the 8580 and both line up */
        if (slider_label_group == NULL) {
            slider_label_group = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
        }
        gtk_size_group_add_widget(slider_label_group, label);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0);
        scale = vice_gtk3_resource_scale_custom_new_printf("%s",
                                                        GTK_ORIENTATION_HORIZONTAL,
                                                        decl->resmin,
                                                        decl->resmax,
                                                        decl->min,
                                                        decl->max,
                                                        decl->step,
                                                        decl->format,
                                                        decl->resource);
        button = create_reset_button(scale);
        remember_scale(scale);

        /* needed since we use no-show-all */
        gtk_widget_show(label);
        gtk_widget_show(button);
        gtk_widget_show(scale);

        gtk_widget_set_hexpand(scale, TRUE);
        gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);

        gtk_grid_attach(GTK_GRID(grid), label,  0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), scale,  1, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), button, 2, row, 1, 1);
        row++;
    }

    g_object_unref(provider);

    return grid;
}
#endif

#ifdef HAVE_RESIDFP
/*
 * Filter capacitors C1 (CAP1A/B, lowpass integrator) and C2 (CAP2A/B, bandpass
 * integrator). Commodore fitted 10 % ceramics, so a real board rarely has a
 * matched pair: C1*C2 moves the cutoff, C2/C1 sets the resonance. The values
 * are applied while the SID plays (no re-init).
 */

/** \brief  Show the resource value of cap \a i in its spin button */
static void residfp_caps_sync_spin(int i)
{
    int value = 0;

    resources_get_int(i == 0 ? "SidResidFilterC1" : "SidResidFilterC2", &value);
    g_signal_handler_block(residfp_caps_spin[i], residfp_caps_spin_handler[i]);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(residfp_caps_spin[i]),
                              (double)value / RESIDFP_FILTER_CAP_ONE);
    g_signal_handler_unblock(residfp_caps_spin[i], residfp_caps_spin_handler[i]);
}

/** \brief  Set cap \a i (resource value, 0.1 %) and update its widgets */
static void residfp_caps_set(int i, int value)
{
    vice_gtk3_resource_scale_custom_set(residfp_caps_scale[i], value);
    residfp_caps_sync_spin(i);
}

/** \brief  The slider of a cap moved: show its value in the spin button */
static void on_residfp_caps_scale_changed(GtkWidget *scale, gpointer data)
{
    residfp_caps_sync_spin(GPOINTER_TO_INT(data));
}

/** \brief  A value was typed into the spin button of a cap */
static void on_residfp_caps_spin_changed(GtkWidget *spin, gpointer data)
{
    int i = GPOINTER_TO_INT(data);
    double value = gtk_spin_button_get_value(GTK_SPIN_BUTTON(spin));

    vice_gtk3_resource_scale_custom_set(residfp_caps_scale[i],
                                        (int)lround(value * RESIDFP_FILTER_CAP_ONE));
}

/** \brief  Reset button of a cap: back to the nominal value */
static void on_residfp_caps_reset(GtkWidget *button, gpointer data)
{
    residfp_caps_set(GPOINTER_TO_INT(data), RESIDFP_FILTER_CAP_DEFAULT);
}

/** \brief  One random 10 % part: normal distribution with the tolerance at 2
 *          sigma, parts outside the tolerance rejected (as in production)
 *
 * \return  deviation in 0.1 %
 */
static int residfp_caps_random_part(void)
{
    const double tolerance = 10.0;  /* % */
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

/** \brief  Preset buttons: 0 random board, 1 most resonance, 2 least
 *          resonance, 3 matched pair
 */
static void on_residfp_caps_preset(GtkWidget *button, gpointer data)
{
    int c1 = 0;
    int c2 = 0;

    switch (GPOINTER_TO_INT(data)) {
        case 0:
            c1 = residfp_caps_random_part();
            c2 = residfp_caps_random_part();
            break;
        case 1:     /* C1 low, C2 high: Q x 1.105 with 10 % parts */
            c1 = -100;
            c2 = 100;
            break;
        case 2:     /* C1 high, C2 low: Q x 0.905 */
            c1 = 100;
            c2 = -100;
            break;
        default:
            break;
    }
    residfp_caps_set(0, c1);
    residfp_caps_set(1, c2);
}

/** \brief  Create the filter capacitor block
 *
 * \return  GtkGrid
 */
static GtkWidget *create_residfp_caps_widget(void)
{
    static const char *labels[2] = {
        "C1 (CAP1, lowpass)",
        "C2 (CAP2, bandpass)"
    };
    static const char *resources[2] = { "SidResidFilterC1", "SidResidFilterC2" };
    static const char *presets[4] = {
        "Random board", "Most resonance", "Least resonance", "Matched pair"
    };
    GtkWidget      *grid;
    GtkWidget      *label;
    GtkWidget      *box;
    GtkCssProvider *provider;
    int             row = 0;
    int             i;

    provider = vice_gtk3_css_provider_new(SCALE_CSS);

    grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    gtk_widget_set_margin_top(grid, 8);

    label = label_helper("<b>reSIDfp-grue filter capacitors C1/C2</b>");
    gtk_grid_attach(GTK_GRID(grid), label, 0, row++, 4, 1);

    label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label),
            "<small>Deviation from the nominal value (470 pF on 6581, 22 nF on 8580 boards;"
            " Commodore used 10 % parts). C1\xc3\x97" "C2 moves the cutoff, C2/C1 the resonance."
            " Applies while playing.</small>");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_widget_set_margin_bottom(label, 4);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row++, 4, 1);

    for (i = 0; i < 2; i++) {
        GtkWidget *button;

        label = label_helper(labels[i]);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0);
        if (slider_label_group == NULL) {
            slider_label_group = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
        }
        gtk_size_group_add_widget(slider_label_group, label);

        residfp_caps_scale[i] = vice_gtk3_resource_scale_custom_new_printf("%s",
                GTK_ORIENTATION_HORIZONTAL,
                RESIDFP_FILTER_CAP_MIN, RESIDFP_FILTER_CAP_MAX,
                (double)RESIDFP_FILTER_CAP_MIN / RESIDFP_FILTER_CAP_ONE,
                (double)RESIDFP_FILTER_CAP_MAX / RESIDFP_FILTER_CAP_ONE,
                0.1, "%+5.1f%%", resources[i]);
        gtk_widget_set_hexpand(residfp_caps_scale[i], TRUE);
        remember_scale(residfp_caps_scale[i]);
        gtk_scale_set_draw_value(GTK_SCALE(residfp_caps_scale[i]), FALSE);
        gtk_scale_add_mark(GTK_SCALE(residfp_caps_scale[i]), -10.0, GTK_POS_BOTTOM, NULL);
        gtk_scale_add_mark(GTK_SCALE(residfp_caps_scale[i]), 0.0, GTK_POS_BOTTOM, NULL);
        gtk_scale_add_mark(GTK_SCALE(residfp_caps_scale[i]), 10.0, GTK_POS_BOTTOM, NULL);
        if (provider != NULL) {
            vice_gtk3_css_provider_add(residfp_caps_scale[i], provider);
        }

        residfp_caps_spin[i] = gtk_spin_button_new_with_range(
                (double)RESIDFP_FILTER_CAP_MIN / RESIDFP_FILTER_CAP_ONE,
                (double)RESIDFP_FILTER_CAP_MAX / RESIDFP_FILTER_CAP_ONE,
                0.1);
        gtk_spin_button_set_digits(GTK_SPIN_BUTTON(residfp_caps_spin[i]), 1);
        gtk_widget_set_tooltip_text(residfp_caps_spin[i], "Deviation in %");
        residfp_caps_spin_handler[i] = g_signal_connect(residfp_caps_spin[i], "value-changed",
                G_CALLBACK(on_residfp_caps_spin_changed), GINT_TO_POINTER(i));
        g_signal_connect(residfp_caps_scale[i], "value-changed",
                G_CALLBACK(on_residfp_caps_scale_changed), GINT_TO_POINTER(i));
        residfp_caps_sync_spin(i);

        button = gtk_button_new_from_icon_name("edit-undo-symbolic", GTK_ICON_SIZE_BUTTON);
        gtk_widget_set_tooltip_text(button, "Nominal value");
        gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
        g_signal_connect(button, "clicked", G_CALLBACK(on_residfp_caps_reset), GINT_TO_POINTER(i));

        gtk_grid_attach(GTK_GRID(grid), label,                 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), residfp_caps_scale[i], 1, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), residfp_caps_spin[i],  2, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), button,                3, row, 1, 1);
        row++;
    }

    box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_top(box, 4);
    for (i = 0; i < 4; i++) {
        GtkWidget *button = gtk_button_new_with_label(presets[i]);
        g_signal_connect(button, "clicked", G_CALLBACK(on_residfp_caps_preset), GINT_TO_POINTER(i));
        gtk_box_pack_start(GTK_BOX(box), button, FALSE, FALSE, 0);
    }
    gtk_grid_attach(GTK_GRID(grid), box, 0, row++, 4, 1);

    if (provider != NULL) {
        g_object_unref(provider);
    }
    gtk_widget_show_all(grid);
    return grid;
}
#endif

#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
/** \brief  A saved filter setting was loaded: show its values on the page */
static void on_preset_loaded(void)
{
    int i;

    for (i = 0; i < page_scale_count; i++) {
        vice_gtk3_resource_scale_custom_sync(page_scales[i]);
    }
#ifdef HAVE_RESIDFP
    if (residfp_caps_spin[0] != NULL) {
        residfp_caps_sync_spin(0);
        residfp_caps_sync_spin(1);
    }
    if (residfp_oldcaps != NULL) {
        vice_gtk3_resource_check_button_sync(residfp_oldcaps);
    }
#endif
    if (sid_filters != NULL) {
        vice_gtk3_resource_check_button_sync(sid_filters);
    }
    refresh_extra_profile_lists();
}

/** \brief  Create the "My filter settings" block (shared with VSID) */
static GtkWidget *create_presets_block(void)
{
    GtkWidget *grid = gtk_grid_new();
    GtkWidget *label;

    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    gtk_widget_set_margin_top(grid, 16);
    label = label_helper("<b>My filter settings</b>");
    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 2, 1);
    label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label),
            "<small>Saves every filter value of reSID and reSIDfp (not the engine or"
            " model) under a name. The same list is on the VSID player.</small>");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_widget_set_margin_bottom(label, 4);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 1, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), sid_filter_presets_widget_create(on_preset_loaded), 0, 2, 2, 1);
    gtk_widget_show_all(grid);
    return grid;
}
#endif

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
/** \brief  The SID table is gone (the settings dialog closed) */
static void on_sid_table_destroy(GtkWidget *widget, gpointer data)
{
    sid_table_grid = NULL;
    memset(sid_row_widgets, 0, sizeof sid_row_widgets);
    memset(sid_edit_buttons, 0, sizeof sid_edit_buttons);
    sid_profile_io_box = NULL;
}

/** \brief  Create grid with extra SID I/O address widgets
 *
 * \return  GtkGrid
 */
static GtkWidget *create_sid_address_widgets(void)
{
    GtkWidget *grid;
    GtkWidget *header;
    int        max = sid_machine_get_max_sids();
    int        chip;
    int        w;

    grid = vice_gtk3_grid_new_spaced_with_label(16, 8,
            "SID I/O addresses, models, chip profiles and stereo panning",
            SID_ROW_WIDGETS);
    sid_table_grid = grid;

    /* stereo panning on/off: off is the classic layout, SID #1 left,
       SID #2 right, ... */
    sid_panning_check = vice_gtk3_resource_check_button_new("SidPanning",
            "Use the pan of each SID for stereo output"
            " (-100 left, 0 middle, 100 right)");
    g_signal_connect_after(G_OBJECT(sid_panning_check), "toggled",
                           G_CALLBACK(on_sid_panning_toggled), NULL);
    gtk_grid_attach(GTK_GRID(grid), sid_panning_check, 0, 1, SID_ROW_WIDGETS, 1);

    /* a table, one row for each SID: SID #n, address, model, chip profile
       (reSIDfp 6581), pan. Several SIDs can share an address ($D400 too):
       all of them get the writes. */
    header = gtk_label_new("Address");
    gtk_widget_set_halign(header, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), header, 1, 2, 1, 1);
    header = gtk_label_new("Model");
    gtk_widget_set_halign(header, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), header, 2, 2, 1, 1);
    header = gtk_label_new("6581 profile (reSIDfp)");
    gtk_widget_set_halign(header, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), header, 3, 2, 1, 1);
    header = gtk_label_new("Pan");
    gtk_widget_set_halign(header, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), header, 4, 2, 1, 1);
    for (chip = 0; chip < max; chip++) {
        if (chip == 0) {
            create_first_sid_widgets(sid_row_widgets[chip]);
        } else {
            create_extra_sid_widgets(chip, sid_row_widgets[chip]);
        }
        for (w = 0; w < SID_ROW_WIDGETS; w++) {
            gtk_grid_attach(GTK_GRID(grid), sid_row_widgets[chip][w],
                            sid_row_column[w], chip + 3, 1, 1);
        }
    }
#ifdef HAVE_RESIDFP
    /* profile files, below the list */
    sid_profile_io_box = sid_profile_io_buttons_create(on_preset_loaded);
    gtk_widget_set_halign(sid_profile_io_box, GTK_ALIGN_END);
    gtk_grid_attach(GTK_GRID(grid), sid_profile_io_box, 3, max + 3, 1, 1);
#endif
    g_signal_connect(G_OBJECT(grid), "destroy", G_CALLBACK(on_sid_table_destroy), NULL);
    return grid;
}
#endif

/** \brief  "Filter settings...": show the filter window over the settings
 *          dialog (modal like the dialog, so it gets the input)
 */
static void on_filter_settings_clicked(GtkWidget *button, gpointer data)
{
    GtkWidget *top;

    if (filter_window == NULL) {
        return;
    }
    top = gtk_widget_get_toplevel(button);
    if (GTK_IS_WINDOW(top)) {
        gtk_window_set_transient_for(GTK_WINDOW(filter_window), GTK_WINDOW(top));
    }
    gtk_window_present(GTK_WINDOW(filter_window));
}

/** \brief  The settings page is gone: the filter window goes too */
static void on_sid_page_destroy(GtkWidget *widget, gpointer data)
{
    if (filter_window != NULL) {
        gtk_widget_destroy(filter_window);
        filter_window = NULL;
    }
}

/** \brief  Create the filter window, hidden; closing it only hides it
 *
 * \param[in]   content grid with the filter widgets
 */
static void create_filter_window(GtkWidget *content)
{
    GtkWidget *scroll;
    GtkWidget *box;
    GtkWidget *label;
    GtkWidget *close;

    filter_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(filter_window), "SID #1 filter settings");
    gtk_window_set_modal(GTK_WINDOW(filter_window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(filter_window), 760, 800);
    g_signal_connect(G_OBJECT(filter_window), "delete-event",
                     G_CALLBACK(gtk_widget_hide_on_delete), NULL);

    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 8);
    label = gtk_label_new("These are the filter settings of SID #1, and of every extra SID"
                          " set to \"Same as SID #1\". An extra SID with a chip profile"
                          " of its own keeps it.");
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0);
    gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 0);

    scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), content);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

    close = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(close, GTK_ALIGN_END);
    g_signal_connect_swapped(G_OBJECT(close), "clicked",
                             G_CALLBACK(gtk_widget_hide), filter_window);
    gtk_box_pack_start(GTK_BOX(box), close, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(filter_window), box);
    /* everything but the window itself (and widgets kept hidden) */
    gtk_widget_show_all(box);
}

/** \brief  Create widget to control SID settings
 *
 * \return  GtkGrid
 */
GtkWidget *sid_sound_widget_create(void)
{
    GtkWidget *filter_grid;
    GtkWidget *grid;
    GtkWidget *engine;
    int        row = 0;
    int        current_engine = 0;
    int        current_stereo = 0;

#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
    /* the sliders of a previous instance of the page are gone */
    page_scale_count = 0;
#endif
#ifdef HAVE_RESIDFP
    chip_profile = NULL;
    chip_profile_label = NULL;
#endif
    filter_grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(filter_grid), 16);
    gtk_grid_set_row_spacing(GTK_GRID(filter_grid), 8);

    resources_get_int("SidEngine", &current_engine);
    resources_get_int("SidStereo", &current_stereo);

    sid_grid = grid = vice_gtk3_grid_new_spaced(8, 0);

    engine = sid_engine_model_widget_create();
#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
    sid_engine_model_widget_set_callback(engine_model_changed_callback);
#elif defined(HAVE_USBSID)
    sid_engine_model_widget_set_callback(us_engine_model_changed_callback);
#endif
    gtk_grid_attach(GTK_GRID(grid), engine, 0, row, 1, 1);

#ifdef HAVE_RESID
    resid_sampling = gtk_grid_get_child_at(GTK_GRID(grid), 1, row);
    if (resid_sampling != NULL) {
        gtk_widget_destroy(resid_sampling);
    }
    resid_sampling = NULL;
#endif
#ifdef HAVE_RESIDFP
    residfp_sampling = gtk_grid_get_child_at(GTK_GRID(grid), 1, row);
    if (residfp_sampling != NULL) {
        gtk_widget_destroy(residfp_sampling);
    }
    residfp_sampling = NULL;
#endif

    /* attach both lists to same place, hide what what we don't need */
#ifdef HAVE_RESID
    if (current_engine == SID_ENGINE_RESID) {
        resid_sampling = create_resid_sampling_widget();
        gtk_grid_attach(GTK_GRID(grid), resid_sampling, 1, row, 1, 1);
    }
#endif
#ifdef HAVE_RESIDFP
    if (current_engine == SID_ENGINE_RESIDFP) {
        residfp_sampling = create_residfp_sampling_widget();
        gtk_grid_attach(GTK_GRID(grid), residfp_sampling, 1, row, 1, 1);
    }
#endif

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
    if (sid_machine_can_have_multiple_sids()) {
        GtkWidget *num_sids;
        GtkWidget *addresses;

        row++;
        num_sids  = create_num_sids_widget();
        addresses = create_sid_address_widgets();
        gtk_widget_set_margin_top(addresses, 16);
        gtk_grid_attach(GTK_GRID(grid), num_sids,  2,   0, 1, 1); /* fixed at row 0 */
        gtk_grid_attach(GTK_GRID(grid), addresses, 0, row, 3, 1);
    } else {
        /* no SID table: SID #1's model on the page */
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);

        row++;
        gtk_widget_set_margin_top(box, 16);
        gtk_box_pack_start(GTK_BOX(box), label_helper("<b>SID model</b>"), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), sid_model_box_create(on_first_sid_model_changed),
                           FALSE, FALSE, 0);
        gtk_grid_attach(GTK_GRID(grid), box, 0, row, 3, 1);
    }
#endif

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
    row++;
    sid_filters = vice_gtk3_resource_check_button_new("SidFilters",
                                                        "Enable SID filter emulation");
    gtk_widget_set_margin_top(sid_filters, 16);
    gtk_widget_set_margin_bottom(sid_filters, 16);
    gtk_grid_attach(GTK_GRID(grid), sid_filters, 0, row, 1, 1);
    if (!sid_machine_can_have_multiple_sids()) {
        /* with the SID table, SID #1's "Edit..." opens the filter window */
        GtkWidget *button = gtk_button_new_with_label("Filter settings...");

        gtk_widget_set_tooltip_text(button,
                "All filter sliders of SID #1 (and of every extra SID set to"
                " \"Same as SID #1\"), the capacitors and your saved settings");
        gtk_widget_set_halign(button, GTK_ALIGN_START);
        gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
        g_signal_connect(G_OBJECT(button), "clicked",
                         G_CALLBACK(on_filter_settings_clicked), NULL);
        gtk_grid_attach(GTK_GRID(grid), button, 1, row, 1, 1);
    }

    gtk_widget_hide(sid_filters);
#endif

#if defined(HAVE_FASTSID)
    if (current_engine == SID_ENGINE_FASTSID) {
        gtk_widget_show(sid_filters);
    }
#endif
#if defined(HAVE_RESID)
    if (current_engine == SID_ENGINE_RESID) {
        gtk_widget_show(sid_filters);
    }
#endif
#if defined(HAVE_RESIDFP)
    if (current_engine == SID_ENGINE_RESIDFP) {
        gtk_widget_show(sid_filters);
    }
#endif

#if defined(HAVE_RESID) || defined(HAVE_RESID_DTV)
    resid_6581_grid = create_sliders(sliders_6581, "ReSID 6581 filter settings");
    resid_8580_grid = create_sliders(sliders_8580, "ReSID 8580 filter settings");
    gtk_grid_attach(GTK_GRID(filter_grid), resid_6581_grid, 0, 1, 3 ,1);
    gtk_grid_attach(GTK_GRID(filter_grid), resid_8580_grid, 0, 2, 3, 1);

    /* only enable appropriate widgets */
    gtk_widget_set_no_show_all(resid_6581_grid, TRUE);
    gtk_widget_set_no_show_all(resid_8580_grid, TRUE);
    gtk_widget_set_sensitive(resid_6581_grid, current_engine == SID_ENGINE_RESID);
    gtk_widget_set_sensitive(resid_8580_grid, current_engine == SID_ENGINE_RESID);
#endif

#ifdef HAVE_RESIDFP
    residfp_oldcaps = vice_gtk3_resource_check_button_new("SidResid6581OldCaps",
                                                        "Old 6581 2200pf filter capacitors");
    gtk_widget_set_margin_top(residfp_oldcaps, 16);
    gtk_widget_set_margin_bottom(residfp_oldcaps, 16);
    gtk_grid_attach(GTK_GRID(filter_grid), residfp_oldcaps, 1, 0, 1, 1);
    gtk_widget_set_sensitive(residfp_oldcaps, current_engine == SID_ENGINE_RESIDFP);

    if (chip_profile == NULL) {
        /* no SID table on this machine: the profile list goes on the page */
        row++;
        chip_profile_label = label_helper("reSIDfp-grue 6581 profile");
        gtk_grid_attach(GTK_GRID(grid), chip_profile_label, 0, row, 1, 1);
        chip_profile = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        gtk_box_pack_start(GTK_BOX(chip_profile), sid_chip_profile_combo_create(on_preset_loaded),
                           TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(chip_profile), sid_profile_io_buttons_create(on_preset_loaded),
                           FALSE, FALSE, 0);
        gtk_grid_attach(GTK_GRID(grid), chip_profile, 1, row, 1, 1);
        gtk_widget_set_sensitive(chip_profile, current_engine == SID_ENGINE_RESIDFP);
    }

    residfp_6581_grid = create_sliders(fp_sliders_6581, "reSIDfp-grue 6581 filter settings");
    {
        /* the cutoff curve graph goes with the 6581 sliders */
        GtkWidget *curve = sid_curve_widget_create();
        gtk_grid_attach(GTK_GRID(residfp_6581_grid), curve, 0, 100, 3, 1);
        gtk_widget_show_all(curve);
    }
    residfp_8580_grid = create_sliders(fp_sliders_8580, "reSIDfp-grue 8580 filter settings");
    residfp_common_grid = create_sliders(fp_sliders_common, "reSIDfp-grue settings for both models");
    gtk_grid_attach(GTK_GRID(filter_grid), residfp_6581_grid, 0, 2, 3 ,1);
    gtk_grid_attach(GTK_GRID(filter_grid), residfp_8580_grid, 0, 3, 3, 1);
    gtk_grid_attach(GTK_GRID(filter_grid), residfp_common_grid, 0, 4, 3, 1);
    gtk_widget_set_no_show_all(residfp_common_grid, TRUE);
    residfp_caps_grid = create_residfp_caps_widget();
    gtk_grid_attach(GTK_GRID(filter_grid), residfp_caps_grid, 0, 5, 3, 1);
    gtk_widget_set_no_show_all(residfp_caps_grid, TRUE);
    gtk_widget_set_sensitive(residfp_caps_grid, current_engine == SID_ENGINE_RESIDFP);
#endif

#if defined(HAVE_RESID) || defined(HAVE_RESIDFP)
    gtk_grid_attach(GTK_GRID(filter_grid), create_presets_block(), 0, 6, 3, 1);
#endif
#ifdef HAVE_RESIDFP

    /* only enable appropriate widgets */
    gtk_widget_set_no_show_all(residfp_6581_grid, TRUE);
    gtk_widget_set_no_show_all(residfp_8580_grid, TRUE);
    gtk_widget_set_sensitive(residfp_6581_grid, current_engine == SID_ENGINE_RESIDFP);
    gtk_widget_set_sensitive(residfp_8580_grid, current_engine == SID_ENGINE_RESIDFP);

    if (current_engine == SID_ENGINE_RESIDFP) {
        gtk_widget_show(residfp_oldcaps);
    } else {
        gtk_widget_hide(residfp_oldcaps);
    }
    chip_profile_set_visible(current_engine == SID_ENGINE_RESIDFP);
#endif


/* FIXME: HardSID options are missing */

#ifdef HAVE_USBSID
    us_switches = create_us_switches_widget();
    us_diffsizes = create_us_diffsizes_widget();
    us_buffsizes = create_us_buffsizes_widget();

    gtk_grid_attach(GTK_GRID(grid), us_switches, 0, row + 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), us_diffsizes, 1, row + 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), us_buffsizes, 2, row + 1, 1, 1);

    gtk_widget_set_sensitive(us_switches, current_engine == SID_ENGINE_USBSID);
    gtk_widget_set_sensitive(us_diffsizes, current_engine == SID_ENGINE_USBSID);
    gtk_widget_set_sensitive(us_buffsizes, current_engine == SID_ENGINE_USBSID);

    us_boards = create_us_boards_widget();
    gtk_widget_set_margin_top(us_boards, 16);
    gtk_grid_attach(GTK_GRID(grid), us_boards, 0, row + 2, 3, 1);
    gtk_widget_set_sensitive(us_boards, current_engine == SID_ENGINE_USBSID);
    /* only shown with more than one board, hidden from show_all() below */
    gtk_widget_set_no_show_all(us_boards, TRUE);
    if (usbsid_board_count() <= 1) {
        gtk_widget_hide(us_boards);
    }
#endif

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
    if (machine_class != VICE_MACHINE_PLUS4 &&
            machine_class != VICE_MACHINE_CBM5x0 &&
            machine_class != VICE_MACHINE_CBM6x0) {
        /* set sensitivity of SID address widgets */
        update_sid_addresses_sensitivity(current_stereo);
    }
#endif

    gtk_widget_show_all(grid);
    create_filter_window(filter_grid);
    g_signal_connect(G_OBJECT(grid), "destroy", G_CALLBACK(on_sid_page_destroy), NULL);
    update_filter_widgets();
    return grid;
}
