/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "search-presets.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

#include <gio/gio.h>
#include <glib/gstdio.h>

#include "intl.h"

namespace
{
constexpr gsize max_preset_size = 1024 * 1024;

bool valid_name(const std::string &name, GError **error)
{
	if (name.empty() || name.find('\0') != std::string::npos || !g_utf8_validate(name.c_str(), name.size(), nullptr) ||
	    g_utf8_strlen(name.c_str(), -1) > 128 || std::all_of(name.begin(), name.end(), [](char c) { return g_ascii_isspace(c); }))
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("Enter a preset name of 1 to 128 characters."));
		return false;
		}
	return true;
}

std::string preset_path(const char *directory, const std::string &name)
{
	// Names are data, never filenames: slashes and non-ASCII names are safe.
	g_autofree gchar *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, name.c_str(), name.size());
	g_autofree gchar *filename = g_strconcat(hash, ".ini", nullptr);
	g_autofree gchar *path = g_build_filename(directory, filename, nullptr);
	return path;
}

bool read_preset(const char *path, GKeyFile *file, std::string &name, GError **error)
{
	g_autoptr(GFile) source = g_file_new_for_path(path);
	g_autoptr(GFileInputStream) input = g_file_read(source, nullptr, error);
	if (!input) return false;
	g_autofree auto *contents = static_cast<gchar *>(g_malloc(max_preset_size + 1));
	gsize length = 0;
	if (!g_input_stream_read_all(G_INPUT_STREAM(input), contents, max_preset_size + 1, &length, nullptr, error)) return false;
	if (length > max_preset_size || !g_utf8_validate(contents, length, nullptr))
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Search preset is too large or is not valid UTF-8."));
		return false;
		}
	if (!g_key_file_load_from_data(file, contents, length, G_KEY_FILE_NONE, error)) return false;
	const int version = g_key_file_get_integer(file, "Preset", "version", error); // NOTRANSLATE: Versioned search preset file format.
	if (error && *error) return false;
	if (version != 1)
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Unsupported search preset version."));
		return false;
		}
	g_autofree gchar *value = g_key_file_get_string(file, "Preset", "name", error); // NOTRANSLATE: Versioned search preset file format.
	if (!value || !valid_name(value, error)) return false;
	name = value;
	return true;
}
}

std::vector<std::string> search_presets_list(const char *directory, GError **error)
{
	std::vector<std::string> names;
	g_autoptr(GError) open_error = nullptr;
	g_autoptr(GDir) dir = g_dir_open(directory, 0, &open_error);
	if (!dir)
		{
		if (!g_error_matches(open_error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) g_propagate_error(error, g_steal_pointer(&open_error));
		return names;
		}
	while (const char *entry = g_dir_read_name(dir))
		{
		if (!g_str_has_suffix(entry, ".ini")) continue;
		g_autofree gchar *path = g_build_filename(directory, entry, nullptr);
		g_autoptr(GKeyFile) file = g_key_file_new();
		std::string name;
		if (!read_preset(path, file, name, error)) return {};
		if (preset_path(directory, name) != path)
			{
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Search preset name does not match its file."));
			return {};
			}
		names.push_back(name);
		}
	std::sort(names.begin(), names.end());
	return names;
}

std::optional<SearchCriteria> search_preset_load(const char *directory, const std::string &name, GError **error)
{
	if (!valid_name(name, error)) return std::nullopt;
	g_autoptr(GKeyFile) file = g_key_file_new();
	std::string stored_name;
	if (!read_preset(preset_path(directory, name).c_str(), file, stored_name, error)) return std::nullopt;
	if (stored_name != name)
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Search preset name does not match its file."));
		return std::nullopt;
		}
	gsize count = 0;
	g_auto(GStrv) keys = g_key_file_get_keys(file, "Criteria", &count, error); // NOTRANSLATE: Versioned search preset file format.
	if (!keys) return std::nullopt;
	if (count > 256)
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Too many fields in the saved search."));
		return std::nullopt;
		}
	SearchCriteria criteria;
	for (gsize i = 0; i < count; ++i)
		{
		g_autofree gchar *value = g_key_file_get_string(file, "Criteria", keys[i], error); // NOTRANSLATE: Versioned search preset file format.
		if (!value) return std::nullopt;
		criteria.values.emplace(keys[i], value);
		}
	return criteria;
}

bool search_preset_save(const char *directory, const std::string &name, const SearchCriteria &criteria, bool replace, GError **error)
{
	if (!valid_name(name, error)) return false;
	g_autoptr(GKeyFile) file = g_key_file_new();
	g_key_file_set_integer(file, "Preset", "version", 1); // NOTRANSLATE: Versioned search preset file format.
	g_key_file_set_string(file, "Preset", "name", name.c_str()); // NOTRANSLATE: Versioned search preset file format.
	for (const auto &field : criteria.values)
		{
		if (field.first.empty() || !std::all_of(field.first.begin(), field.first.end(), [](char c) { return g_ascii_isalnum(c) || c == '.' || c == '-'; }) ||
		    field.second.find('\0') != std::string::npos || !g_utf8_validate(field.second.c_str(), field.second.size(), nullptr))
			{
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Invalid field in the saved search."));
			return false;
			}
		g_key_file_set_string(file, "Criteria", field.first.c_str(), field.second.c_str()); // NOTRANSLATE: Versioned search preset file format.
		}
	gsize length = 0;
	g_autofree gchar *contents = g_key_file_to_data(file, &length, error);
	if (!contents) return false;
	if (length > max_preset_size || criteria.values.empty() || criteria.values.size() > 256)
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Invalid search preset size."));
		return false;
		}
	if (g_mkdir_with_parents(directory, 0700) != 0)
		{
		const int saved_errno = errno;
		g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(saved_errno), "%s", g_strerror(saved_errno));
		return false;
		}
	const auto path = preset_path(directory, name);
	if (!replace && g_file_test(path.c_str(), G_FILE_TEST_EXISTS))
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, _("A preset with this name already exists. Use Replace to overwrite it."));
		return false;
		}
	if (replace && !g_file_test(path.c_str(), G_FILE_TEST_EXISTS))
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, _("The selected preset no longer exists."));
		return false;
		}
	return g_file_set_contents_full(path.c_str(), contents, length,
	                               static_cast<GFileSetContentsFlags>(G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE), 0600, error);
}

bool search_preset_delete(const char *directory, const std::string &name, GError **error)
{
	if (!valid_name(name, error)) return false;
	g_autoptr(GFile) file = g_file_new_for_path(preset_path(directory, name).c_str());
	return g_file_delete(file, nullptr, error);
}
