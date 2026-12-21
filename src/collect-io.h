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

/** @file collect-io.h
 * @ingroup collections
 */

#ifndef COLLECT_IO_H
#define COLLECT_IO_H

#include <list>
#include <string>

#include <glib.h>

enum NotifyType : gint;

struct CollectionData;
class FileData;

/** @brief Create an empty collection without replacing any existing file. */
gboolean collection_create_empty(const gchar *path, gboolean relative_paths, GError **error);

/** @addtogroup collections
 * @{
 */

enum CollectionLoadFlags {
	COLLECTION_LOAD_NONE	= 0,
	COLLECTION_LOAD_APPEND	= 1 << 0,
};

gboolean collection_load(CollectionData *cd, const gchar *path, CollectionLoadFlags flags);

gboolean collection_save(CollectionData *cd, const gchar *path);

void collect_manager_moved(FileData *fd);

void collect_manager_add(FileData *fd, const gchar *collection);

void collect_manager_remove(FileData *fd, const gchar *collection);

void collect_manager_flush();

void collect_manager_notify_cb(FileData *fd, NotifyType type, gpointer data);
using StringList = std::list<std::string>;
void collect_manager_list(StringList *names_exc, StringList *names_inc, StringList *paths);
GList *collect_manager_list_with_history();

/** @} */

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
