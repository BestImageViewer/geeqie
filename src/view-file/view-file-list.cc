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

#include "view-file-list.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib-object.h>

#include "cellrenderericon.h"
#include "collect.h"
#include "color-label.h"
#include "date-time.h"
#include "dnd.h"
#include "filedata.h"
#include "intl.h"
#include "layout-image.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "pixbuf-util.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-tree-edit.h"
#include "utilops.h"
#include "view-file-thumbnail.h"
#include "view-file.h"

/* Index to tree store */
enum {
	FILE_COLUMN_POINTER = 0,
	FILE_COLUMN_VERSION = 1,
	FILE_COLUMN_THUMB = 2,
	FILE_COLUMN_FORMATTED = 3,
	FILE_COLUMN_FORMATTED_WITH_STARS = 4,
	FILE_COLUMN_NAME = 5,
	FILE_COLUMN_SIDECARS = 6,
	FILE_COLUMN_STAR_RATING = 7,
	FILE_COLUMN_SIZE = 8,
	FILE_COLUMN_DATE = 9,
	FILE_COLUMN_EXPANDED = 10,
	FILE_COLUMN_COLOR = 11,
	FILE_COLUMN_MARKS = 12,
	FILE_COLUMN_MARKS_LAST = FILE_COLUMN_MARKS + FILEDATA_MARKS_SIZE - 1,
	FILE_COLUMN_COUNT = 22
};

static GdkPixbuf *vflist_scale_thumb(GdkPixbuf *pixbuf)
{
	if (!pixbuf) return nullptr;

	gint width;
	gint height;
	pixbuf_scale_aspect(options->thumbnails.size.width,
	                    options->thumbnails.size.height,
	                    gdk_pixbuf_get_width(pixbuf),
	                    gdk_pixbuf_get_height(pixbuf),
	                    width, height);

	if (width == gdk_pixbuf_get_width(pixbuf) && height == gdk_pixbuf_get_height(pixbuf))
		{
		return GDK_PIXBUF(g_object_ref(pixbuf));
		}

	return gdk_pixbuf_scale_simple(pixbuf, width, height, options->thumbnails.quality);
}


/* Index to tree view */
enum {
	FILE_VIEW_COLUMN_EXPANDER = 0,
	FILE_VIEW_COLUMN_MARKS = 1,
	FILE_VIEW_COLUMN_MARKS_LAST = FILE_VIEW_COLUMN_MARKS + FILEDATA_MARKS_SIZE - 1,
	FILE_VIEW_COLUMN_THUMB = 11,
	FILE_VIEW_COLUMN_FORMATTED = 12,
	FILE_VIEW_COLUMN_FORMATTED_WITH_STARS = 13,
	FILE_VIEW_COLUMN_STAR_RATING = 14,
	FILE_VIEW_COLUMN_SIZE = 15,
	FILE_VIEW_COLUMN_DATE = 16,
	FILE_VIEW_COLUMN_COUNT = 17
};



static gboolean vflist_row_rename_cb(TreeEditData *td, const gchar *old_name, const gchar *new_name, gpointer data);
static void vflist_populate_view(ViewFile *vf, gboolean force);
static gboolean vflist_is_multiline(ViewFile *vf);
static void vflist_scroll_cancel(ViewFile *vf);
static void vflist_selection_sync_cb(GtkTreeSelection *source, gpointer data);

static void vflist_select_set(ViewFile *vf, FileData *fd)
{
	// Acquire first: replacing a pending selection with itself must keep it alive.
	fd = file_data_ref(fd);
	file_data_unref(VFLIST(vf)->select_fd);
	VFLIST(vf)->select_fd = fd;
}

static void vflist_select_cancel(ViewFile *vf)
{
	g_clear_handle_id(&VFLIST(vf)->select_idle_id, g_source_remove);
	vflist_select_set(vf, nullptr);
	VFLIST(vf)->select_cursor_locked = FALSE;
}

static gboolean vflist_thumb_size_changed(ViewFile *vf)
{
	auto *info = VFLIST(vf);
	const gboolean changed = info->thumb_width != options->thumbnails.size.width ||
	                         info->thumb_height != options->thumbnails.size.height;

	info->thumb_width = options->thumbnails.size.width;
	info->thumb_height = options->thumbnails.size.height;

	return changed;
}
static gchar *vflist_get_formatted(ViewFile *vf, const gchar *name, const gchar *sidecars, const gchar *size, const gchar *time, gboolean expanded, const gchar *star_rating, const gchar *infotext);
static void vflist_listview_mark_toggled_cb(GtkCellRendererToggle *cell, gchar *path_str, gpointer data);


/*
 *-----------------------------------------------------------------------------
 * misc
 *-----------------------------------------------------------------------------
 */
struct ViewFileFindRowData {
	const FileData *fd;
	GtkTreeIter *iter;
	bool found;
};

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static gboolean vflist_find_row_cb(GtkTreeModel *model, GtkTreePath *, GtkTreeIter *iter, gpointer data)
{
	FileData *fd;
	gtk_tree_model_get(model, iter, FILE_COLUMN_POINTER, &fd, -1);

	auto *find = static_cast<ViewFileFindRowData *>(data);
	find->found = (fd == find->fd);

	if (!find->found) return FALSE;

	*find->iter = *iter;
	return TRUE;
}

static bool vflist_find_row(const ViewFile *vf, const FileData *fd, GtkTreeIter *iter)
{
	ViewFileFindRowData data{ fd, iter, false };

	GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
	gtk_tree_model_foreach(model, vflist_find_row_cb, &data);

	return data.found;
}

FileData *vflist_find_data_by_coord(ViewFile *vf, gint x, gint y, GtkTreeIter *)
{
	g_autoptr(GtkTreePath) tpath = nullptr;
	GtkTreeViewColumn *column;

	if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(vf->listview), x, y,
	                                   &tpath, &column, nullptr, nullptr))
		{
		return nullptr;
		}

	GtkTreeIter row;
	FileData *fd;

	GtkTreeModel *store = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
	gtk_tree_model_get_iter(store, &row, tpath);
	gtk_tree_model_get(store, &row, FILE_COLUMN_POINTER, &fd, -1);

	return fd;
}

static gboolean vflist_filename_tooltip_cb(GtkWidget *widget, gint x, gint y, gboolean keyboard_mode,
	                                        GtkTooltip *tooltip, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	if (keyboard_mode && !vf->collection) return FALSE;

	auto *tree_view = GTK_TREE_VIEW(widget);
	gint tree_x;
	gint tree_y;
	gtk_tree_view_convert_widget_to_bin_window_coords(tree_view, x, y, &tree_x, &tree_y);

	g_autoptr(GtkTreePath) path = nullptr;
	GtkTreeViewColumn *column = nullptr;
	if (keyboard_mode)
		{
		gtk_tree_view_get_cursor(tree_view, &path, &column);
		if (!path) return FALSE;
		}
	else if (!gtk_tree_view_get_path_at_pos(tree_view, tree_x, tree_y, &path, &column, nullptr, nullptr)) return FALSE;

	const gint column_store_idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(column), "column_store_idx"));
	if (!vf->collection)
		{
		if (column_store_idx != FILE_COLUMN_EXPANDED &&
		    column_store_idx != FILE_COLUMN_FORMATTED && column_store_idx != FILE_COLUMN_FORMATTED_WITH_STARS) return FALSE;
		}

	GtkTreeIter iter;
	GtkTreeModel *model = gtk_tree_view_get_model(tree_view);
	if (!gtk_tree_model_get_iter(model, &iter, path)) return FALSE;

	FileData *fd = nullptr;
	g_autofree gchar *name = nullptr;
	gtk_tree_model_get(model, &iter, FILE_COLUMN_POINTER, &fd, FILE_COLUMN_NAME, &name, -1);
	if (!fd || !name) return FALSE;
	if (column_store_idx == FILE_COLUMN_EXPANDED)
		{
		if (!options->color_labels.enabled || fd->color_label_version != fd->version ||
		    !fd->color_label || !*fd->color_label) return FALSE;
		gtk_tooltip_set_text(tooltip, fd->color_label);
		gtk_tree_view_set_tooltip_cell(tree_view, tooltip, path, column, nullptr);
		return TRUE;
		}

	const gchar *label_text = options->color_labels.enabled ? color_label_read(fd) : "";
	if (*label_text)
		{
		g_autofree gchar *text = g_strdup_printf(_("%s\nColor label: %s"), vf->collection ? fd->path : name, label_text);
		gtk_tooltip_set_text(tooltip, text);
		gtk_tree_view_set_tooltip_row(tree_view, tooltip, path);
		return TRUE;
		}
	if (vf->collection)
		{
		gtk_tooltip_set_text(tooltip, fd->path);
		gtk_tree_view_set_tooltip_row(tree_view, tooltip, path);
		return TRUE;
		}

	GdkRectangle cell_area;
	gtk_tree_view_get_cell_area(tree_view, path, column, &cell_area);
	g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(widget, name);
	gint text_width;
	pango_layout_get_pixel_size(layout, &text_width, nullptr);
	const gint visible_width = gtk_widget_get_width(widget) - MAX(cell_area.x, 0);
	if (text_width <= visible_width) return FALSE;

	gtk_tooltip_set_text(tooltip, name);
	gtk_tree_view_set_tooltip_row(tree_view, tooltip, path);
	return TRUE;
}

static gboolean vflist_store_clear_cb(GtkTreeModel *model, GtkTreePath *, GtkTreeIter *iter, gpointer)
{
	FileData *fd;
	gtk_tree_model_get(model, iter, FILE_COLUMN_POINTER, &fd, -1);

	/* it seems that gtk_tree_store_clear may call some callbacks
	   that use the column. Set the pointer to NULL to be safe. */
	gtk_tree_store_set(GTK_TREE_STORE(model), iter, FILE_COLUMN_POINTER, NULL, -1);
	file_data_unref(fd);
	return FALSE;
}

/** Keep the two list selections consistent after a complete batch of changes. */
class FileListSelectionUpdate
{
public:
	explicit FileListSelectionUpdate(ViewFile *vf)
		: vf(vf), was_syncing(VFLIST(vf)->syncing_selection)
	{
		VFLIST(vf)->syncing_selection = TRUE;
	}

	~FileListSelectionUpdate()
	{
		VFLIST(vf)->syncing_selection = was_syncing;
		if (!was_syncing)
			{
			vflist_selection_sync_cb(gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview)), vf);
			}
	}

	FileListSelectionUpdate(const FileListSelectionUpdate &) = delete;
	FileListSelectionUpdate &operator=(const FileListSelectionUpdate &) = delete;

private:
	ViewFile *vf;
	gboolean was_syncing;
};

static void vflist_store_clear(ViewFile *vf, gboolean unlock_files)
{
	const FileListSelectionUpdate selection_update(vf);
	GtkTreeModel *store;
	vflist_select_cancel(vf);

	if (unlock_files && vf->marks_enabled)
		{
		// unlock locked files in this directory
		GList *files = nullptr;
		if (vf->collection)
			files = filelist_copy(vf->list);
		else if (vf->dir_fd)
			filelist_read(vf->dir_fd, &files, nullptr);
		GList *work = files;
		while (work)
			{
			auto fd = static_cast<FileData *>(work->data);
			work = work->next;
			file_data_unlock(fd);
			file_data_unref(fd);  // undo the ref that got added in filelist_read
			}
		g_list_free(files);
		}

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
	gtk_tree_model_foreach(store, vflist_store_clear_cb, nullptr);
	gtk_tree_store_clear(GTK_TREE_STORE(store));
	vflist_select_cancel(vf);
}

void vflist_color_set(ViewFile *vf, FileData *fd, gboolean color_set)
{
	GtkTreeIter iter;
	if (!vflist_find_row(vf, fd, &iter)) return;

	GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
	gtk_tree_store_set(GTK_TREE_STORE(model), &iter, FILE_COLUMN_COLOR, color_set, -1);
}

static void vflist_move_cursor(ViewFile *vf, GtkTreeIter *iter)
{
	GtkTreeModel *store;

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));

	g_autoptr(GtkTreePath) tpath = gtk_tree_model_get_path(store, iter);
	gtk_tree_view_set_cursor(GTK_TREE_VIEW(vf->listview), tpath, nullptr, FALSE);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif


/*
 *-----------------------------------------------------------------------------
 * dnd
 *-----------------------------------------------------------------------------
 */

/*
 *-----------------------------------------------------------------------------
 * pop-up menu
 *-----------------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
GList *vflist_selection_get_one(ViewFile *vf, FileData *fd)
{
	GList *list = nullptr;

	if (fd->sidecar_files)
		{
		/* check if the row is expanded */
		GtkTreeModel *store;
		GtkTreeIter iter;

		store = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
		if (vflist_find_row(vf, fd, &iter))
			{
			g_autoptr(GtkTreePath) tpath = gtk_tree_model_get_path(store, &iter);
			if (!gtk_tree_view_row_expanded(GTK_TREE_VIEW(vf->listview), tpath))
				{
				/* unexpanded - add whole group */
				list = filelist_copy(fd->sidecar_files);
				}
			}
		}

	return g_list_prepend(list, file_data_ref(fd));
}

gboolean vflist_rename_in_place(ViewFile *vf, FileData *fd)
{
	if (!vf || vf->type != FILEVIEW_LIST || vf->collection ||
	    !options->file_ops.enable_in_place_rename || !fd) return FALSE;
	if (!gtk_widget_get_mapped(vf->listview)) return FALSE;

	GtkTreeIter iter;
	if (!vflist_find_row(vf, fd, &iter)) return FALSE;

	GtkTreeModel *store = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
	g_autoptr(GtkTreePath) tpath = gtk_tree_model_get_path(store, &iter);
	return tree_edit_by_path(GTK_TREE_VIEW(vf->listview), tpath,
	                         FILE_VIEW_COLUMN_FORMATTED, fd->name,
	                         vflist_row_rename_cb, vf);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void vflist_pop_menu_rename_cb(ViewFile *vf)
{
	g_autoptr(FileDataList) list = vf_pop_menu_file_list(vf);
	if (list && !list->next && vflist_rename_in_place(vf, static_cast<FileData *>(list->data))) return;

	file_util_rename(nullptr, g_steal_pointer(&list), vf->listview);
}

static void vflist_pop_menu_thumbs_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	vflist_color_set(vf, vf->click_fd, FALSE);
	if (vf->layout)
		{
		layout_thumb_set(vf->layout, !VFLIST(vf)->thumbs_enabled);
		}
	else
		{
		vflist_thumb_set(vf, !VFLIST(vf)->thumbs_enabled);
		}
}

void vflist_pop_menu_add_items(ViewFile *vf, GtkWidget *menu)
{
	popover_item_add_check(menu, _("Show _thumbnails"), VFLIST(vf)->thumbs_enabled,
	                    G_CALLBACK(vflist_pop_menu_thumbs_cb), vf);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vflist_star_rating_set(ViewFile *vf, gboolean enable)
{
	GList *columns;
	GList *work;

	columns = gtk_tree_view_get_columns(GTK_TREE_VIEW(vf->listview));

	work = columns;
	while (work)
		{
		auto column = static_cast<GtkTreeViewColumn *>(work->data);
		gint col_idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(column), "column_store_idx"));
		work = work->next;

		if (vflist_is_multiline(vf))
			{
			if (col_idx == FILE_COLUMN_FORMATTED_WITH_STARS)
				{
				gtk_tree_view_column_set_visible(column, enable);
				}
			if (col_idx == FILE_COLUMN_FORMATTED)
				{
				gtk_tree_view_column_set_visible(column, !enable);
				}
			}
		else
			{
			if (col_idx == FILE_COLUMN_STAR_RATING)
				{
				gtk_tree_view_column_set_visible(column, enable);
				}
			}
		}
	g_list_free(columns);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void vflist_pop_menu_show_star_rating_cb(ViewFile *vf)
{
	vflist_populate_view(vf, TRUE);

	vflist_color_set(vf, vf->click_fd, FALSE);
	vflist_star_rating_set(vf, options->show_star_rating);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void vflist_pop_menu_refresh_cb(ViewFile *vf)
{
	vflist_color_set(vf, vf->click_fd, FALSE);
	vflist_refresh(vf);
	gtk_tree_view_columns_autosize(GTK_TREE_VIEW(vf->listview));
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void vflist_popup_destroy_cb(ViewFile *vf)
{
	vflist_color_set(vf, vf->click_fd, FALSE);
}


/*
 *-----------------------------------------------------------------------------
 * callbacks
 *-----------------------------------------------------------------------------
 */

static gboolean vflist_row_rename_cb(TreeEditData *, const gchar *old_name, const gchar *new_name, gpointer data)
{
	if (!new_name || !new_name[0]) return FALSE;

	auto vf = static_cast<ViewFile *>(data);

	if (strchr(new_name, G_DIR_SEPARATOR) != nullptr)
		{
		g_autofree gchar *text = g_strdup_printf(_("Invalid file name:\n%s"), new_name);
		file_util_warning_dialog(_("Error renaming file"), text, GQ_ICON_DIALOG_ERROR, vf->listview);
		}
	else
		{
		g_autofree gchar *old_path = g_build_filename(vf->dir_fd->path, old_name, NULL);
		FileData *fd = file_data_new_group(old_path); /* get the fd from cache */

		g_autofree gchar *new_path = g_build_filename(vf->dir_fd->path, new_name, NULL);
		file_util_rename_simple(fd, new_path, vf->listview);

		file_data_unref(fd);
		}

	return FALSE;
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
gboolean vflist_press_key_cb(ViewFile *vf, GtkWidget *widget, guint keyval, GdkModifierType)
{
	vflist_scroll_cancel(vf);
	if (keyval != GDK_KEY_Menu)
		{
		return FALSE;
		}

	g_autoptr(GtkTreePath) tpath = nullptr;
	gtk_tree_view_get_cursor(GTK_TREE_VIEW(vf->listview), &tpath, nullptr);
	if (tpath)
		{
		GtkTreeModel *store = gtk_tree_view_get_model(GTK_TREE_VIEW(widget));
		GtkTreeIter iter;

		gtk_tree_model_get_iter(store, &iter, tpath);
		gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &vf->click_fd, -1);
		}
	else
		{
		vf->click_fd = nullptr;
		}

	vf->popup = vf_pop_menu(vf);

	return TRUE;
}

void vflist_press_cb(ViewFile *vf, const ViewFileMouseButtonEvent &event)
{
	vflist_scroll_cancel(vf);
	FileData *fd = nullptr;
	GtkTreeViewColumn *column;
	g_autoptr(GtkTreePath) tpath = nullptr;

	vf->clicked_mark = 0;
	VFLIST(vf)->range_selection = FALSE;

	gint bin_x;
	gint bin_y;
	gtk_tree_view_convert_widget_to_bin_window_coords(GTK_TREE_VIEW(event.widget), event.x, event.y, &bin_x, &bin_y);
	if (gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(event.widget), bin_x, bin_y,
	                                  &tpath, &column, nullptr, nullptr))
		{
		gint col_idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(column), "column_store_idx"));

		if (col_idx >= FILE_COLUMN_MARKS && col_idx <= FILE_COLUMN_MARKS_LAST)
			vf->clicked_mark = 1 + (col_idx - FILE_COLUMN_MARKS);

		GtkTreeModel *store = gtk_tree_view_get_model(GTK_TREE_VIEW(event.widget));

		GtkTreeIter iter;
		gtk_tree_model_get_iter(store, &iter, tpath);
		gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &fd, -1);

		if (event.button == GDK_BUTTON_PRIMARY &&
		    col_idx >= FILE_COLUMN_MARKS && col_idx <= FILE_COLUMN_MARKS_LAST)
			{
			/* GtkCellRendererToggle's GTK4 activation region can be much
			 * smaller than the check it draws.  The tree view has already
			 * resolved the row and mark column, so activate that cell directly. */
			GList *renderers = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(column));
			if (renderers)
				{
				g_autofree gchar *path_str = gtk_tree_path_to_string(tpath);
				vflist_listview_mark_toggled_cb(GTK_CELL_RENDERER_TOGGLE(renderers->data), path_str, vf);
				}
			g_list_free(renderers);
			return;
			}
		}

	vf->click_fd = fd;

	if (event.button == GDK_BUTTON_SECONDARY)
		{
		g_autoptr(FileDataList) pane_selection = vf->layout ? layout_image_selection_list(vf->layout) : nullptr;
		if (!pane_selection && fd && !vflist_is_selected(vf, fd))
			{
			GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(event.widget));
			gtk_tree_selection_unselect_all(selection);
			gtk_tree_selection_select_path(selection, tpath);
			gtk_tree_view_set_cursor(GTK_TREE_VIEW(event.widget), tpath, nullptr, FALSE);
			}

		vf->popup = vf_pop_menu(vf, event.widget, event.x, event.y);
		return;
		}

	if (!fd) return;

	if (event.button == GDK_BUTTON_MIDDLE)
		{
		if (!vflist_is_selected(vf, fd))
			{
			vflist_color_set(vf, fd, TRUE);
			}
		return;
		}

	if (event.button == GDK_BUTTON_PRIMARY && event.n_press == 1)
		{
		if (!(event.state & GDK_SHIFT_MASK))
			{
			g_clear_pointer(&VFLIST(vf)->selection_anchor, gtk_tree_row_reference_free);
			VFLIST(vf)->selection_anchor = gtk_tree_row_reference_new(gtk_tree_view_get_model(GTK_TREE_VIEW(event.widget)), tpath);
			}
		else if (event.state & GDK_CONTROL_MASK)
			{
			g_autoptr(GtkTreePath) anchor = VFLIST(vf)->selection_anchor ? gtk_tree_row_reference_get_path(VFLIST(vf)->selection_anchor) : nullptr;
			if (!anchor) gtk_tree_view_get_cursor(GTK_TREE_VIEW(event.widget), &anchor, nullptr);
			if (anchor)
				{
				auto *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(event.widget));
				g_autolist(GtkTreePath) selected = gtk_tree_selection_get_selected_rows(selection, nullptr);
				VFLIST(vf)->syncing_selection = TRUE;
				gtk_tree_view_set_cursor(GTK_TREE_VIEW(event.widget), tpath, nullptr, FALSE);
				for (GList *work = selected; work; work = work->next)
					gtk_tree_selection_select_path(selection, static_cast<GtkTreePath *>(work->data));
				if (gtk_tree_path_compare(anchor, tpath) <= 0) gtk_tree_selection_select_range(selection, anchor, tpath);
				else gtk_tree_selection_select_range(selection, tpath, anchor);
				VFLIST(vf)->syncing_selection = FALSE;
				vflist_selection_sync_cb(selection, vf);
				vflist_select_set(vf, fd);
				gtk_widget_grab_focus(event.widget);
				VFLIST(vf)->range_selection = TRUE;
				return;
				}
			}
		}

	if (event.button == GDK_BUTTON_PRIMARY && event.n_press == 1 &&
	    !(event.state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) &&
	    vflist_is_selected(vf, fd))
		{
		vf->preserve_selection = TRUE;
		gtk_widget_grab_focus(event.widget);
		return;
		}

	if (event.button == GDK_BUTTON_PRIMARY && event.n_press == 2)
		{
		if (vf->click_fd->format_class == FORMAT_CLASS_COLLECTION)
			{
			if (vf->layout) layout_set_path(vf->layout, vf->click_fd->path);
			}
		else
			{
			if (vf->layout) layout_image_full_screen_start(vf->layout);
			}
		}
}

void vflist_release_cb(ViewFile *vf, const ViewFileMouseButtonEvent &event)
{
	GtkTreeIter iter;
	FileData *fd = nullptr;
	vf->preserve_selection = FALSE;

	if (layout_handle_user_defined_mouse_buttons(vf->layout, event.button))
		{
		return;
		}

	if (event.button == GDK_BUTTON_MIDDLE)
		{
		vflist_color_set(vf, vf->click_fd, FALSE);
		}

	if (event.button != GDK_BUTTON_PRIMARY && event.button != GDK_BUTTON_MIDDLE)
		{
		return;
		}

	if (event.button == GDK_BUTTON_PRIMARY && vf->drag_started)
		{
		return;
		}

	gint bin_x;
	gint bin_y;
	gtk_tree_view_convert_widget_to_bin_window_coords(GTK_TREE_VIEW(event.widget), event.x, event.y, &bin_x, &bin_y);
	if (g_autoptr(GtkTreePath) tpath = nullptr;
	    (event.x != 0 || event.y != 0) &&
	    gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(event.widget), bin_x, bin_y,
					  &tpath, nullptr, nullptr, nullptr))
		{
		GtkTreeModel *store;

		store = gtk_tree_view_get_model(GTK_TREE_VIEW(event.widget));
		gtk_tree_model_get_iter(store, &iter, tpath);
		gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &fd, -1);
		}

	if (event.button == GDK_BUTTON_MIDDLE)
		{
		if (fd && vf->click_fd == fd)
			{
			GtkTreeSelection *selection;

			selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(event.widget));
			if (vflist_is_selected(vf, fd))
				{
				gtk_tree_selection_unselect_iter(selection, &iter);
				}
			else
				{
				gtk_tree_selection_select_iter(selection, &iter);
				}
			}
		return;
		}

	if (fd && vf->click_fd == fd &&
	    !(event.state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) &&
	    vflist_is_selected(vf, fd))
		{
		GtkTreeSelection *selection;

		selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(event.widget));
		gtk_tree_selection_unselect_all(selection);
		gtk_tree_selection_select_iter(selection, &iter);
		vflist_move_cursor(vf, &iter);
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static void vflist_select_image(ViewFile *vf, FileData *sel_fd)
{
	FileData *read_ahead_fd = nullptr;
	gint row;
	FileData *cur_fd;

	if (!sel_fd) return;

	cur_fd = layout_image_get_fd(vf->layout);
	if (sel_fd == cur_fd) return; /* no change */

	row = g_list_index(vf->list, sel_fd);
	/** @FIXME sidecar data */

	if (options->image.enable_read_ahead && row >= 0)
		{
		if (row > g_list_index(vf->list, cur_fd) &&
		    static_cast<guint>(row + 1) < vf_count(vf))
			{
			read_ahead_fd = vf_index_get_data(vf, row + 1);
			}
		else if (row > 0)
			{
			read_ahead_fd = vf_index_get_data(vf, row - 1);
			}
		}

	layout_image_set_with_ahead(vf->layout, sel_fd, read_ahead_fd);
}

static gboolean vflist_select_idle_cb(gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	VFLIST(vf)->select_idle_id = 0;
	FileDataRef selected(VFLIST(vf)->select_fd);
	vflist_select_set(vf, nullptr);

	if (vf->layout)
		{
		vf_send_update(vf);

		// Updating status can refresh the model. Only display a surviving selection,
		// keeping our reference separate from any selection queued by that refresh.
		if (selected && vflist_is_selected(vf, selected))
			{
			vflist_select_image(vf, selected);
			}
		}

	return G_SOURCE_REMOVE;
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static gboolean vflist_select_cb(GtkTreeSelection *selection, GtkTreeModel *store, GtkTreePath *tpath, gboolean path_currently_selected, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	GtkTreeIter iter;

	if (vf->preserve_selection && path_currently_selected) return FALSE;

	if (!path_currently_selected && !VFLIST(vf)->select_cursor_locked &&
	    gtk_tree_model_get_iter(store, &iter, tpath))
		{
		FileData *fd = nullptr;
		gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &fd, -1);
		vflist_select_set(vf, fd);

		/* GtkTreeSelection selects a range (e.g. Shift+Up) top to bottom, so the
		 * last selected row is not necessarily the one the cursor moved to.
		 * For user changes the cursor is set before the selection, so keep the
		 * cursor row for the rest of this batch (until "changed").
		 * Programmatic updates do not keep the cursor current, so skip them. */
		GtkTreeView *cursor_view = nullptr;
		if (VFLIST(vf)->syncing_from_details)
			{
			cursor_view = GTK_TREE_VIEW(VFLIST(vf)->details_view);
			}
		else if (!VFLIST(vf)->syncing_selection)
			{
			cursor_view = gtk_tree_selection_get_tree_view(selection);
			}

		if (cursor_view)
			{
			g_autoptr(GtkTreePath) cursor = nullptr;
			gtk_tree_view_get_cursor(cursor_view, &cursor, nullptr);
			VFLIST(vf)->select_cursor_locked = (cursor && gtk_tree_path_compare(cursor, tpath) == 0);
			}
		}

	if (vf->layout &&
	    !VFLIST(vf)->select_idle_id)
		{
		VFLIST(vf)->select_idle_id = g_idle_add(vflist_select_idle_cb, vf);
		}

	return TRUE;
}

template<gboolean expanded>
static void vflist_expand_cb(GtkTreeView *listview, GtkTreeIter *iter, GtkTreePath *path, gpointer data)
{
	GtkTreeModel *store = gtk_tree_view_get_model(listview);

	g_autofree gchar *name = nullptr;
	g_autofree gchar *sidecars = nullptr;
	g_autofree gchar *size = nullptr;
	g_autofree gchar *time = nullptr;
	g_autofree gchar *star_rating = nullptr;
	FileData *fd = nullptr;
	gtk_tree_model_get(store, iter,
	                   FILE_COLUMN_POINTER, &fd,
	                   FILE_COLUMN_NAME, &name,
	                   FILE_COLUMN_SIDECARS, &sidecars,
	                   FILE_COLUMN_SIZE, &size,
	                   FILE_COLUMN_DATE, &time,
	                   FILE_COLUMN_STAR_RATING, &star_rating,
	                   -1);

	auto *vf = static_cast<ViewFile *>(data);
	const gchar *infotext = (vf->collection && options->show_collection_infotext) ? collection_get_info_text(vf->collection, fd) : nullptr;
	g_autofree gchar *formatted = vflist_get_formatted(vf, name, sidecars, size, time, expanded, nullptr, infotext);
	g_autofree gchar *formatted_with_stars = vflist_get_formatted(vf, name, sidecars, size, time, expanded, star_rating, infotext);

	gtk_tree_store_set(GTK_TREE_STORE(store), iter,
	                   FILE_COLUMN_FORMATTED, formatted,
	                   FILE_COLUMN_FORMATTED_WITH_STARS, formatted_with_stars,
	                   FILE_COLUMN_EXPANDED, expanded,
	                   -1);

	if (!VFLIST(vf)->syncing_expansion)
		{
		GtkTreeView *other = listview == GTK_TREE_VIEW(vf->listview) ?
		                     GTK_TREE_VIEW(VFLIST(vf)->details_view) : GTK_TREE_VIEW(vf->listview);
		VFLIST(vf)->syncing_expansion = TRUE;
		if constexpr (expanded)
			{
			gtk_tree_view_expand_row(other, path, FALSE);
			}
		else
			{
			gtk_tree_view_collapse_row(other, path);
			}
		VFLIST(vf)->syncing_expansion = FALSE;
		vf_thumbnail_model_changed(vf);
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *-----------------------------------------------------------------------------
 * misc
 *-----------------------------------------------------------------------------
 */

static gchar *vflist_get_formatted(ViewFile *vf, const gchar *name, const gchar *sidecars, const gchar *size, const gchar *time, gboolean expanded, const gchar *star_rating, const gchar *infotext)
{
	gboolean multiline = vflist_is_multiline(vf);
	GString *text = g_string_new(nullptr);

	g_string_printf(text, "%s %s", name, expanded ? "" : sidecars);

	if (multiline)
		{
		g_string_append_printf(text, "\n%s\n%s", size, time);

		if (star_rating)
			{
			g_string_append_printf(text, "\n%s", star_rating);
			}
		}

	if (infotext && *infotext)
		{
		g_string_append_printf(text, "\n%s", infotext);
		}

	return g_string_free(text, FALSE);
}

static time_t vflist_display_date(const ViewFile *vf, const FileData *fd)
{
	switch (vf->sort.method)
		{
		case SORT_CTIME:
			return fd->cdate;
		case SORT_EXIFTIME:
			return fd->exifdate;
		case SORT_EXIFTIMEDIGITIZED:
			return fd->exifdate_digitized;
		case SORT_MEDIA_TIME:
			return fd->media_date;
		default:
			return fd->date;
		}
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vflist_setup_iter(ViewFile *vf, GtkTreeStore *store, GtkTreeIter *iter, FileData *fd)
{
	const time_t date = vflist_display_date(vf, fd);
	const gchar *time = date ? text_from_time(date) : "";
	const gchar *link = islink(fd->path) ? GQ_LINK_STR : "";
	const gchar *disabled_grouping;
	gboolean expanded = FALSE;
	g_autofree gchar *star_rating = nullptr;

	if (options->show_star_rating && fd->rating != STAR_RATING_NOT_READ)
		{
 		star_rating = convert_rating_to_stars(fd->rating);
		}

	if (fd->sidecar_files) /* expanded has no effect on files without sidecars */
		{
		gtk_tree_model_get(GTK_TREE_MODEL(store), iter, FILE_COLUMN_EXPANDED, &expanded, -1);
		}

	g_autofree gchar *sidecars = file_data_sc_list_to_string(fd);

	disabled_grouping = fd->disable_grouping ? _(" [NO GROUPING]") : "";
	g_autofree gchar *name = g_strdup_printf("%s%s%s", link, fd->name, disabled_grouping);
	g_autofree gchar *size = text_from_size(fd->size);
	const gchar *infotext = (vf->collection && options->show_collection_infotext) ? collection_get_info_text(vf->collection, fd) : nullptr;

	g_autofree gchar *formatted = vflist_get_formatted(vf, name, sidecars, size, time, expanded, nullptr, infotext);
	g_autofree gchar *formatted_with_stars = vflist_get_formatted(vf, name, sidecars, size, time, expanded, star_rating, infotext);
	g_autoptr(GdkPixbuf) thumb = VFLIST(vf)->thumbs_enabled ? vflist_scale_thumb(fd->thumb_pixbuf) : nullptr;

	gtk_tree_store_set(store, iter, FILE_COLUMN_POINTER, fd,
					FILE_COLUMN_VERSION, fd->version,
					FILE_COLUMN_THUMB, thumb,
					FILE_COLUMN_FORMATTED, formatted,
					FILE_COLUMN_FORMATTED_WITH_STARS, formatted_with_stars,
					FILE_COLUMN_SIDECARS, sidecars,
					FILE_COLUMN_NAME, name,
					FILE_COLUMN_STAR_RATING, star_rating,
					FILE_COLUMN_SIZE, size,
					FILE_COLUMN_DATE, time,
#define STORE_SET_IS_SLOW 1
#if STORE_SET_IS_SLOW
/* this is 3x faster on a directory with 20000 files */
					FILE_COLUMN_MARKS + 0, vf_mark_get_for_display(vf, fd, 0),
					FILE_COLUMN_MARKS + 1, vf_mark_get_for_display(vf, fd, 1),
					FILE_COLUMN_MARKS + 2, vf_mark_get_for_display(vf, fd, 2),
					FILE_COLUMN_MARKS + 3, vf_mark_get_for_display(vf, fd, 3),
					FILE_COLUMN_MARKS + 4, vf_mark_get_for_display(vf, fd, 4),
					FILE_COLUMN_MARKS + 5, vf_mark_get_for_display(vf, fd, 5),
					FILE_COLUMN_MARKS + 6, vf_mark_get_for_display(vf, fd, 6),
					FILE_COLUMN_MARKS + 7, vf_mark_get_for_display(vf, fd, 7),
					FILE_COLUMN_MARKS + 8, vf_mark_get_for_display(vf, fd, 8),
					FILE_COLUMN_MARKS + 9, vf_mark_get_for_display(vf, fd, 9),
#if FILEDATA_MARKS_SIZE != 10
#error this needs to be updated
#endif
#endif
					FILE_COLUMN_COLOR, FALSE, -1);

#if !STORE_SET_IS_SLOW
	{
	gint i;
	for (i = 0; i < FILEDATA_MARKS_SIZE; i++)
		gtk_tree_store_set(store, iter, FILE_COLUMN_MARKS + i, vf_mark_get_for_display(vf, fd, i), -1);
	}
#endif
}

static void vflist_setup_iter_recursive(ViewFile *vf, GtkTreeStore *store, GtkTreeIter *parent_iter, GList *list, GList *selected, gboolean force)
{
	const FileListSelectionUpdate selection_update(vf);
	/* Collection membership is displayed as a flat list of explicit files. */
	if (vf->collection && parent_iter)
		{
		GtkTreeIter child;
		while (gtk_tree_model_iter_children(GTK_TREE_MODEL(store), &child, parent_iter))
			{
			FileData *fd;
			gtk_tree_model_get(GTK_TREE_MODEL(store), &child, FILE_COLUMN_POINTER, &fd, -1);
			file_data_unref(fd);
			gtk_tree_store_remove(store, &child);
			}
		return;
		}
	GList *work;
	GtkTreeIter iter;
	gboolean valid;
	gint num_ordered = 0;
	gint num_prepended = 0;

	valid = gtk_tree_model_iter_children(GTK_TREE_MODEL(store), &iter, parent_iter);

	work = list;
	while (work)
		{
		gint match;
		auto fd = static_cast<FileData *>(work->data);
		gboolean done = FALSE;

		while (!done)
			{
			FileData *old_fd = nullptr;
			gint old_version = 0;

			if (valid)
				{
				gtk_tree_model_get(GTK_TREE_MODEL(store), &iter,
						   FILE_COLUMN_POINTER, &old_fd,
						   FILE_COLUMN_VERSION, &old_version,
						   -1);

				if (fd == old_fd)
					{
					match = 0;
					}
				else
					{
					if (parent_iter)
						match = filelist_sort_compare_filedata_full(fd, old_fd, SORT_NAME, TRUE); /* always sort sidecars by name */
					else
						match = vf_filelist_compare(vf, fd, old_fd);

					if (match == 0) g_warning("multiple fd for the same path");
					}

				}
			else
				{
				match = -1;
				}

			if (match < 0)
				{
				GtkTreeIter new_iter;

				if (valid)
					{
					num_ordered++;
					gtk_tree_store_insert_before(store, &new_iter, parent_iter, &iter);
					}
				else
					{
					/*
					    here should be used gtk_tree_store_append, but this function seems to be O(n)
					    and it seems to be much faster to add new entries to the beginning and reorder later
					*/
					num_prepended++;
					gtk_tree_store_prepend(store, &new_iter, parent_iter);
					}

				vflist_setup_iter(vf, store, &new_iter, file_data_ref(fd));
				vflist_setup_iter_recursive(vf, store, &new_iter, fd->sidecar_files, selected, force);

				if (g_list_find(selected, fd))
					{
					/* renamed files - the same fd appears at different position - select it again*/
					GtkTreeSelection *selection;
					selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
					gtk_tree_selection_select_iter(selection, &new_iter);
					}

				done = TRUE;
				}
			else if (match > 0)
				{
				file_data_unref(old_fd);
				valid = gtk_tree_store_remove(store, &iter);
				}
			else
				{
				num_ordered++;
				if (fd->version != old_version || force)
					{
					vflist_setup_iter(vf, store, &iter, fd);
					vflist_setup_iter_recursive(vf, store, &iter, fd->sidecar_files, selected, force);
					}

				if (valid) valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(store), &iter);

				done = TRUE;
				}
			}
		work = work->next;
		}

	while (valid)
		{
		FileData *old_fd;
		gtk_tree_model_get(GTK_TREE_MODEL(store), &iter, FILE_COLUMN_POINTER, &old_fd, -1);
		file_data_unref(old_fd);

		valid = gtk_tree_store_remove(store, &iter);
		}

	/* move the prepended entries to the correct position */
	if (num_prepended)
		{
		gint num_total = num_prepended + num_ordered;
		std::vector<gint> new_order;
		new_order.reserve(num_total);

		for (gint i = 0; i < num_ordered; i++)
			{
			new_order.push_back(num_prepended + i);
			}
		for (gint i = num_ordered; i < num_total; i++)
			{
			new_order.push_back(num_total - 1 - i);
			}
		gtk_tree_store_reorder(store, parent_iter, new_order.data());
		}
}

void vflist_sort_set(ViewFile *vf, FileData::FileList::SortSettings settings)
{
	gint i;
	GHashTable *fd_idx_hash;
	GtkTreeStore *store;
	GList *work;

	if (vf->sort == settings) return;
	if (!vf->list)
		{
		vf->sort = settings;
		return;
		}

	fd_idx_hash = g_hash_table_new(nullptr, nullptr);
	work = vf->list;
	i = 0;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		g_hash_table_insert(fd_idx_hash, fd, GINT_TO_POINTER(i));
		i++;
		work = work->next;
		}

	vf->sort = settings;
	vf->list = vf_filelist_sort(vf, vf->list);

	std::vector<gint> new_order;
	new_order.reserve(i);

	work = vf->list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		new_order.push_back(GPOINTER_TO_INT(g_hash_table_lookup(fd_idx_hash, fd)));
		work = work->next;
		}

	store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview)));
	gtk_tree_store_reorder(store, nullptr, new_order.data());

	g_hash_table_destroy(fd_idx_hash);

	/* Sorting also changes the date shown in existing rows, including sidecars. */
	gtk_tree_model_foreach(GTK_TREE_MODEL(store), [](GtkTreeModel *model, GtkTreePath *, GtkTreeIter *iter, gpointer data)
		{
		auto *vf = static_cast<ViewFile *>(data);
		FileData *fd;
		gtk_tree_model_get(model, iter, FILE_COLUMN_POINTER, &fd, -1);
		vflist_setup_iter(vf, GTK_TREE_STORE(model), iter, fd);
		return FALSE;
		}, vf);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *-----------------------------------------------------------------------------
 * thumb updates
 *-----------------------------------------------------------------------------
 */


void vflist_thumb_progress_count(const GList *list, gint &count, gint &done)
{
	for (const GList *work = list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);

		if (fd->thumb_pixbuf) done++;

		if (fd->sidecar_files)
			{
			vflist_thumb_progress_count(fd->sidecar_files, count, done);
			}
		count++;
		}
}

void vflist_read_metadata_progress_count(const GList *list, gint &count, gint &done)
{
	for (const GList *work = list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);

		if (fd->metadata_in_idle_loaded) done++;

		if (fd->sidecar_files)
			{
			vflist_read_metadata_progress_count(fd->sidecar_files, count, done);
			}
		count++;
		}
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void vflist_set_marks_fd(ViewFile *vf, FileData *fd)
{
	GtkTreeIter iter;
	if (!vflist_find_row(vf, fd, &iter)) return;
	auto *store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview)));
	for (gint mark = 0; mark < FILEDATA_MARKS_SIZE; mark++)
		{
		gtk_tree_store_set(store, &iter, FILE_COLUMN_MARKS + mark, vf_mark_get_for_display(vf, fd, mark), -1);
		}
}

void vflist_set_thumb_fd(ViewFile *vf, FileData *fd)
{
	GtkTreeStore *store;
	GtkTreeIter iter;

	if (!fd || !vflist_find_row(vf, fd, &iter)) return;

	store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview)));
	g_autoptr(GdkPixbuf) thumb = vflist_scale_thumb(fd->thumb_pixbuf);
	gtk_tree_store_set(store, &iter, FILE_COLUMN_THUMB, thumb, -1);
}

static std::vector<FileData *> vflist_thumb_walk(ViewFile *vf, GtkTreePath *start, GtkTreePath *end)
{
	std::vector<FileData *> files;
	auto *tree = GTK_TREE_VIEW(vf->listview);
	auto *model = gtk_tree_view_get_model(tree);
	g_autoptr(GtkTreePath) path = start ? gtk_tree_path_copy(start) : gtk_tree_path_new_first();
	GtkTreeIter iter;
	while ((!end || gtk_tree_path_compare(path, end) <= 0) && gtk_tree_model_get_iter(model, &iter, path))
		{
		FileData *fd = nullptr;
		gtk_tree_model_get(model, &iter, FILE_COLUMN_POINTER, &fd, -1);
		if (fd) files.push_back(fd);
		if (gtk_tree_model_iter_has_child(model, &iter) && gtk_tree_view_row_expanded(tree, path))
			gtk_tree_path_down(path);
		else
			{
			gtk_tree_path_next(path);
			while (!gtk_tree_model_get_iter(model, &iter, path) && gtk_tree_path_get_depth(path) > 1)
				{
				gtk_tree_path_up(path);
				gtk_tree_path_next(path);
				}
			}
		}
	return files;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

std::vector<FileData *> vflist_thumb_rows(ViewFile *vf)
{
	return vflist_thumb_walk(vf, nullptr, nullptr);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
std::vector<FileData *> vflist_thumb_visible(ViewFile *vf)
{
	std::vector<FileData *> files;
	for (auto *tree : {vf->listview, VFLIST(vf)->details_view})
		{
		if (!gtk_widget_get_mapped(tree)) continue;
		g_autoptr(GtkTreePath) first = nullptr;
		g_autoptr(GtkTreePath) last = nullptr;
		if (!gtk_tree_view_get_visible_range(GTK_TREE_VIEW(tree), &first, &last)) continue;
		for (auto *fd : vflist_thumb_walk(vf, first, last))
			{
			if (std::find(files.begin(), files.end(), fd) == files.end()) files.push_back(fd);
			}
		}
	return files;
}

void vflist_set_star_fd(ViewFile *vf, FileData *fd)
{
	GtkTreeStore *store;
	GtkTreeIter iter;
	gboolean expanded;

	if (!fd || !vflist_find_row(vf, fd, &iter)) return;

	g_autofree gchar *star_rating = metadata_read_rating_stars(fd);

	store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview)));
	gtk_tree_store_set(store, &iter, FILE_COLUMN_STAR_RATING, star_rating, -1);

	g_autofree gchar *name = nullptr;
	g_autofree gchar *sidecars = nullptr;
	g_autofree gchar *size = nullptr;
	g_autofree gchar *time = nullptr;
	gtk_tree_model_get(GTK_TREE_MODEL(store), &iter,
					FILE_COLUMN_NAME, &name,
					FILE_COLUMN_SIDECARS, &sidecars,
					FILE_COLUMN_SIZE, &size,
					FILE_COLUMN_DATE, &time,
					FILE_COLUMN_EXPANDED, &expanded,
					-1);

	const gchar *infotext = (vf->collection && options->show_collection_infotext) ? collection_get_info_text(vf->collection, fd) : nullptr;
	g_autofree gchar *formatted_with_stars = vflist_get_formatted(vf, name, sidecars, size, time, expanded, star_rating, infotext);

	gtk_tree_store_set(store, &iter, FILE_COLUMN_FORMATTED_WITH_STARS, formatted_with_stars,
					FILE_COLUMN_EXPANDED, expanded,
					-1);
}

FileData *vflist_star_next_fd(ViewFile *vf)
{
	/* first check the visible files */

	if (g_autoptr(GtkTreePath) tpath = nullptr;
	    gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(vf->listview), 0, 0, &tpath, nullptr, nullptr, nullptr))
		{
		GtkTreeModel *store;
		GtkTreeIter iter;
		gboolean valid = TRUE;

		store = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
		gtk_tree_model_get_iter(store, &iter, tpath);

		while (valid && tree_view_row_is_visible(GTK_TREE_VIEW(vf->listview), &iter, FALSE))
			{
			FileData *fd = nullptr;
			gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &fd, -1);

			if (fd && fd->rating == STAR_RATING_NOT_READ)
				{
				return fd;
				}

			valid = gtk_tree_model_iter_next(store, &iter);
			}
		}

	/* then find first undone */

	for (GList *work = vf->list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);

		if (fd && fd->rating == STAR_RATING_NOT_READ)
			{
			return fd;
			}
		}

	return nullptr;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *-----------------------------------------------------------------------------
 * row stuff
 *-----------------------------------------------------------------------------
 */

gint vflist_index_by_fd(const ViewFile *vf, const FileData *fd)
{
	gint p = 0;

	for (const GList *work = vf->list; work; work = work->next)
		{
		auto list_fd = static_cast<FileData *>(work->data);
		if (list_fd == fd) return p;

		/** @FIXME return the same index also for sidecars
		   it is sufficient for next/prev navigation but it should be rewritten
		   without using indexes at all
		*/
		if (g_list_find(list_fd->sidecar_files, fd)) return p;

		p++;
		}

	return -1;
}

/*
 *-----------------------------------------------------------------------------
 * selections
 *-----------------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
bool vflist_is_selected(const ViewFile *vf, const FileData *fd)
{
	GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	GtkTreeModel *store;
	g_autolist(GtkTreePath) slist = gtk_tree_selection_get_selected_rows(selection, &store);

	for (GList *work = slist; work; work = work->next)
		{
		auto tpath = static_cast<GtkTreePath *>(work->data);
		FileData *fd_n;
		GtkTreeIter iter;

		gtk_tree_model_get_iter(store, &iter, tpath);
		gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &fd_n, -1);

		if (fd_n == fd) return true;
		}

	return false;
}

guint vflist_selection_count(ViewFile *vf, gint64 *bytes)
{
	GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));

	if (bytes)
		{
		gint64 b = 0;

		GtkTreeModel *store;
		g_autolist(GtkTreePath) slist = gtk_tree_selection_get_selected_rows(selection, &store);

		for (GList *work = slist; work; work = work->next)
			{
			auto tpath = static_cast<GtkTreePath *>(work->data);
			GtkTreeIter iter;
			gtk_tree_model_get_iter(store, &iter, tpath);

			FileData *fd;
			gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &fd, -1);
			b += fd->size;
			}

		*bytes = b;
		}

	return gtk_tree_selection_count_selected_rows(selection);
}

GList *vflist_selection_get_list(ViewFile *vf)
{
	GList *list = nullptr;

	GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	GtkTreeModel *store;
	g_autolist(GtkTreePath) slist = gtk_tree_selection_get_selected_rows(selection, &store);

	for (GList *work = g_list_last(slist); work; work = work->prev)
		{
		auto tpath = static_cast<GtkTreePath *>(work->data);
		FileData *fd;
		GtkTreeIter iter;

		gtk_tree_model_get_iter(store, &iter, tpath);
		gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &fd, -1);

		if (!fd->parent && !gtk_tree_view_row_expanded(GTK_TREE_VIEW(vf->listview), tpath))
			{
			/* unexpanded - add whole group */
			list = g_list_concat(filelist_copy(fd->sidecar_files), list);
			}

		list = g_list_prepend(list, file_data_ref(fd));
		}

	return list;
}

std::vector<int> vflist_selection_get_list_by_index(const ViewFile *vf)
{
	std::vector<int> list;

	GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	GtkTreeModel *store;
	g_autolist(GtkTreePath) slist = gtk_tree_selection_get_selected_rows(selection, &store);

	if (!slist) return list;
	std::unordered_map<FileData *, gint> indices;
	indices.reserve(g_list_length(vf->list));
	gint index = 0;
	for (GList *work = vf->list; work; work = work->next)
		{
		indices.emplace(static_cast<FileData *>(work->data), index++);
		}
	list.reserve(g_list_length(slist));

	struct SelectedIndices
	{
		const std::unordered_map<FileData *, gint> &indices;
		GList *paths;
		std::vector<int> &result;
	};
	SelectedIndices context{indices, slist, list};
	// Walk the model once: looking up every selected path separately also walks
	// GtkTreeStore's siblings repeatedly when many rows are selected.
	gtk_tree_model_foreach(store, [](GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter, gpointer data) -> gboolean
		{
		auto *selected = static_cast<SelectedIndices *>(data);
		if (gtk_tree_path_compare(path, static_cast<GtkTreePath *>(selected->paths->data)) != 0) return FALSE;
		FileData *fd;
		gtk_tree_model_get(model, iter, FILE_COLUMN_POINTER, &fd, -1);
		const auto position = selected->indices.find(fd);
		selected->result.push_back(position == selected->indices.end() ? -1 : position->second);
		selected->paths = selected->paths->next;
		return selected->paths == nullptr;
		}, &context);

	return list;
}

void vflist_selection_foreach(ViewFile *vf, const ViewFile::SelectionCallback &func)
{
	GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	GtkTreeModel *store;
	g_autolist(GtkTreePath) slist = gtk_tree_selection_get_selected_rows(selection, &store);

	for (GList *work = slist; work; work = work->next)
		{
		auto *tpath = static_cast<GtkTreePath *>(work->data);

		GtkTreeIter iter;
		gtk_tree_model_get_iter(store, &iter, tpath);

		FileData *fd_n;
		gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &fd_n, -1);

		func(fd_n);
		}
}

void vflist_select_all(ViewFile *vf)
{
	GtkTreeSelection *selection;

	selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	gtk_tree_selection_select_all(selection);

	vflist_select_set(vf, nullptr);
}

void vflist_select_none(ViewFile *vf)
{
	GtkTreeSelection *selection;

	selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	gtk_tree_selection_unselect_all(selection);
	vflist_select_set(vf, nullptr);
}

static gboolean tree_model_iter_prev(GtkTreeModel *store, GtkTreeIter *iter)
{
	g_autoptr(GtkTreePath) tpath = gtk_tree_model_get_path(store, iter);

	gboolean result = gtk_tree_path_prev(tpath);
	if (result)
		gtk_tree_model_get_iter(store, iter, tpath);

	return result;
}

static gboolean tree_model_get_iter_last(GtkTreeModel *store, GtkTreeIter *iter)
{
	if (!gtk_tree_model_get_iter_first(store, iter))
		return FALSE;

	while (TRUE)
		{
		GtkTreeIter next = *iter;

		if (gtk_tree_model_iter_next(store, &next))
			*iter = next;
		else
			break;
		}

	return TRUE;
}

void vflist_select_invert(ViewFile *vf)
{
	const FileListSelectionUpdate selection_update(vf);
	GtkTreeIter iter;
	GtkTreeSelection *selection;
	GtkTreeModel *store;
	gboolean valid;

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
	selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));

	/* Backward iteration prevents scrolling to the end of the list,
	 * it scrolls to the first selected row instead. */
	valid = tree_model_get_iter_last(store, &iter);

	while (valid)
		{
		gboolean selected = gtk_tree_selection_iter_is_selected(selection, &iter);

		if (selected)
			gtk_tree_selection_unselect_iter(selection, &iter);
		else
			gtk_tree_selection_select_iter(selection, &iter);

		valid = tree_model_iter_prev(store, &iter);
		}
}

struct ViewFileListScrollAnchor
{
	ViewFile *vf;
	std::vector<FileDataRef> owners;
	std::vector<std::pair<FileData *, gint>> rows;
	guint frames = 0;
};

static void vflist_scroll_cancel(ViewFile *vf)
{
	if (!VFLIST(vf)->scroll_tick_id) return;
	gtk_widget_remove_tick_callback(vf->listview, VFLIST(vf)->scroll_tick_id);
	VFLIST(vf)->scroll_tick_id = 0;
}

static std::unique_ptr<ViewFileListScrollAnchor> vflist_scroll_capture(ViewFile *vf)
{
	if (!gtk_widget_get_mapped(vf->listview)) return nullptr;
	auto *view = GTK_TREE_VIEW(vf->listview);
	g_autoptr(GtkTreePath) first = nullptr;
	g_autoptr(GtkTreePath) last = nullptr;
	if (!gtk_tree_view_get_visible_range(view, &first, &last)) return nullptr;
	auto anchor = std::make_unique<ViewFileListScrollAnchor>();
	anchor->vf = vf;
	auto *model = gtk_tree_view_get_model(view);
	while (gtk_tree_path_compare(first, last) <= 0)
		{
		GtkTreeIter iter;
		if (!gtk_tree_model_get_iter(model, &iter, first)) break;
		FileData *fd = nullptr;
		gtk_tree_model_get(model, &iter, FILE_COLUMN_POINTER, &fd, -1);
		GdkRectangle bounds;
		gtk_tree_view_get_background_area(view, first, nullptr, &bounds);
		if (fd)
			{
			anchor->owners.emplace_back(fd);
			anchor->rows.emplace_back(fd, bounds.y);
			}
		if (gtk_tree_view_row_expanded(view, first))
			{
			gtk_tree_path_down(first);
			continue;
			}
		while (!gtk_tree_model_iter_next(model, &iter))
			{
			if (!gtk_tree_path_up(first) || gtk_tree_path_get_depth(first) == 0 ||
			    !gtk_tree_model_get_iter(model, &iter, first)) return anchor;
			}
		gtk_tree_path_next(first);
		}
	return anchor;
}

static gboolean vflist_scroll_restore(GtkWidget *, GdkFrameClock *, gpointer data)
{
	auto *anchor = static_cast<ViewFileListScrollAnchor *>(data);
	auto *vf = anchor->vf;
	// GTK applies cursor scrolling while validating the changed model.
	if (anchor->frames++ == 0) return G_SOURCE_CONTINUE;
	for (const auto &row : anchor->rows)
		{
		GtkTreeIter iter;
		if (!vflist_find_row(vf, row.first, &iter)) continue;
		auto *view = GTK_TREE_VIEW(vf->listview);
		g_autoptr(GtkTreePath) path = gtk_tree_model_get_path(gtk_tree_view_get_model(view), &iter);
		GdkRectangle bounds;
		gtk_tree_view_get_background_area(view, path, nullptr, &bounds);
		auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(VFLIST(vf)->name_scrolled));
		gtk_adjustment_set_value(adjustment, gtk_adjustment_get_value(adjustment) + bounds.y - row.second);
		break;
		}
	// Cursor validation and thumbnail allocation can span several frames.
	if (anchor->frames < 6) return G_SOURCE_CONTINUE;
	VFLIST(vf)->scroll_tick_id = 0;
	return G_SOURCE_REMOVE;
}

static gboolean vflist_startup_scroll_cb(GtkWidget *widget, GdkFrameClock *, gpointer data)
{
	if (gtk_widget_get_height(widget) == 0) return G_SOURCE_CONTINUE;

	auto *row = static_cast<GtkTreeRowReference *>(data);
	g_autoptr(GtkTreePath) path = gtk_tree_row_reference_get_path(row);
	g_autoptr(GtkTreePath) cursor = nullptr;
	gtk_tree_view_get_cursor(GTK_TREE_VIEW(widget), &cursor, nullptr);
	if (path && cursor && gtk_tree_path_compare(path, cursor) == 0)
		{
		gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(widget), path, nullptr, TRUE, 0.5, 0.0);
		}
	return G_SOURCE_REMOVE;
}

void vflist_scroll_to_file(ViewFile *vf, FileData *fd)
{
	vflist_scroll_cancel(vf);
	GtkTreeIter iter;
	if (!vflist_find_row(vf, fd, &iter)) return;

	auto *view = GTK_TREE_VIEW(vf->listview);
	g_autoptr(GtkTreePath) path = gtk_tree_model_get_path(gtk_tree_view_get_model(view), &iter);
	g_autoptr(GtkTreePath) parent = gtk_tree_path_copy(path);
	if (gtk_tree_path_up(parent)) gtk_tree_view_expand_to_path(view, parent);
	// The visible range can be stale until GTK validates a refreshed model.
	// Always replace any pending scroll with this navigation request. Avoid
	// recentering rows that are already visible once validation completes.
	gtk_tree_view_scroll_to_cell(view, path, nullptr,
	                             !tree_view_row_is_visible(view, &iter, TRUE), 0.5, 0.0);
}

void vflist_select_by_fd(ViewFile *vf, FileData *fd)
{
	GtkTreeIter iter;

	if (!vflist_find_row(vf, fd, &iter)) return;

	if (!gtk_widget_get_mapped(vf->listview))
		{
		// Scroll after both panes have allocated their shared adjustment. GTK can keep
		// an earlier request pending until a row changes, and would scroll back then.
		auto *model = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
		g_autoptr(GtkTreePath) path = gtk_tree_model_get_path(model, &iter);
		gtk_widget_add_tick_callback(vf->listview, vflist_startup_scroll_cb,
		                             gtk_tree_row_reference_new(model, path),
		                             reinterpret_cast<GDestroyNotify>(gtk_tree_row_reference_free));
		}
	else
		{
		tree_view_row_make_visible(GTK_TREE_VIEW(vf->listview), &iter, TRUE);
		}

	if (vflist_is_selected(vf, fd)) return;

	vflist_scroll_cancel(vf);
	const FileListSelectionUpdate selection_update(vf);
	GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	gtk_tree_selection_unselect_all(selection);
	gtk_tree_selection_select_iter(selection, &iter);
	vflist_move_cursor(vf, &iter);

	GtkTreeModel *store = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
	g_autoptr(GtkTreePath) tpath = gtk_tree_model_get_path(store, &iter);
	gtk_tree_view_set_cursor(GTK_TREE_VIEW(vf->listview), tpath, nullptr, FALSE);
}

void vflist_select_list(ViewFile *vf, const FileDataList *list)
{
	const FileListSelectionUpdate selection_update(vf);
	GtkTreeIter iter;

	for (const GList *work = list; work; work = work->next)
		{
		const auto *fd = static_cast<const FileData *>(work->data);

		if (!vflist_find_row(vf, fd, &iter)) return;

		if (!vflist_is_selected(vf, fd))
			{
			GtkTreeSelection *selection;

			selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
			gtk_tree_selection_select_iter(selection, &iter);
			}
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static void vflist_select_closest(ViewFile *vf, FileData *sel_fd)
{
	GList *work;
	FileData *fd = nullptr;

	if (sel_fd->parent) sel_fd = sel_fd->parent;
	work = vf->list;

	while (work)
		{
		gint match;
		fd = static_cast<FileData *>(work->data);
		work = work->next;

		match = vf_filelist_compare(vf, fd, sel_fd);

		if (match >= 0) break;
		}

	if (fd) vflist_select_by_fd(vf, fd);

}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void vflist_mark_to_selection(ViewFile *vf, gint mark, MarkToSelectionMode mode)
{
	const FileListSelectionUpdate selection_update(vf);
	GtkTreeModel *store;
	GtkTreeIter iter;
	GtkTreeSelection *selection;
	gboolean valid;

	g_assert(mark >= 1 && mark <= FILEDATA_MARKS_SIZE);

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
	selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));

	valid = gtk_tree_model_get_iter_first(store, &iter);
	while (valid)
		{
		FileData *fd;
		gboolean selected;
		gtk_tree_model_get(GTK_TREE_MODEL(store), &iter, FILE_COLUMN_POINTER, &fd, -1);

		selected = file_data_mark_to_selection(fd, mark, mode, gtk_tree_selection_iter_is_selected(selection, &iter));

		if (selected)
			gtk_tree_selection_select_iter(selection, &iter);
		else
			gtk_tree_selection_unselect_iter(selection, &iter);

		valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(store), &iter);
		}
}

void vflist_selection_to_mark(ViewFile *vf, gint mark, SelectionToMarkMode mode)
{
	g_assert(mark >= 1 && mark <= FILEDATA_MARKS_SIZE);

	GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	GtkTreeModel *store;
	g_autolist(GtkTreePath) slist = gtk_tree_selection_get_selected_rows(selection, &store);

	for (GList *work = slist; work; work = work->next)
		{
		auto tpath = static_cast<GtkTreePath *>(work->data);
		FileData *fd;
		GtkTreeIter iter;

		gtk_tree_model_get_iter(store, &iter, tpath);
		gtk_tree_model_get(store, &iter, FILE_COLUMN_POINTER, &fd, -1);

		/* the change has a very limited range and the standard notification would trigger
		   complete re-read of the directory - try to do only minimal update instead */
		file_data_unregister_notify_func(vf_notify_cb, vf); /* we don't need the notification */

		file_data_selection_to_mark(fd, mark, mode);

		if (!file_data_filter_marks(fd, vf_marks_get_filter(vf))) /* file no longer matches the filter -> remove it */
			{
			vf_refresh_idle(vf);
			}
		else
			{
			/* mark functions can have various side effects - update all columns to be sure */
			vflist_setup_iter(vf, GTK_TREE_STORE(store), &iter, fd);
			/* mark functions can change sidecars too */
			vflist_setup_iter_recursive(vf, GTK_TREE_STORE(store), &iter, fd->sidecar_files, nullptr, FALSE);
			}

		file_data_register_notify_func(vf_notify_cb, vf, NOTIFY_PRIORITY_MEDIUM);
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *-----------------------------------------------------------------------------
 * core (population)
 *-----------------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vflist_listview_set_columns(ViewFile *vf)
{
	GtkTreeViewColumn *column;
	const gboolean split_details = !VFLIST(vf)->thumbs_enabled;

	gtk_widget_set_visible(VFLIST(vf)->details_scrolled, split_details);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(VFLIST(vf)->name_scrolled),
	                               GTK_POLICY_AUTOMATIC,
	                               split_details ? GTK_POLICY_EXTERNAL : GTK_POLICY_AUTOMATIC);
	gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(vf->listview), FALSE);
	gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(VFLIST(vf)->details_view), FALSE);

	column = gtk_tree_view_get_column(GTK_TREE_VIEW(vf->listview), FILE_VIEW_COLUMN_THUMB);
	if (!column) return;

	gtk_tree_view_column_set_fixed_width(column, options->thumbnails.size.width + 4);

	g_autoptr(GList) list = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(column));
	if (!list) return;

	g_object_set(list->data,
	             "fixed_width", options->thumbnails.size.width,
	             "fixed_height", options->thumbnails.size.height,
	             NULL);

	gtk_tree_view_column_set_visible(column, VFLIST(vf)->thumbs_enabled);
	gtk_tree_view_set_expander_column(GTK_TREE_VIEW(vf->listview),
	                                 gtk_tree_view_get_column(GTK_TREE_VIEW(vf->listview), FILE_VIEW_COLUMN_EXPANDER));

	column = gtk_tree_view_get_column(GTK_TREE_VIEW(vf->listview), FILE_VIEW_COLUMN_FORMATTED);
	if (!column) return;
	gtk_tree_view_column_set_visible(column, !options->show_star_rating);

	column = gtk_tree_view_get_column(GTK_TREE_VIEW(vf->listview), FILE_VIEW_COLUMN_FORMATTED_WITH_STARS);
	if (!column) return;
	gtk_tree_view_column_set_visible(column, options->show_star_rating);

	const gboolean multiline = vflist_is_multiline(vf);

	column = gtk_tree_view_get_column(GTK_TREE_VIEW(vf->listview), FILE_VIEW_COLUMN_STAR_RATING);
	if (!column) return;
	gtk_tree_view_column_set_visible(column, !multiline && options->show_star_rating);

	column = gtk_tree_view_get_column(GTK_TREE_VIEW(vf->listview), FILE_VIEW_COLUMN_SIZE);
	if (!column) return;
	gtk_tree_view_column_set_visible(column, !multiline && !split_details);

	column = gtk_tree_view_get_column(GTK_TREE_VIEW(vf->listview), FILE_VIEW_COLUMN_DATE);
	if (!column) return;
	gtk_tree_view_column_set_visible(column, !multiline && !split_details);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static gboolean vflist_is_multiline(ViewFile *vf)
{
	return (VFLIST(vf)->thumbs_enabled && options->thumbnails.size.height >= 48);
}


// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vflist_populate_view(ViewFile *vf, gboolean force)
{
	// Removing selected rows emits a change for each row. Synchronize only once,
	// after deletions, insertions, and fallback selection have all completed.
	const FileListSelectionUpdate selection_update(vf);
	GtkTreeStore *store;
	GList *selected;
	const gboolean thumb_size_changed = vflist_thumb_size_changed(vf);

	store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview)));

	vf_thumb_stop(vf);
	vf_star_stop(vf);
	vflist_listview_set_columns(vf);

	if (!vf->list)
		{
		vflist_store_clear(vf, FALSE);
		vf_send_update(vf);
		vf_thumb_update(vf);
		return;
		}

	selected = vflist_selection_get_list(vf);

	vflist_setup_iter_recursive(vf, store, nullptr, vf->list, selected, force || thumb_size_changed);

	if (selected && vflist_selection_count(vf) == 0)
		{
		/* all selected files disappeared */
		vflist_select_closest(vf, static_cast<FileData *>(selected->data));
		}

	file_data_list_free(selected);

	vf_send_update(vf);
	vf_thumb_update(vf);
	vf_star_update(vf);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

gboolean vflist_refresh(ViewFile *vf)
{
	// Coalesce refreshes arriving before GTK finishes allocating the model.
	auto scroll_anchor = VFLIST(vf)->scroll_tick_id ? nullptr : vflist_scroll_capture(vf);
#ifdef DEBUG
	const gint64 refresh_start = g_get_monotonic_time();
#endif
	GList *old_list;
	gboolean ret = TRUE;

	old_list = vf->list;
	vf->list = nullptr;

	DEBUG_LOG(DebugCategory::UI, 2, "vflist_refresh: read dir"); // NOTRANSLATE: Diagnostic message.
	if (vf->dir_fd || vf->collection)
		{
		file_data_unregister_notify_func(vf_notify_cb, vf); /* we don't need the notification of changes detected by filelist_read */

		ret = vf_read_source(vf, &vf->list);

		if (vf->marks_enabled)
			{
			// When marks are enabled, lock FileDatas so that we don't end up re-parsing XML
			// each time a mark is changed.
			file_data_lock_list(vf->list);
			}
		else
			{
			/** @FIXME only do this when needed (aka when we just switched from */
			/** @FIXME marks-enabled to marks-disabled) */
			file_data_unlock_list(vf->list);
			}

		vf->list = file_data_filter_marks_list(vf->list, vf_marks_get_filter(vf));

		g_autoptr(GRegex) filter = vf_file_filter_get_filter(vf);
		vf->list = g_list_first(vf->list);
		vf->list = file_data_filter_file_filter_list(vf->list, filter);

		vf->list = g_list_first(vf->list);
		vf->list = file_data_filter_class_list(vf->list, vf_class_get_filter(vf));

		vf->list = g_list_first(vf->list);
		vf->list = file_data_filter_rating_list(vf->list, options->rating_filter);
		vf->list = color_label_filter(vf->list, vf->color_label_filter);

		file_data_register_notify_func(vf_notify_cb, vf, NOTIFY_PRIORITY_MEDIUM);

		DEBUG_LOG(DebugCategory::UI, 2, "vflist_refresh: sort"); // NOTRANSLATE: Diagnostic message.
		vf->list = vf_filelist_sort(vf, vf->list);
		}

	DEBUG_LOG(DebugCategory::UI, 2, "vflist_refresh: populate view"); // NOTRANSLATE: Diagnostic message.

	/* Metadata dates can change without a FileData version change. */
	const gboolean metadata_date = vf->sort.method == SORT_EXIFTIME ||
	                               vf->sort.method == SORT_EXIFTIMEDIGITIZED ||
	                               vf->sort.method == SORT_MEDIA_TIME;
	vflist_populate_view(vf, metadata_date || vf->collection);
	if (VFLIST(vf)->select_fd && !vflist_is_selected(vf, VFLIST(vf)->select_fd))
		{
		vflist_select_cancel(vf);
		}

	DEBUG_LOG(DebugCategory::UI, 2, "vflist_refresh: free filelist"); // NOTRANSLATE: Diagnostic message.

	file_data_list_free(old_list);
	if (scroll_anchor && !scroll_anchor->rows.empty())
		{
		VFLIST(vf)->scroll_tick_id = gtk_widget_add_tick_callback(vf->listview, vflist_scroll_restore,
		                                                        scroll_anchor.release(), [](gpointer data)
			{
			auto *anchor = static_cast<ViewFileListScrollAnchor *>(data);
			VFLIST(anchor->vf)->scroll_tick_id = 0;
			delete anchor;
			});
		}
	DEBUG_LOG(DebugCategory::UI, 2, "File list refreshed: files=%u, success=%d, elapsed=%.3f s", g_list_length(vf->list), ret, static_cast<double>(g_get_monotonic_time() - refresh_start) / G_USEC_PER_SEC); // NOTRANSLATE: Diagnostic message.

	return ret;
}


// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vflist_listview_add_column(GtkTreeView *listview, gint n, const gchar *title, gboolean image, gboolean right_justify, gboolean expand)
{
	GtkTreeViewColumn *column;
	GtkCellRenderer *renderer;

	column = gtk_tree_view_column_new();
	gtk_tree_view_column_set_title(column, title);
	gtk_tree_view_column_set_min_width(column, 4);

	if (!image)
		{
		gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_GROW_ONLY);
		renderer = gtk_cell_renderer_text_new();
		if (right_justify)
			{
			g_object_set(renderer, "xalign", 1.0, NULL);
			}
		gtk_tree_view_column_pack_start(column, renderer, TRUE);
		if (n == FILE_COLUMN_EXPANDED)
			{
			gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_AUTOSIZE);
			g_object_set(renderer, "text", "", "xpad", 0, nullptr);
			gtk_cell_renderer_set_fixed_size(renderer, 1, -1);
			gtk_tree_view_column_set_cell_data_func(column, renderer, color_label_cell_data, GINT_TO_POINTER(FILE_COLUMN_POINTER), nullptr);
			}
		else
			{
			gtk_tree_view_column_add_attribute(column, renderer, "text", n);
			}
		if (expand)
			gtk_tree_view_column_set_expand(column, TRUE);
		}
	else
		{
		gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_FIXED);
		renderer = gqv_cell_renderer_icon_new();
		gtk_tree_view_column_pack_start(column, renderer, TRUE);
		gtk_tree_view_column_add_attribute(column, renderer, "pixbuf", n);
		}

	g_object_set_data(G_OBJECT(column), "column_store_idx", GUINT_TO_POINTER(n));
	g_object_set_data(G_OBJECT(renderer), "column_store_idx", GUINT_TO_POINTER(n));

	gtk_tree_view_append_column(listview, column);
}

static void vflist_listview_mark_toggled_cb(GtkCellRendererToggle *cell, gchar *path_str, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	GtkTreeIter iter;
	FileData *fd;
	gboolean marked;
	guint col_idx;

	g_autoptr(GtkTreePath) path = gtk_tree_path_new_from_string(path_str);
	if (!path) return;

	auto *store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview)));
	if (!gtk_tree_model_get_iter(GTK_TREE_MODEL(store), &iter, path)) return;

	col_idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(cell), "column_store_idx"));

	g_assert(col_idx >= FILE_COLUMN_MARKS && col_idx <= FILE_COLUMN_MARKS_LAST);

	gtk_tree_model_get(GTK_TREE_MODEL(store), &iter, FILE_COLUMN_POINTER, &fd, col_idx, &marked, -1);
	marked = !marked;

	/* the change has a very limited range and the standard notification would trigger
	   complete re-read of the directory - try to do only minimal update instead */
	file_data_unregister_notify_func(vf_notify_cb, vf);
	file_data_set_mark(fd, col_idx - FILE_COLUMN_MARKS, marked);
	if (!file_data_filter_marks(fd, vf_marks_get_filter(vf))) /* file no longer matches the filter -> remove it */
		{
		vf_refresh_idle(vf);
		}
	else
		{
		/* mark functions can have various side effects - update all columns to be sure */
		vflist_setup_iter(vf, GTK_TREE_STORE(store), &iter, fd);
		/* mark functions can change sidecars too */
		vflist_setup_iter_recursive(vf, GTK_TREE_STORE(store), &iter, fd->sidecar_files, nullptr, FALSE);
		}
	file_data_register_notify_func(vf_notify_cb, vf, NOTIFY_PRIORITY_MEDIUM);
}

static void vflist_listview_add_column_toggle(ViewFile *vf, gint n, const gchar *title)
{
	GtkTreeViewColumn *column;
	GtkCellRenderer *renderer;

	renderer = gtk_cell_renderer_toggle_new();
	column = gtk_tree_view_column_new_with_attributes(title, renderer, "active", n, NULL);

	gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_FIXED);
	g_object_set_data(G_OBJECT(column), "column_store_idx", GUINT_TO_POINTER(n));
	g_object_set_data(G_OBJECT(renderer), "column_store_idx", GUINT_TO_POINTER(n));

	gtk_tree_view_append_column(GTK_TREE_VIEW(vf->listview), column);
	gtk_tree_view_column_set_fixed_width(column, 22);
	gtk_tree_view_column_set_visible(column, vf->marks_enabled);


	g_signal_connect(G_OBJECT(renderer), "toggled", G_CALLBACK(vflist_listview_mark_toggled_cb), vf);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *-----------------------------------------------------------------------------
 * base
 *-----------------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
gboolean vflist_set_fd(ViewFile *vf, FileData *dir_fd)
{
	vflist_scroll_cancel(vf);
	gboolean ret;
	if (!dir_fd) return FALSE;
	if (vf->dir_fd == dir_fd) return TRUE;

	file_data_unref(vf->dir_fd);
	vf->dir_fd = file_data_ref(dir_fd);

	vflist_select_cancel(vf);
	g_clear_pointer(&VFLIST(vf)->selection_anchor, gtk_tree_row_reference_free);
	vf->click_fd = nullptr;
	gtk_tree_selection_unselect_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview)));

	/* force complete reload */
	vflist_store_clear(vf, TRUE);

	file_data_list_free(vf->list);
	vf->list = nullptr;

	ret = vflist_refresh(vf);
	gtk_tree_view_columns_autosize(GTK_TREE_VIEW(vf->listview));
	return ret;
}

void vflist_destroy_cb(ViewFile *vf)
{
	vflist_scroll_cancel(vf);
	g_clear_pointer(&VFLIST(vf)->selection_anchor, gtk_tree_row_reference_free);
	file_data_unregister_notify_func(vf_notify_cb, vf);

	vflist_select_cancel(vf);
	vf_refresh_idle_cancel(vf);
	vf_thumb_stop(vf);
	vf_star_stop(vf);

	file_data_list_free(vf->list);
}

static void vflist_selection_sync_cb(GtkTreeSelection *source, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	if (VFLIST(vf)->syncing_selection) return;

	/* A selection batch has ended. */
	VFLIST(vf)->select_cursor_locked = FALSE;

	GtkTreeSelection *name_selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	GtkTreeSelection *details_selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(VFLIST(vf)->details_view));
	GtkTreeSelection *destination = source == name_selection ? details_selection : name_selection;

	VFLIST(vf)->syncing_selection = TRUE;
	VFLIST(vf)->syncing_from_details = (source == details_selection);
	gtk_tree_selection_unselect_all(destination);

	g_autolist(GtkTreePath) paths = gtk_tree_selection_get_selected_rows(source, nullptr);
	for (GList *work = paths; work; work = work->next)
		{
		gtk_tree_selection_select_path(destination, static_cast<GtkTreePath *>(work->data));
		}
	VFLIST(vf)->syncing_from_details = FALSE;
	VFLIST(vf)->syncing_selection = FALSE;
	VFLIST(vf)->select_cursor_locked = FALSE;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static void vflist_divider_position_changed_cb(GObject *paned, GParamSpec *, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	if (vf->layout)
		{
		vf->layout->options.file_view_list.vdivider_pos = gtk_paned_get_position(GTK_PANED(paned));
		}
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
ViewFile *vflist_new(ViewFile *vf)
{
	GtkTreeStore *store;
	GType flist_types[FILE_COLUMN_COUNT];
	gint i;
	gint column;

	vf->info = g_new0(ViewFileInfoList, 1);

	flist_types[FILE_COLUMN_POINTER] = G_TYPE_POINTER;
	flist_types[FILE_COLUMN_VERSION] = G_TYPE_INT;
	flist_types[FILE_COLUMN_THUMB] = GDK_TYPE_PIXBUF;
	flist_types[FILE_COLUMN_FORMATTED] = G_TYPE_STRING;
	flist_types[FILE_COLUMN_FORMATTED_WITH_STARS] = G_TYPE_STRING;
	flist_types[FILE_COLUMN_NAME] = G_TYPE_STRING;
	flist_types[FILE_COLUMN_STAR_RATING] = G_TYPE_STRING;
	flist_types[FILE_COLUMN_SIDECARS] = G_TYPE_STRING;
	flist_types[FILE_COLUMN_SIZE] = G_TYPE_STRING;
	flist_types[FILE_COLUMN_DATE] = G_TYPE_STRING;
	flist_types[FILE_COLUMN_EXPANDED] = G_TYPE_BOOLEAN;
	flist_types[FILE_COLUMN_COLOR] = G_TYPE_BOOLEAN;
	for (i = FILE_COLUMN_MARKS; i < FILE_COLUMN_MARKS + FILEDATA_MARKS_SIZE; i++)
		flist_types[i] = G_TYPE_BOOLEAN;

	store = gtk_tree_store_newv(FILE_COLUMN_COUNT, flist_types);

	vf->listview = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
	VFLIST(vf)->details_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
	for (auto *view : {vf->listview, VFLIST(vf)->details_view})
		{
		auto *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
		gtk_event_controller_set_propagation_phase(scroll, GTK_PHASE_CAPTURE);
		g_signal_connect(scroll, "scroll", G_CALLBACK(+[](GtkEventControllerScroll *, gdouble, gdouble, gpointer data) -> gboolean
			{
			vflist_scroll_cancel(static_cast<ViewFile *>(data));
			return FALSE;
			}), vf);
		gtk_widget_add_controller(view, scroll);
		}
	gtk_widget_add_css_class(vf->listview, "geeqie-file-list");
	gtk_widget_add_css_class(VFLIST(vf)->details_view, "geeqie-file-list");
	g_object_unref(store);

	g_signal_connect(G_OBJECT(vf->listview), "row-expanded",
	                 G_CALLBACK(vflist_expand_cb<TRUE>), vf);

	g_signal_connect(G_OBJECT(vf->listview), "row-collapsed",
	                 G_CALLBACK(vflist_expand_cb<FALSE>), vf);

	GtkTreeSelection *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	gtk_tree_selection_set_mode(selection, GTK_SELECTION_MULTIPLE);
	gtk_tree_selection_set_select_function(selection, vflist_select_cb, vf, nullptr);
	g_signal_connect(selection, "changed", G_CALLBACK(vflist_selection_sync_cb), vf);

	GtkTreeSelection *details_selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(VFLIST(vf)->details_view));
	gtk_tree_selection_set_mode(details_selection, GTK_SELECTION_MULTIPLE);
	g_signal_connect(details_selection, "changed", G_CALLBACK(vflist_selection_sync_cb), vf);

	g_signal_connect(G_OBJECT(VFLIST(vf)->details_view), "row-expanded",
	                 G_CALLBACK(vflist_expand_cb<TRUE>), vf);
	g_signal_connect(G_OBJECT(VFLIST(vf)->details_view), "row-collapsed",
	                 G_CALLBACK(vflist_expand_cb<FALSE>), vf);

	gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(vf->listview), FALSE);
	gtk_tree_view_set_enable_search(GTK_TREE_VIEW(vf->listview), FALSE);

	gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(vf->listview), -1);
	gtk_widget_set_has_tooltip(vf->listview, TRUE);
	g_signal_connect(vf->listview, "query-tooltip", G_CALLBACK(vflist_filename_tooltip_cb), vf);
	gtk_tree_view_set_enable_search(GTK_TREE_VIEW(VFLIST(vf)->details_view), FALSE);
	gtk_tree_view_set_show_expanders(GTK_TREE_VIEW(VFLIST(vf)->details_view), FALSE);
	gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(VFLIST(vf)->details_view), -1);
	gtk_widget_set_has_tooltip(VFLIST(vf)->details_view, TRUE);
	g_signal_connect(VFLIST(vf)->details_view, "query-tooltip", G_CALLBACK(vflist_filename_tooltip_cb), vf);

	column = 0;
	vflist_listview_add_column(GTK_TREE_VIEW(vf->listview), FILE_COLUMN_EXPANDED, "", FALSE, FALSE, FALSE);
	g_assert(column == FILE_VIEW_COLUMN_EXPANDER);
	column++;

	for (i = 0; i < FILEDATA_MARKS_SIZE; i++)
		{
		vflist_listview_add_column_toggle(vf, i + FILE_COLUMN_MARKS, "");
		g_assert(column == FILE_VIEW_COLUMN_MARKS + i);
		column++;
		}

	vflist_listview_add_column(GTK_TREE_VIEW(vf->listview), FILE_COLUMN_THUMB, "", TRUE, FALSE, FALSE);
	g_assert(column == FILE_VIEW_COLUMN_THUMB);
	column++;

	vflist_listview_add_column(GTK_TREE_VIEW(vf->listview), FILE_COLUMN_FORMATTED, _("Name"), FALSE, FALSE, TRUE);
	g_assert(column == FILE_VIEW_COLUMN_FORMATTED);
	column++;

	vflist_listview_add_column(GTK_TREE_VIEW(vf->listview), FILE_COLUMN_FORMATTED_WITH_STARS, _("Name"), FALSE, FALSE, TRUE);
	g_assert(column == FILE_VIEW_COLUMN_FORMATTED_WITH_STARS);
	column++;

	vflist_listview_add_column(GTK_TREE_VIEW(vf->listview), FILE_COLUMN_STAR_RATING, _("Stars"), FALSE, FALSE, FALSE);
	g_assert(column == FILE_VIEW_COLUMN_STAR_RATING);
	column++;

	vflist_listview_add_column(GTK_TREE_VIEW(vf->listview), FILE_COLUMN_SIZE, _("Size"), FALSE, TRUE, FALSE);
	g_assert(column == FILE_VIEW_COLUMN_SIZE);
	column++;

	vflist_listview_add_column(GTK_TREE_VIEW(vf->listview), FILE_COLUMN_DATE, _("Date"), FALSE, TRUE, FALSE);
	g_assert(column == FILE_VIEW_COLUMN_DATE);
	column++;

	vflist_listview_add_column(GTK_TREE_VIEW(VFLIST(vf)->details_view), FILE_COLUMN_SIZE, _("Size"), FALSE, TRUE, FALSE);
	vflist_listview_add_column(GTK_TREE_VIEW(VFLIST(vf)->details_view), FILE_COLUMN_DATE, _("Date and Time"), FALSE, TRUE, TRUE);

	/* The two tree views share their model and vertical adjustment so that the
	 * GtkPaned divider can move independently without separating corresponding rows. */
	VFLIST(vf)->name_scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(VFLIST(vf)->name_scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(VFLIST(vf)->name_scrolled), vf->listview);

	VFLIST(vf)->details_scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(VFLIST(vf)->details_scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_vadjustment(GTK_SCROLLED_WINDOW(VFLIST(vf)->details_scrolled),
	                                    gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(VFLIST(vf)->name_scrolled)));
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(VFLIST(vf)->details_scrolled), VFLIST(vf)->details_view);

	VFLIST(vf)->paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	gtk_paned_set_start_child(GTK_PANED(VFLIST(vf)->paned), VFLIST(vf)->name_scrolled);
	gtk_paned_set_end_child(GTK_PANED(VFLIST(vf)->paned), VFLIST(vf)->details_scrolled);
	gtk_paned_set_position(GTK_PANED(VFLIST(vf)->paned), 320);
	gtk_paned_set_resize_start_child(GTK_PANED(VFLIST(vf)->paned), TRUE);
	gtk_paned_set_resize_end_child(GTK_PANED(VFLIST(vf)->paned), TRUE);
	gtk_paned_set_shrink_start_child(GTK_PANED(VFLIST(vf)->paned), FALSE);
	gtk_paned_set_shrink_end_child(GTK_PANED(VFLIST(vf)->paned), FALSE);
	g_signal_connect(VFLIST(vf)->paned, "notify::position", G_CALLBACK(vflist_divider_position_changed_cb), vf);

	file_data_register_notify_func(vf_notify_cb, vf, NOTIFY_PRIORITY_MEDIUM);
	return vf;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

GtkWidget *vflist_get_view_widget(ViewFile *vf)
{
	return VFLIST(vf)->paned;
}

GtkWidget *vflist_get_details_view(ViewFile *vf)
{
	return VFLIST(vf)->details_view;
}

void vflist_restore_divider_position(ViewFile *vf)
{
	if (!vf->layout) return;

	gtk_paned_set_position(GTK_PANED(VFLIST(vf)->paned), vf->layout->options.file_view_list.vdivider_pos);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void vflist_thumb_set(ViewFile *vf, gboolean enable)
{
	if (VFLIST(vf)->thumbs_enabled == enable) return;

	VFLIST(vf)->thumbs_enabled = enable;

	/* vflist_populate_view is better than vflist_refresh:
	   - no need to re-read the directory
	   - force update because the formatted string has changed
	*/
	if (vf->layout)
		{
		vflist_populate_view(vf, TRUE);
		gtk_tree_view_columns_autosize(GTK_TREE_VIEW(vf->listview));
		}
}

void vflist_marks_set(ViewFile *vf, gboolean enable)
{
	GList *columns;
	GList *work;

	columns = gtk_tree_view_get_columns(GTK_TREE_VIEW(vf->listview));

	work = columns;
	while (work)
		{
		auto column = static_cast<GtkTreeViewColumn *>(work->data);
		gint col_idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(column), "column_store_idx"));
		work = work->next;

		if (col_idx <= FILE_COLUMN_MARKS_LAST && col_idx >= FILE_COLUMN_MARKS)
			gtk_tree_view_column_set_visible(column, enable);
		}

	if (enable)
		{
		// Previously disabled, which means that vf->list is complete
		file_data_lock_list(vf->list);
		}
	else
		{
		// Previously enabled, which means that vf->list is incomplete
		}

	g_list_free(columns);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
