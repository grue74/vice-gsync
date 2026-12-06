/** \file   sidenginemodelwidget.c
 * \brief   Widget to select SID engine and model
 *
 * \author  Bas Wassink <b.wassink@ziggo.nl>
 */

/*
 * $VICERES SidModel    all
 *  (all = if a SidCart is installed)
 * $VICERES SidEngine   all
 *  (all = if a SidCart is installed)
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
#include <stdlib.h>
#include <string.h>

#include "resources.h"
#include "sid.h"
#include "vice_gtk3.h"

#include "sidenginemodelwidget.h"


/** \brief  Optional extra callback for the SID settings glue logic
 */
static void (*extra_callback)(int, int) = NULL;

/** \brief  The SID #1 model boxes that exist now (an engine change refills them) */
static GSList *model_boxes = NULL;

/** \brief  The models a model box can offer */
static const struct {
    int model;          /**< SidModel */
    const char *name;   /**< shown */
} box_models[] = {
    { SID_MODEL_6581,   "6581" },
    { SID_MODEL_8580,   "8580" },
    { SID_MODEL_DTVSID, "DTVSID" },
    { -1,               NULL }
};


/* ---- engines and models -------------------------------------------------- */

/** \brief  Number of entries of an engine in VICE's engine/model list */
static int engine_entries(int engine)
{
    sid_engine_model_t **list = sid_get_engine_model_list();
    int n = 0;
    int i;

    for (i = 0; list[i] != NULL; i++) {
        if (((list[i]->value >> 8) & 0xff) == engine) {
            n++;
        }
    }
    return n;
}

gboolean sid_engine_has_model(int engine, int model)
{
    sid_engine_model_t **list = sid_get_engine_model_list();
    int i;

    for (i = 0; list[i] != NULL; i++) {
        if (list[i]->value == ((engine << 8) | model)) {
            return TRUE;
        }
    }
    return FALSE;
}

gboolean sid_engine_has_models(int engine)
{
    /* a hardware engine is listed once: its chips are the models */
    return engine_entries(engine) > 1;
}

int sid_engine_pick_model(int engine)
{
    sid_engine_model_t **list = sid_get_engine_model_list();
    int model = 0;
    int i;

    resources_get_int("SidModel", &model);
    if (!sid_engine_has_models(engine) || sid_engine_has_model(engine, model)) {
        return model;
    }
    if (model == SID_MODEL_8580D && sid_engine_has_model(engine, SID_MODEL_8580)) {
        return SID_MODEL_8580;
    }
    for (i = 0; list[i] != NULL; i++) {
        if (((list[i]->value >> 8) & 0xff) == engine) {
            return list[i]->value & 0xff;
        }
    }
    return model;
}

int sid_engines_get(int *engines, const char **names, int max)
{
    static char name_buf[16][48];
    sid_engine_model_t **list = sid_get_engine_model_list();
    int n = 0;
    int i;

    for (i = 0; list[i] != NULL && n < max && n < 16; i++) {
        int engine = (list[i]->value >> 8) & 0xff;
        const char *open;
        const char *close;
        int k;
        int seen = 0;

        for (k = 0; k < n; k++) {
            if (engines[k] == engine) {
                seen = 1;
            }
        }
        if (seen) {
            continue;
        }
        /* "6581 (reSIDfp-grue)": the part in brackets; a hardware engine's
           one entry: its name */
        open = strchr(list[i]->name, '(');
        close = open != NULL ? strchr(open, ')') : NULL;
        if (open != NULL && close != NULL && sid_engine_has_models(engine)) {
            g_snprintf(name_buf[n], sizeof name_buf[n], "%.*s", (int)(close - open - 1), open + 1);
        } else if (!sid_engine_has_models(engine)) {
            g_snprintf(name_buf[n], sizeof name_buf[n], "%s", list[i]->name);
        } else {
            switch (engine) {
                case SID_ENGINE_FASTSID:
                    g_snprintf(name_buf[n], sizeof name_buf[n], "Fast SID");
                    break;
                case SID_ENGINE_RESID:
                    g_snprintf(name_buf[n], sizeof name_buf[n], "ReSID");
                    break;
                case SID_ENGINE_RESIDFP:
                    g_snprintf(name_buf[n], sizeof name_buf[n], "reSIDfp-grue");
                    break;
                default:
                    g_snprintf(name_buf[n], sizeof name_buf[n], "%s", list[i]->name);
                    break;
            }
        }
        engines[n] = engine;
        names[n] = name_buf[n];
        n++;
    }
    return n;
}

int sid_engine_select(int engine)
{
    int current = 0;
    int model;

    resources_get_int("SidEngine", &current);
    if (engine == current) {
        return 0;
    }
    model = sid_engine_pick_model(engine);
    if (sid_set_engine_model(engine, model) < 0) {
        return -1;
    }
    sid_model_boxes_update();
    return 1;
}


/* ---- SID #1's model: a list and "Digi boost" ----------------------------- */

/** \brief  The model a box shows: its list, plus digi boost on an 8580 */
static void model_box_apply(GtkWidget *box)
{
    GtkWidget *combo = g_object_get_data(G_OBJECT(box), "combo");
    GtkWidget *boost = g_object_get_data(G_OBJECT(box), "boost");
    void (*on_changed)(void) = g_object_get_data(G_OBJECT(box), "on-changed");
    const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo));
    int engine = 0;
    int current = 0;
    int model;

    if (id == NULL || (model = atoi(id)) < 0) {
        return;
    }
    resources_get_int("SidEngine", &engine);
    resources_get_int("SidModel", &current);
    if (model == SID_MODEL_8580 && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(boost))
            && sid_engine_has_model(engine, SID_MODEL_8580D)) {
        model = SID_MODEL_8580D;
    }
    if (model == current) {
        return;
    }
    sid_set_engine_model(engine, model);
    sid_model_boxes_update();
    sid_engine_model_widget_sync();
    if (on_changed != NULL) {
        on_changed();
    }
}

/** \brief  A box's model list or its "Digi boost" changed */
static void on_model_box_changed(GtkWidget *widget, gpointer box)
{
    model_box_apply(GTK_WIDGET(box));
}

/** \brief  A model box is gone */
static void on_model_box_destroy(GtkWidget *box, gpointer data)
{
    model_boxes = g_slist_remove(model_boxes, box);
}

/** \brief  Show the engine's models and SidModel in a box */
static void model_box_update(GtkWidget *box)
{
    GtkWidget *combo = g_object_get_data(G_OBJECT(box), "combo");
    GtkWidget *boost = g_object_get_data(G_OBJECT(box), "boost");
    gulong hc = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(box), "handler-combo"));
    gulong hb = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(box), "handler-boost"));
    int engine = 0;
    int model = 0;
    int n = 0;
    int i;
    char id[16];

    resources_get_int("SidEngine", &engine);
    resources_get_int("SidModel", &model);
    g_signal_handler_block(combo, hc);
    g_signal_handler_block(boost, hb);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
    if (sid_engine_has_models(engine)) {
        for (i = 0; box_models[i].name != NULL; i++) {
            if (sid_engine_has_model(engine, box_models[i].model)) {
                g_snprintf(id, sizeof id, "%d", box_models[i].model);
                gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), id, box_models[i].name);
                n++;
            }
        }
    }
    if (n == 0) {
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), "-1", "(the chip in it)");
    }
    g_snprintf(id, sizeof id, "%d", model == SID_MODEL_8580D ? SID_MODEL_8580 : model);
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), id)) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
    }
    gtk_widget_set_sensitive(combo, n > 1);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(boost), model == SID_MODEL_8580D);
    gtk_widget_set_sensitive(boost, n > 0
                             && (model == SID_MODEL_8580 || model == SID_MODEL_8580D)
                             && sid_engine_has_model(engine, SID_MODEL_8580D));
    g_signal_handler_unblock(boost, hb);
    g_signal_handler_unblock(combo, hc);
}

void sid_model_boxes_update(void)
{
    GSList *l;

    for (l = model_boxes; l != NULL; l = l->next) {
        model_box_update(GTK_WIDGET(l->data));
    }
}

GtkWidget *sid_model_box_create(void (*on_changed)(void))
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *combo = gtk_combo_box_text_new();
    GtkWidget *boost = gtk_check_button_new_with_label("Digi boost");
    gulong handler;

    gtk_widget_set_tooltip_text(combo, "The model of SID #1");
    gtk_widget_set_tooltip_text(boost,
            "8580 only: the digi boost modification, so that samples played through"
            " the volume register are heard");
    g_object_set_data(G_OBJECT(box), "combo", combo);
    g_object_set_data(G_OBJECT(box), "boost", boost);
    g_object_set_data(G_OBJECT(box), "on-changed", (gpointer)on_changed);
    handler = g_signal_connect(G_OBJECT(combo), "changed",
                               G_CALLBACK(on_model_box_changed), box);
    g_object_set_data(G_OBJECT(box), "handler-combo", GSIZE_TO_POINTER(handler));
    handler = g_signal_connect(G_OBJECT(boost), "toggled",
                               G_CALLBACK(on_model_box_changed), box);
    g_object_set_data(G_OBJECT(box), "handler-boost", GSIZE_TO_POINTER(handler));
    gtk_box_pack_start(GTK_BOX(box), combo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), boost, FALSE, FALSE, 0);
    model_box_update(box);
    model_boxes = g_slist_prepend(model_boxes, box);
    g_signal_connect_unlocked(G_OBJECT(box), "destroy", G_CALLBACK(on_model_box_destroy), NULL);
    gtk_widget_show_all(box);
    return box;
}


/* ---- the engine radio buttons -------------------------------------------- */

#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
/** \brief  Handler for the 'toggled' event of the SID engine radio buttons
 *
 * \param[in]   radio   radio button triggering the event
 * \param[in]   data    the engine
 */
static void on_radio_toggled(GtkWidget *radio, gpointer data)
{
    int engine = GPOINTER_TO_INT(data);
    int model = 0;

    /* Do not update engine/model when deactivating a radio button, stupid
     * compyx!
     */
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(radio))) {
        return;
    }
    if (sid_engine_select(engine) > 0) {
        resources_get_int("SidModel", &model);
        /* user-defined callback? */
        if (extra_callback != NULL) {
            extra_callback(engine, model);
        }
    }
}
#endif

/** \brief  The radio buttons' grid while it exists */
static GtkWidget *engine_model_grid = NULL;

/** \brief  The grid is gone */
static void on_engine_model_grid_destroy(GtkWidget *widget, gpointer data)
{
    engine_model_grid = NULL;
}

/** \brief  Show SidEngine again, after it was set elsewhere */
void sid_engine_model_widget_sync(void)
{
    GList *children;
    GList *l;
    int engine = 0;

    if (engine_model_grid == NULL) {
        return;
    }
    resources_get_int("SidEngine", &engine);
    children = gtk_container_get_children(GTK_CONTAINER(engine_model_grid));
    for (l = children; l != NULL; l = l->next) {
        if (GTK_IS_RADIO_BUTTON(l->data)
                && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l->data), "engine")) == engine) {
            /* the toggle handler sees the engine unchanged: no set, no callback */
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(l->data), TRUE);
        }
    }
    g_list_free(children);
}

/** \brief  Create SID engine selection widget (the model is chosen with
 *          sid_model_box_create())
 *
 * \return  GtkGrid
 */
GtkWidget *sid_engine_model_widget_create(void)
{
    GtkWidget           *grid  = gtk_grid_new();
/* NOTE: returns an empty widget grid when no SID engine is available */
#if defined(HAVE_FASTSID) || defined(HAVE_RESID) || defined(HAVE_RESID_DTV) || defined(HAVE_RESIDFP)
    GtkWidget           *label;
    GtkWidget           *last = NULL;
    GSList              *group = NULL;
    int                  engines[16];
    const char          *names[16];
    int                  count;
    int                  engine = 0;
    int                  i;
    int                  row = 0;

    resources_get_int("SidEngine", &engine);

    label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label), "<b>SID engine</b>");
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(label, 8);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);
    row++;

    count = sid_engines_get(engines, names, 16);
    for (i = 0; i < count; i++) {
        GtkWidget *radio;
        radio = gtk_radio_button_new_with_label(group, names[i]);
        gtk_radio_button_join_group(GTK_RADIO_BUTTON(radio),
                                    GTK_RADIO_BUTTON(last));
        if (engines[i] == engine) {
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(radio), TRUE);
        }
        g_object_set_data(G_OBJECT(radio), "engine", GINT_TO_POINTER(engines[i]));
        g_signal_connect(G_OBJECT(radio),
                         "toggled",
                         G_CALLBACK(on_radio_toggled),
                         GINT_TO_POINTER(engines[i]));
        gtk_grid_attach(GTK_GRID(grid), radio, 0, row, 1, 1);
        last = radio;
        row++;
    }
    engine_model_grid = grid;
    g_signal_connect_unlocked(G_OBJECT(grid), "destroy",
                              G_CALLBACK(on_engine_model_grid_destroy), NULL);
#endif
    gtk_widget_show_all(grid);
    return grid;
}


/** \brief  Set callback to be triggered on SID model or engine changes
 *
 * The callback function will receive (engine, model).
 *
 * \param[in]   callback    function to call on model/engine change
 */
void sid_engine_model_widget_set_callback(void (*callback)(int, int))
{
    extra_callback = callback;
}
