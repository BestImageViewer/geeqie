/*
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Authors: Vladimir Nadvornik, Laurent Monin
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

#include "window.h"

#include <cstdio>
#include <cstring>

#include <gdk/gdk.h>
#include <gio/gio.h>
#include <glib-object.h>

#include <config.h>

#ifdef G_OS_UNIX
#include <fcntl.h>
#include <unistd.h>

#include <gio/gdesktopappinfo.h>
#include <gio/gunixfdlist.h>
#endif

#include "intl.h"
#include "log.h"
#include "main-defines.h"
#include "main.h"
#include "misc.h"
#include "options.h"
#include "ui-fileops.h"
#include "ui-help.h"
#include "ui-misc.h"
#include "ui-utildlg.h"

GtkWidget *window_new(const gchar *role, const gchar *icon, const gchar *subtitle)
{
	GApplication *app = g_application_get_default();

	GtkWidget *window = gtk_application_window_new(GTK_APPLICATION(app));
	if (!window) return nullptr;

	g_autofree gchar *title = nullptr;
	if (subtitle)
		{
		title = g_strdup_printf("%s - %s", subtitle, GQ_APPNAME);
		}
	else
		{
		title = g_strdup(GQ_APPNAME);
		}

	gtk_window_set_title(GTK_WINDOW(window), title);

	// Retain only fixed technical classifications, never titles or arbitrary roles.
	for (const char *known : {"view", "dupe", "search", "fullscreen"}) // NOTRANSLATE: Diagnostic window types.
		if (g_strcmp0(role, known) == 0)
			g_object_set_data(G_OBJECT(window), "diagnostic-window-type", const_cast<char *>(known)); // NOTRANSLATE: Object data key.
	gtk_window_set_icon_name(GTK_WINDOW(window), icon ? icon : "org.geeqie.Geeqie");

	if (options->hide_window_decorations)
		{
		gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
		}

	return window;
}

const char *window_get_diagnostic_type(GtkWidget *window)
{
	return static_cast<const char *>(g_object_get_data(G_OBJECT(window), "diagnostic-window-type")); // NOTRANSLATE: Object data key.
}

static gboolean window_escape_key_cb(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state, gpointer data)
{
	if (keyval != GDK_KEY_Escape || (state & gtk_accelerator_get_default_mod_mask())) return FALSE;

	gtk_window_close(GTK_WINDOW(data));
	return TRUE;
}

void window_close_on_escape(GtkWidget *window, GtkPropagationPhase phase)
{
	GtkEventController *controller = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(controller, phase);
	g_signal_connect(controller, "key-pressed", G_CALLBACK(window_escape_key_cb), window);
	gtk_widget_add_controller(window, controller);
}

gboolean window_maximized(GtkWidget *window)
{
	return window && gtk_window_is_maximized(GTK_WINDOW(window));
}

/*
 *-----------------------------------------------------------------------------
 * Open browser with the help Documentation
 *-----------------------------------------------------------------------------
 */

static void help_browser_run(const gchar *path)
{
	g_autoptr(GError) error = nullptr;
	g_autofree char *uri = nullptr;

	if (!g_path_is_absolute(path) && g_uri_is_valid(path, G_URI_FLAGS_NONE, nullptr))
		{
		uri = g_strdup(path);
		}
	else
		{
		uri = g_filename_to_uri(path, nullptr, &error);
		}

	if (uri == nullptr)
		{
		log_printf("Error converting '%s' to URI: %s\n", path, error ? error->message : "unknown error"); // NOTRANSLATE: Diagnostic message.

		return;
		}

	g_app_info_launch_default_for_uri(uri, nullptr, &error);

	if (error)
		{
		log_printf("Error opening %s in the default browser\n", error->message); // NOTRANSLATE: Diagnostic message.
		}
}

#ifdef G_OS_UNIX
gchar *help_browser_portal_id(GAppInfo *browser)
{
	if (!G_IS_DESKTOP_APP_INFO(browser)) return nullptr;
	auto *desktop = G_DESKTOP_APP_INFO(browser);
	g_autofree gchar *flatpak = g_desktop_app_info_get_string(desktop, "X-Flatpak"); // NOTRANSLATE: Desktop entry key.
	if (flatpak && *flatpak) return g_steal_pointer(&flatpak);
	g_autofree gchar *snap = g_desktop_app_info_get_string(desktop, "X-SnapInstanceName"); // NOTRANSLATE: Desktop entry key.
	return snap && *snap ? g_strconcat("snap.", snap, nullptr) : nullptr; // NOTRANSLATE: Portal application ID prefix.
}

namespace
{

struct HelpExport
{
	gchar *directory;
	gchar *key;
	gchar *app_id;
	GAppInfo *browser;

	~HelpExport()
	{
		g_free(directory);
		g_free(key);
		g_free(app_id);
		g_object_unref(browser);
	}
};

void help_export_worker(GTask *task, gpointer, gpointer task_data, GCancellable *)
{
	auto *request = static_cast<HelpExport *>(task_data);
	g_autoptr(GError) error = nullptr;
	g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
	if (!bus)
		{
		g_task_return_error(task, g_steal_pointer(&error));
		return;
		}

	// Export only the manual, never its installation prefix or other user files.
	const int fd = open(request->directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0)
		{
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot open manual directory"); // NOTRANSLATE: Diagnostic message.
		return;
		}
	g_autoptr(GUnixFDList) fds = g_unix_fd_list_new();
	const int handle = g_unix_fd_list_append(fds, fd, &error);
	close(fd);
	if (handle < 0)
		{
		g_task_return_error(task, g_steal_pointer(&error));
		return;
		}

	GVariantBuilder handles;
	g_variant_builder_init(&handles, G_VARIANT_TYPE("ah"));
	g_variant_builder_add(&handles, "h", handle);
	const gchar *permissions[] = {"read", nullptr}; // NOTRANSLATE: Portal permission.
	// Reuse session entries; do not persist paths into temporary AppImage mounts.
	constexpr guint export_directory = 1 | 8;
	g_autoptr(GVariant) reply = g_dbus_connection_call_with_unix_fd_list_sync(
	        bus, "org.freedesktop.portal.Documents", "/org/freedesktop/portal/documents", // NOTRANSLATE: D-Bus endpoint.
	        "org.freedesktop.portal.Documents", "AddFull", // NOTRANSLATE: D-Bus interface and method.
	        g_variant_new("(ahus^as)", &handles, export_directory, request->app_id, permissions),
	        G_VARIANT_TYPE("(asa{sv})"), G_DBUS_CALL_FLAGS_NONE, 5000, fds, nullptr, nullptr, &error);
	if (!reply)
		{
		g_task_return_error(task, g_steal_pointer(&error));
		return;
		}

	g_auto(GStrv) ids = nullptr;
	g_autoptr(GVariant) extra = nullptr;
	g_variant_get(reply, "(^as@a{sv})", &ids, &extra);
	g_autoptr(GVariant) mount = g_variant_lookup_value(extra, "mountpoint", G_VARIANT_TYPE_BYTESTRING); // NOTRANSLATE: Portal result key.
	if (!ids[0] || !*ids[0] || !mount)
		{
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid manual export response"); // NOTRANSLATE: Diagnostic message.
		return;
		}
	g_autofree gchar *name = g_path_get_basename(request->directory);
	g_autofree gchar *directory = g_build_filename(g_variant_get_bytestring(mount), ids[0], name, nullptr);
	g_task_return_pointer(task, help_page_uri(directory, request->key), g_free);
}

void help_export_ready(GObject *, GAsyncResult *result, gpointer)
{
	auto *task = G_TASK(result);
	auto *request = static_cast<HelpExport *>(g_task_get_task_data(task));
	g_autoptr(GError) error = nullptr;
	g_autofree auto *uri = static_cast<gchar *>(g_task_propagate_pointer(task, &error));
	if (uri)
		{
		GList item{uri, nullptr, nullptr};
		if (g_app_info_launch_uris(request->browser, &item, nullptr, &error)) return;
		}
	log_printf("Cannot open exported manual: %s\n", error ? error->message : "unknown error"); // NOTRANSLATE: Diagnostic message.
	g_autofree gchar *fallback = help_page_uri(nullptr, request->key);
	help_browser_run(fallback);
}

} // namespace
#endif

static void help_manual_open(const gchar *key)
{
	g_autofree gchar *uri = help_page_uri(gq_htmldir, key);
#ifdef G_OS_UNIX
	// A file-only portal export breaks relative links and supporting assets.
	g_autoptr(GAppInfo) browser = g_app_info_get_default_for_uri_scheme("https"); // NOTRANSLATE: URI scheme.
	g_autofree gchar *app_id = help_browser_portal_id(browser);
	if (app_id && g_str_has_prefix(uri, "file:")) // NOTRANSLATE: URI scheme.
		{
		auto *request = new HelpExport{g_strdup(gq_htmldir), g_strdup(key), g_steal_pointer(&app_id), g_steal_pointer(&browser)};
		g_autoptr(GTask) task = g_task_new(nullptr, nullptr, help_export_ready, nullptr);
		g_task_set_task_data(task, request, [](gpointer data) { delete static_cast<HelpExport *>(data); });
		g_task_run_in_thread(task, help_export_worker);
		return;
		}
	if (g_str_has_prefix(uri, "file:")) // NOTRANSLATE: URI scheme.
		{
		if (g_getenv("SNAP") || g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS)) // NOTRANSLATE: Sandbox indicators.
			{
			g_clear_pointer(&uri, g_free);
			uri = help_page_uri(nullptr, key);
			}
		else if (browser)
			{
			GList item{uri, nullptr, nullptr};
			g_autoptr(GError) error = nullptr;
			if (g_app_info_launch_uris(browser, &item, nullptr, &error)) return;
			log_printf("Cannot launch help browser: %s\n", error->message); // NOTRANSLATE: Diagnostic message.
			}
		}
#endif
	help_browser_run(uri);
}

/*
 *-----------------------------------------------------------------------------
 * help window
 *-----------------------------------------------------------------------------
 */

static void help_window_destroy_cb(GtkWidget *, gpointer data)
{
	auto **help_window = static_cast<GtkWidget **>(data);
	*help_window = nullptr;
}

gchar *help_page_uri(const gchar *directory, const gchar *key)
{
	// A fragment belongs to the URI, not the local filename.
	g_auto(GStrv) parts = g_strsplit(key, "#", 2);
	g_autofree gchar *path = directory ? g_build_filename(directory, parts[0], NULL) : nullptr;
	if (path && isfile(path))
		{
		g_autofree gchar *uri = g_filename_to_uri(path, nullptr, nullptr);
		if (uri) return g_strconcat(uri, parts[1] ? "#" : "", parts[1], nullptr);
		}

	const gchar *page = g_str_equal(parts[0], "index.html") ? "GuideIndex.html" : parts[0]; // NOTRANSLATE: Documentation filename.
	return g_strconcat("https://www.geeqie.org/help/", page, parts[1] ? "#" : "", parts[1], nullptr);
}

void help_window_show(const gchar *key)
{
	if (key && strstr(key, ".html") != nullptr)
		{
		help_manual_open(key);
		return;
		}

	static GtkWidget *help_window = nullptr;
	if (help_window)
		{
		gtk_window_present(GTK_WINDOW(help_window));
		if (key) help_window_set_key(help_window, key);
		return;
		}

	const auto open_help_file = [key](const gchar *html_file, const gchar *text_file)
	{
		g_autofree gchar *html_path = g_build_filename(gq_helpdir, html_file, NULL);
		if (isfile(html_path))
			{
			g_autofree gchar *url = g_strdup_printf("file://%s", html_path);
			help_browser_run(url);
			}
		else
			{
			g_autofree gchar *text_path = g_build_filename(gq_helpdir, text_file, NULL);
			help_window = help_window_new(_("Help"), "help", text_path, key);

			g_signal_connect(G_OBJECT(help_window), "destroy",
			                 G_CALLBACK(help_window_destroy_cb), &help_window);
			}
	};

	if (!strcmp(key, "release_notes"))
		{
		open_help_file("README.html", "README.md");
		}
	else
		{
		open_help_file("ChangeLog.html", "ChangeLog"); // NOTRANSLATE: Documentation filename.
		}
}

/*
 *-----------------------------------------------------------------------------
 * on-line help search dialog
 *-----------------------------------------------------------------------------
 */

static void help_search_window_show_icon_press(GtkEntry *edit_widget, GtkEntryIconPosition, gpointer)
{
	entry_set_text(edit_widget, "");
}

static void help_search_window_ok_cb(GenericDialog *, gpointer data)
{
	g_autofree gchar *search_command = g_strconcat(options->help_search_engine,
	                                               gtk_editable_get_text(GTK_EDITABLE(data)),
	                                               NULL);
	help_browser_run(search_command);
}

void help_search_window_show()
{
	GtkWidget *table;
	GtkWidget *label1;
	GtkWidget *label2;

	GtkWidget *edit_widget = gtk_entry_new();
	ui_entry_set_icon_from_icon_name(GTK_ENTRY(edit_widget),
	                                  GTK_ENTRY_ICON_SECONDARY, GQ_ICON_CLEAR);
	gtk_entry_set_icon_tooltip_text(GTK_ENTRY(edit_widget),
	                                GTK_ENTRY_ICON_SECONDARY, _("Clear"));
	gtk_widget_set_size_request(edit_widget, 300, -1);
	g_signal_connect(GTK_ENTRY(edit_widget), "icon-press",
	                 G_CALLBACK(help_search_window_show_icon_press), nullptr);

	GenericDialog *gd = generic_dialog_new(_("On-line help search"), "help_search",
	                                       nullptr, TRUE,
	                                       nullptr, edit_widget);
	generic_dialog_add_message(gd, nullptr, _("Search the on-line help files.\n"), nullptr, FALSE);

	generic_dialog_add_button(gd, GQ_ICON_OK, "OK",
				  help_search_window_ok_cb, TRUE);

	label1 = pref_label_new(gd->vbox, _("Search engine:"));
	gtk_label_set_xalign(GTK_LABEL(label1), 0.0);
	gtk_label_set_yalign(GTK_LABEL(label1), 0.5);

	label2 = pref_label_new(gd->vbox, options->help_search_engine);
	gtk_label_set_xalign(GTK_LABEL(label2), 0.0);
	gtk_label_set_yalign(GTK_LABEL(label2), 0.5);

	pref_spacer(gd->vbox, 0);

	table = pref_table_new(gd->vbox, 3, 1, FALSE, TRUE);
	pref_table_label(table, 0, 0, _("Search terms:"), GTK_ALIGN_END);
	gtk_grid_attach(GTK_GRID(table), edit_widget, 1, 0, 1, 1);
	generic_dialog_attach_default(gd, edit_widget);

	gtk_widget_grab_focus(edit_widget);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

void help_pdf()
{
	g_autofree gchar *path = g_build_filename(gq_helpdir, "help.pdf", NULL);
	g_autoptr(GFile) file = g_file_new_for_path(path);
	g_autofree gchar *uri = isfile(path) ? g_file_get_uri(file)
	                                    : g_strdup("https://www.geeqie.org/help-pdf/help.pdf");

	g_autoptr(GError) error = nullptr;
	if (!g_app_info_launch_default_for_uri(uri, nullptr, &error))
		{
		log_warning(_("Failed to open help: %s"), error->message);
		}
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
