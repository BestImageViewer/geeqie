/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "pixbuf-renderer.h"

#include <cstring>

#include <cairo.h>

#include "gtest/gtest.h"

#include "options.h"

namespace
{

TEST(ImageLoupe, CropsOriginalPixelsWithEveryOrientationAndColorCorrection)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	g_autoptr(GtkWidget) widget = GTK_WIDGET(g_object_ref_sink(pixbuf_renderer_new()));
	auto *pr = PIXBUF_RENDERER(widget);
	g_autoptr(GdkPixbuf) source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 8, 6);
	for (gint y = 0; y < 6; ++y)
		{
		for (gint x = 0; x < 8; ++x)
			{
			auto *pixel = gdk_pixbuf_get_pixels(source) + y * gdk_pixbuf_get_rowstride(source) + x * 4;
			pixel[0] = y * 8 + x;
			pixel[1] = 0;
			pixel[2] = 0;
			pixel[3] = 255;
			}
		}
	pixbuf_renderer_set_pixbuf(pr, source, -4.0);
	for (gint orientation = 1; orientation <= 8; ++orientation)
		{
		SCOPED_TRACE(orientation);
		pixbuf_renderer_set_orientation(pr, orientation);
		g_autofree gchar *value = g_strdup_printf("%d", orientation);
		gdk_pixbuf_remove_option(source, "orientation");
		gdk_pixbuf_set_option(source, "orientation", value);
		g_autoptr(GdkPixbuf) oriented = gdk_pixbuf_apply_embedded_orientation(source);
		for (const gint x : {0, gdk_pixbuf_get_width(oriented) - 3})
			{
			for (const gint y : {0, gdk_pixbuf_get_height(oriented) - 2})
				{
				g_autoptr(GdkPixbuf) region = pixbuf_renderer_get_loupe_region(pr, {x, y, 3, 2});
				ASSERT_NE(region, nullptr);
				ASSERT_EQ(gdk_pixbuf_get_width(region), 3);
				ASSERT_EQ(gdk_pixbuf_get_height(region), 2);
				for (gint row = 0; row < 2; ++row)
					{
					EXPECT_EQ(std::memcmp(gdk_pixbuf_read_pixels(region) + row * gdk_pixbuf_get_rowstride(region),
					                      gdk_pixbuf_read_pixels(oriented) + (y + row) * gdk_pixbuf_get_rowstride(oriented) + x * 4, 12), 0);
					}
				}
			}
		}
	pixbuf_renderer_set_post_process_func(pr,
	    [](PixbufRenderer *, GdkPixbuf **pixbuf, gint x, gint y, gint width, gint height)
	    {
		EXPECT_EQ(x, 0);
		EXPECT_EQ(y, 0);
		EXPECT_EQ(width, 3);
		EXPECT_EQ(height, 2);
		gdk_pixbuf_fill(*pixbuf, 0xabcdefFF);
	    }, TRUE);
	g_autoptr(GdkPixbuf) corrected = pixbuf_renderer_get_loupe_region(pr, {1, 1, 3, 2});
	ASSERT_NE(corrected, nullptr);
	EXPECT_EQ(gdk_pixbuf_read_pixels(corrected)[0], 0xab);
	EXPECT_EQ(gdk_pixbuf_read_pixels(source)[0], 0);
	EXPECT_EQ(gdk_pixbuf_read_pixels(source)[4], 1);
	EXPECT_EQ(pixbuf_renderer_get_loupe_region(pr, {-1, 0, 3, 2}), nullptr);
	EXPECT_EQ(pixbuf_renderer_get_loupe_region(pr, {0, 0, 30, 2}), nullptr);
	pixbuf_renderer_set_pixbuf(pr, nullptr, 1.0);
	EXPECT_EQ(pixbuf_renderer_get_loupe_region(pr, {0, 0, 3, 2}), nullptr);
}

TEST(ImageLoupe, FollowsImageWhenMovingIntoAndOutOfFullscreen)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	g_autoptr(GtkWidget) first = GTK_WIDGET(g_object_ref_sink(pixbuf_renderer_new()));
	g_autoptr(GtkWidget) second = GTK_WIDGET(g_object_ref_sink(pixbuf_renderer_new()));
	auto *source = PIXBUF_RENDERER(first);
	auto *destination = PIXBUF_RENDERER(second);
	EXPECT_FALSE(source->loupe_enabled);
	pixbuf_renderer_set_loupe(source, TRUE);
	pixbuf_renderer_move(destination, source);
	EXPECT_TRUE(destination->loupe_enabled);
	pixbuf_renderer_set_loupe(destination, FALSE);
	pixbuf_renderer_move(source, destination);
	EXPECT_FALSE(source->loupe_enabled);
}

TEST(ImageLoupe, ShowsNearThePointerAndHidesOutsideTheImage)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	g_autoptr(GtkWidget) widget = GTK_WIDGET(g_object_ref_sink(pixbuf_renderer_new()));
	auto *pr = PIXBUF_RENDERER(widget);
	gtk_widget_allocate(widget, 500, 500, -1, nullptr);
	g_autoptr(GdkPixbuf) source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 2000, 2000);
	gdk_pixbuf_fill(source, 0xff0000ff);
	pixbuf_renderer_set_pixbuf(pr, source, -2.0);
	pr->mouse = {100, 100};
	const auto border_pixel = [&]()
		{
		auto *snapshot = gtk_snapshot_new();
		GTK_WIDGET_GET_CLASS(widget)->snapshot(widget, snapshot);
		g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
		if (!node) return 0U;
		auto *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 500, 500);
		auto *cr = cairo_create(surface);
		gsk_render_node_draw(node, cr);
		cairo_destroy(cr);
		cairo_surface_flush(surface);
		// The white inner border is one pixel outside the lens at pointer + 24.
		const auto pixel = *reinterpret_cast<const guint32 *>(cairo_image_surface_get_data(surface) +
		    124 * cairo_image_surface_get_stride(surface) + 123 * 4);
		cairo_surface_destroy(surface);
		return pixel;
		};
	EXPECT_NE(border_pixel(), 0xffffffffU);
	pixbuf_renderer_set_loupe(pr, TRUE);
	EXPECT_EQ(border_pixel(), 0xffffffffU);
	pr->mouse = {-1, -1};
	EXPECT_NE(border_pixel(), 0xffffffffU);
	pr->mouse = {100, 100};
	pixbuf_renderer_set_loupe(pr, FALSE);
	EXPECT_NE(border_pixel(), 0xffffffffU);
}

} // namespace
