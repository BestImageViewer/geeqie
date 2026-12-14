/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "glua.h"

#include <algorithm>
#include <cstring>

#include <gtk/gtk.h>

#include "accelerators.h"
#include "action-history.h"
#include "actions.h"
#include "collect.h"
#include "filedata.h"
#include "fullscreen.h"
#include "image.h"
#include "intl.h"
#include "layout.h"
#include "main-defines.h"
#include "ui-fileops.h"
#include "ui-utildlg.h"
#include "view-file.h"

std::vector<LuaAction> lua_actions_list()
{
	std::vector<LuaAction> actions;
	g_autofree gchar *directory = g_build_filename(get_rc_dir(), "lua", "actions", nullptr); // NOTRANSLATE: User script directory.
	g_autoptr(GDir) dir = g_dir_open(directory, 0, nullptr);
	if (!dir) return actions;
	while (const char *file = g_dir_read_name(dir))
		{
		if (file[0] == '.' || !g_str_has_suffix(file, ".lua")) continue;
		g_autofree gchar *path = g_build_filename(directory, file, nullptr);
		if (!g_file_test(path, G_FILE_TEST_IS_REGULAR) || !is_readable_file(path)) continue;
		g_autofree gchar *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, file, -1);
		g_autofree gchar *name = g_filename_display_basename(file);
		name[strlen(name) - 4] = '\0';
		actions.push_back({std::string("main-win-lua-") + hash, name, file}); // NOTRANSLATE: Action identifier.
		}
	std::sort(actions.begin(), actions.end(), [](const LuaAction &a, const LuaAction &b) { return a.name < b.name; });
	return actions;
}

namespace
{

void lua_action_activate(GSimpleAction *action, GVariant *, gpointer data)
{
	auto *lw = static_cast<LayoutWindow *>(data);
	const auto *file = static_cast<const char *>(g_object_get_data(G_OBJECT(action), "lua-script"));
	g_autoptr(FileDataList) selection = layout_selection_list(lw);
	CollectionData *collection = (lw->vf && lw->vf->collection) ? lw->vf->collection : (lw->image ? image_get_collection(lw->image, false).first : nullptr);
	g_autoptr(CollectionData) owned_collection = collection ? collection_ref(collection) : nullptr;
	FileDataRef image(lw->image ? lw->image->image_fd : nullptr);
	g_autoptr(GError) error = nullptr;
	action_history_record("win.main-win-lua-run"); // NOTRANSLATE: Record the operation without user script names.
	g_autofree gchar *result = lua_run_action(image, file, selection, owned_collection, &error);
	if (error)
		{
		warning_dialog(_("Lua script failed"), error->message, GQ_ICON_DIALOG_ERROR, lw->window);
		}
	else if (result && *result)
		{
		warning_dialog(_("Lua script result"), result, GQ_ICON_DIALOG_INFO, lw->window);
		}
}

} // namespace

void lua_actions_setup(LayoutWindow *lw, GMenu *menu, GtkWidget *window)
{
	if (!window)
		{
		lua_actions_setup(lw, menu, lw->window);
		if (lw->tools) lua_actions_setup(lw, nullptr, lw->tools);
		if (lw->full_screen) lua_actions_setup(lw, nullptr, lw->full_screen->window);
		return;
		}
	auto *app = gtk_window_get_application(GTK_WINDOW(window));
	// Rebuild actions together with the Plugins menu so deleted scripts disappear.
	g_auto(GStrv) previous = g_action_group_list_actions(G_ACTION_GROUP(window));
	for (guint i = 0; previous[i]; ++i)
		{
		if (!g_str_has_prefix(previous[i], "main-win-lua-")) continue; // NOTRANSLATE: Action identifier.
		g_action_map_remove_action(G_ACTION_MAP(window), previous[i]);
		g_autofree gchar *detailed = g_strconcat("win.", previous[i], nullptr);
		gchar *empty[] = {nullptr};
		register_accels_for_action(app, detailed, empty);
		}
	g_autoptr(GMenu) scripts = g_menu_new();
	for (const auto &script : lua_actions_list())
		{
		g_autoptr(GSimpleAction) action = g_simple_action_new(script.id.c_str(), nullptr);
		g_object_set_data_full(G_OBJECT(action), "lua-script", g_strdup(script.file.c_str()), g_free);
		g_signal_connect(action, "activate", G_CALLBACK(lua_action_activate), lw);
		g_action_map_add_action(G_ACTION_MAP(window), G_ACTION(action));
		g_autofree gchar *detailed = g_strconcat("win.", script.id.c_str(), nullptr);
		g_menu_append(scripts, script.name.c_str(), detailed);
		auto *keys = get_keyfile_merged();
		g_auto(GStrv) accels = keys ? g_key_file_get_string_list(keys, detailed, "accels", nullptr, nullptr) : nullptr;
		if (!accels) accels = g_new0(gchar *, 1);
		register_accels_for_action(app, detailed, accels);
		}
	if (menu && g_menu_model_get_n_items(G_MENU_MODEL(scripts))) g_menu_append_submenu(menu, _("Lua Scripts"), G_MENU_MODEL(scripts));
}
