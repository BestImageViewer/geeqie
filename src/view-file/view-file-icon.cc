/*
 * Copyright (C) 2006 John Ellis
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

#include "view-file-icon.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>

#include <glib-object.h>

#include "collect.h"
#include "color-label.h"
#include "dnd.h"
#include "filedata.h"
#include "intl.h"
#include "layout-image.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "misc.h"
#include "options.h"
#include "pixbuf-util.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "utilops.h"
#include "view-file-thumbnail.h"
#include "view-file.h"

struct ViewFileIconScrollAnchor
{
	std::vector<FileDataRef> owners;
	std::vector<std::pair<FileData *, float>> files;
	gint position = 0;
	guint frames = 0;
	guint stable_frames = 0;
	gdouble value = 0;
};

namespace
{

/* between these, the icon width is increased by thumb_max_width / 2 */
constexpr gint THUMB_MIN_ICON_WIDTH = 128;
constexpr gint THUMB_MAX_ICON_WIDTH = 160;

constexpr gint THUMB_MIN_ICON_WIDTH_WITH_MARKS = 16 * FILEDATA_MARKS_SIZE;

constexpr gint VFICON_MAX_COLUMNS = 32;

constexpr gint THUMB_BORDER_PADDING = 2;

struct ViewFileIconItem
{
	GObject parent;
	FileData *fd;
};

struct ViewFileIconItemClass
{
	GObjectClass parent_class;
};

G_DEFINE_TYPE(ViewFileIconItem, view_file_icon_item, G_TYPE_OBJECT)

enum { VIEW_FILE_ICON_ITEM_CHANGED, VIEW_FILE_ICON_ITEM_SIGNAL_COUNT };
guint view_file_icon_item_signals[VIEW_FILE_ICON_ITEM_SIGNAL_COUNT];

void view_file_icon_item_finalize(GObject *object)
{
	auto *item = reinterpret_cast<ViewFileIconItem *>(object);
	file_data_unref(item->fd);
	G_OBJECT_CLASS(view_file_icon_item_parent_class)->finalize(object);
}

void view_file_icon_item_class_init(ViewFileIconItemClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = view_file_icon_item_finalize;
	view_file_icon_item_signals[VIEW_FILE_ICON_ITEM_CHANGED] =
		g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
		             0, nullptr, nullptr, nullptr, G_TYPE_NONE, 0);
}

void view_file_icon_item_init(ViewFileIconItem *)
{
}

ViewFileIconItem *view_file_icon_item_new(FileData *fd)
{
	auto *item = static_cast<ViewFileIconItem *>(g_object_new(view_file_icon_item_get_type(), nullptr));
	item->fd = file_data_ref(fd);
	return item;
}

constexpr auto VIEW_FILE_ICON_DATA_KEY = "view-file-icon-data";

} // namespace

static void vficon_toggle_filenames(ViewFile *vf);
static void vficon_selection_remove(ViewFile *vf, FileData *fd, SelectionType mask, GtkTreeIter *iter);
static void vficon_move_focus(ViewFile *vf, gint row, gint col, gboolean relative);
static void vficon_set_focus(ViewFile *vf, FileData *fd, gboolean scroll = TRUE);
static gint vficon_viewport_width(ViewFile *vf);
static void vficon_populate_at_new_size(ViewFile *vf, gint w, gint h, gboolean force, gboolean keep_position = TRUE);


/*
 *-----------------------------------------------------------------------------
 * pop-up menu
 *-----------------------------------------------------------------------------
 */

GList *vficon_selection_get_one(ViewFile *, FileData *fd)
{
	return g_list_prepend(filelist_copy(fd->sidecar_files), file_data_ref(fd));
}

void vficon_pop_menu_rename_cb(ViewFile *vf)
{
	file_util_rename(nullptr, vf_pop_menu_file_list(vf), vf->listview);
}

static void vficon_pop_menu_show_names_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	vficon_toggle_filenames(vf);
}

void vficon_pop_menu_add_items(ViewFile *vf, GtkWidget *menu)
{
	popover_item_add_check(menu, _("Show filename _text"), VFICON(vf)->show_text,
	                    G_CALLBACK(vficon_pop_menu_show_names_cb), vf);
}

void vficon_pop_menu_show_star_rating_cb(ViewFile *vf)
{
	vficon_populate_at_new_size(vf, gtk_widget_get_width(vf->listview), gtk_widget_get_height(vf->listview), TRUE);
}

void vficon_pop_menu_refresh_cb(ViewFile *vf)
{
	vficon_refresh(vf);
}

void vficon_popup_destroy_cb(ViewFile *vf)
{
	vficon_selection_remove(vf, vf->click_fd, SELECTION_PRELIGHT, nullptr);
}

/*
 *-------------------------------------------------------------------
 * signals
 *-------------------------------------------------------------------
 */

static void vficon_send_layout_select(ViewFile *vf, FileData *fd)
{
	FileData *read_ahead_fd = nullptr;
	FileData *sel_fd;
	FileData *cur_fd;

	if (!vf->layout || !fd) return;

	sel_fd = fd;

	cur_fd = layout_image_get_fd(vf->layout);
	if (sel_fd == cur_fd) return; /* no change */

	if (options->image.enable_read_ahead)
		{
		gint row;

		row = g_list_index(vf->list, fd);
		if (row > vficon_index_by_fd(vf, cur_fd) &&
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

static void vficon_toggle_filenames(ViewFile *vf)
{
	VFICON(vf)->show_text = !VFICON(vf)->show_text;
	options->show_icon_names = VFICON(vf)->show_text;

	vficon_populate_at_new_size(vf, gtk_widget_get_width(vf->listview), gtk_widget_get_height(vf->listview), TRUE);
}

static gint vficon_get_icon_width(ViewFile *vf)
{
	if (!VFICON(vf)->show_text && !vf->marks_enabled && !(vf->collection && options->show_collection_infotext)) return options->thumbnails.size.width;

	gint width = options->thumbnails.size.width + (options->thumbnails.size.width / 2);
	width = std::max(width, THUMB_MIN_ICON_WIDTH);
	if (width > THUMB_MAX_ICON_WIDTH) width = options->thumbnails.size.width;
	if (vf->marks_enabled && width < THUMB_MIN_ICON_WIDTH_WITH_MARKS) width = THUMB_MIN_ICON_WIDTH_WITH_MARKS;

	return width;
}

/*
 *-------------------------------------------------------------------
 * misc utils
 *-------------------------------------------------------------------
 */

static gboolean vficon_find_position(ViewFile *vf, const FileData *fd, gint *row, gint *col)
{
	gint n;

	n = g_list_index(vf->list, fd);

	if (n < 0) return FALSE;

	*row = n / VFICON(vf)->columns;
	*col = n - (*row * VFICON(vf)->columns);

	return TRUE;
}

static FileData *vficon_find_data(ViewFile *vf, gint row, gint col, GtkTreeIter *iter)
{
	if (row < 0 || col < 0) return nullptr;
	if (iter) *iter = {};
	return static_cast<FileData *>(g_list_nth_data(vf->list, (row * VFICON(vf)->columns) + col));
}

FileData *vficon_find_data_by_coord(ViewFile *vf, gint x, gint y, GtkTreeIter *iter)
{
	if (iter) *iter = {};
	GtkWidget *picked = gtk_widget_pick(vf->listview, x, y, GTK_PICK_DEFAULT);
	while (picked && picked != vf->listview)
		{
		if (auto *fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(picked), "view-file-fd"))) return fd;
		picked = gtk_widget_get_parent(picked);
		}
	return nullptr;
}

static gint vficon_mark_at_coord(ViewFile *vf, gint x, gint y)
{
	GtkWidget *picked = gtk_widget_pick(vf->listview, x, y, GTK_PICK_DEFAULT);
	while (picked && picked != vf->listview)
		{
		if (GTK_IS_CHECK_BUTTON(picked))
			{
			return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(picked), "view-file-mark"));
			}
		picked = gtk_widget_get_parent(picked);
		}
	return -1;
}


/*
 *-------------------------------------------------------------------
 * dnd
 *-------------------------------------------------------------------
 */

/*
 *-------------------------------------------------------------------
 * cell updates
 *-------------------------------------------------------------------
 */

static void vficon_item_changed(ViewFile *vf, FileData *fd)
{
	const gint position = g_list_index(vf->list, fd);
	if (position >= 0 && static_cast<guint>(position) < g_list_model_get_n_items(G_LIST_MODEL(VFICON(vf)->store)))
		{
		auto *item = static_cast<ViewFileIconItem *>(g_list_model_get_item(G_LIST_MODEL(VFICON(vf)->store), position));
		g_signal_emit(item, view_file_icon_item_signals[VIEW_FILE_ICON_ITEM_CHANGED], 0);
		g_object_unref(item);
		}
}

static void vficon_selection_set(ViewFile *vf, FileData *fd, SelectionType value, GtkTreeIter *iter)
{
	if (!fd) return;

	if (fd->selected == value) return;
	fd->selected = value;
	if (iter) *iter = {};

	vficon_item_changed(vf, fd);
}

static void vficon_selection_add(ViewFile *vf, FileData *fd, SelectionType mask, GtkTreeIter *iter)
{
	if (!fd) return;

	vficon_selection_set(vf, fd, static_cast<SelectionType>(fd->selected | mask), iter);
}

static void vficon_selection_remove(ViewFile *vf, FileData *fd, SelectionType mask, GtkTreeIter *iter)
{
	if (!fd) return;

	vficon_selection_set(vf, fd, static_cast<SelectionType>(fd->selected & ~mask), iter);
}

void vficon_marks_set(ViewFile *vf, gint)
{
	vficon_populate_at_new_size(vf, gtk_widget_get_width(vf->listview), gtk_widget_get_height(vf->listview), TRUE);
}

/*
 *-------------------------------------------------------------------
 * selections
 *-------------------------------------------------------------------
 */

static void vficon_verify_selections(ViewFile *vf)
{
	GList *work;

	work = VFICON(vf)->selection;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;

		if (vficon_index_by_fd(vf, fd) >= 0) continue;

		VFICON(vf)->selection = g_list_remove(VFICON(vf)->selection, fd);
		}
}

void vficon_select_all(ViewFile *vf)
{
	GList *work;

	g_list_free(VFICON(vf)->selection);
	VFICON(vf)->selection = nullptr;

	work = vf->list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;

		VFICON(vf)->selection = g_list_append(VFICON(vf)->selection, fd);
		vficon_item_changed(vf, fd);
		}

	vf_send_update(vf);
}

void vficon_select_none(ViewFile *vf)
{
	// Items are redrawn from the selection list, so clear it first.
	g_autoptr(GList) old_selection = g_steal_pointer(&VFICON(vf)->selection);
	for (GList *work = old_selection; work; work = work->next)
		{
		vficon_item_changed(vf, static_cast<FileData *>(work->data));
		}

	vf_send_update(vf);
}

void vficon_select_invert(ViewFile *vf)
{
	GList *work;

	work = vf->list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;

		if (vficon_is_selected(vf, fd))
			{
			VFICON(vf)->selection = g_list_remove(VFICON(vf)->selection, fd);
			vficon_item_changed(vf, fd);
			}
		else
			{
			VFICON(vf)->selection = g_list_append(VFICON(vf)->selection, fd);
			vficon_item_changed(vf, fd);
			}
		}

	vf_send_update(vf);
}

static void vficon_select(ViewFile *vf, FileData *fd)
{
	VFICON(vf)->prev_selection = fd;

	if (!fd || vficon_is_selected(vf, fd)) return;

	VFICON(vf)->selection = g_list_append(VFICON(vf)->selection, fd);
	vficon_item_changed(vf, fd);

	vf_send_update(vf);
}

static void vficon_unselect(ViewFile *vf, FileData *fd)
{
	VFICON(vf)->prev_selection = fd;

	if (!fd || !vficon_is_selected(vf, fd)) return;

	VFICON(vf)->selection = g_list_remove(VFICON(vf)->selection, fd);
	vficon_item_changed(vf, fd);

	vf_send_update(vf);
}

static void vficon_select_util(ViewFile *vf, FileData *fd, gboolean select)
{
	if (select)
		{
		vficon_select(vf, fd);
		}
	else
		{
		vficon_unselect(vf, fd);
		}
}

static void vficon_select_region_util(ViewFile *vf, FileData *start, FileData *end, gboolean select)
{
	gint row1;
	gint col1;
	gint row2;
	gint col2;
	gint i;
	gint j;

	if (!vficon_find_position(vf, start, &row1, &col1) ||
	    !vficon_find_position(vf, end, &row2, &col2) ) return;

	VFICON(vf)->prev_selection = end;

	if (!options->collections.rectangular_selection)
		{
		GList *work;

		if (g_list_index(vf->list, start) > g_list_index(vf->list, end))
			{
			std::swap(start, end);
			}

		work = g_list_find(vf->list, start);
		while (work)
			{
			auto fd = static_cast<FileData *>(work->data);
			vficon_select_util(vf, fd, select);

			if (work->data != end)
				work = work->next;
			else
				work = nullptr;
			}
		return;
		}

	// rectangular_selection==true.
	if (row2 < row1)
		{
		std::swap(row1, row2);
		}
	if (col2 < col1)
		{
		std::swap(col1, col2);
		}

	DEBUG_LOG(DebugCategory::UI, 4, "table: %d x %d to %d x %d", row1, col1, row2, col2); // NOTRANSLATE: Diagnostic message.

	for (i = row1; i <= row2; i++)
		{
		for (j = col1; j <= col2; j++)
			{
			FileData *fd = vficon_find_data(vf, i, j, nullptr);
			if (fd) vficon_select_util(vf, fd, select);
			}
		}
}

bool vficon_is_selected(const ViewFile *vf, const FileData *fd)
{
	// FileData is shared by all windows, so only the list of this view is reliable.
	return g_list_find(VFICON(vf)->selection, fd) != nullptr;
}

/** Snapshot of the selection, for checking many files. */
static GHashTable *vficon_selection_get_set(const ViewFile *vf)
{
	GHashTable *set = g_hash_table_new(g_direct_hash, g_direct_equal);
	for (GList *work = VFICON(vf)->selection; work; work = work->next)
		g_hash_table_add(set, work->data);
	return set;
}

guint vficon_selection_count(ViewFile *vf, gint64 *bytes)
{
	if (bytes)
		{
		gint64 b = 0;
		GList *work;

		work = VFICON(vf)->selection;
		while (work)
			{
			auto fd = static_cast<FileData *>(work->data);
			g_assert(fd->magick == FD_MAGICK);
			b += fd->size;

			work = work->next;
			}

		*bytes = b;
		}

	return g_list_length(VFICON(vf)->selection);
}

GList *vficon_selection_get_list(ViewFile *vf)
{
	GList *list = nullptr;

	for (GList *work = g_list_last(VFICON(vf)->selection); work; work = work->prev)
		{
		auto fd = static_cast<FileData *>(work->data);
		g_assert(fd->magick == FD_MAGICK);

		list = g_list_concat(filelist_copy(fd->sidecar_files), list);
		list = g_list_prepend(list, file_data_ref(fd));
		}

	return list;
}

std::vector<int> vficon_selection_get_list_by_index(const ViewFile *vf)
{
	std::vector<int> list;
	if (!VFICON(vf)->selection) return list;
	std::unordered_map<FileData *, gint> indices;
	indices.reserve(g_list_length(vf->list));
	gint index = 0;
	for (GList *work = vf->list; work; work = work->next)
		{
		indices.emplace(static_cast<FileData *>(work->data), index++);
		}
	list.reserve(g_list_length(VFICON(vf)->selection));

	for (GList *work = VFICON(vf)->selection; work; work = work->next)
		{
		const auto position = indices.find(static_cast<FileData *>(work->data));
		list.push_back(position == indices.end() ? -1 : position->second);
		}

	return list;
}

void vficon_selection_foreach(ViewFile *vf, const ViewFile::SelectionCallback &func)
{
	for (GList *work = VFICON(vf)->selection; work; work = work->next)
		{
		auto *fd_n = static_cast<FileData *>(work->data);

		func(fd_n);
		}
}

void vficon_scroll_to_file(ViewFile *vf, FileData *fd)
{
	if (VFICON(vf)->refreshing) return;
	vficon_scroll_cancel(vf);
	const gint position = vficon_index_by_fd(vf, fd);
	if (position < 0) return;

	auto *scroll = gtk_scroll_info_new();
	gtk_scroll_info_set_enable_horizontal(scroll, FALSE);
	gtk_grid_view_scroll_to(GTK_GRID_VIEW(vf->listview), position, GTK_LIST_SCROLL_NONE, scroll);
}

void vficon_select_by_fd(ViewFile *vf, FileData *fd)
{
	if (!fd) return;
	if (!g_list_find(vf->list, fd)) return;

	if (!vficon_is_selected(vf, fd))
		{
		vficon_select_none(vf);
		vficon_select(vf, fd);
		}

	vficon_set_focus(vf, fd);
}

void vficon_select_list(ViewFile *vf, const FileDataList *list)
{
	if (!list) return;

	for (const GList *work = list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		if (g_list_find(vf->list, fd) && !vficon_is_selected(vf, fd))
			{
			VFICON(vf)->selection = g_list_append(VFICON(vf)->selection, fd);
			vficon_item_changed(vf, fd);
			}
		}
}

void vficon_mark_to_selection(ViewFile *vf, gint mark, MarkToSelectionMode mode)
{
	g_assert(mark >= 1 && mark <= FILEDATA_MARKS_SIZE);

	g_autoptr(GHashTable) old_selected = vficon_selection_get_set(vf);
	for (GList *work = vf->list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);
		const gboolean was_selected = g_hash_table_contains(old_selected, fd);
		gboolean selected;

		g_assert(fd->magick == FD_MAGICK);

		selected = file_data_mark_to_selection(fd, mark, mode, was_selected);

		VFICON(vf)->prev_selection = fd;
		if (!selected != !was_selected) vficon_select_util(vf, fd, selected);
		}
}

void vficon_selection_to_mark(ViewFile *vf, gint mark, SelectionToMarkMode mode)
{
	g_assert(mark >= 1 && mark <= FILEDATA_MARKS_SIZE);

	g_autoptr(FileDataList) slist = vficon_selection_get_list(vf);
	for (GList *work = slist; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);

		file_data_selection_to_mark(fd, mark, mode);
		}
}

/** Pick a survivor in the displayed order, independent of invalidated sort metadata. */
static FileData *vficon_find_replacement(GList *old_list, const GList *new_list, FileData *selected)
{
	if (selected->parent) selected = selected->parent;
	const GList *position = g_list_find(old_list, selected);
	if (!position) return new_list ? static_cast<FileData *>(new_list->data) : nullptr;
	for (const GList *work = new_list; work; work = work->next)
		if (work->data == selected) return nullptr;

	g_autoptr(GHashTable) surviving = g_hash_table_new(g_direct_hash, g_direct_equal);
	for (const GList *work = new_list; work; work = work->next)
		g_hash_table_add(surviving, work->data);

	for (const GList *work = position->next; work; work = work->next)
		if (g_hash_table_contains(surviving, work->data)) return static_cast<FileData *>(work->data);
	for (const GList *work = position->prev; work; work = work->prev)
		if (g_hash_table_contains(surviving, work->data)) return static_cast<FileData *>(work->data);
	return new_list ? static_cast<FileData *>(new_list->data) : nullptr;
}


/*
 *-------------------------------------------------------------------
 * focus
 *-------------------------------------------------------------------
 */

static void vficon_move_focus(ViewFile *vf, gint row, gint col, gboolean relative)
{
	gint new_row;
	gint new_col;

	if (relative)
		{
		new_row = std::clamp(VFICON(vf)->focus_row + row, 0, VFICON(vf)->rows - 1);
		new_col = VFICON(vf)->focus_column;

		while (col != 0)
			{
			if (col < 0)
				{
				new_col--;
				col++;
				}
			else
				{
				new_col++;
				col--;
				}

			if (new_col < 0)
				{
				if (new_row > 0)
					{
					new_row--;
					new_col = VFICON(vf)->columns - 1;
					}
				else
					{
					new_col = 0;
					}
				}
			if (new_col >= VFICON(vf)->columns)
				{
				if (new_row < VFICON(vf)->rows - 1)
					{
					new_row++;
					new_col = 0;
					}
				else
					{
					new_col = VFICON(vf)->columns - 1;
					}
				}
			}
		}
	else
		{
		new_row = row;
		new_col = col;

		if (new_row >= VFICON(vf)->rows)
			{
			if (VFICON(vf)->rows > 0)
				new_row = VFICON(vf)->rows - 1;
			else
				new_row = 0;
			new_col = VFICON(vf)->columns - 1;
			}
		if (new_col >= VFICON(vf)->columns) new_col = VFICON(vf)->columns - 1;
		}

	if (new_row == VFICON(vf)->rows - 1)
		{
		gint l;

		/* if we moved beyond the last image, go to the last image */

		l = g_list_length(vf->list);
		if (VFICON(vf)->rows > 1) l -= (VFICON(vf)->rows - 1) * VFICON(vf)->columns;
		if (new_col >= l) new_col = l - 1;
		}

	vficon_set_focus(vf, vficon_find_data(vf, new_row, new_col, nullptr));
}

static void vficon_set_focus(ViewFile *vf, FileData *fd, gboolean scroll)
{
	DEBUG_LOG(DebugCategory::UI, 3, "Icon focus request: position=%d, scroll=%d, refreshing=%d", vficon_index_by_fd(vf, fd), scroll, VFICON(vf)->refreshing); // NOTRANSLATE: Scroll diagnostic.
	scroll = scroll && !VFICON(vf)->refreshing;
	if (scroll) vficon_scroll_cancel(vf);
	gint row;
	gint col;

	if (g_list_find(vf->list, VFICON(vf)->focus_fd))
		{
		if (fd == VFICON(vf)->focus_fd)
			{
			/* ensure focus row col are correct */
			vficon_find_position(vf, VFICON(vf)->focus_fd, &VFICON(vf)->focus_row, &VFICON(vf)->focus_column);
			const gint position = vficon_index_by_fd(vf, VFICON(vf)->focus_fd);
			if (scroll && position >= 0) gtk_grid_view_scroll_to(GTK_GRID_VIEW(vf->listview), position, GTK_LIST_SCROLL_NONE, nullptr);

			return;
			}
		FileData *previous = VFICON(vf)->focus_fd;
		VFICON(vf)->focus_fd = nullptr;
		vficon_selection_remove(vf, previous, SELECTION_FOCUS, nullptr);
		}

	if (!vficon_find_position(vf, fd, &row, &col))
		{
		VFICON(vf)->focus_fd = nullptr;
		VFICON(vf)->focus_row = -1;
		VFICON(vf)->focus_column = -1;
		return;
		}

	VFICON(vf)->focus_fd = fd;
	VFICON(vf)->focus_row = row;
	VFICON(vf)->focus_column = col;
	vficon_selection_add(vf, VFICON(vf)->focus_fd, SELECTION_FOCUS, nullptr);

	const gint position = vficon_index_by_fd(vf, VFICON(vf)->focus_fd);
	if (scroll && position >= 0) gtk_grid_view_scroll_to(GTK_GRID_VIEW(vf->listview), position, GTK_LIST_SCROLL_NONE, nullptr);
}

/* used to figure the page up/down distances */
static gint page_height(ViewFile *vf)
{
	GtkAdjustment *adj;
	gint page_size;
	gint ret;

	adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(vf->listview));
	page_size = static_cast<gint>(gtk_adjustment_get_page_increment(adj));

	gint row_height = options->thumbnails.size.height + (THUMB_BORDER_PADDING * 2);
	if (VFICON(vf)->show_text) row_height += options->thumbnails.size.height / 3;
	if (vf->collection && options->show_collection_infotext) row_height += options->thumbnails.size.height / 3;

	ret = page_size / row_height;
	ret = std::max(ret, 1);

	return ret;
}

/*
 *-------------------------------------------------------------------
 * keyboard
 *-------------------------------------------------------------------
 */

static FileData *vficon_widget_file(GtkWidget *widget)
{
	if (auto *fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(widget), "view-file-fd"))) return fd;
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
		if (auto *fd = vficon_widget_file(child)) return fd;
		}
	return nullptr;
}

static void vficon_sync_displayed_columns(ViewFile *vf)
{
	/* max-columns is only an upper bound. GTK can use fewer columns when
	 * theme padding, labels, or mark controls require wider cells. */
	std::map<int, int> row_sizes;
	for (auto *child = gtk_widget_get_first_child(vf->listview); child; child = gtk_widget_get_next_sibling(child))
		{
		if (!gtk_widget_get_mapped(child) || !vficon_widget_file(child) || gtk_widget_get_width(child) <= 0 || gtk_widget_get_height(child) <= 0) continue;
		graphene_rect_t bounds;
		if (gtk_widget_compute_bounds(child, vf->listview, &bounds)) ++row_sizes[static_cast<int>(bounds.origin.y)];
		}
	int columns = 0;
	for (const auto &row : row_sizes) columns = std::max(columns, row.second);
	if (columns == 0) return;
	VFICON(vf)->columns = columns;
	VFICON(vf)->rows = (g_list_length(vf->list) + columns - 1) / columns;
	vficon_find_position(vf, VFICON(vf)->focus_fd, &VFICON(vf)->focus_row, &VFICON(vf)->focus_column);
}

gboolean vficon_press_key_cb(ViewFile *vf, GtkWidget *, guint keyval, GdkModifierType state)
{
	DEBUG_LOG(DebugCategory::UI, 3, "Icon key pressed: key=%u, modifiers=%u", keyval, static_cast<guint>(state)); // NOTRANSLATE: Scroll diagnostic.
	vficon_scroll_cancel(vf);
	vficon_sync_displayed_columns(vf);
	gint focus_row = 0;
	gint focus_col = 0;
	FileData *fd;
	gboolean stop_signal;

	stop_signal = TRUE;
	switch (keyval)
		{
		case GDK_KEY_Left: case GDK_KEY_KP_Left:
			focus_col = -1;
			break;
		case GDK_KEY_Right: case GDK_KEY_KP_Right:
			focus_col = 1;
			break;
		case GDK_KEY_Up: case GDK_KEY_KP_Up:
			focus_row = -1;
			break;
		case GDK_KEY_Down: case GDK_KEY_KP_Down:
			focus_row = 1;
			break;
		case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up:
			focus_row = -page_height(vf);
			break;
		case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down:
			focus_row = page_height(vf);
			break;
		case GDK_KEY_Home: case GDK_KEY_KP_Home:
			focus_row = -VFICON(vf)->focus_row;
			focus_col = -VFICON(vf)->focus_column;
			break;
		case GDK_KEY_End: case GDK_KEY_KP_End:
			focus_row = VFICON(vf)->rows - 1 - VFICON(vf)->focus_row;
			focus_col = VFICON(vf)->columns - 1 - VFICON(vf)->focus_column;
			break;
		case GDK_KEY_space:
			fd = vficon_find_data(vf, VFICON(vf)->focus_row, VFICON(vf)->focus_column, nullptr);
			if (fd)
				{
				vf->click_fd = fd;
				if (state & GDK_CONTROL_MASK)
					{
					gint selected;

					selected = vficon_is_selected(vf, fd);
					if (selected)
						{
						vficon_unselect(vf, fd);
						}
					else
						{
						vficon_select(vf, fd);
						vficon_send_layout_select(vf, fd);
						}
					}
				else
					{
					vficon_select_none(vf);
					vficon_select(vf, fd);
					vficon_send_layout_select(vf, fd);
					}
				}
			break;
		case GDK_KEY_Menu:
			fd = vficon_find_data(vf, VFICON(vf)->focus_row, VFICON(vf)->focus_column, nullptr);
			vf->click_fd = fd;

			vficon_selection_add(vf, vf->click_fd, SELECTION_PRELIGHT, nullptr);

			vf->popup = vf_pop_menu(vf);
			break;
		default:
			stop_signal = FALSE;
			break;
		}

	if (focus_row != 0 || focus_col != 0)
		{
		FileData *new_fd;
		FileData *old_fd;

		old_fd = vficon_find_data(vf, VFICON(vf)->focus_row, VFICON(vf)->focus_column, nullptr);
		vficon_move_focus(vf, focus_row, focus_col, TRUE);
		new_fd = vficon_find_data(vf, VFICON(vf)->focus_row, VFICON(vf)->focus_column, nullptr);
		if (!g_list_find(vf->list, vf->click_fd)) vf->click_fd = old_fd ? old_fd : new_fd;

		if (new_fd != old_fd)
			{
			if (state & GDK_SHIFT_MASK)
				{
				if (!options->collections.rectangular_selection)
					{
					vficon_select_region_util(vf, old_fd, new_fd, FALSE);
					}
				else
					{
					vficon_select_region_util(vf, vf->click_fd, old_fd, FALSE);
					}
				vficon_select_region_util(vf, vf->click_fd, new_fd, TRUE);
				vficon_send_layout_select(vf, new_fd);
				}
			else if (state & GDK_CONTROL_MASK)
				{
				vf->click_fd = new_fd;
				}
			else
				{
				vf->click_fd = new_fd;
				vficon_select_none(vf);
				vficon_select(vf, new_fd);
				vficon_send_layout_select(vf, new_fd);
				}
			}
		}

	return stop_signal;
}

/*
 *-------------------------------------------------------------------
 * mouse
 *-------------------------------------------------------------------
 */

void vficon_press_cb(ViewFile *vf, const ViewFileMouseButtonEvent &event)
{
	vficon_scroll_cancel(vf);
	FileData *fd = vficon_find_data_by_coord(vf, static_cast<gint>(event.x), static_cast<gint>(event.y), nullptr);
	if (!fd) return;

	vf->click_fd = fd;
	vficon_selection_add(vf, vf->click_fd, SELECTION_PRELIGHT, nullptr);

	switch (event.button)
		{
		case GDK_BUTTON_PRIMARY:
			if (!gtk_widget_has_focus(vf->listview))
				{
				gtk_widget_grab_focus(vf->listview);
				}

			if (event.n_press == 2 && vf->layout)
				{
				if (vf->click_fd->format_class == FORMAT_CLASS_COLLECTION)
					{
					layout_set_path(vf->layout, vf->click_fd->path);
					}
				else
					{
					vficon_selection_remove(vf, vf->click_fd, SELECTION_PRELIGHT, nullptr);
					layout_image_full_screen_start(vf->layout);
					}
				}
			break;
		case GDK_BUTTON_SECONDARY:
			{
			g_autoptr(FileDataList) pane_selection = vf->layout ? layout_image_selection_list(vf->layout) : nullptr;
			if (!pane_selection && !vficon_is_selected(vf, fd))
				{
				vficon_select_none(vf);
				vficon_select_util(vf, fd, TRUE);
				vficon_set_focus(vf, fd);
				vficon_send_layout_select(vf, fd);
				}

			gint mark = vficon_mark_at_coord(vf, static_cast<gint>(event.x), static_cast<gint>(event.y));
			vf->clicked_mark = mark >= 0 ? mark + 1 : 0;
			vf->popup = vf_pop_menu(vf, event.widget, event.x, event.y);
			}
			break;
		default:
			break;
		}
}

void vficon_release_cb(ViewFile *vf, const ViewFileMouseButtonEvent &event)
{
	vficon_sync_displayed_columns(vf);
	FileData *fd = nullptr;
	gboolean was_selected;

	if (layout_handle_user_defined_mouse_buttons(vf->layout, event.button))
		{
		return;
		}

	if (static_cast<gint>(event.x) != 0 || static_cast<gint>(event.y) != 0)
		{
		fd = vficon_find_data_by_coord(vf, static_cast<gint>(event.x), static_cast<gint>(event.y), nullptr);
		}

	if (vf->click_fd)
		{
		vficon_selection_remove(vf, vf->click_fd, SELECTION_PRELIGHT, nullptr);
		}

	if (event.button == GDK_BUTTON_PRIMARY && vf->drag_started) return;

	if (!fd || vf->click_fd != fd) return;

	was_selected = vficon_is_selected(vf, fd);

	switch (event.button)
		{
		case GDK_BUTTON_PRIMARY:
			{
			vficon_set_focus(vf, fd);

			if (event.state & GDK_CONTROL_MASK)
				{
				gboolean select;

				select = !vficon_is_selected(vf, fd);
				if ((event.state & GDK_SHIFT_MASK) && VFICON(vf)->prev_selection)
					{
					vficon_select_region_util(vf, VFICON(vf)->prev_selection, fd, select);
					}
				else
					{
					vficon_select_util(vf, fd, select);
					}
				}
			else
				{
				vficon_select_none(vf);

				if ((event.state & GDK_SHIFT_MASK) && VFICON(vf)->prev_selection)
					{
					vficon_select_region_util(vf, VFICON(vf)->prev_selection, fd, TRUE);
					}
				else
					{
					vficon_select_util(vf, fd, TRUE);
					was_selected = FALSE;
					}
				}
			}
			break;
		case GDK_BUTTON_MIDDLE:
			{
			vficon_select_util(vf, fd, !vficon_is_selected(vf, fd));
			}
			break;
		default:
			break;
		}

	if (!was_selected && vficon_is_selected(vf, fd))
		{
		vficon_send_layout_select(vf, fd);
		}
}

/*
 *-------------------------------------------------------------------
 * population
 *-------------------------------------------------------------------
 */

void vficon_scroll_cancel(ViewFile *vf)
{
	if (VFICON(vf)->scroll_anchor)
		DEBUG_LOG(DebugCategory::UI, 3, "Icon viewport restoration canceled: frame=%u", VFICON(vf)->scroll_anchor->frames); // NOTRANSLATE: Scroll diagnostic.
	if (VFICON(vf)->scroll_tick_id && vf->listview)
		gtk_widget_remove_tick_callback(vf->listview, VFICON(vf)->scroll_tick_id);
	VFICON(vf)->scroll_tick_id = 0;
	delete VFICON(vf)->scroll_anchor;
	VFICON(vf)->scroll_anchor = nullptr;
}

static void vficon_scroll_changed_cb(GtkAdjustment *adjustment, gpointer)
{
	DEBUG_LOG(DebugCategory::UI, 3, "Icon vertical scroll: value=%.1f, upper=%.1f, page=%.1f", gtk_adjustment_get_value(adjustment), gtk_adjustment_get_upper(adjustment), gtk_adjustment_get_page_size(adjustment)); // NOTRANSLATE: Scroll diagnostic.
}

static void vficon_scroll_capture(ViewFile *vf)
{
	// Keep the original anchor if several refreshes arrive before allocation.
	if (VFICON(vf)->scroll_anchor || !gtk_widget_get_mapped(vf->listview)) return;
	auto anchor = std::make_unique<ViewFileIconScrollAnchor>();
	anchor->value = gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vf->scrolled)));
	std::vector<std::pair<float, float>> positions;
	for (auto *fd : vficon_thumb_visible(vf))
		{
		for (auto *child = gtk_widget_get_first_child(vf->listview); child; child = gtk_widget_get_next_sibling(child))
			{
			if (vficon_widget_file(child) != fd) continue;
			graphene_rect_t bounds;
			if (gtk_widget_compute_bounds(child, vf->scrolled, &bounds))
				{
				// Newly bound rows can overlap before their first allocation. Such
				// coordinates must not override a pending startup scroll.
				const std::pair<float, float> point{bounds.origin.x, bounds.origin.y};
				if (std::find(positions.begin(), positions.end(), point) != positions.end()) return;
				positions.push_back(point);
				anchor->owners.emplace_back(fd);
				anchor->files.emplace_back(fd, bounds.origin.y);
				}
			break;
			}
		}
	if (anchor->files.empty()) return;
	std::stable_sort(anchor->files.begin(), anchor->files.end(), [](const auto &a, const auto &b)
		{ return a.second < b.second; });
	anchor->position = vficon_index_by_fd(vf, anchor->files.front().first);
	DEBUG_LOG(DebugCategory::UI, 3, "Icon viewport captured: position=%d, offset=%.1f, rows=%zu", anchor->position, anchor->files.front().second, anchor->files.size()); // NOTRANSLATE: Scroll diagnostic.
	VFICON(vf)->scroll_anchor = anchor.release();
}

static gboolean vficon_scroll_restore(GtkWidget *, GdkFrameClock *, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	auto &anchor = *VFICON(vf)->scroll_anchor;
	// Tick callbacks run before allocation; let the model change allocate first.
	if (anchor.frames++ == 0) return G_SOURCE_CONTINUE;
	FileData *file = nullptr;
	float offset = 0;
	for (const auto &candidate : anchor.files)
		{
		if (g_list_find(vf->list, static_cast<FileData *>(candidate.first)))
			{
			file = candidate.first;
			offset = candidate.second;
			break;
			}
		}
	if (!file) file = vf_index_get_data(vf, std::min(anchor.position, static_cast<gint>(vf_count(vf)) - 1));
	auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vf->scrolled));
	if (file && anchor.frames >= 3 && anchor.frames <= 8 &&
	    anchor.value > 1 && gtk_adjustment_get_value(adjustment) < 1)
		{
		// GTK can reset its internal anchor to the top after the first measurement.
		// Revalidate that case without disturbing normal compensation for insertions.
		anchor.stable_frames = 0;
		auto *scroll = gtk_scroll_info_new();
		gtk_scroll_info_set_enable_horizontal(scroll, FALSE);
		gtk_grid_view_scroll_to(GTK_GRID_VIEW(vf->listview), vficon_index_by_fd(vf, file), GTK_LIST_SCROLL_NONE, scroll);
		return G_SOURCE_CONTINUE;
		}
	bool finished = !file || anchor.frames > 8;
	bool found = false;
	if (!finished)
		{
		for (auto *child = gtk_widget_get_first_child(vf->listview); child; child = gtk_widget_get_next_sibling(child))
			{
			if (vficon_widget_file(child) != file) continue;
			graphene_rect_t bounds;
			if (!gtk_widget_compute_bounds(child, vf->scrolled, &bounds)) break;
			found = true;
			const double before = gtk_adjustment_get_value(adjustment);
			const double delta = bounds.origin.y - offset;
			DEBUG_LOG(DebugCategory::UI, 3, "Icon viewport restore: frame=%u, position=%d, value=%.1f, delta=%.1f", anchor.frames, vficon_index_by_fd(vf, file), before, delta); // NOTRANSLATE: Scroll diagnostic.
			gtk_adjustment_set_value(adjustment, before + delta);
			const bool settled = std::abs(delta) < 1 || std::abs(gtk_adjustment_get_value(adjustment) - before) < 1;
			// A tick runs before allocation. A matching offset on frame 2 can still
			// be the old allocation, before GTK moves the viewport for the new model.
			anchor.stable_frames = settled && anchor.frames >= 3 ? anchor.stable_frames + 1 : 0;
			finished = anchor.stable_frames >= 2;
			break;
			}
		if (!found)
			{
			anchor.stable_frames = 0;
			auto *scroll = gtk_scroll_info_new();
			gtk_scroll_info_set_enable_horizontal(scroll, FALSE);
			gtk_grid_view_scroll_to(GTK_GRID_VIEW(vf->listview), vficon_index_by_fd(vf, file), GTK_LIST_SCROLL_NONE, scroll);
			}
		}
	if (!finished) return G_SOURCE_CONTINUE;
	VFICON(vf)->scroll_tick_id = 0;
	delete VFICON(vf)->scroll_anchor;
	VFICON(vf)->scroll_anchor = nullptr;
	return G_SOURCE_REMOVE;
}

static void vficon_populate(ViewFile *vf, gboolean resize, gboolean keep_position)
{
	vficon_verify_selections(vf);
	if (keep_position) vficon_scroll_capture(vf);
	else vficon_scroll_cancel(vf);

	// Retain matching items. A pixel or metadata update must not reset GTK's
	// model, selection machinery, and internal scroll anchor.
	g_autoptr(GPtrArray) previous = g_ptr_array_new_with_free_func(g_object_unref);
	std::unordered_map<FileData *, gpointer> by_file;
	const guint count = g_list_model_get_n_items(G_LIST_MODEL(VFICON(vf)->store));
	for (guint i = 0; i < count; ++i)
		{
		auto *item = static_cast<ViewFileIconItem *>(g_list_model_get_item(G_LIST_MODEL(VFICON(vf)->store), i));
		g_ptr_array_add(previous, item);
		by_file.emplace(item->fd, item);
		}
	g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func(g_object_unref);
	for (GList *work = vf->list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		const auto existing = by_file.find(fd);
		g_ptr_array_add(items, existing == by_file.end() ? view_file_icon_item_new(fd) : g_object_ref(existing->second));
		}
	guint first = 0;
	while (first < count && first < items->len && previous->pdata[first] == items->pdata[first]) ++first;
	guint tail = 0;
	while (tail < count - first && tail < items->len - first &&
	       previous->pdata[count - tail - 1] == items->pdata[items->len - tail - 1]) ++tail;
	if (first + tail != count || first + tail != items->len)
		g_list_store_splice(VFICON(vf)->store, first, count - first - tail,
		                    items->len > first ? items->pdata + first : nullptr, items->len - first - tail);
	if (resize) gtk_grid_view_set_max_columns(GTK_GRID_VIEW(vf->listview), VFICON(vf)->columns);
	VFICON(vf)->rows = VFICON(vf)->columns > 0 ?
		(items->len + VFICON(vf)->columns - 1) / VFICON(vf)->columns : 0;

	for (auto *child = gtk_widget_get_first_child(vf->listview); child; child = gtk_widget_get_next_sibling(child))
		{
		const auto item = by_file.find(vficon_widget_file(child));
		if (item != by_file.end()) g_signal_emit(item->second, view_file_icon_item_signals[VIEW_FILE_ICON_ITEM_CHANGED], 0);
		}
	if (VFICON(vf)->scroll_anchor && !VFICON(vf)->scroll_tick_id)
		VFICON(vf)->scroll_tick_id = gtk_widget_add_tick_callback(vf->listview, vficon_scroll_restore, vf, nullptr);
	if (!keep_position)
		gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vf->scrolled)), 0.0);
	vf_send_update(vf);
	vf_thumb_update(vf);
	vf_star_update(vf);
}

static void vficon_populate_at_new_size(ViewFile *vf, gint w, gint, gboolean force, gboolean keep_position)
{
	gint new_cols;
	gint thumb_width;

	thumb_width = vficon_get_icon_width(vf);

	new_cols = w / (thumb_width + (THUMB_BORDER_PADDING * 6));
	new_cols = std::clamp(new_cols, 1, VFICON_MAX_COLUMNS);

	if (!force && new_cols == VFICON(vf)->columns) return;

	VFICON(vf)->columns = new_cols;

	vficon_populate(vf, TRUE, keep_position);

	DEBUG_LOG(DebugCategory::UI, 4, "col tab pop cols=%d rows=%d", VFICON(vf)->columns, VFICON(vf)->rows); // NOTRANSLATE: Diagnostic message.
}

static gint vficon_viewport_width(ViewFile *vf)
{
	GtkAdjustment *hadjustment = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(vf->scrolled));
	const gint page_width = static_cast<gint>(gtk_adjustment_get_page_size(hadjustment));

	if (page_width > 0) return page_width;

	const gint scrolled_width = gtk_widget_get_width(vf->scrolled);
	if (scrolled_width > 0) return scrolled_width;

	return gtk_widget_get_width(vf->listview);
}

static gboolean vficon_resize_idle_cb(gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	VFICON(vf)->resize_idle_id = 0;
	const gint width = vficon_viewport_width(vf);
	if (width <= 0) return G_SOURCE_REMOVE;

	const gint columns = std::clamp(width / (vficon_get_icon_width(vf) + (THUMB_BORDER_PADDING * 6)), 1, VFICON_MAX_COLUMNS);
	if (columns != VFICON(vf)->columns)
		{
		VFICON(vf)->columns = columns;
		VFICON(vf)->rows = (g_list_length(vf->list) + columns - 1) / columns;
		gtk_grid_view_set_max_columns(GTK_GRID_VIEW(vf->listview), columns);
		vficon_set_focus(vf, VFICON(vf)->focus_fd, FALSE);
		}
	gtk_widget_queue_draw(vf->listview);
	return G_SOURCE_REMOVE;
}

static void vficon_sized_cb(GObject *, GParamSpec *, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	// Adjustment notifications run during allocation; leave the model and bound items intact.
	if (!VFICON(vf)->resize_idle_id)
		VFICON(vf)->resize_idle_id = g_idle_add(vficon_resize_idle_cb, vf);
}

/*
 *-----------------------------------------------------------------------------
 * misc
 *-----------------------------------------------------------------------------
 */

void vficon_sort_set(ViewFile *vf, FileData::FileList::SortSettings settings)
{
	if (vf->sort == settings) return;

	vf->sort = settings;

	if (!vf->list) return;

	vficon_refresh(vf);
}

/*
 *-----------------------------------------------------------------------------
 * thumb updates
 *-----------------------------------------------------------------------------
 */

void vficon_thumb_progress_count(const GList *list, gint &count, gint &done)
{
	for (const GList *work = list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);

		if (fd->thumb_pixbuf) done++;
		count++;
		}
}

void vficon_read_metadata_progress_count(const GList *list, gint &count, gint &done)
{
	for (const GList *work = list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);

		if (fd->metadata_in_idle_loaded) done++;
		count++;
		}
}

void vficon_set_thumb_fd(ViewFile *vf, FileData *fd)
{
	const gint indexed = vf_thumbnail_position(vf, fd);
	const gint position = indexed >= 0 ? indexed : g_list_index(vf->list, fd);
	if (position < 0 || static_cast<guint>(position) >= g_list_model_get_n_items(G_LIST_MODEL(VFICON(vf)->store))) return;
	auto *item = static_cast<ViewFileIconItem *>(g_list_model_get_item(G_LIST_MODEL(VFICON(vf)->store), position));
	g_signal_emit(item, view_file_icon_item_signals[VIEW_FILE_ICON_ITEM_CHANGED], 0);
	g_object_unref(item);
}

std::vector<FileData *> vficon_thumb_visible(ViewFile *vf)
{
	std::vector<FileData *> files;
	const int height = gtk_widget_get_height(vf->scrolled);
	const int width = gtk_widget_get_width(vf->scrolled);
	for (auto *child = gtk_widget_get_first_child(vf->listview); child; child = gtk_widget_get_next_sibling(child))
		{
		auto *fd = vficon_widget_file(child);
		if (!fd || !gtk_widget_get_mapped(child)) continue;
		graphene_rect_t bounds;
		if (gtk_widget_compute_bounds(child, vf->scrolled, &bounds) &&
		    bounds.origin.y < height && bounds.origin.y + bounds.size.height > 0 &&
		    bounds.origin.x < width && bounds.origin.x + bounds.size.width > 0)
			files.push_back(fd);
		}
	return files;
}

void vficon_set_star_fd(ViewFile *vf, FileData *fd)
{
	vficon_set_thumb_fd(vf, fd);
}

FileData *vficon_star_next_fd(ViewFile *vf)
{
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

/*
 *-----------------------------------------------------------------------------
 * row stuff
 *-----------------------------------------------------------------------------
 */

gint vficon_index_by_fd(const ViewFile *vf, const FileData *fd)
{
	if (!fd) return -1;

	return g_list_index(vf->list, fd);
}

/*
 *-----------------------------------------------------------------------------
 *
 *-----------------------------------------------------------------------------
 */

static gboolean vficon_refresh_real(ViewFile *vf, gboolean keep_position)
{
	DEBUG_LOG(DebugCategory::UI, 3, "Icon refresh: keep_position=%d, focus=%d", keep_position, vficon_index_by_fd(vf, VFICON(vf)->focus_fd)); // NOTRANSLATE: Scroll diagnostic.
	if (keep_position) vficon_scroll_capture(vf);
	const gboolean refreshing = VFICON(vf)->refreshing;
	VFICON(vf)->refreshing = keep_position;
	gboolean ret = TRUE;
	GList *work;
	GList *new_work;
	FileData *first_selected = nullptr;
	FileData *replacement = nullptr; // Borrowed from the old and new lists until refresh completes.
	GList *new_filelist = nullptr;
	GList *new_fd_list = nullptr;
	GList *old_selected = nullptr;
	g_autoptr(GHashTable) was_selected = vficon_selection_get_set(vf);

	if (vf->dir_fd || vf->collection)
		{
		ret = vf_read_source(vf, &new_filelist);
		new_filelist = file_data_filter_marks_list(new_filelist, vf_marks_get_filter(vf));

		g_autoptr(GRegex) filter = vf_file_filter_get_filter(vf);
		new_filelist = g_list_first(new_filelist);
		new_filelist = file_data_filter_file_filter_list(new_filelist, filter);

		new_filelist = g_list_first(new_filelist);
		new_filelist = file_data_filter_class_list(new_filelist, vf_class_get_filter(vf));

		new_filelist = g_list_first(new_filelist);
		new_filelist = file_data_filter_rating_list(new_filelist, options->rating_filter);
		new_filelist = color_label_filter(new_filelist, vf->color_label_filter);
		}

	new_filelist = vf_filelist_sort(vf, new_filelist);

	if (VFICON(vf)->selection)
		{
		old_selected = g_list_copy(VFICON(vf)->selection);
		first_selected = static_cast<FileData *>(VFICON(vf)->selection->data);
		replacement = vficon_find_replacement(vf->list, new_filelist, first_selected);
		file_data_ref(first_selected);
		g_list_free(VFICON(vf)->selection);
		VFICON(vf)->selection = nullptr;
		}

	// Find the replacement in the displayed order before re-sorting changed FileDatas.
	vf->list = vf_filelist_sort(vf, vf->list); /* the list might not be sorted if there were renames */

	/* iterate old list and new list, looking for differences */
	work = vf->list;
	new_work = new_filelist;
	while (work || new_work)
		{
		FileData *fd = nullptr;
		FileData *new_fd = nullptr;
		gint match;

		if (work && new_work)
			{
			fd = static_cast<FileData *>(work->data);
			new_fd = static_cast<FileData *>(new_work->data);

			if (fd == new_fd)
				{
				/* not changed, go to next */
				work = work->next;
				new_work = new_work->next;
				if (g_hash_table_contains(was_selected, fd))
					{
					VFICON(vf)->selection = g_list_prepend(VFICON(vf)->selection, fd);
					}
				continue;
				}

			match = vf_filelist_compare(vf, fd, new_fd);
			if (match == 0) g_warning("multiple fd for the same path");
			}
		else if (work)
			{
			/* old item was deleted */
			fd = static_cast<FileData *>(work->data);
			match = -1;
			}
		else
			{
			/* new item was added */
			new_fd = static_cast<FileData *>(new_work->data);
			match = 1;
			}

		if (match < 0)
			{
			/* file no longer exists, delete from vf->list */
			GList *to_delete = work;
			work = work->next;
			if (fd == VFICON(vf)->prev_selection) VFICON(vf)->prev_selection = nullptr;
			if (fd == vf->click_fd) vf->click_fd = nullptr;
			file_data_unref(fd);
			vf->list = g_list_delete_link(vf->list, to_delete);
			}
		else
			{
			/* new file, add to vf->list */
			file_data_ref(new_fd);
			new_fd->selected = SELECTION_NONE;
			if (work)
				{
				vf->list = g_list_insert_before(vf->list, work, new_fd);
				}
			else
				{
				/* it is faster to append all new entries together later */
				new_fd_list = g_list_prepend(new_fd_list, new_fd);
				}

			new_work = new_work->next;
			}
		}

	if (new_fd_list)
		{
		vf->list = g_list_concat(vf->list, g_list_reverse(new_fd_list));
		}

	VFICON(vf)->selection = g_list_reverse(VFICON(vf)->selection);

	/* Preserve the original selection order */
	if (old_selected)
		{
		GList *reversed_old_selected;

		reversed_old_selected = g_list_reverse(old_selected);
		for (old_selected = reversed_old_selected; old_selected; old_selected = old_selected->next)
			{
			GList *tmp = g_list_find(VFICON(vf)->selection, old_selected->data);
			if (tmp)
				{
				VFICON(vf)->selection = g_list_remove_link(VFICON(vf)->selection, tmp);
				VFICON(vf)->selection = g_list_concat(tmp, VFICON(vf)->selection);
				}
			}
		g_list_free(reversed_old_selected);
		}

	file_data_list_free(new_filelist);

	vficon_populate_at_new_size(vf, vficon_viewport_width(vf), gtk_widget_get_height(vf->scrolled), TRUE, keep_position);

	if (first_selected && !VFICON(vf)->selection)
		{
		/* all selected files disappeared */
		if (replacement)
			{
			vficon_select(vf, replacement);
			vficon_send_layout_select(vf, replacement);
			}
		}

	/* Refresh can remove the keyboard range anchor or move the focused row. */
	FileData *focus = VFICON(vf)->focus_fd;
	if (!g_list_find(vf->list, focus))
		{
		focus = static_cast<FileData *>(VFICON(vf)->selection ? VFICON(vf)->selection->data :
		                                vf->list ? vf->list->data : nullptr);
		}
	vficon_set_focus(vf, focus, FALSE);
	if (!g_list_find(vf->list, vf->click_fd)) vf->click_fd = focus;
	file_data_unref(first_selected);

	VFICON(vf)->refreshing = refreshing;
	return ret;
}

gboolean vficon_refresh(ViewFile *vf)
{
	return vficon_refresh_real(vf, TRUE);
}

/*
 *-----------------------------------------------------------------------------
 * draw, etc.
 *-----------------------------------------------------------------------------
 */

static void vficon_mark_toggled_cb(GtkCheckButton *button, gpointer)
{
	auto *fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(button), "view-file-fd"));
	if (!fd) return;
	const guint mark = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "view-file-mark"));
	const gboolean active = gtk_check_button_get_active(button);
	if (active != file_data_get_mark(fd, mark)) file_data_set_mark(fd, mark, active);
}

/**
 * @brief Creates the paintable showing a thumbnail at its logical size
 *
 * Thumbnails loaded for a high resolution display have more pixels than
 * the configured thumbnail size; they are shown fitted into that size
 * instead of enlarged. Smaller images keep their size.
 */
static GdkPaintable *vficon_thumb_paintable(GdkPixbuf *pixbuf)
{
	if (!pixbuf) return nullptr;

	const gint pixbuf_width = gdk_pixbuf_get_width(pixbuf);
	const gint pixbuf_height = gdk_pixbuf_get_height(pixbuf);
	gint width = pixbuf_width;
	gint height = pixbuf_height;
	if (pixbuf_width > options->thumbnails.size.width || pixbuf_height > options->thumbnails.size.height)
		{
		pixbuf_scale_aspect(options->thumbnails.size.width, options->thumbnails.size.height,
		                    pixbuf_width, pixbuf_height, width, height);
		}

	return pixbuf_to_sized_paintable(pixbuf, width, height);
}

static void vficon_item_update(ViewFileIconItem *item, GtkWidget *child)
{
	auto *vf = static_cast<ViewFile *>(g_object_get_data(G_OBJECT(child), VIEW_FILE_ICON_DATA_KEY));
	FileData *fd = item->fd;
	auto *color_label = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(child), "view-file-color-label"));
	color_label_widget_update(color_label, fd);
	g_object_set_data(G_OBJECT(child), "view-file-fd", fd);
	gtk_widget_set_size_request(child, vficon_get_icon_width(vf), -1);
	gtk_widget_set_tooltip_text(child, VFICON(vf)->show_text ? nullptr : fd->name);

	auto *picture = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(child), "view-file-picture"));
	g_autoptr(GdkPaintable) thumb = vficon_thumb_paintable(fd->thumb_pixbuf);
	gtk_picture_set_paintable(GTK_PICTURE(picture), thumb);
	gtk_widget_set_size_request(picture, vficon_get_icon_width(vf), options->thumbnails.size.height);

	g_autoptr(GString) name_sidecars = g_string_new(nullptr);

	if (VFICON(vf)->show_text)
		{
		if (islink(fd->path))
			{
			name_sidecars = g_string_append(name_sidecars, GQ_LINK_STR);
			}

		name_sidecars = g_string_append(name_sidecars, fd->name);

		if (fd->sidecar_files)
			{
			g_autofree gchar *sidecars = file_data_sc_list_to_string(fd);
			g_string_append_printf(name_sidecars, " %s", sidecars);
			}
		else if (fd->disable_grouping)
			{
			name_sidecars = g_string_append(name_sidecars, _(" [NO GROUPING]"));
			}
		}

	if (options->show_star_rating)
		{
		if (name_sidecars->len > 0)
			{
			name_sidecars = g_string_append_c(name_sidecars, '\n');
			}

		g_autofree gchar *star_rating = (fd->rating != STAR_RATING_NOT_READ) ? convert_rating_to_stars(fd->rating) : nullptr;
		if (star_rating)
			{
			name_sidecars = g_string_append(name_sidecars, star_rating);
			}
		}

	if (vf->collection && options->show_collection_infotext)
		{
		const gchar *infotext = collection_get_info_text(vf->collection, fd);
		if (infotext && *infotext)
			{
			if (name_sidecars->len > 0)
				{
				name_sidecars = g_string_append_c(name_sidecars, '\n');
				}
			name_sidecars = g_string_append(name_sidecars, infotext);
			}
		}

	auto *label = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(child), "view-file-label"));
	gtk_widget_set_size_request(label, vficon_get_icon_width(vf), -1);
	gtk_label_set_max_width_chars(GTK_LABEL(label), std::max(vficon_get_icon_width(vf) / 8, 1));
	gtk_label_set_text(GTK_LABEL(label), name_sidecars->str);
	gtk_widget_set_visible(label, name_sidecars->len > 0);

	auto *marks = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(child), "view-file-marks"));
	gtk_widget_set_visible(marks, vf->marks_enabled);
	for (GtkWidget *button = gtk_widget_get_first_child(marks); button; button = gtk_widget_get_next_sibling(button))
		{
		const guint mark = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "view-file-mark"));
		g_object_set_data(G_OBJECT(button), "view-file-fd", fd);
		g_signal_handlers_block_by_func(button, (gpointer)vficon_mark_toggled_cb, nullptr);
		gtk_check_button_set_active(GTK_CHECK_BUTTON(button), vf_mark_get_for_display(vf, fd, mark));
		g_signal_handlers_unblock_by_func(button, (gpointer)vficon_mark_toggled_cb, nullptr);
		}

	gtk_widget_remove_css_class(child, "view-file-grid-selected");
	gtk_widget_remove_css_class(child, "view-file-grid-prelight");
	gtk_widget_remove_css_class(child, "view-file-grid-focus");
	if (vficon_is_selected(vf, fd)) gtk_widget_add_css_class(child, "view-file-grid-selected");
	if (fd->selected & SELECTION_PRELIGHT) gtk_widget_add_css_class(child, "view-file-grid-prelight");
	auto *focus = static_cast<GtkEventControllerFocus *>(g_object_get_data(G_OBJECT(vf->listview), "view-file-focus-controller"));
	if (VFICON(vf)->focus_fd == fd && focus && gtk_event_controller_focus_contains_focus(focus))
		gtk_widget_add_css_class(child, "view-file-grid-focus");
}

static void vficon_focus_changed_cb(GObject *, GParamSpec *, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	for (guint position = 0; position < g_list_model_get_n_items(G_LIST_MODEL(VFICON(vf)->store)); position++)
		{
		auto *item = static_cast<ViewFileIconItem *>(g_list_model_get_item(G_LIST_MODEL(VFICON(vf)->store), position));
		g_signal_emit(item, view_file_icon_item_signals[VIEW_FILE_ICON_ITEM_CHANGED], 0);
		g_object_unref(item);
		}
}

static void vficon_factory_setup(GtkSignalListItemFactory *, GtkListItem *list_item, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, THUMB_BORDER_PADDING);
	gtk_widget_add_css_class(box, "view-file-grid-item");
	gtk_widget_set_size_request(box, vficon_get_icon_width(vf), -1);
	gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_start(box, THUMB_BORDER_PADDING * 2);
	gtk_widget_set_margin_end(box, THUMB_BORDER_PADDING * 2);
	gtk_widget_set_margin_top(box, THUMB_BORDER_PADDING);
	gtk_widget_set_margin_bottom(box, THUMB_BORDER_PADDING);
	g_object_set_data(G_OBJECT(box), VIEW_FILE_ICON_DATA_KEY, vf);

	GtkWidget *picture = gtk_picture_new();
	gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
	GtkWidget *overlay = gtk_overlay_new();
	gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);
	gtk_box_append(GTK_BOX(box), overlay);
	GtkWidget *color_label = gtk_label_new(nullptr);
	gtk_widget_set_size_request(color_label, -1, 14);
	gtk_widget_set_halign(color_label, GTK_ALIGN_END);
	gtk_widget_set_valign(color_label, GTK_ALIGN_START);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), color_label);
	g_object_set_data(G_OBJECT(box), "view-file-color-label", color_label);
	GtkWidget *label = gtk_label_new(nullptr);
	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
	gtk_box_append(GTK_BOX(box), label);
	GtkWidget *marks = gtk_grid_new();
	gtk_widget_set_halign(marks, GTK_ALIGN_CENTER);
	for (guint mark = 0; mark < FILEDATA_MARKS_SIZE; mark++)
		{
		GtkWidget *button = gtk_check_button_new();
		gtk_widget_add_css_class(button, "marks-filter-button");
		g_object_set_data(G_OBJECT(button), "view-file-mark", GUINT_TO_POINTER(mark));
		g_signal_connect(button, "toggled", G_CALLBACK(vficon_mark_toggled_cb), nullptr);
		gtk_grid_attach(GTK_GRID(marks), button, mark % 5, mark / 5, 1, 1);
		}
	gtk_box_append(GTK_BOX(box), marks);

	g_object_set_data(G_OBJECT(box), "view-file-picture", picture);
	g_object_set_data(G_OBJECT(box), "view-file-label", label);
	g_object_set_data(G_OBJECT(box), "view-file-marks", marks);
	gtk_list_item_set_child(list_item, box);
}

static void vficon_factory_bind(GtkSignalListItemFactory *, GtkListItem *list_item, gpointer)
{
	auto *item = static_cast<ViewFileIconItem *>(gtk_list_item_get_item(list_item));
	GtkWidget *child = gtk_list_item_get_child(list_item);
	const gulong handler_id = g_signal_connect(item, "changed", G_CALLBACK(vficon_item_update), child);
	g_object_set_data(G_OBJECT(list_item), "view-file-changed-handler", GSIZE_TO_POINTER(handler_id));
	vficon_item_update(item, child);
	vf_thumbnail_schedule(static_cast<ViewFile *>(g_object_get_data(G_OBJECT(child), VIEW_FILE_ICON_DATA_KEY)));
}

static void vficon_factory_unbind(GtkSignalListItemFactory *, GtkListItem *list_item, gpointer)
{
	auto *item = static_cast<ViewFileIconItem *>(gtk_list_item_get_item(list_item));
	const gulong handler_id = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(list_item), "view-file-changed-handler"));
	if (item && handler_id) g_signal_handler_disconnect(item, handler_id);
	g_object_set_data(G_OBJECT(list_item), "view-file-changed-handler", nullptr);
	GtkWidget *child = gtk_list_item_get_child(list_item);
	g_object_set_data(G_OBJECT(child), "view-file-fd", nullptr);
	auto *picture = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(child), "view-file-picture"));
	gtk_picture_set_paintable(GTK_PICTURE(picture), nullptr);
}

/*
 *-----------------------------------------------------------------------------
 * base
 *-----------------------------------------------------------------------------
 */

gboolean vficon_set_fd(ViewFile *vf, FileData *dir_fd)
{
	gboolean ret;

	if (!dir_fd) return FALSE;
	if (vf->dir_fd == dir_fd) return TRUE;

	file_data_unref(vf->dir_fd);
	vf->dir_fd = file_data_ref(dir_fd);

	g_list_free(VFICON(vf)->selection);
	VFICON(vf)->selection = nullptr;

	g_list_free(vf->list);
	vf->list = nullptr;

	/* NOTE: populate will clear the store for us */
	ret = vficon_refresh_real(vf, FALSE);

	VFICON(vf)->focus_fd = nullptr;
	vficon_move_focus(vf, 0, 0, FALSE);

	return ret;
}

void vficon_destroy_cb(ViewFile *vf)
{
	vficon_scroll_cancel(vf);
	g_clear_handle_id(&VFICON(vf)->resize_idle_id, g_source_remove);
	g_signal_handlers_disconnect_by_data(VFICON(vf)->resize_adjustment, vf);
	g_clear_object(&VFICON(vf)->resize_adjustment);
	vf_refresh_idle_cancel(vf);

	file_data_unregister_notify_func(vf_notify_cb, vf);

	vf_thumb_cleanup(vf);
	vf_star_cleanup(vf);

	g_list_free(vf->list);
	g_list_free(VFICON(vf)->selection);
	g_clear_object(&VFICON(vf)->store);
}

ViewFile *vficon_new(ViewFile *vf)
{
	vf->info = g_new0(ViewFileInfoIcon, 1);

	VFICON(vf)->show_text = options->show_icon_names;
	VFICON(vf)->columns = 1;
	VFICON(vf)->store = g_list_store_new(view_file_icon_item_get_type());
	GtkNoSelection *selection = gtk_no_selection_new(G_LIST_MODEL(g_object_ref(VFICON(vf)->store)));
	GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
	g_signal_connect(factory, "setup", G_CALLBACK(vficon_factory_setup), vf);
	g_signal_connect(factory, "bind", G_CALLBACK(vficon_factory_bind), nullptr);
	g_signal_connect(factory, "unbind", G_CALLBACK(vficon_factory_unbind), nullptr);
	vf->listview = gtk_grid_view_new(GTK_SELECTION_MODEL(selection), factory);
	g_signal_connect_object(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vf->scrolled)),
	                        "value-changed", G_CALLBACK(vficon_scroll_changed_cb), vf->listview, G_CONNECT_DEFAULT);
	auto *scroll_controller = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
	gtk_event_controller_set_propagation_phase(scroll_controller, GTK_PHASE_CAPTURE);
	g_signal_connect(scroll_controller, "scroll", G_CALLBACK(+[](GtkEventControllerScroll *, gdouble, gdouble, gpointer data) -> gboolean
		{ vficon_scroll_cancel(static_cast<ViewFile *>(data)); return FALSE; }), vf);
	gtk_widget_add_controller(vf->scrolled, scroll_controller);
	auto *press_controller = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(press_controller), 0);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(press_controller), GTK_PHASE_CAPTURE);
	g_signal_connect(press_controller, "pressed", G_CALLBACK(+[](GtkGestureClick *, gint, gdouble, gdouble, gpointer data)
		{ vficon_scroll_cancel(static_cast<ViewFile *>(data)); }), vf);
	gtk_widget_add_controller(vf->scrolled, GTK_EVENT_CONTROLLER(press_controller));
	gtk_grid_view_set_single_click_activate(GTK_GRID_VIEW(vf->listview), FALSE);
	gtk_grid_view_set_min_columns(GTK_GRID_VIEW(vf->listview), 1);
	gtk_grid_view_set_max_columns(GTK_GRID_VIEW(vf->listview), 1);
	GtkEventController *focus_controller = gtk_event_controller_focus_new();
	g_object_set_data(G_OBJECT(vf->listview), "view-file-focus-controller", focus_controller);
	g_signal_connect(focus_controller, "notify::contains-focus", G_CALLBACK(vficon_focus_changed_cb), vf);
	gtk_widget_add_controller(vf->listview, focus_controller);

	VFICON(vf)->resize_adjustment = GTK_ADJUSTMENT(g_object_ref(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(vf->scrolled))));
	g_signal_connect(VFICON(vf)->resize_adjustment, "notify::page-size",
			 G_CALLBACK(vficon_sized_cb), vf);

	/* force VFICON(vf)->columns to be at least 1 (sane) - this will be corrected in the size_cb */
	vficon_populate_at_new_size(vf, 1, 1, FALSE);

	file_data_register_notify_func(vf_notify_cb, vf, NOTIFY_PRIORITY_MEDIUM);

	return vf;
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
