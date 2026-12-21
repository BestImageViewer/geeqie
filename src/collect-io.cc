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

#include "collect-io.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <list>
#include <set>
#include <string>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <gio/gio.h>
#include <glib-object.h>

#include <config.h>

#include "collect.h"
#include "filedata.h"
#include "filedata/ref.h"
#include "history-list.h"
#include "layout-util.h"
#include "main-defines.h"
#include "options.h"
#include "ui-fileops.h"

namespace
{

constexpr guint GQ_COLLECTION_FAIL_MIN = 300;
constexpr guint GQ_COLLECTION_FAIL_PERCENT = 98;
constexpr size_t GQ_COLLECTION_READ_BUFSIZE = 4096;

#define GQ_COLLECTION_MARKER "#" GQ_APPNAME " collection"

enum CollectManagerType {
	COLLECTION_MANAGER_UPDATE,
	COLLECTION_MANAGER_ADD,
	COLLECTION_MANAGER_REMOVE
};

struct CollectManagerAction
{
	CollectManagerAction(std::string oldpath, std::string newpath,
	                     CollectManagerType type)
	    : oldpath(std::move(oldpath))
	    , newpath(std::move(newpath))
	    , type(type)
	{}

	std::string oldpath;
	std::string newpath;

	CollectManagerType type;
};

using CollectManagerActionPtr = std::shared_ptr<CollectManagerAction>;

struct CollectManagerEntry
{
	explicit CollectManagerEntry(std::string path)
	    : path(std::move(path))
	{}

	void clear();
	void add_action(const CollectManagerActionPtr &action);
	gchar *get_new_path();
	gboolean get_new_path(gchar **path_ptr);
	[[nodiscard]] bool process();

	std::string path;

private:
	std::list<CollectManagerActionPtr> add_list;
	std::unordered_map<std::string, CollectManagerActionPtr> oldpath_hash; // CollectManagerAction::oldpath -> CollectManagerAction
	std::unordered_map<std::string, CollectManagerActionPtr> newpath_hash; // CollectManagerAction::newpath -> CollectManagerAction
	bool empty = true;
};

struct CollectManager
{
	gboolean process();
	void add_action(const char *oldpath, const char *newpath, CollectManagerType type);

	guint timer_id = 0; /* event source id */

private:
	void refresh_entries();
	void process_actions(gint max);

	static constexpr gint ACTIONS_PER_IDLE = 1000;
	static constexpr guint FLUSH_DELAY = 10000;

	std::list<CollectManagerEntry> entry_list;
	std::list<CollectManagerActionPtr> action_list;
} collect_manager{};

} // namespace

static gboolean collection_save_private(CollectionData *cd, const gchar *path);

static gboolean collection_load_private(CollectionData *cd, const gchar *path, CollectionLoadFlags flags, CollectManagerEntry *entry)
{
	gchar s_buf[GQ_COLLECTION_READ_BUFSIZE];
	FILE *f;
	gboolean limit_failures = TRUE;
	gboolean success = TRUE;
	gboolean has_official_header = FALSE;
	gboolean has_gqview_header   = FALSE;
	gboolean need_header	 = TRUE;
	guint total = 0;
	guint fail = 0;
	gboolean changed = FALSE;
	guint append = !!(flags & COLLECTION_LOAD_APPEND);
	g_autofree gchar *infotext = nullptr;

	if (!append)
		{
		collection_list_clear(cd);
		g_hash_table_remove_all(cd->existence);
		}

	if (!path && !cd->path) return FALSE;

	if (!path) path = cd->path;

	g_autofree gchar *pathl = path_from_utf8(path);
	g_autofree gchar *absolute_path = g_canonicalize_filename(path, nullptr);
	g_autofree gchar *directory = g_path_get_dirname(absolute_path);

	DEBUG_LOG(DebugCategory::COLLECTIONS, 2, "collection load: append=%d flush=%d path=%s", append, !entry, pathl); // NOTRANSLATE: Diagnostic message.

	/* load it */
	f = fopen(pathl, "r");
	if (!f)
		{
		log_printf("Failed to open collection file: \"%s\"\n", path); // NOTRANSLATE: Diagnostic message.
		return FALSE;
		}

	if (!append) cd->relative_paths = FALSE;
	g_autoptr(GString) extended_filename_buffer = nullptr;
	while (fgets(s_buf, sizeof(s_buf), f))
		{
		gchar *buf;
		gchar *p = s_buf;

		if (!extended_filename_buffer)
			{
			/* Skip whitespaces and empty lines */
			while (*p && g_ascii_isspace(*p)) p++;
			if (*p == '\n' || *p == '\r') continue;

			/* Parse comments */
			if (*p == '#')
				{
				if (strncmp(p, "#i ", 3 ) == 0)
					{
					g_free(infotext);
					infotext = g_strdup(p+3);
					gchar *q = strpbrk(infotext, "\r\n");
					if (q) *q = 0;
					}
				if (!append && g_str_has_prefix(p, "#relative-paths: true"))
					cd->relative_paths = TRUE;
				if (!need_header) continue;

				if (constexpr size_t gq_collection_marker_len = std::char_traits<char>::length(GQ_COLLECTION_MARKER);
				    g_ascii_strncasecmp(p, GQ_COLLECTION_MARKER, gq_collection_marker_len) == 0)
					{
					/* Official collections do not abort after invalid entries. */
					has_official_header = TRUE;
					limit_failures = FALSE;
					}
				else if (constexpr std::string_view gqview_collection_marker = "#GQview collection";
				         g_ascii_strncasecmp(p, gqview_collection_marker.data(), gqview_collection_marker.size()) == 0)
					{
					/* As 2008/04/15 there is no difference between our collection file format
					 * and GQview 2.1.5 collection file format so ignore failures as well. */
					has_gqview_header = TRUE;
					limit_failures = FALSE;
					}
				need_header = !has_official_header && !has_gqview_header;
				continue;
				}

			}

		/* Read filenames */
		/** @todo This is not safe! */
		/* Updated: anything within double quotes is considered a filename */
		if (!extended_filename_buffer)
			{
			/* not yet reading filename */
			while (*p && *p != '"') p++;
			if (*p) p++;
			/* start of filename read */
			buf = p;
			while (*p && *p != '"') p++;
			if (p[0] != '"')
				{
				/* first part of extended filename */
				extended_filename_buffer = g_string_new(buf);
				continue;
				}
			}
		else
			{
			buf = p;
			while (*p && *p != '"') p++;
			if (p[0] != '"')
				{
				/* end of extended filename still not found */
				g_string_append(extended_filename_buffer, buf);
				continue;
				}

			/* end of extended filename found */
			g_string_append_len(extended_filename_buffer, buf, p - buf);
			}

		g_autofree gchar *filename = nullptr;
		if (extended_filename_buffer)
			{
			filename = g_string_free(extended_filename_buffer, FALSE);
			extended_filename_buffer = nullptr;
			}
		else
			{
			*p = 0;
			filename = g_strdup(buf);
			}

		if (!*filename) continue;

		if (g_str_has_prefix(filename, "./") || g_str_has_prefix(filename, "../"))
			{
			gchar *resolved = g_canonicalize_filename(filename, directory);
			g_free(filename);
			filename = resolved;
			if (!append) cd->relative_paths = TRUE;
			}

		total++;

		if (entry)
			changed |= entry->get_new_path(&filename);
		if (!*filename)
			{
			g_clear_pointer(&infotext, g_free);
			continue;
			}

		if (filename[0] == G_DIR_SEPARATOR && collection_add_unchecked(cd, file_data_new_simple(filename), FALSE, infotext))
			{
			g_clear_pointer(&infotext, g_free);
			continue;
			}

		log_printf("Warning: Collection: %s Invalid file: %s", cd->name, filename); // NOTRANSLATE: Diagnostic message.
		DEBUG_LOG(DebugCategory::COLLECTIONS, 1, "collection invalid file: %s", filename); // NOTRANSLATE: Diagnostic message.

		fail++;
		if (limit_failures && fail > GQ_COLLECTION_FAIL_MIN && fail * 100 / total > GQ_COLLECTION_FAIL_PERCENT)
			{
			log_printf("%u invalid filenames in unofficial collection file, closing: %s\n", fail, path);
			success = FALSE;
			break;
			}
		}

	DEBUG_LOG(DebugCategory::COLLECTIONS, 2, "collection files: total = %u fail = %u official=%d gqview=%d", total, fail, has_official_header, has_gqview_header); // NOTRANSLATE: Diagnostic message.

	fclose(f);

	if (entry)
		{
		while (true)
			{
			g_autofree gchar *buf = entry->get_new_path();
			if (!buf) break;

			collection_add(cd, file_data_new_group(buf), FALSE);
			changed = TRUE;
			}
		}

	collection_list_sort(cd, cd->sort_method);

	if (entry)
		{
		if (changed && success)
			collection_save_private(cd, path);

		entry->clear();
		}

	if (!append) cd->changed = FALSE;
	collection_changed(cd);

	return success;
}

gboolean collection_load(CollectionData *cd, const gchar *path, CollectionLoadFlags flags)
{
	collect_manager_flush();
	if (!collection_load_private(cd, path, flags, nullptr)) return FALSE;

	layout_recent_add_path(cd->path);
	return TRUE;
}

static gboolean collection_save_private(CollectionData *cd, const gchar *path)
{
	if (!path && !cd->path) return FALSE;

	if (!path)
		{
		path = cd->path;
		}

	g_autofree gchar *pathl = path_from_utf8(path);
	g_autoptr(GString) gstring = g_string_new(GQ_COLLECTION_MARKER "\n#created with " GQ_APPNAME " version " VERSION "\n");

	g_autofree gchar *directory = nullptr;
	if (cd->relative_paths)
		{
		g_string_append(gstring, "#relative-paths: true\n");

		g_autofree gchar *absolute_path = g_canonicalize_filename(path, nullptr);
		directory = g_path_get_dirname(absolute_path);
		}

	const auto to_string = [gstring, directory](CollectInfo *ci)
		{
		if (ci->infotext && *ci->infotext)
			g_string_append_printf(gstring, "#i %s\n", ci->infotext);

		if (directory)
			{
			g_autofree gchar *absolute_filename = g_canonicalize_filename(ci->fd->path, nullptr);
			const auto relative = std::filesystem::path(absolute_filename).lexically_relative(directory).generic_string();
			g_string_append_printf(gstring, "\"%s%s\"\n", relative.compare(0, 3, "../") == 0 ? "" : "./", relative.c_str());
			}
		else
			{
			g_string_append_printf(gstring, "\"%s\"\n", ci->fd->path);
			}
		};
	collection_list_foreach(cd, to_string);

	g_string_append(gstring, "#end\n");

	if (!secure_save(pathl, gstring->str, -1)) return FALSE;
	cd->changed = FALSE;

	if (!cd->path || strcmp(path, cd->path) != 0)
		{
		g_autofree gchar *buf = cd->path;
		cd->path = g_strdup(path);
		path = cd->path;

		g_free(cd->name);
		cd->name = g_strdup(filename_from_path(cd->path));

		collection_path_changed(cd);
		}

	collection_changed(cd);

	return TRUE;
}

gboolean collection_create_empty(const gchar *path, gboolean relative_paths, GError **error)
{
	g_autofree gchar *path_fs = path_from_utf8(path);
	g_autoptr(GFile) file = g_file_new_for_path(path_fs);
	g_autoptr(GFileOutputStream) stream = g_file_create(file, G_FILE_CREATE_NONE, nullptr, error);
	if (!stream) return FALSE;
	g_autofree gchar *contents = g_strdup_printf(GQ_COLLECTION_MARKER "\n#created with " GQ_APPNAME " version " VERSION "\n%s#end\n",
	                                            relative_paths ? "#relative-paths: true\n" : "");
	const gboolean written = g_output_stream_write_all(G_OUTPUT_STREAM(stream), contents, strlen(contents), nullptr, nullptr, error);
	const gboolean closed = g_output_stream_close(G_OUTPUT_STREAM(stream), nullptr, written ? error : nullptr);
	if (!written || !closed)
		{
		g_file_delete(file, nullptr, nullptr);
		return FALSE;
		}
	return TRUE;
}

gboolean collection_save(CollectionData *cd, const gchar *path)
{
	if (collection_save_private(cd, path))
		{
		layout_recent_add_path(cd->path);
		return TRUE;
		}

	return FALSE;
}

/*
 *-------------------------------------------------------------------
 * collection manager
 *-------------------------------------------------------------------
 */

void CollectManagerEntry::clear()
{
	add_list.clear();
	oldpath_hash.clear();
	newpath_hash.clear();
	empty = true;
}

void CollectManagerEntry::add_action(const CollectManagerActionPtr &action)
{
	empty = false;

	if (action->oldpath.empty())
		{
		/* add file */
		if (action->newpath.empty()) return;

		if (newpath_hash.find(action->newpath) != newpath_hash.end())
			{
			/* target already exists */
			log_printf("collection manager failed to add another action for target %s in collection %s\n",
			           action->newpath.c_str(), path.c_str());
			return;
			}

		add_list.push_back(action);
		newpath_hash[action->newpath] = action;
		return;
		}

	if (auto it = newpath_hash.find(action->oldpath); it != newpath_hash.end())
		{
		/* new action with the same file */
		CollectManagerActionPtr orig_action = it->second;
		CollectManagerActionPtr new_action = std::make_shared<CollectManagerAction>(orig_action->oldpath, action->newpath, action->type);

		if (!new_action->oldpath.empty())
			{
			oldpath_hash[new_action->oldpath] = new_action;
			}
		else
			{
			auto work = std::find(add_list.begin(), add_list.end(), orig_action);
			*work = new_action;
			}

		newpath_hash.erase(orig_action->newpath); // action->oldpath == orig_action->newpath
		if (!new_action->newpath.empty())
			{
			newpath_hash[new_action->newpath] = new_action;
			}
		return;
		}

	if (oldpath_hash.find(action->oldpath) != oldpath_hash.end())
		{
		/* another action for the same source, ignore */
		log_printf("collection manager failed to add another action for source %s in collection %s\n",
		           action->oldpath.c_str(), path.c_str());
		return;
		}

	oldpath_hash[action->oldpath] = action;
	if (!action->newpath.empty())
		{
		newpath_hash[action->newpath] = action;
		}
}

gchar *CollectManagerEntry::get_new_path()
{
	if (add_list.empty()) return nullptr;

	CollectManagerActionPtr action = add_list.front();
	g_assert(action->oldpath.empty());

	gchar *newpath = g_strdup(action->newpath.c_str());

	add_list.pop_front();
	newpath_hash.erase(newpath);
	return newpath;
}

gboolean CollectManagerEntry::get_new_path(gchar **path_ptr)
{
	if (*path_ptr == nullptr)
		{
		*path_ptr = get_new_path();
		return (*path_ptr != nullptr);
		}

	auto it = oldpath_hash.find(*path_ptr);
	if (it == oldpath_hash.end()) return FALSE; /* no change */

	g_free(*path_ptr);
	*path_ptr = g_strdup(it->second->newpath.c_str());
	return TRUE;
}

void CollectManager::refresh_entries()
{
	std::set<std::string> paths;
	auto *dir_fd = file_data_new_dir(get_collections_dir());
	g_autoptr(FileDataList) list = nullptr;
	filelist_read(dir_fd, &list, nullptr);
	file_data_unref(dir_fd);

	for (GList *work = list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		if (file_extension_match(fd->path, GQ_COLLECTION_EXT)) paths.emplace(fd->path);
		}

	if (const HistoryList *recent = history_list_find_by_key("collection_history"))
		{
		gint count = 0;
		for (const auto &path : *recent)
			{
			if (!file_extension_match(path.c_str(), GQ_COLLECTION_EXT) || !isfile(path.c_str())) continue;
			if (count >= options->recent_collections_list_maxsize) break;
			++count;
			paths.emplace(path);
			}
		}

	if (const HistoryList *external = history_list_find_by_key("sort_manager_external_collections"))
		{
		for (const auto &path : *external)
			{
			if (file_extension_match(path.c_str(), GQ_COLLECTION_EXT) && isfile(path.c_str())) paths.emplace(path);
			}
		}

	const auto is_unknown_path = [&paths](const CollectManagerEntry &entry)
	{
		return paths.erase(entry.path) == 0;
	};
	entry_list.remove_if(is_unknown_path);

	while (!paths.empty())
		{
		auto path = paths.extract(paths.begin());
		entry_list.emplace_back(std::move(path.value()));
		}
}

void CollectManager::process_actions(gint max)
{
	DEBUG_LOG(DebugCategory::COLLECTIONS, 2, "collection manager processing actions"); // NOTRANSLATE: Diagnostic message.

	while (!action_list.empty() && max > 0)
		{
		CollectManagerActionPtr action = action_list.front();

		if (action->type == COLLECTION_MANAGER_UPDATE)
			{
			for (CollectManagerEntry &entry : entry_list)
				entry.add_action(action);
			}
		else if (!action->oldpath.empty() && !action->newpath.empty()) // newpath is collection path
			{
			auto it = std::find_if(entry_list.begin(), entry_list.end(),
			                       [action](const CollectManagerEntry &entry){ return entry.path == action->newpath; });
			if (it != entry_list.end())
				{
				/* convert action to standard add format */
				action->newpath.clear();
				if (action->type == COLLECTION_MANAGER_ADD)
					{
					std::swap(action->newpath, action->oldpath);
					}

				it->add_action(action);
				}
			else
				{
				log_printf("collection manager failed to %s %s for collection %s\n",
				           (action->type == COLLECTION_MANAGER_ADD) ? "add" : "remove",
				           action->oldpath.c_str(), action->newpath.c_str());
				}
			}

		max -= entry_list.size();

		action_list.pop_front();
		}
}

bool CollectManagerEntry::process()
{
	if (empty) return false;

	g_autoptr(CollectionData) cd = collection_new(path.c_str());
	(void) collection_load_private(cd, path.c_str(), COLLECTION_LOAD_NONE, this);

	return true;
}

gboolean CollectManager::process()
{
	if (!action_list.empty())
		{
		refresh_entries();
		process_actions(ACTIONS_PER_IDLE);
		if (!action_list.empty()) return G_SOURCE_CONTINUE;
		}

	if (std::any_of(entry_list.begin(), entry_list.end(), std::mem_fn(&CollectManagerEntry::process))) return G_SOURCE_CONTINUE;

	DEBUG_LOG(DebugCategory::COLLECTIONS, 2, "collection manager is up to date"); // NOTRANSLATE: Diagnostic message.
	return G_SOURCE_REMOVE;
}

static gboolean collect_manager_process_cb(gpointer user_data)
{
	auto *collect_manager = static_cast<CollectManager *>(user_data);

	return collect_manager->process();
}

static gboolean collect_manager_timer_cb(gpointer user_data)
{
	DEBUG_LOG(DebugCategory::COLLECTIONS, 2, "collection manager timer expired"); // NOTRANSLATE: Diagnostic message.

	auto *collect_manager = static_cast<CollectManager *>(user_data);

	g_idle_add_full(G_PRIORITY_LOW, collect_manager_process_cb, collect_manager, nullptr);

	collect_manager->timer_id = 0;

	return G_SOURCE_REMOVE;
}

void CollectManager::add_action(const char *oldpath, const char *newpath, CollectManagerType type)
{
	if (!oldpath) oldpath = "";
	if (!newpath) newpath = "";

	action_list.push_back(std::make_shared<CollectManagerAction>(oldpath, newpath, type));

	if (timer_id == 0)
		{
		timer_id = g_timeout_add(FLUSH_DELAY, collect_manager_timer_cb, this);
		DEBUG_LOG(DebugCategory::COLLECTIONS, 2, "collection manager timer started"); // NOTRANSLATE: Diagnostic message.
		}
}

/**
 * @brief Update collections in the user's collection folder or recent collection
 * history when moving or renaming files.
 * also handles:
 *   deletes file when newpath == NULL
 *   adds file when oldpath == NULL
 */
void collect_manager_moved(FileData *fd)
{
	collect_manager.add_action(fd->change->source, fd->change->dest, COLLECTION_MANAGER_UPDATE);
}

/**
 * @brief Add from a specific collection
 */
void collect_manager_add(FileData *fd, const gchar *collection)
{
	if (!fd || !collection) return;

	if (CollectionData *cd = collection_find(collection); cd)
		{
		if (collection_list_find_fd(cd, fd) == nullptr)
			{
			collection_add(cd, fd, FALSE);
			}
		return;
		}

	collect_manager.add_action(fd->path, collection, COLLECTION_MANAGER_ADD);
}

/**
 * @brief Removing from a specific collection
 */
void collect_manager_remove(FileData *fd, const gchar *collection)
{
	if (!fd || !collection) return;

	if (CollectionData *cd = collection_find(collection); cd)
		{
		while (collection_remove(cd, fd)) {}
		return;
		}

	collect_manager.add_action(fd->path, collection, COLLECTION_MANAGER_REMOVE);
}

/**
 * @brief Commit pending operations to disk
 */
void collect_manager_flush()
{
	g_clear_handle_id(&collect_manager.timer_id, g_source_remove);

	DEBUG_LOG(DebugCategory::COLLECTIONS, 2, "collection manager flushing"); // NOTRANSLATE: Diagnostic message.
	while (collect_manager.process())
		;
}

void collect_manager_notify_cb(FileData *fd, NotifyType type, gpointer)
{
	if (!(type & NOTIFY_CHANGE) || !fd->change) return;

	DEBUG_LOG(DebugCategory::COLLECTIONS, 3, "Notify collect_manager: %s %04x", fd->path, type); // NOTRANSLATE: Diagnostic message.
	switch (fd->change->type)
		{
		case FILEDATA_CHANGE_MOVE:
			collect_manager_moved(fd);
			break;
		case FILEDATA_CHANGE_COPY:
			break;
		case FILEDATA_CHANGE_RENAME:
			collect_manager_moved(fd);
			break;
		case FILEDATA_CHANGE_DELETE:
		case FILEDATA_CHANGE_UNSPECIFIED:
		case FILEDATA_CHANGE_WRITE_METADATA:
			break;
		}
}

/**
 * @brief Creates sorted list of collections
 * @param[out] names_exc sorted list of collections names excluding extension
 * @param[out] names_inc sorted list of collections names including extension
 * @param[out] paths sorted list of collection paths
 */
void collect_manager_list(StringList *names_exc, StringList *names_inc, StringList *paths)
{
	if (!names_exc && !names_inc && !paths) return;

	FileDataRef dir_fd = FileData::new_dir(get_collections_dir());

	g_autoptr(FileDataList) list = nullptr;
	filelist_read(dir_fd, &list, nullptr);

	for (GList *work = list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);

		const gchar *filename = filename_from_path(fd->path);
		if (!file_extension_match(filename, GQ_COLLECTION_EXT)) continue;

		if (names_exc)
			{
			g_autofree gchar *name = remove_extension_from_path(filename);
			names_exc->emplace_back(name);
			}
		if (names_inc) names_inc->emplace_back(filename);
		if (paths) paths->emplace_back(fd->path);
		}

	if (names_exc) names_exc->sort();
	if (names_inc) names_inc->sort();
	if (paths) paths->sort();
}

/**
 * @brief List collections in the default directory and collection history.
 * @return Unique collection paths sorted by filename, then full path.
 * History paths are retained even when the files are unavailable.
 * The caller must free the list and its strings with g_list_free_full().
 */
GList *collect_manager_list_with_history()
{
	const auto compare = [](const std::string &a, const std::string &b)
		{
		const gint result = g_strcmp0(filename_from_path(a.c_str()), filename_from_path(b.c_str()));
		return result != 0 ? result < 0 : a < b;
		};
	std::set<std::string, decltype(compare)> paths(compare);
	auto *dir_fd = file_data_new_dir(get_collections_dir());
	g_autoptr(FileDataList) files = nullptr;
	filelist_read(dir_fd, &files, nullptr);
	file_data_unref(dir_fd);
	for (GList *work = files; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		if (file_extension_match(fd->path, GQ_COLLECTION_EXT) && isfile(fd->path)) paths.emplace(fd->path);
		}
	if (const HistoryList *history = history_list_find_by_key("collection_history"))
		{
		for (const auto &path : *history)
			{
			if (file_extension_match(path.c_str(), GQ_COLLECTION_EXT)) paths.emplace(path);
			}
		}
	GList *list = nullptr;
	for (const auto &path : paths) list = g_list_prepend(list, g_strdup(path.c_str()));
	return g_list_reverse(list);
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
