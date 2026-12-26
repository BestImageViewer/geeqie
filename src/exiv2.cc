/*
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Author: Vladimir Nadvornik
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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <numeric>
#include <string>
#include <tuple>
#include <vector>

#include <config.h>

#include <exiv2/exiv2.hpp>
#include <glib.h>
#ifdef ENABLE_NLS
#  include <libintl.h>
#endif

#include "debug.h"
#include "filedata.h"
#include "filefilter.h"
#include "jpeg-parser.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "ui-fileops.h"
#include "video-metadata.h"

struct ExifItem;

#if EXIV2_TEST_VERSION(0,27,0)
#define HAVE_EXIV2_ERROR_CODE
#endif

#if EXIV2_TEST_VERSION(0,27,0)
#define EXV_PACKAGE "exiv2"
#endif

#if EXIV2_TEST_VERSION(0,28,0)
#define AnyError Error
#define AutoPtr UniquePtr
#endif

struct AltKey
{
	const gchar *xmp_key;
	const gchar *exif_key;
	const gchar *iptc_key;
};

/* this is a list of keys that should be converted, even with the older Exiv2 which does not support it directly */
static constexpr AltKey alt_keys[] = {
	{"Xmp.tiff.Orientation",		"Exif.Image.Orientation", 	nullptr}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.dc.title",			nullptr,				"Iptc.Application2.ObjectName"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.Urgency",		nullptr,				"Iptc.Application2.Urgency"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.Category",		nullptr,				"Iptc.Application2.Category"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.SupplementalCategory",	nullptr,				"Iptc.Application2.SuppCategory"	}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.dc.subject",			nullptr,				"Iptc.Application2.Keywords"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.iptc.Location",			nullptr,				"Iptc.Application2.LocationName"	}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.Instruction",		nullptr,				"Iptc.Application2.SpecialInstructions"	}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.DateCreated",		nullptr,				"Iptc.Application2.DateCreated"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.dc.creator",			nullptr,				"Iptc.Application2.Byline"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.AuthorsPosition",	nullptr,				"Iptc.Application2.BylineTitle"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.City",			nullptr,				"Iptc.Application2.City"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.State",			nullptr,				"Iptc.Application2.ProvinceState"	}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.iptc.CountryCode",		nullptr,				"Iptc.Application2.CountryCode"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.Country",		nullptr,				"Iptc.Application2.CountryName"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.TransmissionReference",	nullptr,				"Iptc.Application2.TransmissionReference"}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.Headline",		nullptr,				"Iptc.Application2.Headline"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.Credit",		nullptr,				"Iptc.Application2.Credit"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.Source",		nullptr,				"Iptc.Application2.Source"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.dc.rights",			nullptr,				"Iptc.Application2.Copyright"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.dc.description",			nullptr,				"Iptc.Application2.Caption"		}, // NOTRANSLATE: Metadata key defined by the file format.
	{"Xmp.photoshop.CaptionWriter",		nullptr,				"Iptc.Application2.Writer"		}, // NOTRANSLATE: Metadata key defined by the file format.
	};

#ifdef DEBUG
static void debug_exception_impl(const char* file, int line, const char* func, Exiv2::AnyError& e)
{
	g_autofree gchar *str = g_locale_from_utf8(e.what(), -1, nullptr, nullptr, nullptr);
	DEBUG_LOG(DebugCategory::METADATA, 3, "%s:%d:%s:Exiv2: %s", file, line, func, str); // NOTRANSLATE: Diagnostic message.
}

#  define debug_exception(e) debug_exception_impl(__FILE__, __LINE__, __func__, e)
#else
#  define debug_exception(e)
#endif

static void exiv2_log_handler(int level, const char *message)
{
	const gchar *prefix = "info";

	if (level >= Exiv2::LogMsg::error)
		{
		prefix = "error";
		}
	else if (level >= Exiv2::LogMsg::warn)
		{
		prefix = "warning";
		}
	else if (level <= Exiv2::LogMsg::debug)
		{
		prefix = "debug";
		}

	g_autofree gchar *str = g_strdup(message ? message : "");
	g_strchomp(str);
	log_printf("%s: exiv2: %s", prefix, str);
}

struct ExifData
{
	Exiv2::ExifData::const_iterator exifIter; /* for exif_get_next_item */
	Exiv2::IptcData::const_iterator iptcIter; /* for exif_get_next_item */
	Exiv2::XmpData::const_iterator xmpIter; /* for exif_get_next_item */

	virtual ~ExifData() = default;

	virtual void writeMetadata(gchar * = nullptr)
	{
		g_critical("Unsupported method of writing metadata"); // NOTRANSLATE: Diagnostic message.
	}

	virtual ExifData *original()
	{
		return nullptr;
	}

	[[nodiscard]] virtual Exiv2::Image *image() const = 0;

	virtual Exiv2::ExifData &exifData() = 0;

	virtual Exiv2::IptcData &iptcData() = 0;

	virtual Exiv2::XmpData &xmpData() = 0;

	virtual void add_jpeg_color_profile(unsigned char *cp_data, guint cp_length) = 0;

	virtual guchar *get_jpeg_color_profile(guint *data_len) = 0;

	[[nodiscard]] virtual std::string image_comment() const = 0;

	virtual void set_image_comment(const std::string& comment) = 0;
};

static void video_gps_set_coordinate(Exiv2::ExifData &data, const char *key, const char *ref_key,
                                     double coordinate, const char *positive, const char *negative)
{
	if (data.findKey(Exiv2::ExifKey(key)) != data.end()) return;

	// Store ordinary EXIF DMS rationals so the existing EXIF/XMP conversion applies.
	const auto microseconds = static_cast<uint64_t>(std::llround(std::abs(coordinate) * 3600.0 * 1000000.0));
	g_autofree gchar *value = g_strdup_printf("%u/1 %u/1 %u/1000000",
	                                        static_cast<unsigned int>(microseconds / 3600000000ULL),
	                                        static_cast<unsigned int>(microseconds / 60000000ULL % 60),
	                                        static_cast<unsigned int>(microseconds % 60000000ULL));
	data[key] = value;
	data[ref_key] = std::signbit(coordinate) ? negative : positive;
}

// This allows read-only access to the original metadata
struct ExifDataOriginal : public ExifData
{
protected:
	Exiv2::Image::AutoPtr image_;

	/* the icc profile in jpeg is not technically exif - store it here */
	unsigned char *cp_data_;
	guint cp_length_;
	gboolean valid_;

	Exiv2::ExifData emptyExifData_;
	Exiv2::IptcData emptyIptcData_;
	Exiv2::XmpData emptyXmpData_;

public:
	ExifDataOriginal(const gchar *path)
	{
		cp_data_ = nullptr;
		cp_length_ = 0;
		valid_ = TRUE;

		try
			{
			g_autofree gchar *pathl = path_from_utf8(path);

			image_ = Exiv2::ImageFactory::open(pathl);
			image_->readMetadata();

			if (image_->mimeType() == "application/rdf+xml")
				{
				//Exiv2 sidecar converts xmp to exif and iptc, we don't want it.
				image_->clearExifData();
				image_->clearIptcData();
				}

			if (image_->mimeType() == "image/jpeg")
				{
				// Profile parsing must also survive truncation by an external editor.
				gsize length;
				g_autofree auto *data = read_file_snapshot(pathl, length);
				if (data) exif_jpeg_parse_color(this, data, length);
				}
			}
		catch (Exiv2::AnyError& e)
			{
			valid_ = FALSE;
			}

		if (filter_file_class(path, FORMAT_CLASS_VIDEO))
			{
			if (auto gps = video_metadata_read_gps(path))
				{
				auto &data = exifData();
				video_gps_set_coordinate(data, "Exif.GPSInfo.GPSLatitude", "Exif.GPSInfo.GPSLatitudeRef", // NOTRANSLATE: Metadata key defined by the file format.
				                         gps->latitude, "N", "S");
				video_gps_set_coordinate(data, "Exif.GPSInfo.GPSLongitude", "Exif.GPSInfo.GPSLongitudeRef", // NOTRANSLATE: Metadata key defined by the file format.
				                         gps->longitude, "E", "W");
				}
			}
	}

	~ExifDataOriginal() override
	{
		g_free(cp_data_);
	}

	[[nodiscard]] Exiv2::Image *image() const override
	{
		if (!valid_) return nullptr;
		return image_.get();
	}

	Exiv2::ExifData &exifData () override
	{
		if (!valid_) return emptyExifData_;
		return image_->exifData();
	}

	Exiv2::IptcData &iptcData () override
	{
		if (!valid_) return emptyIptcData_;
		return image_->iptcData();
	}

	Exiv2::XmpData &xmpData () override
	{
		if (!valid_) return emptyXmpData_;
		return image_->xmpData();
	}

	void add_jpeg_color_profile(unsigned char *cp_data, guint cp_length) override
	{
		g_free(cp_data_);
		cp_data_ = cp_data;
		cp_length_ = cp_length;
	}

	guchar *get_jpeg_color_profile(guint *data_len) override
	{
		if (cp_data_)
		{
			if (data_len) *data_len = cp_length_;
#if GLIB_CHECK_VERSION(2,68,0)
			return static_cast<unsigned char *>(g_memdup2(cp_data_, cp_length_));
#else
			return static_cast<unsigned char *>(g_memdup(cp_data_, cp_length_));
#endif
		}
		return nullptr;
	}

	[[nodiscard]] std::string image_comment() const override
	{
		return image_.get() ? image_->comment() : "";
	}

	void set_image_comment(const std::string& comment) override
	{
		if (image_.get())
			image_->setComment(comment);
	}
};

static void ExifDataProcessed_update_xmp(gpointer key, gpointer value, gpointer data)
{
	exif_update_metadata(static_cast<ExifData *>(data), static_cast<gchar *>(key), static_cast<GList *>(value));
}

/* Apply semantic edits to the original metadata, preserving unrelated fields
 * that EXIF/XMP synchronization may have normalized in the working copy. */
template<typename Metadata>
static void metadata_apply_changes(Metadata &destination, const Metadata &before, const Metadata &after,
                                   Metadata *previous_changes = nullptr, Metadata *current_changes = nullptr)
{
	using Values = std::vector<std::tuple<int, long, std::string>>;
	std::map<std::string, Values> previous;
	std::map<std::string, Values> current;
	for (const auto &item : before)
		previous[item.key()].emplace_back(item.typeId(), item.count(), item.toString());
	for (const auto &item : after)
		current[item.key()].emplace_back(item.typeId(), item.count(), item.toString());
	for (const auto &entry : current) previous.try_emplace(entry.first);
	for (const auto &entry : previous)
		{
		const auto found = current.find(entry.first);
		if (found != current.end() && entry.second == found->second) continue;
		for (auto item = destination.begin(); item != destination.end();)
			{
			if (item->key() == entry.first) item = destination.erase(item);
			else ++item;
			}
		for (const auto &item : after)
			if (item.key() == entry.first)
				{
				destination.add(item);
				if (current_changes) current_changes->add(item);
				}
		if (previous_changes)
			for (const auto &item : before)
				if (item.key() == entry.first) previous_changes->add(item);
		}
}

// This allows read-write access to the metadata
struct ExifDataProcessed : public ExifData
{
protected:
	std::unique_ptr<ExifDataOriginal> imageData_;
	std::unique_ptr<ExifDataOriginal> sidecarData_;

	Exiv2::ExifData exifData_;
	Exiv2::IptcData iptcData_;
	Exiv2::XmpData xmpData_;
	Exiv2::ExifData initialExifData_;
	Exiv2::IptcData initialIptcData_;
	Exiv2::XmpData initialXmpData_;
	Exiv2::XmpData initialSidecarXmpData_;

public:
	ExifDataProcessed(gchar *path, gchar *sidecar_path, GHashTable *modified_xmp)
	{
		imageData_ = std::make_unique<ExifDataOriginal>(path);
		sidecarData_ = nullptr;
		if (sidecar_path)
			{
			sidecarData_ = std::make_unique<ExifDataOriginal>(sidecar_path);
			xmpData_ = sidecarData_->xmpData();
			}
		else
			{
			xmpData_ = imageData_->xmpData();
			}

		exifData_ = imageData_->exifData();
		iptcData_ = imageData_->iptcData();
		try
			{
			syncExifWithXmp(exifData_, xmpData_);
			}
		catch (...)
			{
			DEBUG_LOG(DebugCategory::METADATA, 1, "Exiv2: Catching bug\n"); // NOTRANSLATE: Diagnostic message.
			}
		initialExifData_ = exifData_;
		initialIptcData_ = iptcData_;
		initialXmpData_ = xmpData_;
		if (sidecarData_) initialSidecarXmpData_ = xmpData_;
		if (modified_xmp)
			{
			g_hash_table_foreach(modified_xmp, ExifDataProcessed_update_xmp, this);
			}
	}

	ExifData *original() override
	{
		return imageData_.get();
	}

	void writeMetadata(gchar *path = nullptr) override
	{
		if (!path)
			{
			Exiv2::Image *image = imageData_->image();

			if (!image)
#ifdef HAVE_EXIV2_ERROR_CODE
#  if EXIV2_TEST_VERSION(0,28,0)
				throw Exiv2::Error(Exiv2::ErrorCode::kerInputDataReadFailed);
#  else
				throw Exiv2::Error(Exiv2::kerInputDataReadFailed);
#  endif
#else
				throw Exiv2::Error(21);
#endif
			auto saved_exif = imageData_->exifData();
			auto saved_iptc = imageData_->iptcData();
			auto saved_xmp = imageData_->xmpData();
			metadata_apply_changes(saved_exif, initialExifData_, exifData_);
			metadata_apply_changes(saved_iptc, initialIptcData_, iptcData_);
			Exiv2::XmpData edited_xmp_before;
			Exiv2::XmpData edited_xmp_after;
			metadata_apply_changes(saved_xmp, initialXmpData_, xmpData_, &edited_xmp_before, &edited_xmp_after);

			/* Convert only edited XMP fields. Comparing both states also handles
			 * deleted mappings without normalizing unrelated dates or tags. */
			Exiv2::ExifData mapped_before;
			Exiv2::ExifData mapped_after;
			copyXmpToExif(edited_xmp_before, mapped_before);
			copyXmpToExif(edited_xmp_after, mapped_after);
			metadata_apply_changes(saved_exif, mapped_before, mapped_after);
			Exiv2::IptcData mapped_iptc_before;
			Exiv2::IptcData mapped_iptc_after;
			if (options->metadata.save_legacy_IPTC)
				{
				copyXmpToIptc(edited_xmp_before, mapped_iptc_before);
				copyXmpToIptc(edited_xmp_after, mapped_iptc_after);
				metadata_apply_changes(saved_iptc, mapped_iptc_before, mapped_iptc_after);
				}
			image->setExifData(saved_exif);
			image->setIptcData(saved_iptc);
			image->setXmpData(saved_xmp);
			image->writeMetadata();
			metadata_apply_changes(exifData_, mapped_before, mapped_after);
			metadata_apply_changes(iptcData_, mapped_iptc_before, mapped_iptc_after);
			initialExifData_ = exifData_;
			initialIptcData_ = iptcData_;
			initialXmpData_ = xmpData_;
			}
		else
			{
			g_autofree gchar *pathl = path_from_utf8(path);

			auto sidecar = Exiv2::ImageFactory::create(Exiv2::ImageType::xmp, pathl);

			if (sidecarData_)
				{
				auto saved_xmp = sidecarData_->xmpData();
				metadata_apply_changes(saved_xmp, initialSidecarXmpData_, xmpData_);
				sidecar->setXmpData(saved_xmp);
				}
			else
				sidecar->setXmpData(xmpData_);
			sidecar->writeMetadata();
			}
	}

	[[nodiscard]] Exiv2::Image *image() const override
	{
		return imageData_->image();
	}

	Exiv2::ExifData &exifData () override
	{
		return exifData_;
	}

	Exiv2::IptcData &iptcData () override
	{
		return iptcData_;
	}

	Exiv2::XmpData &xmpData () override
	{
		return xmpData_;
	}

	void add_jpeg_color_profile(unsigned char *cp_data, guint cp_length) override
	{
		imageData_->add_jpeg_color_profile(cp_data, cp_length);
	}

	guchar *get_jpeg_color_profile(guint *data_len) override
	{
		return imageData_->get_jpeg_color_profile(data_len);
	}

	[[nodiscard]] std::string image_comment() const override
	{
		return imageData_->image_comment();
	}

	void set_image_comment(const std::string& comment) override
	{
		imageData_->set_image_comment(comment);
	}
};






void exif_init()
{
	Exiv2::LogMsg::setHandler(exiv2_log_handler);

#ifdef EXV_ENABLE_NLS
	bind_textdomain_codeset (EXV_PACKAGE, "UTF-8");
#endif

#if !EXIV2_TEST_VERSION(0,28,3)
#ifdef EXV_ENABLE_BMFF
	Exiv2::enableBMFF(true);
#endif
#endif
}



ExifData *exif_read(gchar *path, gchar *sidecar_path, GHashTable *modified_xmp)
{
	DEBUG_LOG(DebugCategory::METADATA, 3, "exif read %s, sidecar: %s", path, sidecar_path ? sidecar_path : "-"); // NOTRANSLATE: Diagnostic message.
	try {
		return new ExifDataProcessed(path, sidecar_path, modified_xmp);
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return nullptr;
	}

}

gboolean exif_write(ExifData *exif)
{
	try {
		exif->writeMetadata();
		return TRUE;
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return FALSE;
	}
}

gboolean exif_write_sidecar(ExifData *exif, gchar *path)
{
	try {
		exif->writeMetadata(path);
		return TRUE;
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return FALSE;
	}

}

gboolean exif_copy_crop_metadata(FileData *source, const gchar *destination, gint width, gint height, GError **error)
{
	ExifData *metadata = exif_read_fd(source);
	if (!metadata) return TRUE;
	try
		{
		g_autofree gchar *path = path_from_utf8(destination);
		auto output = Exiv2::ImageFactory::open(path);
		output->readMetadata();
		Exiv2::ExifData exif;
		// Camera, exposure, and GPS information are useful; source file layout and thumbnails are not.
		const gchar *image_keys[] = {
		    "Exif.Image.Make", "Exif.Image.Model", "Exif.Image.DateTime", "Exif.Image.Artist", // NOTRANSLATE: Metadata key defined by the file format.
		    "Exif.Image.Copyright", "Exif.Image.ImageDescription", "Exif.Image.Software", // NOTRANSLATE: Metadata key defined by the file format.
		    "Exif.Image.XPTitle", "Exif.Image.XPComment", "Exif.Image.XPAuthor", "Exif.Image.XPKeywords", // NOTRANSLATE: Metadata key defined by the file format.
		    "Exif.Image.XPSubject", "Exif.Image.XResolution", "Exif.Image.YResolution", "Exif.Image.ResolutionUnit" // NOTRANSLATE: Metadata key defined by the file format.
		};
		for (const auto &item : metadata->exifData())
			{
			const auto key = item.key();
			if ((key.compare(0, 11, "Exif.Photo.") == 0 && key != "Exif.Photo.MakerNote") || // NOTRANSLATE: Metadata key defined by the file format.
			    key.compare(0, 13, "Exif.GPSInfo.") == 0 || // NOTRANSLATE: Metadata key defined by the file format.
			    std::any_of(std::begin(image_keys), std::end(image_keys), [&key](const gchar *name) { return key == name; }))
				{
				exif.add(item);
				}
			}
		exif["Exif.Image.Orientation"] = static_cast<uint16_t>(1); // NOTRANSLATE: Metadata key defined by the file format.
		exif["Exif.Image.ImageWidth"] = static_cast<uint32_t>(width); // NOTRANSLATE: Metadata key defined by the file format.
		exif["Exif.Image.ImageLength"] = static_cast<uint32_t>(height); // NOTRANSLATE: Metadata key defined by the file format.
		exif["Exif.Photo.PixelXDimension"] = static_cast<uint32_t>(width); // NOTRANSLATE: Metadata key defined by the file format.
		exif["Exif.Photo.PixelYDimension"] = static_cast<uint32_t>(height); // NOTRANSLATE: Metadata key defined by the file format.
		auto xmp = metadata->xmpData();
		for (auto item = xmp.begin(); item != xmp.end();)
			{
			const auto key = item->key();
			if (key.compare(0, 8, "Xmp.crs.") == 0 || key == "Xmp.xmp.Thumbnails") // NOTRANSLATE: Metadata key defined by the file format.
				item = xmp.erase(item);
			else
				++item;
			}
		xmp["Xmp.tiff.Orientation"] = "1"; // NOTRANSLATE: Metadata key defined by the file format.
		xmp["Xmp.tiff.ImageWidth"] = std::to_string(width); // NOTRANSLATE: Metadata key defined by the file format.
		xmp["Xmp.tiff.ImageLength"] = std::to_string(height); // NOTRANSLATE: Metadata key defined by the file format.
		xmp["Xmp.exif.PixelXDimension"] = std::to_string(width); // NOTRANSLATE: Metadata key defined by the file format.
		xmp["Xmp.exif.PixelYDimension"] = std::to_string(height); // NOTRANSLATE: Metadata key defined by the file format.
		output->setExifData(exif);
		output->setIptcData(metadata->iptcData());
		output->setXmpData(xmp);
		output->setComment(metadata->image_comment());
		output->writeMetadata();
		return TRUE;
		}
	catch (const Exiv2::AnyError &exception)
		{
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "%s", exception.what());
		return FALSE;
		}
}


void exif_free(ExifData *exif)
{
	if (!exif) return;
	g_assert(dynamic_cast<ExifDataProcessed *>(exif)); // this should not be called on ExifDataOriginal
	delete exif;
}

ExifData *exif_get_original(ExifData *exif)
{
	return exif->original();
}


gchar *exif_get_image_path(ExifData *exif)
{
	auto *image = exif ? exif->image() : nullptr;
	return image ? path_to_utf8(image->io().path().c_str()) : nullptr;
}

ExifItem *exif_get_item(ExifData *exif, const gchar *key)
{
	try {
		Exiv2::Metadatum *item = nullptr;
		try {
			Exiv2::ExifKey ekey(key);
			auto pos = exif->exifData().findKey(ekey);
			if (pos == exif->exifData().end()) return nullptr;
			item = &*pos;
		}
		catch (Exiv2::AnyError& e) {
			try {
				Exiv2::IptcKey ekey(key);
				auto pos = exif->iptcData().findKey(ekey);
				if (pos == exif->iptcData().end()) return nullptr;
				item = &*pos;
			}
			catch (Exiv2::AnyError& e) {
				Exiv2::XmpKey ekey(key);
				auto pos = exif->xmpData().findKey(ekey);
				if (pos == exif->xmpData().end()) return nullptr;
				item = &*pos;
			}
		}
		return reinterpret_cast<ExifItem *>(item);
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return nullptr;
	}
}


ExifItem *exif_get_first_item(ExifData *exif)
{
	try
		{
		exif->exifIter = exif->exifData().begin();
		exif->iptcIter = exif->iptcData().begin();
		exif->xmpIter = exif->xmpData().begin();
		}
	catch (Exiv2::AnyError& e)
		{
		debug_exception(e);
		return nullptr;
		}

	return exif_get_next_item(exif);
}

ExifItem *exif_get_next_item(ExifData *exif)
{
	try {
		if (exif->exifIter != exif->exifData().end())
			{
			const Exiv2::Metadatum *item = &*exif->exifIter;
			++exif->exifIter;
			return (ExifItem *)item;
		}
		if (exif->iptcIter != exif->iptcData().end())
			{
			const Exiv2::Metadatum *item = &*exif->iptcIter;
			++exif->iptcIter;
			return (ExifItem *)item;
		}
		if (exif->xmpIter != exif->xmpData().end())
			{
			const Exiv2::Metadatum *item = &*exif->xmpIter;
			++exif->xmpIter;
			return (ExifItem *)item;
		}
		return nullptr;
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return nullptr;
	}
}

char *exif_item_get_tag_name(ExifItem *item)
{
	try {
		if (!item) return nullptr;
		return g_strdup((reinterpret_cast<Exiv2::Metadatum *>(item))->key().c_str());
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return nullptr;
	}
}

guint exif_item_get_tag_id(ExifItem *item)
{
	try {
		if (!item) return 0;
		return (reinterpret_cast<Exiv2::Metadatum *>(item))->tag();
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return 0;
	}
}

guint exif_item_get_elements(ExifItem *item)
{
	try {
		if (!item) return 0;
		return (reinterpret_cast<Exiv2::Metadatum *>(item))->count();
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return 0;
	}
}

char *exif_item_get_data(ExifItem *item, guint *data_len)
{
	try {
		if (!item) return nullptr;
		auto md = reinterpret_cast<Exiv2::Metadatum *>(item);
		if (data_len) *data_len = md->size();
		auto data = static_cast<char *>(g_malloc(md->size()));
		auto res = md->copy(reinterpret_cast<Exiv2::byte *>(data), Exiv2::littleEndian /* should not matter */);
		g_assert(res == md->size());
		return data;
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return nullptr;
	}
}

char *exif_item_get_description(ExifItem *item)
{
	try {
		if (!item) return nullptr;
		return utf8_validate_or_convert((reinterpret_cast<Exiv2::Metadatum *>(item))->tagLabel().c_str());
	}
	catch (std::exception& e) {
		return nullptr;
	}
}

static Exiv2::TypeId exif_item_get_type_id(ExifItem *item)
{
	try {
		if (!item) return Exiv2::invalidTypeId;
		return (reinterpret_cast<Exiv2::Metadatum *>(item))->typeId();
	}
	catch (Exiv2::AnyError &e) {
		debug_exception(e);
		return Exiv2::invalidTypeId;
	}
}

gboolean exif_item_is_unsigned_byte(ExifItem *item)
{
	return exif_item_get_type_id(item) == Exiv2::unsignedByte;
}

const char *exif_item_get_format_name(ExifItem *item, gboolean)
{
	try {
		if (!item) return nullptr;
		return (reinterpret_cast<Exiv2::Metadatum *>(item))->typeName();
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return nullptr;
	}
}


gchar *exif_item_get_data_as_text(ExifItem *item, ExifData *exif)
{
	try {
		if (!item) return nullptr;
		auto metadatum = reinterpret_cast<Exiv2::Metadatum *>(item);
		return utf8_validate_or_convert(metadatum->print(&exif->exifData()).c_str());
	}
	catch (Exiv2::AnyError& e) {
		return nullptr;
	}
}

gchar *exif_item_get_string(ExifItem *item, int idx)
{
	try {
		if (!item) return nullptr;
		auto em = reinterpret_cast<Exiv2::Metadatum *>(item);
		std::string str = em->toString(idx);
		if (idx == 0 && str.empty()) str = em->toString();
		if (str.length() > 5 && str.substr(0, 5) == "lang=")
			{
			std::string::size_type pos = str.find_first_of(' ');
			if (pos != std::string::npos) str = str.substr(pos+1);
			}

		return utf8_validate_or_convert(str.c_str());
	}
	catch (Exiv2::AnyError& e) {
		return nullptr;
	}
}


std::optional<gint> exif_item_get_integer(ExifItem *item)
{
	try {
		if (!item || exif_item_get_elements(item) == 0) return {};

#if EXIV2_TEST_VERSION(0,28,0)
		return ((Exiv2::Metadatum *)item)->toInt64();
#else
		return (reinterpret_cast<Exiv2::Metadatum *>(item))->toLong();
#endif
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return {};
	}
}

ExifRational *exif_item_get_rational(ExifItem *item, guint n, bool *sign)
{
	try {
		if (!item) return nullptr;
		if (n >= exif_item_get_elements(item)) return nullptr;
		Exiv2::Rational v = (reinterpret_cast<Exiv2::Metadatum *>(item))->toRational(n);
		static ExifRational ret;
		ret.num = v.first;
		ret.den = v.second;
		if (sign) *sign = ((reinterpret_cast<Exiv2::Metadatum *>(item))->typeId() == Exiv2::signedRational);
		return &ret;
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
		return nullptr;
	}
}

gchar *exif_get_tag_description_by_key(const gchar *key)
{
	try {
		Exiv2::ExifKey ekey(key);
		return utf8_validate_or_convert(ekey.tagLabel().c_str());
	}
	catch (Exiv2::AnyError& e) {
		try {
			Exiv2::IptcKey ikey(key);
			return utf8_validate_or_convert(ikey.tagLabel().c_str());
		}
		catch (Exiv2::AnyError& e) {
			try {
				Exiv2::XmpKey xkey(key);
				return utf8_validate_or_convert(xkey.tagLabel().c_str());
			}
			catch (Exiv2::AnyError& e) {
				debug_exception(e);
				return nullptr;
			}
		}
	}
	return nullptr;
}

static const AltKey *find_alt_key(const gchar *xmp_key)
{
	for (const auto& k : alt_keys)
		if (strcmp(xmp_key, k.xmp_key) == 0) return &k;
	return nullptr;
}

template<typename Key, typename Metadata>
static void metadata_update(Metadata &metadata, const gchar *key, const GList *values)
{
	const Key ekey(key);

	auto pos = metadata.findKey(ekey);
	while (pos != metadata.end())
		{
		metadata.erase(pos);
		pos = metadata.findKey(ekey);
		}

	for (const GList *work = values; work; work = work->next)
		{
		metadata[key] = static_cast<gchar *>(work->data);
		}
}

static bool exif_update_metadata_simple(ExifData *exif, const gchar *key, const GList *values)
{
	try
		{
		metadata_update<Exiv2::ExifKey>(exif->exifData(), key, values);
		}
	catch (Exiv2::AnyError& e)
		{
		try
			{
			metadata_update<Exiv2::IptcKey>(exif->iptcData(), key, values);
			}
		catch (Exiv2::AnyError& e)
			{
			try
				{
				metadata_update<Exiv2::XmpKey>(exif->xmpData(), key, values);
				}
			catch (Exiv2::AnyError& e)
				{
				debug_exception(e);
				return false;
				}
			}
		}

	return true;
}

bool exif_update_metadata(ExifData *exif, const gchar *key, const GList *values)
{
	bool ret = exif_update_metadata_simple(exif, key, values);

	if (
	    !values || /* deleting item */
	    !ret  /* writing to the explicitly given xmp tag failed */
	    )
		{
		/* deleted xmp metadatum can't be converted, we have to delete also the corresponding legacy tag */
		/* if we can't write xmp, update at least the legacy tag */
		const AltKey *alt_key = find_alt_key(key);
		if (alt_key && alt_key->iptc_key)
			ret = exif_update_metadata_simple(exif, alt_key->iptc_key, values);

		if (alt_key && alt_key->exif_key)
			ret = exif_update_metadata_simple(exif, alt_key->exif_key, values);
		}
	return ret;
}


static GList *exif_add_value_to_glist(GList *list, Exiv2::Metadatum &item, MetadataFormat format, const Exiv2::ExifData *metadata)
{
	Exiv2::TypeId id = item.typeId();
	if (format == METADATA_FORMATTED ||
	    id == Exiv2::asciiString ||
	    id == Exiv2::undefined ||
	    id == Exiv2::string ||
	    id == Exiv2::date ||
	    id == Exiv2::time ||
	    id == Exiv2::xmpText ||
	    id == Exiv2::langAlt ||
	    id == Exiv2::comment
	    )
		{
		/* read as a single entry */
		std::string str;

		if (format == METADATA_FORMATTED)
			{
			str = item.print(metadata);
			if (str.length() > 1024)
				{
				/* truncate very long strings, they cause problems in gui */
				str.erase(1024);
				str.append("...");
				}
			}
		else
			{
			str = item.toString();
			}
		if (str.length() > 5 && str.substr(0, 5) == "lang=")
			{
			std::string::size_type pos = str.find_first_of(' ');
			if (pos != std::string::npos) str = str.substr(pos+1);
			}
		list = g_list_append(list, utf8_validate_or_convert(str.c_str()));
		}
	else
		{
		/* read as a list */
#if EXIV2_TEST_VERSION(0,28,0)
		size_t i;
#else
		long i;
#endif
		for (i = 0; i < item.count(); i++)
			list = g_list_append(list, utf8_validate_or_convert(item.toString(i).c_str()));
		}
	return list;
}

static GList *exif_get_metadata_simple(ExifData *exif, const gchar *key, MetadataFormat format)
{
	GList *list = nullptr;
	try {
		try {
			Exiv2::ExifKey ekey(key);
			auto pos = exif->exifData().findKey(ekey);
			if (pos != exif->exifData().end())
				list = exif_add_value_to_glist(list, *pos, format, &exif->exifData());

		}
		catch (Exiv2::AnyError& e) {
			try {
				Exiv2::IptcKey ekey(key);
				auto pos = exif->iptcData().begin();
				while (pos != exif->iptcData().end())
					{
					if (pos->key() == key)
						list = exif_add_value_to_glist(list, *pos, format, nullptr);
					++pos;
					}

			}
			catch (Exiv2::AnyError& e) {
				Exiv2::XmpKey ekey(key);
				auto pos = exif->xmpData().findKey(ekey);
				if (pos != exif->xmpData().end())
					list = exif_add_value_to_glist(list, *pos, format, nullptr);
			}
		}
	}
	catch (Exiv2::AnyError& e) {
		debug_exception(e);
	}
	return list;
}

GList *exif_get_metadata(ExifData *exif, const gchar *key, MetadataFormat format)
{
	GList *list = nullptr;

	if (!key) return nullptr;

	if (format == METADATA_FORMATTED)
		{
		auto text = exif_get_formatted_by_key(exif, key);
		if (text) return g_list_append(nullptr, text.value());
		}

	list = exif_get_metadata_simple(exif, key, format);

	/* the following code can be ifdefed out as soon as Exiv2 supports it */
	if (!list)
		{
		const AltKey *alt_key = find_alt_key(key);
		if (alt_key && alt_key->iptc_key)
			list = exif_get_metadata_simple(exif, alt_key->iptc_key, format);
		}
	return list;
}


gchar *exif_read_xmp_text(const gchar *path, const gchar *key)
{
	try
		{
		g_autofree gchar *pathl = path_from_utf8(path);
		auto image = Exiv2::ImageFactory::open(pathl);
		image->readMetadata();

		const Exiv2::XmpData &xmp = image->xmpData();
		const auto pos = xmp.findKey(Exiv2::XmpKey(key));
		if (pos == xmp.end()) return nullptr;

		return utf8_validate_or_convert(pos->toString().c_str());
		}
	catch (Exiv2::AnyError &e)
		{
		debug_exception(e);
		return nullptr;
		}
}

void exif_add_jpeg_color_profile(ExifData *exif, unsigned char *cp_data, guint cp_length)
{
	exif->add_jpeg_color_profile(cp_data, cp_length);
}

guchar *exif_get_color_profile(ExifData *exif, guint *data_len)
{
	guchar *ret = exif->get_jpeg_color_profile(data_len);
	if (ret) return ret;

	ExifItem *prof_item = exif_get_item(exif, "Exif.Image.InterColorProfile"); // NOTRANSLATE: Metadata key defined by the file format.
	if (!prof_item) return nullptr;

	const Exiv2::TypeId type_id = exif_item_get_type_id(prof_item);
	if (type_id == Exiv2::undefined || type_id == Exiv2::comment) // comment is stored as undefined
		ret = reinterpret_cast<guchar *>(exif_item_get_data(prof_item, data_len));
	return ret;
}

gchar* exif_get_image_comment(FileData* fd)
{
	if (!fd || !fd->exif)
		return g_strdup("");

	return g_strdup(fd->exif->image_comment().c_str());
}

void exif_set_image_comment(FileData* fd, const gchar* comment)
{
	if (!fd || !fd->exif)
		return;

	fd->exif->set_image_comment(comment ? comment : "");
}


guchar *exif_get_preview(const ExifData *exif, gsize &data_len, gint requested_width, gint requested_height)
{
	if (!exif) return nullptr;

	Exiv2::Image *image = exif->image();
	if (!image) return nullptr;

	const std::string path = image->io().path();
	/* given image pathname, first do simple (and fast) file extension test */
	const gboolean is_raw = filter_file_class(path.c_str(), FORMAT_CLASS_RAWIMAGE);

	if (!is_raw && requested_width == 0) return nullptr;

	try
		{
		const Exiv2::PreviewManager pm(*image);

		const Exiv2::PreviewPropertiesList list = pm.getPreviewProperties();
		if (list.empty()) return nullptr;

		auto pos = --list.cend(); // the largest

		if (requested_width != 0)
			{
			const size_t w = requested_width;
			const size_t h = requested_height;
			const auto it = std::find_if(list.cbegin(), list.cend(),
			                             [w, h](const Exiv2::PreviewProperties &pp){ return pp.width_ >= w && pp.height_ >= h; });
			if (it != list.cend())
				{
				pos = it;
				}
			else if (!is_raw)
				{
				// we are not interested in smaller thumbnails in normal image formats - we can use full image instead
				return nullptr;
				}
			}

		const Exiv2::PreviewImage img = pm.getPreviewImage(*pos);

		// Let's not touch data_len until we finish copy.
		// Just in case we run into OOM.
		const size_t img_sz = img.size();
		auto *b = new Exiv2::byte[img_sz];
		std::copy_n(img.pData(), img_sz, b);
		data_len = img_sz;
		return b;
		}
	catch (Exiv2::AnyError& e)
		{
		debug_exception(e);
		return nullptr;
		}
}

void exif_free_preview(const guchar *buf)
{
	delete[] static_cast<const Exiv2::byte*>(buf);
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
