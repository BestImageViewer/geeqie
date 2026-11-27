/*
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Authors: John Ellis, Vladimir Nadvornik, Laurent Monin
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

#include "history-list.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

#include <gio/gio.h>
#include <gtk/gtk.h>

#include "main-defines.h"
#include "options.h"
#include "ui-fileops.h"

namespace
{

struct HistoryChain
{
	const gchar *prev();
	const gchar *next();
	bool push_back(const gchar *path);
	bool navigate(bool forward, const std::function<bool(const gchar *)> &open);

private:
	std::vector<gchar *> chain;
	guint index = 0;
	bool is_nav_button = false; /** Used to prevent the nav buttons making entries to the chain **/
};

const gchar *HistoryChain::prev()
{
	if (chain.empty()) return nullptr;

	is_nav_button = true;

	index = index > 0 ? index - 1 : 0;

	return chain[index];
}

const gchar *HistoryChain::next()
{
	if (chain.empty()) return nullptr;

	is_nav_button = true;

	guint last = chain.size() - 1;
	index = index < last ? index + 1 : last;

	return chain[index];
}

bool HistoryChain::push_back(const gchar *path)
{
	if (is_nav_button)
		{
		is_nav_button = false;
		return false;
		}

	if (chain.empty())
		{
		chain.push_back(g_strdup(path));
		index = 0;
		}
	else
		{
		if (g_strcmp0(chain.back(), path) != 0)
			{
			chain.push_back(g_strdup(path));
			DEBUG_LOG(DebugCategory::UI, 3, "%zu %s", chain.size() - 1, path); // NOTRANSLATE: Diagnostic message.
			}

		index = chain.size() - 1;
		}

	return true;
}

HistoryChain history_chain{};
HistoryChain image_chain{};

std::unordered_map<std::string, HistoryList> history_list_map;

std::vector<std::pair<RecentViewedFolderImageNotifyFunc, gpointer>> recent_viewed_folder_image_notify_list;

bool dirname_compare(const std::string &item, const gchar *path)
{
	g_autofree gchar *dirname = g_path_get_dirname(item.c_str());
	return g_strcmp0(dirname, path) == 0;
}

} // namespace

static void update_recent_viewed_folder_image_list(const gchar *path);

/**
 * @file history-list.cc
 *
 *-----------------------------------------------------------------------------
 * Implements a history chain. Used by the Back and Forward toolbar buttons.
 * Selecting a folder or saved collection appends its path to the chain.
 * Pressing the Back and Forward buttons moves along the chain, but does
 * not make additions to the chain.
 * The chain always increases and is deleted at the end of the session
 *
 *-----------------------------------------------------------------------------
 */

bool HistoryChain::navigate(bool forward, const std::function<bool(const gchar *)> &open)
{
	const guint previous_index = index;
	const gchar *path = forward ? next() : prev();
	if (!path) return false;
	const bool opened = open(path);
	is_nav_button = false;
	if (!opened) index = previous_index;
	return opened;
}

bool history_chain_navigate(bool forward, const std::function<bool(const gchar *)> &open)
{
	return history_chain.navigate(forward, open);
}

/**
 * @brief Appends a path to the history chain
 * @param path Path selected
 *
 * Each time the user selects a new path it is appended to the chain
 * except when it is identical to the current last entry
 * The pointer is always moved to the end of the chain
 */
void history_chain_append_end(const gchar *path)
{
	history_chain.push_back(path);
}

/**
 * @file history-list.cc
 *
 *-----------------------------------------------------------------------------
 * Implements an image history chain. Whenever an image is displayed it is
 * appended to a chain.
 * Pressing the Image Back and Image Forward buttons moves along the chain,
 * but does not make additions to the chain.
 * The chain always increases and is deleted at the end of the session
 *
 *-----------------------------------------------------------------------------
 */

const gchar *image_chain_back()
{
	return image_chain.prev();
}

const gchar *image_chain_forward()
{
	return image_chain.next();
}

/**
 * @brief Appends a path to the image history chain
 * @param path Image path selected
 *
 * Each time the user selects a new image it is appended to the chain
 * except when it is identical to the current last entry
 * The pointer is always moved to the end of the chain
 *
 * Updates the recent viewed image_list
 */
void image_chain_append_end(const gchar *path)
{
	if (!image_chain.push_back(path)) return;

	update_recent_viewed_folder_image_list(path);
	recent_file_add(path);
}

void recent_file_add(const gchar *path)
{
	if (!gtk_is_initialized() || !gdk_display_get_default() || !path || !isfile(path)) return;
	g_autofree gchar *filename = path_from_utf8(path);
	g_autofree gchar *uri = g_filename_to_uri(filename, nullptr, nullptr);
	if (!uri) return;

	g_autofree gchar *content_type = g_content_type_guess(filename, nullptr, 0, nullptr);
	g_autofree gchar *mime_type = g_content_type_get_mime_type(content_type);
	gchar app_name[] = GQ_APPNAME;
	gchar app_exec[] = GQ_APPNAME_LC " %u";
	GtkRecentData data{};
	data.mime_type = mime_type;
	data.app_name = app_name;
	data.app_exec = app_exec;
	gtk_recent_manager_add_full(gtk_recent_manager_get_default(), uri, &data);
}

/*
 *-----------------------------------------------------------------------------
 * history lists
 *-----------------------------------------------------------------------------
 */

static gchar *quoted_from_text(const gchar *text)
{
	if (text[0] == '\0') return nullptr;

	constexpr gint max_tokens = 3;
	g_auto(GStrv) text_split = g_strsplit(text, "\"", max_tokens);
	if (g_strv_length(text_split) < max_tokens) return nullptr; // text doesn't have quoted substring

	const gchar *quoted = text_split[1];
	if (quoted[0] == '\0') return nullptr; // skip empty quoted substring

	return g_strdup(quoted);
}

gboolean history_list_load(const gchar *path)
{
	g_autofree gchar *key = nullptr;
	gchar s_buf[1024];

	g_autofree gchar *pathl = path_from_utf8(path);
	g_autoptr(FILE) f = fopen(pathl, "r");
	if (!f) return FALSE;

	/* first line must start with History comment */
	if (!fgets(s_buf, sizeof(s_buf), f) ||
	    strncmp(s_buf, "#History", 8) != 0)
		{
		return FALSE;
		}

	while (fgets(s_buf, sizeof(s_buf), f))
		{
		if (s_buf[0]=='#') continue;
		if (s_buf[0]=='[')
			{
			gint c;
			gchar *ptr;

			ptr = s_buf + 1;
			c = 0;
			while (ptr[c] != ']' && ptr[c] != '\n' && ptr[c] != '\0') c++;

			g_free(key);
			key = g_strndup(ptr, c);
			/** @FIXME Remove this obsolete-section cleanup after the next release. */
			if (g_strcmp0(key, "recent") == 0)
				{
				history_list_free_key("recent");
				g_clear_pointer(&key, g_free);
				}
			}
		else
			{
			g_autofree gchar *value = quoted_from_text(s_buf);
			if (value && key)
				{
				history_list_add_to_key(key, value, 0);
				}
			}
		}

	return TRUE;
}

gboolean history_list_save(const gchar *path)
{
	g_autofree gchar *pathl = path_from_utf8(path);

	g_autoptr(GString) gstring = g_string_new("#History lists\n\n");

	for (const auto &[key, items] : history_list_map)
		{
		g_string_append_printf(gstring, "[%s]\n", key.c_str());

		const bool is_recent = (key == "collection_history");

		/* Keep the newest entries, but save them inverted (oldest to newest)
		 * so that when reading they are added correctly
		 */
		auto first = items.crbegin();
		if (key == "path_list")
			{
			if (static_cast<size_t>(options->open_recent_list_maxsize) < items.size())
				{
				first = std::next(items.crbegin(), items.size() - options->open_recent_list_maxsize);
				}
			}
		else if (is_recent)
			{
			if (static_cast<size_t>(options->recent_collections_list_maxsize) < items.size())
				{
				first = std::next(items.crbegin(), items.size() - options->recent_collections_list_maxsize);
				}
			}
		else if (key == "image_list")
			{
			if (static_cast<size_t>(options->recent_folder_image_list_maxsize) < items.size())
				{
				first = std::next(items.crbegin(), items.size() - options->recent_folder_image_list_maxsize);
				}
			}

		for (auto work = first; work != items.crend(); ++work)
			{
			g_string_append_printf(gstring, "\"%s\"\n", work->c_str());
			}
		g_string_append(gstring, "\n");
		}

	g_string_append(gstring, "#end\n");

	return secure_save(pathl, gstring->str, -1);
}

static HistoryList &history_list_get_by_key(const gchar *key)
{
	if (history_list_map.find(key) == history_list_map.end())
		{
		history_list_map[key] = {};
		}

	return history_list_map[key];
}

const gchar *history_list_find_last_path_by_key(const gchar *key)
{
	HistoryList *items = history_list_find_by_key(key);
	if (!items) return nullptr;

	return items->front().c_str();
}

gchar *history_list_get_last_directory()
{
	if (const auto *items = history_list_find_by_key("path_list"))
		{
		for (const auto &path : *items)
			{
			if (isdir(path.c_str())) return g_strdup(path.c_str());
			if (isfile(path.c_str())) return g_path_get_dirname(path.c_str());
			}
		}
	return get_current_dir();
}

void history_list_free_key(const gchar *key)
{
	if (key) history_list_map.erase(key);
}

void history_list_add_to_key(const gchar *key, const gchar *path, gint max)
{
	if (!key || !path) return;

	HistoryList &items = history_list_get_by_key(key);

	/* if already in the list, simply move it to the top */
	const auto work = std::find(items.cbegin(), items.cend(), path);
	if (work != items.cend())
		{
		/* if not first, move it */
		if (work != items.cbegin())
			{
			items.splice(items.cbegin(), items, work);
			}

		return;
		}

	items.emplace_front(path);

	if (max == -1) max = options->open_recent_list_maxsize;
	if (max > 0 && static_cast<size_t>(max) < items.size())
		{
		auto last = std::next(items.begin(), max);

		items.erase(last, items.end());
		}
}

/**
 * @brief Replaces or removes (if newpath is nullptr)
 * oldpath in history list for key.
 * If found item should be removed, also check for "dot" entries.
 * See commit 9ccfac429a9bd1a745efd8bc94b6081a7dd6ee23 for rationale.
 */
void history_list_item_change(const gchar *key, const gchar *oldpath, const gchar *newpath)
{
	if (!oldpath) return;

	HistoryList *items = history_list_find_by_key(key);
	if (!items) return;

	const auto find_path = [oldpath, newpath](const std::string &buf)
	{
		return (!newpath && g_str_has_prefix(buf.c_str(), "."))
		    || buf == oldpath;
	};

	auto work = std::find_if(items->begin(), items->end(), find_path);
	if (work == items->end()) return;

	if (newpath)
		{
		*work = newpath;
		}
	else
		{
		items->erase(work);
		}
}

void history_list_item_move(const gchar *key, const gchar *path, gint direction)
{
	if (!path || direction == 0) return;

	HistoryList *items = history_list_find_by_key(key);
	if (!items) return;

	const auto work = std::find(items->cbegin(), items->cend(), path);
	if (work == items->cend()) return;

	if ((direction < 0 && std::distance(items->cbegin(), work) < abs(direction)) ||
	    (direction > 0 && std::distance(work, items->cend()) < direction))
		{
		return;
		}

	const auto pos = std::next(work, direction);

	items->splice(pos, *items, work);
}

void history_list_item_remove(const gchar *key, const gchar *path)
{
	history_list_item_change(key, path, nullptr);
}

/**
 * @brief Returns nullptr if found history list is empty
 */
HistoryList *history_list_find_by_key(const gchar *key)
{
	if (!key) return nullptr;

	auto work = history_list_map.find(key);
	if (work == history_list_map.end() || work->second.empty()) return nullptr;

	return &work->second;
}

/**
 * @brief Get image last viewed in a folder
 * @param path Must be a folder
 * @returns Last image viewed in folder or NULL
 *
 * Returned string should be freed
 */
gchar *get_recent_viewed_folder_image(const gchar *path)
{
	if (options->recent_folder_image_list_maxsize == 0)
		{
		return nullptr;
		}

	HistoryList &items = history_list_get_by_key("image_list");

	auto work = std::find_if(items.cbegin(), items.cend(),
	                         [path](const std::string &item){ return dirname_compare(item, path); });
	if (work == items.cend() || !isfile(work->c_str()))
		{
		return nullptr;
		}

	return g_strdup(work->c_str());
}

static void update_recent_viewed_folder_image_list(const gchar *path)
{
	if (options->recent_folder_image_list_maxsize == 0)
		{
		return;
		}

	HistoryList &items = history_list_get_by_key("image_list");

	g_autofree gchar *image_dir = g_path_get_dirname(path);
	auto work = std::find_if(items.begin(), items.end(),
	                         [image_dir](const std::string &item){ return dirname_compare(item, image_dir); });
	if (work != items.end())
		{
		const bool changed = (*work != path);
		*work = path;
		items.splice(items.begin(), items, work);
		if (!changed) return;
		}
	else
		{
		items.emplace_front(path);
		}

	/* Copy, so that a listener may add or remove listeners */
	const auto listeners = recent_viewed_folder_image_notify_list;
	for (const auto &[func, data] : listeners)
		{
		func(path, data);
		}
}

/**
 * @brief Registers a function called whenever the last image viewed in a folder changes
 * @param func Function called with the path of the newly viewed image
 * @param data User data passed to @a func
 */
void recent_viewed_folder_image_notify_add(RecentViewedFolderImageNotifyFunc func, gpointer data)
{
	if (!func) return;

	recent_viewed_folder_image_notify_list.emplace_back(func, data);
}

/**
 * @brief Unregisters a function added with recent_viewed_folder_image_notify_add()
 */
void recent_viewed_folder_image_notify_remove(RecentViewedFolderImageNotifyFunc func, gpointer data)
{
	auto &list = recent_viewed_folder_image_notify_list;
	list.erase(std::remove(list.begin(), list.end(), std::make_pair(func, data)), list.end());
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
