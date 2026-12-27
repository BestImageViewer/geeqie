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

/** @file ui-fileops.h
 * @ingroup file_operations
 */

#ifndef UI_FILEOPS_H
#define UI_FILEOPS_H

#include <sys/types.h>

#include <cstdio>
#include <ctime>
#include <functional>
#include <string>

#include <gio/gio.h>
#include <glib.h>

#include <config.h>

#include "md5-util.h"

/** @addtogroup file_operations
 * @{
 */

G_DEFINE_AUTOPTR_CLEANUP_FUNC(FILE, fclose)

#ifdef DEBUG
#define GQ_DEBUG_PATH_UTF8 1
#endif

#if GQ_DEBUG_PATH_UTF8
#define path_to_utf8(path) path_to_utf8_debug(path, __FILE__, __LINE__)
#define path_from_utf8(utf8) path_from_utf8_debug(utf8, __FILE__, __LINE__)
gchar *path_to_utf8_debug(const gchar *path, const gchar *file, gint line);
gchar *path_from_utf8_debug(const gchar *utf8, const gchar *file, gint line);
#else
gchar *path_to_utf8(const gchar *path);
gchar *path_from_utf8(const gchar *utf8);
#endif

const gchar *xdg_data_home_get();
const gchar *xdg_config_home_get();
const gchar *xdg_cache_home_get();
const gchar *homedir();
const gchar *get_desktop_dir();
const gchar *get_rc_dir();
const gchar *get_collections_dir();
const gchar *get_trash_dir();
const gchar *get_window_layouts_dir();

gboolean stat_utf8(const gchar *s, struct stat *st);
gboolean lstat_utf8(const gchar *s, struct stat *st);

gboolean isname(const gchar *s);
gboolean isfile(const gchar *s);
gboolean isdir(const gchar *s);
gboolean islink(const gchar *s);
gint64 filesize(const gchar *s);
time_t filetime(const gchar *s);
gboolean filetime_set(const gchar *s, time_t tval);
gboolean is_readable_file(const gchar *s);
gboolean access_file(const gchar *s, gint mode);
gboolean unlink_file(const gchar *s);
gboolean mkdir_utf8(const gchar *s, gint mode);
gboolean rmdir_utf8(const gchar *s);
gboolean copy_file_attributes(const gchar *s, const gchar *t, gint perms, gint mtime);
gboolean copy_file(const gchar *s, const gchar *t);
gboolean move_file(const gchar *s, const gchar *t);
gboolean rename_file(const gchar *s, const gchar *t);
gchar *get_current_dir();

GList *string_list_copy(const GList *list);
[[nodiscard]] GString *string_list_join(const GList *list, const gchar *sep);

gchar *unique_filename(const gchar *path, const gchar *ext, const gchar *divider, gboolean pad);

const gchar *filename_from_path(const gchar *path);
bool path_is_root(const gchar *path);
gchar *remove_trailing_slash(const gchar *path);
gchar *remove_level_from_path(const gchar *path);

gchar *remove_extension_from_path(const gchar *path);

gboolean file_extension_match(const gchar *path, const gchar *ext);

void parse_out_relatives(gchar *path);

gboolean file_in_path(const gchar *name);

gboolean recursive_mkdir_if_not_exists(const gchar *path, mode_t mode);

std::string md5_text_from_file_utf8(const gchar *path);
gboolean md5_get_digest_from_file_utf8(const gchar *path, Md5Digest &digest);

gchar *download_web_file(const gchar *text, gboolean minimized, gpointer data);
/** Counts all entries without following symbolic links. The root is excluded from the counts. */
struct FileTreeStats
{
	guint64 files = 0; /**< All nondirectory entries, including symbolic links */
	guint64 directories = 0;
	guint64 bytes = 0; /**< Sum of nondirectory entry sizes */
};

enum class FileTreePhase { SCAN, COPY, REMOVE };

enum class FileTreeConflictAction { CANCEL, SKIP, RENAME, KEEP_BOTH, MERGE };

struct FileTreeConflict
{
	FileTreeConflictAction action = FileTreeConflictAction::CANCEL;
	std::string name; /**< New basename for RENAME */
	bool apply_to_all = false; /**< Repeats Skip, Duplicate, or folder Merge */
};

/** Borrowed per-call context for synchronous file-tree helpers.
 * The caller owns this object, its GCancellable, and callback data for the entire
 * operation. progress and conflict execute synchronously on the calling thread;
 * they must not touch GTK when that thread is a worker. GFile callback arguments
 * are borrowed for the invocation. Use file_tree_task_run() for GTK integration.
 * Cancellation is cooperative and does not undo completed destination entries or
 * removals. The destination field records the actual root used after duplication.
 */
struct FileTreeOperation
{
	GCancellable *cancellable = nullptr;
	void (*progress)(GFile *file, gpointer data) = nullptr;
	gpointer data = nullptr;
	FileTreePhase phase = FileTreePhase::SCAN;
	std::function<FileTreeConflict(GFile *, GFile *)> conflict = {};
	bool confirm_merge = false;
	std::string destination = {}; /**< Actual UTF-8 root destination, including duplication */
};

gboolean file_tree_stats(GFile *file, FileTreeStats &stats, GError **error, FileTreeOperation *operation = nullptr);
gboolean file_tree_copy(GFile *source, GFile *dest, GError **error, FileTreeOperation *operation = nullptr);
gboolean file_tree_move(GFile *source, GFile *dest, GError **error, FileTreeOperation *operation = nullptr);
/** Merges directories without replacing entries or following destination symlinks.
 * Conflicts are resolved on the calling thread through operation->conflict.
 * Completed destination entries remain on failure. source_removed reports a complete move.
 */
gboolean file_tree_merge(GFile *source, GFile *dest, gboolean move, gboolean &source_removed,
                         GError **error, FileTreeOperation *operation = nullptr);

gboolean rmdir_recursive(GFile *file, GCancellable *cancellable, GError **error, FileTreeOperation *operation = nullptr);

/** @brief Read a stable owned image buffer; free the result with g_free(). */
std::vector<guchar> read_file_snapshot(const gchar *path, GError **error = nullptr,
                                       gsize maximum = G_MAXSIZE, const std::function<bool()> &cancelled = {});

GList *pixbuf_gdk_known_extensions();

gboolean secure_save(const gchar *file_name, const gchar *contents, gsize length);

/** @} */

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
