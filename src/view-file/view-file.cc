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

#include "view-file.h"

#include <memory>

#include <gdk/gdk.h>
#include <glib-object.h>

#include "accelerators.h"
#include "actions.h"
#include "cache.h"
#include "collect-dlg.h"
#include "collect-io.h"
#include "collect.h"
#include "color-label.h"
#include "compat.h"
#include "dnd.h"
#include "dupe.h"
#include "filedata.h"
#include "filefilter.h"
#include "history-list.h"
#include "image-load.h"
#include "image.h"
#include "img-view.h"
#include "intl.h"
#include "layout-image.h"
#include "layout.h"
#include "main-defines.h"
#include "main.h"
#include "menu.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "pixbuf-util.h"
#include "sort-type.h"
#include "thumb.h"
#include "trash.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-utildlg.h"
#include "utilops.h"
#include "view-dir.h"
#include "view-file/view-file-icon.h"
#include "view-file/view-file-list.h"
#include "view-file/view-file-thumbnail.h"
#include "window.h"

namespace
{

constexpr auto VIEW_FILE_DATA_KEY = "view-file";

} // namespace

/*
 *-----------------------------------------------------------------------------
 * signals
 *-----------------------------------------------------------------------------
 */

void vf_send_update(ViewFile *vf)
{
	if (vf->func_status) vf->func_status(vf, vf->data_status);
}

/*
 *-----------------------------------------------------------------------------
 * misc
 *-----------------------------------------------------------------------------
 */

void vf_sort_set(ViewFile *vf, FileData::FileList::SortSettings settings)
{
	if (vf->layout && vf->layout->image) image_prebuffer_set(vf->layout->image, nullptr);
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_sort_set(vf, settings); break;
	case FILEVIEW_ICON: vficon_sort_set(vf, settings); break;
	}
}

/*
 *-----------------------------------------------------------------------------
 * row stuff
 *-----------------------------------------------------------------------------
 */

FileData *vf_index_get_data(ViewFile *vf, gint row)
{
	return static_cast<FileData *>(g_list_nth_data(vf->list, row));
}

gint vf_index_by_fd(ViewFile *vf, FileData *fd)
{
	gint ret;

	switch (vf->type)
	{
	case FILEVIEW_LIST: ret = vflist_index_by_fd(vf, fd); break;
	case FILEVIEW_ICON: ret = vficon_index_by_fd(vf, fd); break;
	default: ret = 0;
	}

	return ret;
}

guint vf_count(ViewFile *vf, gint64 *bytes)
{
	if (bytes)
		{
		gint64 b = 0;
		GList *work;

		work = vf->list;
		while (work)
			{
			auto fd = static_cast<FileData *>(work->data);
			work = work->next;

			b += fd->size;
			}

		*bytes = b;
		}

	return g_list_length(vf->list);
}

GList *vf_get_list(ViewFile *vf)
{
	return filelist_copy(vf->list);
}

/*
 *-------------------------------------------------------------------
 * keyboard
 *-------------------------------------------------------------------
 */

static gboolean vf_press_key_common(ViewFile *vf, GtkWidget *widget, guint keyval, GdkModifierType state)
{
	switch (vf->type)
		{
		case FILEVIEW_LIST:
			return vflist_press_key_cb(vf, widget, keyval, state);

		case FILEVIEW_ICON:
			return vficon_press_key_cb(vf, widget, keyval, state);

		default:
			return FALSE;
		}
}

static gboolean vf_press_key_cb(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	GtkWidget *widget = vf->listview;
	if (vf->type == FILEVIEW_ICON)
		{
		GtkRoot *root = gtk_widget_get_root(widget);
		GtkWidget *focus = root ? gtk_root_get_focus(root) : nullptr;
		if (focus && (GTK_IS_CHECK_BUTTON(focus) || gtk_widget_get_ancestor(focus, GTK_TYPE_CHECK_BUTTON))) return FALSE;
		}

	return vf_press_key_common(vf, widget, keyval, state);
}

/*
 *-------------------------------------------------------------------
 * mouse
 *-------------------------------------------------------------------
 */

static bool vf_is_selected(const ViewFile *vf, const FileData *fd);

static void vf_press_cb(ViewFile *vf, const ViewFileMouseButtonEvent &event)
{
	const gint64 press_time = g_get_monotonic_time();
	/* GtkDragSource immediately starts a second press sequence when it takes
	 * over from GtkGestureClick. Preserve the selection across that handoff. */
	const gboolean drag_takeover = press_time - vf->last_press_time <= 50 * G_TIME_SPAN_MILLISECOND;
	if (!drag_takeover)
		{
		file_data_list_free(vf->drag_selection);
		vf->drag_selection = nullptr;
		}
	else if (vf->drag_selection)
		{
		vf_select_none(vf);
		vf_select_list(vf, vf->drag_selection);
		}
	vf->last_press_time = press_time;
	vf->drag_started = FALSE;
	vf->preserve_selection = FALSE;

	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_press_cb(vf, event); break;
	case FILEVIEW_ICON: vficon_press_cb(vf, event); break;
	default: break;
	}

	if (!vf->drag_selection && vf->click_fd && vf_is_selected(vf, vf->click_fd) &&
	    vf_selection_count(vf, nullptr) > 1)
		{
		vf->drag_selection = vf_selection_get_list(vf);
		}
}

static void vf_release_cb(ViewFile *vf, const ViewFileMouseButtonEvent &event)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_release_cb(vf, event); break;
	case FILEVIEW_ICON: vficon_release_cb(vf, event); break;
	default: break;
	}
}


/*
 *-----------------------------------------------------------------------------
 * selections
 *-----------------------------------------------------------------------------
 */

static bool vf_is_selected(const ViewFile *vf, const FileData *fd)
{
	switch (vf->type)
		{
		case FILEVIEW_LIST: return vflist_is_selected(vf, fd);
		case FILEVIEW_ICON: return vficon_is_selected(vf, fd);
		}

	return false;
}

guint vf_selection_count(ViewFile *vf, gint64 *bytes)
{
	guint ret;

	switch (vf->type)
	{
	case FILEVIEW_LIST: ret = vflist_selection_count(vf, bytes); break;
	case FILEVIEW_ICON: ret = vficon_selection_count(vf, bytes); break;
	default: ret = 0;
	}

	return ret;
}

GList *vf_selection_get_list(ViewFile *vf)
{
	GList *ret;

	switch (vf->type)
	{
	case FILEVIEW_LIST: ret = vflist_selection_get_list(vf); break;
	case FILEVIEW_ICON: ret = vficon_selection_get_list(vf); break;
	default: ret = nullptr;
	}

	return ret;
}

std::vector<int> vf_selection_get_list_by_index(const ViewFile *vf)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: return vflist_selection_get_list_by_index(vf);
	case FILEVIEW_ICON: return vficon_selection_get_list_by_index(vf);
	default: return {};
	}
}

void vf_selection_foreach(ViewFile *vf, const ViewFile::SelectionCallback &func)
{
	if (!vf) return;

	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_selection_foreach(vf, func); break;
	case FILEVIEW_ICON: vficon_selection_foreach(vf, func); break;
	}
}

void vf_select_all(ViewFile *vf)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_select_all(vf); break;
	case FILEVIEW_ICON: vficon_select_all(vf); break;
	}
}

void vf_select_none(ViewFile *vf)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_select_none(vf); break;
	case FILEVIEW_ICON: vficon_select_none(vf); break;
	}
}

void vf_select_invert(ViewFile *vf)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_select_invert(vf); break;
	case FILEVIEW_ICON: vficon_select_invert(vf); break;
	}
}

void vf_select_by_fd(ViewFile *vf, FileData *fd)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_select_by_fd(vf, fd); break;
	case FILEVIEW_ICON: vficon_select_by_fd(vf, fd); break;
	}
}

void vf_select_list(ViewFile *vf, const FileDataList *list)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_select_list(vf, list); break;
	case FILEVIEW_ICON: vficon_select_list(vf, list); break;
	}
}

void vf_scroll_to_file(ViewFile *vf, FileData *fd)
{
	if (!fd) return;

	switch (vf->type)
		{
		case FILEVIEW_LIST: vflist_scroll_to_file(vf, fd); break;
		case FILEVIEW_ICON: vficon_scroll_to_file(vf, fd); break;
		}
}

void vf_mark_to_selection(ViewFile *vf, gint mark, MarkToSelectionMode mode)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_mark_to_selection(vf, mark, mode); break;
	case FILEVIEW_ICON: vficon_mark_to_selection(vf, mark, mode); break;
	}

	// The batch determines the displayed image, rather than individual row changes.
	if (vf->type == FILEVIEW_LIST) VFLIST(vf)->select_fd = nullptr;
	if (!vf->layout) return;

	vf_send_update(vf);
	auto *current = layout_image_get_fd(vf->layout);
	if (current && vf_is_selected(vf, current)) return;

	for (GList *work = vf->list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		if (vf_is_selected(vf, fd))
			{
			layout_image_set_fd(vf->layout, fd);
			break;
			}
		}
}

void vf_selection_to_mark(ViewFile *vf, gint mark, SelectionToMarkMode mode)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_selection_to_mark(vf, mark, mode); break;
	case FILEVIEW_ICON: vficon_selection_to_mark(vf, mark, mode); break;
	}
}

/*
 *-----------------------------------------------------------------------------
 * dnd
 *-----------------------------------------------------------------------------
 */

FileData *vf_find_data_by_coord(ViewFile *vf, gint x, gint y, GtkTreeIter *iter)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: return vflist_find_data_by_coord(vf, x, y, iter);
	case FILEVIEW_ICON: return vficon_find_data_by_coord(vf, x, y, iter);
	}

	return nullptr;
}

void vf_click_at_point(ViewFile *vf, gdouble x, gdouble y, GdkModifierType state)
{
	if (!vf) return;

	const ViewFileMouseButtonEvent event{
		vf->listview,
		GDK_BUTTON_PRIMARY,
		x,
		y,
		state,
		1
	};

	vf_press_cb(vf, event);
	vf_release_cb(vf, event);
}

static GdkContentProvider *vf_dnd_prepare(GtkDragSource *source, gdouble x, gdouble y, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);

	FileData *fd = vf_find_data_by_coord(vf, static_cast<gint>(x), static_cast<gint>(y), nullptr);
	if (fd)
		{
		vf->click_fd = fd;
		}

	if (!vf->click_fd) return nullptr;
	if (vf->drag_selection && g_list_find(vf->drag_selection, vf->click_fd))
		{
		vf_select_none(vf);
		vf_select_list(vf, vf->drag_selection);
		}

	g_autoptr(FileDataList) list = nullptr;

	if (vf_is_selected(vf, vf->click_fd))
		{
		list = vf_selection_get_list(vf);
		}
	else
		{
		list = g_list_append(nullptr, file_data_ref(vf->click_fd));
		}

	if (!list) return nullptr;

	file_data_list_free(vf->drag_selection);
	vf->drag_selection = filelist_copy(list);
	if (vf->collection && vf->type == FILEVIEW_ICON)
		{
		file_data_list_free(vf->drag_selection);
		vf->drag_selection = nullptr;
		for (GList *work = vf->list; work; work = work->next)
			{
			if (g_list_find(list, work->data))
				vf->drag_selection = g_list_prepend(vf->drag_selection, file_data_ref(static_cast<FileData *>(work->data)));
			}
		vf->drag_selection = g_list_reverse(vf->drag_selection);
		}
	vf->drag_started = TRUE;
	dnd_set_drag_icon(source, vf->click_fd->thumb_pixbuf, g_list_length(list), vf->click_fd);
	return dnd_file_list_content_provider(list);
}

static void vf_dnd_begin(GtkDragSource *, GdkDrag *drag, gpointer data)
{
	g_object_set_data(G_OBJECT(drag), VIEW_FILE_DATA_KEY, data);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vf_dnd_clear_marker(ViewFile *vf)
{
	if (vf->type == FILEVIEW_LIST)
		gtk_tree_view_set_drag_dest_row(GTK_TREE_VIEW(vf->listview), nullptr, GTK_TREE_VIEW_DROP_BEFORE);
	auto *marker = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(vf->listview), "collection-drop-marker"));
	if (!marker) return;
	gtk_widget_remove_css_class(marker, "collection-drop-before");
	gtk_widget_remove_css_class(marker, "collection-drop-after");
	g_object_set_data(G_OBJECT(vf->listview), "collection-drop-marker", nullptr);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static void vf_dnd_drop_leave(GtkDropTargetAsync *, GdkDrop *, gpointer data)
{
	vf_dnd_clear_marker(static_cast<ViewFile *>(data));
}

static void vf_dnd_end(GtkDragSource *, GdkDrag *, gboolean, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	// A drag takes over the pointer sequence, so the release callback may not run.
	vf->preserve_selection = FALSE;
	vf_dnd_clear_marker(vf);
	file_data_list_free(vf->drag_selection);
	vf->drag_selection = nullptr;
}

struct VfDndTextDropData
{
	GtkWidget *listview;
	gint x;
	gint y;
};

static void vf_dnd_text_received(GdkDrop *drop, const gchar *text, gpointer data)
{
	g_autofree auto *drop_data = static_cast<VfDndTextDropData *>(data);
	auto *vf = static_cast<ViewFile *>(g_object_get_data(G_OBJECT(drop_data->listview), VIEW_FILE_DATA_KEY));
	if (!vf)
		{
		gdk_drop_finish(drop, GDK_ACTION_NONE);
		g_object_unref(drop_data->listview);
		return;
		}

	auto action = GDK_ACTION_NONE;

	if (text)
		{
		FileData *fd = vf_find_data_by_coord(vf, drop_data->x, drop_data->y, nullptr);
		if (fd)
			{
			GList *kw_list = string_to_keywords_list(text);

			metadata_append_list(fd, KEYWORD_KEY, kw_list);
			g_list_free_full(kw_list, g_free);
			action = GDK_ACTION_COPY;
			}
		}

	gdk_drop_finish(drop, action);
	g_object_unref(drop_data->listview);
}

static gboolean vf_dnd_is_file_drop(GdkDrop *drop)
{
	GdkContentFormats *formats = gdk_drop_get_formats(drop);
	return gdk_content_formats_contain_gtype(formats, GDK_TYPE_FILE_LIST) ||
	       gdk_content_formats_contain_mime_type(formats, "text/uri-list");
}

static DnDAction vf_dnd_requested_action(GtkDropTargetAsync *target)
{
	const GdkModifierType state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(target));
	if (state & GDK_CONTROL_MASK) return DND_ACTION_COPY;
	if (state & GDK_SHIFT_MASK) return DND_ACTION_MOVE;

	return options->dnd_default_action;
}

static gboolean vf_dnd_collection_reorder(ViewFile *vf, GdkDrop *drop)
{
	GdkDrag *drag = gdk_drop_get_drag(drop);
	return vf->collection && vf->drag_selection &&
	       drag && g_object_get_data(G_OBJECT(drag), VIEW_FILE_DATA_KEY) == vf;
}

void vf_collection_move(ViewFile *vf, const FileDataList *files, FileData *before)
{
	if (!vf->collection || !files) return;
	CollectionData *cd = vf->collection;
	GList *position = before ? g_list_find(cd->list, collection_list_find_fd(cd, before)) : nullptr;
	while (position && g_list_find(const_cast<FileDataList *>(files), static_cast<CollectInfo *>(position->data)->fd))
		position = position->next;

	GList *moving = nullptr;
	for (const GList *work = files; work; work = work->next)
		{
		CollectInfo *info = collection_list_find_fd(cd, static_cast<FileData *>(work->data));
		if (!info) continue;
		cd->list = g_list_remove(cd->list, info);
		moving = g_list_prepend(moving, info);
		}
	if (!moving) return;
	moving = g_list_reverse(moving);
	for (GList *work = moving; work; work = work->next)
		cd->list = g_list_insert_before(cd->list, position, work->data);
	g_list_free(moving);
	cd->sort_method = SORT_NONE;
	cd->changed = TRUE;
	collection_changed(cd);

	auto sort = vf->sort;
	sort.method = SORT_NONE;
	if (vf->layout) layout_sort_set_files(vf->layout, sort);
	else vf_sort_set(vf, sort);
	vf_refresh_idle(vf);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static FileData *vf_dnd_collection_insert_before(ViewFile *vf, gdouble x, gdouble y)
{
	vf_dnd_clear_marker(vf);
	if (vf->type == FILEVIEW_LIST)
		{
			GtkTreePath *path = nullptr;
			GtkTreeViewDropPosition position = GTK_TREE_VIEW_DROP_BEFORE;
			if (!gtk_tree_view_get_dest_row_at_pos(GTK_TREE_VIEW(vf->listview), static_cast<gint>(x),
			                                       static_cast<gint>(y), &path, &position)) return nullptr;
			FileData *fd = vf_find_data_by_coord(vf, static_cast<gint>(x), static_cast<gint>(y), nullptr);
			gtk_tree_view_set_drag_dest_row(GTK_TREE_VIEW(vf->listview), path, position);
			gtk_tree_path_free(path);
			if (position == GTK_TREE_VIEW_DROP_AFTER || position == GTK_TREE_VIEW_DROP_INTO_OR_AFTER)
				{
				GList *row = g_list_find(vf->list, fd);
				return row && row->next ? static_cast<FileData *>(row->next->data) : nullptr;
				}
			return fd;
		}
	GtkWidget *picked = gtk_widget_pick(vf->listview, x, y, GTK_PICK_DEFAULT);
	while (picked && picked != vf->listview)
		{
		auto *fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(picked), "view-file-fd"));
		if (fd)
			{
			g_object_set_data_full(G_OBJECT(vf->listview), "collection-drop-marker", g_object_ref(picked), g_object_unref);
			graphene_rect_t bounds{};
			if (gtk_widget_compute_bounds(picked, vf->listview, &bounds) &&
			    x > bounds.origin.x + bounds.size.width / 2)
				{
				gtk_widget_add_css_class(picked, "collection-drop-after");
				GList *position = g_list_find(vf->list, fd);
				return position && position->next ? static_cast<FileData *>(position->next->data) : nullptr;
				}
			gtk_widget_add_css_class(picked, "collection-drop-before");
			return fd;
			}
		picked = gtk_widget_get_parent(picked);
		}
	return nullptr;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static GdkDragAction vf_dnd_drop_motion(GtkDropTargetAsync *target, GdkDrop *drop, gdouble x, gdouble y, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	if (!vf_dnd_is_file_drop(drop))
		{
		return vf_find_data_by_coord(vf, static_cast<gint>(x), static_cast<gint>(y), nullptr) ? GDK_ACTION_COPY : GDK_ACTION_NONE;
		}

	if (vf_dnd_collection_reorder(vf, drop))
		{
		vf_dnd_collection_insert_before(vf, x, y);
		return GDK_ACTION_MOVE;
		}

	GdkDrag *drag = gdk_drop_get_drag(drop);
	if (drag && g_object_get_data(G_OBJECT(drag), VIEW_FILE_DATA_KEY) == vf) return GDK_ACTION_NONE;
	if (vf->collection)
		{
		if (!(gdk_drop_get_actions(drop) & GDK_ACTION_COPY)) return GDK_ACTION_NONE;
		if (vf->type == FILEVIEW_ICON) vf_dnd_collection_insert_before(vf, x, y);
		return GDK_ACTION_COPY;
		}
	if (!vf->dir_fd) return GDK_ACTION_NONE;

	const GdkDragAction actions = gdk_drop_get_actions(drop);
	if (vf_dnd_requested_action(target) == DND_ACTION_MOVE && (actions & GDK_ACTION_MOVE)) return GDK_ACTION_MOVE;
	if (actions & GDK_ACTION_COPY) return GDK_ACTION_COPY;
	if (actions & GDK_ACTION_MOVE) return GDK_ACTION_MOVE;
	return GDK_ACTION_NONE;
}

struct VfDndFileDropData
{
	GtkWidget *listview;
	FileData *directory;
	CollectionData *collection;
	FileData *before;
	FileDataList *list;
	DnDAction action;
	gdouble x;
	gdouble y;
};

static void vf_dnd_file_drop_free(gpointer data)
{
	auto *drop_data = static_cast<VfDndFileDropData *>(data);
	g_object_unref(drop_data->listview);
	file_data_unref(drop_data->directory);
	if (drop_data->collection) collection_unref(drop_data->collection);
	file_data_unref(drop_data->before);
	file_data_list_free(drop_data->list);
	g_free(drop_data);
}

static gboolean vf_collection_insert_files(CollectionData *collection, GList *files, FileData *before)
{
	gboolean added = FALSE;
	for (GList *work = files; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		if (isdir(fd->path)) continue;
		CollectInfo *insert_before = collection_list_find_fd(collection, before);
		if (collection_insert(collection, fd, insert_before, FALSE)) added = TRUE;
		}
	return added;
}

static gboolean vf_collection_insert_directory(CollectionData *collection, FileData *directory, FileData *before, gboolean recursive)
{
	GList *files = nullptr;
	GList *directories = nullptr;
	if (!filelist_read(directory, &files, recursive ? &directories : nullptr)) return FALSE;
	files = filelist_sort_path(filelist_filter(files, FALSE));
	directories = filelist_sort_path(filelist_filter(directories, TRUE));
	gboolean added = vf_collection_insert_files(collection, files, before);
	for (GList *work = g_list_last(directories); work; work = work->prev)
		if (vf_collection_insert_directory(collection, static_cast<FileData *>(work->data), before, TRUE)) added = TRUE;
	file_data_list_free(files);
	file_data_list_free(directories);
	return added;
}

static void vf_dnd_collection_add_folders(GtkWidget *, gpointer data)
{
	auto *original = static_cast<VfDndFileDropData *>(data);
	auto *copy = g_new0(VfDndFileDropData, 1);
	copy->listview = GTK_WIDGET(g_object_ref(original->listview));
	copy->collection = collection_ref(original->collection);
	copy->before = file_data_ref(original->before);
	copy->list = filelist_copy(original->list);
	auto pending = std::shared_ptr<VfDndFileDropData>(copy, vf_dnd_file_drop_free);
	folder_contents_dialog(copy->listview, _("Add folder contents"), _("Select whether subfolders should be included."), _("_Add contents"),
		[pending](bool, bool recursive)
		{
		auto *vf = static_cast<ViewFile *>(g_object_get_data(G_OBJECT(pending->listview), VIEW_FILE_DATA_KEY));
		if (!vf || vf->collection != pending->collection) return;
		for (GList *work = pending->list; work; work = work->next)
			{
			auto *fd = static_cast<FileData *>(work->data);
			if (isdir(fd->path)) vf_collection_insert_directory(pending->collection, fd, pending->before, recursive);
			}
		vf_collection_insert_files(pending->collection, pending->list, pending->before);
		}, false);
}

static void vf_dnd_collection_skip_folders(GtkWidget *, gpointer data)
{
	auto *drop_data = static_cast<VfDndFileDropData *>(data);
	vf_collection_insert_files(drop_data->collection, drop_data->list, drop_data->before);
}

template<bool move>
static void vf_dnd_file_operation(GtkWidget *, gpointer data)
{
	auto *drop_data = static_cast<VfDndFileDropData *>(data);
	GList *list = drop_data->list;
	drop_data->list = nullptr;
	if (move)
		{
		file_util_move_simple(list, drop_data->directory->path, drop_data->listview);
		}
	else
		{
		file_util_copy_simple(list, drop_data->directory->path, drop_data->listview);
		}
}

static void vf_dnd_files_received(GdkDrop *drop, GList *list, gpointer data)
{
	auto *drop_data = static_cast<VfDndFileDropData *>(data);
	auto action = GDK_ACTION_NONE;
	auto *vf = static_cast<ViewFile *>(g_object_get_data(G_OBJECT(drop_data->listview), VIEW_FILE_DATA_KEY));
	if (list && vf && vf->collection == drop_data->collection)
		{
		if (drop_data->collection)
			{
			/* Adding references never moves files or removes source members. */
			drop_data->list = filelist_copy(list);
			gboolean contains_folders = FALSE;
			for (GList *work = list; work; work = work->next)
				{
				auto *fd = static_cast<FileData *>(work->data);
				if (isdir(fd->path)) contains_folders = TRUE;
				}
			if (contains_folders)
				{
				GtkWidget *menu = popover_box_new(drop_data->listview, drop_data->x, drop_data->y);
				g_object_set_data_full(G_OBJECT(menu), "collection-drop-data", drop_data, vf_dnd_file_drop_free);
				popover_item_add(menu, _("_Add contents…"), G_CALLBACK(vf_dnd_collection_add_folders), drop_data);
				popover_item_add(menu, _("_Skip folders"), G_CALLBACK(vf_dnd_collection_skip_folders), drop_data);
				popover_item_add(menu, _("Cancel"), G_CALLBACK(+[](GtkWidget *, gpointer) {}), nullptr);
				popover_box_popup(menu);
				gdk_drop_finish(drop, GDK_ACTION_COPY);
				return;
				}
			if (vf_collection_insert_files(drop_data->collection, list, drop_data->before)) action = GDK_ACTION_COPY;
			gdk_drop_finish(drop, action);
			vf_dnd_file_drop_free(drop_data);
			return;
			}
		drop_data->list = filelist_copy(list);
		const GdkDragAction actions = gdk_drop_get_actions(drop);
		if (drop_data->action == DND_ACTION_COPY && (actions & GDK_ACTION_COPY))
			{
			vf_dnd_file_operation<false>(nullptr, drop_data);
			action = GDK_ACTION_COPY;
			}
		else if (drop_data->action == DND_ACTION_MOVE && (actions & GDK_ACTION_MOVE))
			{
			vf_dnd_file_operation<true>(nullptr, drop_data);
			action = GDK_ACTION_MOVE;
			}
		else
			{
			GtkWidget *menu = popover_box_new(drop_data->listview, drop_data->x, drop_data->y);
			g_object_set_data_full(G_OBJECT(menu), "file-drop-data", drop_data, vf_dnd_file_drop_free);
			popover_item_add_sensitive(menu, _("_Copy"), actions & GDK_ACTION_COPY, G_CALLBACK(vf_dnd_file_operation<false>), drop_data);
			popover_item_add_sensitive(menu, _("_Move"), actions & GDK_ACTION_MOVE, G_CALLBACK(vf_dnd_file_operation<true>), drop_data);
			popover_item_add(menu, _("Cancel"), G_CALLBACK(+[](GtkWidget *, gpointer) {}), nullptr);
			popover_box_popup(menu);
			/* The menu owns the operation; the source must keep its files. */
			gdk_drop_finish(drop, (actions & GDK_ACTION_COPY) ? GDK_ACTION_COPY : GDK_ACTION_NONE);
			return;
			}
		}

	gdk_drop_finish(drop, action);
	vf_dnd_file_drop_free(drop_data);
}

static gboolean vf_dnd_drop(GtkDropTargetAsync *target, GdkDrop *drop, gdouble x, gdouble y, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);

	if (vf_dnd_is_file_drop(drop))
		{
		if (vf_dnd_drop_motion(target, drop, x, y, vf) == GDK_ACTION_NONE) return FALSE;

		if (vf_dnd_collection_reorder(vf, drop))
			{
			FileData *before = vf_dnd_collection_insert_before(vf, x, y);
			vf_dnd_clear_marker(vf);
			vf_collection_move(vf, vf->drag_selection, before);
			gdk_drop_finish(drop, GDK_ACTION_MOVE);
			return TRUE;
			}

		auto *drop_data = g_new0(VfDndFileDropData, 1);
		drop_data->listview = GTK_WIDGET(g_object_ref(vf->listview));
		drop_data->directory = file_data_ref(vf->dir_fd);
		if (vf->collection)
			{
			drop_data->collection = collection_ref(vf->collection);
			if (vf->type == FILEVIEW_ICON)
				drop_data->before = file_data_ref(vf_dnd_collection_insert_before(vf, x, y));
			}
		vf_dnd_clear_marker(vf);
		drop_data->action = vf_dnd_requested_action(target);
		drop_data->x = x;
		drop_data->y = y;
		dnd_read_file_list_async(drop, vf_dnd_files_received, drop_data);
		return TRUE;
		}

	if (!vf_find_data_by_coord(vf, static_cast<gint>(x), static_cast<gint>(y), nullptr))
		{
		return FALSE;
		}

	auto *drop_data = g_new(VfDndTextDropData, 1);
	drop_data->listview = GTK_WIDGET(g_object_ref(vf->listview));
	drop_data->x = static_cast<gint>(x);
	drop_data->y = static_cast<gint>(y);

	dnd_read_text_async(drop, vf_dnd_text_received, drop_data);

	return TRUE;
}

static void vf_dnd_init(ViewFile *vf)
{
	GtkDragSource *drag_source = gtk_drag_source_new();
	gtk_drag_source_set_actions(drag_source, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK));
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag_source), 0);
	g_signal_connect(drag_source, "prepare", G_CALLBACK(vf_dnd_prepare), vf);
	g_signal_connect(drag_source, "drag-begin", G_CALLBACK(vf_dnd_begin), vf);
	g_signal_connect(drag_source, "drag-end", G_CALLBACK(vf_dnd_end), vf);
	gtk_widget_add_controller(vf->listview, GTK_EVENT_CONTROLLER(drag_source));

	GdkContentFormats *formats = dnd_file_drop_formats(TRUE);
	GtkDropTargetAsync *drop_target = gtk_drop_target_async_new(formats, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
	g_signal_connect(drop_target, "drag-enter", G_CALLBACK(vf_dnd_drop_motion), vf);
	g_signal_connect(drop_target, "drag-motion", G_CALLBACK(vf_dnd_drop_motion), vf);
	g_signal_connect(drop_target, "drag-leave", G_CALLBACK(vf_dnd_drop_leave), vf);
	g_signal_connect(drop_target, "drop", G_CALLBACK(vf_dnd_drop), vf);
	gtk_widget_add_controller(vf->listview, GTK_EVENT_CONTROLLER(drop_target));
}

/*
 *-----------------------------------------------------------------------------
 * pop-up menu
 *-----------------------------------------------------------------------------
 */

GList *vf_pop_menu_file_list(ViewFile *vf)
{
	if (vf->layout)
		{
		if (auto *list = layout_image_selection_list(vf->layout)) return list;
		}

	if (!vf->click_fd) return nullptr;

	if (vf_is_selected(vf, vf->click_fd))
		{
		return vf_selection_get_list(vf);
		}

	return vf_selection_get_one(vf, vf->click_fd);
}

GList *vf_selection_get_one(ViewFile *vf, FileData *fd)
{
	GList *ret;

	switch (vf->type)
	{
	case FILEVIEW_LIST: ret = vflist_selection_get_one(vf, fd); break;
	case FILEVIEW_ICON: ret = vficon_selection_get_one(vf, fd); break;
	default: ret = nullptr;
	}

	return ret;
}

static void vf_pop_menu_view_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	g_autoptr(FileDataList) list = vf->layout ? layout_image_selection_list(vf->layout) : nullptr;
	if (list)
		view_window_new_from_list(list);
	else if (vf->click_fd && vf_is_selected(vf, vf->click_fd))
		{
		list = vf_selection_get_list(vf);
		view_window_new_from_list(list);
		}
	else if (vf->click_fd)
		view_window_new(vf->click_fd);
}

static void vf_pop_menu_open_archive_cb(GtkWidget *, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);

	layout_open_archive(vf->click_fd);
}

static void vf_pop_menu_copy_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	file_util_copy(nullptr, vf_pop_menu_file_list(vf), nullptr, vf->listview);
}

struct VfCopyImageData
{
	ImageLoader *loader;
	GdkClipboard *clipboard;
};

template<gboolean success>
static void vf_pop_menu_copy_image_done_cb(ImageLoader *loader, gpointer data)
{
	auto *copy_data = static_cast<VfCopyImageData *>(data);
	GdkPixbuf *pixbuf = success ? image_loader_get_pixbuf(loader) : nullptr;

	if (pixbuf)
		{
		g_autoptr(GdkTexture) texture = pixbuf_to_texture(pixbuf);
		gdk_clipboard_set_texture(copy_data->clipboard, texture);
		}

	g_object_unref(copy_data->clipboard);
	g_clear_object(&copy_data->loader);
	g_free(copy_data);
}

static void vf_pop_menu_copy_image_cb(GtkWidget *, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	g_autoptr(FileDataList) selection = vf->layout ? layout_image_selection_list(vf->layout) : nullptr;
	if (selection && selection->next) return;
	auto *fd = selection ? static_cast<FileData *>(selection->data) : vf->click_fd;
	if (!fd) return;

	GdkClipboard *clipboard = gdk_display_get_clipboard(gtk_widget_get_display(vf->listview));
	if (!clipboard) return;

	auto *copy_data = g_new(VfCopyImageData, 1);
	copy_data->loader = image_loader_new(fd);
	copy_data->clipboard = GDK_CLIPBOARD(g_object_ref(clipboard));
	g_signal_connect(copy_data->loader, "done", G_CALLBACK(vf_pop_menu_copy_image_done_cb<TRUE>), copy_data);
	g_signal_connect(copy_data->loader, "error", G_CALLBACK(vf_pop_menu_copy_image_done_cb<FALSE>), copy_data);

	if (!image_loader_start(copy_data->loader))
		{
		vf_pop_menu_copy_image_done_cb<FALSE>(copy_data->loader, copy_data);
		}
}

static void vf_pop_menu_move_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	file_util_move(nullptr, vf_pop_menu_file_list(vf), nullptr, vf->listview);
}

template<gboolean move>
static void vf_pop_menu_restore_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	g_autoptr(FileDataList) list = vf_pop_menu_file_list(vf);

	for (GList *work = list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);
		file_util_safe_trash_restore_async(fd->path, move, vf->listview);
		}

	if (move) vf_refresh_idle(vf);
}

static void vf_pop_menu_restore_elsewhere_cb(GtkWidget *, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	g_autoptr(FileDataList) selection = vf->layout ? layout_image_selection_list(vf->layout) : nullptr;
	if (selection)
		{
		for (GList *work = selection; work; work = work->next)
			file_util_safe_trash_restore_choose(static_cast<FileData *>(work->data)->path, TRUE, vf->listview);
		}
	else if (vf->click_fd)
		file_util_safe_trash_restore_choose(vf->click_fd->path, TRUE, vf->listview);
}

static void vf_pop_menu_rename_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_pop_menu_rename_cb(vf); break;
	case FILEVIEW_ICON: vficon_pop_menu_rename_cb(vf); break;
	}
}

template<gboolean safe_delete>
static void vf_pop_menu_delete_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	g_autoptr(FileDataList) selection = vf->layout ? layout_image_selection_list(vf->layout) : nullptr;
	const gboolean pane_selection = selection != nullptr;
	if (!selection) selection = vf_pop_menu_file_list(vf);
	if (pane_selection) layout_image_selection_clear(vf->layout);
	file_util_delete(nullptr, g_steal_pointer(&selection), vf->listview, safe_delete, pane_selection);
}

template<gboolean quoted>
static void vf_pop_menu_copy_path_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	file_util_path_list_to_clipboard(vf_pop_menu_file_list(vf), quoted, ClipboardAction::COPY);
}

static void vf_pop_menu_cut_path_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	file_util_path_list_to_clipboard(vf_pop_menu_file_list(vf), FALSE, ClipboardAction::CUT);
}

template<gboolean disable>
static void vf_pop_menu_disable_grouping_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	file_data_disable_grouping_list(vf_pop_menu_file_list(vf), disable);
}

static void vf_pop_menu_duplicates_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	DupeWindow *dw;

	dw = dupe_window_new();
	dupe_window_add_files(dw, vf_pop_menu_file_list(vf), FALSE);
}

static void vf_pop_menu_refresh_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_pop_menu_refresh_cb(vf); break;
	case FILEVIEW_ICON: vficon_pop_menu_refresh_cb(vf); break;
	}
}

static void vf_collection_actions_update(ViewFile *vf);

static void vf_popup_destroy_cb(GtkWidget *popup, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	if (vf->popup != popup) return;
	// A subsequent press may already have selected another target.
	vf->click_fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(popup), "view-file-popup-target")); // NOTRANSLATE: Object data key.

	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_popup_destroy_cb(vf); break;
	case FILEVIEW_ICON: vficon_popup_destroy_cb(vf); break;
	}

	vf->click_fd = nullptr;
	vf->popup = nullptr;
	vf_collection_actions_update(vf);

	file_data_list_free(vf->editmenu_fd_list);
	vf->editmenu_fd_list = nullptr;
}

void vf_pop_menu_close(ViewFile *vf)
{
	if (!vf || !vf->popup) return;

	g_autoptr(GtkWidget) popup = GTK_WIDGET(g_object_ref(vf->popup));
	g_signal_handlers_disconnect_by_data(popup, vf);
	// A closed popover can survive until its deferred detach runs.
	// Clear its ViewFile callback before the view is destroyed.
	vf_popup_destroy_cb(popup, vf);
	gtk_popover_popdown(GTK_POPOVER(popup));
	if (gtk_widget_get_parent(popup)) gtk_widget_unparent(popup);
}

static void vf_popup_track(ViewFile *vf, GtkWidget *popup)
{
	g_object_set_data_full(G_OBJECT(popup), "view-file-popup-target", file_data_ref(vf->click_fd), // NOTRANSLATE: Owned popup target.
		+[](gpointer data) { file_data_unref(static_cast<FileData *>(data)); });
	vf->popup = popup;
	g_signal_connect(popup, "destroy", G_CALLBACK(vf_popup_destroy_cb), vf);
}

static ViewFile *vf_from_action_data(gpointer data)
{
	auto *layout = static_cast<LayoutWindow *>(data);

	return layout ? layout->vf : nullptr;
}

static void vf_pop_menu_set_sort(ViewFile *vf, FileData::FileList::SortSettings sort);

static void vf_collection_remove_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !vf->collection) return;
	g_autoptr(FileDataList) files = vf->layout ? layout_image_selection_list(vf->layout) : nullptr;
	if (!files)
		{
		if (vf->click_fd && !vf_is_selected(vf, vf->click_fd))
			files = g_list_append(files, file_data_ref(vf->click_fd));
		else
			vf_selection_foreach(vf, [&files](FileData *fd) { files = g_list_append(files, file_data_ref(fd)); });
		}
	for (GList *work = files; work; work = work->next)
		while (collection_remove(vf->collection, static_cast<FileData *>(work->data))) {}
}

static void vf_collection_go_to_original_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !vf->collection || !vf->layout || !vf->click_fd) return;
	layout_set_path(vf->layout, vf->click_fd->path);
}

static void vf_collection_save_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !vf->collection) return;
	if (!vf->collection->path)
		{
		collection_dialog_save(vf->collection);
		return;
		}
	if (!collection_save(vf->collection, vf->collection->path))
		{
		g_autofree gchar *message = g_strdup_printf(_("Failed to save the collection:\n%s"), vf->collection->path);
		warning_dialog(_("Save Failed"), message, GQ_ICON_DIALOG_ERROR, vf->listview);
		}
}

static void vf_collection_save_as_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (vf && vf->collection) collection_dialog_save(vf->collection);
}

static void vf_collection_append_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (vf && vf->collection) collection_dialog_append(vf->collection);
}

static void vf_collection_sort_action_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !vf->collection || !parameter) return;
	collection_set_sort_method(vf->collection, static_cast<SortType>(g_variant_get_int32(parameter)));
	auto sort = vf->sort;
	sort.method = SORT_NONE;
	vf_pop_menu_set_sort(vf, sort);
}

static void vf_collection_randomize_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !vf->collection) return;
	collection_randomize(vf->collection);
	auto sort = vf->sort;
	sort.method = SORT_NONE;
	vf_pop_menu_set_sort(vf, sort);
}

static void vf_collection_show_infotext_action_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !vf->collection || !state) return;

	options->show_collection_infotext = g_variant_get_boolean(state);
	g_simple_action_set_state(action, state);

	switch (vf->type)
		{
		case FILEVIEW_LIST: vflist_refresh(vf); break;
		case FILEVIEW_ICON: vficon_refresh(vf); break;
		}
}

struct VfCollectionInfoTextDialog
{
	CollectionData *collection;
	GList *files;
	GtkWidget *entry;
	ViewFile *vf;
};

static void vf_collection_info_text_dialog_free(VfCollectionInfoTextDialog *dialog)
{
	if (!dialog) return;

	if (dialog->collection) collection_unref(dialog->collection);
	file_data_list_free(dialog->files);
	g_free(dialog);
}

static void vf_collection_info_text_cancel_cb(GenericDialog *gd, gpointer data)
{
	auto *dialog = static_cast<VfCollectionInfoTextDialog *>(data);

	generic_dialog_close(gd);
	vf_collection_info_text_dialog_free(dialog);
}

static void vf_collection_info_text_save_cb(GenericDialog *gd, gpointer data)
{
	auto *dialog = static_cast<VfCollectionInfoTextDialog *>(data);
	const gchar *infotext = gtk_editable_get_text(GTK_EDITABLE(dialog->entry));
	guint updated = 0;

	for (GList *work = dialog->files; work; work = work->next)
		{
		if (collection_set_info_text(dialog->collection, static_cast<FileData *>(work->data), infotext)) updated++;
		}

	if (updated == 0)
		{
		warning_dialog(_("Error saving collection"), _("No collection entries were updated."), GQ_ICON_DIALOG_ERROR, dialog->vf ? dialog->vf->listview : nullptr);
		}
	else if (dialog->collection->path && *dialog->collection->path)
		{
		if (!collection_save(dialog->collection, dialog->collection->path))
			{
			g_autofree gchar *message = g_strdup_printf(_("Failed to save the collection:\n%s"), dialog->collection->path);
			warning_dialog(_("Error saving collection"), message, GQ_ICON_DIALOG_ERROR, dialog->vf ? dialog->vf->listview : nullptr);
			}
		}
	else
		{
		collection_dialog_save(dialog->collection);
		}

	if (dialog->vf)
		{
		options->show_collection_infotext = TRUE;
		switch (dialog->vf->type)
			{
			case FILEVIEW_LIST: vflist_refresh(dialog->vf); break;
			case FILEVIEW_ICON: vficon_refresh(dialog->vf); break;
			}
		}

	generic_dialog_close(gd);
	vf_collection_info_text_dialog_free(dialog);
}

static gchar *vf_collection_info_text_common_text(CollectionData *collection, GList *files)
{
	const gchar *common = nullptr;
	gboolean first = TRUE;

	for (GList *work = files; work; work = work->next)
		{
		const gchar *infotext = collection_get_info_text(collection, static_cast<FileData *>(work->data));
		infotext = infotext ? infotext : "";
		if (first)
			{
			common = infotext;
			first = FALSE;
			continue;
			}
		if (g_strcmp0(common, infotext) != 0) return g_strdup("");
		}

	return g_strdup(common ? common : "");
}

static void vf_collection_edit_infotext_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !vf->collection) return;

	GList *files = vf_pop_menu_file_list(vf);
	if (!files) return;

	auto *dialog = g_new0(VfCollectionInfoTextDialog, 1);
	dialog->collection = collection_ref(vf->collection);
	dialog->files = files;
	dialog->vf = vf;

	const gint file_count = g_list_length(files);
	g_autofree gchar *heading = nullptr;
	if (file_count == 1)
		{
		auto *fd = static_cast<FileData *>(files->data);
		heading = g_strdup(fd->name);
		}
	else
		{
		heading = g_strdup_printf(_("%d files selected"), file_count);
		}

	GenericDialog *gd = generic_dialog_new(_("Edit info text"), "collection_info_text", vf->listview, FALSE,
	                                       vf_collection_info_text_cancel_cb, dialog);
	generic_dialog_add_message(gd, GQ_ICON_DIALOG_QUESTION, heading,
	                           _("Create or edit info text for this file in the current collection file."), FALSE);
	generic_dialog_add_button(gd, GQ_ICON_SAVE, _("Save"), vf_collection_info_text_save_cb, TRUE);

	GtkWidget *table = pref_table_new(gd->vbox, 2, 1, FALSE, TRUE);
	pref_table_label(table, 0, 0, _("Info text"), GTK_ALIGN_END);

	dialog->entry = gtk_entry_new();
	gtk_widget_set_size_request(dialog->entry, 420, -1);
	g_autofree gchar *common_text = vf_collection_info_text_common_text(dialog->collection, files);
	entry_set_text(GTK_ENTRY(dialog->entry), common_text);
	gtk_grid_attach(GTK_GRID(table), dialog->entry, 1, 0, 1, 1);
	generic_dialog_attach_default(gd, dialog->entry);
	gtk_window_present(GTK_WINDOW(gd->dialog));
	gtk_widget_grab_focus(dialog->entry);
}

static void vf_pop_menu_edit_action_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !parameter) return;

	const gchar *key = g_variant_get_string(parameter, nullptr);
	file_util_start_editor_from_filelist(key, vf_pop_menu_file_list(vf), vf->dir_fd->path, vf->listview);
}

static void vf_pop_menu_view_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_view_cb(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_open_archive_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_open_archive_cb(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_copy_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_copy_cb(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_copy_image_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_copy_image_cb(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_move_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_move_cb(nullptr, vf_from_action_data(data));
}

template<gboolean move>
static void vf_pop_menu_restore_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_restore_cb<move>(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_restore_elsewhere_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_restore_elsewhere_cb(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_rename_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_rename_cb(nullptr, vf_from_action_data(data));
}

template<gboolean safe_delete>
static void vf_pop_menu_delete_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_delete_cb<safe_delete>(nullptr, vf_from_action_data(data));
}

template<gboolean quoted>
static void vf_pop_menu_copy_path_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_copy_path_cb<quoted>(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_cut_path_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_cut_path_cb(nullptr, vf_from_action_data(data));
}

template<gboolean disable>
static void vf_pop_menu_disable_grouping_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_disable_grouping_cb<disable>(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_duplicates_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_duplicates_cb(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_set_sort(ViewFile *vf, FileData::FileList::SortSettings sort)
{
	if (!vf) return;

	if (sort_type_requires_metadata(sort.method))
		{
		vf_read_metadata_in_idle(vf);
		}

	if (vf->layout)
		{
		layout_sort_set_files(vf->layout, sort);
		}
	else
		{
		vf_sort_set(vf, sort);
		}
}

static void vf_pop_menu_sort_action_cb(GSimpleAction *action, GVariant *parameter, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !parameter) return;

	auto sort = vf->sort;
	sort.method = static_cast<SortType>(g_variant_get_int32(parameter));
	vf_pop_menu_set_sort(vf, sort);

	g_simple_action_set_state(action, parameter);
}

static void vf_pop_menu_sort_ascending_action_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !state) return;

	auto sort = vf->sort;
	sort.ascending = g_variant_get_boolean(state);
	vf_pop_menu_set_sort(vf, sort);

	g_simple_action_set_state(action, state);
}

static void vf_pop_menu_sort_case_action_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !state) return;

	auto sort = vf->sort;
	sort.case_sensitive = g_variant_get_boolean(state);
	vf_pop_menu_set_sort(vf, sort);

	g_simple_action_set_state(action, state);
}

static void vf_pop_menu_mark_to_selection_action_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !parameter) return;

	switch (g_variant_get_int32(parameter))
		{
		case MTS_MODE_SET: vf_mark_to_selection(vf, vf->active_mark, MTS_MODE_SET); break;
		case MTS_MODE_OR: vf_mark_to_selection(vf, vf->active_mark, MTS_MODE_OR); break;
		case MTS_MODE_AND: vf_mark_to_selection(vf, vf->active_mark, MTS_MODE_AND); break;
		case MTS_MODE_MINUS: vf_mark_to_selection(vf, vf->active_mark, MTS_MODE_MINUS); break;
		default: break;
		}
}

static void vf_pop_menu_selection_to_mark_action_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !parameter) return;

	g_autoptr(FileDataList) list = vf->layout ? layout_image_selection_list(vf->layout) : nullptr;
	if (list)
		{
		const auto mode = static_cast<SelectionToMarkMode>(g_variant_get_int32(parameter));
		for (GList *work = list; work; work = work->next)
			file_data_selection_to_mark(static_cast<FileData *>(work->data), vf->active_mark, mode);
		return;
		}

	switch (g_variant_get_int32(parameter))
		{
		case STM_MODE_SET: vf_selection_to_mark(vf, vf->active_mark, STM_MODE_SET); break;
		case STM_MODE_RESET: vf_selection_to_mark(vf, vf->active_mark, STM_MODE_RESET); break;
		case STM_MODE_TOGGLE: vf_selection_to_mark(vf, vf->active_mark, STM_MODE_TOGGLE); break;
		default: break;
		}
}

static void vf_pop_menu_toggle_clicked_mark_action_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !vf->click_fd || !parameter) return;

	gint mark = g_variant_get_int32(parameter);
	if (mark < 0 || mark >= FILEDATA_MARKS_SIZE) return;

	file_data_set_mark(vf->click_fd, mark, !file_data_get_mark(vf->click_fd, mark));
}

static void vf_pop_menu_view_type_action_cb(GSimpleAction *action, GVariant *parameter, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !vf->layout || !parameter) return;

	auto file_view_type = static_cast<FileViewType>(g_variant_get_int32(parameter));
	layout_views_set(vf->layout, vf->layout->options.dir_view_type, file_view_type);

	g_simple_action_set_state(action, parameter);
}

static void vf_pop_menu_show_thumbnails_action_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || vf->type != FILEVIEW_LIST || !state) return;

	const gboolean enabled = g_variant_get_boolean(state);
	vflist_color_set(vf, vf->click_fd, FALSE);
	if (vf->layout)
		{
		layout_thumb_set(vf->layout, enabled);
		}
	else
		{
		vflist_thumb_set(vf, enabled);
		}

	g_simple_action_set_state(action, state);
}

static void vf_pop_menu_show_filename_text_action_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || vf->type != FILEVIEW_ICON || !state) return;

	VFICON(vf)->show_text = g_variant_get_boolean(state);
	options->show_icon_names = VFICON(vf)->show_text;
	vficon_refresh(vf);

	g_simple_action_set_state(action, state);
}

static void vf_pop_menu_refresh_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	vf_pop_menu_refresh_cb(nullptr, vf_from_action_data(data));
}

static void vf_pop_menu_rebuild_thumbnails_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf) return;
	g_autoptr(FileDataList) files = vf_pop_menu_file_list(vf);
	if (!files) return;

	vf_thumb_stop(vf);
	for (GList *work = files; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		cache_remove_thumbnails(fd->path);
		g_clear_object(&fd->thumb_pixbuf);
		}
	vf_refresh_idle(vf);
}

static void vf_pop_menu_collections_action_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !parameter) return;

	g_autoptr(FileDataList) selection_list = vf_pop_menu_file_list(vf);
	collection_by_path_add_filelist(g_variant_get_string(parameter, nullptr), selection_list);
}

static void vf_pop_menu_show_star_rating_action_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !state) return;

	options->show_star_rating = g_variant_get_boolean(state);
	switch (vf->type)
		{
		case FILEVIEW_LIST: vflist_pop_menu_show_star_rating_cb(vf); break;
		case FILEVIEW_ICON: vficon_pop_menu_show_star_rating_cb(vf); break;
		}

	g_simple_action_set_state(action, state);
}

static void vf_color_label_action_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *vf = vf_from_action_data(data);
	if (!vf || !parameter) return;
	const int index = g_variant_get_int32(parameter);
	g_autoptr(FileDataList) files = vf_pop_menu_file_list(vf);
	for (GList *work = files; work; work = work->next)
		color_label_assign(static_cast<FileData *>(work->data), index);
}

#include "view-file-actions.inc"

static GSimpleAction *vf_pop_menu_action(ViewFile *vf, const gchar *name)
{
	if (!vf || !vf->layout || !vf->layout->window) return nullptr;

	return G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(vf->layout->window), name));
}

static void vf_pop_menu_set_action_enabled(ViewFile *vf, const gchar *name, gboolean enabled)
{
	GSimpleAction *action = vf_pop_menu_action(vf, name);
	if (action) g_simple_action_set_enabled(action, enabled);
}

static void vf_pop_menu_set_boolean_state(ViewFile *vf, const gchar *name, gboolean state)
{
	GSimpleAction *action = vf_pop_menu_action(vf, name);
	if (action) g_simple_action_set_state(action, g_variant_new_boolean(state));
}

static void vf_pop_menu_set_int32_state(ViewFile *vf, const gchar *name, gint32 state)
{
	GSimpleAction *action = vf_pop_menu_action(vf, name);
	if (action) g_simple_action_set_state(action, g_variant_new_int32(state));
}

static void gmenu_append_action_item(GMenu *menu, const gchar *label, const gchar *action)
{
	g_autoptr(GMenuItem) item = g_menu_item_new(label, action);
	g_menu_append_item(menu, item);
}

static void gmenu_append_int32_action_item(GMenu *menu, const gchar *label, const gchar *action, gint32 target)
{
	g_autoptr(GMenuItem) item = g_menu_item_new(label, nullptr);
	g_menu_item_set_action_and_target(item, action, "i", target);
	g_menu_append_item(menu, item);
}

GtkWidget *vf_pop_menu(ViewFile *vf, GtkWidget *parent, gdouble x, gdouble y)
{
	gboolean active = FALSE;
	gboolean class_archive = FALSE;
	FileDataRef target(vf->click_fd);
	const gint clicked_mark = vf->clicked_mark;
	vf_pop_menu_close(vf);
	vf->click_fd = target;
	vf->clicked_mark = clicked_mark;

	// GtkTreeView owns its internal children; attach the popover to the window.
	GtkWidget *origin = parent ? parent : vf->listview;
	GtkWidget *menu_parent = GTK_WIDGET(gtk_widget_get_root(origin));
	if (!menu_parent) menu_parent = vf->widget;
	graphene_point_t point = {static_cast<float>(parent ? x : gtk_widget_get_width(origin) / 2.0),
	                         static_cast<float>(parent ? y : gtk_widget_get_height(origin) / 2.0)};
	graphene_point_t translated;
	if (gtk_widget_compute_point(origin, menu_parent, &point, &translated)) point = translated;
	GdkRectangle pointing_to{static_cast<gint>(point.x), static_cast<gint>(point.y), 1, 1};

	if (vf->type == FILEVIEW_LIST)
		{
		vflist_color_set(vf, vf->click_fd, TRUE);
		}

	g_autoptr(FileDataList) pane_selection = vf->layout ? layout_image_selection_list(vf->layout) : nullptr;
	active = (vf->click_fd != nullptr || pane_selection);
	class_archive = (vf->click_fd != nullptr && vf->click_fd->format_class == FORMAT_CLASS_ARCHIVE);

	g_autoptr(GtkBuilder) builder = gtk_builder_new_from_resource(GQ_RESOURCE_PATH_UI "/menu-view-file.ui");
	GMenu *menu_model = G_MENU(gtk_builder_get_object(builder, "menu-view-file"));
	GMenu *marks_section = G_MENU(gtk_builder_get_object(builder, "marks-section"));
	GMenu *trash_restore_section = G_MENU(gtk_builder_get_object(builder, "trash-restore-section"));

	if (vf->clicked_mark > 0 && vf->click_fd)
		{
		gint clicked_mark = vf->clicked_mark - 1;
		vf->clicked_mark = 0;
		g_autoptr(GMenu) mark_menu = g_menu_new();
		g_autofree gchar *toggle_label = g_strdup_printf(file_data_get_mark(vf->click_fd, clicked_mark) ?
		                                                    _("Clear mark %d") : _("Set mark %d"),
		                                                    clicked_mark + 1);
		gmenu_append_int32_action_item(mark_menu, toggle_label,
		                                "win.view-file-toggle-clicked-mark", clicked_mark);

		g_autoptr(GMenu) all_marks = g_menu_new();
		for (gint mark = 0; mark < FILEDATA_MARKS_SIZE; mark++)
			{
			g_autofree gchar *label = g_strdup_printf("%s%d",
			                                             file_data_get_mark(vf->click_fd, mark) ? "✓ " : "", mark + 1);
			gmenu_append_int32_action_item(all_marks, label,
			                                "win.view-file-toggle-clicked-mark", mark);
			}
		g_autoptr(GMenuItem) all_marks_item = g_menu_item_new_submenu(_("All marks"), G_MENU_MODEL(all_marks));
		g_menu_append_item(mark_menu, all_marks_item);

		GtkWidget *menu = gtk_popover_menu_new_from_model_full(G_MENU_MODEL(mark_menu), GTK_POPOVER_MENU_NESTED);
		menu_nested_submenus_setup(menu);
		popover_set_parent(menu, menu_parent);
		gtk_popover_set_pointing_to(GTK_POPOVER(menu), &pointing_to);
		popover_popup(menu);
		vf_popup_track(vf, menu);
		return menu;
		}

	if (vf->click_fd)
		{
		g_autoptr(GMenu) individual_marks = g_menu_new();
		for (gint mark = 0; mark < FILEDATA_MARKS_SIZE; mark++)
			{
			g_autofree gchar *label = g_strdup_printf("%s%d",
			                                             file_data_get_mark(vf->click_fd, mark) ? "✓ " : "", mark + 1);
			gmenu_append_int32_action_item(individual_marks, label,
			                                "win.view-file-toggle-clicked-mark", mark);
			}
		g_autoptr(GMenuItem) marks_item = g_menu_item_new_submenu(_("Marks"), G_MENU_MODEL(individual_marks));
		g_menu_append_item(marks_section, marks_item);
		}

	vf->editmenu_fd_list = vf_pop_menu_file_list(vf);
	gboolean trash_selection = (vf->editmenu_fd_list != nullptr);
	for (GList *work = vf->editmenu_fd_list; trash_selection && work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);
		g_autofree gchar *original_path = file_util_safe_trash_original_path(fd->path);
		trash_selection = (original_path != nullptr);
		}
	if (trash_selection)
		{
		gmenu_append_action_item(trash_restore_section, _("Copy back to original location"), "win.view-file-restore-copy");
		gmenu_append_action_item(trash_restore_section, _("Move back to original location"), "win.view-file-restore-move");
		gmenu_append_action_item(trash_restore_section, _("Restore to another folder…"), "win.view-file-restore-elsewhere");
		}
	GMenu *plugins_menu = G_MENU(gtk_builder_get_object(builder, "plugins-submenu"));
	plugins_menu_populate(plugins_menu, "win.view-file-plugin-run", vf->editmenu_fd_list);

	GMenu *collections_menu = G_MENU(gtk_builder_get_object(builder, "collections-submenu"));
	submenu_add_collections_new(collections_menu, "win.view-file-collections");

	g_autoptr(GMenu) label_menu = g_menu_new();
	gmenu_append_int32_action_item(label_menu, _("Clear color label"), "win.view-file-color-label", 0);
	for (int i = 1; i <= COLOR_LABEL_COUNT; ++i)
		{
		if (!*color_label_name(i)) continue;
		g_autofree gchar *title = g_strcmp0(color_label_title(i), color_label_name(i)) == 0 ?
		                         g_strdup(color_label_title(i)) : g_strdup_printf("%s — %s", color_label_title(i), color_label_name(i));
		gmenu_append_int32_action_item(label_menu, title, "win.view-file-color-label", i);
		}
	g_autoptr(GMenu) label_section = g_menu_new();
	g_autoptr(GMenuItem) label_item = g_menu_item_new_submenu(_("Color label"), G_MENU_MODEL(label_menu));
	g_menu_append_item(label_section, label_item);
	g_menu_append_section(menu_model, nullptr, G_MENU_MODEL(label_section));

	GMenu *sort_menu = G_MENU(gtk_builder_get_object(builder, "sort-submenu"));
	for (const SortType sort_type : { SORT_NAME, SORT_NUMBER, SORT_TIME, SORT_CTIME, SORT_EXIFTIME,
	                                  SORT_EXIFTIMEDIGITIZED, SORT_MEDIA_TIME, SORT_SIZE, SORT_RATING, SORT_CLASS })
		{
		gmenu_append_int32_action_item(sort_menu, sort_type_get_text(sort_type), "win.view-file-sort", sort_type);
		}

	if (vf->collection)
		{
		gmenu_append_int32_action_item(sort_menu, sort_type_get_text(SORT_PATH), "win.view-file-sort", SORT_PATH);
		gmenu_append_int32_action_item(sort_menu, _("Collection order"), "win.view-file-sort", SORT_NONE);
		g_autoptr(GMenu) collection_menu = g_menu_new();
		g_autoptr(GMenu) info_text_menu = g_menu_new();
		gmenu_append_action_item(info_text_menu, _("Show info text"), "win.view-file-collection-show-infotext");
		gmenu_append_action_item(info_text_menu, _("Edit info text"), "win.view-file-collection-edit-infotext");
		g_autoptr(GMenuItem) info_text_item = g_menu_item_new_submenu(_("Info text"), G_MENU_MODEL(info_text_menu));
		g_menu_append_item(collection_menu, info_text_item);
		gmenu_append_action_item(collection_menu, _("Remove from collection"), "win.view-file-collection-remove");
		gmenu_append_action_item(collection_menu, _("Go to original"), "win.view-file-collection-go-to-original");
		gmenu_append_action_item(collection_menu, _("Append from collection…"), "win.view-file-collection-append");
		gmenu_append_action_item(collection_menu, _("Save collection"), "win.view-file-collection-save");
		gmenu_append_action_item(collection_menu, _("Save collection as…"), "win.view-file-collection-save-as");
		g_autoptr(GMenu) order_menu = g_menu_new();
		for (const SortType sort_type : { SORT_NAME, SORT_NUMBER, SORT_TIME, SORT_CTIME, SORT_EXIFTIME,
		                                  SORT_EXIFTIMEDIGITIZED, SORT_MEDIA_TIME, SORT_SIZE, SORT_RATING, SORT_CLASS, SORT_PATH })
			gmenu_append_int32_action_item(order_menu, sort_type_get_text(sort_type), "win.view-file-collection-sort", sort_type);
		gmenu_append_action_item(order_menu, _("Randomize"), "win.view-file-collection-randomize");
		g_autoptr(GMenuItem) order_item = g_menu_item_new_submenu(_("Change collection order"), G_MENU_MODEL(order_menu));
		g_menu_append_item(collection_menu, order_item);
		g_menu_append_section(menu_model, nullptr, G_MENU_MODEL(collection_menu));
		vf_pop_menu_set_action_enabled(vf, "view-file-collection-remove", active);
		vf_pop_menu_set_action_enabled(vf, "view-file-collection-go-to-original", active);
		vf_pop_menu_set_action_enabled(vf, "view-file-collection-edit-infotext", active);
		vf_pop_menu_set_boolean_state(vf, "view-file-collection-show-infotext", options->show_collection_infotext);
		}

	GMenu *view_specific_menu = G_MENU(gtk_builder_get_object(builder, "view-specific-section"));
	switch (vf->type)
		{
		case FILEVIEW_LIST:
			gmenu_append_action_item(view_specific_menu, _("Show thumbnails"), "win.view-file-show-thumbnails");
			vf_pop_menu_set_boolean_state(vf, "view-file-show-thumbnails", VFLIST(vf)->thumbs_enabled);
			break;
		case FILEVIEW_ICON:
			gmenu_append_action_item(view_specific_menu, _("Show filename text"), "win.view-file-show-filename-text");
			vf_pop_menu_set_boolean_state(vf, "view-file-show-filename-text", VFICON(vf)->show_text);
			break;
		}

	vf_pop_menu_set_action_enabled(vf, "view-file-plugin-run", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-view-new", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-open-archive", active && class_archive);
	vf_pop_menu_set_action_enabled(vf, "view-file-color-label", active && HAVE_EXIV2);
	vf_pop_menu_set_action_enabled(vf, "view-file-copy", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-copy-image", pane_selection ? !pane_selection->next : vf->click_fd != nullptr);
	vf_pop_menu_set_action_enabled(vf, "view-file-move", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-rename", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-copy-path", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-copy-path-unquoted", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-cut-path", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-delete", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-delete-permanent", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-enable-grouping", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-disable-grouping", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-duplicates", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-rebuild-thumbnails", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-collections", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-mark-to-selection", active);
	vf_pop_menu_set_action_enabled(vf, "view-file-selection-to-mark", active);

	if (pane_selection || options->file_ops.confirm_move_to_trash)
		{
		menu_item_include_ellipsis(G_MENU_MODEL(menu_model), "win.view-file-delete");
		}
	if (pane_selection || options->file_ops.confirm_delete)
		{
		menu_item_include_ellipsis(G_MENU_MODEL(menu_model), "win.view-file-delete-permanent");
		}

	vf_pop_menu_set_int32_state(vf, "view-file-sort", vf->sort.method);
	vf_pop_menu_set_boolean_state(vf, "view-file-sort-ascending", vf->sort.ascending);
	vf_pop_menu_set_boolean_state(vf, "view-file-sort-case", vf->sort.case_sensitive);
	vf_pop_menu_set_int32_state(vf, "view-file-view-type", vf->type);
	vf_pop_menu_set_boolean_state(vf, "view-file-show-star-rating", options->show_star_rating);

	GtkWidget *menu = popup_menu_at(menu_model, menu_parent, point.x, point.y);
	vf_popup_track(vf, menu);

	return menu;
}

static void vf_collection_actions_update(ViewFile *vf)
{
	for (const gchar *name : {"view-file-collection-append", "view-file-collection-save",
	                          "view-file-collection-save-as", "view-file-collection-sort",
	                          "view-file-collection-randomize", "view-file-collection-remove",
	                          "view-file-collection-go-to-original",
	                          "view-file-collection-show-infotext", "view-file-collection-edit-infotext"})
		vf_pop_menu_set_action_enabled(vf, name, vf->collection != nullptr);
	if (vf->layout)
		{
		auto *action = g_action_map_lookup_action(G_ACTION_MAP(vf->layout->window), "main-win-new-folder");
		if (action) g_simple_action_set_enabled(G_SIMPLE_ACTION(action), vf->collection == nullptr);
		}
}

static void vf_collection_changed_cb(CollectionData *collection, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	if (vf->layout && vf->layout->path_entry && collection->path &&
	    g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(vf->layout->path_entry)), collection->path) != 0)
		{
		layout_set_collection(vf->layout, collection);
		return;
		}
	vf_refresh_idle(vf);
}

static void vf_collection_release(ViewFile *vf)
{
	vf_marks_load_cancel(vf);
	if (!vf->collection) return;
	collection_remove_listener(vf->collection, vf_collection_changed_cb, vf);
	for (GList *work = vf->monitored_files; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		if (vf->marks_enabled) file_data_unlock(fd);
		file_data_unregister_real_time_monitor(fd);
		}
	g_clear_pointer(&vf->monitored_files, g_list_free);
	g_clear_pointer(&vf->collection_order, g_hash_table_destroy);
	g_clear_pointer(&vf->collection, collection_unref);
	vf->source = FileViewSource::DIRECTORY;
}

gboolean vf_read_source(ViewFile *vf, GList **list)
{
	vf_marks_load_cancel(vf);
	*list = nullptr;
	if (vf->source == FileViewSource::DIRECTORY)
		{
		const gboolean result = vf->dir_fd ? filelist_read(vf->dir_fd, list, nullptr) : TRUE;
		for (GList *work = *list; work;)
			{
			GList *next = work->next;
			auto *fd = static_cast<FileData *>(work->data);
			if (vd_is_collection(fd))
				{
				*list = g_list_delete_link(*list, work);
				file_data_unref(fd);
				}
			work = next;
			}
		return result;
		}

	for (GList *work = vf->monitored_files; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		if (vf->marks_enabled) file_data_unlock(fd);
		file_data_unregister_real_time_monitor(fd);
		}
	g_clear_pointer(&vf->monitored_files, g_list_free);
	g_hash_table_remove_all(vf->collection_order);
	gint position = 1;
	for (GList *work = vf->collection->list; work; work = work->next)
		{
		auto *info = static_cast<CollectInfo *>(work->data);
		FileData *fd = info->fd;
		if (g_hash_table_contains(vf->collection_order, fd)) continue;
		g_hash_table_insert(vf->collection_order, fd, GINT_TO_POINTER(position++));
		file_data_register_real_time_monitor(fd);
		vf->monitored_files = g_list_prepend(vf->monitored_files, fd);
		file_data_check_changed_files(fd);
		*list = g_list_prepend(*list, file_data_ref(fd));
		}
	*list = g_list_reverse(*list);
	return TRUE;
}

gint vf_filelist_compare(ViewFile *vf, const FileData *a, const FileData *b)
{
	if (a == b) return 0;
	if (vf->collection && vf->sort.method == SORT_PATH)
		{
		const gint result = utf8_compare(a->path, b->path, vf->sort.case_sensitive);
		return vf->sort.ascending ? result : -result;
		}
	if (vf->collection && vf->sort.method == SORT_NONE)
		{
		const gint first = GPOINTER_TO_INT(g_hash_table_lookup(vf->collection_order, a));
		const gint second = GPOINTER_TO_INT(g_hash_table_lookup(vf->collection_order, b));
		if (first != second) return vf->sort.ascending ? first - second : second - first;
		return g_strcmp0(a->path, b->path);
		}
	const gint result = filelist_sort_compare_filedata(a, b, &vf->sort);
	if (result || !vf->collection) return result;
	/* A collection can contain identical basenames from different directories. */
	return vf->sort.ascending ? g_strcmp0(a->path, b->path) : g_strcmp0(b->path, a->path);
}

GList *vf_filelist_sort(ViewFile *vf, GList *list)
{
	return g_list_sort_with_data(list, [](gconstpointer a, gconstpointer b, gpointer data)
		{
		return vf_filelist_compare(static_cast<ViewFile *>(data), static_cast<const FileData *>(a), static_cast<const FileData *>(b));
		}, vf);
}

gboolean vf_set_collection(ViewFile *vf, CollectionData *cd)
{
	if (!cd) return FALSE;
	if (vf->collection == cd) return vf_refresh(vf);
	if (vf->layout && vf->layout->image) image_prebuffer_set(vf->layout->image, nullptr);
	collection_ref(cd);
	vf_thumb_stop(vf);
	vf_star_stop(vf);
	vf_select_none(vf);
	vf_collection_release(vf);
	file_data_unref(vf->dir_fd);
	vf->dir_fd = nullptr;
	vf->source = FileViewSource::COLLECTION;
	vf->collection = cd;
	vf->collection_order = g_hash_table_new(g_direct_hash, g_direct_equal);
	vf->click_fd = nullptr;
	collection_add_listener(cd, vf_collection_changed_cb, vf);
	vf_collection_actions_update(vf);
	return vf_refresh(vf);
}

gboolean vf_refresh(ViewFile *vf)
{
	std::vector<FileData *> previous;
	for (GList *work = vf->list; work; work = work->next) previous.push_back(static_cast<FileData *>(work->data));
	gboolean ret;

	switch (vf->type)
	{
	case FILEVIEW_LIST: ret = vflist_refresh(vf); break;
	case FILEVIEW_ICON: ret = vficon_refresh(vf); break;
	default: ret = FALSE;
	}

	std::vector<FileData *> current_files;
	for (GList *work = vf->list; work; work = work->next) current_files.push_back(static_cast<FileData *>(work->data));
	if (previous != current_files && vf->layout && vf->layout->image)
		image_prebuffer_set(vf->layout->image, nullptr);

	if (vf->collection && vf->layout)
		{
		FileData *current = layout_image_get_fd(vf->layout);
		if (!current || !g_list_find(vf->list, current)) layout_image_set_index(vf->layout, 0);
		}
	return ret;
}

gboolean vf_set_fd(ViewFile *vf, FileData *dir_fd)
{
	if (!dir_fd) return FALSE;
	if (vf->dir_fd != dir_fd && vf->layout && vf->layout->image) image_prebuffer_set(vf->layout->image, nullptr);
	vf_marks_load_cancel(vf);
	vf_collection_release(vf);
	vf_collection_actions_update(vf);
	gboolean ret;

	switch (vf->type)
	{
	case FILEVIEW_LIST: ret = vflist_set_fd(vf, dir_fd); break;
	case FILEVIEW_ICON: ret = vficon_set_fd(vf, dir_fd); break;
	default: ret = FALSE;
	}

	return ret;
}

static void vf_destroy_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	vf_marks_load_cancel(vf);
	if (vf->type == FILEVIEW_ICON) vficon_scroll_cancel(vf);
	vf_thumbnail_destroy(vf);
	file_data_list_free(vf->drag_selection);

	if (vf->marks_filter_controller && vf->layout && vf->layout->window)
		{
		gtk_widget_remove_controller(vf->layout->window, vf->marks_filter_controller);
		vf->marks_filter_controller = nullptr;
		}
	if (vf->marks_filter_context_controller && vf->layout && vf->layout->window)
		{
		gtk_widget_remove_controller(vf->layout->window, vf->marks_filter_context_controller);
		vf->marks_filter_context_controller = nullptr;
		}
	if (vf->marks_filter_tooltip_id && vf->layout && vf->layout->window)
		{
		g_signal_handler_disconnect(vf->layout->window, vf->marks_filter_tooltip_id);
		vf->marks_filter_tooltip_id = 0;
		}

	if (vf->listview)
		{
		g_object_set_data(G_OBJECT(vf->listview), VIEW_FILE_DATA_KEY, nullptr);
		g_object_remove_weak_pointer(G_OBJECT(vf->listview), reinterpret_cast<gpointer *>(&vf->listview));
		vf->listview = nullptr;
		}

	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_destroy_cb(vf); break;
	case FILEVIEW_ICON: vficon_destroy_cb(vf); break;
	}

	if (vf->popup)
		{
		g_signal_handlers_disconnect_matched(G_OBJECT(vf->popup), G_SIGNAL_MATCH_DATA,
						     0, 0, nullptr, nullptr, vf);
		gtk_popover_popdown(GTK_POPOVER(vf->popup));
		gtk_widget_unparent(vf->popup);
		}

	if (vf->read_metadata_in_idle_id)
		{
		g_source_remove(vf->read_metadata_in_idle_id);
		}
	vf_collection_release(vf);
	file_data_unref(vf->dir_fd);
	g_free(vf->info);
	g_free(vf);
}

static void vf_marks_filter_toggle_cb(GtkWidget *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	vf_refresh_idle(vf);
}

static gint vf_marks_filter_at_window_coord(ViewFile *vf, GtkWidget *window, gdouble x, gdouble y)
{
	for (gint i = 0; i < FILEDATA_MARKS_SIZE; i++)
		{
		graphene_rect_t bounds;
		if (!gtk_widget_compute_bounds(vf->filter_check[i], window, &bounds)) continue;
		if (x >= bounds.origin.x && x < bounds.origin.x + bounds.size.width &&
		    y >= bounds.origin.y - bounds.size.height && y < bounds.origin.y + bounds.size.height)
			return i;
		}

	return -1;
}

static void vf_marks_filter_window_press_cb(GtkGestureClick *gesture, gint, gdouble x, gdouble y, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	GtkWidget *window = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	const gint mark = vf_marks_filter_at_window_coord(vf, window, x, y);
	if (mark < 0) return;

	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(vf->filter_check[mark]),
	                             !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(vf->filter_check[mark])));
	gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static gboolean vf_marks_filter_window_tooltip_cb(GtkWidget *window, gint x, gint y,
	                                               gboolean keyboard_mode, GtkTooltip *tooltip,
	                                               gpointer data)
{
	if (keyboard_mode) return FALSE;

	auto *vf = static_cast<ViewFile *>(data);
	const gint mark = vf_marks_filter_at_window_coord(vf, window, x, y);
	if (mark < 0) return FALSE;

	g_autofree gchar *default_text = g_strdup_printf(_("Mark %d"), mark + 1);
	g_autofree gchar *text = nullptr;
	if (options->marks_tooltips[mark] && options->marks_tooltips[mark][0] != '\0' &&
	    g_strcmp0(options->marks_tooltips[mark], default_text) != 0)
		{
		text = g_strdup_printf("%s — %s", default_text, options->marks_tooltips[mark]);
		}
	else
		{
		text = g_strdup(default_text);
		}
	gtk_tooltip_set_text(tooltip, text);
	return TRUE;
}

struct MarksTextEntry {
	gint mark_no;
	GtkWidget *edit_widget;
	GtkWidget *parent;
};

static void vf_marks_tooltip_cancel_cb(GenericDialog *gd, gpointer)
{
	generic_dialog_close(gd);
}

static void vf_marks_tooltip_ok_cb(GenericDialog *gd, gpointer data)
{
	auto mte = static_cast<MarksTextEntry *>(data);

	g_free(options->marks_tooltips[mte->mark_no]);
	options->marks_tooltips[mte->mark_no] = g_strdup(gtk_editable_get_text(GTK_EDITABLE(mte->edit_widget)));

	gtk_widget_set_tooltip_text(mte->parent, options->marks_tooltips[mte->mark_no]);

	generic_dialog_close(gd);
}

static void vf_marks_filter_on_icon_press(GtkEntry *edit_widget, GtkEntryIconPosition, GdkEvent *, gpointer)
{
	entry_set_text(edit_widget, "");
}

static void vf_marks_tooltip_help_cb(GenericDialog *, gpointer)
{
	help_window_show("GuideImageMarks.html"); // NOTRANSLATE: Documentation filename.
}

static void vf_marks_tooltip_open_dialog(GtkWidget *widget, gint mark_no)
{
	auto mte = g_new0(MarksTextEntry, 1);
	mte->mark_no = mark_no;
	mte->parent = widget;

	GenericDialog *gd = generic_dialog_new(_("Mark text"), "mark_text", widget, FALSE,
	                                       vf_marks_tooltip_cancel_cb, mte);
	generic_dialog_add_message(gd, GQ_ICON_DIALOG_QUESTION, _("Set mark text"),
	                           _("This will set or clear the mark text."), FALSE);
	generic_dialog_add_button(gd, GQ_ICON_OK, "OK",
	                          vf_marks_tooltip_ok_cb, TRUE);
	generic_dialog_add_button(gd, GQ_ICON_HELP, _("Help"),
	                          vf_marks_tooltip_help_cb, FALSE);

	GtkWidget *table = pref_table_new(gd->vbox, 3, 1, FALSE, TRUE);

	g_autofree gchar *text = g_strdup_printf("%s%d", _("Mark "), mte->mark_no + 1);
	pref_table_label(table, 0, 0, text, GTK_ALIGN_END);

	mte->edit_widget = gtk_entry_new();
	gtk_widget_set_size_request(mte->edit_widget, 300, -1);
	if (options->marks_tooltips[mte->mark_no])
		{
		entry_set_text(GTK_ENTRY(mte->edit_widget), options->marks_tooltips[mte->mark_no]);
		}
	gtk_grid_attach(GTK_GRID(table), mte->edit_widget, 1, 0, 1, 1);
	generic_dialog_attach_default(gd, mte->edit_widget);

	ui_entry_set_icon_from_icon_name(GTK_ENTRY(mte->edit_widget),
				      GTK_ENTRY_ICON_SECONDARY, GQ_ICON_CLEAR);
	gtk_entry_set_icon_tooltip_text(GTK_ENTRY(mte->edit_widget),
					GTK_ENTRY_ICON_SECONDARY, _("Clear"));
	g_signal_connect(GTK_ENTRY(mte->edit_widget), "icon-press",
	                 G_CALLBACK(vf_marks_filter_on_icon_press), nullptr);

	gtk_widget_grab_focus(mte->edit_widget);
	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void vf_marks_filter_window_context_cb(GtkGestureClick *gesture, gint, gdouble x, gdouble y, gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	GtkWidget *window = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	const gint mark = vf_marks_filter_at_window_coord(vf, window, x, y);
	if (mark < 0) return;

	gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
	vf_marks_tooltip_open_dialog(vf->filter_check[mark], mark);
}

static void vf_marks_filter_tooltip_cb(GtkGestureClick *gesture, gint, gdouble x, gdouble y, gpointer)
{
	GtkWidget *strip = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	GtkWidget *button = gtk_widget_pick(strip, x, y, GTK_PICK_DEFAULT);
	if (!GTK_IS_TOGGLE_BUTTON(button)) return;

	vf_marks_tooltip_open_dialog(button,
	                             GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "mark-number")));
}

static void vf_file_filter_history_item_cb(GtkWidget *button, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	const auto *text = static_cast<const gchar *>(g_object_get_data(G_OBJECT(button), "file-filter-text"));
	if (!text) return;

	entry_set_text(GTK_ENTRY(vf->file_filter.entry), text);
	gtk_editable_set_position(GTK_EDITABLE(vf->file_filter.entry), -1);
	vf->file_filter.selected = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "file-filter-index"));
	vf->file_filter.last_selected = vf->file_filter.selected;
	gtk_menu_button_set_active(GTK_MENU_BUTTON(vf->file_filter.history_button), FALSE);
	vf_refresh(vf);
}

static void vf_file_filter_history_rebuild(ViewFile *vf)
{
	GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scrolled), 400);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scrolled), TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), list);

	gint index = 0;
	const HistoryList *history = history_list_find_by_key("file_filter");
	if (history)
		{
		for (const std::string &item : *history)
			{
			GtkWidget *button = gtk_button_new_with_label(item.c_str());
			gtk_widget_set_halign(button, GTK_ALIGN_FILL);
			gtk_widget_add_css_class(button, "flat");
			g_object_set_data_full(G_OBJECT(button), "file-filter-text", g_strdup(item.c_str()), g_free);
			g_object_set_data(G_OBJECT(button), "file-filter-index", GINT_TO_POINTER(index++));
			g_signal_connect(button, "clicked", G_CALLBACK(vf_file_filter_history_item_cb), vf);
			gtk_box_append(GTK_BOX(list), button);
			}
		}

	GtkWidget *popover = gtk_popover_new();
	gtk_popover_set_child(GTK_POPOVER(popover), scrolled);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(vf->file_filter.history_button), popover);
	gtk_widget_set_sensitive(vf->file_filter.history_button, index > 0);
}

static void vf_file_filter_save_cb(GtkEntry *entry, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	const char *entry_text = gtk_editable_get_text(GTK_EDITABLE(entry));

	if (entry_text[0] != '\0')
		{
		history_list_add_to_key("file_filter", entry_text, 10);
		vf_file_filter_history_rebuild(vf);
		vf->file_filter.selected = 0;
		vf->file_filter.last_selected = 0;
		}
	else if (vf->file_filter.last_selected >= 0)
		{
		HistoryList *history = history_list_find_by_key("file_filter");
		if (history && vf->file_filter.last_selected < static_cast<gint>(history->size()))
			{
			auto item = std::next(history->cbegin(), vf->file_filter.last_selected);
			const std::string remove_text = *item;
			history_list_item_remove("file_filter", remove_text.c_str());
			vf_file_filter_history_rebuild(vf);
			}

		vf->file_filter.selected = -1;
		vf->file_filter.last_selected = -1;
		}

	vf_refresh(vf);
}

static void vf_file_filter_cb(GtkEditable *, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	vf->file_filter.selected = -1;
	vf_refresh(vf);
}

static gboolean vf_file_filter_press_cb(GtkWidget *widget, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	vf->file_filter.last_selected = vf->file_filter.selected;

	gtk_widget_grab_focus(widget);

	return TRUE;
}

static void vf_gesture_press_cb(GtkGestureClick *gesture, gint n_press, gdouble x, gdouble y, gpointer data)
{
	ViewFileMouseButtonEvent event{
		gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture)),
		gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)),
		x,
		y,
		gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture)),
		n_press
	};
	auto *vf = static_cast<ViewFile *>(data);
	vf_press_cb(vf, event);

	if (event.button == GDK_BUTTON_SECONDARY ||
	    (vf->type == FILEVIEW_LIST && VFLIST(vf)->range_selection))
		{
		gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
		}
}

static void vf_gesture_release_cb(GtkGestureClick *gesture, gint n_press, gdouble x, gdouble y, gpointer data)
{
	ViewFileMouseButtonEvent event{
		gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture)),
		gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)),
		x,
		y,
		gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture)),
		n_press
	};
	vf_release_cb(static_cast<ViewFile *>(data), event);
}

static void vf_file_filter_gesture_press_cb(GtkGestureClick *gesture, gint, gdouble, gdouble, gpointer data)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	vf_file_filter_press_cb(widget, data);
}

static GtkWidget *vf_marks_filter_init(ViewFile *vf)
{
	GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkGesture *tooltip_gesture = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(tooltip_gesture), GDK_BUTTON_SECONDARY);
	g_signal_connect(tooltip_gesture, "released", G_CALLBACK(vf_marks_filter_tooltip_cb), nullptr);
	gtk_widget_add_controller(hbox, GTK_EVENT_CONTROLLER(tooltip_gesture));

	gint i;

	for (i = 0; i < FILEDATA_MARKS_SIZE ; i++)
		{
		GtkWidget *button = gtk_toggle_button_new();
		gtk_widget_set_can_target(button, FALSE);
		gtk_widget_add_css_class(button, "marks-filter-button");
		g_object_set_data(G_OBJECT(button), "mark-number", GINT_TO_POINTER(i));
		gtk_box_append(GTK_BOX(hbox), button);
		g_signal_connect(G_OBJECT(button), "toggled",
			 G_CALLBACK(vf_marks_filter_toggle_cb), vf);

		gtk_widget_set_tooltip_text(button, options->marks_tooltips[i]);

		vf->filter_check[i] = button;
		}

	return hbox;
}

void vf_file_filter_set(ViewFile *vf, gboolean enable)
{
	gtk_widget_set_visible(vf->file_filter.control, enable);
	gtk_widget_set_visible(vf->file_filter.frame, enable);

	vf_refresh(vf);
}

struct FileFilterMenuData
{
	ViewFile *vf;
	GSimpleActionGroup *action_group;
	GtkWidget *rating_buttons[FORMAT_RATING_COUNT];
	gboolean updating_rating_buttons;
};

static void file_filter_menu_data_free(gpointer data)
{
	auto *menu_data = static_cast<FileFilterMenuData *>(data);
	if (menu_data->action_group) g_object_unref(menu_data->action_group);
	g_free(menu_data);
}

static gint file_filter_action_get_index(GAction *action)
{
	const gchar *name = g_action_get_name(action);
	const gchar *index_string = g_strrstr(name, "-");

	return index_string ? static_cast<gint>(g_ascii_strtoll(index_string + 1, nullptr, 10)) : -1;
}

static void vf_file_filter_class_change_state_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	const gint i = file_filter_action_get_index(G_ACTION(action));

	if (i >= 0 && i < FILE_FORMAT_CLASSES)
		{
		options->class_filter[i] = g_variant_get_boolean(state);
		g_simple_action_set_state(action, state);
		vf_refresh(static_cast<FileFilterMenuData *>(data)->vf);
		}
}

static void vf_file_filter_rating_toggled_cb(GtkCheckButton *button, gpointer data)
{
	auto *menu_data = static_cast<FileFilterMenuData *>(data);
	if (menu_data->updating_rating_buttons) return;

	const gint i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "rating-index"));

	if (i >= 0 && i < FORMAT_RATING_COUNT)
		{
		const guint rating_bit = 1U << i;
		options->rating_filter = gtk_check_button_get_active(button) ? (options->rating_filter | rating_bit) : (options->rating_filter & ~rating_bit);
		vf_refresh(menu_data->vf);
		}
}

template<gboolean state>
static void vf_file_filter_class_set_all_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *menu_data = static_cast<FileFilterMenuData *>(data);

	for (gint i = 0; i < FILE_FORMAT_CLASSES; i++)
		{
		options->class_filter[i] = state;

		g_autofree gchar *action_name = g_strdup_printf("class-%d", i);
		auto *class_action = g_action_map_lookup_action(G_ACTION_MAP(menu_data->action_group), action_name);
		// Set the menu state directly; invoking each change handler refreshes the
		// list with a partly updated filter and can select rows about to disappear.
		g_simple_action_set_state(G_SIMPLE_ACTION(class_action), g_variant_new_boolean(state));
		}

	vf_refresh(menu_data->vf);
}

template<gboolean state>
static void vf_file_filter_rating_set_all_cb(GtkWidget *, gpointer data)
{
	auto *menu_data = static_cast<FileFilterMenuData *>(data);

	options->rating_filter = state ? 0x00FFFF : 0;
	menu_data->updating_rating_buttons = TRUE;
	for (gint i = 0; i < FORMAT_RATING_COUNT; i++)
		{
		gtk_check_button_set_active(GTK_CHECK_BUTTON(menu_data->rating_buttons[i]), state);
		}
	menu_data->updating_rating_buttons = FALSE;

	vf_refresh(menu_data->vf);
}

template<gboolean state>
static void vf_file_filter_add_rating_set_all(GtkWidget *parent_box, const char *label, gpointer data)
{
	GtkWidget *button = gtk_button_new_with_label(label);
	gtk_button_set_has_frame(GTK_BUTTON(button), FALSE);
	g_signal_connect(button, "clicked", G_CALLBACK(vf_file_filter_rating_set_all_cb<state>), data);
	gtk_box_append(GTK_BOX(parent_box), button);
}

static void vf_file_filter_rating_greater_equal_cb(GtkWidget *item, gpointer data)
{
	auto *menu_data = static_cast<FileFilterMenuData *>(data);
	const gint minimum_index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "rating-index"));

	options->rating_filter = 0;
	menu_data->updating_rating_buttons = TRUE;
	for (gint i = 0; i < FORMAT_RATING_COUNT; i++)
		{
		const gboolean selected = i >= minimum_index;
		gtk_check_button_set_active(GTK_CHECK_BUTTON(menu_data->rating_buttons[i]), selected);
		if (selected) options->rating_filter |= 1U << i;
		}
	menu_data->updating_rating_buttons = FALSE;
	vf_refresh(menu_data->vf);
	gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(item), "rating-popover")));
}

static GtkWidget *class_filter_popover_new(ViewFile *vf)
{
	g_autoptr(GMenu) menu = g_menu_new();
	g_autoptr(GMenu) class_section = g_menu_new();
	g_autoptr(GMenu) actions_section = g_menu_new();

	auto *menu_data = g_new(FileFilterMenuData, 1);
	menu_data->vf = vf;
	menu_data->action_group = g_simple_action_group_new();

	for (int i = 0; i < FILE_FORMAT_CLASSES; i++)
		{
		g_autofree gchar *action_name = g_strdup_printf("class-%d", i);
		g_autofree gchar *detailed_action_name = g_strdup_printf("file-filter.%s", action_name);
		g_autoptr(GSimpleAction) action = g_simple_action_new_stateful(action_name, nullptr, g_variant_new_boolean(options->class_filter[i]));

		g_signal_connect(action, "change-state", G_CALLBACK(vf_file_filter_class_change_state_cb), menu_data);
		g_action_map_add_action(G_ACTION_MAP(menu_data->action_group), G_ACTION(action));
		g_menu_append(class_section, format_class_list[i], detailed_action_name);
		}

	g_autoptr(GSimpleAction) select_all_action = g_simple_action_new("class-select-all", nullptr);
	g_autoptr(GSimpleAction) select_none_action = g_simple_action_new("class-select-none", nullptr);
	g_signal_connect(select_all_action, "activate", G_CALLBACK(vf_file_filter_class_set_all_cb<TRUE>), menu_data);
	g_signal_connect(select_none_action, "activate", G_CALLBACK(vf_file_filter_class_set_all_cb<FALSE>), menu_data);
	g_action_map_add_action(G_ACTION_MAP(menu_data->action_group), G_ACTION(select_all_action));
	g_action_map_add_action(G_ACTION_MAP(menu_data->action_group), G_ACTION(select_none_action));

	g_menu_append_section(menu, nullptr, G_MENU_MODEL(class_section));
	g_menu_append(actions_section, _("Select all"), "file-filter.class-select-all");
	g_menu_append(actions_section, _("Select none"), "file-filter.class-select-none");
	g_menu_append_section(menu, nullptr, G_MENU_MODEL(actions_section));

	GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	gtk_widget_insert_action_group(popover, "file-filter", G_ACTION_GROUP(menu_data->action_group));
	g_object_set_data_full(G_OBJECT(popover), "file-filter-menu-data", menu_data, file_filter_menu_data_free);

	return popover;
}

static GtkWidget *rating_filter_popover_new(ViewFile *vf)
{
	auto *menu_data = g_new0(FileFilterMenuData, 1);
	menu_data->vf = vf;

	GtkWidget *popover = gtk_popover_new();
	GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_popover_set_child(GTK_POPOVER(popover), vbox);

	for (int i = 0; i < FORMAT_RATING_COUNT; i++)
		{
		GtkWidget *button = gtk_check_button_new_with_label(_(format_rating_list[i]));
		gtk_check_button_set_active(GTK_CHECK_BUTTON(button), options->rating_filter & (1U << i));
		g_object_set_data(G_OBJECT(button), "rating-index", GINT_TO_POINTER(i));
		g_signal_connect(button, "toggled", G_CALLBACK(vf_file_filter_rating_toggled_cb), menu_data);
		gtk_widget_set_margin_start(button, PREF_PAD_SPACE);
		gtk_widget_set_margin_end(button, PREF_PAD_SPACE);
		gtk_widget_set_margin_top(button, PREF_PAD_GAP);
		gtk_widget_set_margin_bottom(button, PREF_PAD_GAP);
		gtk_box_append(GTK_BOX(vbox), button);
		menu_data->rating_buttons[i] = button;

		if (i >= 2)
			{
			gtk_widget_set_tooltip_text(button, _("Right-click for comparison options"));
			GtkWidget *comparison_popover = gtk_popover_new();
			gtk_widget_set_parent(comparison_popover, button);
			g_signal_connect_swapped(button, "destroy", G_CALLBACK(gtk_widget_unparent), comparison_popover);
			g_autofree gchar *comparison_label = g_strdup_printf(">= %s", _(format_rating_list[i]));
			GtkWidget *comparison_item = gtk_button_new_with_label(comparison_label);
			gtk_button_set_has_frame(GTK_BUTTON(comparison_item), FALSE);
			g_object_set_data(G_OBJECT(comparison_item), "rating-index", GINT_TO_POINTER(i));
			g_object_set_data(G_OBJECT(comparison_item), "rating-popover", comparison_popover);
			g_signal_connect(comparison_item, "clicked", G_CALLBACK(vf_file_filter_rating_greater_equal_cb), menu_data);
			gtk_popover_set_child(GTK_POPOVER(comparison_popover), comparison_item);

			GtkGesture *gesture = gtk_gesture_click_new();
			gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_SECONDARY);
			g_signal_connect(gesture, "released", G_CALLBACK(+[](GtkGestureClick *, gint, gdouble, gdouble, gpointer data)
				{
				gtk_popover_popup(GTK_POPOVER(data));
				}), comparison_popover);
			gtk_widget_add_controller(button, GTK_EVENT_CONTROLLER(gesture));
			}
		}

	gtk_box_append(GTK_BOX(vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

	vf_file_filter_add_rating_set_all<TRUE>(vbox, _("Select all"), menu_data);
	vf_file_filter_add_rating_set_all<FALSE>(vbox, _("Ignore Rating"), menu_data);

	g_object_set_data_full(G_OBJECT(popover), "file-filter-menu-data", menu_data, file_filter_menu_data_free);

	return popover;
}

static GtkWidget *file_filter_menu_button_new(const gchar *label_text, const gchar *tooltip_text, GtkWidget *popover)
{
	GtkWidget *button = gtk_menu_button_new();
	GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_GAP);
	GtkWidget *label = gtk_label_new(label_text);
	GtkWidget *icon = ui_image_new_from_icon_name(GQ_ICON_PAN_DOWN);

	gtk_box_append(GTK_BOX(content), label);
	gtk_box_append(GTK_BOX(content), icon);
	gtk_menu_button_set_child(GTK_MENU_BUTTON(button), content);
	gtk_widget_set_tooltip_text(button, tooltip_text);

	gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), popover);

	return button;
}

static void case_sensitive_cb(GtkWidget *widget, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	vf->file_filter.case_sensitive = gtk_check_button_get_active(GTK_CHECK_BUTTON(widget));
	vf_refresh(vf);
}

static gboolean file_filter_escape_cb(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state, gpointer data)
{
	if (keyval != GDK_KEY_Escape || (state & gtk_accelerator_get_default_mod_mask())) return FALSE;
	auto *vf = static_cast<ViewFile *>(data);
	return gtk_widget_grab_focus(vf->listview);
}

static void file_filter_clear_cb(GtkEntry *entry, GtkEntryIconPosition pos, GdkEvent *, gpointer)
{
	if (pos != GTK_ENTRY_ICON_SECONDARY) return;

	entry_set_text(entry, "");
	gtk_widget_grab_focus(GTK_WIDGET(entry));
}

static void vf_color_label_filter_cb(GtkCheckButton *button, gpointer data)
{
	if (!gtk_check_button_get_active(button)) return;
	auto *vf = static_cast<ViewFile *>(data);
	const guint selected = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "color-label-filter"));
	vf->color_label_filter = selected > 0 && selected <= COLOR_LABEL_OTHER + 1 ? 1U << (selected - 1) : 0;
	vf_refresh(vf);
}

static GtkWidget *color_label_filter_popover_new(ViewFile *vf)
{
	GtkWidget *popover = gtk_popover_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_popover_set_child(GTK_POPOVER(popover), box);
	GtkCheckButton *group = nullptr;
	for (int i = 0; i <= COLOR_LABEL_OTHER + 1; ++i)
		{
		GtkWidget *button = gtk_check_button_new_with_label(i ? color_label_title(i - 1) : _("All labels"));
		if (group) gtk_check_button_set_group(GTK_CHECK_BUTTON(button), group);
		else group = GTK_CHECK_BUTTON(button);
		gtk_check_button_set_active(GTK_CHECK_BUTTON(button), i == 0);
		g_object_set_data(G_OBJECT(button), "color-label-filter", GUINT_TO_POINTER(i));
		g_signal_connect(button, "toggled", G_CALLBACK(vf_color_label_filter_cb), vf);
		gtk_widget_set_margin_start(button, PREF_PAD_SPACE);
		gtk_widget_set_margin_end(button, PREF_PAD_SPACE);
		gtk_widget_set_margin_top(button, PREF_PAD_GAP);
		gtk_widget_set_margin_bottom(button, PREF_PAD_GAP);
		gtk_box_append(GTK_BOX(box), button);
		}
	return popover;
}

static GtkWidget *vf_file_filter_init(ViewFile *vf)
{
	GtkWidget *frame = gtk_frame_new(nullptr);
	GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

	vf->file_filter.control = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	vf->file_filter.entry = gtk_entry_new();
	GtkEventController *escape_controller = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(escape_controller, GTK_PHASE_BUBBLE);
	g_signal_connect(escape_controller, "key-pressed", G_CALLBACK(file_filter_escape_cb), vf);
	gtk_widget_add_controller(vf->file_filter.entry, escape_controller);
	vf->file_filter.selected = -1;
	vf->file_filter.last_selected = -1;
	gtk_widget_set_tooltip_text(vf->file_filter.control, _("Use regular expressions"));
	gtk_box_append(GTK_BOX(vf->file_filter.control), vf->file_filter.entry);

	ui_entry_set_icon_from_icon_name(GTK_ENTRY(vf->file_filter.entry), GTK_ENTRY_ICON_SECONDARY, GQ_ICON_CLEAR);
	gtk_entry_set_icon_tooltip_text(GTK_ENTRY(vf->file_filter.entry), GTK_ENTRY_ICON_SECONDARY, _("Clear"));
	g_signal_connect(GTK_ENTRY(vf->file_filter.entry), "icon-press",
	                 G_CALLBACK(file_filter_clear_cb), nullptr);

	vf->file_filter.history_button = gtk_menu_button_new();
	ui_menu_button_set_icon_name(GTK_MENU_BUTTON(vf->file_filter.history_button), GQ_ICON_PAN_DOWN);
	gtk_widget_set_tooltip_text(vf->file_filter.history_button, _("Show filter history"));
	gtk_widget_set_can_focus(vf->file_filter.history_button, FALSE);
	gtk_box_append(GTK_BOX(vf->file_filter.control), vf->file_filter.history_button);
	vf_file_filter_history_rebuild(vf);

	const HistoryList *history_list = history_list_find_by_key("file_filter");
	if (history_list && !history_list->empty())
		{
		entry_set_text(GTK_ENTRY(vf->file_filter.entry), history_list->front().c_str());
		vf->file_filter.selected = 0;
		}

	g_signal_connect(G_OBJECT(vf->file_filter.entry), "activate",
		G_CALLBACK(vf_file_filter_save_cb), vf);

	g_signal_connect(G_OBJECT(vf->file_filter.entry), "changed",
		G_CALLBACK(vf_file_filter_cb), vf);

	GtkGesture *filter_gesture = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(filter_gesture), 0);
	g_signal_connect(filter_gesture, "pressed", G_CALLBACK(vf_file_filter_gesture_press_cb), vf);
	gtk_widget_add_controller(vf->file_filter.entry, GTK_EVENT_CONTROLLER(filter_gesture));

	gtk_box_append(GTK_BOX(hbox), vf->file_filter.control);
	gtk_frame_set_child(GTK_FRAME(frame), hbox);

	GtkWidget *case_sensitive = gtk_check_button_new_with_label(_("Case"));
	gtk_box_append(GTK_BOX(hbox), case_sensitive);
	gtk_widget_set_tooltip_text(case_sensitive, _("Case sensitive"));
	g_signal_connect(G_OBJECT(case_sensitive), "toggled", G_CALLBACK(case_sensitive_cb), vf);

	GtkWidget *class_button = file_filter_menu_button_new(_("Class"), _("Select Class filter"), class_filter_popover_new(vf));
	gtk_box_append(GTK_BOX(hbox), class_button);

	GtkWidget *rating_button = file_filter_menu_button_new(_("Rating"), _("Select Rating filter"), rating_filter_popover_new(vf));
	gtk_box_append(GTK_BOX(hbox), rating_button);
	GtkWidget *label_filter = file_filter_menu_button_new(_("Label"), _("Filter by color label"), color_label_filter_popover_new(vf));
	gtk_box_append(GTK_BOX(hbox), label_filter);

	return frame;
}

void vf_mark_filter_toggle(ViewFile *vf, gint mark)
{
	gint n = mark - 1;
	auto *filter_button = GTK_TOGGLE_BUTTON(vf->filter_check[n]);
	gtk_toggle_button_set_active(filter_button, !gtk_toggle_button_get_active(filter_button));
}

ViewFile *vf_new(FileViewType type, FileData *dir_fd)
{
	ViewFile *vf;

	vf = g_new0(ViewFile, 1);

	vf->type = type;
	vf->sort = { SORT_NAME, TRUE, FALSE };
	vf->read_metadata_in_idle_id = 0;

	vf->scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(vf->scrolled), true);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(vf->scrolled),
				       GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);

	vf->filter = vf_marks_filter_init(vf);
	vf->file_filter.frame = vf_file_filter_init(vf);

	vf->widget = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_append(GTK_BOX(vf->widget), vf->filter);
	gtk_box_append(GTK_BOX(vf->widget), vf->file_filter.frame);
	gtk_widget_set_hexpand(vf->scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vf->widget))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(vf->scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vf->widget))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(vf->widget), vf->scrolled);

	g_signal_connect(G_OBJECT(vf->widget), "destroy",
			 G_CALLBACK(vf_destroy_cb), vf);

	switch (type)
	{
	case FILEVIEW_LIST: vf = vflist_new(vf); break;
	case FILEVIEW_ICON: vf = vficon_new(vf); break;
	}
	g_object_add_weak_pointer(G_OBJECT(vf->listview), reinterpret_cast<gpointer *>(&vf->listview));
	g_object_set_data(G_OBJECT(vf->listview), VIEW_FILE_DATA_KEY, vf);

	auto add_view_controllers = [vf](GtkWidget *view)
	{
		GtkEventController *key_controller = gtk_event_controller_key_new();
		/* Handle icon navigation before GtkGridView's own shortcuts, which
		 * otherwise consume Ctrl+arrow as scrolling. List view uses GTK navigation. */
		if (vf->type == FILEVIEW_ICON) gtk_event_controller_set_propagation_phase(key_controller, GTK_PHASE_CAPTURE);
		g_signal_connect(key_controller, "key-pressed", G_CALLBACK(vf_press_key_cb), vf);
		gtk_widget_add_controller(view, key_controller);

		GtkGesture *gesture = gtk_gesture_click_new();
		gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), 0);
		gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture), GTK_PHASE_CAPTURE);
		g_signal_connect(gesture, "pressed", G_CALLBACK(vf_gesture_press_cb), vf);
		g_signal_connect(gesture, "released", G_CALLBACK(vf_gesture_release_cb), vf);
		gtk_widget_add_controller(view, GTK_EVENT_CONTROLLER(gesture));
	};

	add_view_controllers(vf->listview);
	if (type == FILEVIEW_LIST)
		{
		add_view_controllers(vflist_get_details_view(vf));
		gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(vf->scrolled), GTK_POLICY_NEVER, GTK_POLICY_NEVER);
		gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(vf->scrolled), vflist_get_view_widget(vf));
		}
	else
		{
		gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(vf->scrolled), vf->listview);
		}

	vf_thumbnail_init(vf);
	vf_dnd_init(vf);

	if (dir_fd) vf_set_fd(vf, dir_fd);

	return vf;
}

void vf_set_status_func(ViewFile *vf, void (*func)(ViewFile *vf, gpointer data), gpointer data)
{
	vf->func_status = func;
	vf->data_status = data;
}

void vf_set_thumb_status_func(ViewFile *vf, void (*func)(ViewFile *vf, gdouble val, const gchar *text, gpointer data), gpointer data)
{
	vf->func_thumb_status = func;
	vf->data_thumb_status = data;
}

void vf_thumb_set(ViewFile *vf, gboolean enable)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_thumb_set(vf, enable); break;
	case FILEVIEW_ICON: /*vficon_thumb_set(vf, enable);*/ break;
	}
}


static gboolean vf_thumb_next(ViewFile *vf);

static gdouble vf_read_metadata_in_idle_progress(ViewFile *vf)
{
	gint count = 0;
	gint done = 0;

	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_read_metadata_progress_count(vf->list, count, done); break;
	case FILEVIEW_ICON: vficon_read_metadata_progress_count(vf->list, count, done); break;
	}

	return static_cast<gdouble>(done) / count;
}

void vf_set_thumb_fd(ViewFile *vf, FileData *fd)
{
	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_set_thumb_fd(vf, fd); break;
	case FILEVIEW_ICON: vficon_set_thumb_fd(vf, fd); break;
	}
}

static void vf_thumb_status(ViewFile *vf, gdouble val, const gchar *text)
{
	if (vf->func_thumb_status)
		{
		vf->func_thumb_status(vf, val, text, vf->data_thumb_status);
		}
}

static void vf_thumb_do(ViewFile *vf, FileData *fd)
{
	if (!fd) return;

	vf_set_thumb_fd(vf, fd);
	vf_thumbnail_loaded(vf, fd);
	vf_thumb_status(vf, vf_thumbnail_progress(vf), _("Loading thumbs…"));
}

void vf_thumb_cleanup(ViewFile *vf)
{
	vf_thumb_status(vf, 0.0, nullptr);

	vf->thumbs_running = FALSE;

	vf_thumbnail_cancel_loads(vf);
	vf_thumbnail_trim();
}

void vf_thumb_stop(ViewFile *vf)
{
	if (vf->thumbs_running) vf_thumb_cleanup(vf);
}

/**
 * @brief Starts thumbnail loads until enough run in parallel or none are left
 */
static void vf_thumb_fill(ViewFile *vf)
{
	while (vf_thumbnail_loads(vf) < vf_thumbnail_max_loads() && vf_thumb_next(vf));
}

static void vf_thumb_common_cb(ThumbLoader *tl, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	FileData *fd = vf_thumbnail_load_finished(vf, tl);
	if (fd) vf_thumb_do(vf, fd);
	thumb_loader_free(tl);

	vf_thumb_fill(vf);
}

static void vf_thumb_error_cb(ThumbLoader *tl, gpointer data)
{
	vf_thumb_common_cb(tl, data);
}

static void vf_thumb_done_cb(ThumbLoader *tl, gpointer data)
{
	vf_thumb_common_cb(tl, data);
}

static gboolean vf_thumb_next(ViewFile *vf)
{
	FileData *fd = nullptr;

	if (!gtk_widget_get_realized(vf->listview))
		{
		vf_thumb_cleanup(vf);
		return FALSE;
		}

	fd = vf_thumbnail_next(vf);

	if (!fd)
		{
		/* done when the last running load finishes */
		if (vf_thumbnail_loads(vf) == 0) vf_thumb_cleanup(vf);
		return FALSE;
		}

	gint request_width;
	gint request_height;
	vf_thumb_request_size(vf, request_width, request_height);
	ThumbLoader *tl = thumb_loader_new(request_width, request_height);
	thumb_loader_set_callbacks(tl,
				   vf_thumb_done_cb,
				   vf_thumb_error_cb,
				   nullptr,
				   vf);
	vf_thumbnail_load_started(vf, tl, fd);

	if (!thumb_loader_start(tl, fd))
		{
		/* set icon to unknown, continue */
		DEBUG_LOG(DebugCategory::THUMBNAILS, 1, "thumb loader start failed %s", fd->path);
		vf_thumbnail_load_finished(vf, tl);
		thumb_loader_free(tl);
		vf_thumb_do(vf, fd);
		}

	return TRUE;
}

static void vf_thumb_reset_all(ViewFile *vf)
{
	GList *work;

	for (work = vf->list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);
		if (fd->thumb_pixbuf)
			{
			g_object_unref(fd->thumb_pixbuf);
			fd->thumb_pixbuf = nullptr;
			}
		}
}

void vf_thumb_continue(ViewFile *vf)
{
	if (vf->thumbs_running || (vf->type == FILEVIEW_LIST && !VFLIST(vf)->thumbs_enabled)) return;
	vf->thumbs_running = TRUE;
	vf_thumb_fill(vf);
}

void vf_thumb_request_size(ViewFile *vf, gint &width, gint &height)
{
	const gint scale = (vf->type == FILEVIEW_ICON && vf->listview) ? gtk_widget_get_scale_factor(vf->listview) : 1;

	width = options->thumbnails.size.width * scale;
	height = options->thumbnails.size.height * scale;
}

void vf_thumb_update(ViewFile *vf)
{
	vf_thumb_stop(vf);
	vf_thumbnail_rebuild(vf);

	if (vf->type == FILEVIEW_LIST && !VFLIST(vf)->thumbs_enabled) return;

	vf_thumb_status(vf, 0.0, _("Loading thumbs…"));

	if (thumb_format_changed)
		{
		vf_thumb_reset_all(vf);
		thumb_format_changed = FALSE;
		}

	/* The rebuild scheduled a viewport update, which starts the loads once the
	 * view has its new size and has scrolled to the selected file. */
}

void vf_star_cleanup(ViewFile *vf)
{
	g_clear_handle_id(&vf->stars_id, g_source_remove);
	vf->stars_filedata = nullptr;
}

void vf_star_stop(ViewFile *vf)
{
	vf_star_cleanup(vf);
}

static void vf_set_star_fd(ViewFile *vf, FileData *fd)
{
	if (!fd) return;

	switch (vf->type)
		{
		case FILEVIEW_LIST: vflist_set_star_fd(vf, fd); break;
		case FILEVIEW_ICON: vficon_set_star_fd(vf, fd); break;
		default: break;
		}
}

static gboolean vf_stars_cb(gpointer data);

static gboolean vf_star_next(ViewFile *vf)
{
	FileData *fd = nullptr;

	switch (vf->type)
		{
		case FILEVIEW_LIST: fd = vflist_star_next_fd(vf); break;
		case FILEVIEW_ICON: fd = vficon_star_next_fd(vf); break;
		default: break;
		}

	if (!fd)
		{
		/* done */
		vf_star_cleanup(vf);
		return FALSE;
		}

	vf->stars_filedata = fd;

	if (vf->stars_id == 0)
		{
		vf->stars_id = g_idle_add_full(G_PRIORITY_LOW, vf_stars_cb, vf, nullptr);
		}

	return TRUE;
}

static gboolean vf_stars_cb(gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	FileData *fd = vf->stars_filedata;
	if (!fd) return G_SOURCE_REMOVE;

	read_rating_data(fd);

	vf_set_star_fd(vf, fd);

	if (!vf_star_next(vf))
		{
		vf->stars_filedata = nullptr;
		vf->stars_id = 0;
		return G_SOURCE_REMOVE;
		}

	return G_SOURCE_CONTINUE;
}

void vf_star_update(ViewFile *vf)
{
	vf_star_stop(vf);

	if (!options->show_star_rating)
		{
		return;
		}

	vf_star_next(vf);
}

void vf_marks_load_cancel(ViewFile *vf)
{
	if (vf->marks_load_idle_id) g_source_remove(vf->marks_load_idle_id);
	vf->marks_load_idle_id = 0;
	if (vf->marks_load_queue)
		{
		static const auto vf_marks_load_cancel_file_data_unref = [](gpointer data)
		{
			file_data_unref(static_cast<FileData *>(data));
		};
		g_queue_free_full(vf->marks_load_queue, vf_marks_load_cancel_file_data_unref);
		vf->marks_load_queue = nullptr;
		}
	g_clear_pointer(&vf->marks_load_pending, g_hash_table_destroy);
}

static gboolean vf_marks_load_idle_cb(gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	// One file per iteration lets input and drawing run between metadata reads.
	auto *fd = static_cast<FileData *>(g_queue_pop_head(vf->marks_load_queue));
	if (fd)
		{
		g_hash_table_remove(vf->marks_load_pending, fd);
		file_data_get_marks(fd);
		if (vf->listview)
			{
			switch (vf->type)
				{
				case FILEVIEW_LIST: vflist_set_marks_fd(vf, fd); break;
				case FILEVIEW_ICON: vficon_set_thumb_fd(vf, fd); break;
				}
			}
		file_data_unref(fd);
		}
	if (!g_queue_is_empty(vf->marks_load_queue)) return G_SOURCE_CONTINUE;
	vf->marks_load_idle_id = 0;
	return G_SOURCE_REMOVE;
}

gboolean vf_mark_get_for_display(ViewFile *vf, FileData *fd, gint mark)
{
	FileData::GetMarkFunc get_mark = nullptr;
	file_data_get_registered_mark_func(mark, &get_mark, nullptr, nullptr);
	if (vf->marks_enabled && get_mark && !(fd->valid_marks & (1 << mark)))
		{
		if (!vf->marks_load_queue) vf->marks_load_queue = g_queue_new();
		if (!vf->marks_load_pending) vf->marks_load_pending = g_hash_table_new(g_direct_hash, g_direct_equal);
		if (g_hash_table_add(vf->marks_load_pending, fd))
			{
			g_queue_push_tail(vf->marks_load_queue, file_data_ref(fd));
			}
		if (!vf->marks_load_idle_id)
			{
			vf->marks_load_idle_id = g_idle_add_full(G_PRIORITY_LOW, vf_marks_load_idle_cb, vf, nullptr);
			}
		}
	return !!(fd->marks & (1 << mark));
}

void vf_marks_set(ViewFile *vf, gboolean enable)
{
	gboolean changed = (vf->marks_enabled != enable);

	gtk_widget_set_visible(vf->filter, enable);

	if (!changed) return;

	vf->marks_enabled = enable;
	if (!enable) vf_marks_load_cancel(vf);

	switch (vf->type)
	{
	case FILEVIEW_LIST: vflist_marks_set(vf, enable); break;
	case FILEVIEW_ICON: vficon_marks_set(vf, enable); break;
	}

	vf_refresh_idle(vf);
}

guint vf_marks_get_filter(ViewFile *vf)
{
	guint ret = 0;
	gint i;
	if (!vf->marks_enabled) return 0;

	for (i = 0; i < FILEDATA_MARKS_SIZE ; i++)
		{
		if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(vf->filter_check[i])))
			{
			ret |= 1 << i;
			}
		}
	return ret;
}

GRegex *vf_file_filter_get_filter(ViewFile *vf)
{
	if (!gtk_widget_get_visible(vf->file_filter.control))
		{
		return g_regex_new("", static_cast<GRegexCompileFlags>(0), static_cast<GRegexMatchFlags>(0), nullptr);
		}

	const gchar *file_filter_text = gtk_editable_get_text(GTK_EDITABLE(vf->file_filter.entry));
	if (file_filter_text[0] == '\0')
		{
		return g_regex_new("", static_cast<GRegexCompileFlags>(0), static_cast<GRegexMatchFlags>(0), nullptr);
		}

	g_autoptr(GError) error = nullptr;
	GRegex *ret = g_regex_new(file_filter_text, vf->file_filter.case_sensitive ? static_cast<GRegexCompileFlags>(0) : G_REGEX_CASELESS, static_cast<GRegexMatchFlags>(0), &error);
	if (error)
		{
		log_printf("Error: could not compile regular expression %s\n%s\n", file_filter_text, error->message); // NOTRANSLATE: Diagnostic message.
		ret = g_regex_new("", static_cast<GRegexCompileFlags>(0), static_cast<GRegexMatchFlags>(0), nullptr);
		}

	return ret;
}

guint vf_class_get_filter(ViewFile *vf)
{
	guint ret = 0;
	gint i;

	if (!gtk_widget_get_visible(vf->file_filter.control))
		{
		return G_MAXUINT;
		}

	for ( i = 0; i < FILE_FORMAT_CLASSES; i++)
		{
		if (options->class_filter[i])
			{
			ret |= 1 << i;
			}
		}

	return ret;
}

void vf_set_layout(ViewFile *vf, LayoutWindow *layout)
{
	vf->layout = layout;
	if (vf->type == FILEVIEW_LIST) vflist_restore_divider_position(vf);
	if (layout && layout->window)
		{
		GtkGesture *gesture = gtk_gesture_click_new();
		gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_PRIMARY);
		gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture), GTK_PHASE_CAPTURE);
		g_signal_connect(gesture, "pressed", G_CALLBACK(vf_marks_filter_window_press_cb), vf);
		vf->marks_filter_controller = GTK_EVENT_CONTROLLER(gesture);
		gtk_widget_add_controller(layout->window, vf->marks_filter_controller);

		GtkGesture *context_gesture = gtk_gesture_click_new();
		gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(context_gesture), GDK_BUTTON_SECONDARY);
		gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(context_gesture), GTK_PHASE_CAPTURE);
		g_signal_connect(context_gesture, "released", G_CALLBACK(vf_marks_filter_window_context_cb), vf);
		vf->marks_filter_context_controller = GTK_EVENT_CONTROLLER(context_gesture);
		gtk_widget_add_controller(layout->window, vf->marks_filter_context_controller);

		gtk_widget_set_has_tooltip(layout->window, TRUE);
		vf->marks_filter_tooltip_id = g_signal_connect(layout->window, "query-tooltip",
		                                                   G_CALLBACK(vf_marks_filter_window_tooltip_cb), vf);
		}

	if (layout && layout->window &&
	    !g_action_map_lookup_action(G_ACTION_MAP(layout->window), "view-file-view-new"))
		{
		auto *application = GTK_APPLICATION(gtk_window_get_application(GTK_WINDOW(layout->window)));
		register_actions_from_table(application, layout->window, view_file_actions, get_keyfile_merged(), layout);
		}
	vf_collection_actions_update(vf);
}

const ActionDef *get_view_file_actions()
{
	return view_file_actions;
}


/*
 *-----------------------------------------------------------------------------
 * maintenance (for rename, move, remove)
 *-----------------------------------------------------------------------------
 */

static gboolean vf_refresh_idle_cb(gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	vf_refresh(vf);
	vf->refresh_idle_id = 0;
	return G_SOURCE_REMOVE;
}

void vf_refresh_idle_cancel(ViewFile *vf)
{
	g_clear_handle_id(&vf->refresh_idle_id, g_source_remove);
}


void vf_refresh_idle(ViewFile *vf)
{
	if (!vf->refresh_idle_id)
		{
		vf->time_refresh_set = time(nullptr);
		/* file operations run with G_PRIORITY_DEFAULT_IDLE */
		vf->refresh_idle_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE + 50, vf_refresh_idle_cb, vf, nullptr);
		}
	else if (time(nullptr) - vf->time_refresh_set > 1)
		{
		/* more than 1 sec since last update - increase priority */
		vf_refresh_idle_cancel(vf);
		vf->time_refresh_set = time(nullptr);
		vf->refresh_idle_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE - 50, vf_refresh_idle_cb, vf, nullptr);
		}
}

void vf_notify_cb(FileData *fd, NotifyType type, gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);
	gboolean refresh;

	auto interested = static_cast<NotifyType>(NOTIFY_CHANGE | NOTIFY_REREAD | NOTIFY_GROUPING);
	if (options->color_labels.enabled || vf->color_label_filter || options->rating_filter) interested = static_cast<NotifyType>(interested | NOTIFY_METADATA);
	if (options->show_star_rating)
		{
		interested = static_cast<NotifyType>(interested | NOTIFY_METADATA);
		}
	if (vf->marks_enabled) interested = static_cast<NotifyType>(interested | NOTIFY_MARKS | NOTIFY_METADATA);
	/** @FIXME NOTIFY_METADATA should be checked by the keyword-to-mark functions and converted to NOTIFY_MARKS only if there was a change */

	if (!(type & interested) || vf->refresh_idle_id) return;
	const gboolean label_update = type == NOTIFY_METADATA && !vf->color_label_filter && !options->rating_filter && !options->show_star_rating && !vf->marks_enabled;
	if (vf->collection)
		{
		if (g_hash_table_contains(vf->collection_order, fd) || g_list_find(vf->list, fd))
			{
			if (label_update)
				{
				if (options->color_labels.enabled) color_label_read(fd);
				vf_set_thumb_fd(vf, fd);
				gtk_widget_queue_draw(vf->listview);
				}
			else vf_refresh_idle(vf);
			}
		return;
		}
	if (!vf->dir_fd) return;

	refresh = (fd == vf->dir_fd);

	if (!refresh)
		{
		g_autofree gchar *base = remove_level_from_path(fd->path);
		refresh = (g_strcmp0(base, vf->dir_fd->path) == 0);
		}

	if ((type & NOTIFY_CHANGE) && fd->change)
		{
		if (!refresh && fd->change->dest)
			{
			g_autofree gchar *dest_base = remove_level_from_path(fd->change->dest);
			refresh = (g_strcmp0(dest_base, vf->dir_fd->path) == 0);
			}

		if (!refresh && fd->change->source)
			{
			g_autofree gchar *source_base = remove_level_from_path(fd->change->source);
			refresh = (g_strcmp0(source_base, vf->dir_fd->path) == 0);
			}
		}

	if (refresh && label_update)
		{
		if (options->color_labels.enabled) color_label_read(fd);
		vf_set_thumb_fd(vf, fd);
		gtk_widget_queue_draw(vf->listview);
		return;
		}
	if (refresh)
		{
		DEBUG_LOG(DebugCategory::UI, 3, "Notify vf: %s %04x", fd->path, type); // NOTRANSLATE: Diagnostic message.
		vf_refresh_idle(vf);
		}
}

static gboolean vf_read_metadata_in_idle_cb(gpointer data)
{
	FileData *fd;
	auto vf = static_cast<ViewFile *>(data);
	GList *work;

	vf_thumb_status(vf, vf_read_metadata_in_idle_progress(vf), _("Loading meta…"));

	work = vf->list;

	while (work)
		{
		fd = static_cast<FileData *>(work->data);

		if (fd && !fd->metadata_in_idle_loaded)
			{
			if (!fd->exifdate)
				{
				read_exif_time_data(fd);
				}
			if (!fd->exifdate_digitized)
				{
				read_exif_time_digitized_data(fd);
				}
			if (!fd->media_date)
				{
				read_media_time_data(fd);
				}
			if (fd->rating == STAR_RATING_NOT_READ)
				{
				read_rating_data(fd);
				}
			fd->metadata_in_idle_loaded = TRUE;
			return G_SOURCE_CONTINUE;
			}
		work = work->next;
		}

	vf_thumb_status(vf, 0.0, nullptr);
	vf->read_metadata_in_idle_id = 0;
	vf_refresh(vf);
	return G_SOURCE_REMOVE;
}

static void vf_read_metadata_in_idle_finished_cb(gpointer data)
{
	auto vf = static_cast<ViewFile *>(data);

	vf_thumb_status(vf, 0.0, _("Loading meta…"));
	vf->read_metadata_in_idle_id = 0;
}

void vf_read_metadata_in_idle(ViewFile *vf)
{
	if (!vf) return;

	if (vf->read_metadata_in_idle_id)
		{
		g_source_remove(vf->read_metadata_in_idle_id);
		}
	vf->read_metadata_in_idle_id = 0;

	if (vf->list)
		{
		vf->read_metadata_in_idle_id = g_idle_add_full(G_PRIORITY_LOW, vf_read_metadata_in_idle_cb, vf, vf_read_metadata_in_idle_finished_cb);
		}
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
