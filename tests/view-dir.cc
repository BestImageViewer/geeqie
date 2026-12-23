/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <functional>
#include <memory>
#include <string>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "accelerators.h"
#include "collect-io.h"
#include "collect.h"
#include "compat.h"
#include "filedata.h"
#include "filefilter.h"
#include "intl.h"
#include "layout.h"
#include "options.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-tree-edit.h"
#include "view-dir.h"
#include "view-dir-list.h"
#include "view-dir-tree.h"

namespace
{

GtkWidget *find_entry(GtkWidget *widget)
{
	if (GTK_IS_ENTRY(widget)) return widget;
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
		if (auto *entry = find_entry(child)) return entry;
		}
	return nullptr;
}

void drain_events()
{
	for (int i = 0; i < 30; ++i)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_usleep(1000);
		}
}

bool wait_for_drop(const std::function<bool()> &ready)
{
	const auto deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
	while (g_get_monotonic_time() < deadline)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		if (ready()) return true;
		g_usleep(1000);
		}
	return false;
}

GtkWidget *find_menu_item(GtkWidget *widget, const char *label)
{
	if (GTK_IS_LABEL(widget) && g_strcmp0(gtk_label_get_label(GTK_LABEL(widget)), label) == 0)
		return gtk_widget_get_ancestor(widget, g_type_from_name("GtkModelButton"));
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		if (auto *item = find_menu_item(child, label)) return item;
	return nullptr;
}

GtkWindow *find_folder_dialog()
{
	auto *windows = gtk_window_get_toplevels();
	for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
		{
		g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
		if (g_object_get_data(G_OBJECT(window), "folder-contents-data")) return GTK_WINDOW(g_steal_pointer(&window));
		}
	return nullptr;
}

struct DropMenu
{
	GtkWidget *widget;
	explicit DropMenu(GtkWidget *menu) : widget(GTK_WIDGET(g_object_ref(menu))) {}
	~DropMenu()
	{
		if (gtk_widget_get_visible(widget)) gtk_popover_popdown(GTK_POPOVER(widget));
		g_object_unref(widget);
	}
};

struct DropFiles
{
	std::string source;
	std::string folder;
	std::string destination;
	explicit DropFiles(const gchar *directory) :
		source(std::string(directory) + "/source.png"),
		folder(std::string(directory) + "/destination"),
		destination(folder + "/source.png") {}
	~DropFiles() { g_unlink(source.c_str()); g_unlink(destination.c_str()); g_rmdir(folder.c_str()); }
	bool create()
	{
		g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 2, 2);
		gdk_pixbuf_fill(pixels, 0x204060ff);
		return g_mkdir(folder.c_str(), 0700) == 0 && gdk_pixbuf_save(pixels, source.c_str(), "png", nullptr, nullptr);
	}
	void prepare(ViewDir *vd) const
	{
		auto target = FileData::new_dir(folder.c_str());
		vd->drop_fd = target;
		vd->drop_fd_ref.reset(target);
		vd->drop_list = g_list_prepend(nullptr, file_data_new_simple(source.c_str()));
	}
};

class ViewDirNewFolder : public testing::TestWithParam<DirViewType>
{
protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		saved_descend = options->tree_descend_subdirs;
		options->tree_descend_subdirs = FALSE;
		setup_default_options(options);
		filter_add_defaults();
		filter_rebuild();
		accel_map_load_merged();
		previous_app = g_application_get_default();
		static GtkApplication *test_app = nullptr;
		if (!test_app)
			{
			test_app = gtk_application_new("org.geeqie.InlineFolderTest", G_APPLICATION_NON_UNIQUE);
			ASSERT_TRUE(g_application_register(G_APPLICATION(test_app), nullptr, nullptr));
			}
		app = GTK_APPLICATION(g_object_ref(test_app));
		g_application_set_default(G_APPLICATION(app));
		directory = g_dir_make_tmp("geeqie-inline-folder-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		layout.window = gtk_application_window_new(app);
		layout.options.dir_view_type = GetParam();
		layout.options.dir_view_list_sort = {SORT_NAME, TRUE, TRUE};
		layout.dir_fd = file_data_new_dir(directory);
		vd = vd_new(&layout);
		gtk_window_set_child(GTK_WINDOW(layout.window), vd->widget);
		gtk_window_set_default_size(GTK_WINDOW(layout.window), 600, 400);
		gtk_window_present(GTK_WINDOW(layout.window));
		drain_events();
	}

	void TearDown() override
	{
		if (!directory) return;
		options->tree_descend_subdirs = saved_descend;
		if (layout.window) gtk_window_destroy(GTK_WINDOW(layout.window));
		drain_events();
		if (layout.dir_fd) file_data_unref(layout.dir_fd);
		if (app)
			{
			g_application_set_default(previous_app);
			g_object_unref(app);
			}
		if (directory)
			{
			g_autoptr(GDir) dir = g_dir_open(directory, 0, nullptr);
			while (const gchar *name = g_dir_read_name(dir))
				{
				g_autofree gchar *path = g_build_filename(directory, name, nullptr);
				if (g_rmdir(path) != 0) g_unlink(path);
				}
			g_rmdir(directory);
			g_free(directory);
			}
	}

	GtkWidget *start(bool collection = false)
	{
		if (collection) vd_new_collection(vd, layout.dir_fd);
		else vd_new_folder(vd, layout.dir_fd);
		// Opening the editor may need multiple frame-clock ticks to lay out the
		// placeholder, scroll it into view, and then map the popover.
		const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
		while (g_get_monotonic_time() < deadline)
			{
			while (g_main_context_iteration(nullptr, FALSE)) {}
			GtkWidget *entry = find_entry(vd->widget);
			if (entry && gtk_widget_get_mapped(entry) && gtk_widget_get_width(entry) > 0) return entry;
			g_usleep(1000);
			}
		ADD_FAILURE() << "The new-folder editor did not become visible";
		return nullptr;
	}

	LayoutWindow layout{};
	ViewDir *vd = nullptr;
	GtkApplication *app = nullptr;
	GApplication *previous_app = nullptr;
	gchar *directory = nullptr;
	gboolean saved_descend = FALSE;
};

TEST_P(ViewDirNewFolder, KnownPathThroughExecuteOnlyAncestorSurvivesRefresh)
{
	if (GetParam() != DIRVIEW_TREE) GTEST_SKIP() << "Requires the folder tree";
	g_autofree gchar *child_path = g_build_filename(directory, "accessible", nullptr);
	g_autofree gchar *sibling_path = g_build_filename(directory, "unlisted", nullptr);
	ASSERT_EQ(g_mkdir(child_path, 0700), 0);
	ASSERT_EQ(g_mkdir(sibling_path, 0700), 0);
	struct RestorePermissions
	{
		const gchar *path;
		~RestorePermissions() { g_chmod(path, 0700); }
	} restore{directory};
	ASSERT_EQ(g_chmod(directory, 0100), 0);
	{
		g_autoptr(GDir) dir = g_dir_open(directory, 0, nullptr);
		if (dir) GTEST_SKIP() << "Requires directory read permissions to be enforced";
	}
	auto child = FileData::new_dir(child_path);
	FileData *child_fd = child;
	ASSERT_TRUE(vd_set_fd(vd, child_fd));
	drain_events();
	GtkTreeIter iter;
	EXPECT_TRUE(vd_find_row(vd, child_fd, &iter));
	auto sibling = FileData::new_dir(sibling_path);
	FileData *sibling_fd = sibling;
	EXPECT_FALSE(vd_find_row(vd, sibling_fd, &iter));
	vd_refresh(vd);
	drain_events();
	EXPECT_TRUE(vd_find_row(vd, child_fd, &iter));
	EXPECT_FALSE(vd_find_row(vd, sibling_fd, &iter));

	// Navigating to another known child must bypass the cached parent listing.
	ASSERT_TRUE(vd_set_fd(vd, sibling_fd));
	drain_events();
	EXPECT_TRUE(vd_find_row(vd, sibling_fd, &iter));
	EXPECT_EQ(vdtree_populate_path(vd, sibling_fd, TRUE, TRUE), sibling_fd);

	RestorePermissions restore_sibling{sibling_path};
	ASSERT_EQ(g_chmod(sibling_path, 0000), 0);
	ASSERT_TRUE(vd_set_fd(vd, child_fd));
	EXPECT_EQ(vdtree_populate_path(vd, child_fd, TRUE, TRUE), child_fd);
	EXPECT_EQ(vdtree_populate_path(vd, sibling_fd, TRUE, TRUE), nullptr);
	EXPECT_FALSE(vd_find_row(vd, sibling_fd, &iter));
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
TEST_P(ViewDirNewFolder, KnownHiddenPathSurvivesRefreshWithoutDuplicates)
{
	if (GetParam() != DIRVIEW_TREE) GTEST_SKIP() << "Requires the folder tree";
	struct RestoreHiddenFilter
	{
		gboolean saved = options->file_filter.show_hidden_files;
		~RestoreHiddenFilter() { options->file_filter.show_hidden_files = saved; }
	} restore;
	options->file_filter.show_hidden_files = FALSE;
	g_autofree gchar *path = g_build_filename(directory, ".known", nullptr);
	g_autofree gchar *other_path = g_build_filename(directory, ".other", nullptr);
	ASSERT_EQ(g_mkdir(path, 0700), 0);
	ASSERT_EQ(g_mkdir(other_path, 0700), 0);
	auto child = FileData::new_dir(path);
	auto other = FileData::new_dir(other_path);
	ASSERT_TRUE(vd_set_fd(vd, child));
	for (int pass = 0; pass < 2; ++pass)
		{
		EXPECT_NE(vdtree_populate_path(vd, child, TRUE, TRUE), nullptr);
		GtkTreeIter iter;
		EXPECT_TRUE(vd_find_row(vd, child, &iter));
		EXPECT_FALSE(vd_find_row(vd, other, &iter));
		ASSERT_TRUE(vd_find_row(vd, layout.dir_fd, &iter));
		GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
		GtkTreeIter row;
		ASSERT_TRUE(gtk_tree_model_iter_children(model, &row, &iter));
		int matches = 0;
		do
			{
			g_autofree gchar *name = nullptr;
			gtk_tree_model_get(model, &row, DIR_COLUMN_NAME, &name, -1);
			if (g_strcmp0(name, ".known") == 0) ++matches;
			} while (gtk_tree_model_iter_next(model, &row));
		EXPECT_EQ(matches, 1);
		vd_refresh(vd);
		drain_events();
		}
}

TEST_P(ViewDirNewFolder, DescendChecksExistingUnexpandedSubfolders)
{
	if (GetParam() != DIRVIEW_TREE) GTEST_SKIP() << "Requires the folder tree";
	vd_set_fd(vd, layout.dir_fd);
	drain_events();
	g_autofree gchar *path = g_build_filename(directory, "created", nullptr);
	ASSERT_EQ(g_mkdir(path, 0700), 0);
	vd_refresh(vd);
	drain_events();
	auto *fd = file_data_new_dir(path);
	GtkTreeIter iter;
	ASSERT_TRUE(vd_find_row(vd, fd, &iter));
	GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	GtkTreeIter parent;
	ASSERT_TRUE(vd_find_row(vd, layout.dir_fd, &parent));
	g_autoptr(GtkTreePath) parent_path = gtk_tree_model_get_path(model, &parent);
	gtk_tree_view_expand_row(GTK_TREE_VIEW(vd->view), parent_path, FALSE);
	EXPECT_TRUE(gtk_tree_model_iter_has_child(model, &iter));

	options->tree_descend_subdirs = TRUE;
	vd_refresh(vd);
	drain_events();
	ASSERT_TRUE(vd_find_row(vd, fd, &iter));
	EXPECT_FALSE(gtk_tree_model_iter_has_child(model, &iter));
	file_data_unref(fd);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

TEST_P(ViewDirNewFolder, LongNamesDoNotHideNewFolderText)
{
	if (GetParam() != DIRVIEW_LIST) GTEST_SKIP() << "Requires the folder list";
	for (int i = 0; i < 20; ++i)
		{
		const std::string name(220, 'a' + i);
		g_autofree gchar *path = g_build_filename(directory, name.c_str(), nullptr);
		ASSERT_EQ(g_mkdir(path, 0700), 0);
		}
	vd_set_fd(vd, layout.dir_fd);
	vd_refresh(vd);
	drain_events();
	auto *horizontal = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(vd->widget));
	ASSERT_GT(gtk_adjustment_get_upper(horizontal), gtk_adjustment_get_page_size(horizontal));

	for (bool scroll_right : {false, true})
		{
		gtk_adjustment_set_value(horizontal, scroll_right ? gtk_adjustment_get_upper(horizontal) : 0);
		drain_events();
		auto *entry = start();
		ASSERT_NE(entry, nullptr);
		const auto check_bounds = [&]()
			{
			graphene_rect_t bounds;
			ASSERT_TRUE(gtk_widget_compute_bounds(entry, vd->widget, &bounds));
			EXPECT_GE(bounds.origin.x, 0);
			EXPECT_LE(bounds.origin.x + bounds.size.width, gtk_widget_get_width(vd->widget));
			EXPECT_TRUE(gtk_widget_get_mapped(entry));
			};
		check_bounds();
		gtk_editable_set_text(GTK_EDITABLE(entry), "typed-test");
		gtk_editable_set_position(GTK_EDITABLE(entry), -1);
		gtk_widget_grab_focus(entry);
		drain_events();
		check_bounds();
		vd_set_fd(vd, layout.dir_fd);
		drain_events();
		}
}

TEST_P(ViewDirNewFolder, CreatesOnlyAfterReturnAndRetainsInvalidNames)
{
	auto *entry = start();
	ASSERT_NE(entry, nullptr);
	g_autofree gchar *path = g_build_filename(directory, "created", nullptr);
	EXPECT_FALSE(g_file_test(path, G_FILE_TEST_EXISTS));
	gtk_editable_set_text(GTK_EDITABLE(entry), "../invalid");
	g_signal_emit_by_name(entry, "activate");
	drain_events();
	EXPECT_NE(vd->new_folder, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "created");
	g_signal_emit_by_name(entry, "activate");
	drain_events();
	EXPECT_TRUE(g_file_test(path, G_FILE_TEST_IS_DIR));
	EXPECT_EQ(vd->new_folder, nullptr);

	entry = start();
	ASSERT_NE(entry, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "created");
	g_signal_emit_by_name(entry, "activate");
	drain_events();
	EXPECT_NE(vd->new_folder, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "new-folder");
	g_signal_emit_by_name(entry, "activate");
	drain_events();
	g_autofree gchar *default_path = g_build_filename(directory, "new-folder", nullptr);
	EXPECT_TRUE(g_file_test(default_path, G_FILE_TEST_IS_DIR));
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
TEST_P(ViewDirNewFolder, FocusMovesToCreatedFolderWithoutEnteringIt)
{
	auto *entry = start();
	ASSERT_NE(entry, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "created");
	g_signal_emit_by_name(entry, "activate");
	drain_events();
	drain_events();
	ASSERT_EQ(vd->new_folder, nullptr);
	EXPECT_STREQ(vd->dir_fd->path, directory);

	if (GetParam() == DIRVIEW_LIST)
		{
		auto *focus = gtk_root_get_focus(GTK_ROOT(layout.window));
		ASSERT_TRUE(GTK_IS_BUTTON(focus));
		auto *fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(focus), "vdlist-fd"));
		ASSERT_NE(fd, nullptr);
		EXPECT_STREQ(fd->name, "created");
		}
	else
		{
		EXPECT_TRUE(gtk_widget_has_focus(vd->view));
		auto *tree = GTK_TREE_VIEW(vd->view);
		g_autoptr(GtkTreePath) path = nullptr;
		gtk_tree_view_get_cursor(tree, &path, nullptr);
		ASSERT_NE(path, nullptr);
		auto *model = gtk_tree_view_get_model(tree);
		GtkTreeIter iter;
		ASSERT_TRUE(gtk_tree_model_get_iter(model, &iter, path));
		g_autofree gchar *name = nullptr;
		gtk_tree_model_get(model, &iter, DIR_COLUMN_NAME, &name, -1);
		EXPECT_STREQ(name, "created");
		}
}

TEST_P(ViewDirNewFolder, NewCollectionSavesPathModeAndFocusesWithoutOpening)
{
	for (bool relative : {false, true})
		{
		auto *entry = start(true);
		ASSERT_NE(entry, nullptr);
		auto *checkbox = gtk_widget_get_next_sibling(entry);
		ASSERT_TRUE(GTK_IS_CHECK_BUTTON(checkbox));
		const char *name = relative ? "relative.gqv" : "absolute";
		g_autofree gchar *path = g_build_filename(directory, relative ? name : "absolute.gqv", nullptr);
		EXPECT_FALSE(isname(path));
		gtk_editable_set_text(GTK_EDITABLE(entry), name);
		// Moving between controls must not cancel the editor.
		ASSERT_TRUE(gtk_widget_grab_focus(checkbox));
		drain_events();
		ASSERT_NE(vd->new_folder, nullptr);
		gtk_check_button_set_active(GTK_CHECK_BUTTON(checkbox), relative);
		if (relative) g_signal_emit_by_name(entry, "activate");
		else g_signal_emit_by_name(gtk_widget_get_next_sibling(checkbox), "clicked");
		drain_events();
		drain_events();
		ASSERT_EQ(vd->new_folder, nullptr);
		ASSERT_TRUE(isfile(path));
		g_autoptr(CollectionData) cd = collection_new(nullptr);
		ASSERT_TRUE(collection_load(cd, path, COLLECTION_LOAD_NONE));
		EXPECT_EQ(collection_list_size(cd), 0U);
		EXPECT_EQ(cd->relative_paths, relative);
		EXPECT_STREQ(vd->dir_fd->path, directory);
		if (GetParam() == DIRVIEW_LIST)
			{
			auto *focus = gtk_root_get_focus(GTK_ROOT(layout.window));
			ASSERT_TRUE(GTK_IS_BUTTON(focus));
			auto *fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(focus), "vdlist-fd"));
			ASSERT_NE(fd, nullptr);
			EXPECT_STREQ(fd->path, path);
			EXPECT_STREQ(gtk_widget_get_tooltip_text(focus), path);
			auto *row = gtk_button_get_child(GTK_BUTTON(focus));
			auto *label = gtk_widget_get_next_sibling(gtk_widget_get_first_child(row));
			ASSERT_TRUE(GTK_IS_LABEL(label));
			EXPECT_STREQ(gtk_label_get_text(GTK_LABEL(label)), relative ? "relative" : "absolute");
			}
		else
			{
			g_autoptr(GtkTreePath) cursor = nullptr;
			auto *tree = GTK_TREE_VIEW(vd->view);
			gtk_tree_view_get_cursor(tree, &cursor, nullptr);
			ASSERT_NE(cursor, nullptr);
			GtkTreeIter iter;
			auto *model = gtk_tree_view_get_model(tree);
			ASSERT_TRUE(gtk_tree_model_get_iter(model, &iter, cursor));
			g_autofree gchar *focused_name = nullptr;
			gtk_tree_model_get(model, &iter, DIR_COLUMN_NAME, &focused_name, -1);
			EXPECT_STREQ(focused_name, relative ? "relative" : "absolute");
			g_autofree gchar *tooltip = nullptr;
			gtk_tree_model_get(model, &iter, DIR_COLUMN_LINK, &tooltip, -1);
			EXPECT_STREQ(tooltip, path);
			}
		g_unlink(path);
		}
}

TEST_P(ViewDirNewFolder, NewCollectionRejectsInvalidNamesAndExistingFiles)
{
	g_autofree gchar *path = g_build_filename(directory, "existing.gqv", nullptr);
	ASSERT_TRUE(g_file_set_contents(path, "keep existing contents", -1, nullptr));
	auto *entry = start(true);
	ASSERT_NE(entry, nullptr);
	for (const char *name : {"", ".", "..", "../invalid", "existing", "existing.gqv"})
		{
		gtk_editable_set_text(GTK_EDITABLE(entry), name);
		g_signal_emit_by_name(entry, "activate");
		drain_events();
		EXPECT_NE(vd->new_folder, nullptr);
		EXPECT_TRUE(gtk_widget_has_css_class(entry, "error"));
		}
	g_autofree gchar *contents = nullptr;
	ASSERT_TRUE(g_file_get_contents(path, &contents, nullptr, nullptr));
	EXPECT_STREQ(contents, "keep existing contents");
	gtk_editable_set_text(GTK_EDITABLE(entry), "recovered");
	g_signal_emit_by_name(entry, "activate");
	drain_events();
	EXPECT_EQ(vd->new_folder, nullptr);
	g_autofree gchar *created = g_build_filename(directory, "recovered.gqv", nullptr);
	EXPECT_TRUE(isfile(created));
	g_unlink(created);
	g_unlink(path);
}

TEST_P(ViewDirNewFolder, NewCollectionEscapeCancelsFromRelativePathControl)
{
	auto *entry = start(true);
	ASSERT_NE(entry, nullptr);
	auto *checkbox = gtk_widget_get_next_sibling(entry);
	ASSERT_TRUE(gtk_widget_grab_focus(checkbox));
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(gtk_widget_get_parent(entry));
	bool handled = false;
	for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
		{
		g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
		if (!GTK_IS_EVENT_CONTROLLER_KEY(controller)) continue;
		gboolean result = FALSE;
		g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_Escape, 0, GDK_NO_MODIFIER_MASK, &result);
		handled = result;
		}
	EXPECT_TRUE(handled);
	drain_events();
	EXPECT_EQ(vd->new_folder, nullptr);
	g_autofree gchar *path = g_build_filename(directory, "new-collection.gqv", nullptr);
	EXPECT_FALSE(isname(path));
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

TEST_P(ViewDirNewFolder, RefreshRetainsCreatedFolderFocusAndScroll)
{
	if (GetParam() != DIRVIEW_LIST) GTEST_SKIP() << "Requires the folder list";
	for (int i = 0; i < 60; ++i)
		{
		g_autofree gchar *path = g_strdup_printf("%s/folder-%02d", directory, i);
		ASSERT_EQ(g_mkdir(path, 0700), 0);
		}
	vd_refresh(vd);
	drain_events();
	auto *entry = start();
	ASSERT_NE(entry, nullptr);
	gtk_editable_set_text(GTK_EDITABLE(entry), "zzz-created");
	g_signal_emit_by_name(entry, "activate");
	drain_events();
	drain_events();
	auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(vd->widget));
	ASSERT_GT(gtk_adjustment_get_value(adjustment), 0);
	// Simulate delayed filesystem notifications after the initial focus settles.
	for (int i = 0; i < 3; ++i)
		{
		vd_refresh(vd);
		drain_events();
		drain_events();
		auto *focus = gtk_root_get_focus(GTK_ROOT(layout.window));
		ASSERT_TRUE(GTK_IS_BUTTON(focus));
		auto *fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(focus), "vdlist-fd"));
		ASSERT_NE(fd, nullptr);
		EXPECT_STREQ(fd->name, "zzz-created");
		EXPECT_GT(gtk_adjustment_get_value(adjustment), 0);
		}
}

TEST_P(ViewDirNewFolder, RefreshPreservesOpenContextMenuAndTarget)
{
	if (GetParam() != DIRVIEW_LIST) GTEST_SKIP() << "Requires the folder list";
	g_autofree gchar *path = g_build_filename(directory, "target", nullptr);
	ASSERT_EQ(g_mkdir(path, 0700), 0);
	vd_refresh(vd);
	drain_events();
	vd->click_fd = vdlist_row_by_path(vd, path, nullptr);
	ASSERT_NE(vd->click_fd, nullptr);
	g_autoptr(GMenu) menu = g_menu_new();
	g_menu_append(menu, "Test item", "win.test");
	auto *popover = popup_menu_at(menu, vd->view, 10, 10);
	g_object_ref(popover);
	drain_events();
	ASSERT_TRUE(gtk_widget_get_mapped(popover));
	for (int i = 0; i < 3; ++i)
		{
		vd_refresh(vd);
		drain_events();
		EXPECT_EQ(gtk_widget_get_parent(popover), vd->view);
		EXPECT_TRUE(gtk_widget_get_mapped(popover));
		ASSERT_NE(vd->click_fd, nullptr);
		EXPECT_STREQ(vd->click_fd->path, path);
		}
	gtk_popover_popdown(GTK_POPOVER(popover));
	drain_events();
	g_object_unref(popover);
}

TEST_P(ViewDirNewFolder, FolderMenuActionSurvivesClosureAndRefresh)
{
	g_autofree gchar *path = g_build_filename(directory, "menu-target", nullptr);
	ASSERT_EQ(g_mkdir(path, 0700), 0);
	auto target = FileData::new_dir(path);
	vd_refresh(vd);
	vd_pop_menu(vd, target, vd->view, 10, 10);
	drain_events();
	auto *item = find_menu_item(vd->popup, _("Find _duplicates…"));
	ASSERT_NE(item, nullptr);
	vd_refresh(vd);
	// Model refresh and pointer navigation can replace the transient click target.
	vd->click_fd = nullptr;
	ASSERT_TRUE(gtk_widget_activate(item));
	g_autoptr(GtkWindow) dialog = nullptr;
	EXPECT_TRUE(wait_for_drop([&dialog]() { dialog = find_folder_dialog(); return dialog != nullptr; }));
	if (dialog) gtk_window_close(dialog);
	drain_events();
	EXPECT_EQ(vd->popup, nullptr);
}

TEST_P(ViewDirNewFolder, ReplacedFolderMenusKeepTheirOwnTargets)
{
	g_autofree gchar *first_path = g_build_filename(directory, "first", nullptr);
	g_autofree gchar *second_path = g_build_filename(directory, "second", nullptr);
	ASSERT_EQ(g_mkdir(first_path, 0700), 0);
	ASSERT_EQ(g_mkdir(second_path, 0700), 0);
	auto first = FileData::new_dir(first_path);
	auto second = FileData::new_dir(second_path);
	vd_refresh(vd);
	const int first_refs = first->ref;
	vd_pop_menu(vd, first, vd->view, 10, 10);
	g_autoptr(GtkWidget) old_popup = GTK_WIDGET(g_object_ref(vd->popup));
	EXPECT_GT(first->ref, first_refs);
	vd->click_fd = second;
	vd_pop_menu(vd, second, vd->view, 20, 20);
	auto *current = vd->popup;
	ASSERT_NE(current, old_popup);
	EXPECT_EQ(vd->click_fd, second);
	g_signal_emit_by_name(old_popup, "closed");
	g_clear_object(&old_popup);
	drain_events();
	EXPECT_EQ(vd->popup, current);
	EXPECT_EQ(vd->click_fd, second);
	vd_pop_menu_close(vd);
	EXPECT_EQ(vd->popup, nullptr);
}

TEST_P(ViewDirNewFolder, CancelledFolderMenuReleasesItsTarget)
{
	const int references = layout.dir_fd->ref;
	vd_pop_menu(vd, layout.dir_fd, vd->view, 10, 10);
	drain_events();
	EXPECT_GT(layout.dir_fd->ref, references);
	gtk_popover_popdown(GTK_POPOVER(vd->popup));
	EXPECT_TRUE(wait_for_drop([this]() { return vd->popup == nullptr; }));
	EXPECT_EQ(vd->click_fd, nullptr);
	EXPECT_EQ(layout.dir_fd->ref, references);
}

TEST_P(ViewDirNewFolder, FolderMenuCleanupPreservesPendingDrop)
{
	vd_pop_menu(vd, layout.dir_fd, vd->view, 10, 10);
	vd->drop_fd = layout.dir_fd;
	vd->drop_fd_ref.reset(layout.dir_fd);
	vd->drop_list = g_list_append(nullptr, file_data_ref(layout.dir_fd));
	auto *pending = vd->drop_list;
	vd_pop_menu_close(vd);
	EXPECT_EQ(vd->drop_list, pending);
	EXPECT_EQ(vd->drop_fd, layout.dir_fd);
	drain_events();
	EXPECT_EQ(vd->drop_list, pending);
}

TEST_P(ViewDirNewFolder, ClosingFolderMenuSurvivesViewDestruction)
{
	vd_pop_menu(vd, layout.dir_fd, vd->view, 10, 10);
	g_autoptr(GtkWidget) popup = GTK_WIDGET(g_object_ref(vd->popup));
	gtk_popover_popdown(GTK_POPOVER(popup));
	gtk_window_set_child(GTK_WINDOW(layout.window), nullptr);
	vd = nullptr;
	drain_events();
	EXPECT_EQ(gtk_widget_get_parent(popup), nullptr);
	// No callback should retain a pointer to the destroyed ViewDir.
	g_signal_emit_by_name(popup, "closed");
	g_clear_object(&popup);
	drain_events();
}

TEST_P(ViewDirNewFolder, EscapeCancelsWithoutCreatingDirectory)
{
	auto *entry = start();
	ASSERT_NE(entry, nullptr);
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(entry);
	for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
		{
		g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
		if (GTK_IS_EVENT_CONTROLLER_KEY(controller))
			{
			gboolean handled = FALSE;
			g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_Escape, 0, static_cast<GdkModifierType>(0), &handled);
			}
		}
	drain_events();
	EXPECT_EQ(vd->new_folder, nullptr);
	g_autofree gchar *path = g_build_filename(directory, "new-folder", nullptr);
	EXPECT_FALSE(g_file_test(path, G_FILE_TEST_EXISTS));
}

TEST_P(ViewDirNewFolder, RefreshPreservesEditorAndNavigationCancels)
{
	ASSERT_NE(start(), nullptr);
	vd_refresh(vd);
	EXPECT_NE(vd->new_folder, nullptr);
	vd_set_fd(vd, layout.dir_fd);
	drain_events();
	EXPECT_EQ(vd->new_folder, nullptr);
	ASSERT_NE(start(), nullptr);
	// TearDown also exercises destruction with an active editor.
}

TEST_P(ViewDirNewFolder, DropPopupCopiesMovesAndCancels)
{
	for (const auto action : {GDK_ACTION_COPY, GDK_ACTION_MOVE, GDK_ACTION_NONE})
		{
		SCOPED_TRACE(action);
		DropFiles files(directory);
		ASSERT_TRUE(files.create());
		auto source = FileData::new_simple(files.source.c_str());
		files.prepare(vd);
		DropMenu menu(vd_drop_menu(vd, TRUE, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE)));
		ASSERT_TRUE(wait_for_drop([&]() { return gtk_widget_get_mapped(menu.widget); }));
		EXPECT_EQ(vd->drop_list, nullptr);
		EXPECT_EQ(vd->drop_fd, nullptr);
		const auto *name = action == GDK_ACTION_COPY ? "directory-drop.copy" :
		                   action == GDK_ACTION_MOVE ? "directory-drop.move" : "directory-drop.cancel";
		EXPECT_FALSE(gtk_popover_get_autohide(GTK_POPOVER(menu.widget)));
		ASSERT_TRUE(gtk_widget_activate_action(menu.widget, name, nullptr));
		ASSERT_TRUE(wait_for_drop([&]() { return source->change == nullptr && !gtk_widget_get_visible(menu.widget); }));
		EXPECT_EQ(isfile(files.source.c_str()), action != GDK_ACTION_MOVE);
		EXPECT_EQ(isfile(files.destination.c_str()), action != GDK_ACTION_NONE);
		}
}

TEST_P(ViewDirNewFolder, CollectionDropPersistsReferencesAndPreservesSources)
{
	DropFiles files(directory);
	ASSERT_TRUE(files.create());
	g_autofree gchar *path = g_build_filename(directory, "target.gqv", nullptr);
	ASSERT_TRUE(collection_create_empty(path, TRUE, nullptr));
	struct Remove { const gchar *path; ~Remove() { g_unlink(path); } } remove{path};
	vd_refresh(vd);
	drain_events();
	auto destination = FileData::new_simple(path);
	GtkTreeIter iter;
	if (GetParam() == DIRVIEW_TREE) EXPECT_TRUE(vd_find_row(vd, destination, &iter));
	else EXPECT_NE(vdlist_row_by_path(vd, path, nullptr), nullptr);
	g_autoptr(FileDataList) dropped = g_list_append(nullptr, file_data_new_simple(files.source.c_str()));
	dropped = g_list_append(dropped, file_data_new_dir(files.folder.c_str()));
	dropped = g_list_append(dropped, file_data_ref(destination));
	EXPECT_EQ(vd_drop_collection(destination, dropped, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE)), GDK_ACTION_COPY);
	g_autoptr(CollectionData) cd = collection_new(nullptr);
	ASSERT_TRUE(collection_load(cd, path, COLLECTION_LOAD_NONE));
	EXPECT_TRUE(cd->relative_paths);
	ASSERT_EQ(collection_list_size(cd), 1U);
	EXPECT_NE(collection_list_find_fd(cd, static_cast<FileData *>(dropped->data)), nullptr);
	EXPECT_EQ(vd_drop_collection(destination, dropped, GDK_ACTION_COPY), GDK_ACTION_COPY);
	EXPECT_EQ(collection_list_size(cd), 1U);
	EXPECT_TRUE(isfile(files.source.c_str()));
	EXPECT_FALSE(isname(files.destination.c_str()));
	EXPECT_STREQ(vd->dir_fd->path, directory);
}

TEST_P(ViewDirNewFolder, CollectionDropPreservesUnsavedChangesInOpenCollection)
{
	DropFiles files(directory);
	ASSERT_TRUE(files.create());
	g_autofree gchar *path = g_build_filename(directory, "open.gqv", nullptr);
	struct Remove { const gchar *path; ~Remove() { g_unlink(path); } } remove{path};
	g_autoptr(CollectionData) cd = collection_new(nullptr);
	cd->relative_paths = TRUE;
	ASSERT_TRUE(collection_save(cd, path));
	g_autofree gchar *before = nullptr;
	ASSERT_TRUE(g_file_get_contents(path, &before, nullptr, nullptr));
	auto first = FileData::new_simple(files.source.c_str());
	ASSERT_TRUE(collection_add(cd, first, FALSE));
	g_autofree gchar *second_path = g_build_filename(directory, "second.svg", nullptr);
	struct Remove remove_second{second_path};
	ASSERT_TRUE(g_file_set_contents(second_path, "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'/>", -1, nullptr));
	g_autoptr(FileDataList) dropped = g_list_append(nullptr, file_data_new_simple(second_path));
	auto destination = FileData::new_simple(path);
	EXPECT_EQ(vd_drop_collection(destination, dropped, GDK_ACTION_COPY), GDK_ACTION_COPY);
	EXPECT_TRUE(cd->changed);
	EXPECT_TRUE(cd->relative_paths);
	EXPECT_EQ(collection_list_size(cd), 2U);
	EXPECT_NE(collection_list_find_fd(cd, first), nullptr);
	EXPECT_NE(collection_list_find_fd(cd, static_cast<FileData *>(dropped->data)), nullptr);
	g_autofree gchar *after = nullptr;
	ASSERT_TRUE(g_file_get_contents(path, &after, nullptr, nullptr));
	EXPECT_STREQ(before, after);
	EXPECT_TRUE(isfile(files.source.c_str()));
	EXPECT_TRUE(isfile(second_path));
	EXPECT_STREQ(vd->dir_fd->path, directory);
}

TEST_P(ViewDirNewFolder, CollectionDropRejectsMoveOnlyAndInvalidTargets)
{
	DropFiles files(directory);
	ASSERT_TRUE(files.create());
	g_autofree gchar *path = g_build_filename(directory, "target.gqv", nullptr);
	ASSERT_TRUE(collection_create_empty(path, FALSE, nullptr));
	struct Remove { const gchar *path; ~Remove() { g_unlink(path); } } remove{path};
	auto destination = FileData::new_simple(path);
	g_autoptr(FileDataList) dropped = g_list_append(nullptr, file_data_new_simple(files.source.c_str()));
	EXPECT_EQ(vd_drop_collection(destination, dropped, GDK_ACTION_MOVE), GDK_ACTION_NONE);
	EXPECT_EQ(vd_drop_collection(destination, nullptr, GDK_ACTION_COPY), GDK_ACTION_NONE);
	auto folder = FileData::new_dir(files.folder.c_str());
	EXPECT_EQ(vd_drop_collection(folder, dropped, GDK_ACTION_COPY), GDK_ACTION_NONE);
	g_autoptr(FileDataList) directories = g_list_append(nullptr, file_data_ref(folder));
	EXPECT_EQ(vd_drop_collection(destination, directories, GDK_ACTION_COPY), GDK_ACTION_NONE);
	ASSERT_EQ(g_unlink(path), 0);
	EXPECT_EQ(vd_drop_collection(destination, dropped, GDK_ACTION_COPY), GDK_ACTION_NONE);
	// A collection replaced by a directory during an async read is never a move destination.
	ASSERT_EQ(g_mkdir(path, 0700), 0);
	EXPECT_EQ(vd_drop_collection(destination, dropped, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE)), GDK_ACTION_NONE);
	EXPECT_TRUE(isfile(files.source.c_str()));
	EXPECT_EQ(g_rmdir(path), 0);
}

TEST_P(ViewDirNewFolder, CollectionDropReportsLoadFailureWithoutReplacingTheFile)
{
	DropFiles files(directory);
	ASSERT_TRUE(files.create());
	g_autofree gchar *path = g_build_filename(directory, "invalid.gqv", nullptr);
	struct Remove { const gchar *path; ~Remove() { g_unlink(path); } } remove{path};
	std::string contents;
	for (int i = 0; i < 302; ++i) contents += "\"invalid-relative-path\"\n";
	ASSERT_TRUE(g_file_set_contents(path, contents.c_str(), -1, nullptr));
	auto destination = FileData::new_simple(path);
	g_autoptr(FileDataList) dropped = g_list_append(nullptr, file_data_new_simple(files.source.c_str()));
	g_autoptr(GError) error = nullptr;
	EXPECT_EQ(vd_drop_collection(destination, dropped, GDK_ACTION_COPY, &error), GDK_ACTION_NONE);
	ASSERT_NE(error, nullptr);
	EXPECT_EQ(error->code, G_IO_ERROR_FAILED);
	g_autofree gchar *after = nullptr;
	ASSERT_TRUE(g_file_get_contents(path, &after, nullptr, nullptr));
	EXPECT_EQ(contents, after);
	EXPECT_TRUE(isfile(files.source.c_str()));
}

TEST_P(ViewDirNewFolder, CollectionDropRejectsReadOnlyCollections)
{
	DropFiles files(directory);
	ASSERT_TRUE(files.create());
	g_autofree gchar *path = g_build_filename(directory, "readonly.gqv", nullptr);
	ASSERT_TRUE(collection_create_empty(path, FALSE, nullptr));
	struct Remove { const gchar *path; ~Remove() { g_chmod(path, 0600); g_unlink(path); } } remove{path};
	ASSERT_EQ(g_chmod(path, 0400), 0);
	if (access_file(path, W_OK)) GTEST_SKIP() << "Requires file write permissions to be enforced";
	auto destination = FileData::new_simple(path);
	g_autoptr(FileDataList) dropped = g_list_append(nullptr, file_data_new_simple(files.source.c_str()));
	EXPECT_EQ(vd_drop_collection(destination, dropped, GDK_ACTION_COPY), GDK_ACTION_NONE);
	EXPECT_TRUE(isfile(files.source.c_str()));
}

TEST_P(ViewDirNewFolder, DropPopupKeepsFilesAndDestinationAfterViewIsDestroyed)
{
	DropFiles files(directory);
	ASSERT_TRUE(files.create());
	auto source = FileData::new_simple(files.source.c_str());
	files.prepare(vd);
	DropMenu menu(vd_drop_menu(vd, TRUE, GDK_ACTION_COPY));
	ASSERT_TRUE(wait_for_drop([&]() { return gtk_widget_get_mapped(menu.widget); }));
	ASSERT_TRUE(gtk_widget_activate_action(menu.widget, "directory-drop.move", nullptr));
	EXPECT_TRUE(isfile(files.source.c_str()));
	EXPECT_FALSE(isfile(files.destination.c_str()));
	gtk_window_set_child(GTK_WINDOW(layout.window), gtk_label_new("Changed view"));
	vd = nullptr;
	ASSERT_TRUE(gtk_widget_activate_action(menu.widget, "directory-drop.copy", nullptr));
	ASSERT_TRUE(wait_for_drop([&]() { return source->change == nullptr && isfile(files.destination.c_str()); }));
	EXPECT_TRUE(isfile(files.source.c_str()));
}

TEST_P(ViewDirNewFolder, DropPopupDisablesTransfersToReadOnlyDestination)
{
	DropFiles files(directory);
	ASSERT_TRUE(files.create());
	files.prepare(vd);
	DropMenu menu(vd_drop_menu(vd, FALSE, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE)));
	ASSERT_TRUE(wait_for_drop([&]() { return gtk_widget_get_mapped(menu.widget); }));
	ASSERT_TRUE(gtk_widget_activate_action(menu.widget, "directory-drop.copy", nullptr));
	ASSERT_TRUE(gtk_widget_activate_action(menu.widget, "directory-drop.move", nullptr));
	EXPECT_TRUE(isfile(files.source.c_str()));
	EXPECT_FALSE(isfile(files.destination.c_str()));
	ASSERT_TRUE(gtk_widget_activate_action(menu.widget, "directory-drop.cancel", nullptr));
	EXPECT_FALSE(gtk_widget_get_visible(menu.widget));
}

TEST_P(ViewDirNewFolder, DropPopupEscapeAndUnmapReleaseDismissalHandlers)
{
	DropFiles files(directory);
	ASSERT_TRUE(files.create());
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(layout.window);
	const guint initial_controllers = g_list_model_get_n_items(controllers);
	files.prepare(vd);
	DropMenu menu(vd_drop_menu(vd, TRUE, GDK_ACTION_COPY));
	ASSERT_TRUE(wait_for_drop([&]() { return gtk_widget_get_mapped(menu.widget); }));
	gboolean handled = FALSE;
	for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
		{
		g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
		if (g_strcmp0(gtk_event_controller_get_name(GTK_EVENT_CONTROLLER(controller)), "nonmodal-popover-keys") != 0) continue;
		g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_Escape, 0, GDK_NO_MODIFIER_MASK, &handled);
		break;
		}
	EXPECT_TRUE(handled);
	ASSERT_TRUE(wait_for_drop([&]() { return !gtk_widget_get_visible(menu.widget); }));
	EXPECT_EQ(g_list_model_get_n_items(controllers), initial_controllers);
	EXPECT_EQ(g_object_get_data(G_OBJECT(layout.window), "directory-drop-popup"), nullptr);

	files.prepare(vd);
	DropMenu next(vd_drop_menu(vd, TRUE, GDK_ACTION_COPY));
	ASSERT_TRUE(wait_for_drop([&]() { return gtk_widget_get_mapped(next.widget); }));
	gtk_widget_set_visible(layout.window, FALSE);
	EXPECT_FALSE(gtk_widget_get_visible(next.widget));
	EXPECT_EQ(gtk_widget_get_parent(next.widget), nullptr);
	EXPECT_EQ(g_list_model_get_n_items(controllers), initial_controllers);
	EXPECT_TRUE(isfile(files.source.c_str()));
	EXPECT_FALSE(isfile(files.destination.c_str()));
}

TEST_P(ViewDirNewFolder, NewDropPopupDismissesPreviousMenu)
{
	DropFiles files(directory);
	ASSERT_TRUE(files.create());
	files.prepare(vd);
	DropMenu first(vd_drop_menu(vd, TRUE, GDK_ACTION_COPY));
	ASSERT_TRUE(wait_for_drop([&]() { return gtk_widget_get_mapped(first.widget); }));
	files.prepare(vd);
	DropMenu second(vd_drop_menu(vd, TRUE, GDK_ACTION_COPY));
	ASSERT_TRUE(wait_for_drop([&]() { return gtk_widget_get_mapped(second.widget); }));
	EXPECT_FALSE(gtk_widget_get_visible(first.widget));
	EXPECT_EQ(g_object_get_data(G_OBJECT(layout.window), "directory-drop-popup"), second.widget);
	ASSERT_TRUE(gtk_widget_activate_action(second.widget, "directory-drop.cancel", nullptr));
	EXPECT_FALSE(gtk_widget_get_visible(second.widget));
	EXPECT_TRUE(isfile(files.source.c_str()));
	EXPECT_FALSE(isfile(files.destination.c_str()));
}

TEST_P(ViewDirNewFolder, DragAutoScrollSupportsFolderViewAndReleasesCallback)
{
	auto lifetime = std::make_shared<int>(0);
	std::weak_ptr<int> weak = lifetime;
	widget_auto_scroll_start(vd->view, -1, 20, [lifetime](GtkWidget *, GqPoint) { return true; });
	EXPECT_NE(g_object_get_data(G_OBJECT(vd->view), "autoscroll"), nullptr);
	lifetime.reset();
	widget_auto_scroll_stop(vd->view);
	EXPECT_TRUE(weak.expired());
}

INSTANTIATE_TEST_SUITE_P(DirectoryViews, ViewDirNewFolder, testing::Values(DIRVIEW_LIST, DIRVIEW_TREE));

} // namespace
