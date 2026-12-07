/** \file   sidenginemodelwidget.h
 * \brief   Widget to select SID engine and model - header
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
 *
 */

#ifndef VICE_SIDENGINEMODELWIDGET_H
#define VICE_SIDENGINEMODELWIDGET_H

#include <gtk/gtk.h>

GtkWidget * sid_engine_model_widget_create(void);
void        sid_engine_model_widget_set_callback(void (*callback)(int, int));
void        sid_engine_model_widget_sync(void);

/* Engines (each once) and their names, as the engine lists show them */
int         sid_engines_get(int *engines, const char **names, int max);

/* Does the engine offer this model / a choice of models (a hardware engine
 * doesn't: its chips are the models)? */
gboolean    sid_engine_has_model(int engine, int model);
gboolean    sid_engine_has_models(int engine);

/* The model to keep when switching to the engine: SidModel if the engine has
 * it, an 8580 for an 8580 + digi boost, else the engine's first model */
int         sid_engine_pick_model(int engine);

/* Switch to the engine (keeping the model if it can): 1 changed, 0 it was
 * the engine already, -1 failed */
int         sid_engine_select(int engine);

/* SID #1's model: a list of the engine's models and "Digi boost" (8580).
 * on_changed (may be NULL) is called after SidModel was set from it. */
GtkWidget * sid_model_box_create(void (*on_changed)(void));

/* Show SidEngine's models and SidModel in every model box */
void        sid_model_boxes_update(void);

#endif
