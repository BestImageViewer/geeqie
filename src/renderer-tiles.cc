/*
 * Copyright (C) 2006 John Ellis
 * Copyright (C) 2008 - 2021 The Geeqie Team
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

#include "renderer-tiles.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <utility>

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <glib-object.h>
#include <glib.h>
#include <gtk/gtk.h>

#include "options.h"
#include "pixbuf-renderer.h"

/* comment this out if not using this from within Geeqie
 * defining GQ_BUILD does these things:
 *   - Sets the shift-click scroller pixbuf to a nice icon instead of a black box
 */
#define GQ_BUILD 1

#ifdef GQ_BUILD
#include "exif.h"
#include "pixbuf-util.h"
#else
enum ExifOrientationType {
	EXIF_ORIENTATION_UNKNOWN	= 0,
	EXIF_ORIENTATION_TOP_LEFT	= 1,
	EXIF_ORIENTATION_TOP_RIGHT	= 2,
	EXIF_ORIENTATION_BOTTOM_RIGHT	= 3,
	EXIF_ORIENTATION_BOTTOM_LEFT	= 4,
	EXIF_ORIENTATION_LEFT_TOP	= 5,
	EXIF_ORIENTATION_RIGHT_TOP	= 6,
	EXIF_ORIENTATION_RIGHT_BOTTOM	= 7,
	EXIF_ORIENTATION_LEFT_BOTTOM	= 8
};
#endif


GdkTexture *renderer_tiles_surface_to_texture(cairo_surface_t *surface)
{
	if (!surface || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) return nullptr;

	cairo_surface_flush(surface);
	const int width = cairo_image_surface_get_width(surface);
	const int height = cairo_image_surface_get_height(surface);
	const int stride = cairo_image_surface_get_stride(surface);
	// GTK retains textures after snapshotting; mutable tile pixels cannot be shared.
	GBytes *bytes = g_bytes_new(cairo_image_surface_get_data(surface), static_cast<size_t>(stride) * height);
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
	constexpr GdkMemoryFormat format = GDK_MEMORY_B8G8R8X8;
#else
	constexpr GdkMemoryFormat format = GDK_MEMORY_X8R8G8B8;
#endif
	auto *texture = gdk_memory_texture_new(width, height, format, bytes, stride);
	g_bytes_unref(bytes);
	return texture;
}


namespace
{

struct QueueData;

enum class TileRender {
	NONE = 0, /**< do nothing */
	AREA,     /**< render an area of the tile */
	ALL       /**< render the whole tile */
};

struct ImageTile
{
	cairo_surface_t *surface;	/* off screen buffer */
	GdkTexture *texture;
	gboolean surface_valid;
	GdkPixbuf *pixbuf;	/* pixbuf area for zooming */
	gint x;			/* x offset into image */
	gint y;			/* y offset into image */
	gint w;			/* width that is visible (may be less if at edge of image) */
	gint h;			/* height '' */

	gboolean blank;

	TileRender render_todo; /**< what to do
	                           NONE  do nothing
	                           AREA  render area of tile, usually only used when loading an image
	                                 note: will jump to an ALL if render_done is not ALL.
	                           ALL   render entire tile, if never done before w/ ALL, for expose events *only* */
	TileRender render_done; /* highest that has been done before on tile */

	QueueData *qd;
	QueueData *qd2;

	guint size;		/* est. memory used by pixmap and pixbuf */
};

struct QueueData
{
	ImageTile *it;
	gint x;
	gint y;
	gint w;
	gint h;
	gboolean new_data;
};

struct OverlayData
{
	gint id;

	GdkPixbuf *pixbuf;

	gint x;
	gint y;

	OverlayRendererFlags flags;
};

struct RendererTiles
{
	RendererFuncs f;
	PixbufRenderer *pr;

	gint tile_width;
	gint tile_height;
	GList *tiles;		/* list of buffer tiles */
	gint tile_cache_size;	/* allocated size of pixmaps/pixbufs */
	GQueue draw_queue;	/* queue of areas to redraw */
	GQueue draw_queue_2pass;/* queue when 2 pass is enabled */

	GskRenderNode *image_node; /* Last complete composition, retained while replacement tiles render. */
	GdkPixbuf *image_pixbuf; /* Owned reference to the most recently assigned source. */
	GdkTexture *composite_texture; /* Visible tiles joined before fractional display scaling. */
	GdkTexture *source_texture; /* Immutable source pixels reused across magnification changes. */
	GdkTexture *background_texture; /* Small, oriented slideshow preview. */
	gboolean preserve_image;
	bool preserve_preview_geometry; /**< keep the old composition when changing images */
	bool awaiting_image; /**< lazy image replacement has not completed its first tile batch */
	gint preview_width;
	gint preview_height;
	gint preview_x;
	gint preview_y;

	GList *overlay_list;
	cairo_surface_t *overlay_buffer;

	guint draw_idle_id; /* event source id */
	gboolean draw_pending;
	gint64 draw_pending_since;

	GdkPixbuf *spare_tile;

	gint stereo_mode;
	gint stereo_off_x;
	gint stereo_off_y;

	gint x_scroll;  /* allow local adjustment and mirroring */
	gint y_scroll;
};

constexpr size_t COLOR_BYTES = 3; /* rgb */


int rt_tile_scale(const RendererTiles *rt)
{
	if (rt->pr->source_tiles_enabled) return 1;
	GtkNative *native = gtk_widget_get_native(GTK_WIDGET(rt->pr));
	GdkSurface *surface = native ? gtk_native_get_surface(native) : nullptr;
	return surface ? static_cast<int>(std::ceil(gdk_surface_get_scale(surface))) : gtk_widget_get_scale_factor(GTK_WIDGET(rt->pr));
}

GdkInterpType rt_zoom_quality(const PixbufRenderer *pr)
{
	return pr->nearest_above_200 && pixbuf_renderer_zoom_get_scale(pr) > 2.0 ? GDK_INTERP_NEAREST : pr->zoom_quality;
}

gboolean rt_texture_scaling_available(const RendererTiles *rt)
{
	const PixbufRenderer *pr = rt->pr;
	if (!pr->pixbuf || pr->loading || pr->source_tiles_enabled || pr->func_post_process ||
	    pr->orientation != EXIF_ORIENTATION_TOP_LEFT || rt->stereo_mode != PR_STEREO_NONE ||
	    (pr->stereo_data == STEREO_PIXBUF_SBS || pr->stereo_data == STEREO_PIXBUF_CROSS) ||
	    gdk_pixbuf_get_has_alpha(pr->pixbuf) ||
	    (rt_zoom_quality(pr) != GDK_INTERP_NEAREST && rt_zoom_quality(pr) != GDK_INTERP_BILINEAR)) return FALSE;

	GtkNative *native = gtk_widget_get_native(GTK_WIDGET(pr));
	GskRenderer *renderer = native ? gtk_native_get_renderer(native) : nullptr;
	if (!renderer || GSK_IS_CAIRO_RENDERER(renderer)) return FALSE;

	// Source-texture magnification can render blank on high-DPI GL surfaces.
	// Keep those displays on the tile path, which also handles device scaling.
	auto *surface = gtk_native_get_surface(native);
	if (surface && gdk_surface_get_scale(surface) != 1.0) return FALSE;

	const gint width = gdk_pixbuf_get_width(pr->pixbuf);
	const gint height = gdk_pixbuf_get_height(pr->pixbuf);
	// GdkPixbuf and texture sampling round fractional nearest-neighbor positions
	// differently. Keep that case on the existing pixel-exact path.
	if (rt_zoom_quality(pr) == GDK_INTERP_NEAREST && (pr->width % width != 0 || pr->height % height != 0)) return FALSE;

	// Keep downsampling on the CPU to preserve its antialiasing, and bound uploads
	// by the configured tile cache budget and a conservative texture dimension.
	return pr->width >= width && pr->height >= height && width <= 8192 && height <= 8192 &&
	       gdk_pixbuf_get_byte_length(pr->pixbuf) <= static_cast<guint64>(pr->tile_cache_max) * 1048576;
}

GdkTexture *rt_source_texture(RendererTiles *rt)
{
	if (!rt->source_texture)
		{
		GdkPixbuf *pixbuf = rt->pr->pixbuf;
		g_autoptr(GBytes) bytes = g_bytes_new(gdk_pixbuf_get_pixels(pixbuf), gdk_pixbuf_get_byte_length(pixbuf));
		rt->source_texture = gdk_memory_texture_new(gdk_pixbuf_get_width(pixbuf), gdk_pixbuf_get_height(pixbuf),
		                                            GDK_MEMORY_R8G8B8, bytes, gdk_pixbuf_get_rowstride(pixbuf));
		}
	return rt->source_texture;
}

inline gint get_right_pixbuf_offset(RendererTiles *rt)
{
	return (!!(rt->stereo_mode & PR_STEREO_RIGHT) != !!(rt->stereo_mode & PR_STEREO_SWAP)) ?
	       rt->pr->stereo_pixbuf_offset_right : rt->pr->stereo_pixbuf_offset_left;
}

inline gint get_left_pixbuf_offset(RendererTiles *rt)
{
	return (!!(rt->stereo_mode & PR_STEREO_RIGHT) == !!(rt->stereo_mode & PR_STEREO_SWAP)) ?
	       rt->pr->stereo_pixbuf_offset_right : rt->pr->stereo_pixbuf_offset_left;
}


gboolean rt_tile_is_visible(RendererTiles *rt, ImageTile *it);
void rt_queue(RendererTiles *rt, gint x, gint y, gint w, gint h,
              bool clamp, TileRender render, gboolean new_data, bool only_existing);

gboolean rt_queue_draw_idle_cb(gpointer data);
void rt_redraw(RendererTiles *rt, GdkRectangle rect, bool clamp, gboolean new_data);
void rt_snapshot_scaled(void *data, GtkSnapshot *snapshot, double display_scale, bool fast_preview = false);


void rt_present_pending(RendererTiles *rt)
{
	if (!rt->draw_pending) return;

	rt->draw_pending = FALSE;
	gtk_widget_queue_draw(GTK_WIDGET(rt->pr));
}


void rt_sync_scroll(RendererTiles *rt)
{
	PixbufRenderer *pr = rt->pr;
	const gint old_x_scroll = rt->x_scroll;
	const gint old_y_scroll = rt->y_scroll;

	rt->x_scroll = (rt->stereo_mode & PR_STEREO_MIRROR) ?
	               pr->width - pr->vis_width - pr->x_scroll
	               : pr->x_scroll;

	rt->y_scroll = (rt->stereo_mode & PR_STEREO_FLIP) ?
	               pr->height - pr->vis_height - pr->y_scroll
	               : pr->y_scroll;
	if (old_x_scroll != rt->x_scroll || old_y_scroll != rt->y_scroll)
		{
		g_clear_object(&rt->composite_texture);
		}
}

/*
 *-------------------------------------------------------------------
 * borders
 *-------------------------------------------------------------------
 */

void rt_border_draw(RendererTiles *rt, GdkRectangle)
{
	g_clear_object(&rt->composite_texture);
	gtk_widget_queue_draw(GTK_WIDGET(rt->pr));
}

void rt_border_clear(RendererTiles *rt)
{
	PixbufRenderer *pr = rt->pr;
	rt_border_draw(rt, {0, 0, pr->viewport_width, pr->viewport_height});
}


/*
 *-------------------------------------------------------------------
 * display tiles
 *-------------------------------------------------------------------
 */

ImageTile *rt_tile_new(gint x, gint y, gint width, gint height)
{
	auto it = g_new0(ImageTile, 1);

	it->x = x;
	it->y = y;
	it->w = width;
	it->h = height;

	it->render_done = TileRender::NONE;

	return it;
}

void rt_tile_free(ImageTile *it)
{
	if (!it) return;

	if (it->pixbuf) g_object_unref(it->pixbuf);
	if (it->surface) cairo_surface_destroy(it->surface);
	g_clear_object(&it->texture);

	g_free(it);
}

void rt_tile_free_all(RendererTiles *rt)
{
	g_clear_object(&rt->composite_texture);
	g_list_free_full(rt->tiles, reinterpret_cast<GDestroyNotify>(rt_tile_free));
	rt->tiles = nullptr;
	rt->tile_cache_size = 0;
}

ImageTile *rt_tile_add(RendererTiles *rt, gint x, gint y)
{
	PixbufRenderer *pr = rt->pr;
	ImageTile *it;

	it = rt_tile_new(x, y, rt->tile_width, rt->tile_height);

	if (it->x + it->w > pr->width) it->w = pr->width - it->x;
	if (it->y + it->h > pr->height) it->h = pr->height - it->y;

	rt->tiles = g_list_prepend(rt->tiles, it);
	rt->tile_cache_size += it->size;

	return it;
}

void rt_tile_remove(RendererTiles *rt, ImageTile *it)
{
	if (it->qd)
		{
		QueueData *qd = it->qd;

		it->qd = nullptr;
		g_queue_remove(&rt->draw_queue, qd);
		g_free(qd);
		}

	if (it->qd2)
		{
		QueueData *qd = it->qd2;

		it->qd2 = nullptr;
		g_queue_remove(&rt->draw_queue_2pass, qd);
		g_free(qd);
		}

	rt->tiles = g_list_remove(rt->tiles, it);
	rt->tile_cache_size -= it->size;

	rt_tile_free(it);
}

gint surface_calc_size(gint width, gint height)
{
	return cairo_format_stride_for_width(CAIRO_FORMAT_RGB24, width) * height;
}

void rt_tile_free_space(RendererTiles *rt, guint space, ImageTile *it)
{
	PixbufRenderer *pr = rt->pr;
	GList *work;
	guint tile_max;

	work = g_list_last(rt->tiles);

	if (pr->source_tiles_enabled && pr->scale < 1.0)
		{
		gint tiles;

		tiles = (pr->vis_width / rt->tile_width + 1) * (pr->vis_height / rt->tile_height + 1);
		const gint tile_memory = (2 * surface_calc_size(rt->tile_width, rt->tile_height)) +
		                         (rt->tile_width * rt->tile_height * COLOR_BYTES);
		tile_max = std::max<gint>(tiles * tile_memory,
		                          pr->tile_cache_max * 1048576.0 * pr->scale);
		}
	else
		{
		tile_max = pr->tile_cache_max * 1048576;
		}

	while (work && rt->tile_cache_size + space > tile_max)
		{
		ImageTile *needle;

		needle = static_cast<ImageTile *>(work->data);
		work = work->prev;
		// Visible tiles are the displayed image; retain them even above the cache limit.
		if (needle != it && !rt_tile_is_visible(rt, needle)) rt_tile_remove(rt, needle);
		}
}

void rt_tile_invalidate_all(RendererTiles *rt)
{
	g_clear_object(&rt->composite_texture);
	PixbufRenderer *pr = rt->pr;
	GList *work;

	work = rt->tiles;
	while (work)
		{
		ImageTile *it;

		it = static_cast<ImageTile *>(work->data);
		work = work->next;

		g_clear_object(&it->texture);
		it->surface_valid = FALSE;
		it->render_done = TileRender::NONE;
		it->render_todo = TileRender::ALL;
		it->blank = FALSE;

		it->w = std::min(rt->tile_width, pr->width - it->x);
		it->h = std::min(rt->tile_height, pr->height - it->y);
		}
}

ImageTile *rt_tile_get(RendererTiles *rt, gint x, gint y, gboolean only_existing)
{
	GList *work;

	work = rt->tiles;
	while (work)
		{
		ImageTile *it;

		it = static_cast<ImageTile *>(work->data);
		if (it->x == x && it->y == y)
			{
			rt->tiles = g_list_delete_link(rt->tiles, work);
			rt->tiles = g_list_prepend(rt->tiles, it);
			return it;
			}

		work = work->next;
		}

	if (only_existing) return nullptr;

	return rt_tile_add(rt, x, y);
}


void rt_tile_prepare(RendererTiles *rt, ImageTile *it)
{
	if (it->surface && cairo_image_surface_get_width(it->surface) != rt->tile_width * rt_tile_scale(rt))
		{
		g_clear_pointer(&it->surface, cairo_surface_destroy);
		g_clear_object(&it->pixbuf);
		g_clear_object(&it->texture);
		rt->tile_cache_size -= it->size;
		it->size = 0;
		}
	if (!it->surface)
		{
		// Reserve space for both the Cairo pixels and their immutable texture copy.
		const guint size = 2 * surface_calc_size((rt->tile_width * rt_tile_scale(rt)), (rt->tile_height * rt_tile_scale(rt)));

		rt_tile_free_space(rt, size, it);

		it->surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (rt->tile_width * rt_tile_scale(rt)), (rt->tile_height * rt_tile_scale(rt)));

		it->size += size;
		rt->tile_cache_size += size;
		}

	if (!it->pixbuf)
		{
		GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, (rt->tile_width * rt_tile_scale(rt)), (rt->tile_height * rt_tile_scale(rt)));

		const guint size = gdk_pixbuf_get_rowstride(pixbuf) * (rt->tile_height * rt_tile_scale(rt));

		rt_tile_free_space(rt, size, it);

		it->pixbuf = pixbuf;
		it->size += size;
		rt->tile_cache_size += size;
		}
}

/*
 *-------------------------------------------------------------------
 * overlays
 *-------------------------------------------------------------------
 */

GdkRectangle rt_overlay_get_position(const RendererTiles *rt, const OverlayData *od)
{
	GdkRectangle od_rect;

	od_rect.x = od->x;
	od_rect.y = od->y;
	od_rect.width = gdk_pixbuf_get_width(od->pixbuf);
	od_rect.height = gdk_pixbuf_get_height(od->pixbuf);
	if (od->flags & OVL_DEVICE_SCALE)
		{
		const gint scale = gtk_widget_get_scale_factor(GTK_WIDGET(rt->pr));
		od_rect.width /= scale;
		od_rect.height /= scale;
		}

	if (od->flags & OVL_RELATIVE)
		{
		PixbufRenderer *pr = rt->pr;
		if (od_rect.x < 0) od_rect.x += pr->viewport_width - od_rect.width;
		if (od_rect.y < 0) od_rect.y += pr->viewport_height - od_rect.height;
		}

	return od_rect;
}

void rt_overlay_update_sizes(RendererTiles *)
{
}

OverlayData *rt_overlay_find(RendererTiles *rt, gint id)
{
	GList *work;

	work = rt->overlay_list;
	while (work)
		{
		auto od = static_cast<OverlayData *>(work->data);
		work = work->next;

		if (od->id == id) return od;
		}

	return nullptr;
}


gint renderer_tiles_overlay_add(void *renderer, GdkPixbuf *pixbuf, gint x, gint y,
                                OverlayRendererFlags flags)
{
	auto rt = static_cast<RendererTiles *>(renderer);
	PixbufRenderer *pr = rt->pr;
	gint id;

	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), -1);
	g_return_val_if_fail(pixbuf != nullptr, -1);

	id = 1;
	while (rt_overlay_find(rt, id)) id++;

	auto od = g_new0(OverlayData, 1);
	od->id = id;
	od->pixbuf = g_object_ref(pixbuf);
	od->x = x;
	od->y = y;
	od->flags = flags;

	rt->overlay_list = g_list_append(rt->overlay_list, od);

	gtk_widget_queue_draw(GTK_WIDGET(rt->pr));

	return od->id;
}

void rt_overlay_list_reset_window(RendererTiles *rt)
{
	g_clear_pointer(&rt->overlay_buffer, cairo_surface_destroy);
}

void overlay_data_free(OverlayData *od)
{
	if (!od) return;

	if (od->pixbuf)
		g_object_unref(od->pixbuf);

	g_free(od);
}

void renderer_tiles_overlay_set(void *renderer, gint id, GdkPixbuf *pixbuf, gint, gint)
{
	auto *rt = static_cast<RendererTiles *>(renderer);
	PixbufRenderer *pr = rt->pr;

	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	OverlayData *od = rt_overlay_find(rt, id);
	if (!od) return;

	if (pixbuf)
		{
		g_object_unref(od->pixbuf);
		od->pixbuf = g_object_ref(pixbuf);
		}
	else
		{
		rt->overlay_list = g_list_remove(rt->overlay_list, od);
		overlay_data_free(od);

		if (!rt->overlay_list)
			{
			g_clear_pointer(&rt->overlay_buffer, cairo_surface_destroy);
			}
		}

	gtk_widget_queue_draw(GTK_WIDGET(rt->pr));
}

gboolean renderer_tiles_overlay_get(void *renderer, gint id, GdkPixbuf **pixbuf, gint *x, gint *y)
{
	auto rt = static_cast<RendererTiles *>(renderer);
	PixbufRenderer *pr = rt->pr;
	OverlayData *od;

	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), FALSE);

	od = rt_overlay_find(rt, id);
	if (!od) return FALSE;

	if (pixbuf) *pixbuf = od->pixbuf;
	if (x) *x = od->x;
	if (y) *y = od->y;

	return TRUE;
}

void rt_root_changed_cb(GObject *, GParamSpec *, gpointer data)
{
	auto rt = static_cast<RendererTiles *>(data);
	rt_overlay_list_reset_window(rt);
}

void rt_queue_clear(RendererTiles *rt);

void rt_scale_factor_changed_cb(GObject *, GParamSpec *, gpointer data)
{
	auto *rt = static_cast<RendererTiles *>(data);
	auto *widget = GTK_WIDGET(rt->pr);

	if (rt->spare_tile)
		{
		g_object_unref(rt->spare_tile);
		rt->spare_tile = nullptr;
		}

	rt_queue_clear(rt);
	rt_tile_free_all(rt);

	rt_redraw(rt, {0, 0, gtk_widget_get_width(widget), gtk_widget_get_height(widget)}, false, TRUE);
	gtk_widget_queue_draw(widget);
}

/*
 *-------------------------------------------------------------------
 * drawing
 *-------------------------------------------------------------------
 */

GdkPixbuf *rt_get_spare_tile(RendererTiles *rt)
{
	if (rt->spare_tile && gdk_pixbuf_get_width(rt->spare_tile) != rt->tile_width * rt_tile_scale(rt))
		{
		g_clear_object(&rt->spare_tile);
		}
	if (!rt->spare_tile) rt->spare_tile = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, (rt->tile_width * rt_tile_scale(rt)), (rt->tile_height * rt_tile_scale(rt)));
	return rt->spare_tile;
}

void rt_tile_rotate_90_clockwise(RendererTiles *rt, GdkPixbuf **tile, gint x, gint y, gint w, gint h)
{
	GdkPixbuf *src = *tile;
	GdkPixbuf *dest;
	gint srs;
	gint drs;
	guchar *d_pix;
	guchar *dp;
	guchar *ip;
	guchar *dpi;
	gint i;
	gint j;
	gint tw = (rt->tile_width * rt_tile_scale(rt));

	srs = gdk_pixbuf_get_rowstride(src);
	const guchar *s_pix = gdk_pixbuf_read_pixels(src);
	const guchar *spi = s_pix + (x * COLOR_BYTES);

	dest = rt_get_spare_tile(rt);
	drs = gdk_pixbuf_get_rowstride(dest);
	d_pix = gdk_pixbuf_get_pixels(dest);
	dpi = d_pix + ((tw - 1) * COLOR_BYTES);

	for (i = y; i < y + h; i++)
		{
		const guchar *sp = spi + (i * srs);
		ip = dpi - (i * COLOR_BYTES);
		for (j = x; j < x + w; j++)
			{
			dp = ip + (j * drs);
			memcpy(dp, sp, COLOR_BYTES);
			sp += COLOR_BYTES;
			}
		}

	rt->spare_tile = src;
	*tile = dest;
}

void rt_tile_rotate_90_counter_clockwise(RendererTiles *rt, GdkPixbuf **tile, gint x, gint y, gint w, gint h)
{
	GdkPixbuf *src = *tile;
	GdkPixbuf *dest;
	gint srs;
	gint drs;
	guchar *d_pix;
	guchar *dp;
	guchar *ip;
	guchar *dpi;
	gint i;
	gint j;
	gint th = (rt->tile_height * rt_tile_scale(rt));

	srs = gdk_pixbuf_get_rowstride(src);
	const guchar *s_pix = gdk_pixbuf_read_pixels(src);
	const guchar *spi = s_pix + (x * COLOR_BYTES);

	dest = rt_get_spare_tile(rt);
	drs = gdk_pixbuf_get_rowstride(dest);
	d_pix = gdk_pixbuf_get_pixels(dest);
	dpi = d_pix + ((th - 1) * drs);

	for (i = y; i < y + h; i++)
		{
		const guchar *sp = spi + (i * srs);
		ip = dpi + (i * COLOR_BYTES);
		for (j = x; j < x + w; j++)
			{
			dp = ip - (j * drs);
			memcpy(dp, sp, COLOR_BYTES);
			sp += COLOR_BYTES;
			}
		}

	rt->spare_tile = src;
	*tile = dest;
}

void rt_tile_mirror_only(RendererTiles *rt, GdkPixbuf **tile, gint x, gint y, gint w, gint h)
{
	GdkPixbuf *src = *tile;
	GdkPixbuf *dest;
	gint srs;
	gint drs;
	guchar *d_pix;
	guchar *dp;
	guchar *dpi;
	gint i;
	gint j;

	gint tw = (rt->tile_width * rt_tile_scale(rt));

	srs = gdk_pixbuf_get_rowstride(src);
	const guchar *s_pix = gdk_pixbuf_read_pixels(src);
	const guchar *spi = s_pix + (x * COLOR_BYTES);

	dest = rt_get_spare_tile(rt);
	drs = gdk_pixbuf_get_rowstride(dest);
	d_pix = gdk_pixbuf_get_pixels(dest);
	dpi =  d_pix + ((tw - x - 1) * COLOR_BYTES);

	for (i = y; i < y + h; i++)
		{
		const guchar *sp = spi + (i * srs);
		dp = dpi + (i * drs);
		for (j = 0; j < w; j++)
			{
			memcpy(dp, sp, COLOR_BYTES);
			sp += COLOR_BYTES;
			dp -= COLOR_BYTES;
			}
		}

	rt->spare_tile = src;
	*tile = dest;
}

void rt_tile_mirror_and_flip(RendererTiles *rt, GdkPixbuf **tile, gint x, gint y, gint w, gint h)
{
	GdkPixbuf *src = *tile;
	GdkPixbuf *dest;
	gint srs;
	gint drs;
	guchar *d_pix;
	guchar *dp;
	guchar *dpi;
	gint i;
	gint j;
	gint tw = (rt->tile_width * rt_tile_scale(rt));
	gint th = (rt->tile_height * rt_tile_scale(rt));

	srs = gdk_pixbuf_get_rowstride(src);
	const guchar *s_pix = gdk_pixbuf_read_pixels(src);

	dest = rt_get_spare_tile(rt);
	drs = gdk_pixbuf_get_rowstride(dest);
	d_pix = gdk_pixbuf_get_pixels(dest);
	dpi = d_pix + ((th - 1) * drs) + ((tw - 1) * COLOR_BYTES);

	for (i = y; i < y + h; i++)
		{
		const guchar *sp = s_pix + (i * srs) + (x * COLOR_BYTES);
		dp = dpi - (i * drs) - (x * COLOR_BYTES);
		for (j = 0; j < w; j++)
			{
			memcpy(dp, sp, COLOR_BYTES);
			sp += COLOR_BYTES;
			dp -= COLOR_BYTES;
			}
		}

	rt->spare_tile = src;
	*tile = dest;
}

void rt_tile_flip_only(RendererTiles *rt, GdkPixbuf **tile, gint x, gint y, gint w, gint h)
{
	GdkPixbuf *src = *tile;
	GdkPixbuf *dest;
	gint srs;
	gint drs;
	guchar *d_pix;
	guchar *dp;
	guchar *dpi;
	gint i;
	gint th = (rt->tile_height * rt_tile_scale(rt));

	srs = gdk_pixbuf_get_rowstride(src);
	const guchar *s_pix = gdk_pixbuf_read_pixels(src);
	const guchar *spi = s_pix + (x * COLOR_BYTES);

	dest = rt_get_spare_tile(rt);
	drs = gdk_pixbuf_get_rowstride(dest);
	d_pix = gdk_pixbuf_get_pixels(dest);
	dpi = d_pix + ((th - 1) * drs) + (x * COLOR_BYTES);

	for (i = y; i < y + h; i++)
		{
		const guchar *sp = spi + (i * srs);
		dp = dpi - (i * drs);
		memcpy(dp, sp, w * COLOR_BYTES);
		}

	rt->spare_tile = src;
	*tile = dest;
}

void rt_tile_apply_orientation(RendererTiles *rt, gint orientation, GdkPixbuf **pixbuf, gint x, gint y, gint w, gint h)
{
	switch (orientation)
		{
		case EXIF_ORIENTATION_TOP_LEFT:
			/* normal -- nothing to do */
			break;
		case EXIF_ORIENTATION_TOP_RIGHT:
			/* mirrored */
			{
				rt_tile_mirror_only(rt, pixbuf, x, y, w, h);
			}
			break;
		case EXIF_ORIENTATION_BOTTOM_RIGHT:
			/* upside down */
			{
				rt_tile_mirror_and_flip(rt, pixbuf, x, y, w, h);
			}
			break;
		case EXIF_ORIENTATION_BOTTOM_LEFT:
			/* flipped */
			{
				rt_tile_flip_only(rt, pixbuf, x, y, w, h);
			}
			break;
		case EXIF_ORIENTATION_LEFT_TOP:
			{
				rt_tile_flip_only(rt, pixbuf, x, y, w, h);
				rt_tile_rotate_90_clockwise(rt, pixbuf, x, (rt->tile_height * rt_tile_scale(rt)) - y - h, w, h);
			}
			break;
		case EXIF_ORIENTATION_RIGHT_TOP:
			/* rotated -90 (270) */
			{
				rt_tile_rotate_90_clockwise(rt, pixbuf, x, y, w, h);
			}
			break;
		case EXIF_ORIENTATION_RIGHT_BOTTOM:
			{
				rt_tile_flip_only(rt, pixbuf, x, y, w, h);
				rt_tile_rotate_90_counter_clockwise(rt, pixbuf, x, (rt->tile_height * rt_tile_scale(rt)) - y - h, w, h);
			}
			break;
		case EXIF_ORIENTATION_LEFT_BOTTOM:
			/* rotated 90 */
			{
				rt_tile_rotate_90_counter_clockwise(rt, pixbuf, x, y, w, h);
			}
			break;
		default:
			/* The other values are out of range */
			break;
		}
}

/**
 * @brief Renders the contents of the specified region of the specified ImageTile, using
 *        SourceTiles that the RendererTiles knows how to create/access.
 * @param rt The RendererTiles object.
 * @param it The ImageTile to render.
 * @param x,y,w,h The sub-region of the ImageTile to render.
 * @retval TRUE We rendered something that needs to be drawn.
 * @retval FALSE We didn't render anything that needs to be drawn.
 */
gboolean rt_source_tile_render(RendererTiles *rt, ImageTile *it,
                               gint x, gint y, gint w, gint h,
                               gboolean, gboolean)
{
	PixbufRenderer *pr = rt->pr;
	gboolean draw = FALSE;

	if (pr->image_width == 0 || pr->image_height == 0) return FALSE;

	// This is the scale due to zooming.  So if the user is zoomed in 2x (we're
	// rendering twice as large), these numbers will be 2.  Note that these values
	// can definitely be fractional (becomes important below).
	const gdouble scale_x = static_cast<gdouble>(pr->width) / pr->image_width;
	const gdouble scale_y = static_cast<gdouble>(pr->height) / pr->image_height;

	// And these are the unscaled coordinates where our tile data should originate from.
	const gint sx = static_cast<gdouble>(it->x + x) / scale_x;
	const gint sy = static_cast<gdouble>(it->y + y) / scale_y;
	const gint sw = static_cast<gdouble>(w) / scale_x;
	const gint sh = static_cast<gdouble>(h) / scale_y;

	/* HACK: The pixbuf scalers get kinda buggy(crash) with extremely
	 * small sizes for anything but GDK_INTERP_NEAREST
	 */
	const gboolean force_nearest = pr->width < PR_MIN_SCALE_SIZE || pr->height < PR_MIN_SCALE_SIZE;
	GdkInterpType interp_type = force_nearest ? GDK_INTERP_NEAREST : rt_zoom_quality(pr);

#if 0
	// Draws red over draw region, to check for leaks (regions not filled)
	pixbuf_set_rect_fill(it->pixbuf, x, y, w, h, {255, 0, 0, 255});
#endif

	// Since the RendererTiles ImageTiles and PixbufRenderer SourceTiles are different
	// sizes and may not exactly overlap, we now determine which SourceTiles are needed
	// to cover the ImageTile that we're being asked to render.
	//
	// This will render the relevant SourceTiles if needed, or pull from the cache if
	// they've already been generated.
	GList *list = pr_source_tile_compute_region(pr, sx, sy, sw, sh, TRUE);
	const GdkRectangle it_rect{it->x + x, it->y + y, w, h};
	GdkRectangle st_rect;
	for (GList *work = list; work; work = work->next)
		{
		const auto st = static_cast<SourceTile *>(work->data);

		// The scaled (output) coordinates that are covered by this SourceTile.
		// To avoid aliasing line artifacts due to under-drawing, we expand the
		// render area to the nearest whole pixel.
		st_rect.x = floor(st->x * scale_x);
		st_rect.y = floor(st->y * scale_y);
		st_rect.width = ceil((st->x + pr->source_tile_width) * scale_x) - st_rect.x;
		st_rect.height = ceil((st->y + pr->source_tile_height) * scale_y) - st_rect.y;

		// We find the overlapping region r between the ImageTile (output)
		// region and the region that's covered by this SourceTile (input).
		if (GdkRectangle r; gdk_rectangle_intersect(&st_rect, &it_rect, &r))
			{
			if (st->blank)
				{
				// If this SourceTile has no contents, we just paint a black rect
				// of the appropriate size.
				cairo_t *cr = cairo_create(it->surface);
				cairo_rectangle (cr, r.x - st->x, r.y - st->y, r.width, r.height);
				cairo_set_source_rgb(cr, 0, 0, 0);
				cairo_fill (cr);
				cairo_destroy (cr);
				// TODO(xsdg): We almost certainly need to set draw = TRUE in this branch.
				// This may explain the smearing that we sometimes get when panning the view while drawing.
				}
			else
				{
				const auto offset_x = static_cast<gdouble>(st_rect.x - it->x);
				const auto offset_y = static_cast<gdouble>(st_rect.y - it->y);

				// TODO(xsdg): Just draw instead of usign scale-draw for the case where
				// (pr->zoom == 1.0 || pr->scale == 1.0)

				// The order of operations in this function is scale, offset, clip, copy.
				// So we start with the data from st->pixbuf.  First we scale that data by
				// the scale factors.  Then we offset that intermediate image by the offsets.
				// Next, we clip that offsetted image to the (x,y,w,h) region specified.  And
				// lastly, we copy the resulting region into the _region with the same
				// coordinates_ in it->pixbuf.
				//
				// At this point, recall that we may need to render into ImageTile from multiple
				// SourceTiles.  The region specified by r accounts for this, and thus,
				// those are the coordinates _within the current SourceTile_ that need to be
				// rendered into the ImageTile.
				//
				// The offsets translate the region from wherever it may be in the actual image
				// to the ImageTile pixbuf coordinate system.  Because ImageTile and SourceTile
				// coordinates are not necessarily aligned, an offset will be negative if this
				// SourceTile starts left of or above the ImageTile, positive if it starts in
				// the middle of the ImageTile, or zero if the left or top edges are aligned.
				gdk_pixbuf_scale(st->pixbuf, it->pixbuf,
				                 r.x - it->x, r.y - it->y, r.width, r.height,
				                 offset_x, offset_y,
				                 scale_x, scale_y,
				                 interp_type);
				draw = TRUE;
				}
			}
		}

	g_list_free(list);

	return draw;
}

/**
 * @brief
 * @param ignore_alpha
 * @param src
 * @param dest
 * @param pb_rect
 * @param offset_x
 * @param offset_y
 * @param scale_x
 * @param scale_y
 * @param check_x
 * @param check_y
 * Uses bounds-checked nearest-neighbor scaling for images wider than 32767 pixels.
 * See https://github.com/BestImageViewer/geeqie/issues/772
 */
void rt_tile_get_region_wide(gboolean ignore_alpha,
                             const GdkPixbuf *src, GdkPixbuf *dest,
                             GdkRectangle pb_rect,
                             double offset_x, double offset_y, double scale_x, double scale_y,
                             int check_x, int check_y)
{
	const gint src_width = gdk_pixbuf_get_width(src);
	const gint src_height = gdk_pixbuf_get_height(src);
	const gint src_channels = gdk_pixbuf_get_n_channels(src);
	const gint src_rowstride = gdk_pixbuf_get_rowstride(src);
	const guchar *src_pixels = gdk_pixbuf_read_pixels(src);

	const gint dest_channels = gdk_pixbuf_get_n_channels(dest);
	const gint dest_rowstride = gdk_pixbuf_get_rowstride(dest);
	guchar *dest_pixels = gdk_pixbuf_get_pixels(dest);

	const auto color_component = [](gdouble value) { return static_cast<guchar>(std::clamp(value * 255.0, 0.0, 255.0)); };
	const guchar checker[][COLOR_BYTES] = {
		{color_component(options->image.alpha_color_1.red), color_component(options->image.alpha_color_1.green), color_component(options->image.alpha_color_1.blue)},
		{color_component(options->image.alpha_color_2.red), color_component(options->image.alpha_color_2.green), color_component(options->image.alpha_color_2.blue)}
	};

	for (gint y = pb_rect.y; y < pb_rect.y + pb_rect.height; y++)
		{
		const gint src_y = std::clamp(static_cast<gint>(floor((y - offset_y) / scale_y)), 0, src_height - 1);
		for (gint x = pb_rect.x; x < pb_rect.x + pb_rect.width; x++)
			{
			const gint src_x = std::clamp(static_cast<gint>(floor((x - offset_x) / scale_x)), 0, src_width - 1);
			const guchar *src_pixel = src_pixels + (static_cast<gsize>(src_y) * src_rowstride) + (static_cast<gsize>(src_x) * src_channels);
			guchar *dest_pixel = dest_pixels + (static_cast<gsize>(y) * dest_rowstride) + (static_cast<gsize>(x) * dest_channels);

			if (src_channels == 4 && !ignore_alpha)
				{
				const gint checker_index = (((check_x + x - pb_rect.x) / PR_ALPHA_CHECK_SIZE) +
				                            ((check_y + y - pb_rect.y) / PR_ALPHA_CHECK_SIZE)) & 1;
				const guint alpha = src_pixel[3];
				for (std::size_t channel = 0; channel < COLOR_BYTES; channel++)
					{
					dest_pixel[channel] = (src_pixel[channel] * alpha + checker[checker_index][channel] * (255 - alpha) + 127) / 255;
					}
				}
			else
				{
				memcpy(dest_pixel, src_pixel, COLOR_BYTES);
				}
			}
		}
}

void rt_tile_get_region(gboolean has_alpha, gboolean ignore_alpha,
                        const GdkPixbuf *src, GdkPixbuf *dest,
                        GdkRectangle pb_rect,
                        double offset_x, double offset_y, double scale_x, double scale_y,
                        GdkInterpType interp_type,
                        int check_x, int check_y, gboolean wide_image)
{
	if (wide_image)
		{
		rt_tile_get_region_wide(ignore_alpha, src, dest, pb_rect,
		                        offset_x, offset_y, scale_x, scale_y, check_x, check_y);
		return;
		}

	if (!has_alpha)
		{
		if (scale_x == 1.0 && scale_y == 1.0)
			{
			gdk_pixbuf_copy_area(src,
			                     -offset_x + pb_rect.x, -offset_y + pb_rect.y,
			                     pb_rect.width, pb_rect.height,
			                     dest,
			                     pb_rect.x, pb_rect.y);
			}
		else
			{
			gdk_pixbuf_scale(src, dest,
			                 pb_rect.x, pb_rect.y, pb_rect.width, pb_rect.height,
			                 offset_x, offset_y,
			                 scale_x, scale_y,
			                 interp_type);
			}
		}
	else
		{
		static const auto convert_alpha_color = [](const GdkRGBA &alpha_color) -> guint32
		{
			const auto red = static_cast<guint32>(alpha_color.red * 255) << 16 & 0x00FF0000;
			const auto green = static_cast<guint32>(alpha_color.green * 255) << 8 & 0x0000FF00;
			const auto blue = static_cast<guint32>(alpha_color.blue * 255) & 0x000000FF;
			return red + green + blue;
		};

		if (scale_x == 1.0 && scale_y == 1.0) interp_type = GDK_INTERP_NEAREST;

		g_autoptr(GdkPixbuf) tmppixbuf = nullptr;

		if (ignore_alpha)
			{
			tmppixbuf = gdk_pixbuf_add_alpha(src, FALSE, 0, 0, 0);
			pixbuf_ignore_alpha_rect(tmppixbuf, 0, 0, gdk_pixbuf_get_width(src), gdk_pixbuf_get_height(src));

			src = tmppixbuf;
			}

		gdk_pixbuf_composite_color(src, dest,
		                           pb_rect.x, pb_rect.y, pb_rect.width, pb_rect.height,
		                           offset_x, offset_y,
		                           scale_x, scale_y,
		                           interp_type,
		                           255, check_x, check_y,
		                           PR_ALPHA_CHECK_SIZE,
		                           convert_alpha_color(options->image.alpha_color_1),
		                           convert_alpha_color(options->image.alpha_color_2));
		}
}


gint rt_get_orientation(RendererTiles *rt)
{
	PixbufRenderer *pr = rt->pr;

	gint orientation = pr->orientation;
	static const gint mirror[]       = {1,   2, 1, 4, 3, 6, 5, 8, 7};
	static const gint flip[]         = {1,   4, 3, 2, 1, 8, 7, 6, 5};

	if (rt->stereo_mode & PR_STEREO_MIRROR) orientation = mirror[orientation];
	if (rt->stereo_mode & PR_STEREO_FLIP) orientation = flip[orientation];
        return orientation;
}


void rt_tile_render(RendererTiles *rt, ImageTile *it,
                    gint x, gint y, gint w, gint h,
                    gboolean new_data, gboolean fast)
{
	PixbufRenderer *pr = rt->pr;
	gboolean has_alpha;
	gboolean draw = FALSE;
	gint orientation = rt_get_orientation(rt);
	gboolean wide_image = FALSE;

	if (it->render_todo == TileRender::NONE && it->surface && !new_data) return;

	if (it->render_done != TileRender::ALL)
		{
		x = 0;
		y = 0;
		w = it->w;
		h = it->h;
		if (!fast) it->render_done = TileRender::ALL;
		}
	else if (it->render_todo != TileRender::AREA)
		{
		if (!fast) it->render_todo = TileRender::NONE;
		return;
		}

	if (!fast) it->render_todo = TileRender::NONE;

	if (new_data) it->blank = FALSE;

	const int backing_scale = rt_tile_scale(rt);
	x *= backing_scale;
	y *= backing_scale;
	w *= backing_scale;
	h *= backing_scale;
	rt_tile_prepare(rt, it);
	g_clear_object(&it->texture);
	g_clear_object(&rt->composite_texture);
	has_alpha = (pr->pixbuf && gdk_pixbuf_get_has_alpha(pr->pixbuf));

	/** @FIXME checker colors for alpha should be configurable,
	 * also should be drawn for blank = TRUE
	 */

	if (it->blank)
		{
		/* no data, do fast rect fill */
		cairo_t *cr;
		cr = cairo_create(it->surface);
		cairo_rectangle (cr, 0, 0, it->w * backing_scale, it->h * backing_scale);
		cairo_set_source_rgb(cr, 0, 0, 0);
		cairo_fill (cr);
		cairo_destroy (cr);
		}
	else if (pr->source_tiles_enabled)
		{
		draw = rt_source_tile_render(rt, it, x, y, w, h, new_data, fast);
		}
	else
		{
		gdouble scale_x;
		gdouble scale_y;
		gdouble src_x;
		gdouble src_y;

		if (pr->image_width == 0 || pr->image_height == 0) return;

		scale_x = static_cast<gdouble>(pr->width * backing_scale) / pr->image_width;
		scale_y = static_cast<gdouble>(pr->height * backing_scale) / pr->image_height;

		pr_tile_coords_map_orientation(orientation, it->x * backing_scale, it->y * backing_scale,
		                               pr->width * backing_scale, pr->height * backing_scale,
		                               (rt->tile_width * backing_scale), (rt->tile_height * backing_scale),
		                               src_x, src_y);
		GdkRectangle pb_rect = pr_tile_region_map_orientation(orientation,
		                                                      {x, y, w, h},
		                                                      (rt->tile_width * backing_scale),
		                                                      (rt->tile_height * backing_scale));

		switch (orientation)
			{
			case EXIF_ORIENTATION_LEFT_TOP:
			case EXIF_ORIENTATION_RIGHT_TOP:
			case EXIF_ORIENTATION_RIGHT_BOTTOM:
			case EXIF_ORIENTATION_LEFT_BOTTOM:
				std::swap(scale_x, scale_y);
				break;
			default:
				/* nothing to do */
				break;
			}

		/* HACK: The pixbuf scalers get kinda buggy(crash) with extremely
		 * small sizes for anything but GDK_INTERP_NEAREST
		 */
		if (pr->width < PR_MIN_SCALE_SIZE || pr->height < PR_MIN_SCALE_SIZE) fast = TRUE;
		if (gdk_pixbuf_get_width(pr->pixbuf) > 32767 ||
		    gdk_pixbuf_get_height(pr->pixbuf) > 32767) wide_image = TRUE;

		rt_tile_get_region(has_alpha, pr->ignore_alpha,
		                   pr->pixbuf, it->pixbuf, pb_rect,
		                   static_cast<gdouble>(0.0) - src_x - (get_right_pixbuf_offset(rt) * scale_x),
		                   static_cast<gdouble>(0.0) - src_y,
		                   scale_x, scale_y,
		                   (fast) ? GDK_INTERP_NEAREST : rt_zoom_quality(pr),
		                   (it->x * backing_scale) + pb_rect.x, (it->y * backing_scale) + pb_rect.y, wide_image);
		if (rt->stereo_mode & PR_STEREO_ANAGLYPH &&
		    (pr->stereo_pixbuf_offset_right > 0 || pr->stereo_pixbuf_offset_left > 0))
			{
			GdkPixbuf *right_pb = rt_get_spare_tile(rt);
			rt_tile_get_region(has_alpha, pr->ignore_alpha,
			                   pr->pixbuf, right_pb, pb_rect,
			                   static_cast<gdouble>(0.0) - src_x - (get_left_pixbuf_offset(rt) * scale_x),
			                   static_cast<gdouble>(0.0) - src_y,
			                   scale_x, scale_y,
			                   (fast) ? GDK_INTERP_NEAREST : rt_zoom_quality(pr),
			                   (it->x * backing_scale) + pb_rect.x, (it->y * backing_scale) + pb_rect.y, wide_image);
			pr_create_anaglyph(rt->stereo_mode, it->pixbuf, right_pb, pb_rect.x, pb_rect.y, pb_rect.width, pb_rect.height);
			/* do not care about freeing spare_tile, it will be reused */
			}
		rt_tile_apply_orientation(rt, orientation, &it->pixbuf, pb_rect.x, pb_rect.y, pb_rect.width, pb_rect.height);
		draw = TRUE;
		}

	if (draw && it->pixbuf && !it->blank)
		{
		if (pr->func_post_process && (!pr->post_process_slow || !fast))
			{
			pr->func_post_process(pr, &it->pixbuf, x, y, w, h);
			}

		cairo_surface_t *surface = pixbuf_to_cairo_surface(it->pixbuf);
		if (surface)
			{
			cairo_t *cr = cairo_create(it->surface);
			cairo_rectangle (cr, x, y, w, h);
			cairo_set_source_surface(cr, surface, 0, 0);
			cairo_fill(cr);

			cairo_destroy (cr);
			cairo_surface_destroy(surface);
			}
		}
	it->surface_valid = TRUE;
}


void rt_tile_expose(RendererTiles *rt, ImageTile *it,
                    gint x, gint y, gint w, gint h,
                    gboolean new_data, gboolean fast)
{
	PixbufRenderer *pr = rt->pr;

	/* clamp to visible */
	if (it->x + x < rt->x_scroll)
		{
		w -= rt->x_scroll - it->x - x;
		x = rt->x_scroll - it->x;
		}
	if (it->x + x + w > rt->x_scroll + pr->vis_width)
		{
		w = rt->x_scroll + pr->vis_width - it->x - x;
		}
	if (w < 1) return;
	if (it->y + y < rt->y_scroll)
		{
		h -= rt->y_scroll - it->y - y;
		y = rt->y_scroll - it->y;
		}
	if (it->y + y + h > rt->y_scroll + pr->vis_height)
		{
		h = rt->y_scroll + pr->vis_height - it->y - y;
		}
	if (h < 1) return;

	rt_tile_render(rt, it, x, y, w, h, new_data, fast);

	if (!rt->draw_pending)
		{
		rt->draw_pending_since = g_get_monotonic_time();
		rt->draw_pending = TRUE;
		}
}


gboolean rt_tile_is_visible(RendererTiles *rt, ImageTile *it)
{
	PixbufRenderer *pr = rt->pr;
	return (it->x + it->w >= rt->x_scroll && it->x < rt->x_scroll + pr->vis_width &&
		it->y + it->h >= rt->y_scroll && it->y < rt->y_scroll + pr->vis_height);
}

/*
 *-------------------------------------------------------------------
 * draw queue
 *-------------------------------------------------------------------
 */

gint rt_get_queued_area(const RendererTiles *rt)
{
	gint area = 0;

	for (GList *work = rt->draw_queue.head; work; work = work->next)
		{
		auto *qd = static_cast<QueueData *>(work->data);
		area += qd->w * qd->h;
		}

	return area;
}


gboolean rt_queue_schedule_next_draw(RendererTiles *rt, gboolean force_set)
{
	PixbufRenderer *pr = rt->pr;

	if (!pr->loading)
		{
		/* 2pass prio */
		DEBUG_LOG(DebugCategory::RENDER, 4, "redraw priority: 2pass"); // NOTRANSLATE: Diagnostic message.
		rt->draw_idle_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, rt_queue_draw_idle_cb, rt, nullptr);
		return G_SOURCE_REMOVE;
		}

	const gint visible_area = pr->vis_width * pr->vis_height;
	const gfloat percent = visible_area ? (100.0 * rt_get_queued_area(rt) / visible_area) : 100.0;

	if (percent > 10.0)
		{
		/* we have enough data for starting intensive redrawing */
		DEBUG_LOG(DebugCategory::RENDER, 4, "redraw priority: high %.2f %%", percent); // NOTRANSLATE: Diagnostic message.
		rt->draw_idle_id = g_idle_add_full(GDK_PRIORITY_REDRAW, rt_queue_draw_idle_cb, rt, nullptr);
		return G_SOURCE_REMOVE;
		}

	if (percent < 1.0 || force_set)
		{
		/* queue is (almost) empty, wait  50 ms*/
		DEBUG_LOG(DebugCategory::RENDER, 4, "redraw priority: wait %.2f %%", percent); // NOTRANSLATE: Diagnostic message.
		rt->draw_idle_id = g_timeout_add_full(G_PRIORITY_DEFAULT_IDLE, 50, rt_queue_draw_idle_cb, rt, nullptr);
		return G_SOURCE_REMOVE;
		}

	/* keep the same priority as before */
	DEBUG_LOG(DebugCategory::RENDER, 4, "redraw priority: no change %.2f %%", percent); // NOTRANSLATE: Diagnostic message.
	return G_SOURCE_CONTINUE;
}


void queue_data_merge(QueueData *parent, const QueueData *qd)
{
	if (parent->x + parent->w < qd->x + qd->w)
		{
		parent->w += (qd->x + qd->w) - (parent->x + parent->w);
		}
	if (parent->x > qd->x)
		{
		parent->w += parent->x - qd->x;
		parent->x = qd->x;
		}

	if (parent->y + parent->h < qd->y + qd->h)
		{
		parent->h += (qd->y + qd->h) - (parent->y + parent->h);
		}
	if (parent->y > qd->y)
		{
		parent->h += parent->y - qd->y;
		parent->y = qd->y;
		}

	parent->new_data |= qd->new_data;
}

gboolean rt_queue_draw_idle_cb(gpointer data)
{
	auto rt = static_cast<RendererTiles *>(data);
	PixbufRenderer *pr = rt->pr;
	if (rt_texture_scaling_available(rt))
		{
		rt_queue_clear(rt);
		rt_tile_free_all(rt);
		rt->preserve_image = FALSE;
		rt->draw_pending = FALSE;
		gtk_widget_queue_draw(GTK_WIDGET(pr));
		pr_render_complete_signal(pr);
		return G_SOURCE_REMOVE;
		}

	QueueData *qd;
	gboolean fast;
	const gboolean first_pass = !g_queue_is_empty(&rt->draw_queue);

	if ((!pr->pixbuf && !pr->source_tiles_enabled) ||
	    (g_queue_is_empty(&rt->draw_queue) && g_queue_is_empty(&rt->draw_queue_2pass)) ||
	    !rt->draw_idle_id)
		{
		rt_present_pending(rt);
		pr_render_complete_signal(pr);

		rt->draw_idle_id = 0;
		return G_SOURCE_REMOVE;
		}

	if (first_pass)
		{
		qd = static_cast<QueueData *>(g_queue_peek_head(&rt->draw_queue));
		fast = (pr->zoom_2pass && ((rt_zoom_quality(pr) != GDK_INTERP_NEAREST && pr->scale != 1.0) || pr->post_process_slow));
		}
	else
		{
		if (pr->loading)
			{
			/* Present the completed first pass before waiting for more data. */
			rt_present_pending(rt);

			return rt_queue_schedule_next_draw(rt, FALSE);
			}

		qd = static_cast<QueueData *>(g_queue_peek_head(&rt->draw_queue_2pass));
		fast = FALSE;
		}

	if (gtk_widget_get_realized(GTK_WIDGET(pr)))
		{
		if (rt_tile_is_visible(rt, qd->it))
			{
			rt_tile_expose(rt, qd->it, qd->x, qd->y, qd->w, qd->h, qd->new_data, fast);
			}
		else if (qd->new_data)
			{
			/* if new pixel data, and we already have a pixmap, update the tile */
			qd->it->blank = FALSE;
			if (qd->it->surface && qd->it->render_done == TileRender::ALL)
				{
				rt_tile_render(rt, qd->it, qd->x, qd->y, qd->w, qd->h, qd->new_data, fast);
				}
			}
		}

	if (first_pass)
		{
		qd->it->qd = nullptr;
		g_queue_pop_head(&rt->draw_queue);
		if (fast)
			{
			if (qd->it->qd2)
				{
				queue_data_merge(qd->it->qd2, qd);
				g_free(qd);
				}
			else
				{
				qd->it->qd2 = qd;
				g_queue_push_tail(&rt->draw_queue_2pass, qd);
				}
			}
		else
			{
			g_free(qd);
			}
		}
	else
		{
		qd->it->qd2 = nullptr;
		g_queue_pop_head(&rt->draw_queue_2pass);
		g_free(qd);
		}

	if (rt->draw_pending && g_get_monotonic_time() - rt->draw_pending_since >= 16000)
		{
		/* Request a frame every 16 ms during long render batches. */
		rt_present_pending(rt);
		}

	if (first_pass && g_queue_is_empty(&rt->draw_queue))
		{
		rt->awaiting_image = false;
		if (fast && pr->post_process_slow && !g_queue_is_empty(&rt->draw_queue_2pass))
			{
			// Capture the complete uncorrected frame before the second pass
			// modifies any tiles, even if GTK has not taken a snapshot yet.
			auto *native = gtk_widget_get_native(GTK_WIDGET(pr));
			auto *surface = native ? gtk_native_get_surface(native) : nullptr;
			auto *preview = gtk_snapshot_new();
			rt_snapshot_scaled(rt, preview, surface ? gdk_surface_get_scale(surface) : 1.0, true);
			if (auto *node = gtk_snapshot_free_to_node(preview)) gsk_render_node_unref(node);
			rt->preserve_image = rt->image_node != nullptr;
			}
		/* Present the fast preview before refining it in the second pass. */
		rt_present_pending(rt);
		}

	if (g_queue_is_empty(&rt->draw_queue) && g_queue_is_empty(&rt->draw_queue_2pass))
		{
		/* Present all tiles updated by this render batch in one frame. */
		rt_present_pending(rt);
		pr_render_complete_signal(pr);

		rt->draw_idle_id = 0;
		return G_SOURCE_REMOVE;
		}

	return rt_queue_schedule_next_draw(rt, FALSE);
}

void rt_queue_data_free(gpointer data)
{
	auto *qd = static_cast<QueueData *>(data);

	qd->it->qd = nullptr;
	qd->it->qd2 = nullptr;
	g_free(qd);
}

void rt_queue_clear(RendererTiles *rt)
{
	g_queue_clear_full(&rt->draw_queue, rt_queue_data_free);
	g_queue_clear_full(&rt->draw_queue_2pass, rt_queue_data_free);

	g_clear_handle_id(&rt->draw_idle_id, g_source_remove);

	rt_sync_scroll(rt);
}

bool rt_clamp_to_visible(const RendererTiles *rt, gint &x, gint &y, gint &w, gint &h)
{
	const gint vx = rt->x_scroll;
	const gint vy = rt->y_scroll;

	const PixbufRenderer *pr = rt->pr;
	const gint vw = pr->vis_width;
	const gint vh = pr->vis_height;

	if (vw < 1 || vh < 1 || x + w < vx || x > vx + vw || y + h < vy || y > vy + vh) return false;

	/* now clamp it */
	const gint nx = std::max(x, vx);
	w = std::clamp(w - (nx - x), 1, vw);
	x = nx;

	const gint ny = std::max(y, vy);
	h = std::clamp(h - (ny - y), 1, vh);
	y = ny;

	return true;
}

void rt_queue_to_tiles(RendererTiles *rt, gint x, gint y, gint w, gint h,
                       TileRender render, gboolean new_data, bool only_existing)
{
	PixbufRenderer *pr = rt->pr;

	const gint x1 = ROUND_DOWN(x, rt->tile_width);
	const gint x2 = ROUND_UP(x + w, rt->tile_width);

	const gint y1 = ROUND_DOWN(y, rt->tile_height);
	const gint y2 = ROUND_UP(y + h, rt->tile_height);

	for (gint j = y1; j <= y2; j += rt->tile_height)
		{
		for (gint i = x1; i <= x2; i += rt->tile_width)
			{
			ImageTile *it;

			it = rt_tile_get(rt, i, j,
					 (only_existing &&
					  (i + rt->tile_width < rt->x_scroll ||
					   i > rt->x_scroll + pr->vis_width ||
					   j + rt->tile_height < rt->y_scroll ||
					   j > rt->y_scroll + pr->vis_height)));
			if (it)
				{
				if ((render == TileRender::ALL && it->render_done != TileRender::ALL) ||
				    (render == TileRender::AREA && it->render_todo != TileRender::ALL))
					{
					it->render_todo = render;
					}

				auto qd = g_new(QueueData, 1);
				qd->it = it;
				qd->new_data = new_data;

				qd->x = std::max(0, x - i);
				qd->y = std::max(0, y - j);

				qd->w = x + w - i - qd->x;
				if (qd->x + qd->w > rt->tile_width) qd->w = rt->tile_width - qd->x;

				qd->h = y + h - j - qd->y;
				if (qd->y + qd->h > rt->tile_height) qd->h = rt->tile_height - qd->y;

				if (qd->w < 1 || qd->h < 1)
					{
					g_free(qd);
					}
				else if (it->qd)
					{
					queue_data_merge(it->qd, qd);
					g_free(qd);
					}
				else
					{
					it->qd = qd;
					g_queue_push_tail(&rt->draw_queue, qd);
					}
				}
			}
		}
}

void rt_queue(RendererTiles *rt, gint x, gint y, gint w, gint h,
              bool clamp, TileRender render,
              gboolean new_data, bool only_existing)
{
	PixbufRenderer *pr = rt->pr;

	if (rt_texture_scaling_available(rt))
		{
		if (!rt->draw_idle_id) rt->draw_idle_id = g_idle_add(rt_queue_draw_idle_cb, rt);
		gtk_widget_queue_draw(GTK_WIDGET(pr));
		return;
		}
	g_clear_object(&rt->source_texture);
	g_clear_object(&rt->background_texture);

	rt_sync_scroll(rt);

	if (pr->width < 1 || pr->height < 1) return;

	gint nx = std::clamp(x, 0, pr->width - 1);
	gint ny = std::clamp(y, 0, pr->height - 1);

	w = std::clamp(w - (nx - x), 0, pr->width - nx);
	h = std::clamp(h - (ny - y), 0, pr->height - ny);
	if (w < 1 || h < 1) return;

	if (clamp && !rt_clamp_to_visible(rt, nx, ny, w, h)) return;

	rt_queue_to_tiles(rt, nx, ny, w, h, render, new_data, only_existing);

	if ((!g_queue_is_empty(&rt->draw_queue) || !g_queue_is_empty(&rt->draw_queue_2pass)) && rt->draw_idle_id) return;

	g_clear_handle_id(&rt->draw_idle_id, g_source_remove);
	rt_queue_schedule_next_draw(rt, TRUE);
}

void renderer_scroll(void *renderer, gint x_off, gint y_off)
{
	auto rt = static_cast<RendererTiles *>(renderer);
	PixbufRenderer *pr = rt->pr;

	rt_sync_scroll(rt);
	rt->draw_pending = TRUE;
	rt->draw_pending_since = g_get_monotonic_time();
	rt_present_pending(rt);
	if (rt->stereo_mode & PR_STEREO_MIRROR) x_off = -x_off;
	if (rt->stereo_mode & PR_STEREO_FLIP) y_off = -y_off;

	gint w = pr->vis_width - abs(x_off);
	gint h = pr->vis_height - abs(y_off);

	if (w < 1 || h < 1)
		{
		/* scrolled completely to new material */
		rt_queue(rt, 0, 0, pr->width, pr->height, true, TileRender::ALL, FALSE, false);
		return;
		}

	if (rt->overlay_list) gtk_widget_queue_draw(GTK_WIDGET(rt->pr));

	/* @todo Check if pr->vis_width/height could change after w/h initialization.
	 * If not this could be simplified to w/h = abs(x/y_off) or even removed */
	w = pr->vis_width - w;
	h = pr->vis_height - h;

	if (w > 0)
		{
		rt_queue(rt,
		         x_off > 0 ? rt->x_scroll + (pr->vis_width - w) : rt->x_scroll, rt->y_scroll,
		         w, pr->vis_height, true, TileRender::ALL, FALSE, false);
		}
	if (h > 0)
		{
		/** @FIXME to optimize this, remove overlap */
		rt_queue(rt,
		         rt->x_scroll, y_off > 0 ? rt->y_scroll + (pr->vis_height - h) : rt->y_scroll,
		         pr->vis_width, h, true, TileRender::ALL, FALSE, false);
		}
}

void renderer_area_changed(void *renderer, GdkRectangle src)
{
	auto rt = static_cast<RendererTiles *>(renderer);
	g_clear_object(&rt->source_texture);
	g_clear_object(&rt->background_texture);
	PixbufRenderer *pr = rt->pr;
	gint x1;
	gint y1;
	gint x2;
	gint y2;

	gint orientation = rt_get_orientation(rt);
	src.x -= get_right_pixbuf_offset(rt);
	GdkRectangle rect = pr_coords_map_orientation_reverse(orientation, src,
	                                                      pr->image_width, pr->image_height);

	if (pr->scale != 1.0 && rt_zoom_quality(pr) != GDK_INTERP_NEAREST)
		{
		/* increase region when using a zoom quality that may access surrounding pixels */
		rect.y -= 1;
		rect.height += 2;
		}

	x1 = static_cast<gint>(floor(static_cast<gdouble>(rect.x) * pr->scale));
	y1 = static_cast<gint>(floor(static_cast<gdouble>(rect.y) * pr->scale * pr->aspect_ratio));
	x2 = static_cast<gint>(ceil(static_cast<gdouble>(rect.x + rect.width) * pr->scale));
	y2 = static_cast<gint>(ceil(static_cast<gdouble>(rect.y + rect.height) * pr->scale * pr->aspect_ratio));

	rt_queue(rt, x1, y1, x2 - x1, y2 - y1, false, TileRender::AREA, TRUE, true);
}

void rt_redraw(RendererTiles *rt, GdkRectangle rect,
               bool clamp, gboolean new_data)
{
	PixbufRenderer *pr = rt->pr;

	rect.x -= rt->stereo_off_x;
	rect.y -= rt->stereo_off_y;

	rt_border_draw(rt, rect);

	rect.x = std::max(0, rect.x - pr->x_offset + pr->x_scroll);
	rect.y = std::max(0, rect.y - pr->y_offset + pr->y_scroll);
	rect.width = std::min(rect.width, pr->width - rect.x);
	rect.height = std::min(rect.height, pr->height - rect.y);

	rt_queue(rt, rect.x, rect.y, rect.width, rect.height,
	         clamp, TileRender::ALL, new_data, false);
}

void renderer_update_pixbuf(void *renderer, gboolean, gboolean preserve_frame)
{
	auto *rt = static_cast<RendererTiles *>(renderer);
	g_clear_object(&rt->source_texture);
	g_clear_object(&rt->background_texture);
	g_clear_object(&rt->composite_texture);
	if (!rt->pr->pixbuf)
		{
		g_clear_pointer(&rt->image_node, gsk_render_node_unref);
		rt->preserve_preview_geometry = false;
		rt->awaiting_image = false;
		}
	else if (rt->image_node && rt->image_pixbuf != rt->pr->pixbuf)
		{
		// Keep a complete composition until the replacement has rendered, but
		// never stretch a different image to the replacement's dimensions.
		if (!preserve_frame) rt->preserve_preview_geometry = true;
		rt->awaiting_image = true;
		}
	g_set_object(&rt->image_pixbuf, rt->pr->pixbuf);
	rt->preserve_image = rt->image_node != nullptr;
	rt_queue_clear(rt);
}

void renderer_update_zoom(void *renderer, gboolean lazy)
{
	auto rt = static_cast<RendererTiles *>(renderer);
	g_clear_object(&rt->background_texture);
	PixbufRenderer *pr = rt->pr;

	rt->preserve_image = rt->image_node != nullptr;
	rt_tile_invalidate_all(rt);
	if (!lazy)
		{
		rt_redraw(rt, {0, 0, pr->width, pr->height}, true, TRUE);
		}
	rt_border_clear(rt);
}

void renderer_invalidate_region(void *renderer, GdkRectangle region)
{
	auto *rt = static_cast<RendererTiles *>(renderer);
	g_clear_object(&rt->source_texture);
	g_clear_object(&rt->background_texture);
	g_clear_object(&rt->composite_texture);

	const gint x1 = ROUND_DOWN(region.x, rt->tile_width);
	const gint x2 = ROUND_UP(region.x + region.width, rt->tile_width);

	const gint y1 = ROUND_DOWN(region.y, rt->tile_height);
	const gint y2 = ROUND_UP(region.y + region.height, rt->tile_height);

	for (GList *work = rt->tiles; work; work = work->next)
		{
		auto *it = static_cast<ImageTile *>(work->data);

		if (it->x < x2 && it->x + it->w > x1 &&
		    it->y < y2 && it->y + it->h > y1)
			{
			g_clear_object(&it->texture);
			it->surface_valid = FALSE;
			it->render_done = TileRender::NONE;
			it->render_todo = TileRender::ALL;
			}
		}
}

void renderer_update_viewport(void *renderer)
{
	auto rt = static_cast<RendererTiles *>(renderer);

	rt->stereo_off_x = 0;
	rt->stereo_off_y = 0;

	if (rt->stereo_mode & PR_STEREO_RIGHT)
		{
		if (rt->stereo_mode & PR_STEREO_HORIZ)
			{
			rt->stereo_off_x = rt->pr->viewport_width;
			}
		else if (rt->stereo_mode & PR_STEREO_VERT)
			{
			rt->stereo_off_y = rt->pr->viewport_height;
			}
		else if (rt->stereo_mode & PR_STEREO_FIXED)
			{
			rt->stereo_off_x = rt->pr->stereo_fixed_right.x;
			rt->stereo_off_y = rt->pr->stereo_fixed_right.y;
			}
		}
	else
		{
		if (rt->stereo_mode & PR_STEREO_FIXED)
			{
			rt->stereo_off_x = rt->pr->stereo_fixed_left.x;
			rt->stereo_off_y = rt->pr->stereo_fixed_left.y;
			}
		}
	DEBUG_LOG(DebugCategory::RENDER, 4, "update size: %p  %d %d   %d %d", (void *)rt, rt->stereo_off_x, rt->stereo_off_y, rt->pr->viewport_width, rt->pr->viewport_height); // NOTRANSLATE: Diagnostic message.
	rt_sync_scroll(rt);
	rt_overlay_update_sizes(rt);
	rt_border_clear(rt);
	// A larger viewport or a changed center can expose uncached image tiles.
	rt_queue(rt, 0, 0, rt->pr->width, rt->pr->height, true, TileRender::ALL, FALSE, false);
}

void renderer_stereo_set(void *renderer, gint stereo_mode)
{
	auto rt = static_cast<RendererTiles *>(renderer);

	rt->stereo_mode = stereo_mode;
}

void renderer_free(void *renderer)
{
	auto rt = static_cast<RendererTiles *>(renderer);
	g_clear_object(&rt->image_pixbuf);
	g_clear_object(&rt->source_texture);
	g_clear_object(&rt->background_texture);
	rt_queue_clear(rt);
	rt_tile_free_all(rt);
	if (rt->spare_tile) g_object_unref(rt->spare_tile);
	g_list_free_full(rt->overlay_list, reinterpret_cast<GDestroyNotify>(overlay_data_free));
	g_clear_pointer(&rt->overlay_buffer, cairo_surface_destroy);
	g_clear_pointer(&rt->image_node, gsk_render_node_unref);
	g_signal_handlers_disconnect_matched(G_OBJECT(rt->pr), G_SIGNAL_MATCH_DATA,
	                                     0, 0, nullptr, nullptr, rt);
	g_free(rt);
}

void rt_resize_cb(GtkDrawingArea *, gint width, gint height, gpointer data)
{
	auto *rt = static_cast<RendererTiles *>(data);
	if (gtk_widget_get_realized(GTK_WIDGET(rt->pr)))
		{
		rt_redraw(rt, {0, 0, width, height}, false, FALSE);
		}
}

GdkTexture *rt_composite_texture(RendererTiles *rt)
{
	if (!rt->pr->pixbuf && !rt->pr->source_tiles_enabled) return nullptr;
	if (rt->composite_texture) return rt->composite_texture;
	const auto *pr = rt->pr;
	if (pr->vis_width < 1 || pr->vis_height < 1) return nullptr;

	/* Join the opaque tile pixels at their original integer coordinates.
	 * Scaling separate texture nodes antialiases each edge independently,
	 * allowing the background to show through between adjacent tiles. */
	auto *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pr->vis_width * rt_tile_scale(rt), pr->vis_height * rt_tile_scale(rt));
	auto *cr = cairo_create(surface);
	cairo_set_source_rgb(cr, pr->color.red, pr->color.green, pr->color.blue);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	for (GList *work = (pr->pixbuf || pr->source_tiles_enabled) ? rt->tiles : nullptr; work; work = work->next)
		{
		auto *it = static_cast<ImageTile *>(work->data);
		if (!it->surface_valid || !rt_tile_is_visible(rt, it)) continue;
		const gint x = (it->x - rt->x_scroll) * rt_tile_scale(rt);
		const gint y = (it->y - rt->y_scroll) * rt_tile_scale(rt);
		cairo_set_source_surface(cr, it->surface, x, y);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
		cairo_rectangle(cr, x, y, it->w * rt_tile_scale(rt), it->h * rt_tile_scale(rt));
		cairo_fill(cr);
		}
	cairo_destroy(cr);
	rt->composite_texture = renderer_tiles_surface_to_texture(surface);
	cairo_surface_destroy(surface);
	return rt->composite_texture;
}

void rt_snapshot_background(RendererTiles *rt, GtkSnapshot *snapshot, const graphene_rect_t &viewport)
{
	auto *pr = rt->pr;
	if (!pr->slideshow_active || !options->slideshow.blurred_background || !pr->pixbuf ||
	    pr->loading || pr->source_tiles_enabled || pr->stereo_mode) return;
	if (pr->vis_width >= pr->viewport_width && pr->vis_height >= pr->viewport_height) return;

	if (!rt->background_texture)
		{
		const gint width = gdk_pixbuf_get_width(pr->pixbuf);
		const gint height = gdk_pixbuf_get_height(pr->pixbuf);
		const double scale = std::min(1.0, 256.0 / std::max(width, height));
		g_autoptr(GdkPixbuf) preview = gdk_pixbuf_scale_simple(pr->pixbuf,
		    std::max(1, static_cast<gint>(width * scale)), std::max(1, static_cast<gint>(height * scale)), GDK_INTERP_BILINEAR);
		g_autofree gchar *orientation = g_strdup_printf("%d", pr->orientation);
		gdk_pixbuf_remove_option(preview, "orientation");
		gdk_pixbuf_set_option(preview, "orientation", orientation);
		g_autoptr(GdkPixbuf) oriented = gdk_pixbuf_apply_embedded_orientation(preview);
		if (pr->func_post_process)
			{
			pr->func_post_process(pr, &oriented, 0, 0, gdk_pixbuf_get_width(oriented), gdk_pixbuf_get_height(oriented));
			}
		rt->background_texture = pixbuf_to_texture(oriented);
		}

	// Extend beyond the viewport so the blur does not fade at its edges.
	const gint width = gdk_texture_get_width(rt->background_texture);
	const gint height = gdk_texture_get_height(rt->background_texture);
	const double scale = std::max((viewport.size.width + 80) / width, (viewport.size.height + 80) / height);
	graphene_rect_t bounds;
	graphene_rect_init(&bounds, viewport.origin.x + ((viewport.size.width - (width * scale)) / 2),
	                   viewport.origin.y + ((viewport.size.height - (height * scale)) / 2), width * scale, height * scale);
	gtk_snapshot_push_clip(snapshot, &viewport);
	gtk_snapshot_push_blur(snapshot, 20);
	gtk_snapshot_append_texture(snapshot, rt->background_texture, &bounds);
	gtk_snapshot_pop(snapshot);
	const GdkRGBA shade{0, 0, 0, 0.5};
	gtk_snapshot_append_color(snapshot, &shade, &viewport);
	gtk_snapshot_pop(snapshot);
}

void rt_snapshot_scaled(void *data, GtkSnapshot *snapshot, double display_scale, bool fast_preview)
{
	auto rt = static_cast<RendererTiles *>(data);
	if (rt->source_texture && !rt_texture_scaling_available(rt))
		{
		// Settings can change without a zoom request. Rebuild tiles before
		// retiring the complete texture preview.
		rt->preserve_image = rt->image_node != nullptr;
		rt_queue(rt, 0, 0, rt->pr->width, rt->pr->height, true, TileRender::ALL, TRUE, false);
		}



	graphene_rect_t bounds;
	const bool waiting_for_pixels = rt->image_node && rt->pr->loading && !rt->pr->pixbuf;
	const bool pending_color_pass = !fast_preview && rt->pr->post_process_slow && !rt->pr->loading && !g_queue_is_empty(&rt->draw_queue_2pass);
	if (waiting_for_pixels || (!rt_texture_scaling_available(rt) && rt->preserve_image &&
	    (rt->awaiting_image || !g_queue_is_empty(&rt->draw_queue) || pending_color_pass)))
		{
		// Retain the old frame until its replacement is complete, or the fast
		// preview while the second pass applies color correction.
		if (!waiting_for_pixels && !rt->preserve_preview_geometry &&
		    rt->pr->zoom == 0.0 && rt->preview_width > 0 && rt->preview_height > 0)
			{
			// Resize the retained fit preview immediately while new tiles render.
			graphene_rect_t viewport;
			graphene_rect_init(&viewport, rt->stereo_off_x, rt->stereo_off_y,
			                   rt->pr->viewport_width, rt->pr->viewport_height);
			GdkRGBA color = {rt->pr->color.red, rt->pr->color.green, rt->pr->color.blue, 1.0};
			gtk_snapshot_append_color(snapshot, &color, &viewport);
			rt_snapshot_background(rt, snapshot, viewport);
			graphene_rect_t image;
			graphene_rect_init(&image, rt->pr->x_offset + rt->stereo_off_x,
			                   rt->pr->y_offset + rt->stereo_off_y, rt->pr->vis_width, rt->pr->vis_height);
			gtk_snapshot_push_clip(snapshot, &image);
			const float scale_x = static_cast<float>(rt->pr->width) / rt->preview_width;
			const float scale_y = static_cast<float>(rt->pr->height) / rt->preview_height;
			graphene_point_t position;
			graphene_point_init(&position, image.origin.x - (rt->preview_x * scale_x),
			                    image.origin.y - (rt->preview_y * scale_y));
			gtk_snapshot_save(snapshot);
			gtk_snapshot_translate(snapshot, &position);
			gtk_snapshot_scale(snapshot, scale_x, scale_y);
			gtk_snapshot_append_node(snapshot, rt->image_node);
			gtk_snapshot_restore(snapshot);
			gtk_snapshot_pop(snapshot);
			}
		else
			{
			gtk_snapshot_append_node(snapshot, rt->image_node);
			}
		}
	else
		{
		auto *image_snapshot = gtk_snapshot_new();
		graphene_rect_t viewport;
		graphene_rect_init(&viewport, rt->stereo_off_x, rt->stereo_off_y,
		                   rt->pr->viewport_width, rt->pr->viewport_height);
		gtk_snapshot_push_clip(image_snapshot, &viewport);
		GdkRGBA color = {rt->pr->color.red, rt->pr->color.green, rt->pr->color.blue, 1.0};
		gtk_snapshot_append_color(image_snapshot, &color, &viewport);
		rt_snapshot_background(rt, image_snapshot, viewport);
		graphene_rect_t image;
		graphene_rect_init(&image, rt->pr->x_offset + rt->stereo_off_x,
		                   rt->pr->y_offset + rt->stereo_off_y, rt->pr->vis_width, rt->pr->vis_height);
		gtk_snapshot_push_clip(image_snapshot, &image);
		if (rt_texture_scaling_available(rt))
			{
			graphene_rect_init(&bounds, rt->pr->x_offset - rt->pr->x_scroll,
			                   rt->pr->y_offset - rt->pr->y_scroll, rt->pr->width, rt->pr->height);
			gtk_snapshot_append_scaled_texture(image_snapshot, rt_source_texture(rt),
			                                   rt_zoom_quality(rt->pr) == GDK_INTERP_NEAREST ? GSK_SCALING_FILTER_NEAREST : GSK_SCALING_FILTER_LINEAR,
			                                   &bounds);
			}
		else if (display_scale != std::floor(display_scale))
			{
			if (auto *texture = rt_composite_texture(rt))
				{
				gtk_snapshot_append_texture(image_snapshot, texture, &image);
				}
			}
		else
			{
			// Edge tile surfaces include padding beyond the actual image.
			graphene_rect_init(&bounds, rt->pr->x_offset - rt->x_scroll + rt->stereo_off_x,
			                   rt->pr->y_offset - rt->y_scroll + rt->stereo_off_y,
			                   rt->pr->width, rt->pr->height);
			gtk_snapshot_push_clip(image_snapshot, &bounds);
			for (GList *work = (rt->pr->pixbuf || rt->pr->source_tiles_enabled) ? rt->tiles : nullptr; work; work = work->next)
				{
				auto *it = static_cast<ImageTile *>(work->data);
				if (!it->surface_valid || !rt_tile_is_visible(rt, it)) continue;
				if (!it->texture)
					{
					it->texture = renderer_tiles_surface_to_texture(it->surface);
					}
				if (!it->texture) continue;
				graphene_rect_init(&bounds, rt->pr->x_offset + it->x - rt->x_scroll + rt->stereo_off_x,
				                   rt->pr->y_offset + it->y - rt->y_scroll + rt->stereo_off_y,
				                   static_cast<float>(gdk_texture_get_width(it->texture)) / rt_tile_scale(rt),
				                   static_cast<float>(gdk_texture_get_height(it->texture)) / rt_tile_scale(rt));
				gtk_snapshot_append_texture(image_snapshot, it->texture, &bounds);
				}
			gtk_snapshot_pop(image_snapshot);
			}
		gtk_snapshot_pop(image_snapshot);
		gtk_snapshot_pop(image_snapshot);

		GskRenderNode *node = gtk_snapshot_free_to_node(image_snapshot);
		g_clear_pointer(&rt->image_node, gsk_render_node_unref);
		rt->image_node = node;
		rt->preview_width = rt->pr->width;
		rt->preview_height = rt->pr->height;
		rt->preview_x = rt->pr->x_offset - rt->x_scroll + rt->stereo_off_x;
		rt->preview_y = rt->pr->y_offset - rt->y_scroll + rt->stereo_off_y;
		rt->preserve_image = FALSE;
		rt->preserve_preview_geometry = false;
		rt->awaiting_image = false;
		if (node) gtk_snapshot_append_node(snapshot, node);
		}

	for (GList *work = rt->overlay_list; work; work = work->next)
		{
		auto *od = static_cast<OverlayData *>(work->data);
		GdkRectangle rect = rt_overlay_get_position(rt, od);
		const int scale = (od->flags & OVL_DEVICE_SCALE) ? gtk_widget_get_scale_factor(GTK_WIDGET(rt->pr)) : 1;
		GdkTexture *overlay = pixbuf_to_texture(od->pixbuf);
		graphene_rect_init(&bounds, rect.x, rect.y,
		                   static_cast<float>(gdk_texture_get_width(overlay)) / scale,
		                   static_cast<float>(gdk_texture_get_height(overlay)) / scale);
		gtk_snapshot_append_texture(snapshot, overlay, &bounds);
		g_object_unref(overlay);
		}
}

void rt_snapshot(void *data, GtkSnapshot *snapshot)
{
	auto *rt = static_cast<RendererTiles *>(data);
	auto *native = gtk_widget_get_native(GTK_WIDGET(rt->pr));
	auto *surface = native ? gtk_native_get_surface(native) : nullptr;
	renderer_tiles_snapshot(&rt->f, snapshot, surface ? gdk_surface_get_scale(surface) : 1.0);
}

} // namespace

void renderer_tiles_snapshot(RendererFuncs *renderer, GtkSnapshot *snapshot, double display_scale)
{
	rt_snapshot_scaled(renderer, snapshot, display_scale);
}

gboolean renderer_tiles_is_ready(RendererFuncs *renderer)
{
	auto *rt = reinterpret_cast<RendererTiles *>(renderer);
	return !rt->draw_idle_id && g_queue_is_empty(&rt->draw_queue) && g_queue_is_empty(&rt->draw_queue_2pass);
}

RendererFuncs *renderer_tiles_new(PixbufRenderer *pr)
{
	auto rt = g_new0(RendererTiles, 1);

	rt->pr = pr;

	rt->f.snapshot = rt_snapshot;
	rt->f.area_changed = renderer_area_changed;
	rt->f.update_pixbuf = renderer_update_pixbuf;
	rt->f.free = renderer_free;
	rt->f.update_zoom = renderer_update_zoom;
	rt->f.invalidate_region = renderer_invalidate_region;
	rt->f.scroll = renderer_scroll;
	rt->f.update_viewport = renderer_update_viewport;

	rt->f.overlay_add = renderer_tiles_overlay_add;
	rt->f.overlay_set = renderer_tiles_overlay_set;
	rt->f.overlay_get = renderer_tiles_overlay_get;

	rt->f.stereo_set = renderer_stereo_set;

	rt->tile_width = options->image.tile_size;
	rt->tile_height = options->image.tile_size;

	rt->tiles = nullptr;
	rt->tile_cache_size = 0;
	g_queue_init(&rt->draw_queue);
	g_queue_init(&rt->draw_queue_2pass);

	rt->draw_idle_id = 0;

	rt->stereo_mode = 0;
	rt->stereo_off_x = 0;
	rt->stereo_off_y = 0;

	g_signal_connect(G_OBJECT(pr), "notify::root",
			 G_CALLBACK(rt_root_changed_cb), rt);
	g_signal_connect(G_OBJECT(pr), "notify::scale-factor",
			 G_CALLBACK(rt_scale_factor_changed_cb), rt);

	g_signal_connect(G_OBJECT(pr), "resize", G_CALLBACK(rt_resize_cb), rt);

	return reinterpret_cast<RendererFuncs *>(rt);
}


/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
