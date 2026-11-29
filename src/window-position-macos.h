/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-position-macos.h
 * @brief AppKit implementation of window-position.h.
 *
 * The window is passed as the NSWindow returned by
 * gdk_macos_surface_get_native_window().
 */

#ifndef WINDOW_POSITION_MACOS_H
#define WINDOW_POSITION_MACOS_H

#include <string>

#include <glib.h>

bool window_position_macos_get(gpointer native_window, std::string &monitor, gint &x, gint &y);
bool window_position_macos_set(gpointer native_window, const gchar *monitor, gint x, gint y);
bool window_position_macos_monitor_connected(const gchar *monitor);

#endif /* WINDOW_POSITION_MACOS_H */
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
