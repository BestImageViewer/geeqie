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

#include "img-view.h"

#include <algorithm>
#include <memory>
#include <vector>

#include <gdk/gdk.h>
#include <glib-object.h>
#include <gtk/gtk.h>

#include "accelerators.h"
#include "actions.h"
#include "collect-io.h"
#include "collect.h"
#include "compat.h"
#include "dnd.h"
#include "editors.h"
#include "filedata.h"
#include "fullscreen.h"
#include "geometry.h"
#include "image-load.h"
#include "image-overlay.h"
#include "image.h"
#include "intl.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "menu.h"
#include "misc.h"
#include "options.h"
#include "pixbuf-renderer.h"
#include "pixbuf-util.h"
#include "print.h"
#include "slideshow.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-utildlg.h"
#include "utilops.h"
#include "window.h"

namespace
{

struct ViewWindow
{
	GtkWidget *window;
	gint64 image_click_fullscreen_time;
	ImageWindow *imd;
	FullScreenData *fs;
	SlideShow *ss;

	GList *list;
	GList *list_pointer;
};


std::vector<ViewWindow *> view_window_list;

constexpr auto VIEW_WINDOW_DATA_KEY = "view-window";

} // namespace

static void image_pop_menu_collections_cb(GSimpleAction *, GVariant *parameter, gpointer data);
static void view_popup_menu(ViewWindow *vw, GtkWidget *parent = nullptr, gdouble x = 0, gdouble y = 0);
static void view_fullscreen_toggle(ViewWindow *vw, gboolean force_off);
static void view_overlay_toggle(GSimpleAction *, GVariant *, gpointer data);

static void view_slideshow_next(ViewWindow *vw);
static void view_slideshow_prev(ViewWindow *vw);
static void view_slideshow_start(ViewWindow *vw);
static void view_slideshow_stop(ViewWindow *vw);

static void view_window_close(ViewWindow *vw);

static void view_window_notify_cb(FileData *fd, NotifyType type, gpointer data);
static void view_window_dnd_init(ViewWindow *vw);

/*
 *-----------------------------------------------------------------------------
 * misc
 *-----------------------------------------------------------------------------
 */

static ImageWindow *view_window_active_image(ViewWindow *vw)
{
	if (vw->fs) return vw->fs->imd;

	return vw->imd;
}

static void view_window_set_list(ViewWindow *vw, GList *list)
{

	file_data_list_free(vw->list);
	vw->list = nullptr;
	vw->list_pointer = nullptr;

	vw->list = filelist_copy(list);
}

static gboolean view_window_contains_collection(ViewWindow *vw)
{
	CollectionData *cd;
	CollectInfo *info;

	cd = image_get_collection(view_window_active_image(vw), &info);

	return (cd && info);
}

static void view_collection_step(ViewWindow *vw, gboolean next)
{
	ImageWindow *imd = view_window_active_image(vw);
	CollectionData *cd;
	CollectInfo *info;
	CollectInfo *read_ahead_info = nullptr;

	cd = image_get_collection(imd, &info);

	if (!cd || !info) return;

	if (next)
		{
		info = collection_next_by_info(cd, info);
		if (options->image.enable_read_ahead)
			{
			read_ahead_info = collection_next_by_info(cd, info);
			if (!read_ahead_info) read_ahead_info = collection_prev_by_info(cd, info);
			}
		}
	else
		{
		info = collection_prev_by_info(cd, info);
		if (options->image.enable_read_ahead)
			{
			read_ahead_info = collection_prev_by_info(cd, info);
			if (!read_ahead_info) read_ahead_info = collection_next_by_info(cd, info);
			}
		}

	if (info)
		{
		image_change_from_collection(imd, cd, info, image_zoom_get_default(imd));

		if (read_ahead_info) image_prebuffer_set(imd, read_ahead_info->fd);
		}

}

static void view_collection_step_to_end(ViewWindow *vw, gboolean last)
{
	ImageWindow *imd = view_window_active_image(vw);
	CollectionData *cd;
	CollectInfo *info;
	CollectInfo *read_ahead_info = nullptr;

	cd = image_get_collection(imd, &info);

	if (!cd || !info) return;

	if (last)
		{
		info = collection_get_last(cd);
		if (options->image.enable_read_ahead) read_ahead_info = collection_prev_by_info(cd, info);
		}
	else
		{
		info = collection_get_first(cd);
		if (options->image.enable_read_ahead) read_ahead_info = collection_next_by_info(cd, info);
		}

	if (info)
		{
		image_change_from_collection(imd, cd, info, image_zoom_get_default(imd));
		if (read_ahead_info) image_prebuffer_set(imd, read_ahead_info->fd);
		}
}

static void view_list_step(ViewWindow *vw, gboolean next)
{
	ImageWindow *imd = view_window_active_image(vw);
	FileData *fd;
	GList *work;
	GList *work_ahead;

	if (!vw->list) return;

	fd = image_get_fd(imd);
	if (!fd) return;

	if (g_list_position(vw->list, vw->list_pointer) >= 0)
		{
		work = vw->list_pointer;
		}
	else
		{
		work = g_list_find(vw->list, fd);
		}
	if (!work) return;

	work_ahead = nullptr;
	if (next)
		{
		work = work->next;
		if (work) work_ahead = work->next;
		}
	else
		{
		work = work->prev;
		if (work) work_ahead = work->prev;
		}

	if (!work) return;

	vw->list_pointer = work;
	fd = static_cast<FileData *>(work->data);
	image_change_fd(imd, fd, image_zoom_get_default(imd));

	if (options->image.enable_read_ahead && work_ahead)
		{
		auto next_fd = static_cast<FileData *>(work_ahead->data);
		image_prebuffer_set(imd, next_fd);
		}
}

static void view_list_step_to_end(ViewWindow *vw, gboolean last)
{
	ImageWindow *imd = view_window_active_image(vw);
	FileData *fd;
	GList *work;
	GList *work_ahead;

	if (!vw->list) return;

	if (last)
		{
		work = g_list_last(vw->list);
		work_ahead = work->prev;
		}
	else
		{
		work = vw->list;
		work_ahead = work->next;
		}

	vw->list_pointer = work;
	fd = static_cast<FileData *>(work->data);
	image_change_fd(imd, fd, image_zoom_get_default(imd));

	if (options->image.enable_read_ahead && work_ahead)
		{
		auto next_fd = static_cast<FileData *>(work_ahead->data);
		image_prebuffer_set(imd, next_fd);
		}
}

static void view_step_next(ViewWindow *vw)
{
	if (vw->ss)
		{
		view_slideshow_next(vw);
		}
	else if (vw->list)
		{
		view_list_step(vw, TRUE);
		}
	else
		{
		view_collection_step(vw, TRUE);
		}
}

static void view_step_next_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	view_step_next(vw);
}

static void view_step_prev(ViewWindow *vw)
{
	if (vw->ss)
		{
		view_slideshow_prev(vw);
		}
	else if (vw->list)
		{
		view_list_step(vw, FALSE);
		}
	else
		{
		view_collection_step(vw, FALSE);
		}
}

static void view_step_prev_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	view_step_prev(vw);
}

template<gboolean last>
static void view_step_to_end(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	if (vw->list)
		{
		view_list_step_to_end(vw, last);
		}
	else
		{
		view_collection_step_to_end(vw, last);
		}
}

template<gboolean in>
static void view_zoom_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	ImageWindow *imd = view_window_active_image(vw);

	if (in)
		{
		image_zoom_adjust(imd, get_zoom_increment());
		}
	else
		{
		image_zoom_adjust(imd, -get_zoom_increment());
		}
}

template<int value>
static void view_zoom_set_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	ImageWindow *imd = view_window_active_image(vw);

	image_zoom_set(imd, value);
}

template<gboolean vertical>
static void view_zoom_set_fill_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	ImageWindow *imd = view_window_active_image(vw);

	image_zoom_set_fill_geometry(imd, vertical);
}

static void view_reload_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	ImageWindow *imd = view_window_active_image(vw);

	image_reload(imd);
}

static void view_slideshow_start_stop_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	if (vw->ss)
		{
		vw->ss->pause_toggle();
		}

}

static void view_slideshow_pause_toggle_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	if (vw->ss)
		{
		view_slideshow_stop(vw);
		}
	else
		{
		view_slideshow_start(vw);
		}
}

static void view_escape_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	if (vw->fs)
		{
		view_fullscreen_toggle(vw, TRUE);
		}
	else
		{
		view_window_close(vw);
		}
}

static void view_help_cb(GSimpleAction *, GVariant *, gpointer)
{
	help_window_show("GuideOtherWindowsImageWindow.html"); // NOTRANSLATE: Documentation filename.
}

/*
 *-----------------------------------------------------------------------------
 * view window keyboard
 *-----------------------------------------------------------------------------
 */


template<int x_step, int y_step, GdkModifierType modifiers>
static void view_pan_action_cb(GSimpleAction *action, GVariant *, gpointer data)
{
	auto *vw = static_cast<ViewWindow *>(data);
	gint x = x_step;
	gint y = y_step;
	keyboard_scroll_calc(x, y, modifiers, g_str_hash(g_action_get_name(G_ACTION(action))),
	                     static_cast<guint32>(g_get_monotonic_time() / 1000));
	image_scroll(view_window_active_image(vw), x, y);
}

static gboolean view_window_key_press_cb(GtkEventControllerKey *controller, guint keyval, guint, GdkModifierType state, gpointer data)
{
	auto *vw = static_cast<ViewWindow *>(data);
	auto *image = view_window_active_image(vw);
	auto *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	auto *root = gtk_widget_get_root(widget);
	auto *focus = root ? gtk_root_get_focus(root) : nullptr;
	if (image && focus && (focus == image->frame || focus == image->pr || focus == image->view || focus == image->widget))
		return activate_context_shortcut(vw->window, get_image_actions(), keyval, state);
	return FALSE;
}

/*
 *-----------------------------------------------------------------------------
 * view window main routines
 *-----------------------------------------------------------------------------
 */
static void button_cb(ImageWindow *imd, GqMouseButtonEvent *event, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	switch (event->button)
		{
		case GDK_BUTTON_PRIMARY:
			{
			const auto action = image_click_get_action(options, true, event->press_count);
			switch (action)
				{
				case IMAGE_CLICK_NEXT:
					view_step_next(vw);
					break;
				case IMAGE_CLICK_ACTION:
					image_click_run_action(vw->window, options->image_click_command_standalone);
					break;
				case IMAGE_CLICK_OPEN:
					image_open_displayed_item(imd);
					break;
				case IMAGE_CLICK_FULLSCREEN:
					if (image_click_fullscreen_allowed(vw->image_click_fullscreen_time)) view_fullscreen_toggle(vw, FALSE);
					break;
				default:
					break;
				}
			break;
			}
		case GDK_BUTTON_MIDDLE:
			if (image_click_navigation_enabled(options, true)) view_step_prev(vw);
			break;
		case GDK_BUTTON_SECONDARY:
			view_popup_menu(vw, GTK_WIDGET(imd->pr), event->x, event->y);
			break;
		default:
			break;
		}
}

static void scroll_cb(ImageWindow *imd, const GqScrollEvent *event, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	if (event->direction == GDK_SCROLL_SMOOTH)
		{
		if (event->state & GDK_CONTROL_MASK)
			{
			const gdouble increment = image_smooth_scroll_zoom_delta(imd, event->dy, get_zoom_increment());
			if (increment != 0.0)
				{
				image_zoom_adjust_at_point(imd, increment, event->x, event->y);
				}
			}
		else
			{
			gint x;
			gint y;
			image_smooth_scroll_get_deltas(imd, event->dx, event->dy, 10.0, x, y);
			if (x != 0 || y != 0) image_scroll(imd, x, y);
			}
		return;
		}

	if ((event->state & GDK_CONTROL_MASK) ||
				(imd->mouse_wheel_mode && !image_click_navigation_enabled(options, true)))
		{
		switch (event->direction)
			{
			case GDK_SCROLL_UP:
				image_zoom_adjust_at_point(imd, get_zoom_increment(), event->x, event->y);
				break;
			case GDK_SCROLL_DOWN:
				image_zoom_adjust_at_point(imd, -get_zoom_increment(), event->x, event->y);
				break;
			default:
				break;
			}
		}
	else if ( (event->state & GDK_SHIFT_MASK) != static_cast<guint>(options->mousewheel_scrolls))
		{
		image_mousewheel_scroll(imd, event->direction);
		}
	else
		{
		const gint steps = image_scroll_navigation_steps(imd, event);
		for (gint step = 0; step < std::abs(steps); step++)
			{
			if (steps < 0)
				view_step_prev(vw);
			else
				view_step_next(vw);
			}
		}
}

static void view_image_set_buttons(ViewWindow *vw, ImageWindow *imd)
{
	image_set_button_func(imd, button_cb, vw);
	image_set_scroll_func(imd, scroll_cb, vw);
}

static void view_fullscreen_toggle(ViewWindow *vw, gboolean force_off)
{
	if (force_off && !vw->fs) return;

	if (vw->fs)
		{
		if (image_osd_get(vw->imd) & OSD_SHOW_INFO)
			image_osd_set(vw->imd, image_osd_get(vw->fs->imd));

		fullscreen_stop(vw->fs);
		}
	else
		{
		const auto view_fullscreen_stop_func = [vw](FullScreenData *)
		{
			vw->fs = nullptr;

			if (vw->ss) vw->ss->imd = vw->imd;
		};
		vw->fs = fullscreen_start(vw->window, vw->imd, view_fullscreen_stop_func);
		gtk_widget_insert_action_group(vw->fs->window, "win", G_ACTION_GROUP(vw->window));

		view_image_set_buttons(vw, vw->fs->imd);

		GtkEventController *controller = gtk_event_controller_key_new();
		gtk_event_controller_set_name(controller, "image-panning-shortcuts");
		gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
		g_signal_connect(controller, "key-pressed", G_CALLBACK(view_window_key_press_cb), vw);
		gtk_widget_add_controller(vw->fs->window, controller);
		register_context_shortcuts(GTK_APPLICATION(g_application_get_default()), vw->fs->window, get_image_actions());

		if (vw->ss) vw->ss->imd = vw->fs->imd;

		if (image_osd_get(vw->imd) & OSD_SHOW_INFO)
			{
			image_osd_set(vw->fs->imd, image_osd_get(vw->imd));
			image_osd_set(vw->imd, OSD_SHOW_NOTHING);
			}
		}
}

template<gboolean force_off>
static void view_fullscreen_toggle_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	view_fullscreen_toggle(vw, force_off);

}

static void view_overlay_toggle(GSimpleAction *, GVariant *, gpointer data)
{
	ImageWindow *imd;

	auto vw = static_cast<ViewWindow *>(data);

	imd = view_window_active_image(vw);

	image_osd_toggle(imd);
}

static void view_slideshow_next(ViewWindow *vw)
{
	if (vw->ss) vw->ss->next();
}

static void view_slideshow_prev(ViewWindow *vw)
{
	if (vw->ss) vw->ss->prev();
}

static void view_slideshow_stop_func(ViewWindow *vw)
{
	vw->ss = nullptr;

	FileData *fd = image_get_fd(view_window_active_image(vw));

	GList *work = g_list_find(vw->list, fd);
	if (work)
		{
		vw->list_pointer = work;
		}
}

static void view_slideshow_start(ViewWindow *vw)
{
	if (vw->ss) return;

	if (vw->list)
		{
		vw->ss = SlideShow::start_from_filelist(nullptr, view_window_active_image(vw), filelist_copy(vw->list),
		                                        [vw](SlideShow *){ view_slideshow_stop_func(vw); });
		vw->list_pointer = nullptr;
		return;
		}

	CollectInfo *info;
	CollectionData *cd = image_get_collection(view_window_active_image(vw), &info);

	if (cd && info)
		{
		vw->ss = SlideShow::start_from_collection(nullptr, view_window_active_image(vw), cd, info,
		                                          [vw](SlideShow *){ view_slideshow_stop_func(vw); });
		}
}

static void view_slideshow_stop(ViewWindow *vw)
{
	delete vw->ss; /* the stop_func sets vv->ss to nullptr for us */
}

static void view_window_destroy_cb(GtkWidget *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	g_object_set_data(G_OBJECT(vw->window), VIEW_WINDOW_DATA_KEY, nullptr);

	view_window_list.erase(std::remove(view_window_list.begin(), view_window_list.end(), vw),
	                       view_window_list.end());

	view_slideshow_stop(vw);
	fullscreen_stop(vw->fs);

	file_data_list_free(vw->list);

	file_data_unregister_notify_func(view_window_notify_cb, vw);

	g_free(vw);
}

static void view_window_close(ViewWindow *vw)
{
	view_slideshow_stop(vw);
	view_fullscreen_toggle(vw, TRUE);
	gtk_window_destroy(GTK_WINDOW(vw->window));
}

static gboolean view_window_delete_cb(GtkWidget *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	view_window_close(vw);
	return TRUE;
}

/*
 *-----------------------------------------------------------------------------
 * view window menu routines and callbacks
 *-----------------------------------------------------------------------------
 */

static void view_new_window_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	CollectionData *cd;
	CollectInfo *info;

	cd = image_get_collection(vw->imd, &info);

	if (cd && info)
		{
		view_window_new_from_collection(cd, info);
		}
	else
		{
		view_window_new(image_get_fd(vw->imd));
		}
}

static void view_edit_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *vw = static_cast<ViewWindow *>(data);
	if (!vw) return;

	const char *key = g_variant_get_string(parameter, nullptr);

	if (!editor_window_flag_set(key))
		{
		view_fullscreen_toggle(vw, TRUE);
		}

	ImageWindow *imd = view_window_active_image(vw);
	file_util_start_editor_from_file(key, image_get_fd(imd), imd->widget);
}

template<AlterType type>
static void view_alter_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	if (!vw)
		{
		return;
		}

	image_alter_orientation(vw->imd, vw->imd->image_fd, type);
}

static void view_loupe_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vw = static_cast<ViewWindow *>(data);
	auto *pr = PIXBUF_RENDERER(view_window_active_image(vw)->pr);
	pixbuf_renderer_set_loupe(pr, !pr->loupe_enabled);
}

static void view_zoom_fit_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	image_zoom_set(view_window_active_image(vw), 0.0);
}

static void view_copy_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	ImageWindow *imd;

	imd = view_window_active_image(vw);
	file_util_copy(image_get_fd(imd), nullptr, nullptr, imd->widget);
}

static void view_copy_image_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	ImageWindow *imd = view_window_active_image(vw);
	GdkPixbuf *pixbuf = image_get_pixbuf(imd);
	if (!pixbuf) return;

	GdkClipboard *clipboard = gdk_display_get_clipboard(gtk_widget_get_display(imd->widget));
	if (!clipboard) return;

	g_autoptr(GdkTexture) texture = pixbuf_to_texture(pixbuf);
	gdk_clipboard_set_texture(clipboard, texture);
}

static void view_move_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	ImageWindow *imd;

	imd = view_window_active_image(vw);
	file_util_move(image_get_fd(imd), nullptr, nullptr, imd->widget);
}

static void view_rename_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	ImageWindow *imd;

	imd = view_window_active_image(vw);
	file_util_rename(image_get_fd(imd), nullptr, imd->widget);
}

template<gboolean safe_delete>
static void view_delete_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	ImageWindow *imd = view_window_active_image(vw);

	if (options->file_ops.enable_delete_key)
		{
		file_util_delete(image_get_fd(imd), nullptr, imd->widget, safe_delete);
		}
}

template<gboolean quoted>
static void view_copy_path_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	ImageWindow *imd = view_window_active_image(vw);

	file_util_copy_path_to_clipboard(image_get_fd(imd), quoted, ClipboardAction::COPY);
}

static void view_fullscreen_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	view_fullscreen_toggle(vw, FALSE);
}

static void view_slideshow_pause_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	vw->ss->pause_toggle();
}

static void view_close_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	view_window_close(vw);
}

static LayoutWindow *view_new_layout_with_fd(FileData *fd)
{
	LayoutWindow *nw;

	nw = layout_new_from_default();
	layout_set_fd(nw, fd);
	return nw;
}

static void view_set_layout_path_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);
	LayoutWindow *lw;
	ImageWindow *imd;

	imd = view_window_active_image(vw);

	if (!imd || !imd->image_fd) return;

	lw = layout_find_by_image_fd(imd);
	if (lw)
		{
		layout_set_fd(lw, imd->image_fd);
		gtk_window_present(GTK_WINDOW(lw->window));
		}
	else
		{
		view_new_layout_with_fd(imd->image_fd);
		}

	view_window_close(vw);
}

static GList *view_window_get_fd_list(ViewWindow *vw)
{
	GList *list = nullptr;
	ImageWindow *imd = view_window_active_image(vw);

	if (imd)
		{
		FileData *fd = image_get_fd(imd);
		if (fd) list = g_list_append(nullptr, file_data_ref(fd));
		}

	return list;
}

static void view_print_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	ImageWindow *imd = view_window_active_image(vw);
	FileData *fd = image_get_fd(imd);
	if (!fd) return;
	print_window_new(g_list_append(nullptr, file_data_ref(fd)), vw->fs ? vw->fs->window : vw->window);
}

static void image_set_desaturate_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	ImageWindow *imd = view_window_active_image(vw);

	image_set_desaturate(imd, !image_get_desaturate(imd));
}


static void view_get_monitor_size(GtkWidget *widget, gint *width, gint *height)
{
	GdkDisplay *display = gtk_widget_get_display(widget);
	GdkMonitor *monitor = nullptr;

	if (auto *native = gtk_widget_get_native(widget))
		{
		GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(native));
		if (surface)
			{
			if (GdkMonitor *surface_monitor = gdk_display_get_monitor_at_surface(display, surface))
				{
				monitor = static_cast<GdkMonitor *>(g_object_ref(surface_monitor));
				}
			}
		}

	if (!monitor)
		{
		GListModel *monitors = gdk_display_get_monitors(display);
		if (monitors && g_list_model_get_n_items(monitors) > 0)
			{
			monitor = GDK_MONITOR(g_list_model_get_item(monitors, 0));
			}
		}

	if (!monitor)
		{
		*width = 0;
		*height = 0;
		return;
		}

	GdkRectangle geometry;
	gdk_monitor_get_geometry(monitor, &geometry);

	*width = geometry.width;
	*height = geometry.height;

	g_clear_object(&monitor);
}

/* const ActionDef image_actions[]
 */
static void view_focus_image_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vw = static_cast<ViewWindow *>(data);
	gtk_widget_grab_focus(GTK_WIDGET(view_window_active_image(vw)->pr));
}

static void view_open_displayed_item_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *vw = static_cast<ViewWindow *>(data);
	image_open_displayed_item(view_window_active_image(vw));
}

#include "img-view-actions.inc"

static ViewWindow *real_view_window_new(FileData *fd, GList *list, CollectionData *cd, CollectInfo *info)
{
	ViewWindow *vw;

	if (!fd && !list && (!cd || !info)) return nullptr;

	vw = g_new0(ViewWindow, 1);

	vw->window = window_new("view", PIXBUF_INLINE_ICON_VIEW, nullptr);
	DEBUG_NAME(vw->window);
	g_object_set_data(G_OBJECT(vw->window), VIEW_WINDOW_DATA_KEY, vw);

	gtk_widget_set_size_request(vw->window, DEFAULT_MINIMAL_WINDOW_SIZE, DEFAULT_MINIMAL_WINDOW_SIZE);

	gtk_window_set_resizable(GTK_WINDOW(vw->window), TRUE);
	gtk_widget_set_margin_top(vw->window, 0);
	gtk_widget_set_margin_bottom(vw->window, 0);
	gtk_widget_set_margin_start(vw->window, 0);
	gtk_widget_set_margin_end(vw->window, 0);

	vw->imd = image_new(FALSE);
	image_color_profile_set(vw->imd,
				options->color_profile.input_type,
				options->color_profile.use_image);
	image_color_profile_set_use(vw->imd, options->color_profile.enabled);

	image_background_set_color_from_options(vw->imd, FALSE);

	image_attach_window(vw->imd, vw->window, nullptr, GQ_APPNAME, TRUE);

	image_auto_refresh_enable(vw->imd, TRUE);
	image_top_window_set_sync(vw->imd, TRUE);

	gtk_window_set_child(GTK_WINDOW(vw->window), vw->imd->widget);

	view_window_dnd_init(vw);

	view_image_set_buttons(vw, vw->imd);

	g_signal_connect(G_OBJECT(vw->window), "destroy",
			 G_CALLBACK(view_window_destroy_cb), vw);
	g_signal_connect(G_OBJECT(vw->window), "close-request",
			 G_CALLBACK(view_window_delete_cb), vw);

	GtkEventController *controller = gtk_event_controller_key_new();
	gtk_event_controller_set_name(controller, "image-panning-shortcuts");
	gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
	g_signal_connect(controller, "key-pressed", G_CALLBACK(view_window_key_press_cb), vw);
	gtk_widget_add_controller(vw->window, controller);


	if (cd && info)
		{
		image_change_from_collection(vw->imd, cd, info, image_zoom_get_default(nullptr));
		/* Grab the fd so we can correctly size the window in
		   the call to image_load_dimensions() below. */
		fd = info->fd;
		if (options->image.enable_read_ahead)
			{
			CollectInfo * r_info = collection_next_by_info(cd, info);
			if (!r_info) r_info = collection_prev_by_info(cd, info);
			if (r_info) image_prebuffer_set(vw->imd, r_info->fd);
			}
		}
	else if (list)
		{
		view_window_set_list(vw, list);
		vw->list_pointer = vw->list;
		image_change_fd(vw->imd, static_cast<FileData *>(vw->list->data), image_zoom_get_default(nullptr));
		/* Set fd to first in list */
		fd = static_cast<FileData *>(vw->list->data);

		if (options->image.enable_read_ahead)
			{
			GList *work = vw->list->next;
			if (work) image_prebuffer_set(vw->imd, static_cast<FileData *>(work->data));
			}
		}
	else
		{
		image_change_fd(vw->imd, fd, image_zoom_get_default(nullptr));
		}

	/* Wait until image is loaded otherwise size is not defined */
	GqSize size;
	image_load_dimensions(fd, size);

	if (options->image.limit_window_size)
		{
		gint mw;
		gint mh;
		view_get_monitor_size(vw->window, &mw, &mh);

		mw = mw * options->image.max_window_size / 100;
		mh = mh * options->image.max_window_size / 100;

		size.width = std::min(size.width, mw);
		size.height = std::min(size.height, mh);
		}

	gtk_window_set_default_size(GTK_WINDOW(vw->window), size.width, size.height);

	gtk_window_present(GTK_WINDOW(vw->window));

	view_window_list.push_back(vw);

	file_data_register_notify_func(view_window_notify_cb, vw, NOTIFY_PRIORITY_LOW);

	/** @FIXME This is a hack to fix #965 View in new window - blank image
	 * The problem occurs when zoom is set to Original Size and Preload
	 * Next Image is set.
	 * An extra reload is required to force the image to be displayed.
	 * See also layout-image.cc layout_image_full_screen_start()
	 * This is probably not the correct solution.
	 **/
	image_reload(vw->imd);


	GApplication *app = g_application_get_default();
	register_actions_from_table(GTK_APPLICATION(app), vw->window, image_actions, get_keyfile_merged(), vw);

	return vw;
}

void view_window_new(FileData *fd)
{
	GList *list;

	if (fd)
		{
		if (file_extension_match(fd->path, GQ_COLLECTION_EXT))
			{
			ViewWindow *vw;
			CollectionData *cd;
			CollectInfo *info;

			cd = collection_new(fd->path);
			if (collection_load(cd, fd->path, COLLECTION_LOAD_NONE))
				{
				info = collection_get_first(cd);
				}
			else
				{
				g_clear_pointer(&cd, collection_unref);
				info = nullptr;
				}

			vw = real_view_window_new(nullptr, nullptr, cd, info);
			if (vw && cd)
				{
				g_signal_connect_swapped(G_OBJECT(vw->window), "destroy",
				                         G_CALLBACK(collection_unref), cd);
				}
			}
		else if (isdir(fd->path) && filelist_read(fd, &list, nullptr))
			{
			list = filelist_sort_path(list);
			list = filelist_filter(list, FALSE);
			real_view_window_new(nullptr, list, nullptr, nullptr);
			file_data_list_free(list);
			}
		else
			{
			real_view_window_new(fd, nullptr, nullptr, nullptr);
			}
		}
}

void view_window_new_from_list(GList *list)
{
	real_view_window_new(nullptr, list, nullptr, nullptr);
}

void view_window_new_from_collection(CollectionData *cd, CollectInfo *info)
{
	real_view_window_new(nullptr, nullptr, cd, info);
}

/*
 *-----------------------------------------------------------------------------
 * public
 *-----------------------------------------------------------------------------
 */

void view_window_colors_update()
{
	for (ViewWindow *vw : view_window_list)
		{
		image_background_set_color_from_options(vw->imd, !!vw->fs);
		}
}

gboolean view_window_find_image(const ImageWindow *imd, gint &index, gint &total)
{
	const auto it = std::find_if(view_window_list.cbegin(), view_window_list.cend(),
	                             [imd](const ViewWindow *vw) { return vw->imd == imd || (vw->fs && vw->fs->imd == imd); });
	if (it == view_window_list.cend()) return FALSE;

	const ViewWindow *vw = *it;

	if (vw->ss)
		{
		vw->ss->get_index_and_total(index, total);
		}
	else
		{
		index = g_list_position(vw->list, vw->list_pointer) + 1;
		total = g_list_length(vw->list);
		}

	return TRUE;
}

/**
 * @brief Add file selection list to a collection
 * @param[in] parameter Collection path, or an empty string for a new collection
 * @param[in] data Image window
 *
 *
 */
static void image_pop_menu_collections_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	ImageWindow *imd;
	FileData *fd;

 	auto *vw = static_cast<ViewWindow *>(data);
	const gchar *path = g_variant_get_string(parameter, nullptr);

	imd = view_window_active_image(vw);
	fd = image_get_fd(imd);

	g_autoptr(FileDataList) selection_list = g_list_append(nullptr, file_data_ref(fd));
	collection_by_path_add_filelist(path, selection_list);
}

static void view_popup_menu(ViewWindow *vw, GtkWidget *parent, gdouble x, gdouble y)
{
	auto *print_action = G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(vw->window), "image-win-print"));
	g_simple_action_set_enabled(print_action, image_get_fd(view_window_active_image(vw)) != nullptr);
	g_autoptr(GtkBuilder) builder = gtk_builder_new_from_resource(GQ_RESOURCE_PATH_UI "/menu-img-view.ui");
	GMenu *menu_model = G_MENU(gtk_builder_get_object(builder, "menu-image"));
	GList *editmenu_fd_list;

	editmenu_fd_list = view_window_get_fd_list(vw);
	GMenu *plugins_menu = G_MENU(gtk_builder_get_object(builder, "plugins-submenu"));
	plugins_menu_populate(plugins_menu, "win.image-win-plugin-run", editmenu_fd_list);

	GMenu *collections_menu = G_MENU(gtk_builder_get_object(builder, "collections-submenu"));
	submenu_add_collections_new(collections_menu, "win.image-win-collections");

	if (options->file_ops.confirm_move_to_trash)
		{
		menu_item_include_ellipsis(G_MENU_MODEL(menu_model), "win.image-win-delete");
		}
	if (options->file_ops.confirm_delete)
		{
		menu_item_include_ellipsis(G_MENU_MODEL(menu_model), "win.image-win-delete-permanent");
		}

	GtkWidget *menu = parent ? popup_menu_at(menu_model, parent, x, y) : popup_menu(menu_model, vw->window);
 	g_signal_connect_swapped(G_OBJECT(menu), "destroy", G_CALLBACK(file_data_list_free), editmenu_fd_list);
}

/*
 *-------------------------------------------------------------------
 * dnd confirm dir
 *-------------------------------------------------------------------
 */

struct CViewConfirmD {
	GtkWidget *window;
	GList *list;

	~CViewConfirmD()
	{
		g_object_unref(window);
		file_data_list_free(list);
	}
};

static void view_dir_list_cancel(GSimpleAction *, GVariant *, gpointer)
{
	/* do nothing */
}

static void view_dir_list_do(ViewWindow *vw, GList *list, gboolean skip, gboolean recurse)
{
	GList *work;

	view_window_set_list(vw, nullptr);

	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;

		if (isdir(fd->path))
			{
			if (!skip)
				{
				GList *list = nullptr;

				if (recurse)
					{
					list = filelist_recursive(fd);
					}
				else
					{ /** @FIXME ?? */
					filelist_read(fd, &list, nullptr);
					list = filelist_sort_path(list);
					list = filelist_filter(list, FALSE);
					}
				if (list) vw->list = g_list_concat(vw->list, list);
				}
			}
		else
			{
			/** @FIXME no filtering here */
			vw->list = g_list_append(vw->list, file_data_ref(fd));
			}
		}

	if (vw->list)
		{
		FileData *fd;

		vw->list_pointer = vw->list;
		fd = static_cast<FileData *>(vw->list->data);
		image_change_fd(vw->imd, fd, image_zoom_get_default(vw->imd));

		work = vw->list->next;
		if (options->image.enable_read_ahead && work)
			{
			fd = static_cast<FileData *>(work->data);
			image_prebuffer_set(vw->imd, fd);
			}
		}
	else
		{
		image_change_fd(vw->imd, nullptr, image_zoom_get_default(vw->imd));
		}
}

static void view_dir_list_add(GSimpleAction *, GVariant *, gpointer data)
{
	auto *d = static_cast<CViewConfirmD *>(data);
	auto pending = std::make_shared<CViewConfirmD>();
	pending->window = GTK_WIDGET(g_object_ref(d->window));
	pending->list = filelist_copy(d->list);
	folder_contents_dialog(d->window, _("Add folder contents"), _("Select whether subfolders should be included."), _("_Add contents"),
		[pending](bool, bool recursive)
		{
		auto *vw = static_cast<ViewWindow *>(g_object_get_data(G_OBJECT(pending->window), VIEW_WINDOW_DATA_KEY));
		if (vw) view_dir_list_do(vw, pending->list, FALSE, recursive);
		}, false);
}

static void view_dir_list_skip(GSimpleAction *, GVariant *, gpointer data)
{
	auto *d = static_cast<CViewConfirmD *>(data);
	auto *vw = static_cast<ViewWindow *>(g_object_get_data(G_OBJECT(d->window), VIEW_WINDOW_DATA_KEY));
	if (vw) view_dir_list_do(vw, d->list, TRUE, FALSE);
}

static void view_dir_list_destroy(GtkWidget *, gpointer data)
{
	delete static_cast<CViewConfirmD *>(data);
}

static void view_confirm_dir_list_append_item(GMenu *menu, const gchar *label, const gchar *icon_name, const gchar *action_name)
{
	g_autoptr(GMenuItem) item = g_menu_item_new(label, action_name);

	if (icon_name)
		{
		g_autoptr(GIcon) icon = ui_icon_new(icon_name);
		g_menu_item_set_icon(item, icon);
		}

	g_menu_append_item(menu, item);
}

static GtkWidget *view_confirm_dir_list(ViewWindow *vw, GList *list)
{
	CViewConfirmD *d;
	g_autoptr(GSimpleActionGroup) action_group = g_simple_action_group_new();
	g_autoptr(GMenu) menu = g_menu_new();
	g_autoptr(GMenu) info_section = g_menu_new();
	g_autoptr(GMenu) choice_section = g_menu_new();
	g_autoptr(GMenu) cancel_section = g_menu_new();

	d = new CViewConfirmD;
	d->window = GTK_WIDGET(g_object_ref(vw->window));
	d->list = list;

	g_autoptr(GSimpleAction) info_action = g_simple_action_new("info", nullptr);
	g_autoptr(GSimpleAction) add_action = g_simple_action_new("add", nullptr);
	g_autoptr(GSimpleAction) skip_action = g_simple_action_new("skip", nullptr);
	g_autoptr(GSimpleAction) cancel_action = g_simple_action_new("cancel", nullptr);

	g_simple_action_set_enabled(info_action, FALSE);

	g_signal_connect(add_action, "activate", G_CALLBACK(view_dir_list_add), d);
	g_signal_connect(skip_action, "activate", G_CALLBACK(view_dir_list_skip), d);
	g_signal_connect(cancel_action, "activate", G_CALLBACK(view_dir_list_cancel), d);

	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(info_action));
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(add_action));
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(skip_action));
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(cancel_action));

	view_confirm_dir_list_append_item(info_section, _("Dropped list includes folders."), GQ_ICON_DIRECTORY, "image-drop.info");
	g_menu_append_section(menu, nullptr, G_MENU_MODEL(info_section));

	view_confirm_dir_list_append_item(choice_section, _("_Add contents…"), GQ_ICON_OK, "image-drop.add");
	view_confirm_dir_list_append_item(choice_section, _("_Skip folders"), GQ_ICON_REMOVE, "image-drop.skip");
	g_menu_append_section(menu, nullptr, G_MENU_MODEL(choice_section));

	view_confirm_dir_list_append_item(cancel_section, _("Cancel"), GQ_ICON_CANCEL, "image-drop.cancel");
	g_menu_append_section(menu, nullptr, G_MENU_MODEL(cancel_section));

	GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	gtk_widget_insert_action_group(popover, "image-drop", G_ACTION_GROUP(action_group));
	popover_set_parent(popover, vw->window);
	g_signal_connect(G_OBJECT(popover), "destroy", G_CALLBACK(view_dir_list_destroy), d);
	popover_popup(popover);

	return popover;
}

/*
 *-----------------------------------------------------------------------------
 * image drag and drop routines
 *-----------------------------------------------------------------------------
 */

static GdkDragAction view_window_dnd_select_action(GdkDrop *drop)
{
	GdkDragAction actions = gdk_drop_get_actions(drop);

	if (actions & GDK_ACTION_COPY) return GDK_ACTION_COPY;
	if (actions & GDK_ACTION_MOVE) return GDK_ACTION_MOVE;
	if (actions & GDK_ACTION_LINK) return GDK_ACTION_LINK;

	return GDK_ACTION_NONE;
}

static GdkContentProvider *view_window_dnd_prepare(GtkDragSource *source, gdouble, gdouble, gpointer data)
{
	auto *vw = static_cast<ViewWindow *>(data);
	FileData *fd = image_get_fd(vw->imd);
	if (!fd) return nullptr;

	GdkPixbuf *icon = fd->thumb_pixbuf ? fd->thumb_pixbuf : image_get_pixbuf(vw->imd);
	dnd_set_drag_icon(source, icon, 1, fd);
	GList *list = g_list_append(nullptr, fd);
	GdkContentProvider *provider = dnd_file_list_content_provider(list);
	g_list_free(list);

	return provider;
}

struct ViewWindowDndDropData
{
	GtkWidget *window;
};

static void view_window_dnd_file_received(GdkDrop *drop, GList *list, gpointer data)
{
	auto *drop_data = static_cast<ViewWindowDndDropData *>(data);
	auto *vw = static_cast<ViewWindow *>(g_object_get_data(G_OBJECT(drop_data->window), VIEW_WINDOW_DATA_KEY));
	if (!vw)
		{
		gdk_drop_finish(drop, GDK_ACTION_NONE);
		g_object_unref(drop_data->window);
		g_free(drop_data);
		return;
		}

	ImageWindow *imd = vw->imd;
	auto action = GDK_ACTION_NONE;

	if (list)
		{
		if (file_data_list_has_dir(list))
			{
			GtkWidget *menu = view_confirm_dir_list(vw, filelist_copy(list));
			(void)menu;
			action = view_window_dnd_select_action(drop);
			}
		else
			{
			g_autoptr(FileDataList) filtered = filelist_filter(filelist_copy(list), FALSE);
			if (filtered)
				{
				auto *fd = static_cast<FileData *>(filtered->data);
				if (isfile(fd->path))
					{
					view_slideshow_stop(vw);
					view_window_set_list(vw, nullptr);

					if (filtered->next)
						{
						view_window_set_list(vw, filtered);
						vw->list_pointer = vw->list;
						}
					image_change_fd(imd, fd, image_zoom_get_default(imd));
					action = view_window_dnd_select_action(drop);
					}
				}
			}
		}

	gdk_drop_finish(drop, action);
	g_object_unref(drop_data->window);
	g_free(drop_data);
}

static gboolean view_window_dnd_drop(GtkDropTargetAsync *, GdkDrop *drop, gdouble, gdouble, gpointer data)
{
	auto *vw = static_cast<ViewWindow *>(data);
	auto *drop_data = g_new(ViewWindowDndDropData, 1);
	drop_data->window = GTK_WIDGET(g_object_ref(vw->window));

	dnd_read_file_list_async(drop, view_window_dnd_file_received, drop_data);

	return TRUE;
}

static void view_window_dnd_init(ViewWindow *vw)
{
	ImageWindow *imd = vw->imd;

	GtkDragSource *drag_source = gtk_drag_source_new();
	gtk_drag_source_set_actions(drag_source, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK));
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag_source), 2);
	g_signal_connect(drag_source, "prepare", G_CALLBACK(view_window_dnd_prepare), vw);
	gtk_widget_add_controller(imd->pr, GTK_EVENT_CONTROLLER(drag_source));

	GdkContentFormats *formats = dnd_file_drop_formats();
	GtkDropTargetAsync *drop_target = gtk_drop_target_async_new(formats, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK));
	g_signal_connect(drop_target, "drop", G_CALLBACK(view_window_dnd_drop), vw);
	gtk_widget_add_controller(imd->pr, GTK_EVENT_CONTROLLER(drop_target));
}

/*
 *-----------------------------------------------------------------------------
 * maintenance (for rename, move, remove)
 *-----------------------------------------------------------------------------
 */

static void view_real_removed(ViewWindow *vw, FileData *fd)
{
	ImageWindow *imd;
	FileData *image_fd;

	imd = view_window_active_image(vw);
	image_fd = image_get_fd(imd);

	if (image_fd && image_fd == fd)
		{
		if (vw->list)
			{
			view_list_step(vw, TRUE);
			if (image_get_fd(imd) == image_fd)
				{
				view_list_step(vw, FALSE);
				}
			}
		else if (view_window_contains_collection(vw))
			{
			view_collection_step(vw, TRUE);
			if (image_get_fd(imd) == image_fd)
				{
				view_collection_step(vw, FALSE);
				}
			}
		if (image_get_fd(imd) == image_fd)
			{
			image_change_fd(imd, nullptr, image_zoom_get_default(imd));
			}
		}

	if (vw->list)
		{
		GList *work;
		GList *old;

		old = vw->list_pointer;

		work = vw->list;
		while (work)
			{
			FileData *chk_fd;
			GList *chk_link;

			chk_fd = static_cast<FileData *>(work->data);
			chk_link = work;
			work = work->next;

			if (chk_fd == fd)
				{
				if (vw->list_pointer == chk_link)
					{
					vw->list_pointer = (chk_link->next) ? chk_link->next : chk_link->prev;
					}
				vw->list = g_list_remove(vw->list, chk_fd);
				file_data_unref(chk_fd);
				}
			}

		/* handles stepping correctly when same image is in the list more than once */
		if (old && old != vw->list_pointer)
			{
			FileData *fd;

			if (vw->list_pointer)
				{
				fd = static_cast<FileData *>(vw->list_pointer->data);
				}
			else
				{
				fd = nullptr;
				}

			image_change_fd(imd, fd, image_zoom_get_default(imd));
			}
		}

	image_osd_update(imd);
}

static void view_window_notify_cb(FileData *fd, NotifyType type, gpointer data)
{
	auto vw = static_cast<ViewWindow *>(data);

	if (!(type & NOTIFY_CHANGE) || !fd->change) return;

	DEBUG_LOG(DebugCategory::UI, 3, "Notify view_window: %s %04x", fd->path, type); // NOTRANSLATE: Diagnostic message.

	switch (fd->change->type)
		{
		case FILEDATA_CHANGE_MOVE:
		case FILEDATA_CHANGE_RENAME:
			break;
		case FILEDATA_CHANGE_COPY:
			break;
		case FILEDATA_CHANGE_DELETE:
			view_real_removed(vw, fd);
			break;
		case FILEDATA_CHANGE_UNSPECIFIED:
		case FILEDATA_CHANGE_WRITE_METADATA:
			break;
		}
}

const ActionDef *get_image_actions()
{
	return image_actions;
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
