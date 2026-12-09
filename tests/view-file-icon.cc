/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "cache.h"
#include "filedata.h"
#include "filefilter.h"
#include "options.h"
#include "thumb.h"
#include "view-file.h"
#include "view-file/view-file-icon.h"
#include "view-file/view-file-thumbnail.h"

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

TEST(FileIconView, ScaleNotificationReloadsUndersizedThumbnailsWhileIdleAndLoading)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	filter_add_defaults();
	filter_rebuild();
	struct RestoreOptions
	{
		decltype(options->thumbnails) saved = options->thumbnails;
		~RestoreOptions() { options->thumbnails = saved; }
	} restore_options;
	options->thumbnails.size = {192, 144};
	options->thumbnails.spec_standard = TRUE;
	options->thumbnails.enable_caching = TRUE;
	options->thumbnails.cache_into_dirs = FALSE;
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-icon-scale-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *path = g_build_filename(directory, "image.png", nullptr);
	g_autoptr(GdkPixbuf) source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1152, 768);
	gdk_pixbuf_fill(source, 0x2040c0ff);
	ASSERT_TRUE(gdk_pixbuf_save(source, path, "png", nullptr, nullptr));
	auto fd = FileData::new_group(path);
	auto dir_fd = FileData::new_dir(directory);
	std::unique_ptr<GtkWidget, void (*)(GtkWidget *)> window(gtk_window_new(),
		+[](GtkWidget *widget) { gtk_window_destroy(GTK_WINDOW(widget)); });
	gtk_window_set_default_size(GTK_WINDOW(window.get()), 600, 400);
	auto *vf = vf_new(FILEVIEW_ICON, nullptr);
	gtk_window_set_child(GTK_WINDOW(window.get()), vf->widget);
	ASSERT_TRUE(vf_set_fd(vf, dir_fd));
	gtk_window_present(GTK_WINDOW(window.get()));
	drain_events();
	gint width;
	gint height;
	vf_thumb_request_size(vf, width, height);

	for (bool loading : {false, true})
		{
		// Represent a thumbnail left over from a lower display scale.
		g_clear_object(&fd->thumb_pixbuf);
		fd->thumb_pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 48, 32);
		gdk_pixbuf_fill(fd->thumb_pixbuf, 0xff0000ff);
		thumb_pixbuf_set_requested_size(fd->thumb_pixbuf, 48, 36);
		vf_set_thumb_fd(vf, fd);
		if (loading)
			{
			// Loads start once the view update scheduled by the rebuild runs.
			vf_thumb_update(vf);
			const gint64 start_deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
			while (!vf->thumbs_running && g_get_monotonic_time() < start_deadline)
				{
				g_main_context_iteration(nullptr, TRUE);
				}
			EXPECT_TRUE(vf->thumbs_running);
			}
		// Exercise the monitor-scale notification, including during a pending load.
		g_object_notify(G_OBJECT(vf->listview), "scale-factor");
		const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
		do
			{
			g_main_context_iteration(nullptr, FALSE);
			g_usleep(1000);
			}
		while ((!thumb_pixbuf_satisfies(fd->thumb_pixbuf, width, height) || vf->thumbs_running) &&
		       g_get_monotonic_time() < deadline);
		ASSERT_NE(fd->thumb_pixbuf, nullptr);
		EXPECT_TRUE(thumb_pixbuf_satisfies(fd->thumb_pixbuf, width, height));
		EXPECT_EQ(gdk_pixbuf_get_width(fd->thumb_pixbuf), width);
		// Scaling an existing standard cache can round the aspect ratio by one pixel.
		EXPECT_NEAR(gdk_pixbuf_get_height(fd->thumb_pixbuf), width * 2 / 3, 1);
		EXPECT_FALSE(vf->thumbs_running);
		std::vector<std::pair<int, int>> sizes;
		collect_thumbnail_sizes(vf->widget, sizes);
		ASSERT_EQ(sizes.size(), 1U);
		EXPECT_EQ(sizes[0].first, 192);
		EXPECT_NEAR(sizes[0].second, 128, 1);
		}
	window.reset();
	cache_remove_thumbnails(path);
	g_unlink(path);
	g_rmdir(directory);
}

TEST(FileIconView, ThumbnailsLoadInParallel)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	setup_default_options(options);
	filter_add_defaults();
	filter_rebuild();
	ASSERT_GE(vf_thumbnail_max_loads(), 2U);

	g_autofree gchar *directory = g_dir_make_tmp("geeqie-icon-parallel-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	std::vector<std::string> paths;
	for (gint i = 0; i < 8; ++i)
		{
		g_autofree gchar *name = g_strdup_printf("image-%d.png", i);
		g_autofree gchar *path = g_build_filename(directory, name, nullptr);
		g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 900, 600);
		gdk_pixbuf_fill(pixbuf, 0x204080ff + (i << 8));
		ASSERT_TRUE(gdk_pixbuf_save(pixbuf, path, "png", nullptr, nullptr));
		paths.emplace_back(path);
		}

	auto *window = gtk_window_new();
	gtk_window_set_default_size(GTK_WINDOW(window), 1200, 900);
	auto *vf = vf_new(FILEVIEW_ICON, nullptr);
	gtk_window_set_child(GTK_WINDOW(window), vf->widget);
	gtk_window_present(GTK_WINDOW(window));
	FileData *dir_fd = file_data_new_dir(directory);
	ASSERT_TRUE(vf_set_fd(vf, dir_fd));

	// Several new thumbnails are generated at once, within the limit.
	gsize most_loads = 0;
	const gint64 deadline = g_get_monotonic_time() + (20 * G_TIME_SPAN_SECOND);
	gint request_width = 0;
	gint request_height = 0;
	const auto all_loaded = [&]()
	{
		vf_thumb_request_size(vf, request_width, request_height);
		if (vf_count(vf) != paths.size()) return false;
		for (GList *work = vf->list; work; work = work->next)
			{
			auto *fd = static_cast<FileData *>(work->data);
			if (!thumb_pixbuf_satisfies(fd->thumb_pixbuf, request_width, request_height)) return false;
			}
		return true;
	};
	while (g_get_monotonic_time() < deadline && !all_loaded())
		{
		g_main_context_iteration(nullptr, FALSE);
		most_loads = std::max(most_loads, vf_thumbnail_loads(vf));
		g_usleep(500);
		}
	EXPECT_TRUE(all_loaded());
	EXPECT_GT(most_loads, 1U);
	EXPECT_LE(most_loads, vf_thumbnail_max_loads());

	// Stopping cancels every running load.
	vf_thumb_stop(vf);
	EXPECT_EQ(vf_thumbnail_loads(vf), 0U);

	gtk_window_destroy(GTK_WINDOW(window));
	file_data_unref(dir_fd);
	for (const auto &path : paths)
		{
		cache_remove_thumbnails(path.c_str());
		g_unlink(path.c_str());
		}
	g_rmdir(directory);
}

TEST(FileIconView, VisibleThumbnailsLoadFirstAroundTheSelection)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	setup_default_options(options);
	filter_add_defaults();
	filter_rebuild();

	g_autofree gchar *directory = g_dir_make_tmp("geeqie-icon-order-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	constexpr gint count = 240;
	constexpr gint selected_index = 220;
	std::vector<std::string> paths;
	for (gint i = 0; i < count; ++i)
		{
		g_autofree gchar *name = g_strdup_printf("image-%03d.png", i);
		g_autofree gchar *path = g_build_filename(directory, name, nullptr);
		g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 400, 300);
		gdk_pixbuf_fill(pixbuf, 0x204080ff + (i << 8));
		ASSERT_TRUE(gdk_pixbuf_save(pixbuf, path, "png", nullptr, nullptr));
		paths.emplace_back(path);
		}

	auto *window = gtk_window_new();
	gtk_window_set_default_size(GTK_WINDOW(window), 1200, 900);
	auto *vf = vf_new(FILEVIEW_ICON, nullptr);
	gtk_window_set_child(GTK_WINDOW(window), vf->widget);
	gtk_window_present(GTK_WINDOW(window));
	drain_events();

	// As the layout does when opening a folder with a remembered selection.
	FileData *dir_fd = file_data_new_dir(directory);
	ASSERT_TRUE(vf_set_fd(vf, dir_fd));
	FileData *selected = vf_index_get_data(vf, selected_index);
	ASSERT_NE(selected, nullptr);
	vf_select_by_fd(vf, selected);

	gint request_width = 0;
	gint request_height = 0;
	std::vector<gint> order;
	std::vector<bool> seen(count, false);
	const gint64 deadline = g_get_monotonic_time() + (30 * G_TIME_SPAN_SECOND);
	while (g_get_monotonic_time() < deadline && order.size() < 40)
		{
		g_main_context_iteration(nullptr, FALSE);
		vf_thumb_request_size(vf, request_width, request_height);
		for (gint i = 0; i < count; ++i)
			{
			if (seen[i]) continue;
			auto *fd = vf_index_get_data(vf, i);
			if (fd && thumb_pixbuf_satisfies(fd->thumb_pixbuf, request_width, request_height))
				{
				seen[i] = true;
				order.push_back(i);
				}
			}
		g_usleep(200);
		}

	std::vector<gint> visible;
	for (auto *fd : vficon_thumb_visible(vf)) visible.push_back(vf_index_by_fd(vf, fd));
	std::sort(visible.begin(), visible.end());
	ASSERT_FALSE(visible.empty());
	EXPECT_LE(visible.front(), selected_index);
	EXPECT_GE(visible.back(), selected_index);
	ASSERT_GE(order.size(), vf_thumbnail_max_loads());
	for (gsize i = 0; i < vf_thumbnail_max_loads(); ++i)
		{
		EXPECT_TRUE(std::binary_search(visible.begin(), visible.end(), order[i])) << "load " << i << " was file " << order[i] << ", visible "
		                                                                       << visible.front() << "-" << visible.back();
		}

	vf_thumb_stop(vf);
	gtk_window_destroy(GTK_WINDOW(window));
	file_data_unref(dir_fd);
	for (const auto &path : paths)
		{
		cache_remove_thumbnails(path.c_str());
		g_unlink(path.c_str());
		}
	g_rmdir(directory);
}

} // namespace
