/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "config.h"

#if HAVE_LUA

#include "gtest/gtest.h"

#include <glib.h>
#include <glib/gstdio.h>

#include "exif.h"

#include "filedata.h"
#include "glua.h"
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
		g_autofree gchar *result = lua_callvalue(nullptr, "", "Image = nil; saved_image = nil; saved_exif = nil; weak_results = nil; collectgarbage('collect')");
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
	g_autofree gchar *released = lua_callvalue(nullptr, "", "saved_image = nil; saved_exif = nil; Image = nil; collectgarbage('collect')");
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

} // namespace

#endif // HAVE_LUA
