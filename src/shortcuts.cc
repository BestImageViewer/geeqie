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

#include "shortcuts.h"

#include <string>

#include <unistd.h>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib-object.h>
#include <glib.h>

#include "collect-io.h"
#include "compat.h"
#include "filedata.h"
#include "intl.h"
#include "layout-image.h"
#include "layout.h"
#include "main-defines.h"
#include "ui-bookmark.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "utilops.h"

namespace
{

#define SHORTCUTS     "shortcuts"

struct ShortcutDrop
{
	std::string path;
	GList *files;
	GtkWidget *parent;
	GtkWidget *popover;
	GWeakRef icon_target;
	ShortcutDrop(const gchar *destination, GList *list, GtkWidget *root, GtkWidget *menu, GtkWidget *target)
		: path(destination), files(filelist_copy(list)), parent(root), popover(menu)
		{
		g_weak_ref_init(&icon_target, target);
		}
	~ShortcutDrop() { file_data_list_free(files); g_weak_ref_clear(&icon_target); }
};

void shortcuts_transfer_cb(GSimpleAction *action, GVariant *, gpointer data)
{
	auto *pending = static_cast<ShortcutDrop *>(data);
	if (g_str_equal(g_action_get_name(G_ACTION(action)), "cancel"))
		{
		gtk_popover_popdown(GTK_POPOVER(pending->popover));
		return;
		}
	// File operations can change the widget tree and dismiss the menu.
	const auto path = pending->path;
	auto *parent = pending->parent;
	g_autoptr(FileDataList) files = filelist_copy(pending->files);
	g_autoptr(GtkWidget) icon_target = GTK_WIDGET(g_weak_ref_get(&pending->icon_target));
	gtk_popover_popdown(GTK_POPOVER(pending->popover));
	if (g_str_equal(g_action_get_name(G_ACTION(action)), "icon"))
		{
		if (icon_target) bookmark_receive_icon_drop(icon_target, files);
		}
	else if (g_str_equal(g_action_get_name(G_ACTION(action)), "move"))
		file_util_move_simple(g_steal_pointer(&files), path.c_str(), parent);
	else if (isfile(path.c_str()) && file_extension_match(path.c_str(), GQ_COLLECTION_EXT))
		{
		for (auto *work = files; work; work = work->next)
			{
			auto *fd = static_cast<FileData *>(work->data);
			if (isfile(fd->path)) collect_manager_add(fd, path.c_str());
			}
		}
	else
		file_util_copy_simple(g_steal_pointer(&files), path.c_str(), parent);
}

void shortcuts_add_cb(GtkWidget *, gpointer data)
{
	auto *bookmarks = static_cast<GtkWidget *>(data);

	bookmark_add_dialog(_("Add Shortcut - Geeqie"), bookmarks);
}

} // namespace

GdkDragAction shortcuts_drop_files(const gchar *path, GList *list, const BookmarkDropInfo &info)
{
	if (!path || !list || !gtk_widget_get_mapped(info.widget)) return GDK_ACTION_NONE;
	bool offer_icon = info.icon_target && !list->next && (info.allowed_actions & GDK_ACTION_COPY);
	if (offer_icon)
		{
		auto *fd = static_cast<FileData *>(list->data);
		g_autofree gchar *file_path = path_from_utf8(fd->path);
		offer_icon = gdk_pixbuf_get_file_info(file_path, nullptr, nullptr) != nullptr;
		}
	const bool collection = isfile(path) && file_extension_match(path, GQ_COLLECTION_EXT);
	const bool choose_icon = offer_icon;
	if (collection && !choose_icon)
		{
		if (!(info.allowed_actions & GDK_ACTION_COPY) || !access_file(path, R_OK | W_OK)) return GDK_ACTION_NONE;
		bool added = false;
		for (auto *work = list; work; work = work->next)
			{
			auto *fd = static_cast<FileData *>(work->data);
			if (!isfile(fd->path)) continue;
			collect_manager_add(fd, path);
			added = true;
			}
		return added ? GDK_ACTION_COPY : GDK_ACTION_NONE;
		}
	const bool folder = isdir(path) && access_file(path, W_OK | X_OK);
	if (!folder && !choose_icon) return GDK_ACTION_NONE;
	if (!choose_icon && info.action == GDK_ACTION_COPY && (info.allowed_actions & GDK_ACTION_COPY))
		{
		file_util_copy_simple(filelist_copy(list), path, info.widget);
		return GDK_ACTION_COPY;
		}
	if (!choose_icon && info.action == GDK_ACTION_MOVE && (info.allowed_actions & GDK_ACTION_MOVE))
		{
		file_util_move_simple(filelist_copy(list), path, info.widget);
		return GDK_ACTION_MOVE;
		}
	// Finish deferred menu drops as COPY so the source never removes its files.
	if (!(info.allowed_actions & GDK_ACTION_COPY)) return GDK_ACTION_NONE;
	auto *parent = GTK_WIDGET(gtk_widget_get_root(info.widget));
	if (auto *old = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(parent), "shortcut-drop-popup")))
		gtk_popover_popdown(GTK_POPOVER(old));
	g_autoptr(GMenu) menu = g_menu_new();
	const bool can_copy = folder || (collection && access_file(path, R_OK | W_OK));
	if (can_copy) g_menu_append(menu, collection ? _("_Add to collection") : _("_Copy"), "shortcut-drop.copy");
	if (folder) g_menu_append(menu, _("_Move"), "shortcut-drop.move");
	if (offer_icon) g_menu_append(menu, _("Use as shortcut _icon"), "shortcut-drop.icon");
	g_menu_append(menu, _("Cancel"), "shortcut-drop.cancel");
	auto *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	g_object_set_data_full(G_OBJECT(popover), "shortcut-drop-data",
	                       new ShortcutDrop(path, list, parent, popover, info.icon_target),
	                       +[](gpointer data) { delete static_cast<ShortcutDrop *>(data); });
	auto *pending = g_object_get_data(G_OBJECT(popover), "shortcut-drop-data");
	g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
	for (const auto *name : {"copy", "move", "cancel", "icon"})
		{
		g_autoptr(GSimpleAction) action = g_simple_action_new(name, nullptr);
		const bool enabled = g_str_equal(name, "icon") ? offer_icon :
		                     g_str_equal(name, "copy") ? can_copy :
		                     g_str_equal(name, "move") ? folder && (info.allowed_actions & GDK_ACTION_MOVE) : true;
		g_simple_action_set_enabled(action, enabled);
		g_signal_connect(action, "activate", G_CALLBACK(shortcuts_transfer_cb), pending);
		g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(action));
		}
	gtk_widget_insert_action_group(popover, "shortcut-drop", G_ACTION_GROUP(group));
	popover_set_parent(popover, parent);
	g_object_set_data(G_OBJECT(parent), "shortcut-drop-popup", popover);
	g_signal_connect_object(popover, "closed", G_CALLBACK(+[](GtkPopover *popover, gpointer data)
		{
		if (g_object_get_data(G_OBJECT(data), "shortcut-drop-popup") == popover)
			g_object_set_data(G_OBJECT(data), "shortcut-drop-popup", nullptr);
		}), parent, G_CONNECT_DEFAULT);
	graphene_point_t point{};
	if (!gtk_widget_compute_point(info.widget, parent, &info.position, &point)) point = info.position;
	GdkRectangle anchor{static_cast<int>(point.x), static_cast<int>(point.y), 1, 1};
	gtk_popover_set_pointing_to(GTK_POPOVER(popover), &anchor);
	popover_setup_nonmodal(popover, parent);
	popover_popup(popover);
	return GDK_ACTION_COPY;
}

GtkWidget *shortcuts_new(LayoutWindow *lw)
{
	if (!lw) return nullptr;

	GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);

	const auto shortcuts_bookmark_select = [lw](const gchar *path) { layout_set_path(lw, path); };
	GtkWidget *bookmarks = bookmark_list_new(SHORTCUTS, shortcuts_bookmark_select);
	bookmark_list_set_drop_func(bookmarks, shortcuts_drop_files);
	bookmark_list_set_image_activate_func(bookmarks, [lw](const gchar *image_path)
		{
		FileDataRef fd = FileData::new_group(image_path);
		/* Keep an open collection when the image is part of it */
		const gint row = layout_list_get_index(lw, fd);
		if (row >= 0) layout_image_set_index(lw, row);
		else if (!layout_set_fd(lw, fd)) return;
		layout_image_full_screen_start(lw);
		});
	bookmark_list_set_check_availability(bookmarks, TRUE);
	bookmark_list_set_unavailable_last(bookmarks, true);
	bookmark_list_set_icon_size(bookmarks, lw->options.shortcuts_icon_size);
	bookmark_list_set_grid(bookmarks, lw->options.shortcuts_grid);
	bookmark_list_set_selected_style(bookmarks, "shortcut-current");
	bookmark_list_set_view_func(bookmarks, [lw](gint icon_size, gboolean grid)
		{
		lw->options.shortcuts_icon_size = icon_size;
		lw->options.shortcuts_grid = grid;
		});
	gtk_widget_set_hexpand(bookmarks, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(bookmarks, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(vbox), bookmarks);
	g_set_weak_pointer(&lw->shortcuts, bookmarks);

	GtkWidget *tbar = pref_toolbar_new(vbox);

	pref_toolbar_button(tbar, GQ_ICON_ADD, _("Add"), FALSE,
	                    _("Add Shortcut"),
	                    G_CALLBACK(shortcuts_add_cb), bookmarks);

	return vbox;
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
