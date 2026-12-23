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

#include "view-dir.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <memory>
#include <string>

#include <gio/gio.h>
#include <glib-object.h>
#include <graphene.h>

#include <config.h>

#include "accelerators.h"
#include "actions.h"
#include "collect-io.h"
#include "collect.h"
#include "compat.h"
#include "dnd.h"
#include "dupe.h"
#include "editors.h"
#include "filedata.h"
#include "geometry.h"
#include "intl.h"
#include "layout-image.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "misc.h"
#include "options.h"
#include "trash.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-tree-edit.h"
#include "ui-utildlg.h"
#include "utilops.h"
#include "view-dir-list.h"
#include "view-dir-tree.h"

#ifdef GDK_WINDOWING_MACOS
#include <gdk/macos/gdkmacos.h>
#endif

namespace
{

constexpr auto VIEW_DIR_DATA_KEY = "view-dir";
constexpr gint VIEW_DIR_DND_SCROLL_REGION = 20;

GIcon *create_folder_icon_with_emblem(const gchar *emblem)
{
	g_autoptr(GIcon) icon_folder = ui_icon_new(GQ_ICON_DIRECTORY);
	g_autoptr(GIcon) icon_emblem = ui_icon_new(emblem);
	g_autoptr(GEmblem) emblem_new = g_emblem_new(icon_emblem);

	return g_emblemed_icon_new(icon_folder, emblem_new);
}

/* Folders icons to be used in tree or list directory view */
PixmapFolders *folder_icons_new()
{
	auto pf = g_new0(PixmapFolders, 1);

	pf->close  = ui_icon_new(GQ_ICON_DIRECTORY);
	pf->open   = ui_icon_new(GQ_ICON_OPEN);
	pf->parent = ui_icon_new(GQ_ICON_GO_UP);

	pf->deny = create_folder_icon_with_emblem(GQ_ICON_UNREADABLE);

	pf->link = create_folder_icon_with_emblem(GQ_ICON_LINK);

	pf->read_only = create_folder_icon_with_emblem(GQ_ICON_READONLY);
	pf->collection = ui_icon_new(GQ_ICON_FOLDER_PICTURES);

	return pf;
}

void folder_icons_free(PixmapFolders *pf)
{
	if (!pf) return;

	g_clear_object(&pf->close);
	g_clear_object(&pf->open);
	g_clear_object(&pf->parent);
	g_clear_object(&pf->deny);
	g_clear_object(&pf->link);
	g_clear_object(&pf->read_only);
	g_clear_object(&pf->collection);

	g_free(pf);
}

} // namespace

struct NewFolderData
{
	GtkWidget *row = nullptr;
	GtkWidget *entry = nullptr;
	GtkWidget *popover = nullptr;
	GtkWidget *relative_paths = nullptr;
	GtkTreeRowReference *tree_row = nullptr;
	gchar *parent_path = nullptr;
	gchar *created_path = nullptr;
	guint finish_id = 0;
	guint start_id = 0;
};

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vd_new_folder_cancel(ViewDir *vd)
{
	auto *pending = vd->new_folder;
	if (!pending) return;
	vd->new_folder = nullptr;
	g_clear_handle_id(&pending->finish_id, g_source_remove);
	if (pending->start_id) gtk_widget_remove_tick_callback(vd->widget, pending->start_id);
	g_signal_handlers_disconnect_by_data(pending->entry, vd);
	if (pending->popover)
		{
		g_signal_handlers_disconnect_by_data(pending->popover, vd);
		gtk_widget_unparent(pending->popover);
		}
	if (pending->tree_row)
		{
		auto *model = gtk_tree_row_reference_get_model(pending->tree_row);
		g_autoptr(GtkTreePath) path = gtk_tree_row_reference_get_path(pending->tree_row);
		GtkTreeIter iter;
		if (path && gtk_tree_model_get_iter(model, &iter, path))
			{
			NodeData *node = nullptr;
			gtk_tree_model_get(model, &iter, DIR_COLUMN_POINTER, &node, -1);
			gtk_tree_store_remove(GTK_TREE_STORE(model), &iter);
			g_free(node);
			}
		gtk_tree_row_reference_free(pending->tree_row);
		}
	if (pending->row) gtk_box_remove(GTK_BOX(vd->view), pending->row);
	g_free(pending->parent_path);
	g_free(pending->created_path);
	delete pending;
}

static gboolean vd_new_folder_finish(gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	vd->new_folder->finish_id = 0;
	g_autofree gchar *path = g_strdup(vd->new_folder->created_path);
	const bool collection = vd->new_folder->relative_paths != nullptr;
	vd_new_folder_cancel(vd);
	vd_refresh(vd);
	if (path)
		{
		if (vd->type == DIRVIEW_LIST)
			{
			vdlist_focus_by_path(vd, path);
			}
		else
			{
			auto fd = collection ? FileData::new_simple(path) : FileData::new_dir(path);
			vdtree_populate_path(vd, fd, TRUE, TRUE);
			GtkTreeIter iter;
			if (vd_find_row(vd, fd, &iter))
				{
				auto *tree = GTK_TREE_VIEW(vd->view);
				g_autoptr(GtkTreePath) tree_path = gtk_tree_model_get_path(gtk_tree_view_get_model(tree), &iter);
				gtk_tree_view_set_cursor(tree, tree_path, nullptr, FALSE);
				tree_view_row_make_visible(tree, &iter, TRUE);
				gtk_widget_grab_focus(vd->view);
				}
			}
		}
	return G_SOURCE_REMOVE;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static void vd_new_folder_queue_finish(ViewDir *vd)
{
	if (vd->new_folder && !vd->new_folder->finish_id)
		vd->new_folder->finish_id = g_idle_add(vd_new_folder_finish, vd);
}

static void vd_new_folder_activate(GtkEntry *entry, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	auto *pending = vd->new_folder;
	if (!pending || pending->finish_id) return;
	const gchar *name = gtk_editable_get_text(GTK_EDITABLE(entry));
	g_autofree gchar *error = nullptr;
	if (!*name || strchr(name, G_DIR_SEPARATOR) || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
		{
		error = g_strdup(pending->relative_paths ? _("Invalid collection name") : _("Invalid folder name"));
		}
	else
		{
		g_autofree gchar *filename = pending->relative_paths && !file_extension_match(name, GQ_COLLECTION_EXT)
		    ? g_strconcat(name, GQ_COLLECTION_EXT, nullptr) : g_strdup(name);
		g_autofree gchar *path = g_build_filename(pending->parent_path, filename, nullptr);
		g_autoptr(GError) create_error = nullptr;
		const bool created = pending->relative_paths
		    ? collection_create_empty(path, gtk_check_button_get_active(GTK_CHECK_BUTTON(pending->relative_paths)), &create_error)
		    : mkdir_utf8(path, 0755);
		if (created)
			{
			pending->created_path = g_strdup(path);
			vd_new_folder_queue_finish(vd);
			return;
			}
		error = g_strdup(create_error ? create_error->message : g_strerror(errno));
		}
	gtk_widget_add_css_class(GTK_WIDGET(entry), "error");
	gtk_widget_set_tooltip_text(GTK_WIDGET(entry), error);
	gtk_widget_grab_focus(GTK_WIDGET(entry));
}

static gboolean vd_new_folder_key(GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer data)
{
	if (key != GDK_KEY_Escape) return FALSE;
	vd_new_folder_queue_finish(static_cast<ViewDir *>(data));
	return TRUE;
}

static void vd_new_folder_leave(GtkEventControllerFocus *, gpointer data)
{
	vd_new_folder_queue_finish(static_cast<ViewDir *>(data));
}

static void vd_new_folder_closed(GtkPopover *, gpointer data)
{
	vd_new_folder_queue_finish(static_cast<ViewDir *>(data));
}

static void vd_notify_cb(FileData *fd, NotifyType type, gpointer data);

void vd_pop_menu_close(ViewDir *vd)
{
	if (!vd || !vd->popup) return;
	g_autoptr(GtkWidget) popup = GTK_WIDGET(g_object_ref(vd->popup));
	g_signal_handlers_disconnect_by_data(popup, vd);
	vd_popup_destroy_cb(popup, vd);
	gtk_popover_popdown(GTK_POPOVER(popup));
	if (gtk_widget_get_parent(popup)) gtk_widget_unparent(popup);
}

static void vd_destroy_cb(GtkWidget *widget, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	(void)widget;

	vd_new_folder_cancel(vd);
	g_object_set_data(G_OBJECT(vd->view), VIEW_DIR_DATA_KEY, nullptr);
	file_data_unregister_notify_func(vd_notify_cb, vd);

	vd_pop_menu_close(vd);

	switch (vd->type)
		{
		case DIRVIEW_LIST: vdlist_destroy_cb(vd->view, data); break;
		case DIRVIEW_TREE: vdtree_destroy_cb(vd->view, data); break;
		}
	if (vd->collection_parent) g_object_unref(vd->view);
	g_object_unref(vd->view);
	g_free(vd->collection_path);

	folder_icons_free(vd->pf);
	file_data_list_free(vd->drop_list);

	g_clear_pointer(&vd->info, g_free);

	delete vd;
}

gboolean vd_is_collection(FileData *fd)
{
	return fd && file_extension_match(fd->path, GQ_COLLECTION_EXT) && isfile(fd->path);
}

gchar *vd_display_name(FileData *fd)
{
	const gsize length = strlen(fd->name);
	const gsize suffix_length = strlen(GQ_COLLECTION_EXT);
	if (vd_is_collection(fd) && length > suffix_length)
		return g_strndup(fd->name, length - suffix_length);
	return g_strdup(fd->name);
}

gboolean vd_read_directories(FileData *dir_fd, GList **list)
{
	const gboolean result = filelist_read(dir_fd, nullptr, list);
	if (!result) return FALSE;

	g_autofree gchar *path_fs = path_from_utf8(dir_fd->path);
	GDir *directory = g_dir_open(path_fs, 0, nullptr);
	if (!directory) return FALSE;
	while (const gchar *name = g_dir_read_name(directory))
		{
		if (!options->file_filter.show_hidden_files && name[0] == '.') continue;
		g_autofree gchar *name_utf8 = path_to_utf8(name);
		if (!file_extension_match(name_utf8, GQ_COLLECTION_EXT)) continue;
		g_autofree gchar *filename = g_build_filename(dir_fd->path, name_utf8, nullptr);
		if (isfile(filename)) *list = g_list_prepend(*list, file_data_new_simple(filename));
		}
	g_dir_close(directory);
	return result;
}

void vd_set_select_func(ViewDir *vd,
			void (*func)(ViewDir *vd, FileData *fd, gpointer data), gpointer data)
{
	vd->select_func = func;
	vd->select_data = data;
}

gboolean vd_set_fd(ViewDir *vd, FileData *dir_fd)
{
	gboolean ret = FALSE;

	vd_new_folder_cancel(vd);
	file_data_unregister_notify_func(vd_notify_cb, vd);

	switch (vd->type)
	{
	case DIRVIEW_LIST: ret = vdlist_set_fd(vd, dir_fd); break;
	case DIRVIEW_TREE: ret = vdtree_set_fd(vd, dir_fd); break;
	}

	file_data_register_notify_func(vd_notify_cb, vd, NOTIFY_PRIORITY_HIGH);

	return ret;
}

void vd_refresh(ViewDir *vd)
{
	if (vd->new_folder) return;
	switch (vd->type)
	{
	case DIRVIEW_LIST: vdlist_refresh(vd); break;
	case DIRVIEW_TREE:
		vdtree_refresh(vd);
		vdtree_set_collection(vd, vd->collection_path);
		break;
	}
}

void vd_set_collection(ViewDir *vd, const gchar *path)
{
	if (vd->type == DIRVIEW_TREE)
		{
		g_free(vd->collection_path);
		vd->collection_path = g_strdup(path);
		vdtree_set_collection(vd, path);
		return;
		}

	const gboolean active = path != nullptr;
	if (active == (vd->collection_parent != nullptr)) return;

	if (active)
		{
		g_object_ref(vd->view);
		GtkWidget *button = gtk_button_new();
		GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
		gtk_box_append(GTK_BOX(row), ui_image_new_from_icon_name(GQ_ICON_GO_UP));
		gtk_box_append(GTK_BOX(row), gtk_label_new(".."));
		gtk_button_set_child(GTK_BUTTON(button), row);
		gtk_widget_add_css_class(button, "flat");
		gtk_widget_set_hexpand(button, TRUE);
		g_signal_connect_swapped(button, "clicked", G_CALLBACK(+[](ViewDir *vd)
			{
			if (vd->select_func) vd->select_func(vd, vd->dir_fd, vd->select_data);
			}), vd);
		vd->collection_parent = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
		gtk_box_append(GTK_BOX(vd->collection_parent), button);
		gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(vd->widget), vd->collection_parent);
		}
	else
		{
		gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(vd->widget), vd->view);
		vd->collection_parent = nullptr;
		g_object_unref(vd->view);
		}
}

/* the calling stack is this:
   vd_select_row -> select_func -> layout_set_fd -> vd_set_fd
*/
static void vd_select_row(ViewDir *vd, FileData *fd)
{
	if (fd && vd->select_func)
		{
		vd->select_func(vd, fd, vd->select_data);
		}
}

gboolean vd_find_row(ViewDir *vd, FileData *fd, GtkTreeIter *iter)
{
	return vd->type == DIRVIEW_TREE && vdtree_find_row(vd, fd, iter, nullptr);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static FileData *vd_get_fd_from_tree_path(ViewDir *vd, GtkTreeView *tview, GtkTreePath *tpath)
{
	GtkTreeIter iter;
	FileData *fd = nullptr;
	GtkTreeModel *store;

	store = gtk_tree_view_get_model(tview);
	gtk_tree_model_get_iter(store, &iter, tpath);
	switch (vd->type)
		{
		case DIRVIEW_LIST: g_assert_not_reached(); break;
		case DIRVIEW_TREE:
			{
			NodeData *nd;
			gtk_tree_model_get(store, &iter, DIR_COLUMN_POINTER, &nd, -1);
			fd = (nd) ? nd->fd : nullptr;
			};
			break;
		}

	return fd;
}

static gboolean vd_rename_cb(TreeEditData *td, const gchar *, const gchar *new_name, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	FileData *fd;

	fd = vd_get_fd_from_tree_path(vd, GTK_TREE_VIEW(vd->view), td->path);
	if (!fd) return FALSE;

	g_autofree gchar *base = remove_level_from_path(fd->path);
	g_autofree gchar *new_path = g_build_filename(base, new_name, NULL);

	const auto vd_rename_finished_cb = [vd](gboolean success, const gchar *new_path)
	{
		if (!success) return;

		auto fd_ref = FileData::new_dir(new_path);

		GtkTreeIter iter;
		if (vd_find_row(vd, fd_ref, &iter))
			{
			tree_view_row_make_visible(GTK_TREE_VIEW(vd->view), &iter, TRUE);
			}
	};
	file_util_rename_dir(fd, new_path, vd->view, vd_rename_finished_cb);

	return FALSE;
}

static void vd_rename_by_data(ViewDir *vd, FileData *fd)
{
	if (vd->type == DIRVIEW_LIST)
		{
		vdlist_rename_by_data(vd, fd);
		return;
		}

	GtkTreeIter iter;
	if (!fd || !vd_find_row(vd, fd, &iter)) return;

	GtkTreeModel *store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	g_autoptr(GtkTreePath) tpath = gtk_tree_model_get_path(store, &iter);

	tree_edit_by_path(GTK_TREE_VIEW(vd->view), tpath, 0, fd->name,
	                  vd_rename_cb, vd);
}


void vd_color_set(ViewDir *vd, FileData *fd, gint color_set)
{
	if (vd->type == DIRVIEW_LIST)
		{
		vdlist_color_set(vd, fd, color_set);
		return;
		}

	GtkTreeModel *store;
	GtkTreeIter iter;

	if (!vd_find_row(vd, fd, &iter)) return;
	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));

	gtk_tree_store_set(GTK_TREE_STORE(store), &iter, DIR_COLUMN_COLOR, color_set, -1);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void vd_popup_destroy_cb(GtkWidget *widget, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	if (vd->popup != widget) return;
	auto *target = static_cast<FileData *>(g_object_get_data(G_OBJECT(widget), "directory-popup-target")); // NOTRANSLATE: Owned popup target.
	vd_color_set(vd, target, FALSE);
	if (vd->click_fd == target) vd->click_fd = nullptr;
	g_signal_handlers_disconnect_by_data(widget, vd);
	vd->popup = nullptr;
	g_object_set_data(G_OBJECT(widget), "directory-popup-target", nullptr); // NOTRANSLATE: Release owned popup target.
}

static FileData *vd_pop_menu_target(ViewDir *vd)
{
	if (vd->popup)
		return static_cast<FileData *>(g_object_get_data(G_OBJECT(vd->popup), "directory-popup-target")); // NOTRANSLATE: Owned popup target.
	return vd->click_fd;
}

/*
 *-----------------------------------------------------------------------------
 * drop menu (from dnd)
 *-----------------------------------------------------------------------------
 */

struct DirectoryDropData
{
	std::string destination;
	GList *files;
	GtkWidget *parent;
	GtkWidget *popover;

	~DirectoryDropData() { file_data_list_free(files); }
};

GtkWidget *vd_drop_menu(ViewDir *vd, gboolean writable, GdkDragAction allowed_actions, gdouble x, gdouble y)
{
	auto *root = GTK_WIDGET(gtk_widget_get_root(vd->widget));
	if (!GTK_IS_WINDOW(root) || !vd->drop_fd || !vd->drop_list) return nullptr;
	if (auto *old = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(root), "directory-drop-popup")))
		gtk_popover_popdown(GTK_POPOVER(old));

	g_autoptr(GMenu) menu = g_menu_new();
	g_menu_append(menu, _("_Copy"), "directory-drop.copy");
	g_menu_append(menu, _("_Move"), "directory-drop.move");
	g_autoptr(GMenu) filters = g_menu_new();
	for (const EditorDescription *editor : editor_list_get())
		{
		if (!editor_is_filter(editor->key)) continue;
		g_autoptr(GMenuItem) item = g_menu_item_new(editor->name, nullptr);
		g_menu_item_set_action_and_target(item, "directory-drop.filter", "s", editor->key);
		g_menu_append_item(filters, item);
		}
	g_menu_append_section(menu, nullptr, G_MENU_MODEL(filters));
	g_menu_append(menu, _("Cancel"), "directory-drop.cancel");
	auto *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	// A foreign Wayland drag supplies no usable button-press serial for a grab.
	gtk_popover_set_autohide(GTK_POPOVER(popover), FALSE);
	auto *pending = new DirectoryDropData{vd->drop_fd->path, g_steal_pointer(&vd->drop_list), root, popover};
	g_object_set_data_full(G_OBJECT(popover), "directory-drop-data", pending, delete_cb<DirectoryDropData>);
	g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
	for (const auto *name : {"copy", "move", "filter", "cancel"})
		{
		g_autoptr(GSimpleAction) action = g_simple_action_new(name, g_str_equal(name, "filter") ? G_VARIANT_TYPE_STRING : nullptr);
		const bool enabled = g_str_equal(name, "cancel") ||
		                     (writable && (g_str_equal(name, "filter") ||
		                       (g_str_equal(name, "copy") && (allowed_actions & GDK_ACTION_COPY)) ||
		                       (g_str_equal(name, "move") && (allowed_actions & GDK_ACTION_MOVE))));
		g_simple_action_set_enabled(action, enabled);
		g_signal_connect(action, "activate", G_CALLBACK(+[](GSimpleAction *action, GVariant *parameter, gpointer data)
			{
			auto *pending = static_cast<DirectoryDropData *>(data);
			const auto *name = g_action_get_name(G_ACTION(action));
			if (g_str_equal(name, "cancel"))
				{
				gtk_popover_popdown(GTK_POPOVER(pending->popover));
				return;
				}
			const auto destination = pending->destination;
			auto *parent = pending->parent;
			auto *files = filelist_copy(pending->files);
			gtk_popover_popdown(GTK_POPOVER(pending->popover));
			if (g_str_equal(name, "copy")) file_util_copy_simple(files, destination.c_str(), parent);
			else if (g_str_equal(name, "move")) file_util_move_simple(files, destination.c_str(), parent);
			else file_util_start_filter_from_filelist(g_variant_get_string(parameter, nullptr), files, destination.c_str(), parent);
			}), pending);
		g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(action));
		}
	gtk_widget_insert_action_group(popover, "directory-drop", G_ACTION_GROUP(group));
	popover_set_parent(popover, root);
	graphene_point_t position{static_cast<float>(x), static_cast<float>(y)};
	graphene_point_t point{};
	if (!gtk_widget_compute_point(vd->widget, root, &position, &point)) point = position;
	GdkRectangle anchor{static_cast<int>(point.x), static_cast<int>(point.y), 1, 1};
	gtk_popover_set_pointing_to(GTK_POPOVER(popover), &anchor);
	g_object_set_data(G_OBJECT(root), "directory-drop-popup", popover);
	g_signal_connect_object(popover, "closed", G_CALLBACK(+[](GtkPopover *popover, gpointer data)
		{
		if (g_object_get_data(G_OBJECT(data), "directory-drop-popup") == popover)
			g_object_set_data(G_OBJECT(data), "directory-drop-popup", nullptr);
		}), root, G_CONNECT_DEFAULT);

	popover_setup_nonmodal(popover, root);

	vd_color_set(vd, vd->drop_fd, FALSE);
	vd->drop_fd = nullptr;
	vd->drop_fd_ref.reset(nullptr);
	popover_popup(popover);
	return popover;
}


/*
 *-----------------------------------------------------------------------------
 * pop-up menu
 *-----------------------------------------------------------------------------
 */

static void vd_pop_menu_up_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	if (!vd->dir_fd || strcmp(vd->dir_fd->path, G_DIR_SEPARATOR_S) == 0) return;

	if (vd->select_func)
		{
		g_autofree gchar *path = remove_level_from_path(vd->dir_fd->path);
		auto fd_ref = FileData::new_dir(path);
		vd->select_func(vd, fd_ref, vd->select_data);
		}
}

static void vd_pop_menu_slide_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));

	if (!vd->layout) return;
	if (!target) return;

	if (vd_is_collection(target))
		{
		if (!layout_set_path(vd->layout, target->path)) return;
		}
	else if (!layout_set_fd(vd->layout, target)) return;
	layout_select_none(vd->layout);
	layout_image_slideshow_stop(vd->layout);
	layout_image_slideshow_start(vd->layout);
}

static void vd_pop_menu_slide_rec_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));
	if (!vd->layout || !target) return;

	GList *list = filelist_recursive_full(target, vd->layout->options.file_view_list_sort);

	layout_image_slideshow_stop(vd->layout);
	layout_image_slideshow_start_from_list(vd->layout, list, target);
}

template<gboolean recursive>
static void vd_pop_menu_dupe_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));
	if (!target) return;

	g_autoptr(FileDataList) list = nullptr;

	if (recursive)
		{
		list = g_list_append(list, file_data_ref(target));
		}
	else
		{
		filelist_read(target, &list, nullptr);
		list = filelist_filter(list, FALSE);
		}

	DupeWindow *dw = dupe_window_new();
	dupe_window_add_files(dw, list, recursive);
}

static void vd_pop_menu_dupe_dialog_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));
	if (!target) return;
	auto directory = std::make_shared<FileDataRef>(static_cast<FileData *>(target));
	folder_contents_dialog(vd->widget, _("Find duplicates"), target->path, _("Find duplicates"),
		[directory](bool, bool recursive)
			{
			g_autoptr(FileDataList) list = g_list_append(nullptr, file_data_ref(*directory));
			dupe_window_add_files(dupe_window_new(), list, recursive);
			}, false);
}

static void vd_pop_menu_delete_default_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	FileDataRef fd(vd_pop_menu_target(vd));
	if (!fd) return;
	if (vd_is_collection(fd))
		file_util_delete_single(fd, vd->widget, options->file_ops.safe_delete_enable && !options->file_ops.no_trash);
	else
		file_util_delete_dir(fd, vd->widget);
}

template<gboolean trash>
static void vd_pop_menu_delete_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	FileDataRef fd(vd_pop_menu_target(vd));
	if (!fd) return;
	if (vd_is_collection(fd))
		file_util_delete_single(fd, vd->widget, trash);
	else
		file_util_delete_dir(fd, vd->widget, trash);
}

template<gboolean move>
static void vd_pop_menu_restore_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));
	if (!target) return;
	file_util_safe_trash_restore_async(target->path, move, vd->widget);
	vd_refresh(vd);
}

static void vd_pop_menu_restore_elsewhere_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));
	if (target) file_util_safe_trash_restore_choose(target->path, TRUE, vd->widget);
}

template<gboolean quoted>
static void vd_pop_menu_copy_path_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));

	if (!target) return;

	file_util_copy_path_to_clipboard(target, quoted, ClipboardAction::COPY);
}

static void vd_pop_menu_cut_path_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));

	if (!target) return;

	file_util_copy_path_to_clipboard(target, FALSE, ClipboardAction::CUT);
}

static void vd_pop_submenu_dir_view_as_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	const char *value = g_variant_get_string(parameter, nullptr);

	DirViewType dir_view_type = DIRVIEW_LIST;

	if (g_str_equal(value, "tree"))
		{
		dir_view_type = DIRVIEW_TREE;
		}

	layout_views_set(vd->layout, dir_view_type, vd->layout->options.file_view_type);
}

static void vd_pop_menu_refresh_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	if (vd->layout) layout_refresh(vd->layout);
}

static void vd_toggle_show_hidden_files_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	options->file_filter.show_hidden_files = !options->file_filter.show_hidden_files;
	if (vd->layout) layout_refresh(vd->layout);
}

template<bool collection>
static void vd_pop_menu_new_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));
	FileData *dir_fd = nullptr;

	switch (vd->type)
		{
		case DIRVIEW_LIST:
			{
			if (!vd->dir_fd) return;
			dir_fd = vd->dir_fd;
			};
			break;
		case DIRVIEW_TREE:
			{
			if (!target) return;
			dir_fd = target;
			};
			break;
		}

	if (collection) vd_new_collection(vd, dir_fd);
	else vd_new_folder(vd, dir_fd);
}

static void vd_pop_menu_rename_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	FileDataRef target(vd_pop_menu_target(vd));

	vd_rename_by_data(vd, target);
}

static void vd_pop_menu_sort_ascend_cb(GSimpleAction *, GVariant *state, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	if (!vd || !vd->layout) return;

	bool enabled = g_variant_get_boolean(state);

	auto sort = vd->layout->options.dir_view_list_sort;
	sort.ascending = enabled;

	layout_views_set_sort_dir(vd->layout, sort);
	layout_refresh(vd->layout);
}

static void vd_pop_menu_sort_case_cb(GSimpleAction *, GVariant *state, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	if (!vd || !vd->layout) return;

	bool enabled = g_variant_get_boolean(state);

	auto sort = vd->layout->options.dir_view_list_sort;
	sort.case_sensitive = enabled;

	layout_views_set_sort_dir(vd->layout, sort);
	layout_refresh(vd->layout);
}

static void vd_pop_menu_sort_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	if (!vd || !vd->layout || !parameter) return;

	const char *value = g_variant_get_string(parameter, nullptr);

	auto sort = vd->layout->options.dir_view_list_sort;

	if (g_str_equal(value, "name"))
		{
		sort.method = SORT_NAME;
		}
	else if (g_str_equal(value, "number"))
		{
		sort.method = SORT_NUMBER;
		}
	else
		{
		sort.method = SORT_TIME;
		}

	layout_views_set_sort_dir(vd->layout, sort);
	layout_refresh(vd->layout);
}

void vd_pop_menu(ViewDir *vd, FileData *fd, GtkWidget *parent, gdouble x, gdouble y)
{
	FileDataRef target(fd);
	vd_pop_menu_close(vd);
	fd = target;
	vd->click_fd = fd;
	vd_color_set(vd, fd, TRUE);

	gboolean active;
	gboolean rename_delete_active = FALSE;
	gboolean new_folder_active = FALSE;
	const bool collection = vd_is_collection(fd);

	active = (fd != nullptr && !vd_is_collection(fd));
	switch (vd->type)
		{
		case DIRVIEW_LIST:
			{
			/* check using . (always row 0) */
			new_folder_active = (vd->dir_fd && access_file(vd->dir_fd->path , W_OK | X_OK));

			/* ignore .. and . */
			rename_delete_active = (new_folder_active && fd &&
				strcmp(fd->name, ".") != 0 &&
				strcmp(fd->name, "..") != 0 &&
				access_file(fd->path, W_OK | X_OK));
			};
			break;
		case DIRVIEW_TREE:
			{
			if (fd)
				{
				new_folder_active = access_file(fd->path, W_OK | X_OK);

				g_autofree gchar *parent = remove_level_from_path(fd->path);
				rename_delete_active = access_file(parent, W_OK | X_OK);
				};
			}
			break;
		}

	gboolean delete_active = rename_delete_active;
	if (collection)
		{
		g_autofree gchar *parent = remove_level_from_path(fd->path);
		delete_active = access_file(parent, W_OK | X_OK);
		rename_delete_active = FALSE;
		new_folder_active = FALSE;
		}

	g_autoptr(GtkBuilder) builder = gtk_builder_new_from_resource(GQ_RESOURCE_PATH_UI "/menu-dir-popup.ui");
	GMenu *menu_model = G_MENU(gtk_builder_get_object(builder, "menu-dir-popup"));
	auto *folder_actions = G_MENU(gtk_builder_get_object(builder, "folder-actions-section"));
	for (gint i = 0; i < g_menu_model_get_n_items(G_MENU_MODEL(folder_actions)); i++)
		{
		g_autofree gchar *name = nullptr;
		g_menu_model_get_item_attribute(G_MENU_MODEL(folder_actions), i, G_MENU_ATTRIBUTE_ACTION, "s", &name);
		const gchar *label;
		if (g_strcmp0(name, "win.dir-win-trash") == 0)
			{
			const bool confirm = collection ? options->file_ops.confirm_move_to_trash : options->file_ops.confirm_move_dir_to_trash;
			label = confirm ? _("_Move to Trash…") : _("_Move to Trash");
			}
		else if (g_strcmp0(name, "win.dir-win-delete-permanent") == 0)
			{
			const bool confirm = collection ? options->file_ops.confirm_delete : options->file_ops.confirm_delete_dir;
			label = confirm ? _("_Permanently Delete…") : _("_Permanently Delete");
			}
		else continue;
		g_autoptr(GMenuItem) item = g_menu_item_new_from_model(G_MENU_MODEL(folder_actions), i);
		g_menu_item_set_label(item, label);
		g_menu_remove(folder_actions, i);
		g_menu_insert_item(folder_actions, i, item);
		}
	g_autofree gchar *original_path = fd ? file_util_safe_trash_original_path(fd->path) : nullptr;
	if (original_path)
		{
		auto *restore_section = G_MENU(gtk_builder_get_object(builder, "trash-restore-section"));
		g_menu_append(restore_section, _("Copy back to original location"), "win.dir-win-restore-copy");
		g_menu_append(restore_section, _("Move back to original location"), "win.dir-win-restore-move");
		g_menu_append(restore_section, _("Restore to another folder…"), "win.dir-win-restore-elsewhere");
		}


	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-up");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (vd->dir_fd && strcmp(vd->dir_fd->path, G_DIR_SEPARATOR_S) != 0));

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-slideshow");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), fd != nullptr);

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-slideshow-recursive");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), active);

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-find-duplicates");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), active);
	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-find-duplicates-dialog");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), active);

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-find-duplicates-recursive");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), active);

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-new-folder");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), new_folder_active);
	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-new-collection");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), new_folder_active);

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-rename");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), rename_delete_active);

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-trash");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), delete_active);

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-delete-permanent");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), delete_active);

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-delete");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), delete_active);

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-sort-ascending");
	if (vd->layout->options.dir_view_type == DIRVIEW_LIST)
		{
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), TRUE);
		}
	else
		{
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), FALSE);
		}

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-sort-case");
	if (vd->layout->options.dir_view_type == DIRVIEW_LIST)
		{
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), TRUE);
		}
	else
		{
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), FALSE);
		}

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-view-type");
	if (vd->layout->options.dir_view_type == DIRVIEW_LIST)
		{
		g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("list"));
		}
	else
		{
		g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("tree"));
		}

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-sort");
	const char *value = nullptr;
	auto sort = vd->layout->options.dir_view_list_sort;
	if (sort.method == SORT_NAME)
		{
		value = "name";
		}
	else if (sort.method == SORT_NUMBER)
		{
		value = "number";
		}
	else
		{
		value = "date";
		}
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string(value));

	action = g_action_map_lookup_action(G_ACTION_MAP(vd->layout->window), "dir-win-show-hidden-files");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(options->file_filter.show_hidden_files));

	auto *origin = parent ? parent : vd->view;
	auto *menu_window = GTK_WIDGET(gtk_widget_get_root(origin));
	if (!menu_window) menu_window = vd->layout->window;
	if (parent)
		{
		// Keep the popup outside the directory view, but in the same window.
		graphene_point_t point{static_cast<float>(x), static_cast<float>(y)};
		graphene_point_t translated;
		if (gtk_widget_compute_point(parent, menu_window, &point, &translated))
			{
			x = translated.x;
			y = translated.y;
			}
		vd->popup = popup_menu_at(menu_model, menu_window, x, y);
		}
	else
		{
		vd->popup = popup_menu(menu_model, menu_window);
		}
	g_object_set_data_full(G_OBJECT(vd->popup), "directory-popup-target", file_data_ref(target), // NOTRANSLATE: Owned popup target.
		+[](gpointer data) { file_data_unref(static_cast<FileData *>(data)); });
	// GTK closes the menu before activating its action. The shared menu helper
	// detaches it afterward, even if GTK or a caller keeps the popover alive.
	g_signal_connect(vd->popup, "notify::parent", G_CALLBACK(+[](GtkWidget *popup, GParamSpec *, gpointer data)
		{
		if (!gtk_widget_get_parent(popup)) vd_popup_destroy_cb(popup, data);
		}), vd);
	g_signal_connect(vd->popup, "destroy", G_CALLBACK(vd_popup_destroy_cb), vd);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static gboolean vd_new_folder_start(GtkWidget *, GdkFrameClock *, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	auto *pending = vd->new_folder;
	GdkRectangle rect{};
	if (pending->row)
		{
		if (gtk_widget_get_height(pending->row) == 0) return G_SOURCE_CONTINUE;
		auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vd->widget));
		const double previous = gtk_adjustment_get_value(adjustment);
		gtk_adjustment_set_value(adjustment, gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment));
		// Wait for the viewport to move before positioning the editor.
		if (gtk_adjustment_get_value(adjustment) != previous) return G_SOURCE_CONTINUE;

		graphene_rect_t bounds;
		if (!gtk_widget_compute_bounds(pending->row, vd->widget, &bounds)) return G_SOURCE_CONTINUE;
		// Anchor to the visible pane, independently of long directory names
		// or the horizontal scroll position of the placeholder row.
		rect = {0, static_cast<int>(bounds.origin.y), gtk_widget_get_width(vd->widget), static_cast<int>(bounds.size.height)};
		}
	else
		{
		g_autoptr(GtkTreePath) path = gtk_tree_row_reference_get_path(pending->tree_row);
		auto *tree = GTK_TREE_VIEW(vd->view);
		gtk_tree_view_get_cell_area(tree, path, gtk_tree_view_get_column(tree, 0), &rect);
		graphene_point_t origin{static_cast<float>(rect.x), static_cast<float>(rect.y)};
		graphene_point_t translated;
		if (gtk_widget_compute_point(vd->view, vd->widget, &origin, &translated))
			{
			rect.x = translated.x;
			rect.y = translated.y;
			}
		}
	pending->start_id = 0;
	gtk_popover_set_pointing_to(GTK_POPOVER(pending->popover), &rect);
	popover_popup(pending->popover);
	gtk_widget_grab_focus(pending->entry);
	gtk_editable_select_region(GTK_EDITABLE(pending->entry), 0, -1);
	return G_SOURCE_REMOVE;
}

static void vd_new_item(ViewDir *vd, FileData *dir_fd, bool collection)
{
	if (!dir_fd || vd_is_collection(dir_fd)) return;
	g_autofree gchar *parent_path = g_strdup(dir_fd->path);
	vd_new_folder_cancel(vd);
	auto *pending = new NewFolderData();
	pending->parent_path = g_strdup(parent_path);
	pending->entry = gtk_entry_new();
	const gchar *name = collection ? _("new-collection.gqv") : _("new-folder");
	gtk_editable_set_text(GTK_EDITABLE(pending->entry), name);
	gtk_editable_select_region(GTK_EDITABLE(pending->entry), 0, -1);

	if (vd->type == DIRVIEW_LIST)
		{
		pending->row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
		gtk_box_append(GTK_BOX(pending->row), ui_image_new_from_icon_name(collection ? GQ_ICON_FOLDER_PICTURES : GQ_ICON_DIRECTORY));
		gtk_box_append(GTK_BOX(pending->row), gtk_label_new(name));
		gtk_box_append(GTK_BOX(vd->view), pending->row);
		}
	else
		{
		auto fd = FileData::new_dir(parent_path);
		vdtree_populate_path(vd, fd, TRUE, TRUE);
		GtkTreeIter parent;
		if (!vd_find_row(vd, fd, &parent))
			{
			g_object_ref_sink(pending->entry);
			g_object_unref(pending->entry);
			g_free(pending->parent_path);
			delete pending;
			return;
			}
		auto *tree = GTK_TREE_VIEW(vd->view);
		auto *model = gtk_tree_view_get_model(tree);
		g_autoptr(GtkTreePath) parent_tpath = gtk_tree_model_get_path(model, &parent);
		gtk_tree_view_expand_row(tree, parent_tpath, FALSE);
		GtkTreeIter iter;
		auto *node = g_new0(NodeData, 1);
		gtk_tree_store_insert_with_values(GTK_TREE_STORE(model), &iter, &parent, -1,
		                                 DIR_COLUMN_POINTER, node, DIR_COLUMN_ICON, collection ? vd->pf->collection : vd->pf->close,
		                                 DIR_COLUMN_NAME, name, -1);
		g_autoptr(GtkTreePath) path = gtk_tree_model_get_path(model, &iter);
		pending->tree_row = gtk_tree_row_reference_new(model, path);
		gtk_tree_view_scroll_to_cell(tree, path, nullptr, TRUE, 0.5, 0.0);
		}

	pending->popover = gtk_popover_new();
	gtk_popover_set_has_arrow(GTK_POPOVER(pending->popover), FALSE);
	gtk_popover_set_autohide(GTK_POPOVER(pending->popover), FALSE);
	gtk_popover_set_position(GTK_POPOVER(pending->popover), GTK_POS_BOTTOM);
	if (pending->row) gtk_widget_set_halign(pending->popover, GTK_ALIGN_START);
	gtk_widget_set_parent(pending->popover, vd->widget);
	auto *content = pending->entry;
	if (collection)
		{
		content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
		gtk_box_append(GTK_BOX(content), gtk_label_new(_("New Collection")));
		gtk_box_append(GTK_BOX(content), pending->entry);
		pending->relative_paths = gtk_check_button_new_with_label(_("Save paths relative to the collection file"));
		gtk_box_append(GTK_BOX(content), pending->relative_paths);
		auto *create = gtk_button_new_with_label(_("Create"));
		g_signal_connect(create, "clicked", G_CALLBACK(+[](GtkButton *, gpointer data)
			{
			auto *vd = static_cast<ViewDir *>(data);
			if (vd->new_folder) vd_new_folder_activate(GTK_ENTRY(vd->new_folder->entry), vd);
			}), vd);
		gtk_box_append(GTK_BOX(content), create);
		}
	gtk_popover_set_child(GTK_POPOVER(pending->popover), content);
	g_signal_connect(pending->popover, "closed", G_CALLBACK(vd_new_folder_closed), vd);

	vd->new_folder = pending;
	g_signal_connect(pending->entry, "activate", G_CALLBACK(vd_new_folder_activate), vd);
	auto *keys = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(vd_new_folder_key), vd);
	gtk_widget_add_controller(content, keys);
	auto *focus = gtk_event_controller_focus_new();
	g_signal_connect(focus, "leave", G_CALLBACK(vd_new_folder_leave), vd);
	gtk_widget_add_controller(content, focus);
	// Start after the context menu has finished closing.
	pending->start_id = gtk_widget_add_tick_callback(vd->widget, vd_new_folder_start, vd, nullptr);
}

void vd_new_folder(ViewDir *vd, FileData *dir_fd)
{
	vd_new_item(vd, dir_fd, false);
}

void vd_new_collection(ViewDir *vd, FileData *dir_fd)
{
	vd_new_item(vd, dir_fd, true);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *-----------------------------------------------------------------------------
 * dnd
 *-----------------------------------------------------------------------------
 */

static void vd_dnd_drop_update(ViewDir *vd, gint x, gint y);

constexpr gchar VIEW_DIR_DRAG_DATA_KEY[] = "view-dir-drag-data";

static GdkContentProvider *vd_dnd_prepare(GtkDragSource *, gdouble, gdouble, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	if (!vd->click_fd) return nullptr;

	GList *list = g_list_prepend(nullptr, vd->click_fd);
	GdkContentProvider *provider = dnd_file_list_content_provider(list);
	g_list_free(list);

	return provider;
}

static void vd_dnd_begin(GtkDragSource *, GdkDrag *drag, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);

	g_object_set_data(G_OBJECT(drag), VIEW_DIR_DRAG_DATA_KEY, vd);
	vd_color_set(vd, vd->click_fd, TRUE);
}

static void vd_dnd_end(GtkDragSource *, GdkDrag *drag, gboolean, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);

	vd_color_set(vd, vd->click_fd, FALSE);
	if (vd->type == DIRVIEW_LIST && gdk_drag_get_selected_action(drag) == GDK_ACTION_MOVE)
		{
		vd_refresh(vd);
		}
}

static gboolean vd_auto_scroll_idle_cb(gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	if (vd->drop_fd)
		{
		GqPoint pos;
		if (widget_get_pointer_position(vd->view, pos))
			{
			vd_dnd_drop_update(vd, pos.x, pos.y);
			}
		}

	vd->drop_scroll_id = 0;
	return G_SOURCE_REMOVE;
}

void vd_dnd_drop_scroll_cancel(ViewDir *vd)
{
	g_clear_handle_id(&vd->drop_scroll_id, g_source_remove);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vd_dnd_drop_update(ViewDir *vd, gint x, gint y)
{
	FileData *fd = vd->type == DIRVIEW_LIST ? vdlist_fd_at_point(vd, x, y) : nullptr;

	if (vd->type == DIRVIEW_TREE)
		{
		if (g_autoptr(GtkTreePath) tpath = nullptr;
		    gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(vd->view), x, y, &tpath, nullptr, nullptr, nullptr))
			{
			fd = vd_get_fd_from_tree_path(vd, GTK_TREE_VIEW(vd->view), tpath);
			}
		}

	if (fd == vd->drop_fd) return;

	if (vd->drop_fd != vd->click_fd)
		{
		vd_color_set(vd, vd->drop_fd, FALSE);
		}

	vd->drop_fd = fd;
	vd->drop_fd_ref.reset(fd);

	if (vd->drop_fd)
		{
		vd_color_set(vd, vd->drop_fd, TRUE);
		}

	if (vd->dnd_drop_update_func)
		{
		vd->dnd_drop_update_func(vd);
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/**
 * @brief Check whether a drop can be accepted with GDK_ACTION_ASK.
 * @param drop The drop
 * @return Whether the windowing system completes drops offered as ask
 *
 * macOS has no ask drag operation and refuses such drops before they
 * reach the drop target.
 */
static gboolean vd_dnd_ask_supported(GdkDrop *drop)
{
#ifdef GDK_WINDOWING_MACOS
	return !GDK_IS_MACOS_DISPLAY(gdk_drop_get_display(drop));
#else
	(void)drop;
	return TRUE;
#endif
}

static GdkDragAction vd_dnd_select_action(GdkDrop *drop)
{
	GdkDragAction actions = gdk_drop_get_actions(drop);

	if (actions & GDK_ACTION_COPY) return GDK_ACTION_COPY;
	if (actions & GDK_ACTION_MOVE) return GDK_ACTION_MOVE;
	if (actions & GDK_ACTION_LINK) return GDK_ACTION_LINK;

	return GDK_ACTION_NONE;
}

static DnDAction vd_dnd_requested_action(GtkDropTargetAsync *target, GdkDrop *drop)
{
	switch (dnd_requested_action(target, drop))
		{
		case GDK_ACTION_COPY: return DND_ACTION_COPY;
		case GDK_ACTION_MOVE: return DND_ACTION_MOVE;
		default: return DND_ACTION_ASK;
		}
}

static GdkDragAction vd_dnd_drop_motion(GtkDropTargetAsync *target, GdkDrop *drop, gdouble x, gdouble y, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	GdkDrag *drag = gdk_drop_get_drag(drop);
	if (!drag || g_object_get_data(G_OBJECT(drag), VIEW_DIR_DRAG_DATA_KEY) != vd)
		{
		vd->click_fd = nullptr;
		}

	vd_dnd_drop_update(vd, x, y);

	gint h = gtk_widget_get_height(vd->view);
	gboolean near_edge = (y < VIEW_DIR_DND_SCROLL_REGION || y >= h - VIEW_DIR_DND_SCROLL_REGION);

	if (vd->drop_fd && near_edge)
		{
		const auto vd_auto_scroll_notify_cb = [vd](GtkWidget *, GqPoint)
		{
			if (!vd->drop_fd || vd->drop_list) return false;

			if (!vd->drop_scroll_id)
				{
				vd->drop_scroll_id = g_idle_add(vd_auto_scroll_idle_cb, vd);
				}

			return true;
		};
		widget_auto_scroll_start(vd->view, -1, VIEW_DIR_DND_SCROLL_REGION, vd_auto_scroll_notify_cb);
		}
	else
		{
		widget_auto_scroll_stop(vd->view);
		}

	if (!vd->drop_fd) return GDK_ACTION_NONE;

	const GdkDragAction actions = gdk_drop_get_actions(drop);
	if (vd_is_collection(vd->drop_fd))
		return (actions & GDK_ACTION_COPY) && access_file(vd->drop_fd->path, R_OK | W_OK)
		    ? GDK_ACTION_COPY : GDK_ACTION_NONE;
	switch (vd_dnd_requested_action(target, drop))
		{
		case DND_ACTION_COPY:
			return (actions & GDK_ACTION_COPY) ? GDK_ACTION_COPY : vd_dnd_select_action(drop);
		case DND_ACTION_MOVE:
			return (actions & GDK_ACTION_MOVE) ? GDK_ACTION_MOVE : vd_dnd_select_action(drop);
		case DND_ACTION_ASK:
			/* Where ask is not supported, the drop still shows the action menu. */
			if ((actions & GDK_ACTION_COPY) && (actions & GDK_ACTION_MOVE) && vd_dnd_ask_supported(drop)) return GDK_ACTION_ASK;
			return vd_dnd_select_action(drop);
		default:
			return vd_dnd_select_action(drop);
		}
}

static void vd_dnd_drop_leave(GtkDropTargetAsync *, GdkDrop *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	if (vd->drop_fd != vd->click_fd) vd_color_set(vd, vd->drop_fd, FALSE);

	vd->drop_fd = nullptr;
	vd->drop_fd_ref.reset(nullptr);
	vd_dnd_drop_scroll_cancel(vd);
	widget_auto_scroll_stop(vd->view);

	if (vd->dnd_drop_leave_func) vd->dnd_drop_leave_func(vd);
}

struct VdDropReadData
{
	GtkWidget *view;
	FileData *drop_fd;
	GList *files;
	GdkDragAction allowed_actions;
	graphene_point_t position;
	DnDAction action;
	gboolean collection;
};

GdkDragAction vd_drop_collection(FileData *destination, const GList *files, GdkDragAction allowed_actions, GError **error)
{
	if (!(allowed_actions & GDK_ACTION_COPY) || !vd_is_collection(destination) ||
	    !files || !access_file(destination->path, R_OK | W_OK)) return GDK_ACTION_NONE;
	g_autoptr(CollectionData) cd = collection_find(destination->path);
	const bool already_open = cd != nullptr;
	if (cd)
		collection_ref(cd);
	else
		{
		cd = collection_new(destination->path);
		if (!collection_load(cd, destination->path, COLLECTION_LOAD_NONE))
			{
			g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Unable to load collection:\n%s"), destination->path);
			return GDK_ACTION_NONE;
			}
		}
	bool accepted = false;
	for (auto *work = files; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		if (!isfile(fd->path) || file_extension_match(fd->path, GQ_COLLECTION_EXT)) continue;
		if (collection_list_find_fd(cd, fd) || collection_add(cd, fd, FALSE)) accepted = true;
		}
	if (accepted && !already_open && cd->changed && !collection_save(cd, destination->path))
		{
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Unable to save collection:\n%s"), destination->path);
		return GDK_ACTION_NONE;
		}
	return accepted ? GDK_ACTION_COPY : GDK_ACTION_NONE;
}

static void vd_dnd_drop_data_free(VdDropReadData *drop_data)
{
	if (!drop_data) return;

	g_object_unref(drop_data->view);
	file_data_unref(drop_data->drop_fd);
	file_data_list_free(drop_data->files);
	g_free(drop_data);
}

static gboolean vd_dnd_drop_menu_idle_cb(gpointer data)
{
	auto *drop_data = static_cast<VdDropReadData *>(data);
	auto *vd = static_cast<ViewDir *>(g_object_get_data(G_OBJECT(drop_data->view), VIEW_DIR_DATA_KEY));
	if (!vd) return G_SOURCE_REMOVE;

	file_data_list_free(vd->drop_list);
	vd->drop_list = g_steal_pointer(&drop_data->files);
	vd->drop_fd = drop_data->drop_fd;
	vd->drop_fd_ref.reset(drop_data->drop_fd);
	vd_drop_menu(vd, access_file(vd->drop_fd->path, W_OK | X_OK), drop_data->allowed_actions,
	             drop_data->position.x, drop_data->position.y);
	return G_SOURCE_REMOVE;
}

static void vd_dnd_drop_file_received(GdkDrop *drop, GList *list, gpointer data)
{
	auto *drop_data = static_cast<VdDropReadData *>(data);
	auto *vd = static_cast<ViewDir *>(g_object_get_data(G_OBJECT(drop_data->view), VIEW_DIR_DATA_KEY));
	auto action = GDK_ACTION_NONE;
	if (drop_data->collection)
		{
		g_autoptr(GError) error = nullptr;
		if (vd) action = vd_drop_collection(drop_data->drop_fd, list, gdk_drop_get_actions(drop), &error);
		gdk_drop_finish(drop, action);
		if (error) file_util_warning_dialog(_("Collection update failed"), error->message, GQ_ICON_DIALOG_ERROR, vd->widget);
		vd_dnd_drop_data_free(drop_data);
		return;
		}

	if (vd && drop_data->drop_fd && list)
		{
		file_data_list_free(vd->drop_list);
		vd->drop_list = filelist_copy(list);
		vd->drop_fd = drop_data->drop_fd;
		vd->drop_fd_ref.reset(drop_data->drop_fd);

		const gboolean writable = access_file(vd->drop_fd->path, W_OK | X_OK);
		if (writable && drop_data->action == DND_ACTION_COPY &&
		    (gdk_drop_get_actions(drop) & GDK_ACTION_COPY))
			{
			GList *copy_list = vd->drop_list;
			vd->drop_list = nullptr;
			file_util_copy_simple(copy_list, vd->drop_fd->path, vd->widget);
			action = GDK_ACTION_COPY;
			}
		else if (writable && drop_data->action == DND_ACTION_MOVE &&
		         (gdk_drop_get_actions(drop) & GDK_ACTION_MOVE))
			{
			GList *move_list = vd->drop_list;
			vd->drop_list = nullptr;
			file_util_move_simple(move_list, vd->drop_fd->path, vd->widget);
			action = GDK_ACTION_MOVE;
			}
		else
			{
			/* The menu owns the eventual operation, so the source must not
			 * remove its data before the user chooses an action. */
			action = (gdk_drop_get_actions(drop) & GDK_ACTION_COPY) ? GDK_ACTION_COPY : GDK_ACTION_NONE;
			drop_data->files = g_steal_pointer(&vd->drop_list);
			drop_data->allowed_actions = gdk_drop_get_actions(drop);
			gdk_drop_finish(drop, action);
			g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, vd_dnd_drop_menu_idle_cb, drop_data,
			               +[](gpointer data) { vd_dnd_drop_data_free(static_cast<VdDropReadData *>(data)); });
			return;
			}
		}

	gdk_drop_finish(drop, action);
	vd_dnd_drop_data_free(drop_data);
}

static gboolean vd_dnd_drop(GtkDropTargetAsync *target, GdkDrop *drop, gdouble x, gdouble y, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	vd_dnd_drop_update(vd, x, y);
	vd_dnd_drop_scroll_cancel(vd);
	widget_auto_scroll_stop(vd->view);

	if (!vd->drop_fd) return FALSE;
	const bool collection = vd_is_collection(vd->drop_fd);
	if (collection && (!(gdk_drop_get_actions(drop) & GDK_ACTION_COPY) ||
	                   !access_file(vd->drop_fd->path, R_OK | W_OK))) return FALSE;

	auto *drop_data = g_new0(VdDropReadData, 1);
	drop_data->view = GTK_WIDGET(g_object_ref(vd->view));
	drop_data->drop_fd = file_data_ref(vd->drop_fd);
	drop_data->action = vd_dnd_requested_action(target, drop);
	drop_data->collection = collection;
	graphene_point_t point{static_cast<float>(x), static_cast<float>(y)};
	if (!gtk_widget_compute_point(vd->view, vd->widget, &point, &drop_data->position)) drop_data->position = point;

	dnd_read_file_list_async(drop, vd_dnd_drop_file_received, drop_data);

	return TRUE;
}

void vd_dnd_init(ViewDir *vd)
{
	g_object_set_data(G_OBJECT(vd->view), VIEW_DIR_DATA_KEY, vd);
	GtkDragSource *drag_source = gtk_drag_source_new();
	gtk_drag_source_set_actions(drag_source, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag_source), 0);
	g_signal_connect(drag_source, "prepare", G_CALLBACK(vd_dnd_prepare), vd);
	g_signal_connect(drag_source, "drag-begin", G_CALLBACK(vd_dnd_begin), vd);
	g_signal_connect(drag_source, "drag-end", G_CALLBACK(vd_dnd_end), vd);
	gtk_widget_add_controller(vd->view, GTK_EVENT_CONTROLLER(drag_source));

	GdkContentFormats *formats = dnd_file_drop_formats();
	GtkDropTargetAsync *drop_target = gtk_drop_target_async_new(formats, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_ASK));

	g_signal_connect(drop_target, "drag-enter", G_CALLBACK(vd_dnd_drop_motion), vd);
	g_signal_connect(drop_target, "drag-motion", G_CALLBACK(vd_dnd_drop_motion), vd);
	g_signal_connect(drop_target, "drag-leave", G_CALLBACK(vd_dnd_drop_leave), vd);
	g_signal_connect(drop_target, "drop", G_CALLBACK(vd_dnd_drop), vd);

	gtk_widget_add_controller(vd->view, GTK_EVENT_CONTROLLER(drop_target));
}

/*
 *----------------------------------------------------------------------------
 * callbacks
 *----------------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void vd_color_cb(GtkTreeViewColumn *, GtkCellRenderer *cell, GtkTreeModel *tree_model, GtkTreeIter *iter, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	gboolean set;

	gtk_tree_model_get(tree_model, iter, DIR_COLUMN_COLOR, &set, -1);

	GdkRGBA color_bg;
	gtk_widget_get_color(vd->view, &color_bg);
	color_bg.alpha = 0.35;
	shift_color(color_bg);

	g_object_set(cell,
	             "cell-background-rgba", &color_bg,
	             "cell-background-set", set,
	             nullptr);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void vd_activate_cb(GtkTreeView *tview, GtkTreePath *tpath, GtkTreeViewColumn *, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	FileData *fd = vd_get_fd_from_tree_path(vd, tview, tpath);

	vd_select_row(vd, fd);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vd_gesture_release_cb(GtkGestureClick *gesture, gint n_press, gdouble x, gdouble y, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	if (vd->new_folder) return;
	const guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));

	if (layout_handle_user_defined_mouse_buttons(vd->layout, button))
		{
		gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
		return;
		}

	if (vd->type == DIRVIEW_LIST)
		{
		vdlist_release_cb(vd, n_press, button, x, y);
		return;
		}

	if (!vd->click_fd) return;

	vd_color_set(vd, vd->click_fd, FALSE);

	if (button != GDK_BUTTON_PRIMARY)
		{
		gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
		return;
		}

	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	FileData *fd = vd->type == DIRVIEW_LIST ? vdlist_fd_at_point(vd, x, y) : nullptr;
	if (vd->type == DIRVIEW_TREE && (x != 0 || y != 0))
		{
		if (g_autoptr(GtkTreePath) tpath = nullptr;
		    gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(widget), x, y, &tpath, nullptr, nullptr, nullptr))
			{
			fd = vd_get_fd_from_tree_path(vd, GTK_TREE_VIEW(widget), tpath);
			}
		}

	if (fd && vd->click_fd == fd) vd_select_row(vd, vd->click_fd);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static gboolean vd_key_pressed_cb(GtkEventControllerKey *controller, guint keyval, guint, GdkModifierType, gpointer data)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	auto vd = static_cast<ViewDir *>(data);
	if (vd->new_folder) return FALSE;
	gboolean ret = FALSE;

	switch (vd->type)
	{
	case DIRVIEW_LIST: ret = vdlist_press_key_cb(widget, keyval, data); break;
	case DIRVIEW_TREE: ret = vdtree_press_key_cb(widget, keyval, data); break;
	}

	return ret;
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void vd_gesture_press_cb(GtkGestureClick *gesture, gint, gdouble x, gdouble y, gpointer data)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	const guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));

	auto *vd = static_cast<ViewDir *>(data);
	if (vd->new_folder) return;

	if (button == GDK_BUTTON_SECONDARY)
		{
		if (vd->type == DIRVIEW_LIST)
			{
			vd->click_fd = vdlist_fd_at_point(vd, x, y);
			}
		else if (g_autoptr(GtkTreePath) tpath = nullptr;
		         gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(widget), x, y, &tpath, nullptr, nullptr, nullptr))
			{
			GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(widget));
			GtkTreeIter iter;
			gtk_tree_model_get_iter(model, &iter, tpath);
			NodeData *nd = nullptr;
			gtk_tree_model_get(model, &iter, DIR_COLUMN_POINTER, &nd, -1);
			vd->click_fd = nd ? nd->fd : nullptr;
			}

		if (vd->click_fd)
			{
			vd_color_set(vd, vd->click_fd, TRUE);
			}

		vd_pop_menu(vd, vd->click_fd, widget, x, y);

		gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
		return;
		}

	bool ret = false;

	switch (vd->type)
	{
	case DIRVIEW_LIST: vdlist_press_cb(vd, button, x, y); break;
	case DIRVIEW_TREE: ret = vdtree_press_cb(vd, widget, button, x, y); break;
	}

	if (ret) gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static void vd_notify_cb(FileData *fd, NotifyType type, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	if (!vd->dir_fd || vd->new_folder) return;
	if (!S_ISDIR(fd->mode)) return; /* this gives correct results even on recently deleted files/directories */

	DEBUG_LOG(DebugCategory::UI, 3, "Notify vd: %s %04x", fd->path, type); // NOTRANSLATE: Diagnostic message.

	g_autofree gchar *base = remove_level_from_path(fd->path);

	if (vd->type == DIRVIEW_LIST)
		{
		bool should_refresh = (fd == vd->dir_fd);

		if (!should_refresh)
			{
			should_refresh = (strcmp(base, vd->dir_fd->path) == 0);
			}

		if ((type & NOTIFY_CHANGE) && fd->change)
			{
			if (!should_refresh && fd->change->dest)
				{
				g_autofree gchar *dest_base = remove_level_from_path(fd->change->dest);
				should_refresh = (strcmp(dest_base, vd->dir_fd->path) == 0);
				}

			if (!should_refresh && fd->change->source)
				{
				g_autofree gchar *source_base = remove_level_from_path(fd->change->source);
				should_refresh = (strcmp(source_base, vd->dir_fd->path) == 0);
				}
			}

		if (should_refresh) vd_refresh(vd);
		}

	if (vd->type == DIRVIEW_TREE)
		{
		const auto refresh_parent = [vd](const gchar *path)
			{
			if (!path) return;
			g_autofree gchar *parent = remove_level_from_path(path);
			auto parent_fd = FileData::new_dir(parent);
			GtkTreeIter iter;
			if (vd_find_row(vd, parent_fd, &iter))
				{
				vdtree_populate_path_by_iter(vd, &iter, TRUE, vd->dir_fd);
				}
			};
		refresh_parent(fd->path);
		if ((type & NOTIFY_CHANGE) && fd->change)
			{
			refresh_parent(fd->change->source);
			refresh_parent(fd->change->dest);
			}
		}
}

#include "view-dir-actions.inc"

ViewDir *vd_new(LayoutWindow *lw)
{
	auto *vd = new ViewDir();

	vd->widget = gtk_scrolled_window_new();
	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(vd->widget), true);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(vd->widget),
				       GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);

	vd->layout = lw;
	vd->pf = folder_icons_new();

	switch (lw->options.dir_view_type)
		{
		case DIRVIEW_LIST: vd = vdlist_new(vd); break;
		case DIRVIEW_TREE: vd = vdtree_new(vd); break;
		}

	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(vd->widget), vd->view);
	// Keep the view alive until directory cleanup has released its model data.
	g_object_ref(vd->view);

	vd_dnd_init(vd);

	if (vd->type == DIRVIEW_TREE)
		{
		g_signal_connect(G_OBJECT(vd->view), "row_activated", G_CALLBACK(vd_activate_cb), vd);
		}
	g_signal_connect(G_OBJECT(vd->widget), "destroy",
			 G_CALLBACK(vd_destroy_cb), vd);
	GtkEventController *key_controller = gtk_event_controller_key_new();
	if (vd->type == DIRVIEW_LIST)
		{
		gtk_event_controller_set_propagation_phase(key_controller, GTK_PHASE_CAPTURE);
		}
	g_signal_connect(key_controller, "key-pressed", G_CALLBACK(vd_key_pressed_cb), vd);
	gtk_widget_add_controller(vd->view, key_controller);

	GtkGesture *gesture = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), 0);
	if (vd->type == DIRVIEW_LIST)
		{
		gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture), GTK_PHASE_CAPTURE);
		}

	g_signal_connect(gesture, "pressed",  G_CALLBACK(vd_gesture_press_cb), vd);
	g_signal_connect(gesture, "released",  G_CALLBACK(vd_gesture_release_cb), vd);

	gtk_widget_add_controller(vd->view, GTK_EVENT_CONTROLLER(gesture));

	file_data_register_notify_func(vd_notify_cb, vd, NOTIFY_PRIORITY_HIGH);

	/* vd_set_fd expects that vd_notify_cb is already registered */
	if (lw->dir_fd) vd_set_fd(vd, lw->dir_fd);

	GApplication *app = g_application_get_default();
	register_actions_from_table(GTK_APPLICATION(app), lw->window, view_dir_actions, get_keyfile_merged(), vd);


	return vd;
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
