/*
 * Copyright (C) 2024 The Geeqie Team
 *
 * Author: Omari Stephens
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
 *
 *
 * Unit tests for pixbuf-util.cc
 *
 */

#include "gtest/gtest.h"

#include <gtk/gtk.h>
#include <pango/pangocairo.h>

#include "gq-color.h"
#include "pixbuf-util.h"

namespace {

TEST(PixbufToCairoSurface, PreservesColorsAndAlpha)
{
	for (bool has_alpha : {false, true})
		{
		g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, has_alpha, 8, 3, 2);
		gdk_pixbuf_fill(pixbuf, 0x4080c080);
		cairo_surface_t *surface = pixbuf_to_cairo_surface(pixbuf);
		ASSERT_NE(surface, nullptr);
		g_autoptr(GdkPixbuf) result = pixbuf_from_cairo_surface(surface);
		cairo_surface_destroy(surface);
		ASSERT_NE(result, nullptr);
		for (gint y = 0; y < 2; y++)
			{
			for (gint x = 0; x < 3; x++)
				{
				const guchar *pixel = gdk_pixbuf_get_pixels(result) + y * gdk_pixbuf_get_rowstride(result) + x * 4;
				EXPECT_NEAR(pixel[0], 64, 1);
				EXPECT_NEAR(pixel[1], 128, 1);
				EXPECT_NEAR(pixel[2], 192, 1);
				EXPECT_EQ(pixel[3], has_alpha ? 128 : 255);
				}
			}
		}
}

TEST(PixbufFromCairoSurface, ConvertsPremultipliedArgbToRgba)
{
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(surface);
	cairo_set_source_rgba(cr, 0.25, 0.5, 0.75, 0.5);
	cairo_paint(cr);
	cairo_destroy(cr);

	g_autoptr(GdkPixbuf) pixbuf = pixbuf_from_cairo_surface(surface);
	cairo_surface_destroy(surface);

	ASSERT_NE(pixbuf, nullptr);
	const guchar *pixels = gdk_pixbuf_get_pixels(pixbuf);
	EXPECT_NEAR(pixels[0], 64, 1);
	EXPECT_NEAR(pixels[1], 128, 1);
	EXPECT_NEAR(pixels[2], 191, 1);
	EXPECT_NEAR(pixels[3], 128, 1);
}

TEST(PixbufDrawLayout, DrawsFileInformationOnRgbBackground)
{
	PangoContext *context = pango_font_map_create_context(pango_cairo_font_map_get_default());
	g_autoptr(PangoLayout) layout = pango_layout_new(context);
	g_object_unref(context);
	pango_layout_set_markup(layout, "<span font_desc='Sans 16'>Filename: image.jpg</span>", -1);
	g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 300, 60);
	gdk_pixbuf_fill(pixbuf, 0xffffe1ff);

	pixbuf_draw_layout(pixbuf, layout, 2, 2, {0, 0, 0, 225});

	bool found_text = false;
	const guchar *pixels = gdk_pixbuf_get_pixels(pixbuf);
	const gint stride = gdk_pixbuf_get_rowstride(pixbuf);
	for (gint y = 0; y < 60; y++)
		{
		for (gint x = 0; x < 300; x++)
			{
			const guchar *pixel = pixels + y * stride + x * 3;
			if (pixel[0] < 100 && pixel[1] < 100 && pixel[2] < 100) found_text = true;
			}
		}
	EXPECT_TRUE(found_text);
	EXPECT_EQ(pixels[0], 255);
	EXPECT_EQ(pixels[1], 255);
	EXPECT_EQ(pixels[2], 225);
}

TEST(PixbufDrawLayout, KeepsAntialiasedTextColorOnTransparentBackground)
{
	PangoContext *context = pango_font_map_create_context(pango_cairo_font_map_get_default());
	g_autoptr(PangoLayout) layout = pango_layout_new(context);
	g_object_unref(context);
	pango_layout_set_markup(layout, "<span font_desc='Sans 16'>Overlay</span>", -1);
	g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 200, 60);
	gdk_pixbuf_fill(pixbuf, 0);

	pixbuf_draw_layout(pixbuf, layout, 2, 2, {255, 255, 255, 128});

	gboolean found_edge = FALSE;
	const guchar *pixels = gdk_pixbuf_get_pixels(pixbuf);
	const gint stride = gdk_pixbuf_get_rowstride(pixbuf);
	for (gint y = 0; y < 60; y++)
		{
		for (gint x = 0; x < 200; x++)
			{
			const guchar *pixel = pixels + (y * stride) + (x * 4);
			EXPECT_LE(pixel[3], 128);
			if (pixel[3] > 0 && pixel[3] < 128)
				{
				found_edge = TRUE;
				EXPECT_EQ(pixel[0], 255);
				EXPECT_EQ(pixel[1], 255);
				EXPECT_EQ(pixel[2], 255);
				}
			}
		}
	EXPECT_TRUE(found_edge);
}

TEST(PixbufToSizedPaintable, ReportsLogicalSizeAndDrawsAtRequestedSize)
{
	EXPECT_EQ(pixbuf_to_sized_paintable(nullptr, 10, 10), nullptr);

	// A thumbnail rendered at twice the logical size, as for a HiDPI display.
	g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 192, 128);
	gdk_pixbuf_fill(pixbuf, 0xff0000ff);
	g_autoptr(GdkPaintable) paintable = pixbuf_to_sized_paintable(pixbuf, 96, 64);
	ASSERT_NE(paintable, nullptr);
	EXPECT_EQ(gdk_paintable_get_intrinsic_width(paintable), 96);
	EXPECT_EQ(gdk_paintable_get_intrinsic_height(paintable), 64);
	EXPECT_DOUBLE_EQ(gdk_paintable_get_intrinsic_aspect_ratio(paintable), 1.5);
	EXPECT_EQ(gdk_paintable_get_flags(paintable), GDK_PAINTABLE_STATIC_SIZE | GDK_PAINTABLE_STATIC_CONTENTS);

	// The full texture is drawn into the area it is given.
	GtkSnapshot *snapshot = gtk_snapshot_new();
	gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), 96, 64);
	g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
	ASSERT_NE(node, nullptr);
	graphene_rect_t bounds;
	gsk_render_node_get_bounds(node, &bounds);
	EXPECT_FLOAT_EQ(bounds.size.width, 96);
	EXPECT_FLOAT_EQ(bounds.size.height, 64);
}

}  // anonymous namespace

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
