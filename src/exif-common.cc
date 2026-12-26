/*
 * Copyright (C) 2006 John Ellis
 * Copyright (C) 2008 - 2016 The Geeqie Team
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

#include "exif.h"

#include <config.h>

#ifdef __linux__
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE
#endif
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <numeric>

#include <glib.h>

#include "cache.h"
#include "color-man-heif.h"
#include "color-man.h"
#include "date-time.h"
#include "filecache.h"
#include "filedata.h"
#if HAVE_JPEGXL
#include "image-load-jpegxl.h"
#endif
#include "intl.h"
#include "jpeg-parser.h"
#include "main-defines.h"
#include "misc.h"
#include "third-party/zonedetect.h"
#include "ui-fileops.h"
#include "win32-compat.h"

namespace
{

G_DEFINE_AUTOPTR_CLEANUP_FUNC(ZoneDetect, ZDCloseDatabase)

struct ExifFormattedText
{
	const gchar *key;
	const gchar *description;
	gchar *(*build_func)(ExifData *exif);
};

std::optional<gint> exif_get_integer(ExifData *exif, const gchar *key)
{
	ExifItem *item = exif_get_item(exif, key);

	return exif_item_get_integer(item);
}

ExifRational *exif_get_rational(ExifData *exif, const gchar *key, bool *sign = nullptr)
{
	ExifItem *item = exif_get_item(exif, key);

	return exif_item_get_rational(item, 0, sign);
}

gdouble exif_rational_to_double(const ExifRational *r, bool sign)
{
	if (!r || r->den == 0.0) return 0.0;

	if (sign) return static_cast<gdouble>(static_cast<gint>(r->num)) / static_cast<gdouble>(static_cast<gint>(r->den));
	return static_cast<gdouble>(r->num) / r->den;
}

gdouble exif_get_rational_as_double(ExifData *exif, const gchar *key)
{
	bool sign;
	ExifRational *r = exif_get_rational(exif, key, &sign);

	return exif_rational_to_double(r, sign);
}

gchar *remove_common_prefix(gchar *s, gchar *t)
{
	gint i;

	if (!s || !t) return t;

	for (i = 0; s[i] && t[i] && s[i] == t[i]; i++)
		;
	if (!i)
		return t;
	if (s[i-1] == ' ' || !s[i])
		{
		while (t[i] == ' ')
			i++;
		return t + i;
		}
	return s;
}

gdouble get_crop_factor(ExifData *exif)
{
	gdouble res_unit_tbl[] = {0.0, 25.4, 25.4, 10.0, 1.0, 0.001 };
	gdouble xres = exif_get_rational_as_double(exif, "Exif.Photo.FocalPlaneXResolution"); // NOTRANSLATE: Metadata key defined by the file format.
	gdouble yres = exif_get_rational_as_double(exif, "Exif.Photo.FocalPlaneYResolution"); // NOTRANSLATE: Metadata key defined by the file format.
	gdouble size;
	gdouble ratio;

	if (xres == 0.0 || yres == 0.0) return 0.0;

	auto res_unit = exif_get_integer(exif, "Exif.Photo.FocalPlaneResolutionUnit"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!res_unit) return 0.0;
	if (res_unit < 1 || res_unit > 5) return 0.0;

	auto w = exif_get_integer(exif, "Exif.Photo.PixelXDimension"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!w) return 0.0;
	auto h = exif_get_integer(exif, "Exif.Photo.PixelYDimension"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!h) return 0.0;

	const gdouble xsize = w.value() * res_unit_tbl[res_unit.value()] / xres;
	const gdouble ysize = h.value() * res_unit_tbl[res_unit.value()] / yres;

	ratio = xsize / ysize;

	if (ratio < 0.5 || ratio > 2.0) return 0.0; /* reasonable ratio */

	size = hypot(xsize, ysize);

	if (size < 1.0 || size > 100.0) return 0.0; /* reasonable sensor size in mm */

	return hypot(36, 24) / size;
}

gboolean remove_suffix(gchar *str, const gchar *suffix, gint suffix_len)
{
	gint str_len = strlen(str);

	if (suffix_len < 0) suffix_len = strlen(suffix);
	if (str_len < suffix_len) return FALSE;

	if (strcmp(str + str_len - suffix_len, suffix) != 0) return FALSE;
	str[str_len - suffix_len] = '\0';

	return TRUE;
}

gchar *exif_build_formatted_Camera(ExifData *exif)
{
	g_autofree gchar *make = exif_get_data_as_text(exif, "Exif.Image.Make"); // NOTRANSLATE: Metadata key defined by the file format.
	g_autofree gchar *model = exif_get_data_as_text(exif, "Exif.Image.Model"); // NOTRANSLATE: Metadata key defined by the file format.
	g_autofree gchar *software = exif_get_data_as_text(exif, "Exif.Image.Software"); // NOTRANSLATE: Metadata key defined by the file format.
	gchar *model2;
	gchar *software2;

	if (make)
		{
		g_strstrip(make);

		if (remove_suffix(make, " CORPORATION", 12)) { /* Nikon */ }
		else if (remove_suffix(make, " Corporation", 12)) { /* Pentax */ }
		else if (remove_suffix(make, " OPTICAL CO.,LTD", 16)) { /* OLYMPUS */ };
		}

	if (model)
		g_strstrip(model);

	if (software)
		{
		gint i;
		gint j;

		g_strstrip(software);

		/* remove superfluous spaces (pentax K100D) */
		for (i = 0, j = 0; software[i]; i++, j++)
			{
			if (software[i] == ' ' && software[i + 1] == ' ')
				i++;
			if (i != j) software[j] = software[i];
			}
		software[j] = '\0';
		}

	model2 = remove_common_prefix(make, model);
	software2 = remove_common_prefix(model2, software);

	return g_strdup_printf("%s%s%s%s%s%s",
	                       make ? make : "",
	                       (make && model2) ? " " : "",
	                       model2 ? model2 : "",
	                       (software2 && (make || model2)) ? " (" : "",
	                       software2 ? software2 : "",
	                       (software2 && (make || model2)) ? ")" : "");
}

gchar *exif_build_formatted_DateTime(ExifData *exif, const gchar *text_key, const gchar *subsec_key)
{
	g_autofree gchar *subsec = nullptr;

	gchar *text = exif_get_data_as_text(exif, text_key);
	if (text)
		{
		subsec = exif_get_data_as_text(exif, subsec_key);
		}
	else
		{
		text = exif_get_data_as_text(exif, "Exif.Image.DateTime"); // NOTRANSLATE: Metadata key defined by the file format.
		if (!text) return nullptr;

		subsec = exif_get_data_as_text(exif, "Exif.Photo.SubSecTime"); // NOTRANSLATE: Metadata key defined by the file format.
		}

	/* Convert the stuff into a tm struct */
	std::tm tm{};
	tm.tm_isdst = -1; // Camera wall-clock fields do not specify a timezone.
	if (strptime(text, "%Y:%m:%d %H:%M:%S", &tm))
		{
		g_free(text);
		return date_time_format(tm, nullptr, subsec);
		}

	if (subsec)
		{
		g_autofree gchar *tmp = text;
		text = g_strconcat(tmp, ".", subsec, NULL);
		}

	return text;
}

gchar *exif_build_formatted_DateTime(ExifData *exif)
{
	return exif_build_formatted_DateTime(exif, "Exif.Photo.DateTimeOriginal", "Exif.Photo.SubSecTimeOriginal"); // NOTRANSLATE: Metadata key defined by the file format.
}

gchar *exif_build_formatted_DateTimeDigitized(ExifData *exif)
{
	return exif_build_formatted_DateTime(exif, "Exif.Photo.DateTimeDigitized", "Exif.Photo.SubSecTimeDigitized"); // NOTRANSLATE: Metadata key defined by the file format.
}

gchar *exif_build_formatted_ShutterSpeed(ExifData *exif)
{
	ExifRational *r;

	r = exif_get_rational(exif, "Exif.Photo.ExposureTime"); // NOTRANSLATE: Metadata key defined by the file format.
	if (r && r->num && r->den)
		{
		gdouble n = static_cast<gdouble>(r->den) / static_cast<gdouble>(r->num);
		return g_strdup_printf("%s%.0fs", n > 1.0 ? "1/" : "",
						  n > 1.0 ? n : 1.0 / n);
		}

	r = exif_get_rational(exif, "Exif.Photo.ShutterSpeedValue"); // NOTRANSLATE: Metadata key defined by the file format.
	if (r && r->num  && r->den)
		{
		gdouble n = pow(2.0, exif_rational_to_double(r, true));

		/* Correct exposure time to avoid values like 1/91s (seen on Minolta DImage 7) */
		if (n > 1.0 && static_cast<gint>(n) - ((static_cast<gint>(n/10))*10) == 1) n--;

		return g_strdup_printf("%s%.0fs", n > 1.0 ? "1/" : "",
						  n > 1.0 ? floor(n) : 1.0 / n);
		}
	return nullptr;
}

gchar *exif_build_formatted_Aperture(ExifData *exif)
{
	gdouble n;

	n = exif_get_rational_as_double(exif, "Exif.Photo.FNumber"); // NOTRANSLATE: Metadata key defined by the file format.
	if (n == 0.0) n = exif_get_rational_as_double(exif, "Exif.Photo.ApertureValue"); // NOTRANSLATE: Metadata key defined by the file format.
	if (n == 0.0) return nullptr;

	return g_strdup_printf("f/%.1f", n);
}

gchar *exif_build_formatted_ExposureBias(ExifData *exif)
{
	bool sign;
	ExifRational *r = exif_get_rational(exif, "Exif.Photo.ExposureBiasValue", &sign); // NOTRANSLATE: Metadata key defined by the file format.
	if (!r) return nullptr;

	gdouble n = exif_rational_to_double(r, sign);
	return g_strdup_printf("%+.1f", n);
}

gchar *exif_build_formatted_FocalLength(ExifData *exif)
{
	gdouble n;

	n = exif_get_rational_as_double(exif, "Exif.Photo.FocalLength"); // NOTRANSLATE: Metadata key defined by the file format.
	if (n == 0.0) return nullptr;
	return g_strdup_printf("%.0f mm", n);
}

gchar *exif_build_formatted_DigitalZoomRatio(ExifData *exif)
{
	bool sign = false;
	const auto *rational = exif_get_rational(exif, "Exif.Photo.DigitalZoomRatio", &sign); // NOTRANSLATE: Metadata key defined by the file format.
	// Exif specifies a zero numerator when digital zoom was not used.
	if (!rational || rational->num == 0 || rational->den == 0) return nullptr;
	const gdouble ratio = exif_rational_to_double(rational, sign);
	if (!std::isfinite(ratio) || ratio <= 0.0) return nullptr;
	if (std::floor(ratio) == ratio) return g_strdup_printf("%.1f×", ratio);
	return g_strdup_printf("%.6g×", ratio);
}

gchar *exif_build_formatted_FocalLength35mmFilm(ExifData *exif)
{
	gdouble f;
	gdouble c;

	if (auto n = exif_get_integer(exif, "Exif.Photo.FocalLengthIn35mmFilm"); n && n != 0) // NOTRANSLATE: Metadata key defined by the file format.
		{
		return g_strdup_printf("%d mm", n.value());
		}

	f = exif_get_rational_as_double(exif, "Exif.Photo.FocalLength"); // NOTRANSLATE: Metadata key defined by the file format.
	if (f == 0.0) return nullptr;

	c = get_crop_factor(exif);
	if (c == 0.0) return nullptr;

	return g_strdup_printf("%.0f mm", f * c);
}

gchar *exif_build_formatted_ISOSpeedRating(ExifData *exif)
{
	gchar *text;

	text = exif_get_data_as_text(exif, "Exif.Photo.ISOSpeedRatings"); // NOTRANSLATE: Metadata key defined by the file format.
	/* old canon may set this instead */
	if (!text) text = exif_get_data_as_text(exif, "Exif.CanonSi.ISOSpeed"); // NOTRANSLATE: Metadata key defined by the file format.
	/* kodak may set this instead */
	if (!text) text = exif_get_data_as_text(exif, "Exif.Photo.ExposureIndex"); // NOTRANSLATE: Metadata key defined by the file format.
	return text;
}

gchar *exif_build_formatted_SubjectDistance(ExifData *exif)
{
	bool sign;
	ExifRational *r = exif_get_rational(exif, "Exif.Photo.SubjectDistance", &sign); // NOTRANSLATE: Metadata key defined by the file format.
	if (!r) return nullptr;

	if (static_cast<glong>(r->num) == static_cast<glong>(0xffffffff)) return g_strdup(_("infinity"));
	if (static_cast<glong>(r->num) == 0) return g_strdup(_("unknown"));

	gdouble n = exif_rational_to_double(r, sign);
	if (n == 0.0) return g_strdup(_("unknown"));

	return g_strdup_printf("%.3f m", n);
}

gchar *exif_build_formatted_Flash(ExifData *exif)
{
	/* grr, flash is a bitmask... */
	GString *string;
	gint v;

	auto flash = exif_get_integer(exif, "Exif.Photo.Flash"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!flash) return nullptr;

	const gint n = flash.value();

	/* Exif 2.1 only defines first 3 bits */
	if (n <= 0x07) return exif_get_data_as_text(exif, "Exif.Photo.Flash"); // NOTRANSLATE: Metadata key defined by the file format.

	/* must be Exif 2.2 */
	string = g_string_new("");

	/* flash fired (bit 0) */
	string = g_string_append(string, (n & 0x01) ? _("yes") : _("no"));

	/* flash mode (bits 3, 4) */
	v = (n >> 3) & 0x03;
	if (v) g_string_append_printf(string, ", %s", _("mode:"));
	switch (v)
		{
		case 1:
			string = g_string_append(string, _("on"));
			break;
		case 2:
			string = g_string_append(string, _("off"));
			break;
		case 3:
			string = g_string_append(string, _("auto"));
			break;
		default:
			break;
		}

	/* return light (bits 1, 2) */
	v = (n >> 1) & 0x03;
	if (v == 2) g_string_append_printf(string, ", %s", _("not detected by strobe"));
	if (v == 3) g_string_append_printf(string, ", %s", _("detected by strobe"));

	/* we ignore flash function (bit 5) */

	/* red-eye (bit 6) */
	if ((n >> 5) & 0x01) g_string_append_printf(string, ", %s", _("red-eye reduction"));

	return g_string_free(string, FALSE);
}

gchar *exif_build_file_resolution(ExifData *exif)
{
	g_autofree gchar *path = exif_get_image_path(exif);
	if (!path) return nullptr;
	g_autofree gchar *pathl = path_from_utf8(path);
	g_autoptr(FILE) file = fopen(pathl, "rb");
	if (!file) return nullptr;
	guchar header[20];
	if (fread(header, 1, sizeof(header), file) != sizeof(header)) return nullptr;

	/* JFIF APP0 immediately follows SOI; density unit zero is only an aspect ratio. */
	if (memcmp(header, "\xff\xd8\xff\xe0", 4) == 0 &&
	    memcmp(header + 6, "JFIF\0", 5) == 0 &&
	    ((header[4] << 8) | header[5]) >= 16)
		{
		const guint x = (header[14] << 8) | header[15];
		const guint y = (header[16] << 8) | header[17];
		if (!x || !y || (header[13] != 1 && header[13] != 2)) return nullptr;
		return g_strdup_printf("%u x %u (%s/%s)", x, y, _("dot"), header[13] == 1 ? _("inch") : _("cm"));
		}

	if (memcmp(header, "\x89PNG\r\n\x1a\n", 8) != 0 || fseek(file, 8, SEEK_SET) != 0) return nullptr;
	const auto read_uint32 = [](const guchar *bytes)
		{
		return (static_cast<guint32>(bytes[0]) << 24) | (static_cast<guint32>(bytes[1]) << 16) |
		       (static_cast<guint32>(bytes[2]) << 8) | bytes[3];
		};
	/* pHYs precedes IDAT. Skip payloads rather than reading or decoding image pixels. */
	while (fread(header, 1, 8, file) == 8)
		{
		const guint32 length = read_uint32(header);
		if (length > G_MAXINT32 || memcmp(header + 4, "IDAT", 4) == 0 || memcmp(header + 4, "IEND", 4) == 0) return nullptr;
		if (memcmp(header + 4, "pHYs", 4) == 0)
			{
			if (length != 9 || fread(header, 1, 13, file) != 13 || header[8] != 1) return nullptr;
			const guint32 x = read_uint32(header);
			const guint32 y = read_uint32(header + 4);
			if (!x || !y) return nullptr;
			/* PNG stores pixels per meter; express it as pixels per inch. */
			return g_strdup_printf("%0.f x %0.f (%s/%s)", x * 0.0254, y * 0.0254, _("dot"), _("inch"));
			}
		if (fseek(file, static_cast<long>(length) + 4, SEEK_CUR) != 0) return nullptr;
		}
	return nullptr;
}

gchar *exif_build_formatted_Resolution(ExifData *exif)
{
	ExifRational *rx = exif_get_rational(exif, "Exif.Image.XResolution"); // NOTRANSLATE: Metadata key defined by the file format.
	/* The Exiv2 backend returns a shared temporary rational. Copy before the next lookup. */
	const gdouble x = rx && rx->den ? static_cast<gdouble>(rx->num) / rx->den : 0.0;
	ExifRational *ry = exif_get_rational(exif, "Exif.Image.YResolution"); // NOTRANSLATE: Metadata key defined by the file format.
	const gdouble y = ry && ry->den ? static_cast<gdouble>(ry->num) / ry->den : 0.0;
	if (x <= 0.0 || y <= 0.0) return exif_build_file_resolution(exif);

	g_autofree gchar *units = exif_get_data_as_text(exif, "Exif.Image.ResolutionUnit"); // NOTRANSLATE: Metadata key defined by the file format.
	return g_strdup_printf("%0.f x %0.f (%s/%s)",
	                       x, y,
	                       _("dot"),
	                       units ? units : _("unknown"));
}

gchar *exif_build_formatted_ColorProfile(ExifData *exif)
{
	const gchar *name = "";
	const gchar *source = "";
	guint profile_len;

	g_autofree guchar *profile_data = exif_get_color_profile(exif, &profile_len);
	if (!profile_data)
		{
		auto cs = exif_get_integer(exif, "Exif.Photo.ColorSpace"); // NOTRANSLATE: Metadata key defined by the file format.

		g_autofree gchar *interop_index = exif_get_data_as_text(exif, "Exif.Iop.InteroperabilityIndex"); // NOTRANSLATE: Metadata key defined by the file format.

		/* ColorSpace == 1 specifies sRGB per EXIF 2.2 */
		if (cs == 1)
			{
			name = _("sRGB");
			source = "ColorSpace"; // NOTRANSLATE: Color-profile identifier.
			}
		else if (cs == 2 || (interop_index && !strcmp(interop_index, "R03")))
			{
			name = _("AdobeRGB");
			source = (cs == 2) ? "ColorSpace" : "Iop"; // NOTRANSLATE: Color-profile identifier.
			}
		}
	else
		{
		const gchar *profile_name = get_profile_name(profile_data, profile_len);
		if (profile_name) name = profile_name;

		source = _("embedded");
		}

	if (name[0] == 0 && source[0] == 0) return nullptr;
	return g_strdup_printf("%s (%s)", name, source);
}

gchar *exif_build_formatted_GPSPosition(ExifData *exif)
{
	GString *string = g_string_new("");

	const auto build = [exif, string](const gchar *item_key, const gchar *ref_key)
	{
		ExifItem *item = exif_get_item(exif, item_key);
		if (!item) return;

		g_autofree gchar *ref = exif_get_data_as_text(exif, ref_key);
		if (!ref) return;

		gdouble p = 0;
		for (guint i = 0, elements = exif_item_get_elements(item); i < elements; i++)
			{
			ExifRational *value = exif_item_get_rational(item, i);
			if (value && value->num && value->den)
				p += static_cast<gdouble>(value->num) / static_cast<gdouble>(value->den) / pow(60.0, static_cast<gdouble>(i));
			}

		const gulong p1 = static_cast<gint>(p);
		const gulong p2 = static_cast<gint>((p - p1)*60);
		const gdouble p3 = ((p - p1)*60 - p2)*60;

		if (string->len > 0)
			g_string_append(string, ", ");

		g_string_append_printf(string, "%0lu° %0lu' %0.2f\" %.1s", p1, p2, p3, ref);
	};

	build("Exif.GPSInfo.GPSLatitude", "Exif.GPSInfo.GPSLatitudeRef"); // NOTRANSLATE: Metadata key defined by the file format.
	build("Exif.GPSInfo.GPSLongitude", "Exif.GPSInfo.GPSLongitudeRef"); // NOTRANSLATE: Metadata key defined by the file format.

	return g_string_free(string, FALSE);
}

gchar *exif_build_formatted_GPSAltitude(ExifData *exif)
{
	std::optional<gint> reference;
	for (auto *item = exif_get_first_item(exif); item; item = exif_get_next_item(exif))
		{
		g_autofree gchar *key = exif_item_get_tag_name(item);
		if (g_strcmp0(key, "Exif.GPSInfo.GPSAltitudeRef") != 0 || // NOTRANSLATE: Metadata key defined by the file format.
		    !exif_item_is_unsigned_byte(item) || exif_item_get_elements(item) != 1) continue;
		const auto value = exif_item_get_integer(item);
		if (!value || (*value != 0 && *value != 1)) continue;
		if (reference && *reference != *value) return nullptr;
		reference = value;
		}
	if (!reference) return nullptr;

	ExifRational *r = exif_get_rational(exif, "Exif.GPSInfo.GPSAltitude"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!r) return nullptr;

	gdouble alt = exif_rational_to_double(r, false);

	return g_strdup_printf("%0.f m %s",
	                       alt,
	                       (*reference == 0) ? _("Above Sea Level") : _("Below Sea Level"));
}

/**
 * @brief Extracts timezone data from a ZoneDetect search structure
 * @param[in] results ZoneDetect search structure
 * @param[out] timezone in the form "Europe/London"
 * @param[out] countryname in the form "United Kingdom"
 * @param[out] countryalpha2 in the form "GB"
 * 
 * Refer to https://github.com/BertoldVdb/ZoneDetect
 * for structure details
 */
void zd_tz(const ZoneDetectResult *results, gchar **timezone, gchar **countryname, gchar **countryalpha2)
{
	g_autofree gchar *timezone_pre = nullptr;
	g_autofree gchar *timezone_id = nullptr;

	for (unsigned int index = 0; results[index].lookupResult != ZD_LOOKUP_END; index++)
		{
		if (!results[index].data) continue;

		for (unsigned int i = 0; i < results[index].numFields; i++)
			{
			if (timezone)
				{
				if (g_strstr_len(results[index].fieldNames[i], -1, "TimezoneIdPrefix")) // NOTRANSLATE: Timezone database field identifier.
					{
					timezone_pre = g_strdup(results[index].data[i]);
					}
				if (g_strstr_len(results[index].fieldNames[i], -1, "TimezoneId")) // NOTRANSLATE: Timezone database field identifier.
					{
					timezone_id = g_strdup(results[index].data[i]);
					}
				}
			if (countryname && g_strstr_len(results[index].fieldNames[i], -1, "CountryName")) // NOTRANSLATE: Timezone database field identifier.
				{
				*countryname = g_strdup(results[index].data[i]);
				}
			if (countryalpha2 && g_strstr_len(results[index].fieldNames[i], -1, "CountryAlpha2")) // NOTRANSLATE: Timezone database field identifier.
				{
				*countryalpha2 = g_strdup(results[index].data[i]);
				}
			}
		}

	if (timezone) *timezone = g_strconcat(timezone_pre, timezone_id, NULL);
}

void ZoneDetect_onError(int errZD, int errNative)
{
	log_printf("Error: ZoneDetect %s (0x%08X)\n", ZDGetErrorString(errZD), (unsigned)errNative); // NOTRANSLATE: Diagnostic message.
}

/**
 * @brief Gets timezone data from an exif structure
 * @param[in] exif
 * @returns true if timezone data found
 * @param[out] timezone in the form "Europe/London"
 * @param[out] countryname in the form "United Kingdom"
 * @param[out] countryalpha2 in the form "GB"
 */
bool exif_build_tz_data(ExifData *exif, gchar **timezone, gchar **countryname, gchar **countryalpha2)
{
	const auto get_latlon = [exif](const gchar *item_key, const gchar *ref_key, const gchar *ref_inverse) -> std::optional<gfloat>
	{
		g_autofree gchar *text = exif_get_data_as_text(exif, item_key);
		if (!text) return {};

		g_autofree gchar *text_ref = exif_get_data_as_text(exif, ref_key);
		if (!text_ref) return {};

		const gchar *deg_val = strtok(text, "deg'");
		const gchar *min_val = strtok(nullptr, "deg'");
		if (!deg_val || !min_val) return {};

		const gfloat value = atof(deg_val) + (atof(min_val) / 60);

		return (g_strcmp0(text_ref, ref_inverse) != 0) ? value : -value;
	};

	auto latitude = get_latlon("Exif.GPSInfo.GPSLatitude", "Exif.GPSInfo.GPSLatitudeRef", "South"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!latitude) return false;

	auto longitude = get_latlon("Exif.GPSInfo.GPSLongitude", "Exif.GPSInfo.GPSLongitudeRef", "West"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!longitude) return false;

	g_autofree gchar *timezone_path = g_build_filename(get_rc_dir(), TIMEZONE_DATABASE_FILE, NULL);
	if (!g_file_test(timezone_path, G_FILE_TEST_EXISTS)) return false;

	ZDSetErrorHandler(ZoneDetect_onError);

	g_autoptr(ZoneDetect) cd = ZDOpenDatabase(timezone_path);
	if (!cd)
		{
		log_printf("Error: Init of timezone database %s failed\n", timezone_path); // NOTRANSLATE: Diagnostic message.
		return false;
		}

	ZoneDetectResult *results = ZDLookup(cd, latitude.value(), longitude.value(), nullptr);
	if (!results) return false;

	zd_tz(results, timezone, countryname, countryalpha2);
	return true;
}

/**
 * @brief Gets date/time from an exif structure
 * @param[in] exif
 * @returns exif date/time in the form 2018:11:30:17:05:04 if GPS date and time found
 */
gchar *exif_build_date_time(ExifData *exif)
{
	g_autofree gchar *text_date = exif_get_data_as_text(exif, "Exif.GPSInfo.GPSDateStamp"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!text_date) return nullptr;

	g_autofree gchar *text_time = exif_get_data_as_text(exif, "Exif.GPSInfo.GPSTimeStamp"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!text_time) return nullptr;

	return g_strconcat(text_date, ":", text_time, NULL);
}

/**
 * @brief Creates local time from GPS lat/long
 * @param[in] exif
 * @returns Localised time and date
 *
 * GPS lat/long is translated to timezone using ZoneDetect.
 * GPS UTC is converted to Unix time stamp (seconds since 1970).
 * The TZ environment variable is set to the relevant timezone
 * and the Unix timestamp converted to local time using locale.
 * If the conversion fails, unformatted UTC is returned.
 */
gchar *exif_build_formatted_localtime(ExifData *exif)
{
	g_autofree gchar *timezone = nullptr;
	if (!exif_build_tz_data(exif, &timezone, nullptr, nullptr)) return nullptr;

	gchar *exif_date_time = exif_build_date_time(exif);

	if (exif_date_time)
		{
		g_autofree gchar *time_zone_org = g_strdup(g_getenv("TZ"));
		g_setenv("TZ", "UTC", TRUE);
		tzset();

		std::tm tm_utc{};
		if (strptime(exif_date_time, "%Y:%m:%d:%H:%M:%S", &tm_utc))
			{
			const time_t stamp = mktime(&tm_utc); // Convert the struct to a Unix timestamp
			g_setenv("TZ", timezone, TRUE);       // Switch to destination time zone
			tzset();

			std::tm *tm_local = localtime(&stamp);

			g_free(exif_date_time);
			exif_date_time = date_time_format(*tm_local);
			}

		if (time_zone_org)
			{
			g_setenv("TZ", time_zone_org, TRUE);
			}
		else
			{
			g_unsetenv("TZ");
			}
		tzset();
		}

	return exif_date_time;
}

/**
 * @brief Gets timezone from GPS lat/long
 * @param[in] exif
 * @returns Timezone string in the form Europe/London
 *
 *
 */
gchar *exif_build_formatted_timezone(ExifData *exif)
{
	gchar *timezone = nullptr;

	exif_build_tz_data(exif, &timezone, nullptr, nullptr);

	return timezone;
}

/**
 * @brief Gets countryname from GPS lat/long
 * @param[in] exif
 * @returns Countryname string
 *
 *
 */
gchar *exif_build_formatted_countryname(ExifData *exif)
{
	gchar *countryname = nullptr;

	exif_build_tz_data(exif, nullptr, &countryname, nullptr);

	return countryname;
}

/**
 * @brief Gets two-letter country code from GPS lat/long
 * @param[in] exif
 * @returns Countryalpha2 string
 *
 *
 */
gchar *exif_build_formatted_countrycode(ExifData *exif)
{
	gchar *countryalpha2 = nullptr;

	exif_build_tz_data(exif, nullptr, nullptr, &countryalpha2);

	return countryalpha2;
}

gchar *exif_build_formatted_star_rating(ExifData *exif)
{
	auto n = exif_get_integer(exif, "Xmp.xmp.Rating"); // NOTRANSLATE: Metadata key defined by the file format.

	return convert_rating_to_stars(n.value_or(0));
}

/* List of custom formatted pseudo-exif tags */
#define EXIF_FORMATTED() "formatted."
#define EXIF_FORMATTED_LEN (sizeof(EXIF_FORMATTED()) - 1)
#define EXIF_FORMATTED_TAG(name, label) { EXIF_FORMATTED()#name, label, exif_build_formatted##_##name }

/**< the list of specially formatted keys, for human readable output */
const ExifFormattedText ExifFormattedList[] = {
	EXIF_FORMATTED_TAG(Camera,		N_("Camera")),
	EXIF_FORMATTED_TAG(DateTime,		N_("Date")),
	EXIF_FORMATTED_TAG(DateTimeDigitized,	N_("DateDigitized")),
	{"formatted.MediaDate",		N_("Media date"),	nullptr},
	EXIF_FORMATTED_TAG(ShutterSpeed,	N_("Shutter speed")),
	EXIF_FORMATTED_TAG(Aperture,		N_("Aperture")),
	EXIF_FORMATTED_TAG(ExposureBias,	N_("Exposure bias")),
	EXIF_FORMATTED_TAG(ISOSpeedRating,	N_("ISO sensitivity")),
	EXIF_FORMATTED_TAG(FocalLength,		N_("Focal length")),
	EXIF_FORMATTED_TAG(FocalLength35mmFilm,	N_("Focal length 35mm")),
	EXIF_FORMATTED_TAG(DigitalZoomRatio,	N_("Digital zoom")),
	EXIF_FORMATTED_TAG(SubjectDistance,	N_("Subject distance")),
	EXIF_FORMATTED_TAG(Flash,		N_("Flash")),
	EXIF_FORMATTED_TAG(Resolution,		N_("Resolution")),
	EXIF_FORMATTED_TAG(ColorProfile,	N_("Color profile")),
	EXIF_FORMATTED_TAG(GPSPosition,		N_("GPS position")),
	EXIF_FORMATTED_TAG(GPSAltitude,		N_("GPS altitude")),
	EXIF_FORMATTED_TAG(localtime,		N_("Local time")),
	EXIF_FORMATTED_TAG(timezone,		N_("Time zone")),
	EXIF_FORMATTED_TAG(countryname,		N_("Country name")),
	EXIF_FORMATTED_TAG(countrycode,		N_("Country code")),
	EXIF_FORMATTED_TAG(star_rating,		N_("Star rating")),
	{"file.size",				N_("File size"), 	nullptr},
	{"file.date",				N_("File date"), 	nullptr},
	{"file.mode",				N_("File mode"), 	nullptr},
	{"file.ctime",				N_("File ctime"), 	nullptr},
	{"file.owner",				N_("File owner"), 	nullptr},
	{"file.group",				N_("File group"), 	nullptr},
	{"file.link",				N_("File link"), 	nullptr},
	{"file.class",				N_("File class"), 	nullptr},
	{"file.page_no",			N_("Page no."), 	nullptr},
	{"lua.lensID",				N_("Lens"), 		nullptr},
};

void exif_release_cb(FileData *fd)
{
	g_clear_pointer(&fd->exif, exif_free);
}

} // namespace

GHashTable *exif_get_formatted(ExifData *exif)
{
	GHashTable *formatted = g_hash_table_new_full(g_str_hash, g_str_equal, nullptr, g_free);

	for (const auto &eft : ExifFormattedList)
		{
		auto text = exif_get_formatted_by_key(exif, eft.key);
		if (text && text.value())
			{
			g_hash_table_insert(formatted, const_cast<gchar *>(eft.key), text.value());
			}
		}

	return formatted;
}

std::optional<gchar *> exif_get_formatted_by_key(ExifData *exif, const gchar *key)
{
	if (strncmp(key, EXIF_FORMATTED(), EXIF_FORMATTED_LEN) != 0) return {};

	key += EXIF_FORMATTED_LEN;

	for (const auto &eft : ExifFormattedList)
		if (eft.build_func && strcmp(key, eft.key + EXIF_FORMATTED_LEN) == 0)
			return eft.build_func(exif);

	return {};
}

gchar *exif_get_description_by_key(const gchar *key)
{
	if (!key) return nullptr;

	if (strncmp(key, EXIF_FORMATTED(), EXIF_FORMATTED_LEN) == 0 || strncmp(key, "file.", 5) == 0 || strncmp(key, "lua.", 4) == 0)
		{
		for (const auto &eft : ExifFormattedList)
			if (strcmp(key, eft.key) == 0)
				return g_strdup(_(eft.description));
		}

	return exif_get_tag_description_by_key(key);
}

gchar *exif_get_data_as_text(ExifData *exif, const gchar *key)
{
	if (!key) return nullptr;

	if (auto text = exif_get_formatted_by_key(exif, key); text.has_value()) return text.value();

	ExifItem *item = exif_get_item(exif, key);
	if (item) return exif_item_get_data_as_text(item, exif);

	return nullptr;
}


/** @return The XMP file with the metadata of @a fd, or nullptr if the image has its own */
static gchar *exif_find_sidecar(FileData *fd)
{
#if HAVE_EXIV2
	/* CacheType::XMP_METADATA file should exist only if the metadata are
	 * not writable directly, thus it should contain the most up-to-date version */
	gchar *sidecar_path = cache_find_location(CacheType::XMP_METADATA, fd->path);

	return sidecar_path ? sidecar_path : file_data_get_sidecar_path(fd, TRUE);
#else
	/* we are not able to handle XMP sidecars without exiv2 */
	(void)fd;
	return nullptr;
#endif
}

gchar *exif_read_xmp_text_fd(FileData *fd, const gchar *key)
{
	if (!fd) return nullptr;

	g_autofree gchar *sidecar_path = exif_find_sidecar(fd);
	return exif_read_xmp_text(sidecar_path ? sidecar_path : fd->path, key);
}

ExifData *exif_read_fd(FileData *fd)
{
	if (!fd) return nullptr;

	static FileCache *exif_cache = file_cache_new(exif_release_cb, 4);

	if (file_cache_get(exif_cache, fd)) return fd->exif;
	g_assert(fd->exif == nullptr);

	g_autofree gchar *sidecar_path = exif_find_sidecar(fd);
	fd->exif = exif_read(fd->path, sidecar_path, fd->modified_xmp);

	file_cache_put(exif_cache, fd, 1);
	return fd->exif;
}


void exif_free_fd(FileData *fd, ExifData *exif)
{
	if (!fd) return;
	g_assert(fd->exif == exif);
}

ColorManMemData exif_get_color_profile(FileData *fd, ColorManProfileType &color_profile_from_image)
{
	color_profile_from_image = COLOR_PROFILE_NONE;
	if (!fd) return {};

#if HAVE_JPEGXL
	if (g_strcmp0(fd->format_name, "jxl") == 0)
		{
		ColorManMemData profile{};
		profile.ptr.reset(jpegxl_color_profile(fd->path, profile.len));
		if (profile.ptr) color_profile_from_image = COLOR_PROFILE_MEM;
		return profile;
		}
#endif

	ExifData *exif = exif_read_fd(fd);
	if (!exif) return {};

	ColorManMemData profile{};

	if (g_strcmp0(fd->format_name, "heif") == 0)
		{
		profile.ptr.reset(heif_color_profile(fd->path, profile.len));
		}

	if (!profile.ptr)
		{
		profile.ptr.reset(exif_get_color_profile(exif, &profile.len));
		}

	if (profile.ptr)
		{
		DEBUG_LOG(DebugCategory::RENDER, 2, "Found embedded color profile"); // NOTRANSLATE: Diagnostic message.
		color_profile_from_image = COLOR_PROFILE_MEM;
		}
	else
		{
		g_autofree gchar *interop_index = exif_get_data_as_text(exif, "Exif.Iop.InteroperabilityIndex"); // NOTRANSLATE: Metadata key defined by the file format.

		if (interop_index)
			{
			/* Exif 2.21 specification */
			if (!strcmp(interop_index, "R98"))
				{
				color_profile_from_image = COLOR_PROFILE_SRGB;
				DEBUG_LOG(DebugCategory::RENDER, 2, "Found EXIF 2.21 ColorSpace of sRGB"); // NOTRANSLATE: Diagnostic message.
				}
			else if (!strcmp(interop_index, "R03"))
				{
				color_profile_from_image = COLOR_PROFILE_ADOBERGB;
				DEBUG_LOG(DebugCategory::RENDER, 2, "Found EXIF 2.21 ColorSpace of AdobeRGB"); // NOTRANSLATE: Diagnostic message.
				}
			}
		else
			{
			auto cs = exif_get_integer(exif, "Exif.Photo.ColorSpace"); // NOTRANSLATE: Metadata key defined by the file format.

			/* ColorSpace == 1 specifies sRGB per EXIF 2.2 */
			if (cs == 1)
				{
				color_profile_from_image = COLOR_PROFILE_SRGB;
				DEBUG_LOG(DebugCategory::RENDER, 2, "Found EXIF 2.2 ColorSpace of sRGB"); // NOTRANSLATE: Diagnostic message.
				}
			else if (cs == 2)
				{
				/* non-standard way of specifying AdobeRGB (used by some software) */
				color_profile_from_image = COLOR_PROFILE_ADOBERGB;
				DEBUG_LOG(DebugCategory::RENDER, 2, "Found EXIF 2.2 ColorSpace of AdobeRGB"); // NOTRANSLATE: Diagnostic message.
				}
			}
		}

	exif_free_fd(fd, exif);

	return profile;
}

/* embedded icc in jpeg */

bool exif_jpeg_parse_color(ExifData *exif, const guchar *data, guint size)
{
	std::vector<JpegSegment> chunks;
	chunks.reserve(255);

	/* For jpeg/jfif, ICC color profile data can be in more than one segment.
	   the data is in APP2 data segments that start with "ICC_PROFILE\x00\xNN\xTT"
	   NN = segment number for data
	   TT = total number of ICC segments (TT in each ICC segment should match)
	 */
	constexpr std::string_view magic{ "ICC_PROFILE\x00", 12 };
	constexpr guint magic_len = magic.size();
	JpegSegment seg;
	guint offset = 0;
	while (jpeg_segment_find(data + offset, size - offset,
	                         JPEG_MARKER_APP2, magic, seg))
		{
		// The segment finder returns offsets relative to its input buffer.
		seg.offset += offset;
		offset = seg.offset + seg.length;
		if (seg.length < magic_len + 2) return false;

		const guchar chunk_num = data[seg.offset + magic_len];
		const guchar chunk_tot = data[seg.offset + magic_len + 1];

		if (chunk_num == 0 || chunk_tot == 0) return false;

		if (chunks.empty())
			{
			chunks.resize(chunk_tot);
			}

		if (chunk_tot != chunks.size() ||
		    chunk_num > chunks.size() ||
		    chunks[chunk_num - 1].offset != 0) return false;

		chunks[chunk_num - 1] = { seg.offset + (magic_len + 2), seg.length - (magic_len + 2) };
		}

	if (chunks.empty()) return false;

	const guint cp_length = std::accumulate(chunks.cbegin(), chunks.cend(), 0,
	                                        [](guint len, const JpegSegment &chunk){ return len + chunk.length; });
	g_autofree auto *cp_data = static_cast<guchar *>(g_malloc(cp_length));

	guint cp_offset = 0;
	for (const JpegSegment &chunk : chunks)
		{
		if (chunk.offset == 0)
			{
			/* error, we never saw this chunk */
			return false;
			}

		memcpy(cp_data + cp_offset, data + chunk.offset, chunk.length);
		cp_offset += chunk.length;
		}

	DEBUG_LOG(DebugCategory::RENDER, 2, "Found embedded icc profile in jpeg"); // NOTRANSLATE: Diagnostic message.
	exif_add_jpeg_color_profile(exif, g_steal_pointer(&cp_data), cp_length);

	return true;
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
