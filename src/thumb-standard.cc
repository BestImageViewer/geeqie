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

#include "thumb-standard.h"

#include <sys/stat.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <set>
#include <string>

#include <glib-object.h>
#include <glib/gstdio.h>

#include <config.h>

#include "cache.h"
#include "color-man.h"
#include "exif.h"
#include "filedata.h"
#include "image-load.h"
#include "metadata.h"
#include "options.h"
#include "pixbuf-util.h"
#include "thumb.h"
#include "ui-fileops.h"

struct ExifData;

/**
 * @file
 *
 * This thumbnail caching implementation attempts to conform
 * to the Thumbnail Managing Standard proposed on freedesktop.org
 * The standard is documented here: \n
 *   https://www.freedesktop.org/wiki/Specifications/thumbnails/ \n
 *
 * This code attempts to conform to version 0.7.0 of the standard.
 *
 * Notes:
 *   > Validation of the thumb's embedded uri is a simple strcmp between our
 *   > version of the escaped uri and the thumb's escaped uri. But not all uri
 *   > escape functions escape the same set of chars, comparing the unescaped
 *   > versions may be more accurate. \n
 *   > Thumb::URI, Thumb::MTime, and Thumb::Size are stored for cache validation.
 *     Older thumbnails without the optional Size field remain supported.
 */


enum {
	THUMB_SIZE_NORMAL = 128,
	THUMB_SIZE_LARGE =  256
};

#define THUMB_MARKER_URI    "tEXt::Thumb::URI"
#define THUMB_MARKER_MTIME  "tEXt::Thumb::MTime"
#define THUMB_MARKER_SIZE   "tEXt::Thumb::Size"
#define THUMB_MARKER_WIDTH  "tEXt::Thumb::Image::Width"
#define THUMB_MARKER_HEIGHT "tEXt::Thumb::Image::Height"
#define THUMB_MARKER_APP    "tEXt::Software"

/*
 *-----------------------------------------------------------------------------
 * thumbnail loader
 *-----------------------------------------------------------------------------
 */


static void thumb_loader_std_error_cb(ImageLoader *il, gpointer data);
static gint thumb_loader_std_setup(ThumbLoaderStd *tl, FileData *fd);


ThumbLoaderStd *thumb_loader_std_new(gint width, gint height)
{
	ThumbLoaderStd *tl;

	tl = g_new0(ThumbLoaderStd, 1);

	tl->standard_loader = TRUE;
	tl->requested_width = width;
	tl->requested_height = height;
	tl->cache_enable = options->thumbnails.enable_caching;

	return tl;
}

void thumb_loader_std_set_callbacks(ThumbLoaderStd *tl,
				    ThumbLoaderStd::Func func_done,
				    ThumbLoaderStd::Func func_error,
				    ThumbLoaderStd::Func func_progress,
				    gpointer data)
{
	if (!tl) return;

	tl->func_done = func_done;
	tl->func_error = func_error;
	tl->func_progress = func_progress;
	tl->data = data;
}

static void thumb_loader_std_reset(ThumbLoaderStd *tl)
{
	g_clear_object(&tl->il);
	g_clear_object(&tl->cached_pixbuf);

	file_data_unref(tl->fd);
	tl->fd = nullptr;

	g_free(tl->thumb_path);
	tl->thumb_path = nullptr;

	g_free(tl->thumb_uri);
	tl->thumb_uri = nullptr;
	tl->local_uri = nullptr;

	tl->thumb_path_local = FALSE;

	tl->cache_hit = FALSE;

	tl->source_missing = FALSE;
	tl->source_mtime = 0;
	tl->source_size = 0;
	tl->source_mode = 0;

	tl->progress = 0.0;
}

static gchar *thumb_std_cache_path(const gchar *path, const gchar *uri, gboolean local,
				   const gchar *cache_subfolder)
{
	if (!path || !uri || !cache_subfolder) return nullptr;

	g_autofree gchar *md5_text = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
	if (!md5_text) return nullptr;

	g_autofree gchar *name = g_strconcat(md5_text, THUMB_NAME_EXTENSION, NULL);

	if (local)
		{
		g_autofree gchar *base = remove_level_from_path(path);

		return g_build_filename(base, THUMB_FOLDER_LOCAL, cache_subfolder, name, NULL);
		}

	return g_build_filename(get_thumbnails_standard_cache_dir(), cache_subfolder, name, NULL);
}

static gchar *thumb_loader_std_cache_path(ThumbLoaderStd *tl, gboolean local, GdkPixbuf *pixbuf, gboolean fail)
{
	const gchar *folder;
	gint w;
	gint h;

	if (!tl->fd || !tl->thumb_uri) return nullptr;

	if (pixbuf)
		{
		w = gdk_pixbuf_get_width(pixbuf);
		h = gdk_pixbuf_get_height(pixbuf);
		}
	else
		{
		w = tl->requested_width;
		h = tl->requested_height;
		}

	if (fail)
		{
		folder = THUMB_FOLDER_FAIL;
		}
	else if (w > THUMB_SIZE_NORMAL || h > THUMB_SIZE_NORMAL)
		{
		folder = THUMB_FOLDER_LARGE;
		}
	else
		{
		folder = THUMB_FOLDER_NORMAL;
		}

	return thumb_std_cache_path(tl->fd->path,
				    (local) ?  tl->local_uri : tl->thumb_uri,
				    local, folder);
}

static gboolean thumb_size_matches(GdkPixbuf *pixbuf, off_t source_size)
{
	const gchar *text = gdk_pixbuf_get_option(pixbuf, THUMB_MARKER_SIZE);
	if (!text) return TRUE; // Older and third-party thumbnails may omit this optional field.
	if (!g_ascii_isdigit(*text)) return FALSE;
	gchar *end = nullptr;
	const guint64 size = g_ascii_strtoull(text, &end, 10);
	return end != text && *end == '\0' && source_size >= 0 && size == static_cast<guint64>(source_size);
}

static gboolean thumb_loader_std_fail_check(ThumbLoaderStd *tl)
{
	g_autofree gchar *fail_path = thumb_loader_std_cache_path(tl, FALSE, nullptr, TRUE);
	if (!isfile(fail_path)) return FALSE;

	gboolean result = FALSE;
	GdkPixbuf *pixbuf = nullptr;

	if (!tl->cache_retry)
		{
		g_autofree gchar *pathl = path_from_utf8(fail_path);
		pixbuf = gdk_pixbuf_new_from_file(pathl, nullptr);
		}

	if (pixbuf)
		{
		const gchar *mtime_str;

		mtime_str = gdk_pixbuf_get_option(pixbuf, THUMB_MARKER_MTIME);
		if (mtime_str && strtol(mtime_str, nullptr, 10) == tl->source_mtime &&
		    thumb_size_matches(pixbuf, tl->source_size))
			{
			result = TRUE;
			DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb fail valid: %s", tl->fd->path);
			DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "           thumb: %s", fail_path);
			}

		g_object_unref(G_OBJECT(pixbuf));
		}

	if (!result) unlink_file(fail_path);

	return result;
}

static gboolean thumb_loader_std_validate(ThumbLoaderStd *tl, GdkPixbuf *pixbuf)
{
	const gchar *valid_uri;
	const gchar *uri;
	const gchar *mtime_str;
	time_t mtime;
	gint w;
	gint h;

	if (!pixbuf) return FALSE;

	w = gdk_pixbuf_get_width(pixbuf);
	h = gdk_pixbuf_get_height(pixbuf);

	if (w != THUMB_SIZE_NORMAL && w != THUMB_SIZE_LARGE &&
	    h != THUMB_SIZE_NORMAL && h != THUMB_SIZE_LARGE) return FALSE;

	valid_uri = (tl->thumb_path_local) ? tl->local_uri : tl->thumb_uri;

	uri = gdk_pixbuf_get_option(pixbuf, THUMB_MARKER_URI);
	mtime_str = gdk_pixbuf_get_option(pixbuf, THUMB_MARKER_MTIME);

	if (!mtime_str || !uri || !valid_uri) return FALSE;
	if (strcmp(uri, valid_uri) != 0) return FALSE;

	mtime = strtol(mtime_str, nullptr, 10);
	if (!tl->source_missing && (tl->source_mtime != mtime || !thumb_size_matches(pixbuf, tl->source_size))) return FALSE;

	return TRUE;
}

namespace
{

struct ThumbSaveJob
{
	ThumbSaveJob() = default;
	ThumbSaveJob(const ThumbSaveJob &) = delete;
	ThumbSaveJob &operator=(const ThumbSaveJob &) = delete;
	~ThumbSaveJob()
	{
		g_object_unref(pixbuf);
	}

	GdkPixbuf *pixbuf = nullptr; /**< owned */
	std::string source; /**< UTF-8 path of the image */
	std::string thumb_pathl; /**< in the file system encoding */
	std::string uri;
	std::string mtime;
	std::string size;
	mode_t mode = 0;
};

struct ThumbSaveQueue
{
	GMutex mutex;
	GCond cond;
	std::multiset<std::string> sources; /**< images whose thumbnails are being written */
};

ThumbSaveQueue &thumb_save_queue()
{
	static ThumbSaveQueue queue{};
	return queue;
}

/* Runs in a thread: writes a temporary file, then renames it into place */
void thumb_save_run(gpointer data, gpointer)
{
	std::unique_ptr<ThumbSaveJob> job(static_cast<ThumbSaveJob *>(data));

	static gint counter = 0;
	g_autofree gchar *tmp_pathl = g_strdup_printf("%s.%d.tmp", job->thumb_pathl.c_str(), g_atomic_int_add(&counter, 1));
	g_autofree gchar *mark_app = g_strdup_printf("%s %s", GQ_APPNAME, VERSION);
	gboolean success = gdk_pixbuf_save(job->pixbuf, tmp_pathl, "png", nullptr,
	                                   THUMB_MARKER_URI, job->uri.c_str(),
	                                   THUMB_MARKER_MTIME, job->mtime.c_str(),
	                                   THUMB_MARKER_SIZE, job->size.c_str(),
	                                   THUMB_MARKER_APP, mark_app,
	                                   NULL);
	if (success)
		{
		chmod(tmp_pathl, job->mode);
		success = g_rename(tmp_pathl, job->thumb_pathl.c_str()) == 0;
		}
	if (!success) g_unlink(tmp_pathl);

	auto &queue = thumb_save_queue();
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&queue.mutex);
	queue.sources.erase(queue.sources.find(job->source));
	g_cond_broadcast(&queue.cond);
}

void thumb_save_push(ThumbSaveJob *job)
{
	constexpr gint save_threads = 2;
	static GThreadPool *pool = g_thread_pool_new(thumb_save_run, nullptr, save_threads, FALSE, nullptr);

	auto &queue = thumb_save_queue();
	{
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&queue.mutex);
	queue.sources.insert(job->source);
	}
	g_thread_pool_push(pool, job, nullptr);
}

/* Waits until the thumbnails of source, or all thumbnails if it is nullptr, are written */
void thumb_save_wait(const gchar *source)
{
	auto &queue = thumb_save_queue();
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&queue.mutex);
	while (source ? queue.sources.count(source) > 0 : !queue.sources.empty())
		{
		g_cond_wait(&queue.cond, &queue.mutex);
		}
}

} // namespace

static void thumb_loader_std_save(ThumbLoaderStd *tl, GdkPixbuf *pixbuf)
{
	gboolean fail;

	if (!tl->cache_enable || tl->cache_hit || tl->source_missing) return;
	if (cache_source_is_thumbnail(tl->fd->path)) return;
	if (tl->thumb_path) return;

	if (!pixbuf)
		{
		/* local failures are not stored */
		if (tl->cache_local) return;

		pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
		fail = TRUE;
		}
	else
		{
		g_object_ref(pixbuf);
		fail = FALSE;
		}

	tl->thumb_path = thumb_loader_std_cache_path(tl, tl->cache_local, pixbuf, fail);
	if (!tl->thumb_path)
		{
		g_object_unref(G_OBJECT(pixbuf));
		return;
		}
	tl->thumb_path_local = tl->cache_local;

	/* create thumbnail dir if needed */
	g_autofree gchar *base_path = remove_level_from_path(tl->thumb_path);
	if (tl->cache_local)
		{
		if (!isdir(base_path))
			{
			g_autofree gchar *source_base = remove_level_from_path(tl->fd->path);
			struct stat st;

			if (stat_utf8(source_base, &st))
				{
				recursive_mkdir_if_not_exists(base_path, st.st_mode);
				}
			}
		}
	else
		{
		recursive_mkdir_if_not_exists(base_path, S_IRWXU);
		}

	DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb saving: %s", tl->fd->path);
	DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "       saved: %s", tl->thumb_path);

	/* Encoding the PNG takes longer than decoding a JPEG at reduced size;
	 * write it in the background so the thumbnail is shown at once.
	 */
	auto *job = new ThumbSaveJob();
	job->pixbuf = pixbuf;
	job->source = tl->fd->path;
	g_autofree gchar *thumb_pathl = path_from_utf8(tl->thumb_path);
	job->thumb_pathl = thumb_pathl;
	job->uri = (tl->cache_local) ? tl->local_uri : tl->thumb_uri;
	job->mtime = std::to_string(static_cast<unsigned long long>(tl->source_mtime));
	job->size = std::to_string(static_cast<unsigned long long>(tl->source_size));
	job->mode = (tl->cache_local) ? tl->source_mode : S_IRUSR | S_IWUSR;
	thumb_save_push(job);
}

void thumb_std_wait_for_saves()
{
	thumb_save_wait(nullptr);
}

static void thumb_loader_std_set_fallback(ThumbLoaderStd *tl)
{
	if (tl->fd->thumb_pixbuf) g_object_unref(tl->fd->thumb_pixbuf);
	tl->fd->thumb_pixbuf = pixbuf_fallback(tl->fd, tl->requested_width, tl->requested_height);
	thumb_pixbuf_set_requested_size(tl->fd->thumb_pixbuf, tl->requested_width, tl->requested_height);
}


void thumb_loader_std_calibrate_pixbuf(FileData *fd, GdkPixbuf *pixbuf)
{
	if (!options->thumbnails.use_color_management) return;

	ColorManProfileType color_profile_from_image = COLOR_PROFILE_NONE;
	ColorProfile profile = exif_get_color_profile(fd, color_profile_from_image);

	if (color_profile_from_image == COLOR_PROFILE_NONE) return;

	// transform image, we always use sRGB as target for thumbnails
	constexpr ColorManProfileType screen_type = COLOR_PROFILE_SRGB;

	std::unique_ptr<ColorMan> cm = nullptr;
	if (!profile.empty())
		{
		cm.reset(color_man_new_embedded(pixbuf, profile,
		                                screen_type, nullptr, {}));
		}
	else
		{
		cm.reset(color_man_new(pixbuf, COLOR_PROFILE_MEM, nullptr,
		                       screen_type, nullptr, {}));
		}

	if(cm)
		{
		const gint sw = gdk_pixbuf_get_width(pixbuf);
		const gint sh = gdk_pixbuf_get_height(pixbuf);

		cm->correct_region(pixbuf, {0, 0, sw, sh});
		}
}

static GdkPixbuf *thumb_loader_std_finish(ThumbLoaderStd *tl, GdkPixbuf *pixbuf, gboolean shrunk)
{
	GdkPixbuf *pixbuf_thumb = nullptr;
	GdkPixbuf *result;
	GdkPixbuf *rotated = nullptr;
	gint sw;
	gint sh;


	if (!tl->cache_hit && options->image.exif_rotate_enable)
		{
		if (!tl->fd->exif_orientation)
			{
			if (tl->fd->supports_exif_orientation())
				{
				tl->fd->exif_orientation = metadata_read_int(tl->fd, ORIENTATION_KEY, EXIF_ORIENTATION_TOP_LEFT);
				}
			else
				{
				tl->fd->exif_orientation = EXIF_ORIENTATION_TOP_LEFT;
				}
			}

		if (tl->fd->exif_orientation != EXIF_ORIENTATION_TOP_LEFT)
			{
			rotated = pixbuf_apply_orientation(pixbuf, tl->fd->exif_orientation);
			pixbuf = rotated;
			}
		}

	sw = gdk_pixbuf_get_width(pixbuf);
	sh = gdk_pixbuf_get_height(pixbuf);

	if (tl->cache_enable && !tl->source_missing)
		{
		if (!tl->cache_hit)
			{
			gint cache_w;
			gint cache_h;

			if (tl->requested_width > THUMB_SIZE_NORMAL || tl->requested_height > THUMB_SIZE_NORMAL)
				{
				cache_w = cache_h = THUMB_SIZE_LARGE;
				}
			else
				{
				cache_w = cache_h = THUMB_SIZE_NORMAL;
				}

			if (sw > cache_w || sh > cache_h || shrunk)
				{
				gint thumb_w;
				gint thumb_h;
				struct stat st;

				if (pixbuf_scale_aspect(cache_w, cache_h, sw, sh,
				                        thumb_w, thumb_h))
					{
					pixbuf_thumb = gdk_pixbuf_scale_simple(pixbuf, thumb_w, thumb_h,
					                                       options->thumbnails.quality);
					}
				else
					{
					pixbuf_thumb = g_object_ref(pixbuf);
					}

				/* do not save the thumbnail if the source file has changed meanwhile -
				   the thumbnail is most probably broken */
				if (stat_utf8(tl->fd->path, &st) &&
				    tl->source_mtime == st.st_mtime &&
				    tl->source_size == st.st_size)
					{
					thumb_loader_std_save(tl, pixbuf_thumb);
					}
				}
			}
		else if (tl->cache_local && !tl->thumb_path_local)
			{
			/* A local cache save was requested, but a valid thumb is in $HOME,
			 * so specifically save as a local thumbnail.
			 */
			g_free(tl->thumb_path);
			tl->thumb_path = nullptr;

			tl->cache_hit = FALSE;

			DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb copied: %s", tl->fd->path);

			thumb_loader_std_save(tl, pixbuf);
			}
		}

	if (sw <= tl->requested_width && sh <= tl->requested_height)
		{
		result = g_object_ref(pixbuf);
		}
	else
		{
		gint thumb_w;
		gint thumb_h;

		// Scale the display thumbnail from the original, independently of the disk cache.
		if (pixbuf_scale_aspect(tl->requested_width, tl->requested_height, sw, sh,
		                        thumb_w, thumb_h))
			{
			result = gdk_pixbuf_scale_simple(pixbuf, thumb_w, thumb_h,
			                                 options->thumbnails.quality);
			}
		else
			{
			result = g_object_ref(pixbuf);
			}
		}

	// apply color correction, if required
	thumb_loader_std_calibrate_pixbuf(tl->fd, result);

	if (pixbuf_thumb) g_object_unref(pixbuf_thumb);
	if (rotated) g_object_unref(rotated);

	return result;
}

static gboolean thumb_loader_std_next_source(ThumbLoaderStd *tl, gboolean remove_broken)
{
	g_clear_object(&tl->il);

	if (tl->thumb_path)
		{
		if (!tl->thumb_path_local && remove_broken)
			{
			DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb broken, unlinking: %s", tl->thumb_path);
			unlink_file(tl->thumb_path);
			}

		g_free(tl->thumb_path);
		tl->thumb_path = nullptr;

		if (!tl->thumb_path_local)
			{
			tl->thumb_path = thumb_loader_std_cache_path(tl, TRUE, nullptr, FALSE);
			if (isfile(tl->thumb_path))
				{
				FileData *fd = file_data_new_no_grouping(tl->thumb_path);
				if (thumb_loader_std_setup(tl, fd))
					{
					file_data_unref(fd);
					tl->thumb_path_local = TRUE;
					return TRUE;
					}
				file_data_unref(fd);
				}

			g_free(tl->thumb_path);
			tl->thumb_path = nullptr;
			}

		if (!tl->source_missing && thumb_loader_std_setup(tl, tl->fd)) return TRUE;
		}

	thumb_loader_std_save(tl, nullptr);
	return FALSE;
}

static void thumb_loader_std_complete(ThumbLoaderStd *tl, GdkPixbuf *pixbuf, gboolean shrunk)
{
	if (tl->fd)
		{
		g_clear_object(&tl->fd->thumb_pixbuf);
		tl->fd->thumb_pixbuf = thumb_loader_std_finish(tl, pixbuf, shrunk);
		thumb_pixbuf_set_requested_size(tl->fd->thumb_pixbuf, tl->requested_width, tl->requested_height);
		}

	if (tl->func_done) tl->func_done(tl, tl->data);
}

static void thumb_loader_std_done_cb(ImageLoader *il, gpointer data)
{
	auto tl = static_cast<ThumbLoaderStd *>(data);
	GdkPixbuf *pixbuf;

	DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb image done: %s", tl->fd ? tl->fd->path : "???");
	DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "            from: %s", image_loader_get_fd(tl->il)->path);

	pixbuf = image_loader_get_pixbuf(tl->il);
	if (!pixbuf)
		{
		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "…but no pixbuf");
		thumb_loader_std_error_cb(il, data);
		return;
		}

	if (tl->thumb_path && !tl->cached_pixbuf && !thumb_loader_std_validate(tl, pixbuf))
		{
		if (thumb_loader_std_next_source(tl, TRUE)) return;

		if (tl->func_error) tl->func_error(tl, tl->data);
		return;
		}

	tl->cache_hit = tl->thumb_path && !tl->cached_pixbuf;

	if (tl->cache_hit && !tl->source_missing &&
	    (tl->requested_width > THUMB_SIZE_LARGE || tl->requested_height > THUMB_SIZE_LARGE) &&
	    gdk_pixbuf_get_width(pixbuf) < tl->requested_width &&
	    gdk_pixbuf_get_height(pixbuf) < tl->requested_height)
		{
		// Keep the valid disk cache and use it if the higher resolution load fails.
		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "Cached thumbnail is smaller than %dx%d; loading original: %s", tl->requested_width, tl->requested_height, tl->fd->path); // NOTRANSLATE: Thumbnail loading diagnostic.
		tl->cached_pixbuf = GDK_PIXBUF(g_object_ref(pixbuf));
		g_clear_object(&tl->il);
		if (thumb_loader_std_setup(tl, tl->fd)) return;
		thumb_loader_std_complete(tl, tl->cached_pixbuf, FALSE);
		return;
		}

	thumb_loader_std_complete(tl, pixbuf, image_loader_get_shrunk(il));
}

static void thumb_loader_std_error_cb(ImageLoader *il, gpointer data)
{
	auto tl = static_cast<ThumbLoaderStd *>(data);

	/* if at least some of the image is available, go to done */
	if (image_loader_get_pixbuf(tl->il) != nullptr)
		{
		thumb_loader_std_done_cb(il, data);
		return;
		}

	DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb image error: %s", tl->fd->path);
	DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "             from: %s", image_loader_get_fd(tl->il)->path);

	if (tl->cached_pixbuf)
		{
		tl->cache_hit = TRUE;
		thumb_loader_std_complete(tl, tl->cached_pixbuf, FALSE);
		return;
		}

	if (thumb_loader_std_next_source(tl, TRUE)) return;

	thumb_loader_std_set_fallback(tl);

	if (tl->func_error) tl->func_error(tl, tl->data);
}

static void thumb_loader_std_progress_cb(ImageLoader *, gdouble percent, gpointer data)
{
	auto tl = static_cast<ThumbLoaderStd *>(data);

	tl->progress = percent;

	if (tl->func_progress) tl->func_progress(tl, tl->data);
}

static gboolean thumb_loader_std_setup(ThumbLoaderStd *tl, FileData *fd)
{
	tl->il = image_loader_new(fd);
	/* Reading a cached thumbnail is quick, so it does not wait for the main image
	 * and is shown promptly. Generating a thumbnail waits for the main image.
	 * Cached thumbnails share the main image's priority rather than exceeding it;
	 * otherwise their completions would delay showing the main image.
	 */
	image_loader_set_priority(tl->il, fd != tl->fd ? G_PRIORITY_DEFAULT_IDLE : G_PRIORITY_LOW);

	// Decode enough detail for both the display and the standard cache. A square
	// bound also accommodates EXIF orientations that exchange width and height.
	const gint cache_size = tl->requested_width <= THUMB_SIZE_NORMAL && tl->requested_height <= THUMB_SIZE_NORMAL ?
	                        THUMB_SIZE_NORMAL : THUMB_SIZE_LARGE;
	const gint decode_size = std::max({cache_size, tl->requested_width, tl->requested_height});
	image_loader_set_requested_size(tl->il, decode_size, decode_size);

	g_signal_connect(G_OBJECT(tl->il), "error", (GCallback)thumb_loader_std_error_cb, tl);
	if (tl->func_progress)
		{
		g_signal_connect(G_OBJECT(tl->il), "percent", (GCallback)thumb_loader_std_progress_cb, tl);
		}
	g_signal_connect(G_OBJECT(tl->il), "done", (GCallback)thumb_loader_std_done_cb, tl);

	/* Start generating from an idle callback, after a main image selected at
	 * the same time has started, so that generating waits for it.
	 */
	if (fd == tl->fd ? image_loader_start_deferred(tl->il) : image_loader_start(tl->il))
		{
		return TRUE;
		}

	g_clear_object(&tl->il);
	return FALSE;
}

/*
 * Note: Currently local_cache only specifies where to save a _new_ thumb, if
 *       a valid existing thumb is found anywhere the local thumb will not be created.
 */
void thumb_loader_std_set_cache(ThumbLoaderStd *tl, gboolean enable_cache, gboolean local, gboolean retry_failed)
{
	if (!tl) return;

	tl->cache_enable = enable_cache;
	tl->cache_local = local;
	tl->cache_retry = retry_failed;
}

gboolean thumb_loader_std_start(ThumbLoaderStd *tl, FileData *fd)
{
	struct stat st {};

	if (!tl || !fd) return FALSE;

	thumb_loader_std_reset(tl);


	tl->fd = file_data_ref(fd);
	tl->source_missing = !stat_utf8(fd->path, &st);
	if (tl->fd->format_class != FORMAT_CLASS_IMAGE && tl->fd->format_class != FORMAT_CLASS_RAWIMAGE && tl->fd->format_class != FORMAT_CLASS_VIDEO && tl->fd->format_class != FORMAT_CLASS_COLLECTION && tl->fd->format_class != FORMAT_CLASS_DOCUMENT && !options->file_filter.disable)
		{
		thumb_loader_std_set_fallback(tl);
		return FALSE;
		}
	tl->source_mtime = st.st_mtime;
	tl->source_size = st.st_size;
	tl->source_mode = st.st_mode;

	if (!cache_source_is_thumbnail(tl->fd->path))
		{
		g_autofree gchar *pathl = path_from_utf8(fd->path);
		tl->thumb_uri = g_filename_to_uri(pathl, nullptr, nullptr);
		tl->local_uri = filename_from_path(tl->thumb_uri);
		}

	if (tl->cache_enable)
		{
		gint found;

		tl->thumb_path = thumb_loader_std_cache_path(tl, FALSE, nullptr, FALSE);
		tl->thumb_path_local = FALSE;

		found = isfile(tl->thumb_path);
		if (found)
			{
			FileData *fd = file_data_new_no_grouping(tl->thumb_path);
			if (thumb_loader_std_setup(tl, fd))
				{
				file_data_unref(fd);
				return TRUE;
				}
			file_data_unref(fd);
			}

		if (thumb_loader_std_fail_check(tl) ||
		    !thumb_loader_std_next_source(tl, found))
			{
			thumb_loader_std_set_fallback(tl);
			return FALSE;
			}
		return TRUE;
		}

	if (tl->source_missing || !thumb_loader_std_setup(tl, tl->fd))
		{
		thumb_loader_std_save(tl, nullptr);
		thumb_loader_std_set_fallback(tl);
		return FALSE;
		}

	return TRUE;
}

void thumb_loader_std_free(ThumbLoaderStd *tl)
{
	if (!tl) return;

	thumb_loader_std_reset(tl);
	g_free(tl);
}

GdkPixbuf *thumb_loader_std_get_pixbuf(ThumbLoaderStd *tl)
{
	GdkPixbuf *pixbuf;

	if (tl && tl->fd && tl->fd->thumb_pixbuf)
		{
		pixbuf = g_object_ref(tl->fd->thumb_pixbuf);
		}
	else
		{
		pixbuf = pixbuf_fallback(nullptr, tl->requested_width, tl->requested_height);
		}

	return pixbuf;
}


struct ThumbValidate
{
	ThumbLoaderStd *tl;
	gchar *path;
	gint days;

	void (*func_valid)(const gchar *path, gboolean valid, gpointer data);
	gpointer data;

	guint idle_id; /* event source id */
};

static void thumb_loader_std_thumb_file_validate_free(ThumbValidate *tv)
{
	thumb_loader_std_free(tv->tl);
	g_free(tv->path);
	g_free(tv);
}

void thumb_loader_std_thumb_file_validate_cancel(ThumbLoaderStd *tl)
{
	if (!tl) return;

	auto *tv = static_cast<ThumbValidate *>(tl->data);

	g_clear_handle_id(&tv->idle_id, g_source_remove);

	thumb_loader_std_thumb_file_validate_free(tv);
}

static void thumb_loader_std_thumb_file_validate_finish(ThumbValidate *tv, gboolean valid)
{
	if (tv->func_valid) tv->func_valid(tv->path, valid, tv->data);

	thumb_loader_std_thumb_file_validate_free(tv);
}

static void thumb_loader_std_thumb_file_validate_done_cb(ThumbLoaderStd *, gpointer data)
{
	auto tv = static_cast<ThumbValidate *>(data);
	GdkPixbuf *pixbuf;
	gboolean valid = FALSE;

	/* get the original thumbnail pixbuf (unrotated, with original options)
	   this is called from image_loader done callback, so tv->tl->il must exist*/
	pixbuf = image_loader_get_pixbuf(tv->tl->il);
	if (pixbuf)
		{
		const gchar *uri;
		const gchar *mtime_str;

		uri = gdk_pixbuf_get_option(pixbuf, THUMB_MARKER_URI);
		mtime_str = gdk_pixbuf_get_option(pixbuf, THUMB_MARKER_MTIME);
		if (uri && mtime_str)
			{
			if (strncmp(uri, "file:", strlen("file:")) == 0)
				{
				struct stat st;

				g_autofree gchar *target = g_filename_from_uri(uri, nullptr, nullptr);
				if (stat(target, &st) == 0 &&
				    st.st_mtime == strtol(mtime_str, nullptr, 10) && thumb_size_matches(pixbuf, st.st_size))
					{
					valid = TRUE;
					}
				}
			else
				{
				struct stat st;

				DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb uri foreign, doing day check: %s", uri);

				if (stat_utf8(tv->path, &st))
					{
					time_t now;

					now = time(nullptr);
					if (st.st_atime >= now - (static_cast<time_t>(tv->days) * 24 * 60 * 60))
						{
						valid = TRUE;
						}
					}
				}
			}
		else
			{
			DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "invalid image found in std cache: %s", tv->path);
			}
		}

	thumb_loader_std_thumb_file_validate_finish(tv, valid);
}

static void thumb_loader_std_thumb_file_validate_error_cb(ThumbLoaderStd *, gpointer data)
{
	auto tv = static_cast<ThumbValidate *>(data);

	thumb_loader_std_thumb_file_validate_finish(tv, FALSE);
}

static gboolean thumb_loader_std_thumb_file_validate_idle_cb(gpointer data)
{
	auto tv = static_cast<ThumbValidate *>(data);

	tv->idle_id = 0;
	thumb_loader_std_thumb_file_validate_finish(tv, FALSE);

	return G_SOURCE_REMOVE;
}

/**
 * @brief Validates a non local thumbnail file,
 * calling func_valid with the information when app is idle
 * for thumbnail's without a file: uri, validates against allowed_age in days
 */
ThumbLoaderStd *thumb_loader_std_thumb_file_validate(const gchar *thumb_path, gint allowed_days,
						     void (*func_valid)(const gchar *path, gboolean valid, gpointer data),
						     gpointer data)
{
	ThumbValidate *tv;

	tv = g_new0(ThumbValidate, 1);

	tv->tl = thumb_loader_std_new(THUMB_SIZE_LARGE, THUMB_SIZE_LARGE);
	thumb_loader_std_set_callbacks(tv->tl,
				       thumb_loader_std_thumb_file_validate_done_cb,
				       thumb_loader_std_thumb_file_validate_error_cb,
				       nullptr,
				       tv);
	thumb_loader_std_reset(tv->tl);

	tv->path = g_strdup(thumb_path);
	tv->days = allowed_days;
	tv->func_valid = func_valid;
	tv->data = data;

	FileData *fd = file_data_new_no_grouping(thumb_path);
	if (!thumb_loader_std_setup(tv->tl, fd))
		{
		tv->idle_id = g_idle_add(thumb_loader_std_thumb_file_validate_idle_cb, tv);
		}
	else
		{
		tv->idle_id = 0;
		}

	file_data_unref(fd);
	return tv->tl;
}

static void thumb_std_maint_remove_one(const gchar *source, const gchar *uri, gboolean local,
				       const gchar *subfolder)
{
	g_autofree gchar *thumb_path = thumb_std_cache_path(source,
	                                                    local ? filename_from_path(uri) : uri,
	                                                    local,
	                                                    subfolder);
	if (isfile(thumb_path))
		{
		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb removing: %s", thumb_path);
		unlink_file(thumb_path);
		}
}

/* this also removes local thumbnails (the source is gone so it makes sense) */
void thumb_std_maint_removed(const gchar *source)
{
	/* A pending write must not recreate the removed thumbnail */
	thumb_save_wait(source);

	g_autofree gchar *sourcel = path_from_utf8(source);
	g_autofree gchar *uri = g_filename_to_uri(sourcel, nullptr, nullptr);

	/* all this to remove a thumbnail? */

	thumb_std_maint_remove_one(source, uri, FALSE, THUMB_FOLDER_NORMAL);
	thumb_std_maint_remove_one(source, uri, FALSE, THUMB_FOLDER_LARGE);
	thumb_std_maint_remove_one(source, uri, FALSE, THUMB_FOLDER_FAIL);
	thumb_std_maint_remove_one(source, uri, TRUE, THUMB_FOLDER_NORMAL);
	thumb_std_maint_remove_one(source, uri, TRUE, THUMB_FOLDER_LARGE);
}

struct TMaintMove
{
	gchar *source;
	gchar *dest;

	ThumbLoaderStd *tl;
	gchar *source_uri;
	gchar *thumb_path;

	gint pass;
};

static GList *thumb_std_maint_move_list = nullptr;
static GList *thumb_std_maint_move_tail = nullptr;


static void thumb_std_maint_move_step(TMaintMove *tm);
static gboolean thumb_std_maint_move_idle(gpointer data);


static void thumb_std_maint_move_validate_cb(const gchar *, gboolean, gpointer data)
{
	auto tm = static_cast<TMaintMove *>(data);
	GdkPixbuf *pixbuf;

	/* get the original thumbnail pixbuf (unrotated, with original options)
	   this is called from image_loader done callback, so tm->tl->il must exist*/
	pixbuf = image_loader_get_pixbuf(tm->tl->il);
	if (pixbuf)
		{
		const gchar *uri;
		const gchar *mtime_str;

		uri = gdk_pixbuf_get_option(pixbuf, THUMB_MARKER_URI);
		mtime_str = gdk_pixbuf_get_option(pixbuf, THUMB_MARKER_MTIME);

		if (uri && mtime_str && strcmp(uri, tm->source_uri) == 0)
			{
			/* The validation utility abuses ThumbLoader, and we
			 * abuse the utility just to load the thumbnail,
			 * but the loader needs to look sane for the save to complete.
			 */

			tm->tl->cache_enable = TRUE;
			tm->tl->cache_hit = FALSE;
			tm->tl->cache_local = FALSE;
			file_data_unref(tm->tl->fd);
			// Cache maintenance needs only this file, not a scan of its directory or sidecar groups.
			tm->tl->fd = file_data_new_simple(tm->dest);
			tm->tl->source_mtime = strtol(mtime_str, nullptr, 10);
			tm->tl->source_size = tm->tl->fd->size;

			g_autofree gchar *pathl = path_from_utf8(tm->tl->fd->path);
			g_free(tm->tl->thumb_uri);
			tm->tl->thumb_uri = g_filename_to_uri(pathl, nullptr, nullptr);
			tm->tl->local_uri = filename_from_path(tm->tl->thumb_uri);

			g_free(tm->tl->thumb_path);
			tm->tl->thumb_path = nullptr;
			tm->tl->thumb_path_local = FALSE;

			DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb move attempting save:");

			thumb_loader_std_save(tm->tl, pixbuf);
			}

		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb move unlink: %s", tm->thumb_path);
		unlink_file(tm->thumb_path);
		}

	thumb_std_maint_move_step(tm);
}

static void thumb_std_maint_move_step(TMaintMove *tm)
{
	const gchar *folder;

	tm->pass++;
	if (tm->pass > 2)
		{
		g_free(tm->source);
		g_free(tm->dest);
		g_free(tm->source_uri);
		g_free(tm->thumb_path);
		g_free(tm);

		if (thumb_std_maint_move_list)
			{
			g_idle_add_full(G_PRIORITY_LOW, thumb_std_maint_move_idle, nullptr, nullptr);
			}

		return;
		}

	folder = (tm->pass == 1) ? THUMB_FOLDER_NORMAL : THUMB_FOLDER_LARGE;

	g_free(tm->thumb_path);
	tm->thumb_path = thumb_std_cache_path(tm->source, tm->source_uri, FALSE, folder);
	tm->tl = thumb_loader_std_thumb_file_validate(tm->thumb_path, 0,
						      thumb_std_maint_move_validate_cb, tm);
}

static gboolean thumb_std_maint_move_idle(gpointer)
{
	if (thumb_std_maint_move_list)
		{
		auto *tm = static_cast<TMaintMove *>(thumb_std_maint_move_list->data);

		thumb_std_maint_move_list = g_list_remove(thumb_std_maint_move_list, tm);
		if (!thumb_std_maint_move_list) thumb_std_maint_move_tail = nullptr;

		/* Move the thumbnail only once it is written */
		thumb_save_wait(tm->source);

		g_autofree gchar *pathl = path_from_utf8(tm->source);
		tm->source_uri = g_filename_to_uri(pathl, nullptr, nullptr);

		tm->pass = 0;

		thumb_std_maint_move_step(tm);
		}

	return G_SOURCE_REMOVE;
}

/* This will schedule a move of the thumbnail for source image to dest when idle.
 * We do this so that file renaming or moving speed is not sacrificed by
 * moving the thumbnails at the same time because:
 *
 * This cache design requires the tedious task of loading the png thumbnails and saving them.
 *
 * The thumbnails are processed when the app is idle. If the app
 * exits early well too bad - they can simply be regenerated from scratch.
 */
/** @FIXME This does not manage local thumbnails (fixme ?)
 */
void thumb_std_maint_moved(const gchar *source, const gchar *dest)
{
	TMaintMove *tm;

	tm = g_new0(TMaintMove, 1);
	tm->source = g_strdup(source);
	tm->dest = g_strdup(dest);

	if (!thumb_std_maint_move_list)
		{
		g_idle_add_full(G_PRIORITY_LOW, thumb_std_maint_move_idle, nullptr, nullptr);
		}

	if (thumb_std_maint_move_tail)
		{
		thumb_std_maint_move_tail = g_list_append(thumb_std_maint_move_tail, tm);
		thumb_std_maint_move_tail = thumb_std_maint_move_tail->next;
		}
	else
		{
		thumb_std_maint_move_list = g_list_append(thumb_std_maint_move_list, tm);
		thumb_std_maint_move_tail = thumb_std_maint_move_list;
		}
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
