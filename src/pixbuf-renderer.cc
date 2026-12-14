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

#include "pixbuf-renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "geometry.h"
#include "main-defines.h"
#include "misc.h"
#include "options.h"
#include "renderer-tiles.h"
#include "ui-misc.h"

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

namespace
{

/* distance to drag mouse to disable image flip */
constexpr gint PR_DRAG_SCROLL_THRESHHOLD = 4;

/* increase pan rate when holding down shift */
constexpr gint PR_PAN_SHIFT_MULTIPLIER = 6;

constexpr gint PR_BIRDSEYE_MAX_WIDTH = 180;
constexpr gint PR_BIRDSEYE_MAX_HEIGHT = 120;
constexpr gint PR_BIRDSEYE_MARGIN = 12;
constexpr guint PR_BIRDSEYE_HIDE_DELAY = 1500;

} // namespace

/* default min and max zoom */
#define PR_ZOOM_MIN (-32.0)
#define PR_ZOOM_MAX 32.0

/* scroller config */
enum {
	PR_SCROLLER_UPDATES_PER_SEC = 30,
	PR_SCROLLER_DEAD_ZONE = 6
};

enum {
	SIGNAL_ZOOM = 0,
	SIGNAL_CLICKED,
	SIGNAL_BUTTON_PRESS,
	SIGNAL_BUTTON_RELEASE,
	SIGNAL_SCROLL_NOTIFY,
	SIGNAL_RENDER_COMPLETE,
	SIGNAL_DRAG,
	SIGNAL_UPDATE_PIXEL,
	SIGNAL_COUNT
};

enum {
	PROP_0,
	PROP_ZOOM_MIN,
	PROP_ZOOM_MAX,
	PROP_ZOOM_QUALITY,
	PROP_ZOOM_2PASS,
	PROP_ZOOM_EXPAND,
	PROP_SCROLL_RESET,
	PROP_DELAY_FLIP,
	PROP_LOADING,
	PROP_COMPLETE,
	PROP_CACHE_SIZE_DISPLAY,
	PROP_CACHE_SIZE_TILES,
	PROP_WINDOW_FIT,
	PROP_WINDOW_LIMIT,
	PROP_WINDOW_LIMIT_VALUE,
	PROP_AUTOFIT_LIMIT,
	PROP_AUTOFIT_LIMIT_VALUE,
	PROP_ENLARGEMENT_LIMIT_VALUE
};

enum PrZoomFlags {
	PR_ZOOM_NONE		= 0,
	PR_ZOOM_FORCE 		= 1 << 0,
	PR_ZOOM_NEW		= 1 << 1,
	PR_ZOOM_CENTER		= 1 << 2,
	PR_ZOOM_INVALIDATE	= 1 << 3,
	PR_ZOOM_LAZY		= 1 << 4  /* wait with redraw for pixbuf_renderer_area_changed */
};

static guint signals[SIGNAL_COUNT] = { 0 };



static void pixbuf_renderer_class_init(PixbufRendererClass *renderer_class);
static void pixbuf_renderer_init(PixbufRenderer *pr);
static void pixbuf_renderer_finalize(GObject *object);
static void pixbuf_renderer_set_property(GObject *object, guint prop_id,
					 const GValue *value, GParamSpec *pspec);
static void pixbuf_renderer_get_property(GObject *object, guint prop_id,
					 GValue *value, GParamSpec *pspec);
static void pr_scroller_timer_set(PixbufRenderer *pr, gboolean start);
static void pr_birdseye_hide(PixbufRenderer *pr);
static void pr_birdseye_show(PixbufRenderer *pr);


static void pr_source_tile_free_all(PixbufRenderer *pr);

static void pr_zoom_sync(PixbufRenderer *pr, gdouble zoom,
			 PrZoomFlags flags, gint px, gint py);

static void pr_signals_connect(PixbufRenderer *pr);
static void pr_resize_cb(GtkDrawingArea *area, gint width, gint height, gpointer data);
static void pr_display_scale_changed_cb(GObject *, GParamSpec *, gpointer data);
static void pr_realize_cb(GtkWidget *widget, gpointer data);
static void pr_unrealize_cb(GtkWidget *widget, gpointer data);
static void pr_stereo_temp_disable(PixbufRenderer *pr, gboolean disable);
static void pr_clicked_signal_button(PixbufRenderer *pr, guint button, gdouble x, gdouble y, GdkModifierType state, guint press_count);
static void pr_button_press_signal(PixbufRenderer *pr, guint button, gdouble x, gdouble y, GdkModifierType state, guint press_count);
static void pr_button_release_signal(PixbufRenderer *pr, guint button, gdouble x, gdouble y, GdkModifierType state, guint press_count);


/*
 *-------------------------------------------------------------------
 * Pixbuf Renderer object
 *-------------------------------------------------------------------
 */

static void pixbuf_renderer_class_init_wrapper(void *g_class, void *)
{
	pixbuf_renderer_class_init(static_cast<PixbufRendererClass *>(g_class));
}

static void pixbuf_renderer_init_wrapper(PixbufRenderer *pr, void *)
{
	pixbuf_renderer_init(pr);
}

GType pixbuf_renderer_get_type()
{
	static const GTypeInfo pixbuf_renderer_info = {
	    sizeof(PixbufRendererClass), /* class_size */
	    nullptr,		/* base_init */
	    nullptr,		/* base_finalize */
	    static_cast<GClassInitFunc>(pixbuf_renderer_class_init_wrapper),
	    nullptr,		/* class_finalize */
	    nullptr,		/* class_data */
	    sizeof(PixbufRenderer), /* instance_size */
	    0,		/* n_preallocs */
	    reinterpret_cast<GInstanceInitFunc>(pixbuf_renderer_init_wrapper), /* instance_init */
	    nullptr,		/* value_table */
	};
	static GType pixbuf_renderer_type = g_type_register_static(GTK_TYPE_DRAWING_AREA, "PixbufRenderer", // NOTRANSLATE: GObject type or property metadata.
	                                                           &pixbuf_renderer_info, static_cast<GTypeFlags>(0));

	return pixbuf_renderer_type;
}

GdkPixbuf *pixbuf_renderer_get_loupe_region(PixbufRenderer *pr, GdkRectangle area)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), nullptr);
	if (!pr->pixbuf || pr->source_tiles_enabled || pr->stereo_mode ||
	    area.x < 0 || area.y < 0 || area.width <= 0 || area.height <= 0 ||
	    area.width > pr->image_width || area.height > pr->image_height ||
	    area.x > pr->image_width - area.width || area.y > pr->image_height - area.height)
		{
		return nullptr;
		}

	const auto source = pr_tile_region_map_orientation(pr->orientation, area, pr->image_width, pr->image_height);
	g_autoptr(GdkPixbuf) region = gdk_pixbuf_new_subpixbuf(pr->pixbuf, source.x, source.y, source.width, source.height);
	g_autoptr(GdkPixbuf) copy = gdk_pixbuf_copy(region);
	g_autofree gchar *orientation = g_strdup_printf("%d", pr->orientation);
	gdk_pixbuf_remove_option(copy, "orientation");
	gdk_pixbuf_set_option(copy, "orientation", orientation);
	g_autoptr(GdkPixbuf) result = gdk_pixbuf_apply_embedded_orientation(copy);
	if (pr->func_post_process)
		{
		pr->func_post_process(pr, &result, 0, 0, area.width, area.height);
		}
	return g_steal_pointer(&result);
}

void pixbuf_renderer_set_loupe(PixbufRenderer *pr, gboolean enabled)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));
	pr->loupe_enabled = enabled;
	gtk_widget_queue_draw(GTK_WIDGET(pr));
}

static void pr_loupe_snapshot(PixbufRenderer *pr, GtkSnapshot *snapshot)
{
	if (!pr->loupe_enabled || pr->mouse.x < 0 || pr->mouse.y < 0) return;
	GqPoint pixel;
	if (!pixbuf_renderer_get_mouse_position(pr, pixel) || pixel.x < 0 || pixel.y < 0) return;

	// Copy only the small source region, never the fitted preview or the entire image.
	const gint size = std::min({240, pr->window_width - 8, pr->window_height - 8});
	if (size < 32) return;
	const double magnification = 2.0 / pixbuf_renderer_get_display_scale(pr);
	const gint width = std::min(static_cast<gint>(size / magnification), pr->image_width);
	const gint height = std::min(static_cast<gint>(size / magnification), pr->image_height);
	const GdkRectangle area{std::clamp(pixel.x - width / 2, 0, pr->image_width - width),
	                        std::clamp(pixel.y - height / 2, 0, pr->image_height - height), width, height};
	g_autoptr(GdkPixbuf) region = pixbuf_renderer_get_loupe_region(pr, area);
	if (!region) return;

	const gint lens_width = width * magnification;
	const gint lens_height = height * magnification;
	const gint x = std::clamp(pr->mouse.x + lens_width + 24 < pr->window_width ? pr->mouse.x + 24 : pr->mouse.x - lens_width - 24,
	                          4, pr->window_width - lens_width - 4);
	const gint y = std::clamp(pr->mouse.y + lens_height + 24 < pr->window_height ? pr->mouse.y + 24 : pr->mouse.y - lens_height - 24,
	                          4, pr->window_height - lens_height - 4);
	graphene_rect_t border;
	graphene_rect_init(&border, x - 2, y - 2, lens_width + 4, lens_height + 4);
	const GdkRGBA black{0, 0, 0, 1};
	const GdkRGBA white{1, 1, 1, 1};
	gtk_snapshot_append_color(snapshot, &black, &border);
	graphene_rect_init(&border, x - 1, y - 1, lens_width + 2, lens_height + 2);
	gtk_snapshot_append_color(snapshot, &white, &border);
	graphene_rect_t bounds;
	graphene_rect_init(&bounds, x, y, lens_width, lens_height);
	// Composite transparent pixels over a solid background.
	gtk_snapshot_append_color(snapshot, &black, &bounds);
	g_autoptr(GdkTexture) texture = pixbuf_to_texture(region);
	gtk_snapshot_append_texture(snapshot, texture, &bounds);
}

static void pixbuf_renderer_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
	auto *pr = PIXBUF_RENDERER(widget);
	graphene_rect_t bounds;
	graphene_rect_init(&bounds, 0, 0, gtk_widget_get_width(widget), gtk_widget_get_height(widget));
	gtk_snapshot_push_clip(snapshot, &bounds);
	if (pr->renderer) pr->renderer->snapshot(pr->renderer, snapshot);
	if (pr->renderer2) pr->renderer2->snapshot(pr->renderer2, snapshot);
	pr_loupe_snapshot(pr, snapshot);
	gtk_snapshot_pop(snapshot);
}

static void pixbuf_renderer_class_init(PixbufRendererClass *renderer_class)
{
	GObjectClass *gobject_class = G_OBJECT_CLASS(renderer_class);

	GTK_WIDGET_CLASS(renderer_class)->snapshot = pixbuf_renderer_snapshot;

	gobject_class->set_property = pixbuf_renderer_set_property;
	gobject_class->get_property = pixbuf_renderer_get_property;

	gobject_class->finalize = pixbuf_renderer_finalize;

	g_object_class_install_property(gobject_class,
					PROP_ZOOM_MIN,
					g_param_spec_double("zoom_min",
							    "Zoom minimum", // NOTRANSLATE: GObject type or property metadata.
							    nullptr,
							    -1000.0,
							    1000.0,
							    PR_ZOOM_MIN,
							    static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_ZOOM_MAX,
					g_param_spec_double("zoom_max",
							    "Zoom maximum", // NOTRANSLATE: GObject type or property metadata.
							    nullptr,
							    -1000.0,
							    1000.0,
							    PR_ZOOM_MIN,
							    static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_ZOOM_QUALITY,
					g_param_spec_uint("zoom_quality",
							  "Zoom quality", // NOTRANSLATE: GObject type or property metadata.
							  nullptr,
							  GDK_INTERP_NEAREST,
							  GDK_INTERP_BILINEAR,
							  GDK_INTERP_BILINEAR,
							  static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_ZOOM_2PASS,
					g_param_spec_boolean("zoom_2pass",
							     "2 pass zoom",
							     nullptr,
							     TRUE,
							     static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_ZOOM_EXPAND,
					g_param_spec_boolean("zoom_expand",
							     "Expand image in autozoom.", // NOTRANSLATE: GObject type or property metadata.
							     nullptr,
							     FALSE,
							     static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));
	g_object_class_install_property(gobject_class,
	                                PROP_SCROLL_RESET,
	                                g_param_spec_uint("scroll_reset",
	                                                  "New image scroll reset", // NOTRANSLATE: GObject type or property metadata.
	                                                  nullptr,
	                                                  ScrollReset::TOPLEFT,
	                                                  ScrollReset::NOCHANGE,
	                                                  ScrollReset::TOPLEFT,
	                                                  static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_DELAY_FLIP,
					g_param_spec_boolean("delay_flip",
							     "Delay image update", // NOTRANSLATE: GObject type or property metadata.
							     nullptr,
							     FALSE,
							     static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_LOADING,
					g_param_spec_boolean("loading",
							     "Image actively loading", // NOTRANSLATE: GObject type or property metadata.
							     nullptr,
							     FALSE,
							     static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_COMPLETE,
					g_param_spec_boolean("complete",
							     "Image rendering complete", // NOTRANSLATE: GObject type or property metadata.
							     nullptr,
							     FALSE,
							     static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_CACHE_SIZE_DISPLAY,
					g_param_spec_uint("cache_display",
							  "Display cache size MiB", // NOTRANSLATE: GObject type or property metadata.
							  nullptr,
							  0,
							  1024,
							  PR_CACHE_SIZE_DEFAULT,
							  static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_CACHE_SIZE_TILES,
					g_param_spec_uint("cache_tiles",
							  "Tile cache count", // NOTRANSLATE: GObject type or property metadata.
							  "Number of tiles to retain in memory at any one time.", // NOTRANSLATE: GObject type or property metadata.
							  0,
							  256,
							  PR_CACHE_SIZE_DEFAULT,
							  static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_WINDOW_FIT,
					g_param_spec_boolean("window_fit",
							     "Fit window to image size", // NOTRANSLATE: GObject type or property metadata.
							     nullptr,
							     FALSE,
							     static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_WINDOW_LIMIT,
					g_param_spec_boolean("window_limit",
							     "Limit size of parent window", // NOTRANSLATE: GObject type or property metadata.
							     nullptr,
							     FALSE,
							     static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_WINDOW_LIMIT_VALUE,
					g_param_spec_uint("window_limit_value",
							  "Size limit of parent window", // NOTRANSLATE: GObject type or property metadata.
							  nullptr,
							  10,
							  150,
							  100,
							  static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_AUTOFIT_LIMIT,
					g_param_spec_boolean("autofit_limit",
							     "Limit size of image when autofitting", // NOTRANSLATE: GObject type or property metadata.
							     nullptr,
							     FALSE,
							     static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_AUTOFIT_LIMIT_VALUE,
					g_param_spec_uint("autofit_limit_value",
							  "Size limit of image when autofitting", // NOTRANSLATE: GObject type or property metadata.
							  nullptr,
							  10,
							  150,
							  100,
							  static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	g_object_class_install_property(gobject_class,
					PROP_ENLARGEMENT_LIMIT_VALUE,
					g_param_spec_uint("enlargement_limit_value",
							  "Size increase limit of image when autofitting", // NOTRANSLATE: GObject type or property metadata.
							  nullptr,
							  100,
							  999,
							  500,
							  static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_WRITABLE)));

	signals[SIGNAL_ZOOM] =
		g_signal_new("zoom",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(PixbufRendererClass, zoom),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__DOUBLE,
			     G_TYPE_NONE, 1,
			     G_TYPE_DOUBLE);

	signals[SIGNAL_CLICKED] =
		g_signal_new("clicked",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(PixbufRendererClass, clicked),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__POINTER,
			     G_TYPE_NONE, 1,
			     G_TYPE_POINTER);

	signals[SIGNAL_BUTTON_PRESS] =
		g_signal_new("button-press",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(PixbufRendererClass, button_press),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__POINTER,
			     G_TYPE_NONE, 1,
			     G_TYPE_POINTER);

	signals[SIGNAL_BUTTON_RELEASE] =
		g_signal_new("button-release",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(PixbufRendererClass, button_release),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__POINTER,
			     G_TYPE_NONE, 1,
			     G_TYPE_POINTER);

	signals[SIGNAL_SCROLL_NOTIFY] =
		g_signal_new("scroll-notify",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(PixbufRendererClass, scroll_notify),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__VOID,
			     G_TYPE_NONE, 0);

	signals[SIGNAL_RENDER_COMPLETE] =
		g_signal_new("render-complete",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(PixbufRendererClass, render_complete),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__VOID,
			     G_TYPE_NONE, 0);

	signals[SIGNAL_DRAG] =
		g_signal_new("drag",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(PixbufRendererClass, drag),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__POINTER,
			     G_TYPE_NONE, 1,
			     G_TYPE_POINTER);

	signals[SIGNAL_UPDATE_PIXEL] =
		g_signal_new("update-pixel",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(PixbufRendererClass, update_pixel),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__VOID,
			     G_TYPE_NONE, 0);
}

static RendererFuncs *pr_backend_renderer_new(PixbufRenderer *pr)
{
	return renderer_tiles_new(pr);
}


static void pixbuf_renderer_init(PixbufRenderer *pr)
{
	GtkWidget *box;

	box = GTK_WIDGET(pr);

	pr->zoom_min = PR_ZOOM_MIN;
	pr->zoom_max = PR_ZOOM_MAX;
	pr->zoom_quality = GDK_INTERP_BILINEAR;
	pr->zoom_2pass = FALSE;

	pr->zoom = 1.0;
	pr->scale = 1.0;
	pr->aspect_ratio = 1.0;
	pr->tile_cache_max = PR_CACHE_SIZE_DEFAULT;

	pr->scroll_reset = ScrollReset::TOPLEFT;

	pr->scroller_id = 0;
	pr->scroller_overlay = -1;
	pr->birdseye_hide_id = 0;
	pr->birdseye_pixbuf = nullptr;
	pr->birdseye_overlay = -1;
	pr->birdseye_drag = FALSE;

	pr->mouse = { -1, -1 };

	pr->source_tiles_enabled = FALSE;
	pr->source_tiles = nullptr;

	pr->orientation = 1;

	pr->norm_center_x = 0.5;
	pr->norm_center_y = 0.5;

	pr->stereo_mode = PR_STEREO_NONE;

	pr->color.red =0;
	pr->color.green =0;
	pr->color.blue =0;

	pr->renderer = pr_backend_renderer_new(pr);

	pr->renderer2 = nullptr;

	g_signal_connect(box, "resize", G_CALLBACK(pr_resize_cb), pr);
	g_signal_connect(box, "realize", G_CALLBACK(pr_realize_cb), pr);
	g_signal_connect(box, "unrealize", G_CALLBACK(pr_unrealize_cb), pr);

	pr_signals_connect(pr);
}

static void pixbuf_renderer_finalize(GObject *object)
{
	PixbufRenderer *pr;

	pr = PIXBUF_RENDERER(object);

	// Remove overlays while their renderers are still alive.
	pr_birdseye_hide(pr);

	pr->renderer->free(pr->renderer);
	if (pr->renderer2) pr->renderer2->free(pr->renderer2);

	if (pr->pixbuf) g_object_unref(pr->pixbuf);

	pr_scroller_timer_set(pr, FALSE);

	pr_source_tile_free_all(pr);
}

PixbufRenderer *pixbuf_renderer_new()
{
	return static_cast<PixbufRenderer *>(g_object_new(TYPE_PIXBUF_RENDERER, nullptr));
}

static void pixbuf_renderer_set_property(GObject *object, guint prop_id,
					 const GValue *value, GParamSpec *pspec)
{
	PixbufRenderer *pr;

	pr = PIXBUF_RENDERER(object);

	switch (prop_id)
		{
		case PROP_ZOOM_MIN:
			pr->zoom_min = g_value_get_double(value);
			break;
		case PROP_ZOOM_MAX:
			pr->zoom_max = g_value_get_double(value);
			break;
		case PROP_ZOOM_QUALITY:
			pr->zoom_quality = static_cast<GdkInterpType>(g_value_get_uint(value));
			break;
		case PROP_ZOOM_2PASS:
			pr->zoom_2pass = g_value_get_boolean(value);
			break;
		case PROP_ZOOM_EXPAND:
			pr->zoom_expand = g_value_get_boolean(value);
			break;
		case PROP_SCROLL_RESET:
			pr->scroll_reset = static_cast<ScrollReset>(g_value_get_uint(value));
			break;
		case PROP_DELAY_FLIP:
			pr->delay_flip = g_value_get_boolean(value);
			break;
		case PROP_LOADING:
			pr->loading = g_value_get_boolean(value);
			break;
		case PROP_COMPLETE:
			pr->complete = g_value_get_boolean(value);
			break;
		case PROP_CACHE_SIZE_DISPLAY:
			pr->tile_cache_max = g_value_get_uint(value);
			break;
		case PROP_CACHE_SIZE_TILES:
			pr->source_tiles_cache_size = g_value_get_uint(value);
			break;
		case PROP_WINDOW_FIT:
			pr->window_fit = g_value_get_boolean(value);
			break;
		case PROP_WINDOW_LIMIT:
			pr->window_limit = g_value_get_boolean(value);
			break;
		case PROP_WINDOW_LIMIT_VALUE:
			pr->window_limit_size = g_value_get_uint(value);
			break;
		case PROP_AUTOFIT_LIMIT:
			pr->autofit_limit = g_value_get_boolean(value);
			break;
		case PROP_AUTOFIT_LIMIT_VALUE:
			pr->autofit_limit_size = g_value_get_uint(value);
			break;
		case PROP_ENLARGEMENT_LIMIT_VALUE:
			pr->enlargement_limit_size = g_value_get_uint(value);
			break;
		default:
			G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
			break;
		}
}

static void pixbuf_renderer_get_property(GObject *object, guint prop_id,
					 GValue *value, GParamSpec *pspec)
{
	PixbufRenderer *pr;

	pr = PIXBUF_RENDERER(object);

	switch (prop_id)
		{
		case PROP_ZOOM_MIN:
			g_value_set_double(value, pr->zoom_min);
			break;
		case PROP_ZOOM_MAX:
			g_value_set_double(value, pr->zoom_max);
			break;
		case PROP_ZOOM_QUALITY:
			g_value_set_uint(value, pr->zoom_quality);
			break;
		case PROP_ZOOM_2PASS:
			g_value_set_boolean(value, pr->zoom_2pass);
			break;
		case PROP_ZOOM_EXPAND:
			g_value_set_boolean(value, pr->zoom_expand);
			break;
		case PROP_SCROLL_RESET:
			g_value_set_uint(value, pr->scroll_reset);
			break;
		case PROP_DELAY_FLIP:
			g_value_set_boolean(value, pr->delay_flip);
			break;
		case PROP_LOADING:
			g_value_set_boolean(value, pr->loading);
			break;
		case PROP_COMPLETE:
			g_value_set_boolean(value, pr->complete);
			break;
		case PROP_CACHE_SIZE_DISPLAY:
			g_value_set_uint(value, pr->tile_cache_max);
			break;
		case PROP_CACHE_SIZE_TILES:
			g_value_set_uint(value, pr->source_tiles_cache_size);
			break;
		case PROP_WINDOW_FIT:
			g_value_set_boolean(value, pr->window_fit);
			break;
		case PROP_WINDOW_LIMIT:
			g_value_set_boolean(value, pr->window_limit);
			break;
		case PROP_WINDOW_LIMIT_VALUE:
			g_value_set_uint(value, pr->window_limit_size);
			break;
		case PROP_AUTOFIT_LIMIT:
			g_value_set_boolean(value, pr->autofit_limit);
			break;
		case PROP_AUTOFIT_LIMIT_VALUE:
			g_value_set_uint(value, pr->autofit_limit_size);
			break;
		case PROP_ENLARGEMENT_LIMIT_VALUE:
			g_value_set_uint(value, pr->enlargement_limit_size);
			break;
		default:
			G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
			break;
		}
}


/*
 *-------------------------------------------------------------------
 * misc utilities
 *-------------------------------------------------------------------
 */

static gboolean pr_parent_window_sizable(PixbufRenderer *pr)
{
	if (!pr->parent_window) return FALSE;
	if (!pr->window_fit) return FALSE;

	GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(pr));
	if (!GTK_IS_WINDOW(root)) return FALSE;

	GtkRoot *parent_root = gtk_widget_get_root(pr->parent_window);
	if (!GTK_IS_WINDOW(parent_root)) return FALSE;

	if (gtk_window_is_maximized(GTK_WINDOW(parent_root))) return FALSE;

	return TRUE;
}

static void pr_get_monitor_size(PixbufRenderer *pr, gint *width, gint *height)
{
	GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(pr));
	GdkMonitor *monitor = nullptr;

	if (pr->parent_window)
		{
		if (auto *native = gtk_widget_get_native(pr->parent_window))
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

static gboolean pr_parent_window_resize(PixbufRenderer *pr, gint w, gint h)
{
	if (!pr_parent_window_sizable(pr)) return FALSE;

	if (pr->window_limit)
		{
		gint sw;
		gint sh;
		pr_get_monitor_size(pr, &sw, &sh);

		sw = sw * pr->window_limit_size / 100;
		sh = sh * pr->window_limit_size / 100;

		w = std::min(w, sw);
		h = std::min(h, sh);
		}

	auto *widget = GTK_WIDGET(pr);

	const gint widget_width = gtk_widget_get_width(widget);
	const gint widget_height = gtk_widget_get_height(widget);
	const gint parent_width = gtk_widget_get_width(pr->parent_window);
	const gint parent_height = gtk_widget_get_height(pr->parent_window);

	w += parent_width - widget_width;
	h += parent_height - widget_height;

	if (w == parent_width && h == parent_height)
		{
		return FALSE;
		}

	gtk_window_set_default_size(GTK_WINDOW(pr->parent_window), w, h);

	return TRUE;
}

void pixbuf_renderer_set_parent(PixbufRenderer *pr, GtkWindow *window)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));
	g_return_if_fail(window == nullptr || GTK_IS_WINDOW(window));

	pr->parent_window = GTK_WIDGET(window);
}

static void pixbuf_renderer_invalidate_region(PixbufRenderer *pr, GdkRectangle region)
{
	pr->renderer->invalidate_region(pr->renderer, region);
	if (pr->renderer2) pr->renderer2->invalidate_region(pr->renderer2, region);
}

static void pixbuf_renderer_update_viewport(PixbufRenderer *pr)
{
	pr->renderer->update_viewport(pr->renderer);
	if (pr->renderer2) pr->renderer2->update_viewport(pr->renderer2);
}

static void pixbuf_renderer_update_pixbuf(PixbufRenderer *pr, gboolean lazy, gboolean preserve_frame = FALSE)
{
	pr->renderer->update_pixbuf(pr->renderer, lazy, preserve_frame);
	if (pr->renderer2) pr->renderer2->update_pixbuf(pr->renderer2, lazy, preserve_frame);
}

static void pixbuf_renderer_update_zoom(PixbufRenderer *pr, gboolean lazy)
{
	pr->renderer->update_zoom(pr->renderer, lazy);
	if (pr->renderer2) pr->renderer2->update_zoom(pr->renderer2, lazy);
}

static void pr_birdseye_hide(PixbufRenderer *pr)
{
	g_clear_handle_id(&pr->birdseye_hide_id, g_source_remove);
	g_clear_object(&pr->birdseye_pixbuf);
	if (pr->birdseye_overlay != -1)
		{
		pixbuf_renderer_overlay_remove(pr, pr->birdseye_overlay);
		pr->birdseye_overlay = -1;
		}
	pr->birdseye_drag = FALSE;
}

static gboolean pr_birdseye_hide_cb(gpointer data)
{
	auto pr = static_cast<PixbufRenderer *>(data);
	pr->birdseye_hide_id = 0;
	if (!pr->birdseye_drag) pr_birdseye_hide(pr);
	return G_SOURCE_REMOVE;
}

static void pr_birdseye_show(PixbufRenderer *pr)
{
	if (!options->show_birdseye || !pr->pixbuf || pr->image_width <= 0 || pr->image_height <= 0 ||
	    (pr->width <= pr->vis_width && pr->height <= pr->vis_height))
		{
		pr_birdseye_hide(pr);
		return;
		}

	gdouble scale = std::min(static_cast<gdouble>(PR_BIRDSEYE_MAX_WIDTH) / pr->image_width,
	                         static_cast<gdouble>(PR_BIRDSEYE_MAX_HEIGHT) / pr->image_height);
	pr->birdseye_width = std::max(1, static_cast<gint>(pr->image_width * scale));
	pr->birdseye_height = std::max(1, static_cast<gint>(pr->image_height * scale));

	// Reuse the scaled image while panning; only the viewport outline changes.
	if (!pr->birdseye_pixbuf)
		{
		g_autoptr(GdkPixbuf) oriented = pixbuf_apply_orientation(pr->pixbuf, pr->orientation);
		pr->birdseye_pixbuf = gdk_pixbuf_scale_simple(oriented ? oriented : pr->pixbuf,
		                                           pr->birdseye_width, pr->birdseye_height,
		                                           GDK_INTERP_BILINEAR);
		}
	if (!pr->birdseye_pixbuf) return;

	g_autoptr(GdkPixbuf) overview = gdk_pixbuf_copy(pr->birdseye_pixbuf);
	if (!overview) return;

	GdkRectangle visible;
	pixbuf_renderer_get_visible_rect(pr, visible);
	const gint x = std::clamp(static_cast<gint>(visible.x * scale), 0, pr->birdseye_width - 1);
	const gint y = std::clamp(static_cast<gint>(visible.y * scale), 0, pr->birdseye_height - 1);
	const gint width = std::clamp(static_cast<gint>(visible.width * scale), 2, pr->birdseye_width - x);
	const gint height = std::clamp(static_cast<gint>(visible.height * scale), 2, pr->birdseye_height - y);
	pixbuf_set_rect(overview, x, y, width, height, {255, 255, 255, 255}, 2, 2, 2, 2);
	pixbuf_set_rect(overview, 0, 0, pr->birdseye_width, pr->birdseye_height,
	                {0, 0, 0, 255}, 1, 1, 1, 1);

	if (pr->birdseye_overlay == -1)
		{
		pr->birdseye_overlay = pixbuf_renderer_overlay_add(pr, overview,
		                                                     -pr->birdseye_width - PR_BIRDSEYE_MARGIN,
		                                                     PR_BIRDSEYE_MARGIN, OVL_RELATIVE);
		}
	else
		{
		pixbuf_renderer_overlay_set(pr, pr->birdseye_overlay, overview,
		                            -pr->birdseye_width - PR_BIRDSEYE_MARGIN, PR_BIRDSEYE_MARGIN);
		}

	g_clear_handle_id(&pr->birdseye_hide_id, g_source_remove);
	pr->birdseye_hide_id = g_timeout_add(PR_BIRDSEYE_HIDE_DELAY, pr_birdseye_hide_cb, pr);
}

static gboolean pr_birdseye_contains(const PixbufRenderer *pr, gdouble x, gdouble y)
{
	const gint left = pr->viewport_width - pr->birdseye_width - PR_BIRDSEYE_MARGIN;
	return pr->birdseye_overlay != -1 && x >= left && x < left + pr->birdseye_width &&
	       y >= PR_BIRDSEYE_MARGIN && y < PR_BIRDSEYE_MARGIN + pr->birdseye_height;
}

static void pr_birdseye_scroll_to(PixbufRenderer *pr, gdouble x, gdouble y)
{
	const gint left = pr->viewport_width - pr->birdseye_width - PR_BIRDSEYE_MARGIN;
	const gdouble center_x = std::clamp((x - left) / pr->birdseye_width, 0.0, 1.0);
	const gdouble center_y = std::clamp((y - PR_BIRDSEYE_MARGIN) / pr->birdseye_height, 0.0, 1.0);
	pixbuf_renderer_set_scroll_center(pr, center_x, center_y);
}


/*
 *-------------------------------------------------------------------
 * overlays
 *-------------------------------------------------------------------
 */


gint pixbuf_renderer_overlay_add(PixbufRenderer *pr, GdkPixbuf *pixbuf, gint x, gint y,
				 OverlayRendererFlags flags)
{
	/* let's assume both renderers returns the same value */
	if (pr->renderer2) pr->renderer2->overlay_add(pr->renderer2, pixbuf, x, y, flags);
	return pr->renderer->overlay_add(pr->renderer, pixbuf, x, y, flags);
}

void pixbuf_renderer_overlay_set(PixbufRenderer *pr, gint id, GdkPixbuf *pixbuf, gint x, gint y)
{
	pr->renderer->overlay_set(pr->renderer, id, pixbuf, x, y);
	if (pr->renderer2) pr->renderer2->overlay_set(pr->renderer2, id, pixbuf, x, y);
}

static gboolean pixbuf_renderer_overlay_get(PixbufRenderer *pr, gint id, GdkPixbuf **pixbuf, gint *x, gint *y)
{
	if (pr->renderer2) pr->renderer2->overlay_get(pr->renderer2, id, pixbuf, x, y);
	return pr->renderer->overlay_get(pr->renderer, id, pixbuf, x, y);
}

void pixbuf_renderer_overlay_remove(PixbufRenderer *pr, gint id)
{
	pixbuf_renderer_overlay_set(pr, id, nullptr, 0, 0);
}

/*
 *-------------------------------------------------------------------
 * scroller overlay
 *-------------------------------------------------------------------
 */


static gboolean pr_scroller_update_cb(gpointer data)
{
	auto pr = static_cast<PixbufRenderer *>(data);
	gint x;
	gint y;
	gint xinc;
	gint yinc;

	/* this was a simple scroll by difference between scroller and mouse position,
	 * but all this math results in a smoother result and accounts for a dead zone.
	 */

	if (abs(pr->scroller_xpos - pr->scroller_x) < PR_SCROLLER_DEAD_ZONE)
		{
		x = 0;
		}
	else
		{
		gint shift = PR_SCROLLER_DEAD_ZONE / 2 * PR_SCROLLER_UPDATES_PER_SEC;
		x = (pr->scroller_xpos - pr->scroller_x) / 2 * PR_SCROLLER_UPDATES_PER_SEC;
		x += (x > 0) ? -shift : shift;
		}

	if (abs(pr->scroller_ypos - pr->scroller_y) < PR_SCROLLER_DEAD_ZONE)
		{
		y = 0;
		}
	else
		{
		gint shift = PR_SCROLLER_DEAD_ZONE / 2 * PR_SCROLLER_UPDATES_PER_SEC;
		y = (pr->scroller_ypos - pr->scroller_y) / 2 * PR_SCROLLER_UPDATES_PER_SEC;
		y += (y > 0) ? -shift : shift;
		}

	if (abs(x) < PR_SCROLLER_DEAD_ZONE * PR_SCROLLER_UPDATES_PER_SEC)
		{
		xinc = x;
		}
	else
		{
		xinc = pr->scroller_xinc;

		if (x >= 0)
			{
			xinc = std::clamp(xinc, 0, x);
			if (x > xinc) xinc = std::min(xinc + (x / PR_SCROLLER_UPDATES_PER_SEC), x);
			}
		else
			{
			xinc = std::clamp(xinc, x, 0);
			if (x < xinc) xinc = std::max(xinc + (x / PR_SCROLLER_UPDATES_PER_SEC), x);
			}
		}

	if (abs(y) < PR_SCROLLER_DEAD_ZONE * PR_SCROLLER_UPDATES_PER_SEC)
		{
		yinc = y;
		}
	else
		{
		yinc = pr->scroller_yinc;

		if (y >= 0)
			{
			yinc = std::clamp(yinc, 0, y);
			if (y > yinc) yinc = std::min(yinc + (y / PR_SCROLLER_UPDATES_PER_SEC), y);
			}
		else
			{
			yinc = std::clamp(yinc, y, 0);
			if (y < yinc) yinc = std::max(yinc + (y / PR_SCROLLER_UPDATES_PER_SEC), y);
			}
		}

	pr->scroller_xinc = xinc;
	pr->scroller_yinc = yinc;

	xinc = xinc / PR_SCROLLER_UPDATES_PER_SEC;
	yinc = yinc / PR_SCROLLER_UPDATES_PER_SEC;

	pixbuf_renderer_scroll(pr, xinc, yinc);

	return G_SOURCE_CONTINUE;
}

static void pr_scroller_timer_set(PixbufRenderer *pr, gboolean start)
{
	g_clear_handle_id(&pr->scroller_id, g_source_remove);

	if (start)
		{
		pr->scroller_id = g_timeout_add(1000 / PR_SCROLLER_UPDATES_PER_SEC,
						pr_scroller_update_cb, pr);
		}
}

static void pr_scroller_start(PixbufRenderer *pr, gint x, gint y)
{
	if (pr->scroller_overlay == -1)
		{
		GdkPixbuf *pixbuf;
		gint w;
		gint h;

#ifdef GQ_BUILD
		pixbuf = gdk_pixbuf_new_from_resource(GQ_RESOURCE_PATH_ICONS "/" PIXBUF_INLINE_SCROLLER ".svg", nullptr);
#else
		pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 32, 32);
		gdk_pixbuf_fill(pixbuf, 0x000000ff);
#endif
		w = gdk_pixbuf_get_width(pixbuf);
		h = gdk_pixbuf_get_height(pixbuf);

		pr->scroller_overlay = pixbuf_renderer_overlay_add(pr, pixbuf, x - (w / 2), y - (h / 2), OVL_NORMAL);
		g_object_unref(pixbuf);
		}

	pr->scroller_x = x;
	pr->scroller_y = y;
	pr->scroller_xpos = x;
	pr->scroller_ypos = y;

	pr_scroller_timer_set(pr, TRUE);
}

static void pr_scroller_stop(PixbufRenderer *pr)
{
	if (!pr->scroller_id) return;

	pixbuf_renderer_overlay_remove(pr, pr->scroller_overlay);
	pr->scroller_overlay = -1;

	pr_scroller_timer_set(pr, FALSE);
}

/*
 *-------------------------------------------------------------------
 * borders
 *-------------------------------------------------------------------
 */

/**
 * @brief Background color
 */
void pixbuf_renderer_set_color(PixbufRenderer *pr, const GdkRGBA &color)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	pr->color = color;

	pixbuf_renderer_update_viewport(pr);
}

/*
 *-------------------------------------------------------------------
 * source tiles
 *-------------------------------------------------------------------
 */

static void pr_source_tile_free(SourceTile *st)
{
	if (!st) return;

	if (st->pixbuf) g_object_unref(st->pixbuf);
	g_free(st);
}

static void pr_source_tile_free_all(PixbufRenderer *pr)
{
	g_list_free_full(pr->source_tiles, reinterpret_cast<GDestroyNotify>(pr_source_tile_free));
	pr->source_tiles = nullptr;
}

static void pr_source_tile_unset(PixbufRenderer *pr)
{
	pr_source_tile_free_all(pr);
	pr->source_tiles_enabled = FALSE;
}

static gboolean pr_source_tile_visible(PixbufRenderer *pr, SourceTile *st)
{
	gint x1;
	gint y1;
	gint x2;
	gint y2;

	if (!st) return FALSE;

	x1 = pr->x_scroll;
	y1 = pr->y_scroll;
	x2 = pr->x_scroll + pr->vis_width;
	y2 = pr->y_scroll + pr->vis_height;

	return static_cast<gdouble>(st->x) * pr->scale <= static_cast<gdouble>(x2) &&
		 static_cast<gdouble>(st->x + pr->source_tile_width) * pr->scale >= static_cast<gdouble>(x1) &&
		 static_cast<gdouble>(st->y) * pr->scale <= static_cast<gdouble>(y2) &&
		 static_cast<gdouble>(st->y + pr->source_tile_height) * pr->scale >= static_cast<gdouble>(y1);
}

static SourceTile *pr_source_tile_new(PixbufRenderer *pr, gint x, gint y)
{
	SourceTile *st = nullptr;
	gint count;

	g_return_val_if_fail(pr->source_tile_width >= 1 && pr->source_tile_height >= 1, NULL);

	pr->source_tiles_cache_size = std::max(pr->source_tiles_cache_size, 4);

	count = g_list_length(pr->source_tiles);
	if (count >= pr->source_tiles_cache_size)
		{
		GList *work;

		work = g_list_last(pr->source_tiles);
		while (work && count >= pr->source_tiles_cache_size)
			{
			SourceTile *needle;

			needle = static_cast<SourceTile *>(work->data);
			work = work->prev;

			if (!pr_source_tile_visible(pr, needle))
				{
				pr->source_tiles = g_list_remove(pr->source_tiles, needle);

				if (pr->func_tile_dispose)
					{
					pr->func_tile_dispose(pr, needle->x, needle->y,
					                      pr->source_tile_width, pr->source_tile_height,
					                      needle->pixbuf);
					}

				if (!st)
					{
					st = needle;
					}
				else
					{
					pr_source_tile_free(needle);
					}

				count--;
				}
			}
		}

	if (!st)
		{
		st = g_new0(SourceTile, 1);
		st->pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8,
					    pr->source_tile_width, pr->source_tile_height);
		}

	st->x = ROUND_DOWN(x, pr->source_tile_width);
	st->y = ROUND_DOWN(y, pr->source_tile_height);
	st->blank = TRUE;

	pr->source_tiles = g_list_prepend(pr->source_tiles, st);

	return st;
}

static SourceTile *pr_source_tile_request(PixbufRenderer *pr, gint x, gint y)
{
	SourceTile *st;

	st = pr_source_tile_new(pr, x, y);
	if (!st) return nullptr;

	if (pr->func_tile_request &&
	    pr->func_tile_request(pr, st->x, st->y,
	                          pr->source_tile_width, pr->source_tile_height, st->pixbuf))
		{
		st->blank = FALSE;
		}

	GdkRectangle rect{st->x, st->y, pr->source_tile_width, pr->source_tile_height};
	pr_scale_region(rect, pr->scale);

	pixbuf_renderer_invalidate_region(pr, rect);
	return st;
}

static SourceTile *pr_source_tile_find(PixbufRenderer *pr, gint x, gint y)
{
	GList *work;

	work = pr->source_tiles;
	while (work)
		{
		auto st = static_cast<SourceTile *>(work->data);

		if (x >= st->x && x < st->x + pr->source_tile_width &&
		    y >= st->y && y < st->y + pr->source_tile_height)
			{
			if (work != pr->source_tiles)
				{
				pr->source_tiles = g_list_remove_link(pr->source_tiles, work);
				pr->source_tiles = g_list_concat(work, pr->source_tiles);
				}
			return st;
			}

		work = work->next;
		}

	return nullptr;
}

GList *pr_source_tile_compute_region(PixbufRenderer *pr, gint x, gint y, gint w, gint h, gboolean request)
{
	gint x1;
	gint y1;
	GList *list = nullptr;
	gint sx;
	gint sy;

	x = std::max(x, 0);
	y = std::max(y, 0);
	w = std::min(w, pr->image_width);
	h = std::min(h, pr->image_height);

	sx = ROUND_DOWN(x, pr->source_tile_width);
	sy = ROUND_DOWN(y, pr->source_tile_height);

	for (x1 = sx; x1 < x + w; x1+= pr->source_tile_width)
		{
		for (y1 = sy; y1 < y + h; y1 += pr->source_tile_height)
			{
			SourceTile *st;

			st = pr_source_tile_find(pr, x1, y1);
			if (!st && request) st = pr_source_tile_request(pr, x1, y1);

			if (st) list = g_list_prepend(list, st);
			}
		}

	return g_list_reverse(list);
}

static void pr_source_tile_changed(PixbufRenderer *pr, GdkRectangle request_rect)
{
	if (request_rect.width < 1 || request_rect.height < 1) return;

	GdkRectangle st_rect{0, 0, pr->source_tile_width, pr->source_tile_height};
	GdkRectangle r;

	for (GList *work = pr->source_tiles; work; work = work->next)
		{
		auto *st = static_cast<SourceTile *>(work->data);

		st_rect.x = st->x;
		st_rect.y = st->y;

		if (gdk_rectangle_intersect(&st_rect, &request_rect, &r))
			{
			GdkPixbuf *pixbuf;

			pixbuf = gdk_pixbuf_new_subpixbuf(st->pixbuf, r.x - st->x, r.y - st->y, r.width, r.height);
			if (pr->func_tile_request &&
			    pr->func_tile_request(pr, r.x, r.y, r.width, r.height, pixbuf))
				{
				pr_scale_region(r, pr->scale);

				pixbuf_renderer_invalidate_region(pr, r);
				}
			g_object_unref(pixbuf);
			}
		}
}

/**
 * @brief Display an on-request array of pixbuf tiles
 */
void pixbuf_renderer_set_tiles(PixbufRenderer *pr, gint width, gint height,
                               gint tile_width, gint tile_height, gint cache_size,
                               const PixbufRenderer::TileRequestFunc &func_request,
                               const PixbufRenderer::TileDisposeFunc &func_dispose,
                               gdouble zoom)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));
	g_return_if_fail(tile_width >= 32 && tile_height >= 32);
	g_return_if_fail(width >= 32 && height > 32);
	g_return_if_fail(func_request != nullptr);

	if (pr->pixbuf) g_object_unref(pr->pixbuf);
	pr->pixbuf = nullptr;

	pr_source_tile_unset(pr);

	pr->source_tiles_enabled = TRUE;
	pr->source_tiles_cache_size = std::max(cache_size, 4);
	pr->source_tile_width = tile_width;
	pr->source_tile_height = tile_height;

	pr->image_width = width;
	pr->image_height = height;

	pr->func_tile_request = func_request;
	pr->func_tile_dispose = func_dispose;

	pr_stereo_temp_disable(pr, TRUE);
	pr_zoom_sync(pr, zoom, static_cast<PrZoomFlags>(PR_ZOOM_FORCE | PR_ZOOM_NEW), 0, 0);
}

void pixbuf_renderer_set_tiles_size(PixbufRenderer *pr, gint width, gint height)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));
	g_return_if_fail(width >= 32 && height > 32);

	if (!pr->source_tiles_enabled) return;
	if (pr->image_width == width && pr->image_height == height) return;

	pr->image_width = width;
	pr->image_height = height;

	pr_zoom_sync(pr, pr->zoom, PR_ZOOM_FORCE, 0, 0);
}

gint pixbuf_renderer_get_tiles(PixbufRenderer *pr)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), FALSE);

	return pr->source_tiles_enabled;
}

static gdouble pr_zoom_adjust(const PixbufRenderer *pr, gdouble increment)
{
	gdouble zoom = pr->zoom;

	if (zoom == 0.0)
		{
		const gdouble scale = pixbuf_renderer_zoom_get_scale(pr);
		if (scale < 1.0)
			{
			zoom = 0.0 - (1.0 / scale);
			}
		else
			{
			zoom = scale;
			}
		}

	if (options->image.zoom_style == ZOOM_GEOMETRIC)
		{
		if (increment < 0.0)
			{
			if (zoom >= 1.0)
				{
				if (zoom / -(increment - 1.0) < 1.0)
					{
					zoom = 1.0 / (zoom / (increment - 1.0));
					}
				else
					{
					zoom = zoom / -(increment - 1.0) ;
					}
				}
			else
				{
				zoom = zoom * -(increment - 1.0);
				}
			}
		else
			{
			if (zoom <= -1.0 )
				{
				if (zoom / (increment + 1.0) > -1.0)
					{
					zoom = -(1.0 / (zoom / (increment + 1.0)));
					}
				else
					{
					zoom = zoom / (increment + 1.0) ;
					}
				}
			else
				{
				zoom = zoom * (increment + 1.0);
				}
			}
		}
	else
		{
		if (increment < 0.0)
			{
			if (zoom >= 1.0 && zoom + increment < 1.0)
				{
				zoom = zoom + increment - 2.0;
				}
			else
				{
				zoom = zoom + increment;
				}
			}
		else
			{
			if (zoom <= -1.0 && zoom + increment > -1.0)
				{
				zoom = zoom + increment + 2.0;
				}
			else
				{
				zoom = zoom + increment;
				}
			}
		}

	return zoom;
}


/*
 *-------------------------------------------------------------------
 * signal emission
 *-------------------------------------------------------------------
 */

static void pr_update_signal(PixbufRenderer *pr)
{
	DEBUG_LOG(DebugCategory::RENDER, 4, "pixbuf renderer updated - started drawing %p, img: %dx%d", (void *)pr, pr->image_width, pr->image_height); // NOTRANSLATE: Diagnostic message.
	pr->debug_updated = TRUE;
}

static void pr_zoom_signal(PixbufRenderer *pr)
{
	pr_birdseye_show(pr);
	g_signal_emit(pr, signals[SIGNAL_ZOOM], 0, pr->zoom);
}

static GqMouseButtonEvent pr_button_event_new(guint button, gdouble x, gdouble y, GdkModifierType state, guint press_count)
{
	return {button, x, y, state, press_count};
}

static void pr_clicked_signal_button(PixbufRenderer *pr, guint button, gdouble x, gdouble y, GdkModifierType state, guint press_count)
{
	GqMouseButtonEvent event = pr_button_event_new(button, x, y, state, press_count);
	g_signal_emit(pr, signals[SIGNAL_CLICKED], 0, &event);
}

static void pr_button_press_signal(PixbufRenderer *pr, guint button, gdouble x, gdouble y, GdkModifierType state, guint press_count)
{
	GqMouseButtonEvent event = pr_button_event_new(button, x, y, state, press_count);
	g_signal_emit(pr, signals[SIGNAL_BUTTON_PRESS], 0, &event);
}

static void pr_button_release_signal(PixbufRenderer *pr, guint button, gdouble x, gdouble y, GdkModifierType state, guint press_count)
{
	GqMouseButtonEvent event = pr_button_event_new(button, x, y, state, press_count);
	g_signal_emit(pr, signals[SIGNAL_BUTTON_RELEASE], 0, &event);
}

static void pr_scroll_notify_signal(PixbufRenderer *pr)
{
	pr_birdseye_show(pr);
	g_signal_emit(pr, signals[SIGNAL_SCROLL_NOTIFY], 0);
}

void pr_render_complete_signal(PixbufRenderer *pr)
{
	if (!pr->complete)
		{
		g_signal_emit(pr, signals[SIGNAL_RENDER_COMPLETE], 0);
		g_object_set(pr, "complete", TRUE, NULL);
		}
	if (pr->debug_updated)
		{
		DEBUG_LOG(DebugCategory::RENDER, 4, "pixbuf renderer done %p", (void *)pr); // NOTRANSLATE: Diagnostic message.
		pr->debug_updated = FALSE;
		}
}

static void pr_drag_signal(PixbufRenderer *pr, const GqPointerMotionEvent *event)
{
	g_signal_emit(pr, signals[SIGNAL_DRAG], 0, event);
}

static void pr_update_pixel_signal(PixbufRenderer *pr)
{
	g_signal_emit(pr, signals[SIGNAL_UPDATE_PIXEL], 0);
}

/*
 *-------------------------------------------------------------------
 * sync and clamp
 *-------------------------------------------------------------------
 */


void pr_tile_coords_map_orientation(gint orientation,
                                    gdouble tile_x, gdouble tile_y, /* coordinates of the tile */
                                    gdouble image_w, gdouble image_h,
                                    gdouble tile_w, gdouble tile_h,
                                    gdouble &res_x, gdouble &res_y)
{
	res_x = tile_x;
	res_y = tile_y;
	switch (orientation)
		{
		case EXIF_ORIENTATION_TOP_LEFT:
			/* normal -- nothing to do */
			break;
		case EXIF_ORIENTATION_TOP_RIGHT:
			/* mirrored */
			res_x = image_w - tile_x - tile_w;
			break;
		case EXIF_ORIENTATION_BOTTOM_RIGHT:
			/* upside down */
			res_x = image_w - tile_x - tile_w;
			res_y = image_h - tile_y - tile_h;
			break;
		case EXIF_ORIENTATION_BOTTOM_LEFT:
			/* flipped */
			res_y = image_h - tile_y - tile_h;
			break;
		case EXIF_ORIENTATION_LEFT_TOP:
			res_x = tile_y;
			res_y = tile_x;
			break;
		case EXIF_ORIENTATION_RIGHT_TOP:
			/* rotated -90 (270) */
			res_x = tile_y;
			res_y = image_w - tile_x - tile_w;
			break;
		case EXIF_ORIENTATION_RIGHT_BOTTOM:
			res_x = image_h - tile_y - tile_h;
			res_y = image_w - tile_x - tile_w;
			break;
		case EXIF_ORIENTATION_LEFT_BOTTOM:
			/* rotated 90 */
			res_x = image_h - tile_y - tile_h;
			res_y = tile_x;
			break;
		default:
			/* The other values are out of range */
			break;
		}
}

GdkRectangle pr_tile_region_map_orientation(gint orientation,
                                            GdkRectangle area, /* coordinates of the area inside tile */
                                            gint tile_w, gint tile_h)
{
	GdkRectangle res = area;

	switch (orientation)
		{
		case EXIF_ORIENTATION_TOP_LEFT:
			/* normal -- nothing to do */
			break;
		case EXIF_ORIENTATION_TOP_RIGHT:
			/* mirrored */
			res.x = tile_w - area.x - area.width;
			break;
		case EXIF_ORIENTATION_BOTTOM_RIGHT:
			/* upside down */
			res.x = tile_w - area.x - area.width;
			res.y = tile_h - area.y - area.height;
			break;
		case EXIF_ORIENTATION_BOTTOM_LEFT:
			/* flipped */
			res.y = tile_h - area.y - area.height;
			break;
		case EXIF_ORIENTATION_LEFT_TOP:
			res.x = area.y;
			res.y = area.x;
			res.width = area.height;
			res.height = area.width;
			break;
		case EXIF_ORIENTATION_RIGHT_TOP:
			/* rotated -90 (270) */
			res.x = area.y;
			res.y = tile_w - area.x - area.width;
			res.width = area.height;
			res.height = area.width;
			break;
		case EXIF_ORIENTATION_RIGHT_BOTTOM:
			res.x = tile_h - area.y - area.height;
			res.y = tile_w - area.x - area.width;
			res.width = area.height;
			res.height = area.width;
			break;
		case EXIF_ORIENTATION_LEFT_BOTTOM:
			/* rotated 90 */
			res.x = tile_h - area.y - area.height;
			res.y = area.x;
			res.width = area.height;
			res.height = area.width;
			break;
		default:
			/* The other values are out of range */
			break;
		}

	return res;
}

GdkRectangle pr_coords_map_orientation_reverse(gint orientation,
                                               GdkRectangle area,
                                               gint tile_w, gint tile_h)
{
	GdkRectangle res = area;

	switch (orientation)
		{
		case EXIF_ORIENTATION_TOP_LEFT:
			/* normal -- nothing to do */
			break;
		case EXIF_ORIENTATION_TOP_RIGHT:
			/* mirrored */
			res.x = tile_w - area.x - area.width;
			break;
		case EXIF_ORIENTATION_BOTTOM_RIGHT:
			/* upside down */
			res.x = tile_w - area.x - area.width;
			res.y = tile_h - area.y - area.height;
			break;
		case EXIF_ORIENTATION_BOTTOM_LEFT:
			/* flipped */
			res.y = tile_h - area.y - area.height;
			break;
		case EXIF_ORIENTATION_LEFT_TOP:
			res.x = area.y;
			res.y = area.x;
			res.width = area.height;
			res.height = area.width;
			break;
		case EXIF_ORIENTATION_RIGHT_TOP:
			/* rotated -90 (270) */
			res.x = tile_w - area.y - area.height;
			res.y = area.x;
			res.width = area.height;
			res.height = area.width;
			break;
		case EXIF_ORIENTATION_RIGHT_BOTTOM:
			res.x = tile_w - area.y - area.height;
			res.y = tile_h - area.x - area.width;
			res.width = area.height;
			res.height = area.width;
			break;
		case EXIF_ORIENTATION_LEFT_BOTTOM:
			/* rotated 90 */
			res.x = area.y;
			res.y = tile_h - area.x - area.width;
			res.width = area.height;
			res.height = area.width;
			break;
		default:
			/* The other values are out of range */
			break;
		}

	return res;
}

void pr_scale_region(GdkRectangle &region, gdouble scale)
{
	region.x *= scale;
	region.y *= scale;
	region.width *= scale;
	region.height *= scale;
}



static void pixbuf_renderer_sync_scroll_center(PixbufRenderer *pr)
{
	gint src_x;
	gint src_y;
	if (!pr->width || !pr->height) return;

	/*
	 * Update norm_center if the image can be panned in this viewport.
	 * With this condition the stored center survives also a temporary display
	 * of the "broken image" icon.
	*/

	if (pr->allow_overscroll || pr->width > pr->viewport_width)
		{
		src_x = pr->x_scroll + (pr->vis_width / 2);
		pr->norm_center_x = static_cast<gdouble>(src_x) / pr->width;
		}

	if (pr->allow_overscroll || pr->height > pr->viewport_height)
		{
		src_y = pr->y_scroll + (pr->vis_height / 2);
		pr->norm_center_y = static_cast<gdouble>(src_y) / pr->height;
		}
}


static gboolean pr_scroll_clamp(PixbufRenderer *pr)
{
	gint old_xs;
	gint old_ys;

	if (pr->zoom == 0.0 && !pr->allow_overscroll)
		{
		pr->x_scroll = 0;
		pr->y_scroll = 0;

		return FALSE;
		}

	old_xs = pr->x_scroll;
	old_ys = pr->y_scroll;

	if (pr->allow_overscroll)
		{
		pr->x_scroll = std::clamp(pr->x_scroll, -(pr->viewport_width / 2), pr->width - (pr->viewport_width / 2));
		pr->y_scroll = std::clamp(pr->y_scroll, -(pr->viewport_height / 2), pr->height - (pr->viewport_height / 2));
		pixbuf_renderer_sync_scroll_center(pr);
		return (old_xs != pr->x_scroll || old_ys != pr->y_scroll);
		}

	if (pr->x_offset > 0)
		{
		pr->x_scroll = 0;
		}
	else
		{
		pr->x_scroll = std::clamp(pr->x_scroll, 0, pr->width - pr->vis_width);
		}

	if (pr->y_offset > 0)
		{
		pr->y_scroll = 0;
		}
	else
		{
		pr->y_scroll = std::clamp(pr->y_scroll, 0, pr->height - pr->vis_height);
		}

	pixbuf_renderer_sync_scroll_center(pr);

	return (old_xs != pr->x_scroll || old_ys != pr->y_scroll);
}

static gboolean pr_size_clamp(PixbufRenderer *pr)
{
	gint old_vw;
	gint old_vh;

	old_vw = pr->vis_width;
	old_vh = pr->vis_height;

	if (!pr->allow_overscroll && pr->width < pr->viewport_width)
		{
		pr->vis_width = pr->width;
		pr->x_offset = (pr->viewport_width - pr->width) / 2;
		}
	else
		{
		pr->vis_width = pr->viewport_width;
		pr->x_offset = 0;
		}

	if (!pr->allow_overscroll && pr->height < pr->viewport_height)
		{
		pr->vis_height = pr->height;
		pr->y_offset = (pr->viewport_height - pr->height) / 2;
		}
	else
		{
		pr->vis_height = pr->viewport_height;
		pr->y_offset = 0;
		}

	pixbuf_renderer_sync_scroll_center(pr);

	return (old_vw != pr->vis_width || old_vh != pr->vis_height);
}

double pixbuf_renderer_get_display_scale(const PixbufRenderer *pr)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), 1.0);

	GtkNative *native = gtk_widget_get_native(GTK_WIDGET(pr));
	GdkSurface *surface = native ? gtk_native_get_surface(native) : nullptr;
	return surface ? gdk_surface_get_scale(surface) : gtk_widget_get_scale_factor(GTK_WIDGET(pr));
}

static gboolean pr_zoom_clamp(PixbufRenderer *pr, gdouble zoom,
			      PrZoomFlags flags)
{
	gint w;
	gint h;
	gdouble scale;
	gboolean force = !!(flags & PR_ZOOM_FORCE);
	gboolean new_z = !!(flags & PR_ZOOM_NEW);

	zoom = std::clamp(zoom, pr->zoom_min, pr->zoom_max);

	if (pr->zoom == zoom && !force) return FALSE;

	w = pr->image_width;
	h = pr->image_height;

	if (zoom == 0.0 && !pr->pixbuf)
		{
		scale = 1.0;
		}
	else if (zoom == 0.0)
		{
		gint max_w;
		gint max_h;
		gboolean sizeable;

		sizeable = (new_z && pr_parent_window_sizable(pr));

		if (sizeable)
			{
			pr_get_monitor_size(pr, &max_w, &max_h);

			if (pr->window_limit)
				{
				max_w = max_w * pr->window_limit_size / 100;
				max_h = max_h * pr->window_limit_size / 100;
				}
			}
		else
			{
			max_w = pr->viewport_width;
			max_h = pr->viewport_height;
			}

		if ((pr->zoom_expand && !sizeable) || w > max_w || h > max_h)
			{
			if (static_cast<gdouble>(max_w) / w > static_cast<gdouble>(max_h) / h / pr->aspect_ratio)
				{
				scale = static_cast<gdouble>(max_h) / h / pr->aspect_ratio;
				h = max_h;
				w = (w * scale) + 0.5;
				w = std::min(w, max_w);
				}
			else
				{
				scale = static_cast<gdouble>(max_w) / w;
				w = max_w;
				h = (h * scale * pr->aspect_ratio) + 0.5;
				h = std::min(h, max_h);
				}

			if (pr->autofit_limit)
				{
				gdouble factor = static_cast<gdouble>(pr->autofit_limit_size) / 100;
				w = (w * factor) + 0.5;
				h = (h * factor) + 0.5;
				scale = scale * factor;
				}

			if (pr->zoom_expand)
				{
				gdouble factor = static_cast<gdouble>(pr->enlargement_limit_size) / 100;
				if (scale > factor)
					{
					w = w * factor / scale;
					h = h * factor / scale;
					scale = factor;
					}
				}

			w = std::max(w, 1);
			h = std::max(h, 1);
			}
		else
			{
			scale = 1.0;
			}
		}
	else if (zoom > 0.0) /* zoom orig, in */
		{
		scale = zoom / pixbuf_renderer_get_display_scale(pr);
		w = std::max(1, static_cast<int>(w * scale));
		h = std::max(1, static_cast<int>(h * scale * pr->aspect_ratio));
		}
	else /* zoom out */
		{
		scale = 1.0 / ((0.0 - zoom) * pixbuf_renderer_get_display_scale(pr));
		w = std::max(1, static_cast<int>(w * scale));
		h = std::max(1, static_cast<int>(h * scale * pr->aspect_ratio));
		}

	if (zoom == 0.0)
		{
		const double limit = (pr->zoom_expand ? pr->enlargement_limit_size / 100.0 : 1.0) / pixbuf_renderer_get_display_scale(pr);
		if (scale > limit)
			{
			scale = limit;
			w = std::max(1, static_cast<int>(pr->image_width * scale));
			h = std::max(1, static_cast<int>(pr->image_height * scale * pr->aspect_ratio));
			}
		}

	pr->zoom = zoom;
	pr->width = w;
	pr->height = h;
	pr->scale = scale;

	return TRUE;
}

static void pr_zoom_sync(PixbufRenderer *pr, gdouble zoom,
			 PrZoomFlags flags, gint px, gint py)
{
	gdouble old_scale;
	gint old_cx;
	gint old_cy;
	gboolean center_point = !!(flags & PR_ZOOM_CENTER);
	gboolean force = !!(flags & PR_ZOOM_FORCE);
	gboolean new_z = !!(flags & PR_ZOOM_NEW);
	gboolean lazy = !!(flags & PR_ZOOM_LAZY);
	PrZoomFlags clamp_flags = flags;
	gdouble old_center_x = pr->norm_center_x;
	gdouble old_center_y = pr->norm_center_y;

	old_scale = pr->scale;
	if (center_point)
		{
		px = std::clamp(px, 0, pr->width);
		py = std::clamp(py, 0, pr->height);
		old_cx = pr->x_scroll + (px - pr->x_offset);
		old_cy = pr->y_scroll + (py - pr->y_offset);
		}
	else
		{
		px = py = 0;
		old_cx = pr->x_scroll + (pr->vis_width / 2);
		old_cy = pr->y_scroll + (pr->vis_height / 2);
		}

	if (force) clamp_flags = static_cast<PrZoomFlags>(clamp_flags | PR_ZOOM_INVALIDATE);
	if (!pr_zoom_clamp(pr, zoom, clamp_flags)) return;

	(void) pr_size_clamp(pr);
	(void) pr_parent_window_resize(pr, pr->width, pr->height);

/* NOLINT(bugprone-integer-division) is required due to
 * https://github.com/BestImageViewer/geeqie/issues/1588
 * The reason is not known.
 */
	bool keep_center = false;
	gint target_x_scroll = 0;
	gint target_y_scroll = 0;

	if (force && new_z)
		{
		switch (pr->scroll_reset)
			{
			case ScrollReset::NOCHANGE:
				/* maintain old scroll position */
				target_x_scroll = std::lround((old_center_x * pr->width) - (pr->vis_width / 2.0));
				target_y_scroll = std::lround((old_center_y * pr->height) - (pr->vis_height / 2.0));
				pr->x_scroll = target_x_scroll;
				pr->y_scroll = target_y_scroll;
				keep_center = true;
				break;
			case ScrollReset::CENTER:
				/* center new image */
				pr->x_scroll = (static_cast<gdouble>(pr->image_width) / 2 * pr->scale) - (pr->vis_width / 2); // NOLINT(bugprone-integer-division)
				pr->y_scroll = (static_cast<gdouble>(pr->image_height) / 2 * pr->scale * pr->aspect_ratio) - (pr->vis_height / 2); // NOLINT(bugprone-integer-division)
				break;
			case ScrollReset::TOPLEFT:
			default:
				/* reset to upper left */
				pr->x_scroll = 0;
				pr->y_scroll = 0;
				break;
			}
		}
	else
		{
		/* user zoom does not force, so keep visible center point */
		if (center_point)
			{
			pr->x_scroll = (old_cx / old_scale * pr->scale) - (px - pr->x_offset);
			pr->y_scroll = (old_cy / old_scale * pr->scale * pr->aspect_ratio) - (py - pr->y_offset);
			}
		else
			{
			pr->x_scroll = (old_cx / old_scale * pr->scale) - (pr->vis_width / 2); // NOLINT(bugprone-integer-division)
			pr->y_scroll = (old_cy / old_scale * pr->scale * pr->aspect_ratio) - (pr->vis_height / 2); // NOLINT(bugprone-integer-division)
			}
		}

	pr_scroll_clamp(pr);

	/*
	 * The scroll offset is an integer, so recomputing the center from it
	 * loses a fraction of a pixel on every image change. Keep the exact
	 * previous center unless clamping moved the scroll position.
	 */
	if (keep_center)
		{
		if (pr->x_scroll == target_x_scroll) pr->norm_center_x = old_center_x;
		if (pr->y_scroll == target_y_scroll) pr->norm_center_y = old_center_y;
		}

	pixbuf_renderer_update_zoom(pr, lazy);

	pr_scroll_notify_signal(pr);
	pr_zoom_signal(pr);
	pr_update_signal(pr);
}

void pixbuf_renderer_set_nearest_above_200(PixbufRenderer *pr, gboolean enable)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	if (pr->nearest_above_200 == enable) return;
	pr->nearest_above_200 = enable;
	pr_zoom_sync(pr, pr->zoom, PR_ZOOM_FORCE, 0, 0);
}

/**
 * @brief Allow image edges to be panned to the viewport center
 */
void pixbuf_renderer_set_allow_overscroll(PixbufRenderer *pr, gboolean enable)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	if (pr->allow_overscroll == enable) return;
	pr->allow_overscroll = enable;
	pr_zoom_sync(pr, pr->zoom, PR_ZOOM_FORCE, 0, 0);
	pixbuf_renderer_update_viewport(pr);
}

static void pr_size_sync(PixbufRenderer *pr, gint new_width, gint new_height)
{
	gboolean zoom_changed = FALSE;
	const gdouble center_x = pr->norm_center_x;
	const gdouble center_y = pr->norm_center_y;

	gint new_viewport_width = new_width;
	gint new_viewport_height = new_height;

	if (!pr->stereo_temp_disable)
		{
		if (pr->stereo_mode & PR_STEREO_HORIZ)
			{
			new_viewport_width = new_width / 2;
			}
		else if (pr->stereo_mode & PR_STEREO_VERT)
			{
			new_viewport_height = new_height / 2;
			}
		else if (pr->stereo_mode & PR_STEREO_FIXED)
			{
			new_viewport_width = pr->stereo_fixed_size.width;
			new_viewport_height = pr->stereo_fixed_size.height;
			}
		}

	if (pr->window_width == new_width && pr->window_height == new_height &&
	    pr->viewport_width == new_viewport_width && pr->viewport_height == new_viewport_height) return;

	pr->window_width = new_width;
	pr->window_height = new_height;
	pr->viewport_width = new_viewport_width;
	pr->viewport_height = new_viewport_height;

	if (pr->zoom == 0.0)
		{
		gdouble old_scale = pr->scale;
		pr_zoom_clamp(pr, 0.0, PR_ZOOM_FORCE);
		zoom_changed = (old_scale != pr->scale);
		}

	pr_size_clamp(pr);
	// The fullscreen renderer receives its image before its first allocation.
	// Preserve the image center when the final viewport dimensions arrive.
	if (pr->zoom != 0.0 || pr->allow_overscroll)
		{
		pr->x_scroll = (center_x * pr->width) - (pr->vis_width / 2.0);
		pr->y_scroll = (center_y * pr->height) - (pr->vis_height / 2.0);
		}
	pr_scroll_clamp(pr);

	if (zoom_changed)
		{
		pixbuf_renderer_update_zoom(pr, FALSE);
		}

	pixbuf_renderer_update_viewport(pr);

	/* ensure scroller remains visible */
	if (pr->scroller_overlay != -1)
		{
		gboolean update = FALSE;

		if (pr->scroller_x > new_width)
			{
			pr->scroller_x = new_width;
			pr->scroller_xpos = new_width;
			update = TRUE;
			}
		if (pr->scroller_y > new_height)
			{
			pr->scroller_y = new_height;
			pr->scroller_ypos = new_height;
			update = TRUE;
			}

		if (update)
			{
			GdkPixbuf *pixbuf;

			if (pixbuf_renderer_overlay_get(pr, pr->scroller_overlay, &pixbuf, nullptr, nullptr))
				{
				gint w;
				gint h;

				w = gdk_pixbuf_get_width(pixbuf);
				h = gdk_pixbuf_get_height(pixbuf);
				pixbuf_renderer_overlay_set(pr, pr->scroller_overlay, pixbuf,
							    pr->scroller_x - (w / 2), pr->scroller_y - (h / 2));
				}
			}
		}

	pr_scroll_notify_signal(pr);
	if (zoom_changed) pr_zoom_signal(pr);
	pr_update_signal(pr);
}

static void pr_resize_cb(GtkDrawingArea *, gint width, gint height, gpointer data)
{
	auto pr = static_cast<PixbufRenderer *>(data);

	pr_size_sync(pr, width, height);
}

static void pr_display_scale_changed_cb(GObject *, GParamSpec *, gpointer data)
{
	auto *pr = static_cast<PixbufRenderer *>(data);
	pr_zoom_sync(pr, pr->zoom, PR_ZOOM_FORCE, 0, 0);
}

static void pr_realize_cb(GtkWidget *widget, gpointer data)
{
	GtkNative *native = gtk_widget_get_native(widget);
	GdkSurface *surface = native ? gtk_native_get_surface(native) : nullptr;
	if (surface) g_signal_connect_object(surface, "notify::scale", G_CALLBACK(pr_display_scale_changed_cb), widget, G_CONNECT_DEFAULT);
	pr_display_scale_changed_cb(nullptr, nullptr, data);
}

static void pr_unrealize_cb(GtkWidget *widget, gpointer)
{
	GtkNative *native = gtk_widget_get_native(widget);
	GdkSurface *surface = native ? gtk_native_get_surface(native) : nullptr;
	if (surface) g_signal_handlers_disconnect_by_func(surface, reinterpret_cast<gpointer>(pr_display_scale_changed_cb), widget);
}

/*
 *-------------------------------------------------------------------
 * scrolling
 *-------------------------------------------------------------------
 */

void pixbuf_renderer_scroll(PixbufRenderer *pr, gint x, gint y)
{
	gint old_x;
	gint old_y;
	gint x_off;
	gint y_off;

	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	if (!pr->pixbuf && !pr->source_tiles_enabled) return;

	old_x = pr->x_scroll;
	old_y = pr->y_scroll;

	pr->x_scroll += x;
	pr->y_scroll += y;

	pr_scroll_clamp(pr);

	pixbuf_renderer_sync_scroll_center(pr);

	if (pr->x_scroll == old_x && pr->y_scroll == old_y) return;

	pr_scroll_notify_signal(pr);

	x_off = pr->x_scroll - old_x;
	y_off = pr->y_scroll - old_y;

	pr->renderer->scroll(pr->renderer, x_off, y_off);
	if (pr->renderer2) pr->renderer2->scroll(pr->renderer2, x_off, y_off);
}

void pixbuf_renderer_scroll_to_point(PixbufRenderer *pr, gint x, gint y,
				     gdouble x_align, gdouble y_align)
{
	gint px;
	gint py;
	gint ax;
	gint ay;

	x_align = std::clamp(x_align, 0.0, 1.0);
	y_align = std::clamp(y_align, 0.0, 1.0);

	ax = static_cast<gdouble>(pr->vis_width) * x_align;
	ay = static_cast<gdouble>(pr->vis_height) * y_align;

	px = (static_cast<gdouble>(x) * pr->scale) - (pr->x_scroll + ax);
	py = (static_cast<gdouble>(y) * pr->scale * pr->aspect_ratio) - (pr->y_scroll + ay);

	pixbuf_renderer_scroll(pr, px, py);
}

/* get or set coordinates of viewport center in the image, in range 0.0 - 1.0 */

void pixbuf_renderer_get_scroll_center(PixbufRenderer *pr, gdouble &x, gdouble &y)
{
	x = pr->norm_center_x;
	y = pr->norm_center_y;
}

void pixbuf_renderer_set_scroll_center(PixbufRenderer *pr, gdouble x, gdouble y)
{
	const gdouble dst_x = (x * pr->width)  - (pr->vis_width  / 2.0) - pr->x_scroll + std::clamp(pr->subpixel_x_scroll, -1.0, 1.0);
	const gdouble dst_y = (y * pr->height) - (pr->vis_height / 2.0) - pr->y_scroll + std::clamp(pr->subpixel_y_scroll, -1.0, 1.0);

	pr->subpixel_x_scroll = dst_x - static_cast<gint>(dst_x);
	pr->subpixel_y_scroll = dst_y - static_cast<gint>(dst_y);

	pixbuf_renderer_scroll(pr, static_cast<gint>(dst_x), static_cast<gint>(dst_y));
}

/*
 *-------------------------------------------------------------------
 * mouse
 *-------------------------------------------------------------------
 */

static gboolean pr_mouse_motion_cb(GtkEventControllerMotion *controller, double x, double y, gpointer  /*data*/)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	PixbufRenderer *pr;
	gint accel;

	pr = PIXBUF_RENDERER(widget);

	if (pr->scroller_id)
		{
		pr->scroller_xpos = x;
		pr->scroller_ypos = y;
		}

	pr->mouse.x = x;
	pr->mouse.y = y;
	if (pr->loupe_enabled) gtk_widget_queue_draw(widget);
	pr_update_pixel_signal(pr);
	if (pr->birdseye_drag)
		{
		pr_birdseye_scroll_to(pr, x, y);
		return TRUE;
		}

	if (!pr->in_drag) return FALSE;

	if (pr->drag_moved < PR_DRAG_SCROLL_THRESHHOLD)
		{
		pr->drag_moved++;
		}
	else
		{
		gtk_widget_set_cursor_from_name(widget, "crosshair");
		}

	GdkModifierType state = GDK_NO_MODIFIER_MASK;

	if (GdkEvent *event = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(controller)))
		{
		state = gdk_event_get_modifier_state(event);
		}

	if (state & GDK_CONTROL_MASK)
		{
		accel = PR_PAN_SHIFT_MULTIPLIER;
		}
	else
		{
		accel = 1;
		}

	/* do the scroll - not when drawing rectangle*/
	if (!options->draw_rectangle)
		{
		pixbuf_renderer_scroll(pr, (pr->drag_last_x - x) * accel,
					(pr->drag_last_y - y) * accel);
		}

	const GqPointerMotionEvent event{
		x,
		y,
		static_cast<gdouble>(pr->drag_last_x - x) * accel,
		static_cast<gdouble>(pr->drag_last_y - y) * accel,
		state
	};
	pr_drag_signal(pr, &event);

	pr->drag_last_x = x;
	pr->drag_last_y = y;

	/* This is recommended by the GTK+ documentation, but does not work properly.
	 * Use deprecated way until GTK+ gets a solution for correct motion hint handling:
	 * https://bugzilla.gnome.org/show_bug.cgi?id=587714
	 */
	/* gdk_event_request_motions (event); */
	return FALSE;
}

static void pr_leave_notify_cb(GtkEventControllerMotion *controller, gpointer)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));

	PixbufRenderer *pr;

	pr = PIXBUF_RENDERER(widget);
	pr->mouse = { -1, -1 };
	if (pr->loupe_enabled) gtk_widget_queue_draw(widget);

	pr_update_pixel_signal(pr);
}

static gboolean pr_mouse_press_common(GtkWidget *widget,
                                      guint button,
                                      gdouble x,
                                      gdouble y)
{
	PixbufRenderer *pr = PIXBUF_RENDERER(widget);

	if (pr->scroller_id) return TRUE;
	GtkWidget *focus = gtk_widget_get_focusable(widget) ? widget : gtk_widget_get_parent(widget);
	if (focus && gtk_widget_get_can_focus(focus))
		{
		gtk_widget_grab_focus(focus);
		}

	switch (button)
		{
		case GDK_BUTTON_PRIMARY:
			pr->in_drag = TRUE;
			pr->drag_last_x = x;
			pr->drag_last_y = y;
			pr->drag_moved = 0;

			break;

		case GDK_BUTTON_MIDDLE:
			pr->drag_moved = 0;
			break;

		case GDK_BUTTON_SECONDARY:
			pr_clicked_signal_button(pr, button, x, y, GDK_NO_MODIFIER_MASK, 1);
			break;

		default:
			break;
		}

	return FALSE;
}

static void pr_mouse_press_cb(GtkGestureClick *gesture, gint n_press, gdouble x, gdouble y, gpointer)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	auto pr = PIXBUF_RENDERER(widget);

	guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
	GdkModifierType state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
	if (button == GDK_BUTTON_PRIMARY && pr_birdseye_contains(pr, x, y))
		{
		pr->birdseye_drag = TRUE;
		g_clear_handle_id(&pr->birdseye_hide_id, g_source_remove);
		pr_birdseye_scroll_to(pr, x, y);
		return;
		}
	pr->click_pending = TRUE;
	pr_button_press_signal(pr, button, x, y, state, n_press);

	pr_mouse_press_common(widget, button, x, y);
}

static void pr_mouse_release_cb(GtkGestureClick *gesture, gint n_press, gdouble x, gdouble y, gpointer)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	gtk_widget_set_cursor_from_name(widget, nullptr);

	auto *pr = PIXBUF_RENDERER(widget);
	// Fullscreen may appear beneath the pointer between a thumbnail press and release.
	if (!pr->click_pending && !pr->birdseye_drag) return;
	pr->click_pending = FALSE;
	g_autoptr(GtkWidget) keep_alive = GTK_WIDGET(g_object_ref(widget));
	guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
	GdkModifierType state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
	if (pr->birdseye_drag)
		{
		pr->birdseye_drag = FALSE;
		pr_birdseye_show(pr);
		return;
		}

	pr_button_release_signal(pr, button, x, y, state, n_press);

	if (pr->scroller_id)
		{
		pr_scroller_stop(pr);
		return;
		}

	if (pr->drag_moved < PR_DRAG_SCROLL_THRESHHOLD)
		{
		if (button == GDK_BUTTON_PRIMARY && (state & GDK_CONTROL_MASK))
			{
			pr_scroller_start(pr, x, y);
			}
		else if (button == GDK_BUTTON_PRIMARY || button == GDK_BUTTON_MIDDLE)
			{
			pr->in_drag = FALSE;
			pr_clicked_signal_button(pr, button, x, y, state, n_press);
			return;
			}
		}

	pr->in_drag = FALSE;
}

static void pr_mouse_leave_cb(GtkEventControllerMotion *controller, gpointer)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	PixbufRenderer *pr;

	pr = PIXBUF_RENDERER(widget);

	if (pr->scroller_id)
		{
		pr->scroller_xpos = pr->scroller_x;
		pr->scroller_ypos = pr->scroller_y;
		pr->scroller_xinc = 0;
		pr->scroller_yinc = 0;
		}
}

static void pr_signals_connect(PixbufRenderer *pr)
{

	GtkEventController *controller = gtk_event_controller_motion_new();
	g_signal_connect(controller, "motion", G_CALLBACK(pr_mouse_motion_cb), pr);
	gtk_widget_add_controller(GTK_WIDGET(pr), controller);

	GtkGesture *gesture = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), 0);
	g_signal_connect(gesture, "pressed", G_CALLBACK(pr_mouse_press_cb), pr);
	g_signal_connect(gesture, "released", G_CALLBACK(pr_mouse_release_cb), pr);
	gtk_widget_add_controller(GTK_WIDGET(pr), GTK_EVENT_CONTROLLER(gesture));

	GtkEventController *motion_controller = gtk_event_controller_motion_new();
	g_signal_connect(motion_controller, "leave", G_CALLBACK(pr_mouse_leave_cb), pr);
	g_signal_connect(motion_controller, "leave", G_CALLBACK(pr_leave_notify_cb), pr);
	gtk_widget_add_controller(GTK_WIDGET(pr), motion_controller);
}

/*
 *-------------------------------------------------------------------
 * stereo support
 *-------------------------------------------------------------------
 */

enum {
	COLOR_BYTES = 3,   /* rgb */
	RC = 0,            /* Red-Cyan */
	GM = 1,            /* Green-Magenta */
	YB = 2            /* Yellow-Blue */
};

static void pr_create_anaglyph_color(GdkPixbuf *pixbuf, GdkPixbuf *right, gint x, gint y, gint w, gint h, guint mode)
{
	gint srs;
	gint drs;
	guchar *d_pix;
	guchar *dp;
	guchar *dpi;
	gint i;
	gint j;

	srs = gdk_pixbuf_get_rowstride(right);
	const guchar *s_pix = gdk_pixbuf_read_pixels(right);
	const guchar *spi = s_pix + (x * COLOR_BYTES);

	drs = gdk_pixbuf_get_rowstride(pixbuf);
	d_pix = gdk_pixbuf_get_pixels(pixbuf);
	dpi =  d_pix + (x * COLOR_BYTES);

	for (i = y; i < y + h; i++)
		{
		const guchar *sp = spi + (i * srs);
		dp = dpi + (i * drs);
		for (j = 0; j < w; j++)
			{
			switch(mode)
				{
				case RC:
					dp[0] = sp[0]; /* copy red channel */
					break;
				case GM:
					dp[1] = sp[1];
					break;
				case YB:
					dp[0] = sp[0];
					dp[1] = sp[1];
					break;
				default:
					break;
				}
			sp += COLOR_BYTES;
			dp += COLOR_BYTES;
			}
		}
}

static void pr_create_anaglyph_gray(GdkPixbuf *pixbuf, GdkPixbuf *right, gint x, gint y, gint w, gint h, guint mode)
{
	gint srs;
	gint drs;
	guchar *d_pix;
	guchar *dp;
	guchar *dpi;
	gint i;
	gint j;
	const double gc[3] = {0.299, 0.587, 0.114};

	srs = gdk_pixbuf_get_rowstride(right);
	const guchar *s_pix = gdk_pixbuf_read_pixels(right);
	const guchar *spi = s_pix + (x * COLOR_BYTES);

	drs = gdk_pixbuf_get_rowstride(pixbuf);
	d_pix = gdk_pixbuf_get_pixels(pixbuf);
	dpi =  d_pix + (x * COLOR_BYTES);

	for (i = y; i < y + h; i++)
		{
		const guchar *sp = spi + (i * srs);
		dp = dpi + (i * drs);
		for (j = 0; j < w; j++)
			{
			guchar g1 = (dp[0] * gc[0]) + (dp[1] * gc[1]) + (dp[2] * gc[2]);
			guchar g2 = (sp[0] * gc[0]) + (sp[1] * gc[1]) + (sp[2] * gc[2]);
			switch(mode)
				{
				case RC:
					dp[0] = g2; /* red channel from sp */
					dp[1] = g1; /* green and blue from dp */
					dp[2] = g1;
					break;
				case GM:
					dp[0] = g1;
					dp[1] = g2;
					dp[2] = g1;
					break;
				case YB:
					dp[0] = g2;
					dp[1] = g2;
					dp[2] = g1;
					break;
				default:
					break;
				}
			sp += COLOR_BYTES;
			dp += COLOR_BYTES;
			}
		}
}

static void pr_create_anaglyph_dubois(GdkPixbuf *pixbuf, GdkPixbuf *right, gint x, gint y, gint w, gint h, guint mode)
{
	gint srs;
	gint drs;
	guchar *d_pix;
	guchar *dp;
	guchar *dpi;
	gint i;
	gint j;
	gint k;
	double pr_dubois_matrix[3][6];
	static const double pr_dubois_matrix_RC[3][6] = {
		{ 0.456,  0.500,  0.176, -0.043, -0.088, -0.002},
		{-0.040, -0.038, -0.016,  0.378,  0.734, -0.018},
		{-0.015, -0.021, -0.005, -0.072, -0.113,  1.226}};
	static const double pr_dubois_matrix_GM[3][6] = {
		{-0.062, -0.158, -0.039,  0.529,  0.705,  0.024},
		{ 0.284,  0.668,  0.143, -0.016, -0.015, -0.065},
		{-0.015, -0.027,  0.021,  0.009,  0.075,  0.937}};
	static const double pr_dubois_matrix_YB[3][6] = {
		{ 1.000, -0.193,  0.282, -0.015, -0.116, -0.016},
		{-0.024,  0.855,  0.064,  0.006,  0.058, -0.016},
		{-0.036, -0.163,  0.021,  0.089,  0.174,  0.858}};

	switch(mode)
		{
		case RC:
			memcpy(pr_dubois_matrix, pr_dubois_matrix_RC, sizeof pr_dubois_matrix);
			break;
		case GM:
			memcpy(pr_dubois_matrix, pr_dubois_matrix_GM, sizeof pr_dubois_matrix);
			break;
		case YB:
			memcpy(pr_dubois_matrix, pr_dubois_matrix_YB, sizeof pr_dubois_matrix);
			break;
		default:
			break;
		}

	srs = gdk_pixbuf_get_rowstride(right);
	const guchar *s_pix = gdk_pixbuf_read_pixels(right);
	const guchar *spi = s_pix + (x * COLOR_BYTES);

	drs = gdk_pixbuf_get_rowstride(pixbuf);
	d_pix = gdk_pixbuf_get_pixels(pixbuf);
	dpi =  d_pix + (x * COLOR_BYTES);

	for (i = y; i < y + h; i++)
		{
		const guchar *sp = spi + (i * srs);
		dp = dpi + (i * drs);
		for (j = 0; j < w; j++)
			{
			double res[3];
			for (k = 0; k < 3; k++)
				{
				const double *m = pr_dubois_matrix[k];
				res[k] = std::clamp((sp[0] * m[0]) + (sp[1] * m[1]) + (sp[2] * m[2]) +
				                    (dp[0] * m[3]) + (dp[1] * m[4]) + (dp[2] * m[5]),
				                    0.0, 255.0);
				}
			dp[0] = res[0];
			dp[1] = res[1];
			dp[2] = res[2];
			sp += COLOR_BYTES;
			dp += COLOR_BYTES;
			}
		}
}

void pr_create_anaglyph(guint mode, GdkPixbuf *pixbuf, GdkPixbuf *right, gint x, gint y, gint w, gint h)
{
	if (mode & PR_STEREO_ANAGLYPH_RC)
		pr_create_anaglyph_color(pixbuf, right, x, y, w, h, RC);
	else if (mode & PR_STEREO_ANAGLYPH_GM)
		pr_create_anaglyph_color(pixbuf, right, x, y, w, h, GM);
	else if (mode & PR_STEREO_ANAGLYPH_YB)
		pr_create_anaglyph_color(pixbuf, right, x, y, w, h, YB);
	else if (mode & PR_STEREO_ANAGLYPH_GRAY_RC)
		pr_create_anaglyph_gray(pixbuf, right, x, y, w, h, RC);
	else if (mode & PR_STEREO_ANAGLYPH_GRAY_GM)
		pr_create_anaglyph_gray(pixbuf, right, x, y, w, h, GM);
	else if (mode & PR_STEREO_ANAGLYPH_GRAY_YB)
		pr_create_anaglyph_gray(pixbuf, right, x, y, w, h, YB);
	else if (mode & PR_STEREO_ANAGLYPH_DB_RC)
		pr_create_anaglyph_dubois(pixbuf, right, x, y, w, h, RC);
	else if (mode & PR_STEREO_ANAGLYPH_DB_GM)
		pr_create_anaglyph_dubois(pixbuf, right, x, y, w, h, GM);
	else if (mode & PR_STEREO_ANAGLYPH_DB_YB)
		pr_create_anaglyph_dubois(pixbuf, right, x, y, w, h, YB);
}

/*
 *-------------------------------------------------------------------
 * public
 *-------------------------------------------------------------------
 */
static void pr_pixbuf_size_sync(PixbufRenderer *pr)
{
	g_clear_object(&pr->birdseye_pixbuf);
	pr->stereo_pixbuf_offset_left = 0;
	pr->stereo_pixbuf_offset_right = 0;

	if (!pr->pixbuf) return;

	pr->image_width = gdk_pixbuf_get_width(pr->pixbuf);
	pr->image_height = gdk_pixbuf_get_height(pr->pixbuf);

	if (pr->stereo_data == STEREO_PIXBUF_SBS)
		{
		pr->image_width /= 2;
		pr->stereo_pixbuf_offset_right = pr->image_width;
		}
	else if (pr->stereo_data == STEREO_PIXBUF_CROSS)
		{
		pr->image_width /= 2;
		pr->stereo_pixbuf_offset_left = pr->image_width;
		}

	switch (pr->orientation)
		{
		case EXIF_ORIENTATION_LEFT_TOP:
		case EXIF_ORIENTATION_RIGHT_TOP:
		case EXIF_ORIENTATION_RIGHT_BOTTOM:
		case EXIF_ORIENTATION_LEFT_BOTTOM:
			std::swap(pr->image_width, pr->image_height);
			break;
		default:
			break;
		}
}

static void pr_set_pixbuf(PixbufRenderer *pr, GdkPixbuf *pixbuf, gdouble zoom, PrZoomFlags flags, gboolean preserve_frame = FALSE)
{
	preserve_frame = preserve_frame && pixbuf && pr->pixbuf &&
	                 gdk_pixbuf_get_width(pixbuf) == gdk_pixbuf_get_width(pr->pixbuf) &&
	                 gdk_pixbuf_get_height(pixbuf) == gdk_pixbuf_get_height(pr->pixbuf);
	g_clear_object(&pr->birdseye_pixbuf);
	if (pixbuf) g_object_ref(pixbuf);
	if (pr->pixbuf) g_object_unref(pr->pixbuf);
	pr->pixbuf = pixbuf;

	if (!pr->pixbuf)
		{
		/* no pixbuf so just clear the window */
		pr->image_width = 0;
		pr->image_height = 0;
		pr->scale = 1.0;
		pr->zoom = zoom; /* don't throw away the zoom value, it is set by pixbuf_renderer_move, among others,
				    and used for pixbuf_renderer_zoom_get */

		pixbuf_renderer_update_pixbuf(pr, flags & PR_ZOOM_LAZY);

		pr_update_signal(pr);

		return;
		}

	if (pr->stereo_mode & PR_STEREO_TEMP_DISABLE)
		{
		gint disable = !pr->stereo_data;
		pr_stereo_temp_disable(pr, disable);
		}

	pr_pixbuf_size_sync(pr);
	pixbuf_renderer_update_pixbuf(pr, flags & PR_ZOOM_LAZY, preserve_frame);
	pr_zoom_sync(pr, zoom, static_cast<PrZoomFlags>(flags | PR_ZOOM_FORCE | (preserve_frame ? PR_ZOOM_NONE : PR_ZOOM_NEW)), 0, 0);
}

/**
 * @brief Display a pixbuf
 */
void pixbuf_renderer_set_pixbuf(PixbufRenderer *pr, GdkPixbuf *pixbuf, gdouble zoom, gboolean preserve_frame)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	pr_source_tile_unset(pr);

	pr_set_pixbuf(pr, pixbuf, zoom, PR_ZOOM_NONE, preserve_frame);

	pr_update_signal(pr);
}

/**
 * @brief Same as pixbuf_renderer_set_pixbuf but waits with redrawing for pixbuf_renderer_area_changed
 */
void pixbuf_renderer_set_pixbuf_lazy(PixbufRenderer *pr, GdkPixbuf *pixbuf, gdouble zoom, gint orientation, StereoPixbufData stereo_data)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	pr_source_tile_unset(pr);

	pr->orientation = orientation;
	pr->stereo_data = stereo_data;
	pr_set_pixbuf(pr, pixbuf, zoom, PR_ZOOM_LAZY);

	pr_update_signal(pr);
}

GdkPixbuf *pixbuf_renderer_get_pixbuf(PixbufRenderer *pr)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), NULL);

	return pr->pixbuf;
}

void pixbuf_renderer_set_orientation(PixbufRenderer *pr, gint orientation)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	pr->orientation = orientation;

	pr_pixbuf_size_sync(pr);
	pr_zoom_sync(pr, pr->zoom, PR_ZOOM_FORCE, 0, 0);
}

/**
 * @brief Sets the format of stereo data in the input pixbuf
 */
void pixbuf_renderer_set_stereo_data(PixbufRenderer *pr, StereoPixbufData stereo_data)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));
	if (pr->stereo_data == stereo_data) return;

	pr->stereo_data = stereo_data;

	if (pr->stereo_mode & PR_STEREO_TEMP_DISABLE)
		{
		gint disable = !pr->pixbuf || ! pr->stereo_data;
		pr_stereo_temp_disable(pr, disable);
		}
	pr_pixbuf_size_sync(pr);
	pixbuf_renderer_update_pixbuf(pr, FALSE);
	pr_zoom_sync(pr, pr->zoom, PR_ZOOM_FORCE, 0, 0);
}

void pixbuf_renderer_set_post_process_func(PixbufRenderer *pr, const PixbufRenderer::PostProcessFunc &func, gboolean slow)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	const bool changed_render_path = static_cast<bool>(pr->func_post_process) != static_cast<bool>(func);
	pr->func_post_process = func;
	pr->post_process_slow = func && slow;
	if (changed_render_path && (pr->pixbuf || pr->source_tiles_enabled))
		{
		// Cached images can queue source-texture rendering before color correction
		// is installed. Switching to post-processing must also queue tile rendering.
		pixbuf_renderer_update_zoom(pr, FALSE);
		}
}

/**
 * @brief Move image data from source to pr, source is then set to NULL image
 */
void pixbuf_renderer_move(PixbufRenderer *pr, PixbufRenderer *source)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));
	g_return_if_fail(IS_PIXBUF_RENDERER(source));

	if (pr == source) return;

	g_object_set(pr,
	             "zoom_min", source->zoom_min,
	             "zoom_max", source->zoom_max,
	             "loading", source->loading,
	             NULL);

	pr->complete = source->complete;

	pr->x_scroll = source->x_scroll;
	pr->y_scroll = source->y_scroll;
	pr->norm_center_x = source->norm_center_x;
	pr->norm_center_y = source->norm_center_y;
	pr->mouse = source->mouse;
	pr->loupe_enabled = source->loupe_enabled;
	pr->slideshow_active = source->slideshow_active;

	const ScrollReset scroll_reset = pr->scroll_reset;
	pr->scroll_reset = ScrollReset::NOCHANGE;

	pr->func_post_process = source->func_post_process;
	pr->post_process_slow = source->post_process_slow;
	pr->orientation = source->orientation;
	pr->stereo_data = source->stereo_data;

	if (source->source_tiles_enabled)
		{
		pr_source_tile_unset(pr);

		pr->source_tiles_enabled = source->source_tiles_enabled;
		pr->source_tiles_cache_size = source->source_tiles_cache_size;
		pr->source_tile_width = source->source_tile_width;
		pr->source_tile_height = source->source_tile_height;
		pr->image_width = source->image_width;
		pr->image_height = source->image_height;

		pr->func_tile_request = source->func_tile_request;
		pr->func_tile_dispose = source->func_tile_dispose;

		pr->source_tiles = source->source_tiles;
		source->source_tiles = nullptr;

		pr_zoom_sync(pr, source->zoom, static_cast<PrZoomFlags>(PR_ZOOM_FORCE | PR_ZOOM_NEW), 0, 0);
		}
	else
		{
		pixbuf_renderer_set_pixbuf(pr, source->pixbuf, source->zoom);
		}

	pr->scroll_reset = scroll_reset;

	pixbuf_renderer_set_pixbuf(source, nullptr, source->zoom);
}

void pixbuf_renderer_copy(PixbufRenderer *pr, PixbufRenderer *source)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));
	g_return_if_fail(IS_PIXBUF_RENDERER(source));

	if (pr == source) return;

	g_object_set(pr,
	             "zoom_min", source->zoom_min,
	             "zoom_max", source->zoom_max,
	             "loading", source->loading,
	             NULL);

	pr->complete = source->complete;

	pr->x_scroll = source->x_scroll;
	pr->y_scroll = source->y_scroll;
	pr->norm_center_x = source->norm_center_x;
	pr->norm_center_y = source->norm_center_y;
	pr->mouse = source->mouse;
	pr->loupe_enabled = source->loupe_enabled;
	pr->slideshow_active = source->slideshow_active;

	const ScrollReset scroll_reset = pr->scroll_reset;
	pr->scroll_reset = ScrollReset::NOCHANGE;

	pr->orientation = source->orientation;
	pr->stereo_data = source->stereo_data;

	if (source->source_tiles_enabled)
		{
		pr->source_tiles_enabled = source->source_tiles_enabled;
		pr->source_tiles_cache_size = source->source_tiles_cache_size;
		pr->source_tile_width = source->source_tile_width;
		pr->source_tile_height = source->source_tile_height;
		pr->image_width = source->image_width;
		pr->image_height = source->image_height;

		pr->func_tile_request = source->func_tile_request;
		pr->func_tile_dispose = source->func_tile_dispose;

		pr->source_tiles = source->source_tiles;
		source->source_tiles = nullptr;

		pr_zoom_sync(pr, source->zoom, static_cast<PrZoomFlags>(PR_ZOOM_FORCE | PR_ZOOM_NEW), 0, 0);
		}
	else
		{
		pixbuf_renderer_set_pixbuf(pr, source->pixbuf, source->zoom);
		}

	pr->scroll_reset = scroll_reset;
}

/**
 * @brief Update region of existing image
 */
void pixbuf_renderer_area_changed(PixbufRenderer *pr, GdkRectangle area)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));
	g_clear_object(&pr->birdseye_pixbuf);

	if (pr->source_tiles_enabled)
		{
		pr_source_tile_changed(pr, area);
		}

	pr->renderer->area_changed(pr->renderer, area);
	if (pr->renderer2) pr->renderer2->area_changed(pr->renderer2, area);
}

void pixbuf_renderer_zoom_adjust(PixbufRenderer *pr, gdouble increment)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr) && increment != 0.0);

	pr_zoom_sync(pr, pr_zoom_adjust(pr, increment), PR_ZOOM_NONE, 0, 0);
}

void pixbuf_renderer_zoom_adjust_at_point(PixbufRenderer *pr, gdouble increment, gint x, gint y)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr) && increment != 0.0);

	pr_zoom_sync(pr, pr_zoom_adjust(pr, increment), PR_ZOOM_CENTER, x, y);
}

void pixbuf_renderer_zoom_set(PixbufRenderer *pr, gdouble zoom)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	pr_zoom_sync(pr, zoom, PR_ZOOM_NONE, 0, 0);
}

gdouble pixbuf_renderer_zoom_get(PixbufRenderer *pr)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), 1.0);

	return pr->zoom;
}

gdouble pixbuf_renderer_zoom_get_scale(const PixbufRenderer *pr)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), 1.0);

	return pr->scale * pixbuf_renderer_get_display_scale(pr);
}

void pixbuf_renderer_zoom_set_limits(PixbufRenderer *pr, gdouble min, gdouble max)
{
	g_return_if_fail(IS_PIXBUF_RENDERER(pr));

	if (min > 1.0 || max < 1.0) return;
	if (min < 1.0 && min > -1.0) return;
	if (min < -200.0 || max > 200.0) return;

	if (pr->zoom_min != min)
		{
		pr->zoom_min = min;
		g_object_notify(G_OBJECT(pr), "zoom_min");
		}
	if (pr->zoom_max != max)
		{
		pr->zoom_max = max;
		g_object_notify(G_OBJECT(pr), "zoom_max");
		}
}

static void pr_stereo_set(PixbufRenderer *pr)
{
	if (!pr->renderer) pr->renderer = pr_backend_renderer_new(pr);

	pr->renderer->stereo_set(pr->renderer, pr->stereo_mode & ~PR_STEREO_MIRROR_RIGHT & ~PR_STEREO_FLIP_RIGHT);

	if (pr->stereo_mode & (PR_STEREO_HORIZ | PR_STEREO_VERT | PR_STEREO_FIXED))
		{
		if (!pr->renderer2) pr->renderer2 = pr_backend_renderer_new(pr);
		pr->renderer2->stereo_set(pr->renderer2, (pr->stereo_mode & ~PR_STEREO_MIRROR_LEFT & ~PR_STEREO_FLIP_LEFT) | PR_STEREO_RIGHT);
		}
	else
		{
		if (pr->renderer2) pr->renderer2->free(pr->renderer2);
		pr->renderer2 = nullptr;
		}
	if (pr->stereo_mode & PR_STEREO_HALF)
		{
		if (pr->stereo_mode & PR_STEREO_HORIZ) pr->aspect_ratio = 2.0;
		else if (pr->stereo_mode & PR_STEREO_VERT) pr->aspect_ratio = 0.5;
		else pr->aspect_ratio = 1.0;
		}
	else
		{
		pr->aspect_ratio = 1.0;
		}
}

void pixbuf_renderer_stereo_set(PixbufRenderer *pr, gint stereo_mode)
{
	gboolean redraw = !(pr->stereo_mode == stereo_mode) || pr->stereo_temp_disable;
	pr->stereo_mode = stereo_mode;
	if ((stereo_mode & PR_STEREO_TEMP_DISABLE) && pr->stereo_temp_disable) return;

	pr->stereo_temp_disable = FALSE;

	pr_stereo_set(pr);

	if (redraw)
		{
		pr_size_sync(pr, pr->window_width, pr->window_height); /* recalculate new viewport */
		pr_zoom_sync(pr, pr->zoom, static_cast<PrZoomFlags>(PR_ZOOM_FORCE | PR_ZOOM_NEW), 0, 0);
		}
}

void pixbuf_renderer_stereo_fixed_set(PixbufRenderer *pr, GqSize size, GqPoint left, GqPoint right)
{
	pr->stereo_fixed_size = size;
	pr->stereo_fixed_left = left;
	pr->stereo_fixed_right = right;
}

static void pr_stereo_temp_disable(PixbufRenderer *pr, gboolean disable)
{
	if (pr->stereo_temp_disable == disable) return;
	pr->stereo_temp_disable = disable;
	if (disable)
		{
		if (!pr->renderer) pr->renderer = pr_backend_renderer_new(pr);
		pr->renderer->stereo_set(pr->renderer, PR_STEREO_NONE);
		if (pr->renderer2) pr->renderer2->free(pr->renderer2);
		pr->renderer2 = nullptr;
		pr->aspect_ratio = 1.0;
		}
	else
		{
		pr_stereo_set(pr);
		}
	pr_size_sync(pr, pr->window_width, pr->window_height); /* recalculate new viewport */
}

/**
 * @brief pixel are the pixel coordinates see #pixbuf_renderer_get_mouse_position
 */
std::optional<GqColor> pixbuf_renderer_get_pixel_colors(PixbufRenderer *pr, GqPoint pixel)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), std::nullopt);

	if (!pr->pixbuf && !pr->source_tiles_enabled) return {};

	GdkRectangle map_rect = pr_tile_region_map_orientation(pr->orientation,
	                                                       {pixel.x, pixel.y, 1, 1}, /*single pixel */
	                                                       pr->image_width, pr->image_height);

	if (map_rect.x < 0 || map_rect.x > gdk_pixbuf_get_width(pr->pixbuf) - 1) return {};
	if (map_rect.y < 0 || map_rect.y > gdk_pixbuf_get_height(pr->pixbuf) - 1) return {};

	const gboolean p_alpha = gdk_pixbuf_get_has_alpha(pr->pixbuf);
	const gint p_rs = gdk_pixbuf_get_rowstride(pr->pixbuf);
	const guint8 *p_pix = gdk_pixbuf_read_pixels(pr->pixbuf);

	const auto xoff = static_cast<size_t>(map_rect.x) * (p_alpha ? 4 : 3);
	const auto yoff = static_cast<size_t>(map_rect.y) * p_rs;
	p_pix += yoff + xoff;

	GqColor color{ p_pix[0], p_pix[1], p_pix[2], 0 };
	if (p_alpha)
		{
		color.a = p_pix[3];
		}

	return color;
}

gboolean pixbuf_renderer_get_mouse_position(PixbufRenderer *pr, GqPoint &pixel)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), FALSE);

	if (!pr->pixbuf && !pr->source_tiles_enabled)
		{
		pixel = { -1, -1 };
		return FALSE;
		}

	pixel.x = floor(static_cast<gdouble>(pr->mouse.x - pr->x_offset + pr->x_scroll) / pr->scale);
	if (pixel.x != std::clamp(pixel.x, 0, pr->image_width - 1))
		{
		/* mouse is not on pr */
		pixel.x = -1;
		}

	pixel.y = floor(static_cast<gdouble>(pr->mouse.y - pr->y_offset + pr->y_scroll) / pr->scale / pr->aspect_ratio);
	if (pixel.y != std::clamp(pixel.y, 0, pr->image_height - 1))
		{
		/* mouse is not on pr */
		pixel.y = -1;
		}

	return TRUE;
}

gboolean pixbuf_renderer_get_image_size(PixbufRenderer *pr, gint &width, gint &height)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), FALSE);

	if (!pr->pixbuf && !pr->source_tiles_enabled && (!pr->image_width || !pr->image_height))
		{
		width = 0;
		height = 0;
		return FALSE;
		}

	width = pr->image_width;
	height = pr->image_height;
	return TRUE;
}

/**
 * @brief Region of image in pixel coordinates
 */
gboolean pixbuf_renderer_get_visible_rect(PixbufRenderer *pr, GdkRectangle &rect)
{
	g_return_val_if_fail(IS_PIXBUF_RENDERER(pr), FALSE);

	if ((!pr->pixbuf && !pr->source_tiles_enabled) ||
	    !pr->scale)
		{
		rect.x = 0;
		rect.y = 0;
		rect.width = 0;
		rect.height = 0;
		return FALSE;
		}

	rect.x = static_cast<gint>(static_cast<gdouble>(pr->x_scroll) / pr->scale);
	rect.y = static_cast<gint>(static_cast<gdouble>(pr->y_scroll) / pr->scale / pr->aspect_ratio);
	rect.width = static_cast<gint>(static_cast<gdouble>(pr->vis_width) / pr->scale);
	rect.height = static_cast<gint>(static_cast<gdouble>(pr->vis_height) / pr->scale / pr->aspect_ratio);
	return TRUE;
}

void pixbuf_renderer_set_size_early(PixbufRenderer *, gint, gint)
{
#if 0
	/** @FIXME this function does not consider the image orientation,
	so it probably only breaks something */
	gdouble zoom;
	gint w, h;

	zoom = pixbuf_renderer_zoom_get(pr);
	pr->image_width = width;
	pr->image_height = height;

	pr_zoom_clamp(pr, zoom, PR_ZOOM_FORCE, NULL);
#endif
}

void pixbuf_renderer_set_ignore_alpha(PixbufRenderer *pr, gint ignore_alpha)
{
   g_return_if_fail(IS_PIXBUF_RENDERER(pr));

   pr->ignore_alpha = ignore_alpha;
   pr_pixbuf_size_sync(pr);
   pr_zoom_sync(pr, pr->zoom, PR_ZOOM_FORCE, 0, 0);
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
