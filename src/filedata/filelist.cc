/*
 * Copyright (C) 2024 The Geeqie Team
 *
 * Author: Omari Stephens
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
 *
 *
 * FileList functionality for FileData.
 *
 */


#include "filedata.h"

#include "debug-operation.h"

#include <dirent.h>
#include <sys/stat.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <utility>

#include <glib.h>

#include "cache.h"
#include "filefilter.h"
#include "main.h"
#include "options.h"
#include "thumb-standard.h"
#include "ui-fileops.h"


/*
 *-----------------------------------------------------------------------------
 * handling sidecars in filelist
 *-----------------------------------------------------------------------------
 */

namespace
{

bool file_data_is_metadata_sidecar(const FileData *fd)
{
	return g_ascii_strcasecmp(fd->extension, ".xmp") == 0 || g_ascii_strcasecmp(fd->extension, ".pp3") == 0 ||
	       g_ascii_strcasecmp(fd->extension, ".arp") == 0;
}

} // namespace

GList *FileData::FileList::group_sidecars(GList *list)
{
	auto *hash = file_data_basename_hash_new();
	for (bool metadata : {false, true})
		for (auto *work = list; work; work = work->next)
			{
			auto *fd = static_cast<FileData *>(work->data);
			if (fd->sidecar_priority && !fd->disable_grouping && file_data_is_metadata_sidecar(fd) == metadata)
				file_data_basename_hash_insert(hash, fd);
			}
	g_hash_table_foreach(hash, file_data_basename_hash_to_sidecars, nullptr);
	file_data_basename_hash_free(hash);
	return filter_out_sidecars(list);
}

GList *FileData::FileList::filter_out_sidecars(GList *flist)
{
	GList *work = flist;
	GList *flist_filtered = nullptr;

	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);

		work = work->next;
		if (fd->parent) /* remove fd's that are children */
			::file_data_unref(fd);
		else
			flist_filtered = g_list_prepend(flist_filtered, fd);
		}
	g_list_free(flist);

	return flist_filtered;
}

/*
 *-----------------------------------------------------------------------------
 * the main filelist function
 *-----------------------------------------------------------------------------
 */
/**
 * @brief File hidden status
 * @param filepath Full path to file
 * @returns
 *
 * Takes into account the contents of a .hidden file
 * unless the dot_prefix_hidden_files override is selected,
 * in which case only the file dot_prefix is checked.
 *
 * The Preferences/File Filters/Show Hidden Files Or Folders
 * option will ultimately determine if the file is displayed.
 */
gboolean FileData::FileList::is_hidden_file(const gchar *filepath)
{
	GFile *file;
	GFileInfo *info;
	gboolean res = FALSE;

	if (filepath == nullptr)
		{
		return FALSE;
		}

	if (options->file_filter.dot_prefix_hidden_files)
		{
		const gchar *base = strrchr(filepath, G_DIR_SEPARATOR);
		base = base ? base + 1 : filepath;

		if (base[0] != '.')
			{
			return FALSE;
			}

		if (base[1] == '\0' || (base[1] == '.' && base[2] == '\0'))
			{
			return FALSE;
			}

		return TRUE;
		}

	file = g_file_new_for_path(filepath);
	info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN, G_FILE_QUERY_INFO_NONE, nullptr, nullptr);

	if (info)
		{
		res = g_file_info_get_is_hidden(info);

		g_object_unref(info);
		}

	g_object_unref(file);

	return res;
}

gboolean FileData::FileList::read_list_real(const gchar *dir_path, GList **files, GList **dirs, gboolean follow_symlinks)
{
	[[maybe_unused]] DebugOperation operation{};
	DEBUG_OPERATION_START(operation, DebugCategory::FILES, 2, "Directory scan", "path=%s, all_files=%d, follow_symlinks=%d", dir_path, 0, follow_symlinks); // NOTRANSLATE: Diagnostic message.
	DIR *dp;
	struct dirent *dir;
	GList *dlist = nullptr;
	GList *flist = nullptr;
	GList *metadata_files = nullptr;
	gint (*stat_func)(const gchar *path, struct stat *buf);
	GHashTable *basename_hash = nullptr;

	g_assert(files || dirs);

	if (files) *files = nullptr;
	if (dirs) *dirs = nullptr;

	g_autofree gchar *pathl = path_from_utf8(dir_path);
	if (!pathl)
		{
		DEBUG_OPERATION_FINISH(operation, DebugOperationResult::FAILED, "path=%s, reason=path encoding conversion failed", dir_path); // NOTRANSLATE: Diagnostic message.
		return FALSE;
		}

	dp = opendir(pathl);
	if (dp == nullptr)
		{
		const int directory_errno = errno;
		DEBUG_OPERATION_FINISH(operation, DebugOperationResult::FAILED, "path=%s, reason=%s", dir_path, g_strerror(directory_errno)); // NOTRANSLATE: Diagnostic message.
		errno = directory_errno;
		return FALSE;
		}

	if (files) basename_hash = file_data_basename_hash_new();

#ifdef _WIN32
	stat_func = stat;
#else
	if (follow_symlinks)
		stat_func = stat;
	else
		stat_func = lstat;
#endif

	while ((dir = readdir(dp)) != nullptr)
		{
		const gchar *name = dir->d_name;
		g_autofree gchar *filepath = g_build_filename(pathl, name, NULL);

		if (!options->file_filter.show_hidden_files && is_hidden_file(filepath))
			{
			continue;
			}

		struct stat ent_sbuf;
#ifdef _WIN32
		if (!follow_symlinks && g_file_test(filepath, G_FILE_TEST_IS_SYMLINK)) continue;
#endif
		if (stat_func(filepath, &ent_sbuf) >= 0)
			{
			if (S_ISDIR(ent_sbuf.st_mode))
				{
				/* we ignore the .thumbnails dir for cleanliness */
				if (dirs &&
				    (name[0] != '.' || (name[1] != '\0' && (name[1] != '.' || name[2] != '\0'))) &&
				    strcmp(name, GQ_CACHE_LOCAL_THUMB) != 0 &&
				    strcmp(name, GQ_CACHE_LOCAL_METADATA) != 0 &&
				    strcmp(name, THUMB_FOLDER_LOCAL) != 0)
					{
					dlist = g_list_prepend(dlist, FileData::make_new_local(filepath, &ent_sbuf, TRUE).release());
					}
				}
			else
				{
				if (files && filter_name_exists(name))
					{
					FileData *fd = FileData::make_new_local(filepath, &ent_sbuf, FALSE).release();
					flist = g_list_prepend(flist, fd);
					if (fd->sidecar_priority && !fd->disable_grouping)
						{
						if (!file_data_is_metadata_sidecar(fd))
							file_data_basename_hash_insert(basename_hash, fd);
						else
							metadata_files = g_list_append(metadata_files, fd);
						}
					}
				}
			}
		else
			{
			if (errno == EOVERFLOW)
				{
				log_printf("stat(): EOVERFLOW, skip '%s'", filepath);
				}
			}
		}

	closedir(dp);

	if (metadata_files)
		{
		g_list_foreach(metadata_files,file_data_basename_hash_insert_cb,basename_hash);
		g_list_free(metadata_files);
		}

	if (dirs) *dirs = dlist;

	if (files)
		{
		g_hash_table_foreach(basename_hash, file_data_basename_hash_to_sidecars, nullptr);

		*files = filter_out_sidecars(flist);
		}
	if (basename_hash) file_data_basename_hash_free(basename_hash);

	DEBUG_OPERATION_FINISH(operation, DebugOperationResult::COMPLETED, "path=%s, files=%u, directories=%u", dir_path, files ? g_list_length(*files) : 0, dirs ? g_list_length(*dirs) : 0); // NOTRANSLATE: Diagnostic message.

	return TRUE;
}

gboolean FileData::FileList::read_list_real_all(const gchar *dir_path, GList **files, GList **dirs, gboolean follow_symlinks)
{
	[[maybe_unused]] DebugOperation operation{};
	DEBUG_OPERATION_START(operation, DebugCategory::FILES, 2, "Directory scan", "path=%s, all_files=%d, follow_symlinks=%d", dir_path, 1, follow_symlinks); // NOTRANSLATE: Diagnostic message.
	DIR *dp;
	struct dirent *dir;
	GList *dlist = nullptr;
	GList *flist = nullptr;
	GList *metadata_files = nullptr;
	gint (*stat_func)(const gchar *path, struct stat *buf);
	GHashTable *basename_hash = nullptr;

	g_assert(files || dirs);

	if (files) *files = nullptr;
	if (dirs) *dirs = nullptr;

	g_autofree gchar *pathl = path_from_utf8(dir_path);
	if (!pathl)
		{
		DEBUG_OPERATION_FINISH(operation, DebugOperationResult::FAILED, "path=%s, reason=path encoding conversion failed", dir_path); // NOTRANSLATE: Diagnostic message.
		return FALSE;
		}

	dp = opendir(pathl);
	if (dp == nullptr)
		{
		const int directory_errno = errno;
		DEBUG_OPERATION_FINISH(operation, DebugOperationResult::FAILED, "path=%s, reason=%s", dir_path, g_strerror(directory_errno)); // NOTRANSLATE: Diagnostic message.
		errno = directory_errno;
		return FALSE;
		}

	if (files) basename_hash = file_data_basename_hash_new();

#ifdef _WIN32
	stat_func = stat;
#else
	if (follow_symlinks)
		stat_func = stat;
	else
		stat_func = lstat;
#endif

	while ((dir = readdir(dp)) != nullptr)
		{
		const gchar *name = dir->d_name;
		g_autofree gchar *filepath = g_build_filename(pathl, name, NULL);

		// Don't filter hidden files - include all directories
		// Only skip . and .. directories
		if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0')))
			{
			continue;
			}

		struct stat ent_sbuf;
#ifdef _WIN32
		if (!follow_symlinks && g_file_test(filepath, G_FILE_TEST_IS_SYMLINK)) continue;
#endif
		if (stat_func(filepath, &ent_sbuf) >= 0)
			{
			if (S_ISDIR(ent_sbuf.st_mode))
				{
				/* we ignore the .thumbnails dir for cleanliness */
				if (dirs &&
				    strcmp(name, GQ_CACHE_LOCAL_THUMB) != 0 &&
				    strcmp(name, GQ_CACHE_LOCAL_METADATA) != 0 &&
				    strcmp(name, THUMB_FOLDER_LOCAL) != 0)
					{
					dlist = g_list_prepend(dlist, FileData::make_new_local(filepath, &ent_sbuf, TRUE).release());
					}
				}
			else
				{
				if (files && filter_name_exists(name))
					{
					FileData *fd = FileData::make_new_local(filepath, &ent_sbuf, FALSE).release();
					flist = g_list_prepend(flist, fd);
					if (fd->sidecar_priority && !fd->disable_grouping)
						{
						if (!file_data_is_metadata_sidecar(fd))
							file_data_basename_hash_insert(basename_hash, fd);
						else
							metadata_files = g_list_append(metadata_files, fd);
						}
					}
				}
			}
		else
			{
			if (errno == EOVERFLOW)
				{
				log_printf("stat(): EOVERFLOW, skip '%s'", filepath);
				}
			}
		}

	closedir(dp);

	if (metadata_files)
		{
		g_list_foreach(metadata_files,file_data_basename_hash_insert_cb,basename_hash);
		g_list_free(metadata_files);
		}

	if (dirs) *dirs = dlist;

	if (files)
		{
		g_hash_table_foreach(basename_hash, file_data_basename_hash_to_sidecars, nullptr);

		*files = filter_out_sidecars(flist);
		}
	if (basename_hash) file_data_basename_hash_free(basename_hash);

	DEBUG_OPERATION_FINISH(operation, DebugOperationResult::COMPLETED, "path=%s, files=%u, directories=%u", dir_path, files ? g_list_length(*files) : 0, dirs ? g_list_length(*dirs) : 0); // NOTRANSLATE: Diagnostic message.

	return TRUE;
}

/*
 *-----------------------------------------------------------------------------
 * filelist sorting
 *-----------------------------------------------------------------------------
 */


gint FileData::FileList::sort_compare_filedata(
	const FileData *fa, const FileData *fb, SortSettings *settings)
{
	gint ret;
	if (!settings->ascending)
		{
		std::swap(fa, fb);
		}

	switch (settings->method)
		{
		case SORT_NAME:
			break;
		case SORT_SIZE:
			if (fa->size < fb->size) return -1;
			if (fa->size > fb->size) return 1;
			/* fall back to name */
			break;
		case SORT_TIME:
			if (fa->date < fb->date) return -1;
			if (fa->date > fb->date) return 1;
			/* fall back to name */
			break;
		case SORT_CTIME:
			if (fa->cdate < fb->cdate) return -1;
			if (fa->cdate > fb->cdate) return 1;
			/* fall back to name */
			break;
		case SORT_EXIFTIME:
			if (fa->exifdate < fb->exifdate) return -1;
			if (fa->exifdate > fb->exifdate) return 1;
			/* fall back to name */
			break;
		case SORT_EXIFTIMEDIGITIZED:
			if (fa->exifdate_digitized < fb->exifdate_digitized) return -1;
			if (fa->exifdate_digitized > fb->exifdate_digitized) return 1;
			/* fall back to name */
			break;
		case SORT_MEDIA_TIME:
			if (fa->media_date < fb->media_date) return -1;
			if (fa->media_date > fb->media_date) return 1;
			/* fall back to name */
			break;
		case SORT_RATING:
			if (fa->rating < fb->rating) return -1;
			if (fa->rating > fb->rating) return 1;
			/* fall back to name */
			break;
		case SORT_CLASS:
			if (fa->format_class < fb->format_class) return -1;
			if (fa->format_class > fb->format_class) return 1;
			/* fall back to name */
			break;
		case SORT_NUMBER:
			if (settings->case_sensitive)
				{
				ret = strcmp(fa->collate_key_name_natural,
					     fb->collate_key_name_natural);
			} else {
				ret = strcmp(fa->collate_key_name_nocase_natural,
					     fb->collate_key_name_nocase_natural);
			}

			if (ret != 0) return ret;
			/* fall back to name */
			break;
		default:
			break;
		}

	if (settings->case_sensitive)
		ret = strcmp(fa->collate_key_name, fb->collate_key_name);
	else
		ret = strcmp(fa->collate_key_name_nocase, fb->collate_key_name_nocase);

	if (ret != 0) return ret;

	/* do not return 0 unless the files are really the same
	   file_data_pool ensures that original_path is unique
	*/
	return strcmp(fa->original_path, fb->original_path);
}

gint FileData::FileList::sort_compare_filedata_full(const FileData *fa, const FileData *fb, SortType method, gboolean ascending)
{
	SortSettings settings = {method, ascending, /*case_sensitive=*/TRUE};
	return sort_compare_filedata(fa, fb, &settings);
}

gint FileData::FileList::sort_file_cb(gconstpointer a, gconstpointer b, gpointer data)
{
	return FileData::FileList::sort_compare_filedata(
                static_cast<const FileData *>(a),
                static_cast<const FileData *>(b),
                static_cast<SortSettings *>(data));
}

GList *FileData::FileList::sort(GList *list, SortSettings settings)
{
	return g_list_sort_with_data(list, sort_file_cb, &settings);
}

gboolean FileData::FileList::read_list(FileData *dir_fd, GList **files, GList **dirs)
{
	return read_list_real(dir_fd->path, files, dirs, TRUE);
}

gboolean FileData::FileList::read_list_lstat(FileData *dir_fd, GList **files, GList **dirs)
{
	return read_list_real(dir_fd->path, files, dirs, FALSE);
}

gboolean FileData::FileList::read_list_lstat_all(FileData *dir_fd, GList **files, GList **dirs)
{
	return read_list_real_all(dir_fd->path, files, dirs, FALSE);
}

void FileData::FileList::free_list(GList *list)
{
	GList *work;

	work = list;
	while (work)
		{
		::file_data_unref((FileData *)work->data);
		work = work->next;
		}

	g_list_free(list);
}


GList *FileData::FileList::copy(GList *list)
{
	GList *new_list = nullptr;

	for (GList *work = list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);

		new_list = g_list_prepend(new_list, ::file_data_ref(fd));
		}

	return g_list_reverse(new_list);
}

GList *FileData::FileList::from_path_list(GList *list)
{
	GList *new_list = nullptr;
	GList *work;

	work = list;
	while (work)
		{
		gchar *path;

		path = static_cast<gchar *>(work->data);
		work = work->next;

		new_list = g_list_prepend(new_list, file_data_new_group(path));
		}

	return g_list_reverse(new_list);
}

GList *FileData::FileList::to_path_list(GList *list)
{
	GList *new_list = nullptr;
	GList *work;

	work = list;
	while (work)
		{
		FileData *fd;

		fd = static_cast<FileData *>(work->data);
		work = work->next;

		new_list = g_list_prepend(new_list, g_strdup(fd->path));
		}

	return g_list_reverse(new_list);
}

bool FileData::FileList::has_dir(GList *list)
{
	static const auto fd_path_is_dir = [](gconstpointer data, gconstpointer)
	{
		const auto *fd = static_cast<const FileData *>(data);
		return isdir(fd->path) ? 0 : 1;
	};

	return g_list_find_custom(list, nullptr, fd_path_is_dir) != nullptr;
}

GList *FileData::FileList::filter(GList *list, gboolean is_dir_list)
{
	GList *work;

	if (!is_dir_list && options->file_filter.disable && options->file_filter.show_hidden_files) return list;

	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		const gchar *name = fd->name;
		const gchar *filepath = fd->path;
		GList *link = work;
		work = work->next;

		if ((!options->file_filter.show_hidden_files && is_hidden_file(filepath)) ||
		    (!is_dir_list && !filter_name_exists(name)) ||
		    (is_dir_list && name[0] == '.' && (strcmp(name, GQ_CACHE_LOCAL_THUMB) == 0 ||
						       strcmp(name, GQ_CACHE_LOCAL_METADATA) == 0)) )
			{
			list = g_list_remove_link(list, link);
			::file_data_unref(fd);
			g_list_free(link);
			}
		}

	return list;
}

/*
 *-----------------------------------------------------------------------------
 * filelist recursive
 *-----------------------------------------------------------------------------
 */

gint FileData::FileList::sort_path_cb(gconstpointer a, gconstpointer b)
{
	return CASE_SORT(((FileData *)a)->path, ((FileData *)b)->path);
}

GList *FileData::FileList::sort_path(GList *list)
{
	return g_list_sort(list, sort_path_cb);
}

void FileData::FileList::recursive_append(GList **list, GList *dirs)
{
	GList *work;

	work = dirs;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		GList *f;
		GList *d;

		if (read_list(fd, &f, &d))
			{
			f = filter(f, FALSE);
			f = sort_path(f);
			*list = g_list_concat(*list, f);

			d = filter(d, TRUE);
			d = sort_path(d);
			recursive_append(list, d);
			free_list(d);
			}

		work = work->next;
		}
}

void FileData::FileList::recursive_append_full(GList **list, GList *dirs, SortSettings settings)
{
	GList *work;

	work = dirs;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		GList *f;
		GList *d;

		if (read_list(fd, &f, &d))
			{
			f = filter(f, FALSE);
			f = sort(f, settings);
			*list = g_list_concat(*list, f);

			d = filter(d, TRUE);
			d = sort_path(d);
			recursive_append_full(list, d, settings);
			free_list(d);
			}

		work = work->next;
		}
}

GList *FileData::FileList::recursive(FileData *dir_fd)
{
	GList *list;
	GList *d;

	if (!read_list(dir_fd, &list, &d)) return nullptr;
	list = filter(list, FALSE);
	list = sort_path(list);

	d = filter(d, TRUE);
	d = sort_path(d);
	recursive_append(&list, d);
	free_list(d);

	return list;
}

GList *FileData::FileList::recursive_full(FileData *dir_fd, SortSettings settings)
{
	GList *list;
	GList *d;

	if (!read_list(dir_fd, &list, &d)) return nullptr;
	list = filter(list, FALSE);
	list = sort(list, settings);

	d = filter(d, TRUE);
	d = sort_path(d);
	recursive_append_full(&list, d, settings);
	free_list(d);

	return list;
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
