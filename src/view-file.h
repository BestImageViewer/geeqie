/*
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Author: Laurent Monin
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

#ifndef VIEW_FILE_H
#define VIEW_FILE_H

#include <ctime>
#include <functional>

#include <glib.h>
#include <gtk/gtk.h>

#include "filedata.h"
#include "main-defines.h"

struct LayoutWindow;
struct ThumbLoader;
struct ViewFileThumbnails;

enum FileViewType : guint {
	FILEVIEW_LIST,
	FILEVIEW_ICON,

	FILEVIEW_LAST = FILEVIEW_ICON /**< Keep this up to date! */
};

struct CollectionData;

enum class FileViewSource { DIRECTORY, COLLECTION };

/** Identifies progress independently of its translated display text. */
enum class FileViewProgressKind { RESET, THUMBNAILS, METADATA };

struct ViewFile
{
	FileViewType type; 	/**< @todo (xsdg): Turn this into a union (see VFLIST and VFICON). */

	gpointer info;

	GtkWidget *widget;
	GtkWidget *listview;
	GtkWidget *scrolled;
	GtkWidget *filter;
	GtkWidget *filter_check[FILEDATA_MARKS_SIZE];

	struct {
		GtkWidget *control;
		GtkWidget *entry;
		GtkWidget *history_button;
		GtkWidget *frame;
		gint selected;
		gint last_selected;
		gboolean case_sensitive;
	} file_filter;

	FileViewSource source;
	FileData *dir_fd;
	CollectionData *collection;
	GHashTable *collection_order;
	GList *monitored_files;
	GList *list;

	FileData *click_fd;
	FileData *drag_fd; /**< Owned reference to the image grabbed at mouse press. */
	gboolean drag_started;
	gboolean preserve_selection;
	FileDataList *drag_selection;

	FileData::FileList::SortSettings sort;

	/* func list */
	void (*func_thumb_status)(ViewFile *vf, FileViewProgressKind kind, gdouble val, const gchar *text, gpointer data);
	gpointer data_thumb_status;

	void (*func_status)(ViewFile *vf, gpointer data);
	gpointer data_status;

	LayoutWindow *layout;

	GtkWidget *popup;

	/* thumbs updates*/
	gboolean thumbs_running;
	ViewFileThumbnails *thumbnails;

	/* marks */
	gboolean marks_enabled;
	gint active_mark;
	gint clicked_mark;
	GtkEventController *marks_filter_controller;
	GtkEventController *marks_filter_context_controller;
	gulong marks_filter_tooltip_id;

	/* stars */
	FileData *stars_filedata;
	guint stars_id;

	/* refresh */
	guint refresh_idle_id; /**< event source id */
	time_t time_refresh_set; /**< time when refresh_idle_id was set */

	GList *editmenu_fd_list; /**< file list for edit menu */

	guint color_label_filter;
	guint read_metadata_in_idle_id;
	guint marks_load_idle_id;
	GQueue *marks_load_queue;
	GHashTable *marks_load_pending;

	using SelectionCallback = std::function<void(FileData *)>;
};

/** Read cached marks for display and defer unresolved keyword lookups. */
gboolean vf_mark_get_for_display(ViewFile *vf, FileData *fd, gint mark);
void vf_marks_load_cancel(ViewFile *vf);

struct ViewFileMouseButtonEvent
{
	GtkWidget *widget;
	guint button;
	gdouble x;
	gdouble y;
	GdkModifierType state;
	gint n_press;
};

void vf_send_update(ViewFile *vf);

ViewFile *vf_new(FileViewType type, FileData *dir_fd);

void vf_set_status_func(ViewFile *vf, void (*func)(ViewFile *vf, gpointer data), gpointer data);
void vf_set_thumb_status_func(ViewFile *vf, void (*func)(ViewFile *vf, FileViewProgressKind kind, gdouble val, const gchar *text, gpointer data), gpointer data);

void vf_set_layout(ViewFile *vf, LayoutWindow *layout);

gboolean vf_set_fd(ViewFile *vf, FileData *fd);
gboolean vf_refresh(ViewFile *vf);
gboolean vf_set_collection(ViewFile *vf, CollectionData *cd);
gboolean vf_read_source(ViewFile *vf, GList **list);
gint vf_filelist_compare(ViewFile *vf, const FileData *a, const FileData *b);
GList *vf_filelist_sort(ViewFile *vf, GList *list);
void vf_refresh_idle(ViewFile *vf);

void vf_thumb_set(ViewFile *vf, gboolean enable);
void vf_marks_set(ViewFile *vf, gboolean enable);
void vf_sort_set(ViewFile *vf, FileData::FileList::SortSettings settings);

guint vf_marks_get_filter(ViewFile *vf);
void vf_mark_filter_toggle(ViewFile *vf, gint mark);

guint vf_class_get_filter(ViewFile *vf);
guint vf_rating_get_filter(ViewFile *vf);

GList *vf_selection_get_one(ViewFile *vf, FileData *fd);
GList *vf_pop_menu_file_list(ViewFile *vf);
GtkWidget *vf_pop_menu(ViewFile *vf, GtkWidget *parent = nullptr, gdouble x = 0, gdouble y = 0);
void vf_pop_menu_close(ViewFile *vf);

FileData *vf_index_get_data(ViewFile *vf, gint row);
gint vf_index_by_fd(ViewFile *vf, FileData *in_fd);
guint vf_count(ViewFile *vf, gint64 *bytes = nullptr);
GList *vf_get_list(ViewFile *vf);
FileData *vf_find_data_by_coord(ViewFile *vf, gint x, gint y, GtkTreeIter *iter);
bool vf_is_selected(const ViewFile *vf, const FileData *fd);
void vf_drag_clear(ViewFile *vf);
void vf_click_at_point(ViewFile *vf, gdouble x, gdouble y, GdkModifierType state);

guint vf_selection_count(ViewFile *vf, gint64 *bytes);
GList *vf_selection_get_list(ViewFile *vf);
std::vector<int> vf_selection_get_list_by_index(const ViewFile *vf);
void vf_selection_foreach(ViewFile *vf, const ViewFile::SelectionCallback &func);

void vf_select_all(ViewFile *vf);
void vf_select_none(ViewFile *vf);
void vf_select_invert(ViewFile *vf);
void vf_select_by_fd(ViewFile *vf, FileData *fd);
/** @brief Scroll a file into view without changing selection or keyboard focus. */
void vf_scroll_to_file(ViewFile *vf, FileData *fd);
void vf_select_list(ViewFile *vf, const FileDataList *list);

void vf_mark_to_selection(ViewFile *vf, gint mark, MarkToSelectionMode mode);
void vf_selection_to_mark(ViewFile *vf, gint mark, SelectionToMarkMode mode);

void vf_refresh_idle_cancel(ViewFile *vf);
void vf_notify_cb(FileData *fd, NotifyType type, gpointer data);

void vf_thumb_update(ViewFile *vf);
/**
 * @brief Returns the thumbnail size to load, in pixels
 *
 * The icon view shows thumbnails at the configured size in logical pixels,
 * so it loads them at the display scale to keep them sharp.
 */
void vf_thumb_request_size(ViewFile *vf, gint &width, gint &height);
void vf_thumb_cleanup(ViewFile *vf);
void vf_thumb_stop(ViewFile *vf);
void vf_set_thumb_fd(ViewFile *vf, FileData *fd);
void vf_thumb_continue(ViewFile *vf);
void vf_read_metadata_in_idle(ViewFile *vf);
void vf_file_filter_set(ViewFile *vf, gboolean enable);
GRegex *vf_file_filter_get_filter(ViewFile *vf);

void vf_star_update(ViewFile *vf);
void vf_star_stop(ViewFile *vf);
void vf_star_cleanup(ViewFile *vf);

void vf_collection_move(ViewFile *vf, const FileDataList *files, FileData *before);

#endif /* VIEW_FILE_H */
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
