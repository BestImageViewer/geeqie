/*
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Author: Klaus Ethgen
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

#ifndef GLUA_H
#define GLUA_H

#include <string>
#include <vector>

#include <gio/gio.h>

class FileData;
struct CollectionData;
struct LayoutWindow;
struct _GtkWidget;

struct LuaAction
{
	std::string id;
	std::string name;
	std::string file;
};

/** Discover user-invoked scripts in the per-user lua/actions directory. */
std::vector<LuaAction> lua_actions_list();
/** Register window actions and optionally append their submenu. */
void lua_actions_setup(LayoutWindow *lw, GMenu *menu, _GtkWidget *window = nullptr);
/** Run an action with borrowed selection/collection snapshots; returns owned text. */
gchar *lua_run_action(FileData *fd, const gchar *file, GList *selection, CollectionData *collection, GError **error);

void lua_init();

gchar *lua_callvalue(FileData *fd, const gchar *file, const gchar *function);

#endif /* GLUA_H */
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
