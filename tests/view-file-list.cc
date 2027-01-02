/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <config.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#ifdef GDK_WINDOWING_X11
#include <gdk/x11/gdkx.h>
#undef Bool // Xlib macro conflicts with testing::Bool().
#endif

#include "accelerators.h"
#include "actions.h"
#include "bar-sort.h"
#include "cache.h"
#include "collect-io.h"
#include "collect.h"
#include "color-label.h"
#include "filedata.h"
#include "filefilter.h"
#include "history-list.h"
#include "layout-image.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "metadata.h"
#include "options.h"
#include "thumb-standard.h"
#include "trash.h"
#include "ui-bookmark.h"
#include "ui-fileops.h"
#include "ui-tree-edit.h"
#include "view-file.h"
#include "view-file/view-file-icon.h"
#include "view-file/view-file-list.h"
#include "view-file/view-file-thumbnail.h"

namespace
{

class DeferredMarks : public ::testing::Test
{
protected:
	void SetUp() override
	{
		file_data_get_registered_mark_func(0, &saved_get, &saved_set, &saved_data);
		if (saved_get || saved_set || saved_data) GTEST_SKIP() << "Requires an unused mark";
		installed = true;
		file_data_register_mark_func(0, read_mark, nullptr, this, nullptr);
		vf.marks_enabled = TRUE;
	}

	void TearDown() override
	{
		vf_marks_load_cancel(&vf);
		if (installed) file_data_register_mark_func(0, nullptr, nullptr, nullptr, nullptr);
	}

	static gboolean read_mark(FileData *, gint, gpointer data)
	{
		auto *self = static_cast<DeferredMarks *>(data);
		++self->reads;
		return self->value;
	}

	ViewFile vf{};
	int reads = 0;
	bool installed = false;
	gboolean value = FALSE;
	FileData::GetMarkFunc saved_get = nullptr;
	FileData::SetMarkFunc saved_set = nullptr;
	gpointer saved_data = nullptr;
};

TEST_F(DeferredMarks, DisplayDefersAndDeduplicatesReads)
{
	auto first = FileData::new_simple("/tmp/geeqie-deferred-mark-first.jpg");
	auto second = FileData::new_simple("/tmp/geeqie-deferred-mark-second.jpg");
	EXPECT_FALSE(vf_mark_get_for_display(&vf, first, 0));
	EXPECT_FALSE(vf_mark_get_for_display(&vf, first, 0));
	EXPECT_FALSE(vf_mark_get_for_display(&vf, second, 0));
	EXPECT_EQ(reads, 0);
	ASSERT_NE(vf.marks_load_idle_id, 0U);
	EXPECT_EQ(g_queue_get_length(vf.marks_load_queue), 2U);
	while (reads == 0) g_main_context_iteration(nullptr, FALSE);
	EXPECT_EQ(reads, 1);
	while (vf.marks_load_idle_id) g_main_context_iteration(nullptr, FALSE);
	EXPECT_EQ(reads, 2);
	EXPECT_TRUE(first->valid_marks & 1);
	EXPECT_TRUE(second->valid_marks & 1);
	vf_mark_get_for_display(&vf, first, 0);
	EXPECT_EQ(vf.marks_load_idle_id, 0U);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
TEST_F(DeferredMarks, ResolvedMarksUpdateListRow)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	value = TRUE;
	auto fd = FileData::new_simple("/tmp/geeqie-deferred-mark-row.jpg");
	vflist_new(&vf);
	auto *store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vf.listview)));
	GtkTreeIter iter;
	gtk_tree_store_append(store, &iter, nullptr);
	gtk_tree_store_set(store, &iter, 0, file_data_ref(fd), -1);
	vf.list = g_list_append(vf.list, file_data_ref(fd));
	vflist_set_marks_fd(&vf, fd);
	gboolean active = TRUE;
	gtk_tree_model_get(GTK_TREE_MODEL(store), &iter, 12, &active, -1);
	EXPECT_FALSE(active);
	EXPECT_EQ(reads, 0);
	while (vf.marks_load_idle_id) g_main_context_iteration(nullptr, FALSE);
	gtk_tree_model_get(GTK_TREE_MODEL(store), &iter, 12, &active, -1);
	EXPECT_TRUE(active);
	EXPECT_EQ(reads, 1);
	file_data_set_mark(fd, 0, FALSE);
	vf_marks_load_cancel(&vf);
	vflist_destroy_cb(&vf);
	g_free(vf.info);
	vf.info = nullptr;
	vf.listview = nullptr;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

TEST_F(DeferredMarks, CancellationDropsPendingReads)
{
	auto fd = FileData::new_simple("/tmp/geeqie-deferred-mark-cancel.jpg");
	vf_mark_get_for_display(&vf, fd, 0);
	vf_marks_load_cancel(&vf);
	EXPECT_EQ(reads, 0);
	EXPECT_EQ(vf.marks_load_idle_id, 0U);
	EXPECT_EQ(vf.marks_load_queue, nullptr);
	EXPECT_FALSE(fd->valid_marks & 1);
}

TEST_F(DeferredMarks, HiddenMarksDoNotReadMetadata)
{
	auto fd = FileData::new_simple("/tmp/geeqie-deferred-mark-hidden.jpg");
	vf.marks_enabled = FALSE;
	vf_mark_get_for_display(&vf, fd, 0);
	EXPECT_EQ(reads, 0);
	EXPECT_EQ(vf.marks_load_idle_id, 0U);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void check_startup_selection(bool show_details)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	ASSERT_TRUE(gtk_init_check());
	ViewFile vf{};
	vflist_new(&vf);
	gtk_widget_set_visible(VFLIST(&vf)->details_scrolled, show_details);
	auto *store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vf.listview)));
	FileData *selected = nullptr;
	GtkTreeIter selected_iter;
	for (int i = 0; i < 300; ++i)
		{
		g_autofree gchar *name = g_strdup_printf("/tmp/geeqie-startup-%03d.jpg", i);
		auto *fd = file_data_new_simple(name);
		vf.list = g_list_append(vf.list, fd);
		GtkTreeIter iter;
		gtk_tree_store_append(store, &iter, nullptr);
		gtk_tree_store_set(store, &iter, 0, fd, 3, fd->name, 4, fd->name, 5, fd->name, -1);
		if (i == 250)
			{
			selected = fd;
			selected_iter = iter;
			}
		}
	GtkWidget *window = gtk_window_new();
	gtk_window_set_default_size(GTK_WINDOW(window), 700, 400);
	gtk_window_set_child(GTK_WINDOW(window), vflist_get_view_widget(&vf));
	// Command-line selection happens before the window is presented.
	vflist_select_by_fd(&vf, selected);
	gtk_window_present(GTK_WINDOW(window));
	const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
	while (g_get_monotonic_time() < deadline)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_usleep(1000);
		}
	EXPECT_TRUE(vflist_is_selected(&vf, selected));
	EXPECT_TRUE(tree_view_row_is_visible(GTK_TREE_VIEW(vf.listview), &selected_iter, TRUE));
	if (show_details)
		{
		EXPECT_TRUE(tree_view_row_is_visible(GTK_TREE_VIEW(VFLIST(&vf)->details_view), &selected_iter, TRUE));
		}
	gtk_window_destroy(GTK_WINDOW(window));
	vflist_destroy_cb(&vf);
	g_free(vf.info);
}

TEST(FileList, AdditiveRangesPreserveOtherBlocksInBothViews)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();
	for (const bool details : {false, true})
		{
		SCOPED_TRACE(details);
		ViewFile vf{};
		vflist_new(&vf);
		g_autoptr(GtkWidget) filter = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		g_object_ref_sink(filter);
		gtk_widget_set_visible(filter, FALSE);
		vf.file_filter.control = filter;
		auto *store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vf.listview)));
		for (int i = 0; i < 12; ++i)
			{
			g_autofree gchar *name = g_strdup_printf("/tmp/geeqie-range-%02d.jpg", i);
			auto *fd = file_data_new_simple(name);
			vf.list = g_list_append(vf.list, fd);
			GtkTreeIter iter;
			gtk_tree_store_append(store, &iter, nullptr);
			gtk_tree_store_set(store, &iter, 0, file_data_ref(fd), 3, fd->name, 4, fd->name, 5, fd->name, -1);
			}
		auto *window = GTK_WINDOW(gtk_window_new());
		gtk_window_set_default_size(window, 700, 500);
		gtk_window_set_child(window, vflist_get_view_widget(&vf));
		gtk_window_present(window);
		for (int i = 0; i < 100; ++i)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
		auto *tree = GTK_TREE_VIEW(details ? VFLIST(&vf)->details_view : vf.listview);
		auto *selection = gtk_tree_view_get_selection(tree);
		const auto press = [&vf, tree](int row, GdkModifierType state)
			{
			g_autoptr(GtkTreePath) path = gtk_tree_path_new_from_indices(row, -1);
			GdkRectangle rect;
			gtk_tree_view_get_background_area(tree, path, nullptr, &rect);
			int x;
			int y;
			gtk_tree_view_convert_bin_window_to_widget_coords(tree, rect.x + 10, rect.y + (rect.height / 2), &x, &y);
			vflist_press_cb(&vf, {GTK_WIDGET(tree), GDK_BUTTON_PRIMARY, static_cast<double>(x), static_cast<double>(y), state, 1});
			};
		for (const auto range : {std::pair{6, 8}, std::pair{8, 6}, std::pair{1, 4}})
			{
			gtk_tree_selection_unselect_all(selection);
			g_autoptr(GtkTreePath) first = gtk_tree_path_new_from_indices(0, -1);
			g_autoptr(GtkTreePath) third = gtk_tree_path_new_from_indices(2, -1);
			gtk_tree_selection_select_range(selection, first, third);
			press(range.first, GDK_CONTROL_MASK);
			g_autoptr(GtkTreePath) anchor = gtk_tree_path_new_from_indices(range.first, -1);
			gtk_tree_selection_select_path(selection, anchor);
			press(range.second, static_cast<GdkModifierType>(GDK_CONTROL_MASK | GDK_SHIFT_MASK));
			EXPECT_TRUE(VFLIST(&vf)->range_selection);
			for (int i = 0; i < 12; ++i)
				{
				const bool expected = i <= 2 || (i >= std::min(range.first, range.second) && i <= std::max(range.first, range.second));
				auto *fd = static_cast<FileData *>(g_list_nth_data(vf.list, i));
				EXPECT_EQ(vflist_is_selected(&vf, fd), expected) << i;
				}
			}
		g_autofree gchar *directory = g_dir_make_tmp("geeqie-range-reset-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		FileData *dir_fd = file_data_new_dir(directory);
		EXPECT_TRUE(vflist_set_fd(&vf, dir_fd));
		EXPECT_EQ(VFLIST(&vf)->selection_anchor, nullptr);
		gtk_window_destroy(window);
		vflist_destroy_cb(&vf);
		file_data_unref(vf.dir_fd);
		file_data_unref(dir_fd);
		g_free(vf.info);
		g_rmdir(directory);
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

TEST(FileList, StartupSelectionIsVisibleWithDetails)
{
	check_startup_selection(true);
}

TEST(FileList, StartupSelectionIsVisibleWithoutDetails)
{
	check_startup_selection(false);
}

class RepeatedDelete : public testing::TestWithParam<std::tuple<FileViewType, bool>>
{
protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		filter_add_defaults();
		filter_rebuild();
		accel_map_load_merged();
		previous_app = g_application_get_default();
		static GtkApplication *test_app = nullptr;
		if (!test_app)
			{
			test_app = gtk_application_new("org.geeqie.RepeatedDeleteTest", G_APPLICATION_NON_UNIQUE);
			ASSERT_TRUE(g_application_register(G_APPLICATION(test_app), nullptr, nullptr));
			}
		app = GTK_APPLICATION(g_object_ref(test_app));
		g_application_set_default(G_APPLICATION(app));
		saved_file_ops = options->file_ops;
		directory = g_dir_make_tmp("geeqie-repeated-delete-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		options->file_ops.confirm_delete = FALSE;
		options->file_ops.confirm_move_to_trash = FALSE;
		options->file_ops.use_system_trash = FALSE;
		options->file_ops.no_trash = FALSE;
		options->file_ops.safe_delete_path = g_build_filename(directory, "trash", nullptr);
		options->file_ops.safe_delete_folder_maxsize = 0;
		for (int i = 0; i < 3; ++i)
			{
			g_autofree gchar *name = g_strdup_printf("%d.jpg", i);
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			ASSERT_TRUE(g_file_set_contents(path, "test", -1, nullptr));
			}
		g_autofree gchar *type = g_strdup_printf("%d", std::get<0>(GetParam()));
		g_autofree gchar *startup = g_strdup_printf("%d", STARTUP_PATH_HOME);
		const gchar *names[] = {"file_view_type", "home_path", "startup_path", nullptr};
		const gchar *values[] = {type, directory, startup, nullptr};
		layout = layout_new_from_config(names, values, FALSE);
		ASSERT_EQ(get_current_layout(), layout);
		vf_select_by_fd(layout->vf, vf_index_get_data(layout->vf, 0));
	}

	void TearDown() override
	{
		if (!directory) return;
		if (layout) layout_free(layout);
		if (app)
			{
			g_application_set_default(previous_app);
			g_object_unref(app);
			}
		file_util_trash_clear();
		for (const char *name : {"files", "info"})
			{
			g_autofree gchar *path = g_build_filename(options->file_ops.safe_delete_path, name, nullptr);
			g_rmdir(path);
			}
		g_rmdir(options->file_ops.safe_delete_path);
		g_free(options->file_ops.safe_delete_path);
		options->file_ops = saved_file_ops;
		for (int i = 0; i < 3; ++i)
			{
			g_autofree gchar *name = g_strdup_printf("%d.jpg", i);
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			g_remove(path);
			}
		g_rmdir(directory);
		g_free(directory);
	}

	LayoutWindow *layout = nullptr;
	GtkApplication *app = nullptr;
	GApplication *previous_app = nullptr;
	decltype(options->file_ops) saved_file_ops{};
	gchar *directory = nullptr;
};

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
TEST_P(RepeatedDelete, BulkDeletionKeepsListSelectionsSynchronized)
{
	auto *vf = layout->vf;
	const bool thumbnails = std::get<1>(GetParam());
	vf_thumb_set(vf, thumbnails);
	g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);
	gdk_pixbuf_fill(pixbuf, 0x4080c0ff);
	gchar *buffer = nullptr;
	gsize length = 0;
	ASSERT_TRUE(gdk_pixbuf_save_to_buffer(pixbuf, &buffer, &length, "png", nullptr, nullptr));
	g_autofree gchar *contents = buffer;
	int *selection_calls = nullptr;
	if (vf->type == FILEVIEW_LIST)
		{
		auto *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(VFLIST(vf)->details_view));
		selection_calls = g_new0(int, 1);
		gtk_tree_selection_set_select_function(selection,
		    [](GtkTreeSelection *, GtkTreeModel *, GtkTreePath *, gboolean selected, gpointer data) -> gboolean
			{
			if (!selected) ++*static_cast<int *>(data);
			return TRUE;
			}, selection_calls, g_free);
		}
	for (const int count : {500, 1000, 2000, 3500})
		{
		for (int i = 3; i < count; ++i)
			{
			g_autofree gchar *path = g_strdup_printf("%s/image-%05d.png", directory, i);
			ASSERT_TRUE(g_file_set_contents(path, contents, length, nullptr));
			}
		vf_refresh(vf);
		ASSERT_EQ(vf_count(vf), static_cast<guint>(count));
		vf_select_all(vf);
		if (vf->type == FILEVIEW_LIST)
			{
			auto *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
			for (int i = 0; i < 3; ++i)
				{
				g_autoptr(GtkTreePath) path = gtk_tree_path_new_from_indices(i, -1);
				gtk_tree_selection_unselect_path(selection, path);
				}
			}
		if (selection_calls) *selection_calls = 0;
		const auto disk_start = g_get_monotonic_time();
		for (int i = 3; i < count; ++i)
			{
			g_autofree gchar *path = g_strdup_printf("%s/image-%05d.png", directory, i);
			ASSERT_EQ(g_unlink(path), 0);
			}
		const auto refresh_start = g_get_monotonic_time();
		vf_refresh(vf);
		const auto finish = g_get_monotonic_time();
		g_print("BULK_DELETE count=%d view=%d thumbnails=%d unlink_ms=%.3f refresh_ms=%.3f\n",
		        count, vf->type, thumbnails, (refresh_start - disk_start) / 1000.0,
		        (finish - refresh_start) / 1000.0);
		ASSERT_EQ(vf_count(vf), 3U);
		if (vf->type == FILEVIEW_LIST)
			{
			auto *names = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
			auto *details = gtk_tree_view_get_selection(GTK_TREE_VIEW(VFLIST(vf)->details_view));
			EXPECT_EQ(gtk_tree_selection_count_selected_rows(names), 1);
			EXPECT_EQ(gtk_tree_selection_count_selected_rows(details), 1);
			for (int i = 0; i < 3; ++i)
				{
				g_autoptr(GtkTreePath) path = gtk_tree_path_new_from_indices(i, -1);
				EXPECT_EQ(gtk_tree_selection_path_is_selected(names, path),
				          gtk_tree_selection_path_is_selected(details, path));
				}
			// Repeatedly rebuilding the remaining selection would require O(n²) calls.
			EXPECT_LE(*selection_calls, count);
			}

		}
}

TEST_P(RepeatedDelete, RefreshPreservesSurvivingSelectionInBothPanes)
{
	auto *vf = layout->vf;
	if (vf->type != FILEVIEW_LIST) GTEST_SKIP() << "Requires list view";
	vf_thumb_set(vf, std::get<1>(GetParam()));
	auto *names = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	auto *details = gtk_tree_view_get_selection(GTK_TREE_VIEW(VFLIST(vf)->details_view));
	vf_select_all(vf);
	g_autofree gchar *removed = g_build_filename(directory, "1.jpg", nullptr);
	ASSERT_EQ(g_unlink(removed), 0);
	vf_refresh(vf);
	EXPECT_EQ(vf_count(vf), 2U);
	EXPECT_EQ(gtk_tree_selection_count_selected_rows(names), 2);
	EXPECT_EQ(gtk_tree_selection_count_selected_rows(details), 2);

	vf_select_invert(vf);
	EXPECT_EQ(gtk_tree_selection_count_selected_rows(names), 0);
	EXPECT_EQ(gtk_tree_selection_count_selected_rows(details), 0);
	vf_select_invert(vf);
	EXPECT_EQ(gtk_tree_selection_count_selected_rows(names), 2);
	EXPECT_EQ(gtk_tree_selection_count_selected_rows(details), 2);

	// Synchronization must still work from the details pane to the filenames.
	g_autoptr(GtkTreePath) first = gtk_tree_path_new_from_indices(0, -1);
	gtk_tree_selection_unselect_path(details, first);
	EXPECT_FALSE(gtk_tree_selection_path_is_selected(names, first));
	EXPECT_EQ(gtk_tree_selection_count_selected_rows(names), 1);

	for (const char *name : {"0.jpg", "2.jpg"})
		{
		g_autofree gchar *path = g_build_filename(directory, name, nullptr);
		ASSERT_EQ(g_unlink(path), 0);
		}
	vf_refresh(vf);
	EXPECT_EQ(vf_count(vf), 0U);
	EXPECT_EQ(gtk_tree_selection_count_selected_rows(names), 0);
	EXPECT_EQ(gtk_tree_selection_count_selected_rows(details), 0);
}

TEST_P(RepeatedDelete, StatusPositionTracksDisplayedImageWithinSelection)
{
	auto *vf = layout->vf;
	auto *first = vf_index_get_data(vf, 0);
	auto *third = vf_index_get_data(vf, 2);
	ASSERT_NE(third, nullptr);
	layout_image_set_fd(layout, first);
	vf_select_all(vf);
	layout_status_update_info(layout, nullptr);
	ASSERT_NE(std::strstr(gtk_label_get_text(GTK_LABEL(layout->info_status)), "1 / 3 files"), nullptr);

	// Changing the image must refresh the position even when selection stays unchanged.
	layout_image_set_fd(layout, third);
	EXPECT_EQ(layout_image_get_fd(layout), third);
	EXPECT_EQ(layout_selection_count(layout), 3U);
	EXPECT_NE(std::strstr(gtk_label_get_text(GTK_LABEL(layout->info_status)), "3 / 3 files"), nullptr);

	if (vf->type != FILEVIEW_LIST) return;
	layout_image_set_fd(layout, first);
	vf_select_none(vf);
	vf_select_by_fd(vf, first);
	const gint64 deadline = g_get_monotonic_time() + (200 * G_TIME_SPAN_MILLISECOND);
	while (g_get_monotonic_time() < deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		g_usleep(1000);
		}
	// The selection idle updates status before it switches to the newly selected row.
	auto *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vf->listview));
	g_autoptr(GtkTreePath) path = gtk_tree_path_new_from_indices(2, -1);
	gtk_tree_selection_select_path(selection, path);
	const gint64 selection_deadline = g_get_monotonic_time() + (200 * G_TIME_SPAN_MILLISECOND);
	while (g_get_monotonic_time() < selection_deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		g_usleep(1000);
		}
	EXPECT_EQ(layout_image_get_fd(layout), third);
	EXPECT_EQ(layout_selection_count(layout), 2U);
	EXPECT_NE(std::strstr(gtk_label_get_text(GTK_LABEL(layout->info_status)), "3 / 3 files"), nullptr);
}

class PendingListSelection : public RepeatedDelete
{
protected:
	void SetUp() override
	{
		if (!options) options = conf_options_new();
		std::copy_n(options->class_filter, FILE_FORMAT_CLASSES, saved_classes.begin());
		std::fill_n(options->class_filter, FILE_FORMAT_CLASSES, TRUE);
		RepeatedDelete::SetUp();
		if (!layout) return;
		vf_thumb_set(layout->vf, std::get<1>(GetParam()));
		vf_file_filter_set(layout->vf, TRUE);
		gtk_editable_set_text(GTK_EDITABLE(layout->vf->file_filter.entry), "");
		layout_image_set_fd(layout, nullptr);
		vf_select_none(layout->vf);
	}

	void TearDown() override
	{
		RepeatedDelete::TearDown();
		std::copy(saved_classes.begin(), saved_classes.end(), options->class_filter);
	}

	void select_row(int row)
	{
		g_autoptr(GtkTreePath) path = gtk_tree_path_new_from_indices(row, -1);
		gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(layout->vf->listview)), path);
	}

	static bool activate_filter_action(GtkWidget *widget, const char *action)
	{
		if (GTK_IS_MENU_BUTTON(widget))
			{
			auto *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(widget));
			if (popover && gtk_widget_activate_action(GTK_WIDGET(popover), action, nullptr)) return true;
			}
		for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
			{
			if (activate_filter_action(child, action)) return true;
			}
		return false;
	}

	std::array<gboolean, FILE_FORMAT_CLASSES> saved_classes{};
};

TEST_P(PendingListSelection, PendingTargetOwnsAReferenceUntilReplacedOrDeselected)
{
	auto *vf = layout->vf;
	auto *first = vf_index_get_data(vf, 0);
	auto *second = vf_index_get_data(vf, 1);
	ASSERT_NE(first, nullptr);
	ASSERT_NE(second, nullptr);
	const gint first_refs = first->ref;
	const gint second_refs = second->ref;
	select_row(0);
	EXPECT_EQ(VFLIST(vf)->select_fd, first);
	EXPECT_EQ(first->ref, first_refs + 1);
	select_row(1);
	EXPECT_EQ(VFLIST(vf)->select_fd, second);
	EXPECT_EQ(first->ref, first_refs);
	EXPECT_EQ(second->ref, second_refs + 1);
	vf_select_none(vf);
	EXPECT_EQ(VFLIST(vf)->select_fd, nullptr);
	EXPECT_EQ(second->ref, second_refs);
}

TEST_P(PendingListSelection, SelectingNoClassesCancelsPendingImageAndRefreshesOnce)
{
	auto *vf = layout->vf;
	ASSERT_EQ(layout_image_get_fd(layout), nullptr);
	select_row(0);
	ASSERT_NE(VFLIST(vf)->select_fd, nullptr);
	ASSERT_NE(VFLIST(vf)->select_idle_id, 0U);
	struct StatusCounter
	{
		ViewFile *vf;
		decltype(vf->func_status) original = vf->func_status;
		gpointer data = vf->data_status;
		int calls = 0;
		~StatusCounter() { vf_set_status_func(vf, original, data); }
	} counter{vf};
	vf_set_status_func(vf, +[](ViewFile *vf, gpointer data)
		{
		auto *counter = static_cast<StatusCounter *>(data);
		++counter->calls;
		if (counter->original) counter->original(vf, counter->data);
		}, &counter);
	ASSERT_TRUE(activate_filter_action(vf->file_filter.frame, "file-filter.class-select-none"));
	EXPECT_EQ(counter.calls, 1);
	EXPECT_EQ(vf_count(vf), 0U);
	EXPECT_EQ(VFLIST(vf)->select_fd, nullptr);
	EXPECT_EQ(VFLIST(vf)->select_idle_id, 0U);
	EXPECT_EQ(layout_image_get_fd(layout), nullptr);
	for (const auto enabled : options->class_filter) EXPECT_FALSE(enabled);
	for (int i = 0; i < 50; ++i) g_main_context_iteration(nullptr, FALSE);
	EXPECT_EQ(layout_image_get_fd(layout), nullptr);
	counter.calls = 0;
	ASSERT_TRUE(activate_filter_action(vf->file_filter.frame, "file-filter.class-select-all"));
	EXPECT_EQ(counter.calls, 1);
	EXPECT_EQ(vf_count(vf), 3U);
	for (const auto enabled : options->class_filter) EXPECT_TRUE(enabled);
}

TEST_P(PendingListSelection, FilteringPendingTargetOutKeepsTheReplacementSelection)
{
	auto *vf = layout->vf;
	FileDataRef target(vf_index_get_data(vf, 0));
	select_row(0);
	ASSERT_EQ(VFLIST(vf)->select_fd, target);
	gtk_editable_set_text(GTK_EDITABLE(vf->file_filter.entry), "2\\.jpg$");
	ASSERT_EQ(vf_count(vf), 1U);
	EXPECT_NE(VFLIST(vf)->select_fd, target);
	const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
	while (VFLIST(vf)->select_idle_id && g_get_monotonic_time() < deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		g_usleep(1000);
		}
	EXPECT_EQ(VFLIST(vf)->select_idle_id, 0U);
	EXPECT_EQ(VFLIST(vf)->select_fd, nullptr);
	EXPECT_EQ(layout_image_get_fd(layout), vf_index_get_data(vf, 0));
	EXPECT_NE(layout_image_get_fd(layout), target);
}

TEST_P(PendingListSelection, StatusRefreshCannotDisplayAFileRemovedDuringTheSelectionIdle)
{
	auto *vf = layout->vf;
	select_row(0);
	ASSERT_NE(VFLIST(vf)->select_idle_id, 0U);
	struct RefreshOnStatus
	{
		ViewFile *vf;
		decltype(vf->func_status) original = vf->func_status;
		gpointer data = vf->data_status;
		bool refreshed = false;
		~RefreshOnStatus() { vf_set_status_func(vf, original, data); }
	} refresh{vf};
	vf_set_status_func(vf, +[](ViewFile *vf, gpointer data)
		{
		auto *refresh = static_cast<RefreshOnStatus *>(data);
		if (!refresh->refreshed)
			{
			refresh->refreshed = true;
			std::fill_n(options->class_filter, FILE_FORMAT_CLASSES, FALSE);
			vf_refresh(vf);
			}
		if (refresh->original) refresh->original(vf, refresh->data);
		}, &refresh);
	const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
	while (VFLIST(vf)->select_idle_id && g_get_monotonic_time() < deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		g_usleep(1000);
		}
	EXPECT_TRUE(refresh.refreshed);
	EXPECT_EQ(VFLIST(vf)->select_idle_id, 0U);
	EXPECT_EQ(VFLIST(vf)->select_fd, nullptr);
	EXPECT_EQ(vf_count(vf), 0U);
	EXPECT_EQ(layout_image_get_fd(layout), nullptr);
}

INSTANTIATE_TEST_SUITE_P(FileViews, PendingListSelection,
                        testing::Values(std::make_tuple(FILEVIEW_LIST, false),
                                        std::make_tuple(FILEVIEW_LIST, true)));
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

TEST_P(RepeatedDelete, StatusPositionSurvivesSelectNoneAndOmitsAbsentImage)
{
	auto *vf = layout->vf;
	auto *first = vf_index_get_data(vf, 0);
	layout_image_set_fd(layout, first);
	vf_select_none(vf);
	const gint64 deadline = g_get_monotonic_time() + (200 * G_TIME_SPAN_MILLISECOND);
	while (g_get_monotonic_time() < deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		g_usleep(1000);
		}
	ASSERT_EQ(layout_selection_count(layout), 0U);
	EXPECT_NE(std::strstr(gtk_label_get_text(GTK_LABEL(layout->info_status)), "1 / 3 files"), nullptr);

	vf_select_all(vf);
	FileDataRef absent = FileData::new_simple("/does/not/exist/status-position.jpg");
	layout_image_set_fd(layout, absent);
	ASSERT_EQ(layout_image_get_fd(layout), absent);
	ASSERT_EQ(layout_selection_count(layout), 3U);
	const gchar *text = gtk_label_get_text(GTK_LABEL(layout->info_status));
	EXPECT_EQ(std::strstr(text, " / "), nullptr);
	EXPECT_NE(std::strstr(text, "3 files ("), nullptr);

	vf_select_none(vf);
	layout_status_update_info(layout, nullptr);
	text = gtk_label_get_text(GTK_LABEL(layout->info_status));
	EXPECT_EQ(std::strstr(text, " / "), nullptr);
	EXPECT_NE(std::strstr(text, "3 files"), nullptr);
	EXPECT_EQ(std::strstr(text, "("), nullptr);
}

TEST_P(RepeatedDelete, ColorLabelActionsUseSelectionAndFilteringPreservesUnknownLabels)
{
#if !HAVE_EXIV2
	GTEST_SKIP() << "Requires Exiv2";
#endif
	auto *vf = layout->vf;
	struct Cleanup
	{
		std::vector<FileDataRef> files;
		~Cleanup()
			{
			for (const auto &file : files) if (file->modified_xmp) metadata_write_queue_remove(file);
			}
	} cleanup;
	for (int i = 0; i < 3; ++i) cleanup.files.emplace_back(vf_index_get_data(vf, i));
	auto *first = static_cast<FileData *>(cleanup.files[0]);
	auto *second = static_cast<FileData *>(cleanup.files[1]);
	auto *third = static_cast<FileData *>(cleanup.files[2]);
	ASSERT_TRUE(metadata_write_string(third, COLOR_LABEL_KEY, "Unfamiliar label"));
	g_autoptr(FileDataList) selected = g_list_append(nullptr, file_data_ref(first));
	selected = g_list_append(selected, file_data_ref(second));
	vf_select_list(vf, selected);
	vf->click_fd = first;
	g_action_group_activate_action(G_ACTION_GROUP(layout->window), "view-file-color-label", g_variant_new_int32(1));
	EXPECT_STREQ(color_label_read(first), color_label_name(1));
	EXPECT_STREQ(color_label_read(second), color_label_name(1));
	EXPECT_STREQ(color_label_read(third), "Unfamiliar label");
	vf->color_label_filter = 1U << 1;
	vf_refresh(vf);
	EXPECT_EQ(vf_count(vf), 2U);
	vf->color_label_filter = 1U << COLOR_LABEL_OTHER;
	vf_refresh(vf);
	ASSERT_EQ(vf_count(vf), 1U);
	EXPECT_EQ(vf_index_get_data(vf, 0), third);
	vf_select_by_fd(vf, third);
	vf->click_fd = third;
	g_action_group_activate_action(G_ACTION_GROUP(layout->window), "view-file-color-label", g_variant_new_int32(0));
	EXPECT_STREQ(color_label_read(third), "");
	vf->color_label_filter = 1U;
	vf_refresh(vf);
	EXPECT_EQ(vf_count(vf), 1U);
}

TEST_P(RepeatedDelete, RebuildThumbnailsOnlyInvalidatesSelectedFiles)
{
	auto *vf = layout->vf;
	vf_thumb_stop(vf);
	auto *first = vf_index_get_data(vf, 0);
	auto *second = vf_index_get_data(vf, 1);
	auto *third = vf_index_get_data(vf, 2);
	ASSERT_NE(third, nullptr);
	g_autoptr(FileDataList) selection = nullptr;
	selection = g_list_append(selection, file_data_ref(first));
	selection = g_list_append(selection, file_data_ref(second));
	vf_select_list(vf, selection);
	vf->click_fd = first;
	g_autofree gchar *local_dir = g_build_filename(directory, GQ_CACHE_LOCAL_THUMB, nullptr);
	ASSERT_EQ(g_mkdir_with_parents(local_dir, 0700), 0);
	g_autofree gchar *similarity = g_build_filename(local_dir, "0.jpg.sim", nullptr);
	ASSERT_TRUE(g_file_set_contents(similarity, "similarity", -1, nullptr));
	const auto standard_path = [](FileData *fd)
		{
		g_autofree gchar *uri = g_filename_to_uri(fd->path, nullptr, nullptr);
		g_autofree gchar *hash = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
		g_autofree gchar *name = g_strconcat(hash, ".png", nullptr);
		return g_build_filename(get_thumbnails_standard_cache_dir(), THUMB_FOLDER_NORMAL, name, nullptr);
		};
	for (auto *fd : {first, second, third})
		{
		g_autofree gchar *name = g_strconcat(filename_from_path(fd->path), GQ_CACHE_EXT_THUMB, nullptr);
		g_autofree gchar *local = g_build_filename(local_dir, name, nullptr);
		ASSERT_TRUE(g_file_set_contents(local, "stale thumbnail", -1, nullptr));
		g_autofree gchar *shared_name = g_strconcat(fd->path, GQ_CACHE_EXT_THUMB, nullptr);
		g_autofree gchar *shared = g_build_filename(get_thumbnails_cache_dir(), shared_name, nullptr);
		g_autofree gchar *parent = g_path_get_dirname(shared);
		ASSERT_EQ(g_mkdir_with_parents(parent, 0700), 0);
		ASSERT_TRUE(g_file_set_contents(shared, "stale thumbnail", -1, nullptr));
		g_autofree gchar *standard = standard_path(fd);
		g_autofree gchar *standard_parent = g_path_get_dirname(standard);
		ASSERT_EQ(g_mkdir_with_parents(standard_parent, 0700), 0);
		ASSERT_TRUE(g_file_set_contents(standard, "stale thumbnail", -1, nullptr));
		g_clear_object(&fd->thumb_pixbuf);
		fd->thumb_pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1, 1);
		}
	ASSERT_TRUE(gtk_widget_activate_action(layout->window, "win.view-file-rebuild-thumbnails", nullptr));
	EXPECT_EQ(first->thumb_pixbuf, nullptr);
	EXPECT_EQ(second->thumb_pixbuf, nullptr);
	EXPECT_NE(third->thumb_pixbuf, nullptr);
	EXPECT_NE(vf->refresh_idle_id, 0U);
	for (auto *fd : {first, second, third})
		{
		g_autofree gchar *name = g_strconcat(filename_from_path(fd->path), GQ_CACHE_EXT_THUMB, nullptr);
		g_autofree gchar *local = g_build_filename(local_dir, name, nullptr);
		g_autofree gchar *shared_name = g_strconcat(fd->path, GQ_CACHE_EXT_THUMB, nullptr);
		g_autofree gchar *shared = g_build_filename(get_thumbnails_cache_dir(), shared_name, nullptr);
		EXPECT_EQ(isfile(local), fd == third);
		EXPECT_EQ(isfile(shared), fd == third);
		g_autofree gchar *standard = standard_path(fd);
		EXPECT_EQ(isfile(standard), fd == third);
		EXPECT_TRUE(isfile(fd->path));
		g_remove(local);
		g_remove(shared);
		g_remove(standard);
		}
	EXPECT_TRUE(isfile(similarity));
	g_remove(similarity);
	g_rmdir(local_dir);
	// Right-clicking an unselected file rebuilds only that file.
	vf->click_fd = third;
	ASSERT_TRUE(gtk_widget_activate_action(layout->window, "win.view-file-rebuild-thumbnails", nullptr));
	EXPECT_EQ(third->thumb_pixbuf, nullptr);
}

GtkWidget *find_destination_list(GtkWidget *widget, GType type = GTK_TYPE_SCROLLED_WINDOW)
{
	if (G_TYPE_CHECK_INSTANCE_TYPE(widget, type)) return widget;
	if (GTK_IS_DROP_DOWN(widget)) return nullptr;
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
		if (auto *found = find_destination_list(child, type)) return found;
		}
	return nullptr;
}

class SortDestinationActions : public RepeatedDelete
{
protected:
	void SetUp() override
	{
		RepeatedDelete::SetUp();
		if (HasFatalFailure() || IsSkipped()) return;
		for (const char *key : {"sort_manager", "sort_manager_selected_folder", "sort_manager_selected_collection", "sort_manager_collections", "sort_manager_external_collections", "collection_history"})
			{
			if (auto *history = history_list_find_by_key(key)) saved_history[key] = *history;
			history_list_free_key(key);
			}
		history_changed = true;
		destination = g_build_filename(directory, "destination", nullptr);
		ASSERT_EQ(g_mkdir(destination, 0700), 0);
		layout->options.bar_sort.mode = BarSort::MODE_FOLDER;
		layout->options.bar_sort.action = std::get<1>(GetParam()) ? BarSort::MOVE : BarSort::COPY;
		if (!layout->bar_sort) layout_bar_sort_toggle(layout);
		ASSERT_NE(layout->bar_sort, nullptr);
		gtk_widget_set_visible(layout->bar_sort, TRUE);
		bookmarks = find_destination_list(layout->bar_sort);
		ASSERT_NE(bookmarks, nullptr);
		bookmark_list_set_no_defaults(bookmarks, TRUE);
		history_list_free_key("sort_manager");
		bookmark_list_add(bookmarks, "Missing", "/does/not/exist/geeqie-sort-destination");
		bookmark_list_add(bookmarks, "Destination", destination);
		gtk_window_present(GTK_WINDOW(layout->window));
		gtk_window_set_focus(GTK_WINDOW(layout->window), nullptr);
	}

	void TearDown() override
	{
		collect_manager_flush();
		if (destination)
			{
			g_autofree gchar *output = g_build_filename(destination, "0.jpg", nullptr);
			g_unlink(output);
			g_autofree gchar *collection = g_build_filename(destination, "target.gqv", nullptr);
			g_unlink(collection);
			g_rmdir(destination);
			g_clear_pointer(&destination, g_free);
			}
		RepeatedDelete::TearDown();
		if (history_changed)
			{
			for (const char *key : {"sort_manager", "sort_manager_selected_folder", "sort_manager_selected_collection", "sort_manager_collections", "sort_manager_external_collections", "collection_history"}) history_list_free_key(key);
			for (const auto &[key, history] : saved_history)
				for (auto item = history.crbegin(); item != history.crend(); ++item) history_list_add_to_key(key.c_str(), item->c_str(), 0);
			}
	}

	GtkWidget *bookmarks = nullptr;
	gchar *destination = nullptr;
	bool history_changed = false;
	std::map<std::string, HistoryList> saved_history;
};

TEST_P(SortDestinationActions, NumberedActionUsesSelectedCopyOrMoveOperation)
{
	for (guint i = 1; i <= 9; ++i)
		{
		g_autofree gchar *name = g_strdup_printf("main-win-sort-destination-%u", i);
		EXPECT_NE(g_action_map_lookup_action(G_ACTION_MAP(layout->window), name), nullptr);
		}
	g_autofree gchar *source = g_build_filename(directory, "0.jpg", nullptr);
	g_autofree gchar *output = g_build_filename(destination, "0.jpg", nullptr);
	g_action_group_activate_action(G_ACTION_GROUP(layout->window), "main-win-sort-destination-2", nullptr);
	const gint64 deadline = g_get_monotonic_time() + (5 * G_TIME_SPAN_SECOND);
	while (!g_file_test(output, G_FILE_TEST_EXISTS) && g_get_monotonic_time() < deadline)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_usleep(1000);
		}
	EXPECT_TRUE(g_file_test(output, G_FILE_TEST_EXISTS));
	EXPECT_EQ(g_file_test(source, G_FILE_TEST_EXISTS), !std::get<1>(GetParam()));
	EXPECT_STREQ(bookmark_list_get_selected_path(bookmarks), destination);
}

TEST_P(SortDestinationActions, HiddenMissingAndEditingDestinationsDoNothing)
{
	g_autofree gchar *output = g_build_filename(destination, "0.jpg", nullptr);
	bookmark_list_set_selected_path(bookmarks, destination);
	g_action_group_activate_action(G_ACTION_GROUP(layout->window), "main-win-sort-destination-1", nullptr);
	g_action_group_activate_action(G_ACTION_GROUP(layout->window), "main-win-sort-destination-9", nullptr);
	EXPECT_STREQ(bookmark_list_get_selected_path(bookmarks), destination);
	gtk_widget_set_visible(layout->bar_sort, FALSE);
	g_action_group_activate_action(G_ACTION_GROUP(layout->window), "main-win-sort-destination-2", nullptr);
	gtk_widget_set_visible(layout->bar_sort, TRUE);
	gtk_window_set_focus(GTK_WINDOW(layout->window), layout->path_entry);
	g_action_group_activate_action(G_ACTION_GROUP(layout->window), "main-win-sort-destination-2", nullptr);
	gtk_window_set_focus(GTK_WINDOW(layout->window), nullptr);
	EXPECT_FALSE(g_file_test(output, G_FILE_TEST_EXISTS));
}

TEST_P(SortDestinationActions, CollectionActionUsesCurrentImageAndKeepsTheSource)
{
	g_autofree gchar *path = g_build_filename(destination, "target.gqv", nullptr);
	ASSERT_TRUE(bar_sort_collection_add(path));
	auto *mode = GTK_DROP_DOWN(find_destination_list(layout->bar_sort, GTK_TYPE_DROP_DOWN));
	ASSERT_NE(mode, nullptr);
	gtk_drop_down_set_selected(mode, BarSort::MODE_COLLECTION);
	// Isolate the test collection from any installed sample collections.
	history_list_free_key("sort_manager_collections");
	bookmark_list_add(bookmarks, "Target", path);
	auto *image = layout_image_get_fd(layout);
	ASSERT_NE(image, nullptr);
	const std::string source = image->path;
	g_action_group_activate_action(G_ACTION_GROUP(layout->window), "main-win-sort-destination-1", nullptr);
	collect_manager_flush();
	g_autoptr(CollectionData) collection = collection_new(path);
	ASSERT_TRUE(collection_load(collection, path, COLLECTION_LOAD_NONE));
	ASSERT_EQ(collection_list_size(collection), 1U);
	CollectInfo *item = collection_get_first(collection);
	EXPECT_EQ(source, item->fd->path);
	EXPECT_TRUE(g_file_test(source.c_str(), G_FILE_TEST_EXISTS));
	EXPECT_STREQ(bookmark_list_get_selected_path(bookmarks), path);

	// Release the loaded collection so the manager writes the next addition to disk.
	g_clear_pointer(&collection, collection_unref);
	// The existing action continues to process the highlighted destination.
	layout_image_set_index(layout, 1);
	g_action_group_activate_action(G_ACTION_GROUP(layout->window), "main-win-sort-add-selection", nullptr);
	collect_manager_flush();
	g_autoptr(CollectionData) updated = collection_new(path);
	ASSERT_TRUE(collection_load(updated, path, COLLECTION_LOAD_NONE));
	EXPECT_EQ(collection_list_size(updated), 2U);
}

INSTANTIATE_TEST_SUITE_P(FileViews, SortDestinationActions, testing::Combine(testing::Values(FILEVIEW_LIST, FILEVIEW_ICON), testing::Bool()));

TEST_P(RepeatedDelete, SelectedImageNavigationPreservesOrderAndWrapping)
{
	auto *vf = layout->vf;
	const auto saved_circular = options->circular_selection_lists;
	for (const bool all : {false, true})
		{
		g_autoptr(FileDataList) selected = nullptr;
		const std::vector<int> chosen = all ? std::vector<int>{2, 0, 1} : std::vector<int>{2, 0};
		for (gint index : chosen) selected = g_list_append(selected, file_data_ref(vf_index_get_data(vf, index)));
		vf_select_none(vf);
		vf_select_list(vf, selected);
		auto expected = chosen;
		if (vf->type == FILEVIEW_LIST) std::sort(expected.begin(), expected.end());
		EXPECT_EQ(vf_selection_get_list_by_index(vf), expected);
		for (const bool circular : {false, true})
			{
			options->circular_selection_lists = circular;
			layout_image_set_index(layout, expected.front());
			layout_image_prev(layout);
			EXPECT_EQ(layout_image_get_fd(layout), vf_index_get_data(vf, circular ? expected.back() : expected.front()));
			layout_image_set_index(layout, expected.front());
			for (guint i = 1; i < expected.size(); ++i)
				{
				layout_image_next(layout);
				EXPECT_EQ(layout_image_get_fd(layout), vf_index_get_data(vf, expected[i]));
				}
			layout_image_next(layout);
			EXPECT_EQ(layout_image_get_fd(layout), vf_index_get_data(vf, circular ? expected.front() : expected.back()));
			layout_image_set_index(layout, expected.back());
			for (gint i = static_cast<gint>(expected.size()) - 2; i >= 0; --i)
				{
				layout_image_prev(layout);
				EXPECT_EQ(layout_image_get_fd(layout), vf_index_get_data(vf, expected[i]));
				}
			}
		}
	options->circular_selection_lists = saved_circular;
}

// The window's own click handler sees a press before the file view, so these tests use real input.
class PointerSelection : public RepeatedDelete
{
protected:
	void SetUp() override
	{
		RepeatedDelete::SetUp();
		if (IsSkipped() || HasFatalFailure()) return;
		xdotool = g_find_program_in_path("xdotool");
		if (!xdotool || !g_getenv("DISPLAY")) GTEST_SKIP() << "Requires xdotool and X11";
		// DISPLAY is also set by Xwayland, where xdotool cannot reach a Wayland window.
#ifdef GDK_WINDOWING_X11
		if (!GDK_IS_X11_DISPLAY(gtk_widget_get_display(layout->window))) GTEST_SKIP() << "Requires X11";
#else
		GTEST_SKIP() << "Requires X11";
#endif
		pointer_used = true;
		vf = layout->vf;
		window = layout->window;
		vf_thumb_set(vf, std::get<1>(GetParam()));
		gtk_window_present(GTK_WINDOW(window));
		other = vf_index_get_data(vf, 0);
		pressed = vf_index_get_data(vf, 1);
		graphene_point_t ready;
		ASSERT_TRUE(wait_for([&]() { return find_file(pressed, ready); }));
		settle();
	}

	void TearDown() override
	{
		if (pointer_used)
			{
			pointer({"mouseup", "1"});
			pointer({"mouseup", "3"});
			}
		g_free(xdotool);
		RepeatedDelete::TearDown();
	}

	static bool wait_for(const std::function<bool()> &done)
	{
		const gint64 end = g_get_monotonic_time() + (5 * G_TIME_SPAN_SECOND);
		while (!done() && g_get_monotonic_time() < end)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
		return done();
	}

	static void settle()
	{
		const gint64 end = g_get_monotonic_time() + (300 * G_TIME_SPAN_MILLISECOND);
		while (g_get_monotonic_time() < end)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
	}

	bool pointer(std::vector<const gchar *> args) const
	{
		args.insert(args.begin(), xdotool);
		args.push_back(nullptr);
		gint status = 0;
		return g_spawn_sync(nullptr, const_cast<gchar **>(args.data()), nullptr, G_SPAWN_DEFAULT,
		                    nullptr, nullptr, nullptr, nullptr, &status, nullptr) &&
		       g_spawn_check_wait_status(status, nullptr);
	}

	void select_first_two() const
	{
		g_autoptr(FileDataList) files = g_list_append(nullptr, file_data_ref(other));
		files = g_list_append(files, file_data_ref(pressed));
		vf_select_none(vf);
		vf_select_list(vf, files);
	}

	bool find_file(const FileData *fd, graphene_point_t &point) const
	{
		for (int y = 0; y < gtk_widget_get_height(vf->listview); y += 4)
			for (int x = 0; x < gtk_widget_get_width(vf->listview); x += 4)
				if (vf_find_data_by_coord(vf, x, y, nullptr) == fd)
					{
					point = {static_cast<float>(x + 4), static_cast<float>(y + 4)};
					return true;
					}
		return false;
	}

	bool press_at(const graphene_point_t &point, const gchar *button) const
	{
		graphene_point_t window_point;
		if (!gtk_widget_compute_point(vf->listview, window, &point, &window_point)) return false;
		// GTK uses logical coordinates, xdotool uses X11 pixels.
		const int scale = gtk_widget_get_scale_factor(window);
		const std::string x = std::to_string(static_cast<int>(window_point.x * scale));
		const std::string y = std::to_string(static_cast<int>(window_point.y * scale));
		// Displaying another image replaces the window title.
		gtk_window_set_title(GTK_WINDOW(window), "Geeqie pointer selection test");
		gdk_display_flush(gtk_widget_get_display(window));
		return pointer({"search", "--name", "^Geeqie pointer selection test$",
		                "mousemove", "--window", "%1", x.c_str(), y.c_str(), "mousedown", button});
	}

	bool press(const FileData *fd, const gchar *button) const
	{
		graphene_point_t point;
		return find_file(fd, point) && press_at(point, button);
	}

	ViewFile *vf = nullptr;
	GtkWidget *window = nullptr;
	FileData *other = nullptr;
	FileData *pressed = nullptr;
	gchar *xdotool = nullptr;
	bool pointer_used = false;
};

INSTANTIATE_TEST_SUITE_P(FileViews, PointerSelection,
                        testing::Combine(testing::Values(FILEVIEW_LIST, FILEVIEW_ICON), testing::Bool()));

TEST_P(PointerSelection, PressingSelectedFileKeepsSelectionForDrag)
{
	select_first_two();
	ASSERT_EQ(vf_selection_count(vf, nullptr), 2U);
	ASSERT_TRUE(press(pressed, "1"));
	ASSERT_TRUE(wait_for([this]() { return vf->drag_fd == pressed; }));
	settle();
	EXPECT_EQ(vf_selection_count(vf, nullptr), 2U);

	for (int i = 0; i < 10; ++i)
		{
		ASSERT_TRUE(pointer({"mousemove_relative", "--", "5", "3"}));
		settle();
		if (vf->drag_started) break;
		}
	ASSERT_TRUE(vf->drag_started);
	EXPECT_EQ(g_list_length(vf->drag_selection), 2U);
	EXPECT_EQ(vf_selection_count(vf, nullptr), 2U);
	ASSERT_TRUE(pointer({"mouseup", "1"}));
	ASSERT_TRUE(wait_for([this]() { return !vf->drag_fd; }));
	settle();
	EXPECT_EQ(vf_selection_count(vf, nullptr), 2U);

	// Without a drag, the release still reduces the selection to the pressed file.
	ASSERT_TRUE(press(pressed, "1"));
	settle();
	EXPECT_EQ(vf_selection_count(vf, nullptr), 2U);
	ASSERT_TRUE(pointer({"mouseup", "1"}));
	EXPECT_TRUE(wait_for([this]() { return vf_selection_count(vf, nullptr) == 1; }));
	EXPECT_TRUE(vf_is_selected(vf, pressed));
	EXPECT_TRUE(wait_for([this]() { return layout_image_get_fd(layout) == pressed; }));

	// A context menu takes the release, which must not affect the next press.
	select_first_two();
	ASSERT_TRUE(press(pressed, "3"));
	ASSERT_TRUE(wait_for([this]() { return vf->popup != nullptr; }));
	settle();
	ASSERT_TRUE(pointer({"mouseup", "3"}));
	settle();
	gtk_popover_popdown(GTK_POPOVER(vf->popup));
	settle();
	EXPECT_EQ(vf_selection_count(vf, nullptr), 2U);
	ASSERT_TRUE(press(other, "1"));
	settle();
	ASSERT_TRUE(pointer({"mouseup", "1"}));
	EXPECT_TRUE(wait_for([this]() { return vf_selection_count(vf, nullptr) == 1; }));
	EXPECT_TRUE(vf_is_selected(vf, other));
}

TEST_P(PointerSelection, PressAfterDoubleClickUsesThePressedFile)
{
	const gboolean saved_hide = options->hide_window_in_fullscreen;
	options->hide_window_in_fullscreen = TRUE;
	// The fullscreen window hides this one, so the second release never arrives.
	EXPECT_TRUE(press(other, "1"));
	EXPECT_TRUE(pointer({"mouseup", "1", "mousedown", "1"}));
	EXPECT_TRUE(wait_for([this]() { return layout->full_screen != nullptr; }));
	EXPECT_TRUE(pointer({"mouseup", "1"}));
	settle();
	vf_select_none(vf);
	vf_select_by_fd(vf, pressed);
	layout_image_full_screen_stop(layout);
	options->hide_window_in_fullscreen = saved_hide;
	ASSERT_TRUE(wait_for([this]() { return gtk_widget_get_mapped(vf->listview); }));
	settle();

	ASSERT_TRUE(press(pressed, "1"));
	settle();
	EXPECT_EQ(vf->drag_fd, pressed);
	EXPECT_TRUE(vf_is_selected(vf, pressed));
	EXPECT_FALSE(vf_is_selected(vf, other));
	ASSERT_TRUE(pointer({"mouseup", "1"}));
	settle();
	EXPECT_TRUE(vf_is_selected(vf, pressed));
	EXPECT_EQ(vf_selection_count(vf, nullptr), 1U);
}

TEST_P(PointerSelection, PressBeforeTheClosedMenuIsDetachedStillSelectsOnRelease)
{
	select_first_two();
	ASSERT_TRUE(press(pressed, "3"));
	ASSERT_TRUE(wait_for([this]() { return vf->popup != nullptr; }));
	settle();
	ASSERT_TRUE(pointer({"mouseup", "3"}));
	settle();
	// Other work can delay the low priority source that detaches a closed menu.
	const guint busy = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer) -> gboolean { g_usleep(100); return G_SOURCE_CONTINUE; }, nullptr, nullptr);
	const auto run = [](const std::function<bool()> &done)
		{
		const gint64 end = g_get_monotonic_time() + (5 * G_TIME_SPAN_SECOND);
		while (!done() && g_get_monotonic_time() < end) g_main_context_iteration(nullptr, FALSE);
		return done();
		};
	gtk_popover_popdown(GTK_POPOVER(vf->popup));
	const gint64 closing = g_get_monotonic_time() + (300 * G_TIME_SPAN_MILLISECOND);
	run([closing]() { return g_get_monotonic_time() > closing; });
	EXPECT_NE(vf->popup, nullptr);
	EXPECT_TRUE(press(pressed, "1"));
	EXPECT_TRUE(run([this]() { return vf->drag_fd == pressed; }));
	g_source_remove(busy);
	ASSERT_TRUE(wait_for([this]() { return vf->popup == nullptr; }));
	EXPECT_EQ(vf_selection_count(vf, nullptr), 2U);
	ASSERT_TRUE(pointer({"mouseup", "1"}));
	EXPECT_TRUE(wait_for([this]() { return vf_selection_count(vf, nullptr) == 1; }));
	EXPECT_TRUE(vf_is_selected(vf, pressed));
}

TEST_P(RepeatedDelete, SelectionIsSeparateInEachWindow)
{
	g_autofree gchar *type = g_strdup_printf("%d", std::get<0>(GetParam()));
	g_autofree gchar *startup = g_strdup_printf("%d", STARTUP_PATH_HOME);
	const gchar *names[] = {"file_view_type", "home_path", "startup_path", nullptr};
	const gchar *values[] = {type, directory, startup, nullptr};
	std::unique_ptr<LayoutWindow, decltype(&layout_free)> other(layout_new_from_config(names, values, FALSE), layout_free);
	ASSERT_NE(other, nullptr);
	auto *first = vf_index_get_data(layout->vf, 0);
	auto *second = vf_index_get_data(layout->vf, 1);
	ASSERT_EQ(vf_index_get_data(other->vf, 0), first);
	vf_select_none(other->vf);
	vf_select_none(layout->vf);
	vf_select_by_fd(layout->vf, first);
	vf_select_by_fd(other->vf, second);

	EXPECT_TRUE(vf_is_selected(layout->vf, first));
	EXPECT_FALSE(vf_is_selected(layout->vf, second));
	EXPECT_FALSE(vf_is_selected(other->vf, first));
	EXPECT_TRUE(vf_is_selected(other->vf, second));

	// A refresh must not pick up files selected in the other window.
	vf_refresh(layout->vf);
	EXPECT_EQ(vf_selection_count(layout->vf, nullptr), 1U);
	EXPECT_TRUE(vf_is_selected(layout->vf, first));

	// Both windows can select the same file.
	vf_select_by_fd(other->vf, first);
	EXPECT_EQ(vf_selection_count(other->vf, nullptr), 1U);
	EXPECT_TRUE(vf_is_selected(other->vf, first));
	EXPECT_TRUE(vf_is_selected(layout->vf, first));

	// Deselecting it in one window keeps it selected in the other.
	vf_select_none(other->vf);
	EXPECT_FALSE(vf_is_selected(other->vf, first));
	EXPECT_TRUE(vf_is_selected(layout->vf, first));
	vf_refresh(layout->vf);
	EXPECT_EQ(vf_selection_count(layout->vf, nullptr), 1U);
	EXPECT_TRUE(vf_is_selected(layout->vf, first));

	vf_select_all(other->vf);
	vf_select_invert(layout->vf);
	EXPECT_FALSE(vf_is_selected(layout->vf, first));
	EXPECT_TRUE(vf_is_selected(layout->vf, second));
	EXPECT_TRUE(vf_is_selected(other->vf, first));
	EXPECT_TRUE(vf_is_selected(other->vf, second));
}

TEST_P(RepeatedDelete, SelectingMarksSynchronizesDisplayedImage)
{
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	const bool keyboard = std::get<1>(GetParam());
	if (keyboard && (!xdotool || !g_getenv("DISPLAY"))) GTEST_SKIP() << "Requires xdotool and X11";
	gtk_window_set_title(GTK_WINDOW(layout->window), "Geeqie select marks test");
	gtk_window_present(GTK_WINDOW(layout->window));
	const auto settle = []()
		{
		const auto deadline = g_get_monotonic_time() + 150 * G_TIME_SPAN_MILLISECOND;
		while (g_get_monotonic_time() < deadline)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
		};
	settle();
	auto *first = vf_index_get_data(layout->vf, 0);
	auto *second = vf_index_get_data(layout->vf, 1);
	auto *third = vf_index_get_data(layout->vf, 2);
	ASSERT_NE(third, nullptr);
	for (gint mark = 0; mark < FILEDATA_MARKS_SIZE; ++mark)
		{
		const gint digit = (mark + 1) % FILEDATA_MARKS_SIZE;
		SCOPED_TRACE(digit);
		const auto select_marks = [&]()
			{
			if (keyboard)
				{
				gtk_window_set_title(GTK_WINDOW(layout->window), "Geeqie select marks test");
				gtk_widget_grab_focus(layout->vf->listview);
				settle();
				g_autofree gchar *keys = g_strdup_printf("ctrl+shift+%d", digit);
				const gchar *args[] = {xdotool, "search", "--name", "^Geeqie select marks test$",
				                       "windowfocus", "--sync", "key", "--clearmodifiers", keys, nullptr};
				gint status = 0;
				ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
				                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
				ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
				}
			else
				{
				g_autofree gchar *action = g_strdup_printf("win.main-win-select-mark-%d", digit);
				ASSERT_TRUE(gtk_widget_activate_action(layout->window, action, nullptr));
				}
			settle();
			};
		file_data_set_mark(second, mark, TRUE);
		file_data_set_mark(third, mark, TRUE);
		layout_image_set_fd(layout, first);
		settle();
		select_marks();
		EXPECT_EQ(vf_selection_count(layout->vf, nullptr), 2U);
		EXPECT_EQ(layout_image_get_fd(layout), second);

		layout_image_set_fd(layout, third);
		select_marks();
		EXPECT_EQ(vf_selection_count(layout->vf, nullptr), 2U);
		EXPECT_EQ(layout_image_get_fd(layout), third);

		file_data_set_mark(second, mark, FALSE);
		file_data_set_mark(third, mark, FALSE);
		select_marks();
		EXPECT_EQ(vf_selection_count(layout->vf, nullptr), 0U);
		EXPECT_EQ(layout_image_get_fd(layout), third);
		}
}

GtkWidget *find_rename_entry(GtkWidget *widget)
{
	if (GTK_IS_ENTRY(widget)) return widget;
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
		if (auto *entry = find_rename_entry(child)) return entry;
		}
	return nullptr;
}

void check_main_rename(LayoutWindow *layout, gboolean in_place, gboolean multiple)
{
	gtk_window_present(GTK_WINDOW(layout->window));
	const gint64 deadline = g_get_monotonic_time() + 200 * G_TIME_SPAN_MILLISECOND;
	while (g_get_monotonic_time() < deadline)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_usleep(1000);
		}
	options->file_ops.enable_in_place_rename = in_place;
	if (multiple) vf_select_all(layout->vf);
	// A stale context-menu target must not override the current selection.
	layout->vf->click_fd = vf_index_get_data(layout->vf, 2);
	const ActionDef *action = get_main_actions();
	while (action->action_name && g_strcmp0(action->action_name, "win.main-win-rename") != 0) ++action;
	ASSERT_NE(action->action_name, nullptr);
	action->callback(nullptr, nullptr, nullptr);
	while (g_main_context_iteration(nullptr, FALSE)) {}

	GtkWidget *entry = find_rename_entry(layout->vf->listview);
	const gboolean expect_inline = in_place && !multiple && layout->vf->type == FILEVIEW_LIST;
	EXPECT_EQ(entry != nullptr, expect_inline != FALSE);
	if (entry)
		{
		EXPECT_STREQ(gtk_editable_get_text(GTK_EDITABLE(entry)), "0.jpg");
		g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(entry);
		for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
			{
			g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
			if (!GTK_IS_EVENT_CONTROLLER_KEY(controller)) continue;
			gboolean handled = FALSE;
			g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_Escape, 0, GDK_NO_MODIFIER_MASK, &handled);
			}
		}
	gboolean found_dialog = FALSE;
	GListModel *windows = gtk_window_get_toplevels();
	for (guint i = g_list_model_get_n_items(windows); i > 0; --i)
		{
		g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i - 1));
		const gchar *title = gtk_window_get_title(window);
		if (title && g_str_has_prefix(title, "Rename"))
			{
			found_dialog = TRUE;
			gtk_window_close(window);
			}
		}
	EXPECT_EQ(found_dialog != FALSE, expect_inline == FALSE);
	while (g_main_context_iteration(nullptr, FALSE)) {}
}

TEST_P(RepeatedDelete, MainRenameHonorsInPlaceSetting)
{
	check_main_rename(layout, std::get<1>(GetParam()), FALSE);
}

TEST_P(RepeatedDelete, MainRenameUsesDialogForMultipleFiles)
{
	check_main_rename(layout, std::get<1>(GetParam()), TRUE);
}

TEST_P(RepeatedDelete, RefreshesSelectionBeforeTheNextDelete)
{
	const char *name = std::get<1>(GetParam()) ? "win.main-win-delete" : "win.main-win-delete-permanent";
	const ActionDef *action = get_main_actions();
	while (action->action_name && g_strcmp0(action->action_name, name) != 0) ++action;
	ASSERT_NE(action->action_name, nullptr);
	for (int i = 0; i < 3; ++i)
		{
		g_autofree gchar *filename = g_strdup_printf("%d.jpg", i);
		g_autofree gchar *path = g_build_filename(directory, filename, nullptr);
		action->callback(nullptr, nullptr, nullptr);
		const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
		while (isname(path) && g_get_monotonic_time() < deadline)
			{
			g_main_context_iteration(nullptr, FALSE);
			g_usleep(1000);
			}
		ASSERT_FALSE(isname(path));
		// Repeat Delete before the lower-priority files-pane refresh runs.
		ASSERT_NE(layout->vf->refresh_idle_id, 0U);
		}
	action->callback(nullptr, nullptr, nullptr);
	EXPECT_EQ(vf_selection_count(layout->vf, nullptr), 0U);
	EXPECT_EQ(layout->vf->refresh_idle_id, 0U);
}

TEST_P(RepeatedDelete, ShiftArrowsExtendAndShrinkImmediatelyAfterAnchorRemoval)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	auto *vf = layout->vf;
	const gboolean saved_rectangular = options->collections.rectangular_selection;
	options->collections.rectangular_selection = std::get<1>(GetParam());
	// Establish the first image as the keyboard anchor.
	vficon_press_key_cb(vf, vf->listview, GDK_KEY_Right, static_cast<GdkModifierType>(0));
	vficon_press_key_cb(vf, vf->listview, GDK_KEY_Left, static_cast<GdkModifierType>(0));
	EXPECT_EQ(vf->click_fd, vf_index_get_data(vf, 0));
	g_autofree gchar *path = g_build_filename(directory, "0.jpg", nullptr);
	g_autofree gchar *moved = g_build_filename(options->file_ops.safe_delete_path, "moved.jpg", nullptr);
	if (std::get<1>(GetParam()))
		{
		EXPECT_EQ(g_mkdir(options->file_ops.safe_delete_path, 0700), 0);
		EXPECT_EQ(g_rename(path, moved), 0);
		}
	else
		{
		EXPECT_EQ(g_unlink(path), 0);
		}
	vf_refresh(vf);
	EXPECT_EQ(vf_selection_count(vf, nullptr), 1U);
	EXPECT_EQ(vf->click_fd, vf_index_get_data(vf, 0));
	vficon_press_key_cb(vf, vf->listview, GDK_KEY_Right, GDK_SHIFT_MASK);
	EXPECT_EQ(vf_selection_count(vf, nullptr), 2U);
	vficon_press_key_cb(vf, vf->listview, GDK_KEY_Left, GDK_SHIFT_MASK);
	EXPECT_EQ(vf_selection_count(vf, nullptr), 1U);
	EXPECT_TRUE(vficon_is_selected(vf, vf_index_get_data(vf, 0)));
	options->collections.rectangular_selection = saved_rectangular;
	if (std::get<1>(GetParam()))
		{
		EXPECT_EQ(g_unlink(moved), 0);
		EXPECT_EQ(g_rmdir(options->file_ops.safe_delete_path), 0);
		}
}

TEST_P(RepeatedDelete, RefreshPreservesSurvivingKeyboardAnchor)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	auto *vf = layout->vf;
	vficon_press_key_cb(vf, vf->listview, GDK_KEY_Right, static_cast<GdkModifierType>(0));
	FileDataRef anchor(vf->click_fd);
	g_autofree gchar *path = g_build_filename(directory, "0.jpg", nullptr);
	EXPECT_EQ(g_unlink(path), 0);
	vf_refresh(vf);
	EXPECT_EQ(vf->click_fd, *anchor);
	vficon_press_key_cb(vf, vf->listview, GDK_KEY_Right, GDK_SHIFT_MASK);
	EXPECT_EQ(vf_selection_count(vf, nullptr), 2U);
	vficon_press_key_cb(vf, vf->listview, GDK_KEY_Left, GDK_SHIFT_MASK);
	EXPECT_EQ(vf_selection_count(vf, nullptr), 1U);
}

TEST_P(RepeatedDelete, ViewSwitchWaitsForMenuActionToReturn)
{
	auto *previous = layout->vf;
	const auto target = previous->type == FILEVIEW_LIST ? FILEVIEW_ICON : FILEVIEW_LIST;
	layout_views_set(layout, layout->options.dir_view_type, target);
	EXPECT_EQ(layout->vf, previous);
	EXPECT_NE(layout->views_idle_id, 0U);
	const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
	while (layout->views_idle_id && g_get_monotonic_time() < deadline)
		{
		g_main_context_iteration(nullptr, FALSE);
		g_usleep(1000);
		}
	ASSERT_EQ(layout->views_idle_id, 0U);
	EXPECT_EQ(layout->vf->type, target);
	EXPECT_EQ(vf_count(layout->vf), 3U);
}

TEST_P(RepeatedDelete, ViewSwitchClosesContextMenu)
{
	gtk_window_present(GTK_WINDOW(layout->window));
	const gint64 map_deadline = g_get_monotonic_time() + (5 * G_TIME_SPAN_SECOND);
	while (!gtk_widget_get_mapped(layout->vf->listview) && g_get_monotonic_time() < map_deadline)
		g_main_context_iteration(nullptr, FALSE);
	ASSERT_TRUE(gtk_widget_get_mapped(layout->vf->listview));

	auto *previous_view = layout->vf->listview;
	g_object_add_weak_pointer(G_OBJECT(previous_view), reinterpret_cast<gpointer *>(&previous_view));
	layout->vf->popup = vf_pop_menu(layout->vf, previous_view, 10, 10);
	g_autoptr(GtkWidget) menu = GTK_WIDGET(g_object_ref(layout->vf->popup));
	gtk_popover_popdown(GTK_POPOVER(menu));
	const auto target = layout->vf->type == FILEVIEW_LIST ? FILEVIEW_ICON : FILEVIEW_LIST;
	layout_views_set(layout, layout->options.dir_view_type, target);
	const gint64 deadline = g_get_monotonic_time() + (5 * G_TIME_SPAN_SECOND);
	while (layout->views_idle_id && g_get_monotonic_time() < deadline)
		g_main_context_iteration(nullptr, FALSE);
	EXPECT_EQ(layout->views_idle_id, 0U);
	EXPECT_EQ(gtk_widget_get_parent(menu), nullptr);
	EXPECT_EQ(previous_view, nullptr);
	if (previous_view) g_object_remove_weak_pointer(G_OBJECT(previous_view), reinterpret_cast<gpointer *>(&previous_view));
	EXPECT_EQ(layout->vf->type, target);
	EXPECT_EQ(vf_count(layout->vf), 3U);
}

TEST_P(RepeatedDelete, ClosingWindowCancelsPendingViewSwitch)
{
	const auto target = layout->vf->type == FILEVIEW_LIST ? FILEVIEW_ICON : FILEVIEW_LIST;
	layout_views_set(layout, layout->options.dir_view_type, target);
	const guint source_id = layout->views_idle_id;
	ASSERT_NE(source_id, 0U);
	layout_free(layout);
	layout = nullptr;
	EXPECT_EQ(g_main_context_find_source_by_id(nullptr, source_id), nullptr);
}

INSTANTIATE_TEST_SUITE_P(FileViews, RepeatedDelete,
                        testing::Combine(testing::Values(FILEVIEW_LIST, FILEVIEW_ICON), testing::Bool()));

GtkWidget *find_file_widget(GtkWidget *widget, FileData *fd)
{
	if (g_object_get_data(G_OBJECT(widget), "view-file-fd") == fd) return widget;
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
		if (auto *found = find_file_widget(child, fd)) return found;
		}
	return nullptr;
}

TEST_P(RepeatedDelete, IconHighlightFollowsSelectionOfItsWindow)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	g_autofree gchar *type = g_strdup_printf("%d", std::get<0>(GetParam()));
	g_autofree gchar *startup = g_strdup_printf("%d", STARTUP_PATH_HOME);
	const gchar *names[] = {"file_view_type", "home_path", "startup_path", nullptr};
	const gchar *values[] = {type, directory, startup, nullptr};
	std::unique_ptr<LayoutWindow, decltype(&layout_free)> other(layout_new_from_config(names, values, FALSE), layout_free);
	ASSERT_NE(other, nullptr);
	auto *fd = vf_index_get_data(layout->vf, 0);
	gtk_window_present(GTK_WINDOW(layout->window));
	gtk_window_present(GTK_WINDOW(other->window));
	const gint64 end = g_get_monotonic_time() + (5 * G_TIME_SPAN_SECOND);
	while ((!find_file_widget(layout->vf->listview, fd) || !find_file_widget(other->vf->listview, fd)) && g_get_monotonic_time() < end)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_usleep(1000);
		}
	const auto highlighted = [fd](const LayoutWindow *lw)
		{
		auto *widget = find_file_widget(lw->vf->listview, fd);
		return widget && gtk_widget_has_css_class(widget, "view-file-grid-selected");
		};

	vf_select_none(other->vf);
	vf_select_by_fd(layout->vf, fd);
	EXPECT_TRUE(highlighted(layout));
	EXPECT_FALSE(highlighted(other.get()));
	vf_select_by_fd(other->vf, fd);
	EXPECT_TRUE(highlighted(other.get()));
	vf_select_none(layout->vf);
	EXPECT_FALSE(highlighted(layout));
	EXPECT_TRUE(highlighted(other.get()));
}

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
// Issue #2845: preserve the viewport when deleting through the mapped main window.
class DeletionViewport : public RepeatedDelete
{
protected:
	void SetUp() override
	{
		RepeatedDelete::SetUp();
		if (!layout) return;
		saved_thumbnail_size = options->thumbnails.size;
		const gchar *source_path = g_getenv("GEEQIE_TEST_DELETE_SOURCE");
		if (source_path)
			{
			g_autoptr(GDir) source = g_dir_open(source_path, 0, nullptr);
			ASSERT_NE(source, nullptr);
			while (const gchar *name = g_dir_read_name(source))
				{
				g_autofree gchar *from = g_build_filename(source_path, name, nullptr);
				if (!g_file_test(from, G_FILE_TEST_IS_REGULAR)) continue;
				g_autofree gchar *to = g_build_filename(directory, name, nullptr);
				g_autoptr(GFile) from_file = g_file_new_for_path(from);
				g_autoptr(GFile) to_file = g_file_new_for_path(to);
				ASSERT_TRUE(g_file_copy(from_file, to_file, G_FILE_COPY_ALL_METADATA, nullptr, nullptr, nullptr, nullptr));
				}
			}
		else
			{
			for (int i = 0; i < sample_count; ++i)
				{
				g_autofree gchar *name = g_strdup_printf("sample-%03d.png", i);
				g_autofree gchar *path = g_build_filename(directory, name, nullptr);
				g_autoptr(GdkPixbuf) image = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 64, 48);
				gdk_pixbuf_fill(image, 0x4080c0ff);
				ASSERT_TRUE(gdk_pixbuf_save(image, path, "png", nullptr, nullptr));
				}
			}
		options->thumbnails.size = {96, 72};
		vf_refresh(layout->vf);
		if (layout->vf->type == FILEVIEW_LIST)
			vf_thumb_set(layout->vf, !std::get<1>(GetParam()));
		gtk_window_set_default_size(GTK_WINDOW(layout->window), source_path ? 901 : 1000, source_path ? 758 : 600);
		if (source_path)
			{
			layout_sort_set_files(layout, {SORT_TIME, TRUE, TRUE});
			gtk_paned_set_position(GTK_PANED(layout->h_pane), 514);
			gtk_paned_set_position(GTK_PANED(layout->v_pane), 397);
			}
		gtk_window_present(GTK_WINDOW(layout->window));
		settle();
	}

	void TearDown() override
	{
		if (directory)
			{
			g_autoptr(GDir) generated = g_dir_open(directory, 0, nullptr);
			while (const gchar *name = g_dir_read_name(generated))
				{
				g_autofree gchar *path = g_build_filename(directory, name, nullptr);
				if (!g_file_test(path, G_FILE_TEST_IS_DIR)) g_remove(path);
				}
			}
		if (directory) options->thumbnails.size = saved_thumbnail_size;
		RepeatedDelete::TearDown();
	}

	GqSize saved_thumbnail_size{};
	static constexpr int sample_count = 180;

	static void settle()
	{
		const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
		while (g_get_monotonic_time() < deadline)
			{
			g_main_context_iteration(nullptr, FALSE);
			g_usleep(1000);
			}
	}

	void check_missing_file_replacement(SortType sort, gboolean ascending, bool last)
	{
		auto *vf = layout->vf;
		layout_sort_set_files(layout, {sort, ascending, TRUE});
		const int target = last ? vf_count(vf) - 1 : vf_count(vf) / 2;
		auto removed = FileDataRef(vf_index_get_data(vf, target));
		const int index = vf_index_by_fd(vf, removed);
		auto next = FileDataRef(vf_index_get_data(vf, last ? index - 1 : index + 1));
		vf_select_by_fd(vf, removed);
		vf_scroll_to_file(vf, removed);
		settle();
		ASSERT_GT(removed->date, 0);
		ASSERT_GT(removed->size, 0);
		ASSERT_EQ(g_remove(removed->path), 0);
		// The filesystem monitor may observe the missing file before the pane refresh.
		file_data_check_changed_files(removed);
		ASSERT_EQ(removed->date, 0);
		ASSERT_EQ(removed->size, 0);
		vf_refresh(vf);
		settle();
		g_autoptr(FileDataList) selected = vf_selection_get_list(vf);
		ASSERT_EQ(g_list_length(selected), 1U);
		EXPECT_EQ(selected->data, static_cast<FileData *>(next));
		EXPECT_EQ(layout_image_get_fd(layout), static_cast<FileData *>(next));
	}

	void check_deletion(int count, bool context_menu, bool keyboard = false, bool confirm = false)
	{
		auto *vf = layout->vf;
		int target_index = vf_count(vf) / 2;
		if (const gchar *name = g_getenv("GEEQIE_TEST_DELETE_FILE"))
			{
			target_index = -1;
			for (guint i = 0; i < vf_count(vf); ++i)
				if (g_strcmp0(vf_index_get_data(vf, i)->name, name) == 0) target_index = i;
			}
		ASSERT_GT(target_index, 0);
		const guint initial_count = vf_count(vf);
		auto target = FileDataRef(vf_index_get_data(vf, target_index));
		// Thumbnail rows can fill the pane before the complete range is visible.
		// Use its next survivor there; keep the preceding reference for other views.
		const bool after_selection = count > 1 && vf->type == FILEVIEW_LIST && VFLIST(vf)->thumbs_enabled;
		const int anchor_index = after_selection ? target_index + count : target_index - 1;
		auto anchor = FileDataRef(vf_index_get_data(vf, anchor_index));
		SCOPED_TRACE(target->name);
		vf_select_by_fd(vf, target);
		if (count > 1)
			{
			g_autoptr(FileDataList) selection = nullptr;
			for (int i = 0; i < count; ++i)
				selection = g_list_append(selection, file_data_ref(vf_index_get_data(vf, target_index + i)));
			vf_select_none(vf);
			vf_select_list(vf, selection);
			}
		vf_scroll_to_file(vf, target);
		settle();
		const auto anchor_y = [&]() -> double
			{
			if (vf->type == FILEVIEW_ICON)
				{
				auto *widget = find_file_widget(vf->listview, anchor);
				if (!widget) return -10000;
				graphene_rect_t bounds;
				if (!gtk_widget_compute_bounds(widget, vf->scrolled, &bounds)) return -10000;
				return bounds.origin.y;
				}
			g_autoptr(GtkTreePath) path = gtk_tree_path_new_from_indices(vf_index_by_fd(vf, anchor), -1);
			GdkRectangle bounds;
			gtk_tree_view_get_background_area(GTK_TREE_VIEW(vf->listview), path, nullptr, &bounds);
			return bounds.y;
			};
		if (context_menu) vf_select_by_fd(vf, anchor);
		settle();
		auto *scrolled = vf->type == FILEVIEW_LIST ? VFLIST(vf)->name_scrolled : vf->scrolled;
		auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scrolled));
		// Put the surviving reference image inside the viewport, including in icon view.
		if (after_selection)
			{
			// Explicit navigation cancels a pending refresh restoration before
			// fitting the reference row into the usable viewport.
			vf_scroll_to_file(vf, anchor);
			}
		else
			{
			gtk_adjustment_set_value(adjustment, gtk_adjustment_get_value(adjustment) + anchor_y() - 100);
			}
		settle();
		g_autofree gchar *xdotool = nullptr;
		g_autofree gchar *window_id = nullptr;
		if (keyboard)
			{
			xdotool = g_find_program_in_path("xdotool");
			if (!xdotool || !g_getenv("DISPLAY")) GTEST_SKIP() << "Requires xdotool and X11";
#ifdef GDK_WINDOWING_X11
			if (!GDK_IS_X11_DISPLAY(gtk_widget_get_display(layout->window))) GTEST_SKIP() << "Requires X11";
			window_id = g_strdup_printf("%lu", gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(layout->window))));
#else
			GTEST_SKIP() << "Requires X11";
#endif
			auto *widget = find_file_widget(vf->listview, target);
			ASSERT_NE(widget, nullptr);
			graphene_rect_t bounds;
			ASSERT_TRUE(gtk_widget_compute_bounds(widget, layout->window, &bounds));
			g_autofree gchar *x = g_strdup_printf("%d", static_cast<int>(bounds.origin.x + bounds.size.width / 2));
			g_autofree gchar *y = g_strdup_printf("%d", static_cast<int>(bounds.origin.y + bounds.size.height / 2));
			const gchar *click[] = {xdotool, "windowfocus", "--sync", window_id,
			                        "mousemove", "--window", window_id, x, y, "click", "1", nullptr};
			gint status = 0;
			ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(click), nullptr, G_SPAWN_DEFAULT,
			                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
			ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
			settle();
			ASSERT_TRUE(vficon_is_selected(vf, target));
			// Focusing the clicked icon can scroll its row into view. Choose a
			// surviving reference from that final viewport, before pressing Delete.
			if (anchor_y() < 0 || anchor_y() >= gtk_widget_get_height(scrolled))
				{
				for (auto *candidate : vficon_thumb_visible(vf))
					{
					if (candidate == static_cast<FileData *>(target)) continue;
					auto *reference = find_file_widget(vf->listview, candidate);
					graphene_rect_t visible;
					if (reference && gtk_widget_compute_bounds(reference, scrolled, &visible) &&
					    visible.origin.y >= 0 && visible.origin.y < gtk_widget_get_height(scrolled))
						{
						anchor = FileDataRef(candidate);
						break;
						}
					}
				}
			}
		options->file_ops.confirm_delete = confirm;
		options->file_ops.confirm_move_to_trash = confirm;
		if (keyboard) options->file_ops.safe_delete_enable = TRUE;
		const double before = anchor_y();
		SCOPED_TRACE(testing::Message() << "Reference y=" << before
		             << ", scroll page=" << gtk_adjustment_get_page_size(adjustment)
		             << ", scroller height=" << gtk_widget_get_height(scrolled));
		ASSERT_GE(before, 0);
		ASSERT_LT(before, gtk_widget_get_height(scrolled));
		if (vf->type == FILEVIEW_LIST)
			{
			ASSERT_LT(before, gtk_adjustment_get_page_size(adjustment));
			g_autoptr(GtkTreePath) first = nullptr;
			g_autoptr(GtkTreePath) last = nullptr;
			ASSERT_TRUE(gtk_tree_view_get_visible_range(GTK_TREE_VIEW(vf->listview), &first, &last));
			g_autoptr(GtkTreePath) reference = gtk_tree_path_new_from_indices(vf_index_by_fd(vf, anchor), -1);
			ASSERT_GE(gtk_tree_path_compare(reference, first), 0);
			ASSERT_LE(gtk_tree_path_compare(reference, last), 0);
			}
		ASSERT_GT(gtk_adjustment_get_value(adjustment), 0);
		if (keyboard)
			{
			const gchar *keys[] = {xdotool, "windowfocus", "--sync", window_id,
			                       "key", "--clearmodifiers", "Delete", nullptr};
			gint status = 0;
			ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(keys), nullptr, G_SPAWN_DEFAULT,
			                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
			ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
			}
		else if (context_menu)
			{
			vf->click_fd = target;
			vf_pop_menu(vf);
			ASSERT_TRUE(gtk_widget_activate_action(layout->window, "win.view-file-delete-permanent", nullptr));
			}
		else
			{
			const ActionDef *action = get_main_actions();
			const gchar *action_name = confirm ? "win.main-win-delete" : "win.main-win-delete-permanent";
			while (action->action_name && g_strcmp0(action->action_name, action_name) != 0) ++action;
			ASSERT_NE(action->action_name, nullptr);
			action->callback(nullptr, nullptr, nullptr);
			}
		settle();
		if (confirm)
			{
			bool accepted = false;
			auto *windows = gtk_window_get_toplevels();
			for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
				{
				g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
				const gchar *title = gtk_window_get_title(window);
				if (!title || !g_str_has_prefix(title, "Move to Trash")) continue;
				auto *button = gtk_window_get_default_widget(window);
				ASSERT_TRUE(GTK_IS_BUTTON(button));
				if (keyboard)
					{
#ifdef GDK_WINDOWING_X11
					g_autofree gchar *dialog_id = g_strdup_printf("%lu", gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(window))));
					const gchar *keys[] = {xdotool, "windowfocus", "--sync", dialog_id,
					                       "key", "--clearmodifiers", "Return", nullptr};
					gint status = 0;
					ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(keys), nullptr, G_SPAWN_DEFAULT,
					                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
					ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
#endif
					}
				else
					{
					ASSERT_TRUE(gtk_widget_activate(button));
					}
				accepted = true;
				break;
				}
			ASSERT_TRUE(accepted);
			settle();
			}
		ASSERT_FALSE(isname(target->path));
		if (g_getenv("GEEQIE_TEST_DELETE_SOURCE"))
			EXPECT_LT(vf_count(vf), initial_count); // Removing a grouped image can also remove visible sidecars.
		else
			EXPECT_EQ(vf_count(vf), initial_count - count);
		EXPECT_GT(vf_selection_count(vf, nullptr), 0U);
		EXPECT_NEAR(anchor_y(), before, 1.0) << "A surviving image above the deletion moved on screen";
	}
};

TEST_P(DeletionViewport, SingleImageKeepsNearbyImageInPlace)
{
	check_deletion(1, false);
}

TEST_P(DeletionViewport, MultipleImagesKeepNearbyImageInPlace)
{
	if (layout->vf->type == FILEVIEW_LIST && VFLIST(layout->vf)->thumbs_enabled)
		{
		// The complete selection need not fit inside the thumbnail list pane.
		gtk_widget_set_size_request(layout->vf->scrolled, -1, 200);
		gtk_paned_set_position(GTK_PANED(layout->v_pane), gtk_widget_get_height(layout->v_pane) - 200);
		settle();
		}
	check_deletion(3, false);
}

TEST_P(DeletionViewport, UnselectedContextTargetKeepsNearbyImageInPlace)
{
	check_deletion(1, true);
}
TEST_P(DeletionViewport, IconKeyboardDeletionKeepsNearbyImageInPlace)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	check_deletion(1, false, true);
}

TEST_P(DeletionViewport, IconConfirmedKeyboardDeletionKeepsNearbyImageInPlace)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	for (int i = 0; i < (g_getenv("GEEQIE_TEST_DELETE_FILE") ? 1 : 3); ++i) check_deletion(1, false, true, true);
}

TEST_P(DeletionViewport, IconConfirmedDeletionAfterFocusReturnKeepsNearbyImageInPlace)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	gtk_widget_grab_focus(layout->vf->listview);
	for (int i = 0; i < (g_getenv("GEEQIE_TEST_DELETE_FILE") ? 1 : 3); ++i) check_deletion(1, false, false, true);
}

TEST_P(DeletionViewport, DateSortedDeletionSelectsTheNextSurvivingImage)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	check_missing_file_replacement(SORT_TIME, TRUE, false);
}

TEST_P(DeletionViewport, DescendingDateDeletionSelectsTheNextSurvivingImage)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	check_missing_file_replacement(SORT_TIME, FALSE, false);
}

TEST_P(DeletionViewport, LastDateSortedImageDeletionSelectsThePreviousSurvivor)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	check_missing_file_replacement(SORT_TIME, TRUE, true);
}

TEST_P(DeletionViewport, SizeSortedDeletionSelectsTheNextSurvivingImage)
{
	if (layout->vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	check_missing_file_replacement(SORT_SIZE, TRUE, false);
}

TEST_P(DeletionViewport, NavigationOverridesPendingViewportRestoration)
{
	auto *vf = layout->vf;
	vf_scroll_to_file(vf, vf_index_get_data(vf, 90));
	settle();
	vf_refresh(vf);
	auto first = FileDataRef(vf_index_get_data(vf, 0));
	vf_select_by_fd(vf, first);
	vf_scroll_to_file(vf, first);
	settle();
	g_autoptr(FileDataList) selected = vf_selection_get_list(vf);
	EXPECT_NE(g_list_find(selected, static_cast<FileData *>(first)), nullptr);
	auto *scrolled = vf->type == FILEVIEW_LIST ? VFLIST(vf)->name_scrolled : vf->scrolled;
	auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scrolled));
	EXPECT_NEAR(gtk_adjustment_get_value(adjustment), 0, 1.0);
}

#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

INSTANTIATE_TEST_SUITE_P(FileViews, DeletionViewport,
                        testing::Values(std::make_tuple(FILEVIEW_LIST, false),
                                        std::make_tuple(FILEVIEW_LIST, true),
                                        std::make_tuple(FILEVIEW_ICON, false)));

// Loading color labels changes the visible rows at startup, which can hide a
// startup scroll that GTK still has pending.
class ViewportWithoutColorLabels : public DeletionViewport
{
protected:
	void SetUp() override
	{
		if (!options) options = conf_options_new();
		saved_color_labels = options->color_labels.enabled;
		options->color_labels.enabled = FALSE;
		DeletionViewport::SetUp();
	}

	void TearDown() override
	{
		DeletionViewport::TearDown();
		options->color_labels.enabled = saved_color_labels;
	}

	gboolean saved_color_labels = FALSE;
};

TEST_P(ViewportWithoutColorLabels, HighlightingRowKeepsScrollPosition)
{
	auto *vf = layout->vf;
	auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(VFLIST(vf)->name_scrolled));
	// The startup scroll runs in the first frames, which can take long to appear.
	// A refresh for the new files also restores the earlier position for some frames.
	auto *clock = gtk_widget_get_frame_clock(vf->listview);
	const auto scrolling = [vf, clock]()
		{
		return gdk_frame_clock_get_frame_counter(clock) < 5 || VFLIST(vf)->scroll_tick_id != 0;
		};
	for (gint i = 0; i < 10 && scrolling(); ++i) settle();
	ASSERT_FALSE(scrolling());
	gtk_adjustment_set_value(adjustment, gtk_adjustment_get_upper(adjustment) / 2);
	settle();
	const double before = gtk_adjustment_get_value(adjustment);
	ASSERT_GT(before, 0);
	const auto visible = vflist_thumb_visible(vf);
	ASSERT_FALSE(visible.empty());
	vflist_color_set(vf, visible.front(), TRUE);
	settle();
	EXPECT_NEAR(gtk_adjustment_get_value(adjustment), before, 1.0);
}

TEST_P(ViewportWithoutColorLabels, UnselectedContextTargetKeepsNearbyImageInPlace)
{
	check_deletion(1, true);
}

INSTANTIATE_TEST_SUITE_P(FileViews, ViewportWithoutColorLabels,
                        testing::Values(std::make_tuple(FILEVIEW_LIST, false),
                                        std::make_tuple(FILEVIEW_LIST, true)));

class GroupedFileRefresh : public testing::TestWithParam<bool>
{
protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		setup_default_options(options);
		filter_add_defaults();
		filter_rebuild();
		sidecar_ext_parse(".cr2;.dng;.jpg");
		directory = g_dir_make_tmp("geeqie-group-refresh-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		g_autofree gchar *path = g_build_filename(directory, "sample.cr2", nullptr);
		ASSERT_TRUE(g_file_set_contents(path, "original", -1, nullptr));
		auto dir_fd = FileData::new_dir(directory);
		vf = vf_new(FILEVIEW_LIST, dir_fd);
		gtk_widget_set_visible(VFLIST(vf)->details_scrolled, GetParam());
		window = gtk_window_new();
		gtk_window_set_child(GTK_WINDOW(window), vf->widget);
	}

	void TearDown() override
	{
		if (window) gtk_window_destroy(GTK_WINDOW(window));
		if (!directory) return;
		sidecar_ext_parse(options->sidecar.ext);
		for (const char *name : {"sample.cr2", "sample.dng", "sample.jpg"})
			{
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			g_remove(path);
			}
		g_rmdir(directory);
		g_free(directory);
	}

	ViewFile *vf = nullptr;
	GtkWidget *window = nullptr;
	gchar *directory = nullptr;
};

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
TEST_P(GroupedFileRefresh, RefreshDiscoversCompanionsWithoutChangingFolders)
{
	ASSERT_EQ(vf_count(vf), 1U);
	FileDataRef parent(vf_index_get_data(vf, 0));
	ASSERT_EQ(parent->sidecar_files, nullptr);
	vf_select_by_fd(vf, parent);
	auto *model = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
	GtkTreeIter root;
	ASSERT_TRUE(gtk_tree_model_get_iter_first(model, &root));
	EXPECT_EQ(gtk_tree_model_iter_n_children(model, &root), 0);
	int count = 0;
	for (const char *name : {"sample.dng", "sample.jpg"})
		{
		const auto version = parent->version;
		g_autofree gchar *path = g_build_filename(directory, name, nullptr);
		// Simulate an external converter without modifying the original image.
		ASSERT_TRUE(g_file_set_contents(path, "converted", -1, nullptr));
		ASSERT_TRUE(vf_refresh(vf));
		EXPECT_EQ(vf_count(vf), 1U);
		EXPECT_EQ(vf_index_get_data(vf, 0), *parent);
		EXPECT_GT(parent->version, version);
		ASSERT_EQ(g_list_length(parent->sidecar_files), ++count);
		ASSERT_TRUE(gtk_tree_model_get_iter_first(model, &root));
		EXPECT_EQ(gtk_tree_model_iter_n_children(model, &root), count);
		gtk_tree_view_expand_all(GTK_TREE_VIEW(vf->listview));
		const auto rows = vflist_thumb_rows(vf);
		auto *companion = static_cast<FileData *>(g_list_last(parent->sidecar_files)->data);
		EXPECT_NE(std::find(rows.begin(), rows.end(), companion), rows.end());
		EXPECT_TRUE(vflist_is_selected(vf, parent));

		const auto unchanged_version = parent->version;
		ASSERT_TRUE(vf_refresh(vf));
		EXPECT_EQ(parent->version, unchanged_version);
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

INSTANTIATE_TEST_SUITE_P(FileViews, GroupedFileRefresh, testing::Bool());

class RevealFile : public testing::TestWithParam<std::tuple<FileViewType, bool>>
{
protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		setup_default_options(options);
		saved_thumbnail_size = options->thumbnails.size;
		saved_rectangular = options->collections.rectangular_selection;
		options->thumbnails.size = {128, 96};
		g_object_get(gtk_settings_get_default(), "gtk-enable-animations", &saved_animations, nullptr);
		g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, nullptr);
		filter_add_defaults();
		filter_rebuild();
		directory = g_dir_make_tmp("geeqie-reveal-file-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		for (int i = 0; i < 150; ++i)
			{
			g_autofree gchar *name = g_strdup_printf("%03d.svg", i);
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			ASSERT_TRUE(g_file_set_contents(path, "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'/>", -1, nullptr));
			}
		auto *dir_fd = file_data_new_dir(directory);
		vf = vf_new(std::get<0>(GetParam()), dir_fd);
		file_data_unref(dir_fd);
		if (vf->type == FILEVIEW_LIST) gtk_widget_set_visible(VFLIST(vf)->details_scrolled, std::get<1>(GetParam()));
		window = gtk_window_new();
		auto *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
		entry = gtk_entry_new();
		gtk_box_append(GTK_BOX(box), entry);
		gtk_box_append(GTK_BOX(box), vf->widget);
		gtk_window_set_child(GTK_WINDOW(window), box);
		gtk_window_set_default_size(GTK_WINDOW(window), 600, 300);
		gtk_window_present(GTK_WINDOW(window));
		settle();
	}

	void TearDown() override
	{
		if (window) gtk_window_destroy(GTK_WINDOW(window));
		if (!directory) return;
		options->thumbnails.size = saved_thumbnail_size;
		options->collections.rectangular_selection = saved_rectangular;
		g_object_set(gtk_settings_get_default(), "gtk-enable-animations", saved_animations, nullptr);
		for (int i = 0; i < 150; ++i)
			{
			g_autofree gchar *name = g_strdup_printf("%03d.svg", i);
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			g_remove(path);
			}
		g_rmdir(directory);
		g_free(directory);
	}

	static void settle()
	{
		const gint64 deadline = g_get_monotonic_time() + (350 * G_TIME_SPAN_MILLISECOND);
		while (g_get_monotonic_time() < deadline)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			g_usleep(1000);
			}
	}

	ViewFile *vf = nullptr;
	GtkWidget *window = nullptr;
	GtkWidget *entry = nullptr;
	GqSize saved_thumbnail_size{};
	gboolean saved_rectangular = FALSE;
	gboolean saved_animations = TRUE;
	gchar *directory = nullptr;
};

class ThumbnailWorkingSet : public RevealFile
{
protected:
	void SetUp() override
	{
		RevealFile::SetUp();
		if (!vf) return;
		saved_background = options->thumbnails.background_generation;
		saved_caching = options->thumbnails.enable_caching;
		options->thumbnails.background_generation = FALSE;
		saved_budget = options->thumbnails.memory_cache_size;
		options->thumbnails.memory_cache_size = 1;
		if (vf->type == FILEVIEW_LIST) vf_thumb_set(vf, TRUE);
		vf_refresh(vf);
		settle();
	}

	void TearDown() override
	{
		if (extra_window) gtk_window_destroy(GTK_WINDOW(extra_window));
		sidecar_ext_parse(options->sidecar.ext);
		if (directory)
			{
			g_autofree gchar *sidecar = g_build_filename(directory, "075a.xmp", nullptr);
			g_remove(sidecar);
			g_autofree gchar *image = g_build_filename(directory, "075a.svg", nullptr);
			g_remove(image);
			g_autofree gchar *empty = g_build_filename(directory, "empty", nullptr);
			g_rmdir(empty);
			}
		if (vf)
			{
			options->thumbnails.memory_cache_size = saved_budget;
			options->thumbnails.background_generation = saved_background;
			options->thumbnails.enable_caching = saved_caching;
			}
		RevealFile::TearDown();
	}

	gboolean saved_background = FALSE;
	gboolean saved_caching = FALSE;
	gint saved_budget = 0;
	GtkWidget *extra_window = nullptr;
};

TEST_P(ThumbnailWorkingSet, LoadsOnlyNearbyFilesAndResumesAfterScrolling)
{
	auto *target = vf_index_get_data(vf, 120);
	vf_scroll_to_file(vf, target);
	settle();
	vf_thumb_stop(vf);
	for (GList *work = vf->list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		g_clear_object(&fd->thumb_pixbuf);
		vf_set_thumb_fd(vf, fd);
		}
	vf_thumb_update(vf);
	settle();
	ASSERT_NE(target->thumb_pixbuf, nullptr);
	EXPECT_EQ(vf_index_get_data(vf, 0)->thumb_pixbuf, nullptr);
	EXPECT_FALSE(vf->thumbs_running);
	const auto visible = vf->type == FILEVIEW_ICON ? vficon_thumb_visible(vf) : vflist_thumb_visible(vf);
	ASSERT_FALSE(visible.empty());
	for (auto *fd : visible) EXPECT_NE(fd->thumb_pixbuf, nullptr);
	vf_scroll_to_file(vf, vf_index_get_data(vf, 0));
	settle();
	EXPECT_NE(vf_index_get_data(vf, 0)->thumb_pixbuf, nullptr);
}

TEST_P(ThumbnailWorkingSet, BackgroundGenerationCachesTheRestAndDoesNotRetryEvictedFiles)
{
	// Use a new image rather than overwriting a source that may already be loading.
	// Small fixture images are deliberately not saved by the standard disk cache.
	g_autofree gchar *large = g_build_filename(directory, "999.png", nullptr);
	struct Cleanup
	{
		const gchar *path;
		~Cleanup() { g_unlink(path); }
	} cleanup{large};
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 512, 512);
	gdk_pixbuf_fill(pixels, 0xff0000ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, large, "png", nullptr, nullptr));
	vf_refresh(vf);
	options->thumbnails.background_generation = TRUE;
	options->thumbnails.enable_caching = TRUE;
	vf_thumb_update(vf);
	const gint64 deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
	do { settle(); } while (vf->thumbs_running && g_get_monotonic_time() < deadline);
	ASSERT_FALSE(vf->thumbs_running);
	// Loading finishes before asynchronous standard-cache writes complete.
	thumb_std_wait_for_saves();
	auto last = FileData::new_simple(large);
	ASSERT_GE(vf_index_by_fd(vf, last), 0);
	g_autofree gchar *cached = cache_find_location(CacheType::THUMB, last->path);
	if (options->thumbnails.spec_standard)
		{
		g_autofree gchar *uri = g_filename_to_uri(last->path, nullptr, nullptr);
		g_autofree gchar *hash = g_compute_checksum_for_string(G_CHECKSUM_MD5,
		    options->thumbnails.cache_into_dirs ? filename_from_path(uri) : uri, -1);
		g_autofree gchar *name = g_strconcat(hash, ".png", nullptr);
		g_free(cached);
		cached = options->thumbnails.cache_into_dirs ?
		    g_build_filename(directory, THUMB_FOLDER_LOCAL, THUMB_FOLDER_NORMAL, name, nullptr) :
		    g_build_filename(get_thumbnails_standard_cache_dir(), THUMB_FOLDER_NORMAL, name, nullptr);
		}
	ASSERT_NE(cached, nullptr);
	EXPECT_TRUE(g_file_test(cached, G_FILE_TEST_IS_REGULAR)) << cached;
	// Simulate eviction after a complete pass. Revisiting the same viewport must
	// not cause another background load of the off-screen file.
	g_clear_object(&last->thumb_pixbuf);
	vf_set_thumb_fd(vf, last);
	vf_thumbnail_schedule(vf);
	settle();
	EXPECT_EQ(last->thumb_pixbuf, nullptr);
	EXPECT_FALSE(vf->thumbs_running);
}

TEST_P(ThumbnailWorkingSet, BackgroundGenerationRequiresDiskCaching)
{
	options->thumbnails.background_generation = TRUE;
	options->thumbnails.enable_caching = FALSE;
	vf_thumb_update(vf);
	settle();
	EXPECT_EQ(vf_index_get_data(vf, 149)->thumb_pixbuf, nullptr);
	EXPECT_FALSE(vf->thumbs_running);
}

TEST_P(ThumbnailWorkingSet, ChangingToEmptyFolderDiscardsTheOldQueue)
{
	options->thumbnails.background_generation = TRUE;
	options->thumbnails.enable_caching = TRUE;
	g_autofree gchar *empty = g_build_filename(directory, "empty", nullptr);
	ASSERT_EQ(g_mkdir(empty, 0700), 0);
	vf_scroll_to_file(vf, vf_index_get_data(vf, 120));
	vf_thumb_update(vf);
	auto empty_fd = FileData::new_simple(empty);
	ASSERT_TRUE(vf_set_fd(vf, empty_fd));
	settle();
	EXPECT_EQ(vf_count(vf), 0U);
	EXPECT_EQ(vf_thumbnail_next(vf), nullptr);
	EXPECT_FALSE(vf->thumbs_running);
	auto original = FileData::new_simple(directory);
	ASSERT_TRUE(vf_set_fd(vf, original));
	settle();
	EXPECT_NE(vf_index_get_data(vf, 0)->thumb_pixbuf, nullptr);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
TEST_P(ThumbnailWorkingSet, EvictionDropsModelReferencesAndReloadsOnRevisit)
{
	auto *old = vf_index_get_data(vf, 80);
	g_clear_object(&old->thumb_pixbuf);
	old->thumb_pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 512, 512);
	gdk_pixbuf_fill(old->thumb_pixbuf, 0xff0000ff);
	GdkPixbuf *retained = old->thumb_pixbuf;
	g_object_add_weak_pointer(G_OBJECT(retained), reinterpret_cast<gpointer *>(&retained));
	vf_set_thumb_fd(vf, old);
	vf_thumbnail_loaded(vf, old);
	for (int i = 81; i < 90; ++i)
		{
		auto *fd = vf_index_get_data(vf, i);
		g_clear_object(&fd->thumb_pixbuf);
		fd->thumb_pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 512, 512);
		gdk_pixbuf_fill(fd->thumb_pixbuf, 0x00ff00ff);
		vf_set_thumb_fd(vf, fd);
		vf_thumbnail_loaded(vf, fd);
		}
	EXPECT_EQ(old->thumb_pixbuf, nullptr);
	EXPECT_EQ(retained, nullptr);
	if (retained) g_object_remove_weak_pointer(G_OBJECT(retained), reinterpret_cast<gpointer *>(&retained));
	if (vf->type == FILEVIEW_LIST)
		{
		auto *model = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
		GtkTreeIter iter;
		ASSERT_TRUE(gtk_tree_model_iter_nth_child(model, &iter, nullptr, 80));
		g_autoptr(GdkPixbuf) model_thumbnail = nullptr;
		gtk_tree_model_get(model, &iter, 2, &model_thumbnail, -1);
		EXPECT_EQ(model_thumbnail, nullptr);
		}
	EXPECT_LE(vf_thumbnail_resident_bytes(), 1024U * 1024U);
	const auto visible = vf->type == FILEVIEW_ICON ? vficon_thumb_visible(vf) : vflist_thumb_visible(vf);
	for (auto *fd : visible) EXPECT_NE(fd->thumb_pixbuf, nullptr);
	vf_scroll_to_file(vf, old);
	settle();
	EXPECT_NE(old->thumb_pixbuf, nullptr);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

TEST_P(ThumbnailWorkingSet, RefreshAndDeletionWhileLoadingKeepQueueValid)
{
	auto target = FileDataRef(vf_index_get_data(vf, 120));
	vf_scroll_to_file(vf, target);
	vf_thumb_update(vf);
	ASSERT_EQ(g_remove(target->path), 0);
	vf_refresh(vf);
	settle();
	EXPECT_EQ(vf_index_by_fd(vf, target), -1);
	EXPECT_FALSE(vf->thumbs_running);
	vf_scroll_to_file(vf, vf_index_get_data(vf, 0));
	settle();
	EXPECT_NE(vf_index_get_data(vf, 0)->thumb_pixbuf, nullptr);
}

TEST_P(ThumbnailWorkingSet, SharedBudgetProtectsVisibleThumbnailsInBothWindows)
{
	auto directory_fd = FileData::new_simple(directory);
	auto *other = vf_new(vf->type, directory_fd);
	if (other->type == FILEVIEW_LIST) vf_thumb_set(other, TRUE);
	vf_refresh(other);
	extra_window = gtk_window_new();
	gtk_window_set_child(GTK_WINDOW(extra_window), other->widget);
	gtk_window_set_default_size(GTK_WINDOW(extra_window), 600, 300);
	gtk_window_present(GTK_WINDOW(extra_window));
	settle();
	vf_scroll_to_file(other, vf_index_get_data(other, 120));
	settle();
	const auto first_visible = vf->type == FILEVIEW_ICON ? vficon_thumb_visible(vf) : vflist_thumb_visible(vf);
	const auto second_visible = other->type == FILEVIEW_ICON ? vficon_thumb_visible(other) : vflist_thumb_visible(other);
	ASSERT_FALSE(first_visible.empty());
	ASSERT_FALSE(second_visible.empty());
	for (auto *fd : {first_visible.front(), second_visible.front()})
		{
		g_clear_object(&fd->thumb_pixbuf);
		fd->thumb_pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 512, 512);
		gdk_pixbuf_fill(fd->thumb_pixbuf, 0xff0000ff);
		vf_set_thumb_fd(vf, fd);
		vf_set_thumb_fd(other, fd);
		vf_thumbnail_loaded(vf, fd);
		}
	EXPECT_NE(first_visible.front()->thumb_pixbuf, nullptr);
	EXPECT_NE(second_visible.front()->thumb_pixbuf, nullptr);
	EXPECT_GE(vf_thumbnail_resident_bytes(), 2U * 1024U * 1024U);
	gtk_window_destroy(GTK_WINDOW(extra_window));
	extra_window = nullptr;
	vf_thumbnail_schedule(vf);
	settle();
	EXPECT_NE(first_visible.front()->thumb_pixbuf, nullptr);
}

TEST_P(ThumbnailWorkingSet, CollectionUsesTheSameBoundedLoading)
{
	g_autoptr(CollectionData) collection = collection_new(nullptr);
	for (GList *work = vf->list; work; work = work->next)
		ASSERT_TRUE(collection_add(collection, static_cast<FileData *>(work->data), FALSE));
	ASSERT_TRUE(vf_set_collection(vf, collection));
	vf_scroll_to_file(vf, vf_index_get_data(vf, 120));
	settle();
	EXPECT_NE(vf_index_get_data(vf, 120)->thumb_pixbuf, nullptr);
	EXPECT_EQ(vf_index_get_data(vf, 60)->thumb_pixbuf, nullptr);
	EXPECT_FALSE(vf->thumbs_running);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
TEST_P(ThumbnailWorkingSet, ExpandedGroupsLoadVisibleSidecars)
{
	if (vf->type != FILEVIEW_LIST) GTEST_SKIP() << "Requires list view";
	g_autofree gchar *sidecar_path = g_build_filename(directory, "075a.xmp", nullptr);
	g_autofree gchar *image_path = g_build_filename(directory, "075a.svg", nullptr);
	ASSERT_TRUE(g_file_set_contents(image_path, "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'/>", -1, nullptr));
	ASSERT_TRUE(g_file_set_contents(sidecar_path, "metadata", -1, nullptr));
	sidecar_ext_parse(".svg;.xmp");
	auto parent = FileData::new_group(image_path);
	vf_refresh(vf);
	ASSERT_NE(parent->sidecar_files, nullptr);
	auto *sidecar = static_cast<FileData *>(parent->sidecar_files->data);
	gtk_tree_view_expand_all(GTK_TREE_VIEW(vf->listview));
	settle();
	vf_scroll_to_file(vf, sidecar);
	settle();
	const auto rows = vflist_thumb_rows(vf);
	EXPECT_NE(std::find(rows.begin(), rows.end(), sidecar), rows.end());
	const auto visible = vflist_thumb_visible(vf);
	EXPECT_NE(std::find(visible.begin(), visible.end(), sidecar), visible.end());
	EXPECT_NE(sidecar->thumb_pixbuf, nullptr);
	EXPECT_FALSE(vf->thumbs_running);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

INSTANTIATE_TEST_SUITE_P(FileViews, ThumbnailWorkingSet,
                        testing::Values(std::make_tuple(FILEVIEW_LIST, false),
                                        std::make_tuple(FILEVIEW_ICON, false)));

TEST_P(RevealFile, NavigationAfterDragMoveReplacesSelection)
{
	if (vf->type != FILEVIEW_LIST) GTEST_SKIP() << "Requires list view";
	vf_select_by_fd(vf, vf_index_get_data(vf, 0));
	g_autoptr(FileDataList) selected = nullptr;
	selected = g_list_append(selected, file_data_ref(vf_index_get_data(vf, 0)));
	selected = g_list_append(selected, file_data_ref(vf_index_get_data(vf, 1)));
	vf_select_list(vf, selected);
	// Pressing a selected row preserves the group until the drag finishes.
	vf->preserve_selection = TRUE;
	vf->drag_started = TRUE;
	vf->drag_selection = filelist_copy(selected);

	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(vf->listview);
	bool drag_ended = false;
	for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
		{
		g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
		if (!GTK_IS_DRAG_SOURCE(controller)) continue;
		g_signal_emit_by_name(controller, "drag-end", nullptr, FALSE);
		drag_ended = true;
		}
	ASSERT_TRUE(drag_ended);

	// Source rows disappear after the move; the following file is selected.
	for (GList *work = selected; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		ASSERT_EQ(g_remove(fd->path), 0);
		}
	vf_refresh(vf);
	ASSERT_EQ(vf_selection_count(vf, nullptr), 1U);
	ASSERT_TRUE(vflist_is_selected(vf, vf_index_get_data(vf, 0)));

	// Image-navigation shortcuts select the next file through this API.
	auto *next = vf_index_get_data(vf, 1);
	vf_select_by_fd(vf, next);
	EXPECT_EQ(vf_selection_count(vf, nullptr), 1U);
	EXPECT_TRUE(vflist_is_selected(vf, next));
}

TEST_P(RevealFile, DragKeepsPressedFilesAfterScrolling)
{
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (!xdotool || !g_getenv("DISPLAY")) GTEST_SKIP() << "Requires xdotool and X11";
	gtk_window_set_title(GTK_WINDOW(window), "Geeqie drag snapshot test");
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(vf->listview);
	GtkDragSource *source = nullptr;
	for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
		{
		g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
		if (GTK_IS_DRAG_SOURCE(controller)) source = GTK_DRAG_SOURCE(controller);
		}
	ASSERT_NE(source, nullptr);

	for (bool group : {false, true})
		{
		SCOPED_TRACE(group ? "selected group" : "unselected image");
		auto *first = vf_index_get_data(vf, 0);
		auto *second = vf_index_get_data(vf, 1);
		vf_select_none(vf);
		if (group)
			{
			g_autoptr(FileDataList) selection = g_list_append(nullptr, file_data_ref(first));
			selection = g_list_append(selection, file_data_ref(second));
			vf_select_list(vf, selection);
			}
		else vf_select_by_fd(vf, second);
		vf_scroll_to_file(vf, first);
		settle();

		graphene_point_t point{};
		bool found = false;
		for (int y = 0; y < gtk_widget_get_height(vf->listview) && !found; y += 4)
			for (int x = 0; x < gtk_widget_get_width(vf->listview); x += 4)
				if (vf_find_data_by_coord(vf, x, y, nullptr) == first)
					{
					point = {static_cast<float>(x), static_cast<float>(y)};
					found = true;
					break;
					}
		ASSERT_TRUE(found);
		graphene_point_t window_point;
		ASSERT_TRUE(gtk_widget_compute_point(vf->listview, window, &point, &window_point));
		const std::string x = std::to_string(static_cast<int>(window_point.x));
		const std::string y = std::to_string(static_cast<int>(window_point.y));
		const gchar *press[] = {xdotool, "search", "--name", "^Geeqie drag snapshot test$",
		                        "mousemove", "--window", "%1", x.c_str(), y.c_str(), "mousedown", "1", nullptr};
		ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(press), nullptr, G_SPAWN_DEFAULT,
		                         nullptr, nullptr, nullptr, nullptr, nullptr, nullptr));
		struct ReleaseMouse
		{
			const gchar *program;
			~ReleaseMouse()
			{
				const gchar *args[] = {program, "mouseup", "1", nullptr};
				g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
				             nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
			}
		} release_mouse{xdotool};
		settle();
		ASSERT_EQ(vf->drag_fd, first);
		vf_scroll_to_file(vf, vf_index_get_data(vf, 120));
		settle();
		ASSERT_NE(vf_find_data_by_coord(vf, point.x, point.y, nullptr), first);
		g_autoptr(GdkContentProvider) provider = nullptr;
		g_signal_emit_by_name(source, "prepare", static_cast<double>(point.x), static_cast<double>(point.y), &provider);
		ASSERT_NE(provider, nullptr);
		GValue value = G_VALUE_INIT;
		g_value_init(&value, GDK_TYPE_FILE_LIST);
		ASSERT_TRUE(gdk_content_provider_get_value(provider, &value, nullptr));
		auto *files = gdk_file_list_get_files(static_cast<GdkFileList *>(g_value_get_boxed(&value)));
		EXPECT_EQ(g_slist_length(files), group ? 2U : 1U);
		g_autofree gchar *path = g_file_get_path(G_FILE(files->data));
		EXPECT_STREQ(path, first->path);
		if (group && files->next)
			{
			g_autofree gchar *second_path = g_file_get_path(G_FILE(files->next->data));
			EXPECT_STREQ(second_path, second->path);
			}
		g_value_unset(&value);
		g_signal_emit_by_name(source, "drag-end", nullptr, FALSE);
		EXPECT_EQ(vf->drag_fd, nullptr);
		}
	settle();
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
TEST_P(RevealFile, ScrollsWithoutChangingSelectionOrFocus)
{
	auto *first = vf_index_get_data(vf, 0);
	auto *second = vf_index_get_data(vf, 1);
	auto *target = vf_index_get_data(vf, 120);
	ASSERT_NE(target, nullptr);
	vf_select_none(vf);
	g_autoptr(FileDataList) selection = g_list_append(nullptr, file_data_ref(first));
	selection = g_list_append(selection, file_data_ref(second));
	vf_select_list(vf, selection);
	gtk_widget_grab_focus(entry);
	settle();
	auto *focus = gtk_window_get_focus(GTK_WINDOW(window));
	auto *scrolled = vf->type == FILEVIEW_LIST ? VFLIST(vf)->name_scrolled : vf->scrolled;
	auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scrolled));
	gtk_adjustment_set_value(adjustment, 0);
	settle();
	EXPECT_EQ(gtk_adjustment_get_value(adjustment), 0);
	vf_scroll_to_file(vf, target);
	settle();
	EXPECT_GT(gtk_adjustment_get_value(adjustment), 0);
	EXPECT_EQ(gtk_window_get_focus(GTK_WINDOW(window)), focus);
	g_autoptr(FileDataList) after = vf_selection_get_list(vf);
	EXPECT_EQ(g_list_length(after), 2U);
	EXPECT_NE(g_list_find(after, first), nullptr);
	EXPECT_NE(g_list_find(after, second), nullptr);
	EXPECT_EQ(g_list_find(after, target), nullptr);
	if (vf->type == FILEVIEW_LIST)
		{
		auto *model = gtk_tree_view_get_model(GTK_TREE_VIEW(vf->listview));
		GtkTreeIter iter;
		ASSERT_TRUE(gtk_tree_model_iter_nth_child(model, &iter, nullptr, 120));
		EXPECT_TRUE(tree_view_row_is_visible(GTK_TREE_VIEW(vf->listview), &iter, TRUE));
		}
	else
		{
		auto *item = find_file_widget(vf->listview, target);
		ASSERT_NE(item, nullptr);
		graphene_rect_t bounds;
		ASSERT_TRUE(gtk_widget_compute_bounds(item, vf->scrolled, &bounds));
		EXPECT_GE(bounds.origin.y, 0);
		EXPECT_LE(bounds.origin.y + bounds.size.height, gtk_widget_get_height(vf->scrolled));
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

TEST_P(RevealFile, DownMovesOneDisplayedIconRowAfterSelectNone)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
	gtk_css_provider_load_from_string(css, ".view-file-grid-item { min-width: 350px; }");
	auto *display = gtk_widget_get_display(window);
	gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
	for (const int width : {600, 1000})
		{
		SCOPED_TRACE(width);
		gtk_window_set_default_size(GTK_WINDOW(window), width, 300);
		settle();
		auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vf->scrolled));
		gtk_adjustment_set_value(adjustment, 0);
		settle();
		auto *first = vf_index_get_data(vf, 0);
		auto *first_widget = find_file_widget(vf->listview, first);
		EXPECT_NE(first_widget, nullptr);
		if (!first_widget) continue;
		graphene_rect_t first_bounds{};
		EXPECT_TRUE(gtk_widget_compute_bounds(first_widget, vf->listview, &first_bounds));
		int next_row = 0;
		for (int i = 1; i < 12; ++i)
			{
			auto *item = find_file_widget(vf->listview, vf_index_get_data(vf, i));
			graphene_rect_t bounds{};
			if (item && gtk_widget_compute_bounds(item, vf->listview, &bounds) && bounds.origin.y > first_bounds.origin.y + 1)
				{
				next_row = i;
				break;
				}
			}
		EXPECT_GT(next_row, 0);
		if (!next_row) continue;
		auto *below = vf_index_get_data(vf, next_row);
		vf_select_none(vf);
		const ViewFileMouseButtonEvent click{vf->listview, GDK_BUTTON_PRIMARY,
		                                     first_bounds.origin.x + first_bounds.size.width / 2,
		                                     first_bounds.origin.y + 10, static_cast<GdkModifierType>(0), 1};
		vficon_press_cb(vf, click);
		vficon_release_cb(vf, click);
		EXPECT_TRUE(vficon_is_selected(vf, first));
		vficon_press_key_cb(vf, vf->listview, GDK_KEY_Down, static_cast<GdkModifierType>(0));
		EXPECT_EQ(VFICON(vf)->columns, next_row);
		EXPECT_EQ(VFICON(vf)->focus_fd, below);
		EXPECT_EQ(vf_selection_count(vf, nullptr), 1U);
		EXPECT_TRUE(vficon_is_selected(vf, below));
		vficon_press_key_cb(vf, vf->listview, GDK_KEY_Up, static_cast<GdkModifierType>(0));
		EXPECT_EQ(VFICON(vf)->focus_fd, first);
		vficon_press_key_cb(vf, vf->listview, GDK_KEY_Down, GDK_CONTROL_MASK);
		EXPECT_EQ(VFICON(vf)->focus_fd, below);
		EXPECT_TRUE(vficon_is_selected(vf, first));
		vficon_press_key_cb(vf, vf->listview, GDK_KEY_Down, GDK_CONTROL_MASK);
		EXPECT_EQ(VFICON(vf)->focus_fd, vf_index_get_data(vf, next_row * 2));
		EXPECT_EQ(vf_selection_count(vf, nullptr), 1U);
		EXPECT_TRUE(vficon_is_selected(vf, first));
		}
	gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(css));
}

TEST_P(RevealFile, CtrlDownMovesIconFocusWithoutChangingSelection)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (!xdotool || !g_getenv("DISPLAY")) GTEST_SKIP() << "Requires xdotool and X11";
	gtk_window_set_title(GTK_WINDOW(window), "Geeqie icon keyboard navigation test");
	auto *first = vf_index_get_data(vf, 0);
	vf_select_none(vf);
	vf_select_by_fd(vf, first);
	gtk_widget_grab_focus(vf->listview);
	settle();
	for (int i = 1; i <= 2; ++i)
		{
		const gchar *args[] = {xdotool, "search", "--name", "^Geeqie icon keyboard navigation test$",
		                       "windowfocus", "--sync", "key", "--clearmodifiers", "ctrl+Down", nullptr};
		gint status = 0;
		ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
		                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
		ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
		settle();
		EXPECT_EQ(VFICON(vf)->focus_fd, vf_index_get_data(vf, VFICON(vf)->columns * i));
		EXPECT_EQ(vf_selection_count(vf, nullptr), 1U);
		EXPECT_TRUE(vficon_is_selected(vf, first));
		auto *focused = find_file_widget(vf->listview, VFICON(vf)->focus_fd);
		ASSERT_NE(focused, nullptr);
		EXPECT_TRUE(gtk_widget_has_css_class(focused, "view-file-grid-focus"));
		guint outlined = 0;
		for (GList *work = vf->list; work; work = work->next)
			{
			auto *item = find_file_widget(vf->listview, static_cast<FileData *>(work->data));
			if (item && gtk_widget_has_css_class(item, "view-file-grid-focus")) ++outlined;
			}
		EXPECT_EQ(outlined, 1U);
		}
	auto *focused = find_file_widget(vf->listview, VFICON(vf)->focus_fd);
	ASSERT_NE(focused, nullptr);
	gtk_widget_grab_focus(entry);
	settle();
	EXPECT_FALSE(gtk_widget_has_css_class(focused, "view-file-grid-focus"));
}

TEST_P(RevealFile, IconKeyboardInputSelectsRangesTogglesAndPages)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (!xdotool || !g_getenv("DISPLAY")) GTEST_SKIP() << "Requires xdotool and X11";
	gtk_window_set_title(GTK_WINDOW(window), "Geeqie icon input combinations test");
	vf_select_none(vf);
	vf_select_by_fd(vf, vf_index_get_data(vf, 0));
	vf->click_fd = vf_index_get_data(vf, 0);
	gtk_widget_grab_focus(vf->listview);
	settle();
	const auto send_key = [&](const char *key, const std::function<bool()> &ready)
		{
		const gchar *args[] = {xdotool, "search", "--name", "^Geeqie icon input combinations test$",
		                       "windowfocus", "--sync", "key", "--clearmodifiers", key, nullptr};
		gint status = 0;
		if (!g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
		                  nullptr, nullptr, nullptr, nullptr, &status, nullptr) || !g_spawn_check_wait_status(status, nullptr)) return false;
		const gint64 deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
		do
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			if (ready()) return true;
			g_usleep(1000);
			} while (g_get_monotonic_time() < deadline);
		auto *item = find_file_widget(vf->listview, VFICON(vf)->focus_fd);
		graphene_rect_t bounds{};
		if (item) [[maybe_unused]] auto tmp = gtk_widget_compute_bounds(item, vf->scrolled, &bounds);
		ADD_FAILURE() << "Keyboard state did not settle after " << key
		              << "; focus=" << vf_index_by_fd(vf, VFICON(vf)->focus_fd)
		              << "; selected=" << vf_selection_count(vf, nullptr)
		              << "; outlined=" << (item && gtk_widget_has_css_class(item, "view-file-grid-focus"))
		              << "; y=" << bounds.origin.y << "; height=" << bounds.size.height
		              << "; viewport=" << gtk_widget_get_height(vf->scrolled);
		return false;
		};
	const auto at = [&](int index) { return VFICON(vf)->focus_fd == vf_index_get_data(vf, index); };
	const auto only = [&](int index)
		{
		return vf_selection_count(vf, nullptr) == 1 && vficon_is_selected(vf, vf_index_get_data(vf, index));
		};
	const auto single_visible_outline = [&]()
		{
		guint outlines = 0;
		for (GList *work = vf->list; work; work = work->next)
			{
			auto *item = find_file_widget(vf->listview, static_cast<FileData *>(work->data));
			if (item && gtk_widget_has_css_class(item, "view-file-grid-focus")) ++outlines;
			}
		auto *item = find_file_widget(vf->listview, VFICON(vf)->focus_fd);
		graphene_rect_t bounds{};
		return outlines == 1 && item && gtk_widget_has_css_class(item, "view-file-grid-focus") &&
		       gtk_widget_compute_bounds(item, vf->scrolled, &bounds) && bounds.origin.y >= 0 &&
		       bounds.origin.y + bounds.size.height <= gtk_widget_get_height(vf->scrolled);
		};
	ASSERT_TRUE(send_key("Home", [&]() { return at(0) && only(0) && single_visible_outline(); }));
	ASSERT_TRUE(send_key("Right", [&]() { return at(1) && only(1); }));
	ASSERT_TRUE(send_key("Left", [&]() { return at(0) && only(0); }));
	const int columns = VFICON(vf)->columns;
	ASSERT_TRUE(send_key("Down", [&]() { return at(columns) && only(columns); }));
	ASSERT_TRUE(send_key("Up", [&]() { return at(0) && only(0); }));
	ASSERT_TRUE(send_key("ctrl+Right", [&]() { return at(1) && only(0); }));
	ASSERT_TRUE(send_key("ctrl+space", [&]() { return vf_selection_count(vf, nullptr) == 2; }));
	EXPECT_TRUE(vficon_is_selected(vf, vf_index_get_data(vf, 0)));
	EXPECT_TRUE(vficon_is_selected(vf, vf_index_get_data(vf, 1)));
	ASSERT_TRUE(send_key("ctrl+space", [&]() { return at(1) && only(0); }));
	ASSERT_TRUE(send_key("space", [&]() { return at(1) && only(1); }));

	for (const bool rectangular : {false, true})
		{
		SCOPED_TRACE(rectangular);
		options->collections.rectangular_selection = rectangular;
		ASSERT_TRUE(send_key("Home", [&]() { return at(0) && only(0); }));
		const auto range_selected = [&]()
			{
			if (!at(columns) || vf_selection_count(vf, nullptr) != (rectangular ? 2U : columns + 1U)) return false;
			for (int i = 0; i <= columns; ++i)
				if (vficon_is_selected(vf, vf_index_get_data(vf, i)) != (!rectangular || i == 0 || i == columns)) return false;
			return true;
			};
		ASSERT_TRUE(send_key("shift+Down", range_selected));
		ASSERT_TRUE(send_key("shift+Up", [&]() { return at(0) && only(0); }));
		ASSERT_TRUE(send_key("ctrl+shift+Down", range_selected));
		ASSERT_TRUE(send_key("ctrl+shift+Up", [&]() { return at(0) && only(0); }));
		}
	options->collections.rectangular_selection = FALSE;
	const int last = vf_count(vf) - 1;
	ASSERT_TRUE(send_key("ctrl+End", [&]() { return at(last) && only(0) && single_visible_outline(); }));
	ASSERT_TRUE(send_key("ctrl+Home", [&]() { return at(0) && only(0) && single_visible_outline(); }));
	ASSERT_TRUE(send_key("shift+End", [&]() { return at(last) && vf_selection_count(vf, nullptr) == vf_count(vf); }));
	ASSERT_TRUE(send_key("shift+Home", [&]() { return at(0) && only(0); }));
	ASSERT_TRUE(send_key("End", [&]() { return at(last) && only(last); }));
	ASSERT_TRUE(send_key("Home", [&]() { return at(0) && only(0); }));
	ASSERT_TRUE(send_key("ctrl+Next", [&]() { return !at(0) && only(0) && single_visible_outline(); }));
	const int page_target = vf_index_by_fd(vf, VFICON(vf)->focus_fd);
	EXPECT_GT(page_target, 0);
	EXPECT_EQ(page_target % columns, 0);
	ASSERT_TRUE(send_key("ctrl+Prior", [&]() { return at(0) && only(0); }));
	ASSERT_TRUE(send_key("Next", [&]() { return at(page_target) && only(page_target); }));
	ASSERT_TRUE(send_key("Prior", [&]() { return at(0) && only(0); }));
	ASSERT_TRUE(send_key("shift+Next", [&]() { return at(page_target) && vf_selection_count(vf, nullptr) == page_target + 1U; }));
	ASSERT_TRUE(send_key("shift+Prior", [&]() { return at(0) && only(0); }));

	// Let GTK bind the replacement rows, then continue without a calibration key.
	g_autofree gchar *removed = g_build_filename(directory, "000.svg", nullptr);
	ASSERT_EQ(g_unlink(removed), 0);
	vf_refresh(vf);
	settle();
	ASSERT_TRUE(send_key("Right", [&]() { return at(1) && only(1) && single_visible_outline(); }));
}

TEST_P(RevealFile, IconNavigationModifierMatrix)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	gtk_widget_grab_focus(vf->listview);
	settle();
	vficon_press_key_cb(vf, vf->listview, GDK_KEY_Home, static_cast<GdkModifierType>(0));
	const int columns = VFICON(vf)->columns;
	ASSERT_GT(columns, 1);
	const int anchor = columns * 3 + 1;
	const std::pair<guint, int> destinations[] = {
		{GDK_KEY_Left, anchor - 1}, {GDK_KEY_Right, anchor + 1},
		{GDK_KEY_Up, anchor - columns}, {GDK_KEY_Down, anchor + columns},
		{GDK_KEY_Home, 0}, {GDK_KEY_End, static_cast<int>(vf_count(vf)) - 1}};
	const GdkModifierType modifiers_list[] = {static_cast<GdkModifierType>(0), GDK_CONTROL_MASK, GDK_SHIFT_MASK,
	                                          static_cast<GdkModifierType>(GDK_CONTROL_MASK | GDK_SHIFT_MASK)};
	for (const bool rectangular : {false, true})
		{
		options->collections.rectangular_selection = rectangular;
		for (const auto modifiers : modifiers_list)
			{
			for (const auto &destination : destinations)
				{
				SCOPED_TRACE(testing::Message() << "rectangular=" << rectangular << " modifiers=" << modifiers << " key=" << destination.first);
				vf_select_none(vf);
				vf_select_by_fd(vf, vf_index_get_data(vf, anchor));
				vf->click_fd = vf_index_get_data(vf, anchor);
				vficon_press_key_cb(vf, vf->listview, destination.first, static_cast<GdkModifierType>(modifiers));
				EXPECT_EQ(VFICON(vf)->focus_fd, vf_index_get_data(vf, destination.second));
				for (int i = 0; i < static_cast<int>(vf_count(vf)); ++i)
					{
					bool selected = i == (modifiers & GDK_CONTROL_MASK ? anchor : destination.second);
					if (modifiers & GDK_SHIFT_MASK)
						{
						selected = rectangular
						         ? i / columns >= std::min(anchor / columns, destination.second / columns) &&
						           i / columns <= std::max(anchor / columns, destination.second / columns) &&
						           i % columns >= std::min(anchor % columns, destination.second % columns) &&
						           i % columns <= std::max(anchor % columns, destination.second % columns)
						         : i >= std::min(anchor, destination.second) && i <= std::max(anchor, destination.second);
						}
					EXPECT_EQ(vficon_is_selected(vf, vf_index_get_data(vf, i)), selected) << i;
					}
				}
			}
		}
}

TEST_P(RevealFile, ColorLabelsReadOnlyVisibleMetadataWithoutAFilter)
{
	const auto visible = vf->type == FILEVIEW_ICON ? vficon_thumb_visible(vf) : vflist_thumb_visible(vf);
	ASSERT_FALSE(visible.empty());
	for (auto *fd : visible) EXPECT_NE(fd->color_label, nullptr);

	// Startup allocations may temporarily expose other files. Test a fresh
	// refresh against the settled viewport rather than that layout history.
	FileData *unseen = nullptr;
	for (GList *work = vf->list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		g_clear_pointer(&fd->color_label, g_free);
		if (std::find(visible.begin(), visible.end(), fd) == visible.end()) unseen = fd;
		}
	ASSERT_NE(unseen, nullptr);
	// One label at a time, so that events are handled in between.
	const auto labels_read = [&visible]()
		{
		return std::count_if(visible.begin(), visible.end(), [](FileData *fd) { return fd->color_label != nullptr; });
		};
	ASSERT_TRUE(color_label_refresh_next(vf));
	EXPECT_EQ(labels_read(), 1);
	while (color_label_refresh_next(vf)) {}
	for (GList *work = vf->list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		EXPECT_EQ(fd->color_label != nullptr, std::find(visible.begin(), visible.end(), fd) != visible.end()) << fd->name;
		}
	vf_scroll_to_file(vf, unseen);
	settle();
	EXPECT_NE(unseen->color_label, nullptr);
}

TEST_P(RevealFile, ColorLabelsWaitForScrollingToPause)
{
	// Hovering over a filename can load its label for a tooltip independently
	// of the viewport loader. Keep pointer placement out of this check.
	gtk_widget_set_has_tooltip(vf->listview, FALSE);
	const auto clear_labels = [this]()
		{
		for (GList *work = vf->list; work; work = work->next)
			g_clear_pointer(&static_cast<FileData *>(work->data)->color_label, g_free);
		};
	const auto any_label = [this]()
		{
		for (GList *work = vf->list; work; work = work->next)
			if (static_cast<FileData *>(work->data)->color_label) return true;
		return false;
		};
	auto *scrolled = vf->type == FILEVIEW_LIST ? VFLIST(vf)->name_scrolled : vf->scrolled;
	auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scrolled));
	clear_labels();
	for (gint step = 1; step <= 5; ++step)
		{
		const gint64 start = g_get_monotonic_time();
		gtk_adjustment_set_value(adjustment, step * 60);
		while (g_get_monotonic_time() - start < 80 * G_TIME_SPAN_MILLISECOND)
			{
			g_main_context_iteration(nullptr, FALSE);
			g_usleep(500);
			}
		const bool read = any_label();
		// A slow machine can exceed the pause between two steps.
		if (g_get_monotonic_time() - start < 150 * G_TIME_SPAN_MILLISECOND)
			{
			EXPECT_FALSE(read);
			}
		clear_labels();
		}
	settle();
	const auto visible = vf->type == FILEVIEW_ICON ? vficon_thumb_visible(vf) : vflist_thumb_visible(vf);
	ASSERT_FALSE(visible.empty());
	for (auto *fd : visible) EXPECT_NE(fd->color_label, nullptr) << fd->name;
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
TEST_P(RevealFile, ListColorLabelExpanderBackgroundPreservesSelectionAndClearsReusedCells)
{
	if (vf->type != FILEVIEW_LIST) GTEST_SKIP() << "Requires list view";
	auto *fd = vf_index_get_data(vf, 0);
	struct Cleanup
	{
		FileDataRef file;
		~Cleanup() { if (file->modified_xmp) metadata_write_queue_remove(file); }
	} cleanup{FileDataRef(fd)};
	ASSERT_TRUE(metadata_write_string(fd, COLOR_LABEL_KEY, color_label_name(1)));
	settle();

	auto *view = GTK_TREE_VIEW(vf->listview);
	auto *model = gtk_tree_view_get_model(view);
	auto *selection = gtk_tree_view_get_selection(view);
	gtk_tree_selection_unselect_all(selection);
	GtkTreeIter iter;
	ASSERT_TRUE(gtk_tree_model_get_iter_first(model, &iter));
	GtkTreeViewColumn *column = nullptr;
	GtkCellRenderer *text = nullptr;
	g_autoptr(GList) columns = gtk_tree_view_get_columns(view);
	for (GList *entry = columns; entry; entry = entry->next)
		{
		auto *candidate = GTK_TREE_VIEW_COLUMN(entry->data);
		if (!gtk_tree_view_column_get_visible(candidate)) continue;
		g_autoptr(GList) cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(candidate));
		for (GList *work = cells; work; work = work->next)
			{
			if (!GTK_IS_CELL_RENDERER_TEXT(work->data)) continue;
			column = candidate;
			text = GTK_CELL_RENDERER(work->data);
			}
		if (text)
			{
			EXPECT_EQ(g_list_length(cells), 1U);
			break;
			}
		}
	ASSERT_NE(text, nullptr);
	EXPECT_EQ(column, gtk_tree_view_get_column(view, 0));
	EXPECT_EQ(column, gtk_tree_view_get_expander_column(view));
	for (GList *entry = columns; entry; entry = entry->next)
		{
		auto *other = GTK_TREE_VIEW_COLUMN(entry->data);
		if (other == column) continue;
		gtk_tree_view_column_cell_set_cell_data(other, model, &iter, FALSE, FALSE);
		g_autoptr(GList) cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(other));
		for (GList *work = cells; work; work = work->next)
			{
			gboolean background = FALSE;
			g_object_get(work->data, "cell-background-set", &background, nullptr);
			EXPECT_FALSE(background);
			}
		}
	const auto tinted = [&]()
		{
		gtk_tree_view_column_cell_set_cell_data(column, model, &iter, FALSE, FALSE);
		gboolean enabled = FALSE;
		gboolean visible = FALSE;
		g_object_get(text, "cell-background-set", &enabled, "visible", &visible, nullptr);
		EXPECT_TRUE(visible);
		return enabled;
		};
	ASSERT_TRUE(tinted());
	settle();
	g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(GTK_WIDGET(view));
	auto *snapshot = gtk_snapshot_new();
	const int width = gtk_widget_get_width(GTK_WIDGET(view));
	const int height = gtk_widget_get_height(GTK_WIDGET(view));
	gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), width, height);
	g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
	ASSERT_NE(node, nullptr);
	const graphene_rect_t bounds{{0, 0}, {static_cast<float>(width), static_cast<float>(height)}};
	g_autoptr(GdkTexture) rendered = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, &bounds);
	ASSERT_NE(rendered, nullptr);
	g_autoptr(GdkPixbuf) frame = gdk_pixbuf_get_from_texture(rendered);
	g_autoptr(GtkTreePath) path = gtk_tree_model_get_path(model, &iter);
	GdkRectangle row;
	gtk_tree_view_get_background_area(view, path, column, &row);
	int x;
	int y;
	gtk_tree_view_convert_bin_window_to_widget_coords(view, row.x + (row.width / 2), row.y + (row.height / 2), &x, &y);
	ASSERT_GE(x, 0);
	ASSERT_LT(x, gdk_pixbuf_get_width(frame));
	ASSERT_GE(y, 0);
	ASSERT_LT(y, gdk_pixbuf_get_height(frame));
	const auto *pixel = gdk_pixbuf_read_pixels(frame) + (y * gdk_pixbuf_get_rowstride(frame)) + (x * gdk_pixbuf_get_n_channels(frame));
	EXPECT_GT(pixel[0], pixel[1]);
	g_autoptr(GtkTooltip) tooltip = GTK_TOOLTIP(g_object_new(GTK_TYPE_TOOLTIP, nullptr));
	const auto has_tooltip = [&]()
		{
		gboolean handled = FALSE;
		g_signal_emit_by_name(view, "query-tooltip", x, y, FALSE, tooltip, &handled);
		return handled;
		};
	EXPECT_TRUE(has_tooltip());
	g_autoptr(GdkRGBA) color = nullptr;
	g_object_get(text, "cell-background-rgba", &color, nullptr);
	ASSERT_NE(color, nullptr);
	EXPECT_GT(color->red, color->green);
	EXPECT_NEAR(color->alpha, 0.18, 0.001);
	gtk_tree_selection_select_iter(selection, &iter);
	EXPECT_FALSE(tinted());
	EXPECT_TRUE(has_tooltip());
	gtk_tree_selection_unselect_all(selection);
	EXPECT_TRUE(tinted());
	options->color_labels.enabled = FALSE;
	EXPECT_FALSE(tinted());
	EXPECT_FALSE(has_tooltip());
	options->color_labels.enabled = TRUE;
	EXPECT_TRUE(tinted());
	const auto version = fd->color_label_version;
	fd->color_label_version = fd->version - 1;
	EXPECT_FALSE(tinted());
	EXPECT_FALSE(has_tooltip());
	EXPECT_NE(fd->color_label_version, fd->version);
	fd->color_label_version = version;
	ASSERT_TRUE(metadata_write_string(fd, COLOR_LABEL_KEY, "Custom label"));
	settle();
	ASSERT_TRUE(tinted());
	EXPECT_TRUE(has_tooltip());
	g_clear_pointer(&color, gdk_rgba_free);
	g_object_get(text, "cell-background-rgba", &color, nullptr);
	ASSERT_NE(color, nullptr);
	EXPECT_EQ(color->red, color->green);
	EXPECT_EQ(color->green, color->blue);
	ASSERT_TRUE(metadata_write_string(fd, COLOR_LABEL_KEY, ""));
	settle();
	EXPECT_FALSE(tinted());
	EXPECT_FALSE(has_tooltip());
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

TEST_P(RevealFile, IconColorLabelsDisplayUnknownTextWithoutInterpretingMarkup)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	auto *fd = vf_index_get_data(vf, 0);
	struct Cleanup
	{
		FileDataRef file;
		~Cleanup() { if (file->modified_xmp) metadata_write_queue_remove(file); }
	} cleanup{FileDataRef(fd)};
	ASSERT_TRUE(metadata_write_string(fd, COLOR_LABEL_KEY, color_label_name(1)));
	settle();
	auto *item = find_file_widget(vf->listview, fd);
	ASSERT_NE(item, nullptr);
	auto *indicator = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(item), "view-file-color-label"));
	ASSERT_NE(indicator, nullptr);
	EXPECT_TRUE(gtk_widget_get_visible(indicator));
	EXPECT_STREQ(gtk_widget_get_tooltip_text(indicator), color_label_name(1));
	ASSERT_TRUE(metadata_write_string(fd, COLOR_LABEL_KEY, "Review <tag> & later"));
	settle();
	EXPECT_STREQ(gtk_widget_get_tooltip_text(indicator), "Review <tag> & later");
	EXPECT_EQ(color_label_index(color_label_read(fd)), COLOR_LABEL_OTHER);
	EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(indicator)), "●");
	ASSERT_TRUE(metadata_write_string(fd, COLOR_LABEL_KEY, ""));
	settle();
	EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(indicator)), "");
}

TEST_P(RevealFile, IconRefreshPreservesViewportAndModelItems)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	const guint count = vf_count(vf);
	// Leave a single thumbnail in the final row.
	const guint remove_count = (count - 1) % VFICON(vf)->columns;
	for (guint i = 0; i < remove_count; ++i) ASSERT_EQ(g_remove(vf_index_get_data(vf, count - i - 1)->path), 0);
	vf_refresh(vf);
	settle();
	auto *focused = vf_index_get_data(vf, 0);
	vf_select_by_fd(vf, focused);
	const guint last_position = vf_count(vf) - 1;
	auto *last = vf_index_get_data(vf, last_position);
	vf_scroll_to_file(vf, last);
	settle();
	auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vf->scrolled));
	const double before = gtk_adjustment_get_value(adjustment);
	g_autoptr(GObject) item = G_OBJECT(g_list_model_get_item(G_LIST_MODEL(VFICON(vf)->store), last_position));
	guint changes = 0;
	const gulong handler = g_signal_connect(VFICON(vf)->store, "items-changed",
		G_CALLBACK(+[](GListModel *, guint, guint, guint, gpointer data) { ++*static_cast<guint *>(data); }), &changes);
	for (int i = 0; i < 3; ++i)
		{
		vf_refresh(vf);
		settle();
		EXPECT_NEAR(gtk_adjustment_get_value(adjustment), before, 1.0);
		}
	EXPECT_TRUE(g_file_set_contents(last->path, "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'><rect width='8' height='8' fill='red'/></svg>", -1, nullptr));
	EXPECT_TRUE(file_data_check_changed_files(last));
	settle();
	g_signal_handler_disconnect(VFICON(vf)->store, handler);
	EXPECT_EQ(changes, 0U);
	EXPECT_NEAR(gtk_adjustment_get_value(adjustment), before, 1.0);
	EXPECT_EQ(VFICON(vf)->focus_fd, focused);
	EXPECT_TRUE(vficon_is_selected(vf, focused));
	g_autoptr(GObject) after = G_OBJECT(g_list_model_get_item(G_LIST_MODEL(VFICON(vf)->store), last_position));
	EXPECT_EQ(after, item);
}

TEST_P(RevealFile, IconRefreshAnchorsVisibleImageAcrossInsertionsAndDeletions)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	vf_select_by_fd(vf, vf_index_get_data(vf, 0));
	auto anchor = FileDataRef(vf_index_get_data(vf, 120));
	vf_scroll_to_file(vf, anchor);
	settle();
	auto *widget = find_file_widget(vf->listview, anchor);
	ASSERT_NE(widget, nullptr);
	graphene_rect_t before;
	ASSERT_TRUE(gtk_widget_compute_bounds(widget, vf->scrolled, &before));
	// Remove a complete row above the viewport, including the focused image.
	for (int i = 0; i < VFICON(vf)->columns; ++i)
		ASSERT_EQ(g_remove(vf_index_get_data(vf, i)->path), 0);
	vf_refresh(vf);
	settle();
	widget = find_file_widget(vf->listview, anchor);
	ASSERT_NE(widget, nullptr);
	graphene_rect_t after;
	ASSERT_TRUE(gtk_widget_compute_bounds(widget, vf->scrolled, &after));
	EXPECT_NEAR(after.origin.y, before.origin.y, 1.0);
	// Recreate the row, then refresh again.
	for (int i = 0; i < VFICON(vf)->columns; ++i)
		{
		g_autofree gchar *name = g_strdup_printf("%03d.svg", i);
		g_autofree gchar *path = g_build_filename(directory, name, nullptr);
		ASSERT_TRUE(g_file_set_contents(path, "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'/>", -1, nullptr));
		}
	vf_refresh(vf);
	settle();
	widget = find_file_widget(vf->listview, anchor);
	ASSERT_NE(widget, nullptr);
	ASSERT_TRUE(gtk_widget_compute_bounds(widget, vf->scrolled, &after));
	EXPECT_NEAR(after.origin.y, before.origin.y, 1.0);
}

TEST_P(RevealFile, IconRefreshRestoresScrollAfterTheFirstAllocation)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	auto anchor = FileDataRef(vf_index_get_data(vf, 120));
	vf_scroll_to_file(vf, anchor);
	settle();
	auto *widget = find_file_widget(vf->listview, anchor);
	ASSERT_NE(widget, nullptr);
	graphene_rect_t before;
	ASSERT_TRUE(gtk_widget_compute_bounds(widget, vf->scrolled, &before));
	auto *clock = gtk_widget_get_frame_clock(vf->listview);
	ASSERT_NE(clock, nullptr);
	struct LateScroll
	{
		GtkAdjustment *adjustment = nullptr;
		GtkWidget *view = nullptr;
		guint frames = 0;
		gulong handler = 0;
		bool injected = false;
		~LateScroll()
			{
			g_clear_object(&adjustment);
			g_clear_object(&view);
			}
	};
	auto state = std::make_shared<LateScroll>();
	state->view = GTK_WIDGET(g_object_ref(vf->listview));
	state->adjustment = GTK_ADJUSTMENT(g_object_ref(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vf->scrolled))));
	ASSERT_GT(gtk_adjustment_get_value(state->adjustment), 0);
	// Reproduce the trace: GTK moves to the top after the second pre-allocation
	// tick has reported an unchanged offset, not before that tick measures it.
	state->handler = g_signal_connect_data(clock, "after-paint", G_CALLBACK(+[](GdkFrameClock *frame_clock, gpointer data)
		{
		auto reset = *static_cast<std::shared_ptr<LateScroll> *>(data);
		if (++reset->frames != 2) return;
		gtk_grid_view_scroll_to(GTK_GRID_VIEW(reset->view), 0, GTK_LIST_SCROLL_NONE, nullptr);
		reset->injected = true;
		g_signal_handler_disconnect(frame_clock, reset->handler);
		reset->handler = 0;
		}), new std::shared_ptr<LateScroll>(state), [](gpointer data, GClosure *)
			{ delete static_cast<std::shared_ptr<LateScroll> *>(data); }, G_CONNECT_DEFAULT);
	EXPECT_EQ(g_remove(vf_index_get_data(vf, 121)->path), 0);
	vf_refresh(vf);
	settle();
	if (state->handler) g_signal_handler_disconnect(clock, state->handler);
	ASSERT_TRUE(state->injected);
	widget = find_file_widget(vf->listview, anchor);
	ASSERT_NE(widget, nullptr);
	graphene_rect_t after;
	ASSERT_TRUE(gtk_widget_compute_bounds(widget, vf->scrolled, &after));
	EXPECT_NEAR(after.origin.y, before.origin.y, 1.0);
	EXPECT_GT(gtk_adjustment_get_value(state->adjustment), 0);
}

TEST_P(RevealFile, ClickingPartlyVisibleIconSelectsThePressedImage)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (!xdotool || !g_getenv("DISPLAY")) GTEST_SKIP() << "Requires xdotool and X11";
	gtk_window_set_title(GTK_WINDOW(window), "Geeqie partial icon click test");
	auto *target = vf_index_get_data(vf, 120);
	vf_scroll_to_file(vf, target);
	settle();
	auto *widget = find_file_widget(vf->listview, target);
	ASSERT_NE(widget, nullptr);
	graphene_rect_t bounds;
	ASSERT_TRUE(gtk_widget_compute_bounds(widget, vf->scrolled, &bounds));
	auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vf->scrolled));
	const double visible = bounds.size.height / 2;
	gtk_adjustment_set_value(adjustment, gtk_adjustment_get_value(adjustment) +
	                         bounds.origin.y - gtk_widget_get_height(vf->scrolled) + visible);
	gtk_widget_grab_focus(entry);
	settle();
	widget = find_file_widget(vf->listview, target);
	ASSERT_NE(widget, nullptr);
	ASSERT_TRUE(gtk_widget_compute_bounds(widget, vf->scrolled, &bounds));
	ASSERT_LT(bounds.origin.y, gtk_widget_get_height(vf->scrolled));
	ASSERT_GT(bounds.origin.y + bounds.size.height, gtk_widget_get_height(vf->scrolled));
	graphene_rect_t window_bounds;
	ASSERT_TRUE(gtk_widget_compute_bounds(widget, window, &window_bounds));
	const std::string x = std::to_string(static_cast<int>(window_bounds.origin.x + (window_bounds.size.width / 2)));
	const std::string y = std::to_string(static_cast<int>(window_bounds.origin.y + (visible / 2)));
	const gchar *press[] = {xdotool, "search", "--name", "^Geeqie partial icon click test$",
	                       "mousemove", "--window", "%1", x.c_str(), y.c_str(), "mousedown", "1", nullptr};
	gint status = 0;
	ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(press), nullptr, G_SPAWN_DEFAULT,
	                        nullptr, nullptr, nullptr, nullptr, &status, nullptr));
	ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
	settle();
	const gchar *release[] = {xdotool, "mouseup", "1", nullptr};
	ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(release), nullptr, G_SPAWN_DEFAULT,
	                        nullptr, nullptr, nullptr, nullptr, &status, nullptr));
	ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
	settle();
	EXPECT_EQ(vf_selection_count(vf, nullptr), 1U);
	EXPECT_TRUE(vficon_is_selected(vf, target));
	EXPECT_EQ(VFICON(vf)->focus_fd, target);
}

TEST_P(RevealFile, IconResizeKeepsModelItemsAndDisplaysFiles)
{
	if (vf->type != FILEVIEW_ICON) GTEST_SKIP() << "Requires icon view";
	g_autoptr(GObject) first = static_cast<GObject *>(g_list_model_get_item(G_LIST_MODEL(VFICON(vf)->store), 0));
	ASSERT_NE(first, nullptr);
	const gint old_columns = VFICON(vf)->columns;
	gtk_window_set_default_size(GTK_WINDOW(window), 250, 300);
	settle();
	EXPECT_NE(VFICON(vf)->columns, old_columns);
	EXPECT_EQ(g_list_model_get_n_items(G_LIST_MODEL(VFICON(vf)->store)), 150U);
	g_autoptr(GObject) after = static_cast<GObject *>(g_list_model_get_item(G_LIST_MODEL(VFICON(vf)->store), 0));
	EXPECT_EQ(first, after);
	auto *visible = find_file_widget(vf->listview, vf_index_get_data(vf, 0));
	ASSERT_NE(visible, nullptr);
	EXPECT_GT(gtk_widget_get_width(visible), 0);
	EXPECT_GT(gtk_widget_get_height(visible), 0);
}

INSTANTIATE_TEST_SUITE_P(FileViews, RevealFile,
                        testing::Values(std::make_tuple(FILEVIEW_LIST, false),
                                        std::make_tuple(FILEVIEW_LIST, true),
                                        std::make_tuple(FILEVIEW_ICON, false)));

} // namespace
