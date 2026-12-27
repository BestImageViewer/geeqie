/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <sys/resource.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include <config.h>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "accelerators.h"
#include "action-history.h"
#include "actions.h"
#include "bar-sort.h"
#include "bar.h"
#include "color-label.h"
#include "collect-io.h"
#include "collect.h"
#include "compat.h"
#include "command-line-handling.h"
#include "date-time.h"
#include "diagnostic-report.h"
#include "dupe.h"
#include "filedata.h"
#include "filefilter.h"
#include "fullscreen.h"
#include "history-list.h"
#include "image.h"
#include "image-load.h"
#include "img-view.h"
#include "intl.h"
#include "layout-config.h"
#include "layout-image.h"
#include "layout-util.h"
#include "layout.h"
#include "logwindow.h"
#include "main-defines.h"
#include "main.h"
#include "memory-guard.h"
#include "options.h"
#include "pan-view.h"
#include "pan-view/pan-types.h"
#include "pan-view/pan-view-search.h"
#include "pixbuf-renderer.h"
#include "preferences.h"
#include "rcfile.h"
#include "search.h"
#include "search-presets.h"
#include "slideshow.h"
#include "shortcuts.h"
#include "signal-handler.h"
#include "shortcut-upgrade.h"
#include "trash.h"
#include "ui-bookmark.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-tabcomp.h"
#include "ui-utildlg.h"
#include "view-dir.h"
#include "view-file.h"
#include "window-fullscreen.h"
#include "window-position.h"

#if HAVE_ARCHIVE
#include <archive.h>
#include <archive_entry.h>
#endif

namespace
{

/* Returns the buttons of a bookmark list in display order */
std::vector<GtkWidget *> bookmark_buttons(GtkWidget *bookmarks)
{
	auto *box = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(bookmarks));
	if (GTK_IS_VIEWPORT(box)) box = gtk_viewport_get_child(GTK_VIEWPORT(box));
	auto *items = gtk_widget_get_first_child(box);

	std::vector<GtkWidget *> buttons;
	for (auto *child = items ? gtk_widget_get_first_child(items) : nullptr; child; child = gtk_widget_get_next_sibling(child))
		{
		buttons.push_back(GTK_IS_FLOW_BOX_CHILD(child) ? gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(child)) : child);
		}

	return buttons;
}

GtkWidget *find_widget(GtkWidget *widget, GType type, const gchar *label = nullptr)
{
	if (G_TYPE_CHECK_INSTANCE_TYPE(widget, type))
		{
		const gchar *text = GTK_IS_BUTTON(widget) ? gtk_button_get_label(GTK_BUTTON(widget)) :
		                    GTK_IS_CHECK_BUTTON(widget) ? gtk_check_button_get_label(GTK_CHECK_BUTTON(widget)) :
		                    GTK_IS_LABEL(widget) ? gtk_label_get_text(GTK_LABEL(widget)) : nullptr;
		if (!label || g_strcmp0(text, label) == 0) return widget;
		}
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		if (auto *found = find_widget(child, type, label)) return found;
	return nullptr;
}

GObject *find_controller(GtkWidget *widget, GType type, guint &skip)
{
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(widget);
	for (guint i = 0; i < g_list_model_get_n_items(controllers); i++)
		{
		g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
		if (!G_TYPE_CHECK_INSTANCE_TYPE(controller, type)) continue;
		if (skip == 0) return G_OBJECT(g_object_ref(controller));
		skip--;
		}
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		if (auto *found = find_controller(child, type, skip)) return found;
	return nullptr;
}

class LayoutConfigKeyboard : public testing::Test
{
protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		window = gtk_window_new();
		config = layout_config_new(2, "123");
		gtk_window_set_child(GTK_WINDOW(window), config);
		gtk_window_set_default_size(GTK_WINDOW(window), 600, 350);
		gtk_window_present(GTK_WINDOW(window));
		list = find_widget(config, GTK_TYPE_LIST_VIEW);
		ASSERT_NE(list, nullptr);
		selection = GTK_SINGLE_SELECTION(gtk_list_view_get_model(GTK_LIST_VIEW(list)));
		up = find_widget(config, GTK_TYPE_BUTTON, "Move _Up");
		down = find_widget(config, GTK_TYPE_BUTTON, "Move _Down");
		ASSERT_NE(up, nullptr);
		ASSERT_NE(down, nullptr);
		g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(list);
		for (guint i = 0; i < g_list_model_get_n_items(controllers); i++)
			{
			g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
			if (GTK_IS_EVENT_CONTROLLER_KEY(controller) &&
			    gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(controller)) == GTK_PHASE_CAPTURE)
				keys = GTK_EVENT_CONTROLLER_KEY(controller);
			}
		ASSERT_NE(keys, nullptr);
		ASSERT_TRUE(settle());
	}

	void TearDown() override
	{
		if (window) gtk_window_destroy(GTK_WINDOW(window));
		while (g_main_context_iteration(nullptr, FALSE)) {}
	}

	bool settle()
	{
		const gint64 deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
		while (g_get_monotonic_time() < deadline)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			if (gtk_widget_get_mapped(list) && gtk_widget_get_width(list) > 0) return true;
			g_usleep(1000);
			}
		return false;
	}

	gboolean key(guint keyval, GdkModifierType modifiers = GDK_CONTROL_MASK)
	{
		gboolean handled = FALSE;
		g_signal_emit_by_name(keys, "key-pressed", keyval, 0, modifiers, &handled);
		return handled;
	}

	void expect_order(const gchar *expected)
	{
		gint style = -1;
		g_autofree gchar *order = layout_config_get(config, &style);
		EXPECT_STREQ(order, expected);
		EXPECT_EQ(style, 2);
	}

	GtkWidget *window = nullptr;
	GtkWidget *config = nullptr;
	GtkWidget *list = nullptr;
	GtkWidget *up = nullptr;
	GtkWidget *down = nullptr;
	GtkSingleSelection *selection = nullptr;
	GtkEventControllerKey *keys = nullptr;
};

TEST_F(LayoutConfigKeyboard, ButtonsMoveTheSelectedPaneAndRespectBoundaries)
{
	expect_order("123");
	EXPECT_FALSE(gtk_widget_get_sensitive(up));
	EXPECT_TRUE(gtk_widget_get_sensitive(down));
	GObject *selected = G_OBJECT(gtk_single_selection_get_selected_item(selection));
	g_signal_emit_by_name(down, "clicked");
	expect_order("213");
	EXPECT_EQ(gtk_single_selection_get_selected(selection), 1);
	EXPECT_EQ(gtk_single_selection_get_selected_item(selection), selected);
	EXPECT_TRUE(gtk_widget_get_sensitive(up));
	EXPECT_TRUE(gtk_widget_get_sensitive(down));
	g_signal_emit_by_name(down, "clicked");
	expect_order("231");
	EXPECT_FALSE(gtk_widget_get_sensitive(down));
	EXPECT_EQ(gtk_single_selection_get_selected_item(selection), selected);
	g_signal_emit_by_name(up, "clicked");
	g_signal_emit_by_name(up, "clicked");
	expect_order("123");
	EXPECT_FALSE(gtk_widget_get_sensitive(up));
}

TEST_F(LayoutConfigKeyboard, ControlArrowsMoveWithoutWrappingOrHandlingOtherKeys)
{
	gtk_single_selection_set_selected(selection, 1);
	GObject *selected = G_OBJECT(gtk_single_selection_get_selected_item(selection));
	EXPECT_FALSE(key(GDK_KEY_Down, static_cast<GdkModifierType>(0)));
	EXPECT_FALSE(key(GDK_KEY_Up, static_cast<GdkModifierType>(GDK_CONTROL_MASK | GDK_SHIFT_MASK)));
	EXPECT_FALSE(key(GDK_KEY_Left));
	expect_order("123");
	EXPECT_TRUE(key(GDK_KEY_Up));
	expect_order("213");
	EXPECT_EQ(gtk_single_selection_get_selected(selection), 0);
	EXPECT_TRUE(key(GDK_KEY_Up));
	expect_order("213");
	EXPECT_TRUE(key(GDK_KEY_KP_Down));
	EXPECT_TRUE(key(GDK_KEY_Down));
	expect_order("132");
	EXPECT_EQ(gtk_single_selection_get_selected(selection), 2);
	EXPECT_EQ(gtk_single_selection_get_selected_item(selection), selected);
	EXPECT_TRUE(key(GDK_KEY_Down));
	expect_order("132");
}

TEST_F(LayoutConfigKeyboard, ReorderingRoundTripsAllPaneOrders)
{
	const gchar *orders[] = {"123", "132", "213", "231", "312", "321"};
	for (const gchar *order : orders)
		{
		g_autoptr(GtkWidget) variant = layout_config_new(1, order);
		g_object_ref_sink(variant);
		auto *variant_list = find_widget(variant, GTK_TYPE_LIST_VIEW);
		auto *variant_selection = GTK_SINGLE_SELECTION(gtk_list_view_get_model(GTK_LIST_VIEW(variant_list)));
		gtk_single_selection_set_selected(variant_selection, 1);
		GtkWidget *variant_up = find_widget(variant, GTK_TYPE_BUTTON, "Move _Up");
		g_signal_emit_by_name(variant_up, "clicked");
		gint style = -1;
		g_autofree gchar *saved = layout_config_get(variant, &style);
		gchar expected[] = {order[1], order[0], order[2], '\0'};
		EXPECT_STREQ(saved, expected);
		EXPECT_EQ(style, 1);
		g_autoptr(GtkWidget) restored = layout_config_new(style, saved);
		g_object_ref_sink(restored);
		g_autofree gchar *round_trip = layout_config_get(restored, &style);
		EXPECT_STREQ(round_trip, saved);
		}
}

TEST_F(LayoutConfigKeyboard, KeyboardMovesFocusWithTheSelectedPane)
{
	gtk_widget_grab_focus(list);
	EXPECT_TRUE(key(GDK_KEY_Down));
	EXPECT_TRUE(key(GDK_KEY_Down));
	expect_order("231");
	const gint64 deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
	bool focused_selected_pane = false;
	while (!focused_selected_pane && g_get_monotonic_time() < deadline)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(window));
		if (focus && focus != list && gtk_widget_is_ancestor(focus, list))
			{
			while (gtk_widget_get_parent(focus) != list) focus = gtk_widget_get_parent(focus);
			focused_selected_pane = find_widget(focus, GTK_TYPE_LABEL, "Tools") != nullptr;
			}
		if (!focused_selected_pane) g_usleep(1000);
		}
	EXPECT_TRUE(focused_selected_pane);
	EXPECT_EQ(gtk_single_selection_get_selected(selection), 2);
}

TEST_F(LayoutConfigKeyboard, DraggingStillMovesAndSelectsTheDraggedPane)
{
	gtk_single_selection_set_selected(selection, 1);
	guint skip = 0;
	g_autoptr(GObject) drag = find_controller(list, GTK_TYPE_DRAG_SOURCE, skip);
	skip = 2;
	g_autoptr(GObject) drop = find_controller(list, GTK_TYPE_DROP_TARGET, skip);
	ASSERT_NE(drag, nullptr);
	ASSERT_NE(drop, nullptr);
	g_autoptr(GdkContentProvider) provider = nullptr;
	g_signal_emit_by_name(drag, "prepare", 0.0, 0.0, &provider);
	ASSERT_NE(provider, nullptr);
	g_autoptr(GObject) source = G_OBJECT(g_list_model_get_item(G_LIST_MODEL(selection), 0));
	g_auto(GValue) value = G_VALUE_INIT;
	g_value_init(&value, G_OBJECT_TYPE(source));
	ASSERT_TRUE(gdk_content_provider_get_value(provider, &value, nullptr));
	GtkWidget *target = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(drop));
	gboolean accepted = FALSE;
	g_signal_emit_by_name(drop, "drop", &value, 0.0, static_cast<double>(gtk_widget_get_height(target)), &accepted);
	EXPECT_TRUE(accepted);
	expect_order("231");
	EXPECT_EQ(gtk_single_selection_get_selected(selection), 2);
	EXPECT_EQ(gtk_single_selection_get_selected_item(selection), source);
}

struct ShortcutOverride
{
	const char *name;
	gchar *previous;
	explicit ShortcutOverride(const char *action) : name(action), previous(g_key_file_get_value(get_keyfile_merged(), action, "accels", nullptr)) {}
	~ShortcutOverride()
	{
		if (previous) g_key_file_set_value(get_keyfile_merged(), name, "accels", previous);
		else g_key_file_remove_key(get_keyfile_merged(), name, "accels", nullptr);
		g_free(previous);
	}
	void set(const char *binding) const { g_key_file_set_string(get_keyfile_merged(), name, "accels", binding); }
};

GtkEventControllerKey *context_controller(GtkWidget *window, const char *name)
{
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(window);
	for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
		{
		g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
		if (GTK_IS_EVENT_CONTROLLER_KEY(controller) && g_strcmp0(gtk_event_controller_get_name(GTK_EVENT_CONTROLLER(controller)), name) == 0)
			return GTK_EVENT_CONTROLLER_KEY(controller);
		}
	return nullptr;
}

class PartialLayoutConfig : public testing::Test
{
protected:
	void SetUp() override
	{
		if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		setup_default_options(options);
		saved_hamburger = options->hamburger_menu;
		saved_expand = options->expand_menu_toolbar;
		saved_menu_settings = true;
		filter_add_defaults();
		filter_rebuild();
		accel_map_load_merged();
		previous_app = g_application_get_default();
		if (previous_app) g_object_ref(previous_app);
		static GtkApplication *test_app = nullptr;
		if (!test_app)
			{
			test_app = gtk_application_new("org.geeqie.PartialLayoutTest", G_APPLICATION_NON_UNIQUE);
			ASSERT_TRUE(g_application_register(G_APPLICATION(test_app), nullptr, nullptr));
			}
		app = GTK_APPLICATION(g_object_ref(test_app));
		g_application_set_default(G_APPLICATION(app));
		directory = g_dir_make_tmp("geeqie-partial-layout-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		const gchar *names[] = {"style", "order", "home_path", "startup_path", "show_info_pixel", "show_thumbnails", "animate", nullptr};
		const gchar *values[] = {"2", "321", directory, "2", "true", "true", "false", nullptr};
		layout = layout_new_from_config(names, values, FALSE);
		ASSERT_NE(layout, nullptr);
		id = layout->options.id;
	}

	void TearDown() override
	{
		if (layout) layout_free(layout);
		if (saved_menu_settings)
			{
			options->hamburger_menu = saved_hamburger;
			options->expand_menu_toolbar = saved_expand;
			}
		if (app)
			{
			g_application_set_default(previous_app);
			g_clear_object(&app);
			}
		g_clear_object(&previous_app);
		if (directory) g_rmdir(directory);
		g_free(directory);
	}

	void expect_preserved(bool info_pixel = true)
	{
		EXPECT_EQ(layout->options.style, 2);
		EXPECT_STREQ(layout->options.order, "321");
		EXPECT_STREQ(layout->options.id, id.c_str());
		EXPECT_STREQ(layout->options.home_path, directory);
		EXPECT_EQ(layout->options.startup_path, STARTUP_PATH_HOME);
		EXPECT_EQ(layout->options.show_info_pixel, info_pixel);
		EXPECT_TRUE(layout->options.show_thumbnails);
		EXPECT_FALSE(layout->options.animate);
	}

	static bool wait_layout(const std::function<bool()> &ready)
	{
		const auto deadline = g_get_monotonic_time() + (2 * G_TIME_SPAN_SECOND);
		while (g_get_monotonic_time() < deadline)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			if (ready()) return true;
			g_usleep(1000);
			}
		return false;
	}

	bool sort_width_settled()
	{
		return layout->sort_manager_restore_id == 0 && layout->bar_sort &&
		       gtk_widget_get_mapped(layout->bar_sort) && gtk_widget_get_width(layout->bar_sort) > 0 &&
		       gtk_widget_get_width(layout->utility_paned) == gtk_paned_get_position(GTK_PANED(layout->sort_manager_paned));
	}

	LayoutWindow *layout = nullptr;
	GtkApplication *app = nullptr;
	GApplication *previous_app = nullptr;
	gchar *directory = nullptr;
	std::string id;
	gboolean saved_hamburger = FALSE;
	gboolean saved_expand = FALSE;
	bool saved_menu_settings = false;
};

TEST_F(PartialLayoutConfig, MetadataProgressTakesPriorityRegardlessOfTranslatedText)
{
	auto *bar = GTK_PROGRESS_BAR(layout->info_progress_bar);
	layout_status_update_progress(layout, FileViewProgressKind::METADATA, 0.4, "Metadaten werden geladen");
	layout_status_update_progress(layout, FileViewProgressKind::THUMBNAILS, 0.8, "Vorschaubilder werden geladen");
	EXPECT_DOUBLE_EQ(gtk_progress_bar_get_fraction(bar), 0.4);
	EXPECT_STREQ(gtk_progress_bar_get_text(bar), "Metadaten werden geladen");

	// Finishing thumbnails must not clear an ongoing metadata operation.
	layout_status_update_progress(layout, FileViewProgressKind::THUMBNAILS, 0, nullptr);
	EXPECT_DOUBLE_EQ(gtk_progress_bar_get_fraction(bar), 0.4);
	layout_status_update_progress(layout, FileViewProgressKind::METADATA, 0, nullptr);
	layout_status_update_progress(layout, FileViewProgressKind::THUMBNAILS, 0.8, "Vorschaubilder werden geladen");
	EXPECT_DOUBLE_EQ(gtk_progress_bar_get_fraction(bar), 0.8);

	layout_status_update_progress(layout, FileViewProgressKind::METADATA, 0.4, "Metadaten werden geladen");
	layout_status_update_progress(layout, FileViewProgressKind::RESET, 0, nullptr);
	layout_status_update_progress(layout, FileViewProgressKind::THUMBNAILS, 0.2, "Vorschaubilder werden geladen");
	EXPECT_DOUBLE_EQ(gtk_progress_bar_get_fraction(bar), 0.2);
}

TEST_F(PartialLayoutConfig, ProgressPriorityIsIndependentForEachWindow)
{
	std::unique_ptr<LayoutWindow, decltype(&layout_free)> other(layout_new_from_default(), layout_free);
	ASSERT_NE(other, nullptr);
	layout_status_update_progress(layout, FileViewProgressKind::METADATA, 0.4, "metadata");
	layout_status_update_progress(other.get(), FileViewProgressKind::THUMBNAILS, 0.8, "thumbnails");
	EXPECT_DOUBLE_EQ(gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(other->info_progress_bar)), 0.8);
	layout_status_update_progress(other.get(), FileViewProgressKind::RESET, 0, nullptr);
	layout_status_update_progress(layout, FileViewProgressKind::THUMBNAILS, 0.8, "thumbnails");
	EXPECT_DOUBLE_EQ(gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(layout->info_progress_bar)), 0.4);
}

TEST_F(PartialLayoutConfig, SkippingSavedLayoutsStillLoadsGlobalPreferences)
{
	const gboolean saved = options->tree_descend_subdirs;
	const auto count = layout_window_count();
	const std::string xml = "<gq><global tree_descend_subdirs=\"" +
	    std::string(saved ? "false" : "true") + "\"/><layout id=\"" + id +
	    "\" style=\"0\"><bar/></layout><layout id=\"skipped-layout\"/></gq>";
	EXPECT_TRUE(load_config_from_buf(xml.c_str(), xml.size(), TRUE, false));
	EXPECT_EQ(options->tree_descend_subdirs, !saved);
	EXPECT_EQ(layout_window_count(), count);
	expect_preserved();
	options->tree_descend_subdirs = saved;
}

TEST_F(PartialLayoutConfig, SlideshowSpeedStepUsesTenthsAndPreservesDelayLimits)
{
	struct Restore
	{
		decltype(options->slideshow) saved = options->slideshow;
		~Restore() { options->slideshow = saved; }
	} restore;
	const auto faster = [&]() { return gtk_widget_activate_action(layout->window, "win.main-win-slideshow-faster", nullptr); };
	const auto slower = [&]() { return gtk_widget_activate_action(layout->window, "win.main-win-slideshow-slower", nullptr); };
	options->slideshow.delay = 50;
	options->slideshow.delay_step = 5;
	ASSERT_TRUE(faster());
	EXPECT_EQ(options->slideshow.delay, 45);
	ASSERT_TRUE(slower());
	EXPECT_EQ(options->slideshow.delay, 50);
	options->slideshow.delay_step = 2;
	ASSERT_TRUE(faster());
	EXPECT_EQ(options->slideshow.delay, 48);
	ASSERT_TRUE(slower());
	EXPECT_EQ(options->slideshow.delay, 50);
	options->slideshow.delay = 2;
	ASSERT_TRUE(faster());
	EXPECT_EQ(options->slideshow.delay, 1);
	ASSERT_TRUE(slower());
	EXPECT_EQ(options->slideshow.delay, 3);
	const auto maximum = static_cast<gint>(SLIDESHOW_MAX_SECONDS * SLIDESHOW_SUBSECOND_PRECISION);
	options->slideshow.delay = maximum - 1;
	ASSERT_TRUE(slower());
	EXPECT_EQ(options->slideshow.delay, maximum);
	ASSERT_TRUE(faster());
	EXPECT_EQ(options->slideshow.delay, maximum - 2);
	options->slideshow.delay = 50;
	options->slideshow.delay_step = 0;
	ASSERT_TRUE(faster());
	EXPECT_EQ(options->slideshow.delay, 49);

	const gchar config[] = "<gq><global slideshow.delay_step='0.2'/></gq>";
	ASSERT_TRUE(load_config_from_buf(config, sizeof(config) - 1, FALSE));
	EXPECT_EQ(options->slideshow.delay_step, 2);
	g_autofree gchar *path = g_build_filename(directory, "slideshow-step.xml", nullptr);
	ASSERT_TRUE(save_config_to_file(path, options, nullptr));
	g_autofree gchar *text = nullptr;
	gsize length = 0;
	ASSERT_TRUE(g_file_get_contents(path, &text, &length, nullptr));
	g_unlink(path);
	EXPECT_NE(strstr(text, "slideshow.delay_step = \"0.2\""), nullptr);
	const gchar invalid[] = "<gq><global slideshow.delay_step='-1'/></gq>";
	ASSERT_TRUE(load_config_from_buf(invalid, sizeof(invalid) - 1, FALSE));
	EXPECT_EQ(options->slideshow.delay_step, 1);
}

TEST_F(PartialLayoutConfig, NarrowToolsScrollMenuAndLocationControls)
{
	options->expand_menu_toolbar = FALSE;
	options->hamburger_menu = FALSE;
	layout_style_set(layout, 0, "123");
	gtk_window_set_default_size(GTK_WINDOW(layout->window), 1000, 700);
	gtk_window_present(GTK_WINDOW(layout->window));
	gtk_paned_set_position(GTK_PANED(layout->h_pane), 0);
	ASSERT_NE(layout->menu_bar_scrolled, nullptr);
	auto *menu_scroll = GTK_SCROLLED_WINDOW(layout->menu_bar_scrolled);
	auto *menu_adjustment = gtk_scrolled_window_get_hadjustment(menu_scroll);
	ASSERT_TRUE(wait_layout([&]()
		{
		return gtk_widget_get_mapped(layout->menu_bar_scrolled) &&
		       gtk_adjustment_get_upper(menu_adjustment) > gtk_adjustment_get_page_size(menu_adjustment);
		}));
	gint menu_minimum = 0;
	gtk_widget_measure(layout->menu_bar, GTK_ORIENTATION_HORIZONTAL, -1, &menu_minimum, nullptr, nullptr, nullptr);
	EXPECT_LT(gtk_widget_get_width(layout->menu_bar_scrolled), menu_minimum);
	const double end = gtk_adjustment_get_upper(menu_adjustment) - gtk_adjustment_get_page_size(menu_adjustment);
	gtk_adjustment_set_value(menu_adjustment, end);
	EXPECT_NEAR(gtk_adjustment_get_value(menu_adjustment), end, 1.0);

	auto *path_scroll = GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(layout->path_entry, GTK_TYPE_SCROLLED_WINDOW));
	ASSERT_NE(path_scroll, nullptr);
	auto *path_adjustment = gtk_scrolled_window_get_hadjustment(path_scroll);
	auto *row = gtk_widget_get_parent(layout->path_entry);
	// Even if the controls require more room, they scroll inside the narrow pane.
	gtk_widget_set_size_request(row, 400, -1);
	ASSERT_TRUE(wait_layout([&]()
		{
		return gtk_adjustment_get_upper(path_adjustment) > gtk_adjustment_get_page_size(path_adjustment);
		}));
	EXPECT_LT(gtk_widget_get_width(GTK_WIDGET(path_scroll)), 400);
	GtkPolicyType horizontal;
	GtkPolicyType vertical;
	gtk_scrolled_window_get_policy(path_scroll, &horizontal, &vertical);
	EXPECT_EQ(horizontal, GTK_POLICY_AUTOMATIC);
	EXPECT_EQ(vertical, GTK_POLICY_NEVER);
	gtk_widget_set_size_request(row, -1, -1);
	ASSERT_TRUE(gtk_widget_grab_focus(layout->path_entry));

	struct Restore
	{
		gboolean menu_bar = options->selectable_bars.menu_bar;
		~Restore() { options->selectable_bars.menu_bar = menu_bar; }
	} restore;
	options->selectable_bars.menu_bar = TRUE;
	layout_selectable_toolbars_toggle(layout);
	EXPECT_FALSE(gtk_widget_get_visible(layout->menu_bar_scrolled));
	layout_selectable_toolbars_toggle(layout);
	EXPECT_TRUE(gtk_widget_get_visible(layout->menu_bar_scrolled));
}

TEST_F(PartialLayoutConfig, FloatingToolsContextMenusUseOwnerActionsAndCoordinates)
{
	g_autofree gchar *path = g_build_filename(directory, "context.png", nullptr);
	struct Remove { const char *path; ~Remove() { g_unlink(path); } } remove{path};
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);
	gdk_pixbuf_fill(pixels, 0x336699ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
	auto file = FileData::new_simple(path);
	layout_set_fd(layout, file);
	gtk_window_present(GTK_WINDOW(layout->window));
	const std::function<GtkWidget *(GtkWidget *)> find_copy_label = [&](GtkWidget *widget) -> GtkWidget *
		{
		if (GTK_IS_LABEL(widget) && g_strcmp0(gtk_label_get_text(GTK_LABEL(widget)), _("Copy path")) == 0) return widget;
		for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
			if (auto *label = find_copy_label(child)) return label;
		return nullptr;
		};
	for (bool icons : {false, true})
		{
		layout->options.file_view_type = icons ? FILEVIEW_ICON : FILEVIEW_LIST;
		layout->options.dir_view_type = icons ? DIRVIEW_LIST : DIRVIEW_TREE;
		layout_style_set(layout, -1, nullptr);
		for (bool floating : {true, false, true, false})
			{
			SCOPED_TRACE(floating);
			layout_tools_float_set(layout, floating, FALSE);
			auto *window = floating ? layout->tools : layout->window;
			ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->vd->view); }));
			vd_pop_menu(layout->vd, layout->dir_fd, layout->vd->view, 16, 24);
			ASSERT_NE(layout->vd->popup, nullptr);
			EXPECT_EQ(gtk_widget_get_root(layout->vd->popup), GTK_ROOT(window));
			graphene_point_t point{16, 24};
			graphene_point_t expected;
			ASSERT_TRUE(gtk_widget_compute_point(layout->vd->view, window, &point, &expected));
			GdkRectangle anchor{};
			ASSERT_TRUE(gtk_popover_get_pointing_to(GTK_POPOVER(layout->vd->popup), &anchor));
			EXPECT_EQ(anchor.x, static_cast<int>(expected.x));
			EXPECT_EQ(anchor.y, static_cast<int>(expected.y));
			auto *directory_action = g_action_map_lookup_action(G_ACTION_MAP(layout->window), "dir-win-copy-path");
			ASSERT_NE(directory_action, nullptr);
			guint calls = 0;
			const auto handler = g_signal_connect(directory_action, "activate", G_CALLBACK(+[](GSimpleAction *, GVariant *, gpointer data)
				{
				++*static_cast<guint *>(data);
				}), &calls);
			EXPECT_TRUE(gtk_widget_activate_action(layout->vd->popup, "win.dir-win-copy-path", nullptr));
			EXPECT_EQ(calls, 1U);
			g_signal_handler_disconnect(directory_action, handler);
			vd_pop_menu_close(layout->vd);
			// Keyboard invocation must use the same action scope as a pointer popup.
			vd_pop_menu(layout->vd, layout->dir_fd);
			ASSERT_NE(layout->vd->popup, nullptr);
			EXPECT_EQ(gtk_widget_get_root(layout->vd->popup), GTK_ROOT(window));
			vd_pop_menu_close(layout->vd);
			layout->vf->click_fd = file;
			layout->vf->popup = vf_pop_menu(layout->vf, layout->vf->listview, 20, 30);
			ASSERT_NE(layout->vf->popup, nullptr);
			EXPECT_EQ(gtk_widget_get_root(layout->vf->popup), GTK_ROOT(window));
			auto *label = find_copy_label(layout->vf->popup);
			ASSERT_NE(label, nullptr);
			EXPECT_TRUE(gtk_widget_is_sensitive(label));
			auto *action = g_action_map_lookup_action(G_ACTION_MAP(layout->window), "view-file-copy-path");
			ASSERT_NE(action, nullptr);
			g_simple_action_set_enabled(G_SIMPLE_ACTION(action), FALSE);
			EXPECT_FALSE(gtk_widget_is_sensitive(label));
			g_simple_action_set_enabled(G_SIMPLE_ACTION(action), TRUE);
			EXPECT_TRUE(gtk_widget_is_sensitive(label));
			const bool files_ascending = layout->options.file_view_list_sort.ascending;
			ASSERT_TRUE(gtk_widget_activate_action(layout->vf->popup, "win.view-file-sort-ascending", nullptr));
			EXPECT_EQ(static_cast<bool>(layout->options.file_view_list_sort.ascending), !files_ascending);
			vf_pop_menu_close(layout->vf);
			}
		}
}

TEST_F(PartialLayoutConfig, RepeatedFileContextMenusPreserveTheirNewTarget)
{
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);
	gdk_pixbuf_fill(pixels, 0x336699ff);
	std::vector<std::string> paths;
	struct Remove { std::vector<std::string> &paths; ~Remove() { for (const auto &path : paths) g_unlink(path.c_str()); } } remove{paths};
	for (const char *name : {"first.png", "second.png"})
		{
		g_autofree gchar *path = g_build_filename(directory, name, nullptr);
		ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
		paths.emplace_back(path);
		}
	auto first = FileData::new_simple(paths[0].c_str());
	auto second = FileData::new_simple(paths[1].c_str());
	layout_set_path(layout, directory);
	gtk_window_present(GTK_WINDOW(layout->window));
	for (auto type : {FILEVIEW_LIST, FILEVIEW_ICON})
		{
		layout->options.file_view_type = type;
		layout_style_set(layout, -1, nullptr);
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->vf->listview); }));
		for (int repeat = 0; repeat < 3; ++repeat)
			{
			layout->vf->click_fd = first;
			g_autoptr(GtkWidget) old = GTK_WIDGET(g_object_ref(vf_pop_menu(layout->vf, layout->vf->listview, 20, 20)));
			ASSERT_EQ(layout->vf->click_fd, static_cast<FileData *>(first));
			layout->vf->click_fd = second;
			auto *current = vf_pop_menu(layout->vf, layout->vf->listview, 30, 30);
			ASSERT_EQ(layout->vf->popup, current);
			EXPECT_EQ(layout->vf->click_fd, static_cast<FileData *>(second));
			EXPECT_TRUE(g_action_group_get_action_enabled(G_ACTION_GROUP(layout->window), "view-file-copy-path"));
			// Destruction of a retained old popup must not clear the current target.
			g_clear_object(&old);
			EXPECT_EQ(layout->vf->popup, current);
			EXPECT_EQ(layout->vf->click_fd, static_cast<FileData *>(second));
			gtk_popover_popdown(GTK_POPOVER(current));
			// Reopen before the old popup's deferred detach has run.
			layout->vf->click_fd = first;
			current = vf_pop_menu(layout->vf, layout->vf->listview, 40, 40);
			EXPECT_EQ(layout->vf->click_fd, static_cast<FileData *>(first));
			EXPECT_TRUE(g_action_group_get_action_enabled(G_ACTION_GROUP(layout->window), "view-file-copy-path"));
			while (g_main_context_iteration(nullptr, FALSE)) {}
			EXPECT_EQ(layout->vf->popup, current);
			EXPECT_EQ(layout->vf->click_fd, static_cast<FileData *>(first));
			vf_pop_menu_close(layout->vf);
			EXPECT_EQ(layout->vf->click_fd, nullptr);
			}
		}
}

TEST_F(PartialLayoutConfig, FileContextMenusFitNearUpperRows)
{
	layout_set_path(layout, directory);
	gtk_window_set_default_size(GTK_WINDOW(layout->window), 1000, 800);
	gtk_window_present(GTK_WINDOW(layout->window));
	for (bool floating : {false, true})
		{
		layout_tools_float_set(layout, floating, FALSE);
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->vf->listview); }));
		auto *window = floating ? layout->tools : layout->window;
		for (double y : {4.0, 24.0, 64.0, 160.0})
			{
			SCOPED_TRACE(y);
			layout->vf->popup = vf_pop_menu(layout->vf, layout->vf->listview, 30, y);
			auto *menu = layout->vf->popup;
			ASSERT_NE(menu, nullptr);
			ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(menu); }));
			graphene_point_t point{30, static_cast<float>(y)};
			graphene_point_t expected{};
			ASSERT_TRUE(gtk_widget_compute_point(layout->vf->listview, window, &point, &expected));
			GdkRectangle anchor{};
			ASSERT_TRUE(gtk_popover_get_pointing_to(GTK_POPOVER(menu), &anchor));
			EXPECT_EQ(anchor.y, static_cast<int>(expected.y));
			auto *surface = gtk_native_get_surface(GTK_NATIVE(menu));
			ASSERT_NE(surface, nullptr);
			ASSERT_TRUE(wait_layout([&]() { return gdk_surface_get_height(surface) > 1; }));
			auto *monitor = gdk_display_get_monitor_at_surface(gtk_widget_get_display(window), surface);
			ASSERT_NE(monitor, nullptr);
			GdkRectangle geometry{};
			gdk_monitor_get_geometry(monitor, &geometry);
			EXPECT_LE(gdk_surface_get_height(surface), geometry.height / 2);
			ASSERT_TRUE(GDK_IS_POPUP(surface));
			const int top = gdk_popup_get_position_y(GDK_POPUP(surface));
			const int bottom = top + gdk_surface_get_height(surface);
			EXPECT_LE(std::min(std::abs(top - anchor.y), std::abs(bottom - anchor.y)), 48);
			vf_pop_menu_close(layout->vf);
			}
		}
}

TEST_F(PartialLayoutConfig, ClosingFloatingToolsReleasesSharedWindowActions)
{
	layout_set_path(layout, directory);
	layout_tools_float_set(layout, TRUE, FALSE);
	ASSERT_NE(layout->tools, nullptr);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->vd->view); }));
	vd_pop_menu(layout->vd, layout->dir_fd, layout->vd->view, 16, 24);
	ASSERT_NE(layout->vd->popup, nullptr);
	GWeakRef tools;
	GWeakRef main;
	g_weak_ref_init(&tools, layout->tools);
	g_weak_ref_init(&main, layout->window);
	layout_free(layout);
	layout = nullptr;
	EXPECT_TRUE(wait_layout([&]()
		{
		g_autoptr(GObject) floating = G_OBJECT(g_weak_ref_get(&tools));
		g_autoptr(GObject) owner = G_OBJECT(g_weak_ref_get(&main));
		return !floating && !owner;
		}));
	g_weak_ref_clear(&tools);
	g_weak_ref_clear(&main);
}

TEST_F(PartialLayoutConfig, ScrollableMenuSurvivesLayoutAndFloatingToolsChanges)
{
	options->hamburger_menu = FALSE;
	for (bool expand : {false, true})
		{
		options->expand_menu_toolbar = expand;
		layout_style_set(layout, -1, nullptr);
		auto *menu = layout->menu_bar;
		auto *wrapper = layout->menu_bar_scrolled;
		ASSERT_NE(wrapper, nullptr);
		for (int repeat = 0; repeat < 3; ++repeat)
			{
			layout_tools_float_set(layout, TRUE, FALSE);
			ASSERT_NE(layout->tools, nullptr);
			EXPECT_EQ(layout->menu_bar, menu);
			EXPECT_EQ(layout->menu_bar_scrolled, wrapper);
			EXPECT_EQ(gtk_widget_get_root(wrapper), GTK_ROOT(layout->tools));
			layout_tools_float_set(layout, FALSE, FALSE);
			EXPECT_EQ(gtk_widget_get_root(wrapper), GTK_ROOT(layout->window));
			EXPECT_TRUE(gtk_widget_is_ancestor(menu, wrapper));
			}
		}
}

TEST_F(PartialLayoutConfig, OuterDividersKeepToolsWithinTheirAllocation)
{
	options->expand_menu_toolbar = FALSE;
	options->hamburger_menu = FALSE;
	gtk_window_set_default_size(GTK_WINDOW(layout->window), 1200, 800);
	gtk_window_present(GTK_WINDOW(layout->window));

	const auto verify = [&](GtkWidget *widget)
		{
		auto *pane = GTK_PANED(widget);
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(widget); }));
		const auto orientation = gtk_orientable_get_orientation(GTK_ORIENTABLE(pane));
		auto *clock = gtk_widget_get_frame_clock(widget);
		ASSERT_NE(clock, nullptr);
		for (int position : {0, 100000})
			{
			const auto frame = gdk_frame_clock_get_frame_counter(clock);
			gtk_paned_set_position(pane, position);
			gtk_widget_queue_allocate(widget);
			ASSERT_TRUE(wait_layout([&]() { return gdk_frame_clock_get_frame_counter(clock) > frame; }));
			for (auto *child : {gtk_paned_get_start_child(pane), gtk_paned_get_end_child(pane)})
				{
				if (!child || (!gtk_widget_is_ancestor(layout->vf->listview, child) &&
				               !gtk_widget_is_ancestor(layout->vd->view, child))) continue;
				gint minimum = 0;
				gtk_widget_measure(child, orientation, -1, &minimum, nullptr, nullptr, nullptr);
				graphene_rect_t bounds{};
				ASSERT_TRUE(gtk_widget_compute_bounds(child, widget, &bounds));
				const bool horizontal = orientation == GTK_ORIENTATION_HORIZONTAL;
				const float origin = horizontal ? bounds.origin.x : bounds.origin.y;
				const float size = horizontal ? bounds.size.width : bounds.size.height;
				const int allocation = horizontal ? gtk_widget_get_width(widget) : gtk_widget_get_height(widget);
				EXPECT_GE(size, minimum);
				EXPECT_GE(origin, -1);
				EXPECT_LE(origin + size, allocation + 1);
				}
			}
		};

	for (const char *order : {"123", "321"})
		for (int style : {0, 1, 2, 3})
			{
			SCOPED_TRACE(testing::Message() << "style=" << style << " order=" << order);
			layout_style_set(layout, style, order);
			ASSERT_NO_FATAL_FAILURE(verify(layout->h_pane));
			ASSERT_NO_FATAL_FAILURE(verify(layout->v_pane));
			}
	layout_tools_float_set(layout, TRUE, FALSE);
	ASSERT_NE(layout->tools_pane, nullptr);
	ASSERT_NO_FATAL_FAILURE(verify(layout->tools_pane));
	layout_tools_float_set(layout, FALSE, FALSE);
}

TEST_F(PartialLayoutConfig, UnavailableLocationHistoryCanBeRemovedAndRechecked)
{
	g_autofree gchar *missing = g_build_filename(directory, "missing", nullptr);
	g_autofree gchar *collection = g_build_filename(directory, "test.gqv", nullptr);
	ASSERT_TRUE(g_file_set_contents(collection, "#Geeqie collection\n", -1, nullptr));
	history_list_free_key("path_list");
	tab_completion_append_to_history(layout->path_entry, directory);
	tab_completion_append_to_history(layout->path_entry, collection);
	tab_completion_append_to_history(layout->path_entry, missing);
	auto *box = gtk_widget_get_parent(layout->path_entry);
	auto button = [&](const char *path) { return find_widget(box, GTK_TYPE_BUTTON, path); };
	ASSERT_TRUE(wait_layout([&]()
		{
		return gtk_widget_get_sensitive(button(collection)) && gtk_widget_get_sensitive(button(directory));
		}));
	auto *missing_button = button(missing);
	ASSERT_NE(missing_button, nullptr);
	EXPECT_FALSE(gtk_widget_get_sensitive(missing_button));
	auto *list = gtk_widget_get_parent(gtk_widget_get_parent(missing_button));
	auto *first_row = gtk_widget_get_first_child(list);
	EXPECT_STREQ(gtk_button_get_label(GTK_BUTTON(gtk_widget_get_first_child(first_row))), collection);
	EXPECT_EQ(gtk_widget_get_last_child(list), gtk_widget_get_parent(missing_button));
	g_autofree gchar *before = g_strdup(gtk_editable_get_text(GTK_EDITABLE(layout->path_entry)));
	// Even a stale enabled row must recheck before replacing the current location.
	ASSERT_EQ(g_mkdir(missing, 0700), 0);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->path_entry); }));
	tab_completion_show_history(layout->path_entry);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_sensitive(button(missing)); }));
	ASSERT_EQ(g_rmdir(missing), 0);
	g_signal_emit_by_name(button(missing), "clicked");
	ASSERT_TRUE(wait_layout([&]() { return !gtk_widget_get_sensitive(button(missing)); }));
	EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(layout->path_entry)), before);
	missing_button = button(missing);
	auto *remove = gtk_widget_get_next_sibling(missing_button);
	ASSERT_TRUE(GTK_IS_BUTTON(remove));
	g_signal_emit_by_name(remove, "clicked");
	EXPECT_TRUE(gtk_widget_get_mapped(list));
	EXPECT_EQ(button(missing), nullptr);
	const auto *history = history_list_find_by_key("path_list");
	ASSERT_NE(history, nullptr);
	EXPECT_EQ(std::find(history->begin(), history->end(), missing), history->end());
	g_unlink(collection);
}

TEST_F(PartialLayoutConfig, HistoryOpensWithDestinationFocusAndActivationNavigates)
{
	history_list_free_key("path_list");
	tab_completion_append_to_history(layout->path_entry, directory);
	auto activations = std::make_shared<int>(0);
	tab_completion_set_history_func(layout->path_entry, [activations](const gchar *) { ++*activations; });
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->path_entry); }));
	auto *destination = find_widget(gtk_widget_get_parent(layout->path_entry), GTK_TYPE_BUTTON, directory);
	ASSERT_NE(destination, nullptr);
	auto *popover = gtk_widget_get_ancestor(destination, GTK_TYPE_POPOVER);
	ASSERT_NE(popover, nullptr);
	for (int i = 0; i < 3; ++i)
		{
		ASSERT_TRUE(gtk_widget_grab_focus(layout->path_entry));
		tab_completion_show_history(layout->path_entry);
		ASSERT_TRUE(wait_layout([&]()
			{
			return gtk_widget_get_mapped(popover) &&
			       gtk_root_get_focus(GTK_ROOT(layout->window)) == destination;
			}));
		ASSERT_TRUE(gtk_widget_activate(destination));
		ASSERT_TRUE(wait_layout([&]() { return *activations == i + 1 && !gtk_widget_get_mapped(popover); }));
		const auto *history = history_list_find_by_key("path_list");
		ASSERT_NE(history, nullptr);
		EXPECT_NE(std::find(history->begin(), history->end(), directory), history->end());
		}
}

TEST_F(PartialLayoutConfig, UnavailableHistoryDoesNotDefaultToRemoval)
{
	g_autofree gchar *missing = g_build_filename(directory, "missing", nullptr);
	history_list_free_key("path_list");
	tab_completion_append_to_history(layout->path_entry, missing);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->path_entry); }));
	tab_completion_show_history(layout->path_entry);
	auto *destination = find_widget(gtk_widget_get_parent(layout->path_entry), GTK_TYPE_BUTTON, missing);
	ASSERT_NE(destination, nullptr);
	auto *list = gtk_widget_get_parent(gtk_widget_get_parent(destination));
	ASSERT_TRUE(wait_layout([&]()
		{
		return gtk_widget_get_mapped(list) &&
		       GPOINTER_TO_INT(g_object_get_data(G_OBJECT(gtk_widget_get_parent(destination)), "history-available")) == 2 &&
		       gtk_root_get_focus(GTK_ROOT(layout->window)) == list;
		}));
	EXPECT_FALSE(gtk_widget_activate(list));
	EXPECT_NE(history_list_find_by_key("path_list"), nullptr);
	// Removal remains reachable through normal keyboard focus navigation.
	EXPECT_TRUE(gtk_widget_child_focus(list, GTK_DIR_TAB_FORWARD));
	EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(layout->window)), gtk_widget_get_next_sibling(destination));
}

TEST_F(PartialLayoutConfig, HistoryRemovalKeepsPopupFocusAndSupportsRemapping)
{
	ShortcutOverride binding("history.remove-entry");
	binding.set("Delete");
	g_autofree gchar *first = g_build_filename(directory, "missing-first", nullptr);
	g_autofree gchar *second = g_build_filename(directory, "missing-second", nullptr);
	history_list_free_key("path_list");
	history_list_add_to_key("path_list", first, 0);
	history_list_add_to_key("path_list", second, 0);
	tab_completion_append_to_history(layout->path_entry, directory);
	auto activations = std::make_shared<int>(0);
	tab_completion_set_history_func(layout->path_entry, [activations](const gchar *) { ++*activations; });
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->path_entry); }));
	tab_completion_show_history(layout->path_entry);
	auto *box = gtk_widget_get_parent(layout->path_entry);
	auto *valid = find_widget(box, GTK_TYPE_BUTTON, directory);
	ASSERT_NE(valid, nullptr);
	auto *list = gtk_widget_get_parent(gtk_widget_get_parent(valid));
	auto *popover = gtk_widget_get_ancestor(list, GTK_TYPE_POPOVER);
	ASSERT_NE(popover, nullptr);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(list) && gtk_widget_is_sensitive(valid); }));
	auto *keys = context_controller(list, "history-shortcuts");
	ASSERT_NE(keys, nullptr);
	const auto press = [&](guint keyval, GdkModifierType mods = GDK_NO_MODIFIER_MASK)
		{
		gboolean handled = FALSE;
		g_signal_emit_by_name(keys, "key-pressed", keyval, 0, mods, &handled);
		return handled;
		};
	ASSERT_TRUE(gtk_widget_grab_focus(valid));
	EXPECT_TRUE(focused_context_shortcut_matches(layout->window, GDK_KEY_Delete, GDK_NO_MODIFIER_MASK));
	// Start a selection and delete its entry before its async check can activate it.
	g_signal_emit_by_name(valid, "clicked");
	EXPECT_TRUE(press(GDK_KEY_Delete));
	EXPECT_EQ(find_widget(box, GTK_TYPE_BUTTON, directory), nullptr);
	EXPECT_TRUE(gtk_widget_get_mapped(popover));
	auto *second_button = find_widget(box, GTK_TYPE_BUTTON, second);
	ASSERT_NE(second_button, nullptr);
	auto *second_remove = gtk_widget_get_next_sibling(second_button);
	EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(layout->window)), second_remove);

	binding.set("<Control>BackSpace");
	EXPECT_FALSE(press(GDK_KEY_Delete));
	EXPECT_NE(find_widget(box, GTK_TYPE_BUTTON, second), nullptr);
	EXPECT_TRUE(press(GDK_KEY_BackSpace, GDK_CONTROL_MASK));
	EXPECT_EQ(find_widget(box, GTK_TYPE_BUTTON, second), nullptr);
	EXPECT_TRUE(gtk_widget_get_mapped(popover));
	auto *first_button = find_widget(box, GTK_TYPE_BUTTON, first);
	ASSERT_NE(first_button, nullptr);
	EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(layout->window)), gtk_widget_get_next_sibling(first_button));
	EXPECT_TRUE(press(GDK_KEY_BackSpace, GDK_CONTROL_MASK));
	ASSERT_TRUE(wait_layout([&]() { return !gtk_widget_get_mapped(popover); }));
	EXPECT_EQ(history_list_find_by_key("path_list"), nullptr);
	auto *focus = gtk_root_get_focus(GTK_ROOT(layout->window));
	EXPECT_TRUE(focus == layout->path_entry || (focus && gtk_widget_is_ancestor(focus, layout->path_entry)));
	EXPECT_FALSE(focused_context_shortcut_matches(layout->window, GDK_KEY_BackSpace, GDK_CONTROL_MASK));
	EXPECT_EQ(*activations, 0);
}

TEST_F(PartialLayoutConfig, HistoryMouseRemovalPreservesScrollAndFocusesPreviousAtEnd)
{
	struct RestoreLimit
	{
		gint value = options->open_recent_list_maxsize;
		~RestoreLimit() { options->open_recent_list_maxsize = value; }
	} restore;
	options->open_recent_list_maxsize = 50;
	history_list_free_key("path_list");
	for (int i = 0; i < 30; ++i)
		{
		g_autofree gchar *path = g_strdup_printf("%s/missing-%02d", directory, i);
		history_list_add_to_key("path_list", path, 0);
		}
	tab_completion_append_to_history(layout->path_entry, directory);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->path_entry); }));
	tab_completion_show_history(layout->path_entry);
	auto *valid = find_widget(gtk_widget_get_parent(layout->path_entry), GTK_TYPE_BUTTON, directory);
	ASSERT_NE(valid, nullptr);
	auto *list = gtk_widget_get_parent(gtk_widget_get_parent(valid));
	auto *popover = gtk_widget_get_ancestor(list, GTK_TYPE_POPOVER);
	auto *scrolled = GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(list, GTK_TYPE_SCROLLED_WINDOW));
	auto *adjustment = gtk_scrolled_window_get_vadjustment(scrolled);
	ASSERT_TRUE(wait_layout([&]()
		{
		return gtk_widget_get_mapped(list) && gtk_adjustment_get_upper(adjustment) > gtk_adjustment_get_page_size(adjustment) + 100;
		}));
	auto *row = gtk_widget_get_first_child(list);
	for (int i = 0; i < 15; ++i) row = gtk_widget_get_next_sibling(row);
	ASSERT_NE(row, nullptr);
	graphene_rect_t bounds{};
	ASSERT_TRUE(gtk_widget_compute_bounds(row, list, &bounds));
	const double position = bounds.origin.y - gtk_adjustment_get_page_size(adjustment) / 2;
	gtk_adjustment_set_value(adjustment, position);
	const int old_height = gtk_widget_get_height(list);
	auto *remove = gtk_widget_get_last_child(row);
	g_signal_emit_by_name(remove, "clicked");
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_height(list) < old_height; }));
	EXPECT_TRUE(gtk_widget_get_mapped(popover));
	EXPECT_NEAR(gtk_adjustment_get_value(adjustment), position, 1.0);

	row = gtk_widget_get_last_child(list);
	auto *previous = gtk_widget_get_prev_sibling(row);
	ASSERT_NE(previous, nullptr);
	auto *previous_remove = gtk_widget_get_last_child(previous);
	g_signal_emit_by_name(gtk_widget_get_last_child(row), "clicked");
	EXPECT_TRUE(gtk_widget_get_mapped(popover));
	EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(layout->window)), previous_remove);
}

TEST_F(PartialLayoutConfig, CollectionNavigationHistory)
{
	g_autofree gchar *parent = g_build_filename(directory, "collections", nullptr);
	g_autofree gchar *path = g_build_filename(parent, "test.gqv", nullptr);
	ASSERT_EQ(g_mkdir(parent, 0700), 0);
	g_autoptr(CollectionData) collection = collection_new(nullptr);
	ASSERT_TRUE(collection_save(collection, path));
	ASSERT_TRUE(layout_set_path(layout, parent));
	ASSERT_TRUE(layout_set_path(layout, directory));
	ASSERT_TRUE(layout_set_path(layout, path));
	ASSERT_NE(layout->vf->collection, nullptr);
	EXPECT_STREQ(history_list_find_last_path_by_key("path_list"), path);
	g_autofree gchar *last_directory = history_list_get_last_directory();
	EXPECT_STREQ(last_directory, parent);

	auto navigate = [this](const char *name)
		{
		auto *action = g_action_map_lookup_action(G_ACTION_MAP(layout->window), name);
		ASSERT_NE(action, nullptr);
		g_action_activate(action, nullptr);
		};
	navigate("main-win-back");
	EXPECT_EQ(layout->vf->collection, nullptr);
	EXPECT_STREQ(layout->dir_fd->path, directory); // No intermediate collection parent.
	navigate("main-win-forward");
	ASSERT_NE(layout->vf->collection, nullptr);
	EXPECT_STREQ(layout->vf->collection->path, path);

	// Canceling the unsaved-changes prompt must leave the history position intact.
	layout->vf->collection->changed = TRUE;
	navigate("main-win-back");
	ASSERT_NE(layout->collection_confirm_data, nullptr);
	auto *windows = gtk_window_get_toplevels();
	for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
		{
		g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
		if (gtk_window_get_transient_for(window) == GTK_WINDOW(layout->window))
			{
			gtk_window_close(window);
			break;
			}
		}
	ASSERT_EQ(layout->collection_confirm_data, nullptr);
	ASSERT_NE(layout->vf->collection, nullptr);
	layout->vf->collection->changed = FALSE;
	navigate("main-win-back");
	EXPECT_EQ(layout->vf->collection, nullptr);
	EXPECT_STREQ(layout->dir_fd->path, directory);
	navigate("main-win-forward");
	ASSERT_NE(layout->vf->collection, nullptr);

	// Select the parent from the actual history dropdown, even though dir_fd already names it.
	auto *parent_button = find_widget(gtk_widget_get_parent(layout->path_entry), GTK_TYPE_BUTTON, parent);
	ASSERT_NE(parent_button, nullptr);
	g_signal_emit_by_name(parent_button, "clicked");
	ASSERT_TRUE(wait_layout([&]() { return layout->vf->collection == nullptr; }));
	EXPECT_EQ(layout->vf->collection, nullptr);
	g_autofree gchar *moved = g_strconcat(path, ".moved", nullptr);
	ASSERT_EQ(g_rename(path, moved), 0);
	navigate("main-win-back");
	EXPECT_EQ(layout->vf->collection, nullptr);
	EXPECT_STREQ(layout->dir_fd->path, parent);
	ASSERT_EQ(g_rename(moved, path), 0);
	navigate("main-win-back");
	ASSERT_NE(layout->vf->collection, nullptr);
	EXPECT_STREQ(layout->vf->collection->path, path);

	// Unnamed collections have no persistent history entry.
	g_autoptr(CollectionData) unnamed = collection_new(nullptr);
	const HistoryList saved_history = *history_list_find_by_key("path_list");
	ASSERT_TRUE(layout_set_collection(layout, unnamed));
	EXPECT_EQ(*history_list_find_by_key("path_list"), saved_history);
	ASSERT_TRUE(layout_set_path(layout, directory));
	g_unlink(path);
	g_rmdir(parent);
}

TEST_F(PartialLayoutConfig, FullscreenInhibitorsFollowPreferencesAndWindowLifetime)
{
	struct Restore
	{
		LayoutWindow *original;
		LayoutWindow *other = nullptr;
		gboolean saver = options->fullscreen.disable_saver;
		~Restore()
			{
			if (other) layout_free(other);
			layout_image_full_screen_stop(original);
			options->fullscreen.disable_saver = saver;
			fullscreen_saver_update();
			}
	} restore{layout};
	options->fullscreen.disable_saver = FALSE;
	layout_image_full_screen_start(layout);
	ASSERT_NE(layout->full_screen, nullptr);
	EXPECT_EQ(layout->full_screen->inhibit_cookie, 0U);
	EXPECT_EQ(layout->full_screen->inhibit_application, nullptr);
	EXPECT_EQ(layout->full_screen->saver_block_id, 0U);

	options->fullscreen.disable_saver = TRUE;
	fullscreen_saver_update();
	const guint first_cookie = layout->full_screen->inhibit_cookie;
	if (first_cookie)
		{
		EXPECT_EQ(layout->full_screen->inhibit_application, app);
		EXPECT_EQ(layout->full_screen->saver_block_id, 0U);
		}
	fullscreen_saver_update();
	EXPECT_EQ(layout->full_screen->inhibit_cookie, first_cookie);

	restore.other = layout_new_from_default();
	ASSERT_NE(restore.other, nullptr);
	layout_image_full_screen_start(restore.other);
	ASSERT_NE(restore.other->full_screen, nullptr);
	const guint second_cookie = restore.other->full_screen->inhibit_cookie;
	if (first_cookie && second_cookie)
		{
		EXPECT_NE(first_cookie, second_cookie);
		}
	layout_image_full_screen_stop(layout);
	EXPECT_EQ(restore.other->full_screen->inhibit_cookie, second_cookie);

	const gchar disabled[] = "<gq><global fullscreen.disable_saver='false'/></gq>";
	ASSERT_TRUE(load_config_from_buf(disabled, sizeof(disabled) - 1, FALSE));
	EXPECT_EQ(restore.other->full_screen->inhibit_cookie, 0U);
	EXPECT_EQ(restore.other->full_screen->inhibit_application, nullptr);
	EXPECT_EQ(restore.other->full_screen->saver_block_id, 0U);
	layout_image_full_screen_start(layout);
	EXPECT_EQ(layout->full_screen->inhibit_cookie, 0U);
	options->fullscreen.disable_saver = TRUE;
	fullscreen_saver_update();
	layout_image_full_screen_stop(restore.other);
	layout_image_full_screen_stop(layout);
	fullscreen_saver_update();
}

TEST_F(PartialLayoutConfig, FocusImagePreservesTheViewAndEnablesKeyboardPanning)
{
	struct Restore
	{
		gboolean progressive = options->progressive_key_scrolling;
		guint step = options->keyboard_scroll_step;
		gboolean saver = options->fullscreen.disable_saver;
		~Restore()
			{
			options->progressive_key_scrolling = progressive;
			options->keyboard_scroll_step = step;
			options->fullscreen.disable_saver = saver;
			}
	} restore;
	options->progressive_key_scrolling = FALSE;
	options->keyboard_scroll_step = 1;
	options->fullscreen.disable_saver = FALSE;
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1600, 1200);
	gdk_pixbuf_fill(pixels, 0x4080c0ff);
	ShortcutOverride binding("win.main-win-focus-image");
	binding.set("<Control><Alt>i");
	for (auto split : {SPLIT_NONE, SPLIT_HOR})
		for (bool floating : {false, true})
			{
			SCOPED_TRACE(split);
			SCOPED_TRACE(floating);
			layout_split_change(layout, split);
			layout_tools_float_set(layout, floating, FALSE);
			if (split == SPLIT_HOR) layout_image_activate(layout, 1, TRUE);
			for (bool fullscreen : {false, true})
				{
				SCOPED_TRACE(fullscreen);
				if (fullscreen) layout_image_full_screen_start(layout);
				auto *image = fullscreen ? layout->full_screen->imd : layout->image;
				image_change_pixbuf(image, pixels, 2.0, FALSE);
				gtk_window_present(GTK_WINDOW(gtk_widget_get_root(image->pr)));
				ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(image->pr); }));
				image_change_pixbuf(image, pixels, 2.0, FALSE);
				auto *pr = PIXBUF_RENDERER(image->pr);
				ASSERT_TRUE(wait_layout([&]() { return pr->width > pr->vis_width && pr->vis_width > 0; }));
				image_scroll(image, G_MININT / 2, G_MININT / 2);
				image_scroll(image, 80, 48);
				auto *source = GTK_WIDGET(gtk_widget_get_root(layout->path_entry));
				gtk_window_present(GTK_WINDOW(source));
				ASSERT_TRUE(gtk_widget_grab_focus(layout->path_entry));
				const auto selected = vf_selection_get_list_by_index(layout->vf);
				auto *displayed = image_get_fd(image);
				const auto zoom = image_zoom_get(image);
				const auto x = pr->x_scroll;
				const auto y = pr->y_scroll;
				const auto active = layout->active_split_image;
				auto *source_keys = context_controller(source, "image-panning-shortcuts");
				ASSERT_NE(source_keys, nullptr);
				gboolean focused = FALSE;
				g_signal_emit_by_name(source_keys, "key-pressed", GDK_KEY_i, 0,
				                      static_cast<GdkModifierType>(GDK_CONTROL_MASK | GDK_ALT_MASK), &focused);
				EXPECT_TRUE(focused);
				ASSERT_TRUE(gtk_widget_activate_action(source, "win.main-win-focus-image", nullptr));
				auto *root = gtk_widget_get_root(image->pr);
				EXPECT_EQ(gtk_root_get_focus(root), image->pr);
				EXPECT_EQ(image_get_fd(image), displayed);
				EXPECT_EQ(pr->pixbuf, pixels);
				EXPECT_EQ(image_zoom_get(image), zoom);
				EXPECT_EQ(pr->x_scroll, x);
				EXPECT_EQ(pr->y_scroll, y);
				EXPECT_EQ(layout->active_split_image, active);
				EXPECT_EQ(vf_selection_get_list_by_index(layout->vf), selected);
				g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
				if (xdotool && g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY") && split == SPLIT_NONE && !floating && !fullscreen)
					{
					ASSERT_TRUE(gtk_widget_grab_focus(layout->path_entry));
					gtk_window_set_title(GTK_WINDOW(source), "Geeqie focus image test"); // NOTRANSLATE: X11 test window identifier.
					gdk_display_flush(gtk_widget_get_display(source));
					const gchar *args[] = {xdotool, "search", "--name", "^Geeqie focus image test$", "windowfocus", "--sync",
					                       "key", "--clearmodifiers", "ctrl+alt+i", nullptr};
					gint status;
					ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
					                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
					ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
					ASSERT_TRUE(wait_layout([&]() { return gtk_root_get_focus(root) == image->pr; }));
					EXPECT_EQ(image_get_fd(image), displayed);
					}
				auto *keys = context_controller(GTK_WIDGET(root), "image-panning-shortcuts");
				ASSERT_NE(keys, nullptr);
				gboolean handled = FALSE;
				g_signal_emit_by_name(keys, "key-pressed", GDK_KEY_Right, 0, GDK_NO_MODIFIER_MASK, &handled);
				EXPECT_TRUE(handled);
				EXPECT_EQ(pr->x_scroll, x + 8);
				if (fullscreen) layout_image_full_screen_stop(layout);
				}
			}
	layout_tools_float_set(layout, FALSE, TRUE);
	ASSERT_TRUE(gtk_widget_activate_action(layout->window, "win.main-win-focus-image", nullptr));
	EXPECT_TRUE(layout->options.tools_hidden);
	layout_tools_float_set(layout, FALSE, FALSE);
	layout_split_change(layout, SPLIT_NONE);
}

TEST_F(PartialLayoutConfig, FullscreenCoversTheMonitorOnlyWhenEnabled)
{
	struct Restore
	{
		gboolean cover = options->fullscreen.cover_monitor;
		gboolean saver = options->fullscreen.disable_saver;
		~Restore()
			{
			options->fullscreen.cover_monitor = cover;
			options->fullscreen.disable_saver = saver;
			}
	} restore;
	options->fullscreen.disable_saver = FALSE;
	for (bool cover : {false, true})
		{
		SCOPED_TRACE(cover);
		options->fullscreen.cover_monitor = cover;
		layout_image_full_screen_start(layout);
		ASSERT_NE(layout->full_screen, nullptr);
		EXPECT_EQ(static_cast<bool>(layout->full_screen->cover), cover && window_fullscreen_cover_supported(layout->window));
		layout_image_full_screen_stop(layout);
		}
}

TEST_F(PartialLayoutConfig, UncoveredWindowCanBecomeFullscreen)
{
	if (!window_fullscreen_cover_supported(layout->window)) GTEST_SKIP() << "Covering a monitor is not supported";

	auto *window = GTK_WINDOW(gtk_window_new());
	gtk_widget_realize(GTK_WIDGET(window));
	window_fullscreen_cover_prepare(window);
	gtk_window_present(window);

	/* As after a failed window_fullscreen_cover() */
	window_fullscreen_uncover(window);

	/* macOS ignores requests while the space animation of an earlier
	 * fullscreen window runs, so repeat them until one is accepted */
	const auto set_fullscreen = [window](bool fullscreen)
		{
		const auto deadline = g_get_monotonic_time() + (10 * G_TIME_SPAN_SECOND);
		auto next_request = g_get_monotonic_time();
		while (g_get_monotonic_time() < deadline)
			{
			if (g_get_monotonic_time() >= next_request)
				{
				if (fullscreen) gtk_window_fullscreen(window);
				else gtk_window_unfullscreen(window);
				next_request = g_get_monotonic_time() + (G_TIME_SPAN_SECOND / 2);
				}
			while (g_main_context_iteration(nullptr, FALSE)) {}
			if (static_cast<bool>(gtk_window_is_fullscreen(window)) == fullscreen) return true;
			g_usleep(1000);
			}
		return false;
		};
	EXPECT_TRUE(set_fullscreen(true));
	EXPECT_TRUE(set_fullscreen(false));
	gtk_window_destroy(window);
}

TEST_F(PartialLayoutConfig, ImageArrowKeysPanOnlyWithImageFocus)
{
	struct Restore
	{
		gboolean progressive = options->progressive_key_scrolling;
		gint step = options->keyboard_scroll_step;
		gboolean saver = options->fullscreen.disable_saver;
		gboolean click_nav = options->image_lm_click_nav;
		~Restore()
			{
			options->progressive_key_scrolling = progressive;
			options->keyboard_scroll_step = step;
			options->fullscreen.disable_saver = saver;
			options->image_lm_click_nav = click_nav;
			}
	} restore;
	options->progressive_key_scrolling = FALSE;
	options->keyboard_scroll_step = 1;
	options->fullscreen.disable_saver = FALSE;
	options->image_lm_click_nav = FALSE;
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 2400, 1800);
	gdk_pixbuf_fill(pixels, 0x4080c0ff);
	image_change_pixbuf(layout->image, pixels, 1.0, FALSE);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([this]() { return gtk_widget_get_mapped(layout->image->pr); }));
	const auto keys_for = [](GtkWidget *window) -> GtkEventControllerKey *
		{
		g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(window);
		for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
			{
			g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
			if (GTK_IS_EVENT_CONTROLLER_KEY(controller) &&
			    g_strcmp0(gtk_event_controller_get_name(GTK_EVENT_CONTROLLER(controller)), "image-panning-shortcuts") == 0)
				return GTK_EVENT_CONTROLLER_KEY(controller);
			}
		return nullptr;
		};
	auto *keys = keys_for(layout->window);
	ASSERT_NE(keys, nullptr);
	const auto key = [&](guint value, GdkModifierType modifiers = GDK_NO_MODIFIER_MASK)
		{
		gboolean handled = FALSE;
		g_signal_emit_by_name(keys, "key-pressed", value, 0, modifiers, &handled);
		return handled;
		};
	for (auto *widget : {layout->path_entry, layout->vf->listview})
		{
		ASSERT_TRUE(gtk_widget_grab_focus(widget));
		auto *pr = PIXBUF_RENDERER(layout->image->pr);
		const int x = pr->x_scroll;
		const int y = pr->y_scroll;
		EXPECT_FALSE(key(GDK_KEY_Down));
		EXPECT_FALSE(key(GDK_KEY_Right, GDK_CONTROL_MASK));
		EXPECT_EQ(pr->x_scroll, x);
		EXPECT_EQ(pr->y_scroll, y);
		}
	// Exercise the renderer's click controller, including focus through GtkStack.
	ASSERT_TRUE(gtk_widget_grab_focus(layout->path_entry));
	guint skip = 0;
	g_autoptr(GObject) click = find_controller(layout->image->pr, GTK_TYPE_GESTURE_CLICK, skip);
	ASSERT_NE(click, nullptr);
	g_signal_emit_by_name(click, "pressed", 1, 20.0, 20.0);
	EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(layout->window)), layout->image->pr);
	ASSERT_TRUE(gtk_widget_grab_focus(layout->vf->listview));
	image_grab_focus(layout->image);
	EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(layout->window)), layout->image->pr);
	for (bool fullscreen : {false, true})
		{
		SCOPED_TRACE(fullscreen);
		if (fullscreen)
			{
			layout_image_full_screen_start(layout);
			ASSERT_NE(layout->full_screen, nullptr);
			keys = keys_for(layout->full_screen->window);
			ASSERT_NE(keys, nullptr);
			}
		auto *image = fullscreen ? layout->full_screen->imd : layout->image;
		if (fullscreen) image_change_pixbuf(image, pixels, 1.0, FALSE);
		auto *pr = PIXBUF_RENDERER(image->pr);
		ASSERT_TRUE(wait_layout([&]() { return pr->vis_width > 0 && pr->width > pr->vis_width && pr->height > pr->vis_height; }));
		image_grab_focus(image);
		image_scroll(image, G_MININT / 2, G_MININT / 2);
		ASSERT_TRUE(key(GDK_KEY_Right));
		EXPECT_EQ(pr->x_scroll, 8);
		ASSERT_TRUE(key(GDK_KEY_Right, GDK_SHIFT_MASK));
		EXPECT_EQ(pr->x_scroll, 32);
		ASSERT_TRUE(key(GDK_KEY_KP_Left));
		EXPECT_EQ(pr->x_scroll, 24);
		ASSERT_TRUE(key(GDK_KEY_Right, GDK_CONTROL_MASK));
		EXPECT_EQ(pr->x_scroll, pr->width - pr->vis_width);
		ASSERT_TRUE(key(GDK_KEY_Left, GDK_CONTROL_MASK));
		EXPECT_EQ(pr->x_scroll, 0);
		ASSERT_TRUE(key(GDK_KEY_Down));
		EXPECT_EQ(pr->y_scroll, 8);
		ASSERT_TRUE(key(GDK_KEY_Down, GDK_SHIFT_MASK));
		EXPECT_EQ(pr->y_scroll, 32);
		ASSERT_TRUE(key(GDK_KEY_KP_Up));
		EXPECT_EQ(pr->y_scroll, 24);
		ASSERT_TRUE(key(GDK_KEY_Down, GDK_CONTROL_MASK));
		EXPECT_EQ(pr->y_scroll, pr->height - pr->vis_height);
		ASSERT_TRUE(key(GDK_KEY_Up, GDK_CONTROL_MASK));
		EXPECT_EQ(pr->y_scroll, 0);
		if (!fullscreen)
			{
			ShortcutOverride binding("win.main-win-pan-right");
			binding.set("F8;z");
			image_scroll(image, G_MININT / 2, G_MININT / 2);
			EXPECT_FALSE(key(GDK_KEY_Right));
			EXPECT_TRUE(key(GDK_KEY_z));
			EXPECT_EQ(pr->x_scroll, 8);
			g_auto(GStrv) global_bindings = gtk_application_get_accels_for_action(app, "win.main-win-pan-right");
			EXPECT_TRUE(!global_bindings || !global_bindings[0]);
			for (auto *widget : {layout->path_entry, layout->vf->listview})
				{
				ASSERT_TRUE(gtk_widget_grab_focus(widget));
				EXPECT_FALSE(key(GDK_KEY_F8));
				EXPECT_EQ(pr->x_scroll, 8);
				}
			image_grab_focus(image);
			int global_activations = 0;
			g_autoptr(GSimpleAction) global = g_simple_action_new("pan-test-global", nullptr);
			g_signal_connect(global, "activate", G_CALLBACK(+[](GSimpleAction *, GVariant *, gpointer data)
				{
				++*static_cast<int *>(data);
				}), &global_activations);
			g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(global));
			g_auto(GStrv) accels = g_strsplit("z", ";", -1);
			register_accels_for_action(app, "app.pan-test-global", accels);
			struct RemoveGlobal
			{
				GtkApplication *app;
				~RemoveGlobal()
					{
					gchar *empty[] = {nullptr};
					register_accels_for_action(app, "app.pan-test-global", empty);
					g_action_map_remove_action(G_ACTION_MAP(app), "pan-test-global");
					}
			} remove_global{app};
			g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
			if (xdotool && g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY"))
				{
				image_scroll(image, G_MININT / 2, G_MININT / 2);
				ASSERT_TRUE(gtk_widget_grab_focus(layout->path_entry));
				gtk_window_set_title(GTK_WINDOW(layout->window), "Geeqie image panning test");
				gdk_display_flush(gtk_widget_get_display(layout->window));
				graphene_rect_t bounds;
				ASSERT_TRUE(gtk_widget_compute_bounds(image->pr, layout->window, &bounds));
				g_autofree gchar *x = g_strdup_printf("%d", static_cast<int>(bounds.origin.x + (bounds.size.width / 2)));
				g_autofree gchar *y = g_strdup_printf("%d", static_cast<int>(bounds.origin.y + (bounds.size.height / 2)));
				const gchar *args[] = {xdotool, "search", "--name", "^Geeqie image panning test$", "windowfocus", "--sync",
				                       "mousemove", "--window", "%1", x, y, "click", "1", "key", "--clearmodifiers", "z", nullptr};
				gint status = 0;
				ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
				                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
				ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
				ASSERT_TRUE(wait_layout([&]() { return pr->x_scroll == 8; })) << "scroll=" << pr->x_scroll << " global=" << global_activations;
				EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(layout->window)), image->pr);
				ASSERT_TRUE(gtk_widget_grab_focus(layout->vf->listview));
				g_auto(GStrv) restored = gtk_application_get_accels_for_action(app, "app.pan-test-global");
				ASSERT_NE(restored[0], nullptr);
				EXPECT_STREQ(restored[0], "z");
				}
			EXPECT_EQ(global_activations, 0);
			binding.set("");
			image_grab_focus(image);
			EXPECT_FALSE(key(GDK_KEY_F8));
			EXPECT_FALSE(key(GDK_KEY_Right));
			}

		}
	layout_image_full_screen_stop(layout);
}

GtkWindow *window_with_action(const char *name)
{
	auto *windows = gtk_window_get_toplevels();
	for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
		{
		g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
		if (G_IS_ACTION_MAP(window) && g_action_map_lookup_action(G_ACTION_MAP(window), name)) return window;
		}
	return nullptr;
}

TEST_F(PartialLayoutConfig, LoupeActionWorksInMainAndImageFullscreenWindows)
{
	ASSERT_TRUE(gtk_widget_activate_action(layout->window, "win.main-win-loupe", nullptr));
	EXPECT_TRUE(PIXBUF_RENDERER(layout->image->pr)->loupe_enabled);
	layout_image_full_screen_start(layout);
	ASSERT_NE(layout->full_screen, nullptr);
	EXPECT_TRUE(PIXBUF_RENDERER(layout->image->pr)->loupe_enabled);
	ASSERT_TRUE(gtk_widget_activate_action(layout->full_screen->window, "win.main-win-loupe", nullptr));
	layout_image_full_screen_stop(layout);
	EXPECT_FALSE(PIXBUF_RENDERER(layout->image->pr)->loupe_enabled);

	const std::string path = std::string(directory) + "/loupe.png";
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 32, 32);
	gdk_pixbuf_fill(pixels, 0x336699ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, path.c_str(), "png", nullptr, nullptr));
	auto fd = FileData::new_simple(path.c_str());
	view_window_new(fd);
	auto *view = window_with_action("image-win-loupe");
	ASSERT_NE(view, nullptr);
	ASSERT_TRUE(gtk_widget_activate_action(GTK_WIDGET(view), "win.image-win-loupe", nullptr));
	// The standalone action must not change the main window's image.
	EXPECT_FALSE(PIXBUF_RENDERER(layout->image->pr)->loupe_enabled);
	ASSERT_TRUE(gtk_widget_activate_action(GTK_WIDGET(view), "win.image-win-fullscreen", nullptr));
	ASSERT_TRUE(gtk_widget_activate_action(GTK_WIDGET(view), "win.image-win-loupe", nullptr));
	ASSERT_TRUE(gtk_widget_activate_action(GTK_WIDGET(view), "win.image-win-escape", nullptr));
	gtk_window_close(view);
	g_unlink(path.c_str());
}

TEST_F(PartialLayoutConfig, EscapeLeavesFullscreenAfterGoingToDirectoryFromImageWindow)
{
	const std::string path = std::string(directory) + "/exported.jpg";
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 32, 32);
	gdk_pixbuf_fill(pixels, 0x336699ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, path.c_str(), "jpeg", nullptr, nullptr));
	auto fd = FileData::new_simple(path.c_str());
	view_window_new(fd);
	auto *view = window_with_action("image-win-go-to-directory-view");
	ASSERT_NE(view, nullptr);
	ASSERT_TRUE(gtk_widget_activate_action(GTK_WIDGET(view), "win.image-win-go-to-directory-view", nullptr));
	LayoutWindow *target = nullptr;
	layout_window_foreach([&](LayoutWindow *candidate)
		{
		if (candidate != layout && layout_image_get_fd(candidate) == fd) target = candidate;
		});
	ASSERT_NE(target, nullptr);
	std::unique_ptr<LayoutWindow, decltype(&layout_free)> cleanup(target, layout_free);
	const auto focus_original = [&]()
		{
		// Fullscreen windows must not depend on the last main-window focus event.
		g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(layout->window);
		for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
			{
			g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
			if (GTK_IS_EVENT_CONTROLLER_FOCUS(controller)) g_signal_emit_by_name(controller, "enter");
			}
		};
	layout_image_full_screen_start(target); // Same entry path as image double-click.
	ASSERT_NE(target->full_screen, nullptr);
	focus_original();
	ASSERT_EQ(get_current_layout(), layout);
	ASSERT_TRUE(gtk_widget_activate_action(target->full_screen->window, "win.main-win-leave-fullscreen", nullptr));
	EXPECT_EQ(target->full_screen, nullptr);
	EXPECT_EQ(layout->full_screen, nullptr);
	if (target->full_screen) layout_image_full_screen_stop(target);
	focus_original();
	ASSERT_TRUE(gtk_widget_activate_action(target->window, "win.main-win-fullscreen", nullptr));
	EXPECT_NE(target->full_screen, nullptr);
	EXPECT_EQ(layout->full_screen, nullptr);
	if (target->full_screen) layout_image_full_screen_stop(target);
	if (layout->full_screen) layout_image_full_screen_stop(layout);
	g_unlink(path.c_str());
}

TEST_F(PartialLayoutConfig, PanCloseShortcutWorksFromTextFields)
{
	ShortcutOverride binding("win.pan-win-close-window");
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	for (bool search : {false, true})
		for (bool remapped : {false, true})
			{
			SCOPED_TRACE(search);
			SCOPED_TRACE(remapped);
			auto dir = FileData::new_dir(directory);
			pan_window_new(dir);
			const auto close = [](GtkWindow *window)
				{
				if (g_object_get_data(G_OBJECT(window), "pan-window")) gtk_window_close(window);
				g_object_unref(window);
				};
			std::unique_ptr<GtkWindow, decltype(close)> window(window_with_action("pan-win-close-window"), close);
			ASSERT_NE(window, nullptr);
			g_object_ref(window.get());
			auto *pw = static_cast<PanWindow *>(g_object_get_data(G_OBJECT(window.get()), "pan-window"));
			ASSERT_NE(pw, nullptr);
			if (search) pan_search_toggle_visible(pw, TRUE);
			auto *entry = search ? pw->search_ui->search_entry : pw->path_entry;
			ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(entry); }));
			ASSERT_TRUE(gtk_widget_grab_focus(entry));
			auto *controller = context_controller(GTK_WIDGET(window.get()), "pan-panning-shortcuts");
			ASSERT_NE(controller, nullptr);
			ASSERT_EQ(gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(controller)), GTK_PHASE_CAPTURE);
			const auto key = [&](guint value, GdkModifierType modifiers)
				{
				gboolean handled = FALSE;
				g_signal_emit_by_name(controller, "key-pressed", value, 0, modifiers, &handled);
				return handled;
				};
			binding.set("");
			EXPECT_FALSE(key(GDK_KEY_w, GDK_CONTROL_MASK));
			binding.set(remapped ? "<Control><Alt>w" : "<Control>w");
			EXPECT_FALSE(key(GDK_KEY_w, GDK_NO_MODIFIER_MASK));
			EXPECT_FALSE(key(GDK_KEY_a, GDK_CONTROL_MASK));
			if (remapped)
				{
				EXPECT_FALSE(key(GDK_KEY_w, GDK_CONTROL_MASK));
				}
			g_autoptr(GtkWindow) closed = GTK_WINDOW(g_object_ref(window.get()));
			if (xdotool && g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY"))
				{
				gtk_window_set_title(window.get(), "Geeqie Pan close test"); // NOTRANSLATE: X11 test window identifier.
				gdk_display_flush(gtk_widget_get_display(GTK_WIDGET(window.get())));
				const gchar *args[] = {xdotool, "search", "--name", "^Geeqie Pan close test$", "windowfocus", "--sync",
				                       "key", "--clearmodifiers", remapped ? "ctrl+alt+w" : "ctrl+w", nullptr};
				gint status;
				ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
				                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
				ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
				EXPECT_TRUE(wait_layout([&]() { return !g_object_get_data(G_OBJECT(closed), "pan-window"); }));
				}
			else
				{
				EXPECT_TRUE(key(GDK_KEY_w, remapped ? static_cast<GdkModifierType>(GDK_CONTROL_MASK | GDK_ALT_MASK) : GDK_CONTROL_MASK));
				}
			}
}

TEST_F(PartialLayoutConfig, StandaloneAndPanViewUseConfiguredPanningBindings)
{
	const auto progressive = options->progressive_key_scrolling;
	options->progressive_key_scrolling = FALSE;
	struct Restore
	{
		gboolean progressive;
		gint step = options->keyboard_scroll_step;
		~Restore() { options->progressive_key_scrolling = progressive; options->keyboard_scroll_step = step; }
	} restore{progressive};
	options->keyboard_scroll_step = 1;
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1600, 1200);
	gdk_pixbuf_fill(pixels, 0x4080c0ff);
	struct ImageFile
	{
		gchar *path;
		~ImageFile() { g_unlink(path); g_free(path); }
	} image_file{g_build_filename(directory, "panning.png", nullptr)};
	ASSERT_TRUE(gdk_pixbuf_save(pixels, image_file.path, "png", nullptr, nullptr));
	for (bool pan : {false, true})
		{
		SCOPED_TRACE(pan);
		if (pan)
			{
			auto dir = FileData::new_dir(directory);
			pan_window_new(dir);
			}
		else
			{
			auto file = FileData::new_simple(image_file.path);
			view_window_new(file);
			}
		const char *action = pan ? "win.pan-win-pan-right" : "win.image-win-pan-right";
		std::unique_ptr<GtkWindow, decltype(&gtk_window_close)> window(window_with_action(action + 4), gtk_window_close);
		ASSERT_NE(window, nullptr);
		auto *pr = PIXBUF_RENDERER(find_widget(GTK_WIDGET(window.get()), TYPE_PIXBUF_RENDERER));
		ASSERT_NE(pr, nullptr);
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(GTK_WIDGET(pr)) && pr->viewport_width > 0; }));
		pixbuf_renderer_set_pixbuf(pr, pixels, 2.0);
		pixbuf_renderer_scroll(pr, G_MININT / 2, G_MININT / 2);
		ASSERT_GT(pr->width, pr->vis_width);
		ASSERT_TRUE(gtk_widget_grab_focus(GTK_WIDGET(pr)));
		auto *controller = context_controller(GTK_WIDGET(window.get()), pan ? "pan-panning-shortcuts" : "image-panning-shortcuts");
		ASSERT_NE(controller, nullptr);
		const auto key = [&](guint value)
			{
			gboolean handled = FALSE;
			g_signal_emit_by_name(controller, "key-pressed", value, 0, GDK_NO_MODIFIER_MASK, &handled);
			return handled;
			};
		ShortcutOverride binding(action);
		binding.set("F8");
		EXPECT_FALSE(key(GDK_KEY_Right));
		EXPECT_TRUE(key(GDK_KEY_F8));
		EXPECT_EQ(pr->x_scroll, 8);
		auto *entry = gtk_entry_new();
		// Include a text field inside the image's widget subtree, like an overlay control.
		auto *image_box = gtk_widget_get_parent(gtk_widget_get_parent(GTK_WIDGET(pr)));
		while (image_box && !GTK_IS_BOX(image_box)) image_box = gtk_widget_get_parent(image_box);
		ASSERT_NE(image_box, nullptr);
		gtk_box_append(GTK_BOX(image_box), entry);
		ASSERT_TRUE(gtk_widget_grab_focus(entry));
		EXPECT_FALSE(key(GDK_KEY_F8));
		EXPECT_EQ(pr->x_scroll, 8);
		gtk_box_remove(GTK_BOX(image_box), entry);
		ASSERT_TRUE(gtk_widget_grab_focus(GTK_WIDGET(pr)));
		binding.set("");
		EXPECT_FALSE(key(GDK_KEY_F8));
		EXPECT_FALSE(key(GDK_KEY_Right));
		if (pan)
			{
			EXPECT_TRUE(key(GDK_KEY_Page_Down));
			EXPECT_EQ(pr->y_scroll, pr->vis_height / 2);
			EXPECT_TRUE(key(GDK_KEY_End));
			EXPECT_EQ(pr->x_scroll, 8 + (pr->vis_width / 2));
			}
		}
}

TEST_F(PartialLayoutConfig, ConfiguredPanningKeepsSplitPaneSynchronization)
{
	layout_split_change(layout, SPLIT_HOR);
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1600, 1200);
	gdk_pixbuf_fill(pixels, 0x4080c0ff);
	for (int i = 0; i < 2; ++i) image_change_pixbuf(layout->split_images[i], pixels, 2.0, FALSE);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return PIXBUF_RENDERER(layout->split_images[1]->pr)->vis_width > 0; }));
	for (int i = 0; i < 2; ++i) image_scroll(layout->split_images[i], G_MININT / 2, G_MININT / 2);
	ASSERT_TRUE(gtk_widget_activate_action(layout->window, "win.main-win-pan-right", nullptr));
	EXPECT_EQ(PIXBUF_RENDERER(layout->split_images[1]->pr)->x_scroll, 0);
	ASSERT_TRUE(gtk_widget_activate_action(layout->window, "win.main-win-pan-right-edge-all", nullptr));
	for (int i = 0; i < 2; ++i)
		{
		auto *pr = PIXBUF_RENDERER(layout->split_images[i]->pr);
		EXPECT_EQ(pr->x_scroll, pr->width - pr->vis_width);
		}
}

TEST_F(PartialLayoutConfig, LogCommandBindingUsesSelectionOrCurrentLine)
{
	log_window_new(layout);
	auto *window = window_with_action("log-win-run-command");
	ASSERT_NE(window, nullptr);
	struct Hide { GtkWindow *window; ~Hide() { gtk_widget_set_visible(GTK_WIDGET(window), FALSE); } } hide{window};
	auto *text = find_widget(GTK_WIDGET(window), GTK_TYPE_TEXT_VIEW);
	ASSERT_NE(text, nullptr);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(text); }));
	g_autofree gchar *command = g_find_program_in_path("true");
	ASSERT_NE(command, nullptr);
	struct RestoreCommand
	{
		gchar *command = options->log_window.action;
		~RestoreCommand() { g_free(options->log_window.action); options->log_window.action = command; }
	} restore;
	options->log_window.action = g_shell_quote(command);
	auto *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text));
	gtk_text_buffer_set_text(buffer, "first line\nsecond 'quoted' line\n", -1);
	GtkTextIter cursor;
	gtk_text_buffer_get_iter_at_line(buffer, &cursor, 1);
	gtk_text_buffer_place_cursor(buffer, &cursor);
	ASSERT_TRUE(gtk_widget_grab_focus(text));
	auto *controller = context_controller(GTK_WIDGET(window), "log-command-shortcut");
	ASSERT_NE(controller, nullptr);
	const auto key = [&](guint value, GdkModifierType state = GDK_NO_MODIFIER_MASK)
		{
		gboolean handled = FALSE;
		g_signal_emit_by_name(controller, "key-pressed", value, 0, state, &handled);
		return handled;
		};
	EXPECT_FALSE(key(GDK_KEY_F1));
	EXPECT_TRUE(key(GDK_KEY_Return, GDK_CONTROL_MASK));
	GtkTextIter start;
	GtkTextIter end;
	ASSERT_TRUE(gtk_text_buffer_get_selection_bounds(buffer, &start, &end));
	g_autofree gchar *line = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
	EXPECT_STREQ(line, "second 'quoted' line");
	gtk_text_buffer_get_iter_at_offset(buffer, &start, 0);
	gtk_text_buffer_get_iter_at_offset(buffer, &end, 5);
	gtk_text_buffer_select_range(buffer, &start, &end);
	ShortcutOverride binding("win.log-win-run-command");
	binding.set("F8");
	EXPECT_FALSE(key(GDK_KEY_F1));
	EXPECT_TRUE(key(GDK_KEY_F8));
	ASSERT_TRUE(gtk_text_buffer_get_selection_bounds(buffer, &start, &end));
	g_autofree gchar *selected = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
	EXPECT_STREQ(selected, "first");
	binding.set("");
	EXPECT_FALSE(key(GDK_KEY_F8));
}

class DuplicateAddCommands : public PartialLayoutConfig
{
protected:
	void SetUp() override
	{
		PartialLayoutConfig::SetUp();
		if (!layout) return;
		if (const auto *items = history_list_find_by_key("dupe_add_folder")) saved_folder_history = *items;
		history_list_add_to_key("dupe_add_folder", directory, 0);
		options->duplicates_match = DUPE_MATCH_NAME;
		options->duplicates_thumbnails = FALSE;
		g_autofree gchar *nested = g_build_filename(directory, "nested", nullptr);
		ASSERT_EQ(g_mkdir(nested, 0700), 0);
		for (const char *name : {"top.png", "nested/child.png"})
			{
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);
			gdk_pixbuf_fill(pixels, 0x4080c0ff);
			ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
			}
		ASSERT_TRUE(layout_set_path(layout, directory));
		ASSERT_TRUE(vf_refresh(layout->vf));
	}

	void TearDown() override
	{
		if (dw) dupe_window_close(dw);
		if (layout && layout->vf->collection) layout->vf->collection->changed = FALSE;
		if (directory)
			{
			for (const char *name : {"top.png", "nested/child.png", "nested"})
				{
				g_autofree gchar *path = g_build_filename(directory, name, nullptr);
				g_remove(path);
				}
			}
		const bool restore_history = layout != nullptr;
		PartialLayoutConfig::TearDown();
		if (restore_history)
			{
			history_list_free_key("dupe_add_folder");
			for (auto item = saved_folder_history.crbegin(); item != saved_folder_history.crend(); ++item) history_list_add_to_key("dupe_add_folder", item->c_str(), 0);
			}
	}

	void open()
	{
		dw = dupe_window_new();
		ASSERT_NE(dw, nullptr);
		dw->second_set = TRUE;
	}

	GAction *action(bool second, const char *suffix)
	{
		g_autofree gchar *name = g_strdup_printf("dupe-win-%s%s", second ? "second-" : "", suffix);
		return g_action_map_lookup_action(G_ACTION_MAP(dw->window), name);
	}

	GtkWidget *dialog()
	{
		auto *windows = gtk_window_get_toplevels();
		for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
			{
			g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
			if (GTK_IS_DIALOG(window) && gtk_window_get_transient_for(window) == GTK_WINDOW(dw->window)) return GTK_WIDGET(window);
			}
		return nullptr;
	}

	void wait_for_folder_dialog()
	{
		// Finish asynchronous folder loading before closing the chooser and removing its directory.
		// Otherwise GTK can open a late error dialog that blocks input in subsequent tests.
		ASSERT_NE(dialog(), nullptr);
		auto *chooser = GTK_FILE_CHOOSER(find_widget(dialog(), GTK_TYPE_FILE_CHOOSER_WIDGET));
		ASSERT_NE(chooser, nullptr);
		g_autoptr(GFile) folder = g_file_new_for_path(directory);
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
		ASSERT_TRUE(wait_layout([&]()
			{
			// Inspect the intentionally retained embedded file chooser.
			g_autoptr(GFile) current = gtk_file_chooser_get_current_folder(chooser);
			return gtk_widget_get_mapped(GTK_WIDGET(chooser)) && current && g_file_equal(current, folder);
			}));
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif
	}

	DupeWindow *dw = nullptr;
	HistoryList saved_folder_history;
};

TEST_F(DuplicateAddCommands, CommandLineCollectionOnlyPromptsAfterEditing)
{
	g_autofree gchar *top = g_build_filename(directory, "top.png", nullptr);
	g_autofree gchar *child = g_build_filename(directory, "nested", "child.png", nullptr);
	GList second{child, nullptr, nullptr};
	GList first{top, &second, nullptr};
	second.prev = &first;
	process_files(layout, &first);
	auto *collection = layout->vf->collection;
	ASSERT_NE(collection, nullptr);
	EXPECT_EQ(collection_list_size(collection), 2U);
	EXPECT_FALSE(collection->changed);
	EXPECT_TRUE(layout_confirm_collection_leave(layout, []() {}, FALSE));
	EXPECT_EQ(layout->collection_confirm_data, nullptr);
	// Viewing has not changed the initial membership, so navigation needs no prompt.
	ASSERT_TRUE(layout_set_path(layout, directory));
	EXPECT_EQ(layout->vf->collection, nullptr);
	process_files(layout, &first);
	collection = layout->vf->collection;
	ASSERT_NE(collection, nullptr);
	CollectInfo *member = collection_get_first(collection);
	ASSERT_TRUE(collection_remove(collection, member->fd));
	EXPECT_TRUE(collection->changed);
	EXPECT_FALSE(layout_confirm_collection_leave(layout, []() {}, FALSE));
	EXPECT_NE(layout->collection_confirm_data, nullptr);
	// Close the pending confirmation without discarding its modifications.
	auto *windows = gtk_window_get_toplevels();
	for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
		{
		g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
		if (gtk_window_get_transient_for(window) == GTK_WINDOW(layout->window))
			{
			gtk_window_close(window);
			break;
			}
		}
	EXPECT_EQ(layout->collection_confirm_data, nullptr);
}

TEST_F(DuplicateAddCommands, SimilarityControlsFollowComparisonMode)
{
	open();
	EXPECT_FALSE(gtk_widget_get_sensitive(dw->algorithm_drop_down));
	EXPECT_FALSE(gtk_widget_get_sensitive(dw->custom_threshold));
	auto *modes = gtk_drop_down_get_model(GTK_DROP_DOWN(dw->drop_down));
	// Check both directions, including leaving Custom similarity for a preset.
	const guint count = g_list_model_get_n_items(modes);
	for (guint step = 0; step < count * 2; ++step)
		{
		const guint index = step < count ? step : count * 2 - step - 1;
		gtk_drop_down_set_selected(GTK_DROP_DOWN(dw->drop_down), index);
		EXPECT_EQ(gtk_widget_get_sensitive(dw->algorithm_drop_down), (dw->match_mask & DUPE_MATCH_SIM) != 0);
		EXPECT_EQ(gtk_widget_get_sensitive(dw->custom_threshold), dw->match_mask == DUPE_MATCH_SIM_CUSTOM);
		}
}

TEST_F(DuplicateAddCommands, AlgorithmActionUpdatesDefaultsAndAllWindows)
{
	const gboolean saved_algorithm = options->alternate_similarity_algorithm.enabled;
	auto *select = g_action_map_lookup_action(G_ACTION_MAP(layout->window), "main-win-similarity-algorithm");
	ASSERT_NE(select, nullptr);
	g_action_activate(select, g_variant_new_string("phash"));
	EXPECT_TRUE(options->alternate_similarity_algorithm.enabled);
	open();
	EXPECT_EQ(gtk_drop_down_get_selected(GTK_DROP_DOWN(dw->algorithm_drop_down)), 1U);
	auto *other = dupe_window_new();
	g_action_activate(select, g_variant_new_string("standard"));
	EXPECT_FALSE(options->alternate_similarity_algorithm.enabled);
	EXPECT_EQ(gtk_drop_down_get_selected(GTK_DROP_DOWN(dw->algorithm_drop_down)), 0U);
	EXPECT_EQ(gtk_drop_down_get_selected(GTK_DROP_DOWN(other->algorithm_drop_down)), 0U);
	g_action_activate(select, g_variant_new_string("phash"));
	EXPECT_EQ(gtk_drop_down_get_selected(GTK_DROP_DOWN(dw->algorithm_drop_down)), 1U);
	EXPECT_EQ(gtk_drop_down_get_selected(GTK_DROP_DOWN(other->algorithm_drop_down)), 1U);
	// The dropdown continues to use the same global setting as the action.
	gtk_drop_down_set_selected(GTK_DROP_DOWN(other->algorithm_drop_down), 0);
	EXPECT_FALSE(options->alternate_similarity_algorithm.enabled);
	EXPECT_EQ(gtk_drop_down_get_selected(GTK_DROP_DOWN(dw->algorithm_drop_down)), 0U);
	g_action_activate(select, g_variant_new_string("invalid"));
	EXPECT_FALSE(options->alternate_similarity_algorithm.enabled);
	dupe_window_close(other);
	dupe_set_similarity_algorithm(saved_algorithm);
}

TEST_F(DuplicateAddCommands, FolderChooserTargetsBothSetsAndSupportsRecursion)
{
	for (const bool second : {false, true})
		for (const bool recursive : {false, true})
			{
			SCOPED_TRACE(testing::Message() << "second=" << second << " recursive=" << recursive);
			open();
			auto *add = action(second, "add-folder");
			ASSERT_NE(add, nullptr);
			g_action_activate(add, nullptr);
			GtkWidget *chooser_dialog = dialog();
			ASSERT_NE(chooser_dialog, nullptr);
			auto *recursive_label = find_widget(chooser_dialog, GTK_TYPE_LABEL, _("Include subfolders"));
			auto *recursive_button = recursive_label ? gtk_widget_get_ancestor(recursive_label, GTK_TYPE_CHECK_BUTTON) : nullptr;
			ASSERT_NE(recursive_button, nullptr);
			gtk_check_button_set_active(GTK_CHECK_BUTTON(recursive_button), recursive);
			ASSERT_NO_FATAL_FAILURE(wait_for_folder_dialog());
			g_signal_emit_by_name(chooser_dialog, "response", GTK_RESPONSE_ACCEPT);
			EXPECT_FALSE(g_action_get_enabled(add));
			ASSERT_TRUE(wait_layout([this]() { return dupe_export_ready(dw); }));
			EXPECT_TRUE(g_action_get_enabled(add));
			EXPECT_EQ(g_list_length(second ? dw->second_list : dw->list), recursive ? 2U : 1U);
			EXPECT_EQ(g_list_length(second ? dw->list : dw->second_list), 0U);
			dupe_window_close(dw);
			dw = nullptr;
			}
}

TEST_F(DuplicateAddCommands, AppendUsesMainWindowFolderOrCollection)
{
	for (const bool second : {false, true})
		{
		open();
		auto *append = action(second, "append-file-list");
		ASSERT_NE(append, nullptr);
		g_action_activate(append, nullptr);
		ASSERT_TRUE(wait_layout([this]() { return dupe_export_ready(dw); }));
		ASSERT_EQ(g_list_length(second ? dw->second_list : dw->list), 1U);
		auto *item = static_cast<DupeItem *>((second ? dw->second_list : dw->list)->data);
		EXPECT_STREQ(item->fd->name, "top.png");
		EXPECT_EQ(g_list_length(second ? dw->list : dw->second_list), 0U);
		dupe_window_close(dw);
		dw = nullptr;
		}
	g_autofree gchar *child = g_build_filename(directory, "nested", "child.png", nullptr);
	auto file = FileData::new_group(child);
	g_autoptr(CollectionData) cd = collection_new(nullptr);
	ASSERT_TRUE(collection_add(cd, file, FALSE));
	ASSERT_TRUE(layout_set_collection(layout, cd));
	open();
	g_action_activate(action(false, "append-file-list"), nullptr);
	ASSERT_TRUE(wait_layout([this]() { return dupe_export_ready(dw); }));
	ASSERT_EQ(g_list_length(dw->list), 1U);
	EXPECT_STREQ(static_cast<DupeItem *>(dw->list->data)->fd->path, child);
}

TEST_F(DuplicateAddCommands, CancelAndCloseDoNotAddFiles)
{
	open();
	g_action_activate(action(false, "add-folder"), nullptr);
	ASSERT_NO_FATAL_FAILURE(wait_for_folder_dialog());
	g_signal_emit_by_name(dialog(), "response", GTK_RESPONSE_CANCEL);
	EXPECT_EQ(dw->list, nullptr);
	EXPECT_EQ(dw->second_list, nullptr);
	g_action_activate(action(true, "add-folder"), nullptr);
	ASSERT_NO_FATAL_FAILURE(wait_for_folder_dialog());
	GtkWidget *chooser_dialog = dialog();
	ASSERT_NE(chooser_dialog, nullptr);
	g_object_ref(chooser_dialog);
	dupe_window_close(dw);
	dw = nullptr;
	gtk_window_destroy(GTK_WINDOW(chooser_dialog));
	g_object_unref(chooser_dialog);
}

class SortCollectionHistory : public PartialLayoutConfig
{
protected:
	void SetUp() override
	{
		PartialLayoutConfig::SetUp();
		if (!layout) return;
		for (const char *key : {"collection_history", "sort_manager_external_collections", "sort_manager_collections", "sort_manager_selected_collection"})
			{
			if (const auto *items = history_list_find_by_key(key)) saved_history[key] = *items;
			else saved_history[key] = {};
			history_list_free_key(key);
			}
		for (const char *name : {"a", "b"})
			{
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			ASSERT_EQ(g_mkdir(path, 0700), 0);
			}
		layout->bar_sort_enabled = TRUE;
		layout->options.bar_sort.mode = BarSort::MODE_COLLECTION;
		layout_bar_sort_set(layout, bar_sort_new_default(layout));
		ASSERT_NE(layout->bar_sort, nullptr);
		// The dropdown also contains an internal scroller; use the pane's direct child.
		for (auto *child = gtk_widget_get_first_child(layout->bar_sort); child; child = gtk_widget_get_next_sibling(child))
			if (GTK_IS_SCROLLED_WINDOW(child)) bookmarks = child;
		ASSERT_NE(bookmarks, nullptr);
	}

	void TearDown() override
	{
		if (layout) collect_manager_flush();
		for (const auto &path : paths)
			{
			g_chmod(path.c_str(), 0600);
			g_unlink(path.c_str());
			}
		if (directory)
			for (const char *name : {"a", "b"})
				{
				g_autofree gchar *path = g_build_filename(directory, name, nullptr);
				g_rmdir(path);
				}
		PartialLayoutConfig::TearDown();
		for (const auto &[key, items] : saved_history)
			{
			history_list_free_key(key.c_str());
			for (auto item = items.crbegin(); item != items.crend(); ++item) history_list_add_to_key(key.c_str(), item->c_str(), 0);
			}
	}

	std::string save(const char *name)
	{
		std::string path = std::string(directory) + "/" + name;
		paths.push_back(path);
		g_autoptr(CollectionData) cd = collection_new(nullptr);
		EXPECT_TRUE(collection_save(cd, path.c_str()));
		return path;
	}

	unsigned int occurrences(const char *path)
	{
		unsigned int count = 0;
		for (unsigned int i = 0; const char *destination = bookmark_list_get_path_at_index(bookmarks, i); ++i)
			if (g_strcmp0(destination, path) == 0) ++count;
		return count;
	}

	GtkWidget *bookmarks = nullptr;
	std::vector<std::string> paths;
	std::map<std::string, HistoryList> saved_history;
};

TEST_F(SortCollectionHistory, OpenAndSaveRefreshDestinationsAndPreserveSelection)
{
	const auto first = save("a/same.gqv");
	EXPECT_EQ(occurrences(first.c_str()), 1U);
	bookmark_list_set_selected_path(bookmarks, first.c_str());
	const auto second = save("b/same.gqv");
	EXPECT_EQ(occurrences(second.c_str()), 1U);
	EXPECT_STREQ(bookmark_list_get_selected_path(bookmarks), first.c_str());
	for (const auto &path : {first, second})
		{
		g_autofree gchar *label = g_strdup_printf("same (%s)", path.c_str());
		EXPECT_NE(find_widget(bookmarks, GTK_TYPE_LABEL, label), nullptr);
		}

	// A collection opened after it leaves history is discovered immediately.
	history_list_free_key("collection_history");
	bar_sort_refresh_collections(layout->bar_sort);
	EXPECT_EQ(occurrences(second.c_str()), 0U);
	g_autoptr(CollectionData) cd = collection_new(second.c_str());
	ASSERT_TRUE(collection_load(cd, second.c_str(), COLLECTION_LOAD_NONE));
	EXPECT_EQ(occurrences(second.c_str()), 1U);
}

TEST_F(SortCollectionHistory, DeduplicatesAndRetainsExplicitDestinations)
{
	const auto path = save("a/same.gqv");
	ASSERT_TRUE(bar_sort_collection_add(path.c_str()));
	g_autofree gchar *alias = g_build_filename(directory, "a", "..", "a", "same.gqv", nullptr);
	history_list_add_to_key("collection_history", alias, 0);
	bar_sort_refresh_collections(layout->bar_sort);
	EXPECT_EQ(occurrences(path.c_str()), 1U);
	history_list_free_key("collection_history");
	bar_sort_refresh_collections(layout->bar_sort);
	EXPECT_EQ(occurrences(path.c_str()), 1U);

	g_autofree gchar *missing = g_build_filename(directory, "missing.gqv", nullptr);
	history_list_add_to_key("collection_history", missing, 0);
	bar_sort_refresh_collections(layout->bar_sort);
	EXPECT_EQ(occurrences(missing), 0U);
	const auto *history = history_list_find_by_key("collection_history");
	ASSERT_NE(history, nullptr);
	EXPECT_NE(std::find(history->begin(), history->end(), missing), history->end());

	ASSERT_EQ(g_chmod(path.c_str(), 0000), 0);
	bar_sort_refresh_collections(layout->bar_sort);
	EXPECT_EQ(occurrences(path.c_str()), 0U);
	ASSERT_EQ(g_chmod(path.c_str(), 0600), 0);
	bar_sort_refresh_collections(layout->bar_sort);
	EXPECT_EQ(occurrences(path.c_str()), 1U);
}

class DirectionalReadAhead : public PartialLayoutConfig
{
protected:
	void SetUp() override
	{
		PartialLayoutConfig::SetUp();
		if (!layout) return;
		saved_image = options->image;
		options->image.enable_read_ahead = FALSE;
		options->image.read_ahead_images = 3;
		options->image.read_ahead_until_full = FALSE;
		options->image.image_cache_max = 16;
		g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 512, 384);
		gdk_pixbuf_fill(pixels, 0x336699ff);
		for (gint i = 0; i < 8; ++i)
			{
			g_autofree gchar *path = g_strdup_printf("%s/image-%d.png", directory, i);
			ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
			files.push_back(file_data_new_simple(path));
			}
		layout_set_path(layout, directory);
		vf_refresh(layout->vf);
		ASSERT_EQ(layout_list_count(layout), 8U);
		gtk_window_present(GTK_WINDOW(layout->window));
		const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
		while (g_get_monotonic_time() < deadline)
			{
			g_main_context_iteration(nullptr, FALSE);
			g_usleep(1000);
			}
		options->image.enable_read_ahead = TRUE;
	}

	void TearDown() override
	{
		if (layout) image_prebuffer_set(layout->image, nullptr);
		for (auto *fd : files)
			{
			g_remove(fd->path);
			file_data_unref(fd);
			}
		if (!files.empty()) options->image = saved_image;
		PartialLayoutConfig::TearDown();
	}

	bool finished()
	{
		const gint64 settled = g_get_monotonic_time() + (100 * G_TIME_SPAN_MILLISECOND);
		const gint64 deadline = g_get_monotonic_time() + (10 * G_TIME_SPAN_SECOND);
		while (g_get_monotonic_time() < deadline)
			{
			g_main_context_iteration(nullptr, FALSE);
			if (!layout->image->il && !layout->image->read_ahead_il &&
			    !layout->image->read_ahead_idle_id && !layout->image->read_ahead_queue &&
			    g_get_monotonic_time() >= settled) return true;
			g_usleep(1000);
			}
		return false;
	}

	void expect_preload_icon(const gchar *name)
	{
		ASSERT_NE(layout->info_preload, nullptr);
		if (!name)
			{
			EXPECT_FALSE(gtk_widget_get_visible(layout->info_preload));
			EXPECT_FALSE(gtk_widget_get_has_tooltip(layout->info_preload));
			return;
			}
		EXPECT_TRUE(gtk_widget_get_visible(layout->info_preload));
		auto *icon = gtk_image_get_gicon(GTK_IMAGE(layout->info_preload));
		ASSERT_TRUE(G_IS_THEMED_ICON(icon));
		EXPECT_TRUE(g_strv_contains(g_themed_icon_get_names(G_THEMED_ICON(icon)), name));
		g_autofree gchar *message = image_get_preload_status(layout->image);
		ASSERT_NE(message, nullptr);
		EXPECT_TRUE(gtk_widget_get_can_target(layout->info_preload));
		EXPECT_TRUE(gtk_widget_get_has_tooltip(layout->info_preload));
		g_autoptr(GtkTooltip) tooltip = GTK_TOOLTIP(g_object_new(GTK_TYPE_TOOLTIP, nullptr));
		gboolean handled = FALSE;
		g_signal_emit_by_name(layout->info_preload, "query-tooltip", 0, 0, FALSE, tooltip, &handled);
		EXPECT_TRUE(handled);
		EXPECT_EQ(std::string(gtk_label_get_text(GTK_LABEL(layout->info_details))).find(message), std::string::npos);
	}

	decltype(options->image) saved_image{};
	std::vector<FileData *> files;
};

TEST_F(DirectionalReadAhead, ImageClickActionsSeparateNavigationFromFullscreen)
{
	struct Restore
	{
		gchar *command = g_strdup(options->image_click_command);
		gchar *standalone = g_strdup(options->image_click_command_standalone);
		~Restore()
			{
			g_free(options->image_click_command);
			g_free(options->image_click_command_standalone);
			options->image_click_command = command;
			options->image_click_command_standalone = standalone;
			}
	} restore;
	g_free(options->image_click_command);
	options->image_click_command = g_strdup("win.main-win-next-image");
	g_free(options->image_click_command_standalone);
	options->image_click_command_standalone = g_strdup("win.image-win-step-next");
	layout_image_set_fd(layout, files[2]);
	const auto click = [&](guint count)
		{
		GqMouseButtonEvent event{GDK_BUTTON_PRIMARY, 20, 20, GdkModifierType(0), count};
		g_signal_emit_by_name(layout->image->pr, "clicked", &event);
		};
	click(1);
	EXPECT_EQ(layout_image_get_fd(layout), files[3]);
	click(2);
	EXPECT_EQ(layout_image_get_fd(layout), files[4]);
	EXPECT_EQ(layout->full_screen, nullptr);
	g_free(options->image_click_command);
	options->image_click_command = g_strdup("win.main-win-focus-image");
	g_free(options->image_click_command_standalone);
	options->image_click_command_standalone = g_strdup("win.image-win-focus-image");
	click(1);
	EXPECT_EQ(layout_image_get_fd(layout), files[4]);
	EXPECT_EQ(layout->full_screen, nullptr);
	click(2);
	ASSERT_NE(layout->full_screen, nullptr);
	EXPECT_EQ(layout_image_get_fd(layout), files[4]);
	layout_image_full_screen_stop(layout);
	g_free(options->image_click_command);
	options->image_click_command = g_strdup("win.main-win-fullscreen");
	layout->image_click_fullscreen_time = 0;
	click(1);
	ASSERT_NE(layout->full_screen, nullptr);
	// The new fullscreen widget can start its own click count at one.
	click(1);
	EXPECT_NE(layout->full_screen, nullptr);
	EXPECT_EQ(layout_image_get_fd(layout), files[4]);
	layout_image_full_screen_stop(layout);
}

TEST_F(DirectionalReadAhead, StandaloneImageUsesTheSameClickPreference)
{
	struct Restore
	{
		gchar *command = g_strdup(options->image_click_command);
		gchar *standalone = g_strdup(options->image_click_command_standalone);
		~Restore()
			{
			g_free(options->image_click_command);
			g_free(options->image_click_command_standalone);
			options->image_click_command = command;
			options->image_click_command_standalone = standalone;
			}
	} restore;
	g_free(options->image_click_command);
	options->image_click_command = g_strdup("win.main-win-next-image");
	g_free(options->image_click_command_standalone);
	options->image_click_command_standalone = g_strdup("win.image-win-step-next");
	g_autoptr(GList) list = nullptr;
	for (auto *file : files) list = g_list_append(list, file);
	view_window_new_from_list(list);
	std::unique_ptr<GtkWindow, decltype(&gtk_window_close)> window(window_with_action("image-win-close-window"), gtk_window_close);
	ASSERT_NE(window, nullptr);
	auto *pr = find_widget(GTK_WIDGET(window.get()), TYPE_PIXBUF_RENDERER);
	ASSERT_NE(pr, nullptr);
	auto *main_file = layout_image_get_fd(layout);
	const auto click = [&](guint count)
		{
		GqMouseButtonEvent event{GDK_BUTTON_PRIMARY, 20, 20, GdkModifierType(0), count};
		g_signal_emit_by_name(pr, "clicked", &event);
		};
	click(1);
	click(2);
	EXPECT_NE(strstr(gtk_window_get_title(window.get()), "image-2.png"), nullptr);
	// Standalone navigation must not change the main window or open fullscreen.
	EXPECT_EQ(layout->full_screen, nullptr);
	EXPECT_EQ(layout_image_get_fd(layout), main_file);
	g_free(options->image_click_command);
	options->image_click_command = g_strdup("win.main-win-focus-image");
	g_free(options->image_click_command_standalone);
	options->image_click_command_standalone = g_strdup("win.image-win-focus-image");
	click(1);
	EXPECT_NE(strstr(gtk_window_get_title(window.get()), "image-2.png"), nullptr);
}

TEST_F(PartialLayoutConfig, ImageClickPreferenceRoundTripsAndRetiresOldFlags)
{
	struct Restore
	{
		gchar *command = g_strdup(options->image_click_command);
		gchar *standalone = g_strdup(options->image_click_command_standalone);
		~Restore()
			{
			g_free(options->image_click_command);
			g_free(options->image_click_command_standalone);
			options->image_click_command = command;
			options->image_click_command_standalone = standalone;
			}
	} restore;
	g_free(options->image_click_command);
	options->image_click_command = g_strdup("win.main-win-next-image");
	g_free(options->image_click_command_standalone);
	options->image_click_command_standalone = g_strdup("win.image-win-step-next");
	g_autofree gchar *path = g_build_filename(directory, "click-options.xml", nullptr);
	ASSERT_TRUE(save_config_to_file(path, options, nullptr));
	g_autofree gchar *text = nullptr;
	gsize length = 0;
	ASSERT_TRUE(g_file_get_contents(path, &text, &length, nullptr));
	g_unlink(path);
	EXPECT_NE(strstr(text, "image_click_command = \"win.main-win-next-image\""), nullptr);
	EXPECT_EQ(strstr(text, "image_lm_click_nav ="), nullptr);
	EXPECT_EQ(strstr(text, "image_l_click_video ="), nullptr);
	EXPECT_EQ(strstr(text, "image_l_click_archive ="), nullptr);
	g_free(options->image_click_command);
	options->image_click_command = g_strdup("win.main-win-focus-image");
	g_free(options->image_click_command_standalone);
	options->image_click_command_standalone = g_strdup("win.image-win-focus-image");
	ASSERT_TRUE(load_config_from_buf(text, length, FALSE));
	EXPECT_STREQ(options->image_click_command, "win.main-win-next-image");
}

TEST_F(DirectionalReadAhead, LoadsSeveralImagesAndReversesDirection)
{
	layout_image_set_with_ahead(layout, files[3], files[4]);
	ASSERT_TRUE(finished());
	for (gint i : {4, 5, 6}) EXPECT_NE(files[i]->pixbuf, nullptr);
	EXPECT_EQ(files[2]->pixbuf, nullptr);
	layout_image_set_with_ahead(layout, files[3], files[2]);
	ASSERT_TRUE(finished());
	for (gint i : {2, 1, 0}) EXPECT_NE(files[i]->pixbuf, nullptr);
	EXPECT_EQ(image_get_fd(layout->image), files[3]);
}

TEST_F(DirectionalReadAhead, ReplacesPendingWorkAndCancelsWhenDisabled)
{
	layout_image_set_with_ahead(layout, files[3], files[4]);
	layout_image_set_with_ahead(layout, files[3], files[2]);
	ASSERT_TRUE(finished());
	EXPECT_NE(files[0]->pixbuf, nullptr);
	EXPECT_EQ(files[4]->pixbuf, nullptr);
	options->image.enable_read_ahead = FALSE;
	layout_image_set_with_ahead(layout, files[3], files[4]);
	ASSERT_TRUE(finished());
	EXPECT_EQ(files[4]->pixbuf, nullptr);
}

TEST_F(DirectionalReadAhead, StopsAtDecodedImageBudget)
{
	options->image.image_cache_max = 2;
	options->image.read_ahead_images = 7;
	layout_image_set_with_ahead(layout, files[0], files[1]);
	ASSERT_TRUE(finished());
	EXPECT_NE(files[1]->pixbuf, nullptr);
	EXPECT_NE(files[2]->pixbuf, nullptr);
	EXPECT_EQ(files[3]->pixbuf, nullptr);
	EXPECT_EQ(files[4]->pixbuf, nullptr);
}

TEST_F(DirectionalReadAhead, UntilFullIconTracksRunningCompletionAndInactive)
{
	options->image.read_ahead_until_full = TRUE;
	layout_image_set_with_ahead(layout, files[3], files[4]);
	EXPECT_EQ(image_get_preload_state(layout->image), ImagePreloadState::RUNNING);
	expect_preload_icon(GQ_ICON_REFRESH);
	ASSERT_TRUE(finished());
	EXPECT_EQ(image_get_preload_state(layout->image), ImagePreloadState::COMPLETE);
	expect_preload_icon(GQ_ICON_APPLY);

	image_prebuffer_set(layout->image, nullptr);
	EXPECT_EQ(image_get_preload_state(layout->image), ImagePreloadState::INACTIVE);
	expect_preload_icon(nullptr);

	layout_image_set_with_ahead(layout, files[3], files[4]);
	options->image.enable_read_ahead = FALSE;
	image_prebuffer_set(layout->image, nullptr);
	expect_preload_icon(nullptr);
}

TEST_F(DirectionalReadAhead, UntilFullLoadsMoreThan32AndYieldsOnCacheHits)
{
	options->image.enable_read_ahead = FALSE;
	options->image.read_ahead_until_full = TRUE;
	options->image.image_cache_max = 64;
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 512, 384);
	gdk_pixbuf_fill(pixels, 0x336699ff);
	for (gint i = 8; i < 40; ++i)
		{
		g_autofree gchar *path = g_strdup_printf("%s/image-%02d.png", directory, i);
		ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
		files.push_back(file_data_new_simple(path));
		}
	vf_refresh(layout->vf);
	ASSERT_TRUE(finished());
	options->image.enable_read_ahead = TRUE;
	g_autoptr(FileDataList) ordered = layout_list(layout);
	auto *first = static_cast<FileData *>(ordered->data);
	auto *second = static_cast<FileData *>(ordered->next->data);
	layout_image_set_with_ahead(layout, first, second);
	ASSERT_TRUE(finished());
	for (auto *fd : files) EXPECT_NE(fd->pixbuf, nullptr);
	EXPECT_EQ(layout->image->read_ahead_count, 39U);
	EXPECT_FALSE(layout->image->read_ahead_limit_reached);
	g_autofree gchar *status = image_get_preload_status(layout->image);
	ASSERT_NE(status, nullptr);
	EXPECT_NE(std::string(status).find("39"), std::string::npos);

	// One idle dispatch must not consume the entire already cached queue.
	layout_image_set_with_ahead(layout, first, second);
	const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
	while (layout->image->read_ahead_count == 0 && g_get_monotonic_time() < deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		}
	EXPECT_EQ(layout->image->read_ahead_count, 32U);
	EXPECT_NE(layout->image->read_ahead_queue, nullptr);
	ASSERT_TRUE(finished());
	EXPECT_EQ(layout->image->read_ahead_count, 39U);
}

TEST_F(DirectionalReadAhead, UntilFullStopsAtBudgetAndCanBeCancelled)
{
	options->image.read_ahead_until_full = TRUE;
	options->image.image_cache_max = 2;
	layout_image_set_with_ahead(layout, files[0], files[1]);
	ASSERT_TRUE(finished());
	EXPECT_EQ(layout->image->read_ahead_count, 2U);
	EXPECT_TRUE(layout->image->read_ahead_limit_reached);
	EXPECT_EQ(image_get_preload_state(layout->image), ImagePreloadState::CACHE_LIMIT);
	expect_preload_icon(GQ_ICON_PAUSE);
	EXPECT_NE(files[2]->pixbuf, nullptr);
	EXPECT_EQ(files[3]->pixbuf, nullptr);
	g_autofree gchar *status = image_get_preload_status(layout->image);
	ASSERT_NE(status, nullptr);

	options->image.image_cache_max = 16;
	layout_image_set_with_ahead(layout, files[0], files[1]);
	ASSERT_NE(layout->image->read_ahead_queue, nullptr);
	options->image.enable_read_ahead = FALSE;
	image_prebuffer_set(layout->image, nullptr);
	EXPECT_EQ(layout->image->read_ahead_total, 0U);
	EXPECT_EQ(layout->image->read_ahead_queue, nullptr);
	EXPECT_EQ(image_get_preload_status(layout->image), nullptr);
}

TEST_F(DirectionalReadAhead, UntilFullSettingRoundTripsWithoutChangingCount)
{
	options->image.read_ahead_until_full = TRUE;
	options->image.read_ahead_images = 7;
	g_autofree gchar *path = g_build_filename(directory, "preload.xml", nullptr);
	ASSERT_TRUE(save_config_to_file(path, options, nullptr));
	g_autofree gchar *config = nullptr;
	gsize length;
	ASSERT_TRUE(g_file_get_contents(path, &config, &length, nullptr));
	g_unlink(path);
	options->image.read_ahead_until_full = FALSE;
	options->image.read_ahead_images = 4;
	ASSERT_TRUE(load_config_from_buf(config, length, FALSE));
	EXPECT_TRUE(options->image.read_ahead_until_full);
	EXPECT_EQ(options->image.read_ahead_images, 7);
}

TEST_F(DirectionalReadAhead, UntilFullSkipsUnreadableImages)
{
	options->image.read_ahead_until_full = TRUE;
	ASSERT_TRUE(g_file_set_contents(files[2]->path, "not an image", -1, nullptr));
	layout_image_set_with_ahead(layout, files[0], files[1]);
	ASSERT_TRUE(finished());
	EXPECT_EQ(files[2]->pixbuf, nullptr);
	EXPECT_NE(files[7]->pixbuf, nullptr);
	EXPECT_EQ(layout->image->read_ahead_count, 6U);
	EXPECT_FALSE(layout->image->read_ahead_limit_reached);
	EXPECT_EQ(image_get_preload_state(layout->image), ImagePreloadState::INCOMPLETE);
	expect_preload_icon(GQ_ICON_DIALOG_WARNING);
}

TEST_F(DirectionalReadAhead, SelectionPreloadsOnlySelectedImages)
{
	options->image.read_ahead_until_full = TRUE;
	options->image.read_ahead_images = 1;
	g_autoptr(FileDataList) selected = nullptr;
	for (gint i : {1, 3, 6}) selected = g_list_append(selected, file_data_ref(files[i]));
	options->image.enable_read_ahead = FALSE;
	layout_select_none(layout);
	layout_select_list(layout, selected);
	ASSERT_TRUE(finished());
	options->image.enable_read_ahead = TRUE;
	layout_image_set_with_ahead(layout, files[3], files[6]);
	ASSERT_TRUE(finished());
	EXPECT_NE(files[6]->pixbuf, nullptr);
	EXPECT_NE(files[1]->pixbuf, nullptr);
	EXPECT_EQ(files[4]->pixbuf, nullptr);
	EXPECT_EQ(files[5]->pixbuf, nullptr);
}

TEST_F(DirectionalReadAhead, CollectionUsesDisplayedOrder)
{
	options->image.read_ahead_until_full = TRUE;
	options->image.read_ahead_images = 1;
	g_autoptr(CollectionData) collection = collection_new(nullptr);
	for (gint i : {6, 2, 5, 1}) ASSERT_TRUE(collection_add(collection, files[i], FALSE));
	collection->changed = FALSE;
	options->image.enable_read_ahead = FALSE;
	ASSERT_TRUE(layout_set_collection(layout, collection));
	auto sort = layout->vf->sort;
	sort.method = SORT_NONE;
	sort.ascending = TRUE;
	vf_sort_set(layout->vf, sort);
	ASSERT_TRUE(finished());
	options->image.enable_read_ahead = TRUE;
	layout_image_set_with_ahead(layout, files[6], files[2]);
	ASSERT_TRUE(finished());
	for (gint i : {2, 5, 1}) EXPECT_NE(files[i]->pixbuf, nullptr);
	EXPECT_EQ(files[7]->pixbuf, nullptr);
}

TEST_F(DirectionalReadAhead, ZeroBudgetDoesNotPreload)
{
	options->image.image_cache_max = 0;
	layout_image_set_with_ahead(layout, files[3], files[4]);
	ASSERT_TRUE(finished());
	EXPECT_EQ(files[4]->pixbuf, nullptr);
}

TEST_F(DirectionalReadAhead, PendingQueueSurvivesImageTransfer)
{
	layout_image_set_with_ahead(layout, files[3], files[4]);
	auto *other = image_new(FALSE);
	auto *window = gtk_window_new();
	gtk_window_set_child(GTK_WINDOW(window), other->widget);
	image_move_from_image(other, layout->image);
	image_move_from_image(layout->image, other);
	gtk_window_destroy(GTK_WINDOW(window));
	ASSERT_TRUE(finished());
	for (gint i : {4, 5, 6}) EXPECT_NE(files[i]->pixbuf, nullptr);
}

TEST_F(DirectionalReadAhead, ChangedFileListCancelsPendingQueue)
{
	layout_image_set_with_ahead(layout, files[3], files[4]);
	ASSERT_EQ(g_remove(files[4]->path), 0);
	vf_refresh(layout->vf);
	EXPECT_EQ(layout->image->read_ahead_queue, nullptr);
	EXPECT_EQ(layout->image->read_ahead_idle_id, 0U);
	ASSERT_TRUE(finished());
	EXPECT_EQ(files[5]->pixbuf, nullptr);
}

TEST_F(DirectionalReadAhead, ChangingSortOrderCancelsPendingQueue)
{
	layout_image_set_with_ahead(layout, files[3], files[4]);
	ASSERT_NE(layout->image->read_ahead_queue, nullptr);
	auto sort = layout->vf->sort;
	sort.ascending = !sort.ascending;
	vf_sort_set(layout->vf, sort);
	EXPECT_EQ(layout->image->read_ahead_queue, nullptr);
	EXPECT_EQ(layout->image->read_ahead_idle_id, 0U);
}

class SearchCriteriaLayout : public PartialLayoutConfig
{
protected:
	void SetUp() override
	{
		PartialLayoutConfig::SetUp();
		if (!layout) return;
		saved_positions = options->save_window_positions;
		options->save_window_positions = TRUE;
		for (const gchar *name : {"match.svg", "other.svg"})
			{
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			ASSERT_TRUE(g_file_set_contents(path, "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'/>", -1, nullptr));
			}
		ASSERT_NO_FATAL_FAILURE(open_search());
	}

	void TearDown() override
	{
		if (search) gtk_window_close(GTK_WINDOW(search));
		search = nullptr;
		if (layout)
			{
			options->save_window_positions = saved_positions;
			for (const gchar *name : {"match.svg", "other.svg"})
				{
				g_autofree gchar *path = g_build_filename(directory, name, nullptr);
				g_remove(path);
				}
			}
		PartialLayoutConfig::TearDown();
	}

	void open_search()
	{
		search_new(layout->dir_fd, nullptr);
		auto *windows = gtk_window_get_toplevels();
		for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
			{
			g_autoptr(GtkWindow) candidate = GTK_WINDOW(g_list_model_get_item(windows, i));
			const gchar *title = gtk_window_get_title(candidate);
			if (title && g_str_has_prefix(title, _("Image search")))
				{
				search = GTK_WIDGET(candidate);
				break;
				}
			}
		ASSERT_NE(search, nullptr);
		auto *box = gtk_window_get_child(GTK_WINDOW(search));
		notebook = GTK_NOTEBOOK(gtk_widget_get_first_child(box));
		ASSERT_TRUE(GTK_IS_NOTEBOOK(notebook));
		ASSERT_EQ(gtk_notebook_get_n_pages(notebook), 2);
		criteria = gtk_notebook_get_nth_page(notebook, 0);
		results = gtk_notebook_get_nth_page(notebook, 1);
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(criteria); }));
	}

	GtkWidget *first_condition()
	{
		auto *box = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(criteria));
		if (GTK_IS_VIEWPORT(box)) box = gtk_viewport_get_child(GTK_VIEWPORT(box));
		for (auto *row = gtk_widget_get_first_child(box); row; row = gtk_widget_get_next_sibling(row))
			{
			auto *check = gtk_widget_get_first_child(row);
			if (GTK_IS_CHECK_BUTTON(check)) return check;
			}
		return nullptr;
	}

	GtkWidget *search = nullptr;
	GtkNotebook *notebook = nullptr;
	GtkWidget *criteria = nullptr;
	GtkWidget *results = nullptr;
	gboolean saved_positions = FALSE;
};

TEST_F(SearchCriteriaLayout, TabsPreserveConditionsAndLeaveControlsVisible)
{
	ASSERT_NE(search, nullptr);
	EXPECT_EQ(gtk_notebook_get_current_page(notebook), 0);
	auto *check = first_condition();
	ASSERT_NE(check, nullptr);
	ASSERT_TRUE(gtk_check_button_get_active(GTK_CHECK_BUTTON(check)));
	auto *summary = GTK_LABEL(gtk_notebook_get_tab_label(notebook, criteria));
	g_autofree gchar *enabled = g_strdup(gtk_label_get_text(summary));
	gtk_check_button_set_active(GTK_CHECK_BUTTON(check), FALSE);
	EXPECT_STRNE(gtk_label_get_text(summary), enabled);
	gtk_check_button_set_active(GTK_CHECK_BUTTON(check), TRUE);
	EXPECT_STREQ(gtk_label_get_text(summary), enabled);
	auto *find = find_widget(search, GTK_TYPE_BUTTON, _("Find"));
	ASSERT_NE(find, nullptr);
	for (int page : {1, 0})
		{
		gtk_notebook_set_current_page(notebook, page);
		auto *content = gtk_notebook_get_nth_page(notebook, page);
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(content) && gtk_widget_get_width(content) > 0; }));
		EXPECT_GE(gtk_widget_get_width(content), gtk_widget_get_width(GTK_WIDGET(notebook)) - 10);
		graphene_rect_t bounds{};
		ASSERT_TRUE(gtk_widget_compute_bounds(find, search, &bounds));
		EXPECT_LE(bounds.origin.y + bounds.size.height, gtk_widget_get_height(search));
		EXPECT_TRUE(gtk_widget_get_mapped(find));
		EXPECT_TRUE(gtk_check_button_get_active(GTK_CHECK_BUTTON(check)));
		}
}

TEST_F(SearchCriteriaLayout, StartingSearchShowsResultsAndUpdatesMatchCount)
{
	ASSERT_NE(search, nullptr);
	auto *check = first_condition();
	ASSERT_NE(check, nullptr);
	auto *entry = find_widget(gtk_widget_get_parent(check), GTK_TYPE_ENTRY);
	ASSERT_NE(entry, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "match");
	auto *find = find_widget(search, GTK_TYPE_BUTTON, _("Find"));
	ASSERT_NE(find, nullptr);
	g_signal_emit_by_name(find, "clicked");
	EXPECT_EQ(gtk_notebook_get_current_page(notebook), 1);
	gtk_notebook_set_current_page(notebook, 0);
	auto *view = GTK_COLUMN_VIEW(find_widget(results, GTK_TYPE_COLUMN_VIEW));
	ASSERT_NE(view, nullptr);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_sensitive(find) &&
	                                      g_list_model_get_n_items(G_LIST_MODEL(gtk_column_view_get_model(view))) == 1; }));
	EXPECT_EQ(gtk_notebook_get_current_page(notebook), 0);
	gtk_notebook_set_current_page(notebook, 1);
	ASSERT_TRUE(wait_layout([&]() { return find_widget(results, GTK_TYPE_LABEL, "match.svg") != nullptr; }));
	g_autofree gchar *expected = g_strdup_printf(_("Results (%d)"), 1);
	EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(gtk_notebook_get_tab_label(notebook, results))), expected);
	gtk_notebook_set_current_page(notebook, 0);
	EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(entry)), "match");
	EXPECT_EQ(g_list_model_get_n_items(G_LIST_MODEL(gtk_column_view_get_model(view))), 1U);
	gtk_editable_set_text(GTK_EDITABLE(entry), "absent");
	g_signal_emit_by_name(find, "clicked");
	EXPECT_EQ(gtk_notebook_get_current_page(notebook), 1);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_sensitive(find); }));
	EXPECT_EQ(g_list_model_get_n_items(G_LIST_MODEL(gtk_column_view_get_model(view))), 0U);
}

class SearchResultChanges : public SearchCriteriaLayout
{
protected:
	void SetUp() override
	{
		SearchCriteriaLayout::SetUp();
		if (!search) return;
		saved_file_ops = options->file_ops;
		saved_file_ops_valid = true;
		options->file_ops.confirm_delete = FALSE;
		options->file_ops.confirm_move_to_trash = FALSE;
		options->file_ops.use_system_trash = FALSE;
		options->file_ops.no_trash = FALSE;
		options->file_ops.safe_delete_path = g_build_filename(directory, "trash", nullptr);
		options->file_ops.safe_delete_folder_maxsize = 0;
		guint generated_files = 256;
		if (const gchar *count = g_getenv("GEEQIE_TEST_SEARCH_FILES"))
			{
			const guint64 requested = g_ascii_strtoull(count, nullptr, 10);
			ASSERT_GE(requested, 3U);
			ASSERT_LE(requested, 20000U);
			generated_files = requested - 2;
			}
		for (guint i = 0; i < generated_files; ++i)
			{
			g_autofree gchar *name = g_strdup_printf("batch-%05u.svg", i);
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			ASSERT_TRUE(g_file_set_contents(path, "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'/>", -1, nullptr));
			files.push_back(FileData::new_group(path));
			}
		for (const gchar *name : {"match.svg", "other.svg"})
			{
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			files.push_back(FileData::new_group(path));
			}
		auto *entry = find_widget(gtk_widget_get_parent(first_condition()), GTK_TYPE_ENTRY);
		ASSERT_NE(entry, nullptr);
		gtk_editable_set_text(GTK_EDITABLE(entry), "");
		auto *find = find_widget(search, GTK_TYPE_BUTTON, _("Find"));
		ASSERT_NE(find, nullptr);
		g_signal_emit_by_name(find, "clicked");
		view = GTK_COLUMN_VIEW(find_widget(results, GTK_TYPE_COLUMN_VIEW));
		ASSERT_NE(view, nullptr);
		model = G_LIST_MODEL(gtk_column_view_get_model(view));
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_sensitive(find) &&
		                                      g_list_model_get_n_items(model) == files.size(); }));
		auto *sorted = GTK_SORT_LIST_MODEL(gtk_multi_selection_get_model(GTK_MULTI_SELECTION(model)));
		store = G_LIST_MODEL(g_object_ref(gtk_sort_list_model_get_model(sorted)));
		g_signal_connect(store, "items-changed", G_CALLBACK(+[](GListModel *, guint, guint removed, guint, gpointer data)
			{
			auto *test = static_cast<SearchResultChanges *>(data);
			++test->updates;
			test->removed_count += removed;
			}), this);
		gtk_selection_model_select_all(GTK_SELECTION_MODEL(model));
	}

	void TearDown() override
	{
		if (store) g_signal_handlers_disconnect_by_data(store, this);
		g_clear_object(&store);
		if (search) gtk_window_close(GTK_WINDOW(search));
		search = nullptr;
		for (const auto &file : files)
			{
			file_data_sc_free_ci(file);
			g_remove(file->path);
			}
		files.clear();
		if (saved_file_ops_valid)
			{
			file_util_trash_clear();
			for (const gchar *name : {"files", "info"})
				{
				g_autofree gchar *path = g_build_filename(options->file_ops.safe_delete_path, name, nullptr);
				g_rmdir(path);
				}
			g_rmdir(options->file_ops.safe_delete_path);
			g_free(options->file_ops.safe_delete_path);
			options->file_ops = saved_file_ops;
			}
		SearchCriteriaLayout::TearDown();
	}

	void complete_delete(FileData *fd)
	{
		ASSERT_TRUE(file_data_sc_add_ci_delete(fd));
		ASSERT_EQ(g_remove(fd->path), 0);
		ASSERT_TRUE(file_data_apply_ci(fd));
		file_data_sc_free_ci(fd);
		ASSERT_EQ(fd->change, nullptr);
	}

	std::vector<FileDataRef> files;
	GtkColumnView *view = nullptr;
	GListModel *model = nullptr;
	GListModel *store = nullptr;
	guint updates = 0;
	guint removed_count = 0;
	decltype(options->file_ops) saved_file_ops{};
	bool saved_file_ops_valid = false;
};

TEST_F(SearchResultChanges, BulkDeletionUsesOneModelRemoval)
{
	for (const auto &file : files) ASSERT_NO_FATAL_FAILURE(complete_delete(file));
	EXPECT_EQ(updates, 0U);
	EXPECT_EQ(g_list_model_get_n_items(model), files.size());
	ASSERT_TRUE(wait_layout([&]() { return g_list_model_get_n_items(model) == 0; }));
	EXPECT_EQ(updates, 1U);
	EXPECT_EQ(removed_count, files.size());
	g_autofree gchar *expected = g_strdup_printf(_("Results (%d)"), 0);
	EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(gtk_notebook_get_tab_label(notebook, results))), expected);
}

TEST_F(SearchResultChanges, PartialDeletionRetainsUnprocessedAndFailedFiles)
{
	for (guint i = 0; i < 64; ++i) ASSERT_NO_FATAL_FAILURE(complete_delete(files[i]));
	// A failed operation sends no successful-change notification.
	ASSERT_TRUE(file_data_sc_add_ci_delete(files[64]));
	file_data_sc_free_ci(files[64]);
	for (guint i = 128; i < 160; ++i) ASSERT_NO_FATAL_FAILURE(complete_delete(files[i]));
	ASSERT_TRUE(wait_layout([&]() { return g_list_model_get_n_items(model) == files.size() - 96; }));
	EXPECT_LT(updates, 96U);
	EXPECT_EQ(removed_count, 96U);
	g_autoptr(GtkBitset) selected = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(model));
	EXPECT_EQ(gtk_bitset_get_size(selected), files.size() - 96);
	EXPECT_TRUE(isfile(files[64]->path));
	EXPECT_TRUE(isfile(files[100]->path));
}

TEST_F(SearchResultChanges, MoveToTrashActionRemovesAllSelectedResults)
{
	ASSERT_TRUE(gtk_widget_activate_action(search, "win.search-win-delete", nullptr));
	// Moving hundreds of files and writing trash metadata can exceed the
	// layout helper's short wait, especially on a busy filesystem.
	const gint64 deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
	while (g_list_model_get_n_items(model) && g_get_monotonic_time() < deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		g_usleep(1000);
		}
	ASSERT_EQ(g_list_model_get_n_items(model), 0U);
	EXPECT_EQ(removed_count, files.size());
	for (const auto &file : files) EXPECT_FALSE(isfile(file->path));
}

// Opt in with --gtest_also_run_disabled_tests and GEEQIE_TEST_SEARCH_FILES.
// No timing threshold: compare the same test in before/after builds instead.
TEST_F(SearchResultChanges, DISABLED_BenchmarkMoveToTrash)
{
	bool timed_out = false;
	const guint timeout = g_timeout_add_seconds(120, +[](gpointer data) -> gboolean
		{
		*static_cast<bool *>(data) = true;
		return G_SOURCE_REMOVE;
		}, &timed_out);
	rusage before{};
	rusage after{};
	getrusage(RUSAGE_SELF, &before);
	const gint64 start = g_get_monotonic_time();
	const bool activated = gtk_widget_activate_action(search, "win.search-win-delete", nullptr);
	while (activated && !timed_out && g_list_model_get_n_items(model))
		g_main_context_iteration(nullptr, TRUE);
	const gint64 elapsed = g_get_monotonic_time() - start;
	getrusage(RUSAGE_SELF, &after);
	if (!timed_out) g_source_remove(timeout);
	ASSERT_TRUE(activated);
	ASSERT_FALSE(timed_out);
	ASSERT_EQ(g_list_model_get_n_items(model), 0U);
	ASSERT_EQ(removed_count, files.size());
	const auto microseconds = [](const timeval &time)
		{
		return static_cast<gint64>(time.tv_sec) * G_USEC_PER_SEC + time.tv_usec;
		};
	const gint64 cpu = microseconds(after.ru_utime) + microseconds(after.ru_stime) -
	                   microseconds(before.ru_utime) - microseconds(before.ru_stime);
	g_print("SEARCH_DELETE_BENCHMARK files=%zu elapsed_ms=%.3f cpu_ms=%.3f model_updates=%u\n",
	        files.size(), elapsed / 1000.0, cpu / 1000.0, updates);
	for (const auto &file : files) EXPECT_FALSE(isfile(file->path));
}

TEST_F(SearchResultChanges, RenamingRefreshesAndResortsWithoutRemovingTheResult)
{
	g_autoptr(GtkColumnViewColumn) column = GTK_COLUMN_VIEW_COLUMN(g_list_model_get_item(gtk_column_view_get_columns(view), 2));
	gtk_column_view_sort_by_column(view, column, GTK_SORT_ASCENDING);
	g_autoptr(GObject) first = G_OBJECT(g_list_model_get_item(model, 0));
	g_autofree gchar *destination = g_build_filename(directory, "zz-renamed.svg", nullptr);
	ASSERT_TRUE(file_data_sc_add_ci_rename(files.front(), destination));
	ASSERT_EQ(g_rename(files.front()->path, destination), 0);
	ASSERT_TRUE(file_data_apply_ci(files.front()));
	file_data_sc_free_ci(files.front());
	ASSERT_TRUE(wait_layout([&]()
		{
		g_autoptr(GObject) last = G_OBJECT(g_list_model_get_item(model, files.size() - 1));
		return last == first;
		}));
	EXPECT_EQ(g_list_model_get_n_items(model), files.size());
	EXPECT_EQ(removed_count, 0U);
}

TEST_F(SearchResultChanges, ClosingTheWindowCancelsPendingChanges)
{
	ASSERT_NO_FATAL_FAILURE(complete_delete(files.front()));
	EXPECT_EQ(updates, 0U);
	gtk_window_close(GTK_WINDOW(search));
	search = nullptr;
	const gint64 deadline = g_get_monotonic_time() + 100 * G_TIME_SPAN_MILLISECOND;
	ASSERT_TRUE(wait_layout([&]() { return g_get_monotonic_time() >= deadline; }));
	EXPECT_EQ(g_list_model_get_n_items(store), 0U);
}

TEST_F(SearchCriteriaLayout, ReopeningStartsOnCriteriaAndKeepsWindowGeometry)
{
	ASSERT_NE(search, nullptr);
	gtk_window_set_default_size(GTK_WINDOW(search), 800, 600);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_width(search) == 800; }));
	gtk_notebook_set_current_page(notebook, 1);
	gtk_window_close(GTK_WINDOW(search));
	search = nullptr;
	EXPECT_EQ(layout->options.search_window.width, 800);
	ASSERT_NO_FATAL_FAILURE(open_search());
	EXPECT_EQ(gtk_notebook_get_current_page(notebook), 0);
	EXPECT_EQ(gtk_widget_get_width(search), 800);
}

class SearchPresetLayout : public SearchCriteriaLayout
{
protected:
	void SetUp() override
	{
		SearchCriteriaLayout::SetUp();
		if (!search) return;
		name = std::string("Preset test ") + filename_from_path(directory);
		g_autofree gchar *path = g_build_filename(get_rc_dir(), "search-presets", nullptr);
		preset_directory = path;
	}

	void TearDown() override
	{
		if (!preset_directory.empty())
			{
			search_preset_delete(preset_directory.c_str(), name, nullptr);
			g_rmdir(preset_directory.c_str());
			}
		SearchCriteriaLayout::TearDown();
	}

	static GtkWidget *property_widget(GtkWidget *root, const char *property, const char *value = nullptr)
	{
		const auto *stored = static_cast<const char *>(g_object_get_data(G_OBJECT(root), property));
		if (stored && (!value || strcmp(stored, value) == 0)) return root;
		for (auto *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
			if (auto *found = property_widget(child, property, value)) return found;
		return nullptr;
	}

	GtkWidget *field(const char *key)
	{
		return property_widget(search, "search-preset-field", key);
	}

	void click(const char *label)
	{
		auto *button = find_widget(search, GTK_TYPE_BUTTON, label);
		ASSERT_NE(button, nullptr);
		g_signal_emit_by_name(button, "clicked");
	}

	void select_preset()
	{
		auto *list = GTK_DROP_DOWN(property_widget(search, "search-preset-list"));
		ASSERT_NE(list, nullptr);
		// Selecting the placeholder also permits explicitly reloading the same preset.
		gtk_drop_down_set_selected(list, 0);
		auto *model = gtk_drop_down_get_model(list);
		for (guint i = 1; i < g_list_model_get_n_items(model); ++i)
			{
			g_autoptr(GtkStringObject) item = GTK_STRING_OBJECT(g_list_model_get_item(model, i));
			if (name == gtk_string_object_get_string(item))
				{
				gtk_drop_down_set_selected(list, i);
				return;
				}
			}
		FAIL() << "Preset is missing from the selector";
	}

	void save()
	{
		auto *entry = property_widget(search, "search-preset-name");
		ASSERT_NE(entry, nullptr);
		gtk_editable_set_text(GTK_EDITABLE(entry), name.c_str());
		ASSERT_NO_FATAL_FAILURE(click(_("Save As…")));
	}

	std::string name;
	std::string preset_directory;
};

TEST_F(SearchPresetLayout, PreservesAllCriteriaAcrossWindowReopeningWithoutStartingSearch)
{
	gtk_editable_set_text(GTK_EDITABLE(field("file.text")), "match.*\\.svg");
	gtk_editable_set_text(GTK_EDITABLE(field("keywords.text")), "birds, café");
	gtk_check_button_set_active(GTK_CHECK_BUTTON(field("file.enabled")), FALSE);
	gtk_check_button_set_active(GTK_CHECK_BUTTON(field("file.case-sensitive")), TRUE);
	gtk_check_button_set_active(GTK_CHECK_BUTTON(field("rating.enabled")), TRUE);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(field("size.start")), 1024);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(field("size.end")), 4096);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(field("rating.start")), 3);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(field("rating.end")), 5);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(field("dimensions.start.width")), 1200);
	date_selection_set(field("date.start"), 29, 2, 2024);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(field("scope")), 3);
	gtk_editable_set_text(GTK_EDITABLE(field("collection")), "/missing/example.gqv");
	gtk_drop_down_set_selected(GTK_DROP_DOWN(field("date.type")), 2);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(field("similarity.algorithm")), 1);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(field("gps.units")), 2);
	ASSERT_NO_FATAL_FAILURE(save());
	g_autoptr(GError) error = nullptr;
	const auto saved = search_preset_load(preset_directory.c_str(), name, &error);
	ASSERT_TRUE(saved) << (error ? error->message : "");
	EXPECT_EQ(saved->values.at("scope"), "collection");
	EXPECT_EQ(saved->values.at("similarity.algorithm"), "phash");
	EXPECT_EQ(saved->values.at("date.type"), "original");
	EXPECT_EQ(saved->values.at("gps.units"), "nautical-miles");
	EXPECT_EQ(saved->values.at("keywords.text"), "birds, café");
	EXPECT_EQ(saved->values.at("keywords.enabled"), "false");
	EXPECT_EQ(saved->values.at("size.start"), "1024");
	EXPECT_EQ(saved->values.at("rating.start"), "3");
	EXPECT_EQ(saved->values.at("date.start"), "2024-02-29");
	EXPECT_GT(saved->values.size(), 50U);

	gtk_window_close(GTK_WINDOW(search));
	search = nullptr;
	ASSERT_NO_FATAL_FAILURE(open_search());
	auto *selector = GTK_DROP_DOWN(property_widget(search, "search-preset-list"));
	ASSERT_NE(selector, nullptr);
	EXPECT_EQ(gtk_drop_down_get_selected(selector), 0U);
	EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(field("file.text"))), "");
	EXPECT_EQ(find_widget(search, GTK_TYPE_BUTTON, _("Load")), nullptr);
	ASSERT_NO_FATAL_FAILURE(select_preset());
	EXPECT_EQ(gtk_notebook_get_current_page(notebook), 0);
	auto *find = find_widget(search, GTK_TYPE_BUTTON, _("Find"));
	ASSERT_NE(find, nullptr);
	EXPECT_TRUE(gtk_widget_get_sensitive(find));
	auto *view = GTK_COLUMN_VIEW(find_widget(results, GTK_TYPE_COLUMN_VIEW));
	ASSERT_NE(view, nullptr);
	EXPECT_EQ(g_list_model_get_n_items(G_LIST_MODEL(gtk_column_view_get_model(view))), 0U);
	// Replacing the preset captures every restored field, including disabled ones.
	ASSERT_NO_FATAL_FAILURE(click(_("Replace")));
	const auto restored = search_preset_load(preset_directory.c_str(), name, &error);
	ASSERT_TRUE(restored);
	EXPECT_EQ(restored->values, saved->values);
	EXPECT_TRUE(gtk_widget_get_visible(gtk_widget_get_parent(field("collection"))));
	ASSERT_NO_FATAL_FAILURE(click(_("Delete")));
	EXPECT_FALSE(search_preset_load(preset_directory.c_str(), name, nullptr));
	EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(field("file.text"))), "match.*\\.svg");
}

TEST_F(SearchPresetLayout, LoadingDoesNotClearResults)
{
	gtk_editable_set_text(GTK_EDITABLE(field("file.text")), "match");
	ASSERT_NO_FATAL_FAILURE(save());
	ASSERT_NO_FATAL_FAILURE(click(_("Find")));
	auto *find = find_widget(search, GTK_TYPE_BUTTON, _("Find"));
	auto *view = GTK_COLUMN_VIEW(find_widget(results, GTK_TYPE_COLUMN_VIEW));
	ASSERT_NE(find, nullptr);
	ASSERT_NE(view, nullptr);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_sensitive(find) &&
	    g_list_model_get_n_items(G_LIST_MODEL(gtk_column_view_get_model(view))) == 1; }));
	gtk_notebook_set_current_page(notebook, 0);
	gtk_editable_set_text(GTK_EDITABLE(field("file.text")), "absent");
	ASSERT_NO_FATAL_FAILURE(select_preset());
	EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(field("file.text"))), "match");
	EXPECT_EQ(g_list_model_get_n_items(G_LIST_MODEL(gtk_column_view_get_model(view))), 1U);
	EXPECT_TRUE(gtk_widget_get_sensitive(find));
}

TEST_F(SearchPresetLayout, InvalidCriteriaAreRejectedBeforeAnyControlChanges)
{
	gtk_editable_set_text(GTK_EDITABLE(field("file.text")), "original");
	ASSERT_NO_FATAL_FAILURE(save());
	const auto saved = search_preset_load(preset_directory.c_str(), name, nullptr);
	ASSERT_TRUE(saved);
	for (int kind = 0; kind < 4; ++kind)
		{
		auto invalid = *saved;
		invalid.values["file.text"] = "must not be applied";
		if (kind == 0) invalid.values.erase("marks.number");
		else if (kind == 1) invalid.values["future-option"] = "unsupported";
		else if (kind == 2) invalid.values["size.start"] = "-1";
		else invalid.values["date.start"] = "2024-02-31";
		ASSERT_TRUE(search_preset_save(preset_directory.c_str(), name, invalid, true, nullptr));
		ASSERT_NO_FATAL_FAILURE(select_preset());
		EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(field("file.text"))), "original");
		auto *windows = gtk_window_get_toplevels();
		for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
			{
			g_autoptr(GtkWindow) candidate = GTK_WINDOW(g_list_model_get_item(windows, i));
			const gchar *title = gtk_window_get_title(candidate);
			if (title && g_str_has_prefix(title, _("Saved search")))
				{
				gtk_window_close(candidate);
				break;
				}
			}
		}
}

TEST_F(PartialLayoutConfig, SortManagerWidthSurvivesWindowResizeAndSidebarToggles)
{
	layout_bar_sort_toggle(layout);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
	auto *paned = GTK_PANED(layout->sort_manager_paned);
	EXPECT_EQ(gtk_paned_get_end_child(paned), layout->bar_sort);
	EXPECT_TRUE(gtk_paned_get_wide_handle(paned));
	EXPECT_FALSE(gtk_paned_get_resize_end_child(paned));

	gtk_paned_set_position(paned, gtk_widget_get_width(GTK_WIDGET(paned)) - 340);
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled() && layout->options.sort_manager_width == 340; }));
	const int sidebar_width = gtk_widget_get_width(layout->bar_sort);
	const int window_width = gtk_widget_get_width(layout->window);
	gtk_window_set_default_size(GTK_WINDOW(layout->window), window_width + 200, 800);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_width(layout->window) > window_width && sort_width_settled(); }))
		<< "Window width: " << gtk_widget_get_width(layout->window) << ", previous: " << window_width
		<< ", sidebar: " << gtk_widget_get_width(layout->bar_sort);
	EXPECT_EQ(gtk_widget_get_width(layout->bar_sort), sidebar_width);
	EXPECT_EQ(layout->options.sort_manager_width, 340);

	layout_bar_sort_toggle(layout);
	while (g_main_context_iteration(nullptr, FALSE)) {}
	EXPECT_EQ(layout->options.sort_manager_width, 340);
	layout_bar_sort_toggle(layout);
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
	EXPECT_EQ(gtk_widget_get_width(layout->bar_sort), sidebar_width);
	layout_bar_toggle(layout);
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled() && gtk_widget_get_mapped(layout->bar); }));
	EXPECT_EQ(gtk_widget_get_width(layout->bar_sort), sidebar_width);
}

namespace
{

gint divider_size(GtkWidget *paned)
{
	return gtk_orientable_get_orientation(GTK_ORIENTABLE(paned)) == GTK_ORIENTATION_HORIZONTAL ? gtk_widget_get_width(paned) : gtk_widget_get_height(paned);
}

/** @return Whether the divider is within rounding of the ratio */
bool divider_at_ratio(GtkWidget *paned, gdouble ratio)
{
	const gint size = divider_size(paned);
	return size > 0 && std::abs(gtk_paned_get_position(GTK_PANED(paned)) - (ratio * size)) <= 2.0;
}

} // namespace

TEST_F(PartialLayoutConfig, RestoredDividerRatiosFollowLaterWindowResizes)
{
	auto *window = GTK_WINDOW(layout->window);
	gtk_window_set_default_size(window, 500, 400);
	gtk_window_present(window);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->window) && divider_size(layout->h_pane) > 0; }));

	layout->restore_placement.hdivider_ratio = 0.7;
	layout->restore_placement.vdivider_ratio = 0.3;
	layout->restore_placement.folder_divider_ratio = -1.0;
	layout_restore_dividers(layout);
	ASSERT_TRUE(wait_layout([&]() { return divider_at_ratio(layout->h_pane, 0.7) && divider_at_ratio(layout->v_pane, 0.3); }));

	/* A window can take longer to settle than any fixed delay */
	g_usleep(G_USEC_PER_SEC + (G_USEC_PER_SEC / 2));
	while (g_main_context_iteration(nullptr, FALSE)) {}

	const gint width = gtk_widget_get_width(layout->window);
	gtk_window_set_default_size(window, 1400, 1000);
	EXPECT_TRUE(wait_layout([&]()
		{
		return gtk_widget_get_width(layout->window) > width &&
		       divider_at_ratio(layout->h_pane, 0.7) && divider_at_ratio(layout->v_pane, 0.3);
		}))
		<< "h: " << gtk_paned_get_position(GTK_PANED(layout->h_pane)) << " of " << divider_size(layout->h_pane)
		<< ", v: " << gtk_paned_get_position(GTK_PANED(layout->v_pane)) << " of " << divider_size(layout->v_pane);
}

TEST_F(PartialLayoutConfig, MovingADividerStopsRestoringRatios)
{
	auto *window = GTK_WINDOW(layout->window);
	gtk_window_set_default_size(window, 1000, 700);
	gtk_window_present(window);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->window) && divider_size(layout->h_pane) > 0; }));

	layout->restore_placement.hdivider_ratio = 0.7;
	layout->restore_placement.vdivider_ratio = 0.3;
	layout->restore_placement.folder_divider_ratio = -1.0;
	layout_restore_dividers(layout);
	ASSERT_TRUE(wait_layout([&]() { return divider_at_ratio(layout->h_pane, 0.7); }));

	const gint moved = divider_size(layout->h_pane) / 2;
	gtk_paned_set_position(GTK_PANED(layout->h_pane), moved);
	ASSERT_TRUE(wait_layout([&]() { return layout->restore_dividers_id == 0; }));
	EXPECT_EQ(gtk_paned_get_position(GTK_PANED(layout->h_pane)), moved);

	const gint width = gtk_widget_get_width(layout->window);
	gtk_window_set_default_size(window, 1400, 1000);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_width(layout->window) > width; }));
	while (g_main_context_iteration(nullptr, FALSE)) {}
	EXPECT_TRUE(divider_at_ratio(layout->h_pane, 0.5))
		<< "h: " << gtk_paned_get_position(GTK_PANED(layout->h_pane)) << " of " << divider_size(layout->h_pane);
}

class MainWindowGeometry : public PartialLayoutConfig, public testing::WithParamInterface<std::tuple<bool, bool>>
{
};

TEST_P(MainWindowGeometry, ResizeThenChangeStatePreservesNormalSizeAcrossRestart)
{
	const auto [fullscreen, remember_fullscreen] = GetParam();
	struct RestoreOptions
	{
		gboolean positions = options->save_window_positions;
		gboolean monitor = options->save_window_monitor;
		gboolean fullscreen = options->save_window_fullscreen;
		~RestoreOptions()
		{
			options->save_window_positions = positions;
			options->save_window_monitor = monitor;
			options->save_window_fullscreen = fullscreen;
		}
	} restore_options;
	options->save_window_positions = TRUE;
	options->save_window_monitor = FALSE;
	options->save_window_fullscreen = remember_fullscreen;
	auto *window = GTK_WINDOW(layout->window);
	gtk_window_present(window);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(GTK_WIDGET(window)); }));
	gtk_window_set_default_size(window, 1000, 700);
	ASSERT_TRUE(wait_layout([&]()
		{
		int width;
		int height;
		gtk_window_get_default_size(window, &width, &height);
		return width == 1000 && height == 700 && gtk_widget_get_width(GTK_WIDGET(window)) == 1000;
		}));
	// The configuration still contains the previous session's dimensions.
	layout->options.main_window.rect.width = 1200;
	layout->options.main_window.rect.height = 800;
	if (fullscreen) gtk_window_fullscreen(window);
	else gtk_window_maximize(window);
	if (!wait_layout([&]() { return fullscreen ? gtk_window_is_fullscreen(window) : gtk_window_is_maximized(window); }))
		{
		GTEST_SKIP() << "Requires a window manager supporting the requested state";
		}

	g_autoptr(GString) text = g_string_new("<gq>");
	RcString rc{text, 0};
	layout_write_config(layout, rc);
	g_string_append(text, "</gq>");
	EXPECT_EQ(layout->options.main_window.rect.width, 1000);
	EXPECT_EQ(layout->options.main_window.rect.height, 700);
	EXPECT_EQ(layout->options.main_window.fullscreen, fullscreen && remember_fullscreen);
	EXPECT_EQ(layout->options.main_window.maximized, !fullscreen);
	layout_free(layout);
	layout = nullptr;
	ASSERT_TRUE(load_config_from_buf(text->str, text->len, TRUE));
	layout = layout_window_first();
	ASSERT_NE(layout, nullptr);
	window = GTK_WINDOW(layout->window);
	gtk_window_present(window);
	ASSERT_TRUE(wait_layout([&]()
		{
		return gtk_widget_get_mapped(GTK_WIDGET(window)) &&
		       gtk_window_is_fullscreen(window) == (fullscreen && remember_fullscreen) &&
		       gtk_window_is_maximized(window) == !fullscreen;
		}));
	gtk_window_unfullscreen(window);
	gtk_window_unmaximize(window);
	ASSERT_TRUE(wait_layout([&]() { return !gtk_window_is_fullscreen(window) && !gtk_window_is_maximized(window); }));
	int width;
	int height;
	gtk_window_get_default_size(window, &width, &height);
	EXPECT_EQ(width, 1000);
	EXPECT_EQ(height, 700);
}

TEST_P(MainWindowGeometry, FullscreenPreservesLatestMaximizedStateAcrossRestart)
{
	const auto [maximized, remember_fullscreen] = GetParam();
	struct RestoreOptions
	{
		gboolean positions = options->save_window_positions;
		gboolean monitor = options->save_window_monitor;
		gboolean fullscreen = options->save_window_fullscreen;
		~RestoreOptions()
		{
			options->save_window_positions = positions;
			options->save_window_monitor = monitor;
			options->save_window_fullscreen = fullscreen;
		}
	} restore_options;
	options->save_window_positions = TRUE;
	options->save_window_monitor = FALSE;
	options->save_window_fullscreen = remember_fullscreen;
	auto *window = GTK_WINDOW(layout->window);
	gtk_window_present(window);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(GTK_WIDGET(window)); }));
	// Change the state without saving configuration or opening Window Options.
	// Both maximize -> fullscreen and maximize -> normal -> fullscreen must
	// override an older session's maximized flag.
	layout->options.main_window.maximized = !maximized;
	gtk_window_maximize(window);
	if (!wait_layout([&]() { return gtk_window_is_maximized(window); }))
		{
		GTEST_SKIP() << "Requires a window manager supporting maximization";
		}
	if (!maximized)
		{
		gtk_window_unmaximize(window);
		ASSERT_TRUE(wait_layout([&]() { return !gtk_window_is_maximized(window); }));
		}
	gtk_window_fullscreen(window);
	if (!wait_layout([&]() { return gtk_window_is_fullscreen(window); }))
		{
		GTEST_SKIP() << "Requires a window manager supporting fullscreen";
		}
	g_autoptr(GString) text = g_string_new("<gq>");
	RcString rc{text, 0};
	layout_write_config(layout, rc);
	g_string_append(text, "</gq>");
	EXPECT_EQ(layout->options.main_window.maximized, maximized);
	EXPECT_EQ(layout->options.main_window.fullscreen, remember_fullscreen);
	layout_free(layout);
	layout = nullptr;
	ASSERT_TRUE(load_config_from_buf(text->str, text->len, TRUE));
	layout = layout_window_first();
	ASSERT_NE(layout, nullptr);
	window = GTK_WINDOW(layout->window);
	gtk_window_present(window);
	ASSERT_TRUE(wait_layout([&]()
		{
		return gtk_widget_get_mapped(GTK_WIDGET(window)) &&
		       gtk_window_is_fullscreen(window) == remember_fullscreen &&
		       (remember_fullscreen || gtk_window_is_maximized(window) == maximized);
		}));
	layout_sync_options_with_current_state(layout);
	EXPECT_EQ(layout->options.main_window.maximized, maximized);
	gtk_window_unfullscreen(window);
	ASSERT_TRUE(wait_layout([&]()
		{
		return !gtk_window_is_fullscreen(window) && gtk_window_is_maximized(window) == maximized;
		}));
}

INSTANTIATE_TEST_SUITE_P(WindowStates, MainWindowGeometry, testing::Combine(testing::Bool(), testing::Bool()));

TEST_F(PartialLayoutConfig, SortManagerWidthIsSavedAndRestoredInWindowConfiguration)
{
	const gchar *names[] = {"sort_manager_width", nullptr};
	const gchar *values[] = {"360", nullptr};
	layout_update_from_config(layout, names, values);
	layout_bar_sort_toggle(layout);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
	EXPECT_EQ(gtk_widget_get_width(layout->sort_manager_paned) - gtk_paned_get_position(GTK_PANED(layout->sort_manager_paned)), 360);
	const int sidebar_width = gtk_widget_get_width(layout->bar_sort);
	g_autoptr(GString) text = g_string_new(nullptr);
	RcString rc{text, 0};
	layout_write_config(layout, rc);
	EXPECT_NE(strstr(text->str, "sort_manager_width = \"360\""), nullptr);
	layout_free(layout);
	layout = nullptr;
	const gchar *restore_names[] = {"sort_manager_width", "home_path", "startup_path", nullptr};
	const gchar *restore_values[] = {"360", directory, "2", nullptr};
	layout = layout_new_from_config(restore_names, restore_values, FALSE);
	layout_bar_sort_toggle(layout);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
	EXPECT_EQ(gtk_widget_get_width(layout->bar_sort), sidebar_width);
	EXPECT_EQ(layout->options.sort_manager_width, 360);
}

class SidebarRestart : public PartialLayoutConfig, public testing::WithParamInterface<int>
{
protected:
	void settle()
	{
		ASSERT_TRUE(wait_layout([&]()
			{
			return gtk_widget_get_mapped(layout->window) && gtk_widget_get_width(layout->window) > 0 &&
			       (!(GetParam() & 2) || sort_width_settled());
			}));
		const auto deadline = g_get_monotonic_time() + (300 * G_TIME_SPAN_MILLISECOND);
		while (g_get_monotonic_time() < deadline)
			{
			g_main_context_iteration(nullptr, FALSE);
			g_usleep(1000);
			}
	}

	static void collapse(GtkWidget *widget)
	{
		if (GTK_IS_EXPANDER(widget)) gtk_expander_set_expanded(GTK_EXPANDER(widget), FALSE);
		for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) collapse(child);
	}
};

TEST_P(SidebarRestart, RepeatedConfigurationRoundTripsKeepSidebarWidths)
{
	if (GetParam() & 1) layout_bar_toggle(layout);
	if (GetParam() & 2) layout_bar_sort_toggle(layout);
	if ((GetParam() & 4) && layout->bar) collapse(layout->bar);
	gtk_window_set_default_size(GTK_WINDOW(layout->window), 1228, 829);
	gtk_paned_set_position(GTK_PANED(layout->h_pane), 1000);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_NO_FATAL_FAILURE(settle());
	const int initial_info = layout->bar ? gtk_widget_get_width(layout->bar) : 0;
	const int initial_sort = layout->bar_sort ? gtk_widget_get_width(layout->bar_sort) : 0;
	const int initial_window = gtk_widget_get_width(layout->window);

	for (gint cycle = 0; cycle < 5; ++cycle)
		{
		EXPECT_EQ(gtk_widget_get_width(layout->window), initial_window) << "cycle " << cycle;
		if (layout->bar)
			{
			EXPECT_EQ(gtk_widget_get_width(layout->bar), initial_info) << "cycle " << cycle;
			}
		if (layout->bar_sort)
			{
			EXPECT_EQ(gtk_widget_get_width(layout->bar_sort), initial_sort) << "cycle " << cycle;
			}
		g_autoptr(GString) text = g_string_new("<gq>");
		RcString rc{text, 0};
		layout_write_config(layout, rc);
		g_string_append(text, "</gq>");
		if ((GetParam() & 8) && cycle == 0)
			{
			// Older configurations stored only the inner divider position.
			const char *prefix = "sidebar_width = \"";
			gchar *attribute = strstr(text->str, prefix);
			ASSERT_NE(attribute, nullptr);
			gchar *end = strchr(attribute + strlen(prefix), '"');
			ASSERT_NE(end, nullptr);
			g_string_erase(text, attribute - text->str, (end - attribute) + 1);
			}
		layout_free(layout);
		layout = nullptr;
		ASSERT_TRUE(load_config_from_buf(text->str, text->len, TRUE));
		layout = layout_window_first();
		gtk_window_present(GTK_WINDOW(layout->window));
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->window); }));
		// Startup installs the Sort Manager after plugin discovery has completed.
		if (layout->bar_sort_enabled && !layout->bar_sort) layout_bar_sort_set(layout, bar_sort_new_default(layout));
		ASSERT_NO_FATAL_FAILURE(settle());
		}
	gtk_window_set_default_size(GTK_WINDOW(layout->window), initial_window + 150, 829);
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_width(layout->window) > initial_window; }));
	ASSERT_NO_FATAL_FAILURE(settle());
	if (layout->bar)
		{
		EXPECT_EQ(gtk_widget_get_width(layout->bar), initial_info);
		}
	if (layout->bar_sort)
		{
		EXPECT_EQ(gtk_widget_get_width(layout->bar_sort), initial_sort);
		}
	if (GetParam() & 1)
		{
		layout_bar_toggle(layout);
		layout_bar_toggle(layout);
		ASSERT_NO_FATAL_FAILURE(settle());
		EXPECT_EQ(gtk_widget_get_width(layout->bar), initial_info);
		}
	if (GetParam() & 2)
		{
		layout_bar_sort_toggle(layout);
		layout_bar_sort_toggle(layout);
		ASSERT_NO_FATAL_FAILURE(settle());
		EXPECT_EQ(gtk_widget_get_width(layout->bar_sort), initial_sort);
		if (layout->bar)
			{
			EXPECT_EQ(gtk_widget_get_width(layout->bar), initial_info);
			}
		}
}

INSTANTIATE_TEST_SUITE_P(Configurations, SidebarRestart, testing::Values(1, 2, 3, 7, 11, 15));

TEST_F(PartialLayoutConfig, SortManagerDividerRespondsToPointerDrag)
{
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (!xdotool || !g_getenv("DISPLAY")) GTEST_SKIP() << "Requires xdotool and X11";
	layout_bar_sort_toggle(layout);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
	gtk_window_set_title(GTK_WINDOW(layout->window), "Geeqie Sort Manager divider test");
	gdk_display_flush(gtk_widget_get_display(layout->window));
	graphene_rect_t start{};
	graphene_rect_t end{};
	ASSERT_TRUE(gtk_widget_compute_bounds(layout->utility_paned, layout->window, &start));
	ASSERT_TRUE(gtk_widget_compute_bounds(layout->bar_sort, layout->window, &end));
	const int x = (start.origin.x + start.size.width + end.origin.x) / 2;
	const int y = start.origin.y + (start.size.height / 2);
	g_autofree gchar *from_x = g_strdup_printf("%d", x);
	g_autofree gchar *to_x = g_strdup_printf("%d", x - 70);
	g_autofree gchar *at_y = g_strdup_printf("%d", y);
	const int width_before = gtk_widget_get_width(layout->bar_sort);
	const gchar *args[] = {xdotool, "search", "--name", "^Geeqie Sort Manager divider test$",
	                       "windowfocus", "--sync", "mousemove", "--window", "%1", from_x, at_y,
	                       "mousedown", "1", "mousemove", "--window", "%1", to_x, at_y, "mouseup", "1", nullptr};
	gint status = 0;
	ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
	                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
	ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled() && gtk_widget_get_width(layout->bar_sort) >= width_before + 40; }));
	EXPECT_GT(layout->options.sort_manager_width, width_before + 40);
}

TEST_F(PartialLayoutConfig, SortManagerWidthSurvivesLayoutRebuildAndReplacement)
{
	layout_bar_sort_toggle(layout);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
	gtk_paned_set_position(GTK_PANED(layout->sort_manager_paned), gtk_widget_get_width(layout->sort_manager_paned) - 350);
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled() && layout->options.sort_manager_width == 350; }));
	const int sidebar_width = gtk_widget_get_width(layout->bar_sort);
	layout_style_set(layout, 1, "123");
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
	EXPECT_EQ(gtk_widget_get_width(layout->bar_sort), sidebar_width);
	auto *replacement = bar_sort_new_default(layout);
	layout_bar_sort_set(layout, replacement);
	gtk_widget_set_visible(layout->bar_sort, TRUE);
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
	EXPECT_EQ(gtk_widget_get_width(layout->bar_sort), sidebar_width);
	EXPECT_EQ(layout->options.sort_manager_width, 350);
}

TEST_F(PartialLayoutConfig, NestedMenuNavigationPreservesShortcuts)
{
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (!xdotool || !g_getenv("DISPLAY") || g_getenv("WAYLAND_DISPLAY"))
		GTEST_SKIP() << "Requires xdotool and X11";

	options->hamburger_menu = FALSE;
	layout_free(layout);
	layout = nullptr;
	const gchar *names[] = {"home_path", "startup_path", nullptr};
	const gchar *values[] = {directory, "2", nullptr};
	layout = layout_new_from_config(names, values, FALSE);
	ASSERT_NE(layout, nullptr);
	gtk_window_set_title(GTK_WINDOW(layout->window), "Geeqie nested menu test"); // NOTRANSLATE: X11 test window identifier.
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->menu_bar); }));

	bool focused = false;
	const auto press = [&](const gchar *key)
		{
		gdk_display_flush(gtk_widget_get_display(layout->window));
		if (!focused)
			{
			const gchar *focus_args[] = {xdotool, "search", "--name", "^Geeqie nested menu test$", "windowfocus", "--sync",
			                             "mousemove", "10000", "10000", nullptr};
			if (!g_spawn_sync(nullptr, const_cast<gchar **>(focus_args), nullptr, G_SPAWN_DEFAULT,
			                  nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) return false;
			if (!wait_layout([&]() { return gtk_window_is_active(GTK_WINDOW(layout->window)); })) return false;
			image_grab_focus(layout->image);
			focused = true;
			}
		const gchar *args[] = {xdotool, "key", "--clearmodifiers", key, nullptr};
		gint status = 0;
		return g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
		                    nullptr, nullptr, nullptr, nullptr, &status, nullptr) &&
		       g_spawn_check_wait_status(status, nullptr);
		};
	const std::function<int(GtkWidget *)> mapped_menus = [&](GtkWidget *widget)
		{
		int count = GTK_IS_POPOVER_MENU(widget) && gtk_widget_get_mapped(widget) ? 1 : 0;
		for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
			count += mapped_menus(child);
		return count;
		};

	image_grab_focus(layout->image);
	const gboolean initial_thumbnails = layout->options.show_thumbnails;
	ASSERT_TRUE(press("t"));
	ASSERT_TRUE(wait_layout([&]() { return layout->options.show_thumbnails != initial_thumbnails; }));
	for (int repeat = 0; repeat < 2; ++repeat)
		{
		ASSERT_TRUE(press("alt+e"));
		ASSERT_TRUE(wait_layout([&]() { return mapped_menus(layout->menu_bar) == 1; }));
		if (repeat == 0)
			{
			ASSERT_TRUE(press("Right"));
			}
		else
			{
			auto *item = gtk_root_get_focus(GTK_ROOT(layout->window));
			ASSERT_NE(item, nullptr);
			const graphene_point_t center{gtk_widget_get_width(item) / 2.0f, gtk_widget_get_height(item) / 2.0f};
			graphene_point_t position{};
			ASSERT_TRUE(gtk_widget_compute_point(item, layout->window, &center, &position));
			g_autofree gchar *x = g_strdup_printf("%d", static_cast<int>(position.x));
			g_autofree gchar *y = g_strdup_printf("%d", static_cast<int>(position.y));
			const gchar *args[] = {xdotool, "search", "--name", "^Geeqie nested menu test$",
			                       "mousemove", "--window", "%1", x, y, nullptr};
			gint status = 0;
			ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
			                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
			ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
			}
		ASSERT_TRUE(wait_layout([&]() { return mapped_menus(layout->menu_bar) == 2; }));
		if (repeat != 0)
			{
			// Move off the item before testing keyboard navigation, so hover cannot reopen it.
			const gchar *args[] = {xdotool, "mousemove", "10000", "10000", nullptr};
			gint status = 0;
			ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
			                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
			ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
			}
		ASSERT_TRUE(press("Left"));
		ASSERT_TRUE(wait_layout([&]() { return mapped_menus(layout->menu_bar) == 1; })) << "Repeat: " << repeat << ", mapped menus: " << mapped_menus(layout->menu_bar);
		ASSERT_TRUE(press("Right"));
		ASSERT_TRUE(wait_layout([&]() { return mapped_menus(layout->menu_bar) == 2; })) << "Repeat: " << repeat << ", mapped menus: " << mapped_menus(layout->menu_bar) << ", focus: " << G_OBJECT_TYPE_NAME(gtk_root_get_focus(GTK_ROOT(layout->window)));
		ASSERT_TRUE(press("Escape"));
		ASSERT_TRUE(wait_layout([&]() { return mapped_menus(layout->menu_bar) == 0; }));
		const gboolean thumbnails = layout->options.show_thumbnails;
		ASSERT_TRUE(press("t"));
		EXPECT_TRUE(wait_layout([&]() { return layout->options.show_thumbnails != thumbnails; }));
		}

	g_autoptr(GMenu) leaf = g_menu_new();
	g_menu_append(leaf, "Thumbnails", "win.main-win-thumbnails"); // NOTRANSLATE: Test menu item.
	g_autoptr(GMenu) middle = g_menu_new();
	g_menu_append_submenu(middle, "More", G_MENU_MODEL(leaf)); // NOTRANSLATE: Test submenu.
	g_autoptr(GMenu) root = g_menu_new();
	g_menu_append_submenu(root, "Actions", G_MENU_MODEL(middle)); // NOTRANSLATE: Test submenu.
	for (int depth : {1, 2})
		{
		g_autoptr(GtkWidget) context = GTK_WIDGET(g_object_ref(popup_menu_at(root, layout->window, 40, 40)));
		ASSERT_TRUE(wait_layout([&]() { return mapped_menus(context) == 1; }));
		for (int level = 1; level <= depth; ++level)
			{
			ASSERT_TRUE(press("Right"));
			ASSERT_TRUE(wait_layout([&]() { return mapped_menus(context) == level + 1; }));
			}
		ASSERT_TRUE(press("Left"));
		ASSERT_TRUE(wait_layout([&]() { return mapped_menus(context) == depth; }));
		ASSERT_TRUE(press("Right"));
		ASSERT_TRUE(wait_layout([&]() { return mapped_menus(context) == depth + 1; }));
		ASSERT_TRUE(press("Escape"));
		ASSERT_TRUE(wait_layout([&]() { return mapped_menus(context) == 0; }));
		}

	for (int depth : {1, 2})
		{
		auto *menu = popover_box_new(layout->window, 40, 40);
		g_autoptr(GtkWidget) context = GTK_WIDGET(g_object_ref(g_object_get_data(G_OBJECT(menu), "gq-popover")));
		auto *submenu = popover_item_add_submenu(menu, "Actions"); // NOTRANSLATE: Test submenu.
		auto *deeper = popover_item_add_submenu(submenu, "More"); // NOTRANSLATE: Test submenu.
		popover_item_add(deeper, "Test item", nullptr, nullptr); // NOTRANSLATE: Test menu item.
		popover_box_popup(menu);
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(context); }));
		auto *child = gtk_widget_get_ancestor(submenu, GTK_TYPE_POPOVER);
		gtk_menu_button_popup(GTK_MENU_BUTTON(gtk_widget_get_parent(child)));
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(child); }));
		if (depth == 2)
			{
			auto *grandchild = gtk_widget_get_ancestor(deeper, GTK_TYPE_POPOVER);
			gtk_menu_button_popup(GTK_MENU_BUTTON(gtk_widget_get_parent(grandchild)));
			ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(grandchild); }));
			}
		ASSERT_TRUE(press("Escape"));
		ASSERT_TRUE(wait_layout([&]() { return !gtk_widget_get_mapped(context); }));
		}

}

TEST_F(PartialLayoutConfig, HamburgerMenuShortcutCanBeChangedAndDisabled)
{
	options->hamburger_menu = TRUE;
	layout_free(layout);
	layout = nullptr;
	const gchar *names[] = {"home_path", "startup_path", nullptr};
	const gchar *values[] = {directory, "2", nullptr};
	layout = layout_new_from_config(names, values, FALSE);
	ASSERT_NE(layout, nullptr);
	ShortcutOverride binding("win.main-win-hamburger-menu");
	for (bool floating : {false, true, false})
		{
		layout_tools_float_set(layout, floating, FALSE);
		auto *window = floating ? layout->tools : layout->window;
		gtk_window_present(GTK_WINDOW(window));
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->hamburger_menu_button); }));
		auto *keys = g_object_get_data(G_OBJECT(window), "hamburger-menu-key-controller");
		ASSERT_NE(keys, nullptr);
		auto *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(layout->hamburger_menu_button));
		const auto key = [&](guint value)
			{
			gboolean handled = FALSE;
			g_signal_emit_by_name(keys, "key-pressed", value, 0, GDK_NO_MODIFIER_MASK, &handled);
			return handled;
			};
		binding.set("F9;z");
		reload_registered_accels(app, get_keyfile_merged());
		EXPECT_FALSE(key(GDK_KEY_F10));
		EXPECT_FALSE(gtk_widget_get_visible(GTK_WIDGET(popover)));
		EXPECT_TRUE(key(GDK_KEY_F9));
		EXPECT_TRUE(gtk_widget_get_visible(GTK_WIDGET(popover)));
		EXPECT_TRUE(key(GDK_KEY_z));
		EXPECT_FALSE(gtk_widget_get_visible(GTK_WIDGET(popover)));
		if (!floating)
			{
			binding.set("Right"); // NOTRANSLATE: Accelerator name.
			image_grab_focus(layout->image);
			EXPECT_FALSE(key(GDK_KEY_Right));
			EXPECT_FALSE(gtk_widget_get_visible(GTK_WIDGET(popover)));
			}
		binding.set("");
		reload_registered_accels(app, get_keyfile_merged());
		EXPECT_FALSE(key(GDK_KEY_F9));
		EXPECT_FALSE(key(GDK_KEY_F10));
		EXPECT_FALSE(gtk_widget_get_visible(GTK_WIDGET(popover)));
		}
}

TEST_F(PartialLayoutConfig, UnavailableShortcutsDisplayLastWithoutChangingSavedOrder)
{
	constexpr const char *key = "test_grouped_shortcuts";
	struct Cleanup
	{
		const char *key;
		const char *directory;
		~Cleanup()
			{
			history_list_free_key(key);
			for (const char *name : {"first", "second", "missing"})
				{
				g_autofree gchar *path = g_build_filename(directory, name, nullptr);
				g_rmdir(path);
				}
			}
	} cleanup{key, directory};
	history_list_free_key(key);
	g_autofree gchar *first = g_build_filename(directory, "first", nullptr);
	g_autofree gchar *second = g_build_filename(directory, "second", nullptr);
	g_autofree gchar *missing = g_build_filename(directory, "missing", nullptr);
	g_autofree gchar *absent = g_build_filename(directory, "absent", nullptr);
	ASSERT_EQ(g_mkdir(first, 0700), 0);
	ASSERT_EQ(g_mkdir(second, 0700), 0);
	for (const char *path : {first, missing, second, absent})
		{
		const auto text = std::string(path) + "[path]" + path;
		history_list_add_to_key(key, text.c_str(), 0);
		}
	const auto saved = *history_list_find_by_key(key);
	auto *window = gtk_application_window_new(app);
	struct Destroy { GtkWidget *window; ~Destroy() { gtk_window_destroy(GTK_WINDOW(window)); } } destroy{window};
	auto *bookmarks = bookmark_list_new(key, nullptr);
	bookmark_list_set_check_availability(bookmarks, TRUE);
	bookmark_list_set_unavailable_last(bookmarks, true);
	gtk_window_set_child(GTK_WINDOW(window), bookmarks);
	const auto buttons = bookmark_buttons(bookmarks);
	ASSERT_EQ(buttons.size(), 4U);
	auto *first_button = buttons[0];
	auto *missing_button = buttons[1];
	auto *second_button = buttons[2];
	for (auto *button : buttons)
		gtk_widget_set_size_request(button, -1, 100);
	gtk_window_set_default_size(GTK_WINDOW(window), 320, 180);
	gtk_window_present(GTK_WINDOW(window));
	ASSERT_TRUE(wait_layout([&]()
		{
		return g_strcmp0(bookmark_list_get_path_at_index(bookmarks, 1), second) == 0 &&
		       g_strcmp0(bookmark_list_get_path_at_index(bookmarks, 3), absent) == 0 &&
		       g_object_get_data(G_OBJECT(missing_button), "destination-unavailable");
		}));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), first);
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 2), missing);
	EXPECT_EQ(*history_list_find_by_key(key), saved);
	ASSERT_TRUE(gtk_widget_grab_focus(second_button));
	ASSERT_TRUE(gtk_widget_activate_action(second_button, "bookmark.move-up", nullptr));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), second);
	EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(window)), second_button);
	// Moving the last available item down must not cross into the unavailable group.
	ASSERT_TRUE(gtk_widget_grab_focus(first_button));
	ASSERT_TRUE(gtk_widget_activate_action(first_button, "bookmark.move-down", nullptr));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 1), first);
	const auto moved = *history_list_find_by_key(key);
	auto *scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(bookmarks));
	ASSERT_TRUE(wait_layout([&]() { return gtk_adjustment_get_upper(scroll) > gtk_adjustment_get_page_size(scroll) + 35; }));
	gtk_adjustment_set_value(scroll, 35);
	ASSERT_EQ(g_mkdir(missing, 0700), 0);
	bookmark_list_refresh_availability(bookmarks);
	ASSERT_TRUE(wait_layout([&]()
		{
		return g_strcmp0(bookmark_list_get_path_at_index(bookmarks, 1), missing) == 0;
		}));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), second);
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 2), first);
	EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(window)), first_button);
	EXPECT_DOUBLE_EQ(gtk_adjustment_get_value(scroll), 35);
	EXPECT_EQ(*history_list_find_by_key(key), moved);
}

TEST_F(PartialLayoutConfig, BookmarkReorderingShortcutsFollowFocusAndConfiguration)
{
	const gchar *key = "test_configurable_bookmark_shortcuts";
	history_list_free_key(key);
	history_list_add_to_key(key, "Seed[path]/tmp/seed", 0); // NOTRANSLATE: Test history entry.
	auto *window = gtk_application_window_new(app);
	struct DestroyWindow { GtkWidget *window; ~DestroyWindow() { gtk_window_destroy(GTK_WINDOW(window)); } } destroy{window};
	auto *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_window_set_child(GTK_WINDOW(window), box);
	int activations = 0;
	auto *bookmarks = bookmark_list_new(key, [&](const gchar *) { ++activations; });
	bookmark_list_set_no_defaults(bookmarks, TRUE);
	history_list_free_key(key);
	bookmark_list_add(bookmarks, "First", "/tmp/first"); // NOTRANSLATE: Test bookmark label and path.
	bookmark_list_add(bookmarks, "Second", "/tmp/second"); // NOTRANSLATE: Test bookmark label and path.
	bookmark_list_add(bookmarks, "Third", "/tmp/third"); // NOTRANSLATE: Test bookmark label and path.
	gtk_box_append(GTK_BOX(box), bookmarks);
	auto *other = gtk_button_new();
	gtk_box_append(GTK_BOX(box), other);
	gtk_window_present(GTK_WINDOW(window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(bookmarks) && gtk_window_is_active(GTK_WINDOW(window)); }));
	const auto buttons = bookmark_buttons(bookmarks);
	ASSERT_EQ(buttons.size(), 3U);
	auto *second = buttons[1];
	ASSERT_TRUE(gtk_widget_grab_focus(second));
	auto *keys = context_controller(second, "bookmark-shortcuts");
	ASSERT_NE(keys, nullptr);
	const auto press = [&](guint value, GdkModifierType mods = GDK_SHIFT_MASK)
		{
		gboolean handled = FALSE;
		g_signal_emit_by_name(keys, "key-pressed", value, 0, mods, &handled);
		return handled;
		};
	EXPECT_TRUE(press(GDK_KEY_Up));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), "/tmp/second");
	EXPECT_TRUE(press(GDK_KEY_Up));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), "/tmp/second");
	EXPECT_TRUE(press(GDK_KEY_Down));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 1), "/tmp/second");
	EXPECT_EQ(gtk_root_get_focus(GTK_ROOT(window)), second);
	EXPECT_EQ(activations, 0);

	int global_activations = 0;
	g_autoptr(GSimpleAction) global = g_simple_action_new("test-bookmark-global", nullptr);
	g_signal_connect(global, "activate", G_CALLBACK(+[](GSimpleAction *, GVariant *, gpointer data)
		{
		++*static_cast<int *>(data);
		}), &global_activations);
	g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(global));
	g_auto(GStrv) global_keys = g_strsplit("<Control>o;z", ";", -1);
	register_accels_for_action(app, "app.test-bookmark-global", global_keys);
	struct RemoveGlobal
	{
		GtkApplication *app;
		~RemoveGlobal()
			{
			gchar *empty[] = {nullptr};
			register_accels_for_action(app, "app.test-bookmark-global", empty);
			g_action_map_remove_action(G_ACTION_MAP(app), "test-bookmark-global");
			}
	} remove_global{app};
	ShortcutOverride binding("bookmark.move-up");
	binding.set("<Control>o;z");
	// Refresh focus to apply the new reservation of the competing application shortcut.
	ASSERT_TRUE(gtk_widget_grab_focus(other));
	ASSERT_TRUE(gtk_widget_grab_focus(second));
	EXPECT_TRUE(focused_context_shortcut_matches(window, GDK_KEY_o, GDK_CONTROL_MASK));
	g_auto(GStrv) reserved = gtk_application_get_accels_for_action(app, "app.test-bookmark-global");
	EXPECT_EQ(reserved[0], nullptr);
	EXPECT_FALSE(press(GDK_KEY_Up));
	EXPECT_TRUE(press(GDK_KEY_o, GDK_CONTROL_MASK));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), "/tmp/second");
	EXPECT_TRUE(press(GDK_KEY_Down));

	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (xdotool && g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY"))
		{
		gtk_window_set_title(GTK_WINDOW(window), "Geeqie bookmark shortcut test"); // NOTRANSLATE: X11 test window identifier.
		gdk_display_flush(gtk_widget_get_display(window));
		const gchar *args[] = {xdotool, "search", "--name", "^Geeqie bookmark shortcut test$", "windowfocus", "--sync",
		                       "key", "--clearmodifiers", "z", nullptr};
		gint status;
		ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
		                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
		ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
		EXPECT_TRUE(wait_layout([&]() { return g_strcmp0(bookmark_list_get_path_at_index(bookmarks, 0), "/tmp/second") == 0; }));
		EXPECT_TRUE(press(GDK_KEY_Down));
		}
	binding.set("");
	EXPECT_FALSE(press(GDK_KEY_z, GDK_NO_MODIFIER_MASK));
	EXPECT_FALSE(press(GDK_KEY_Up));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 1), "/tmp/second");
	binding.set("z");
	bookmark_list_set_editable(bookmarks, FALSE);
	press(GDK_KEY_z, GDK_NO_MODIFIER_MASK);
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 1), "/tmp/second");
	bookmark_list_set_editable(bookmarks, TRUE);
	ASSERT_TRUE(gtk_widget_grab_focus(other));
	EXPECT_FALSE(press(GDK_KEY_z, GDK_NO_MODIFIER_MASK));
	EXPECT_FALSE(focused_context_shortcut_matches(window, GDK_KEY_z, GDK_NO_MODIFIER_MASK));
	g_auto(GStrv) restored = gtk_application_get_accels_for_action(app, "app.test-bookmark-global");
	ASSERT_NE(restored[0], nullptr);
	EXPECT_EQ(activations, 0);
	EXPECT_EQ(global_activations, 0);
	history_list_free_key(key);
}

TEST_F(PartialLayoutConfig, HamburgerMenuFollowsFloatingToolsAndReturnsWhenHiddenOrDocked)
{
	options->hamburger_menu = TRUE;
	for (bool expand : {false, true})
		{
		options->expand_menu_toolbar = expand;
		layout_free(layout);
		layout = nullptr;
		const gchar *names[] = {"home_path", "startup_path", nullptr};
		const gchar *values[] = {directory, "2", nullptr};
		layout = layout_new_from_config(names, values, FALSE);
		ASSERT_NE(layout, nullptr);
		EXPECT_EQ(gtk_widget_get_root(layout->hamburger_menu_button), GTK_ROOT(layout->window));
		for (int repeat = 0; repeat < 3; ++repeat)
			{
			layout_tools_float_set(layout, TRUE, FALSE);
			ASSERT_NE(layout->tools, nullptr);
			EXPECT_EQ(gtk_widget_get_root(layout->hamburger_menu_button), GTK_ROOT(layout->tools));
			g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(layout->tools);
			guint menu_controllers = 0;
			for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
				{
				g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
				if (controller == g_object_get_data(G_OBJECT(layout->tools), "hamburger-menu-key-controller"))
					++menu_controllers;
				}
			EXPECT_EQ(menu_controllers, 1U);
			const auto deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
			while (!gtk_widget_get_mapped(layout->hamburger_menu_button) && g_get_monotonic_time() < deadline)
				{
				while (g_main_context_iteration(nullptr, FALSE)) {}
				g_usleep(1000);
				}
			ASSERT_TRUE(gtk_widget_get_mapped(layout->hamburger_menu_button));
			auto *keys = g_object_get_data(G_OBJECT(layout->tools), "hamburger-menu-key-controller");
			auto *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(layout->hamburger_menu_button));
			gboolean handled = FALSE;
			g_signal_emit_by_name(keys, "key-pressed", GDK_KEY_F10, 0, static_cast<GdkModifierType>(0), &handled);
			EXPECT_TRUE(handled);
			EXPECT_TRUE(gtk_widget_get_visible(GTK_WIDGET(popover)));
			g_signal_emit_by_name(keys, "key-pressed", GDK_KEY_F10, 0, static_cast<GdkModifierType>(0), &handled);
			EXPECT_TRUE(handled);
			EXPECT_FALSE(gtk_widget_get_visible(GTK_WIDGET(popover)));
			layout_image_full_screen_start(layout);
			EXPECT_EQ(gtk_widget_get_root(layout->hamburger_menu_button), GTK_ROOT(layout->tools));
			layout_image_full_screen_stop(layout);
			EXPECT_EQ(gtk_widget_get_root(layout->hamburger_menu_button), GTK_ROOT(layout->tools));
			layout_tools_hide_toggle(layout);
			EXPECT_EQ(gtk_widget_get_root(layout->hamburger_menu_button), GTK_ROOT(layout->window));
			layout_tools_hide_toggle(layout);
			EXPECT_EQ(gtk_widget_get_root(layout->hamburger_menu_button), GTK_ROOT(layout->tools));
			layout_tools_float_set(layout, FALSE, FALSE);
			EXPECT_EQ(gtk_widget_get_root(layout->hamburger_menu_button), GTK_ROOT(layout->window));
			EXPECT_EQ(layout->tools, nullptr);
			}
		}
}

class ShortcutUpgradePreferences : public PartialLayoutConfig
{
protected:
	void SetUp() override
	{
		PartialLayoutConfig::SetUp();
		if (HasFatalFailure() || IsSkipped()) return;
		path = std::string(directory) + "/accels.ini";
		old_path = std::string(directory) + "/accels";
	}

	void TearDown() override
	{
		if (dialog) gtk_window_destroy(GTK_WINDOW(dialog));
		if (!path.empty())
			{
			g_unlink(path.c_str());
			g_unlink((path + "~").c_str());
			g_unlink(old_path.c_str());
			}
		PartialLayoutConfig::TearDown();
	}

	void open()
	{
		if (!g_file_test(old_path.c_str(), G_FILE_TEST_EXISTS))
			{
			ASSERT_TRUE(g_file_set_contents(old_path.c_str(), saved_legacy, -1, nullptr));
			}
		ASSERT_TRUE(shortcut_upgrade_needed(path.c_str()));
		completed = false;
		accepted = false;
		dialog = shortcut_upgrade_dialog_new(GTK_WINDOW(layout->window), path.c_str(), "Upgrade information",
		                                    +[](bool accepted, gpointer data)
			{
			auto *self = static_cast<ShortcutUpgradePreferences *>(data);
			self->completed = true;
			self->accepted = accepted;
			self->dialog = nullptr;
			}, this);
		gtk_window_present(GTK_WINDOW(dialog));
		ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(dialog); }));
	}

	GtkWidget *choice(bool legacy)
	{
		return find_widget(dialog, GTK_TYPE_CHECK_BUTTON, legacy ? _("Maintain my v2.x shortcuts") : _("Use GNOME HIG shortcuts"));
	}

	void choose_and_continue(bool legacy)
	{
		auto *option = choice(legacy);
		ASSERT_NE(option, nullptr);
		gtk_check_button_set_active(GTK_CHECK_BUTTON(option), TRUE);
		auto *button = find_widget(dialog, GTK_TYPE_BUTTON, _("Continue"));
		ASSERT_NE(button, nullptr);
		ASSERT_TRUE(gtk_widget_get_sensitive(button));
		g_signal_emit_by_name(button, "clicked");
	}

	const gchar *saved_legacy = "(gtk_accel_path \"<Actions>/MenuActions/Preferences\" \"F8\")";
	std::string path;
	std::string old_path;
	GtkWidget *dialog = nullptr;
	bool completed = false;
	bool accepted = false;
};

TEST_F(ShortcutUpgradePreferences, PromptOnlyForAnUnconvertedUpgrade)
{
	EXPECT_FALSE(shortcut_upgrade_needed(path.c_str()));
	ASSERT_TRUE(g_file_set_contents(old_path.c_str(), saved_legacy, -1, nullptr));
	EXPECT_TRUE(shortcut_upgrade_needed(path.c_str()));
	ASSERT_TRUE(g_file_set_contents(path.c_str(), "", 0, nullptr));
	EXPECT_FALSE(shortcut_upgrade_needed(path.c_str()));
}

TEST_F(ShortcutUpgradePreferences, NeitherChoiceIsSelectedAndCancelDoesNotSave)
{
	open();
	ASSERT_NE(dialog, nullptr);
	ASSERT_NE(choice(true), nullptr);
	ASSERT_NE(choice(false), nullptr);
	EXPECT_FALSE(gtk_check_button_get_active(GTK_CHECK_BUTTON(choice(true))));
	EXPECT_FALSE(gtk_check_button_get_active(GTK_CHECK_BUTTON(choice(false))));
	EXPECT_EQ(gtk_window_get_default_widget(GTK_WINDOW(dialog)), nullptr);
	auto *button = find_widget(dialog, GTK_TYPE_BUTTON, _("Continue"));
	ASSERT_NE(button, nullptr);
	EXPECT_FALSE(gtk_widget_get_sensitive(button));
	g_signal_emit_by_name(button, "clicked");
	EXPECT_FALSE(completed);
	EXPECT_FALSE(g_file_test(path.c_str(), G_FILE_TEST_EXISTS));
	auto *cancel = find_widget(dialog, GTK_TYPE_BUTTON, _("Cancel"));
	ASSERT_NE(cancel, nullptr);
	g_signal_emit_by_name(cancel, "clicked");
	EXPECT_TRUE(completed);
	EXPECT_FALSE(accepted);
	EXPECT_TRUE(shortcut_upgrade_needed(path.c_str()));
	open();
	ASSERT_NE(dialog, nullptr);
	gtk_window_close(GTK_WINDOW(dialog));
	EXPECT_TRUE(completed);
	EXPECT_FALSE(accepted);
	EXPECT_TRUE(shortcut_upgrade_needed(path.c_str()));
}

TEST_F(ShortcutUpgradePreferences, LegacyChoicePreservesSavedCustomizations)
{
	open();
	ASSERT_NE(dialog, nullptr);
	choose_and_continue(true);
	EXPECT_TRUE(completed);
	EXPECT_TRUE(accepted);
	EXPECT_FALSE(shortcut_upgrade_needed(path.c_str()));
	g_autoptr(GKeyFile) shortcuts = g_key_file_new();
	ASSERT_TRUE(g_key_file_load_from_file(shortcuts, path.c_str(), G_KEY_FILE_NONE, nullptr));
	g_auto(GStrv) preferences = g_key_file_get_string_list(shortcuts, "app.preferences", "accels", nullptr, nullptr);
	ASSERT_NE(preferences, nullptr);
	EXPECT_TRUE(g_strv_contains(preferences, "F8"));
	g_autofree gchar *modern = g_key_file_get_string(shortcuts, "app.open-file", "accels", nullptr);
	EXPECT_STREQ(modern, "");
	g_autofree gchar *original = nullptr;
	ASSERT_TRUE(g_file_get_contents(old_path.c_str(), &original, nullptr, nullptr));
	EXPECT_STREQ(original, saved_legacy);
}

TEST_F(ShortcutUpgradePreferences, HigChoiceUsesCurrentDefaultsWithoutOldOverrides)
{
	open();
	ASSERT_NE(dialog, nullptr);
	choose_and_continue(false);
	EXPECT_TRUE(completed);
	EXPECT_TRUE(accepted);
	EXPECT_FALSE(shortcut_upgrade_needed(path.c_str()));
	g_autofree gchar *contents = nullptr;
	gsize length = 1;
	ASSERT_TRUE(g_file_get_contents(path.c_str(), &contents, &length, nullptr));
	EXPECT_EQ(length, 0U);
}

TEST_F(ShortcutUpgradePreferences, ConversionFailureAllowsAnExplicitAlternativeChoice)
{
	ASSERT_TRUE(g_file_set_contents(old_path.c_str(), "(gtk_accel_path broken)", -1, nullptr));
	open();
	ASSERT_NE(dialog, nullptr);
	choose_and_continue(true);
	EXPECT_FALSE(completed);
	EXPECT_FALSE(g_file_test(path.c_str(), G_FILE_TEST_EXISTS));
	g_autofree gchar *message = g_strdup_printf(_("Invalid shortcut entry on line %u"), 1U);
	auto *error = find_widget(dialog, GTK_TYPE_LABEL, message);
	ASSERT_NE(error, nullptr);
	EXPECT_TRUE(gtk_widget_get_visible(error));
	choose_and_continue(false);
	EXPECT_TRUE(completed);
	EXPECT_TRUE(accepted);
	EXPECT_FALSE(shortcut_upgrade_needed(path.c_str()));
}

class LegacyShortcutPreferences : public PartialLayoutConfig
{
protected:
	void TearDown() override
	{
		if (get_config_window()) gtk_window_close(GTK_WINDOW(get_config_window()));
		while (g_main_context_iteration(nullptr, FALSE)) {}
		if (changed)
			{
			g_unlink(path.c_str());
			g_unlink((path + "~").c_str());
			g_unlink(legacy_path.c_str());
			for (const auto &file : original_files)
				EXPECT_TRUE(g_file_set_contents(file.first.c_str(), file.second.c_str(), file.second.size(), nullptr));
			accel_map_load_merged();
			reload_registered_accels(app, get_keyfile_merged());
			}
		PartialLayoutConfig::TearDown();
	}
	std::string path;
	std::string legacy_path;
	std::map<std::string, std::string> original_files;
	bool changed = false;
};

TEST_F(LegacyShortcutPreferences, ConfirmationAppliesBindingsImmediately)
{
	g_autofree gchar *filename = accels_ini_filename();
	path = filename;
	g_autofree gchar *old_path = g_build_filename(get_rc_dir(), "accels", nullptr);
	legacy_path = old_path;
	for (const auto &file : {path, path + "~", legacy_path})
		{
		if (!g_file_test(file.c_str(), G_FILE_TEST_EXISTS)) continue;
		g_autofree gchar *contents = nullptr;
		gsize length = 0;
		ASSERT_TRUE(g_file_get_contents(file.c_str(), &contents, &length, nullptr));
		original_files.emplace(file, std::string(contents, length));
		}
	ASSERT_EQ(g_mkdir_with_parents(get_rc_dir(), 0700), 0);
	changed = true;
	const gchar *custom = "[app.preferences]\naccels=F12\n";
	ASSERT_TRUE(g_file_set_contents(path.c_str(), custom, -1, nullptr));
	ASSERT_TRUE(g_file_set_contents(legacy_path.c_str(), "(gtk_accel_path \"<Actions>/MenuActions/ZoomIn\" \"F8\")", -1, nullptr));
	show_config_window(layout);
	auto *button = find_widget(get_config_window(), GTK_TYPE_BUTTON, _("Restore v2.x shortcuts…"));
	ASSERT_NE(button, nullptr);
	auto confirmation = []() -> GtkWindow *
		{
		auto *windows = gtk_window_get_toplevels();
		for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
			{
			g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
			if (find_widget(GTK_WIDGET(window), GTK_TYPE_LABEL, _("Replace keyboard shortcuts?"))) return window;
			}
		return nullptr;
		};
	g_signal_emit_by_name(button, "clicked");
	auto *dialog = confirmation();
	ASSERT_NE(dialog, nullptr);
	gtk_window_close(dialog);
	g_autofree gchar *unchanged = nullptr;
	ASSERT_TRUE(g_file_get_contents(path.c_str(), &unchanged, nullptr, nullptr));
	EXPECT_STREQ(unchanged, custom);
	g_signal_emit_by_name(button, "clicked");
	dialog = confirmation();
	ASSERT_NE(dialog, nullptr);
	auto *replace = find_widget(GTK_WIDGET(dialog), GTK_TYPE_BUTTON, _("Replace"));
	ASSERT_NE(replace, nullptr);
	g_signal_emit_by_name(replace, "clicked");
	ASSERT_TRUE(wait_layout([&]()
		{
		g_auto(GStrv) accels = gtk_application_get_accels_for_action(app, "win.main-win-zoom-in");
		return g_strv_contains(accels, "F8");
		}));
	EXPECT_TRUE(g_file_test(path.c_str(), G_FILE_TEST_EXISTS));
	g_signal_emit_by_name(find_widget(get_config_window(), GTK_TYPE_BUTTON, _("Cancel")), "clicked");
	g_autofree gchar *zoom = g_key_file_get_string(get_keyfile_merged(), "win.main-win-zoom-in", "accels", nullptr);
	EXPECT_NE(g_strstr_len(zoom, -1, "F8"), nullptr);
}

GtkWidget *find_scheme_dropdown(GtkWidget *widget)
{
	if (GTK_IS_DROP_DOWN(widget))
		{
		auto *model = gtk_drop_down_get_model(GTK_DROP_DOWN(widget));
		if (GTK_IS_STRING_LIST(model) && g_list_model_get_n_items(model) == 3 &&
		    g_strcmp0(gtk_string_list_get_string(GTK_STRING_LIST(model), 0), _("Follow desktop")) == 0) return widget;
		return nullptr;
		}
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		if (auto *found = find_scheme_dropdown(child)) return found;
	return nullptr;
}

class ColorSchemePreferences : public PartialLayoutConfig
{
protected:
	void SetUp() override
	{
		PartialLayoutConfig::SetUp();
		if (HasFatalFailure() || IsSkipped()) return;
		config_path = g_build_filename(get_rc_dir(), RC_FILE_NAME, nullptr);
		if (g_file_test(config_path, G_FILE_TEST_EXISTS)) GTEST_SKIP() << "Requires an unused configuration file";
		saved_scheme = options->color_scheme;
		saved_custom = options->image.use_custom_border_color;
		saved_border = options->image.border_color;
		changed = true;
		options->color_scheme = COLOR_SCHEME_LIGHT;
		color_scheme_init();
		gtk_window_present(GTK_WINDOW(layout->window));
	}

	void TearDown() override
	{
		if (get_config_window()) gtk_window_close(GTK_WINDOW(get_config_window()));
		if (changed)
			{
			color_scheme_shutdown();
			options->color_scheme = saved_scheme;
			options->image.use_custom_border_color = saved_custom;
			options->image.border_color = saved_border;
			g_unlink(config_path);
			}
		g_free(config_path);
		PartialLayoutConfig::TearDown();
	}

	static void settle()
	{
		const gint64 deadline = g_get_monotonic_time() + (100 * G_TIME_SPAN_MILLISECOND);
		while (g_get_monotonic_time() < deadline)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
	}

	ColorScheme saved_scheme = COLOR_SCHEME_SYSTEM;
	gboolean saved_custom = FALSE;
	GdkRGBA saved_border{};
	gchar *config_path = nullptr;
	bool changed = false;
};

TEST_F(ColorSchemePreferences, WindowRestorationControlsPreserveHiddenSettingsAndPendingChoices)
{
	struct RestoreOptions
	{
		gboolean positions = options->save_window_positions;
		gboolean workspace = options->save_window_workspace;
		gboolean monitor = options->save_window_monitor;
		gboolean fullscreen = options->save_window_fullscreen;
		gboolean dialogs = options->save_dialog_window_positions;
		gboolean tools = options->tools_restore_state;
		~RestoreOptions()
		{
			options->save_window_positions = positions;
			options->save_window_workspace = workspace;
			options->save_window_monitor = monitor;
			options->save_window_fullscreen = fullscreen;
			options->save_dialog_window_positions = dialogs;
			options->tools_restore_state = tools;
		}
	} restore_options;
	options->save_window_positions = FALSE;
	options->save_window_workspace = TRUE;
	options->save_window_monitor = TRUE;
	options->save_window_fullscreen = TRUE;
	options->save_dialog_window_positions = TRUE;
	options->tools_restore_state = FALSE;
	const bool x11 = g_strcmp0(G_OBJECT_TYPE_NAME(gdk_display_get_default()), "GdkX11Display") == 0;
	for (const bool apply : {false, true})
		{
		show_config_window(layout);
		auto *dialog = get_config_window();
		auto *session = find_widget(dialog, GTK_TYPE_CHECK_BUTTON, _("Restore previous windows and layout"));
		auto *fullscreen = find_widget(dialog, GTK_TYPE_CHECK_BUTTON, _("Restore main-window fullscreen state"));
		auto *workspace = find_widget(dialog, GTK_TYPE_CHECK_BUTTON, _("Remember window workspace"));
		auto *monitor = find_widget(dialog, GTK_TYPE_CHECK_BUTTON, _("Remember window monitor"));
		auto *dialogs = find_widget(dialog, GTK_TYPE_CHECK_BUTTON, _("Remember dialog sizes"));
		ASSERT_NE(session, nullptr);
		ASSERT_NE(fullscreen, nullptr);
		ASSERT_NE(dialogs, nullptr);
		EXPECT_EQ(workspace != nullptr, x11);
		EXPECT_EQ(monitor != nullptr, window_position_supported());
		EXPECT_FALSE(gtk_widget_get_sensitive(fullscreen));
		if (workspace)
			{
			EXPECT_FALSE(gtk_widget_get_sensitive(workspace));
			}
		if (monitor)
			{
			EXPECT_FALSE(gtk_widget_get_sensitive(monitor));
			}
		EXPECT_TRUE(gtk_widget_get_sensitive(dialogs));
		gtk_check_button_set_active(GTK_CHECK_BUTTON(session), TRUE);
		EXPECT_TRUE(gtk_widget_get_sensitive(fullscreen));
		if (workspace)
			{
			EXPECT_TRUE(gtk_widget_get_sensitive(workspace));
			}
		if (monitor)
			{
			EXPECT_TRUE(gtk_widget_get_sensitive(monitor));
			}
		gtk_check_button_set_active(GTK_CHECK_BUTTON(fullscreen), FALSE);
		EXPECT_FALSE(options->save_window_positions);
		EXPECT_TRUE(options->save_window_fullscreen);
		auto *button = find_widget(dialog, GTK_TYPE_BUTTON, apply ? "OK" : _("Cancel")); // NOTRANSLATE: Existing OK button label under the test locale.
		ASSERT_NE(button, nullptr);
		g_signal_emit_by_name(button, "clicked");
		EXPECT_EQ(get_config_window(), nullptr);
		EXPECT_EQ(options->save_window_positions, apply);
		EXPECT_EQ(options->save_window_fullscreen, !apply);
		EXPECT_TRUE(options->save_window_workspace);
		EXPECT_TRUE(options->save_window_monitor);
		EXPECT_TRUE(options->save_dialog_window_positions);
		EXPECT_FALSE(options->tools_restore_state);
		}
	g_autofree gchar *contents = nullptr;
	ASSERT_TRUE(g_file_get_contents(config_path, &contents, nullptr, nullptr));
	EXPECT_NE(std::string(contents).find("tools_restore_state = \"false\""), std::string::npos);
}

TEST_F(ColorSchemePreferences, DateFormatPreviewCancelAndSave)
{
	struct RestoreFormat
	{
		gchar *format = g_strdup(options->date_time_format);
		~RestoreFormat() { g_free(options->date_time_format); options->date_time_format = format; }
	} restore;
	g_free(options->date_time_format);
	options->date_time_format = g_strdup("");
	const auto find_entry = [](GtkWidget *root)
		{
		std::function<GtkWidget *(GtkWidget *)> visit = [&](GtkWidget *widget) -> GtkWidget *
			{
			if (GTK_IS_ENTRY(widget) && g_strcmp0(gtk_entry_get_placeholder_text(GTK_ENTRY(widget)), _("Locale default")) == 0) return widget;
			for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
				if (auto *found = visit(child)) return found;
			return nullptr;
			};
		return visit(root);
		};
	show_config_window(layout);
	auto *dialog = get_config_window();
	auto *entry = find_entry(dialog);
	ASSERT_NE(entry, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "%Q");
	EXPECT_TRUE(gtk_widget_has_css_class(entry, "error"));
	EXPECT_NE(find_widget(dialog, GTK_TYPE_LABEL, _("Invalid date and time format")), nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "Preview ✓ %Y"); // NOTRANSLATE: Test format and preview prefix.
	EXPECT_FALSE(gtk_widget_has_css_class(entry, "error"));
	g_autofree gchar *preview = date_time_format(time(nullptr), "Preview ✓ %Y"); // NOTRANSLATE: Test format and preview prefix.
	EXPECT_NE(find_widget(dialog, GTK_TYPE_LABEL, preview), nullptr);
	auto *cancel = find_widget(dialog, GTK_TYPE_BUTTON, _("Cancel"));
	ASSERT_NE(cancel, nullptr);
	g_signal_emit_by_name(cancel, "clicked");
	EXPECT_STREQ(options->date_time_format, "");
	show_config_window(layout);
	dialog = get_config_window();
	entry = find_entry(dialog);
	ASSERT_NE(entry, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "%Y-%m-%d %H:%M:%S");
	auto *ok = find_widget(dialog, GTK_TYPE_BUTTON, "OK"); // NOTRANSLATE: Existing button label under the test locale.
	ASSERT_NE(ok, nullptr);
	g_signal_emit_by_name(ok, "clicked");
	EXPECT_EQ(get_config_window(), nullptr);
	EXPECT_STREQ(options->date_time_format, "%Y-%m-%d %H:%M:%S");
	g_autofree gchar *contents = nullptr;
	ASSERT_TRUE(g_file_get_contents(config_path, &contents, nullptr, nullptr));
	EXPECT_NE(std::string(contents).find("date_time_format = \"%Y-%m-%d %H:%M:%S\""), std::string::npos);
}

TEST_F(ColorSchemePreferences, CancelDiscardsThePendingChoice)
{
	show_config_window(layout);
	auto *dialog = get_config_window();
	auto *dropdown = find_scheme_dropdown(dialog);
	ASSERT_NE(dropdown, nullptr);
	EXPECT_EQ(gtk_drop_down_get_selected(GTK_DROP_DOWN(dropdown)), COLOR_SCHEME_LIGHT);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(dropdown), COLOR_SCHEME_DARK);
	EXPECT_EQ(options->color_scheme, COLOR_SCHEME_LIGHT);
	auto *cancel = find_widget(dialog, GTK_TYPE_BUTTON, _("Cancel"));
	ASSERT_NE(cancel, nullptr);
	g_signal_emit_by_name(cancel, "clicked");
	EXPECT_EQ(get_config_window(), nullptr);
	EXPECT_EQ(options->color_scheme, COLOR_SCHEME_LIGHT);
	show_config_window(layout);
	dropdown = find_scheme_dropdown(get_config_window());
	ASSERT_NE(dropdown, nullptr);
	EXPECT_EQ(gtk_drop_down_get_selected(GTK_DROP_DOWN(dropdown)), COLOR_SCHEME_LIGHT);
}

TEST_F(ColorSchemePreferences, ConfirmSavesThePreferenceWithoutReplacingASessionOverride)
{
	color_scheme_set_session(COLOR_SCHEME_DARK);
	show_config_window(layout);
	auto *dialog = get_config_window();
	auto *dropdown = find_scheme_dropdown(dialog);
	ASSERT_NE(dropdown, nullptr);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(dropdown), COLOR_SCHEME_SYSTEM);
	auto *ok = find_widget(dialog, GTK_TYPE_BUTTON, "OK");
	ASSERT_NE(ok, nullptr);
	g_signal_emit_by_name(ok, "clicked");
	EXPECT_EQ(get_config_window(), nullptr);
	EXPECT_EQ(options->color_scheme, COLOR_SCHEME_SYSTEM);
	EXPECT_TRUE(g_file_test(config_path, G_FILE_TEST_EXISTS));
#if GTK_CHECK_VERSION(4, 20, 0)
	gint scheme = 0;
	g_object_get(gtk_settings_get_default(), "gtk-interface-color-scheme", &scheme, nullptr);
	EXPECT_EQ(scheme, GTK_INTERFACE_COLOR_SCHEME_DARK);
#else
	gboolean dark = FALSE;
	g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, nullptr);
	EXPECT_TRUE(dark);
#endif
}

class ColorLabelPreferences : public ColorSchemePreferences
{
protected:
	void SetUp() override
	{
		ColorSchemePreferences::SetUp();
		if (HasFatalFailure() || IsSkipped()) return;
		saved_enabled = options->color_labels.enabled;
		for (int i = 0; i < COLOR_LABEL_COUNT; ++i) saved_labels.emplace_back(color_label_name(i + 1));
	}

	void TearDown() override
	{
		if (get_config_window()) gtk_window_close(GTK_WINDOW(get_config_window()));
		if (!saved_labels.empty())
			{
			gchar **names[] = {&options->color_labels.red, &options->color_labels.yellow, &options->color_labels.green,
			                  &options->color_labels.blue, &options->color_labels.purple};
			for (int i = 0; i < COLOR_LABEL_COUNT; ++i)
				{
				g_free(*names[i]);
				*names[i] = g_strdup(saved_labels[i].c_str());
				}
			options->color_labels.enabled = saved_enabled;
			}
		ColorSchemePreferences::TearDown();
	}

	static GtkWidget *label_entry(GtkWidget *widget, const gchar *text)
	{
		if (GTK_IS_ENTRY(widget) && g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(widget)), text) == 0) return widget;
		for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
			{
			if (auto *entry = label_entry(child, text)) return entry;
			}
		return nullptr;
	}

	std::vector<std::string> saved_labels;
	gboolean saved_enabled = FALSE;
};

TEST_F(ColorLabelPreferences, CancelAndConfirmKeepMappingsSeparateAndSaveThem)
{
	show_config_window(layout);
	auto *dialog = get_config_window();
	auto *entry = label_entry(dialog, saved_labels[0].c_str());
	ASSERT_NE(entry, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "Approved");
	auto *cancel = find_widget(dialog, GTK_TYPE_BUTTON, _("Cancel"));
	ASSERT_NE(cancel, nullptr);
	g_signal_emit_by_name(cancel, "clicked");
	EXPECT_STREQ(color_label_name(1), saved_labels[0].c_str());
	show_config_window(layout);
	dialog = get_config_window();
	entry = label_entry(dialog, saved_labels[0].c_str());
	ASSERT_NE(entry, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "Approved");
	auto *ok = find_widget(dialog, GTK_TYPE_BUTTON, "OK");
	ASSERT_NE(ok, nullptr);
	g_signal_emit_by_name(ok, "clicked");
	EXPECT_STREQ(color_label_name(1), "Approved");
	g_autofree gchar *contents = nullptr;
	ASSERT_TRUE(g_file_get_contents(config_path, &contents, nullptr, nullptr));
	EXPECT_NE(std::string(contents).find("color_labels.red"), std::string::npos);
	EXPECT_NE(std::string(contents).find("Approved"), std::string::npos);
	const gchar fragment[] = "<gq><global color_labels.red='Restored' color_labels.enabled='false'/></gq>";
	ASSERT_TRUE(load_config_from_buf(fragment, sizeof(fragment) - 1, FALSE));
	EXPECT_STREQ(color_label_name(1), "Restored");
	EXPECT_FALSE(options->color_labels.enabled);
}

TEST_F(ColorSchemePreferences, AutomaticImageBackgroundUpdatesAndCustomColorIsPreserved)
{
	options->image.use_custom_border_color = FALSE;
	options->color_scheme = COLOR_SCHEME_DARK;
	color_scheme_apply();
	settle();
	const auto theme = theme_background_color(layout->window);
	EXPECT_TRUE(gdk_rgba_equal(&PIXBUF_RENDERER(layout->image->pr)->color, &theme));
	options->image.use_custom_border_color = TRUE;
	options->image.border_color = GdkRGBA{0.2F, 0.5F, 0.3F, 1.0F};
	image_background_set_color_from_options(layout->image, FALSE);
	options->color_scheme = COLOR_SCHEME_LIGHT;
	color_scheme_apply();
	settle();
	EXPECT_TRUE(gdk_rgba_equal(&PIXBUF_RENDERER(layout->image->pr)->color, &options->image.border_color));
}

TEST_F(PartialLayoutConfig, SidebarsCanFollowFloatingTools)
{
	struct Sample
	{
		gchar *path;
		~Sample() { g_unlink(path); g_free(path); }
	} sample{g_build_filename(directory, "sidebar-test.png", nullptr)};
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 32, 24);
	gdk_pixbuf_fill(pixels, 0x204060ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, sample.path, "png", nullptr, nullptr));
	layout_set_path(layout, directory);
	layout_refresh(layout);
	ASSERT_TRUE(wait_layout([&]() { return layout_list_count(layout) > 0; }));
	layout_image_set_index(layout, 0);
	struct Restore
	{
		gboolean previous = options->sidebars_with_tools;
		~Restore() { options->sidebars_with_tools = previous; }
	} restore;
	layout->options.sort_manager_width = 360;
	layout_bar_toggle(layout);
	layout_bar_sort_toggle(layout);
	auto *bar = layout->bar;
	auto *sort = layout->bar_sort;
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
	for (int scenario = 0; scenario < 4; ++scenario)
		{
		const bool enabled = scenario & 1;
		layout_views_set(layout, layout->options.dir_view_type, (scenario & 2) ? FILEVIEW_ICON : FILEVIEW_LIST);
		SCOPED_TRACE(scenario);
		SCOPED_TRACE(enabled);
		options->sidebars_with_tools = enabled;
		for (int repeat = 0; repeat < 2; ++repeat)
			{
			ASSERT_TRUE(gtk_widget_activate_action(layout->window, "win.main-win-float-tools", nullptr));
			ASSERT_TRUE(layout->options.tools_float);
			ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->tools) && sort_width_settled(); }))
				<< "utility width=" << gtk_widget_get_width(layout->utility_paned)
				<< " sort divider=" << gtk_paned_get_position(GTK_PANED(layout->sort_manager_paned))
				<< " sort pane width=" << gtk_widget_get_width(layout->sort_manager_paned)
				<< " saved sort width=" << layout->options.sort_manager_width
				<< " restore=" << layout->sort_manager_restore_id;
			EXPECT_EQ(layout->options.sort_manager_width, 360);
			EXPECT_EQ(layout->bar, bar);
			EXPECT_EQ(layout->bar_sort, sort);
			auto *sidebar_root = GTK_ROOT(enabled ? layout->tools : layout->window);
			EXPECT_EQ(gtk_widget_get_root(bar), sidebar_root);
			EXPECT_EQ(gtk_widget_get_root(sort), sidebar_root);
			EXPECT_EQ(gtk_widget_get_root(layout->image->widget), GTK_ROOT(layout->window));
			layout_split_change(layout, SPLIT_HOR);
			EXPECT_EQ(gtk_widget_get_root(layout->split_images[1]->widget), GTK_ROOT(layout->window));
			EXPECT_EQ(gtk_widget_get_root(bar), sidebar_root);
			layout_image_full_screen_start(layout);
			EXPECT_EQ(gtk_widget_get_root(bar), sidebar_root);
			layout_image_full_screen_stop(layout);
			layout_tools_float_set(layout, TRUE, TRUE);
			EXPECT_FALSE(gtk_widget_get_visible(layout->tools));
			EXPECT_EQ(gtk_widget_get_root(sort), sidebar_root);
			layout_tools_float_set(layout, TRUE, FALSE);
			// Rebuilding a floating layout must preserve both sidebar instances.
			layout_style_set(layout, -1, nullptr);
			EXPECT_EQ(layout->bar, bar);
			EXPECT_EQ(layout->bar_sort, sort);
			EXPECT_EQ(gtk_widget_get_root(bar), GTK_ROOT(enabled ? layout->tools : layout->window));
			ASSERT_TRUE(gtk_widget_activate_action(layout->tools, "win.main-win-float-tools", nullptr));
			ASSERT_FALSE(layout->options.tools_float);
			ASSERT_TRUE(wait_layout([&]() { return sort_width_settled(); }));
			EXPECT_EQ(layout->options.sort_manager_width, 360);
			EXPECT_EQ(gtk_widget_get_root(bar), GTK_ROOT(layout->window));
			EXPECT_EQ(gtk_widget_get_root(sort), GTK_ROOT(layout->window));
			layout_split_change(layout, SPLIT_NONE);
			}
		}
	// Applying the preference to an already floating window needs no restart.
	layout_tools_float_set(layout, TRUE, FALSE);
	options->sidebars_with_tools = FALSE;
	layout_style_set(layout, -1, nullptr);
	EXPECT_EQ(gtk_widget_get_root(bar), GTK_ROOT(layout->window));
	options->sidebars_with_tools = TRUE;
	layout_style_set(layout, -1, nullptr);
	EXPECT_EQ(gtk_widget_get_root(bar), GTK_ROOT(layout->tools));
	g_autofree gchar *config_path = g_build_filename(directory, "sidebars.xml", nullptr);
	ASSERT_TRUE(save_config_to_file(config_path, options, nullptr));
	g_autofree gchar *config = nullptr;
	ASSERT_TRUE(g_file_get_contents(config_path, &config, nullptr, nullptr));
	g_unlink(config_path);
	EXPECT_NE(strstr(config, "sidebars_with_tools = \"true\""), nullptr);
	const gchar disabled[] = "<gq><global sidebars_with_tools='false'/></gq>";
	ASSERT_TRUE(load_config_from_buf(disabled, sizeof(disabled) - 1, FALSE));
	EXPECT_FALSE(options->sidebars_with_tools);
	const gchar enabled[] = "<gq><global sidebars_with_tools='true'/></gq>";
	ASSERT_TRUE(load_config_from_buf(enabled, sizeof(enabled) - 1, FALSE));
	EXPECT_TRUE(options->sidebars_with_tools);
	layout_tools_float_set(layout, FALSE, FALSE);
}

TEST_F(PartialLayoutConfig, ShortcutsAcceptFolderAndCollectionDrops)
{
	struct Files
	{
		std::vector<std::string> files;
		std::string folder;
		~Files()
			{
			for (const auto &path : files) g_unlink(path.c_str());
			g_rmdir(folder.c_str());
			}
	} cleanup{{}, std::string(directory) + "/destination"};
	ASSERT_EQ(g_mkdir(cleanup.folder.c_str(), 0700), 0);
	const std::string source = std::string(directory) + "/source.png";
	const std::string target = cleanup.folder + "/source.png";
	const std::string collection = std::string(directory) + "/drop.gqv";
	cleanup.files = {source, target, collection};
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 2, 2);
	gdk_pixbuf_fill(pixels, 0x204060ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, source.c_str(), "png", nullptr, nullptr));
	auto fd = FileData::new_simple(source.c_str());
	GList files{static_cast<FileData *>(fd), nullptr, nullptr};
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->window); }));
	BookmarkDropInfo info{layout->window, GDK_ACTION_COPY, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE), {20, 20}};
	EXPECT_EQ(shortcuts_drop_files(source.c_str(), &files, info), GDK_ACTION_NONE);
	EXPECT_EQ(shortcuts_drop_files("/missing/shortcut-destination", &files, info), GDK_ACTION_NONE);
	EXPECT_EQ(shortcuts_drop_files(cleanup.folder.c_str(), nullptr, info), GDK_ACTION_NONE);

	// Deferred choices keep the borrowed source list alive and are cancellable.
	info.action = GDK_ACTION_NONE;
	const auto menu = [&]() -> GtkWidget *
		{
		for (auto *child = gtk_widget_get_first_child(layout->window); child; child = gtk_widget_get_next_sibling(child))
			if (g_object_get_data(G_OBJECT(child), "shortcut-drop-data")) return child;
		return nullptr;
		};
	ASSERT_EQ(shortcuts_drop_files(cleanup.folder.c_str(), &files, info), GDK_ACTION_COPY);
	ASSERT_NE(menu(), nullptr);
	EXPECT_FALSE(gtk_popover_get_autohide(GTK_POPOVER(menu())));
	ASSERT_TRUE(gtk_widget_activate_action(menu(), "shortcut-drop.cancel", nullptr));
	ASSERT_TRUE(wait_layout([&]() { return menu() == nullptr; }));
	EXPECT_FALSE(isfile(target.c_str()));
	ASSERT_EQ(shortcuts_drop_files(cleanup.folder.c_str(), &files, info), GDK_ACTION_COPY);
	ASSERT_NE(menu(), nullptr);
	ASSERT_TRUE(gtk_widget_activate_action(menu(), "shortcut-drop.copy", nullptr));
	ASSERT_TRUE(wait_layout([&]() { return isfile(target.c_str()); }));
	EXPECT_TRUE(isfile(source.c_str()));
	if (menu()) gtk_popover_popdown(GTK_POPOVER(menu()));
	ASSERT_TRUE(wait_layout([&]() { return menu() == nullptr; }));
	g_unlink(target.c_str());
	info.action = GDK_ACTION_COPY;
	ASSERT_EQ(shortcuts_drop_files(cleanup.folder.c_str(), &files, info), GDK_ACTION_COPY);
	ASSERT_TRUE(wait_layout([&]() { return isfile(target.c_str()); }));
	g_unlink(target.c_str());

	{
		g_autoptr(CollectionData) cd = collection_new(nullptr);
		ASSERT_TRUE(collection_save(cd, collection.c_str()));
	}
	info.action = GDK_ACTION_MOVE;
	// Collection drops always append, even when Shift requested a move.
	ASSERT_EQ(shortcuts_drop_files(collection.c_str(), &files, info), GDK_ACTION_COPY);
	collect_manager_flush();
	g_autoptr(CollectionData) loaded = collection_new(collection.c_str());
	ASSERT_TRUE(collection_load(loaded, collection.c_str(), COLLECTION_LOAD_NONE));
	ASSERT_EQ(collection_list_size(loaded), 1U);
	EXPECT_STREQ(collection_get_first(loaded)->fd->path, source.c_str());
	EXPECT_TRUE(isfile(source.c_str()));
	info.allowed_actions = GDK_ACTION_MOVE;
	EXPECT_EQ(shortcuts_drop_files(collection.c_str(), &files, info), GDK_ACTION_NONE);
	ASSERT_EQ(shortcuts_drop_files(cleanup.folder.c_str(), &files, info), GDK_ACTION_MOVE);
	ASSERT_TRUE(wait_layout([&]() { return isfile(target.c_str()) && !isfile(source.c_str()); }));
	gtk_widget_set_visible(layout->window, FALSE);
	EXPECT_EQ(shortcuts_drop_files(cleanup.folder.c_str(), &files, info), GDK_ACTION_NONE);
}

TEST_F(PartialLayoutConfig, ShortcutOfTheOpenFolderOrCollectionIsHighlighted)
{
	struct Cleanup
	{
		std::string directory;
		HistoryList saved;
		bool had_shortcuts;
		~Cleanup()
			{
			history_list_free_key("shortcuts");
			if (had_shortcuts)
				for (auto item = saved.crbegin(); item != saved.crend(); ++item) history_list_add_to_key("shortcuts", item->c_str(), 0);
			g_unlink((directory + "/marked.gqv").c_str());
			for (const char *name : {"marked", "unmarked"}) g_rmdir((directory + "/" + name).c_str());
			}
	} cleanup{directory, {}, history_list_find_by_key("shortcuts") != nullptr};
	if (cleanup.had_shortcuts) cleanup.saved = *history_list_find_by_key("shortcuts");
	ASSERT_NE(layout->shortcuts, nullptr);
	const std::string marked = std::string(directory) + "/marked";
	const std::string unmarked = std::string(directory) + "/unmarked";
	const std::string collection = std::string(directory) + "/marked.gqv";
	ASSERT_EQ(g_mkdir(marked.c_str(), 0700), 0);
	ASSERT_EQ(g_mkdir(unmarked.c_str(), 0700), 0);
	{
		g_autoptr(CollectionData) cd = collection_new(nullptr);
		ASSERT_TRUE(collection_save(cd, collection.c_str()));
	}
	history_list_free_key("shortcuts");
	bookmark_list_add(layout->shortcuts, "home", directory);
	bookmark_list_add(layout->shortcuts, "marked", marked.c_str());
	bookmark_list_add(layout->shortcuts, "collection", collection.c_str());
	const auto highlighted = [&]()
		{
		std::vector<std::string> paths;
		const auto buttons = bookmark_buttons(layout->shortcuts);
		for (guint i = 0; i < buttons.size(); i++)
			{
			// The highlight matches the selected files, not the Sort Manager destination.
			EXPECT_FALSE(gtk_widget_has_css_class(buttons[i], "suggested-action"));
			if (gtk_widget_has_css_class(buttons[i], "shortcut-current"))
				paths.emplace_back(bookmark_list_get_path_at_index(layout->shortcuts, i));
			}
		return paths;
		};

	ASSERT_TRUE(layout_set_path(layout, directory));
	EXPECT_EQ(highlighted(), std::vector<std::string>{directory});
	ASSERT_TRUE(layout_set_path(layout, marked.c_str()));
	EXPECT_EQ(highlighted(), std::vector<std::string>{marked});
	ASSERT_TRUE(layout_set_path(layout, unmarked.c_str()));
	EXPECT_TRUE(highlighted().empty());
	ASSERT_TRUE(layout_set_path(layout, collection.c_str()));
	EXPECT_EQ(highlighted(), std::vector<std::string>{collection});
	// Leaving the collection for its own folder highlights the folder again.
	ASSERT_TRUE(layout_set_path(layout, directory));
	EXPECT_EQ(highlighted(), std::vector<std::string>{directory});
	// The highlight survives the list being rebuilt.
	bookmark_list_add(layout->shortcuts, "unmarked", unmarked.c_str());
	EXPECT_EQ(highlighted(), std::vector<std::string>{directory});
}

TEST_F(PartialLayoutConfig, OpenArchiveRejectsMissingAndNonArchiveImages)
{
	ASSERT_EQ(layout_image_get_fd(layout), nullptr);
	const auto check = [&](GtkWidget *window, bool enabled)
		{
		auto *action = g_action_map_lookup_action(G_ACTION_MAP(window), "main-win-open-archive");
		ASSERT_NE(action, nullptr);
		EXPECT_EQ(g_action_get_enabled(action), enabled);
		// Exercise the callback guard even if activation bypasses menu sensitivity.
		if (!enabled)
			{
			g_simple_action_set_enabled(G_SIMPLE_ACTION(action), TRUE);
			g_action_activate(action, nullptr);
			layout_util_sync_archive(layout);
			EXPECT_FALSE(g_action_get_enabled(action));
			}
		};
	layout_util_sync_archive(layout);
	check(layout->window, false);
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 20, 20);
	gdk_pixbuf_fill(pixels, 0x204060ff);
	image_change_pixbuf(layout->image, pixels, 1.0, FALSE);
	check(layout->window, false);
	const std::string path = std::string(directory) + "/ordinary.png";
	ASSERT_TRUE(gdk_pixbuf_save(pixels, path.c_str(), "png", nullptr, nullptr));
	auto fd = FileData::new_simple(path.c_str());
	image_change_fd(layout->image, fd, 1.0);
	EXPECT_NE(layout_image_get_fd(layout), nullptr);
	check(layout->window, false);
	layout_tools_float_set(layout, TRUE, FALSE);
	check(layout->tools, false);
	layout_image_full_screen_start(layout);
	check(layout->full_screen->window, false);
	layout_image_full_screen_stop(layout);
	layout_tools_float_set(layout, FALSE, FALSE);
	image_change_fd(layout->image, nullptr, 1.0);
	check(layout->window, false);
	EXPECT_EQ(layout_window_count(), 1U);
	g_unlink(path.c_str());
}

TEST_F(PartialLayoutConfig, ArchiveActionUpdateIgnoresClosedLayouts)
{
	auto *closed = layout;
	layout_free(layout);
	layout = nullptr;
	// Renderer updates may arrive after the owning layout was closed.
	layout_util_sync_archive(closed);
	layout_util_sync_archive(nullptr);
}

TEST_F(PartialLayoutConfig, OpenArchiveHandlesValidAndCorruptArchives)
{
#if !HAVE_ARCHIVE
	GTEST_SKIP() << "Requires libarchive";
#else
	FilterEntry *archive_filter = nullptr;
	for (auto *work = filter_get_list(); work; work = work->next)
		{
		auto *entry = static_cast<FilterEntry *>(work->data);
		if (g_str_equal(entry->key, "zip")) archive_filter = entry;
		}
	ASSERT_NE(archive_filter, nullptr);
	struct RestoreFilter
	{
		FilterEntry *entry;
		gboolean enabled;
		~RestoreFilter() { entry->enabled = enabled; filter_rebuild(); }
	} restore_filter{archive_filter, archive_filter->enabled};
	archive_filter->enabled = TRUE;
	filter_rebuild();
	struct Cleanup
	{
		std::vector<std::string> files;
		gchar *previous;
		gchar *identifier;
		~Cleanup()
			{
			std::vector<LayoutWindow *> opened;
			layout_window_foreach([&](LayoutWindow *lw) { if (lw != keep) opened.push_back(lw); });
			for (auto *lw : opened) layout_free(lw);
			for (const auto &path : files) g_unlink(path.c_str());
			std::error_code error;
			std::filesystem::remove_all(std::filesystem::path(g_get_tmp_dir()) / GQ_ARCHIVE_DIR / identifier, error);
			instance_identifier = previous;
			g_free(identifier);
			}
		LayoutWindow *keep;
	} cleanup{{}, instance_identifier, g_uuid_string_random(), layout};
	instance_identifier = cleanup.identifier;
	const auto good = std::string(directory) + "/good.tar";
	const auto bad = std::string(directory) + "/bad.zip";
	cleanup.files = {good, bad};
	std::unique_ptr<struct archive, decltype(&archive_write_free)> writer(archive_write_new(), archive_write_free);
	archive_write_set_format_pax_restricted(writer.get());
	ASSERT_EQ(archive_write_open_filename(writer.get(), good.c_str()), ARCHIVE_OK);
	std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), archive_entry_free);
	archive_entry_set_pathname(entry.get(), "member.txt");
	archive_entry_set_size(entry.get(), 4);
	archive_entry_set_filetype(entry.get(), AE_IFREG);
	archive_entry_set_perm(entry.get(), 0600);
	ASSERT_EQ(archive_write_header(writer.get(), entry.get()), ARCHIVE_OK);
	ASSERT_EQ(archive_write_data(writer.get(), "test", 4), 4);
	writer.reset();
	auto good_fd = FileData::new_simple(good.c_str());
	ASSERT_EQ(good_fd->format_class, FORMAT_CLASS_ARCHIVE);
	image_change_fd(layout->image, good_fd, 1.0);
	auto *action = g_action_map_lookup_action(G_ACTION_MAP(layout->window), "main-win-open-archive");
	EXPECT_TRUE(g_action_get_enabled(action));
	g_action_activate(action, nullptr);
	ASSERT_EQ(layout_window_count(), 2U);
	LayoutWindow *opened = nullptr;
	layout_window_foreach([&](LayoutWindow *lw) { if (lw != layout) opened = lw; });
	ASSERT_NE(opened, nullptr);
	const std::string extracted = std::string(opened->dir_fd->path) + "/member.txt";
	EXPECT_TRUE(isfile(extracted.c_str()));
	layout_free(opened);
	ASSERT_TRUE(g_file_set_contents(bad.c_str(), "not an archive", -1, nullptr));
	auto bad_fd = FileData::new_simple(bad.c_str());
	image_change_fd(layout->image, bad_fd, 1.0);
	g_action_activate(action, nullptr);
	EXPECT_EQ(layout_window_count(), 1U);
	auto *windows = gtk_window_get_toplevels();
	bool warned = false;
	for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
		{
		g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
		const auto *title = gtk_window_get_title(window);
		if (title && g_str_has_prefix(title, "Cannot open archive file"))
			{
			warned = true;
			gtk_window_close(window);
			break;
			}
		}
	EXPECT_TRUE(warned);
#endif
}

TEST_F(PartialLayoutConfig, DefaultFiltersGroupRawTherapeeProfilesWithTheirImages)
{
	EXPECT_EQ(filter_file_get_class("image.nef.pp3"), FORMAT_CLASS_META);
	EXPECT_FALSE(filter_name_is_writable(".pp3"));
	EXPECT_FALSE(filter_name_allow_sidecar(".pp3"));
	ASSERT_NE(strstr(options->sidecar.ext, ".pp3"), nullptr);
	struct Cleanup
	{
		std::vector<std::string> files;
		~Cleanup() { for (const auto &file : files) g_unlink(file.c_str()); }
	} cleanup;
	for (const char *extension : {".nef", ".jpg"})
		{
		const auto image_path = std::string(directory) + "/image-" + (extension + 1) + extension;
		const auto profile_path = image_path + ".pp3";
		cleanup.files.push_back(image_path);
		cleanup.files.push_back(profile_path);
		ASSERT_TRUE(g_file_set_contents(profile_path.c_str(), "[Version]\nAppVersion=5.13\nVersion=353\n", -1, nullptr));
		ASSERT_TRUE(g_file_set_contents(image_path.c_str(), "", 0, nullptr));
		auto image = FileData::new_group(image_path.c_str());
		auto profile = FileData::new_group(profile_path.c_str());
		ASSERT_TRUE(image);
		ASSERT_TRUE(profile);
		EXPECT_EQ(profile->parent, static_cast<FileData *>(image));
		EXPECT_NE(g_list_find(image->sidecar_files, static_cast<FileData *>(profile)), nullptr);
		}
}

TEST_F(PartialLayoutConfig, DefaultFiltersGroupArtProfilesWithTheirImages)
{
	EXPECT_EQ(filter_file_get_class("image.nef.arp"), FORMAT_CLASS_META);
	EXPECT_FALSE(filter_name_is_writable(".arp"));
	EXPECT_FALSE(filter_name_allow_sidecar(".arp"));
	ASSERT_NE(strstr(options->sidecar.ext, ".arp"), nullptr);
	struct Cleanup
	{
		std::vector<std::string> files;
		~Cleanup() { for (const auto &file : files) g_unlink(file.c_str()); }
	} cleanup;
	for (const char *extension : {".nef", ".jpg"})
		{
		const auto image_path = std::string(directory) + "/image-" + (extension + 1) + extension;
		const auto profile_path = image_path + ".arp";
		cleanup.files.push_back(image_path);
		cleanup.files.push_back(profile_path);
		ASSERT_TRUE(g_file_set_contents(profile_path.c_str(), "[Version]\nAppVersion=1.26\nVersion=1045\n", -1, nullptr));
		ASSERT_TRUE(g_file_set_contents(image_path.c_str(), "", 0, nullptr));
		auto image = FileData::new_group(image_path.c_str());
		auto profile = FileData::new_group(profile_path.c_str());
		ASSERT_TRUE(image);
		ASSERT_TRUE(profile);
		EXPECT_EQ(profile->parent, static_cast<FileData *>(image));
		EXPECT_NE(g_list_find(image->sidecar_files, static_cast<FileData *>(profile)), nullptr);
		}
}

TEST_F(PartialLayoutConfig, CollectionContextDeletionPreservesReferencedImages)
{
	struct Cleanup
	{
		decltype(options->file_ops) previous = options->file_ops;
		std::vector<std::string> files;
		std::string trash;
		~Cleanup()
			{
			g_free(options->file_ops.safe_delete_path);
			options->file_ops = previous;
			for (const auto &path : files) g_unlink(path.c_str());
			std::error_code error;
			std::filesystem::remove_all(trash, error);
			sidecar_ext_parse(options->sidecar.ext);
			}
	} cleanup;
	cleanup.trash = std::string(directory) + "/collection-trash";
	options->file_ops.safe_delete_path = g_strdup(cleanup.trash.c_str());
	options->file_ops.use_system_trash = FALSE;
	options->file_ops.safe_delete_folder_maxsize = 0;
	options->file_ops.confirm_delete_dir = FALSE;
	options->file_ops.confirm_move_dir_to_trash = FALSE;
	sidecar_ext_parse(".jpg;.gqv");
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 2, 2);
	gdk_pixbuf_fill(pixels, 0x204060ff);
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->window); }));
	for (const auto view : {DIRVIEW_LIST, DIRVIEW_TREE})
		for (bool trash : {false, true})
			for (bool cancel : {true, false})
				{
				SCOPED_TRACE(testing::Message() << view << ", trash=" << trash << ", cancel=" << cancel);
				const auto base = std::string(directory) + "/collection-" + std::to_string(view) +
				                  std::to_string(trash) + std::to_string(cancel);
				const auto image_path = base + ".jpg";
				const auto collection_path = base + ".gqv";
				cleanup.files.push_back(image_path);
				cleanup.files.push_back(collection_path);
				ASSERT_TRUE(gdk_pixbuf_save(pixels, image_path.c_str(), "png", nullptr, nullptr));
				auto image = FileData::new_simple(image_path.c_str());
				g_autoptr(CollectionData) cd = collection_new(nullptr);
				ASSERT_TRUE(collection_add(cd, image, FALSE));
				ASSERT_TRUE(collection_save(cd, collection_path.c_str()));
				auto grouped = FileData::new_group(image_path.c_str());
				auto fd = FileData::new_simple(collection_path.c_str());
				ASSERT_TRUE(vd_is_collection(fd));
				ASSERT_EQ(g_chmod(collection_path.c_str(), 0444), 0);
				layout_views_set(layout, view, FILEVIEW_LIST);
				ASSERT_TRUE(layout_set_collection(layout, cd));
				auto *vd = layout->vd;
				vd->click_fd = fd;
				options->file_ops.confirm_delete = cancel;
				options->file_ops.confirm_move_to_trash = cancel;
				// Explicit commands must override the opposite default without changing it.
				options->file_ops.no_trash = trash;
				options->file_ops.safe_delete_enable = !trash;
				vd_pop_menu(vd, fd, layout->window, 20, 20);
				for (const auto *name : {"dir-win-trash", "dir-win-delete-permanent"})
					EXPECT_TRUE(g_action_group_get_action_enabled(G_ACTION_GROUP(layout->window), name));
				for (const auto *name : {"dir-win-rename", "dir-win-new-folder", "dir-win-slideshow-recursive"})
					EXPECT_FALSE(g_action_group_get_action_enabled(G_ACTION_GROUP(layout->window), name));
				// The read-only file remains removable from a writable directory.
				// Restore its mode before execution to avoid the separate read-only warning.
				ASSERT_EQ(g_chmod(collection_path.c_str(), 0644), 0);
				auto *action = g_action_map_lookup_action(G_ACTION_MAP(layout->window), trash ? "dir-win-trash" : "dir-win-delete-permanent");
				g_action_activate(action, nullptr);
				// Real menu activation dismisses the popover before the operation finishes.
				for (auto *child = gtk_widget_get_first_child(layout->window); child;)
					{
					auto *next = gtk_widget_get_next_sibling(child);
					if (GTK_IS_POPOVER(child)) gtk_popover_popdown(GTK_POPOVER(child));
					child = next;
					}
				if (cancel)
					{
					GtkWindow *confirmation = nullptr;
					ASSERT_TRUE(wait_layout([&]()
						{
						auto *windows = gtk_window_get_toplevels();
						for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
							{
							g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
							if (find_widget(GTK_WIDGET(window), GTK_TYPE_LABEL, trash ? "Move file to Trash?" : "Permanently delete file?"))
								{ confirmation = window; return true; }
							}
						return false;
						}));
					gtk_window_close(confirmation);
					}
				ASSERT_TRUE(wait_layout([&]() { return fd->change == nullptr; }));
				EXPECT_EQ(isfile(collection_path.c_str()), cancel);
				EXPECT_TRUE(isfile(image_path.c_str()));
				EXPECT_EQ(collection_list_size(cd), 1U);
				const auto trashed = cleanup.trash + "/files/" + filename_from_path(collection_path.c_str());
				EXPECT_EQ(isfile(trashed.c_str()), trash && !cancel);
				EXPECT_EQ(options->file_ops.no_trash, trash);
				EXPECT_EQ(options->file_ops.safe_delete_enable, !trash);
				layout_set_path(layout, directory);
				}
}

TEST_F(PartialLayoutConfig, ActionHistoryExcludesParametersAndPrecedesCallback)
{
	bool invoked = false;
	const ActionDef definitions[] =
		{
		{"app.history-parameter-test", nullptr, nullptr,
		 +[](GSimpleAction *, GVariant *, gpointer data)
			 {
			 const auto report = action_history_report();
			 EXPECT_NE(report.find("app.history-parameter-test\n"), std::string::npos);
			 EXPECT_EQ(report.find("private-parameter-marker"), std::string::npos);
			 *static_cast<bool *>(data) = true;
			 }, G_VARIANT_TYPE_STRING, ActionStateType::NONE, FALSE, nullptr, 0, nullptr},
		{}
		};
	register_actions_from_table(app, nullptr, definitions, get_keyfile_merged(), &invoked);
	g_action_group_activate_action(G_ACTION_GROUP(app), "history-parameter-test",
	                               g_variant_new_string("/private-parameter-marker/image.jpg"));
	EXPECT_TRUE(invoked);
	g_action_map_remove_action(G_ACTION_MAP(app), "history-parameter-test");
}

TEST_F(PartialLayoutConfig, ActionHistoryRecordsStateChanges)
{
	const ActionDef definitions[] =
		{
		{"app.history-toggle-test", nullptr, nullptr,
		 +[](GSimpleAction *action, GVariant *state, gpointer)
			 {
			 EXPECT_NE(action_history_report().find("app.history-toggle-test\n"), std::string::npos);
			 g_simple_action_set_state(action, state);
			 }, nullptr, ActionStateType::BOOLEAN, FALSE, nullptr, 0, nullptr},
		{}
		};
	register_actions_from_table(app, nullptr, definitions, get_keyfile_merged(), nullptr);
	g_action_group_activate_action(G_ACTION_GROUP(app), "history-toggle-test", nullptr);
	g_autoptr(GVariant) state = g_action_group_get_action_state(G_ACTION_GROUP(app), "history-toggle-test");
	ASSERT_NE(state, nullptr);
	EXPECT_TRUE(g_variant_get_boolean(state));
	g_action_map_remove_action(G_ACTION_MAP(app), "history-toggle-test");
}

TEST_F(PartialLayoutConfig, DiagnosticReportPreviewsRuntimeSettings)
{
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->window); }));
	const auto report = diagnostic_report_create(layout);
	EXPECT_NE(report.find("window.width=" + std::to_string(gtk_widget_get_width(layout->window)) + "\n"), std::string::npos);
	EXPECT_NE(report.find("scale_factor="), std::string::npos);
	EXPECT_NE(report.find("renderer="), std::string::npos);
	EXPECT_EQ(report.find(directory), std::string::npos);
	register_app_actions(app);
	ASSERT_TRUE(gtk_widget_activate_action(layout->window, "app.diagnostic-report", nullptr));
	GtkWindow *dialog = nullptr;
	auto *windows = gtk_window_get_toplevels();
	for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
		{
		g_autoptr(GtkWindow) candidate = GTK_WINDOW(g_list_model_get_item(windows, i));
		const char *title = gtk_window_get_title(candidate);
		if (title && g_str_has_prefix(title, "Diagnostic report")) dialog = candidate;
		}
	ASSERT_NE(dialog, nullptr);
	auto *view = find_widget(GTK_WIDGET(dialog), GTK_TYPE_TEXT_VIEW);
	ASSERT_NE(view, nullptr);
	auto *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
	GtkTextIter begin;
	GtkTextIter end;
	gtk_text_buffer_get_bounds(buffer, &begin, &end);
	g_autofree gchar *text = gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
	EXPECT_NE(strstr(text, "file_view=list"), nullptr);
	EXPECT_EQ(strstr(text, directory), nullptr);
	EXPECT_FALSE(gtk_text_view_get_editable(GTK_TEXT_VIEW(view)));
	auto *close = find_widget(GTK_WIDGET(dialog), GTK_TYPE_BUTTON, "Close");
	ASSERT_NE(close, nullptr);
	g_signal_emit_by_name(close, "clicked");
}

TEST_F(PartialLayoutConfig, DiagnosticReportIncludesExifAndPanViewGeometry)
{
	layout_exif_window_new(layout);
	ASSERT_NE(layout->exif_window, nullptr);
	auto dir = FileData::new_dir(directory);
	pan_window_new(dir);
	std::unique_ptr<GtkWindow, decltype(&gtk_window_close)> pan(window_with_action("pan-win-close-window"), gtk_window_close);
	ASSERT_NE(pan, nullptr);
	ASSERT_NE(pan_window_from_widget(GTK_WIDGET(pan.get())), nullptr);
	EXPECT_EQ(pan_window_from_widget(layout->window), nullptr);
	ASSERT_TRUE(wait_layout([&]()
		{
		return gtk_widget_get_mapped(layout->exif_window) && gtk_widget_get_mapped(GTK_WIDGET(pan.get()));
		}));
	// Window titles and the Pan View directory must never appear in reports.
	gtk_window_set_title(pan.get(), directory);
	gtk_window_set_title(GTK_WINDOW(layout->exif_window), directory);
	const auto report = diagnostic_report_create(layout);
	EXPECT_NE(report.find("[Window 1 EXIF geometry]\nwindow.width=" + std::to_string(gtk_widget_get_width(layout->exif_window))), std::string::npos);
	EXPECT_NE(report.find("[Pan View 1 geometry]\nwindow.width=" + std::to_string(gtk_widget_get_width(GTK_WIDGET(pan.get())))), std::string::npos);
	EXPECT_EQ(report.find(directory), std::string::npos);
	const auto snapshot = diagnostic_report_create(layout, false);
	EXPECT_EQ(snapshot.find("EXIF geometry"), std::string::npos);
	EXPECT_EQ(snapshot.find("Pan View"), std::string::npos);
}

TEST_F(PartialLayoutConfig, DiagnosticReportIncludesAuxiliaryWindowsAndScrollState)
{
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->window); }));
	auto *duplicates = dupe_window_new();
	ASSERT_NE(duplicates, nullptr);
	std::unique_ptr<GtkWindow, decltype(&gtk_window_close)> duplicates_window(GTK_WINDOW(duplicates->window), gtk_window_close);
	auto dir = FileData::new_dir(directory);
	search_new(dir, nullptr);
	std::unique_ptr<GtkWindow, decltype(&gtk_window_close)> search(window_with_action("search-win-window-close"), gtk_window_close);
	ASSERT_NE(search, nullptr);
	struct ImageFile
	{
		gchar *path;
		~ImageFile() { g_unlink(path); g_free(path); }
	} image_file{g_build_filename(directory, "diagnostic.png", nullptr)};
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1, 1);
	gdk_pixbuf_fill(pixels, 0x000000ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, image_file.path, "png", nullptr, nullptr));
	auto file = FileData::new_simple(image_file.path);
	view_window_new(file);
	std::unique_ptr<GtkWindow, decltype(&gtk_window_close)> image(window_with_action("image-win-close-window"), gtk_window_close);
	ASSERT_NE(image, nullptr);
	const auto report = diagnostic_report_create(layout);
	EXPECT_NE(report.find("window.type=dupe\n"), std::string::npos);
	EXPECT_NE(report.find("window.type=search\n"), std::string::npos);
	EXPECT_NE(report.find("window.type=view\n"), std::string::npos);
	EXPECT_NE(report.find("window.maximized="), std::string::npos);
	EXPECT_NE(report.find("window.fullscreen="), std::string::npos);
	EXPECT_NE(report.find("window.active="), std::string::npos);
	EXPECT_NE(report.find("directory_scroll.horizontal.page_size="), std::string::npos);
	EXPECT_NE(report.find("file_names_scroll.vertical.upper="), std::string::npos);
	EXPECT_EQ(report.find(directory), std::string::npos);
	layout_image_full_screen_start(layout);
	ASSERT_NE(layout->full_screen, nullptr);
	EXPECT_NE(diagnostic_report_create(layout).find("[Window 1 fullscreen geometry]"), std::string::npos);
	layout_image_full_screen_stop(layout);
	g_autoptr(CollectionData) collection = collection_new(nullptr);
	ASSERT_TRUE(layout_set_collection(layout, collection));
	EXPECT_NE(diagnostic_report_create(layout).find("window.content=collection\n"), std::string::npos);
	const auto snapshot = diagnostic_report_create(layout, false);
	EXPECT_EQ(snapshot.find("[Auxiliary "), std::string::npos);
	EXPECT_EQ(snapshot.find("directory_scroll."), std::string::npos);
}

TEST_F(PartialLayoutConfig, CrashNotificationOffersReportAndDoesNotRepeat)
{
	g_autofree gchar *path = g_build_filename(directory, "geeqie-crash-aaaaaa.txt", nullptr);
	ASSERT_TRUE(g_file_set_contents(path, "Geeqie test\nGeeqie fatal error\nSignal: Abort\n", -1, nullptr));
	crash_report_notification_show(GTK_WINDOW(layout->window), directory);
	GtkWindow *notification = nullptr;
	auto *windows = gtk_window_get_toplevels();
	for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
		{
		g_autoptr(GtkWindow) candidate = GTK_WINDOW(g_list_model_get_item(windows, i));
		const char *title = gtk_window_get_title(candidate);
		if (title && g_str_has_prefix(title, "Crash report")) notification = candidate;
		}
	ASSERT_NE(notification, nullptr);
	auto *selection = find_widget(GTK_WIDGET(notification), GTK_TYPE_DROP_DOWN);
	ASSERT_NE(selection, nullptr);
	EXPECT_STREQ(gtk_string_object_get_string(GTK_STRING_OBJECT(gtk_drop_down_get_selected_item(GTK_DROP_DOWN(selection)))), path);
	auto *preview = find_widget(GTK_WIDGET(notification), GTK_TYPE_TEXT_VIEW);
	ASSERT_NE(preview, nullptr);
	auto *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(preview));
	GtkTextIter start;
	GtkTextIter end;
	gtk_text_buffer_get_bounds(buffer, &start, &end);
	g_autofree gchar *text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
	EXPECT_STREQ(text, "Geeqie test\nGeeqie fatal error\nSignal: Abort\n");
	EXPECT_NE(find_widget(GTK_WIDGET(notification), GTK_TYPE_BUTTON, "Open report"), nullptr);
	EXPECT_NE(find_widget(GTK_WIDGET(notification), GTK_TYPE_BUTTON, "Save a copy…"), nullptr);
	auto *dismiss = find_widget(GTK_WIDGET(notification), GTK_TYPE_BUTTON, "Dismiss");
	ASSERT_NE(dismiss, nullptr);
	g_signal_emit_by_name(dismiss, "clicked");
	EXPECT_TRUE(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	EXPECT_TRUE(crash_reports_pending(directory).empty());
	const guint count = g_list_model_get_n_items(windows);
	crash_report_notification_show(GTK_WINDOW(layout->window), directory);
	EXPECT_EQ(g_list_model_get_n_items(windows), count);
	g_unlink(path);
}

TEST_F(PartialLayoutConfig, DirectoryViewCanSwitchFromTreeToList)
{
	gtk_window_present(GTK_WINDOW(layout->window));
	for (const auto view : {DIRVIEW_TREE, DIRVIEW_LIST, DIRVIEW_TREE, DIRVIEW_LIST})
		{
		vd_pop_menu(layout->vd, layout->dir_fd, layout->vd->view, 20, 20);
		ASSERT_NE(layout->vd->popup, nullptr);
		g_autoptr(GtkWidget) menu = GTK_WIDGET(g_object_ref(layout->vd->popup));
		g_action_group_activate_action(G_ACTION_GROUP(layout->window), "dir-win-view-type",
		                               g_variant_new_string(view == DIRVIEW_TREE ? "tree" : "list"));
		ASSERT_TRUE(wait_layout([&]() { return !layout->views_idle_id && layout->vd->type == view; }));
		EXPECT_EQ(gtk_widget_get_parent(menu), nullptr);
		}
}

TEST_F(PartialLayoutConfig, OpeningDefaultSidebarPreservesWindowOptions)
{
	ASSERT_EQ(layout->bar, nullptr);
	expect_preserved();
	layout_bar_toggle(layout);
	ASSERT_NE(layout->bar, nullptr);
	EXPECT_NE(bar_find_pane_by_id(layout->bar, PANE_EXIF, "exif"), nullptr);
	EXPECT_EQ(bar_find_pane_by_id(layout->bar, PANE_EXIF, "darktable"), nullptr);
	EXPECT_EQ(bar_find_pane_by_id(layout->bar, PANE_EXIF, "rawtherapee"), nullptr);
	EXPECT_EQ(bar_find_pane_by_id(layout->bar, PANE_EXIF, "art"), nullptr);
	expect_preserved();
	layout_bar_toggle(layout);
	layout_bar_toggle(layout);
	expect_preserved();
}

TEST_F(PartialLayoutConfig, ExternalEditorSidebarsRequireInstalledDependencies)
{
#if HAVE_LUA
	g_autofree gchar *python = g_find_program_in_path("python3");
	if (!python) GTEST_SKIP() << "Requires Python 3";
	struct Restore
	{
		gchar *previous;
		gchar *path;
		~Restore()
		{
		gq_bindir = previous;
		for (const char *editor : {"darktable", "rawtherapee", "art"})
			{
			for (const char *suffix : {"-status.lua", "-info.py", "-sidebar.xml"})
				{
				g_autofree gchar *name = g_strconcat(editor, suffix, nullptr);
				g_autofree gchar *file = g_build_filename(path, name, nullptr);
				g_remove(file);
				}
			}
		g_rmdir(path);
		g_free(path);
		}
	} restore{gq_bindir, g_dir_make_tmp("geeqie-editor-pane-XXXXXX", nullptr)};
	ASSERT_NE(restore.path, nullptr);
	gq_bindir = restore.path;
	const auto add_button = [](GtkWidget *bar)
		{
		return find_widget(bar, GTK_TYPE_MENU_BUTTON);
		};
	const auto offers_editor = [&](GtkWidget *bar, const char *editor)
		{
		auto *button = add_button(bar);
		if (!button) return false;
		auto *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(button));
		auto *model = gtk_popover_menu_get_menu_model(GTK_POPOVER_MENU(popover));
		for (gint i = 0; i < g_menu_model_get_n_items(model); ++i)
			{
			g_autoptr(GVariant) target = g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_TARGET, G_VARIANT_TYPE_STRING);
			if (target && g_str_equal(g_variant_get_string(target, nullptr), editor)) return true;
			}
		return false;
		};
	g_autoptr(GtkWidget) unavailable = GTK_WIDGET(g_object_ref_sink(bar_new(layout)));
	for (const char *editor : {"darktable", "rawtherapee", "art"})
		{
		EXPECT_FALSE(offers_editor(unavailable, editor));
		for (const char *suffix : {"-status.lua", "-info.py"})
			{
			g_autofree gchar *name = g_strconcat(editor, suffix, nullptr);
			g_autofree gchar *file = g_build_filename(restore.path, name, nullptr);
			ASSERT_TRUE(g_file_set_contents(file, "", 0, nullptr));
			}
		g_autofree gchar *fragment = g_strdup_printf("<gq><layout id='_current_'><bar><pane_exif id='%s' title='%s'>"
		    "<entry key='lua.%s-status.lua' title='Status' editable='false'/>"
		    "</pane_exif></bar></layout></gq>", editor, editor, editor);
		g_autofree gchar *name = g_strconcat(editor, "-sidebar.xml", nullptr);
		g_autofree gchar *config = g_build_filename(restore.path, name, nullptr);
		ASSERT_TRUE(g_file_set_contents(config, fragment, -1, nullptr));
		}
	layout_bar_toggle(layout);
	ASSERT_NE(layout->bar, nullptr);
	for (const char *editor : {"darktable", "rawtherapee", "art"})
		{
		EXPECT_TRUE(offers_editor(layout->bar, editor));
		EXPECT_EQ(bar_find_pane_by_id(layout->bar, PANE_EXIF, editor), nullptr);
		ASSERT_TRUE(gtk_widget_activate_action(add_button(layout->bar), "bar.add-pane", "s", editor));
		EXPECT_NE(bar_find_pane_by_id(layout->bar, PANE_EXIF, editor), nullptr);
		}
#else
	GTEST_SKIP() << "Requires Lua support";
#endif
}

TEST_F(PartialLayoutConfig, AddingSidebarPanePreservesWindowOptions)
{
	layout_bar_toggle(layout);
	const gchar fragment[] = "<gq><layout id='_current_'><bar>"
	                         "<pane_exif id='extra' expanded='true'>"
	                         "<entry key='Exif.Image.Artist' editable='false'/>"
	                         "</pane_exif></bar></layout></gq>";
	ASSERT_TRUE(load_config_from_buf(fragment, sizeof(fragment) - 1, FALSE));
	EXPECT_NE(bar_find_pane_by_id(layout->bar, PANE_EXIF, "extra"), nullptr);
	expect_preserved();
}

TEST_F(PartialLayoutConfig, ExplicitAttributesOverrideOnlyTheirOwnOptions)
{
	const gchar *names[] = {"id", "show_info_pixel", nullptr};
	const gchar *values[] = {"_current_", "false", nullptr};
	layout_update_from_config(layout, names, values);
	expect_preserved(false);
	layout_update_from_config(layout, nullptr, nullptr);
	expect_preserved(false);
}

TEST_F(PartialLayoutConfig, MemoryGuardCoalescesWarningsAndUnregistersDestroyedOwners)
{
	memory_guard_init();
	struct Shutdown { ~Shutdown() { memory_guard_shutdown(); } } shutdown;
	g_autoptr(GMemoryMonitor) monitor = g_memory_monitor_dup_default();
	auto *dead = gtk_application_window_new(app);
	int dead_calls = 0;
	memory_guard_register(dead, "Destroyed test operation", [&]() { ++dead_calls; });
	gtk_window_destroy(GTK_WINDOW(dead));
	auto *owner = gtk_application_window_new(app);
	int calls = 0;
	auto *main_thread = g_thread_self();
	memory_guard_register(owner, "Test operation", [&]()
		{
		EXPECT_EQ(g_thread_self(), main_thread);
		++calls;
		gtk_window_destroy(GTK_WINDOW(owner));
		});
	// Deliver from a worker, as a memory-monitor backend is allowed to do.
	auto *thread = g_thread_new("memory-warning-test", +[](gpointer data) -> gpointer
		{
		g_signal_emit_by_name(data, "low-memory-warning", G_MEMORY_MONITOR_WARNING_LEVEL_LOW);
		g_signal_emit_by_name(data, "low-memory-warning", G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL);
		return nullptr;
		}, monitor);
	g_thread_join(thread);
	EXPECT_EQ(calls, 0);
	ASSERT_TRUE(wait_layout([&]() { return memory_guard_background_paused(); }));
	EXPECT_EQ(calls, 1);
	EXPECT_EQ(dead_calls, 0);
	const auto warning_count = [&]()
		{
		guint count = 0;
		for (GList *work = gtk_application_get_windows(app); work; work = work->next)
			{
			const gchar *title = gtk_window_get_title(GTK_WINDOW(work->data));
			if (title && g_str_has_prefix(title, "Operations stopped: memory is low")) ++count;
			}
		return count;
		};
	EXPECT_EQ(warning_count(), 1U);
	g_signal_emit_by_name(monitor, "low-memory-warning", G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL);
	while (g_main_context_iteration(nullptr, FALSE)) {}
	EXPECT_EQ(calls, 1);
	EXPECT_EQ(warning_count(), 1U);
	memory_guard_shutdown();
	EXPECT_FALSE(memory_guard_background_paused());
	EXPECT_EQ(warning_count(), 0U);
	g_signal_emit_by_name(monitor, "low-memory-warning", G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL);
	while (g_main_context_iteration(nullptr, FALSE)) {}
	EXPECT_FALSE(memory_guard_background_paused());
	memory_guard_init();
	auto *pending_owner = gtk_application_window_new(app);
	int pending_calls = 0;
	memory_guard_register(pending_owner, "Pending test operation", [&]() { ++pending_calls; });
	g_signal_emit_by_name(monitor, "low-memory-warning", G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL);
	memory_guard_shutdown();
	while (g_main_context_iteration(nullptr, FALSE)) {}
	EXPECT_EQ(pending_calls, 0);
	gtk_window_destroy(GTK_WINDOW(pending_owner));
}

TEST_F(PartialLayoutConfig, MemoryGuardLowerLevelsPreserveForegroundWork)
{
	struct Restore
	{
		gboolean read_ahead = options->image.enable_read_ahead;
		~Restore() { memory_guard_shutdown(); options->image.enable_read_ahead = read_ahead; }
	} restore;
	options->image.enable_read_ahead = TRUE;
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 32, 24);
	gdk_pixbuf_fill(pixels, 0x4080c0ff);
	image_change_pixbuf(layout->image, pixels, 1.0, FALSE);
	g_autofree gchar *path = g_build_filename(directory, "queued.png", nullptr);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
	struct Remove { const gchar *path; ~Remove() { g_unlink(path); } } remove{path};
	auto queued = FileData::new_simple(path);
	g_autoptr(FileDataList) files = g_list_append(nullptr, file_data_ref(queued));
	memory_guard_init();
	g_autoptr(GMemoryMonitor) monitor = g_memory_monitor_dup_default();
	int cancellations = 0;
	memory_guard_register(layout->window, "Test foreground operation", [&]() { ++cancellations; });
	for (int level : {static_cast<int>(G_MEMORY_MONITOR_WARNING_LEVEL_LOW),
	                  G_MEMORY_MONITOR_WARNING_LEVEL_MEDIUM - 1,
	                  static_cast<int>(G_MEMORY_MONITOR_WARNING_LEVEL_MEDIUM),
	                  G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL - 1})
		{
		SCOPED_TRACE(level);
		image_prebuffer_set_list(layout->image, files);
		ASSERT_NE(layout->image->read_ahead_queue, nullptr);
		g_clear_object(&layout->image->il);
		layout->image->il = image_loader_new(queued);
		auto *active = layout->image->il;
		g_signal_emit_by_name(monitor, "low-memory-warning", static_cast<GMemoryMonitorWarningLevel>(level));
		// The guard's high-priority source runs before deferred image work.
		ASSERT_TRUE(g_main_context_iteration(nullptr, FALSE));
		EXPECT_EQ(cancellations, 0);
		EXPECT_FALSE(memory_guard_background_paused());
		EXPECT_EQ(layout->image->il, active);
		EXPECT_EQ(image_get_pixbuf(layout->image), pixels);
		EXPECT_EQ(layout->image->read_ahead_queue != nullptr, level < G_MEMORY_MONITOR_WARNING_LEVEL_MEDIUM);
		}
}

TEST_F(PartialLayoutConfig, MemoryGuardDismissalAllowsNewWork)
{
	gtk_window_present(GTK_WINDOW(layout->window));
	ASSERT_TRUE(wait_layout([&]() { return gtk_widget_get_mapped(layout->image->widget); }));
	memory_guard_init();
	struct Shutdown { ~Shutdown() { memory_guard_shutdown(); } } shutdown;
	g_autoptr(GMemoryMonitor) monitor = g_memory_monitor_dup_default();
	int cancellations = 0;
	memory_guard_register(layout->window, "Test operation", [&]() { ++cancellations; });
	g_signal_emit_by_name(monitor, "low-memory-warning", G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL);
	ASSERT_TRUE(wait_layout([&]() { return memory_guard_background_paused(); }));
	EXPECT_EQ(cancellations, 1);
	// A lower warning is not evidence of recovery from the critical warning.
	g_signal_emit_by_name(monitor, "low-memory-warning", G_MEMORY_MONITOR_WARNING_LEVEL_LOW);
	while (g_main_context_iteration(nullptr, FALSE)) {}
	EXPECT_TRUE(memory_guard_background_paused());
	EXPECT_EQ(cancellations, 1);
	GtkWindow *warning = nullptr;
	for (GList *work = gtk_application_get_windows(app); work; work = work->next)
		{
		auto *window = GTK_WINDOW(work->data);
		const auto *title = gtk_window_get_title(window);
		if (title && g_str_has_prefix(title, "Operations stopped: memory is low")) warning = window;
		}
	ASSERT_NE(warning, nullptr);
	gtk_window_close(warning);
	ASSERT_TRUE(wait_layout([&]() { return !memory_guard_background_paused(); }));
	// A newly requested image load can start after the warning is dismissed.
	g_autofree gchar *path = g_build_filename(directory, "new-image.png", nullptr);
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 32, 24);
	gdk_pixbuf_fill(pixels, 0x4080c0ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
	struct Remove { const gchar *path; ~Remove() { g_unlink(path); } } remove{path};
	auto fd = FileData::new_simple(path);
	image_change_fd(layout->image, fd, 1.0);
	ASSERT_TRUE(wait_layout([&]() { return !layout->image->il && image_get_pixbuf(layout->image); }));
	EXPECT_EQ(gdk_pixbuf_get_width(image_get_pixbuf(layout->image)), 32);
	EXPECT_EQ(cancellations, 1);
}

TEST_F(PartialLayoutConfig, MemoryGuardCancelsReadAheadAndPreservesDisplayedPixels)
{
	struct Restore
	{
		gboolean read_ahead = options->image.enable_read_ahead;
		~Restore() { memory_guard_shutdown(); options->image.enable_read_ahead = read_ahead; }
	} restore;
	options->image.enable_read_ahead = TRUE;
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 320, 240);
	gdk_pixbuf_fill(pixels, 0x4080c0ff);
	image_change_pixbuf(layout->image, pixels, 1.0, FALSE);
	g_autofree gchar *path = g_build_filename(directory, "queued.png", nullptr);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
	struct Remove { const gchar *path; ~Remove() { g_unlink(path); } } remove{path};
	auto queued = FileData::new_simple(path);
	g_autoptr(FileDataList) files = g_list_append(nullptr, file_data_ref(queued));
	image_prebuffer_set_list(layout->image, files);
	ASSERT_NE(layout->image->read_ahead_queue, nullptr);
	memory_guard_init();
	g_autoptr(GMemoryMonitor) monitor = g_memory_monitor_dup_default();
	g_signal_emit_by_name(monitor, "low-memory-warning", G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL);
	ASSERT_TRUE(wait_layout([&]() { return memory_guard_background_paused(); }));
	EXPECT_EQ(layout->image->read_ahead_queue, nullptr);
	EXPECT_EQ(layout->image->read_ahead_il, nullptr);
	EXPECT_EQ(layout->image->read_ahead_idle_id, 0U);
	EXPECT_EQ(image_get_pixbuf(layout->image), pixels);
}

TEST_F(PartialLayoutConfig, MemoryGuardStopsSearchAndKeepsDisplayedResults)
{
	struct Files
	{
		std::vector<std::string> paths;
		~Files() { for (const auto &path : paths) g_unlink(path.c_str()); }
	} files;
	for (int i = 0; i < 1000; ++i)
		{
		const auto path = std::string(directory) + "/image-" + std::to_string(i) + ".jpg";
		ASSERT_TRUE(g_file_set_contents(path.c_str(), "", 0, nullptr));
		files.paths.push_back(path);
		}
	auto dir = FileData::new_dir(directory);
	search_new(dir, nullptr);
	std::unique_ptr<GtkWindow, decltype(&gtk_window_close)> search(window_with_action("search-win-window-close"), gtk_window_close);
	ASSERT_NE(search, nullptr);
	memory_guard_init();
	struct Shutdown { ~Shutdown() { memory_guard_shutdown(); } } shutdown;
	g_autoptr(GMemoryMonitor) monitor = g_memory_monitor_dup_default();
	auto *view = find_widget(GTK_WIDGET(search.get()), GTK_TYPE_COLUMN_VIEW);
	auto *stop = find_widget(GTK_WIDGET(search.get()), GTK_TYPE_BUTTON, "Stop");
	ASSERT_NE(view, nullptr);
	ASSERT_NE(stop, nullptr);
	auto *model = G_LIST_MODEL(gtk_column_view_get_model(GTK_COLUMN_VIEW(view)));
	struct Interrupt
	{
		GMemoryMonitor *monitor;
		GListModel *model;
		GtkWidget *stop;
		guint count = 0;
	} interrupt{monitor, model, stop};
	guint timer = g_timeout_add(1, +[](gpointer data) -> gboolean
		{
		auto *interruption = static_cast<Interrupt *>(data);
		const guint count = g_list_model_get_n_items(interruption->model);
		if (!count || !gtk_widget_get_sensitive(interruption->stop)) return G_SOURCE_CONTINUE;
		interruption->count = count;
		g_signal_emit_by_name(interruption->monitor, "low-memory-warning", G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL);
		return G_SOURCE_REMOVE;
		}, &interrupt);
	ASSERT_TRUE(gtk_widget_activate_action(GTK_WIDGET(search.get()), "win.search-win-search-start", nullptr));
	const bool stopped = wait_layout([&]() { return memory_guard_background_paused(); });
	if (!interrupt.count) g_source_remove(timer);
	ASSERT_TRUE(stopped);
	EXPECT_GT(interrupt.count, 0U);
	EXPECT_FALSE(gtk_widget_get_sensitive(stop));
	EXPECT_EQ(g_list_model_get_n_items(model), interrupt.count);
}

TEST_F(PartialLayoutConfig, NewDefaultWindowInheritsTheDisplayedFolder)
{
	ASSERT_TRUE(layout_set_path(layout, directory));
	g_autofree gchar *working_directory = get_current_dir();
	ASSERT_STRNE(directory, working_directory);
	auto *other = layout_new_from_default();
	ASSERT_NE(other, nullptr);
	EXPECT_STREQ(layout_get_path(other), directory);
	// Callers opening an explicit destination can still override the inherited path.
	g_autofree gchar *destination = g_build_filename(directory, "destination", nullptr);
	ASSERT_EQ(g_mkdir(destination, 0700), 0);
	EXPECT_TRUE(layout_set_path(other, destination));
	EXPECT_STREQ(layout_get_path(other), destination);
	layout_free(other);
	g_rmdir(destination);
	expect_preserved();
}

TEST_F(PartialLayoutConfig, NewWindowStillUsesDefaultLayoutOptions)
{
	const gchar *names[] = {"home_path", "startup_path", nullptr};
	const gchar *values[] = {directory, "2", nullptr};
	auto *other = layout_new_from_config(names, values, FALSE);
	ASSERT_NE(other, nullptr);
	EXPECT_EQ(other->options.style, 0);
	EXPECT_STREQ(other->options.order, "123");
	EXPECT_FALSE(other->options.show_info_pixel);
	EXPECT_TRUE(other->options.animate);
	layout_free(other);
	expect_preserved();
}

} // namespace
