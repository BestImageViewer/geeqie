/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <clocale>
#include <initializer_list>
#include <memory>

#include <config.h>
#include <glib/gstdio.h>

#include "exif.h"
#include "intl.h"

#if !HAVE_EXIV2
#include "exif-int.h"

namespace
{

class ExifTextTranslation : public testing::Test
{
protected:
	void SetUp() override
	{
#ifndef ENABLE_NLS
		GTEST_SKIP() << "Requires gettext support";
#else
		saved_locale = g_strdup(std::setlocale(LC_MESSAGES, nullptr));
		saved_language = g_strdup(g_getenv("LANGUAGE"));
		saved_domain = g_strdup(bindtextdomain(PACKAGE, nullptr));
		directory = g_dir_make_tmp("geeqie-exif-text-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		language_directory = g_build_filename(directory, "zz", nullptr);
		messages_directory = g_build_filename(language_directory, "LC_MESSAGES", nullptr);
		ASSERT_EQ(g_mkdir_with_parents(messages_directory, 0700), 0);
		catalog = g_build_filename(messages_directory, PACKAGE ".mo", nullptr);
		// Minimal GNU gettext catalog: Next -> Navigation next,
		// top left -> Translated orientation. No installed translations needed.
		gsize length;
		g_autofree guchar *contents = g_base64_decode("3hIElQAAAAADAAAAHAAAADQAAAAAAAAAAAAAAAAAAABMAAAABAAAAE0AAAAIAAAAUgAAAD4AAABbAAAADwAAAJoAAAAWAAAAqgAAAABOZXh0AHRvcCBsZWZ0AENvbnRlbnQtVHlwZTogdGV4dC9wbGFpbjsgY2hhcnNldD1VVEYtOApMYW5ndWFnZTogZ2VlcWllLXRlc3QKAE5hdmlnYXRpb24gbmV4dABUcmFuc2xhdGVkIG9yaWVudGF0aW9uAA==", &length);
		ASSERT_TRUE(g_file_set_contents(catalog, reinterpret_cast<const gchar *>(contents), length, nullptr));
		bindtextdomain(PACKAGE, directory);
		g_setenv("LANGUAGE", "zz", TRUE);
		// Gettext may suppress translations even in C.UTF-8.
		bool locale_available = false;
		for (const auto *locale : {"en_US.UTF-8", "en_US.utf8", "fr_FR.UTF-8"})
			{
			if (!std::setlocale(LC_MESSAGES, locale)) continue;
			locale_available = true;
			break;
			}
		if (!locale_available) GTEST_SKIP() << "Requires a non-C UTF-8 locale for gettext";
		ASSERT_STREQ(_("Next"), "Navigation next");
#endif
	}

	void TearDown() override
	{
		if (saved_domain) bindtextdomain(PACKAGE, saved_domain);
		if (saved_locale)
			{
			if (saved_language) g_setenv("LANGUAGE", saved_language, TRUE);
			else g_unsetenv("LANGUAGE");
			std::setlocale(LC_MESSAGES, saved_locale);
			}
		if (catalog) g_remove(catalog);
		if (messages_directory) g_rmdir(messages_directory);
		if (language_directory) g_rmdir(language_directory);
		if (directory) g_rmdir(directory);
		g_free(catalog);
		g_free(messages_directory);
		g_free(language_directory);
		g_free(directory);
		g_free(saved_domain);
		g_free(saved_language);
		g_free(saved_locale);
	}

	gchar *directory = nullptr;
	gchar *language_directory = nullptr;
	gchar *messages_directory = nullptr;
	gchar *catalog = nullptr;
	gchar *saved_domain = nullptr;
	gchar *saved_language = nullptr;
	gchar *saved_locale = nullptr;
};

TEST_F(ExifTextTranslation, LiteralIdentifiersIgnoreUnrelatedTranslations)
{
	ExifTextList values[] = {{1, "Next", false}, {2, N_("top left")}, EXIF_TEXT_LIST_END};
	g_autofree gchar *literal = exif_text_list_find_value(values, 1);
	g_autofree gchar *description = exif_text_list_find_value(values, 2);
	EXPECT_STREQ(literal, "Next");
	EXPECT_STREQ(description, "Translated orientation");
}

TEST_F(ExifTextTranslation, CompressionIdentifiersAndOrientationUseDifferentTranslationRules)
{
	// Little-endian TIFF containing NeXT compression and top-left orientation.
	const guchar tiff[] = {
		'I', 'I', 42, 0, 8, 0, 0, 0, 2, 0,
		3, 1, 3, 0, 1, 0, 0, 0, 254, 127, 0, 0,
		18, 1, 3, 0, 1, 0, 0, 0, 1, 0, 0, 0,
		0, 0, 0, 0
	};
	g_autofree gchar *path = g_build_filename(directory, "image.tif", nullptr);
	ASSERT_TRUE(g_file_set_contents(path, reinterpret_cast<const gchar *>(tiff), sizeof(tiff), nullptr));
	std::unique_ptr<ExifData, decltype(&exif_free)> metadata(exif_read(path, nullptr, nullptr), exif_free);
	g_remove(path);
	ASSERT_NE(metadata, nullptr);
	g_autofree gchar *compression = exif_get_data_as_text(metadata.get(), "Exif.Image.Compression");
	g_autofree gchar *orientation = exif_get_data_as_text(metadata.get(), "Exif.Image.Orientation");
	EXPECT_STREQ(compression, "NeXT");
	EXPECT_STREQ(orientation, "Translated orientation");
}

} // namespace
#endif
