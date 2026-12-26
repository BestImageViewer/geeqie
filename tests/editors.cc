/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <algorithm>
#include <functional>
#include <future>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glib.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "accelerators.h"
#include "editors.h"
#include "filedata.h"
#include "filefilter.h"
#include "layout-util.h"
#include "layout.h"
#include "main.h"
#include "options.h"
#include "search-and-run.h"
#include "toolbar.h"
#include "ui-menu.h"

namespace
{

class PluginDiscovery : public ::testing::Test
{
protected:
	void SetUp() override
	{
		if (!options) options = conf_options_new();
		directory = g_dir_make_tmp("geeqie-plugins-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		for (const char *name : {"applications", "fallback"})
			{
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			ASSERT_EQ(g_mkdir(path, 0700), 0);
			}
		saved_disabled = options->disabled_plugins;
		editor_table_clear();
	}

	std::string folder(const char *name = "applications") const
	{
		return std::string(directory) + "/" + name;
	}

	std::string write_plugin(const char *name, const char *extra = "", const char *subdir = "applications")
	{
		const auto path = folder(subdir) + "/" + name;
		const std::string contents = std::string("[Desktop Entry]\nType=Application\nName=Test plugin\n"
		                                       "Categories=X-Geeqie;\nExec=/bin/true %f\n") + extra;
		EXPECT_TRUE(g_file_set_contents(path.c_str(), contents.c_str(), -1, nullptr));
		paths.push_back(path);
		return path;
	}

	void install(const EditorDesktopFiles &files)
	{
		for (const auto &file : files) editor_add_desktop_file(file);
		editor_table_finish();
	}

	void TearDown() override
	{
		layout_editors_reload_finish();
		options->disabled_plugins = saved_disabled;
		editor_table_clear();
		for (const auto &path : paths) g_unlink(path.c_str());
		for (const char *name : {"applications", "fallback"}) g_rmdir(folder(name).c_str());
		g_rmdir(directory);
		g_free(directory);
	}

	gchar *directory = nullptr;
	std::vector<std::string> paths;
	std::vector<std::string> saved_disabled;
};

GtkWidget *find_command_widget(GtkWidget *widget, GType type)
{
	if (G_TYPE_CHECK_INSTANCE_TYPE(widget, type)) return widget;
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		if (auto *found = find_command_widget(child, type)) return found;
	return nullptr;
}

class SearchAndRunPlugins : public PluginDiscovery
{
protected:
	void SetUp() override
	{
		PluginDiscovery::SetUp();
		if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		previous_app = g_application_get_default();
		if (previous_app) g_object_ref(previous_app);
		app = gtk_application_new("org.geeqie.SearchAndRunTest", G_APPLICATION_NON_UNIQUE);
		ASSERT_TRUE(g_application_register(G_APPLICATION(app), nullptr, nullptr));
		g_application_set_default(G_APPLICATION(app));
		layout.window = gtk_application_window_new(app);
		g_autoptr(GSimpleAction) action = g_simple_action_new("main-win-plugin-run", G_VARIANT_TYPE_STRING);
		g_signal_connect(action, "activate", G_CALLBACK(+[](GSimpleAction *, GVariant *target, gpointer data)
			{
			auto *test = static_cast<SearchAndRunPlugins *>(data);
			test->activated = g_variant_get_string(target, nullptr);
			}), this);
		g_action_map_add_action(G_ACTION_MAP(layout.window), G_ACTION(action));
	}

	void TearDown() override
	{
		if (layout.sar_window) gtk_window_close(GTK_WINDOW(layout.sar_window));
		if (layout.window) gtk_window_destroy(GTK_WINDOW(layout.window));
		if (app) g_application_set_default(previous_app);
		g_clear_object(&app);
		g_clear_object(&previous_app);
		PluginDiscovery::TearDown();
	}

	GtkWidget *search(const char *text)
	{
		if (!layout.sar_window) layout.sar_window = search_and_run_new(&layout);
		auto *entry = find_command_widget(layout.sar_window, GTK_TYPE_ENTRY);
		if (!entry) return nullptr;
		gtk_editable_set_text(GTK_EDITABLE(entry), text);
		return find_command_widget(layout.sar_window, GTK_TYPE_LIST_BOX);
	}

	LayoutWindow layout{};
	GtkApplication *app = nullptr;
	GApplication *previous_app = nullptr;
	std::string activated;
};

TEST_F(SearchAndRunPlugins, NamesTargetsAndReload)
{
	const auto first = write_plugin("camera'&.desktop", "Name=Camera _import <&>\n");
	const auto second = write_plugin("another.desktop", "Name=Camera _import <&>\n");
	write_plugin("hidden.desktop", "Name=Camera _import <&>\nHidden=true\n");
	write_plugin("unavailable.desktop", "Name=Camera _import <&>\nTryExec=/geeqie-missing-program\n");
	options->disabled_plugins.push_back(write_plugin("disabled.desktop", "Name=Camera _import <&>\n"));
	install(editor_load_desktop_files({folder()}, nullptr));
	auto *list = search("camera _IMPORT <&>");
	ASSERT_NE(list, nullptr);
	int count = 0;
	std::string expected;
	for (auto *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row))
		{
		++count;
		auto *label = GTK_LABEL(gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(row)));
		EXPECT_STREQ(gtk_label_get_text(label), "Camera _import <&>");
		const auto *detailed = static_cast<const gchar *>(g_object_get_data(G_OBJECT(row), "action-name"));
		g_autofree gchar *name = nullptr;
		g_autoptr(GVariant) target = nullptr;
		ASSERT_TRUE(g_action_parse_detailed_name(detailed, &name, &target, nullptr));
		EXPECT_STREQ(name, "win.main-win-plugin-run");
		ASSERT_TRUE(g_variant_is_of_type(target, G_VARIANT_TYPE_STRING));
		const gchar *key = g_variant_get_string(target, nullptr);
		EXPECT_TRUE(g_strcmp0(key, "camera'&.desktop") == 0 || g_strcmp0(key, "another.desktop") == 0);
		if (expected.empty()) expected = key;
		}
	ASSERT_EQ(count, 2);
	auto *entry = find_command_widget(layout.sar_window, GTK_TYPE_ENTRY);
	g_signal_emit_by_name(entry, "activate");
	EXPECT_EQ(activated, expected);
	EXPECT_EQ(layout.sar_window, nullptr);

	list = search("camera _IMPORT <&>");
	ASSERT_NE(list, nullptr);
	ASSERT_TRUE(g_file_set_contents(first.c_str(), "[Desktop Entry]\nType=Application\nName=Reloaded Camera\nCategories=X-Geeqie;\nExec=/bin/true %f\n", -1, nullptr));
	ASSERT_EQ(g_unlink(second.c_str()), 0);
	editor_table_clear();
	install(editor_load_desktop_files({folder()}, nullptr));
	search_and_run_refresh(&layout);
	EXPECT_EQ(gtk_widget_get_first_child(list), nullptr);
	list = search("reloaded camera");
	ASSERT_NE(gtk_widget_get_first_child(list), nullptr);
	EXPECT_EQ(gtk_widget_get_next_sibling(gtk_widget_get_first_child(list)), nullptr);
	entry = find_command_widget(layout.sar_window, GTK_TYPE_ENTRY);
	g_signal_emit_by_name(entry, "activate");
	EXPECT_EQ(activated, "camera'&.desktop");
}

TEST_F(PluginDiscovery, ToolbarChoosersIncludePluginsAndTheirIcons)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	const auto icon_path = folder() + "/icon with spaces.png";
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 16, 16);
	gdk_pixbuf_fill(pixels, 0x123456ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, icon_path.c_str(), "png", nullptr, nullptr));
	paths.push_back(icon_path);
	write_plugin("themed.desktop", "Icon=action-unavailable-symbolic\n");
	write_plugin("absolute.desktop", ("Icon=" + icon_path + "\n").c_str());
	write_plugin("missing.desktop");
	write_plugin("unknown.desktop", "Icon=geeqie-test-nonexistent-icon\n");
	write_plugin("hidden.desktop", "Hidden=true\n");
	options->disabled_plugins.push_back(write_plugin("disabled.desktop"));
	install(editor_load_desktop_files({folder()}, nullptr));
	for (const auto bar : {TOOLBAR_MAIN, TOOLBAR_STATUS})
		{
		SCOPED_TRACE(bar);
		g_autoptr(GMenuModel) menu = toolbar_add_menu_new(bar);
		g_autoptr(GMenuModel) plugins = nullptr;
		for (int i = 0; i < g_menu_model_get_n_items(menu); ++i)
			{
			g_autofree gchar *label = nullptr;
			g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_LABEL, "s", &label);
			if (g_strcmp0(label, "Plugins") == 0) plugins = g_menu_model_get_item_link(menu, i, G_MENU_LINK_SUBMENU);
			}
		ASSERT_NE(plugins, nullptr);
		ASSERT_EQ(g_menu_model_get_n_items(plugins), 4);
		for (int i = 0; i < 4; ++i)
			{
			g_autofree gchar *action = nullptr;
			g_autofree gchar *target = nullptr;
			g_autofree gchar *label = nullptr;
			g_menu_model_get_item_attribute(plugins, i, G_MENU_ATTRIBUTE_ACTION, "s", &action);
			g_menu_model_get_item_attribute(plugins, i, G_MENU_ATTRIBUTE_TARGET, "s", &target);
			g_menu_model_get_item_attribute(plugins, i, G_MENU_ATTRIBUTE_LABEL, "s", &label);
			EXPECT_STREQ(action, bar == TOOLBAR_MAIN ? "win.preferences-win-main-toolbarlist-add" : "win.preferences-win-status-toolbarlist-add");
			EXPECT_STREQ(label, "Test plugin");
			ASSERT_NE(target, nullptr);
			g_autoptr(GVariant) serialized = g_menu_model_get_item_attribute_value(plugins, i, G_MENU_ATTRIBUTE_ICON, nullptr);
			ASSERT_NE(serialized, nullptr);
			g_autoptr(GIcon) icon = g_icon_deserialize(serialized);
			ASSERT_NE(icon, nullptr);
			if (g_str_equal(target, "absolute.desktop"))
				{
				ASSERT_TRUE(G_IS_FILE_ICON(icon));
				g_autofree gchar *path = g_file_get_path(g_file_icon_get_file(G_FILE_ICON(icon)));
				EXPECT_STREQ(path, icon_path.c_str());
				}
			else
				{
				ASSERT_TRUE(G_IS_THEMED_ICON(icon));
				const gchar * const *names = g_themed_icon_get_names(G_THEMED_ICON(icon));
				EXPECT_TRUE(g_strv_contains(names, "gq-fallback-system-run-symbolic"));
				}
			}
		}
}

struct DefaultApplicationRestore
{
	GApplication *previous = g_application_get_default();
	DefaultApplicationRestore()
	{
		if (previous) g_object_ref(previous);
	}
	~DefaultApplicationRestore()
	{
		g_application_set_default(previous);
		g_clear_object(&previous);
	}
};

TEST_F(PluginDiscovery, AddingPluginsImmediatelyShowsTheirNamesAndIconsOnBothBars)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	DefaultApplicationRestore restore;
	g_autoptr(GtkApplication) app = gtk_application_new("org.geeqie.ToolbarPluginTest", G_APPLICATION_NON_UNIQUE);
	ASSERT_TRUE(g_application_register(G_APPLICATION(app), nullptr, nullptr));
	g_application_set_default(G_APPLICATION(app));
	accel_map_load_merged();
	write_plugin("toolbar.desktop", "Icon=action-unavailable-symbolic\n");
	write_plugin("no-icon.desktop");
	install(editor_load_desktop_files({folder()}, nullptr));
	std::unique_ptr<GtkWindow, decltype(&gtk_window_destroy)> window(GTK_WINDOW(gtk_application_window_new(app)), gtk_window_destroy);
	auto *pages = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_window_set_child(window.get(), pages);
	LayoutWindow layout{};
	for (const auto bar : {TOOLBAR_MAIN, TOOLBAR_STATUS})
		{
		SCOPED_TRACE(bar);
		auto *page = toolbar_select_new(&layout, GTK_WIDGET(window.get()), bar);
		gtk_box_append(GTK_BOX(pages), page);
		auto *popover = toolbar_add_popover_new(bar);
		auto *menu_button = gtk_menu_button_new();
		gtk_menu_button_set_popover(GTK_MENU_BUTTON(menu_button), popover);
		gtk_box_append(GTK_BOX(page), menu_button);
		int visible_icon_rows = 0;
		std::function<void(GtkWidget *)> inspect = [&](GtkWidget *widget)
			{
			if (GTK_IS_BUTTON(widget))
				{
				auto *box = gtk_button_get_child(GTK_BUTTON(widget));
				if (GTK_IS_BOX(box))
					{
					auto *image = gtk_widget_get_first_child(box);
					auto *label = image ? gtk_widget_get_next_sibling(image) : nullptr;
					if (GTK_IS_IMAGE(image) && GTK_IS_LABEL(label))
						{
						EXPECT_TRUE(gtk_widget_get_visible(image));
						EXPECT_TRUE(gtk_widget_get_visible(label));
						++visible_icon_rows;
						}
					}
				}
			for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) inspect(child);
			};
		inspect(popover);
		EXPECT_GT(visible_icon_rows, 2);
		for (const char *key : {"toolbar.desktop", "no-icon.desktop"})
			{
			std::function<GtkWidget *(GtkWidget *)> find_menu_row = [&](GtkWidget *widget) -> GtkWidget *
				{
				if (GTK_IS_BUTTON(widget))
					{
					GVariant *target = gtk_actionable_get_action_target_value(GTK_ACTIONABLE(widget));
					if (target && g_variant_is_of_type(target, G_VARIANT_TYPE_STRING) &&
					    g_str_equal(g_variant_get_string(target, nullptr), key)) return widget;
					}
				for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
					{
					if (auto *found = find_menu_row(child)) return found;
					}
				return nullptr;
				};
			auto *row = find_menu_row(popover);
			ASSERT_NE(row, nullptr);
			g_signal_emit_by_name(row, "clicked");
			std::function<GtkWidget *(GtkWidget *)> find = [&](GtkWidget *widget) -> GtkWidget *
				{
				if (g_strcmp0(static_cast<const gchar *>(g_object_get_data(G_OBJECT(widget), "action_name")), key) == 0) return widget;
				for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
					{
					if (auto *found = find(child)) return found;
					}
				return nullptr;
				};
			auto *button = find(page);
			ASSERT_NE(button, nullptr);
			auto *box = gtk_button_get_child(GTK_BUTTON(button));
			auto *label = gtk_widget_get_last_child(box);
			ASSERT_TRUE(GTK_IS_LABEL(label));
			EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(label)), "Test plugin");
			EXPECT_TRUE(GTK_IS_IMAGE(gtk_widget_get_first_child(box)));
			}
		}
}

GtkWidget *find_plugin_menu_row(GtkWidget *widget, const char *key)
{
	if (GTK_IS_BUTTON(widget))
		{
		GVariant *target = gtk_actionable_get_action_target_value(GTK_ACTIONABLE(widget));
		if (target && g_variant_is_of_type(target, G_VARIANT_TYPE_STRING) &&
		    g_str_equal(g_variant_get_string(target, nullptr), key)) return widget;
		}
	for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
		if (auto *found = find_plugin_menu_row(child, key)) return found;
		}
	return nullptr;
}

TEST_F(PluginDiscovery, MainPluginMenusShowIconsShortcutsAndReloadSafely)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	DefaultApplicationRestore restore;
	g_autoptr(GtkApplication) app = gtk_application_new("org.geeqie.PluginMenuIconTest", G_APPLICATION_NON_UNIQUE);
	ASSERT_TRUE(g_application_register(G_APPLICATION(app), nullptr, nullptr));
	g_application_set_default(G_APPLICATION(app));
	std::unique_ptr<GtkWindow, decltype(&gtk_window_destroy)> window(GTK_WINDOW(gtk_application_window_new(app)), gtk_window_destroy);
	auto *pages = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_window_set_child(window.get(), pages);
	std::string activated;
	g_autoptr(GSimpleAction) action = g_simple_action_new("main-win-plugin-run", G_VARIANT_TYPE_STRING);
	g_signal_connect(action, "activate", G_CALLBACK(+[](GSimpleAction *, GVariant *parameter, gpointer data)
		{
		*static_cast<std::string *>(data) = g_variant_get_string(parameter, nullptr);
		}), &activated);
	g_action_map_add_action(G_ACTION_MAP(window.get()), G_ACTION(action));
	write_plugin("menu-icons.desktop", "Icon=action-unavailable-symbolic\n");
	install(editor_load_desktop_files({folder()}, nullptr));
	const gchar *first[] = {"<Control>p", nullptr};
	gtk_application_set_accels_for_action(app, "win.main-win-plugin-run::menu-icons.desktop", first);
	for (bool menubar : {true, false})
		{
		SCOPED_TRACE(menubar);
		g_autoptr(GMenu) root = g_menu_new();
		g_autoptr(GMenu) plugins = g_menu_new();
		plugins_menu_populate(plugins, "win.main-win-plugin-run", nullptr, true);
		g_menu_append_submenu(root, "Plugins", G_MENU_MODEL(plugins));
		GtkWidget *menu;
		if (menubar)
			{
			menu = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(root));
			gtk_box_append(GTK_BOX(pages), menu);
			}
		else
			{
			menu = gtk_popover_menu_new_from_model(G_MENU_MODEL(root));
			auto *button = gtk_menu_button_new();
			gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), menu);
			gtk_box_append(GTK_BOX(pages), button);
			}
		menu_icon_rows_refresh(menu, G_MENU_MODEL(root));
		auto *row = find_plugin_menu_row(menu, "menu-icons.desktop");
		ASSERT_NE(row, nullptr);
		auto *box = gtk_button_get_child(GTK_BUTTON(row));
		auto *image = gtk_widget_get_first_child(box);
		auto *label = gtk_widget_get_next_sibling(image);
		auto *shortcut = gtk_widget_get_next_sibling(label);
		ASSERT_TRUE(GTK_IS_IMAGE(image));
		ASSERT_TRUE(GTK_IS_LABEL(label));
		EXPECT_TRUE(gtk_widget_get_visible(image));
		EXPECT_TRUE(gtk_widget_get_visible(label));
		EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(label)), "Test plugin");
		ASSERT_TRUE(GTK_IS_SHORTCUT_LABEL(shortcut));
		EXPECT_STREQ(gtk_shortcut_label_get_accelerator(GTK_SHORTCUT_LABEL(shortcut)), "<Control>p");
		activated.clear();
		g_signal_emit_by_name(row, "clicked");
		EXPECT_EQ(activated, "menu-icons.desktop");
		// Reloading replaces custom slots as well as their widgets.
		g_menu_remove_all(plugins);
		plugins_menu_populate(plugins, "win.main-win-plugin-run", nullptr, true);
		menu_icon_rows_refresh(menu, G_MENU_MODEL(root));
		row = find_plugin_menu_row(menu, "menu-icons.desktop");
		ASSERT_NE(row, nullptr);
		activated.clear();
		g_signal_emit_by_name(row, "clicked");
		EXPECT_EQ(activated, "menu-icons.desktop");
		}
}

TEST_F(PluginDiscovery, WorkerOnlyLoadsDataAndRegistrationDoesNotRereadFiles)
{
	const auto path = write_plugin("worker.desktop", "X-Geeqie-File-Extensions=.jpg;.png\n");
	auto worker = std::async(std::launch::async, [this]
		{
		return editor_load_desktop_files({folder()}, nullptr);
		});
	const auto files = worker.get();
	ASSERT_EQ(files.size(), 1U);
	EXPECT_EQ(get_editor_by_command("worker.desktop"), nullptr);
	EXPECT_EQ(g_list_model_get_n_items(G_LIST_MODEL(desktop_file_list)), 0U);
	ASSERT_EQ(g_unlink(path.c_str()), 0);
	install(files);
	const auto *editor = get_editor_by_command("worker.desktop");
	ASSERT_NE(editor, nullptr);
	EXPECT_STREQ(editor->name, "Test plugin");
	EXPECT_EQ(g_list_length(editor->ext_list), 2U);
}

TEST_F(PluginDiscovery, UserFilesTakePrecedenceAndHiddenFilesMaskFallbacks)
{
	const auto preferred = write_plugin("override.desktop");
	write_plugin("override.desktop", "", "fallback");
	write_plugin("hidden.desktop", "Hidden=true\n");
	write_plugin("hidden.desktop", "", "fallback");
	write_plugin("invalid.desktop", "Type=Link\n");
	const auto fallback = write_plugin("invalid.desktop", "", "fallback");
	install(editor_load_desktop_files({folder(), folder("fallback")}, nullptr));
	ASSERT_NE(get_editor_by_command("override.desktop"), nullptr);
	EXPECT_STREQ(get_editor_by_command("override.desktop")->file, preferred.c_str());
	EXPECT_EQ(get_editor_by_command("hidden.desktop"), nullptr);
	ASSERT_NE(get_editor_by_command("invalid.desktop"), nullptr);
	EXPECT_STREQ(get_editor_by_command("invalid.desktop")->file, fallback.c_str());
}

#ifdef _WIN32
TEST_F(PluginDiscovery, WindowsPluginPathsAndRequirements)
{
	auto *saved_appdir = gq_appdir;
	gq_appdir = directory;
	const auto directories = editor_get_desktop_dirs();
	gq_appdir = saved_appdir;
	g_autofree gchar *expected = g_build_filename(directory, "applications", nullptr);
	ASSERT_GE(directories.size(), 2U);
	EXPECT_EQ(directories[1], expected);

	write_plugin("available.desktop", "X-Geeqie-Windows-Requires=geeqie-missing|cmd.exe;\n");
	write_plugin("missing.desktop", "X-Geeqie-Windows-Requires=cmd.exe;geeqie-missing;\n");
	install(editor_load_desktop_files({directories[1]}, nullptr));
	EXPECT_NE(get_editor_by_command("available.desktop"), nullptr);
	EXPECT_EQ(get_editor_by_command("missing.desktop"), nullptr);
}
#endif

TEST_F(PluginDiscovery, ExecutableChecksAndDisabledPluginsArePreserved)
{
	const auto disabled = write_plugin("disabled.desktop", "TryExec=/bin/true\n");
	write_plugin("missing.desktop", "TryExec=/nonexistent/geeqie-plugin-test\n");
	options->disabled_plugins.push_back(disabled);
	install(editor_load_desktop_files({folder()}, nullptr));
	ASSERT_NE(get_editor_by_command("disabled.desktop"), nullptr);
	EXPECT_TRUE(get_editor_by_command("disabled.desktop")->disabled);
	EXPECT_EQ(get_editor_by_command("missing.desktop"), nullptr);
	EXPECT_TRUE(editor_list_get().empty());
	EXPECT_EQ(g_list_model_get_n_items(G_LIST_MODEL(desktop_file_list)), 2U);
}

TEST_F(PluginDiscovery, MimeTypesUseSharedDatabaseExtensionsAndAliases)
{
	filter_add_defaults();
	// Exercise document MIME types even when the PDF loader is unavailable.
	filter_add("test-pdf", "Test PDF", ".pdf", FORMAT_CLASS_DOCUMENT, FALSE, FALSE, TRUE);
	filter_rebuild();
	write_plugin("jpeg.desktop", "MimeType=image/jpeg;\n");
	write_plugin("bitmap.desktop", "MimeType=image/x-bmp;\n");
	write_plugin("pdf.desktop", "MimeType=application/pdf;\n");
	install(editor_load_desktop_files({folder()}, nullptr));
	for (const auto &entry : {std::make_pair("jpeg.desktop", ".jpe"),
	                          std::make_pair("bitmap.desktop", ".bmp"),
	                          std::make_pair("pdf.desktop", ".pdf")})
		{
		const auto *editor = get_editor_by_command(entry.first);
		ASSERT_NE(editor, nullptr);
		EXPECT_FALSE(editor->hidden);
		EXPECT_NE(g_list_find_custom(editor->ext_list, entry.second,
		                            reinterpret_cast<GCompareFunc>(g_strcmp0)), nullptr);
		}
}

TEST_F(PluginDiscovery, MimeWildcardDoesNotAcceptUnrelatedFiles)
{
	filter_add_defaults();
	filter_rebuild();
	write_plugin("images.desktop", "MimeType=image/*;\n");
	install(editor_load_desktop_files({folder()}, nullptr));
	const auto *editor = get_editor_by_command("images.desktop");
	ASSERT_NE(editor, nullptr);
	EXPECT_FALSE(editor->hidden);
	for (const auto &entry : {std::make_pair("/nonexistent/test.jpg", true),
	                          std::make_pair("/nonexistent/test.pdf", false)})
		{
		auto *fd = file_data_new_simple(entry.first);
		GList *files = g_list_append(nullptr, fd);
		const auto flags = editor_command_parse(editor, files, FALSE, nullptr);
		EXPECT_EQ(editor_errors(flags) == 0, entry.second);
		g_list_free(files);
		file_data_unref(fd);
		}
}

TEST_F(PluginDiscovery, ExplicitExtensionsOverrideMimeTypes)
{
	write_plugin("override-mime.desktop", "MimeType=image/jpeg;\nX-Geeqie-File-Extensions=.png\n");
	write_plugin("unknown-mime.desktop", "MimeType=application/x-geeqie-nonexistent-type;\n");
	install(editor_load_desktop_files({folder()}, nullptr));
	const auto *editor = get_editor_by_command("override-mime.desktop");
	ASSERT_NE(editor, nullptr);
	ASSERT_EQ(g_list_length(editor->ext_list), 1U);
	EXPECT_STREQ(static_cast<const gchar *>(editor->ext_list->data), ".png");
	EXPECT_EQ(get_editor_by_command("unknown-mime.desktop"), nullptr);
}

TEST_F(PluginDiscovery, EmptyAndCancelledDiscovery)
{
	EXPECT_TRUE(editor_load_desktop_files({folder(), folder("missing")}, nullptr).empty());
	write_plugin("cancelled.desktop");
	g_autoptr(GCancellable) cancellable = g_cancellable_new();
	g_cancellable_cancel(cancellable);
	EXPECT_TRUE(editor_load_desktop_files({folder()}, cancellable).empty());
	install({});
	EXPECT_TRUE(editor_list_get().empty());
}

TEST_F(PluginDiscovery, ReloadFinishConsumesWorkerResultsOnlyOnce)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	ASSERT_TRUE(gtk_init_check());
	write_plugin("geeqie-worker-reload-test.desktop");
	g_clear_object(&desktop_file_list);
	// Discovery snapshots this path, so restoring it does not affect a running worker.
	gchar *saved_appdir = gq_appdir;
	gq_appdir = directory;
	layout_editors_reload_start();
	EXPECT_NE(desktop_file_list, nullptr);
	layout_editors_reload_start();
	gq_appdir = saved_appdir;
	layout_editors_reload_finish();
	EXPECT_NE(get_editor_by_command("geeqie-worker-reload-test.desktop"), nullptr);
	const guint count = g_list_model_get_n_items(G_LIST_MODEL(desktop_file_list));
	// Pending task completion callbacks must not install a consumed or superseded result.
	while (g_main_context_iteration(nullptr, FALSE)) {}
	EXPECT_NE(get_editor_by_command("geeqie-worker-reload-test.desktop"), nullptr);
	EXPECT_EQ(g_list_model_get_n_items(G_LIST_MODEL(desktop_file_list)), count);
	layout_editors_reload_finish();
}

TEST_F(PluginDiscovery, AsyncReloadPublishesOnMainThread)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	ASSERT_TRUE(gtk_init_check());
	write_plugin("geeqie-worker-async-test.desktop");
	const gulong handler = g_signal_connect(desktop_file_list, "items-changed",
		G_CALLBACK(+[](GListModel *, guint, guint, guint, gpointer main_thread)
			{
			EXPECT_EQ(g_thread_self(), main_thread);
			}), g_thread_self());
	gchar *saved_appdir = gq_appdir;
	gq_appdir = directory;
	layout_editors_reload_start();
	gq_appdir = saved_appdir;
	EXPECT_EQ(get_editor_by_command("geeqie-worker-async-test.desktop"), nullptr);
	bool found = false;
	const gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
	while (!found && g_get_monotonic_time() < deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		const auto plugins = editor_list_get();
		found = std::any_of(plugins.begin(), plugins.end(), [](const EditorDescription *editor)
			{
			return g_str_equal(editor->key, "geeqie-worker-async-test.desktop");
			});
		if (!found) g_usleep(1000);
		}
	g_signal_handler_disconnect(desktop_file_list, handler);
	EXPECT_TRUE(found);
	layout_editors_reload_finish();
}

class PluginGroups : public PluginDiscovery
{
protected:
	void SetUp() override
	{
		PluginDiscovery::SetUp();
		g_autofree gchar *special_directory = g_strconcat(directory, " #? 100% Grüße", nullptr);
		ASSERT_EQ(g_rename(directory, special_directory), 0);
		g_free(directory);
		directory = g_steal_pointer(&special_directory);
		filter_add_defaults();
		filter_rebuild();
		sidecar_ext_parse(".cr2;.jpg;.xmp");
		for (const auto *extension : {".cr2", ".jpg", ".xmp"})
			{
			const auto path = folder() + "/photo #? 100% Grüße 'quoted' $cash `literal` ; &" + extension;
			ASSERT_TRUE(g_file_set_contents(path.c_str(), "test", -1, nullptr));
			paths.push_back(path);
			members.push_back(path);
			}
		group = file_data_new_group(members.front().c_str());
		ASSERT_NE(group, nullptr);
		ASSERT_EQ(g_list_length(group->sidecar_files), 2U);
		child = static_cast<FileData *>(group->sidecar_files->data);
	}

	void TearDown() override
	{
		file_data_unref(group);
		sidecar_ext_parse(options->sidecar.ext);
		PluginDiscovery::TearDown();
	}

	EditorDescription *plugin(const std::string &exec, const std::string &extra = "X-Geeqie-Expand-Groups=true\n")
	{
		const auto key = "groups-" + std::to_string(counter++) + ".desktop";
		write_plugin(key.c_str(), ("Exec=" + exec + "\n" + extra).c_str());
		install(editor_load_desktop_files({folder()}, nullptr));
		return get_editor_by_command(key.c_str());
	}

	static GList *selection(std::initializer_list<FileData *> files)
	{
		GList *list = nullptr;
		for (auto *fd : files) list = g_list_append(list, file_data_ref(fd));
		return list;
	}

	static std::vector<std::string> run(EditorDescription *editor, GList *files, gboolean consider_sidecars = TRUE)
	{
		g_autofree gchar *command = nullptr;
		const auto flags = editor_command_parse(editor, files, consider_sidecars, &command);
		EXPECT_EQ(editor_errors(flags), 0);
		if (editor_errors(flags)) return {};
		g_autofree gchar *output = nullptr;
		g_autoptr(GError) error = nullptr;
		gint status = 0;
		const gchar *argv[] = {"/bin/sh", "-c", command, nullptr};
		EXPECT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(argv), nullptr, G_SPAWN_DEFAULT, nullptr, nullptr,
		                         &output, nullptr, &status, &error));
		EXPECT_TRUE(g_spawn_check_wait_status(status, nullptr));
		if (!output) return {};
		g_auto(GStrv) lines = g_strsplit(output, "\n", -1);
		std::vector<std::string> result;
		for (gchar **line = lines; *line; ++line)
			if (**line) result.emplace_back(*line);
		return result;
	}

	FileData *group = nullptr;
	FileData *child = nullptr;
	std::vector<std::string> members;
	int counter = 0;
};

TEST_F(PluginGroups, ExpandsGroupsAndDeduplicatesOverlappingSelections)
{
	auto *editor = plugin("printf '%%s\\n' %F");
	ASSERT_NE(editor, nullptr);
	ASSERT_TRUE(editor->expand_groups);
	for (auto *first : {group, child})
		{
		g_autoptr(FileDataList) list = selection({first, child, group, first});
		const auto files = run(editor, list);
		ASSERT_EQ(files.size(), 3U);
		EXPECT_EQ(files.front(), group->path);
		for (const auto &path : members) EXPECT_EQ(std::count(files.begin(), files.end(), path), 1);
		}
}

TEST_F(PluginGroups, FiltersIndividualMembersWithoutSubstitution)
{
	g_autoptr(FileDataList) list = selection({group, child});
	auto *editor = plugin("printf '%%s\\n' %F", "X-Geeqie-Expand-Groups=true\nX-Geeqie-File-Extensions=.JPG;.xmp\n");
	ASSERT_NE(editor, nullptr);
	EXPECT_EQ(run(editor, list), (std::vector<std::string>{members[1], members[2]}));
	auto *mime = plugin("printf '%%s\\n' %F", "X-Geeqie-Expand-Groups=true\nMimeType=image/jpeg;\n");
	ASSERT_NE(mime, nullptr);
	EXPECT_EQ(run(mime, list), (std::vector<std::string>{members[1]}));
	auto *missing = plugin("printf '%%s\\n' %F", "X-Geeqie-Expand-Groups=true\nX-Geeqie-File-Extensions=.png\n");
	ASSERT_NE(missing, nullptr);
	EXPECT_EQ(editor_errors(editor_command_parse(missing, list, TRUE, nullptr)), EDITOR_ERROR_NO_FILE);
	g_autofree gchar *output = nullptr;
	EXPECT_EQ(editor_errors(editor_command_parse(missing, list, TRUE, &output)), EDITOR_ERROR_NO_FILE);
	EXPECT_EQ(output, nullptr);
}

TEST_F(PluginGroups, ProducesEscapedFileUris)
{
	auto *editor = plugin("printf '%%s\\n' %U");
	ASSERT_NE(editor, nullptr);
	g_autoptr(FileDataList) list = selection({child});
	const auto uris = run(editor, list);
	ASSERT_EQ(uris.size(), 3U);
	for (size_t i = 0; i < members.size(); ++i)
		{
		g_autofree gchar *path = g_filename_from_uri(uris[i].c_str(), nullptr, nullptr);
		EXPECT_STREQ(path, members[i].c_str());
		EXPECT_EQ(uris[i].find(' '), std::string::npos);
		}
}

TEST_F(PluginGroups, LegacyPluginsEscapeUrisAndPreserveLiteralPaths)
{
	g_autoptr(FileDataList) list = selection({group, child});
	for (const auto *field : {"%f", "%F", "%u", "%U"})
		{
		SCOPED_TRACE(field);
		auto *editor = plugin(std::string("printf '%%s\\n' ") + field, "");
		ASSERT_NE(editor, nullptr);
		ASSERT_FALSE(editor->expand_groups);
		std::vector<std::string> expected{group->path};
		if (field[1] == 'F' || field[1] == 'U') expected.emplace_back(child->path);
		const auto arguments = run(editor, list);
		ASSERT_EQ(arguments.size(), expected.size());
		if (field[1] == 'f' || field[1] == 'F')
			{
			EXPECT_EQ(arguments, expected);
			continue;
			}
		for (size_t i = 0; i < arguments.size(); ++i)
			{
			g_autofree gchar *path = g_filename_from_uri(arguments[i].c_str(), nullptr, nullptr);
			EXPECT_STREQ(path, expected[i].c_str());
			EXPECT_EQ(arguments[i].find_first_of("#? "), std::string::npos);
			EXPECT_NE(arguments[i].find("%23"), std::string::npos);
			EXPECT_NE(arguments[i].find("%25"), std::string::npos);
			EXPECT_TRUE(g_str_is_ascii(arguments[i].c_str()));
			}
		}
}

TEST_F(PluginGroups, LegacyPluginsAndExplicitNoSidecarParsingAreUnchanged)
{
	g_autoptr(FileDataList) list = selection({group});
	auto *legacy = plugin("printf '%%s\\n' %F", "");
	ASSERT_NE(legacy, nullptr);
	EXPECT_FALSE(legacy->expand_groups);
	EXPECT_EQ(run(legacy, list), (std::vector<std::string>{members[0]}));
	auto *substitute = plugin("printf '%%s\\n' %F", "X-Geeqie-File-Extensions=.jpg\n");
	ASSERT_NE(substitute, nullptr);
	EXPECT_EQ(run(substitute, list), (std::vector<std::string>{members[1]}));
	auto *expanded = plugin("printf '%%s\\n' %F");
	ASSERT_NE(expanded, nullptr);
	EXPECT_EQ(run(expanded, list, FALSE), (std::vector<std::string>{members[0]}));
}

TEST_F(PluginGroups, RejectsSingleFileAndDestinationCommands)
{
	for (const auto *exec : {"/bin/true %f", "/bin/true %u", "/bin/true", "/bin/true %F %f"})
		{
		auto *editor = plugin(exec);
		ASSERT_NE(editor, nullptr);
		EXPECT_NE(editor->flags & EDITOR_ERROR_INCOMPATIBLE, 0);
		}
	auto *editor = plugin("/bin/true %F", "X-Geeqie-Expand-Groups=true\nX-Geeqie-Filter=true\n");
	ASSERT_NE(editor, nullptr);
	EXPECT_NE(editor->flags & EDITOR_ERROR_INCOMPATIBLE, 0);
}

} // namespace
