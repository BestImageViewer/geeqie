/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "config.h"

#if HAVE_LUA

#include "gtest/gtest.h"

#include <glib.h>
#include <glib/gstdio.h>

#include "exif.h"
#include "filedata.h"
#include "glua.h"
#include "metadata.h"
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

} // namespace

#endif // HAVE_LUA
