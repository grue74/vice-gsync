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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "archdep.h"
#include "lib.h"
#include "log.h"
#include "resources.h"
#include "util.h"
#include "vice_gtk3.h"

#include "sidfilterpresets.h"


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
    "SidResid6581SummerSpread",
    "SidResid6581CurveK0", "SidResid6581CurveK1", "SidResid6581CurveK2",
    "SidResid6581CurveK3", "SidResid6581CurveK4", "SidResid6581CurveK5",
    "SidResid6581CurveK6", "SidResid6581CurveK7", "SidResid6581CurveK8",
    "SidResid6581DacSlope", "SidResid6581VthOffset", "SidResid6581OpampLoad",
    "SidResid6581VolumeDiv", "SidResid6581OutputStage", "SidResid6581OutputBody",
    "SidResid6581VoiceDC", "SidResid6581SummerShift", "SidResid6581DacSaturation",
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

/** \brief  Last selected profile (shared by the settings page and VSID) */
static int chip_profile_selected = -1;

/** \brief  Resources a chip profile sets */
static const char * const profile_resources[] = {
    "SidResid6581FilterCurve", "SidResid6581FilterRange", "SidResid6581DacRatio",
    "SidResid6581Snake", "SidResid6581OpampGain", "SidResid6581ResonanceQ",
    "SidResid6581WaveOffset", "SidResid6581VoiceRange", "SidResid6581SummerSpread",
    "SidResidResonanceStrength",
    "SidResidCombinedWaveformStrength", "SidResidFilterC1", "SidResidFilterC2",
    "SidResid6581CurveK0", "SidResid6581CurveK1", "SidResid6581CurveK2",
    "SidResid6581CurveK3", "SidResid6581CurveK4", "SidResid6581CurveK5",
    "SidResid6581CurveK6", "SidResid6581CurveK7", "SidResid6581CurveK8",
    "SidResid6581DacSlope", "SidResid6581VthOffset", "SidResid6581OpampLoad",
    "SidResid6581VolumeDiv", "SidResid6581OutputStage", "SidResid6581OutputBody",
    "SidResid6581VoiceDC", "SidResid6581SummerShift", "SidResid6581DacSaturation",
    NULL
};

/** \brief  Chip profiles, fitted to recordings of real chips
 *
 * Fitted with the fork's fit tools (vice/out/fitwork): reSIDfp renders of the
 * tunes compared with the recordings, first 50 s of each, spectrum over time.
 */
static const chip_profile_t chip_profiles[] = {
    { "reSIDfp default", "" },
    /* 6581R3: F1 Simulator, Lightforce (Rob Hubbard), Shades (Chris Huelsbeck);
     * snake resistor set by ear to x0.50 (the fit gave x1.52) */
    { "6581R3",
      "SidResid6581Snake=500;SidResid6581OpampGain=909;SidResid6581CurveK1=100;"
      "SidResid6581CurveK2=-200;SidResid6581CurveK3=-200" },
    /* 6581R3 fitted to Spijkerhoek alone (Edwin van Santen), started from the
     * 6581R3 fit: score 2.166 vs 2.298 (6581R3) and 2.643 (reSIDfp default) */
    { "6581R3 Spijkerhoek",
      "SidResid6581Snake=1521;SidResid6581OpampGain=954;SidResid6581CurveK1=-400;"
      "SidResid6581CurveK2=-300;SidResid6581CurveK3=-200" },
    /* 6581R3 fitted to all five 6581R1 recordings together (F1 Simulator,
     * Lightforce, Shades, Spijkerhoek, Wizball #4), started from the Wizball
     * fit: mean 2.756 vs 3.022 ("6581R3") and 3.077 (reSIDfp default) */
    { "6581R3 (5 tunes)",
      "SidResid6581FilterRange=460;SidResid6581DacRatio=2300;SidResid6581Snake=2313;"
      "SidResid6581OpampGain=826;SidResid6581ResonanceQ=1464;SidResid6581WaveOffset=1344;"
      "SidResid6581CurveK1=-700;SidResid6581CurveK2=-550;SidResid6581CurveK3=-200;"
      "SidResid6581VoiceRange=1949;SidResid6581SummerSpread=150" },
    /* 6581R3 fitted to Wizball #4 alone (Martin Galway; one voice through all
     * three filter outputs at resonance 15; the recording's tempo is 2.6 %
     * slower than the rip): score 3.472 vs 4.620 (reSIDfp default) */
    { "6581R3 Wizball",
      "SidResid6581FilterRange=460;SidResid6581DacRatio=2300;SidResid6581OpampGain=826;"
      "SidResid6581ResonanceQ=1464;SidResid6581WaveOffset=1280;SidResid6581CurveK1=-700;"
      "SidResid6581CurveK2=-550;SidResid6581VoiceRange=1949" },
    /* 6581R4: Hard Track, Dune's K Remix, BMX Kidz #4 ("6581R4 (3 tunes, v2)") */
    { "6581R4",
      "SidResid6581FilterCurve=57;SidResid6581FilterRange=749;SidResid6581DacRatio=2250;"
      "SidResid6581Snake=778;SidResid6581OpampGain=868;SidResid6581ResonanceQ=1277;"
      "SidResid6581WaveOffset=544;SidResid6581CurveK1=100;SidResid6581CurveK2=100;"
      "SidResid6581CurveK3=-150;SidResid6581CurveK4=-25;SidResid6581CurveK5=-12;"
      "SidResid6581CurveK6=50;SidResid6581CurveK8=25" },
    /* 6581R4 fitted to Barbarian #3 alone (Richard Joseph; one voice through
     * the lowpass, mostly at resonance 0; the recording's tempo wanders,
     * ~0.7 % faster than the rip), started from "6581R4": score 2.573 vs
     * 2.848 ("6581R4") and 3.255 (reSIDfp default) */
    { "6581R4 Barbarian",
      "SidResid6581FilterCurve=57;SidResid6581FilterRange=749;SidResid6581DacRatio=2250;"
      "SidResid6581Snake=677;SidResid6581OpampGain=868;SidResid6581ResonanceQ=1405;"
      "SidResid6581WaveOffset=544;SidResid6581CurveK1=-100;SidResid6581CurveK2=-100;"
      "SidResid6581CurveK3=-150;SidResid6581CurveK4=-25;SidResid6581CurveK5=-12;"
      "SidResid6581CurveK6=50;SidResid6581CurveK8=25;SidResid6581VoiceRange=1611" },
    /* 6581R4 fitted to Hard Track alone ("Hard Track R4") */
    { "6581R4 Hard Track",
      "SidResid6581FilterCurve=57;SidResid6581FilterRange=749;SidResid6581DacRatio=2250;"
      "SidResid6581Snake=778;SidResid6581OpampGain=816;SidResid6581ResonanceQ=1277;"
      "SidResid6581WaveOffset=768" },
    /* 6581R4 with a filter driven hard (several voices through it, resonance
     * 15): Anal'ogue, Ode to C64 (Jeff), Gloria (Mitch & Dane). Fitted with
     * the summer spread and voice range: score 2.569 vs 2.903 without them
     * and 3.156 with "6581R4" */
    { "6581R4 Distorted",
      "SidResid6581FilterCurve=57;SidResid6581FilterRange=749;SidResid6581DacRatio=2400;"
      "SidResid6581Snake=724;SidResid6581OpampGain=932;SidResid6581ResonanceQ=914;"
      "SidResid6581WaveOffset=864;SidResid6581CurveK1=200;SidResid6581CurveK2=200;"
      "SidResid6581CurveK3=100;SidResid6581CurveK4=75;SidResid6581CurveK5=-12;"
      "SidResid6581CurveK6=-100;SidResid6581CurveK8=25;SidResid6581VoiceRange=788;"
      "SidResid6581SummerSpread=725" },
    /* A real MOS 6581R4AR 3488 (chip 13 of the fork's test recordings, on an
     * Ultimate 64), 2026-12-03: fitted to the frame-exact filter test, the
     * loud resonance test and Hard Track and Gloria recorded on that chip,
     * all together. No waveform DAC saturation, the cutoff DAC span x1.75,
     * a higher FilterRange with the snake compensating (the resonance grows
     * with the level as on the chip). Filter test 5.50 -> 2.30 dB; whole
     * songs on nine real 6581R4 recordings of other chips 5.77 -> 4.23 dB
     * (reSIDfp default -> this) */
    { "6581R4AR chip 13",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=700;SidResid6581DacRatio=2120;"
      "SidResid6581DacSlope=1750;SidResid6581VthOffset=1;SidResid6581Snake=1106;"
      "SidResid6581OpampLoad=300;SidResid6581ResonanceQ=857;SidResid6581WaveOffset=1520;"
      "SidResid6581VoiceRange=1608;SidResid6581SummerSpread=1209;"
      "SidResid6581CurveK0=300;SidResid6581CurveK1=-101;SidResid6581CurveK2=-277;"
      "SidResid6581CurveK3=-472;SidResid6581CurveK4=-653;SidResid6581CurveK5=-879;"
      "SidResid6581CurveK6=-405;SidResid6581CurveK7=69;SidResid6581CurveK8=-207;"
      "SidResid6581DacSaturation=0" },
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
    { "6581 0784 chip 18",
      "SidResid6581FilterCurve=0;SidResid6581FilterRange=700;SidResid6581DacRatio=2288;"
      "SidResid6581DacSlope=1839;SidResid6581VthOffset=200;SidResid6581Snake=660;"
      "SidResid6581OpampGain=909;SidResid6581ResonanceQ=1252;SidResid6581WaveOffset=1568;"
      "SidResid6581VoiceRange=1949;SidResid6581SummerSpread=1275;"
      "SidResid6581CurveK0=200;SidResid6581CurveK1=-76;SidResid6581CurveK2=-327;"
      "SidResid6581CurveK3=-378;SidResid6581CurveK4=-303;SidResid6581CurveK5=-479;"
      "SidResid6581CurveK6=-555;SidResid6581CurveK7=1000;SidResid6581CurveK8=1000;"
      "SidResid6581DacSaturation=0" },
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
static void chip_profile_apply(const chip_profile_t *profile)
{
    int i;
    int value;

    for (i = 0; profile_resources[i] != NULL; i++) {
        if (chip_profile_value(profile->values, profile_resources[i], &value) == 0) {
            resources_set_int(profile_resources[i], value);
        }
    }
}

/** \brief  Whether the resources are still those of a chip profile */
static gboolean chip_profile_matches(const chip_profile_t *profile)
{
    int i;
    int value;
    int current;

    for (i = 0; profile_resources[i] != NULL; i++) {
        if (chip_profile_value(profile->values, profile_resources[i], &value) == 0
                && resources_get_int(profile_resources[i], &current) == 0
                && current != value) {
            return FALSE;
        }
    }
    return TRUE;
}

/** \brief create "chip profile" values drop down list (create)
 */
static GtkListStore *chip_profile_combo_model_new(void)
{
    GtkListStore *model;
    int           index;

    model = gtk_list_store_new(2, G_TYPE_INT, G_TYPE_STRING);
    for (index = 0; chip_profiles[index].name != NULL; index++) {
        GtkTreeIter        iter;
        gtk_list_store_append(model, &iter);
        gtk_list_store_set(model, &iter, 0, index, 1, chip_profiles[index].name, -1);
    }
    return model;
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
        int           index = -1;

        gtk_tree_model_get(model, &iter, 0, &index, -1);
        if (index >= 0) {
            void (*on_applied)(void) = g_object_get_data(G_OBJECT(self), "on-applied");

            chip_profile_apply(&chip_profiles[index]);
            chip_profile_selected = index; /* remember selected profile */
            if (on_applied != NULL) {
                on_applied();
            }
        }
    }
}

/** \brief  Create the 6581 chip profile drop down list
 *
 * \param[in]   on_applied  called after a profile was set (may be NULL), so
 *                          the host can show the new values on its sliders
 */
GtkWidget *sid_chip_profile_combo_create(void (*on_applied)(void))
{
    GtkWidget       *combo;
    GtkListStore    *model;
    GtkCellRenderer *renderer;

    combo    = gtk_combo_box_new();
    model    = chip_profile_combo_model_new();
    renderer = gtk_cell_renderer_text_new();

    gtk_combo_box_set_model(GTK_COMBO_BOX(combo), GTK_TREE_MODEL(model));
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(combo), renderer, TRUE);
    gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(combo), renderer, "text", 1, NULL);
    gtk_widget_set_tooltip_text(combo,
            "Filter settings fitted to recordings of real 6581 chips. Sets every "
            "reSIDfp 6581 filter value (not the 8580 or reSID ones); change any of "
            "them afterwards, or save your own as a filter setting.");
    g_object_set_data(G_OBJECT(combo), "on-applied", (gpointer)on_applied);

    /* show the last selected profile if the sliders were not changed since */
    if (chip_profile_selected >= 0
            && chip_profile_matches(&chip_profiles[chip_profile_selected])) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), chip_profile_selected);
    }
    g_signal_connect(G_OBJECT(combo),
                     "changed",
                     G_CALLBACK(on_chip_profile_changed),
                     NULL);
    return combo;
}

#endif
