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

#include "layout.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#ifdef GDK_WINDOWING_X11
#  include <gdk/x11/gdkx.h>
#endif
#include <glib-object.h>
#include <pango/pango.h>

#if HAVE_LUA
#include "glua.h"
#endif

#include "actions.h"
#include "archives.h"
#include "bar-sort.h"
#include "bar.h"
#include "collect-dlg.h"
#include "collect-io.h"
#include "collect.h"
#include "filedata.h"
#include "histogram.h"
#include "history-list.h"
#include "image-overlay.h"
#include "image.h"
#include "intl.h"
#include "layout-config.h"
#include "layout-image.h"
#include "layout-util.h"
#include "main-defines.h"
#include "main.h"
#include "memory-guard.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "pixbuf-renderer.h"
#include "pixbuf-util.h"
#include "preferences.h"
#include "rcfile.h"
#include "shortcuts.h"
#include "ui-bookmark.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-tabcomp.h"
#include "ui-utildlg.h"
#include "view-dir.h"
#include "view-file.h"
#include "window-position.h"
#include "window.h"

namespace
{

constexpr gint MAINWINDOW_DEF_WIDTH = 700;
constexpr gint MAINWINDOW_DEF_HEIGHT = 500;

constexpr gint MAIN_WINDOW_DIV_HPOS = MAINWINDOW_DEF_WIDTH / 2;
constexpr gint MAIN_WINDOW_DIV_VPOS = MAINWINDOW_DEF_HEIGHT / 2;

constexpr gint TOOLWINDOW_DEF_WIDTH = 260;
constexpr gint TOOLWINDOW_DEF_HEIGHT = 450;

constexpr gint PROGRESS_WIDTH = 150;

constexpr gint ZOOM_LABEL_WIDTH = 120;

constexpr gint CONFIG_WINDOW_DEF_WIDTH = 600;
constexpr gint CONFIG_WINDOW_DEF_HEIGHT = 400;

struct LayoutConfig
{
	LayoutWindow *lw;

	GtkWidget *configwindow;
	GtkWidget *home_path_entry;
	GtkWidget *layout_widget;

	LayoutOptions options;
};

#define LAYOUT_ID_CURRENT "_current_"

std::vector<LayoutWindow *> layout_window_list;
LayoutWindow *current_lw = nullptr;

inline gboolean is_current_layout_id(const gchar *id)
{
	return strcmp(id, LAYOUT_ID_CURRENT) == 0;
}

LayoutWindow *layout_window_find_by_options_id(const gchar *id)
{
	auto it = std::find_if(layout_window_list.begin(), layout_window_list.end(),
	                       [id](LayoutWindow *lw){ return g_strcmp0(lw->options.id, id) == 0; });
	if (it == layout_window_list.end()) return nullptr;

	return *it;
}

void layout_load_attributes(LayoutOptions &lop, const gchar **attribute_names, const gchar **attribute_values)
{
	g_autofree gchar *id = nullptr;

	while (*attribute_names)
		{
		const gchar *option = *attribute_names++;
		const gchar *value = *attribute_values++;

		/* layout options */
		if (READ_CHAR_FULL("id", id)) continue;

		if (READ_INT(lop, style)) continue;
		if (READ_CHAR(lop, order)) continue;

		if (READ_UINT_ENUM(lop, dir_view_type)) continue;
		if (READ_UINT_ENUM(lop, file_view_type)) continue;
		if (READ_UINT_ENUM(lop, file_view_list_sort.method)) continue;
		if (READ_BOOL(lop, file_view_list_sort.ascending)) continue;
		if (READ_BOOL(lop, file_view_list_sort.case_sensitive)) continue;
		if (READ_UINT_ENUM(lop, dir_view_list_sort.method)) continue;
		if (READ_BOOL(lop, dir_view_list_sort.ascending)) continue;
		if (READ_BOOL(lop, dir_view_list_sort.case_sensitive)) continue;
		if (READ_BOOL(lop, show_marks)) continue;
		if (READ_BOOL(lop, show_file_filter)) continue;
		if (READ_BOOL(lop, show_thumbnails)) continue;
		if (READ_BOOL(lop, show_directory_date)) continue;
		if (READ_INT_CLAMP(lop, shortcuts_icon_size, 16, 256)) continue;
		if (READ_BOOL(lop, shortcuts_grid)) continue;
		if (READ_CHAR(lop, home_path)) continue;
		if (READ_UINT_ENUM_CLAMP(lop, startup_path, 0, STARTUP_PATH_HOME)) continue;

		/* window positions */

		if (READ_INT_FULL("main_window.x", lop.main_window.rect.x)) continue;
		if (READ_INT_FULL("main_window.y", lop.main_window.rect.y)) continue;
		if (READ_INT_FULL("main_window.w", lop.main_window.rect.width)) continue;
		if (READ_INT_FULL("main_window.h", lop.main_window.rect.height)) continue;
		if (READ_BOOL(lop, main_window.maximized)) continue;
		if (READ_BOOL(lop, main_window.fullscreen)) continue;
		if (g_strcmp0(option, "main_window.preferred_monitor") == 0)
			{
			window_placements_set_preferred(lop.main_window.placements, value);
			continue;
			}
		if (g_strcmp0(option, "main_window.placements") == 0)
			{
			window_placements_from_string(lop.main_window.placements, value);
			continue;
			}
		if (READ_INT(lop, main_window.hdivider_pos)) continue;
		if (READ_INT(lop, main_window.vdivider_pos)) continue;
		if (READ_INT_CLAMP(lop, sort_manager_width, 100, 4096)) continue;

		if (READ_INT_CLAMP(lop, folder_window.vdivider_pos, 1, 1000)) continue;
		if (READ_INT_CLAMP(lop, file_view_list.vdivider_pos, 1, 1000)) continue;

		if (READ_INT_FULL("float_window.x", lop.float_window.rect.x)) continue;
		if (READ_INT_FULL("float_window.y", lop.float_window.rect.y)) continue;
		if (READ_INT_FULL("float_window.w", lop.float_window.rect.width)) continue;
		if (READ_INT_FULL("float_window.h", lop.float_window.rect.height)) continue;
		if (READ_INT(lop, float_window.vdivider_pos)) continue;

		if (READ_BOOL(lop, tools_float)) continue;
		if (READ_BOOL(lop, tools_hidden)) continue;
		if (READ_BOOL(lop, show_info_pixel)) continue;
		if (READ_BOOL(lop, ignore_alpha)) continue;

		if (READ_BOOL(lop, bars_state.info)) continue;
		if (READ_BOOL(lop, bars_state.sort)) continue;
		if (READ_BOOL(lop, bars_state.tools_float)) continue;
		if (READ_BOOL(lop, bars_state.tools_hidden)) continue;
		if (READ_BOOL(lop, bars_state.hidden)) continue;

		if (READ_UINT(lop, image_overlay.state)) continue;
		if (READ_INT(lop, image_overlay.histogram_channel)) continue;
		if (READ_INT(lop, image_overlay.histogram_mode)) continue;

		if (READ_INT(lop, log_window.x)) continue;
		if (READ_INT(lop, log_window.y)) continue;
		if (READ_INT(lop, log_window.width)) continue;
		if (READ_INT(lop, log_window.height)) continue;

		if (READ_INT_FULL("preferences_window.x", lop.preferences_window.rect.x)) continue;
		if (READ_INT_FULL("preferences_window.y", lop.preferences_window.rect.y)) continue;
		if (READ_INT_FULL("preferences_window.w", lop.preferences_window.rect.width)) continue;
		if (READ_INT_FULL("preferences_window.h", lop.preferences_window.rect.height)) continue;
		if (READ_INT(lop, preferences_window.page_number)) continue;

		if (READ_INT(lop, search_window.x)) continue;
		if (READ_INT(lop, search_window.y)) continue;
		if (READ_INT_FULL("search_window.w", lop.search_window.width)) continue;
		if (READ_INT_FULL("search_window.h", lop.search_window.height)) continue;

		if (READ_INT_FULL("dupe_window.x", lop.dupe_window.rect.x)) continue;
		if (READ_INT_FULL("dupe_window.y", lop.dupe_window.rect.y)) continue;
		if (READ_INT_FULL("dupe_window.w", lop.dupe_window.rect.width)) continue;
		if (READ_INT_FULL("dupe_window.h", lop.dupe_window.rect.height)) continue;
		if (READ_INT(lop, dupe_window.vdivider_pos)) continue;

		if (READ_INT(lop, advanced_exif_window.x)) continue;
		if (READ_INT(lop, advanced_exif_window.y)) continue;
		if (READ_INT_FULL("advanced_exif_window.w", lop.advanced_exif_window.width)) continue;
		if (READ_INT_FULL("advanced_exif_window.h", lop.advanced_exif_window.height)) continue;

		if (READ_BOOL(lop, animate)) continue;
		if (READ_INT(lop, workspace)) continue;

		config_file_error((std::string("Unknown attribute: ") + option + " = " + value).c_str()); // NOTRANSLATE: Diagnostic message.
		}

	if (id && !is_current_layout_id(id))
		{
		std::swap(lop.id, id);
		}
}

LayoutOptions init_layout_options(const gchar **attribute_names, const gchar **attribute_values)
{
	LayoutOptions lop{};

	lop.dir_view_list_sort = { SORT_NAME, TRUE, TRUE };
	lop.dir_view_type = DIRVIEW_LIST;
	lop.file_view_list_sort = { SORT_NAME, TRUE, TRUE };
	lop.file_view_type = FILEVIEW_LIST;
	lop.float_window.rect = {0, 0, 260, 450};
	lop.float_window.vdivider_pos = 200;
	lop.home_path = nullptr;
	lop.id = g_strdup("null");
	lop.main_window.maximized = FALSE;
	lop.main_window.fullscreen = FALSE;
	lop.main_window.placements = {};
	lop.main_window.rect = {0, 0, 1200, 800};
	if (auto *display = gdk_display_get_default())
		{
		auto *monitors = gdk_display_get_monitors(display);
		g_autoptr(GdkMonitor) monitor = GDK_MONITOR(g_list_model_get_item(monitors, 0));
		if (monitor)
			{
			GdkRectangle geometry;
			gdk_monitor_get_geometry(monitor, &geometry);
			lop.main_window.rect.width = std::min(1200, geometry.width * 9 / 10);
			lop.main_window.rect.height = std::min(800, geometry.height * 9 / 10);
			}
		}
	lop.main_window.hdivider_pos = std::min(480, lop.main_window.rect.width / 2);
	lop.main_window.vdivider_pos = lop.main_window.rect.height * 2 / 5;
	lop.sort_manager_width = 280;
	lop.search_window = {100, 100, 700, 650};
	lop.dupe_window.rect = {100, 100, 800, 400};
	lop.advanced_exif_window = {0, 0, 900, 600};
	lop.folder_window.vdivider_pos = 100;
	lop.file_view_list.vdivider_pos = 320;
	lop.order = g_strdup("123");
	lop.show_directory_date = FALSE;
	lop.shortcuts_icon_size = 16;
	lop.shortcuts_grid = TRUE;
	lop.show_marks = FALSE;
	lop.show_file_filter = FALSE;
	lop.show_thumbnails = FALSE;
	lop.style = 0;
	lop.show_info_pixel = FALSE;
	lop.selectable_toolbars_hidden = FALSE;
	lop.tools_float = FALSE;
	lop.tools_hidden = FALSE;
	lop.image_overlay.histogram_channel = HCHAN_RGB;
	lop.image_overlay.histogram_mode = HMODE_LOG;
	lop.image_overlay.state = OSD_SHOW_NOTHING;
	lop.animate = TRUE;
	lop.bars_state.hidden = FALSE;
	lop.log_window = {0, 0, 520, 400};
	lop.preferences_window.rect = {0, 0, 700, 600};
	lop.split_pane_sync = FALSE;
	lop.workspace = -1;

	if (attribute_names) layout_load_attributes(lop, attribute_names, attribute_values);

	return lop;
}

void free_layout_options_content(LayoutOptions &dest)
{
	g_free(dest.id);
	g_free(dest.order);
	g_free(dest.home_path);
}

void copy_layout_options(LayoutOptions &dest, const LayoutOptions &src)
{
	free_layout_options_content(dest);

	dest = src;
	dest.id = g_strdup(src.id);
	dest.order = g_strdup(src.order);
	dest.home_path = g_strdup(src.home_path);
}

void layout_options_set_unique_id(LayoutOptions &options)
{
	if (options.id && options.id[0]) return; /* id is already set */

	g_free(options.id);
	options.id = layout_get_unique_id();
}

void layout_apply_options(LayoutWindow *lw, const LayoutOptions &lop)
{
	if (!layout_valid(&lw)) return;

	/** @FIXME add other options too */

	gboolean refresh_style = (lop.style != lw->options.style || strcmp(lop.order, lw->options.order) != 0);
	gboolean refresh_lists = (lop.show_directory_date != lw->options.show_directory_date);

	copy_layout_options(lw->options, lop);

	if (refresh_style) layout_style_set(lw, lw->options.style, lw->options.order);
	if (refresh_lists) layout_refresh(lw);
}

} // namespace

static void layout_list_scroll_to_subpart(LayoutWindow *lw, const gchar *needle);


/*
 *-----------------------------------------------------------------------------
 * misc
 *-----------------------------------------------------------------------------
 */

LayoutWindow *get_current_layout()
{
	if (current_lw) return current_lw;

	if (!layout_window_list.empty()) return layout_window_list.front();

	return nullptr;
}

gboolean layout_valid(LayoutWindow **lw)
{
	if (*lw == nullptr)
		{
		*lw = get_current_layout();
		return *lw != nullptr;
		}

	return std::find(layout_window_list.cbegin(), layout_window_list.cend(), *lw) != layout_window_list.cend();
}

LayoutWindow *layout_find_by_image(ImageWindow *imd)
{
	auto it = std::find_if(layout_window_list.begin(), layout_window_list.end(),
	                       [imd](LayoutWindow *lw){ return lw->image == imd; });
	if (it == layout_window_list.end()) return nullptr;

	return *it;
}

LayoutWindow *layout_find_by_image_fd(ImageWindow *imd)
{
	auto it = std::find_if(layout_window_list.begin(), layout_window_list.end(),
	                       [imd](LayoutWindow *lw){ return lw->image->image_fd == imd->image_fd; });
	if (it == layout_window_list.end()) return nullptr;

	return *it;
}

LayoutWindow *layout_find_by_layout_id(const gchar *id)
{
	if (!id || !id[0]) return nullptr;

	if (is_current_layout_id(id))
		{
		return get_current_layout();
		}

	return layout_window_find_by_options_id(id);
}

gchar *layout_get_unique_id()
{
	char id[10];
	gint i;

	i = 1;
	while (TRUE)
		{
		g_snprintf(id, sizeof(id), "lw%d", i);
		if (!layout_find_by_layout_id(id))
			{
			return g_strdup(id);
			}
		i++;
		}
}

static void layout_set_current_cb(GtkEventControllerFocus *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	current_lw = lw;
}

static void layout_box_folders_changed_cb(GtkWidget *widget, gpointer)
{
	/** @FIXME this is probably not the correct way to implement this */
	for (LayoutWindow *lw : layout_window_list)
		{
		lw->options.folder_window.vdivider_pos = gtk_paned_get_position(GTK_PANED(widget));
		}
}

gchar *layout_get_window_list()
{
	GString *ret = g_string_new(nullptr);

	for (const LayoutWindow *lw : layout_window_list)
		{
		if (ret->len > 0)
			g_string_append_c(ret, '\n');

		g_string_append(ret, lw->options.id);
		}

	return g_string_free(ret, FALSE);
}

/*
 *-----------------------------------------------------------------------------
 * menu, toolbar, and dir view
 *-----------------------------------------------------------------------------
 */

/** Highlight the shortcuts of the open collection, or else of the open folder. */
static void layout_sync_shortcuts(LayoutWindow *lw)
{
	if (!lw->shortcuts) return;

	const gchar *path = nullptr;
	if (lw->vf && lw->vf->collection) path = lw->vf->collection->path;
	else if (lw->dir_fd) path = lw->dir_fd->path;
	bookmark_list_set_selected_path(lw->shortcuts, path);
}

static void layout_path_entry_history_cb(LayoutWindow *lw, const gchar *path)
{
	if ((lw->vf && lw->vf->collection) || !lw->dir_fd || strcmp(path, lw->dir_fd->path) != 0)
		{
		layout_set_path(lw, path);
		}
}

static void layout_path_entry_tab_cb(LayoutWindow *lw, const gchar *path)
{
	g_autofree gchar *buf = g_strdup(path);
	parse_out_relatives(buf);

	if (isdir(buf))
		{
		if ((!lw->dir_fd || strcmp(lw->dir_fd->path, buf) != 0) && layout_set_path(lw, buf))
			{
			gtk_widget_grab_focus(lw->path_entry);

			const gchar *entry_text = gtk_editable_get_text(GTK_EDITABLE(lw->path_entry));
			if (!g_str_has_suffix(entry_text, G_DIR_SEPARATOR_S))
				{
				/* Keep directory results ready for completion of the next component. */
				gint pos = -1;
				gtk_editable_insert_text(GTK_EDITABLE(lw->path_entry), G_DIR_SEPARATOR_S, -1, &pos);
				}
			gtk_editable_set_position(GTK_EDITABLE(lw->path_entry), -1);
			}
		}
	else if (lw->dir_fd)
		{
		g_autofree gchar *base = remove_level_from_path(buf);

		if (strcmp(lw->dir_fd->path, base) == 0)
			{
			layout_list_scroll_to_subpart(lw, filename_from_path(buf));
			}
		}
}

static void layout_path_entry_cb(LayoutWindow *lw, const gchar *path)
{
	if (download_web_file(path, FALSE, lw)) return;

	g_autofree gchar *buf = g_strdup(path);
	parse_out_relatives(buf);
	if (lw->vf && lw->vf->collection &&
	    g_strcmp0(buf, lw->vf->collection->path ? lw->vf->collection->path : lw->vf->collection->name) == 0) return;

	layout_set_path(lw, buf);
}

static gboolean layout_open_collection(LayoutWindow *lw, FileData *fd)
{
	g_autoptr(CollectionData) cd = collection_find(fd->path);
	if (cd)
		collection_ref(cd);
	else
		{
		cd = collection_new(fd->path);
		if (!collection_load(cd, fd->path, COLLECTION_LOAD_NONE))
			{
			warning_dialog(_("Unable to open collection"), fd->path, GQ_ICON_DIALOG_ERROR, lw->window);
			return FALSE;
			}
		}

	return layout_set_collection(lw, cd);
}

static void layout_vd_select_cb(ViewDir *, FileData *fd, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	if (vd_is_collection(fd))
		{
		layout_open_collection(lw, fd);
		return;
		}
	layout_set_fd(lw, fd);
}

static void layout_path_entry_tab_append_cb(LayoutWindow *lw, gint n)
{
	if (!lw || !lw->back_button) return;
	if (!layout_valid(&lw)) return;

	/* Enable back button if it makes sense */
	gtk_widget_set_sensitive(lw->back_button, (n > 1));
}

static gboolean path_entry_tooltip_cb(GtkWidget *widget, gpointer)
{
	GtkWidget *entry = gtk_widget_get_first_child(widget);
	if (GTK_IS_ENTRY(entry))
		{
		gtk_widget_set_tooltip_text(widget, gtk_editable_get_text(GTK_EDITABLE(entry)));
		}

	return FALSE;
}

static gboolean layout_hamburger_menu_restore_focus_cb(gpointer data)
{
	auto focus = static_cast<GtkWidget *>(data);

	GtkRoot *root = gtk_widget_get_root(focus);
	if (GTK_IS_WINDOW(root))
		{
		gtk_window_set_focus(GTK_WINDOW(root), nullptr);
		gtk_widget_grab_focus(focus);
		}

	return G_SOURCE_REMOVE;
}

static void layout_hamburger_menu_closed_cb(GtkPopover *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	GtkWidget *previous_focus = lw->hamburger_menu_previous_focus;

	if (!previous_focus) return;

	g_object_remove_weak_pointer(G_OBJECT(previous_focus),
	                             reinterpret_cast<gpointer *>(&lw->hamburger_menu_previous_focus));
	lw->hamburger_menu_previous_focus = nullptr;

	g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, layout_hamburger_menu_restore_focus_cb,
	                g_object_ref(previous_focus), g_object_unref);
}

bool layout_hamburger_menu_toggle(LayoutWindow *lw)
{
	if (!options->hamburger_menu || !lw->hamburger_menu_button ||
	    !gtk_widget_get_mapped(lw->hamburger_menu_button)) return false;

	GtkPopover *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(lw->hamburger_menu_button));
	if (gtk_widget_get_visible(GTK_WIDGET(popover)))
		{
		gtk_popover_popdown(GTK_POPOVER(popover));
		return true;
		}

	GtkWidget *focus = gtk_root_get_focus(gtk_widget_get_root(lw->hamburger_menu_button));
	if (focus)
		{
		lw->hamburger_menu_previous_focus = focus;
		g_object_add_weak_pointer(G_OBJECT(focus),
		                          reinterpret_cast<gpointer *>(&lw->hamburger_menu_previous_focus));
		}

	gtk_menu_button_popup(GTK_MENU_BUTTON(lw->hamburger_menu_button));
	return true;
}

static gboolean layout_hamburger_menu_key_press_cb(GtkEventControllerKey *controller, guint keyval, guint,
	                                                GdkModifierType state, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	auto *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	if (!lw->hamburger_menu_button || gtk_widget_get_root(lw->hamburger_menu_button) != GTK_ROOT(widget) ||
	    !action_matches_shortcut("win.main-win-hamburger-menu", keyval, state) ||
	    focused_context_shortcut_matches(widget, keyval, state)) return FALSE;
	return layout_hamburger_menu_toggle(lw);
}

static void layout_hamburger_menu_set_window(LayoutWindow *lw, GtkWidget *window)
{
	auto *header = gtk_window_get_titlebar(GTK_WINDOW(window));
	if (!GTK_IS_HEADER_BAR(header))
		{
		header = gtk_header_bar_new();
		gtk_header_bar_set_show_title_buttons(GTK_HEADER_BAR(header), TRUE);
		gtk_window_set_titlebar(GTK_WINDOW(window), header);
		}

	auto *button = lw->hamburger_menu_button;
	auto *old_header = gtk_widget_get_ancestor(button, GTK_TYPE_HEADER_BAR);
	if (old_header != header)
		{
		g_object_ref_sink(button);
		if (old_header) gtk_header_bar_remove(GTK_HEADER_BAR(old_header), button);
		gtk_header_bar_pack_end(GTK_HEADER_BAR(header), button);
		g_object_unref(button);
		}

	if (!g_object_get_data(G_OBJECT(window), "hamburger-menu-key-controller"))
		{
		auto *controller = gtk_event_controller_key_new();
		gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
		g_signal_connect(controller, "key-pressed", G_CALLBACK(layout_hamburger_menu_key_press_cb), lw);
		gtk_widget_add_controller(window, controller);
		g_object_set_data(G_OBJECT(window), "hamburger-menu-key-controller", controller);
		}
}

static GtkWidget *layout_controls_scrolled_new(GtkWidget *controls)
{
	auto *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
	gtk_widget_set_hexpand(scrolled, TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), controls);
	auto *viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scrolled));
	if (GTK_IS_VIEWPORT(viewport)) gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(viewport), TRUE);
	return scrolled;
}

static GtkWidget *layout_menu_bar_scrolled(LayoutWindow *lw)
{
	if (!lw->menu_bar_scrolled)
		{
		auto *menu_bar = layout_actions_menu_bar(lw);
		lw->menu_bar_scrolled = layout_controls_scrolled_new(menu_bar);
		g_object_ref_sink(lw->menu_bar_scrolled);
		g_object_bind_property(menu_bar, "visible", lw->menu_bar_scrolled, "visible", G_BINDING_SYNC_CREATE);
		}
	return lw->menu_bar_scrolled;
}

static GtkWidget *layout_tool_setup(LayoutWindow *lw)
{
	GtkWidget *box;
	GtkWidget *menu_tool_bar;
	GtkWidget *scd;

	box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	GtkBuilder *builder = gtk_builder_new_from_resource(GQ_RESOURCE_PATH_UI "/menu-main.ui");
	lw->builder = builder;
	GMenuModel *menu_bar_model =    G_MENU_MODEL(gtk_builder_get_object(builder, "menubar"));
	lw->menu_model = menu_bar_model;
#if HAVE_LUA
	lua_actions_setup(lw, G_MENU(gtk_builder_get_object(builder, "plugins-submenu")));
#endif

	color_profiles_menu_populate(lw, "win.main-win-color-profile");

	menu_tool_bar = layout_actions_menu_tool_bar(lw);
	DEBUG_NAME(menu_tool_bar);

	if (!lw->scrolled_window)
		{
		lw->scrolled_window = gtk_scrolled_window_new();
		g_object_ref(lw->scrolled_window);
		gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(lw->scrolled_window), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
		}

	if (gtk_widget_get_parent(menu_tool_bar) != lw->scrolled_window)
		{
		widget_remove_from_parent(menu_tool_bar);
		gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(lw->scrolled_window), menu_tool_bar);
		}

	if (!options->expand_menu_toolbar)
		{
		if (!options->hamburger_menu)
			{
			GtkWidget *menu_bar = layout_menu_bar_scrolled(lw);

			widget_remove_from_parent(menu_bar);
			gtk_box_append(GTK_BOX(box), menu_bar);
			}

		widget_remove_from_parent(lw->scrolled_window);
		gtk_box_append(GTK_BOX(box), lw->scrolled_window);
		}
	else
		{
		widget_remove_from_parent(lw->scrolled_window);
		gtk_box_prepend(GTK_BOX(lw->main_box), lw->scrolled_window);
		}

	if (auto *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-hamburger-menu"))
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), options->hamburger_menu);

	if (options->hamburger_menu)
		{
		if (!lw->hamburger_menu_button)
			{
			lw->hamburger_menu_button = gtk_menu_button_new();
			gtk_menu_button_set_child(GTK_MENU_BUTTON(lw->hamburger_menu_button), ui_image_new_from_icon_name(GQ_ICON_MENU));
			}
		GtkWidget *menu_button = lw->hamburger_menu_button;
		layout_hamburger_menu_set_window(lw, lw->window);

		gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_button), lw->menu_model);
		GtkPopover *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(menu_button));
		gtk_popover_menu_set_flags(GTK_POPOVER_MENU(popover), GTK_POPOVER_MENU_SLIDING);
		menu_icon_rows_refresh(GTK_WIDGET(popover), lw->menu_model);
		g_signal_connect(popover, "closed", G_CALLBACK(layout_hamburger_menu_closed_cb), lw);
		}
	else if (options->expand_menu_toolbar)
		{
		GtkWidget *menu_bar = layout_menu_bar_scrolled(lw);

		widget_remove_from_parent(menu_bar);
		gtk_box_prepend(GTK_BOX(lw->main_box), menu_bar);
	}

	lw->path_entry = tab_completion_new_with_history(nullptr, nullptr, "path_list", -1);
	tab_completion_set_directory_only(lw->path_entry, TRUE);
	/* Let the entry scroll its text before the whole control row needs scrolling. */
	gtk_editable_set_width_chars(GTK_EDITABLE(lw->path_entry), 1);
	GtkWidget *tabcomp = tab_completion_get_box(lw->path_entry);
	DEBUG_NAME(tabcomp);
	tab_completion_set_enter_func(lw->path_entry, [lw](const char * text)
		{
		layout_path_entry_cb(lw, text);
		});
	tab_completion_set_tab_func(lw->path_entry, [lw](const char * text)
		{
		layout_path_entry_tab_cb(lw, text);
		});
	tab_completion_set_tab_append_func(lw->path_entry, [lw](const char *, int n)
		{
		layout_path_entry_tab_append_cb(lw, n);
		});
	tab_completion_set_history_func(lw->path_entry, [lw](const char *path)
		{
		layout_path_entry_history_cb(lw, path);
		});

	gtk_box_append(GTK_BOX(box), layout_controls_scrolled_new(tabcomp));

	gtk_widget_set_has_tooltip(tabcomp, TRUE);
	g_signal_connect(G_OBJECT(tabcomp), "query_tooltip", G_CALLBACK(path_entry_tooltip_cb), lw);

	GtkWidget *box_folders = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	DEBUG_NAME(box_folders);
	gtk_widget_set_hexpand(box_folders, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(box_folders, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(box), box_folders);

	lw->vd = vd_new(lw);

	vd_set_select_func(lw->vd, layout_vd_select_cb, lw);

	lw->dir_view = lw->vd->widget;
	DEBUG_NAME(lw->dir_view);

	gtk_paned_set_end_child(GTK_PANED(box_folders), lw->dir_view);

	scd = shortcuts_new(lw);
	DEBUG_NAME(scd);

	gtk_paned_set_start_child(GTK_PANED(box_folders), scd);
	layout_sync_shortcuts(lw);

	g_set_weak_pointer(&lw->folder_pane, box_folders);

	gtk_paned_set_position(GTK_PANED(box_folders), lw->options.folder_window.vdivider_pos);


	g_signal_connect(G_OBJECT(box_folders), "notify::position", G_CALLBACK(layout_box_folders_changed_cb), lw);


	return box;
}

/*
 *-----------------------------------------------------------------------------
 * sort button (and menu)
 *-----------------------------------------------------------------------------
 */

static void layout_sort_method_change_state_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	if (!lw) return;

	auto sort = lw->options.file_view_list_sort;
	sort.method = static_cast<SortType>(g_variant_get_int32(state));

	if (sort_type_requires_metadata(sort.method))
		{
		vf_read_metadata_in_idle(lw->vf);
		}
	g_simple_action_set_state(action, state);
	layout_sort_set_files(lw, sort);
}

static void layout_sort_ascending_change_state_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	if (!lw) return;

	auto sort = lw->options.file_view_list_sort;
	sort.ascending = g_variant_get_boolean(state);

	g_simple_action_set_state(action, state);
	layout_sort_set_files(lw, sort);
}

static void layout_sort_case_change_state_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	if (!lw) return;

	auto sort = lw->options.file_view_list_sort;
	sort.case_sensitive = g_variant_get_boolean(state);

	g_simple_action_set_state(action, state);
	layout_sort_set_files(lw, sort);
}

static void layout_sort_popover_append_method_item(GMenu *menu, SortType sort_type)
{
	g_autoptr(GMenuItem) item = g_menu_item_new(sort_type_get_text(sort_type), "sort.method");
	g_menu_item_set_attribute(item, G_MENU_ATTRIBUTE_TARGET, "i", sort_type);
	g_menu_append_item(menu, item);
}

static GtkWidget *layout_sort_popover_new(LayoutWindow *lw)
{
	g_autoptr(GSimpleActionGroup) action_group = g_simple_action_group_new();
	g_autoptr(GSimpleAction) method_action = g_simple_action_new_stateful("method", G_VARIANT_TYPE_INT32, g_variant_new_int32(lw->options.file_view_list_sort.method));
	g_autoptr(GSimpleAction) ascending_action = g_simple_action_new_stateful("ascending", nullptr, g_variant_new_boolean(lw->options.file_view_list_sort.ascending));
	g_autoptr(GSimpleAction) case_action = g_simple_action_new_stateful("case", nullptr, g_variant_new_boolean(lw->options.file_view_list_sort.case_sensitive));

	g_signal_connect(method_action, "change-state", G_CALLBACK(layout_sort_method_change_state_cb), lw);
	g_signal_connect(ascending_action, "change-state", G_CALLBACK(layout_sort_ascending_change_state_cb), lw);
	g_signal_connect(case_action, "change-state", G_CALLBACK(layout_sort_case_change_state_cb), lw);
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(method_action));
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(ascending_action));
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(case_action));

	g_autoptr(GMenu) menu = g_menu_new();
	g_autoptr(GMenu) sort_section = g_menu_new();
	g_autoptr(GMenu) options_section = g_menu_new();

	for (const SortType sort_type : { SORT_NAME, SORT_NUMBER, SORT_TIME, SORT_CTIME, SORT_EXIFTIME,
	                                  SORT_EXIFTIMEDIGITIZED, SORT_MEDIA_TIME, SORT_SIZE, SORT_RATING, SORT_CLASS })
		{
		layout_sort_popover_append_method_item(sort_section, sort_type);
		}
	if (lw->vf && lw->vf->collection)
		{
		layout_sort_popover_append_method_item(sort_section, SORT_PATH);
		g_autoptr(GMenuItem) item = g_menu_item_new(_("Collection order"), nullptr);
		g_menu_item_set_action_and_target(item, "sort.method", "i", SORT_NONE);
		g_menu_append_item(sort_section, item);
		}
	g_menu_append_section(menu, nullptr, G_MENU_MODEL(sort_section));

	g_menu_append(options_section, _("Ascending"), "sort.ascending");
	g_menu_append(options_section, _("Case"), "sort.case");
	g_menu_append_section(menu, nullptr, G_MENU_MODEL(options_section));

	GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	gtk_widget_insert_action_group(popover, "sort", G_ACTION_GROUP(action_group));
	return popover;
}

namespace
{

constexpr auto INFO_BUTTON_LABEL_KEY = "gq-info-button-label";

GtkWidget *layout_info_menu_button_new(const gchar *label_text, const gchar *icon_name)
{
	GtkWidget *button = gtk_menu_button_new();
	GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget *label = gtk_label_new(label_text);
	GtkWidget *image = ui_image_new_from_icon_name(icon_name);

	gtk_box_append(GTK_BOX(content), label);
	gtk_box_append(GTK_BOX(content), image);
	gtk_menu_button_set_child(GTK_MENU_BUTTON(button), content);
	g_object_set_data(G_OBJECT(button), INFO_BUTTON_LABEL_KEY, label);

	return button;
}

void layout_info_button_set_label(GtkWidget *button, const gchar *label_text)
{
	auto *label = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(button), INFO_BUTTON_LABEL_KEY));
	if (label) gtk_label_set_text(GTK_LABEL(label), label_text);
}

} // namespace

static GtkWidget *layout_sort_button(LayoutWindow *lw, GtkWidget *box)
{
	GtkWidget *button;

	GtkWidget *frame = gtk_frame_new(nullptr);
	DEBUG_NAME(frame);
	gtk_widget_add_css_class(frame, "frame");
	gtk_box_append(GTK_BOX(box), frame);

	button = layout_info_menu_button_new(sort_type_get_text(lw->options.file_view_list_sort.method), GQ_ICON_PAN_DOWN);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), layout_sort_popover_new(lw));
	gtk_widget_add_css_class(button, "flat");

	gtk_frame_set_child(GTK_FRAME(frame), button);


	return button;
}

static void layout_zoom_mode_change_state_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	options->image.zoom_mode = static_cast<ZoomMode>(g_variant_get_int32(state));
	g_simple_action_set_state(action, state);
}

static void layout_scroll_reset_change_state_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	options->image.scroll_reset_method = static_cast<ScrollReset>(g_variant_get_int32(state));
	g_simple_action_set_state(action, state);
	image_options_sync();
}

static void layout_zoom_popover_append_item(GMenu *menu, const gchar *label, const gchar *action_name, gint target)
{
	g_autoptr(GMenuItem) item = g_menu_item_new(label, action_name);
	g_menu_item_set_attribute(item, G_MENU_ATTRIBUTE_TARGET, "i", target);
	g_menu_append_item(menu, item);
}

static GtkWidget *layout_zoom_popover_new()
{
	g_autoptr(GSimpleActionGroup) action_group = g_simple_action_group_new();
	g_autoptr(GSimpleAction) zoom_action = g_simple_action_new_stateful("mode", G_VARIANT_TYPE_INT32,
	                                                                    g_variant_new_int32(options->image.zoom_mode));
	g_autoptr(GSimpleAction) scroll_action = g_simple_action_new_stateful("scroll-reset", G_VARIANT_TYPE_INT32,
	                                                                      g_variant_new_int32(options->image.scroll_reset_method));

	g_signal_connect(zoom_action, "change-state", G_CALLBACK(layout_zoom_mode_change_state_cb), nullptr);
	g_signal_connect(scroll_action, "change-state", G_CALLBACK(layout_scroll_reset_change_state_cb), nullptr);
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(zoom_action));
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(scroll_action));

	g_autoptr(GMenu) menu = g_menu_new();
	g_autoptr(GMenu) zoom_section = g_menu_new();
	g_autoptr(GMenu) scroll_section = g_menu_new();

	layout_zoom_popover_append_item(zoom_section, _("Zoom to original size"), "zoom.mode", static_cast<gint>(ZOOM_RESET_ORIGINAL));
	layout_zoom_popover_append_item(zoom_section, _("Fit image to window"), "zoom.mode", static_cast<gint>(ZOOM_RESET_FIT_WINDOW));
	layout_zoom_popover_append_item(zoom_section, _("Leave Zoom at previous setting"), "zoom.mode", static_cast<gint>(ZOOM_RESET_NONE));
	g_menu_append_section(menu, nullptr, G_MENU_MODEL(zoom_section));

	layout_zoom_popover_append_item(scroll_section, _("Scroll to top left corner"), "zoom.scroll-reset", static_cast<gint>(ScrollReset::TOPLEFT));
	layout_zoom_popover_append_item(scroll_section, _("Scroll to image center"), "zoom.scroll-reset", static_cast<gint>(ScrollReset::CENTER));
	layout_zoom_popover_append_item(scroll_section, _("Keep the region from previous image"), "zoom.scroll-reset", static_cast<gint>(ScrollReset::NOCHANGE));
	g_menu_append_section(menu, nullptr, G_MENU_MODEL(scroll_section));

	GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	gtk_widget_insert_action_group(popover, "zoom", G_ACTION_GROUP(action_group));

	return popover;
}

static GtkWidget *layout_zoom_button(LayoutWindow *, GtkWidget *box, gint size, gboolean)
{
	GtkWidget *button;

	GtkWidget *frame = gtk_frame_new(nullptr);
	DEBUG_NAME(frame);
	if (size) gtk_widget_set_size_request(frame, size, -1);
	gtk_widget_add_css_class(frame, "frame");

	gtk_box_append(GTK_BOX(box), frame);


	button = layout_info_menu_button_new("1:1", GQ_ICON_PAN_DOWN);

	gtk_widget_add_css_class(button, "flat");
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), layout_zoom_popover_new());

	gtk_frame_set_child(GTK_FRAME(frame), button);

	return button;
}

/*
 *-----------------------------------------------------------------------------
 * status bar
 *-----------------------------------------------------------------------------
 */


void layout_status_update_progress(LayoutWindow *lw, FileViewProgressKind kind, gdouble val, const gchar *text)
{
	if (!layout_valid(&lw)) return;
	if (!lw->info_progress_bar) return;

	// Metadata progress takes priority over thumbnails in this window only.
	if (kind == FileViewProgressKind::THUMBNAILS)
		{
		if (lw->metadata_progress)
			{
			return;
			}
		}
	else
		{
		lw->metadata_progress = kind == FileViewProgressKind::METADATA ? val : 0;
		}

	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(lw->info_progress_bar), val);
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(lw->info_progress_bar),
									val ? ((text) ? text : " ") : " ");
}

void layout_status_update_info(LayoutWindow *lw, const gchar *text)
{
	g_autofree gchar *buf = nullptr;
	gint hrs;
	gint min;
	gdouble sec;

	if (!layout_valid(&lw)) return;

	if (!text)
		{
		guint n;
		gint64 n_bytes = 0;

		n = layout_list_count(lw, &n_bytes);

		if (n)
			{
			guint s;
			gint64 s_bytes = 0;
			g_autofree gchar *ss = nullptr;

			if (layout_image_slideshow_active(lw))
				{
				GString *delay;

				if (!layout_image_slideshow_paused(lw))
					{
					delay = g_string_new(_(" Slideshow ["));
					}
				else
					{
					delay = g_string_new(_(" Paused ["));
					}
				hrs = options->slideshow.delay / (36000);
				min = (options->slideshow.delay -(36000 * hrs))/600;
				sec = static_cast<gdouble>(options->slideshow.delay -(36000 * hrs)-(min * 600)) / 10;

				if (hrs > 0)
					{
					g_string_append_printf(delay, "%dh ", hrs);
					}
				if (min > 0)
					{
					g_string_append_printf(delay, "%dm ", min);
					}
				g_string_append_printf(delay, "%.1fs]", sec);

				ss = g_string_free(delay, FALSE);
				}
			else
				{
				ss = g_strdup("");
				}

			s = layout_selection_count(lw, &s_bytes);

			layout_bars_new_selection(lw, s);

			g_autofree gchar *b = text_from_size_abrev(n_bytes);

			const gint index = layout_list_get_index(lw, layout_image_get_fd(lw));
			g_autofree gchar *sb = s > 0 ? text_from_size_abrev(s_bytes) : nullptr;
			if (index >= 0)
				{
				if (s > 0)
					{
					buf = g_strdup_printf(_("%s, %d / %u files (%s, %u)%s"), b, index + 1, n, sb, s, ss);
					}
				else
					{
					buf = g_strdup_printf(_("%s, %d / %u files%s"), b, index + 1, n, ss);
					}
				}
			else if (s > 0)
				{
				buf = g_strdup_printf(_("%s, %u files (%s, %u)%s"), b, n, sb, s, ss);
				}
			else
				{
				buf = g_strdup_printf(_("%s, %u files%s"), b, n, ss);
				}

			text = buf;

			image_osd_update(lw->image);
			}
		else
			{
			text = "";
			}
		}

	if (lw->info_status) gtk_label_set_text(GTK_LABEL(lw->info_status), text);
}

void layout_status_update_image(LayoutWindow *lw)
{
	FileData *fd;
	gint page_total;
	gint page_num;

	if (!layout_valid(&lw) || !lw->image) return;
	if (!lw->info_zoom || !lw->info_details) return; /*called from layout_style_set */

	if (lw->info_preload)
		{
		const gchar *icon_name = nullptr;
		if (lw->image->image_fd)
			{
			switch (image_get_preload_state(lw->image))
				{
				case ImagePreloadState::RUNNING: icon_name = GQ_ICON_REFRESH; break;
				case ImagePreloadState::COMPLETE: icon_name = GQ_ICON_APPLY; break;
				case ImagePreloadState::CACHE_LIMIT: icon_name = GQ_ICON_PAUSE; break;
				case ImagePreloadState::INCOMPLETE: icon_name = GQ_ICON_DIALOG_WARNING; break;
				case ImagePreloadState::INACTIVE: break;
				}
			}
		g_autofree gchar *message = icon_name ? image_get_preload_status(lw->image) : nullptr;
		gtk_widget_set_visible(lw->info_preload, icon_name != nullptr);
		if (gtk_widget_get_has_tooltip(lw->info_preload) != (icon_name != nullptr))
			{
			gtk_widget_set_has_tooltip(lw->info_preload, icon_name != nullptr);
			}
		if (icon_name)
			{
			ui_image_set_from_icon_name(GTK_IMAGE(lw->info_preload), icon_name);
			gtk_accessible_update_property(GTK_ACCESSIBLE(lw->info_preload), GTK_ACCESSIBLE_PROPERTY_LABEL, message, -1);
			}
		}

	if (!lw->image->image_fd)
		{
		layout_info_button_set_label(lw->info_zoom, "");
		gtk_label_set_text(GTK_LABEL(lw->info_details), "");
		}
	else
		{
		g_autofree gchar *zoom_text = image_zoom_get_as_text(lw->image);
		layout_info_button_set_label(lw->info_zoom, zoom_text);

		g_autofree gchar *b = image_get_fd(lw->image) ? text_from_size(image_get_fd(lw->image)->size) : g_strdup("0");

		g_autofree gchar *details_text = nullptr;
		if (lw->image->unknown)
			{
			const gchar *filename = image_get_path(lw->image);
			if (filename && !access_file(filename, R_OK))
				{
				details_text = g_strdup_printf(_("(no read permission) %s bytes"), b);
				}
			else
				{
				details_text = g_strdup_printf(_("( ? x ? ) %s bytes"), b);
				}
			}
		else
			{
			gint width;
			gint height;
			fd = image_get_fd(lw->image);
			page_total = fd->page_total;
			page_num = fd->page_num + 1;
			image_get_image_size(lw->image, width, height);

			if (page_total > 1)
				{
				details_text = g_strdup_printf(_("( %d x %d ) %s bytes [%d/%d]"), width, height, b, page_num, page_total);
				}
			else
				{
				details_text = g_strdup_printf(_("( %d x %d ) %s bytes"), width, height, b);
				}
			}

		g_signal_emit_by_name (lw->image->pr, "update-pixel");

		gtk_label_set_text(GTK_LABEL(lw->info_details), details_text);
		}
	layout_util_sync_color(lw); /* update color button */
}

void layout_status_update_all(LayoutWindow *lw)
{
	layout_status_update_progress(lw, FileViewProgressKind::RESET, 0.0, nullptr);
	layout_status_update_info(lw, nullptr);
	layout_status_update_image(lw);
	layout_util_status_update_write(lw);
}

static GtkWidget *layout_status_label(const gchar *text, GtkWidget *box, gboolean start, gint size, gboolean expand)
{
	GtkWidget *label;

	GtkWidget *frame = gtk_frame_new(nullptr);
	DEBUG_NAME(frame);
	if (size) gtk_widget_set_size_request(frame, size, -1);
	gtk_widget_add_css_class(frame, "frame");
	if (start)
		{
		gtk_widget_set_hexpand(frame, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL ? expand : FALSE);
		gtk_widget_set_vexpand(frame, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_VERTICAL ? expand : FALSE);
		gtk_box_append(GTK_BOX(box), frame);
		}
	else
		{
		gtk_widget_set_hexpand(frame, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL ? expand : FALSE);
		gtk_widget_set_vexpand(frame, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_VERTICAL ? expand : FALSE);
		gtk_widget_set_halign(frame, GTK_ALIGN_START);
		gtk_box_append(GTK_BOX(box), frame);
		}

	label = gtk_label_new(text ? text : "");
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	gtk_frame_set_child(GTK_FRAME(frame), label);

	return label;
}

static void layout_status_setup(LayoutWindow *lw, GtkWidget *box, gboolean small_format)
{
	GtkWidget *hbox;
	GtkWidget *toolbar;
	GtkWidget *toolbar_frame;

	if (lw->info_box) return;

	if (small_format)
		{
		lw->info_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
		DEBUG_NAME(lw->info_box);
		}
	else
		{
		lw->info_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		DEBUG_NAME(lw->info_box);
		}
	gtk_widget_set_valign(lw->info_box, GTK_ALIGN_START);
	gtk_box_append(GTK_BOX(box), lw->info_box);

	if (small_format)
		{
		hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		DEBUG_NAME(hbox);
		gtk_box_append(GTK_BOX(lw->info_box), hbox);
		}
	else
		{
		hbox = lw->info_box;
		}
	lw->info_progress_bar = gtk_progress_bar_new();
	DEBUG_NAME(lw->info_progress_bar);
	gtk_widget_set_size_request(lw->info_progress_bar, PROGRESS_WIDTH, -1);

	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(lw->info_progress_bar), "");
	gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(lw->info_progress_bar), TRUE);

	gtk_box_append(GTK_BOX(hbox), lw->info_progress_bar);

	lw->info_sort = layout_sort_button(lw, hbox);
	gtk_widget_set_tooltip_text(lw->info_sort, _("Select sort order"));

	lw->info_status = layout_status_label(nullptr, lw->info_box, TRUE, 0, (!small_format));
	DEBUG_NAME(lw->info_status);
	gtk_widget_set_tooltip_text(lw->info_status, _("Folder contents (files selected)\nSlideshow [time interval]"));

	if (small_format)
		{
		hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		DEBUG_NAME(hbox);
		gtk_box_append(GTK_BOX(lw->info_box), hbox);
		}
	lw->info_details = layout_status_label(nullptr, hbox, TRUE, 0, TRUE);
	DEBUG_NAME(lw->info_details);
	gtk_widget_set_tooltip_text(lw->info_details, _("(Image dimensions) Image size [page n of m]"));
	lw->info_preload = gtk_image_new();
	gtk_image_set_pixel_size(GTK_IMAGE(lw->info_preload), 16);
	gtk_widget_set_can_target(lw->info_preload, TRUE);
	gtk_widget_set_margin_start(lw->info_preload, PREF_PAD_GAP);
	gtk_widget_set_margin_end(lw->info_preload, PREF_PAD_GAP);
	gtk_widget_set_visible(lw->info_preload, FALSE);
	// Fetch progress on demand; resetting tooltip text on each image can keep
	// restarting the hover timeout during continuous preloading.
	g_signal_connect(lw->info_preload, "query-tooltip", G_CALLBACK(+[](GtkWidget *, gint, gint, gboolean, GtkTooltip *tooltip, gpointer data) -> gboolean
		{
		auto *lw = static_cast<LayoutWindow *>(data);
		g_autofree gchar *message = lw->image ? image_get_preload_status(lw->image) : nullptr;
		if (!message) return FALSE;
		gtk_tooltip_set_text(tooltip, message);
		return TRUE;
		}), lw);
	gtk_box_append(GTK_BOX(hbox), lw->info_preload);
	toolbar = layout_actions_toolbar(lw, TOOLBAR_STATUS);

	toolbar_frame = gtk_frame_new(nullptr);
	DEBUG_NAME(toolbar_frame);
	gtk_widget_add_css_class(toolbar_frame, "frame");
	gtk_frame_set_child(GTK_FRAME(toolbar_frame), toolbar);
	lw->info_zoom = layout_zoom_button(lw, hbox, ZOOM_LABEL_WIDTH, TRUE);
	gtk_widget_set_tooltip_text(lw->info_zoom, _("Select zoom and scroll mode"));

	GtkWidget *status_end_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_hexpand(status_end_box, TRUE);
	gtk_widget_set_halign(status_end_box, GTK_ALIGN_END);
	gtk_box_append(GTK_BOX(hbox), status_end_box);

	if (small_format)
		{
		gtk_box_append(GTK_BOX(status_end_box), toolbar_frame);

		hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		DEBUG_NAME(hbox);
		gtk_box_append(GTK_BOX(lw->info_box), hbox);

		status_end_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		gtk_widget_set_hexpand(status_end_box, TRUE);
		gtk_widget_set_halign(status_end_box, GTK_ALIGN_END);
		gtk_box_append(GTK_BOX(hbox), status_end_box);
		}
	lw->info_pixel = layout_status_label(nullptr, status_end_box, TRUE, 0, small_format); /* expand only in small format */
	DEBUG_NAME(lw->info_pixel);
	gtk_widget_set_tooltip_text(lw->info_pixel, _("[Pixel x,y coord]: (Pixel R,G,B value)"));
	if (!lw->options.show_info_pixel) gtk_widget_set_visible(gtk_widget_get_parent(lw->info_pixel), FALSE);
	if (!small_format) gtk_box_append(GTK_BOX(status_end_box), toolbar_frame);
}

/*
 *-----------------------------------------------------------------------------
 * views
 *-----------------------------------------------------------------------------
 */

static GtkWidget *layout_tools_new(LayoutWindow *lw)
{
	lw->dir_view = layout_tool_setup(lw);
	return lw->dir_view;
}

static void layout_list_status_cb(ViewFile *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	layout_status_update_info(lw, nullptr);
}

static void layout_list_thumb_cb(ViewFile *, FileViewProgressKind kind, gdouble val, const gchar *text, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	layout_status_update_progress(lw, kind, val, text);
}

static void layout_list_sync_thumb(LayoutWindow *lw)
{
	if (lw->vf) vf_thumb_set(lw->vf, lw->options.show_thumbnails);
}

static void layout_list_sync_file_filter(LayoutWindow *lw)
{
	if (lw->vf) vf_file_filter_set(lw->vf, lw->options.show_file_filter);
}

static GtkWidget *layout_list_new(LayoutWindow *lw)
{
	lw->vf = vf_new(lw->options.file_view_type, nullptr);
	vf_set_layout(lw->vf, lw);

	vf_set_status_func(lw->vf, layout_list_status_cb, lw);
	vf_set_thumb_status_func(lw->vf, layout_list_thumb_cb, lw);

	vf_marks_set(lw->vf, lw->options.show_marks);

	layout_list_sync_thumb(lw);
	layout_list_sync_file_filter(lw);

	return lw->vf->widget;
}

static void layout_list_sync_marks(LayoutWindow *lw)
{
	if (lw->vf) vf_marks_set(lw->vf, lw->options.show_marks);
}

static void layout_list_scroll_to_subpart(LayoutWindow *lw, const gchar *)
{
	if (!lw) return;
}

GList *layout_list(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return nullptr;

	if (lw->vf) return vf_get_list(lw->vf);

	return nullptr;
}

guint layout_list_count(LayoutWindow *lw, gint64 *bytes)
{
	if (!layout_valid(&lw)) return 0;

	if (lw->vf) return vf_count(lw->vf, bytes);

	return 0;
}

FileData *layout_list_get_fd(LayoutWindow *lw, gint index)
{
	if (!layout_valid(&lw)) return nullptr;

	if (lw->vf) return vf_index_get_data(lw->vf, index);

	return nullptr;
}

gint layout_list_get_index(LayoutWindow *lw, FileData *fd)
{
	if (!layout_valid(&lw) || !fd) return -1;

	if (lw->vf) return vf_index_by_fd(lw->vf, fd);

	return -1;
}

void layout_list_sync_fd(LayoutWindow *lw, FileData *fd)
{
	if (!layout_valid(&lw)) return;

	if (lw->vf) vf_select_by_fd(lw->vf, fd);
}

static void layout_list_sync_sort(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	if (lw->vf) vf_sort_set(lw->vf, lw->options.file_view_list_sort);
}

GList *layout_selection_list(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return nullptr;

	if ((!lw->vf || !lw->vf->collection) && layout_image_get_collection(lw))
		{
		FileData *fd;

		fd = layout_image_get_fd(lw);
		if (fd) return g_list_append(nullptr, file_data_ref(fd));
		return nullptr;
		}

	if (lw->vf) return vf_selection_get_list(lw->vf);

	return nullptr;
}

std::vector<int> layout_selection_list_by_index(LayoutWindow *lw)
{
	if (!layout_valid(&lw) || !lw->vf) return {};

	return vf_selection_get_list_by_index(lw->vf);
}

guint layout_selection_count(LayoutWindow *lw, gint64 *bytes)
{
	if (!layout_valid(&lw)) return 0;

	if (lw->vf) return vf_selection_count(lw->vf, bytes);

	return 0;
}

void layout_select_all(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	if (lw->vf) vf_select_all(lw->vf);
}

void layout_select_none(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	if (lw->vf) vf_select_none(lw->vf);
}

void layout_select_invert(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	if (lw->vf) vf_select_invert(lw->vf);
}

void layout_select_list(LayoutWindow *lw, const FileDataList *list)
{
	if (!layout_valid(&lw)) return;

	if (lw->vf)
		{
		vf_select_list(lw->vf, list);
		}
}

void layout_mark_to_selection(LayoutWindow *lw, gint mark, MarkToSelectionMode mode)
{
	if (!layout_valid(&lw)) return;

	if (lw->vf) vf_mark_to_selection(lw->vf, mark, mode);
}

void layout_selection_to_mark(LayoutWindow *lw, gint mark, SelectionToMarkMode mode)
{
	if (!layout_valid(&lw)) return;

	if (lw->vf) vf_selection_to_mark(lw->vf, mark, mode);

	layout_status_update_info(lw, nullptr); /* osd in fullscreen mode */
}

void layout_mark_filter_toggle(LayoutWindow *lw, gint mark)
{
	if (!layout_valid(&lw)) return;

	if (lw->vf) vf_mark_filter_toggle(lw->vf, mark);
}

guint layout_window_count()
{
	return layout_window_list.size();
}

LayoutWindow *layout_window_first()
{
	if (layout_window_list.empty()) return nullptr;

	return layout_window_list.front();
}

void layout_window_foreach(const LayoutWindowCallback &lw_cb)
{
	for (LayoutWindow *lw : layout_window_list)
		{
		lw_cb(lw);
		}
}

gboolean layout_window_is_displayed(const gchar *id)
{
	return layout_window_find_by_options_id(id) != nullptr;
}

/*
 *-----------------------------------------------------------------------------
 * access
 *-----------------------------------------------------------------------------
 */

const gchar *layout_get_path(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return nullptr;
	return lw->dir_fd ? lw->dir_fd->path : nullptr;
}

struct CollectionConfirmData
{
	LayoutWindow *layout;
	CollectionData *collection;
	GenericDialog *dialog;
	std::function<void()> continuation;
};

static void layout_collection_confirm_finish(CollectionConfirmData *data, gboolean proceed)
{
	auto continuation = std::move(data->continuation);
	data->layout->collection_confirm_data = nullptr;
	if (data->collection->path && data->layout->vf && data->layout->vf->collection == data->collection &&
	    data->layout->path_entry &&
	    g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(data->layout->path_entry)), data->collection->path) != 0)
		layout_set_collection(data->layout, data->collection);
	if (!proceed && data->layout->path_entry && data->layout->vf &&
	    data->layout->vf->collection == data->collection)
		entry_set_text(GTK_ENTRY(data->layout->path_entry),
		               data->collection->path ? data->collection->path : data->collection->name);
	collection_unref(data->collection);
	delete data;
	if (proceed) continuation();
}

static void layout_collection_confirm_cancel_cb(GenericDialog *dialog, gpointer user_data)
{
	auto *data = static_cast<CollectionConfirmData *>(user_data);
	generic_dialog_close(dialog);
	layout_collection_confirm_finish(data, FALSE);
}

static void layout_collection_confirm_discard_cb(GenericDialog *dialog, gpointer user_data)
{
	auto *data = static_cast<CollectionConfirmData *>(user_data);
	generic_dialog_close(dialog);
	data->collection->changed = FALSE;
	layout_collection_confirm_finish(data, TRUE);
}

static void layout_collection_confirm_save_done_cb(gboolean saved, gpointer user_data)
{
	layout_collection_confirm_finish(static_cast<CollectionConfirmData *>(user_data), saved);
}

static void layout_collection_confirm_save_cb(GenericDialog *dialog, gpointer user_data)
{
	auto *data = static_cast<CollectionConfirmData *>(user_data);
	generic_dialog_close(dialog);
	data->dialog = nullptr;
	if (!data->collection->path)
		{
		collection_dialog_save_with_callback(data->collection, layout_collection_confirm_save_done_cb, data);
		return;
		}
	if (!collection_save(data->collection, data->collection->path))
		{
		g_autofree gchar *message = g_strdup_printf(_("Failed to save the collection:\n%s"), data->collection->path);
		warning_dialog(_("Save Failed"), message, GQ_ICON_DIALOG_ERROR, data->layout->window);
		layout_collection_confirm_finish(data, FALSE);
		return;
		}
	layout_collection_confirm_finish(data, TRUE);
}

gboolean layout_confirm_collection_leave(LayoutWindow *lw, const std::function<void()> &continuation, gboolean force)
{
	if (lw->collection_confirm_data)
		{
		auto *data = static_cast<CollectionConfirmData *>(lw->collection_confirm_data);
		if (data->dialog) gtk_window_present(GTK_WINDOW(data->dialog->dialog));
		return FALSE;
		}
	CollectionData *collection = lw->vf ? lw->vf->collection : nullptr;
	if (!collection || !collection->changed) return TRUE;
	if (!force)
		{
		gboolean shared = FALSE;
		layout_window_foreach([&](LayoutWindow *other)
			{
			if (other != lw && other->vf && other->vf->collection == collection) shared = TRUE;
			});
		if (shared) return TRUE;
		}
	auto *data = new CollectionConfirmData{lw, collection_ref(collection), nullptr, continuation};
	lw->collection_confirm_data = data;
	data->dialog = generic_dialog_new(_("Close collection"), "close_collection", lw->window, FALSE,
	                                  layout_collection_confirm_cancel_cb, data);
	g_autofree gchar *message = g_strdup_printf(_("Save changes to collection %s?"), collection->name);
	generic_dialog_add_message(data->dialog, GQ_ICON_DIALOG_QUESTION, _("Collection has been modified"), message, TRUE);
	generic_dialog_add_button(data->dialog, GQ_ICON_SAVE, _("Save"), layout_collection_confirm_save_cb, TRUE);
	generic_dialog_add_button(data->dialog, GQ_ICON_DELETE, _("_Discard"), layout_collection_confirm_discard_cb, FALSE);
	gtk_window_present(GTK_WINDOW(data->dialog->dialog));
	return FALSE;
}

static void layout_sync_path(LayoutWindow *lw)
{
	if (!lw->dir_fd) return;

	if (lw->path_entry) entry_set_text(GTK_ENTRY(lw->path_entry), lw->dir_fd->path);

	if (lw->vd)
		{
			vd_set_collection(lw->vd, nullptr);
		vd_set_fd(lw->vd, lw->dir_fd);
		}
	if (lw->vf) vf_set_fd(lw->vf, lw->dir_fd);
	bar_sort_update(lw->bar_sort);
	layout_sync_shortcuts(lw);
}

gboolean layout_set_path(LayoutWindow *lw, const gchar *path)
{
	FileData *fd;
	gboolean ret;

	if (!path) return FALSE;

	fd = file_data_new_group(path);
	ret = vd_is_collection(fd) ? layout_open_collection(lw, fd) : layout_set_fd(lw, fd);
	file_data_unref(fd);
	return ret;
}


static gboolean layout_set_fd_internal(LayoutWindow *lw, FileData *fd, bool record_history);

gboolean layout_set_collection(LayoutWindow *lw, CollectionData *cd)
{
	if (!layout_valid(&lw) || !lw->vf || !cd) return FALSE;
	if (lw->vf->collection && lw->vf->collection != cd)
		{
		auto next = std::shared_ptr<CollectionData>(collection_ref(cd), collection_unref);
		if (!layout_confirm_collection_leave(lw, [lw, next]() { layout_set_collection(lw, next.get()); }, FALSE)) return FALSE;
		}
	collection_ref(cd);
	FileDataRef current(layout_image_get_fd(lw));
	g_autofree gchar *parent = cd->path ? remove_level_from_path(cd->path) : nullptr;
	FileDataRef parent_fd(nullptr);
	if (parent) parent_fd = FileData::new_dir(parent);
	if (parent_fd && (!lw->dir_fd || g_strcmp0(lw->dir_fd->path, parent) != 0) &&
	    !layout_set_fd_internal(lw, parent_fd, false))
		{
		collection_unref(cd);
		return FALSE;
		}
	layout_image_slideshow_stop(lw);
	/* Pane navigation uses the displayed file list, not ImageWindow's collection mode. */
	if (layout_image_get_collection(lw)) layout_image_set_fd(lw, nullptr);
	if (!vf_set_collection(lw->vf, cd))
		{
		collection_unref(cd);
		return FALSE;
		}
	const gboolean in_collection_parent = lw->dir_fd && parent && g_strcmp0(lw->dir_fd->path, parent) == 0;
	if (lw->vd) vd_set_collection(lw->vd, in_collection_parent ? cd->path : nullptr);
	if (lw->path_entry) entry_set_text(GTK_ENTRY(lw->path_entry), cd->path ? cd->path : cd->name);
	layout_sync_shortcuts(lw);
	if (cd->path && isfile(cd->path) && lw->path_entry)
		{
		history_chain_append_end(cd->path);
		tab_completion_append_to_history(lw->path_entry, cd->path);
		}
	if (current && vf_index_by_fd(lw->vf, current) >= 0)
		layout_image_set_fd(lw, current);
	else
		layout_image_set_index(lw, 0);
	if (lw->info_sort) gtk_menu_button_set_popover(GTK_MENU_BUTTON(lw->info_sort), layout_sort_popover_new(lw));
	layout_status_update_all(lw);
	if (options->read_metadata_in_idle || sort_type_requires_metadata(lw->vf->sort.method)) vf_read_metadata_in_idle(lw->vf);
	collection_unref(cd);
	return TRUE;
}

static gboolean layout_set_fd_internal(LayoutWindow *lw, FileData *fd, bool record_history)
{
	gboolean have_file = FALSE;
	gboolean dir_changed = TRUE;

	if (!layout_valid(&lw)) return FALSE;

	if (!fd || !isname(fd->path)) return FALSE;
	if (lw->vf && lw->vf->collection)
		{
			auto target = std::shared_ptr<FileData>(file_data_ref(fd), [](FileData *item) { file_data_unref(item); });
			if (!layout_confirm_collection_leave(lw, [lw, target, record_history]() { layout_set_fd_internal(lw, target.get(), record_history); }, FALSE)) return FALSE;
		}
	if (lw->dir_fd && fd == lw->dir_fd)
		{
		if (lw->vf && lw->vf->collection)
			{
			layout_image_slideshow_stop(lw);
			if (lw->vd) vd_set_collection(lw->vd, nullptr);
			if (lw->path_entry) entry_set_text(GTK_ENTRY(lw->path_entry), lw->dir_fd->path);
			vf_set_fd(lw->vf, lw->dir_fd);
			layout_sync_shortcuts(lw);
			layout_image_set_index(lw, 0);
			if (lw->info_sort) gtk_menu_button_set_popover(GTK_MENU_BUTTON(lw->info_sort), layout_sort_popover_new(lw));
			if (record_history && lw->path_entry)
				{
				history_chain_append_end(lw->dir_fd->path);
				tab_completion_append_to_history(lw->path_entry, lw->dir_fd->path);
				}
			}
		return TRUE;
		}

	if (isdir(fd->path))
		{
		if (lw->dir_fd)
			{
			file_data_unregister_real_time_monitor(lw->dir_fd);
			file_data_unref(lw->dir_fd);
			}
		lw->dir_fd = file_data_ref(fd);
		file_data_register_real_time_monitor(fd);

		g_autofree gchar *last_image = get_recent_viewed_folder_image(fd->path);
		if (last_image)
			{
			fd = file_data_new_group(last_image);

			if (isfile(fd->path)) have_file = TRUE;
			}

		}
	else
		{
		g_autofree gchar *base = remove_level_from_path(fd->path);

		if (lw->dir_fd && strcmp(lw->dir_fd->path, base) == 0)
			{
			dir_changed = FALSE;
			}
		else if (isdir(base))
			{
			if (lw->dir_fd)
				{
				file_data_unregister_real_time_monitor(lw->dir_fd);
				file_data_unref(lw->dir_fd);
				}
			lw->dir_fd = file_data_new_dir(base);
			file_data_register_real_time_monitor(lw->dir_fd);
			}
		else
			{
			return FALSE;
			}

		if (isfile(fd->path)) have_file = TRUE;
		}

	if (record_history && lw->path_entry)
		{
		history_chain_append_end(lw->dir_fd->path);
		tab_completion_append_to_history(lw->path_entry, lw->dir_fd->path);
		}
	layout_sync_path(lw);
	layout_list_sync_sort(lw);

	if (have_file)
		{
		gint row;

		row = layout_list_get_index(lw, fd);
		if (row >= 0)
			{
			layout_image_set_index(lw, row);
			}
		else
			{
			layout_image_set_fd(lw, fd);
			}
		}
	else if (!options->lazy_image_sync)
		{
		layout_image_set_index(lw, 0);
		}

	if (options->metadata.confirm_on_dir_change && dir_changed)
		metadata_write_queue_confirm(FALSE, nullptr);

	if (lw->vf && (options->read_metadata_in_idle || sort_type_requires_metadata(lw->options.file_view_list_sort.method)))
		{
		vf_read_metadata_in_idle(lw->vf);
		}

	return TRUE;
}

gboolean layout_set_fd(LayoutWindow *lw, FileData *fd)
{
	return layout_set_fd_internal(lw, fd, true);
}

static void layout_refresh_lists(LayoutWindow *lw)
{
	if (lw->vd) vd_refresh(lw->vd);

	if (lw->vf)
		{
		vf_refresh(lw->vf);
		vf_thumb_update(lw->vf);
		}
}

void layout_refresh(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	DEBUG_LOG(DebugCategory::UI, 2, "layout refresh"); // NOTRANSLATE: Diagnostic message.

	layout_refresh_lists(lw);

	if (lw->image) layout_image_refresh(lw);
}

void layout_thumb_set(LayoutWindow *lw, gboolean enable)
{
	if (!layout_valid(&lw)) return;

	if (lw->options.show_thumbnails == enable) return;

	lw->options.show_thumbnails = enable;

	layout_util_sync_thumb(lw);
	layout_list_sync_thumb(lw);
}

void layout_file_filter_set(LayoutWindow *lw, gboolean enable)
{
	if (!layout_valid(&lw)) return;

	if (lw->options.show_file_filter == enable) return;

	lw->options.show_file_filter = enable;

	layout_util_sync_file_filter(lw);
	layout_list_sync_file_filter(lw);
}

void layout_marks_set(LayoutWindow *lw, gboolean enable)
{
	if (!layout_valid(&lw)) return;

	if (lw->options.show_marks == enable) return;

	lw->options.show_marks = enable;

	layout_util_sync_marks(lw);
	layout_list_sync_marks(lw);
}

void layout_sort_set_files(LayoutWindow *lw, FileData::FileList::SortSettings settings)
{
	if (!layout_valid(&lw)) return;

	if (lw->options.file_view_list_sort == settings) return;

	lw->options.file_view_list_sort = settings;

	if (lw->info_sort)
		{
		layout_info_button_set_label(lw->info_sort, sort_type_get_text(settings.method));
		gtk_menu_button_set_popover(GTK_MENU_BUTTON(lw->info_sort), layout_sort_popover_new(lw));
		}
	layout_list_sync_sort(lw);
}

gboolean layout_sort_get(LayoutWindow *lw, FileData::FileList::SortSettings &settings)
{
	if (!layout_valid(&lw)) return FALSE;

	settings = lw->options.file_view_list_sort;

	return TRUE;
}

gboolean layout_geometry_get_dividers(LayoutWindow *lw, gint *h, gint *v)
{
	gint h_size = -1;
	gint v_size = -1;

	if (!layout_valid(&lw)) return FALSE;

	if (lw->h_pane)
		{
		GtkWidget *child = gtk_paned_get_start_child(GTK_PANED(lw->h_pane));

		h_size = gtk_widget_get_width(child);
		}

	if (lw->v_pane)
		{
		GtkWidget *child = gtk_paned_get_start_child(GTK_PANED(lw->v_pane));
		v_size = gtk_widget_get_height(child);
		}

	if (h_size >= 0)
		{
		*h = h_size;
		}
	else if (h != &lw->options.main_window.hdivider_pos)
		{
		*h = lw->options.main_window.hdivider_pos;
		}

	if (v_size >= 0)
		{
		*v = v_size;
		}
	else if (v != &lw->options.main_window.vdivider_pos)
		{
		*v = lw->options.main_window.vdivider_pos;
		}

	return TRUE;
}

static gboolean layout_views_update_cb(gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	lw->views_idle_id = 0;
	layout_style_set(lw, -1, nullptr);
	gtk_widget_queue_resize(lw->group_box);
	gtk_widget_queue_draw(lw->window);
	return G_SOURCE_REMOVE;
}

void layout_views_set(LayoutWindow *lw, DirViewType dir_view_type, FileViewType file_view_type)
{
	if (!layout_valid(&lw)) return;

	if (lw->options.dir_view_type == dir_view_type && lw->options.file_view_type == file_view_type)
		{
		return;
		}
		

	lw->options.dir_view_type = dir_view_type;
	lw->options.file_view_type = file_view_type;

	// Let menu activation and popdown finish before replacing their parent widgets.
	if (!lw->views_idle_id) lw->views_idle_id = g_idle_add(layout_views_update_cb, lw);
}

void layout_views_set_sort_dir(LayoutWindow *lw, FileData::FileList::SortSettings settings)
{
	if (!layout_valid(&lw)) return;

	if (lw->options.dir_view_list_sort == settings) return;

	lw->options.dir_view_list_sort = settings;

	layout_style_set(lw, -1, nullptr);
}

/*
 *-----------------------------------------------------------------------------
 * location utils
 *-----------------------------------------------------------------------------
 */

static gboolean layout_location_single(LayoutLocation l)
{
	return (l == LAYOUT_LEFT ||
		l == LAYOUT_RIGHT ||
		l == LAYOUT_TOP ||
		l == LAYOUT_BOTTOM);
}

static gboolean layout_location_vertical(LayoutLocation l)
{
	return (l & LAYOUT_TOP ||
		l & LAYOUT_BOTTOM);
}

static gboolean layout_location_first(LayoutLocation l)
{
	return (l & LAYOUT_TOP ||
		l & LAYOUT_LEFT);
}

static LayoutLocation layout_grid_compass(LayoutWindow *lw)
{
	if (layout_location_single(lw->dir_location)) return lw->dir_location;
	if (layout_location_single(lw->file_location)) return lw->file_location;
	return lw->image_location;
}

static void layout_location_compute(LayoutLocation l1, LayoutLocation l2,
				    GtkWidget *s1, GtkWidget *s2,
				    GtkWidget **d1, GtkWidget **d2)
{
	LayoutLocation l;

	l = static_cast<LayoutLocation>(l1 & l2);	/* get common compass direction */
	l = static_cast<LayoutLocation>(l1 - l);	/* remove it */

	if (layout_location_first(l))
		{
		*d1 = s1;
		*d2 = s2;
		}
	else
		{
		*d1 = s2;
		*d2 = s1;
		}
}

/*
 *-----------------------------------------------------------------------------
 * tools window (for floating/hidden)
 *-----------------------------------------------------------------------------
 */

static gboolean layout_geometry_get_tools(LayoutWindow *lw, GdkRectangle &rect, gint &divider_pos)
{
	if (!layout_valid(&lw)) return FALSE;

	if (!lw->tools || !lw->tools_pane || !gtk_widget_get_visible(lw->tools))
		{
		/* use the stored values (sort of breaks success return value) */

		divider_pos = lw->options.float_window.vdivider_pos;

		return FALSE;
		}

	rect = widget_get_root_origin_geometry(lw->tools);
	GtkWidget *child = gtk_paned_get_start_child(GTK_PANED(lw->tools_pane));

	if (gtk_orientable_get_orientation(GTK_ORIENTABLE(lw->tools_pane)) == GTK_ORIENTATION_VERTICAL)
		{
		divider_pos = gtk_widget_get_height(child);
		}
	else
		{
		divider_pos = gtk_widget_get_width(child);
		}

	return TRUE;
}

static gboolean layout_geometry_get_log_window(LayoutWindow *lw, GdkRectangle &log_window)
{
	if (!layout_valid(&lw)) return FALSE;

	if (!lw->log_window)
		{
		return FALSE;
		}

	log_window = widget_get_root_origin_geometry(lw->log_window);

	return TRUE;
}

static void layout_tools_geometry_sync(LayoutWindow *lw)
{
	layout_geometry_get_tools(lw, lw->options.float_window.rect, lw->options.float_window.vdivider_pos);
}

static void layout_tools_hide(LayoutWindow *lw, gboolean hide)
{
	if (!lw->tools) return;
	if (options->hamburger_menu)
		{
		layout_hamburger_menu_set_window(lw, hide ? lw->window : lw->tools);
		}

	if (hide)
		{
		if (gtk_widget_get_visible(lw->tools))
			{
			layout_tools_geometry_sync(lw);
			gtk_widget_set_visible(lw->tools, FALSE);
			}
		}
	else
		{
		if (!gtk_widget_get_visible(lw->tools))
			{
			gtk_widget_set_visible(lw->tools, TRUE);
			if (lw->vf) vf_refresh(lw->vf);
			}
		}

	lw->options.tools_hidden = hide;
}

static gboolean layout_tools_delete_cb(GtkWidget *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	layout_tools_float_toggle(lw);

	return TRUE;
}

static void layout_tools_setup(LayoutWindow *lw, GtkWidget *tools, GtkWidget *files)
{
	GtkWidget *vbox;
	GtkWidget *w1;
	GtkWidget *w2;
	gboolean vertical;
	gboolean new_window = FALSE;

	vertical = (layout_location_single(lw->image_location) && !layout_location_vertical(lw->image_location)) ||
		   (!layout_location_single(lw->image_location) && layout_location_vertical(layout_grid_compass(lw)));
	/* for now, tools/dir are always first in order */
	w1 = tools;
	w2 = files;

	if (!lw->tools)
		{
		lw->tools = window_new("tools", PIXBUF_INLINE_ICON_TOOLS, _("Tools"));
		DEBUG_NAME(lw->tools);
		g_signal_connect(lw->tools, "close-request", G_CALLBACK(layout_tools_delete_cb), lw);

		layout_keyboard_init(lw, lw->tools);

		gtk_widget_set_size_request(lw->tools, DEFAULT_MINIMAL_WINDOW_SIZE, DEFAULT_MINIMAL_WINDOW_SIZE);

		gtk_window_set_default_size(GTK_WINDOW(lw->tools), TOOLWINDOW_DEF_WIDTH, TOOLWINDOW_DEF_HEIGHT);

		gtk_window_set_resizable(GTK_WINDOW(lw->tools), TRUE);
		gtk_widget_set_margin_top(lw->tools, 0);
		gtk_widget_set_margin_bottom(lw->tools, 0);
		gtk_widget_set_margin_start(lw->tools, 0);
		gtk_widget_set_margin_end(lw->tools, 0);

		if (options->expand_menu_toolbar)
			{
			widget_remove_from_parent(lw->menu_bar_scrolled);
			widget_remove_from_parent(lw->scrolled_window);
			}

		new_window = TRUE;
		}
	else
		{
		layout_tools_geometry_sync(lw);
		/* dump the contents */
		gtk_window_set_child(GTK_WINDOW(lw->tools), nullptr);
		}

	layout_actions_add_window(lw, lw->tools);
	// Context menus and moved controls must resolve the owner's live actions.
	gtk_widget_insert_action_group(lw->tools, "win", G_ACTION_GROUP(lw->window));

	vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	DEBUG_NAME(vbox);
	gtk_window_set_child(GTK_WINDOW(lw->tools), vbox);
	if (options->expand_menu_toolbar)
		{
		if (!options->hamburger_menu)
			{
			widget_remove_from_parent(lw->menu_bar_scrolled);
			gtk_box_append(GTK_BOX(vbox), lw->menu_bar_scrolled);
			}

		widget_remove_from_parent(lw->scrolled_window);
		gtk_box_append(GTK_BOX(vbox), lw->scrolled_window);
		}

	lw->tools_pane = gtk_paned_new(vertical ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
	gtk_paned_set_wide_handle(GTK_PANED(lw->tools_pane), TRUE);
	DEBUG_NAME(lw->tools_pane);
	gtk_widget_set_hexpand(lw->tools_pane, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(lw->tools_pane, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(vbox), lw->tools_pane);
	layout_status_setup(lw, vbox, TRUE);

	gtk_paned_set_start_child(GTK_PANED(lw->tools_pane), w1);
	gtk_paned_set_end_child(GTK_PANED(lw->tools_pane), w2);
	gtk_paned_set_shrink_start_child(GTK_PANED(lw->tools_pane), FALSE);
	gtk_paned_set_shrink_end_child(GTK_PANED(lw->tools_pane), FALSE);


	if (new_window)
		{
		if (options->save_window_positions)
			{
			gtk_window_set_default_size(GTK_WINDOW(lw->tools), lw->options.float_window.rect.width, lw->options.float_window.rect.height);
			}
		else
			{
			if (vertical)
				{
				gtk_window_set_default_size(GTK_WINDOW(lw->tools),
							    TOOLWINDOW_DEF_WIDTH, TOOLWINDOW_DEF_HEIGHT);
				}
			else
				{
				gtk_window_set_default_size(GTK_WINDOW(lw->tools),
							    TOOLWINDOW_DEF_HEIGHT, TOOLWINDOW_DEF_WIDTH);
				}
			}
		}

	if (!options->save_window_positions)
		{
		if (vertical)
			{
			lw->options.float_window.vdivider_pos = MAIN_WINDOW_DIV_VPOS;
			}
		else
			{
			lw->options.float_window.vdivider_pos = MAIN_WINDOW_DIV_HPOS;
			}
		}

	gtk_paned_set_position(GTK_PANED(lw->tools_pane), lw->options.float_window.vdivider_pos);
}

/*
 *-----------------------------------------------------------------------------
 * glue (layout arrangement)
 *-----------------------------------------------------------------------------
 */

static void layout_grid_compute(LayoutWindow *lw,
				GtkWidget *image, GtkWidget *tools, GtkWidget *files,
				GtkWidget **w1, GtkWidget **w2, GtkWidget **w3)
{
	/* heh, this was fun */

	if (layout_location_single(lw->dir_location))
		{
		if (layout_location_first(lw->dir_location))
			{
			*w1 = tools;
			layout_location_compute(lw->file_location, lw->image_location, files, image, w2, w3);
			}
		else
			{
			*w3 = tools;
			layout_location_compute(lw->file_location, lw->image_location, files, image, w1, w2);
			}
		}
	else if (layout_location_single(lw->file_location))
		{
		if (layout_location_first(lw->file_location))
			{
			*w1 = files;
			layout_location_compute(lw->dir_location, lw->image_location, tools, image, w2, w3);
			}
		else
			{
			*w3 = files;
			layout_location_compute(lw->dir_location, lw->image_location, tools, image, w1, w2);
			}
		}
	else
		{
		/* image */
		if (layout_location_first(lw->image_location))
			{
			*w1 = image;
			layout_location_compute(lw->file_location, lw->dir_location, files, tools, w2, w3);
			}
		else
			{
			*w3 = image;
			layout_location_compute(lw->file_location, lw->dir_location, files, tools, w1, w2);
			}
		}
}

void layout_split_change(LayoutWindow *lw, ImageSplitMode mode)
{
	if (lw) layout_image_selection_clear(lw);
	GtkWidget *image;
	gint i;
if (!lw)
	{
		return;
	}
	// Floating sidebars contain the tools, while the split image stays in the
	// main window. Keep its container alive until its image widgets are detached.
	g_autoptr(GtkWidget) floating_image = lw->sidebars_in_tools ? GTK_WIDGET(g_object_ref(lw->split_image_widget)) : nullptr;
	for (i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		if (lw->split_images[i])
			{
			gtk_widget_set_visible(lw->split_images[i]->widget, FALSE);
			if (gtk_widget_get_parent(lw->split_images[i]->widget) != lw->utility_paned)
				widget_remove_from_parent(lw->split_images[i]->widget);
			}
		}
	if (lw->sidebars_in_tools)
		{
		widget_remove_from_parent(floating_image);
		image = layout_image_setup_split(lw, mode);
		gtk_box_append(GTK_BOX(lw->group_box), image);
		gtk_widget_set_hexpand(image, TRUE);
		gtk_widget_set_vexpand(image, TRUE);
		gtk_widget_set_visible(image, TRUE);
		layout_util_sync(lw);
		return;
		}
	if (gtk_paned_get_start_child(GTK_PANED(lw->utility_paned)) == lw->split_image_widget)
		{
		gtk_paned_set_start_child(GTK_PANED(lw->utility_paned), nullptr);
		}
	else if (gtk_paned_get_end_child(GTK_PANED(lw->utility_paned)) == lw->split_image_widget)
		{
		gtk_paned_set_end_child(GTK_PANED(lw->utility_paned), nullptr);
		}

	image = layout_image_setup_split(lw, mode);

	gtk_paned_set_start_child(GTK_PANED(lw->utility_paned), image);
	gtk_widget_set_visible(image, TRUE);

	layout_util_sync(lw);
}

static void layout_grid_setup(LayoutWindow *lw)
{
	gint priority_location;
	GtkWidget *h;
	GtkWidget *v;
	GtkWidget *w1;
	GtkWidget *w2;
	GtkWidget *w3;

	GtkWidget *image_sb; /* image together with sidebars in utility box */
	GtkWidget *tools;
	GtkWidget *files;

	create_toolbars(lw);

	lw->group_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	DEBUG_NAME(lw->group_box);
	if (options->expand_menu_toolbar)
		{
		gtk_widget_set_vexpand(lw->group_box, TRUE);
		gtk_widget_set_valign(lw->group_box, GTK_ALIGN_FILL);
		gtk_box_append(GTK_BOX(lw->main_box), lw->group_box);
		}
	else
		{
		gtk_widget_set_hexpand(lw->group_box, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(lw->main_box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
		gtk_widget_set_vexpand(lw->group_box, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(lw->main_box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
		gtk_box_append(GTK_BOX(lw->main_box), lw->group_box);
		}

	priority_location = layout_grid_compass(lw);

	if (lw->utility_box)
		{
		layout_split_change(lw, lw->split_mode); /* this re-creates image frame for the new configuration */
		image_sb = lw->utility_box;
		DEBUG_NAME(image_sb);
		}
	else
		{
		GtkWidget *image; /* image or split images together */
		image = layout_image_setup_split(lw, lw->split_mode);
		image_sb = layout_bars_prepare(lw, image);
		DEBUG_NAME(image_sb);
		}

	tools = layout_tools_new(lw);
	DEBUG_NAME(tools);
	files = layout_list_new(lw);
	DEBUG_NAME(files);


	if (lw->options.tools_float || lw->options.tools_hidden)
		{
		gtk_widget_set_hexpand(image_sb, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(lw->group_box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
		gtk_widget_set_vexpand(image_sb, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(lw->group_box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
		gtk_box_append(GTK_BOX(lw->group_box), image_sb);

		layout_tools_setup(lw, tools, files);
		if (lw->options.tools_float && options->sidebars_with_tools)
			{
			g_autoptr(GtkWidget) image = GTK_WIDGET(g_object_ref(lw->split_image_widget));
			g_autoptr(GtkWidget) tools_content = GTK_WIDGET(g_object_ref(lw->tools_pane));
			auto *tools_box = gtk_widget_get_parent(lw->tools_pane);
			auto *previous = gtk_widget_get_prev_sibling(lw->tools_pane);
			widget_remove_from_parent(image);
			widget_remove_from_parent(tools_content);
			widget_remove_from_parent(lw->utility_box);
			gtk_paned_set_start_child(GTK_PANED(lw->utility_paned), tools_content);
			gtk_paned_set_shrink_start_child(GTK_PANED(lw->utility_paned), FALSE);
			gtk_paned_set_shrink_end_child(GTK_PANED(lw->utility_paned), FALSE);
			gtk_paned_set_shrink_start_child(GTK_PANED(lw->sort_manager_paned), FALSE);
			// Preserve sidebar widths without allocating less than the tools need.
			int minimum_width = 0;
			gtk_widget_measure(lw->utility_box, GTK_ORIENTATION_HORIZONTAL, -1, &minimum_width, nullptr, nullptr, nullptr);
			for (auto *sidebar : {lw->bar, lw->bar_sort})
				{
				if (!sidebar || !gtk_widget_get_visible(sidebar)) continue;
				int minimum = 0;
				gtk_widget_measure(sidebar, GTK_ORIENTATION_HORIZONTAL, -1, &minimum, nullptr, nullptr, nullptr);
				const int preferred = sidebar == lw->bar_sort ? lw->options.sort_manager_width : gtk_widget_get_width(sidebar);
				minimum_width += std::max(0, preferred - minimum);
				}
			int width;
			int height;
			gtk_window_get_default_size(GTK_WINDOW(lw->tools), &width, &height);
			gtk_window_set_default_size(GTK_WINDOW(lw->tools), std::max(width, minimum_width), height);
			gtk_box_insert_child_after(GTK_BOX(tools_box), lw->utility_box, previous);
			gtk_widget_set_hexpand(lw->utility_box, TRUE);
			gtk_widget_set_vexpand(lw->utility_box, TRUE);
			gtk_box_append(GTK_BOX(lw->group_box), image);
			gtk_widget_set_hexpand(image, TRUE);
			gtk_widget_set_vexpand(image, TRUE);
			lw->sidebars_in_tools = true;
			}

		if (lw->options.tools_hidden || !lw->vf)
			{
			image_grab_focus(lw->image);
			}
		else
			{
			gtk_widget_grab_focus(lw->vf->listview);
			}

		return;
		}

	if (lw->tools)
		{
		layout_tools_geometry_sync(lw);
		gtk_widget_insert_action_group(lw->tools, "win", nullptr);
		gtk_window_destroy(GTK_WINDOW(lw->tools));
		lw->tools = nullptr;
		lw->tools_pane = nullptr;
		}

	layout_grid_compute(lw, image_sb, tools, files, &w1, &w2, &w3);

	v = lw->v_pane = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
	DEBUG_NAME(v);
	h = lw->h_pane = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	DEBUG_NAME(h);
	/* Narrow handles extend their drag area into the first file row. */
	gtk_paned_set_wide_handle(GTK_PANED(v), TRUE);
	gtk_paned_set_wide_handle(GTK_PANED(h), TRUE);

	if (!layout_location_vertical(static_cast<LayoutLocation>(priority_location)))
		{
		std::swap(v, h);
		}

	gtk_widget_set_hexpand(v, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(lw->group_box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(v, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(lw->group_box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(lw->group_box), v);
	layout_status_setup(lw, lw->group_box, FALSE);

	if (!layout_location_first(static_cast<LayoutLocation>(priority_location)))
		{
		gtk_paned_set_start_child(GTK_PANED(v), h);
		gtk_paned_set_end_child(GTK_PANED(v), w3);

		gtk_paned_set_start_child(GTK_PANED(h), w1);
		gtk_paned_set_end_child(GTK_PANED(h), w2);
		}
	else
		{
		gtk_paned_set_start_child(GTK_PANED(v), w1);
		gtk_paned_set_end_child(GTK_PANED(v), h);

		gtk_paned_set_start_child(GTK_PANED(h), w2);
		gtk_paned_set_end_child(GTK_PANED(h), w3);
		}

	/* Underallocating the tools clips whole rows rather than scrolling them.
	 * Protect either side of each divider, while allowing the image to shrink. */
	for (auto *pane : {v, h})
		{
		gtk_paned_set_shrink_start_child(GTK_PANED(pane), gtk_paned_get_start_child(GTK_PANED(pane)) == image_sb);
		gtk_paned_set_shrink_end_child(GTK_PANED(pane), gtk_paned_get_end_child(GTK_PANED(pane)) == image_sb);
		}


	/* fix to have image pane visible when it is left and priority widget */
	if (lw->options.main_window.hdivider_pos == -1 &&
	    w1 == image_sb &&
	    !layout_location_vertical(static_cast<LayoutLocation>(priority_location)) &&
	    layout_location_first(static_cast<LayoutLocation>(priority_location)))
		{
		gtk_widget_set_size_request(image_sb, 200, -1);
		}

	gtk_paned_set_position(GTK_PANED(lw->h_pane), lw->options.main_window.hdivider_pos);
	gtk_paned_set_position(GTK_PANED(lw->v_pane), lw->options.main_window.vdivider_pos);

	image_grab_focus(lw->image);
}

static void layout_stop_restoring_dividers(LayoutWindow *lw);

void layout_style_set(LayoutWindow *lw, gint style, const gchar *order)
{
	FileData *dir_fd;
	gint i;

	if (!layout_valid(&lw)) return;
	g_clear_handle_id(&lw->views_idle_id, g_source_remove);

	if (style != -1)
		{
		LayoutLocation d;
		LayoutLocation f;
		LayoutLocation i;

		layout_config_parse(style, order, d, f, i);

		if (lw->dir_location == d &&
		    lw->file_location == f &&
		    lw->image_location == i) return;

		lw->dir_location = d;
		lw->file_location = f;
		lw->image_location = i;
		}

	// Release the context menu and focus while the old file view is still alive.
	vd_pop_menu_close(lw->vd);
	gtk_window_set_focus(GTK_WINDOW(lw->window), nullptr);
	if (lw->tools) gtk_window_set_focus(GTK_WINDOW(lw->tools), nullptr);
	vf_pop_menu_close(lw->vf);

	/* remember state */
	FileDataRef current_file(layout_image_get_fd(lw));
	g_autoptr(CollectionData) collection = lw->vf && lw->vf->collection ? collection_ref(lw->vf->collection) : nullptr;

	/* layout_image_slideshow_stop(lw); slideshow should survive */
	layout_image_full_screen_stop(lw);
	g_autoptr(GtkWidget) old_tools_content = nullptr;
	if (lw->sidebars_in_tools)
		{
		layout_tools_geometry_sync(lw);
		// Image allocation callbacks still consult the old file view and status
		// widgets while reparenting. Release them only after clearing those pointers.
		old_tools_content = GTK_WIDGET(g_object_ref(lw->tools_pane));
		g_autoptr(GtkWidget) image = GTK_WIDGET(g_object_ref(lw->split_image_widget));
		widget_remove_from_parent(image);
		widget_remove_from_parent(lw->utility_box);
		gtk_paned_set_start_child(GTK_PANED(lw->utility_paned), image);
		gtk_paned_set_shrink_start_child(GTK_PANED(lw->utility_paned), TRUE);
		gtk_paned_set_shrink_end_child(GTK_PANED(lw->utility_paned), TRUE);
		gtk_paned_set_shrink_start_child(GTK_PANED(lw->sort_manager_paned), TRUE);
		lw->tools_pane = nullptr;
		gtk_box_append(GTK_BOX(lw->group_box), lw->utility_box);
		lw->sidebars_in_tools = false;
		}

	dir_fd = lw->dir_fd;
	if (dir_fd) file_data_unregister_real_time_monitor(dir_fd);
	lw->dir_fd = nullptr;

	layout_geometry_get_dividers(lw, &lw->options.main_window.hdivider_pos, &lw->options.main_window.vdivider_pos);
	layout_stop_restoring_dividers(lw);

	/* preserve utility_box (image + sidebars), menu_bar and toolbars to be reused later in layout_grid_setup */
	/* lw->image is preserved together with lw->utility_box */
	if (lw->utility_box) widget_remove_from_parent(lw->utility_box);

	if (options->expand_menu_toolbar)
		{
		if (lw->toolbar[TOOLBAR_STATUS]) widget_remove_from_parent(lw->toolbar[TOOLBAR_STATUS]);

		if (lw->scrolled_window) widget_remove_from_parent(lw->scrolled_window);
		if (lw->menu_bar_scrolled) widget_remove_from_parent(lw->menu_bar_scrolled);
		}
	else
		{
		if (lw->menu_bar_scrolled) widget_remove_from_parent(lw->menu_bar_scrolled);
		if (lw->scrolled_window) widget_remove_from_parent(lw->scrolled_window);
		for (i = 0; i < TOOLBAR_COUNT; i++)
			if (i != TOOLBAR_MAIN && lw->toolbar[i]) widget_remove_from_parent(lw->toolbar[i]);
		}

	/* clear it all */

	lw->h_pane = nullptr;
	lw->v_pane = nullptr;

	lw->path_entry = nullptr;
	lw->dir_view = nullptr;
	lw->vd = nullptr;

	lw->file_view = nullptr;
	lw->vf = nullptr;

	lw->info_box = nullptr;
	lw->info_progress_bar = nullptr;
	lw->info_sort = nullptr;
	lw->info_status = nullptr;
	lw->info_details = nullptr;
	lw->info_preload = nullptr;
	lw->info_pixel = nullptr;
	lw->info_zoom = nullptr;

	gtk_box_remove(GTK_BOX(lw->main_box), lw->group_box);
	lw->group_box = nullptr;
	g_clear_object(&old_tools_content);

	/* re-fill */

	layout_grid_setup(lw);
	layout_tools_hide(lw, lw->options.tools_hidden);

	layout_util_sync(lw);
	layout_status_update_all(lw);

	/* sync */

	if (collection)
		{
		layout_set_fd(lw, dir_fd);
		layout_set_collection(lw, collection);
		if (current_file && g_list_find(lw->vf->list, current_file)) layout_image_set_fd(lw, current_file);
		}
	else if (image_get_fd(lw->image))
		{
		layout_set_fd(lw, image_get_fd(lw->image));
		}
	else
		{
		layout_set_fd(lw, dir_fd);
		}
	image_top_window_set_sync(lw->image, (lw->options.tools_float || lw->options.tools_hidden));

	/* clean up */

	file_data_unref(dir_fd);
}

void layout_colors_update()
{
	for (LayoutWindow *lw : layout_window_list)
		{
		if (!lw->image) continue;

		for (ImageWindow *split_image : lw->split_images)
			{
			if (!split_image) continue;

			image_background_set_color_from_options(split_image, !!lw->full_screen);
			}

		image_background_set_color_from_options(lw->image, !!lw->full_screen);
		}
}

void layout_tools_float_toggle(LayoutWindow *lw)
{
	gboolean popped;

	if (!lw) return;

	if (!lw->options.tools_hidden)
		{
		popped = !lw->options.tools_float;
		}
	else
		{
		popped = TRUE;
		}

	if (lw->options.tools_float == popped)
		{
		if (popped && lw->options.tools_hidden)
			{
			layout_tools_float_set(lw, popped, FALSE);
			}
		}
	else
		{
		if (lw->options.tools_float)
			{
			layout_tools_float_set(lw, FALSE, FALSE);
			}
		else
			{
			layout_tools_float_set(lw, TRUE, FALSE);
			}
		}
}

void layout_tools_hide_toggle(LayoutWindow *lw)
{
	if (!lw) return;

	layout_tools_float_set(lw, lw->options.tools_float, !lw->options.tools_hidden);
}

void layout_tools_float_set(LayoutWindow *lw, gboolean popped, gboolean hidden)
{
	if (!layout_valid(&lw)) return;

	if (lw->options.tools_float == popped && lw->options.tools_hidden == hidden) return;

	if (lw->options.tools_float == popped && lw->options.tools_float && lw->tools)
		{
		layout_tools_hide(lw, hidden);
		return;
		}

	lw->options.tools_float = popped;
	lw->options.tools_hidden = hidden;

	layout_style_set(lw, -1, nullptr);
}

gboolean layout_tools_float_get(LayoutWindow *lw, gboolean *popped, gboolean *hidden)
{
	if (!layout_valid(&lw)) return FALSE;

	*popped = lw->options.tools_float;
	*hidden = lw->options.tools_hidden;

	return TRUE;
}

void layout_selectable_toolbars_toggle(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;
	if (!lw->toolbar[TOOLBAR_MAIN]) return;
	if (!lw->menu_bar) return;
	if (!lw->info_box) return;

	lw->options.selectable_toolbars_hidden = !lw->options.selectable_toolbars_hidden;

	gtk_widget_set_visible(lw->toolbar[TOOLBAR_MAIN],
	                       !options->selectable_bars.tool_bar || !lw->options.selectable_toolbars_hidden);

	gtk_widget_set_visible(lw->menu_bar,
	                       !options->selectable_bars.menu_bar || !lw->options.selectable_toolbars_hidden);

	gtk_widget_set_visible(lw->info_box,
	                       !options->selectable_bars.status_bar || !lw->options.selectable_toolbars_hidden);
}

void layout_info_pixel_set(LayoutWindow *lw, gboolean show)
{
	GtkWidget *frame;

	if (!layout_valid(&lw)) return;
	if (!lw->info_pixel) return;

	lw->options.show_info_pixel = show;

	frame = gtk_widget_get_parent(lw->info_pixel);
	gtk_widget_set_visible(frame, lw->options.show_info_pixel);

	g_signal_emit_by_name (lw->image->pr, "update-pixel");
}

/*
 *-----------------------------------------------------------------------------
 * configuration
 *-----------------------------------------------------------------------------
 */

static gint layout_config_delete_cb(GtkWidget *w, gpointer data);

static void layout_config_close_cb(GtkWidget *, gpointer data)
{
	auto lc = static_cast<LayoutConfig *>(data);

	gtk_window_destroy(GTK_WINDOW(lc->configwindow));
	free_layout_options_content(lc->options);
	g_free(lc);
}

static gint layout_config_delete_cb(GtkWidget *w, gpointer data)
{
	layout_config_close_cb(w, data);
	return TRUE;
}

static void layout_config_apply_cb(GtkWidget *, gpointer data)
{
	auto lc = static_cast<LayoutConfig *>(data);

	g_free(lc->options.order);
	lc->options.order = layout_config_get(lc->layout_widget, &lc->options.style);

	config_entry_to_option(lc->home_path_entry, &lc->options.home_path, remove_trailing_slash);

	layout_apply_options(lc->lw, lc->options);
}

static void layout_config_help_cb(GtkWidget *, gpointer)
{
	help_window_show("GuideOptionsLayout.html"); // NOTRANSLATE: Documentation filename.
}

static void layout_config_ok_cb(GtkWidget *widget, gpointer data)
{
	auto lc = static_cast<LayoutConfig *>(data);
	layout_config_apply_cb(widget, lc);
	layout_config_close_cb(widget, lc);
}

static void home_path_set_current_cb(GtkWidget *, gpointer data)
{
	auto lc = static_cast<LayoutConfig *>(data);
	entry_set_text(GTK_ENTRY(lc->home_path_entry), layout_get_path(lc->lw));
}

template<StartUpPath startup_path>
static void startup_path_set_cb(GtkWidget *widget, gpointer data)
{
	if (!gtk_check_button_get_active(GTK_CHECK_BUTTON(widget))) return;

	auto *lc = static_cast<LayoutConfig *>(data);
	lc->options.startup_path = startup_path;
}

void layout_show_config_window(LayoutWindow *lw)
{
	LayoutConfig *lc;
	GtkWidget *win_vbox;
	GtkWidget *vbox;
	GtkWidget *button;
	GtkWidget *button_box;
	GtkWidget *group;
	GtkWidget *hbox;

	lc = g_new0(LayoutConfig, 1);
	lc->lw = lw;
	layout_sync_options_with_current_state(lw);
	copy_layout_options(lc->options, lw->options);

	lc->configwindow = window_new("Layout", PIXBUF_INLINE_ICON_CONFIG, _("Window options and layout")); // NOTRANSLATE: Persistent widget or action identifier.
	window_close_on_escape(lc->configwindow, GTK_PHASE_CAPTURE);
	DEBUG_NAME(lc->configwindow);
	if (lw && lw->window) gtk_window_set_transient_for(GTK_WINDOW(lc->configwindow), GTK_WINDOW(lw->window));

	g_signal_connect(G_OBJECT(lc->configwindow), "close-request",
			 G_CALLBACK(layout_config_delete_cb), lc);

	gtk_window_set_default_size(GTK_WINDOW(lc->configwindow), CONFIG_WINDOW_DEF_WIDTH, CONFIG_WINDOW_DEF_HEIGHT);
	gtk_window_set_resizable(GTK_WINDOW(lc->configwindow), TRUE);

	win_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_SPACE);
	DEBUG_NAME(win_vbox);
	gtk_widget_set_margin_top(win_vbox, PREF_PAD_BORDER);
	gtk_widget_set_margin_bottom(win_vbox, PREF_PAD_BORDER);
	gtk_widget_set_margin_start(win_vbox, PREF_PAD_BORDER);
	gtk_widget_set_margin_end(win_vbox, PREF_PAD_BORDER);
	gtk_window_set_child(GTK_WINDOW(lc->configwindow), win_vbox);

	button_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
	gtk_widget_set_halign(button_box, GTK_ALIGN_END);
	gtk_widget_set_valign(button_box, GTK_ALIGN_END);

	pref_button_new(button_box, GQ_ICON_HELP, _("Help"),
	                G_CALLBACK(layout_config_help_cb), lc);

	pref_button_new(button_box, GQ_ICON_APPLY, _("Apply"),
	                G_CALLBACK(layout_config_apply_cb), lc);

	pref_button_new(button_box, GQ_ICON_CANCEL, _("Cancel"),
	                G_CALLBACK(layout_config_close_cb), lc);

	button = pref_button_new(button_box, GQ_ICON_OK, "OK",
	                         G_CALLBACK(layout_config_ok_cb), lc);
	gtk_window_set_default_widget(GTK_WINDOW(lc->configwindow), button);

	vbox = pref_frame_new(win_vbox, TRUE, nullptr, GTK_ORIENTATION_VERTICAL, PREF_PAD_SPACE);
	DEBUG_NAME(vbox);


	group = pref_group_new(vbox, FALSE, _("General options"), GTK_ORIENTATION_VERTICAL);

	pref_label_new(group, _("Home path (empty to use your home directory)"));
	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);

	lc->home_path_entry = tab_completion_new(hbox, lc->options.home_path);
	tab_completion_add_select_button(lc->home_path_entry, nullptr, TRUE, nullptr, nullptr, nullptr);

	button = pref_button_new(hbox, nullptr, _("Use current"),
				 G_CALLBACK(home_path_set_current_cb), lc);

	pref_checkbox_new_int(group, _("Show date in directories list view"),
			      lc->options.show_directory_date, &lc->options.show_directory_date);

	group = pref_group_new(vbox, FALSE, _("Start-up directory:"), GTK_ORIENTATION_VERTICAL);

	button = pref_radiobutton_new(group, nullptr, _("No change"),
	                              lc->options.startup_path == STARTUP_PATH_CURRENT,
	                              G_CALLBACK(startup_path_set_cb<STARTUP_PATH_CURRENT>), lc);
	button = pref_radiobutton_new(group, button, _("Restore last path"),
	                              lc->options.startup_path == STARTUP_PATH_LAST,
	                              G_CALLBACK(startup_path_set_cb<STARTUP_PATH_LAST>), lc);
	button = pref_radiobutton_new(group, button, _("Home path"),
	                              lc->options.startup_path == STARTUP_PATH_HOME,
	                              G_CALLBACK(startup_path_set_cb<STARTUP_PATH_HOME>), lc);

	group = pref_group_new(vbox, FALSE, _("Layout"), GTK_ORIENTATION_VERTICAL);

	lc->layout_widget = layout_config_new(lw->options.style, lw->options.order);
	DEBUG_NAME(lc->layout_widget);
	gtk_widget_set_hexpand(lc->layout_widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(lc->layout_widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(group), lc->layout_widget);
	gtk_box_append(GTK_BOX(win_vbox), button_box);

	gtk_window_present(GTK_WINDOW(lc->configwindow));
}

/*
 *-----------------------------------------------------------------------------
 * base
 *-----------------------------------------------------------------------------
 */

/** @return The size of a paned along its orientation */
static gint paned_get_size(GtkWidget *paned)
{
	return gtk_orientable_get_orientation(GTK_ORIENTABLE(paned)) == GTK_ORIENTATION_HORIZONTAL ? gtk_widget_get_width(paned) : gtk_widget_get_height(paned);
}

/** @return The divider position of a paned as a fraction of its size, or -1 when it has no size */
static gdouble paned_get_ratio(GtkWidget *paned)
{
	if (!paned) return -1.0;

	const gint size = paned_get_size(paned);
	if (size <= 0) return -1.0;

	return std::clamp(static_cast<gdouble>(gtk_paned_get_position(GTK_PANED(paned))) / size, 0.0, 1.0);
}

/** @return The divider position of a paned at a fraction of its size, within the positions it allows */
static gint paned_position_for_ratio(GtkWidget *paned, gdouble ratio, gint size)
{
	gint min_position;
	gint max_position;
	g_object_get(paned, "min-position", &min_position, "max-position", &max_position, nullptr);

	return std::clamp(static_cast<gint>(std::lround(ratio * size)), min_position, std::max(min_position, max_position));
}

/** @return The paned of a main window divider whose proportions are remembered, or nullptr */
static GtkWidget *layout_divider_paned(LayoutWindow *lw, gint divider)
{
	switch (divider)
		{
		case 0:
			return lw->h_pane;
		case 1:
			return lw->v_pane;
		default:
			/* Floating tools do not change size with the main window */
			return lw->options.tools_float ? nullptr : lw->folder_pane;
		}
}

static gdouble &layout_divider_ratio(WindowPlacement &placement, gint divider)
{
	switch (divider)
		{
		case 0:
			return placement.hdivider_ratio;
		case 1:
			return placement.vdivider_ratio;
		default:
			return placement.folder_divider_ratio;
		}
}

/**
 * @brief Records the placement of a main window on the monitor it is on.
 *
 * The position of a maximized or fullscreen window is recorded too, so that
 * it is restored on the same monitor, but its normal geometry is kept.
 */
static void layout_record_placement(LayoutWindow *lw, gboolean fullscreen)
{
	std::string monitor;
	gint x;
	gint y;
	if (!window_position_get(GTK_WINDOW(lw->window), monitor, x, y)) return;

	auto &main_window = lw->options.main_window;
	WindowPlacement placement{};
	window_placement_set_monitor(placement, monitor.c_str());
	placement.rect = {x, y, main_window.rect.width, main_window.rect.height};
	placement.maximized = main_window.maximized;
	for (gint divider = 0; divider < LAYOUT_RESTORED_DIVIDERS; divider++)
		{
		/* While restoring, the panes may not have their restored proportions yet */
		const gdouble restored_ratio = layout_divider_ratio(lw->restore_placement, divider);
		layout_divider_ratio(placement, divider) = lw->restore_dividers_id && restored_ratio >= 0.0 ? restored_ratio : paned_get_ratio(layout_divider_paned(lw, divider));
		}

	window_placement_preserve_normal_state(placement, main_window.placements, fullscreen);
	window_placement_preserve_divider_ratios(placement, main_window.placements);

	window_placements_record(main_window.placements, placement, window_position_monitor_connected);
}

void layout_sync_options_with_current_state(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	const gboolean fullscreen = gtk_window_is_fullscreen(GTK_WINDOW(lw->window));
	lw->options.main_window.fullscreen = options->save_window_fullscreen && fullscreen;
	const gboolean maximized = window_maximized(lw->window);
	if (!fullscreen && !maximized)
		{
		/* Save the size the window actually has. The default size is the
		 * size set when the window was created, so it does not follow
		 * resizes or a tiling window manager, while the divider
		 * positions below are read from the real panes. Saving one
		 * without the other makes the panels jump on the next start.
		 * When maximized or fullscreen, keep the last normal size. */
		const gint width = gtk_widget_get_width(lw->window);
		const gint height = gtk_widget_get_height(lw->window);
		if (width > 0) lw->options.main_window.rect.width = width;
		if (height > 0) lw->options.main_window.rect.height = height;
		}
	if (!fullscreen)
		{
		lw->main_window_was_maximized = maximized;
		}
	lw->options.main_window.maximized = lw->main_window_was_maximized;

	if (options->save_window_monitor) layout_record_placement(lw, fullscreen);

	layout_geometry_get_dividers(lw, &lw->options.main_window.hdivider_pos, &lw->options.main_window.vdivider_pos);

	layout_geometry_get_tools(lw, lw->options.float_window.rect, lw->options.float_window.vdivider_pos);

	lw->options.image_overlay.state = image_osd_get(lw->image);

	Histogram *histogram = image_osd_get_histogram(lw->image);
	if (histogram)
		{
		lw->options.image_overlay.histogram_channel = histogram->get_channel();
		lw->options.image_overlay.histogram_mode = histogram->get_mode();
		}

	layout_geometry_get_log_window(lw, lw->options.log_window);

#ifdef GDK_WINDOWING_X11
	if (options->save_window_workspace)
		{
		GdkDisplay *display = gdk_display_get_default();

		if (GDK_IS_X11_DISPLAY(display))
			{
			GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(lw->window));

			if (surface)
				{
				// GTK has no replacement for X11 workspace restoration.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
				G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
				lw->options.workspace = gdk_x11_surface_get_desktop(surface);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
				G_GNUC_END_IGNORE_DEPRECATIONS
#endif
				}
			}
		}
#endif
}

void save_layout(LayoutWindow *lw)
{
	if (g_str_has_prefix(lw->options.id, "lw")) return;

	g_autofree gchar *xml_name = g_strdup_printf("%s.xml", lw->options.id);
	g_autofree gchar *path = g_build_filename(get_window_layouts_dir(), xml_name, NULL);

	save_config_to_file(path, options, lw);
}

void layout_close(LayoutWindow *lw)
{
	if (layout_window_count() > 1)
		{
		if (!layout_confirm_collection_leave(lw, [lw]() { layout_close(lw); }, FALSE)) return;
		save_layout(lw);
		layout_free(lw);
		}
	else
		{
		exit_program();
		}
}

void layout_free(LayoutWindow *lw)
{
	gint i;
	if (!lw) return;
	g_clear_handle_id(&lw->views_idle_id, g_source_remove);
	vd_pop_menu_close(lw->vd);
	vf_pop_menu_close(lw->vf);

	layout_window_list.erase(std::remove(layout_window_list.begin(), layout_window_list.end(), lw),
	                         layout_window_list.end());
	if (current_lw == lw) current_lw = nullptr;

	if (lw->exif_window) g_signal_handlers_disconnect_matched(G_OBJECT(lw->exif_window), G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, lw);

	layout_bars_close(lw);

	if (lw->menu_bar) g_object_unref(lw->menu_bar);
	if (lw->menu_bar_scrolled) g_object_unref(lw->menu_bar_scrolled);
	if (lw->scrolled_window) g_object_unref(lw->scrolled_window);
	if (lw->utility_box) g_object_unref(lw->utility_box);

	for (i = 0; i < TOOLBAR_COUNT; i++)
		{
		if (lw->toolbar[i]) g_object_unref(lw->toolbar[i]);
		}

	if (lw->tools)
		{
		gtk_widget_insert_action_group(lw->tools, "win", nullptr);
		gtk_window_destroy(GTK_WINDOW(lw->tools));
		lw->tools = nullptr;
		}
	g_object_set_data(G_OBJECT(lw->window), "layout-window", nullptr);
	layout_stop_restoring_dividers(lw);
	g_clear_weak_pointer(&lw->folder_pane);
	g_clear_weak_pointer(&lw->shortcuts);
	gtk_window_destroy(GTK_WINDOW(lw->window));

	if (lw->split_image_sizegroup) g_object_unref(lw->split_image_sizegroup);

	file_data_unregister_notify_func(layout_image_notify_cb, lw);

	if (lw->dir_fd)
		{
		file_data_unregister_real_time_monitor(lw->dir_fd);
		file_data_unref(lw->dir_fd);
		}

	free_layout_options_content(lw->options);
	g_free(lw);
}

static gboolean layout_delete_cb(GtkWidget *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	layout_close(lw);
	return TRUE;
}

static void layout_window_state_changed_cb(GObject *object, GParamSpec *, gpointer)
{
	auto *lw = static_cast<LayoutWindow *>(g_object_get_data(object, "layout-window"));
	if (!lw) return;
	auto *surface = gtk_native_get_surface(GTK_NATIVE(object));
	if (!GDK_IS_TOPLEVEL(surface)) return;

	// Read the combined surface state: GTK may notify the two window properties
	// separately when entering fullscreen. Keep the last non-fullscreen state.
	const auto state = gdk_toplevel_get_state(GDK_TOPLEVEL(surface));
	const gboolean fullscreen = (state & GDK_TOPLEVEL_STATE_FULLSCREEN) != 0;
	const gboolean maximized = (state & GDK_TOPLEVEL_STATE_MAXIMIZED) != 0;
	const gboolean was_fullscreen = lw->main_window_was_fullscreen;
	lw->main_window_was_fullscreen = fullscreen;
	if (!fullscreen)
		{
		// A window restored directly into fullscreen may have no maximized state
		// underneath it in the compositor. Reapply the remembered normal state.
		if (was_fullscreen && maximized != lw->main_window_was_maximized)
			{
			if (lw->main_window_was_maximized) gtk_window_maximize(GTK_WINDOW(object));
			else gtk_window_unmaximize(GTK_WINDOW(object));
			return;
			}
		lw->main_window_was_maximized = maximized;
		}
}

static void layout_stop_restoring_dividers(LayoutWindow *lw)
{
	if (lw->restore_dividers_id && lw->restore_dividers_surface) g_signal_handler_disconnect(lw->restore_dividers_surface, lw->restore_dividers_id);
	lw->restore_dividers_id = 0;
	g_clear_weak_pointer(&lw->restore_dividers_surface);
}

/**
 * @brief Applies the divider ratios of the restored placement when the panes change size.
 *
 * Runs after GTK has allocated the window. A position set here is
 * allocated again in the same frame. Panes scale their dividers when they
 * are resized, but clamp them to the sizes of their children, which loses
 * the proportions while the window settles from its initial size to its
 * restored one. A divider that moved while its pane kept its size was
 * moved by the user, whose positions are then kept instead.
 */
static void layout_window_restore_dividers_cb(GdkSurface *, gint, gint, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	gboolean moved = FALSE;

	for (gint divider = 0; divider < LAYOUT_RESTORED_DIVIDERS; divider++)
		{
		GtkWidget *paned = layout_divider_paned(lw, divider);
		const gdouble ratio = layout_divider_ratio(lw->restore_placement, divider);
		const gint size = paned ? paned_get_size(paned) : 0;
		if (ratio < 0.0 || size <= 0) continue;

		LayoutRestoredDivider &restored = lw->restore_dividers[divider];
		const gint position = gtk_paned_get_position(GTK_PANED(paned));
		if (size == restored.size)
			{
			moved = moved || position != restored.position;
			continue;
			}

		restored.size = size;
		restored.position = paned_position_for_ratio(paned, ratio, size);
		if (restored.position != position) gtk_paned_set_position(GTK_PANED(paned), restored.position);
		}

	if (moved) layout_stop_restoring_dividers(lw);
}

void layout_restore_dividers(LayoutWindow *lw)
{
	layout_stop_restoring_dividers(lw);

	gboolean restore = FALSE;
	for (gint divider = 0; divider < LAYOUT_RESTORED_DIVIDERS; divider++)
		{
		restore = restore || layout_divider_ratio(lw->restore_placement, divider) >= 0.0;
		lw->restore_dividers[divider] = {};
		}

	GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(lw->window));
	if (!restore || !surface) return;

	g_set_weak_pointer(&lw->restore_dividers_surface, surface);
	lw->restore_dividers_id = g_signal_connect_after(surface, "layout", G_CALLBACK(layout_window_restore_dividers_cb), lw);
	gtk_widget_queue_allocate(lw->window);
}

/**
 * @brief Moves a main window to its placement, then restores its maximized and fullscreen state.
 *
 * Positions can only be set once the window has a native surface, and a
 * window is maximized or made fullscreen on the monitor it is on, so both wait
 * until the window has been moved.
 */
static void layout_window_restore_placement_cb(GtkWidget *widget, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	const WindowPlacement &placement = lw->restore_placement;

	g_signal_handlers_disconnect_by_func(widget, reinterpret_cast<gpointer>(layout_window_restore_placement_cb), data);

	window_position_set(GTK_WINDOW(widget), placement.monitor, placement.rect.x, placement.rect.y);

	if (placement.maximized) gtk_window_maximize(GTK_WINDOW(widget));
	if (lw->options.main_window.fullscreen) gtk_window_fullscreen(GTK_WINDOW(widget));

	layout_restore_dividers(lw);
}

static gboolean move_window_to_workspace_cb(gpointer data)
{
#ifdef GDK_WINDOWING_X11
	auto lw = static_cast<LayoutWindow *>(data);

	if (options->save_window_workspace)
		{
		GdkDisplay *display = gdk_display_get_default();
		if (GDK_IS_X11_DISPLAY(display))
			{
			if (lw->options.workspace != -1)
				{
				GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(lw->window));
				if (surface)
					{
					// GTK has no replacement for X11 workspace restoration.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
					G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
					gdk_x11_surface_move_to_desktop(surface, lw->options.workspace);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
					G_GNUC_END_IGNORE_DEPRECATIONS
#endif
					}
				}
			}
		}
#endif
	return G_SOURCE_REMOVE;
}

static void layout_file_view_click_cb(GtkGestureClick *gesture, gint n_press, gdouble x, gdouble y, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	const guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
	const GdkModifierType state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));

	if (button != GDK_BUTTON_PRIMARY ||
	    n_press != 1 ||
	    (state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) ||
	    !lw->vf)
		{
		return;
		}

	GtkWidget *picked = gtk_widget_pick(widget, x, y, GTK_PICK_DEFAULT);
	for (GtkWidget *work = picked; work; work = gtk_widget_get_parent(work))
		{
		if (work == lw->vf->listview)
			{
			graphene_point_t window_point{static_cast<float>(x), static_cast<float>(y)};
			graphene_point_t file_point{};

			if (!gtk_widget_compute_point(widget, lw->vf->listview, &window_point, &file_point))
				{
				return;
				}

			FileData *fd = vf_find_data_by_coord(lw->vf, static_cast<gint>(file_point.x), static_cast<gint>(file_point.y), nullptr);
			if (fd)
				{
				gtk_widget_grab_focus(lw->vf->listview);
				vf_click_at_point(lw->vf, file_point.x, file_point.y, state);
				layout_image_set_fd(lw, fd);
				}

			return;
			}
		}
}

static LayoutWindow *layout_new(const LayoutOptions &lop)
{
	LayoutWindow *lw;

	DEBUG_LOG(DebugCategory::UI, 2, "layout_new: start"); // NOTRANSLATE: Diagnostic message.
	lw = g_new0(LayoutWindow, 1);

	copy_layout_options(lw->options, lop);

	layout_options_set_unique_id(lw->options);

	/* default layout */

	layout_config_parse(lw->options.style, lw->options.order,
	                    lw->dir_location, lw->file_location, lw->image_location);
	if (lw->options.dir_view_type > DIRVIEW_LAST) lw->options.dir_view_type = DIRVIEW_LIST;
	if (lw->options.file_view_type > FILEVIEW_LAST) lw->options.file_view_type = FILEVIEW_LIST;
	/* divider positions */

	g_autofree gchar *default_path = g_build_filename(get_rc_dir(), DEFAULT_WINDOW_LAYOUT, NULL);

	if (!options->save_window_positions)
		{
		if (!isfile(default_path))
			{
			lw->options.main_window.hdivider_pos = MAIN_WINDOW_DIV_HPOS;
			lw->options.main_window.vdivider_pos = MAIN_WINDOW_DIV_VPOS;
			lw->options.float_window.vdivider_pos = MAIN_WINDOW_DIV_VPOS;
			}
		}

	/* window */

	lw->window = window_new(GQ_APPNAME_LC, nullptr, nullptr);
	memory_guard_register(lw->window, "Slide show", [lw]() { layout_image_slideshow_stop(lw); }); // NOTRANSLATE: Operation diagnostic name.
	DEBUG_NAME(lw->window);
	g_object_set_data(G_OBJECT(lw->window), "layout-window", lw);

	GApplication *app = g_application_get_default();
	register_main_window_actions(GTK_APPLICATION(app), (lw));

	gtk_window_set_resizable(GTK_WINDOW(lw->window), TRUE);
	gtk_widget_set_margin_top(lw->window, 0);
	gtk_widget_set_margin_bottom(lw->window, 0);
	gtk_widget_set_margin_start(lw->window, 0);
	gtk_widget_set_margin_end(lw->window, 0);

	gtk_widget_set_size_request(lw->window, 32, 32);

	if (options->save_window_positions || isfile(default_path))
		{
		if (!options->save_window_fullscreen) lw->options.main_window.fullscreen = FALSE;

		const WindowPlacement *placement = options->save_window_monitor ? window_placements_choose(lw->options.main_window.placements, window_position_monitor_connected) : nullptr;
		if (placement)
			{
			lw->restore_placement = *placement;
			lw->options.main_window.rect.width = placement->rect.width;
			lw->options.main_window.rect.height = placement->rect.height;
			lw->options.main_window.maximized = placement->maximized;
			g_signal_connect(lw->window, "map", G_CALLBACK(layout_window_restore_placement_cb), lw);
			}

		gtk_window_set_default_size(GTK_WINDOW(lw->window), lw->options.main_window.rect.width, lw->options.main_window.rect.height);
		lw->main_window_was_maximized = lw->options.main_window.maximized;
		if (!placement && lw->options.main_window.maximized)
			{
			gtk_window_maximize(GTK_WINDOW(lw->window));
			}
		if (!placement && lw->options.main_window.fullscreen)
			{
			gtk_window_fullscreen(GTK_WINDOW(lw->window));
			}

		g_idle_add(move_window_to_workspace_cb, lw);
		}
	else
		{
		gtk_window_set_default_size(GTK_WINDOW(lw->window), MAINWINDOW_DEF_WIDTH, MAINWINDOW_DEF_HEIGHT);
		}

	g_signal_connect(lw->window, "notify::maximized", G_CALLBACK(layout_window_state_changed_cb), nullptr);
	g_signal_connect(lw->window, "notify::fullscreened", G_CALLBACK(layout_window_state_changed_cb), nullptr);

	g_signal_connect(lw->window, "close-request",
			 G_CALLBACK(layout_delete_cb), lw);

	GtkEventController *focus_controller = gtk_event_controller_focus_new();
	g_signal_connect(focus_controller, "enter",
			 G_CALLBACK(layout_set_current_cb), lw);
	gtk_widget_add_controller(lw->window, focus_controller);

	GtkGesture *file_view_click = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(file_view_click), 0);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(file_view_click), GTK_PHASE_CAPTURE);
	g_signal_connect(file_view_click, "pressed", G_CALLBACK(layout_file_view_click_cb), lw);
	gtk_widget_add_controller(lw->window, GTK_EVENT_CONTROLLER(file_view_click));

	layout_keyboard_init(lw, lw->window);

	lw->main_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	DEBUG_NAME(lw->main_box);
	gtk_window_set_child(GTK_WINDOW(lw->window), lw->main_box);

	layout_grid_setup(lw);
	layout_menu_new_window_update(lw);
	image_top_window_set_sync(lw->image, (lw->options.tools_float || lw->options.tools_hidden));

	layout_util_sync(lw);
	layout_status_update_all(lw);

	g_autoptr(GdkPixbuf) pixbuf = pixbuf_inline(PIXBUF_INLINE_LOGO);

	/** @FIXME the zoom value set here is the value, which is then copied again and again
	   in 'Leave Zoom at previous setting' mode. This is not ideal.  */
	image_change_pixbuf(lw->image, pixbuf, 0.0, FALSE);

	layout_tools_hide(lw, lw->options.tools_hidden);

	image_osd_set(lw->image, static_cast<OsdShowFlags>(lw->options.image_overlay.state));

	Histogram *histogram = image_osd_get_histogram(lw->image);
	if (histogram)
		{
		histogram->set_channel(lw->options.image_overlay.histogram_channel);
		histogram->set_mode(lw->options.image_overlay.histogram_mode);
		}

	layout_window_list.push_back(lw);

	/* Refer to the activate signal in main */
	if (layout_window_count() == 1)
		{
		gtk_widget_set_visible(lw->window, FALSE);
		}
	else
		{
		gtk_window_present(GTK_WINDOW(lw->window));
		}

	file_data_register_notify_func(layout_image_notify_cb, lw, NOTIFY_PRIORITY_LOW);

	DEBUG_LOG(DebugCategory::UI, 2, "layout_new: end"); // NOTRANSLATE: Diagnostic message.

	return lw;
}

static void layout_write_attributes(const LayoutOptions &lop, RcString &rc)
{
	WRITE_NL(); WRITE_CHAR(lop, id);

	WRITE_NL(); WRITE_INT(lop, style);
	WRITE_NL(); WRITE_CHAR(lop, order);
	WRITE_NL(); WRITE_UINT(lop, dir_view_type);
	WRITE_NL(); WRITE_UINT(lop, file_view_type);

	WRITE_NL(); WRITE_UINT(lop, file_view_list_sort.method);
	WRITE_NL(); WRITE_BOOL(lop, file_view_list_sort.ascending);
	WRITE_NL(); WRITE_BOOL(lop, file_view_list_sort.case_sensitive);

	WRITE_NL(); WRITE_UINT(lop, dir_view_list_sort.method);
	WRITE_NL(); WRITE_BOOL(lop, dir_view_list_sort.ascending);
	WRITE_NL(); WRITE_BOOL(lop, dir_view_list_sort.case_sensitive);
	WRITE_NL(); WRITE_BOOL(lop, show_marks);
	WRITE_NL(); WRITE_BOOL(lop, show_file_filter);
	WRITE_NL(); WRITE_BOOL(lop, show_thumbnails);
	WRITE_NL(); WRITE_BOOL(lop, show_directory_date);
	WRITE_NL(); WRITE_INT(lop, shortcuts_icon_size);
	WRITE_NL(); WRITE_BOOL(lop, shortcuts_grid);
	WRITE_NL(); WRITE_CHAR(lop, home_path);
	WRITE_NL(); WRITE_UINT(lop, startup_path);
	WRITE_SEPARATOR();

	WRITE_NL(); WRITE_INT_FULL("main_window.x", lop.main_window.rect.x);
	WRITE_NL(); WRITE_INT_FULL("main_window.y", lop.main_window.rect.y);
	WRITE_NL(); WRITE_INT_FULL("main_window.w", lop.main_window.rect.width);
	WRITE_NL(); WRITE_INT_FULL("main_window.h", lop.main_window.rect.height);
	WRITE_NL(); WRITE_BOOL(lop, main_window.maximized);
	WRITE_NL(); WRITE_BOOL(lop, main_window.fullscreen);
	WRITE_NL(); WRITE_CHAR_FULL("main_window.preferred_monitor", lop.main_window.placements.preferred);
	WRITE_NL(); WRITE_CHAR_FULL("main_window.placements", window_placements_to_string(lop.main_window.placements).c_str());
	WRITE_NL(); WRITE_INT(lop, main_window.hdivider_pos);
	WRITE_NL(); WRITE_INT(lop, main_window.vdivider_pos);
	WRITE_NL(); WRITE_INT(lop, sort_manager_width);
	WRITE_NL(); WRITE_INT(lop, workspace);
	WRITE_SEPARATOR();

	WRITE_NL(); WRITE_INT(lop, folder_window.vdivider_pos);
	WRITE_SEPARATOR();
	WRITE_NL(); WRITE_INT(lop, file_view_list.vdivider_pos);
	WRITE_SEPARATOR();

	WRITE_NL(); WRITE_INT_FULL("float_window.x", lop.float_window.rect.x);
	WRITE_NL(); WRITE_INT_FULL("float_window.y", lop.float_window.rect.y);
	WRITE_NL(); WRITE_INT_FULL("float_window.w", lop.float_window.rect.width);
	WRITE_NL(); WRITE_INT_FULL("float_window.h", lop.float_window.rect.height);
	WRITE_NL(); WRITE_INT(lop, float_window.vdivider_pos);
	WRITE_SEPARATOR();

	WRITE_NL(); WRITE_BOOL(lop, tools_float);
	WRITE_NL(); WRITE_BOOL(lop, tools_hidden);
	WRITE_SEPARATOR();

	WRITE_NL(); WRITE_BOOL(lop, show_info_pixel);
	WRITE_NL(); WRITE_BOOL(lop, ignore_alpha);
	WRITE_SEPARATOR();

	WRITE_NL(); WRITE_BOOL(lop, bars_state.info);
	WRITE_NL(); WRITE_BOOL(lop, bars_state.sort);
	WRITE_NL(); WRITE_BOOL(lop, bars_state.tools_float);
	WRITE_NL(); WRITE_BOOL(lop, bars_state.tools_hidden);
	WRITE_NL(); WRITE_BOOL(lop, bars_state.hidden);
	WRITE_SEPARATOR();

	WRITE_NL(); WRITE_UINT(lop, image_overlay.state);
	WRITE_NL(); WRITE_INT(lop, image_overlay.histogram_channel);
	WRITE_NL(); WRITE_INT(lop, image_overlay.histogram_mode);

	WRITE_NL(); WRITE_INT(lop, log_window.x);
	WRITE_NL(); WRITE_INT(lop, log_window.y);
	WRITE_NL(); WRITE_INT(lop, log_window.width);
	WRITE_NL(); WRITE_INT(lop, log_window.height);

	WRITE_NL(); WRITE_INT_FULL("preferences_window.x", lop.preferences_window.rect.x);
	WRITE_NL(); WRITE_INT_FULL("preferences_window.y", lop.preferences_window.rect.y);
	WRITE_NL(); WRITE_INT_FULL("preferences_window.w", lop.preferences_window.rect.width);
	WRITE_NL(); WRITE_INT_FULL("preferences_window.h", lop.preferences_window.rect.height);
	WRITE_NL(); WRITE_INT(lop, preferences_window.page_number);

	WRITE_NL(); WRITE_INT(lop, search_window.x);
	WRITE_NL(); WRITE_INT(lop, search_window.y);
	WRITE_NL(); WRITE_INT_FULL("search_window.w", lop.search_window.width);
	WRITE_NL(); WRITE_INT_FULL("search_window.h", lop.search_window.height);

	WRITE_NL(); WRITE_INT_FULL("dupe_window.x", lop.dupe_window.rect.x);
	WRITE_NL(); WRITE_INT_FULL("dupe_window.y", lop.dupe_window.rect.y);
	WRITE_NL(); WRITE_INT_FULL("dupe_window.w", lop.dupe_window.rect.width);
	WRITE_NL(); WRITE_INT_FULL("dupe_window.h", lop.dupe_window.rect.height);
	WRITE_NL(); WRITE_INT(lop, dupe_window.vdivider_pos);

	WRITE_NL(); WRITE_INT(lop, advanced_exif_window.x);
	WRITE_NL(); WRITE_INT(lop, advanced_exif_window.y);
	WRITE_NL(); WRITE_INT_FULL("advanced_exif_window.w", lop.advanced_exif_window.width);
	WRITE_NL(); WRITE_INT_FULL("advanced_exif_window.h", lop.advanced_exif_window.height);
	WRITE_SEPARATOR();

	WRITE_NL(); WRITE_BOOL(lop, animate);
}


void layout_write_config(LayoutWindow *lw, RcString &rc)
{
	layout_sync_options_with_current_state(lw);
	WRITE_NL(); WRITE_STRING("<layout");
	rc.indent++;
	layout_write_attributes(lw->options, rc);
	rc.indent--;
	WRITE_STRING(">");

	rc.indent++;
	bar_sort_write_config(lw->bar_sort, rc);
	bar_write_config(lw->bar, rc);
	rc.indent--;

	WRITE_SEPARATOR();
	rc.indent++;
	generic_dialog_windows_write_config(rc);
	rc.indent--;

	WRITE_SEPARATOR();
	rc.indent++;
	layout_toolbar_write_config(lw, TOOLBAR_MAIN, rc);
	layout_toolbar_write_config(lw, TOOLBAR_STATUS, rc);
	rc.indent--;

	WRITE_NL(); WRITE_STRING("</layout>");
}

static gchar *layout_config_startup_path(const LayoutOptions &lop)
{
	switch (lop.startup_path)
		{
		case STARTUP_PATH_LAST:
			{
			return history_list_get_last_directory();
			}
		case STARTUP_PATH_HOME:
			return (lop.home_path && isdir(lop.home_path)) ? g_strdup(lop.home_path) : g_strdup(homedir());
		default:
			return get_current_dir();
		}
}

LayoutWindow *layout_new_from_config(const gchar **attribute_names, const gchar **attribute_values, gboolean use_commandline)
{
	LayoutOptions lop = init_layout_options(attribute_names, attribute_values);

	g_autofree gchar *path = layout_config_startup_path(lop);

	/* If multiple windows are specified in the config. file,
	 * use the command line options only in the main window.
	 */
	static bool first_found = false;
	if (use_commandline && !first_found)
		{
		first_found = true;

		if (isdir(path))
			{
			g_autofree gchar *last_image = get_recent_viewed_folder_image(path);
			if (last_image)
				{
				std::swap(path, last_image);
				}
			}
		}

	LayoutWindow *lw = layout_new(lop);
	layout_sort_set_files(lw, lw->options.file_view_list_sort);

	layout_set_path(lw, path);

	free_layout_options_content(lop);
	return lw;
}

void layout_update_from_config(LayoutWindow *lw, const gchar **attribute_names, const gchar **attribute_values)
{
	if (!layout_valid(&lw)) return;

	/* Sidebar fragments contain only a layout id. Preserve omitted options. */
	LayoutOptions lop{};
	copy_layout_options(lop, lw->options);
	if (attribute_names) layout_load_attributes(lop, attribute_names, attribute_values);

	layout_apply_options(lw, lop);

	free_layout_options_content(lop);
}

LayoutWindow *layout_new_from_default()
{
	LayoutWindow *lw;

	// Capture the originating folder before creating a window changes focus.
	// With no existing window, retain the configured startup directory.
	g_autofree gchar *current_path = g_strdup(layout_get_path(get_current_layout()));

	g_autofree gchar *default_path = g_build_filename(get_rc_dir(), DEFAULT_WINDOW_LAYOUT, NULL);
	if (isfile(default_path) && load_config_from_file(default_path, TRUE))
		{
		lw = layout_window_list.back();
		}
	else
		{
		lw = layout_new_from_config(nullptr, nullptr, TRUE);
		}

	g_autofree gchar *id_tmp = layout_get_unique_id();
	std::swap(lw->options.id, id_tmp);
	if (current_path) layout_set_path(lw, current_path);

	return lw;
}

gboolean layout_focus_files(LayoutWindow *lw)
{
	if (!lw || !lw->vf) return FALSE;
	return gtk_widget_grab_focus(lw->vf->listview);
}

void layout_open_archive(const FileData *fd)
{
	g_autofree gchar *dest_dir = open_archive(fd);
	if (!dest_dir)
		{
		warning_dialog(_("Cannot open archive file"), _("See the Log Window"), GQ_ICON_DIALOG_WARNING, nullptr);
		return;
		}

	LayoutWindow *lw_new = layout_new_from_default();
	layout_set_path(lw_new, dest_dir);
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
