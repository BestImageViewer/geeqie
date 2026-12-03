/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "config.h"

#if HAVE_LUA

#include "gtest/gtest.h"

#include <glib.h>
#include <glib/gstdio.h>

#include "accelerators.h"
#include "cache.h"
#include "collect.h"
#include "exif.h"
#include "filedata.h"
#include "glua.h"
#include "layout.h"
#include "metadata.h"
#include "main-defines.h"
#include "ui-fileops.h"
#include "options.h"

namespace
{

class Lua : public ::testing::Test
{
protected:
	void SetUp() override
	{
		if (!options) options = conf_options_new();
		lua_init();
	}

	void TearDown() override
	{
		g_autofree gchar *result = lua_callvalue(nullptr, "", "Image = nil; Selection = nil; Collection = nil; test_action_ran = nil; saved_image = nil; saved_setter = nil; saved_exif = nil; weak_results = nil; collectgarbage('collect')");
	}
};

TEST_F(Lua, ReturnValuesAndErrors)
{
	const char *empty_scripts[] = {"", "return nil"};
	for (const char *script : empty_scripts)
		{
		g_autofree gchar *result = lua_callvalue(nullptr, "", script);
		EXPECT_STREQ(result, "");
		}
	const char *invalid_scripts[] = {"return {}", "return true", "return function() end", "error({})", "this is not Lua", "return Image:get_path()"};
	for (const char *script : invalid_scripts)
		{
		g_autofree gchar *result = lua_callvalue(nullptr, "", script);
		ASSERT_NE(result, nullptr);
		EXPECT_TRUE(g_str_has_prefix(result, "Error running lua script:"));
		}
	g_autofree gchar *number = lua_callvalue(nullptr, "", "return 42");
	EXPECT_STREQ(number, "42");
	g_autofree gchar *text = lua_callvalue(nullptr, "", "return 'recovered'");
	EXPECT_STREQ(text, "recovered");
}

TEST_F(Lua, ResultsDoNotAccumulateOnStack)
{
	g_autofree gchar *setup = lua_callvalue(nullptr, "", "weak_results = setmetatable({}, {__mode='v'})");
	for (int i = 0; i < 100; ++i)
		{
		g_autofree gchar *result = lua_callvalue(nullptr, "", "local t = {}; weak_results[#weak_results + 1] = t; return t, 'ok'");
		EXPECT_STREQ(result, "ok");
		g_autofree gchar *error = lua_callvalue(nullptr, "", "local t = {}; weak_results[#weak_results + 1] = t; error(t)");
		}
	g_autofree gchar *remaining = lua_callvalue(nullptr, "", "collectgarbage('collect'); local n = 0; for k,v in pairs(weak_results) do n = n + 1 end; return n");
	EXPECT_STREQ(remaining, "0");
}

TEST_F(Lua, RetainedObjectsOwnFileReferences)
{
	auto file = FileData::new_simple("/tmp/geeqie-lua-lifetime.jpg");
	const int initial_refs = file->ref;
	g_autofree gchar *saved = lua_callvalue(file, "", "saved_image = Image; saved_exif = Image:get_exif(); return Image:get_path()");
	EXPECT_STREQ(saved, file->path);
	EXPECT_EQ(file->ref, initial_refs + 2);
	g_autofree gchar *retained = lua_callvalue(nullptr, "", "collectgarbage('collect'); return saved_image:get_path()");
	EXPECT_STREQ(retained, file->path);
	g_autofree gchar *released = lua_callvalue(nullptr, "", "saved_image = nil; saved_setter = nil; saved_exif = nil; Image = nil; collectgarbage('collect')");
	EXPECT_EQ(file->ref, initial_refs);
}

TEST_F(Lua, RetainedExifSurvivesCacheEviction)
{
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-lua-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *path = g_build_filename(directory, "image.jpg", nullptr);
	struct Cleanup
	{
		const char *path;
		const char *directory;
		~Cleanup() { g_unlink(path); g_rmdir(directory); }
	} cleanup{path, directory};
	gsize size = 0;
	g_autofree guchar *data = g_base64_decode("/9j/4AAQSkZJRgABAQAAAQABAAD/4QCkRXhpZgAATU0AKgAAAAgABQEaAAUAAAABAAAASgEbAAUAAAABAAAAUgEoAAMAAAABAAEAAAITAAMAAAABAAEAAIdpAAQAAAABAAAAWgAAAAAAAAABAAAAAQAAAAEAAAABAAWIJwADAAAAAQDIAACQAAAHAAAABDAyMzKRAQAHAAAABAECAwCgAAAHAAAABDAxMDCgAQADAAAAAf//AAAAAAAA/9sAQwADAgICAgIDAgICAwMDAwQGBAQEBAQIBgYFBgkICgoJCAkJCgwPDAoLDgsJCQ0RDQ4PEBAREAoMEhMSEBMPEBAQ/8AACwgAIAAgAQERAP/EABUAAQEAAAAAAAAAAAAAAAAAAAAJ/8QAFBABAAAAAAAAAAAAAAAAAAAAAP/aAAgBAQAAPwCqYAAAAD//2Q==", &size);
	ASSERT_TRUE(g_file_set_contents(path, reinterpret_cast<const char *>(data), size, nullptr));
	auto file = FileData::new_simple(path);
	g_autofree gchar *first = lua_callvalue(file, "", "saved_exif = Image:get_exif(); return saved_exif:get_datum('Exif.Photo.ISOSpeedRatings')");
	EXPECT_STREQ(first, "200");
	for (int i = 0; i < 8; ++i)
		{
		g_autofree gchar *other_path = g_strdup_printf("%s/absent-%d.jpg", directory, i);
		auto other = FileData::new_simple(other_path);
		exif_read_fd(other);
		}
	EXPECT_EQ(file->exif, nullptr);
	g_autofree gchar *retained = lua_callvalue(nullptr, "", "collectgarbage('collect'); return saved_exif:get_datum('Exif.Photo.ISOSpeedRatings')");
	EXPECT_STREQ(retained, "200");
}

TEST_F(Lua, ReadsPendingMetadata)
{
	auto file = FileData::new_simple("/tmp/geeqie-lua-metadata.jpg");
	struct Cleanup
	{
		FileData *file;
		~Cleanup() { metadata_write_queue_remove(file); }
	} cleanup{file};
	metadata_write_string(file, "Xmp.dc.title", "Field notes");
	metadata_write_string(file, COMMENT_KEY, "A description");
	metadata_write_string(file, RATING_KEY, "-1");
	metadata_write_string(file, ORIENTATION_KEY, "6");
	GList *keywords = nullptr;
	keywords = g_list_append(keywords, const_cast<char *>("Nature"));
	keywords = g_list_append(keywords, const_cast<char *>("Birds"));
	metadata_write_list(file, KEYWORD_KEY, keywords);
	g_list_free(keywords);
	g_autofree gchar *result = lua_callvalue(file, "", "return Image:get_title() .. '|' .. Image:get_comment() .. '|' .. Image:get_rating() .. '|' .. table.concat(Image:get_keywords(), ',') .. '|' .. Image:get_orientation()");
	EXPECT_STREQ(result, "Field notes|A description|-1|Nature,Birds|6");
	file->user_orientation = 3;
	g_autofree gchar *orientation = lua_callvalue(file, "", "return Image:get_orientation()");
	EXPECT_STREQ(orientation, "3");
	metadata_write_string(file, RATING_KEY, "invalid");
	g_autofree gchar *invalid = lua_callvalue(file, "", "return Image:get_rating() == nil and 'ok' or 'bad'");
	EXPECT_STREQ(invalid, "ok");
}

TEST_F(Lua, MissingMetadataAndImageInformation)
{
	auto file = FileData::new_simple("/does/not/exist/geeqie-lua-missing.jpg");
	g_autofree gchar *result = lua_callvalue(file, "", "assert(Image:get_title() == nil); assert(Image:get_comment() == nil); assert(#Image:get_keywords() == 0); assert(Image:get_rating() == 0); assert(Image:get_orientation() == 1); assert(Image:get_dimensions() == nil); assert(Image:get_format() == nil); return 'ok'");
	EXPECT_STREQ(result, "ok");
}

TEST_F(Lua, ProbesImageDimensionsAndFormat)
{
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-lua-image-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *path = g_build_filename(directory, "image.png", nullptr);
	struct Cleanup
	{
		const char *path;
		const char *directory;
		~Cleanup() { g_unlink(path); g_rmdir(directory); }
	} cleanup{path, directory};
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 24, 16);
	gdk_pixbuf_fill(pixels, 0x123456ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
	auto file = FileData::new_simple(path);
	g_autofree gchar *result = lua_callvalue(file, "", "local w,h = Image:get_dimensions(); return w .. 'x' .. h .. ':' .. Image:get_format()");
	EXPECT_STREQ(result, "24x16:png");
	file->user_orientation = 6;
	file->pixbuf = GDK_PIXBUF(g_object_ref(pixels));
	g_autofree gchar *cached = lua_callvalue(file, "", "local w,h = Image:get_dimensions(); return w .. 'x' .. h");
	EXPECT_STREQ(cached, "24x16");
	g_clear_object(&file->pixbuf);
}

class LuaActions : public Lua
{
protected:
	void SetUp() override
	{
		Lua::SetUp();
		directory = g_build_filename(get_rc_dir(), "lua", "actions", nullptr);
		ASSERT_EQ(g_mkdir_with_parents(directory, 0700), 0);
		g_autofree gchar *uuid = g_uuid_string_random();
		file = g_strdup_printf("test-%s with spaces.lua", uuid);
		path = g_build_filename(directory, file, nullptr);
		ASSERT_TRUE(g_file_set_contents(path, "return nil", -1, nullptr));
	}

	void TearDown() override
	{
		Lua::TearDown();
		if (path) g_unlink(path);
		g_free(path);
		g_free(file);
		g_free(directory);
	}

	gchar *directory = nullptr;
	gchar *file = nullptr;
	gchar *path = nullptr;
};

TEST_F(LuaActions, SelectionAndCollectionAreOrderedSnapshots)
{
	auto first = FileData::new_simple("/tmp/first.jpg");
	auto second = FileData::new_simple("/tmp/second.jpg");
	g_autoptr(CollectionData) collection = collection_new(nullptr);
	ASSERT_TRUE(collection_add_unchecked(collection, second, FALSE));
	ASSERT_TRUE(collection_add_unchecked(collection, first, FALSE));
	g_autoptr(FileDataList) selection = g_list_append(nullptr, file_data_ref(first));
	selection = g_list_append(selection, file_data_ref(second));
	ASSERT_TRUE(g_file_set_contents(path, "assert(#Selection == 2 and #Collection == 2); return Image:get_name() .. ':' .. Selection[1]:get_name() .. ',' .. Selection[2]:get_name() .. ':' .. Collection[1]:get_name() .. ',' .. Collection[2]:get_name()", -1, nullptr));
	g_autoptr(GError) error = nullptr;
	g_autofree gchar *result = lua_run_action(first, file, selection, collection, &error);
	ASSERT_EQ(error, nullptr);
	EXPECT_STREQ(result, "first.jpg:first.jpg,second.jpg:second.jpg,first.jpg");
	g_autofree gchar *display = lua_callvalue(first, "", "return #Selection .. ':' .. #Collection");
	EXPECT_STREQ(display, "0:0");
}

TEST_F(LuaActions, EmptyContextAndErrors)
{
	ASSERT_TRUE(g_file_set_contents(path, "assert(#Selection == 0 and #Collection == 0)", -1, nullptr));
	g_autoptr(GError) error = nullptr;
	g_autofree gchar *result = lua_run_action(nullptr, file, nullptr, nullptr, &error);
	EXPECT_EQ(error, nullptr);
	EXPECT_STREQ(result, "");
	ASSERT_TRUE(g_file_set_contents(path, "error('action failed')", -1, nullptr));
	g_autofree gchar *failed = lua_run_action(nullptr, file, nullptr, nullptr, &error);
	ASSERT_NE(error, nullptr);
	EXPECT_NE(g_strstr_len(error->message, -1, "action failed"), nullptr);
	g_clear_error(&error);
	g_autofree gchar *invalid = lua_run_action(nullptr, "../escape.lua", nullptr, nullptr, &error);
	EXPECT_NE(error, nullptr);
}

TEST_F(LuaActions, EditsUseNormalMetadataAndMarkPaths)
{
	auto image = FileData::new_simple("/tmp/geeqie-lua-edit.jpg");
	struct Cleanup
	{
		FileData *image;
		~Cleanup()
		{
			metadata_write_queue_remove(image);
			file_data_set_mark(image, 0, FALSE);
			file_data_set_mark(image, FILEDATA_MARKS_SIZE - 1, FALSE);
		}
	} cleanup{image};
	ASSERT_TRUE(g_file_set_contents(path, "assert(Image:set_keywords({'Nature', 'Birds'})); assert(Image:set_rating(-1)); assert(Image:set_mark(1, true)); assert(Image:set_mark(10, true)); return table.concat(Image:get_keywords(), ',') .. ':' .. Image:get_rating() .. ':' .. math.floor(Image:get_marks())", -1, nullptr));
	g_autoptr(GError) error = nullptr;
	g_autofree gchar *result = lua_run_action(image, file, nullptr, nullptr, &error);
	ASSERT_EQ(error, nullptr);
	EXPECT_STREQ(result, "Nature,Birds:-1:513");
	ASSERT_NE(image->modified_xmp, nullptr);
	EXPECT_TRUE(g_hash_table_contains(image->modified_xmp, KEYWORD_KEY));
	EXPECT_TRUE(g_hash_table_contains(image->modified_xmp, RATING_KEY));
	EXPECT_TRUE(file_data_get_mark(image, 0));
	EXPECT_TRUE(file_data_get_mark(image, FILEDATA_MARKS_SIZE - 1));
	ASSERT_TRUE(g_file_set_contents(path, "Image:set_keywords({}); Image:set_rating(0); Image:set_mark(1, false); Image:set_mark(10, false); return #Image:get_keywords() .. ':' .. Image:get_rating() .. ':' .. math.floor(Image:get_marks())", -1, nullptr));
	g_autofree gchar *cleared = lua_run_action(image, file, nullptr, nullptr, &error);
	EXPECT_EQ(error, nullptr);
	EXPECT_STREQ(cleared, "0:0:0");
}

TEST_F(LuaActions, ClearedKeywordsOverrideLegacyMetadata)
{
	g_autofree gchar *image_path = g_strconcat(path, ".jpg", nullptr);
	auto image = FileData::new_simple(image_path);
	g_autofree gchar *cache_directory = cache_create_location(CacheType::METADATA, image_path);
	ASSERT_NE(cache_directory, nullptr);
	g_autofree gchar *cache_path = cache_get_location(CacheType::METADATA, image_path);
	struct Cleanup
	{
		FileData *image;
		const char *cache_path;
		~Cleanup() { metadata_write_queue_remove(image); g_unlink(cache_path); }
	} cleanup{image, cache_path};
	ASSERT_TRUE(g_file_set_contents(cache_path, "[keywords]\nOriginal\n", -1, nullptr));
	g_autofree gchar *original = lua_callvalue(image, "", "return table.concat(Image:get_keywords(), ',')");
	EXPECT_STREQ(original, "Original");
	ASSERT_TRUE(g_file_set_contents(path, "Image:set_keywords({}); return #Image:get_keywords()", -1, nullptr));
	g_autoptr(GError) error = nullptr;
	g_autofree gchar *result = lua_run_action(image, file, nullptr, nullptr, &error);
	EXPECT_EQ(error, nullptr);
	EXPECT_STREQ(result, "0");
}

TEST_F(LuaActions, RejectsInvalidEditsWithoutChangingTheFile)
{
	auto image = FileData::new_simple("/tmp/geeqie-lua-invalid-edit.jpg");
	const char *scripts[] = {
		"Image:set_rating(0/0)", "Image:set_rating(math.huge)", "Image:set_rating(-2)", "Image:set_rating(6)", "Image:set_rating(2.5)", "Image:set_rating('3')",
		"Image:set_mark(0, true)", "Image:set_mark(11, true)", "Image:set_mark(1.5, true)", "Image:set_mark(1, 'false')",
		"Image:set_keywords('Nature')", "Image:set_keywords({'valid', 42})", "Image:set_keywords({[2]='hole'})",
		"Image:set_keywords({name='keyword'})", "Image:set_keywords({''})", "Image:set_keywords({'bad' .. string.char(0)})",
		"Image:set_keywords({string.char(255)})"
	};
	for (const char *script : scripts)
		{
		SCOPED_TRACE(script);
		ASSERT_TRUE(g_file_set_contents(path, script, -1, nullptr));
		g_autoptr(GError) error = nullptr;
		g_autofree gchar *result = lua_run_action(image, file, nullptr, nullptr, &error);
		EXPECT_NE(error, nullptr);
		g_autofree gchar *readonly = lua_callvalue(image, "", "Image:set_rating(4)");
		EXPECT_NE(g_strstr_len(readonly, -1, "only allowed in Lua script actions"), nullptr);
		EXPECT_EQ(image->modified_xmp, nullptr);
		EXPECT_EQ(image->marks, 0);
		}
}

TEST_F(LuaActions, DisplayScriptsCannotEditRetainedObjectsOrReuseSetters)
{
	auto image = FileData::new_simple("/tmp/geeqie-lua-read-only.jpg");
	ASSERT_TRUE(g_file_set_contents(path, "saved_image = Image; saved_setter = Image.set_rating", -1, nullptr));
	g_autoptr(GError) error = nullptr;
	g_autofree gchar *saved = lua_run_action(image, file, nullptr, nullptr, &error);
	ASSERT_EQ(error, nullptr);
	const char *scripts[] = {"Image:set_keywords({'forbidden'})", "Image:set_rating(5)", "Image:set_mark(1, true)", "saved_setter(saved_image, 5)"};
	for (const char *script : scripts)
		{
		g_autofree gchar *result = lua_callvalue(image, "", script);
		ASSERT_NE(result, nullptr);
		EXPECT_NE(g_strstr_len(result, -1, "only allowed in Lua script actions"), nullptr);
		EXPECT_EQ(image->modified_xmp, nullptr);
		EXPECT_EQ(image->marks, 0);
		}
}

TEST_F(LuaActions, NestedDisplayCallbacksStayReadOnlyAndRestoreActionContext)
{
	auto image = FileData::new_simple("/tmp/geeqie-lua-nested-edit.jpg");
	struct State
	{
		FileData *image;
		int callbacks = 0;
		bool denied = true;
	} state{image};
	const auto notify = +[](FileData *fd, NotifyType type, gpointer data)
		{
		auto *state = static_cast<State *>(data);
		if (fd != state->image || !(type & NOTIFY_METADATA)) return;
		++state->callbacks;
		g_autofree gchar *result = lua_callvalue(fd, "", "Image:set_mark(1, true)");
		state->denied = state->denied && g_strstr_len(result, -1, "only allowed in Lua script actions");
		};
	ASSERT_TRUE(file_data_register_notify_func(notify, &state, NOTIFY_PRIORITY_LOW));
	struct Cleanup
	{
		FileData::NotifyFunc notify;
		State *state;
		~Cleanup()
		{
			file_data_unregister_notify_func(notify, state);
			metadata_write_queue_remove(state->image);
		}
	} cleanup{notify, &state};
	g_autoptr(FileDataList) selection = g_list_append(nullptr, file_data_ref(image));
	ASSERT_TRUE(g_file_set_contents(path, "Image:set_rating(2); assert(#Selection == 1); Selection[1]:set_keywords({'After callback'}); return 'ok'", -1, nullptr));
	g_autoptr(GError) error = nullptr;
	g_autofree gchar *result = lua_run_action(image, file, selection, nullptr, &error);
	EXPECT_EQ(error, nullptr);
	EXPECT_STREQ(result, "ok");
	EXPECT_EQ(state.callbacks, 2);
	EXPECT_TRUE(state.denied);
	EXPECT_EQ(image->marks, 0);
	g_autofree gchar *readonly = lua_callvalue(image, "", "Image:set_rating(5)");
	EXPECT_NE(g_strstr_len(readonly, -1, "only allowed in Lua script actions"), nullptr);
}

TEST_F(LuaActions, ShortcutOverridesSurviveConfigurationReload)
{
	g_autofree gchar *accels_path = accels_ini_filename();
	g_autofree gchar *previous = nullptr;
	gsize previous_size = 0;
	if (g_file_get_contents(accels_path, &previous, &previous_size, nullptr) && previous_size != 0)
		GTEST_SKIP() << "Requires an unused shortcut configuration";
	std::string detailed;
	for (const auto &script : lua_actions_list())
		{
		if (script.file == file) detailed = "win." + script.id;
		}
	ASSERT_FALSE(detailed.empty());
	struct Cleanup
	{
		const char *path;
		const char *contents;
		gsize size;
		~Cleanup()
		{
			if (contents) g_file_set_contents(path, contents, size, nullptr);
			else g_unlink(path);
			accel_map_load_merged();
		}
	} cleanup{accels_path, previous, previous_size};
	ASSERT_TRUE(update_modified_shortcut(detailed.c_str(), "<Control>F12"));
	accel_map_load_merged();
	auto *keys = get_keyfile_merged();
	ASSERT_NE(keys, nullptr);
	g_autofree gchar *shortcut = g_key_file_get_string(keys, detailed.c_str(), "accels", nullptr);
	EXPECT_STREQ(shortcut, "<Control>F12");
}

TEST_F(LuaActions, DiscoveryAndWindowActionActivation)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	std::string id;
	for (const auto &script : lua_actions_list())
		{
		if (script.file == file) id = script.id;
		}
	ASSERT_FALSE(id.empty());
	ASSERT_TRUE(g_file_set_contents(path, "test_action_ran = #Selection == 0 and #Collection == 0", -1, nullptr));
	g_autoptr(GtkApplication) app = gtk_application_new(nullptr, G_APPLICATION_NON_UNIQUE);
	ASSERT_TRUE(g_application_register(G_APPLICATION(app), nullptr, nullptr));
	LayoutWindow layout{};
	layout.window = gtk_application_window_new(app);
	g_autoptr(GMenu) menu = g_menu_new();
	if (!get_keyfile_merged()) accel_map_load_merged();
	auto *keys = get_keyfile_merged();
	ASSERT_NE(keys, nullptr);
	const std::string detailed = "win." + id;
	const char *shortcut[] = {"<Control><Shift>F12"};
	g_key_file_set_string_list(keys, detailed.c_str(), "accels", shortcut, 1);
	lua_actions_setup(&layout, menu);
	g_auto(GStrv) accels = gtk_application_get_accels_for_action(app, detailed.c_str());
	ASSERT_NE(accels, nullptr);
	EXPECT_STREQ(accels[0], "<Shift><Control>F12");
	g_key_file_remove_group(keys, detailed.c_str(), nullptr);
	EXPECT_GT(g_menu_model_get_n_items(G_MENU_MODEL(menu)), 0);
	ASSERT_TRUE(g_action_group_has_action(G_ACTION_GROUP(layout.window), id.c_str()));
	g_action_group_activate_action(G_ACTION_GROUP(layout.window), id.c_str(), nullptr);
	g_autofree gchar *ran = lua_callvalue(nullptr, "", "return test_action_ran and 'yes' or 'no'");
	EXPECT_STREQ(ran, "yes");
	g_unlink(path);
	lua_actions_setup(&layout, nullptr);
	EXPECT_FALSE(g_action_group_has_action(G_ACTION_GROUP(layout.window), id.c_str()));
	g_auto(GStrv) removed_accels = gtk_application_get_accels_for_action(app, detailed.c_str());
	EXPECT_EQ(removed_accels[0], nullptr);
	gtk_window_destroy(GTK_WINDOW(layout.window));
}

} // namespace

#endif // HAVE_LUA
