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

#include "editors.h"

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unordered_set>
#include <utility>

#include <gio/gio.h>
#include <glib-object.h>

#include "accelerators.h"
#include "actions.h"
#include "filedata.h"
#include "filefilter.h"
#include "intl.h"
#include "main-defines.h"
#include "main.h"
#include "options.h"
#include "pixbuf-util.h"
#include "ui-fileops.h"
#include "ui-utildlg.h"
#include "utilops.h"

namespace
{

struct EditorData;

struct EditorVerboseWindow {
	EditorVerboseWindow(EditorData *ed, const gchar *text);

	void enable_close() const;
	void fill(const gchar *text, gint len) const;
	void progress(const EditorData *ed, const gchar *text) const;
	void watch_channel(int fd);

	GenericDialog *gd;
	GtkWidget *button_close;
	GtkWidget *button_stop;
	GtkWidget *text_view;
	GtkWidget *progress_bar;
	GtkWidget *spinner;
};

struct EditorData {
	EditorFlags flags;
	GPid pid;
	GList *list;
	gint count;
	gint total;
	gboolean stopping;
	std::unique_ptr<EditorVerboseWindow> vw;
	EditorCallback callback;
	gpointer data;
	const EditorDescription *editor;
	gchar *working_directory; /* fallback if no files are given (editor_no_param) */
};

constexpr gint EDITOR_WINDOW_WIDTH = 500;
constexpr gint EDITOR_WINDOW_HEIGHT = 300;

GHashTable *editors = nullptr;
GPtrArray *plugin_accel_actions = nullptr;

void editor_plugin_accels_clear()
{
	if (!plugin_accel_actions)
		{
		return;
		}

	GApplication *default_app = g_application_get_default();
	const char *empty_accels[] = {nullptr};

	if (default_app)
		{
		GtkApplication *app = GTK_APPLICATION(default_app);

		for (guint i = 0; i < plugin_accel_actions->len; i++)
			{
			auto *detailed_action = static_cast<gchar *>(g_ptr_array_index(plugin_accel_actions, i));
			register_accels_for_action(app, detailed_action, const_cast<GStrv>(empty_accels));
			}
		}

	g_ptr_array_set_size(plugin_accel_actions, 0);
}

void editor_plugin_accel_register(const EditorDescription *editor)
{
	if (!editor || editor->disabled || editor->hidden || editor->ignored ||
	    !editor->key || !*editor->key)
		{
		return;
		}

	GApplication *default_app = g_application_get_default();
	if (!default_app)
		{
		return;
		}

	GtkApplication *app = GTK_APPLICATION(default_app);

	if (!plugin_accel_actions)
		{
		plugin_accel_actions = g_ptr_array_new_with_free_func(g_free);
	}

	g_autofree gchar *detailed_action = g_strdup_printf("win.main-win-plugin-run::%s", editor->key);
	GKeyFile *key_file = get_keyfile_merged();
	g_auto(GStrv) accels = key_file ? g_key_file_get_string_list(key_file, detailed_action, "accels", nullptr, nullptr) : nullptr;
	if (!accels)
		{
		accels = editor->hotkey && *editor->hotkey ? g_strsplit(editor->hotkey, ";", -1) : g_new0(gchar *, 1);
		}

	register_accels_for_action(app, detailed_action, accels);
	g_ptr_array_add(plugin_accel_actions, g_strdup(detailed_action));
}

} // namespace

static EditorFlags editor_command_next_start(EditorData *ed);
static EditorFlags editor_command_next_finish(EditorData *ed, gint status);
static EditorFlags editor_command_done(EditorData *ed);

/*
 *-----------------------------------------------------------------------------
 * external editor routines
 *-----------------------------------------------------------------------------
 */

G_DEFINE_TYPE(DesktopFileListItem, desktop_file_list_item, G_TYPE_OBJECT)

static void desktop_file_list_item_finalize(GObject *object)
{
	auto *item = reinterpret_cast<DesktopFileListItem *>(object);
	g_free(item->key);
	g_free(item->name);
	g_free(item->hidden);
	g_free(item->path);

	G_OBJECT_CLASS(desktop_file_list_item_parent_class)->finalize(object);
}

static void desktop_file_list_item_class_init(DesktopFileListItemClass *item_class)
{
	GObjectClass *object_class = G_OBJECT_CLASS(item_class);
	object_class->finalize = desktop_file_list_item_finalize;
}

static void desktop_file_list_item_init(DesktopFileListItem *)
{
}

static DesktopFileListItem *desktop_file_list_item_new(const gchar *key, gboolean disabled,
							const gchar *name, const gchar *hidden, const gchar *path)
{
	auto *item = reinterpret_cast<DesktopFileListItem *>(g_object_new(desktop_file_list_item_get_type(), nullptr));
	item->key = g_strdup(key);
	item->disabled = disabled;
	item->name = g_strdup(name);
	item->hidden = g_strdup(hidden);
	item->path = g_strdup(path);

	return item;
}

GListStore *desktop_file_list;
static gboolean editors_finished = FALSE;

#ifdef G_KEY_FILE_DESKTOP_GROUP
#define DESKTOP_GROUP G_KEY_FILE_DESKTOP_GROUP
#else
#define DESKTOP_GROUP "Desktop Entry" // NOTRANSLATE: Configuration key defined by the file format.
#endif

static void editor_description_free(EditorDescription *editor)
{
	if (!editor) return;

	g_free(editor->key);
	g_free(editor->name);
	g_free(editor->icon);
	g_free(editor->exec);
	g_free(editor->menu_path);
	g_free(editor->hotkey);
	g_free(editor->comment);
	g_list_free_full(editor->ext_list, g_free);
	g_free(editor->file);
	g_free(editor);
}

static GList *editor_mime_types_to_extensions(gchar **mime_types)
{
	GList *list = nullptr;

	// Resolve registered extensions through the MIME database without reading files.
	for (GList *work = filter_get_list(); work; work = work->next)
		{
		const auto *filter = static_cast<const FilterEntry *>(work->data);
		GList *extensions = filter_to_list(filter->extensions);
		for (GList *extension = extensions; extension; extension = extension->next)
			{
			const auto *ext = static_cast<const gchar *>(extension->data);
			g_autofree gchar *filename = g_strconcat("file", ext, nullptr);
			g_autofree gchar *content_type = g_content_type_guess(filename, nullptr, 0, nullptr);
			if (!content_type || g_content_type_is_unknown(content_type)) continue;

			for (gchar **mime_type = mime_types; *mime_type; ++mime_type)
				{
				if (g_content_type_is_mime_type(content_type, *mime_type))
					{
					if (!g_list_find_custom(list, ext, reinterpret_cast<GCompareFunc>(g_ascii_strcasecmp)))
						{
						list = g_list_append(list, g_strdup(ext));
						}
					break;
					}
				}
			}
		g_list_free_full(extensions, g_free);
		}

	return list;
}

gboolean editor_add_desktop_file(const EditorDesktopFile &file)
{
	const gchar *path = file.path.c_str();
	GKeyFile *key_file = file.key_file.get();
	EditorDescription *editor;
	gboolean category_geeqie = FALSE;

	const gchar *key = filename_from_path(path);
	if (is_valid_editor_command(key)) return FALSE; /* the file found earlier wins */

	g_autofree gchar *type = g_key_file_get_string(key_file, DESKTOP_GROUP, "Type", nullptr); // NOTRANSLATE: Configuration key defined by the file format.
	if (!type || strcmp(type, "Application") != 0) // NOTRANSLATE: Desktop-file identifier or external-command diagnostic.
		{
		/* We only consider desktop entries of Application type */
		return FALSE;
		}

	editor = g_new0(EditorDescription, 1);

	editor->key = g_strdup(key);
	editor->file = g_strdup(path);

	g_hash_table_insert(editors, editor->key, editor);

	if (g_key_file_get_boolean(key_file, DESKTOP_GROUP, "Hidden", nullptr) // NOTRANSLATE: Configuration key defined by the file format.
	    || g_key_file_get_boolean(key_file, DESKTOP_GROUP, "NoDisplay", nullptr)) // NOTRANSLATE: Configuration key defined by the file format.
		{
		editor->hidden = TRUE;
		}

	g_auto(GStrv) categories = g_key_file_get_string_list(key_file, DESKTOP_GROUP, "Categories", nullptr, nullptr); // NOTRANSLATE: Configuration key defined by the file format.
	if (categories)
		{
		gboolean found = FALSE;
		gint i;
		for (i = 0; categories[i]; i++)
			{
			/* IMHO "Graphics" is exactly the category that we are interested in, so this does not have to be configurable */
			if (strcmp(categories[i], "Graphics") == 0) // NOTRANSLATE: Desktop-file identifier or external-command diagnostic.
				{
				found = TRUE;
				}
			if (strcmp(categories[i], "X-Geeqie") == 0)
				{
				found = TRUE;
				category_geeqie = TRUE;
				break;
				}
			}
		if (!found) editor->ignored = TRUE;
		}
	else
		{
		editor->ignored = TRUE;
		}

	g_auto(GStrv) only_show_in = g_key_file_get_string_list(key_file, DESKTOP_GROUP, "OnlyShowIn", nullptr, nullptr); // NOTRANSLATE: Configuration key defined by the file format.
	if (only_show_in && !g_strv_contains(only_show_in, "X-Geeqie"))
		{
		editor->ignored = TRUE;
		}

	g_auto(GStrv) not_show_in = g_key_file_get_string_list(key_file, DESKTOP_GROUP, "NotShowIn", nullptr, nullptr); // NOTRANSLATE: Configuration key defined by the file format.
	if (not_show_in && g_strv_contains(not_show_in, "X-Geeqie"))
		{
		editor->ignored = TRUE;
		}


	if (!file.try_exec_available && !editor->hidden && !editor->ignored) editor->hidden = TRUE;

	if (editor->ignored)
		{
		/* ignored editors will be deleted, no need to parse the rest */
		return TRUE;
		}

	editor->name = g_key_file_get_locale_string(key_file, DESKTOP_GROUP, "Name", nullptr, nullptr); // NOTRANSLATE: Configuration key defined by the file format.
	editor->icon = g_key_file_get_string(key_file, DESKTOP_GROUP, "Icon", nullptr); // NOTRANSLATE: Configuration key defined by the file format.

	/* Icon key can be either a full path (absolute with file name extension) or an icon name (without extension) */
	if (editor->icon && !g_path_is_absolute(editor->icon))
		{
		gchar *ext = strrchr(editor->icon, '.');

		if (ext && strlen(ext) == 4 &&
		    (!strcmp(ext, ".png") || !strcmp(ext, ".xpm") || !strcmp(ext, ".svg")))
			{
			log_printf(_("Desktop file '%s' should not include extension in Icon key: '%s'\n"),
				   editor->file, editor->icon);

			// drop extension
			*ext = '\0';
			}
		}
	if (editor->icon && !theme_icon_is_loadable(editor->key, editor->icon))
		{
		g_free(editor->icon);
		editor->icon = nullptr;
		}

	editor->exec = g_key_file_get_string(key_file, DESKTOP_GROUP, "Exec", nullptr); // NOTRANSLATE: Configuration key defined by the file format.

	editor->menu_path = g_key_file_get_string(key_file, DESKTOP_GROUP, "X-Geeqie-Menu-Path", nullptr);
	if (!editor->menu_path) editor->menu_path = g_strdup("PluginsMenu"); // NOTRANSLATE: Desktop-file identifier or external-command diagnostic.

	editor->hotkey = g_key_file_get_string(key_file, DESKTOP_GROUP, "X-Geeqie-Hotkey", nullptr);

	editor->comment = g_key_file_get_string(key_file, DESKTOP_GROUP, "Comment", nullptr); // NOTRANSLATE: Configuration key defined by the file format.

	g_autofree gchar *extensions = g_key_file_get_string(key_file, DESKTOP_GROUP, "X-Geeqie-File-Extensions", nullptr);
	if (extensions)
		editor->ext_list = filter_to_list(extensions);
	else
		{
		g_auto(GStrv) mime_types = g_key_file_get_string_list(key_file, DESKTOP_GROUP, "MimeType", nullptr, nullptr); // NOTRANSLATE: Configuration key defined by the file format.
		if (mime_types)
			{
			editor->ext_list = editor_mime_types_to_extensions(mime_types);
			if (!editor->ext_list) editor->hidden = TRUE;
			}
		}

	if (g_key_file_get_boolean(key_file, DESKTOP_GROUP, "X-Geeqie-Keep-Fullscreen", nullptr)) editor->flags = static_cast<EditorFlags>(editor->flags | EDITOR_KEEP_FS);
	if (g_key_file_get_boolean(key_file, DESKTOP_GROUP, "X-Geeqie-Verbose", nullptr)) editor->flags = static_cast<EditorFlags>(editor->flags | EDITOR_VERBOSE);
	if (g_key_file_get_boolean(key_file, DESKTOP_GROUP, "X-Geeqie-Verbose-Multi", nullptr)) editor->flags = static_cast<EditorFlags>(editor->flags | EDITOR_VERBOSE_MULTI);
	if (g_key_file_get_boolean(key_file, DESKTOP_GROUP, "X-Geeqie-Filter", nullptr)) editor->flags = static_cast<EditorFlags>(editor->flags | EDITOR_DEST);
	editor->expand_groups = g_key_file_get_boolean(key_file, DESKTOP_GROUP, "X-Geeqie-Expand-Groups", nullptr);
	if (g_key_file_get_boolean(key_file, DESKTOP_GROUP, "Terminal", nullptr)) editor->flags = static_cast<EditorFlags>(editor->flags | EDITOR_TERMINAL); // NOTRANSLATE: Configuration key defined by the file format.

	editor->flags = static_cast<EditorFlags>(editor->flags | editor_command_parse(editor, nullptr, FALSE, nullptr));

	if ((editor->flags & EDITOR_NO_PARAM) && !category_geeqie) editor->hidden = TRUE;

	editor->disabled = !path || std::any_of(options->disabled_plugins.cbegin(), options->disabled_plugins.cend(),
	                                        [path](const std::string &plugin){ return plugin == path; });

	editor_plugin_accel_register(editor);

	DesktopFileListItem *item = desktop_file_list_item_new(key, editor->disabled, editor->name,
								 editor->hidden ? _("yes") : _("no"), path);
	g_list_store_append(desktop_file_list, item);
	g_object_unref(item);

	return TRUE;
}

static gboolean editor_remove_desktop_file_cb(gpointer, gpointer value, gpointer)
{
	auto editor = static_cast<EditorDescription *>(value);
	return editor->hidden || editor->ignored;
}

void editor_table_finish()
{
	g_hash_table_foreach_remove(editors, editor_remove_desktop_file_cb, nullptr);
	editors_finished = TRUE;
}

void editor_table_clear()
{
	editor_plugin_accels_clear();

	if (desktop_file_list)
		{
		g_list_store_remove_all(desktop_file_list);
		}
	else
		{
		desktop_file_list = g_list_store_new(desktop_file_list_item_get_type());
		}
	if (editors)
		{
		g_hash_table_destroy(editors);
		}
	editors = g_hash_table_new_full(g_str_hash, g_str_equal, nullptr, reinterpret_cast<GDestroyNotify>(editor_description_free));
	editors_finished = FALSE;
}

static GList *editor_add_desktop_dir(GList *list, const gchar *path, GCancellable *cancellable)
{
	g_autofree gchar *pathl = path_from_utf8(path);
	g_autoptr(GDir) directory = g_dir_open(pathl, 0, nullptr);
	if (!directory) return list;

	while (!g_cancellable_is_cancelled(cancellable))
		{
		const gchar *namel = g_dir_read_name(directory);
		if (!namel) break;

		if (g_str_has_suffix(namel, ".desktop"))
			{
			g_autofree gchar *name = path_to_utf8(namel);
			gchar *dpath = g_build_filename(path, name, NULL);
			list = g_list_prepend(list, dpath);
			}
		}
	return list;
}

std::vector<std::string> editor_get_desktop_dirs()
{
	std::vector<std::string> directories;

	const auto add_directory = [&directories](const gchar *root)
		{
		if (!root || !*root) return;
		g_autofree gchar *path = g_build_filename(root, "applications", nullptr);
		directories.emplace_back(path);
		};

	add_directory(get_rc_dir());
	add_directory(gq_appdir);
	add_directory(xdg_data_home_get());

	const gchar *data_dirs = g_getenv("XDG_DATA_DIRS");
	if (data_dirs && *data_dirs)
		{
		g_autofree gchar *utf8 = path_to_utf8(data_dirs);
		g_auto(GStrv) roots = g_strsplit(utf8, G_SEARCHPATH_SEPARATOR_S, 0);
		for (guint i = 0; roots[i]; ++i) add_directory(roots[i]);
		}
#ifndef _WIN32
	else
		{
		add_directory("/usr/share");
		}
#endif
	return directories;
}

EditorDesktopFiles editor_load_desktop_files(const std::vector<std::string> &directories, GCancellable *cancellable)
{
	EditorDesktopFiles files;
	for (const auto &directory : directories)
		{
		if (g_cancellable_is_cancelled(cancellable)) break;
		GList *paths = editor_add_desktop_dir(nullptr, directory.c_str(), cancellable);
		for (GList *work = paths; work && !g_cancellable_is_cancelled(cancellable); work = work->next)
			{
			EditorDesktopFile file;
			file.path = static_cast<const gchar *>(work->data);
			file.key_file.reset(g_key_file_new());
			if (!g_key_file_load_from_file(file.key_file.get(), file.path.c_str(), G_KEY_FILE_NONE, nullptr)) continue;

			g_autofree gchar *try_exec = g_key_file_get_string(file.key_file.get(), DESKTOP_GROUP, "TryExec", nullptr); // NOTRANSLATE: Configuration key defined by the file format.
			if (try_exec)
				{
				g_autofree gchar *executable = g_find_program_in_path(try_exec);
				file.try_exec_available = executable != nullptr;
				}
#ifdef _WIN32
			g_auto(GStrv) required = g_key_file_get_string_list(file.key_file.get(), DESKTOP_GROUP, "X-Geeqie-Windows-Requires", nullptr, nullptr);
			for (guint i = 0; required && required[i] && file.try_exec_available; ++i)
				{
				g_auto(GStrv) alternatives = g_strsplit(required[i], "|", -1);
				file.try_exec_available = std::any_of(alternatives, alternatives + g_strv_length(alternatives), [](const gchar *program)
					{
					g_autofree gchar *executable = g_find_program_in_path(program);
					return executable != nullptr;
					});
				}
#endif
			files.push_back(std::move(file));
			}
		g_list_free_full(paths, g_free);
		}
	return files;
}

std::vector<std::string> editor_get_disabled_plugins()
{
	if (!desktop_file_list) return {};

	std::vector<std::string> result;
	const guint count = g_list_model_get_n_items(G_LIST_MODEL(desktop_file_list));
	for (guint position = 0; position < count; position++)
	{
		g_autoptr(GObject) object = static_cast<GObject *>(g_list_model_get_item(G_LIST_MODEL(desktop_file_list), position));
		auto *item = reinterpret_cast<DesktopFileListItem *>(object);
		if (item->disabled)
			{
			result.emplace_back(item->path);
			}
		}

	return result;
}

static void editor_list_add_cb(gpointer, gpointer value, gpointer data)
{
	auto editor = static_cast<EditorDescription *>(value);

	if (editor->disabled) return;

	/* do not show the special commands in any list, they are called explicitly */
	if (strcmp(editor->key, CMD_COPY) == 0 ||
	    strcmp(editor->key, CMD_MOVE) == 0 ||
	    strcmp(editor->key, CMD_RENAME) == 0 ||
	    strcmp(editor->key, CMD_DELETE) == 0 ||
	    strcmp(editor->key, CMD_FOLDER) == 0) return;

	auto *list = static_cast<EditorsList *>(data);
	list->push_back(editor);
}

EditorsList editor_list_get()
{
	if (!editors_finished) return {};

	EditorsList editors_list;
	g_hash_table_foreach(editors, editor_list_add_cb, &editors_list);

	static const auto editor_sort = [](const EditorDescription *a, const EditorDescription *b)
	{
		gint ret = strcmp(a->menu_path, b->menu_path);
		if (ret != 0) return ret < 0;

		g_autofree gchar *caseless_name_a = g_utf8_casefold(a->name, -1);
		g_autofree gchar *caseless_name_b = g_utf8_casefold(b->name, -1);
		g_autofree gchar *collate_key_a = g_utf8_collate_key_for_filename(caseless_name_a, -1);
		g_autofree gchar *collate_key_b = g_utf8_collate_key_for_filename(caseless_name_b, -1);

		return g_strcmp0(collate_key_a, collate_key_b) < 0;
	};
	std::sort(editors_list.begin(), editors_list.end(), editor_sort);

	return editors_list;
}

void editor_plugin_accels_reload()
{
	editor_plugin_accels_clear();
	for (const EditorDescription *editor : editor_list_get())
		{
		editor_plugin_accel_register(editor);
		}
}

/* ------------------------------ */


static void editor_data_free(EditorData *ed)
{
	g_free(ed->working_directory);
	delete ed;
}

static void editor_verbose_window_close(GenericDialog *gd, gpointer data)
{
	auto ed = static_cast<EditorData *>(data);

	generic_dialog_close(gd);
	ed->vw.reset();
	if (!ed->pid) editor_data_free(ed); /* the process has already terminated */
}

static void editor_verbose_window_stop(GenericDialog *, gpointer data)
{
	auto ed = static_cast<EditorData *>(data);
	ed->stopping = TRUE;
	ed->count = 0;
	if (ed->vw) ed->vw->progress(ed, _("stopping…"));
}

void EditorVerboseWindow::enable_close() const
{
	gd->cancel_cb = editor_verbose_window_close;

	gtk_spinner_stop(GTK_SPINNER(spinner));
	gtk_widget_set_sensitive(button_stop, FALSE);
	gtk_widget_set_sensitive(button_close, TRUE);
}

EditorVerboseWindow::EditorVerboseWindow(EditorData *ed, const gchar *text)
{
	gd = file_util_gen_dlg(_("Edit command results"), "editor_results",
	                       nullptr, FALSE,
	                       nullptr, ed);
	g_autofree gchar *buf = g_strdup_printf(_("Output of %s"), text);
	generic_dialog_add_message(gd, nullptr, buf, nullptr, FALSE);
	button_stop = generic_dialog_add_button(gd, GQ_ICON_STOP, nullptr,
	                                        editor_verbose_window_stop, FALSE);
	gtk_widget_set_sensitive(button_stop, FALSE);

	button_close = generic_dialog_add_button(gd, GQ_ICON_CLOSE, _("Close"),
	                                         editor_verbose_window_close, TRUE);
	gtk_widget_set_sensitive(button_close, FALSE);

	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled), true);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
				       GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_hexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(gd->vbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(gd->vbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	if (gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(gd->vbox))) == GTK_ORIENTATION_HORIZONTAL)
		{
		gtk_widget_set_margin_end(scrolled, 5);
		}
	else
		{
		gtk_widget_set_margin_bottom(scrolled, 5);
		}
	gtk_box_append(GTK_BOX(gd->vbox), scrolled);

	text_view = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(text_view), FALSE);
	gtk_widget_set_size_request(text_view, EDITOR_WINDOW_WIDTH, EDITOR_WINDOW_HEIGHT);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), text_view);

	GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_append(GTK_BOX(gd->vbox), hbox);

	progress_bar = gtk_progress_bar_new();
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_bar), 0.0);
	gtk_widget_set_hexpand(progress_bar, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(progress_bar, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(hbox), progress_bar);
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_bar), "");
	gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress_bar), TRUE);

	spinner = gtk_spinner_new();
	gtk_spinner_start(GTK_SPINNER(spinner));
	gtk_box_append(GTK_BOX(hbox), spinner);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

void EditorVerboseWindow::fill(const gchar *text, gint len) const
{
	GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view));

	GtkTextIter iter;
	gtk_text_buffer_get_iter_at_offset(buffer, &iter, -1);

	gtk_text_buffer_insert(buffer, &iter, text, len);
}

void EditorVerboseWindow::progress(const EditorData *ed, const gchar *text) const
{
	if (ed->total)
		{
		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_bar), static_cast<gdouble>(ed->count) / ed->total);
		}

	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_bar), text ? text : "");
}

static gboolean editor_verbose_io_cb(GIOChannel *source, GIOCondition condition, gpointer data)
{
	// A short-lived command can close the pipe before its output is read.
	if (condition & G_IO_IN)
		{
		auto *vw = static_cast<EditorVerboseWindow *>(data);
		gchar buf[512];
		gsize count;

		while (g_io_channel_read_chars(source, buf, sizeof(buf), &count, nullptr) == G_IO_STATUS_NORMAL)
			{
			if (!g_utf8_validate(buf, count, nullptr))
				{
				g_autofree gchar *utf8 = g_locale_to_utf8(buf, count, nullptr, nullptr, nullptr);
				vw->fill(utf8 ? utf8 : "Error converting text to valid utf8\n", -1); // NOTRANSLATE: Desktop-file identifier or external-command diagnostic.
				}
			else
				{
				vw->fill(buf, count);
				}
#ifdef _WIN32
			// Win32 pipe channels use a blocking reader thread.
			return G_SOURCE_CONTINUE;
#endif
			}
		}

	if (condition & (G_IO_ERR | G_IO_HUP))
		{
		g_io_channel_shutdown(source, TRUE, nullptr);
		return FALSE;
		}

	return TRUE;
}

void EditorVerboseWindow::watch_channel(int fd)
{
#ifdef _WIN32
	g_autoptr(GIOChannel) channel = g_io_channel_win32_new_fd(fd);
#else
	g_autoptr(GIOChannel) channel = g_io_channel_unix_new(fd);
	g_io_channel_set_flags(channel, G_IO_FLAG_NONBLOCK, nullptr);
#endif
	g_io_channel_set_encoding(channel, nullptr, nullptr);
#ifdef _WIN32
	// Read only what the Win32 channel's reader thread has made available.
	g_io_channel_set_buffered(channel, FALSE);
#endif

	g_io_add_watch_full(channel, G_PRIORITY_HIGH, static_cast<GIOCondition>(G_IO_IN | G_IO_ERR | G_IO_HUP),
	                    editor_verbose_io_cb, this, nullptr);
}

enum PathType {
	PATH_FILE,
	PATH_FILE_URL,
	PATH_DEST
};


static gchar *editor_command_path_parse(const FileData *fd, gboolean consider_sidecars, PathType type, const EditorDescription *editor)
{
	const gchar *p = nullptr;

	DEBUG_LOG(DebugCategory::EXTERNAL, 3, "editor_command_path_parse: %s %d %d %s", fd->path, consider_sidecars, type, editor->key); // NOTRANSLATE: Diagnostic message.

	if (type == PATH_FILE || type == PATH_FILE_URL)
		{
		if (!editor->ext_list ||
		    g_list_find_custom(editor->ext_list, fd->extension, reinterpret_cast<GCompareFunc>(g_ascii_strcasecmp)))
			{
			p = fd->path;
			}
		else
			{
			static const auto file_data_compare_ext = [](gconstpointer data, gconstpointer user_data)
				{
				return g_ascii_strcasecmp(static_cast<const FileData *>(data)->extension, static_cast<const gchar *>(user_data));
				};

			for (GList *work = editor->ext_list; work; work = work->next)
				{
				auto *ext = static_cast<gchar *>(work->data);

				if (strcmp(ext, "*") == 0)
					{
					p = fd->path;
					break;
					}

				if (consider_sidecars)
					{
					GList *work2 = g_list_find_custom(fd->sidecar_files, ext, file_data_compare_ext);
					if (work2)
						{
						auto *sfd = static_cast<FileData *>(work2->data);
						if (sfd->path)
							{
							p = sfd->path;
							break;
							}
						}
					}
				}

			if (!p) return nullptr;
			}
		}
	else if (type == PATH_DEST)
		{
		if (fd->change && fd->change->dest)
			p = fd->change->dest;
		else
			p = "";
		}

	g_assert(p);

	g_autofree gchar *file_path = path_from_utf8(p);
	if (file_path && !file_path[0]) /* empty string case */
		{
		g_clear_pointer(&file_path, g_free);
		}
	// Escape reserved URI characters after converting to the filename encoding.
	gchar *pathl = file_path && type == PATH_FILE_URL
	               ? g_filename_to_uri(file_path, nullptr, nullptr)
	               : g_steal_pointer(&file_path);

	DEBUG_LOG(DebugCategory::EXTERNAL, 3, "editor_command_path_parse: return %s", pathl); // NOTRANSLATE: Diagnostic message.
	return pathl;
}

struct CommandBuilder
{
	~CommandBuilder()
	{
		if (!str) return;

		g_string_free(str, TRUE);
	}

	void init()
	{
		if (str) return;

		str = g_string_new("");
	}

	void append(const gchar *val)
	{
		if (!str) return;

		str = g_string_append(str, val);
	}

	void append_c(gchar c)
	{
		if (!str) return;

		str = g_string_append_c(str, c);
	}

	void append_quoted(const char *s, gboolean single_quotes, gboolean double_quotes)
	{
		if (!str) return;

		if (!single_quotes)
			{
			if (!double_quotes)
				str = g_string_append_c(str, '\'');
			else
				str = g_string_append(str, "\"'");
			}

		for (const char *p = s; *p != '\0'; p++)
			{
			if (*p == '\'')
				str = g_string_append(str, "'\\''");
			else
				str = g_string_append_c(str, *p);
			}

		if (!single_quotes)
			{
			if (!double_quotes)
				str = g_string_append_c(str, '\'');
			else
				str = g_string_append(str, "'\"");
			}
	}

	gchar *get_command()
	{
		if (!str) return nullptr;

		auto command = g_string_free(str, FALSE);
		str = nullptr;
		return command;
	}

private:
	GString *str{nullptr};
};


EditorFlags editor_command_parse(const EditorDescription *editor, GList *list, gboolean consider_sidecars, gchar **output)
{
	auto flags = static_cast<EditorFlags>(0);
	const gchar *p;
	CommandBuilder result;
	gboolean escape = FALSE;
	gboolean single_quotes = FALSE;
	gboolean double_quotes = FALSE;

	DEBUG_LOG(DebugCategory::EXTERNAL, 3, "editor_command_parse: %s %d %d", editor->key, consider_sidecars, !!output); // NOTRANSLATE: Diagnostic message.

	if (output)
		{
		*output = nullptr;
		result.init();
		}

	if (editor->exec == nullptr || editor->exec[0] == '\0')
		{
		return static_cast<EditorFlags>(flags | EDITOR_ERROR_EMPTY);
		}

	if (editor->expand_groups && (editor->flags & EDITOR_DEST)) return EDITOR_ERROR_INCOMPATIBLE;

	p = editor->exec;
	/* skip leading whitespaces if any */
	while (g_ascii_isspace(*p)) p++;

	/* command */

	while (*p)
		{
		if (escape)
			{
			escape = FALSE;
			result.append_c(*p);
			}
		else if (*p == '\\')
			{
			if (!single_quotes) escape = TRUE;
			result.append_c(*p);
			}
		else if (*p == '\'')
			{
			result.append_c(*p);
			if (!single_quotes && !double_quotes)
				single_quotes = TRUE;
			else if (single_quotes)
				single_quotes = FALSE;
			}
		else if (*p == '"')
			{
			result.append_c(*p);
			if (!single_quotes && !double_quotes)
				double_quotes = TRUE;
			else if (double_quotes)
				double_quotes = FALSE;
			}
		else if (*p == '%' && p[1])
			{
			p++;

			switch (*p)
				{
				case 'f': /* single file */
				case 'u': /* single url */
					if (editor->expand_groups) return EDITOR_ERROR_INCOMPATIBLE;
					flags = static_cast<EditorFlags>(flags | EDITOR_FOR_EACH);
					if (flags & EDITOR_SINGLE_COMMAND)
						{
						return static_cast<EditorFlags>(flags | EDITOR_ERROR_INCOMPATIBLE);
						}
					if (list)
						{
						/* use the first file from the list */
						if (!list->data)
							{
							return static_cast<EditorFlags>(flags | EDITOR_ERROR_NO_FILE);
							}

						PathType path_type = (*p == 'f') ? PATH_FILE : PATH_FILE_URL;
						g_autofree gchar *pathl = editor_command_path_parse(static_cast<FileData *>(list->data),
						                                                    consider_sidecars,
						                                                    path_type,
						                                                    editor);
						if (!output)
							{
							/* just testing, check also the rest of the list (like with F and U)
							   any matching file is OK */
							GList *work = list->next;

							while (!pathl && work)
								{
								pathl = editor_command_path_parse(static_cast<FileData *>(work->data),
								                                  consider_sidecars,
								                                  path_type,
								                                  editor);
								work = work->next;
								}
							}

						if (!pathl)
							{
							return static_cast<EditorFlags>(flags | EDITOR_ERROR_NO_FILE);
							}
						result.append_quoted(pathl, single_quotes, double_quotes);
						}
					break;

				case 'F':
				case 'U':
					flags = static_cast<EditorFlags>(flags | EDITOR_SINGLE_COMMAND);
					if (flags & (EDITOR_FOR_EACH | EDITOR_DEST))
						{
						return static_cast<EditorFlags>(flags | EDITOR_ERROR_INCOMPATIBLE);
						}

					if (list)
						{
						// Expand only opted-in plugins; preserve the legacy selection otherwise.
						std::vector<const FileData *> files;
						std::unordered_set<std::string> seen;
						const bool expand = editor->expand_groups && consider_sidecars;
						const auto append = [&](const FileData *fd)
							{
							if (fd && (!expand || seen.emplace(fd->path).second)) files.push_back(fd);
							};
						for (GList *work = list; work; work = work->next)
							{
							auto *fd = static_cast<FileData *>(work->data);
							if (!fd) continue;
							if (expand && fd->parent) fd = fd->parent;
							append(fd);
							if (expand)
								{
								for (GList *sidecar = fd->sidecar_files; sidecar; sidecar = sidecar->next)
									append(static_cast<FileData *>(sidecar->data));
								}
							}
						gboolean ok = FALSE;
						PathType path_type = (*p == 'F') ? PATH_FILE : PATH_FILE_URL;

						for (const auto *fd : files)
							{
							g_autofree gchar *pathl = editor_command_path_parse(fd,
							                                                    expand ? FALSE : consider_sidecars,
							                                                    path_type,
							                                                    editor);
							if (pathl)
								{
								if (ok) result.append_c(' ');
								ok = TRUE;
								result.append_quoted(pathl, single_quotes, double_quotes);
								}
							}
						if (!ok)
							{
							return static_cast<EditorFlags>(flags | EDITOR_ERROR_NO_FILE);
							}
						}
					break;
				case 'i':
					if (editor->icon && *editor->icon)
						{
						result.append("--icon ");
						result.append_quoted(editor->icon, single_quotes, double_quotes);
						}
					break;
				case 'c':
					result.append_quoted(editor->name, single_quotes, double_quotes);
					break;
				case 'k':
					result.append_quoted(editor->file, single_quotes, double_quotes);
					break;
				case '%':
					/* %% = % escaping */
					result.append_c(*p);
					break;
				case 'd':
				case 'D':
				case 'n':
				case 'N':
				case 'v':
				case 'm':
					/* deprecated according to spec, ignore */
					break;
				default:
					return static_cast<EditorFlags>(flags | EDITOR_ERROR_SYNTAX);
				}
			}
		else
			{
			result.append_c(*p);
			}
		p++;
		}

	if (!(flags & (EDITOR_FOR_EACH | EDITOR_SINGLE_COMMAND))) flags = static_cast<EditorFlags>(flags | EDITOR_NO_PARAM);
	if (editor->expand_groups && !(flags & EDITOR_SINGLE_COMMAND)) return static_cast<EditorFlags>(flags | EDITOR_ERROR_INCOMPATIBLE);

	if (output)
		{
		*output = result.get_command();
		DEBUG_LOG(DebugCategory::EXTERNAL, 3, "Editor cmd: %s", *output); // NOTRANSLATE: Diagnostic message.
		}

	return flags;
}


static void editor_child_exit_cb(GPid pid, gint status, gpointer data)
{
	auto ed = static_cast<EditorData *>(data);
	g_spawn_close_pid(pid);
	ed->pid = 0;

	editor_command_next_finish(ed, status);
}


static EditorFlags editor_command_one(EditorData *ed)
{
	g_autofree gchar *command = nullptr;
	auto *fd = static_cast<FileData *>((ed->flags & EDITOR_NO_PARAM) ? nullptr : ed->list->data);
	GPid pid;
	gint standard_output;
	gint standard_error;
	gboolean ok;

	ed->pid = 0;
	ed->flags = static_cast<EditorFlags>(ed->editor->flags | editor_command_parse(ed->editor, ed->list, TRUE, &command));

	ok = !editor_errors(ed->flags);

	if (ok)
		{
		ok = (options->shell.path && *options->shell.path);
		if (!ok) log_printf("ERROR: empty shell command\n");

		if (ok)
			{
#ifdef _WIN32
			ok = g_file_test(options->shell.path, G_FILE_TEST_IS_REGULAR);
#else
			ok = (access(options->shell.path, X_OK) == 0);
#endif
			if (!ok) log_printf("ERROR: cannot execute shell command '%s'\n", options->shell.path);
			}

		if (!ok) ed->flags = static_cast<EditorFlags>(ed->flags | EDITOR_ERROR_CANT_EXEC);
		}

	if (ok)
		{
		gchar *args[4];
		guint n = 0;

		g_autofree gchar *working_directory = fd ? remove_level_from_path(fd->path) : g_strdup(ed->working_directory);
		args[n++] = options->shell.path;
		if (options->shell.options && *options->shell.options)
			args[n++] = options->shell.options;
		args[n++] = command;
		args[n] = nullptr;

		if ((ed->flags & EDITOR_DEST) && fd && fd->change && fd->change->dest) /** @FIXME error handling */
			{
			g_setenv("GEEQIE_DESTINATION", fd->change->dest, TRUE);
			}
		else
			{
			g_unsetenv("GEEQIE_DESTINATION");
			}

		ok = g_spawn_async_with_pipes(working_directory, args, nullptr,
		                              G_SPAWN_DO_NOT_REAP_CHILD, /* GSpawnFlags */
		                              nullptr, nullptr,
		                              &pid,
		                              nullptr,
		                              ed->vw ? &standard_output : nullptr,
		                              ed->vw ? &standard_error : nullptr,
		                              nullptr);

		if (!ok) ed->flags = static_cast<EditorFlags>(ed->flags | EDITOR_ERROR_CANT_EXEC);
		}

	if (ok)
		{
		g_child_watch_add(pid, editor_child_exit_cb, ed);
		ed->pid = pid;
		}

	if (ed->vw)
		{
		if (!ok)
			{
			g_autofree gchar *buf = g_strdup_printf(_("Failed to run command:\n%s\n"), ed->editor->file);

			ed->vw->fill(buf, -1);
			}
		else
			{
			ed->vw->watch_channel(standard_output);
			ed->vw->watch_channel(standard_error);
			}
		}

	return static_cast<EditorFlags>(editor_errors(ed->flags));
}

static EditorFlags editor_command_next_start(EditorData *ed)
{
	if (ed->vw) ed->vw->fill("\n", 1);

	if ((ed->list || (ed->flags & EDITOR_NO_PARAM)) && ed->count < ed->total)
		{
		FileData *fd;
		EditorFlags error;

		fd = static_cast<FileData *>((ed->flags & EDITOR_NO_PARAM) ? nullptr : ed->list->data);

		if (ed->vw)
			{
			ed->vw->progress(ed, ((ed->flags & EDITOR_FOR_EACH) && fd) ? fd->path : _("running…"));
			}
		ed->count++;

		error = editor_command_one(ed);
		if (!error && ed->vw)
			{
			gtk_widget_set_sensitive(ed->vw->button_stop, ed->list != nullptr);
			if ((ed->flags & EDITOR_FOR_EACH) && fd)
				{
				ed->vw->fill(fd->path, -1);
				ed->vw->fill("\n", 1);
				}
			}

		if (!error)
			return static_cast<EditorFlags>(0);

		/* command was not started, call the finish immediately */
		return editor_command_next_finish(ed, 0);
		}

	/* everything is done */
	return editor_command_done(ed);
}

static EditorFlags editor_command_next_finish(EditorData *ed, gint status)
{
	gint cont = ed->stopping ? EDITOR_CB_SKIP : EDITOR_CB_CONTINUE;

	if (status)
		ed->flags = static_cast<EditorFlags>(ed->flags | EDITOR_ERROR_STATUS);

	if (ed->flags & EDITOR_FOR_EACH)
		{
		/* handle the first element from the list */
		g_autoptr(FileDataList) fd_element = ed->list;

		ed->list = g_list_remove_link(ed->list, fd_element);
		if (ed->callback)
			{
			cont = ed->callback(ed->list ? ed : nullptr, ed->flags, fd_element, ed->data);
			if (ed->stopping && cont == EDITOR_CB_CONTINUE) cont = EDITOR_CB_SKIP;
			}
		}
	else
		{
		/* handle whole list */
		if (ed->callback)
			cont = ed->callback(nullptr, ed->flags, ed->list, ed->data);
		file_data_list_free(ed->list);
		ed->list = nullptr;
		}

	switch (cont)
		{
		case EDITOR_CB_SUSPEND:
		return static_cast<EditorFlags>(editor_errors(ed->flags));
		case EDITOR_CB_SKIP:
			return editor_command_done(ed);
		default:
			break;
		}

	return editor_command_next_start(ed);
}

static EditorFlags editor_command_done(EditorData *ed)
{
	EditorFlags flags;

	if (ed->vw)
		{
		ed->vw->progress(ed, (ed->count == ed->total) ? _("done") : _("stopped by user"));
		ed->vw->enable_close();
		}

	/* free the not-handled items */
	if (ed->list)
		{
		ed->flags = static_cast<EditorFlags>(ed->flags | EDITOR_ERROR_SKIPPED);
		if (ed->callback) ed->callback(nullptr, ed->flags, ed->list, ed->data);
		file_data_list_free(ed->list);
		ed->list = nullptr;
		}

	ed->count = 0;

	flags = static_cast<EditorFlags>(editor_errors(ed->flags));

	if (!ed->vw) editor_data_free(ed);

	return flags;
}

void editor_resume(gpointer ed)
{
 	editor_command_next_start(reinterpret_cast<EditorData *>(ed));
}

void editor_skip(gpointer ed)
{
	editor_command_done(static_cast<EditorData *>(ed));
}

static EditorFlags editor_command_start(const EditorDescription *editor, GList *list, const gchar *working_directory, EditorCallback cb, gpointer data)
{
	EditorFlags flags = editor->flags;

	if (editor_errors(flags)) return static_cast<EditorFlags>(editor_errors(flags));

	auto *ed = new EditorData();
	ed->list = filelist_copy(list);
	ed->flags = flags;
	ed->editor = editor;
	ed->total = (flags & (EDITOR_SINGLE_COMMAND | EDITOR_NO_PARAM)) ? 1 : g_list_length(list);
	ed->callback = cb;
	ed->data = data;
	ed->working_directory = g_strdup(working_directory);

	if ((flags & EDITOR_VERBOSE_MULTI) && list && list->next)
		flags = static_cast<EditorFlags>(flags | EDITOR_VERBOSE);

	if (flags & EDITOR_VERBOSE)
		ed->vw = std::make_unique<EditorVerboseWindow>(ed, editor->name);

	editor_command_next_start(ed);
	/* errors from editor_command_next_start will be handled via callback */
	return static_cast<EditorFlags>(editor_errors(flags));
}

EditorDescription *get_editor_by_command(const gchar *key)
{
	if (!editors || !key) return nullptr;
	return static_cast<EditorDescription *>(g_hash_table_lookup(editors, key));
}

bool is_valid_editor_command(const gchar *key)
{
	return get_editor_by_command(key) != nullptr;
}

EditorFlags start_editor_from_filelist_full(const gchar *key, GList *list, const gchar *working_directory, EditorCallback cb, gpointer data)
{
	EditorDescription *editor = get_editor_by_command(key);
	if (!editor) return EDITOR_ERROR_EMPTY;

	if (!list && !(editor->flags & EDITOR_NO_PARAM)) return EDITOR_ERROR_NO_FILE;

	EditorFlags error = editor_command_parse(editor, list, TRUE, nullptr);
	if (editor_errors(error)) return error;

	error = static_cast<EditorFlags>(error | editor_command_start(editor, list, working_directory, cb, data));

	if (editor_errors(error))
		{
		g_autofree gchar *text = g_strdup_printf(_("%s\n\"%s\""), editor_get_error_str(error), editor->file);

		file_util_warning_dialog(_("Invalid editor command"), text, GQ_ICON_DIALOG_ERROR, nullptr);
		}

	return static_cast<EditorFlags>(editor_errors(error));
}

EditorFlags start_editor_from_filelist(const gchar *key, GList *list)
{
	return start_editor_from_filelist_full(key, list, nullptr, nullptr, nullptr);
}

EditorFlags start_editor_from_file_full(const gchar *key, FileData *fd, EditorCallback cb, gpointer data)
{
	GList *list;
	EditorFlags error;

	if (!fd) return static_cast<EditorFlags>(FALSE);

	list = g_list_append(nullptr, fd);
	error = start_editor_from_filelist_full(key, list, nullptr, cb, data);
	g_list_free(list);
	return error;
}

EditorFlags start_editor_from_file(const gchar *key, FileData *fd)
{
	return start_editor_from_file_full(key, fd, nullptr, nullptr);
}

EditorFlags start_editor(const gchar *key, const gchar *working_directory)
{
	return start_editor_from_filelist_full(key, nullptr, working_directory, nullptr, nullptr);
}

gboolean editor_window_flag_set(const gchar *key)
{
	EditorDescription *editor = get_editor_by_command(key);
	if (!editor) return TRUE;

	return !!(editor->flags & EDITOR_KEEP_FS);
}

gboolean editor_is_filter(const gchar *key)
{
	EditorDescription *editor = get_editor_by_command(key);
	if (!editor) return TRUE;

	return !!(editor->flags & EDITOR_DEST);
}

gboolean editor_no_param(const gchar *key)
{
	EditorDescription *editor = get_editor_by_command(key);
	if (!editor) return FALSE;

	return !!(editor->flags & EDITOR_NO_PARAM);
}

gboolean editor_blocks_file(const gchar *key)
{
	EditorDescription *editor = get_editor_by_command(key);
	if (!editor) return FALSE;

	/* Decide if the image file should be blocked during editor execution
	   Editors like gimp can be used long time after the original file was
	   saved, for editing unrelated files.
	   %f vs. %F seems to be a good heuristic to detect this kind of editors.
	*/

	return !(editor->flags & EDITOR_SINGLE_COMMAND);
}

const gchar *editor_get_error_str(EditorFlags flags)
{
	if (flags & EDITOR_ERROR_EMPTY) return _("Editor template is empty.");
	if (flags & EDITOR_ERROR_SYNTAX) return _("Editor template has incorrect syntax.");
	if (flags & EDITOR_ERROR_INCOMPATIBLE) return _("Editor template uses incompatible macros.");
	if (flags & EDITOR_ERROR_NO_FILE) return _("Can't find matching file type.");
	if (flags & EDITOR_ERROR_CANT_EXEC) return _("Can't execute external editor.");
	if (flags & EDITOR_ERROR_STATUS) return _("External editor returned error status.");
	if (flags & EDITOR_ERROR_SKIPPED) return _("File was skipped.");
	return _("Unknown error.");
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
