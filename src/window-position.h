/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-position.h
 * @brief Read and restore the screen position of toplevel windows.
 *
 * GTK4 has no portable API for window positions. These helpers use the
 * native windowing system where it allows clients to position their own
 * windows, and report failure elsewhere.
 *
 * A position is the top-left corner of the window in logical pixels,
 * relative to the top-left corner of a monitor, with y increasing
 * downwards. Monitors are identified by strings that stay the same when a
 * monitor is disconnected and connected again.
 */

#ifndef WINDOW_POSITION_H
#define WINDOW_POSITION_H

#include <string>

#include <gtk/gtk.h>

bool window_position_supported();
bool window_position_get(GtkWindow *window, std::string &monitor, gint &x, gint &y);
bool window_position_set(GtkWindow *window, const gchar *monitor, gint x, gint y);
bool window_position_monitor_connected(const gchar *monitor);

#endif /* WINDOW_POSITION_H */
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
