/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GQ_WIN32_COMPAT_H
#define GQ_WIN32_COMPAT_H

#ifdef _WIN32
#include <cerrno>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>

#include <glib.h>

inline std::tm *localtime_r(const time_t *timestamp, std::tm *value)
{
	return localtime_s(value, timestamp) == 0 ? value : nullptr;
}

inline char *strptime(const char *text, const char *format, std::tm *value)
{
	std::istringstream input(text);
	input >> std::get_time(value, format);
	if (input.fail()) return nullptr;
	const auto position = input.tellg();
	return const_cast<char *>(position == std::streampos(-1)
	                          ? text + std::strlen(text)
	                          : text + static_cast<std::streamoff>(position));
}

inline gchar *realpath(const gchar *path, std::nullptr_t)
{
	std::error_code error;
	const auto resolved = std::filesystem::canonical(std::filesystem::u8path(path), error);
	if (error)
		{
		errno = error.default_error_condition().value();
		return nullptr;
		}
	return g_strdup(resolved.u8string().c_str());
}
#endif

#endif
