/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <string>

#include <gio/gio.h>
#include <glib/gstdio.h>

#include "search-presets.h"

namespace
{
class SearchPresets : public testing::Test
{
protected:
	void SetUp() override
	{
		g_autofree gchar *temporary = g_dir_make_tmp("geeqie-search-presets-XXXXXX", nullptr);
		ASSERT_NE(temporary, nullptr);
		root = temporary;
		directory = root + "/presets";
	}

	void TearDown() override
	{
		g_autoptr(GDir) dir = g_dir_open(directory.c_str(), 0, nullptr);
		if (dir)
			{
			while (const char *name = g_dir_read_name(dir))
				{
				g_autofree gchar *path = g_build_filename(directory.c_str(), name, nullptr);
				g_unlink(path);
				}
			}
		g_rmdir(directory.c_str());
		g_rmdir(root.c_str());
	}

	std::string only_file()
	{
		g_autoptr(GDir) dir = g_dir_open(directory.c_str(), 0, nullptr);
		if (!dir) return {};
		const char *name = g_dir_read_name(dir);
		if (!name) return {};
		return directory + "/" + name;
	}

	std::string root;
	std::string directory;
	SearchCriteria criteria{{{"folder", "/tmp/private folder"}, {"file.enabled", "false"},
	                         {"file.text", "café\n.*\\.jpg"}, {"keywords.text", "birds, coast"}}};
};

TEST_F(SearchPresets, MissingDirectoryIsEmptyAndDoesNotCreateStorage)
{
	g_autoptr(GError) error = nullptr;
	EXPECT_TRUE(search_presets_list(directory.c_str(), &error).empty());
	EXPECT_EQ(error, nullptr);
	EXPECT_FALSE(g_file_test(directory.c_str(), G_FILE_TEST_EXISTS));
}

TEST_F(SearchPresets, RoundTripPreservesDisabledFieldsUnicodeAndEscapes)
{
	g_autoptr(GError) error = nullptr;
	ASSERT_TRUE(search_preset_save(directory.c_str(), "Wildlife / été", criteria, false, &error));
	ASSERT_EQ(error, nullptr);
	const auto loaded = search_preset_load(directory.c_str(), "Wildlife / été", &error);
	ASSERT_TRUE(loaded.has_value());
	EXPECT_EQ(loaded->values, criteria.values);
	const auto names = search_presets_list(directory.c_str(), &error);
	ASSERT_EQ(names.size(), 1U);
	EXPECT_EQ(names.front(), "Wildlife / été");
	EXPECT_EQ(error, nullptr);
}

TEST_F(SearchPresets, SaveAsDoesNotOverwriteAndReplaceIsExplicit)
{
	ASSERT_TRUE(search_preset_save(directory.c_str(), "Birds", criteria, false, nullptr));
	const auto original = criteria;
	criteria.values["keywords.text"] = "cats";
	g_autoptr(GError) error = nullptr;
	EXPECT_FALSE(search_preset_save(directory.c_str(), "Birds", criteria, false, &error));
	EXPECT_TRUE(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_EXISTS));
	g_clear_error(&error);
	const auto unchanged = search_preset_load(directory.c_str(), "Birds", &error);
	ASSERT_TRUE(unchanged);
	EXPECT_EQ(unchanged->values, original.values);
	ASSERT_TRUE(search_preset_save(directory.c_str(), "Birds", criteria, true, &error));
	const auto replaced = search_preset_load(directory.c_str(), "Birds", &error);
	ASSERT_TRUE(replaced);
	EXPECT_EQ(replaced->values, criteria.values);
}

TEST_F(SearchPresets, NamesCannotEscapeThePresetDirectory)
{
	ASSERT_TRUE(search_preset_save(directory.c_str(), "../../outside", criteria, false, nullptr));
	EXPECT_FALSE(g_file_test((root + "/outside").c_str(), G_FILE_TEST_EXISTS));
	const auto path = only_file();
	EXPECT_TRUE(g_str_has_suffix(path.c_str(), ".ini"));
	ASSERT_TRUE(search_preset_delete(directory.c_str(), "../../outside", nullptr));
	EXPECT_TRUE(search_presets_list(directory.c_str(), nullptr).empty());
}

TEST_F(SearchPresets, RejectsInvalidNamesAndMissingReplacement)
{
	for (const std::string &name : {std::string(), std::string("   "), std::string(129, 'a'), std::string("bad\0name", 8)})
		{
		g_autoptr(GError) error = nullptr;
		EXPECT_FALSE(search_preset_save(directory.c_str(), name, criteria, false, &error));
		EXPECT_NE(error, nullptr);
		}
	g_autoptr(GError) error = nullptr;
	EXPECT_FALSE(search_preset_save(directory.c_str(), "Missing", criteria, true, &error));
	EXPECT_TRUE(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND));
}

TEST_F(SearchPresets, RejectsMalformedAndFutureFilesWithoutPartialCriteria)
{
	ASSERT_TRUE(search_preset_save(directory.c_str(), "Example", criteria, false, nullptr));
	const auto path = only_file();
	for (const char *contents : {"broken", "[Preset]\nversion=200\nname=Example\n[Criteria]\nfile.text=bad\n", "[Preset]\nversion=1\nname=Different\n[Criteria]\nfile.text=bad\n"})
		{
		ASSERT_TRUE(g_file_set_contents(path.c_str(), contents, -1, nullptr));
		g_autoptr(GError) error = nullptr;
		EXPECT_FALSE(search_preset_load(directory.c_str(), "Example", &error));
		EXPECT_NE(error, nullptr);
		}
}

TEST_F(SearchPresets, OversizedAndInvalidFieldsAreRejected)
{
	criteria.values["file.text"] = std::string(1024 * 1024, 'x');
	g_autoptr(GError) error = nullptr;
	EXPECT_FALSE(search_preset_save(directory.c_str(), "Large", criteria, false, &error));
	EXPECT_NE(error, nullptr);
	g_clear_error(&error);
	criteria.values["file.text"] = "valid";
	criteria.values["invalid\nkey"] = "bad";
	EXPECT_FALSE(search_preset_save(directory.c_str(), "Invalid", criteria, false, &error));
	EXPECT_NE(error, nullptr);
}

TEST_F(SearchPresets, DeleteDoesNotChangeOtherPresets)
{
	ASSERT_TRUE(search_preset_save(directory.c_str(), "A", criteria, false, nullptr));
	ASSERT_TRUE(search_preset_save(directory.c_str(), "B", criteria, false, nullptr));
	ASSERT_TRUE(search_preset_delete(directory.c_str(), "A", nullptr));
	const auto names = search_presets_list(directory.c_str(), nullptr);
	ASSERT_EQ(names.size(), 1U);
	EXPECT_EQ(names.front(), "B");
	g_autoptr(GError) error = nullptr;
	EXPECT_FALSE(search_preset_load(directory.c_str(), "A", &error));
	EXPECT_TRUE(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND));
}
}
