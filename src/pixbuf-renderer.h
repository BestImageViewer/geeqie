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

/** @file pixbuf-renderer.h
 * @ingroup rendering
 */

#ifndef PIXBUF_RENDERER_H
#define PIXBUF_RENDERER_H

#include <functional>
#include <optional>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <glib-object.h>
#include <glib.h>
#include <gtk/gtk.h>

#include "geometry.h"

struct GqColor;
struct PixbufRenderer;

/** @addtogroup rendering
 * @{
 */

#define TYPE_PIXBUF_RENDERER		(pixbuf_renderer_get_type())
#define PIXBUF_RENDERER(obj)		(G_TYPE_CHECK_INSTANCE_CAST((obj), TYPE_PIXBUF_RENDERER, PixbufRenderer))
#define PIXBUF_RENDERER_CLASS(klass)	(G_TYPE_CHECK_CLASS_CAST((klass), TYPE_PIXBUF_RENDERER, PixbufRendererClass))
#define IS_PIXBUF_RENDERER(obj)		(G_TYPE_CHECK_INSTANCE_TYPE((obj), TYPE_PIXBUF_RENDERER))
#define IS_PIXBUF_RENDERER_CLASS(klass)	(G_TYPE_CHECK_CLASS_TYPE((klass), TYPE_PIXBUF_RENDERER))
#define PIXBUF_RENDERER_GET_CLASS(obj)  (G_TYPE_INSTANCE_GET_CLASS((obj), TYPE_PIXBUF_RENDERER, PixbufRendererClass))

/**
 * @def PR_ALPHA_CHECK_SIZE
 * alpha channel checkerboard (same as gimp)
 */
#define PR_ALPHA_CHECK_SIZE 16

/**
 * @def PR_MIN_SCALE_SIZE
 * when scaling image to below this size, use nearest pixel for scaling
 * (below about 4, the other scale types become slow generating their conversion tables)
 */
#define PR_MIN_SCALE_SIZE 8

/**
 * @def PR_CACHE_SIZE_DEFAULT
 * default size of tile cache (MiB)
 */
#define PR_CACHE_SIZE_DEFAULT 8

/**
 * @def ROUND_UP
 * round A up to integer count of B
 */
#define ROUND_UP(A,B)   ((gint)(((A)+(B)-1)/(B))*(B))

/**
 * @def ROUND_DOWN
 * round A down to integer count of B
 */
#define ROUND_DOWN(A,B) ((gint)(((A))/(B))*(B))


enum OverlayRendererFlags {
	OVL_NORMAL 	= 0,
	OVL_RELATIVE 	= 1 << 0, /**< x,y coordinates are relative, negative values start bottom right */
	OVL_DEVICE_SCALE = 1 << 2, /**< pixbuf pixels are at the widget device scale */
	/* OVL_HIDE_ON_SCROLL = 1 << 1*/ /**< hide temporarily when scrolling (not yet implemented) */
};

enum PixbufRendererStereoMode {
	PR_STEREO_NONE             = 0,	  /**< do nothing */
	PR_STEREO_DUAL             = 1 << 0, /**< independent stereo buffers, for example nvidia opengl */
	PR_STEREO_FIXED            = 1 << 1,  /**< custom position */
	PR_STEREO_HORIZ            = 1 << 2,  /**< side by side */
	PR_STEREO_VERT             = 1 << 3,  /**< above below */
	PR_STEREO_RIGHT            = 1 << 4,  /**< render right buffer */
	PR_STEREO_ANAGLYPH_RC      = 1 << 5,  /**< anaglyph red-cyan */
	PR_STEREO_ANAGLYPH_GM      = 1 << 6,  /**< anaglyph green-magenta */
	PR_STEREO_ANAGLYPH_YB      = 1 << 7,  /**< anaglyph yellow-blue */
	PR_STEREO_ANAGLYPH_GRAY_RC = 1 << 8,  /**< anaglyph gray red-cyan*/
	PR_STEREO_ANAGLYPH_GRAY_GM = 1 << 9,  /**< anaglyph gray green-magenta */
	PR_STEREO_ANAGLYPH_GRAY_YB = 1 << 10, /**< anaglyph gray yellow-blue */
	PR_STEREO_ANAGLYPH_DB_RC   = 1 << 11, /**< anaglyph dubois red-cyan */
	PR_STEREO_ANAGLYPH_DB_GM   = 1 << 12, /**< anaglyph dubois green-magenta */
	PR_STEREO_ANAGLYPH_DB_YB   = 1 << 13, /**< anaglyph dubois yellow-blue */
	PR_STEREO_ANAGLYPH         = PR_STEREO_ANAGLYPH_RC |
	                             PR_STEREO_ANAGLYPH_GM |
	                             PR_STEREO_ANAGLYPH_YB |
	                             PR_STEREO_ANAGLYPH_GRAY_RC |
	                             PR_STEREO_ANAGLYPH_GRAY_GM |
	                             PR_STEREO_ANAGLYPH_GRAY_YB |
	                             PR_STEREO_ANAGLYPH_DB_RC |
	                             PR_STEREO_ANAGLYPH_DB_GM |
	                             PR_STEREO_ANAGLYPH_DB_YB, /**< anaglyph mask */

	PR_STEREO_MIRROR_LEFT      = 1 << 14, /**< mirror */
	PR_STEREO_FLIP_LEFT        = 1 << 15, /**< flip */

	PR_STEREO_MIRROR_RIGHT     = 1 << 16, /**< mirror */
	PR_STEREO_FLIP_RIGHT       = 1 << 17, /**< flip */

	PR_STEREO_MIRROR           = PR_STEREO_MIRROR_LEFT | PR_STEREO_MIRROR_RIGHT, /**< mirror mask*/
	PR_STEREO_FLIP             = PR_STEREO_FLIP_LEFT | PR_STEREO_FLIP_RIGHT, /**< flip mask*/
	PR_STEREO_SWAP             = 1 << 18,  /**< swap left and right buffers */
	PR_STEREO_TEMP_DISABLE     = 1 << 19,  /**< temporarily disable stereo mode if source image is not stereo */
	PR_STEREO_HALF             = 1 << 20
};

enum ScrollReset : guint {
	TOPLEFT  = 0,
	CENTER   = 1,
	NOCHANGE = 2,
	COUNT /**< Keep it last */
};

enum StereoPixbufData : gint {
	STEREO_PIXBUF_DEFAULT  = 0,
	STEREO_PIXBUF_SBS      = 1,
	STEREO_PIXBUF_CROSS    = 2,
	STEREO_PIXBUF_NONE     = 3
};

/** Private renderer dispatch table owned by PixbufRenderer.
 * Entries execute on the GTK main thread; snapshot() receives a borrowed
 * GtkSnapshot. free() tears down the backend and its pending render sources.
 * Callers must not retain the renderer pointer beyond that teardown.
 */
struct RendererFuncs
{
	void (*snapshot)(void *renderer, GtkSnapshot *snapshot);
	void (*area_changed)(void *renderer, GdkRectangle src); /**< pixbuf area changed */
	void (*invalidate_region)(void *renderer, GdkRectangle region);
	void (*scroll)(void *renderer, gint x_off, gint y_off); /**< scroll */
	void (*update_viewport)(void *renderer); /**< window / wiewport / border color has changed */
	void (*update_pixbuf)(void *renderer, gboolean lazy, gboolean preserve_frame); /**< pixbuf has changed */
	void (*update_zoom)(void *renderer, gboolean lazy); /**< zoom has changed */

	gint (*overlay_add)(void *renderer, GdkPixbuf *pixbuf, gint x, gint y, OverlayRendererFlags flags);
	void (*overlay_set)(void *renderer, gint id, GdkPixbuf *pixbuf, gint x, gint y);
	gboolean (*overlay_get)(void *renderer, gint id, GdkPixbuf **pixbuf, gint *x, gint *y);

	void (*stereo_set)(void *renderer, gint stereo_mode); /**< set stereo mode */

	void (*free)(void *renderer);
};

struct PixbufRenderer
{
	GtkDrawingArea drawing_area;

	gint image_width;	/**< image actual dimensions (pixels) */
	gint image_height;
	gint stereo_pixbuf_offset_right; /**< offset of the right part of the stereo image in pixbuf */
	gint stereo_pixbuf_offset_left; /**< offset of the left part of the stereo image in pixbuf */

	GdkPixbuf *pixbuf;

	gint window_width;	/**< allocated size of window (drawing area) */
	gint window_height;

	gint viewport_width;	/**< allocated size of viewport (same as window for normal mode, half of window for SBS mode) */
	gint viewport_height;

	gint x_offset;		/**< offset of image start (non-zero when viewport < window) */
	gint y_offset;

	GqPoint mouse; /**< coordinates of the mouse taken from GtkEvent */

	gint vis_width;		/**< dimensions of visible part of image */
	gint vis_height;

	gint width;		/**< size of scaled image (result) */
	gint height;

	gint x_scroll;		/**< scroll offset of image (into width, height to start drawing) */
	gint y_scroll;

	gdouble norm_center_x;	/**< coordinates of viewport center in the image, in range 0.0 - 1.0 */
	gdouble norm_center_y;  /**< these coordinates are used for ScrollReset::NOCHANGE and should be preserved over periods with NULL pixbuf */
	gint tile_cache_max;    /**< maximum MiB used for rendered image tiles */

	gdouble subpixel_x_scroll; /**< subpixel scroll alignment, used to prevent accumulation of rounding errors */
	gdouble subpixel_y_scroll;

	gdouble zoom_min;
	gdouble zoom_max;
	gdouble zoom;		/**< zoom we want (0 is auto) */
	gdouble scale;		/**< logical display pixels per image pixel (should never be 0) */

	gdouble aspect_ratio;   /**< screen pixel aspect ratio (2.0 for 3DTV SBS mode) */

	GdkInterpType zoom_quality;
	gboolean zoom_2pass;
	gboolean nearest_above_200;
	gboolean zoom_expand;
	gboolean allow_overscroll;

	ScrollReset scroll_reset;

	gboolean has_frame;

	GtkWidget *parent_window;	/**< resize parent_window when image dimensions change */

	gboolean window_fit;
	gboolean window_limit;
	gint window_limit_size;

	gboolean autofit_limit;
	gint autofit_limit_size;
	gint enlargement_limit_size;

	GdkRGBA color;

	/*< private >*/
	gboolean in_drag;
	gboolean click_pending;
	gint drag_last_x;
	gint drag_last_y;
	gint drag_moved;

	gboolean source_tiles_enabled;
	gint source_tiles_cache_size;

	GList *source_tiles;	/**< list of active source tiles */
	gint source_tile_width;
	gint source_tile_height;

	/** Fill the borrowed pixbuf for the requested rectangle and return TRUE when
	 * pixels are available. Runs synchronously on the main thread during tile
	 * requests or region updates; neither argument ownership nor GTK lifetime is transferred.
	 */
	using TileRequestFunc = std::function<gboolean(PixbufRenderer *, gint, gint, gint, gint, GdkPixbuf *)>;
	TileRequestFunc func_tile_request;
	/** Notify cache eviction with a borrowed tile pixbuf; do not unref it.
	 * This is not a universal destructor callback: clearing source tiles or
	 * destroying the renderer can free tiles without invoking this notification.
	 */
	using TileDisposeFunc = std::function<void(PixbufRenderer *, gint, gint, gint, gint, GdkPixbuf *)>;
	TileDisposeFunc func_tile_dispose;

	/** Process a tile on the main thread, possibly in an idle render pass.
	 * The pixbuf pointer addresses a renderer-owned reference. If replacing it,
	 * release the old reference and supply an owned replacement. Rectangle values
	 * identify the region to process. The pointer to the pixbuf slot is valid only
	 * during the call; reference the pixbuf to retain it separately, accounting
	 * for later pixel changes.
	 */
	using PostProcessFunc = std::function<void(PixbufRenderer *, GdkPixbuf **, gint, gint, gint, gint)>;
	PostProcessFunc func_post_process;
	gint post_process_slow;

	gboolean delay_flip;
	gboolean loading;
	gboolean complete;
	gboolean debug_updated; /**< debug only */

	guint scroller_id; /**< event source id */
	gint scroller_overlay;
	gint scroller_x;
	gint scroller_y;
	gint scroller_xpos;
	gint scroller_ypos;
	gint scroller_xinc;
	gint scroller_yinc;

	guint birdseye_hide_id;
	GdkPixbuf *birdseye_pixbuf;
	gint birdseye_overlay;
	gint birdseye_width;
	gint birdseye_height;
	gboolean birdseye_drag;
	gboolean loupe_enabled;
	gboolean slideshow_active;

	gint orientation;

	gint stereo_mode;

	StereoPixbufData stereo_data;
	gboolean stereo_temp_disable;
	GqSize stereo_fixed_size;
	GqPoint stereo_fixed_left;
	GqPoint stereo_fixed_right;

	RendererFuncs *renderer;
	RendererFuncs *renderer2;

	gboolean ignore_alpha;
};

struct GqMouseButtonEvent
{
	guint button;
	gdouble x;
	gdouble y;
	GdkModifierType state;
	guint press_count;
};

struct GqPointerMotionEvent
{
	gdouble x;
	gdouble y;
	gdouble dx;
	gdouble dy;
	GdkModifierType state;
};

struct PixbufRendererClass
{
	GtkDrawingAreaClass parent_class;

	void (*zoom)(PixbufRenderer *pr, gdouble zoom);
	void (*clicked)(PixbufRenderer *pr, GqMouseButtonEvent *event);
	void (*button_press)(PixbufRenderer *pr, GqMouseButtonEvent *event);
	void (*button_release)(PixbufRenderer *pr, GqMouseButtonEvent *event);

	void (*scroll_notify)(PixbufRenderer *pr);
	void (*update_pixel)(PixbufRenderer *pr);

	void (*render_complete)(PixbufRenderer *pr);
	void (*drag)(PixbufRenderer *pr, GqPointerMotionEvent *event);
};




GType pixbuf_renderer_get_type();

PixbufRenderer *pixbuf_renderer_new();

void pixbuf_renderer_set_parent(PixbufRenderer *pr, GtkWindow *window);

/**
 * @brief Set the displayed pixels and zoom
 * @param pr Renderer receiving the image
 * @param pixbuf Image pixels, or nullptr to clear the image; the renderer adds a reference
 * @param zoom Requested zoom level
 * @param preserve_frame Retain the previous rendered animation frame when dimensions match
 */
void pixbuf_renderer_set_pixbuf(PixbufRenderer *pr, GdkPixbuf *pixbuf, gdouble zoom, gboolean preserve_frame = FALSE);

void pixbuf_renderer_set_pixbuf_lazy(PixbufRenderer *pr, GdkPixbuf *pixbuf, gdouble zoom, gint orientation, StereoPixbufData stereo_data);


/** Borrow the displayed source pixels; the renderer retains its own reference.
 * Add a reference for independent lifetime, and account for progressive updates.
 */
GdkPixbuf *pixbuf_renderer_get_pixbuf(PixbufRenderer *pr);

void pixbuf_renderer_set_loupe(PixbufRenderer *pr, gboolean enabled);
/** @brief Return an owned, oriented and color-corrected copy of an image region.
 * @param pr Image renderer.
 * @param area Region in oriented image coordinates, entirely within the image.
 * @return Newly allocated pixbuf, or nullptr if the region is unavailable.
 */
GdkPixbuf *pixbuf_renderer_get_loupe_region(PixbufRenderer *pr, GdkRectangle area);

void pixbuf_renderer_set_orientation(PixbufRenderer *pr, gint orientation);

void pixbuf_renderer_set_stereo_data(PixbufRenderer *pr, StereoPixbufData stereo_data);

/** Copy a post-processing callback into the renderer; an empty function clears it.
 * Captured state must survive every queued render pass. Replacing or clearing the
 * callback releases that stored copy, but renderer copy/move operations may have
 * copied it elsewhere. Clear/rebind callbacks before freeing captured view state.
 * @see ownership_and_async
 */
void pixbuf_renderer_set_post_process_func(PixbufRenderer *pr, const PixbufRenderer::PostProcessFunc &func, gboolean slow);

/** Configure on-demand tiles and copy the request/eviction callbacks.
 * Callback captures must outlive the tile source, including deferred render
 * passes. Keep external source cleanup separate from tile eviction notifications.
 */
void pixbuf_renderer_set_tiles(PixbufRenderer *pr, gint width, gint height,
                               gint tile_width, gint tile_height, gint cache_size,
                               const PixbufRenderer::TileRequestFunc &func_request,
                               const PixbufRenderer::TileDisposeFunc &func_dispose,
                               gdouble zoom);
void pixbuf_renderer_set_tiles_size(PixbufRenderer *pr, gint width, gint height);
gint pixbuf_renderer_get_tiles(PixbufRenderer *pr);

void pixbuf_renderer_move(PixbufRenderer *pr, PixbufRenderer *source);
void pixbuf_renderer_copy(PixbufRenderer *pr, PixbufRenderer *source);

void pixbuf_renderer_area_changed(PixbufRenderer *pr, GdkRectangle area);

/* scrolling */

void pixbuf_renderer_scroll(PixbufRenderer *pr, gint x, gint y);
void pixbuf_renderer_scroll_to_point(PixbufRenderer *pr, gint x, gint y,
				     gdouble x_align, gdouble y_align);

void pixbuf_renderer_get_scroll_center(PixbufRenderer *pr, gdouble &x, gdouble &y);
void pixbuf_renderer_set_scroll_center(PixbufRenderer *pr, gdouble x, gdouble y);
/* zoom */

void pixbuf_renderer_zoom_adjust(PixbufRenderer *pr, gdouble increment);
void pixbuf_renderer_zoom_adjust_at_point(PixbufRenderer *pr, gdouble increment, gint x, gint y);

void pixbuf_renderer_set_nearest_above_200(PixbufRenderer *pr, gboolean enable);
void pixbuf_renderer_set_allow_overscroll(PixbufRenderer *pr, gboolean enable);
void pixbuf_renderer_zoom_set(PixbufRenderer *pr, gdouble zoom);
gdouble pixbuf_renderer_zoom_get(PixbufRenderer *pr);
/** Effective zoom in physical display pixels per image pixel, including auto-fit. */
gdouble pixbuf_renderer_zoom_get_scale(const PixbufRenderer *pr);
/** @return Physical display pixels per logical pixel on this renderer's surface. */
double pixbuf_renderer_get_display_scale(const PixbufRenderer *pr);

void pixbuf_renderer_zoom_set_limits(PixbufRenderer *pr, gdouble min, gdouble max);

/* sizes */

gboolean pixbuf_renderer_get_image_size(PixbufRenderer *pr, gint &width, gint &height);

gboolean pixbuf_renderer_get_visible_rect(PixbufRenderer *pr, GdkRectangle &rect);

void pixbuf_renderer_set_color(PixbufRenderer *pr, const GdkRGBA &color);

/* overlay */

gint pixbuf_renderer_overlay_add(PixbufRenderer *pr, GdkPixbuf *pixbuf, gint x, gint y,
				 OverlayRendererFlags flags);
void pixbuf_renderer_overlay_set(PixbufRenderer *pr, gint id, GdkPixbuf *pixbuf, gint x, gint y);
void pixbuf_renderer_overlay_remove(PixbufRenderer *pr, gint id);

gboolean pixbuf_renderer_get_mouse_position(PixbufRenderer *pr, GqPoint &pixel);

std::optional<GqColor> pixbuf_renderer_get_pixel_colors(PixbufRenderer *pr, GqPoint pixel);

void pixbuf_renderer_set_size_early(PixbufRenderer *pr, gint width, gint height);

/* stereo */
void pixbuf_renderer_stereo_set(PixbufRenderer *pr, gint stereo_mode);
void pixbuf_renderer_stereo_fixed_set(PixbufRenderer *pr, GqSize size, GqPoint left, GqPoint right);

/**
 * @struct SourceTile
 * protected - for renderer use only
 */
struct SourceTile
{
	gint x;
	gint y;
	GdkPixbuf *pixbuf;
	gboolean blank;
};


void pr_render_complete_signal(PixbufRenderer *pr);

/**
 * @brief Map a tile position through an EXIF orientation
 * @param orientation EXIF orientation value
 * @param tile_x Horizontal tile position
 * @param tile_y Vertical tile position
 * @param image_w Image width
 * @param image_h Image height
 * @param tile_w Tile width
 * @param tile_h Tile height
 * @param[out] res_x Mapped horizontal position
 * @param[out] res_y Mapped vertical position
 */
void pr_tile_coords_map_orientation(gint orientation,
                                    gdouble tile_x, gdouble tile_y,
                                    gdouble image_w, gdouble image_h,
                                    gdouble tile_w, gdouble tile_h,
                                    gdouble &res_x, gdouble &res_y);
/**
 * @brief Map a rectangle within a tile through an EXIF orientation
 * @param orientation EXIF orientation value
 * @param area Rectangle within the tile
 * @param tile_w Tile width
 * @param tile_h Tile height
 * @return Mapped rectangle
 */
GdkRectangle pr_tile_region_map_orientation(gint orientation,
                                            GdkRectangle area,
                                            gint tile_w, gint tile_h);
GdkRectangle pr_coords_map_orientation_reverse(gint orientation,
                                               GdkRectangle area,
                                               gint tile_w, gint tile_h);
void pr_scale_region(GdkRectangle &region, gdouble scale);

GList *pr_source_tile_compute_region(PixbufRenderer *pr, gint x, gint y, gint w, gint h, gboolean request);

void pr_create_anaglyph(guint mode, GdkPixbuf *pixbuf, GdkPixbuf *right, gint x, gint y, gint w, gint h);

void pixbuf_renderer_set_ignore_alpha(PixbufRenderer *pr, gint ignore_alpha);
/** @} */

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
