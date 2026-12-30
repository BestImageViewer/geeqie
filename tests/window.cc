/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "window.h"

#include <glib/gstdio.h>

#include "gtest/gtest.h"

TEST(HelpPage, MissingPagesUseWebsite)
{
	g_autofree gchar *dir = g_dir_make_tmp("geeqie-help-XXXXXX", nullptr);
	ASSERT_NE(dir, nullptr);
	g_autofree gchar *index = help_page_uri(dir, "index.html");
	EXPECT_STREQ(index, "https://www.geeqie.org/help/GuideIndex.html");
	g_autofree gchar *page = help_page_uri(dir, "GuideSidebarsInfo.html#AddingMetadataKeyPane");
	EXPECT_STREQ(page, "https://www.geeqie.org/help/GuideSidebarsInfo.html#AddingMetadataKeyPane");
	g_rmdir(dir);
}

TEST(HelpPage, InstalledPageKeepsFragment)
{
	g_autofree gchar *dir = g_dir_make_tmp("geeqie help-XXXXXX", nullptr);
	ASSERT_NE(dir, nullptr);
	g_autofree gchar *path = g_build_filename(dir, "GuideSidebarsInfo.html", NULL);
	ASSERT_TRUE(g_file_set_contents(path, "<html></html>", -1, nullptr));
	g_autofree gchar *uri = g_filename_to_uri(path, nullptr, nullptr);
	g_autofree gchar *expected = g_strconcat(uri, "#AddingMetadataKeyPane", nullptr);
	g_autofree gchar *page = help_page_uri(dir, "GuideSidebarsInfo.html#AddingMetadataKeyPane");
	EXPECT_STREQ(page, expected);
	g_remove(path);
	g_rmdir(dir);
}
