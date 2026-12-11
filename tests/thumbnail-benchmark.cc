/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "cache.h"
#include "filedata.h"
#include "filefilter.h"
#include "image.h"
#include "options.h"
#include "thumb-standard.h"
#include "thumb.h"
#include "view-file.h"
#include "view-file/view-file-icon.h"

namespace
{

gint env_count(const gchar *name, gint fallback)
{
	const gchar *value = g_getenv(name);
	if (!value) return fallback;
	return std::max<gint>(1, static_cast<gint>(g_ascii_strtoll(value, nullptr, 10)));
}

/* Creates a JPEG with photo-like detail, so it compresses and decodes like a photo */
void write_photo(const gchar *path, gint width, gint height, guint seed)
{
	g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, width, height);
	guchar *pixels = gdk_pixbuf_get_pixels(pixbuf);
	const gint rowstride = gdk_pixbuf_get_rowstride(pixbuf);
	guint noise = seed * 2654435761U;
	for (gint y = 0; y < height; ++y)
		{
		for (gint x = 0; x < width; ++x)
			{
			noise = (noise * 1103515245U) + 12345U;
			guchar *p = pixels + (y * rowstride) + (x * 3);
			p[0] = static_cast<guchar>(((x * 255) / width) ^ (noise >> 26));
			p[1] = static_cast<guchar>(((y * 255) / height) + (noise >> 27));
			p[2] = static_cast<guchar>((seed * 37) + ((x + y) >> 4));
			}
		}
	ASSERT_TRUE(gdk_pixbuf_save(pixbuf, path, "jpeg", nullptr, "quality", "90", nullptr));
}

bool directory_is_empty(const gchar *directory)
{
	g_autoptr(GDir) dir = g_dir_open(directory, 0, nullptr);
	return !dir || !g_dir_read_name(dir);
}

std::vector<std::string> directory_files(const gchar *directory)
{
	std::vector<std::string> paths;
	g_autoptr(GDir) dir = g_dir_open(directory, 0, nullptr);
	while (const gchar *name = dir ? g_dir_read_name(dir) : nullptr)
		{
		g_autofree gchar *path = g_build_filename(directory, name, nullptr);
		if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) paths.emplace_back(path);
		}
	return paths;
}

struct Timing
{
	double main_ms = 0;
	double visible_ms = 0;
	double queue_ms = 0;
};

double median(std::vector<double> values)
{
	std::sort(values.begin(), values.end());
	return values.empty() ? 0 : values[values.size() / 2];
}

/**
 * A window like the main window: a file pane beside the main image.
 */
struct BenchWindow
{
	GtkWidget *window;
	ViewFile *vf = nullptr;
	ImageWindow *imd;

	explicit BenchWindow(bool with_files)
	{
		window = gtk_window_new();
		gtk_window_set_default_size(GTK_WINDOW(window), 1600, 1000);
		auto *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		if (with_files)
			{
			vf = vf_new(FILEVIEW_ICON, nullptr);
			gtk_widget_set_size_request(vf->widget, 500, -1);
			gtk_box_append(GTK_BOX(box), vf->widget);
			}
		imd = image_new(FALSE);
		gtk_widget_set_hexpand(imd->widget, TRUE);
		gtk_box_append(GTK_BOX(box), imd->widget);
		gtk_window_set_child(GTK_WINDOW(window), box);
		gtk_window_present(GTK_WINDOW(window));
		while (g_main_context_iteration(nullptr, FALSE)) {}
		}

	~BenchWindow()
	{
		if (vf) vf_thumb_stop(vf);
		gtk_window_destroy(GTK_WINDOW(window));
		while (g_main_context_iteration(nullptr, FALSE)) {}
	}

	[[nodiscard]] bool main_done(FileData *fd) const
	{
		return image_get_fd(imd) == fd && !imd->il && image_get_pixbuf(imd);
	}

	[[nodiscard]] bool visible_done() const
	{
		gint width;
		gint height;
		vf_thumb_request_size(vf, width, height);
		const auto visible = vficon_thumb_visible(vf);
		return !visible.empty() && std::all_of(visible.begin(), visible.end(), [width, height](FileData *fd)
			{ return thumb_pixbuf_satisfies(fd->thumb_pixbuf, width, height); });
	}
};

/**
 * Measures opening a folder of large images while the selected image loads.
 *
 * The main image and the thumbnails compete for the decoder threads and the
 * main loop, as when a folder is opened with an image selected. Each case
 * reports when the main image is shown, when the visible thumbnails are shown
 * and when the file pane has loaded every thumbnail it queued, those near the
 * visible ones:
 * - alone: the main image without a file pane, for comparison
 * - cold: the folder with an empty thumbnail cache
 * - warm: the folder with the thumbnail of every file cached
 *
 * Run it with a private cache:
 *   XDG_CACHE_HOME=$(mktemp -d) geeqie --run-unit-tests \
 *     --gtest_also_run_disabled_tests --gtest_filter='ThumbnailBenchmark.*'
 * GQ_BENCH_DIR names the folder to load. When it is empty or not given,
 * GQ_BENCH_COUNT (default 200) generated 24 megapixel JPEGs are written to it,
 * so later runs can reuse them. GQ_BENCH_RUNS (default 3) sets how often each
 * case is measured; the medians are reported last.
 */
TEST(ThumbnailBenchmark, DISABLED_FolderWithMainImage)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	setup_default_options(options);
	filter_add_defaults();
	filter_rebuild();
	// Decode the main image every time instead of taking it from memory.
	options->image.image_cache_max = 0;

	const gint runs = env_count("GQ_BENCH_RUNS", 3);
	const gchar *bench_dir = g_getenv("GQ_BENCH_DIR");
	g_autofree gchar *directory = bench_dir ? g_strdup(bench_dir) : g_dir_make_tmp("geeqie-thumb-bench-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_mkdir_with_parents(directory, 0700);
	if (directory_is_empty(directory))
		{
		const gint count = env_count("GQ_BENCH_COUNT", 200);
		for (gint i = 0; i < count; ++i)
			{
			g_autofree gchar *name = g_strdup_printf("photo-%03d.jpg", i);
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			write_photo(path, 6000, 4000, i);
			}
		}
	const auto paths = directory_files(directory);
	FileData *dir_fd = file_data_new_dir(directory);

	// Thumbnails kept in memory by file data that is still referenced are dropped.
	const auto drop_thumbnails = [&paths]()
	{
		for (const auto &path : paths)
			{
			FileData *fd = file_data_new_group(path.c_str());
			g_clear_object(&fd->thumb_pixbuf);
			file_data_unref(fd);
			}
	};

	// Generates the cached thumbnails of every file of the folder.
	gint request_width = 0;
	gint request_height = 0;
	const auto fill_cache = [&]()
	{
		for (const auto &path : paths)
			{
			const FileDataRef fd = FileData::new_group(path.c_str());
			bool done = false;
			auto *loader = thumb_loader_std_new(request_width, request_height);
			thumb_loader_std_set_cache(loader, TRUE, FALSE, TRUE);
			const auto finished = [](ThumbLoaderStd *, gpointer data) { *static_cast<bool *>(data) = true; };
			thumb_loader_std_set_callbacks(loader, finished, finished, nullptr, &done);
			if (thumb_loader_std_start(loader, fd))
				{
				while (!done) g_main_context_iteration(nullptr, TRUE);
				}
			thumb_loader_std_free(loader);
			}
		thumb_std_wait_for_saves();
	};

	const auto measure = [&](const gchar *label, bool with_files) -> Timing
	{
		BenchWindow bench(with_files);
		drop_thumbnails();
		// Opening a folder selects an image after listing the folder.
		const gint64 start = g_get_monotonic_time();
		if (with_files)
			{
			EXPECT_TRUE(vf_set_fd(bench.vf, dir_fd));
			vf_thumb_request_size(bench.vf, request_width, request_height);
			}
		const FileDataRef selected = with_files ? FileDataRef(vf_index_get_data(bench.vf, 0))
		                                         : FileData::new_group(paths.front().c_str());
		image_change_fd(bench.imd, selected, 0.0);

		Timing timing;
		const auto elapsed_ms = [start]() { return (g_get_monotonic_time() - start) / 1000.0; };
		while (elapsed_ms() < 600000)
			{
			g_main_context_iteration(nullptr, TRUE);
			if (!timing.main_ms && bench.main_done(selected)) timing.main_ms = elapsed_ms();
			if (!with_files)
				{
				if (timing.main_ms) break;
				continue;
				}
			if (!timing.visible_ms && bench.visible_done()) timing.visible_ms = elapsed_ms();
			if (!timing.queue_ms && timing.visible_ms && !bench.vf->thumbs_running) timing.queue_ms = elapsed_ms();
			if (timing.main_ms && timing.queue_ms) break;
			}
		g_print("THUMB_BENCH %s files=%zu main_ms=%.0f visible_ms=%.0f queue_ms=%.0f\n", label,
		        with_files ? static_cast<size_t>(vf_count(bench.vf)) : 0, timing.main_ms, timing.visible_ms, timing.queue_ms);
		EXPECT_NE(timing.main_ms, 0);
		if (with_files)
			{
			EXPECT_NE(timing.queue_ms, 0);
			}
		// Cache files are written in the background; the next case needs them.
		thumb_std_wait_for_saves();
		return timing;
	};

	std::map<std::string, std::vector<Timing>> results;
	for (gint run = 0; run < runs; ++run)
		{
		results["alone"].push_back(measure("alone", false));
		for (const auto &path : paths) cache_remove_thumbnails(path.c_str());
		results["cold"].push_back(measure("cold", true));
		// The cold case loads only the thumbnails near the visible ones.
		fill_cache();
		results["warm"].push_back(measure("warm", true));
		}

	for (const auto &label : {"alone", "cold", "warm"})
		{
		const auto &timings = results[label];
		const auto metric = [&timings](double Timing::*field)
		{
			std::vector<double> values;
			for (const auto &timing : timings) values.push_back(timing.*field);
			return median(values);
		};
		g_print("THUMB_BENCH_MEDIAN %s main_ms=%.0f visible_ms=%.0f queue_ms=%.0f\n", label,
		        metric(&Timing::main_ms), metric(&Timing::visible_ms), metric(&Timing::queue_ms));
		}

	for (const auto &path : paths) cache_remove_thumbnails(path.c_str());
	file_data_unref(dir_fd);
	if (!bench_dir)
		{
		for (const auto &path : paths) g_unlink(path.c_str());
		g_rmdir(directory);
		}
}

} // namespace
