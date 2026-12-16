/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SEARCH_PRESETS_H
#define SEARCH_PRESETS_H

#include <map>
#include <optional>
#include <string>
#include <vector>

#include <glib.h>

/** @brief Search controls as stable, untranslated field/value pairs.
 * Includes disabled fields, but never results, widgets, or running-search state.
 */
struct SearchCriteria
{
	std::map<std::string, std::string> values;
};

/** @brief List named presets in a directory; a missing directory is an empty list. */
std::vector<std::string> search_presets_list(const char *directory, GError **error);
/** @brief Load a versioned preset; invalid data does not produce partial criteria. */
std::optional<SearchCriteria> search_preset_load(const char *directory, const std::string &name, GError **error);
/** @brief Atomically save a preset. Existing names require explicit replacement. */
bool search_preset_save(const char *directory, const std::string &name, const SearchCriteria &criteria, bool replace, GError **error);
/** @brief Delete the named preset, without changing current search controls. */
bool search_preset_delete(const char *directory, const std::string &name, GError **error);

#endif
