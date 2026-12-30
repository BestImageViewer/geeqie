/*
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Author: Klaus Ethgen
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE
#endif

#include "glua.h"

#include <unistd.h>

#include <cmath>
#include <cstring>
#include <ctime>
#include <utility>

#include <glib.h>
#include <lua.hpp>

#include "collect.h"
#include "exif.h"
#include "filedata.h"
#include "geometry.h"
#include "image-load.h"
#include "main-defines.h"
#include "main.h"
#include "metadata.h"
#include "ui-fileops.h"
#include "win32-compat.h"

struct ExifData;

/**
 * @file
 * User API consists of the following namespaces:
 *
 * @link image_methods Image:@endlink basic image information
 *
 * <b>Selection</b> and <b>Collection</b>: arrays of image objects for actions
 *
 * @link exif_methods <exif-structure>:get_datum() @endlink get single exif parameter
 *
 */

static lua_State *L; /** The LUA object needed for all operations (NOTE: That is
		       * a upper-case variable to match the documentation!) */

// Write access belongs to an invocation, never to a retained Lua object.
static bool lua_action_writes_enabled = false;
static unsigned lua_call_depth = 0;

/* Taking that definition from lua 5.1 source */
#if defined(LUA_VERSION_NUM) && LUA_VERSION_NUM >= 502
static int luaL_typerror(lua_State *L, int narg, const char *tname)
{
	const char *msg = lua_pushfstring(L, "%s expected, got %s", tname, luaL_typename(L, narg));
	return luaL_argerror(L, narg, msg);
}

# define LUA_register_meta(L, meta) luaL_setfuncs(L, meta, 0);
# define LUA_register_global(L, string, func) \
	lua_newtable(L); \
	luaL_setfuncs(L, func, 0); \
	lua_pushvalue(L, -1); \
	lua_setglobal(L, string)
#else
# define LUA_register_meta(L, meta) luaL_register(L, NULL, meta)
# define LUA_register_global(L, string, func) luaL_register(L, string, func)
#endif

static FileData *lua_check_image(lua_State *L, int index)
{
	FileData **fd;
	luaL_checktype(L, index, LUA_TUSERDATA);
	fd = static_cast<FileData **>(luaL_checkudata(L, index, "Image")); // NOTRANSLATE: Lua API identifier or diagnostic.
	if (fd == nullptr || *fd == nullptr) luaL_typerror(L, index, "Image"); // NOTRANSLATE: Lua API identifier or diagnostic.
	return *fd;
}

/**
 * @brief Get exif structure of selected image
 * @param L
 * @returns An `ExifData` data structure containing the entire exif data
 *
 * To be used in conjunction with @link lua_exif_get_datum <exif-structure>:get_datum() @endlink
 */
static int lua_image_get_exif(lua_State *L)
{
	auto *fd = lua_check_image(L, 1);
	// EXIF belongs to the file cache; retain its file and resolve it on access.
	auto **exif_data = static_cast<FileData **>(lua_newuserdata(L, sizeof(FileData *)));
	*exif_data = file_data_ref(fd);
	luaL_getmetatable(L, "Exif"); // NOTRANSLATE: Lua API identifier or diagnostic.
	lua_setmetatable(L, -2);

	return 1;
}

/**
 * @brief Get full path of selected image
 * @param L
 * @returns char The full path of the file, including filename and extension
 *
 *
 */
static int lua_image_get_path(lua_State *L)
{
	FileData *fd;

	fd = lua_check_image(L, 1);
	lua_pushstring(L, fd->path);
	return 1;
}

/**
 * @brief Get full filename of selected image
 * @param L
 * @returns char The full filename including extension
 *
 *
 */
static int lua_image_get_name(lua_State *L)
{
	FileData *fd;

	fd = lua_check_image(L, 1);
	lua_pushstring(L, fd->name);
	return 1;
}

/**
 * @brief Get file extension of selected image
 * @param L
 * @returns char The file extension including preceding dot
 *
 *
 */
static int lua_image_get_extension(lua_State *L)
{
	FileData *fd;

	fd = lua_check_image(L, 1);
	lua_pushstring(L, fd->extension);
	return 1;
}

/**
 * @brief Get file date of selected image
 * @param L
 * @returns time_t The file date in Unix timestamp format.
 *
 * time_t - signed integer which represents the number of seconds since
 * the start of the Unix epoch: midnight UTC of January 1, 1970
 */
static int lua_image_get_date(lua_State *L)
{
	FileData *fd;

	fd = lua_check_image(L, 1);
	lua_pushnumber(L, fd->date);
	return 1;
}

/**
 * @brief Get file size of selected image
 * @param L
 * @returns integer The file size in bytes
 *
 *
 */
static int lua_image_get_size(lua_State *L)
{
	FileData *fd;

	fd = lua_check_image(L, 1);
	lua_pushnumber(L, fd->size);
	return 1;
}

/**
 * @brief Get marks of selected image
 * @param L
 * @returns unsigned integer Bit map of marks set
 *
 * Bit 0 == Mark 1 etc.
 *
 *
 */
static int lua_image_get_marks(lua_State *L)
{
	FileData *fd;

	fd = lua_check_image(L, 1);
	lua_pushnumber(L, file_data_get_marks(fd));
	return 1;
}

/** @brief Get keywords as a Lua array, including pending metadata edits. */
static int lua_image_get_keywords(lua_State *L)
{
	auto *fd = lua_check_image(L, 1);
	GList *keywords = metadata_read_list(fd, KEYWORD_KEY, METADATA_PLAIN);
	lua_newtable(L);
	int index = 1;
	for (auto *entry = keywords; entry; entry = entry->next)
		{
		lua_pushstring(L, static_cast<const char *>(entry->data));
		lua_rawseti(L, -2, index++);
		}
	g_list_free_full(keywords, g_free);
	return 1;
}

/** @brief Get the first plain-text metadata value, or nil if absent. */
static int lua_image_get_text(lua_State *L, const char *key)
{
	auto *fd = lua_check_image(L, 1);
	g_autofree gchar *value = metadata_read_string(fd, key, METADATA_PLAIN);
	lua_pushstring(L, value);
	return 1;
}

/** @brief Get the image title, including pending metadata edits. */
static int lua_image_get_title(lua_State *L)
{
	return lua_image_get_text(L, "Xmp.dc.title"); // NOTRANSLATE: Metadata key defined by the file format.
}

/** @brief Get the image description, including pending metadata edits. */
static int lua_image_get_comment(lua_State *L)
{
	return lua_image_get_text(L, COMMENT_KEY);
}

/** @brief Get the rating (-1 to 5), defaulting to 0 for an unrated image. */
static int lua_image_get_rating(lua_State *L)
{
	auto *fd = lua_check_image(L, 1);
	g_autofree gchar *value = metadata_read_string(fd, RATING_KEY, METADATA_PLAIN);
	if (!value)
		{
		lua_pushinteger(L, 0);
		return 1;
		}
	gchar *end = nullptr;
	const gint64 rating = g_ascii_strtoll(value, &end, 10);
	if (end == value || *end != '\0' || rating < -1 || rating > 5) lua_pushnil(L);
	else lua_pushinteger(L, rating);
	return 1;
}

/** @brief Get pixel width and height before orientation, or nil if unavailable. */
static int lua_image_get_dimensions(lua_State *L)
{
	auto *fd = lua_check_image(L, 1);
	GqSize dimensions;
	if (fd->pixbuf)
		{
		dimensions = {gdk_pixbuf_get_width(fd->pixbuf), gdk_pixbuf_get_height(fd->pixbuf)};
		}
	else if (!image_load_dimensions(fd, dimensions) || dimensions.width <= 0 || dimensions.height <= 0)
		{
		lua_pushnil(L);
		return 1;
		}
	lua_pushinteger(L, dimensions.width);
	lua_pushinteger(L, dimensions.height);
	return 2;
}

/** @brief Get effective EXIF orientation (1 to 8), including user rotation. */
static int lua_image_get_orientation(lua_State *L)
{
	auto *fd = lua_check_image(L, 1);
	guint64 orientation = fd->user_orientation;
	if (orientation < 1 || orientation > 8) orientation = metadata_read_int(fd, ORIENTATION_KEY, 1);
	if (orientation < 1 || orientation > 8) lua_pushnil(L);
	else lua_pushinteger(L, orientation);
	return 1;
}

/** @brief Get the loader's detected format name, or nil if unavailable. */
static int lua_image_get_format(lua_State *L)
{
	auto *fd = lua_check_image(L, 1);
	if (!fd->format_name)
		{
		// The default loader may not identify its format until after setup.
		g_autofree gchar *path = path_from_utf8(fd->path);
		auto *format = gdk_pixbuf_get_file_info(path, nullptr, nullptr);
		if (format)
			{
			g_autofree gchar *name = gdk_pixbuf_format_get_name(format);
			lua_pushstring(L, name);
			return 1;
			}
		GqSize dimensions;
		image_load_dimensions(fd, dimensions);
		}
	lua_pushstring(L, fd->format_name);
	return 1;
}

/** Require an explicitly invoked action before allowing a Geeqie edit. */
static void lua_check_write_access(lua_State *state)
{
	if (!lua_action_writes_enabled)
		luaL_error(state, "Geeqie edits are only allowed in Lua script actions"); // NOTRANSLATE: Lua API diagnostic.
}

static int lua_check_integer_range(lua_State *state, int index, int minimum, int maximum)
{
	luaL_checktype(state, index, LUA_TNUMBER);
	const lua_Number number = lua_tonumber(state, index);
	if (!std::isfinite(number) || number < minimum || number > maximum || number != static_cast<int>(number))
		luaL_argerror(state, index, "integer out of range"); // NOTRANSLATE: Lua API diagnostic.
	return static_cast<int>(number);
}

/** @brief Replace keywords through Geeqie's normal metadata write queue. */
static int lua_image_set_keywords(lua_State *state)
{
	lua_check_write_access(state);
	auto *fd = lua_check_image(state, 1);
	luaL_checktype(state, 2, LUA_TTABLE);
#if LUA_VERSION_NUM >= 502
	const size_t count = lua_rawlen(state, 2);
#else
	const size_t count = lua_objlen(state, 2);
#endif
	if (count > G_MAXINT) return luaL_argerror(state, 2, "too many keywords"); // NOTRANSLATE: Lua API diagnostic.
	// Validate the entire dense array before allocating a list or changing metadata.
	size_t entries = 0;
	lua_pushnil(state);
	while (lua_next(state, 2))
		{
		if (lua_type(state, -2) != LUA_TNUMBER || lua_type(state, -1) != LUA_TSTRING)
			return luaL_argerror(state, 2, "expected an array of keyword strings"); // NOTRANSLATE: Lua API diagnostic.
		const lua_Number key = lua_tonumber(state, -2);
		if (!std::isfinite(key) || key < 1 || key > count || key != static_cast<int>(key))
			return luaL_argerror(state, 2, "expected a dense keyword array"); // NOTRANSLATE: Lua API diagnostic.
		size_t length = 0;
		const char *keyword = lua_tolstring(state, -1, &length);
		if (!length || memchr(keyword, '\0', length) || !g_utf8_validate(keyword, length, nullptr))
			return luaL_argerror(state, 2, "keywords must be nonempty UTF-8 strings without NUL bytes"); // NOTRANSLATE: Lua API diagnostic.
		++entries;
		lua_pop(state, 1);
		}
	if (entries != count) return luaL_argerror(state, 2, "expected a dense keyword array"); // NOTRANSLATE: Lua API diagnostic.
	GList *keywords = nullptr;
	for (size_t i = 1; i <= count; ++i)
		{
		lua_rawgeti(state, 2, i);
		keywords = g_list_prepend(keywords, g_strdup(lua_tostring(state, -1)));
		lua_pop(state, 1);
		}
	keywords = g_list_reverse(keywords);
	const gboolean queued = metadata_write_list(fd, KEYWORD_KEY, keywords);
	g_list_free_full(keywords, g_free);
	lua_pushboolean(state, queued);
	return 1;
}

/** @brief Queue a rating (-1 rejected, 0 unrated, 1 to 5 stars). */
static int lua_image_set_rating(lua_State *state)
{
	lua_check_write_access(state);
	auto *fd = lua_check_image(state, 1);
	const int rating = lua_check_integer_range(state, 2, -1, 5);
	// metadata_write_int() is unsigned; preserve the rejected rating as -1.
	g_autofree gchar *value = g_strdup_printf("%d", rating);
	lua_pushboolean(state, metadata_write_string(fd, RATING_KEY, value));
	return 1;
}

/** @brief Set one mark using one-based mark numbers (1 to 10). */
static int lua_image_set_mark(lua_State *state)
{
	lua_check_write_access(state);
	auto *fd = lua_check_image(state, 1);
	const int mark = lua_check_integer_range(state, 2, 1, FILEDATA_MARKS_SIZE);
	luaL_checktype(state, 3, LUA_TBOOLEAN);
	file_data_set_mark(fd, mark - 1, lua_toboolean(state, 3));
	lua_pushboolean(state, TRUE);
	return 1;
}

static ExifData *lua_check_exif(lua_State *L, int index)
{
	auto **fd = static_cast<FileData **>(luaL_checkudata(L, index, "Exif")); // NOTRANSLATE: Lua API identifier or diagnostic.
	if (!*fd) luaL_typerror(L, index, "Exif"); // NOTRANSLATE: Lua API identifier or diagnostic.
	return exif_read_fd(*fd);
}

/**
 * @brief Interface for EXIF data
 * @param L
 * @returns <i>return</i> A single exif tag extracted from a structure output by the @link lua_image_get_exif Image:get_exif() @endlink command
 *
 * e.g. \n
 * exif_structure = Image:get_exif(); \n
 * DateTimeDigitized = exif_structure:get_datum("Exif.Photo.DateTimeDigitized");
 *
 * Where <i>return</i> is: \n
 * Exif.Photo.DateTimeOriginal = signed integer time_t \n
 * Exif.Photo.DateTimeDigitized = signed integer time_t \n
 * otherwise char
 *
 */
static int lua_exif_get_datum(lua_State *L)
{
	const gchar *key;
	ExifData *exif;

	exif = lua_check_exif(L, 1);
	key = luaL_checkstring(L, 2);
	if (key == nullptr || key[0] == '\0')
		{
		lua_pushnil(L);
		return 1;
		}
	if (!exif)
		{
		lua_pushnil(L);
		return 1;
		}

	g_autofree gchar *value = exif_get_data_as_text(exif, key);

	if (strcmp(key, "Exif.Photo.DateTimeDigitized") == 0 || // NOTRANSLATE: Metadata key defined by the file format.
	    strcmp(key, "Exif.Photo.DateTimeOriginal") == 0) // NOTRANSLATE: Metadata key defined by the file format.
		{
		std::tm tm{};
		if (value && strptime(value, "%Y:%m:%d %H:%M:%S", &tm))
			{
			const time_t datetime = mktime(&tm);
			lua_pushnumber(L, datetime);
			return 1;
			}

		lua_pushnil(L);
		return 1;
		}
	lua_pushstring(L, value);
	return 1;
}

/**
 * @brief  <b>Image:</b> metatable and methods \n
 * Call by e.g. \n
 * path_name = @link lua_image_get_path Image:getpath() @endlink \n
 * where the keyword <b>Image</b> represents the currently selected image
 */
static const luaL_Reg image_methods[] = {
		{"get_path", lua_image_get_path},
		{"get_name", lua_image_get_name},
		{"get_extension", lua_image_get_extension},
		{"get_date", lua_image_get_date},
		{"get_size", lua_image_get_size},
		{"get_exif", lua_image_get_exif},
		{"get_marks", lua_image_get_marks},
		{"get_keywords", lua_image_get_keywords},
		{"get_rating", lua_image_get_rating},
		{"get_title", lua_image_get_title},
		{"get_comment", lua_image_get_comment},
		{"get_dimensions", lua_image_get_dimensions},
		{"get_orientation", lua_image_get_orientation},
		{"get_format", lua_image_get_format},
		{"set_keywords", lua_image_set_keywords},
		{"set_rating", lua_image_set_rating},
		{"set_mark", lua_image_set_mark},
		{nullptr, nullptr}
};

/**
 * @brief  <b>exif:</b> table and methods \n
 * Call by e.g. \n
 * @link lua_exif_get_datum <exif-structure>:get_datum() @endlink \n
 * where <exif-structure> is the output of @link lua_image_get_exif Image:get_exif() @endlink
 *
 * exif_structure = Image:get_exif(); \n
 * DateTimeDigitized = exif_structure:get_datum("Exif.Photo.DateTimeDigitized");
 */
static const luaL_Reg exif_methods[] = {
		{"get_datum", lua_exif_get_datum},
		{nullptr, nullptr}
};

/** Release the file reference owned by an Image or Exif userdata. */
static int lua_file_gc(lua_State *L, const char *type)
{
	auto **fd = static_cast<FileData **>(luaL_checkudata(L, 1, type));
	if (*fd)
		{
		file_data_unref(*fd);
		*fd = nullptr;
		}
	return 0;
}

/**
 * @brief Initialize the lua interpreter.
 */
void lua_init()
{
	if (L) return;
	L = luaL_newstate();
	if (!L) return;
	luaL_openlibs(L); /* Open all libraries for lua programs */

	/* Now create custom methodes to do something */
	static const luaL_Reg image_meta_methods[] = {
			{"__gc", +[](lua_State *state) { return lua_file_gc(state, "Image"); }}, // NOTRANSLATE: Lua API identifier.
			{nullptr, nullptr}
	};

	static const luaL_Reg exif_meta_methods[] = {
			{"__gc", +[](lua_State *state) { return lua_file_gc(state, "Exif"); }}, // NOTRANSLATE: Lua API identifier.
			{nullptr, nullptr}
	};

	LUA_register_global(L, "Image", image_methods); // NOTRANSLATE: Lua API identifier or diagnostic.
	luaL_newmetatable(L, "Image"); // NOTRANSLATE: Lua API identifier or diagnostic.
	LUA_register_meta(L, image_meta_methods);
	lua_pushliteral(L, "__index");
	lua_pushvalue(L, -3);
	lua_settable(L, -3);
	lua_pushliteral(L, "__metatable");
	lua_pushvalue(L, -3);
	lua_settable(L, -3);
	lua_pop(L, 1);
	lua_pop(L, 1);

	LUA_register_global(L, "Exif", exif_methods); // NOTRANSLATE: Lua API identifier or diagnostic.
	luaL_newmetatable(L, "Exif"); // NOTRANSLATE: Lua API identifier or diagnostic.
	LUA_register_meta(L, exif_meta_methods);
	lua_pushliteral(L, "__index");
	lua_pushvalue(L, -3);
	lua_settable(L, -3);
	lua_pushliteral(L, "__metatable");
	lua_pushvalue(L, -3);
	lua_settable(L, -3);
	lua_pop(L, 1);
	lua_pop(L, 1);
}

/** Push an image object holding its own reference to the file. */
static void lua_push_image(lua_State *state, FileData *fd)
{
	auto **image_data = static_cast<FileData **>(lua_newuserdata(state, sizeof(FileData *)));
	*image_data = file_data_ref(fd);
	luaL_getmetatable(state, "Image"); // NOTRANSLATE: Lua API identifier.
	lua_setmetatable(state, -2);
}

/**
 * @brief Call a lua function to get a single value.
 */
static gchar *lua_execute(FileData *fd, const gchar *file, const gchar *function, GList *selection, CollectionData *collection, GError **error, bool allow_writes)
{
	if (!L || !file) return g_strdup("");
	const int stack_top = lua_gettop(L);
	struct StackRestore
	{
		lua_State *state;
		int top;
		bool previous_writes;
		bool nested;
		int globals[3];
		~StackRestore()
		{
			lua_settop(state, top);
			if (nested)
				{
				const char *names[] = {"Image", "Selection", "Collection"}; // NOTRANSLATE: Lua API identifiers.
				for (int i = 0; i < 3; ++i)
					{
					if (globals[i] == LUA_REFNIL) lua_pushnil(state);
					else lua_rawgeti(state, LUA_REGISTRYINDEX, globals[i]);
					lua_setglobal(state, names[i]);
					luaL_unref(state, LUA_REGISTRYINDEX, globals[i]);
					}
				}
			lua_action_writes_enabled = previous_writes;
			--lua_call_depth;
		}
	} restore{L, stack_top, lua_action_writes_enabled, lua_call_depth != 0, {LUA_NOREF, LUA_NOREF, LUA_NOREF}};
	++lua_call_depth;
	lua_action_writes_enabled = allow_writes;
	if (restore.nested)
		{
		const char *names[] = {"Image", "Selection", "Collection"}; // NOTRANSLATE: Lua API identifiers.
		for (int i = 0; i < 3; ++i)
			{
			lua_getglobal(L, names[i]);
			restore.globals[i] = luaL_ref(L, LUA_REGISTRYINDEX);
			}
		}

	g_autofree gchar *path = nullptr;
	if (file[0] != '\0')
		{
		path = g_build_filename(get_rc_dir(), "lua", file, NULL);
		if (access(path, R_OK) == -1)
			{
			g_free(path);
			path = g_build_filename(gq_bindir, file, NULL);
			if (access(path, R_OK) == -1)
				{
				g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "Lua script not found or unreadable"); // NOTRANSLATE: Lua diagnostic.
				return g_strdup("");
				}
			}
		}
	else if (!function) return g_strdup("");

	// Each call receives fresh arrays. Display scripts get empty context arrays.
	lua_newtable(L);
	int index = 1;
	for (auto *work = selection; work; work = work->next)
		{
		lua_push_image(L, static_cast<FileData *>(work->data));
		lua_rawseti(L, -2, index++);
		}
	lua_setglobal(L, "Selection"); // NOTRANSLATE: Lua API identifier.
	lua_newtable(L);
	if (collection)
		{
		const auto add_to_lua = [index = 1](CollectInfo *ci) mutable
			{
			lua_push_image(L, ci->fd);
			lua_rawseti(L, -2, index++);
			};
		collection_list_foreach(collection, add_to_lua);
		}
	lua_setglobal(L, "Collection"); // NOTRANSLATE: Lua API identifier.
	lua_push_image(L, fd);
	lua_setglobal(L, "Image"); // NOTRANSLATE: Lua API identifier.

	gint result;
	if (file[0] == '\0')
		{
		result = luaL_dostring(L, function);
		}
	else
		{
		result = luaL_dofile(L, path);
		}

	if (result)
		{
		const char *message = lua_isstring(L, -1) ? lua_tostring(L, -1) : "non-string error"; // NOTRANSLATE: Lua diagnostic.
		g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, message);
		return g_strdup_printf("Error running lua script: %s", message); // NOTRANSLATE: Lua diagnostic.
		}

	if (lua_gettop(L) == stack_top || lua_isnil(L, -1)) return g_strdup("");
	if (!lua_isstring(L, -1))
		{
		g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "Expected a string or number result"); // NOTRANSLATE: Lua diagnostic.
		return g_strdup("Error running lua script: expected a string or number result"); // NOTRANSLATE: Lua API identifier or diagnostic.
		}

	gchar *data = g_strdup(lua_tostring(L, -1));
	g_autoptr(GError) conversion_error = nullptr;
	g_autofree gchar *tmp = g_locale_to_utf8(data, strlen(data), nullptr, nullptr, &conversion_error);
	if (conversion_error)
		{
		log_printf("Error converting lua output from locale to UTF-8: %s\n", conversion_error->message); // NOTRANSLATE: Diagnostic message.
		}
	else
		{
		std::swap(data, tmp);
		}
	return data;
}

gchar *lua_callvalue(FileData *fd, const gchar *file, const gchar *function)
{
	return lua_execute(fd, file, function, nullptr, nullptr, nullptr, false);
}

gchar *lua_run_action(FileData *fd, const gchar *file, GList *selection, CollectionData *collection, GError **error)
{
	if (!file || !*file || strchr(file, '/') || strchr(file, '\\') || !g_str_has_suffix(file, ".lua"))
		{
		g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Invalid Lua action filename"); // NOTRANSLATE: Lua diagnostic.
		return g_strdup("");
		}
	g_autofree gchar *path = g_build_filename("actions", file, nullptr); // NOTRANSLATE: User script directory.
	gchar *result = lua_execute(fd, path, nullptr, selection, collection, error, true);
	// Keep snapshots only if the script explicitly retained them elsewhere.
	if (L)
		{
		lua_pushnil(L);
		lua_setglobal(L, "Selection"); // NOTRANSLATE: Lua API identifier.
		lua_pushnil(L);
		lua_setglobal(L, "Collection"); // NOTRANSLATE: Lua API identifier.
		}
	return result;
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
