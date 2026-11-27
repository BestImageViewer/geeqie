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

/** @file thumb.h
 * @ingroup caches
 */

#ifndef THUMB_H
#define THUMB_H

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>

enum NotifyType : gint;

class FileData;
struct ImageLoader;

/** @addtogroup caches
 * @{
 */

struct ThumbLoader
{
	gboolean standard_loader;

	ImageLoader *il;
	FileData *fd;           /**< fd->pixbuf contains final (scaled) image when done */

	gboolean cache_enable;
	gboolean cache_hit;
	gboolean reuse_cached_size; /**< Scale private cache thumbnails without regenerating for display size. */
	gdouble percent_done;

	gint max_w;
	gint max_h;

	using Func = void (*)(ThumbLoader *, gpointer);
	Func func_done;
	Func func_error;
	Func func_progress;

	gpointer data;

	guint idle_done_id; /**< event source id */
};


ThumbLoader *thumb_loader_new(gint width, gint height);
void thumb_loader_set_callbacks(ThumbLoader *tl,
				ThumbLoader::Func func_done,
				ThumbLoader::Func func_error,
				ThumbLoader::Func func_progress,
				gpointer data);
void thumb_loader_set_cache(ThumbLoader *tl, gboolean enable_cache, gboolean local, gboolean retry_failed);
void thumb_loader_set_reuse_cached_size(ThumbLoader *tl, gboolean reuse);

gboolean thumb_loader_start(ThumbLoader *tl, FileData *fd);
void thumb_loader_free(ThumbLoader *tl);

GdkPixbuf *thumb_loader_get_pixbuf(ThumbLoader *tl);

/** Record the size @a pixbuf was requested at by a thumbnail loader. */
void thumb_pixbuf_set_requested_size(GdkPixbuf *pixbuf, gint width, gint height);
/**
 * @brief Checks whether a thumbnail is detailed enough for a @a width x @a height request
 *
 * A thumbnail requested at least as large qualifies even when the image is
 * smaller, so small images and fallback icons are not loaded again.
 */
gboolean thumb_pixbuf_satisfies(GdkPixbuf *pixbuf, gint width, gint height);

void thumb_notify_cb(FileData *fd, NotifyType type, gpointer data);

/** @} */

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
