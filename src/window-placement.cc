/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-placement.cc
 * @brief Per-monitor geometry of a main window.
 */

#include "window-placement.h"

#include <cerrno>
#include <cmath>
#include <cstring>

namespace
{

constexpr const gchar *ENTRY_SEPARATOR = ";";
constexpr const gchar *FIELD_SEPARATOR = ",";
constexpr guint FIELD_COUNT = 9;
/** Entries saved before the divider ratios were added end after the maximized state */
constexpr guint FIELD_COUNT_WITHOUT_RATIOS = 6;

/** Copies a monitor identifier, replacing characters used by the string format. */
void copy_monitor(gchar *dest, const gchar *monitor)
{
	g_strlcpy(dest, monitor ? monitor : "", WINDOW_PLACEMENT_MONITOR_SIZE);

	for (gchar *c = dest; *c; c++)
		{
		if (*c == ENTRY_SEPARATOR[0] || *c == FIELD_SEPARATOR[0] || g_ascii_iscntrl(*c))
			{
			*c = '_';
			}
		}
}

bool parse_int(const gchar *text, gint &value)
{
	gchar *end = nullptr;
	errno = 0;
	const gint64 parsed = g_ascii_strtoll(text, &end, 10);
	if (errno != 0 || end == text || *end != '\0' || parsed < G_MININT || parsed > G_MAXINT) return false;

	value = static_cast<gint>(parsed);
	return true;
}

/** @return The ratio, or -1 when the text is not a fraction between 0 and 1 */
gdouble parse_ratio(const gchar *text)
{
	gchar *end = nullptr;
	const gdouble parsed = g_ascii_strtod(text, &end);
	if (end == text || *end != '\0' || std::isnan(parsed) || parsed < 0.0 || parsed > 1.0) return -1.0;

	return parsed;
}

void append_ratio(std::string &text, gdouble ratio)
{
	gchar buffer[G_ASCII_DTOSTR_BUF_SIZE];
	text += g_ascii_formatd(buffer, sizeof(buffer), "%.4f", ratio >= 0.0 && ratio <= 1.0 ? ratio : -1.0);
}

bool parse_entry(const gchar *text, WindowPlacement &placement)
{
	g_auto(GStrv) fields = g_strsplit(text, FIELD_SEPARATOR, -1);
	const guint field_count = g_strv_length(fields);
	if ((field_count != FIELD_COUNT && field_count != FIELD_COUNT_WITHOUT_RATIOS) || fields[0][0] == '\0') return false;

	gint maximized;
	if (!parse_int(fields[1], placement.rect.x) ||
	    !parse_int(fields[2], placement.rect.y) ||
	    !parse_int(fields[3], placement.rect.width) ||
	    !parse_int(fields[4], placement.rect.height) ||
	    !parse_int(fields[5], maximized) ||
	    placement.rect.width <= 0 || placement.rect.height <= 0)
		{
		return false;
		}

	copy_monitor(placement.monitor, fields[0]);
	placement.maximized = maximized != 0;
	const bool has_ratios = field_count == FIELD_COUNT;
	placement.hdivider_ratio = has_ratios ? parse_ratio(fields[6]) : -1.0;
	placement.vdivider_ratio = has_ratios ? parse_ratio(fields[7]) : -1.0;
	placement.folder_divider_ratio = has_ratios ? parse_ratio(fields[8]) : -1.0;

	return true;
}

} // namespace

/**
 * @brief Finds the placement of a window on a monitor.
 * @return The placement, or nullptr when the window has none on that monitor
 */
const WindowPlacement *window_placements_find(const WindowPlacements &placements, const gchar *monitor)
{
	if (!monitor || !monitor[0]) return nullptr;

	for (gint i = 0; i < placements.count; i++)
		{
		if (strcmp(placements.entries[i].monitor, monitor) == 0) return &placements.entries[i];
		}

	return nullptr;
}

/**
 * @brief Chooses the placement to restore a window with.
 * @param placements The remembered placements
 * @param connected Returns whether a monitor is connected
 * @return The placement on the preferred monitor if it is connected, else
 * the most recently used placement on a connected monitor, else nullptr
 */
const WindowPlacement *window_placements_choose(const WindowPlacements &placements, const WindowMonitorConnectedFunc &connected)
{
	if (placements.preferred[0] && connected(placements.preferred))
		{
		const WindowPlacement *preferred = window_placements_find(placements, placements.preferred);
		if (preferred) return preferred;
		}

	for (gint i = 0; i < placements.count; i++)
		{
		if (connected(placements.entries[i].monitor)) return &placements.entries[i];
		}

	return nullptr;
}

/**
 * @brief Records the current placement of a window.
 * @param placements The remembered placements, updated in place
 * @param placement The current placement, which replaces any earlier one on its monitor
 * @param connected Returns whether a monitor is connected
 *
 * The placement's monitor becomes the preferred monitor unless the
 * preferred monitor is disconnected, in which case the window was only
 * placed elsewhere as a fallback. The placement on the preferred monitor is
 * kept when older placements are dropped.
 */
void window_placements_record(WindowPlacements &placements, const WindowPlacement &placement, const WindowMonitorConnectedFunc &connected)
{
	if (!placement.monitor[0]) return;

	if (!placements.preferred[0] || connected(placements.preferred))
		{
		copy_monitor(placements.preferred, placement.monitor);
		}

	WindowPlacement entries[WINDOW_PLACEMENT_MAX + 1];
	gint count = 0;

	entries[count++] = placement;
	for (gint i = 0; i < placements.count; i++)
		{
		if (strcmp(placements.entries[i].monitor, placement.monitor) != 0)
			{
			entries[count++] = placements.entries[i];
			}
		}

	if (count > WINDOW_PLACEMENT_MAX)
		{
		/* Drop the least recently used placement that is not on the preferred monitor */
		gint drop = count - 1;
		while (drop > 0 && strcmp(entries[drop].monitor, placements.preferred) == 0) drop--;
		std::memmove(&entries[drop], &entries[drop + 1], (count - drop - 1) * sizeof(entries[0]));
		count--;
		}

	std::memcpy(placements.entries, entries, count * sizeof(entries[0]));
	placements.count = count;
}

void window_placement_preserve_normal_state(WindowPlacement &placement, const WindowPlacements &placements, gboolean fullscreen)
{
	if (!placement.maximized && !fullscreen) return;
	const auto *previous = window_placements_find(placements, placement.monitor);
	if (!previous) return;

	placement.rect.x = previous->rect.x;
	placement.rect.y = previous->rect.y;
}

void window_placement_preserve_divider_ratios(WindowPlacement &placement, const WindowPlacements &placements)
{
	const auto *previous = window_placements_find(placements, placement.monitor);
	if (!previous) return;

	if (placement.hdivider_ratio < 0.0) placement.hdivider_ratio = previous->hdivider_ratio;
	if (placement.vdivider_ratio < 0.0) placement.vdivider_ratio = previous->vdivider_ratio;
	if (placement.folder_divider_ratio < 0.0) placement.folder_divider_ratio = previous->folder_divider_ratio;
}

/**
 * @brief Sets the monitor of a placement.
 *
 * Identifiers longer than WINDOW_PLACEMENT_MONITOR_SIZE - 1 bytes are
 * truncated, and separator and control characters are replaced.
 */
void window_placement_set_monitor(WindowPlacement &placement, const gchar *monitor)
{
	copy_monitor(placement.monitor, monitor);
}

void window_placements_set_preferred(WindowPlacements &placements, const gchar *monitor)
{
	copy_monitor(placements.preferred, monitor);
}

/**
 * @brief Converts placements, except the preferred monitor, to their configuration string.
 *
 * Entries are separated by ";" and have the fields
 * "monitor,x,y,width,height,maximized,hdivider_ratio,vdivider_ratio,folder_divider_ratio".
 * Entries without the ratios are accepted when parsing.
 */
std::string window_placements_to_string(const WindowPlacements &placements)
{
	std::string text;

	for (gint i = 0; i < placements.count; i++)
		{
		const WindowPlacement &placement = placements.entries[i];

		if (i > 0) text += ENTRY_SEPARATOR;
		text += placement.monitor;
		for (const gint value : {placement.rect.x, placement.rect.y, placement.rect.width, placement.rect.height, placement.maximized ? 1 : 0})
			{
			text += FIELD_SEPARATOR;
			text += std::to_string(value);
			}
		text += FIELD_SEPARATOR;
		append_ratio(text, placement.hdivider_ratio);
		text += FIELD_SEPARATOR;
		append_ratio(text, placement.vdivider_ratio);
		text += FIELD_SEPARATOR;
		append_ratio(text, placement.folder_divider_ratio);
		}

	return text;
}

/**
 * @brief Replaces the entries of placements with those in a configuration string.
 *
 * Malformed entries, and entries beyond WINDOW_PLACEMENT_MAX, are ignored.
 * The preferred monitor is unchanged.
 */
void window_placements_from_string(WindowPlacements &placements, const gchar *text)
{
	placements.count = 0;
	if (!text) return;

	g_auto(GStrv) entries = g_strsplit(text, ENTRY_SEPARATOR, -1);
	for (gint i = 0; entries[i] && placements.count < WINDOW_PLACEMENT_MAX; i++)
		{
		WindowPlacement placement{};
		if (parse_entry(entries[i], placement) && !window_placements_find(placements, placement.monitor))
			{
			placements.entries[placements.count++] = placement;
			}
		}
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
