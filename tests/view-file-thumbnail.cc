/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <sys/resource.h>

#include <cstdlib>

#include "filedata.h"
#include "options.h"
#include "view-file/view-file-thumbnail.h"

namespace
{

void exit_with_cached_thumbnail()
{
	const struct rlimit limit{0, 0};
	if (setrlimit(RLIMIT_CORE, &limit) != 0) std::_Exit(2);
	if (!options) options = conf_options_new();
	options->thumbnails.memory_cache_size = 64;
	GlobalFileDataContext::get_instance();
	// Registered before the cache is first used: this runs after its destructor,
	// but while the namespace-scope context owner is still alive.
	if (std::atexit(+[]()
		{
		if (g_hash_table_contains(GlobalFileDataContext::get_instance().context().file_data_pool,
		                          "/tmp/geeqie-thumbnail-shutdown-test.jpg")) std::_Exit(3);
		}) != 0) std::_Exit(2);
		{
		auto fd = FileData::new_simple("/tmp/geeqie-thumbnail-shutdown-test.jpg");
		fd->thumb_pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);
		gdk_pixbuf_fill(fd->thumb_pixbuf, 0x2040c0ff);
		vf_thumbnail_loaded(nullptr, fd);
		}
	if (vf_thumbnail_resident_bytes() == 0) std::_Exit(2);
	// Leave the cache populated and exercise the real process-exit destructors.
	std::exit(EXIT_SUCCESS);
}

TEST(ThumbnailCacheShutdown, ReleasesCachedFilesBeforeTheirContext)
{
	// Re-exec rather than fork an application that may have GTK worker threads.
	testing::FLAGS_gtest_death_test_style = "threadsafe";
	EXPECT_EXIT(exit_with_cached_thumbnail(), testing::ExitedWithCode(EXIT_SUCCESS), "");
}

} // namespace
