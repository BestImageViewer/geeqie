/*
 * Copyright (C) 2004 John Ellis
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Author: John Ellis
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef FULLSCREEN_H
#define FULLSCREEN_H

#include <functional>

#include <glib.h>
#include <gtk/gtk.h>

#include "image-overlay.h"

struct ImageWindow;

struct FullScreenData
{
	GtkWidget *window;
	ImageWindow *imd;

	GtkWidget *normal_window;
	ImageWindow *normal_imd;

	guint hide_mouse_id; /**< event source id */
	guint busy_mouse_id; /**< event source id */

	gint cursor_state;
	OsdShowFlags osd_flags;

	guint saver_block_id; /**< Legacy X11 fallback event source id. */
	guint inhibit_cookie; /**< GTK idle inhibitor owned by this fullscreen window. */
	GtkApplication *inhibit_application; /**< Owned reference while inhibition is active. */

	using StopFunc = std::function<void(FullScreenData *)>;
	StopFunc stop_func;

	gboolean same_region; /**< the returned region will overlap the current location of widget. */
	gboolean cover; /**< the window covers a monitor instead of being fullscreen */

	/* GTK4 does not expose portable toplevel coordinates. Preserve only the
	 * window state that applications are allowed to restore on Wayland. */
	gboolean normal_window_hidden;
	gboolean normal_window_was_visible;
	gboolean normal_window_was_maximized;
	gint normal_window_width;
	gint normal_window_height;
};

FullScreenData *fullscreen_start(GtkWidget *window, ImageWindow *imd,
                                 const FullScreenData::StopFunc &stop_func);
void fullscreen_stop(FullScreenData *fs);
/** @brief Apply screen-blanking preferences to all active fullscreen windows. */
void fullscreen_saver_update();

GtkWidget *fullscreen_prefs_selection_new(const gchar *text, gint *screen_value);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
