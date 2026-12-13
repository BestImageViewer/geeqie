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

#ifndef UI_BOOKMARK_H
#define UI_BOOKMARK_H

#include <functional>
#include <string>

#include <glib.h>
#include <gtk/gtk.h>

#include "path-availability.h"

/* bookmarks */

using BookmarkSelectFunc = std::function<void(const gchar *path)>;
using BookmarkTooltipFunc = std::function<std::string(const gchar *path)>;
using BookmarkViewFunc = std::function<void(gint icon_size, gboolean grid)>;
using BookmarkImageActivateFunc = std::function<void(const gchar *image_path)>;
struct BookmarkDropInfo
{
	GtkWidget *widget; /**< Borrowed bookmark list, valid during the callback. */
	GdkDragAction action; /**< Requested Copy/Move, or NONE to ask. */
	GdkDragAction allowed_actions;
	graphene_point_t position;
	GtkWidget *icon_target = nullptr; /**< Borrowed editable shortcut button when dropped on its icon; valid during the callback. */
};
using BookmarkDropFunc = std::function<GdkDragAction(const gchar *path, GList *list, const BookmarkDropInfo &info)>;
/** Deliver borrowed files only while the bookmark destination is still mapped. */
GdkDragAction bookmark_list_receive_drop(const gchar *path, GList *list, const BookmarkDropInfo &info);
/** Set the icon of a mapped, editable bookmark from one borrowed image file. */
GdkDragAction bookmark_receive_icon_drop(GtkWidget *button, GList *files);
GtkWidget *bookmark_list_new(const gchar *key, const BookmarkSelectFunc &select_func);
/**
 * @brief Check destination availability without disabling editing or reordering.
 * @param check_activation Recheck before selection; false when the select callback validates its destination itself.
 */
void bookmark_list_set_check_availability(GtkWidget *list, gboolean enabled,
                                           PathAvailabilityKind kind = PathAvailabilityKind::ANY, bool check_activation = true);
/** @brief Refresh availability asynchronously without changing saved order. */
void bookmark_list_refresh_availability(GtkWidget *list);
/** Display unavailable entries last, preserving saved order within each group. */
void bookmark_list_set_unavailable_last(GtkWidget *list, bool enabled);
/** Show position numbers 1–9 beside the first nine entries. */
void bookmark_list_set_numbered(GtkWidget *list, gboolean numbered);
/** Set the icon size in logical pixels; icons are rendered at the display scale. */
void bookmark_list_set_icon_size(GtkWidget *list, gint size);
gint bookmark_list_get_icon_size(GtkWidget *list);
/** Show the entries in a reflowing grid, with names below the icons, instead of a vertical list. */
void bookmark_list_set_grid(GtkWidget *list, gboolean grid);
gboolean bookmark_list_get_grid(GtkWidget *list);
/** Offer the icon size and grid choices in the context menu; @a view_func is called after the user changes them. */
void bookmark_list_set_view_func(GtkWidget *list, const BookmarkViewFunc &view_func);
/** Call @a image_activate_func when an entry is double-clicked, with its destination if that is an image, otherwise with the image shown as its icon. */
void bookmark_list_set_image_activate_func(GtkWidget *list, const BookmarkImageActivateFunc &image_activate_func);
/** @return Borrowed path at a zero-based visible position, or nullptr. */
const gchar *bookmark_list_get_path_at_index(GtkWidget *list, guint index);
void bookmark_list_set_key(GtkWidget *list, const gchar *key);
void bookmark_list_set_selected_path(GtkWidget *list, const gchar *path);
/** Set the CSS class that highlights the selected entries instead of the default "suggested-action". */
void bookmark_list_set_selected_style(GtkWidget *list, const gchar *css_class);
void bookmark_list_set_select_only_on_ctrl(GtkWidget *list, gboolean enabled);
/** @return Borrowed path of the highlighted entry, or nullptr if it is absent. */
const gchar *bookmark_list_get_selected_path(GtkWidget *list);
void bookmark_list_set_no_defaults(GtkWidget *list, gint no_defaults);
void bookmark_list_set_editable(GtkWidget *list, gint editable);
void bookmark_list_set_only_directories(GtkWidget *list, gint only_directories);
void bookmark_list_set_tooltip_func(GtkWidget *list, const BookmarkTooltipFunc &tooltip_func);
void bookmark_list_set_drop_func(GtkWidget *list, const BookmarkDropFunc &drop_func);
void bookmark_list_add(GtkWidget *list, const gchar *name, const gchar *path);

void bookmark_setup_default();

void bookmark_add_dialog(const gchar *title, GtkWidget *list);

/* history combo entry */

GtkWidget *history_combo_new(GtkWidget **entry, const gchar *text,
                             std::string history_key, gint max_levels);
void history_combo_append_history(GtkWidget *widget, const gchar *text);


#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
