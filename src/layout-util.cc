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

#include "layout-util.h"

#include <dirent.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <gio/gio.h>
#include <glib-object.h>

#include <config.h>

#if HAVE_LUA
#include "glua.h"
#endif

#include "accelerators.h"
#include "actions.h"
#include "advanced-exif.h"
#include "bar-keywords.h"
#include "bar-sort.h"
#include "bar.h"
#include "cache-maint.h"
#include "clipboard-image.h"
#include "collect-io.h"
#include "collect.h"
#include "color-man.h"
#include "desktop-file.h"
#include "diagnostic-report.h"
#include "dupe.h"
#include "editors.h"
#include "filedata.h"
#include "filefilter.h"
#include "fullscreen.h"
#include "histogram.h"
#include "history-list.h"
#include "image-crop.h"
#include "image-overlay.h"
#include "image.h"
#include "img-view.h"
#include "intl.h"
#include "keyboard-shortcuts.h"
#include "layout-image.h"
#include "layout.h"
#include "logwindow.h"
#include "main-defines.h"
#include "main.h"
#include "metadata-template.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "pan-view.h"
#include "pixbuf-renderer.h"
#include "pixbuf-util.h"
#include "preferences.h"
#include "print.h"
#include "rcfile.h"
#include "search-and-run.h"
#include "search.h"
#include "slideshow.h"
#include "toolbar.h"
#include "ui-file-chooser.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-tabcomp.h"
#include "ui-utildlg.h"
#include "utilops.h"
#include "view-dir.h"
#include "view-file.h"
#include "view-file/view-file-list.h"
#include "window.h"

namespace
{

struct WindowNames
{
	gchar *name;
	gchar *path;
};

void window_names_free(WindowNames *wn)
{
	if (!wn) return;

	g_free(wn->name);
	g_free(wn->path);
	g_free(wn);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WindowNames, window_names_free)

struct LayoutEditors
{
	guint reload_idle_id = 0;
	GTask *discovery_task = nullptr;
	EditorDesktopFiles desktop_files;
	std::size_t next_file = 0;
} layout_editors;

struct EditorDiscovery
{
	std::vector<std::string> directories = editor_get_desktop_dirs();
	std::promise<EditorDesktopFiles> result;
	std::future<EditorDesktopFiles> ready = result.get_future();
};

/**
 * @brief Checks if event key is mapped to Help
 * @param event
 * @returns
 *
 * Used to check if the user has re-mapped the Help key
 * in Preferences/Keyboard
 *
 * Note: help_key.accel_mods and state
 * differ in the higher bits
 */

} // namespace

gboolean is_help_key(guint keyval, GdkModifierType state)
{
	auto *app = GTK_APPLICATION(g_application_get_default());
	if (!app) return FALSE;

	const auto modifiers = static_cast<GdkModifierType>(state & gtk_accelerator_get_default_mod_mask());
	g_autofree gchar *accelerator = gtk_accelerator_name(keyval, modifiers);
	g_auto(GStrv) actions = gtk_application_get_actions_for_accel(app, accelerator);

	return g_strv_contains(const_cast<const gchar * const *>(actions), "app.help-contents");
}

static gboolean layout_bar_enabled(LayoutWindow *lw);
static gboolean layout_bar_sort_enabled(LayoutWindow *lw);
static void layout_bars_hide_toggle(LayoutWindow *lw);
static void layout_util_sync_views(LayoutWindow *lw);
static void layout_search_and_run_window_new(LayoutWindow *lw);

/*
 *-----------------------------------------------------------------------------
 * keyboard handler
 *-----------------------------------------------------------------------------
 */

void keyboard_scroll_calc(gint &x, gint &y, GdkModifierType state, guint keyval, guint32 time)
{
	static gint delta = 0;
	static guint32 time_old = 0;
	static guint keyval_old = 0;

	if (state & GDK_SHIFT_MASK)
		{
		x *= 3;
		y *= 3;
		}

	if (state & GDK_CONTROL_MASK)
		{
		if (x < 0) x = G_MININT / 2;
		if (x > 0) x = G_MAXINT / 2;
		if (y < 0) y = G_MININT / 2;
		if (y > 0) y = G_MAXINT / 2;

		return;
		}

	if (options->progressive_key_scrolling)
		{
		guint32 time_diff = time - time_old;

		/* key pressed within 125 ms? */
		if (time_diff > 125 || keyval != keyval_old)
			{
			delta = 0;
			}

		time_old = time;
		keyval_old = keyval;

		delta += 2;
		}
	else
		{
		delta = 8;
		}

	x *= delta * options->keyboard_scroll_step;
	y *= delta * options->keyboard_scroll_step;
}

static void layout_hamburger_menu_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	layout_hamburger_menu_toggle(static_cast<LayoutWindow *>(data));
}

template<int x_step, int y_step, GdkModifierType modifiers>
static void layout_pan_action_cb(GSimpleAction *action, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	gint x = x_step;
	gint y = y_step;
	keyboard_scroll_calc(x, y, modifiers, g_str_hash(g_action_get_name(G_ACTION(action))),
	                     static_cast<guint32>(g_get_monotonic_time() / 1000));
	layout_image_scroll(lw, x, y, modifiers & GDK_SHIFT_MASK);
}

static gboolean layout_key_press_common(GtkWidget *widget, guint keyval, GdkModifierType state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	if (keyval == GDK_KEY_Escape && !(state & gtk_accelerator_get_default_mod_mask()))
		layout_image_selection_clear(lw);

	GtkRoot *root = gtk_widget_get_root(widget);
	GtkWidget *focus = root ? gtk_root_get_focus(root) : nullptr;
	if (lw->path_entry && focus &&
	    (focus == lw->path_entry || gtk_widget_is_ancestor(focus, lw->path_entry)))
		{
		if (keyval == GDK_KEY_Escape && !(state & gtk_accelerator_get_default_mod_mask()))
			{
			if (lw->dir_fd) entry_set_text(GTK_ENTRY(lw->path_entry), lw->dir_fd->path);
			if (lw->vf) gtk_widget_grab_focus(lw->vf->listview);
			return TRUE;
			}

		}

	if (lw->vf->file_filter.entry)
		{
		if (gtk_widget_has_focus(lw->vf->file_filter.entry))
			{
			return FALSE;
			}
		}

	return FALSE;
}

static gboolean layout_key_press_cb(GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, gpointer data)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	(void)keycode;
	return layout_key_press_common(widget, keyval, state, data);
}

static gboolean layout_image_shortcut_cb(GtkEventControllerKey *controller, guint keyval, guint, GdkModifierType state, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	auto *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	// Focus navigation must also work while the address bar is editing text.
	if (action_matches_shortcut("win.main-win-focus-image", keyval, state) &&
	    !focused_context_shortcut_matches(widget, keyval, state))
		return gtk_widget_activate_action(lw->window, "win.main-win-focus-image", nullptr);
	auto *root = gtk_widget_get_root(widget);
	auto *focus = root ? gtk_root_get_focus(root) : nullptr;
	auto *image = lw->full_screen && widget == lw->full_screen->window ? lw->full_screen->imd : lw->image;
	// Popovers and controls embedded in the image pane keep their own keys.
	if (image && ((focus && (focus == image->pr || focus == image->frame || focus == image->view || focus == image->widget)) ||
	              (!focus && lw->full_screen && widget == lw->full_screen->window)))
		return activate_context_shortcut(lw->window, get_main_actions(), keyval, state);
	return FALSE;
}

static gboolean layout_rectangle_key_press_cb(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state, gpointer data)
{
	if (!options->draw_rectangle || keyval != GDK_KEY_Escape || (state & gtk_accelerator_get_default_mod_mask())) return FALSE;

	auto *lw = static_cast<LayoutWindow *>(data);
	layout_image_selection_clear(lw);
	g_action_group_change_action_state(G_ACTION_GROUP(lw->window), "main-win-draw-rectangle", g_variant_new_boolean(FALSE));
	return TRUE;
}

void layout_keyboard_init(LayoutWindow *lw, GtkWidget *window)
{
	register_context_shortcuts(GTK_APPLICATION(g_application_get_default()), window, get_main_actions());
	auto *rectangle_controller = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(rectangle_controller, GTK_PHASE_CAPTURE);
	g_signal_connect(rectangle_controller, "key-pressed", G_CALLBACK(layout_rectangle_key_press_cb), lw);
	gtk_widget_add_controller(window, rectangle_controller);

	auto *pan_controller = gtk_event_controller_key_new();
	gtk_event_controller_set_name(pan_controller, "image-panning-shortcuts");
	gtk_event_controller_set_propagation_phase(pan_controller, GTK_PHASE_CAPTURE);
	g_signal_connect(pan_controller, "key-pressed", G_CALLBACK(layout_image_shortcut_cb), lw);
	gtk_widget_add_controller(window, pan_controller);

	GtkEventController *controller = gtk_event_controller_key_new();
	g_signal_connect(controller, "key-pressed", G_CALLBACK(layout_key_press_cb), lw);
	gtk_widget_add_controller(window, controller);
}

bool layout_handle_user_defined_mouse_buttons(LayoutWindow *lw, guint button)
{
	enum MouseButton
		{
		MOUSE_BUTTON_8 = 8,
		MOUSE_BUTTON_9 = 9
		};

	const auto handle_button = [lw](const gchar *action_name)
		{
		if (!action_name) return false;

		if (g_strstr_len(action_name, -1, ".desktop") != nullptr)
			{
			file_util_start_editor_from_filelist(action_name, layout_selection_list(lw), lw->vf && lw->vf->collection ? nullptr : layout_get_path(lw), lw->window);
			}
		else
			{
			const gchar *window_action_name = g_str_has_prefix(action_name, "win.") ? action_name + 4 : action_name;
			GAction *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), window_action_name);
			if (action)
				{
				g_action_activate(action, nullptr);
				}
			}

		return true;
		};

	switch (button)
		{
		case MOUSE_BUTTON_8:
			return handle_button(options->mouse_button_8);
		case MOUSE_BUTTON_9:
			return handle_button(options->mouse_button_9);
		default:
			return false;
		}
}

/*
 *-----------------------------------------------------------------------------
 * menu callbacks
 *-----------------------------------------------------------------------------
 */


static GtkWidget *layout_window(LayoutWindow *lw)
{
	return lw->full_screen ? lw->full_screen->window : lw->window;
}

static void layout_exit_fullscreen(LayoutWindow *lw)
{
	if (!lw) return;
	if (!lw->full_screen) return;
	layout_image_full_screen_stop(lw);
}

static void clear_marks_cancel_cb(GenericDialog *gd, gpointer)
{
	generic_dialog_close(gd);
}

static void clear_marks_help_cb(GenericDialog *, gpointer)
{
	help_window_show("GuideMainWindowMenus.html"); // NOTRANSLATE: Documentation filename.
}

static void layout_menu_clear_marks_ok_cb(GenericDialog *gd, gpointer)
{
	marks_clear_all();
	generic_dialog_close(gd);
}

static void layout_menu_clear_marks_cb(GSimpleAction *, GVariant *, gpointer)
{
	GenericDialog *gd;

	gd = generic_dialog_new(_("Clear Marks"),
				"marks_clear", nullptr, FALSE, clear_marks_cancel_cb, nullptr);
	generic_dialog_add_message(gd, GQ_ICON_DIALOG_QUESTION, _("Clear all marks?"), _("This will clear all marks for all images,\nincluding those linked to keywords"), TRUE);
	generic_dialog_add_button(gd, GQ_ICON_OK, "OK", layout_menu_clear_marks_ok_cb, TRUE);
	generic_dialog_add_button(gd, GQ_ICON_HELP, _("Help"),
				clear_marks_help_cb, FALSE);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void layout_menu_new_collection_cb(GSimpleAction *, GVariant *, gpointer)
{
	LayoutWindow *lw = layout_new_from_default();
	g_autoptr(CollectionData) collection = collection_new(nullptr);
	collection->changed = TRUE;
	layout_set_collection(lw, collection);
}

static void layout_menu_search_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	search_new(lw->dir_fd, layout_image_get_fd(lw));
}

static void layout_menu_dupes_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	dupe_window_new();
}

static void layout_menu_pan_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	pan_window_new(lw->dir_fd);
}

static void layout_menu_print_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	print_window_new(layout_selection_list(lw), layout_window(lw));
}

static void layout_menu_dir_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	if (lw->vd && (!lw->vf || !lw->vf->collection)) vd_new_folder(lw->vd, lw->dir_fd);
}

static void layout_menu_new_collection_here_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto *lw = get_current_layout();
	if (lw->vd && (!lw->vf || !lw->vf->collection)) vd_new_collection(lw->vd, lw->dir_fd);
}

static void layout_menu_copy_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();


		file_util_copy(nullptr, layout_selection_list(lw), nullptr, layout_window(lw));
}

template<gboolean quoted>
static void layout_menu_copy_path_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();

	file_util_path_list_to_clipboard(layout_selection_list(lw), quoted, ClipboardAction::COPY);
}

static void layout_menu_save_clipboard_image_cb(GSimpleAction *, GVariant *, gpointer data)
{
	clipboard_image_dialog_show(static_cast<LayoutWindow *>(data));
}

static void layout_menu_copy_image_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	ImageWindow *imd = lw->image;

	GdkPixbuf *pixbuf;
	pixbuf = image_get_pixbuf(imd);
	if (!pixbuf) return;

	GdkDisplay *display = gdk_display_get_default();
	if (!display)
		{
		return;
		}

	GdkClipboard *clipboard = gdk_display_get_clipboard(display);
	if (!clipboard)
		{
		return;
		}

	GdkTexture *texture = pixbuf_to_texture(pixbuf);
	gdk_clipboard_set_texture(clipboard, texture);
	g_object_unref(texture);
}

static void layout_menu_cut_path_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	file_util_path_list_to_clipboard(layout_selection_list(lw), FALSE, ClipboardAction::CUT);
}

static void layout_menu_move_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

		file_util_move(nullptr, layout_selection_list(lw), nullptr, layout_window(lw));
}

static void layout_menu_rename_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto *lw = get_current_layout();
	g_autoptr(FileDataList) list = layout_selection_list(lw);
	if (list && !list->next && vflist_rename_in_place(lw->vf, static_cast<FileData *>(list->data))) return;

	file_util_rename(nullptr, g_steal_pointer(&list), layout_window(lw));
}

template<gboolean safe_delete>
static void layout_menu_delete_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto *lw = get_current_layout();
	if (!lw) return;

	g_autoptr(FileDataList) list = layout_image_selection_list(lw);
	const gboolean pane_selection = list != nullptr;
	if (pane_selection)
		{
		layout_image_selection_clear(lw);
		}
	else
		{
		if (lw->vf && lw->vf->refresh_idle_id)
			{
			/* Key repeat can arrive before the refresh queued by the last deletion. */
			vf_refresh_idle_cancel(lw->vf);
			vf_refresh(lw->vf);
			}
		list = layout_selection_list(lw);
		}

	file_util_delete(nullptr, g_steal_pointer(&list), layout_window(lw), safe_delete, pane_selection);
}

template<gboolean disable>
static void layout_menu_disable_grouping_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();

	file_data_disable_grouping_list(layout_selection_list(lw), disable);
}

void layout_menu_close_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	layout_close(lw);
}

static void layout_menu_context_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	layout_image_menu_popup(lw);
}

static void layout_menu_exit_cb(GSimpleAction *, GVariant *, gpointer)
{
	exit_program();
}

template<AlterType type>
static void layout_menu_alter_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_image_alter_orientation(lw, type);
}

template<int rating>
static void layout_menu_rating_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();

	layout_image_rating(lw, std::to_string(rating).c_str());
}

static void layout_menu_alter_desaturate_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const gboolean desaturate = g_variant_get_boolean(state);

	layout_image_set_desaturate(lw, desaturate);
	g_simple_action_set_state(action, state);
}

static void layout_menu_alter_ignore_alpha_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	auto lw = get_current_layout();
	const gboolean ignore_alpha = g_variant_get_boolean(state);

	if (lw->options.ignore_alpha != ignore_alpha)
		{
		layout_image_set_ignore_alpha(lw, ignore_alpha);
		}

	g_simple_action_set_state(action, g_variant_new_boolean(lw->options.ignore_alpha));
}

static void layout_menu_exif_rotate_cb(GSimpleAction *action, GVariant *value, gpointer)
{
	auto lw = get_current_layout();

	gboolean active = g_variant_get_boolean(value);
	g_simple_action_set_state(G_SIMPLE_ACTION(action), value);

	options->image.exif_rotate_enable = active;
	layout_image_reset_orientation(lw);
}

static void layout_menu_select_rectangle_cb(GSimpleAction *action, GVariant *value, gpointer)
{
	gboolean active = g_variant_get_boolean(value);
	g_simple_action_set_state(G_SIMPLE_ACTION(action), value);

	options->draw_rectangle = active;
	auto *lw = get_current_layout();
	image_select_rectangle(lw ? lw->image : nullptr, active);
}

static void layout_menu_split_pane_sync_cb(GSimpleAction *action, GVariant *, gpointer       data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	GVariant *state = g_action_get_state(G_ACTION(action));
	gboolean active = !g_variant_get_boolean(state);
	g_variant_unref(state);

	g_simple_action_set_state(action, g_variant_new_boolean(active));

	lw->options.split_pane_sync = active;
}

static void layout_menu_select_overunderexposed_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	auto lw = get_current_layout();
	const gboolean enabled = g_variant_get_boolean(state);

	layout_image_set_overunderexposed(lw, enabled);
	g_simple_action_set_state(action, g_variant_new_boolean(options->overunderexposed));
}

template<bool keep_date>
static void layout_menu_write_rotate_cb(GSimpleAction  *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	if (!layout_valid(&lw)) return;
	if (!lw || !lw->vf) return;

	const char *keep_date_arg = keep_date ? "-t" : "";

	vf_selection_foreach(lw->vf, [keep_date_arg](FileData *fd_n)
	{
		g_autofree gchar *command = g_strdup_printf("%s/geeqie-rotate -r %d %s \"%s\"",
		                                            gq_bindir, fd_n->user_orientation, keep_date_arg, fd_n->path);
		int cmdstatus = runcmd(command);
#ifdef _WIN32
		gint run_result = cmdstatus;
#else
		gint run_result = WEXITSTATUS(cmdstatus);
#endif
		if (!run_result)
			{
			fd_n->user_orientation = 0;
			}
		else
			{
			g_autoptr(GString) message = g_string_new(_("Operation failed:\n"));

			if (run_result == 1)
				message = g_string_append(message, _("No file extension\n"));
			else if (run_result == 4)
				message = g_string_append(message, _("Operation not supported for filetype\n"));
			else if (run_result == 5)
				message = g_string_append(message, _("File is not writable\n"));
			else if (run_result == 6)
				message = g_string_append(message, _("Exiftran error\n"));
			else if (run_result == 7)
				message = g_string_append(message, _("Mogrify error\n"));

			message = g_string_append(message, fd_n->name);

			GenericDialog *gd = generic_dialog_new(_("Image orientation"), "image_orientation", nullptr, TRUE, nullptr, nullptr);
			generic_dialog_add_message(gd, GQ_ICON_DIALOG_ERROR, _("Image orientation"), message->str, TRUE);
			generic_dialog_add_button(gd, GQ_ICON_OK, "OK", nullptr, TRUE);

			gtk_window_present(GTK_WINDOW(gd->dialog));
			}
	});
}

static void layout_menu_config_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();


	layout_exit_fullscreen(lw);
	show_config_window(lw);
}

static void layout_menu_editors_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	show_editor_list_window();
}

static void layout_menu_layout_config_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	layout_show_config_window(lw);
}

static void layout_menu_remove_thumb_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	cache_manager_show();
}

template<gboolean connect_zoom>
static void layout_menu_zoom_in_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();

	layout_image_zoom_adjust(lw, get_zoom_increment(), connect_zoom);
}

template<gboolean connect_zoom>
static void layout_menu_zoom_out_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();

	layout_image_zoom_adjust(lw, -get_zoom_increment(), connect_zoom);
}

template<int value, gboolean connect_zoom>
static void layout_menu_zoom_set_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();

	layout_image_zoom_set(lw, value, connect_zoom);
}

template<gboolean vertical, gboolean connect_zoom>
static void layout_menu_zoom_fit_hv_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();

	layout_image_zoom_set_fill_geometry(lw, vertical, connect_zoom);
}

static void layout_menu_zoom_to_rectangle_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	const auto [x1, y1, x2, y2] = image_get_rectangle();

	auto *pr = reinterpret_cast<PixbufRenderer *>(lw->image->pr);

	gint image_width = x2 - x1;
	gint image_height = y2 - y1;

	gdouble zoom_width = static_cast<gdouble>(pr->vis_width) / image_width;
	gdouble zoom_height = static_cast<gdouble>(pr->vis_height) / image_height;

	const GdkRectangle rect = pr_coords_map_orientation_reverse(pr->orientation,
	                                                            {x1, y1, image_width, image_height},
	                                                            pr->image_width, pr->image_height);

	gint center_x = (rect.width / 2) + rect.x;
	gint center_y = (rect.height / 2) + rect.y;

	layout_image_zoom_set(lw, std::min(zoom_width, zoom_height), FALSE);
	image_scroll_to_point(lw->image, center_x, center_y, 0.5, 0.5);
}

static void layout_menu_split_cb(GSimpleAction *, GVariant *state, gpointer)
{
	auto lw = get_current_layout();
	ImageSplitMode mode;

	layout_exit_fullscreen(lw);

	const char *value = g_variant_get_string(state, nullptr);

	if (g_str_equal(value, "none"))
		mode = SPLIT_NONE;
	else if (g_str_equal(value, "vertical"))
		mode = SPLIT_VERT;
	else if (g_str_equal(value, "horizontal"))
		mode = SPLIT_HOR;
	else if (g_str_equal(value, "triple"))
		mode = SPLIT_TRIPLE;
	else if (g_str_equal(value, "quad"))
		mode = SPLIT_QUAD;
	else
		mode = SPLIT_NONE;

	layout_split_change(lw, mode);
}

static void layout_menu_thumb_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	auto lw = get_current_layout();
	bool enabled = g_variant_get_boolean(state);

	layout_thumb_set(lw, enabled);

	g_simple_action_set_state(action, state);
}

static void layout_menu_list_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	layout_exit_fullscreen(lw);

	const char *value = g_variant_get_string(state, nullptr);

	if (g_str_equal(value, "list"))
		{
		layout_views_set(lw, lw->options.dir_view_type, FILEVIEW_LIST);
		g_simple_action_set_state(G_SIMPLE_ACTION (action), g_variant_new_string("list"));

		}
	else
		{
		layout_views_set(lw, lw->options.dir_view_type, FILEVIEW_ICON);
		g_simple_action_set_state(G_SIMPLE_ACTION (action), g_variant_new_string("icons"));
		}
}

static void layout_menu_view_dir_as_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	if (!lw)
		{
		return;
		}

	layout_exit_fullscreen(lw);

	bool active = g_variant_get_boolean(state);

	if (active)
		{
		layout_views_set(lw, DIRVIEW_TREE, lw->options.file_view_type);
		}
	else
		{
		layout_views_set(lw, DIRVIEW_LIST, lw->options.file_view_type);
		}

	g_simple_action_set_state((action), state);
}

static void layout_menu_view_in_new_window_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);

		view_window_new(layout_image_get_fd(lw));
}

struct OpenWithData
{
	GAppInfo *application;
	GList *g_file_list;
	GtkWidget *app_chooser_dialog;
};

static void open_with_data_free(OpenWithData *open_with_data)
{
	if (!open_with_data) return;

	g_object_unref(open_with_data->application);
	g_object_unref(g_list_first(open_with_data->g_file_list)->data);
	g_list_free(open_with_data->g_file_list);
	gtk_window_destroy(GTK_WINDOW(open_with_data->app_chooser_dialog));
	g_free(open_with_data);
}

static void open_with_response_cb(GtkDialog *, gint response_id, gpointer data)
{
	auto open_with_data = static_cast<OpenWithData *>(data);

	if (response_id == GTK_RESPONSE_OK)
		{
		g_autoptr(GError) error = nullptr;
		g_app_info_launch(open_with_data->application, open_with_data->g_file_list, nullptr, &error);

		if (error)
			{
			log_printf("Error launching app: %s\n", error->message); // NOTRANSLATE: Diagnostic message.
			}
		}

	open_with_data_free(open_with_data);
}

static void open_with_close(GtkDialog *, gpointer data)
{
	auto open_with_data = static_cast<OpenWithData *>(data);

	open_with_data_free(open_with_data);
}

static void open_with_application_selected_cb(GtkAppChooserWidget *, GAppInfo *application, gpointer data)
{
	auto open_with_data = static_cast<OpenWithData *>(data);

	g_object_unref(open_with_data->application);

	open_with_data->application = g_app_info_dup(application);
}

static void open_with_application_activated_cb(GtkAppChooserWidget *, GAppInfo *application, gpointer data)
{
	auto open_with_data = static_cast<OpenWithData *>(data);

	g_autoptr(GError) error = nullptr;
	g_app_info_launch(application, open_with_data->g_file_list, nullptr, &error);

	if (error)
		{
		log_printf("Error launching app.: %s\n", error->message); // NOTRANSLATE: Diagnostic message.
		}

	open_with_data_free(open_with_data);
}

struct OpenWithPortalData
{
	GWeakRef parent;
	explicit OpenWithPortalData(GtkWidget *window) { g_weak_ref_init(&parent, window); }
	~OpenWithPortalData() { g_weak_ref_clear(&parent); }
};

static void open_with_portal_response_cb(GObject *source, GAsyncResult *result, gpointer data)
{
	std::unique_ptr<OpenWithPortalData> pending(static_cast<OpenWithPortalData *>(data));
	g_autoptr(GError) error = nullptr;
	if (!gtk_file_launcher_launch_finish(GTK_FILE_LAUNCHER(source), result, &error) &&
	    !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
	    !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED))
		{
		log_printf("Error launching app: %s\n", error->message); // NOTRANSLATE: Diagnostic message.
		g_autoptr(GtkWindow) parent = GTK_WINDOW(g_weak_ref_get(&pending->parent));
		if (parent && gtk_widget_get_visible(GTK_WIDGET(parent)))
			warning_dialog(_("Unable to open file"), error->message, GQ_ICON_DIALOG_ERROR, GTK_WIDGET(parent));
		}
}

static void layout_menu_open_with_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	FileData *fd;
	GtkWidget *widget;
	OpenWithData *open_with_data;

	g_autoptr(FileDataList) selection = layout_selection_list(lw);
	if (selection)
		{
		if (g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS) || g_getenv("SNAP"))
			{
			auto *source = static_cast<FileData *>(selection->data);
			g_autoptr(GFile) file = g_file_new_for_path(source->path);
			g_autoptr(GtkFileLauncher) launcher = gtk_file_launcher_new(file);
			gtk_file_launcher_set_always_ask(launcher, TRUE);
			gtk_file_launcher_set_writable(launcher, TRUE);
			// Sandboxed packages must use the host chooser, not bundled desktop files.
			gtk_file_launcher_launch(launcher, GTK_WINDOW(lw->window), nullptr, open_with_portal_response_cb,
			                         new OpenWithPortalData(lw->window));
			}
		else
			{
			open_with_data = g_new(OpenWithData, 1);

			fd = static_cast<FileData *>(selection->data);

			open_with_data->g_file_list = g_list_append(nullptr, g_file_new_for_path(fd->path));

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
			G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
			open_with_data->app_chooser_dialog = gtk_app_chooser_dialog_new(nullptr, GTK_DIALOG_MODAL, G_FILE(g_list_first(open_with_data->g_file_list)->data));

			widget = gtk_app_chooser_dialog_get_widget(GTK_APP_CHOOSER_DIALOG(open_with_data->app_chooser_dialog));

			open_with_data->application = gtk_app_chooser_get_app_info(GTK_APP_CHOOSER(open_with_data->app_chooser_dialog));
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
			G_GNUC_END_IGNORE_DEPRECATIONS
#endif

			g_signal_connect(G_OBJECT(widget), "application-selected", G_CALLBACK(open_with_application_selected_cb), open_with_data);
			g_signal_connect(G_OBJECT(widget), "application-activated", G_CALLBACK(open_with_application_activated_cb), open_with_data);
			g_signal_connect(G_OBJECT(open_with_data->app_chooser_dialog), "response", G_CALLBACK(open_with_response_cb), open_with_data);
			g_signal_connect(G_OBJECT(open_with_data->app_chooser_dialog), "close", G_CALLBACK(open_with_close), open_with_data);

			gtk_window_present(GTK_WINDOW(open_with_data->app_chooser_dialog));
			}
		}
}

static void layout_menu_loupe_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	auto *pr = PIXBUF_RENDERER(lw->image->pr);
	pixbuf_renderer_set_loupe(pr, !pr->loupe_enabled);
}

static void layout_menu_open_displayed_item_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	image_open_displayed_item(lw->image);
}

static void layout_menu_open_archive_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	if (!layout_valid(&lw)) return;
	FileDataRef fd(layout_image_get_fd(lw));
	if (!fd || fd->format_class != FORMAT_CLASS_ARCHIVE) return;

	layout_exit_fullscreen(lw);
	layout_open_archive(fd);
}

static void open_file_cb(GFile *file, gpointer)
{
	if (file)
		{
		g_autoptr(GFile) parent = g_file_get_parent(file);
		g_autofree gchar *dirname = g_file_get_path(parent);
		g_autofree gchar *filename = g_file_get_path(file);

		history_list_add_to_key("open_file", dirname, 0);

		layout_set_path(get_current_layout(), filename);
		}
}

static void open_recent_path(const gchar *file_name)
{
	if (!file_name)
		{
		return;
		}

	layout_set_path(get_current_layout(), file_name);
}

struct OpenFileListDialogData
{
	GtkWidget *window;
	GtkWidget *list;
	GtkWidget *open_button;
	GtkWidget *empty_label;
	GtkFileFilter *filter;
	gboolean all_files;
};

static void open_file_list_dialog_destroy_cb(GtkWidget *, gpointer data)
{
	auto *dialog_data = static_cast<OpenFileListDialogData *>(data);
	if (dialog_data->list)
		{
		g_signal_handlers_disconnect_by_data(dialog_data->list, dialog_data);
		g_object_remove_weak_pointer(G_OBJECT(dialog_data->list), reinterpret_cast<gpointer *>(&dialog_data->list));
		}
	if (dialog_data->open_button)
		{
		g_object_remove_weak_pointer(G_OBJECT(dialog_data->open_button), reinterpret_cast<gpointer *>(&dialog_data->open_button));
		}
	if (dialog_data->empty_label)
		{
		g_object_remove_weak_pointer(G_OBJECT(dialog_data->empty_label), reinterpret_cast<gpointer *>(&dialog_data->empty_label));
		}
	g_clear_object(&dialog_data->filter);
	g_free(dialog_data);
}

static void open_file_list_dialog_data_free(OpenFileListDialogData *dialog_data)
{
	gtk_window_destroy(GTK_WINDOW(dialog_data->window));
}

static void open_file_list_dialog_update(OpenFileListDialogData *dialog_data)
{
	if (!dialog_data->open_button)
		{
		return;
		}

	GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(dialog_data->list));
	gtk_widget_set_sensitive(dialog_data->open_button, row != nullptr);
}

static void open_file_list_dialog_open(OpenFileListDialogData *dialog_data)
{
	GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(dialog_data->list));
	if (!row || !gtk_widget_is_sensitive(GTK_WIDGET(row)))
		{
		return;
		}

	const auto *path = static_cast<const gchar *>(g_object_get_data(G_OBJECT(row), "recent-path"));
	open_recent_path(path);
	open_file_list_dialog_data_free(dialog_data);
}

static void open_file_list_dialog_cancel_cb(GtkButton *, gpointer data)
{
	open_file_list_dialog_data_free(static_cast<OpenFileListDialogData *>(data));
}

static void open_file_list_dialog_open_cb(GtkButton *, gpointer data)
{
	open_file_list_dialog_open(static_cast<OpenFileListDialogData *>(data));
}

static void open_file_list_dialog_row_selected_cb(GtkListBox *, GtkListBoxRow *, gpointer data)
{
	open_file_list_dialog_update(static_cast<OpenFileListDialogData *>(data));
}

static void open_file_list_dialog_row_activated_cb(GtkListBox *, GtkListBoxRow *, gpointer data)
{
	open_file_list_dialog_open(static_cast<OpenFileListDialogData *>(data));
}

static gboolean open_file_list_dialog_close_cb(GtkWindow *, gpointer data)
{
	open_file_list_dialog_data_free(static_cast<OpenFileListDialogData *>(data));
	return TRUE;
}

static gboolean open_file_list_dialog_key_press_cb(GtkEventControllerKey *, guint keyval, guint, GdkModifierType, gpointer data)
{
	if (keyval != GDK_KEY_Escape) return FALSE;
	open_file_list_dialog_data_free(static_cast<OpenFileListDialogData *>(data));
	return TRUE;
}

static gint open_recent_info_compare(gconstpointer a, gconstpointer b)
{
	auto *first = const_cast<GtkRecentInfo *>(static_cast<const GtkRecentInfo *>(a));
	auto *second = const_cast<GtkRecentInfo *>(static_cast<const GtkRecentInfo *>(b));
	return g_date_time_compare(gtk_recent_info_get_modified(second), gtk_recent_info_get_modified(first));
}

static gboolean open_recent_dialog_filter_row(GtkListBoxRow *row, gpointer data)
{
	auto *dialog_data = static_cast<OpenFileListDialogData *>(data);
	return dialog_data->all_files || gtk_filter_match(GTK_FILTER(dialog_data->filter),
	                                                g_object_get_data(G_OBJECT(row), "recent-filter-info"));
}

static void open_recent_dialog_filter_changed_cb(GtkDropDown *dropdown, GParamSpec *, gpointer data)
{
	auto *dialog_data = static_cast<OpenFileListDialogData *>(data);
	dialog_data->all_files = gtk_drop_down_get_selected(dropdown) == 1;
	gtk_list_box_invalidate_filter(GTK_LIST_BOX(dialog_data->list));
	GtkWidget *first = nullptr;
	for (GtkWidget *row = gtk_widget_get_first_child(dialog_data->list); row; row = gtk_widget_get_next_sibling(row))
		{
		if (gtk_widget_get_child_visible(row))
			{
			first = row;
			break;
			}
		}
	gtk_list_box_select_row(GTK_LIST_BOX(dialog_data->list), first ? GTK_LIST_BOX_ROW(first) : nullptr);
	gtk_widget_set_visible(dialog_data->empty_label, first == nullptr);
	open_file_list_dialog_update(dialog_data);
}

static void layout_menu_open_file_cb(GSimpleAction *, GVariant *, gpointer)
{
	GList *work = filter_get_list();
	g_autoptr(GString) extlist = g_string_new(nullptr);

	while (work)
		{
		auto fe = static_cast<FilterEntry *>(work->data);

		if (extlist->len > 0)
			{
			extlist = g_string_append(extlist, ";");
			}

		extlist = g_string_append(extlist, fe->extensions);

		work = work->next;
		}

	FileDialogData fdd{};

	fdd.action = FileDialogAction::OPEN;
	fdd.accept_text = _("Open");
	fdd.callback = open_file_cb;
	fdd.filter = extlist->str;
	fdd.filter_description = _("Image files");
	fdd.history_key = "open_file";
	fdd.suggested_name = _("Untitled.gqv");
	fdd.title = _("Geeqie - Open File");

	file_dialog_show(fdd);
}

static void layout_menu_open_recent_file_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto *dialog_data = g_new0(OpenFileListDialogData, 1);
	dialog_data->filter = gtk_file_filter_new();
	for (GList *work = filter_get_list(); work; work = work->next)
		{
		auto *entry = static_cast<FilterEntry *>(work->data);
		g_auto(GStrv) extensions = g_strsplit(entry->extensions, ";", -1);
		for (gint i = 0; extensions[i]; ++i)
			{
			g_autofree gchar *pattern = g_strconcat("*", extensions[i], nullptr);
			gtk_file_filter_add_pattern(dialog_data->filter, pattern);
			}
		}
	dialog_data->window = gtk_window_new();
	gtk_window_set_title(GTK_WINDOW(dialog_data->window), _("Open Recent File"));
	gtk_window_set_transient_for(GTK_WINDOW(dialog_data->window), GTK_WINDOW(get_current_layout()->window));
	gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog_data->window), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(dialog_data->window), 700, 400);
	g_signal_connect(dialog_data->window, "destroy", G_CALLBACK(open_file_list_dialog_destroy_cb), dialog_data);
	g_signal_connect(dialog_data->window, "close-request", G_CALLBACK(open_file_list_dialog_close_cb), dialog_data);

	auto *controller = gtk_event_controller_key_new();
	g_signal_connect(controller, "key-pressed", G_CALLBACK(open_file_list_dialog_key_press_cb), dialog_data);
	gtk_widget_add_controller(dialog_data->window, controller);

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_SPACE);
	gtk_widget_set_margin_start(box, PREF_PAD_SPACE);
	gtk_widget_set_margin_end(box, PREF_PAD_SPACE);
	gtk_widget_set_margin_top(box, PREF_PAD_SPACE);
	gtk_widget_set_margin_bottom(box, PREF_PAD_SPACE);
	gtk_window_set_child(GTK_WINDOW(dialog_data->window), box);

	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_vexpand(scrolled, TRUE);
	gtk_box_append(GTK_BOX(box), scrolled);

	dialog_data->list = gtk_list_box_new();
	g_object_add_weak_pointer(G_OBJECT(dialog_data->list), reinterpret_cast<gpointer *>(&dialog_data->list));
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(dialog_data->list), GTK_SELECTION_SINGLE);
	gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(dialog_data->list), FALSE);
	g_signal_connect(dialog_data->list, "row-selected",
			 G_CALLBACK(open_file_list_dialog_row_selected_cb), dialog_data);
	g_signal_connect(dialog_data->list, "row-activated",
			 G_CALLBACK(open_file_list_dialog_row_activated_cb), dialog_data);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), dialog_data->list);
	gtk_list_box_set_filter_func(GTK_LIST_BOX(dialog_data->list), open_recent_dialog_filter_row, dialog_data, nullptr);

	GList *recent_items = gtk_recent_manager_get_items(gtk_recent_manager_get_default());
	recent_items = g_list_sort(recent_items, open_recent_info_compare);

	for (GList *work = recent_items; work; work = work->next)
		{
		auto *info = static_cast<GtkRecentInfo *>(work->data);
		if (!gtk_recent_info_is_local(info)) continue;
		g_autofree gchar *filename = g_filename_from_uri(gtk_recent_info_get_uri(info), nullptr, nullptr);
		g_autofree gchar *path = filename ? path_to_utf8(filename) : nullptr;
		if (!path || !isfile(path)) continue;
		if (gtk_recent_info_get_private_hint(info) && !gtk_recent_info_has_application(info, GQ_APPNAME)) continue;

		GtkWidget *row = gtk_list_box_row_new();
		GtkWidget *row_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
		g_autoptr(GIcon) icon = gtk_recent_info_get_gicon(info);
		GtkWidget *image = icon ? gtk_image_new_from_gicon(icon) : ui_image_new_from_icon_name(GQ_ICON_GENERIC);
		gtk_image_set_pixel_size(GTK_IMAGE(image), 32);
		gtk_box_append(GTK_BOX(row_box), image);
		GtkWidget *details = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
		gtk_widget_set_hexpand(details, TRUE);
		gtk_box_append(GTK_BOX(row_box), details);

		GtkWidget *name_label = gtk_label_new(gtk_recent_info_get_display_name(info));
		gtk_label_set_xalign(GTK_LABEL(name_label), 0.0);
		gtk_label_set_ellipsize(GTK_LABEL(name_label), PANGO_ELLIPSIZE_END);
		gtk_widget_add_css_class(name_label, "heading");
		gtk_box_append(GTK_BOX(details), name_label);

		GtkWidget *path_label = gtk_label_new(path);
		gtk_label_set_xalign(GTK_LABEL(path_label), 0.0);
		gtk_label_set_ellipsize(GTK_LABEL(path_label), PANGO_ELLIPSIZE_MIDDLE);
		gtk_widget_add_css_class(path_label, "dim-label");
		gtk_box_append(GTK_BOX(details), path_label);

		gtk_widget_set_margin_top(row_box, 6);
		gtk_widget_set_margin_bottom(row_box, 6);
		gtk_widget_set_margin_start(row_box, 6);
		gtk_widget_set_margin_end(row_box, 6);
		gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), row_box);
		gtk_widget_set_tooltip_text(row, path);
		g_object_set_data_full(G_OBJECT(row), "recent-path", g_strdup(path), g_free);
		auto *filter_info = g_file_info_new();
		g_file_info_set_display_name(filter_info, gtk_recent_info_get_display_name(info));
		g_object_set_data_full(G_OBJECT(row), "recent-filter-info", filter_info, g_object_unref);
		gtk_list_box_append(GTK_LIST_BOX(dialog_data->list), row);
		}
	g_list_free_full(recent_items, reinterpret_cast<GDestroyNotify>(gtk_recent_info_unref));

	dialog_data->empty_label = gtk_label_new(_("No recent files available."));
	g_object_add_weak_pointer(G_OBJECT(dialog_data->empty_label), reinterpret_cast<gpointer *>(&dialog_data->empty_label));
	gtk_label_set_xalign(GTK_LABEL(dialog_data->empty_label), 0.0);
	gtk_box_append(GTK_BOX(box), dialog_data->empty_label);

	const gchar *filters[] = {_("Geeqie image files"), _("All files"), nullptr};
	GtkWidget *dropdown = gtk_drop_down_new_from_strings(filters);
	g_signal_connect(dropdown, "notify::selected", G_CALLBACK(open_recent_dialog_filter_changed_cb), dialog_data);

	GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	gtk_box_append(GTK_BOX(box), buttons);
	gtk_box_append(GTK_BOX(buttons), dropdown);
	GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_hexpand(spacer, TRUE);
	gtk_box_append(GTK_BOX(buttons), spacer);
	GtkWidget *cancel = gtk_button_new_with_mnemonic(_("_Cancel"));
	g_signal_connect(cancel, "clicked", G_CALLBACK(open_file_list_dialog_cancel_cb), dialog_data);
	gtk_box_append(GTK_BOX(buttons), cancel);
	dialog_data->open_button = gtk_button_new_with_mnemonic(_("_Open"));
	g_object_add_weak_pointer(G_OBJECT(dialog_data->open_button), reinterpret_cast<gpointer *>(&dialog_data->open_button));
	g_signal_connect(dialog_data->open_button, "clicked", G_CALLBACK(open_file_list_dialog_open_cb), dialog_data);
	gtk_box_append(GTK_BOX(buttons), dialog_data->open_button);
	gtk_window_set_default_widget(GTK_WINDOW(dialog_data->window), dialog_data->open_button);
	gtk_widget_set_sensitive(dialog_data->open_button, FALSE);
	open_recent_dialog_filter_changed_cb(GTK_DROP_DOWN(dropdown), nullptr, dialog_data);

	gtk_window_present(GTK_WINDOW(dialog_data->window));
	if (gtk_widget_get_first_child(dialog_data->list)) gtk_widget_grab_focus(dialog_data->list);
}

static void layout_menu_open_collection_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto *dialog_data = g_new0(OpenFileListDialogData, 1);
	dialog_data->window = gtk_window_new();
	gtk_window_set_title(GTK_WINDOW(dialog_data->window), _("Open Collection"));
	gtk_window_set_transient_for(GTK_WINDOW(dialog_data->window), GTK_WINDOW(get_current_layout()->window));
	gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog_data->window), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(dialog_data->window), 700, 400);
	g_signal_connect(dialog_data->window, "destroy", G_CALLBACK(open_file_list_dialog_destroy_cb), dialog_data);
	g_signal_connect(dialog_data->window, "close-request", G_CALLBACK(open_file_list_dialog_close_cb), dialog_data);

	auto *controller = gtk_event_controller_key_new();
	g_signal_connect(controller, "key-pressed", G_CALLBACK(open_file_list_dialog_key_press_cb), dialog_data);
	gtk_widget_add_controller(dialog_data->window, controller);

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_SPACE);
	gtk_widget_set_margin_start(box, PREF_PAD_SPACE);
	gtk_widget_set_margin_end(box, PREF_PAD_SPACE);
	gtk_widget_set_margin_top(box, PREF_PAD_SPACE);
	gtk_widget_set_margin_bottom(box, PREF_PAD_SPACE);
	gtk_window_set_child(GTK_WINDOW(dialog_data->window), box);

	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_vexpand(scrolled, TRUE);
	gtk_box_append(GTK_BOX(box), scrolled);

	dialog_data->list = gtk_list_box_new();
	g_object_add_weak_pointer(G_OBJECT(dialog_data->list), reinterpret_cast<gpointer *>(&dialog_data->list));
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(dialog_data->list), GTK_SELECTION_SINGLE);
	gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(dialog_data->list), TRUE);
	g_signal_connect(dialog_data->list, "row-selected", G_CALLBACK(open_file_list_dialog_row_selected_cb), dialog_data);
	g_signal_connect(dialog_data->list, "row-activated", G_CALLBACK(open_file_list_dialog_row_activated_cb), dialog_data);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), dialog_data->list);

	GList *paths = collect_manager_list_with_history();
	for (GList *work = paths; work; work = work->next)
		{
		const auto *path = static_cast<const gchar *>(work->data);
		g_autofree gchar *text = g_strdup_printf("%s    %s", filename_from_path(path), path);
		GtkWidget *row = gtk_list_box_row_new();
		GtkWidget *label = gtk_label_new(text);
		gtk_label_set_xalign(GTK_LABEL(label), 0.0);
		gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
		gtk_widget_set_margin_start(label, PREF_PAD_SPACE);
		gtk_widget_set_margin_end(label, PREF_PAD_SPACE);
		gtk_widget_set_margin_top(label, PREF_PAD_SPACE);
		gtk_widget_set_margin_bottom(label, PREF_PAD_SPACE);
		gtk_widget_set_tooltip_text(row, path);
		gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
		const gboolean available = is_readable_file(path);
		gtk_widget_set_sensitive(row, available);
		gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), available);
		gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), available);
		g_object_set_data_full(G_OBJECT(row), "recent-path", g_strdup(path), g_free);
		gtk_list_box_append(GTK_LIST_BOX(dialog_data->list), row);
		}
	g_list_free_full(paths, g_free);

	GtkWidget *first = gtk_widget_get_first_child(dialog_data->list);
	if (!first)
		{
		GtkWidget *label = gtk_label_new(_("No collections available."));
		gtk_label_set_xalign(GTK_LABEL(label), 0.0);
		gtk_box_append(GTK_BOX(box), label);
		}
	while (first && !gtk_widget_is_sensitive(first)) first = gtk_widget_get_next_sibling(first);
	if (first) gtk_list_box_select_row(GTK_LIST_BOX(dialog_data->list), GTK_LIST_BOX_ROW(first));

	gtk_window_present(GTK_WINDOW(dialog_data->window));
	if (first) gtk_widget_grab_focus(first);
}

static void layout_menu_fullscreen_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);

	layout_image_full_screen_toggle(lw);
}

static void layout_menu_escape_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);

	layout_image_selection_clear(lw);
	layout_exit_fullscreen(lw);
}

static void layout_menu_overlay_toggle_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	image_osd_toggle(lw->image);
	layout_util_sync_views(lw);
}

static void layout_menu_overlay_cb(GSimpleAction *action, GVariant *value, gpointer)
{
	auto lw = get_current_layout();

	gboolean active = g_variant_get_boolean(value);
	g_simple_action_set_state(G_SIMPLE_ACTION(action), value);

	if (active)
		{
		OsdShowFlags flags = image_osd_get(lw->image);

		if ((flags | OSD_SHOW_INFO | OSD_SHOW_STATUS) != flags)
			image_osd_set(lw->image, static_cast<OsdShowFlags>(flags | OSD_SHOW_INFO | OSD_SHOW_STATUS));
		}
	else
		{

		image_osd_set(lw->image, OSD_SHOW_NOTHING);
		}
}

static void layout_menu_histogram_cb(GSimpleAction *action, GVariant *value , gpointer)
{
	auto lw = get_current_layout();

	gboolean active = g_variant_get_boolean(value);
	g_simple_action_set_state(G_SIMPLE_ACTION(action), value);

	if (active)
		{
		image_osd_set(lw->image, static_cast<OsdShowFlags>(OSD_SHOW_INFO | OSD_SHOW_STATUS | OSD_SHOW_HISTOGRAM));
		}
	else
		{
		OsdShowFlags flags = image_osd_get(lw->image);
		if (flags & OSD_SHOW_HISTOGRAM)
			image_osd_set(lw->image, static_cast<OsdShowFlags>(flags & ~OSD_SHOW_HISTOGRAM));
		}

	layout_util_sync_views(lw); /* show the overlay state, default channel and mode in the menu */
}

static void layout_menu_animate_cb(GSimpleAction *action, GVariant *value, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const gboolean enabled = g_variant_get_boolean(value);

	if (lw->options.animate != enabled)
		{
		layout_image_animate_toggle(lw);
		}

	g_simple_action_set_state(action, g_variant_new_boolean(lw->options.animate));
}

static void layout_menu_rectangular_selection_cb(GSimpleAction *action, GVariant *state, gpointer)
{

	bool enabled = g_variant_get_boolean(state);

	options->collections.rectangular_selection = enabled;

   g_simple_action_set_state(action, g_variant_new_boolean(enabled));
}

static void layout_menu_histogram_toggle_channel_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	image_osd_histogram_toggle_channel(lw->image);
	layout_util_sync_views(lw);
}

static void layout_menu_histogram_toggle_mode_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	image_osd_histogram_toggle_mode(lw->image);
	layout_util_sync_views(lw);
}

static gint histogram_mode_from_string(const gchar *value)
{
	if (g_str_equal(value, "linear")) return HMODE_LINEAR;
	if (g_str_equal(value, "log")) return HMODE_LOG;

	return -1;
}

static gint histogram_channel_from_string(const gchar *value)
{
	if (g_str_equal(value, "red")) return HCHAN_R;
	if (g_str_equal(value, "green")) return HCHAN_G;
	if (g_str_equal(value, "blue")) return HCHAN_B;
	if (g_str_equal(value, "rgb")) return HCHAN_RGB;
	if (g_str_equal(value, "value")) return HCHAN_MAX;

	return -1;
}

static const gchar *histogram_channel_to_string(gint channel)
{
	switch (channel)
		{
		case HCHAN_R:
			return "red";
		case HCHAN_G:
			return "green";
		case HCHAN_B:
			return "blue";
		case HCHAN_RGB:
			return "rgb";
		case HCHAN_MAX:
			return "value";
		default:
			return "rgb";
		}
}

static const gchar *histogram_mode_to_string(gint mode)
{
	switch (mode)
		{
		case HMODE_LINEAR:
			return "linear";
		case HMODE_LOG:
			return "log";
		default:
			return "linear";
		}
}

static void layout_menu_histogram_channel_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	const gchar *value = g_variant_get_string(state, nullptr);
	gint channel = histogram_channel_from_string(value);
	if (channel < 0 || channel >= HCHAN_COUNT) return;

	auto lw = get_current_layout();

	g_simple_action_set_state(action, g_variant_new_string(value));

	OsdShowFlags flags = image_osd_get(lw->image);
	if (!(flags & OSD_SHOW_HISTOGRAM))
		{
		image_osd_set(lw->image, static_cast<OsdShowFlags>(flags | OSD_SHOW_INFO | OSD_SHOW_STATUS | OSD_SHOW_HISTOGRAM));
		}

	image_osd_histogram_set_channel(lw->image, channel);
}

static void layout_menu_histogram_mode_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	const gchar *value = g_variant_get_string(state, nullptr);
	gint mode = histogram_mode_from_string(value);
	if (mode < 0 || mode >= HMODE_COUNT) return;

	auto lw = get_current_layout();

	g_simple_action_set_state(action, g_variant_new_string(value));

	image_osd_histogram_set_mode(lw->image, mode);
}

static void layout_menu_show_current_image_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto *lw = get_current_layout();
	if (lw && lw->vf) vf_scroll_to_file(lw->vf, layout_image_get_fd(lw));
}

static void layout_menu_refresh_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_refresh(lw);
}

static void layout_menu_bar_exif_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	layout_exif_window_new(lw);
}

static void layout_menu_search_and_run_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	layout_search_and_run_window_new(lw);
}


static void layout_menu_float_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const gboolean floating = g_variant_get_boolean(state);
	layout_exit_fullscreen(lw);
	layout_tools_float_set(lw, floating, FALSE);

	g_simple_action_set_state(action, g_variant_new_boolean(lw->options.tools_float));
}

static void layout_menu_hide_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	layout_tools_hide_toggle(lw);
}

static void layout_menu_selectable_toolbars_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const gboolean hidden = g_variant_get_boolean(state);

	if (lw->options.selectable_toolbars_hidden != hidden)
		{
		layout_exit_fullscreen(lw);
		layout_selectable_toolbars_toggle(lw);
		}

	g_simple_action_set_state(action, g_variant_new_boolean(lw->options.selectable_toolbars_hidden));
}

static void layout_menu_info_pixel_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	auto lw = get_current_layout();
	const gboolean enabled = g_variant_get_boolean(state);

	if (lw->options.show_info_pixel != enabled)
		{
		layout_exit_fullscreen(lw);
		layout_info_pixel_set(lw, enabled);
		}

	g_simple_action_set_state(action, state);
}

/* NOTE: these callbacks are called also from layout_util_sync_views */
static void layout_menu_bar_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);

	layout_bar_toggle(lw);

}

static void layout_menu_bar_sort_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	layout_bar_sort_toggle(lw);

}

static void layout_menu_bar_sort_add_selection_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto *lw = get_current_layout();
	GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(lw->window));
	if (focus && (GTK_IS_EDITABLE(focus) || GTK_IS_TEXT_VIEW(focus))) return;

	bar_sort_add_selection(lw->bar_sort);
}

static void layout_menu_bar_sort_destination_cb(GSimpleAction *action, GVariant *, gpointer)
{
	auto *lw = get_current_layout();
	GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(lw->window));
	if (focus && (GTK_IS_EDITABLE(focus) || GTK_IS_TEXT_VIEW(focus))) return;

	const gchar *name = g_action_get_name(G_ACTION(action));
	const guint destination = name[strlen(name) - 1] - '0';
	bar_sort_add_selection(lw->bar_sort, destination);
}

static void layout_menu_hide_bars_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const gboolean hidden = g_variant_get_boolean(state);

	if (lw->options.bars_state.hidden != hidden)
		{
		layout_bars_hide_toggle(lw);
		}

	g_simple_action_set_state(action, g_variant_new_boolean(lw->options.bars_state.hidden));
}

static void layout_menu_slideshow_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const gboolean enabled = g_variant_get_boolean(state);

	if (layout_image_slideshow_active(lw) != enabled)
		{
		layout_image_slideshow_toggle(lw);
		}

	g_simple_action_set_state(action, g_variant_new_boolean(layout_image_slideshow_active(lw)));
}

static void layout_menu_slideshow_pause_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_image_slideshow_pause_toggle(lw);
}

static void layout_menu_slideshow_slower_cb(GSimpleAction *, GVariant *, gpointer)
{
	const auto maximum = static_cast<gint>(SLIDESHOW_MAX_SECONDS * SLIDESHOW_SUBSECOND_PRECISION);
	const gint step = std::clamp(options->slideshow.delay_step, 1, maximum);
	options->slideshow.delay = std::min(std::clamp(options->slideshow.delay, 1, maximum) + step, maximum);
}

static void layout_menu_slideshow_reverse_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	if (lw->slideshow) lw->slideshow->reverse_toggle();
}

static void layout_menu_slideshow_faster_cb(GSimpleAction *, GVariant *, gpointer)
{
	const auto maximum = static_cast<gint>(SLIDESHOW_MAX_SECONDS * SLIDESHOW_SUBSECOND_PRECISION);
	const gint step = std::clamp(options->slideshow.delay_step, 1, maximum);
	options->slideshow.delay = std::max(std::clamp(options->slideshow.delay, 1, maximum) - step, 1);
}

static void layout_menu_stereo_mode_next_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const char* next_value;

	/* 0->1, 1->2, 2->3, 3->1 - disable auto, then cycle */

	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-stereo");

	g_autoptr(GVariant) state = g_action_get_state(G_ACTION(action));
	const gchar *value = g_variant_get_string(state, nullptr);


	if (g_str_equal(value, "auto"))
		next_value = "side-by-side";
	else if (g_str_equal(value, "side-by-side"))
		next_value = "cross";
	else if (g_str_equal(value, "cross"))
		next_value = "off";
	else if (g_str_equal(value, "off"))
		next_value = "auto";
	else
		next_value = "auto";

	g_action_change_state(action, g_variant_new_string(next_value));
}

static const char *stereo_mode_to_string(StereoPixbufData mode)
{
	switch (mode)
		{
		case STEREO_PIXBUF_DEFAULT: return "auto";
		case STEREO_PIXBUF_SBS:     return "side-by-side";
		case STEREO_PIXBUF_CROSS:   return "cross";
		case STEREO_PIXBUF_NONE:    return "off";
		}

	return "auto";
}

static void layout_menu_stereo_mode_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const char *value = g_variant_get_string(state, nullptr);
	StereoPixbufData mode;

	if (g_str_equal(value, "auto"))
		mode = STEREO_PIXBUF_DEFAULT;
	else if (g_str_equal(value, "side-by-side"))
		mode = STEREO_PIXBUF_SBS;
	else if (g_str_equal(value, "cross"))
		mode = STEREO_PIXBUF_CROSS;
	else if (g_str_equal(value, "off"))
		mode = STEREO_PIXBUF_NONE;
	else
		mode = STEREO_PIXBUF_DEFAULT;

	g_simple_action_set_state(action, g_variant_new_string(value));

	layout_image_stereo_pixbuf_set(lw, mode);
}

static void layout_menu_draw_rectangle_aspect_ratio_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	const char *value = g_variant_get_string(state, nullptr);

	RectangleDrawAspectRatio mode;

	if (g_str_equal(value, "none"))
		mode = RECTANGLE_DRAW_ASPECT_RATIO_NONE;
	else if (g_str_equal(value, "1-1"))
		mode = RECTANGLE_DRAW_ASPECT_RATIO_ONE_ONE;
	else if (g_str_equal(value, "4-3"))
		mode = RECTANGLE_DRAW_ASPECT_RATIO_FOUR_THREE;
	else if (g_str_equal(value, "3-2"))
		mode = RECTANGLE_DRAW_ASPECT_RATIO_THREE_TWO;
	else if (g_str_equal(value, "16-9"))
		mode = RECTANGLE_DRAW_ASPECT_RATIO_SIXTEEN_NINE;
	else
		mode = RECTANGLE_DRAW_ASPECT_RATIO_NONE;

	g_simple_action_set_state((action), state);

	options->rectangle_draw_aspect_ratio = mode;
	image_rectangle_update_aspect_ratio();
}

static void layout_menu_nearest_above_200_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	options->image.nearest_above_200 = g_variant_get_boolean(state);
	g_simple_action_set_state(action, state);
	image_options_sync();
}

static void layout_menu_draw_rectangle_portrait_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	options->rectangle_draw_portrait = g_variant_get_boolean(state);
	g_simple_action_set_state(action, state);
	image_rectangle_update_aspect_ratio();
}

static void overlay_screen_display_profile_set(gint i)
{
	g_free(options->image_overlay.template_string);
	g_free(options->image_overlay.font);

	options->image_overlay = options->image_overlay_n[i];

	options->image_overlay.template_string = g_strdup(options->image_overlay_n[i].template_string);
	options->image_overlay.font = g_strdup(options->image_overlay_n[i].font);
}

static void layout_menu_osd_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	auto lw = get_current_layout();

	const char *value = g_variant_get_string(state, nullptr);
	OverlayScreenDisplaySelectedTab mode;
	
	if (g_str_equal(value, "0"))
		mode = OVERLAY_SCREEN_DISPLAY_1;
	else if (g_str_equal(value, "1"))
		mode = OVERLAY_SCREEN_DISPLAY_2;
	else if (g_str_equal(value, "2"))
		mode = OVERLAY_SCREEN_DISPLAY_3;
	else if (g_str_equal(value, "3"))
		mode = OVERLAY_SCREEN_DISPLAY_4;
	else
		mode = OVERLAY_SCREEN_DISPLAY_1;

options->overlay_screen_display_selected_profile = mode;

		g_simple_action_set_state((action), state);

	overlay_screen_display_profile_set(options->overlay_screen_display_selected_profile);

	layout_image_refresh(lw);
}

static void layout_menu_help_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);

	GApplication *app = g_application_get_default();
	GtkWindow *win = gtk_application_get_active_window(GTK_APPLICATION(app));

	const char *type = static_cast<gchar *>(g_object_get_data(G_OBJECT(win), "window-type"));

	if (g_strcmp0(type, "search") == 0)
		{
		help_window_show("GuideImageSearchSearch.html"); // NOTRANSLATE: Documentation filename.
		}
	else
		{
		help_window_show("index.html");
		}
}

static void layout_menu_help_search_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	help_search_window_show();
}

static void layout_menu_help_pdf_cb(GSimpleAction *, GVariant *, gpointer)
{
	help_pdf();
}

static void layout_menu_help_keys_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);

	shortcuts_window_new_from_keyfile();
}

static void layout_menu_notes_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	help_window_show("release_notes");
}

static void layout_menu_changelog_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	help_window_show("changelog");
}

static constexpr struct
{
	const gchar *menu_name;
	const gchar *key_name;
} keyboard_map_hardcoded[] = {
	{"Scroll","Left"}, // NOTRANSLATE: Keyboard-map notation.
	{"FastScroll", "&lt;Shift&gt;Left"}, // NOTRANSLATE: Keyboard-map notation.
	{"Left Border", "&lt;Control&gt;Left"}, // NOTRANSLATE: Keyboard-map notation.
	{"Left Border", "&lt;Shift&gt;&lt;Control&gt;Left"}, // NOTRANSLATE: Keyboard-map notation.
	{"Scroll", "Right"}, // NOTRANSLATE: Keyboard-map notation.
	{"FastScroll", "&lt;Shift&gt;Right"}, // NOTRANSLATE: Keyboard-map notation.
	{"Right Border", "&lt;Control&gt;Right"}, // NOTRANSLATE: Keyboard-map notation.
	{"Right Border", "&lt;Shift&gt;&lt;Control&gt;Right"}, // NOTRANSLATE: Keyboard-map notation.
	{"Scroll", "Up"}, // NOTRANSLATE: Keyboard-map notation.
	{"FastScroll", "&lt;Shift&gt;Up"}, // NOTRANSLATE: Keyboard-map notation.
	{"Upper Border", "&lt;Control&gt;Up"}, // NOTRANSLATE: Keyboard-map notation.
	{"Upper Border", "&lt;Shift&gt;&lt;Control&gt;Up"}, // NOTRANSLATE: Keyboard-map notation.
	{"Scroll", "Down"}, // NOTRANSLATE: Keyboard-map notation.
	{"FastScroll", "&lt;Shift&gt;Down"}, // NOTRANSLATE: Keyboard-map notation.
	{"Lower Border", "&lt;Control&gt;Down"}, // NOTRANSLATE: Keyboard-map notation.
	{"Lower Border", "&lt;Shift&gt;&lt;Control&gt;Down"}, // NOTRANSLATE: Keyboard-map notation.
	{"Next/Drag", "M1"}, // NOTRANSLATE: Keyboard-map notation.
	{"FastDrag", "&lt;Shift&gt;M1"}, // NOTRANSLATE: Keyboard-map notation.
	{"DnD Start", "M2"}, // NOTRANSLATE: Keyboard-map notation.
	{"Menu", "M3"}, // NOTRANSLATE: Keyboard-map notation.
	{"PrevImage", "MW4"}, // NOTRANSLATE: Keyboard-map notation.
	{"NextImage", "MW5"}, // NOTRANSLATE: Keyboard-map notation.
	{"ScrollUp", "&lt;Shift&gt;MW4"}, // NOTRANSLATE: Keyboard-map notation.
	{"ScrollDown", "&lt;Shift&gt;MW5"}, // NOTRANSLATE: Keyboard-map notation.
	{"ZoomIn", "&lt;Control&gt;MW4"}, // NOTRANSLATE: Keyboard-map notation.
	{"ZoomOut", "&lt;Control&gt;MW5"}, // NOTRANSLATE: Keyboard-map notation.
};

static gchar *convert_template_line(const gchar *template_line, const GPtrArray *keyboard_map_array)
{
	if (!g_strrstr(template_line, ">key:"))
		{
		return g_strdup_printf("%s\n", template_line);
		}

	g_auto(GStrv) pre_key = g_strsplit(template_line, ">key:", 2);
	g_auto(GStrv) post_key = g_strsplit(pre_key[1], "<", 2);

	const gchar *key_name = post_key[0];
	const gchar *menu_name = " ";
	for (guint index = 0; index < keyboard_map_array->len-1; index += 2)
		{
		if (!g_ascii_strcasecmp(static_cast<const gchar *>(g_ptr_array_index(keyboard_map_array, index+1)), key_name))
			{
			menu_name = static_cast<const gchar *>(g_ptr_array_index(keyboard_map_array, index+0));
			break;
			}
		}

	for (const auto &m : keyboard_map_hardcoded)
		{
		if (!g_strcmp0(m.key_name, key_name))
			{
			menu_name = m.menu_name;
			break;
			}
		}

	return g_strconcat(pre_key[0], ">", menu_name, "<", post_key[1], "\n", nullptr);
}

static void convert_keymap_template_to_file(const gint fd, const GPtrArray *keyboard_map_array)
{
	g_autoptr(GIOChannel) channel = g_io_channel_unix_new(fd);
	g_io_channel_set_close_on_unref(channel, TRUE);

	g_autoptr(GInputStream) in_stream = g_resources_open_stream(GQ_RESOURCE_PATH_IMAGES "/keymap-template.svg", G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
	g_autoptr(GDataInputStream) data_stream = g_data_input_stream_new(in_stream);

	gchar *template_line;
	while ((template_line = g_data_input_stream_read_line(G_DATA_INPUT_STREAM(data_stream), nullptr, nullptr, nullptr)))
		{
		g_autofree gchar *converted_line = convert_template_line(template_line, keyboard_map_array);

		g_autoptr(GError) error = nullptr;
		g_io_channel_write_chars(channel, converted_line, -1, nullptr, &error);
		if (error) log_printf("Warning: Keyboard Map:%s\n", error->message); // NOTRANSLATE: Diagnostic message.
		}

	g_autoptr(GError) error = nullptr;
	g_io_channel_flush(channel, &error);
	if (error) log_printf("Warning: Keyboard Map:%s\n", error->message); // NOTRANSLATE: Diagnostic message.
}

struct KeyboardMapScope
{
	const gchar *name;
	const gchar *window_prefix;
	const gchar *filename_type;
};

static constexpr KeyboardMapScope keyboard_map_scopes[] =
{
	{ N_("Main Window"), "win.main-win-", "main_window" },
	{ N_("Image View Window"), "win.image-win-", "image_view_window" },
	{ N_("Duplicates Window"), "win.dupe-win-", "duplicates_window" },
	{ N_("Pan View Window"), "win.pan-win-", "pan_view_window" },
	{ N_("Search Window"), "win.search-win-", "search_window" },
	{ N_("Advanced EXIF Window"), "win.advanced-exif-win-", "advanced_exif_window" },
	{ N_("Files Pane"), "win.view-file-", "view_file_window" },
	{ N_("Log Window"), "win.log-win-", "log_window" },
	{ N_("Bookmarks and Destinations"), "bookmark.", "bookmarks" },
	{ N_("Location History"), "history.", "history" },
	{ N_("All Windows"), nullptr, "all_windows" },
};

struct KeyboardMapDialog
{
	GtkWidget *drop_down;
};

static void keyboard_map_show(const gchar *window_prefix, const gchar *filename_type)
{
	g_autofree gchar *tmp_file = nullptr;
	g_autofree gchar *tmp_template = g_strdup_printf("geeqie_keymap_%s_XXXXXX.svg", filename_type);
	g_autoptr(GError) error = nullptr;

	g_autoptr(GPtrArray) array = g_ptr_array_new_with_free_func(g_free);

	const gint fd = g_file_open_tmp(tmp_template, &tmp_file, &error);
	if (error)
		{
		log_printf("Error: Keyboard Map - cannot create file:%s\n", error->message); // NOTRANSLATE: Diagnostic message.
		return;
		}

	get_actions_and_accelerators(get_keyfile_merged(), array, window_prefix);

	convert_keymap_template_to_file(fd, array);

	view_window_new(file_data_new_simple(tmp_file));
}

static void keyboard_map_dialog_close_cb(GenericDialog *, gpointer data)
{
	g_free(data);
}

static void keyboard_map_dialog_ok_cb(GenericDialog *, gpointer data)
{
	auto dialog_data = static_cast<KeyboardMapDialog *>(data);
	const guint selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(dialog_data->drop_down));

	if (selected < G_N_ELEMENTS(keyboard_map_scopes))
		{
		keyboard_map_show(keyboard_map_scopes[selected].window_prefix,
		                  keyboard_map_scopes[selected].filename_type);
		}

	g_free(dialog_data);
}

static void layout_menu_kbd_map_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto dialog_data = g_new0(KeyboardMapDialog, 1);
	GenericDialog *gd = generic_dialog_new(_("Keyboard Map"), "keyboard_map", nullptr, TRUE,
	                                       keyboard_map_dialog_close_cb, dialog_data);

	generic_dialog_add_message(gd, GQ_ICON_DIALOG_INFO, _("Keyboard Map"),
	                           _("Select the window whose shortcuts should be displayed."), FALSE);

	const gchar *scope_names[G_N_ELEMENTS(keyboard_map_scopes) + 1] = {};
	for (guint i = 0; i < G_N_ELEMENTS(keyboard_map_scopes); i++)
		{
		scope_names[i] = _(keyboard_map_scopes[i].name);
		}

	dialog_data->drop_down = gtk_drop_down_new_from_strings(scope_names);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(dialog_data->drop_down), 0);
	gtk_box_append(GTK_BOX(gd->vbox), dialog_data->drop_down);
	generic_dialog_add_button(gd, GQ_ICON_OK, _("View"), keyboard_map_dialog_ok_cb, TRUE);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void layout_menu_diagnostic_report_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto *layout = get_current_layout();
	if (layout) diagnostic_report_dialog_show(GTK_WINDOW(layout->full_screen ? layout->full_screen->window : layout->window));
}

static void layout_menu_about_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	show_about_window(lw);
}

static void layout_menu_crop_selection_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	if (lw) image_crop_dialog_show(lw->image, lw->window);
}

static void layout_menu_log_window_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	layout_exit_fullscreen(lw);
	log_window_new(lw);
}


/*
 *-----------------------------------------------------------------------------
 * select menu
 *-----------------------------------------------------------------------------
 */

static void layout_menu_select_all_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);

	layout_select_all(lw);
	gtk_widget_grab_focus(lw->vf->listview);
}

static void layout_menu_unselect_all_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);

	layout_select_none(lw);
	gtk_widget_grab_focus(lw->vf->listview);
}

static void layout_menu_invert_selection_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);

	layout_select_invert(lw);
	gtk_widget_grab_focus(lw->vf->listview);
}

static void layout_menu_file_filter_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	auto lw = get_current_layout();

	bool active = g_variant_get_boolean(state);

	g_simple_action_set_state((action), state);

	layout_file_filter_set(lw, active);
}

static void layout_menu_marks_cb(GSimpleAction *action, GVariant *state, gpointer)
{
	auto lw = get_current_layout();

	bool active = g_variant_get_boolean(state);

	g_simple_action_set_state( (action), state);

	layout_marks_set(lw, active);
}

template<SelectionToMarkMode mode, int mark>
static void layout_menu_selection_to_mark_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();
	g_assert(mark >= 0 && mark < FILEDATA_MARKS_SIZE);

	layout_selection_to_mark(lw, mark == 0 ? FILEDATA_MARKS_SIZE : mark, mode);
}

template<MarkToSelectionMode mode, int mark>
static void layout_menu_mark_to_selection_cb(GSimpleAction  * , GVariant *, gpointer  )
{
	auto lw = get_current_layout();
	g_assert(mark >= 0 && mark < FILEDATA_MARKS_SIZE);

	layout_mark_to_selection(lw, mark == 0 ? FILEDATA_MARKS_SIZE : mark, mode);
}

template<int mark>
static void layout_menu_mark_filter_toggle_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();
	g_assert(mark >= 0 && mark < FILEDATA_MARKS_SIZE);

	layout_marks_set(lw, TRUE);
	layout_mark_filter_toggle(lw, mark == 0 ? FILEDATA_MARKS_SIZE : mark);
}


/*
 *-----------------------------------------------------------------------------
 * go menu
 *-----------------------------------------------------------------------------
 */

static void layout_menu_image_first_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	layout_image_first(lw);
}

static void layout_menu_image_prev_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	if (lw->options.split_pane_sync)
		{
		for (gint i = 0; i < MAX_SPLIT_IMAGES; i++)
			{
			if (lw->split_images[i])
				{
				DEBUG_LOG(DebugCategory::UI, 3, "image activate scroll %d", i); // NOTRANSLATE: Diagnostic message.
				layout_image_activate(lw, i, FALSE);
				layout_image_prev(lw);
				}
			}
		}
	else
		{
		layout_image_prev(lw);
		}
}

static void layout_menu_image_next_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	if (lw->options.split_pane_sync)
		{
		for (gint i = 0; i < MAX_SPLIT_IMAGES; i++)
			{
			if (lw->split_images[i])
				{
				DEBUG_LOG(DebugCategory::UI, 3, "image activate scroll %d", i); // NOTRANSLATE: Diagnostic message.
				layout_image_activate(lw, i, FALSE);
				layout_image_next(lw);
				}
			}
		}
	else
		{
		layout_image_next(lw);
		}
}

static void layout_menu_page_first_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	FileData *fd = layout_image_get_fd(lw);

	if (fd && fd->page_total > 0)
		{
		file_data_set_page_num(fd, 1);
		}
}

static void layout_menu_page_last_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	FileData *fd = layout_image_get_fd(lw);

	if (fd && fd->page_total > 0)
		{
		file_data_set_page_num(fd, -1);
		}
}

static void layout_menu_page_next_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	FileData *fd = layout_image_get_fd(lw);

	if (fd && fd->page_total > 0)
		{
		file_data_inc_page_num(fd);
		}
}

static void layout_menu_page_previous_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	FileData *fd = layout_image_get_fd(lw);

	if (fd && fd->page_total > 0)
		{
		file_data_dec_page_num(fd);
		}
}

static void layout_menu_image_forward_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	/* Obtain next image */
	layout_set_path(lw, image_chain_forward());
}

static void layout_menu_image_back_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();

	/* Obtain previous image */
	layout_set_path(lw, image_chain_back());
}

static void layout_menu_split_pane_next_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	gint active_frame;

	active_frame = lw->active_split_image;

	if (active_frame < MAX_SPLIT_IMAGES-1 && lw->split_images[active_frame+1] )
		{
		active_frame++;
		}
	else
		{
		active_frame = 0;
		}
	layout_image_activate(lw, active_frame, FALSE);
}

static void layout_menu_split_pane_prev_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	gint active_frame;

	active_frame = lw->active_split_image;

	if (active_frame >=1 && lw->split_images[active_frame-1] )
		{
		active_frame--;
		}
	else
		{
		active_frame = MAX_SPLIT_IMAGES-1;
		while (!lw->split_images[active_frame])
			{
			active_frame--;
			}
		}
	layout_image_activate(lw, active_frame, FALSE);
}

static void layout_menu_split_pane_updown_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	gint active_frame;

	active_frame = lw->active_split_image;

	if (lw->split_images[MAX_SPLIT_IMAGES-1] )
		{
		active_frame = active_frame ^ 2;
		}
	else
		{
		active_frame = active_frame ^ 1;
		}
	layout_image_activate(lw, active_frame, FALSE);
}

static void layout_menu_image_last_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	layout_image_last(lw);
}

static void layout_history_navigate(LayoutWindow *lw, bool forward)
{
	if (!lw) return;
	if (!layout_confirm_collection_leave(lw, [lw, forward]() { layout_history_navigate(lw, forward); }, FALSE)) return;
	history_chain_navigate(forward, [lw](const gchar *path) { return layout_set_path(lw, path); });
}

static void layout_menu_back_cb(GSimpleAction *, GVariant *, gpointer)
{
	layout_history_navigate(get_current_layout(), false);
}

static void layout_menu_forward_cb(GSimpleAction *, GVariant *, gpointer)
{
	layout_history_navigate(get_current_layout(), true);
}

enum class LayoutFocusTarget
{
	DIRECTORIES,
	FILES,
	ADDRESS_BAR,
	IMAGE
};

template<LayoutFocusTarget target>
static void layout_menu_focus_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);

	if constexpr (target != LayoutFocusTarget::IMAGE)
		layout_tools_float_set(lw, lw->options.tools_float, FALSE);

	GtkWidget *widget = nullptr;
	switch (target)
		{
		case LayoutFocusTarget::DIRECTORIES:
			if (lw->vd) widget = lw->vd->view;
			break;
		case LayoutFocusTarget::FILES:
			if (lw->vf) widget = lw->vf->listview;
			break;
		case LayoutFocusTarget::IMAGE:
			{
			auto *image = lw->full_screen ? lw->full_screen->imd : lw->image;
			if (image) widget = image->pr;
			break;
			}
		case LayoutFocusTarget::ADDRESS_BAR:
			widget = lw->path_entry;
			break;
		}

	if (!widget) return;

	GtkRoot *root = gtk_widget_get_root(widget);
	if (GTK_IS_WINDOW(root)) gtk_window_present(GTK_WINDOW(root));
	if (!gtk_widget_grab_focus(widget)) gtk_widget_child_focus(widget, GTK_DIR_TAB_FORWARD);

	if (target == LayoutFocusTarget::ADDRESS_BAR)
		{
		gtk_editable_select_region(GTK_EDITABLE(widget), 0, -1);
		}
}

static void layout_menu_show_history_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	if (lw) tab_completion_show_history(lw->path_entry);
}

static void layout_menu_home_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	const gchar *path;

	if (lw->options.home_path && *lw->options.home_path)
		path = lw->options.home_path;
	else
		path = homedir();

	if (path)
		{
		FileData *dir_fd = file_data_new_dir(path);
		layout_set_fd(lw, dir_fd);
		file_data_unref(dir_fd);
		}
}

static void layout_menu_up_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	ViewDir *vd = lw->vd;

	if (!vd->dir_fd || strcmp(vd->dir_fd->path, G_DIR_SEPARATOR_S) == 0) return;

	if (!vd->select_func) return;

	g_autofree gchar *path = remove_level_from_path(vd->dir_fd->path);
	FileData *fd = file_data_new_dir(path);
	vd->select_func(vd, fd, vd->select_data);
	file_data_unref(fd);
}


/*
 *-----------------------------------------------------------------------------
 * edit menu
 *-----------------------------------------------------------------------------
 */




static void layout_menu_metadata_templates_cb(GSimpleAction *, GVariant *, gpointer user_data)
{
	auto *lw = static_cast<LayoutWindow *>(user_data);
	metadata_template_dialog(lw->window, lw->vf ? vf_selection_get_list(lw->vf) : nullptr);
}

static void layout_menu_metadata_write_cb(GSimpleAction *, GVariant *, gpointer)
{
	metadata_write_queue_confirm(TRUE, nullptr);
}

static GtkWidget *last_focussed = nullptr;
static void layout_menu_keyword_autocomplete_cb(GSimpleAction *, GVariant *, gpointer)
{
	auto lw = get_current_layout();
	GtkWidget *tmp;
	gboolean auto_has_focus;

	tmp = gtk_window_get_focus(GTK_WINDOW(lw->window));
	auto_has_focus = bar_keywords_autocomplete_focus(lw);

	if (auto_has_focus)
		{
		gtk_widget_grab_focus(last_focussed);
		}
	else
		{
		last_focussed = tmp;
		}
}

/*
 *-----------------------------------------------------------------------------
 * color profile button (and menu)
 *-----------------------------------------------------------------------------
 */
#if HAVE_LCMS
static void layout_color_menu_enable_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const gboolean enable = g_variant_get_boolean(state);

	layout_image_color_profile_set_use(lw, enable);
	g_simple_action_set_state(action, state);
	layout_image_refresh(lw);
	layout_util_sync_color(lw);
}

static void layout_color_menu_use_image_cb(GSimpleAction *action, GVariant *parameter, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	gint input = 0;
	gboolean use_image = FALSE;

	if (!layout_valid(&lw)) return;

	const gboolean active = g_variant_get_boolean(parameter);

	if (!layout_image_color_profile_get(lw, input, use_image)) return;

	if (use_image != active)
		{
		layout_image_color_profile_set(lw, input, active);
		layout_image_refresh(lw);
		}

	g_simple_action_set_state(action, parameter);
	layout_util_sync_color(lw);
}

static void layout_color_menu_input_cb(GSimpleAction *action, GVariant *parameter, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	gint input = 0;
	gboolean use_image = FALSE;

	if (!layout_valid(&lw)) return;

	gint32 type = g_variant_get_int32(parameter);

	if (type < 0 || type >= COLOR_PROFILE_FILE + COLOR_PROFILE_INPUTS) return;

	if (!layout_image_color_profile_get(lw, input, use_image)) return;
	if (type != input)
		{
		layout_image_color_profile_set(lw, type, use_image);
		layout_image_refresh(lw);
		}

	g_simple_action_set_state(action, parameter);
}
#else
static void layout_color_menu_enable_cb(GSimpleAction *action, GVariant *parameter, gpointer)
{
}

static void layout_color_menu_use_image_cb(GSimpleAction *action, GVariant *parameter, gpointer)
{
}

static void layout_color_menu_input_cb(GSimpleAction *action, GVariant *parameter, gpointer)
{
}
#endif

void layout_recent_add_path(const gchar *path)
{
	if (!path) return;

	history_list_add_to_key("collection_history", path, options->recent_collections_list_maxsize);
	recent_file_add(path);
	layout_window_foreach([](LayoutWindow *lw) { bar_sort_refresh_collections(lw->bar_sort); });
}

/*
 *-----------------------------------------------------------------------------
 * window layout menu
 *-----------------------------------------------------------------------------
 */
struct RenameWindow
{
	GenericDialog *gd;
	LayoutWindow *lw;

	GtkWidget *window_name_entry;
};

struct DeleteWindow
{
	GenericDialog *gd;
	LayoutWindow *lw;
};

static gint layout_window_menu_list_sort_cb(gconstpointer a, gconstpointer b)
{
	auto wna = static_cast<const WindowNames *>(a);
	auto wnb = static_cast<const WindowNames *>(b);

	return g_strcmp0(wna->name, wnb->name);
}

static GList *layout_window_menu_list()
{
	DIR *dp;
	struct dirent *dir;

	g_autofree gchar *pathl = path_from_utf8(get_window_layouts_dir());
	dp = opendir(pathl);
	if (!dp)
		{
		/* dir not found */
		return nullptr;
		}

	GList *list = nullptr;

	while ((dir = readdir(dp)) != nullptr)
		{
		gchar *name_file = dir->d_name;

		if (g_str_has_suffix(name_file, ".xml"))
			{
			g_autofree gchar *name_utf8 = path_to_utf8(name_file);

			auto *wn  = g_new0(WindowNames, 1);
			wn->name = g_strndup(name_utf8, strlen(name_utf8) - 4);
			wn->path = g_build_filename(pathl, name_utf8, nullptr);

			list = g_list_prepend(list, wn);
			}
		}
	closedir(dp);

	return g_list_sort(list, layout_window_menu_list_sort_cb);
}

void layout_menu_new_window_update(LayoutWindow *lw)
{
	if (!lw || !lw->builder) return;

	g_autolist(WindowNames) list = layout_window_menu_list();

	GMenu *layouts_section = G_MENU(gtk_builder_get_object(lw->builder, "new-window-layouts-section"));
	if (!layouts_section) return;

	g_menu_remove_all(layouts_section);
	for (GList *work = list; work; work = work->next)
		{
		auto *wn = static_cast<WindowNames *>(work->data);
		g_autoptr(GMenuItem) item = g_menu_item_new(wn->name, nullptr);
		g_menu_item_set_action_and_target_value(item, "win.main-win-new-window-layout", g_variant_new_string(wn->name));
		g_menu_append_item(layouts_section, item);
		}
}

static void connected_zoom_menu_cb(GSimpleAction *, GVariant *, gpointer)
{
	/* no-op */
}

static void window_rename_cancel_cb(GenericDialog *, gpointer data)
{
	auto rw = static_cast<RenameWindow *>(data);

	generic_dialog_close(rw->gd);
	g_free(rw);
}

static void window_rename_ok(RenameWindow *rw)
{
	g_autolist(WindowNames) list = layout_window_menu_list();
	const char *new_id = gtk_editable_get_text(GTK_EDITABLE(rw->window_name_entry));

	const auto window_names_compare_name = [](gconstpointer data, gconstpointer user_data)
	{
		return g_strcmp0(static_cast<const WindowNames *>(data)->name, static_cast<const gchar *>(user_data));
	};

	if (g_list_find_custom(list, new_id, window_names_compare_name))
		{
		g_autofree gchar *buf = g_strdup_printf(_("Window layout name \"%s\" already exists."), new_id);
		warning_dialog(_("Rename window"), buf, GQ_ICON_DIALOG_WARNING, rw->gd->dialog);
		}
	else
		{
		g_autofree gchar *xml_name = g_strdup_printf("%s.xml", rw->lw->options.id);
		g_autofree gchar *path = g_build_filename(get_window_layouts_dir(), xml_name, nullptr);

		if (isfile(path))
			{
			unlink_file(path);
			}

		g_free(rw->lw->options.id);
		rw->lw->options.id = g_strdup(new_id);
		layout_window_foreach(layout_menu_new_window_update);
		layout_refresh(rw->lw);
		image_update_title(rw->lw->image);
		}

	save_layout(rw->lw);

	generic_dialog_close(rw->gd);
	g_free(rw);
}

static void window_rename_ok_cb(GenericDialog *, gpointer data)
{
	auto rw = static_cast<RenameWindow *>(data);

	window_rename_ok(rw);
}

static void window_delete_cancel_cb(GenericDialog *, gpointer data)
{
	auto dw = static_cast<DeleteWindow *>(data);

	g_free(dw);
}

static void window_delete_ok_cb(GenericDialog *, gpointer data)
{
	auto dw = static_cast<DeleteWindow *>(data);

	g_autofree gchar *xml_name = g_strdup_printf("%s.xml", dw->lw->options.id);
	g_autofree gchar *path = g_build_filename(get_window_layouts_dir(), xml_name, nullptr);

	layout_close(dw->lw);
	g_free(dw);

	if (isfile(path))
		{
		unlink_file(path);
		}

	layout_window_foreach(layout_menu_new_window_update);
}

static void layout_menu_window_default_cb(GSimpleAction *, GVariant *, gpointer)
{
	layout_new_from_default();
}

static void layout_menu_window_layout_cb(GSimpleAction *, GVariant *parameter, gpointer)
{
	const gchar *id = g_variant_get_string(parameter, nullptr);
	if (!id || layout_window_is_displayed(id))
		{
		return;
		}

	g_autofree gchar *xml_name = g_strdup_printf("%s.xml", id);
	g_autofree gchar *path = g_build_filename(get_window_layouts_dir(), xml_name, nullptr);
	load_config_from_file(path, FALSE);
}

static gchar *create_tmp_config_file()
{
	gchar *tmp_file;
	g_autoptr(GError) error = nullptr;

	gint fd = g_file_open_tmp("geeqie_layout_name_XXXXXX.xml", &tmp_file, &error);
	if (error)
		{
		log_printf("Error: Window layout - cannot create file: %s\n", error->message); // NOTRANSLATE: Diagnostic message.
		return nullptr;
		}

	close(fd);

	return tmp_file;
}

static void change_window_id(const gchar *infile, const gchar *outfile)
{
	g_autoptr(GFile) in_file = g_file_new_for_path(infile);
	g_autoptr(GFileInputStream) in_file_stream = g_file_read(in_file, nullptr, nullptr);
	g_autoptr(GDataInputStream) in_data_stream = g_data_input_stream_new(G_INPUT_STREAM(in_file_stream));

	g_autoptr(GFile) out_file = g_file_new_for_path(outfile);
	g_autoptr(GFileOutputStream) out_file_stream = g_file_append_to(out_file, G_FILE_CREATE_PRIVATE, nullptr, nullptr);
	g_autoptr(GDataOutputStream) out_data_stream = g_data_output_stream_new(G_OUTPUT_STREAM(out_file_stream));

	g_autofree gchar *id_name = layout_get_unique_id();

	gchar *line;
	while ((line = g_data_input_stream_read_line(in_data_stream, nullptr, nullptr, nullptr)))
		{
		g_data_output_stream_put_string(out_data_stream, line, nullptr, nullptr);
		g_data_output_stream_put_string(out_data_stream, "\n", nullptr, nullptr);

		if (g_str_has_suffix(line, "<layout"))
			{
			g_free(line);
			line = g_data_input_stream_read_line(in_data_stream, nullptr, nullptr, nullptr);

			g_data_output_stream_put_string(out_data_stream, "id = \"", nullptr, nullptr);
			g_data_output_stream_put_string(out_data_stream, id_name, nullptr, nullptr);
			g_data_output_stream_put_string(out_data_stream, "\"\n", nullptr, nullptr);
			}

		g_free(line);
		}
}

static void layout_menu_window_from_current_cb(GSimpleAction *, GVariant *, gpointer data)
{
	g_autofree gchar *tmp_file_in = create_tmp_config_file();
	if (!tmp_file_in)
		{
		return;
		}

	g_autofree gchar *tmp_file_out = create_tmp_config_file();
	if (!tmp_file_out)
		{
		unlink_file(tmp_file_in);
		return;
		}

	auto *lw = static_cast<LayoutWindow *>(data);
	g_autofree gchar *path = g_strdup(layout_get_path(lw));
	g_autoptr(CollectionData) collection = lw->vf ? lw->vf->collection : nullptr;
	std::vector<LayoutWindow *> existing_windows;
	layout_window_foreach([&existing_windows](LayoutWindow *window) { existing_windows.push_back(window); });
	if (collection)
		{
		collection_ref(collection);
		}
	save_config_to_file(tmp_file_in, options, lw);
	change_window_id(tmp_file_in, tmp_file_out);
	if (load_config_from_file(tmp_file_out, FALSE))
		{
			LayoutWindow *new_window = nullptr;
			layout_window_foreach([&](LayoutWindow *window)
				{
				if (!new_window && std::find(existing_windows.begin(), existing_windows.end(), window) == existing_windows.end())
					new_window = window;
				});
			if (new_window)
				{
				layout_set_path(new_window, path);
				if (collection) layout_set_collection(new_window, collection);
				}
		}

	unlink_file(tmp_file_in);
	unlink_file(tmp_file_out);
}

static void layout_menu_window_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();

	layout_menu_new_window_update(lw);
}

static void layout_menu_window_rename_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();
	RenameWindow *rw;
	GtkWidget *hbox;

	rw = g_new0(RenameWindow, 1);
	rw->lw = lw;

	rw->gd = generic_dialog_new(_("Rename window"), "rename_window", nullptr, FALSE, window_rename_cancel_cb, rw);

	generic_dialog_add_button(rw->gd, GQ_ICON_OK, _("OK"), window_rename_ok_cb, TRUE);
	generic_dialog_add_message(rw->gd, nullptr, _("rename window"), nullptr, FALSE);

	hbox = pref_box_new(rw->gd->vbox, FALSE, GTK_ORIENTATION_HORIZONTAL, 0);
	pref_spacer(hbox, PREF_PAD_INDENT);

	hbox = pref_box_new(rw->gd->vbox, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);

	rw->window_name_entry = gtk_entry_new();
	gtk_widget_set_can_focus(rw->window_name_entry, TRUE);
	gtk_editable_set_editable(GTK_EDITABLE(rw->window_name_entry), TRUE);
	entry_set_text(GTK_ENTRY(rw->window_name_entry), lw->options.id);
	gtk_widget_set_hexpand(rw->window_name_entry, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(rw->window_name_entry, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(hbox), rw->window_name_entry);
	gtk_widget_grab_focus(rw->window_name_entry);
	g_signal_connect_swapped(rw->window_name_entry, "activate", G_CALLBACK(window_rename_ok), rw);

	gtk_window_present(GTK_WINDOW(rw->gd->dialog));
}


void plugin_run_cb(GSimpleAction *, GVariant *parameter, gpointer user_data)
{
    /* parameter is a string key like "foo.desktop" */
    const char *key = g_variant_get_string(parameter, nullptr);

	auto lw = static_cast<LayoutWindow *>(user_data);

	if (!editor_window_flag_set(key))
		layout_exit_fullscreen(lw);

	lw = get_current_layout();

	file_util_start_editor_from_filelist(key, layout_selection_list(lw), lw->vf && lw->vf->collection ? nullptr : layout_get_path(lw), lw->window);


    /* run ed->exec, etc. */
}

static void layout_actions_setup_editors(LayoutWindow *lw)
{
	GMenu *plugins_menu = G_MENU(gtk_builder_get_object(lw->builder, "plugins-submenu"));
	g_menu_remove_all(plugins_menu);

	plugins_menu_populate(plugins_menu, "win.main-win-plugin-run", nullptr, true);
#if HAVE_LUA
	lua_actions_setup(lw, plugins_menu);
#endif
	if (lw->menu_bar) menu_icon_rows_refresh(lw->menu_bar, lw->menu_model);
	if (lw->hamburger_menu_button)
		{
		GtkPopover *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(lw->hamburger_menu_button));
		if (popover) menu_icon_rows_refresh(GTK_WIDGET(popover), lw->menu_model);
		}
}

void create_toolbars(LayoutWindow *lw)
{
	for (gint i = 0; i < TOOLBAR_COUNT; i++)
		{
		auto type = static_cast<ToolbarType>(i);

		if (!lw->toolbar[type])
			{
			layout_actions_toolbar(lw, type);
			layout_toolbar_add_default(lw, type);
			}
		}
}

static void layout_menu_window_delete_cb(GSimpleAction *, GVariant *, gpointer  )
{
	auto lw = get_current_layout();
	DeleteWindow *dw;
	GtkWidget *hbox;

	dw = g_new0(DeleteWindow, 1);
	dw->lw = lw;

	dw->gd = generic_dialog_new(_("Delete window"), "delete_window", nullptr, TRUE, window_delete_cancel_cb, dw);

	generic_dialog_add_button(dw->gd, GQ_ICON_OK, _("OK"), window_delete_ok_cb, TRUE);
	generic_dialog_add_message(dw->gd, nullptr, _("Delete window layout"), nullptr, FALSE);

	hbox = pref_box_new(dw->gd->vbox, FALSE, GTK_ORIENTATION_HORIZONTAL, 0);
	pref_spacer(hbox, PREF_PAD_INDENT);

	GtkWidget *group = pref_box_new(hbox, TRUE, GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_label_new(hbox, lw->options.id);

	gtk_window_present(GTK_WINDOW(dw->gd->dialog));
}

static gboolean layout_editors_reload_idle_cb(gpointer user_data)
{
	auto *layout_editors = static_cast<LayoutEditors *>(user_data);

	if (layout_editors->next_file < layout_editors->desktop_files.size())
		{
		editor_add_desktop_file(layout_editors->desktop_files[layout_editors->next_file++]);
		}

	if (layout_editors->next_file < layout_editors->desktop_files.size()) return G_SOURCE_CONTINUE;

	DEBUG_LOG(DebugCategory::UI, 3, "layout_editors_reload_idle_cb: setup_editors"); // NOTRANSLATE: Diagnostic message.
	editor_table_finish();

	layout_window_foreach([](LayoutWindow *lw)
	{
		layout_actions_setup_editors(lw);
		search_and_run_refresh(lw);
		if (lw->bar_sort_enabled)
			{
			layout_bar_sort_toggle(lw);
			}
	});

	DEBUG_LOG(DebugCategory::UI, 3, "layout_editors_reload_idle_cb: setup_editors done"); // NOTRANSLATE: Diagnostic message.

	/* The toolbars need to be regenerated in case they contain a plugin */
	LayoutWindow *cur_lw = get_current_layout();

	const auto layout_toolbars_apply = [cur_lw](LayoutWindow *lw)
	{
		if (lw == cur_lw) return;

		for (int i = 0; i < TOOLBAR_COUNT; i++)
			{
			layout_toolbar_clear(lw, static_cast<ToolbarType>(i));

			for (GList *work = cur_lw->toolbar_actions[i]; work; work = work->next)
				{
				auto *action_name = static_cast<gchar *>(work->data);

				layout_toolbar_add(lw, static_cast<ToolbarType>(i), action_name);
				}
			}
	};

	if (cur_lw) layout_window_foreach(layout_toolbars_apply);

	layout_editors->desktop_files.clear();
	layout_editors->reload_idle_id = 0;
	return G_SOURCE_REMOVE;
}

static void layout_editors_discover(GTask *task, gpointer, gpointer task_data, GCancellable *cancellable)
{
	auto *discovery = static_cast<EditorDiscovery *>(task_data);
	discovery->result.set_value(editor_load_desktop_files(discovery->directories, cancellable));
	g_task_return_boolean(task, TRUE);
}

static void layout_editors_take_discovery()
{
	auto *discovery = static_cast<EditorDiscovery *>(g_task_get_task_data(layout_editors.discovery_task));
	// Explicit finish requests wait for the worker without reentering the GTK event loop.
	layout_editors.desktop_files = discovery->ready.get();
	layout_editors.next_file = 0;
	g_clear_object(&layout_editors.discovery_task);
	editor_table_clear();
	layout_editors.reload_idle_id = g_idle_add(layout_editors_reload_idle_cb, &layout_editors);
}

static void layout_editors_discovered_cb(GObject *, GAsyncResult *result, gpointer)
{
	// A newer reload or a synchronous finish may already have consumed this request.
	if (G_TASK(result) != layout_editors.discovery_task) return;
	layout_editors_take_discovery();
}

void layout_editors_reload_start()
{
	DEBUG_LOG(DebugCategory::UI, 3, "layout_editors_reload_start"); // NOTRANSLATE: Diagnostic message.

	// The plugin dialog can be opened before the first discovery completes.
	if (!desktop_file_list) editor_table_clear();

	g_clear_handle_id(&layout_editors.reload_idle_id, g_source_remove);
	layout_editors.desktop_files.clear();
	if (layout_editors.discovery_task)
		{
		g_cancellable_cancel(g_task_get_cancellable(layout_editors.discovery_task));
		g_clear_object(&layout_editors.discovery_task);
		}

	g_autoptr(GCancellable) cancellable = g_cancellable_new();
	layout_editors.discovery_task = g_task_new(nullptr, cancellable, layout_editors_discovered_cb, nullptr);
	g_task_set_return_on_cancel(layout_editors.discovery_task, FALSE);
	g_task_set_task_data(layout_editors.discovery_task, new EditorDiscovery,
	                     +[](gpointer data) { delete static_cast<EditorDiscovery *>(data); });
	g_task_run_in_thread(layout_editors.discovery_task, layout_editors_discover);
}

void layout_editors_reload_finish()
{
	if (layout_editors.discovery_task) layout_editors_take_discovery();
	if (layout_editors.reload_idle_id == 0) return;

	DEBUG_LOG(DebugCategory::UI, 3, "layout_editors_reload_finish"); // NOTRANSLATE: Diagnostic message.

	g_source_remove(layout_editors.reload_idle_id);
	while (layout_editors.reload_idle_id != 0)
		{
		layout_editors_reload_idle_cb(&layout_editors);
		}
}

void layout_actions_add_window(LayoutWindow *lw, GtkWidget *window)
{
	GApplication *app = g_application_get_default();

	register_actions_from_table(GTK_APPLICATION(app), window, get_main_actions(), get_keyfile_merged(), lw);
#if HAVE_LUA
	lua_actions_setup(lw, nullptr, window);
#endif
	auto *menu_action = g_action_map_lookup_action(G_ACTION_MAP(window), "main-win-hamburger-menu");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(menu_action), options->hamburger_menu);
	auto *float_action = g_action_map_lookup_action(G_ACTION_MAP(window), "main-win-float-tools");
	g_simple_action_set_state(G_SIMPLE_ACTION(float_action), g_variant_new_boolean(lw->options.tools_float));
	layout_util_sync_archive(lw);
}

GtkWidget *layout_actions_menu_bar(LayoutWindow *lw)
{
	if (lw->menu_bar) return lw->menu_bar;

	lw->menu_bar = gtk_popover_menu_bar_new_from_model(lw->menu_model);
	menu_nested_submenus_setup(lw->menu_bar);
	menu_icon_rows_refresh(lw->menu_bar, lw->menu_model);

	return g_object_ref(lw->menu_bar);
}

GtkWidget *layout_actions_toolbar(LayoutWindow *lw, ToolbarType type)
{
	if (lw->toolbar[type]) return lw->toolbar[type];

	lw->toolbar[type] = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

	return g_object_ref(lw->toolbar[type]);
}

GtkWidget *layout_actions_menu_tool_bar(LayoutWindow *lw)
{
	GtkWidget *toolbar;

	toolbar = layout_actions_toolbar(lw, TOOLBAR_MAIN);
	DEBUG_NAME(toolbar);

	if (lw->menu_tool_bar)
		{
		if (gtk_widget_get_parent(toolbar) != lw->menu_tool_bar)
			{
			widget_remove_from_parent(toolbar);
			gtk_box_append(GTK_BOX(lw->menu_tool_bar), toolbar);
			}

		return lw->menu_tool_bar;
		}

	lw->menu_tool_bar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	gtk_box_append(GTK_BOX(lw->menu_tool_bar), toolbar);

	return g_object_ref(lw->menu_tool_bar);
}

void layout_actions_foreach(LayoutWindow *lw, const LayoutActionFunc &action_func)
{
	if (!lw || !lw->window || !action_func) return;

	g_auto(GStrv) action_names = g_action_group_list_actions(G_ACTION_GROUP(lw->window));
	for (guint i = 0; action_names && action_names[i]; i++)
		{
		GAction *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), action_names[i]);
		if (!action) continue;

		action_func(action);
		}
}

void layout_toolbar_clear(LayoutWindow *lw, ToolbarType type)
{
	g_list_free_full(lw->toolbar_actions[type], g_free);
	lw->toolbar_actions[type] = nullptr;

	if (lw->toolbar[type])
		{
		while (GtkWidget *child = gtk_widget_get_first_child(lw->toolbar[type]))
			{
			gtk_box_remove(GTK_BOX(lw->toolbar[type]), child);
			}
		}
}

void layout_toolbar_add(LayoutWindow *lw, ToolbarType type, const gchar *action_name)
{
	const gchar *tooltip_text = nullptr;
	const gchar *icon_name = nullptr;
	const gchar *button_action_name = action_name;
	g_autofree gchar *plugin_action_name = nullptr;
	GtkWidget *button = nullptr;

	if (!action_name)
		{
		g_abort();
		return;
		}

	if (!lw->toolbar[type])
		{
		g_abort();
		return;
		}

	if (g_strcmp0(action_name, "Separator") == 0) // NOTRANSLATE: Persistent widget or action identifier.
		{
		button = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
		}
	else
		{
		if (g_str_has_suffix(action_name, ".desktop"))
			{
			const EditorDescription *editor = get_editor_by_command(action_name);
			tooltip_text = (editor && editor->name && *editor->name) ? editor->name : action_name;
			icon_name = (editor && editor->icon && *editor->icon) ? editor->icon : GQ_ICON_RUN;
			plugin_action_name = g_strdup_printf("win.main-win-plugin-run::%s", action_name);
			button_action_name = plugin_action_name;
			button = gtk_button_new();
			}
		else
			{
			GAction *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), action_name+4);
			if (action)
				{
				const GVariantType *state_type =
				    g_action_get_state_type(action);

				if (state_type == nullptr)
					{
					/* stateless action */
					button = gtk_button_new(); // !!
					}
				else if (g_variant_type_equal(state_type, G_VARIANT_TYPE_BOOLEAN))
					{
					/* toggle */
					button = gtk_toggle_button_new(); // !!
					}
				else
					{
					/* radio / choice action */
					button = gtk_toggle_button_new(); // !!
					}
				tooltip_text = get_description_for_action_name(action_name);
				}

			else
				{
				GApplication *app = g_application_get_default();
				GAction *action = g_action_map_lookup_action(G_ACTION_MAP(app), action_name + 4);
				if (action)
					{
					const GVariantType *state_type = g_action_get_state_type(action);

					if (state_type == nullptr)
						{
						/* stateless action */
						button = gtk_button_new(); // !!
						}
					else if (g_variant_type_equal(state_type, G_VARIANT_TYPE_BOOLEAN))
						{
						/* toggle */
						button = gtk_toggle_button_new(); // !!
						}
					else
						{
						/* radio / choice action */
						button = gtk_toggle_button_new(); // !!
						}
					tooltip_text = get_description_for_action_name(action_name);
					}
				}
			}
		}

	if (button)
		{
		gtk_widget_add_css_class(button, "flat");
		gtk_widget_set_tooltip_text(button, tooltip_text);

		if (GTK_IS_ACTIONABLE(button))
			{
			gtk_actionable_set_detailed_action_name(GTK_ACTIONABLE(button), button_action_name);
			}

		if (GTK_IS_BUTTON(button))
			{
			GtkWidget *image = ui_image_new_from_icon_name(icon_name ? icon_name : get_icon_for_action_name(action_name));
			gtk_button_set_child(GTK_BUTTON(button), image);
			}

		gtk_box_append(GTK_BOX(lw->toolbar[type]), button);

		lw->toolbar_actions[type] = g_list_append(lw->toolbar_actions[type], g_strdup(action_name));
		}
}

void layout_toolbar_add_default(LayoutWindow *lw, ToolbarType type)
{
	if (type >= TOOLBAR_COUNT) return;

	switch (type)
		{
		case TOOLBAR_MAIN:
			layout_toolbar_add(lw, type, "win.main-win-thumbnails");
			layout_toolbar_add(lw, type, "win.main-win-back");
			layout_toolbar_add(lw, type, "win.main-win-forward");
			layout_toolbar_add(lw, type, "win.main-win-up");
			layout_toolbar_add(lw, type, "win.main-win-home");
			layout_toolbar_add(lw, type, "win.main-win-refresh");
			layout_toolbar_add(lw, type, "win.main-win-zoom-in");
			layout_toolbar_add(lw, type, "win.main-win-zoom-out");
			layout_toolbar_add(lw, type, "win.main-win-zoom-fit");
			layout_toolbar_add(lw, type, "win.main-win-zoom-1-1");
			layout_toolbar_add(lw, type, "app.preferences");
			layout_toolbar_add(lw, type, "win.main-win-float-tools");
			break;
		case TOOLBAR_STATUS:
			layout_toolbar_add(lw, type, "win.main-win-exif-rotate");
			layout_toolbar_add(lw, type, "win.main-win-show-info-pixel");
			layout_toolbar_add(lw, type, "win.main-win-use-color-profiles");
			layout_toolbar_add(lw, type, "win.main-win-save-metadata");
			break;
		default:
			break;
		}
}


void layout_toolbar_write_config(LayoutWindow *lw, ToolbarType type, RcString &rc)
{
	const gchar *name = toolbar_type_config_name(type);

	WRITE_NL(); WRITE_FORMAT_STRING("<%s>", name);
	rc.indent++;
	WRITE_NL(); WRITE_STRING("<clear/>");
	for (GList *work = lw->toolbar_actions[type]; work; work = work->next)
		{
		auto *action = static_cast<gchar *>(work->data);
		WRITE_NL(); WRITE_STRING("<toolitem ");
		WRITE_CHAR_FULL("action", action);
		WRITE_STRING("/>");
		}
	rc.indent--;
	WRITE_NL(); WRITE_FORMAT_STRING("</%s>", name);
}

void layout_toolbar_add_from_config(LayoutWindow *lw, ToolbarType type, const char **attribute_names, const char **attribute_values)
{
	g_autofree gchar *action = nullptr;

	while (*attribute_names)
		{
		const gchar *option = *attribute_names++;
		const gchar *value = *attribute_values++;

		if (READ_CHAR_FULL("action", action)) continue;

		config_file_error((std::string("Unknown attribute: ") + option + " = " + value).c_str()); // NOTRANSLATE: Diagnostic message.
		}

	layout_toolbar_add(lw, type, action);
}

/*
 *-----------------------------------------------------------------------------
 * misc
 *-----------------------------------------------------------------------------
 */

void layout_util_status_update_write(LayoutWindow *lw)
{
	constexpr auto action_name = "win.main-win-save-metadata";
	gint n = metadata_queue_length();

	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-save-metadata");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (n > 0));

	const gchar *icon_name = n > 0 ? GQ_ICON_SAVE_AS : GQ_ICON_SAVE;
	g_autofree const gchar *icon_tooltip= n > 0 ? g_strdup_printf(_("Number of files with unsaved metadata: %d"),n) : g_strdup(_("No unsaved metadata"));

	for (int i = 0; i < TOOLBAR_COUNT; i++) // NOLINT(modernize-loop-convert)
		{
		if (!lw->toolbar[i]) continue;

		for (GtkWidget *widget = gtk_widget_get_first_child(lw->toolbar[i]);
		     widget;
		     widget = gtk_widget_get_next_sibling(widget))
			{
			if (!GTK_IS_BUTTON(widget) || !GTK_IS_ACTIONABLE(widget)) continue;
			if (g_strcmp0(gtk_actionable_get_action_name(GTK_ACTIONABLE(widget)), action_name) != 0) continue;

			GtkWidget *image = gtk_button_get_child(GTK_BUTTON(widget));
			if (GTK_IS_IMAGE(image))
				{
				ui_image_set_from_icon_name(GTK_IMAGE(image), icon_name);
				}

			gtk_widget_set_tooltip_text(widget, icon_tooltip);
			}
		}
}

void layout_util_status_update_write_all()
{
	layout_window_foreach(layout_util_status_update_write);
}

static void layout_toolbar_set_action_tooltip(LayoutWindow *lw, const gchar *action_name, const gchar *tooltip)
{
	for (GtkWidget *toolbar : lw->toolbar)
		{
		if (!toolbar) continue;

		for (GtkWidget *widget = gtk_widget_get_first_child(toolbar);
		     widget;
		     widget = gtk_widget_get_next_sibling(widget))
			{
			if (!GTK_IS_ACTIONABLE(widget)) continue;
			if (g_strcmp0(gtk_actionable_get_action_name(GTK_ACTIONABLE(widget)), action_name) != 0) continue;

			gtk_widget_set_tooltip_text(widget, tooltip);
			}
		}
}

void layout_util_sync_color(LayoutWindow *lw)
{
	GAction *action;
	gint input = 0;
	gboolean use_color;
	gboolean use_image = FALSE;

	if (!layout_image_color_profile_get(lw, input, use_image)) return;

	use_color = layout_image_color_profile_get_use(lw);

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-use-color-profiles");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(use_color));

#if HAVE_LCMS
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(use_color));

	if (const auto status = layout_image_color_profile_get_status(lw); status.has_value())
		{
		g_autofree gchar *buf = g_strdup_printf(_("Image profile: %s\nScreen profile: %s"),
		                                        status->image_profile.c_str(), status->screen_profile.c_str());

		layout_toolbar_set_action_tooltip(lw, "win.main-win-use-color-profiles", buf);
		}
	else
		{
		layout_toolbar_set_action_tooltip(lw, "win.main-win-use-color-profiles", _("Click to enable color management"));
		}
#else
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(FALSE));
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), FALSE);
	layout_toolbar_set_action_tooltip(lw, "win.main-win-use-color-profiles", _("Color profiles not supported"));
#endif

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-use-image-profile");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(use_image));
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), use_color);

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-color-profile");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_int32(input));
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), use_color && !use_image);

	color_profiles_menu_populate(lw, "win.main-win-color-profile");

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-grayscale");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(layout_image_get_desaturate(lw)));
}

void layout_util_sync_archive(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;
	auto *fd = lw->image ? layout_image_get_fd(lw) : nullptr;
	const bool enabled = HAVE_ARCHIVE && fd && fd->format_class == FORMAT_CLASS_ARCHIVE;
	for (auto *window : {lw->window, lw->tools, lw->full_screen ? lw->full_screen->window : nullptr})
		{
		if (!window) continue;
		auto *action = g_action_map_lookup_action(G_ACTION_MAP(window), "main-win-open-archive");
		if (action) g_simple_action_set_enabled(G_SIMPLE_ACTION(action), enabled);
		}
}

void layout_util_sync_file_filter(LayoutWindow *lw)
{
	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-show-file-filter");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.show_file_filter));
}

void layout_util_sync_marks(LayoutWindow *lw)
{
	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-show-marks");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.show_marks));
}

static void layout_util_sync_views(LayoutWindow *lw)
{
	GAction *action;
	OsdShowFlags osd_flags = image_osd_get(lw->image);

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-folder-tree");
		if (lw->options.dir_view_type == DIRVIEW_LIST)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(FALSE));
			}
		else
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(TRUE));
			}

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-split-mode");
		if (lw->split_mode == SPLIT_NONE)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("none"));
			}
		else if (lw->split_mode == SPLIT_VERT)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("vertical"));
			}
		else if (lw->split_mode == SPLIT_HOR)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("horizontal"));
			}
		else if (lw->split_mode == SPLIT_TRIPLE)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("triple"));
			}
		else if (lw->split_mode == SPLIT_QUAD)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("quad"));
			}
		else
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("none"));
			}
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-split-next-pane");

		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), !(lw->split_mode == SPLIT_NONE));
		action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-split-previous-pane");
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), !(lw->split_mode == SPLIT_NONE));
		action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-split-up-pane");
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), !(lw->split_mode == SPLIT_NONE));
		action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-split-down-pane");
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), !(lw->split_mode == SPLIT_NONE));


	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-connected-zoom-menu");
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), lw->split_mode != SPLIT_NONE);

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-split-pane-sync");
		g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.split_pane_sync));
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-view-mode");

		if (lw->options.file_view_type == FILEVIEW_LIST)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("list"));
			}
		else
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("icons"));
			}
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-nearest-above-200");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(options->image.nearest_above_200));
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-crop-portrait");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(options->rectangle_draw_portrait));
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-crop");
		if (options->rectangle_draw_aspect_ratio == RECTANGLE_DRAW_ASPECT_RATIO_NONE)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("none"));
			}
		else if (options->rectangle_draw_aspect_ratio == RECTANGLE_DRAW_ASPECT_RATIO_ONE_ONE)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("1-1"));
			}
		else if (options->rectangle_draw_aspect_ratio == RECTANGLE_DRAW_ASPECT_RATIO_FOUR_THREE)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("4-3"));
			}
		else if (options->rectangle_draw_aspect_ratio == RECTANGLE_DRAW_ASPECT_RATIO_THREE_TWO)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("3-2"));
			}
		else if (options->rectangle_draw_aspect_ratio == RECTANGLE_DRAW_ASPECT_RATIO_SIXTEEN_NINE)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("16-9"));
			}
		else
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("none"));
			}
			
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-osd");
		if (options->overlay_screen_display_selected_profile == OVERLAY_SCREEN_DISPLAY_1)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("1"));
			}
		else if (options->overlay_screen_display_selected_profile == OVERLAY_SCREEN_DISPLAY_2)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("2"));
			}
		else if (options->overlay_screen_display_selected_profile == OVERLAY_SCREEN_DISPLAY_3)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("3"));
			}
		else if (options->overlay_screen_display_selected_profile == OVERLAY_SCREEN_DISPLAY_4)
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("4"));
			}
		else
			{
			g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string("1"));
			}
	for (auto *window : {lw->window, lw->tools})
		{
		if (!window) continue;
		action = g_action_map_lookup_action(G_ACTION_MAP(window), "main-win-float-tools");
		g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.tools_float));
		}
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-info-sidebar");
		g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(layout_bar_enabled(lw)));
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-sort-manager");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(layout_bar_sort_enabled(lw)));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-hide-selectable-toolbars");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.selectable_toolbars_hidden));
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-show-info-pixel");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.show_info_pixel));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-slideshow");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(layout_image_slideshow_active(lw)));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-ignore-alpha");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.ignore_alpha));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-animate");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.animate));
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-image-overlay");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(osd_flags != OSD_SHOW_NOTHING));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-image-histogram");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(osd_flags & OSD_SHOW_HISTOGRAM));
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-show-histogram");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(osd_flags & OSD_SHOW_HISTOGRAM));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-exif-rotate");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(options->image.exif_rotate_enable));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-over-under-exposed");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(options->overunderexposed));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-draw-rectangle");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(options->draw_rectangle));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-rectangular-selection");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(options->collections.rectangular_selection));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-show-file-filter");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.show_file_filter));

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-hide-bars");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.bars_state.hidden));

	if (osd_flags & OSD_SHOW_HISTOGRAM)
		{
		action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-histogram-channel");
		g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string(histogram_channel_to_string(image_osd_histogram_get_channel(lw->image))));

		action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-histogram-mode");
		g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string(histogram_mode_to_string(image_osd_histogram_get_mode(lw->image))));
		}

//	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-connect-zoom-menu");
//	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (lw->split_mode != SPLIT_NONE));

	g_autofree char *exiftran = g_find_program_in_path("exiftran");
	g_autofree char *mogrify  = g_find_program_in_path("mogrify");

	bool is_write_rotation =
	    (exiftran != nullptr) &&
	    (mogrify  != nullptr) &&
	    !options->metadata.write_orientation;

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-write-rotation");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), is_write_rotation);
	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-write-rotation-keep-date");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), is_write_rotation);

	action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-stereo");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string(stereo_mode_to_string(layout_image_stereo_pixbuf_get(lw))));

	layout_util_sync_marks(lw);
	layout_util_sync_color(lw);
	layout_image_set_ignore_alpha(lw, lw->options.ignore_alpha);

	overlay_screen_display_profile_set(options->overlay_screen_display_selected_profile);
}

void layout_util_sync_thumb(LayoutWindow *lw)
{
	if (!lw || !lw->window) return;

	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-thumbnails");
	if (!action) return;

	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.show_thumbnails));
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), lw->options.file_view_type == FILEVIEW_LIST);
}

void layout_util_sync(LayoutWindow *lw)
{
	layout_util_sync_views(lw);
	layout_util_sync_thumb(lw);
	diagnostic_report_refresh();
}

/*
 *-----------------------------------------------------------------------------
 * sidebars
 *-----------------------------------------------------------------------------
 */

static gboolean layout_bar_enabled(LayoutWindow *lw)
{
	return lw->bar && gtk_widget_get_visible(lw->bar);
}

static void layout_bar_destroyed(GtkWidget *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	lw->bar = nullptr;
/*
    do not call layout_util_sync_views(lw) here
    this is called either when whole layout is destroyed - no need for update
    or when the bar is replaced - sync is called by upper function at the end of whole operation

*/
}

static void layout_bar_set_default(LayoutWindow *lw)
{
	GtkWidget *bar;

	if (!lw->utility_box) return;

	bar = bar_new(lw);
	DEBUG_NAME(bar);

	layout_bar_set(lw, bar);

	bar_populate_default(bar);
}

static void layout_bar_close(LayoutWindow *lw)
{
	if (lw->bar)
		{
		bar_close(lw->bar);
		lw->bar = nullptr;
		}
}


void layout_bar_set(LayoutWindow *lw, GtkWidget *bar)
{
	if (!lw->utility_box) return;

	layout_bar_close(lw); /* if any */

	if (!bar) return;
	lw->bar = bar;

	g_signal_connect(G_OBJECT(lw->bar), "destroy",
			 G_CALLBACK(layout_bar_destroyed), lw);

	gtk_paned_set_end_child(GTK_PANED(lw->utility_paned), lw->bar);

	bar_set_fd(lw->bar, layout_image_get_fd(lw));
}

void layout_bar_toggle(LayoutWindow *lw)
{
	if (layout_bar_enabled(lw))
		{
		gtk_widget_set_visible(lw->bar, FALSE);
		}
	else
		{
		if (!lw->bar)
			{
			layout_bar_set_default(lw);
			}
		gtk_widget_set_visible(lw->bar, TRUE);
		bar_set_fd(lw->bar, layout_image_get_fd(lw));
		}
	layout_util_sync_views(lw);
}

static void layout_bar_new_image(LayoutWindow *lw)
{
	if (!layout_bar_enabled(lw)) return;

	bar_set_fd(lw->bar, layout_image_get_fd(lw));
}

static void layout_bar_new_selection(LayoutWindow *lw, gint count)
{
	if (!layout_bar_enabled(lw)) return;

	bar_notify_selection(lw->bar, count);
}

static gboolean layout_bar_sort_enabled(LayoutWindow *lw)
{
	return lw->bar_sort && gtk_widget_get_visible(lw->bar_sort);
}


static void layout_bar_sort_destroyed(GtkWidget *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);

	lw->bar_sort = nullptr;

/*
    do not call layout_util_sync_views(lw) here
    this is called either when whole layout is destroyed - no need for update
    or when the bar is replaced - sync is called by upper function at the end of whole operation

*/
}

static void layout_bar_sort_set_default(LayoutWindow *lw)
{
	GtkWidget *bar;

	if (!lw->utility_box) return;

	bar = bar_sort_new_default(lw);

	layout_bar_sort_set(lw, bar);
}

static void layout_bar_sort_close(LayoutWindow *lw)
{
	if (lw->sort_manager_restore_id)
		{
		gtk_widget_remove_tick_callback(lw->sort_manager_paned, lw->sort_manager_restore_id);
		lw->sort_manager_restore_id = 0;
		}
	if (lw->bar_sort)
		{
		bar_sort_close(lw->bar_sort);
		lw->bar_sort = nullptr;
		}
}

static void layout_bar_sort_restore_width(GtkWidget *, GParamSpec *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	if (lw->sort_manager_restore_id || !layout_bar_sort_enabled(lw)) return;

	lw->sort_manager_restore_id = gtk_widget_add_tick_callback(lw->sort_manager_paned,
		[](GtkWidget *widget, GdkFrameClock *, gpointer data) -> gboolean
			{
			auto *lw = static_cast<LayoutWindow *>(data);
			if (!layout_bar_sort_enabled(lw))
				{
				lw->sort_manager_restore_id = 0;
				return G_SOURCE_REMOVE;
				}
			const int width = gtk_widget_get_width(widget);
			if (width <= 0 || gtk_widget_get_width(lw->bar_sort) <= 0) return G_SOURCE_CONTINUE;
			// GtkPaned's end allocation includes the separator, keeping round trips exact.
			gtk_paned_set_position(GTK_PANED(widget), std::max(0, width - lw->options.sort_manager_width));
			lw->sort_manager_restore_id = 0;
			return G_SOURCE_REMOVE;
			}, lw, nullptr);
}

void layout_bar_sort_set(LayoutWindow *lw, GtkWidget *bar)
{
	if (!lw->utility_box) return;

	layout_bar_sort_close(lw); /* if any */

	if (!bar) return;
	lw->bar_sort = bar;

	g_signal_connect(G_OBJECT(lw->bar_sort), "destroy",
			 G_CALLBACK(layout_bar_sort_destroyed), lw);

	gtk_widget_set_halign(lw->bar_sort, GTK_ALIGN_FILL);
	gtk_widget_set_hexpand(lw->bar_sort, FALSE);
	gtk_paned_set_end_child(GTK_PANED(lw->sort_manager_paned), lw->bar_sort);
	g_signal_connect(lw->bar_sort, "notify::visible", G_CALLBACK(layout_bar_sort_restore_width), lw);
	layout_bar_sort_restore_width(nullptr, nullptr, lw);
}

void layout_bar_sort_toggle(LayoutWindow *lw)
{
	if (layout_bar_sort_enabled(lw))
		{
		gtk_widget_set_visible(lw->bar_sort, FALSE);
		}
	else
		{
		if (!lw->bar_sort)
			{
			layout_bar_sort_set_default(lw);
			}
		gtk_widget_set_visible(lw->bar_sort, TRUE);
		}
	layout_util_sync_views(lw);
}

static void layout_bars_hide_toggle(LayoutWindow *lw)
{
	if (lw->options.bars_state.hidden)
		{
		lw->options.bars_state.hidden = FALSE;
		if (lw->options.bars_state.sort)
			{
			if (lw->bar_sort)
				{
				gtk_widget_set_visible(lw->bar_sort, TRUE);
				}
			else
				{
				layout_bar_sort_set_default(lw);
				}
			}
		if (lw->options.bars_state.info)
			{
			gtk_widget_set_visible(lw->bar, TRUE);
			}
		layout_tools_float_set(lw, lw->options.tools_float,
									lw->options.bars_state.tools_hidden);
		}
	else
		{
		lw->options.bars_state.hidden = TRUE;
		lw->options.bars_state.sort = layout_bar_sort_enabled(lw);
		lw->options.bars_state.info = layout_bar_enabled(lw);
		lw->options.bars_state.tools_float = lw->options.tools_float;
		lw->options.bars_state.tools_hidden = lw->options.tools_hidden;

		if (lw->bar)
			{
			gtk_widget_set_visible(lw->bar, FALSE);
			}

		if (lw->bar_sort)
			gtk_widget_set_visible(lw->bar_sort, FALSE);
		layout_tools_float_set(lw, lw->options.tools_float, TRUE);
		}

	layout_util_sync_views(lw);
}

void layout_bars_new_image(LayoutWindow *lw)
{
	layout_bar_new_image(lw);

	if (lw->exif_window) advanced_exif_set_fd(lw->exif_window, layout_image_get_fd(lw));

	/* this should be called here to handle the metadata edited in bars */
	if (options->metadata.confirm_on_image_change)
		metadata_write_queue_confirm(FALSE, nullptr);
}

void layout_bars_new_selection(LayoutWindow *lw, gint count)
{
	layout_bar_new_selection(lw, count);
}

GtkWidget *layout_bars_prepare(LayoutWindow *lw, GtkWidget *image)
{
	if (lw->utility_box) return lw->utility_box;
	lw->utility_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_GAP);
	lw->sort_manager_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	gtk_widget_set_hexpand(lw->sort_manager_paned, TRUE);
	gtk_widget_set_vexpand(lw->sort_manager_paned, TRUE);
	gtk_paned_set_wide_handle(GTK_PANED(lw->sort_manager_paned), TRUE);
	gtk_paned_set_resize_start_child(GTK_PANED(lw->sort_manager_paned), TRUE);
	gtk_paned_set_resize_end_child(GTK_PANED(lw->sort_manager_paned), FALSE);
	gtk_paned_set_shrink_end_child(GTK_PANED(lw->sort_manager_paned), FALSE);
	g_signal_connect(lw->sort_manager_paned, "notify::position",
	                 G_CALLBACK(+[](GObject *object, GParamSpec *, gpointer data)
		{
		auto *lw = static_cast<LayoutWindow *>(data);
		if (lw->sort_manager_restore_id || !layout_bar_sort_enabled(lw) ||
		    !gtk_widget_get_mapped(GTK_WIDGET(object))) return;
		const int width = gtk_widget_get_width(GTK_WIDGET(object)) - gtk_paned_get_position(GTK_PANED(object));
		if (width > 0) lw->options.sort_manager_width = width;
		}), lw);
	gtk_box_append(GTK_BOX(lw->utility_box), lw->sort_manager_paned);
	lw->utility_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	DEBUG_NAME(lw->utility_paned);
	gtk_widget_set_hexpand(lw->utility_paned, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(lw->utility_box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(lw->utility_paned, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(lw->utility_box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_paned_set_start_child(GTK_PANED(lw->sort_manager_paned), lw->utility_paned);

	/* Prevent the info sidebar being minimized to invisible
	 */
	gtk_paned_set_wide_handle(GTK_PANED(lw->utility_paned), TRUE);
	gtk_paned_set_resize_end_child(GTK_PANED(lw->utility_paned), FALSE);

	gtk_paned_set_start_child(GTK_PANED(lw->utility_paned), image);



	return g_object_ref(lw->utility_box);
}

void layout_bars_close(LayoutWindow *lw)
{
	layout_bar_sort_close(lw);
	layout_bar_close(lw);
}

static gboolean layout_exif_window_destroy(GtkWidget *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	lw->exif_window = nullptr;

	return TRUE;
}

void layout_exif_window_new(LayoutWindow *lw)
{
	if (lw->exif_window) return;

	lw->exif_window = advanced_exif_new(lw);
	if (!lw->exif_window) return;
	g_signal_connect(G_OBJECT(lw->exif_window), "destroy",
			 G_CALLBACK(layout_exif_window_destroy), lw);
	advanced_exif_set_fd(lw->exif_window, layout_image_get_fd(lw));
}

static void layout_search_and_run_window_new(LayoutWindow *lw)
{
	if (lw->sar_window)
		{
		gtk_window_present(GTK_WINDOW(lw->sar_window));
		return;
		}

	lw->sar_window = search_and_run_new(lw);
}

/* const ActionDef app_actions[] =
 */
#include "layout-util-app-actions.inc"

/* const ActionDef main_actions[] =
 */
static void layout_similarity_algorithm_cb(GSimpleAction *, GVariant *parameter, gpointer)
{
	const gchar *algorithm = g_variant_get_string(parameter, nullptr);
	if (g_str_equal(algorithm, "phash")) dupe_set_similarity_algorithm(TRUE);
	else if (g_str_equal(algorithm, "standard")) dupe_set_similarity_algorithm(FALSE);
	else log_printf(_("Unknown similarity algorithm: %s\n"), algorithm);
}

#include "layout-util-main-actions.inc"

void register_main_window_actions(GtkApplication *app,  LayoutWindow *lw)
{
	GKeyFile *accels_keyfile = get_keyfile_merged();

	register_actions_from_table(app, lw->window, main_actions, accels_keyfile, lw);
	layout_menu_new_window_update(lw);
}

const ActionDef *get_app_actions()
{
	return app_actions;
}


const ActionDef *get_main_actions()
{
	return main_actions;
}

void register_app_actions(GtkApplication *app)
{
	register_actions_from_table(app, nullptr, app_actions, get_keyfile_merged(), nullptr);
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
