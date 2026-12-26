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

// NOLINTBEGIN(readability-convert-member-functions-to-static)

#include "filedata.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <limits>

#include <glib-object.h>

#include <config.h>

#include "cache.h"
#include "date-time.h"
#include "exif.h"
#include "filefilter.h"
#include "histogram.h"
#include "intl.h"
#include "main-defines.h"
#include "metadata.h"
#include "options.h"
#include "trash.h"
#include "ui-fileops.h"
#include "win32-compat.h"

static gint sidecar_file_priority(const gchar *extension);
static void file_data_check_sidecars(const GList *basename_list);
static void file_data_disconnect_sidecar_file(FileData *target, FileData *sfd);


/*
 *-----------------------------------------------------------------------------
 * text conversion utils
 *-----------------------------------------------------------------------------
 */

gchar *FileData::text_from_size(gint64 size)
{
	g_autofree gchar *a = nullptr;

	/* what I would like to use is printf("%'d", size)
	 * BUT: not supported on every libc :(
	 */
	if (size > G_MAXINT)
		{
		/* the %lld conversion is not valid in all libcs, so use a simple work-around */
		a = g_strdup_printf("%u%09u", static_cast<guint>(size / 1000000000), static_cast<guint>(size % 1000000000));
		}
	else
		{
		a = g_strdup_printf("%" PRId64, size);
		}
	gint len = strlen(a);
	gint n = (len - ((size < 0) ? 2 : 1)) / 3;
	if (n < 1) return g_steal_pointer(&a);

	auto *b = g_new(gchar, len + n + 1);

	gchar *s = a;
	gchar *d = b;
	gint i = len - (n * 3);
	while (*s != '\0')
		{
		if (i < 1)
			{
			i = 3;
			*d = ',';
			d++;
			}

		*d = *s;
		s++;
		d++;
		i--;
		}
	*d = '\0';

	return b;
}

gchar *FileData::text_from_size_abrev(gint64 size)
{
	return g_format_size_full(size, G_FORMAT_SIZE_IEC_UNITS);
}

/*
 *-----------------------------------------------------------------------------
 * changed files detection and notification
 *-----------------------------------------------------------------------------
 */

void FileData::file_data_increment_version(FileData *fd)
{
	fd->version++;
	fd->valid_marks = 0;
	if (fd->parent)
		{
		fd->parent->version++;
		fd->parent->valid_marks = 0;
		}
}

namespace
{

glong stat_mtime_nsec(const struct stat &st)
{
#if HAVE_STAT_TIM
	return st.st_mtim.tv_nsec;
#elif HAVE_STAT_TIMESPEC
	return st.st_mtimespec.tv_nsec;
#else
	(void)st;
	return 0;
#endif
}

glong stat_ctime_nsec(const struct stat &st)
{
#if HAVE_STAT_TIM
	return st.st_ctim.tv_nsec;
#elif HAVE_STAT_TIMESPEC
	return st.st_ctimespec.tv_nsec;
#else
	(void)st;
	return 0;
#endif
}

void file_data_set_stat(FileData *fd, const struct stat &st)
{
	fd->size = st.st_size;
	fd->date = st.st_mtime;
	fd->cdate = st.st_ctime;
	fd->mtime_nsec = stat_mtime_nsec(st);
	fd->ctime_nsec = stat_ctime_nsec(st);
	fd->device = st.st_dev;
	fd->inode = st.st_ino;
	fd->mode = st.st_mode;
}

/**
 * @brief Whether a status change time can indicate a modified file
 * @param path File to check, in UTF-8
 * @return false on network file systems, true otherwise
 *
 * Some network file servers update ctime together with atime whenever a
 * file is read. There a changed ctime says nothing about the contents, and
 * treating it as a modification would reload an image every time it is read.
 */
bool file_data_status_time_is_reliable(const gchar *path)
{
	static const gchar * const network_types[] = {"afpfs", "cifs", "fuse.sshfs", "nfs", "nfs4", "smb", "smb2", "smb3", "smbfs", "webdav", nullptr};

	g_autofree gchar *pathl = path_from_utf8(path);
	g_autoptr(GFile) file = g_file_new_for_path(pathl);
	g_autoptr(GFileInfo) info = g_file_query_filesystem_info(file, G_FILE_ATTRIBUTE_FILESYSTEM_REMOTE "," G_FILE_ATTRIBUTE_FILESYSTEM_TYPE, nullptr, nullptr);
	if (!info) return true;

	if (g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_FILESYSTEM_REMOTE)) return false;

	// GIO does not report every network file system as remote on all platforms.
	const gchar *type = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_FILESYSTEM_TYPE);
	return !type || !g_strv_contains(network_types, type);
}

} // namespace

static gboolean file_data_check_changed_single_file(FileData *fd, struct stat *st)
{
	const bool status_changed = fd->cdate != st->st_ctime || fd->ctime_nsec != stat_ctime_nsec(*st);

	if ((fd->missing && st->st_mode != 0) ||
	    fd->size != st->st_size ||
	    fd->date != st->st_mtime ||
	    fd->mtime_nsec != stat_mtime_nsec(*st) ||
	    fd->mode != st->st_mode ||
	    fd->device != st->st_dev || fd->inode != st->st_ino ||
	    (status_changed && file_data_status_time_is_reliable(fd->path)))
		{
		fd->missing = st->st_mode == 0;
		// Preserve disk thumbnails for unavailable collection members.
		if (st->st_mode != 0)
			{
			// A reused pathname can retain both size and modification time.
			if (S_ISREG(fd->mode) || S_ISREG(st->st_mode)) cache_remove_thumbnails(fd->path);
			fd->exif_orientation = 0;
			fd->exifdate = 0;
			fd->exifdate_digitized = 0;
			fd->media_date = 0;
			fd->rating = STAR_RATING_NOT_READ;
			fd->metadata_in_idle_loaded = FALSE;
			metadata_cache_free(fd);
			}
		file_data_set_stat(fd, *st);
		g_clear_object(&fd->thumb_pixbuf);
		file_data_increment_version(fd);
		file_data_send_notification(fd, NOTIFY_REREAD);
		return TRUE;
		}

	// Keep the stored status change time current on network file systems.
	if (status_changed) file_data_set_stat(fd, *st);

	return FALSE;
}

static gboolean file_data_check_changed_files_recursive(FileData *fd, struct stat *st)
{
	gboolean ret = FALSE;
	GList *work;

	ret = file_data_check_changed_single_file(fd, st);

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);
		struct stat st;
		work = work->next;

		if (!stat_utf8(sfd->path, &st))
			{
			fd->size = 0;
			fd->date = 0;
			file_data_ref(sfd);
			file_data_disconnect_sidecar_file(fd, sfd);
			ret = TRUE;
			file_data_increment_version(sfd);
			file_data_send_notification(sfd, NOTIFY_REREAD);
			file_data_unref(sfd);
			continue;
			}

		ret |= file_data_check_changed_files_recursive(sfd, &st);
		}
	return ret;
}


gboolean FileData::file_data_check_changed_files(FileData *fd)
{
	gboolean ret = FALSE;
	struct stat st;

	if (fd->parent) fd = fd->parent;

	if (!stat_utf8(fd->path, &st))
		{
		GList *sidecars;
		GList *work;
		FileData *sfd = nullptr;

		if (fd->missing && !fd->sidecar_files) return FALSE;
		fd->missing = TRUE;

		/* parent is missing, we have to rebuild whole group */
		ret = TRUE;
		fd->size = 0;
		fd->date = 0;

		/* file_data_disconnect_sidecar_file might delete the file,
		   we have to keep the reference to prevent this */
		sidecars = filelist_copy(fd->sidecar_files);
		::file_data_ref(fd);
		work = sidecars;
		while (work)
			{
			sfd = static_cast<FileData *>(work->data);
			work = work->next;

			file_data_disconnect_sidecar_file(fd, sfd);
			}
		file_data_check_sidecars(sidecars); /* this will group the sidecars back together */
		/* now we can release the sidecars */
		file_data_list_free(sidecars);
		file_data_increment_version(fd);
		file_data_send_notification(fd, NOTIFY_REREAD);
		::file_data_unref(fd);
		}
	else
		{
		ret |= file_data_check_changed_files_recursive(fd, &st);
		}

	return ret;
}

/*
 *-----------------------------------------------------------------------------
 * file name, extension, sorting, ...
 *-----------------------------------------------------------------------------
 */

static void file_data_set_collate_keys(FileData *fd)
{
	g_autofree gchar *valid_name = g_filename_display_name(fd->name);
	g_autofree gchar *caseless_name = g_utf8_casefold(valid_name, -1);

	g_free(fd->collate_key_name);
	g_free(fd->collate_key_name_nocase);

 	fd->collate_key_name_natural = g_utf8_collate_key_for_filename(fd->name, -1);
 	fd->collate_key_name_nocase_natural = g_utf8_collate_key_for_filename(caseless_name, -1);
	fd->collate_key_name = g_utf8_collate_key(valid_name, -1);
	fd->collate_key_name_nocase = g_utf8_collate_key(caseless_name, -1);
}

void FileData::set_path(const gchar *new_path)
{
	g_assert(new_path /* && *new_path*/); /* view_dir_tree uses FileData with zero length path */
	g_assert(context->file_data_pool);

	g_free(path);

	if (original_path)
		{
		g_hash_table_remove(context->file_data_pool, original_path);
		g_free(original_path);
		}

	g_assert(!g_hash_table_contains(context->file_data_pool, new_path));

	original_path = g_strdup(new_path);
	g_hash_table_insert(context->file_data_pool, original_path, this);

	if (strcmp(new_path, G_DIR_SEPARATOR_S) == 0)
		{
		path = g_strdup(new_path);
		name = path;
		extension = name + 1;
		file_data_set_collate_keys(this);
		return;
		}

	path = g_strdup(new_path);
	name = filename_from_path(path);

	if (strcmp(name, "..") == 0)
		{
		g_autofree gchar *dir = remove_level_from_path(new_path);
		g_free(path);
		path = remove_level_from_path(dir);
		name = "..";
		extension = name + 2;
		file_data_set_collate_keys(this);
		return;
		}

	if (strcmp(name, ".") == 0)
		{
		g_free(path);
		path = remove_level_from_path(new_path);
		name = ".";
		extension = name + 1;
		file_data_set_collate_keys(this);
		return;
		}

	extension = registered_extension_from_path(path);
	if (extension == nullptr)
		{
		extension = name + strlen(name);
		}

	sidecar_priority = sidecar_file_priority(extension);
	file_data_set_collate_keys(this);
}

/*
 *-----------------------------------------------------------------------------
 * FileData context
 *-----------------------------------------------------------------------------
 */
std::mutex GlobalFileDataContext::s_instance_mutex;
std::unique_ptr<GlobalFileDataContext> GlobalFileDataContext::s_instance;

GlobalFileDataContext &GlobalFileDataContext::get_instance()
{
	std::scoped_lock instance_lock(GlobalFileDataContext::s_instance_mutex);
	if (GlobalFileDataContext::s_instance == nullptr)
		{
		GlobalFileDataContext::s_instance = std::make_unique<GlobalFileDataContext>();
		}

	return *GlobalFileDataContext::s_instance;
}

/*
 *-----------------------------------------------------------------------------
 * create or reuse Filedata
 *-----------------------------------------------------------------------------
 */
FileDataRef FileData::make_new(const gchar *path_utf8, struct stat *st, gboolean disable_sidecars, FileDataContext *context)
{
	if (context == nullptr)
		{
		context = FileData::DefaultFileDataContext();
		}

	DEBUG_LOG(DebugCategory::FILES, 3, "file_data_new: '%s' %d", path_utf8, disable_sidecars); // NOTRANSLATE: Diagnostic message.

	if (S_ISDIR(st->st_mode)) disable_sidecars = TRUE;

	FileDataRef fd_ref{
		static_cast<FileData *>(g_hash_table_lookup(context->file_data_pool, path_utf8))};
	if (!fd_ref)
		{
		fd_ref.reset(static_cast<FileData *>(g_hash_table_lookup(context->planned_change_map, path_utf8)));
		if (fd_ref)
			{
			DEBUG_LOG(DebugCategory::FILES, 3, "planned change: using %s -> %s", path_utf8, fd_ref->path); // NOTRANSLATE: Diagnostic message.
			if (!isfile(fd_ref->path))
				{
				::file_data_apply_ci(fd_ref);
				}
			else
				{
				fd_ref.reset(nullptr);
				}
			}
		}

	if (fd_ref)
		{
		if (disable_sidecars) ::file_data_disable_grouping(fd_ref, TRUE);

#ifdef DEBUG_FILEDATA
		gboolean changed =
#endif
		file_data_check_changed_single_file(fd_ref, st);

		DEBUG_LOG(DebugCategory::CACHE, 3, "file_data_pool hit: '%s' %s", fd_ref->path, changed ? "(changed)" : ""); // NOTRANSLATE: Diagnostic message.

		return fd_ref;
		}

	auto *fd = g_new0(FileData, 1);
#ifdef DEBUG_FILEDATA
	context->global_file_data_count++;
	DEBUG_LOG(DebugCategory::FILES, 4, "file data count++: %d", context->global_file_data_count); // NOTRANSLATE: Diagnostic message.
#endif

	fd->context = context;
	file_data_set_stat(fd, *st);
	fd->ref = 0;  // Will be reffed by the FileDataRef.
	fd->magick = FD_MAGICK;
	fd->exifdate = 0;
	fd->rating = STAR_RATING_NOT_READ;
	fd->format_class = filter_file_get_class(path_utf8);
	fd->page_num = 0;
	fd->page_total = 0;
	if (disable_sidecars) fd->disable_grouping = TRUE;

	fd->set_path(path_utf8); /* set path, name, collate_key_*, original_path */

	return FileDataRef{fd};
}

// static
FileDataRef FileData::make_new_local(const gchar *path, struct stat *st, gboolean disable_sidecars, FileDataContext *context)
{
	g_autofree gchar *path_utf8 = path_to_utf8(path);

	return make_new(path_utf8, st, disable_sidecars, context);
}

FileDataRef FileData::new_from_stat(const gchar *path_utf8, const struct stat &attributes)
{
	auto copy = attributes;
	return make_new(path_utf8, &copy, FALSE);
}

// static
FileDataRef FileData::new_simple(const gchar *path_utf8, FileDataContext *context)
{
	struct stat st{};

	if (!stat_utf8(path_utf8, &st))
		{
		st.st_size = 0;
		st.st_mtime = 0;
		}

	if (context == nullptr)
		{
		context = FileData::DefaultFileDataContext();
		}

	auto *fd = static_cast<FileData *>(g_hash_table_lookup(context->file_data_pool, path_utf8));
	if (fd) return FileDataRef{fd};

	return make_new(path_utf8, &st, TRUE, context);
}

void FileData::read_exif_time_data(FileData *file)
{
	if (file->exifdate > 0)
		{
		DEBUG_LOG(DebugCategory::METADATA, 3, "read_exif_time_data: Already exists for %s", file->path); // NOTRANSLATE: Diagnostic message.
		return;
		}

	if (!file->exif)
		{
		exif_read_fd(file);
		}

	if (file->exif)
		{
		g_autofree gchar *tmp = exif_get_data_as_text(file->exif, "Exif.Photo.DateTimeOriginal"); // NOTRANSLATE: Metadata key defined by the file format.
		DEBUG_LOG(DebugCategory::METADATA, 3, "read_exif_time_data: reading %p %s", (void *)file, file->path); // NOTRANSLATE: Diagnostic message.

		if (tmp)
			{
			std::tm time_str{};
			strptime(tmp, "%Y:%m:%d %H:%M:%S", &time_str);

			file->exifdate = mktime(&time_str);
			}
		}
}

void FileData::read_exif_time_digitized_data(FileData *file)
{
	if (file->exifdate_digitized > 0)
		{
		DEBUG_LOG(DebugCategory::METADATA, 3, "read_exif_time_digitized_data: Already exists for %s", file->path); // NOTRANSLATE: Diagnostic message.
		return;
		}

	if (!file->exif)
		{
		exif_read_fd(file);
		}

	if (file->exif)
		{
		g_autofree gchar *tmp = exif_get_data_as_text(file->exif, "Exif.Photo.DateTimeDigitized"); // NOTRANSLATE: Metadata key defined by the file format.
		DEBUG_LOG(DebugCategory::METADATA, 3, "read_exif_time_digitized_data: reading %p %s", (void *)file, file->path); // NOTRANSLATE: Diagnostic message.

		if (tmp)
			{
			std::tm time_str{};
			strptime(tmp, "%Y:%m:%d %H:%M:%S", &time_str);

			file->exifdate_digitized = mktime(&time_str);
			}
		}
}

time_t date_time_from_quicktime(const gchar *value)
{
	if (!value || !*value) return 0;

	constexpr guint64 quicktime_epoch_offset = 2082844800;
	gchar *end = nullptr;
	const guint64 quicktime_date = g_ascii_strtoull(value, &end, 10);
	if (end == value || *end != '\0' || quicktime_date < quicktime_epoch_offset) return 0;

	const guint64 unix_date = quicktime_date - quicktime_epoch_offset;
	if (unix_date > static_cast<guint64>(std::numeric_limits<time_t>::max())) return 0;

	return static_cast<time_t>(unix_date);
}

void FileData::read_media_time_data(FileData *file)
{
	if (file->media_date > 0) return;

	read_exif_time_data(file);
	if (file->exifdate > 0)
		{
		file->media_date = file->exifdate;
		return;
		}

	constexpr const gchar *quicktime_date_keys[] = {
		"Xmp.video.DateUTC", // NOTRANSLATE: Metadata key defined by the file format.
		"Xmp.video.TrackCreateDate", // NOTRANSLATE: Metadata key defined by the file format.
		"Xmp.video.TrackModifyDate" // NOTRANSLATE: Metadata key defined by the file format.
	};

	for (const gchar *key : quicktime_date_keys)
		{
		g_autofree gchar *value = metadata_read_string(file, key, METADATA_PLAIN);
		if (!value || !*value) continue;

		file->media_date = date_time_from_quicktime(value);
		if (file->media_date > 0) return;
		}

	file->media_date = file->date;
}

void FileData::read_rating_data(FileData *file)
{
	g_autofree gchar *rating_str = metadata_read_string(file, RATING_KEY, METADATA_PLAIN);

	if (rating_str)
		{
		file->rating = atoi(rating_str);
		}
	else
		{
		file->rating = 0;
		}
}

FileDataRef FileData::new_no_grouping(const gchar *path_utf8, FileDataContext *context)
{
	struct stat st;

	if (!stat_utf8(path_utf8, &st))
		{
		st.st_size = 0;
		st.st_mtime = 0;
		}

	return FileData::make_new(path_utf8, &st, TRUE, context);
}

FileDataRef FileData::new_dir(const gchar *path_utf8, FileDataContext *context)
{
	struct stat st;

	if (!stat_utf8(path_utf8, &st))
		{
		st.st_size = 0;
		st.st_mtime = 0;
		}
	else
		/* dir or non-existing yet */
		g_assert(S_ISDIR(st.st_mode));

	return FileData::make_new(path_utf8, &st, TRUE, context);
}

/*
 *-----------------------------------------------------------------------------
 * reference counting
 *-----------------------------------------------------------------------------
 */

#ifdef DEBUG_FILEDATA
FileData *FileData::file_data_ref(const gchar *file, gint line)
#else
FileData *FileData::file_data_ref()
#endif
{
	FileData *fd = this; // TODO(xsdg): Do null checks at call-sites, if necessary.
	if (fd->magick != FD_MAGICK)
#ifdef DEBUG_FILEDATA
		log_printf("Error: fd magick mismatch @ %s:%d  fd=%p", file, line, (void *)fd); // NOTRANSLATE: Diagnostic message.
#else
		log_printf("Error: fd magick mismatch fd=%p", (void *)fd); // NOTRANSLATE: Diagnostic message.
#endif
	g_assert(fd->magick == FD_MAGICK);
	fd->ref++;

#ifdef DEBUG_FILEDATA
	DEBUG_LOG(DebugCategory::FILES, 4, "file_data_ref fd=%p (%d): '%s' @ %s:%d", (void *)fd, fd->ref, fd->path, file, line); // NOTRANSLATE: Diagnostic message.
        #if FD_VERBOSE_DEBUG
        fd->debug_info.record_ref(file, line, fd->ref);
        #endif
#else
	DEBUG_LOG(DebugCategory::FILES, 4, "file_data_ref fd=%p (%d): '%s'", static_cast<void *>(fd), fd->ref, fd->path); // NOTRANSLATE: Diagnostic message.
#endif
	return fd;
}

/**
 * @brief Print ref. count and image name
 *
 * Print image ref. count and full path name of all images in
 * the file_data_pool.
 *
 * Used only by debug_fd()
 */
void FileData::file_data_dump()
{
#ifdef DEBUG_FILEDATA
	FileDataContext *context = FileData::DefaultFileDataContext();
	GList *list = g_hash_table_get_values(context->file_data_pool);

	log_printf("%d", context->global_file_data_count);
	log_printf("%u", g_list_length(list));

	GList *work = list;
	while (work)
		{
		auto *fd = static_cast<FileData *>(work->data);
		log_printf("%-4d %s", fd->ref, fd->path);

		#if FD_VERBOSE_DEBUG
		for (const auto &record : fd->debug_info.ref_unref_history) {
			log_printf("    %s", record.c_str());
		}
		#endif

		work = work->next;
		}

	g_list_free(list);

#endif
}

void FileData::file_data_free(FileData *fd)
{
	g_assert(fd->magick == FD_MAGICK);
	g_assert(fd->ref == 0);
	g_assert(!fd->locked);

#ifdef DEBUG_FILEDATA
	fd->context->global_file_data_count--;
	DEBUG_LOG(DebugCategory::FILES, 4, "file data count--: %d", fd->context->global_file_data_count); // NOTRANSLATE: Diagnostic message.
#endif

	metadata_cache_free(fd);
	g_hash_table_remove(fd->context->file_data_pool, fd->original_path);

	g_free(fd->path);
	g_free(fd->original_path);

	g_free(fd->collate_key_name_nocase);
	g_free(fd->collate_key_name);
	g_free(fd->collate_key_name_nocase_natural);
	g_free(fd->collate_key_name_natural);

	g_free(fd->extended_extension);
	if (fd->thumb_pixbuf) g_object_unref(fd->thumb_pixbuf);
	histmap_free(fd->histmap);
	g_free(fd->format_name);
	g_free(fd->color_label);
	g_assert(fd->sidecar_files == nullptr); /* sidecar files must be freed before calling this */

	::file_data_change_info_free(nullptr, fd);
	g_free(fd);
}

/**
 * @brief Checks if the FileData is referenced
 *
 * Checks the refcount and whether the FileData is locked.
 */
static gboolean file_data_check_has_ref(FileData *fd)
{
	return fd->ref > 0 || fd->locked;
}

/**
 * @brief Consider freeing a FileData.
 *
 * This function will free a FileData and its children provided that neither its parent nor it has
 * a positive refcount, and provided that neither is locked.
 */
void FileData::file_data_consider_free(FileData *fd)
{
	GList *work;
	FileData *parent = fd->parent ? fd->parent : fd;

	g_assert(fd->magick == FD_MAGICK);
	if (file_data_check_has_ref(fd)) return;
	if (file_data_check_has_ref(parent)) return;

	work = parent->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);
		if (file_data_check_has_ref(sfd)) return;
		work = work->next;
		}

	/* Neither the parent nor the siblings are referenced, so we can free everything */
	DEBUG_LOG(DebugCategory::FILES, 4, "file_data_consider_free: deleting '%s', parent '%s'",
		fd->path, fd->parent ? parent->path : "-");

	g_list_free_full(parent->sidecar_files, reinterpret_cast<GDestroyNotify>(FileData::file_data_free));
	parent->sidecar_files = nullptr;

	file_data_free(parent);
}

#ifdef DEBUG_FILEDATA
void FileData::file_data_unref(const gchar *file, gint line)
#else
void FileData::file_data_unref()
#endif
{
	FileData *fd = this;  // TODO(xsdg): clean this up across the board.
	if (fd->magick != FD_MAGICK)
#ifdef DEBUG_FILEDATA
		log_printf("Error: fd magick mismatch @ %s:%d  fd=%p", file, line, (void *)fd); // NOTRANSLATE: Diagnostic message.
#else
		log_printf("Error: fd magick mismatch fd=%p", (void *)fd); // NOTRANSLATE: Diagnostic message.
#endif
	g_assert(fd->magick == FD_MAGICK);

	fd->ref--;
#ifdef DEBUG_FILEDATA
	DEBUG_LOG(DebugCategory::FILES, 4, "file_data_unref fd=%p (%d:%d): '%s' @ %s:%d", (void *)fd, fd->ref, fd->locked, fd->path,
		file, line);

	#if FD_VERBOSE_DEBUG
	fd->debug_info.record_unref(file, line, fd->ref);
	#endif

#else
	DEBUG_LOG(DebugCategory::FILES, 4, "file_data_unref fd=%p (%d:%d): '%s'", static_cast<void *>(fd), fd->ref, fd->locked, fd->path); // NOTRANSLATE: Diagnostic message.
#endif

	// Free FileData if it's no longer ref'd
	file_data_consider_free(fd);
}

/**
 * @brief Lock the FileData in memory.
 *
 * This allows the caller to prevent a FileData from being freed, even after its refcount is zero.
 * This is intended to be used in cases where a FileData _should_ stay in memory as an optimization,
 * even if the code would continue to function properly even if the FileData were freed.  Code that
 * _requires_ the FileData to remain in memory should continue to use file_data_(un)ref.
 * <p />
 * Note: This differs from file_data_ref in that the behavior is reentrant -- after N calls to
 * file_data_lock, a single call to file_data_unlock will unlock the FileData.
 */
void FileData::file_data_lock(FileData *fd)
{
	if (fd == nullptr) return;
	if (fd->magick != FD_MAGICK) log_printf("Error: fd magick mismatch fd=%p", (void *)fd); // NOTRANSLATE: Diagnostic message.

	g_assert(fd->magick == FD_MAGICK);
	fd->locked = TRUE;

	DEBUG_LOG(DebugCategory::FILES, 4, "file_data_ref fd=%p (%d): '%s'", (void *)fd, fd->ref, fd->path); // NOTRANSLATE: Diagnostic message.
}

/**
 * @brief Reset the maintain-FileData-in-memory lock
 *
 * This again allows the FileData to be freed when its refcount drops to zero.  Automatically frees
 * the FileData if its refcount is already zero (which will happen if the lock is the only thing
 * keeping it from being freed.
 */
void FileData::file_data_unlock(FileData *fd)
{
	if (fd == nullptr) return;
	if (fd->magick != FD_MAGICK) log_printf("Error: fd magick mismatch fd=%p", (void *)fd); // NOTRANSLATE: Diagnostic message.

	g_assert(fd->magick == FD_MAGICK);
	fd->locked = FALSE;

	// Free FileData if it's no longer ref'd
	file_data_consider_free(fd);
}

/**
 * @brief Lock all of the FileDatas in the provided list
 *
 * @see file_data_lock(#FileData)
 */
void FileData::file_data_lock_list(GList *list)
{
	GList *work;

	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;
		::file_data_lock(fd);
		}
}

/**
 * @brief Unlock all of the FileDatas in the provided list
 *
 * @see #file_data_unlock(#FileData)
 */
void FileData::file_data_unlock_list(GList *list)
{
	GList *work;

	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;
		::file_data_unlock(fd);
		}
}

/*
 *-----------------------------------------------------------------------------
 * sidecar file info struct
 *-----------------------------------------------------------------------------
 */

static gint file_data_sort_by_ext(gconstpointer a, gconstpointer b)
{
	auto fda = static_cast<const FileData *>(a);
	auto fdb = static_cast<const FileData *>(b);

	if (fda->sidecar_priority < fdb->sidecar_priority) return -1;
	if (fda->sidecar_priority > fdb->sidecar_priority) return 1;

	return strcmp(fdb->extension, fda->extension);
}


static gint sidecar_file_priority(const gchar *extension)
{
	gint i = 1;
	GList *work;

	if (extension == nullptr)
		return 0;

	work = sidecar_ext_get_list();

	while (work) {
		auto ext = static_cast<gchar *>(work->data);

		work = work->next;
		if (g_ascii_strcasecmp(extension, ext) == 0) return i;
		i++;
	}
	return 0;
}

static void file_data_check_sidecars(const GList *basename_list)
{
	/* basename_list contains the new group - first is the parent, then sorted sidecars */
	/* all files in the list have ref count > 0 */

	const GList *work;
	GList *s_work;
	GList *new_sidecars;
	FileData *parent_fd;

	if (!basename_list) return;


	DEBUG_LOG(DebugCategory::FILES, 3, "basename start"); // NOTRANSLATE: Diagnostic message.
	work = basename_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;
		g_assert(fd->magick == FD_MAGICK);
		DEBUG_LOG(DebugCategory::FILES, 3, "basename: %p %s", (void *)fd, fd->name); // NOTRANSLATE: Diagnostic message.
		if (fd->parent)
			{
			g_assert(fd->parent->magick == FD_MAGICK);
			DEBUG_LOG(DebugCategory::FILES, 3, "                  parent: %p", (void *)fd->parent); // NOTRANSLATE: Diagnostic message.
			}
		s_work = fd->sidecar_files;
		while (s_work)
			{
			auto sfd = static_cast<FileData *>(s_work->data);
			s_work = s_work->next;
			g_assert(sfd->magick == FD_MAGICK);
			DEBUG_LOG(DebugCategory::FILES, 3, "                  sidecar: %p %s", (void *)sfd, sfd->name); // NOTRANSLATE: Diagnostic message.
			}

		g_assert(fd->parent == nullptr || fd->sidecar_files == nullptr);
		}

	parent_fd = static_cast<FileData *>(basename_list->data);

	/* check if the second and next entries of basename_list are already connected
	   as sidecars of the first entry (parent_fd) */
	work = basename_list->next;
	s_work = parent_fd->sidecar_files;

	while (work && s_work)
		{
		if (work->data != s_work->data) break;
		work = work->next;
		s_work = s_work->next;
		}

	if (!work && !s_work)
		{
		DEBUG_LOG(DebugCategory::FILES, 3, "basename no change"); // NOTRANSLATE: Diagnostic message.
		return; /* no change in grouping */
		}

	/* we have to regroup it */

	/* first, disconnect everything and send notification*/

	work = basename_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;
		g_assert(fd->parent == nullptr || fd->sidecar_files == nullptr);

		if (fd->parent)
			{
			FileData *old_parent = fd->parent;
			g_assert(old_parent->parent == nullptr || old_parent->sidecar_files == nullptr);
			file_data_ref(old_parent);
			file_data_disconnect_sidecar_file(old_parent, fd);
			file_data_send_notification(old_parent, NOTIFY_REREAD);
			file_data_unref(old_parent);
			}

		while (fd->sidecar_files)
			{
			auto sfd = static_cast<FileData *>(fd->sidecar_files->data);
			g_assert(sfd->parent == nullptr || sfd->sidecar_files == nullptr);
			file_data_ref(sfd);
			file_data_disconnect_sidecar_file(fd, sfd);
			file_data_send_notification(sfd, NOTIFY_REREAD);
			file_data_unref(sfd);
			}
		file_data_send_notification(fd, NOTIFY_GROUPING);

		g_assert(fd->parent == nullptr && fd->sidecar_files == nullptr);
		}

	/* now we can form the new group */
	work = basename_list->next;
	new_sidecars = nullptr;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);
		g_assert(sfd->magick == FD_MAGICK);
		g_assert(sfd->parent == nullptr && sfd->sidecar_files == nullptr);
		sfd->parent = parent_fd;
		new_sidecars = g_list_prepend(new_sidecars, sfd);
		work = work->next;
		}
	g_assert(parent_fd->sidecar_files == nullptr);
	parent_fd->sidecar_files = g_list_reverse(new_sidecars);
	// Adding a first companion does not disconnect any old sidecars. Invalidate
	// the parent explicitly so list views rebuild its grouped child rows.
	file_data_increment_version(parent_fd);
	DEBUG_LOG(DebugCategory::FILES, 3, "basename group changed for %s", parent_fd->path); // NOTRANSLATE: Diagnostic message.
}


static void file_data_disconnect_sidecar_file(FileData *target, FileData *sfd)
{
	g_assert(target->magick == FD_MAGICK);
	g_assert(sfd->magick == FD_MAGICK);
	g_assert(g_list_find(target->sidecar_files, sfd));

	file_data_ref(target);
	file_data_ref(sfd);

	g_assert(sfd->parent == target);

	file_data_increment_version(sfd); /* increments both sfd and target */

	target->sidecar_files = g_list_remove(target->sidecar_files, sfd);
	sfd->parent = nullptr;
	g_free(sfd->extended_extension);
	sfd->extended_extension = nullptr;

	file_data_unref(target);
	file_data_unref(sfd);
}

/* disables / enables grouping for particular file, sends UPDATE notification */
void FileData::file_data_disable_grouping(FileData *fd, gboolean disable)
{
	if (!fd->disable_grouping == !disable) return;

	fd->disable_grouping = !!disable;

	if (disable)
		{
		if (fd->parent)
			{
			FileData *parent = ::file_data_ref(fd->parent);
			file_data_disconnect_sidecar_file(parent, fd);
			file_data_send_notification(parent, NOTIFY_GROUPING);
			::file_data_unref(parent);
			}
		else if (fd->sidecar_files)
			{
			g_autoptr(FileDataList) sidecar_files = filelist_copy(fd->sidecar_files);
			GList *work = sidecar_files;
			while (work)
				{
				auto sfd = static_cast<FileData *>(work->data);
				work = work->next;
				file_data_disconnect_sidecar_file(fd, sfd);
				file_data_send_notification(sfd, NOTIFY_GROUPING);
				}
			file_data_check_sidecars(sidecar_files); /* this will group the sidecars back together */
			}
		else
			{
			file_data_increment_version(fd); /* the functions called in the cases above increments the version too */
			}
		}
	else
		{
		file_data_increment_version(fd);
		/* file_data_check_sidecars call is not necessary - the file will be re-grouped on next dir read */
		}
	file_data_send_notification(fd, NOTIFY_GROUPING);
}

void FileData::file_data_disable_grouping_list(GList *fd_list, gboolean disable)
{
	GList *work;

	work = fd_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		::file_data_disable_grouping(fd, disable);
		work = work->next;
		}
}


/*
 *-----------------------------------------------------------------------------
 * basename hash - grouping of sidecars in filelist
 *-----------------------------------------------------------------------------
 */


GHashTable *FileData::file_data_basename_hash_new()
{
	return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, nullptr);
}

GList *FileData::file_data_basename_hash_insert(GHashTable *basename_hash, FileData *fd)
{
	GList *list;
	g_autofree gchar *basename = g_strndup(fd->path, fd->extension - fd->path);

	list = static_cast<GList *>(g_hash_table_lookup(basename_hash, basename));

	if (!list)
		{
		DEBUG_LOG(DebugCategory::FILES, 3, "TG: basename_hash not found for %s",fd->path); // NOTRANSLATE: Diagnostic message.
		const gchar *parent_extension = registered_extension_from_path(basename);

		if (parent_extension)
			{
			DEBUG_LOG(DebugCategory::FILES, 3, "TG: parent extension %s",parent_extension); // NOTRANSLATE: Diagnostic message.
			g_autofree gchar *parent_basename = g_strndup(basename, parent_extension - basename);
			DEBUG_LOG(DebugCategory::FILES, 3, "TG: parent basename %s",parent_basename); // NOTRANSLATE: Diagnostic message.
			auto parent_fd = static_cast<FileData *>(g_hash_table_lookup(fd->context->file_data_pool, basename));
			if (parent_fd)
				{
				DEBUG_LOG(DebugCategory::FILES, 3, "TG: parent fd found"); // NOTRANSLATE: Diagnostic message.
				list = static_cast<GList *>(g_hash_table_lookup(basename_hash, parent_basename));
				if (!g_list_find(list, parent_fd))
					{
					DEBUG_LOG(DebugCategory::FILES, 3, "TG: parent fd doesn't fit"); // NOTRANSLATE: Diagnostic message.
					list = nullptr;
					}
				else
					{
					std::swap(basename, parent_basename);
					fd->extended_extension = g_strconcat(parent_extension, fd->extension, NULL);
					}
				}
			}
		}

	if (!g_list_find(list, fd))
		{
		list = g_list_insert_sorted(list, ::file_data_ref(fd), file_data_sort_by_ext);
		g_hash_table_insert(basename_hash, g_steal_pointer(&basename), list);
		}

	return list;
}

void FileData::file_data_basename_hash_insert_cb(gpointer fd, gpointer basename_hash)
{
	file_data_basename_hash_insert(static_cast<GHashTable *>(basename_hash), static_cast<FileData *>(fd));
}

void FileData::file_data_basename_hash_remove_list(gpointer, gpointer value, gpointer)
{
	file_data_list_free(static_cast<GList *>(value));
}

void FileData::file_data_basename_hash_free(GHashTable *basename_hash)
{
	g_hash_table_foreach(basename_hash, file_data_basename_hash_remove_list, nullptr);
	g_hash_table_destroy(basename_hash);
}

void FileData::file_data_basename_hash_to_sidecars(gpointer, gpointer value, gpointer)
{
	auto basename_list = static_cast<GList *>(value);
	file_data_check_sidecars(basename_list);
}


FileDataRef FileData::new_group(const gchar *path_utf8, FileDataContext *context)
{
	if (context == nullptr)
		{
		context = FileData::DefaultFileDataContext();
		}

	struct stat st{};
	if (!stat_utf8(path_utf8, &st))
		{
		st.st_size = 0;
		st.st_mtime = 0;
		}

	if (S_ISDIR(st.st_mode))
		return FileData::make_new(path_utf8, &st, TRUE, context);

	g_autofree gchar *dir = remove_level_from_path(path_utf8);

	g_autoptr(FileDataList) files = nullptr;
	FileList::read_list_real(dir, &files, nullptr, TRUE);

	auto *fd = static_cast<FileData *>(g_hash_table_lookup(context->file_data_pool, path_utf8));
	if (fd) return FileDataRef{fd};

	return FileData::make_new(path_utf8, &st, TRUE, context);
}

/*
 *-----------------------------------------------------------------------------
 * file modification support
 *-----------------------------------------------------------------------------
 */


void FileData::file_data_change_info_free(FileDataChangeInfo *fdci, FileData *fd)
{
	if (!fdci && fd) fdci = fd->change;

	if (!fdci) return;

	g_free(fdci->source);
	g_free(fdci->dest);

	g_free(fdci);

	if (fd) fd->change = nullptr;
}

static gboolean file_data_can_write_directly(FileData *fd)
{
	return filter_name_is_writable(fd->extension);
}

static gboolean file_data_can_write_sidecar(FileData *fd)
{
	return filter_name_allow_sidecar(fd->extension) && !filter_name_is_writable(fd->extension);
}

gchar *FileData::file_data_get_sidecar_path(FileData *fd, gboolean existing_only)
{
	gchar *sidecar_path = nullptr;
	GList *work;

	if (!file_data_can_write_sidecar(fd)) return nullptr;

	work = fd->parent ? fd->parent->sidecar_files : fd->sidecar_files;
	const auto basename_length = fd->extension - fd->path;
	g_autofree gchar *suffix = g_strconcat(options->metadata.sidecar_extended_name ? fd->extension : "", ".xmp", nullptr);
	while (work)
		{
		auto *sfd = static_cast<FileData *>(work->data);
		work = work->next;
		// Match the filename: a grouped sidecar's extension can be just ".xmp".
		// Each image owns its extended-name sidecar, regardless of the group leader.
		if (strncmp(sfd->path, fd->path, basename_length) == 0 &&
		    g_ascii_strcasecmp(sfd->path + basename_length, suffix) == 0)
			{
			sidecar_path = g_strdup(sfd->path);
			break;
			}
		}

	if (!existing_only && !sidecar_path)
		{
		if (options->metadata.sidecar_extended_name)
			{
			sidecar_path = g_strconcat(fd->path, ".xmp", NULL);
			}
		else
			{
			g_autofree gchar *base = g_strndup(fd->path, fd->extension - fd->path);
			sidecar_path = g_strconcat(base, ".xmp", NULL);
			}
		}

	return sidecar_path;
}

/*
 * marks and orientation
 */

static FileData::GetMarkFunc file_data_get_mark_func[FILEDATA_MARKS_SIZE];
static FileData::SetMarkFunc file_data_set_mark_func[FILEDATA_MARKS_SIZE];
static gpointer file_data_mark_func_data[FILEDATA_MARKS_SIZE];
static GDestroyNotify file_data_destroy_mark_func[FILEDATA_MARKS_SIZE];

gboolean FileData::file_data_get_mark(FileData *fd, gint n)
{
	gboolean valid = (fd->valid_marks & (1 << n));

	if (file_data_get_mark_func[n] && !valid)
		{
		guint old = fd->marks;
		gboolean value = (file_data_get_mark_func[n])(fd, n, file_data_mark_func_data[n]);

		if (!value != !(fd->marks & (1 << n)))
			{
			fd->marks = fd->marks ^ (1 << n);
			}

		fd->valid_marks |= (1 << n);
		if (old && !fd->marks) /* keep files with non-zero marks in memory */
			{
			::file_data_unref(fd);
			}
		else if (!old && fd->marks)
			{
			::file_data_ref(fd);
			}
		}

	return !!(fd->marks & (1 << n));
}

guint FileData::file_data_get_marks(FileData *fd)
{
	gint i;
	for (i = 0; i < FILEDATA_MARKS_SIZE; i++) file_data_get_mark(fd, i);
	return fd->marks;
}

void FileData::file_data_set_mark(FileData *fd, gint n, gboolean value)
{
	guint old;
	if (!value == !file_data_get_mark(fd, n)) return;

	if (file_data_set_mark_func[n])
		{
		(file_data_set_mark_func[n])(fd, n, value, file_data_mark_func_data[n]);
		}

	old = fd->marks;

	fd->marks = fd->marks ^ (1 << n);

	if (old && !fd->marks) /* keep files with non-zero marks in memory */
		{
		::file_data_unref(fd);
		}
	else if (!old && fd->marks)
		{
		::file_data_ref(fd);
		}

	file_data_increment_version(fd);
	file_data_send_notification(fd, NOTIFY_MARKS);
}

gboolean FileData::file_data_filter_marks(FileData *fd, guint filter)
{
	gint i;
	for (i = 0; i < FILEDATA_MARKS_SIZE; i++) if (filter & (1 << i)) file_data_get_mark(fd, i);
	return ((fd->marks & filter) == filter);
}

GList *FileData::file_data_filter_marks_list(GList *list, guint filter)
{
	GList *work;

	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		GList *link = work;
		work = work->next;

		if (!::file_data_filter_marks(fd, filter))
			{
			list = g_list_remove_link(list, link);
			::file_data_unref(fd);
			g_list_free(link);
			}
		}

	return list;
}

gboolean FileData::file_data_mark_to_selection(FileData *fd, gint mark, MarkToSelectionMode mode, gboolean selected)
{
	gint n = mark - 1;
	gboolean mark_val = file_data_get_mark(fd, n);

	switch (mode)
		{
		case MTS_MODE_MINUS: return !mark_val && selected;
		case MTS_MODE_SET: return mark_val;
		case MTS_MODE_OR: return mark_val || selected;
		case MTS_MODE_AND: return mark_val && selected;
		}

	return selected; // arbitrary value, we shouldn't get here
}

void FileData::file_data_selection_to_mark(FileData *fd, gint mark, SelectionToMarkMode mode)
{
	gint n = mark - 1;

	switch (mode)
		{
		case STM_MODE_RESET: file_data_set_mark(fd, n, FALSE); break;
		case STM_MODE_SET: file_data_set_mark(fd, n, TRUE); break;
		case STM_MODE_TOGGLE: file_data_set_mark(fd, n, !file_data_get_mark(fd, n)); break;
		}
}

gboolean FileData::file_data_filter_file_filter(FileData *fd, const GRegex *filter)
{
	return g_regex_match(filter, fd->name, static_cast<GRegexMatchFlags>(0), nullptr);
}

GList *FileData::file_data_filter_file_filter_list(GList *list, const GRegex *filter)
{
	GList *work;

	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		GList *link = work;
		work = work->next;

		if (!::file_data_filter_file_filter(fd, filter))
			{
			list = g_list_remove_link(list, link);
			::file_data_unref(fd);
			g_list_free(link);
			}
		}

	return list;
}

static gboolean file_data_filter_class(FileData *fd, guint filter)
{
	gint i;

	for (i = 0; i < FILE_FORMAT_CLASSES; i++)
		{
		if (filter & (1 << i))
			{
			if (static_cast<FileFormatClass>(i) == filter_file_get_class(fd->path))
				{
				return TRUE;
				}
			}
		}

	return FALSE;
}

static gboolean file_data_filter_rating(FileData *fd, guint filter)
{
	if (filter != 0)
		{
		gint rating = static_cast<gint>(filter_file_get_rating(fd));

		gint idx = rating + 1;

		return (filter & (1U << idx)) != 0;
		}

	/* Filter disabled - show all files */
	return TRUE;
}

GList *FileData::file_data_filter_class_list(GList *list, guint filter)
{
	GList *work;

	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		GList *link = work;
		work = work->next;

		if (!file_data_filter_class(fd, filter))
			{
			list = g_list_remove_link(list, link);
			::file_data_unref(fd);
			g_list_free(link);
			}
		}

	return list;
}

GList *FileData::file_data_filter_rating_list(GList *list, guint filter)
{
	GList *work;

	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		GList *link = work;
		work = work->next;

		if (!file_data_filter_rating(fd, filter))
			{
			list = g_list_remove_link(list, link);
			::file_data_unref(fd);
			g_list_free(link);
			}
		}

	return list;
}

static void file_data_notify_mark_func(gpointer, gpointer value, gpointer)
{
	auto fd = static_cast<FileData *>(value);
	file_data_increment_version(fd);
	file_data_send_notification(fd, NOTIFY_MARKS);
}

gboolean FileData::file_data_register_mark_func(gint n, GetMarkFunc get_mark_func, SetMarkFunc set_mark_func, gpointer data, GDestroyNotify notify)
{
	if (n < 0 || n >= FILEDATA_MARKS_SIZE) return FALSE;

	if (file_data_destroy_mark_func[n]) (file_data_destroy_mark_func[n])(file_data_mark_func_data[n]);

	file_data_get_mark_func[n] = get_mark_func;
	file_data_set_mark_func[n] = set_mark_func;
	file_data_mark_func_data[n] = data;
	file_data_destroy_mark_func[n] = notify;

	FileDataContext *context = FileData::DefaultFileDataContext();
	if (get_mark_func)
		{
		/* this effectively changes all known files */
		g_hash_table_foreach(context->file_data_pool, file_data_notify_mark_func, nullptr);
		}

	return TRUE;
}

void FileData::file_data_get_registered_mark_func(gint n, GetMarkFunc *get_mark_func, SetMarkFunc *set_mark_func, gpointer *data)
{
	if (get_mark_func) *get_mark_func = file_data_get_mark_func[n];
	if (set_mark_func) *set_mark_func = file_data_set_mark_func[n];
	if (data) *data = file_data_mark_func_data[n];
}


/*
 * file_data    - operates on the given fd
 * file_data_sc - operates on the given fd + sidecars - all fds linked via fd->sidecar_files or fd->parent
 */


/* return list of sidecar file extensions in a string */
gchar *FileData::file_data_sc_list_to_string(FileData *fd)
{
	GList *work;
	GString *result = g_string_new("");

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);

		result = g_string_append(result, "+ ");
		result = g_string_append(result, sfd->extension);
		work = work->next;
		if (work) result = g_string_append_c(result, ' ');
		}

	return g_string_free(result, FALSE);
}



/*
 * add FileDataChangeInfo for the given operation
 * uses file_data_add_change_info
 *
 * fails if the fd->change already exists - change operations can't run in parallel
 * fd->change_info works as a lock
 *
 * dest can be NULL - in this case the current name is used for now, it will
 * be changed later
 */

/*
   FileDataChangeInfo types:
   COPY
   MOVE   - path is changed, name may be changed too
   RENAME - path remains unchanged, name is changed
            extension should remain (FIXME should we allow editing extension? it will make problems with grouping)
	    sidecar names are changed too, extensions are not changed
   DELETE
   UPDATE - file size, date or grouping has been changed
*/

gboolean FileData::file_data_add_ci(FileData *fd, FileDataChangeType type, const gchar *src, const gchar *dest)
{
	FileDataChangeInfo *fdci;

	if (fd->change) return FALSE;

	fdci = g_new0(FileDataChangeInfo, 1);

	fdci->type = type;

	if (src)
		fdci->source = g_strdup(src);
	else
		fdci->source = g_strdup(fd->path);

	if (dest)
		fdci->dest = g_strdup(dest);

	fd->change = fdci;

	return TRUE;
}

void FileData::planned_change_remove()
{
        // Avoids potentially having the class destructed out from under us.
        FileDataRef this_ref(this);

	if (g_hash_table_size(context->planned_change_map) != 0 &&
	    (change->type == FILEDATA_CHANGE_MOVE || change->type == FILEDATA_CHANGE_RENAME))
		{
		if (g_hash_table_lookup(context->planned_change_map, change->dest) == this)
			{
			DEBUG_LOG(DebugCategory::FILES, 3, "planned change: removing %s -> %s", change->dest, path); // NOTRANSLATE: Diagnostic message.
			g_hash_table_remove(context->planned_change_map, change->dest);
			::file_data_unref(this);
			if (g_hash_table_size(context->planned_change_map) == 0)
				{
				DEBUG_LOG(DebugCategory::FILES, 3, "planned change: empty"); // NOTRANSLATE: Diagnostic message.
				}
			}
		}
}


void FileData::file_data_free_ci(FileData *fd)
{
	FileDataChangeInfo *fdci = fd->change;

	if (!fdci) return;

	fd->planned_change_remove();

	if (fdci->regroup_when_finished) file_data_disable_grouping(fd, FALSE);

	g_free(fdci->source);
	g_free(fdci->dest);

	g_free(fdci);

	fd->change = nullptr;
}

void FileData::file_data_set_regroup_when_finished(FileData *fd, gboolean enable)
{
	FileDataChangeInfo *fdci = fd->change;
	if (!fdci) return;
	fdci->regroup_when_finished = enable;
}

static gboolean file_data_sc_add_ci(FileData *fd, FileDataChangeType type)
{
	GList *work;

	if (fd->parent) fd = fd->parent;

	if (fd->change) return FALSE;

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);

		if (sfd->change) return FALSE;
		work = work->next;
		}

	file_data_add_ci(fd, type, nullptr, nullptr);

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);

		file_data_add_ci(sfd, type, nullptr, nullptr);
		work = work->next;
		}

	return TRUE;
}

static gboolean file_data_sc_check_ci(FileData *fd, FileDataChangeType type)
{
	GList *work;

	if (fd->parent) fd = fd->parent;

	if (!fd->change || fd->change->type != type) return FALSE;

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);

		if (!sfd->change || sfd->change->type != type) return FALSE;
		work = work->next;
		}

	return TRUE;
}


gboolean FileData::file_data_sc_add_ci_copy(FileData *fd, const gchar *dest_path)
{
	if (!file_data_sc_add_ci(fd, FILEDATA_CHANGE_COPY)) return FALSE;
	file_data_sc_update_ci_copy(fd, dest_path);
	return TRUE;
}

gboolean FileData::file_data_sc_add_ci_move(FileData *fd, const gchar *dest_path)
{
	if (!file_data_sc_add_ci(fd, FILEDATA_CHANGE_MOVE)) return FALSE;
	file_data_sc_update_ci_move(fd, dest_path);
	return TRUE;
}

gboolean FileData::file_data_sc_add_ci_rename(FileData *fd, const gchar *dest_path)
{
	if (!file_data_sc_add_ci(fd, FILEDATA_CHANGE_RENAME)) return FALSE;
	file_data_sc_update_ci_rename(fd, dest_path);
	return TRUE;
}

gboolean FileData::file_data_sc_add_ci_delete(FileData *fd)
{
	return file_data_sc_add_ci(fd, FILEDATA_CHANGE_DELETE);
}

gboolean FileData::file_data_sc_add_ci_unspecified(FileData *fd, const gchar *dest_path)
{
	if (!file_data_sc_add_ci(fd, FILEDATA_CHANGE_UNSPECIFIED)) return FALSE;
	file_data_sc_update_ci_unspecified(fd, dest_path);
	return TRUE;
}

gboolean FileData::file_data_add_ci_write_metadata(FileData *fd)
{
	return file_data_add_ci(fd, FILEDATA_CHANGE_WRITE_METADATA, nullptr, nullptr);
}

void FileData::file_data_sc_free_ci(FileData *fd)
{
	GList *work;

	if (fd->parent) fd = fd->parent;

	file_data_free_ci(fd);

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);

		file_data_free_ci(sfd);
		work = work->next;
		}
}

gboolean FileData::file_data_sc_add_ci_delete_list(GList *fd_list)
{
	GList *work;
	gboolean ret = TRUE;

	work = fd_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		if (!::file_data_sc_add_ci_delete(fd)) ret = FALSE;
		work = work->next;
		}

	return ret;
}

static void file_data_sc_revert_ci_list(GList *fd_list)
{
	GList *work;

	work = fd_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		file_data_sc_free_ci(fd);
		work = work->prev;
		}
}

static gboolean file_data_sc_add_ci_list_call_func(GList *fd_list, const gchar *dest, gboolean (*func)(FileData *, const gchar *))
{
	GList *work;

	work = fd_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		if (!func(fd, dest))
			{
			file_data_sc_revert_ci_list(work->prev);
			return FALSE;
			}
		work = work->next;
		}

	return TRUE;
}

gboolean FileData::file_data_sc_add_ci_copy_list(GList *fd_list, const gchar *dest)
{
	return file_data_sc_add_ci_list_call_func(fd_list, dest, ::file_data_sc_add_ci_copy);
}

gboolean FileData::file_data_sc_add_ci_move_list(GList *fd_list, const gchar *dest)
{
	return file_data_sc_add_ci_list_call_func(fd_list, dest, ::file_data_sc_add_ci_move);
}

gboolean FileData::file_data_sc_add_ci_rename_list(GList *fd_list, const gchar *dest)
{
	return file_data_sc_add_ci_list_call_func(fd_list, dest, ::file_data_sc_add_ci_rename);
}

gboolean FileData::file_data_sc_add_ci_unspecified_list(GList *fd_list, const gchar *dest)
{
	return file_data_sc_add_ci_list_call_func(fd_list, dest, ::file_data_sc_add_ci_unspecified);
}

gboolean FileData::file_data_add_ci_write_metadata_list(GList *fd_list)
{
	GList *work;
	gboolean ret = TRUE;

	work = fd_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		if (!::file_data_add_ci_write_metadata(fd)) ret = FALSE;
		work = work->next;
		}

	return ret;
}

void FileData::file_data_free_ci_list(GList *fd_list)
{
	GList *work;

	work = fd_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		::file_data_free_ci(fd);
		work = work->next;
		}
}

void FileData::file_data_sc_free_ci_list(GList *fd_list)
{
	GList *work;

	work = fd_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		::file_data_sc_free_ci(fd);
		work = work->next;
		}
}

/*
 * update existing fd->change, it will be used from dialog callbacks for interactive editing
 * fails if fd->change does not exist or the change type does not match
 */

void FileData::update_planned_change_hash(const gchar *old_path, gchar *new_path)
{
        // Avoids potentially having the class destructed out from under us.
        FileDataRef this_ref(this);

	FileDataChangeType type = change->type;

	if (type == FILEDATA_CHANGE_MOVE || type == FILEDATA_CHANGE_RENAME)
		{
		FileData *ofd;

		if (old_path && g_hash_table_lookup(context->planned_change_map, old_path) == this)
			{
			DEBUG_LOG(DebugCategory::FILES, 3, "planned change: removing %s -> %s", old_path, path); // NOTRANSLATE: Diagnostic message.
			g_hash_table_remove(context->planned_change_map, old_path);
			::file_data_unref(this);
			}

		ofd = static_cast<FileData *>(g_hash_table_lookup(context->planned_change_map, new_path));
		if (ofd != this)
			{
			if (ofd)
				{
				DEBUG_LOG(DebugCategory::FILES, 3, "planned change: replacing %s -> %s", new_path, ofd->path); // NOTRANSLATE: Diagnostic message.
				g_hash_table_remove(context->planned_change_map, new_path);
				::file_data_unref(ofd);
				}

			DEBUG_LOG(DebugCategory::FILES, 3, "planned change: inserting %s -> %s", new_path, path); // NOTRANSLATE: Diagnostic message.
			::file_data_ref(this);
			g_hash_table_insert(context->planned_change_map, new_path, this);
			}
		}
}

void FileData::file_data_update_ci_dest(FileData *fd, const gchar *dest_path)
{
	g_autofree gchar *old_path = fd->change->dest;

	fd->change->dest = g_strdup(dest_path);
	fd->update_planned_change_hash(old_path, fd->change->dest);
}

void FileData::file_data_update_ci_dest_preserve_ext(FileData *fd, const gchar *dest_path)
{
	const gchar *extension = registered_extension_from_path(fd->change->source);
	g_autofree gchar *base = remove_extension_from_path(dest_path);
	g_autofree gchar *old_path = fd->change->dest;

	fd->change->dest = g_strconcat(base, fd->extended_extension ? fd->extended_extension : extension, NULL);
	fd->update_planned_change_hash(old_path, fd->change->dest);
}

void FileData::file_data_sc_update_ci(FileData *fd, const gchar *dest_path)
{
	GList *work;
	g_autofree gchar *dest_path_full = nullptr;

	if (fd->parent) fd = fd->parent;

	if (!dest_path)
		{
		dest_path = fd->path;
		}
	else if (!strchr(dest_path, G_DIR_SEPARATOR)) /* we got only filename, not a full path */
		{
		g_autofree gchar *dir = remove_level_from_path(fd->path);

		dest_path_full = g_build_filename(dir, dest_path, NULL);
		dest_path = dest_path_full;
		}
	else if (fd->change->type != FILEDATA_CHANGE_RENAME && isdir(dest_path)) /* rename should not move files between directories */
		{
		dest_path_full = g_build_filename(dest_path, fd->name, NULL);
		dest_path = dest_path_full;
		}

	file_data_update_ci_dest(fd, dest_path);

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);

		file_data_update_ci_dest_preserve_ext(sfd, dest_path);
		work = work->next;
		}
}

gboolean FileData::file_data_sc_check_update_ci(FileData *fd, const gchar *dest_path, FileDataChangeType type)
{
	if (!file_data_sc_check_ci(fd, type)) return FALSE;
	file_data_sc_update_ci(fd, dest_path);
	return TRUE;
}

gboolean FileData::file_data_sc_update_ci_copy(FileData *fd, const gchar *dest_path)
{
	return file_data_sc_check_update_ci(fd, dest_path, FILEDATA_CHANGE_COPY);
}

gboolean FileData::file_data_sc_update_ci_move(FileData *fd, const gchar *dest_path)
{
	return file_data_sc_check_update_ci(fd, dest_path, FILEDATA_CHANGE_MOVE);
}

gboolean FileData::file_data_sc_update_ci_rename(FileData *fd, const gchar *dest_path)
{
	return file_data_sc_check_update_ci(fd, dest_path, FILEDATA_CHANGE_RENAME);
}

gboolean FileData::file_data_sc_update_ci_unspecified(FileData *fd, const gchar *dest_path)
{
	return file_data_sc_check_update_ci(fd, dest_path, FILEDATA_CHANGE_UNSPECIFIED);
}

static gboolean file_data_sc_update_ci_list_call_func(GList *fd_list,
						      const gchar *dest,
						      gboolean (*func)(FileData *, const gchar *))
{
	GList *work;
	gboolean ret = TRUE;

	work = fd_list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		if (!func(fd, dest)) ret = FALSE;
		work = work->next;
		}

	return ret;
}

gboolean FileData::file_data_sc_update_ci_move_list(GList *fd_list, const gchar *dest)
{
	return file_data_sc_update_ci_list_call_func(fd_list, dest, ::file_data_sc_update_ci_move);
}

gboolean FileData::file_data_sc_update_ci_copy_list(GList *fd_list, const gchar *dest)
{
	return file_data_sc_update_ci_list_call_func(fd_list, dest, ::file_data_sc_update_ci_copy);
}

gboolean FileData::file_data_sc_update_ci_unspecified_list(GList *fd_list, const gchar *dest)
{
	return file_data_sc_update_ci_list_call_func(fd_list, dest, ::file_data_sc_update_ci_unspecified);
}


/*
 * verify source and dest paths - dest image exists, etc.
 * it should detect all possible problems with the planned operation
 */

/**
 * @brief Determine if file is readable, do not follow symlinks
 * @param path 
 * 
 * 
 */
static gboolean file_is_readable_no_follow(const gchar *path)
{
	gboolean readable = FALSE;
	GStatBuf statbuf;

	if (g_lstat(path, &statbuf) != 0)
		{
		log_printf("g_lstat failed: %s\n", strerror(errno));

		return readable;
		}

	if (S_IRUSR & statbuf.st_mode)
		{
		readable = TRUE;
		}

	return readable;
}

/**
 * @brief Determine if file is writable, do not follow symlinks
 * @param path 
 * 
 * 
 */
static gboolean file_is_writable_no_follow(const gchar *path)
{
	gboolean writable = FALSE;
	GStatBuf statbuf;

	if (g_lstat(path, &statbuf) != 0)
		{
		log_printf("g_lstat failed: %s\n", strerror(errno));

		return writable;
		}

	if (S_IWUSR & statbuf.st_mode)
		{
		writable = TRUE;
		}

	return writable;
}

gint FileData::file_data_verify_ci(FileData *fd, GList *list)
{
	gint ret = CHANGE_OK;

	if (!fd->change)
		{
		DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: no change info: %s", fd->path); // NOTRANSLATE: Diagnostic message.
		return ret;
		}

	const bool operates_on_link = fd->change->type == FILEDATA_CHANGE_DELETE ||
	                              fd->change->type == FILEDATA_CHANGE_MOVE ||
	                              fd->change->type == FILEDATA_CHANGE_RENAME ||
	                              fd->change->type == FILEDATA_CHANGE_COPY;
	if (!isname(fd->path) && !(operates_on_link && islink(fd->path)))
		{
		/* this probably should not happen */
		ret |= CHANGE_NO_SRC;
		DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: file does not exist: %s", fd->path); // NOTRANSLATE: Diagnostic message.
		return ret;
		}

	g_autofree gchar *dir = remove_level_from_path(fd->path);

	if (fd->change->type != FILEDATA_CHANGE_DELETE &&
	    fd->change->type != FILEDATA_CHANGE_MOVE && /* the unsaved metadata should survive move and rename operations */
	    fd->change->type != FILEDATA_CHANGE_RENAME &&
	    fd->change->type != FILEDATA_CHANGE_WRITE_METADATA &&
	    fd->modified_xmp)
		{
		ret |= CHANGE_WARN_UNSAVED_META;
		DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: unsaved metadata: %s", fd->path); // NOTRANSLATE: Diagnostic message.
		}

	if (fd->change->type != FILEDATA_CHANGE_DELETE &&
	    fd->change->type != FILEDATA_CHANGE_WRITE_METADATA &&
		 !file_is_readable_no_follow(fd->path))
		{
		ret |= CHANGE_NO_READ_PERM;
		DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: no read permission: %s", fd->path); // NOTRANSLATE: Diagnostic message.
		}
	else if ((fd->change->type == FILEDATA_CHANGE_DELETE || fd->change->type == FILEDATA_CHANGE_MOVE) &&
	    	 !access_file(dir, W_OK))
		{
		ret |= CHANGE_NO_WRITE_PERM_DIR;
		DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: source dir is readonly: %s", fd->path); // NOTRANSLATE: Diagnostic message.
		}
	else if (fd->change->type != FILEDATA_CHANGE_COPY &&
		 fd->change->type != FILEDATA_CHANGE_UNSPECIFIED &&
		 fd->change->type != FILEDATA_CHANGE_WRITE_METADATA &&
		 !file_is_writable_no_follow(fd->path))
		{
		ret |= CHANGE_WARN_NO_WRITE_PERM;
		DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: no write permission: %s", fd->path); // NOTRANSLATE: Diagnostic message.
		}
	/* WRITE_METADATA is special because it can be configured to silently write to ~/.geeqie/...
	   - that means that there are no hard errors and warnings can be disabled
	   - the destination is determined during the check
	*/
	else if (fd->change->type == FILEDATA_CHANGE_WRITE_METADATA)
		{
		/* determine destination file */
		gboolean have_dest = FALSE;

		if (options->metadata.save_in_image_file)
			{
			if (file_data_can_write_directly(fd))
				{
				/* we can write the file directly */
				if (access_file(fd->path, W_OK))
					{
					have_dest = TRUE;
					}
				else
					{
					if (options->metadata.warn_on_write_problems)
						{
						ret |= CHANGE_WARN_NO_WRITE_PERM;
						DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: file is not writable: %s", fd->path); // NOTRANSLATE: Diagnostic message.
						}
					}
				}
			else if (file_data_can_write_sidecar(fd))
				{
				/* we can write sidecar */
				g_autofree gchar *sidecar = file_data_get_sidecar_path(fd, FALSE);
				if (access_file(sidecar, W_OK) || (!isname(sidecar) && access_file(dir, W_OK)))
					{
					file_data_update_ci_dest(fd, sidecar);
					have_dest = TRUE;
					}
				else
					{
					if (options->metadata.warn_on_write_problems)
						{
						ret |= CHANGE_WARN_NO_WRITE_PERM;
						DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: file is not writable: %s", sidecar); // NOTRANSLATE: Diagnostic message.
						}
					}
				}
			}

		if (!have_dest)
			{
			/* write private metadata file under ~/.geeqie */

			/* If an existing metadata file exists, we will try writing to
			 * it's location regardless of the user's preference.
			 */
			g_autofree gchar *metadata_path = nullptr;
#if HAVE_EXIV2
			/* but ignore XMP if we are not able to write it */
			metadata_path = cache_find_location(CacheType::XMP_METADATA, fd->path);
#endif
			if (!metadata_path) metadata_path = cache_find_location(CacheType::METADATA, fd->path);

			if (metadata_path && !access_file(metadata_path, W_OK))
				{
				g_free(metadata_path);
				metadata_path = nullptr;
				}

			g_autofree gchar *dest_dir = nullptr;
			if (!metadata_path)
				{
				dest_dir = cache_create_location(CacheType::METADATA, fd->path);
				if (dest_dir)
					{
					g_autofree gchar *filename = g_strconcat(fd->name, options->metadata.save_legacy_format ? GQ_CACHE_EXT_METADATA : GQ_CACHE_EXT_XMP_METADATA, NULL);

					metadata_path = g_build_filename(dest_dir, filename, NULL);
					}
				}
			if (access_file(metadata_path, W_OK) || (!isname(metadata_path) && access_file(dest_dir, W_OK)))
				{
				file_data_update_ci_dest(fd, metadata_path);
				}
			else
				{
				ret |= CHANGE_NO_WRITE_PERM_DEST;
				DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: file is not writable: %s", metadata_path); // NOTRANSLATE: Diagnostic message.
				}
			}
		}

	// Ordinary plugins have no known output path; their default destination is the source.
	if (fd->change->dest && fd->change->type != FILEDATA_CHANGE_WRITE_METADATA &&
	    (fd->change->type != FILEDATA_CHANGE_UNSPECIFIED ||
	     strcmp(fd->path, fd->change->dest) != 0))
		{
		gboolean same;

		same = (strcmp(fd->path, fd->change->dest) == 0);

		if (!same)
			{
			const gchar *dest_ext = registered_extension_from_path(fd->change->dest);
			if (!dest_ext) dest_ext = "";
			if (!options->file_filter.disable_file_extension_checks)
				{
				if (g_ascii_strcasecmp(fd->extension, dest_ext) != 0)
					{
					ret |= CHANGE_WARN_CHANGED_EXT;
					DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: source and destination have different extensions: %s -> %s", fd->path, fd->change->dest); // NOTRANSLATE: Diagnostic message.
					}
				}
			}
		else
			{
			if (fd->change->type != FILEDATA_CHANGE_UNSPECIFIED) /** @FIXME this is now needed for running editors */
		   		{
				ret |= CHANGE_WARN_SAME;
				DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: source and destination are the same: %s -> %s", fd->path, fd->change->dest); // NOTRANSLATE: Diagnostic message.
				}
			}

		g_autofree gchar *dest_dir = remove_level_from_path(fd->change->dest);
		if (!isdir(dest_dir))
			{
			ret |= CHANGE_NO_DEST_DIR;
			DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: destination dir does not exist: %s -> %s", fd->path, fd->change->dest); // NOTRANSLATE: Diagnostic message.
			}
		else if (!access_file(dest_dir, W_OK))
			{
			ret |= CHANGE_WARN_NO_WRITE_PERM_DEST_DIR;
			DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: destination dir is readonly: %s -> %s", fd->path, fd->change->dest); // NOTRANSLATE: Diagnostic message.
			}
		else if (!same)
			{
			if (isfile(fd->change->dest))
				{
				if (!access_file(fd->change->dest, W_OK))
					{
					ret |= CHANGE_NO_WRITE_PERM_DEST;
					DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: destination file exists and is readonly: %s -> %s", fd->path, fd->change->dest); // NOTRANSLATE: Diagnostic message.
					}
				else
					{
					ret |= CHANGE_WARN_DEST_EXISTS;
					DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: destination exists: %s -> %s", fd->path, fd->change->dest); // NOTRANSLATE: Diagnostic message.
					}
				}
			else if (isdir(fd->change->dest))
				{
				ret |= CHANGE_DEST_EXISTS;
				DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: destination exists: %s -> %s", fd->path, fd->change->dest); // NOTRANSLATE: Diagnostic message.
				}
			}
		}

	/* During a rename operation, check if another planned destination file has
	 * the same filename
	 */
	static const auto is_duplicate_dest = [](gconstpointer data, gconstpointer user_data)
	{
		const auto *fd1 = static_cast<const FileData *>(data);
		const auto *fd = static_cast<const FileData *>(user_data);

		return (fd1 != nullptr && fd != fd1) ? strcmp(fd->change->dest, fd1->change->dest) : 1;
	};
	if ((fd->change->type == FILEDATA_CHANGE_RENAME ||
	     fd->change->type == FILEDATA_CHANGE_COPY ||
	     fd->change->type == FILEDATA_CHANGE_MOVE) &&
	    g_list_find_custom(list, fd, is_duplicate_dest))
		{
		ret |= CHANGE_DUPLICATE_DEST;
		}

	fd->change->error = ret;
	if (ret == 0) DEBUG_LOG(DebugCategory::FILES, 3, "Change checked: OK: %s", fd->path); // NOTRANSLATE: Diagnostic message.

	return ret;
}


gint FileData::file_data_sc_verify_ci(FileData *fd, GList *list)
{
	GList *work;
	gint ret;

	ret = file_data_verify_ci(fd, list);

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);

		ret |= file_data_verify_ci(sfd, list);
		work = work->next;
		}

	return ret;
}

gchar *FileData::file_data_get_error_string(gint error)
{
	GString *result = g_string_new("");

	if (error & CHANGE_NO_SRC)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("file or directory does not exist"));
		}

	if (error & CHANGE_DEST_EXISTS)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("destination already exists"));
		}

	if (error & CHANGE_NO_WRITE_PERM_DEST)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("destination can't be overwritten"));
		}

	if (error & CHANGE_WARN_NO_WRITE_PERM_DEST_DIR)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("destination directory is not writable"));
		}

	if (error & CHANGE_NO_DEST_DIR)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("destination directory does not exist"));
		}

	if (error & CHANGE_NO_WRITE_PERM_DIR)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("source directory is not writable"));
		}

	if (error & CHANGE_NO_READ_PERM)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("no read permission"));
		}

	if (error & CHANGE_WARN_NO_WRITE_PERM)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("file is readonly"));
		}

	if (error & CHANGE_WARN_DEST_EXISTS)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("destination already exists and will be overwritten"));
		}

	if (error & CHANGE_WARN_SAME)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("source and destination are the same"));
		}

	if (error & CHANGE_WARN_CHANGED_EXT)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("source and destination have different extension"));
		}

	if (error & CHANGE_WARN_UNSAVED_META)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("there are unsaved metadata changes for the file"));
		}

	if (error & CHANGE_DUPLICATE_DEST)
		{
		if (result->len > 0) g_string_append(result, ", ");
		g_string_append(result, _("another destination file has the same filename"));
		}

	return g_string_free(result, FALSE);
}

gint FileData::file_data_verify_ci_list(GList *list, gchar **desc, gboolean with_sidecars)
{
	GList *work;
	gint all_errors = 0;
	gint common_errors = ~0;
	gint num;
	gint i;

	if (!list) return 0;

	num = g_list_length(list);
	g_autofree auto *errors = g_new(int, num);
	work = list;
	i = 0;
	while (work)
		{
		FileData *fd;
		gint error;

		fd = static_cast<FileData *>(work->data);
		work = work->next;

		error = with_sidecars ? ::file_data_sc_verify_ci(fd, list) : ::file_data_verify_ci(fd, list);
		all_errors |= error;
		common_errors &= error;

		errors[i] = error;

		i++;
		}

	if (desc && all_errors)
		{
		GList *work;
		GString *result = g_string_new("");

		if (common_errors)
			{
			g_autofree gchar *str = file_data_get_error_string(common_errors);
			g_string_append_printf(result, "%s\n", str);
			}

		work = list;
		i = 0;
		while (work)
			{
			FileData *fd;
			gint error;

			fd = static_cast<FileData *>(work->data);
			work = work->next;

			error = errors[i] & ~common_errors;

			if (error)
				{
				g_autofree gchar *str = file_data_get_error_string(error);
				g_string_append_printf(result, "%s: %s\n", fd->name, str);
				}
			i++;
			}
		*desc = g_string_free(result, FALSE);
		}

	return all_errors;
}


/*
 * perform the change described by FileFataChangeInfo
 * it is used for internal operations,
 * this function actually operates with files on the filesystem
 * it should implement safe delete
 */

static gboolean file_data_perform_move(FileData *fd)
{
	g_assert(!strcmp(fd->change->source, fd->path));
	return move_file(fd->change->source, fd->change->dest);
}

static gboolean file_data_perform_copy(FileData *fd)
{
	g_assert(!strcmp(fd->change->source, fd->path));
	return copy_file(fd->change->source, fd->change->dest);
}

static gboolean file_data_perform_delete(FileData *fd)
{
	if (options->file_ops.safe_delete_enable)
		return file_util_safe_unlink(fd->path);

	if (isdir(fd->path) && !islink(fd->path))
		{
		g_autofree gchar *path_fs = path_from_utf8(fd->path);
		g_autoptr(GFile) directory = g_file_new_for_path(path_fs);
		return rmdir_recursive(directory, nullptr, nullptr);
		}

	return unlink_file(fd->path);
}

gboolean FileData::file_data_perform_ci(FileData *fd)
{
	if (!fd->change)
		{
		return FALSE;
		}

	FileDataChangeType type = fd->change->type;

	switch (type)
		{
		case FILEDATA_CHANGE_MOVE:
			return file_data_perform_move(fd);
		case FILEDATA_CHANGE_COPY:
			return file_data_perform_copy(fd);
		case FILEDATA_CHANGE_RENAME:
			return file_data_perform_move(fd); /* the same as move */
		case FILEDATA_CHANGE_DELETE:
			return file_data_perform_delete(fd);
		case FILEDATA_CHANGE_WRITE_METADATA:
			return metadata_write_perform(fd);
		case FILEDATA_CHANGE_UNSPECIFIED:
			/* nothing to do here */
			break;
		}
	return TRUE;
}



gboolean FileData::file_data_sc_perform_ci(FileData *fd)
{
	GList *work;
	gboolean ret = TRUE;
	FileDataChangeType type = fd->change->type;

	if (!file_data_sc_check_ci(fd, type)) return FALSE;

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);

		if (!file_data_perform_ci(sfd)) ret = FALSE;
		work = work->next;
		}

	if (!file_data_perform_ci(fd)) ret = FALSE;

	return ret;
}

static void file_data_forget_deleted_marks(FileData *deleted, FileDataContext *context)
{
	const bool directory = S_ISDIR(deleted->mode);
	if (!directory)
		{
		if (deleted->marks)
			{
			deleted->marks = 0;
			::file_data_unref(deleted);
			}
		return;
		}
	const size_t length = strlen(deleted->path);
	g_autoptr(FileDataList) files = nullptr;
	GHashTableIter iter;
	gpointer value;
	g_hash_table_iter_init(&iter, context->file_data_pool);
	while (g_hash_table_iter_next(&iter, nullptr, &value))
		{
		auto *fd = static_cast<FileData *>(value);
		if (fd->marks && (fd == deleted || (g_str_has_prefix(fd->path, deleted->path) && fd->path[length] == G_DIR_SEPARATOR)))
			files = g_list_prepend(files, ::file_data_ref(fd));
		}
	for (GList *work = files; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		fd->marks = 0;
		::file_data_unref(fd); /* release the marked-file reference */
		}
}

/* Updates FileData structure according to FileDataChangeInfo. */
gboolean FileData::file_data_apply_ci(FileData *fd)
{
	FileDataRef keep_alive(fd);
	FileDataChangeType type = fd->change->type;

	if (type == FILEDATA_CHANGE_MOVE || type == FILEDATA_CHANGE_RENAME)
		{
		DEBUG_LOG(DebugCategory::FILES, 3, "planned change: applying %s -> %s", fd->change->dest, fd->path); // NOTRANSLATE: Diagnostic message.
		fd->planned_change_remove();

		if (g_hash_table_contains(fd->context->file_data_pool, fd->change->dest))
			{
			/* this change overwrites another file which is already known to other modules
			   renaming fd would create duplicate FileData structure
			   the best thing we can do is nothing
			*/
			/**  @FIXME maybe we could copy stuff like marks
			*/
			DEBUG_LOG(DebugCategory::FILES, 2, "can't rename fd, target exists %s -> %s", fd->change->dest, fd->path); // NOTRANSLATE: Diagnostic message.
			}
		else
			{
			fd->set_path(fd->change->dest);
			}
		}
	if (type == FILEDATA_CHANGE_DELETE) file_data_forget_deleted_marks(fd, fd->context);

	file_data_increment_version(fd);
	file_data_send_notification(fd, NOTIFY_CHANGE);

	return TRUE;
}

gboolean FileData::file_data_sc_apply_ci(FileData *fd)
{
	GList *work;
	FileDataChangeType type = fd->change->type;

	if (!file_data_sc_check_ci(fd, type)) return FALSE;

	work = fd->sidecar_files;
	while (work)
		{
		auto sfd = static_cast<FileData *>(work->data);

		file_data_apply_ci(sfd);
		work = work->next;
		}

	file_data_apply_ci(fd);

	return TRUE;
}

static gboolean file_data_list_contains_whole_group(GList *list, FileData *fd)
{
	GList *work;
	if (fd->parent) fd = fd->parent;
	if (!g_list_find(list, fd)) return FALSE;

	work = fd->sidecar_files;
	while (work)
		{
		if (!g_list_find(list, work->data)) return FALSE;
		work = work->next;
		}
	return TRUE;
}

GList *FileData::file_data_process_groups_in_selection(GList *list, gboolean ungroup, GList **ungrouped_list)
{
	GList *out = nullptr;
	GList *work = list;

	/* change partial groups to independent files */
	if (ungroup)
		{
		while (work)
			{
			auto fd = static_cast<FileData *>(work->data);
			work = work->next;

			if (!file_data_list_contains_whole_group(list, fd))
				{
				::file_data_disable_grouping(fd, TRUE);
				if (ungrouped_list)
					{
					*ungrouped_list = g_list_prepend(*ungrouped_list, ::file_data_ref(fd));
					}
				}
			}
		}

	/* remove sidecars from the list,
	   they can be still accessed via main_fd->sidecar_files */
	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;

		if (!fd->parent ||
		    (!ungroup && !file_data_list_contains_whole_group(list, fd)))
			{
			out = g_list_prepend(out, ::file_data_ref(fd));
			}
		}

	file_data_list_free(list);
	out = g_list_reverse(out);

	return out;
}





/*
 * notify other modules about the change described by FileDataChangeInfo
 */

/* might use file_maint_ functions for now, later it should be changed to a system of callbacks */
/** @FIXME do we need the ignore_list? It looks like a workaround for ineffective
   implementation in view-file-list.cc */


struct NotifyIdleData {
	FileData *fd;
	NotifyType type;
};


struct NotifyData {
	FileData::NotifyFunc func;
	gpointer data;
	NotifyPriority priority;
};

static GList *notify_func_list = nullptr;

static gint file_data_notify_sort(gconstpointer a, gconstpointer b)
{
	auto nda = static_cast<const NotifyData *>(a);
	auto ndb = static_cast<const NotifyData *>(b);

	if (nda->priority < ndb->priority) return -1;
	if (nda->priority > ndb->priority) return 1;
	return 0;
}

gboolean FileData::file_data_register_notify_func(NotifyFunc func, gpointer data, NotifyPriority priority)
{
	NotifyData *nd;
	GList *work = notify_func_list;

	while (work)
		{
		auto nd = static_cast<NotifyData *>(work->data);

		if (nd->func == func && nd->data == data)
			{
			g_warning("Notify func already registered"); // NOTRANSLATE: Diagnostic message.
			return FALSE;
			}
		work = work->next;
		}

	nd = g_new(NotifyData, 1);
	nd->func = func;
	nd->data = data;
	nd->priority = priority;

	notify_func_list = g_list_insert_sorted(notify_func_list, nd, file_data_notify_sort);
	DEBUG_LOG(DebugCategory::FILES, 4, "Notify func registered: %p", (void *)nd); // NOTRANSLATE: Diagnostic message.

	return TRUE;
}

gboolean FileData::file_data_unregister_notify_func(NotifyFunc func, gpointer data)
{
	GList *work = notify_func_list;

	while (work)
		{
		auto nd = static_cast<NotifyData *>(work->data);

		if (nd->func == func && nd->data == data)
			{
			notify_func_list = g_list_delete_link(notify_func_list, work);
			DEBUG_LOG(DebugCategory::FILES, 4, "Notify func unregistered: %p", (void *)nd); // NOTRANSLATE: Diagnostic message.
			g_free(nd);
			return TRUE;
			}
		work = work->next;
		}

	g_warning("Notify func not found"); // NOTRANSLATE: Diagnostic message.
	return FALSE;
}

void FileData::file_data_send_notification(FileData *fd, NotifyType type)
{
	GList *work = notify_func_list;

	while (work)
		{
		auto nd = static_cast<NotifyData *>(work->data);

		nd->func(fd, type, nd->data);
		work = work->next;
		}
}

static GHashTable *file_data_monitor_pool = nullptr;
static guint realtime_monitor_id = 0; /* event source id */

static void realtime_monitor_check_cb(gpointer key, gpointer, gpointer)
{
	auto fd = static_cast<FileData *>(key);

	file_data_check_changed_files(fd);

	DEBUG_LOG(DebugCategory::FILES, 3, "monitor %s", fd->path); // NOTRANSLATE: Diagnostic message.
}

static gboolean realtime_monitor_cb(gpointer)
{
	if (options->update_on_time_change)
		g_hash_table_foreach(file_data_monitor_pool, realtime_monitor_check_cb, nullptr);
	return G_SOURCE_CONTINUE;
}

gboolean FileData::file_data_register_real_time_monitor(FileData *fd)
{
	gint count;

	::file_data_ref(fd);

	if (!file_data_monitor_pool)
		file_data_monitor_pool = g_hash_table_new(g_direct_hash, g_direct_equal);

	count = GPOINTER_TO_INT(g_hash_table_lookup(file_data_monitor_pool, fd));

	DEBUG_LOG(DebugCategory::FILES, 3, "Register realtime %d %s", count, fd->path); // NOTRANSLATE: Diagnostic message.

	count++;
	g_hash_table_insert(file_data_monitor_pool, fd, GINT_TO_POINTER(count));

	if (!realtime_monitor_id)
		{
		realtime_monitor_id = g_timeout_add(5000, realtime_monitor_cb, nullptr);
		}

	return TRUE;
}

gboolean FileData::file_data_unregister_real_time_monitor(FileData *fd)
{
	gint count;

	g_assert(file_data_monitor_pool);

	count = GPOINTER_TO_INT(g_hash_table_lookup(file_data_monitor_pool, fd));

	DEBUG_LOG(DebugCategory::FILES, 3, "Unregister realtime %d %s", count, fd->path); // NOTRANSLATE: Diagnostic message.

	g_assert(count > 0);

	count--;

	if (count == 0)
		g_hash_table_remove(file_data_monitor_pool, fd);
	else
		g_hash_table_insert(file_data_monitor_pool, fd, GINT_TO_POINTER(count));

	::file_data_unref(fd);

	if (g_hash_table_size(file_data_monitor_pool) == 0)
		{
		g_clear_handle_id(&realtime_monitor_id, g_source_remove);
		return FALSE;
		}

	return TRUE;
}

/*
 *-----------------------------------------------------------------------------
 * Saving marks list, clearing marks
 * Uses file_data_pool
 *-----------------------------------------------------------------------------
 */

static void marks_get_files(gpointer, gpointer value, gpointer userdata)
{
	auto *fd = static_cast<FileData *>(value);
	auto *result = static_cast<GString *>(userdata);
	/* An unavailable path can belong to a disconnected drive. */
	if (fd->marks > 0) g_string_append_printf(result, "%s,%u\n", fd->path, fd->marks);
}

gboolean FileData::marks_list_load(const gchar *path)
{
#ifdef _WIN32
	std::ifstream input(std::filesystem::u8path(path));
	std::string record;
	if (!std::getline(input, record) || record.compare(0, 6, "#Marks") != 0) return FALSE;

#else
	g_autofree gchar *pathl = path_from_utf8(path);

	g_autoptr(FILE) f = fopen(pathl, "r");
	if (!f) return FALSE;

	gchar s_buf[1024];

	/* first line must start with Marks comment */
	if (!fgets(s_buf, sizeof(s_buf), f) ||
	    strncmp(s_buf, "#Marks", 6) != 0)
		{
		return FALSE;
		}

	g_autofree gchar *line = nullptr;
	size_t capacity = 0;
#endif
	for (;;)
		{
#ifdef _WIN32
		if (!std::getline(input, record)) break;
		auto *line = record.data();
#else
		if (getline(&line, &capacity, f) < 0) break;
#endif
		if (line[0] == '#') continue;
		g_strchomp(line);
		/* The final comma separates the mask; filenames can contain commas. */
		gchar *separator = strrchr(line, ',');
		if (!separator || separator == line) continue;
		*separator = '\0';
		gchar *end = nullptr;
		const guint64 value = g_ascii_strtoull(separator + 1, &end, 10);
		if (end == separator + 1 || *end || value == 0 || value >= (1U << FILEDATA_MARKS_SIZE)) continue;

		auto fd = FileData::new_no_grouping(line);
		if (!isfile(line))
			{
			/* Keep the normal marked-file reference, without invoking metadata
			 * callbacks for a file that cannot currently be read or written. */
			if (!fd->marks) ::file_data_ref(fd);
			fd->marks |= static_cast<guint>(value);
			continue;
			}
		for (gint n = 0; n < FILEDATA_MARKS_SIZE; n++)
			{
			if (value & (1U << n)) ::file_data_set_mark(fd, n, TRUE);
			}
		}

	return TRUE;
}

gboolean FileData::marks_list_save(gchar *path, gboolean save)
{
	g_autofree gchar *pathl = path_from_utf8(path);
	g_autoptr(GString) marks = g_string_new("#Marks lists\n");

	if (save)
		{
		FileDataContext *context = FileData::DefaultFileDataContext();
		g_hash_table_foreach(context->file_data_pool, marks_get_files, marks);
		}

	g_string_append(marks, "#end\n");

	return secure_save(pathl, marks->str, -1);
}

void FileData::marks_clear_all()
{
	FileDataContext *context = FileData::DefaultFileDataContext();
	/* Clearing the last mark can release an object from the pool. Hold a
	 * snapshot so the pool is not modified during hash table iteration. */
	g_autoptr(FileDataList) files = nullptr;
	GHashTableIter iter;
	gpointer value;
	g_hash_table_iter_init(&iter, context->file_data_pool);
	while (g_hash_table_iter_next(&iter, nullptr, &value))
		{
		files = g_list_prepend(files, ::file_data_ref(static_cast<FileData *>(value)));
		}
	for (GList *work = files; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		if (!isfile(fd->path))
			{
			if (fd->marks)
				{
				fd->marks = 0;
				::file_data_unref(fd);
				}
			continue;
			}
		for (gint n = 0; n < FILEDATA_MARKS_SIZE; n++)
			{
			if (fd->marks & (1U << n)) ::file_data_set_mark(fd, n, FALSE);
			}
		}
}

void FileData::file_data_set_page_num(FileData *fd, gint page_num)
{
	if (fd->page_total > 1 && page_num < 0)
		{
		fd->page_num = fd->page_total - 1;
		}
	else if (fd->page_total > 1 && page_num <= fd->page_total)
		{
		fd->page_num = page_num - 1;
		}
	else
		{
		fd->page_num = 0;
		}
	file_data_send_notification(fd, NOTIFY_REREAD);
}

void FileData::file_data_inc_page_num(FileData *fd)
{
	if (fd->page_total > 0 && fd->page_num < fd->page_total - 1)
		{
		fd->page_num = fd->page_num + 1;
		}
	else if (fd->page_total == 0)
		{
		fd->page_num = fd->page_num + 1;
		}
	file_data_send_notification(fd, NOTIFY_REREAD);
}

void FileData::file_data_dec_page_num(FileData *fd)
{
	if (fd->page_num > 0)
		{
		fd->page_num = fd->page_num - 1;
		}
	file_data_send_notification(fd, NOTIFY_REREAD);
}

void FileData::file_data_set_page_total(FileData *fd, gint page_total)
{
	fd->page_total = page_total;
}

bool FileData::supports_exif_orientation() const
{
	return (g_strcmp0(format_name, "heif") != 0)
	    && (g_strcmp0(format_name, "jxl") != 0);
}

// NOLINTEND(readability-convert-member-functions-to-static)

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
