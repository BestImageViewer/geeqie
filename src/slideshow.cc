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

#include "slideshow.h"

#include <algorithm>
#include <numeric>
#include <random>

#include "collect-io.h"
#include "collect.h"
#include "filedata.h"
#include "fullscreen.h"
#include "image.h"
#include "layout-image.h"
#include "layout.h"
#include "options.h"
#include "pixbuf-renderer.h"
#include "renderer-tiles.h"
#include "view-file.h"

namespace
{

void move_first_list_item(std::deque<gint> &src, std::deque<gint> &dst)
{
	dst.push_front(src.front());
	src.pop_front();
}

inline FileData *slideshow_get_fd(const SlideShow *ss)
{
	return ss->lw ? layout_image_get_fd(ss->lw) : image_get_fd(ss->imd);
}

ImageWindow *slideshow_visible_image(SlideShow *ss)
{
	if (ss->lw && ss->lw->full_screen) return ss->lw->full_screen->imd;
	return ss->lw ? ss->lw->image : ss->imd;
}

void slideshow_transition_clear(SlideShow *ss)
{
	if (!ss->transition_stack) return;
	if (!ss->finish_transition) image_transition_cancel(ss->transition_image);
	g_object_remove_weak_pointer(G_OBJECT(ss->transition_stack),
	                             reinterpret_cast<gpointer *>(&ss->transition_stack));
	ss->transition_stack = nullptr;
	ss->transition_image = nullptr;
}

} // namespace

static void slideshow_timer_reset(SlideShow *ss);

SlideShow::~SlideShow()
{
	g_clear_handle_id(&timeout_id, g_source_remove);
	slideshow_transition_clear(this);
	const auto clear_background = [](ImageWindow *image)
		{
		if (!image) return;
		PIXBUF_RENDERER(image->pr)->slideshow_active = FALSE;
		gtk_widget_queue_draw(image->pr);
		};
	clear_background(slideshow_visible_image(this));
	if (lw)
		{
		for (auto *image : lw->split_images) clear_background(image);
		}
	if (lw && lw->full_screen) clear_background(lw->full_screen->normal_imd);

	if (stop_func) stop_func(this);

	if (filelist) file_data_list_free(filelist);
	if (cd) collection_unref(cd);
	file_data_unref(dir_fd);

	file_data_unref(slide_fd);
}

static void slideshow_list_init(SlideShow *ss, gint start_index)
{
	ss->list_done.clear();
	ss->list.clear();

	if (ss->from_selection)
		{
		const std::vector<int> list = layout_selection_list_by_index(ss->lw);

		std::copy(list.cbegin(), list.cend(), std::back_inserter(ss->list));
		}
	else
		{
		ss->list.resize(ss->slide_count);
		std::iota(ss->list.begin(), ss->list.end(), 0);
		}

	if (options->slideshow.random)
		{
		std::shuffle(ss->list.begin(), ss->list.end(), std::mt19937{std::random_device{}()});
		}
	else if (start_index > 0)
		{
		/* start with specified image by skipping to it */
		const auto n = std::min<gint>(ss->list.size(), start_index);
		for (gint i = 0; i < n; i++)
			{
			move_first_list_item(ss->list, ss->list_done);
			}
		}
}

bool SlideShow::should_continue() const
{
	if (slide_fd != slideshow_get_fd(this)) return false;

	if (filelist) return !cd || !lw || (lw->vf && lw->vf->collection == cd);

	if (cd) return collection_list_size(cd) == slide_count;

	if (!dir_fd || !lw->dir_fd || dir_fd != lw->dir_fd) return false;

	return (from_selection && slide_count == layout_selection_count(lw)) ||
	       (!from_selection && slide_count == layout_list_count(lw));
}

static bool slideshow_repeat_list(SlideShow *ss)
{
	if (ss->rescan)
		{
		GList *updated = ss->rescan();
		file_data_list_free(ss->filelist);
		ss->filelist = updated;
		ss->slide_count = g_list_length(updated);
		}
	slideshow_list_init(ss, -1);
	return !ss->list.empty();
}

static gboolean slideshow_step(SlideShow *ss, gboolean forward, gboolean automatic = FALSE)
{
	if (!ss->should_continue()) return FALSE;

	if (forward)
		{
		if (ss->list.empty() && options->slideshow.repeat)
			{
			if (!slideshow_repeat_list(ss)) return FALSE;
			}
		if (ss->list.empty()) return ss->rescan ? FALSE : TRUE;

		move_first_list_item(ss->list, ss->list_done);
		}
	else
		{
		if (ss->list_done.size() <= 1)
			{
			if (!automatic || !options->slideshow.repeat) return !automatic;
			if (!slideshow_repeat_list(ss)) return FALSE;
			while (!ss->list.empty()) move_first_list_item(ss->list, ss->list_done);
			}
		else
			{
			move_first_list_item(ss->list_done, ss->list);
			}
		}

	slideshow_transition_clear(ss);
	ss->waiting_for_image = true;
	auto *imd = slideshow_visible_image(ss);
	PIXBUF_RENDERER(imd->pr)->slideshow_active = TRUE;
	gtk_widget_queue_draw(imd->pr);
	g_autoptr(GdkPaintable) outgoing = automatic && options->slideshow.transition != GTK_STACK_TRANSITION_TYPE_NONE
	                               ? image_transition_capture(imd) : nullptr;

	gint row = ss->list_done.front();

	file_data_unref(ss->slide_fd);
	ss->slide_fd = nullptr;

	if (ss->filelist)
		{
		ss->slide_fd = file_data_ref((FileData *)g_list_nth_data(ss->filelist, row));
		if (ss->lw && ss->cd)
			layout_image_set_fd(ss->lw, ss->slide_fd);
		else if (ss->lw)
			layout_set_fd(ss->lw, ss->slide_fd);
		else
			image_change_fd(ss->imd, ss->slide_fd, image_zoom_get_default(ss->imd));
		}
	else if (ss->cd)
		{
		CollectInfo *info;

		info = static_cast<CollectInfo *>(g_list_nth_data(ss->cd->list, row));
		ss->slide_fd = file_data_ref(info->fd);

		ImageWindow *imd = ss->lw ? ss->lw->image : ss->imd;
		image_change_from_collection(imd, ss->cd, info, image_zoom_get_default(imd));
		}
	else
		{
		ss->slide_fd = file_data_ref(layout_list_get_fd(ss->lw, row));

		if (ss->from_selection)
			{
			if (ss->lw->vf && ss->lw->vf->collection)
				layout_image_set_fd(ss->lw, ss->slide_fd);
			else
				layout_set_fd(ss->lw, ss->slide_fd);
			layout_status_update_info(ss->lw, nullptr);
			}
		else
			{
			layout_image_set_index(ss->lw, row);
			}
		}

	if (outgoing)
		{
		ss->transition_image = imd;
		ss->transition_stack = imd->view;
		g_object_add_weak_pointer(G_OBJECT(imd->view), reinterpret_cast<gpointer *>(&ss->transition_stack));
		const gint duration = std::clamp(options->slideshow.transition_duration, 50, 5000);
		const auto type = static_cast<GtkStackTransitionType>(std::clamp(options->slideshow.transition,
		                                                             gint(GTK_STACK_TRANSITION_TYPE_NONE),
		                                                             gint(GTK_STACK_TRANSITION_TYPE_ROTATE_LEFT_RIGHT)));
		image_transition_from(imd, outgoing, type, duration);
		}

	// Keep the current cycle intact until the next step, so reversing at its
	// final image can return to the preceding image without losing history.
	if (forward && ss->list.empty() && options->slideshow.repeat) return TRUE;

	if ((forward && ss->list.empty()) ||
	    (!forward && automatic && ss->list_done.size() <= 1 && !options->slideshow.repeat))
		{
		ss->finish_transition = outgoing != nullptr;
		return FALSE;
		}

	/* read ahead */
	if (options->image.enable_read_ahead && (!ss->lw || ss->from_selection))
		{
		gint r;
		if (forward)
			{
			r = ss->list.front();
			}
		else
			{
			if (ss->list_done.size() <= 1) return TRUE;
			r = ss->list_done[1];
			}

		if (ss->filelist)
			{
			image_prebuffer_set(ss->imd, static_cast<FileData *>(g_list_nth_data(ss->filelist, r)));
			}
		else if (ss->cd)
			{
			CollectInfo *info;
			info = static_cast<CollectInfo *>(g_list_nth_data(ss->cd->list, r));
			if (info) image_prebuffer_set(ss->imd, info->fd);
			}
		else if (ss->from_selection)
			{
			image_prebuffer_set(ss->lw->image, layout_list_get_fd(ss->lw, r));
			}
		}

	return TRUE;
}

static gboolean slideshow_loop_cb(gpointer data)
{
	auto *ss = static_cast<SlideShow *>(data);

	if (ss->paused) return G_SOURCE_CONTINUE;
	if (!ss->should_continue())
		{
		delete ss;
		return G_SOURCE_REMOVE;
		}

	auto *imd = slideshow_visible_image(ss);
	auto *pr = PIXBUF_RENDERER(imd->pr);
	const bool rendering = gtk_widget_get_mapped(GTK_WIDGET(pr)) &&
	                       (!pr->complete || !renderer_tiles_is_ready(pr->renderer) ||
	                        (pr->renderer2 && !renderer_tiles_is_ready(pr->renderer2)));
	if (pr->loading || imd->il || rendering)
		{
		if (!ss->waiting_for_image)
			{
			ss->waiting_for_image = true;
			slideshow_timer_reset(ss);
			}
		return G_SOURCE_CONTINUE;
		}

	if (ss->transition_stack && image_transition_active(ss->transition_image))
		{
		return G_SOURCE_CONTINUE;
		}

	if (ss->waiting_for_image)
		{
		ss->waiting_for_image = false;
		slideshow_timer_reset(ss);
		return G_SOURCE_CONTINUE;
		}

	if (slideshow_step(ss, !ss->reversed, TRUE))
		{
		/* Check if the user has changed the timer interval */
		slideshow_timer_reset(ss);

		return G_SOURCE_CONTINUE;
		}

	delete ss;
	return G_SOURCE_REMOVE;
}

static void slideshow_timer_reset(SlideShow *ss)
{
	options->slideshow.delay = std::max(options->slideshow.delay, 1);

	if (ss->timeout_id) g_source_remove(ss->timeout_id);
	const guint interval = ss->waiting_for_image ? 25 : options->slideshow.delay * 1000 / SLIDESHOW_SUBSECOND_PRECISION;
	ss->timeout_id = g_timeout_add(interval, slideshow_loop_cb, ss);
}

static void slideshow_move(SlideShow *ss, gboolean forward)
{
	slideshow_transition_clear(ss);
	if (!slideshow_step(ss, forward))
		{
		delete ss;
		return;
		}

	slideshow_timer_reset(ss);
}

void SlideShow::next()
{
	slideshow_move(this, TRUE);
}

void SlideShow::prev()
{
	slideshow_move(this, FALSE);
}

static SlideShow *slideshow_start_real(SlideShow *ss, gint start_index,
                                       const SlideShow::StopFunc &stop_func)
{
	slideshow_list_init(ss, start_index);

	ss->slide_fd = file_data_ref(slideshow_get_fd(ss));

	if (!slideshow_step(ss, TRUE))
		{
		delete ss;
		return nullptr;
		}

	slideshow_timer_reset(ss);

	ss->stop_func = stop_func;

	return ss;
}

SlideShow *SlideShow::start_from_filelist(LayoutWindow *target_lw, ImageWindow *imd,
                                          GList *list, const StopFunc &stop_func,
                                          const std::function<GList *()> &rescan)
{
	if (!list) return nullptr;

	auto *ss = new SlideShow(target_lw, imd);
	ss->filelist = list;
	ss->rescan = rescan;
	ss->slide_count = g_list_length(ss->filelist);

	return slideshow_start_real(ss, -1, stop_func);
}

SlideShow *SlideShow::start_from_collection(LayoutWindow *target_lw, ImageWindow *imd,
                                            CollectionData *cd, CollectInfo *start_info,
                                            const StopFunc &stop_func)
{
	if (!cd) return nullptr;

	auto *ss = new SlideShow(target_lw, imd);
	ss->cd = collection_ref(cd);
	ss->slide_count = collection_list_size(ss->cd);

	return slideshow_start_real(ss, (!options->slideshow.random && start_info) ?
	                                g_list_index(ss->cd->list, start_info) : -1,
	                            stop_func);
}

SlideShow *SlideShow::start_from_collection_view(LayoutWindow *lw, ImageWindow *imd,
                                                 CollectionData *cd, const StopFunc &stop_func)
{
	if (!cd || !cd->list) return nullptr;
	auto *ss = new SlideShow(lw, imd);
	ss->cd = collection_ref(cd);
	ss->filelist = collection_contents_fd(cd);
	ss->slide_count = g_list_length(ss->filelist);
	ss->rescan = [ss]()
		{
		// Unsaved edits belong to the user and take precedence over disk changes.
		if (ss->cd->changed || !ss->cd->path) return collection_contents_fd(ss->cd);

		g_autoptr(CollectionData) updated = collection_new(ss->cd->path);
		if (collection_load(updated, ss->cd->path, COLLECTION_LOAD_NONE))
			{
			return collection_contents_fd(updated);
			}
		// A missing or temporarily unreadable collection must not lose the playlist.
		return filelist_copy(ss->filelist);
		};
	const int start_index = options->slideshow.random ? -1 : g_list_index(ss->filelist, slideshow_get_fd(ss));
	return slideshow_start_real(ss, start_index, stop_func);
}

SlideShow *SlideShow::start(LayoutWindow *lw, const StopFunc &stop_func)
{
	const guint list_count = layout_list_count(lw);
	if (list_count < 1) return nullptr;

	auto *ss = new SlideShow(lw, nullptr);
	ss->dir_fd = file_data_ref(ss->lw->dir_fd);

	const guint selection_count = layout_selection_count(ss->lw);
	ss->from_selection = (selection_count >= 2);

	gint start_index = -1;
	if (ss->from_selection)
		{
		ss->slide_count = selection_count;
		}
	else
		{
		ss->slide_count = list_count;
		if (!options->slideshow.random)
			{
			const gint start_point = layout_list_get_index(lw, layout_image_get_fd(lw));
			if (start_point >= 0 && static_cast<guint>(start_point) < ss->slide_count)
				{
				start_index = start_point;
				}
			}
		}

	return slideshow_start_real(ss, start_index, stop_func);
}

void SlideShow::get_index_and_total(gint &index, gint &total) const
{
	index = list_done.empty() ? list.size() : list_done.size();
	total = list_done.size() + list.size();
}

gboolean SlideShow::is_paused() const
{
	return paused;
}

void SlideShow::pause_toggle()
{
	paused = !paused;
}

void SlideShow::reverse_toggle()
{
	reversed = !reversed;
	waiting_for_image = true;
	slideshow_timer_reset(this);
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
