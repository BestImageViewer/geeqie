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
	g_autofree gchar *path = g_build_filename(directory, parts[0], NULL);
	if (isfile(path))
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
		g_autofree gchar *uri = help_page_uri(gq_htmldir, key);
		help_browser_run(uri);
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
