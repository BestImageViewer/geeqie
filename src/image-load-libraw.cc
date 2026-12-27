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

#include <libraw/libraw.h>

#include "ui-fileops.h"

std::vector<guchar> libraw_get_preview(const gchar *path)
{
	LibRaw lr{};

	g_autofree gchar *pathl = path_from_utf8(path);
	int ret = lr.open_file(pathl);
	if (ret != LIBRAW_SUCCESS) return {};

	ret = lr.unpack_thumb();
	lr.recycle_datastream();
	if (ret != LIBRAW_SUCCESS || !lr.is_jpeg_thumb()) return {};

	try
		{
		const auto &thumbnail = lr.imgdata.thumbnail;
		return { thumbnail.thumb, thumbnail.thumb + thumbnail.tlength };
		}
	catch (const std::bad_alloc &)
		{
		return {};
		}
}

#else /* !define HAVE_RAW */

std::vector<guchar> libraw_get_preview(const gchar *)
{
	return {};
}

#endif

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
