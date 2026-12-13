/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "gtest/gtest.h"

#include "compat.h"
#include "dnd.h"
#include "filedata.h"
#include "history-list.h"
#include "options.h"
#include "path-availability.h"
#include "shortcuts.h"
#include "ui-bookmark.h"
#include "ui-menu.h"

namespace
{

/* Returns the buttons of a bookmark list in display order */
std::vector<GtkWidget *> bookmark_buttons(GtkWidget *bookmarks)
{
	auto *box = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(bookmarks));
	if (GTK_IS_VIEWPORT(box)) box = gtk_viewport_get_child(GTK_VIEWPORT(box));
	auto *items = gtk_widget_get_first_child(box);

	std::vector<GtkWidget *> buttons;
	if (GTK_IS_FLOW_BOX(items))
		{
		for (gint i = 0; auto *child = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(items), i); ++i)
			{
			buttons.push_back(gtk_flow_box_child_get_child(child));
			}
		return buttons;
		}

	for (auto *child = items ? gtk_widget_get_first_child(items) : nullptr; child; child = gtk_widget_get_next_sibling(child))
		{
		buttons.push_back(child);
		}

	return buttons;
}

bool wait_availability(const std::function<bool()> &ready)
{
	const auto deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
	while (g_get_monotonic_time() < deadline)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		if (ready()) return true;
		g_usleep(1000);
		}
	return false;
}

/* Dispatches pending events for @a duration microseconds */
void run_main_loop(gint64 duration)
{
	const auto deadline = g_get_monotonic_time() + duration;
	while (g_get_monotonic_time() < deadline)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_usleep(1000);
		}
}

TEST(PathAvailability, ReplacedAndDestroyedTargetsDoNotReceiveCallbacks)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	guint discarded = 0;
	guint delivered = 0;
	g_autoptr(GtkWidget) target = gtk_button_new();
	g_object_ref_sink(target);
	path_availability_check(target, g_get_tmp_dir(), [&](GtkWidget *, bool) { ++discarded; });
	path_availability_check(target, g_get_tmp_dir(), [&](GtkWidget *, bool available)
		{
		EXPECT_TRUE(available);
		++delivered;
		});
	ASSERT_TRUE(wait_availability([&]() { return delivered == 1; }));
	EXPECT_EQ(discarded, 0U);
	path_availability_check(target, g_get_tmp_dir(), [&](GtkWidget *, bool) { ++discarded; });
	g_clear_object(&target);
	g_autoptr(GtkWidget) barrier = gtk_button_new();
	g_object_ref_sink(barrier);
	path_availability_check(barrier, g_get_tmp_dir(), [&](GtkWidget *, bool) { ++delivered; });
	ASSERT_TRUE(wait_availability([&]() { return delivered == 2; }));
	EXPECT_EQ(discarded, 0U);
}

TEST(BookmarkDestination, UnavailableShortcutsRemainEditableAndRecover)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	constexpr const char *key = "test_unavailable_shortcuts";
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-availability-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *missing = g_build_filename(directory, "missing", nullptr);
	g_autofree gchar *regular = g_build_filename(directory, "collection.gqv", nullptr);
	ASSERT_TRUE(g_file_set_contents(regular, "test", -1, nullptr));
	history_list_free_key(key);
	g_autofree gchar *entry = g_strconcat("Missing[path]", missing, nullptr);
	history_list_add_to_key(key, entry, 0);
	guint activations = 0;
	auto *bookmarks = bookmark_list_new(key, [&](const gchar *) { ++activations; });
	bookmark_list_set_no_defaults(bookmarks, TRUE);
	bookmark_list_add(bookmarks, "Collection", regular);
	bookmark_list_set_check_availability(bookmarks, TRUE);
	auto *window = gtk_window_new();
	gtk_window_set_child(GTK_WINDOW(window), bookmarks);
	gtk_window_present(GTK_WINDOW(window));
	const auto buttons = bookmark_buttons(bookmarks);
	ASSERT_EQ(buttons.size(), 2U);
	auto *missing_button = buttons[0];
	auto *available_button = buttons[1];
	ASSERT_TRUE(wait_availability([&]()
		{
		return gtk_widget_get_mapped(bookmarks) &&
		       gtk_widget_get_opacity(gtk_button_get_child(GTK_BUTTON(available_button))) > 0.9 &&
		       g_object_get_data(G_OBJECT(missing_button), "destination-unavailable");
		}));
	EXPECT_TRUE(gtk_widget_is_sensitive(missing_button)); // Context menu remains available.
	EXPECT_LT(gtk_widget_get_opacity(gtk_button_get_child(GTK_BUTTON(missing_button))), 0.6);
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), missing);
	g_signal_emit_by_name(missing_button, "clicked");
	g_signal_emit_by_name(available_button, "clicked");
	ASSERT_TRUE(wait_availability([&]() { return activations == 1; }));
	// A temporarily absent destination can return without rebuilding or reordering.
	ASSERT_EQ(g_mkdir(missing, 0700), 0);
	bookmark_list_refresh_availability(bookmarks);
	ASSERT_TRUE(wait_availability([&]()
		{
		return gtk_widget_get_opacity(gtk_button_get_child(GTK_BUTTON(missing_button))) > 0.9;
		}));
	g_signal_emit_by_name(missing_button, "clicked");
	ASSERT_TRUE(wait_availability([&]() { return activations == 2; }));
	gtk_window_destroy(GTK_WINDOW(window));
	EXPECT_NE(history_list_find_by_key(key), nullptr);
	history_list_free_key(key);
	g_unlink(regular);
	g_rmdir(missing);
	g_rmdir(directory);
}

TEST(BookmarkDestination, DropDeliveryPreservesContextAndRejectsClosedWindows)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	constexpr const gchar *key = "test_bookmark_drop";
	history_list_free_key(key);
	g_autoptr(GtkWidget) bookmarks = bookmark_list_new(key, nullptr);
	g_object_ref_sink(bookmarks);
	auto *window = gtk_window_new();
	gtk_window_set_child(GTK_WINDOW(window), bookmarks);
	guint deliveries = 0;
	bookmark_list_set_drop_func(bookmarks, [&](const gchar *path, GList *, const BookmarkDropInfo &info)
		{
		++deliveries;
		EXPECT_STREQ(path, "/tmp/bookmark-target");
		EXPECT_EQ(info.action, GDK_ACTION_MOVE);
		EXPECT_EQ(info.allowed_actions, GDK_ACTION_MOVE);
		EXPECT_EQ(info.position.x, 17);
		EXPECT_EQ(info.position.y, 23);
		return GDK_ACTION_MOVE;
		});
	gtk_window_present(GTK_WINDOW(window));
	for (int i = 0; i < 1000 && !gtk_widget_get_mapped(bookmarks); ++i)
		{
		g_main_context_iteration(nullptr, FALSE);
		g_usleep(1000);
		}
	GList files{nullptr, nullptr, nullptr};
	BookmarkDropInfo info{bookmarks, GDK_ACTION_MOVE, GDK_ACTION_MOVE, {17, 23}};
	EXPECT_EQ(bookmark_list_receive_drop("/tmp/bookmark-target", &files, info), GDK_ACTION_MOVE);
	EXPECT_EQ(deliveries, 1U);
	gtk_window_destroy(GTK_WINDOW(window));
	// Match asynchronous delivery after the owning window has been destroyed.
	EXPECT_EQ(bookmark_list_receive_drop("/tmp/bookmark-target", &files, info), GDK_ACTION_NONE);
	EXPECT_EQ(deliveries, 1U);
	history_list_free_key(key);
}

TEST(BookmarkDestination, HighlightSurvivesRefreshAndModeChanges)
{
	if (!gtk_init_check() || !gdk_display_get_default())
		{
		GTEST_SKIP() << "Requires a working GTK display";
		}

	constexpr const gchar *collections_key = "test_collection_destination";
	constexpr const gchar *folders_key = "test_folder_destination";
	history_list_free_key(collections_key);
	history_list_free_key(folders_key);
	history_list_add_to_key(collections_key, "First[path]/tmp/first.gqv", 0);
	g_autoptr(GtkWidget) bookmarks = bookmark_list_new(collections_key, nullptr);
	g_object_ref_sink(bookmarks);
	bookmark_list_set_no_defaults(bookmarks, TRUE);
	history_list_free_key(collections_key);
	bookmark_list_add(bookmarks, "First", "/tmp/first.gqv");
	bookmark_list_add(bookmarks, "Second", "/tmp/second.gqv");

	EXPECT_EQ(bookmark_list_get_selected_path(bookmarks), nullptr);
	bookmark_list_set_selected_path(bookmarks, "/tmp/first.gqv");
	EXPECT_STREQ(bookmark_list_get_selected_path(bookmarks), "/tmp/first.gqv");

	// Adding another entry rebuilds the buttons without losing the destination.
	bookmark_list_add(bookmarks, "Third", "/tmp/third.gqv");
	guint highlighted = 0;
	for (GtkWidget *child : bookmark_buttons(bookmarks))
		{
		if (gtk_widget_has_css_class(child, "suggested-action")) highlighted++;
		}
	EXPECT_EQ(highlighted, 1U);
	EXPECT_STREQ(bookmark_list_get_selected_path(bookmarks), "/tmp/first.gqv");

	// Changing the highlight style restyles the highlighted entry only.
	bookmark_list_set_selected_style(bookmarks, "test-current");
	const auto buttons = bookmark_buttons(bookmarks);
	for (guint i = 0; i < buttons.size(); i++)
		{
		const bool first = g_strcmp0(bookmark_list_get_path_at_index(bookmarks, i), "/tmp/first.gqv") == 0;
		EXPECT_EQ(gtk_widget_has_css_class(buttons[i], "test-current"), first);
		EXPECT_EQ(gtk_widget_has_css_class(buttons[i], "flat"), !first);
		EXPECT_FALSE(gtk_widget_has_css_class(buttons[i], "suggested-action"));
		}
	bookmark_list_set_selected_style(bookmarks, "suggested-action");

	bookmark_list_set_selected_path(bookmarks, "/tmp/second.gqv");
	bookmark_list_set_key(bookmarks, folders_key);
	EXPECT_EQ(bookmark_list_get_selected_path(bookmarks), nullptr);
	bookmark_list_set_key(bookmarks, collections_key);
	EXPECT_STREQ(bookmark_list_get_selected_path(bookmarks), "/tmp/second.gqv");

	// A removed destination must no longer be usable by the shortcut.
	history_list_free_key(collections_key);
	bookmark_list_add(bookmarks, "First", "/tmp/first.gqv");
	EXPECT_EQ(bookmark_list_get_selected_path(bookmarks), nullptr);
	history_list_free_key(collections_key);
	history_list_free_key(folders_key);
}

TEST(BookmarkDestination, NumbersMatchVisibleOrderAndStopAtNine)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	constexpr const gchar *key = "test_numbered_destinations";
	history_list_free_key(key);
	history_list_add_to_key(key, "Seed[path]/tmp/numbered-seed", 0);
	g_autoptr(GtkWidget) bookmarks = bookmark_list_new(key, nullptr);
	g_object_ref_sink(bookmarks);
	bookmark_list_set_no_defaults(bookmarks, TRUE);
	history_list_free_key(key);
	bookmark_list_set_numbered(bookmarks, TRUE);
	for (guint i = 1; i <= 10; ++i)
		{
		g_autofree gchar *name = g_strdup_printf("Folder %u", i);
		g_autofree gchar *path = g_strdup_printf("/tmp/numbered-destination-%u", i);
		bookmark_list_add(bookmarks, name, path);
		}
	guint position = 0;
	for (auto *button : bookmark_buttons(bookmarks))
		{
		++position;
		auto *contents = gtk_button_get_child(GTK_BUTTON(button));
		auto *label = gtk_widget_get_next_sibling(gtk_widget_get_first_child(contents));
		g_autofree gchar *expected = position <= 9 ? g_strdup_printf("%u", position) : g_strdup_printf("Folder %u", position);
		ASSERT_TRUE(GTK_IS_LABEL(label));
		EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(label)), expected);
		g_autofree gchar *path = g_strdup_printf("/tmp/numbered-destination-%u", position);
		EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, position - 1), path);
		}
	EXPECT_EQ(position, 10U);
	EXPECT_EQ(bookmark_list_get_path_at_index(bookmarks, 10), nullptr);
	// Reordering history changes both the visible numbers and indexed targets.
	history_list_free_key(key);
	bookmark_list_add(bookmarks, "Last first", "/tmp/numbered-destination-10");
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), "/tmp/numbered-destination-10");
	history_list_free_key(key);
}

TEST(BookmarkDestination, CtrlClickSelectsWithoutActivating)
{
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (!xdotool || !g_getenv("DISPLAY") || !gtk_init_check())
		{
		GTEST_SKIP() << "Requires xdotool and an X display";
		}

	constexpr const gchar *key = "test_collection_ctrl_click";
	history_list_free_key(key);
	history_list_add_to_key(key, "Collection[path]/tmp/click.gqv", 0);
	guint activations = 0;
	GtkWidget *bookmarks = bookmark_list_new(key, [&activations](const gchar *) { activations++; });
	bookmark_list_set_select_only_on_ctrl(bookmarks, TRUE);
	GtkWidget *window = gtk_window_new();
	gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
	gtk_window_set_title(GTK_WINDOW(window), "Geeqie bookmark Ctrl click test");
	gtk_window_set_default_size(GTK_WINDOW(window), 300, 150);
	gtk_window_set_child(GTK_WINDOW(window), bookmarks);
	gtk_window_present(GTK_WINDOW(window));

	const auto drain_events = []()
	{
		const gint64 deadline = g_get_monotonic_time() + 200 * G_TIME_SPAN_MILLISECOND;
		while (g_get_monotonic_time() < deadline)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
	};
	drain_events();

	const auto click = [&](gboolean control)
	{
		const gchar *plain_args[] = {xdotool, "search", "--name", "^Geeqie bookmark Ctrl click test$",
		                             "mousemove", "--window", "%1", "40", "15", "click", "1", nullptr};
		const gchar *control_args[] = {xdotool, "search", "--name", "^Geeqie bookmark Ctrl click test$",
		                               "mousemove", "--window", "%1", "40", "15", "keydown", "ctrl",
		                               "click", "1", "keyup", "ctrl", nullptr};
		gint status = 0;
		EXPECT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(control ? control_args : plain_args),
		                         nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr, &status, nullptr));
		EXPECT_TRUE(g_spawn_check_wait_status(status, nullptr));
		drain_events();
	};

	click(TRUE);
	EXPECT_STREQ(bookmark_list_get_selected_path(bookmarks), "/tmp/click.gqv");
	EXPECT_EQ(activations, 0U);
	click(FALSE);
	EXPECT_EQ(activations, 1U);

	// Folder bookmarks retain their ordinary Ctrl+click activation behavior.
	bookmark_list_set_select_only_on_ctrl(bookmarks, FALSE);
	click(TRUE);
	EXPECT_EQ(activations, 2U);
	gtk_window_destroy(GTK_WINDOW(window));
	history_list_free_key(key);
}

TEST(BookmarkDestination, DoubleClickOpensImage)
{
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (!xdotool || !g_getenv("DISPLAY") || !gtk_init_check())
		{
		GTEST_SKIP() << "Requires xdotool and an X display";
		}

	g_autofree gchar *directory = g_dir_make_tmp("geeqie-icon-activate-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *image = g_build_filename(directory, "icon.png", nullptr);
	g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);
	gdk_pixbuf_fill(pixbuf, 0x336699ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixbuf, image, "png", nullptr, nullptr));

	constexpr const gchar *key = "test_icon_double_click";
	history_list_free_key(key);
	g_autofree gchar *entry = g_strconcat("Folder[path]", directory, "[icon]", image, nullptr);
	history_list_add_to_key(key, entry, 0);
	guint activations = 0;
	std::vector<std::string> opened;
	GtkWidget *bookmarks = bookmark_list_new(key, [&activations](const gchar *) { activations++; });
	bookmark_list_set_image_activate_func(bookmarks, [&opened](const gchar *path) { opened.emplace_back(path); });
	GtkWidget *window = gtk_window_new();
	gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
	gtk_window_set_title(GTK_WINDOW(window), "Geeqie bookmark double click test");
	gtk_window_set_default_size(GTK_WINDOW(window), 300, 150);
	gtk_window_set_child(GTK_WINDOW(window), bookmarks);
	gtk_window_present(GTK_WINDOW(window));
	run_main_loop(200 * G_TIME_SPAN_MILLISECOND);

	const auto double_click = [&]()
	{
		const gchar *args[] = {xdotool, "search", "--name", "^Geeqie bookmark double click test$",
		                       "mousemove", "--window", "%1", "40", "15",
		                       "click", "--repeat", "2", "--delay", "50", "1", nullptr};
		gint status = 0;
		EXPECT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args),
		                         nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr, &status, nullptr));
		EXPECT_TRUE(g_spawn_check_wait_status(status, nullptr));
		run_main_loop(200 * G_TIME_SPAN_MILLISECOND);
	};

	// The first click opens the destination, the second one the icon image.
	double_click();
	EXPECT_EQ(activations, 1U);
	ASSERT_EQ(opened.size(), 1U);
	EXPECT_EQ(opened[0], image);

	// Without an image icon both clicks open the destination.
	history_list_free_key(key);
	g_autofree gchar *plain_entry = g_strconcat("Folder[path]", directory, nullptr);
	history_list_add_to_key(key, plain_entry, 0);
	bookmark_list_set_key(bookmarks, key);
	run_main_loop(100 * G_TIME_SPAN_MILLISECOND);
	double_click();
	EXPECT_EQ(activations, 3U);
	EXPECT_EQ(opened.size(), 1U);

	// A shortcut to an image opens that image, not its icon image.
	g_autofree gchar *destination = g_build_filename(directory, "destination.png", nullptr);
	ASSERT_TRUE(gdk_pixbuf_save(pixbuf, destination, "png", nullptr, nullptr));
	history_list_free_key(key);
	g_autofree gchar *image_entry = g_strconcat("Image[path]", destination, "[icon]", image, nullptr);
	history_list_add_to_key(key, image_entry, 0);
	bookmark_list_set_key(bookmarks, key);
	run_main_loop(100 * G_TIME_SPAN_MILLISECOND);
	double_click();
	EXPECT_EQ(activations, 4U);
	ASSERT_EQ(opened.size(), 2U);
	EXPECT_EQ(opened[1], destination);

	gtk_window_destroy(GTK_WINDOW(window));
	history_list_free_key(key);
	g_unlink(destination);
	g_unlink(image);
	g_rmdir(directory);
}

/* Returns the widget currently shown as icon of the first bookmark button */
GtkWidget *first_bookmark_icon(GtkWidget *bookmarks)
{
	const auto buttons = bookmark_buttons(bookmarks);
	if (buttons.empty()) return nullptr;
	auto *button = buttons.front();
	auto *icon_box = gtk_widget_get_first_child(gtk_button_get_child(GTK_BUTTON(button)));
	return icon_box ? gtk_widget_get_first_child(icon_box) : nullptr;
}

/* Creates an empty image file whose thumbnail is already loaded */
FileData *image_with_thumbnail(const gchar *path, gint width, gint height)
{
	EXPECT_TRUE(g_file_set_contents(path, "", 0, nullptr));
	FileData *fd = file_data_new_group(path);
	g_clear_object(&fd->thumb_pixbuf);
	fd->thumb_pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, height);
	gdk_pixbuf_fill(fd->thumb_pixbuf, 0xff0000ff);
	return fd;
}

/* Folder icons come from the icon theme, at the requested size */
bool is_folder_icon(GtkWidget *icon, gint size)
{
	return GTK_IS_IMAGE(icon)
	    && gtk_image_get_storage_type(GTK_IMAGE(icon)) == GTK_IMAGE_GICON
	    && gtk_image_get_pixel_size(GTK_IMAGE(icon)) == size;
}

/* Image icons are textures, unlike theme icons */
bool shows_image(GtkWidget *icon)
{
	return GTK_IS_IMAGE(icon) && gtk_image_get_storage_type(GTK_IMAGE(icon)) == GTK_IMAGE_PAINTABLE;
}

/* Checks that a red thumbnail is shown in a square texture rendered at the display scale,
 * with transparent bands on the short sides */
void expect_fitted_icon(GtkWidget *icon, gint size, bool wide)
{
	ASSERT_TRUE(GTK_IS_IMAGE(icon));
	ASSERT_EQ(gtk_image_get_storage_type(GTK_IMAGE(icon)), GTK_IMAGE_PAINTABLE);
	EXPECT_EQ(gtk_image_get_pixel_size(GTK_IMAGE(icon)), size);

	auto *texture = GDK_TEXTURE(gtk_image_get_paintable(GTK_IMAGE(icon)));
	const gint side = gdk_texture_get_width(texture);
	ASSERT_EQ(gdk_texture_get_height(texture), side);
	ASSERT_GE(side, size);
	EXPECT_EQ(side % size, 0);

	std::vector<guchar> pixels(static_cast<size_t>(side) * side * 4);
	gdk_texture_download(texture, pixels.data(), side * 4);
	const auto alpha = [&](gint x, gint y) { return pixels[((y * side) + x) * 4 + 3]; };

	const gint center = side / 2;
	EXPECT_EQ(alpha(center, center), 255);
	EXPECT_EQ(wide ? alpha(center, 0) : alpha(0, center), 0);
	EXPECT_EQ(wide ? alpha(0, center) : alpha(center, 0), 255);
}

TEST(BookmarkIcon, LastViewedImageIconFitsAndFollowsViewing)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	const gint image_limit = options->recent_folder_image_list_maxsize;
	options->recent_folder_image_list_maxsize = 10;
	HistoryList saved_images;
	if (auto *items = history_list_find_by_key("image_list")) saved_images = *items;
	history_list_free_key("image_list");

	g_autofree gchar *directory = g_dir_make_tmp("geeqie-bookmark-icon-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *wide_path = g_build_filename(directory, "wide.jpg", nullptr);
	g_autofree gchar *tall_path = g_build_filename(directory, "tall.jpg", nullptr);
	FileData *wide = image_with_thumbnail(wide_path, 40, 20);
	FileData *tall = image_with_thumbnail(tall_path, 20, 40);

	constexpr const gchar *key = "test_last_image_icon";
	history_list_free_key(key);
	g_autofree gchar *entry = g_strdup_printf("Folder[path]%s[icon][last-image]", directory);
	history_list_add_to_key(key, entry, 0);
	g_autoptr(GtkWidget) bookmarks = bookmark_list_new(key, nullptr);
	g_object_ref_sink(bookmarks);
	bookmark_list_set_no_defaults(bookmarks, TRUE);

	// Unknown last image keeps the folder icon.
	EXPECT_TRUE(is_folder_icon(first_bookmark_icon(bookmarks), 16));

	// Viewing an image updates the icon, fitted into the square with transparent bands.
	image_chain_append_end(wide_path);
	expect_fitted_icon(first_bookmark_icon(bookmarks), 16, true);

	image_chain_append_end(tall_path);
	expect_fitted_icon(first_bookmark_icon(bookmarks), 16, false);

	// Changing the icon size re-renders the icons at the new size.
	bookmark_list_set_icon_size(bookmarks, 48);
	EXPECT_EQ(bookmark_list_get_icon_size(bookmarks), 48);
	ASSERT_TRUE(wait_availability([&]() { return shows_image(first_bookmark_icon(bookmarks)); }));
	expect_fitted_icon(first_bookmark_icon(bookmarks), 48, false);

	// Rebuilding the list keeps the size and shows the remembered image when idle.
	bookmark_list_set_key(bookmarks, key);
	EXPECT_TRUE(is_folder_icon(first_bookmark_icon(bookmarks), 48));
	ASSERT_TRUE(wait_availability([&]() { return shows_image(first_bookmark_icon(bookmarks)); }));
	expect_fitted_icon(first_bookmark_icon(bookmarks), 48, false);

	// A deleted last image falls back to the folder icon.
	g_unlink(tall_path);
	bookmark_list_set_key(bookmarks, key);
	run_main_loop(G_TIME_SPAN_MILLISECOND * 100);
	EXPECT_TRUE(is_folder_icon(first_bookmark_icon(bookmarks), 48));

	history_list_free_key(key);
	file_data_unref(wide);
	file_data_unref(tall);
	options->recent_folder_image_list_maxsize = image_limit;
	history_list_free_key("image_list");
	for (auto work = saved_images.crbegin(); work != saved_images.crend(); ++work)
		{
		history_list_add_to_key("image_list", work->c_str(), 0);
		}
	g_unlink(wide_path);
	g_rmdir(directory);
}

TEST(BookmarkIcon, LastViewedImageWaitsForAvailableDestination)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	const gint image_limit = options->recent_folder_image_list_maxsize;
	options->recent_folder_image_list_maxsize = 10;
	HistoryList saved_images;
	if (auto *items = history_list_find_by_key("image_list")) saved_images = *items;
	history_list_free_key("image_list");

	g_autofree gchar *directory = g_dir_make_tmp("geeqie-bookmark-icon-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *image_path = g_build_filename(directory, "image.jpg", nullptr);
	FileData *image = image_with_thumbnail(image_path, 40, 20);
	image_chain_append_end(image_path);

	constexpr const gchar *key = "test_last_image_availability";
	history_list_free_key(key);
	g_autofree gchar *entry = g_strdup_printf("Folder[path]%s[icon][last-image]", directory);
	history_list_add_to_key(key, entry, 0);

	// Building the list does not access the destination, which may be an unresponsive mount.
	g_autoptr(GtkWidget) bookmarks = bookmark_list_new(key, nullptr);
	g_object_ref_sink(bookmarks);
	EXPECT_TRUE(is_folder_icon(first_bookmark_icon(bookmarks), 16));
	bookmark_list_set_no_defaults(bookmarks, TRUE);
	bookmark_list_set_check_availability(bookmarks, TRUE);
	EXPECT_TRUE(is_folder_icon(first_bookmark_icon(bookmarks), 16));

	// The image is shown once the destination is known to be available.
	ASSERT_TRUE(wait_availability([&]() { return shows_image(first_bookmark_icon(bookmarks)); }));
	expect_fitted_icon(first_bookmark_icon(bookmarks), 16, true);

	// Later checks of an available destination keep the image.
	bookmark_list_refresh_availability(bookmarks);
	run_main_loop(G_TIME_SPAN_MILLISECOND * 200);
	expect_fitted_icon(first_bookmark_icon(bookmarks), 16, true);

	history_list_free_key(key);
	file_data_unref(image);
	options->recent_folder_image_list_maxsize = image_limit;
	history_list_free_key("image_list");
	for (auto work = saved_images.crbegin(); work != saved_images.crend(); ++work)
		{
		history_list_add_to_key("image_list", work->c_str(), 0);
		}
	g_unlink(image_path);
	g_rmdir(directory);
}

TEST(BookmarkGrid, ReflowsKeepsOrderAndMovesEntries)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	constexpr const gchar *key = "test_bookmark_grid";
	history_list_free_key(key);
	history_list_add_to_key(key, "Seed[path]/tmp/grid-seed", 0);
	auto *bookmarks = bookmark_list_new(key, nullptr);
	bookmark_list_set_no_defaults(bookmarks, TRUE);
	history_list_free_key(key);
	bookmark_list_set_numbered(bookmarks, TRUE);
	for (guint i = 1; i <= 4; ++i)
		{
		g_autofree gchar *name = g_strdup_printf("A rather long folder name %u", i);
		g_autofree gchar *path = g_strdup_printf("/tmp/grid-destination-%u", i);
		bookmark_list_add(bookmarks, name, path);
		}
	bookmark_list_set_selected_path(bookmarks, "/tmp/grid-destination-3");

	EXPECT_FALSE(bookmark_list_get_grid(bookmarks));
	bookmark_list_set_grid(bookmarks, TRUE);
	EXPECT_TRUE(bookmark_list_get_grid(bookmarks));

	// Order, numbering, selection and the highlight survive the layout change.
	auto buttons = bookmark_buttons(bookmarks);
	ASSERT_EQ(buttons.size(), 4U);
	for (guint i = 0; i < buttons.size(); ++i)
		{
		g_autofree gchar *path = g_strdup_printf("/tmp/grid-destination-%u", i + 1);
		EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, i), path);
		EXPECT_EQ(gtk_widget_has_css_class(buttons[i], "suggested-action"), i == 2);
		EXPECT_FALSE(gtk_widget_get_focusable(gtk_widget_get_parent(buttons[i])));

		// Names are below the icon, after the position number, and shortened.
		auto *contents = gtk_button_get_child(GTK_BUTTON(buttons[i]));
		ASSERT_EQ(gtk_orientable_get_orientation(GTK_ORIENTABLE(contents)), GTK_ORIENTATION_VERTICAL);
		auto *label_box = gtk_widget_get_next_sibling(gtk_widget_get_first_child(contents));
		auto *number = gtk_widget_get_first_child(label_box);
		auto *name = gtk_widget_get_next_sibling(number);
		ASSERT_TRUE(GTK_IS_LABEL(number));
		ASSERT_TRUE(GTK_IS_LABEL(name));
		g_autofree gchar *expected_number = g_strdup_printf("%u", i + 1);
		EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(number)), expected_number);
		EXPECT_EQ(gtk_label_get_ellipsize(GTK_LABEL(name)), PANGO_ELLIPSIZE_END);
		}
	EXPECT_STREQ(bookmark_list_get_selected_path(bookmarks), "/tmp/grid-destination-3");

	// Entries share rows when the pane is wide enough and wrap when it is narrow.
	auto *window = gtk_window_new();
	gtk_window_set_child(GTK_WINDOW(window), bookmarks);
	gtk_window_set_default_size(GTK_WINDOW(window), 1000, 400);
	gtk_window_present(GTK_WINDOW(window));
	const auto drain_events = []()
	{
		for (int i = 0; i < 200; ++i)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
	};
	drain_events();
	const auto row_of = [&](GtkWidget *button)
	{
		graphene_rect_t bounds;
		EXPECT_TRUE(gtk_widget_compute_bounds(button, bookmarks, &bounds));
		return bounds.origin.y;
	};
	buttons = bookmark_buttons(bookmarks);
	EXPECT_EQ(row_of(buttons[0]), row_of(buttons[3]));

	gtk_window_set_default_size(GTK_WINDOW(window), 1, 400);
	gtk_widget_set_size_request(window, 1, 400);
	gtk_widget_queue_resize(window);
	drain_events();
	EXPECT_LT(row_of(buttons[0]), row_of(buttons[3]));

	// Arrow keys move the focus between entries, as bound by the flow box.
	auto *flow_box = gtk_widget_get_parent(gtk_widget_get_parent(buttons[0]));
	ASSERT_TRUE(GTK_IS_FLOW_BOX(flow_box));
	gtk_widget_grab_focus(buttons[0]);
	const auto move_cursor = [flow_box](GtkMovementStep step, gint count)
	{
		gboolean handled = FALSE;
		g_signal_emit_by_name(flow_box, "move-cursor", step, count, FALSE, FALSE, &handled);
		EXPECT_TRUE(handled);
	};
	// The narrow pane has one entry per row.
	move_cursor(GTK_MOVEMENT_DISPLAY_LINES, 1);
	EXPECT_TRUE(gtk_widget_has_focus(buttons[1]));
	move_cursor(GTK_MOVEMENT_VISUAL_POSITIONS, 1);
	EXPECT_TRUE(gtk_widget_has_focus(buttons[2]));
	move_cursor(GTK_MOVEMENT_BUFFER_ENDS, 1);
	EXPECT_TRUE(gtk_widget_has_focus(buttons[3]));
	// Moving past the last entry keeps the focus.
	move_cursor(GTK_MOVEMENT_DISPLAY_LINES, 1);
	EXPECT_TRUE(gtk_widget_has_focus(buttons[3]));
	move_cursor(GTK_MOVEMENT_DISPLAY_LINES, -2);
	EXPECT_TRUE(gtk_widget_has_focus(buttons[1]));

	// Moving an entry keeps the focus on it at its new position.
	gtk_widget_grab_focus(buttons[1]);
	EXPECT_TRUE(gtk_widget_activate_action(buttons[1], "bookmark.move-down", nullptr));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 2), "/tmp/grid-destination-2");
	buttons = bookmark_buttons(bookmarks);
	EXPECT_TRUE(gtk_widget_has_focus(buttons[2]));

	// Switching back restores the vertical list.
	bookmark_list_set_grid(bookmarks, FALSE);
	buttons = bookmark_buttons(bookmarks);
	ASSERT_EQ(buttons.size(), 4U);
	EXPECT_EQ(gtk_orientable_get_orientation(GTK_ORIENTABLE(gtk_button_get_child(GTK_BUTTON(buttons[0])))), GTK_ORIENTATION_HORIZONTAL);
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 2), "/tmp/grid-destination-2");

	gtk_window_destroy(GTK_WINDOW(window));
	history_list_free_key(key);
}

TEST(BookmarkGrid, UnavailableEntriesSortLastAndRecover)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	constexpr const gchar *key = "test_bookmark_grid_unavailable";
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-grid-availability-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *missing = g_build_filename(directory, "missing", nullptr);
	history_list_free_key(key);
	g_autofree gchar *entry = g_strconcat("Missing[path]", missing, nullptr);
	history_list_add_to_key(key, entry, 0);
	auto *bookmarks = bookmark_list_new(key, nullptr);
	bookmark_list_set_no_defaults(bookmarks, TRUE);
	bookmark_list_add(bookmarks, "Present", directory);
	bookmark_list_set_check_availability(bookmarks, TRUE);
	bookmark_list_set_unavailable_last(bookmarks, true);
	bookmark_list_set_grid(bookmarks, TRUE);
	auto *window = gtk_window_new();
	gtk_window_set_child(GTK_WINDOW(window), bookmarks);
	gtk_window_present(GTK_WINDOW(window));

	// The grid shows the unavailable entry after the available one.
	ASSERT_TRUE(wait_availability([&]()
		{
		return gtk_widget_get_mapped(bookmarks) &&
		       g_strcmp0(bookmark_list_get_path_at_index(bookmarks, 0), directory) == 0;
		}));
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 1), missing);
	auto buttons = bookmark_buttons(bookmarks);
	ASSERT_EQ(buttons.size(), 2U);
	EXPECT_TRUE(g_object_get_data(G_OBJECT(buttons[1]), "destination-unavailable"));

	// Once the destination returns, the saved order is restored.
	ASSERT_EQ(g_mkdir(missing, 0700), 0);
	bookmark_list_refresh_availability(bookmarks);
	ASSERT_TRUE(wait_availability([&]()
		{
		return g_strcmp0(bookmark_list_get_path_at_index(bookmarks, 0), missing) == 0;
		}));
	buttons = bookmark_buttons(bookmarks);
	ASSERT_EQ(buttons.size(), 2U);
	EXPECT_FALSE(g_object_get_data(G_OBJECT(buttons[0]), "destination-unavailable"));

	gtk_window_destroy(GTK_WINDOW(window));
	history_list_free_key(key);
	g_rmdir(missing);
	g_rmdir(directory);
}

TEST(BookmarkGrid, MenuOnRebuiltButtonClosesSafely)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	constexpr const gchar *key = "test_bookmark_grid_menu";
	history_list_free_key(key);
	history_list_add_to_key(key, "First[path]/tmp/grid-menu-first", 0);
	history_list_add_to_key(key, "Second[path]/tmp/grid-menu-second", 0);
	auto *bookmarks = bookmark_list_new(key, nullptr);
	bookmark_list_set_no_defaults(bookmarks, TRUE);
	auto *window = gtk_window_new();
	gtk_window_set_child(GTK_WINDOW(window), bookmarks);
	gtk_window_present(GTK_WINDOW(window));
	const auto drain_events = []()
	{
		for (int i = 0; i < 200; ++i)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
	};
	drain_events();

	for (const gboolean grid : std::initializer_list<gboolean>{TRUE, FALSE})
		{
		// A context menu item closes the menu, then switches the layout.
		g_autoptr(GMenu) menu = g_menu_new();
		auto *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
		popover_set_parent(popover, bookmark_buttons(bookmarks).front());
		popover_popup(popover);
		drain_events();
		gtk_popover_popdown(GTK_POPOVER(popover));
		bookmark_list_set_grid(bookmarks, grid);
		drain_events();
		EXPECT_EQ(bookmark_list_get_grid(bookmarks), grid);
		}

	gtk_window_destroy(GTK_WINDOW(window));
	history_list_free_key(key);
}

TEST(BookmarkDestination, ImageIconDropsPreserveDestinationAndSourceFiles)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	constexpr const char *key = "test_bookmark_icon_drop";
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-icon-drop-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *image_path = g_build_filename(directory, "icon with spaces.png", nullptr);
	g_autofree gchar *replacement_path = g_build_filename(directory, "replacement.png", nullptr);
	g_autofree gchar *text_path = g_build_filename(directory, "not-an-image.txt", nullptr);
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 24, 16);
	gdk_pixbuf_fill(pixels, 0x40a0ffff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, image_path, "png", nullptr, nullptr));
	gdk_pixbuf_fill(pixels, 0xff8030ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, replacement_path, "png", nullptr, nullptr));
	ASSERT_TRUE(g_file_set_contents(text_path, "plain text", -1, nullptr));
	history_list_free_key(key);
	const std::string original = std::string("Destination[path]") + directory + "[icon][last-image]";
	history_list_add_to_key(key, original.c_str(), 0);
	auto *bookmarks = bookmark_list_new(key, nullptr);
	bookmark_list_set_no_defaults(bookmarks, TRUE);
	std::unique_ptr<GtkWindow, decltype(&gtk_window_destroy)> window(GTK_WINDOW(gtk_window_new()), gtk_window_destroy);
	gtk_window_set_child(window.get(), bookmarks);
	gtk_window_present(window.get());
	ASSERT_TRUE(wait_availability([&]() { return gtk_widget_get_mapped(bookmarks); }));

	g_autofree gchar *uri = g_filename_to_uri(image_path, nullptr, nullptr);
	g_autoptr(FileDataList) files = dnd_file_list_from_uri_text(uri);
	ASSERT_NE(files, nullptr);
	auto *button = bookmark_buttons(bookmarks).front();
	EXPECT_EQ(bookmark_receive_icon_drop(button, files), GDK_ACTION_COPY);
	const std::string expected = std::string("Destination[path]") + directory + "[icon]" + image_path;
	ASSERT_NE(history_list_find_by_key(key), nullptr);
	EXPECT_EQ(history_list_find_by_key(key)->front(), expected);
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), directory);
	EXPECT_TRUE(g_file_test(image_path, G_FILE_TEST_IS_REGULAR));

	// Geeqie supplies a typed file list; browsers also supply text/uri-list.
	g_autoptr(GFile) file = g_file_new_for_path(image_path);
	GFile *array[] = {file};
	auto *file_list = gdk_file_list_new_from_array(array, G_N_ELEMENTS(array));
	g_autoptr(FileDataList) typed = dnd_file_list_from_files(file_list);
	g_boxed_free(GDK_TYPE_FILE_LIST, file_list);
	button = bookmark_buttons(bookmarks).front();
	EXPECT_EQ(bookmark_receive_icon_drop(button, typed), GDK_ACTION_COPY);

	// An icon drop asks even when the configured transfer action is Copy.
	history_list_item_change(key, expected.c_str(), original.c_str());
	bookmark_list_set_key(bookmarks, key);
	button = bookmark_buttons(bookmarks).front();
	BookmarkDropInfo info{bookmarks, GDK_ACTION_COPY, GDK_ACTION_COPY, {20, 20}, button};
	ASSERT_EQ(shortcuts_drop_files(directory, files, info), GDK_ACTION_COPY);
	GtkWidget *menu = nullptr;
	for (auto *child = gtk_widget_get_first_child(GTK_WIDGET(window.get())); child; child = gtk_widget_get_next_sibling(child))
		if (g_object_get_data(G_OBJECT(child), "shortcut-drop-data")) menu = child;
	ASSERT_NE(menu, nullptr);
	EXPECT_FALSE(gtk_popover_get_autohide(GTK_POPOVER(menu)));
	ASSERT_TRUE(gtk_widget_activate_action(menu, "shortcut-drop.icon", nullptr));
	EXPECT_EQ(history_list_find_by_key(key)->front(), expected);
	EXPECT_TRUE(g_file_test(image_path, G_FILE_TEST_IS_REGULAR));

	// An existing image icon must remain replaceable through the drop menu.
	g_autofree gchar *replacement_uri = g_filename_to_uri(replacement_path, nullptr, nullptr);
	g_autoptr(FileDataList) replacement = dnd_file_list_from_uri_text(replacement_uri);
	ASSERT_TRUE(wait_availability([&]()
		{
		for (auto *child = gtk_widget_get_first_child(GTK_WIDGET(window.get())); child; child = gtk_widget_get_next_sibling(child))
			if (g_object_get_data(G_OBJECT(child), "shortcut-drop-data")) return false;
		return true;
		}));
	info.icon_target = bookmark_buttons(bookmarks).front();
	info.action = GDK_ACTION_MOVE;
	info.allowed_actions = static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE);
	ASSERT_EQ(shortcuts_drop_files(directory, replacement, info), GDK_ACTION_COPY);
	menu = nullptr;
	for (auto *child = gtk_widget_get_first_child(GTK_WIDGET(window.get())); child; child = gtk_widget_get_next_sibling(child))
		if (g_object_get_data(G_OBJECT(child), "shortcut-drop-data")) menu = child;
	ASSERT_NE(menu, nullptr);
	ASSERT_TRUE(gtk_widget_activate_action(menu, "shortcut-drop.icon", nullptr));
	const std::string replacement_entry = std::string("Destination[path]") + directory + "[icon]" + replacement_path;
	EXPECT_EQ(history_list_find_by_key(key)->front(), replacement_entry);
	EXPECT_STREQ(bookmark_list_get_path_at_index(bookmarks, 0), directory);
	EXPECT_TRUE(g_file_test(replacement_path, G_FILE_TEST_IS_REGULAR));
	// Restore the first icon for the rejection checks below.
	button = bookmark_buttons(bookmarks).front();
	EXPECT_EQ(bookmark_receive_icon_drop(button, files), GDK_ACTION_COPY);

	// Invalid, multiple, read-only and no-longer-visible targets cannot change the icon.
	g_autofree gchar *text_uri = g_filename_to_uri(text_path, nullptr, nullptr);
	g_autoptr(FileDataList) text_files = dnd_file_list_from_uri_text(text_uri);
	button = bookmark_buttons(bookmarks).front();
	EXPECT_EQ(bookmark_receive_icon_drop(button, text_files), GDK_ACTION_NONE);
	EXPECT_EQ(bookmark_receive_icon_drop(button, nullptr), GDK_ACTION_NONE);
	g_autofree gchar *multiple_uris = g_strconcat(uri, "\r\n", uri, "\r\n", nullptr);
	g_autoptr(FileDataList) multiple = dnd_file_list_from_uri_text(multiple_uris);
	EXPECT_EQ(bookmark_receive_icon_drop(button, multiple), GDK_ACTION_NONE);
	g_autofree gchar *directory_uri = g_filename_to_uri(directory, nullptr, nullptr);
	g_autoptr(FileDataList) folders = dnd_file_list_from_uri_text(directory_uri);
	EXPECT_EQ(bookmark_receive_icon_drop(button, folders), GDK_ACTION_NONE);
	bookmark_list_set_editable(bookmarks, FALSE);
	EXPECT_EQ(bookmark_receive_icon_drop(button, files), GDK_ACTION_NONE);
	bookmark_list_set_editable(bookmarks, TRUE);
	gtk_widget_set_visible(GTK_WIDGET(window.get()), FALSE);
	EXPECT_EQ(bookmark_receive_icon_drop(button, files), GDK_ACTION_NONE);
	EXPECT_EQ(history_list_find_by_key(key)->front(), expected);

	window.reset();
	history_list_free_key(key);
	g_unlink(image_path);
	g_unlink(replacement_path);
	g_unlink(text_path);
	g_rmdir(directory);
}

} // namespace
