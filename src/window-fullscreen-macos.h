/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-fullscreen-macos.h
 * @brief AppKit implementation of window-fullscreen.h.
 *
 * Windows are passed as the NSWindow returned by
 * gdk_macos_surface_get_native_window(). Monitors are given by their
 * geometry, in GDK coordinates.
 */

#ifndef WINDOW_FULLSCREEN_MACOS_H
#define WINDOW_FULLSCREEN_MACOS_H

#include <gdk/gdk.h>

void window_fullscreen_macos_prepare(gpointer native_window);
bool window_fullscreen_macos_cover(gpointer native_window, const GdkRectangle &monitor, const GdkRectangle &monitors,
                                   gint &width, gint &height);
void window_fullscreen_macos_uncover(gpointer native_window);
void window_fullscreen_macos_hide_cursor();

#endif /* WINDOW_FULLSCREEN_MACOS_H */
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
