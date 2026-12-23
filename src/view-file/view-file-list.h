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

#ifndef VIEW_FILE_VIEW_FILE_LIST_H
#define VIEW_FILE_VIEW_FILE_LIST_H

#include <gdk/gdk.h>
#include <glib.h>
#include <gtk/gtk.h>

#include "view-file.h"

class FileData;

struct ViewFileInfoList
{
	FileData *select_fd; /**< Owned reference for deferred image selection. */
	GtkTreeRowReference *selection_anchor;
	gboolean range_selection;

	gboolean thumbs_enabled;
	gint thumb_width;
	gint thumb_height;
	gboolean syncing_selection;
	gboolean syncing_from_details; /**< syncing a user change of the details view selection */
	gboolean select_cursor_locked; /**< select_fd is the cursor row of the current selection batch */
	gboolean syncing_expansion;

	GtkWidget *paned;
	GtkWidget *name_scrolled;
	GtkWidget *details_scrolled;
	GtkWidget *details_view;

	guint scroll_tick_id; /**< Pending viewport restoration, canceled on navigation or destruction. */
	guint select_idle_id; /**< event source id */
};

#define VFLIST(_vf_) ((ViewFileInfoList *)((_vf_)->info))

gboolean vflist_press_key_cb(ViewFile *vf, GtkWidget *widget, guint keyval, GdkModifierType);
void vflist_press_cb(ViewFile *vf, const ViewFileMouseButtonEvent &event);
void vflist_release_cb(ViewFile *vf, const ViewFileMouseButtonEvent &event);

FileData *vflist_find_data_by_coord(ViewFile *vf, gint x, gint y, GtkTreeIter *iter);

void vflist_destroy_cb(ViewFile *vf);
ViewFile *vflist_new(ViewFile *vf);
GtkWidget *vflist_get_view_widget(ViewFile *vf);
GtkWidget *vflist_get_details_view(ViewFile *vf);
void vflist_restore_divider_position(ViewFile *vf);

gboolean vflist_set_fd(ViewFile *vf, FileData *dir_fd);
gboolean vflist_refresh(ViewFile *vf);

void vflist_thumb_set(ViewFile *vf, gboolean enable);
void vflist_marks_set(ViewFile *vf, gboolean enable);
void vflist_sort_set(ViewFile *vf, FileData::FileList::SortSettings settings);

GList *vflist_selection_get_one(ViewFile *vf, FileData *fd);
gboolean vflist_rename_in_place(ViewFile *vf, FileData *fd);
void vflist_pop_menu_rename_cb(ViewFile *vf);
void vflist_pop_menu_add_items(ViewFile *vf, GtkWidget *menu);
void vflist_pop_menu_show_star_rating_cb(ViewFile *vf);
void vflist_pop_menu_refresh_cb(ViewFile *vf);
void vflist_popup_destroy_cb(ViewFile *vf);

gint vflist_index_by_fd(const ViewFile *vf, const FileData *fd);

bool vflist_is_selected(const ViewFile *vf, const FileData *fd);
guint vflist_selection_count(ViewFile *vf, gint64 *bytes = nullptr);
GList *vflist_selection_get_list(ViewFile *vf);
std::vector<int> vflist_selection_get_list_by_index(const ViewFile *vf);
void vflist_selection_foreach(ViewFile *vf, const ViewFile::SelectionCallback &func);

void vflist_select_all(ViewFile *vf);
void vflist_select_none(ViewFile *vf);
void vflist_select_invert(ViewFile *vf);
void vflist_select_by_fd(ViewFile *vf, FileData *fd);
void vflist_scroll_to_file(ViewFile *vf, FileData *fd);
void vflist_select_list(ViewFile *vf, const FileDataList *list);

void vflist_mark_to_selection(ViewFile *vf, gint mark, MarkToSelectionMode mode);
void vflist_selection_to_mark(ViewFile *vf, gint mark, SelectionToMarkMode mode);

void vflist_color_set(ViewFile *vf, FileData *fd, gboolean color_set);

void vflist_thumb_progress_count(const GList *list, gint &count, gint &done);
void vflist_read_metadata_progress_count(const GList *list, gint &count, gint &done);
void vflist_set_thumb_fd(ViewFile *vf, FileData *fd);
void vflist_set_marks_fd(ViewFile *vf, FileData *fd);
std::vector<FileData *> vflist_thumb_rows(ViewFile *vf);
std::vector<FileData *> vflist_thumb_visible(ViewFile *vf);

FileData *vflist_star_next_fd(ViewFile *vf);
void vflist_set_star_fd(ViewFile *vf, FileData *fd);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
