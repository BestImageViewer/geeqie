/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "window.h"

#include <glib/gstdio.h>

#ifdef G_OS_UNIX
#include <gio/gdesktopappinfo.h>
#endif

#include "gtest/gtest.h"

TEST(HelpPage, MissingPagesUseWebsite)
{
	g_autofree gchar *dir = g_dir_make_tmp("geeqie-help-XXXXXX", nullptr);
	ASSERT_NE(dir, nullptr);
	g_autofree gchar *index = help_page_uri(dir, "index.html");
	EXPECT_STREQ(index, "https://www.geeqie.org/help/GuideIndex.html");
	g_autofree gchar *page = help_page_uri(dir, "GuideSidebarsInfo.html#AddingMetadataKeyPane");
	EXPECT_STREQ(page, "https://www.geeqie.org/help/GuideSidebarsInfo.html#AddingMetadataKeyPane");
	g_autofree gchar *online = help_page_uri(nullptr, "index.html#contents");
	EXPECT_STREQ(online, "https://www.geeqie.org/help/GuideIndex.html#contents");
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
	g_autofree gchar *online = help_page_uri(nullptr, "GuideSidebarsInfo.html#AddingMetadataKeyPane");
	EXPECT_STREQ(online, "https://www.geeqie.org/help/GuideSidebarsInfo.html#AddingMetadataKeyPane");
	g_remove(path);
	g_rmdir(dir);
}

#ifdef G_OS_UNIX
TEST(HelpPage, SandboxedBrowserPermissionIds)
{
	g_autoptr(GKeyFile) desktop = g_key_file_new();
	g_key_file_set_string(desktop, "Desktop Entry", "Type", "Application");
	g_key_file_set_string(desktop, "Desktop Entry", "Name", "Test browser");
	g_key_file_set_string(desktop, "Desktop Entry", "Exec", "/bin/true %u");
		{
		g_autoptr(GDesktopAppInfo) browser = g_desktop_app_info_new_from_keyfile(desktop);
		ASSERT_NE(browser, nullptr);
		g_autofree gchar *id = help_browser_portal_id(G_APP_INFO(browser));
		EXPECT_EQ(id, nullptr);
		}
	g_key_file_set_string(desktop, "Desktop Entry", "X-SnapInstanceName", "firefox_test");
		{
		g_autoptr(GDesktopAppInfo) browser = g_desktop_app_info_new_from_keyfile(desktop);
		ASSERT_NE(browser, nullptr);
		g_autofree gchar *id = help_browser_portal_id(G_APP_INFO(browser));
		EXPECT_STREQ(id, "snap.firefox_test");
		}
	g_key_file_set_string(desktop, "Desktop Entry", "X-Flatpak", "org.mozilla.firefox");
		{
		g_autoptr(GDesktopAppInfo) browser = g_desktop_app_info_new_from_keyfile(desktop);
		ASSERT_NE(browser, nullptr);
		g_autofree gchar *id = help_browser_portal_id(G_APP_INFO(browser));
		EXPECT_STREQ(id, "org.mozilla.firefox");
		}
	EXPECT_EQ(help_browser_portal_id(nullptr), nullptr);
}
#endif
