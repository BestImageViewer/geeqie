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

#include "view-dir-list.h"

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>

#include <glib-object.h>
#include <graphene.h>

#include "date-time.h"
#include "filedata.h"
#include "layout.h"
#include "main-defines.h"
#include "options.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-tree-edit.h"
#include "utilops.h"
#include "view-dir.h"
#include "win32-compat.h"

struct ViewDirInfoList
{
	GList *list;
	GtkWidget *box;
	GHashTable *labels;
	GHashTable *buttons;
	FileData *selected_fd;
	guint scroll_id;
};

#define VDLIST(_vd_) ((ViewDirInfoList *)((_vd_)->info))

namespace
{

constexpr gchar VDLIST_FD_DATA[] = "vdlist-fd";

} // namespace

static GtkWidget *vdlist_icon_widget_new(const gchar *icon_name, const gchar *emblem_name, GIcon *icon)
{
	GtkWidget *image = icon ? gtk_image_new_from_gicon(icon) : ui_image_new_from_icon_name(icon_name);
	gtk_image_set_pixel_size(GTK_IMAGE(image), 16);
	GtkWidget *content = image;
	if (emblem_name)
		{
		GtkWidget *overlay = gtk_overlay_new();
		GtkWidget *emblem = ui_image_new_from_icon_name(emblem_name);
		gtk_image_set_pixel_size(GTK_IMAGE(emblem), 10);
		gtk_widget_set_halign(emblem, GTK_ALIGN_END);
		gtk_widget_set_valign(emblem, GTK_ALIGN_END);
		gtk_overlay_set_child(GTK_OVERLAY(overlay), image);
		gtk_overlay_add_overlay(GTK_OVERLAY(overlay), emblem);
		content = overlay;
		}

	GtkWidget *hit_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_size_request(hit_box, 16, 16);
	gtk_box_append(GTK_BOX(hit_box), content);
	return hit_box;
}

/*
 *-----------------------------------------------------------------------------
 * misc
 *-----------------------------------------------------------------------------
 */

FileData *vdlist_row_by_path(ViewDir *vd, const gchar *path, gint *row)
{
	GList *work;
	gint n;

	if (!path)
		{
		if (row) *row = -1;
		return nullptr;
		}

	n = 0;
	work = VDLIST(vd)->list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		if (strcmp(fd->path, path) == 0)
			{
			if (row) *row = n;
			return fd;
			}
		work = work->next;
		n++;
		}

	if (row) *row = -1;
	return nullptr;
}

/*
 *-----------------------------------------------------------------------------
 * dnd
 *-----------------------------------------------------------------------------
 */

void vdlist_scroll_to_fd(ViewDir *vd, FileData *fd, gfloat)
{
	vdlist_color_set(vd, fd, TRUE);
	if (!gtk_widget_get_realized(vd->view)) return;

	auto *button = static_cast<GtkWidget *>(g_hash_table_lookup(VDLIST(vd)->buttons, fd));
	if (button && !gtk_widget_has_focus(button)) gtk_widget_grab_focus(button);
}

/*
 *-----------------------------------------------------------------------------
 * main
 *-----------------------------------------------------------------------------
 */

static gboolean vdlist_populate(ViewDir *vd, gboolean clear)
{
	if (VDLIST(vd)->scroll_id)
		{
		gtk_widget_remove_tick_callback(vd->view, VDLIST(vd)->scroll_id);
		VDLIST(vd)->scroll_id = 0;
		}

	(void)clear;
	GList *work;
	GList *old_list;
	gboolean ret;
	FileData *fd;
	const auto settings = vd->layout ? vd->layout->options.dir_view_list_sort : FileData::FileList::SortSettings{ SORT_NAME, TRUE, TRUE };

	old_list = VDLIST(vd)->list;

	ret = vd_read_directories(vd->dir_fd, &VDLIST(vd)->list);
	VDLIST(vd)->list = filelist_sort(VDLIST(vd)->list, settings);

	/* add . and .. */

	if (options->file_filter.show_parent_directory && strcmp(vd->dir_fd->path, G_DIR_SEPARATOR_S) != 0)
		{
		g_autofree gchar *filepath = g_build_filename(vd->dir_fd->path, "..", NULL);
		fd = file_data_new_dir(filepath);
		VDLIST(vd)->list = g_list_prepend(VDLIST(vd)->list, fd);
		}

	if (options->file_filter.show_dot_directory)
		{
		g_autofree gchar *filepath = g_build_filename(vd->dir_fd->path, ".", NULL);
		fd = file_data_new_dir(filepath);
		VDLIST(vd)->list = g_list_prepend(VDLIST(vd)->list, fd);
		}

	for (GtkWidget *child = gtk_widget_get_first_child(VDLIST(vd)->box); child;)
		{
		auto *next = gtk_widget_get_next_sibling(child);
		// Context menus are also parented to the box. Refresh only its rows.
		if (!GTK_IS_POPOVER(child)) gtk_box_remove(GTK_BOX(VDLIST(vd)->box), child);
		child = next;
		}

	g_hash_table_remove_all(VDLIST(vd)->labels);
	g_hash_table_remove_all(VDLIST(vd)->buttons);

	work = VDLIST(vd)->list;
	while (work)
		{
		const gchar *icon_name;
		const gchar *emblem_name = nullptr;
		const gchar *date = "";

		fd = static_cast<FileData *>(work->data);

		if (vd_is_collection(fd))
			{
			icon_name = GQ_ICON_FOLDER_PICTURES;
			}
		else if (access_file(fd->path, R_OK | X_OK) && fd->name)
			{
			if (islink(fd->path))
				{
				icon_name = GQ_ICON_DIRECTORY;
				emblem_name = GQ_ICON_LINK;
				}
			else if (fd->name[0] == '.' && fd->name[1] == '\0')
				{
				icon_name = GQ_ICON_OPEN;
				}
			else if (fd->name[0] == '.' && fd->name[1] == '.' && fd->name[2] == '\0')
				{
				icon_name = GQ_ICON_GO_UP;
				}
			else if (!access_file(fd->path, W_OK) )
				{
				icon_name = GQ_ICON_DIRECTORY;
				emblem_name = GQ_ICON_READONLY;
				}
			else
				{
				icon_name = GQ_ICON_DIRECTORY;
				if (vd->layout && vd->layout->options.show_directory_date)
					date = text_from_time(fd->date);
				}
			}
		else
			{
			icon_name = GQ_ICON_DIRECTORY;
			emblem_name = GQ_ICON_UNREADABLE;
			}

		g_autofree gchar *link = vd_is_collection(fd) ? g_strdup(fd->path) :
		    islink(fd->path) ? realpath(fd->path, nullptr) : nullptr;
		g_autofree gchar *display_name = vd_display_name(fd);
		GtkWidget *button = gtk_button_new();
		GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
		GtkWidget *icon_widget = vdlist_icon_widget_new(icon_name, emblem_name, vd_is_collection(fd) ? vd->pf->collection : nullptr);
		GtkWidget *name = gtk_label_new(display_name);
		GtkWidget *date_label = gtk_label_new(date);

		gtk_widget_set_hexpand(button, TRUE);
		gtk_widget_add_css_class(button, "flat");
		gtk_widget_add_css_class(button, "vdlist-row-button");
		gtk_widget_set_focusable(button, TRUE);
		gtk_widget_set_hexpand(name, TRUE);
		gtk_widget_set_can_target(name, FALSE);
		gtk_label_set_xalign(GTK_LABEL(name), 0.0);
		gtk_label_set_xalign(GTK_LABEL(date_label), 0.0);
		gtk_widget_set_tooltip_text(button, link);

		gtk_box_append(GTK_BOX(row), icon_widget);
		gtk_box_append(GTK_BOX(row), name);
		gtk_box_append(GTK_BOX(row), date_label);
		gtk_button_set_child(GTK_BUTTON(button), row);

		g_object_set_data(G_OBJECT(button), VDLIST_FD_DATA, fd);
		g_object_set_data(G_OBJECT(row), VDLIST_FD_DATA, fd);
		g_object_set_data(G_OBJECT(icon_widget), VDLIST_FD_DATA, fd);
		g_object_set_data(G_OBJECT(name), VDLIST_FD_DATA, fd);
		g_object_set_data(G_OBJECT(date_label), VDLIST_FD_DATA, fd);

		g_hash_table_insert(VDLIST(vd)->buttons, fd, button);
		g_hash_table_insert(VDLIST(vd)->labels, fd, name);

		gtk_box_append(GTK_BOX(VDLIST(vd)->box), button);
		work = work->next;
		}


	vd->click_fd = nullptr;
	vd->drop_fd = nullptr;
	VDLIST(vd)->selected_fd = nullptr;

	file_data_list_free(old_list);
	return ret;
}

static gboolean vdlist_scroll_after_layout(GtkWidget *, GdkFrameClock *, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	auto *button = static_cast<GtkWidget *>(g_hash_table_lookup(VDLIST(vd)->buttons, VDLIST(vd)->selected_fd));
	if (button)
		{
		/* Newly populated rows have no allocation until the next layout. */
		if (gtk_widget_get_height(button) == 0) return G_SOURCE_CONTINUE;

		graphene_rect_t bounds;
		if (gtk_widget_compute_bounds(button, vd->view, &bounds))
			{
			GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vd->widget));
			gtk_adjustment_set_value(adjustment, bounds.origin.y);
			}
		}

	VDLIST(vd)->scroll_id = 0;
	return G_SOURCE_REMOVE;
}

gboolean vdlist_set_fd(ViewDir *vd, FileData *dir_fd)
{
	gboolean ret;

	if (!dir_fd) return FALSE;
	if (vd->dir_fd == dir_fd) return TRUE;

	g_autofree gchar *old_path = nullptr; /* Used to store directory for walking up */
	if (vd->dir_fd)
		{
		g_autofree gchar *base = remove_level_from_path(vd->dir_fd->path);
		if (strcmp(base, dir_fd->path) == 0)
			{
			old_path = g_strdup(filename_from_path(vd->dir_fd->path));
			}
		}

	vd->dir_fd.reset(dir_fd);

	ret = vdlist_populate(vd, TRUE);

	/* scroll to make last path visible */
	FileData *found = nullptr;
	GList *work;

	work = VDLIST(vd)->list;
	while (work && !found)
		{
		auto fd = static_cast<FileData *>(work->data);
		if (!old_path || strcmp(old_path, fd->name) == 0) found = fd;
		work = work->next;
		}

	if (found)
		{
		vdlist_scroll_to_fd(vd, found, 0.5);
		VDLIST(vd)->scroll_id = gtk_widget_add_tick_callback(vd->view, vdlist_scroll_after_layout, vd, nullptr);
		}

	return ret;
}

void vdlist_refresh(ViewDir *vd)
{
	g_autofree gchar *clicked_path = vd->click_fd ? g_strdup(vd->click_fd->path) : nullptr;
	g_autofree gchar *selected_path = VDLIST(vd)->selected_fd ? g_strdup(VDLIST(vd)->selected_fd->path) : nullptr;
	auto *selected_button = static_cast<GtkWidget *>(g_hash_table_lookup(VDLIST(vd)->buttons, VDLIST(vd)->selected_fd));
	const gboolean restore_focus = selected_button && gtk_widget_has_focus(selected_button);
	const gboolean scroll_pending = VDLIST(vd)->scroll_id != 0;
	vdlist_populate(vd, FALSE);
	vd->click_fd = vdlist_row_by_path(vd, clicked_path, nullptr);
	if (FileData *fd = vdlist_row_by_path(vd, selected_path, nullptr))
		{
		vdlist_color_set(vd, fd, TRUE);
		if (restore_focus)
			{
			vdlist_focus_by_path(vd, selected_path);
			}
		else if (scroll_pending)
			{
			VDLIST(vd)->scroll_id = gtk_widget_add_tick_callback(vd->view, vdlist_scroll_after_layout, vd, nullptr);
			}
		}
}

gboolean vdlist_press_key_cb(GtkWidget *widget, guint keyval, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter)
		{
		GtkRoot *root = gtk_widget_get_root(widget);
		GtkWidget *focus = root ? gtk_root_get_focus(root) : nullptr;
		if (!GTK_IS_BUTTON(focus)) return FALSE;

		auto *fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(focus), VDLIST_FD_DATA));
		if (!fd || !vd->select_func) return FALSE;

		vd->select_func(vd, fd, vd->select_data);
		return TRUE;
		}

	if (keyval == GDK_KEY_Up || keyval == GDK_KEY_KP_Up ||
	    keyval == GDK_KEY_Down || keyval == GDK_KEY_KP_Down)
		{
		GList *work = g_list_find(VDLIST(vd)->list, VDLIST(vd)->selected_fd);
		if (!work) work = keyval == GDK_KEY_Up || keyval == GDK_KEY_KP_Up ?
		                  g_list_last(VDLIST(vd)->list) : VDLIST(vd)->list;
		else work = keyval == GDK_KEY_Up || keyval == GDK_KEY_KP_Up ? work->prev : work->next;

		if (work) vdlist_scroll_to_fd(vd, static_cast<FileData *>(work->data), 0.5);
		return TRUE;
		}

	if (keyval != GDK_KEY_Menu) return FALSE;

	vd->click_fd = VDLIST(vd)->selected_fd;

	vd_color_set(vd, vd->click_fd, TRUE);

	vd_pop_menu(vd, vd->click_fd);

	return TRUE;
}

void vdlist_press_cb(ViewDir *vd, guint button, gdouble x, gdouble y)
{
	vd->click_fd = vdlist_fd_at_point(vd, x, y);
	if (button == GDK_BUTTON_PRIMARY && vd->click_fd)
		{
		vdlist_scroll_to_fd(vd, vd->click_fd, 0.5);
		}
}

void vdlist_release_cb(ViewDir *vd, gint n_press, guint button, gdouble x, gdouble y)
{
	if (button != GDK_BUTTON_PRIMARY || !vd->click_fd) return;
	if (vdlist_fd_at_point(vd, x, y) != vd->click_fd) return;

	if ((vd_is_collection(vd->click_fd) || options->view_dir_list_single_click_enter || n_press == 2) && vd->select_func)
		{
		vd->select_func(vd, vd->click_fd, vd->select_data);
		}
}

void vdlist_destroy_cb(GtkWidget *widget, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	vd_dnd_drop_scroll_cancel(vd);
	widget_auto_scroll_stop(widget);
	if (VDLIST(vd)->scroll_id) gtk_widget_remove_tick_callback(vd->view, VDLIST(vd)->scroll_id);

	g_clear_pointer(&VDLIST(vd)->labels, g_hash_table_unref);
	g_clear_pointer(&VDLIST(vd)->buttons, g_hash_table_unref);
	file_data_list_free(VDLIST(vd)->list);
}

FileData *vdlist_fd_at_point(ViewDir *vd, gdouble x, gdouble y)
{
	GtkWidget *picked = gtk_widget_pick(vd->view, x, y, GTK_PICK_NON_TARGETABLE);
	while (picked && picked != vd->view)
		{
		auto *fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(picked), VDLIST_FD_DATA));
		if (fd) return fd;
		picked = gtk_widget_get_parent(picked);
		}
	return nullptr;
}

void vdlist_color_set(ViewDir *vd, FileData *fd, gboolean set)
{
	auto *button = static_cast<GtkWidget *>(g_hash_table_lookup(VDLIST(vd)->buttons, fd));
	if (!button) return;

	if (set)
		{
		if (VDLIST(vd)->selected_fd && VDLIST(vd)->selected_fd != fd)
			{
			auto *old_button = static_cast<GtkWidget *>(g_hash_table_lookup(VDLIST(vd)->buttons, VDLIST(vd)->selected_fd));
			if (old_button) gtk_widget_remove_css_class(old_button, "vdlist-selected");
			}

		gtk_widget_add_css_class(button, "vdlist-selected");
		VDLIST(vd)->selected_fd = fd;
		}
	else
		{
		gtk_widget_remove_css_class(button, "vdlist-selected");
		if (VDLIST(vd)->selected_fd == fd) VDLIST(vd)->selected_fd = nullptr;
		}
}

struct DirectoryRenameData
{
	ViewDir *vd;
	gchar *path;
};

static gboolean vdlist_focus_after_layout(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	auto *button = static_cast<GtkWidget *>(g_hash_table_lookup(VDLIST(vd)->buttons, VDLIST(vd)->selected_fd));
	if (button && gtk_widget_get_height(button) > 0) gtk_widget_grab_focus(button);
	return vdlist_scroll_after_layout(widget, clock, data);
}

void vdlist_focus_by_path(ViewDir *vd, const gchar *path)
{
	FileData *fd = vdlist_row_by_path(vd, path, nullptr);
	if (!fd) return;

	vdlist_scroll_to_fd(vd, fd, 0.5);
	if (VDLIST(vd)->scroll_id) gtk_widget_remove_tick_callback(vd->view, VDLIST(vd)->scroll_id);
	VDLIST(vd)->scroll_id = gtk_widget_add_tick_callback(vd->view, vdlist_focus_after_layout, vd, nullptr);
}

static void vdlist_rename_activate(GtkEntry *entry, gpointer data)
{
	auto *rename = static_cast<DirectoryRenameData *>(data);
	auto *vd = rename->vd;
	g_autofree gchar *base = remove_level_from_path(rename->path);
	g_autofree gchar *new_path = g_build_filename(base, gtk_editable_get_text(GTK_EDITABLE(entry)), nullptr);
	auto fd = FileData::new_dir(rename->path);
	GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(entry), GTK_TYPE_POPOVER);
	gtk_popover_popdown(GTK_POPOVER(popover));
	if (g_strcmp0(new_path, fd->path) == 0) return;

	file_util_rename_dir(fd, new_path, vd->view, [vd, old_path = std::string(fd->path)](gboolean success, const gchar *path)
	{
		if (success) vd_refresh(vd);
		vdlist_focus_by_path(vd, success ? path : old_path.c_str());
	});
}

void vdlist_rename_by_data(ViewDir *vd, FileData *fd)
{
	auto *label = static_cast<GtkWidget *>(g_hash_table_lookup(VDLIST(vd)->labels, fd));
	if (!label || vd_is_collection(fd)) return;

	GtkWidget *popover = gtk_popover_new();
	GtkWidget *entry = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(entry), fd->name);
	gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
	g_autoptr(PangoLayout) text = gtk_widget_create_pango_layout(entry, fd->name);
	gint width;
	pango_layout_get_pixel_size(text, &width, nullptr);
	GtkRoot *root = gtk_widget_get_root(vd->widget);
	const gint available = root ? gtk_widget_get_width(GTK_WIDGET(root)) : 800;
	gtk_widget_set_size_request(entry, std::min(width + 40, std::max(200, available - 40)), -1);

	gtk_widget_set_parent(popover, vd->widget);
	gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
	gtk_popover_set_position(GTK_POPOVER(popover), GTK_POS_BOTTOM);
	gtk_widget_set_halign(popover, GTK_ALIGN_START);
	graphene_rect_t bounds;
	if (gtk_widget_compute_bounds(label, vd->widget, &bounds))
		{
		GdkRectangle rect{static_cast<int>(bounds.origin.x), static_cast<int>(bounds.origin.y),
		                  static_cast<int>(bounds.size.width), static_cast<int>(bounds.size.height)};
		gtk_popover_set_pointing_to(GTK_POPOVER(popover), &rect);
		}
	gtk_popover_set_child(GTK_POPOVER(popover), entry);
	auto *rename = new DirectoryRenameData{vd, g_strdup(fd->path)};
	g_object_set_data_full(G_OBJECT(popover), "directory-rename", rename, [](gpointer data)
	{
		auto *rename = static_cast<DirectoryRenameData *>(data);
		g_free(rename->path);
		delete rename;
	});
	g_signal_connect(entry, "activate", G_CALLBACK(vdlist_rename_activate), rename);
	g_signal_connect(popover, "closed", G_CALLBACK(+[](GtkPopover *popover, gpointer data)
	{
		auto *rename = static_cast<DirectoryRenameData *>(data);
		vdlist_focus_by_path(rename->vd, rename->path);
		gtk_widget_unparent(GTK_WIDGET(popover));
	}), rename);
	popover_popup(popover);
	gtk_widget_grab_focus(entry);
}

ViewDir *vdlist_new(ViewDir *vd)
{
	vd->info = g_new0(ViewDirInfoList, 1);

	vd->type = DIRVIEW_LIST;
	VDLIST(vd)->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	VDLIST(vd)->labels = g_hash_table_new(g_direct_hash, g_direct_equal);
	VDLIST(vd)->buttons = g_hash_table_new(g_direct_hash, g_direct_equal);
	vd->view = VDLIST(vd)->box;
	gtk_widget_add_css_class(vd->view, "view-dir-list");

	return vd;
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
