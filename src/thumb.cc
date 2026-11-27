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

#include "thumb.h"

#include <cstdio>
#include <cstring>

#include <glib-object.h>

#include "cache.h"
#include "exif.h"
#include "filedata.h"
#include "image-load.h"
#include "intl.h"
#include "metadata.h"
#include "options.h"
#include "pixbuf-util.h"
#include "thumb-standard.h"
#include "ui-fileops.h"


static void thumb_loader_error_cb(ImageLoader *il, gpointer data);
static void thumb_loader_setup(ThumbLoader *tl, FileData *fd);


/*
 *-----------------------------------------------------------------------------
 * thumbnail routines: creation, caching, and maintenance (public)
 *-----------------------------------------------------------------------------
 */

/* Save thumbnail to disk
 * or just mark failed thumbnail with 0 byte file (mark_failure = TRUE) */
static gboolean thumb_loader_save_thumbnail(ThumbLoader *tl, gboolean mark_failure)
{
	if (!tl || !tl->fd) return FALSE;
	if (!mark_failure && !tl->fd->thumb_pixbuf) return FALSE;

	g_autofree gchar *cache_dir = cache_create_location(CacheType::THUMB, tl->fd->path);
	if (!cache_dir) return FALSE;

	g_autofree gchar *name = g_strconcat(filename_from_path(tl->fd->path), GQ_CACHE_EXT_THUMB, NULL);
	g_autofree gchar *cache_path = g_build_filename(cache_dir, name, NULL);
	g_autofree gchar *pathl = path_from_utf8(cache_path);
	gboolean success = FALSE;

	if (mark_failure)
		{
		FILE *f = fopen(pathl, "w");

		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "Marking thumb failure: %s", cache_path); // NOTRANSLATE: Diagnostic message.
		if (f)
			{
			fclose(f);
			success = TRUE;
			}
		}
	else
		{
		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "Saving thumb: %s", cache_path); // NOTRANSLATE: Diagnostic message.
		success = pixbuf_to_file_as_png(tl->fd->thumb_pixbuf, pathl);
		}

	if (success)
		{
		/* set thumb time to that of source file */
		filetime_set(cache_path, filetime(tl->fd->path));
		}
	else
		{
		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "Saving failed: %s", pathl); // NOTRANSLATE: Diagnostic message.
		}

	return success;
}

static void thumb_loader_percent_cb(ImageLoader *, gdouble percent, gpointer data)
{
	auto tl = static_cast<ThumbLoader *>(data);

	tl->percent_done = percent;

	if (tl->func_progress) tl->func_progress(tl, tl->data);
}

static void thumb_loader_set_fallback(ThumbLoader *tl)
{
	if (tl->fd->thumb_pixbuf) g_object_unref(tl->fd->thumb_pixbuf);
	tl->fd->thumb_pixbuf = pixbuf_fallback(tl->fd, tl->max_w, tl->max_h);
	thumb_pixbuf_set_requested_size(tl->fd->thumb_pixbuf, tl->max_w, tl->max_h);
}

static void thumb_loader_done_cb(ImageLoader *il, gpointer data)
{
	auto tl = static_cast<ThumbLoader *>(data);
	GdkPixbuf *pixbuf;
	gint pw;
	gint ph;
	gint save;
	GdkPixbuf *rotated = nullptr;

	DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb done: %s", tl->fd->path);

	pixbuf = image_loader_get_pixbuf(tl->il);
	if (!pixbuf)
		{
		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "… but no pixbuf: %s", tl->fd->path);
		thumb_loader_error_cb(tl->il, tl);
		return;
		}

	if(!tl->cache_hit)
		{
			// apply color correction, if required
			thumb_loader_std_calibrate_pixbuf(tl->fd, pixbuf);
		}

	if (!tl->cache_hit && options->image.exif_rotate_enable)
		{
		if (!tl->fd->exif_orientation)
			{
			if (il->fd->supports_exif_orientation())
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

	pw = gdk_pixbuf_get_width(pixbuf);
	ph = gdk_pixbuf_get_height(pixbuf);

	if (tl->reuse_cached_size && tl->cache_enable)
		{
		gint w = pw;
		gint h = ph;
		if (!tl->cache_hit && (pw > options->thumbnails.size.width || ph > options->thumbnails.size.height))
			{
			pixbuf_scale_aspect(options->thumbnails.size.width, options->thumbnails.size.height, pw, ph, w, h);
			}
		g_clear_object(&tl->fd->thumb_pixbuf);
		tl->fd->thumb_pixbuf = (w != pw || h != ph) ?
		                          gdk_pixbuf_scale_simple(pixbuf, w, h, options->thumbnails.quality) :
		                          GDK_PIXBUF(g_object_ref(pixbuf));
		if (!tl->cache_hit && isfile(tl->fd->path)) thumb_loader_save_thumbnail(tl, FALSE);

		pixbuf_scale_aspect(tl->max_w, tl->max_h, w, h, pw, ph);
		if (pw != w || ph != h)
			{
			auto *scaled = gdk_pixbuf_scale_simple(tl->fd->thumb_pixbuf, pw, ph, options->thumbnails.quality);
			g_object_unref(tl->fd->thumb_pixbuf);
			tl->fd->thumb_pixbuf = scaled;
			}
		thumb_pixbuf_set_requested_size(tl->fd->thumb_pixbuf, tl->max_w, tl->max_h);
		if (rotated) g_object_unref(rotated);
		if (tl->func_done) tl->func_done(tl, tl->data);
		return;
		}

	if (tl->cache_hit && pw < tl->max_w && ph < tl->max_h)
		{
		/* cached thumbnail is smaller than requested, load original */
		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumbnail size mismatch, regenerating: %s", tl->fd->path);
		tl->cache_hit = FALSE;

		thumb_loader_setup(tl, tl->fd);

		g_signal_connect(G_OBJECT(tl->il), "done", (GCallback)thumb_loader_done_cb, tl);

		if (!image_loader_start(tl->il))
			{
			g_clear_object(&tl->il);

			DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "regeneration failure: %s", tl->fd->path);
			thumb_loader_error_cb(tl->il, tl);
			}
		return;
		}

	/* scale ?? */

	if (pw > tl->max_w || ph > tl->max_h)
		{
		if (tl->fd)
			{
			gint w;
			gint h;
			pixbuf_scale_aspect(tl->max_w, tl->max_h, pw, ph, w, h);

			if (tl->fd->thumb_pixbuf) g_object_unref(tl->fd->thumb_pixbuf);
			tl->fd->thumb_pixbuf = gdk_pixbuf_scale_simple(pixbuf, w, h, options->thumbnails.quality);
			}
		/* keep a larger cached thumbnail, loaded for a larger request */
		save = !tl->cache_hit;
		}
	else
		{
		if (tl->fd)
			{
			if (tl->fd->thumb_pixbuf) g_object_unref(tl->fd->thumb_pixbuf);
			tl->fd->thumb_pixbuf = g_object_ref(pixbuf);
			}
		save = image_loader_get_shrunk(il);
		}

	if (tl->fd) thumb_pixbuf_set_requested_size(tl->fd->thumb_pixbuf, tl->max_w, tl->max_h);

	if (rotated) g_object_unref(rotated);

	/* save it ? */
	if (tl->cache_enable && save && isfile(tl->fd->path))
		{
		thumb_loader_save_thumbnail(tl, FALSE);
		}

	if (tl->func_done) tl->func_done(tl, tl->data);
}

static void thumb_loader_error_cb(ImageLoader *il, gpointer data)
{
	auto tl = static_cast<ThumbLoader *>(data);

	/* if at least some of the image is available, go to done_cb */
	if (image_loader_get_pixbuf(tl->il) != nullptr)
		{
		thumb_loader_done_cb(il, data);
		return;
		}

	DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "thumb error: %s", tl->fd->path);

	g_clear_object(&tl->il);

	thumb_loader_set_fallback(tl);

	if (tl->func_error) tl->func_error(tl, tl->data);
}

static void thumb_loader_setup(ThumbLoader *tl, FileData *fd)
{
	g_clear_object(&tl->il);
	tl->il = image_loader_new(fd);
	image_loader_set_priority(tl->il, G_PRIORITY_LOW);

	/* this will speed up jpegs by up to 3x in some cases */
	image_loader_set_requested_size(tl->il,
	                                tl->reuse_cached_size && tl->cache_enable ? options->thumbnails.size.width : tl->max_w,
	                                tl->reuse_cached_size && tl->cache_enable ? options->thumbnails.size.height : tl->max_h);

	g_signal_connect(G_OBJECT(tl->il), "error", (GCallback)thumb_loader_error_cb, tl);
	if (tl->func_progress) g_signal_connect(G_OBJECT(tl->il), "percent", (GCallback)thumb_loader_percent_cb, tl);
}

void thumb_loader_set_callbacks(ThumbLoader *tl,
				ThumbLoader::Func func_done,
				ThumbLoader::Func func_error,
				ThumbLoader::Func func_progress,
				gpointer data)
{
	if (!tl) return;

	if (tl->standard_loader)
		{
		thumb_loader_std_set_callbacks(reinterpret_cast<ThumbLoaderStd *>(tl),
					       reinterpret_cast<ThumbLoaderStd::Func>(func_done),
					       reinterpret_cast<ThumbLoaderStd::Func>(func_error),
					       reinterpret_cast<ThumbLoaderStd::Func>(func_progress),
					       data);
		return;
		}

	tl->func_done = func_done;
	tl->func_error = func_error;
	tl->func_progress = func_progress;

	tl->data = data;
}

void thumb_loader_set_reuse_cached_size(ThumbLoader *tl, gboolean reuse)
{
	if (tl && !tl->standard_loader) tl->reuse_cached_size = reuse;
}

void thumb_loader_set_cache(ThumbLoader *tl, gboolean enable_cache, gboolean local, gboolean retry_failed)
{
	if (!tl) return;

	if (tl->standard_loader)
		{
		thumb_loader_std_set_cache(reinterpret_cast<ThumbLoaderStd *>(tl), enable_cache, local, retry_failed);
		return;
		}

	tl->cache_enable = enable_cache;
}


gboolean thumb_loader_start(ThumbLoader *tl, FileData *fd)
{
	if (!tl) return FALSE;

	if (tl->standard_loader)
		{
		return thumb_loader_std_start(reinterpret_cast<ThumbLoaderStd *>(tl), fd);
		}

	if (!tl->fd && !fd) return FALSE;

	if (!tl->fd) tl->fd = file_data_ref(fd);

	if (tl->fd->format_class != FORMAT_CLASS_IMAGE && tl->fd->format_class != FORMAT_CLASS_RAWIMAGE && tl->fd->format_class != FORMAT_CLASS_COLLECTION && tl->fd->format_class != FORMAT_CLASS_VIDEO && tl->fd->format_class != FORMAT_CLASS_DOCUMENT && !options->file_filter.disable)
		{
		thumb_loader_set_fallback(tl);
		return FALSE;
		}

	g_autofree gchar *cache_path = tl->cache_enable ? cache_find_location(CacheType::THUMB, tl->fd->path) : nullptr;
	if (cache_path && (cache_time_valid(cache_path, tl->fd->path) || !isfile(tl->fd->path)))
		{
		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "Found in cache:%s", tl->fd->path); // NOTRANSLATE: Diagnostic message.

		if (filesize(cache_path) == 0)
			{
			DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "Broken image mark found:%s", cache_path); // NOTRANSLATE: Diagnostic message.
			thumb_loader_set_fallback(tl);
			return FALSE;
			}

		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "Cache location:%s", cache_path); // NOTRANSLATE: Diagnostic message.
		}
	else
		{
		g_free(cache_path);
		cache_path = nullptr;
		}

	if (cache_path)
		{
		FileData *fd = file_data_new_no_grouping(cache_path);
		thumb_loader_setup(tl, fd);
		file_data_unref(fd);
		tl->cache_hit = TRUE;
		}
	else
		{
		thumb_loader_setup(tl, tl->fd);
		}

	g_signal_connect(G_OBJECT(tl->il), "done", (GCallback)thumb_loader_done_cb, tl);
	if (!image_loader_start(tl->il))
		{
		/* try from original if cache attempt */
		if (tl->cache_hit)
			{
			tl->cache_hit = FALSE;
			log_printf("%s", _("Thumbnail image in cache failed to load, trying to recreate.\n"));

			thumb_loader_setup(tl, tl->fd);
			g_signal_connect(G_OBJECT(tl->il), "done", (GCallback)thumb_loader_done_cb, tl);
			if (image_loader_start(tl->il)) return TRUE;
			}
		/* mark failed thumbnail in cache with 0 byte file */
		if (tl->cache_enable && isfile(tl->fd->path))
			{
			thumb_loader_save_thumbnail(tl, TRUE);
			}

		g_clear_object(&tl->il);
		thumb_loader_set_fallback(tl);
		return FALSE;
		}

	return TRUE;
}

GdkPixbuf *thumb_loader_get_pixbuf(ThumbLoader *tl)
{
	GdkPixbuf *pixbuf;

	if (tl && tl->standard_loader)
		{
		return thumb_loader_std_get_pixbuf(reinterpret_cast<ThumbLoaderStd *>(tl));
		}

	if (tl && tl->fd && tl->fd->thumb_pixbuf)
		{
		pixbuf = g_object_ref(tl->fd->thumb_pixbuf);
		}
	else
		{
		pixbuf = pixbuf_fallback(nullptr, tl->max_w, tl->max_h);
		}

	return pixbuf;
}

namespace
{

constexpr const gchar *thumb_requested_width_key = "gq-thumb-requested-width";
constexpr const gchar *thumb_requested_height_key = "gq-thumb-requested-height";

} // namespace

void thumb_pixbuf_set_requested_size(GdkPixbuf *pixbuf, gint width, gint height)
{
	if (!pixbuf) return;

	g_object_set_data(G_OBJECT(pixbuf), thumb_requested_width_key, GINT_TO_POINTER(width));
	g_object_set_data(G_OBJECT(pixbuf), thumb_requested_height_key, GINT_TO_POINTER(height));
}

gboolean thumb_pixbuf_satisfies(GdkPixbuf *pixbuf, gint width, gint height)
{
	if (!pixbuf) return FALSE;

	const gint requested_width = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pixbuf), thumb_requested_width_key));
	const gint requested_height = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pixbuf), thumb_requested_height_key));
	if (requested_width > 0 && requested_height > 0)
		{
		return requested_width >= width && requested_height >= height;
		}

	/* Thumbnails keep the aspect ratio, so one side reaches the requested size */
	return gdk_pixbuf_get_width(pixbuf) >= width || gdk_pixbuf_get_height(pixbuf) >= height;
}

ThumbLoader *thumb_loader_new(gint width, gint height)
{
	ThumbLoader *tl;

	/* non-std thumb loader is more effective for configurations with disabled caching
	   because it loads the thumbnails at the required size. loader_std loads
	   the thumbnails at the sizes appropriate for standard cache (typically 256x256 pixels)
	   and then performs one additional scaling */
	if (options->thumbnails.spec_standard && options->thumbnails.enable_caching)
		{
		return reinterpret_cast<ThumbLoader *>(thumb_loader_std_new(width, height));
		}

	tl = g_new0(ThumbLoader, 1);

	tl->cache_enable = options->thumbnails.enable_caching;
	tl->percent_done = 0.0;
	tl->max_w = width;
	tl->max_h = height;

	return tl;
}

void thumb_loader_free(ThumbLoader *tl)
{
	if (!tl) return;

	if (tl->standard_loader)
		{
		thumb_loader_std_free(reinterpret_cast<ThumbLoaderStd *>(tl));
		return;
		}

	g_clear_object(&tl->il);
	file_data_unref(tl->fd);

	if (tl->idle_done_id) g_source_remove(tl->idle_done_id);

	g_free(tl);
}

/* release thumb_pixbuf on file change - this forces reload. */
void thumb_notify_cb(FileData *fd, NotifyType type, gpointer)
{
	if ((type & (NOTIFY_REREAD | NOTIFY_CHANGE)) && fd->thumb_pixbuf)
		{
		DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "Notify thumb: %s %04x", fd->path, type); // NOTRANSLATE: Diagnostic message.
		g_object_unref(fd->thumb_pixbuf);
		fd->thumb_pixbuf = nullptr;
		}
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
