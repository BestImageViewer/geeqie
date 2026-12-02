/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <config.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "color-man.h"
#include "filedata.h"
#include "filefilter.h"
#include "image-load.h"
#include "image.h"
#include "layout-image.h"
#include "layout.h"
#include "options.h"

#if HAVE_LCMS
namespace
{

GdkPixbuf *solid_pixbuf()
{
	GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 16, 16);
	gdk_pixbuf_fill(pixbuf, 0xff0000ff);
	return pixbuf;
}

class ImageColorProfile : public testing::Test
{
protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		saved_enabled = options->color_profile.enabled;
		saved_input_type = options->color_profile.input_type;
		saved_use_image = options->color_profile.use_image;
		options->color_profile.enabled = TRUE;
		options->color_profile.input_type = COLOR_PROFILE_SRGB;
		options->color_profile.use_image = FALSE;
	}

	void TearDown() override
	{
		if (!options) return;
		options->color_profile.enabled = saved_enabled;
		options->color_profile.input_type = saved_input_type;
		options->color_profile.use_image = saved_use_image;
	}

	gboolean saved_enabled = FALSE;
	gint saved_input_type = 0;
	gboolean saved_use_image = FALSE;
};

TEST_F(ImageColorProfile, StandaloneImageIsColorCorrected)
{
	auto *imd = image_new(FALSE);
	g_object_ref_sink(imd->widget);
	image_color_profile_set(imd, COLOR_PROFILE_SRGB, FALSE);
	image_color_profile_set_use(imd, TRUE);

	g_autoptr(GdkPixbuf) pixbuf = solid_pixbuf();
	image_change_pixbuf(imd, pixbuf, 1.0, FALSE);
	EXPECT_NE(imd->cm, nullptr);

	g_object_unref(imd->widget);
}

TEST_F(ImageColorProfile, AnimationsAreNotColorCorrected)
{
	auto *imd = image_new(FALSE);
	g_object_ref_sink(imd->widget);
	image_color_profile_set(imd, COLOR_PROFILE_SRGB, FALSE);
	image_color_profile_set_use(imd, TRUE);

	// The first frame, as marked by the loader, also when served from the cache.
	g_autoptr(GdkPixbuf) first = solid_pixbuf();
	image_loader_pixbuf_set_animated(first);
	image_change_pixbuf(imd, first, 1.0, FALSE);
	EXPECT_EQ(imd->cm, nullptr);

	g_autoptr(GdkPixbuf) frame = solid_pixbuf();
	image_change_pixbuf(imd, frame, 1.0, FALSE, TRUE);
	EXPECT_EQ(imd->cm, nullptr);

	// The next image of any type is corrected.
	g_autoptr(GdkPixbuf) next = solid_pixbuf();
	image_change_pixbuf(imd, next, 1.0, FALSE);
	EXPECT_NE(imd->cm, nullptr);

	g_object_unref(imd->widget);
}

TEST_F(ImageColorProfile, LoadedAnimatedGifIsNotColorCorrected)
{
	// 1x1 GIFs: two frames 100 ms apart, and a single frame.
	constexpr guchar animated[] = {
		0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00, 0xf0, 0x00,
		0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0xff, 0x0b, 0x4e, 0x45,
		0x54, 0x53, 0x43, 0x41, 0x50, 0x45, 0x32, 0x2e, 0x30, 0x03, 0x01, 0x00,
		0x00, 0x00, 0x21, 0xf9, 0x04, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x2c, 0x00,
		0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x02, 0x44, 0x01,
		0x00, 0x21, 0xf9, 0x04, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00,
		0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x80, 0x00, 0x00, 0xff, 0x00, 0x00,
		0x00, 0x02, 0x02, 0x44, 0x01, 0x00, 0x3b};
	constexpr guchar still[] = {
		0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00, 0xf0, 0x00,
		0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0xf9, 0x04, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00,
		0x00, 0x02, 0x02, 0x44, 0x01, 0x00, 0x3b};

	g_autofree gchar *directory = g_dir_make_tmp("geeqie-color-profile-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *animated_path = g_build_filename(directory, "animated.gif", nullptr);
	g_autofree gchar *still_path = g_build_filename(directory, "still.gif", nullptr);
	ASSERT_TRUE(g_file_set_contents(animated_path, reinterpret_cast<const gchar *>(animated), sizeof(animated), nullptr));
	ASSERT_TRUE(g_file_set_contents(still_path, reinterpret_cast<const gchar *>(still), sizeof(still), nullptr));

	filter_add_defaults();
	filter_rebuild();
	auto *imd = image_new(FALSE);
	auto *window = GTK_WINDOW(gtk_window_new());
	gtk_window_set_default_size(window, 64, 64);
	gtk_window_set_child(window, imd->widget);
	gtk_window_present(window);
	image_color_profile_set(imd, COLOR_PROFILE_SRGB, FALSE);
	image_color_profile_set_use(imd, TRUE);

	const auto load = [imd](const gchar *path)
	{
		const FileDataRef fd(file_data_new_group(path));
		file_data_unref(fd);
		image_change_fd(imd, fd, 1.0);
		const gint64 deadline = g_get_monotonic_time() + (5 * G_TIME_SPAN_SECOND);
		while (imd->il && g_get_monotonic_time() < deadline) g_main_context_iteration(nullptr, FALSE);
		EXPECT_EQ(imd->il, nullptr);
		EXPECT_NE(image_get_pixbuf(imd), nullptr);
	};

	load(animated_path);
	EXPECT_EQ(imd->cm, nullptr);
	load(still_path);
	EXPECT_NE(imd->cm, nullptr);

	gtk_window_destroy(window);
	g_remove(animated_path);
	g_remove(still_path);
	g_rmdir(directory);
}

TEST_F(ImageColorProfile, InactiveSplitPaneIsColorCorrected)
{
	LayoutWindow layout{};
	layout.split_mode = SPLIT_VERT;
	auto *container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	g_object_ref_sink(container);
	for (gint i = 0; i < MAX_SPLIT_IMAGES; i++)
		gtk_box_append(GTK_BOX(container), layout_image_new(&layout, i));
	layout.image = layout.split_images[0];

	g_autoptr(GdkPixbuf) pixbuf = solid_pixbuf();
	image_change_pixbuf(layout.split_images[1], pixbuf, 1.0, FALSE);
	EXPECT_TRUE(image_color_profile_get_status(layout.split_images[1]).has_value());

	layout_image_selection_clear(&layout);
	for (auto *imd : layout.split_images)
		{
		gtk_box_remove(GTK_BOX(container), imd->widget);
		g_object_unref(imd->widget);
		}
	g_object_unref(container);
	g_clear_object(&layout.split_image_sizegroup);
}

} // namespace
#endif
