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

#include "layout-image.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <gio/gio.h>
#include <glib-object.h>
#include <pango/pango.h>

#include <config.h>

#include "accelerators.h"
#include "actions.h"
#include "collect.h"
#include "color-man.h"
#include "compat.h"
#include "dnd.h"
#include "editors.h"
#include "exif.h"
#include "filedata.h"
#include "fullscreen.h"
#include "geometry.h"
#include "history-list.h"
#include "image-overlay.h"
#include "image.h"
#include "img-view.h"
#include "intl.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "menu.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "pixbuf-renderer.h"
#include "pixbuf-util.h"
#include "print.h"
#include "rcfile.h"
#include "slideshow.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-utildlg.h"
#include "utilops.h"
#include "video-player.h"
#include "view-file.h"

namespace
{

constexpr gint IMAGE_MIN_WIDTH = 100;
constexpr auto LAYOUT_IMAGE_SELECTION_BUTTON_KEY = "layout-image-selection-button";
constexpr auto LAYOUT_IMAGE_POPUP_CLICK_PARENT_KEY = "layout-image-popup-click-parent";
constexpr auto LAYOUT_IMAGE_POPUP_ACTIONS_KEY = "layout-image-popup-actions";

} // namespace

static GtkWidget *layout_image_pop_menu(LayoutWindow *lw, GtkWidget *parent = nullptr, gdouble x = -1, gdouble y = -1);
static void layout_image_set_buttons(LayoutWindow *lw);
static gboolean layout_image_animate_new_file(LayoutWindow *lw);
static void layout_image_animate_update_image(LayoutWindow *lw);

/*
 *----------------------------------------------------------------------------
 * full screen
 *----------------------------------------------------------------------------
 */

static void touchpad_zoom_cb(GtkGestureZoom *controller, double, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	layout_image_zoom_set(lw, gtk_gesture_zoom_get_scale_delta(controller) * image_zoom_get_real(lw->image), TRUE);
}

static GtkEventController *touchpad_zoom_new(GtkWidget *widget, LayoutWindow *lw)
{
	GtkEventController *controller = GTK_EVENT_CONTROLLER(gtk_gesture_zoom_new());
	g_signal_connect(controller, "scale-changed", G_CALLBACK(touchpad_zoom_cb), lw);

	/* Unlike GTK3's gtk_gesture_zoom_new(widget), the GTK4 constructor does
	 * not attach the gesture. gtk_widget_add_controller() takes ownership. */
	gtk_widget_add_controller(widget, controller);

	return controller;
}

static void touchpad_zoom_remove(GtkWidget *widget, GtkEventController *&controller)
{
	if (!controller) return;

	gtk_widget_remove_controller(widget, controller);
	controller = nullptr;
}

void layout_image_full_screen_start(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;
	layout_image_selection_clear(lw);

	if (lw->full_screen) return;

	const auto layout_image_fullscreen_stop_func = [lw](FullScreenData *fs)
	{
		touchpad_zoom_remove(fs->imd->pr, lw->touchpad_zoom);

		/* restore image window */
		if (lw->image == fs->imd)
			lw->image = fs->normal_imd;

		lw->full_screen = nullptr;
	};
	lw->full_screen = fullscreen_start(lw->window, lw->image,
	                                   layout_image_fullscreen_stop_func);

	/* set to new image window */
	if (lw->full_screen->same_region)
		lw->image = lw->full_screen->imd;

	layout_image_set_buttons(lw);

	layout_keyboard_init(lw, lw->full_screen->window);

	lw->touchpad_zoom = touchpad_zoom_new(lw->full_screen->imd->pr, lw);

	layout_actions_add_window(lw, lw->full_screen->window);

	image_osd_copy_status(lw->full_screen->normal_imd, lw->image);
	layout_image_animate_update_image(lw);

	/** @FIXME This is a hack to fix #1037 Fullscreen loads black
	 * The problem occurs when zoom is set to Original Size.
	 * An extra reload is required to force the image to be displayed.
	 * See also image-view.cc real_view_window_new()
	 * This is probably not the correct solution.
	 **/
	image_reload(lw->image);
}

void layout_image_full_screen_stop(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;
	if (!lw->full_screen) return;

	if (lw->image == lw->full_screen->imd)
		image_osd_copy_status(lw->image, lw->full_screen->normal_imd);

	fullscreen_stop(lw->full_screen);

	layout_image_animate_update_image(lw);
}

void layout_image_full_screen_toggle(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;
	if (lw->full_screen)
		{
		layout_image_full_screen_stop(lw);
		}
	else
		{
		layout_image_full_screen_start(lw);
		}
}

gboolean layout_image_full_screen_active(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return FALSE;

	return (lw->full_screen != nullptr);
}

/*
 *----------------------------------------------------------------------------
 * slideshow
 *----------------------------------------------------------------------------
 */

static void layout_image_slideshow_next(LayoutWindow *lw)
{
	if (lw->slideshow) lw->slideshow->next();
}

static void layout_image_slideshow_prev(LayoutWindow *lw)
{
	if (lw->slideshow) lw->slideshow->prev();
}

static void layout_image_slideshow_stop_func(LayoutWindow *lw)
{
	lw->slideshow = nullptr;
	layout_status_update_info(lw, nullptr);
}

void layout_image_slideshow_start(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;
	if (lw->slideshow) return;

	const auto slideshow_stop_func = [lw](SlideShow *){ layout_image_slideshow_stop_func(lw); };

	CollectInfo *info;
	CollectionData *cd = image_get_collection(lw->image, &info);

	if (lw->vf && lw->vf->collection && layout_selection_count(lw) < 2)
		{
		lw->slideshow = SlideShow::start_from_collection_view(lw, nullptr, lw->vf->collection, slideshow_stop_func);
		}
	else if (cd && info)
		{
		lw->slideshow = SlideShow::start_from_collection(lw, nullptr, cd, info, slideshow_stop_func);
		}
	else
		{
		lw->slideshow = SlideShow::start(lw, slideshow_stop_func);
		}

	layout_status_update_info(lw, nullptr);
}

/* note that slideshow will take ownership of the list, do not free it */
void layout_image_slideshow_start_from_list(LayoutWindow *lw, GList *list, FileData *recursive_dir)
{
	if (!layout_valid(&lw)) return;

	if (lw->slideshow || !list)
		{
		file_data_list_free(list);
		return;
		}

	std::function<GList *()> rescan;
	if (recursive_dir)
		{
		auto directory = std::make_shared<FileDataRef>(recursive_dir);
		rescan = [directory, sort = lw->options.file_view_list_sort]()
			{
			return filelist_recursive_full(*directory, sort);
			};
		}
	lw->slideshow = SlideShow::start_from_filelist(lw, nullptr, list,
	                                               [lw](SlideShow *){ layout_image_slideshow_stop_func(lw); }, rescan);

	layout_status_update_info(lw, nullptr);
}

void layout_image_slideshow_stop(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	delete lw->slideshow; /* the stop_func sets lw->slideshow to nullptr for us */
}

void layout_image_slideshow_toggle(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	if (lw->slideshow)
		{
		layout_image_slideshow_stop(lw);
		}
	else
		{
		layout_image_slideshow_start(lw);
		}
}

gboolean layout_image_slideshow_active(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return FALSE;

	return (lw->slideshow != nullptr);
}

void layout_image_slideshow_pause_toggle(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	if (lw->slideshow) lw->slideshow->pause_toggle();

	layout_status_update_info(lw, nullptr);
}

gboolean layout_image_slideshow_paused(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return FALSE;

	return lw->slideshow->is_paused();
}

static gboolean layout_image_slideshow_continue_check(LayoutWindow *lw)
{
	if (!lw->slideshow) return FALSE;

	if (!lw->slideshow->should_continue())
		{
		layout_image_slideshow_stop(lw);
		return FALSE;
		}

	return TRUE;
}

/*
 *----------------------------------------------------------------------------
 * Animation
 *----------------------------------------------------------------------------
 */

struct AnimationData
{
	ImageWindow *iw;
	LayoutWindow *lw;
	GdkPixbufAnimation *gpa;
	GdkPixbufAnimationIter *iter;
	GdkPixbuf *gpb;
	FileData *data_adr;
	gint delay;
	gboolean valid;
	GCancellable *cancellable;
	GFile *in_file;
	GFileInputStream *gfstream;
};

static void image_animation_data_free(AnimationData *fd)
{
	if(!fd) return;
	if(fd->iter) g_object_unref(fd->iter);
	if(fd->gpa) g_object_unref(fd->gpa);
	if(fd->cancellable) g_object_unref(fd->cancellable);
	g_free(fd);
}

static gboolean animation_should_continue(AnimationData *fd)
{
	return fd->valid;
}

// Retained GdkPixbuf animation API pending migration of GIF/WebP playback.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static gboolean show_next_frame(gpointer data)
{
	auto fd = static_cast<AnimationData*>(data);
	int delay;

	if(!animation_should_continue(fd))
		{
		image_animation_data_free(fd);
		return G_SOURCE_REMOVE;
		}
	PixbufRenderer *pr = PIXBUF_RENDERER(fd->iw->pr);

	if (gdk_pixbuf_animation_iter_advance(fd->iter, nullptr))
		{
		fd->gpb = gdk_pixbuf_animation_iter_get_pixbuf(fd->iter);
		image_change_pixbuf(fd->iw, fd->gpb, pr->zoom, FALSE, TRUE);

		if (fd->iw->func_update)
			fd->iw->func_update(fd->iw, fd->iw->data_update);
		}

	delay = gdk_pixbuf_animation_iter_get_delay_time(fd->iter);
	if (delay!=fd->delay)
		{
		if (delay>0) /* Current frame not static. */
			{
			fd->delay=delay;
			g_timeout_add(delay, show_next_frame, fd);
			}
		else
			{
			image_animation_data_free(fd);
			}
		return G_SOURCE_REMOVE;
		}

	return G_SOURCE_CONTINUE;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static gboolean layout_image_animate_check(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return FALSE;

	if(!lw->options.animate || lw->image->image_fd == nullptr || lw->image->image_fd->extension == nullptr || (g_ascii_strcasecmp(lw->image->image_fd->extension,".GIF")!=0 && g_ascii_strcasecmp(lw->image->image_fd->extension,".WEBP")!=0))
		{
		if(lw->animation)
			{
			lw->animation->valid = FALSE;
			if (lw->animation->cancellable)
				{
				g_cancellable_cancel(lw->animation->cancellable);
				}
			lw->animation = nullptr;
			}
		return FALSE;
		}

	return TRUE;
}

static void layout_image_animate_update_image(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	if(lw->options.animate && lw->animation)
		{
		if (lw->full_screen && lw->image != lw->full_screen->imd)
			lw->animation->iw = lw->full_screen->imd;
		else
			lw->animation->iw = lw->image;
		}
}


// Retained GdkPixbuf animation API pending migration of GIF/WebP playback.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static void animation_async_ready_cb(GObject *, GAsyncResult *res, gpointer data)
{
	auto animation = static_cast<AnimationData *>(data);

	if (!animation) return;

	if (g_cancellable_is_cancelled(animation->cancellable))
		{
		gdk_pixbuf_animation_new_from_stream_finish(res, nullptr);
		g_object_unref(animation->in_file);
		g_object_unref(animation->gfstream);
		image_animation_data_free(animation);
		return;
		}

	g_autoptr(GError) error = nullptr;
	animation->gpa = gdk_pixbuf_animation_new_from_stream_finish(res, &error);
	if (animation->gpa)
		{
		if (!gdk_pixbuf_animation_is_static_image(animation->gpa))
			{
			animation->iter = gdk_pixbuf_animation_get_iter(animation->gpa, nullptr);
			if (animation->iter)
				{
				animation->data_adr = animation->lw->image->image_fd;
				animation->delay = gdk_pixbuf_animation_iter_get_delay_time(animation->iter);
				animation->valid = TRUE;

				layout_image_animate_update_image(animation->lw);

				g_timeout_add(animation->delay, show_next_frame, animation);
				}
			}
		}
	else
		{
		log_printf("Error reading GIF file: %s\n", error->message); // NOTRANSLATE: Diagnostic message.
		}

	g_object_unref(animation->in_file);
	g_object_unref(animation->gfstream);
}

static gboolean layout_image_animate_new_file(LayoutWindow *lw)
{
	GFileInputStream *gfstream;
	AnimationData *animation;
	GFile *in_file;

	if(!layout_image_animate_check(lw)) return FALSE;

	if(lw->animation) lw->animation->valid = FALSE;

	if (lw->animation)
		{
		g_cancellable_cancel(lw->animation->cancellable);
		}

	animation = g_new0(AnimationData, 1);
	lw->animation = animation;
	animation->lw = lw;
	animation->cancellable = g_cancellable_new();

	in_file = g_file_new_for_path(lw->image->image_fd->path);
	animation->in_file = in_file;
	g_autoptr(GError) error = nullptr;
	gfstream = g_file_read(in_file, nullptr, &error);
	if (gfstream)
		{
		animation->gfstream = gfstream;
		gdk_pixbuf_animation_new_from_stream_async(G_INPUT_STREAM(gfstream), animation->cancellable, animation_async_ready_cb, animation);
		}
	else
		{
		log_printf("Error reading animation file: %s\nError: %s\n", lw->image->image_fd->path, error->message); // NOTRANSLATE: Diagnostic message.
		}

	return TRUE;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void layout_image_animate_toggle(LayoutWindow *lw)
{
	if (!lw) return;

	lw->options.animate = !lw->options.animate;

	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(lw->window), "main-win-animate");
	g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(lw->options.animate));

	layout_image_animate_new_file(lw);
}

/*
 *----------------------------------------------------------------------------
 * pop-up menus
 *----------------------------------------------------------------------------
 */

static void li_set_layout_path_cb(GtkWidget *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	FileData *fd;

	if (!layout_valid(&lw)) return;

	fd = layout_image_get_fd(lw);
	if (fd) layout_set_fd(lw, fd);
}

static void li_open_archive_cb(GtkWidget *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);

	if (!layout_valid(&lw)) return;

	layout_open_archive(layout_image_get_fd(lw));
}

static gboolean li_check_if_current_path(LayoutWindow *lw, const gchar *path)
{
	if (!path || !layout_valid(&lw) || !lw->dir_fd) return FALSE;

	g_autofree gchar *dirname = g_path_get_dirname(path);
	return strcmp(lw->dir_fd->path, dirname) == 0;
}

GList *layout_image_context_list(LayoutWindow *lw)
{
	if (auto *list = layout_image_selection_list(lw)) return list;
	auto *fd = lw->image ? image_get_fd(lw->image) : nullptr;
	return fd ? g_list_append(nullptr, file_data_ref(fd)) : nullptr;
}

GList *layout_image_print_list(LayoutWindow *lw, GtkWidget *parent)
{
	if (!lw) return nullptr;
	auto *source = lw->full_screen ? lw->full_screen->imd : lw->image;
	if (parent)
		{
		for (auto *imd : lw->split_images)
			{
			if (imd && (parent == imd->widget || gtk_widget_is_ancestor(parent, imd->widget)))
				{
				source = imd;
				break;
				}
			}
		}
	auto *fd = source ? image_get_fd(source) : nullptr;
	return fd ? g_list_append(nullptr, file_data_ref(fd)) : nullptr;
}

static GList *layout_image_get_fd_list(LayoutWindow *lw)
{
	if (auto *selection = layout_image_selection_list(lw)) return selection;
	GList *list = nullptr;
	FileData *fd = layout_image_get_fd(lw);

	if (fd)
		{
		if (lw->vf)
			/* optionally include sidecars if the filelist entry is not expanded */
			list = vf_selection_get_one(lw->vf, fd);
		else
			list = g_list_append(nullptr, file_data_ref(fd));
		}

	return list;
}

static GtkWidget *layout_image_popup_click_parent(LayoutWindow *lw)
{
	auto parent = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(lw->window), LAYOUT_IMAGE_POPUP_CLICK_PARENT_KEY));
	if (!parent && lw->full_screen)
		{
		parent = lw->full_screen->imd->widget;
		}

	return parent ? parent : lw->window;
}

static void layout_image_pop_menu_print_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	auto *parent = layout_image_popup_click_parent(lw);
	g_autoptr(FileDataList) files = layout_image_print_list(lw, parent);
	if (!files) return;
	auto *root = gtk_widget_get_root(parent);
	GtkWidget *window = GTK_IS_WINDOW(root) ? GTK_WIDGET(root) : lw->window;
	print_window_new(g_steal_pointer(&files), window);
}

static void layout_image_pop_menu_zoom_in_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	layout_image_zoom_adjust(lw, get_zoom_increment(), FALSE);
}

static void layout_image_pop_menu_zoom_out_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	layout_image_zoom_adjust(lw, -get_zoom_increment(), FALSE);
}

template<int value>
static void layout_image_pop_menu_zoom_set_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	layout_image_zoom_set(lw, value, FALSE);
}

static void layout_image_pop_menu_plugin_run_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	const gchar *key = g_variant_get_string(parameter, nullptr);
	g_autoptr(FileDataList) list = layout_image_get_fd_list(lw);

	if (!editor_window_flag_set(key))
		{
		layout_image_full_screen_stop(lw);
		}
	file_util_start_editor_from_filelist(key, g_steal_pointer(&list), nullptr, lw->window);
}

static void layout_image_pop_menu_alter_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	auto type = static_cast<AlterType>(g_variant_get_int32(parameter));

	g_autoptr(FileDataList) list = layout_image_selection_list(lw);
	if (!list)
		{
		image_alter_orientation(lw->image, lw->image->image_fd, type);
		return;
		}

	for (GList *work = list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		ImageWindow *source = nullptr;
		for (auto *imd : lw->split_images)
			{
			if (imd && image_get_fd(imd) == fd)
				{
				image_alter_orientation(imd, fd, type);
				source = imd;
				break;
				}
			}
		if (!source) continue;
		for (auto *imd : lw->split_images)
			{
			if (!imd || imd == source || image_get_fd(imd) != fd) continue;
			imd->orientation = source->orientation;
			pixbuf_renderer_set_orientation(PIXBUF_RENDERER(imd->pr), imd->orientation);
			}
		}
}

static void layout_image_pop_menu_view_new_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	g_autoptr(FileDataList) list = layout_image_context_list(lw);
	view_window_new_from_list(list);
}

static void layout_image_pop_menu_set_layout_path_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	li_set_layout_path_cb(nullptr, lw);
}

static void layout_image_pop_menu_open_archive_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	li_open_archive_cb(nullptr, lw);
}

static void layout_image_pop_menu_copy_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	file_util_copy(nullptr, layout_image_context_list(lw), nullptr, layout_image_popup_click_parent(lw));
}

static void layout_image_pop_menu_move_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	file_util_move(nullptr, layout_image_context_list(lw), nullptr, layout_image_popup_click_parent(lw));
}

static void layout_image_pop_menu_rename_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	file_util_rename(nullptr, layout_image_context_list(lw), layout_image_popup_click_parent(lw));
}

template<gboolean quoted>
static void layout_image_pop_menu_copy_path_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	file_util_path_list_to_clipboard(layout_image_context_list(lw), quoted, ClipboardAction::COPY);
}

static void layout_image_pop_menu_cut_path_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	file_util_path_list_to_clipboard(layout_image_context_list(lw), FALSE, ClipboardAction::CUT);
}

static void layout_image_pop_menu_copy_image_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	g_autoptr(FileDataList) selection = layout_image_selection_list(lw);
	if (selection && selection->next) return;
	auto *source = lw->image;
	if (selection)
		{
		for (auto *imd : lw->split_images)
			{
			if (imd && image_get_fd(imd) == selection->data)
				{
				source = imd;
				break;
				}
			}
		}
	GdkPixbuf *pixbuf = image_get_pixbuf(source);
	if (!pixbuf)
		{
		return;
		}

	GdkDisplay *display = gtk_widget_get_display(layout_image_popup_click_parent(lw));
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

template<gboolean safe_delete>
static void layout_image_pop_menu_delete_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	g_autoptr(FileDataList) list = layout_image_selection_list(lw);
	const gboolean pane_selection = list != nullptr;
	if (!list) list = layout_image_context_list(lw);
	if (pane_selection) layout_image_selection_clear(lw);
	file_util_delete(nullptr, g_steal_pointer(&list), layout_image_popup_click_parent(lw), safe_delete, pane_selection);
}

static void layout_image_pop_menu_collections_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	g_autoptr(FileDataList) selection_list = layout_image_context_list(lw);
	collection_by_path_add_filelist(g_variant_get_string(parameter, nullptr), selection_list);
}

static void layout_image_pop_menu_slideshow_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	layout_image_slideshow_toggle(lw);
}

static void layout_image_pop_menu_slideshow_pause_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	layout_image_slideshow_pause_toggle(lw);
}

static void layout_image_pop_menu_fullscreen_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	layout_image_full_screen_toggle(lw);
}

static void layout_image_pop_menu_animate_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	bool enabled = g_variant_get_boolean(state);

	if (lw->options.animate != enabled)
		{
		layout_image_animate_toggle(lw);
		}

	g_simple_action_set_state(action, state);
}

static void layout_image_pop_menu_hide_tools_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	bool enabled = g_variant_get_boolean(state);

	if (lw->options.tools_hidden != enabled)
		{
		layout_tools_hide_toggle(lw);
		}

	g_simple_action_set_state(action, state);
}

static void layout_image_pop_menu_hide_selectable_toolbars_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	bool enabled = g_variant_get_boolean(state);

	if (lw->options.selectable_toolbars_hidden != enabled)
		{
		layout_selectable_toolbars_toggle(lw);
		}

	g_simple_action_set_state(action, state);
}

#include "layout-image-actions.inc"

static GtkWidget *layout_image_pop_menu_action_window(LayoutWindow *lw)
{
	return lw->full_screen ? lw->full_screen->window : lw->window;
}

static void layout_image_pop_menu_ensure_actions(LayoutWindow *lw)
{
	GtkWidget *window = layout_image_pop_menu_action_window(lw);
	if (g_object_get_data(G_OBJECT(window), LAYOUT_IMAGE_POPUP_ACTIONS_KEY))
		{
		return;
		}

	GApplication *app = g_application_get_default();
	register_actions_from_table(GTK_APPLICATION(app), window, layout_image_actions, get_keyfile_merged(), lw);
	g_object_set_data(G_OBJECT(window), LAYOUT_IMAGE_POPUP_ACTIONS_KEY, GINT_TO_POINTER(TRUE));
}

static void layout_image_pop_menu_set_enabled(LayoutWindow *lw, const gchar *name, gboolean enabled)
{
	GtkWidget *window = layout_image_pop_menu_action_window(lw);
	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(window), name);
	if (action)
		{
		g_simple_action_set_enabled(G_SIMPLE_ACTION(action), enabled);
		}
}

static void layout_image_pop_menu_set_boolean_state(LayoutWindow *lw, const gchar *name, gboolean state)
{
	GtkWidget *window = layout_image_pop_menu_action_window(lw);
	GAction *action = g_action_map_lookup_action(G_ACTION_MAP(window), name);
	if (action)
		{
		g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(state));
		}
}

static void layout_image_pop_menu_append_int32_action_item(GMenu *menu, const gchar *label, const gchar *action, gint32 target)
{
	g_autoptr(GMenuItem) item = g_menu_item_new(label, nullptr);
	g_menu_item_set_action_and_target(item, action, "i", target);
	g_menu_append_item(menu, item);
}

static void layout_image_pop_menu_populate_orientation(GMenu *menu)
{
	layout_image_pop_menu_append_int32_action_item(menu, _("Rotate clockwise 90°"), "win.layout-image-alter", ALTER_ROTATE_90);
	layout_image_pop_menu_append_int32_action_item(menu, _("Rotate counterclockwise 90°"), "win.layout-image-alter", ALTER_ROTATE_90_CC);
	layout_image_pop_menu_append_int32_action_item(menu, _("Rotate 180°"), "win.layout-image-alter", ALTER_ROTATE_180);
	layout_image_pop_menu_append_int32_action_item(menu, _("Mirror"), "win.layout-image-alter", ALTER_MIRROR);
	layout_image_pop_menu_append_int32_action_item(menu, _("Flip"), "win.layout-image-alter", ALTER_FLIP);
	layout_image_pop_menu_append_int32_action_item(menu, _("Original state"), "win.layout-image-alter", ALTER_NONE);
}

static GtkWidget *layout_image_pop_menu(LayoutWindow *lw, GtkWidget *parent, gdouble x, gdouble y)
{
	layout_image_pop_menu_ensure_actions(lw);

	const gchar *path = layout_image_get_path(lw);
	gboolean has_path = path != nullptr;
	g_autoptr(FileDataList) selection = layout_image_selection_list(lw);
	const gboolean has_selection = has_path || selection;
	gboolean fullscreen = layout_image_full_screen_active(lw);
	gboolean class_archive = has_path && lw->image->image_fd->format_class == FORMAT_CLASS_ARCHIVE;
	GtkWidget *popup_parent = parent ? parent : layout_image_popup_click_parent(lw);

	g_object_set_data(G_OBJECT(lw->window), LAYOUT_IMAGE_POPUP_CLICK_PARENT_KEY, popup_parent);

	g_autoptr(GtkBuilder) builder = gtk_builder_new_from_resource(GQ_RESOURCE_PATH_UI "/menu-layout-image.ui");
	GMenu *menu_model = G_MENU(gtk_builder_get_object(builder, "menu-layout-image"));

	GList *editmenu_fd_list = layout_image_get_fd_list(lw);
	GMenu *plugins_menu = G_MENU(gtk_builder_get_object(builder, "plugins-submenu"));
	plugins_menu_populate(plugins_menu, "win.layout-image-plugin-run", editmenu_fd_list);
	file_data_list_free(editmenu_fd_list);

	GMenu *orientation_menu = G_MENU(gtk_builder_get_object(builder, "orientation-submenu"));
	layout_image_pop_menu_populate_orientation(orientation_menu);

	GMenu *collections_menu = G_MENU(gtk_builder_get_object(builder, "collections-submenu"));
	submenu_add_collections_new(collections_menu, "win.layout-image-collections");

	layout_image_pop_menu_set_enabled(lw, "layout-image-plugin-run", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-alter", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-view-in-new-window", has_selection && !fullscreen);
	layout_image_pop_menu_set_enabled(lw, "layout-image-go-to-directory", has_path && !li_check_if_current_path(lw, path));
	layout_image_pop_menu_set_enabled(lw, "layout-image-open-archive", class_archive);
	layout_image_pop_menu_set_enabled(lw, "layout-image-copy", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-move", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-rename", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-copy-path", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-copy-path-unquoted", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-copy-image", selection ? !selection->next : has_path);
	g_autoptr(FileDataList) print_source = layout_image_print_list(lw, popup_parent);
	layout_image_pop_menu_set_enabled(lw, "layout-image-print", print_source != nullptr);
	layout_image_pop_menu_set_enabled(lw, "layout-image-cut-path", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-delete", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-delete-permanent", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-collections", has_selection);
	layout_image_pop_menu_set_enabled(lw, "layout-image-slideshow-pause", layout_image_slideshow_active(lw));
	layout_image_pop_menu_set_enabled(lw, "layout-image-hide-selectable-toolbars", !fullscreen);

	layout_image_pop_menu_set_boolean_state(lw, "layout-image-animate", lw->options.animate);
	layout_image_pop_menu_set_boolean_state(lw, "layout-image-hide-tools", lw->options.tools_hidden);
	layout_image_pop_menu_set_boolean_state(lw, "layout-image-hide-selectable-toolbars", lw->options.selectable_toolbars_hidden);

	if (selection || options->file_ops.confirm_move_to_trash)
		{
		menu_item_include_ellipsis(G_MENU_MODEL(menu_model), "win.layout-image-delete");
		}
	if (selection || options->file_ops.confirm_delete)
		{
		menu_item_include_ellipsis(G_MENU_MODEL(menu_model), "win.layout-image-delete-permanent");
		}

	if (x >= 0 && y >= 0)
		{
		return popup_menu_at(menu_model, popup_parent, x, y);
		}

	return popup_menu(menu_model, popup_parent);
}

void layout_image_menu_popup(LayoutWindow *lw)
{
	GtkWidget *menu;

	menu = layout_image_pop_menu(lw, lw->image ? lw->image->widget : lw->window);
	(void)menu;
}

/*
 *----------------------------------------------------------------------------
 * dnd
 *----------------------------------------------------------------------------
 */

static gint layout_image_dnd_split_index(LayoutWindow *lw, GtkWidget *widget)
{
	for (gint i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		if (lw->split_images[i] && lw->split_images[i]->pr == widget)
			{
			return i;
			}
		}

	return -1;
}

static GdkDragAction layout_image_dnd_select_action(GdkDrop *drop)
{
	GdkDragAction actions = gdk_drop_get_actions(drop);

	if (actions & GDK_ACTION_COPY) return GDK_ACTION_COPY;
	if (actions & GDK_ACTION_MOVE) return GDK_ACTION_MOVE;
	if (actions & GDK_ACTION_LINK) return GDK_ACTION_LINK;

	return GDK_ACTION_NONE;
}

static GdkContentProvider *layout_image_dnd_prepare(GtkDragSource *source, gdouble, gdouble, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
	FileData *fd = nullptr;
	ImageWindow *imd = lw->image;

	const gint i = layout_image_dnd_split_index(lw, widget);
	if (i >= 0)
		{
		DEBUG_LOG(DebugCategory::UI, 3, "dnd get from %d", i); // NOTRANSLATE: Diagnostic message.
		imd = lw->split_images[i];
		fd = image_get_fd(imd);
		}
	else
		{
		fd = layout_image_get_fd(lw);
		}

	if (!fd) return nullptr;

	GdkPixbuf *icon = fd->thumb_pixbuf ? fd->thumb_pixbuf : image_get_pixbuf(imd);
	dnd_set_drag_icon(source, icon, 1, fd);
	GList *list = g_list_append(nullptr, fd);
	GdkContentProvider *provider = dnd_file_list_content_provider(list);
	g_list_free(list);

	return provider;
}

static void layout_image_dnd_end(GtkDragSource *, GdkDrag *drag, gboolean, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);

	if (gdk_drag_get_selected_action(drag) != GDK_ACTION_MOVE) return;

	FileData *fd = layout_image_get_fd(lw);
	gint row = layout_list_get_index(lw, fd);
	if (row < 0) return;

	if (!isfile(fd->path))
		{
		if (static_cast<guint>(row) < layout_list_count(lw) - 1)
			{
			layout_image_next(lw);
			}
		else
			{
			layout_image_prev(lw);
			}
		}
	layout_refresh(lw);
}

static void layout_image_dnd_activate_split(LayoutWindow *lw, GtkWidget *widget)
{
	const gint i = layout_image_dnd_split_index(lw, widget);

	if (i >= 0)
		{
		DEBUG_LOG(DebugCategory::UI, 3, "dnd image activate %d", i); // NOTRANSLATE: Diagnostic message.
		layout_image_activate(lw, i, FALSE);
		}
}

struct LayoutImageDndDropData
{
	GtkWidget *window;
};

static LayoutWindow *layout_image_dnd_drop_data_get_layout(LayoutImageDndDropData *drop_data)
{
	return static_cast<LayoutWindow *>(g_object_get_data(G_OBJECT(drop_data->window), "layout-window"));
}

static void layout_image_dnd_drop_data_free(LayoutImageDndDropData *drop_data)
{
	g_object_unref(drop_data->window);
	g_free(drop_data);
}

static void layout_image_dnd_file_received(GdkDrop *drop, GList *list, gpointer data)
{
	auto *drop_data = static_cast<LayoutImageDndDropData *>(data);
	auto *lw = layout_image_dnd_drop_data_get_layout(drop_data);
	if (!lw)
		{
		gdk_drop_finish(drop, GDK_ACTION_NONE);
		layout_image_dnd_drop_data_free(drop_data);
		return;
		}

	auto action = GDK_ACTION_NONE;

	if (list)
		{
		auto *fd = static_cast<FileData *>(list->data);

		if (isfile(fd->path))
			{
			g_autofree gchar *base = remove_level_from_path(fd->path);
			FileData *dir_fd = file_data_new_dir(base);
			if (dir_fd != lw->dir_fd)
				{
				layout_set_fd(lw, dir_fd);
				}
			file_data_unref(dir_fd);

			gint row = layout_list_get_index(lw, fd);
			if (row == -1)
				{
				layout_image_set_fd(lw, fd);
				}
			else
				{
				layout_image_set_index(lw, row);
				}

			action = layout_image_dnd_select_action(drop);
			}
		else if (isdir(fd->path))
			{
			layout_set_fd(lw, fd);
			layout_image_set_fd(lw, nullptr);
			action = layout_image_dnd_select_action(drop);
			}
		}

	gdk_drop_finish(drop, action);
	layout_image_dnd_drop_data_free(drop_data);
}

static void layout_image_dnd_text_received(GdkDrop *drop, const gchar *text, gpointer data)
{
	auto *drop_data = static_cast<LayoutImageDndDropData *>(data);
	auto *lw = layout_image_dnd_drop_data_get_layout(drop_data);
	if (!lw)
		{
		gdk_drop_finish(drop, GDK_ACTION_NONE);
		layout_image_dnd_drop_data_free(drop_data);
		return;
		}

	auto action = GDK_ACTION_NONE;

	if (text && download_web_file(text, FALSE, lw))
		{
		action = layout_image_dnd_select_action(drop);
		}

	gdk_drop_finish(drop, action);
	layout_image_dnd_drop_data_free(drop_data);
}

static gboolean layout_image_dnd_drop(GtkDropTargetAsync *target, GdkDrop *drop, gdouble, gdouble, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));

	layout_image_dnd_activate_split(lw, widget);

	GdkContentFormats *formats = gdk_drop_get_formats(drop);
	if (gdk_content_formats_contain_gtype(formats, GDK_TYPE_FILE_LIST) ||
	    gdk_content_formats_contain_mime_type(formats, "text/uri-list"))
		{
		auto *drop_data = g_new(LayoutImageDndDropData, 1);
		drop_data->window = GTK_WIDGET(g_object_ref(lw->window));
		dnd_read_file_list_async(drop, layout_image_dnd_file_received, drop_data);
		return TRUE;
		}

	if (gdk_content_formats_contain_mime_type(formats, "text/plain"))
		{
		auto *drop_data = g_new(LayoutImageDndDropData, 1);
		drop_data->window = GTK_WIDGET(g_object_ref(lw->window));
		dnd_read_text_async(drop, layout_image_dnd_text_received, drop_data);
		return TRUE;
		}

	return FALSE;
}

static void layout_image_dnd_init(LayoutWindow *lw, gint i)
{
	ImageWindow *imd = lw->split_images[i];

	GtkDragSource *drag_source = gtk_drag_source_new();
	gtk_drag_source_set_actions(drag_source, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK));
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag_source), 2);
	g_signal_connect(drag_source, "prepare", G_CALLBACK(layout_image_dnd_prepare), lw);
	g_signal_connect(drag_source, "drag-end", G_CALLBACK(layout_image_dnd_end), lw);
	gtk_widget_add_controller(imd->pr, GTK_EVENT_CONTROLLER(drag_source));

	GdkContentFormats *formats = dnd_file_drop_formats(TRUE);
	GtkDropTargetAsync *drop_target = gtk_drop_target_async_new(formats, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK));
	g_signal_connect(drop_target, "drop", G_CALLBACK(layout_image_dnd_drop), lw);
	gtk_widget_add_controller(imd->pr, GTK_EVENT_CONTROLLER(drop_target));
}


/*
 *----------------------------------------------------------------------------
 * manipulation + accessors
 *----------------------------------------------------------------------------
 */

void layout_image_scroll(LayoutWindow *lw, gint x, gint y, gboolean connect_scroll)
{
	gint i;
	if (!layout_valid(&lw)) return;

	image_scroll(lw->image, x, y);

	if (lw->full_screen && lw->image != lw->full_screen->imd)
		{
		image_scroll(lw->full_screen->imd, x, y);
		}

	if (!connect_scroll) return;

	for (i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		if (lw->split_images[i] && lw->split_images[i] != lw->image)
			{
			image_scroll(lw->split_images[i], x, y);
			}
		}

}

void layout_image_zoom_adjust(LayoutWindow *lw, gdouble increment, gboolean connect_zoom)
{
	gint i;
	if (!layout_valid(&lw)) return;

	image_zoom_adjust(lw->image, increment);

	if (lw->full_screen && lw->image != lw->full_screen->imd)
		{
		image_zoom_adjust(lw->full_screen->imd, increment);
		}

	if (!connect_zoom) return;

	for (i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		if (lw->split_images[i] && lw->split_images[i] != lw->image)
			image_zoom_adjust(lw->split_images[i], increment); ;
		}
}

void layout_image_zoom_adjust_at_point(LayoutWindow *lw, gdouble increment, gint x, gint y, gboolean connect_zoom)
{
	gint i;
	if (!layout_valid(&lw)) return;

	image_zoom_adjust_at_point(lw->image, increment, x, y);

	if (lw->full_screen && lw->image != lw->full_screen->imd)
		{
		image_zoom_adjust_at_point(lw->full_screen->imd, increment, x, y);
		}
	if (!connect_zoom && !lw->split_mode) return;

	for (i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		if (lw->split_images[i] && lw->split_images[i] != lw->image &&
						lw->split_images[i]->mouse_wheel_mode)
			image_zoom_adjust_at_point(lw->split_images[i], increment, x, y);
		}
}

void layout_image_zoom_set(LayoutWindow *lw, gdouble zoom, gboolean connect_zoom)
{
	gint i;
	if (!layout_valid(&lw)) return;

	image_zoom_set(lw->image, zoom);

	if (lw->full_screen && lw->image != lw->full_screen->imd)
		{
		image_zoom_set(lw->full_screen->imd, zoom);
		}

	if (!connect_zoom) return;

	for (i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		if (lw->split_images[i] && lw->split_images[i] != lw->image)
			image_zoom_set(lw->split_images[i], zoom);
		}
}

void layout_image_zoom_set_fill_geometry(LayoutWindow *lw, gboolean vertical, gboolean connect_zoom)
{
	gint i;
	if (!layout_valid(&lw)) return;

	image_zoom_set_fill_geometry(lw->image, vertical);

	if (lw->full_screen && lw->image != lw->full_screen->imd)
		{
		image_zoom_set_fill_geometry(lw->full_screen->imd, vertical);
		}

	if (!connect_zoom) return;

	for (i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		if (lw->split_images[i] && lw->split_images[i] != lw->image)
			image_zoom_set_fill_geometry(lw->split_images[i], vertical);
		}
}

void layout_image_alter_orientation(LayoutWindow *lw, AlterType type)
{
	if (!layout_valid(&lw)) return;
	if (!lw || !lw->vf) return;

	vf_selection_foreach(lw->vf, [lw, type](FileData *fd_n) { image_alter_orientation(lw->image, fd_n, type); });
}

static void image_alter_rating(FileData *fd_n, const gchar *rating)
{
	metadata_write_string(fd_n, RATING_KEY, rating);
	read_rating_data(fd_n);
}

void layout_image_rating(LayoutWindow *lw, const gchar *rating)
{
	if (!layout_valid(&lw)) return;
	if (!lw || !lw->vf) return;

	vf_selection_foreach(lw->vf, [rating](FileData *fd_n) { image_alter_rating(fd_n, rating); });
}

void layout_image_reset_orientation(LayoutWindow *lw)
{
	ImageWindow *imd= lw->image;

	if (!layout_valid(&lw)) return;
	if (!imd || !imd->pr || !imd->image_fd) return;

	if (imd->orientation < 1 || imd->orientation > 8) imd->orientation = 1;

	if (options->image.exif_rotate_enable)
		{
		/* ISO/IEC 23008‑12 (HEIF) – Key Sections & Clauses
		 * Annex A – Metadata Specification
		 * Specifies how Exif metadata is carried in HEIF files.
		 * Exif orientation tags are described only as descriptive metadata—decoders are not
		 * required to rotate images based on Exif.
		 * This also applies to jxl files.
		 * Also see commit ac15f03b
		 */
		if (imd->image_fd->supports_exif_orientation())
			{
			imd->orientation = metadata_read_int(imd->image_fd, ORIENTATION_KEY, EXIF_ORIENTATION_TOP_LEFT);
			}
		else
			{
			imd->orientation = EXIF_ORIENTATION_TOP_LEFT;
			}
		}
	else
		{
		imd->orientation = 1;
		}

	if (imd->image_fd->user_orientation != 0)
		{
		 imd->orientation = imd->image_fd->user_orientation;
		}

	pixbuf_renderer_set_orientation(PIXBUF_RENDERER(imd->pr), imd->orientation);
}

void layout_image_set_desaturate(LayoutWindow *lw, gboolean desaturate)
{
	if (!layout_valid(&lw)) return;

	image_set_desaturate(lw->image, desaturate);
}

gboolean layout_image_get_desaturate(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return FALSE;

	return image_get_desaturate(lw->image);
}

void layout_image_set_overunderexposed(LayoutWindow *lw, gboolean overunderexposed)
{
	if (!layout_valid(&lw)) return;

	options->overunderexposed = overunderexposed;
	image_set_overunderexposed(lw->image, overunderexposed);
}

void layout_image_set_ignore_alpha(LayoutWindow *lw, gboolean ignore_alpha)
{
   if (!layout_valid(&lw)) return;

   lw->options.ignore_alpha = ignore_alpha;
   image_set_ignore_alpha(lw->image, ignore_alpha);
}

/* stereo */
StereoPixbufData layout_image_stereo_pixbuf_get(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return STEREO_PIXBUF_DEFAULT;

	return image_stereo_pixbuf_get(lw->image);
}

void layout_image_stereo_pixbuf_set(LayoutWindow *lw, StereoPixbufData stereo_mode)
{
	if (!layout_valid(&lw)) return;

	image_stereo_pixbuf_set(lw->image, stereo_mode);
}

const gchar *layout_image_get_path(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return nullptr;

	return image_get_path(lw->image);
}

FileData *layout_image_get_fd(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return nullptr;

	return image_get_fd(lw->image);
}

CollectionData *layout_image_get_collection(LayoutWindow *lw, CollectInfo **info)
{
	if (!layout_valid(&lw)) return nullptr;

	return image_get_collection(lw->image, info);
}

gint layout_image_get_index(LayoutWindow *lw)
{
	return layout_list_get_index(lw, image_get_fd(lw->image));
}

/*
 *----------------------------------------------------------------------------
 * image changers
 *----------------------------------------------------------------------------
 */

void layout_image_set_fd(LayoutWindow *lw, FileData *fd)
{
	if (!layout_valid(&lw)) return;

	image_change_fd(lw->image, fd, image_zoom_get_default(lw->image));

	if (lw->full_screen && lw->image != lw->full_screen->imd)
		{
		image_change_fd(lw->full_screen->imd, fd, image_zoom_get_default(lw->full_screen->imd));
		}


	layout_list_sync_fd(lw, fd);
	layout_image_slideshow_continue_check(lw);
	layout_bars_new_image(lw);
	layout_image_animate_new_file(lw);

	if (fd)
		{
		image_chain_append_end(fd->path);
		}
}

void layout_image_set_with_ahead(LayoutWindow *lw, FileData *fd, FileData *read_ahead_fd)
{
	if (!layout_valid(&lw)) return;

/** @FIXME This should be handled at the caller: in vflist_select_image
	if (path)
		{
		const gchar *old_path;

		old_path = layout_image_get_path(lw);
		if (old_path && strcmp(path, old_path) == 0) return;
		}
*/
	layout_image_set_fd(lw, fd);
	if (!options->image.enable_read_ahead || options->image.image_cache_max <= 0)
		{
		image_prebuffer_set_list(lw->image, nullptr);
		return;
		}
	g_autoptr(FileDataList) ahead = nullptr;
	const gint current = layout_list_get_index(lw, fd);
	const gint next = layout_list_get_index(lw, read_ahead_fd);
	if (current >= 0 && next >= 0 && current != next)
		{
		const auto selected = layout_selection_list_by_index(lw);
		const auto position = std::find(selected.begin(), selected.end(), current);
		const auto following = std::find(selected.begin(), selected.end(), next);
		const gboolean selection = selected.size() > 1 && position != selected.end() && following != selected.end();
		gint index = selection ? static_cast<gint>(std::distance(selected.begin(), following)) : next;
		const gint total = selection ? static_cast<gint>(selected.size()) : static_cast<gint>(layout_list_count(lw));
		gint direction = next > current ? 1 : -1;
		if (selection)
			{
			const gint old = std::distance(selected.begin(), position);
			if ((old + 1) % total == index) direction = 1;
			else direction = -1;
			}
		// Index a snapshot once rather than traversing the file list for each candidate.
		g_autoptr(FileDataList) displayed = options->image.read_ahead_until_full ? layout_list(lw) : nullptr;
		std::vector<FileData *> ordered;
		if (displayed) ordered.reserve(layout_list_count(lw));
		for (GList *work = displayed; work; work = work->next)
			{
			ordered.push_back(static_cast<FileData *>(work->data));
			}
		const gint limit = options->image.read_ahead_until_full ? total : std::clamp(options->image.read_ahead_images, 1, 32);
		for (gint count = 0; count < limit; ++count)
			{
			if (index < 0 || index >= total) break;
			const gint row = selection ? selected[index] : index;
			auto *candidate = options->image.read_ahead_until_full ? ordered[row] : layout_list_get_fd(lw, row);
			if (!candidate || candidate == fd) break;
			ahead = g_list_prepend(ahead, file_data_ref(candidate));
			index += direction;
			if (selection) index = (index + total) % total;
			}
		}
	ahead = g_list_reverse(ahead);
	image_prebuffer_set_list(lw->image, ahead);
}

void layout_image_set_index(LayoutWindow *lw, gint index)
{
	FileData *fd;
	FileData *read_ahead_fd;
	gint old;

	if (!layout_valid(&lw)) return;

	old = layout_list_get_index(lw, layout_image_get_fd(lw));
	fd = layout_list_get_fd(lw, index);

	if (old > index)
		{
		read_ahead_fd = layout_list_get_fd(lw, index - 1);
		}
	else
		{
		read_ahead_fd = layout_list_get_fd(lw, index + 1);
		}

	if (layout_selection_count(lw) > 1)
		{
		const std::vector<int> x = layout_selection_list_by_index(lw);

		const auto y = std::find(x.cbegin(), x.cend(), index);
		if (y != x.cend())
			{
			gint newindex;

			if ((index > old && (index != x.back() || old != x.front())) ||
			    (old == x.back() && index == x.front()))
				{
				if (const auto next = std::next(y); next != x.cend())
					newindex = *next;
				else
					newindex = x.front();
				}
			else
				{
				if (y != x.cbegin())
					newindex = *(std::prev(y));
				else
					newindex = x.back();
				}

			read_ahead_fd = layout_list_get_fd(lw, newindex);
			}
		}

	layout_image_set_with_ahead(lw, fd, read_ahead_fd);
}

static void layout_image_set_collection_real(LayoutWindow *lw, CollectionData *cd, CollectInfo *info, gboolean forward)
{
	if (!layout_valid(&lw)) return;

	image_change_from_collection(lw->image, cd, info, image_zoom_get_default(lw->image));
	g_autoptr(FileDataList) ahead = nullptr;
	GList *next = g_list_find(cd->list, info);
	const gint limit = options->image.read_ahead_until_full ? G_MAXINT : std::clamp(options->image.read_ahead_images, 1, 32);
	for (gint count = 0; next && count < limit && options->image.enable_read_ahead && options->image.image_cache_max > 0; ++count)
		{
		next = forward ? next->next : next->prev;
		if (!next) break;
		auto *candidate = static_cast<CollectInfo *>(next->data);
		ahead = g_list_prepend(ahead, file_data_ref(candidate->fd));
		}
	ahead = g_list_reverse(ahead);
	image_prebuffer_set_list(lw->image, ahead);

	layout_image_slideshow_continue_check(lw);
	layout_bars_new_image(lw);
}

void layout_image_set_collection(LayoutWindow *lw, CollectionData *cd, CollectInfo *info)
{
	layout_image_set_collection_real(lw, cd, info, TRUE);
	layout_list_sync_fd(lw, layout_image_get_fd(lw));
}

void layout_image_refresh(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;

	image_reload(lw->image);
}

void layout_image_color_profile_set(LayoutWindow *lw, gint input_type, gboolean use_image)
{
	if (!layout_valid(&lw)) return;

	image_color_profile_set(lw->image, input_type, use_image);
}

gboolean layout_image_color_profile_get(LayoutWindow *lw, gint &input_type, gboolean &use_image)
{
	if (!layout_valid(&lw)) return FALSE;

	return image_color_profile_get(lw->image, input_type, use_image);
}

void layout_image_color_profile_set_use(LayoutWindow *lw, gboolean enable)
{
	if (!layout_valid(&lw)) return;

	image_color_profile_set_use(lw->image, enable);
}

gboolean layout_image_color_profile_get_use(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return FALSE;

	return image_color_profile_get_use(lw->image);
}

std::optional<ColorManStatus> layout_image_color_profile_get_status(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return {};

	return image_color_profile_get_status(lw->image);
}

/**
 * @brief Get the next or previous sibling directory in the same parent directory
 * @param lw Layout window
 * @param ascending Sort order
 * @returns FileData for the next/prev directory, or nullptr if none
 *
 * Finds the next/prev (depending on sort order) directory alphabetically
 * after the current directory in the same parent directory.
 * Only returns directories that contain at least one image file.
 */
static FileData *layout_get_next_sibling_dir(LayoutWindow *lw, gboolean ascending)
{
	if (!lw || !lw->dir_fd || !lw->dir_fd->path || (lw->vf && lw->vf->collection)) return nullptr;

	// Read the parent directory to get all subdirectories (don't follow symlinks)
	g_autofree gchar *parent_dir = g_path_get_dirname(lw->dir_fd->path);
	FileDataRef parent_fd = FileData::new_dir(parent_dir);
	if (!parent_fd) return nullptr;

	g_autoptr(FileDataList) dirs = nullptr;
	FileData::FileList::read_list_lstat_all(*parent_fd, nullptr, &dirs);
	if (!dirs) return nullptr;

	// Sort directories by name
	FileData::FileList::SortSettings sort_settings;
	sort_settings.method = SORT_NAME;
	sort_settings.ascending = ascending;
	sort_settings.case_sensitive = FALSE;

	dirs = FileData::FileList::sort(dirs, sort_settings);

	// Find current directory in the list
	g_autofree gchar *current_name = g_path_get_basename(lw->dir_fd->path);
	static const auto is_current_dir = [](gconstpointer data, gconstpointer user_data)
	{
		const auto *fd = static_cast<const FileData *>(data);

		g_autofree gchar *name = g_path_get_basename(fd->path);
		return g_strcmp0(name, static_cast<const gchar *>(user_data));
	};
	GList *current = g_list_find_custom(dirs, current_name, is_current_dir);
	if (!current) return nullptr;

	FileData *next_dir = nullptr;
	for (GList *work = current->next; !next_dir && work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);

		// Check if this directory has any image files
		g_autoptr(FileDataList) sub_files = nullptr;
		FileData::FileList::read_list_lstat_all(fd, &sub_files, nullptr);
		if (sub_files)
			{
			next_dir = fd;
			}
		}

	return file_data_ref(next_dir);
}

/*
 *----------------------------------------------------------------------------
 * list walkers
 *----------------------------------------------------------------------------
 */

void layout_image_next(LayoutWindow *lw)
{
	gint current;
	CollectionData *cd;
	CollectInfo *info;

	if (!layout_valid(&lw)) return;

	if (layout_image_slideshow_active(lw))
		{
		layout_image_slideshow_next(lw);
		return;
		}

	if (layout_selection_count(lw) > 1)
		{
		const std::vector<int> x = layout_selection_list_by_index(lw);
		gint old = layout_list_get_index(lw, layout_image_get_fd(lw));

		const auto y = std::find(x.cbegin(), x.cend(), old);
		if (y != x.cend())
			{
			if (const auto next = std::next(y); next != x.cend())
				layout_image_set_index(lw, *next);
			else if (options->circular_selection_lists)
				{
				layout_image_set_index(lw, x.front());
				}

			return;
			}
		}

	cd = image_get_collection(lw->image, &info);

	if (cd && info)
		{
		info = collection_next_by_info(cd, info);
		if (info)
			{
			layout_image_set_collection_real(lw, cd, info, TRUE);
			}
		else
			{
			image_osd_icon(lw->image, IMAGE_OSD_LAST, -1);
			}
		return;
		}

	current = layout_image_get_index(lw);

	if (current >= 0)
		{
		if (static_cast<guint>(current) < layout_list_count(lw) - 1)
			{
			layout_image_set_index(lw, current + 1);
			}
		else if (options->auto_next_folder)
			{
			FileData *next_dir = layout_get_next_sibling_dir(lw, TRUE);
			if (next_dir)
				{
				layout_set_path(lw, next_dir->path);
				file_data_unref(next_dir);
				// Select the first image in the new folder
				gint count = layout_list_count(lw);
				if (count > 0)
					{
					layout_image_set_index(lw, 0);
					}
				}
			else
				{
				image_osd_icon(lw->image, IMAGE_OSD_LAST, -1);
				}
			}
		else
			{
			image_osd_icon(lw->image, IMAGE_OSD_LAST, -1);
			}
		}
	else
		{
		layout_image_set_index(lw, 0);
		}
}

void layout_image_prev(LayoutWindow *lw)
{
	gint current;
	CollectionData *cd;
	CollectInfo *info;

	if (!layout_valid(&lw)) return;

	if (layout_image_slideshow_active(lw))
		{
		layout_image_slideshow_prev(lw);
		return;
		}

	if (layout_selection_count(lw) > 1)
		{
		const std::vector<int> x = layout_selection_list_by_index(lw);
		gint old = layout_list_get_index(lw, layout_image_get_fd(lw));

		const auto y = std::find(x.cbegin(), x.cend(), old);
		if (y != x.cend())
			{
			if (y != x.cbegin())
				{
				const auto prev = std::prev(y);
				layout_image_set_index(lw, *prev);
				}
			else if (options->circular_selection_lists)
				{
				layout_image_set_index(lw, x.back());
				}

			return;
			}
		}

	cd = image_get_collection(lw->image, &info);

	if (cd && info)
		{
		info = collection_prev_by_info(cd, info);
		if (info)
			{
			layout_image_set_collection_real(lw, cd, info, FALSE);
			}
		else
			{
			image_osd_icon(lw->image, IMAGE_OSD_FIRST, -1);
			}
		return;
		}

	current = layout_image_get_index(lw);

	if (current >= 0)
		{
		if (current > 0)
			{
			layout_image_set_index(lw, current - 1);
			}
		else if (options->auto_next_folder)
			{
			FileData *prev_dir = layout_get_next_sibling_dir(lw, FALSE);
			if (prev_dir)
				{
				layout_set_path(lw, prev_dir->path);
				file_data_unref(prev_dir);
				// Select the last image in the previous folder
				gint count = layout_list_count(lw);
				if (count > 0)
					{
					layout_image_set_index(lw, count - 1);
					}
				}
			else
				{
				image_osd_icon(lw->image, IMAGE_OSD_FIRST, -1);
				}
			}
		else
			{
			image_osd_icon(lw->image, IMAGE_OSD_FIRST, -1);
			}
		}
	else
		{
		layout_image_set_index(lw, layout_list_count(lw) - 1);
		}
}

void layout_image_first(LayoutWindow *lw)
{
	gint current;
	CollectionData *cd;
	CollectInfo *info;

	if (!layout_valid(&lw)) return;

	cd = image_get_collection(lw->image, &info);

	if (cd && info)
		{
		CollectInfo *first_collection;
		first_collection = collection_get_first(cd);
		if (first_collection != info)
			{
			layout_image_set_collection_real(lw, cd, first_collection, TRUE);
			}
		return;
		}

	current = layout_image_get_index(lw);
	if (current != 0 && layout_list_count(lw) > 0)
		{
		layout_image_set_index(lw, 0);
		}
}

void layout_image_last(LayoutWindow *lw)
{
	CollectionData *cd;
	CollectInfo *info;

	if (!layout_valid(&lw)) return;

	cd = image_get_collection(lw->image, &info);

	if (cd && info)
		{
		CollectInfo *last_collection;
		last_collection = collection_get_last(cd);
		if (last_collection != info)
			{
			layout_image_set_collection_real(lw, cd, last_collection, FALSE);
			}
		return;
		}

	const gint count = layout_list_count(lw);
	if (count > 0 && layout_image_get_index(lw) != count - 1)
		{
		layout_image_set_index(lw, count - 1);
		}
}

/*
 *----------------------------------------------------------------------------
 * mouse callbacks
 *----------------------------------------------------------------------------
 */

static gint image_idx(LayoutWindow *lw, ImageWindow *imd)
{
	gint i;

	for (i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		if (lw->split_images[i] == imd)
			break;
		}
	if (i < MAX_SPLIT_IMAGES)
		{
		return i;
		}
	return -1;
}

static void layout_image_focus_in_cb(ImageWindow *imd, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	gint i = image_idx(lw, imd);

	if (i != -1)
		{
		DEBUG_LOG(DebugCategory::UI, 3, "image activate focus_in %d", i); // NOTRANSLATE: Diagnostic message.
		layout_image_activate(lw, i, FALSE);
		}
}


static void layout_image_button_cb(ImageWindow *imd, GqMouseButtonEvent *event, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	GtkWidget *menu;

	switch (event->button)
		{
		case GDK_BUTTON_PRIMARY:
			{
			const auto action = image_click_get_action(options, false, event->press_count);
			switch (action)
				{
				case IMAGE_CLICK_NEXT:
					if (lw->split_mode == SPLIT_NONE) layout_image_next(lw);
					break;
				case IMAGE_CLICK_ACTION:
					image_click_run_action(lw->window, options->image_click_command);
					break;
				case IMAGE_CLICK_OPEN:
					image_open_displayed_item(imd);
					break;
				case IMAGE_CLICK_FULLSCREEN:
					if (image_click_fullscreen_allowed(lw->image_click_fullscreen_time)) layout_image_full_screen_toggle(lw);
					break;
				default:
					break;
				}
			break;
			}
		case GDK_BUTTON_MIDDLE:
			if (image_click_navigation_enabled(options) && lw->split_mode == SPLIT_NONE)
				layout_image_prev(lw);
			break;
		case GDK_BUTTON_SECONDARY:
			menu = layout_image_pop_menu(lw, imd->widget, event->x, event->y);
			(void)menu;
			break;
		default:
			break;
		}
}

static void layout_image_scroll_cb(ImageWindow *imd, const GqScrollEvent *event, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	gint i = image_idx(lw, imd);

	if (i != -1)
		{
		DEBUG_LOG(DebugCategory::UI, 3, "image activate scroll %d", i); // NOTRANSLATE: Diagnostic message.
		layout_image_activate(lw, i, FALSE);
		}

	if (event->direction == GDK_SCROLL_SMOOTH)
		{
		if (event->state & GDK_CONTROL_MASK)
			{
			const gdouble increment = image_smooth_scroll_zoom_delta(imd, event->dy, get_zoom_increment());
			if (increment != 0.0)
				{
				layout_image_zoom_adjust_at_point(lw, increment, event->x, event->y,
				                                  event->state & GDK_SHIFT_MASK);
				}
			}
		else
			{
			gint x;
			gint y;
			image_smooth_scroll_get_deltas(imd, event->dx, event->dy, 10.0, x, y);
			if (x != 0 || y != 0)
				{
				layout_image_scroll(lw, x, y, event->state & GDK_SHIFT_MASK);
				}
			}
		return;
		}


	if ((event->state & GDK_CONTROL_MASK) ||
				(imd->mouse_wheel_mode && !image_click_navigation_enabled(options)))
		{
		switch (event->direction)
			{
			case GDK_SCROLL_UP:
				layout_image_zoom_adjust_at_point(lw, get_zoom_increment(), event->x, event->y, event->state & GDK_SHIFT_MASK);
				break;
			case GDK_SCROLL_DOWN:
				layout_image_zoom_adjust_at_point(lw, -get_zoom_increment(), event->x, event->y, event->state & GDK_SHIFT_MASK);
				break;
			default:
				break;
			}
		}
	else if (options->mousewheel_scrolls)
		{
		image_mousewheel_scroll(imd, event->direction);
		}
	else
		{
		const gint steps = image_scroll_navigation_steps(imd, event);
		for (gint step = 0; step < std::abs(steps); step++)
			{
			if (steps < 0)
				layout_image_prev(lw);
			else
				layout_image_next(lw);
			}
		}
}

static void layout_image_drag_cb(ImageWindow *imd, const GqPointerMotionEvent *event, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	const auto set_scroll_center = [imd, event](ImageWindow *image)
	{
		if (image == imd) return;

		gdouble sx;
		gdouble sy;

		if (event->state & GDK_CONTROL_MASK)
			{
			image_get_scroll_center(imd, sx, sy);
			}
		else
			{
			image_get_scroll_center(image, sx, sy);
			sx += event->dx;
			sy += event->dy;
			}

		image_set_scroll_center(image, sx, sy);
	};

	if (lw->full_screen && lw->full_screen->imd != lw->image)
		{
		set_scroll_center(lw->full_screen->imd);
		}

	if (!(event->state & GDK_SHIFT_MASK)) return;

	for (ImageWindow *split_image : lw->split_images)
		{
		if (split_image)
			{
			set_scroll_center(split_image);
			}
		}
}

static void layout_image_button_inactive_cb(ImageWindow *imd, GqMouseButtonEvent *event, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	g_autoptr(FileDataList) selection = layout_image_selection_list(lw);
	if (event->button == GDK_BUTTON_SECONDARY && selection)
		{
		layout_image_pop_menu(lw, imd->widget, event->x, event->y);
		return;
		}
	GtkWidget *menu;
	gint i = image_idx(lw, imd);

	if (i != -1)
		{
		layout_image_activate(lw, i, FALSE);
		}

	switch (event->button)
		{
		case GDK_BUTTON_SECONDARY:
			menu = layout_image_pop_menu(lw, imd->widget, event->x, event->y);
			(void)menu;
			break;
		default:
			break;
		}

}

static void layout_image_drag_inactive_cb(ImageWindow *imd, const GqPointerMotionEvent *event, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	gint i = image_idx(lw, imd);

	if (i != -1)
		{
		layout_image_activate(lw, i, FALSE);
		}

	/* continue as with active image */
	layout_image_drag_cb(imd, event, data);
}


static void layout_image_set_buttons(LayoutWindow *lw)
{
	image_set_button_func(lw->image, layout_image_button_cb, lw);
	image_set_scroll_func(lw->image, layout_image_scroll_cb, lw);
}

static void layout_image_set_buttons_inactive(LayoutWindow *lw, gint i)
{
	image_set_button_func(lw->split_images[i], layout_image_button_inactive_cb, lw);
	image_set_scroll_func(lw->split_images[i], layout_image_scroll_cb, lw);
}

/* Returns the length of an integer */
static gint num_length(gint num)
{
	gint len = 0;
	if (num < 0) num = -num;
	while (num)
		{
		num /= 10;
		len++;
		}
	return len;
}

static void layout_status_update_pixel_cb(PixbufRenderer *pr, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	if (!data || !layout_valid(&lw) || !lw->image
	    || !lw->options.show_info_pixel || lw->image->unknown) return;

	gint width;
	gint height;
	pixbuf_renderer_get_image_size(pr, width, height);
	if (width < 1 || height < 1) return;

	GqPoint pixel;
	pixbuf_renderer_get_mouse_position(pr, pixel);

	g_autofree gchar *text = nullptr;
	if(pixel.x >= 0 && pixel.y >= 0)
		{
		if (const auto color = pixbuf_renderer_get_pixel_colors(pr, pixel);
		    color.has_value())
			{
			if (gdk_pixbuf_get_has_alpha(pr->pixbuf))
				{
				text = g_strdup_printf(_("[%*d,%*d]: RGBA(%3d,%3d,%3d,%3d)"),
				                       num_length(width - 1), pixel.x,
				                       num_length(height - 1), pixel.y,
				                       color->r, color->g, color->b, color->a);
				}
			else
				{
				text = g_strdup_printf(_("[%*d,%*d]: RGB(%3d,%3d,%3d)"),
				                       num_length(width - 1), pixel.x,
				                       num_length(height - 1), pixel.y,
				                       color->r, color->g, color->b);
				}
			}
		else
			{
			text = g_strdup_printf(_("[%*d,%*d]: RGB(---,---,---)"),
			                       num_length(width - 1), pixel.x,
			                       num_length(height - 1), pixel.y);
			}
		}
	else
		{
		text = g_strdup_printf(_("[%*s,%*s]: RGB(---,---,---)"),
					 num_length(width - 1), " ",
					 num_length(height - 1), " ");
		}
	gtk_label_set_text(GTK_LABEL(lw->info_pixel), text);

	g_autoptr(PangoAttrList) attrs = pango_attr_list_new();
	pango_attr_list_insert(attrs, pango_attr_family_new("Monospace")); // NOTRANSLATE: Font description.
	gtk_label_set_attributes(GTK_LABEL(lw->info_pixel), attrs);
}


/*
 *----------------------------------------------------------------------------
 * setup
 *----------------------------------------------------------------------------
 */

static void layout_image_selection_set(LayoutWindow *lw, gint index, gboolean selected)
{
	lw->split_images_selected[index] = selected;
	auto *imd = lw->split_images[index];
	if (!imd) return;
	if (selected)
		gtk_widget_add_css_class(imd->widget, "pane-selected");
	else
		gtk_widget_remove_css_class(imd->widget, "pane-selected");

	auto *button = GTK_CHECK_BUTTON(g_object_get_data(G_OBJECT(imd->widget), LAYOUT_IMAGE_SELECTION_BUTTON_KEY));
	if (button) gtk_check_button_set_active(button, selected);
}

void layout_image_selection_clear(LayoutWindow *lw)
{
	for (gint i = 0; i < MAX_SPLIT_IMAGES; i++)
		layout_image_selection_set(lw, i, FALSE);
}

static void layout_image_selection_toggled_cb(GtkCheckButton *button, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	for (gint i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		auto *imd = lw->split_images[i];
		if (!imd || g_object_get_data(G_OBJECT(imd->widget), LAYOUT_IMAGE_SELECTION_BUTTON_KEY) != button) continue;
		const gboolean selected = gtk_check_button_get_active(button) && image_get_fd(imd) && lw->split_mode != SPLIT_NONE;
		if (lw->split_images_selected[i] != selected || gtk_check_button_get_active(button) != selected)
			layout_image_selection_set(lw, i, selected);
		break;
		}
}

static void layout_image_selection_enter_cb(GtkEventControllerMotion *controller, gdouble, gdouble, gpointer)
{
	gtk_widget_add_css_class(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller)), "pane-hover");
}

static void layout_image_selection_leave_cb(GtkEventControllerMotion *controller, gpointer)
{
	gtk_widget_remove_css_class(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller)), "pane-hover");
}

GList *layout_image_selection_list(LayoutWindow *lw)
{
	GList *list = nullptr;
	for (gint i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		auto *imd = lw->split_images[i];
		if (!imd || !lw->split_images_selected[i] || !gtk_widget_get_visible(imd->widget)) continue;
		auto *fd = image_get_fd(imd);
		if (fd && !g_list_find(list, fd)) list = g_list_append(list, file_data_ref(fd));
		}
	return list;
}

static void layout_image_selection_changed_cb(ImageWindow *, gpointer data)
{
	layout_image_selection_clear(static_cast<LayoutWindow *>(data));
}

static void layout_image_selection_pressed_cb(GtkGestureClick *gesture, gint, gdouble x, gdouble y, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	const auto state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
	const auto modifiers = GDK_CONTROL_MASK | GDK_SHIFT_MASK;
	if ((state & gtk_accelerator_get_default_mod_mask()) != modifiers || lw->split_mode == SPLIT_NONE) return;

	auto *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	auto *button = GTK_WIDGET(g_object_get_data(G_OBJECT(widget), LAYOUT_IMAGE_SELECTION_BUTTON_KEY));
	auto *target = gtk_widget_pick(widget, x, y, GTK_PICK_DEFAULT);
	if (button && target && (target == button || gtk_widget_is_ancestor(target, button))) return;
	for (gint i = 0; i < MAX_SPLIT_IMAGES; i++)
		{
		auto *imd = lw->split_images[i];
		if (!imd || imd->widget != widget || !image_get_fd(imd)) continue;
		layout_image_selection_set(lw, i, !lw->split_images_selected[i]);
		gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
		break;
		}
}

static void layout_image_update_cb(ImageWindow *, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);
	layout_util_sync_archive(lw);
	layout_status_update_image(lw);
	layout_status_update_info(lw, nullptr);
}

GtkWidget *layout_image_new(LayoutWindow *lw, gint i)
{
	if (!lw->split_image_sizegroup) lw->split_image_sizegroup = gtk_size_group_new(GTK_SIZE_GROUP_BOTH);

	if (!lw->split_images[i])
		{
		lw->split_images[i] = image_new(TRUE);
		lw->split_images[i]->func_file_changed = layout_image_selection_changed_cb;
		lw->split_images[i]->data_file_changed = lw;

		auto *button = gtk_check_button_new();
		gtk_widget_add_css_class(button, "pane-select-button");
		gtk_widget_set_halign(button, GTK_ALIGN_START);
		gtk_widget_set_valign(button, GTK_ALIGN_START);
		gtk_widget_set_margin_start(button, 8);
		gtk_widget_set_margin_top(button, 8);
		gtk_widget_set_focus_on_click(button, FALSE);
		gtk_widget_set_tooltip_text(button, _("Select this image for file operations"));
		gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL,
		                               _("Select this image for file operations"), -1);
		gtk_widget_set_visible(button, lw->split_mode != SPLIT_NONE);
		gtk_overlay_add_overlay(GTK_OVERLAY(lw->split_images[i]->overlay), button);
		g_object_set_data(G_OBJECT(lw->split_images[i]->widget), LAYOUT_IMAGE_SELECTION_BUTTON_KEY, button);
		g_signal_connect(button, "toggled", G_CALLBACK(layout_image_selection_toggled_cb), lw);

		auto *motion = gtk_event_controller_motion_new();
		g_signal_connect(motion, "enter", G_CALLBACK(layout_image_selection_enter_cb), nullptr);
		g_signal_connect(motion, "leave", G_CALLBACK(layout_image_selection_leave_cb), nullptr);
		gtk_widget_add_controller(lw->split_images[i]->widget, motion);

		auto *selection = gtk_gesture_click_new();
		gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(selection), GDK_BUTTON_PRIMARY);
		gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(selection), GTK_PHASE_CAPTURE);
		g_signal_connect(selection, "pressed", G_CALLBACK(layout_image_selection_pressed_cb), lw);
		gtk_widget_add_controller(lw->split_images[i]->widget, GTK_EVENT_CONTROLLER(selection));

		g_object_ref(lw->split_images[i]->widget);

		g_signal_connect(G_OBJECT(lw->split_images[i]->pr), "update-pixel",
				 G_CALLBACK(layout_status_update_pixel_cb), lw);

		image_background_set_color_from_options(lw->split_images[i], FALSE);

		image_auto_refresh_enable(lw->split_images[i], TRUE);

		layout_image_dnd_init(lw, i);
		image_color_profile_set(lw->split_images[i],
					options->color_profile.input_type,
					options->color_profile.use_image);
		image_color_profile_set_use(lw->split_images[i], options->color_profile.enabled);

		gtk_size_group_add_widget(lw->split_image_sizegroup, lw->split_images[i]->widget);
		gtk_widget_set_size_request(lw->split_images[i]->widget, IMAGE_MIN_WIDTH, -1);

		image_set_focus_in_func(lw->split_images[i], layout_image_focus_in_cb, lw);

		lw->split_images_touchpad_zoom[i] = touchpad_zoom_new(lw->split_images[i]->pr, lw);
		}

	return lw->split_images[i]->widget;
}

static void layout_image_deactivate(LayoutWindow *lw, gint i)
{
	if (!lw->split_images[i]) return;
	image_set_update_func(lw->split_images[i], nullptr, nullptr);
	layout_image_set_buttons_inactive(lw, i);
	image_set_drag_func(lw->split_images[i], layout_image_drag_inactive_cb, lw);

	image_attach_window(lw->split_images[i], nullptr, nullptr, nullptr, FALSE);
	image_select(lw->split_images[i], false);

}

/* force should be set after change of lw->split_mode */
void layout_image_activate(LayoutWindow *lw, gint i, gboolean force)
{
	FileData *fd;

	if (!lw->split_images[i]) return;
	if (!force && lw->active_split_image == i) return;

	/* deactivate currently active */
	if (lw->active_split_image != i)
		layout_image_deactivate(lw, lw->active_split_image);

	lw->image = lw->split_images[i];
	lw->active_split_image = i;

	image_set_update_func(lw->image, layout_image_update_cb, lw);
	layout_image_set_buttons(lw);
	image_set_drag_func(lw->image, layout_image_drag_cb, lw);

	image_attach_window(lw->image, lw->window, nullptr, GQ_APPNAME, FALSE);

	/* do not highlight selected image in SPLIT_NONE */
	/* maybe the image should be selected always and highlight should be controlled by
	   another image option */
	image_select(lw->split_images[i], lw->split_mode != SPLIT_NONE);

	fd = image_get_fd(lw->image);

	if (fd)
		{
		layout_set_fd(lw, fd);
		}
	layout_status_update_image(lw);
	layout_util_sync_archive(lw);
}


static void layout_image_setup_split_common(LayoutWindow *lw, gint n)
{
	gboolean frame = (n > 1) || (!lw->options.tools_float && !lw->options.tools_hidden);
	gint i;

	for (i = 0; i < n; i++)
		if (!lw->split_images[i])
			{
			FileData *img_fd = nullptr;
			double zoom = 0.0;

			layout_image_new(lw, i);
			image_set_frame(lw->split_images[i], frame);
			image_set_selectable(lw->split_images[i], (n > 1));

			if (lw->image)
				{
				image_osd_copy_status(lw->image, lw->split_images[i]);
				}

			if (layout_selection_count(lw) > 1)
				{
				GList *work = g_list_last(layout_selection_list(lw));
				gint j = 0;

				while (work && j < i)
					{
					auto fd = static_cast<FileData *>(work->data);
					work = work->prev;

					if (!fd || !*fd->path || fd->parent ||
										fd == lw->split_images[0]->image_fd)
						{
						continue;
						}
					img_fd = fd;

					j++;
					}
				}

			if (!img_fd && lw->image)
				{
				img_fd = image_get_fd(lw->image);
				zoom = image_zoom_get(lw->image);
				}

			if (img_fd)
				{
				gdouble sx;
				gdouble sy;
				image_change_fd(lw->split_images[i], img_fd, zoom);
				image_get_scroll_center(lw->image, sx, sy);
				image_set_scroll_center(lw->split_images[i], sx, sy);
				}
			layout_image_deactivate(lw, i);
			}
		else
			{
			image_set_frame(lw->split_images[i], frame);
			image_set_selectable(lw->split_images[i], (n > 1));
			}

	for (i = 0; i < n; i++)
		{
		auto *button = GTK_WIDGET(g_object_get_data(G_OBJECT(lw->split_images[i]->widget), LAYOUT_IMAGE_SELECTION_BUTTON_KEY));
		gtk_widget_set_visible(button, n > 1);
		}

	for (i = n; i < MAX_SPLIT_IMAGES; i++)
		{
		if (lw->split_images[i])
			{
			touchpad_zoom_remove(lw->split_images[i]->pr, lw->split_images_touchpad_zoom[i]);
			g_object_unref(lw->split_images[i]->widget);
			lw->split_images[i] = nullptr;
			}
		}

	if (!lw->image || lw->active_split_image < 0 || lw->active_split_image >= n)
		{
		layout_image_activate(lw, 0, TRUE);
		}
	else
		{
		/* this will draw the frame around selected image (image_select)
		   on switch from single to split images */
		layout_image_activate(lw, lw->active_split_image, TRUE);
		}
}

static GtkWidget *layout_image_setup_split_none(LayoutWindow *lw)
{
	lw->split_mode = SPLIT_NONE;

	layout_image_setup_split_common(lw, 1);

	return lw->split_images[0]->widget;
}


static GtkWidget *layout_image_setup_split_hv(LayoutWindow *lw, ImageSplitMode mode)
{
	lw->split_mode = mode;

	layout_image_setup_split_common(lw, 2);

	/* horizontal split means vpaned and vice versa */
	GtkWidget *paned = gtk_paned_new((mode == SPLIT_HOR) ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
	DEBUG_NAME(paned);

	gtk_paned_set_start_child(GTK_PANED(paned), lw->split_images[0]->widget);
	gtk_paned_set_end_child(GTK_PANED(paned), lw->split_images[1]->widget);

	gtk_widget_set_visible(lw->split_images[0]->widget, TRUE);
	gtk_widget_set_visible(lw->split_images[1]->widget, TRUE);

	return paned;
}

static GtkWidget *layout_image_setup_split_triple(LayoutWindow *lw)
{
	GtkWidget *hpaned1;
	GtkWidget *hpaned2;
	gint i;
	gint pane_pos;

	lw->split_mode = SPLIT_TRIPLE;

	layout_image_setup_split_common(lw, 3);

	hpaned1 = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	DEBUG_NAME(hpaned1);
	hpaned2 = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	DEBUG_NAME(hpaned2);

	if (lw->bar && gtk_widget_get_visible(lw->bar))
		{
		pane_pos = (gtk_paned_get_position(GTK_PANED(lw->utility_paned))) / 3;
		}
	else
		{
		pane_pos = gtk_widget_get_width(lw->utility_paned) / 3;
		}

	gtk_paned_set_position(GTK_PANED(hpaned1), pane_pos);
	gtk_paned_set_position(GTK_PANED(hpaned2), pane_pos);

	gtk_paned_set_start_child(GTK_PANED(hpaned1), lw->split_images[0]->widget);
	gtk_paned_set_start_child(GTK_PANED(hpaned2), lw->split_images[1]->widget);
	gtk_paned_set_end_child(GTK_PANED(hpaned2), lw->split_images[2]->widget);
	gtk_paned_set_end_child(GTK_PANED(hpaned1), hpaned2);

	for (i = 0; i < 3; i++)
		{
		gtk_widget_set_visible(lw->split_images[i]->widget, TRUE);
		}


	return hpaned1;
}

static GtkWidget *layout_image_setup_split_quad(LayoutWindow *lw)
{
	GtkWidget *hpaned;
	GtkWidget *vpaned1;
	GtkWidget *vpaned2;
	gint i;

	lw->split_mode = SPLIT_QUAD;

	layout_image_setup_split_common(lw, 4);

	hpaned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	DEBUG_NAME(hpaned);
	vpaned1 = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
	DEBUG_NAME(vpaned1);
	vpaned2 = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
	DEBUG_NAME(vpaned2);

	gtk_paned_set_start_child(GTK_PANED(vpaned1), lw->split_images[0]->widget);
	gtk_paned_set_end_child(GTK_PANED(vpaned1), lw->split_images[2]->widget);
	gtk_paned_set_start_child(GTK_PANED(vpaned2), lw->split_images[1]->widget);
	gtk_paned_set_end_child(GTK_PANED(vpaned2), lw->split_images[3]->widget);
	gtk_paned_set_start_child(GTK_PANED(hpaned), vpaned1);
	gtk_paned_set_end_child(GTK_PANED(hpaned), vpaned2);

	for (i = 0; i < 4; i++)
		gtk_widget_set_visible(lw->split_images[i]->widget, TRUE);


	return hpaned;
}

GtkWidget *layout_image_setup_split(LayoutWindow *lw, ImageSplitMode mode)
{
	switch (mode)
		{
		case SPLIT_HOR:
		case SPLIT_VERT:
			lw->split_image_widget = layout_image_setup_split_hv(lw, mode);
			break;
		case SPLIT_TRIPLE:
			lw->split_image_widget = layout_image_setup_split_triple(lw);
			break;
		case SPLIT_QUAD:
			lw->split_image_widget = layout_image_setup_split_quad(lw);
			break;
		case SPLIT_NONE:
		default:
			lw->split_image_widget = layout_image_setup_split_none(lw);
			break;
		}

	return lw->split_image_widget;
}


/*
 *-----------------------------------------------------------------------------
 * maintenance (for rename, move, remove)
 *-----------------------------------------------------------------------------
 */

static void layout_image_maint_renamed(LayoutWindow *lw, FileData *fd)
{
	if (fd == layout_image_get_fd(lw))
		{
		image_set_fd(lw->image, fd);
		}
}

static void layout_image_maint_removed(LayoutWindow *lw, FileData *fd)
{
	if (fd == layout_image_get_fd(lw))
		{
		CollectionData *cd;
		CollectInfo *info;

		cd = image_get_collection(lw->image, &info);
		if (cd && info)
			{
			CollectInfo *next_collection;

			next_collection = collection_next_by_info(cd, info);
			if (!next_collection) next_collection = collection_prev_by_info(cd, info);

			if (next_collection)
				{
				layout_image_set_collection(lw, cd, next_collection);
				return;
				}
			layout_image_set_fd(lw, nullptr);
			}

		/* the image will be set to the next image from the list soon,
		   setting it to NULL here is not necessary*/
		}
}


void layout_image_notify_cb(FileData *fd, NotifyType type, gpointer data)
{
	auto lw = static_cast<LayoutWindow *>(data);

	if (!(type & NOTIFY_CHANGE) || !fd->change) return;

	DEBUG_LOG(DebugCategory::UI, 3, "Notify layout_image: %s %04x", fd->path, type); // NOTRANSLATE: Diagnostic message.

	switch (fd->change->type)
		{
		case FILEDATA_CHANGE_MOVE:
		case FILEDATA_CHANGE_RENAME:
			layout_image_maint_renamed(lw, fd);
			break;
		case FILEDATA_CHANGE_DELETE:
			layout_image_maint_removed(lw, fd);
			break;
		case FILEDATA_CHANGE_COPY:
		case FILEDATA_CHANGE_UNSPECIFIED:
		case FILEDATA_CHANGE_WRITE_METADATA:
			break;
		}

}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
