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

#include "pixbuf-util.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <tuple>
#include <utility>
#include <vector>

#include <cairo.h>
#include <gio/gio.h>
#include <glib-object.h>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>

#include <config.h>

#include "exif.h"
#include "filedata.h"
#include "filefilter.h"
#include "geometry.h"
#include "gq-color.h"
#include "main-defines.h"
#include "ui-fileops.h"
#include "ui-misc.h"

namespace
{

using GetAlpha = std::function<guint8(gint, gint)>;

struct PixbufInline
{
	const gchar *key;
	const gchar *data;
};

constexpr PixbufInline inline_pixbuf_data[] = {
	{ PIXBUF_INLINE_ARCHIVE,                "gq-icon-archive-file" },
	{ PIXBUF_INLINE_BROKEN,                 "gq-icon-broken" },
	{ PIXBUF_INLINE_COLLECTION,             "gq-icon-collection" },
	{ PIXBUF_INLINE_ICON_180,               "gq-icon-rotate-180" },
	{ PIXBUF_INLINE_ICON_BOOK,              "gq-icon-book" },
	{ PIXBUF_INLINE_ICON_CONFIG,            "gq-icon-config" },
	{ PIXBUF_INLINE_ICON_DRAW_RECTANGLE,    "gq-icon-draw-rectangle" },
	{ PIXBUF_INLINE_ICON_EXIF,              "gq-icon-exif" },
	{ PIXBUF_INLINE_ICON_EXPOSURE,          "gq-icon-exposure" },
	{ PIXBUF_INLINE_ICON_FLOAT,             "gq-icon-float" },
	{ PIXBUF_INLINE_ICON,                   "gqview-icon" },
	{ PIXBUF_INLINE_ICON_GRAYSCALE,         "gq-icon-grayscale" },
	{ PIXBUF_INLINE_ICON_HEIF,              "gq-icon-heic" },
	{ PIXBUF_INLINE_ICON_HIDETOOLS,         "gq-icon-hidetools" },
	{ PIXBUF_INLINE_ICON_MAINTENANCE,       "gq-icon-maintenance" },
	{ PIXBUF_INLINE_ICON_MARKS,             "gq-icon-marks" },
	{ PIXBUF_INLINE_ICON_MOVE,              "gq-icon-move" },
	{ PIXBUF_INLINE_ICON_ORIGINAL,          "gq-icon-original" },
	{ PIXBUF_INLINE_ICON_PANORAMA,          "gq-icon-panorama" },
	{ PIXBUF_INLINE_ICON_PDF,               "gq-icon-pdf" },
	{ PIXBUF_INLINE_ICON_PROPERTIES,        "gq-icon-properties" },
	{ PIXBUF_INLINE_ICON_RENAME,            "gq-icon-rename" },
	{ PIXBUF_INLINE_ICON_SELECT_ALL,        "gq-icon-select-all" },
	{ PIXBUF_INLINE_ICON_SELECT_INVERT,     "gq-icon-select-invert" },
	{ PIXBUF_INLINE_ICON_SELECT_NONE,       "gq-icon-select-none" },
	{ PIXBUF_INLINE_ICON_SELECT_RECTANGLE,  "gq-icon-select-rectangle" },
	{ PIXBUF_INLINE_ICON_SORT,              "gq-icon-sort" },
	{ PIXBUF_INLINE_ICON_THUMB,             "gq-icon-thumb" },
	{ PIXBUF_INLINE_ICON_TOOLS,             "gq-icon-tools" },
	{ PIXBUF_INLINE_ICON_VIEW,              "gq-icon-view" },
	{ PIXBUF_INLINE_ICON_ZOOMFILLHOR,       "gq-icon-zoomfillhor" },
	{ PIXBUF_INLINE_ICON_ZOOMFILLVERT,      "gq-icon-zoomfillvert" },
	{ PIXBUF_INLINE_LOGO,                   "geeqie-logo" },
	{ PIXBUF_INLINE_METADATA,               "gq-icon-metadata" },
	{ PIXBUF_INLINE_SCROLLER,               "gq-scroller" },
	{ PIXBUF_INLINE_SPLIT_PANE_SYNC,        "gq-icon-split-pane-sync" },
	{ PIXBUF_INLINE_UNKNOWN,                "gq-icon-unknown" },
	{ PIXBUF_INLINE_VIDEO,                  "gq-icon-video" },
};

// Intersects the clip region with the pixbuf. r is that intersecting region.
gboolean pixbuf_clip_region(const GdkPixbuf *pb, GdkRectangle clip, GdkRectangle &r)
{
	gint pw = gdk_pixbuf_get_width(pb);
	gint ph = gdk_pixbuf_get_height(pb);
	const GdkRectangle pb_rect{0, 0, pw, ph};

	return gdk_rectangle_intersect(&pb_rect, &clip, &r);
}

void pixel_mix_color(guchar *pp, GqColor color)
{
	pp[0] = (color.r * color.a + pp[0] * (256 - color.a)) >> 8;
	pp[1] = (color.g * color.a + pp[1] * (256 - color.a)) >> 8;
	pp[2] = (color.b * color.a + pp[2] * (256 - color.a)) >> 8;
}

void pixel_set_color(guchar *pp, GqColor color, gboolean set_alpha)
{
	pp[0] = color.r;
	pp[1] = color.g;
	pp[2] = color.b;
	if (set_alpha) pp[3] = color.a;
}

/*
 * Fills rectangular region of pixbuf defined by
 * corners `(x1, y1)` and `(x2, y2)` from `rect`
 * with colors red (r), green (g), blue (b)
 * applying alpha (a) from `get_alpha` function.
 */
void pixbuf_draw_rect_fill(guchar *p_pix, gint prs, gboolean has_alpha,
                           GdkRectangle rect,
                           GqColor color, const GetAlpha &get_alpha)
{
	const gint x1 = rect.x;
	const gint y1 = rect.y;
	const gint x2 = rect.x + rect.width;
	const gint y2 = rect.y + rect.height;
	const gint p_step = has_alpha ? 4 : 3;

	for (gint y = y1; y < y2; y++)
		{
		guchar *pp = p_pix + (y * prs) + (x1 * p_step);

		for (gint x = x1; x < x2; x++)
			{
			color.a = get_alpha(x, y);

			pixel_mix_color(pp, color);
			pp += p_step;
			}
		}
}

} // namespace

/*
 *-----------------------------------------------------------------------------
 * png save
 *-----------------------------------------------------------------------------
 */

gboolean pixbuf_to_file_as_png(GdkPixbuf *pixbuf, const gchar *filename)
{
	gboolean ret;

	if (!pixbuf || !filename) return FALSE;

	g_autoptr(GError) error = nullptr;
	ret = gdk_pixbuf_save(pixbuf, filename, "png", &error,
			      "tEXt::Software", GQ_APPNAME " " VERSION, NULL);

	if (error)
		{
		log_printf("Error saving png file: %s\n", error->message); // NOTRANSLATE: Diagnostic message.
		}

	return ret;
}

namespace
{

struct SizedPaintable
{
	GObject parent;
	GdkPaintable *paintable;
	gint width;
	gint height;
};

struct SizedPaintableClass
{
	GObjectClass parent_class;
};

void sized_paintable_iface_init(gpointer g_iface, gpointer);

G_DEFINE_TYPE_WITH_CODE(SizedPaintable, sized_paintable, G_TYPE_OBJECT,
                        G_IMPLEMENT_INTERFACE(GDK_TYPE_PAINTABLE, sized_paintable_iface_init))

SizedPaintable *sized_paintable_from(GdkPaintable *paintable)
{
	return reinterpret_cast<SizedPaintable *>(paintable);
}

void sized_paintable_snapshot(GdkPaintable *paintable, GdkSnapshot *snapshot, double width, double height)
{
	gdk_paintable_snapshot(sized_paintable_from(paintable)->paintable, snapshot, width, height);
}

int sized_paintable_get_intrinsic_width(GdkPaintable *paintable)
{
	return sized_paintable_from(paintable)->width;
}

int sized_paintable_get_intrinsic_height(GdkPaintable *paintable)
{
	return sized_paintable_from(paintable)->height;
}

double sized_paintable_get_intrinsic_aspect_ratio(GdkPaintable *paintable)
{
	const auto *self = sized_paintable_from(paintable);
	return static_cast<double>(self->width) / self->height;
}

GdkPaintableFlags sized_paintable_get_flags(GdkPaintable *)
{
	return static_cast<GdkPaintableFlags>(GDK_PAINTABLE_STATIC_SIZE | GDK_PAINTABLE_STATIC_CONTENTS);
}

void sized_paintable_iface_init(gpointer g_iface, gpointer)
{
	auto *iface = static_cast<GdkPaintableInterface *>(g_iface);
	iface->snapshot = sized_paintable_snapshot;
	iface->get_intrinsic_width = sized_paintable_get_intrinsic_width;
	iface->get_intrinsic_height = sized_paintable_get_intrinsic_height;
	iface->get_intrinsic_aspect_ratio = sized_paintable_get_intrinsic_aspect_ratio;
	iface->get_flags = sized_paintable_get_flags;
}

void sized_paintable_finalize(GObject *object)
{
	g_clear_object(&reinterpret_cast<SizedPaintable *>(object)->paintable);
	G_OBJECT_CLASS(sized_paintable_parent_class)->finalize(object);
}

void sized_paintable_class_init(SizedPaintableClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = sized_paintable_finalize;
}

void sized_paintable_init(SizedPaintable *)
{
}

} // namespace

GdkPaintable *pixbuf_to_sized_paintable(GdkPixbuf *pixbuf, gint width, gint height)
{
	if (!pixbuf) return nullptr;

	auto *self = static_cast<SizedPaintable *>(g_object_new(sized_paintable_get_type(), nullptr));
	self->paintable = GDK_PAINTABLE(pixbuf_to_texture(pixbuf));
	self->width = std::max(1, width);
	self->height = std::max(1, height);

	return GDK_PAINTABLE(self);
}

GdkTexture *pixbuf_to_texture(GdkPixbuf *pixbuf)
{
	if (!pixbuf) return nullptr;

	const GdkMemoryFormat format = gdk_pixbuf_get_has_alpha(pixbuf) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8;
	g_autoptr(GBytes) bytes = gdk_pixbuf_read_pixel_bytes(pixbuf);

	return gdk_memory_texture_new(gdk_pixbuf_get_width(pixbuf),
	                              gdk_pixbuf_get_height(pixbuf),
	                              format,
	                              bytes,
	                              gdk_pixbuf_get_rowstride(pixbuf));
}

cairo_surface_t *pixbuf_to_cairo_surface(GdkPixbuf *pixbuf)
{
	if (!pixbuf) return nullptr;

	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
	                                                     gdk_pixbuf_get_width(pixbuf),
	                                                     gdk_pixbuf_get_height(pixbuf));
	if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
		{
		cairo_surface_destroy(surface);
		return nullptr;
		}

	g_autoptr(GdkTexture) texture = pixbuf_to_texture(pixbuf);
	gdk_texture_download(texture, cairo_image_surface_get_data(surface), cairo_image_surface_get_stride(surface));
	cairo_surface_mark_dirty(surface);
	return surface;
}

GdkPixbuf *pixbuf_from_cairo_surface(cairo_surface_t *surface)
{
	if (!surface || cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE ||
	    cairo_image_surface_get_format(surface) != CAIRO_FORMAT_ARGB32)
		{
		return nullptr;
		}

	const gint width = cairo_image_surface_get_width(surface);
	const gint height = cairo_image_surface_get_height(surface);
	g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, height);
	if (!pixbuf) return nullptr;

	cairo_surface_flush(surface);
	const guchar *source = cairo_image_surface_get_data(surface);
	const gint source_stride = cairo_image_surface_get_stride(surface);
	guchar *destination = gdk_pixbuf_get_pixels(pixbuf);
	const gint destination_stride = gdk_pixbuf_get_rowstride(pixbuf);

	for (gint y = 0; y < height; y++)
		{
		const auto *source_pixel = reinterpret_cast<const guint32 *>(source + (y * source_stride));
		guchar *destination_pixel = destination + (y * destination_stride);

		for (gint x = 0; x < width; x++)
			{
			const guint32 pixel = source_pixel[x];
			const guint alpha = pixel >> 24;

			destination_pixel[3] = alpha;
			if (alpha == 0)
				{
				destination_pixel[0] = 0;
				destination_pixel[1] = 0;
				destination_pixel[2] = 0;
				}
			else
				{
				destination_pixel[0] = std::min(255U, (((pixel >> 16) & 0xff) * 255 + alpha / 2) / alpha);
				destination_pixel[1] = std::min(255U, (((pixel >> 8) & 0xff) * 255 + alpha / 2) / alpha);
				destination_pixel[2] = std::min(255U, ((pixel & 0xff) * 255 + alpha / 2) / alpha);
				}

			destination_pixel += 4;
			}
		}

	return static_cast<GdkPixbuf *>(g_steal_pointer(&pixbuf));
}

/*
 *-----------------------------------------------------------------------------
 * pixbuf from inline
 *-----------------------------------------------------------------------------
 */

GdkPixbuf *pixbuf_inline(const gchar *key)
{
	GInputStream *in_stream;

	if (!key) return nullptr;

	if (strcmp(key, PIXBUF_INLINE_COLLECTION) == 0)
		{
		GtkIconTheme *icon_theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
		GdkPixbuf *pixbuf = icon_theme_load_pixbuf_copy(icon_theme, key, 48, GTK_ICON_LOOKUP_NONE);
		if (pixbuf) return pixbuf;
		}

	GtkSettings *settings = gtk_settings_get_default();
	g_autofree gchar *theme_name = nullptr;
	g_object_get(settings, "gtk-theme-name", &theme_name, nullptr);
	g_autofree gchar *theme_name_lc = g_ascii_strdown(theme_name, -1);
	gboolean dark = g_str_has_suffix(theme_name_lc, "dark");

	const auto it = std::find_if(std::cbegin(inline_pixbuf_data), std::cend(inline_pixbuf_data),
	                             [key](const PixbufInline &pi){ return strcmp(pi.key, key) == 0; });
	if (it == std::cend(inline_pixbuf_data))
		{
		log_printf("warning: inline pixbuf key \"%s\" not found.\n", key);
		return nullptr;
		}

	const auto get_input_stream = [](const gchar *data, gboolean dark, GError **error) -> GInputStream *
	{
		g_autofree gchar *file_name = g_strconcat(data, dark ? "-dark" : "", ".svg", nullptr);
		g_autofree gchar *path = g_build_filename(GQ_RESOURCE_PATH_ICONS, file_name, nullptr);
		return g_resources_open_stream(path, G_RESOURCE_LOOKUP_FLAGS_NONE, error);
	};

	g_autoptr(GError) error = nullptr;
	in_stream = get_input_stream(it->data, dark, &error);
	if (error && dark)
		{
		g_error_free(error);
		error = nullptr;
		in_stream = get_input_stream(it->data, FALSE, &error);
		}

	if (error)
		{
		log_printf("warning: inline pixbuf error: %s", error->message);
		g_object_unref(in_stream);
		return nullptr;
		}

	GdkPixbuf *icon_pixbuf = nullptr;
	g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new_with_type("geeqie-svg", nullptr);
	if (loader)
		{
		guchar buffer[4096];
		gssize bytes_read;
		while ((bytes_read = g_input_stream_read(in_stream, buffer, sizeof(buffer), nullptr, &error)) > 0 &&
		       gdk_pixbuf_loader_write(loader, buffer, bytes_read, &error))
			{
			}
		if (!error && bytes_read == 0 && gdk_pixbuf_loader_close(loader, &error))
			{
			GdkPixbuf *loaded_pixbuf = gdk_pixbuf_loader_get_pixbuf(loader);
			if (loaded_pixbuf) icon_pixbuf = static_cast<GdkPixbuf *>(g_object_ref(loaded_pixbuf));
			}
		}
	else
		{
		icon_pixbuf = gdk_pixbuf_new_from_stream(in_stream, nullptr, &error);
		}
	g_object_unref(in_stream);

	if (error)
		{
		log_printf("warning: inline pixbuf error: %s", error->message);
		return nullptr;
		}

	return icon_pixbuf;
}

static void register_stock_icon(const gchar *, GdkPixbuf *)
{
/* GTK4 has no GtkIconFactory. Icons are resolved by name from GtkIconTheme.
 * Built-in Geeqie icons are exposed by gtk_icon_theme_add_resource_path().
 */
}

void pixbuf_inline_register_stock_icons()
{
for (const PixbufInline &pi : inline_pixbuf_data)
		{
		g_autoptr(GdkPixbuf) pixbuf = pixbuf_inline(pi.key);
		register_stock_icon(pi.key, pixbuf);
		}
}

gboolean register_theme_icon_as_stock(const gchar *key, const gchar *icon)
{
	GtkIconTheme *icon_theme;
	GdkPixbuf *pixbuf;
	GError *error = nullptr;

	icon_theme = gtk_icon_theme_get_for_display(gdk_display_get_default());

	if (gtk_icon_theme_has_icon(icon_theme, key)) return FALSE;

	pixbuf = icon_theme_load_pixbuf_copy(icon_theme, icon, 64, GTK_ICON_LOOKUP_NONE);
	if (!pixbuf)
		{
		if (strchr(icon, '.'))
			{
			/* try again without extension */
			g_autofree gchar *icon2 = remove_extension_from_path(icon);
			pixbuf = icon_theme_load_pixbuf_copy(icon_theme, icon2, 64, GTK_ICON_LOOKUP_NONE);
			if (!pixbuf)
				{
				/* try as an absolute path */
				pixbuf = gdk_pixbuf_new_from_file(icon, &error);
				if (error)
					{
					DEBUG_LOG(DebugCategory::UI, 1, "Couldn't load icon as absolute path %s: %s", icon, error->message); // NOTRANSLATE: Diagnostic message.
					g_error_free(error);
					}
				}
			}
		}

	if (!pixbuf) return FALSE;

	register_stock_icon(key, pixbuf);
	return TRUE;
}

gboolean pixbuf_scale_aspect(gint req_w, gint req_h, gint old_w, gint old_h, gint &new_w, gint &new_h)
{
	auto ratio_w = static_cast<gdouble>(req_w) / old_w;
	auto ratio_h = static_cast<gdouble>(req_h) / old_h;

	if (ratio_w < ratio_h)
		{
		new_w = req_w;
		new_h = std::max<gint>(ratio_w * old_h, 1);
		}
	else
		{
		new_w = std::max<gint>(ratio_h * old_w, 1);
		new_h = req_h;
		}

	return (new_w != old_w || new_h != old_h);
}

GdkPixbuf *pixbuf_fallback(FileData *fd, gint requested_width, gint requested_height)
{
	GdkPixbuf *pixbuf;

	switch (fd ? fd->format_class : FORMAT_CLASS_UNKNOWN)
		{
		case FORMAT_CLASS_UNKNOWN:
			pixbuf = pixbuf_inline(PIXBUF_INLINE_UNKNOWN);
			break;
		case FORMAT_CLASS_META:
			pixbuf = pixbuf_inline(PIXBUF_INLINE_METADATA);
			break;
		case FORMAT_CLASS_VIDEO:
			pixbuf = pixbuf_inline(PIXBUF_INLINE_VIDEO);
			break;
		case FORMAT_CLASS_COLLECTION:
			pixbuf = pixbuf_inline(PIXBUF_INLINE_COLLECTION);
			break;
		case FORMAT_CLASS_DOCUMENT:
			pixbuf = pixbuf_inline(PIXBUF_INLINE_ICON_PDF);
			break;
		case FORMAT_CLASS_ARCHIVE:
			pixbuf = pixbuf_inline(PIXBUF_INLINE_ARCHIVE);
			break;
		default:
			pixbuf = pixbuf_inline(PIXBUF_INLINE_BROKEN);
		}

	if (!pixbuf)
		{
		pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8,
		                        std::max(requested_width, 1),
		                        std::max(requested_height, 1));
		if (pixbuf) gdk_pixbuf_fill(pixbuf, 0x00000000);
		return pixbuf;
		}

	if (requested_width && requested_height)
		{
		gint w = gdk_pixbuf_get_width(pixbuf);
		gint h = gdk_pixbuf_get_height(pixbuf);

		if (w > requested_width || h > requested_height)
			{
			gint nw;
			gint nh;

			if (pixbuf_scale_aspect(requested_width, requested_height,
			                        w, h, nw, nh))
				{
				GdkPixbuf *tmp;

				tmp = pixbuf;
				pixbuf = gdk_pixbuf_scale_simple(tmp, nw, nh, GDK_INTERP_TILES);
				g_object_unref(G_OBJECT(tmp));
				}
			}
		}
	return pixbuf;
}


/*
 *-----------------------------------------------------------------------------
 * pixbuf rotation
 *-----------------------------------------------------------------------------
 */

GdkPixbuf *pixbuf_apply_orientation(GdkPixbuf *pixbuf, gint orientation)
{
	GdkPixbuf *dest = nullptr;
	g_autoptr(GdkPixbuf) flipped = nullptr;

	switch (orientation)
		{
		case EXIF_ORIENTATION_TOP_LEFT:
			dest = gdk_pixbuf_copy(pixbuf);
			break;
		case EXIF_ORIENTATION_TOP_RIGHT:
			/* mirrored */
			dest = gdk_pixbuf_flip(pixbuf, TRUE);
			break;
		case EXIF_ORIENTATION_BOTTOM_RIGHT:
			/* upside down */
			dest = gdk_pixbuf_rotate_simple(pixbuf, GDK_PIXBUF_ROTATE_UPSIDEDOWN);
			break;
		case EXIF_ORIENTATION_BOTTOM_LEFT:
			/* flipped */
			dest = gdk_pixbuf_flip(pixbuf, FALSE);
			break;
		case EXIF_ORIENTATION_LEFT_TOP:
			flipped = gdk_pixbuf_flip(pixbuf, FALSE);
			dest = gdk_pixbuf_rotate_simple(flipped, GDK_PIXBUF_ROTATE_CLOCKWISE);
			break;
		case EXIF_ORIENTATION_RIGHT_TOP:
			/* rotated -90 (270) */
			dest = gdk_pixbuf_rotate_simple(pixbuf, GDK_PIXBUF_ROTATE_CLOCKWISE);
			break;
		case EXIF_ORIENTATION_RIGHT_BOTTOM:
			flipped = gdk_pixbuf_flip(pixbuf, FALSE);
			dest = gdk_pixbuf_rotate_simple(flipped, GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE);
			break;
		case EXIF_ORIENTATION_LEFT_BOTTOM:
			/* rotated 90 */
			dest = gdk_pixbuf_rotate_simple(pixbuf, GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE);
			break;
		default:
			dest = gdk_pixbuf_copy(pixbuf);
			break;
		}

	return dest;
}


/*
 *-----------------------------------------------------------------------------
 * pixbuf drawing (rectangles)
 *-----------------------------------------------------------------------------
 */

/**
 * @brief Composites the fill color with the existing contents of the pixbuf,
 *        within the specified region, with a proportion set by the alpha (`a`)
 *        parameter.
 * @param pb The `GdkPixbuf` to paint into.
 * @param rect The specified region.
 * @param color Fill color. The color.a is used for compositing.
 *              a=255 is solid (fully the new color).
 *              a=0 is tranparent (fully the original contents).
 */
void pixbuf_draw_rect_fill(GdkPixbuf *pb, GdkRectangle rect, GqColor color)
{
	gboolean has_alpha;
	gint pw;
	gint ph;
	gint prs;
	guchar *p_pix;

	if (!pb) return;

	pw = gdk_pixbuf_get_width(pb);
	ph = gdk_pixbuf_get_height(pb);

	if (rect.x < 0 || rect.x + rect.width > pw) return;
	if (rect.y < 0 || rect.y + rect.height > ph) return;

	has_alpha = gdk_pixbuf_get_has_alpha(pb);
	prs = gdk_pixbuf_get_rowstride(pb);
	p_pix = gdk_pixbuf_get_pixels(pb);

	const auto get_a = [a = color.a](gint, gint){ return a; };

	// TODO(xsdg): Should we do anything about a potential
	// existing alpha value here?

	pixbuf_draw_rect_fill(p_pix, prs, has_alpha, rect, color, get_a);
}

/**
 * @brief Fills the specified region of the pixbuf with the specified color.
 * @param pb The `GdkPixbuf` to paint into.
 * @param x,y Coordinates of the top-left corner of the first region.
 * @param w,h Extent of the first region.
 * @param color Fill color and alpha.
 */
void pixbuf_set_rect_fill(GdkPixbuf *pb,
                          gint x, gint y, gint w, gint h,
                          GqColor color)
{
	gboolean has_alpha;
	gint pw;
	gint ph;
	gint prs;
	guchar *p_pix;
	guchar *pp;
	gint i;
	gint j;

	if (!pb) return;

	pw = gdk_pixbuf_get_width(pb);
	ph = gdk_pixbuf_get_height(pb);

	if (x < 0 || x + w > pw) return;
	if (y < 0 || y + h > ph) return;

	has_alpha = gdk_pixbuf_get_has_alpha(pb);
	prs = gdk_pixbuf_get_rowstride(pb);
	p_pix = gdk_pixbuf_get_pixels(pb);

	const gint p_step = has_alpha ? 4 : 3;

	for (i = 0; i < h; i++)
		{
		pp = p_pix + ((y + i) * prs) + (x * p_step);
		for (j = 0; j < w; j++)
			{
			pixel_set_color(pp, color, has_alpha);
			pp += p_step;
			}
		}
}

/**
 * @brief Draws a rectangular stroke of the specified stroke width and color
 *        around the specified region of the pixbuf.
 * @param pb The `GdkPixbuf` to paint into.
 * @param x,y Coordinates of the top-left corner of the region.
 * @param w,h Extent of the region.
 * @param color Line color and alpha.
 * @param left_width Stroke width of the left edge of the rectangle.
 * @param right_width Stroke width of the right edge of the rectangle.
 * @param top_width Stroke width of the top edge of the rectangle.
 * @param bottom_width Stroke width of the bottom edge of the rectangle.
 */
void pixbuf_set_rect(GdkPixbuf *pb,
                     gint x, gint y, gint w, gint h,
                     GqColor color,
                     gint left_width, gint right_width, gint top_width, gint bottom_width)
{
	// TODO(xsdg): This function has multiple off-by-one errors.  Would be
	// much easier to read (and implement correctly) with temporaries to
	// translate from (x, y, w, h) coordinates to (x1, y1, x2, y2).
	pixbuf_set_rect_fill(pb,
	                     x + left_width, y, w - left_width - right_width, top_width,
	                     color);
	pixbuf_set_rect_fill(pb,
	                     x + w - right_width, y, right_width, h,
	                     color);
	pixbuf_set_rect_fill(pb,
	                     x + left_width, y + h - bottom_width, w - left_width - right_width, bottom_width,
	                     color);
	pixbuf_set_rect_fill(pb,
	                     x, y, left_width, h,
	                     color);
}

/**
 * @brief Sets the specified pixel of the pixbuf to the specified color.
 * @param pb The `GdkPixbuf` to paint into.
 * @param x,y Coordinates of the pixel to set.
 * @param color Color and alpha.
 */
void pixbuf_pixel_set(GdkPixbuf *pb, gint x, gint y, GqColor color)
{
	if (x < 0 || x >= gdk_pixbuf_get_width(pb) ||
	    y < 0 || y >= gdk_pixbuf_get_height(pb)) return;

	guchar *buf = gdk_pixbuf_get_pixels(pb);
	const gboolean has_alpha = gdk_pixbuf_get_has_alpha(pb);
	const gint rowstride = gdk_pixbuf_get_rowstride(pb);

	guchar *p = buf + (y * rowstride) + (x * (has_alpha ? 4 : 3));
	pixel_set_color(p, color, has_alpha);
}


/*
 *-----------------------------------------------------------------------------
 * pixbuf text rendering
 *-----------------------------------------------------------------------------
 */

void pixbuf_draw_layout(GdkPixbuf *dest_pixbuf, PangoLayout *layout,
                        gint x, gint y, GqColor color, gint scale)
{
	const gint width = gdk_pixbuf_get_width(dest_pixbuf);
	const gint height = gdk_pixbuf_get_height(dest_pixbuf);
	cairo_surface_t *surface = pixbuf_to_cairo_surface(dest_pixbuf);
	if (!surface) return;

	cairo_t *cr = cairo_create(surface);

	cairo_scale(cr, scale, scale);
	/* Subpixel antialiasing assumes an opaque display background. */
	cairo_font_options_t *font_options = cairo_font_options_create();
	cairo_get_font_options(cr, font_options);
	cairo_font_options_set_antialias(font_options, CAIRO_ANTIALIAS_GRAY);
	cairo_set_font_options(cr, font_options);
	cairo_font_options_destroy(font_options);
	cairo_move_to(cr, x, y);
	cairo_set_source_rgba(cr, color.r / 255.0, color.g / 255.0, color.b / 255.0, color.a / 255.0);
	pango_cairo_update_layout(cr, layout);
	pango_cairo_show_layout(cr, layout);
	cairo_destroy(cr);

	g_autoptr(GdkPixbuf) src_pixbuf = pixbuf_from_cairo_surface(surface);
	cairo_surface_destroy(surface);
	if (src_pixbuf)
		{
		if (gdk_pixbuf_get_has_alpha(dest_pixbuf))
			{
			gdk_pixbuf_copy_area(src_pixbuf, 0, 0, width, height, dest_pixbuf, 0, 0);
			}
		else
			{
			// Cairo returns RGBA; copying its alpha channel into an RGB tile is invalid.
			gdk_pixbuf_composite(src_pixbuf, dest_pixbuf, 0, 0, width, height,
			                     0, 0, 1, 1, GDK_INTERP_NEAREST, 255);
			}
		}
}

/*
 *-----------------------------------------------------------------------------
 * pixbuf drawing (triangle)
 *-----------------------------------------------------------------------------
 */

/**
 * @brief Computes the bounding box for the specified triangle.
 * @param[in] c1 Coordinates of the first corner of the triangle.
 * @param[in] c2 Coordinates of the second corner of the triangle.
 * @param[in] c3 Coordinates of the third corner of the triangle.
 * @return The computed bounding box.
 */
GdkRectangle util_triangle_bounding_box(GqPoint c1, GqPoint c2, GqPoint c3)
{
	GdkRectangle bounding_box;

	gint x_max;
	std::tie(bounding_box.x, x_max) = std::minmax({c1.x, c2.x, c3.x});
	bounding_box.width = x_max - bounding_box.x;

	gint y_max;
	std::tie(bounding_box.y, y_max) = std::minmax({c1.y, c2.y, c3.y});
	bounding_box.height = y_max - bounding_box.y;

	return bounding_box;
}

/**
 * @brief Draws a filled triangle of the specified color into the pixbuf, constrained
 *        to the specified clip region.
 * @param pb The `GdkPixbuf` to paint into.
 * @param clip Clipping region.
 * @param c1 Coordinates of the first corner of the triangle.
 * @param c2 Coordinates of the second corner of the triangle.
 * @param c3 Coordinates of the third corner of the triangle.
 * @param color Color and alpha.
 */
void pixbuf_draw_triangle(GdkPixbuf *pb, GdkRectangle clip,
                          GqPoint c1, GqPoint c2, GqPoint c3,
                          GqColor color)
{
	gboolean has_alpha;
	gint prs;
	gint fx2;
	gint fy2;
	guchar *p_pix;
	guchar *pp;
	gint p_step;
	gboolean middle = FALSE;

	if (!pb) return;

	GdkRectangle pb_rect;
	if (!pixbuf_clip_region(pb, clip, pb_rect)) return;

	// Determine the bounding box for the triangle.
	GdkRectangle tri_rect = util_triangle_bounding_box(c1, c2, c3);

	// And now clip the triangle bounding box to the pixbuf clipping region.
	GdkRectangle f;
	if (!gdk_rectangle_intersect(&pb_rect, &tri_rect, &f)) return;

	fx2 = f.x + f.width;
	fy2 = f.y + f.height;

	has_alpha = gdk_pixbuf_get_has_alpha(pb);
	prs = gdk_pixbuf_get_rowstride(pb);
	p_pix = gdk_pixbuf_get_pixels(pb);

	p_step = (has_alpha) ? 4 : 3;

	// Ensure that points are ordered by increasing y coordinate.
	std::vector<GqPoint> v{c1, c2, c3};
	std::sort(v.begin(), v.end(), [](const GqPoint &l, const GqPoint &r){ return l.y < r.y; });

	const auto get_slope = [](GqPoint start, GqPoint end)
	{
		gdouble slope = end.y - start.y;
		if (slope) slope = static_cast<gdouble>(end.x - start.x) / slope;
		return slope;
	};

	gdouble slope1 = get_slope(v[0], v[1]);
	GqPoint slope1_start = v[0];
	const gdouble slope2 = get_slope(v[0], v[2]);
	const GqPoint &slope2_start = v[0];

	for (gint y = f.y; y < fy2; y++)
		{
		if (!middle && y > v[1].y)
			{
			slope1 = get_slope(v[1], v[2]);
			slope1_start = v[1];

			middle = TRUE;
			}

		gint x1 = slope1_start.x + (slope1 * (y - slope1_start.y) + 0.5);
		gint x2 = slope2_start.x + (slope2 * (y - slope2_start.y) + 0.5);

		if (x1 > x2)
			{
			std::swap(x1, x2);
			}

		x1 = std::clamp(x1, f.x, fx2);
		x2 = std::clamp(x2, f.x, fx2);

		pp = p_pix + (y * prs) + (x1 * p_step);

		while (x1 < x2)
			{
			pixel_mix_color(pp, color);
			pp += p_step;

			x1++;
			}
		}
}

/*
 *-----------------------------------------------------------------------------
 * pixbuf drawing (line)
 *-----------------------------------------------------------------------------
 */

/**
 * @brief Clips the specified line segment to the specified clipping region.
 * @param[in] clip Clipping region.
 * @param[in,out] x1 Horizontal coordinate of the first endpoint.
 * @param[in,out] y1 Vertical coordinate of the first endpoint.
 * @param[in,out] x2 Horizontal coordinate of the second endpoint.
 * @param[in,out] y2 Vertical coordinate of the second endpoint.
 * @retval FALSE The line segment lies outside of the clipping region.
 * @retval TRUE The clip operation was performed, and the output params were set.
 */
static gboolean util_clip_line(GdkRectangle clip,
                               gdouble &x1, gdouble &y1, gdouble &x2, gdouble &y2)
{
	gboolean flip = FALSE;

	// Normalize: Line endpoint 1 must be farther left.
	if (x1 > x2)
		{
		std::swap(x1, x2);
		std::swap(y1, y2);
		flip = TRUE;
		}

	const gint clip_right = clip.x + clip.width;
	const gint clip_bottom = clip.y + clip.height;

	// Ensure the line horizontally overlaps with the clip region.
	if (x2 < clip.x || x1 > clip_right) return FALSE;

	// Ensure the line vertically overlaps with the clip region.
	// Note that a line can both horizontally and vertically overlap with
	// clipping region, while still being outside of the clipping region.  That
	// case is detected further below.
	if (y1 < y2)
		{
		if (y2 < clip.y || y1 > clip_bottom) return FALSE;
		}
	else
		{
		if (y1 < clip.y || y2 > clip_bottom) return FALSE;
		}

	// TODO(xsdg): Either use ints here, or define a reasonable epsilon to do the
	// right thing if -epsilon < d < 0.  We already guaranteed above that x2 >= x1.
	if (const gdouble d = x2 - x1; d > 0.0)
		{
		const gdouble slope = (y2 - y1) / d;

		// If needed, project (x1, y1) to be horizontally within the clip
		// region, while maintaining the line's slope and y-offset.
		if (x1 < clip.x)
			{
			y1 = y1 + (slope * (clip.x - x1));
			x1 = clip.x;
			}
		// Likewise with (x2, y2).
		if (x2 > clip_right)
			{
			y2 = y2 + (slope * (clip_right - x2));
			x2 = clip_right;
			}
		}

	// Check that any horizontal projections didn't cause the line segment to
	// no longer vertically overlap with the clip region.
	if (y1 < y2)
		{
		if (y2 < clip.y || y1 > clip_bottom) return FALSE;
		}
	else
		{
		if (y1 < clip.y || y2 > clip_bottom) return FALSE;

		// Re-normalize: line endpoint 1 must be farther up.
		std::swap(x1, x2);
		std::swap(y1, y2);
		flip = !flip;
		}

	if (const gdouble d = y2 - y1; d > 0.0)
		{
		const gdouble slope = (x2 - x1) / d;

		// If needed, project (x1, y1) to be vertically within the clip
		// region, while maintaining the line's slope and x-offset.
		if (y1 < clip.y)
			{
			x1 = x1 + (slope * (clip.y - y1));
			y1 = clip.y;
			}
		// Likewise with (x2, y2).
		if (y2 > clip_bottom)
			{
			x2 = x2 + (slope * (clip_bottom - y2));
			y2 = clip_bottom;
			}
		}

	// Set the output params, accounting for any flips that might have
	// happened during normalization.
	if (flip)
		{
		std::swap(x1, x2);
		std::swap(y1, y2);
		}

	return TRUE;
}

/**
 * @brief Draws the sub-segment of the specified line segment that lies within the
 *        clip region into the pixbuf.
 * @param pb The `GdkPixbuf` to paint into.
 * @param clip Clipping region.
 * @param c1 Coordinates of the first point of the line segment.
 * @param c2 Coordinates of the second point of the line segment.
 * @param color Color and alpha.
 */
void pixbuf_draw_line(GdkPixbuf *pb, GdkRectangle clip,
                      GqPoint c1, GqPoint c2, GqColor color)
{
	gboolean has_alpha;
	gint prs;
	guchar *p_pix;
	gint p_step;
	gdouble slope;
	gdouble x;
	gdouble y;
	gint px;
	gint py;

	if (!pb) return;

	GdkRectangle pb_rect;
	if (!pixbuf_clip_region(pb, clip, pb_rect)) return;

	// Clips the specified line segment to the intersecting region from above.
	gdouble rx1 = c1.x;
	gdouble ry1 = c1.y;
	gdouble rx2 = c2.x;
	gdouble ry2 = c2.y;
	if (!util_clip_line(pb_rect, rx1, ry1, rx2, ry2)) return;

	has_alpha = gdk_pixbuf_get_has_alpha(pb);
	prs = gdk_pixbuf_get_rowstride(pb);
	p_pix = gdk_pixbuf_get_pixels(pb);

	p_step = (has_alpha) ? 4 : 3;

	const auto fill_pixel = [pb_rect, p_pix, prs, p_step, &color](gint x, gint y)
	{
		if (x < pb_rect.x || x >= pb_rect.x + pb_rect.width ||
		    y < pb_rect.y || y >= pb_rect.y + pb_rect.height) return;

		guchar *pp = p_pix + (y * prs) + (x * p_step);
		pixel_mix_color(pp, color);
	};

	// We draw the clipped line segment along the longer axis first, and
	// allow the shorter axis to follow.  This is because our raster line segment
	// will contain max(rx2-rx1, ry2-ry1) pixels, and the pixels along the
	// shorter axis may not advance for each cycle (the line is not anti-aliased).
	if (fabs(rx2 - rx1) > fabs(ry2 - ry1))
		{
		if (rx1 > rx2)
			{
			std::swap(rx1, rx2);
			std::swap(ry1, ry2);
			}

		slope = rx2 - rx1;
		if (slope != 0.0) slope = (ry2 - ry1) / slope;
		for (x = rx1; x < rx2; x += 1.0)
			{
			px = static_cast<gint>(x + 0.5);
			py = static_cast<gint>(ry1 + ((x - rx1) * slope) + 0.5);

			fill_pixel(px, py);
			}
		}
	else
		{
		if (ry1 > ry2)
			{
			std::swap(rx1, rx2);
			std::swap(ry1, ry2);
			}

		slope = ry2 - ry1;
		if (slope != 0.0) slope = (rx2 - rx1) / slope;
		for (y = ry1; y < ry2; y += 1.0)
			{
			px = static_cast<gint>(rx1 + ((y - ry1) * slope) + 0.5);
			py = static_cast<gint>(y + 0.5);

			fill_pixel(px, py);
			}
		}
}

/*
 *-----------------------------------------------------------------------------
 * pixbuf drawing (fades and shadows)
 *-----------------------------------------------------------------------------
 */

/**
 * @brief Composites a horizontal or vertical linear gradient into the rectangular
 *        region `fade_rect`.
 * @param p_pix The pixel buffer to paint into.
 * @param prs The pixel row stride (how many pixels per row of the buffer).
 * @param has_alpha TRUE if the p_pix representation is rgba.  FALSE if just rgb.
 * @param s The "center" of the gradient, along the axis defined by `vertical`.
 *          Note that if the center is not along an edge, the gradient will be
 *          symmetric about the center.
 * @param vertical When `TRUE`, the gradient color will vary vertically.  When `FALSE`,
 *                 horizontally.
 * @param border The maximum extent of the gradient, in pixels.
 * @param fade_rect The region.
 * @param color Base color of the gradient.
 *              color.a is the peak alpha value when compositing the gradient.
 *              The alpha varies from this value down to 0 (fully transparent).
 *              Note that any alpha value associated with the original pixel is unmodified.
 */
static void pixbuf_draw_fade_linear(guchar *p_pix, gint prs, gboolean has_alpha,
                                    gint s, gboolean vertical, gint border,
                                    GdkRectangle fade_rect, GqColor color)
{
	const auto get_a = [s, vertical, border, a = color.a](gint x, gint y)
	{
		gint coord = vertical ? x : y;
		gint distance = std::min(border, abs(coord - s));
		return a - (a * distance / border);
	};

	pixbuf_draw_rect_fill(p_pix, prs, has_alpha, fade_rect, color, get_a);
}

/**
 * @brief Composites a radial gradient into the rectangular region `fade_rect`.
 * @param p_pix The pixel buffer to paint into.
 * @param prs The pixel row stride (how many pixels per row of the buffer).
 * @param has_alpha TRUE if the p_pix representation is rgba.  FALSE if just rgb.
 * @param sx,sy The coordinates of the center of the gradient.
 * @param border The max radius, in pixels, of the gradient.  Pixels farther away
 *               from the center than this will be unaffected.
 * @param fade_rect The region.
 * @param color Base color of the gradient.
 *              color.a is the peak alpha value when compositing the gradient.
 *              The alpha varies from this value down to 0 (fully transparent).
 *              Note that any alpha value associated with the original pixel is unmodified.
 */
static void pixbuf_draw_fade_radius(guchar *p_pix, gint prs, gboolean has_alpha,
                                    gint sx, gint sy, gint border,
                                    GdkRectangle fade_rect, GqColor color)
{
	const auto get_a = [sx, sy, border, a = color.a](gint x, gint y)
	{
		gint radius = std::min(border, static_cast<gint>(hypot(x - sx, y - sy)));
		return a - (a * radius / border);
	};

	pixbuf_draw_rect_fill(p_pix, prs, has_alpha, fade_rect, color, get_a);
}

/**
 * @brief Composites a "shaded" region of the specified color and with the
 *        specified size and border gradient width into the clip region of the
 *        specified pixbuf.
 * @param pb The `GdkPixbuf` to paint into.
 * @param clip Clipping region.
 * @param x,y Coordinates of the top-left corner of the shaded region.
 * @param w,h Extent of the shaded region.
 * @param border The thickness, in pixels, of the gradient border around the
 *        fully-shaded region.
 * @param color Shadow base color.
 *              color.a The max shadow composition fraction.
 *              Note that any alpha value of the original pixel will remain untouched.
 */
void pixbuf_draw_shadow(GdkPixbuf *pb, GdkRectangle clip,
                        gint x, gint y, gint w, gint h,
                        gint border, GqColor color)
{
	gint has_alpha;
	gint prs;
	guchar *p_pix;

	if (!pb) return;

	GdkRectangle pb_rect;
	if (!pixbuf_clip_region(pb, clip, pb_rect)) return;

	has_alpha = gdk_pixbuf_get_has_alpha(pb);
	prs = gdk_pixbuf_get_rowstride(pb);
	p_pix = gdk_pixbuf_get_pixels(pb);

	// Composites the specified color into the rectangle specified by x, y, w, h,
	// as contracted by `border` pixels, with a composition fraction that's defined
	// by the supplied `a` parameter.
	const GdkRectangle contracted_rect{x + border, y + border, w - (border * 2), h - (border * 2)};
	if (GdkRectangle f; gdk_rectangle_intersect(&contracted_rect, &pb_rect, &f))
		{
		pixbuf_draw_rect_fill(pb, f, color);
		}

	if (border < 1) return;

	// Draws linear gradients along each of the 4 edges.
	const auto draw_fade_linear_if_intersect = [&pb_rect, p_pix, prs, has_alpha, border, color](GdkRectangle rect, gint s, gboolean vertical)
	{
		GdkRectangle fade_rect;
		if (!gdk_rectangle_intersect(&rect, &pb_rect, &fade_rect)) return;

		pixbuf_draw_fade_linear(p_pix, prs, has_alpha,
		                        s, vertical, border,
		                        fade_rect, color);
	};

	draw_fade_linear_if_intersect({x, y + border, border, h - (border * 2)}, x + border, TRUE);
	draw_fade_linear_if_intersect({x + w - border, y + border, border, h - (border * 2)}, x + w - border, TRUE);
	draw_fade_linear_if_intersect({x + border, y, w - (border * 2), border}, y + border, FALSE);
	draw_fade_linear_if_intersect({x + border, y + h - border, w - (border * 2), border}, y + h - border, FALSE);

	// Draws radial gradients at each of the 4 corners.
	const auto draw_fade_radius_if_intersect = [&pb_rect, p_pix, prs, has_alpha, border, color](GdkRectangle rect, gint sx, gint sy)
	{
		GdkRectangle fade_rect;
		if (!gdk_rectangle_intersect(&rect, &pb_rect, &fade_rect)) return;

		pixbuf_draw_fade_radius(p_pix, prs, has_alpha,
		                        sx, sy, border,
		                        fade_rect, color);
	};

	draw_fade_radius_if_intersect({x, y, border, border}, x + border, y + border);
	draw_fade_radius_if_intersect({x + w - border, y, border, border}, x + w - border, y + border);
	draw_fade_radius_if_intersect({x, y + h - border, border, border}, x + border, y + h - border);
	draw_fade_radius_if_intersect({x + w - border, y + h - border, border, border}, x + w - border, y + h - border);
}


/*
 *-----------------------------------------------------------------------------
 * pixbuf color alterations
 *-----------------------------------------------------------------------------
 */

/**
 * @brief Sets the r, g, and b values for each pixel within the specified region
 *        of the pixbuf the average of the original values for that pixel.
 * @param pb The `GdkPixbuf` to paint into.
 * @param x,y Coordinates of the top-left corner of the region.
 * @param w,h Extent of the region.
 */
void pixbuf_desaturate_rect(GdkPixbuf *pb,
			    gint x, gint y, gint w, gint h)
{
	gboolean has_alpha;
	gint pw;
	gint ph;
	gint prs;
	guchar *p_pix;
	guchar *pp;
	gint i;
	gint j;

	if (!pb) return;

	pw = gdk_pixbuf_get_width(pb);
	ph = gdk_pixbuf_get_height(pb);

	if (x < 0 || x + w > pw) return;
	if (y < 0 || y + h > ph) return;

	has_alpha = gdk_pixbuf_get_has_alpha(pb);
	prs = gdk_pixbuf_get_rowstride(pb);
	p_pix = gdk_pixbuf_get_pixels(pb);

	const gint p_step = has_alpha ? 4 : 3;

	for (i = 0; i < h; i++)
		{
		pp = p_pix + ((y + i) * prs) + (x * p_step);
		for (j = 0; j < w; j++)
			{
			guint8 grey;

			grey = (pp[0] + pp[1] + pp[2]) / 3;
			pp[0] = grey;
			pp[1] = grey;
			pp[2] = grey;
			pp += p_step;
			}
		}
}

/*
 *-----------------------------------------------------------------------------
 * pixbuf highlight under/over exposure
 *-----------------------------------------------------------------------------
 */

/**
 * @brief Sets each full-black `(0, 0, 0)` or full-white `(255, 255, 255)` pixel in the
 *        specified pixbuf region to full-red `(255, 0, 0)`.  Does not change alpha.
 * @param pb The `GdkPixbuf` to paint into.
 * @param x,y Coordinates of the top-left corner of the first region.
 * @param w,h Extent of the first region.
 */
 void pixbuf_highlight_overunderexposed(GdkPixbuf *pb, gint x, gint y, gint w, gint h)
{
	gboolean has_alpha;
	gint pw;
	gint ph;
	gint prs;
	guchar *p_pix;
	guchar *pp;
	gint i;
	gint j;

	if (!pb) return;

	pw = gdk_pixbuf_get_width(pb);
	ph = gdk_pixbuf_get_height(pb);

	if (x < 0 || x + w > pw) return;
	if (y < 0 || y + h > ph) return;

	has_alpha = gdk_pixbuf_get_has_alpha(pb);
	prs = gdk_pixbuf_get_rowstride(pb);
	p_pix = gdk_pixbuf_get_pixels(pb);

	const gint p_step = has_alpha ? 4 : 3;
	constexpr GqColor full_red{ 255, 0, 0, 0 };

	for (i = 0; i < h; i++)
		{
		pp = p_pix + ((y + i) * prs) + (x * p_step);
		for (j = 0; j < w; j++)
			{
			if (pp[0] == 255 || pp[1] == 255 || pp[2] == 255 || pp[0] == 0 || pp[1] == 0 || pp[2] == 0)
				{
				pixel_set_color(pp, full_red, FALSE);
				}
			pp += p_step;
			}
		}
}

/*
 *-----------------------------------------------------------------------------
 * pixbuf ignore alpha
 *-----------------------------------------------------------------------------
*/

/**
 * @brief Sets the alpha channel to 255 (fully opaque) for every pixel in the specified
 *        pixbuf region.
 * @param pb The `GdkPixbuf` to paint into.
 * @param x,y Coordinates of the top-left corner of the first region.
 * @param w,h Extent of the first region.
 */
void pixbuf_ignore_alpha_rect(GdkPixbuf *pb,
			      gint x, gint y, gint w, gint h)
{
   gboolean has_alpha;
   gint pw;
   gint ph;
   gint prs;
   guchar *p_pix;
   guchar *pp;
   gint i;
   gint j;

   if (!pb) return;

   pw = gdk_pixbuf_get_width(pb);
   ph = gdk_pixbuf_get_height(pb);

   if (x < 0 || x + w > pw) return;
   if (y < 0 || y + h > ph) return;

   has_alpha = gdk_pixbuf_get_has_alpha(pb);
   if (!has_alpha) return;

   prs = gdk_pixbuf_get_rowstride(pb);
   p_pix = gdk_pixbuf_get_pixels(pb);

   for (i = 0; i < h; i++)
       {
       pp = p_pix + ((y + i) * prs) + (x * 4 );
       for (j = 0; j < w; j++)
           {
           pp[3] = 0xff;
           pp+=4;
           }
       }
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
