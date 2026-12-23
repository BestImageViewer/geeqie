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

#ifndef VIEW_DIR_H
#define VIEW_DIR_H

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <glib.h>
#include <gtk/gtk.h>

#include "filedata/ref.h"

struct LayoutWindow;
struct NewFolderData;

enum DirViewType : guint {
	DIRVIEW_LIST,
	DIRVIEW_TREE,

	DIRVIEW_LAST = DIRVIEW_TREE /**< Keep this up to date! */
};

enum {
	DIR_COLUMN_POINTER = 0,
	DIR_COLUMN_ICON,
	DIR_COLUMN_NAME,
	DIR_COLUMN_COLOR,
	DIR_COLUMN_DATE,
	DIR_COLUMN_LINK,
	DIR_COLUMN_COUNT
};

struct PixmapFolders
{
	GIcon *close;
	GIcon *open;
	GIcon *parent;
	GIcon *deny;
	GIcon *link;
	GIcon *read_only;
	GIcon *collection;
};

struct ViewDir
{
	DirViewType type;
	gpointer info = nullptr;

	GtkWidget *widget = nullptr;
	GtkWidget *view = nullptr;
	GtkWidget *collection_parent = nullptr;
	gchar *collection_path = nullptr;

	FileDataRef dir_fd{nullptr};

	FileData *click_fd = nullptr;

	FileData *drop_fd = nullptr;
	FileDataRef drop_fd_ref{nullptr};
	GList *drop_list = nullptr;
	guint drop_scroll_id; /**< event source id */

	/* func list */
	void (*select_func)(ViewDir *vd, FileData *fd, gpointer data);
	gpointer select_data = nullptr;

	void (*dnd_drop_update_func)(ViewDir *vd);
	void (*dnd_drop_leave_func)(ViewDir *vd);

	LayoutWindow *layout = nullptr;

	GtkWidget *popup = nullptr;
	NewFolderData *new_folder = nullptr;

	PixmapFolders *pf = nullptr;
};

gboolean vd_is_collection(FileData *fd);
/** Return an owned display name, omitting the final suffix for collection files. */
gchar *vd_display_name(FileData *fd);
gboolean vd_read_directories(FileData *dir_fd, GList **list);

ViewDir *vd_new(LayoutWindow *lw);

void vd_set_select_func(ViewDir *vdl, void (*func)(ViewDir *vdl, FileData *fd, gpointer data), gpointer data);

gboolean vd_set_fd(ViewDir *vdl, FileData *dir_fd);
void vd_refresh(ViewDir *vdl);
void vd_set_collection(ViewDir *vd, const gchar *path);
gboolean vd_find_row(ViewDir *vd, FileData *fd, GtkTreeIter *iter);

void vd_color_set(ViewDir *vd, FileData *fd, gint color_set);
void vd_popup_destroy_cb(GtkWidget *widget, gpointer data);
void vd_pop_menu_close(ViewDir *vd);

GtkWidget *vd_drop_menu(ViewDir *vd, gboolean writable, GdkDragAction allowed_actions, gdouble x = 0, gdouble y = 0);
/** @brief Add borrowed file references to a collection; never return a move action. */
GdkDragAction vd_drop_collection(FileData *destination, const GList *files, GdkDragAction allowed_actions, GError **error = nullptr);
void vd_pop_menu(ViewDir *vd, FileData *fd, GtkWidget *parent = nullptr, gdouble x = 0, gdouble y = 0);

void vd_new_folder(ViewDir *vd, FileData *dir_fd);
void vd_new_collection(ViewDir *vd, FileData *dir_fd);

void vd_dnd_drop_scroll_cancel(ViewDir *vd);
void vd_dnd_init(ViewDir *vd);

void vd_color_cb(GtkTreeViewColumn *tree_column, GtkCellRenderer *cell, GtkTreeModel *tree_model, GtkTreeIter *iter, gpointer data);
void vd_activate_cb(GtkTreeView *tview, GtkTreePath *tpath, GtkTreeViewColumn *column, gpointer data);
#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
