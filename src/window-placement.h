/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-placement.h
 * @brief Per-monitor geometry of a main window.
 *
 * A window remembers where it was on each monitor it has been used on, and
 * which monitor is preferred. When the preferred monitor is disconnected,
 * the window is restored on another monitor it has a placement for, without
 * changing the preference, so it returns to the preferred monitor once that
 * is connected again.
 *
 * These types are plain data, so they can be stored in LayoutOptions, which
 * is copied by assignment and lives in zero-initialized allocations.
 */

#ifndef WINDOW_PLACEMENT_H
#define WINDOW_PLACEMENT_H

#include <functional>
#include <string>

#include <gdk/gdk.h>
#include <glib.h>

/** Number of monitors whose placements are remembered */
constexpr gint WINDOW_PLACEMENT_MAX = 8;
/** Size of a monitor identifier, including the terminating nul */
constexpr gsize WINDOW_PLACEMENT_MONITOR_SIZE = 64;

/**
 * @brief Geometry of a window on one monitor.
 */
struct WindowPlacement
{
	gchar monitor[WINDOW_PLACEMENT_MONITOR_SIZE]; /**< Identifier of the monitor, never empty */
	GdkRectangle rect;                            /**< Unmaximized geometry; x and y are relative to the monitor's top-left corner */
	gboolean maximized;
	gdouble hdivider_ratio;                       /**< Main window horizontal divider as a fraction of its pane, negative when unknown */
	gdouble vdivider_ratio;                       /**< Main window vertical divider as a fraction of its pane, negative when unknown */
	gdouble folder_divider_ratio;                 /**< Divider between shortcuts and folders as a fraction of its pane, negative when unknown */
};

/**
 * @brief The placements of a window on all monitors it has been used on.
 */
struct WindowPlacements
{
	gchar preferred[WINDOW_PLACEMENT_MONITOR_SIZE]; /**< Monitor the window is restored on when connected, empty when none */
	gint count;
	WindowPlacement entries[WINDOW_PLACEMENT_MAX];  /**< Most recently used first */
};

using WindowMonitorConnectedFunc = std::function<bool(const gchar *monitor)>;

const WindowPlacement *window_placements_find(const WindowPlacements &placements, const gchar *monitor);
const WindowPlacement *window_placements_choose(const WindowPlacements &placements, const WindowMonitorConnectedFunc &connected);
void window_placements_record(WindowPlacements &placements, const WindowPlacement &placement, const WindowMonitorConnectedFunc &connected);

/**
 * @brief Keeps a maximized/fullscreen window's previous normal position.
 *
 * The current normal width, height, and tracked maximized state are retained,
 * independently of whether fullscreen restoration is enabled.
 */
void window_placement_preserve_normal_state(WindowPlacement &placement, const WindowPlacements &placements, gboolean fullscreen);

/**
 * @brief Keeps the previous divider ratios on the same monitor where they are unknown.
 *
 * The ratio of a pane is unknown while the pane is hidden.
 */
void window_placement_preserve_divider_ratios(WindowPlacement &placement, const WindowPlacements &placements);

void window_placement_set_monitor(WindowPlacement &placement, const gchar *monitor);
void window_placements_set_preferred(WindowPlacements &placements, const gchar *monitor);

std::string window_placements_to_string(const WindowPlacements &placements);
void window_placements_from_string(WindowPlacements &placements, const gchar *text);

#endif /* WINDOW_PLACEMENT_H */
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
