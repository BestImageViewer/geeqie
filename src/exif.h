/*
 * Copyright (C) 2006 John Ellis
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Authors: Eric Swalens, Quy Tonthat, John Ellis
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

/** @file exif.h
 * @ingroup metadata
 */

#ifndef EXIF_H
#define EXIF_H

#include <optional>

#include <glib.h>

enum ColorManProfileType : int;
enum MetadataFormat : gint;

struct ColorManMemData;
struct ExifData;
struct ExifItem;
class FileData;


/** @addtogroup metadata
 * @{
 */

/*
 *-----------------------------------------------------------------------------
 * Data storage
 *-----------------------------------------------------------------------------
 */

struct ExifRational
{
	guint32 num;
	guint32 den;
};


/* enums useful for image manipulation */

enum ExifOrientationType {
	EXIF_ORIENTATION_UNKNOWN	= 0,
	EXIF_ORIENTATION_TOP_LEFT	= 1,
	EXIF_ORIENTATION_TOP_RIGHT	= 2,
	EXIF_ORIENTATION_BOTTOM_RIGHT	= 3,
	EXIF_ORIENTATION_BOTTOM_LEFT	= 4,
	EXIF_ORIENTATION_LEFT_TOP	= 5,
	EXIF_ORIENTATION_RIGHT_TOP	= 6,
	EXIF_ORIENTATION_RIGHT_BOTTOM	= 7,
	EXIF_ORIENTATION_LEFT_BOTTOM	= 8
};

/*
 *-----------------------------------------------------------------------------
 * implementation-specific functions
 *-----------------------------------------------------------------------------
 */
#if HAVE_EXIV2
void exif_init();

ExifData *exif_read(gchar *path, gchar *sidecar_path, GHashTable *modified_xmp);

ExifData *exif_get_original(ExifData *exif);

gboolean exif_write(ExifData *exif);
gboolean exif_write_sidecar(ExifData *exif, gchar *path);
gboolean exif_copy_crop_metadata(FileData *source, const gchar *destination, gint width, gint height, GError **error);

void exif_free(ExifData *exif);

/** Return an allocated UTF-8 filename for the source image. */
gchar *exif_get_image_path(ExifData *exif);

ExifItem *exif_get_item(ExifData *exif, const gchar *key);
ExifItem *exif_get_first_item(ExifData *exif);
ExifItem *exif_get_next_item(ExifData *exif);

gchar *exif_item_get_tag_name(ExifItem *item);
guint exif_item_get_tag_id(ExifItem *item);
guint exif_item_get_elements(ExifItem *item);
gboolean exif_item_is_unsigned_byte(ExifItem *item);
gchar *exif_item_get_data(ExifItem *item, guint *data_len);
gchar *exif_item_get_description(ExifItem *item);
const gchar *exif_item_get_format_name(ExifItem *item, gboolean brief);
gchar *exif_item_get_data_as_text(ExifItem *item, ExifData *exif);
std::optional<gint> exif_item_get_integer(ExifItem *item);
ExifRational *exif_item_get_rational(ExifItem *item, guint n, bool *sign = nullptr);
gchar *exif_item_get_string(ExifItem *item, gint idx);

gchar *exif_get_tag_description_by_key(const gchar *key);

bool exif_update_metadata(ExifData *exif, const gchar *key, const GList *values);
GList *exif_get_metadata(ExifData *exif, const gchar *key, MetadataFormat format);

/**
 * @brief Reads one XMP text value from an image or XMP sidecar
 *
 * Much faster than exif_read() for large images, which are not loaded into memory.
 * @return Newly allocated text, or nullptr if the file has no such value
 */
gchar *exif_read_xmp_text(const gchar *path, const gchar *key);

guchar *exif_get_color_profile(ExifData *exif, guint *data_len);

/* jpeg embedded icc support */
void exif_add_jpeg_color_profile(ExifData *exif, guchar *cp_data, guint cp_length);

/* support for so called "jpeg comment" */
gchar* exif_get_image_comment(FileData* fd);
void exif_set_image_comment(FileData* fd, const gchar* comment);

/*raw support */
guchar *exif_get_preview(const ExifData *exif, gsize &data_len, gint requested_width, gint requested_height);
void exif_free_preview(const guchar *buf);

/* jpeg embedded icc support */
bool exif_jpeg_parse_color(ExifData *exif, const guchar *data, guint size);
#endif
/*
 *-----------------------------------------------------------------------------
 * common functions
 *-----------------------------------------------------------------------------
 */

GHashTable *exif_get_formatted(ExifData *exif);
std::optional<gchar *> exif_get_formatted_by_key(ExifData *exif, const gchar *key);

gchar *exif_get_description_by_key(const gchar *key);

gchar *exif_get_data_as_text(ExifData *exif, const gchar *key);

ExifData *exif_read_fd(FileData *fd);

/**
 * @brief Reads one saved XMP text value, from the same source as exif_read_fd()
 *
 * Does not include unwritten changes.
 */
gchar *exif_read_xmp_text_fd(FileData *fd, const gchar *key);
void exif_free_fd(FileData *fd, ExifData *exif);

ColorManMemData exif_get_color_profile(FileData *fd, ColorManProfileType &color_profile_from_image);

/** @} */

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
