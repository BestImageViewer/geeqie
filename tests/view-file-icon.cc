/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <algorithm>
#include <utility>
#include <vector>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "filedata.h"
#include "filefilter.h"
#include "options.h"
#include "thumb.h"
#include "view-file.h"

namespace
{

void drain_events()
{
	for (int i = 0; i < 200; ++i)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_usleep(1000);
		}
}

void collect_thumbnail_sizes(GtkWidget *widget, std::vector<std::pair<int, int>> &sizes)
{
	if (GTK_IS_PICTURE(widget))
		{
		if (auto *paintable = gtk_picture_get_paintable(GTK_PICTURE(widget)))
			{
			sizes.emplace_back(gdk_paintable_get_intrinsic_width(paintable), gdk_paintable_get_intrinsic_height(paintable));
			}
		}
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
		collect_thumbnail_sizes(child, sizes);
		}
}

TEST(FileIconView, HighResolutionThumbnailsKeepTheirLogicalSize)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	setup_default_options(options);
	filter_add_defaults();
	filter_rebuild();
	const auto saved_size = options->thumbnails.size;
	options->thumbnails.size = {96, 72};

	g_autofree gchar *directory = g_dir_make_tmp("geeqie-icon-view-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *large_path = g_build_filename(directory, "large.jpg", nullptr);
	g_autofree gchar *small_path = g_build_filename(directory, "small.jpg", nullptr);

	// Thumbnails already loaded for a display with twice the scale, and of a small image.
	const auto preload = [](const gchar *path, gint width, gint height)
	{
		EXPECT_TRUE(g_file_set_contents(path, "", 0, nullptr));
		FileData *fd = file_data_new_group(path);
		g_clear_object(&fd->thumb_pixbuf);
		fd->thumb_pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, width, height);
		gdk_pixbuf_fill(fd->thumb_pixbuf, 0x808080ff);
		thumb_pixbuf_set_requested_size(fd->thumb_pixbuf, 192, 144);
		return fd;
	};
	FileData *large = preload(large_path, 192, 128);
	FileData *small = preload(small_path, 40, 30);

	auto *window = gtk_window_new();
	gtk_window_set_default_size(GTK_WINDOW(window), 600, 400);
	auto *vf = vf_new(FILEVIEW_ICON, nullptr);
	gtk_window_set_child(GTK_WINDOW(window), vf->widget);
	FileData *dir_fd = file_data_new_dir(directory);
	ASSERT_TRUE(vf_set_fd(vf, dir_fd));
	gtk_window_present(GTK_WINDOW(window));
	drain_events();

	// Thumbnails are loaded at the display scale.
	gint request_width = 0;
	gint request_height = 0;
	vf_thumb_request_size(vf, request_width, request_height);
	const gint scale = gtk_widget_get_scale_factor(vf->listview);
	EXPECT_EQ(request_width, 96 * scale);
	EXPECT_EQ(request_height, 72 * scale);

	// The large thumbnail fits the configured size; the small image keeps its own.
	std::vector<std::pair<int, int>> sizes;
	collect_thumbnail_sizes(vf->widget, sizes);
	std::sort(sizes.begin(), sizes.end());
	const std::vector<std::pair<int, int>> expected{{40, 30}, {96, 64}};
	EXPECT_EQ(sizes, expected);

	gtk_window_destroy(GTK_WINDOW(window));
	file_data_unref(dir_fd);
	file_data_unref(large);
	file_data_unref(small);
	g_unlink(large_path);
	g_unlink(small_path);
	g_rmdir(directory);
	options->thumbnails.size = saved_size;
}

} // namespace
