/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <string>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "intl.h"
#include "options.h"
#include "video-player.h"

namespace
{

GtkWidget *find_type(GtkWidget *widget, GType type)
{
	if (G_TYPE_CHECK_INSTANCE_TYPE(widget, type)) return widget;
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		if (auto *found = find_type(child, type)) return found;
	return nullptr;
}

GtkWidget *find_label(GtkWidget *widget, const char *text)
{
	if (GTK_IS_LABEL(widget) && g_strcmp0(gtk_label_get_label(GTK_LABEL(widget)), text) == 0) return widget;
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		if (auto *found = find_label(child, text)) return found;
	return nullptr;
}

GtkWindow *find_chooser()
{
	auto *windows = gtk_window_get_toplevels();
	for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
		{
		g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
		if (g_object_get_data(G_OBJECT(window), "video-player-choice")) return GTK_WINDOW(g_steal_pointer(&window));
		}
	return nullptr;
}

TEST(VideoPlayer, LegacyDefaultsAreRecognized)
{
	EXPECT_TRUE(video_player_is_system_default(nullptr));
	EXPECT_TRUE(video_player_is_system_default(""));
	EXPECT_TRUE(video_player_is_system_default("video-player.desktop"));
	EXPECT_TRUE(video_player_is_system_default("org.geeqie.video-player.desktop"));
	EXPECT_FALSE(video_player_is_system_default("custom.desktop"));
	EXPECT_FALSE(video_player_is_system_default("app:vlc.desktop"));
}

class VideoPlayerChooser : public testing::Test
{
protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		previous = g_application_get_default();
		static GtkApplication *test_app = nullptr;
		if (!test_app)
			{
			test_app = gtk_application_new("org.geeqie.VideoPlayerTest", G_APPLICATION_NON_UNIQUE);
			ASSERT_TRUE(g_application_register(G_APPLICATION(test_app), nullptr, nullptr));
			}
		app = GTK_APPLICATION(g_object_ref(test_app));
		g_application_set_default(G_APPLICATION(app));
		window = gtk_application_window_new(app);
		selection = g_strdup("custom-player.desktop");
		button = video_player_button_new(selection, &selection);
		gtk_window_set_child(GTK_WINDOW(window), button);
		gtk_window_present(GTK_WINDOW(window));
	}

	void TearDown() override
	{
		if (!window) return;
		g_autoptr(GtkWindow) chooser = find_chooser();
		if (chooser) gtk_window_destroy(chooser);
		gtk_window_destroy(GTK_WINDOW(window));
		g_free(selection);
		g_application_set_default(previous);
		g_object_unref(app);
	}

	GtkWidget *window = nullptr;
	GtkWidget *button = nullptr;
	GtkApplication *app = nullptr;
	GApplication *previous = nullptr;
	gchar *selection = nullptr;
};

TEST_F(VideoPlayerChooser, CancelPreservesCustomSelection)
{
	g_signal_emit_by_name(button, "clicked");
	g_autoptr(GtkWindow) chooser = find_chooser();
	ASSERT_NE(chooser, nullptr);
	auto *list = GTK_LIST_BOX(find_type(GTK_WIDGET(chooser), GTK_TYPE_LIST_BOX));
	ASSERT_NE(list, nullptr);
	gtk_list_box_select_row(list, gtk_list_box_get_row_at_index(list, 0));
	gtk_window_close(chooser);
	EXPECT_STREQ(selection, "custom-player.desktop");
}

TEST_F(VideoPlayerChooser, SelectChangesOnlyGeeqiePreference)
{
	g_signal_emit_by_name(button, "clicked");
	g_autoptr(GtkWindow) chooser = find_chooser();
	ASSERT_NE(chooser, nullptr);
	auto *list = GTK_LIST_BOX(find_type(GTK_WIDGET(chooser), GTK_TYPE_LIST_BOX));
	ASSERT_NE(list, nullptr);
	gtk_list_box_select_row(list, gtk_list_box_get_row_at_index(list, 0));
	auto *label = find_label(GTK_WIDGET(chooser), _("Select"));
	ASSERT_NE(label, nullptr);
	auto *accept = gtk_widget_get_ancestor(label, GTK_TYPE_BUTTON);
	ASSERT_NE(accept, nullptr);
	g_signal_emit_by_name(accept, "clicked");
	EXPECT_STREQ(selection, "");
	EXPECT_STREQ(gtk_button_get_label(GTK_BUTTON(button)), _("System default"));
}

TEST_F(VideoPlayerChooser, FiltersVideoApplicationsAndStoresTheirIds)
{
	if (g_getenv("SNAP") || g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS)) GTEST_SKIP() << "Host application discovery is delegated to the portal";
	g_autofree gchar *directory = g_build_filename(g_get_user_data_dir(), "applications", nullptr);
	ASSERT_EQ(g_mkdir_with_parents(directory, 0700), 0);
	g_autofree gchar *uuid = g_uuid_string_random();
	g_autofree gchar *id = g_strdup_printf("geeqie-video-%s.desktop", uuid);
	g_autofree gchar *video_path = g_build_filename(directory, id, nullptr);
	g_autofree gchar *text_id = g_strdup_printf("geeqie-text-%s.desktop", uuid);
	g_autofree gchar *text_path = g_build_filename(directory, text_id, nullptr);
	struct Cleanup
	{
		const char *video;
		const char *text;
		~Cleanup() { g_unlink(video); g_unlink(text); }
	} cleanup{video_path, text_path};
	ASSERT_TRUE(g_file_set_contents(video_path, "[Desktop Entry]\nType=Application\nName=Geeqie Test Video Player\nExec=true %f\nMimeType=video/mp4;video/webm;\n", -1, nullptr));
	ASSERT_TRUE(g_file_set_contents(text_path, "[Desktop Entry]\nType=Application\nName=Geeqie Test Text Editor\nExec=true %f\nMimeType=text/plain;\n", -1, nullptr));
	// Let GIO invalidate any application-directory cache populated by earlier tests.
	const gint64 deadline = g_get_monotonic_time() + 100 * G_TIME_SPAN_MILLISECOND;
	while (g_get_monotonic_time() < deadline)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_usleep(1000);
		}
	g_signal_emit_by_name(button, "clicked");
	g_autoptr(GtkWindow) chooser = find_chooser();
	ASSERT_NE(chooser, nullptr);
	auto *video_label = find_label(GTK_WIDGET(chooser), "Geeqie Test Video Player");
	ASSERT_NE(video_label, nullptr);
	EXPECT_EQ(find_label(GTK_WIDGET(chooser), "Geeqie Test Text Editor"), nullptr);
	auto *row = GTK_LIST_BOX_ROW(gtk_widget_get_ancestor(video_label, GTK_TYPE_LIST_BOX_ROW));
	auto *list = GTK_LIST_BOX(find_type(GTK_WIDGET(chooser), GTK_TYPE_LIST_BOX));
	gtk_list_box_select_row(list, row);
	auto *label = find_label(GTK_WIDGET(chooser), _("Select"));
	ASSERT_NE(label, nullptr);
	g_signal_emit_by_name(gtk_widget_get_ancestor(label, GTK_TYPE_BUTTON), "clicked");
	const auto expected = std::string("app:") + id;
	EXPECT_STREQ(selection, expected.c_str());
	EXPECT_STREQ(gtk_button_get_label(GTK_BUTTON(button)), "Geeqie Test Video Player");
}

TEST_F(VideoPlayerChooser, ClosingParentClosesChooser)
{
	g_signal_emit_by_name(button, "clicked");
	g_autoptr(GtkWindow) chooser = find_chooser();
	ASSERT_NE(chooser, nullptr);
	gtk_window_destroy(GTK_WINDOW(window));
	window = nullptr;
	EXPECT_FALSE(gtk_widget_get_visible(GTK_WIDGET(chooser)));
	g_free(selection);
	selection = nullptr;
	g_application_set_default(previous);
	g_object_unref(app);
	app = nullptr;
}

} // namespace
