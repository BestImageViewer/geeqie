/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "video-player.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gio/gio.h>

#include "editors.h"
#include "filedata.h"
#include "intl.h"
#include "main-defines.h"
#include "options.h"
#include "ui-utildlg.h"

namespace
{

constexpr auto app_prefix = "app:"; // NOTRANSLATE: Saved application identifier prefix.
constexpr auto ask_selection = "ask"; // NOTRANSLATE: Saved chooser selection.

bool use_portal()
{
	return g_getenv("SNAP") || g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS);
}

GAppInfo *find_application(const char *id)
{
	GAppInfo *found = nullptr;
	GList *apps = g_app_info_get_all();
	for (auto *work = apps; work; work = work->next)
		{
		auto *app = G_APP_INFO(work->data);
		if (g_strcmp0(g_app_info_get_id(app), id) != 0) continue;
		found = G_APP_INFO(g_object_ref(app));
		break;
		}
	g_list_free_full(apps, g_object_unref);
	return found;
}

struct PlayerOption
{
	std::string id;
	std::string name;
};

std::vector<PlayerOption> player_options(bool include_ask)
{
	std::vector<PlayerOption> applications;
	if (!use_portal())
		{
		GList *apps = g_app_info_get_all();
		for (auto *work = apps; work; work = work->next)
			{
			auto *app = G_APP_INFO(work->data);
			const char *id = g_app_info_get_id(app);
			if (!id || !g_app_info_should_show(app) || g_strcmp0(id, "org.geeqie.Geeqie.desktop") == 0) continue; // NOTRANSLATE: Application identifier.
			const char * const *types = g_app_info_get_supported_types(app);
			if (!types) continue;
			for (guint i = 0; types[i]; ++i)
				{
				if (!g_str_has_prefix(types[i], "video/")) continue; // NOTRANSLATE: MIME type prefix.
				applications.push_back({std::string(app_prefix) + id, g_app_info_get_display_name(app)});
				break;
				}
			}
		g_list_free_full(apps, g_object_unref);
		std::sort(applications.begin(), applications.end(), [](const PlayerOption &a, const PlayerOption &b)
			{
			return g_utf8_collate(a.name.c_str(), b.name.c_str()) < 0;
			});
		}
	if (include_ask) applications.insert(applications.begin(), {ask_selection, _("Ask each time")});
	applications.insert(applications.begin(), {"", _("System default")});
	return applications;
}

void launch_video(FileData *fd, GtkWidget *parent, const char *selection);

struct PlayerChooser
{
	GWeakRef button;
	gchar **selection;
	GtkListBox *list = nullptr;
	FileDataRef file;
	std::vector<PlayerOption> choices;
	PlayerChooser(GtkWidget *widget, gchar **option, FileData *fd) : selection(option), file(fd), choices(player_options(option != nullptr))
	{
		g_weak_ref_init(&button, widget);
	}
	~PlayerChooser() { g_weak_ref_clear(&button); }
};

void show_player_chooser(GtkWidget *button, gchar **selection, FileData *fd = nullptr)
{
	auto *choice = new PlayerChooser(button, selection, fd);
	// Keep an existing custom plugin or unavailable application selectable on migration.
	if (selection && *selection && **selection && std::none_of(choice->choices.begin(), choice->choices.end(), [selection](const PlayerOption &option) { return option.id == *selection; }))
		{
		g_autofree gchar *label = video_player_get_label(*selection);
		choice->choices.push_back({*selection, label});
		}
	auto *dialog = generic_dialog_new(_("Choose Video Player"), "video_player", GTK_WIDGET(button), TRUE, generic_dialog_dummy_cb, nullptr);
	g_object_set_data_full(G_OBJECT(dialog->dialog), "video-player-choice", choice,
		+[](gpointer data) { delete static_cast<PlayerChooser *>(data); });
	gtk_window_set_modal(GTK_WINDOW(dialog->dialog), TRUE);
	gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog->dialog), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(dialog->dialog), 420, 400);
	generic_dialog_add_message(dialog, nullptr, _("Video player"),
		use_portal() ? _("The desktop portal selects applications installed on your system when a video is opened.")
		             : _("System default follows the application associated with each video's file type."), TRUE);
	auto *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_vexpand(scrolled, TRUE);
	gtk_box_append(GTK_BOX(dialog->vbox), scrolled);
	choice->list = GTK_LIST_BOX(gtk_list_box_new());
	gtk_list_box_set_selection_mode(choice->list, GTK_SELECTION_SINGLE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), GTK_WIDGET(choice->list));
	int selected = 0;
	for (size_t i = 0; i < choice->choices.size(); ++i)
		{
		auto *label = gtk_label_new(choice->choices[i].name.c_str());
		gtk_label_set_xalign(GTK_LABEL(label), 0);
		gtk_label_set_wrap(GTK_LABEL(label), TRUE);
		gtk_widget_set_margin_start(label, 12);
		gtk_widget_set_margin_end(label, 12);
		gtk_widget_set_margin_top(label, 8);
		gtk_widget_set_margin_bottom(label, 8);
		gtk_list_box_append(choice->list, label);
		if (choice->choices[i].id == (selection && *selection ? *selection : "")) selected = i;
		}
	gtk_list_box_select_row(choice->list, gtk_list_box_get_row_at_index(choice->list, selected));
	generic_dialog_add_button(dialog, GQ_ICON_OK, _("Select"), +[](GenericDialog *dialog, gpointer)
		{
		auto *choice = static_cast<PlayerChooser *>(g_object_get_data(G_OBJECT(dialog->dialog), "video-player-choice"));
		g_autoptr(GtkWidget) button = GTK_WIDGET(g_weak_ref_get(&choice->button));
		auto *row = gtk_list_box_get_selected_row(choice->list);
		if (!button || !gtk_widget_get_root(button) || !row) return;
		const int index = gtk_list_box_row_get_index(row);
		if (choice->selection)
			{
			g_free(*choice->selection);
			*choice->selection = g_strdup(choice->choices[index].id.c_str());
			g_autofree gchar *label = video_player_get_label(*choice->selection);
			gtk_button_set_label(GTK_BUTTON(button), label);
			}
		else launch_video(choice->file, button, choice->choices[index].id.c_str());
		}, TRUE);
	gtk_window_present(GTK_WINDOW(dialog->dialog));
}

struct LaunchData
{
	GWeakRef parent;
	explicit LaunchData(GtkWidget *widget) { g_weak_ref_init(&parent, widget); }
	~LaunchData() { g_weak_ref_clear(&parent); }
};

void launch_finished(GObject *source, GAsyncResult *result, gpointer data)
{
	std::unique_ptr<LaunchData> pending(static_cast<LaunchData *>(data));
	g_autoptr(GError) error = nullptr;
	if (gtk_file_launcher_launch_finish(GTK_FILE_LAUNCHER(source), result, &error) ||
	    g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) ||
	    g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) return;
	g_autoptr(GtkWidget) parent = GTK_WIDGET(g_weak_ref_get(&pending->parent));
	if (parent && gtk_widget_get_visible(parent)) warning_dialog(_("Unable to play video"), error->message, GQ_ICON_DIALOG_ERROR, parent);
	else log_printf("Unable to play video: %s\n", error->message); // NOTRANSLATE: Launch diagnostic.
}

} // namespace

bool video_player_is_system_default(const char *selection)
{
	return !selection || !*selection || g_str_equal(selection, "video-player.desktop") || g_str_equal(selection, "org.geeqie.video-player.desktop"); // NOTRANSLATE: Legacy plugin identifiers.
}

gchar *video_player_get_label(const char *selection)
{
	if (video_player_is_system_default(selection)) return g_strdup(_("System default"));
	if (g_str_equal(selection, ask_selection)) return g_strdup(_("Ask each time"));
	if (g_str_has_prefix(selection, app_prefix))
		{
		g_autoptr(GAppInfo) app = find_application(selection + strlen(app_prefix));
		return g_strdup(app ? g_app_info_get_display_name(G_APP_INFO(app)) : _("Unavailable application"));
		}
	auto *editor = get_editor_by_command(selection);
	return g_strdup(editor && editor->name ? editor->name : _("Previous custom player"));
}

GtkWidget *video_player_button_new(const char *selection, gchar **editable_selection)
{
	g_autofree gchar *label = video_player_get_label(selection);
	auto *button = gtk_button_new_with_label(label);
	g_autofree gchar *copy = g_strdup(video_player_is_system_default(selection) ? "" : selection);
	g_free(*editable_selection);
	*editable_selection = g_steal_pointer(&copy);
	gtk_widget_set_tooltip_text(button, _("Choose the system default or an application for playing videos"));
	g_signal_connect(button, "clicked", G_CALLBACK(+[](GtkButton *button, gpointer data)
		{
		show_player_chooser(GTK_WIDGET(button), static_cast<gchar **>(data));
		}), editable_selection);
	return button;
}

namespace
{

void launch_video(FileData *fd, GtkWidget *parent, const char *selection)
{
	if (!fd) return;
	if (!video_player_is_system_default(selection) && !g_str_equal(selection, ask_selection) && !g_str_has_prefix(selection, app_prefix))
		{
		start_editor_from_file(selection, fd);
		return;
		}
	g_autoptr(GFile) file = g_file_new_for_path(fd->path);
	if (selection && g_str_has_prefix(selection, app_prefix) && !use_portal())
		{
		g_autoptr(GAppInfo) app = find_application(selection + strlen(app_prefix));
		if (app)
			{
			GList files{file, nullptr, nullptr};
			g_autoptr(GError) error = nullptr;
			auto *display = parent ? gtk_widget_get_display(parent) : gdk_display_get_default();
			g_autoptr(GdkAppLaunchContext) context = display ? gdk_display_get_app_launch_context(display) : nullptr;
			if (!g_app_info_launch(G_APP_INFO(app), &files, G_APP_LAUNCH_CONTEXT(context), &error))
				warning_dialog(_("Unable to play video"), error->message, GQ_ICON_DIALOG_ERROR, parent);
			return;
			}
		warning_dialog(_("Video player unavailable"), _("The selected application is no longer available. Opening with the system default."), GQ_ICON_DIALOG_WARNING, parent);
		selection = "";
		}
	if (selection && g_str_equal(selection, ask_selection) && !use_portal())
		{
		show_player_chooser(parent, nullptr, fd);
		return;
		}
	g_autoptr(GtkFileLauncher) launcher = gtk_file_launcher_new(file);
	gtk_file_launcher_set_always_ask(launcher, selection && !video_player_is_system_default(selection));
	auto *root = parent ? gtk_widget_get_root(parent) : nullptr;
	gtk_file_launcher_launch(launcher, GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr, nullptr,
	                         launch_finished, new LaunchData(parent));
}

} // namespace

void video_player_launch(FileData *fd, GtkWidget *parent)
{
	launch_video(fd, parent, options->image_l_click_video_editor);
}
