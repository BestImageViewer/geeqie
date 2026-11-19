/*
 * Copyright (C) 2021 The Geeqie Team
 *
 * Authors: Colin Clark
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

/**
 * @file
 * This uses libraw to extract a thumbnail from a raw image. The exiv2 library
 * does not (yet) extract thumbnails from .cr3 images.
 * LibRaw seems to be slower than exiv2, so let exiv2 have priority.
 */

#include "image-load-libraw.h"

#include <config.h>

#if HAVE_RAW

#include <algorithm>

#include <libraw/libraw.h>

#include "ui-fileops.h"

guchar *libraw_get_preview(const gchar *path, gsize &data_len)
{
	auto lr = std::make_unique<LibRaw>();

	g_autofree gchar *pathl = path_from_utf8(path);
	int ret = lr->open_file(pathl);
	if (ret == LIBRAW_SUCCESS)
		{
		ret = lr->unpack_thumb();
		lr->recycle_datastream();
		if (ret == LIBRAW_SUCCESS && lr->is_jpeg_thumb())
			{
			auto *b = static_cast<guchar *>(g_try_malloc(lr->imgdata.thumbnail.tlength));
			if (!b) return nullptr;

			std::copy_n(lr->imgdata.thumbnail.thumb, lr->imgdata.thumbnail.tlength, b);
			data_len = lr->imgdata.thumbnail.tlength;

			return b;
			}
		}

	return nullptr;
}

#else /* !define HAVE_RAW */

guchar *libraw_get_preview(const gchar *, gsize &)
{
	return nullptr;
}

#endif

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
