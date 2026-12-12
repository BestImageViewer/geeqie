/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <cstring>
#include <string>

#include "image.h"
#include "options.h"
#include "rcfile.h"

namespace
{

TEST(ImageClick, FocusAllowsDoubleClickFullscreenInBothWindowTypes)
{
	ConfOptions settings{};
	settings.image_click_command = const_cast<gchar *>("win.main-win-focus-image");
	settings.image_click_command_standalone = const_cast<gchar *>("win.image-win-focus-image");
	for (bool standalone : {false, true})
		{
		EXPECT_EQ(image_click_get_action(&settings, standalone, 1), IMAGE_CLICK_FOCUS);
		EXPECT_EQ(image_click_get_action(&settings, standalone, 2), IMAGE_CLICK_FULLSCREEN);
		}
}

TEST(ImageClick, IndependentCommandsPreserveRapidNavigation)
{
	ConfOptions settings{};
	settings.image_click_command = const_cast<gchar *>("win.main-win-next-image");
	settings.image_click_command_standalone = const_cast<gchar *>("win.image-win-open-displayed-item");
	for (guint count : {1U, 2U, 3U, 4U})
		EXPECT_EQ(image_click_get_action(&settings, false, count), IMAGE_CLICK_NEXT);
	EXPECT_TRUE(image_click_navigation_enabled(&settings));
	EXPECT_FALSE(image_click_navigation_enabled(&settings, true));
	EXPECT_EQ(image_click_get_action(&settings, true, 1), IMAGE_CLICK_ACTION);
	EXPECT_EQ(image_click_get_action(&settings, true, 2), IMAGE_CLICK_FOCUS);
}

TEST(ImageClick, CustomActionRequiresEnabledParameterlessWindowAction)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	g_autoptr(GtkApplication) app = gtk_application_new("org.geeqie.ImageClickTest", G_APPLICATION_NON_UNIQUE);
	ASSERT_TRUE(g_application_register(G_APPLICATION(app), nullptr, nullptr));
	auto *window = gtk_application_window_new(app);
	gint activations = 0;
	g_autoptr(GSimpleAction) action = g_simple_action_new("test-click", nullptr);
	g_signal_connect(action, "activate", G_CALLBACK(+[](GSimpleAction *, GVariant *, gpointer data)
		{ ++*static_cast<gint *>(data); }), &activations);
	g_action_map_add_action(G_ACTION_MAP(window), G_ACTION(action));
	EXPECT_TRUE(image_click_run_action(window, "win.test-click"));
	EXPECT_EQ(activations, 1);
	EXPECT_FALSE(image_click_run_action(window, "win.test-click"));
	EXPECT_EQ(activations, 1);
	g_simple_action_set_enabled(action, FALSE);
	EXPECT_FALSE(image_click_run_action(window, "win.test-click"));
	EXPECT_FALSE(image_click_run_action(window, "win.missing"));
	EXPECT_FALSE(image_click_run_action(window, ""));
	g_autoptr(GSimpleAction) parameterized = g_simple_action_new("parameterized", G_VARIANT_TYPE_STRING);
	g_action_map_add_action(G_ACTION_MAP(window), G_ACTION(parameterized));
	EXPECT_FALSE(image_click_run_action(window, "win.parameterized"));
	EXPECT_EQ(activations, 1);
	gtk_window_destroy(GTK_WINDOW(window));
}

class ImageClickConfig : public testing::Test
{
protected:
	void SetUp() override
		{
		previous = options;
		options = &settings;
		}
	void TearDown() override
		{
		g_free(settings.image_l_click_video_editor);
		g_free(settings.image_click_command);
		g_free(settings.image_click_command_standalone);
		options = previous;
		}
	void load(const char *attributes)
		{
		const auto xml = std::string("<gq><global ") + attributes + "/></gq>";
		ASSERT_TRUE(load_config_from_buf(xml.c_str(), xml.size(), FALSE));
		}
	ConfOptions settings{};
	ConfOptions *previous = nullptr;
};

TEST_F(ImageClickConfig, OldNavigationSettingsSelectNextImage)
{
	load("image_lm_click_nav=\"true\" image_l_click_video=\"true\" image_l_click_archive=\"false\"");
	EXPECT_STREQ(settings.image_click_command, "win.main-win-next-image");
	EXPECT_TRUE(settings.image_lm_click_nav);
	EXPECT_TRUE(settings.image_l_click_video);
	EXPECT_FALSE(settings.image_l_click_archive);
}

TEST_F(ImageClickConfig, RemovedChoicesMigrateToFocus)
{
	for (const char *attributes : {"image_click_action=\"2\"", "image_click_action=\"3\"",
	                               "image_lm_click_nav=\"false\" image_l_click_video=\"true\" image_l_click_archive=\"true\"",
	                               "image_click_action=\"4\" image_lm_click_nav=\"false\""})
		{
		load(attributes);
		EXPECT_STREQ(settings.image_click_command, "win.main-win-focus-image");
		}
	load("image_click_action=\"4\" image_lm_click_nav=\"true\"");
	EXPECT_STREQ(settings.image_click_command, "win.main-win-next-image");
}

TEST_F(ImageClickConfig, CustomActionSurvivesLoading)
{
	load("image_click_action=\"5\" image_click_command=\"win.main-win-next-image\" image_click_command_standalone=\"win.image-win-step-next\"");
	EXPECT_STREQ(settings.image_click_command, "win.main-win-next-image");
	EXPECT_STREQ(settings.image_click_command_standalone, "win.image-win-step-next");
}

TEST_F(ImageClickConfig, ExplicitActionOverridesOldSettingsInEitherOrder)
{
	load("image_click_action=\"0\" image_lm_click_nav=\"true\"");
	EXPECT_STREQ(settings.image_click_command, "win.main-win-focus-image");
	load("image_lm_click_nav=\"true\" image_click_action=\"1\"");
	EXPECT_STREQ(settings.image_click_command, "win.main-win-next-image");
}

TEST_F(ImageClickConfig, ExplicitCommandsOverrideOldCheckboxesIndependently)
{
	load("image_lm_click_nav=\"true\" image_click_command=\"win.main-win-focus-image\"");
	EXPECT_STREQ(settings.image_click_command, "win.main-win-focus-image");
	EXPECT_STREQ(settings.image_click_command_standalone, "win.image-win-step-next");
	load("image_click_command_standalone=\"win.image-win-open-displayed-item\" image_click_command=\"win.main-win-focus-image\"");
	EXPECT_STREQ(settings.image_click_command, "win.main-win-focus-image");
	EXPECT_STREQ(settings.image_click_command_standalone, "win.image-win-open-displayed-item");
}

TEST_F(ImageClickConfig, OlderPlayerIdentifierIsMigrated)
{
	load("image_l_click_video_editor=\"video-player.desktop\"");
	EXPECT_STREQ(settings.image_l_click_video_editor, "");
}

TEST_F(ImageClickConfig, BundledPlayerUsesSystemDefaultAndCustomPlayersSurvive)
{
	load("image_l_click_video_editor=\"org.geeqie.video-player.desktop\"");
	EXPECT_STREQ(settings.image_l_click_video_editor, "");
	load("image_l_click_video_editor=\"custom-player.desktop\"");
	EXPECT_STREQ(settings.image_l_click_video_editor, "custom-player.desktop");
	load("image_l_click_video_editor=\"app:vlc.desktop\"");
	EXPECT_STREQ(settings.image_l_click_video_editor, "app:vlc.desktop");
}

} // namespace
