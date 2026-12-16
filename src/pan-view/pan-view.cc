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

#include "pan-view.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <glib-object.h>
#include <gtk/gtk.h>

#include "../pan-view.h"
#include "accelerators.h"
#include "actions.h"
#include "bar-exif.h"
#include "cache-loader.h"
#include "cache.h"
#include "collect.h"
#include "compat.h"
#include "date-time.h"
#include "dnd.h"
#include "editors.h"
#include "exif.h"
#include "filedata.h"
#include "fullscreen.h"
#include "geometry.h"
#include "image-load.h"
#include "image.h"
#include "img-view.h"
#include "intl.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "memory-guard.h"
#include "menu.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "pan-calendar.h"
#include "pan-folder.h"
#include "pan-grid.h"
#include "pan-index.h"
#include "pan-item.h"
#include "pan-timeline.h"
#include "pan-types.h"
#include "pan-view-filter.h"
#include "pan-view-search.h"
#include "pixbuf-renderer.h"
#include "pixbuf-util.h"
#include "thumb.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-tabcomp.h"
#include "ui-utildlg.h"
#include "utilops.h"
#include "video-player.h"
#include "window.h"

struct PanCacheData {
	FileDataRef fd_ref{nullptr};
	std::unique_ptr<CacheData> cd;
};

namespace
{

/** @anchor pan_grid
 * @brief Spatial grid cell containing Pan View items
 */
struct PanGrid {
	GdkRectangle rect;
	PanItemList list;
};

constexpr gint PAN_WINDOW_DEFAULT_WIDTH = 720;
constexpr gint PAN_WINDOW_DEFAULT_HEIGHT = 500;

constexpr gint PAN_TILE_SIZE = 512;

constexpr gdouble ZOOM_INCREMENT = 1.0;
constexpr gint ZOOM_LABEL_WIDTH = 64;

constexpr gint PAN_GRID_SIZE = 60;
constexpr gint PAN_GRID_ALPHA = 20;
constexpr GqColor PAN_GRID_COLOR{ 0, 0, 0, PAN_GRID_ALPHA };

constexpr GqColor PAN_BACKGROUND_COLOR{ 150, 150, 150, 255 };

/* popup info box */
constexpr gint PAN_POPUP_BORDER = 1;
constexpr guint8 PAN_POPUP_ALPHA = 255;
constexpr GqColor PAN_POPUP_COLOR{255, 255, 225, PAN_POPUP_ALPHA};
constexpr GqColor PAN_POPUP_BORDER_COLOR{0, 0, 0, PAN_POPUP_ALPHA};

constexpr auto PAN_WINDOW_DATA_KEY = "pan-window";

} // namespace

#define PAN_PREF_GROUP		"pan_view_options"
#define PAN_PREF_HIDE_WARNING	"hide_performance_warning"
#define PAN_PREF_EXIF_PAN_DATE	"use_exif_date"
#define PAN_PREF_INFO_IMAGE	"info_image_size"
#define PAN_PREF_INFO_EXIF	"info_includes_exif"


static void pan_layout_update_idle(PanWindow *pw);

static void pan_fullscreen_toggle(PanWindow *pw, gboolean force_off);

static void pan_window_close(PanWindow *pw);

static void pan_popup_menu(PanWindow *pw, GtkWidget *parent = nullptr, gdouble x = 0, gdouble y = 0);

static void pan_window_dnd_init(PanWindow *pw);
static void pan_window_new_real(FileData *dir_fd);
static void pan_popup_menu_cb(GSimpleAction *, GVariant *, gpointer data);

/*
 *-----------------------------------------------------------------------------
 * the image/thumb loader queue
 *-----------------------------------------------------------------------------
 */

static gboolean pan_queue_step(PanWindow *pw);


static void pan_queue_pi_done(PanWindow *pw, const std::function<GdkPixbuf *(const PanItem *)> &get_pixbuf)
{
	if (!pw->queue_pi) return;

	PanItem *pi = pw->queue_pi;
	pw->queue_pi = nullptr;

	pi->queued = FALSE;

	g_clear_object(&pi->pixbuf);
	pi->pixbuf = get_pixbuf(pi);

	const gint rc = pi->refcount;
	image_area_changed(pw->imd, pi->x, pi->y, pi->width, pi->height);
	pi->refcount = rc;
}

static void pan_queue_thumb_done_cb(ThumbLoader *tl, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);

	pan_queue_pi_done(pw, [tl](const PanItem *){ return thumb_loader_get_pixbuf(tl); });

	g_clear_pointer(&pw->tl, thumb_loader_free);

	while (pan_queue_step(pw)) {}
}

static void pan_queue_image_done_cb(ImageLoader *il, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);

	const auto get_pixbuf = [pw, il](const PanItem *pi) -> GdkPixbuf *
	{
		GdkPixbuf *pixbuf = image_loader_get_pixbuf(pw->il);
		if (!pixbuf) return nullptr;

		g_object_ref(pixbuf);

		if (options->image.exif_rotate_enable)
			{
			if (!il->fd->exif_orientation)
				{
				if (il->fd->supports_exif_orientation())
					{
					il->fd->exif_orientation = metadata_read_int(il->fd, ORIENTATION_KEY, EXIF_ORIENTATION_TOP_LEFT);
					}
				else
					{
					il->fd->exif_orientation = EXIF_ORIENTATION_TOP_LEFT;
					}
				}

			if (il->fd->exif_orientation != EXIF_ORIENTATION_TOP_LEFT)
				{
				g_autoptr(GdkPixbuf) rotated = pixbuf_apply_orientation(pixbuf, il->fd->exif_orientation);
				std::swap(pixbuf, rotated);
				}
			}

		if (pixbuf && pw->size != PAN_IMAGE_SIZE_100 &&
		    (gdk_pixbuf_get_width(pixbuf) > pi->width ||
		     gdk_pixbuf_get_height(pixbuf) > pi->height))
			{
			g_autoptr(GdkPixbuf) scaled = gdk_pixbuf_scale_simple(pixbuf, pi->width, pi->height,
			                                                      options->image.zoom_quality);
			std::swap(pixbuf, scaled);
			}

		return pixbuf;
	};
	pan_queue_pi_done(pw, get_pixbuf);

	g_clear_object(&pw->il);

	while (pan_queue_step(pw))
		;
}

static gboolean pan_queue_step(PanWindow *pw)
{
	if (memory_guard_background_paused()) return FALSE;
	if (pw->queue.empty()) return FALSE;

	PanItem *pi = pw->queue.front();
	pw->queue.pop_front();
	pw->queue_pi = pi;

	if (!pw->queue_pi->fd)
		{
		pw->queue_pi->queued = FALSE;
		pw->queue_pi = nullptr;
		return TRUE;
		}

	g_clear_object(&pw->il);
	thumb_loader_free(pw->tl);
	pw->tl = nullptr;

	if (pi->is_type(PAN_ITEM_IMAGE))
		{
		pw->il = image_loader_new(pi->fd);

		if (pw->size != PAN_IMAGE_SIZE_100)
			{
			image_loader_set_requested_size(pw->il, pi->width, pi->height);
			}

		g_signal_connect(G_OBJECT(pw->il), "error", (GCallback)pan_queue_image_done_cb, pw);
		g_signal_connect(G_OBJECT(pw->il), "done", (GCallback)pan_queue_image_done_cb, pw);

		if (image_loader_start(pw->il)) return FALSE;

		g_clear_object(&pw->il);
		}
	else if (pi->is_type(PAN_ITEM_THUMB))
		{
		pw->tl = thumb_loader_new(pw->thumb_size, pw->thumb_size);

		thumb_loader_set_reuse_cached_size(pw->tl, TRUE);

		thumb_loader_set_callbacks(pw->tl,
					   pan_queue_thumb_done_cb,
					   pan_queue_thumb_done_cb,
					   nullptr, pw);

		if (thumb_loader_start(pw->tl, pi->fd)) return FALSE;

		thumb_loader_free(pw->tl);
		pw->tl = nullptr;
		}

	pw->queue_pi->queued = FALSE;
	pw->queue_pi = nullptr;
	return TRUE;
}

static void pan_queue_add(PanWindow *pw, PanItem *pi)
{
	if (memory_guard_background_paused()) return;
	if (!pi || pi->queued || pi->pixbuf) return;
	if (pw->size <= PAN_IMAGE_SIZE_THUMB_NONE && pi->key != PanKey::Info)
		{
		return;
		}

	pi->queued = TRUE;
	pw->queue.push_front(pi);

	if (!pw->tl && !pw->il) while (pan_queue_step(pw));
}


/*
 *-----------------------------------------------------------------------------
 * tile request/dispose handlers
 *-----------------------------------------------------------------------------
 */

static gboolean pan_window_request_tile_cb(PanWindow *pw, PixbufRenderer *pr,
                                           gint x, gint y, gint width, gint height,
                                           GdkPixbuf *pixbuf)
{
	const GdkRectangle request_rect{x, y, width, height};
	GdkRectangle pan_grid_rect;

	pixbuf_set_rect_fill(pixbuf, 0, 0, width, height, PAN_BACKGROUND_COLOR);

	const auto draw_rect_if_intersect = [pixbuf, &request_rect, x, y](GdkRectangle pan_grid_rect)
	{
		GdkRectangle r;
		if (!gdk_rectangle_intersect(&request_rect, &pan_grid_rect, &r)) return;

		r.x -= x;
		r.y -= y;
		pixbuf_draw_rect_fill(pixbuf, r, PAN_GRID_COLOR);
	};

	pan_grid_rect = request_rect;
	pan_grid_rect.width = 1;
	for (pan_grid_rect.x = (x / PAN_GRID_SIZE) * PAN_GRID_SIZE; pan_grid_rect.x < x + width; pan_grid_rect.x += PAN_GRID_SIZE)
		{
		draw_rect_if_intersect(pan_grid_rect);
		}

	pan_grid_rect = request_rect;
	pan_grid_rect.height = 1;
	for (pan_grid_rect.y = (y / PAN_GRID_SIZE) * PAN_GRID_SIZE; pan_grid_rect.y < y + height; pan_grid_rect.y += PAN_GRID_SIZE)
		{
		draw_rect_if_intersect(pan_grid_rect);
		}

	PanItemList list = pan_layout_intersect(pw, x, y, width, height);

	for (PanItem *pi : list)
		{
		pi->refcount++;

		bool queue = pi->draw(pixbuf, {x, y, width, height}, pw->size, pr);
		if (queue) pan_queue_add(pw, pi);
		}

	return TRUE;
}

static void pan_window_dispose_tile_cb(PanWindow *pw, gint x, gint y, gint width, gint height)
{
	PanItemList list = pan_layout_intersect(pw, x, y, width, height);

	for (PanItem *pi : list)
		{
		if (pi->refcount > 0)
			{
			pi->refcount--;

			if (pi->refcount == 0)
				{
				if (pi->queued)
					{
					pw->queue.remove(pi);
					pi->queued = FALSE;
					}

				if (pw->queue_pi == pi) pw->queue_pi = nullptr;

				g_clear_object(&pi->pixbuf);
				}
			}
		}
}


/*
 *-----------------------------------------------------------------------------
 * misc
 *-----------------------------------------------------------------------------
 */

static void pan_window_message(PanWindow *pw, const gchar *text)
{
	g_return_if_fail(text != nullptr);

	gtk_label_set_text(GTK_LABEL(pw->label_message), text);
}

static void pan_warning_folder(const gchar *path, GtkWidget *parent)
{
	g_autofree gchar *message = g_strdup_printf(_("The pan view does not support the folder \"%s\"."), path);

	warning_dialog(_("Folder not supported"), message,
	               GQ_ICON_DIALOG_INFO, parent);
}

static void pan_window_zoom_limit(PanWindow *pw)
{
	gdouble min;

	switch (pw->size)
		{
		case PAN_IMAGE_SIZE_THUMB_DOTS:
		case PAN_IMAGE_SIZE_THUMB_NONE:
		case PAN_IMAGE_SIZE_THUMB_SMALL:
		case PAN_IMAGE_SIZE_THUMB_NORMAL:
#if 0
			/* easily requires > 512mb ram when window size > 1024x768 and zoom is <= -8 */
			min = -16.0;
			break;
#endif
		case PAN_IMAGE_SIZE_THUMB_LARGE:
			min = -6.0;
			break;
		case PAN_IMAGE_SIZE_10:
		case PAN_IMAGE_SIZE_25:
			min = -4.0;
			break;
		case PAN_IMAGE_SIZE_33:
		case PAN_IMAGE_SIZE_50:
		case PAN_IMAGE_SIZE_100:
		default:
			min = -2.0;
			break;
		}

	image_zoom_set_limits(pw->imd, min, 32.0);
}


/*
 *-----------------------------------------------------------------------------
 * cache
 *-----------------------------------------------------------------------------
 */

static void pan_cache_free(PanWindow *pw)
{
	pw->cache_by_file.clear();
	g_clear_list(&pw->cache_list, delete_cb<PanCacheData>);

	file_data_list_free(pw->cache_todo);
	pw->cache_todo = nullptr;

	pw->cache_count = 0;
	pw->cache_total = 0;
	pw->cache_tick = 0;

	cache_loader_free(pw->cache_cl);
	pw->cache_cl = nullptr;
}

static void pan_cache_fill(PanWindow *pw)
{
	pan_cache_free(pw);

	GList *list = pan_list_tree(pw, SORT_NAME);
	pw->cache_todo = g_list_reverse(list);

	pw->cache_total = g_list_length(pw->cache_todo);
}

static void pan_cache_step_done_cb(CacheLoader *cl, gint, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	if (pw->cache_list)
		{
		PanCacheData *pc;
		pc = static_cast<PanCacheData *>(pw->cache_list->data);

		if (!pc->cd)
			{
			pc->cd.swap(cl->cd);
			}
		}

	cache_loader_free(cl);
	pw->cache_cl = nullptr;

	pan_layout_update_idle(pw);
}

static gboolean pan_cache_step(PanWindow *pw)
{
	FileData *fd;
	CacheDataType load_mask;

	if (!pw->cache_todo) return TRUE;

	fd = static_cast<FileData *>(pw->cache_todo->data);
	pw->cache_todo = g_list_remove(pw->cache_todo, fd);

	auto *pc = new PanCacheData();
	pc->fd_ref.reset(fd);
	file_data_unref(fd);
	pw->cache_by_file[fd] = pc;

	pw->cache_list = g_list_prepend(pw->cache_list, pc);

	cache_loader_free(pw->cache_cl);

	load_mask = CACHE_LOADER_NONE;
	if (pw->size > PAN_IMAGE_SIZE_THUMB_LARGE) load_mask = static_cast<CacheDataType>(load_mask | CACHE_LOADER_DIMENSIONS);
	if (pw->exif_date_enable) load_mask = static_cast<CacheDataType>(load_mask | CACHE_LOADER_DATE);
	pw->cache_cl = cache_loader_new(pc->fd_ref, load_mask,
					pan_cache_step_done_cb, pw);
	return (pw->cache_cl == nullptr);
}

/* This sync date function is optimized for lists with a common sort */
static void pan_cache_sync_date(const PanWindow *pw, GList *list)
{
	for (auto *work = list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		auto found = pw->cache_by_file.find(fd);
		if (found == pw->cache_by_file.end() || !found->second->cd) continue;
		const auto date = found->second->cd->date;
		if (date && *date >= 0) fd->date = *date;
		}
}

GList *pan_cache_sync_list(PanWindow *pw, GList *list)
{
	if (pw->exif_date_enable) pan_cache_sync_date(pw, list);

	return filelist_sort(list, {SORT_TIME, TRUE, TRUE});
}

std::optional<GqSize> pan_cache_get_image_size(PanWindow *pw, const FileData *fd)
{
	if (!fd) return {};

	auto found = pw->cache_by_file.find(fd);
	if (found == pw->cache_by_file.end() || !found->second->cd) return {};
	return found->second->cd->dimensions;
}

/*
 *-----------------------------------------------------------------------------
 * item grid
 *-----------------------------------------------------------------------------
 */

static void pan_grid_clear(PanWindow *pw)
{
	g_list_free_full(pw->list_grid, delete_cb<PanGrid>);
	pw->list_grid = nullptr;

	pw->list.splice(pw->list.end(), pw->list_static);
}

static std::function<bool()> pan_grid_build(PanWindow *pw, gint width, gint height, gint grid_size)
{
	pan_grid_clear(pw);
	if (pw->list.empty()) return []() { return true; };
	const auto count = static_cast<gint>(pw->list.size());
	gint cols = std::clamp(static_cast<gint>((sqrt(static_cast<gdouble>(count) / grid_size) * width / height) + 0.999), 1, (count / grid_size) + 1);
	gint rows = std::max(static_cast<gint>(static_cast<gdouble>(count) / grid_size / cols), 1);
	const gint cw = std::max<gint>(ceil(static_cast<gdouble>(width) / cols), PAN_TILE_SIZE * 2);
	const gint ch = std::max<gint>(ceil(static_cast<gdouble>(height) / rows), PAN_TILE_SIZE * 2);
	rows = (rows * 2) - 1;
	cols = (cols * 2) - 1;
	struct State
	{
		std::vector<PanGrid *> cells;
		PanItemList::iterator item;
	};
	auto state = std::make_shared<State>();
	state->cells.resize(static_cast<std::size_t>(rows) * cols);
	state->item = pw->list.begin();
	for (gint row = 0; row < rows; ++row)
		for (gint col = 0; col < cols; ++col)
			{
			if ((col + 1) * cw / 2 >= width || (row + 1) * ch / 2 >= height) continue;
			auto *grid = new PanGrid();
			grid->rect = {col * cw / 2, row * ch / 2, cw, ch};
			pw->list_grid = g_list_prepend(pw->list_grid, grid);
			state->cells[(static_cast<std::size_t>(row) * cols) + col] = grid;
			}
	return [pw, state, cols, rows, cw, ch]()
		{
		if (state->item == pw->list.end())
			{
			pw->list_static.splice(pw->list_static.end(), pw->list);
			return true;
			}
		auto *item = *state->item++;
		const GdkRectangle rect{item->x, item->y, item->width, item->height};
		// Conservative index bounds include cells overlapping odd-sized boundaries.
		const gint left = std::clamp(static_cast<gint>(((static_cast<gint64>(item->x) - cw) * 2 / cw) - 1), 0, cols - 1);
		const gint right = std::clamp(static_cast<gint>(((static_cast<gint64>(item->x) + item->width) * 2 / cw) + 1), 0, cols - 1);
		const gint top = std::clamp(static_cast<gint>(((static_cast<gint64>(item->y) - ch) * 2 / ch) - 1), 0, rows - 1);
		const gint bottom = std::clamp(static_cast<gint>(((static_cast<gint64>(item->y) + item->height) * 2 / ch) + 1), 0, rows - 1);
		for (gint row = top; row <= bottom; ++row)
			for (gint col = left; col <= right; ++col)
				{
				auto *grid = state->cells[(static_cast<std::size_t>(row) * cols) + col];
				if (grid && gdk_rectangle_intersect(&rect, &grid->rect, nullptr)) grid->list.push_back(item);
				}
		return false;
		};
}


/*
 *-----------------------------------------------------------------------------
 * layout state reset
 *-----------------------------------------------------------------------------
 */

static void pan_window_items_free(PanWindow *pw)
{
	pan_grid_clear(pw);

	pan_item_list_clear(pw->list);

	pw->queue.clear();
	pw->queue_pi = nullptr;

	g_clear_object(&pw->il);

	thumb_loader_free(pw->tl);
	pw->tl = nullptr;

	pw->click_pi = nullptr;
	pw->search_pi = nullptr;
}


/*
 *-----------------------------------------------------------------------------
 * layout generation, queries, sizing
 *-----------------------------------------------------------------------------
 */

static void pan_layout_compute(PanWindow *pw, gint &width, gint &height,
                               gint &scroll_x, gint &scroll_y)
{
	pan_window_items_free(pw);

	switch (pw->size)
		{
		case PAN_IMAGE_SIZE_THUMB_DOTS:
			pw->thumb_size = PAN_THUMB_SIZE_DOTS;
			pw->thumb_gap = PAN_THUMB_GAP_DOTS;
			break;
		case PAN_IMAGE_SIZE_THUMB_NONE:
			pw->thumb_size = PAN_THUMB_SIZE_NONE;
			pw->thumb_gap = PAN_THUMB_GAP_SMALL;
			break;
		case PAN_IMAGE_SIZE_THUMB_SMALL:
			pw->thumb_size = PAN_THUMB_SIZE_SMALL;
			pw->thumb_gap = PAN_THUMB_GAP_SMALL;
			break;
		case PAN_IMAGE_SIZE_THUMB_NORMAL:
		default:
			pw->thumb_size = PAN_THUMB_SIZE_NORMAL;
			pw->thumb_gap = PAN_THUMB_GAP_NORMAL;
			break;
		case PAN_IMAGE_SIZE_THUMB_LARGE:
			pw->thumb_size = PAN_THUMB_SIZE_LARGE;
			pw->thumb_gap = PAN_THUMB_GAP_LARGE;
			break;
		case PAN_IMAGE_SIZE_10:
			pw->image_size = 10;
			pw->thumb_gap = PAN_THUMB_GAP_NORMAL;
			break;
		case PAN_IMAGE_SIZE_25:
			pw->image_size = 25;
			pw->thumb_gap = PAN_THUMB_GAP_NORMAL;
			break;
		case PAN_IMAGE_SIZE_33:
			pw->image_size = 33;
			pw->thumb_gap = PAN_THUMB_GAP_LARGE;
			break;
		case PAN_IMAGE_SIZE_50:
			pw->image_size = 50;
			pw->thumb_gap = PAN_THUMB_GAP_HUGE;
			break;
		case PAN_IMAGE_SIZE_100:
			pw->image_size = 100;
			pw->thumb_gap = PAN_THUMB_GAP_HUGE;
			break;
		}

	width = 0;
	height = 0;
	scroll_x = 0;
	scroll_y = 0;

	switch (pw->layout)
		{
		case PAN_LAYOUT_GRID:
		default:
			pw->layout_step = pan_grid_compute(pw, width, height);
			break;
		case PAN_LAYOUT_FOLDERS_LINEAR:
			pw->layout_step = pan_folder_tree_compute(pw, width, height);
			break;
		case PAN_LAYOUT_FOLDERS_FLOWER:
			pw->layout_step = pan_flower_compute(pw, width, height, scroll_x, scroll_y);
			break;
		case PAN_LAYOUT_CALENDAR:
			pw->layout_step = pan_calendar_compute(pw, width, height);
			break;
		case PAN_LAYOUT_TIMELINE:
			pw->layout_step = pan_timeline_compute(pw, width, height);
			break;
		}

}

PanItemList pan_layout_intersect(PanWindow *pw, gint x, gint y, gint width, gint height)
{
	const GdkRectangle rect{x, y, width, height};

	const auto pan_item_intersect = [&rect](const PanItem *pi)
	{
		const GdkRectangle pi_rect{ pi->x, pi->y, pi->width, pi->height };
		return gdk_rectangle_intersect(&rect, &pi_rect, nullptr);
	};

	static const auto pan_grid_contains_rect = [](gconstpointer data, gconstpointer user_data) -> gint
	{
		const auto *pg = static_cast<const PanGrid *>(data);
		const auto *rect = static_cast<const GdkRectangle *>(user_data);

		GdkRectangle intersection;
		if (!gdk_rectangle_intersect(&pg->rect, rect, &intersection)) return 1;

		return gdk_rectangle_equal(rect, &intersection) ? 0 : 1;
	};

	PanItemList list;
	std::copy_if(pw->list.cbegin(), pw->list.cend(),
	             std::front_inserter(list), pan_item_intersect);

	GList *grid = g_list_find_custom(pw->list_grid, &rect, pan_grid_contains_rect);
	if (grid)
		{
		PanItemList &grid_items = static_cast<PanGrid *>(grid->data)->list;
		std::copy_if(grid_items.cbegin(), grid_items.cend(),
		             std::front_inserter(list), pan_item_intersect);
		}
	else
		{
		std::copy_if(pw->list_static.cbegin(), pw->list_static.cend(),
		             std::front_inserter(list), pan_item_intersect);
		}

	return list;
}

void pan_layout_resize(PanWindow *pw)
{
	GqSize size{};

	const auto get_max_size = [&size](const PanItem *pi)
	{
		size.width = std::max(size.width, pi->x + pi->width);
		size.height = std::max(size.height, pi->y + pi->height);
	};

	for (const PanItem *pi : pw->list) get_max_size(pi);
	for (const PanItem *pi : pw->list_static) get_max_size(pi);

	size.width += PAN_BOX_BORDER * 2;
	size.height += PAN_BOX_BORDER * 2;

	PixbufRenderer *pr = PIXBUF_RENDERER(pw->imd->pr);
	size.width = std::max(size.width, pr->window_width);
	size.height = std::max(size.height, pr->window_height);

	pixbuf_renderer_set_tiles_size(pr, size.width, size.height);
}

static gint pan_layout_update_idle_cb(gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);
	auto &width = pw->layout_width;
	auto &height = pw->layout_height;
	auto &scroll_x = pw->layout_scroll_x;
	auto &scroll_y = pw->layout_scroll_y;
	if (!pw->index || pw->index->scanning())
		{
		pw->idle_id = 0;
		return G_SOURCE_REMOVE;
		}
	if (!pw->index->step()) return G_SOURCE_CONTINUE;
	if (pw->build_phase == PanBuildPhase::Scanning)
		{
		pw->build_phase = PanBuildPhase::Cache;
		if (pw->size > PAN_IMAGE_SIZE_THUMB_LARGE ||
		    (pw->exif_date_enable && (pw->layout == PAN_LAYOUT_TIMELINE || pw->layout == PAN_LAYOUT_CALENDAR))) pan_cache_fill(pw);
		}
	if (pw->build_phase == PanBuildPhase::Cache && pw->cache_todo)
		{
		g_autofree gchar *message = g_strdup_printf(_("Reading image data… %d / %d"), ++pw->cache_count, pw->cache_total);
		if (++pw->cache_tick >= 10)
			{
			pan_window_message(pw, message);
			pw->cache_tick = 0;
			}
		if (pan_cache_step(pw)) return G_SOURCE_CONTINUE;
		pw->idle_id = 0;
		return G_SOURCE_REMOVE;
		}
	if (pw->build_phase == PanBuildPhase::Cache)
		{
		pw->build_phase = PanBuildPhase::Layout;
		pan_window_message(pw, _("Building layout…"));
		gtk_widget_set_sensitive(pw->imd->widget, FALSE);
		// Dispose the old canvas before yielding with a partially constructed layout.
		pixbuf_renderer_set_pixbuf(PIXBUF_RENDERER(pw->imd->pr), nullptr, 1.0);
		pan_layout_compute(pw, width, height, scroll_x, scroll_y);
		}
	const auto deadline = g_get_monotonic_time() + 4000;
	unsigned int steps = 0;
	while (pw->layout_step)
		{
		if (pw->layout_step())
			{
			pw->layout_step = nullptr;
			break;
			}
		if (++steps >= 128 || g_get_monotonic_time() >= deadline) return G_SOURCE_CONTINUE;
		}
	if (pw->build_phase == PanBuildPhase::Layout)
		{
		pan_cache_free(pw);
		pw->build_phase = PanBuildPhase::Grid;
		pan_window_message(pw, _("Building image index…"));
		if (width > 0 && height > 0) pw->grid_step = pan_grid_build(pw, width, height, 1000);
		}
	while (pw->grid_step)
		{
		if (pw->grid_step())
			{
			pw->grid_step = nullptr;
			break;
			}
		if (++steps >= 128 || g_get_monotonic_time() >= deadline) return G_SOURCE_CONTINUE;
		}

	pan_window_zoom_limit(pw);

	if (width > 0 && height > 0)
		{
		gdouble align;

		DEBUG_LOG(DebugCategory::UI, 4, "Canvas size is %d x %d", width, height); // NOTRANSLATE: Diagnostic message.


		const auto tile_request_func = [pw](PixbufRenderer *pr, gint x, gint y, gint width, gint height, GdkPixbuf *pixbuf)
		{
			return pan_window_request_tile_cb(pw, pr, x, y, width, height, pixbuf);
		};
		const auto tile_dispose_func = [pw](PixbufRenderer *, gint x, gint y, gint width, gint height, GdkPixbuf *)
		{
			pan_window_dispose_tile_cb(pw, x, y, width, height);
		};
		pixbuf_renderer_set_tiles(PIXBUF_RENDERER(pw->imd->pr), width, height,
		                          PAN_TILE_SIZE, PAN_TILE_SIZE, 10,
		                          tile_request_func, tile_dispose_func,
		                          1.0);

		if (scroll_x == 0 && scroll_y == 0)
			{
			align = 0.0;
			}
		else
			{
			align = 0.5;
			}
		pixbuf_renderer_scroll_to_point(PIXBUF_RENDERER(pw->imd->pr), scroll_x, scroll_y, align, align);
		}

	const auto filter = (pw->layout == PAN_LAYOUT_CALENDAR) ?
	        [](const PanItem *pi){ return pi->is_type(PAN_ITEM_BOX) && pi->key == PanKey::Dot; } :
	        [](const PanItem *pi){ return pi->is_type(PAN_ITEM_THUMB) || pi->is_type(PAN_ITEM_IMAGE); };

	gint count = 0;
	gint64 size = 0;

	for (const PanItem *pi : pw->list_static)
		{
		if (pi->fd && filter(pi))
			{
			size += pi->fd->size;
			count++;
			}
		}

	g_autofree gchar *ss = text_from_size_abrev(size);
	g_autofree gchar *buf = g_strdup_printf(_("%d images, %s"), count, ss);
	pan_window_message(pw, buf);
	gtk_widget_set_visible(pw->cancel_button, FALSE);
	gtk_widget_set_sensitive(pw->imd->widget, TRUE);
	pw->build_phase = PanBuildPhase::Complete;

	pw->idle_id = 0;
	return G_SOURCE_REMOVE;
}

static void pan_layout_update_idle(PanWindow *pw)
{
	if (!pw->idle_id)
		{
		pw->idle_id = g_timeout_add_full(G_PRIORITY_DEFAULT_IDLE, 1, pan_layout_update_idle_cb, pw, nullptr);
		}
}

void pan_layout_cancel(PanWindow *pw)
{
	if (pw->idle_id) g_source_remove(std::exchange(pw->idle_id, 0));
	if (pw->index) pw->index->cancel();
	pw->layout_step = nullptr;
	pw->grid_step = nullptr;
	pan_cache_free(pw);
	pan_window_items_free(pw);
	pixbuf_renderer_set_pixbuf(PIXBUF_RENDERER(pw->imd->pr), nullptr, 1.0);
	gtk_widget_set_sensitive(pw->imd->widget, TRUE);
	gtk_widget_set_visible(pw->cancel_button, FALSE);
	pw->build_phase = PanBuildPhase::Cancelled;
	pw->index.reset();
	pan_window_message(pw, _("Indexing canceled"));
}

void pan_layout_update(PanWindow *pw)
{
	if (pw->idle_id) g_source_remove(std::exchange(pw->idle_id, 0));
	if (pw->index) pw->index->cancel();
	pw->layout_step = nullptr;
	pw->grid_step = nullptr;
	pan_cache_free(pw);
	pw->build_phase = PanBuildPhase::Scanning;
	gtk_widget_set_sensitive(pw->imd->widget, TRUE);
	gtk_widget_set_visible(pw->cancel_button, TRUE);
	pan_window_message(pw, _("Scanning folders…"));
	pw->index = PanIndex::start(pw, [pw]() { pan_layout_update_idle(pw); });
}

static void pan_layout_set_fd(PanWindow *pw, FileData *dir_fd)
{
	if (!dir_fd) return;

	if (strcmp(dir_fd->path, G_DIR_SEPARATOR_S) == 0)
		{
		pan_warning_folder(dir_fd->path, pw->window);
		return;
		}

	file_data_unref(pw->dir_fd);
	pw->dir_fd = file_data_ref(dir_fd);

	pan_layout_update(pw);
}


/*
 *-----------------------------------------------------------------------------
 * keyboard handlers
 *-----------------------------------------------------------------------------
 */

static FileData *pan_menu_click_fd(PanWindow *pw)
{
	if (pw->click_pi && pw->click_pi->fd) return pw->click_pi->fd;
	return nullptr;
}

template<int x_step, int y_step, GdkModifierType modifiers>
static void pan_scroll_action_cb(GSimpleAction *action, GVariant *, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);
	gint x = x_step;
	gint y = y_step;
	keyboard_scroll_calc(x, y, modifiers, g_str_hash(g_action_get_name(G_ACTION(action))),
	                     static_cast<guint32>(g_get_monotonic_time() / 1000));
	image_scroll(pw->imd, x, y);
}

template<int x_step, int y_step>
static void pan_page_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);
	auto *pr = PIXBUF_RENDERER(pw->imd->pr);
	image_scroll(pw->imd, x_step * (pr->vis_width / 2), y_step * (pr->vis_height / 2));
}

static gboolean pan_window_key_press_cb(GtkEventControllerKey *controller, guint keyval, guint, GdkModifierType state, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);
	auto *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	if (action_matches_shortcut("win.pan-win-close-window", keyval, state) &&
	    !focused_context_shortcut_matches(widget, keyval, state))
		return gtk_widget_activate_action(pw->window, "win.pan-win-close-window", nullptr);

	auto *root = gtk_widget_get_root(widget);
	auto *focus = root ? gtk_root_get_focus(root) : nullptr;
	if (focus && (focus == pw->imd->frame || focus == pw->imd->pr || focus == pw->imd->view || focus == pw->imd->widget))
		return activate_context_shortcut(pw->window, get_pan_view_actions(), keyval, state);
	return FALSE;
}

/*
 *-----------------------------------------------------------------------------
 * info popup
 *-----------------------------------------------------------------------------
 */

static void pan_info_calc_text_alignment(PanWindow *pw, PanItem *pbox, FileData *fd)
{
	PanTextAlignment ta{ pw, pbox->x + PREF_PAD_BORDER, pbox->y + PREF_PAD_BORDER, PanKey::Info };

	ta.add(_("Filename:"), fd->name);

	g_autofree gchar *location_buf = remove_level_from_path(fd->path);
	ta.add(_("Location:"), location_buf);

	ta.add(_("Date:"), text_from_time(fd->date));

	g_autofree gchar *size_buf = text_from_size(fd->size);
	ta.add(_("Size:"), size_buf);

	if (pw->info_includes_exif)
		{
		const auto add_exif = [fd, &ta](const gchar *key, const gchar *title)
		{
			g_autofree gchar *text = metadata_read_string(fd, key, METADATA_FORMATTED);
			if (text && text[0] != '\0')
				{
				ta.add(title, text);
				}
		};

		bar_pane_exif_foreach(add_exif);
		}

	ta.calc(pbox);
}

void pan_info_update(PanWindow *pw, PanItem *pi)
{
	PanItem *pbox;
	PanItem *p;

	if (pw->click_pi == pi) return;
	if (pi && !pi->fd) pi = nullptr;

	pan_item_remove_by_key(pw, PanKey::Info);
	pw->click_pi = pi;

	if (!pi) return;

	DEBUG_LOG(DebugCategory::UI, 3, "info set to %s", pi->fd->path); // NOTRANSLATE: Diagnostic message.

	pbox = pan_item_box_new(pw, nullptr, pi->x + pi->width + 4, pi->y, 10, 10,
	                        PAN_POPUP_COLOR, PAN_POPUP_BORDER, PAN_POPUP_BORDER_COLOR);
	pbox->set_key(PanKey::Info);

	GqPoint c1{pi->x + pi->width - 8, pi->y + 8};
	if (pi->is_type(PAN_ITEM_THUMB) && pi->pixbuf)
		{
		gint w = gdk_pixbuf_get_width(pi->pixbuf);
		gint h = gdk_pixbuf_get_height(pi->pixbuf);

		c1.x -= (pi->width - w) / 2;
		c1.y += (pi->height - h) / 2;
		}

	GqPoint c2{pbox->x + 1, pbox->y + 36};
	GqPoint c3{pbox->x + 1, pbox->y + 12};

	p = pan_item_tri_new(pw, c1, c2, c3, PAN_POPUP_COLOR,
	                     PAN_BORDER_1_3, PAN_POPUP_BORDER_COLOR);
	p->set_key(PanKey::Info);
	pan_item_added(pw, p);

	pan_info_calc_text_alignment(pw, pbox, pi->fd);

	pan_item_box_shadow(pbox, PAN_SHADOW_OFFSET * 2, PAN_SHADOW_FADE * 2);
	pan_item_added(pw, pbox);

	if (pw->info_image_size > PAN_IMAGE_SIZE_THUMB_NONE)
		{
		GqSize size;
		if (image_load_dimensions(pi->fd, size))
			{
			gint scale = 25;

			switch (pw->info_image_size)
				{
				case PAN_IMAGE_SIZE_10:
					scale = 10;
					break;
				case PAN_IMAGE_SIZE_25:
					scale = 25;
					break;
				case PAN_IMAGE_SIZE_33:
					scale = 33;
					break;
				case PAN_IMAGE_SIZE_50:
					scale = 50;
					break;
				case PAN_IMAGE_SIZE_100:
					scale = 100;
					break;
				default:
					break;
				}

			size.width = std::max(1, size.width * scale / 100);
			size.height = std::max(1, size.height * scale / 100);

			pbox = pan_item_box_new(pw, nullptr, pbox->x, pbox->y + pbox->height + 8, 10, 10,
			                        PAN_POPUP_COLOR, PAN_POPUP_BORDER, PAN_POPUP_BORDER_COLOR);
			pbox->set_key(PanKey::Info);

			p = pan_item_image_new(pw, file_data_new_group(pi->fd->path),
			                       pbox->x + PREF_PAD_BORDER, pbox->y + PREF_PAD_BORDER, size.width, size.height);
			p->set_key(PanKey::Info);

			pbox->set_size_by_item(p, PREF_PAD_BORDER);

			pan_item_box_shadow(pbox, PAN_SHADOW_OFFSET * 2, PAN_SHADOW_FADE * 2);
			pan_item_added(pw, pbox);
			}
		}

	pan_layout_resize(pw);
}


/*
 *-----------------------------------------------------------------------------
 * main window
 *-----------------------------------------------------------------------------
 */

static void button_cb(PixbufRenderer *pr, GqMouseButtonEvent *event, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	PanItem *pi = nullptr;
	gint rx;
	gint ry;

	rx = ry = 0;
	if (pr->scale)
		{
		rx = static_cast<gdouble>(pr->x_scroll + event->x - pr->x_offset) / pr->scale;
		ry = static_cast<gdouble>(pr->y_scroll + event->y - pr->y_offset) / pr->scale;
		}

	pi = pan_item_find_by_coord(pw, PAN_ITEM_BOX, rx, ry, PanKey::Info);
	if (pi && event->button == GDK_BUTTON_PRIMARY)
		{
		pan_info_update(pw, nullptr);
		return;
		}

	pi = pan_item_find_by_coord(pw, get_pan_item_type(pw->size), rx, ry, PanKey::None);

	switch (event->button)
		{
		case GDK_BUTTON_PRIMARY:
			pan_info_update(pw, pi);

			if (!pi && pw->layout == PAN_LAYOUT_CALENDAR)
				{
				pi = pan_item_find_by_coord(pw, PAN_ITEM_BOX, rx, ry, PanKey::Day);
				pan_calendar_update(pw, pi);
				}
			break;
		case GDK_BUTTON_MIDDLE:
			break;
		case GDK_BUTTON_SECONDARY:
			pan_info_update(pw, pi);
			pan_popup_menu(pw, GTK_WIDGET(pw->imd->pr), event->x, event->y);
			break;
		default:
			break;
		}
}

static void scroll_cb(ImageWindow *imd, const GqScrollEvent *event, gpointer)
{
	gint w;
	gint h;
	auto *pr = PIXBUF_RENDERER(imd->pr);

	w = pr->vis_width;
	h = pr->vis_height;

	if (!(event->state & GDK_SHIFT_MASK))
		{
		w /= 3;
		h /= 3;
		}

	if (event->state & GDK_CONTROL_MASK)
		{
		if (event->direction == GDK_SCROLL_SMOOTH)
			{
			const gdouble increment = image_smooth_scroll_zoom_delta(imd, event->dy, ZOOM_INCREMENT);
			if (increment != 0.0)
				{
				pixbuf_renderer_zoom_adjust_at_point(pr, increment, event->x, event->y);
				}
			return;
			}

		switch (event->direction)
			{
			case GDK_SCROLL_UP:
				pixbuf_renderer_zoom_adjust_at_point(pr, ZOOM_INCREMENT, event->x, event->y);
				break;
			case GDK_SCROLL_DOWN:
				pixbuf_renderer_zoom_adjust_at_point(pr, -ZOOM_INCREMENT, event->x, event->y);
				break;
			default:
				break;
			}
		}
	else
		{
		if (event->direction == GDK_SCROLL_SMOOTH)
			{
			gint x;
			gint y;
			image_smooth_scroll_get_deltas(imd, event->dx, event->dy, 25.0, x, y);
			if (x != 0 || y != 0) pixbuf_renderer_scroll(pr, x, y);
			return;
			}

		switch (event->direction)
			{
			case GDK_SCROLL_UP:
				pixbuf_renderer_scroll(pr, 0, -h);
				break;
			case GDK_SCROLL_DOWN:
				pixbuf_renderer_scroll(pr, 0, h);
				break;
			case GDK_SCROLL_LEFT:
				pixbuf_renderer_scroll(pr, -w, 0);
				break;
			case GDK_SCROLL_RIGHT:
				pixbuf_renderer_scroll(pr, w, 0);
				break;
			default:
				break;
			}
		}
}

static void pan_image_set_buttons(PanWindow *pw, ImageWindow *imd)
{
	g_signal_connect(G_OBJECT(imd->pr), "clicked",
			 G_CALLBACK(button_cb), pw);
	image_set_scroll_func(imd, scroll_cb, pw);
}

static void pan_fullscreen_toggle(PanWindow *pw, gboolean force_off)
{
	if (force_off && !pw->fs) return;

	if (pw->fs)
		{
		fullscreen_stop(pw->fs);
		}
	else
		{
		const auto pan_fullscreen_stop_func = [pw](FullScreenData *)
		{
			pw->fs = nullptr;
			pw->imd = pw->imd_normal;
		};
		pw->fs = fullscreen_start(pw->window, pw->imd, pan_fullscreen_stop_func);
		pan_image_set_buttons(pw, pw->fs->imd);
		GtkEventController *controller = gtk_event_controller_key_new();
		gtk_event_controller_set_name(controller, "pan-panning-shortcuts");
		gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
		g_signal_connect(controller, "key-pressed", G_CALLBACK(pan_window_key_press_cb), pw);
		gtk_widget_add_controller(pw->fs->window, controller);
		register_context_shortcuts(GTK_APPLICATION(g_application_get_default()), pw->fs->window, get_pan_view_actions());

		pw->imd = pw->fs->imd;
		}
}

static void pan_window_image_zoom_cb(PixbufRenderer *, gdouble, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	g_autofree gchar *text = image_zoom_get_as_text(pw->imd);
	gtk_label_set_text(GTK_LABEL(pw->label_zoom), text);
}

static void pan_window_image_scroll_notify_cb(PixbufRenderer *pr, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	GtkAdjustment *adj;
	GdkRectangle rect;
	gint width;
	gint height;

	if (pr->scale == 0.0) return;

	pixbuf_renderer_get_visible_rect(pr, rect);
	pixbuf_renderer_get_image_size(pr, width, height);

	adj = gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(pw->scrollbar_h));
	g_signal_handlers_block_matched(adj, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, pw);
	gtk_adjustment_set_page_size(adj, rect.width);
	gtk_adjustment_set_page_increment(adj, gtk_adjustment_get_page_size(adj) / 2.0);
	gtk_adjustment_set_step_increment(adj, 48.0 / pr->scale);
	gtk_adjustment_set_lower(adj, 0.0);
	gtk_adjustment_set_upper(adj, std::max<gdouble>(width, 1.0));
	gtk_adjustment_set_value(adj, static_cast<gdouble>(rect.x));
	g_signal_handlers_unblock_matched(adj, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, pw);

	adj = gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(pw->scrollbar_v));
	g_signal_handlers_block_matched(adj, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, pw);
	gtk_adjustment_set_page_size(adj, rect.height);
	gtk_adjustment_set_page_increment(adj, gtk_adjustment_get_page_size(adj) / 2.0);
	gtk_adjustment_set_step_increment(adj, 48.0 / pr->scale);
	gtk_adjustment_set_lower(adj, 0.0);
	gtk_adjustment_set_upper(adj, std::max<gdouble>(height, 1.0));
	gtk_adjustment_set_value(adj, static_cast<gdouble>(rect.y));
	g_signal_handlers_unblock_matched(adj, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, pw);
}

static void pan_window_scrollbar_h_value_cb(GtkAdjustment *adjustment, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	PixbufRenderer *pr;
	gint x;

	pr = PIXBUF_RENDERER(pw->imd_normal->pr);

	if (!pr->scale) return;

	x = static_cast<gint>(gtk_adjustment_get_value(adjustment));

	pixbuf_renderer_scroll_to_point(pr, x, static_cast<gint>(static_cast<gdouble>(pr->y_scroll) / pr->scale), 0.0, 0.0);
}

static void pan_window_scrollbar_v_value_cb(GtkAdjustment *adjustment, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	PixbufRenderer *pr;
	gint y;

	pr = PIXBUF_RENDERER(pw->imd_normal->pr);

	if (!pr->scale) return;

	y = static_cast<gint>(gtk_adjustment_get_value(adjustment));

	pixbuf_renderer_scroll_to_point(pr, static_cast<gint>(static_cast<gdouble>(pr->x_scroll) / pr->scale), y, 0.0, 0.0);
}

static void pan_window_layout_change_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);

	pw->layout = static_cast<PanLayoutType>(gtk_drop_down_get_selected(drop_down));
	pan_layout_update(pw);
}

static void pan_window_layout_size_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);

	pw->size = static_cast<PanImageSize>(gtk_drop_down_get_selected(drop_down));
	pan_layout_update(pw);
}

static void pan_window_entry_activate_cb(PanWindow *pw, const gchar *new_text)
{
	g_autofree gchar *path = remove_trailing_slash(new_text);
	parse_out_relatives(path);

	if (!isdir(path))
		{
		warning_dialog(_("Folder not found"),
		               _("The entered path is not a folder"),
		               GQ_ICON_DIALOG_WARNING, pw->path_entry);
		return;
		}

	FileData *dir_fd = file_data_new_dir(path);
	tab_completion_append_to_history(pw->path_entry, path);

	pan_layout_set_fd(pw, dir_fd);
	file_data_unref(dir_fd);
}

PanWindow *pan_window_from_widget(GtkWidget *window)
{
	return static_cast<PanWindow *>(g_object_get_data(G_OBJECT(window), PAN_WINDOW_DATA_KEY));
}

static void pan_window_close(PanWindow *pw)
{
	pref_list_int_set(PAN_PREF_GROUP, PAN_PREF_EXIF_PAN_DATE, pw->exif_date_enable);
	pref_list_int_set(PAN_PREF_GROUP, PAN_PREF_INFO_IMAGE, pw->info_image_size);
	pref_list_int_set(PAN_PREF_GROUP, PAN_PREF_INFO_EXIF, pw->info_includes_exif);

	if (pw->idle_id) g_source_remove(pw->idle_id);
	if (pw->index) pw->index->cancel();
	pw->layout_step = nullptr;
	pw->grid_step = nullptr;

	pan_fullscreen_toggle(pw, TRUE);
	pan_search_ui_destroy(g_steal_pointer(&pw->search_ui));
	pan_filter_ui_destroy(g_steal_pointer(&pw->filter_ui));
	g_object_set_data(G_OBJECT(pw->window), PAN_WINDOW_DATA_KEY, nullptr);
	gtk_window_destroy(GTK_WINDOW(pw->window));

	pan_window_items_free(pw);
	pan_cache_free(pw);

	file_data_unref(pw->dir_fd);

	delete pw;
}

static gboolean pan_window_delete_cb(GtkWidget *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	pan_window_close(pw);
	return TRUE;
}

/*
 *-----------------------------------------------------------------------------
 * performance warnings
 *-----------------------------------------------------------------------------
 */

static void pan_warning_ok_cb(GenericDialog *gd, gpointer data)
{
	auto dir_fd = static_cast<FileData *>(data);

	generic_dialog_close(gd);

	pan_window_new_real(dir_fd);
	file_data_unref(dir_fd);
}

static void pan_warning_hide_cb(GtkWidget *button, gpointer)
{
	gboolean hide_dlg;

	hide_dlg = gtk_check_button_get_active(GTK_CHECK_BUTTON(button));
	pref_list_int_set(PAN_PREF_GROUP, PAN_PREF_HIDE_WARNING, hide_dlg);
}

static gboolean pan_warning(FileData *dir_fd)
{
	GenericDialog *gd;
	GtkWidget *box;
	GtkWidget *group;
	GtkWidget *checkbox;
	GtkWidget *ct_button;

	if (dir_fd && strcmp(dir_fd->path, G_DIR_SEPARATOR_S) == 0)
		{
		pan_warning_folder(dir_fd->path, nullptr);
		return TRUE;
		}

	if (options->thumbnails.enable_caching) return FALSE;

	gboolean hide_dlg = pref_list_int_get(PAN_PREF_GROUP, PAN_PREF_HIDE_WARNING, FALSE);
	if (hide_dlg) return FALSE;

	gd = generic_dialog_new(_("Pan View Performance"), "pan_view_warning", nullptr, FALSE,
				nullptr, nullptr);
	gd->data = file_data_ref(dir_fd);
	generic_dialog_add_button(gd, GQ_ICON_OK, "OK",
				  pan_warning_ok_cb, TRUE);

	box = generic_dialog_add_message(gd, GQ_ICON_DIALOG_INFO,
					 _("Pan view performance may be poor."),
					 _("Enable thumbnail caching to reuse thumbnails in Pan View.\nEither Geeqie's own cache or the shared thumbnail cache can be used.\nThe first visit may still take time while thumbnails are created."), TRUE);

	group = pref_box_new(box, FALSE, GTK_ORIENTATION_HORIZONTAL, 0);
	pref_spacer(group, PREF_PAD_INDENT);
	group = pref_box_new(group, TRUE, GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);

	ct_button = pref_checkbox_new_int(group, _("Cache thumbnails"),
					  options->thumbnails.enable_caching, &options->thumbnails.enable_caching);
	checkbox = pref_checkbox_new_int(group, _("Use shared thumbnail cache"),
				       options->thumbnails.spec_standard, &options->thumbnails.spec_standard);
	pref_checkbox_link_sensitivity(ct_button, checkbox);

	pref_line(box, 0);

	pref_checkbox_new(box, _("Do not show this dialog again"), hide_dlg,
			  G_CALLBACK(pan_warning_hide_cb), nullptr);

	gtk_window_present(GTK_WINDOW(gd->dialog));

	return TRUE;
}


/*
 *-----------------------------------------------------------------------------
 * entry point
 *-----------------------------------------------------------------------------
 */

void pan_window_new(FileData *dir_fd)
{
	if (pan_warning(dir_fd)) return;

	pan_window_new_real(dir_fd);
}


/*
 *-----------------------------------------------------------------------------
 * menus
 *-----------------------------------------------------------------------------
 */

static void pan_new_window_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	FileData *fd;

	fd = pan_menu_click_fd(pw);
	if (fd)
		{
		pan_fullscreen_toggle(pw, TRUE);
		view_window_new(fd);
		}
}

static void pan_go_to_original_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	FileData *fd;

	LayoutWindow *lw = get_current_layout();
	if (!lw) return;

	fd = pan_menu_click_fd(pw);
	if (fd)
		{
		layout_set_fd(lw, fd);
		}
}

static void pan_edit_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);
	if (!pw) return;

	FileData *fd = pan_menu_click_fd(pw);
	if (!fd) return;

	const char *key = g_variant_get_string(parameter, nullptr);

	if (!editor_window_flag_set(key))
		{
		pan_fullscreen_toggle(pw, TRUE);
		}

	file_util_start_editor_from_file(key, fd, pw->imd->widget);
}

static void pan_copy_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	FileData *fd;

	fd = pan_menu_click_fd(pw);
	if (fd) file_util_copy(fd, nullptr, nullptr, pw->imd->widget);
}

static void pan_move_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	FileData *fd;

	fd = pan_menu_click_fd(pw);
	if (fd) file_util_move(fd, nullptr, nullptr, pw->imd->widget);
}

static void pan_rename_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	FileData *fd;

	fd = pan_menu_click_fd(pw);
	if (fd) file_util_rename(fd, nullptr, pw->imd->widget);
}

template<gboolean safe_delete>
static void pan_delete_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	FileData *fd = pan_menu_click_fd(pw);
	if (!fd) return;

	file_util_delete(fd, nullptr, pw->imd->widget, safe_delete);
}

template<gboolean quoted>
static void pan_copy_path_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	FileData *fd = pan_menu_click_fd(pw);

	if (fd) file_util_copy_path_to_clipboard(fd, quoted, ClipboardAction::COPY);
}

static void pan_exif_date_toggle_cb(GSimpleAction *action, GVariant *value, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	gboolean active = g_variant_get_boolean(value);
	g_simple_action_set_state(G_SIMPLE_ACTION(action), value);

	pw->exif_date_enable = active;
	pan_layout_update(pw);
}

static void pan_info_toggle_exif_cb(GSimpleAction *action, GVariant *value, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	gboolean active = g_variant_get_boolean(value);
	g_simple_action_set_state(G_SIMPLE_ACTION(action), value);

	pw->info_includes_exif = !active;
	/** @FIXME sync info now */
}

static void pan_info_toggle_image_cb(GSimpleAction *action, GVariant *state, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	const char *value = g_variant_get_string(state, nullptr);

	PanImageSize pan_image_size;

	if (g_str_equal(value, "none"))
		pan_image_size = PAN_IMAGE_SIZE_THUMB_NONE;
	else if (g_str_equal(value, "full-size"))
		pan_image_size = PAN_IMAGE_SIZE_100;
	else if (g_str_equal(value, "1-2"))
		pan_image_size = PAN_IMAGE_SIZE_50;
	else if (g_str_equal(value, "1-3"))
		pan_image_size = PAN_IMAGE_SIZE_33;
	else if (g_str_equal(value, "1-4"))
		pan_image_size = PAN_IMAGE_SIZE_25;
	else if (g_str_equal(value, "1-10"))
		pan_image_size = PAN_IMAGE_SIZE_10;
	else
		pan_image_size = PAN_IMAGE_SIZE_THUMB_NONE;

	pw->info_image_size = pan_image_size;
	/** @FIXME sync info now */

	g_simple_action_set_state((action), state);
}

static void pan_fullscreen_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	pan_fullscreen_toggle(pw, FALSE);
}

static void pan_close_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	pan_window_close(pw);
}

static void pan_play_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	video_player_launch(pw->click_pi->fd, pw->window);
}

static void pan_search_bar_visible_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	pan_search_toggle_visible(pw, TRUE);
}

static void pan_search_start_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	pan_search_activate(pw);
}

static void pan_escape_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	if (pw->fs)
		{
		pan_fullscreen_toggle(pw, TRUE);
		}
	else
		{
		pan_search_toggle_visible(pw, FALSE);
		}
}

static void pan_zoom_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);
	const char *value = g_variant_get_string(parameter, nullptr);

	PixbufRenderer *pr = PIXBUF_RENDERER(pw->imd->pr);

	gdouble mode = 0.0;
	gboolean set_mode = TRUE;

	if (g_str_equal(value, "in"))
		{
		pixbuf_renderer_zoom_adjust(pr, ZOOM_INCREMENT);
		set_mode = FALSE;
		}
	else if (g_str_equal(value, "out"))
		{
		pixbuf_renderer_zoom_adjust(pr, -ZOOM_INCREMENT);
		set_mode = FALSE;
		}
	else if (g_str_equal(value, "1-1"))
		mode = 1.0;
	else if (g_str_equal(value, "1-2"))
		mode = -2.0;
	else if (g_str_equal(value, "1-3"))
		mode = -3.0;
	else if (g_str_equal(value, "1-4"))
		mode = -4.0;
	else if (g_str_equal(value, "4-1"))
		mode = 4.0;
	else if (g_str_equal(value, "3-1"))
		mode = 3.0;
	else if (g_str_equal(value, "2-1"))
		mode = 2.0;
	else
		mode = 1.0;

	if (set_mode)
		{
		pixbuf_renderer_zoom_set(pr, mode);
		}
}


static GList *pan_view_get_fd_list(PanWindow *pw)
{
	GList *list = nullptr;
	FileData *fd = pan_menu_click_fd(pw);

	if (fd) list = g_list_prepend(filelist_copy(fd->sidecar_files), file_data_ref(fd));

	return list;
}

static void pan_window_help_action_cb(GSimpleAction *, GVariant *, gpointer)
{
help_window_show("GuideOtherWindowsPanView.html"); // NOTRANSLATE: Documentation filename.
}

/**
 * @brief Add file selection list to a collection
 * @param[in] parameter Collection path, or an empty string for a new collection
 * @param[in] data Pan View window
 *
 *
 */
static void pan_pop_menu_collections_cb(GSimpleAction *, GVariant *parameter, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);

	const gchar *path = g_variant_get_string(parameter, nullptr);

	g_autoptr(FileDataList) selection_list = g_list_append(nullptr, pan_menu_click_fd(pw));
	collection_by_path_add_filelist(path, selection_list);
}

/* static const ActionDef pan_actions[]
 */
#include "pan-view-actions.inc"

static void pan_window_new_real(FileData *dir_fd)
{
	GtkWidget *box;
	GtkWidget *frame;
	GtkWidget *hbox;
	GtkWidget *hbox_imd_widget;
	GtkWidget *vbox;
	GtkWidget *vbox_imd_widget;

	auto *pw = new PanWindow();

	pw->dir_fd = file_data_ref(dir_fd);
	pw->layout = PAN_LAYOUT_TIMELINE;
	pw->size = PAN_IMAGE_SIZE_THUMB_NORMAL;
	pw->thumb_size = PAN_THUMB_SIZE_NORMAL;
	pw->thumb_gap = PAN_THUMB_GAP_NORMAL;

	pw->exif_date_enable = pref_list_int_get(PAN_PREF_GROUP, PAN_PREF_EXIF_PAN_DATE, FALSE);
	pw->info_image_size = pref_list_int_get(PAN_PREF_GROUP, PAN_PREF_INFO_IMAGE, PAN_IMAGE_SIZE_THUMB_NONE);
	pw->info_includes_exif = pref_list_int_get(PAN_PREF_GROUP, PAN_PREF_INFO_EXIF, TRUE);

	pw->ignore_symlinks = TRUE;

	pw->idle_id = 0;

	pw->window = window_new("panview", nullptr, _("Pan View"));
	memory_guard_register(pw->window, "Pan View indexing", [pw]() // NOTRANSLATE: Operation diagnostic name.
		{
		if (pw->build_phase != PanBuildPhase::Complete && pw->build_phase != PanBuildPhase::Cancelled)
			{
			pan_layout_cancel(pw);
			return;
			}
		// Preserve a completed layout; only stop pending image/thumbnail work.
		for (auto *item : pw->queue) item->queued = FALSE;
		pw->queue.clear();
		if (pw->queue_pi) pw->queue_pi->queued = FALSE;
		pw->queue_pi = nullptr;
		g_clear_object(&pw->il);
		thumb_loader_free(pw->tl);
		pw->tl = nullptr;
		});
	DEBUG_NAME(pw->window);
	g_object_set_data(G_OBJECT(pw->window), PAN_WINDOW_DATA_KEY, pw);

	gtk_widget_set_size_request(pw->window, DEFAULT_MINIMAL_WINDOW_SIZE, DEFAULT_MINIMAL_WINDOW_SIZE);

	gtk_window_set_resizable(GTK_WINDOW(pw->window), TRUE);
	gtk_widget_set_margin_top(pw->window, 0);
	gtk_widget_set_margin_bottom(pw->window, 0);
	gtk_widget_set_margin_start(pw->window, 0);
	gtk_widget_set_margin_end(pw->window, 0);

	vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	DEBUG_NAME(vbox);
	gtk_window_set_child(GTK_WINDOW(pw->window), vbox);

	box = pref_box_new(vbox, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);

	pref_spacer(box, 0);
	pref_label_new(box, _("Location:"));
	pw->path_entry = tab_completion_new_with_history(box, dir_fd->path, "pan_view_path", -1);
	tab_completion_set_enter_func(pw->path_entry,
	                              [pw](const gchar *text){ pan_window_entry_activate_cb(pw, text); });

	static const char *layout_strings[] =
		{
		_("Timeline"),
		_("Calendar"),
		_("Folders"),
		_("Folders (flower)"),
		_("Grid"),
		nullptr
		};
	GtkWidget *layout_drop_down = gtk_drop_down_new_from_strings(layout_strings);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(layout_drop_down), pw->layout);
	g_signal_connect(G_OBJECT(layout_drop_down), "notify::selected",
	                 G_CALLBACK(pan_window_layout_change_cb), pw);
	gtk_box_append(GTK_BOX(box), layout_drop_down);

	static const char *size_strings[] =
		{
		_("Dots"),
		_("No Images"),
		_("Small Thumbnails"),
		_("Normal Thumbnails"),
		_("Large Thumbnails"),
		_("1:10 (10%)"),
		_("1:4 (25%)"),
		_("1:3 (33%)"),
		_("1:2 (50%)"),
		_("1:1 (100%)"),
		nullptr
		};
	GtkWidget *size_drop_down = gtk_drop_down_new_from_strings(size_strings);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(size_drop_down), pw->size);
	g_signal_connect(G_OBJECT(size_drop_down), "notify::selected",
	                 G_CALLBACK(pan_window_layout_size_cb), pw);
	gtk_box_append(GTK_BOX(box), size_drop_down);

	pw->imd = image_new(TRUE);
	pw->imd_normal = pw->imd;

	g_signal_connect(G_OBJECT(pw->imd->pr), "zoom", G_CALLBACK(pan_window_image_zoom_cb), pw);
	g_signal_connect(G_OBJECT(pw->imd->pr), "scroll_notify", G_CALLBACK(pan_window_image_scroll_notify_cb), pw);

	vbox_imd_widget = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	hbox_imd_widget = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

	gtk_widget_set_hexpand(pw->imd->widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox_imd_widget))) == GTK_ORIENTATION_HORIZONTAL ? true : FALSE);
	gtk_widget_set_vexpand(pw->imd->widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox_imd_widget))) == GTK_ORIENTATION_VERTICAL ? true : FALSE);
	gtk_box_append(GTK_BOX(vbox_imd_widget), pw->imd->widget);

	pw->scrollbar_h = gtk_scrollbar_new(GTK_ORIENTATION_HORIZONTAL, nullptr);
	GtkAdjustment *adjustment_h = gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(pw->scrollbar_h));
	g_signal_connect(adjustment_h, "value-changed", G_CALLBACK(pan_window_scrollbar_h_value_cb), pw);
	gtk_box_append(GTK_BOX(vbox_imd_widget), pw->scrollbar_h);

	gtk_widget_set_hexpand(vbox_imd_widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox_imd_widget))) == GTK_ORIENTATION_HORIZONTAL ? true : FALSE);
	gtk_widget_set_vexpand(vbox_imd_widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox_imd_widget))) == GTK_ORIENTATION_VERTICAL ? true : FALSE);
	gtk_box_append(GTK_BOX(hbox_imd_widget), vbox_imd_widget);

	pw->scrollbar_v = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, nullptr);
	GtkAdjustment *adjustment_v = gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(pw->scrollbar_v));
	g_signal_connect(adjustment_v, "value-changed", G_CALLBACK(pan_window_scrollbar_v_value_cb), pw);
	gtk_box_append(GTK_BOX(hbox_imd_widget), pw->scrollbar_v);

	gtk_widget_set_hexpand(hbox_imd_widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_HORIZONTAL ? true : FALSE);
	gtk_widget_set_vexpand(hbox_imd_widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_VERTICAL ? true : FALSE);
	gtk_box_append(GTK_BOX(vbox), hbox_imd_widget);


	pan_window_dnd_init(pw);

	pan_image_set_buttons(pw, pw->imd);

	/* find bar */

	pw->search_ui = pan_search_ui_new(pw);
	if (gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_HORIZONTAL)
		{
		gtk_widget_set_margin_end(pw->search_ui->search_box, 2);
		}
	else
		{
		gtk_widget_set_margin_bottom(pw->search_ui->search_box, 2);
		}
	gtk_box_append(GTK_BOX(vbox), pw->search_ui->search_box);

	/* filter bar */
	pw->filter_ui = pan_filter_ui_new(pw);
	if (gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_HORIZONTAL)
		{
		gtk_widget_set_margin_end(pw->filter_ui->filter_box, 2);
		}
	else
		{
		gtk_widget_set_margin_bottom(pw->filter_ui->filter_box, 2);
		}
	gtk_box_append(GTK_BOX(vbox), pw->filter_ui->filter_box);

	/* status bar */

	box = pref_box_new(vbox, FALSE, GTK_ORIENTATION_HORIZONTAL, 0);

	frame = gtk_frame_new(nullptr);
	DEBUG_NAME(frame);
	gtk_widget_add_css_class(frame, "frame");
	gtk_widget_set_size_request(frame, ZOOM_LABEL_WIDTH, -1);
	gtk_widget_set_hexpand(frame, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(frame, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(box), frame);

	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	gtk_frame_set_child(GTK_FRAME(frame), hbox);

	pref_spacer(hbox, 0);
	pw->label_message = pref_label_new(hbox, "");
	pw->cancel_button = gtk_button_new_with_label(_("Cancel"));
	g_signal_connect(pw->cancel_button, "clicked", G_CALLBACK(+[](GtkButton *, gpointer data)
		{ pan_layout_cancel(static_cast<PanWindow *>(data)); }), pw);
	gtk_box_append(GTK_BOX(hbox), pw->cancel_button);

	GtkWidget *end_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_hexpand(end_box, TRUE);
	gtk_widget_set_halign(end_box, GTK_ALIGN_END);
	gtk_box_append(GTK_BOX(box), end_box);

	frame = gtk_frame_new(nullptr);
	DEBUG_NAME(frame);
	gtk_widget_add_css_class(frame, "frame");
	gtk_widget_set_size_request(frame, ZOOM_LABEL_WIDTH, -1);

	pw->label_zoom = gtk_label_new("");
	gtk_frame_set_child(GTK_FRAME(frame), pw->label_zoom);

	// Add the "Filter" button to the status bar area.
	gtk_box_append(GTK_BOX(end_box), pw->filter_ui->filter_button);

	// Add the "Find" button to the status bar area.
	gtk_box_append(GTK_BOX(end_box), pw->search_ui->search_button);

	gtk_box_append(GTK_BOX(end_box), frame);

	g_signal_connect(G_OBJECT(pw->window), "close-request", G_CALLBACK(pan_window_delete_cb), pw);
	GtkEventController *controller = gtk_event_controller_key_new();
	gtk_event_controller_set_name(controller, "pan-panning-shortcuts");
	gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
	g_signal_connect(controller, "key-pressed", G_CALLBACK(pan_window_key_press_cb), pw);
	gtk_widget_add_controller(pw->window, controller);

	gtk_window_set_default_size(GTK_WINDOW(pw->window), PAN_WINDOW_DEFAULT_WIDTH, PAN_WINDOW_DEFAULT_HEIGHT);

	pan_layout_update(pw);

	GApplication *app = g_application_get_default();
	register_actions_from_table(GTK_APPLICATION(app), pw->window, pan_actions, get_keyfile_merged(), pw);
	auto *date_action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-sort-by-exif-date");
	g_simple_action_set_state(G_SIMPLE_ACTION(date_action), g_variant_new_boolean(pw->exif_date_enable));

	image_grab_focus(pw->imd);
	gtk_window_present(GTK_WINDOW(pw->window));
}

static void pan_popup_menu(PanWindow *pw, GtkWidget *parent, gdouble x, gdouble y)
{
	gboolean active;
	gboolean video;
	GAction *action;
	GList *editmenu_fd_list;

	g_autoptr(GtkBuilder) builder = gtk_builder_new_from_resource(GQ_RESOURCE_PATH_UI "/menu-pan-view.ui");
	GMenu *menu_model = G_MENU(gtk_builder_get_object(builder, "menu-pan-view"));

	active = (pw->click_pi != nullptr);

	editmenu_fd_list = pan_view_get_fd_list(pw);

	GMenu *plugins_menu = G_MENU(gtk_builder_get_object(builder, "plugins-submenu"));
	plugins_menu_populate(plugins_menu, "win.pan-win-plugin-run", editmenu_fd_list);
	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-plugin-run");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), active);

	GMenu *collections_menu = G_MENU(gtk_builder_get_object(builder, "collections-submenu"));
	submenu_add_collections_new(collections_menu, "win.pan-win-collections");
	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-collections");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), active);

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-play");
	video = (active && pw->click_pi->fd && pw->click_pi->fd->format_class == FORMAT_CLASS_VIDEO);
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (video));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-view-in-new-window");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-go-to-original");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-copy");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-move");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-rename");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-copy-path");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-copy-path-unquoted");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-delete");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-delete-permanent");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-show-exif-information");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	action = g_action_map_lookup_action(G_ACTION_MAP(pw->window), "pan-win-show-image");
	g_simple_action_set_enabled(G_SIMPLE_ACTION(action), (active));

	GtkWidget *menu = parent ? popup_menu_at(menu_model, parent, x, y) : popup_menu(menu_model, pw->window);
 	g_signal_connect_swapped(G_OBJECT(menu), "destroy", G_CALLBACK(file_data_list_free), editmenu_fd_list);
}

static void pan_popup_menu_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto pw = static_cast<PanWindow *>(data);

	pan_popup_menu(pw);
}
/*
 *-----------------------------------------------------------------------------
 * drag and drop
 *-----------------------------------------------------------------------------
 */

static GdkContentProvider *pan_window_dnd_prepare(GtkDragSource *source, gdouble, gdouble, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);
	FileData *fd = pan_menu_click_fd(pw);
	if (!fd) return nullptr;

	GdkPixbuf *icon = pw->click_pi->pixbuf ? pw->click_pi->pixbuf : fd->thumb_pixbuf;
	dnd_set_drag_icon(source, icon, 1, fd);
	GList *list = g_list_append(nullptr, fd);
	GdkContentProvider *provider = dnd_file_list_content_provider(list);
	g_list_free(list);

	return provider;
}

struct PanWindowDndDropData
{
	GtkWidget *window;
};

static void pan_window_dnd_file_received(GdkDrop *drop, GList *list, gpointer data)
{
	auto *drop_data = static_cast<PanWindowDndDropData *>(data);
	auto *pw = static_cast<PanWindow *>(g_object_get_data(G_OBJECT(drop_data->window), PAN_WINDOW_DATA_KEY));
	if (!pw)
		{
		gdk_drop_finish(drop, GDK_ACTION_NONE);
		g_object_unref(drop_data->window);
		g_free(drop_data);
		return;
		}

	auto action = GDK_ACTION_NONE;

	if (list && isdir((static_cast<FileData *>(list->data))->path))
		{
		auto *fd = static_cast<FileData *>(list->data);

		pan_layout_set_fd(pw, fd);
		action = GDK_ACTION_COPY;
		}

	gdk_drop_finish(drop, action);
	g_object_unref(drop_data->window);
	g_free(drop_data);
}

static gboolean pan_window_dnd_drop(GtkDropTargetAsync *, GdkDrop *drop, gdouble, gdouble, gpointer data)
{
	auto *pw = static_cast<PanWindow *>(data);
	auto *drop_data = g_new(PanWindowDndDropData, 1);
	drop_data->window = GTK_WIDGET(g_object_ref(pw->window));

	dnd_read_file_list_async(drop, pan_window_dnd_file_received, drop_data);

	return TRUE;
}

static void pan_window_dnd_init(PanWindow *pw)
{
	GtkWidget *widget = pw->imd->pr;

	GtkDragSource *drag_source = gtk_drag_source_new();
	gtk_drag_source_set_actions(drag_source, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK));
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag_source), 2);
	g_signal_connect(drag_source, "prepare", G_CALLBACK(pan_window_dnd_prepare), pw);
	gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(drag_source));

	GdkContentFormats *formats = dnd_file_drop_formats();
	GtkDropTargetAsync *drop_target = gtk_drop_target_async_new(formats, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK));
	g_signal_connect(drop_target, "drop", G_CALLBACK(pan_window_dnd_drop), pw);
	gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(drop_target));
}

bool pan_read_directory(PanWindow *pw, FileData *directory, GList **files, GList **dirs)
{
	if (pw->index) return pw->index->directory(directory->path, files, dirs);
	return filelist_read(directory, files, dirs);
}

FileDataList *pan_list_tree(PanWindow *pw, SortType method)
{
	return pw->index ? pw->index->files(method) : nullptr;
}

FileDataList *pan_list_tree_filtered(PanWindow *pw, SortType method)
{
	FileDataList *list = pan_list_tree(pw, method);

	return pan_filter_fd_list(list, pw->filter_ui);
}

const ActionDef *get_pan_view_actions()
{
	return pan_actions;
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
