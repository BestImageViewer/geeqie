/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <fcntl.h>
#include <sys/stat.h>

#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>

#include <glib/gstdio.h>

#include "cache.h"
#include "exif.h"
#include "filedata.h"
#include "filefilter.h"
#include "image-load.h"
#include "metadata.h"
#include "options.h"
#include "thumb-standard.h"
#include "thumb.h"
#include "ui-fileops.h"

namespace
{

class ThumbnailReplacement : public testing::Test
{
protected:
	void SetUp() override
	{
		if (!options) options = conf_options_new();
		saved_rotate = options->image.exif_rotate_enable;
		options->image.exif_rotate_enable = TRUE;
		directory = g_dir_make_tmp("geeqie-thumbnail-replacement-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		path = g_build_filename(directory, "image.png", nullptr);
		write_image(path, 0x2040c0ff);
		g_autofree gchar *uri = g_filename_to_uri(path, nullptr, nullptr);
		g_autofree gchar *hash = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
		g_autofree gchar *name = g_strconcat(hash, ".png", nullptr);
		cache_path = g_build_filename(get_thumbnails_standard_cache_dir(), THUMB_FOLDER_NORMAL, name, nullptr);
	}

	void TearDown() override
	{
		sidecar_ext_parse(options->sidecar.ext);
		if (path) cache_remove_thumbnails(path);
		if (path) g_unlink(path);
		if (directory)
			{
			g_autofree gchar *replacement = g_build_filename(directory, "replacement.png", nullptr);
			g_unlink(replacement);
			g_autofree gchar *sidecar = g_build_filename(directory, "replacement.xmp", nullptr);
			g_unlink(sidecar);
			g_autofree gchar *unrelated = g_build_filename(directory, "unrelated.png", nullptr);
			g_unlink(unrelated);
			g_rmdir(directory);
			}
		g_free(cache_path);
		g_free(path);
		g_free(directory);
		options->image.exif_rotate_enable = saved_rotate;
	}

	static void write_image(const gchar *filename, guint32 color)
	{
		g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 320, 160);
		gdk_pixbuf_fill(pixels, color);
		ASSERT_TRUE(gdk_pixbuf_save(pixels, filename, "png", nullptr, nullptr));
	}

	void seed_cache(const gchar *size, gint width = 128, gint height = 64)
	{
		struct stat st{};
		ASSERT_EQ(g_stat(path, &st), 0);
		g_autofree gchar *uri = g_filename_to_uri(path, nullptr, nullptr);
		const std::string mtime = std::to_string(st.st_mtime);
		g_autofree gchar *parent = g_path_get_dirname(cache_path);
		ASSERT_EQ(g_mkdir_with_parents(parent, 0700), 0);
		g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, width, height);
		gdk_pixbuf_fill(pixels, 0xff0000ff);
		ASSERT_TRUE(gdk_pixbuf_save(pixels, cache_path, "png", nullptr,
		                           "tEXt::Thumb::URI", uri,
		                           "tEXt::Thumb::MTime", mtime.c_str(),
		                           size ? "tEXt::Thumb::Size" : nullptr, size, nullptr));
	}

	void use_large_cache()
	{
		g_autofree gchar *name = g_path_get_basename(cache_path);
		g_free(cache_path);
		cache_path = g_build_filename(get_thumbnails_standard_cache_dir(), THUMB_FOLDER_LARGE, name, nullptr);
	}

	GdkPixbuf *write_detailed_image(const char *format = "png")
	{
		auto *pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1152, 768);
		const gint stride = gdk_pixbuf_get_rowstride(pixels);
		auto *data = gdk_pixbuf_get_pixels(pixels);
		for (gint y = 0; y < 768; ++y)
			{
			for (gint x = 0; x < 1152; ++x)
				{
				auto *pixel = data + y * stride + x * 3;
				pixel[0] = (x / 3) % 2 ? 255 : 0;
				pixel[1] = (y / 3) % 2 ? 255 : 0;
				pixel[2] = 192;
				}
			}
		EXPECT_TRUE(gdk_pixbuf_save(pixels, path, format, nullptr, nullptr));
		return pixels;
	}

	static void load(FileData *fd, gint width = 128, gint height = 128, bool wait_for_save = true)
	{
		struct Completion { bool done = false; bool failed = false; } result;
		auto *loader = thumb_loader_std_new(width, height);
		thumb_loader_std_set_cache(loader, TRUE, FALSE, TRUE);
		thumb_loader_std_set_callbacks(loader,
			[](ThumbLoaderStd *, gpointer data) { static_cast<Completion *>(data)->done = true; },
			[](ThumbLoaderStd *, gpointer data)
				{
				auto *result = static_cast<Completion *>(data);
				result->done = true;
				result->failed = true;
				}, nullptr, &result);
		fd->format_class = FORMAT_CLASS_IMAGE;
		const bool started = thumb_loader_std_start(loader, fd);
		const gint64 deadline = g_get_monotonic_time() + (5 * G_TIME_SPAN_SECOND);
		while (started && !result.done && g_get_monotonic_time() < deadline)
			{
			g_main_context_iteration(nullptr, FALSE);
			g_usleep(1000);
			}
		EXPECT_TRUE(started);
		EXPECT_TRUE(result.done);
		EXPECT_FALSE(result.failed);
		thumb_loader_std_free(loader);
		// Cache files are written in the background.
		if (wait_for_save) thumb_std_wait_for_saves();
	}

	gchar *directory = nullptr;
	gchar *path = nullptr;
	gchar *cache_path = nullptr;
	gboolean saved_rotate = FALSE;
};

TEST_F(ThumbnailReplacement, MismatchedSizeRejectsCachedImageAndWritesCurrentSize)
{
	seed_cache("1");
	auto fd = FileData::new_simple(path);
	load(fd);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	const auto *pixel = gdk_pixbuf_read_pixels(fd->thumb_pixbuf);
	EXPECT_LT(pixel[0], pixel[2]); // Current blue image, rather than the cached red image.
	g_autoptr(GdkPixbuf) cached = gdk_pixbuf_new_from_file(cache_path, nullptr);
	ASSERT_NE(cached, nullptr);
	EXPECT_STREQ(gdk_pixbuf_get_option(cached, "tEXt::Thumb::Size"), std::to_string(fd->size).c_str());
}

TEST_F(ThumbnailReplacement, CachedThumbnailsDoNotWaitForTheMainImage)
{
	const auto loader_priority = [](FileData *fd)
	{
		auto *loader = thumb_loader_std_new(128, 128);
		thumb_loader_std_set_cache(loader, TRUE, FALSE, TRUE);
		fd->format_class = FORMAT_CLASS_IMAGE;
		EXPECT_TRUE(thumb_loader_std_start(loader, fd));
		const gint priority = loader->il ? loader->il->idle_priority : G_MININT;
		thumb_loader_std_free(loader);
		return priority;
	};

	// Reading a cached thumbnail shares the priority of the main image.
	struct stat st{};
	ASSERT_EQ(g_stat(path, &st), 0);
	seed_cache(std::to_string(st.st_size).c_str());
	auto cached = FileData::new_simple(path);
	EXPECT_EQ(loader_priority(cached), G_PRIORITY_DEFAULT_IDLE);

	// Generating a thumbnail yields to the main image.
	cache_remove_thumbnails(path);
	auto uncached = FileData::new_simple(path);
	EXPECT_EQ(loader_priority(uncached), G_PRIORITY_LOW);
}

TEST_F(ThumbnailReplacement, RemovingImageDiscardsThumbnailBeingWritten)
{
	g_autoptr(GdkPixbuf) pixels = write_detailed_image();
	use_large_cache();
	g_autofree gchar *cache_dir = g_path_get_dirname(cache_path);
	for (gint i = 0; i < 20; ++i)
		{
		auto fd = FileData::new_simple(path);
		load(fd, 256, 256, false);
		// The thumbnail is still being written when its image is removed.
		thumb_std_maint_removed(path);
		thumb_std_wait_for_saves();
		EXPECT_FALSE(g_file_test(cache_path, G_FILE_TEST_EXISTS));
		}

	// No temporary files are left behind.
	g_autoptr(GDir) dir = g_dir_open(cache_dir, 0, nullptr);
	ASSERT_NE(dir, nullptr);
	g_autofree gchar *name = g_path_get_basename(cache_path);
	while (const gchar *entry = g_dir_read_name(dir)) EXPECT_FALSE(g_str_has_prefix(entry, name)) << entry;
}

TEST_F(ThumbnailReplacement, LegacyThumbnailWithoutSizeRemainsUsable)
{
	seed_cache(nullptr);
	auto fd = FileData::new_simple(path);
	load(fd);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	EXPECT_EQ(gdk_pixbuf_read_pixels(fd->thumb_pixbuf)[0], 255);
}

TEST_F(ThumbnailReplacement, LargeDisplayThumbnailKeepsOriginalDetailWithAnEmptyCache)
{
	use_large_cache();
	g_autoptr(GdkPixbuf) source = write_detailed_image();
	auto fd = FileData::new_simple(path);
	load(fd, 384, 288); // A 192 x 144 logical thumbnail on a 2x display.
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	ASSERT_EQ(gdk_pixbuf_get_width(fd->thumb_pixbuf), 384);
	ASSERT_EQ(gdk_pixbuf_get_height(fd->thumb_pixbuf), 256);
	g_autoptr(GdkPixbuf) expected = gdk_pixbuf_scale_simple(source, 384, 256, options->thumbnails.quality);
	EXPECT_EQ(memcmp(gdk_pixbuf_read_pixels(fd->thumb_pixbuf), gdk_pixbuf_read_pixels(expected),
	                 gdk_pixbuf_get_byte_length(expected)), 0);
	EXPECT_TRUE(thumb_pixbuf_satisfies(fd->thumb_pixbuf, 384, 288));
	g_autoptr(GdkPixbuf) cached = gdk_pixbuf_new_from_file(cache_path, nullptr);
	ASSERT_NE(cached, nullptr);
	EXPECT_EQ(gdk_pixbuf_get_width(cached), 256);
}

TEST_F(ThumbnailReplacement, LargeDisplayThumbnailReloadsOriginalAndPreservesValidCache)
{
	use_large_cache();
	g_autoptr(GdkPixbuf) source = write_detailed_image();
	auto fd = FileData::new_simple(path);
	seed_cache(std::to_string(fd->size).c_str(), 256, 171);
	g_autofree gchar *before = nullptr;
	gsize length = 0;
	ASSERT_TRUE(g_file_get_contents(cache_path, &before, &length, nullptr));
	load(fd, 384, 288);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	ASSERT_EQ(gdk_pixbuf_get_width(fd->thumb_pixbuf), 384);
	ASSERT_EQ(gdk_pixbuf_get_height(fd->thumb_pixbuf), 256);
	g_autoptr(GdkPixbuf) expected = gdk_pixbuf_scale_simple(source, 384, 256, options->thumbnails.quality);
	EXPECT_EQ(memcmp(gdk_pixbuf_read_pixels(fd->thumb_pixbuf), gdk_pixbuf_read_pixels(expected),
	                 gdk_pixbuf_get_byte_length(expected)), 0);
	g_autofree gchar *after = nullptr;
	gsize after_length = 0;
	ASSERT_TRUE(g_file_get_contents(cache_path, &after, &after_length, nullptr));
	EXPECT_EQ(std::string(before, length), std::string(after, after_length));
}

#if HAVE_JPEG
TEST_F(ThumbnailReplacement, LargeJpegDecodeProvidesEnoughDisplayPixels)
{
	use_large_cache();
	g_autoptr(GdkPixbuf) source = write_detailed_image("jpeg");
	auto fd = FileData::new_simple(path);
	load(fd, 384, 288);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	EXPECT_EQ(gdk_pixbuf_get_width(fd->thumb_pixbuf), 384);
	EXPECT_EQ(gdk_pixbuf_get_height(fd->thumb_pixbuf), 256);
}
#endif

TEST_F(ThumbnailReplacement, LargeRequestKeepsSmallOriginalAtItsOwnSize)
{
	use_large_cache();
	g_autoptr(GdkPixbuf) source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 40, 30);
	gdk_pixbuf_fill(source, 0x2040c0ff);
	ASSERT_TRUE(gdk_pixbuf_save(source, path, "png", nullptr, nullptr));
	auto fd = FileData::new_simple(path);
	load(fd, 384, 288);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	EXPECT_EQ(gdk_pixbuf_get_width(fd->thumb_pixbuf), 40);
	EXPECT_EQ(gdk_pixbuf_get_height(fd->thumb_pixbuf), 30);
	EXPECT_TRUE(thumb_pixbuf_satisfies(fd->thumb_pixbuf, 384, 288));
}

TEST_F(ThumbnailReplacement, LargeRequestFallsBackToValidCacheWhenOriginalCannotBeDecoded)
{
	use_large_cache();
	ASSERT_TRUE(g_file_set_contents(path, "not an image", -1, nullptr));
	auto fd = FileData::new_simple(path);
	seed_cache(std::to_string(fd->size).c_str(), 256, 171);
	load(fd, 384, 288);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	EXPECT_EQ(gdk_pixbuf_get_width(fd->thumb_pixbuf), 256);
	EXPECT_EQ(gdk_pixbuf_read_pixels(fd->thumb_pixbuf)[0], 255);
}

TEST_F(ThumbnailReplacement, LargeRequestPreservesCachedPreviewWhenOriginalIsMissing)
{
	use_large_cache();
	auto fd = FileData::new_simple(path);
	seed_cache(std::to_string(fd->size).c_str(), 256, 171);
	ASSERT_EQ(g_unlink(path), 0);
	load(fd, 384, 288);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	EXPECT_EQ(gdk_pixbuf_get_width(fd->thumb_pixbuf), 256);
	EXPECT_EQ(gdk_pixbuf_read_pixels(fd->thumb_pixbuf)[0], 255);
}

TEST_F(ThumbnailReplacement, FallbackIconSatisfiesLargeRequest)
{
	auto fd = FileData::new_simple(path);
	fd->format_class = FORMAT_CLASS_UNKNOWN;
	auto *loader = thumb_loader_std_new(384, 288);
	EXPECT_FALSE(thumb_loader_std_start(loader, fd));
	EXPECT_TRUE(thumb_pixbuf_satisfies(fd->thumb_pixbuf, 384, 288));
	thumb_loader_std_free(loader);
}

TEST_F(ThumbnailReplacement, MovingCachedThumbnailsPreservesGroupingWithoutScanningDirectory)
{
	filter_add_defaults();
	filter_rebuild();
	seed_cache(nullptr);
	g_autofree gchar *source_name = g_path_get_basename(cache_path);
	g_autofree gchar *large_source = g_build_filename(get_thumbnails_standard_cache_dir(), THUMB_FOLDER_LARGE, source_name, nullptr);
	g_autofree gchar *large_directory = g_path_get_dirname(large_source);
	ASSERT_EQ(g_mkdir_with_parents(large_directory, 0700), 0);
	g_autofree gchar *source_uri = g_filename_to_uri(path, nullptr, nullptr);
	struct stat st{};
	ASSERT_EQ(g_stat(path, &st), 0);
	const std::string mtime = std::to_string(st.st_mtime);
	g_autoptr(GdkPixbuf) large = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 256, 128);
	gdk_pixbuf_fill(large, 0xff0000ff);
	ASSERT_TRUE(gdk_pixbuf_save(large, large_source, "png", nullptr,
	                          "tEXt::Thumb::URI", source_uri,
	                          "tEXt::Thumb::MTime", mtime.c_str(), nullptr));

	g_autofree gchar *destination = g_build_filename(directory, "replacement.png", nullptr);
	ASSERT_EQ(g_rename(path, destination), 0);
	g_autofree gchar *sidecar_path = g_build_filename(directory, "replacement.xmp", nullptr);
	ASSERT_TRUE(g_file_set_contents(sidecar_path, "metadata", -1, nullptr));
	sidecar_ext_parse(".png;.xmp");
	auto image = FileData::new_group(destination);
	ASSERT_NE(image->sidecar_files, nullptr);
	auto *sidecar = static_cast<FileData *>(image->sidecar_files->data);
	ASSERT_STREQ(sidecar->path, sidecar_path);

	// A directory scan would discover this newly created file and update its pooled size.
	g_autofree gchar *unrelated_path = g_build_filename(directory, "unrelated.png", nullptr);
	auto unrelated = FileData::new_simple(unrelated_path);
	ASSERT_EQ(unrelated->size, 0);
	write_image(unrelated_path, 0x00ff00ff);

	thumb_std_maint_moved(path, destination);
	const gint64 deadline = g_get_monotonic_time() + (5 * G_TIME_SPAN_SECOND);
	while ((g_file_test(cache_path, G_FILE_TEST_EXISTS) || g_file_test(large_source, G_FILE_TEST_EXISTS)) &&
	       g_get_monotonic_time() < deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		g_usleep(1000);
		}
	EXPECT_FALSE(g_file_test(cache_path, G_FILE_TEST_EXISTS));
	EXPECT_FALSE(g_file_test(large_source, G_FILE_TEST_EXISTS));
	// The moved thumbnails are written in the background.
	thumb_std_wait_for_saves();
	EXPECT_EQ(unrelated->size, 0);
	EXPECT_FALSE(image->disable_grouping);
	EXPECT_FALSE(sidecar->disable_grouping);
	EXPECT_EQ(sidecar->parent, static_cast<FileData *>(image));
	ASSERT_NE(image->sidecar_files, nullptr);
	EXPECT_EQ(image->sidecar_files->data, sidecar);

	g_autofree gchar *destination_uri = g_filename_to_uri(destination, nullptr, nullptr);
	g_autofree gchar *hash = g_compute_checksum_for_string(G_CHECKSUM_MD5, destination_uri, -1);
	g_autofree gchar *name = g_strconcat(hash, ".png", nullptr);
	for (const gchar *folder : {THUMB_FOLDER_NORMAL, THUMB_FOLDER_LARGE})
		{
		g_autofree gchar *cached_path = g_build_filename(get_thumbnails_standard_cache_dir(), folder, name, nullptr);
		g_autoptr(GdkPixbuf) cached = gdk_pixbuf_new_from_file(cached_path, nullptr);
		ASSERT_NE(cached, nullptr);
		EXPECT_STREQ(gdk_pixbuf_get_option(cached, "tEXt::Thumb::URI"), destination_uri);
		EXPECT_STREQ(gdk_pixbuf_get_option(cached, "tEXt::Thumb::MTime"), mtime.c_str());
		EXPECT_STREQ(gdk_pixbuf_get_option(cached, "tEXt::Thumb::Size"), std::to_string(image->size).c_str());
		EXPECT_EQ(gdk_pixbuf_read_pixels(cached)[0], 255);
		}
	load(image);
	ASSERT_NE(image->thumb_pixbuf, nullptr);
	EXPECT_EQ(gdk_pixbuf_read_pixels(image->thumb_pixbuf)[0], 255);
	cache_remove_thumbnails(destination);
}

TEST_F(ThumbnailReplacement, MatchingSizeRemainsUsableAndMalformedSizeIsRejected)
{
	auto fd = FileData::new_simple(path);
	const std::string size = std::to_string(fd->size);
	seed_cache(size.c_str());
	load(fd);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	EXPECT_EQ(gdk_pixbuf_read_pixels(fd->thumb_pixbuf)[0], 255);
	for (const gchar *invalid : {"-1", "nonsense", "12junk", "184467440737095516160"})
		{
		g_clear_object(&fd->thumb_pixbuf);
		seed_cache(invalid);
		load(fd);
		ASSERT_NE(fd->thumb_pixbuf, nullptr);
		EXPECT_LT(gdk_pixbuf_read_pixels(fd->thumb_pixbuf)[0], 128);
		}
}

TEST_F(ThumbnailReplacement, ReplacementWithPreservedSizeAndMtimeInvalidatesCachedState)
{
	auto fd = FileData::new_simple(path);
	const auto original_size = fd->size;
	const auto original_inode = fd->inode;
	const auto original_nsec = fd->mtime_nsec;
	g_autofree gchar *replacement = g_build_filename(directory, "replacement.png", nullptr);
	// An identical copy guarantees identical size and mtime while changing file identity.
	g_autofree gchar *contents = nullptr;
	gsize length = 0;
	ASSERT_TRUE(g_file_get_contents(path, &contents, &length, nullptr));
	ASSERT_TRUE(g_file_set_contents(replacement, contents, length, nullptr));
	const timespec preserved[] = {{fd->date, fd->mtime_nsec}, {fd->date, fd->mtime_nsec}};
	ASSERT_EQ(utimensat(AT_FDCWD, replacement, preserved, 0), 0);
	seed_cache(std::to_string(fd->size).c_str());
	load(fd);
	fd->exif_orientation = 6;
	fd->exifdate = 123;
	fd->media_date = 456;
	ASSERT_EQ(g_rename(replacement, path), 0);
	ASSERT_TRUE(file_data_check_changed_files(fd));
	EXPECT_EQ(fd->size, original_size);
	EXPECT_NE(fd->inode, original_inode);
	EXPECT_EQ(fd->mtime_nsec, original_nsec);
	EXPECT_EQ(fd->thumb_pixbuf, nullptr);
	EXPECT_EQ(fd->exif_orientation, 0);
	EXPECT_EQ(fd->exifdate, 0);
	EXPECT_EQ(fd->media_date, 0);
	EXPECT_FALSE(g_file_test(cache_path, G_FILE_TEST_EXISTS));
	EXPECT_FALSE(file_data_check_changed_files(fd));
}

TEST_F(ThumbnailReplacement, InPlaceEditWithPreservedSizeAndMtimeInvalidatesCachedState)
{
	auto fd = FileData::new_simple(path);
	const auto original_inode = fd->inode;
	g_autofree gchar *contents = nullptr;
	gsize length = 0;
	ASSERT_TRUE(g_file_get_contents(path, &contents, &length, nullptr));
	fd->exif_orientation = 6;
	// Only the status change time shows that the file was rewritten.
	fd->cdate = 0;
	g_autoptr(FILE) file = g_fopen(path, "r+b");
	ASSERT_NE(file, nullptr);
	ASSERT_EQ(fwrite(contents, 1, length, file), length);
	ASSERT_EQ(fflush(file), 0);
	const timespec preserved[] = {{fd->date, fd->mtime_nsec}, {fd->date, fd->mtime_nsec}};
	ASSERT_EQ(utimensat(AT_FDCWD, path, preserved, 0), 0);
	EXPECT_TRUE(file_data_check_changed_files(fd));
	EXPECT_EQ(fd->inode, original_inode);
	EXPECT_NE(fd->cdate, 0);
	EXPECT_EQ(fd->exif_orientation, 0);
	EXPECT_FALSE(file_data_check_changed_files(fd));
}

TEST_F(ThumbnailReplacement, PermissionChangeIsNotified)
{
	auto fd = FileData::new_simple(path);
	gint rereads = 0;
	const auto notify = [](FileData *, NotifyType type, gpointer data)
		{
		if (type & NOTIFY_REREAD) ++*static_cast<gint *>(data);
		};
	ASSERT_TRUE(file_data_register_notify_func(notify, &rereads, NOTIFY_PRIORITY_LOW));
	ASSERT_EQ(g_chmod(path, 0400), 0);
	// The status change time is ignored on network file systems, so the mode alone must be enough.
	struct stat st{};
	ASSERT_EQ(g_stat(path, &st), 0);
	fd->cdate = st.st_ctime;
#if HAVE_STAT_TIM
	fd->ctime_nsec = st.st_ctim.tv_nsec;
#elif HAVE_STAT_TIMESPEC
	fd->ctime_nsec = st.st_ctimespec.tv_nsec;
#endif
	EXPECT_TRUE(file_data_check_changed_files(fd));
	EXPECT_TRUE(file_data_unregister_notify_func(notify, &rereads));
	EXPECT_EQ(rereads, 1);
	EXPECT_EQ(fd->mode & 0777, 0400U);
	EXPECT_EQ(g_chmod(path, 0600), 0);
}

TEST_F(ThumbnailReplacement, MissingSourceKeepsItsCachedThumbnail)
{
	seed_cache(nullptr);
	auto fd = FileData::new_simple(path);
	load(fd);
	fd->exif_orientation = 6;
	ASSERT_EQ(g_unlink(path), 0);
	EXPECT_TRUE(file_data_check_changed_files(fd));
	EXPECT_TRUE(g_file_test(cache_path, G_FILE_TEST_EXISTS));
	EXPECT_EQ(fd->exif_orientation, 6);
	load(fd);
	EXPECT_NE(fd->thumb_pixbuf, nullptr);
}

TEST_F(ThumbnailReplacement, DirectoryRescanDetectsAllSubsecondChanges)
{
#if !HAVE_STAT_TIM && !HAVE_STAT_TIMESPEC
	GTEST_SKIP() << "Subsecond stat timestamps are unavailable";
#endif
	g_autofree gchar *other_path = g_build_filename(directory, "replacement.png", nullptr);
	write_image(other_path, 0x804020ff);
	const timespec before[] = {{1700000000, 100000000}, {1700000000, 100000000}};
	const timespec after[] = {{1700000000, 200000000}, {1700000000, 200000000}};
	ASSERT_EQ(utimensat(AT_FDCWD, path, before, 0), 0);
	ASSERT_EQ(utimensat(AT_FDCWD, other_path, before, 0), 0);
	auto first = FileData::new_simple(path);
	auto second = FileData::new_simple(other_path);
	if (first->mtime_nsec != before[1].tv_nsec) GTEST_SKIP() << "Filesystem lacks the required timestamp precision";
	const gint first_version = first->version;
	const gint second_version = second->version;
	ASSERT_EQ(utimensat(AT_FDCWD, path, after, 0), 0);
	ASSERT_EQ(utimensat(AT_FDCWD, other_path, after, 0), 0);
	auto directory_fd = FileData::new_simple(directory);
	g_autoptr(FileDataList) files = nullptr;
	ASSERT_TRUE(filelist_read(directory_fd, &files, nullptr));
	EXPECT_EQ(g_list_length(files), 2U);
	EXPECT_GT(first->version, first_version);
	EXPECT_GT(second->version, second_version);
	EXPECT_EQ(first->mtime_nsec, after[1].tv_nsec);
	EXPECT_EQ(second->mtime_nsec, after[1].tv_nsec);
}

#if HAVE_EXIV2
TEST_F(ThumbnailReplacement, ReusedFilenameReloadsTheNewExifOrientation)
{
	const auto set_orientation = [](const gchar *filename, const gchar *value)
		{
		std::unique_ptr<ExifData, decltype(&exif_free)> exif(exif_read(const_cast<gchar *>(filename), nullptr, nullptr), exif_free);
		ASSERT_NE(exif, nullptr);
		GList entry{const_cast<gchar *>(value), nullptr, nullptr};
		ASSERT_TRUE(exif_update_metadata(exif.get(), ORIENTATION_KEY, &entry));
		ASSERT_TRUE(exif_write(exif.get()));
		};
	set_orientation(path, "1");
	auto fd = FileData::new_simple(path);
	load(fd);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	EXPECT_GT(gdk_pixbuf_get_width(fd->thumb_pixbuf), gdk_pixbuf_get_height(fd->thumb_pixbuf));
	g_autofree gchar *replacement = g_build_filename(directory, "replacement.png", nullptr);
	write_image(replacement, 0x804020ff);
	set_orientation(replacement, "6");
	ASSERT_TRUE(filetime_set(replacement, fd->date));
	ASSERT_EQ(g_rename(replacement, path), 0);
	ASSERT_TRUE(file_data_check_changed_files(fd));
	load(fd);
	ASSERT_NE(fd->thumb_pixbuf, nullptr);
	EXPECT_EQ(fd->exif_orientation, 6);
	EXPECT_LT(gdk_pixbuf_get_width(fd->thumb_pixbuf), gdk_pixbuf_get_height(fd->thumb_pixbuf));
}
#endif


TEST(ThumbnailRequest, RequestedSizeDecidesWhetherAThumbnailIsDetailedEnough)
{
	EXPECT_FALSE(thumb_pixbuf_satisfies(nullptr, 96, 72));

	// Loaded for a HiDPI display: good enough at both scales.
	g_autoptr(GdkPixbuf) hidpi = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 192, 128);
	thumb_pixbuf_set_requested_size(hidpi, 192, 144);
	EXPECT_TRUE(thumb_pixbuf_satisfies(hidpi, 96, 72));
	EXPECT_TRUE(thumb_pixbuf_satisfies(hidpi, 192, 144));

	// Loaded at the logical size: too small for a HiDPI display.
	g_autoptr(GdkPixbuf) lowdpi = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 96, 64);
	thumb_pixbuf_set_requested_size(lowdpi, 96, 72);
	EXPECT_TRUE(thumb_pixbuf_satisfies(lowdpi, 96, 72));
	EXPECT_FALSE(thumb_pixbuf_satisfies(lowdpi, 192, 144));

	// A small image requested large enough is not loaded again.
	g_autoptr(GdkPixbuf) small = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 40, 30);
	thumb_pixbuf_set_requested_size(small, 192, 144);
	EXPECT_TRUE(thumb_pixbuf_satisfies(small, 192, 144));

	// Without a recorded request, the pixel size decides.
	g_autoptr(GdkPixbuf) unknown = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 96, 50);
	EXPECT_TRUE(thumb_pixbuf_satisfies(unknown, 96, 72));
	EXPECT_FALSE(thumb_pixbuf_satisfies(unknown, 192, 144));
}

} // namespace
