/** \file   sidfilterpresets.c
 * \brief   Saved SID filter settings ("My settings")
 *
 * Every filter-related resource, saved under a name to sidfilter-presets.txt
 * in the user configuration directory, one per line:
 *     name<TAB>Resource=value;Resource=value;...
 * The SID engine and model are not part of a preset. Used by the VSID SID
 * panel and the Settings > Audio > SID page; both see the same presets.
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
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "archdep.h"
#include "lib.h"
#include "log.h"
#include "resources.h"
#include "util.h"
#include "vice_gtk3.h"

#include "sid.h"
#include "sound.h"

#include "sidfilterpresets.h"
#include "vsidmixerwidget.h"
#include "sidprofilefile.h"


/** \brief  Resources stored in a preset (those not in this build are skipped) */
static const char *preset_resources[] = {
    "SidFilters",
    "SidResidPassband", "SidResidGain", "SidResidFilterBias",
    "SidResid8580Passband", "SidResid8580Gain", "SidResid8580FilterBias",
    "SidResid6581FilterCurve", "SidResid6581FilterRange", "SidResid8580FilterCurve",
    "SidResid6581OldCaps", "SidResidCombinedWaveformStrength",
    "SidResidFilterC1", "SidResidFilterC2", "SidResid6581DacRatio",
    "SidResid6581Snake", "SidResidResonanceStrength", "SidResid6581OpampGain",
    "SidResid6581ResonanceQ", "SidResid6581WaveOffset", "SidResid6581VoiceRange",
    "SidResid6581SummerSpread", "SidResid6581MixerSpread",
    "SidResid6581CurveK0", "SidResid6581CurveK1", "SidResid6581CurveK2",
    "SidResid6581CurveK3", "SidResid6581CurveK4", "SidResid6581CurveK5",
    "SidResid6581CurveK6", "SidResid6581CurveK7", "SidResid6581CurveK8",
    "SidResid6581DacSlope", "SidResid6581VthOffset", "SidResid6581OpampLoad",
    "SidResid6581VolumeDiv", "SidResid6581OutputStage", "SidResid6581OutputBody",
    "SidResid6581VoiceDC", "SidResid6581SummerShift", "SidResid6581DacSaturation",
    "SidResid6581LeakLevel", "SidResid6581LeakEnv0",
    NULL
};

#define MAX_PRESETS 64

static char *preset_names[MAX_PRESETS];
static char *preset_values[MAX_PRESETS];
static int preset_count = 0;

/** \brief  Name of the preset loaded or saved last (shown selected) */
static char *preset_current = NULL;

/** \brief  Path of the preset file (lib_free() it) */
static char *preset_path(void)
{
    return util_join_paths(archdep_user_config_path(), "sidfilter-presets.txt", NULL);
}

static void presets_clear(void)
{
    int i;

    for (i = 0; i < preset_count; i++) {
        lib_free(preset_names[i]);
        lib_free(preset_values[i]);
    }
    preset_count = 0;
}

/** \brief  Read the preset file */
static void presets_read(void)
{
    char *path = preset_path();
    FILE *fp;
    char line[2048];

    presets_clear();
    fp = fopen(path, "r");
    lib_free(path);
    if (fp == NULL) {
        return;
    }
    while (preset_count < MAX_PRESETS && fgets(line, sizeof line, fp) != NULL) {
        char *tab = strchr(line, '\t');
        size_t len = strlen(line);

        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (tab == NULL || tab == line) {
            continue;
        }
        *tab = '\0';
        preset_names[preset_count] = lib_strdup(line);
        preset_values[preset_count] = lib_strdup(tab + 1);
        preset_count++;
    }
    fclose(fp);
}

/** \brief  Write the preset file
 *
 * \return  TRUE on success
 */
static gboolean presets_write(void)
{
    char *path = preset_path();
    FILE *fp = fopen(path, "w");
    int i;

    if (fp == NULL) {
        log_error(LOG_DEFAULT, "Cannot write SID filter presets to %s", path);
        lib_free(path);
        return FALSE;
    }
    lib_free(path);
    for (i = 0; i < preset_count; i++) {
        fprintf(fp, "%s\t%s\n", preset_names[i], preset_values[i]);
    }
    fclose(fp);
    return TRUE;
}

/** \brief  Current values of the preset resources as "Res=val;Res=val" */
static char *presets_capture(void)
{
    GString *str = g_string_new(NULL);
    char *result;
    int i;

    for (i = 0; preset_resources[i] != NULL; i++) {
        int value;

        if (resources_query_type(preset_resources[i]) != RES_INTEGER) {
            continue;
        }
        if (resources_get_int(preset_resources[i], &value) == 0) {
            g_string_append_printf(str, "%s%s=%d", str->len ? ";" : "", preset_resources[i], value);
        }
    }
    result = lib_strdup(str->str);
    g_string_free(str, TRUE);
    return result;
}

/** \brief  Set the resources of a preset ("Res=val;Res=val")
 *
 * Resources the preset doesn't name (saved before they existed) are set to
 * their defaults, so a preset always gives the same sound.
 */
static void presets_apply(const char *values)
{
    gchar **pairs = g_strsplit(values, ";", -1);
    int i;

    for (i = 0; preset_resources[i] != NULL; i++) {
        size_t len = strlen(preset_resources[i]);
        const char *p = values;
        int named = 0;
        int def;

        while (p != NULL && *p != '\0') {
            if (strncmp(p, preset_resources[i], len) == 0 && p[len] == '=') {
                named = 1;
                break;
            }
            p = strchr(p, ';');
            if (p != NULL) {
                p++;
            }
        }
        if (!named && resources_query_type(preset_resources[i]) == RES_INTEGER
                && resources_get_default_value(preset_resources[i], &def) == 0) {
            resources_set_int(preset_resources[i], def);
        }
    }

    for (i = 0; pairs[i] != NULL; i++) {
        gchar *eq = strchr(pairs[i], '=');
        int k;

        if (eq == NULL) {
            continue;
        }
        *eq = '\0';
        /* only the resources a preset may set */
        for (k = 0; preset_resources[k] != NULL; k++) {
            if (strcmp(preset_resources[k], pairs[i]) == 0) {
                if (resources_query_type(pairs[i]) == RES_INTEGER) {
                    resources_set_int(pairs[i], atoi(eq + 1));
                }
                break;
            }
        }
    }
    g_strfreev(pairs);
}

static int presets_find(const char *name)
{
    int i;

    for (i = 0; i < preset_count; i++) {
        if (strcmp(preset_names[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

static void set_current_preset(const char *name)
{
    if (preset_current != NULL) {
        lib_free(preset_current);
    }
    preset_current = (name != NULL) ? lib_strdup(name) : NULL;
}


/* ---- widget -------------------------------------------------------------- */

typedef void (*loaded_cb_t)(void);

static GtkWidget *get_child(GtkWidget *grid, const char *key)
{
    return GTK_WIDGET(g_object_get_data(G_OBJECT(grid), key));
}

static void set_status(GtkWidget *grid, const char *text)
{
    gtk_label_set_text(GTK_LABEL(get_child(grid, "status")), text);
}

static void on_preset_changed(GtkComboBox *combo, gpointer grid);

/** \brief  Fill the list from the preset file, selecting the current one */
static void refill_combo(GtkWidget *grid)
{
    GtkWidget *combo = get_child(grid, "combo");
    gulong handler = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(grid), "handler"));
    char id[16];
    int i;

    presets_read();
    g_signal_handler_block(combo, handler);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
    for (i = 0; i < preset_count; i++) {
        g_snprintf(id, sizeof id, "%d", i);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), id, preset_names[i]);
        if (preset_current != NULL && strcmp(preset_current, preset_names[i]) == 0) {
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), id);
        }
    }
    g_signal_handler_unblock(combo, handler);
    gtk_widget_set_tooltip_text(combo, preset_count > 0
            ? "Choose saved filter settings to load them"
            : "No saved filter settings yet: type a name below and press Save");
}

/** \brief  A preset was chosen in the list: load it */
static void on_preset_changed(GtkComboBox *combo, gpointer grid)
{
    gchar *name = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo));
    loaded_cb_t cb;
    int i;

    if (name == NULL) {
        return;
    }
    presets_read();
    i = presets_find(name);
    if (i >= 0) {
        presets_apply(preset_values[i]);
        set_current_preset(name);
        gtk_entry_set_text(GTK_ENTRY(get_child(grid, "entry")), name);
        set_status(grid, "Loaded.");
        cb = (loaded_cb_t)g_object_get_data(G_OBJECT(grid), "loaded");
        if (cb != NULL) {
            cb();
        }
    }
    g_free(name);
}

/** \brief  Save the current settings under the name in the entry */
static void on_preset_save(GtkWidget *widget, gpointer grid)
{
    gchar *name = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(get_child(grid, "entry")))));
    char *values;
    char *p;
    int i;

    /* a name is one line without tabs */
    for (p = name; *p != '\0'; p++) {
        if (*p == '\t' || *p == '\n' || *p == '\r') {
            *p = ' ';
        }
    }
    presets_read();
    if (*name == '\0') {
        g_free(name);
        name = g_strdup_printf("My filter %d", preset_count + 1);
    }

    values = presets_capture();
    i = presets_find(name);
    if (i >= 0) {
        lib_free(preset_values[i]);
        preset_values[i] = values;
    } else if (preset_count < MAX_PRESETS) {
        preset_names[preset_count] = lib_strdup(name);
        preset_values[preset_count] = values;
        preset_count++;
    } else {
        lib_free(values);
        set_status(grid, "No room for more presets; delete one first.");
        g_free(name);
        return;
    }
    if (presets_write()) {
        set_current_preset(name);
        gtk_entry_set_text(GTK_ENTRY(get_child(grid, "entry")), name);
        refill_combo(grid);
        set_status(grid, "Saved.");
    } else {
        set_status(grid, "Could not write the preset file (see the log).");
    }
    g_free(name);
}

/** \brief  Delete the preset selected in the list */
static void on_preset_delete(GtkWidget *button, gpointer grid)
{
    gchar *name = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(get_child(grid, "combo")));
    int i;

    if (name == NULL) {
        set_status(grid, "Choose a preset to delete.");
        return;
    }
    presets_read();
    i = presets_find(name);
    if (i >= 0) {
        lib_free(preset_names[i]);
        lib_free(preset_values[i]);
        for (; i < preset_count - 1; i++) {
            preset_names[i] = preset_names[i + 1];
            preset_values[i] = preset_values[i + 1];
        }
        preset_count--;
        presets_write();
    }
    set_current_preset(NULL);
    refill_combo(grid);
    set_status(grid, "Deleted.");
    g_free(name);
}

GtkWidget *sid_filter_presets_widget_create(void (*on_loaded)(void))
{
    GtkWidget *grid;
    GtkWidget *combo;
    GtkWidget *entry;
    GtkWidget *button;
    GtkWidget *status;
    gulong handler;

    grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 4);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    gtk_widget_set_hexpand(grid, TRUE);
    g_object_set_data(G_OBJECT(grid), "loaded", (gpointer)on_loaded);

    combo = gtk_combo_box_text_new();
    gtk_widget_set_hexpand(combo, TRUE);
    g_object_set_data(G_OBJECT(grid), "combo", combo);
    button = gtk_button_new_with_label("Delete");
    gtk_widget_set_tooltip_text(button, "Delete the chosen settings");
    g_signal_connect(button, "clicked", G_CALLBACK(on_preset_delete), grid);
    gtk_grid_attach(GTK_GRID(grid), combo, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), button, 1, 0, 1, 1);

    entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Name for the current settings");
    gtk_widget_set_hexpand(entry, TRUE);
    if (preset_current != NULL) {
        gtk_entry_set_text(GTK_ENTRY(entry), preset_current);
    }
    g_object_set_data(G_OBJECT(grid), "entry", entry);
    button = gtk_button_new_with_label("Save");
    gtk_widget_set_tooltip_text(button,
            "Save all filter settings (sliders, caps, DAC kink, snake, resonance,"
            " filter on/off) under this name. The same name overwrites.");
    g_signal_connect(button, "clicked", G_CALLBACK(on_preset_save), grid);
    g_signal_connect(entry, "activate", G_CALLBACK(on_preset_save), grid);
    gtk_grid_attach(GTK_GRID(grid), entry, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), button, 1, 1, 1, 1);

    status = gtk_label_new(NULL);
    gtk_widget_set_halign(status, GTK_ALIGN_START);
    g_object_set_data(G_OBJECT(grid), "status", status);
    gtk_grid_attach(GTK_GRID(grid), status, 0, 2, 2, 1);

    handler = g_signal_connect(combo, "changed", G_CALLBACK(on_preset_changed), grid);
    g_object_set_data(G_OBJECT(grid), "handler", GSIZE_TO_POINTER(handler));
    refill_combo(grid);

    gtk_widget_show_all(grid);
    return grid;
}


#ifdef HAVE_RESIDFP
/** \brief  A reSIDfp 6581 chip profile: a name and its filter values
 *
 * The values are "Resource=value;..." like a saved filter setting; every
 * resource of profile_resources[] the profile doesn't name is set to its
 * default, so a profile always gives the same sound. Only reSIDfp 6581
 * values (and the capacitors) are touched, not the 8580 or reSID ones.
 */
typedef struct {
    const char *name;
    const char *values;
} chip_profile_t;

/** \brief  A profile in the list: a built-in one or an imported file */
typedef struct {
    char *name;         /**< shown name */
    char *values;       /**< "Resource=value;..." */
    char *path;         /**< imported: its file in the profile folder, else NULL */
    char *chip;         /**< imported: chip markings, or NULL */
    char *description;  /**< imported: description, or NULL */
} profile_entry_t;

/** \brief  Built-in and imported profiles (rebuilt by profiles_rebuild()) */
static GPtrArray *profile_list = NULL;

/** \brief  Name of the last selected profile (shared by the settings page and
 *          VSID), or NULL */
static char *chip_profile_selected = NULL;

/** \brief  Remember SID #1's profile, also for the next run (SidProfile) */
static void chip_profile_remember(const char *name)
{
    g_free(chip_profile_selected);
    chip_profile_selected = g_strdup(name);
    resources_set_string("SidProfile", name != NULL ? name : "");
}

/** \brief  After a start: SID #1's profile of the last run (SidProfile) */
static void chip_profile_recall(void)
{
    const char *name = NULL;

    if (chip_profile_selected == NULL
            && resources_get_string("SidProfile", &name) == 0
            && name != NULL && *name != '\0') {
        chip_profile_selected = g_strdup(name);
    }
}

/** \brief  Folder of the last imported or exported profile file (this run
 *          only), or NULL: the Import/Export file dialogs open there */
static char *profile_last_dir = NULL;

/** \brief  Remember the folder of \a filename for the next file dialog */
static void profile_last_dir_update(const char *filename)
{
    g_free(profile_last_dir);
    profile_last_dir = g_path_get_dirname(filename);
}

/** \brief  Resources a chip profile sets */
static const char * const profile_resources[] = {
    "SidResid6581FilterCurve", "SidResid6581FilterRange", "SidResid6581DacRatio",
    "SidResid6581Snake", "SidResid6581OpampGain", "SidResid6581ResonanceQ",
    "SidResid6581WaveOffset", "SidResid6581VoiceRange", "SidResid6581SummerSpread",
    "SidResid6581MixerSpread", "SidResidResonanceStrength",
    "SidResidCombinedWaveformStrength", "SidResidFilterC1", "SidResidFilterC2",
    "SidResid6581CurveK0", "SidResid6581CurveK1", "SidResid6581CurveK2",
    "SidResid6581CurveK3", "SidResid6581CurveK4", "SidResid6581CurveK5",
    "SidResid6581CurveK6", "SidResid6581CurveK7", "SidResid6581CurveK8",
    "SidResid6581DacSlope", "SidResid6581VthOffset", "SidResid6581OpampLoad",
    "SidResid6581VolumeDiv", "SidResid6581OutputStage", "SidResid6581OutputBody",
    "SidResid6581VoiceDC", "SidResid6581SummerShift", "SidResid6581DacSaturation",
    "SidResid6581LeakLevel", "SidResid6581LeakEnv0",
    NULL
};

/** \brief  Chip profiles, fitted to recordings of real chips
 *
 * Each one is a real chip, fitted with the fork's fit tools
 * (vice/out/fitwork) to its recording of the frame-exact SID test program.
 */
static const chip_profile_t chip_profiles[] = {
    { "reSIDfp default", "" },
    /* An average 6581 (11 Dec 2026): not one chip but the 16 working 6581s
     * recorded with the frame-exact test (grue's, Trurl's and Rixa's; chips 7
     * and 8, oscillating and latching, left out). The cutoff map is fitted to
     * the average chip's cutoff curve: for every cutoff frequency 1-11 kHz
     * the mean FC setting at which the chips reach it (LP/HP noise crossing,
     * as Antti Lankila measured his curves); error 0.05 octaves. Stock reSIDfp
     * reaches the same frequencies about 240 FC steps lower: it is brighter
     * than 12-13 of the 16 chips. Every other setting is the median of the 16
     * chips' profiles, except three moved a little (OpampGain 909 -> 874,
     * VoiceRange 1664 -> 1604, SummerShift 0 -> -100) because the plain
     * medians dropped two lead notes of the test's music part an octave
     * (-32 / -29 dB re the note, healthy chips -44 or lower): now -45 dB or
     * lower, Wizball #4 -40 dB (real chips -39). */
    { "6581 average (16 chips)",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=670;"
      "SidResid6581DacRatio=2213;SidResid6581Snake=915;"
      "SidResid6581OpampGain=874;SidResid6581ResonanceQ=1087;"
      "SidResid6581WaveOffset=1568;SidResid6581VoiceRange=1604;"
      "SidResid6581SummerSpread=1312;SidResid6581SummerShift=-100;"
      "SidResid6581CurveK0=582;SidResid6581CurveK1=137;"
      "SidResid6581CurveK2=-62;SidResid6581CurveK3=-348;"
      "SidResid6581CurveK4=-515;SidResid6581CurveK5=-628;"
      "SidResid6581CurveK6=-554;SidResid6581CurveK7=69;"
      "SidResid6581CurveK8=-207;SidResid6581DacSlope=1839;"
      "SidResid6581VthOffset=1;SidResid6581DacSaturation=0" },
    /* Retired on 10 Dec 2026 (after v3.10-gsync-21): the eight profiles fitted
     * to music alone, before the test program ("6581R3", "6581R3 Spijkerhoek",
     * "6581R3 (5 tunes)", "6581R3 Wizball", "6581R4", "6581R4 Barbarian",
     * "6581R4 Hard Track", "6581R4 Distorted"), and the first fits of the
     * five chips that were refitted later. Those refits were called
     * "... map" up to gsync-21 and have the plain name now. Every retired
     * profile is still an XML file to import (sidtest page, and the gsync-21
     * sources). */
    /* A real MOS 6581 1283; KOREA AH112716 (chip 3 of the fork's test
     * recordings, grue's chip, recorded on an Ultimate 64), 2026-12-03: fitted
     * to the frame-exact filter test. Filter test 4.05 -> 1.75 dB; six tunes
     * recorded on the chip, not used in the fit, 3.68 -> 2.59 dB (reSIDfp
     * default -> this). */
    /* The same chip with its cutoff map (filter range, snake, curve knots) refitted
     * on 7 Dec 2026 to the cutoff at resonance 0 and the resonance-15 sweeps of a
     * warm test v10 recording; everything else as the first fit. Warm tunes
     * (17, Dune left out) 2.511 -> 2.456.
     * 11 Dec 2026: refitted with the least-squares fitter (all settings at
     * once, octave-drop checks in its model) to the warm test program 15
     * recording: test error 0.135 -> 0.085 (drive 0.23 -> 0.09), Wizball
     * still clean, no octave drops the chip does not have. Warm tunes
     * 3.289 -> 3.148, better on 17 of 18 (BMX 2.14 -> 1.83, Dune 3.66 ->
     * 3.26, Wizball 3.24 -> 2.89). The DAC slope is at its limit (2000). */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.114 -> 0.085 (with the music part), tunes on this chip
     * 3.72 -> 3.11 (Alien 16.3 -> 5.5). */
    { "6581 1283 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=671;"
      "SidResid6581DacRatio=2288;SidResid6581Snake=971;"
      "SidResid6581OpampGain=843;SidResid6581ResonanceQ=1058;"
      "SidResid6581WaveOffset=1376;SidResid6581VoiceRange=1404;"
      "SidResid6581SummerSpread=1679;SidResid6581SummerShift=-1;"
      "SidResid6581MixerSpread=638;SidResid6581CurveK0=574;"
      "SidResid6581CurveK1=128;SidResid6581CurveK2=-130;"
      "SidResid6581CurveK3=-431;SidResid6581CurveK4=-581;"
      "SidResid6581CurveK5=-763;SidResid6581CurveK6=-720;"
      "SidResid6581CurveK7=-604;SidResid6581CurveK8=754;"
      "SidResid6581DacSlope=2000;SidResid6581VthOffset=-95;"
      "SidResid6581DacSaturation=0" },
    /* A real MOS 6581 23/83; KOREA AH215709 (chip 4 of the fork's test
     * recordings, grue's chip, recorded on an Ultimate 64), 2026-12-03: fitted
     * to the frame-exact filter test. Filter test 5.30 -> 1.90 dB; six tunes
     * recorded on the chip, not used in the fit, 4.85 -> 3.17 dB (reSIDfp
     * default -> this). */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.259 -> 0.156, tunes on this chip 3.30 -> 3.02 (Wizball
     * 13.8 -> 9.8): it now drops an octave on the same lead notes as the
     * real chip does. */
    { "6581 2383 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=612;"
      "SidResid6581DacRatio=2263;SidResid6581Snake=1010;"
      "SidResid6581OpampGain=871;SidResid6581ResonanceQ=978;"
      "SidResid6581WaveOffset=1738;SidResid6581VoiceRange=1758;"
      "SidResid6581SummerSpread=1619;SidResid6581SummerShift=173;"
      "SidResid6581MixerSpread=538;SidResid6581CurveK0=419;"
      "SidResid6581CurveK1=161;SidResid6581CurveK2=53;SidResid6581CurveK3=-139;"
      "SidResid6581CurveK4=-228;SidResid6581CurveK5=-298;"
      "SidResid6581CurveK6=-9;SidResid6581CurveK7=1000;"
      "SidResid6581CurveK8=-762;SidResid6581DacSlope=1823;"
      "SidResid6581VthOffset=50;SidResid6581DacSaturation=0" },
    /* A real MOS 6581 3284; THAILAND TH285562 (chip 5 of the fork's test
     * recordings, grue's chip, recorded on an Ultimate 64), 2026-12-03: fitted
     * to the frame-exact filter test. Filter test 4.87 -> 1.75 dB; six tunes
     * recorded on the chip, not used in the fit, 4.01 -> 2.62 dB (reSIDfp
     * default -> this). */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.226 -> 0.082, tunes on this chip 4.35 -> 4.19. */
    { "6581 3284 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=592;"
      "SidResid6581Snake=918;SidResid6581OpampGain=916;"
      "SidResid6581ResonanceQ=990;SidResid6581WaveOffset=1075;"
      "SidResid6581VoiceRange=1600;SidResid6581SummerSpread=1435;"
      "SidResid6581SummerShift=6;SidResid6581MixerSpread=699;"
      "SidResid6581CurveK0=430;SidResid6581CurveK1=207;SidResid6581CurveK2=-54;"
      "SidResid6581CurveK3=-256;SidResid6581CurveK4=-391;"
      "SidResid6581CurveK5=-386;SidResid6581CurveK6=-328;"
      "SidResid6581CurveK7=576;SidResid6581CurveK8=992;"
      "SidResid6581DacSlope=1743;SidResid6581VthOffset=-200;"
      "SidResid6581DacSaturation=0" },
    /* A real MOS 6581 3384; TAIWAN GH315165 (chip 9 of the fork's test
     * recordings, grue's chip, recorded on an Ultimate 64), 2026-12-03: fitted
     * to the frame-exact filter test. Filter test 4.15 -> 1.83 dB; six tunes
     * recorded on the chip, not used in the fit, 4.39 -> 2.90 dB (reSIDfp
     * default -> this). */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.180 -> 0.106, tunes on this chip 4.54 -> 4.37. */
    { "6581 3384 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=651;"
      "SidResid6581DacRatio=2188;SidResid6581Snake=872;"
      "SidResid6581OpampGain=910;SidResid6581ResonanceQ=916;"
      "SidResid6581WaveOffset=1451;SidResid6581VoiceRange=1759;"
      "SidResid6581SummerSpread=1862;SidResid6581SummerShift=7;"
      "SidResid6581MixerSpread=1006;SidResid6581CurveK0=329;"
      "SidResid6581CurveK1=145;SidResid6581CurveK2=1;SidResid6581CurveK3=-283;"
      "SidResid6581CurveK4=-444;SidResid6581CurveK5=-538;"
      "SidResid6581CurveK6=-506;SidResid6581CurveK7=877;"
      "SidResid6581CurveK8=-1000;SidResid6581DacSlope=1916;"
      "SidResid6581VthOffset=15;SidResid6581DacSaturation=0" },
    /* A real MOS 6581 3484; TAIWAN GH331166 2 (chip 10 of the fork's test
     * recordings, grue's chip, recorded on an Ultimate 64), 2026-12-03: fitted
     * to the frame-exact filter test. Filter test 10.31 -> 2.12 dB; six tunes
     * recorded on the chip, not used in the fit, 7.03 -> 3.11 dB (reSIDfp
     * default -> this). */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.162 -> 0.099, tunes on this chip 4.79 -> 4.67. */
    { "6581 3484 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=693;"
      "SidResid6581DacRatio=2038;SidResid6581Snake=734;"
      "SidResid6581OpampGain=818;SidResid6581ResonanceQ=1148;"
      "SidResid6581WaveOffset=1557;SidResid6581VoiceRange=1503;"
      "SidResid6581SummerSpread=1729;SidResid6581SummerShift=-3;"
      "SidResid6581MixerSpread=574;SidResid6581CurveK0=327;"
      "SidResid6581CurveK1=422;SidResid6581CurveK2=93;SidResid6581CurveK3=-146;"
      "SidResid6581CurveK4=-436;SidResid6581CurveK5=-637;"
      "SidResid6581CurveK6=-775;SidResid6581CurveK7=-464;"
      "SidResid6581CurveK8=800;SidResid6581DacSlope=1960;"
      "SidResid6581VthOffset=260;SidResid6581DacSaturation=0" },
    /* A real MOS 6581 0784 (Korea; chip 18 of the fork's test recordings,
     * recorded by Trurl on his C64, board 250407 rev C), 2026-12-03:
     * fitted to the frame-exact filter test. A very dark chip: the cutoff
     * stays at ~260 Hz up to FC ~600 and reaches 2 kHz only at FC ~1150, yet
     * rises to ~19 kHz at the top; the profile tops out near 16 kHz (the
     * same chip as Antti Lankila's 2008 "6581 0784" cutoff curve, which it
     * follows closely). Built on the 1983-85
     * chips' shared circuit, Vth +200 mV, FilterRange 700 with the snake
     * compensating, no waveform DAC saturation. Filter test 8.96 -> 1.91 dB;
     * the chip's real Alien (Paul Clansey), not used in the fit,
     * 9.68 -> 5.52 dB (reSIDfp default -> this) */
    { "6581 0784 Trurl",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=700;SidResid6581DacRatio=2288;"
      "SidResid6581DacSlope=1839;SidResid6581VthOffset=200;SidResid6581Snake=660;"
      "SidResid6581OpampGain=909;SidResid6581ResonanceQ=1252;SidResid6581WaveOffset=1568;"
      "SidResid6581VoiceRange=1949;SidResid6581SummerSpread=1275;"
      "SidResid6581CurveK0=200;SidResid6581CurveK1=-76;SidResid6581CurveK2=-327;"
      "SidResid6581CurveK3=-378;SidResid6581CurveK4=-303;SidResid6581CurveK5=-479;"
      "SidResid6581CurveK6=-555;SidResid6581CurveK7=1000;SidResid6581CurveK8=1000;"
      "SidResid6581DacSaturation=0" },
    /* A real MOS 6581 CBM 1185; KOREA AH425575 3 (chip 6 of the fork's test
     * recordings, grue's chip, recorded on an Ultimate 64), 2026-12-03: fitted
     * to the frame-exact filter test. Filter test 5.33 -> 1.93 dB; six tunes
     * recorded on the chip, not used in the fit, 4.43 -> 2.33 dB (reSIDfp
     * default -> this). */
    /* The same chip refitted on 8 Dec 2026: the cutoff map (snake, curve knots),
     * the drive (voice range, summer spread) and the mixer spread (mixed filter
     * modes, test program 18) together, to a warm test v10 recording; approved
     * by ear. Warm tunes (18) 2.289 -> 2.095 against the first fit, better
     * on 17 (Game Over 1.85 -> 1.28, Dune 2.60 -> 2.11, Wizball 2.81 -> 2.45,
     * Gloria 2.31 -> 2.01; 4-Mat's Filter 3.00 -> 3.18). */
    { "6581 1185 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=700;SidResid6581DacRatio=2238;"
      "SidResid6581Snake=1164;SidResid6581OpampGain=909;SidResid6581ResonanceQ=1195;"
      "SidResid6581WaveOffset=1600;SidResid6581VoiceRange=1703;"
      "SidResid6581SummerSpread=1688;SidResid6581MixerSpread=1000;"
      "SidResid6581CurveK0=425;SidResid6581CurveK1=149;"
      "SidResid6581CurveK2=-127;SidResid6581CurveK3=-365;SidResid6581CurveK4=-528;"
      "SidResid6581CurveK5=-679;SidResid6581CurveK6=-755;SidResid6581CurveK7=1000;"
      "SidResid6581CurveK8=1000;SidResid6581DacSlope=1839;SidResid6581VthOffset=-220;"
      "SidResid6581DacSaturation=0" },
    /* A real MOS 6581 CBM 2185; KOREA AH195852 3 (chip 11 of the fork's test
     * recordings, grue's chip, recorded on an Ultimate 64), 2026-12-03: the
     * 1983-85 chips' shared circuit fit with this chip's own values. Filter test
     * 4.86 -> 2.30 dB; six tunes recorded on the chip, not used in the fit, 4.51
     * -> 2.67 dB (reSIDfp default -> this). */
    /* The same chip with its cutoff map (snake, curve knots) refitted on 7 Dec
     * 2026 to the cutoff at resonance 0 and the resonance-15 sweeps of a warm test
     * v10 recording; everything else as the first fit. Warm tunes (17, Dune
     * left out) 2.673 -> 2.512 (BMX 1.84 -> 1.75, Hard Track 2.93 -> 2.24).
     * 11 Dec 2026: refitted with the least-squares fitter (all settings at
     * once, octave-drop checks in its model): test error 0.179 -> 0.120,
     * Wizball's octave-drop term 0.154 -> 0, no octave drops the chip does
     * not have. Warm tunes 3.159 -> 3.147, better on 12 of 18 (Gloria 2.70
     * -> 2.53, Wizball 2.73 -> 2.64). Fitting on to 0.101 (more drive)
     * made the tunes worse (3.198), so it stops here. Knot K7 at its limit
     * (+1000). */
    { "6581 2185 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=297;"
      "SidResid6581DacRatio=2238;SidResid6581Snake=1716;"
      "SidResid6581OpampGain=879;SidResid6581ResonanceQ=1010;"
      "SidResid6581WaveOffset=1676;SidResid6581VoiceRange=1764;"
      "SidResid6581SummerSpread=1333;SidResid6581SummerShift=1;"
      "SidResid6581MixerSpread=73;SidResid6581CurveK0=365;"
      "SidResid6581CurveK1=-31;SidResid6581CurveK2=-184;"
      "SidResid6581CurveK3=-406;SidResid6581CurveK4=-457;"
      "SidResid6581CurveK5=-333;SidResid6581CurveK6=546;"
      "SidResid6581CurveK7=1000;SidResid6581CurveK8=-141;"
      "SidResid6581DacSlope=1881;SidResid6581VthOffset=-80;"
      "SidResid6581DacSaturation=0" },
    /* A real MOS 6581 0586 (chip 19 of the fork's test recordings, recorded by
     * Rixa), 2026-12-03: fitted to the frame-exact filter test. Filter test 5.05
     * -> 1.84 dB (reSIDfp default -> this). */
    /* The same chip with its cutoff map (snake, curve knots) refitted on 7 Dec
     * 2026 to Rixa's test v10 recording (SIDFX, PAL C64 250425): cutoff error at
     * resonance 0 0.17 -> 0.05 octaves, resonance-15 sweeps as before; everything
     * else as the first fit.
     * 11 Dec 2026: refitted with the least-squares fitter (all settings at
     * once, octave-drop checks in its model): test error 0.161 -> 0.104
     * (bandpass and drive), Wizball still clean, no octave drops the chip
     * does not have. Rixa's two tune recordings of the chip: Gloria 2.62 ->
     * 2.38, 4mat 4.08 -> 3.66. Knot K7 at its limit (-1000) as before. */
    { "6581 0586 Rixa",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=659;"
      "SidResid6581DacRatio=2213;SidResid6581Snake=844;"
      "SidResid6581OpampGain=852;SidResid6581ResonanceQ=987;"
      "SidResid6581WaveOffset=1608;SidResid6581VoiceRange=1395;"
      "SidResid6581SummerSpread=1934;SidResid6581SummerShift=66;"
      "SidResid6581MixerSpread=469;SidResid6581CurveK0=497;"
      "SidResid6581CurveK1=212;SidResid6581CurveK2=76;SidResid6581CurveK3=-236;"
      "SidResid6581CurveK4=-428;SidResid6581CurveK5=-656;"
      "SidResid6581CurveK6=-813;SidResid6581CurveK7=-1000;"
      "SidResid6581CurveK8=-947;SidResid6581DacSlope=1868;"
      "SidResid6581VthOffset=20;SidResid6581DacSaturation=0" },
    /* A real 6581R3 4885, the rest of the markings painted over (chip 21 of
     * the fork's test recordings, recorded by Rixa in a PAL C128),
     * 2026-12-04: fitted to the frame-exact filter test. Filter test 6.49
     * -> 1.99 dB (reSIDfp default -> this). */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.199 -> 0.110, Wizball clean. No tune recordings. */
    { "6581R3 4885 Rixa",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=620;"
      "SidResid6581DacRatio=2213;SidResid6581Snake=901;"
      "SidResid6581OpampGain=845;SidResid6581ResonanceQ=1030;"
      "SidResid6581WaveOffset=1767;SidResid6581VoiceRange=1543;"
      "SidResid6581SummerSpread=2000;SidResid6581SummerShift=86;"
      "SidResid6581MixerSpread=630;SidResid6581CurveK0=592;"
      "SidResid6581CurveK1=404;SidResid6581CurveK2=184;"
      "SidResid6581CurveK3=-102;SidResid6581CurveK4=-288;"
      "SidResid6581CurveK5=-437;SidResid6581CurveK6=-302;"
      "SidResid6581CurveK7=683;SidResid6581CurveK8=-690;"
      "SidResid6581DacSlope=1971;SidResid6581VthOffset=120;"
      "SidResid6581DacSaturation=0" },
    /* A real MOS 6581R3 4885; KOREA AH457861 HC-30 (chip 2 of the fork's test
     * recordings, grue's chip, recorded on an Ultimate 64), 2026-12-03: fitted
     * to the frame-exact filter test. Filter test 5.02 -> 1.77 dB; six tunes
     * recorded on the chip, not used in the fit, 4.64 -> 2.86 dB (reSIDfp
     * default -> this). */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.198 -> 0.110, tunes on this chip 3.15 -> 3.13 (mixed: Dune,
     * Game Over better, Gloria worse), octave drops close to the chip. */
    { "6581R3 4885 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=693;"
      "SidResid6581DacRatio=2226;SidResid6581Snake=935;"
      "SidResid6581OpampGain=905;SidResid6581ResonanceQ=1060;"
      "SidResid6581WaveOffset=1593;SidResid6581VoiceRange=1413;"
      "SidResid6581SummerSpread=1908;SidResid6581SummerShift=1;"
      "SidResid6581MixerSpread=560;SidResid6581CurveK0=411;"
      "SidResid6581CurveK1=326;SidResid6581CurveK2=120;"
      "SidResid6581CurveK3=-149;SidResid6581CurveK4=-303;"
      "SidResid6581CurveK5=-451;SidResid6581CurveK6=-423;"
      "SidResid6581CurveK7=-502;SidResid6581CurveK8=-696;"
      "SidResid6581DacSlope=1833;SidResid6581VthOffset=20;"
      "SidResid6581DacSaturation=0" },
    /* A real MOS 6581R3 0686; HONG KONG HH021863 HC-30 (chip 12 of the fork's
     * test recordings, grue's chip, recorded on an Ultimate 64), 2026-12-03: the
     * 1983-85 chips' shared circuit fit with this chip's own values. Filter test
     * 6.75 -> 3.44 dB; six tunes recorded on the chip, not used in the fit, 4.71
     * -> 2.87 dB (reSIDfp default -> this). */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.168 -> 0.069, tunes on this chip 4.55 -> 4.22, one
     * false octave row gone. */
    { "6581R3 0686 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=643;"
      "SidResid6581DacRatio=2238;SidResid6581Snake=1198;"
      "SidResid6581OpampGain=922;SidResid6581ResonanceQ=995;"
      "SidResid6581WaveOffset=785;SidResid6581VoiceRange=1285;"
      "SidResid6581SummerSpread=1034;SidResid6581SummerShift=19;"
      "SidResid6581MixerSpread=466;SidResid6581CurveK0=166;"
      "SidResid6581CurveK1=-9;SidResid6581CurveK2=-191;"
      "SidResid6581CurveK3=-326;SidResid6581CurveK4=-390;"
      "SidResid6581CurveK5=-417;SidResid6581CurveK6=-489;"
      "SidResid6581CurveK7=-541;SidResid6581CurveK8=1000;"
      "SidResid6581DacSlope=1553;SidResid6581VthOffset=-390;"
      "SidResid6581DacSaturation=0" },
    /* A real MOS 6581R4AR 3488 (chip 13 of the fork's test recordings, grue's
     * chip, on an Ultimate 64), 2026-12-03: fitted to the frame-exact filter test, the
     * loud resonance test and Hard Track and Gloria recorded on that chip,
     * all together. No waveform DAC saturation, the cutoff DAC span x1.75,
     * a higher FilterRange with the snake compensating (the resonance grows
     * with the level as on the chip). Filter test 5.50 -> 2.30 dB; whole
     * songs on nine real 6581R4 recordings of other chips 5.77 -> 4.23 dB
     * (reSIDfp default -> this) */
    /* The same chip with its cutoff map (snake, curve knots) refitted on 7 Dec
     * 2026 to the cutoff at resonance 0 and the resonance-15 sweeps of a warm test
     * v10 recording. 8 Dec 2026: refitted again with the mixer spread (mixed
     * filter modes, test program 18), voice range and summer spread (drive),
     * map and drive together; approved by ear. Warm tunes (18) 2.839 -> 2.721
     * against the first fit (Dune 2.60 -> 2.12, Narzod 3.04 -> 2.50,
     * BMX 2.53 -> 2.06; Wizball the same, Gloria scores a little worse but
     * sounds closer). 9 Dec 2026: polished against period doubling (the model
     * dropped Wizball's lead an octave, a real 6581 doesn't): a penalty for a
     * half-frequency undertone in the mixed filter-mode test (program 17),
     * which the real chip never shows; snake, drive and knots moved a little.
     * Warm tunes 2.721 -> 2.691, better on 11 of 18; Wizball's undertone
     * bursts weaker (11-13 s -20 -> -35 dB re the lead, real -40..-44; 5 s
     * -26 -> -30, real -60); approved by ear.
     * 10 Dec 2026: refitted with SID TEST V12's music-like part. The real
     * chip turned out to period-double itself there (three lead notes drop
     * an octave for 0.2-0.4 s: pulse width 81 %, cutoff near FC 320-360),
     * while it stays clean in Wizball. The fit now matches the chip's own
     * undertone per lead note and keeps Wizball clean: lead notes real /
     * before / now -13 / -44 / -28, -26 / -40 / -26, -17 / -33 / -16 dB;
     * Wizball 5 s -36/-30 -> -60/-53 (real -60), 11.5 s -34 -> -46 (real
     * -44). Warm tunes 2.691 -> 2.726 (BMX 1.95 -> 2.47, Alien 5.30 ->
     * 5.04); approved by ear.
     * 11 Dec 2026: refitted with the least-squares fitter (all settings at
     * once, octave-drop checks in its model): test error 0.169 -> 0.134;
     * lead notes real / before / now -13 / -28 / -14, -26 / -26 / -23,
     * -17 / -16 / -17 dB; Wizball unchanged, no octave drops the chip does
     * not have. Warm tunes 2.726 -> 2.691, better on 12 of 18 (Wizball
     * 3.44 -> 3.12, BMX 2.47 -> 2.26). */
    { "6581R4AR 3488 grue",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=732;"
      "SidResid6581DacRatio=2120;SidResid6581DacSlope=1742;"
      "SidResid6581VthOffset=1;SidResid6581Snake=924;SidResid6581OpampLoad=300;"
      "SidResid6581OpampGain=988;"
      "SidResid6581ResonanceQ=887;SidResid6581WaveOffset=1446;"
      "SidResid6581VoiceRange=1635;SidResid6581SummerSpread=1633;"
      "SidResid6581SummerShift=19;SidResid6581MixerSpread=597;"
      "SidResid6581CurveK0=177;SidResid6581CurveK1=-149;"
      "SidResid6581CurveK2=-241;SidResid6581CurveK3=-464;"
      "SidResid6581CurveK4=-634;SidResid6581CurveK5=-786;"
      "SidResid6581CurveK6=-877;SidResid6581CurveK7=-156;"
      "SidResid6581CurveK8=-670;SidResid6581DacSaturation=0" },
    /* The user's own MOS 6581R4AR 3488, long dead: the user recorded it in
     * 2008 and Antti Lankila analysed the recording into a cutoff curve
     * (reSID-fp fc-curves grue/6581r4ar.txt). Fitted to that curve, VICE
     * measured the same way (noise through LP and HP, where they cross). Only the cutoff was measured, so everything else is
     * chip 13's (a 6581R4AR of the same week); FilterRange, Vth offset, DAC
     * slope and the upper curve knots fitted: curve 1.54 -> 0.19 octaves
     * RMS (chip 13 -> this). A dark chip; tops out near 15 kHz (the chip
     * ~19 kHz). Real R4 recordings, not used in the fit, mostly closer than
     * with chip 13: Anal'ogue (maybe this very chip) 3.80 -> 3.14.
     * 10 Dec 2026: refitted so that Wizball #4's lead no longer drops an
     * octave (bursts of -17..-25 dB re the lead; now -46 or lower, like
     * every chip recorded in Wizball). Filter range, snake and the curve
     * knots fitted to Antti's curve and the Wizball undertone together. The
     * price is a higher cutoff floor: about 365 Hz at FC 0-512 where the
     * chip measured 215-270 Hz (curve 0.19 -> 0.35 octaves RMS, all of it
     * below FC 768). No Wizball recording of this chip exists; approved by
     * ear. */
    { "6581R4AR 3488 grue (dead)",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=437;SidResid6581DacRatio=2120;"
      "SidResid6581DacSlope=1825;SidResid6581VthOffset=121;SidResid6581Snake=1406;"
      "SidResid6581OpampLoad=300;SidResid6581ResonanceQ=857;SidResid6581WaveOffset=1520;"
      "SidResid6581VoiceRange=1608;SidResid6581SummerSpread=1209;SidResid6581CurveK0=375;"
      "SidResid6581CurveK1=-1;SidResid6581CurveK2=-677;SidResid6581CurveK3=-672;"
      "SidResid6581CurveK4=-728;SidResid6581CurveK5=-975;SidResid6581CurveK6=-905;"
      "SidResid6581CurveK7=-406;SidResid6581CurveK8=393;SidResid6581DacSaturation=0" },
    /* A real MOS 6581R4AR 5286 14; HONG KONG HH482121 HC-30 (chip 24 of the
     * fork's test recordings), recorded by Trurl in a PAL C128 (board REV 9)
     * with SID TEST V11, 8 Dec 2026. Started from "6581R4AR 3488 grue"
     * (the same type); the cutoff map (snake, curve knots), the drive (voice
     * range, summer spread) and the mixer spread fitted to the recording: fit
     * error 0.30 -> 0.136. That fit dropped Wizball #4's lead an octave in
     * two bursts (undertone -22 dB re the lead, real 6581s -40..-44), which
     * the test never showed; polished on 10 Dec 2026 with a penalty for that
     * undertone in Wizball against four real chips: -46/-43 dB, test fit
     * 0.136 -> 0.139. No tune recordings of this chip. */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.141 -> 0.132, Wizball clean. No tune recordings. */
    { "6581R4AR 5286 Trurl",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=762;"
      "SidResid6581DacRatio=2120;SidResid6581Snake=944;"
      "SidResid6581OpampGain=954;SidResid6581ResonanceQ=855;"
      "SidResid6581WaveOffset=1455;SidResid6581VoiceRange=1461;"
      "SidResid6581SummerSpread=1509;SidResid6581SummerShift=25;"
      "SidResid6581MixerSpread=495;SidResid6581CurveK0=315;"
      "SidResid6581CurveK1=-70;SidResid6581CurveK2=22;SidResid6581CurveK3=-244;"
      "SidResid6581CurveK4=-420;SidResid6581CurveK5=-549;"
      "SidResid6581CurveK6=-140;SidResid6581CurveK7=401;"
      "SidResid6581CurveK8=1000;SidResid6581DacSlope=1705;"
      "SidResid6581VthOffset=1;SidResid6581OpampLoad=300;"
      "SidResid6581DacSaturation=0" },
    /* A real MOS 6581R4AR 4486 14 105; HONG KONG HH422105 HC-30 (chip 25 of
     * the fork's test recordings), recorded by Trurl in a PAL C128 (board
     * REV 7) with SID TEST V11, 9 Dec 2026. Started from "6581R4AR 3488 grue"
     * (the same type); the cutoff map (snake, curve knots), the drive
     * (summer spread) and the mixer spread fitted to the recording, the rest
     * kept: fit error 0.50 -> 0.26 (the other chips' fits reach 0.10-0.14; the
     * drive and bandpass rows stay furthest off). The highest cutoff floor of
     * the R4ARs measured (FC 256 ~770 Hz, chip 13 ~400 Hz), then a slow rise.
     * No tune recordings of this chip; Wizball #4 shows no period doubling. */
    /* 11 Dec 2026: refitted with the least-squares fitter to the test v12
     * recording (all settings at once): test error 0.264 -> 0.222, Wizball clean. No tune recordings. */
    { "6581R4AR 4486 Trurl",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=697;"
      "SidResid6581DacRatio=2120;SidResid6581Snake=1718;"
      "SidResid6581OpampGain=978;SidResid6581ResonanceQ=1510;"
      "SidResid6581WaveOffset=1340;SidResid6581VoiceRange=1313;"
      "SidResid6581SummerSpread=2000;SidResid6581SummerShift=173;"
      "SidResid6581MixerSpread=1791;SidResid6581CurveK0=657;"
      "SidResid6581CurveK1=363;SidResid6581CurveK2=-28;"
      "SidResid6581CurveK3=-333;SidResid6581CurveK4=-695;"
      "SidResid6581CurveK5=-995;SidResid6581CurveK6=-1000;"
      "SidResid6581CurveK7=-1000;SidResid6581CurveK8=-218;"
      "SidResid6581DacSlope=1875;SidResid6581VthOffset=1;"
      "SidResid6581OpampLoad=300;SidResid6581DacSaturation=0" },
    /* A real CSG 6581R4AR 3789 14 119; HONG KONG HH342116 HC-30 (chip 26 of
     * the fork's test recordings), recorded by Trurl on a C64 (board 250425)
     * with a DualSID board, SID TEST V12, 10 Dec 2026. The darkest working
     * R4AR measured (LP/HP crossing at FC 1024 ~2.1 kHz, chip 13 ~3.4 kHz).
     * Started from "6581R4AR 3488 grue" as it was in gsync-21; cutoff map,
     * voice range, summer spread and mixer spread fitted to the recording
     * (fit error 0.27 -> 0.10). That fit dropped lead notes an octave where
     * the chip does not (V12's music-like part: -16 / -20 / -14 dB re the
     * note, the chip -37 / -47 / -46), so it was polished against the
     * chip's own undertone per lead note and Wizball #4's: now -42 dB or
     * lower in the lead part, Wizball -41 or lower; fit error 0.10 -> 0.12
     * on the test (cutoff curve 0.12 -> 0.16). 11 Dec: the knots sat at
     * their limits (K5/K6 -1000), so the cutoff map was refitted with the
     * DAC slope free (1750 -> 1465): fit error 0.162 -> 0.148, every knot
     * off its limit, undertone checks still clean (Wizball -37 dB or
     * lower). Then the resonance settings freed as well (op-amp gain,
     * resonance Q, wave offset, summer shift): 0.148 -> 0.136, the lead
     * notes -44 dB or lower, Wizball -37; the summer spread just off its
     * limit (1995), knot K7 now at +1000. Then refitted from the released
     * settings with the least-squares fitter (all settings at once, 35 min):
     * 0.136 -> 0.123, every knot but K6 off its limit, K7 back to +92, lead
     * notes -44 dB or lower, Wizball -38; the summer spread at its limit
     * (2000). No tune recordings of this chip. */
    { "6581R4AR 3789 Trurl",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=670;"
      "SidResid6581DacRatio=2120;SidResid6581DacSlope=1743;"
      "SidResid6581VthOffset=1;SidResid6581Snake=843;"
      "SidResid6581OpampLoad=300;SidResid6581OpampGain=893;"
      "SidResid6581ResonanceQ=902;SidResid6581WaveOffset=1535;"
      "SidResid6581VoiceRange=1682;SidResid6581SummerSpread=2000;"
      "SidResid6581SummerShift=46;SidResid6581MixerSpread=1027;"
      "SidResid6581CurveK0=339;SidResid6581CurveK1=-93;"
      "SidResid6581CurveK2=-298;SidResid6581CurveK3=-534;"
      "SidResid6581CurveK4=-729;SidResid6581CurveK5=-946;"
      "SidResid6581CurveK6=-1000;SidResid6581CurveK7=92;"
      "SidResid6581CurveK8=-47;SidResid6581DacSaturation=0" },
    { NULL, NULL }
};

/** \brief  Value a profile gives a resource
 *
 * \param[in]   values      profile values ("Res=val;...")
 * \param[in]   resource    resource name
 * \param[out]  value       the value (named, or the resource's default)
 *
 * \return  0 on success, -1 if the resource doesn't exist in this build
 */
static int chip_profile_value(const char *values, const char *resource, int *value)
{
    size_t len = strlen(resource);
    const char *p = values;

    while (p != NULL && *p != '\0') {
        if (strncmp(p, resource, len) == 0 && p[len] == '=') {
            *value = atoi(p + len + 1);
            return 0;
        }
        p = strchr(p, ';');
        if (p != NULL) {
            p++;
        }
    }
    if (resources_query_type(resource) != RES_INTEGER) {
        return -1;
    }
    return resources_get_default_value(resource, value);
}

/** \brief  Set the resources of a chip profile */
static void chip_profile_apply(const char *values)
{
    int i;
    int value;

    for (i = 0; profile_resources[i] != NULL; i++) {
        if (chip_profile_value(values, profile_resources[i], &value) == 0) {
            resources_set_int(profile_resources[i], value);
        }
    }
}

/** \brief  Whether the resources are still those of a chip profile */
static gboolean chip_profile_matches(const char *values)
{
    int i;
    int value;
    int current;

    for (i = 0; profile_resources[i] != NULL; i++) {
        if (chip_profile_value(values, profile_resources[i], &value) == 0
                && resources_get_int(profile_resources[i], &current) == 0
                && current != value) {
            return FALSE;
        }
    }
    return TRUE;
}

/** \brief  Set a profile's resources, all or nothing (for imported profiles)
 *
 * Every resource the profile names must exist in this build, and each value
 * must stick (a resource that refuses or clamps a value fails the profile).
 * On failure the old values are restored.
 *
 * \param[in]   values  profile values ("Res=val;...")
 * \param[out]  error   why it failed (g_free() it), or NULL
 *
 * \return  TRUE when set
 */
static gboolean chip_profile_apply_checked(const char *values, char **error)
{
    int old[G_N_ELEMENTS(profile_resources)];
    gboolean have[G_N_ELEMENTS(profile_resources)];
    gchar **pairs = g_strsplit(values, ";", -1);
    gboolean ok = TRUE;
    int i;

    *error = NULL;
    /* named resources this build doesn't have: refuse before changing anything */
    for (i = 0; pairs[i] != NULL && ok; i++) {
        gchar *eq = strchr(pairs[i], '=');

        if (eq != NULL) {
            *eq = '\0';
            if (resources_query_type(pairs[i]) != RES_INTEGER) {
                *error = g_strdup_printf("this VICE has no setting %s", pairs[i]);
                ok = FALSE;
            }
        }
    }
    g_strfreev(pairs);
    if (!ok) {
        return FALSE;
    }

    for (i = 0; profile_resources[i] != NULL; i++) {
        have[i] = (resources_get_int(profile_resources[i], &old[i]) == 0);
    }
    for (i = 0; profile_resources[i] != NULL && ok; i++) {
        int value;
        int now;

        if (!have[i] || chip_profile_value(values, profile_resources[i], &value) != 0) {
            continue;
        }
        if (resources_set_int(profile_resources[i], value) != 0
                || resources_get_int(profile_resources[i], &now) != 0 || now != value) {
            *error = g_strdup_printf("this VICE does not accept %s = %d", profile_resources[i], value);
            ok = FALSE;
        }
    }
    if (!ok) {
        for (i = 0; profile_resources[i] != NULL; i++) {
            if (have[i]) {
                resources_set_int(profile_resources[i], old[i]);
            }
        }
    }
    return ok;
}

static void profile_entry_free(gpointer data)
{
    profile_entry_t *e = data;

    g_free(e->name);
    g_free(e->values);
    g_free(e->path);
    g_free(e->chip);
    g_free(e->description);
    g_free(e);
}

/** \brief  Folder of the imported profiles (g_free() it) */
static char *profile_dir(void)
{
    return g_build_filename(archdep_user_config_path(), "sidprofiles", NULL);
}

/** \brief  Index of a profile by name, or -1 */
static int profile_find(const char *name)
{
    guint i;

    for (i = 0; name != NULL && i < profile_list->len; i++) {
        if (strcmp(((profile_entry_t *)g_ptr_array_index(profile_list, i))->name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}


/** \brief  Check a parsed profile against this build
 *
 * \return  NULL when usable, else why not (g_free() it)
 */
static char *profile_check_build(const sid_profile_file_t *p)
{
    gchar **pairs;
    char *error = NULL;
    int i;

    pairs = g_strsplit(p->values, ";", -1);
    for (i = 0; pairs[i] != NULL && error == NULL; i++) {
        gchar *eq = strchr(pairs[i], '=');

        if (eq != NULL) {
            *eq = '\0';
            if (resources_query_type(pairs[i]) != RES_INTEGER) {
                error = g_strdup_printf("this VICE has no setting %s", pairs[i]);
            }
        }
    }
    g_strfreev(pairs);
    return error;
}

/** \brief  Add an imported profile to the list
 *
 * One of the same name (a built-in profile too) is replaced in its place: an
 * imported file overrides the built-in profile until the file is deleted.
 */
static void profile_list_add_imported(const sid_profile_file_t *p, const char *path)
{
    profile_entry_t *e = g_new0(profile_entry_t, 1);
    int old = profile_find(p->name);

    e->name = g_strdup(p->name);
    e->values = g_strdup(p->values);
    e->path = g_strdup(path);
    e->chip = g_strdup(p->chip);
    e->description = g_strdup(p->description);
    if (old >= 0) {
        profile_entry_free(g_ptr_array_index(profile_list, old));
        g_ptr_array_index(profile_list, old) = e;
    } else {
        g_ptr_array_add(profile_list, e);
    }
}

/** \brief  Build the list: built-in profiles, then the valid imported files
 *
 * The folder is read again every time, so files copied there by hand, or
 * left there by a newer VICE, are checked like an import: a file this build
 * can't use is skipped (with a log line), never applied in part.
 */
static void profiles_rebuild(void)
{
    char *dir = profile_dir();
    GDir *d;
    const char *fname;
    GPtrArray *files;
    guint k;
    int i;

    if (profile_list != NULL) {
        g_ptr_array_free(profile_list, TRUE);
    }
    profile_list = g_ptr_array_new_with_free_func(profile_entry_free);
    for (i = 0; chip_profiles[i].name != NULL; i++) {
        profile_entry_t *e = g_new0(profile_entry_t, 1);

        e->name = g_strdup(chip_profiles[i].name);
        e->values = g_strdup(chip_profiles[i].values);
        g_ptr_array_add(profile_list, e);
    }

    d = g_dir_open(dir, 0, NULL);
    if (d == NULL) {
        g_free(dir);
        return;
    }
    files = g_ptr_array_new_with_free_func(g_free);
    while ((fname = g_dir_read_name(d)) != NULL) {
        if (g_str_has_suffix(fname, ".xml")) {
            g_ptr_array_add(files, g_strdup(fname));
        }
    }
    g_dir_close(d);
    g_ptr_array_sort(files, (GCompareFunc)g_ascii_strcasecmp);   /* stable order */
    for (k = 0; k < files->len; k++) {
        char *path = g_build_filename(dir, (char *)g_ptr_array_index(files, k), NULL);
        char *error = NULL;
        sid_profile_file_t *p = sid_profile_file_load(path, profile_resources,
                                                      SID_PROFILE_LEVEL, &error);

        if (p != NULL) {
            error = profile_check_build(p);
        }
        if (error != NULL) {
            log_warning(LOG_DEFAULT, "SID profile %s skipped: %s", path, error);
        } else {
            profile_list_add_imported(p, path);
        }
        g_free(error);
        sid_profile_file_free(p);
        g_free(path);
    }
    g_ptr_array_free(files, TRUE);
    g_free(dir);
}

/** \brief  File name for an imported profile: its name, made safe */
static char *profile_file_name(const char *name)
{
    GString *s = g_string_new(NULL);
    const char *c;

    for (c = name; *c != '\0'; c++) {
        g_string_append_c(s, (g_ascii_isalnum(*c) || *c == '-' || *c == '.') ? *c : '_');
    }
    g_string_append(s, ".xml");
    return g_string_free(s, FALSE);
}

/** \brief  Fill a combo's model from the list, selecting \a select (or none) */
static void chip_profile_combo_fill(GtkWidget *combo, const char *select)
{
    /* column 0: the profile's name (looked up on change), 1: shown text */
    GtkListStore *model = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    gulong handler = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(combo), "handler"));
    int active = -1;
    guint i;

    for (i = 0; i < profile_list->len; i++) {
        profile_entry_t *e = g_ptr_array_index(profile_list, i);
        GtkTreeIter iter;
        char *shown = (e->path != NULL) ? g_strdup_printf("%s (imported)", e->name)
                                        : g_strdup(e->name);

        gtk_list_store_append(model, &iter);
        gtk_list_store_set(model, &iter, 0, e->name, 1, shown, -1);
        g_free(shown);
        if (select != NULL && strcmp(e->name, select) == 0) {
            active = (int)i;
        }
    }
    if (handler != 0) {
        g_signal_handler_block(combo, handler);
    }
    gtk_combo_box_set_model(GTK_COMBO_BOX(combo), GTK_TREE_MODEL(model));
    g_object_unref(model);
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), active);
    if (handler != 0) {
        g_signal_handler_unblock(combo, handler);
    }
}

/** \brief  Tooltip of the profile list (the chosen imported profile's info) */
static void chip_profile_set_tooltip(GtkWidget *combo, const profile_entry_t *e)
{
    char *dir = profile_dir();
    GString *info = g_string_new(NULL);
    char *text;

    if (e != NULL && e->chip != NULL) {
        g_string_append_printf(info, "\n\n%s", e->chip);
    }
    if (e != NULL && e->description != NULL) {
        g_string_append_printf(info, "%s%s", info->len ? "\n" : "\n\n", e->description);
    }
    text = g_strdup_printf(
            "Filter settings fitted to recordings of real 6581 chips. Sets every "
            "reSIDfp 6581 filter value (not the 8580 or reSID ones); change any of "
            "them afterwards, or save your own as a filter setting.%s\n\n"
            "Import profile... (below the list) adds a profile file (.xml); "
            "Export profile... saves a SID's settings as one, to share. Imported "
            "profiles are kept in\n%s\n"
            "(delete a file there to remove it; an imported profile with the name "
            "of a built-in one replaces it until then).", info->str, dir);
    gtk_widget_set_tooltip_text(combo, text);
    g_free(text);
    g_string_free(info, TRUE);
    g_free(dir);
}

/** \brief chip profile drop down list (changed)
 *
 * Sets the profile's filter values and shows them on the page's sliders.
 */
static void on_chip_profile_changed(GtkComboBox *self, gpointer data)
{
    GtkTreeIter iter;

    if (gtk_combo_box_get_active_iter(self, &iter)) {
        GtkTreeModel *model = gtk_combo_box_get_model(self);
        gchar        *name = NULL;
        int           index;

        /* by name: another open list may have rebuilt the profile list since */
        gtk_tree_model_get(model, &iter, 0, &name, -1);
        index = profile_find(name);
        g_free(name);
        if (index >= 0) {
            profile_entry_t *e = g_ptr_array_index(profile_list, index);
            void (*on_applied)(void) = g_object_get_data(G_OBJECT(self), "on-applied");
            char *error = NULL;

            if (e->path != NULL) {
                if (!chip_profile_apply_checked(e->values, &error)) {
                    GtkWidget *top = gtk_widget_get_toplevel(GTK_WIDGET(self));

                    vice_gtk3_message_error(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL,
                                            "SID profile", "Cannot use \"%s\": %s.",
                                            e->name, error);
                    g_free(error);
                    return;
                }
            } else {
                chip_profile_apply(e->values);
            }
            chip_profile_remember(e->name);   /* remember selected profile */
            chip_profile_set_tooltip(GTK_WIDGET(self), e);
            if (on_applied != NULL) {
                on_applied();
            }
        }
    }
}

/** \brief  Parent window for dialogs of a widget (or NULL) */
static GtkWindow *parent_of(GtkWidget *widget)
{
    GtkWidget *top = gtk_widget_get_toplevel(widget);

    return GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL;
}

/** \brief  A name not in the list yet: "name (2)", "name (3)", ... */
static char *profile_free_name(const char *name)
{
    int n;

    for (n = 2; n < 1000; n++) {
        char *alt = g_strdup_printf("%s (%d)", name, n);

        if (profile_find(alt) < 0) {
            return alt;
        }
        g_free(alt);
    }
    return g_strdup(name);
}

/** \brief  Responses of the name dialog */
enum {
    NAME_REPLACE = 1,   /**< replace the profile of the same name */
    NAME_NEW            /**< use the name typed in the entry */
};

/** \brief  Ask what to do when an imported profile's name is taken
 *
 * \param[in]       parent  parent window
 * \param[in,out]   name    the name (g_free()d and replaced on NAME_NEW)
 *
 * \return  NAME_REPLACE, NAME_NEW or 0 (cancelled)
 */
static int ask_name_taken(GtkWindow *parent, char **name)
{
    for (;;) {
        int idx = profile_find(*name);
        gboolean builtin = idx >= 0
            && ((profile_entry_t *)g_ptr_array_index(profile_list, idx))->path == NULL;
        GtkWidget *dialog;
        GtkWidget *content;
        GtkWidget *label;
        GtkWidget *entry;
        char *text;
        char *proposed;
        int response;

        if (idx < 0) {
            return NAME_NEW;
        }
        dialog = gtk_dialog_new_with_buttons("Import SID profile", parent,
                                             GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                             "Cancel", GTK_RESPONSE_CANCEL,
                                             "Replace", NAME_REPLACE,
                                             "Import with the new name", NAME_NEW,
                                             NULL);
        content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
        gtk_container_set_border_width(GTK_CONTAINER(content), 12);
        gtk_box_set_spacing(GTK_BOX(content), 8);
        text = g_strdup_printf(builtin
                ? "There is already a built-in profile called \"%s\".\n\n"
                  "Replace: the imported one takes its place (delete its file in the\n"
                  "profile folder to get the built-in one back).\n"
                  "Or import it under another name:"
                : "A profile called \"%s\" was imported before.\n\n"
                  "Replace: the new file takes its place.\n"
                  "Or import it under another name:", *name);
        label = gtk_label_new(text);
        g_free(text);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        entry = gtk_entry_new();
        gtk_entry_set_max_length(GTK_ENTRY(entry), SID_PROFILE_MAX_NAME);
        proposed = profile_free_name(*name);
        gtk_entry_set_text(GTK_ENTRY(entry), proposed);
        g_free(proposed);
        gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
        gtk_dialog_set_default_response(GTK_DIALOG(dialog), NAME_NEW);
        gtk_box_pack_start(GTK_BOX(content), label, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(content), entry, FALSE, FALSE, 0);
        gtk_widget_show_all(dialog);
        response = gtk_dialog_run(GTK_DIALOG(dialog));
        if (response == NAME_NEW) {
            char *typed = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(entry))));

            gtk_widget_destroy(dialog);
            if (*typed == '\0') {
                g_free(typed);
                continue;
            }
            g_free(*name);
            *name = typed;
            continue;       /* taken as well? ask again */
        }
        gtk_widget_destroy(dialog);
        return response == NAME_REPLACE ? NAME_REPLACE : 0;
    }
}

/** \brief  SID #1's profile lists that exist now (an import shows in all) */
static GSList *chip_combos = NULL;

/** \brief  A SID #1 profile list is gone */
static void on_chip_combo_destroy(GtkWidget *combo, gpointer data)
{
    chip_combos = g_slist_remove(chip_combos, combo);
}

/** \brief  Import dialog closed: check, apply to SID #1 and keep the profile
 *
 * \param[in]   button  the Import... button (referenced while the dialog is
 *                      open), with the host's "on-applied" callback
 */
static void on_import_file(GtkDialog *dialog, gchar *filename, gpointer button)
{
    GtkWindow *parent = parent_of(GTK_WIDGET(button));
    GSList *l;
    sid_profile_file_t *p = NULL;
    char *error = NULL;
    char *base = NULL;
    char *dir = NULL;
    char *dest = NULL;
    char *xml = NULL;
    int idx;

    gtk_widget_destroy(GTK_WIDGET(dialog));
    if (filename == NULL) {
        g_object_unref(button);
        return;
    }
    profile_last_dir_update(filename);
    base = g_path_get_basename(filename);
    p = sid_profile_file_load(filename, profile_resources, SID_PROFILE_LEVEL, &error);
    if (p != NULL) {
        error = profile_check_build(p);
    }
    if (error != NULL) {
        vice_gtk3_message_error(parent, "Import SID profile",
                                "Cannot import %s: %s.\n\nNothing was changed.", base, error);
        goto done;
    }

    /* the name is taken: replace that profile, or use another name */
    profiles_rebuild();
    if (profile_find(p->name) >= 0 && ask_name_taken(parent, &p->name) == 0) {
        goto done;
    }
    if (!chip_profile_apply_checked(p->values, &error)) {
        vice_gtk3_message_error(parent, "Import SID profile",
                                "Cannot import %s: %s.\n\nNothing was changed.", base, error);
        goto done;
    }

    /* keep it, as written by us (the chosen name, no stray content) */
    dir = profile_dir();
    g_mkdir_with_parents(dir, 0755);
    idx = profile_find(p->name);
    if (idx >= 0 && ((profile_entry_t *)g_ptr_array_index(profile_list, idx))->path != NULL) {
        dest = g_strdup(((profile_entry_t *)g_ptr_array_index(profile_list, idx))->path);
    } else {
        char *fname = profile_file_name(p->name);
        int n;

        dest = g_build_filename(dir, fname, NULL);
        for (n = 2; g_file_test(dest, G_FILE_TEST_EXISTS) && n < 1000; n++) {
            char *alt = g_strdup_printf("%.*s-%d.xml", (int)strlen(fname) - 4, fname, n);

            g_free(dest);
            dest = g_build_filename(dir, alt, NULL);
            g_free(alt);
        }
        g_free(fname);
    }
    xml = sid_profile_file_to_xml(p);
    {
        GError *err = NULL;

        if (!g_file_set_contents(dest, xml, -1, &err)) {
            vice_gtk3_message_error(parent, "Import SID profile",
                                    "The profile \"%s\" is set, but it could not be kept "
                                    "for later: %s", p->name, err->message);
            g_error_free(err);
        } else {
            log_message(LOG_DEFAULT, "SID profile \"%s\" imported to %s", p->name, dest);
        }
    }
    profiles_rebuild();
    chip_profile_remember(p->name);
    idx = profile_find(p->name);
    for (l = chip_combos; l != NULL; l = l->next) {
        chip_profile_combo_fill(GTK_WIDGET(l->data), chip_profile_selected);
        chip_profile_set_tooltip(GTK_WIDGET(l->data),
                                 idx >= 0 ? g_ptr_array_index(profile_list, idx) : NULL);
    }
    {
        void (*on_applied)(void) = g_object_get_data(G_OBJECT(button), "on-applied");

        if (on_applied != NULL) {
            on_applied();
        }
    }
done:
    g_free(xml);
    g_free(dest);
    g_free(dir);
    g_free(base);
    g_free(error);
    g_free(filename);
    sid_profile_file_free(p);
    g_object_unref(button);     /* taken when the dialog opened */
}

/** \brief  "Import..." button: choose a profile file */
static void on_import_clicked(GtkWidget *button, gpointer data)
{
    static const char *patterns[] = { "*.xml", NULL };
    GtkWidget *dialog;

    /* the VSID panel may be rebuilt while the dialog is open: keep the button
     * alive until on_import_file() (also called on cancel) drops it */
    g_object_ref(button);
    dialog = vice_gtk3_open_file_dialog("Import a SID chip profile",
                                        "SID profiles (*.xml)", patterns,
                                        profile_last_dir, on_import_file, button);
    gtk_widget_show(dialog);
}

/** \brief  The current settings as a profile (name etc. not set) */
static sid_profile_file_t *profile_from_current(void)
{
    sid_profile_file_t *p = g_new0(sid_profile_file_t, 1);
    GString *v = g_string_new(NULL);
    int i;

    /* every setting, defaults included: the file doesn't depend on them */
    for (i = 0; profile_resources[i] != NULL; i++) {
        int value;

        if (resources_query_type(profile_resources[i]) == RES_INTEGER
                && resources_get_int(profile_resources[i], &value) == 0) {
            g_string_append_printf(v, "%s%s=%d", v->len ? ";" : "", profile_resources[i], value);
        }
    }
    p->values = g_string_free(v, FALSE);
    p->level = SID_PROFILE_LEVEL;
    p->release = g_strdup(SID_PROFILE_RELEASE);
    return p;
}

/** \brief  Save dialog closed: write the profile */
static void on_export_file(GtkDialog *dialog, gchar *filename, gpointer data)
{
    sid_profile_file_t *p = data;
    GtkWindow *parent = gtk_window_get_transient_for(GTK_WINDOW(dialog));

    /* close the chooser first: an error dialog over it can hang the UI on
     * Windows (VICE bug #2205) */
    gtk_widget_destroy(GTK_WIDGET(dialog));
    if (filename != NULL) {
        char *path = g_str_has_suffix(filename, ".xml") || g_str_has_suffix(filename, ".XML")
                     ? g_strdup(filename) : g_strconcat(filename, ".xml", NULL);
        char *xml = sid_profile_file_to_xml(p);
        char *error = NULL;
        sid_profile_file_t *back = sid_profile_file_parse(xml, strlen(xml), profile_resources,
                                                          SID_PROFILE_LEVEL, &error);
        GError *err = NULL;

        profile_last_dir_update(path);
        /* what we write must read back as the same settings */
        if (back == NULL || strcmp(back->values, p->values) != 0) {
            vice_gtk3_message_error(parent, "Export SID profile",
                                    "Cannot export: %s.", error != NULL ? error : "check failed");
        } else if (!g_file_set_contents(path, xml, -1, &err)) {
            vice_gtk3_message_error(parent, "Export SID profile",
                                    "Cannot write %s: %s", path, err->message);
            g_error_free(err);
        } else {
            log_message(LOG_DEFAULT, "SID profile \"%s\" exported to %s", p->name, path);
        }
        sid_profile_file_free(back);
        g_free(error);
        g_free(xml);
        g_free(path);
        g_free(filename);
    }
    sid_profile_file_free(p);
}

/** \brief  Labelled entry in a grid row */
static GtkWidget *add_entry_row(GtkWidget *grid, int row, const char *label,
                                const char *text, int max)
{
    GtkWidget *l = gtk_label_new(label);
    GtkWidget *e = gtk_entry_new();

    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_entry_set_max_length(GTK_ENTRY(e), max);
    gtk_entry_set_text(GTK_ENTRY(e), text != NULL ? text : "");
    gtk_entry_set_width_chars(GTK_ENTRY(e), 40);
    gtk_widget_set_hexpand(e, TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), e, 1, row, 1, 1);
    return e;
}

static gboolean values_lookup(const char *data, const char *name, int *value);

/** \brief  Own profile name of an extra SID, or NULL ("Same as SID #1") */
static const char *extra_profile_name(int chipno)
{
    const char *name = NULL;

    if (chipno > 0) {
        resources_get_string_sprintf("Sid%dProfile", &name, chipno + 1);
    }
    return (name != NULL && *name != '\0') ? name : NULL;
}

/** \brief  Settings of a SID to export: its own, or SID #1's (g_free()) */
static char *export_values(int chipno)
{
    const char *data = NULL;

    if (extra_profile_name(chipno) != NULL) {
        resources_get_string_sprintf("Sid%dProfileData", &data, chipno + 1);
        if (data != NULL) {
            return sid_profile_full_values(data);
        }
    }
    return sid_profile_full_values(NULL);
}

/** \brief  The listed profile whose values a SID still has, or NULL */
static const profile_entry_t *export_source(int chipno, const char *values)
{
    const char *own = extra_profile_name(chipno);
    const profile_entry_t *e;
    int idx;
    int i;

    chip_profile_recall();
    idx = profile_find(own != NULL ? own : chip_profile_selected);
    if (idx < 0) {
        return NULL;
    }
    e = g_ptr_array_index(profile_list, idx);
    for (i = 0; profile_resources[i] != NULL; i++) {
        int want;
        int have;

        if (values_lookup(e->values, profile_resources[i], &want)
                && (!values_lookup(values, profile_resources[i], &have) || have != want)) {
            return NULL;
        }
    }
    return e;
}

/** \brief  Fields of the export dialog */
typedef struct export_dialog_s {
    GtkWidget *name_e;  /**< name entry */
    GtkWidget *chip_e;  /**< chip markings entry */
    GtkWidget *desc_e;  /**< description entry */
} export_dialog_t;

/** \brief  Chosen SID of the export dialog (chip number, 0 = SID #1) */
static int export_chosen(GtkWidget *sid_combo)
{
    const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(sid_combo));

    return id != NULL ? atoi(id) : 0;
}

/** \brief  Export dialog: another SID chosen, its texts in the fields */
static void on_export_sid_changed(GtkWidget *sid_combo, gpointer data)
{
    export_dialog_t *d = data;
    int chipno = export_chosen(sid_combo);
    char *values = export_values(chipno);
    const profile_entry_t *src = export_source(chipno, values);
    const char *name = src != NULL ? src->name : extra_profile_name(chipno);

    gtk_entry_set_text(GTK_ENTRY(d->name_e), name != NULL ? name : "My 6581 profile");
    gtk_entry_set_text(GTK_ENTRY(d->chip_e),
                       src != NULL && src->chip != NULL ? src->chip : "");
    gtk_entry_set_text(GTK_ENTRY(d->desc_e),
                       src != NULL && src->description != NULL ? src->description : "");
    g_free(values);
}

/** \brief  List of the SIDs that can be exported: SID #1, and the extra SIDs
 *          in use that are reSIDfp 6581s
 */
static GtkWidget *export_sid_combo_create(void)
{
    GtkWidget *combo = gtk_combo_box_text_new();
    int engine = 0;
    int extras = 0;
    int n;

    resources_get_int("SidEngine", &engine);
    resources_get_int("SidStereo", &extras);
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), "0", "SID #1 ($D400)");
    for (n = 1; n <= extras && n < SOUND_SIDS_MAX; n++) {
        const char *own = extra_profile_name(n);
        int address = 0;
        char id[8];
        char *text;

        if (engine != SID_ENGINE_RESIDFP || sid_get_chip_model(n) != SID_MODEL_6581) {
            continue;
        }
        resources_get_int_sprintf("Sid%dAddressStart", &address, n + 1);
        g_snprintf(id, sizeof id, "%d", n);
        if (own != NULL) {
            text = g_strdup_printf("SID #%d ($%04X): %s", n + 1, (unsigned int)address, own);
        } else {
            text = g_strdup_printf("SID #%d ($%04X): same as SID #1", n + 1,
                                   (unsigned int)address);
        }
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), id, text);
        g_free(text);
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
    gtk_widget_set_tooltip_text(combo,
            "Whose 6581 filter settings go into the file: SID #1's, or an extra"
            " SID's own settings");
    return combo;
}

/** \brief  "Export..." button: choose a SID, name its settings, save them */
static void on_export_clicked(GtkWidget *button, gpointer data)
{
    GtkWindow *parent = parent_of(button);
    sid_profile_file_t *p = profile_from_current();
    export_dialog_t d;
    GtkWidget *dialog;
    GtkWidget *grid;
    GtkWidget *sid_combo;
    GtkWidget *name_e;
    GtkWidget *chip_e;
    GtkWidget *desc_e;
    GtkWidget *save;
    char *fname;

    dialog = gtk_dialog_new_with_buttons("Export SID profile", parent,
                                         GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                         "Cancel", GTK_RESPONSE_CANCEL,
                                         "Save...", GTK_RESPONSE_ACCEPT,
                                         NULL);
    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
    {
        GtkWidget *note = gtk_label_new(
                "Saves the reSIDfp 6581 filter settings of a SID as a profile file that\n"
                "others can import (vice-gsync " SID_PROFILE_RELEASE " or newer).");

        gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
        gtk_grid_attach(GTK_GRID(grid), note, 0, 0, 2, 1);
    }
    {
        GtkWidget *l = gtk_label_new("SID");

        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        sid_combo = export_sid_combo_create();
        gtk_grid_attach(GTK_GRID(grid), l, 0, 1, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), sid_combo, 1, 1, 1, 1);
    }
    name_e = add_entry_row(grid, 2, "Name", NULL, SID_PROFILE_MAX_NAME);
    chip_e = add_entry_row(grid, 3, "Chip (markings)", NULL, 200);
    desc_e = add_entry_row(grid, 4, "Description", NULL, 2000);
    d.name_e = name_e;
    d.chip_e = chip_e;
    d.desc_e = desc_e;
    /* start from the profile's texts if the SID's settings are still its own */
    on_export_sid_changed(sid_combo, &d);
    g_signal_connect(G_OBJECT(sid_combo), "changed", G_CALLBACK(on_export_sid_changed), &d);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), grid,
                       TRUE, TRUE, 0);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    gtk_widget_show_all(dialog);

    for (;;) {
        if (gtk_dialog_run(GTK_DIALOG(dialog)) != GTK_RESPONSE_ACCEPT) {
            gtk_widget_destroy(dialog);
            sid_profile_file_free(p);
            return;
        }
        g_free(p->name);
        p->name = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(name_e))));
        if (p->name[0] != '\0') {
            break;
        }
        gtk_widget_grab_focus(name_e);      /* a profile needs a name */
    }
    p->chip = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(chip_e))));
    p->description = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(desc_e))));
    g_free(p->values);
    p->values = export_values(export_chosen(sid_combo));
    gtk_widget_destroy(dialog);

    fname = profile_file_name(p->name);
    save = vice_gtk3_save_file_dialog("Export SID profile", fname, TRUE, profile_last_dir,
                                      on_export_file, p);
    g_free(fname);
    gtk_widget_show(save);
}

/** \brief  Create the 6581 chip profile list with its Import/Export buttons
 *
 * \param[in]   on_applied  called after a profile was set (may be NULL), so
 *                          the host can show the new values on its sliders
 */
/** \brief  Value of a setting in "Resource=value;..." (FALSE: not there) */
static gboolean values_lookup(const char *data, const char *name, int *value)
{
    size_t len = strlen(name);
    const char *c = data;

    while (c != NULL && *c != '\0') {
        if (strncmp(c, name, len) == 0 && c[len] == '=') {
            *value = atoi(c + len + 1);
            return TRUE;
        }
        c = strchr(c, ';');
        if (c != NULL) {
            c++;
        }
    }
    return FALSE;
}

char *sid_profile_full_values(const char *data)
{
    GString *v = g_string_new(NULL);
    int i;

    for (i = 0; profile_resources[i] != NULL; i++) {
        int value = 0;

        if (resources_query_type(profile_resources[i]) != RES_INTEGER) {
            continue;
        }
        if (data == NULL) {
            resources_get_int(profile_resources[i], &value);
        } else if (!values_lookup(data, profile_resources[i], &value)) {
            resources_get_default_value(profile_resources[i], &value);
        }
        g_string_append_printf(v, "%s%s=%d", v->len ? ";" : "", profile_resources[i], value);
    }
    return g_string_free(v, FALSE);
}

gboolean sid_profile_is_listed(const char *name)
{
    profiles_rebuild();
    return name != NULL && *name != '\0' && profile_find(name) >= 0;
}

char *sid_profile_save_values(GtkWidget *from, const char *values, const char *suggested)
{
    GtkWindow *parent = parent_of(from);
    GtkWidget *dialog;
    GtkWidget *grid;
    GtkWidget *name_e;
    GtkWidget *chip_e;
    GtkWidget *desc_e;
    sid_profile_file_t *p;
    char *name = NULL;
    char *dir;
    char *dest = NULL;
    char *xml;
    int idx;
    GError *err = NULL;

    profiles_rebuild();
    dialog = gtk_dialog_new_with_buttons("Save as profile", parent,
                                         GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                         "Cancel", GTK_RESPONSE_CANCEL,
                                         "Save", GTK_RESPONSE_ACCEPT,
                                         NULL);
    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
    {
        GtkWidget *note = gtk_label_new(
                "Keeps these settings as a profile: it is in every SID's profile list\n"
                "from now on, and Export... can save it for others.");

        gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
        gtk_grid_attach(GTK_GRID(grid), note, 0, 0, 2, 1);
    }
    name_e = add_entry_row(grid, 1, "Name", suggested, SID_PROFILE_MAX_NAME);
    chip_e = add_entry_row(grid, 2, "Chip (markings)", NULL, 200);
    desc_e = add_entry_row(grid, 3, "Description", NULL, 2000);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), grid,
                       TRUE, TRUE, 0);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    gtk_widget_show_all(dialog);

    for (;;) {
        if (gtk_dialog_run(GTK_DIALOG(dialog)) != GTK_RESPONSE_ACCEPT) {
            gtk_widget_destroy(dialog);
            return NULL;
        }
        g_free(name);
        name = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(name_e))));
        if (name[0] == '\0') {
            gtk_widget_grab_focus(name_e);
            continue;
        }
        idx = profile_find(name);
        if (idx < 0) {
            break;
        }
        if (((profile_entry_t *)g_ptr_array_index(profile_list, idx))->path == NULL) {
            vice_gtk3_message_error(GTK_WINDOW(dialog), "Save as profile",
                                    "\"%s\" is a built-in profile: choose another name.", name);
            gtk_widget_grab_focus(name_e);
            continue;
        }
        {
            GtkWidget *ask = gtk_message_dialog_new(GTK_WINDOW(dialog),
                    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                    GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
                    "A profile called \"%s\" is there already. Replace it?", name);
            int r = gtk_dialog_run(GTK_DIALOG(ask));

            gtk_widget_destroy(ask);
            if (r == GTK_RESPONSE_YES) {
                dest = g_strdup(((profile_entry_t *)g_ptr_array_index(profile_list, idx))->path);
                break;
            }
            gtk_widget_grab_focus(name_e);
        }
    }

    p = g_new0(sid_profile_file_t, 1);
    p->name = g_strdup(name);
    p->values = g_strdup(values);
    p->chip = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(chip_e))));
    p->description = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(desc_e))));
    p->level = SID_PROFILE_LEVEL;
    p->release = g_strdup(SID_PROFILE_RELEASE);
    gtk_widget_destroy(dialog);

    dir = profile_dir();
    g_mkdir_with_parents(dir, 0755);
    if (dest == NULL) {
        char *fname = profile_file_name(name);
        int n;

        dest = g_build_filename(dir, fname, NULL);
        for (n = 2; g_file_test(dest, G_FILE_TEST_EXISTS) && n < 1000; n++) {
            char *alt = g_strdup_printf("%.*s-%d.xml", (int)strlen(fname) - 4, fname, n);

            g_free(dest);
            dest = g_build_filename(dir, alt, NULL);
            g_free(alt);
        }
        g_free(fname);
    }
    xml = sid_profile_file_to_xml(p);
    if (!g_file_set_contents(dest, xml, -1, &err)) {
        vice_gtk3_message_error(parent, "Save as profile",
                                "Cannot write %s: %s", dest, err->message);
        g_error_free(err);
        g_free(name);
        name = NULL;
    } else {
        log_message(LOG_DEFAULT, "SID profile \"%s\" saved to %s", name, dest);
    }
    profiles_rebuild();
    g_free(xml);
    g_free(dest);
    g_free(dir);
    sid_profile_file_free(p);
    return name;
}

/** \brief  Extra SID profile list (changed): set Sid<n>ProfileData, then
 *          Sid<n>Profile (the SID is set up again with them)
 */
static void on_extra_profile_changed(GtkComboBox *self, gpointer data)
{
    int chipno = GPOINTER_TO_INT(data);
    GtkTreeIter iter;
    gchar *name = NULL;
    int index;

    if (!gtk_combo_box_get_active_iter(self, &iter)) {
        return;
    }
    sid_profile_editor_close(chipno);
    gtk_tree_model_get(gtk_combo_box_get_model(self), &iter, 0, &name, -1);
    if (name == NULL || *name == '\0') {
        resources_set_string_sprintf("Sid%dProfile", "", chipno + 1);
    } else {
        index = profile_find(name);
        if (index >= 0) {
            profile_entry_t *e = g_ptr_array_index(profile_list, index);

            resources_set_string_sprintf("Sid%dProfileData", e->values, chipno + 1);
        }
        /* a missing one keeps the values it was set with */
        resources_set_string_sprintf("Sid%dProfile", name, chipno + 1);
    }
    g_free(name);
}

/** \brief  Create the chip profile list of an extra SID
 *
 * "Same as SID #1" first, then every built-in and imported profile. A profile
 * set earlier that is no longer in the list (a deleted import) is shown as
 * missing and keeps its values; a built-in or imported one gets its current
 * values (a newer VICE may have refitted it).
 *
 * \param[in]   chipno  number of the SID, 1 for SID #2
 *
 * \return  GtkComboBox
 */
GtkWidget *sid_extra_profile_combo_create(int chipno)
{
    GtkWidget       *combo;
    GtkCellRenderer *renderer;
    GtkListStore    *model;
    GtkTreeIter      iter;
    const char      *current = NULL;
    int              active = 0;
    int              row = 1;
    guint            i;

    profiles_rebuild();
    resources_get_string_sprintf("Sid%dProfile", &current, chipno + 1);

    model = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    gtk_list_store_append(model, &iter);
    gtk_list_store_set(model, &iter, 0, "", 1, "Same as SID #1", -1);
    for (i = 0; i < profile_list->len; i++, row++) {
        profile_entry_t *e = g_ptr_array_index(profile_list, i);
        char *shown = (e->path != NULL) ? g_strdup_printf("%s (imported)", e->name)
                                        : g_strdup(e->name);

        gtk_list_store_append(model, &iter);
        gtk_list_store_set(model, &iter, 0, e->name, 1, shown, -1);
        g_free(shown);
        if (current != NULL && strcmp(e->name, current) == 0) {
            const char *data = NULL;

            active = row;
            resources_get_string_sprintf("Sid%dProfileData", &data, chipno + 1);
            if (data == NULL || strcmp(data, e->values) != 0) {
                resources_set_string_sprintf("Sid%dProfileData", e->values, chipno + 1);
            }
        }
    }
    if (current != NULL && *current != '\0' && active == 0) {
        char *shown = g_strdup_printf("%s (own settings)", current);

        gtk_list_store_append(model, &iter);
        gtk_list_store_set(model, &iter, 0, current, 1, shown, -1);
        g_free(shown);
        active = row;
    }

    combo = gtk_combo_box_new_with_model(GTK_TREE_MODEL(model));
    g_object_unref(model);
    renderer = gtk_cell_renderer_text_new();
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(combo), renderer, TRUE);
    gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(combo), renderer, "text", 1, NULL);
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), active);
    gtk_widget_set_tooltip_text(combo,
            "Filter settings of this SID (reSIDfp 6581). \"Same as SID #1\": the "
            "settings of the first SID and its sliders. A profile: this SID's own, "
            "the sliders don't change it; Edit... gives it sliders of its own. "
            "Import profile... below the list adds profile files.");
    g_signal_connect(G_OBJECT(combo), "changed", G_CALLBACK(on_extra_profile_changed),
                     GINT_TO_POINTER(chipno));
    return combo;
}

GtkWidget *sid_chip_profile_combo_create(void (*on_applied)(void))
{
    GtkWidget       *combo;
    GtkCellRenderer *renderer;
    int              sel;
    gulong           handler;

    profiles_rebuild();

    combo    = gtk_combo_box_new();
    renderer = gtk_cell_renderer_text_new();
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(combo), renderer, TRUE);
    gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(combo), renderer, "text", 1, NULL);
    gtk_widget_set_hexpand(combo, TRUE);
    g_object_set_data(G_OBJECT(combo), "on-applied", (gpointer)on_applied);

    /* show the last selected profile if the sliders were not changed since */
    chip_profile_recall();
    sel = profile_find(chip_profile_selected);
    if (sel >= 0 && !chip_profile_matches(((profile_entry_t *)g_ptr_array_index(profile_list, sel))->values)) {
        sel = -1;
    }
    chip_profile_combo_fill(combo, sel >= 0 ? chip_profile_selected : NULL);
    chip_profile_set_tooltip(combo, sel >= 0 ? g_ptr_array_index(profile_list, sel) : NULL);
    handler = g_signal_connect(G_OBJECT(combo),
                               "changed",
                               G_CALLBACK(on_chip_profile_changed),
                               NULL);
    g_object_set_data(G_OBJECT(combo), "handler", GSIZE_TO_POINTER(handler));

    chip_combos = g_slist_prepend(chip_combos, combo);
    g_signal_connect_unlocked(G_OBJECT(combo), "destroy", G_CALLBACK(on_chip_combo_destroy), NULL);
    gtk_widget_show(combo);
    return combo;
}

GtkWidget *sid_profile_io_buttons_create(void (*on_applied)(void))
{
    GtkWidget *box;
    GtkWidget *button;

    box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);

    button = gtk_button_new_with_label("Import profile...");
    gtk_widget_set_tooltip_text(button,
            "Add a SID chip profile file (.xml), e.g. a newly published one, to "
            "every SID's list, and use it on SID #1. It is checked against this "
            "VICE first: a profile made for a newer VICE is refused, and nothing "
            "changes. If the name is taken, you can replace that profile or give "
            "the new one another name.");
    g_object_set_data(G_OBJECT(button), "on-applied", (gpointer)on_applied);
    g_signal_connect(button, "clicked", G_CALLBACK(on_import_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(box), button, FALSE, FALSE, 0);

    button = gtk_button_new_with_label("Export profile...");
    gtk_widget_set_tooltip_text(button,
            "Save the 6581 filter settings of SID #1 or of an extra SID as a "
            "profile file (.xml) to share; others import it with Import profile...");
    g_signal_connect(button, "clicked", G_CALLBACK(on_export_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(box), button, FALSE, FALSE, 0);
    gtk_widget_show_all(box);
    return box;
}

#endif
