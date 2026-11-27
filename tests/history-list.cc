/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <map>
#include <string>
#include <vector>

#include <glib.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "history-list.h"
#include "layout-util.h"
#include "main-defines.h"
#include "options.h"

namespace
{

TEST(HistoryList, FailedNavigationRetainsPosition)
{
	for (const auto *path : {"/history-test/first", "/history-test/collection.gqv", "/history-test/last"})
		history_chain_append_end(path);
	EXPECT_FALSE(history_chain_navigate(false, [](const gchar *path)
		{
		EXPECT_STREQ(path, "/history-test/collection.gqv");
		return false;
		}));
	EXPECT_TRUE(history_chain_navigate(false, [](const gchar *path)
		{
		EXPECT_STREQ(path, "/history-test/collection.gqv");
		history_chain_append_end(path);
		return true;
		}));
	EXPECT_TRUE(history_chain_navigate(false, [](const gchar *path)
		{
		EXPECT_STREQ(path, "/history-test/first");
		return true; // Successful navigation need not append a path.
		}));
	history_chain_append_end("/history-test/new");
	EXPECT_TRUE(history_chain_navigate(false, [](const gchar *path)
		{
		EXPECT_STREQ(path, "/history-test/last");
		return true;
		}));
}

TEST(HistoryList, RecentFilesUseUrisAndApplicationMetadata)
{
	if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) GTEST_SKIP() << "Requires a display";
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-recent-files-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *filename = g_build_filename(directory, "recent file #1.txt", nullptr);
	g_autofree gchar *uri = g_filename_to_uri(filename, nullptr, nullptr);
	ASSERT_TRUE(g_file_set_contents(filename, "text", -1, nullptr));

	auto *manager = gtk_recent_manager_get_default();
	recent_file_add(filename);
	GtkRecentInfo *info = gtk_recent_manager_lookup_item(manager, uri, nullptr);
	ASSERT_NE(info, nullptr);
	EXPECT_TRUE(gtk_recent_info_has_application(info, GQ_APPNAME));
	EXPECT_STREQ(gtk_recent_info_get_mime_type(info), "text/plain");
	EXPECT_STREQ(gtk_recent_info_get_uri(info), uri);
	gtk_recent_info_unref(info);
	EXPECT_TRUE(gtk_recent_manager_remove_item(manager, uri, nullptr));

	g_unlink(filename);
	recent_file_add(filename);
	EXPECT_FALSE(gtk_recent_manager_has_item(manager, uri));
	g_rmdir(directory);
}

TEST(HistoryList, SaveKeepsNewestEntriesInOrder)
{
	if (!options) options = conf_options_new();
	const gint image_limit = options->recent_folder_image_list_maxsize;
	const gint path_limit = options->open_recent_list_maxsize;
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-history-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *filename = g_build_filename(directory, "history", nullptr);

	std::map<std::string, HistoryList> saved_lists;
	for (const gchar *key : {"image_list", "path_list"})
		{
		if (auto *items = history_list_find_by_key(key)) saved_lists[key] = *items;
		}

	for (const gchar *key : {"image_list", "path_list"})
		{
		for (gint limit : {0, 1, 2, 3, 4})
			{
			options->recent_folder_image_list_maxsize = limit;
			options->open_recent_list_maxsize = limit;
			history_list_free_key(key);
			for (const gchar *path : {"/old/image.jpg", "/middle/image.jpg", "/new/image.jpg"})
				{
				history_list_add_to_key(key, path, 0);
				}
			EXPECT_TRUE(history_list_save(filename));
			history_list_free_key(key);
			EXPECT_TRUE(history_list_load(filename));

			HistoryList expected;
			if (limit > 0) expected.emplace_back("/new/image.jpg");
			if (limit > 1) expected.emplace_back("/middle/image.jpg");
			if (limit > 2) expected.emplace_back("/old/image.jpg");
			auto *actual = history_list_find_by_key(key);
			EXPECT_EQ(actual ? *actual : HistoryList{}, expected) << key << " limit " << limit;
			}
		}

	for (const gchar *key : {"image_list", "path_list"})
		{
		history_list_free_key(key);
		const auto &saved_items = saved_lists[key];
		for (auto work = saved_items.crbegin(); work != saved_items.crend(); ++work)
			{
			history_list_add_to_key(key, work->c_str(), 0);
			}
		}

	options->recent_folder_image_list_maxsize = image_limit;
	options->open_recent_list_maxsize = path_limit;
	g_unlink(filename);
	g_rmdir(directory);
}

TEST(HistoryList, CollectionHistorySurvivesReloadWithIndependentLimit)
{
	if (!options) options = conf_options_new();
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-collection-history-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *filename = g_build_filename(directory, "history", nullptr);
	HistoryList saved_items;
	if (auto *items = history_list_find_by_key("collection_history")) saved_items = *items;
	const gint folder_limit = options->open_recent_list_maxsize;
	const gint collection_limit = options->recent_collections_list_maxsize;
	options->open_recent_list_maxsize = 1;
	options->recent_collections_list_maxsize = 100;
	history_list_free_key("collection_history");
	HistoryList expected;
	for (int i = 0; i < 105; ++i)
		{
		g_autofree gchar *name = g_strdup_printf("%s/collection-%03d.gqv", directory, i);
		EXPECT_TRUE(g_file_set_contents(name, "", 0, nullptr));
		layout_recent_add_path(name);
		expected.emplace_front(name);
		}
	expected.resize(100);
	EXPECT_TRUE(history_list_save(filename));
	history_list_free_key("collection_history");
	EXPECT_TRUE(history_list_load(filename));
	auto *actual = history_list_find_by_key("collection_history");
	EXPECT_EQ(actual ? *actual : HistoryList{}, expected);

	// Discard the obsolete recent section without changing collection history.
	g_autofree gchar *contents = nullptr;
	EXPECT_TRUE(g_file_get_contents(filename, &contents, nullptr, nullptr));
	std::string legacy_contents = contents;
	legacy_contents += "\n[recent]\n\"/obsolete/collection.gqv\"\n";
	EXPECT_TRUE(g_file_set_contents(filename, legacy_contents.c_str(), -1, nullptr));
	history_list_free_key("collection_history");
	EXPECT_TRUE(history_list_load(filename));
	actual = history_list_find_by_key("collection_history");
	EXPECT_EQ(actual ? *actual : HistoryList{}, expected);
	EXPECT_EQ(history_list_find_by_key("recent"), nullptr);

	// Lowering the preference must also limit the history saved for the next session.
	options->recent_collections_list_maxsize = 12;
	expected.resize(12);
	EXPECT_TRUE(history_list_save(filename));
	g_autofree gchar *saved_contents = nullptr;
	EXPECT_TRUE(g_file_get_contents(filename, &saved_contents, nullptr, nullptr));
	EXPECT_EQ(std::string(saved_contents).find("[recent]"), std::string::npos);
	history_list_free_key("collection_history");
	EXPECT_TRUE(history_list_load(filename));
	actual = history_list_find_by_key("collection_history");
	EXPECT_EQ(actual ? *actual : HistoryList{}, expected);

	// Unavailable collections remain in history for disconnected drives.
	g_autofree gchar *unavailable = g_build_filename(directory, "unavailable.gqv", nullptr);
	layout_recent_add_path(unavailable);
	expected.emplace_front(unavailable);
	expected.resize(12);
	EXPECT_TRUE(history_list_save(filename));
	history_list_free_key("collection_history");
	EXPECT_TRUE(history_list_load(filename));
	actual = history_list_find_by_key("collection_history");
	EXPECT_EQ(actual ? *actual : HistoryList{}, expected);

	history_list_free_key("collection_history");
	for (auto work = saved_items.crbegin(); work != saved_items.crend(); ++work)
		{
		history_list_add_to_key("collection_history", work->c_str(), 0);
		}
	options->open_recent_list_maxsize = folder_limit;
	options->recent_collections_list_maxsize = collection_limit;
	for (int i = 0; i < 105; ++i)
		{
		g_autofree gchar *name = g_strdup_printf("%s/collection-%03d.gqv", directory, i);
		g_unlink(name);
		}
	g_unlink(filename);
	g_rmdir(directory);
}

TEST(HistoryList, RecentViewedFolderImageTracksFoldersAndNotifiesChanges)
{
	if (!options) options = conf_options_new();
	const gint image_limit = options->recent_folder_image_list_maxsize;
	options->recent_folder_image_list_maxsize = 10;
	HistoryList saved_items;
	if (auto *items = history_list_find_by_key("image_list")) saved_items = *items;
	history_list_free_key("image_list");

	g_autofree gchar *directory = g_dir_make_tmp("geeqie-recent-image-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *subdirectory = g_build_filename(directory, "sub", nullptr);
	ASSERT_EQ(g_mkdir(subdirectory, 0700), 0);
	g_autofree gchar *first = g_build_filename(directory, "first.jpg", nullptr);
	g_autofree gchar *second = g_build_filename(directory, "second.jpg", nullptr);
	g_autofree gchar *nested = g_build_filename(subdirectory, "nested.jpg", nullptr);
	for (const gchar *name : {first, second, nested})
		{
		EXPECT_TRUE(g_file_set_contents(name, "", 0, nullptr));
		}

	std::vector<std::string> notified;
	const RecentViewedFolderImageNotifyFunc notify = [](const gchar *image_path, gpointer data)
	{
		static_cast<std::vector<std::string> *>(data)->emplace_back(image_path);
	};
	recent_viewed_folder_image_notify_add(notify, &notified);

	const auto recent_image = [](const gchar *path)
	{
		g_autofree gchar *image = get_recent_viewed_folder_image(path);
		return std::string(image ? image : "");
	};

	EXPECT_EQ(recent_image(directory), "");

	image_chain_append_end(first);
	EXPECT_EQ(recent_image(directory), first);
	EXPECT_EQ(notified, std::vector<std::string>({first}));

	// Images in subfolders do not belong to the parent folder.
	image_chain_append_end(nested);
	EXPECT_EQ(recent_image(directory), first);
	EXPECT_EQ(recent_image(subdirectory), nested);
	EXPECT_EQ(notified, std::vector<std::string>({first, nested}));

	// Viewing the image that is already the last in its folder is not a change.
	image_chain_append_end(first);
	EXPECT_EQ(notified, std::vector<std::string>({first, nested}));

	image_chain_append_end(second);
	EXPECT_EQ(recent_image(directory), second);
	EXPECT_EQ(notified, std::vector<std::string>({first, nested, second}));

	// A deleted image is not reported.
	g_unlink(second);
	EXPECT_EQ(recent_image(directory), "");

	recent_viewed_folder_image_notify_remove(notify, &notified);
	image_chain_append_end(first);
	EXPECT_EQ(notified, std::vector<std::string>({first, nested, second}));

	options->recent_folder_image_list_maxsize = 0;
	EXPECT_EQ(recent_image(directory), "");

	options->recent_folder_image_list_maxsize = image_limit;
	history_list_free_key("image_list");
	for (auto work = saved_items.crbegin(); work != saved_items.crend(); ++work)
		{
		history_list_add_to_key("image_list", work->c_str(), 0);
		}
	g_unlink(first);
	g_unlink(nested);
	g_rmdir(subdirectory);
	g_rmdir(directory);
}

} // namespace
